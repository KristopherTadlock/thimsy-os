// The game's pause under the overlays (NanoOverlayPause.h): when Nano pauses and resumes it, which
// raises hold it, what each overlay action needs first, which call each exit makes, and Android's
// drivers: the profile lookup, the respawn record, and the worker's queue and state that
// platform/firmware/GamePause.cpp runs (OA-73: this is the part of the firmware's pause that needs no
// device). nano-144's suspend plan and its request queue (NanoSuspendPlan.h) were folded in at W34-1:
// their tests are here, as OverlayPauseRaise, OverlayPauseAction and the OverlayPauseQueue and
// OverlayPauseWorker tests marked "nano-144". RetroArch's command-port rules are tested with their
// one copy, NanoRetroArchCmd_test.cpp.

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "NanoOverlayPause.h"

using namespace android::overlaypause;

// ---- the hold ----

TEST(OverlayPause, TheQuickMenuPausesAndItsCloseResumes) {
    Hold h;
    EXPECT_FALSE(h.paused());
    EXPECT_EQ(Op::kPause, h.add(kReasonMenu));
    EXPECT_TRUE(h.paused());
    EXPECT_EQ(Op::kResume, h.remove(kReasonMenu));
    EXPECT_FALSE(h.paused());
    EXPECT_EQ(0u, h.reasons());
}

TEST(OverlayPause, TheMapOpenedFromTheQuickMenuKeepsTheOnePause) {
    // One raise is one reason: the map opened from the menu, and the menu reached from the map, add
    // nothing, and the game is resumed once, when the overlay goes down.
    Hold h;
    EXPECT_EQ(Op::kPause, h.add(kReasonMenu));    // the Quick Menu
    EXPECT_EQ(Op::kNone, h.add(kReasonMenu));     // its Button Map row: still the same raise
    EXPECT_TRUE(h.paused());
    EXPECT_EQ(Op::kResume, h.remove(kReasonMenu));
    EXPECT_EQ(Op::kNone, h.remove(kReasonMenu));  // a second hide is not a second resume
}

TEST(OverlayPause, TheClockAndTheMenuShareOnePause) {
    // The only order the two meet in: the standalone clock (Freeze App Under Clock) holds the game,
    // the Anbernic button opens the Quick Menu on its layer during the retract (overlayPoll's summon
    // while the layer is up), and the clock's close lets its reason go. The game stays paused under
    // the menu, and resumes once, when the overlay goes down.
    // Each change of the set while held is told to the platform (kChange): Android freezes the app for
    // the menu on top of the clock's pause activity, and finishes the activity at the clock's close.
    Hold h;
    EXPECT_EQ(Op::kPause, h.add(kReasonClock));
    EXPECT_EQ(Op::kChange, h.add(kReasonMenu));
    EXPECT_EQ(Op::kNone, h.add(kReasonMenu));     // no change: nothing to tell
    EXPECT_EQ(Op::kChange, h.remove(kReasonClock));
    EXPECT_TRUE(h.paused());
    EXPECT_TRUE(h.holds(kReasonMenu));
    EXPECT_FALSE(h.holds(kReasonClock));
    EXPECT_EQ(Op::kResume, h.remove(kReasonMenu));

    // The clock's own raise: it alone pauses and resumes.
    EXPECT_EQ(Op::kPause, h.add(kReasonClock));
    EXPECT_EQ(Op::kNone, h.remove(kReasonMenu));  // not held for the menu: no change
    EXPECT_EQ(Op::kResume, h.remove(kReasonClock));
}

TEST(OverlayPause, CloseGameAbandonsAndNeverResumesFirst) {
    Hold h;
    h.add(kReasonMenu);
    h.add(kReasonClock);
    EXPECT_EQ(Op::kAbandon, h.close());
    EXPECT_FALSE(h.paused());
    // The overlay's hide that follows the quit finds nothing to resume.
    EXPECT_EQ(Op::kNone, h.remove(kReasonMenu));
    EXPECT_EQ(Op::kNone, h.remove(kReasonClock));
    // Closing a game Nano never held changes nothing.
    EXPECT_EQ(Op::kNone, h.close());
}

TEST(OverlayPause, AHoldAfterACloseStartsAgain) {
    Hold h;
    h.add(kReasonMenu);
    h.close();
    EXPECT_EQ(Op::kPause, h.add(kReasonMenu));   // the next game, under the next raise
}

using android::nanofocus::FocusKind;

TEST(OverlayPause, WhichRaisesHold) {
    EXPECT_TRUE(raiseHolds(true, false, RaiseKind::QuickMenu, FocusKind::Game));   // the setting on (default)
    EXPECT_FALSE(raiseHolds(false, false, RaiseKind::QuickMenu, FocusKind::Game)); // the setting off: it runs
    EXPECT_FALSE(raiseHolds(true, true, RaiseKind::QuickMenu, FocusKind::Game));   // the launcher's wallpaper
    EXPECT_FALSE(raiseHolds(true, false, RaiseKind::QuickMenu, FocusKind::None));  // Nano's own menus
    EXPECT_FALSE(raiseHolds(true, false, RaiseKind::Clock, FocusKind::Game));      // the PSP clock: its own setting
    static_assert(kSettingDefault, "OA-69 Q4: the game pauses by default");
}

// nano-144 (NanoSuspendPlan_test.cpp's SuspendPlan tests, W34-1).
TEST(OverlayPauseRaise, OnlySummonedRaisesOverAnAppHold) {
    for (RaiseKind k : {RaiseKind::QuickMenu, RaiseKind::Applications, RaiseKind::ButtonMap, RaiseKind::PowerHold}) {
        EXPECT_TRUE(raiseHolds(true, false, k, FocusKind::App));
        EXPECT_TRUE(raiseHolds(true, false, k, FocusKind::Game));
        EXPECT_TRUE(raiseHolds(true, false, k, FocusKind::NativeGame));
        EXPECT_FALSE(raiseHolds(true, false, k, FocusKind::None));   // Nano's own menus: nothing to pause
    }
}

TEST(OverlayPauseRaise, TheKeyboardPopUpsToastsAndControlCenterNeverHold) {
    // The app must keep running under them: the keyboard types into it.
    for (RaiseKind k : {RaiseKind::Keyboard, RaiseKind::Prompt, RaiseKind::Toast, RaiseKind::ControlCenter,
                        RaiseKind::Clock}) {
        EXPECT_FALSE(raiseKindHolds(k));
        EXPECT_FALSE(raiseHolds(true, false, k, FocusKind::App));
        EXPECT_FALSE(raiseHolds(true, false, k, FocusKind::Game));
    }
}

TEST(OverlayPauseRaise, SummonCodes) {
    EXPECT_TRUE(raiseKindForSummon(1) == RaiseKind::QuickMenu);
    EXPECT_TRUE(raiseKindForSummon(2) == RaiseKind::Applications);
    EXPECT_TRUE(raiseKindForSummon(3) == RaiseKind::ButtonMap);
    EXPECT_TRUE(raiseKindForSummon(0) == RaiseKind::PowerHold);   // show_overlay=1 without a code
}

TEST(OverlayPauseAction, WhatEachActionNeedsFirst) {
    EXPECT_TRUE(needFor(Action::Hide) == Need::Resume);
    // Closing closes it as it is: no resume first.
    EXPECT_TRUE(needFor(Action::Close) == Need::Close);
    // It has to run to do its part: save and quit on Esc (a launch over it, every power-off), save for
    // Quick Resume, lay itself out again. Kill All thaws it before its force-stop, as nano-144 does
    // (NanoMenuPS3Menu.cpp QA_KILL_ALL, NanoMenuSystem.cpp prepareShutdown).
    EXPECT_TRUE(needFor(Action::KillAll) == Need::LetRun);
    EXPECT_TRUE(needFor(Action::LaunchOther) == Need::LetRun);
    EXPECT_TRUE(needFor(Action::PowerWithQuickResume) == Need::LetRun);
    EXPECT_TRUE(needFor(Action::PowerPlain) == Need::LetRun);
    EXPECT_TRUE(needFor(Action::Orientation) == Need::LetRun);
    EXPECT_TRUE(needFor(Action::MoveScreen) == Need::LetRun);
    // Stays held.
    EXPECT_TRUE(needFor(Action::ScreenOff) == Need::Nothing);
    EXPECT_TRUE(needFor(Action::MenuOnly) == Need::Nothing);
}

// ---- Android's drivers ----

TEST(OverlayPauseDriver, NamesRoundTrip) {
    for (Driver d : {Driver::kAppCtl, Driver::kLifecycle, Driver::kRetroArchCmd, Driver::kSigStop, Driver::kNone})
        EXPECT_EQ(d, driverFromName(driverName(d), Driver::kNone)) << driverName(d);
    EXPECT_EQ(Driver::kLifecycle, driverFromName("", Driver::kLifecycle));
    EXPECT_EQ(Driver::kNone, driverFromName("freeze", Driver::kNone));   // an unknown name
    EXPECT_EQ(Driver::kNone, driverFromName("Lifecycle", Driver::kNone)); // names are exact
}

TEST(OverlayPauseDriver, AProfileWithoutPauseIsAppCtlThenNone) {
    // W34-1: nano-144's freeze through thimsy_app_control is the firmware's default.
    const Choice c = choiceFrom("", "");
    EXPECT_EQ(Driver::kAppCtl, c.first);
    EXPECT_EQ(Driver::kNone, c.fallback);
}

TEST(OverlayPauseDriver, RetroArchCmdFallsBackToItsFallback) {
    const Choice c = choiceFrom("retroarch_cmd", "appctl");
    EXPECT_EQ(Driver::kRetroArchCmd, c.first);
    EXPECT_EQ(Driver::kAppCtl, c.fallback);
}

TEST(OverlayPauseDriver, TheClockNeverFreezes) {
    // Freeze App Under Clock pauses through the game's own lifecycle, as nano-144 does: appctl and
    // sigstop become lifecycle, for the driver and for the fallback; a profile's other drivers stay.
    EXPECT_EQ(Driver::kLifecycle, clockChoice(choiceFrom("appctl", "none")).first);
    EXPECT_EQ(Driver::kNone, clockChoice(choiceFrom("appctl", "none")).fallback);
    const Choice ra = clockChoice(choiceFrom("retroarch_cmd", "appctl"));
    EXPECT_EQ(Driver::kRetroArchCmd, ra.first);
    EXPECT_EQ(Driver::kLifecycle, ra.fallback);
    EXPECT_EQ(Driver::kNone, clockChoice(choiceFrom("appctl", "lifecycle")).fallback);   // the same twice
    EXPECT_EQ(Driver::kLifecycle, clockChoice(choiceFrom("sigstop", "")).first);
    EXPECT_EQ(Driver::kLifecycle, clockChoice(choiceFrom("retroarch_cmd", "sigstop")).fallback);
}

TEST(OverlayPauseDriver, ASameOrUnknownFallbackIsNone) {
    EXPECT_EQ(Driver::kNone, choiceFrom("lifecycle", "lifecycle").fallback);
    EXPECT_EQ(Driver::kNone, choiceFrom("sigstop", "bogus").fallback);
    EXPECT_EQ(Driver::kAppCtl, choiceFrom("bogus", "").first);      // an unknown driver: the default
    EXPECT_EQ(Driver::kNone, choiceFrom("none", "").first);         // an app that misbehaves
}

