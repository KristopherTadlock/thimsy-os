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

// NanoEsdeArt.h: which of the theme engine's pictures stay in graphics memory, and the size of one that is
// drawn at a changing size.

#include "NanoEsdeArt.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

using android::esdeart::fit;
using android::esdeart::restingScale;
using android::esdeart::standsInBetter;
using android::esdeart::trimTransparent;
using android::esdeart::Use;

namespace {

constexpr size_t kScreen = 1024u * 768u * 4u;

std::string background(int system) { return "/themes/t/" + std::to_string(system) + "/bg.webp"; }

// A frame that draws these pictures, making the ones that are not there. Returns how many it made.
int draw(Use* use, std::set<std::string>* have, const std::vector<std::string>& keys, size_t bytes) {
    use->frame();
    for (const std::string& k : use->over()) have->erase(k);
    int made = 0;
    for (const std::string& k : keys) {
        if (have->insert(k).second) { use->made(k, bytes); made++; }
        use->drawn(k);
    }
    return made;
}

}  // namespace

TEST(EsdeArtUse, AHundredBackgroundsScrolledThroughStayUnderTheLimit) {
    Use use;
    std::set<std::string> have;
    size_t most = 0;
    for (int s = 0; s < 100; s++) {
        draw(&use, &have, {background(s)}, kScreen);
        most = std::max(most, use.bytes());
        EXPECT_EQ(have.size() * kScreen, use.bytes());
    }
    EXPECT_LE(most, Use::kMaxBytes + kScreen);   // the one just made
    EXPECT_EQ(0, draw(&use, &have, {background(99)}, kScreen));
    EXPECT_EQ(0, draw(&use, &have, {background(95)}, kScreen));   // the last ones seen are still there
    EXPECT_EQ(1, draw(&use, &have, {background(0)}, kScreen));
}

TEST(EsdeArtUse, AScreenThatNeedsMoreThanTheLimitKeepsAllItDraws) {
    Use use;
    std::set<std::string> have;
    std::vector<std::string> screen;
    for (int i = 0; i < 60; i++) screen.push_back(background(i));   // 180 MB
    EXPECT_EQ(60, draw(&use, &have, screen, kScreen));
    for (int f = 0; f < 10; f++) EXPECT_EQ(0, draw(&use, &have, screen, kScreen));
    EXPECT_EQ(60u, have.size());
}

TEST(EsdeArtUse, NothingGoesWhileAMenuIsOpenOverSuchAScreen) {
    Use use;
    std::set<std::string> have;
    std::vector<std::string> screen;
    for (int i = 0; i < 60; i++) screen.push_back(background(i));
    draw(&use, &have, screen, kScreen);
    draw(&use, &have, screen, kScreen);
    for (int f = 0; f < 10; f++) draw(&use, &have, {}, kScreen);   // the Quick Menu, the home not drawn
    EXPECT_EQ(0, draw(&use, &have, screen, kScreen));
}

TEST(EsdeArtUse, OneDrawnInTheLastFrameOnlyStays) {
    Use use;
    use.made("last", Use::kMaxBytes);
    use.frame();
    use.made("now", kScreen);
    EXPECT_TRUE(use.over().empty());
    use.frame();
    use.drawn("now");
    use.made("next", kScreen);
    EXPECT_EQ(std::vector<std::string>{"last"}, use.over());
    EXPECT_EQ(2 * kScreen, use.bytes());
}

TEST(EsdeArtUse, AStepBackAndForthDecodesNoAnimationAgain) {
    // A 64 MB animation for each system, over a full-screen background. Returns the animations made.
    Use use;
    std::set<std::string> have;
    size_t most = 0;
    auto visit = [&](int system) {
        int decoded = 0;
        for (int f = 0; f < 3; f++) {
            use.frame();
            for (const std::string& k : use.over()) have.erase(k);
            const std::string anim = background(system) + " anim";
            if (have.insert(background(system)).second) use.made(background(system), kScreen);
            if (have.insert(anim).second) { use.made(anim, 64u << 20, true); decoded++; }
            use.drawn(background(system));
            use.drawn(anim);
        }
        most = std::max(most, use.bytes());
        return decoded;
    };
    for (int s = 0; s < 3; s++) EXPECT_EQ(1, visit(s));
    for (int i = 0; i < 5; i++) {
        EXPECT_EQ(0, visit(1));
        EXPECT_EQ(0, visit(2));
    }
    EXPECT_EQ(1, visit(0));   // two steps away: it went
    EXPECT_EQ(2 * (64u << 20) + kScreen, most);
}

