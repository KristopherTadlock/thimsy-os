// AudioFlinger's frozen-app rules (ThimsyFrozenUids.h, from the Thimsy patch), built on the host by
// tests/unit/test_audioflinger_frozen.py against tests/fixtures/nano_gtest. armsnd53: ARMSX2's sound
// gone for good after Nano's overlays (build 52).
#include <gtest/gtest.h>

#include <cstdint>

#include "ThimsyFrozenUids.h"

namespace thimsy {
// The shipped one lives in AudioFlinger.cpp.
FrozenUids& frozenUids() {
    static FrozenUids sFrozen;
    return sFrozen;
}
}  // namespace thimsy

using thimsy::FrozenUids;

TEST(ThimsyFrozenUids, NothingFrozenAtStart) {
    FrozenUids f;
    EXPECT_FALSE(f.holds(10090));
    EXPECT_TRUE(thimsy::underrunCounts(f, 10090));
}

TEST(ThimsyFrozenUids, AFrozenAppsUnderrunsDoNotCount) {
    FrozenUids f;
    EXPECT_TRUE(f.handleParameter("thimsy_frozen_uid=10090"));
    EXPECT_TRUE(f.holds(10090));
    EXPECT_FALSE(thimsy::underrunCounts(f, 10090));
    // Other apps (Nano's own sounds, a music app) are untouched.
    EXPECT_TRUE(thimsy::underrunCounts(f, 10091));
    EXPECT_TRUE(thimsy::underrunCounts(f, 1000));
}

TEST(ThimsyFrozenUids, AThawCountsThemAgain) {
    FrozenUids f;
    f.handleParameter("thimsy_frozen_uid=10090");
    EXPECT_TRUE(f.handleParameter("thimsy_thawed_uid=10090"));
    EXPECT_FALSE(f.holds(10090));
    EXPECT_TRUE(thimsy::underrunCounts(f, 10090));
}

TEST(ThimsyFrozenUids, RapidToggles) {
    // Spamming the Quick Menu and the Button Map: freeze, thaw, freeze... ends in the last state.
    FrozenUids f;
    for (int i = 0; i < 50; ++i) {
        f.handleParameter("thimsy_frozen_uid=10090");
        EXPECT_TRUE(f.holds(10090));
        f.handleParameter("thimsy_thawed_uid=10090");
        EXPECT_FALSE(f.holds(10090));
    }
    // A second freeze of the same uid takes no second slot: one thaw ends it.
    f.handleParameter("thimsy_frozen_uid=10090");
    f.handleParameter("thimsy_frozen_uid=10090");
    f.handleParameter("thimsy_thawed_uid=10090");
    EXPECT_FALSE(f.holds(10090));
}

TEST(ThimsyFrozenUids, AThawOfAnotherAppLeavesTheFrozenOne) {
    FrozenUids f;
    f.handleParameter("thimsy_frozen_uid=10090");
    f.handleParameter("thimsy_thawed_uid=10123");
    EXPECT_TRUE(f.holds(10090));
}

TEST(ThimsyFrozenUids, SeveralAppsUpToTheSlots) {
    FrozenUids f;
    for (int i = 0; i < FrozenUids::kSlots; ++i) EXPECT_TRUE(f.freeze(10000 + i));
    // No slot left: that app is treated as running (as before), never wrongly held.
    EXPECT_FALSE(f.freeze(20000));
    EXPECT_TRUE(thimsy::underrunCounts(f, 20000));
    f.thaw(10001);
    EXPECT_TRUE(f.freeze(20000));
    EXPECT_TRUE(f.holds(20000));
    EXPECT_TRUE(f.holds(10000));
    EXPECT_FALSE(f.holds(10001));
}

TEST(ThimsyFrozenUids, OtherParametersAreLeftForTheHal) {
    FrozenUids f;
    EXPECT_FALSE(f.handleParameter("screen_state=off"));
    EXPECT_FALSE(f.handleParameter("bt_headset_nrec=on"));
    EXPECT_FALSE(f.handleParameter("thimsy_frozen=10090"));
    EXPECT_FALSE(f.handleParameter(""));
    EXPECT_FALSE(f.handleParameter(nullptr));
    EXPECT_FALSE(f.holds(10090));
}

