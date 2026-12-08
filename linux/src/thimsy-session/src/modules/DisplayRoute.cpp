// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/DisplayRoute.h"

#include <memory>
#include <string>
#include <vector>

#include "core/AudioRoute.h"
#include "core/DisplayRoute.h"
#include "core/Module.h"
#include "io/Sysfs.h"
#include "thimsy/json.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

namespace {

enum Timer { kTimerSettle = 1, kTimerPoll = 2, kTimerGiveBack = 3 };

constexpr const char* kGamePidKey = "sys.thimsy.game.pid";
constexpr const char* kPowerStateKey = "sys.thimsy.power.state";
constexpr const char* kDrmActiveKey = "sys.gammaos.nano.drm_active";   // Nano's display is up
// Nano's work a restart would lose: the first-run setup and an OTA (NanoMenuSetupWizard.cpp,
// NanoMenuOta.cpp write them). The restart waits until both are "0" or unset.
constexpr const char* kSetupActiveKey = "sys.gammaos.nano.setup_active";
constexpr const char* kOtaBusyKey = "sys.gammaos.nano.ota_busy";
constexpr int kMaxSettleMs = 10000;
constexpr int kMinPollMs = 1000;

// A connector name as device.json may give it: letters, digits and '-', as the kernel names them.
bool validConnectorName(const std::string& s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s) {
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    }
    return true;
}

class DisplayRouteModule : public Module {
 public:
    const char* name() const override { return "DisplayRoute"; }

    void declare(Declarations& d) override {
        d.uevents("drm");
        d.watch(kKeyDisplayMode);
        d.watch(kKeyDisplayPanelNotice);
        d.watch(kKeyDisplayShown);
        d.watch(kGamePidKey);
        d.watch(kPowerStateKey);
        d.watch(kDrmActiveKey);
        d.watch(kSetupActiveKey);
        d.watch(kOtaBusyKey);
    }

    bool start(Context& ctx) override {
        const json::Value& outs = ctx.device()["outputs"];
        for (const json::Value& o : outs["external"].elements()) {
            DisplayOutputSpec spec;
            spec.connector = o["connector"].asString();
            spec.kind = o["kind"].asString("hdmi");
            if (!validConnectorName(spec.connector)) {
                ctx.log("device.json outputs.external: a connector name \"" + spec.connector + "\" left out");
                continue;
            }
            listed_.push_back(spec);
        }
        if (outs["settle_ms"].isInt()) {
            const int64_t v = outs["settle_ms"].asInt();
            settleMs_ = static_cast<int>(v < 0 ? 0 : v > kMaxSettleMs ? kMaxSettleMs : v);
        }
        if (outs["poll_ms"].isInt() && outs["poll_ms"].asInt() > 0) {
            const int64_t v = outs["poll_ms"].asInt();
            pollMs_ = static_cast<int>(v < kMinPollMs ? kMinPollMs : v > 60000 ? 60000 : v);
        }
        std::string list;
        for (const DisplayOutputSpec& o : listed_) list += (list.empty() ? "" : ", ") + o.connector;
        ctx.log(listed_.empty() ? std::string("no output in device.json: Nano stays on the panel")
                                : "outputs " + list + " (settle " + std::to_string(settleMs_) + " ms" +
                                      (pollMs_ > 0 ? ", poll " + std::to_string(pollMs_) + " ms)" : ")"));
        // What a respawned session finds published stays while a game runs (evaluate holds it).
        published_.docked = ctx.store().get(kKeyDisplayDocked) == "1";
        const std::string out = ctx.store().get(kKeyDisplayOutput);
        published_.output = out.empty() ? std::string(kDisplayPanel) : out;
        evaluate(ctx, /*force=*/true);
        if (pollMs_ > 0) ctx.setTimerIn(kTimerPoll, pollMs_);
        return true;
    }

    void onUevent(Context& ctx, const Uevent& ev) override {
        // A connector's state changed (HOTPLUG=1 on the card), or a connector came or went (DP MST,
        // a USB-C dock). The settle timer moves with each one, so a bouncing plug is read once.
        if (ev.get("HOTPLUG") == "1" || ev.action == "add" || ev.action == "remove") {
            ctx.setTimerIn(kTimerSettle, settleMs_);
        }
    }

