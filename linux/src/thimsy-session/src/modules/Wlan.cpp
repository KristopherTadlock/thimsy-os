// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Wlan.h"

#include <string>
#include <utility>
#include <vector>

#include "core/LateDrivers.h"
#include "core/UsbWifi.h"
#include "io/Proc.h"
#include "io/Sysfs.h"
#include "thimsy/boot_marks.h"
#include "thimsy/config.h"
#include "thimsy/uevent.h"

namespace thimsy {
namespace session {
namespace {

constexpr int kLookTimer = 1;
constexpr int kScanTimer = 2;
constexpr int kFollowTimer = 3;

constexpr const char* kToolsLog = "/run/thimsy/log/session-tools.log";

bool isWlan(const std::string& name) { return name.compare(0, 4, "wlan") == 0; }

// D30net's own test for the interface it starts: /sys/class/net/wlan*.
bool hasInterface(Context& ctx) {
    for (const std::string& n : ctx.sysfs().list("/sys/class/net")) {
        if (isWlan(n)) return true;
    }
    return false;
}

class WlanModule : public Module {
 public:
    const char* name() const override { return "Wlan"; }

    void declare(Declarations& d) override {
        d.uevents("net").uevents("usb").watch(bootmarks::kDeferredDoneKey);
    }

    bool start(Context& ctx) override {
        if (present(ctx)) {
            publish(ctx, true);
        } else {
            ctx.setTimerIn(kLookTimer, wlan::kSettleMs);
        }
        // The session opens its uevents after the modules start: a look from its loop misses nothing.
        ctx.setTimerIn(kScanTimer, 0);
        return true;
    }

    void stop(Context& ctx) override {
        ctx.cancelTimer(kLookTimer);
        ctx.cancelTimer(kScanTimer);
        ctx.cancelTimer(kFollowTimer);
    }

    void onUevent(Context& ctx, const Uevent& ev) override {
        if (ev.subsystem == "usb") {
            if (ev.action == "add" && ev.devtype == "usb_interface") loadDriver(ctx, ev.get("MODALIAS"));
            return;
        }
        if (isWlan(ev.get("INTERFACE")) && (ev.action == "add" || ev.action == "remove"))
            ctx.setTimerIn(kFollowTimer, wlan::kFollowMs);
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

    void onKeyChanged(Context& ctx, const std::string& /*key*/, const std::string& /*value*/) override {
        if (waiting_) follow(ctx);
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kScanTimer) {
            scan(ctx);
            // A session started again after the boot: an interface may have come or gone meanwhile.
            if (booted(ctx)) follow(ctx);
            return;
        }
        if (id == kFollowTimer) {
            follow(ctx);
            return;
        }
        if (id != kLookTimer) return;
        const bool on = present(ctx);
        if (!on && lateDriversPending(ctx.sysfs())) {
            // The built-in chip's slot has no power yet: a long time before the menu (a first start,
            // the charger's screen) is no answer.
            ctx.setTimerIn(kLookTimer, wlan::kSettleMs);
            return;
        }
        if (!on) none_ = true;
        publish(ctx, on);
    }

 private:
    static bool present(Context& ctx) {
        return hasInterface(ctx) || !ctx.sysfs().list("/sys/bus/sdio/devices").empty();
    }

    // rcD has finished, D30net with it.
    static bool booted(Context& ctx) { return ctx.store().get(bootmarks::kDeferredDoneKey) == "1"; }

    void follow(Context& ctx) {
        waiting_ = !booted(ctx);
        if (waiting_ || ctx.store().get(wlan::kSwitchKey) != "1") return;
        ctx.request("wifi:follow");
    }

    // The USB interfaces that are there and have no driver.
    void scan(Context& ctx) {
        const std::string dir = "/sys/bus/usb/devices";
        for (const std::string& n : ctx.sysfs().list(dir)) {
            const std::string at = dir + "/" + n;
            std::string modalias;
            if (ctx.sysfs().exists(at + "/driver") || !ctx.sysfs().readLine(at + "/modalias", &modalias)) continue;
            loadDriver(ctx, modalias);
        }
    }

    void loadDriver(Context& ctx, const std::string& modalias) {
        if (!usbwifi::isUsbModalias(modalias)) return;
        if (!aliasesRead_) {
            aliasesRead_ = true;
            std::string release, text;
            if (ctx.sysfs().readLine("/proc/sys/kernel/osrelease", &release) &&
                ctx.sysfs().readAll("/lib/modules/" + release + "/modules.alias", &text))
                aliases_ = usbwifi::parseAliases(text);
        }
        for (const std::string& module : usbwifi::driversFor(aliases_, modalias)) {
            if (ctx.sysfs().exists("/sys/module/" + module)) continue;   // the kernel binds it itself
            ctx.log("a USB Wi-Fi stick (" + modalias + "): loading " + module);
            SpawnSpec s;
            s.argv = {ctx.tool("modprobe"), module};
            s.logFile = ctx.path(kToolsLog);
            ctx.spawn(std::move(s), [&ctx, module](pid_t, int status) {
                const int code = exitCodeOf(status);
                if (code != 0) ctx.log("modprobe " + module + " failed (" + std::to_string(code) + ")");
            });
        }
    }

    void publish(Context& ctx, bool on) {
        const std::string v = on ? "1" : "0";
        if (ctx.store().get(wlan::kKey) == v) return;
        ctx.store().set(wlan::kKey, v);
        ctx.log(on ? "Wi-Fi is there" : "no Wi-Fi on this device");
    }

    bool none_ = false;   // a look found no Wi-Fi: what appears after it was plugged in
    bool waiting_ = false;       // an interface came or went before the boot's scripts had finished
    bool aliasesRead_ = false;   // the kernel's modules do not change while it runs
    std::vector<usbwifi::Alias> aliases_;
};

}  // namespace

std::unique_ptr<Module> makeWlanModule() { return std::unique_ptr<Module>(new WlanModule()); }

}  // namespace session
}  // namespace thimsy
