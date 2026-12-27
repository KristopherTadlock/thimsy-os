#include <gtest/gtest.h>

#include "NanoScreenChoice.h"

using namespace nanoscreen;

TEST(ScreenChoice, ControllerScreenIsGone) {
    // Only cleared at boot: nothing reads it any more.
    EXPECT_EQ(std::string(kOldCtrlScreenProp), "persist.gammaos.nano.ctrl_screen");
}

TEST(ScreenChoice, WhereAnAppOpens) {
    EXPECT_FALSE(openOnPanel(false, false, false));   // nothing on the monitor: there
    EXPECT_TRUE(openOnPanel(false, false, true));     // a game there: beside it
    EXPECT_TRUE(openOnPanel(true, false, false));     // chosen for it
    EXPECT_FALSE(openOnPanel(false, true, true));
}

TEST(ScreenChoice, NoticeChangesEachTime) {
    EXPECT_EQ(noticeValue(1, 0), "1:0");
    EXPECT_EQ(noticeValue(2, 3), "2:3");
    EXPECT_NE(noticeValue(1, 3), noticeValue(2, 3));
}

TEST(ScreenChoice, BackNamesTheSecondScreen) {
    EXPECT_EQ(backCommand(3), "input -d 3 keyevent 4 2>/dev/null");
    EXPECT_EQ(backCommand(2), "input -d 2 keyevent 4 2>/dev/null");
}

// The Main Screen row shows only in Dual Screen with a monitor in.
TEST(ScreenChoice, DualScreenRowsNeedDualScreenAndAMonitor) {
    EXPECT_TRUE(dualScreenRowsShown("dual", 3));
    EXPECT_FALSE(dualScreenRowsShown("dual", -1));     // no monitor
    EXPECT_FALSE(dualScreenRowsShown("dual", 0));      // never display 0
    EXPECT_FALSE(dualScreenRowsShown("docked", 3));    // just switched away: hidden at once
    EXPECT_FALSE(dualScreenRowsShown("mirror", 3));
    EXPECT_FALSE(dualScreenRowsShown("", 3));
}

TEST(ScreenChoice, MainScreenAsksSystemServer) {
    EXPECT_EQ(mainTryArgs(true, ""), "try panel");
    EXPECT_EQ(mainTryArgs(false, ""), "try monitor");
    EXPECT_EQ(mainTryArgs(true, "org.ppsspp.ppsspp"), "try panel game org.ppsspp.ppsspp");
    EXPECT_EQ(mainTrialSeconds("trial panel 15\n"), 15);
    EXPECT_EQ(mainTrialSeconds("trial panel 9"), 9);
    EXPECT_EQ(mainTrialSeconds("main monitor\n"), -1);
    EXPECT_EQ(mainTrialSeconds("trial panel \n"), -1);
    EXPECT_EQ(mainTrialSeconds("Error: busy\n"), -1);
}

TEST(ScreenChoice, RefusalsHaveTheirOwnWords) {
    EXPECT_STREQ(mainRefusalMessage("Error: presentation\n"), "Close the game's second screen first");
    EXPECT_STREQ(mainRefusalMessage("Error: game\n"), "Close the game to change the main screen");
    EXPECT_STREQ(mainRefusalMessage("Error: busy\n"), "Wait a moment, then try again");
    EXPECT_STREQ(mainRefusalMessage("Error: trial\n"), "Wait a moment, then try again");
    EXPECT_STREQ(mainRefusalMessage("Error: resolution-trial\n"), "Wait a moment, then try again");
    EXPECT_STREQ(mainRefusalMessage("Error: not-dual\n"), "The main screen could not be changed");
    EXPECT_STREQ(mainRefusalMessage(""), "The main screen could not be changed");
}

// Owner rule 2026-12-10: the controller never has focus on the second screen. Whatever an old
// persist.gammaos.display.ctrl_focus holds, the controller's display is the main screen's, and Nano
// clears the two properties Controller Focus used.
TEST(ScreenChoice, TheControllerNeverGoesToTheSecondScreen) {
    for (const char* stale : {"top", "bottom", "main", "", "left", "3"}) {
        for (int second : {-1, 0, 2, 3}) {
            EXPECT_EQ(controllerDisplayFor(stale, second), 0) << stale << " " << second;
        }
    }
    EXPECT_EQ(kControllerDisplay, 0);
    EXPECT_STREQ(kOldCtrlFocusProp, "persist.gammaos.display.ctrl_focus");
    EXPECT_STREQ(kOldCtrlFocusLiveProp, "sys.gammaos.display.controller");
}