TEST(OverlayPauseDriver, CloseGameUndoesOnlyWhatBlocksTheExit) {
    // Lifecycle: the exit key goes to the focused window, so the activity goes first; with no key the
    // game is closed paused and the activity is cleared after it.
    EXPECT_EQ(Undo::kBeforeExitKey, abandonUndo(Driver::kLifecycle, true, false));
    EXPECT_EQ(Undo::kAfterGameGone, abandonUndo(Driver::kLifecycle, false, false));
    // A stopped process reads no key; force-stop kills it stopped, then whatever is left is continued.
    EXPECT_EQ(Undo::kBeforeExitKey, abandonUndo(Driver::kSigStop, true, false));
    EXPECT_EQ(Undo::kAfterGameGone, abandonUndo(Driver::kSigStop, false, false));
    // RetroArch quits while paused and is never toggled back.
    EXPECT_EQ(Undo::kNothing, abandonUndo(Driver::kRetroArchCmd, true, false));
    EXPECT_EQ(Undo::kNothing, abandonUndo(Driver::kRetroArchCmd, false, false));
    EXPECT_EQ(Undo::kNothing, abandonUndo(Driver::kNone, true, false));
    // appctl (nano-144): a frozen app reads no key, so it is thawed and its answer waited for before
    // the key; closed without a key, it is thawed once it has gone (a no-op for a gone app).
    EXPECT_EQ(Undo::kBeforeExitKey, abandonUndo(Driver::kAppCtl, true, false));
    EXPECT_EQ(Undo::kAfterGameGone, abandonUndo(Driver::kAppCtl, false, false));
}

TEST(OverlayPauseDriver, AGameKeptRunningIsResumedNotAbandoned) {
    // Keep Running in Background or a foreground service, with another app launched over it
    // (overlayCloseRunningApp, GamePause::resumeKept): the game stays, so every driver's pause is
    // undone as a menu close undoes it. RetroArch gets its PAUSE_TOGGLE back rather than being left
    // paused in the background with no record of Nano's pause.
    EXPECT_EQ(Undo::kResume, abandonUndo(Driver::kRetroArchCmd, false, true));
    EXPECT_EQ(Undo::kResume, abandonUndo(Driver::kLifecycle, false, true));
    EXPECT_EQ(Undo::kResume, abandonUndo(Driver::kSigStop, false, true));
    EXPECT_EQ(Undo::kResume, abandonUndo(Driver::kAppCtl, false, true));
    EXPECT_EQ(Undo::kNothing, abandonUndo(Driver::kNone, false, true));
    // Kept running wins over an exit key: none is sent to a game that stays.
    EXPECT_EQ(Undo::kResume, abandonUndo(Driver::kRetroArchCmd, true, true));
}

// ---- which call each exit makes ----

TEST(OverlayPauseRelease, EveryExitByItsFacts) {
    struct Row {
        const char* exit;
        bool held, keptRunning, exitKey, nextAppStarts;
        Release want;
    };
    const Row rows[] = {
        // Nano never held the game (the setting off, the launcher's wallpaper): nothing, on every exit.
        {"not held", false, false, true, true, Release::kNone},
        {"not held, kept", false, true, false, false, Release::kNone},
        // Close Current App over RetroArch, overlay-home or not: the Esc goes through first.
        {"quit, a game", true, false, true, false, Release::kAbandonExitKey},
        // Close Game / Close App closes at once with no key and no Keep Running exemption (OA-80):
        // cleared after it has gone, the platform's stopping first.
        {"Close Game", true, false, false, false, Release::kAbandonAfterGone},
        // A power-off and the microSD move's RetroArch stop: the same.
        {"power-off", true, false, true, false, Release::kAbandonExitKey},
        // A launch over a game: the Esc first, then the next app once the game is gone.
        {"launch over a game", true, false, true, true, Release::kAbandonExitKey},
        // A plain app force-stopped (Close Current App, Kill All, a launch over it): cleared after.
        {"force-stopped", true, false, false, false, Release::kAbandonAfterGone},
        {"launch over an app", true, false, false, true, Release::kAbandonAfterGone},
        // Keep Running in Background or a foreground service, quit to the launcher: a plain resume.
        {"kept, quit to home", true, true, false, false, Release::kResume},
        // The same app with another launched over it: resumed and waited for.
        {"kept, launch over it", true, true, false, true, Release::kResumeKept},
        // Kept running wins over an exit key: no key is sent to a game that stays.
        {"kept, with a key", true, true, true, true, Release::kResumeKept},
    };
    for (const Row& r : rows)
        EXPECT_EQ(r.want, releaseCall(r.held, r.keptRunning, r.exitKey, r.nextAppStarts)) << r.exit;
}

TEST(OverlayPauseRelease, OnlyAPlainResumeReturnsAtOnce) {
    // The blocking calls run off the render thread (NanoMenuOverlay.cpp's exits; prepareShutdown is
    // the power-off exception NanoPlatform.h records).
    EXPECT_FALSE(releaseBlocks(Release::kNone));
    EXPECT_FALSE(releaseBlocks(Release::kResume));
    EXPECT_TRUE(releaseBlocks(Release::kResumeKept));
    EXPECT_TRUE(releaseBlocks(Release::kAbandonExitKey));
    EXPECT_TRUE(releaseBlocks(Release::kAbandonAfterGone));
}

TEST(OverlayPauseRelease, OnlyAStopWithoutAnExitKeyIsLetThroughFirst) {
    // GamePause::stopping before the force-stop (Linux: the stage's close), so a gated game reads its
    // QUIT or SIGTERM; an exit key's abandon already comes before the key.
    EXPECT_FALSE(releaseStopsFirst(Release::kNone));
    EXPECT_FALSE(releaseStopsFirst(Release::kResume));
    EXPECT_FALSE(releaseStopsFirst(Release::kResumeKept));
    EXPECT_FALSE(releaseStopsFirst(Release::kAbandonExitKey));
    EXPECT_TRUE(releaseStopsFirst(Release::kAbandonAfterGone));
}

// ---- Android: the pause activity is never the app under the overlay ----

TEST(OverlayPauseActivity, ThePauseActivityIsToldApartFromShaderControlsOwnUi) {
    EXPECT_TRUE(isPauseActivity(kPauseActivity));
    EXPECT_TRUE(isPauseActivity("com.gammaos.shadercontrol/com.gammaos.shadercontrol.NanoPauseActivity"));
    EXPECT_FALSE(isPauseActivity("com.gammaos.shadercontrol/.MainActivity"));   // its own UI is an app
    EXPECT_FALSE(isPauseActivity("com.gammaos.shadercontrol"));
    EXPECT_FALSE(isPauseActivity("com.gammaos.shadercontrolx/.NanoPauseActivity"));
    EXPECT_FALSE(isPauseActivity("com.retroarch.aarch64/com.retroarch.browser.retroactivity.RetroActivityFuture"));
    EXPECT_FALSE(isPauseActivity(""));
}

// ---- Android: the profile lookup ----

namespace {

ProfilePause profile(std::vector<std::string> packages, const char* driver, const char* fallback) {
    ProfilePause p;
    p.packages = std::move(packages);
    p.driver = driver;
    p.fallback = fallback;
    return p;
}

// mods/hotkeys' shape: a RetroArch profile with its command port on (the shipped one is appctl then
// none), a prefix entry, a profile with no "pause", fallback.json (appctl then none).
std::vector<ProfilePause> shippedProfiles() {
    return {
        profile({"com.retroarch", "com.retroarch.aarch64"}, "retroarch_cmd", "appctl"),
        profile({"org.ppsspp.*"}, "sigstop", ""),
        profile({"com.seedlessds.app"}, "", ""),
        profile({"*"}, "appctl", "none"),
    };
}

}  // namespace

TEST(OverlayPauseProfiles, AnExactEntryPicksItsProfile) {
    const Choice c = choiceForPackage(shippedProfiles(), "com.retroarch.aarch64");
    EXPECT_EQ(Driver::kRetroArchCmd, c.first);
    EXPECT_EQ(Driver::kAppCtl, c.fallback);
}

TEST(OverlayPauseProfiles, APrefixEntryMatchesWhatStartsWithIt) {
    EXPECT_EQ(Driver::kSigStop, choiceForPackage(shippedProfiles(), "org.ppsspp.ppssppgold").first);
    // Not a prefix of the entry's own text: the "*" profile.
    EXPECT_EQ(Driver::kAppCtl, choiceForPackage(shippedProfiles(), "org.ppssp").first);
    // An exact entry is not a prefix: com.retroarch does not cover com.retroarch.ra32.
    EXPECT_EQ(Driver::kAppCtl, choiceForPackage(shippedProfiles(), "com.retroarch.ra32").first);
}

TEST(OverlayPauseProfiles, TheStarProfileIsTheLastResort) {
    // "*" is listed first here, and still loses to the profile that names the package.
    std::vector<ProfilePause> ps = shippedProfiles();
    ps.insert(ps.begin(), profile({"*"}, "none", ""));
    ps.pop_back();
    EXPECT_EQ(Driver::kRetroArchCmd, choiceForPackage(ps, "com.retroarch").first);
    EXPECT_EQ(Driver::kNone, choiceForPackage(ps, "com.example.game").first);
}

TEST(OverlayPauseProfiles, AProfileWithoutPauseOrNoProfileIsTheDefault) {
    std::vector<ProfilePause> ps = shippedProfiles();
    ps.back().driver = "sigstop";   // a "*" profile that differs from the default
    const Choice own = choiceForPackage(ps, "com.seedlessds.app");
    EXPECT_EQ(Driver::kAppCtl, own.first);   // its own profile wins over "*", with the default
    EXPECT_EQ(Driver::kNone, own.fallback);
    const Choice none = choiceForPackage({}, "com.example.game");
    EXPECT_EQ(Driver::kAppCtl, none.first);
    EXPECT_EQ(Driver::kNone, none.fallback);
}

// ---- Android: the respawn record ----

TEST(OverlayPauseRecord, RoundTrips) {
    for (Driver d : {Driver::kAppCtl, Driver::kLifecycle, Driver::kRetroArchCmd, Driver::kSigStop, Driver::kNone}) {
        for (bool toggled : {false, true}) {
            PauseRecord in;
            in.driver = d;
            in.toggled = toggled;
            in.package = "com.retroarch.aarch64";
            PauseRecord out;
            ASSERT_TRUE(parseRecord(formatRecord(in), &out)) << formatRecord(in);
            EXPECT_EQ(in.driver, out.driver);
            EXPECT_EQ(in.toggled, out.toggled);
            EXPECT_EQ(in.package, out.package);
        }
    }
    EXPECT_EQ("retroarch_cmd 1 com.retroarch\n", formatRecord(PauseRecord{Driver::kRetroArchCmd, true, "com.retroarch"}));
}

TEST(OverlayPauseRecord, AShortOrForeignRecordIsRefused) {
    PauseRecord r;
    r.package = "kept";
    EXPECT_FALSE(parseRecord("", &r));
    EXPECT_FALSE(parseRecord("lifecycle", &r));            // cut short before the flag
    EXPECT_FALSE(parseRecord("lifecycle yes pkg", &r));    // not a flag
    EXPECT_FALSE(parseRecord("freeze 0 pkg", &r));         // not a driver
    EXPECT_EQ("kept", r.package);                          // left as it was
    // Cut short after the flag: still a record, with no package.
    ASSERT_TRUE(parseRecord("lifecycle 0", &r));
    EXPECT_EQ(Driver::kLifecycle, r.driver);
    EXPECT_EQ("", r.package);
    // Spaces and a CRLF around the words.
    ASSERT_TRUE(parseRecord("  sigstop   1\tcom.x \r\n", &r));
    EXPECT_EQ(Driver::kSigStop, r.driver);
    EXPECT_TRUE(r.toggled);
    EXPECT_EQ("com.x", r.package);
}

