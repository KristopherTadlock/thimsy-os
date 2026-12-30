// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Dual Screen with a monitor (DUAL-1; DECISIONS.md OQ-LEASES, OQ-MOVES, CU-DUAL): whether the
// screens are arranged as Dual Screen, which is the main screen, and the capability Nano's Dual
// Screen Mode row follows. Pure, header-only: the DualScreen module (modules/DualScreen.cpp) reads
// the keys, device.json and the connectors and passes them in.
//
// The rule, nano-144's (dual_screen_plan.md, dual_screen_43_plan.md section 5) on Linux's terms:
//   - Cap::DualScreen (sys.thimsy.display.dual "1") unless the kernel has refused this card a display
//     lease (CU-RESTART-6: the first launch that needs one is the test, and until then leases are
//     expected to work; the home on two screens needs none), while device.json lists an output and
//     Nano can draw its home on two screens. OQ-LEASES: leases are the Linux way to give the game one
//     screen and the Quick Menu the other, so where they are refused the row goes.
//   - The screens are arranged as Dual Screen while the capability holds, persist.gammaos.display.mode
//     is "dual", an output device.json lists reads connected (the first, in its order) and so does a
//     built-in panel (the first connected DSI, eDP, LVDS or DPI connector that device.json does not
//     list as an output).
//   - The main screen, where games run, is the monitor unless persist.gammaos.display.main is
//     "panel" (nano-144's default "monitor"); the other is the second screen, where the Quick Menu
//     draws over a game. sys.gammaos.display.main_now names it as Nano's Main Screen row reads it:
//     "monitor" or "panel", empty while the screens are not arranged as Dual Screen.
//   - Main Screen (DUAL-2, CU-DUAL-14): nano-144's `cmd display gammaos-main` as the request
//     "dual-main:<args>" (answerMainCommand below). "try panel" makes the built-in screen main for a
//     15 s trial, "keep" keeps it (persist.gammaos.display.main "panel"), "revert" or the trial's end
//     gives the monitor back; "try monitor" makes the monitor main again with no trial. While a launch
//     runs the game holds the main screen's lease, so the main screen is not changed then ("game",
//     which Nano shows as "Close the game to change the main screen").
//     sys.gammaos.display.second, which nano-144's system_server sets to the second screen's display
//     id, is "1" while arranged and "-1" otherwise, so Nano's Main Screen row shows.
// While a game runs arranged so, the module leases the main screen to the game and the second to
// the overlay (kms::planLeases), and gives both back when the launch ends. The arrangement is the
// launch's until then (heldDualArrangement): a monitor that comes meanwhile waits for the game's end.
#pragma once

#include <errno.h>

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/DisplayRoute.h"

