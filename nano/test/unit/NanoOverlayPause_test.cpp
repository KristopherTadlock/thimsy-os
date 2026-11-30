// The game's pause under the overlays (NanoOverlayPause.h): when Nano pauses and resumes it, which
// raises hold it, Close Game, and Android's drivers.

#include <gtest/gtest.h>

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
    // The Quick Menu summoned on the clock's layer during its retract is asked as an ordinary raise
    // (clockStandalone false): it holds, so the clock's close does not resume the game under it.
    EXPECT_TRUE(raiseHolds(true, false, true, false));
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

TEST(OverlayPauseDriver, ParsesRetroArchStatus) {
    EXPECT_EQ(RaStatus::kPlaying, parseRaStatus("GET_STATUS PLAYING super_nes,Chrono Trigger,crc32=2d206bf7\n"));
    EXPECT_EQ(RaStatus::kPaused, parseRaStatus("GET_STATUS PAUSED n64,Mario,crc32=0\n"));
    EXPECT_EQ(RaStatus::kContentless, parseRaStatus("GET_STATUS CONTENTLESS"));
    EXPECT_EQ(RaStatus::kContentless, parseRaStatus("GET_STATUS CONTENTLESS\n"));
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus(""));
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus("GET_STATUS"));
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus("GET_STATUS RUNNING x"));
    EXPECT_EQ(RaStatus::kNoAnswer, parseRaStatus("VERSION 1.22.2"));
}

TEST(OverlayPauseDriver, APlayerPausedRetroArchStaysPaused) {
    EXPECT_TRUE(raToggleAtPause(RaStatus::kPlaying));
    EXPECT_FALSE(raToggleAtPause(RaStatus::kPaused));        // the player paused it: Nano leaves it
    EXPECT_FALSE(raToggleAtPause(RaStatus::kContentless));
    EXPECT_FALSE(raToggleAtPause(RaStatus::kNoAnswer));
    EXPECT_TRUE(raToggleAtResume(true, RaStatus::kPaused));
    EXPECT_FALSE(raToggleAtResume(false, RaStatus::kPaused)); // still the player's pause
    EXPECT_FALSE(raToggleAtResume(true, RaStatus::kPlaying)); // already running: a toggle would pause it
    EXPECT_FALSE(raToggleAtResume(true, RaStatus::kNoAnswer));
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
