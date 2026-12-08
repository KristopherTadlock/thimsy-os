// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Clock.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/rtc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <utility>
#include <vector>

#include "io/Proc.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace systime {

bool parseEpochMs(const std::string& text, int64_t* out) {
    if (text.empty() || text.size() > 15) return false;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
    }
    const long long v = strtoll(text.c_str(), nullptr, 10);
    if (v < kMinEpochMs || v >= kMaxEpochMs) return false;
    *out = static_cast<int64_t>(v);
    return true;
}

std::string utcText(int64_t epochSec) {
    const time_t t = static_cast<time_t>(epochSec);
    struct tm tm;
    if (gmtime_r(&t, &tm) == nullptr) return {};
    char buf[32];
    snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
             tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

namespace {

int64_t realtimeMs() {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

class DeviceBackend : public Backend {
 public:
    explicit DeviceBackend(std::string rtc) : rtc_(std::move(rtc)) {}

    bool setSystemMs(int64_t epochMs, std::string* err) override {
        struct timespec ts;
        ts.tv_sec = static_cast<time_t>(epochMs / 1000);
        ts.tv_nsec = static_cast<long>((epochMs % 1000) * 1000000);
        if (clock_settime(CLOCK_REALTIME, &ts) != 0) {
            if (err) *err = std::string("clock_settime: ") + strerror(errno);
            return false;
        }
        return true;
    }

    int64_t systemMs() const override { return realtimeMs(); }

    // The RTC keeps UTC (the kernel's RTC_HCTOSYS reads it as UTC; Android's alarm HAL writes UTC).
    bool writeRtc(int64_t epochSec, std::string* err) override {
        const time_t t = static_cast<time_t>(epochSec);
        struct tm tm;
        if (gmtime_r(&t, &tm) == nullptr) {
            if (err) *err = "bad time";
            return false;
        }
        struct rtc_time rt;
        memset(&rt, 0, sizeof rt);
        rt.tm_sec = tm.tm_sec;
        rt.tm_min = tm.tm_min;
        rt.tm_hour = tm.tm_hour;
        rt.tm_mday = tm.tm_mday;
        rt.tm_mon = tm.tm_mon;
        rt.tm_year = tm.tm_year;
        rt.tm_wday = tm.tm_wday;
        rt.tm_yday = tm.tm_yday;
        rt.tm_isdst = 0;
        const int fd = open(rtc_.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            if (err) *err = rtc_ + ": " + strerror(errno);
            return false;
        }
        const int rc = ioctl(fd, RTC_SET_TIME, &rt);
        const int saved = errno;
        close(fd);
        if (rc != 0) {
            if (err) *err = std::string("RTC_SET_TIME: ") + strerror(saved);
            return false;
        }
        return true;
    }

 private:
    std::string rtc_;
};

class FakeBackend : public Backend {
 public:
    explicit FakeBackend(const Sysfs& root) : root_(root) {}

    bool setSystemMs(int64_t epochMs, std::string* err) override {
        return write("/run/fake-hw/clock", std::to_string(epochMs) + "\n", err);
    }

    int64_t systemMs() const override {
        std::string text;
        int64_t v = 0;
        if (root_.readLine("/run/fake-hw/clock", &text) && parseInt64(text, &v) && v > 0) return v;
        return realtimeMs();
    }

    bool writeRtc(int64_t epochSec, std::string* err) override {
        return write("/run/fake-hw/rtc", utcText(epochSec) + "\n", err);
    }

 private:
    bool write(const std::string& abs, const std::string& text, std::string* err) {
        makeDirs(root_.path("/run/fake-hw"));
        AtomicWriteOptions opts;
        opts.durable = false;
        return writeFileAtomic(root_.path(abs), text, opts, err);
    }

    Sysfs root_;
};

}  // namespace

std::unique_ptr<Backend> makeDeviceBackend(const std::string& rtcPath) {
    return std::unique_ptr<Backend>(new DeviceBackend(rtcPath));
}

std::unique_ptr<Backend> makeFakeBackend(const Sysfs& root) { return std::unique_ptr<Backend>(new FakeBackend(root)); }

}  // namespace systime

namespace {

constexpr const char* kDeferredLog = "/run/thimsy/log/deferred.log";

class ClockModule : public Module {
 public:
    const char* name() const override { return "Clock"; }

    void declare(Declarations& d) override { d.verb("set-time:").verb("sync-time").watch(systime::kNtpKey); }

    bool start(Context& ctx) override {
        backend_ = ctx.fakeHw() ? systime::makeFakeBackend(ctx.sysfs()) : systime::makeDeviceBackend(systime::kRtcDevice);
        ntpOn_ = ctx.store().get(systime::kNtpKey) != "0";
        return true;
    }

    // The time NTP kept goes into the RTC before the power goes (the session stops at power-off).
    void stop(Context& ctx) override {
        if (!ntpOn_ || !backend_) return;
        std::string err;
        if (!backend_->writeRtc(backend_->systemMs() / 1000, &err)) ctx.log("RTC not written at stop: " + err);
    }

    std::string onRequest(Context& ctx, const Request& r) override {
        if (r.name == "set-time:") return setTime(ctx, r.arg);
        if (r.name == "sync-time") {
            if (!r.arg.empty()) return "error:sync-time takes no argument";
            if (!syncing_ && !startSync(ctx)) return "error:cannot run D40time";
            waiters_.push_back(r);
            return "";
        }
        return "error:not handled";
    }

    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override {
        if (key != systime::kNtpKey) return;
        const bool on = value != "0";
        if (on == ntpOn_) return;
        ntpOn_ = on;
        ctx.log(std::string("Set via Internet ") + (on ? "on: starting ntpd" : "off: stopping ntpd"));
        wanted_ = on ? "start" : "stop";
        if (!daemonRunning_) runDaemonScript(ctx);
    }

 private:
    std::string setTime(Context& ctx, const std::string& arg) {
        int64_t ms = 0;
        if (!systime::parseEpochMs(arg, &ms)) return "error:bad time '" + arg + "'";
        std::string err;
        if (!backend_->setSystemMs(ms, &err)) {
            ctx.log("set-time: " + err);
            return "error:" + err;
        }
        ctx.log("clock set to " + systime::utcText(ms / 1000) + " UTC");
        if (!backend_->writeRtc(ms / 1000, &err)) {
            // The system clock is set; only the next boot would lose it.
            ctx.log("RTC not written: " + err);
            ctx.kmsg("set-time: RTC not written: " + err);
        }
        return "ok";
    }

    bool startSync(Context& ctx) {
        SpawnSpec s;
        s.argv = {ctx.path(systime::kTimeScript), "sync"};
        s.logFile = ctx.path(kDeferredLog);
        const pid_t pid = ctx.spawn(s, [this, &ctx](pid_t, int status) { syncDone(ctx, exitCodeOf(status)); });
        if (pid < 0) return false;
        syncing_ = true;
        ctx.log("sync-time: one NTP exchange");
        return true;
    }

    void syncDone(Context& ctx, int code) {
        syncing_ = false;
        std::string result = "ok";
        if (code == 0) {
            std::string err;
            if (!backend_->writeRtc(backend_->systemMs() / 1000, &err)) ctx.log("sync-time: RTC not written: " + err);
            ctx.log("sync-time: the clock is " + systime::utcText(backend_->systemMs() / 1000) + " UTC");
        } else if (code == 1) {
            result = "error:no time server answered";
        } else {
            result = "error:D40time sync exited " + std::to_string(code);
        }
        if (code != 0) ctx.log("sync-time: " + result.substr(6));
        std::vector<Request> waiting;
        waiting.swap(waiters_);
        for (const Request& w : waiting) ctx.answer(w, result);
    }

    void runDaemonScript(Context& ctx) {
        const std::string action = wanted_;
        SpawnSpec s;
        s.argv = {ctx.path(systime::kTimeScript), action};
        s.logFile = ctx.path(kDeferredLog);
        daemonRunning_ = true;
        const pid_t pid = ctx.spawn(s, [this, &ctx, action](pid_t, int status) {
            daemonRunning_ = false;
            const int code = exitCodeOf(status);
            if (code != 0) ctx.log("D40time " + action + " exited " + std::to_string(code));
            if (wanted_ != action) runDaemonScript(ctx);   // the switch moved again meanwhile
        });
        if (pid < 0) {
            daemonRunning_ = false;
            ctx.log("could not run D40time " + action);
        }
    }

    std::unique_ptr<systime::Backend> backend_;
    bool ntpOn_ = true;
    bool syncing_ = false;
    std::vector<Request> waiters_;
    bool daemonRunning_ = false;
    std::string wanted_;   // the daemon script's newest action: start or stop
};

}  // namespace

std::unique_ptr<Module> makeClockModule() { return std::unique_ptr<Module>(new ClockModule()); }

}  // namespace session
}  // namespace thimsy