namespace thimsy {
namespace session {

// Nano's Cap::DualScreen (nano/platform/linux/Capabilities.cpp).
constexpr const char kKeyDisplayDual[] = "sys.thimsy.display.dual";
// What this boot's first display lease told: "1" leases work on this card, "0" the kernel refused it,
// "" none was needed yet, or the first ones failed for a passing reason (CU-RESTART-6). Read it with
// leasesExpected; modules/DualScreen.h's makeLease writes it.
constexpr const char kKeyDisplayLeases[] = "sys.thimsy.display.leases";
inline bool leasesTried(std::string_view answer) { return answer == "1" || answer == "0"; }
// Whether to count on leases: yes until the kernel has refused one. Whoever then asks for a lease must
// take a refusal, as it must a card that cannot serve its screens.
inline bool leasesExpected(std::string_view answer) { return answer != "0"; }
// Whether a CREATE_LEASE that failed with this errno says that the kernel makes no leases: it does not
// know the call, or the driver has none. EINVAL is also the kernel's word for a set of objects it will
// not take, so it counts only for one screen's plain set (oneScreen), not for both panels in one lease.
// Any other (ENOMEM, EMFILE, EBUSY, EACCES...) is about this moment.
inline bool leaseErrorIsRefusal(int error, bool oneScreen) {
    return error == EOPNOTSUPP || error == ENOTTY || (error == EINVAL && oneScreen);
}
// "<main> <second>" (connector names) while a launch holds the two leases, else "".
constexpr const char kKeyDisplayLeased[] = "sys.thimsy.display.leased";
// nano-144's keys (dual_screen_43_plan.md section 5).
constexpr const char kKeyDisplayMain[] = "persist.gammaos.display.main";
constexpr const char kKeyDisplayMainNow[] = "sys.gammaos.display.main_now";
// The second screen's connector while the screens are arranged as Dual Screen, else "": Nano's home
// lights it beside the main screen (DUAL-1b2, CU-DUAL-9; nano/platform/linux/SecondScreenSeam.cpp).
// The main screen is DisplayRoute's output (core/DisplayRoute.h, from kKeyDisplayMainNow).
constexpr const char kKeyDisplaySecond[] = "sys.thimsy.display.second";
// nano-144's second display id (> 0 while arranged), which Nano's Main Screen row and its signature
// read (NanoScreenChoice.h dualScreenRowsShown).
constexpr const char kKeyDisplaySecondId[] = "sys.gammaos.display.second";
// The trial's seconds: system_server's (`trial panel 15`), which Nano's Keep This Main Screen? counts down.
constexpr int kMainTrialSeconds = 15;
// A device with two built-in panels (DUAL-PANEL-b, CU-DUAL-PANEL-5): the panel Nano lit its menu on
// (Nano's display writes it at its splash), and the other one while the session has arranged them,
// which the overlay lights on its lease over a game.
constexpr const char kKeyDisplayPanelMain[] = "sys.thimsy.display.panel_main";
constexpr const char kKeyDisplayPanelSecond[] = "sys.thimsy.display.panel_second";
// "1" while it has (DUAL-PANEL-b3, CU-DUAL-PANEL-7): Nano's Cap::ControlCenter, the Control Center the
// overlay draws on the bottom panel over a game.
constexpr const char kKeyDisplayPanelsSplit[] = "sys.thimsy.display.panels_split";

// Dual-Stack Display (DUAL-PANEL-c, CU-DUAL-PANEL-8): launch.json's "dual_stack" is "1" for a game on
// Nano's list (persist.gammaos.dualstack.pkgs). On two panels it gets one lease of both; the hook is
// told the lower panel by THIMSY_OUTPUT_BELOW (THIMSY_OUTPUT names the top one) and shows the game
// one screen twice as tall, its top half on the top panel and its bottom half on the other.
constexpr const char kLaunchDualStack[] = "dual_stack";
constexpr const char kEnvOutputBelow[] = "THIMSY_OUTPUT_BELOW";
constexpr const char kMainMonitor[] = "monitor";
constexpr const char kMainPanel[] = "panel";

// A built-in panel's connector: DSI, eDP, LVDS or DPI (the kernel's names, kms::connectorTypeName).
inline bool isPanelConnectorName(std::string_view name) {
    for (const char* p : {"DSI-", "eDP-", "LVDS-", "DPI-"}) {
        if (name.compare(0, std::char_traits<char>::length(p), p) == 0) return true;
    }
    return false;
}

struct DualFacts {
    std::string mode;                          // persist.gammaos.display.mode
    std::string main;                          // the main screen now: persist.gammaos.display.main, or
                                               // "panel" while Main Screen's trial runs
    bool leasesWork = false;                   // leasesExpected(kKeyDisplayLeases)
    bool nanoTwoScreens = false;               // Nano draws its home on two screens (DUAL-1b2)
    std::vector<DisplayOutputSpec> listed;     // device.json's outputs, in its order
    std::map<std::string, bool> connected;     // every connector of /sys/class/drm, by name
    int panels = 1;                            // device.json's panels.count
    std::string mainPanel;                     // the panel Nano's menu is on (kKeyDisplayPanelMain)
};

struct DualArrangement {
    bool cap = false;              // Cap::DualScreen
    bool active = false;           // arranged as Dual Screen now
    std::string mainOutput;        // connector names while active
    std::string secondOutput;
    std::string mainNow;           // "monitor" or "panel" while active, else ""
    std::string why;               // one line for the session's log

