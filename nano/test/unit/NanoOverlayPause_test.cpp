// The game's pause under the overlays (NanoOverlayPause.h): when Nano pauses and resumes it, which
// raises hold it, which call each exit makes, and Android's drivers: the profile lookup, the respawn
// record, and the worker's queue and state that platform/firmware/GamePause.cpp runs (OA-73: this
// is the part of the firmware's pause that needs no device). RetroArch's command-port rules are
// tested with their one copy, NanoRetroArchCmd_test.cpp.

#include <gtest/gtest.h>

#include <map>
#include <string>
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
    Hold h;
    EXPECT_EQ(Op::kPause, h.add(kReasonClock));
    EXPECT_EQ(Op::kNone, h.add(kReasonMenu));
    EXPECT_EQ(Op::kNone, h.remove(kReasonClock));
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

TEST(OverlayPause, WhichRaisesHold) {
    EXPECT_TRUE(raiseHolds(true, false, true, false));     // over a game, the setting on (default)
    EXPECT_FALSE(raiseHolds(false, false, true, false));   // the setting off: the game runs, as before
    EXPECT_FALSE(raiseHolds(true, true, true, false));     // the launcher's wallpaper: no game behind
    EXPECT_FALSE(raiseHolds(true, false, false, false));   // no package known: nothing to pause
    EXPECT_FALSE(raiseHolds(true, false, true, true));     // the PSP clock's raise: its own setting
    static_assert(kSettingDefault, "OA-69 Q4: the game pauses by default");
}

// ---- Android's drivers ----

TEST(OverlayPauseDriver, NamesRoundTrip) {
    for (Driver d : {Driver::kLifecycle, Driver::kRetroArchCmd, Driver::kSigStop, Driver::kNone})
        EXPECT_EQ(d, driverFromName(driverName(d), Driver::kNone)) << driverName(d);
    EXPECT_EQ(Driver::kLifecycle, driverFromName("", Driver::kLifecycle));
    EXPECT_EQ(Driver::kNone, driverFromName("freeze", Driver::kNone));   // an unknown name
    EXPECT_EQ(Driver::kNone, driverFromName("Lifecycle", Driver::kNone)); // names are exact
}

TEST(OverlayPauseDriver, AProfileWithoutPauseIsLifecycleThenNone) {
    const Choice c = choiceFrom("", "");
    EXPECT_EQ(Driver::kLifecycle, c.first);
    EXPECT_EQ(Driver::kNone, c.fallback);
}

TEST(OverlayPauseDriver, RetroArchFallsBackToLifecycle) {
    const Choice c = choiceFrom("retroarch_cmd", "lifecycle");
    EXPECT_EQ(Driver::kRetroArchCmd, c.first);
    EXPECT_EQ(Driver::kLifecycle, c.fallback);
}

TEST(OverlayPauseDriver, ASameOrUnknownFallbackIsNone) {
    EXPECT_EQ(Driver::kNone, choiceFrom("lifecycle", "lifecycle").fallback);
    EXPECT_EQ(Driver::kNone, choiceFrom("sigstop", "bogus").fallback);
    EXPECT_EQ(Driver::kLifecycle, choiceFrom("bogus", "").first);   // an unknown driver: the default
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
}

TEST(OverlayPauseDriver, AGameKeptRunningIsResumedNotAbandoned) {
    // Keep Running in Background or a foreground service, with another app launched over it
    // (overlayCloseRunningApp, GamePause::resumeKept): the game stays, so every driver's pause is
    // undone as a menu close undoes it. RetroArch gets its PAUSE_TOGGLE back rather than being left
    // paused in the background with no record of Nano's pause.
    EXPECT_EQ(Undo::kResume, abandonUndo(Driver::kRetroArchCmd, false, true));
    EXPECT_EQ(Undo::kResume, abandonUndo(Driver::kLifecycle, false, true));
    EXPECT_EQ(Undo::kResume, abandonUndo(Driver::kSigStop, false, true));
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
        // Close Current App over RetroArch or DraStic, overlay-home or not: the Esc goes through first.
        {"Close Game, a game", true, false, true, false, Release::kAbandonExitKey},
        // A power-off and the microSD move's RetroArch stop: the same.
        {"power-off", true, false, true, false, Release::kAbandonExitKey},
        // A launch over a game: the Esc first, then the next app once the game is gone.
        {"launch over a game", true, false, true, true, Release::kAbandonExitKey},
        // A plain app force-stopped (Close Current App, Kill All, a launch over it): cleared after.
        {"force-stopped", true, false, false, false, Release::kAbandonAfterGone},
        {"launch over an app", true, false, false, true, Release::kAbandonAfterGone},
        // Keep Running in Background or a foreground service, quit to the launcher: a plain resume.
        {"kept, quit to home", true, true, false, false, Release::kResume},
        // The same app with another launched over it (or drastic-nano): resumed and waited for.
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

// mods/hotkeys' shape: RetroArch's profile, a prefix entry, a profile with no "pause", fallback.json.
std::vector<ProfilePause> shippedProfiles() {
    return {
        profile({"com.retroarch", "com.retroarch.aarch64"}, "retroarch_cmd", "lifecycle"),
        profile({"org.ppsspp.*"}, "sigstop", ""),
        profile({"com.dsemu.drastic"}, "", ""),
        profile({"*"}, "lifecycle", "none"),
    };
}

}  // namespace

