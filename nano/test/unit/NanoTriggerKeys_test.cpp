// NanoTriggerKeys.h: the L2/R2 press Nano's menus, its Quick Resume runner and drastic-nano make from an
// analog trigger when the pad has no trigger key (xbox_triggers_plan.md step 2), on fake devices.
#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h>

#include <vector>

#include "NanoTriggerKeys.h"

using namespace nanotrig;

namespace {

input_event absEv(int code, int value) {
    input_event ev = {};
    ev.type = EV_ABS;
    ev.code = (uint16_t)code;
    ev.value = value;
    return ev;
}

input_event syn() {
    input_event ev = {};
    ev.type = EV_SYN;
    ev.code = SYN_REPORT;
    return ev;
}

struct Edge {
    int code, value;
    bool operator==(const Edge& o) const { return code == o.code && value == o.value; }
};

// Feeds CODE through VALUES and returns the key events the gate made.
std::vector<Edge> drive(Gate& g, int code, const std::vector<int>& values) {
    std::vector<Edge> out;
    for (int v : values) {
        g.feed(absEv(code, v));
        input_event k;
        while (g.pop(&k)) {
            EXPECT_EQ(k.type, EV_KEY);
            out.push_back({k.code, k.value});
        }
    }
    return out;
}

Range range(int min, int max) {
    Range r;
    r.present = true;
    r.min = min;
    r.max = max;
    return r;
}

// gammapad's virtual pad after the change: ABS_BRAKE/ABS_GAS 0..32767, right stick on a bipolar
// ABS_Z/ABS_RZ, no BTN_TL2/BTN_TR2.
Caps virtualPad() {
    Caps c;
    c.brake = range(0, 32767);
    c.gas = range(0, 32767);
    c.z = range(-32768, 32767);
    c.rz = range(-32768, 32767);
    return c;
}

Gate gateFor(const Caps& c) {
    Gate g;
    g.configure(configFor(c));
    return g;
}

}  // namespace

TEST(TriggerKeys, OneThresholdEverywhere) {
    EXPECT_EQ(kPressFrac, 0.5f);
    EXPECT_EQ(kReleaseFrac, 0.375f);
    EXPECT_EQ(kPress32767, 16384);
    EXPECT_EQ(kRelease32767, 12288);
    EXPECT_EQ(pressPoint(0, 32767), 16384);
    EXPECT_EQ(releasePoint(0, 32767), 12288);
    EXPECT_EQ(pressPoint(0, 255), 128);   // Linux padd Merger.h
    EXPECT_EQ(releasePoint(0, 255), 96);
    EXPECT_EQ(pressPoint(0, 1023), 512);
    EXPECT_EQ(releasePoint(0, 1023), 384);
    // The fractions and the integer forms agree.
    EXPECT_EQ((int)(kPressFrac * 32768), kPress32767);
    EXPECT_EQ((int)(kReleaseFrac * 32768), kRelease32767);
}

TEST(TriggerKeys, AnAxisOnlyPadPressesOnceAtHalfAndLetsGoBelowThreeEighths) {
    Gate g = gateFor(virtualPad());
    EXPECT_EQ(drive(g, ABS_BRAKE, {0, 10000, 16383}), std::vector<Edge>{});
    EXPECT_EQ(drive(g, ABS_BRAKE, {16384}), (std::vector<Edge>{{BTN_TL2, 1}}));
    EXPECT_TRUE(g.down(0));
    // Held and wobbling between the two points: nothing.
    EXPECT_EQ(drive(g, ABS_BRAKE, {20000, 32767, 12300, 16383, 12288}), std::vector<Edge>{});
    EXPECT_EQ(drive(g, ABS_BRAKE, {12287}), (std::vector<Edge>{{BTN_TL2, 0}}));
    EXPECT_EQ(drive(g, ABS_BRAKE, {0, 12288, 16383}), std::vector<Edge>{});
    // The whole plan sequence: exactly one press and one release.
    Gate h = gateFor(virtualPad());
    EXPECT_EQ(drive(h, ABS_GAS, {0, 10000, 16384, 20000, 12300, 12287, 0}),
              (std::vector<Edge>{{BTN_TR2, 1}, {BTN_TR2, 0}}));
}

