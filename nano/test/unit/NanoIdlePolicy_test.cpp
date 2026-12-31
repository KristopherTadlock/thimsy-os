// The menu's screen timeout (NanoIdlePolicy.h): what keeps the screen on, what pauses Nano's own
// timer, who runs the timer, and its dim and sleep.

#include <gtest/gtest.h>

#include <initializer_list>

#include "NanoIdlePolicy.h"

using namespace android::nanoidle;

namespace {

// Each of MenuState's fields set alone.
MenuState only(bool MenuState::*field) {
    MenuState s;
    s.*field = true;
    return s;
}

}  // namespace

TEST(IdlePolicy, AnIdleMenuHoldsNothing) {
    const MenuState idle;
    EXPECT_FALSE(holdScreen(idle));
    EXPECT_FALSE(pauseTimer(idle));
}

TEST(IdlePolicy, BusyStatesHoldTheScreen) {
    // A computer copying files, a scrape, an update, a video in Nano's player.
    for (bool MenuState::*f : {&MenuState::scrapeRunning, &MenuState::otaInProgress,
                               &MenuState::otaCopying, &MenuState::mtpActive,
                               &MenuState::videoPlaying}) {
        EXPECT_TRUE(holdScreen(only(f)));
        EXPECT_TRUE(pauseTimer(only(f)));
    }
}

TEST(IdlePolicy, AHeldDirectionHoldsTheScreen) {
    // Scrolling by holding a direction: Android saw only the first press, so Nano holds the screen
    // until the release; where Nano runs the timer itself, it counts again from the release.
    EXPECT_TRUE(holdScreen(only(&MenuState::navHeld)));
    EXPECT_TRUE(pauseTimer(only(&MenuState::navHeld)));
}

TEST(IdlePolicy, OtherStatesOnlyPauseNanosTimer) {
    // A launch or a Power press began with a press (user activity already); the wizard, a game, a
    // panel app and a video are pinned by PowerManagerService itself.
    for (bool MenuState::*f : {&MenuState::launchInFlight, &MenuState::powerPress,
                               &MenuState::setupWizard,
                               &MenuState::appLaunched, &MenuState::panelApp,
                               &MenuState::mediaPlaying}) {
        EXPECT_FALSE(holdScreen(only(f)));
        EXPECT_TRUE(pauseTimer(only(f)));
    }
}

TEST(IdlePolicy, WhoRunsTheTimer) {
    // Any home: DRM-direct (the RG DS, Linux), or drawn through SurfaceFlinger with nothing grabbed
    // (the RG Cube's cold-boot home, whose d-pad, stick and touch the framework never sees:
    // review44 round 1).
    EXPECT_TRUE(ownsTimeout(false));
    EXPECT_FALSE(ownsTimeout(true));   // the resident overlay (the Cube's home after a game)
}

TEST(IdlePolicy, AHomeThatRunsTheTimerPinsThePanel) {
    // sys.gammaos.nano.own_timeout: PowerManagerService pins the panel while the home times it.
    const MenuState idle;
    EXPECT_TRUE(pinsForOwnTimer(true, idle));
    EXPECT_FALSE(pinsForOwnTimer(false, idle));   // the overlay: PowerManagerService runs it
    // Every state that only pauses Nano's timer keeps the pin, but an app on the panel in Dual
    // Screen: Android's timeout counts that app's input.
    for (bool MenuState::*f : {&MenuState::launchInFlight, &MenuState::powerPress,
                               &MenuState::setupWizard,
                               &MenuState::appLaunched, &MenuState::mediaPlaying,
                               &MenuState::scrapeRunning, &MenuState::navHeld}) {
        EXPECT_TRUE(pinsForOwnTimer(true, only(f)));
    }
    EXPECT_FALSE(pinsForOwnTimer(true, only(&MenuState::panelApp)));
}

TEST(IdlePolicy, TheSettingsNever) {
    EXPECT_EQ(240000, timeoutFromSetting(240000));   // the Cube's 4 minutes
    EXPECT_EQ(15000, timeoutFromSetting(15000));
    EXPECT_EQ(-1, timeoutFromSetting(-1));            // Nano's Never
    EXPECT_EQ(-1, timeoutFromSetting(2147483647LL));  // Android's Never (Integer.MAX_VALUE)
    EXPECT_EQ(-1, timeoutFromSetting(0));             // nothing read
}

TEST(IdlePolicy, TheDimMatchesPowerManager) {
    EXPECT_EQ(3000, dimLeadMs(15000));     // a fifth of a short timeout
    EXPECT_EQ(7000, dimLeadMs(60000));     // at most 7 s
    EXPECT_EQ(7000, dimLeadMs(240000));
    EXPECT_EQ(7000, dimLeadMs(1800000));
}

