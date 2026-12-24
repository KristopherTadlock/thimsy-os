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

// The rules a monitor's output mode is held by (MONITOR-MODES, docs/linux/DECISIONS.md CU-W40-D7-1):
// which modes are listed and offered, Auto (from the monitor's native size, else nearest 1080p at
// 60 Hz), the mode held (a trial, else the stored mode, else Auto), what "try" refuses, the key a
// monitor's mode is stored under and the store with its applying markers, and the EDID facts those
// need. On the firmware these rules are system_server's (GammaosScreenArrangement.java and
// GammaosEdid.java, nano-144); this is the same rules in C++, line for line, for a platform where
// Nano holds the monitor's mode itself (Linux's KMS). NanoMonitorMode.h reads what they produce
// (sys.gammaos.display.monitor_mode and the `list` text), on every platform.
// Pure, so host tests can use it (NanoMonitorPolicy_test.cpp, which carries
// GammaosScreenArrangementCheck's cases).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <map>
#include <set>
#include <string>
#include <vector>

namespace android {
namespace monpolicy {

// How long a trial runs before it is reverted, unless kept (TRIAL_MS).
constexpr int64_t kTrialMs = 15000;
// How long a trial's mode has to become active before it is reverted at once (VERIFY_MS).
constexpr int64_t kVerifyMs = 3000;
// How long a monitor's mode has to stay active before its applying marker is cleared (APPLYING_MS).
constexpr int64_t kApplyingMs = 20000;
// In Dual Screen no mode below this is offered: the monitor paces the panel's frames (MIN_DUAL_HZ).
constexpr float kMinDualHz = 50.0f;
// How near a rate has to be to 50 or 120 Hz to count as it (119.88 is 120; NOMINAL_HZ).
constexpr float kNominalHz = 1.0f;
// How near 60 Hz a rate has to be to count as about 60 Hz (59.94, or a 56 Hz mode; NEAR_60_HZ).
constexpr float kNear60Hz = 5.0f;
// How many starts in a row a monitor's applying marker is kept after a crash outside the display
// code (CRASH_KEEPS).
constexpr int kCrashKeeps = 2;

constexpr const char kWhyTrial[] = "trial";
constexpr const char kWhyUser[] = "user";
constexpr const char kWhyAuto[] = "auto";

// A monitor mode: size and rate (MonitorMode).
struct Mode {
    int width = 0;
    int height = 0;
    float hz = 0.0f;