TEST(TriggerKeys, TheSidesAreIndependent) {
    Gate g = gateFor(virtualPad());
    EXPECT_EQ(drive(g, ABS_BRAKE, {32767}), (std::vector<Edge>{{BTN_TL2, 1}}));
    EXPECT_EQ(drive(g, ABS_GAS, {32767}), (std::vector<Edge>{{BTN_TR2, 1}}));
    EXPECT_EQ(drive(g, ABS_BRAKE, {0}), (std::vector<Edge>{{BTN_TL2, 0}}));
    EXPECT_TRUE(g.down(1));
}

TEST(TriggerKeys, APadThatSendsTheKeyItselfGetsNoSecondPress) {
    // The built-in pad with gammapad off, digital_triggers 1, a DualShock 4: key bits and axes.
    Caps c = virtualPad();
    c.keyL = c.keyR = true;
    Gate g = gateFor(c);
    EXPECT_FALSE(g.config().any());
    EXPECT_EQ(drive(g, ABS_BRAKE, {0, 32767, 0}), std::vector<Edge>{});
    EXPECT_EQ(drive(g, ABS_GAS, {0, 32767, 0}), std::vector<Edge>{});
    // Its axes still give the analog pull.
    int side = -1;
    int16_t pull = 0;
    EXPECT_TRUE(g.analog(ABS_GAS, 32767, &side, &pull));
    EXPECT_EQ(side, 1);
    EXPECT_EQ(pull, 0x7fff);
}

TEST(TriggerKeys, OnlyTheSideWithoutItsKeyIsMade) {
    Caps c = virtualPad();
    c.keyL = true;   // a remap left the left trigger's key on the pad
    Gate g = gateFor(c);
    EXPECT_EQ(drive(g, ABS_BRAKE, {32767, 0}), std::vector<Edge>{});
    EXPECT_EQ(drive(g, ABS_GAS, {32767, 0}), (std::vector<Edge>{{BTN_TR2, 1}, {BTN_TR2, 0}}));
}

TEST(TriggerKeys, TheVirtualPadsBipolarRightStickIsNeverATrigger) {
    Gate g = gateFor(virtualPad());
    EXPECT_EQ(g.sideOf(ABS_Z), -1);
    EXPECT_EQ(g.sideOf(ABS_RZ), -1);
    EXPECT_EQ(drive(g, ABS_Z, {-32768, 0, 32767, 0}), std::vector<Edge>{});
    EXPECT_EQ(drive(g, ABS_RZ, {32767}), std::vector<Edge>{});
    // Bipolar Z/RZ with no ABS_BRAKE/ABS_GAS at all: still a stick.
    Caps c;
    c.z = range(-32768, 32767);
    c.rz = range(-32768, 32767);
    c.rx = c.ry = true;
    EXPECT_EQ(configFor(c).side[0].axis, -1);
    EXPECT_EQ(configFor(c).side[1].axis, -1);
}

TEST(TriggerKeys, AUnipolarZIsATriggerWhenTheRightStickIsElsewhere) {
    // xpad's Xbox 360 pad: ABS_Z/ABS_RZ 0..255 triggers, ABS_RX/ABS_RY right stick, no BTN_TL2.
    Caps c;
    c.z = range(0, 255);
    c.rz = range(0, 255);
    c.rx = c.ry = true;
    Gate g = gateFor(c);
    EXPECT_EQ(g.sideOf(ABS_Z), 0);
    EXPECT_EQ(g.sideOf(ABS_RZ), 1);
    EXPECT_EQ(drive(g, ABS_Z, {0, 127}), std::vector<Edge>{});
    EXPECT_EQ(drive(g, ABS_Z, {128}), (std::vector<Edge>{{BTN_TL2, 1}}));
    EXPECT_EQ(drive(g, ABS_Z, {96}), std::vector<Edge>{});
    EXPECT_EQ(drive(g, ABS_Z, {95}), (std::vector<Edge>{{BTN_TL2, 0}}));
    EXPECT_EQ(drive(g, ABS_RZ, {255, 0}), (std::vector<Edge>{{BTN_TR2, 1}, {BTN_TR2, 0}}));
    // gammapad's 0x02fd identity: Z/RZ 0..1023 triggers.
    c.z = range(0, 1023);
    c.rz = range(0, 1023);
    Gate h = gateFor(c);
    EXPECT_EQ(drive(h, ABS_Z, {511, 512, 384, 383}), (std::vector<Edge>{{BTN_TL2, 1}, {BTN_TL2, 0}}));
}

