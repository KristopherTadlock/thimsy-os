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

// The game's pause under Nano's overlays (OA-69 Q4, OA-71, OA-72; docs/linux/overlay.md 2A.5 and
// section 6), shared by Android and Linux. Pure: no system header, no property read and no platform
// call, so the host unit tests run it as it is (test/unit/NanoOverlayPause_test.cpp).
//
// When: Nano holds the game for a set of reasons and keeps it paused while the set is not empty.
// kReasonMenu is one raise of the overlay over a running game (the Quick Menu, Applications or the
// button map), so the button map opened from the Quick Menu, or the Quick Menu reached from the map,
// keeps the one pause. kReasonClock is the PSP clock's Freeze App Under Clock. NanoMenuOverlay.cpp
// keeps the Hold on its render thread.
//
// How: the platform (nanoplat::GamePause, NanoPlatform.h). Android runs the driver the game's hotkey
// profile names (Driver below; platform/firmware/GamePause.cpp); Linux asks the stage for reason
// `menu`, which is the plane hook's gate plus RetroArch's PAUSE_TOGGLE (platform/linux/GamePause.cpp).
#pragma once

#include <string>

namespace android {
namespace overlaypause {

// "Pause the game under the overlays": one key on both builds (tools/nano-tree/prefs.json). It
// gates kReasonMenu only; the PSP clock has its own (persist.gammaos.nano.pspclock.freezeapp).
constexpr const char* kSettingKey = "persist.gammaos.nano.overlay.pause";
constexpr bool kSettingDefault = true;   // OA-69 Q4: paused by default

// Why Nano holds the game: a set of these bits.
enum Reason : unsigned {
    kReasonMenu = 1u << 0,    // a raise of the overlay over the game
    kReasonClock = 1u << 1,   // the PSP clock's Freeze App Under Clock
};

// What the platform is asked to do after a change of the set.
enum class Op {
    kNone,      // nothing changes for the game
    kPause,     // the first reason arrived: pause the game
    kResume,    // the last reason left: undo Nano's pause, as a menu close does
    kAbandon,   // the game is closing while held: drop the pause without handing the game its run back
};

// Whether a raise of the overlay holds the game for kReasonMenu: the setting is on, the overlay came
// up over a running app Nano knows (not as the launcher's wallpaper), and it is not the PSP clock's
// own raise. The button map raised alone holds only once it has something to show (the caller asks
// after bmapOpenOverApp).
inline bool raiseHolds(bool settingOn, bool wallpaper, bool havePackage, bool clockStandalone) {
    return settingOn && !wallpaper && havePackage && !clockStandalone;
}

// The reasons Nano holds the game for. Each change returns the Op the platform carries out; the game
// is paused exactly while reasons() is not 0. Not thread-safe: one thread owns it.
class Hold {
 public:
    // Adds `reason`. kPause when the set was empty.
    Op add(unsigned reason) {
        const unsigned before = mReasons;
        mReasons |= reason;
        return (before == 0 && mReasons != 0) ? Op::kPause : Op::kNone;
    }
    // Removes `reason`. kResume when it was the last one.
    Op remove(unsigned reason) {
        if ((mReasons & reason) == 0) return Op::kNone;
        mReasons &= ~reason;
        return mReasons == 0 ? Op::kResume : Op::kNone;
    }
    // The game is going away (Close Current App, Kill All, a launch over it, a power-off): every
    // reason is dropped, and kAbandon when it was held, never kResume (Close Game does not resume the
    // game first).
    Op close() {
        const bool was = mReasons != 0;
        mReasons = 0;
        return was ? Op::kAbandon : Op::kNone;
    }
    unsigned reasons() const { return mReasons; }
    bool paused() const { return mReasons != 0; }
    bool holds(unsigned reason) const { return (mReasons & reason) != 0; }

