// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/PlugWake.h"

#include <time.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "io/Sysfs.h"
#include "modules/Battery.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

const char* toString(PlugVerdict v) {
    switch (v) {
        case PlugVerdict::None: return "nothing";
        case PlugVerdict::Wake: return "wake";
        case PlugVerdict::StayOff: return "stay off";
        case PlugVerdict::CheckLater: return "check later";
    }
    return "?";
}

void PlugWakeRule::start(bool online, Ms now) {
    online_ = online;
    changedAt_ = now;
    seenPlugIn_ = online;   // booted on outside power: the next plug-in is not the first
    plugWoke_ = false;
    unplugFull_ = false;
    pending_ = false;
}

PlugVerdict PlugWakeRule::change(bool online, Ms now, bool screenOff, int level) {
    if (online == online_) return PlugVerdict::None;
    const Ms steady = now - changedAt_;   // how long the power was as it was
    online_ = online;
    changedAt_ = now;
    if (online) {
        const bool first = !seenPlugIn_;
        seenPlugIn_ = true;
        pending_ = false;   // an unplug being checked was a blip: it never wakes
        // fix-review2-3: full at the unplug and now, back within fullReplugMs, and a plug-in woke
        // the screen before: the same source switching itself on again. Never the first plug-in
        // (no plug-in woke it yet). steady is the time since the unplug.
        const bool fullReplug = level >= config_.fullPercent && unplugFull_ && plugWoke_ &&
                                steady < config_.fullReplugMs;
        const bool wake = (first || steady >= config_.windowMs) && !fullReplug;
        // As on Android, a plug-in that meets the rule counts with the screen on too.
        if (wake) plugWoke_ = true;
        if (!screenOff) return PlugVerdict::None;
        return wake ? PlugVerdict::Wake : PlugVerdict::StayOff;
    }
    unplugFull_ = level >= config_.fullPercent;
    pending_ = false;
    if (!screenOff) return PlugVerdict::None;
    if (level >= config_.fullPercent) return PlugVerdict::StayOff;
    if (steady < config_.windowMs) return PlugVerdict::StayOff;
    pending_ = true;
    unplugAt_ = now;
    return PlugVerdict::CheckLater;
}

PlugVerdict PlugWakeRule::check(bool online, Ms now) {
    if (!pending_ || now < unplugAt_ + config_.unplugWaitMs) return PlugVerdict::None;
    pending_ = false;
    return online ? PlugVerdict::StayOff : PlugVerdict::Wake;
}

namespace {

enum Timer { kTimerCheck = 1 };

constexpr const char* kPowerStateKey = "sys.thimsy.power.state";

class PlugWakeModule : public Module {
 public:
    const char* name() const override { return "PlugWake"; }

    void declare(Declarations& d) override {
        d.uevents("power_supply");
        d.watch(kPowerStateKey);
        // After the family hook's sleep-pre (which may set its own wake sources), before mem_sleep.
        d.sleepStep(SleepPhase::PreSuspend, 650, "charger-wakeup");
        // The wake's first step, before the backlight comes back (sleeprank::kWakeBacklight): a wake
        // that must stay dark is decided here. It reads sysfs only, so it does not hold the screen.
        d.sleepStep(SleepPhase::PostWake, 150, "plug-check");
    }

    bool start(Context& ctx) override {
        const json::Value& on = ctx.device()["power"]["plug_wake"];
        enabled_ = on.isBool() ? on.asBool() : true;
        const SupplyState s = readSupplies(ctx.sysfs());
        rule_.start(s.externalPower, bootNow(ctx));
        powerState_ = ctx.store().get(kPowerStateKey);
        if (!enabled_) ctx.log("off (device.json power.plug_wake is false)");
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key != kPowerStateKey) return;
        powerState_ = value;
        // Lit before the 10 s were over (Power, the lid): the player has seen the unplug, and a sleep
        // after that must not be ended by it. A wake kept dark says "awake" too: nobody saw that one.
        if (value != "awake" || ctx.screenKeptOff() || !rule_.checkPending()) return;
        ctx.log("the screen came on: the unplug is not checked any more");
        rule_.cancelCheck();
        releaseDoze(ctx);
    }

