/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// nano-rescue's controller input (PLAN.md section 4.6): evdev events to the CPU Quick Menu's keys,
// and the function button's hold. Pure (no Android code, the clock passed in), so the host tests run
// it. Face buttons arrive already named by their print (nanoabxy::unswap on the device), so BTN_A is
// the A button whatever the pad's layout or ABXY Swap.
//
//   - Keys act on press (value 1). Auto-repeat (value 2) moves the cursor too, not A or B.
//   - The D-pad as buttons (BTN_DPAD_*), as a hat (ABS_HAT0X/Y: a key on leaving the centre, none on
//     returning), the left stick past half way (ABS_X/Y, with the device's range), and a keyboard's
//     arrows, Enter and Escape.
//   - The function button: Key::Function when it is let go (as everywhere: a button that starts
//     chords acts on its release), and its hold timed for NanoGpuStall's functionHeldMs (2 s with
//     system_server stuck opens the menu with no summon at all, D5). On the release, not the press:
//     PhoneWindowManager decides at the press whether the release raises the Quick Menu, and the
//     CPU Quick Menu is still up then (rescue_active), so the press that closes it raises nothing.
#pragma once

#include <stdint.h>

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <set>

#include "NanoConfirm.h"

namespace android {
namespace nanorescueinput {

// linux/input-event-codes.h values, here so the host tests need no kernel headers.
constexpr int kEvSyn = 0x00, kEvKey = 0x01, kEvAbs = 0x03;
constexpr int kSynDropped = 3;
constexpr int kKeyEsc = 1, kKeyEnter = 28, kKeyUp = 103, kKeyLeft = 105, kKeyRight = 106, kKeyDown = 108;
constexpr int kKeyBack = 158, kKeySelect = 0x161;
constexpr int kBtnA = 0x130, kBtnB = 0x131;
constexpr int kBtnDpadUp = 0x220, kBtnDpadDown = 0x221, kBtnDpadLeft = 0x222, kBtnDpadRight = 0x223;
constexpr int kAbsX = 0x00, kAbsY = 0x01, kAbsHat0X = 0x10, kAbsHat0Y = 0x11;

struct AxisRange {
    int min = -32768, max = 32767;
};

class Decoder {
public:
    // isFunction: the device's function button (NanoDeviceKeys). isBack: its Back key, which acts as
    // B in the menu. backHolds: Back doubles as the function button (a device with none), so a held
    // Back is timed as that button's hold; it still acts as B, at the press.
    Decoder(std::function<bool(int)> isFunction, std::function<bool(int)> isBack, bool backHolds = false)
        : mIsFunction(std::move(isFunction)), mIsBack(std::move(isBack)), mBackHolds(backHolds) {}

    // The stick's range on device fd (EVIOCGABS), for the half-way threshold.
    void setRange(int fd, int axis, AxisRange r) { mRanges[{fd, axis}] = r; }
    // fd closed: its stick and hat state goes (a new device may reuse the number).
    void forget(int fd) {
        for (auto it = mAxisDir.begin(); it != mAxisDir.end();) {
            if (it->first.first == fd) it = mAxisDir.erase(it);
            else ++it;
        }
        for (auto it = mRanges.begin(); it != mRanges.end();) {
            if (it->first.first == fd) it = mRanges.erase(it);
            else ++it;
        }
        mGuests.erase(fd);
        if (mFunctionFd == fd) {
            mFunctionFd = -1;
            mFunctionDownMs = -1;
        }
    }
    // fd is another player's controller (NanoFirstPad.h): it moves in the menu, but its function button is
    // nothing and its Back is B alone. A hold it began as player 1's still ends with its release.
    void setGuest(int fd, bool guest) {
        if (guest) mGuests.insert(fd);
        else mGuests.erase(fd);
    }

