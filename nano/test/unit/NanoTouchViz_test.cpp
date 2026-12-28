// Show Touches and Pointer Location's model (NanoTouchViz.h, parity-13): contacts,
// the fade, trails kept after lift, velocity, the bar text and the layer rule.

#include <gtest/gtest.h>

#include <cmath>

#include "NanoTouchViz.h"

using namespace android::nanotouchviz;

TEST(TouchViz, DownMoveUp) {
    Model m;
    EXPECT_EQ(m.downCount(), 0);
    m.down(0, 100, 200, 1000);
    EXPECT_EQ(m.downCount(), 1);
    EXPECT_TRUE(std::fabs((m.contact(0).x) - (100)) < 0.001f);
    m.move(0, 110, 210, 1016);
    EXPECT_TRUE(std::fabs((m.contact(0).y) - (210)) < 0.001f);
    m.up(0, 1100);
    EXPECT_EQ(m.downCount(), 0);
    EXPECT_EQ(m.seenCount(), 1);
    m.move(0, 999, 999, 1200);   // up: moves are not the contact's
    EXPECT_TRUE(std::fabs((m.contact(0).x) - (110)) < 0.001f);
}

TEST(TouchViz, ShowTouchesFadesAfterLift) {
    Model m;
    m.down(1, 10, 10, 0);
    EXPECT_TRUE(std::fabs((m.showAlpha(1, 100)) - (0.6f)) < 0.001f);
    m.up(1, 1000);
    EXPECT_TRUE(std::fabs((m.showAlpha(1, 1000)) - (0.6f)) < 0.001f);
    EXPECT_TRUE(std::fabs((m.showAlpha(1, 1125)) - (0.3f)) < 0.5f);
    EXPECT_TRUE(std::fabs((m.showAlpha(1, 1250)) - (0.0f)) < 0.001f);
    EXPECT_TRUE(std::fabs((m.showAlpha(2, 1000)) - (0.0f)) < 0.001f);   // never seen
}

TEST(TouchViz, PointerTrailKeptAfterLiftUntilNextDown) {
    Model m;
    m.down(0, 0, 0, 0);
    m.move(0, 10, 0, 16);
    m.up(0, 32);
    EXPECT_EQ(m.contact(0).trail.size(), 2u);   // kept, as Android's
    m.down(0, 50, 50, 100);
    EXPECT_EQ(m.contact(0).trail.size(), 1u);   // the next touch replaces it
    EXPECT_TRUE(std::fabs((m.contact(0).trail[0].x) - (50)) < 0.001f);
}

TEST(TouchViz, TrailIsCapped) {
    Model m;
    m.down(0, 0, 0, 0);
    for (int i = 1; i <= 200; i++) m.move(0, (float)i, 0, i * 8);
    EXPECT_EQ(m.contact(0).trail.size(), kTrailMax);
    EXPECT_TRUE(std::fabs((m.contact(0).trail.back().x) - (200)) < 0.001f);
}

TEST(TouchViz, VelocityFromTheLastHundredMs) {
    Model m;
    m.down(0, 0, 0, 0);
    m.move(0, 1000, 0, 500);    // old, fast: outside the window
    m.move(0, 1010, 20, 600);   // 10 px in x, 20 in y over 100 ms
    float vx, vy;
    m.velocity(0, vx, vy);
    EXPECT_TRUE(std::fabs((vx) - (100.0f)) < 0.5f);
    EXPECT_TRUE(std::fabs((vy) - (200.0f)) < 0.5f);
    Model still;
    still.down(0, 5, 5, 0);
    still.velocity(0, vx, vy);
    EXPECT_TRUE(std::fabs((vx) - (0.0f)) < 0.001f);
}

