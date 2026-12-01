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
// section 6), shared by Android and Linux. Pure: the standard library only, no property read and no
// platform call, so the host unit tests run it as it is (test/unit/NanoOverlayPause_test.cpp).
//
// When: Nano holds the game for a set of reasons and keeps it paused while the set is not empty.
// kReasonMenu is one raise of the overlay over a running game (the Quick Menu, Applications or the
// button map), so the button map opened from the Quick Menu, or the Quick Menu reached from the map,
// keeps the one pause. kReasonClock is the PSP clock's Freeze App Under Clock. NanoMenuOverlay.cpp
// keeps the Hold on its render thread.
//
// Which call lets the game go when it leaves the overlay: releaseCall (Release below), the one rule
// for every exit (NanoMenuOverlay.cpp's overlayPauseRelease carries it out).
//
// How: the platform (nanoplat::GamePause, NanoPlatform.h). Android runs the driver the game's hotkey
// profile names (Driver below; platform/firmware/GamePause.cpp); Linux asks the stage for reason
// `menu` and closes the plane hook's gate (platform/linux/GamePause.cpp). Android's driver logic that
// needs no device (the profile lookup, the worker's queue and its state, the respawn record) is here
// too, so the host tests run it; the firmware file keeps only am, the UDP socket, /proc, kill and
// file I/O. RetroArch's command-port rules are NanoRetroArchCmd.h's, shared with Linux's stage.
#pragma once

#include <stdint.h>

#include <deque>
#include <functional>
#include <string>
#include <utility>
#include <vector>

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

// How the platform lets go of a game Nano held when it leaves the overlay: Close Current App, Kill
// All, a launch from the overlay over it, the drastic hand-off, a power-off, and the microSD move's
// RetroArch stop. One rule for every exit, so they cannot drift apart.
enum class Release {
    kNone,              // Nano did not hold it: nothing to do
    kResume,            // kept running, and nothing starts over it: GamePause::resume (returns at once)
    kResumeKept,        // kept running, and another app starts over it: GamePause::resumeKept, which
                        // blocks until the pause is undone, so it never lands on that app
    kAbandonExitKey,    // closing through its exit key: GamePause::abandon(true), before the key
    kAbandonAfterGone,  // closed without a key (force-stopped): GamePause::abandon(false), after it
};

// held: Hold::close() returned kAbandon (or, off the render thread, the microSD move's RetroArch stop
// read NanoMenu's mGameHeldRetroArch at that moment). keptRunning: the app stays alive (Keep Running in Background, a foreground
// service). exitKey: it is asked to quit through its exit key (RetroArch's and DraStic's Esc).
// nextAppStarts: another app is started over it right after (a launch from the overlay, drastic-nano).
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

// Whether the exit calls GamePause::stopping before its stop (the force-stop on Android, the stage's
// `close` on Linux): an app closed without its exit key. A gated game on Linux could not read the
// close's QUIT or SIGTERM until abandon(false) after it, and would lose its save-on-exit to the
// close's SIGKILL; stopping opens the gate first and returns at once (NanoPlatform.h). The firmware's
// stopping does nothing, since its force-stop is a hard kill.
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

// RetroArch's command port (NanoRetroArchCmd.h, the one copy Linux's stage shares): GET_STATUS's
// answer, and PAUSE_TOGGLE only when it is playing, toggled back only if Nano toggled it.
using thimsyra::RaStatus;
using thimsyra::parseRaStatus;
using thimsyra::raToggleAtPause;
using thimsyra::raToggleAtResume;

// A hotkey profile's "pause" object and its packages (nanohotkeys::Profile, read by the firmware).
struct ProfilePause {
    std::vector<std::string> packages;
    std::string driver;     // "" when the profile has no "pause" object
    std::string fallback;
};

// The choice of the profile whose packages name `pkg` (exact or a prefix with '*', NanoPackageMatch.h;
// the first such profile wins), else the "*" profile's (fallback.json; the last one listed), else
// lifecycle then none.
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

// ---- Android's respawn record ----

// What the worker holds, written to /data/local/tmp/.nano_overlay_paused before it acts, so a later
// overlay process undoes it if this one dies while it holds the game: "<driver> <toggled> <package>\n".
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
// marker's, continued before this runs; "none" left nothing.
inline Recovery recoverAction(const PauseRecord& r, const std::function<bool()>& activityRunning,
                              const std::function<RaStatus()>& raStatusNow) {
    switch (r.driver) {
    case Driver::kLifecycle:
        return activityRunning() ? Recovery::kFinishActivity : Recovery::kNothing;
    case Driver::kRetroArchCmd:
        return (r.toggled && raToggleAtResume(true, raStatusNow())) ? Recovery::kToggleBack : Recovery::kNothing;
    case Driver::kSigStop:
    case Driver::kNone:
        return Recovery::kNothing;
    }
    return Recovery::kNothing;
}

// ---- Android's worker: its queue and its state (platform/firmware/GamePause.cpp runs them) ----

// One call of nanoplat::GamePause, in the order the overlay made them.
enum class Kind { kPause, kResume, kAbandon, kRecover };

struct Request {
    Kind kind = Kind::kPause;
    std::string package;       // kPause: the app under the overlay
    bool exitKey = false;      // kAbandon: abandon(true)
    bool keptRunning = false;  // kAbandon from resumeKept: the game stays, so its pause is undone
};

// The worker's queue, with tickets for the calls that wait (abandon, resumeKept). Not thread-safe:
// the platform holds its mutex around every call; any thread posts, the worker takes.
class PauseQueue {
 public:
    // Adds `r`; its ticket, which done() reaches once the worker has carried r out or skipped it.
    uint64_t post(Request r) {
        mQueue.push_back(std::move(r));
        return ++mPosted;
    }
    bool empty() const { return mQueue.empty(); }

