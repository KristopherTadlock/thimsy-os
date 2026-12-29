// The Button Map's held direction (NanoButtonMapNav.h, NavInput): a D-pad direction or the left stick
// repeats while it is held, and drop() ends the hold where what it moves changes under it: the edit mode's
// Reset all box and its keyboard, a pad that went (NanoMenu::bmapEditCommand, bmapInputLost). The repeat
// itself, the dead zone and the pages are the layout tests' (test/buttonmap/NanoButtonMapLayout_test.cpp).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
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

// The RG ARC-D's own buttons on Linux: B at the bottom, A on the right. padd gives apps 304 for the bottom one and
// Nano reads it as Back (305), so the hints name B for Close and A for OK. An external pad reads as given.
TEST(ButtonMapNavNames, TheHintsFollowThePrintNanoReads) {
    using namespace android::bmap;
    const auto printed = [](int code) -> std::string {
        return code == 304 ? "B" : code == 305 ? "A" : code == 307 ? "X" : code == 308 ? "Y" : "";
    };
    android::nanoslots::Slots slots;
    slots.ok = true;
    android::nanoslots::Member own, xbox;
    own.id = 0; own.player = 1; own.builtin = true;
    own.vid = 0x5448; own.pid = 0x0001; own.name = "Thimsy Gamepad";
    xbox.id = 7; xbox.player = 1;
    xbox.vid = 0x045e; xbox.pid = 0x0b13; xbox.name = "Xbox Wireless Controller";
    slots.members = {own, xbox};
    const GamepadState gp;
    const PadModel arc = padModelForPadd(paddPlayerOne(), slots, {}, gp, slotMemberByTag(slots, 1, 1), printed);
    EXPECT_EQ("B", arc.labelOf(navNamesFor(arc).back));
    EXPECT_EQ("A", arc.labelOf(navNamesFor(arc).ok));
    EXPECT_EQ("Y", arc.labelOf(navNamesFor(arc).toggle));
    EXPECT_EQ("X", arc.labelOf(navNamesFor(arc).edit));
    EXPECT_EQ(Phys::East, navConfigFor(arc).back);   // the keys: as the codes Nano reads map on this model
    const PadModel ext = padModelForPadd(paddPlayerOne(), slots, {}, gp, slotMemberByTag(slots, 1, 2), printed);
    EXPECT_EQ("B", ext.labelOf(navNamesFor(ext).back));
    EXPECT_EQ("A", ext.labelOf(navNamesFor(ext).ok));
}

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

namespace {

// A console's drawing under its title, then the hotkeys: the drawing fills most of the first page.
NavModel drawing() {
    NavModel m = tenRows();
    m.itemY = {0, 30, 430, 460, 490, 520, 550};
    m.itemH = {30, 400, 30, 30, 30, 30, 30};
    m.sections = {0, 2};
    m.viewH = 440;
    return m;
}

// Ticks until the content stands, 16 ms a frame; the biggest step of one frame.
float untilItStands(Nav* nav, int64_t from) {
    float most = 0;
    for (int64_t t = from + 16; t < from + 10000; t += 16) {
        const float was = nav->scroll();
        const bool on = nav->tick(t);
        most = std::max(most, std::fabs(nav->scroll() - was));
        if (!on) break;
    }
    EXPECT_FALSE(nav->moving());
    return most;
}

// A slow drag up by px, held still before the lift.
void dragUp(Nav* nav, float px) {
    nav->touchDown(300, 400, 0);
    nav->touchMove(300, 388, 20);
    nav->touchMove(300, 388 - px, 1000);
}

}  // namespace

