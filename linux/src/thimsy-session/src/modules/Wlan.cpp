// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Wlan.h"

#include <string>

#include "io/Sysfs.h"
#include "thimsy/config.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {
namespace {

constexpr int kLookTimer = 1;

// D30net's own test for the interface it starts: /sys/class/net/wlan*.
bool hasInterface(Context& ctx) {
    for (const std::string& n : ctx.sysfs().list("/sys/class/net")) {
        if (n.compare(0, 4, "wlan") == 0) return true;
    }
    return false;
}

class WlanModule : public Module {
 public:
    const char* name() const override { return "Wlan"; }

    void declare(Declarations& d) override { d.uevents("net"); }

    bool start(Context& ctx) override {
        if (present(ctx)) {
            publish(ctx, true);
        } else {
            ctx.setTimerIn(kLookTimer, wlan::kSettleMs);
        }
        return true;
    }

    void stop(Context& ctx) override { ctx.cancelTimer(kLookTimer); }

    void onUevent(Context& ctx, const Uevent& ev) override {
        if (ev.action == "remove") {
            // Looked at once it has settled. The first look may still be waiting: it is moved.
            if ((none_ || ctx.timerSet(kLookTimer)) && !hasInterface(ctx))
                ctx.setTimerIn(kLookTimer, wlan::kSettleMs);
            return;
        }
        if (!hasInterface(ctx)) return;   // lo, a USB network, a wired adapter
        ctx.cancelTimer(kLookTimer);
        publish(ctx, true);
    }

    void onTimer(Context& ctx, int id) override {
        if (id != kLookTimer) return;
        const bool on = present(ctx);
        if (!on) none_ = true;
        publish(ctx, on);
    }

 private:
    static bool present(Context& ctx) {
        return hasInterface(ctx) || !ctx.sysfs().list("/sys/bus/sdio/devices").empty();
    }

    void publish(Context& ctx, bool on) {
        const std::string v = on ? "1" : "0";
        if (ctx.store().get(wlan::kKey) == v) return;
        ctx.store().set(wlan::kKey, v);
        ctx.log(on ? "Wi-Fi is there" : "no Wi-Fi on this device");
    }

    bool none_ = false;   // a look found no Wi-Fi: what appears after it was plugged in
};

}  // namespace

std::unique_ptr<Module> makeWlanModule() { return std::unique_ptr<Module>(new WlanModule()); }

}  // namespace session
}  // namespace thimsy