TEST(TouchViz, BarText) {
    Model m;
    EXPECT_EQ(m.barText(), "P: 0 / 0");
    m.down(0, 100, 200, 0, 0.5f, 0.25f);
    m.down(1, 300, 400, 0);
    const std::string bar = m.barText();
    EXPECT_EQ(bar.rfind("P: 2 / 2", 0), 0u) << bar;
    EXPECT_NE(bar.find("X: 100.0"), std::string::npos) << bar;
    EXPECT_NE(bar.find("Y: 400.0"), std::string::npos) << bar;
    EXPECT_NE(bar.find("Xv:"), std::string::npos) << bar;
    EXPECT_NE(bar.find("Prs: 0.50"), std::string::npos) << bar;
    EXPECT_NE(bar.find("Size: 0.25"), std::string::npos) << bar;
}

TEST(TouchViz, LayerShownRule) {
    Model m;
    EXPECT_FALSE(m.layerShown(false, false, 0));
    EXPECT_TRUE(m.layerShown(false, true, 0));    // Pointer Location: always
    EXPECT_FALSE(m.layerShown(true, false, 0));   // Show Touches: nothing down
    m.down(0, 1, 1, 100);
    EXPECT_TRUE(m.layerShown(true, false, 100));
    m.up(0, 200);
    EXPECT_TRUE(m.layerShown(true, false, 300));   // fading
    EXPECT_FALSE(m.layerShown(true, false, 500));  // fade done: released
}

TEST(TouchViz, SlotsAreBounded) {
    Model m;
    m.down(-1, 0, 0, 0);
    m.down(kMaxSlots, 0, 0, 0);
    EXPECT_EQ(m.downCount(), 0);
}

TEST(TouchViz, FadingOnlyWhileADiscFades) {
    Model m;
    EXPECT_FALSE(m.fading(true, 0));
    m.down(0, 1, 1, 0);
    EXPECT_FALSE(m.fading(true, 10));    // down: nothing changes by itself
    m.up(0, 100);
    EXPECT_TRUE(m.fading(true, 200));
    EXPECT_FALSE(m.fading(false, 200));  // Pointer Location alone: the trail stays as it is
    EXPECT_FALSE(m.fading(true, 100 + kFadeMs));
}

// EvdevBatch: a panel's events into the model a report at a time (parity-13).
namespace {

// Raw = panel pixels; a negative raw X has no place (as touchMapRaw refuses one without a range).
struct IdentityMap {
    bool operator()(int rx, int ry, float& x, float& y) const {
        if (rx < 0) return false;
        x = (float)rx;
        y = (float)ry;
        return true;
    }
};

bool feedAbs(EvdevBatch& b, Model& m, int code, int value, int64_t ms = 0) {
    return b.feed(m, kEvAbs, code, value, ms, IdentityMap{});
}
bool syn(EvdevBatch& b, Model& m, int64_t ms = 0) {
    return b.feed(m, kEvSyn, kSynReport, 0, ms, IdentityMap{});
}
bool nearly(float a, float b) { return std::fabs(a - b) < 0.001f; }

}  // namespace

TEST(TouchVizEvdev, NewContactXThenYIsOnePointAtXY) {
    Model m;
    EvdevBatch b;
    // An earlier contact in slot 0 left Y at 50.
    feedAbs(b, m, kAbsMtSlot, 0);
    feedAbs(b, m, kAbsMtTrackingId, 1);
    feedAbs(b, m, kAbsMtPositionX, 10);
    feedAbs(b, m, kAbsMtPositionY, 50);
    syn(b, m, 0);
    feedAbs(b, m, kAbsMtTrackingId, -1);
    syn(b, m, 10);
    // The new contact: X first, then Y; nothing moves until the report ends.
    feedAbs(b, m, kAbsMtTrackingId, 2, 20);
    EXPECT_FALSE(feedAbs(b, m, kAbsMtPositionX, 300, 20));
    EXPECT_FALSE(m.contact(0).down);
    feedAbs(b, m, kAbsMtPositionY, 400, 20);
    EXPECT_TRUE(syn(b, m, 20));
    ASSERT_TRUE(m.contact(0).down);
    ASSERT_EQ(m.contact(0).trail.size(), 1u);   // no point at (300, 50)
    EXPECT_TRUE(nearly(m.contact(0).trail[0].x, 300));
    EXPECT_TRUE(nearly(m.contact(0).trail[0].y, 400));
}