TEST(EsdeArtUse, PicturesGoBeforeAnAnimationDrawnLongerAgo) {
    Use use;
    use.made("anim 1", 8u << 20, true);
    use.made("anim 2", 8u << 20, true);
    use.frame();
    use.made("cover", 60u << 20);
    use.frame();
    use.frame();
    use.made("now", 60u << 20);
    EXPECT_EQ(std::vector<std::string>{"cover"}, use.over());
    EXPECT_EQ(76u << 20, use.bytes());
}

TEST(EsdeArtUse, APictureMadeAgainLargerCountsOnceAndAForgottenOneNot) {
    Use use;
    use.made("logo", 1000);
    use.made("logo", 4000);
    EXPECT_EQ(4000u, use.bytes());
    use.made("cover", 500);
    use.forget("logo");
    use.forget("logo");
    EXPECT_EQ(500u, use.bytes());
    use.drawn("logo");   // not made: nothing to count
    EXPECT_EQ(1u, use.size());
    use.clear();
    EXPECT_EQ(0u, use.bytes());
}

TEST(EsdeArtScale, ASlideMakesALogoAtTwoSizesOnly) {
    std::set<int> sizes;
    for (int i = 0; i <= 100; i++) {
        const float ss = 1.0f + (1.2f - 1.0f) * ((float)i / 100.0f);   // a neighbour becoming the focused one
        sizes.insert((int)(160.0f * restingScale(ss, 1.0f, 1.2f)));
    }
    EXPECT_EQ((std::set<int>{160, (int)(160.0f * 1.2f)}), sizes);
}

TEST(EsdeArtScale, AtRestItIsMadeAtTheSizeItIsDrawn) {
    EXPECT_EQ(1.0f, restingScale(1.0f, 1.0f, 1.2f));
    EXPECT_EQ(1.2f, restingScale(1.2f, 1.0f, 1.2f));
    EXPECT_EQ(1.0f, restingScale(1.0f, 1.0f, 0.7f));   // a focused item smaller than the others
    EXPECT_EQ(0.7f, restingScale(0.7f, 1.0f, 0.7f));
    EXPECT_EQ(1.0f, restingScale(1.0f, 1.0f, 1.0f));
}

TEST(EsdeArtScale, NeverDrawnAtLessThanHalfItsSize) {
    EXPECT_EQ(1.0f, restingScale(1.4f, 1.0f, 3.0f));
    EXPECT_EQ(3.0f, restingScale(1.6f, 1.0f, 3.0f));
}

TEST(EsdeArtFit, KeepsTheShapeInTheBox) {
    EXPECT_EQ(std::make_pair(100, 50), fit(200, 100, 100, 100));
    EXPECT_EQ(std::make_pair(80, 40), fit(200, 100, 200, 40));
    EXPECT_EQ(std::make_pair(240, 120), fit(200, 100, 240, 240));
    EXPECT_EQ(std::make_pair(100, 1), fit(4000, 2, 100, 100));   // never nothing
    EXPECT_EQ(std::make_pair(0, 0), fit(0, 0, 100, 100));
}

TEST(EsdeArtFit, TheSmallestLargeEnoughStandsInElseTheLargest) {
    auto pick = [](const std::vector<int>& have, int want) {
        int best = 0;
        for (int w : have) if (standsInBetter(w, best, want)) best = w;
        return best;
    };
    EXPECT_EQ(120, pick({80, 200, 120}, 100));
    EXPECT_EQ(120, pick({120, 200, 80}, 100));
    EXPECT_EQ(80, pick({40, 80, 60}, 100));
    EXPECT_EQ(100, pick({200, 100}, 100));
    EXPECT_EQ(0, pick({}, 100));
}

