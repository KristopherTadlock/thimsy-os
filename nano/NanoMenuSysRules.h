/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The menus' rules around the system seams (MENU-A; docs/linux/DECISIONS.md CU-MENU-A): what the
// Date and Time rows, the XMB's Restore Default Settings confirm and the Calibrate Analog Sticks
// wizard decide before they call nano/platform/seams/. Moved out of NanoMenuPS3Menu.cpp and
// NanoMenu.cpp unchanged, so the unit tests (test/unit/menu_a_*_test.cpp) hold them on both builds.
// Header only, plain C++, no Android headers, no global state.
#pragma once

#include <stdio.h>
#include <string.h>
#include <time.h>

#include <string>

namespace android {
namespace menusys {

// ---- Date and Time ----

// Daylight Saving: the zone to set. On is the Olson zone itself (the tz database applies daylight
// saving). Off is the fixed Etc/GMT zone of the Olson zone's standard offset (in minutes east of
// UTC), which has none; Etc/GMT's sign is inverted ("Etc/GMT-1" is UTC+1). Etc/GMT has whole hours
// only, so a half-hour zone keeps the Olson zone (and its daylight saving) for Off too. "" when
// there is no zone selected.
inline std::string daylightSavingZone(const std::string& olson, int standardOffsetMinutes, bool on) {
    if (olson.empty()) return std::string();
    if (on || standardOffsetMinutes % 60 != 0) return olson;
    const int hours = standardOffsetMinutes / 60;
    char zone[24];
    if (hours == 0) snprintf(zone, sizeof(zone), "Etc/GMT");
    else snprintf(zone, sizeof(zone), "Etc/GMT%+d", -hours);
    return zone;
}

// Set Manually: the wizard's staged "YYYY/MM/DD" and "HH:MM" as an instant in the current time zone
// (mktime, daylight saving decided by the zone), in milliseconds since the epoch. 0 when either does
// not parse or the instant is not after the epoch: the clock is then left alone.
inline long long manualClockEpochMs(const std::string& date, const std::string& time) {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0;
    if (sscanf(date.c_str(), "%d/%d/%d", &year, &month, &day) != 3) return 0;
    if (sscanf(time.c_str(), "%d:%d", &hour, &minute) != 2) return 0;
    struct tm tmv;
    memset(&tmv, 0, sizeof(tmv));
    tmv.tm_year = year - 1900;
    tmv.tm_mon = month - 1;
    tmv.tm_mday = day;
    tmv.tm_hour = hour;
    tmv.tm_min = minute;
    tmv.tm_sec = 0;
    tmv.tm_isdst = -1;
    const time_t epoch = mktime(&tmv);
    if (epoch <= 0) return 0;
    return static_cast<long long>(epoch) * 1000LL;
}

// ---- System Settings > Restore Default Settings ----

// The confirm's answers, in kPs3DlgTemplates' order: Yes, then No (the default).
constexpr int kRestoreDefaultsYes = 0;

// Whether the confirm's answer erases the user's data: Yes, where the platform wires the row
// (nanoseam::factoryreset::restoreDefaultsErases(): Linux; Android after the OQ-RESET Cube check).
inline bool restoreDefaultsConfirmErases(int answer, bool wired) {
    return answer == kRestoreDefaultsYes && wired;
}

// The confirm's text: what goes and what stays, where Yes erases (Linux); else the template's own,
// Android's, unchanged until its row erases too (CU-FIRST-IMAGE-4). PortMaster's ports are listed as
// games but go where they are on the data partition (/roms/ports is a link to /storage/ports); in the image
// file on the games drive (linux/docs/session.md, "The ports' image file") they stay, so the text then warns
// of more than happens. The saves of the emulators named go too: they are in the emulator's own folder under
// /storage/.config or /storage/.local/share, wherever the game is (linux/tests/test_session_sys.py holds the
// list to mods/emulators). In ps3xmb/i18n as this literal.
inline const char* restoreDefaultsText(const char* templateText, bool wired) {
    return wired
        ? "Erases the settings and data stored on this system, then restarts it.\n\n"
            "This includes Wi-Fi networks, paired Bluetooth devices, passwords, "
            "emulator settings, the saves of PPSSPP, Flycast, YabaSanshiro 2, ScummVM and Mupen64Plus, "
            "PortMaster ports with their saves, and the saves and files in internal storage. "
            "Games on the games drive or a card, and the saves beside them, are kept.\nDo you want to continue?"
        : templateText;
}

// ---- Calibrate Analog Sticks ----

// sys.gammaos.gamepad.calibrating (NanoPadTransform.h's padxform::kCalibratingKey) is written "1"
// while the wizard is open and "0" once it is closed, by any way out, so the pad daemon (thimsy-padd on
// Linux; gammapad on Android after the AOSP job: PARITY PA-98) leaves its user calibration and
// transforms out while the wizard measures the sticks.
//
// The wizard's open state, followed once per frame: follow() answers the value to write when the
// state changed since the last write ("1" or "0"), else nullptr, so the key is written only on a
// change and an unchanged frame costs one comparison. It starts closed: a closed wizard writes nothing.
class OpenKeyFollower {
 public:
    const char* follow(bool open) {
        if (open == mOpen) return nullptr;
        mOpen = open;
        return open ? "1" : "0";
    }
    bool written() const { return mOpen; }

 private:
    bool mOpen = false;
};

}  // namespace menusys
}  // namespace android
