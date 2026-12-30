// The volume and brightness bar over a game, drawn by the parked overlay (NanoHudPark.h,
// parity-08): one frame per step, at most 30 a second, the bar gone 1500 ms after the last step,
// a banner drawn into the bar's frame, and a parked loop that never spins.

#include <gtest/gtest.h>

#include "NanoHudPark.h"
#include "NanoSliderHud.h"

#include <algorithm>
#include <vector>

using namespace android::hudpark;

namespace {

// A tick with no banner on the layer; Draw is followed by the frame, as hudParkedTick does.
Action tickDraw(Park& p, int64_t now, bool stepped, bool bannerUp = false, int64_t gen = 0) {
    const Action a = p.tick(now, stepped, bannerUp, gen);
    if (a == Action::Draw) p.drawn(now, bannerUp, gen);
    return a;
}

}  // namespace

// One press over a game with the Quick Menu up is one step on the bar, whichever of the platform's report
// and the key reaches Nano first (NanoMenuInput.cpp's volume branch, hudShownTick).
TEST(HudPark, OnePressIsOneStepWhicheverComesFirst) {
    const auto bar = [](bool overlay, bool shown, bool present, const char* order) {
        int level = 10;   // as published before the press; the platform steps it to 11
        for (const char* c = order; *c; ++c) {
            if (*c == 'k' && !stepsOwnBar(overlay, shown, present)) level += 1;   // adjustVolume
            if (*c == 's' && stepsOwnBar(overlay, shown, present)) level = 11;    // hudApplyStep
        }
        return level;
    };
    EXPECT_EQ(bar(true, true, true, "sk"), 11);    // the report first: the reported two steps
    EXPECT_EQ(bar(true, true, true, "ks"), 11);
    EXPECT_EQ(bar(false, false, true, "k"), 11);   // the home: Nano's key
    EXPECT_EQ(bar(true, true, false, "k"), 11);    // the firmware: no steps
}

TEST(HudPark, TheParkedOverlayReadsNoKeyOfItsOwn) {
    EXPECT_FALSE(stepsOwnBar(true, false, true));   // parked: hudParkedTick has the steps, no key is read
    EXPECT_FALSE(stepsOwnBar(false, true, true));
}

// Volume Up held at the home: the bar goes with the level the platform steps (it stopped at the first step).
TEST(HudPark, AHeldKeyMovesTheHomesBarWithTheLevel) {
    const auto held = [](bool platformSteps) {
        int index = 12;   // 60 of 100, a new card's level
        for (int value : {1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 0})
            if (keyStepsBar(value, platformSteps)) index = std::min(20, index + 1);
        return index;
    };
    EXPECT_EQ(held(true), 20);    // thimsy-session: the press and seven repeats reach 100
    EXPECT_EQ(held(false), 13);   // the firmware's bar: the press alone, as before
}

namespace {

// The middle row of the parked bar's picture: nano_slider::draw on a cleared canvas with the overlay's
// blending (NanoMenu::setUiBlend) or none, then the game's plane under it, premultiplied and limited to
// white as the display does it. Grey is enough: the bar has no colour.
struct RowCanvas {
    float vw, vh;
    bool blend;
    std::vector<float> c, a;
    RowCanvas(float w, float h, bool b) : vw(w), vh(h), blend(b), c((size_t)w, 0.0f), a((size_t)w, 0.0f) {}
    void rect(float x, float y, float w, float h, float r, float, float, float al) {
        const float s = nano_slider::scaleFor(vw, vh);
        const float row = nano_slider::Spec::kTopMargin * s + nano_slider::panelHeight(vw, vh) * 0.5f;
        if (row < y || row >= y + h) return;
        for (size_t i = 0; i < c.size(); i++) {
            if ((float)i + 0.5f < x || (float)i + 0.5f >= x + w) continue;
            c[i] = blend ? r * al + c[i] * (1.0f - al) : r;
            a[i] = blend ? al + a[i] * (1.0f - al) : al;
        }
    }
    void text(const char*, float, float, float, float, float, float, float) {}
    float measure(const char*, float) { return 40.0f; }
    float shown(size_t i, float game) const { return std::min(1.0f, c[i] + game * (1.0f - a[i])); }
};

// How much of the bar looks white over a game of this grey, in percent.
int whitePercent(int pct, bool blend, float game) {
    RowCanvas row(640.0f, 480.0f, blend);
    float r[8];
    nano_slider::draw(row, 640.0f, 480.0f, nano_slider::kVolume, pct, 0, r);
    int white = 0, all = 0;
    for (size_t i = (size_t)ceilf(r[4]); (float)i + 1.0f <= r[4] + r[6]; i++) {
        all++;
        if (row.shown(i, game) > 0.95f) white++;
    }
    return (white * 100 + all / 2) / all;
}

}  // namespace