TEST(OverlayPauseRecord, RecoveryUndoesOnlyWhatIsStillThere) {
    int activityAsked = 0, raAsked = 0;
    bool activity = true;
    RaStatus ra = RaStatus::kPaused;
    auto running = [&] { activityAsked++; return activity; };
    auto status = [&] { raAsked++; return ra; };
    auto rec = [](Driver d, bool toggled) { return PauseRecord{d, toggled, "pkg"}; };

    // lifecycle: finished only while the activity is still there.
    EXPECT_EQ(Recovery::kFinishActivity, recoverAction(rec(Driver::kLifecycle, false), running, status));
    activity = false;
    EXPECT_EQ(Recovery::kNothing, recoverAction(rec(Driver::kLifecycle, false), running, status));
    EXPECT_EQ(0, raAsked);   // RetroArch's port is not asked about a lifecycle record

    // retroarch_cmd: toggled back only if Nano toggled it and RetroArch is still paused.
    EXPECT_EQ(Recovery::kToggleBack, recoverAction(rec(Driver::kRetroArchCmd, true), running, status));
    ra = RaStatus::kPlaying;   // the player (or RetroArch) already ran it again
    EXPECT_EQ(Recovery::kNothing, recoverAction(rec(Driver::kRetroArchCmd, true), running, status));
    ra = RaStatus::kPaused;
    const int before = raAsked;
    EXPECT_EQ(Recovery::kNothing, recoverAction(rec(Driver::kRetroArchCmd, false), running, status));
    EXPECT_EQ(before, raAsked);   // not toggled by Nano: the player's pause, and no question asked
    EXPECT_EQ(2, activityAsked);

    // sigstop (the frozen marker's), appctl (system_server's death token, the frozen marker) and none:
    // nothing here.
    EXPECT_EQ(Recovery::kNothing, recoverAction(rec(Driver::kSigStop, false), running, status));
    EXPECT_EQ(Recovery::kNothing, recoverAction(rec(Driver::kAppCtl, false), running, status));
    EXPECT_EQ(Recovery::kNothing, recoverAction(rec(Driver::kNone, false), running, status));
}

// ---- Android: the worker's queue and its state ----

namespace {

Target pkg(const std::string& p) {
    Target t;
    t.pkg = p;
    return t;
}

// A pause for the menu (the default) or the set given, as GamePause::pause posts it.
Request pauseReq(const Target& t, unsigned reasons = kReasonMenu) {
    Request r;
    r.kind = Kind::kPause;
    r.target = t;
    r.reasons = reasons;
    return r;
}

Request req(Kind kind, bool exitKey = false, bool kept = false) {
    Request r;
    r.kind = kind;
    r.exitKey = exitKey;
    r.keptRunning = kept;
    return r;
}

Request closeReq(const Target& t) {
    Request r;
    r.kind = Kind::kClose;
    r.target = t;
    return r;
}

const std::string& who(const Target& t) { return t.pkg; }

// The firmware's drivers, recorded: each call as a line, and engage's and undo's answer per driver.
class FakeDrivers : public Drivers {
 public:
    Choice choice;
    std::map<Driver, Sent> engages;   // a driver not listed takes hold
    std::map<Driver, Sent> undos;     // a driver not listed is undone
    std::vector<std::string> calls;

    Choice choiceFor(const std::string& p) override {
        calls.push_back("choice " + p);
        return choice;
    }
    Sent engage(Driver d, const Target& t, int64_t madeNs) override {
        calls.push_back(std::string("engage ") + driverName(d) + " " + who(t) +
                        (madeNs ? " @" + std::to_string(madeNs) : std::string()));
        auto it = engages.find(d);
        return it == engages.end() ? Sent::kOk : it->second;
    }
    Sent undo(Driver d, const Target& t, int64_t madeNs) override {
        calls.push_back(std::string("undo ") + driverName(d) + " " + who(t) +
                        (madeNs ? " @" + std::to_string(madeNs) : std::string()));
        auto it = undos.find(d);
        return it == undos.end() ? Sent::kOk : it->second;
    }
    void undoLater(Driver d, const Target& t, int64_t madeNs) override {
        calls.push_back(std::string("later ") + driverName(d) + " " + who(t) +
                        (madeNs ? " @" + std::to_string(madeNs) : std::string()));
    }
    void waitInFront(const std::string& p) override { calls.push_back("front " + p); }
    void waitGone(const Target& t) override { calls.push_back("gone " + who(t)); }
    void close(const Target& t, int64_t) override { calls.push_back("close " + who(t)); }
    void forget(Driver d) override { calls.push_back(std::string("forget ") + driverName(d)); }
    void recoverRecord() override { calls.push_back("recover"); }
};

// The firmware's run loop without its thread: what GamePause.cpp's run() does under its mutex.
void drain(PauseQueue& q, PauseWorker& w) {
    while (!q.empty()) {
        const PauseQueue::Next n = q.take(w.remembers());
        if (n.run) w.handle(n.request);
        q.finish(n);
    }
}

}  // namespace

TEST(OverlayPauseQueue, APauseWithItsResumeBehindItRunsNeither) {
    // The menu opened and closed before the worker reached the pause (nano-144: a quick hide cancels a
    // waiting suspend; nothing goes out at all).
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("com.game")));
    const uint64_t resumeTicket = q.post(req(Kind::kResume));
    EXPECT_FALSE(q.done(resumeTicket));
    drain(q, w);
    EXPECT_TRUE(d.calls.empty());
    EXPECT_FALSE(w.held());
    EXPECT_TRUE(q.done(resumeTicket));   // both settled by the one step
}

TEST(OverlayPauseQueue, PauseResumePauseRunsOnePause) {
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("com.game")));
    q.post(req(Kind::kResume));
    q.post(pauseReq(pkg("com.game")));
    drain(q, w);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice com.game", "engage appctl com.game"}));
    EXPECT_TRUE(w.held());
    EXPECT_EQ(Driver::kAppCtl, w.menuDriver());
}

TEST(OverlayPauseQueue, WhileHeldAPairIsNotSkipped) {
    // The game is held; a second raise's pause-then-resume reaches the worker. The pause does nothing
    // (already held: never a second suspend) and the resume undoes the hold, as the Hold asked.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("g")));
    drain(q, w);
    d.calls.clear();
    q.post(pauseReq(pkg("g")));
    q.post(req(Kind::kResume));
    drain(q, w);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl g", "forget appctl"}));
    EXPECT_FALSE(w.held());
}

TEST(OverlayPauseQueue, AResumeCanNeverOvertakeItsPause) {
    // nano-144: the pause is on its way (taken by the worker) when the overlay hides; the resume
    // posted meanwhile comes out after it, and carries the later request time.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    Request p = pauseReq(pkg("g"));
    p.madeNs = 10;
    q.post(p);
    PauseQueue::Next first = q.take(w.held());   // on the wire
    Request r = req(Kind::kResume);
    r.madeNs = 20;
    q.post(r);
    w.handle(first.request);
    q.finish(first);
    drain(q, w);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage appctl g @10", "undo appctl g @20", "forget appctl"}));
}

TEST(OverlayPauseQueue, AnAbandonTicketIsDoneOnlyOnceItRan) {
    // postAndWait waits on the abandon's ticket: a skipped pair ahead of it settles two tickets, and
    // the abandon's own is reached only by its own step.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("com.game")));
    q.post(req(Kind::kResume));
    const uint64_t abandon = q.post(req(Kind::kAbandon, true));
    PauseQueue::Next n = q.take(w.held());
    EXPECT_FALSE(n.run);
    EXPECT_EQ(2u, n.count);
    q.finish(n);
    EXPECT_FALSE(q.done(abandon));
    n = q.take(w.held());
    EXPECT_TRUE(n.run);
    EXPECT_EQ(Kind::kAbandon, n.request.kind);
    w.handle(n.request);
    q.finish(n);
    EXPECT_TRUE(q.done(abandon));
    EXPECT_TRUE(q.empty());
}

TEST(OverlayPauseQueue, ACloseGoesAheadOfWhatWaits) {
    // nano-144: a close drops whatever else waits and is always sent. The game is closed as it is,
    // frozen, never thawed first; its ticket is reached once the close ran.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("g")));
    drain(q, w);
    d.calls.clear();
    q.post(req(Kind::kResume));       // an earlier hide, still waiting
    q.post(pauseReq(pkg("g")));       // the next raise's
    q.post(req(Kind::kLetRun));
    const uint64_t close = q.post(closeReq(pkg("g")));
    drain(q, w);
    EXPECT_TRUE(q.done(close));
    EXPECT_EQ(d.calls, (std::vector<std::string>{"close g", "forget appctl"}));   // no "undo appctl g" first
    EXPECT_FALSE(w.held());
}


// SYNC54 slice 5: a suspend that froze nothing is scheduled again, not slept out on the worker, and
// anything that lets the game go cancels it.
TEST(OverlayPauseQueue, ABusySuspendIsScheduledAgainAndAResumeCancelsIt) {
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kRetry;   // the app's binder busy: nothing frozen
    PauseWorker w(d);
    PauseQueue q;
    const uint64_t pause = q.post(pauseReq(pkg("g")));
    PauseQueue::Next n = q.take(w.remembers(), 1000);
    const Outcome o = w.handle(n.request);
    EXPECT_TRUE(o.retry);
    EXPECT_EQ(200, o.retryDelayMs);
    EXPECT_EQ(1, o.retryRequest.attempt);
    EXPECT_FALSE(w.held());
    EXPECT_TRUE(w.heldTarget(pkg("g")));          // the ask stands: needsSuspend does not re-ask
    EXPECT_FALSE(w.heldTarget(pkg("other")));
    EXPECT_TRUE(q.scheduleRetry(n, o.retryRequest, 1200));
    EXPECT_FALSE(q.done(pause));                  // waitSent still waits for the retry
    EXPECT_EQ(1200, q.nextDueMs(1000));
    EXPECT_EQ(pkg("g"), q.retryTarget());
    // The menu closes before the retry is due: it is cancelled, never freezes after the resume.
    const uint64_t resume = q.post(req(Kind::kResume));
    EXPECT_TRUE(q.done(pause));
    EXPECT_FALSE(q.done(resume));
    EXPECT_EQ(0, q.nextDueMs(1000));
    d.calls.clear();
    drain(q, w);
    EXPECT_TRUE(d.calls.empty());                 // nothing to undo: it never froze
    EXPECT_FALSE(w.heldTarget(pkg("g")));
}