TEST(TouchVizEvdev, DiagonalMoveIsOnePointPerReport) {
    Model m;
    EvdevBatch b;
    feedAbs(b, m, kAbsMtTrackingId, 7);
    feedAbs(b, m, kAbsMtPositionX, 0);
    feedAbs(b, m, kAbsMtPositionY, 0);
    syn(b, m, 0);
    for (int i = 1; i <= 3; i++) {
        feedAbs(b, m, kAbsMtPositionX, i * 10, i * 16);
        feedAbs(b, m, kAbsMtPositionY, i * 10, i * 16);
        EXPECT_TRUE(syn(b, m, i * 16));
    }
    const auto& t = m.contact(0).trail;
    ASSERT_EQ(t.size(), 4u);   // the down and three moves, no staircase
    for (size_t i = 0; i < t.size(); i++) EXPECT_TRUE(nearly(t[i].x, t[i].y)) << i;
    float vx, vy;
    m.velocity(0, vx, vy);
    EXPECT_TRUE(nearly(vx, vy));
    EXPECT_FALSE(syn(b, m, 100));   // an empty report changes nothing
}

TEST(TouchVizEvdev, TrackingIdAloneIsANewContact) {
    Model m;
    EvdevBatch b;
    feedAbs(b, m, kAbsMtTrackingId, 1);
    feedAbs(b, m, kAbsMtPositionX, 30);
    feedAbs(b, m, kAbsMtPositionY, 40);
    syn(b, m, 0);
    feedAbs(b, m, kAbsMtTrackingId, -1);
    EXPECT_TRUE(syn(b, m, 10));
    EXPECT_FALSE(m.contact(0).down);
    // The next finger lands where the last one lifted: MT-B sends no X or Y, only the id.
    feedAbs(b, m, kAbsMtTrackingId, 2);
    EXPECT_TRUE(syn(b, m, 20));
    EXPECT_TRUE(m.contact(0).down);
    EXPECT_EQ(m.contact(0).downMs, 20);
    // A new id while the slot is still down (lift and land in one report): a fresh trail.
    feedAbs(b, m, kAbsMtPositionX, 35);
    syn(b, m, 30);
    EXPECT_EQ(m.contact(0).trail.size(), 2u);
    feedAbs(b, m, kAbsMtTrackingId, 3);
    EXPECT_TRUE(syn(b, m, 40));
    EXPECT_TRUE(m.contact(0).down);
    EXPECT_EQ(m.contact(0).downMs, 40);
    EXPECT_EQ(m.contact(0).trail.size(), 1u);
}

TEST(TouchVizEvdev, SlotsAndPressure) {
    Model m;
    EvdevBatch b;
    b.setRanges(255, 100);
    feedAbs(b, m, kAbsMtSlot, 0);
    feedAbs(b, m, kAbsMtTrackingId, 1);
    feedAbs(b, m, kAbsMtPositionX, 1);
    feedAbs(b, m, kAbsMtPositionY, 2);
    feedAbs(b, m, kAbsMtPressure, 51);
    feedAbs(b, m, kAbsMtTouchMajor, 25);
    feedAbs(b, m, kAbsMtSlot, 1);
    feedAbs(b, m, kAbsMtTrackingId, 2);
    feedAbs(b, m, kAbsMtPositionX, 100);
    feedAbs(b, m, kAbsMtPositionY, 200);
    syn(b, m, 0);
    EXPECT_EQ(m.downCount(), 2);
    EXPECT_TRUE(nearly(m.contact(0).pressure, 0.2f));
    EXPECT_TRUE(nearly(m.contact(0).size, 0.25f));
    EXPECT_TRUE(nearly(m.contact(1).x, 100));
    EXPECT_TRUE(nearly(m.contact(1).pressure, 1.0f));   // none reported for it yet: full, as Android's
    feedAbs(b, m, kAbsMtSlot, 0);
    feedAbs(b, m, kAbsMtTrackingId, -1);
    syn(b, m, 10);
    EXPECT_FALSE(m.contact(0).down);
    EXPECT_TRUE(m.contact(1).down);
    // Out-of-range slots are ignored.
    feedAbs(b, m, kAbsMtSlot, kMaxSlots);
    feedAbs(b, m, kAbsMtTrackingId, 9);
    EXPECT_FALSE(syn(b, m, 20));
}

