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
//   - arranged as Dual Screen (the DualScreen module's sys.gammaos.display.main_now, core/DualScreen.h),
//     on the main screen: the listed output when it is "monitor", the panel when it is "panel", never
//     docked; the second screen is the DualScreen module's sys.thimsy.display.second (DUAL-1b2);
//   - else on the panel ("panel"). Mirror is not done on Linux yet (MIRROR): its row is hidden, and a
//     "mirror", or a "dual" while the screens are not arranged as Dual Screen (CU-DISP-OUT-2), carried
//     over from an Android settings file leaves Nano on the panel, as the brief has it.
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
// The DRM facts alone, for Nano's ghost-on-wake rule (NanoDockState.h, SYNC54 slice 6): the
// listed outputs whose connector reads connected, comma-joined in device.json's order, "-"
// for none (an empty value is "not published"). The session supplies facts; Nano judges
// whether a monitor it still names is a ghost.
constexpr const char kKeyDisplayConnected[] = "sys.thimsy.display.connected";
// Written by Nano (its Linux Display): what it shows on now (for the log and the tests), and its ask
// for the panel.
constexpr const char kKeyDisplayShown[] = "sys.thimsy.display.shown";
constexpr const char kKeyDisplayPanelNotice[] = "sys.thimsy.display.panel_notice";
// kKeyDisplayDocked ("sys.thimsy.display.docked") is AudioRoute.h's.
constexpr const char kDisplayPanel[] = "panel";

// The time a hotplug is left to settle before the connectors are read: dw-hdmi's hot-plug line
// bounces as a plug goes in, and a TV takes a moment to answer. device.json's outputs.settle_ms
// replaces it. TODO(Phase 0, DISP-OUT): measure on each ARC (udevadm monitor -k -s drm while plugging
// a TV: the HOTPLUG uevents' spacing, and when status first reads connected).
constexpr int kDisplaySettleMs = 1000;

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
    std::string dualMain;                          // sys.gammaos.display.main_now: "monitor", "panel" or ""
};

struct DisplayRoute {
    bool docked = false;
    std::string output = kDisplayPanel;   // a connector name, or "panel"
    bool hdmi = false;
    bool external = false;
    std::vector<std::string> connectedListed;   // the facts: listed outputs reading connected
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
            r.connectedListed.push_back(o.connector);
            if (candidate.empty()) candidate = o.connector;
        }
    }
    if (candidate.empty()) {
        r.why = "no listed output is connected";
        return r;
    }
    if (f.mode == "dual" && (f.dualMain == "monitor" || f.dualMain == "panel")) {
        if (f.dualMain == "monitor") r.output = candidate;
        r.why = "dual screen: " + (f.dualMain == "monitor" ? candidate : std::string("the panel")) +
                " is the main screen";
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

}  // namespace session
}  // namespace thimsy