TEST(OverlayPauseProfiles, AnExactEntryPicksItsProfile) {
    const Choice c = choiceForPackage(shippedProfiles(), "com.retroarch.aarch64");
    EXPECT_EQ(Driver::kRetroArchCmd, c.first);
    EXPECT_EQ(Driver::kLifecycle, c.fallback);
}

TEST(OverlayPauseProfiles, APrefixEntryMatchesWhatStartsWithIt) {
    EXPECT_EQ(Driver::kSigStop, choiceForPackage(shippedProfiles(), "org.ppsspp.ppssppgold").first);
    // Not a prefix of the entry's own text: the "*" profile.
    EXPECT_EQ(Driver::kLifecycle, choiceForPackage(shippedProfiles(), "org.ppssp").first);
    // An exact entry is not a prefix: com.retroarch does not cover com.retroarch.ra32.
    EXPECT_EQ(Driver::kLifecycle, choiceForPackage(shippedProfiles(), "com.retroarch.ra32").first);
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
    const Choice drastic = choiceForPackage(ps, "com.dsemu.drastic");
    EXPECT_EQ(Driver::kLifecycle, drastic.first);   // its own profile wins over "*", with the default
    EXPECT_EQ(Driver::kNone, drastic.fallback);
    const Choice none = choiceForPackage({}, "com.example.game");
    EXPECT_EQ(Driver::kLifecycle, none.first);
    EXPECT_EQ(Driver::kNone, none.fallback);
}

// ---- Android: the respawn record ----

TEST(OverlayPauseRecord, RoundTrips) {
    for (Driver d : {Driver::kLifecycle, Driver::kRetroArchCmd, Driver::kSigStop, Driver::kNone}) {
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

    // sigstop (the frozen marker's) and none: nothing here.
    EXPECT_EQ(Recovery::kNothing, recoverAction(rec(Driver::kSigStop, false), running, status));
    EXPECT_EQ(Recovery::kNothing, recoverAction(rec(Driver::kNone, false), running, status));
}

// ---- Android: the worker's queue and its state ----

namespace {

Request req(Kind kind, const std::string& pkg = std::string(), bool exitKey = false, bool kept = false) {
    Request r;
    r.kind = kind;
    r.package = pkg;
    r.exitKey = exitKey;
    r.keptRunning = kept;
    return r;
}

// The firmware's drivers, recorded: each call as a line, and engage's answer per driver.
class FakeDrivers : public Drivers {
 public:
    Choice choice;
    std::map<Driver, bool> engages;   // a driver not listed takes hold
    std::vector<std::string> calls;

    Choice choiceFor(const std::string& pkg) override {
        calls.push_back("choice " + pkg);
        return choice;
    }
    bool engage(Driver d, const std::string& pkg) override {
        calls.push_back(std::string("engage ") + driverName(d) + " " + pkg);
        auto it = engages.find(d);
        return it == engages.end() || it->second;
    }
    void undo(Driver d) override { calls.push_back(std::string("undo ") + driverName(d)); }
    void waitInFront(const std::string& pkg) override { calls.push_back("front " + pkg); }
    void waitGone(const std::string& pkg) override { calls.push_back("gone " + pkg); }
    void forget() override { calls.push_back("forget"); }
    void recoverRecord() override { calls.push_back("recover"); }
};

// The firmware's run loop without its thread: what GamePause.cpp's run() does under its mutex.
void drain(PauseQueue& q, PauseWorker& w) {
    while (!q.empty()) {
        const PauseQueue::Next n = q.take(w.held());
        if (n.run) w.handle(n.request);
        q.finish(n);
    }
}

}  // namespace

TEST(OverlayPauseQueue, APauseWithItsResumeBehindItRunsNeither) {
    // The menu opened and closed before the worker reached the pause.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(req(Kind::kPause, "com.game"));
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
    q.post(req(Kind::kPause, "com.game"));
    q.post(req(Kind::kResume));
    q.post(req(Kind::kPause, "com.game"));
    drain(q, w);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice com.game", "engage lifecycle com.game"}));
    EXPECT_TRUE(w.held());
}

TEST(OverlayPauseQueue, WhileHeldAPairIsNotSkipped) {
    // The clock's pause holds the game; a second raise's pause-then-resume reaches the worker. The
    // pause does nothing (already held) and the resume undoes the hold, as the Hold asked.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(req(Kind::kPause, "com.game"));
    drain(q, w);
    d.calls.clear();
    q.post(req(Kind::kPause, "com.game"));
    q.post(req(Kind::kResume));
    drain(q, w);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo lifecycle", "forget"}));
    EXPECT_FALSE(w.held());
}

TEST(OverlayPauseQueue, AnAbandonTicketIsDoneOnlyOnceItRan) {
    // postAndWait waits on the abandon's ticket: a skipped pair ahead of it settles two tickets, and
    // the abandon's own is reached only by its own step.
    FakeDrivers d;
    PauseWorker w(d);
    PauseQueue q;
    q.post(req(Kind::kPause, "com.game"));
    q.post(req(Kind::kResume));
    const uint64_t abandon = q.post(req(Kind::kAbandon, "", true));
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

TEST(OverlayPauseWorker, TheFallbackTakesOverWhenTheDriverCannotHold) {
    // RetroArch's port is off as shipped: retroarch_cmd does not answer, lifecycle holds it.
    FakeDrivers d;
    d.choice = choiceFrom("retroarch_cmd", "lifecycle");
    d.engages[Driver::kRetroArchCmd] = false;
    PauseWorker w(d);
    const Outcome o = w.handle(req(Kind::kPause, "com.retroarch"));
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
    d.engages[Driver::kRetroArchCmd] = false;
    d.engages[Driver::kLifecycle] = false;
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kLeftRunning, w.handle(req(Kind::kPause, "com.retroarch")).what);
    EXPECT_FALSE(w.held());
    EXPECT_FALSE(w.rearmDue());
    EXPECT_EQ("", w.package());
    d.calls.clear();
    // The menu's close and a Close Game then find nothing to undo.
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kResume)).what);
    EXPECT_EQ(Outcome::kNothing, w.handle(req(Kind::kAbandon, "", true)).what);
    EXPECT_TRUE(d.calls.empty());
}

