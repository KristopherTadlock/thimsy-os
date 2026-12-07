// The CPU Quick Menu's model (NanoRescueMenu.h, PLAN.md section 4.5): its rows for what has focus,
// why it is up, the cursor, and the No / Yes confirmation behind Close, Restart and Power Off.

#include <gtest/gtest.h>

#include "NanoRescueMenu.h"

using namespace android::nanorescuemenu;
using android::nanoconfirm::Cancel;
using android::nanoconfirm::Key;
using android::nanofocus::Focus;
using android::nanofocus::FocusKind;
using android::nanostall::Verdict;

namespace {
Context ctx(FocusKind k, const char* pkg, Verdict why = Verdict::Stall) {
    Context c;
    c.focus.kind = k;
    c.focus.pkg = pkg;
    c.reason = why;
    c.targetName = "Super Mario World";
    return c;
}
}  // namespace

TEST(RescueMenu, AGameGetsCloseGameFirst) {
    const Context c = ctx(FocusKind::Game, "com.retroarch.aarch64");
    const std::vector<Row> r = rows(c);
    ASSERT_EQ(r.size(), 4u);
    EXPECT_TRUE(r[0] == Row::Close);
    EXPECT_TRUE(r[1] == Row::Resume);
    EXPECT_TRUE(r[2] == Row::Restart);
    EXPECT_TRUE(r[3] == Row::PowerOff);
    EXPECT_STREQ(rowLabel(Row::Close, c.focus), "Close Game");
    EXPECT_STREQ(statusLine(c), "The game isn't responding.");
}

TEST(RescueMenu, AnAppGetsCloseAppFirst) {
    const Context c = ctx(FocusKind::App, "com.brave.browser");
    EXPECT_TRUE(rows(c)[0] == Row::Close);
    EXPECT_STREQ(rowLabel(Row::Close, c.focus), "Close App");
    EXPECT_STREQ(statusLine(c), "The app isn't responding.");
}

TEST(RescueMenu, NanosHomeHasNoCloseRow) {
    const Context c = ctx(FocusKind::None, "", Verdict::Forced);
    const std::vector<Row> r = rows(c);
    ASSERT_EQ(r.size(), 3u);
    EXPECT_TRUE(r[0] == Row::Resume);
    EXPECT_STREQ(statusLine(c), "CPU Quick Menu is on.");
}

TEST(RescueMenu, TheStatusLineSaysWhy) {
    EXPECT_STREQ(statusLine(ctx(FocusKind::Game, "a.b", Verdict::GpuUnavailable)), "Graphics aren't available.");
    EXPECT_STREQ(statusLine(ctx(FocusKind::Game, "a.b", Verdict::OverlayDead)), "Graphics aren't available.");
    EXPECT_STREQ(statusLine(ctx(FocusKind::Game, "a.b", Verdict::Forced)), "CPU Quick Menu is on.");
    EXPECT_STREQ(statusLine(ctx(FocusKind::NativeGame, "", Verdict::HoldNoSummon)), "The game isn't responding.");
    EXPECT_STREQ(statusLine(ctx(FocusKind::None, "", Verdict::Stall)), "Graphics aren't available.");
}

TEST(RescueMenu, TheControllerViewLine) {
    Context c = ctx(FocusKind::Game, "a.b");
    EXPECT_STREQ(secondLine(c), "");
    c.mapRequested = true;
    EXPECT_STREQ(secondLine(c), "The controller view isn't available.");
}

TEST(RescueMenu, TheCursorStartsOnCloseOrResume) {
    Menu m;
    m.open(ctx(FocusKind::Game, "a.b"));
    EXPECT_TRUE(m.selectedRow() == Row::Close);
    m.open(ctx(FocusKind::None, "", Verdict::Forced));
    EXPECT_TRUE(m.selectedRow() == Row::Resume);
}

TEST(RescueMenu, UpAndDownWrap) {
    Menu m;
    m.open(ctx(FocusKind::Game, "a.b"));
    EXPECT_TRUE(m.key(Key::Up) == Outcome::Moved);
    EXPECT_TRUE(m.selectedRow() == Row::PowerOff);
    EXPECT_TRUE(m.key(Key::Down) == Outcome::Moved);
    EXPECT_TRUE(m.selectedRow() == Row::Close);
    EXPECT_TRUE(m.key(Key::Down) == Outcome::Moved);
    EXPECT_TRUE(m.selectedRow() == Row::Resume);
    EXPECT_TRUE(m.key(Key::Left) == Outcome::None);
    EXPECT_TRUE(m.key(Key::Right) == Outcome::None);
}

