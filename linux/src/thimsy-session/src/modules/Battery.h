// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Battery module (SESSION-POWER; FEATURE-GAPS Y-6; DECISIONS.md CU-SESSION-POWER): the
// low-battery warning and the shutdown of an empty battery, the work Android's system_server and
// health HAL do in Nano mode.
//
//   warning  while not on outside power, once when the level falls to 20 % and once more at 10 %, as
//            the shared banner's battery_low notice ("Battery low: N% left"). Outside power, or the
//            level climbing back 5 over 20 %, starts again: a level that jitters at 20 % warns once
//            (Android's BatteryWarner rule, written from its description).
//   empty    the level at 0 %, or the voltage under device.json's power.shutdown_mv, while not on
//            outside power, or on a charger too weak for the game (the battery still says
//            "Discharging"; Android's BatteryService powers off at 0 % on one too): read again 10 s
//            later; still so, the notice, and 3 s after it the orderly power-off (the session's
//            poweroff verb: the game closed first). A plug-in in between stops it and the 10 s start
//            again: RK817's driver takes up to 8 s to say that the battery charges. A level that is no
//            longer empty when the 3 s are over stops it as well: the device may have slept in them, and
//            RK817's driver puts a drifted level right at the wake.
//
// The supplies are read from /sys/class/power_supply on each power_supply uevent and every 60 s
// (drivers that send no uevent when the level moves), and after each wake. The 60 s timer is no
// added wake-up: the session's loop already wakes at least once a minute.
//
// A notice is what Android's ThimsyPromptService writes for Nano's banner (nano-144 d3c5bbe2):
// toast.json ({"v":1,"gen":N,"kind":"notice","key":...,"arg":...,"duration_ms":...}) in Nano's
// prompt folder, then sys.gammaos.prompt.toast set to N. Nano reads it with its shared codec
// (NanoPrompt.h, parseToast); the session writes the format from its documented shape (I5).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/Module.h"

namespace thimsy {
namespace session {

// ---- The power supplies ------------------------------------------------------------------------

struct SupplyState {
    bool batteryFound = false;  // a supply of type Battery that is present
    std::string battery;        // its name ("battery", "BAT0")
    int percent = -1;           // capacity (else charge_now / charge_full), 0-100; -1 unknown
    std::string status;         // the battery's status: "Charging", "Discharging", "Full", ...
    long long voltageUv = -1;   // voltage_now in microvolts; -1 unknown
    // A supply that is not a battery is online; where none of them says, the battery charges or is full.
    bool externalPower = false;
    std::vector<std::string> chargers;   // the supplies that are not batteries, by name
};

// /sys/class/power_supply under the session's root. The first battery by name that is present.
SupplyState readSupplies(const Sysfs& sysfs);

// ---- The rules -------------------------------------------------------------------------------------

struct BatteryRules {
    int lowPercent = 20;
    int criticalPercent = 10;
    int rearmAbove = 5;       // over lowPercent: the warnings start again
    int shutdownMv = 0;       // device.json power.shutdown_mv; 0: by the level only
    Ms emptyConfirmMs = 10000;
    Ms shutdownDelayMs = 3000;
    Ms pollMs = 60000;
};

// The warning: update() returns the threshold warned about now (low or critical), or 0.
class BatteryWarner {
 public:
    explicit BatteryWarner(const BatteryRules& rules = BatteryRules()) : rules_(rules) {}
    // level 0-100, -1 when unknown; plugged: outside power.
    int update(int level, bool plugged);

 private:
    BatteryRules rules_;
    int warned_ = 1000;   // the lowest threshold warned about since the last re-arm
};

// The battery is empty: found, going down (not on outside power, or "Discharging" all the same), and
// at 0 % or under shutdownMv.
bool batteryEmpty(const SupplyState& s, int shutdownMv);

// ---- Nano's banner notices -------------------------------------------------------------------------

// Android's prompt folder (/data/system/nano_prompt) through the /data link (path-roots.json).
extern const char kPromptDir[];
extern const char kToastKey[];   // sys.gammaos.prompt.toast
constexpr Ms kNoticeMs = 4000;   // Android's NOTICE_MS
constexpr Ms kToastMs = 2000;    // Toast.LENGTH_SHORT, as gammapad's toasts

// toast.json's text for a notice.
std::string noticeJson(long long gen, const std::string& key, const std::string& arg, Ms durationMs);
// toast.json's text for a program's own words, shown as they are (Android's toasts, not translated).
std::string toastJson(long long gen, const std::string& text, Ms durationMs);
// The generation after the one sys.gammaos.prompt.toast holds ("<gen>" or "<gen>|hide").
long long nextToastGen(const std::string& current);
// Writes toast.json and sets sys.gammaos.prompt.toast. False (logged) when the file could not be
// written.
bool writeNanoNotice(Context& ctx, const std::string& key, const std::string& arg, Ms durationMs = kNoticeMs);
// The same with a toast's text.
bool writeNanoToast(Context& ctx, const std::string& text, Ms durationMs = kToastMs);

std::unique_ptr<Module> makeBatteryModule();

}  // namespace session
}  // namespace thimsy
