// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Where a sleep stopped (development images only). A device that does not wake is switched off by its
// power key, and the session's log, in RAM, is gone. So three lines go to the card as they happen, in
// /storage/.bootlog/sleep.txt: just before the write that suspends, straight after it returns, and
// once the screen's light is back. S00devlog keeps the file with the next start's logs and says when
// its last line is not the screen's. The folder is S00devlog's (root's, 0700); without it, as on a
// release image, nothing is written.
//
// Each line is written and fsynced by a child the session waits for only so long: after a bad resume
// the card may not answer, and the line must not keep the screen dark.
#pragma once

#include <string>

#include "io/Sysfs.h"

namespace thimsy {
namespace session {

constexpr const char* kSleepLogDir = "/storage/.bootlog";
constexpr const char* kSleepLogName = "sleep.txt";

// What woke the device, for the log: "irq 35 (rk817)" from /sys/power/pm_wakeup_irq, which needs
// CONFIG_PM_SLEEP_DEBUG. "" when the kernel does not say.
std::string wakeReason(const Sysfs& sysfs);
// The device and the step a refused suspend stopped at (/sys/power/suspend_stats), "" when unknown.
std::string suspendFailure(const Sysfs& sysfs);

class SleepLog {
 public:
    // With on false nothing is ever written (a release image).
    void start(const Sysfs& sysfs, bool on);

    void beforeSuspend(const std::string& state);   // the word about to be written to /sys/power/state
    void resumed(const std::string& error);         // that write's error, "" when it slept
    // The end of a sleep that beforeSuspend began: the backlights as they read now, or why the screen
    // stays dark. Nothing outside such a sleep (a doze's wake), nor a second time.
    void screen(const std::string& keptDark);

 private:
    void mark(const std::string& text, int waitMs);

    Sysfs sysfs_;
    bool on_ = false;
    bool open_ = false;          // a sleep whose last line is not written yet
    double beganBoot_ = 0;       // CLOCK_BOOTTIME, which counts the time asleep
};

}  // namespace session
}  // namespace thimsy
