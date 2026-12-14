// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Doze.h"

#include <memory>
#include <string>

#include "core/AudioRoute.h"
#include "core/DisplayRoute.h"
#include "modules/Battery.h"
#include "thimsy/json.h"
#include "thimsy/padd_protocol.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {

namespace {

namespace pp = thimsy::padd;

class DozeModule : public Module {
 public:
    const char* name() const override { return "Doze"; }

    void declare(Declarations& d) override {
        d.verb(pp::kDockWakeVerb)
            .uevents("power_supply")
            .watch(kKeyDisplayHdmi)
            .watch(kKeyDisplayDocked)
            .watch(pp::kPowerStateKey);
    }

    bool start(Context& ctx) override {
        const json::Value& on = ctx.device()["power"]["dock_wake"];
        enabled_ = !(on.isBool() && !on.asBool());
        if (!enabled_) ctx.log("off (device.json power.dock_wake is false)");
        powered_ = readSupplies(ctx.sysfs()).externalPower;
        readKeys(ctx);
        holding_ = enabled_ && DockDoze::holds(docked_, powered_);
        publish(ctx, true);
        return true;
    }

    void onKeyChanged(Context& ctx, const std::string&, const std::string&) override {
        readKeys(ctx);
        update(ctx);
    }

    void onUevent(Context& ctx, const Uevent&) override {
        powered_ = readSupplies(ctx.sysfs()).externalPower;
        update(ctx);
    }

    std::string dozeReason(Context&) override {
        return holding_ ? "docked on outside power: a controller's button wakes it" : std::string();
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        if (!r.arg.empty()) return "error:wake takes no argument";
        if (!sleeping_) return "ok";   // awake already: nothing to end
        ctx.log("a controller's button: the screen comes on");
        ctx.wakeScreen("a controller's button while docked");
        return "ok";
    }

 private:
    void readKeys(Context& ctx) {
        docked_ = ctx.store().get(kKeyDisplayHdmi) == "1" || ctx.store().get(kKeyDisplayDocked) == "1";
        sleeping_ = ctx.store().get(pp::kPowerStateKey) == "sleeping";
    }

    void update(Context& ctx) {
        const bool holding = enabled_ && DockDoze::holds(docked_, powered_);
        if (holding != holding_) {
            holding_ = holding;
            ctx.log(holding ? "docked on outside power: a sleep dozes, so a controller's button can wake it"
                            : std::string(docked_ ? "on battery" : "undocked") + ": a sleep suspends");
            ctx.dozeReasonChanged();   // a doze held only for the dock ends in the suspend
        }
        publish(ctx, false);
    }

    void publish(Context& ctx, bool force) {
        const bool idle = holding_ && sleeping_;
        if (!force && idle == published_) return;
        published_ = idle;
        ctx.store().set(pp::kDockIdleKey, idle ? "1" : "0");
    }

    bool enabled_ = true;
    bool docked_ = false;
    bool powered_ = false;
    bool sleeping_ = false;
    bool holding_ = false;
    bool published_ = false;
};

}  // namespace

std::unique_ptr<Module> makeDozeModule() { return std::unique_ptr<Module>(new DozeModule()); }

}  // namespace session
}  // namespace thimsy
