// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Dual Screen with a monitor (DUAL-1; DECISIONS.md OQ-LEASES, OQ-MOVES, CU-DUAL): whether the
// screens are arranged as Dual Screen, which is the main screen, and the capability Nano's Dual
// Screen Mode row follows. Pure, header-only: the DualScreen module (modules/DualScreen.cpp) reads
// the keys, device.json and the connectors and passes them in.
//
// The rule, nano-144's (dual_screen_plan.md, dual_screen_43_plan.md section 5) on Linux's terms:
//   - Cap::DualScreen (sys.thimsy.display.dual "1") while display leases work on this card (the
//     module's probe: it took the card's master, made a lease and revoked it), device.json lists an
//     output, and Nano can draw its home on two screens. OQ-LEASES: leases are the Linux way to
//     give the game one screen and the Quick Menu the other, so without them the row stays hidden.
//   - The screens are arranged as Dual Screen while the capability holds, persist.gammaos.display.mode
//     is "dual", an output device.json lists reads connected (the first, in its order) and so does a
//     built-in panel (the first connected DSI, eDP, LVDS or DPI connector that device.json does not
//     list as an output).
//   - The main screen, where games run, is the monitor unless persist.gammaos.display.main is
//     "panel" (nano-144's default "monitor"); the other is the second screen, where the Quick Menu
//     draws over a game. sys.gammaos.display.main_now names it as Nano's Main Screen row reads it:
//     "monitor" or "panel", empty while the screens are not arranged as Dual Screen.
// While a game runs arranged so, the module leases the main screen to the game and the second to
// the overlay (kms::planLeases), and gives both back when the launch ends.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "core/DisplayRoute.h"

namespace thimsy {
namespace session {

// Nano's Cap::DualScreen (nano/platform/linux/Capabilities.cpp).
constexpr const char kKeyDisplayDual[] = "sys.thimsy.display.dual";
// The module's probe: "1" leases work on this card, "0" they do not, "" not tried yet (Nano held
// the card since the session started). For the log, the tests and DUAL-PANEL.
constexpr const char kKeyDisplayLeases[] = "sys.thimsy.display.leases";
// "<main> <second>" (connector names) while a launch holds the two leases, else "".
constexpr const char kKeyDisplayLeased[] = "sys.thimsy.display.leased";
// nano-144's keys (dual_screen_43_plan.md section 5).
constexpr const char kKeyDisplayMain[] = "persist.gammaos.display.main";
constexpr const char kKeyDisplayMainNow[] = "sys.gammaos.display.main_now";
// The second screen's connector while the screens are arranged as Dual Screen, else "": Nano's home
// lights it beside the main screen (DUAL-1b2, CU-DUAL-9; nano/platform/linux/SecondScreenSeam.cpp).
// The main screen is DisplayRoute's output (core/DisplayRoute.h, from kKeyDisplayMainNow).
constexpr const char kKeyDisplaySecond[] = "sys.thimsy.display.second";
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
    std::string main;                          // persist.gammaos.display.main
    bool leasesWork = false;                   // the module's probe
    bool nanoTwoScreens = false;               // Nano draws its home on two screens (DUAL-1b2)
    std::vector<DisplayOutputSpec> listed;     // device.json's outputs, in its order
    std::map<std::string, bool> connected;     // every connector of /sys/class/drm, by name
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

}  // namespace session
}  // namespace thimsy