// Let go with the drawing cut by the body's edge, it was hidden and the panel left blank: at rest only whole
// items show. The content glides to the nearest item, and is drawn cut until it is there.
TEST(ButtonMapNavRest, ADragNeverLeavesTheDrawingHidden) {
    Nav nav;
    nav.setModel(drawing());
    dragUp(&nav, 200);
    EXPECT_EQ(200.0f, nav.scroll());
    EXPECT_TRUE(nav.moving());
    EXPECT_EQ(NavAction::kNone, nav.touchUp(2000));
    EXPECT_FALSE(nav.flinging());
    EXPECT_TRUE(nav.moving());
    EXPECT_LT(untilItStands(&nav, 2000), 25.0f);   // a glide, not a jump
    EXPECT_EQ(30.0f, nav.scroll());
    nav.scrollTo(0);
    dragUp(&nav, 260);
    nav.touchUp(2000);
    untilItStands(&nav, 2000);
    EXPECT_EQ(430.0f, nav.scroll());   // nearer to the hotkeys
}

// A flick coasts to an item too, the one its speed reaches.
TEST(ButtonMapNavRest, AFlickStopsAtAnItem) {
    Nav nav;
    nav.setModel(drawing());
    nav.touchDown(300, 400, 0);
    nav.touchMove(300, 380, 16);
    nav.touchMove(300, 340, 32);
    nav.touchUp(40);
    ASSERT_TRUE(nav.flinging());
    untilItStands(&nav, 40);
    EXPECT_EQ(430.0f, nav.scroll());
    NavModel m = tenRows();
    for (int i = 10; i < 40; i++) { m.itemY.push_back(i * 30); m.itemH.push_back(30); }
    nav.setModel(m);
    nav.scrollTo(0);
    nav.touchDown(300, 400, 0);
    nav.touchMove(300, 380, 20);
    nav.touchMove(300, 360, 40);   // 1 px per ms
    nav.touchUp(45);
    untilItStands(&nav, 45);
    EXPECT_EQ(330.0f, nav.scroll());   // 20 dragged and 325 to coast: row 11 at 330 is the nearest
}

// A finger that stops the coasting: the content stays where it was caught and is drawn, taps nothing, and
// goes on to an item when the finger lifts.
TEST(ButtonMapNavRest, AFingerCatchesTheFlick) {
    Nav nav;
    nav.setModel(drawing());
    nav.touchDown(300, 400, 0);
    nav.touchMove(300, 380, 16);
    nav.touchMove(300, 340, 32);
    nav.touchUp(40);
    nav.tick(56);
    nav.touchDown(5, 5, 60);   // outside the panel
    const float caught = nav.scroll();
    EXPECT_GT(caught, 40.0f);
    EXPECT_LT(caught, 100.0f);
    EXPECT_FALSE(nav.flinging());
    EXPECT_TRUE(nav.moving());
    EXPECT_FALSE(nav.tick(76));
    EXPECT_EQ(NavAction::kNone, nav.touchUp(500));
    untilItStands(&nav, 500);
    EXPECT_EQ(30.0f, nav.scroll());
}

// The touch taken away in the middle of a drag (a second finger, a pop-up): the content still ends at an item.
TEST(ButtonMapNavRest, ACancelledDragEndsAtAnItem) {
    Nav nav;
    nav.setModel(drawing());
    dragUp(&nav, 100);
    EXPECT_TRUE(nav.touching());
    nav.touchCancel();
    EXPECT_FALSE(nav.touching());
    EXPECT_TRUE(nav.moving());
    untilItStands(&nav, 5000);
    EXPECT_EQ(30.0f, nav.scroll());
}

// An item taller than the body is drawn cut, so the view rests anywhere inside it: its middle can be read.
TEST(ButtonMapNavRest, InsideATallItemItStaysWhereItIsLeft) {
    NavModel m = tenRows();
    m.itemY = {0, 30, 60};
    m.itemH = {30, 30, 250};
    Nav nav;
    nav.setModel(m);
    dragUp(&nav, 130);
    nav.touchUp(2000);
    EXPECT_FALSE(nav.moving());
    EXPECT_EQ(130.0f, nav.scroll());
}

