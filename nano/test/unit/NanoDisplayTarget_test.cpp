// The display Nano draws on (NanoDisplayTarget): a monitor as display 0 takes over,
// and a second screen is another panel, beside the monitor only in dual screen mode.

#include <gtest/gtest.h>

#include <vector>

#include "NanoDisplayTarget.h"

using namespace android::nanodisplay;

namespace {

Display panel(uint64_t id, int port, int stack) {
    Display d;
    d.id = id;
    d.port = port;
    d.hasLayerStack = stack >= 0;
    d.layerStack = stack >= 0 ? (uint32_t)stack : 0;
    d.internal = true;
    return d;
}

Display monitor(uint64_t id, int port, int stack) {
    Display d = panel(id, port, stack);
    d.internal = false;
    return d;
}

// Its state reported, its layer stack blanked: panel() and monitor() take a negative stack for no state at all.
Display switchedOff(Display d) {
    d.hasLayerStack = true;
    d.layerStack = kBlankLayerStack;
    return d;
}

}  // namespace

TEST(DisplayTarget, NoDisplays) {
    const Choice c = choose({}, 0);
    EXPECT_EQ(-1, c.target);
    EXPECT_EQ(-1, c.second);
    EXPECT_FALSE(c.monitor);
}

TEST(DisplayTarget, PanelAlone) {
    const Choice c = choose({panel(1, 0, 0)}, 0);
    EXPECT_EQ(0, c.target);
    EXPECT_EQ(-1, c.second);
    EXPECT_FALSE(c.monitor);
}

TEST(DisplayTarget, MonitorPluggedInTakesOver) {
    // The panel switched off on its new layer stack, the monitor on layer stack 0.
    const Choice c = choose({panel(1, 0, 2), monitor(2, 1, 0)}, 0);
    EXPECT_EQ(1, c.target);
    EXPECT_TRUE(c.monitor);
    EXPECT_EQ(-1, c.second);   // never the panel while a monitor is in use
}

TEST(DisplayTarget, MonitorNotYetDisplay0) {
    // Just connected, before the swap: still the panel.
    const Choice c = choose({panel(1, 0, 0), monitor(2, 1, 1)}, 0);
    EXPECT_EQ(0, c.target);
    EXPECT_FALSE(c.monitor);
    EXPECT_EQ(-1, c.second);   // a monitor is never a second screen
}

TEST(DisplayTarget, NoStatesYetIsTheFirstDisplay) {
    const Choice c = choose({panel(1, 0, -1), monitor(2, 1, -1)}, 0);
    EXPECT_EQ(0, c.target);
    EXPECT_FALSE(c.monitor);
}

TEST(DisplayTarget, TwoPanelsPortRuleAndSecondScreen) {
    // A dual-screen device drawing on port 1, which DisplayManager made display 2.
    const Choice c = choose({panel(10, 0, 0), panel(11, 1, 2)}, 1);
    EXPECT_EQ(1, c.target);
    EXPECT_EQ(0, c.second);
    EXPECT_FALSE(c.monitor);
    // Port 0: the panel showing display 0, the other as the second screen.
    const Choice d = choose({panel(10, 0, 0), panel(11, 1, 2)}, 0);
    EXPECT_EQ(0, d.target);
    EXPECT_EQ(1, d.second);
}

TEST(DisplayTarget, TwoPanelsAndAMonitor) {
    const Choice c = choose({panel(10, 0, 3), panel(11, 1, 4), monitor(12, 2, 0)}, 1);
    EXPECT_EQ(2, c.target);
    EXPECT_TRUE(c.monitor);
    EXPECT_EQ(-1, c.second);
}

TEST(DisplayTarget, PortNamingAMonitorIsIgnored) {
    const Choice c = choose({panel(10, 0, 0), monitor(12, 2, 1)}, 2);
    EXPECT_EQ(0, c.target);
    EXPECT_FALSE(c.monitor);
}

TEST(DisplayTarget, DualScreenPanelBesideTheMonitor) {
    const Choice c = choose({panel(1, 0, 2), monitor(2, 1, 0)}, 0, true);
    EXPECT_EQ(1, c.target);
    EXPECT_TRUE(c.monitor);
    EXPECT_EQ(0, c.second);
    // Before the swap the panel is still the target, and the monitor is never a second screen.
    const Choice d = choose({panel(1, 0, 0), monitor(2, 1, 1)}, 0, true);
    EXPECT_EQ(0, d.target);
    EXPECT_FALSE(d.monitor);
    EXPECT_EQ(-1, d.second);
    // Unplugged: the panel alone.
    const Choice e = choose({panel(1, 0, 0)}, 0, true);
    EXPECT_EQ(0, e.target);
    EXPECT_EQ(-1, e.second);
}

