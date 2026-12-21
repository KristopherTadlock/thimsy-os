// The Button Map's edit mode (wiibmap53, NanoButtonLabelEdit.h): selection, the row commands, the
// "Reset all" box (opens on No), Back one level a press, taps, and the selection kept by control id
// when the rows are built again (case 18). A held direction's repeat is NavInput's (NanoButtonMapNav,
// its own tests): the caller turns each repeat into Up or Down.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoButtonLabelEdit.h"

using android::bmap::labels::Editor;
using K = Editor::Key;
using C = Editor::Cmd;

namespace {

const std::vector<std::string> kRows = {"Buttons/A", "Buttons/B", "Shake", "IR", "Nunchuk/Stick"};

}  // namespace

TEST(ButtonLabelEdit, SelectStopsAtTheEnds) {
    Editor e;
    EXPECT_EQ(C::kNone, e.key(K::Down));   // closed: nothing
    e.open(kRows, 2);
    EXPECT_TRUE(e.isOpen());
    EXPECT_EQ(0, e.row());
    EXPECT_EQ(C::kNone, e.key(K::Up));
    EXPECT_EQ(C::kMoved, e.key(K::Down));
    EXPECT_EQ("Buttons/B", e.control());
    EXPECT_EQ(C::kMoved, e.key(K::PageDown));
    EXPECT_EQ(3, e.row());
    EXPECT_EQ(C::kMoved, e.key(K::PageDown));
    EXPECT_EQ(4, e.row());
    EXPECT_EQ(C::kNone, e.key(K::Down));
    EXPECT_EQ(C::kNone, e.key(K::PageDown));
    EXPECT_EQ(C::kMoved, e.key(K::PageUp));
    EXPECT_EQ(2, e.row());
    // Repeats from a held direction are more Downs.
    for (int i = 0; i < 10; i++) e.key(K::Down);
    EXPECT_EQ(4, e.row());
    EXPECT_EQ(C::kNone, e.key(K::Left));
    EXPECT_EQ(C::kNone, e.key(K::Right));
}

TEST(ButtonLabelEdit, RowCommands) {
    Editor e;
    e.open(kRows);
    e.key(K::Down);
    EXPECT_EQ(C::kEdit, e.key(K::Ok));
    EXPECT_EQ(1, e.row());
    EXPECT_EQ(C::kResetOne, e.key(K::North));
    EXPECT_EQ("Buttons/B", e.control());
    EXPECT_EQ(C::kLeave, e.key(K::Back));
    Editor empty;
    empty.open({});
    EXPECT_EQ(C::kNone, empty.key(K::Ok));
    EXPECT_EQ(C::kNone, empty.key(K::North));
    EXPECT_EQ("", empty.control());
}

TEST(ButtonLabelEdit, ResetAllAsksAndOpensOnNo) {
    Editor e;
    e.open(kRows);
    EXPECT_EQ(C::kMoved, e.key(K::Select));
    ASSERT_TRUE(e.confirmOpen());
    EXPECT_FALSE(e.confirmOnYes());
    // OK on No: nothing reset, the box closes.
    EXPECT_EQ(C::kMoved, e.key(K::Ok));
    EXPECT_FALSE(e.confirmOpen());
    // Right, then OK: reset all.
    e.key(K::Select);
    EXPECT_EQ(C::kMoved, e.key(K::Right));
    EXPECT_TRUE(e.confirmOnYes());
    EXPECT_EQ(C::kResetAll, e.key(K::Ok));
    EXPECT_FALSE(e.confirmOpen());
    // Back (and Select again) in the box is No, and stays in edit mode.
    e.key(K::Select);
    e.key(K::Right);
    EXPECT_EQ(C::kMoved, e.key(K::Back));
    EXPECT_FALSE(e.confirmOpen());
    EXPECT_TRUE(e.isOpen());
    e.key(K::Select);
    EXPECT_EQ(C::kMoved, e.key(K::Select));
    EXPECT_FALSE(e.confirmOpen());
    // Left goes back to No; the row keys do nothing in the box.
    e.key(K::Select);
    e.key(K::Right);
    e.key(K::Left);
    EXPECT_FALSE(e.confirmOnYes());
    EXPECT_EQ(C::kNone, e.key(K::North));
    EXPECT_EQ(0, e.row());
    EXPECT_EQ(C::kMoved, e.key(K::Ok));   // No
}

TEST(ButtonLabelEdit, Taps) {
    Editor e;
    e.open(kRows);
    EXPECT_EQ(C::kMoved, e.tap(3));
    EXPECT_EQ(3, e.row());
    EXPECT_EQ(C::kEdit, e.tap(3));
    EXPECT_EQ(C::kNone, e.tap(-1));
    EXPECT_EQ(C::kNone, e.tap(99));
    e.key(K::Select);
    EXPECT_EQ(C::kNone, e.tap(1));   // the box takes the answer, not the rows
    EXPECT_EQ(3, e.row());
}

TEST(ButtonLabelEdit, SelectionKeptByControlAfterARebuild) {
    Editor e;
    e.open(kRows);
    e.tap(2);   // Shake
    // A label split Swing into two rows above it, and removed nothing: still on Shake.
    e.rebuild({"Buttons/A", "Swing", "Swing/Forward", "Buttons/B", "Shake", "IR", "Nunchuk/Stick"});
    EXPECT_EQ("Shake", e.control());
    EXPECT_EQ(4, e.row());
    // Its row went (folded into another): the same place, clamped.
    e.rebuild({"Buttons/A", "Swing"});
    EXPECT_EQ(1, e.row());
    e.close();
    EXPECT_FALSE(e.isOpen());
    EXPECT_EQ(C::kNone, e.key(K::Ok));
}
