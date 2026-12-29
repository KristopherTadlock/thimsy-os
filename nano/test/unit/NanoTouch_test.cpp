#include <gtest/gtest.h>

#include "NanoTouch.h"

using namespace android;

TEST(TouchZones, TapWithinSlopFires) {
  TouchZones z; int taps = 0;
  z.beginFrame(); z.tap({0, 0, 100, 100}, [&] { taps++; }); z.endFrame();
  z.down(10, 10, 1000); z.move(15, 15, 1010); z.up(1020);
  EXPECT_EQ(taps, 1);
}
TEST(TouchZones, DragPastSlopIsNotATap) {
  TouchZones z; int taps = 0;
  z.beginFrame(); z.tap({0, 0, 100, 100}, [&] { taps++; }); z.endFrame();
  z.down(10, 10, 1000); z.move(40, 10, 1010); z.up(1020);
  EXPECT_EQ(taps, 0);
}
TEST(TouchZones, HoldRunsAfterHalfSecondAndReleaseDoesNothing) {
  TouchZones z; int taps = 0, held = 0;
  z.beginFrame(); z.tap({0, 0, 100, 100}, [&] { taps++; }, [&] { held++; }); z.endFrame();
  z.down(10, 10, 3000);
  EXPECT_TRUE(z.tick(16, 3499)); EXPECT_EQ(held, 0);
  z.tick(16, 3500); EXPECT_EQ(held, 1);
  z.up(3600); EXPECT_EQ(taps, 0);
}
TEST(TouchZones, SlowDragStepsOncePerPitchNoFling) {
  TouchZones z; int steps = 0;
  z.beginFrame(); z.scroll({0, 0, 100, 400}, TouchZones::kUpDown, 50, [&](int d) { steps += d; return true; }); z.endFrame();
  z.down(50, 300, 4000);
  for (int i = 1; i <= 15; i++) z.move(50, 300 - i * 10, 4000 + i * 100);
  z.up(5600);
  EXPECT_EQ(steps, 3); EXPECT_FALSE(z.flinging());
}
TEST(TouchZones, FlickFlingsAndStops) {
  TouchZones z; int steps = 0;
  z.beginFrame(); z.scroll({0, 0, 100, 400}, TouchZones::kUpDown, 50, [&](int d) { steps += d; return true; }); z.endFrame();
  z.down(50, 300, 6000); z.move(50, 280, 6010); z.move(50, 240, 6020); z.move(50, 200, 6030); z.up(6040);
  ASSERT_TRUE(z.flinging());
  int64_t t = 6040; while (z.tick(16, t += 16) && t < 20000) {}
  EXPECT_FALSE(z.flinging()); EXPECT_GT(steps, 2);
}
TEST(TouchZones, FingerOnFlingStopsItAndTapsNothing) {
  TouchZones z; int steps = 0, taps = 0;
  z.beginFrame();
  z.scroll({0, 0, 100, 400}, TouchZones::kUpDown, 50, [&](int d) { steps += d; return true; });
  z.tap({0, 0, 100, 400}, [&] { taps++; });
  z.endFrame();
  z.down(50, 300, 0); z.move(50, 260, 10); z.move(50, 200, 20); z.up(30);
  ASSERT_TRUE(z.flinging());
  z.down(50, 100, 60); z.up(70);
  EXPECT_FALSE(z.flinging()); EXPECT_EQ(taps, 0);
}
TEST(TouchZones, PressFiresOnDownViaTakeFired) {
  TouchZones z; int n = 0;
  z.beginFrame(); z.press({0, 0, 50, 50}, [&] { n++; }); z.endFrame();
  z.down(5, 5, 7000);
  TouchZones::Action a; ASSERT_TRUE(z.takeFired(a)); a();
  EXPECT_EQ(n, 1); EXPECT_FALSE(z.tracking());
  TouchRect r; float alpha; EXPECT_TRUE(z.pressShown(7050, r, alpha)); EXPECT_FALSE(z.pressShown(7200, r, alpha));
}
TEST(TouchZones, BlockHidesZonesBelow) {
  TouchZones z; int taps = 0, blockTaps = 0;
  z.beginFrame(); z.tap({0, 0, 100, 100}, [&] { taps++; }); z.block({0, 0, 100, 100}, [&] { blockTaps++; }); z.endFrame();
  z.down(10, 10, 8000); z.up(8010);
  EXPECT_EQ(taps, 0); EXPECT_EQ(blockTaps, 1);
}
TEST(TouchZones, TapMarginGivesWayToRealTap) {
  TouchZones z; int a = 0, m = 0;
  z.beginFrame(); z.tap({0, 0, 20, 20}, [&] { a++; }); z.tapMargin({0, 0, 60, 60}, [&] { m++; }); z.endFrame();
  z.down(5, 5, 0); z.up(10); z.down(40, 40, 100); z.up(110);
  EXPECT_EQ(a, 1); EXPECT_EQ(m, 1);
}
TEST(TouchZones, ShortDragOnListTakesOneStepElseSwipes) {
  TouchZones z; int steps = 0, swipes = 0; bool canMove = true;
  z.beginFrame();
  z.scroll({0, 0, 400, 400}, TouchZones::kAcross, 200, [&](int d) { if (!canMove) return false; steps += d; return true; });
  z.swipe({0, 0, 400, 400}, [&](int, int) { swipes++; });
  z.endFrame();
  z.down(300, 50, 0); z.move(240, 50, 500); z.up(1000);       // 60 px < pitch, slow: one step
  EXPECT_EQ(steps, 1); EXPECT_EQ(swipes, 0);
  canMove = false;
  z.down(300, 50, 2000); z.move(240, 50, 2500); z.up(3000);
  EXPECT_EQ(swipes, 1);
}
// A list at its last entry, pulled past the end and back past where the finger landed by less than an entry
// (review 766): it takes the one step back. In ES-DE the swipe left the game list instead.
TEST(TouchZones, PulledPastTheEndAndBackTakesOneStepBack) {
  for (int axis : {(int)TouchZones::kUpDown, (int)TouchZones::kAcross}) {   // a list or grid; a horizontal carousel
    TouchZones z; int sel = 9, swipes = 0;
    z.beginFrame();
    z.swipe({0, 0, 800, 800}, [&](int, int) { swipes++; });
    z.scroll({0, 0, 800, 800}, axis, 200, [&](int d) { if (sel + d < 0 || sel + d > 9) return false; sel += d; return true; });
    z.endFrame();
    auto at = [&](float pos, int64_t ms) { if (axis == TouchZones::kUpDown) z.move(400, 400 + pos, ms); else z.move(400 + pos, 400, ms); };
    z.down(400, 400, 0);
    at(-100, 100); at(-250, 200);
    EXPECT_EQ(sel, 9);                         // refused: the last entry
    at(0, 300); at(100, 400);
    z.up(900);
    EXPECT_EQ(sel, 8); EXPECT_EQ(swipes, 0);
  }
}
// Let go past the end it is still the swipe it was: down over the first game goes back.
TEST(TouchZones, PulledPastTheEndAndLetGoThereSwipes) {
  TouchZones z; int sel = 0, axis = 0, dir = 0, swipes = 0;
  z.beginFrame();
  z.swipe({0, 0, 800, 800}, [&](int a, int d) { swipes++; axis = a; dir = d; });
  z.scroll({0, 0, 800, 800}, TouchZones::kUpDown, 200, [&](int d) { if (sel + d < 0 || sel + d > 9) return false; sel += d; return true; });
  z.endFrame();
  z.down(400, 300, 0); z.move(400, 400, 100); z.move(400, 550, 200); z.up(700);
  EXPECT_EQ(sel, 0); EXPECT_EQ(swipes, 1);
  EXPECT_EQ(axis, (int)TouchZones::kUpDown); EXPECT_EQ(dir, 1);
}
// A list of one entry refuses both ways: the drag that comes back is a swipe the way it ends.
TEST(TouchZones, ListOfOneEntrySwipesTheWayTheDragEnds) {
  TouchZones z; int dir = 0, swipes = 0;
  z.beginFrame();
  z.swipe({0, 0, 800, 800}, [&](int, int d) { swipes++; dir = d; });
  z.scroll({0, 0, 800, 800}, TouchZones::kUpDown, 200, [](int) { return false; });
  z.endFrame();
  z.down(400, 400, 0); z.move(400, 300, 100); z.move(400, 150, 200); z.move(400, 500, 400); z.up(900);
  EXPECT_EQ(swipes, 1); EXPECT_EQ(dir, 1);
}
// What the menus call at a button press: after stopFling or cancel not one more entry, and the next touch is a
// tap again, not the touch that stops a fling. That they call it: minima_touch_list.jsonl, esde_touch_list.jsonl.
TEST(TouchZones, StopFlingAndCancelEndTheFling) {
  for (bool cancel : {false, true}) {
    TouchZones z; int steps = 0, taps = 0;
    z.beginFrame();
    z.scroll({0, 0, 100, 400}, TouchZones::kUpDown, 50, [&](int d) { steps += d; return true; });
    z.tap({0, 0, 100, 400}, [&] { taps++; });
    z.endFrame();
    z.down(50, 300, 0); z.move(50, 260, 10); z.move(50, 200, 20); z.up(30);
    ASSERT_TRUE(z.flinging());
    z.tick(16, 46);
    const int atPress = steps;
    if (cancel) z.cancel(); else z.stopFling();
    for (int64_t t = 62; t < 1500; t += 16) EXPECT_FALSE(z.tick(16, t));
    EXPECT_EQ(steps, atPress);
    z.down(50, 100, 1600); z.up(1650);
    EXPECT_EQ(taps, 1);
  }
}
TEST(TouchRect, ClipAndGrow) {
  TouchRect r{10, 10, 10, 10};
  TouchRect c = r.clippedTo({15, 0, 100, 100}); EXPECT_FLOAT_EQ(c.x, 15); EXPECT_FLOAT_EQ(c.w, 5);
  TouchRect e = r.clippedTo({50, 50, 1, 1}); EXPECT_EQ(e.w, 0); EXPECT_FALSE(e.contains(50, 50));
  TouchRect g = r.grownTo(40, 40); EXPECT_FLOAT_EQ(g.x, -5); EXPECT_FLOAT_EQ(g.w, 40);
}

