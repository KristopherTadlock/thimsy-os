// The Button Map's held direction (NanoButtonMapNav.h, NavInput): a D-pad direction or the left stick
// repeats while it is held, and drop() ends the hold where what it moves changes under it: the edit mode's
// Reset all box and its keyboard, a pad that went (NanoMenu::bmapEditCommand, bmapInputLost). The repeat
// itself, the dead zone and the pages are the layout tests' (test/buttonmap/NanoButtonMapLayout_test.cpp).

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoButtonLabelEdit.h"
#include "NanoButtonMapNav.h"

using android::bmap::Nav;
using android::bmap::NavAction;
using android::bmap::NavInput;
using android::bmap::NavModel;
using android::bmap::Phys;
using android::bmap::labels::Editor;

namespace {

// The repeats of a held direction from one time to another, given to the editor as bmapTick does.
int repeats(NavInput* in, Editor* e, int64_t from, int64_t to) {
    int n = 0;
    for (int64_t t = from; t <= to; t += 10) {
        const NavAction a = in->tick(t);
        if (a == NavAction::kNone) continue;
        EXPECT_EQ(NavAction::kLineDown, a);
        e->key(Editor::Key::Down);
        n++;
    }
    return n;
}

const std::vector<std::string> kRows = {"btn-a", "btn-b", "btn-x", "btn-y", "btn-l", "btn-r", "btn-select", "btn-start"};

}  // namespace

// Down still held as the box opens: the box stays on No, and OK resets nothing.
TEST(ButtonMapNavDrop, TheResetBoxStaysOnNo) {
    Editor e;
    e.open(kRows);
    NavInput in;
    EXPECT_EQ(NavAction::kLineDown, in.button(Phys::DDown, true, 0));
    EXPECT_TRUE(in.holding());
    EXPECT_EQ(2, repeats(&in, &e, 0, 440));   // at 350 and 440
    EXPECT_EQ(2, e.row());
    e.key(Editor::Key::Select);
    ASSERT_TRUE(e.confirmOpen());
    in.drop();
    EXPECT_FALSE(in.holding());
    EXPECT_EQ(0, repeats(&in, &e, 450, 3000));
    EXPECT_FALSE(e.confirmOnYes());
    EXPECT_NE(Editor::Cmd::kResetAll, e.key(Editor::Key::Ok));
    // Let go and pressed again: as any press.
    in.button(Phys::DDown, false, 3010);
    EXPECT_EQ(NavAction::kLineDown, in.button(Phys::DDown, true, 3020));
    EXPECT_EQ(NavAction::kLineDown, in.tick(3370));
}

// The stick sends an event for every small move: held through the drop it is not a new push.
TEST(ButtonMapNavDrop, AHeldStickWaitsUntilItComesBack) {
    NavInput in;
    EXPECT_EQ(NavAction::kLineDown, in.stick(0.0f, 0.9f, 0));
    EXPECT_TRUE(in.holding());
    in.drop();
    EXPECT_FALSE(in.holding());
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.95f, 10));
    EXPECT_EQ(NavAction::kNone, in.stick(0.9f, 0.1f, 20));   // turned, never let go
    EXPECT_EQ(NavAction::kNone, in.tick(2000));
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.4f, 2010));   // not back yet
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.1f, 2020));
    EXPECT_EQ(NavAction::kLineDown, in.stick(0.0f, 0.9f, 2030));
    EXPECT_EQ(NavAction::kLineDown, in.tick(2380));
}

// Dropped with the stick at rest: its next push acts at once.
TEST(ButtonMapNavDrop, AStickAtRestDoesNotWait) {
    NavInput in;
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.1f, 0));
    in.drop();
    EXPECT_EQ(NavAction::kLineUp, in.stick(0.0f, -0.8f, 10));
    EXPECT_TRUE(in.holding());
    EXPECT_EQ(NavAction::kNone, in.stick(0.0f, 0.0f, 20));
    EXPECT_FALSE(in.holding());
}

// An item taller than the body (a long label on many lines) can be read to its end, wherever it is; without
// one, the last page still starts at an item.
TEST(ButtonMapNavTall, ALastItemTallerThanTheBody) {
    NavModel m;
    m.itemY = {0, 30, 60};
    m.itemH = {30, 30, 250};
    m.sections = {0};
    m.viewH = 100;
    Nav nav;
    nav.setModel(m);
    EXPECT_EQ(210.0f, nav.maxScroll());   // 60 + 250 - 100
    nav.scrollTo(1000);
    EXPECT_EQ(210.0f, nav.scroll());
    EXPECT_FALSE(nav.canDown());
    m.itemH = {30, 30, 30};
    nav.setModel(m);
    EXPECT_EQ(0.0f, nav.maxScroll());
    m.itemY = {0, 60, 120};
    m.itemH = {60, 60, 60};
    nav.setModel(m);
    EXPECT_EQ(120.0f, nav.maxScroll());   // two pages of one item each after the first
}

namespace {

// Ten rows of 30 in a body of 100, the panel at 20,20.
NavModel tenRows() {
    NavModel m;
    for (int i = 0; i < 10; i++) { m.itemY.push_back(i * 30); m.itemH.push_back(30); }
    m.sections = {0};
    m.viewH = 100;
    m.panel = {20, 20, 600, 440};
    m.slop = 10;
    m.swipeMin = 38;
    return m;
}

}  // namespace