// The panel as dual screen mode's main screen: it is display 0 and Nano's target, with its touch;
// the monitor beside it is the second screen, where Nano draws nothing.
TEST(DisplayTarget, DualScreenPanelAsTheMainScreen) {
    const Choice c = choose({panel(1, 0, 0), monitor(2, 1, 3)}, 0, true);
    EXPECT_EQ(0, c.target);
    EXPECT_FALSE(c.monitor);
    EXPECT_EQ(-1, c.second);
    EXPECT_EQ(1, c.secondMonitor);
    // The monitor as the main screen: no second monitor.
    EXPECT_EQ(-1, choose({panel(1, 0, 3), monitor(2, 1, 0)}, 0, true).secondMonitor);
    // A monitor blanked or not yet reported is no second screen.
    Display blanked = monitor(2, 1, 0);
    blanked.layerStack = kBlankLayerStack;
    EXPECT_EQ(-1, choose({panel(1, 0, 0), blanked}, 0, true).secondMonitor);
    EXPECT_EQ(-1, choose({panel(1, 0, 0), monitor(2, 1, -1)}, 0, true).secondMonitor);
    // Docked and mirror mode never have one: the monitor mirrors layer stack 0 or is switched off.
    EXPECT_EQ(-1, choose({panel(1, 0, 0), monitor(2, 1, 3)}, 0).secondMonitor);
    EXPECT_EQ(-1, choose({panel(1, 0, 0), monitor(2, 1, 0)}, 0, true).secondMonitor);
}

TEST(DisplayTarget, DualScreenWaitsForThePanel) {
    // Docked to dual: the monitor has layer stack 0 and the panel is still blanked.
    Display blanked = panel(1, 0, 0);
    blanked.layerStack = kBlankLayerStack;
    const Choice c = choose({blanked, monitor(2, 1, 0)}, 0, true);
    EXPECT_EQ(1, c.target);
    EXPECT_TRUE(c.monitor);
    EXPECT_EQ(-1, c.second);
    EXPECT_EQ(0, c.blankSecond);
    EXPECT_EQ(-1, choose({panel(1, 0, -1), monitor(2, 1, 0)}, 0, true).second);   // no state yet
    const Choice on = choose({panel(1, 0, 2), monitor(2, 1, 0)}, 0, true);
    EXPECT_EQ(0, on.second);
    EXPECT_EQ(-1, on.blankSecond);
    EXPECT_EQ(-1, choose({blanked, monitor(2, 1, 0)}, 0).blankSecond);   // docked: no second screen
}

TEST(DisplayTarget, DualScreenTwoPanelsUsesThePrimaryPanel) {
    const Choice c = choose({panel(10, 0, 3), panel(11, 1, 4), monitor(12, 2, 0)}, 1, true);
    EXPECT_EQ(2, c.target);
    EXPECT_EQ(1, c.second);
    const Choice d = choose({panel(10, 0, 3), panel(11, 1, 4), monitor(12, 2, 0)}, 0, true);
    EXPECT_EQ(0, d.second);
}

TEST(DisplayTarget, MirrorKeepsThePanel) {
    // Both show layer stack 0; the panel is the target whichever SurfaceFlinger lists first.
    const Choice c = choose({monitor(2, 1, 0), panel(1, 0, 0)}, 0);
    EXPECT_EQ(1, c.target);
    EXPECT_FALSE(c.monitor);
    EXPECT_EQ(-1, c.second);   // the monitor is never a second screen
    EXPECT_TRUE(c.shown);
    const Choice d = choose({panel(1, 0, 0), monitor(2, 1, 0)}, 0);
    EXPECT_EQ(0, d.target);
    EXPECT_EQ(-1, d.second);
    // Two panels: the other panel is still the second screen.
    const Choice e = choose({monitor(12, 2, 0), panel(10, 0, 0), panel(11, 1, 2)}, 0);
    EXPECT_EQ(1, e.target);
    EXPECT_EQ(2, e.second);
}

