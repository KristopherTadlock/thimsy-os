// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The hotkey router (docs/linux/overlay.md 5.2; HOTKEYS.md "ThimsyHotkeyController", "Drivers" and
// "Profiles"): what an action of the hotkey layer (core/Chords.h) does in the game that runs. Android's
// ThimsyHotkeyController (patch :182424-182717) ported, the same profiles and the same drivers, with
// Linux targets. Pure: the profiles, the game, the time and the actions come in; key events for
// Thimsy Keys, stage.sock verbs and notes for the log go out. core/Router.h drives it and turns its
// output into the host's calls; its timer is the hotkey layer's (Router::nextDeadlineNs).
//
// Profiles: one JSON file per emulator, HOTKEYS.md's format (mods/hotkeys/*.json), read with
// libthimsy's json.h. The user's folder first, then the image's (a user file with a shipped id
// replaces it; safe mode reads the image's only). The profile is picked by the running emulator
// definition's id (sys.thimsy.game.definition, the session's), which is the profile's "id"; with no
// such profile, the one whose "packages" is ["*"] (fallback.json); with none at all, a built-in one
// with fallback.json's actions (quit: exit, the rest none). An action object may carry a "linux"
// object, which replaces it on Linux (a Linux target for a profile both builds read).
//
// Drivers:
//   key, key_toggle  a tap on Thimsy Keys: down at once, up kTapNs later (TAP_HOLD_MS). "mods"
//                    (CTRL, SHIFT, ALT, META) go down before the key and up after it. The same key
//                    tapped again within that time is let go first. Quit, or another app, lets a
//                    tap go at once; otherwise the release always comes after kTapNs, the menu shown
//                    or not.
//   key_hold         down when toggled on, up when toggled off. Another hold starting, the menu
//                    opening (a summon), quit, another app or the game ending, and the device going
//                    to sleep let it go.
//   key_sequence     taps each of "keys" in turn, "gap_ms" apart (press to press, default 150), never
//                    closer, however late the timer. It ends a gap after its last key, and never at
//                    the instant a late timer lets that key go: the next sequence may start with the
//                    same one. A key name not known sends nothing at all. Another action pressed while
//                    it runs waits for it to end (quit and the menu action never wait). The menu, quit
//                    or sleep holds back the keys still to come; they go kThawNs after the menu closes
//                    or the device wakes (the stage resumes the game first), or after a quit that only
//                    pressed the emulator's own key, and a press of the same action before then sends
//                    them at once. Once the game is told to close they wait; another app or launch,
//                    or another game in the same one (a switch), drops them.
//   retroarch_cmd    "command" to RetroArch through the stage, which writes it to RetroArch's stdin
//                    (stage.sock "ra <COMMAND>"); never the UDP port, which listens on every
//                    interface. Without a stage: not sent, noted.
//   exit             the stage's "close" (its ladder: QUIT or SIGTERM, then the kill). Without a stage
//                    the session's quit-game.
//   force_stop       the stage's "close now" (the game's cgroup killed at once). Without a stage the
//                    session's quit-game.
//   intent, none     nothing (an intent is Android's); noted.
//   "then": "<driver>" with "timeout_ms": that driver runs once the time is up, if the same game of the
//                    same launch still runs (Android: the app still in front) and the action sent
//                    something. An "exit" is left out while the game is closing already, and a quit
//                    pressed then, or between a switch's two games, goes to its "exit" at once.
// A quit that can send nothing (a key or driver name not known, no stage for its command) closes the
// game as "exit" does; "none" is taken at its word.
//
// Linux has no foreground app list: "the app in front" is the launch (sys.thimsy.stage.pid, else
// sys.thimsy.game.pid) and its definition; the menu over it is intercept; the screen off is the
// device asleep (sys.thimsy.power.state).
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/Merger.h"
#include "thimsy/json.h"