TEST(TouchZones, PressHighlightFadesOverItsLifetime) {
  TouchZones z;
  z.beginFrame(); z.press({10, 20, 30, 40}, [] {}); z.endFrame();
  TouchRect r; float alpha = 0;
  EXPECT_FALSE(z.pressShown(1000, r, alpha));   // nothing pressed yet
  z.down(15, 25, 1000);
  ASSERT_TRUE(z.pressShown(1000, r, alpha));
  EXPECT_FLOAT_EQ(alpha, 1.0f); EXPECT_FLOAT_EQ(r.x, 10); EXPECT_FLOAT_EQ(r.w, 30);
  ASSERT_TRUE(z.pressShown(1080, r, alpha)); EXPECT_NEAR(alpha, 0.5f, 1e-6);
  EXPECT_FALSE(z.pressShown(1160, r, alpha));
  EXPECT_FALSE(z.pressShown(999, r, alpha));    // a clock before the press shows nothing
  EXPECT_TRUE(z.tick(16, 1100));                // frames keep coming while it is lit
  EXPECT_FALSE(z.tick(16, 1200));
}
TEST(TouchZones, PressMarginLightsItsVisibleRect) {
  TouchZones z; int n = 0;
  z.beginFrame(); z.pressMargin({0, 0, 80, 80}, [&] { n++; }, {30, 30, 20, 20}); z.endFrame();
  z.down(5, 5, 500);
  TouchZones::Action a; ASSERT_TRUE(z.takeFired(a)); a();
  EXPECT_EQ(n, 1);
  TouchRect r; float alpha;
  ASSERT_TRUE(z.pressShown(510, r, alpha));
  EXPECT_FLOAT_EQ(r.x, 30); EXPECT_FLOAT_EQ(r.w, 20);
}
TEST(TouchZones, TakeFiredOnlyOncePerDown) {
  TouchZones z;
  z.beginFrame(); z.press({0, 0, 50, 50}, [] {}); z.endFrame();
  TouchZones::Action a;
  EXPECT_FALSE(z.takeFired(a));
  z.down(5, 5, 100);
  EXPECT_TRUE(z.takeFired(a));
  EXPECT_FALSE(z.takeFired(a));
  z.down(500, 500, 200);                       // a down off the button clears nothing new
  EXPECT_FALSE(z.takeFired(a));
}
TEST(TouchZones, PressGestureIgnoresTheRestOfTheTouch) {
  TouchZones z; int fired = 0, swipes = 0;
  z.beginFrame();
  z.swipe({0, 0, 400, 400}, [&](int, int) { swipes++; });
  z.press({0, 0, 50, 50}, [&] { fired++; });
  z.endFrame();
  z.down(5, 5, 0); z.move(200, 5, 50); z.up(60);
  EXPECT_EQ(swipes, 0);
  EXPECT_EQ(fired, 0);                         // the caller runs it via takeFired, not the zones
  TouchZones::Action a; ASSERT_TRUE(z.takeFired(a)); a();
  EXPECT_EQ(fired, 1);
}
TEST(TouchZones, PressOverScrollActsOnReleaseLikeATap) {
  TouchZones z; int fired = 0, steps = 0;
  z.beginFrame();
  z.scroll({0, 0, 100, 400}, TouchZones::kUpDown, 50, [&](int d) { steps += d; return true; });
  z.press({0, 0, 100, 50}, [&] { fired++; });
  z.endFrame();
  z.down(10, 10, 0);
  TouchZones::Action a; EXPECT_FALSE(z.takeFired(a));
  z.up(20);
  EXPECT_EQ(fired, 1);
  z.down(10, 40, 100); z.move(10, 20, 150); z.move(10, -80, 300); z.up(800);   // a drag from it scrolls
  EXPECT_EQ(fired, 1); EXPECT_EQ(steps, 2);
}
TEST(TouchZones, DownOnFlingDoesNotFirePressInsideIt) {
  TouchZones z; int steps = 0;
  z.beginFrame();
  z.scroll({0, 0, 100, 400}, TouchZones::kUpDown, 50, [&](int d) { steps += d; return true; });
  z.press({0, 0, 100, 50}, [] {});
  z.press({200, 0, 50, 50}, [] {});
  z.endFrame();
  z.down(50, 300, 0); z.move(50, 260, 10); z.move(50, 200, 20); z.up(30);
  ASSERT_TRUE(z.flinging());
  z.down(10, 10, 60); z.up(70);                // on the flinging list: it only stops
  EXPECT_FALSE(z.flinging());
  TouchZones::Action a; EXPECT_FALSE(z.takeFired(a));
  z.down(50, 300, 100); z.move(50, 260, 110); z.move(50, 200, 120); z.up(130);
  ASSERT_TRUE(z.flinging());
  z.down(210, 10, 160);                        // a button outside the fling still presses
  EXPECT_FALSE(z.flinging());
  EXPECT_TRUE(z.takeFired(a));
}
// After a pause the finger's earlier speed is stale: lifting it then must not fling.
TEST(TouchZones, FlickAfterPauseDoesNotFling) {
  auto run = [](bool pause) {
    TouchZones z;
    z.beginFrame(); z.scroll({0, 0, 100, 1000}, TouchZones::kUpDown, 50, [](int) { return true; }); z.endFrame();
    z.down(50, 900, 0); z.move(50, 860, 10); z.move(50, 800, 20); z.move(50, 740, 30);
    int64_t t = 30;
    if (pause) { t += 200; z.move(50, 739, t); }
    z.up(t + 10);
    return z.flinging();
  };
  EXPECT_TRUE(run(false));
  EXPECT_FALSE(run(true));
}
TEST(TouchZones, CancelEndsGestureWithoutActing) {
  TouchZones z; int taps = 0;
  z.beginFrame(); z.tap({0, 0, 100, 100}, [&] { taps++; }); z.endFrame();
  z.down(10, 10, 0); z.cancel(); z.up(10);
  EXPECT_EQ(taps, 0); EXPECT_FALSE(z.tracking());
}
TEST(TouchZones, ZonesAnswerOnlyAfterEndFrame) {
  TouchZones z; int taps = 0;
  z.beginFrame(); z.tap({0, 0, 100, 100}, [&] { taps++; });
  EXPECT_FALSE(z.any());
  z.down(10, 10, 0); z.up(10);
  EXPECT_EQ(taps, 0);
  z.endFrame();
  EXPECT_TRUE(z.any());
  z.down(10, 10, 20); z.up(30);
  EXPECT_EQ(taps, 1);
  z.clear();
  EXPECT_FALSE(z.any());
}