TEST(DisplayTarget, UiOnThePanel) {
    UiState s;
    s.touchOnly = true;           // the UI ignores the pad (a game on the main screen keeps it)
    EXPECT_FALSE(uiOnPanel(s));   // the home: the monitor
    s.menu = true;
    EXPECT_TRUE(uiOnPanel(s));
    s.menu = false;
    s.settingsOpen = true;
    EXPECT_TRUE(uiOnPanel(s));
    s.media = true;               // media from a menu: the monitor
    EXPECT_FALSE(uiOnPanel(s));
    s.overGame = true;            // over a game: the panel, the game keeps the monitor
    EXPECT_TRUE(uiOnPanel(s));
}

// Owner rule 2026-12-10: the controller never has focus on the second screen. A UI the pad would drive
// never draws there: the home's menus, settings, and the controller view stay on the main screen.
TEST(DisplayTarget, ThePadNeverDrivesTheSecondScreen) {
    UiState s;                    // touchOnly is false: the UI takes the pad
    s.menu = true;
    EXPECT_FALSE(uiOnPanel(s));   // Quick Menu / Applications / the ES-DE menu at the home
    s.menu = false;
    s.settingsOpen = true;
    EXPECT_FALSE(uiOnPanel(s));
    s.overGame = true;            // over a game, but with the pad (the controller view)
    EXPECT_FALSE(uiOnPanel(s));
    s.touchOnly = true;           // the same UI, touch-only: the panel
    EXPECT_TRUE(uiOnPanel(s));
    // The dock notice is no exception: the pad closes it, so it is not drawn on the second screen.
    UiState n;
    n.menu = true;
    EXPECT_FALSE(uiOnPanel(n));
}

TEST(DisplayTarget, ScreensOff) {
    // Asleep, DisplayManager blanks every display's layer stack: nothing to follow.
    const Choice c = choose({panel(1, 0, -1), monitor(2, 1, -1)}, 0, true);
    EXPECT_FALSE(c.shown);
    EXPECT_TRUE(choose({panel(1, 0, 2), monitor(2, 1, 0)}, 0, true).shown);
    // As SurfaceFlinger reports it: every layer stack blank.
    Display p = panel(1, 0, 0), m = monitor(2, 1, 0);
    p.layerStack = m.layerStack = kBlankLayerStack;
    EXPECT_FALSE(choose({p, m}, 0, true).shown);
}

TEST(DisplayTarget, WhatIsAMonitor) {
    // One panel: an external display while a connector has a monitor, EDID or not.
    EXPECT_TRUE(isMonitor(true, true, true, false));
    EXPECT_TRUE(isMonitor(true, true, false, false));
    EXPECT_FALSE(isMonitor(true, false, true, false));   // nothing on the connector
    EXPECT_FALSE(isMonitor(false, true, true, false));   // the panel
    // Two panels: the second panel the composer calls external has no EDID.
    EXPECT_FALSE(isMonitor(true, true, false, true));
    EXPECT_TRUE(isMonitor(true, true, true, true));
}

TEST(DisplayTarget, PanelForADockNotice) {
    // Docked, Nano's home on a monitor with the panel off: a notice asks for the panel.
    EXPECT_TRUE(panelForNotice(true, true, true, true, false));
    // Asked: the panel is the target now (panelsOff false). Nano keeps asking while the notice is up.
    EXPECT_TRUE(panelForNotice(true, true, true, false, true));
    // Asked and not arranged yet (system_server takes up to a second): the panel is still off. Still asked.
    EXPECT_TRUE(panelForNotice(true, true, true, true, true));
    // The notice closed or no longer true, a game or an app in front: no more.
    EXPECT_FALSE(panelForNotice(false, true, true, false, true));
    EXPECT_FALSE(panelForNotice(true, false, true, false, true));
    EXPECT_FALSE(panelForNotice(true, false, true, true, false));
    // The panel is on already (no monitor, Dual Screen, mirror mode): nothing to ask.
    EXPECT_FALSE(panelForNotice(true, true, true, false, false));
    EXPECT_FALSE(panelForNotice(true, true, false, true, false));
    EXPECT_FALSE(panelForNotice(true, true, false, false, true));
}