namespace padd {

// ---- key names ----

// An Android KeyEvent name without KEYCODE_ (HOTKEYS.md "Key names": F2, SPACE, R, PAGE_UP) as the
// Linux key code of the same keyboard key; -1 when not known.
int keyCodeOfName(std::string_view name);
// A modifier name of "mods" (CTRL, SHIFT, ALT, META) as the left modifier's code; -1 when not known.
int modifierCodeOfName(std::string_view name);
// Every code keyCodeOfName and modifierCodeOfName give: the keys Thimsy Keys always declares
// (F1-F12, Page Up and Down, Space, the letters, Ctrl and Alt among them), so a profile's key, and an
// overlay's key request, always has somewhere to go.
const std::set<uint16_t>& routerKeys();

// ---- profiles ----

struct HotkeyAction {
    enum class Driver { None, Key, KeyToggle, KeyHold, KeySequence, RetroarchCmd, Intent, Exit, ForceStop, Unknown };
    Driver driver = Driver::None;
    std::string driverName;          // as the profile spells it (for the log)
    std::vector<uint16_t> keys;      // key, key_toggle, key_hold: one; key_sequence: each in turn
    std::vector<uint16_t> mods;      // the modifiers' codes, in the profile's order
    int gapMs = 150;                 // key_sequence
    std::string command;             // retroarch_cmd
    int ownButton = -1;              // menu: the emulator opens it with this button by itself (BTN_START, BTN_SELECT)
    bool badKey = false;             // a key or modifier name not known: the action sends nothing
    bool hasThen = false;
    Driver then = Driver::None;      // "then": exit, force_stop or none (no arguments)
    std::string thenName;
    int timeoutMs = 3000;            // "timeout_ms" (guess for a missing one: the shipped profiles say 3000)
};

const char* driverName(HotkeyAction::Driver d);
HotkeyAction::Driver driverOfName(std::string_view name);

struct HotkeyProfile {
    std::string id;
    std::string name;
    std::vector<std::string> packages;
    std::vector<std::string> definitions;  // the emulator definitions it serves besides its own id
    bool fallback = false;  // "packages" holds "*"
    std::map<std::string, HotkeyAction> actions;
    std::string file;       // where it came from ("" for the built-in one)
};

// One action object ("linux" replaces it when it is an object). False when v is not an object.
bool parseHotkeyAction(const thimsy::json::Value& v, HotkeyAction* out);
// One profile file. False (with *err) for bad JSON, no object, or no "id".
bool parseHotkeyProfile(std::string_view text, HotkeyProfile* out, std::string* err);

class HotkeyProfiles {
 public:
    // Adds a profile; one whose id is already there is left out (the folder read first wins). When the
    // one there names no "definitions", it takes the other's: a user's retroarch.json in HOTKEYS.md's
    // format, which has none, still serves the cores the image's serves.
    bool add(HotkeyProfile p);
    size_t size() const { return profiles_.size(); }
    // By id; nullptr when none.
    const HotkeyProfile* find(const std::string& id) const;
    // The game's: the profile whose id is its definition's id, else one that lists the definition in
    // "definitions" (mods/hotkeys/linux/, merged at build time by linux/tools/hotkey_profiles.py),
    // else the "*" profile, else the built-in fallback.
    const HotkeyProfile& forDefinition(const std::string& definition) const;
    // fallback.json's actions: quit is exit, the other five none.
    static const HotkeyProfile& builtIn();

