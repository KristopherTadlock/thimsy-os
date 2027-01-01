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

#ifndef GAMMAOS_NANO_IDLE_POLICY_H
#define GAMMAOS_NANO_IDLE_POLICY_H

// The menu's screen timeout (Settings > Display > Screen timeout), as NanoMenu::idleSleepTick
// applies it. Pure, so the same file serves both builds and its host test
// (test/unit/NanoIdlePolicy_test.cpp) needs nothing else.
//
// Who runs the timer:
//  - The resident overlay: PowerManagerService, with the framework's dim. The pad input Nano reads
//    counts as user activity there (PhoneWindowManager, and InputDispatcher while drop_input hides
//    it from the app behind). Nano only tells it, through holdScreen
//    (sys.gammaos.nano.overlay.screen_hold), when it is busy with something the user waits for,
//    and while the user scrolls by holding a direction, which no input event reports.
//  - A home, drawn through SurfaceFlinger or driving the panel through DRM, grabbing input or not:
//    Nano itself (ownsTimeout), with the same dim before the sleep and any input brightening it
//    again. A home reads every input device itself and has no window: the RG Cube's cold-boot home
//    draws on a bare SurfaceFlinger layer with drop_input 0, so the framework never sees its d-pad
//    (a hat), stick or touch motion, only some keys (review44 round 1). The home publishes
//    sys.gammaos.nano.own_timeout (publishOwnTimeout), and PowerManagerService pins the panel for
//    it (GammaosNanoScreenPin), as it did for the menu up to build 43. The Linux build is always
//    this case.

#include <climits>
#include <cstdint>
#include <string>