TEST(DisplayTarget, ALaunchWaitsForTheArrangement) {
    // review44 round 1: system_server arranges the screens up to a second after the ask changes.
    // No monitor: nothing to wait for.
    EXPECT_TRUE(arrangedAsAsked("docked", false, ""));
    EXPECT_TRUE(arrangedAsAsked("docked", true, ""));
    // Docked, a notice on the panel: mirror until the ask goes.
    EXPECT_TRUE(arrangedAsAsked("docked", true, "mirror"));
    EXPECT_FALSE(arrangedAsAsked("docked", true, "docked"));      // asked, not arranged yet
    // The notice closed (or a launch gave the panel back): docked again, a second later.
    EXPECT_FALSE(arrangedAsAsked("docked", false, "mirror"));
    EXPECT_TRUE(arrangedAsAsked("docked", false, "docked"));
    // An unknown or unset mode is docked, as system_server reads it.
    EXPECT_TRUE(arrangedAsAsked("", false, "docked"));
    EXPECT_TRUE(arrangedAsAsked("bogus", true, "mirror"));
    // Dual Screen and mirror mode ignore the ask; a switch is waited for too.
    EXPECT_TRUE(arrangedAsAsked("dual", true, "dual"));
    EXPECT_TRUE(arrangedAsAsked("mirror", false, "mirror"));
    EXPECT_FALSE(arrangedAsAsked("dual", false, "docked"));
    EXPECT_FALSE(arrangedAsAsked("docked", false, "dual"));
    EXPECT_GE(kArrangeWaitMs, 2000);   // longer than the mode watch's second
}

// nano-rescue's layer (the CPU Quick Menu): the screen that shows now, never a blanked one.
TEST(DisplayTarget, TheCpuMenuGoesOnTheScreenThatShows) {
    // The panel alone: its layer stack.
    {
        const std::vector<Display> ds{panel(1, 0, 0)};
        const LayerPlace p = rescuePlace(ds, choose(ds, 0), false, 0);
        EXPECT_FALSE(p.keep);
        EXPECT_EQ(0, p.display);
        EXPECT_EQ(0u, p.layerStack);
    }
    // Docked: the monitor took layer stack 0, the panel is blanked. Moved to the monitor, at its size.
    {
        std::vector<Display> ds{panel(1, 0, 0), monitor(2, 1, 0)};
        ds[0].layerStack = kBlankLayerStack;
        const LayerPlace p = rescuePlace(ds, choose(ds, 0), true, 0);
        EXPECT_FALSE(p.keep);
        EXPECT_EQ(1, p.display);
        EXPECT_EQ(0u, p.layerStack);
    }
    // Half way through the switch (test 47): the monitor has layer stack 0, the panel a stack of its
    // own before it goes off. The monitor.
    {
        const std::vector<Display> ds{panel(1, 0, 3), monitor(2, 1, 0)};
        const LayerPlace p = rescuePlace(ds, choose(ds, 0), true, 0);
        EXPECT_EQ(1, p.display);
        EXPECT_EQ(0u, p.layerStack);
    }
    // Dual screen with the monitor as the main screen, Nano's UI not on the panel: the monitor.
    {
        const std::vector<Display> ds{panel(1, 0, 2), monitor(2, 1, 0)};
        const LayerPlace p = rescuePlace(ds, choose(ds, 0, true), true, 0);
        EXPECT_EQ(1, p.display);
        EXPECT_EQ(0u, p.layerStack);
    }
    // Dual screen with the panel as the main screen: the panel.
    {
        const std::vector<Display> ds{panel(1, 0, 0), monitor(2, 1, 2)};
        const LayerPlace p = rescuePlace(ds, choose(ds, 0, true), true, 0);
        EXPECT_EQ(0, p.display);
        EXPECT_EQ(0u, p.layerStack);
    }
    // Mirror: the panel's layer stack, which the monitor shows too.
    {
        const std::vector<Display> ds{panel(1, 0, 0), monitor(2, 1, 0)};
        const LayerPlace p = rescuePlace(ds, choose(ds, 0), true, 0);
        EXPECT_EQ(0, p.display);
        EXPECT_EQ(0u, p.layerStack);
    }
}

