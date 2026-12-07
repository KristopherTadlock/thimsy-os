// The No / Yes confirmation behind Close Game / Close App (NanoConfirm.h, PLAN.md section 2.2, D12):
// it opens on No, so a stray press or A pressed twice never closes anything.

#include <gtest/gtest.h>

#include "NanoConfirm.h"

using namespace android::nanoconfirm;

TEST(Confirm, OpensOnNo) {
    Confirm c;
    EXPECT_FALSE(c.isOpen());
    c.open("com.retroarch.aarch64");
    EXPECT_TRUE(c.isOpen());
    EXPECT_TRUE(c.selection() == Choice::No);
    EXPECT_EQ(c.target(), "com.retroarch.aarch64");
}

TEST(Confirm, AAloneIsNo) {
    Confirm c;
    c.open("pkg.a");
    EXPECT_TRUE(c.key(Key::A) == Result::No);
    EXPECT_FALSE(c.isOpen());
}

TEST(Confirm, ADoublePressNeverCloses) {
    // The reflex: A to open the dialog (done by the menu), A again. Then a third A on a closed dialog.
    Confirm c;
    c.open("pkg.a");
    EXPECT_TRUE(c.key(Key::A) == Result::No);
    EXPECT_TRUE(c.key(Key::A) == Result::No);
}

TEST(Confirm, BAndTheFunctionButtonAreNo) {
    for (Key k : {Key::B, Key::Function}) {
        Confirm c;
        c.open("pkg.a");
        c.key(Key::Right);   // even with Yes selected
        EXPECT_TRUE(c.key(k) == Result::No);
        EXPECT_FALSE(c.isOpen());
    }
}

TEST(Confirm, RightThenAIsYes) {
    Confirm c;
    c.open("pkg.a");
    EXPECT_TRUE(c.key(Key::Right) == Result::Open);
    EXPECT_TRUE(c.selection() == Choice::Yes);
    EXPECT_TRUE(c.key(Key::A) == Result::Yes);
    EXPECT_FALSE(c.isOpen());
}

TEST(Confirm, DownIsYesToo) {
    Confirm c;
    c.open("pkg.a");
    c.key(Key::Down);
    EXPECT_TRUE(c.key(Key::A) == Result::Yes);
}

TEST(Confirm, MovesDoNotWrap) {
    Confirm c;
    c.open("pkg.a");
    c.key(Key::Left);   // already on No: stays
    EXPECT_TRUE(c.selection() == Choice::No);
    c.key(Key::Up);
    EXPECT_TRUE(c.selection() == Choice::No);
    c.key(Key::Right);
    c.key(Key::Right);  // on Yes: stays (no wrap back to No)
    EXPECT_TRUE(c.selection() == Choice::Yes);
    c.key(Key::Down);
    EXPECT_TRUE(c.selection() == Choice::Yes);
    c.key(Key::Left);
    EXPECT_TRUE(c.selection() == Choice::No);
    EXPECT_TRUE(c.key(Key::A) == Result::No);
}

TEST(Confirm, GoingAwayByItselfIsNo) {
    for (Cancel why : {Cancel::OverlayDismissed, Cancel::TargetGone, Cancel::RescueTookOver}) {
        Confirm c;
        c.open("pkg.a");
        c.key(Key::Right);
        EXPECT_TRUE(c.cancel(why) == Result::No);
        EXPECT_FALSE(c.isOpen());
        EXPECT_TRUE(c.selection() == Choice::No);
    }
}

TEST(Confirm, ReopeningStartsOnNoAgain) {
    Confirm c;
    c.open("pkg.a");
    c.key(Key::Right);
    c.cancel(Cancel::OverlayDismissed);
    c.open("pkg.b");
    EXPECT_TRUE(c.selection() == Choice::No);
    EXPECT_EQ(c.target(), "pkg.b");
}

TEST(Confirm, YesActsOnTheTargetCapturedAtOpen) {
    // Focus may change while the dialog is up (the app opened something); Yes still names the one the
    // dialog was opened for.
    Confirm c;
    c.open("com.retroarch.aarch64");
    c.key(Key::Right);
    EXPECT_TRUE(c.key(Key::A) == Result::Yes);
    EXPECT_EQ(c.target(), "com.retroarch.aarch64");
}

TEST(Confirm, KeysOnAClosedDialogDoNothing) {
    Confirm c;
    EXPECT_TRUE(c.key(Key::Right) == Result::No);
    EXPECT_TRUE(c.key(Key::A) == Result::No);
    EXPECT_FALSE(c.isOpen());
}
