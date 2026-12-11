// Dual screen mode: which screen an app opens on, the second screen's app, and External Display's
// Main Screen. The controller stays on the main screen (display 0) and never has focus on the
// second screen: that screen is for touch (dual_screen_43_plan.md 4.1; owner rule 2026-12-10, which
// removed Controller Focus).
#pragma once

#include <cstdint>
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