// The notice names the main screen: no screen but display 0 ever "took the controller".
TEST(ScreenChoice, TheNoticeNamesTheMainScreen) {
    EXPECT_EQ(noticeValue(5, kControllerDisplay), "5:0");
}

// Keep This Main Screen? opens on Keep: the press that answered 2 s after the one that chose the row
// reverted the swap at once (mainscr 2026-12-09).
TEST(ScreenChoice, MainTrialOpensOnKeep) {
    EXPECT_EQ(mainTrialDefaultSel(), kMainTrialKeep);
    EXPECT_EQ(kMainTrialKeep, 0);      // the dialog's options: 0 Keep, 1 Revert
    EXPECT_EQ(kMainTrialRevert, 1);
}

TEST(ScreenChoice, MainTrialAskedAgainOnlyWhenItWentWithoutAnAnswer) {
    // Gone with time left and tries left: asked again, so it stays up for its whole countdown.
    EXPECT_TRUE(mainTrialAskAgain(false, 0, 9000, 750));
    EXPECT_TRUE(mainTrialAskAgain(false, kMainTrialMaxReasks - 1, 9000, 750));
    // Another dialog is in its place: not kept (nothing to ask over it).
    EXPECT_FALSE(mainTrialAskAgain(true, 0, 9000, 750));
    // Closed again and again: given up. Too little time left to answer: given up.
    EXPECT_FALSE(mainTrialAskAgain(false, kMainTrialMaxReasks, 9000, 750));
    EXPECT_FALSE(mainTrialAskAgain(false, 0, 750, 750));
    EXPECT_FALSE(mainTrialAskAgain(false, 0, -5, 750));
}

TEST(ScreenChoice, MainTrialDialogIsNotAskedOverTheQuickMenu) {
    // The Quick Menu is up over the closed dialog: wait (the countdown runs on), never cover the menu.
    EXPECT_TRUE(mainTrialDeferAsk(false, true, 9000));
    EXPECT_FALSE(mainTrialDeferAsk(false, false, 9000));   // no menu: asked again as before
    EXPECT_FALSE(mainTrialDeferAsk(true, true, 9000));     // a dialog is up: not this case
    EXPECT_FALSE(mainTrialDeferAsk(false, true, 0));       // time is up: the trial is not kept
}

// dualcrash52: a running game is held still while the main screen changes under it.

TEST(ScreenChoice, AGameIsHeldWhileTheScreensChangeAndOnlyThen) {
    const long kHold = 100000;
    EXPECT_TRUE(swapHeld(true, 99999, kHold));
    EXPECT_FALSE(swapHeld(true, kHold, kHold));         // the hold has ended
    EXPECT_FALSE(swapHeld(true, kHold + 1, kHold));
    EXPECT_FALSE(swapHeld(false, 1, kHold));            // a game the swap never touched is resumed as always
    EXPECT_FALSE(swapHeld(true, 5, 0));                 // no hold set: nothing waits
}

TEST(ScreenChoice, KeepWaitsOnlyForTheSwapsOwnSettlingAndARevertForTheLateSwapBack) {
    // Swap answered at 10 000 ms. Keep at once (11 000): the game waits for 13 000, the end of the mode apply.
    EXPECT_EQ(10000 + kSwapAfterTryMs, swapHoldAfterAnswer(11000, true, 10000, kSwapAfterTryMs));
    // Keep after the countdown: the swap settled long ago, no wait beyond now.
    EXPECT_EQ(40000, swapHoldAfterAnswer(40000, true, 10000, kSwapAfterTryMs));
    // A revert at any time: the swap back can come up to a second after the gap, and the screens blank.
    EXPECT_EQ(11000 + kSwapAfterRevertMs, swapHoldAfterAnswer(11000, false, 10000, kSwapAfterTryMs));
    EXPECT_EQ(40000 + kSwapAfterRevertMs, swapHoldAfterAnswer(40000, false, 10000, kSwapAfterTryMs));
    // The revert's wait outlasts the mode watch's look and the gap together.
    EXPECT_GT(kSwapAfterRevertMs, kSwapAfterTryMs + 1000);
    // Whatever happens a game is never held for good.
    EXPECT_LE(kSwapAfterRevertMs + 3500 + 15000, kSwapHoldMaxMs);
}