 private:
    std::vector<HotkeyProfile> profiles_;
};

// The folders, in the order read: the user's (left out in safe mode), then the image's. Guesses
// beside the emulator definitions' (per_device_config_plan.md 2.8); PROVISION's HotkeyPaths seam
// must give Nano the same ones (TODO.md, PADD-ROUTER).
constexpr const char* kUserHotkeyDir = "/storage/.config/thimsy/hotkeys";
constexpr const char* kShippedHotkeyDir = "/usr/share/thimsy/hotkeys";
// Nano reads the same folders (nano/platform/linux/HotkeyPaths.h), the later one winning there.
std::vector<std::string> hotkeyProfileDirs(bool safeMode);
// Every *.json in each folder, in name order; a file that cannot be read or parsed is left out with
// a warning, and so is one whose id a later name in the same folder has too (a copy kept beside it), as
// Nano's loader has it (nano/NanoHotkeys.cpp loadProfilesFrom). The user's folder is not root's, and
// padd reads it on the loop that serves every button: only regular files count (a pipe would hold the
// loop for ever, a link is not followed), none larger than kMaxHotkeyProfileBytes, and at most
// kMaxHotkeyProfileFiles from a folder.
constexpr size_t kMaxHotkeyProfileBytes = 256 * 1024;
constexpr size_t kMaxHotkeyProfileFiles = 256;
HotkeyProfiles loadHotkeyProfiles(const std::vector<std::string>& dirs, std::vector<std::string>* warnings);

// ---- the router ----

struct HotkeyOut {
    enum class Kind { Keys, Stage, SessionQuit, Note };
    Kind kind = Kind::Note;
    std::vector<OutEvent> keys;  // Keys: Dev::Keys events, each batch ending in SYN_REPORT
    std::string text;            // Stage: the stage.sock verb; Note: what was done, or why not
};

class HotkeyRouter {
 public:
    static constexpr int64_t kMs = 1000000;
    static constexpr int64_t kTapNs = 100 * kMs;   // TAP_HOLD_MS
    // After the menu closes or the device wakes, the keys a sequence held back wait this long, for
    // the game to be resumed (HOTKEYS.md: "then 500 ms for the app to thaw").
    static constexpr int64_t kThawNs = 500 * kMs;
    // The longest wait a profile may ask for, so a bad file cannot park a timer for days.
    static constexpr int kMaxTimeoutMs = 60000;

    void setProfiles(HotkeyProfiles p) { profiles_ = std::move(p); }
    // The running launch: its definition's id and a token that differs for each launch (the stage's
    // pid, else the game's; "" when nothing runs). A change is another app: holds and taps are let go
    // at once, waiting sequences, queued actions and "then" timers are dropped.
    void setGame(const std::string& definition, const std::string& launch, int64_t nowNs, std::vector<HotkeyOut>* out);
    // The game has gone and its launch goes on (a switch: the stage and its pid stay): what was pressed for
    // it is not the next game's, so all is let go and dropped as in setGame.
    void gameGone(std::vector<HotkeyOut>* out) { dropAll(out); }
    // The game was asked to end and is still there (sys.thimsy.game.closing). Said right before a quit runs
    // (then also between a switch's two games), and before a tick() for which thenDue().
    void setClosing(bool on) { closing_ = on; }
    // A "then" runs at this tick.
    bool thenDue(int64_t nowNs) const;
    const std::string& launch() const { return launch_; }
    const std::string& definition() const { return definition_; }
    // The game's profile (the built-in fallback when nothing runs).
    const HotkeyProfile& profile() const { return profiles_.forDefinition(definition_); }
    // The game's profile has a "menu" action that is a key: L1 + R1 + Start + Select sends it. False for
    // RetroArch, whose own setting opens its menu with those buttons ("menu" there is a command, for a game
    // Nano's menu cannot reach): sending it too would open and close the menu.
    bool opensMenu() const;
    // It has one at all, RetroArch's too.
    bool hasMenu() const;
    // The button that opens that menu in the emulator by itself, at its press ("own_button"); -1 for none.
    int menuButton() const;
    // A stage runs this launch: exit, force_stop and retroarch_cmd go to it.
    void setStage(bool on) { stage_ = on; }
    // The game cannot take keys now: the menu is shown (intercept) or the device sleeps. A sequence
    // waits; going asleep lets the holds go.
    void setHeld(bool menu, bool asleep, int64_t nowNs, std::vector<HotkeyOut>* out);
    // The menu took the pad (intercept turned on: a summon or a lease request): the holds are let go
    // (a sequence already waits through setHeld).
    void menuOpened(int64_t nowNs, std::vector<HotkeyOut>* out);
    // Runs a profile action: save_state, load_state, fast_forward, rewind, quit, disc_next, menu. An
    // action the profile lacks is not available (noted).
    void run(const std::string& action, int64_t nowNs, std::vector<HotkeyOut>* out);
    // An overlay's action request (tap "action menu": the Quick Menu's "<Emulator> Menu" row, parity
    // item 21): `action` runs as run() does once the game can take keys: kThawNs after the menu let the
    // pad go (or the device woke), at once when that is longer ago, and only after the menu closes
    // while it is shown. One waits at a time (a newer request replaces it); another app or launch drops
    // it. The request comes right after the overlay's "intercept off", so it normally waits kThawNs.
    void runAfterThaw(const std::string& action, int64_t nowNs, std::vector<HotkeyOut>* out);
    // An overlay's key request (tap "key <code>"): a tap of that key; false when it is not among
    // `allowed` (an overlay's: routerKeys(); a button action's: ButtonActions::tapKeys()).
    bool tapKey(uint16_t code, int64_t nowNs, std::vector<HotkeyOut>* out,
                const std::set<uint16_t>& allowed = routerKeys());
    void tick(int64_t nowNs, std::vector<HotkeyOut>* out);
    int64_t nextDeadlineNs() const;

