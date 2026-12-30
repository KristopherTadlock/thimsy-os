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

// The XMB wave's rules without GL: a file is refused before it is read out of bounds, a failed load is
// not tried on every frame, and the frozen picture is built again exactly when something it shows changed.

#include <gtest/gtest.h>

#include <vector>

#include "NanoWaveRules.h"

using namespace android::waverules;

namespace {

std::vector<uint8_t> seqHeader(uint32_t frames, uint32_t grid = 128, uint32_t stride = 3, const char* magic = "WSQ2") {
    std::vector<uint8_t> raw(kSeqHeader, 0);
    memcpy(raw.data(), magic, 4);
    memcpy(raw.data() + 4, &frames, 4);
    memcpy(raw.data() + 8, &grid, 4);
    memcpy(raw.data() + 12, &stride, 4);
    return raw;
}

}  // namespace

TEST(WaveRules, TheShippedFilesAreTaken) {
    EXPECT_TRUE(geoOk(nullptr, 589824));                         // 128 x 128 x 9 floats
    EXPECT_TRUE(seqOk(seqHeader(85).data(), 8355864));           // 24 bytes and 85 keyframes
}

TEST(WaveRules, ShortOrForeignFilesAreRefused) {
    EXPECT_FALSE(geoOk(nullptr, 589823));
    EXPECT_FALSE(seqOk(seqHeader(85).data(), 8355863));          // cut off by one byte
    EXPECT_FALSE(seqOk(seqHeader(85).data(), 23));               // not even the header
    EXPECT_FALSE(seqOk(seqHeader(85, 128, 3, "WSQ1").data(), 8355864));
    EXPECT_FALSE(seqOk(seqHeader(85, 64).data(), 8355864));
    EXPECT_FALSE(seqOk(seqHeader(85, 128, 4).data(), 8355864));
}

TEST(WaveRules, TheFrameCountIsBounded) {
    EXPECT_FALSE(seqOk(seqHeader(0).data(), kMaxFileBytes));     // the average divides by it
    EXPECT_TRUE(seqOk(seqHeader(256).data(), kMaxFileBytes));
    EXPECT_FALSE(seqOk(seqHeader(257).data(), (size_t)1 << 30));
    EXPECT_FALSE(seqOk(seqHeader(0xffffffffu).data(), (size_t)1 << 30));
}

TEST(WaveRules, AFailedLoadWaitsLongerEachTime) {
    Retry r;
    EXPECT_TRUE(r.due(0));                                       // nothing failed yet
    int64_t now = 1000;
    for (int64_t wait : {2000, 4000, 8000, 16000, 32000, 60000, 60000}) {
        r.failed(now);
        EXPECT_EQ(wait, r.waitMs());
        EXPECT_FALSE(r.due(now + wait - 1));
        EXPECT_TRUE(r.due(now + wait));
        now += wait;
    }
    r.failed(now);
    r.reset();                                                   // the overlay comes back from its park
    EXPECT_TRUE(r.due(now));
    r.failed(now);
    EXPECT_EQ(2000, r.waitMs());
}

TEST(WaveRules, TheFrozenPictureStaysWhileNothingItShowsChanges) {
    const Scene built{3, 11, lightStep(0.5f)};
    EXPECT_TRUE(sceneCurrent(built, built, false, 0.0f, 0.0f));
    EXPECT_TRUE(sceneCurrent(built, {3, 11, lightStep(0.51f)}, false, 0.0f, 0.0f));   // within a step of dusk
    EXPECT_TRUE(sceneCurrent(built, built, false, 1.0f, 1.0f));                       // the music wave, arrived
}

TEST(WaveRules, TheFrozenPictureIsBuiltAgainForWhatItShows) {
    const Scene built{3, 11, lightStep(0.5f)};
    EXPECT_FALSE(sceneCurrent(built, {4, 11, built.light}, false, 0.0f, 0.0f));       // a colour or a size
    EXPECT_FALSE(sceneCurrent(built, {3, 0, built.light}, false, 0.0f, 0.0f));        // a new month
    EXPECT_FALSE(sceneCurrent(built, {3, 11, lightStep(0.53f)}, false, 0.0f, 0.0f));  // dusk went on
    EXPECT_FALSE(sceneCurrent(built, built, true, 0.0f, 0.0f));                       // a colour on its way
    EXPECT_FALSE(sceneCurrent(built, built, false, 1.0f, 0.0f));                      // the player just closed
    EXPECT_FALSE(sceneCurrent(built, built, false, 0.25f, 0.0f));                     // its wave still leaving
    EXPECT_FALSE(sceneCurrent(Scene(), built, false, 0.0f, 0.0f));                    // nothing built yet
}