TEST(DisplayTarget, TheCpuMenuGoesWhereNanosQuickMenuIs) {
    // Dual screen, the monitor as the main screen, the overlay's Quick Menu up on the panel beside the
    // game: the CPU Quick Menu goes on the panel too, over the overlay's frozen frame.
    const std::vector<Display> dual{panel(1, 0, 2), monitor(2, 1, 0)};
    LayerPlace p = rescuePlace(dual, choose(dual, 0, true), true, 0, true);
    EXPECT_FALSE(p.keep);
    EXPECT_EQ(0, p.display);
    EXPECT_EQ(2u, p.layerStack);
    // The panel blanked (half way through a switch, asleep): the monitor, which shows.
    std::vector<Display> blanked{panel(1, 0, 2), monitor(2, 1, 0)};
    blanked[0].layerStack = kBlankLayerStack;
    p = rescuePlace(blanked, choose(blanked, 0, true), true, 0, true);
    EXPECT_EQ(1, p.display);
    EXPECT_EQ(0u, p.layerStack);
    // Docked, mirror and the panel alone have no UI beside the main screen: the main screen.
    std::vector<Display> docked{panel(1, 0, 0), monitor(2, 1, 0)};
    docked[0].layerStack = kBlankLayerStack;
    p = rescuePlace(docked, choose(docked, 0), true, 0, true);
    EXPECT_EQ(1, p.display);
    const std::vector<Display> mirror{panel(1, 0, 0), monitor(2, 1, 0)};
    p = rescuePlace(mirror, choose(mirror, 0), true, 0, true);
    EXPECT_EQ(0, p.display);
    EXPECT_EQ(0u, p.layerStack);
    // Dual screen with the panel as the main screen: the panel, the main screen, while Nano's UI is there;
    // with the UI on the monitor beside it (swaproles49: the second screen) the CPU menu is there too.
    const std::vector<Display> panelMain{panel(1, 0, 0), monitor(2, 1, 2)};
    p = rescuePlace(panelMain, choose(panelMain, 0, true), true, 0, false);
    EXPECT_EQ(0, p.display);
    EXPECT_EQ(0u, p.layerStack);
    p = rescuePlace(panelMain, choose(panelMain, 0, true), true, 0, true);
    EXPECT_EQ(1, p.display);
    EXPECT_EQ(2u, p.layerStack);
}

TEST(DisplayTarget, TheCpuMenuIsNeverPutOnABlankedScreen) {
    std::vector<Display> asleep{panel(1, 0, 0)};
    asleep[0].layerStack = kBlankLayerStack;
    // Asleep (test 47: the layer went on layer stack 4294967295 and nothing showed it for 8 s after
    // the wake): a layer on a screen stays there.
    LayerPlace p = rescuePlace(asleep, choose(asleep, 0), true, 0);
    EXPECT_TRUE(p.keep);
    // One on no screen yet (or on a blanked stack) goes on layer stack 0, the main screen's next.
    p = rescuePlace(asleep, choose(asleep, 0), false, 0);
    EXPECT_FALSE(p.keep);
    EXPECT_EQ(0, p.display);
    EXPECT_EQ(0u, p.layerStack);
    p = rescuePlace(asleep, choose(asleep, 0), true, kBlankLayerStack);
    EXPECT_FALSE(p.keep);
    EXPECT_EQ(0u, p.layerStack);
    // No displays at all: nothing to do.
    p = rescuePlace({}, choose({}, 0), true, 0);
    EXPECT_TRUE(p.keep);
    EXPECT_EQ(-1, p.display);
    p = rescuePlace({}, choose({}, 0), false, 0);
    EXPECT_FALSE(p.keep);
    EXPECT_EQ(-1, p.display);
}

// Where the touchscreen's touches go beside a monitor (mainscr 2026-12-09): the bottom screen's
// games list was dead because every touch was dropped whenever the UI was not on the panel.
TEST(DisplayTarget, TouchRouteBesideAMonitor) {
    using namespace android::nanodisplay;
    // The monitor is the main screen, the UI on the monitor, the panel draws no zones: ignored (the
    // panel is off, or its own app takes the touch).
    EXPECT_EQ(TouchRoute::kIgnore, touchRoute(true, false, false));
    // The same, the panel drawing its zones (the ES-DE games list): Nano's, in the panel's size.
    EXPECT_EQ(TouchRoute::kPanel, touchRoute(true, false, true));
    // The UI on the panel: the usual path, whatever the zone flag says.
    EXPECT_EQ(TouchRoute::kPrimary, touchRoute(true, true, false));
    EXPECT_EQ(TouchRoute::kPrimary, touchRoute(true, true, true));
    // The panel is the main screen (or alone): its touch is the UI's.
    EXPECT_EQ(TouchRoute::kPrimary, touchRoute(false, false, false));
    EXPECT_EQ(TouchRoute::kPrimary, touchRoute(false, false, true));
}

