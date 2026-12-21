// What Nano holds about the screens, worked out from the displays there are now (NanoDockState.h):
// a dock removed while the device is asleep in Dual Screen mode is back to a single screen at the next
// look, with the menus on the main screen (dockwake52).

#include <gtest/gtest.h>

#include <vector>

#include "NanoDisplayTarget.h"
#include "NanoDockState.h"

using namespace android::nanodisplay;
using namespace android::nanodock;

namespace {

Display panel(uint64_t id, int port, int stack) {
    Display d;
    d.id = id;
    d.port = port;
    d.hasLayerStack = true;
    d.layerStack = (uint32_t)stack;
    d.internal = true;
    return d;
}

Display monitor(uint64_t id, int port, int stack, bool ghost = false) {
    Display d = panel(id, port, stack);
    d.internal = false;
    d.ghost = ghost;
    return d;
}

Screens look(const std::vector<Display>& ds, bool panelIsMain, bool dualOn, bool blankIsSecond = false) {
    return derive(choose(ds, 0, true), panelIsMain, dualOn, blankIsSecond);
}

}  // namespace

TEST(DockState, DualScreenWithTheMonitorAsTheMainScreen) {
    const Screens s = look({panel(1, 0, 2), monitor(2, 1, 0)}, false, false);
    EXPECT_TRUE(s.targetMonitor);
    EXPECT_TRUE(s.dual);
    EXPECT_EQ(0, s.secondIndex);
    EXPECT_FALSE(s.secondIsMonitor);
    EXPECT_FALSE(s.monitorSecond);
    EXPECT_FALSE(s.monitorGone);
}

TEST(DockState, DualScreenWithThePanelAsTheMainScreen) {
    const Screens s = look({panel(1, 0, 0), monitor(2, 1, 3)}, true, false);
    EXPECT_FALSE(s.targetMonitor);
    EXPECT_TRUE(s.dual);
    EXPECT_EQ(1, s.secondIndex);
    EXPECT_TRUE(s.secondIsMonitor);
    EXPECT_TRUE(s.monitorSecond);
}

TEST(DockState, TheDockRemovedWhileAsleepIsASingleScreenAtTheFirstLookAfterTheWake) {
    // Dual Screen was on (the monitor the main screen); the monitor is still listed, no longer connected.
    const Screens s = look({panel(1, 0, 2), monitor(2, 1, 0, true)}, false, true);
    EXPECT_TRUE(s.monitorGone);
    EXPECT_FALSE(s.targetMonitor);
    EXPECT_FALSE(s.dual);
    EXPECT_EQ(-1, s.secondIndex);
    EXPECT_FALSE(s.keepDual);
    EXPECT_TRUE(secondScreenGone(true, s));   // surfaces, the UI on the second screen, its app: cleaned up
    EXPECT_FALSE(secondScreenGone(false, s)); // nothing to clean when Dual Screen was off
}

TEST(DockState, TheDockRemovedWhileAsleepWithThePanelAsTheMainScreen) {
    const Screens s = look({panel(1, 0, 0), monitor(2, 1, 3, true)}, true, true);
    EXPECT_FALSE(s.dual);
    EXPECT_FALSE(s.monitorSecond);
    EXPECT_FALSE(s.secondIsMonitor);
    EXPECT_TRUE(secondScreenGone(true, s));
}

TEST(DockState, TheMonitorGoneForGoodIsTheSameAfterSurfaceFlingerHearsOfIt) {
    const Screens s = look({panel(1, 0, 0)}, false, true);
    EXPECT_FALSE(s.monitorGone);
    EXPECT_FALSE(s.dual);
    EXPECT_TRUE(secondScreenGone(true, s));
    // And the roles choice (Main Screen: Built-in) does not keep a second screen that is not there.
    EXPECT_FALSE(look({panel(1, 0, 0)}, true, true).dual);
}

TEST(DockState, ThePanelBlankedAroundSleepDoesNotEndDualScreen) {
    // The monitor is there, the panel beside it blanked a moment before it: Dual Screen stays on.
    Display blank = panel(1, 0, 0);
    blank.layerStack = kBlankLayerStack;
    const Screens s = look({blank, monitor(2, 1, 0)}, false, true, true);
    EXPECT_TRUE(s.keepDual);
    EXPECT_FALSE(secondScreenGone(true, s));
    // A blank panel that is not the one Nano's second screen is on does not keep it.
    EXPECT_FALSE(look({blank, monitor(2, 1, 0)}, false, true, false).keepDual);
    // And with Dual Screen off it does not turn it on.
    EXPECT_FALSE(look({blank, monitor(2, 1, 0)}, false, false, true).keepDual);
}

TEST(DockState, ADockPluggedBackInIsDualScreenAgain) {
    const Screens gone = look({panel(1, 0, 2), monitor(2, 1, 0, true)}, false, true);
    EXPECT_FALSE(gone.dual);
    const Screens back = look({panel(1, 0, 2), monitor(2, 1, 0)}, false, false);
    EXPECT_TRUE(back.dual);
    EXPECT_TRUE(back.targetMonitor);
}

// SYNC54 slice 6: the ghost on a platform that names its screens from another process
// (Linux: the session names, and supplies the DRM facts; Nano judges).
TEST(DockState, ANamedMonitorNotConnectedIsAGhostOnWake) {
    WakeFacts f;
    f.known = true;
    f.monitorNamed = true;
    f.monitorConnected = false;   // the dock went while asleep; still named at the wake
    EXPECT_TRUE(ghostMonitor(f));
    EXPECT_TRUE(singleScreenOnWake(f));
    f.monitorConnected = true;    // plugged back in, or never removed
    EXPECT_FALSE(ghostMonitor(f));
    f.monitorConnected = false;
    f.monitorNamed = false;       // nothing named: the panel, no ghost to ignore
    EXPECT_FALSE(ghostMonitor(f));
    f.monitorNamed = true;
    f.known = false;              // facts not published: never a ghost on a guess
    EXPECT_FALSE(ghostMonitor(f));
}