    bool operator==(const Mode& o) const { return width == o.width && height == o.height && hz == o.hz; }
    bool operator!=(const Mode& o) const { return !(*this == o); }
    // Whether a listed mode is this one: the same size, and a rate within 0.5 Hz (DisplayPort modes
    // report whole-number rates, so 59.94 Hz reads 60).
    bool matches(int w, int h, float r) const;
};

// WxH@HZ, the rate as a whole number when it is one, else to 0.01 Hz with a trailing 0 dropped
// ("1920x1080@60", "1920x1080@59.94", "1280x720@59.9").
std::string text(const Mode& m);

// The mode the three numbers of "try W H HZ" name; false (out untouched) when one isn't a number or
// is out of range (1..16384, 1..1000 Hz).
bool of(const std::string& width, const std::string& height, const std::string& hz, Mode* out);
// The mode a text() value names; false for any other value.
bool parse(const std::string& value, Mode* out);

// Whether a mode is listed at all (the others are left out of the monitor's modes, so nothing can
// pick one): not wider than 3840, not smaller than 640x480, and 3840 wide only with uhd (a build
// that can show it; ro.gammaos.display.uhd on the firmware).
bool listed(int width, int height, bool uhd);
// Whether a mode can be chosen now: listed, and in Dual Screen at least kMinDualHz.
bool offered(int width, int height, float hz, bool dual, bool uhd);
// The index of the mode in modes that is m (matches, the nearest rate), -1 for none.
int find(const std::vector<Mode>& modes, const Mode& m);

// How near a mode comes to 1080p at 60 Hz, for Auto: lower is nearer. Every mode is in one of
// Auto's eight steps (autoMode).
int64_t autoRank(int width, int height, float hz);

// Auto without the native step: the offered mode nearest 1080p at 60 Hz, by autoRank's steps
// (1080p about 60; 1080p at 50; at 120; at another rate of 49 Hz or more; the next lower size at
// about 60; the next higher at about 60, then 50; any other mode of 49 Hz or more; then those
// under 49 Hz). With none offered: atConnect (the mode set at connect, -1 unknown), else the first.
// -1 only for no modes.
int autoMode(const std::vector<Mode>& modes, int atConnect, bool dual, bool uhd);

// A monitor's native size for Auto from its EDID's preferred mode: one wider than 16:9 is cropped
// to 16:9 at its own height (3440 x 1440 to 2560 x 1440); false when unknown (0).
bool nativeSize(int width, int height, int* outWidth, int* outHeight);
// The size Auto looks for at that native size: the native size, except 1920 x 1080 for 3840 x 2160.
void autoSize(int* width, int* height);

// Auto with the native step: the offered mode at autoSize(nativeSize(native)) with the rate nearest
// 60 Hz among rates of 49 Hz or more; without one (or native 0), autoMode above.
int autoMode(const std::vector<Mode>& modes, int atConnect, bool dual, bool uhd, int nativeWidth,
             int nativeHeight);

// Linux's own, not in the Java (the fixture holds the functions above to it): the offered mode at a
// native size that nativeSize crops by a rounding only, chosen as autoMode's native step does; -1 for
// none. A 1366 x 768 or 854 x 480 panel is 16:9 with its width rounded up; cropped to 1365 or 853 it
// matches no mode, and Auto would send it 1080p. The RG Cube's driver lists no such mode, a KMS
// connector lists the monitor's own.
int roundedNativeMode(const std::vector<Mode>& modes, bool dual, bool uhd, int nativeWidth, int nativeHeight);

// The mode a monitor is held at, as an index into its modes, and why (kWhy*).
struct Choice {
    int index = -1;
    std::string why;
};
// A running trial if it is still offered and listed; else the stored mode if it is; else Auto
// (from the native size). trial and stored may be null.
Choice monitorMode(const std::vector<Mode>& modes, int atConnect, const Mode* trial, const Mode* stored,
                   bool dual, bool uhd, int nativeWidth, int nativeHeight);

// Why "try" refuses m ("wider than 3840", ...), "" to run it.
std::string tryRefusal(const std::vector<Mode>& modes, const Mode& m, bool dual, bool uhd);

// The offered modes' indexes, largest first (by area, then width), then the higher rate: what
// `list` shows.
std::vector<int> listOrder(const std::vector<Mode>& modes, bool dual, bool uhd);

// sys.gammaos.display.monitor_mode's value: "WxH@HZ;why", "" with no monitor (held null).
std::string propValue(const Mode* held, const std::string& why);

// The key a monitor's stored mode is kept under: the first 8 bytes of the SHA-256 of
// "PNP\nPRODUCT\nYEAR\nNAME", as 16 hex digits, the same for every monitor of one model. "" without
// a PnP id and product id (such a monitor keeps a mode only until unplugged).
std::string monitorKey(const std::string& pnpId, const std::string& productId, int modelYear,
                       const std::string& name);

// SHA-256 of data, as 32 bytes (monitorKey's; here so the tests can check it on known vectors).
std::vector<uint8_t> sha256(const std::string& data);

// The stored modes by key, the monitors whose mode is being applied, the monitors whose Auto skips
// the native step, and the starts in a row each marker was kept after a crash (MonitorModes).
struct Store {
    std::map<std::string, Mode> modes;
    std::set<std::string> applying;
    std::set<std::string> noNative;
    std::map<std::string, int> crashKept;