// Volume over a game on a 640x480 panel looked full at every level: the parked frame was drawn without
// blending, and the track's 25% white then shows as white. NanoMenu::drawParkedHudBars sets the UI's blending.
TEST(HudPark, TheBarOverAGameShowsItsLevel) {
    for (float game : {0.0f, 0.5f, 1.0f}) {
        for (int pct = 0; pct <= 100; pct += 5) {
            EXPECT_LE(abs(whitePercent(pct, true, game) - pct), 1) << pct << " over " << game;
            EXPECT_EQ(whitePercent(pct, false, game), 100) << "what was seen, at " << pct;
        }
    }
}

TEST(HudPark, NothingWithoutAStep) {
    Park p;
    EXPECT_EQ(p.tick(1000, false, false, 0), Action::None);
    EXPECT_EQ(p.tick(1000, false, true, 3), Action::None);   // a banner alone is the banner's
    EXPECT_EQ(p.waitMs(1000), kRepollMs);
    EXPECT_FALSE(p.liveAt(1000));
}

TEST(HudPark, OneStepDrawsOnceThenHidesAt1500) {
    Park p;
    EXPECT_EQ(tickDraw(p, 10000, true), Action::Draw);
    EXPECT_TRUE(p.layerShown());
    EXPECT_TRUE(p.liveAt(10000));
    // The bar is still between steps: no more frames.
    for (int64_t t = 10010; t < 11500; t += 10) EXPECT_EQ(tickDraw(p, t, false), Action::None) << t;
    EXPECT_EQ(p.tick(11500, false, false, 0), Action::Hide);
    EXPECT_FALSE(p.layerShown());
    EXPECT_FALSE(p.liveAt(11500));
    EXPECT_EQ(p.tick(11600, false, false, 0), Action::None);
}

TEST(HudPark, TwoStepsApartGiveTwoFramesAndOneHide) {
    Park p;
    int draws = 0, hides = 0;
    for (int64_t t = 20000; t <= 23000; t += 5) {
        const Action a = tickDraw(p, t, t == 20000 || t == 20100);
        draws += a == Action::Draw;
        hides += a == Action::Hide;
        if (a == Action::Hide) EXPECT_EQ(t, 21600);   // 1500 ms after the second step
    }
    EXPECT_EQ(draws, 2);
    EXPECT_EQ(hides, 1);
}

TEST(HudPark, TwoStepsInsideTheCapGiveOneCappedFrame) {
    Park p;
    EXPECT_EQ(tickDraw(p, 30000, true), Action::Draw);
    EXPECT_EQ(tickDraw(p, 30010, true), Action::None);   // held back by the cap
    EXPECT_TRUE(p.pending());
    EXPECT_EQ(p.waitMs(30010), 23);                      // the loop wakes when the cap lets it draw
    EXPECT_EQ(tickDraw(p, 30020, false), Action::None);
    EXPECT_EQ(tickDraw(p, 30033, false), Action::Draw);  // the held step's frame
    EXPECT_FALSE(p.pending());
    EXPECT_EQ(p.tick(31510, false, false, 0), Action::Hide);   // 1500 ms after the second step
}

