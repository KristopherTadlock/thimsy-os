// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Charge.h"

#include <signal.h>
#include <sys/types.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include "io/Proc.h"
#include "io/Sysfs.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {

const char kKeyBootReason[] = "sys.thimsy.boot.reason";
const char kKeyChargeState[] = "sys.thimsy.charge.state";
const char kChargePidFile[] = "/run/thimsy/charge.pid";
const char kChargeTool[] = "/usr/bin/thimsy-charge";

namespace {

constexpr const char* kChargeLog = "/run/thimsy/log/charge.log";
constexpr const char* kProgramName = "thimsy-charge";   // its /proc/<pid>/comm

std::string trimmed(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

}  // namespace

ChargeEnd chargeEndFor(int waitStatus) {
    return exitCodeOf(waitStatus) == kChargeExitPowerOff ? ChargeEnd::PowerOff : ChargeEnd::Boot;
}

std::vector<std::string> chargeArgv(const std::string& tool, const json::Value& device, bool suspend) {
    std::vector<std::string> argv = {tool};
    const json::Value& rot = device["panel"]["rotation"];
    if (rot.isInt()) {
        const int64_t r = rot.asInt();
        if (r == 0 || r == 90 || r == 180 || r == 270) {
            argv.push_back("--rotation");
            argv.push_back(std::to_string(r));
        }
    }
    const std::string key = device["power"]["key"]["match"]["name"].asString("");
    if (!key.empty()) {
        argv.push_back("--power-key");
        argv.push_back(key);
    }
    if (suspend) argv.push_back("--suspend");
    return argv;
}

namespace {

class ChargeModule : public Module {
 public:
    const char* name() const override { return "Charge"; }

    bool start(Context& ctx) override {
        if (ctx.store().get(kKeyBootReason) != "charger") return true;   // every other boot
        const std::string state = ctx.store().get(kKeyChargeState);
        if (state == "boot" || state == "poweroff") {
            ctx.log("the charge screen of this boot ended (" + state + "): nothing to do");
            return true;
        }
        stopLeftover(ctx);
        ctx.kmsg("a charger switched the device on: the charge screen instead of Nano");
        // Nano has not started yet, so onLaunchReady comes before this returns.
        const std::string why = ctx.holdNanoForLaunch();
        if (!why.empty()) {
            ctx.log("cannot hold Nano for the charge screen (" + why + "): booting on");
            ctx.store().set(kKeyChargeState, "boot");
        }
        return true;
    }

    void stop(Context& ctx) override {
        if (pid_ <= 0) return;
        // The session is stopping (rcK): the screen goes with it.
        if (isChargeScreen(ctx, pid_)) kill(pid_, SIGTERM);
        pid_ = 0;
    }

    void onLaunchReady(Context& ctx) override {
        SpawnSpec s;
        s.argv = chargeArgv(ctx.tool(kChargeTool), ctx.device(), kChargeSuspend);
        s.logFile = ctx.path(kChargeLog);
        Context* c = &ctx;
        const pid_t pid = ctx.spawn(s, [this, c](pid_t p, int status) { exited(*c, p, status); });
        if (pid <= 0) {
            // Not from here: onLaunchReady runs inside start(), before the session has started its
            // supervisor, so ending the launch now would spawn Nano too early. The timer ends it
            // from the session's loop, after the supervisor's start.
            ctx.setTimerIn(kTimerBootOn, 0);
            return;
        }
        pid_ = pid;
        std::string err;
        if (!writeFileAtomic(ctx.path(kChargePidFile), std::to_string(pid) + "\n", AtomicWriteOptions{0644, false},
                             &err)) {
            ctx.log("cannot write " + std::string(kChargePidFile) + ": " + err);
        }
        ctx.store().set(kKeyChargeState, "charging");
        ctx.kmsg("charge screen started (" + std::to_string(pid) + ")");
    }

    void onTimer(Context& ctx, int id) override {
        if (id == kTimerBootOn) boot(ctx, "thimsy-charge did not start");
    }

 private:
    static constexpr int kTimerBootOn = 1;   // thimsy-charge did not start: boot on from the loop

    // The program a pid names is thimsy-charge (a pid file of an earlier session may name another
    // process by now).
    static bool isChargeScreen(Context& ctx, pid_t pid) {
        std::string comm;
        return pid > 1 && ctx.sysfs().readLine("/proc/" + std::to_string(pid) + "/comm", &comm) &&
               trimmed(comm) == kProgramName;
    }

    // A session that starts again while an earlier one's charge screen runs: that screen holds the
    // panel and the power key, so it goes first. SIGKILL: it has nothing to save; the new one waits
    // for the display to be free (thimsy-charge retries the panel for 2 s).
    void stopLeftover(Context& ctx) {
        const pid_t old = readPidFile(ctx.path(kChargePidFile));
        if (old > 1 && isChargeScreen(ctx, old)) {
            ctx.log("stopping the charge screen an earlier session started (" + std::to_string(old) + ")");
            kill(old, SIGKILL);
        }
        unlink(ctx.path(kChargePidFile).c_str());
    }

    void exited(Context& ctx, pid_t pid, int status) {
        if (pid != pid_) return;
        pid_ = 0;
        unlink(ctx.path(kChargePidFile).c_str());
        const int code = exitCodeOf(status);
        if (chargeEndFor(status) == ChargeEnd::PowerOff) {
            ctx.store().set(kKeyChargeState, "poweroff");
            ctx.kmsg("the charger was unplugged: powering off");
            // The orderly power-off; Nano stays held, so nothing starts meanwhile.
            ctx.request("poweroff");
            return;
        }
        if (code == kChargeExitBoot) {
            boot(ctx, "Power held");
        } else {
            boot(ctx, code < 0 ? std::string("thimsy-charge died") : "thimsy-charge exited " + std::to_string(code));
        }
    }

    // The normal boot goes on: Nano starts (the supervisor's launch ends), then at its first frame
    // the deferred services.
    void boot(Context& ctx, const std::string& why) {
        ctx.store().set(kKeyChargeState, "boot");
        ctx.kmsg("charge screen over (" + why + "): starting Nano");
        ctx.launchEnded();
    }

    pid_t pid_ = 0;
};

}  // namespace

std::unique_ptr<Module> makeChargeModule() { return std::unique_ptr<Module>(new ChargeModule()); }

}  // namespace session
}  // namespace thimsy