TEST(RescueMenu, BAndTheFunctionButtonResume) {
    Menu m;
    m.open(ctx(FocusKind::Game, "a.b"));
    EXPECT_TRUE(m.key(Key::B) == Outcome::Resume);
    EXPECT_TRUE(m.key(Key::Function) == Outcome::Resume);
    m.key(Key::Down);   // Resume
    EXPECT_TRUE(m.key(Key::A) == Outcome::Resume);
}

TEST(RescueMenu, CloseAsksFirstAndADoublePressIsNo) {
    Menu m;
    m.open(ctx(FocusKind::Game, "com.retroarch.aarch64"));
    EXPECT_TRUE(m.key(Key::A) == Outcome::ConfirmOpen);
    EXPECT_TRUE(m.confirmOpen());
    EXPECT_TRUE(m.confirmRow() == Row::Close);
    EXPECT_EQ(m.confirmTitle(), "Close Game?");
    EXPECT_STREQ(m.confirmBodyFormat(), "%s will be closed. Anything you haven't saved will be lost.");
    EXPECT_EQ(m.confirm().target(), "com.retroarch.aarch64");
    EXPECT_TRUE(m.key(Key::A) == Outcome::ConfirmNo);   // the reflex second A
    EXPECT_FALSE(m.confirmOpen());
    EXPECT_TRUE(m.selectedRow() == Row::Close);           // back on the row
}

TEST(RescueMenu, ARightAClosesTheApp) {
    Menu m;
    m.open(ctx(FocusKind::App, "com.brave.browser"));
    EXPECT_TRUE(m.key(Key::A) == Outcome::ConfirmOpen);
    EXPECT_EQ(m.confirmTitle(), "Close App?");
    EXPECT_TRUE(m.key(Key::Right) == Outcome::ConfirmOpen);
    EXPECT_TRUE(m.key(Key::A) == Outcome::Close);
}

TEST(RescueMenu, BInTheDialogIsNoNotResume) {
    Menu m;
    m.open(ctx(FocusKind::Game, "a.b"));
    m.key(Key::A);
    m.key(Key::Right);
    EXPECT_TRUE(m.key(Key::B) == Outcome::ConfirmNo);
    EXPECT_FALSE(m.confirmOpen());
}

TEST(RescueMenu, RestartAndPowerOffAskToo) {
    Menu m;
    m.open(ctx(FocusKind::Game, "a.b"));
    m.key(Key::Down);
    m.key(Key::Down);   // Restart
    EXPECT_TRUE(m.selectedRow() == Row::Restart);
    EXPECT_TRUE(m.key(Key::A) == Outcome::ConfirmOpen);
    EXPECT_EQ(m.confirmTitle(), "Restart?");
    EXPECT_STREQ(m.confirmBodyFormat(), "The system will restart. Anything you haven't saved will be lost.");
    EXPECT_TRUE(m.key(Key::A) == Outcome::ConfirmNo);
    m.key(Key::Down);   // Power Off
    EXPECT_TRUE(m.key(Key::A) == Outcome::ConfirmOpen);
    EXPECT_EQ(m.confirmTitle(), "Power Off?");
    m.key(Key::Right);
    EXPECT_TRUE(m.key(Key::A) == Outcome::PowerOff);
    m.key(Key::Up);     // Restart
    m.key(Key::A);
    m.key(Key::Down);
    EXPECT_TRUE(m.key(Key::A) == Outcome::Restart);
}

TEST(RescueMenu, ADialogCancelledByItselfIsNo) {
    Menu m;
    m.open(ctx(FocusKind::Game, "a.b"));
    m.key(Key::A);
    m.key(Key::Right);
    m.cancelConfirm(Cancel::TargetGone);
    EXPECT_FALSE(m.confirmOpen());
    // Keys go to the menu again.
    EXPECT_TRUE(m.key(Key::Down) == Outcome::Moved);
}

TEST(RescueMenu, ReopeningResetsTheCursorAndDialog) {
    Menu m;
    m.open(ctx(FocusKind::Game, "a.b"));
    m.key(Key::Down);
    m.key(Key::Down);
    m.key(Key::A);
    m.open(ctx(FocusKind::Game, "a.b"));
    EXPECT_EQ(m.selection(), 0);
    EXPECT_FALSE(m.confirmOpen());
}
