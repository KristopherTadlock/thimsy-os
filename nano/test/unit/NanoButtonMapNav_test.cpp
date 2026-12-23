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
