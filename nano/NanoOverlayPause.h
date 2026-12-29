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
// 2A.8; thimsy-os PLAN.md section 1.4), shared by Android and Linux. Pure: the standard library and
// Nano's pure headers only, no property read and no platform call, so the host unit tests run it as
// it is (test/unit/NanoOverlayPause_test.cpp).
//
// When: Nano holds the game for a set of reasons and keeps it paused while the set is not empty.
// kReasonMenu is one raise the user summons over a running app (the Quick Menu, Applications, the
// button map or the power-hold menu; raiseHolds), so the button map opened from the Quick Menu, or the
// Quick Menu reached from the map, keeps the one pause. kReasonClock is the PSP clock's Freeze App
// Under Clock. NanoMenuOverlay.cpp keeps the Hold on its render thread.
//
// Which call lets the game go when it leaves the overlay: releaseCall (Release below), the one rule
// for every exit (NanoMenuOverlay.cpp's overlayPauseRelease carries it out).
//
// How: the platform (nanoplat::GamePause, NanoPlatform.h). Android runs the driver the game's hotkey
// profile names (Driver below; platform/firmware/GamePause.cpp): by default `appctl`, nano-144's
// freeze through system_server's thimsy_app_control (W34-1). Linux asks the stage for reason `menu`
// and closes the plane hook's gate (platform/linux/GamePause.cpp). Android's driver logic that needs
// no device (the profile lookup, the worker's queue and its state, the respawn record) is here too, so
// the host tests run it; the firmware file keeps only the binder calls, am, the UDP socket, /proc,
// kill and file I/O. RetroArch's command-port rules are NanoRetroArchCmd.h's, shared with Linux's
// stage.
#pragma once

#include <stdint.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <set>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "NanoFocus.h"
#include "NanoPackageMatch.h"
#include "NanoRetroArchCmd.h"