    // One event from fd at nowMs: the menu key it is, if any.
    std::optional<nanoconfirm::Key> feed(int fd, int type, int code, int value, int64_t nowMs) {
        using nanoconfirm::Key;
        if (type == kEvSyn && code == kSynDropped) {
            // The device's buffer overflowed (the loop was busy in a call): its releases may be lost,
            // so a hold or a stick direction from it can no longer be trusted. Forgotten; a button
            // still down then counts from its next press.
            if (mFunctionFd == fd) clearHold();
            for (auto it = mAxisDir.begin(); it != mAxisDir.end();) {
                if (it->first.first == fd) it = mAxisDir.erase(it);
                else ++it;
            }
            return std::nullopt;
        }
        if (type == kEvKey) {
            const bool guest = mGuests.count(fd) != 0 && mFunctionFd != fd;
            if (mIsFunction && mIsFunction(code)) {
                if (guest) return std::nullopt;
                if (value == 1) {
                    if (mFunctionDownMs < 0) mFunctionDownMs = nowMs;
                    mFunctionFd = fd;
                    return std::nullopt;
                }
                if (value == 0) {
                    const bool wasDown = mFunctionDownMs >= 0;
                    mReleasedPressMs = mFunctionDownMs;
                    mFunctionDownMs = -1;
                    mFunctionFd = -1;
                    if (wasDown) return Key::Function;
                }
                return std::nullopt;
            }
            if (mBackHolds && !guest && mIsBack && mIsBack(code)) {
                if (value == 1) {
                    if (mFunctionDownMs < 0) mFunctionDownMs = nowMs;
                    mFunctionFd = fd;
                } else if (value == 0) {
                    clearHold();
                }
            }
            if (value == 0) return std::nullopt;
            const bool repeat = value == 2;
            switch (code) {
                case kBtnDpadUp: case kKeyUp: return Key::Up;
                case kBtnDpadDown: case kKeyDown: return Key::Down;
                case kBtnDpadLeft: case kKeyLeft: return Key::Left;
                case kBtnDpadRight: case kKeyRight: return Key::Right;
                default: break;
            }
            if (repeat) return std::nullopt;
            if (code == kBtnA || code == kKeyEnter || code == kKeySelect) return Key::A;
            if (code == kBtnB || code == kKeyEsc || (mIsBack && mIsBack(code))) return Key::B;
            return std::nullopt;
        }
        if (type == kEvAbs) {
            const bool hat = code == kAbsHat0X || code == kAbsHat0Y;
            const bool stick = code == kAbsX || code == kAbsY;
            if (!hat && !stick) return std::nullopt;
            int dir = 0;   // -1, 0, +1
            if (hat) {
                dir = value < 0 ? -1 : value > 0 ? 1 : 0;
            } else {
                AxisRange r;
                auto it = mRanges.find({fd, code});
                if (it != mRanges.end()) r = it->second;
                const int64_t mid = ((int64_t)r.min + r.max) / 2;
                const int64_t half = ((int64_t)r.max - r.min) / 4;   // half way from the centre to an end
                if (half <= 0) return std::nullopt;
                // Leaving needs half way; coming back needs under a quarter (no chatter at the edge).
                int& cur = mAxisDir[{fd, code}];
                const int64_t off = (int64_t)value - mid;
                if (off > half) dir = 1;
                else if (off < -half) dir = -1;
                else if (off > half / 2 || off < -half / 2) dir = cur;
                else dir = 0;
            }
            int& cur = mAxisDir[{fd, code}];
            const int prev = cur;
            cur = dir;
            if (dir == 0 || dir == prev) return std::nullopt;
            const bool x = code == kAbsHat0X || code == kAbsX;
            if (x) return dir < 0 ? Key::Left : Key::Right;
            return dir < 0 ? Key::Up : Key::Down;
        }
        return std::nullopt;
    }

    bool functionHeld() const { return mFunctionDownMs >= 0; }
    // For the Key::Function feed just returned: when that press began (-1: not known).
    int64_t releasedPressMs() const { return mReleasedPressMs; }
    int64_t functionHeldMs(int64_t nowMs) const { return mFunctionDownMs < 0 ? 0 : nowMs - mFunctionDownMs; }
    // The hold was lost track of (the device slept, events were dropped): no hold.
    void clearHold() {
        mFunctionDownMs = -1;
        mFunctionFd = -1;
    }

private:
    std::function<bool(int)> mIsFunction, mIsBack;
    bool mBackHolds = false;
    std::map<std::pair<int, int>, AxisRange> mRanges;
    std::map<std::pair<int, int>, int> mAxisDir;
    int64_t mFunctionDownMs = -1;
    int64_t mReleasedPressMs = -1;
    int mFunctionFd = -1;
    std::set<int> mGuests;
};

// Whether key, read from an event stamped evMs, is for a menu opened at openedMs. Nothing from before
// it opened (read late, in the same pass as the summon). And not the function button's release of a
// press made before it opened (pressMs: Decoder::releasedPressMs): the 2 s hold opens the menu with
// the button still down (D5), and its release, which means Resume in the menu, would close it at once.
inline bool forMenu(nanoconfirm::Key key, int64_t evMs, int64_t pressMs, int64_t openedMs) {
    if (evMs < openedMs) return false;
    return key != nanoconfirm::Key::Function || pressMs < 0 || pressMs >= openedMs;
}

// One event from fd, read at nowMs and stamped evMs, through the decoder and forMenu: the key for the
// menu (shown, opened at openedMs), if any. The one composition both rescues' loops use (Android's
// nano_rescue over evdev, Linux's thimsy-rescue over padd's tap); the decoder sees every event, a key
// or not, so its hold and stick state follow the device whether or not the menu is up. A press is timed
// by its stamp, not its read: one made while the menu was opening (Core::open waits for the game's
// suspend) is read after it, and its release must not close the menu. Never later than nowMs, for an
// event that came between the loop's look at the clock and the read.
inline std::optional<nanoconfirm::Key> menuKey(Decoder& d, int fd, int type, int code, int value,
                                               int64_t nowMs, int64_t evMs, bool shown, int64_t openedMs) {
    const std::optional<nanoconfirm::Key> key = d.feed(fd, type, code, value, std::min(nowMs, evMs));
    if (!key || !shown) return std::nullopt;
    const int64_t pressMs = *key == nanoconfirm::Key::Function ? d.releasedPressMs() : -1;
    if (!forMenu(*key, evMs, pressMs, openedMs)) return std::nullopt;
    return key;
}

// Whether a summon (show_overlay 0 -> 1) came while the function button was held: system_server
// answered the press, so the hold is its own (Quick Menu on release, Home after 3 s), not D5's.
class HoldWatch {
public:
    void update(bool held, bool showOverlay) {
        if (!held) {
            mHeld = false;
            mSummoned = false;
            return;
        }
        if (!mHeld) {
            mHeld = true;
            mSummoned = false;
            mShowAtPress = showOverlay;
        } else if (showOverlay && !mShowAtPress) {
            mSummoned = true;
        }
        if (!showOverlay) mShowAtPress = false;
    }
    bool summonDuringHold() const { return mSummoned; }

private:
    bool mHeld = false, mSummoned = false, mShowAtPress = false;
};

}  // namespace nanorescueinput
}  // namespace android