TEST(TriggerKeys, AUnipolarZOnAPadWithoutRxIsItsRightStick) {
    // A DirectInput pad: right stick on ABS_Z/ABS_RZ 0..255, centred at 128.
    Caps c;
    c.z = range(0, 255);
    c.rz = range(0, 255);
    Gate g = gateFor(c);
    EXPECT_FALSE(g.config().any());
    EXPECT_EQ(drive(g, ABS_Z, {128, 255, 0}), std::vector<Edge>{});
}

TEST(TriggerKeys, BrakeAndGasWinOverZ) {
    Caps c = virtualPad();
    c.z = range(0, 255);   // even a unipolar Z
    c.rx = true;
    Gate g = gateFor(c);
    EXPECT_EQ(g.sideOf(ABS_BRAKE), 0);
    EXPECT_EQ(g.sideOf(ABS_Z), -1);
}

TEST(TriggerKeys, AnEmptyOrBrokenRangeMakesNothing) {
    Caps c;
    c.brake = range(0, 0);
    c.gas = range(10, 5);
    Gate g = gateFor(c);
    EXPECT_EQ(g.sideOf(ABS_BRAKE), -1);
    EXPECT_EQ(g.sideOf(ABS_GAS), -1);
    // No axes, no keys: a keyboard.
    EXPECT_FALSE(configFor(Caps()).any());
}

TEST(TriggerKeys, TheAnalogPullForLibretro) {
    Gate g = gateFor(virtualPad());
    int side = -1;
    int16_t pull = -1;
    EXPECT_TRUE(g.analog(ABS_BRAKE, 0, &side, &pull));
    EXPECT_EQ(side, 0);
    EXPECT_EQ(pull, 0);
    EXPECT_TRUE(g.analog(ABS_BRAKE, 32767, &side, &pull));
    EXPECT_EQ(pull, 0x7fff);
    EXPECT_TRUE(g.analog(ABS_GAS, 16384, &side, &pull));
    EXPECT_EQ(side, 1);
    EXPECT_EQ(pull, 16384);
    EXPECT_TRUE(g.analog(ABS_GAS, 40000, &side, &pull));   // clamped
    EXPECT_EQ(pull, 0x7fff);
    EXPECT_FALSE(g.analog(ABS_Z, 100, &side, &pull));      // the right stick
    EXPECT_FALSE(g.analog(ABS_X, 100, &side, &pull));
    Caps c;
    c.rz = range(0, 255);
    c.ry = true;
    Gate h = gateFor(c);
    EXPECT_TRUE(h.analog(ABS_RZ, 255, &side, &pull));
    EXPECT_EQ(side, 1);
    EXPECT_EQ(pull, 0x7fff);
    EXPECT_TRUE(h.analog(ABS_RZ, -5, &side, &pull));
    EXPECT_EQ(pull, 0);
}

TEST(TriggerKeys, TheKeyKeepsTheAxisEventsTime) {
    Gate g = gateFor(virtualPad());
    input_event ev = absEv(ABS_GAS, 30000);
    ev.time.tv_sec = 12;
    ev.time.tv_usec = 345;
    ASSERT_TRUE(g.feed(ev));
    input_event k;
    ASSERT_TRUE(g.pop(&k));
    EXPECT_EQ(k.time.tv_sec, 12);
    EXPECT_EQ(k.time.tv_usec, 345);
    EXPECT_FALSE(g.pop(&k));
}

TEST(TriggerKeys, ForgetStartsOver) {
    Gate g = gateFor(virtualPad());
    drive(g, ABS_BRAKE, {32767});
    EXPECT_TRUE(g.down(0));
    g.forget();
    EXPECT_FALSE(g.probed());
    EXPECT_FALSE(g.down(0));
    EXPECT_EQ(g.sideOf(ABS_BRAKE), -1);
    // forget(fd) clears that fd's gate.
    gateOf(7).configure(configFor(virtualPad()));
    EXPECT_TRUE(gateOf(7).probed());
    forget(7);
    EXPECT_FALSE(gateOf(7).probed());
}