TEST(ScreenChoice, TheHoldIsSetWhereTheSwapIsAnsweredNotWhereTheOverlayDraws) {
    EXPECT_EQ(0, swapHoldAtTryResult(false, -1, 10000, 15, kSwapAfterTryMs));                 // refused: nothing is held
    EXPECT_EQ(0, swapHoldAtTryResult(false, 15, 10000, 15, kSwapAfterTryMs));
    EXPECT_EQ(10000 + kSwapAfterTryMs, swapHoldAtTryResult(true, -1, 10000, 15, kSwapAfterTryMs));   // no trial
    // A trial of 15 s prompts for 14 s: the game is held only while the swap settles, then it runs (hold52).
    EXPECT_EQ(10000 + kSwapAfterTryMs, swapHoldAtTryResult(true, 15, 10000, 15, kSwapAfterTryMs));
    EXPECT_EQ(10000 + kSwapAfterTryMs, swapHoldAtTryResult(true, 99, 10000, 15, kSwapAfterTryMs));   // the longest prompt is capped
    // A trial too short to run in is held through to the late swap back, as it was.
    EXPECT_EQ(10000 + 1000 + kSwapAfterRevertMs, swapHoldAtTryResult(true, 1, 10000, 15, kSwapAfterTryMs));
    EXPECT_EQ(10000 + 2000 + kSwapAfterRevertMs, swapHoldAtTryResult(true, 3, 10000, 15, kSwapAfterTryMs));
    // Well below the longest hold counted from the swap's call.
    EXPECT_LE(swapHoldAtTryResult(true, 15, 3500, 15, kSwapAfterTryMs), 3500 + kSwapHoldMaxMs);
    EXPECT_LE(swapHoldAtTryResult(true, 1, 3500, 15, kSwapAfterTryMs), 3500 + kSwapHoldMaxMs);
}

TEST(ScreenChoice, TheGameIsHeldStillAgainBeforeThePromptEndsAndTheSwapBack) {
    // A trial of 15 s: the prompt ends 14 s after the answer; the game is held again 1.5 s before that.
    EXPECT_EQ(10000 + 14000, swapPromptEndMs(15, 10000, 15));
    EXPECT_EQ(10000 + 14000 - kSwapRefreezeLeadMs, swapRefreezeAtTryResult(true, 15, 10000, 15, kSwapAfterTryMs));
    // It is held through the swap back from there: the prompt's end and the late revert after it.
    EXPECT_EQ(10000 + 14000 + kSwapAfterRevertMs, swapRevertHoldAtTryResult(true, 15, 10000, 15));
    // The game runs from the settling to the refreeze: about 9.5 s of the 14.
    EXPECT_GT(swapRefreezeAtTryResult(true, 15, 10000, 15, kSwapAfterTryMs), swapHoldAtTryResult(true, 15, 10000, 15, kSwapAfterTryMs) + kSwapMinRunMs);
    // Nothing to refreeze for a refused swap, a swap with no trial (nothing swaps back) or a trial too short.
    EXPECT_EQ(0, swapRefreezeAtTryResult(false, 15, 10000, 15, kSwapAfterTryMs));
    EXPECT_EQ(0, swapRefreezeAtTryResult(true, -1, 10000, 15, kSwapAfterTryMs));
    EXPECT_EQ(0, swapRefreezeAtTryResult(true, 1, 10000, 15, kSwapAfterTryMs));
    EXPECT_EQ(0, swapRefreezeAtTryResult(true, 4, 10000, 15, kSwapAfterTryMs));   // 3 s prompt: refreezes at 1.5 s, before it settles
    // The run window needs 2 s between the settling (3 s) and the refreeze (1.5 s before the prompt's end):
    // a prompt of 6 s or less (a trial of 7 s or less) is held through, one of 7 s (a trial of 8 s) runs.
    EXPECT_EQ(0, swapRefreezeAtTryResult(true, 7, 10000, 15, kSwapAfterTryMs));
    EXPECT_NE(0, swapRefreezeAtTryResult(true, 8, 10000, 15, kSwapAfterTryMs));
    EXPECT_EQ(10000 + 7000 - kSwapRefreezeLeadMs, swapRefreezeAtTryResult(true, 8, 10000, 15, kSwapAfterTryMs));
    // The prompt's end is the formula mainScreenResult uses (a second under the trial, 1 s at least, capped).
    EXPECT_EQ(10000 + 1000, swapPromptEndMs(1, 10000, 15));
    EXPECT_EQ(10000 + 1000, swapPromptEndMs(2, 10000, 15));
    EXPECT_EQ(10000 + 15000, swapPromptEndMs(99, 10000, 15));
    EXPECT_EQ(0, swapRevertHoldAtTryResult(false, 15, 10000, 15));
    EXPECT_EQ(0, swapRevertHoldAtTryResult(true, -1, 10000, 15));
    // The run window is worth it only from kSwapMinRunMs; both ends of it are decided by the same rule.
    EXPECT_TRUE(swapRunsInCountdown(13000, 13000 + kSwapMinRunMs));
    EXPECT_FALSE(swapRunsInCountdown(13000, 13000 + kSwapMinRunMs - 1));
    // The prompt of the longest trial is capped, and so is the refreeze with it.
    EXPECT_EQ(10000 + 15000 - kSwapRefreezeLeadMs, swapRefreezeAtTryResult(true, 99, 10000, 15, kSwapAfterTryMs));
    // Never held for good: the refreeze comes after the settling and its hold ends with the revert's wait.
    EXPECT_GT(swapRefreezeAtTryResult(true, 15, 10000, 15, kSwapAfterTryMs), 10000 + kSwapAfterTryMs);
    EXPECT_LE(swapRevertHoldAtTryResult(true, 99, 3500, 15), 3500 + kSwapHoldMaxMs);
    // Nano's own revert is asked for at the prompt's end: the lead is long enough for the freeze to be
    // carried out first, short enough to leave the game running through most of the countdown.
    EXPECT_GE(kSwapRefreezeLeadMs, 1000);
    EXPECT_LE(kSwapRefreezeLeadMs, 3000);
    EXPECT_GE(kSwapFreezeWaitMs, 1000);
}