// A body that gets shorter under a scrolled view (a game with fewer rows, the table for the drawing) is
// shown from its last page, not blank.
TEST(ButtonMapNavModel, AShorterBodyKeepsTheViewInside) {
    Nav nav;
    nav.setModel(tenRows());
    nav.scrollTo(180);
    EXPECT_EQ(180.0f, nav.scroll());
    NavModel m = tenRows();
    m.itemY = {0, 30, 60, 90};
    m.itemH = {30, 30, 30, 30};
    nav.setModel(m);
    EXPECT_EQ(90.0f, nav.maxScroll());
    EXPECT_EQ(90.0f, nav.scroll());
    m.itemY = {0, 30};
    m.itemH = {30, 30};
    nav.setModel(m);
    EXPECT_EQ(0.0f, nav.scroll());
}

// Each direction of the D-pad, the stick and L1/R1 moves its own way (bmapTick and the buttons go through
// apply), and says whether it moved.
TEST(ButtonMapNavModel, EachActionMovesItsWay) {
    NavModel m = tenRows();
    m.sections = {0, 5};
    Nav nav;
    nav.setModel(m);
    EXPECT_FALSE(nav.apply(NavAction::kLineUp));
    EXPECT_TRUE(nav.apply(NavAction::kLineDown));
    EXPECT_EQ(30.0f, nav.scroll());
    EXPECT_TRUE(nav.apply(NavAction::kPageDown));
    EXPECT_EQ(120.0f, nav.scroll());   // row 4, the first not wholly shown
    EXPECT_TRUE(nav.apply(NavAction::kPageUp));
    EXPECT_EQ(30.0f, nav.scroll());
    EXPECT_TRUE(nav.apply(NavAction::kNextSection));
    EXPECT_EQ(150.0f, nav.scroll());
    EXPECT_FALSE(nav.apply(NavAction::kNextSection));
    EXPECT_TRUE(nav.apply(NavAction::kLineUp));
    EXPECT_EQ(120.0f, nav.scroll());
    EXPECT_TRUE(nav.apply(NavAction::kPrevSection));
    EXPECT_EQ(0.0f, nav.scroll());
    EXPECT_FALSE(nav.apply(NavAction::kClose));
}

// The edit mode selects the row a tap lands on: where the finger was, in the layout's pixels; a drag and a
// tap outside select none.
TEST(ButtonMapNavTouch, WhereATapLanded) {
    Nav nav;
    nav.setModel(tenRows());
    nav.setTouchSpace(320, 240, 640, 480);   // the touch panel at half the layout's size
    float x = 0, y = 0;
    EXPECT_FALSE(nav.tapped(&x, &y));
    nav.touchDown(100, 60, 0);
    EXPECT_EQ(NavAction::kNone, nav.touchUp(40));
    EXPECT_TRUE(nav.tapped(&x, &y));
    EXPECT_EQ(200.0f, x);
    EXPECT_EQ(120.0f, y);
    nav.touchDown(100, 100, 100);
    nav.touchMove(100, 80, 110);
    nav.touchMove(100, 60, 1000);
    EXPECT_EQ(NavAction::kNone, nav.touchUp(2000));
    EXPECT_FALSE(nav.tapped(&x, &y));
    nav.touchDown(2, 2, 3000);
    EXPECT_EQ(NavAction::kClose, nav.touchUp(3040));
    EXPECT_FALSE(nav.tapped(&x, &y));
}

// The touch stream taken away in the middle of a drag: the view stays, and the lift closes nothing.
TEST(ButtonMapNavTouch, ACancelledDrag) {
    Nav nav;
    nav.setModel(tenRows());
    nav.touchDown(300, 300, 0);
    nav.touchMove(300, 280, 10);
    nav.touchMove(300, 240, 20);
    EXPECT_EQ(40.0f, nav.scroll());
    nav.touchCancel();
    EXPECT_FALSE(nav.dragging());
    nav.touchMove(300, 100, 30);
    EXPECT_EQ(40.0f, nav.scroll());
    EXPECT_EQ(NavAction::kNone, nav.touchUp(40));
    EXPECT_FALSE(nav.flinging());
    nav.touchDown(5, 5, 50);   // outside the panel, and cancelled
    nav.touchCancel();
    EXPECT_EQ(NavAction::kNone, nav.touchUp(60));
}

// The stick held down and right: a thumb's wobble of a few degrees round the diagonal is not a new push. A
// real turn is.
TEST(ButtonMapNavStick, AWobbleOnTheDiagonal) {
    NavInput in;
    EXPECT_EQ(NavAction::kLineDown, in.stick(0.68f, 0.70f, 0));
    EXPECT_EQ(NavAction::kNone, in.stick(0.71f, 0.69f, 10));   // 44 degrees
    EXPECT_EQ(NavAction::kNone, in.stick(0.73f, 0.66f, 20));   // 42
    EXPECT_EQ(NavAction::kNone, in.stick(0.69f, 0.71f, 30));
    EXPECT_EQ(NavAction::kLineDown, in.tick(350));   // the repeat goes on
    EXPECT_EQ(NavAction::kNextSection, in.stick(0.85f, 0.40f, 400));
    EXPECT_EQ(NavAction::kNone, in.stick(0.69f, 0.71f, 410));   // back to the diagonal: still across
    EXPECT_EQ(NavAction::kLineDown, in.stick(0.40f, 0.85f, 420));
}