// CU-MENU-MEMORY-5.
TEST(EsdeArt, TheLimitFollowsTheRamAndTheScreen) {
    constexpr size_t MB = 1u << 20;
    EXPECT_EQ(Use::limitFor(980 * 1024, 640, 480), 40 * MB);           // 1 GB
    EXPECT_EQ(Use::limitFor(1970 * 1024, 640, 480), 64 * MB);          // 2 GB
    EXPECT_EQ(Use::limitFor(2900 * 1024, 640, 480), 128 * MB);         // 3 GB
    EXPECT_EQ(Use::limitFor(-1, 640, 480), 128 * MB);                  // not known
    EXPECT_EQ(Use::limitFor(980 * 1024, 1280, 720), (size_t)1280 * 720 * 64);   // 16 screens
    EXPECT_EQ(Use::limitFor(980 * 1024, 2560, 1440), 128 * MB);        // a monitor: never over the old limit
}

TEST(EsdeArt, ALowerLimitHoldsAndNeverTakesWhatIsShown) {
    Use use;
    use.limit(10 << 20);
    for (int i = 0; i < 6; i++) { use.frame(); use.made("old" + std::to_string(i), 2 << 20); }
    use.frame();
    use.frame();
    for (int i = 0; i < 6; i++) use.made("now" + std::to_string(i), 2 << 20);
    use.over();
    EXPECT_EQ(use.size(), 6u);                 // all of this frame's, over the limit
    EXPECT_EQ(use.bytes(), (size_t)12 << 20);
}

// 1 GB: a theme with a 31 MB animation on the screen. Its pictures have the 40 MB to themselves.
TEST(EsdeArt, AnAnimationTakesNoRoomFromThePictures) {
    constexpr size_t MB = 1u << 20;
    Use use;
    use.limit(40 * MB);
    std::set<std::string> have;
    const auto step = [&](int logo) {
        use.made("anim", 31 * MB, /*animation=*/true);
        return draw(&use, &have, {"logo" + std::to_string(logo)}, 2 * MB);
    };
    for (int i = 0; i < 14; i++) EXPECT_EQ(step(i), 1);
    for (int i = 13; i >= 0; i--) EXPECT_EQ(step(i), 0);   // all the way back: nothing decoded again
    for (int i = 14; i < 60; i++) step(i);
    EXPECT_LE(use.bytes(), (40 + 31 + 2) * MB);            // and they still have a limit
    EXPECT_EQ(step(59), 0);
}

// 1 GB: an animation of 25 MB for each system, over three systems and back.
TEST(EsdeArt, AnimationsOfThreeSystemsStayUnderALowLimit) {
    constexpr size_t MB = 1u << 20;
    Use use;
    use.limit(40 * MB);
    std::set<std::string> have;
    size_t most = 0;
    const auto visit = [&](int system) {
        int decoded = 0;
        for (int f = 0; f < 3; f++) {
            use.frame();
            for (const std::string& k : use.over()) have.erase(k);
            const std::string anim = "anim" + std::to_string(system);
            if (have.insert(anim).second) { use.made(anim, 25 * MB, true); decoded++; }
            use.drawn(anim);
        }
        most = std::max(most, use.bytes());
        return decoded;
    };
    for (int s = 0; s < 3; s++) EXPECT_EQ(visit(s), 1);
    for (const int s : {1, 0, 1, 2}) EXPECT_EQ(visit(s), 0);
    for (int s = 3; s < 20; s++) visit(s);
    EXPECT_LE(most, Use::kMaxBytes + 25 * MB);   // the one just made
}

// CU-MENU-MEMORY-8: an app starts over the home, and the home stays.
TEST(EsdeArt, BehindAnAppTheLastPicturesStay) {
    Use use;
    std::set<std::string> have;
    for (int s = 0; s < 40; s++) draw(&use, &have, {background(s)}, kScreen);   // 3 MB each: 120
    const size_t before = use.bytes();
    std::vector<std::string> gone = use.downTo(Use::kBehindAppBytes);
    EXPECT_LE(use.bytes(), Use::kBehindAppBytes);
    EXPECT_EQ(use.bytes() + gone.size() * kScreen, before);
    EXPECT_EQ(use.size(), 10u);
    EXPECT_EQ(std::count(gone.begin(), gone.end(), background(0)), 1);     // the oldest goes
    EXPECT_EQ(std::count(gone.begin(), gone.end(), background(39)), 0);    // the last one stays
    EXPECT_TRUE(use.downTo(Use::kBehindAppBytes).empty());                 // the next park finds nothing
}