TEST(ScreenChoice, ARunningGameIsHeldAgainOnlyWhileASwapBackMayStillComeAndALeftOpenTrialIsClosed) {
    const long hold = swapRevertHoldAtTryResult(true, 15, 10000, 15);   // the prompt's end + kSwapAfterRevertMs
    // The genuine callers all run before it: the timer, Nano's revert, an unplug, a failed Keep, a revert
    // sent just after the prompt's end.
    EXPECT_TRUE(swapSuspendWanted(10000 + 14000 - kSwapRefreezeLeadMs, hold));
    EXPECT_TRUE(swapSuspendWanted(10000 + 14000 + 500, hold));
    EXPECT_TRUE(swapSuspendWanted(hold - 1, hold));
    // A late answer finds the swap over: the game is left running.
    EXPECT_FALSE(swapSuspendWanted(hold, hold));
    EXPECT_FALSE(swapSuspendWanted(hold + 60000, hold));
    // A refused swap and a swap with no trial have no swap back (hold 0): never held again.
    EXPECT_FALSE(swapSuspendWanted(10500, swapRevertHoldAtTryResult(false, 15, 10000, 15)));
    EXPECT_FALSE(swapSuspendWanted(10500, swapRevertHoldAtTryResult(true, -1, 10000, 15)));
    // A trial still open well after the prompt's end was left while the overlay was down; one that is
    // answered late by a draw (the tick at the prompt's end) is not.
    const long end = swapPromptEndMs(15, 10000, 15);
    EXPECT_FALSE(mainTrialOver(end, end));
    EXPECT_FALSE(mainTrialOver(end + kMainTrialOverMs, end));
    EXPECT_TRUE(mainTrialOver(end + kMainTrialOverMs + 1, end));
    // It is over before the swap back's hold is (the stale flag is closed while that hold still runs),
    // and after system_server's own trial end (a second after the prompt's).
    EXPECT_GT(kMainTrialOverMs, 1000);
    EXPECT_LT(kMainTrialOverMs, kSwapAfterRevertMs);
}