namespace android {
namespace overlaypause {

// "Pause the game under the overlays": one key on both builds (tools/nano-tree/prefs.json). It
// gates kReasonMenu only; the PSP clock has its own (persist.gammaos.nano.pspclock.freezeapp).
constexpr const char* kSettingKey = "persist.gammaos.nano.overlay.pause";
constexpr bool kSettingDefault = true;   // OA-69 Q4: paused by default

// Why Nano holds the game: a set of these bits.
enum Reason : unsigned {
    kReasonMenu = 1u << 0,    // a raise of the overlay the user summoned over the app (raiseHolds)
    kReasonClock = 1u << 1,   // the PSP clock's Freeze App Under Clock
};

// What the platform is asked to do after a change of the set.
enum class Op {
    kNone,      // nothing changes for the game
    kPause,     // the first reason arrived: pause the game
    kChange,    // the set changed and is still not empty: the platform is told the new set (Android
                // pauses the menu and the clock in different ways; Linux has one pause for both)
    kResume,    // the last reason left: undo Nano's pause, as a menu close does
    kAbandon,   // the game is closing while held: drop the pause without handing the game its run back
};

// ---- which raises hold the game (nano-144's NanoSuspendPlan.h, W34-1) ----

// What an overlay raise is for.
enum class RaiseKind {
    QuickMenu,      // qs_summon=1
    Applications,   // qs_summon=2
    ButtonMap,      // qs_summon=3 (the controller view)
    PowerHold,      // the power button held over an app (show_overlay=1 without a summon code)
    Keyboard,       // the Nano Keyboard (OSK) over an app's text field
    Prompt,         // a Nano pop-up (NanoPrompt)
    Toast,
    ControlCenter,  // the dual screen's bottom-panel dashboard
    Clock,          // the PSP clock shown without a summon over the app (its own setting, kReasonClock)
};

// Only the raises the user summons hold the game. The keyboard, pop-ups, toasts, the dual screen
// Control Center and the clock shown by itself never do: the app must keep running under them (the
// keyboard types into it).
inline bool raiseKindHolds(RaiseKind kind) {
    switch (kind) {
    case RaiseKind::QuickMenu:
    case RaiseKind::Applications:
    case RaiseKind::ButtonMap:
    case RaiseKind::PowerHold:
        return true;
    default:
        return false;
    }
}

// The raise kind for a summon code (sys.gammaos.nano.qs_summon, NanoOverlayRaise.h): a plain
// show_overlay=1 without a code is the power-hold menu.
inline RaiseKind raiseKindForSummon(int summon) {
    switch (summon) {
    case 1: return RaiseKind::QuickMenu;
    case 2: return RaiseKind::Applications;
    case 3: return RaiseKind::ButtonMap;
    default: return RaiseKind::PowerHold;
    }
}

// Whether a raise holds the game for kReasonMenu: the setting is on, the raise is one the user
// summoned (raiseKindHolds), and it is over an app or game that has focus (NanoFocus.h: never Nano's
// own menus, and never the launcher's wallpaper). The button map raised alone holds at once, as the
// Quick Menu does; with nothing to map the raise goes down again at once, and so does the hold.
inline bool raiseHolds(bool settingOn, bool wallpaper, RaiseKind kind, nanofocus::FocusKind focus) {
    return settingOn && !wallpaper && focus != nanofocus::FocusKind::None && raiseKindHolds(kind);
}

// Whether the mouse is Nano's under a touch-only raise of this kind (sys.gammaos.nano.mouse_hold): a menu
// the user summoned or the keyboard they type with, which Nano's cursor operates. Not a pop-up, toast or
// clock that came by itself: a game driven by a mouse keeps it (nothing takes the game's controller).
// (nano-144 dualfocus48, from NanoSuspendPlan.h; W39-SYNC035B.)
inline bool raiseTakesMouse(RaiseKind kind) {
    switch (kind) {
    case RaiseKind::QuickMenu:
    case RaiseKind::Applications:
    case RaiseKind::ButtonMap:
    case RaiseKind::PowerHold:
    case RaiseKind::Keyboard:
    case RaiseKind::ControlCenter:
        return true;
    default:
        return false;
    }
}

// What an overlay raise does to the app with focus, to its input and to Nano's own reading of the pad
// (nano-144 dualfocus48, owner decisions D1 and R2; ported from NanoSuspendPlan.h, W39-SYNC035B). Single
// screen (and a Dual Screen with no game on the main screen) is what it always was: the raise drops the
// app's input, Nano reads the pad, and the user-summoned menus hold the game (freeze: the caller still
// gates it on the setting and the wallpaper, raiseHolds, and holds through GamePause, kReasonMenu). In
// Dual Screen over a game on the main screen the Quick Menu, the Applications view and the power-hold
// menu are touch-only on the second screen: the game keeps running, keeps the controller (no drop of its
// input), and Nano does not read the pad for them. The keyboard for the game's own text field, the
// controller view (it is the pad's own screen) and pop-ups need the pad, so they are as on a single screen.
struct Treatment {
    bool freeze = false;     // the raise holds the app with focus (kReasonMenu, gated by raiseHolds)
    bool dropInput = true;   // the app's input is dropped while the overlay is up
    bool readPad = true;     // Nano acts on the pad (d-pad, sticks and buttons) for the overlay
};

// A raise of this kind is touch-only on the second screen when a game runs on the main screen.
inline bool dualTouchOnlyKind(RaiseKind kind) {
    return kind == RaiseKind::QuickMenu || kind == RaiseKind::Applications || kind == RaiseKind::PowerHold;
}

// dualOverGame: Dual Screen, the second screen can show Nano's UI, and a game or app runs on the main
// screen (NanoMenu::dualGameOnMain). promptFromMainApp: a pop-up (RaiseKind::Prompt) the main screen's
// app asked for (an emulator's USB permission). Owner, 2026-12-08: in Dual Screen pop-ups go to the
// second screen, touch-only, and never take the controller, unless they come from the game itself:
// then they stay on the main screen and take it.
//
// secondPad (swaproles49; unreachable since the owner chose the single screen menu for no mouse,
// swaproles-2, so production always passes false): the built-in screen is the main screen and the second
// screen is a monitor with no mouse. The game keeps running (no hold) but does not read the controller
// while the menu is up (dropInput), and Nano reads it.
inline Treatment raiseTreatment(RaiseKind kind, nanofocus::FocusKind focus, bool dualOverGame,
                                bool promptFromMainApp = true, bool secondPad = false) {
    Treatment t;
    const bool touchOnlyKind =
            dualTouchOnlyKind(kind) || (kind == RaiseKind::Prompt && !promptFromMainApp);
    if (dualOverGame && focus != nanofocus::FocusKind::None && touchOnlyKind) {
        t.freeze = false;
        t.dropInput = false;
        t.readPad = false;
        return t;
    }
    t.freeze = focus != nanofocus::FocusKind::None && raiseKindHolds(kind);
    // The controller view still takes the pad, but in Dual Screen over a game it does not hold it: the
    // overlay never pauses the game there (owner rule R2).
    if ((dualOverGame || secondPad) && kind == RaiseKind::ButtonMap) t.freeze = false;
    if (secondPad && focus != nanofocus::FocusKind::None && dualTouchOnlyKind(kind)) t.freeze = false;
    return t;
}

// A pad event, by Linux input type and code: a gamepad or d-pad button, a trigger-happy button, a
// stick, trigger or hat axis, or an arrow or Enter key (the d-pad of a device that reports keys).
// Not the Anbernic or Home function button (BTN_MODE, F10), Back, Power, Volume, the touchscreen, a
// mouse or a physical keyboard's letters: those stay Nano's while a touch-only menu is up, so the
// button chord still reaches the Quick Menu and Home (owner rule R1).
inline bool isPadEvent(int type, int code) {
    constexpr int kEvKey = 1, kEvAbs = 3;
    if (type == kEvKey) {
        if (code >= 0x130 && code <= 0x13e) return code != 0x13c;   // BTN_SOUTH..BTN_THUMBR, not BTN_MODE
        if (code >= 0x220 && code <= 0x223) return true;            // BTN_DPAD_*
        if (code >= 0x2c0 && code <= 0x2e7) return true;            // BTN_TRIGGER_HAPPY*
        return code == 103 || code == 105 || code == 106 || code == 108 || code == 28;   // arrows, Enter
    }
    if (type == kEvAbs) {
        return (code >= 0 && code <= 5) || code == 9 || code == 10 || code == 0x10 || code == 0x11;
    }
    return false;
}

// Things the overlay does while the game is held, and what each needs first (PLAN.md section 1.4).
enum class Action {
    Hide,                  // the overlay goes away (Back, Resume, the function button)
    Close,                 // Close Game / Close App
    KillAll,               // Kill All Apps
    LaunchOther,           // a game or app started from the overlay (the old one saves and quits on Esc)
    PowerWithQuickResume,  // Power Off / Restart while Quick Resume saves the game first
    PowerPlain,            // Power Off / Restart with nothing to save (the game still gets its Esc)
    Orientation,           // Screen Orientation (the app lays itself out again)
    MoveScreen,            // Move to Other Screen, Second Screen moves
    ScreenOff,             // the screen turns off with the overlay up
    MenuOnly,              // anything that changes only system state (brightness, Wi-Fi, settings)
};

enum class Need {
    Resume,      // GamePause::resume (the overlay goes away)
    Close,       // GamePause::closeGame: no resume first (a frozen or hung app closes the same)
    LetRun,      // GamePause::letRun, then act: the app must run to do its part (Kill All: thawed
                 // before its force-stop, as nano-144 does)
    Nothing,     // stay as it is
};

inline Need needFor(Action a) {
    switch (a) {
    case Action::Hide: return Need::Resume;
    case Action::Close: return Need::Close;
    case Action::KillAll:
    case Action::LaunchOther:
    case Action::PowerWithQuickResume:
    case Action::PowerPlain:
    case Action::Orientation:
    case Action::MoveScreen: return Need::LetRun;
    case Action::ScreenOff:
    case Action::MenuOnly: return Need::Nothing;
    }
    return Need::Nothing;
}

// The reasons Nano holds the game for. Each change returns the Op the platform carries out; the game
// is paused exactly while reasons() is not 0. Not thread-safe: one thread owns it.
class Hold {
 public:
    // Adds `reason`. kPause when the set was empty, kChange when it grew.
    Op add(unsigned reason) {
        const unsigned before = mReasons;
        mReasons |= reason;
        if (before == 0 && mReasons != 0) return Op::kPause;
        return mReasons != before ? Op::kChange : Op::kNone;
    }
    // Removes `reason`. kResume when it was the last one, kChange when others are left.
    Op remove(unsigned reason) {
        if ((mReasons & reason) == 0) return Op::kNone;
        mReasons &= ~reason;
        return mReasons == 0 ? Op::kResume : Op::kChange;
    }
    // The game is going away (Close Game, Kill All, a launch over it, a power-off): every reason is
    // dropped, and kAbandon when it was held, never kResume (Close Game does not resume the game
    // first).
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

// How the platform lets go of a game Nano held when it leaves the overlay: Close Game, Kill All, a
// launch from the overlay over it, a power-off, and the microSD move's
// RetroArch stop. One rule for every exit, so they cannot drift apart.
enum class Release {
    kNone,              // Nano did not hold it: nothing to do
    kResume,            // kept running, and nothing starts over it: GamePause::resume (returns at once)
    kResumeKept,        // kept running, and another app starts over it: GamePause::resumeKept, which
                        // blocks until the pause is undone, so it never lands on that app
    kAbandonExitKey,    // closing through its exit key: GamePause::abandon(true), before the key
    kAbandonAfterGone,  // closed without a key (force-stopped, Close Game): GamePause::abandon(false),
                        // after it
};

// held: Hold::close() returned kAbandon (or, off the render thread, the microSD move's RetroArch stop
// read NanoMenu's mGameHeldRetroArch at that moment). keptRunning: the app stays alive (Keep Running
// in Background, a foreground service). exitKey: it is asked to quit through its exit key
// (RetroArch's Esc). nextAppStarts: another app is started over it right after (a
// launch from the overlay).
//
// A kept app with nothing started over it gets a plain resume: the overlay launcher (an SF layer) or
// Nano's DRM home takes the screen, not an activity, so the pause activity's finish cannot land on
// another app, and those exits run on the render thread, which must not wait for it.
inline Release releaseCall(bool held, bool keptRunning, bool exitKey, bool nextAppStarts) {
    if (!held) return Release::kNone;
    if (keptRunning) return nextAppStarts ? Release::kResumeKept : Release::kResume;
    return exitKey ? Release::kAbandonExitKey : Release::kAbandonAfterGone;
}

// Whether the call blocks (abandon and resumeKept, NanoPlatform.h): its caller runs off the render
// thread, except on a power-off path, which already blocks it for seconds.
inline bool releaseBlocks(Release r) {
    return r == Release::kResumeKept || r == Release::kAbandonExitKey || r == Release::kAbandonAfterGone;
}

// Whether the exit calls GamePause::stopping before its stop (the force-stop or Close Game's close on
// Android; on Linux the stage's `close`, or `close now` for Close Game): an app closed without its
// exit key. A gated game on Linux could not read the ladder's QUIT or SIGTERM until abandon(false)
// after it, and would lose its save-on-exit to the ladder's SIGKILL; stopping opens the gate first
// and returns at once (NanoPlatform.h). Close Game's `close now` sends the game nothing and kills it
// at once (DECISIONS.md OA-80). The firmware's stopping does nothing: its force-stop and its
// terminate are hard kills, of a frozen app too.
inline bool releaseStopsFirst(Release r) {
    return r == Release::kAbandonAfterGone;
}

// ---- Android's drivers (platform/firmware/GamePause.cpp; Linux has the hook's gate instead) ----

// ShaderControl's pause activity (Driver::kLifecycle below): singleInstance, in its own task, so
// while it is in front the ResumedActivity is this component and not the game. It is never the app
// under the overlay: NanoMenuOverlay.cpp's foreground resolve treats it as no app, so a raise while
// a resume is still finishing it falls back to the launch's package rather than pausing, closing or
// keeping ShaderControl in the game's place. Matched by component, so ShaderControl's own UI can
// still be the foreground app.
constexpr const char* kPauseActivityPackage = "com.gammaos.shadercontrol";
constexpr const char* kPauseActivity = "com.gammaos.shadercontrol/.NanoPauseActivity";

// `component` ("package/class", as dumpsys prints it, with the class short or in full) is the pause
// activity.
inline bool isPauseActivity(const std::string& component) {
    const std::string pkg = kPauseActivityPackage;
    if (component.size() <= pkg.size() || component.compare(0, pkg.size(), pkg) != 0 ||
        component[pkg.size()] != '/') {
        return false;
    }
    const std::string cls = component.substr(pkg.size() + 1);
    return cls == ".NanoPauseActivity" || cls == pkg + ".NanoPauseActivity";
}

// How the Android build pauses a game: the "pause" object of its hotkey profile (mods/hotkeys/*.json,
// HOTKEYS.md), {"driver": ..., "fallback": ...}.
enum class Driver {
    kAppCtl,         // "appctl" (the default, nano-144's suspend): system_server's thimsy_app_control
                     // freezes the app as Android's cached-app freezer does (binder first, then the
                     // cgroup v2 freezer), pausing its audio players before and starting them after
                     // (2b25591a). Only a package: nothing else is held
    kLifecycle,      // "lifecycle": ShaderControl's transparent NanoPauseActivity in front of the game,
                     // which gets onPause and loses focus and pauses itself, audio included. The PSP
                     // clock's pause (clockChoice)
    kRetroArchCmd,   // "retroarch_cmd": RetroArch's command port on 127.0.0.1:55355, GET_STATUS then
                     // PAUSE_TOGGLE only when it is playing
    kSigStop,        // "sigstop": SIGSTOP and SIGCONT of the package's processes; opt-in only, since a
                     // binder call into a stopped app waits (the deadlock NanoMenuOverlay.cpp recorded)
    kNone,           // "none": the game keeps running under the menu
};

inline const char* driverName(Driver d) {
    switch (d) {
    case Driver::kAppCtl: return "appctl";
    case Driver::kLifecycle: return "lifecycle";
    case Driver::kRetroArchCmd: return "retroarch_cmd";
    case Driver::kSigStop: return "sigstop";
    case Driver::kNone: return "none";
    }
    return "none";
}

// Whether d stops the app's processes: it can do nothing itself (save, lay itself out) until let run.
inline bool freezes(Driver d) { return d == Driver::kAppCtl || d == Driver::kSigStop; }

// `name` as a driver; `otherwise` for "" and for a name it does not know.
inline Driver driverFromName(const std::string& name, Driver otherwise) {
    if (name == "appctl") return Driver::kAppCtl;
    if (name == "lifecycle") return Driver::kLifecycle;
    if (name == "retroarch_cmd") return Driver::kRetroArchCmd;
    if (name == "sigstop") return Driver::kSigStop;
    if (name == "none") return Driver::kNone;
    return otherwise;
}

// A profile's choice: the driver, and the one used when it cannot take hold of the game
// (thimsy_app_control refuses, RetroArch's port does not answer, the pause activity does not start,
// the package has no process).
struct Choice {
    Driver first = Driver::kAppCtl;
    Driver fallback = Driver::kNone;
};

// The profile's "driver" and "fallback" strings ("" when absent): appctl, then none, by default. A
// fallback equal to the driver adds nothing, so it becomes none.
inline Choice choiceFrom(const std::string& driver, const std::string& fallback) {
    Choice c;
    c.first = driverFromName(driver, Driver::kAppCtl);
    c.fallback = driverFromName(fallback, Driver::kNone);
    if (c.fallback == c.first) c.fallback = Driver::kNone;
    return c;
}

// The PSP clock's choice from the profile's: never a freeze. Freeze App Under Clock pauses the game
// through its own lifecycle, as nano-144 does (pspClockFreezeApp: "NOT SIGSTOP or the cgroup
// freezer"), so appctl and sigstop become lifecycle; a profile's other drivers stay.
inline Choice clockChoice(Choice c) {
    if (freezes(c.first)) c.first = Driver::kLifecycle;
    if (freezes(c.fallback)) c.fallback = Driver::kLifecycle;
    if (c.fallback == c.first) c.fallback = Driver::kNone;
    return c;
}

// RetroArch's command port (NanoRetroArchCmd.h, the one copy Linux's stage shares): GET_STATUS's
// answer, and PAUSE_TOGGLE only when it is playing, toggled back only if Nano toggled it.
using thimsyra::RaStatus;
using thimsyra::parseRaStatus;
using thimsyra::raToggleAtPause;
using thimsyra::raToggleAtResume;
using thimsyra::raToggleBack;

// A hotkey profile's "pause" object and its packages (nanohotkeys::Profile, read by the firmware).
struct ProfilePause {
    std::vector<std::string> packages;
    std::string driver;     // "" when the profile has no "pause" object
    std::string fallback;
};

// The choice of the profile whose packages name `pkg` (exact or a prefix with '*', NanoPackageMatch.h;
// the first such profile wins), else the "*" profile's (fallback.json; the last one listed), else
// appctl then none.
inline Choice choiceForPackage(const std::vector<ProfilePause>& profiles, const std::string& pkg) {
    const ProfilePause* any = nullptr;
    for (const auto& p : profiles) {
        for (const auto& e : p.packages) {
            if (e == "*") {
                any = &p;
                continue;
            }
            if (nanopkg::packageMatches(e, pkg)) return choiceFrom(p.driver, p.fallback);
        }
    }
    return any ? choiceFrom(any->driver, any->fallback) : Choice();
}

// What kAbandon does with the driver holding the game. A closing game is never resumed the way a
// menu close resumes it; a driver whose pause keeps an exit key from the game lets it through first,
// and one that would otherwise stay behind (the activity in front, a stopped or frozen process) is
// cleared once the game is gone. A game kept running while another app starts over it (Keep Running
// in Background, a foreground service; nanoplat::GamePause::resumeKept) is not closing: every
// driver's pause is undone as a menu close undoes it, RetroArch's PAUSE_TOGGLE included, so Nano
// never leaves it paused in the background with no record left to undo it.
enum class Undo {
    kNothing,         // nothing to undo: RetroArch quits while paused, and is not toggled back
    kBeforeExitKey,   // undo, and (lifecycle) wait for the game to be in front, then the exit key
    kAfterGameGone,   // wait for the game's processes to end (bounded), then undo
    kResume,          // kept running: undo as a menu close does, and (lifecycle) wait for the game to
                      // be in front, so the pause activity never lands on the next app
};

inline Undo abandonUndo(Driver d, bool exitKey, bool keptRunning) {
    if (keptRunning) return d == Driver::kNone ? Undo::kNothing : Undo::kResume;
    switch (d) {
    case Driver::kAppCtl:      // a frozen app reads no key: thawed first (nano-144's resume-and-wait)
    case Driver::kLifecycle:
    case Driver::kSigStop:
        return exitKey ? Undo::kBeforeExitKey : Undo::kAfterGameGone;
    case Driver::kRetroArchCmd:
    case Driver::kNone:
        return Undo::kNothing;
    }
    return Undo::kNothing;
}

// ---- Android's respawn record ----

// What the worker holds through lifecycle, retroarch_cmd or sigstop, written to
// /data/local/tmp/.nano_overlay_paused before it acts, so a later overlay process undoes it if this one
// dies while it holds the game: "<driver> <toggled> <package>\n". appctl needs none: system_server
// resumes what a dead overlay suspended (its death token).
struct PauseRecord {
    Driver driver = Driver::kNone;
    bool toggled = false;   // retroarch_cmd: Nano sent PAUSE_TOGGLE
    std::string package;    // "" when the record has none
};

inline std::string formatRecord(const PauseRecord& r) {
    return std::string(driverName(r.driver)) + (r.toggled ? " 1 " : " 0 ") + r.package + "\n";
}

// The record in `text`; false when it names no driver Nano knows or has no toggled flag (empty, cut
// short, or not a record), and then *out is left as it was.
inline bool parseRecord(const std::string& text, PauseRecord* out) {
    std::vector<std::string> words;
    size_t i = 0;
    while (i < text.size() && words.size() < 3) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n' || text[i] == '\r')) i++;
        size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\t' && text[j] != '\n' && text[j] != '\r') j++;
        if (j > i) words.push_back(text.substr(i, j - i));
        i = j;
    }
    if (words.size() < 2 || (words[1] != "0" && words[1] != "1")) return false;
    const Driver d = driverFromName(words[0], Driver::kNone);
    if (d == Driver::kNone && words[0] != "none") return false;   // not a driver Nano knows
    out->driver = d;
    out->toggled = words[1] == "1";
    out->package = words.size() > 2 ? words[2] : std::string();
    return true;
}

// What a respawned overlay does about a record an earlier one left.
enum class Recovery {
    kNothing,          // nothing of Nano's is left on the game
    kFinishActivity,   // lifecycle: the pause activity is still there; finish it
    kToggleBack,       // retroarch_cmd: Nano toggled it and RetroArch is still paused; PAUSE_TOGGLE
};

// The probes are asked only for the record's own driver: whether NanoPauseActivity is still running
// (dumpsys), and RetroArch's GET_STATUS now. Stopped pids (sigstop) are NanoMenuOverlay.cpp's frozen
// marker's, continued before this runs; appctl and "none" left no record.
inline Recovery recoverAction(const PauseRecord& r, const std::function<bool()>& activityRunning,
                              const std::function<RaStatus()>& raStatusNow) {
    switch (r.driver) {
    case Driver::kLifecycle:
        return activityRunning() ? Recovery::kFinishActivity : Recovery::kNothing;
    case Driver::kRetroArchCmd:
        return raToggleBack(r.toggled, raStatusNow) ? Recovery::kToggleBack : Recovery::kNothing;
    case Driver::kAppCtl:
    case Driver::kSigStop:
    case Driver::kNone:
        return Recovery::kNothing;
    }
    return Recovery::kNothing;
}

// ---- Android's worker: its queue and its state (platform/firmware/GamePause.cpp runs them) ----
//
// One worker carries every request out in the order the overlay made them, so a resume can never
// land before the pause it follows (nano-144's NanoAppSuspendClient worker and its RequestQueue,
// folded in here, W34-1). Each request carries when it was made (madeNs, the client's request clock),
// and thimsy_app_control carries out only the latest request per package, so a suspend that lands
// late, after its resume, is dropped as superseded instead of freezing the app again.

// What a request acts on: the app's package.
struct Target {
    std::string pkg;

