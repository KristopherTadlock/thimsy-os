// The L2/R2 press made from an analog trigger (xbox_triggers_plan.md step 2). gammapad's virtual pad
// ("Xbox Wireless Controller") reports its triggers only as the axes ABS_BRAKE/ABS_GAS, as a real Xbox
// pad does, with no BTN_TL2/BTN_TR2 (persist.gammaos.gamepad.digital_triggers 0, the default). Nano's
// menus and its Quick Resume runner act on a BTN_TL2/BTN_TR2 press, so each of their
// evdev readers takes its events through readEvent here: a trigger pulled to half way gives a
// BTN_TL2/BTN_TR2 press, let go below 37.5% its release, right after the axis event and before the
// frame's SYN_REPORT. Every existing BTN_TL2/BTN_TR2 case then works unchanged.
//
// A press is made only for a side whose device has a trigger axis and NO key bit for that trigger: a
// pad that sends the key itself (the built-in pad with gammapad off, digital_triggers 1, a DualShock 4)
// never gets a second press. The trigger axis is ABS_BRAKE (left) / ABS_GAS (right); without them an
// ABS_Z/ABS_RZ that is unipolar (minimum >= 0) on a pad whose right stick is ABS_RX/ABS_RY (xpad's Xbox
// 360 pads, gammapad's 0x02fd identity). A bipolar ABS_Z/ABS_RZ is the right stick (the virtual pad's).
//
// One threshold everywhere Thimsy turns a trigger into a press (owner decision): press at 50% of the
// axis's travel, release below 37.5%. On gammapad's 0..32767 scale press >= 16384, release < 12288
// (gammapad TriggerGate.h, BrowserMode, ScreenMapMode); Android float 0.5 / 0.375; Linux padd 128 / 96
// of 255 (Merger.h). The points and the rule are NanoTriggerGate.h's, which padd compiles too; gammapad's
// own copy is pinned by a host test.
//
// No Android calls (only <linux/input.h>, ioctl and read): Android's Nano and the Linux build (nanoplat)
// can share it. Work happens only on trigger axis events, as a device opens and when the kernel dropped
// its events (no per-frame cost). Each fd is read by one thread at a time (Nano's render thread; a
// native game's render loop and fast input thread open their own fds).
#pragma once

#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cstdint>

#include "NanoTriggerGate.h"   // pressPoint, releasePoint, pressed: shared with thimsy-padd

namespace nanotrig {

constexpr float kPressFrac = 0.5f;
constexpr float kReleaseFrac = 0.375f;
// On gammapad's trigger scale (0..32767).
constexpr int kPress32767 = 16384;
constexpr int kRelease32767 = 12288;

static_assert(pressPoint(0, 32767) == kPress32767 && releasePoint(0, 32767) == kRelease32767,
              "gammapad's scale: 16384 / 12288");
static_assert(pressPoint(0, 255) == 128 && releasePoint(0, 255) == 96, "Linux padd: 128 / 96 of 255");
static_assert(pressPoint(0, 1023) == 512 && releasePoint(0, 1023) == 384, "an Xbox One pad's 0..1023");

// What a device reports, as far as the triggers go.
struct Range {
    bool present = false;
    int min = 0, max = 0;
};
struct Caps {
    bool keyL = false, keyR = false;   // BTN_TL2 / BTN_TR2 key bits
    Range brake, gas, z, rz;
    bool rx = false, ry = false;       // the right stick is elsewhere than ABS_Z/ABS_RZ
};

// One trigger: its axis (-1 none), its range and points, and whether a press is made from it.
struct Side {
    int axis = -1;
    int min = 0, max = 0;
    int press = 0, release = 0;
    bool synth = false;
};
struct Config {
    Side side[2];   // 0 left (L2), 1 right (R2)
    bool any() const { return side[0].synth || side[1].synth; }
};

inline constexpr int kKey[2] = {BTN_TL2, BTN_TR2};

inline Side sideFrom(int axis, const Range& r, bool key) {
    Side s;
    if (!r.present || r.max <= r.min) return s;
    s.axis = axis;
    s.min = r.min;
    s.max = r.max;
    s.press = pressPoint(r.min, r.max);
    s.release = releasePoint(r.min, r.max);
    s.synth = !key;
    return s;
}

// The trigger axes of a device with CAPS, and which of them make a press.
inline Config configFor(const Caps& c) {
    Config cfg;
    if (c.brake.present) cfg.side[0] = sideFrom(ABS_BRAKE, c.brake, c.keyL);
    else if (c.z.present && c.z.min >= 0 && c.rx) cfg.side[0] = sideFrom(ABS_Z, c.z, c.keyL);
    if (c.gas.present) cfg.side[1] = sideFrom(ABS_GAS, c.gas, c.keyR);
    else if (c.rz.present && c.rz.min >= 0 && c.ry) cfg.side[1] = sideFrom(ABS_RZ, c.rz, c.keyR);
    return cfg;
}

inline bool isTriggerAxisCode(int code) {
    return code == ABS_BRAKE || code == ABS_GAS || code == ABS_Z || code == ABS_RZ;
}

// The device's capabilities, read once from its fd.
inline Caps readCaps(int fd) {
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    Caps c;
    unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0) {
        c.keyL = (keys[BTN_TL2 / kBits] >> (BTN_TL2 % kBits)) & 1UL;
        c.keyR = (keys[BTN_TR2 / kBits] >> (BTN_TR2 % kBits)) & 1UL;
    }
    unsigned long absBits[(ABS_MAX + kBits) / kBits] = {};
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absBits)), absBits) < 0) return c;
    auto has = [&](int code) { return ((absBits[code / kBits] >> (code % kBits)) & 1UL) != 0; };
    auto range = [&](int code, Range* r) {
        struct input_absinfo info = {};
        if (has(code) && ioctl(fd, EVIOCGABS(code), &info) >= 0) {
            r->present = true;
            r->min = info.minimum;
            r->max = info.maximum;
        }
    };
    range(ABS_BRAKE, &c.brake);
    range(ABS_GAS, &c.gas);
    range(ABS_Z, &c.z);
    range(ABS_RZ, &c.rz);
    c.rx = has(ABS_RX);
    c.ry = has(ABS_RY);
    return c;
}