// The table for the drawing, edit mode or a turned screen under a coasting flick: the new view does not coast.
TEST(ButtonMapNavRest, AFlickEndsWithItsView) {
    Nav nav;
    nav.setModel(tenRows());
    nav.touchDown(300, 400, 0);
    nav.touchMove(300, 380, 16);
    nav.touchMove(300, 360, 32);
    nav.touchUp(40);
    ASSERT_TRUE(nav.flinging());
    nav.setModel(drawing());
    nav.scrollTo(0);
    EXPECT_FALSE(nav.moving());
    EXPECT_FALSE(nav.tick(56));
    EXPECT_EQ(0.0f, nav.scroll());
}

// Turned or resized: the same scroll can lie inside the drawing of the new layout.
TEST(ButtonMapNavRest, ANewLayoutIsShownFromAnItem) {
    Nav nav;
    nav.setModel(tenRows());
    nav.scrollTo(180);
    nav.setModel(drawing());
    EXPECT_EQ(30.0f, nav.scroll());
    // The same layout set again keeps the edit mode's place, its row at the body's bottom edge.
    nav.setModel(tenRows());
    nav.scrollTo(50);
    nav.setModel(tenRows());
    EXPECT_EQ(50.0f, nav.scroll());
}

// A press during a flick takes over: one move, no coasting after it, and never between two items.
TEST(ButtonMapNavRest, AButtonStopsAFlick) {
    for (const NavAction a : {NavAction::kLineUp, NavAction::kLineDown, NavAction::kPageUp, NavAction::kPageDown,
                              NavAction::kPrevSection, NavAction::kNextSection}) {
        Nav nav;
        nav.setModel(tenRows());
        nav.touchDown(300, 400, 0);
        nav.touchMove(300, 380, 16);
        nav.touchMove(300, 355, 32);
        nav.touchUp(40);
        ASSERT_TRUE(nav.flinging());
        nav.tick(50);
        nav.apply(a);
        EXPECT_FALSE(nav.moving()) << (int)a;
        const float at = nav.scroll();
        EXPECT_EQ(0.0f, std::fmod(at, 30.0f)) << (int)a;
        EXPECT_FALSE(nav.tick(66)) << (int)a;
        EXPECT_EQ(at, nav.scroll()) << (int)a;
    }
}

// Drawing the map takes a while, so the finger's reports come in lots, all read in the same moment: five of
// 8 px every 40 ms is 1 px per ms. Only the first of a lot counted, against the last of the one before (0.2,
// too slow for a flick).
TEST(ButtonMapNavTouch, AFlickReadInLots) {
    NavModel m = tenRows();
    for (int i = 10; i < 100; i++) { m.itemY.push_back(i * 30); m.itemH.push_back(30); }
    Nav nav;
    nav.setModel(m);
    float y = 900;
    nav.touchDown(300, y, 0);
    for (int frame = 1; frame <= 4; frame++)
        for (int i = 0; i < 5; i++) nav.touchMove(300, y -= 8, frame * 40);
    nav.touchUp(162);
    ASSERT_TRUE(nav.flinging());
    const float from = nav.scroll();
    untilItStands(&nav, 162);
    EXPECT_GT(nav.scroll() - from, 270.0f);
    EXPECT_LT(nav.scroll() - from, 360.0f);
}

// A quick flick is two or three reports long: the one that made it a drag counts.
TEST(ButtonMapNavTouch, AShortFlick) {
    Nav nav;
    nav.setModel(tenRows());
    nav.touchDown(300, 300, 0);
    nav.touchMove(300, 280, 20);
    nav.touchUp(30);
    EXPECT_TRUE(nav.flinging());
    // A tap that slid a little, slowly: nothing.
    nav.scrollTo(0);
    nav.touchDown(300, 300, 1000);
    nav.touchMove(300, 288, 1100);
    nav.touchUp(1110);
    EXPECT_FALSE(nav.moving());
    EXPECT_EQ(0.0f, nav.scroll());
}

