// nano-rescue's controller input (NanoRescueInput.h, PLAN.md section 4.6): every way a handheld's
// pad reports the D-pad and the face buttons reaches the CPU Quick Menu, and the function button's
// hold is timed for the no-summon take-over.

#include <gtest/gtest.h>

#include "NanoRescueInput.h"

using namespace android::nanorescueinput;
using android::nanoconfirm::Key;

namespace {
constexpr int kFn = 0x44;     // KEY_F10, the RG Cube's function button from its pad
constexpr int kMode = 0x13c;  // BTN_MODE

Decoder decoder() {
    return Decoder([](int c) { return c == kFn || c == kMode; }, [](int c) { return c == kKeyBack; });
}

bool is(std::optional<Key> k, Key want) { return k.has_value() && *k == want; }
}  // namespace

TEST(RescueInput, DpadButtonsArrowsAndFaceButtons) {
    Decoder d = decoder();
    EXPECT_TRUE(is(d.feed(3, kEvKey, kBtnDpadUp, 1, 0), Key::Up));
    EXPECT_TRUE(is(d.feed(3, kEvKey, kBtnDpadDown, 1, 0), Key::Down));
    EXPECT_TRUE(is(d.feed(3, kEvKey, kBtnDpadLeft, 1, 0), Key::Left));
    EXPECT_TRUE(is(d.feed(3, kEvKey, kBtnDpadRight, 1, 0), Key::Right));
    EXPECT_TRUE(is(d.feed(4, kEvKey, kKeyUp, 1, 0), Key::Up));
    EXPECT_TRUE(is(d.feed(4, kEvKey, kKeyRight, 1, 0), Key::Right));
    EXPECT_TRUE(is(d.feed(3, kEvKey, kBtnA, 1, 0), Key::A));
    EXPECT_TRUE(is(d.feed(3, kEvKey, kBtnB, 1, 0), Key::B));
    EXPECT_TRUE(is(d.feed(4, kEvKey, kKeyEnter, 1, 0), Key::A));
    EXPECT_TRUE(is(d.feed(4, kEvKey, kKeyEsc, 1, 0), Key::B));
    EXPECT_TRUE(is(d.feed(5, kEvKey, kKeyBack, 1, 0), Key::B));
}

TEST(RescueInput, ReleasesDoNothing) {
    Decoder d = decoder();
    for (int code : {kBtnA, kBtnB, kBtnDpadUp, kKeyEnter, kKeyBack})
        EXPECT_FALSE(d.feed(3, kEvKey, code, 0, 0).has_value()) << code;
}

TEST(RescueInput, AnotherPlayersFunctionButtonAndBackHoldNothing) {
    // Controller Enable off: a second player's controller moves in the menu, and never opens it.
    Decoder d = decoder();
    d.setGuest(7, true);
    EXPECT_FALSE(d.feed(7, kEvKey, kFn, 1, 100).has_value());
    EXPECT_FALSE(d.functionHeld());
    EXPECT_FALSE(d.feed(7, kEvKey, kFn, 0, 200).has_value());
    EXPECT_TRUE(is(d.feed(7, kEvKey, kBtnDpadUp, 1, 300), Key::Up));
    EXPECT_TRUE(is(d.feed(7, kEvKey, kBtnA, 1, 300), Key::A));
    // Nor does it end player 1's hold.
    d.feed(3, kEvKey, kFn, 1, 1000);
    d.feed(7, kEvKey, kFn, 1, 1500);
    d.feed(7, kEvKey, kFn, 0, 1600);
    EXPECT_EQ(d.functionHeldMs(3000), 2000);
    EXPECT_TRUE(is(d.feed(3, kEvKey, kFn, 0, 3000), Key::Function));
    // Where Back is the function button too, its Back is B alone.
    Decoder s([](int) { return false; }, [](int c) { return c == kKeyBack; }, true);
    s.setGuest(7, true);
    EXPECT_TRUE(is(s.feed(7, kEvKey, kKeyBack, 1, 0), Key::B));
    EXPECT_FALSE(s.functionHeld());
    s.forget(7);   // its number goes to another device
    s.feed(7, kEvKey, kKeyBack, 1, 0);
    EXPECT_TRUE(s.functionHeld());
    s.setGuest(7, true);   // switched during the hold: the release still ends it
    s.feed(7, kEvKey, kKeyBack, 0, 500);
    EXPECT_FALSE(s.functionHeld());
}

TEST(RescueInput, AutoRepeatMovesButNeverChooses) {
    // A held A must not walk through the confirm dialog (A opens it, a repeat would answer it).
    Decoder d = decoder();
    EXPECT_TRUE(is(d.feed(3, kEvKey, kBtnDpadDown, 2, 0), Key::Down));
    EXPECT_FALSE(d.feed(3, kEvKey, kBtnA, 2, 0).has_value());
    EXPECT_FALSE(d.feed(3, kEvKey, kBtnB, 2, 0).has_value());
    EXPECT_FALSE(d.feed(3, kEvKey, kFn, 2, 0).has_value());
}