// gammapad's "Thimsy Trigger Keys" device (phys "gammapad-triggers", gammapad TriggerGate.h) sends
// KEY_MACRO1/KEY_MACRO2 at the same points, for PhoneWindowManager's L2/R2 hotkeys only. Nano's readers
// skip them, so nothing takes them as buttons (the pad's own press comes from its axis, above).
inline bool isPolicyKey(const input_event& ev) {
    return ev.type == EV_KEY && (ev.code == KEY_MACRO1 || ev.code == KEY_MACRO2);
}

// One device's triggers: the edges made so far and the key events waiting to be read.
class Gate {
public:
    // A fresh device (or one whose fd number is reused): its capabilities are read again on its next
    // trigger event or resync, and nothing is pressed.
    void forget() { *this = Gate(); }

    // Set the device's triggers directly (tests, or a caller that read the caps itself).
    void configure(const Config& cfg) {
        mCfg = cfg;
        mProbed = true;
        mDown[0] = mDown[1] = false;
        mCount = mHead = 0;
    }
    bool probed() const { return mProbed; }
    const Config& config() const { return mCfg; }
    bool down(int side) const { return mDown[side & 1]; }
    // Whether SIDE's press is made here from its axis (down() is then its state); else the pad sends the key.
    bool makesKey(int side) const { return mCfg.side[side & 1].synth; }

    // The trigger side (0 L2, 1 R2) whose axis CODE is, or -1.
    int sideOf(int code) const {
        if (!mProbed) return -1;
        for (int t = 0; t < 2; t++) if (mCfg.side[t].axis >= 0 && mCfg.side[t].axis == code) return t;
        return -1;
    }

    // An event read from the device. An axis event that crosses a press or release point of a side
    // that makes presses queues its key event (read next with pop). Returns true when it queued one.
    bool feed(const input_event& ev) {
        const int t = step(ev);
        if (t < 0) return false;
        input_event k = {};
        k.time = ev.time;
        k.type = EV_KEY;
        k.code = (uint16_t)kKey[t];
        k.value = mDown[t] ? 1 : 0;
        if (mCount < kQueue) mQueue[(mHead + mCount++) % kQueue] = k;
        return true;
    }

    // An event a drain read past the gate (its events thrown away unread): the trigger's state follows
    // it and no key is made. A trigger pulled during the drain is then held without a press, as a key
    // held from before; one let go during it is let go without a release.
    void observe(const input_event& ev) { step(ev); }

    // The device read again after events were lost (the kernel dropped its queue, SYN_DROPPED): VALUE
    // is side T's axis now, OK false when it could not be read (nothing is held then). A trigger held
    // now stays held, or is held without a press; one let go is let go without a release.
    void resyncSide(int t, bool ok, int value) {
        t &= 1;
        const Side& s = mCfg.side[t];
        if (!mProbed || !s.synth) return;
        mDown[t] = ok && pressed(mDown[t], value, s.press, s.release);
    }
    // Key events still waiting to be read are dropped (their state is the one resynced).
    void dropQueued() { mCount = mHead = 0; }