    bool valid() const { return !pkg.empty(); }
    bool operator==(const Target& o) const { return pkg == o.pkg; }
    bool operator!=(const Target& o) const { return !(*this == o); }
    bool operator<(const Target& o) const { return pkg < o.pkg; }
};

// How a driver's call ended.
enum class Sent {
    kOk,        // it took effect
    kFailed,    // it did not (a definite answer)
    kNoNeed,    // a suspend of an app that has ended, or that a later request already let run: nothing
                // to pause, so the profile's fallback is not tried either
    kUnknown,   // no answer in time: system_server may still carry it out (a binder call cannot be
                // cancelled), so a suspend with no answer may freeze the app later
    kRetry,     // a suspend that froze nothing because the app's binder was busy (nano-144
                // NOT_FROZEN): the app runs, and the suspend is sent again a little later
};

// thimsy_app_control's statuses (NanoAppSuspendClient.h names them for the callers, the same
// values), and the client's own (negative). nano-144's NanoSuspendPlan.h status, ported at
// CU-SYNC54: kNotFrozen is new in builds 52-54.
namespace status {
constexpr int kOk = 0;
constexpr int kPartial = 1;       // some of the app's processes frozen (or the service failed inside)
constexpr int kUnsupported = 2;
constexpr int kRefused = 3;
constexpr int kNotRunning = 4;
constexpr int kDenied = 5;
constexpr int kSuperseded = 6;
constexpr int kNotFrozen = 7;     // nothing could be frozen (binder busy every try): ask again later
constexpr int kNoService = -1;
constexpr int kTimedOut = -2;
constexpr int kTransport = -3;
}  // namespace status

// One thimsy_app_control operation, for sentOutcome.
enum class AppCtlOp { kSuspend, kResume, kTerminate };

// How the service's status ends a request. No answer (stuck, or the call failed on the way) is
// kUnknown: a suspend may still land, so a resume must follow it. A suspend that froze nothing
// (kNotFrozen: Dolphin's binder busy at the raise, build 52) is kRetry: it was a success before,
// so the game ran on under the menu. A resume that found nothing frozen, or lost to a later
// request, ended this process's suspension all the same.
inline Sent sentOutcome(AppCtlOp op, int st) {
    if (st == status::kTimedOut || st == status::kTransport) return Sent::kUnknown;
    switch (op) {
    case AppCtlOp::kSuspend:
        if (st == status::kNotFrozen) return Sent::kRetry;
        if (st == status::kNotRunning || st == status::kSuperseded) return Sent::kNoNeed;
        return st == status::kOk || st == status::kPartial ? Sent::kOk : Sent::kFailed;
    case AppCtlOp::kResume:
        return st == status::kOk || st == status::kNotRunning || st == status::kSuperseded ? Sent::kOk
                                                                                            : Sent::kFailed;
    case AppCtlOp::kTerminate:
        return st == status::kOk || st == status::kNotRunning ? Sent::kOk : Sent::kFailed;
    }
    return Sent::kFailed;
}

// The delay before each further try of a suspend that froze nothing (Sent::kRetry), in ms: the
// service already tried for ~150 ms; these give the app's binder a little longer, then it is given
// up (the game runs under the menu, as before, and the next raise tries again). -1: no try left.
inline int64_t suspendRetryDelayMs(int attempt) {
    constexpr int64_t kDelays[] = {200, 400, 800};
    return attempt >= 0 && attempt < (int)(sizeof(kDelays) / sizeof(kDelays[0])) ? kDelays[attempt] : -1;
}

// A key's name for the logs: which key closed the Quick Menu or the Button Map (diagnostics,
// build 52: PPSSPP lost its sound after the map; Back and L2 are bound to PPSSPP's own Pause).
// Linux evdev codes.
inline const char* closeKeyName(int code) {
    switch (code) {
    case 1: return "Esc";
    case 28: return "Enter";
    case 68: return "F10 (function)";
    case 102: return "Home";
    case 116: return "Power";
    case 158: return "Back";
    case 0x111: return "mouse right";
    case 0x130: return "South (A)";
    case 0x131: return "East (B)";
    case 0x133: return "North (X)";
    case 0x134: return "West (Y)";
    case 0x136: return "L1";
    case 0x137: return "R1";
    case 0x138: return "L2";
    case 0x139: return "R2";
    case 0x13a: return "Select";
    case 0x13b: return "Start";
    case 0x13c: return "Mode";
    default: return "other";
    }
}

// Whether a pause is to be asked for: not yet asked in this raise, or asked and the app is not
// (or no longer going to be) suspended - the suspend gave up (busy) or failed, and a later call
// in the same raise asks again. Not while one is waiting, in flight or scheduled to be tried
// again (clientEffective), so no duplicate is queued.
inline bool needsSuspend(bool raiseSuspended, bool clientEffective) {
    return !raiseSuspended || !clientEffective;
}

// One call of nanoplat::GamePause, in the order the overlay made them.
enum class Kind { kPause, kResume, kAbandon, kLetRun, kClose, kRecover, kWait };

struct Request {
    Kind kind = Kind::kPause;
    Target target;             // kPause, kClose: the game under the overlay; kResume: only this
                               // game when valid (resumeTarget), every held game when not
    unsigned reasons = 0;      // kPause: the hold's set of reasons now (Hold::reasons())
    bool exitKey = false;      // kAbandon: abandon(true)
    bool keptRunning = false;  // kAbandon from resumeKept: the game stays, so its pause is undone
    int64_t madeNs = 0;        // when the overlay made the call (0: when the driver sends it)
    int attempt = 0;           // kPause: which try this is (0 first; suspendRetryDelayMs between)
    int64_t dueMs = 0;         // kPause retry: not before this uptime ms (0: at once)
    Target closing;            // kResume of every game, kLetRun (set by PauseQueue::take): the game
                               // whose close waits behind it, left as it is; any other game runs
};

// The worker's queue, with tickets for the calls that wait (abandon, resumeKept, letRun, closeGame,
// waitSent). Not thread-safe: the platform holds its mutex around every call; any thread posts, the
// worker takes.
//
// A suspend that froze nothing (Sent::kRetry) is not retried inline on the worker (SYNC54 slice 5,
// nano-144's scheduled retries): the worker hands the request back (Outcome::retry) and the platform
// schedules it here again under its first ticket (scheduleRetry), due after suspendRetryDelayMs. While
// it waits, later requests run first: a resume (of that game, or of every game), an abandon, a letRun,
// a close of that game, or any new pause cancels it (post() settles its ticket), so a game the menu
// already let go is never frozen by a retry that lands after its resume. A waitSent behind it still
// waits for it: its ticket settles only when the retry is carried out, given up or cancelled.
class PauseQueue {
 public:
    // Adds `r`; its ticket, which done() reaches once the worker has carried r out, skipped it, or
    // cancelled it as a scheduled retry (below). Posting a request that lets the game go, or a new
    // pause, cancels a scheduled retry it supersedes.
    uint64_t post(Request r) {
        if (r.kind == Kind::kPause)
            for (const Entry& e : mQueue)
                if (isRetry(e.request) && e.request.target == r.target && e.request.attempt > r.attempt)
                    r.attempt = e.request.attempt;   // the tries stay bounded (cancelRetriesFor)
        cancelRetriesFor(r);
        const uint64_t ticket = ++mPosted;
        mQueue.push_back(Entry{std::move(r), ticket});
        return ticket;
    }
    bool empty() const { return mQueue.empty(); }