TEST(TouchVizEvdev, NoPressureRangeReadsAsAndroidShowsIt) {
    Model m;
    EvdevBatch b;
    feedAbs(b, m, kAbsMtTrackingId, 1);
    feedAbs(b, m, kAbsMtPositionX, 1);
    feedAbs(b, m, kAbsMtPositionY, 1);
    feedAbs(b, m, kAbsMtPressure, 40);
    syn(b, m, 0);
    EXPECT_TRUE(nearly(m.contact(0).pressure, 1.0f));
    EXPECT_TRUE(nearly(m.contact(0).size, 0.0f));
}

TEST(TouchVizEvdev, SynDroppedSkipsToTheNextReportThenResyncs) {
    Model m;
    EvdevBatch b;
    feedAbs(b, m, kAbsMtTrackingId, 1);
    feedAbs(b, m, kAbsMtPositionX, 10);
    feedAbs(b, m, kAbsMtPositionY, 10);
    syn(b, m, 0);
    feedAbs(b, m, kAbsMtPositionX, 999);   // a partial report, then the queue overflowed
    EXPECT_FALSE(b.feed(m, kEvSyn, kSynDropped, 0, 5, IdentityMap{}));
    EXPECT_TRUE(b.needsResync());
    feedAbs(b, m, kAbsMtTrackingId, -1);   // dropped with the rest of the report
    EXPECT_FALSE(syn(b, m, 10));
    EXPECT_TRUE(m.contact(0).down);
    EXPECT_TRUE(nearly(m.contact(0).x, 10));
    EXPECT_TRUE(b.needsResync());
    // The device now: slot 0 lifted, slot 1 down at (50, 60) with a new id.
    const int ids[2] = {-1, 4}, xs[2] = {0, 50}, ys[2] = {0, 60};
    EXPECT_TRUE(b.resync(m, 1, true, ids, xs, ys, 2, 20, IdentityMap{}));
    EXPECT_FALSE(b.needsResync());
    EXPECT_FALSE(m.contact(0).down);
    ASSERT_TRUE(m.contact(1).down);
    EXPECT_TRUE(nearly(m.contact(1).y, 60));
    // The selector came back with the state: the next event is slot 1's.
    feedAbs(b, m, kAbsMtPositionX, 55);
    EXPECT_TRUE(syn(b, m, 30));
    EXPECT_TRUE(nearly(m.contact(1).x, 55));
}

TEST(TouchVizEvdev, AFingerHeldAsTheMenuOpensHasADot) {
    Model m;
    EvdevBatch b;
    // The batch is made at the held finger's next move, and read from the device before it.
    const int ids[2] = {5, -1}, xs[2] = {100, 0}, ys[2] = {200, 0};
    EXPECT_TRUE(b.resync(m, 0, true, ids, xs, ys, 2, 0, IdentityMap{}));
    ASSERT_TRUE(m.contact(0).down);
    // The kernel sends only the axis that moved, and no tracking id.
    feedAbs(b, m, kAbsMtPositionX, 110, 16);
    EXPECT_TRUE(syn(b, m, 16));
    EXPECT_TRUE(m.contact(0).down);
    EXPECT_TRUE(nearly(m.contact(0).x, 110));
    EXPECT_TRUE(nearly(m.contact(0).y, 200));
    EXPECT_EQ(m.contact(0).trail.size(), 2u);
}