TEST(WaveRules, ASecondScreenShowsTheMiddleOfAWiderPicture) {
    EXPECT_EQ(1.0f, shownWidth(1.0f, 1.0f));
    EXPECT_EQ(1.0f, shownWidth(0.75f, 0.75f));
    EXPECT_EQ(0.5625f, shownWidth(0.5625f, 1.0f));               // a square panel beside a 16:9 monitor
    EXPECT_EQ(1.0f, shownWidth(1.0f, 0.5625f));                  // wider than the picture: all of it
}

TEST(WaveRules, TheGlitterIsProjectedEveryOtherFrame) {
    GlitterClock c;
    c.newFrame();
    EXPECT_TRUE(c.draw(false));                                  // nothing uploaded yet
    for (int i = 0; i < 4; i++) {
        c.newFrame();
        EXPECT_FALSE(c.draw(false));
        c.newFrame();
        EXPECT_TRUE(c.draw(false));
    }
}

TEST(WaveRules, TwoScreensShareOneProjectionOfTheGlitter) {
    GlitterClock c;
    int projected = 0;
    for (int frame = 0; frame < 8; frame++) {
        c.newFrame();
        projected += c.draw(false) ? 1 : 0;                      // the second panel's wallpaper
        EXPECT_FALSE(c.draw(false));                             // the main one, in the same frame
    }
    EXPECT_EQ(4, projected);                                     // as with one screen
}

TEST(WaveRules, TheMusicPlayersGlitterComesAndGoesAtOnce) {
    GlitterClock c;
    c.newFrame();
    EXPECT_TRUE(c.draw(false));
    c.newFrame();
    EXPECT_TRUE(c.draw(true));                                   // the buffer holds only the first field
    c.newFrame();
    EXPECT_TRUE(c.draw(false));                                  // the second field was just freed
    c.newFrame();
    EXPECT_FALSE(c.draw(false));
}

TEST(WaveRules, GlitterNobodyDrawsStandsStill) {
    GlitterClock c;
    EXPECT_FALSE(c.newFrame());                                  // never drawn
    c.draw(false);
    EXPECT_TRUE(c.newFrame());
    EXPECT_FALSE(c.newFrame());                                  // another wallpaper since
    EXPECT_FALSE(c.newFrame());
    EXPECT_TRUE(c.draw(false));                                  // back: a fresh projection
    EXPECT_TRUE(c.newFrame());
}

// The shipped look of an ES-DE home's settings, Minima on a Background Colour, never shows the wave.
TEST(WaveRules, TheHomesQuickMenuShowsTheWaveOnlyWhereItCanBeSeen) {
    EXPECT_FALSE(homeMenuShowsWave(false, true));          // as shipped
    EXPECT_FALSE(homeMenuShowsWave(false, false));         // black
    EXPECT_FALSE(homeMenuShowsWave(true, true));           // the colour goes before a chosen wave
    EXPECT_TRUE(homeMenuShowsWave(true, false));
}

TEST(WaveRules, NothingIsDrawnUnderMinimasOwnPage) {
    EXPECT_TRUE(minimaCovers(true, false, false, false, false));
    EXPECT_FALSE(minimaCovers(false, false, false, false, false));   // the ES-DE home, another theme's, or the setup
    EXPECT_FALSE(minimaCovers(true, true, false, false, false));     // a video or the music
    EXPECT_FALSE(minimaCovers(true, false, true, false, false));     // the PSP clock over it
    EXPECT_FALSE(minimaCovers(true, false, false, true, false));     // the Wi-Fi wizard, in the XMB's look
    EXPECT_FALSE(minimaCovers(true, false, false, false, true));     // the controller test's glass, over a chosen wave
}