 private:
    unsigned mReasons = 0;
};

// ---- Android's drivers (platform/firmware/GamePause.cpp; Linux has the hook's gate instead) ----

// How the Android build pauses a game: the "pause" object of its hotkey profile (mods/hotkeys/*.json,
// HOTKEYS.md), {"driver": ..., "fallback": ...}.
enum class Driver {
    kLifecycle,      // "lifecycle": ShaderControl's transparent NanoPauseActivity in front of the game,
                     // which gets onPause and loses focus and pauses itself, audio included
    kRetroArchCmd,   // "retroarch_cmd": RetroArch's command port on 127.0.0.1:55355, GET_STATUS then
                     // PAUSE_TOGGLE only when it is playing
    kSigStop,        // "sigstop": SIGSTOP and SIGCONT of the package's processes; opt-in only, since a
                     // binder call into a stopped app waits (the deadlock NanoMenuOverlay.cpp recorded)
    kNone,           // "none": the game keeps running under the menu
};

inline const char* driverName(Driver d) {
    switch (d) {
    case Driver::kLifecycle: return "lifecycle";
    case Driver::kRetroArchCmd: return "retroarch_cmd";
    case Driver::kSigStop: return "sigstop";
    case Driver::kNone: return "none";
    }
    return "none";
}

// `name` as a driver; `otherwise` for "" and for a name it does not know.
inline Driver driverFromName(const std::string& name, Driver otherwise) {
    if (name == "lifecycle") return Driver::kLifecycle;
    if (name == "retroarch_cmd") return Driver::kRetroArchCmd;
    if (name == "sigstop") return Driver::kSigStop;
    if (name == "none") return Driver::kNone;
    return otherwise;
}

// A profile's choice: the driver, and the one used when it cannot take hold of the game (RetroArch's
// port does not answer, the pause activity does not start, the package has no process).
struct Choice {
    Driver first = Driver::kLifecycle;
    Driver fallback = Driver::kNone;
};

// The profile's "driver" and "fallback" strings ("" when absent): lifecycle, then none, by default.
// A fallback equal to the driver adds nothing, so it becomes none.
inline Choice choiceFrom(const std::string& driver, const std::string& fallback) {
    Choice c;
    c.first = driverFromName(driver, Driver::kLifecycle);
    c.fallback = driverFromName(fallback, Driver::kNone);
    if (c.fallback == c.first) c.fallback = Driver::kNone;
    return c;
}

// RetroArch's answer to GET_STATUS (RetroArch 1.22.2 command.c): "GET_STATUS PLAYING <system>,<game>,
// crc32=<x>", "GET_STATUS PAUSED ..." or "GET_STATUS CONTENTLESS"; kNoAnswer for nothing or anything
// else (the port is off: network_cmd_enable is not set).
enum class RaStatus { kNoAnswer, kPlaying, kPaused, kContentless };

inline RaStatus parseRaStatus(const std::string& reply) {
    static const std::string kHead = "GET_STATUS ";
    if (reply.compare(0, kHead.size(), kHead) != 0) return RaStatus::kNoAnswer;
    size_t end = kHead.size();
    while (end < reply.size() && reply[end] != ' ' && reply[end] != '\n' && reply[end] != '\r') end++;
    const std::string word = reply.substr(kHead.size(), end - kHead.size());
    if (word == "PLAYING") return RaStatus::kPlaying;
    if (word == "PAUSED") return RaStatus::kPaused;
    if (word == "CONTENTLESS") return RaStatus::kContentless;
    return RaStatus::kNoAnswer;
}

// PAUSE_TOGGLE at the pause only when RetroArch is playing: a game the player paused stays paused.
// RetroArch's own menu open without a player pause reads as PLAYING (GET_STATUS reports PAUSED only
// from RUNLOOP_FLAG_PAUSED), so it is toggled too, and toggled back at the close: harmless.
inline bool raToggleAtPause(RaStatus now) { return now == RaStatus::kPlaying; }
// PAUSE_TOGGLE back at the close only when Nano toggled it and RetroArch is still paused.
inline bool raToggleAtResume(bool toggledByNano, RaStatus now) { return toggledByNano && now == RaStatus::kPaused; }

// What kAbandon does with the driver holding the game. A closing game is never resumed the way a
// menu close resumes it; a driver whose pause keeps an exit key from the game lets it through first,
// and one that would otherwise stay behind (the activity in front, a stopped process) is cleared
// once the game is gone. A game kept running while another app starts over it (Keep Running in
// Background, a foreground service; nanoplat::GamePause::resumeKept) is not closing: every driver's
// pause is undone as a menu close undoes it, RetroArch's PAUSE_TOGGLE included, so Nano never leaves
// it paused in the background with no record left to undo it.
enum class Undo {
    kNothing,         // nothing to undo: RetroArch quits while paused, and is not toggled back
    kBeforeExitKey,   // undo, and (lifecycle) wait for the game to be in front, then the exit key
    kAfterGameGone,   // wait for the package's processes to end (bounded), then undo
    kResume,          // kept running: undo as a menu close does, and (lifecycle) wait for the game to
                      // be in front, so the pause activity never lands on the next app
};

inline Undo abandonUndo(Driver d, bool exitKey, bool keptRunning) {
    if (keptRunning) return d == Driver::kNone ? Undo::kNothing : Undo::kResume;
    switch (d) {
    case Driver::kLifecycle:
    case Driver::kSigStop:
        return exitKey ? Undo::kBeforeExitKey : Undo::kAfterGameGone;
    case Driver::kRetroArchCmd:
    case Driver::kNone:
        return Undo::kNothing;
    }
    return Undo::kNothing;
}

}  // namespace overlaypause
}  // namespace android
