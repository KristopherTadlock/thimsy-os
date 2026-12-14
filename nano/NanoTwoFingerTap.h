// The two-finger tap over a game (nano-144's NanoTwoFingerTap in PhoneWindowManager; FEATURE-GAPS
// Q-18, PARITY PA-33; docs/linux/DECISIONS.md CU-W40-D3-7). Header only and plain C++, so Linux's
// thimsy-padd and Nano's host tests share one copy of Android's rule. Over Nano's own menus the taps
// are Nano's (NanoMenu::multiTouchFrame, its own timings); this is the one over a running game.
//
// Android watches the touchscreen beside the app (a pointer listener: the game gets every touch too)
// and raises the Quick Menu, as the function button does, when two fingers land together and lift
// together without moving: the second finger within kSecondDownMs of the first and with no third,
// no finger moving more than the slop from where it was when the second landed, and the last finger
// up within kLiftMs of the second landing. It acts only while persist.gammaos.nano.two_finger_quickmenu
// is true (off by default: a game's own two-thumb touch controls would raise it mid-game), a game is in
// front and the menu is not shown. The tests in tests/unit/test_two_finger_tap.py hold these numbers to
// the patch's Java.
#pragma once

#include <stdint.h>

#include <string>

namespace android {
namespace twofinger {

inline constexpr const char* kProp = "persist.gammaos.nano.two_finger_quickmenu";
// The second finger lands this soon after the first, or the gesture is spoilt.
constexpr int64_t kSecondDownMs = 250;
// The last finger lifts this soon after the second landed.
constexpr int64_t kLiftMs = 400;
// Android's slop: ViewConfiguration's scaled touch slop (8 dp) twice over, 16 dp: a tenth of an inch,
// 2.54 mm.
constexpr int kTouchSlopDp = 8;
constexpr int kSlopTouchSlops = 2;
constexpr double kSlopMm = kTouchSlopDp * kSlopTouchSlops * 25.4 / 160.0;
// Without the axis's resolution: Nano's own menus' rule, a 25th of the axis
// (NanoMenu::multiTouchFrame), about the same on the handhelds' panels.
constexpr int kSlopAxisFraction = 25;

// The slop on one axis, in its own units: resolution (units per mm, EVIOCGABS) when the driver gives
// one, else the axis's range over kSlopAxisFraction. At least 1.
inline double slopUnits(int32_t min, int32_t max, int32_t resolution) {
    double s = resolution > 0 ? kSlopMm * resolution : (double)(max - min) / kSlopAxisFraction;
    return s < 1.0 ? 1.0 : s;
}

// SystemProperties.getBoolean's reading of the switch: "1", "y", "yes", "on" and "true" are on.
inline bool enabled(const std::string& v) {
    return v == "1" || v == "y" || v == "yes" || v == "on" || v == "true";
}

// Whether a finished tap opens the Quick Menu: the switch on, a game in front, the menu not shown, and
// Nano's menu able to reach the game (Linux: sys.thimsy.overlay.path; Android's overlay always can).
// Android's other conditions (the screen awake, the boot over, no drastic-nano session, no rescue) have
// no Linux counterpart or are the game-in-front test there.
inline bool summons(bool switchOn, bool gameInFront, bool menuShown, bool menuReachesGame) {
    return switchOn && gameInFront && !menuShown && menuReachesGame;
}

// The gesture, fed contact by contact (MotionEvent's ACTION_DOWN, ACTION_POINTER_DOWN, ACTION_MOVE,
// ACTION_POINTER_UP, ACTION_UP and ACTION_CANCEL), times in milliseconds.
class Tap {
 public:
    Tap(double slopX, double slopY) : slopX_(slopX), slopY_(slopY) {}

    // A contact landed; `contacts`: how many are down now, it included.
    void down(int id, double x, double y, int64_t tMs, int contacts) {
        place(id, x, y);
        if (contacts <= 1) {   // ACTION_DOWN
            downAt_ = tMs;
            two_ = false;
            spoilt_ = false;
            return;
        }
        // ACTION_POINTER_DOWN: exactly the second, soon enough.
        if (two_ || contacts != 2 || tMs - downAt_ > kSecondDownMs) {
            spoilt_ = true;
            return;
        }
        two_ = true;
        twoAt_ = tMs;
        int n = 0;
        for (Contact& c : at_) {
            if (c.id < 0 || n >= 2) continue;
            start_[n] = c;
            n++;
        }
    }

    // A contact moved (ACTION_MOVE).
    void move(int id, double x, double y) {
        place(id, x, y);
        if (!two_) return;
        for (const Contact& s : start_) {
            if (s.id != id) continue;
            if (abs_(x - s.x) > slopX_ || abs_(y - s.y) > slopY_) spoilt_ = true;
        }
    }

    // A contact lifted; `remaining`: how many are still down. True when the last lift ends a tap.
    bool up(int id, int64_t tMs, int remaining) {
        for (Contact& c : at_) {
            if (c.id == id) c.id = -1;
        }
        if (remaining > 0) return false;   // ACTION_POINTER_UP
        const bool tapped = two_ && !spoilt_ && tMs - twoAt_ < kLiftMs;   // ACTION_UP
        two_ = false;
        return tapped;
    }

    // ACTION_CANCEL (the touchscreen's events were lost).
    void cancel() {
        two_ = false;
        spoilt_ = true;
        for (Contact& c : at_) c.id = -1;
    }

 private:
    struct Contact {
        int id = -1;
        double x = 0, y = 0;
    };
    static double abs_(double v) { return v < 0 ? -v : v; }
    void place(int id, double x, double y) {
        Contact* freeSlot = nullptr;
        for (Contact& c : at_) {
            if (c.id == id) {
                c.x = x;
                c.y = y;
                return;
            }
            if (c.id < 0 && !freeSlot) freeSlot = &c;
        }
        if (freeSlot) *freeSlot = Contact{id, x, y};
    }

    double slopX_, slopY_;
    int64_t downAt_ = 0, twoAt_ = 0;
    bool two_ = false, spoilt_ = false;
    Contact at_[10];     // the contacts down now, by id (as MotionEvent's pointer ids)
    Contact start_[2];   // the two, where they were when the second landed
};

}  // namespace twofinger
}  // namespace android
