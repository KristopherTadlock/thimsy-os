#include <gtest/gtest.h>

#include "NanoEarlyAudio.h"

using namespace earlyaudio;

TEST(NanoEarlyAudio, TheHomeHasTheCardUntilTheBootIsComplete) {
    EXPECT_TRUE(cardIsOurs(false, false, false));
    EXPECT_FALSE(cardIsOurs(false, false, true));
}

// Its startup sound plays through Android's audio service before the boot is complete: with the card held
// by Nano it was silent.
TEST(NanoEarlyAudio, TheEsdeHomeLeavesTheCardToItsStartupSound) {
    const bool waiting = esdeNeedsService(true, false, true, false);
    EXPECT_TRUE(waiting);
    EXPECT_FALSE(cardIsOurs(false, waiting, false));
}

// Startup Sound off: the menu can be used before the service is up, and its sounds are heard on the card.
TEST(NanoEarlyAudio, TheEsdeHomeWithoutAStartupSoundHasTheCardUntilTheServiceIsUp) {
    const bool before = esdeNeedsService(true, false, false, false);
    const bool after = esdeNeedsService(true, false, false, true);
    EXPECT_TRUE(cardIsOurs(false, before, false));
    EXPECT_FALSE(cardIsOurs(false, after, false));   // its theme's sounds
}

TEST(NanoEarlyAudio, TheFirstSetupAndTheOtherHomesDoNotWaitForTheService) {
    EXPECT_FALSE(esdeNeedsService(true, true, false, true));
    EXPECT_FALSE(esdeNeedsService(false, false, false, true));
}

// Quick Resume can start a game before the boot is complete, and the overlay with it.
TEST(NanoEarlyAudio, TheOverlayNeverTakesTheCardFromAGame) {
    EXPECT_FALSE(cardIsOurs(true, false, false));
}

// It was the loudest there is.
TEST(NanoEarlyAudio, AVolumeNeverSavedIsTheVolumeBarsOwn) {
    const float first = gain(0.8f, "", "");
    EXPECT_FLOAT_EQ(first, gain(0.8f, "15", "10"));
    EXPECT_FLOAT_EQ(first, gain(0.8f, "15", ""));
    EXPECT_LT(first, 0.8f * 0.25f);
    EXPECT_GT(first, 0.8f * 0.15f);
}

TEST(NanoEarlyAudio, TheSavedVolumeFollowsAndroidsCurve) {
    EXPECT_FLOAT_EQ(gain(0.8f, "15", "0"), 0.0f);
    EXPECT_FLOAT_EQ(gain(0.8f, "15", "15"), 0.8f);
    EXPECT_FLOAT_EQ(gain(0.8f, "15", "25"), 0.8f);        // past the range: the top of it
    EXPECT_NEAR(gain(1.0f, "100", "60"), 0.1413f, 0.001f);   // -17 dB
    EXPECT_NEAR(gain(1.0f, "100", "20"), 0.0100f, 0.0001f);  // -40 dB
}