TEST(OverlayPauseQueue, AResumeOfAnotherGameDoesNotCancelTheRetry) {
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kRetry;
    PauseWorker w(d);
    PauseQueue q;
    const uint64_t pause = q.post(pauseReq(pkg("g")));
    PauseQueue::Next n = q.take(w.remembers(), 0);
    const Outcome o = w.handle(n.request);
    ASSERT_TRUE(q.scheduleRetry(n, o.retryRequest, 200));
    Request other = req(Kind::kResume);
    other.target = pkg("other");
    q.post(other);
    EXPECT_FALSE(q.done(pause));                  // g's retry still stands
    EXPECT_EQ(0, q.nextDueMs(0));                 // and the other resume runs first
    n = q.take(w.remembers(), 0);
    EXPECT_EQ(Kind::kResume, n.request.kind);
    w.handle(n.request);
    q.finish(n);
    EXPECT_TRUE(w.heldTarget(pkg("g")));
    // At its due time the retry runs; the binder answers now.
    d.engages[Driver::kAppCtl] = Sent::kOk;
    EXPECT_EQ(200, q.nextDueMs(0));
    n = q.take(w.remembers(), 200);
    const Outcome o2 = w.handle(n.request);
    EXPECT_EQ(Outcome::kPaused, o2.what);
    q.finish(n);
    EXPECT_TRUE(q.done(pause));
    EXPECT_TRUE(w.held());
}

TEST(OverlayPauseQueue, AWaitBehindARetryWaitsAndANewPauseKeepsTheTryCount) {
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kRetry;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("g")));
    PauseQueue::Next n = q.take(w.remembers(), 0);
    const Outcome o = w.handle(n.request);
    ASSERT_TRUE(q.scheduleRetry(n, o.retryRequest, 200));
    const uint64_t wait = q.post(req(Kind::kWait));
    EXPECT_EQ(200, q.nextDueMs(0));               // waitSent does not pass the retry
    EXPECT_FALSE(q.done(wait));
    // The reasons change while it waits: the new pause supersedes, keeping attempt 1, so the
    // tries stay bounded; the wait behind it still waits for the new pause.
    q.post(pauseReq(pkg("g"), kReasonMenu | kReasonClock));
    EXPECT_EQ(0, q.nextDueMs(0));
    n = q.take(w.remembers(), 0);                 // the wait first: all before it is settled
    EXPECT_EQ(Kind::kWait, n.request.kind);
    q.finish(n);
    EXPECT_TRUE(q.done(wait));
    n = q.take(w.remembers(), 0);
    EXPECT_EQ(1, n.request.attempt);
    const Outcome o2 = w.handle(n.request);
    EXPECT_TRUE(o2.retry);
    EXPECT_EQ(400, o2.retryDelayMs);              // the second delay, not the first again
    ASSERT_TRUE(q.scheduleRetry(n, o2.retryRequest, 400));
}

TEST(OverlayPauseWorker, ABusySuspendGivesUpAfterTheTriesAndTheNextRaiseAsksAgain) {
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kRetry;
    PauseWorker w(d);
    Request r = pauseReq(pkg("g"));
    for (int attempt = 0; attempt < 3; attempt++) {
        r.attempt = attempt;
        const Outcome o = w.handle(r);
        EXPECT_TRUE(o.retry) << attempt;
        EXPECT_EQ(suspendRetryDelayMs(attempt), o.retryDelayMs);
        r = o.retryRequest;
    }
    const Outcome last = w.handle(r);             // attempt 3: no try left
    EXPECT_EQ(Outcome::kLeftRunning, last.what);
    EXPECT_FALSE(last.retry);
    EXPECT_FALSE(w.heldTarget(pkg("g")));
    d.engages[Driver::kAppCtl] = Sent::kOk;
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("g"))).what);
}

TEST(OverlayPauseWorker, ATargetResumeLetsOnlyThatGameGo) {
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g")));
    Request other = req(Kind::kResume);
    other.target = pkg("other");
    EXPECT_EQ(Outcome::kNothing, w.handle(other).what);
    EXPECT_TRUE(w.heldTarget(pkg("g")));          // a stale swap resume cannot thaw g
    Request mine = req(Kind::kResume);
    mine.target = pkg("g");
    EXPECT_EQ(Outcome::kResumed, w.handle(mine).what);
    EXPECT_FALSE(w.held());
}

TEST(OverlayPauseWorker, LetRunForgetsAScheduledSuspend) {
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kRetry;
    PauseWorker w(d);
    EXPECT_TRUE(w.handle(pauseReq(pkg("g"))).retry);
    EXPECT_EQ(Outcome::kLetRun, w.handle(req(Kind::kLetRun)).what);
    EXPECT_FALSE(w.heldTarget(pkg("g")));
    // The hold's later change does not freeze it again until a new raise (letRun's rule).
    d.engages[Driver::kAppCtl] = Sent::kOk;
    d.calls.clear();
    EXPECT_EQ(Outcome::kNothing, w.handle(pauseReq(pkg("g"))).what);
    EXPECT_FALSE(w.heldTarget(pkg("g")));
}

TEST(OverlayPauseWorker, TheFallbackTakesOverWhenTheDriverCannotHold) {
    // A profile with RetroArch's port named first: the port is off as shipped, so it does not answer,
    // and the fallback holds it.
    FakeDrivers d;
    d.choice = choiceFrom("retroarch_cmd", "lifecycle");
    d.engages[Driver::kRetroArchCmd] = Sent::kFailed;
    PauseWorker w(d);
    const Outcome o = w.handle(pauseReq(pkg("com.retroarch")));
    EXPECT_EQ(Outcome::kPaused, o.what);
    EXPECT_TRUE(o.fellBack);
    EXPECT_EQ(Driver::kRetroArchCmd, o.tried);
    EXPECT_EQ(Driver::kLifecycle, w.driver());
    EXPECT_TRUE(w.held());
    EXPECT_TRUE(w.rearmDue());   // lifecycle: its watchdog is re-armed while held
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice com.retroarch", "engage retroarch_cmd com.retroarch",
                                                 "engage lifecycle com.retroarch"}));
}

TEST(OverlayPauseWorker, NeitherHoldingLeavesTheGameRunningAndNothingHeld) {
    FakeDrivers d;
    d.choice = choiceFrom("retroarch_cmd", "lifecycle");
    d.engages[Driver::kRetroArchCmd] = Sent::kFailed;
    d.engages[Driver::kLifecycle] = Sent::kFailed;
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kLeftRunning, w.handle(pauseReq(pkg("com.retroarch"))).what);
    EXPECT_FALSE(w.held());
    EXPECT_FALSE(w.rearmDue());
    EXPECT_EQ("", w.target().pkg);
    d.calls.clear();
    // The menu's close and a Close Game then find nothing to undo.
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kResume)).what);
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kAbandon, true)).what);
    EXPECT_TRUE(d.calls.empty());
}

TEST(OverlayPauseWorker, ADriverOfNoneIsNeverEngaged) {
    // "none" (an app that misbehaves), and a fallback of none: no driver call, nothing held.
    FakeDrivers d;
    d.choice = choiceFrom("none", "");
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kLeftRunning, w.handle(pauseReq(pkg("com.app"))).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice com.app"}));
    d.choice = choiceFrom("sigstop", "");
    d.engages[Driver::kSigStop] = Sent::kFailed;   // no process
    EXPECT_EQ(Outcome::kLeftRunning, w.handle(pauseReq(pkg("com.app"))).what);
    EXPECT_FALSE(w.held());
}

TEST(OverlayPauseWorker, RetroArchCmdAndAppCtlAreNotReArmed) {
    FakeDrivers d;
    d.choice = choiceFrom("retroarch_cmd", "lifecycle");
    PauseWorker w(d);
    w.handle(pauseReq(pkg("com.retroarch")));
    EXPECT_TRUE(w.held());
    EXPECT_FALSE(w.rearmDue());
    FakeDrivers d2;
    PauseWorker w2(d2);
    w2.handle(pauseReq(pkg("com.game")));
    EXPECT_EQ(Driver::kAppCtl, w2.driver());
    EXPECT_FALSE(w2.rearmDue());
}

TEST(OverlayPauseWorker, AbandonUndoesInTheOrderTheExitNeeds) {
    struct Row {
        const char* name;
        const char* driver;
        bool exitKey, kept;
        std::vector<std::string> calls;
        Outcome::What what;
    };
    const Row rows[] = {
        // The exit key reaches only the focused window: the activity goes, the game is in front.
        {"lifecycle, exit key", "lifecycle", true, false, {"undo lifecycle g", "front g", "forget lifecycle"}, Outcome::kLeftForClose},
        // Force-stopped paused: the activity is cleared once the game has gone.
        {"lifecycle, force-stop", "lifecycle", false, false, {"gone g", "undo lifecycle g", "forget lifecycle"}, Outcome::kLeftForClose},
        // A stopped process reads no key: continued first; after a force-stop, continued after.
        {"sigstop, exit key", "sigstop", true, false, {"undo sigstop g", "forget sigstop"}, Outcome::kLeftForClose},
        {"sigstop, force-stop", "sigstop", false, false, {"gone g", "undo sigstop g", "forget sigstop"}, Outcome::kLeftForClose},
        // A frozen app reads no key either: thawed, and the answer waited for, before the key
        // (nano-144's resume-and-wait); after a force-stop, thawed once it has gone.
        {"appctl, exit key", "appctl", true, false, {"undo appctl g", "forget appctl"}, Outcome::kLeftForClose},
        {"appctl, force-stop", "appctl", false, false, {"gone g", "undo appctl g", "forget appctl"}, Outcome::kLeftForClose},
        // RetroArch quits paused: never toggled back.
        {"retroarch_cmd, exit key", "retroarch_cmd", true, false, {"forget retroarch_cmd"}, Outcome::kLeftForClose},
        // Kept running under the next app: undone as a menu close does, and in front before it starts.
        {"lifecycle, kept", "lifecycle", false, true, {"undo lifecycle g", "front g", "forget lifecycle"}, Outcome::kResumedKept},
        {"retroarch_cmd, kept", "retroarch_cmd", false, true, {"undo retroarch_cmd g", "forget retroarch_cmd"}, Outcome::kResumedKept},
        {"appctl, kept", "appctl", false, true, {"undo appctl g", "forget appctl"}, Outcome::kResumedKept},
    };
    for (const Row& r : rows) {
        FakeDrivers d;
        d.choice = choiceFrom(r.driver, "");
        PauseWorker w(d);
        w.handle(pauseReq(pkg("g")));
        ASSERT_TRUE(w.held()) << r.name;
        d.calls.clear();
        const Outcome o = w.handle(req(Kind::kAbandon, r.exitKey, r.kept));
        EXPECT_EQ(r.calls, d.calls) << r.name;
        EXPECT_EQ(r.what, o.what) << r.name;
        EXPECT_EQ("g", o.target.pkg) << r.name;
        EXPECT_FALSE(w.held()) << r.name;
    }
}

TEST(OverlayPauseWorker, ResumeUndoesAndForgets) {
    FakeDrivers d;
    d.choice = choiceFrom("lifecycle", "");
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g")));
    d.calls.clear();
    const Outcome o = w.handle(req(Kind::kResume));
    EXPECT_EQ(Outcome::kResumed, o.what);
    EXPECT_EQ(Driver::kLifecycle, o.driver);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo lifecycle g", "forget lifecycle"}));   // no wait: nothing starts over it
    EXPECT_FALSE(w.rearmDue());
}

TEST(OverlayPauseWorker, RecoverReadsTheRecord) {
    FakeDrivers d;
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kRecovered, w.handle(req(Kind::kRecover)).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"recover"}));
}