// A thumb's drag begins across and goes on up: it scrolls, and is no swipe to another section at the lift.
TEST(ButtonMapNavTouch, ADragThatBeganAcross) {
    NavModel m = tenRows();
    m.sections = {0, 5};
    Nav nav;
    nav.setModel(m);
    nav.touchDown(300, 300, 0);
    nav.touchMove(312, 295, 10);
    EXPECT_FALSE(nav.dragging());
    nav.touchMove(315, 270, 20);   // the drag starts here
    EXPECT_TRUE(nav.dragging());
    EXPECT_EQ(0.0f, nav.scroll());
    nav.touchMove(345, 210, 1000);   // 45 px across in all, past swipeMin
    EXPECT_EQ(60.0f, nav.scroll());
    EXPECT_EQ(NavAction::kNone, nav.touchUp(2000));
    EXPECT_EQ(60.0f, nav.scroll());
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

namespace {

// Edit mode with row 4 selected at the bottom edge of a body of 115: the view rests at 35, between two items.
Nav rowAtTheBottomEdge() {
    NavModel m = tenRows();
    m.viewH = 115;
    Nav nav;
    nav.setModel(m);
    nav.scrollTo(35);
    return nav;
}

}  // namespace

// A touch that scrolls nothing leaves that view alone. It went on to the item at 30, and the selected row,
// cut by the body's edge there, was hidden.
TEST(ButtonMapNavEdit, ATouchThatScrollsNothing) {
    Nav nav = rowAtTheBottomEdge();
    nav.touchDown(300, 300, 0);
    nav.touchMove(300, 288, 100);   // just past the slop, slowly
    EXPECT_EQ(NavAction::kNone, nav.touchUp(1000));
    EXPECT_FALSE(nav.moving());
    EXPECT_EQ(35.0f, nav.scroll());
    nav.touchDown(300, 300, 2000);
    nav.touchMove(320, 300, 2100);   // across, short of a swipe
    EXPECT_EQ(NavAction::kNone, nav.touchUp(3000));
    EXPECT_FALSE(nav.moving());
    EXPECT_EQ(35.0f, nav.scroll());
    nav.touchDown(300, 300, 4000);
    nav.touchMove(280, 300, 4100);
    nav.touchMove(250, 300, 4200);   // a swipe, with no section further on
    EXPECT_EQ(NavAction::kNextSection, nav.touchUp(4300));
    EXPECT_FALSE(nav.moving());
    EXPECT_EQ(35.0f, nav.scroll());
    nav.touchDown(300, 300, 5000);
    nav.pointers(2);   // a second finger
    EXPECT_FALSE(nav.moving());
    EXPECT_EQ(35.0f, nav.scroll());
}

// A few pixels are a slip and go back; a drag that comes nearer to an item ends there.
TEST(ButtonMapNavEdit, ASmallDragGoesBack) {
    Nav nav = rowAtTheBottomEdge();
    dragUp(&nav, 5);
    EXPECT_EQ(40.0f, nav.scroll());
    nav.touchUp(2000);
    untilItStands(&nav, 2000);
    EXPECT_EQ(35.0f, nav.scroll());
    dragUp(&nav, 20);
    nav.touchUp(2000);
    untilItStands(&nav, 2000);
    EXPECT_EQ(60.0f, nav.scroll());
}

// The D-pad moves the selection, which sets the same layout again, while a finger holds the view between two
// items: the finger's lift no longer counts then, so the view goes to an item at once.
TEST(ButtonMapNavEdit, TheSameLayoutUnderADrag) {
    Nav nav;
    nav.setModel(drawing());
    dragUp(&nav, 200);
    nav.setModel(drawing());
    EXPECT_FALSE(nav.moving());
    EXPECT_EQ(30.0f, nav.scroll());
}