// The built-in screen as the main screen (swaproles49, owner report 2026-12-10): the monitor beside it is
// the second screen, the roles the same with the screens exchanged.
TEST(DisplayTarget, SecondScreenIsThePanelBesideAMonitorAndTheMonitorBesideThePanelWhileItIsMain) {
    // The usual arrangement: the monitor is the main screen, the panel the second.
    const Choice usual = choose({panel(1, 0, 3), monitor(2, 1, 0)}, 0, true);
    SecondScreen s = secondScreen(usual, false);
    EXPECT_EQ(0, s.index);
    EXPECT_FALSE(s.monitor);
    EXPECT_EQ(0, secondScreen(usual, true).index);   // main_now says what it says; the choice rules
    // Swapped: the panel is display 0, the monitor the second screen (a monitor has no touchscreen).
    const Choice swapped = choose({panel(1, 0, 0), monitor(2, 1, 3)}, 0, true);
    s = secondScreen(swapped, true);
    EXPECT_EQ(1, s.index);
    EXPECT_TRUE(s.monitor);
    // system_server not saying the panel is the main screen (a monitor passing through at a plug-in):
    // no second screen yet.
    EXPECT_EQ(-1, secondScreen(swapped, false).index);
    // Docked and mirror: never one.
    EXPECT_EQ(-1, secondScreen(choose({panel(1, 0, 0), monitor(2, 1, 3)}, 0), true).index);
    // No monitor: none.
    EXPECT_EQ(-1, secondScreen(choose({panel(1, 0, 0)}, 0, true), true).index);
}

TEST(DisplayTarget, TheCpuQuickMenuGoesToTheMonitorWhileNanosUiIsThereAsTheSecondScreen) {
    const std::vector<Display> ds = {panel(1, 0, 0), monitor(2, 1, 3)};
    const Choice c = choose(ds, 0, true);
    // Nano's UI on the monitor beside the panel: the CPU Quick Menu goes there too.
    LayerPlace p = rescuePlace(ds, c, true, 0, true);
    EXPECT_EQ(1, p.display);
    EXPECT_EQ(3u, p.layerStack);
    // Not while the UI is on the main screen.
    p = rescuePlace(ds, c, true, 0, false);
    EXPECT_EQ(0, p.display);
    // The monitor blanked: stays with the main screen.
    std::vector<Display> blanked = ds;
    blanked[1].layerStack = kBlankLayerStack;
    p = rescuePlace(blanked, choose(blanked, 0, true), true, 0, true);
    EXPECT_EQ(0, p.display);
    EXPECT_EQ(0u, p.layerStack);
}

TEST(DisplayTarget, TheBuiltInTouchscreenIsTheGamesWhileTheUiIsOnTheMonitorAsTheSecondScreen) {
    // The panel is the main screen, the UI on the monitor beside it: the touchscreen's touches are not Nano's.
    EXPECT_EQ(TouchRoute::kIgnore, touchRoute(false, true, false, true));
    EXPECT_EQ(TouchRoute::kIgnore, touchRoute(false, true, true, true));
    // The UI on the main screen: Nano's, as always.
    EXPECT_EQ(TouchRoute::kPrimary, touchRoute(false, false, false, true));
    // The usual arrangement does not pass the flag: unchanged for every input.
    for (bool ui : {false, true})
        for (bool zones : {false, true}) {
            EXPECT_EQ(TouchRoute::kPrimary, touchRoute(false, ui, zones));
            EXPECT_EQ(touchRoute(true, ui, zones), touchRoute(true, ui, zones, false));
        }
}

TEST(DisplayTarget, TheSecondScreensSurfaceFollowsItsDisplaysSizeOnceItHasSettled) {
    // The monitor took the display id the built-in screen had: its surface was made at 720x720 while WindowManager
    // still gave the old size, and the display now shows 2560x1440 (dualcrash52).
    EXPECT_FALSE(secondSurfaceStale(720, 720, 2560, 1440, 720, 720));    // first look at the new size: it may change again
    EXPECT_TRUE(secondSurfaceStale(720, 720, 2560, 1440, 2560, 1440));   // the same size twice: made again
    // A size that moved between looks is not settled.
    EXPECT_FALSE(secondSurfaceStale(720, 720, 2560, 1440, 1920, 1080));
    // The size the surface has: nothing to do, whatever was seen before.
    EXPECT_FALSE(secondSurfaceStale(2560, 1440, 2560, 1440, 2560, 1440));
    EXPECT_FALSE(secondSurfaceStale(2560, 1440, 2560, 1440, 720, 720));
    // Sizes not known yet (a display blanked half way through a switch, no surface): never.
    EXPECT_FALSE(secondSurfaceStale(720, 720, 0, 0, 0, 0));
    EXPECT_FALSE(secondSurfaceStale(0, 0, 2560, 1440, 2560, 1440));
    EXPECT_FALSE(secondSurfaceStale(720, 720, -1, 1440, -1, 1440));
    // A rotation of the display is a new size too (the surface follows the logical size).
    EXPECT_TRUE(secondSurfaceStale(2560, 1440, 1440, 2560, 1440, 2560));
    // The square second screen and a monitor: either direction.
    EXPECT_TRUE(secondSurfaceStale(2560, 1440, 720, 720, 720, 720));
}