namespace android {
namespace nanoidle {

// What the menu is doing, as idleSleepTick sees it.
struct MenuState {
    // Busy with something the user waits for or watches: the screen stays on.
    bool scrapeRunning = false;    // a scrape or a folder copy (sleeping would stall it)
    bool otaInProgress = false;    // a system update checked, downloaded or prepared
    bool otaCopying = false;       // or its package being copied
    bool mtpActive = false;        // a computer copying files over MTP (OWNER_DECISIONS fix-mtp-2)
    bool videoPlaying = false;     // Nano's video player playing in the menu, or reading a long .avi first
    // The user scrolling by holding a direction (Nano makes the repeats itself): the screen stays
    // on until the release, as it does where Nano runs the timer (each repeat counts as input).
    bool navHeld = false;
    // Not the menu's moment: the timer waits and starts again from the moment they end.
    bool launchInFlight = false;   // a game or app starting (a press started it a moment ago)
    bool powerPress = false;       // a Power press being timed
    bool setupWizard = false;      // the first-run wizard (pinned by PowerManagerService too)
    bool appLaunched = false;      // a game or app in front (sys.gammaos.nano.app_launched)
    bool panelApp = false;         // Dual Screen: an app on the panel (Android's timeout applies)
    bool mediaPlaying = false;     // sys.gammaos.nano.media_playing (a video)
    // Stay Awake While Charging is on and outside power is in (parity-13, OA-83 OQ-IDLE): the
    // timer waits, and counts again from the moment the charger goes.
    bool stayAwakeOnPower = false;
    // A computer connected over USB has just gone (Linux): the timeout counts from then.
    bool computerLeft = false;
};

// Nano asks PowerManagerService to keep the screen on (sys.gammaos.nano.screen_hold). The press
// that starts a launch or a Power press counts as user activity already, so they need no hold.
// A held direction does need one: while drop_input hides the pad, Android sees its first press
// only. A held key brings no repeats (EventHub turns the kernel's autorepeat off and the
// dispatcher repeats only a key it queues), and a held hat or a stick held still sends nothing
// more, so without the hold the screen would dim and sleep mid-scroll on the resident overlay.
// PowerManagerService counts the timeout again from the hold's end (GammaosNanoScreenPin.fell).
inline bool holdScreen(const MenuState& s) {
    return s.scrapeRunning || s.otaInProgress || s.otaCopying || s.mtpActive || s.videoPlaying
            || s.navHeld;
}

// Nano's own timer waits (where Nano runs it), and counts again from the moment this ends, so the
// home never sleeps the instant a long game, copy or video ends (reported 2026-09-22).
inline bool pauseTimer(const MenuState& s) {
    return holdScreen(s) || s.launchInFlight || s.powerPress || s.setupWizard
            || s.appLaunched || s.panelApp || s.mediaPlaying || s.stayAwakeOnPower || s.computerLeft;
}

// Stay Awake While Charging (global stay_on_while_plugged_in) as a setting value: Android's bit
// mask (1 AC, 2 USB, 4 wireless, 7 all) and Linux's stored value; anything but empty and "0" is on.
inline bool stayAwakeSettingOn(const std::string& v) {
    return !v.empty() && v != "0";
}

// Nano runs the timer itself for a home; PowerManagerService runs it for the resident overlay.
// (Build 44 left a SurfaceFlinger home that grabs nothing to PowerManagerService, which never saw
// its d-pad, stick or touch: the RG Cube's cold-boot home dimmed and slept in use.)
inline bool ownsTimeout(bool overlayMode) {
    return !overlayMode;
}

// What the home publishes as sys.gammaos.nano.own_timeout, which pins the panel in
// PowerManagerService (GammaosNanoScreenPin): it runs the timer, except while an app is on the
// panel in Dual Screen, where Android's timeout counts that app's input (pauseTimer waits for it).
inline bool pinsForOwnTimer(bool owns, const MenuState& s) {
    return owns && !s.panelApp;
}

// The Screen timeout setting in milliseconds: -1 for Never (Nano's -1, Android's
// Integer.MAX_VALUE, or anything not a positive time).
inline int64_t timeoutFromSetting(long long ms) {
    return (ms <= 0 || ms >= (long long)INT_MAX) ? -1 : (int64_t)ms;
}

// PowerManagerService's dim before the sleep (config_maximumScreenDimDuration 7 s, at most a
// fifth of the timeout: config_maximumScreenDimRatio 20 %), so both builds dim alike.
constexpr int64_t kMaxDimMs = 7000;

inline int64_t dimLeadMs(int64_t timeoutMs) {
    const int64_t fifth = timeoutMs / 5;
    return fifth < kMaxDimMs ? fifth : kMaxDimMs;
}

enum class Phase { Awake, Dim, Sleep };

// Where the timer stands, lastMs being the last input (any key, stick, touch or mouse).
inline Phase idlePhase(int64_t nowMs, int64_t lastMs, int64_t timeoutMs) {
    if (timeoutMs <= 0) return Phase::Awake;   // Never, or not read yet
    const int64_t idle = nowMs - lastMs;
    if (idle >= timeoutMs) return Phase::Sleep;
    if (idle >= timeoutMs - dimLeadMs(timeoutMs)) return Phase::Dim;
    return Phase::Awake;
}

// The dimmed backlight level (Android's 0-255 range), from the user's level: lower by at least
// 10 (DisplayPowerController's minimum reduction), at most 26 (about 10 %), never off.
inline int dimLevel(int userLevel) {
    int level = userLevel - 10;
    if (level > 26) level = 26;
    if (level < 1) level = 1;
    return level;
}

// A backlight node's level (0 to rangeMax) as the lights HAL takes it, 0 to 255: 0 is off, and a level
// that is on stays on.
inline int lightsHalLevel(int level, int rangeMax) {
    if (level <= 0) return 0;
    if (rangeMax <= 0 || level >= rangeMax) return 255;
    const int hal = (int)((level * 255LL + rangeMax / 2) / rangeMax);
    return hal < 1 ? 1 : hal;
}

}  // namespace nanoidle
}  // namespace android

#endif  // GAMMAOS_NANO_IDLE_POLICY_H