TEST(TriggerKeys, ReadEventPutsTheKeyRightAfterTheAxisAndBeforeTheSyn) {
    int p[2];
    ASSERT_EQ(pipe(p), 0);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    Gate g = gateFor(virtualPad());
    const input_event frame[] = {absEv(ABS_X, 100), absEv(ABS_GAS, 20000), syn(), absEv(ABS_GAS, 0), syn()};
    ASSERT_EQ(write(p[1], frame, sizeof(frame)), (ssize_t)sizeof(frame));
    std::vector<Edge> got;   // (type << 16 | code, value)
    input_event ev;
    while (readEvent(p[0], g, &ev)) got.push_back({ev.type << 16 | ev.code, ev.value});
    const std::vector<Edge> want = {
        {EV_ABS << 16 | ABS_X, 100}, {EV_ABS << 16 | ABS_GAS, 20000}, {EV_KEY << 16 | BTN_TR2, 1},
        {EV_SYN << 16 | SYN_REPORT, 0}, {EV_ABS << 16 | ABS_GAS, 0}, {EV_KEY << 16 | BTN_TR2, 0},
        {EV_SYN << 16 | SYN_REPORT, 0}};
    EXPECT_EQ(got, want);
    close(p[0]);
    close(p[1]);
}

TEST(TriggerKeys, ADeviceIsProbedOnlyOnItsFirstTriggerLikeAxis) {
    // A pipe answers no ioctl: as a device with no trigger axis, it passes everything through.
    int p[2];
    ASSERT_EQ(pipe(p), 0);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    forget(p[0]);
    const input_event stick[] = {absEv(ABS_X, 5), syn()};
    ASSERT_EQ(write(p[1], stick, sizeof(stick)), (ssize_t)sizeof(stick));
    input_event ev;
    int n = 0;
    while (readEvent(p[0], &ev)) n++;
    EXPECT_EQ(n, 2);
    EXPECT_FALSE(gateOf(p[0]).probed());
    const input_event trig[] = {absEv(ABS_BRAKE, 32767), syn()};
    ASSERT_EQ(write(p[1], trig, sizeof(trig)), (ssize_t)sizeof(trig));
    n = 0;
    while (readEvent(p[0], &ev)) {
        EXPECT_NE(ev.type, EV_KEY);
        n++;
    }
    EXPECT_EQ(n, 2);
    EXPECT_TRUE(gateOf(p[0]).probed());
    EXPECT_FALSE(gateOf(p[0]).config().any());
    EXPECT_FALSE(readEvent(-1, &ev));
    close(p[0]);
    close(p[1]);
}

TEST(TriggerKeys, ThePolicyKeysAreNotButtons) {
    input_event ev = {};
    ev.type = EV_KEY;
    ev.code = KEY_MACRO1;
    EXPECT_TRUE(isPolicyKey(ev));
    ev.code = KEY_MACRO2;
    EXPECT_TRUE(isPolicyKey(ev));
    EXPECT_EQ(KEY_MACRO1, 0x290);   // gammapad TriggerGate.h kTriggerKeyL / kTriggerKeyR
    EXPECT_EQ(KEY_MACRO2, 0x291);
    ev.code = BTN_TL2;
    EXPECT_FALSE(isPolicyKey(ev));
    ev.type = EV_ABS;
    ev.code = KEY_MACRO1;
    EXPECT_FALSE(isPolicyKey(ev));
}

// Review finding: a drain (overlay raise, pop-up, sleep or wake, splash) reads the pad raw and throws
// its events away. Its trigger release must not leave the gate "held": the next pull, even one whose
// first sample is already past half, is exactly one press.
TEST(TriggerKeys, AReleaseThrownAwayByADrainIsNotStillHeld) {
    const int fd = 41;
    gateOf(fd).configure(configFor(virtualPad()));
    EXPECT_EQ(drive(gateOf(fd), ABS_GAS, {20000}), (std::vector<Edge>{{BTN_TR2, 1}}));
    observe(fd, absEv(ABS_GAS, 5000));   // let go during the drain
    observe(fd, absEv(ABS_GAS, 0));
    EXPECT_FALSE(gateOf(fd).down(1));
    input_event k;
    EXPECT_FALSE(gateOf(fd).pop(&k));    // a drain makes no key
    EXPECT_EQ(drive(gateOf(fd), ABS_GAS, {20000, 32767}), (std::vector<Edge>{{BTN_TR2, 1}}));
    forget(fd);
}

