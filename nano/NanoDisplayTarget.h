/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The display Nano draws on. Docked (the default): while a monitor is plugged in it
// is Android's display 0 (layer stack 0) and the panel is switched off; unplugged, the panel is
// display 0 again (LogicalDisplayMapper.gammaosArrangeLocked). So the target is the display showing
// layer stack 0, except on a device with two panels, where persist.gammaos.nano.primary_display
// names the panel Nano draws on unless a monitor has display 0. A second screen is another panel:
// beside a panel target, or, in dual screen mode (persist.gammaos.display.mode=dual, where the panel
// stays on beside the monitor), beside a monitor target. In mirror mode the panel stays display 0 and
// the monitor shows layer stack 0 too: the panel is the target and the monitor is never a second
// screen. Pure, so host tests can use it; NanoDisplayTargetSf.h gathers the displays from
// SurfaceFlinger.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace android {
namespace nanodisplay {

// The layer stack DisplayManager gives a display it blanks or switches off.
constexpr uint32_t kBlankLayerStack = UINT32_MAX;

struct Display {
    uint64_t id = 0;            // physical display id
    int port = 0;
    bool hasLayerStack = false; // SurfaceFlinger reported its state
    uint32_t layerStack = 0;
    bool internal = true;       // a built-in panel, not a monitor
    // A monitor SurfaceFlinger still lists after it was unplugged: its connector reads disconnected.
    // Unplugged while the device slept, SurfaceFlinger can hear of it only after the wake. It is
    // neither a panel nor a monitor in use (isGhostMonitor), and nothing is drawn on it.
    bool ghost = false;
};

struct Choice {
    int target = -1;      // index into the displays; -1 when there are none
    int second = -1;      // a second panel to draw on, -1 for none
    int blankSecond = -1; // dual screen mode: the panel beside the monitor while it shows nothing
    bool monitor = false; // the target is a monitor (the touchscreen belongs to the second, if any)
    bool shown = false;   // a display shows layer stack 0 (none while the screens are off)
    // Dual screen mode with the panel as the main screen (display 0, the target): the monitor beside
    // it, the second screen. Nano draws nothing there (Android's apps do); also for a moment at a
    // plug-in, before the monitor takes display 0.
    int secondMonitor = -1;
    // A monitor that is gone is still listed (Display::ghost). Dual screen is judged by the displays
    // that are there; with the monitor gone and the panel not yet display 0, the panel is the target.
    bool ghost = false;
};

Choice choose(const std::vector<Display>& displays, int primaryPort, bool dualMode = false);

// The display Nano's second-screen surfaces go on (swaproles49). Beside a monitor target it is the
// panel (c.second). With the built-in screen as the main screen (panelIsMain: system_server's
// sys.gammaos.display.main_now is "panel") it is the monitor beside it (c.secondMonitor): the roles are
// the same, only the screens are exchanged. index -1: no second screen to draw on; monitor: it is the
// monitor, which has no touchscreen.
struct SecondScreen {
    int index = -1;
    bool monitor = false;
};
SecondScreen secondScreen(const Choice& c, bool panelIsMain);

// Whether Nano's layer moves from the layer stack it is on (applied) to the one its display has now
// (shown). Not to a blanked one: on a device with two panels (the RG DS) the other panel can show layer
// stack 0 while Nano's is still blanked, for a moment around sleep. A layer that stays where it is shows
// as soon as its panel does; one on kBlankLayerStack is on no screen until Nano's next look.
bool followStack(uint32_t applied, uint32_t shown);

// The second screen's surface is made at the size its display has when it is made (WindowManager's
// layer stack size). When the screens exchange roles the display's id passes to the other device, and
// for a moment its size is still the old device's: the monitor beside the built-in screen was given a
// square surface, drawn in a corner of it (dualcrash52). So the surface follows the display: it is
// made again once the display shows a size other than the surface's, and shows the same one on two
// looks in a row (the size settles after a change, and a look in the middle of it would make the
// surface at a size that is gone again). All sizes are in pixels; a size of 0 or less is not known yet.
bool secondSurfaceStale(int createdW, int createdH, int shownW, int shownH, int seenW, int seenH);

// A display SurfaceFlinger reports is a monitor, as system_server decides it
// (GammaosScreenArrangement.externalIsMonitor): one the composer calls external while a DisplayPort
// or HDMI connector has a monitor, and, on a device with two panels (where the composer calls the
// second panel external too), only one whose EDID names it.
bool isMonitor(bool external, bool connectorConnected, bool hasProductInfo, bool twoPanels);

// A display SurfaceFlinger lists that is a monitor no longer there: external, and not a monitor in use
// (isMonitor) nor, on a device with two panels, the second panel (an external one without an EDID).
// Unplugging a monitor while the device sleeps leaves it listed until SurfaceFlinger processes the
// hotplug after the wake; read as a built-in panel it would be a screen Nano draws on, with the real
// panel its second screen.
bool isGhostMonitor(bool external, bool connectorConnected, bool hasProductInfo, bool twoPanels);

// sys.gammaos.dock.ghost: the physical display system_server removed as a monitor whose dock went while
// the Cube slept (GammaosDockGhost.GHOST_PROP). SurfaceFlinger still lists it and its connector still
// reads connected, so isGhostMonitor alone does not see it (review 52).
constexpr const char* kDockGhostProp = "sys.gammaos.dock.ghost";
// PROP names display ID (a decimal physical display id).
bool ghostNamed(const char* prop, uint64_t id);

// Where nano-rescue's layer (the CPU Quick Menu, PLAN.md section 4.4) goes: the target's layer stack
// (the main screen: the monitor while it has display 0, docked or dual screen; the panel otherwise; in
// mirror mode the panel's, which the monitor shows too), never a blanked one (kBlankLayerStack), where
// nothing would show it. While the target shows nothing (asleep, or blanked half way through a
// switch) the layer stays on the screen it is on; a layer on none yet goes on layer stack 0, which
// whichever display is the main screen next shows. uiOnPanel: Nano's own UI is up on the panel beside
// the monitor (dual screen, the overlay says so): the CPU Quick Menu goes there too, over it, so both
// Quick Menus are on the same screen.
struct LayerPlace {
    int display = -1;     // the display whose size the layer takes (-1: none)
    uint32_t layerStack = 0;
    bool keep = false;    // leave the layer where it is
};
LayerPlace rescuePlace(const std::vector<Display>& displays, const Choice& c, bool placed, uint32_t placedStack,
                       bool uiOnPanel = false);
// uiOnPanel also covers the swapped arrangement (swaproles49): the panel is the target and Nano's UI is
// up on the monitor beside it (c.secondMonitor), so the CPU Quick Menu goes there too.

// Dual screen mode: what Nano shows, for where its UI draws.
struct UiState {
    bool overGame = false;      // the overlay is up over a running game
    bool media = false;         // a video, photo, PDF, music or ES-DE media viewer is up
    bool menu = false;          // the Quick Menu, Applications, the button map or the ES-DE menu
    bool settingsOpen = false;  // inside Nano's settings (past the Settings category itself)
    // The UI would be touch-only there: it ignores the pad (NanoMenu::mDualTouchOnly, set when a game
    // or app on the main screen keeps the controller; NanoOverlayPause.h raiseTreatment).
    bool touchOnly = false;
};

// The UI draws on the panel beside the monitor: over a game always (the game keeps the monitor),
// else for the menus and settings; media and the home stay on the monitor. Owner rule 2026-12-10:
// the controller never has focus on the second screen, so only a UI that ignores the pad (touchOnly)
// draws there, with the dock notice excepted. A menu that needs the pad (the home's Quick Menu and
// settings, with nothing on the main screen; the controller view) draws on the main screen as it
// does on a single screen.
bool uiOnPanel(const UiState& s);

// Where a touchscreen's touches go (mainscr, 2026-12-09). With the monitor as the main screen the
// built-in screen is a touchscreen beside it. Its touches are Nano's when the UI is on it (kPrimary,
// the usual path), or when Nano's own pass draws touch zones on it while the UI stays on the monitor
// (kPanel: the ES-DE game list beside the monitor's system view). Otherwise the panel is off or shows
// another app, which takes the touch itself (kIgnore). panelZonesLive is what the panel pass really
// registered in its last frame, so the route follows what is drawn and heals itself.
// secondIsMonitor (swaproles49): the built-in screen is the main screen and the monitor the second. The
// touchscreen is the main screen's then, so with Nano's UI on the monitor (which has no touchscreen)
// its touches go to the game on the main screen: kIgnore.
enum class TouchRoute { kIgnore, kPrimary, kPanel };
TouchRoute touchRoute(bool targetMonitor, bool uiOnPanel, bool panelZonesLive, bool secondIsMonitor = false);

// The dock notices (build 44, item docknotice2) show on the Cube's own screen. Docked with a monitor
// as display 0 the panel is off, so Nano asks system_server for it: kPanelNoticeProp "1" makes docked
// mode arrange the screens as mirror mode does (GammaosScreenArrangement.PANEL_NOTICE_PROP), and the
// panel is display 0 and Nano's target until Nano clears it. Dual Screen and mirror mode already have
// the panel on.
constexpr const char* kPanelNoticeProp = "sys.gammaos.display.panel_notice";

// Whether Nano asks for the panel now: a notice is up, Nano's home is in front (not a game or an app),
// the mode is docked, and Nano's target is a monitor with the panel off, or Nano asked already (the
// panel is then its target, so panelsOff is false).
bool panelForNotice(bool noticeUp, bool homeInFront, bool dockedMode, bool panelsOff, bool asked);

// How system_server has the screens arranged now, as LogicalDisplayMapper last applied it
// (GammaosScreenArrangement.ARRANGED_PROP): "docked", "dual" or "mirror" while a monitor is in, empty
// with none. Its mode watch applies kPanelNoticeProp and a mode switch up to a second after they are
// set (review44 round 1), so a launch right after a notice closes, or one that gives the panel back,
// would start a game on display 0 while it is still the panel and then move it to the monitor.
constexpr const char* kArrangedProp = "sys.gammaos.display.arranged";

// The screens are arranged as asked: as mirror mode for docked mode with the panel asked for a notice,
// else as the mode (persist.gammaos.display.mode: "dual", "mirror", anything else docked). Nothing to
// wait for with no monitor (arranged empty).
bool arrangedAsAsked(const char* mode, bool panelAsked, const char* arranged);

// A launch waits for that at most this long (the mode watch polls each second).
constexpr int64_t kArrangeWaitMs = 3000;

}  // namespace nanodisplay
}  // namespace android