// ---- nano-144's request rules (its RequestQueue's tests, W34-1) ----

TEST(OverlayPauseWorker, RepeatedRaisesDoNotDoubleSuspend) {
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("a.b")));
    d.calls.clear();
    EXPECT_EQ(Outcome::kNothing, w.handle(pauseReq(pkg("a.b"))).what);   // already held
    EXPECT_TRUE(d.calls.empty());
}

TEST(OverlayPauseWorker, AResumeOfARunningAppSendsNothing) {
    FakeDrivers d;
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kResume)).what);
    EXPECT_TRUE(d.calls.empty());
}

TEST(OverlayPauseWorker, ASuspendWithNoAnswerStillGetsItsResume) {
    // system_server did not answer the suspend in time: the call may still land, so the app counts as
    // held and the resume that dismissing the menu makes is sent, not dropped. A resume with no answer is
    // sent again until it has one. It may have run by the next raise, so that raise suspends the app
    // again: taken as still frozen, the game would run on under the menu.
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kUnknown;
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("a.b"))).what);
    EXPECT_TRUE(w.held());
    d.calls.clear();
    d.undos[Driver::kAppCtl] = Sent::kUnknown;
    Request resume = req(Kind::kResume);
    resume.madeNs = 20;   // sent again as made then: a suspend made since wins over it
    EXPECT_EQ(Outcome::kStillPaused, w.handle(resume).what);
    EXPECT_TRUE(w.held());                      // the next hide tries again
    EXPECT_FALSE(w.heldTarget(pkg("a.b")));     // but the overlay may ask for the suspend again
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("a.b"))).what);
    EXPECT_TRUE(w.heldTarget(pkg("a.b")));
    d.undos[Driver::kAppCtl] = Sent::kOk;
    EXPECT_EQ(Outcome::kResumed, w.handle(req(Kind::kResume)).what);
    EXPECT_FALSE(w.held());
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl a.b @20", "later appctl a.b @20", "choice a.b",
                                                 "engage appctl a.b", "undo appctl a.b", "forget appctl"}));
}

TEST(OverlayPauseWorker, AFailedSuspendLeavesItRunningAndAFailedResumeLeavesItFrozen) {
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kFailed;   // a definite refusal: the fallback (none) holds nothing
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kLeftRunning, w.handle(pauseReq(pkg("a.b"))).what);
    EXPECT_FALSE(w.held());
    d.calls.clear();
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kResume)).what);   // no resume follows
    EXPECT_TRUE(d.calls.empty());
    d.engages[Driver::kAppCtl] = Sent::kOk;   // the next raise tries again
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("a.b"))).what);
    d.undos[Driver::kAppCtl] = Sent::kFailed;
    EXPECT_EQ(Outcome::kStillPaused, w.handle(req(Kind::kResume)).what);
    EXPECT_TRUE(w.held());                    // and the next hide tries again
}

TEST(OverlayPauseWorker, CloseKillsFrozenWithoutAThawFirst) {
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("a.b")));
    d.calls.clear();
    EXPECT_EQ(Outcome::kClosed, w.handle(closeReq(pkg("a.b"))).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"close a.b", "forget appctl"}));
    EXPECT_FALSE(w.held());
    // The abandon(false) after the close finds nothing to thaw, and the hide nothing to resume.
    d.calls.clear();
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kAbandon)).what);
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kResume)).what);
    EXPECT_TRUE(d.calls.empty());
    // A new run of the same app is suspended again under the next raise.
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("a.b"))).what);
}

TEST(OverlayPauseWorker, ASuspendWithNoAnswerBeforeACloseDoesNotCount) {
    // nano-144: a suspend still on the wire when the app is closed does not count once it returns:
    // the close ends it, and the next run's suspend is sent as usual.
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kUnknown;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("a.b")));
    w.handle(closeReq(pkg("a.b")));
    EXPECT_FALSE(w.held());
    d.engages[Driver::kAppCtl] = Sent::kOk;
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("a.b"))).what);
}

TEST(OverlayPauseWorker, NoPackageIsNothingToPause) {
    FakeDrivers d;
    PauseWorker w(d);
    EXPECT_FALSE(Target().valid());
    EXPECT_EQ(Outcome::kNothing, w.handle(pauseReq(Target())).what);
    EXPECT_EQ(Outcome::kNothing, w.handle(pauseReq(Target(), kReasonMenu | kReasonClock)).what);
    EXPECT_FALSE(w.held());
    EXPECT_TRUE(d.calls.empty());
}

TEST(OverlayPauseWorker, ARaiseOverAnotherAppLetsTheEarlierHoldGo) {
    // A resume with no answer left a.b held; the next raise is over c.d: a.b's resume is tried once
    // more and forgotten, and c.d is suspended.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("a.b")));
    d.undos[Driver::kAppCtl] = Sent::kUnknown;
    w.handle(req(Kind::kResume));
    d.calls.clear();
    d.undos.clear();
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("c.d"))).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl a.b", "forget appctl", "choice c.d", "engage appctl c.d"}));
    EXPECT_EQ("c.d", w.target().pkg);
}

TEST(OverlayPauseWorker, LetRunThawsOnlyAFreeze) {
    // Before an action the app must run for: an appctl freeze is thawed and forgotten, so the hide
    // that follows sends nothing (nano-144's overlayEnsureAppRunning).
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g")));
    d.calls.clear();
    EXPECT_EQ(Outcome::kLetRun, w.handle(req(Kind::kLetRun)).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl g", "forget appctl"}));
    EXPECT_FALSE(w.held());
    d.calls.clear();
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kResume)).what);
    EXPECT_TRUE(d.calls.empty());
    // The other drivers leave the app able to act: nothing is undone, and the hold stays.
    FakeDrivers l;
    l.choice = choiceFrom("lifecycle", "");
    PauseWorker wl(l);
    wl.handle(pauseReq(pkg("g")));
    l.calls.clear();
    EXPECT_EQ(Outcome::kNothing, wl.handle(req(Kind::kLetRun)).what);
    EXPECT_TRUE(l.calls.empty());
    EXPECT_TRUE(wl.held());
}

// ---- the menu's hold and the clock's ----

TEST(OverlayPauseWorker, TheClockPausesThroughTheActivityNeverAFreeze) {
    // Freeze App Under Clock alone (nano-144's pspClockFreezeApp): the pause activity, not appctl.
    FakeDrivers d;
    d.choice = choiceFrom("appctl", "none");
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("g"), kReasonClock)).what);
    EXPECT_EQ(Driver::kLifecycle, w.clockDriver());
    EXPECT_EQ(Driver::kNone, w.menuDriver());
    EXPECT_TRUE(w.rearmDue());
    w.handle(req(Kind::kResume));
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage lifecycle g", "undo lifecycle g", "forget lifecycle"}));
}

TEST(OverlayPauseWorker, TheClockStandsAsideWhileTheMenuFreezesTheGame) {
    // The clock opened from the Quick Menu with Freeze App Under Clock: the app is frozen already and
    // cannot run onPause, so the activity is not started; the clock's close then undoes nothing.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g"), kReasonMenu));
    d.calls.clear();
    EXPECT_EQ(Outcome::kNothing, w.handle(pauseReq(pkg("g"), kReasonMenu | kReasonClock)).what);
    EXPECT_EQ(Outcome::kNothing, w.handle(pauseReq(pkg("g"), kReasonMenu)).what);   // the clock goes
    EXPECT_TRUE(d.calls.empty());
    EXPECT_EQ(Driver::kAppCtl, w.menuDriver());
    EXPECT_EQ(Driver::kNone, w.clockDriver());
}

TEST(OverlayPauseWorker, TheMenuOnTheClocksLayerFreezesTooAndTheClocksCloseFinishesItsActivity) {
    // nano-144: the standalone clock holds the game through the activity; the Quick Menu opened on its
    // layer during the retract freezes the app as well; the clock's close finishes the activity while
    // the app stays frozen; the menu's close thaws it.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g"), kReasonClock));
    w.handle(pauseReq(pkg("g"), kReasonClock | kReasonMenu));
    EXPECT_EQ(Driver::kLifecycle, w.clockDriver());
    EXPECT_EQ(Driver::kAppCtl, w.menuDriver());
    w.handle(pauseReq(pkg("g"), kReasonMenu));
    EXPECT_EQ(Driver::kNone, w.clockDriver());
    EXPECT_TRUE(w.held());
    w.handle(req(Kind::kResume));
    EXPECT_FALSE(w.held());
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage lifecycle g", "choice g", "engage appctl g",
                                                 "undo lifecycle g", "forget lifecycle", "undo appctl g", "forget appctl"}));
}

TEST(OverlayPauseWorker, TwoHoldsWithOneDriverShareOneEngagement) {
    // A profile that pauses the menu through the activity too: the clock's hold already started it,
    // so the menu's does not start it again, and it is finished only when the last hold goes.
    FakeDrivers d;
    d.choice = choiceFrom("lifecycle", "");
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g"), kReasonClock));
    w.handle(pauseReq(pkg("g"), kReasonClock | kReasonMenu));
    w.handle(pauseReq(pkg("g"), kReasonMenu));   // the clock goes: the menu still holds the activity
    EXPECT_EQ(Driver::kLifecycle, w.menuDriver());
    w.handle(req(Kind::kAbandon, true));
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage lifecycle g", "choice g", "undo lifecycle g",
                                                 "front g", "forget lifecycle"}));
    EXPECT_FALSE(w.held());
}

// ---- a menu hold let run ----

TEST(OverlayPauseWorker, AMenuHoldLetRunIsNotFrozenAgainWhenTheClockGoes) {
    // nano-144: overlayEnsureAppRunning forgot the suspend, so the clock's later close only finished
    // its own activity. The clock first (its activity), the menu on its layer (the freeze), letRun
    // (the thaw), the clock goes: its activity is finished, and the app is not frozen again.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g"), kReasonClock));
    w.handle(pauseReq(pkg("g"), kReasonMenu | kReasonClock));
    w.handle(req(Kind::kLetRun));
    d.calls.clear();
    w.handle(pauseReq(pkg("g"), kReasonMenu));
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo lifecycle g", "forget lifecycle"}));
    EXPECT_FALSE(w.held());
    // The menu first, the clock standing aside: after letRun nothing is engaged when the clock goes.
    FakeDrivers m;
    PauseWorker wm(m);
    wm.handle(pauseReq(pkg("g"), kReasonMenu));
    wm.handle(pauseReq(pkg("g"), kReasonMenu | kReasonClock));
    wm.handle(req(Kind::kLetRun));
    m.calls.clear();
    EXPECT_EQ(Outcome::kNothing, wm.handle(pauseReq(pkg("g"), kReasonMenu)).what);
    EXPECT_TRUE(m.calls.empty());
    EXPECT_FALSE(wm.held());
}

TEST(OverlayPauseWorker, TheClockAfterALetRunStartsItsActivityAndNeverAFreeze) {
    // nano-144: once overlayEnsureAppRunning had thawed the app, pspClockFreezeApp started the pause
    // activity. The menu's freeze, letRun, then the clock: the activity, not appctl.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g"), kReasonMenu));
    w.handle(req(Kind::kLetRun));
    d.calls.clear();
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("g"), kReasonMenu | kReasonClock)).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage lifecycle g"}));
    EXPECT_EQ(Driver::kNone, w.menuDriver());
    EXPECT_EQ(Driver::kLifecycle, w.clockDriver());
    // The menu's close finishes the activity, and the next raise freezes the app again.
    d.calls.clear();
    w.handle(req(Kind::kResume));
    w.handle(pauseReq(pkg("g"), kReasonMenu));
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo lifecycle g", "forget lifecycle", "choice g", "engage appctl g"}));
}

