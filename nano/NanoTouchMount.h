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

// How a touchscreen's axes sit against the picture Nano draws, and how a touch is turned back into
// the picture's frame (W40-C10). NanoMenu::touchMapRaw normalises a contact to 0..1 on each of the
// digitizer's own axes, then turns it back with these, then scales it to the picture's size.
//
// Two corrections, applied in this order, as nano-144's touchMapRaw always has:
//   1. turnBack: the digitizer is mounted turned by quarterTurns (90 degrees each) from the
//      picture; the inverse turn is applied. The table is nano-144's (the mounting from
//      ro.input_flinger.primary_touch_orientation, and the display rotation of the overlay), the
//      same convention as SurfaceFlinger's ORIENTATION_<n> and Nano's sDrmRotationDeg.
//   2. calibrate: swap the axes, then mirror x, then mirror y. These are nano-144's
//      persist.gammaos.nano.osk_touch_swap / _flipx / _flipy, and device.json's touch block
//      swap_xy / invert_x / invert_y on Linux.
//
// Where the mounting comes from is the platform's (nanoplat::InputPolicy::digitizerMount): the
// firmware has none for its DRM-direct home (nano-144 calibrates it with the osk_touch props alone),
// and Linux takes device.json's touch block, else the panel's rotation (mountFromDevice below).
// Pure and header-only, so nano/test/unit tests it without a platform.
#pragma once

#include <string>

namespace nanotouch {

// The platform's default mounting of the built-in touchscreen for Nano's own drawing straight to
// the panel (DRM-direct). known false: the platform gives none, and only the user's osk_touch
// calibration applies (the firmware's). The user's osk_touch props replace it when any is on.
struct DigitizerMount {
    bool known = false;
    bool turnWithPanel = false;  // turn back by the panel rotation Nano draws with (sDrmRotationDeg)
    bool swap = false, flipX = false, flipY = false;
};

// A touchscreen's own coordinates (EVIOCGABS of ABS_MT_POSITION_X and _Y). Each has its own: the second
// screen of a dual-screen handheld or a USB monitor need not count as the built-in one does.
struct TouchRange {
    int minX = 0, maxX = 0;
    int minY = 0, maxY = 0;
    bool known() const { return maxX > minX && maxY > minY; }
    // A contact as 0..1 on each of the touchscreen's axes. false: the range is not known, or no contact.
    bool place(int rawX, int rawY, float& nx, float& ny) const {
        if (!known() || rawX < 0) return false;
        nx = (float)(rawX - minX) / (float)(maxX - minX);
        ny = (float)(rawY - minY) / (float)(maxY - minY);
        return true;
    }
};

// The inverse of a mounting turned by quarterTurns (taken modulo 4), on a 0..1 point.
inline void turnBack(int quarterTurns, float& nx, float& ny) {
    switch (quarterTurns & 3) {
        case 1: { float t = nx; nx = ny;        ny = 1.0f - t; break; }
        case 2: {               nx = 1.0f - nx; ny = 1.0f - ny; break; }
        case 3: { float t = nx; nx = 1.0f - ny; ny = t;        break; }
        default: break;
    }
}

// Degrees (any multiple of 90, negative too) as quarter turns 0..3; anything else is 0.
inline int quarterTurnsOf(int degrees) {
    if (degrees % 90 != 0) return 0;
    return ((degrees / 90) % 4 + 4) % 4;
}

// Swap the axes, then mirror x, then mirror y.
inline void calibrate(bool swap, bool flipX, bool flipY, float& nx, float& ny) {
    if (swap)  { float t = nx; nx = ny; ny = t; }
    if (flipX) nx = 1.0f - nx;
    if (flipY) ny = 1.0f - ny;
}

// A mounting applied to a 0..1 point. contentTurnDeg is the turn Nano draws the picture with (the
// panel's rotation plus homeTurnDeg, the Screen Orientation row's turn of the home and of the overlay
// over a game: 0 on the firmware). Does nothing for a mounting that is not known.
//   - A mounting that turns with the panel is turned back by the whole content turn.
//   - A calibrated mounting (the device's own flags) states the digitizer against the picture as the
//     panel shows it with no home turn, so the flags stand in for the panel's rotation only: the
//     home's turn is still turned back, after them. (Quarter turns compose, so this is the same
//     point the turning mounting gives on a panel whose rotation the flags describe.)
inline void apply(const DigitizerMount& m, int contentTurnDeg, int homeTurnDeg, float& nx, float& ny) {
    if (!m.known) return;
    if (m.turnWithPanel) {
        turnBack(quarterTurnsOf(contentTurnDeg), nx, ny);
        return;
    }
    calibrate(m.swap, m.flipX, m.flipY, nx, ny);
    turnBack(quarterTurnsOf(homeTurnDeg), nx, ny);
}

// The user's own osk_touch calibration (persist.gammaos.nano.osk_touch_swap / _flipx / _flipy),
// applied in touchMapRaw in place of the platform's mounting when any of the keys is on, as on
// nano-144. Like a mounting given by flags, the keys state the digitizer against the picture as
// the panel shows it with no home turn, so the Screen Orientation row's turn of the home is
// turned back after them (CU-W40-D4-5, as CU-REVIEW-12 did for the flags). With no key on this
// does nothing: the platform's mounting (apply above) has already had the point. homeTurnDeg is
// 0 where the platform turns neither the home nor the overlay's canvas (the firmware), so that is
// unchanged.
inline void applyUserCalibration(bool swap, bool flipX, bool flipY, int homeTurnDeg,
                                 float& nx, float& ny) {
    if (!swap && !flipX && !flipY) return;
    calibrate(swap, flipX, flipY, nx, ny);
    turnBack(quarterTurnsOf(homeTurnDeg), nx, ny);
}

// A device key's text as a flag: true, 1, yes or on, in any case. Empty or anything else is false.
inline bool flagText(const std::string& v) {
    std::string s;
    for (char c : v) s += (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    return s == "true" || s == "1" || s == "yes" || s == "on";
}

// Linux's rule, from the device keys thimsy-prop writes from device.json's touch block
// (ro.thimsy.device.touch, .touch.swap_xy, .touch.invert_x, .touch.invert_y; "" when unset):
//   - no touchscreen: not known;
//   - any of swap_xy, invert_x, invert_y written (even false): the block states the whole
//     calibration from the digitizer's axes to the picture's, so exactly those, with no turn for
//     the panel's rotation (apply still turns back the Screen Orientation row's turn of the home);
//   - none written: the digitizer reports in the panel's own frame, so it turns back with the
//     panel's rotation (as the firmware's force-SF home turns back by its touch orientation).
inline DigitizerMount mountFromDevice(const std::string& touch, const std::string& swapXy,
                                      const std::string& invertX, const std::string& invertY) {
    DigitizerMount m;
    if (!flagText(touch)) return m;
    m.known = true;
    if (!swapXy.empty() || !invertX.empty() || !invertY.empty()) {
        m.swap = flagText(swapXy);
        m.flipX = flagText(invertX);
        m.flipY = flagText(invertY);
    } else {
        m.turnWithPanel = true;
    }
    return m;
}

}  // namespace nanotouch
