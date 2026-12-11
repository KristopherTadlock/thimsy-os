// Dual Screen with the built-in screen as the main screen (NanoScreenRoles.h, swaproles49).

#include <gtest/gtest.h>

#include "NanoScreenRoles.h"

using namespace nanoroles;

// A menu over a game, when the monitor is the second screen.
TEST(ScreenRoles, AMouseMakesTheMenuTouchOnlyOnTheMonitor) {
    EXPECT_EQ(MenuPlace::SecondTouchOnly, menuPlaceOnMonitor(true));
    EXPECT_TRUE(menuOnSecond(menuPlaceOnMonitor(true)));
}

TEST(ScreenRoles, WithNoMouseTheMenuStaysOnTheMainScreenAsOnASingleScreen) {
    // The owner's decision (swaproles-2, 2026-12-10): with no mouse the controller drives the menu, and
    // it never has focus on the second screen, so the menu stays on the main screen and pauses the game.
    EXPECT_EQ(MenuPlace::MainSingle, kMenuPlaceWithoutPointer);
    EXPECT_EQ(MenuPlace::MainSingle, menuPlaceOnMonitor(false));
    EXPECT_FALSE(menuOnSecond(menuPlaceOnMonitor(false)));
    // With a mouse the monitor takes the menu.
    EXPECT_TRUE(menuOnSecond(menuPlaceOnMonitor(true)));
    EXPECT_TRUE(menuOnSecond(MenuPlace::SecondPad));
}

TEST(ScreenRoles, TheSecondScreenIsOperableWhenItIsTheTouchscreenOrAMouseIsThere) {
    EXPECT_TRUE(secondOperable(false, false));   // the built-in touchscreen
    EXPECT_TRUE(secondOperable(false, true));
    EXPECT_FALSE(secondOperable(true, false));   // a monitor, nothing to touch
    EXPECT_TRUE(secondOperable(true, true));     // a monitor with a mouse
}

TEST(ScreenRoles, AnAppOpensWhereChosenElseBesideAGameOnlyWhereItCanBeOperated) {
    // Chosen for it: as chosen, whatever can be operated.
    EXPECT_TRUE(openOnSecond(true, false, false, false));
    EXPECT_FALSE(openOnSecond(false, true, true, true));
    // Not chosen: beside a game, if the second screen can be operated.
    EXPECT_TRUE(openOnSecond(false, false, true, true));
    EXPECT_FALSE(openOnSecond(false, false, true, false));   // a monitor with no mouse: on the main screen
    // No game: on the main screen as always.
    EXPECT_FALSE(openOnSecond(false, false, false, true));
    EXPECT_FALSE(openOnSecond(false, false, false, false));
}

TEST(ScreenRoles, ThePanelAsTheSecondScreenIsTheUsualRuleThroughOpenOnSecond) {
    // The same table as nanoscreen::openOnPanel (NanoScreenChoice.h), with the second screen operable.
    for (bool sec : {false, true})
        for (bool main : {false, true})
            for (bool game : {false, true}) {
                const bool usual = sec ? true : main ? false : game;
                EXPECT_EQ(usual, openOnSecond(sec, main, game, true));
            }
}

TEST(ScreenRoles, PopUpsAndTheHomeStayOnTheMainScreenWhenTheSecondIsAMonitor) {
    EXPECT_FALSE(promptOnSecond(true, true));    // answered on the main screen, with the controller
    EXPECT_TRUE(promptOnSecond(false, true));    // the usual rule is untouched
    EXPECT_FALSE(promptOnSecond(false, false));
    EXPECT_FALSE(homeUiOnSecond(true));
    EXPECT_TRUE(homeUiOnSecond(false));
}

TEST(ScreenRoles, TheBuiltInTouchscreenIsTheGamesWhileTheMenuIsOnTheMonitor) {
    EXPECT_TRUE(touchBelongsToMain(true, true));
    EXPECT_FALSE(touchBelongsToMain(true, false));
    EXPECT_FALSE(touchBelongsToMain(false, true));   // usual arrangement: the UI on the panel is touched
}

TEST(ScreenRoles, ThePadMenuOnTheMonitorEndsWhenTheMonitorCannotShowIt) {
    // Fine: the monitor is the second screen, its surfaces are up, the game is behind, the UI is there.
    EXPECT_FALSE(secondPadMenuEnds(true, true, true, true, 5000));
    EXPECT_FALSE(secondPadMenuEnds(true, true, true, false, 1000));   // the UI may take a moment
    EXPECT_TRUE(secondPadMenuEnds(true, true, true, false, 1600));    // still not there: the monitor is off
    EXPECT_TRUE(secondPadMenuEnds(true, false, true, true, 0));       // surfaces torn down (unplugged)
    EXPECT_TRUE(secondPadMenuEnds(false, true, true, true, 0));       // the monitor is no longer second
    EXPECT_TRUE(secondPadMenuEnds(true, true, false, true, 0));       // the game is gone
}