// CU-LOOK-8: the wave was the background of every screen a look had none of its own for.
TEST(WaveRules, OnlyTheXmbLookHasTheWave) {
    const auto has = [](bool minima, bool esde, bool nds, int effect, bool chosen, bool music = false) {
        return lookHasWave(minima, esde, nds, effect, chosen, music);
    };
    for (int effect : {0, 5, 21, 22}) {
        EXPECT_TRUE(has(false, false, false, effect, false)) << effect;    // the XMB, as ever
        EXPECT_FALSE(has(true, false, false, effect, false)) << effect;    // Minima, or lent to ES-DE
        EXPECT_FALSE(has(false, true, false, effect, false)) << effect;    // the ES-DE home
        EXPECT_EQ(effect == 22, has(false, false, true, effect, false)) << effect;   // the DSi look's own choice
        for (int look = 0; look < 4; look++)                               // the player's XMB Waves
            EXPECT_TRUE(has(look == 1, look == 2, look == 3, effect, false, true)) << look << " " << effect;
    }
    EXPECT_TRUE(has(true, false, false, 22, homeMenuShowsWave(true, false)));    // a wave the user chose
    EXPECT_TRUE(has(false, true, false, 22, homeMenuShowsWave(true, false)));
    EXPECT_FALSE(has(true, false, false, 22, homeMenuShowsWave(true, true)));    // hidden by a Background Colour
    EXPECT_FALSE(has(false, true, false, 22, homeMenuShowsWave(true, true)));
}

TEST(WaveRules, DsiCoversOnlyWhatItDraws) {
    EXPECT_TRUE(ndsCovers(true, 0, false, false));
    EXPECT_FALSE(ndsCovers(true, 22, false, false));   // a Background Effect
    EXPECT_FALSE(ndsCovers(true, 5, false, false));
    EXPECT_FALSE(ndsCovers(true, 0, true, false));     // a video or the music
    EXPECT_FALSE(ndsCovers(true, 0, false, true));     // the PSP clock
    EXPECT_FALSE(ndsCovers(false, 0, false, false));   // another look
}

TEST(WaveRules, TheStillPictureIsMadeOnceForWhatItShows) {
    const auto key = [](float r, float g, float b, uint32_t wallpaper, int w, int h) {
        StillKey k;
        k.r = r; k.g = g; k.b = b; k.wallpaper = wallpaper; k.w = w; k.h = h;
        return k;
    };
    const StillKey made = key(0.1f, 0.2f, 0.3f, 0, 64, 64);
    EXPECT_TRUE(made == key(0.1f, 0.2f, 0.3f, 0, 64, 64));
    EXPECT_FALSE(made == key(0.9f, 0.2f, 0.3f, 0, 64, 64));
    EXPECT_FALSE(made == key(0.1f, 0.9f, 0.3f, 0, 64, 64));
    EXPECT_FALSE(made == key(0.1f, 0.2f, 0.9f, 0, 64, 64));
    EXPECT_FALSE(made == key(0.1f, 0.2f, 0.3f, 7, 64, 64));
    EXPECT_FALSE(made == key(0.1f, 0.2f, 0.3f, 0, 90, 64));
    EXPECT_FALSE(made == key(0.1f, 0.2f, 0.3f, 0, 64, 90));
    EXPECT_FALSE(StillKey{} == key(0.0f, 0.0f, 0.0f, 0, 64, 64));   // none made yet, and the background is black
}

// CU-QUICK-RAISE-9: the way home from a game showed the ES-DE home with the wave loaded and drawn under it.
TEST(WaveRules, TheStillWallpaperIsWholeOnlyForTheClock) {
    EXPECT_EQ(90, stillSide(720.0f, false));
    EXPECT_EQ(720, stillSide(720.0f, true));
    EXPECT_EQ(8, stillSide(40.0f, false));   // never too small to make
    EXPECT_EQ(8, stillSide(0.0f, true));
}

TEST(WaveRules, TheEsdeHomeHasNoWaveUnderIt) {
    EXPECT_TRUE(esdeCovers(true, false, false, false, false, false));
    EXPECT_TRUE(esdeCovers(true, false, false, true, true, true));      // its start menu, over anything of its own
    EXPECT_FALSE(esdeCovers(false, false, false, false, false, false)); // another theme's home
    EXPECT_FALSE(esdeCovers(true, true, false, true, false, false));    // a video or the music
    EXPECT_FALSE(esdeCovers(true, false, true, false, false, false));   // the Quick Menu, a settings screen
    EXPECT_FALSE(esdeCovers(true, false, false, false, true, false));   // a dialog in the XMB's look
    EXPECT_FALSE(esdeCovers(true, false, false, false, false, true));   // the keyboard
}