    bool operator==(const DualArrangement& o) const {
        return cap == o.cap && active == o.active && mainOutput == o.mainOutput && secondOutput == o.secondOutput &&
               mainNow == o.mainNow;
    }
    bool operator!=(const DualArrangement& o) const { return !(*this == o); }
};

inline DualArrangement chooseDualArrangement(const DualFacts& f) {
    DualArrangement a;
    if (!f.leasesWork) {
        a.why = "display leases do not work here";
        return a;
    }
    if (f.listed.empty()) {
        a.why = "device.json lists no output";
        return a;
    }
    if (!f.nanoTwoScreens) {
        a.why = "Nano does not draw on two screens yet";
        return a;
    }
    a.cap = true;
    if (f.mode != "dual") {
        a.why = "the mode is not dual";
        return a;
    }
    std::string monitor;
    for (const DisplayOutputSpec& o : f.listed) {
        const auto it = f.connected.find(o.connector);
        if (it != f.connected.end() && it->second) {
            monitor = o.connector;
            break;
        }
    }
    if (monitor.empty()) {
        a.why = "dual, but no listed output is connected";
        return a;
    }
    std::string panel;
    for (const auto& kv : f.connected) {
        if (!kv.second || !isPanelConnectorName(kv.first)) continue;
        bool listed = false;
        for (const DisplayOutputSpec& o : f.listed) listed = listed || o.connector == kv.first;
        if (!listed) {
            panel = kv.first;
            break;
        }
    }
    if (panel.empty()) {
        a.why = "dual, but no built-in panel reads connected";
        return a;
    }
    a.active = true;
    const bool panelMain = f.main == kMainPanel;
    a.mainOutput = panelMain ? panel : monitor;
    a.secondOutput = panelMain ? monitor : panel;
    a.mainNow = panelMain ? kMainPanel : kMainMonitor;
    a.why = "dual: " + a.mainOutput + " is the main screen, " + a.secondOutput + " the second";
    return a;
}

// What stands while a game runs: `now` is the rule's answer, `atLaunch` what stood as the game took the
// screen. A game cannot change its screen, and the overlay has the lease of that launch or none, so an
// arrangement goes with an unplug or the mode, but no other one takes its place before the game's end
// (as DisplayRoute holds Nano's output). Otherwise a monitor plugged in beside a game on the built-in
// screen would be named the main screen, and the Quick Menu on that game would ignore the touchscreen.
inline DualArrangement heldDualArrangement(const DualArrangement& now, const DualArrangement& atLaunch,
                                           const std::map<std::string, bool>& connected) {
    if (!now.active || now == atLaunch) return now;
    const auto on = [&connected](const std::string& name) {
        const auto it = connected.find(name);
        return it != connected.end() && it->second;
    };
    if (atLaunch.active && on(atLaunch.mainOutput) && on(atLaunch.secondOutput)) return atLaunch;
    DualArrangement a;
    a.cap = now.cap;
    a.why = "the screens the game started with are gone";
    return a;
}

// A two-panel device's panels, outside Dual Screen (DUAL-PANEL-b, CU-DUAL-PANEL-5): the panel Nano's
// menu is on is the game's, the other the overlay's, as nano-144's RG DS has an app on the top panel
// and the Control Center on the bottom one. Not Dual Screen: no Main Screen, no Cap::DualScreen.
struct PanelArrangement {
    bool active = false;
    std::string mainOutput;    // the game's panel
    std::string secondOutput;  // the overlay's
    std::string why;