TEST(OverlayPauseWorker, ADriverOfNoneIsNeverEngaged) {
    // "none" (an app that misbehaves), and a fallback of none: no driver call, nothing held.
    FakeDrivers d;
    d.choice = choiceFrom("none", "");
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kLeftRunning, w.handle(req(Kind::kPause, "com.app")).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"choice com.app"}));
    d.choice = choiceFrom("sigstop", "");
    d.engages[Driver::kSigStop] = false;   // no process
    EXPECT_EQ(Outcome::kLeftRunning, w.handle(req(Kind::kPause, "com.app")).what);
    EXPECT_FALSE(w.held());
}

TEST(OverlayPauseWorker, RetroArchCmdIsNotReArmed) {
    FakeDrivers d;
    d.choice = choiceFrom("retroarch_cmd", "lifecycle");
    PauseWorker w(d);
    w.handle(req(Kind::kPause, "com.retroarch"));
    EXPECT_TRUE(w.held());
    EXPECT_FALSE(w.rearmDue());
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
        {"lifecycle, exit key", "lifecycle", true, false, {"undo lifecycle", "front g", "forget"}, Outcome::kLeftForClose},
        // Force-stopped paused: the activity is cleared once the game has gone.
        {"lifecycle, force-stop", "lifecycle", false, false, {"gone g", "undo lifecycle", "forget"}, Outcome::kLeftForClose},
        // A stopped process reads no key: continued first; after a force-stop, continued after.
        {"sigstop, exit key", "sigstop", true, false, {"undo sigstop", "forget"}, Outcome::kLeftForClose},
        {"sigstop, force-stop", "sigstop", false, false, {"gone g", "undo sigstop", "forget"}, Outcome::kLeftForClose},
        // RetroArch quits paused: never toggled back.
        {"retroarch_cmd, exit key", "retroarch_cmd", true, false, {"forget"}, Outcome::kLeftForClose},
        // Kept running under the next app: undone as a menu close does, and in front before it starts.
        {"lifecycle, kept", "lifecycle", false, true, {"undo lifecycle", "front g", "forget"}, Outcome::kResumedKept},
        {"retroarch_cmd, kept", "retroarch_cmd", false, true, {"undo retroarch_cmd", "forget"}, Outcome::kResumedKept},
    };
    for (const Row& r : rows) {
        FakeDrivers d;
        d.choice = choiceFrom(r.driver, "");
        PauseWorker w(d);
        w.handle(req(Kind::kPause, "g"));
        ASSERT_TRUE(w.held()) << r.name;
        d.calls.clear();
        const Outcome o = w.handle(req(Kind::kAbandon, "", r.exitKey, r.kept));
        EXPECT_EQ(r.calls, d.calls) << r.name;
        EXPECT_EQ(r.what, o.what) << r.name;
        EXPECT_EQ("g", o.package) << r.name;
        EXPECT_FALSE(w.held()) << r.name;
    }
}

TEST(OverlayPauseWorker, ResumeUndoesAndForgets) {
    FakeDrivers d;
    d.choice = choiceFrom("lifecycle", "");
    PauseWorker w(d);
    w.handle(req(Kind::kPause, "g"));
    d.calls.clear();
    const Outcome o = w.handle(req(Kind::kResume));
    EXPECT_EQ(Outcome::kResumed, o.what);
    EXPECT_EQ(Driver::kLifecycle, o.driver);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"undo lifecycle", "forget"}));   // no wait: nothing starts over it
    EXPECT_FALSE(w.rearmDue());
}

TEST(OverlayPauseWorker, RecoverReadsTheRecord) {
    FakeDrivers d;
    PauseWorker w(d);
    EXPECT_EQ(Outcome::kRecovered, w.handle(req(Kind::kRecover)).what);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"recover"}));
}