TEST(RescueInput, TheHatGivesOneKeyPerPush) {
    Decoder d = decoder();
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsHat0Y, 1, 0), Key::Down));
    EXPECT_FALSE(d.feed(3, kEvAbs, kAbsHat0Y, 1, 0).has_value());   // still held
    EXPECT_FALSE(d.feed(3, kEvAbs, kAbsHat0Y, 0, 0).has_value());   // back to the centre
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsHat0Y, -1, 0), Key::Up));
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsHat0Y, 1, 0), Key::Down));   // straight across
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsHat0X, -1, 0), Key::Left));
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsHat0X, 1, 0), Key::Right));
}

TEST(RescueInput, TheStickPastHalfWayWithHysteresis) {
    Decoder d = decoder();
    d.setRange(3, kAbsY, {0, 255});   // a centre of 127, half way at +-63
    EXPECT_FALSE(d.feed(3, kEvAbs, kAbsY, 160, 0).has_value());
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsY, 200, 0), Key::Down));
    // Wobbling between a quarter and half way neither repeats nor releases.
    EXPECT_FALSE(d.feed(3, kEvAbs, kAbsY, 170, 0).has_value());
    EXPECT_FALSE(d.feed(3, kEvAbs, kAbsY, 200, 0).has_value());
    // Back near the centre, then down again: a second key.
    EXPECT_FALSE(d.feed(3, kEvAbs, kAbsY, 130, 0).has_value());
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsY, 220, 0), Key::Down));
    EXPECT_FALSE(d.feed(3, kEvAbs, kAbsY, 127, 0).has_value());
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsY, 10, 0), Key::Up));
    // The default range (a signed 16-bit stick) on another device.
    EXPECT_TRUE(is(d.feed(4, kEvAbs, kAbsX, 30000, 0), Key::Right));
    EXPECT_TRUE(is(d.feed(4, kEvAbs, kAbsX, -30000, 0), Key::Left));
}

// A USB touch monitor (0..32767) or a pad's motion sensors: nano_rescue gives what is no stick an empty range.
TEST(RescueInput, AnEmptyRangeMovesNothing) {
    Decoder d = decoder();
    d.setRange(5, kAbsX, {0, 0});
    d.setRange(5, kAbsY, {0, 0});
    EXPECT_FALSE(d.feed(5, kEvAbs, kAbsX, 30000, 0).has_value());
    EXPECT_FALSE(d.feed(5, kEvAbs, kAbsY, 30000, 0).has_value());
    EXPECT_FALSE(d.feed(5, kEvAbs, kAbsX, 0, 0).has_value());
}

TEST(RescueInput, OtherAxesAndKeysAreIgnored) {
    Decoder d = decoder();
    EXPECT_FALSE(d.feed(3, kEvAbs, 0x02 /* ABS_Z, a trigger */, 255, 0).has_value());
    EXPECT_FALSE(d.feed(3, kEvKey, 0x133 /* BTN_X */, 1, 0).has_value());
    EXPECT_FALSE(d.feed(3, 0x04 /* EV_MSC */, 0x00, 1, 0).has_value());
}

TEST(RescueInput, TheFunctionButtonIsTimed) {
    Decoder d = decoder();
    EXPECT_FALSE(d.functionHeld());
    EXPECT_FALSE(d.feed(3, kEvKey, kFn, 1, 1000).has_value());   // nothing on the press
    EXPECT_TRUE(d.functionHeld());
    EXPECT_EQ(d.functionHeldMs(1000), 0);
    EXPECT_EQ(d.functionHeldMs(3000), 2000);
    // A second press report (another device's copy of the key) keeps the first press's time.
    d.feed(4, kEvKey, kMode, 1, 2500);
    EXPECT_EQ(d.functionHeldMs(3000), 2000);
    EXPECT_TRUE(is(d.feed(4, kEvKey, kMode, 0, 3100), Key::Function));   // the release acts
    EXPECT_FALSE(d.functionHeld());
    // A second device's release of the same press does nothing more.
    EXPECT_FALSE(d.feed(3, kEvKey, kFn, 0, 3110).has_value());
    EXPECT_EQ(d.functionHeldMs(4000), 0);
}