    bool operator==(const PanelArrangement& o) const {
        return active == o.active && mainOutput == o.mainOutput && secondOutput == o.secondOutput;
    }
    bool operator!=(const PanelArrangement& o) const { return !(*this == o); }
};

// `dualActive`: Dual Screen is arranged, which keeps its own two screens.
inline PanelArrangement choosePanelArrangement(const DualFacts& f, bool dualActive) {
    PanelArrangement p;
    if (f.panels < 2) {
        p.why = "panels: one built-in panel";
        return p;
    }
    if (dualActive) {
        p.why = "panels: Dual Screen has the screens";
        return p;
    }
    if (!f.leasesWork) {
        p.why = "panels: display leases do not work here";
        return p;
    }
    if (f.mainPanel.empty() || !isPanelConnectorName(f.mainPanel)) {
        p.why = "panels: Nano has not named the panel its menu is on";
        return p;
    }
    const auto main = f.connected.find(f.mainPanel);
    if (main == f.connected.end() || !main->second) {
        p.why = "panels: " + f.mainPanel + " does not read connected";
        return p;
    }
    for (const auto& kv : f.connected) {
        if (!kv.second || kv.first == f.mainPanel || !isPanelConnectorName(kv.first)) continue;
        bool listed = false;
        for (const DisplayOutputSpec& o : f.listed) listed = listed || o.connector == kv.first;
        if (listed) continue;
        p.active = true;
        p.mainOutput = f.mainPanel;
        p.secondOutput = kv.first;
        p.why = "panels: " + p.mainOutput + " is the game's, " + p.secondOutput + " the overlay's";
        return p;
    }
    p.why = "panels: no second built-in panel reads connected";
    return p;
}

// One Main Screen command (the text after "dual-main:"): nano-144's gammaos-main arguments,
// NanoScreenChoice.h mainTryArgs ("try panel", "try monitor game <pkg>"), "keep" and "revert".
struct MainCommand {
    enum class Kind { Try, Keep, Revert, Bad };
    Kind kind = Kind::Bad;
    bool panel = false;   // Try: the built-in screen
    std::string game;     // Try: the game Nano names ("" when none)
};

inline MainCommand parseMainCommand(std::string_view args) {
    std::vector<std::string> w;
    size_t i = 0;
    while (i < args.size()) {
        while (i < args.size() && args[i] == ' ') i++;
        size_t j = i;
        while (j < args.size() && args[j] != ' ') j++;
        if (j > i) w.emplace_back(args.substr(i, j - i));
        i = j;
    }
    MainCommand c;
    if (w.size() == 1 && w[0] == "keep") {
        c.kind = MainCommand::Kind::Keep;
    } else if (w.size() == 1 && w[0] == "revert") {
        c.kind = MainCommand::Kind::Revert;
    } else if ((w.size() == 2 || (w.size() == 4 && w[2] == "game")) && w[0] == "try" &&
               (w[1] == kMainPanel || w[1] == kMainMonitor)) {
        c.kind = MainCommand::Kind::Try;
        c.panel = w[1] == kMainPanel;
        if (w.size() == 4) c.game = w[3];
    }
    return c;
}

// What the module does for a command, and its answer.
struct MainAnswer {
    std::string answer;         // "ok", or "error:<why>" (why: "game", "trial", "dual", "bad request";
                                // the module's own "save": persist could not be stored)
    bool trialStarts = false;   // the built-in screen is main for kMainTrialSeconds
    bool trialEnds = false;     // the trial is over (kept or given back)
    std::string persist;        // persist.gammaos.display.main's new value, "" for none
};

// arranged: the screens are arranged as Dual Screen; trialOpen: a trial runs; launchRuns: a game
// holds the main screen; persisted: persist.gammaos.display.main.
inline MainAnswer answerMainCommand(const MainCommand& c, bool arranged, bool trialOpen, bool launchRuns,
                                    const std::string& persisted) {
    MainAnswer a;
    switch (c.kind) {
        case MainCommand::Kind::Bad:
            a.answer = "error:bad request";
            return a;
        case MainCommand::Kind::Keep:
            if (!trialOpen) {
                a.answer = "error:trial";   // nothing to keep: the trial ended (its time, an unplug)
                return a;
            }
            a.trialEnds = true;
            a.persist = kMainPanel;
            a.answer = "ok";
            return a;
        case MainCommand::Kind::Revert:
            a.trialEnds = trialOpen;
            a.answer = "ok";   // system_server reverts at the trial's end anyway: never refused
            return a;
        case MainCommand::Kind::Try:
            break;
    }
    if (!arranged) {
        a.answer = "error:dual";
        return a;
    }
    if (launchRuns) {
        a.answer = "error:game";   // the game holds the main screen's lease (OQ-MOVES, DUAL-2b)
        return a;
    }
    if (c.panel) {
        if (trialOpen) {
            a.answer = "error:trial";
            return a;
        }
        if (persisted != kMainPanel) a.trialStarts = true;
        a.answer = "ok";
        return a;
    }
    // The monitor, the default: no trial (a trial running is given back).
    a.trialEnds = trialOpen;
    if (persisted == kMainPanel) a.persist = kMainMonitor;
    a.answer = "ok";
    return a;
}

}  // namespace session
}  // namespace thimsy
