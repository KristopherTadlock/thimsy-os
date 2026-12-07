// Dual screen mode: which screen an app opens on, the second screen's app, and External Display's
// Main Screen and Controller Focus. The controller stays on the main screen (display 0), unless
// Controller Focus holds it on the top or the bottom screen; the second screen is for touch
// (dual_screen_43_plan.md 4.1).
#pragma once

#include <cstdint>
#include <string>

namespace nanoscreen {

// Controller Screen (Monitor / Built-in Screen / Last Touched) is gone: Nano clears what it left.
inline constexpr const char* kOldCtrlScreenProp = "persist.gammaos.nano.ctrl_screen";

// An app opens on the screen chosen for it; otherwise on the monitor, unless a game runs there.
inline bool openOnPanel(bool chosePanel, bool choseMonitor, bool gameOnMonitor) {
    if (chosePanel) return true;
    if (choseMonitor) return false;
    return gameOnMonitor;
}

// sys.gammaos.nano.focus.notice: a new value each time, naming the screen that has the controller.
inline std::string noticeValue(uint32_t count, int displayId) {
    return std::to_string(count) + ":" + std::to_string(displayId);
}

// Second Screen App > Back: a Back press injected for the second screen's display. InputDispatcher
// lets that one reach it; the controller's own Back goes to the main screen.
inline std::string backCommand(int displayId) {
    return "input -d " + std::to_string(displayId) + " keyevent 4 2>/dev/null";
}

// External Display's Main Screen and Controller Focus rows show only in Dual Screen with a monitor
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

// Controller Focus's values (persist.gammaos.display.ctrl_focus), as LogicalDisplayMapper reads
// them: main, top (the monitor) or bottom (the built-in screen); anything else is main.
inline std::string controllerFocusValue(const std::string& v) {
    return v == "top" || v == "bottom" ? v : "main";
}

}  // namespace nanoscreen