    // The scheduled retry waiting now, for the platform's read-back (GamePause::held): its target,
    // or an invalid Target when none waits.
    Target retryTarget() const {
        for (const Entry& e : mQueue)
            if (isRetry(e.request)) return e.request.target;
        return Target();
    }
    // When a request may run: 0 when take() has one for now (or nothing waits), else the time the
    // scheduled retry in front is due.
    int64_t nextDueMs(int64_t nowMs) const {
        return mQueue.empty() || runnableAt(nowMs) < mQueue.size() ? 0 : mQueue.front().request.dueMs;
    }

    // One step of the worker: the request to carry out (run), and the tickets it settles (its own,
    // and a paired resume's in the skip below).
    struct Next {
        Request request;
        bool run = true;
        uint64_t ticket = 0;
        uint64_t pairedTicket = 0;   // the resume taken with a skipped pause, else 0
        uint64_t count = 1;          // requests settled, as before (for logs and old tests)
    };
    // The front request that may run at nowMs; call only when !empty() and nextDueMs(nowMs) == 0.
    //   - A close waiting behind it: a pause or resume of the game it closes is not carried out. The
    //     game is closed as it is, frozen or not, never thawed first (a frozen or hung app closes the
    //     same). A request for another game is carried out: dropped, that game would stay frozen with
    //     nothing left to wake it (or run on under the menu). A resume of every game and a letRun name
    //     none, so they run, told which game to leave alone (Request::closing).
    //   - A pause with its resume right behind it while the worker holds nothing (the menu opened and
    //     closed before the pause reached the game) is taken with that resume, and neither runs.
    //     While a game is held the pair is not skipped: the pause does nothing then, and the resume
    //     must still undo the hold. `held` is PauseWorker::remembers(), which counts a menu hold let
    //     run and a scheduled retry too: its resume must still forget it. A resume of another game
    //     does not pair with this pause.
    //   - A scheduled retry not yet due is stepped over by what runnableAt says may go first.
    Next take(bool held, int64_t nowMs = 0) {
        const size_t at = runnableAt(nowMs);
        Next n;
        n.request = std::move(mQueue[at].request);
        n.ticket = mQueue[at].ticket;
        mQueue.erase(mQueue.begin() + (long)at);
        const Kind k = n.request.kind;
        if ((k == Kind::kPause || k == Kind::kResume) && closeWaitsFor(n.request.target)) {
            n.run = false;
            return n;
        }
        if ((k == Kind::kResume && !n.request.target.valid()) || k == Kind::kLetRun)
            n.request.closing = nextClosed();
        if (k == Kind::kPause && !held && !mQueue.empty() && mQueue.front().request.kind == Kind::kResume &&
            (!mQueue.front().request.target.valid() || mQueue.front().request.target == n.request.target)) {
            n.pairedTicket = mQueue.front().ticket;
            mQueue.pop_front();
            n.run = false;
            n.count = 2;
        }
        return n;
    }
    // The worker has carried out (or skipped) n.
    void finish(const Next& n) {
        settle(n.ticket);
        if (n.pairedTicket) settle(n.pairedTicket);
    }
    // n's pause froze nothing and is tried again at dueMs, under n's ticket (so a waitSent behind
    // it still waits). False when a request already queued cancels it (a resume of its game posted
    // while the worker was trying): the ticket settles instead and nothing is scheduled.
    bool scheduleRetry(const Next& n, Request r, int64_t dueMs) {
        for (const Entry& e : mQueue)
            if (cancels(e.request, r.target)) {
                settle(n.ticket);
                return false;
            }
        r.dueMs = dueMs;
        mQueue.push_front(Entry{std::move(r), n.ticket});
        return true;
    }
    bool done(uint64_t ticket) const { return ticket <= mDoneWatermark || mSettledAhead.count(ticket) != 0; }

