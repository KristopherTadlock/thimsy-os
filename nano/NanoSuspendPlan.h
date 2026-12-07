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

// When an overlay suspends the app with focus, and in what order the requests go out (PLAN.md
// section 1.4). The overlay freezes the focused app (binder freeze, then a cgroup v2 freeze, done by
// system_server's thimsy_app_control; a drastic-nano session by a direct cgroup freeze) while the
// Quick Menu, the Applications view, the controller view or the power-hold menu is up, and thaws it
// when the overlay goes away. The keyboard, pop-ups, toasts and the dual screen Control Center never
// freeze it: the app must keep running under them (the keyboard types into it).
//
// The requests are sent by one worker in order (NanoAppSuspendClient), so a resume can never land
// before the suspend it follows. RequestQueue is that order, kept pure so the host tests run it.
#pragma once

#include <stdint.h>

#include <deque>
#include <map>
#include <iterator>
#include <set>
#include <string>

#include "NanoFocus.h"

namespace android {
namespace nanosuspend {

// What an overlay raise is for.
enum class RaiseKind {
    QuickMenu,      // qs_summon=1
    Applications,   // qs_summon=2
    ButtonMap,      // qs_summon=3 (the controller view)
    PowerHold,      // the power button held over an app (Quick Menu > Power)
    Keyboard,       // the Nano Keyboard (OSK) over an app's text field
    Prompt,         // a ThimsyPrompt pop-up
    Toast,
    ControlCenter,  // the dual screen's bottom-panel dashboard
    Clock,          // the PSP clock shown without a summon over the app
};

// Whether a raise of this kind suspends what has focus: only the raises the user summons, and only
// over an app or game (never over Nano's own menus).
inline bool raiseSuspends(RaiseKind kind, nanofocus::FocusKind focus) {
    if (focus == nanofocus::FocusKind::None) return false;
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

// Things the overlay does while an app is suspended, and what each needs first.
enum class Action {
    Hide,                  // the overlay goes away (Back, Resume, the function button)
    Close,                 // Close Game / Close App, after Yes
    KillAll,               // Kill All Apps
    LaunchOther,           // a game or app started from the overlay (the old one saves and quits on ESC)
    PowerWithQuickResume,  // Power Off / Restart while Quick Resume saves the game first
    PowerPlain,            // Power Off / Restart with nothing to save
    Orientation,           // Screen Orientation (the app lays itself out again)
    MoveScreen,            // Move Current App to Built-in Screen, Second Screen moves
    ScreenOff,             // the screen turns off with the overlay up
    MenuOnly,              // anything that changes only system state (brightness, Wi-Fi, settings)
};

enum class Need {
    Resume,         // thaw it (the overlay goes away)
    Terminate,      // kill it frozen: no thaw first (a frozen or hung app dies the same)
    EnsureRunning,  // thaw it and wait for the reply, then act (it must run to do its part)
    Nothing,        // stay as it is
};

inline Need needFor(Action a) {
    switch (a) {
        case Action::Hide: return Need::Resume;
        case Action::Close:
        case Action::KillAll: return Need::Terminate;
        case Action::LaunchOther:
        case Action::PowerWithQuickResume:
        case Action::Orientation:
        case Action::MoveScreen: return Need::EnsureRunning;
        case Action::PowerPlain:
        case Action::ScreenOff:
        case Action::MenuOnly: return Need::Nothing;
    }
    return Need::Nothing;
}

enum class Op { Suspend, Resume, Terminate };

// What a request acts on: a package (through thimsy_app_control) or a native pid (drastic-nano,
// a direct cgroup freeze).
struct Target {
    std::string pkg;
    int pid = 0;

    bool native() const { return pkg.empty() && pid > 0; }
    bool valid() const { return !pkg.empty() || pid > 0; }
    bool operator==(const Target& o) const { return pkg == o.pkg && pid == o.pid; }
    bool operator<(const Target& o) const { return pkg != o.pkg ? pkg < o.pkg : pid < o.pid; }
};

struct Request {
    uint64_t seq = 0;
    Op op = Op::Suspend;
    Target target;
    int64_t requestNs = 0;   // when it was made (the client's request clock; 0: when it is sent)
};

// How a sent request ended.
enum class Sent {
    Ok,        // it took effect
    Failed,    // it did not (a definite answer)
    Unknown,   // no answer in time: system_server may still carry it out (a binder call cannot be
               // cancelled), so a timed-out Suspend may freeze the app later
};

// The requests waiting for the worker, in the order they were made, with what is suspended now.
// Rules:
//   - a Suspend of a target already suspended (or already waiting to be) is dropped, and so is a
//     Resume of one that is not;
//   - a Resume that finds its Suspend still waiting cancels it: neither is sent (nothing changed);
//   - a Terminate drops whatever else waits for that target and is always sent; the target is no
//     longer suspended once it is sent (a killed process is gone);
//   - a Suspend with no answer counts as suspended: the call may still land, so the Resume that
//     follows must go out (system_server orders the two by when they were made, so a late Suspend
//     never freezes the app after that Resume: ThimsyAppControlService).
class RequestQueue {
public:
    // Adds a request made at requestNs; returns false when the rules drop it.
    bool push(Op op, const Target& t, int64_t requestNs = 0) {
        if (!t.valid()) return false;
        if (op == Op::Terminate) {
            for (auto it = mPending.begin(); it != mPending.end();)
                it = (it->target == t) ? mPending.erase(it) : it + 1;
            mPending.push_back(Request{++mSeq, op, t, requestNs});
            return true;
        }
        const bool want = (op == Op::Suspend);
        if (effective(t) == want) return false;
        // A waiting request of the opposite kind for the same target: cancel it, nothing is sent.
        for (auto it = mPending.rbegin(); it != mPending.rend(); ++it) {
            if (!(it->target == t)) continue;
            if (it->op != Op::Terminate && it->op != op) {
                mPending.erase(std::next(it).base());
                return false;
            }
            break;
        }
        mPending.push_back(Request{++mSeq, op, t, requestNs});
        return true;
    }

    bool empty() const { return mPending.empty(); }
    bool inFlight() const { return mHasInFlight; }
    size_t size() const { return mPending.size(); }

    // The next request to send, oldest first. It is in flight until sent() reports it, and counts as
    // done meanwhile (a resume pushed while its suspend is on the wire is kept, not dropped).
    bool pop(Request* out) {
        if (mPending.empty()) return false;
        *out = mPending.front();
        mPending.pop_front();
        mInFlight = *out;
        mHasInFlight = true;
        return true;
    }

    // The worker sent r, with how it ended. A failed Suspend leaves the target running, and one with
    // no answer may still freeze it, so it counts as suspended. A Resume that failed or had no answer
    // leaves it frozen (the caller logs it; system_server's linkToDeath and the next hide try again).
    void sent(const Request& r, Sent how) {
        if (mHasInFlight && mInFlight.seq == r.seq) mHasInFlight = false;
        switch (r.op) {
            case Op::Suspend:
                if (how != Sent::Failed && !forgottenAfter(r)) mSuspended.insert(r.target);
                break;
            case Op::Resume:
                if (how == Sent::Ok) mSuspended.erase(r.target);
                break;
            case Op::Terminate:
                mSuspended.erase(r.target);
                break;
        }
    }
    void sent(const Request& r, bool ok) { sent(r, ok ? Sent::Ok : Sent::Failed); }

    bool suspended(const Target& t) const { return mSuspended.count(t) != 0; }
    const std::set<Target>& suspendedTargets() const { return mSuspended; }

    // t was closed outside the queue (the overlay's Close, which waits for the answer itself): what
    // waits for it goes, it is no longer suspended, and a Suspend of it already on the wire does not
    // count when it returns (system_server orders it before the close). A later Suspend of a new run
    // of the same app is then sent as usual.
    void forget(const Target& t) {
        for (auto it = mPending.begin(); it != mPending.end();)
            it = (it->target == t) ? mPending.erase(it) : it + 1;
        mSuspended.erase(t);
        mForgotten[t] = mSeq;
    }

    // Whether t will be suspended once everything waiting is sent (assuming each succeeds).
    bool effective(const Target& t) const {
        bool s = suspended(t);
        if (mHasInFlight && mInFlight.target == t && !forgottenAfter(mInFlight)) s = (mInFlight.op == Op::Suspend);
        for (const Request& r : mPending) {
            if (!(r.target == t)) continue;
            s = (r.op == Op::Suspend);
        }
        return s;
    }

private:
    bool forgottenAfter(const Request& r) const {
        auto it = mForgotten.find(r.target);
        return it != mForgotten.end() && r.seq <= it->second;
    }

    std::deque<Request> mPending;
    std::set<Target> mSuspended;
    std::map<Target, uint64_t> mForgotten;   // the last request made before t was forgotten
    Request mInFlight;
    bool mHasInFlight = false;
    uint64_t mSeq = 0;
};

}  // namespace nanosuspend
}  // namespace android