    // One step of the worker: the request to carry out (run), and how many requests it settles.
    struct Next {
        Request request;
        bool run = true;
        uint64_t count = 1;
    };
    // The front request; call only when !empty(). A pause with its resume right behind it while the
    // worker holds nothing (the menu opened and closed before the pause reached the game) is taken
    // with that resume, and neither runs. While a game is held the pair is not skipped: the pause
    // does nothing then, and the resume must still undo the hold.
    Next take(bool held) {
        Next n;
        n.request = std::move(mQueue.front());
        mQueue.pop_front();
        if (n.request.kind == Kind::kPause && !held && !mQueue.empty() && mQueue.front().kind == Kind::kResume) {
            mQueue.pop_front();
            n.run = false;
            n.count = 2;
        }
        return n;
    }
    // The worker has carried out (or skipped) n.
    void finish(const Next& n) { mDone += n.count; }
    bool done(uint64_t ticket) const { return mDone >= ticket; }

 private:
    std::deque<Request> mQueue;
    uint64_t mPosted = 0;
    uint64_t mDone = 0;
};

// What the worker does to the game, one driver at a time: the firmware's am start, RetroArch's UDP
// port, /proc, kill and the record file.
class Drivers {
 public:
    virtual ~Drivers() = default;
    virtual Choice choiceFor(const std::string& pkg) = 0;        // the game's hotkey profile
    virtual bool engage(Driver d, const std::string& pkg) = 0;   // never kNone; false: it cannot hold
    virtual void undo(Driver d) = 0;                             // engage's pause, undone as a menu close does
    virtual void waitInFront(const std::string& pkg) = 0;        // bounded
    virtual void waitGone(const std::string& pkg) = 0;           // bounded
    virtual void forget() = 0;                                   // drop what engage recorded
    virtual void recoverRecord() = 0;                            // the respawn record (recoverAction)
};

// What the worker did with one request, for its log line.
struct Outcome {
    enum What { kNothing, kPaused, kLeftRunning, kResumed, kLeftForClose, kResumedKept, kRecovered };
    What what = kNothing;
    Driver driver = Driver::kNone;   // the driver that holds (or held) the game
    Driver tried = Driver::kNone;    // kPaused, kLeftRunning: the first choice, when it could not hold
    bool fellBack = false;
    bool exitKey = false;            // kLeftForClose
    std::string package;
};

// The worker's state: the game it holds, and with which driver. Touched by the worker thread alone.
class PauseWorker {
 public:
    explicit PauseWorker(Drivers& drivers) : mDrivers(drivers) {}

    Outcome handle(const Request& r) {
        switch (r.kind) {
        case Kind::kPause:
            return take(r.package);
        case Kind::kResume: {
            if (!mHeld) return Outcome();
            Outcome o = outcome(Outcome::kResumed);
            mDrivers.undo(mDriver);
            forget();
            return o;
        }
        case Kind::kAbandon: {
            if (!mHeld) return Outcome();
            Outcome o = outcome(r.keptRunning ? Outcome::kResumedKept : Outcome::kLeftForClose);
            o.exitKey = r.exitKey;
            leave(r.exitKey, r.keptRunning);
            forget();
            return o;
        }
        case Kind::kRecover: {
            mDrivers.recoverRecord();
            Outcome o;
            o.what = Outcome::kRecovered;
            return o;
        }
        }
        return Outcome();
    }

    bool held() const { return mHeld; }
    Driver driver() const { return mDriver; }
    const std::string& package() const { return mPackage; }
    // While idle and holding the game through lifecycle, the worker starts the pause activity again
    // every 30 s, half its 60 s watchdog.
    bool rearmDue() const { return mHeld && mDriver == Driver::kLifecycle; }

 private:
    // The profile's driver, else its fallback; held only when one of them took hold.
    Outcome take(const std::string& pkg) {
        if (mHeld || pkg.empty()) return Outcome();
        const Choice c = mDrivers.choiceFor(pkg);
        Outcome o;
        o.package = pkg;
        Driver d = c.first;
        if (!engage(d, pkg)) {
            o.fellBack = true;
            o.tried = d;
            d = engage(c.fallback, pkg) ? c.fallback : Driver::kNone;
        }
        mHeld = d != Driver::kNone;
        mDriver = d;
        mPackage = mHeld ? pkg : std::string();
        o.what = mHeld ? Outcome::kPaused : Outcome::kLeftRunning;
        o.driver = d;
        return o;
    }
    bool engage(Driver d, const std::string& pkg) { return d == Driver::kNone || mDrivers.engage(d, pkg); }

    // The game is closing (never resumed as a menu close resumes it), or kept running under the next
    // app (resumed as a menu close resumes it): abandonUndo.
    void leave(bool exitKey, bool keptRunning) {
        switch (abandonUndo(mDriver, exitKey, keptRunning)) {
        case Undo::kNothing:
            break;
        case Undo::kBeforeExitKey:
        case Undo::kResume:
            mDrivers.undo(mDriver);
            if (mDriver == Driver::kLifecycle) mDrivers.waitInFront(mPackage);
            break;
        case Undo::kAfterGameGone:
            mDrivers.waitGone(mPackage);
            mDrivers.undo(mDriver);
            break;
        }
    }

    void forget() {
        mHeld = false;
        mDriver = Driver::kNone;
        mPackage.clear();
        mDrivers.forget();
    }

    Outcome outcome(Outcome::What what) const {
        Outcome o;
        o.what = what;
        o.driver = mDriver;
        o.package = mPackage;
        return o;
    }

    Drivers& mDrivers;
    bool mHeld = false;
    Driver mDriver = Driver::kNone;
    std::string mPackage;
};

}  // namespace overlaypause
}  // namespace android