TEST(ThimsyFrozenUids, MalformedOnesAreOursButDropped) {
    FrozenUids f;
    EXPECT_TRUE(f.handleParameter("thimsy_frozen_uid="));
    EXPECT_TRUE(f.handleParameter("thimsy_frozen_uid=-5"));
    EXPECT_TRUE(f.handleParameter("thimsy_frozen_uid=12x"));
    EXPECT_TRUE(f.handleParameter("thimsy_frozen_uid=99999999999"));
    EXPECT_TRUE(f.handleParameter("thimsy_frozen_uid=1;screen_state=off"));
    EXPECT_FALSE(f.holds(12));
    EXPECT_FALSE(f.holds(1));
    EXPECT_FALSE(f.holds(-5));
    EXPECT_TRUE(f.handleParameter("thimsy_frozen_uid=10090;"));
    EXPECT_TRUE(f.holds(10090));
}

TEST(ThimsyFrozenUids, NegativeUidsAreNeverHeld) {
    FrozenUids f;
    EXPECT_FALSE(f.freeze(-1));
    EXPECT_FALSE(f.holds(-1));
    EXPECT_TRUE(thimsy::underrunCounts(f, -1));
}

// A restarted system_server sends "thawed all" when ThimsyAppControl starts: a uid held for an app the
// old system_server froze is not held for good (its tracks could then never go to standby).
TEST(ThimsyFrozenUids, ThawAllClearsEveryHeldUid) {
    FrozenUids f;
    f.handleParameter("thimsy_frozen_uid=10090");
    f.handleParameter("thimsy_frozen_uid=10091");
    EXPECT_TRUE(f.handleParameter("thimsy_thawed_uid=all"));
    EXPECT_FALSE(f.holds(10090));
    EXPECT_FALSE(f.holds(10091));
    // The slots are free again.
    for (int32_t uid = 20000; uid < 20000 + FrozenUids::kSlots; ++uid) EXPECT_TRUE(f.freeze(uid));
    EXPECT_TRUE(f.handleParameter("thimsy_thawed_uid=all;"));
    EXPECT_FALSE(f.holds(20000));
    // "all" is only a thaw: a frozen "all" is ours but malformed, and holds nothing.
    EXPECT_TRUE(f.handleParameter("thimsy_frozen_uid=all"));
    EXPECT_FALSE(f.holds(0));
    EXPECT_TRUE(f.handleParameter("thimsy_thawed_uid=allx"));
}

// The client/server futex word protocol of AudioTrackShared.cpp, as a model: the client clears the
// wake bit and waits for the word to change from the value it read; the server sets the bit and
// wakes. A thread frozen by the cgroup freezer misses the wake; at the thaw its wait is restarted
// with the same expected value and sleeps on unless the word differs (Track::signalClientFlag).
namespace {

constexpr int32_t kWake = 1;   // CBLK_FUTEX_WAKE

struct Word {
    int32_t v = 0;
    // ClientProxy::obtainBuffer: the value it waits on (old & ~WAKE), after clearing the bit.
    int32_t clientWaitValue() {
        const int32_t old = v;
        v &= ~kWake;
        return old & ~kWake;
    }
    void serverRelease() { v |= kWake; }               // ServerProxy::releaseBuffer
    void disableOld() { v = 0x40000000; }               // the fixed store before armsnd53
    void disableNew() { v |= kWake; }                   // armsnd53
    bool restartedWaitReturns(int32_t expected) const { return v != expected; }
};

// Disable twice, each while the client thread is frozen in its wait; the first wakes it (and it
// restarts its track), the second is what matters.
bool secondFrozenDisableWakes(bool fixed) {
    Word w;
    int32_t expected = w.clientWaitValue();   // waiting, then frozen
    w.serverRelease();                          // the server drains the buffer (wake lost: frozen)
    fixed ? w.disableNew() : w.disableOld();    // ~1 s of empty underruns: disabled (wake lost)
    if (!w.restartedWaitReturns(expected)) return false;
    // Thawed: the wait returns, the client sees CBLK_DISABLED and restarts; later it waits again.
    expected = w.clientWaitValue();
    w.serverRelease();
    fixed ? w.disableNew() : w.disableOld();
    return w.restartedWaitReturns(expected);
}

}  // namespace

TEST(ThimsyFutexWake, TheOldFixedStoreLosesTheSecondFrozenDisable) {
    EXPECT_FALSE(secondFrozenDisableWakes(false));   // build 52: ARMSX2 silent for good
}

TEST(ThimsyFutexWake, SettingTheWakeBitNeverLosesIt) {
    EXPECT_TRUE(secondFrozenDisableWakes(true));
}