// A pull thrown away by a drain is held without a press (as a key held from before): moving it further
// presses nothing; letting go sends the release only.
TEST(TriggerKeys, APullThrownAwayByADrainIsNotAPressLater) {
    const int fd = 42;
    gateOf(fd).configure(configFor(virtualPad()));
    observe(fd, absEv(ABS_BRAKE, 30000));
    EXPECT_TRUE(gateOf(fd).down(0));
    EXPECT_EQ(drive(gateOf(fd), ABS_BRAKE, {31000, 16384, 12288}), std::vector<Edge>{});
    EXPECT_EQ(drive(gateOf(fd), ABS_BRAKE, {12287}), (std::vector<Edge>{{BTN_TL2, 0}}));
    forget(fd);
}

TEST(TriggerKeys, ObserveTouchesOnlyTriggerAxesAndKeepsWaitingKeys) {
    const int fd = 43;
    gateOf(fd).configure(configFor(virtualPad()));
    ASSERT_TRUE(gateOf(fd).feed(absEv(ABS_GAS, 20000)));   // queued, not read yet
    observe(fd, absEv(ABS_X, 0));
    input_event key = {};
    key.type = EV_KEY;
    key.code = BTN_TR2;
    observe(fd, key);
    observe(fd, syn());
    observe(-1, absEv(ABS_GAS, 0));                          // no fd: nothing
    EXPECT_TRUE(gateOf(fd).down(1));
    input_event k;
    ASSERT_TRUE(gateOf(fd).pop(&k));
    EXPECT_EQ(k.code, BTN_TR2);
    EXPECT_EQ(k.value, 1);
    EXPECT_FALSE(gateOf(fd).pop(&k));
    forget(fd);
}

// After SYN_DROPPED the state is read from the device, with the same hysteresis and no key made.
TEST(TriggerKeys, ResyncReadsTheTriggerAgainWithTheSamePoints) {
    Gate g = gateFor(virtualPad());
    drive(g, ABS_GAS, {20000});
    g.resyncSide(1, true, 13000);   // still above the release point: held
    EXPECT_TRUE(g.down(1));
    g.resyncSide(1, true, 12287);   // let go in what was dropped
    EXPECT_FALSE(g.down(1));
    g.resyncSide(1, true, 16383);   // under half: not held
    EXPECT_FALSE(g.down(1));
    g.resyncSide(1, true, 16384);   // pulled in what was dropped: held, no press
    EXPECT_TRUE(g.down(1));
    input_event k;
    EXPECT_FALSE(g.pop(&k));
    g.resyncSide(1, false, 32767);  // unreadable: let go
    EXPECT_FALSE(g.down(1));
    ASSERT_TRUE(g.feed(absEv(ABS_BRAKE, 32767)));
    g.dropQueued();
    EXPECT_FALSE(g.pop(&k));
    EXPECT_TRUE(g.down(0));
    // A side that makes no press (the pad sends its key) is left alone.
    Caps c = virtualPad();
    c.keyL = true;
    Gate h = gateFor(c);
    h.resyncSide(0, true, 32767);
    EXPECT_FALSE(h.down(0));
}

TEST(TriggerKeys, ResyncOnADeviceThatCannotBeReadLetsGo) {
    int p[2];
    ASSERT_EQ(pipe(p), 0);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    forget(p[0]);
    resync(p[0]);                   // not probed: nothing to do
    EXPECT_FALSE(gateOf(p[0]).probed());
    gateOf(p[0]).configure(configFor(virtualPad()));
    drive(gateOf(p[0]), ABS_GAS, {32767});
    ASSERT_TRUE(gateOf(p[0]).feed(absEv(ABS_BRAKE, 32767)));   // a key still waiting
    resync(p[0]);                   // a pipe answers no EVIOCGABS
    EXPECT_FALSE(gateOf(p[0]).down(0));
    EXPECT_FALSE(gateOf(p[0]).down(1));
    input_event k;
    EXPECT_FALSE(gateOf(p[0]).pop(&k));
    EXPECT_EQ(drive(gateOf(p[0]), ABS_GAS, {20000}), (std::vector<Edge>{{BTN_TR2, 1}}));
    resync(-1);
    forget(p[0]);
    close(p[0]);
    close(p[1]);
}