 private:
    struct Entry {
        Request request;
        uint64_t ticket;
    };
    static bool isRetry(const Request& r) { return r.kind == Kind::kPause && r.attempt > 0; }
    // The request that may run at nowMs: the front one, unless it is a scheduled retry not due yet
    // (scheduleRetry puts it in front). Then the first behind it that has nothing to do with it: a
    // recover, or a resume or close of another game. What cancels it has removed it (post()), and a
    // waitSent behind it waits, whatever comes after that. mQueue.size() when nothing may run.
    size_t runnableAt(int64_t nowMs) const {
        if (mQueue.empty()) return 0;
        const Request& front = mQueue.front().request;
        if (!isRetry(front) || front.dueMs <= nowMs) return 0;
        for (size_t i = 1; i < mQueue.size(); i++) {
            const Request& r = mQueue[i].request;
            if (r.kind == Kind::kRecover) return i;
            if ((r.kind == Kind::kResume || r.kind == Kind::kClose) && r.target.valid() &&
                r.target != front.target)
                return i;
        }
        return mQueue.size();
    }
    // Whether posting `r` cancels a scheduled retry of `t`: the game is let go (a resume of it or
    // of every game, an abandon, a letRun, its close), or a new pause supersedes the old ask (the
    // same game with a new set of reasons, or another game raised over it).
    static bool cancels(const Request& r, const Target& t) {
        switch (r.kind) {
        case Kind::kPause:
        case Kind::kAbandon:
        case Kind::kLetRun:
            return true;
        case Kind::kResume:
            return !r.target.valid() || r.target == t;
        case Kind::kClose:
            return r.target == t;
        case Kind::kRecover:
        case Kind::kWait:
            return false;
        }
        return false;
    }
    void cancelRetriesFor(const Request& r) {
        for (size_t i = 0; i < mQueue.size();) {
            if (isRetry(mQueue[i].request) && cancels(r, mQueue[i].request.target)) {
                // A new pause of the same game keeps the try count, so the retries stay bounded
                // however often the reasons change while the app's binder is busy.
                settle(mQueue[i].ticket);
                mQueue.erase(mQueue.begin() + (long)i);
            } else {
                i++;
            }
        }
    }
    void settle(uint64_t ticket) {
        if (ticket == 0 || done(ticket)) return;
        if (ticket == mDoneWatermark + 1) {
            mDoneWatermark = ticket;
            while (mSettledAhead.erase(mDoneWatermark + 1) != 0) mDoneWatermark++;
        } else {
            mSettledAhead.insert(ticket);
        }
    }
    // Whether a close of `t` waits.
    bool closeWaitsFor(const Target& t) const {
        for (const Entry& e : mQueue)
            if (e.request.kind == Kind::kClose && e.request.target == t) return true;
        return false;
    }
    // The game of the first close waiting, or an invalid Target.
    Target nextClosed() const {
        for (const Entry& e : mQueue)
            if (e.request.kind == Kind::kClose) return e.request.target;
        return Target();
    }

