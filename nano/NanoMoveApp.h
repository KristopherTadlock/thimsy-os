// Dual screen mode: moving a running app to the other screen (dual_screen_43_plan.md section 6).
// system_server moves the app's task between the main screen (display 0) and the second screen
// (`cmd window gammaos-move-task`, GammaosTaskMove.java), so the app keeps running and nothing starts
// again. The Quick Menu's rows ask for a swap: the app on the screen it goes to comes back the other
// way (decision D4). A game stays on the main screen, where the controller is, until Swap Screens
// moves the main screen with it (the plan's interim rule, 6.2 and 4.3). Shared with the Linux build;
// header only, host-tested (test/unit/NanoMoveApp_test.cpp).
#pragma once

#include <string>

namespace nanomove {

// An Android package name (as nanolaunch::isValidPackageName and GammaosTaskMove.isPackageName):
// letters, digits and '_' in two or more dot-separated parts, each starting with a letter. Safe in a
// shell command without quotes.
inline bool packageName(const std::string& s) {
    if (s.empty() || s.size() > 255) return false;
    int parts = 0;
    bool start = true;
    for (char c : s) {
        if (c == '.') {
            if (start) return false;
            start = true;
            continue;
        }
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool other = (c >= '0' && c <= '9') || c == '_';
        if (start) {
            if (!letter) return false;
            parts++;
            start = false;
        } else if (!letter && !other) {
            return false;
        }
    }
    return !start && parts >= 2;
}

// The command Nano runs: PKG from display FROM to display TO, and SWAP_PKG (if any) back. OVER_HOME:
// Nano's home is in front on the main screen, so a game kept running under it is not "covered".
// Empty for a bad package or display. A wedged binder is killed at 10 s.
inline std::string command(int from, int to, const std::string& pkg, const std::string& swapPkg,
                           bool overHome = false) {
    if (from < 0 || to < 0 || from == to || !packageName(pkg)) return std::string();
    if (!swapPkg.empty() && (!packageName(swapPkg) || swapPkg == pkg)) return std::string();
    std::string c = "timeout -s KILL 10 cmd window gammaos-move-task " + std::to_string(from) + " " +
                    std::to_string(to) + " " + pkg;
    if (!swapPkg.empty()) c += " swap " + swapPkg;
    if (overHome) c += " over-home";
    return c + " 2>&1";
}

// What system_server answered: moved (and the swap partner that came back, or the one that stayed
// where it was), or the reason it did not.
struct Reply {
    bool moved = false;
    std::string swapped;   // the partner came back the other way
    std::string stayed;    // the partner stayed (its move back failed): it keeps running there
    std::string reason;
};

// The command's output ("ok", "ok swapped PKG", "ok unswapped PKG", "Error: REASON") and whether it
// exited 0. Anything else (no answer, a killed binder, an old system image without the command) is
// "failed".
inline Reply parseReply(bool exitOk, const std::string& out) {
    Reply r;
    std::string line = out.substr(0, out.find('\n'));
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    static const std::string kSwapped = "ok swapped ";
    static const std::string kStayed = "ok unswapped ";
    static const std::string kError = "Error: ";
    if (exitOk && line == "ok") {
        r.moved = true;
    } else if (exitOk && line.compare(0, kSwapped.size(), kSwapped) == 0 &&
               packageName(line.substr(kSwapped.size()))) {
        r.moved = true;
        r.swapped = line.substr(kSwapped.size());
    } else if (exitOk && line.compare(0, kStayed.size(), kStayed) == 0 &&
               packageName(line.substr(kStayed.size()))) {
        r.moved = true;
        r.stayed = line.substr(kStayed.size());
    } else if (!exitOk && line.compare(0, kError.size(), kError) == 0 && line.size() > kError.size()) {
        r.reason = line.substr(kError.size());
    } else {
        r.reason = "failed";
    }
    return r;
}

// Whether Nano starts the app again on the other screen instead (the path before the task move) for
// a refusal. Only when no swap partner was named, so the restart closes nothing the user asked to
// keep: the app is in the home task (an app the boot home started), or, moving to the main screen
// the usual way (Applications, Open on Monitor), a game Nano didn't know of is in front there and the
// launch replaces it, as any launch over a game does.
inline bool restartInstead(const std::string& reason, bool toMain, bool partnerAsked) {
    if (partnerAsked) return false;
    return reason == "home" || (reason == "game" && toMain);
}

// What Nano says for a refusal: a key of the i18n files. PARTNER_ASKED: a swap partner was named.
inline const char* refusalMessage(const std::string& reason, bool partnerAsked = false) {
    // An app the boot home started (a home task) can't swap: with the other screen free, it starts
    // again there instead (restartInstead).
    if (reason == "home-partner" || (reason == "home" && partnerAsked))
        return "Close the other screen's app first";
    if (reason == "game") return "Games stay on the main screen";
    if (reason == "no-task") return "Nothing to move";
    if (reason == "presentation") return "Close the game's second screen first";
    // The screens are being arranged (a swap, a plug-in, Dual Screen turned off, a Keep This ...?
    // trial).
    if (reason == "not-dual" || reason == "bad-display" || reason == "busy")
        return "Wait a moment, then try again";
    return "This app can't change screens";
}

// Quick Menu > Move to Other Screen, for the main screen's app: in Dual Screen (either screen main),
// over an app Nano knows. Over a game it is offered and refused with a notice (plan 4.3).
inline bool otherScreenRowShown(bool dualScreen, bool appBehind, bool appKnown) {
    return dualScreen && appBehind && appKnown;
}

// Quick Menu > Second Screen App > Move to Main Screen: at the home, or over an app Nano knows (it
// comes back to the second screen). Over a game it is refused with a notice.
inline bool toMainRowShown(bool appBehind, bool appKnown) {
    return !appBehind || appKnown;
}

// The app that comes back the other way in a swap: the main screen's app when the second screen's
// app moves to the main screen, else the second screen's app. None when it is the same app.
inline std::string swapPartner(bool toMain, const std::string& mainApp, const std::string& secondApp) {
    const std::string& moved = toMain ? secondApp : mainApp;
    const std::string& other = toMain ? mainApp : secondApp;
    return other == moved ? std::string() : other;
}

// The command overlayLaunchCommand runs for an app the task move already put on the main screen:
// no start (an `am start` would add an activity to a task whose root is not its launcher activity).
inline constexpr const char* kNoStart = "true";

// What Nano's records do once system_server moved the app (NanoMenu::moveAppTick follows it).
struct HandOver {
    // Handed over as the main screen's app (overlayLaunchCommand with kNoStart), "" for none. It is
    // not the last game Nano started: the launch record (launch_game, launch_rom, launch_core) is
    // cleared first, as for any app's launch.
    std::string mainApp;
    bool closeOldMain = false;   // the main screen's old app, now under it, closes (a launch does that)
    bool mainHome = false;       // the main screen's app left: Nano's home is there
    bool setSecond = false;      // the second screen's record changes to secondApp ("" none)
    std::string secondApp;
    std::string closeSecond;     // the second screen's old app, now under the moved one, closes
};

// TO_MAIN, PKG: what was asked. R: the answer. SECOND_NOW: the second screen's app Nano records now.
// STALE: Nano's records changed while the move ran (another launch, a Close, a quit to the home):
// only the moved app's own record follows it, and nothing closes or is handed over.
inline HandOver handOver(bool toMain, const std::string& pkg, const Reply& r,
                         const std::string& secondNow, bool stale) {
    HandOver h;
    if (!r.moved) return h;
    if (stale) {
        if (toMain && secondNow == pkg) h.setSecond = true;   // it left the second screen
        if (!toMain && secondNow.empty()) {
            h.setSecond = true;
            h.secondApp = pkg;
        }
        return h;
    }
    h.setSecond = true;
    if (toMain) {
        h.mainApp = pkg;
        // Swapped: the old main app is the second screen's now. Stayed: it keeps running under.
        h.closeOldMain = r.swapped.empty() && r.stayed.empty();
        h.secondApp = r.swapped;
        return h;
    }
    h.secondApp = pkg;
    if (!r.swapped.empty()) {
        h.mainApp = r.swapped;
        return h;
    }
    h.mainHome = true;
    // One app on the second screen, as a launch there does; a partner that stayed keeps running.
    if (r.stayed.empty() && !secondNow.empty() && secondNow != pkg) h.closeSecond = secondNow;
    return h;
}

}  // namespace nanomove