    void onUevent(Context& ctx, const Uevent&) override {
        if (!enabled_) return;
        const SupplyState s = readSupplies(ctx.sysfs());
        if (s.externalPower == rule_.online()) return;
        const bool screenOff = powerState_ == "sleeping" || ctx.screenKeptOff();
        const PlugVerdict v = rule_.change(s.externalPower, bootNow(ctx), screenOff, s.percent);
        act(ctx, v, s.externalPower, /*inWake=*/false);
    }

    void onSleepStep(Context& ctx, SleepPhase phase, const std::string&) override {
        if (!enabled_) return;
        if (phase == SleepPhase::PreSuspend) {
            armWakeup(ctx);
        } else {
            afterWake(ctx);
        }
    }

    void onTimer(Context& ctx, int id) override {
        if (id != kTimerCheck) return;
        const SupplyState s = readSupplies(ctx.sysfs());
        // A change the uevents did not bring (the check reads the state itself).
        if (s.externalPower != rule_.online()) {
            act(ctx, rule_.change(s.externalPower, bootNow(ctx), true, s.percent), s.externalPower, false);
            return;
        }
        const PlugVerdict v = rule_.check(s.externalPower, bootNow(ctx));
        if (v == PlugVerdict::None && rule_.checkPending()) {
            ctx.setTimerIn(kTimerCheck, 200);   // the boot clock is a little behind: look again shortly
            return;
        }
        if (v == PlugVerdict::Wake) {
            ctx.log("the power is still out 10 s after the unplug: the screen comes on");
            ctx.wakeScreen("unplugged");
        } else if (v == PlugVerdict::StayOff) {
            ctx.log("the power came back within 10 s: the screen stays off");
        }
        releaseDoze(ctx);
    }

    std::string dozeReason(Context&) override { return holding_ ? "an unplug is being checked" : std::string(); }