TEST(ScreenChoice, WhenTheHoldEndsAMenuThatPausesTheGameKeepsThePause) {
    EXPECT_TRUE(resumeWhenHoldEnds(false, false));   // the overlay is down: the game runs
    EXPECT_TRUE(resumeWhenHoldEnds(false, true));
    EXPECT_TRUE(resumeWhenHoldEnds(true, true));     // a touch-only menu on the second screen leaves it running
    EXPECT_FALSE(resumeWhenHoldEnds(true, false));   // the single screen menu owns the pause
}

// hold52: the settle wait is measured on the device (persist.gammaos.nano.swap_settle_ms), read once per swap.

TEST(ScreenChoice, TheSettleWaitComesFromTheProperty) {
    EXPECT_EQ(kSwapAfterTryMs, swapSettleMs(nullptr));   // unset
    EXPECT_EQ(kSwapAfterTryMs, swapSettleMs(""));
    EXPECT_EQ(kSwapAfterTryMs, swapSettleMs("fast"));    // not a number
    EXPECT_EQ(kSwapAfterTryMs, swapSettleMs("1500ms"));
    EXPECT_EQ(kSwapAfterTryMs, swapSettleMs(" "));
    EXPECT_EQ(1500, swapSettleMs("1500"));
    EXPECT_EQ(1000, swapSettleMs("1000"));
    EXPECT_EQ(2000, swapSettleMs("2000"));
    EXPECT_EQ(3000, swapSettleMs("3000"));
    EXPECT_EQ(500, swapSettleMs("500"));
    EXPECT_EQ(kSwapSettleMinMs, swapSettleMs("0"));      // out of range: clamped
    EXPECT_EQ(kSwapSettleMinMs, swapSettleMs("499"));
    EXPECT_EQ(kSwapSettleMinMs, swapSettleMs("-5"));
    EXPECT_EQ(kSwapAfterTryMs, swapSettleMs("3001"));    // never longer than today's wait
    EXPECT_EQ(kSwapAfterTryMs, swapSettleMs("99999999999999999999999"));
    for (long v = -10; v < 20000; v += 7) {
        const long got = swapSettleMs(std::to_string(v).c_str());
        EXPECT_GE(got, kSwapSettleMinMs);
        EXPECT_LE(got, kSwapAfterTryMs);
    }
}

TEST(ScreenChoice, EveryHoldFollowsTheSettleWaitReadForThisSwap) {
    // Swap answered at 10 000 ms with a settle wait of 1 500 ms.
    EXPECT_EQ(10000 + 1500, swapHoldAfterAnswer(11000, true, 10000, 1500));
    EXPECT_EQ(40000, swapHoldAfterAnswer(40000, true, 10000, 1500));
    EXPECT_EQ(11000 + kSwapAfterRevertMs, swapHoldAfterAnswer(11000, false, 10000, 1500));   // the revert wait is not tuned
    EXPECT_EQ(10000 + 1500, swapHoldAtTryResult(true, 15, 10000, 15, 1500));
    EXPECT_EQ(10000 + 1500, swapHoldAtTryResult(true, -1, 10000, 15, 1500));
    // A shorter settle leaves room to run in a shorter trial: a prompt of 4 s (trial 5 s) refreezes at 2.5 s,
    // which runs from 1.5 s but not from 3 s.
    EXPECT_EQ(0, swapRefreezeAtTryResult(true, 5, 10000, 15, 3000));
    EXPECT_EQ(0, swapRefreezeAtTryResult(true, 5, 10000, 15, 1500));    // 1.0 s of running: below kSwapMinRunMs
    EXPECT_NE(0, swapRefreezeAtTryResult(true, 6, 10000, 15, 1500));
    EXPECT_EQ(0, swapRefreezeAtTryResult(true, 6, 10000, 15, 3000));
    // A trial too short to run in is held through to the swap back, whatever the settle wait.
    EXPECT_EQ(10000 + 1000 + kSwapAfterRevertMs, swapHoldAtTryResult(true, 1, 10000, 15, 500));
    // Never held longer than today, whatever the property says.
    EXPECT_LE(swapHoldAfterAnswer(10000, true, 10000, swapSettleMs("999999")), 10000 + kSwapAfterTryMs);
}

// review52b: a touch-only menu over a game waits a moment for the second screen while the screens swap.

