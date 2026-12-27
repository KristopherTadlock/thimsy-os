// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/SleepLog.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <string>

#include "io/Proc.h"

namespace thimsy {
namespace session {
namespace {

// Before the suspend the line has to be on the card; after it the screen comes first.
constexpr int kBeforeWaitMs = 3000;
constexpr int kAfterWaitMs = 500;

double seconds(clockid_t clock) {
    struct timespec ts;
    if (clock_gettime(clock, &ts) != 0) return 0;
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
}

std::string decimal(double v, int digits) {
    char buf[48];
    snprintf(buf, sizeof buf, "%.*f", digits, v);
    return buf;
}

}  // namespace

std::string wakeReason(const Sysfs& sysfs) {
    std::string irq;
    int64_t n = 0;
    if (!sysfs.readLine("/sys/power/pm_wakeup_irq", &irq) || !parseInt64(irq, &n) || n <= 0) return "";
    std::string actions;
    sysfs.readLine("/sys/kernel/irq/" + std::to_string(n) + "/actions", &actions);
    return "irq " + std::to_string(n) + (actions.empty() ? "" : " (" + actions + ")");
}

std::string suspendFailure(const Sysfs& sysfs) {
    std::string dev, step;
    sysfs.readLine("/sys/power/suspend_stats/last_failed_dev", &dev);
    sysfs.readLine("/sys/power/suspend_stats/last_failed_step", &step);
    if (dev.empty() && step.empty()) return "";
    return "stopped at device '" + dev + "', step '" + step + "'";
}

void SleepLog::start(const Sysfs& sysfs, bool on) {
    sysfs_ = sysfs;
    on_ = on;
    open_ = false;
}

void SleepLog::beforeSuspend(const std::string& state) {
    if (!on_) return;
    std::string mode;
    sysfs_.readLine("/sys/power/mem_sleep", &mode);
    open_ = true;
    waitFor(mark("suspend: " + state + ", mem_sleep " + (mode.empty() ? "unknown" : mode)), kBeforeWaitMs);
    beganBoot_ = seconds(CLOCK_BOOTTIME);   // after the line, whose fsync is no sleep
}

void SleepLog::resumed(const std::string& error) {
    if (!open_) return;
    std::string text = "resumed after " + decimal(seconds(CLOCK_BOOTTIME) - beganBoot_, 1) + " s: ";
    if (!error.empty()) {
        const std::string where = suspendFailure(sysfs_);
        text += "it did not sleep, " + error + (where.empty() ? "" : ", " + where);
    } else {
        const std::string why = wakeReason(sysfs_);
        text += why.empty() ? "the kernel does not say what woke it" : "woken by " + why;
    }
    resumedChild_ = mark(text);   // not waited for: the backlight is next
}

void SleepLog::screen(const std::string& keptDark) {
    if (!open_) return;
    open_ = false;
    std::string text = "screen:";
    if (!keptDark.empty()) {
        text += " " + keptDark;
    } else {
        for (const std::string& bl : sysfs_.backlights()) {
            std::string level;
            sysfs_.readLine(bl + "/brightness", &level);
            text += " " + bl.substr(bl.rfind('/') + 1) + " at " + (level.empty() ? "?" : level);
        }
    }
    waitFor(resumedChild_, kAfterWaitMs);
    resumedChild_ = 0;
    waitFor(mark(text), kAfterWaitMs);
}

void SleepLog::waitFor(pid_t pid, int waitMs) {
    int status = 0;
    if (pid > 0) waitChild(pid, waitMs, &status);   // one that takes longer is the session's reap's
}

pid_t SleepLog::mark(const std::string& text) {
    const int k = open(sysfs_.path("/dev/kmsg").c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
    if (k >= 0) {
        const std::string line = "thimsy-session: sleep: " + text + "\n";
        const ssize_t n = write(k, line.data(), line.size());
        (void)n;
        close(k);
    }
    const std::string dir = sysfs_.path(kSleepLogDir);
    struct stat st;
    if (lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid()) return 0;
    const std::string path = dir + "/" + kSleepLogName;
    // The clock of session.log and of the kernel's log.
    const std::string line = decimal(seconds(CLOCK_MONOTONIC), 3) + " " + text + "\n";
    const pid_t pid = fork();
    if (pid < 0) return 0;
    if (pid == 0) {
        // System calls only from here. A child stuck on the card must not hold the session's sockets.
        for (int fd = 3; fd < 1024; ++fd) close(fd);
        const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
        const bool ok = fd >= 0 && write(fd, line.data(), line.size()) == static_cast<ssize_t>(line.size()) &&
                        fsync(fd) == 0;
        const int d = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);   // the new name too
        if (d >= 0) fsync(d);
        _exit(ok ? 0 : 1);
    }
    return pid;
}

}  // namespace session
}  // namespace thimsy