TEST(RescueInput, TheFunctionButtonActsWhenLetGo) {
    // PhoneWindowManager arms the Quick Menu at the press, so the CPU Quick Menu must still be up
    // then: closing it on the press would let the release raise a menu again.
    Decoder d = decoder();
    EXPECT_FALSE(d.feed(3, kEvKey, kFn, 1, 0).has_value());
    EXPECT_FALSE(d.feed(3, kEvKey, kFn, 2, 500).has_value());   // auto-repeat
    EXPECT_TRUE(is(d.feed(3, kEvKey, kFn, 0, 900), Key::Function));
    // A release with no press seen (pressed before nano-rescue opened the device) is nothing.
    Decoder d2 = decoder();
    EXPECT_FALSE(d2.feed(3, kEvKey, kFn, 0, 0).has_value());
}

TEST(RescueInput, ADeviceGoingAwayEndsItsHold) {
    Decoder d = decoder();
    d.feed(7, kEvKey, kFn, 1, 0);
    d.feed(7, kEvAbs, kAbsHat0Y, 1, 0);
    d.forget(7);
    EXPECT_FALSE(d.functionHeld());
    // The hat's state went with it: a new device with the same fd number pushing down is a key.
    EXPECT_TRUE(is(d.feed(7, kEvAbs, kAbsHat0Y, 1, 0), Key::Down));
    d.feed(7, kEvKey, kFn, 1, 0);
    d.clearHold();
    EXPECT_FALSE(d.functionHeld());
}

TEST(RescueInput, ASummonDuringTheHoldIsSeen) {
    HoldWatch w;
    w.update(true, false);
    EXPECT_FALSE(w.summonDuringHold());
    w.update(true, true);   // PhoneWindowManager raised the overlay
    EXPECT_TRUE(w.summonDuringHold());
    w.update(true, false);
    EXPECT_TRUE(w.summonDuringHold());   // it stays seen for the rest of the hold
    w.update(false, false);
    EXPECT_FALSE(w.summonDuringHold());
}

TEST(RescueInput, AnOverlayAlreadyUpAtThePressIsNotASummon) {
    HoldWatch w;
    w.update(true, true);
    w.update(true, true);
    EXPECT_FALSE(w.summonDuringHold());
    // It goes down and comes back during the hold: that is a summon.
    w.update(true, false);
    w.update(true, true);
    EXPECT_TRUE(w.summonDuringHold());
}

TEST(RescueInput, TheHoldThatOpenedTheMenuDoesNotCloseItOnRelease) {
    // D5: system_server stuck, the button held 2 s opens the menu with it still down. Its release
    // (Key::Function, Resume in the menu) is not for the menu; a press made after it opened is.
    Decoder d = decoder();
    d.feed(3, kEvKey, kFn, 1, 1000);
    const int64_t opened = 3000;
    auto k = d.feed(3, kEvKey, kFn, 0, 3300);
    ASSERT_TRUE(is(k, Key::Function));
    EXPECT_EQ(d.releasedPressMs(), 1000);
    EXPECT_FALSE(forMenu(*k, 3300, d.releasedPressMs(), opened));
    d.feed(3, kEvKey, kFn, 1, 4000);
    k = d.feed(3, kEvKey, kFn, 0, 4100);
    ASSERT_TRUE(is(k, Key::Function));
    EXPECT_TRUE(forMenu(*k, 4100, d.releasedPressMs(), opened));
    // Other keys only need to come after the open.
    EXPECT_TRUE(forMenu(Key::A, 3300, -1, opened));
    EXPECT_FALSE(forMenu(Key::A, 2999, -1, opened));
}

TEST(RescueInput, DroppedEventsForgetTheHoldAndTheStick) {
    Decoder d = decoder();
    d.feed(3, kEvKey, kFn, 1, 0);
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsHat0X, 1, 0), Key::Right));
    // SYN_DROPPED from another device changes nothing here.
    d.feed(4, kEvSyn, kSynDropped, 0, 10);
    EXPECT_TRUE(d.functionHeld());
    // From this one: the release may be lost, so the hold and the hat's direction are forgotten.
    d.feed(3, kEvSyn, kSynDropped, 0, 20);
    EXPECT_FALSE(d.functionHeld());
    EXPECT_EQ(d.functionHeldMs(5000), 0);
    EXPECT_TRUE(is(d.feed(3, kEvAbs, kAbsHat0X, 1, 30), Key::Right));
}

TEST(RescueInput, MenuKeyFeedsEveryEventAndPassesOnlyTheMenusKeys) {
    // The composition both rescues' loops use: the decoder sees every event, shown or not, and only
    // a key forMenu accepts comes out.
    Decoder d = decoder();
    const int64_t opened = 3000;
    // Nothing is up: no key, but the press is still timed.
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 1, 1000, 1000, false, -1).has_value());
    EXPECT_TRUE(d.functionHeld());
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kBtnA, 1, 1100, 1100, false, -1).has_value());
    // The menu opened at 3000 with the button down: its release is the opening hold's, refused.
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 0, 3300, 3300, true, opened).has_value());
    EXPECT_FALSE(d.functionHeld());
    // Read after the open but stamped before it (the summon's own pass): refused.
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kBtnA, 1, 3010, 2990, true, opened).has_value());
    // Stamped after the open: passed, whatever the read time.
    EXPECT_TRUE(is(menuKey(d, 3, kEvKey, kBtnA, 1, 3400, 3350, true, opened), Key::A));
    // A press and release made inside the menu: Resume by the function button.
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 1, 4000, 4000, true, opened).has_value());
    EXPECT_TRUE(is(menuKey(d, 3, kEvKey, kFn, 0, 4100, 4100, true, opened), Key::Function));
    // Releases and other events are never keys.
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kBtnA, 0, 4200, 4200, true, opened).has_value());
}