TEST(TouchVizEvdev, ALiftLostInADrainIsFoundByResync) {
    Model m;
    EvdevBatch b;
    feedAbs(b, m, kAbsMtTrackingId, 1);
    feedAbs(b, m, kAbsMtPositionX, 10);
    feedAbs(b, m, kAbsMtPositionY, 20);
    syn(b, m, 0);
    const int ids[1] = {-1}, xs[1] = {10}, ys[1] = {20};
    EXPECT_TRUE(b.resync(m, 0, false, ids, xs, ys, 1, 50, IdentityMap{}));
    EXPECT_FALSE(m.contact(0).down);
    EXPECT_EQ(m.contact(0).upMs, 50);
    // Nothing changed since: no new frame.
    EXPECT_FALSE(b.resync(m, 0, false, ids, xs, ys, 1, 60, IdentityMap{}));
}

TEST(TouchVizEvdev, TheIdResyncReadIsNoSecondTouchWhenItsEventComes) {
    Model m;
    EvdevBatch b;
    // A new finger: its first event makes the batch, whose read of the device already has the finger.
    const int ids[1] = {8}, xs[1] = {30}, ys[1] = {40};
    EXPECT_TRUE(b.resync(m, 0, true, ids, xs, ys, 1, 100, IdentityMap{}));
    feedAbs(b, m, kAbsMtTrackingId, 8, 105);
    feedAbs(b, m, kAbsMtPositionX, 30, 105);
    feedAbs(b, m, kAbsMtPositionY, 40, 105);
    EXPECT_FALSE(syn(b, m, 105));
    EXPECT_EQ(m.contact(0).downMs, 100);
    EXPECT_EQ(m.contact(0).trail.size(), 1u);
    // Lifted and touched again: a new id, a new contact.
    feedAbs(b, m, kAbsMtTrackingId, -1, 110);
    EXPECT_TRUE(syn(b, m, 110));
    feedAbs(b, m, kAbsMtTrackingId, 9, 120);
    EXPECT_TRUE(syn(b, m, 120));
    EXPECT_EQ(m.contact(0).downMs, 120);
}

TEST(TouchVizEvdev, ATouchAfterResyncAtTheSameXIsPlaced) {
    Model m;
    EvdevBatch b;
    // Nothing down as the device is read; the slot's last touch was at (300, 50).
    const int ids[1] = {-1}, xs[1] = {300}, ys[1] = {50};
    EXPECT_FALSE(b.resync(m, 0, false, ids, xs, ys, 1, 0, IdentityMap{}));
    feedAbs(b, m, kAbsMtTrackingId, 3, 10);
    feedAbs(b, m, kAbsMtPositionY, 70, 10);   // X is the same: the kernel leaves it out
    EXPECT_TRUE(syn(b, m, 10));
    ASSERT_TRUE(m.contact(0).down);
    EXPECT_TRUE(nearly(m.contact(0).x, 300));
    EXPECT_TRUE(nearly(m.contact(0).y, 70));
}