    // Tests.
    bool holding(const std::string& action) const { return holds_.count(action) > 0; }
    bool sequenceWaiting() const { return seq_.active && seq_.deferred; }
    const std::string& actionWaiting() const { return thaw_.action; }
    size_t queued() const { return queued_.size(); }

 private:
    struct Tap {
        uint16_t code = 0;
        std::vector<uint16_t> mods;
        int64_t upAt = 0;
    };
    struct Hold {
        uint16_t code = 0;
        std::vector<uint16_t> mods;
    };
    struct Sequence {
        bool active = false;
        std::string action;
        std::vector<uint16_t> keys;
        std::vector<uint16_t> mods;
        int64_t gapNs = 0;
        size_t next = 0;        // past the last key: the gap after it
        int64_t nextAt = 0;
        bool deferred = false;  // waiting while the game cannot take keys
        bool heldBack = false;  // held back since its last key, the thaw wait included
    };
    struct Thaw {
        std::string action;    // runAfterThaw's, "" when none waits
        int64_t at = -1;       // when it runs; -1 while the game cannot take keys
    };
    struct Then {
        HotkeyAction::Driver driver = HotkeyAction::Driver::None;
        std::string action;
        std::string launch;
        int64_t at = 0;
    };

    bool held() const { return menu_ || asleep_ || quitting_; }
    // False when it could send nothing (noted); "none" is true.
    bool runAction(const std::string& action, const HotkeyAction& a, int64_t now, std::vector<HotkeyOut>* out);
    // A driver with no arguments (exit, force_stop, none, intent; "then"'s).
    void runPlain(const std::string& action, HotkeyAction::Driver d, std::vector<HotkeyOut>* out);
    void note(const std::string& text, std::vector<HotkeyOut>* out);
    // Key edges on Thimsy Keys, counted so overlapping taps and holds never press a key twice.
    void press(const std::vector<uint16_t>& mods, uint16_t code, std::vector<OutEvent>* ev);
    void release(const std::vector<uint16_t>& mods, uint16_t code, std::vector<OutEvent>* ev);
    void flush(std::vector<OutEvent>* ev, std::vector<HotkeyOut>* out);
    void tap(uint16_t code, const std::vector<uint16_t>& mods, int64_t now, std::vector<HotkeyOut>* out);
    void releaseTaps(int64_t upTo, bool all, std::vector<HotkeyOut>* out);
    void releaseHolds(std::vector<HotkeyOut>* out);
    void stepSequence(int64_t now, std::vector<HotkeyOut>* out);
    void endSequence(int64_t now, std::vector<HotkeyOut>* out);
    void dropAll(std::vector<HotkeyOut>* out);

    HotkeyProfiles profiles_;
    std::string definition_;
    std::string launch_;
    bool stage_ = false;
    bool menu_ = false;
    bool asleep_ = false;
    bool quitting_ = false;  // told to close: a sequence waits until another game (or the same action)
    bool closing_ = false;   // setClosing's

    std::map<uint16_t, int> down_;  // Thimsy Keys' keys the router holds down, with how many hold each
    std::vector<Tap> taps_;
    std::map<std::string, Hold> holds_;  // by action
    Sequence seq_;
    std::deque<std::string> queued_;     // actions pressed while a sequence ran
    std::vector<Then> thens_;
    Thaw thaw_;
    int64_t freedAt_ = -1;  // when the menu last let the pad go or the device woke; -1: never held
};

}  // namespace padd
