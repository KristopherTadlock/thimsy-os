// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Docked output (FEATURE-GAPS D-2, D-10; DECISIONS.md CU-DISP-OUT; linux/docs/session.md "Docked
// output"): where Nano shows, decided by thimsy-session and published for Nano, the sound card choice
// (AudioRoute.h) and the game's launch. Pure, header-only: the DisplayRoute module
// (modules/DisplayRoute.cpp) reads the connectors, the keys and device.json and passes them in.
//
// The rule, Android's Docked mode written again from its documented behaviour (dual_screen_plan.md,
// OWNER_DECISIONS_44 docknotice2; I5: no code from Nano):
//   - docked while persist.gammaos.display.mode is docked (unset, or any value but "dual" and
//     "mirror", as Android's LogicalDisplayMapper reads it) and an output device.json lists
//     (outputs.external, in its order) reads "connected" in /sys/class/drm/card<N>-<name>/status;
//   - docked, Nano shows on that output alone, the panel off; while Nano asks for the panel for a
//     dock notice (sys.thimsy.display.panel_notice "1"), on the panel instead, still docked (Android
//     keeps the mode Docked and arranges the screens as mirror mode for the notice);
//   - else on the panel ("panel"). Dual Screen and Mirror are not done on Linux yet (DUAL-1, MIRROR):
//     their rows are hidden, and a "dual" or "mirror" carried over from an Android settings file
//     leaves Nano on the panel, as the brief has it (CU-DISP-OUT-2).
// What the module publishes: sys.thimsy.display.docked ("1" or "0"), .output (the connector name or
// "panel"), .hdmi ("1" while any HDMI connector reads connected, listed or not) and .external ("1"
// when device.json lists an output: Nano's Cap::ExternalDisplay).
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace thimsy {
namespace session {

constexpr const char kKeyDisplayMode[] = "persist.gammaos.display.mode";
constexpr const char kKeyDisplayOutput[] = "sys.thimsy.display.output";
constexpr const char kKeyDisplayHdmi[] = "sys.thimsy.display.hdmi";
constexpr const char kKeyDisplayExternal[] = "sys.thimsy.display.external";
// Written by Nano (its Linux Display): what it shows on now, and its ask for the panel.
constexpr const char kKeyDisplayShown[] = "sys.thimsy.display.shown";
constexpr const char kKeyDisplayPanelNotice[] = "sys.thimsy.display.panel_notice";
// kKeyDisplayDocked ("sys.thimsy.display.docked") is AudioRoute.h's.
constexpr const char kDisplayPanel[] = "panel";

// The time a hotplug is left to settle before the connectors are read: dw-hdmi's hot-plug line
// bounces as a plug goes in, and a TV takes a moment to answer. device.json's outputs.settle_ms
// replaces it. TODO(Phase 0, DISP-OUT): measure on each ARC (udevadm monitor -k -s drm while plugging
// a TV: the HOTPLUG uevents' spacing, and when status first reads connected).
constexpr int kDisplaySettleMs = 1000;

// After Nano gives the panel back from a dock notice, the restart onto the monitor waits this long:
// Nano's dockArrangeWaiting (kArrangeWaitMs, 3 s, NanoDisplayTarget.h) and a second. A launch that
// gave the panel back waits up to 3 s for the screens, then goes on and stops Nano's display; the
// restart is then not asked, and the Nano after the game reads the output itself (CU-DISP-OUT-11).
constexpr int kDisplayGiveBackWaitMs = 4000;

// One output device.json lists (outputs.external[]).
struct DisplayOutputSpec {
    std::string connector;   // the DRM connector's name, without "card<N>-": "HDMI-A-1"
    std::string kind;        // "hdmi" (TYPEC adds "dp")
};

// What the module read.
struct DisplayFacts {
    std::string mode;                              // persist.gammaos.display.mode
    std::vector<DisplayOutputSpec> listed;         // device.json's outputs, in its order
    std::map<std::string, bool> connected;         // every connector of /sys/class/drm, by name
    bool panelNotice = false;                      // sys.thimsy.display.panel_notice is "1"
};

struct DisplayRoute {
    bool docked = false;
    std::string output = kDisplayPanel;   // a connector name, or "panel"
    bool hdmi = false;
    bool external = false;
    std::string why;                      // one line for the session's log

    bool operator==(const DisplayRoute& o) const {
        return docked == o.docked && output == o.output && hdmi == o.hdmi && external == o.external;
    }
    bool operator!=(const DisplayRoute& o) const { return !(*this == o); }
};

// The mode is docked: anything but "dual" and "mirror" (compared as stored, as Android does).
inline bool displayModeDocked(std::string_view mode) { return mode != "dual" && mode != "mirror"; }

// A /sys/class/drm entry's connector name: "card0-HDMI-A-1" gives "HDMI-A-1"; "" for an entry that is
// no connector ("card0", "renderD128", "version").
inline std::string drmConnectorOfEntry(std::string_view entry) {
    if (entry.size() < 6 || entry.compare(0, 4, "card") != 0) return {};
    size_t i = 4;
    while (i < entry.size() && entry[i] >= '0' && entry[i] <= '9') i++;
    if (i == 4 || i >= entry.size() || entry[i] != '-' || i + 1 >= entry.size()) return {};
    return std::string(entry.substr(i + 1));
}

// An HDMI connector's name ("HDMI-A-1", "HDMI-B-1").
inline bool isHdmiConnectorName(std::string_view name) { return name.compare(0, 5, "HDMI-") == 0; }

inline DisplayRoute chooseDisplayRoute(const DisplayFacts& f) {
    DisplayRoute r;
    r.external = !f.listed.empty();
    for (const auto& kv : f.connected) {
        if (kv.second && isHdmiConnectorName(kv.first)) r.hdmi = true;
    }
    if (!r.external) {
        r.why = "device.json lists no output";
        return r;
    }
    std::string candidate;
    for (const DisplayOutputSpec& o : f.listed) {
        const auto it = f.connected.find(o.connector);
        if (it != f.connected.end() && it->second) {
            candidate = o.connector;
            break;
        }
    }
    if (candidate.empty()) {
        r.why = "no listed output is connected";
        return r;
    }
    if (!displayModeDocked(f.mode)) {
        r.why = candidate + " is connected, but the mode is " + f.mode + " (not done on Linux yet): the panel";
        return r;
    }
    r.docked = true;
    if (f.panelNotice) {
        r.why = "docked on " + candidate + ", the panel lit for a dock notice";
        return r;
    }
    r.output = candidate;
    r.why = "docked on " + candidate;
    return r;
}

// Whether the session should start Nano again so it shows on the route's output: Nano runs, no game
// runs (a plug-in during a game keeps the game's output; Nano follows when the game ends), the device
// is awake, Nano is not busy with work a restart would lose (the first-run setup, an OTA), Nano has
// said what it shows (shown, "" until its first splash: it then reads the output itself) and that
// differs, and the session has not asked already for this output (a Nano that could not light it
// shows the panel; asking again would loop).
struct DisplayRestartFacts {
    bool nanoRunning = false;
    bool gameRunning = false;
    bool asleep = false;
    bool busy = false;        // sys.gammaos.nano.setup_active or .ota_busy is "1"
    std::string shown;        // sys.thimsy.display.shown
    std::string askedFor;     // the output the last restart was asked for ("" none)
};

inline bool displayRestartWanted(const DisplayRoute& route, const DisplayRestartFacts& f) {
    if (!f.nanoRunning || f.gameRunning || f.asleep || f.busy || f.shown.empty()) return false;
    if (f.shown == route.output) return false;
    return f.askedFor != route.output;
}

}  // namespace session
}  // namespace thimsy