// dockwake52 (owner build 51 finding): a dock removed while the device slept in Dual Screen mode left Nano in
// Dual Screen with no menu. SurfaceFlinger hears of the unplug only after the wake, so the monitor is still
// listed, its connector reading disconnected: it used to count as a second built-in panel (and as display 0).

namespace {

Display ghostMonitor(uint64_t id, int port, int stack) {
    Display d = monitor(id, port, stack);
    d.ghost = true;
    return d;
}

}  // namespace

TEST(DisplayTarget, AMonitorThatIsGoneButStillListedIsNeitherAPanelNorAMonitor) {
    // One panel: the display the composer calls external, its connector with nothing on it.
    EXPECT_TRUE(isGhostMonitor(true, false, true, false));
    EXPECT_TRUE(isGhostMonitor(true, false, false, false));
    EXPECT_FALSE(isGhostMonitor(true, true, true, false));    // a monitor in use
    EXPECT_FALSE(isGhostMonitor(true, true, false, false));
    EXPECT_FALSE(isGhostMonitor(false, false, false, false)); // the panel
    // Two panels: the second panel is external with no EDID, connector or not: never a ghost.
    EXPECT_FALSE(isGhostMonitor(true, false, false, true));
    EXPECT_FALSE(isGhostMonitor(true, true, false, true));
    EXPECT_TRUE(isGhostMonitor(true, false, true, true));     // an EDID names a monitor, its connector is empty
    EXPECT_FALSE(isGhostMonitor(true, true, true, true));
}

TEST(DisplayTarget, TheMonitorUnpluggedAsleepInDualScreenLeavesThePanelAsTheScreen) {
    // The monitor was display 0 and the panel beside it on layer stack 2; both still listed after the wake.
    const std::vector<Display> ds = {panel(1, 0, 2), ghostMonitor(2, 1, 0)};
    const Choice c = choose(ds, 0, true);
    EXPECT_EQ(0, c.target);          // the panel, not the monitor that is gone
    EXPECT_FALSE(c.monitor);
    EXPECT_TRUE(c.shown);
    EXPECT_EQ(-1, c.second);         // no second screen: single screen
    EXPECT_EQ(-1, c.secondMonitor);
    EXPECT_TRUE(c.ghost);
    EXPECT_EQ(-1, secondScreen(c, false).index);
    EXPECT_EQ(-1, secondScreen(c, true).index);
    // The same in docked mode when the panel shows something (the mode does not matter to a gone monitor).
    const Choice docked = choose(ds, 0, false);
    EXPECT_EQ(0, docked.target);
    EXPECT_FALSE(docked.monitor);
}

TEST(DisplayTarget, TheMonitorUnpluggedAsleepWithThePanelAsTheMainScreen) {
    // The built-in screen was the main screen (display 0), the monitor beside it on layer stack 3.
    const std::vector<Display> ds = {panel(1, 0, 0), ghostMonitor(2, 1, 3)};
    const Choice c = choose(ds, 0, true);
    EXPECT_EQ(0, c.target);
    EXPECT_FALSE(c.monitor);
    EXPECT_EQ(-1, c.secondMonitor);   // the monitor was the second screen: not any more
    EXPECT_EQ(-1, secondScreen(c, true).index);
    // With the monitor listed and its connector connected the same displays are Dual Screen as before.
    const std::vector<Display> live = {panel(1, 0, 0), monitor(2, 1, 3)};
    const Choice d = choose(live, 0, true);
    EXPECT_EQ(1, d.secondMonitor);
    EXPECT_EQ(1, secondScreen(d, true).index);
}