TEST(HudPark, AHeldKeyDrawsAtMost30ASecond) {
    Park p;
    int draws = 0;
    // A step every 10 ms for one second (a held key's repeats).
    for (int64_t t = 40000; t < 41000; t += 1) {
        const Action a = tickDraw(p, t, t % 10 == 0);
        draws += a == Action::Draw;
    }
    EXPECT_GE(draws, 29);
    EXPECT_LE(draws, 31);
}

TEST(HudPark, ABannerComingOrGoingDrawsAgain) {
    Park p;
    EXPECT_EQ(tickDraw(p, 50000, true), Action::Draw);
    EXPECT_EQ(tickDraw(p, 50100, false), Action::None);
    // A banner comes: the bar's frame is drawn again with it.
    EXPECT_EQ(tickDraw(p, 50200, false, true, 7), Action::Draw);
    EXPECT_EQ(tickDraw(p, 50300, false, true, 7), Action::None);
    // Another banner (a new generation): again.
    EXPECT_EQ(tickDraw(p, 50400, false, true, 8), Action::Draw);
    // It goes: again, without it.
    EXPECT_EQ(tickDraw(p, 50500, false, false, 0), Action::Draw);
    EXPECT_EQ(tickDraw(p, 50600, false, false, 0), Action::None);
}

TEST(HudPark, ABannerStillUpAtTheDeadlineIsDrawnAlone) {
    Park p;
    EXPECT_EQ(tickDraw(p, 60000, true, true, 2), Action::Draw);
    EXPECT_EQ(p.tick(61500, false, true, 2), Action::RedrawBannerAlone);
    EXPECT_FALSE(p.layerShown());
    EXPECT_EQ(p.tick(61600, false, true, 2), Action::None);
}

TEST(HudPark, ABarNeverDrawnExpiresWithoutAHide) {
    // A step whose frame could never be drawn (the screens off for its whole time).
    Park p;
    EXPECT_EQ(p.tick(70000, true, false, 0), Action::Draw);   // not drawn: the caller could not
    EXPECT_TRUE(p.pending());
    EXPECT_EQ(p.tick(70500, false, false, 0), Action::Draw);
    EXPECT_EQ(p.tick(71500, false, false, 0), Action::Expire);
    EXPECT_FALSE(p.pending());
}

TEST(HudPark, ABlockedDrawNeverSpinsTheLoop) {
    Park p;
    EXPECT_EQ(tickDraw(p, 80000, true), Action::Draw);
    // A step whose frame the focus ring (or the screens) holds back past the cap.
    EXPECT_EQ(p.tick(80100, true, false, 0), Action::Draw);   // not drawn
    EXPECT_TRUE(p.pending());
    for (int64_t t = 80100; t < 81600; t += 7) {
        const int64_t w = p.waitMs(t);
        EXPECT_GE(w, std::min<int64_t>(kRepollMs, 81600 - t)) << t;   // the deadline or the re-poll
        EXPECT_GE(w, 1);
    }
    // Only the cap itself shortens the wait.
    Park q;
    EXPECT_EQ(tickDraw(q, 90000, true), Action::Draw);
    EXPECT_EQ(q.tick(90005, true, false, 0), Action::None);
    EXPECT_EQ(q.waitMs(90005), 28);
    // Past the deadline: one short wait, and the next tick ends the bar.
    EXPECT_EQ(q.waitMs(91600), 1);
}

TEST(HudPark, TheWaitFollowsTheDeadline) {
    Park p;
    EXPECT_EQ(tickDraw(p, 100000, true), Action::Draw);
    EXPECT_EQ(p.waitMs(100000), kRepollMs);
    EXPECT_EQ(p.waitMs(101400), 100);   // 100 ms to the deadline
    EXPECT_EQ(p.tick(101500, false, false, 0), Action::Hide);
    EXPECT_EQ(p.waitMs(101500), kRepollMs);
}