TEST(TouchVizEvdev, TwoFingersLandingAsTheReaderStartsKeepTheirSlots) {
    Model m;
    EvdevBatch b;
    // The read is made at the report's first event, slot 0's: the device already has both fingers, and
    // the slot given is the one the queued events are at (0), not the device's last (1).
    const int ids[2] = {5, 6}, xs[2] = {10, 50}, ys[2] = {20, 60};
    EXPECT_TRUE(b.resync(m, 0, false, ids, xs, ys, 2, 100, IdentityMap{}));
    feedAbs(b, m, kAbsMtTrackingId, 5, 105);
    feedAbs(b, m, kAbsMtPositionX, 10, 105);
    feedAbs(b, m, kAbsMtPositionY, 20, 105);
    feedAbs(b, m, kAbsMtSlot, 1, 105);
    feedAbs(b, m, kAbsMtTrackingId, 6, 105);
    feedAbs(b, m, kAbsMtPositionX, 50, 105);
    feedAbs(b, m, kAbsMtPositionY, 60, 105);
    EXPECT_FALSE(syn(b, m, 105));
    EXPECT_EQ(m.downCount(), 2);
    EXPECT_EQ(m.contact(0).downMs, 100);
    EXPECT_EQ(m.contact(1).downMs, 100);
    EXPECT_TRUE(nearly(m.contact(0).x, 10));
    EXPECT_TRUE(nearly(m.contact(1).x, 50));
}

TEST(TouchVizEvdev, SlotlessFingerHeldAsTheReaderStartsIsLetGoByItsQueuedLift) {
    Model m;
    EvdevBatch b;
    b.setSlotted(false);
    // No slots to read; BTN_TOUCH is given as the events before this one left it.
    EXPECT_FALSE(b.resync(m, 0, true, nullptr, nullptr, nullptr, 0, 0, IdentityMap{}));
    feedAbs(b, m, kAbsMtPositionX, 7, 10);
    feedAbs(b, m, kAbsMtPositionY, 9, 10);
    EXPECT_TRUE(syn(b, m, 10));
    ASSERT_TRUE(m.contact(0).down);
    b.feed(m, kEvKey, kBtnTouch, 0, 20, IdentityMap{});
    EXPECT_TRUE(syn(b, m, 20));
    EXPECT_FALSE(m.contact(0).down);
}

TEST(TouchVizEvdev, UnplacedContactsWaitForARange) {
    Model m;
    EvdevBatch b;
    feedAbs(b, m, kAbsMtTrackingId, 1);
    feedAbs(b, m, kAbsMtPositionX, -5);   // IdentityMap has no place for it
    feedAbs(b, m, kAbsMtPositionY, 5);
    EXPECT_FALSE(syn(b, m, 0));
    EXPECT_FALSE(m.contact(0).down);
    feedAbs(b, m, kAbsMtPositionX, 5);
    EXPECT_TRUE(syn(b, m, 10));
    EXPECT_TRUE(m.contact(0).down);
}

TEST(TouchVizEvdev, SlotlessPanelFollowsBtnTouch) {
    Model m;
    EvdevBatch b;
    b.setSlotted(false);
    b.feed(m, kEvKey, kBtnTouch, 1, 0, IdentityMap{});
    feedAbs(b, m, kAbsMtPositionX, 7);
    feedAbs(b, m, kAbsMtPositionY, 8);
    EXPECT_TRUE(syn(b, m, 0));
    EXPECT_TRUE(m.contact(0).down);
    b.feed(m, kEvKey, kBtnTouch, 0, 10, IdentityMap{});
    EXPECT_TRUE(syn(b, m, 10));
    EXPECT_FALSE(m.contact(0).down);
}

TEST(TouchVizEvdev, ResetLiftsWhatThePanelHeld) {
    Model m;
    EvdevBatch b;
    feedAbs(b, m, kAbsMtTrackingId, 1);
    feedAbs(b, m, kAbsMtPositionX, 1);
    feedAbs(b, m, kAbsMtPositionY, 1);
    syn(b, m, 0);
    EXPECT_TRUE(b.reset(m, 50));
    EXPECT_FALSE(m.contact(0).down);
    EXPECT_EQ(m.contact(0).upMs, 50);
    EXPECT_FALSE(b.reset(m, 60));
    // After a reset the panel starts over: a position alone is no contact.
    feedAbs(b, m, kAbsMtPositionX, 3);
    EXPECT_FALSE(syn(b, m, 70));
}
