// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Sounds.h"

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "io/Proc.h"
#include "io/Sysfs.h"
#include "modules/Battery.h"
#include "modules/Charge.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

bool chargingSoundOn(bool marker, const std::string& value) { return marker && value != "0"; }

bool lockSoundOn(bool marker, const std::string& value) { return marker && value != "0"; }

namespace {

// The lock sound is waited for before the suspend, at most this long (a sleep step stays under a
// second, core/Module.h). AOSP's Lock sound lasts about 0.3 s.
constexpr int kLockWaitMs = 900;

class SoundsModule : public Module {
 public:
    const char* name() const override { return "Sounds"; }

    void declare(Declarations& d) override {
        d.uevents("power_supply");
        // After Nano hears of the sleep, before the game stops (sleeprank::kStopGame).
        d.sleepStep(SleepPhase::PreSuspend, 150, "lock");
        // After the backlight is back (sleeprank::kWakeBacklight).
        d.sleepStep(SleepPhase::PostWake, 250, "unlock");
    }

    bool start(Context& ctx) override {
        const json::Value& idx = ctx.device()["audio"]["card_index"];
        card_ = idx.isInt() ? std::to_string(idx.asInt()) : "0";
        online_ = readSupplies(ctx.sysfs()).externalPower;
        return true;
    }

    // Nano's card is the session's choice at each start (Sound card, session.md): the sounds use it
    // too, since one dmix serves one card.
    void nanoEnvironment(Context&, Env& env) override {
        const std::string c = env.get("ALSA_CARD");
        if (!c.empty()) card_ = c;
    }

    void onUevent(Context& ctx, const Uevent&) override {
        const bool online = readSupplies(ctx.sysfs()).externalPower;
        const bool plugged = online && !online_;
        online_ = online;
        if (!plugged) return;
        // Android's off-mode charger plays no sound on a re-plug (CU-CHARGE-SCREEN-8, CU-PARITY-12-4):
        // nor does the charge screen here, nor the power-off after it.
        const std::string chargeState = ctx.store().get(kKeyChargeState);
        if (chargeState == "charging" || chargeState == "poweroff") return;
        if (!chargingSoundOn(marker(ctx, "charging-sounds"), ctx.store().get(kChargingSoundKey))) return;
        play(ctx, "charging.wav", false);
    }

    void onSleepStep(Context& ctx, SleepPhase phase, const std::string&) override {
        // A dark screen plays neither: a wake PlugWake kept dark is no unlock, and the sleep again
        // after it is no lock (the screen stays dark from keepScreenOff until a lit wake).
        if (ctx.screenKeptOff()) return;
        if (!lockSoundOn(marker(ctx, "lock-sounds"), ctx.store().get(kLockSoundKey))) return;
        play(ctx, phase == SleepPhase::PreSuspend ? "lock.wav" : "unlock.wav", phase == SleepPhase::PreSuspend);
    }

 private:
    static bool marker(Context& ctx, const char* name) {
        return ctx.sysfs().exists(std::string(kFeaturesDir) + "/" + name);
    }

    void play(Context& ctx, const char* file, bool wait) {
        const std::string abs = std::string(kSoundsDir) + "/" + file;
        if (!ctx.sysfs().exists(abs)) {
            if (missingLogged_.insert(file).second) ctx.log("no " + abs + ": nothing played");
            return;
        }
        SpawnSpec s;
        s.argv = {ctx.tool("aplay"), "-q", "-D", "default", ctx.path(abs)};
        s.env = {"ALSA_CARD=" + card_};
        if (wait) {
            // Before the suspend: heard first. The session's thread waits, under a second.
            s.logFile = ctx.path("/run/thimsy/log/session-tools.log");
            // Context::spawn adds the root for the programs the session starts; runWait does not.
            if (!ctx.sysfs().root().empty()) s.env.push_back("THIMSY_ROOT=" + ctx.sysfs().root());
            std::string err;
            if (runWait(s, kLockWaitMs, &err) < 0) ctx.log("cannot play " + abs + ": " + err);
            return;
        }
        if (ctx.spawn(s) < 0) ctx.log("cannot play " + abs);
    }

    std::string card_ = "0";
    bool online_ = false;
    std::set<std::string> missingLogged_;
};

}  // namespace

std::unique_ptr<Module> makeSoundsModule() { return std::unique_ptr<Module>(new SoundsModule()); }

}  // namespace session
}  // namespace thimsy
