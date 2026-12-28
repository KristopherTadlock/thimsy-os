// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Radios.h"

#include <signal.h>
#include <sys/stat.h>

#include <deque>
#include <string>
#include <utility>

#include "core/RadioVerbs.h"
#include "thimsy/boot_marks.h"

namespace thimsy {
namespace session {
namespace {

constexpr const char* kToolsLog = "/run/thimsy/log/session-tools.log";
constexpr int kTimeoutTimer = 1;

bool isDir(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool isFile(const std::string& path) {
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

class RadiosModule : public Module {
 public:
    const char* name() const override { return "Radios"; }

    void declare(Declarations& d) override { d.verb("wifi:").verb("bt:").uevents("net"); }

    // A wlan interface came (its driver loaded late, or started again): D30net waited 5 s for one at
    // most. Before Nano's first frame rcD has still to run it. A start that finds wpa_supplicant
    // running does nothing.
    void onUevent(Context& ctx, const Uevent& ev) override {
        if (ev.action != "add" || !radios::wifiName(baseName(ev.devpath))) return;
        if (ctx.store().get(radios::kFirstFrameKey) != "1" && ctx.store().get(bootmarks::kDeferredDoneKey) != "1")
            return;
        if (ctx.store().get(radios::kWifiSwitchKey) != "1") return;
        ctx.log(baseName(ev.devpath) + " appeared, and Wi-Fi is on");
        Pending p;
        p.asked = false;
        p.job.kind = radios::Job::Kind::WifiOn;
        queue_.push_back(p);
        if (!running_) next(ctx);
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        radios::Job job;
        std::string err;
        if (!radios::parse(r.name, r.arg, &job, &err)) return "error:" + err;
        if (job.kind == radios::Job::Kind::WifiApply &&
            !isDir(ctx.path("/sys/class/net/" + job.iface + "/wireless")))
            return "error:not a wireless interface";
        // An image without Bluetooth has no D35bluetooth either: the script's own answer for that.
        if ((job.kind == radios::Job::Kind::BtOn || job.kind == radios::Job::Kind::BtOff) &&
            !isFile(ctx.path(radios::kBtScript)))
            return job.kind == radios::Job::Kind::BtOn ? "error:none" : "ok";
        queue_.push_back(Pending{r, job, true});
        if (!running_) next(ctx);
        return "";
    }

    void onTimer(Context& ctx, int id) override {
        if (id != kTimeoutTimer || !running_) return;
        ctx.log(radios::describe(current_.job) + ": still running after " +
                std::to_string(radios::kScriptMs / 1000) + " s; ended");
        // A fake pid under --fake-hw names no real process group of ours.
        if (!ctx.fakeHw() && pid_ > 1) ::kill(-pid_, SIGKILL);
        finish(ctx, -1, true);
    }

    void stop(Context& ctx) override {
        for (const Pending& p : queue_) reply(ctx, p, "error:the session is stopping");
        queue_.clear();
    }

 private:
    struct Pending {
        Request request;
        radios::Job job;
        bool asked = true;   // by Nano, which gets an answer; false: the module's own
    };

    static std::string baseName(const std::string& path) { return path.substr(path.rfind('/') + 1); }

    static void reply(Context& ctx, const Pending& p, const std::string& result) {
        if (p.asked) ctx.answer(p.request, result);
    }

    void next(Context& ctx) {
        while (!queue_.empty()) {
            current_ = queue_.front();
            queue_.pop_front();
            SpawnSpec s;
            s.argv = radios::argvFor(current_.job, ctx.path(""));
            s.logFile = ctx.path(kToolsLog);
            running_ = true;
            const unsigned gen = ++gen_;
            const pid_t pid = ctx.spawn(s, [this, &ctx, gen](pid_t, int status) {
                // A script ended after its time ran out was answered then.
                if (gen != gen_ || !running_) return;
                finish(ctx, exitCodeOf(status), false);
            });
            if (pid < 0) {
                running_ = false;
                ctx.log(radios::describe(current_.job) + ": could not start the script");
                reply(ctx, current_, radios::resultFor(current_.job, -1, false));
                continue;
            }
            pid_ = pid;
            ctx.setTimerIn(kTimeoutTimer, radios::kScriptMs);
            ctx.log(radios::describe(current_.job));
            return;
        }
    }

    void finish(Context& ctx, int code, bool timedOut) {
        ctx.cancelTimer(kTimeoutTimer);
        running_ = false;
        pid_ = -1;
        const std::string result = radios::resultFor(current_.job, code, timedOut);
        if (result != "ok" && !timedOut) ctx.log(radios::describe(current_.job) + ": " + result.substr(6));
        reply(ctx, current_, result);
        next(ctx);
    }

    std::deque<Pending> queue_;
    Pending current_;
    bool running_ = false;
    pid_t pid_ = -1;
    unsigned gen_ = 0;
};

}  // namespace

std::unique_ptr<Module> makeRadiosModule() { return std::unique_ptr<Module>(new RadiosModule()); }

}  // namespace session
}  // namespace thimsy
