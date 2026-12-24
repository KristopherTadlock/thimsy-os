// Dual screen mode: which screen an app opens on, the second screen's app, and External Display's
// Main Screen. The controller stays on the main screen (display 0) and never has focus on the
// second screen: that screen is for touch (dual_screen_43_plan.md 4.1; owner rule 2026-12-10, which
// removed Controller Focus).
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>

namespace nanoscreen {

// Controller Screen (Monitor / Built-in Screen / Last Touched) is gone: Nano clears what it left.
inline constexpr const char* kOldCtrlScreenProp = "persist.gammaos.nano.ctrl_screen";
// Controller Focus (Main Screen / Top Screen / Bottom Screen) is gone too: nothing reads these two any
// more, and Nano clears what it left so no stale "top" or "bottom" lingers in the property store.
inline constexpr const char* kOldCtrlFocusProp = "persist.gammaos.display.ctrl_focus";
inline constexpr const char* kOldCtrlFocusLiveProp = "sys.gammaos.display.controller";

// An app opens on the screen chosen for it; otherwise on the monitor, unless a game runs there.
inline bool openOnPanel(bool chosePanel, bool choseMonitor, bool gameOnMonitor) {
    if (chosePanel) return true;
    if (choseMonitor) return false;
    return gameOnMonitor;
}

// sys.gammaos.nano.focus.notice: a new value each time, naming the screen that has the controller
// (always the main screen, display 0).
inline std::string noticeValue(uint32_t count, int displayId) {
    return std::to_string(count) + ":" + std::to_string(displayId);
}

// Second Screen App > Back: a Back press injected for the second screen's display. InputDispatcher
// lets that one reach it; the controller's own Back goes to the main screen.
inline std::string backCommand(int displayId) {
    return "input -d " + std::to_string(displayId) + " keyevent 4 2>/dev/null";
}

// External Display's Main Screen row shows only in Dual Screen with a monitor
// in: the mode chosen, and a second screen system_server arranged (sys.gammaos.display.second).
inline bool dualScreenRowsShown(const std::string& mode, int secondDisplay) {
    return mode == "dual" && secondDisplay > 0;
}

// `cmd display gammaos-main` arguments for Main Screen: the built-in screen (a trial) or the
// monitor. A game Nano started is named, for system_server to refuse a swap that would restart it.
inline std::string mainTryArgs(bool panel, const std::string& gamePkg) {
    std::string a = std::string("try ") + (panel ? "panel" : "monitor");
    if (!gamePkg.empty()) a += " game " + gamePkg;
    return a;
}

// Whether a `cmd display` call was answered: it worked, or it says why not ("Error: REASON"). A call cut off
// at its time limit, or one the session left waiting ("Error: busy (the session did not answer)"), was not:
// the change may have been made all the same, or be made after Nano stopped waiting.
inline bool displayCallAnswered(bool ok, const std::string& out) {
    return ok || (out.find("Error: ") != std::string::npos && out.find("did not answer") == std::string::npos);
}

// The seconds a trial runs, from what `gammaos-main try panel` printed ("trial panel 15"); -1 when
// it printed something else.
inline int mainTrialSeconds(const std::string& out) {
    static const std::string kTrial = "trial panel ";
    if (out.compare(0, kTrial.size(), kTrial) != 0) return -1;
    int secs = 0;
    size_t i = kTrial.size();
    if (i >= out.size() || out[i] < '0' || out[i] > '9') return -1;
    for (; i < out.size() && out[i] >= '0' && out[i] <= '9' && secs < 1000; i++) secs = secs * 10 + (out[i] - '0');
    return secs;
}

// Keep This Main Screen? opens with the cursor on Keep (0), unlike Keep This Resolution?, which opens
// on Revert (1): the prompt is on the built-in screen, which is always visible, so a Keep never leaves
// anyone without a screen, and the countdown still hands the monitor back unless it is answered. With
// the cursor on Revert, the next ordinary press of A or tap (2 s after the one that chose the row)
// answered Revert and the screen "immediately reverted" (mainscr, 2026-12-09).
inline constexpr int kMainTrialKeep = 0, kMainTrialRevert = 1;
inline constexpr int mainTrialDefaultSel() { return kMainTrialKeep; }

// How many times the dialog may go without an answer (something closed it) and be asked again before
// the trial is given up as not kept.
inline constexpr int kMainTrialMaxReasks = 3;

// The dialog is gone without an answer: ask again while the trial has more than the guard's time left
// and the dialog is not another one's (not a different dialog in its place), else the trial is not kept.
inline bool mainTrialAskAgain(bool dialogActive, int reasks, long msLeft, long guardMs) {
    return !dialogActive && reasks < kMainTrialMaxReasks && msLeft > guardMs;
}

// The dialog is gone because the Quick Menu (or a menu opened from it) is up over it: it is not asked
// again on top of that menu (the Quick Menu is never covered or hidden), only after the menu closes, and
// the countdown keeps running meanwhile (when it ends the trial is not kept).
inline bool mainTrialDeferAsk(bool dialogActive, bool menuOpen, long msLeft) {
    return !dialogActive && menuOpen && msLeft > 0;
}

// A running game is held still while the main screen changes under it (dualcrash52, hold52). The swap gives
// display 0 another screen (another size, density and touchscreen) while the game's surface is bound, and
// PPSSPP crashed when it was resized in the middle of a frame. So Nano suspends the game as the swap is
// asked for (the same suspend the Quick Menu uses) and lets it run again once the screens have settled:
// system_server applies the swap before it answers and its modes then take up to kSwapAfterTryMs
// (GammaosScreenArrangement.SWAP_GAP_MS) to be applied. The game then wakes to a display that has stopped
// changing and takes its new size and density in order, with nothing drawn meanwhile.
//
// The game is held only around a change of screens, not for the whole Keep This Main Screen? countdown (owner
// decision 2026-12-14, "end the hold after the swap settles": with a mouse that prompt is on the monitor, over
// nothing, and the Dual Screen overlay never pauses the main-screen game). It runs from the settling to
// kSwapRefreezeLeadMs before the prompt ends, and is held still again before anything swaps the screens back
// under it: Nano's own revert (Revert, B, the countdown, no room for the prompt) and the trial's own end in
// system_server. Then it waits kSwapAfterRevertMs after the revert, for the swap back may be put off by the
// gap and then applied by the mode watch, which looks once a second, and the screens blank while it is done.
inline constexpr long kSwapAfterTryMs = 3000;

// The settle wait is a guess at a safe limit, so it can be measured on the Cube without a build per value
// (owner agreed 2026-12-14): persist.gammaos.nano.swap_settle_ms, read once when a swap is asked for (not per
// frame), kSwapAfterTryMs when unset. Never longer than kSwapAfterTryMs and never shorter than
// kSwapSettleMinMs. Every hold below takes the value read for this swap (settleMs), not the constant.
inline constexpr const char* kSwapSettleProp = "persist.gammaos.nano.swap_settle_ms";
inline constexpr long kSwapSettleMinMs = 500;
inline long swapSettleMs(const char* value) {
    if (!value || !*value) return kSwapAfterTryMs;   // unset or empty
    char* end = nullptr;
    const long v = strtol(value, &end, 10);
    if (end == value || *end != '\0') return kSwapAfterTryMs;   // not a number
    return v < kSwapSettleMinMs ? kSwapSettleMinMs : (v > kSwapAfterTryMs ? kSwapAfterTryMs : v);
}
inline constexpr long kSwapAfterRevertMs = 6000;
// The longest a game is held before system_server has answered the swap (the call is cut off after 10 s, and so
// is the revert that follows one with no answer); the answer sets every hold after it. Never held for good.
inline constexpr long kSwapHoldMaxMs = 25000;
// The game is held still again this long before the prompt ends (Nano's own revert, sent when the countdown
// ends, is the first thing to swap the screens back; system_server's own comes a second after it).
inline constexpr long kSwapRefreezeLeadMs = 1500;
// A game that would run for less than this between the settling and the refreeze is held through instead:
// a suspend and a resume that close together gain nothing (a trial much shorter than the usual 15 s).
inline constexpr long kSwapMinRunMs = 2000;
// How long Nano's swap and its revert wait for the suspend just asked for to be carried out, so the screens do
// not change before the game is frozen. A game too busy to be frozen for longer than this is swapped running.
inline constexpr int kSwapFreezeWaitMs = 1500;

// Until when the game is held after the Keep This Main Screen? answer: Keep changes nothing more, so
// the game waits only for the swap's own settling (tryAnsweredMs is when system_server answered the
// swap); a revert, an early B or the countdown, swaps back, and that may come late.
inline constexpr long swapHoldAfterAnswer(long nowMs, bool keep, long tryAnsweredMs, long settleMs) {
    return keep ? (nowMs > tryAnsweredMs + settleMs ? nowMs : tryAnsweredMs + settleMs)
                : nowMs + kSwapAfterRevertMs;
}

// When the prompt ends, counted from when system_server answered the swap (not from when the overlay draws
// it): trialSecs is what the call printed, trialCapSecs the longest prompt. system_server's own trial ends a
// second later. Keep This Resolution? too, whose seconds are rounded up: never after that trial's end.
inline long swapPromptEndMs(int trialSecs, long doneMs, int trialCapSecs) {
    const int secs = trialSecs - 1 < 1 ? 1 : (trialSecs - 1 > trialCapSecs ? trialCapSecs : trialSecs - 1);
    return doneMs + 1000L * secs;
}

// Whether the game runs between the swap's settling and the refreeze, or is held through the countdown.
inline constexpr bool swapRunsInCountdown(long settledMs, long refreezeMs) {
    return refreezeMs - settledMs >= kSwapMinRunMs;
}

// When the game is held still again (uptime ms), worked out where system_server's answer arrives: 0 for a
// refused swap, a swap with no trial (nothing swaps back) and a trial too short to run in.
inline long swapRefreezeAtTryResult(bool ok, int trialSecs, long doneMs, int trialCapSecs, long settleMs) {
    if (!ok || trialSecs <= 0) return 0;
    const long at = swapPromptEndMs(trialSecs, doneMs, trialCapSecs) - kSwapRefreezeLeadMs;
    return swapRunsInCountdown(doneMs + settleMs, at) ? at : 0;
}

// Until when the game is held once it is held still again with no answer to move it: the prompt's end and
// the late swap back after it (0: refused, or no trial).
inline long swapRevertHoldAtTryResult(bool ok, int trialSecs, long doneMs, int trialCapSecs) {
    if (!ok || trialSecs <= 0) return 0;
    return swapPromptEndMs(trialSecs, doneMs, trialCapSecs) + kSwapAfterRevertMs;
}

// Whether a game that is running (not held) is held still again for a swap back that may still come:
// only until the hold the swap back needs would end (revertHoldMs, swapRevertHoldAtTryResult: the prompt's
// end and kSwapAfterRevertMs after it; 0 for a refused swap or one with no trial). A late answer (a revert or
// "the trial ended elsewhere" noticed when the overlay is raised long after the trial) finds the swap long
// over: suspending the game then would freeze it for nothing.
inline constexpr bool swapSuspendWanted(long nowMs, long revertHoldMs) { return nowMs < revertHoldMs; }

// The Keep This Main Screen? trial is over for good when this long has passed since the prompt's end:
// system_server's own trial ended a second after it, so a trial still marked open then was left behind
// while the overlay was down (mainScreenTick runs only while it draws), and is closed, not answered.
inline constexpr long kMainTrialOverMs = 3000;
inline constexpr bool mainTrialOver(long nowMs, long promptEndMs) { return nowMs > promptEndMs + kMainTrialOverMs; }

// Until when the game is held once system_server has answered the swap, worked out where the answer
// arrives (not in the render loop, which does not run while the overlay is down): a refused swap holds
// nothing; a swap with no trial, only its own settling; a trial the same, then it runs until the refreeze
// (swapRefreezeAtTryResult), unless it is too short to run in and is held through to the swap back.
inline long swapHoldAtTryResult(bool ok, int trialSecs, long doneMs, int trialCapSecs, long settleMs) {
    if (!ok) return 0;
    if (trialSecs <= 0 || swapRefreezeAtTryResult(ok, trialSecs, doneMs, trialCapSecs, settleMs) > 0)
        return doneMs + settleMs;
    return swapRevertHoldAtTryResult(ok, trialSecs, doneMs, trialCapSecs);
}

// The overlay lowers (or the game would be resumed some other way) while the hold lasts: the resume
// waits for its end instead. Only a game Nano itself suspended for the swap (or found suspended by the
// menu) is held; one the swap never touched is resumed as always.
inline constexpr bool swapHeld(bool froze, long nowMs, long holdUntilMs) { return froze && nowMs < holdUntilMs; }

// When the hold ends with the Quick Menu still up, the game runs again only if that menu is one that
// leaves it running (touch-only on the second screen, owner rule 2026-12-08); a menu that pauses a game
// (the single screen kind) keeps owning the pause. With the overlay down the game always runs again.
inline constexpr bool resumeWhenHoldEnds(bool overlayShown, bool menuLeavesGameRunning) {
    return !overlayShown || menuLeavesGameRunning;
}

// How long the screens may still change after system_server answered a call that swaps them (review52b): a
// swap's modes take up to kSwapAfterTryMs; a revert asked soon after the swap is put off by system_server's gap
// and applied by its mode watch, up to kSwapAfterRevertMs. Fixed: not the settle wait the owner tunes
// (persist.gammaos.nano.swap_settle_ms), which only says when the game may run again.
inline constexpr long swapScreensChangeMs(bool revert) { return revert ? kSwapAfterRevertMs : kSwapAfterTryMs; }
// Then this much longer, for the second screen's surface and the UI to come onto it.
inline constexpr long kSwapSecondGraceMs = 2000;

// The screens are swapping (review52b): a swap or a revert is out to system_server (callBusy), or was answered
// less than swapScreensChangeMs and kSwapSecondGraceMs ago (answeredMs 0: none yet; revert: that answer was a
// revert's).
inline constexpr bool screensSwapping(bool callBusy, long nowMs, long answeredMs, bool revert) {
    return callBusy || (answeredMs > 0 && nowMs - answeredMs < swapScreensChangeMs(revert) + kSwapSecondGraceMs);
}

// While the screens swap, the second screen can be missing for a moment (display 0 already shows the other
// screen before system_server says which is main, the new second screen's layer stack is not set yet, or its
// surface could not be made that frame). A touch-only menu waits for it while the screens are swapping instead
// of ending and taking the game's controller (review52b); never longer than kSwapSecondWaitMaxMs from the
// first frame it was missing (missingSinceMs; 0: not missing), whatever a stuck call does. A second screen
// really gone (a monitor unplugged mid-swap) still ends it, at most swapScreensChangeMs and kSwapSecondGraceMs
// after the answer.
inline constexpr long kSwapSecondWaitMaxMs = 15000;
inline constexpr bool touchOnlyWaitsForSecond(long nowMs, long missingSinceMs, bool swapping) {
    return swapping && missingSinceMs > 0 && nowMs - missingSinceMs < kSwapSecondWaitMaxMs;
}

// What Nano says when system_server refused a swap ("Error: REASON",
// GammaosScreenArrangement.swapRefusal): a key of the i18n files.
inline const char* mainRefusalMessage(const std::string& out) {
    if (out.find("presentation") != std::string::npos) return "Close the game's second screen first";
    if (out.find("Error: game") != std::string::npos) return "Close the game to change the main screen";
    if (out.find("busy") != std::string::npos || out.find("Error: trial") != std::string::npos ||
        out.find("resolution-trial") != std::string::npos)
        return "Wait a moment, then try again";
    return "The main screen could not be changed";
}

// Where the controller goes in Dual Screen: always the main screen, whatever a property says (owner
// rule 2026-12-10: the controller never has focus on the second screen). The one answer Nano's own
// pad handling asks, so a stale persist.gammaos.display.ctrl_focus ("top", "bottom") has no effect.
inline constexpr int kControllerDisplay = 0;
inline constexpr int controllerDisplayFor(const char* /*staleCtrlFocus*/, int /*secondDisplay*/) {
    return kControllerDisplay;
}

}  // namespace nanoscreen
