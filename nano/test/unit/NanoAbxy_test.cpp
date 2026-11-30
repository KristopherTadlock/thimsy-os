// NanoAbxy.h: Nano reading each pad's face buttons by its print (A confirms), from gammapad's source
// tag on Android and thimsy-padd's on Linux (docs/linux/controls.md 5.4). Driven through unswapWith
// with a fake pad check and a fake ABXY Swap, so no device and no property is needed: both builds run
// it (Android's host tests and the fork's).

#include <gtest/gtest.h>

#include <linux/input.h>

#include "NanoAbxy.h"

using namespace nanoabxy;

namespace {

// Every case its own key into the shared state table, cleared first.
int freshFd(int fd) {
    forget(fd);
    stateOf(fd).tag.store(0);
    return fd;
}

input_event key(int code, int value) {
    input_event ev = {};
    ev.type = EV_KEY;
    ev.code = (unsigned short)code;
    ev.value = value;
    return ev;
}

input_event tag(int value) {
    input_event ev = {};
    ev.type = EV_MSC;
    ev.code = MSC_SERIAL;
    ev.value = value;
    return ev;
}

// One event through unswapWith; returns the code it leaves.
int decode(int fd, input_event ev, bool pad, bool swap) {
    unswapWith(fd, ev, [pad](int) { return pad; }, [swap]() { return swap; });
    return ev.code;
}

}  // namespace

TEST(Abxy, TagAndSwapDecideTheCodeOnAPad) {
    // gammapad (and padd) give every pad's face buttons by position; Nano wants the print.
    struct Case {
        int tag;    // 0: no tag seen yet (taken as Nintendo)
        bool swap;
        int in, want;
    };
    const Case kCases[] = {
        {1, false, BTN_A, BTN_B},  // a Nintendo print: the bottom button is printed B
        {1, false, BTN_X, BTN_Y},
        {2, false, BTN_A, BTN_A},  // an Xbox print: as given
        {2, false, BTN_Y, BTN_Y},
        {1, true, BTN_A, BTN_A},   // ABXY Swap undoes the Nintendo flip
        {2, true, BTN_A, BTN_B},   // and flips an Xbox print
        {2, true, BTN_X, BTN_Y},
        {0, false, BTN_B, BTN_A},  // no tag yet: Nintendo
    };
    int fd = 900;
    for (const Case& c : kCases) {
        SCOPED_TRACE(testing::Message() << "tag " << c.tag << " swap " << c.swap << " code " << c.in);
        freshFd(++fd);
        if (c.tag) decode(fd, tag(c.tag), true, c.swap);
        EXPECT_EQ(decode(fd, key(c.in, 1), true, c.swap), c.want);
        EXPECT_EQ(decode(fd, key(c.in, 0), true, c.swap), c.want);  // the release, the same
    }
}

TEST(Abxy, AReleaseTakesItsPressesCode) {
    const int fd = freshFd(940);
    decode(fd, tag(1), true, false);
    EXPECT_EQ(decode(fd, key(BTN_A, 1), true, false), BTN_B);
    // ABXY Swap turned on and another pad's tag in between: the release is still the press's.
    decode(fd, tag(2), true, true);
    EXPECT_EQ(decode(fd, key(BTN_A, 0), true, true), BTN_B);
    // The next press follows the new state.
    EXPECT_EQ(decode(fd, key(BTN_A, 1), true, true), BTN_B);
    EXPECT_EQ(decode(fd, key(BTN_A, 0), true, false), BTN_B);
    EXPECT_EQ(decode(fd, key(BTN_A, 1), true, false), BTN_A);
}

TEST(Abxy, ADeviceThatIsNoPadPassesUntouched) {
    const int fd = freshFd(941);
    decode(fd, tag(1), false, false);  // not a pad: its tag is not taken
    EXPECT_EQ(stateOf(fd).tag.load(), 0);
    EXPECT_EQ(decode(fd, key(BTN_A, 1), false, true), BTN_A);
    EXPECT_EQ(decode(fd, key(BTN_A, 0), false, true), BTN_A);
    EXPECT_EQ(modelCode(fd, BTN_A), BTN_A);
    EXPECT_EQ(gameCode(fd, BTN_A), BTN_A);
}

TEST(Abxy, OtherKeysAndNoDescriptor) {
    const int fd = freshFd(942);
    decode(fd, tag(1), true, false);
    EXPECT_EQ(decode(fd, key(BTN_TL, 1), true, false), BTN_TL);
    EXPECT_EQ(decode(fd, key(BTN_START, 1), true, true), BTN_START);
    input_event ev = key(BTN_A, 1);
    unswapWith(-1, ev, [](int) { return true; }, []() { return true; });
    EXPECT_EQ(ev.code, BTN_A);
    EXPECT_FALSE(isGammapadPad(-1));
}

TEST(Abxy, ModelAndGameCodes) {
    // An Xbox print's bottom button arrives as BTN_A and sits where the built-in pad's BTN_B does.
    const int fd = freshFd(943);
    decode(fd, tag(2), true, false);
    const int code = decode(fd, key(BTN_A, 1), true, false);
    EXPECT_EQ(code, BTN_A);
    EXPECT_EQ(modelCode(fd, code), BTN_B);
    EXPECT_EQ(gameCode(fd, code), BTN_B);
    decode(fd, key(BTN_A, 0), true, false);
    // With ABXY Swap the game gets the position swapped.
    const int code2 = decode(fd, key(BTN_A, 1), true, true);
    EXPECT_EQ(code2, BTN_B);
    EXPECT_EQ(modelCode(fd, code2), BTN_A);
    EXPECT_EQ(gameCode(fd, code2), BTN_B);
}

TEST(Abxy, EachTapKeyKeepsItsOwnState) {
    // Linux's tap: one key per player, so two pads' tags and held buttons never mix.
    const int p1 = freshFd(tapKey(1)), p2 = freshFd(tapKey(2));
    EXPECT_NE(p1, p2);
    input_event t1 = tag(1), t2 = tag(2);
    unswapTagged(p1, t1);
    unswapTagged(p2, t2);
    EXPECT_EQ(stateOf(p1).tag.load(), 1);
    EXPECT_EQ(stateOf(p2).tag.load(), 2);
    // Swap from the property: unset on the host, off.
    input_event a1 = key(BTN_A, 1), a2 = key(BTN_A, 1);
    unswapTagged(p1, a1);
    unswapTagged(p2, a2);
    EXPECT_EQ(a1.code, BTN_B);
    EXPECT_EQ(a2.code, BTN_A);
    input_event r1 = key(BTN_A, 0);
    unswapTagged(p1, r1);
    EXPECT_EQ(r1.code, BTN_B);
    EXPECT_EQ(tapKey(1), kTapKeyBase - 1);
    EXPECT_EQ(tapKey(0), kTapKeyBase - 63);   // out of range: the last key
    EXPECT_EQ(tapKey(64), kTapKeyBase - 63);
}