    bool pop(input_event* ev) {
        if (mCount == 0) return false;
        *ev = mQueue[mHead];
        mHead = (mHead + 1) % kQueue;
        mCount--;
        return true;
    }

    // The analog value of the trigger whose axis CODE is, as libretro's RETRO_DEVICE_INDEX_ANALOG_BUTTON
    // wants it (0..0x7fff), into *value with its side into *side. False for any other axis.
    bool analog(int code, int value, int* side, int16_t* out) const {
        const int t = sideOf(code);
        if (t < 0) return false;
        const Side& s = mCfg.side[t];
        int64_t v = (int64_t)value - s.min;
        if (v < 0) v = 0;
        const int64_t span = (int64_t)s.max - s.min;
        if (v > span) v = span;
        *side = t;
        *out = (int16_t)(span > 0 ? v * 0x7fff / span : 0);
        return true;
    }

    // Reads the caps from FD the first time a trigger-like axis comes, or its state is read.
    void probeOnce(int fd) {
        if (mProbed) return;
        configure(configFor(readCaps(fd)));
    }

private:
    // The side whose pressed state an axis event changed (press point up, release point down), or -1.
    int step(const input_event& ev) {
        if (ev.type != EV_ABS) return -1;
        const int t = sideOf(ev.code);
        if (t < 0 || !mCfg.side[t].synth) return -1;
        const Side& s = mCfg.side[t];
        const bool now = pressed(mDown[t], ev.value, s.press, s.release);
        if (now == mDown[t]) return -1;
        mDown[t] = now;
        return t;
    }

    static constexpr int kQueue = 2;   // one axis event makes at most one key event, read before the next
    Config mCfg;
    bool mProbed = false;
    bool mDown[2] = {false, false};
    input_event mQueue[kQueue] = {};
    int mHead = 0, mCount = 0;
};

// The gate of each open fd (as NanoAbxy's per-fd state).
inline Gate& gateOf(int fd) {
    static Gate sGates[1024];
    return sGates[(unsigned)fd % 1024u];
}

// A device was opened on FD (a new one, or an fd number reused): forget the old device's triggers.
inline void forget(int fd) {
    if (fd >= 0) gateOf(fd).forget();
}

// The next event of FD through gate G: a trigger key event made from the last axis event first, then
// the device's own. False when the device has nothing more to read now.
inline bool readEvent(int fd, Gate& g, input_event* ev) {
    if (g.pop(ev)) return true;
    if (read(fd, ev, sizeof(*ev)) != (ssize_t)sizeof(*ev)) return false;
    if (ev->type == EV_ABS && isTriggerAxisCode(ev->code)) {
        g.probeOnce(fd);
        g.feed(*ev);
    }
    return true;
}

inline bool readEvent(int fd, input_event* ev) {
    return fd >= 0 && readEvent(fd, gateOf(fd), ev);
}

inline void resync(int fd);

// A reader that drains FD's events raw and throws them away (an overlay raise, a pop-up, a sleep or
// wake, a splash) passes each one here, so the trigger's state stays the device's: a release thrown
// away is not still "held", and a pull thrown away is not a press when the trigger next moves. A queue
// nobody read for long (the overlay parked behind a game) has overflowed: at its SYN_DROPPED the
// triggers are read from the device, or one held since before would press as it is let go. The events
// after it are older than that reading or as old, and end at the same value. Work only on trigger axis
// events (the same as readEvent) and on a drop.
inline void observe(int fd, const input_event& ev) {
    if (fd >= 0 && ev.type == EV_SYN && ev.code == SYN_DROPPED) resync(fd);
    if (fd < 0 || ev.type != EV_ABS || !isTriggerAxisCode(ev.code)) return;
    Gate& g = gateOf(fd);
    g.probeOnce(fd);
    g.observe(ev);
}

// FD's events were lost (SYN_DROPPED, at the SYN_REPORT that ends the drop), or FD was just opened: each
// trigger's state is read from the device (EVIOCGABS), as Android's InputReader does. One held now is
// held without a press, also on a device not probed until now. A side that cannot be read is let go.
inline void resync(int fd) {
    if (fd < 0) return;
    Gate& g = gateOf(fd);
    g.probeOnce(fd);
    g.dropQueued();
    for (int t = 0; t < 2; t++) {
        const Side& s = g.config().side[t];
        if (!s.synth || s.axis < 0) continue;
        struct input_absinfo a = {};
        const bool ok = ioctl(fd, EVIOCGABS(s.axis), &a) >= 0;
        g.resyncSide(t, ok, a.value);
    }
}

}  // namespace nanotrig