 private:
    static Ms bootNow(Context& ctx) {
        if (ctx.fakeHw()) return ctx.now();   // the tests' and the E2E's clock
        struct timespec ts;
        if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) return ctx.now();
        return static_cast<Ms>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
    }

    // The power/wakeup nodes of the chargers: device.json's list, else each charger supply's
    // device's node (or the supply's own).
    std::vector<std::string> wakeupNodes(Context& ctx) const {
        std::vector<std::string> nodes;
        for (const json::Value& v : ctx.device()["power"]["charger_wakeup"].elements()) {
            if (v.isString() && v.asString().compare(0, 5, "/sys/") == 0) nodes.push_back(v.asString());
        }
        if (!nodes.empty()) return nodes;
        for (const std::string& c : readSupplies(ctx.sysfs()).chargers) {
            const std::string dir = "/sys/class/power_supply/" + c;
            if (ctx.sysfs().exists(dir + "/device/power/wakeup")) {
                nodes.push_back(dir + "/device/power/wakeup");
            } else if (ctx.sysfs().exists(dir + "/power/wakeup")) {
                nodes.push_back(dir + "/power/wakeup");
            }
        }
        return nodes;
    }

    // Not wakeup_count: the kernel raises that one only for a suspend asked for through
    // /sys/power/wakeup_count, and the session writes /sys/power/state alone.
    static std::string countNode(const std::string& wakeupNode) {
        return wakeupNode.substr(0, wakeupNode.rfind('/')) + "/wakeup_active_count";
    }

    // Before the suspend: the chargers become wakeup sources; their counts are noted.
    void armWakeup(Context& ctx) {
        saved_.clear();
        counts_.clear();
        const SupplyState s = readSupplies(ctx.sysfs());
        if (s.externalPower != rule_.online()) rule_.change(s.externalPower, bootNow(ctx), false, s.percent);
        for (const std::string& node : wakeupNodes(ctx)) {
            std::string was;
            if (!ctx.sysfs().readLine(node, &was)) continue;
            saved_[node] = was;
            std::string err;
            if (was != "enabled" && !ctx.sysfs().write(node, "enabled", &err)) {
                ctx.log("cannot make " + node + " a wakeup source: " + err);
            }
            std::string count;
            int64_t n = 0;
            if (ctx.sysfs().readLine(countNode(node), &count) && parseInt64(count, &n)) counts_[node] = n;
        }
    }

    // After the wake: the nodes back as they were; a plug change while asleep decides the screen.
    void afterWake(Context& ctx) {
        bool countKnown = false;
        bool chargerWoke = false;
        for (const auto& kv : counts_) {
            std::string count;
            int64_t n = 0;
            if (!ctx.sysfs().readLine(countNode(kv.first), &count) || !parseInt64(count, &n)) continue;
            countKnown = true;
            if (n > kv.second) chargerWoke = true;
        }
        for (const auto& kv : saved_) {
            if (kv.second != "enabled") ctx.sysfs().write(kv.first, kv.second);
        }
        saved_.clear();
        counts_.clear();

        // After the counts: a press that came with the charger's interrupt is there by now.
        const bool powerKey = chargerWoke && ctx.powerPressed();
        const SupplyState s = readSupplies(ctx.sysfs());
        if (s.externalPower == rule_.online()) {
            if (!s.externalPower || !chargerWoke || powerKey) return;   // no plug change while asleep
            // Out and back before the device was up: both changes, and a blip never wakes (fix-plugwake-2).
            rule_.change(false, bootNow(ctx), true, s.percent);
            act(ctx, rule_.change(true, bootNow(ctx), true, s.percent), true, /*inWake=*/true);
            return;
        }
        if (!chargerWoke || powerKey) {
            // Something else woke the device (the power key, the lid), or no count tells: the screen
            // comes on as usual. Only a charger's count that rose, with Power not pressed, keeps a
            // wake dark.
            rule_.change(s.externalPower, bootNow(ctx), false, s.percent);
            ctx.log(std::string(s.externalPower ? "plugged in" : "unplugged") + " while asleep; " +
                    (powerKey     ? "Power was pressed too"
                     : countKnown ? "the device woke for something else"
                                  : "the device woke for a reason no wakeup_active_count tells"));
            return;
        }
        const PlugVerdict v = rule_.change(s.externalPower, bootNow(ctx), true, s.percent);
        act(ctx, v, s.externalPower, /*inWake=*/true);
    }

    void act(Context& ctx, PlugVerdict v, bool online, bool inWake) {
        const std::string what = online ? "plug-in" : "unplug";
        switch (v) {
            case PlugVerdict::None:
                break;
            case PlugVerdict::Wake:
                ctx.log(what + ": the screen comes on");
                if (!inWake) ctx.wakeScreen(what);   // a wake lights it by itself
                break;
            case PlugVerdict::StayOff:
                ctx.log(what + ": the screen stays off (" +
                        (online ? "the power was out less than 20 s, or a full battery's source came back"
                                : "a full battery, or the power was in less than 20 s") +
                        ")");
                if (inWake) ctx.keepScreenOff(what + " inside the window");
                break;
            case PlugVerdict::CheckLater:
                ctx.log(what + ": the screen comes on if the power is still out in 10 s");
                if (inWake) ctx.keepScreenOff(what + ", checked again in 10 s");
                holding_ = true;
                ctx.setTimer(kTimerCheck, ctx.now() + rule_.config().unplugWaitMs);
                ctx.dozeReasonChanged();
                return;
        }
        // Nothing waits any more: a doze held for an earlier unplug ends (a blip came back).
        if (!rule_.checkPending()) releaseDoze(ctx);
    }

    void releaseDoze(Context& ctx) {
        ctx.cancelTimer(kTimerCheck);
        if (!holding_) return;
        holding_ = false;
        ctx.dozeReasonChanged();
    }

    bool enabled_ = true;
    PlugWakeRule rule_;
    std::string powerState_;
    std::map<std::string, std::string> saved_;   // wakeup node -> its value before the sleep
    std::map<std::string, int64_t> counts_;      // wakeup node -> its wakeup_active_count before the sleep
    bool holding_ = false;                       // the doze reason while an unplug is checked
};

}  // namespace

std::unique_ptr<Module> makePlugWakeModule() { return std::unique_ptr<Module>(new PlugWakeModule()); }

}  // namespace session
}  // namespace thimsy