    std::deque<Entry> mQueue;
    std::set<uint64_t> mSettledAhead;   // settled out of order (a cancelled retry ahead of its resume)
    uint64_t mPosted = 0;
    uint64_t mDoneWatermark = 0;
};

// How long the launch of an app waits for a close of the same app that is still under way. Longer than the
// two waits a quit to the launcher can hold: 10 s for RetroArch's save (kEscWaitMs), and dumpsys' own 10 s.
constexpr int kCloseBeforeLaunchMs = 12000;

// The apps being ended now, off the render thread, while the home is up already: by Close Game
// (GamePause::closeGame) or a quit to the overlay launcher (overlayQuitToHome). The next game picked there
// is often one of the same app (RetroArch): started before the close is through, it would be ended by it,
// so its launch waits (GamePause::waitClosed). Any thread.
class ClosesUnderWay {
 public:
    void begin(const std::string& pkg) {
        std::lock_guard<std::mutex> lk(mMutex);
        mPkgs.insert(pkg);
    }
    void end(const std::string& pkg) {
        std::lock_guard<std::mutex> lk(mMutex);
        const auto it = mPkgs.find(pkg);
        if (it != mPkgs.end()) mPkgs.erase(it);   // one of them: a second close of pkg still counts
        mEnded.notify_all();
    }
    // True once no close of pkg is under way, at once when there is none; false after timeoutMs.
    bool waitEnded(const std::string& pkg, int timeoutMs) {
        std::unique_lock<std::mutex> lk(mMutex);
        return mEnded.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return mPkgs.count(pkg) == 0; });
    }

 private:
    std::mutex mMutex;
    std::condition_variable mEnded;
    std::multiset<std::string> mPkgs;   // guarded by mMutex
};

// The app's input (sys.gammaos.nano.drop_input) while a game that is being closed saves on its Esc. The gate
// drops an injected Esc like any key, so a close opens it and keeps it open until the game has gone: the Esc
// is sent again at 1.5 s and 3.5 s, and a game that never gets one is force-stopped without its save.
// Meanwhile Nano's menu is still up, and whatever takes the pad back for it (the once a second look while an
// app is on the second screen, a touch-only menu that ends) must not shut the gate. The property is written
// under the mutex, so a take cannot land just after the open. Any thread.
class EscGate {
 public:
    explicit EscGate(std::function<void(bool shut)> write) : mWrite(std::move(write)) {}

    void open() {   // before the first Esc
        std::lock_guard<std::mutex> lk(mMutex);
        mWaits++;
        mWrite(false);
    }
    void close(bool shut) {   // the game has gone, or its time is up; shut: Nano's menu keeps the pad
        std::lock_guard<std::mutex> lk(mMutex);
        if (mWaits > 0) mWaits--;
        if (shut && mWaits == 0) mWrite(true);
    }
    // Nano takes the pad from the app. False, and nothing written, while a game still saves.
    bool take() {
        std::lock_guard<std::mutex> lk(mMutex);
        if (mWaits > 0) return false;
        mWrite(true);
        return true;
    }

 private:
    std::mutex mMutex;
    std::function<void(bool shut)> mWrite;
    // Guarded by mMutex: a quit can wait for the same game as the next launch or as a file move. The last to
    // end decides, so each says for itself whether the menu keeps the pad.
    int mWaits = 0;
};

// What the worker does to the game, one driver at a time: the firmware's binder calls, am start,
// RetroArch's UDP port, /proc, kill and the record file.
class Drivers {
 public:
    virtual ~Drivers() = default;
    virtual Choice choiceFor(const std::string& pkg) = 0;                 // the game's hotkey profile
    virtual Sent engage(Driver d, const Target& t, int64_t madeNs) = 0;   // never kNone
    virtual Sent undo(Driver d, const Target& t, int64_t madeNs) = 0;     // engage's pause, undone as a menu close does
    // undo had no answer (Sent::kUnknown): sent again off the worker, as made at madeNs, until it is
    // answered (bounded). A later engage of t wins over it. Returns at once.
    virtual void undoLater(Driver d, const Target& t, int64_t madeNs) = 0;
    virtual void waitInFront(const std::string& pkg) = 0;                 // bounded
    virtual void waitGone(const Target& t) = 0;                           // bounded
    virtual void close(const Target& t, int64_t madeNs) = 0;              // Close Game: the firmware's terminate
    virtual void forget(Driver d) = 0;                                    // drop what engage recorded for d
    virtual void recoverRecord() = 0;                                     // the respawn record (recoverAction)
};