TEST(EsdeArt, BehindAnAppTheScreenShownLastStaysWhole) {
    Use use;
    std::set<std::string> have;
    std::vector<std::string> screen;
    for (int i = 0; i < 20; i++) screen.push_back(background(i));   // 60 MB: a big monitor
    draw(&use, &have, {"/old.webp"}, kScreen);
    use.frame();
    use.frame();
    draw(&use, &have, screen, kScreen);
    EXPECT_EQ(use.downTo(Use::kBehindAppBytes), std::vector<std::string>{"/old.webp"});
    EXPECT_EQ(use.size(), 20u);
}

// The app was started from Applications or the Quick Menu, open over the home for some time.
TEST(EsdeArt, BehindAnAppTheScreenUnderAMenuStaysWhole) {
    Use use;
    std::set<std::string> have;
    std::vector<std::string> screen;
    for (int i = 0; i < 20; i++) screen.push_back(background(i));   // 60 MB
    draw(&use, &have, {"/old.webp"}, kScreen);
    use.theme();
    for (int f = 0; f < 3; f++) {
        draw(&use, &have, screen, kScreen);
        use.theme();
    }
    for (int f = 0; f < 100; f++) draw(&use, &have, {"/status.svg"}, 4096);   // the menu
    EXPECT_EQ(use.downTo(Use::kBehindAppBytes), std::vector<std::string>{"/old.webp"});
    EXPECT_EQ(draw(&use, &have, screen, kScreen), 0);
    use.clear();                                                    // another theme: nothing of this is left
    use.made("a", 40u << 20);
    for (int f = 0; f < 3; f++) use.frame();
    EXPECT_EQ(use.downTo(Use::kBehindAppBytes), std::vector<std::string>{"a"});
}

TEST(EsdeArt, TrimmingTakesTheTransparentPaddingOff) {
    // 4x3, content in x 1..2, y 1..2.
    std::vector<unsigned char> px(4 * 3 * 4, 0);
    for (int y = 1; y <= 2; y++)
        for (int x = 1; x <= 2; x++) px[((size_t)y * 4 + x) * 4 + 3] = 255;
    int w = 4, h = 3;
    EXPECT_TRUE(trimTransparent(&px, &w, &h));
    EXPECT_EQ(w, 2);
    EXPECT_EQ(h, 2);
    EXPECT_EQ(px.size(), 2u * 2u * 4u);
    EXPECT_EQ(px[3], 255);
    // Trimmed already, opaque, and wholly transparent pictures are left alone.
    EXPECT_FALSE(trimTransparent(&px, &w, &h));
    std::vector<unsigned char> opaque(2 * 2 * 4, 255);
    int ow = 2, oh = 2;
    EXPECT_FALSE(trimTransparent(&opaque, &ow, &oh));
    EXPECT_EQ(ow, 2);
    std::vector<unsigned char> empty(3 * 3 * 4, 0);
    int ew = 3, eh = 3;
    EXPECT_FALSE(trimTransparent(&empty, &ew, &eh));
    EXPECT_EQ(ew, 3);
    EXPECT_EQ(eh, 3);
    // A faint glow/shadow around the content (the system pictures' padding, owner 2027-01-01) is
    // not content: 6x6, glow at alpha 32 everywhere, opaque content in x 2..3, y 2..3.
    std::vector<unsigned char> glow(6 * 6 * 4, 0);
    for (size_t i = 3; i < glow.size(); i += 4) glow[i] = 32;
    for (int y = 2; y <= 3; y++)
        for (int x = 2; x <= 3; x++) glow[((size_t)y * 6 + x) * 4 + 3] = 255;
    int gw = 6, gh = 6;
    EXPECT_TRUE(trimTransparent(&glow, &gw, &gh));
    EXPECT_EQ(gw, 2);
    EXPECT_EQ(gh, 2);
}

TEST(EsdeArt, BehindAnAppPicturesGoBeforeTheAnimationDrawnLast) {
    Use use;
    use.frame();
    use.made("anim", 40u << 20, /*animation=*/true);
    use.made("still", 10u << 20);
    for (int i = 0; i < 3; i++) use.frame();
    EXPECT_EQ(use.downTo(Use::kBehindAppBytes), std::vector<std::string>{"still"});   // decoding it again would hitch
}