TEST(ScreenChoice, TheScreensAreSwappingFromTheAskToTheSettling) {
    EXPECT_TRUE(screensSwapping(true, 5000, 0, false));        // asked, no answer yet
    EXPECT_TRUE(screensSwapping(true, 50000, 10000, false));   // a call is out, whatever came before
    EXPECT_TRUE(screensSwapping(false, 10000, 10000, false));  // answered now
    EXPECT_TRUE(screensSwapping(false, 10000 + kSwapAfterTryMs + kSwapSecondGraceMs - 1, 10000, false));
    EXPECT_FALSE(screensSwapping(false, 10000 + kSwapAfterTryMs + kSwapSecondGraceMs, 10000, false));
    // A revert put off by system_server's gap is applied up to kSwapAfterRevertMs after its answer.
    EXPECT_TRUE(screensSwapping(false, 10000 + kSwapAfterRevertMs + kSwapSecondGraceMs - 1, 10000, true));
    EXPECT_FALSE(screensSwapping(false, 10000 + kSwapAfterRevertMs + kSwapSecondGraceMs, 10000, true));
    EXPECT_GT(swapScreensChangeMs(true), swapScreensChangeMs(false));
    EXPECT_FALSE(screensSwapping(false, 5000, 0, false));      // no swap yet
    // Not the tunable settle wait: the try's modes take up to kSwapAfterTryMs whatever the owner sets.
    EXPECT_EQ(kSwapAfterTryMs, swapScreensChangeMs(false));
    EXPECT_GE(swapScreensChangeMs(false), swapSettleMs("3000"));
}

TEST(ScreenChoice, ATouchOnlyMenuWaitsForTheSecondScreenOnlyWhileTheScreensSwap) {
    EXPECT_FALSE(touchOnlyWaitsForSecond(10000, 10000, false));   // missing outside a swap: it ends at once
    EXPECT_FALSE(touchOnlyWaitsForSecond(10000, 0, true));        // not missing
    EXPECT_TRUE(touchOnlyWaitsForSecond(10000, 10000, true));
    // A long call (about 3.5 s) then the revert's put-off swap back: still waiting.
    EXPECT_TRUE(touchOnlyWaitsForSecond(10000 + 3500 + kSwapAfterRevertMs, 10000, true));
    // Bounded whatever a stuck call does.
    EXPECT_FALSE(touchOnlyWaitsForSecond(10000 + kSwapSecondWaitMaxMs, 10000, true));
    EXPECT_GT(kSwapSecondWaitMaxMs, 3500 + kSwapAfterRevertMs + kSwapSecondGraceMs);
    // A monitor unplugged mid-swap: touch-only ends once the swap window is over (answer at 10 s).
    const long end = 10000 + swapScreensChangeMs(true) + kSwapSecondGraceMs;
    EXPECT_FALSE(touchOnlyWaitsForSecond(end, 9000, screensSwapping(false, end, 10000, true)));
}

// PR 160, 8006356557: a try that was cut off may have changed the screens all the same, so it is reverted;
// one that was refused changed nothing.
TEST(ScreenChoice, ACallCutOffIsNotARefusal) {
    EXPECT_TRUE(displayCallAnswered(true, "trial panel 14\n"));
    EXPECT_TRUE(displayCallAnswered(true, "main monitor\n"));
    EXPECT_TRUE(displayCallAnswered(false, "Error: busy\n"));   // refused: a swap is still settling
    EXPECT_TRUE(displayCallAnswered(false, "Error: the monitor didn't switch to 2560x1440@60\n"));
    EXPECT_FALSE(displayCallAnswered(false, ""));               // killed at its time limit
    EXPECT_FALSE(displayCallAnswered(false, "cmd: Failure calling service display: Failed transaction\n"));
}

// Keep This Resolution?'s seconds are rounded up by who holds the trial (left + 999 ms): the prompt still ends
// before the trial does, and an answer Nano takes late finds no time left instead of a new countdown.
TEST(ScreenChoice, TheResolutionPromptNeverOutlastsItsTrial) {
    for (long leftMs = 2000; leftMs <= 15000; leftMs += 77) {
        const long end = swapPromptEndMs((int)((leftMs + 999) / 1000), 50000, 15);
        EXPECT_LE(end, 50000 + leftMs) << leftMs;
        EXPECT_GT(end, 50000 + leftMs - 1001) << leftMs;
    }
    EXPECT_LT(swapPromptEndMs(14, 50000, 15), 65000);   // taken 15 s after the answer: over
}