// What the worker did with one request, for its log line.
struct Outcome {
    enum What {
        kNothing, kPaused, kLeftRunning, kResumed, kStillPaused, kLeftForClose, kResumedKept, kLetRun,
        kClosed, kRecovered,
    };
    What what = kNothing;
    Driver driver = Driver::kNone;   // the driver that holds (or held) the game
    Driver tried = Driver::kNone;    // kPaused, kLeftRunning: the first choice, when it could not hold
    bool fellBack = false;
    bool exitKey = false;            // kLeftForClose
    bool clock = false;              // the clock's hold, not the menu's
    Target target;
    // The pause froze nothing (Sent::kRetry) and is tried again: the platform schedules
    // retryRequest after retryDelayMs (PauseQueue::scheduleRetry), it does not sleep on the
    // worker. The game is not held yet, but the ask stands (PauseWorker::heldTarget).
    bool retry = false;
    Request retryRequest;
    int64_t retryDelayMs = 0;
};

// The worker's state: what it holds, for the menu and for the clock, and with which driver. Touched
// by the worker thread alone.
//
// The two holds are kept apart because Android pauses them differently (nano-144): the menu's raise
// freezes the app (appctl), while the PSP clock's Freeze App Under Clock only fronts the pause activity
// (clockChoice). The clock stands aside while the menu holds the game: a frozen app cannot run onPause,
// and the activity would only queue behind the freeze. The menu summoned on the clock's layer during
// its retract freezes the app too, and the clock's close then finishes its activity. Two holds with
// the same driver share one engagement.
//
// The rules nano-144's request queue kept, here:
//   - a pause of a game already held does nothing, and so does a resume of one that is not;
//   - a pause with no answer (Sent::kUnknown) counts as held, so its resume still goes out; a definite
//     failure leaves the game running, and the driver's fallback is tried;
//   - a resume with no answer is sent again until it is answered (Drivers::undoLater), so the game does
//     not stay frozen until the next menu. A resume that failed or had no answer leaves it held: the
//     next hide tries again. It may have run meanwhile, so the next raise over it pauses it again;
//   - Close Game closes the game as it is, never resumed first, and every hold on it ends with it;
//   - a raise over another app lets the earlier hold go before it holds the new one;
//   - a menu hold let run (letRun) is not taken again until a new raise: a change of the clock's
//     reason while the menu is up leaves the app running (nano-144's overlayEnsureAppRunning forgot
//     the suspend), so the clock alone starts or finishes its activity;
//   - a suspend that froze nothing (Sent::kRetry) is scheduled again (Outcome::retry), never slept
//     out on the worker, and a resume, abandon, letRun or close that reaches the worker first
//     forgets it: the game is let go, not frozen after its resume (SYNC54 slice 5);
//   - a resume naming a game (resumeTarget) lets only that game go: a main screen change's waiting
//     resume can no longer thaw a different game a newer raise holds.
class PauseWorker {
 public:
    explicit PauseWorker(Drivers& drivers) : mDrivers(drivers) {}

    Outcome handle(const Request& r) {
        switch (r.kind) {
        case Kind::kPause:
            return hold(r);
        case Kind::kResume: {
            // The game it names, or every game but the one about to be closed.
            const auto meant = [&r](const Target& t) {
                if (r.target.valid()) return t == r.target;
                return !r.closing.valid() || t != r.closing;
            };
            if (meant(mLetRun)) mLetRun = Target();
            if (meant(mPending)) mPending = Target();
            const Outcome m = meant(mMenu.target) ? letGo(mMenu, r.madeNs, Outcome::kResumed) : Outcome();
            const Outcome c = meant(mClock.target) ? letGo(mClock, r.madeNs, Outcome::kResumed) : Outcome();
            return m.what != Outcome::kNothing ? m : c;
        }
        case Kind::kAbandon: {
            mLetRun = Target();
            mPending = Target();
            const Outcome m = leave(mMenu, r);
            const Outcome c = leave(mClock, r);
            return m.what != Outcome::kNothing ? m : c;
        }
        case Kind::kLetRun:
            // A suspend still scheduled to be tried again is forgotten (the queue cancelled it):
            // the game must run for the action, and the hold's later changes do not freeze it
            // again, as a let-run freeze is not taken again.
            if (mPending.valid() && !mMenu.held()) {
                mLetRun = mPending;
                mPending = Target();
                Outcome o;
                o.what = Outcome::kLetRun;
                o.target = mLetRun;
                return o;
            }
            mPending = Target();
            // Only a frozen app cannot do its part (its Esc save, a Quick Resume save, laying itself
            // out again). The other drivers' pauses leave it able to: their exits go through abandon.
            if (!freezes(mMenu.driver)) return Outcome();
            if (r.closing.valid() && mMenu.target == r.closing) return Outcome();   // closed as it is
            return letRun(r.madeNs);
        case Kind::kClose: {
            mLetRun = Target();
            if (mPending == r.target) mPending = Target();
            mDrivers.close(r.target, r.madeNs);
            Outcome o;
            o.what = Outcome::kClosed;
            o.target = r.target;
            // The terminate ends the freeze: no resume follows. Another driver's pause is cleared once
            // the game has gone, as abandon(false) does; not left to the abandon after the close, which
            // comes only when the overlay still held the game (its resume may be the one this close
            // took over), or the pause activity would be started again every 30 s for a closed game.
            for (Layer* l : {&mMenu, &mClock}) {
                if (!l->held() || l->target != r.target) continue;
                if (l->driver == Driver::kAppCtl) drop(*l);
                else leave(*l, r);
            }
            return o;
        }
        case Kind::kRecover: {
            mDrivers.recoverRecord();
            Outcome o;
            o.what = Outcome::kRecovered;
            return o;
        }
        case Kind::kWait:
            return Outcome();   // waitSent's ticket: everything before it has been carried out
        }
        return Outcome();
    }

    bool held() const { return mMenu.held() || mClock.held(); }
    // The worker's read-back for one game (GamePause::held): held now, or a suspend of it is
    // scheduled to be tried again, so the ask still stands (needsSuspend's clientEffective). Not a
    // game whose resume failed or had no answer: it may be running.
    bool heldTarget(const Target& t) const {
        return t.valid() && (menuTarget() == t || clockTarget() == t || mPending == t);
    }
    const Target& pending() const { return mPending; }
    // What PauseQueue::take asks: the worker holds the game, or remembers a menu hold it let run.
    // Either way a pause with its resume behind it is not skipped: the resume must forget it.
    bool remembers() const { return held() || mLetRun.valid() || mPending.valid(); }
    // The driver that holds the game: the menu's, else the clock's.
    Driver driver() const { return mMenu.held() ? mMenu.driver : mClock.driver; }
    Driver menuDriver() const { return mMenu.driver; }
    Driver clockDriver() const { return mClock.driver; }
    const Target& target() const { return mMenu.held() ? mMenu.target : mClock.target; }
    // Invalid while not held, and once a resume of it failed or had no answer (heldTarget).
    Target menuTarget() const { return mMenu.undoOwed ? Target() : mMenu.target; }
    Target clockTarget() const { return mClock.undoOwed ? Target() : mClock.target; }
    // While idle and holding the game through lifecycle, the worker starts the pause activity again
    // every 30 s, half its 60 s watchdog.
    bool rearmDue() const { return mMenu.driver == Driver::kLifecycle || mClock.driver == Driver::kLifecycle; }

 private:
    struct Layer {
        Driver driver = Driver::kNone;
        Target target;
        bool undoOwed = false;   // its undo failed or had no answer: the game may run, or not
        bool held() const { return driver != Driver::kNone; }
    };

    const Layer& other(const Layer& l) const { return &l == &mMenu ? mClock : mMenu; }
    // The other hold has the game through the same driver: one engagement for both.
    bool shared(const Layer& l, Driver d) const { return d != Driver::kNone && other(l).driver == d; }

