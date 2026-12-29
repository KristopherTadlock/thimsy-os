// Launch guard (item launchhang): what a launch from Nano does about the app that is already
// running, decided from the state alone, so a hung or leftover instance never blocks the next
// launch (owner, 2026-12-09: a RetroArch game that hung left every later game stuck until
// RetroArch was force closed). Also when a launch that never drew a window counts as failed.
// Pure C++ with no Android calls: Android's Nano and the Linux build (nanoplat) share it; host-tested
// (test/unit/NanoLaunchGuard_test.cpp). PhoneWindowManager's Back hold applies the same
// "never drew a window" rule in Java (ThimsyBackHold.java neverDrew), with the same 20 s.
#pragma once

#include <cstdint>
#include <string>

#include "NanoKeepRule.h"   // RetroArch, by package name

namespace nanolaunchguard {

// An app Nano launched that has shown no window after this long is treated as stuck by the two rules
// that act for the user (launching another app, Back held): nothing in it can be saved, and the user
// is leaving it. ASSUMPTION (not measured on the Cube): that a core draws its first window before or
// early in its content load. RetroArch may queue its first buffer only after the load, so a very
// heavy load could show no window for longer than this; the cost then is only that the user's own
// next launch or Back hold stops a game that was still loading, never a running game. 20 s because
// RetroArch's first frame was measured at 9 to 12 s with the caches in place (nanoDropReclaimableCaches).
constexpr int64_t kNeverDrewMs = 20000;
// A launch Nano started that has drawn no window this long after its start command is given up by
// itself ("The game did not start"). Long on purpose, because it acts without the user: a slow cold
// start (1 GB device, cold ART, a big disc) must not be stopped by mistake. A GUESS: measure the
// heaviest content on the Cube (the "launch dismiss" log line has the time) and set it from that.
constexpr int64_t kStartWatchMs = 30000;
// How long one start is watched, and what then: the platform's answer (OverlayLaunch.h startLimit).
// Android: always these defaults.
struct StartLimit {
    int64_t ms = kStartWatchMs;
    bool leaveRunning = false;   // not given up: the overlay goes, and what was started runs on
};
// How long a running RetroArch gets to save and quit after the ESC, before it is stopped.
// Unchanged from before: a slow save (a big state, a slow card) must not be cut.
constexpr int kEscWaitMs = 10000;

// Whether the old app's window was drawn: Unknown when Nano cannot tell (an app started outside
// Nano, a launch that is still young), treated as a responsive app.
enum class Drew { Unknown, Yes, No };

enum class Step {
    Nothing,            // nothing is running that the launch has to deal with
    Resume,             // the same live session: resume it, no kill, no relaunch
    EscThenForceStop,   // ask it to save and quit, wait up to escWaitMs, then force-stop
    ForceStopNow,       // nothing to save (never drew a window, or a plain app): force-stop at once
    LeaveRunning,       // kept in the background on purpose: left alone, never waited for
};

struct OldApp {
    std::string pkg;          // the running app, "" for none
    bool running = true;      // a process of it exists (false: a stale record, nothing to close)
    bool escApp = false;      // RetroArch: quits and saves on ESC
    bool keepAlive = false;   // Keep Running in Background, or a foreground service
    Drew drew = Drew::Unknown;
    bool onPanel = false;     // Dual Screen: the second screen's app (never ESC-closed)
};

struct Input {
    std::string target;       // the package being launched
    bool sameSession = false; // the very session that runs (same package, ROM and core)
    OldApp old;
};

struct Decision {
    Step step = Step::Nothing;
    int escWaitMs = 0;        // for EscThenForceStop
};

// The apps that quit and save on ESC, which is why Keep Running never keeps them: one list.
inline bool isEscApp(const std::string& pkg) { return android::keeprule::neverKept(pkg); }

// Whether a launch is a game's or an app's, for what a failed one is called ("The game did not start"
// or "The app did not start"): LAUNCH_GAME is the game's path (sys.gammaos.nano.launch_game, which is
// empty for a path too long for a property: the caller passes the whole one).
inline bool launchIsGame(const std::string& pkg, const std::string& launchGame) {
    return isEscApp(pkg) || !launchGame.empty();
}

// What the old app's window state is, from the properties Nano and system_server keep:
// LAUNCH_APP / DRAWN_PKG (sys.gammaos.nano.launch_app / win_drawn_pkg), START_MS (launch_start_ms, 0 when
// empty) and NOW_MS, on the same clock (elapsed realtime). Only the app Nano launched can be judged.
inline Drew drewFrom(const std::string& oldPkg, const std::string& launchApp, const std::string& drawnPkg,
                     int64_t startMs, int64_t nowMs) {
    if (oldPkg.empty() || oldPkg != launchApp || startMs <= 0) return Drew::Unknown;
    if (drawnPkg == oldPkg) return Drew::Yes;
    return nowMs - startMs >= kNeverDrewMs ? Drew::No : Drew::Unknown;
}

inline Decision decide(const Input& in) {
    Decision d;
    const OldApp& o = in.old;
    if (o.pkg.empty() || !o.running) return d;
    const bool same = o.pkg == in.target;
    // The session that runs and answers: pick it up where it is.
    if (in.sameSession && same && o.drew != Drew::No) {
        d.step = Step::Resume;
        return d;
    }
    // Never drew a window: nothing in it to save, and it would swallow the next start (the launch lands in
    // its dead activity record). A kept app of another package is still left alone.
    if (o.drew == Drew::No) {
        d.step = (o.keepAlive && !same) ? Step::LeaveRunning : Step::ForceStopNow;
        return d;
    }
    // A game that responds is asked to save first (also when it is kept: RetroArch never is,
    // but the same package is relaunched anyway and cannot share one instance).
    if (o.escApp && !o.onPanel && (same || !o.keepAlive)) {
        d.step = Step::EscThenForceStop;
        d.escWaitMs = kEscWaitMs;
        return d;
    }
    if (o.keepAlive) {
        // Left running behind the new app. The same package is started warm, not stopped.
        d.step = same ? Step::Nothing : Step::LeaveRunning;
        return d;
    }
    d.step = Step::ForceStopNow;
    return d;
}

// Whether the old app Nano can read from its properties (LAUNCH_APP, running per the framework) is one
// to deal with when the overlay's own record (mOverlayPausedPkg) is empty: the app was left behind (the
// Back hold leaves a game that is saving) or hangs without a window. Never the Dual Screen app,
// never an app that a start without an am command (a move between screens) is about to bring up, and
// a plain app of the same package is the warm start of a kept app, left as it was.
inline bool useLaunchedApp(const std::string& launchApp, bool appLaunched, const std::string& target,
                           const std::string& panelApp, bool startsApp, Drew drew) {
    if (!startsApp || !appLaunched || launchApp.empty() || launchApp == panelApp) return false;
    if (launchApp != target) return true;
    return isEscApp(launchApp) || drew == Drew::No;
}

// A launch Nano started: whether it is given up. WATCHING is set for a cold start of an app (a warm
// one has drawn already); DRAWN says the target drew its first window; SINCE_START_MS counts from the
// start command. KILLING: the launch worker still holds the transition (the old app is closing).
inline bool startFailed(bool watching, bool drawn, bool killing, int64_t sinceStartMs,
                        const StartLimit& limit = StartLimit()) {
    return watching && !drawn && !killing && !limit.leaveRunning && sinceStartMs > limit.ms;
}

// How long after its start command the overlay goes from over a watched start that has not drawn: at the
// limit when it is left running, else a backstop a minute after the limit, should startFailed never run.
inline int64_t undrawnCeilingMs(const StartLimit& limit) {
    return limit.leaveRunning ? limit.ms : limit.ms + 60000;
}

// The overlay may drop onto the app once it is the foreground app and, when watched, has drawn.
inline bool launchReady(bool watching, bool drawn, bool foregroundIsTarget) {
    return foregroundIsTarget && (!watching || drawn);
}

}  // namespace nanolaunchguard
