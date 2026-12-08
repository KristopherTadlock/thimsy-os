// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Clock: System > Date & Time's Set Manually, Sync Now and Set via Internet (FEATURE-GAPS S-18,
// S-2/datetime; DECISIONS.md CU-SESSION-SYS). Root sets the clocks, which Nano (user nano) cannot:
//
//   set-time:<epochMs>   the system clock (clock_settime) and the RTC (RTC_SET_TIME on the RTC
//                        device, in UTC), as Android's "cmd alarm set-time" does
//   sync-time            one NTP exchange now ("D40time sync": BusyBox "ntpd -n -q", bounded),
//                        then the RTC from the system clock; answered when it ends
//
// Set via Internet is persist.thimsy.time.ntp (Android's global auto_time, through SEAM-SYS's
// alias): a change starts or stops the NTP daemon ("D40time start" or "stop", one at a time, the
// newest wins). The kernel sets the system clock from the RTC at boot; while NTP is on, the RTC is
// written from the system clock again when the session stops (at power-off), so the time NTP set
// survives a power cycle.
//
// Under --fake-hw nothing touches the host's clocks: the system clock and the RTC are the files
// <root>/run/fake-hw/clock (epoch ms) and <root>/run/fake-hw/rtc ("YYYY-MM-DD HH:MM:SS", UTC).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "core/Module.h"
#include "io/Sysfs.h"

namespace thimsy {
namespace session {
namespace systime {

// The RTC the kernel reads at boot (CONFIG_RTC_HCTOSYS_DEVICE's default).
// TODO(Phase 0): on an ARC-D and an ARC-S, check that /dev/rtc0 is the RK817's RTC
// (/sys/class/rtc/rtc0/name) and that hwclock -r reads it; if a SoC RTC comes first, name the
// RK817's here or give device.json an "rtc" field.
constexpr const char* kRtcDevice = "/dev/rtc0";
constexpr const char* kNtpKey = "persist.thimsy.time.ntp";   // "0" off; on by default
constexpr const char* kTimeScript = "/etc/init.d/deferred/D40time";
// 2000-01-01 to 2100-01-01 (UTC): the RK817's RTC counts 2000 to 2099.
constexpr int64_t kMinEpochMs = 946684800000LL;
constexpr int64_t kMaxEpochMs = 4102444800000LL;

// "<epochMs>": decimal digits, within [kMinEpochMs, kMaxEpochMs).
bool parseEpochMs(const std::string& text, int64_t* out);
// "YYYY-MM-DD HH:MM:SS" in UTC, the fake RTC's form.
std::string utcText(int64_t epochSec);

// Where the clocks are set: the device's, or files under --fake-hw.
class Backend {
 public:
    virtual ~Backend() = default;
    virtual bool setSystemMs(int64_t epochMs, std::string* err) = 0;
    virtual int64_t systemMs() const = 0;
    virtual bool writeRtc(int64_t epochSec, std::string* err) = 0;
};

std::unique_ptr<Backend> makeDeviceBackend(const std::string& rtcPath);
// root/run/fake-hw/clock and root/run/fake-hw/rtc.
std::unique_ptr<Backend> makeFakeBackend(const Sysfs& root);

}  // namespace systime

std::unique_ptr<Module> makeClockModule();

}  // namespace session
}  // namespace thimsy