TEST(RescueInput, APressMadeWhileTheMenuOpenedDoesNotCloseIt) {
    // Core::open waits for the game's suspend: a second press made in that wait (2950) is read only after
    // the menu opened (3000). Its release is not Resume; the next full press is.
    Decoder d = decoder();
    const int64_t opened = 3000;
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 1, 3050, 2950, true, opened).has_value());
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 0, 3300, 3300, true, opened).has_value());
    EXPECT_EQ(d.releasedPressMs(), 2950);
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 1, 3500, 3500, true, opened).has_value());
    EXPECT_TRUE(is(menuKey(d, 3, kEvKey, kFn, 0, 3600, 3600, true, opened), Key::Function));
}

TEST(RescueInput, AHoldReadLateIsTimedFromItsPress) {
    // The loop was busy for 300 ms: the button has been down since 1000, so its 2 s are over at 3000.
    Decoder d = decoder();
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 1, 1300, 1000, false, -1).has_value());
    EXPECT_EQ(d.functionHeldMs(1300), 300);
    EXPECT_EQ(d.functionHeldMs(3000), 2000);
    // The menu it opened stays when the button is let go.
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 0, 3400, 3350, true, 3000).has_value());
    EXPECT_FALSE(d.functionHeld());
}

TEST(RescueInput, APressStampedAfterTheLoopsClockIsHeldForNoTime) {
    // It came between the loop's look at the clock (4000) and the read: a hold is never negative, and the
    // press is still one made in the menu.
    Decoder d = decoder();
    const int64_t opened = 4000;
    EXPECT_FALSE(menuKey(d, 3, kEvKey, kFn, 1, 4000, 4002, true, opened).has_value());
    EXPECT_TRUE(d.functionHeld());
    EXPECT_EQ(d.functionHeldMs(4000), 0);
    EXPECT_TRUE(is(menuKey(d, 3, kEvKey, kFn, 0, 4100, 4101, true, opened), Key::Function));
}

TEST(RescueInput, ForgettingTheDeviceEndsAHoldAndADirectionItsReaderMissed) {
    // A reader that stops reading (Linux's tap between leases) misses releases: forget(fd) at the
    // next start drops the stale press and direction, so the next ones count afresh.
    Decoder d = decoder();
    d.feed(0, kEvKey, kFn, 1, 1000);
    EXPECT_TRUE(is(d.feed(0, kEvAbs, kAbsHat0X, 1, 1000), Key::Right));
    d.forget(0);
    EXPECT_FALSE(d.functionHeld());
    const int64_t opened = 5000;
    EXPECT_TRUE(is(menuKey(d, 0, kEvAbs, kAbsHat0X, 1, 5100, 5100, true, opened), Key::Right));
    EXPECT_FALSE(menuKey(d, 0, kEvKey, kFn, 1, 5200, 5200, true, opened).has_value());
    EXPECT_TRUE(is(menuKey(d, 0, kEvKey, kFn, 0, 5300, 5300, true, opened), Key::Function));
    EXPECT_EQ(d.releasedPressMs(), 5200);
}

TEST(RescueInput, AHeldBackIsTheFunctionHoldWhereBackDoublesAsThatButton) {
    // The RG Vita Pro, the GKD 350H Ultra and the Retroid Pocket Duo have no function button.
    Decoder d([](int) { return false; }, [](int c) { return c == kKeyBack; }, true);
    EXPECT_TRUE(is(d.feed(5, kEvKey, kKeyBack, 1, 1000), Key::B));
    EXPECT_TRUE(d.functionHeld());
    EXPECT_EQ(d.functionHeldMs(3000), 2000);
    EXPECT_FALSE(d.feed(5, kEvKey, kKeyBack, 2, 3000).has_value());
    EXPECT_FALSE(d.feed(5, kEvKey, kKeyBack, 0, 3100).has_value());   // the menu it opened stays
    EXPECT_FALSE(d.functionHeld());
    // Everywhere else Back is only Back.
    Decoder own = decoder();
    EXPECT_TRUE(is(own.feed(5, kEvKey, kKeyBack, 1, 1000), Key::B));
    EXPECT_FALSE(own.functionHeld());
}