TEST(DisplayTarget, ADisplayThatIsGoneIsNeverTheTargetEvenWhileTheScreensAreOff) {
    // Everything blanked: nothing shows, as asleep; the target is the panel all the same.
    std::vector<Display> ds = {switchedOff(panel(1, 0, 0)), switchedOff(ghostMonitor(2, 1, 0))};
    Choice c = choose(ds, 0, true);
    EXPECT_FALSE(c.shown);
    EXPECT_EQ(0, c.target);
    // The monitor listed first.
    ds = {ghostMonitor(2, 1, 0), panel(1, 0, 2)};
    c = choose(ds, 0, true);
    EXPECT_EQ(1, c.target);
    EXPECT_FALSE(c.monitor);
    EXPECT_TRUE(c.shown);
    // Only a monitor that is gone: nothing to draw on, nothing shown.
    c = choose({ghostMonitor(2, 1, 0)}, 0, true);
    EXPECT_FALSE(c.shown);
    EXPECT_EQ(0, c.target);
}

TEST(DisplayTarget, ThePanelThatIsBlankedWhileTheMonitorIsGoneIsNotChosenAsDisplay0) {
    // Docked: the panel was switched off; nothing to show Nano on until DisplayManager hears of the unplug.
    const std::vector<Display> ds = {switchedOff(panel(1, 0, 0)), ghostMonitor(2, 1, 0)};
    const Choice c = choose(ds, 0, false);
    EXPECT_FALSE(c.shown);
    EXPECT_EQ(0, c.target);
    EXPECT_FALSE(c.monitor);
}

TEST(DisplayTarget, TwoPanelsAMonitorThatIsGoneLeavesThePrimaryPanel) {
    const std::vector<Display> ds = {panel(1, 0, 2), panel(2, 1, 0), ghostMonitor(3, 2, 5)};
    const Choice c = choose(ds, 1, true);
    EXPECT_EQ(1, c.target);
    EXPECT_FALSE(c.monitor);
    EXPECT_EQ(0, c.second);          // the other panel as before
    EXPECT_EQ(-1, c.secondMonitor);
}

TEST(DisplayTarget, TheCpuMenuNeverGoesToAMonitorThatIsGone) {
    const std::vector<Display> ds = {panel(1, 0, 2), ghostMonitor(2, 1, 0)};
    const Choice c = choose(ds, 0, true);
    const LayerPlace p = rescuePlace(ds, c, true, 0, true);
    EXPECT_EQ(0, p.display);
    EXPECT_EQ(2u, p.layerStack);
}

// Review 52: the monitor system_server removed (its dock went while the Cube slept) is named in a property.
TEST(DisplayTarget, TheMonitorSystemServerRemovedIsNamedByItsId) {
    EXPECT_STREQ("sys.gammaos.dock.ghost", kDockGhostProp);
    EXPECT_TRUE(ghostNamed("4630947064936706947", 4630947064936706947ULL));
    EXPECT_FALSE(ghostNamed("4630947064936706947", 4630947064936706946ULL));
    EXPECT_FALSE(ghostNamed("", 0));
    EXPECT_FALSE(ghostNamed(nullptr, 0));
    EXPECT_FALSE(ghostNamed("12x", 12));
    EXPECT_FALSE(ghostNamed("-12", static_cast<uint64_t>(-12)));
    EXPECT_FALSE(ghostNamed("99999999999999999999999", 0));
}

// The RG DS: Nano on port 1 (the top panel), the bottom panel display 0. Around sleep the panels go off and come
// on one after the other.
TEST(DisplayTarget, NanosLayerIsNeverMovedToABlankedStack) {
    EXPECT_EQ(4294967295u, kBlankLayerStack);   // what SurfaceFlinger reports for a blanked display (test 47's log)
    // The bottom panel shows, Nano's is blanked: still Nano's panel, and its layer stays on the stack it had.
    const std::vector<Display> ds = {panel(10, 0, 0), switchedOff(panel(11, 1, 2))};
    const Choice c = choose(ds, 1);
    EXPECT_EQ(1, c.target);
    EXPECT_TRUE(c.shown);
    EXPECT_FALSE(followStack(2, ds[c.target].layerStack));
    // The other way round: Nano's shows, the bottom one is blanked. Nano's bottom layer stays on layer stack 0.
    const std::vector<Display> other = {switchedOff(panel(10, 0, 0)), panel(11, 1, 2)};
    EXPECT_FALSE(followStack(0, other[0].layerStack));
    // Back on the same stack: nothing to move, it shows at once. On another one: moved there.
    EXPECT_FALSE(followStack(2, 2));
    EXPECT_TRUE(followStack(1, 2));
    // Nano started while its panel was blanked: its layer was made on no screen and moves as the panel shows.
    EXPECT_TRUE(followStack(kBlankLayerStack, 2));
    EXPECT_TRUE(followStack(kBlankLayerStack, 0));
}