TEST(OverlayPauseWorker, ANewRaiseAfterALetRunFreezesAgain) {
    // The let-run ends with the hold (its resume, abandon or close), when the menu's reason goes, or
    // with a raise over another app.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g"), kReasonMenu));
    w.handle(req(Kind::kLetRun));
    w.handle(pauseReq(pkg("g"), kReasonClock));               // the menu's reason goes, the clock stays
    w.handle(pauseReq(pkg("g"), kReasonClock | kReasonMenu)); // the menu raised again on its layer
    EXPECT_EQ(Driver::kAppCtl, w.menuDriver());
    w.handle(req(Kind::kAbandon, true));
    d.calls.clear();
    w.handle(pauseReq(pkg("h"), kReasonMenu));
    w.handle(req(Kind::kLetRun));
    w.handle(pauseReq(pkg("g"), kReasonMenu));               // a raise over another app
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice h", "engage appctl h", "undo appctl h", "forget appctl",
                                                 "choice g", "engage appctl g"}));
}

TEST(OverlayPauseQueue, ALetRunHoldsPairIsNotSkipped) {
    // The clock's change and the menu's close queued together after a letRun: both run, so the resume
    // forgets the let-run and the next raise freezes the app again.
    FakeDrivers d;
    PauseQueue q;
    PauseWorker w(d);
    q.post(pauseReq(pkg("g")));
    q.post(req(Kind::kLetRun));
    drain(q, w);
    EXPECT_FALSE(w.held());
    EXPECT_TRUE(w.remembers());
    q.post(pauseReq(pkg("g"), kReasonMenu | kReasonClock));
    q.post(req(Kind::kResume));
    drain(q, w);
    EXPECT_FALSE(w.remembers());
    d.calls.clear();
    q.post(pauseReq(pkg("g")));
    drain(q, w);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage appctl g"}));
}

// ---- Dual Screen over a game: the menus are touch-only (nano-144 dualfocus48, owner decisions D1, R1, R2;
// ported from NanoSuspendPlan_test.cpp at W39-SYNC035B) ----

namespace {
const RaiseKind kAllKinds[] = {RaiseKind::QuickMenu, RaiseKind::Applications, RaiseKind::ButtonMap,
                               RaiseKind::PowerHold, RaiseKind::Keyboard, RaiseKind::Prompt, RaiseKind::Toast,
                               RaiseKind::ControlCenter, RaiseKind::Clock};
const FocusKind kAllFocus[] = {FocusKind::None, FocusKind::App, FocusKind::Game, FocusKind::NativeGame};
}  // namespace

TEST(DualFocus, ASingleScreenIsExactlyWhatItAlwaysWas) {
    // Every raise kind over every focus: the input is dropped, Nano reads the pad, and the user-summoned
    // raises hold what has focus (raiseKindHolds), as before this change.
    for (RaiseKind k : kAllKinds) {
        for (FocusKind f : kAllFocus) {
            const Treatment t = raiseTreatment(k, f, false);
            EXPECT_EQ(t.freeze, f != FocusKind::None && raiseKindHolds(k));
            EXPECT_TRUE(t.dropInput);
            EXPECT_TRUE(t.readPad);
        }
    }
}

TEST(DualFocus, OverAGameTheQuickMenuApplicationsAndPowerHoldAreTouchOnly) {
    for (RaiseKind k : {RaiseKind::QuickMenu, RaiseKind::Applications, RaiseKind::PowerHold}) {
        for (FocusKind f : {FocusKind::App, FocusKind::Game, FocusKind::NativeGame}) {
            const Treatment t = raiseTreatment(k, f, true);
            EXPECT_FALSE(t.freeze);      // R2: the overlay does not pause the game
            EXPECT_FALSE(t.dropInput);   // the game keeps the controller
            EXPECT_FALSE(t.readPad);     // Nano does not read the pad for the menu
        }
    }
}

TEST(DualFocus, TheControllerViewTheKeyboardAndPopUpsKeepTheirPadOverAGame) {
    // The controller view is the pad's own screen, the game's own text field is typed with the pad, and a
    // pop-up is answered with it: they are as on a single screen.
    for (RaiseKind k : {RaiseKind::Keyboard, RaiseKind::Prompt, RaiseKind::Toast,
                        RaiseKind::ControlCenter, RaiseKind::Clock}) {
        for (FocusKind f : kAllFocus) {
            const Treatment t = raiseTreatment(k, f, true);
            const Treatment single = raiseTreatment(k, f, false);
            EXPECT_EQ(t.freeze, single.freeze);
            EXPECT_EQ(t.dropInput, single.dropInput);
            EXPECT_EQ(t.readPad, single.readPad);
        }
    }
    // The map still takes the pad, but over a game in Dual Screen it does not pause it (R2).
    for (FocusKind f : kAllFocus) {
        const Treatment t = raiseTreatment(RaiseKind::ButtonMap, f, true);
        const Treatment single = raiseTreatment(RaiseKind::ButtonMap, f, false);
        EXPECT_FALSE(t.freeze);
        EXPECT_EQ(t.dropInput, single.dropInput);
        EXPECT_EQ(t.readPad, single.readPad);
    }
    EXPECT_TRUE(raiseTreatment(RaiseKind::ButtonMap, FocusKind::Game, false).freeze);   // a single screen is as before
    EXPECT_FALSE(raiseTreatment(RaiseKind::Keyboard, FocusKind::Game, true).freeze);   // the keyboard never did
}

TEST(DualFocus, APopUpTheGameDidNotAskForIsTouchOnlyOnTheSecondScreen) {
    // Owner, 2026-12-08: in Dual Screen over a game a pop-up goes to the second screen for touch and never
    // takes the controller, unless the game on the main screen asked for it (its own USB permission):
    // that one is as on a single screen (above). A single screen is unchanged either way.
    for (FocusKind f : kAllFocus) {
        if (f == FocusKind::None) continue;
        const Treatment t = raiseTreatment(RaiseKind::Prompt, f, true, false);
        EXPECT_FALSE(t.freeze);
        EXPECT_FALSE(t.dropInput);
        EXPECT_FALSE(t.readPad);
        const Treatment own = raiseTreatment(RaiseKind::Prompt, f, true, true);
        const Treatment single = raiseTreatment(RaiseKind::Prompt, f, false, false);
        EXPECT_EQ(own.dropInput, raiseTreatment(RaiseKind::Prompt, f, false).dropInput);
        EXPECT_EQ(own.readPad, raiseTreatment(RaiseKind::Prompt, f, false).readPad);
        EXPECT_TRUE(single.dropInput);
        EXPECT_TRUE(single.readPad);
    }
    // Only pop-ups: the keyboard and the controller view ignore it.
    EXPECT_TRUE(raiseTreatment(RaiseKind::Keyboard, FocusKind::Game, true, false).readPad);
    EXPECT_TRUE(raiseTreatment(RaiseKind::ButtonMap, FocusKind::Game, true, false).readPad);
    // At the home (nothing with focus) Nano reads the pad as before.
    EXPECT_TRUE(raiseTreatment(RaiseKind::Prompt, FocusKind::None, true, false).readPad);
}

TEST(DualFocus, OverThePhotoPickerTheMenusAreTouchOnlyAndNothingIsHeld) {
    // An app on the main screen opened Android's photo picker: the menu is on the second screen for touch,
    // the picker keeps the controller, and its process is never held, on one screen or two.
    android::nanofocus::FocusInputs in;
    in.fgPkg = "com.google.android.providers.media.module";
    const android::nanofocus::Focus f = android::nanofocus::resolve(in);
    for (RaiseKind k : {RaiseKind::QuickMenu, RaiseKind::Applications, RaiseKind::PowerHold}) {
        const Treatment dual = raiseTreatment(k, f.shownKind(), true);
        EXPECT_FALSE(dual.freeze);
        EXPECT_FALSE(dual.dropInput);
        EXPECT_FALSE(dual.readPad);
        const Treatment single = raiseTreatment(k, f.shownKind(), false);
        EXPECT_TRUE(single.dropInput);
        EXPECT_TRUE(single.readPad);
    }
    for (RaiseKind k : kAllKinds) EXPECT_FALSE(raiseHolds(true, false, k, f.kind));   // what the hold asks
}

TEST(DualFocus, DualScreenWithNoGameIsAsBefore) {
    // No app with focus: the menu is Nano's home (nothing to leave the pad to), so Nano reads the pad and
    // nothing freezes. Reaching the Quick Menu never depends on a touch alone (R1).
    for (RaiseKind k : kAllKinds) {
        const Treatment t = raiseTreatment(k, FocusKind::None, true);
        EXPECT_FALSE(t.freeze);
        EXPECT_TRUE(t.dropInput);
        EXPECT_TRUE(t.readPad);
    }
}

TEST(DualFocus, OnlyThePadIsIgnoredNotTheChordTheTouchOrTheKeysThatReachTheQuickMenuAndHome) {
    constexpr int EV_KEY_ = 1, EV_ABS_ = 3, EV_REL_ = 2;
    // The pad: face and shoulder buttons, Start, Select, thumbs, d-pad as keys, buttons or a hat, sticks.
    for (int code : {0x130, 0x131, 0x133, 0x134, 0x136, 0x137, 0x13a, 0x13b, 0x13d, 0x13e, 0x220, 0x223, 0x2c0, 0x2e7,
                     103, 105, 106, 108, 28})
        EXPECT_TRUE(isPadEvent(EV_KEY_, code)) << code;
    for (int code : {0, 1, 2, 3, 4, 5, 9, 10, 0x10, 0x11}) EXPECT_TRUE(isPadEvent(EV_ABS_, code)) << code;
    // The Anbernic or Home function button (BTN_MODE, F10), Back, Power, Volume: the chord to the Quick Menu
    // and to Home, and the system keys.
    for (int code : {0x13c, 68 /*KEY_F10*/, 158 /*KEY_BACK*/, 116 /*KEY_POWER*/, 114, 115, 30 /*KEY_A*/, 0x14a /*BTN_TOUCH*/,
                     0x110 /*BTN_LEFT*/, 0x111})
        EXPECT_FALSE(isPadEvent(EV_KEY_, code)) << code;
    // The touchscreen's axes, a mouse and a sync are never the pad.
    for (int code : {0x2f /*ABS_MT_SLOT*/, 0x35, 0x36, 0x39}) EXPECT_FALSE(isPadEvent(EV_ABS_, code)) << code;
    EXPECT_FALSE(isPadEvent(EV_REL_, 0));
    EXPECT_FALSE(isPadEvent(0, 0));
}

// ---- The monitor as the second screen, with no mouse (swaproles49) ----