    // The menu's freeze thawed so the app can act: forgotten as a resume forgets it, and remembered
    // as let run, so the hold's later changes do not freeze it again (nor when the thaw had no answer
    // yet: it may land while the app saves).
    Outcome letRun(int64_t madeNs) {
        mLetRun = mMenu.target;
        return letGo(mMenu, madeNs, Outcome::kLetRun);
    }

    Outcome hold(const Request& r) {
        // A fresh pause supersedes a scheduled retry (the queue cancelled it); only the retry
        // itself (its try count carried, same game) keeps the pending ask.
        if (!(r.attempt > 0 && mPending == r.target)) mPending = Target();
        Outcome o;
        const bool menu = (r.reasons & kReasonMenu) != 0;
        const bool clock = (r.reasons & kReasonClock) != 0;
        // The menu's reason still there for the app it let run: the same raise, so not taken again.
        // Its reason gone, or a raise over another app, ends it.
        const bool wasLetRun = menu && mLetRun.valid() && mLetRun == r.target;
        if (!wasLetRun) mLetRun = Target();
        if (menu && mMenu.held() && mMenu.target != r.target) {
            // A raise over another app: the earlier one's hold goes first (its resume is retried once).
            undoLayer(mMenu, r.madeNs);
            drop(mMenu);
        }
        // A new raise over the game whose resume failed or had no answer: that resume may have run since,
        // so the pause is asked for again rather than taken as still there. When it cannot be, the old
        // hold stays, for its resume.
        Layer owed;
        if (menu && mMenu.undoOwed && !wasLetRun) std::swap(owed, mMenu);
        if (menu && !mMenu.held()) {
            if (r.target.valid() && !wasLetRun) o = take(mMenu, r, mDrivers.choiceFor(r.target.pkg));
        } else if (!menu && mMenu.held()) {
            o = letGo(mMenu, r.madeNs, Outcome::kResumed);
        }
        if (owed.held() && !mMenu.held() && !o.retry) mMenu = owed;
        if (o.retry) return o;   // the clock stands aside while the menu's ask is scheduled again
        Outcome c;
        if (clock && !mClock.held() && !mMenu.held()) {
            if (r.target.valid()) c = take(mClock, r, clockChoice(mDrivers.choiceFor(r.target.pkg)));
        } else if (!clock && mClock.held()) {
            c = letGo(mClock, r.madeNs, Outcome::kResumed);
        }
        c.clock = c.what != Outcome::kNothing || c.retry;
        return o.what != Outcome::kNothing || o.retry ? o : c;
    }

    // The choice's driver, else its fallback; held only when one of them took hold. A driver that
    // froze nothing (Sent::kRetry: the app's binder busy) is scheduled again, not fallen back from
    // and not slept out here; once the tries are spent the game is left running, as nano-144 gave
    // up, and the next raise asks again.
    Outcome take(Layer& l, const Request& r, const Choice& c) {
        const Target& t = r.target;
        Outcome o;
        o.target = t;
        Driver d = c.first;
        Sent sent = engage(l, d, t, r.madeNs);
        if (sent == Sent::kRetry) return retryOutcome(o, r, d);
        if (sent == Sent::kFailed) {
            o.fellBack = true;
            o.tried = d;
            d = c.fallback;
            sent = engage(l, d, t, r.madeNs);
            if (sent == Sent::kRetry) return retryOutcome(o, r, d);
        }
        if (sent == Sent::kFailed || sent == Sent::kNoNeed) d = Driver::kNone;
        mPending = Target();
        if (d != Driver::kNone) {
            l.driver = d;
            l.target = t;
        }
        o.what = d != Driver::kNone ? Outcome::kPaused : Outcome::kLeftRunning;
        o.driver = d;
        return o;
    }
    Outcome retryOutcome(Outcome o, const Request& r, Driver d) {
        const int64_t delay = suspendRetryDelayMs(r.attempt);
        if (delay < 0) {
            mPending = Target();
            o.what = Outcome::kLeftRunning;   // given up: the game runs under the menu
            o.driver = Driver::kNone;
            o.tried = d;
            return o;
        }
        mPending = r.target;
        o.retry = true;
        o.retryRequest = r;
        o.retryRequest.attempt = r.attempt + 1;
        o.retryDelayMs = delay;
        o.driver = d;
        return o;
    }
    // A pause with no answer counts as held: the call may still land, so its resume must go out.
    // kRetry is its own answer: nothing was frozen, and the ask is scheduled again.
    Sent engage(const Layer& l, Driver d, const Target& t, int64_t madeNs) {
        if (d == Driver::kNone || shared(l, d)) return Sent::kOk;
        return mDrivers.engage(d, t, madeNs);
    }

    Sent undoLayer(const Layer& l, int64_t madeNs) {
        if (shared(l, l.driver)) return Sent::kOk;   // the other hold keeps it: only this one ends
        const Sent sent = mDrivers.undo(l.driver, l.target, madeNs);
        if (sent == Sent::kUnknown) mDrivers.undoLater(l.driver, l.target, madeNs);
        return sent;
    }

    // As a menu close: undone, and forgotten once undone; a resume that failed or had no answer
    // leaves it held, so the next hide tries again.
    Outcome letGo(Layer& l, int64_t madeNs, Outcome::What what) {
        if (!l.held()) return Outcome();
        Outcome o = outcome(l, what);
        if (undoLayer(l, madeNs) == Sent::kOk) {
            drop(l);
        } else {
            l.undoOwed = true;
            o.what = Outcome::kStillPaused;
        }
        return o;
    }

    // The game is closing (never resumed as a menu close resumes it), or kept running under the next
    // app (resumed as a menu close resumes it): abandonUndo. Forgotten either way, but for a kept game
    // whose resume failed or had no answer: it stays held, so the next raise or hide tries again.
    Outcome leave(Layer& l, const Request& r) {
        if (!l.held()) return Outcome();
        Outcome o = outcome(l, r.keptRunning ? Outcome::kResumedKept : Outcome::kLeftForClose);
        o.exitKey = r.exitKey;
        const bool mine = !shared(l, l.driver);
        Sent sent = Sent::kOk;
        switch (abandonUndo(l.driver, r.exitKey, r.keptRunning)) {
        case Undo::kNothing:
            break;
        case Undo::kBeforeExitKey:
        case Undo::kResume:
            sent = undoLayer(l, r.madeNs);
            if (mine && l.driver == Driver::kLifecycle) mDrivers.waitInFront(l.target.pkg);
            break;
        case Undo::kAfterGameGone:
            if (mine) {
                mDrivers.waitGone(l.target);
                undoLayer(l, r.madeNs);
            }
            break;
        }
        if (r.keptRunning && sent != Sent::kOk) {
            l.undoOwed = true;
            o.what = Outcome::kStillPaused;
            return o;
        }
        drop(l);
        return o;
    }

    void drop(Layer& l) {
        if (l.held() && !shared(l, l.driver)) mDrivers.forget(l.driver);
        l = Layer();
    }

    Outcome outcome(const Layer& l, Outcome::What what) const {
        Outcome o;
        o.what = what;
        o.driver = l.driver;
        o.target = l.target;
        o.clock = &l == &mClock;
        return o;
    }

    Drivers& mDrivers;
    Layer mMenu;    // kReasonMenu's hold
    Layer mClock;   // kReasonClock's hold
    Target mLetRun;  // the app the menu's hold let run (letRun), until the hold ends or a new raise
    Target mPending; // a suspend scheduled to be tried again (Outcome::retry), not held yet
};

}  // namespace overlaypause
}  // namespace android
