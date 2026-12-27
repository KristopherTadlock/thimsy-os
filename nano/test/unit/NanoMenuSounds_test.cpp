// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project

#include <gtest/gtest.h>

#include "NanoMenuSounds.h"

using menusounds::Music;
using menusounds::ThemeClip;

TEST(NanoMenuSounds, TheMusicOpensOnceThenLoops) {
    Music m;
    EXPECT_EQ(m.tick(true, 0), Music::Do::Open);
    EXPECT_EQ(m.tick(true, 16), Music::Do::Nothing);   // still opening
    EXPECT_TRUE(m.opened(true, 20));
    EXPECT_EQ(m.tick(true, 32), Music::Do::Loop);
}

TEST(NanoMenuSounds, TheMusicStopsOnceAndComesBack) {
    Music m;
    m.tick(true, 0);
    m.opened(true, 10);
    EXPECT_EQ(m.tick(false, 20), Music::Do::Stop);
    EXPECT_EQ(m.tick(false, 36), Music::Do::Nothing);
    EXPECT_EQ(m.tick(true, 52), Music::Do::Open);
}

// The power button pressed just after the home came up: the music began behind the dark screen.
TEST(NanoMenuSounds, TheScreenGoingDarkEndsAnOpenUnderWay) {
    Music m;
    m.tick(true, 0);
    EXPECT_FALSE(m.rest());                    // the thread has the player
    EXPECT_FALSE(m.opened(true, 3000));        // so it closes it
    EXPECT_EQ(m.tick(true, 3001), Music::Do::Nothing);   // awake again, not closed yet
    m.closed();
    EXPECT_EQ(m.tick(true, 3017), Music::Do::Open);      // no wait: nothing had failed
}

// A game started from the home while the music was being opened; no tick comes once the game has the screen.
TEST(NanoMenuSounds, AGameStartedDuringTheOpenIsNotPlayedOver) {
    Music m;
    m.tick(true, 0);
    EXPECT_EQ(m.tick(false, 16), Music::Do::Nothing);
    EXPECT_FALSE(m.opened(true, 500));
}

TEST(NanoMenuSounds, RestClosesWhatPlaysOrStandsStoppedAndNothingElse) {
    Music m;
    EXPECT_FALSE(m.rest());                    // never opened: the Quick Menu over a game
    m.tick(true, 0);
    m.opened(true, 10);
    EXPECT_TRUE(m.rest());
    EXPECT_FALSE(m.rest());
    m.tick(true, 20);
    m.opened(true, 30);
    m.tick(false, 40);                         // stopped, its stream still open
    EXPECT_TRUE(m.rest());
}

// A cold boot, before Android can open a file's sound: a thread was started with every frame.
TEST(NanoMenuSounds, AnOpenThatFailedIsNotTriedWithEveryFrame) {
    Music m;
    m.tick(true, 1000);
    EXPECT_FALSE(m.opened(false, 1010));
    m.closed();
    EXPECT_EQ(m.tick(true, 1016), Music::Do::Nothing);
    EXPECT_EQ(m.tick(true, 1010 + Music::kRetryMs), Music::Do::Open);
}

TEST(NanoMenuSounds, AThemesSoundIsLoadedOnceThenPlayed) {
    ThemeClip c;
    EXPECT_EQ(c.press(""), ThemeClip::Do::Nothing);   // the theme has none
    EXPECT_EQ(c.press("/a/scroll.wav"), ThemeClip::Do::Load);
    EXPECT_EQ(c.press("/a/scroll.wav"), ThemeClip::Do::Nothing);
    c.loaded("/a/scroll.wav", true);
    EXPECT_EQ(c.press("/a/scroll.wav"), ThemeClip::Do::Play);
    EXPECT_EQ(c.press("/b/scroll.wav"), ThemeClip::Do::Load);   // another theme's
}

// A theme whose sound is missing, or not a WAV: it was read from the card at every step through the list.
TEST(NanoMenuSounds, ASoundThatDoesNotLoadIsNotReadAtEveryPress) {
    ThemeClip c;
    c.press("/a/scroll.wav");
    c.loaded("/a/scroll.wav", false);
    EXPECT_EQ(c.press("/a/scroll.wav"), ThemeClip::Do::Nothing);
    EXPECT_EQ(c.press("/b/scroll.wav"), ThemeClip::Do::Load);
}

// A theme updated in place keeps its paths; the old sound stayed until a restart.
TEST(NanoMenuSounds, AThemeLoadedAgainHasItsSoundsReadAgain) {
    ThemeClip c;
    c.press("/a/scroll.wav");
    c.forget();                                // the thread is still at it
    c.loaded("/a/scroll.wav", true);
    EXPECT_EQ(c.press("/a/scroll.wav"), ThemeClip::Do::Play);
    c.forget();
    EXPECT_EQ(c.press("/a/scroll.wav"), ThemeClip::Do::Load);
}