    // The store a format() text holds; lines it doesn't know are skipped.
    static Store parse(const std::string& text);
    // "mode KEY WxH@HZ" lines, then "applying KEY", "nonative KEY" and "crashkeep KEY N", each
    // sorted by key.
    std::string format() const;
    // At start, before any monitor connects: the markers the run before left. cleanEnd: it ended
    // cleanly (or by a crash known to be outside any mode), so they only go. frameworkCrash: another
    // crash outside the display code, so they go too, but a monitor's at most kCrashKeeps starts in
    // a row. Else each is a mode that never got through kApplyingMs (dropIfApplying). Returns the
    // keys whose stored mode was dropped and whose Auto skips the native step from now on.
    std::vector<std::string> settle(bool cleanEnd, bool frameworkCrash);
    // Whether the monitor's marker was left; then drops it and the stored mode, and its Auto skips
    // the native step from then on.
    bool dropIfApplying(const std::string& key);
    // The monitor whose marker its connect set was unplugged, which was seen: drops the marker and
    // keeps the stored mode. Whether there was a marker.
    bool unplugged(const std::string& key);
    // Whether key is one the store takes (1 to 64 lower-case hex digits).
    static bool isKey(const std::string& key);
};

// A connected monitor whose applying marker its connect set: from when it has been at its held
// mode with no trial running. update() returns how long until the marker may be cleared: 0 for now,
// -1 while it isn't at it (Applying).
struct Applying {
    std::string key;
    int64_t activeSince = -1;
    int64_t update(bool atMode, int64_t nowMs);
};

// What the base block of a monitor's EDID (VESA E-EDID 1.3 and 1.4) gives (GammaosEdid, plus the
// model year and name the key needs).
struct Edid {
    std::string pnpId;       // the maker's three letters ("SKG")
    int productId = 0;       // bytes 10 and 11, little-endian
    int modelYear = -1;      // the model year (week byte 0xff), else -1
    std::string name;        // the display name descriptor (0xfc), trimmed; "" without one
    int width = 0;           // the preferred mode (the first detailed timing): its active size; an
    int height = 0;          //   interlaced one counts both fields' lines
    float hz = 0.0f;         // its frame rate
};
// The EDID in data; false when it isn't one (short, a wrong header or checksum, a maker id that
// isn't three letters, no detailed timing in the base block).
bool parseEdid(const uint8_t* data, size_t size, Edid* out);
// monitorKey of an EDID (the product id as a decimal number, as Android's DeviceProductInfo has it).
std::string monitorKey(const Edid& edid);

// What `gammaos-monitor-mode list` prints, line for line (DisplayManagerService
// .gammaosListMonitorModes): "monitor ID", "key KEY|none", "held MODE WHY", "active MODE|none", "auto MODE", "native WxH|none", "nativeauto on|off", "stored
// MODE|none", "revert MODE", "trial MODE SECONDS|none", then "mode MODE" for each offered mode,
// largest first. NanoMonitorMode.h's parseList reads it.
struct ListFacts {
    std::string monitor;          // the monitor's name (the connector on Linux)
    std::string key;              // "" for none
    Mode held;
    std::string why;
    Mode active;                  // width 0 for none
    Mode autoMode;
    int nativeWidth = 0;          // nativeSize's; 0 for none
    int nativeHeight = 0;
    bool nativeAuto = true;
    const Mode* stored = nullptr;
    Mode revert;
    const Mode* trial = nullptr;
    int64_t trialLeftMs = 0;
    std::vector<Mode> modes;      // in list order (listOrder)
};
std::string listText(const ListFacts& facts);

// `try`'s answer once the mode is active: "trial MODE SECONDS REVERT".
std::string trialText(const Mode& trial, int64_t leftMs, const Mode& revert);

}  // namespace monpolicy
}  // namespace android