TEST(SecondPad, TheMenuIsOnTheMonitorWithTheControllerAndTheGameKeepsRunning) {
    for (RaiseKind k : {RaiseKind::QuickMenu, RaiseKind::Applications, RaiseKind::PowerHold}) {
        for (FocusKind f : {FocusKind::App, FocusKind::Game, FocusKind::NativeGame}) {
            const Treatment t = raiseTreatment(k, f, false, true, true);
            EXPECT_FALSE(t.freeze);      // the game is never paused in Dual Screen (R2)
            EXPECT_TRUE(t.dropInput);    // the game does not read the controller meanwhile
            EXPECT_TRUE(t.readPad);      // Nano does: nothing else could operate the menu (R1)
        }
    }
    // The controller view over a game still does not pause it.
    EXPECT_FALSE(raiseTreatment(RaiseKind::ButtonMap, FocusKind::Game, false, true, true).freeze);
}

TEST(SecondPad, EverythingElseIsAsBefore) {
    // A raise without the flag is what it always was, for every kind and focus.
    for (RaiseKind k : kAllKinds)
        for (FocusKind f : kAllFocus)
            for (bool dual : {false, true}) {
                const Treatment a = raiseTreatment(k, f, dual);
                const Treatment b = raiseTreatment(k, f, dual, true, false);
                EXPECT_EQ(a.freeze, b.freeze);
                EXPECT_EQ(a.dropInput, b.dropInput);
                EXPECT_EQ(a.readPad, b.readPad);
            }
    // With no game (no focus) the home is Nano's: nothing freezes either way.
    EXPECT_FALSE(raiseTreatment(RaiseKind::QuickMenu, FocusKind::None, false, true, true).freeze);
    // A keyboard or a pop-up alone keeps what it had: not the second-pad menu.
    EXPECT_EQ(raiseTreatment(RaiseKind::Keyboard, FocusKind::Game, false).freeze,
              raiseTreatment(RaiseKind::Keyboard, FocusKind::Game, false, true, true).freeze);
}

// ---- Suspend retry (pause53, CU-SYNC54): NOT_FROZEN is a retry for a suspend only ----

TEST(SuspendRetry, NotFrozenIsARetryForASuspendOnly) {
    EXPECT_EQ(Sent::kRetry, sentOutcome(AppCtlOp::kSuspend, status::kNotFrozen));
    EXPECT_EQ(Sent::kFailed, sentOutcome(AppCtlOp::kResume, status::kNotFrozen));
    EXPECT_EQ(Sent::kFailed, sentOutcome(AppCtlOp::kTerminate, status::kNotFrozen));
    EXPECT_EQ(Sent::kOk, sentOutcome(AppCtlOp::kSuspend, status::kOk));
    EXPECT_EQ(Sent::kUnknown, sentOutcome(AppCtlOp::kSuspend, status::kTimedOut));
    EXPECT_EQ(200, suspendRetryDelayMs(0));
    EXPECT_EQ(400, suspendRetryDelayMs(1));
    EXPECT_EQ(800, suspendRetryDelayMs(2));
    EXPECT_EQ(-1, suspendRetryDelayMs(3));
}

TEST(SuspendRetry, TheOverlayAsksAgainOnlyWhenTheFirstSuspendDidNotTake) {
    EXPECT_TRUE(needsSuspend(false, false));
    EXPECT_TRUE(needsSuspend(true, false));    // asked, but nothing is suspended: ask again
    EXPECT_FALSE(needsSuspend(true, true));    // suspended (or a retry is coming): no duplicate
}

TEST(SuspendRetry, CloseKeyNamesForTheLogs) {
    EXPECT_STREQ("Back", closeKeyName(158));
    EXPECT_STREQ("L2", closeKeyName(0x138));
    EXPECT_STREQ("other", closeKeyName(9999));
}

// The service's answers by number, as they come over binder (tests/unit/test_nano_app_control.py holds the
// names to system_server's): what each one makes of a suspend, a resume and a close.
TEST(SuspendRetry, EveryAnswerOfTheServiceEndsEachRequestAsItShould) {
    struct Row {
        int status;
        Sent suspend, resume, terminate;
    };
    const Row rows[] = {
        {0, Sent::kOk, Sent::kOk, Sent::kOk},
        {1, Sent::kOk, Sent::kFailed, Sent::kFailed},         // partly frozen: held; partly thawed: not let go
        {2, Sent::kFailed, Sent::kFailed, Sent::kFailed},     // unsupported
        {3, Sent::kFailed, Sent::kFailed, Sent::kFailed},     // refused
        {4, Sent::kNoNeed, Sent::kOk, Sent::kOk},             // not running
        {5, Sent::kFailed, Sent::kFailed, Sent::kFailed},     // denied
        {6, Sent::kNoNeed, Sent::kOk, Sent::kFailed},         // a later request won: nothing left to do
        {7, Sent::kRetry, Sent::kFailed, Sent::kFailed},      // nothing frozen, binder busy
        {-1, Sent::kFailed, Sent::kFailed, Sent::kFailed},    // no service
        {-2, Sent::kUnknown, Sent::kUnknown, Sent::kUnknown}, // no answer in time: it may still land
        {-3, Sent::kUnknown, Sent::kUnknown, Sent::kUnknown}, // the call failed on the way
    };
    for (const Row& r : rows) {
        EXPECT_EQ(r.suspend, sentOutcome(AppCtlOp::kSuspend, r.status)) << r.status;
        EXPECT_EQ(r.resume, sentOutcome(AppCtlOp::kResume, r.status)) << r.status;
        EXPECT_EQ(r.terminate, sentOutcome(AppCtlOp::kTerminate, r.status)) << r.status;
    }
}

// ---- a close of another game, and what lets a scheduled suspend go ----

TEST(OverlayPauseQueue, ACloseOfAnotherGameTakesNothingFromTheRest) {
    // A main screen change's resume of g still waits when Close App closes the app in front of it: g runs
    // again. Dropped with the close, it stayed frozen with nothing left to wake it.
    Request named = req(Kind::kResume);
    named.target = pkg("g");
    for (const Request& r : {named, req(Kind::kResume), req(Kind::kLetRun)}) {
        FakeDrivers d;
        PauseWorker w(d);
        PauseQueue q;
        q.post(pauseReq(pkg("g")));
        drain(q, w);
        d.calls.clear();
        q.post(r);
        q.post(closeReq(pkg("other")));
        drain(q, w);
        EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl g", "forget appctl", "close other"}));
        EXPECT_FALSE(w.held());
    }
    // And a pause of g is still made: dropped, g ran on under its menu.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("g")));
    q.post(closeReq(pkg("other")));
    drain(q, w);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage appctl g", "close other"}));
    EXPECT_TRUE(w.heldTarget(pkg("g")));
}

namespace {
// Each request that may meet a scheduled suspend of g, and whether it cancels it.
struct Canceller {
    const char* name;
    Request request;
    bool cancels;
};
std::vector<Canceller> cancellers() {
    Request resumeOther = req(Kind::kResume);
    resumeOther.target = pkg("other");
    return {
        {"resume", req(Kind::kResume), true},
        {"abandon, exit key", req(Kind::kAbandon, true), true},   // g reads its exit key: never frozen now
        {"let run", req(Kind::kLetRun), true},                    // g saves
        {"close", closeReq(pkg("g")), true},
        {"pause of another game", pauseReq(pkg("other")), true},
        {"resume of another game", resumeOther, false},
        {"close of another game", closeReq(pkg("other")), false},
        {"wait", req(Kind::kWait), false},
    };
}
}  // namespace

TEST(OverlayPauseQueue, WhatLetsTheGameGoCancelsItsScheduledSuspend) {
    for (const Canceller& c : cancellers()) {
        FakeDrivers d;
        d.engages[Driver::kAppCtl] = Sent::kRetry;
        PauseWorker w(d);
        PauseQueue q;
        const uint64_t pause = q.post(pauseReq(pkg("g")));
        const PauseQueue::Next n = q.take(w.remembers(), 0);
        const Outcome o = w.handle(n.request);
        ASSERT_TRUE(q.scheduleRetry(n, o.retryRequest, 200)) << c.name;
        q.post(c.request);
        EXPECT_EQ(c.cancels, q.done(pause)) << c.name;
        EXPECT_EQ(!c.cancels, q.retryTarget() == pkg("g")) << c.name;
    }
}

TEST(OverlayPauseQueue, ASuspendIsNotScheduledAgainOnceTheGameIsLetGo) {
    // The menu closes while the worker is still trying to freeze the game: the try comes back with
    // nothing frozen and is not scheduled behind the resume, or the game would freeze after its menu.
    for (const Canceller& c : cancellers()) {
        FakeDrivers d;
        d.engages[Driver::kAppCtl] = Sent::kRetry;
        PauseWorker w(d);
        PauseQueue q;
        const uint64_t pause = q.post(pauseReq(pkg("g")));
        const PauseQueue::Next n = q.take(w.remembers(), 0);
        q.post(c.request);   // while the worker is in handle()
        const Outcome o = w.handle(n.request);
        EXPECT_EQ(!c.cancels, q.scheduleRetry(n, o.retryRequest, 200)) << c.name;
        EXPECT_EQ(c.cancels, q.done(pause)) << c.name;
        if (!c.cancels) continue;
        d.engages.clear();
        d.calls.clear();
        drain(q, w);
        EXPECT_EQ(0, std::count(d.calls.begin(), d.calls.end(), "engage appctl g")) << c.name;
        EXPECT_FALSE(w.heldTarget(pkg("g"))) << c.name;
    }
}

// ---- an undo that failed or had no answer ----

TEST(OverlayPauseWorker, ARaiseAfterAFailedResumeKeepsTheOldHoldWhenTheSuspendIsRefused) {
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g")));
    d.undos[Driver::kAppCtl] = Sent::kFailed;
    w.handle(req(Kind::kResume));
    d.engages[Driver::kAppCtl] = Sent::kFailed;
    EXPECT_EQ(Outcome::kLeftRunning, w.handle(pauseReq(pkg("g"))).what);
    EXPECT_TRUE(w.held());   // it may still be frozen by the first: this raise's hide resumes it
    d.undos.clear();
    EXPECT_EQ(Outcome::kResumed, w.handle(req(Kind::kResume)).what);
    EXPECT_FALSE(w.held());
}

