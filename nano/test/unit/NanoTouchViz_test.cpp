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
