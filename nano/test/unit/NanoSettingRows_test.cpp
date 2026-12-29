// What a Settings tree row stores, what its toggle does, and the choices a list row offers
// (NanoSettingRows.h; DECISIONS.md CU-W40-C8-1 to 3).

#include <gtest/gtest.h>

#include "NanoSettingRows.h"

using namespace android::settingrows;

// Use 24-Hour Format stores Android's 24 and 12 and reads 24 as on (PARITY PA-85).
TEST(SettingRows, TimeFormatStoresTwentyFourAndTwelve) {
    ToggleValues v = toggleValues("time_12_24", "12");
    EXPECT_STREQ(v.on, "24");
    EXPECT_STREQ(v.off, "12");
    EXPECT_TRUE(toggleIsOn("time_12_24", "24"));
    EXPECT_FALSE(toggleIsOn("time_12_24", "12"));
    EXPECT_FALSE(toggleIsOn("time_12_24", "1"));      // the old toggle's value is not 24-hour
    EXPECT_FALSE(toggleIsOn("time_12_24", "null"));   // Android's unset value
    EXPECT_EQ(toggleEffect("time_12_24"), ToggleEffect::TimeFormat);
}

// Every other toggle keeps the values it always wrote.
TEST(SettingRows, OtherTogglesKeepOneAndZeroOrTrueAndFalse) {
    ToggleValues a = toggleValues("airplane_mode_on", "0");
    EXPECT_STREQ(a.on, "1");
    EXPECT_STREQ(a.off, "0");
    ToggleValues b = toggleValues("persist.gammaos.sec_force_on", "false");
    EXPECT_STREQ(b.on, "true");
    EXPECT_STREQ(b.off, "false");
    EXPECT_TRUE(toggleIsOn("persist.gammaos.sec_force_on", "1"));
    EXPECT_TRUE(toggleIsOn("persist.gammaos.sec_force_on", "true"));
    EXPECT_FALSE(toggleIsOn("persist.gammaos.sec_force_on", "0"));
    EXPECT_FALSE(toggleIsOn("persist.gammaos.sec_force_on", "24"));
    EXPECT_EQ(toggleEffect("persist.gammaos.sec_force_on"), ToggleEffect::None);
}

// The Settings tree's Airplane Mode turns the radios as the Quick Menu's does (PARITY PA-89).
TEST(SettingRows, AirplaneModeTurnsTheRadios) {
    EXPECT_EQ(toggleEffect("airplane_mode_on"), ToggleEffect::AirplaneMode);
}

TEST(SettingRows, DisplayModeOffersOnlyWhatThePlatformDoes) {
    const std::string all = "docked:Docked,dual:Dual Screen,mirror:Mirror";
    EXPECT_EQ(listOptionsShown(kDisplayModeKey, all, ListCaps{}), all);
    EXPECT_EQ(listOptionsShown(kDisplayModeKey, all, ListCaps{false, false}), "docked:Docked");
    EXPECT_EQ(listOptionsShown(kDisplayModeKey, all, ListCaps{true, false}), "docked:Docked,dual:Dual Screen");
    EXPECT_EQ(listOptionsShown(kDisplayModeKey, all, ListCaps{false, true}), "docked:Docked,mirror:Mirror");
    // Another row's choices are never filtered, even when they share a value.
    EXPECT_EQ(listOptionsShown("persist.gammaos.display.delay.primary_frames", "dual:A,mirror:B", ListCaps{false, false}), "dual:A,mirror:B");
}

// ORIENT (W40-D4b): Screen Orientation's Auto only where an accelerometer turns the home.
TEST(SettingRows, ScreenOrientationOffersAutoOnlyWithAnAccelerometer) {
    const std::string all = "auto:Auto,landscape:Landscape,rev_landscape:Landscape (reverse),"
                            "portrait:Portrait,rev_portrait:Portrait (reverse)";
    EXPECT_EQ(listOptionsShown(kScreenOrientationKey, all, ListCaps{}), all);
    ListCaps noAccel;
    noAccel.accelerometer = false;
    EXPECT_EQ(listOptionsShown(kScreenOrientationKey, all, noAccel),
              "landscape:Landscape,rev_landscape:Landscape (reverse),portrait:Portrait,rev_portrait:Portrait (reverse)");
    // The accelerometer never touches External Display's choices, and Dual Screen and Mirror never Screen Orientation's.
    const std::string modes = "docked:Docked,dual:Dual Screen,mirror:Mirror";
    EXPECT_EQ(listOptionsShown(kDisplayModeKey, modes, noAccel), modes);
    EXPECT_EQ(listOptionsShown(kScreenOrientationKey, "dual:A,mirror:B", ListCaps{false, false}), "dual:A,mirror:B");
}