TEST(OverlayPauseWorker, AKeptGameWhoseResumeHadNoAnswerIsNotForgotten) {
    // Keep Running in Background under a launch from the overlay: forgotten, it stayed frozen behind the
    // next app. The resume is sent again, and the next raise tries once more.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g")));
    d.undos[Driver::kAppCtl] = Sent::kUnknown;
    d.calls.clear();
    EXPECT_EQ(Outcome::kStillPaused, w.handle(req(Kind::kAbandon, false, true)).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl g", "later appctl g"}));
    EXPECT_TRUE(w.held());
    d.undos.clear();
    d.calls.clear();
    w.handle(pauseReq(pkg("next")));
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl g", "forget appctl", "choice next", "engage appctl next"}));
}

TEST(OverlayPauseWorker, AThawBeforeTheExitKeyWithNoAnswerIsSentAgain) {
    // The game is asked to save and quit: it can only once it is thawed. The hold ends with it.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g")));
    d.undos[Driver::kAppCtl] = Sent::kUnknown;
    d.calls.clear();
    EXPECT_EQ(Outcome::kLeftForClose, w.handle(req(Kind::kAbandon, true)).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl g", "later appctl g", "forget appctl"}));
    EXPECT_FALSE(w.held());
}

TEST(OverlayPauseWorker, ALetRunWithNoAnswerIsNotFrozenAgainByTheClock) {
    // The thaw may land while the game saves: a change of the clock's reason does not freeze it again.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g")));
    d.undos[Driver::kAppCtl] = Sent::kUnknown;
    EXPECT_EQ(Outcome::kStillPaused, w.handle(req(Kind::kLetRun)).what);
    d.calls.clear();
    w.handle(pauseReq(pkg("g"), kReasonMenu | kReasonClock));
    w.handle(pauseReq(pkg("g"), kReasonMenu));
    EXPECT_TRUE(d.calls.empty());
    // The menu's close still resumes it.
    d.undos.clear();
    EXPECT_EQ(Outcome::kResumed, w.handle(req(Kind::kResume)).what);
    EXPECT_FALSE(w.held());
}

// ---- a close ends every hold on the game ----

TEST(OverlayPauseWorker, ACloseEndsTheClocksHoldToo) {
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g"), kReasonClock));
    w.handle(pauseReq(pkg("g"), kReasonClock | kReasonMenu));
    d.calls.clear();
    w.handle(closeReq(pkg("other")));   // another game's: g's holds stand
    EXPECT_EQ(d.calls, (std::vector<std::string>{"close other"}));
    EXPECT_TRUE(w.rearmDue());
    d.calls.clear();
    w.handle(closeReq(pkg("g")));
    EXPECT_EQ(d.calls, (std::vector<std::string>{"close g", "forget appctl", "gone g", "undo lifecycle g",
                                                 "forget lifecycle"}));
    EXPECT_FALSE(w.held());
}

TEST(OverlayPauseQueue, ACloseThatTakesOverAResumeLeavesNoPauseActivityBehind) {
    // The clock has let the game go and its resume still waits when the game is closed. The overlay holds
    // nothing any more, so no abandon follows the close: the close itself ends the pause activity, which
    // was started again every 30 s for a game that was gone.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("g"), kReasonClock));
    drain(q, w);
    d.calls.clear();
    q.post(req(Kind::kResume));
    q.post(closeReq(pkg("g")));
    drain(q, w);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"close g", "gone g", "undo lifecycle g", "forget lifecycle"}));
    EXPECT_FALSE(w.rearmDue());
}

// ---- the driver, its fallback and the clock when a suspend does not take at once ----

TEST(OverlayPauseWorker, OnlyADefiniteNoTurnsToTheFallback) {
    // No answer: the freeze may still land, and the pause activity in front of a frozen app would only
    // queue behind it. Busy: tried again, with the clock standing aside meanwhile.
    for (Sent answer : {Sent::kUnknown, Sent::kRetry}) {
        FakeDrivers d;
        d.choice = choiceFrom("appctl", "lifecycle");
        d.engages[Driver::kAppCtl] = answer;
        PauseWorker w(d);
        Request r = pauseReq(pkg("g"), kReasonMenu | kReasonClock);
        r.madeNs = 10;
        const Outcome o = w.handle(r);
        EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage appctl g @10"}));
        EXPECT_EQ(answer == Sent::kRetry, o.retry);
        if (o.retry) {
            EXPECT_EQ(10, o.retryRequest.madeNs);   // as first made: a resume made since wins
        }
    }
}

TEST(OverlayPauseWorker, AFallbackThatIsBusyIsTriedAgain) {
    FakeDrivers d;
    d.choice = choiceFrom("retroarch_cmd", "appctl");
    d.engages[Driver::kRetroArchCmd] = Sent::kFailed;   // its port is off
    d.engages[Driver::kAppCtl] = Sent::kRetry;
    PauseWorker w(d);
    const Outcome o = w.handle(pauseReq(pkg("com.retroarch")));
    ASSERT_TRUE(o.retry);
    EXPECT_FALSE(w.held());
    d.engages[Driver::kAppCtl] = Sent::kOk;
    EXPECT_EQ(Outcome::kPaused, w.handle(o.retryRequest).what);
    EXPECT_EQ(Driver::kAppCtl, w.menuDriver());
}

// ---- the mouse under a touch-only raise ----

TEST(DualFocus, OnlyAMenuOrKeyboardTheUserOpenedTakesTheMouse) {
    for (RaiseKind k : {RaiseKind::QuickMenu, RaiseKind::Applications, RaiseKind::ButtonMap, RaiseKind::PowerHold,
                        RaiseKind::Keyboard, RaiseKind::ControlCenter})
        EXPECT_TRUE(raiseTakesMouse(k)) << static_cast<int>(k);
    // What comes by itself leaves a game played with a mouse its mouse.
    for (RaiseKind k : {RaiseKind::Prompt, RaiseKind::Toast, RaiseKind::Clock})
        EXPECT_FALSE(raiseTakesMouse(k)) << static_cast<int>(k);
}

// ---- PR 160: the header's review ----

TEST(OverlayPauseQueue, AWaitBehindARetryWaitsThoughAnotherGamesResumeComesAfterIt) {
    // The screens are about to swap back under g (waitSent) while g's suspend waits to be tried again, and
    // the menu over another app closes meanwhile: that resume runs, but the wait still ends only once g has
    // been tried again, or the screens changed under a running game.
    Request resumeOther = req(Kind::kResume);
    resumeOther.target = pkg("other");
    FakeDrivers d;
    d.engages[Driver::kAppCtl] = Sent::kRetry;
    PauseWorker w(d);
    PauseQueue q;
    q.post(pauseReq(pkg("g")));
    PauseQueue::Next n = q.take(w.remembers(), 0);
    const Outcome o = w.handle(n.request);
    ASSERT_TRUE(q.scheduleRetry(n, o.retryRequest, 200));
    const uint64_t wait = q.post(req(Kind::kWait));
    const uint64_t resume = q.post(resumeOther);
    EXPECT_EQ(0, q.nextDueMs(0));
    n = q.take(w.remembers(), 0);
    EXPECT_EQ(Kind::kResume, n.request.kind);
    w.handle(n.request);
    q.finish(n);
    EXPECT_TRUE(q.done(resume));
    EXPECT_FALSE(q.done(wait));
    EXPECT_EQ(200, q.nextDueMs(0));   // and now only the retry is next
    d.engages.clear();
    n = q.take(w.remembers(), 200);
    EXPECT_EQ(Outcome::kPaused, w.handle(n.request).what);
    q.finish(n);
    n = q.take(w.remembers(), 200);
    EXPECT_EQ(Kind::kWait, n.request.kind);
    q.finish(n);
    EXPECT_TRUE(q.done(wait));
}

TEST(OverlayPauseWorker, ARaiseOverAnotherAppSendsAnUnansweredResumeAgain) {
    // The earlier game is not in any hold after this: its resume must still arrive.
    FakeDrivers d;
    PauseWorker w(d);
    w.handle(pauseReq(pkg("a.b")));
    d.undos[Driver::kAppCtl] = Sent::kUnknown;
    d.calls.clear();
    EXPECT_EQ(Outcome::kPaused, w.handle(pauseReq(pkg("c.d"))).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo appctl a.b", "later appctl a.b", "forget appctl", "choice c.d",
                                                 "engage appctl c.d"}));
}

TEST(OverlayPauseWorker, AnAppThatEndedOrWasLetRunIsNotHandedToTheFallback) {
    // The game ended as the menu rose, or nano-rescue let it run: the profile's fallback would put the pause
    // activity in front of whatever is there now.
    for (int answer : {status::kNotRunning, status::kSuperseded}) {
        FakeDrivers d;
        d.choice = choiceFrom("appctl", "lifecycle");
        d.engages[Driver::kAppCtl] = sentOutcome(AppCtlOp::kSuspend, answer);
        PauseWorker w(d);
        EXPECT_EQ(Outcome::kLeftRunning, w.handle(pauseReq(pkg("g"))).what) << answer;
        EXPECT_EQ(d.calls, (std::vector<std::string>{"choice g", "engage appctl g"})) << answer;
        EXPECT_FALSE(w.held()) << answer;
    }
}

TEST(OverlayPauseWorker, LetRunContinuesAStoppedGame) {
    // sigstop: a stopped game can lay itself out for a turn or save no more than a frozen one.
    FakeDrivers d;
    d.choice = choiceFrom("sigstop", "");
    PauseWorker w(d);
    w.handle(pauseReq(pkg("g")));
    d.calls.clear();
    EXPECT_EQ(Outcome::kLetRun, w.handle(req(Kind::kLetRun)).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo sigstop g", "forget sigstop"}));
    EXPECT_FALSE(w.held());
}

// ---- Close Game, and the next game of the same app ----

// Dual Screen with an app on the second screen: RetroArch is quit to Nano's launcher, and the once a second
// look that takes the pad back for the menu comes before RetroArch has read its Esc.
TEST(EscGate, StaysOpenUntilTheGameHasSaved) {
    std::vector<bool> written;
    EscGate g([&written](bool shut) { written.push_back(shut); });
    EXPECT_TRUE(g.take());   // no close under way: Nano has the pad
    g.open();
    EXPECT_FALSE(g.take());
    EXPECT_EQ(written, (std::vector<bool>{true, false}));   // the gate is still open for the Esc sent again
    g.close(true);
    EXPECT_EQ(written, (std::vector<bool>{true, false, true}));
    EXPECT_TRUE(g.take());
}

// The next game is started while the first still saves: the quit's wait and the launch's are for the same game.
TEST(EscGate, AQuitThatEndsFirstLeavesItOpenForTheLaunchsWait) {
    std::vector<bool> written;
    EscGate g([&written](bool shut) { written.push_back(shut); });
    g.open();
    g.open();
    g.close(true);
    EXPECT_FALSE(g.take());
    g.close(false);
    EXPECT_EQ(written, (std::vector<bool>{false, false}));   // nothing shut it: the new game has its input
}

// RetroArch is quit to the launcher, and a move of its files to the microSD card starts while it still saves.
// Whichever wait ends last, the launcher has the pad.
TEST(EscGate, AQuitThatEndsBeforeAFileMoveLeavesThePadWithTheLauncher) {
    std::vector<bool> written;
    EscGate g([&written](bool shut) { written.push_back(shut); });
    g.open();
    g.open();
    g.close(true);
    EXPECT_EQ(written, (std::vector<bool>{false, false}));   // the move still waits for the save
    g.close(true);
    EXPECT_EQ(written, (std::vector<bool>{false, false, true}));
}

TEST(ClosesUnderWay, TheNextGameOfTheSameAppWaitsForTheClose) {
    ClosesUnderWay c;
    EXPECT_TRUE(c.waitEnded("com.retroarch", 0));   // nothing closes: no launch is held up
    c.begin("com.retroarch");
    EXPECT_FALSE(c.waitEnded("com.retroarch", 0));
    EXPECT_TRUE(c.waitEnded("org.ppsspp.ppsspp", 0));   // another app starts at once
    std::thread closer([&c] { c.end("com.retroarch"); });
    EXPECT_TRUE(c.waitEnded("com.retroarch", 60000));
    closer.join();
    EXPECT_TRUE(c.waitEnded("com.retroarch", 0));
}

TEST(ClosesUnderWay, EachCloseOfTheAppCounts) {
    // Closed, started again and closed again while the first close still waits for system_server.
    ClosesUnderWay c;
    c.begin("com.retroarch");
    c.begin("com.retroarch");
    c.end("com.retroarch");
    EXPECT_FALSE(c.waitEnded("com.retroarch", 0));
    c.end("com.retroarch");
    EXPECT_TRUE(c.waitEnded("com.retroarch", 0));
}
