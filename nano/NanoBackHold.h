// Back held for 3 seconds always ends in Nano's menu (nano-144 backhold48, OWNER_DECISIONS_45.md
// backhold; HOTKEYS.md "Back held for 3 seconds always ends in Nano's menu"). Header only and plain
// C++, so Nano's host tests and Linux's thimsy-padd share one copy. Android decides the same thing in
// ThimsyBackHold.java (PhoneWindowManager), which keeps the Android-only steps (drastic-nano's exit,
// the system's dialogs and keyboards, the tasks of the second screen): the timings and the go_home
// numbering here are its, held to them by tests/unit/test_back_hold.py (CU-W40-C4-2).
//
// The request: Nano's overlay reads sys.gammaos.nano.go_home (a number), closes every pop-up,
// keyboard, dialog and menu, stays up as the launcher, and answers with sys.gammaos.nano.home_ack set
// to the same number (NanoMenuOverlay.cpp overlayGoHomeStep). Whoever asked checks the answer after
// kCheckMs: missing, it asks again once (a new number), then recovers hard.
#pragma once

#include <stdlib.h>

#include <string>
#include <vector>

namespace android {
namespace backhold {

// Back held this long ends in Nano on top. The 0.5 s long press (the exit) comes first.
constexpr long kHoldMs = 3000;
// After the raise, how long Nano has to say it is up before the first fallback.
constexpr long kCheckMs = 1500;
// Where Back doubles as the function button, the function button's own 3 s hold to quit runs at
// kHoldMs; the guarantee follows it, so it does not race it.
constexpr long kSharedBackDelayMs = 1500;

// When the guarantee runs, from Back's press.
inline long guaranteeDelayMs(bool sharedBack) { return sharedBack ? kHoldMs + kSharedBackDelayMs : kHoldMs; }

// A property's number, 0 when it holds none.
inline long long seqOf(const std::string& v) {
    if (v.empty()) return 0;
    char* end = nullptr;
    const long long n = strtoll(v.c_str(), &end, 10);
    while (end && (*end == ' ' || *end == '\n' || *end == '\t')) end++;
    return end && !*end && n > 0 ? n : 0;
}

// The next go_home number: above every number the properties still hold (they outlive the asker, and
// a stale home_ack must never answer a new request) and above the asker's own last one.
inline long long nextSeq(long long last, const std::string& homeAck, const std::string& goHome) {
    long long top = last;
    if (seqOf(homeAck) > top) top = seqOf(homeAck);
    if (seqOf(goHome) > top) top = seqOf(goHome);
    return top + 1;
}

// Nano says it is up once its acknowledgement reaches the request's number.
inline bool nanoUp(long long requestSeq, const std::string& homeAck) {
    return seqOf(homeAck) > 0 && seqOf(homeAck) >= requestSeq;
}

// The fallback after each unanswered check: first the request again, then the hard recovery.
enum class Fallback { None, Reassert, Recover };
inline Fallback fallbackFor(int failedChecks) {
    if (failedChecks <= 0) return Fallback::None;
    return failedChecks == 1 ? Fallback::Reassert : Fallback::Recover;
}

// ---- Linux's plan (thimsy-padd) ----
// The steps keep ThimsyBackHold's numbers. Linux has no drastic-nano session, no system dialogs or
// other apps' keyboards, and no home launch that a stop re-enters (the launch keys are the launcher's
// once read, platform/linux/Launcher.cpp), so it has no STEP_DRASTIC_EXIT, STEP_CLEAR_LAUNCH or
// STEP_CLOSE_DIALOGS. The game's quit is the hotkey profile's "quit" (the emulator's own quit key,
// then the stage's close), Android's ESC and stop in one.
enum Step { kRaiseNano = 4, kQuit = 5, kWatch = 7 };

struct State {
    bool gameRunning = false;   // a game runs (the stage's, or one the session started)
    bool overlay = true;        // Nano's menu can be drawn over it (sys.thimsy.overlay.path)
    bool keepRunning = false;   // Keep Running in Background keeps it (KEEPRUN: the overlay parks it)
    bool quitSent = false;      // this hold's 0.5 s long press already quit it
};

struct Plan {
    bool raise = false;   // show the overlay and send go_home, then watch for its answer
    bool quit = false;    // quit the game
    std::vector<int> steps;
};

// The plan for STATE. A kept game stays running behind Nano; a game the long press already quit is not
// asked twice (a second quit mid-save can make an emulator quit twice). With no Nano menu over the
// game, quitting it is what brings Nano back (the session shows the home when the game ends).
inline Plan plan(const State& s) {
    Plan p;
    p.raise = s.overlay;
    p.quit = s.gameRunning && !s.keepRunning && !s.quitSent;
    if (p.raise) p.steps.push_back(kRaiseNano);
    if (p.quit) p.steps.push_back(kQuit);
    if (p.raise) p.steps.push_back(kWatch);
    return p;
}

}  // namespace backhold
}  // namespace android