TEST(IdlePolicy, FifteenSeconds) {
    const int64_t t = 15000, last = 100000;
    EXPECT_EQ(Phase::Awake, idlePhase(last, last, t));
    EXPECT_EQ(Phase::Awake, idlePhase(last + 11999, last, t));
    EXPECT_EQ(Phase::Dim, idlePhase(last + 12000, last, t));
    EXPECT_EQ(Phase::Dim, idlePhase(last + 14999, last, t));
    EXPECT_EQ(Phase::Sleep, idlePhase(last + 15000, last, t));
}

TEST(IdlePolicy, FourMinutes) {
    const int64_t t = 240000, last = 5000;
    EXPECT_EQ(Phase::Awake, idlePhase(last + 232999, last, t));
    EXPECT_EQ(Phase::Dim, idlePhase(last + 233000, last, t));
    EXPECT_EQ(Phase::Sleep, idlePhase(last + 240000, last, t));
    EXPECT_EQ(Phase::Sleep, idlePhase(last + 999999, last, t));
}

TEST(IdlePolicy, ThirtyMinutes) {
    const int64_t t = 1800000;
    EXPECT_EQ(Phase::Awake, idlePhase(1792999, 0, t));
    EXPECT_EQ(Phase::Dim, idlePhase(1793000, 0, t));
    EXPECT_EQ(Phase::Sleep, idlePhase(1800000, 0, t));
}

TEST(IdlePolicy, NeverStaysAwake) {
    EXPECT_EQ(Phase::Awake, idlePhase(10000000, 0, -1));
    EXPECT_EQ(Phase::Awake, idlePhase(10000000, 0, 0));
}

TEST(IdlePolicy, InputWhileDimmedBrightensIt) {
    const int64_t t = 60000;
    EXPECT_EQ(Phase::Dim, idlePhase(55000, 0, t));
    // A press at 55 s: the timer counts from it again.
    EXPECT_EQ(Phase::Awake, idlePhase(55001, 55000, t));
    EXPECT_EQ(Phase::Dim, idlePhase(55000 + 53000, 55000, t));
    EXPECT_EQ(Phase::Sleep, idlePhase(55000 + 60000, 55000, t));
}

TEST(IdlePolicy, TheDimLevelIsLowerButNeverOff) {
    EXPECT_EQ(26, dimLevel(255));   // about 10 %
    EXPECT_EQ(26, dimLevel(128));
    EXPECT_EQ(20, dimLevel(30));    // at least 10 lower
    EXPECT_EQ(1, dimLevel(8));      // never off
    EXPECT_EQ(1, dimLevel(1));
}

// PR 160: a panel's range is not always 0 to 255; the lights HAL's is.
TEST(IdlePolicy, TheLightsHalTakesTheLevelOutOf255) {
    for (int level = 0; level <= 255; level++) EXPECT_EQ(level, lightsHalLevel(level, 255));
    EXPECT_EQ(128, lightsHalLevel(2048, 4095));
    EXPECT_EQ(255, lightsHalLevel(4095, 4095));
    EXPECT_EQ(123, lightsHalLevel(15, 31));
    EXPECT_EQ(1, lightsHalLevel(1, 4095));   // on stays on
    EXPECT_EQ(0, lightsHalLevel(0, 4095));   // off
}

// Stay Awake While Charging (parity-13): pauseTimer waits while it is on and outside power is
// in; holdScreen does not change (PowerManagerService honours the setting for the overlay).
TEST(IdlePolicy, StayAwakeOnPowerPausesTheTimer) {
    EXPECT_TRUE(pauseTimer(only(&MenuState::stayAwakeOnPower)));
    EXPECT_FALSE(holdScreen(only(&MenuState::stayAwakeOnPower)));
}

// Linux: the tick a computer is gone from USB restarts the countdown, and holds no screen on.
TEST(IdlePolicy, AComputerGoneRestartsTheTimer) {
    EXPECT_TRUE(pauseTimer(only(&MenuState::computerLeft)));
    EXPECT_FALSE(holdScreen(only(&MenuState::computerLeft)));
}

TEST(IdlePolicy, StayAwakeSettingValues) {
    EXPECT_FALSE(stayAwakeSettingOn(""));
    EXPECT_FALSE(stayAwakeSettingOn("0"));
    EXPECT_TRUE(stayAwakeSettingOn("1"));    // AC
    EXPECT_TRUE(stayAwakeSettingOn("2"));    // USB
    EXPECT_TRUE(stayAwakeSettingOn("7"));    // all, what Nano writes
    EXPECT_TRUE(stayAwakeSettingOn("true"));
}
