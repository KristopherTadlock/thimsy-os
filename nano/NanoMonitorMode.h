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

// A monitor's output mode as the framework reports it (DisplayManagerService.gammaos*MonitorMode):
// sys.gammaos.display.monitor_mode ("WxH@HZ;auto|user|trial", empty with no monitor) and the
// output of `cmd display gammaos-monitor-mode list` and `try`. What Settings > Display Settings >
// External Display offers under Output Resolution (NanoMenuMonitorMode.cpp).
// Pure, so host tests can use it.
#pragma once

#include <string>
#include <vector>

namespace android {
namespace monmode {

// The rate below which a mode is not offered in Dual Screen: the monitor paces the built-in
// screen's composition there (GammaosScreenArrangement.offered does the same).
constexpr float kDualMinHz = 50.0f;

// A mode, WxH@HZ. The rate stays as the framework wrote it ("60", "59.94"), so `try` gets the
// same number back.
struct Mode {
    int width = 0;
    int height = 0;
    std::string rate;

    bool valid() const { return width > 0 && height > 0 && !rate.empty(); }
    float hz() const;
    std::string text() const;   // WxH@HZ, "" when not valid
};

// The mode a WxH@HZ value names; false (and out untouched) for any other value. Only digits and one
// dot are accepted in the rate, so a parsed mode can go on a command line as it is.
bool parseMode(const std::string& value, Mode* out);

bool sameSize(const Mode& a, const Mode& b);
bool sameMode(const Mode& a, const Mode& b);   // the same size, the rates within 0.5 Hz

// sys.gammaos.display.monitor_mode: the mode the monitor is held at and why ("auto", "user" or
// "trial"). False with no monitor (an empty or garbled value).
bool parseProp(const std::string& value, Mode* held, std::string* why);

// `gammaos-monitor-mode list`.
struct List {
    Mode held;
    std::string why;            // auto, user or trial
    Mode active;                // invalid when the framework has none
    Mode autoMode;              // what Auto runs the monitor at
    int nativeWidth = 0;        // the monitor's native size from its EDID, cropped to 16:9 as Auto
    int nativeHeight = 0;       // uses it ("native WxH"); 0 when unknown ("native none")
    bool nativeAuto = true;     // false: Auto skips the native size since a crash ("nativeauto off")
    Mode stored;                // invalid when none is stored
    std::vector<Mode> modes;    // the modes offered, largest first, then higher rate
};
// False when the text has no held mode (no monitor, or an error).
bool parseList(const std::string& text, List* out);

// `gammaos-monitor-mode try W H HZ` once the mode is active: "trial MODE SECONDS REVERT_MODE".
struct Trial {
    Mode mode;
    int seconds = 0;   // until the framework reverts it
    Mode revert;       // what it goes back to
};
bool parseTrial(const std::string& text, Trial* out);

// The modes a chooser may offer: all of them, except those below kDualMinHz in Dual Screen.
std::vector<Mode> offered(const std::vector<Mode>& modes, bool dualScreen);

// Output Resolution's entries, each a size at one rate, highest first: 4K60 (4:2:0), 4K30, 1440p
// (60 Hz), 1080p 120Hz, 1080p (60 Hz) and 720p (60 Hz). A mode is an entry's when it has the entry's size
// and a rate within kEntryHz of the entry's (59.94 is 60, 29.97 is 30).
constexpr float kEntryHz = 1.0f;

// The label of the entry m is ("4K60 (4:2:0)", "4K30", "2560 x 1440", "1080p 120Hz", "1920 x 1080",
// "1280 x 720"), "" for a mode that is none of them.
std::string entryLabel(const Mode& m);

// Output Resolution's choices, highest first (by lines, then width, then rate): for each entry, in
// the entries' order, the mode of modes that is its, the rate nearest the entry's (the first in
// modes of two as near); an entry without one is left out. current (invalid for none) is the mode
// the user kept: when modes has it, it is its entry's choice, or, when it is no entry's (1080p at
// 50 Hz, kept with an earlier build's Refresh Rate), a choice of its own in its place, so the
// cursor can start on it. native (skippedNative's; invalid for none) is a choice in its place in the
// same way. No other mode that is no entry's is a choice.
std::vector<Mode> entryChoices(const std::vector<Mode>& modes, const Mode& current, const Mode& native = Mode());

// The mode of modes Auto ran list's monitor at until a crash made it skip the native size: at that
// size, the rate nearest 60 Hz, 50 Hz or more. Invalid while Auto takes the native size, and without
// such a mode. Choosing it by hand is the only way back to it (OWNER_DECISIONS_43.md autores-8), and a
// 1366 x 768 or 1680 x 1050 monitor's own mode is no entry's.
Mode skippedNative(const std::vector<Mode>& modes, const List& list);

// The index in choices of the mode matching current (sameMode, or with sizesOnly sameSize), -1 when
// none does.
int indexOf(const std::vector<Mode>& choices, const Mode& current, bool sizesOnly);

// The choice Output Resolution marks "(native)": the one of width x height (List's native size)
// with the rate nearest 60 Hz, the first of two as near; -1 when none has that size or the size is
// unknown (0). One mark only, so a 4K TV marks 4K60 (4:2:0), not 4K30 as well.
int nativeIndex(const std::vector<Mode>& choices, int width, int height);

// Output Resolution's choices below Auto: choices without those at Auto's mode (sameMode as
// autoMode; autoMode invalid keeps them all). Auto's row names that mode ("Auto (2560 x 1440)"), so
// no size is listed twice. native is nativeIndex's mark in choices; *nativeOut gets its index in the
// result, -1 when that choice was Auto's (the mark then goes nowhere: Auto runs the native size).
std::vector<Mode> withoutAuto(const std::vector<Mode>& choices, const Mode& autoMode, int native, int* nativeOut);

std::string sizeText(const Mode& m);   // "2560 x 1440"

}  // namespace monmode
}  // namespace android