    // Each Nano the session starts: the route first, so the Nano after a game reads the output the
    // game's end calls for (the session clears sys.thimsy.game.pid and spawns Nano at once, before
    // the key's change reaches onKeyChanged), and the session's sound card, chosen after this, reads
    // the new .docked (CU-DISP-OUT-6, -10). No restart is asked here: that Nano is not up yet.
    void nanoEnvironment(Context& ctx, Env&) override { evaluate(ctx, false, /*mayRestart=*/false); }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key == kKeyDisplayPanelNotice) {
            // Given back: the restart onto the monitor waits for a launch that gave it back to go on
            // (kDisplayGiveBackWaitMs; CU-DISP-OUT-11). Asked for: Nano starts again on the panel now.
            if (value != "1") {
                giveBackWaiting_ = true;
                ctx.setTimerIn(kTimerGiveBack, kDisplayGiveBackWaitMs);
            } else if (giveBackWaiting_) {
                giveBackWaiting_ = false;
                ctx.cancelTimer(kTimerGiveBack);
            }
            evaluate(ctx, false);
        } else if (key == kKeyDisplayMode || key == kGamePidKey) {
            evaluate(ctx, false);
        } else if (key == kPowerStateKey) {
            if (value == "awake") checkRestart(ctx);
        } else {
            checkRestart(ctx);   // what Nano shows, or its display came up
        }
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerSettle) {
            evaluate(ctx, false);
        } else if (id == kTimerPoll) {
            evaluate(ctx, false);
            ctx.setTimerIn(kTimerPoll, pollMs_);
        } else if (id == kTimerGiveBack) {
            giveBackWaiting_ = false;
            checkRestart(ctx);   // only if Nano's display is still up and shows elsewhere
        }
    }

 private:
    DisplayFacts read(Context& ctx) const {
        DisplayFacts f;
        f.mode = ctx.store().get(kKeyDisplayMode);
        f.listed = listed_;
        f.panelNotice = ctx.store().get(kKeyDisplayPanelNotice) == "1";
        for (const std::string& entry : ctx.sysfs().list("/sys/class/drm")) {
            const std::string name = drmConnectorOfEntry(entry);
            if (name.empty()) continue;
            std::string status;
            const bool on = ctx.sysfs().readLine("/sys/class/drm/" + entry + "/status", &status) &&
                            connectorConnected(status);
            bool& slot = f.connected[name];   // two cards with one name: connected if either is
            slot = slot || on;
        }
        return f;
    }

    void evaluate(Context& ctx, bool force, bool mayRestart = true) {
        const DisplayRoute route = chooseDisplayRoute(read(ctx));
        // The facts at once: STAGE-2's unplug ladder reads .hdmi during a game.
        setKey(ctx, kKeyDisplayHdmi, route.hdmi ? "1" : "0", force);
        setKey(ctx, kKeyDisplayExternal, route.external ? "1" : "0", force);
        const bool changed = route.docked != published_.docked || route.output != published_.output;
        if (ctx.gamePgid() > 0) {
            if (changed && !holding_) ctx.log("held while the game runs: " + route.why);
            holding_ = changed;
            if (force) publishRoute(ctx, published_, true);   // keys a respawned session found, kept
            return;
        }
        holding_ = false;
        if (changed || force) {
            if (changed) ctx.log(route.why + ": Nano's output is " + route.output);
            publishRoute(ctx, route, force);
            askedFor_.clear();   // a new route: one restart may be asked for it
        }
        if (mayRestart) checkRestart(ctx);
    }

    void publishRoute(Context& ctx, const DisplayRoute& route, bool force) {
        // The output first: a reader that sees .docked change finds the output already named.
        setKey(ctx, kKeyDisplayOutput, route.output, force);
        setKey(ctx, kKeyDisplayDocked, route.docked ? "1" : "0", force);
        published_.docked = route.docked;
        published_.output = route.output;
    }

    void checkRestart(Context& ctx) {
        DisplayRestartFacts f;
        f.nanoRunning = ctx.nanoRunning();
        f.gameRunning = ctx.gamePgid() > 0;
        f.asleep = ctx.store().get(kPowerStateKey) == "sleeping";
        f.busy = ctx.store().get(kSetupActiveKey) == "1" || ctx.store().get(kOtaBusyKey) == "1";
        // What Nano shows counts only while its display is up: it stops it before a launch, and a
        // Nano that has just started has not written its own yet.
        if (ctx.store().get(kDrmActiveKey) == "1") f.shown = ctx.store().get(kKeyDisplayShown);
        f.askedFor = askedFor_;
        if (!f.shown.empty() && f.shown == published_.output) askedFor_.clear();
        if (giveBackWaiting_) return;   // kTimerGiveBack checks again
        if (!displayRestartWanted(published_, f)) return;
        askedFor_ = published_.output;
        ctx.log("Nano shows on " + f.shown + ", the output is " + published_.output + ": starting Nano again");
        ctx.request("restart-nano");
    }

    static void setKey(Context& ctx, const char* key, const std::string& value, bool force) {
        if (!force && ctx.store().get(key) == value) return;
        if (!ctx.store().set(key, value)) ctx.log(std::string("could not set ") + key);
    }

    std::vector<DisplayOutputSpec> listed_;
    int settleMs_ = kDisplaySettleMs;
    int pollMs_ = 0;
    DisplayRoute published_;   // .docked and .output as published
    bool holding_ = false;     // a route waits for the game to end
    std::string askedFor_;     // the output a restart was asked for
    bool giveBackWaiting_ = false;   // the panel was given back; kTimerGiveBack decides
};

}  // namespace

std::unique_ptr<Module> makeDisplayRouteModule() { return std::unique_ptr<Module>(new DisplayRouteModule); }

}  // namespace session
}  // namespace thimsy