TEST(HudPark, ARaiseInBetweenEndsTheParkedBar) {
    // Volume, the Quick Menu opened and closed within 1.5 s (its hide took the layer), Volume
    // again: the new frame is drawn and shown (hudParkedTick always shows it).
    Park p;
    EXPECT_EQ(tickDraw(p, 110000, true), Action::Draw);
    p.raised();
    EXPECT_FALSE(p.layerShown());
    EXPECT_FALSE(p.liveAt(110500));
    EXPECT_EQ(p.tick(110600, false, false, 0), Action::None);   // parked again: nothing left over
    EXPECT_EQ(tickDraw(p, 110700, true), Action::Draw);
    EXPECT_EQ(p.tick(112200, false, false, 0), Action::Hide);
}

TEST(HudPark, TheFocusRingTakingTheLayerDrawsTheBarAgainAfter) {
    Park p;
    EXPECT_EQ(tickDraw(p, 120000, true), Action::Draw);
    p.layerLost();   // the ring drew over the bar
    EXPECT_FALSE(p.layerShown());
    EXPECT_TRUE(p.pending());
    EXPECT_EQ(p.tick(120100, false, false, 0), Action::Draw);   // the ring still up: not drawn
    EXPECT_EQ(tickDraw(p, 120400, false), Action::Draw);        // the ring done: the bar again
    EXPECT_EQ(tickDraw(p, 120500, false), Action::None);
    // Lost after its time: nothing to draw again.
    Park q;
    q.layerLost();
    EXPECT_FALSE(q.pending());
}

TEST(HudPark, TheTouchDotsGoneRedrawsTheBarAndStillHidesAtItsTime) {
    // Show Touches switched off with a bar up: the frame they shared is drawn again without the dots.
    Park p;
    EXPECT_EQ(tickDraw(p, 125000, true), Action::Draw);
    p.redraw();
    EXPECT_TRUE(p.layerShown());   // its frame is still on the layer
    EXPECT_EQ(tickDraw(p, 125100, false), Action::Draw);
    EXPECT_EQ(tickDraw(p, 125200, false), Action::None);
    // No tick could draw it before the deadline: the layer is hidden all the same, no dot left on it.
    p.redraw();
    EXPECT_EQ(p.tick(126500, false, false, 0), Action::Hide);
    // Without a bar there is nothing to draw again.
    p.redraw();
    EXPECT_FALSE(p.pending());
    EXPECT_EQ(p.tick(126600, false, false, 0), Action::None);
}

// A volume step while the game has no picture yet: nothing takes the frame. It is tried again at the re-poll,
// not at every wake of the loop, and the bar shows once the game's picture is there.
TEST(HudPark, AFrameThatDidNotGoOutIsTriedAtTheRepollUntilItDoes) {
    Park p;
    Retry r;
    int tries = 0, shownAt = 0;
    for (int t = 140000; t <= 142000; t += 10) {   // woken every 10 ms, by the loading game's properties
        const Action a = p.tick(t, t == 140000, false, 0);
        if (a == Action::Hide) EXPECT_EQ(t, 141500);   // the bar's own time, not one from the late frame
        if (a != Action::Draw || r.holds(t)) continue;
        tries++;
        if (t < 141000) {
            r.failed(t);
            EXPECT_EQ(p.waitMs(t), kRepollMs);   // it never shortens the loop's wait
            continue;
        }
        p.drawn(t, false, 0);
        shownAt = t;
    }
    EXPECT_EQ(shownAt, 141000);
    EXPECT_EQ(tries, 5);
}

TEST(HudPark, ANewStepIsTriedAtOnceAndNothingIsHeldForLong) {
    Retry r;
    EXPECT_FALSE(r.holds(0));
    r.failed(150000);
    EXPECT_TRUE(r.holds(150100));
    EXPECT_EQ(r.leftMs(150100), 150);
    EXPECT_FALSE(r.holds(150250));
    r.clear();
    EXPECT_FALSE(r.holds(150100));
    r.failed(150000);
    EXPECT_FALSE(r.holds(149000));   // the clock went back
}

TEST(HudPark, AClockThatWentBackDoesNotHoldADraw) {
    Park p;
    EXPECT_EQ(tickDraw(p, 130000, true), Action::Draw);
    EXPECT_EQ(tickDraw(p, 129000, true), Action::Draw);
}