// CU-MEMORY: Virtual Memory is Automatic or Off where the system finds the swap file's size itself,
// and Android's sizes everywhere else.
TEST(SettingRows, VirtualMemoryIsAutomaticOrOffWhereTheSystemFindsTheSize) {
    const std::string sizes = "0:Off,256:256 MB,1024:1 GB";
    const char* key = "persist.gammaos.swap.size_mb";
    ListCaps linuxOs;
    linuxOs.automaticSwap = true;
    EXPECT_EQ(listOptionsShown(key, sizes, ListCaps{}), sizes);
    EXPECT_EQ(listOptionsShown(key, sizes, linuxOs), "auto:Automatic,0:Off");
    EXPECT_EQ(listOptionsShown("persist.gammaos.fan_mode", sizes, linuxOs), sizes);
    EXPECT_FALSE(automaticSwapRow(key, ListCaps{}));
    EXPECT_TRUE(automaticSwapRow(key, linuxOs));
    EXPECT_FALSE(automaticSwapRow("persist.gammaos.fan_mode", linuxOs));
    EXPECT_FALSE(automaticSwapRow(nullptr, linuxOs));
}

TEST(SettingRows, AnOlderSizeShowsAsAutomatic) {
    EXPECT_STREQ(automaticSwapChoice(""), "auto");       // never set
    EXPECT_STREQ(automaticSwapChoice("auto"), "auto");
    EXPECT_STREQ(automaticSwapChoice("2048"), "auto");   // chosen when the file had a size
    EXPECT_STREQ(automaticSwapChoice("0"), "0");
}

// SYNC54 slice 7: both Airplane Mode rows share the latest-toggle-wins ordering.
TEST(SettingRows, OnlyTheLatestAirplaneToggleApplies) {
    LatestToggle latest;
    const unsigned first = latest.next();
    EXPECT_TRUE(latest.current(first));
    const unsigned second = latest.next();
    EXPECT_FALSE(latest.current(first));   // superseded: applies nothing
    EXPECT_TRUE(latest.current(second));
}

// Stay Awake While Charging stores 7 for on, as the XMB row does, not 1 (AC only) (parity-13).
TEST(SettingRows, StayAwakeStoresSeven) {
    ToggleValues v = toggleValues("stay_on_while_plugged_in", "0");
    EXPECT_STREQ(v.on, "7");
    EXPECT_STREQ(v.off, "0");
    EXPECT_TRUE(toggleIsOn("stay_on_while_plugged_in", "1"));
    EXPECT_TRUE(toggleIsOn("stay_on_while_plugged_in", "7"));
    EXPECT_FALSE(toggleIsOn("stay_on_while_plugged_in", "0"));
    EXPECT_FALSE(toggleIsOn("stay_on_while_plugged_in", ""));
}

// A stored number is its choice however it is spelled; other texts match only themselves.
TEST(SettingRows, AStoredNumberFindsItsChoiceInAnySpelling) {
    const std::vector<std::string> scales = {"0", "0.5", "1.0", "1.15", "-1.5"};
    EXPECT_EQ(choiceIndex(scales, "0.0"), 0);
    EXPECT_EQ(choiceIndex(scales, "-0"), 0);
    EXPECT_EQ(choiceIndex(scales, "0.50"), 1);
    EXPECT_EQ(choiceIndex(scales, "1"), 2);
    EXPECT_EQ(choiceIndex(scales, "1.150"), 3);
    EXPECT_EQ(choiceIndex(scales, "-1.50"), 4);
    EXPECT_EQ(choiceIndex(scales, "1.1"), -1);
    EXPECT_EQ(choiceIndex(scales, "10"), -1);
    EXPECT_EQ(choiceIndex(scales, ""), -1);
    EXPECT_EQ(choiceIndex(scales, "1."), -1);
    // The same text comes first where two choices are one number.
    EXPECT_EQ(choiceIndex({"1", "1.0"}, "1.0"), 1);
    // Not numbers: a version, a word, a sign alone.
    EXPECT_EQ(choiceIndex({"1.2.3"}, "1.2.30"), -1);
    EXPECT_EQ(choiceIndex({"auto"}, "Auto"), -1);
    EXPECT_EQ(choiceIndex({"0"}, "-"), -1);
}

TEST(SettingRows, AListRowStepsThroughItsChoicesAndWraps) {
    const std::vector<std::string> v = {"a", "b", "c"};
    EXPECT_EQ(steppedChoice(v, "", "a", 1), "b");
    EXPECT_EQ(steppedChoice(v, "", "c", 1), "a");
    EXPECT_EQ(steppedChoice(v, "", "a", -1), "c");
    // A value this platform leaves out is not kept: Right goes to the first choice, Left to the last.
    EXPECT_EQ(steppedChoice(v, "", "dual", 1), "a");
    EXPECT_EQ(steppedChoice(v, "", "dual", -1), "c");
    EXPECT_EQ(steppedChoice({}, "", "x", 1), "x");
}

// A value that is none of the choices (a language or a time zone set elsewhere) can be stepped back to.
TEST(SettingRows, AValueOutsideTheChoicesStaysReachable) {
    const std::vector<std::string> v = {"en-US", "de-DE"};
    EXPECT_EQ(steppedChoice(v, "en-GB", "en-GB", 1), "en-US");
    EXPECT_EQ(steppedChoice(v, "en-GB", "en-US", -1), "en-GB");
    EXPECT_EQ(steppedChoice(v, "en-GB", "en-GB", -1), "de-DE");
    EXPECT_EQ(steppedChoice(v, "en-GB", "de-DE", 1), "en-GB");
    EXPECT_EQ(steppedChoice(v, "en-GB", "en-US", 1), "de-DE");
}
