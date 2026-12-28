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

// Show Touches and Pointer Location (parity-13; FEATURE-GAPS S-21): the pure
// model both draw from. On Android the framework's input pointer controller
// draws them above every window; on Linux Nano draws them (platform/seams/
// TouchViz.h), at the home, in its menus and over a running game. Positions are
// panel pixels, after the existing touch mounting. No GL, so the unit test
// (test/unit/NanoTouchViz_test.cpp) links it alone.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace android {
namespace nanotouchviz {

constexpr int kMaxSlots = 10;
constexpr size_t kTrailMax = 64;        // Pointer Location points kept per slot
constexpr int64_t kFadeMs = 250;        // Show Touches fade after lift
constexpr int64_t kVelocityWindowMs = 100;

struct Point {
    float x = 0, y = 0;
    int64_t ms = 0;
};

struct Contact {
    bool seen = false;      // a touch has landed in this slot
    bool down = false;
    float x = 0, y = 0;     // last position, panel pixels
    float pressure = 0;     // 0..1 as reported (1 when the panel reports none)
    float size = 0;         // 0..1 as reported
    int64_t downMs = 0;
    int64_t upMs = 0;
    std::vector<Point> trail;   // Pointer Location: kept after lift until the next down
};

class Model {
 public:
    void down(int slot, float x, float y, int64_t ms, float pressure = 1.0f, float size = 0.0f) {
        Contact* c = slotAt(slot);
        if (!c) return;
        c->seen = true;
        c->down = true;
        c->x = x; c->y = y;
        c->pressure = pressure; c->size = size;
        c->downMs = ms;
        c->trail.clear();   // a new touch replaces the kept trail, as Android's does
        c->trail.push_back({x, y, ms});
    }

    void move(int slot, float x, float y, int64_t ms, float pressure = 1.0f, float size = 0.0f) {
        Contact* c = slotAt(slot);
        if (!c || !c->down) return;
        c->x = x; c->y = y;
        c->pressure = pressure; c->size = size;
        c->trail.push_back({x, y, ms});
        if (c->trail.size() > kTrailMax) c->trail.erase(c->trail.begin());
    }

    void up(int slot, int64_t ms) {
        Contact* c = slotAt(slot);
        if (!c || !c->down) return;
        c->down = false;
        c->upMs = ms;   // the trail stays until the next touch-down
    }

    void clear() { for (auto& c : mContacts) c = Contact{}; }

    const Contact& contact(int slot) const {
        static const Contact kNone;
        return (slot >= 0 && slot < kMaxSlots) ? mContacts[slot] : kNone;
    }

    int downCount() const {
        int n = 0;
        for (const auto& c : mContacts) n += c.down ? 1 : 0;
        return n;
    }
    int seenCount() const {
        int n = 0;
        for (const auto& c : mContacts) n += c.seen ? 1 : 0;
        return n;
    }

    // Show Touches opacity for a contact: 0.6 while down, fading over kFadeMs
    // after lift, 0 otherwise.
    float showAlpha(int slot, int64_t ms) const {
        const Contact& c = contact(slot);
        if (!c.seen) return 0.0f;
        if (c.down) return 0.6f;
        const int64_t since = ms - c.upMs;
        if (since < 0 || since >= kFadeMs) return 0.0f;
        return 0.6f * (1.0f - (float)since / (float)kFadeMs);
    }

    // Whether the parked overlay's layer must be shown over a game: Pointer
    // Location's bar stays for as long as the setting is on (as Android's);
    // Show Touches only while a contact is down or fading.
    bool layerShown(bool showTouches, bool pointerLocation, int64_t ms) const {
        if (pointerLocation) return true;
        if (!showTouches) return false;
        for (int i = 0; i < kMaxSlots; i++) if (showAlpha(i, ms) > 0.0f) return true;
        return false;
    }

    // Show Touches is still changing with nothing new from the panel: a lifted contact's disc
    // fading, so the parked overlay draws again within a frame rather than at its 250 ms wait.
    bool fading(bool showTouches, int64_t ms) const {
        if (!showTouches) return false;
        for (const auto& c : mContacts) {
            if (!c.seen || c.down) continue;
            const int64_t since = ms - c.upMs;
            if (since >= 0 && since < kFadeMs) return true;
        }
        return false;
    }

    // Velocity in panel pixels per second, from the last kVelocityWindowMs of
    // trail points (Android's Xv/Yv).
    void velocity(int slot, float& vx, float& vy) const {
        vx = vy = 0.0f;
        const Contact& c = contact(slot);
        if (c.trail.size() < 2) return;
        const Point& last = c.trail.back();
        const Point* first = &c.trail.front();
        for (const auto& p : c.trail) {
            if (last.ms - p.ms <= kVelocityWindowMs) { first = &p; break; }
        }
        const int64_t dt = last.ms - first->ms;
        if (dt <= 0) return;
        vx = (last.x - first->x) * 1000.0f / (float)dt;
        vy = (last.y - first->y) * 1000.0f / (float)dt;
    }

    // Pointer Location's top bar, as Android formats it: the contact count and,
    // per seen contact, X, Y, Xv, Yv, Prs and Size.
    std::string barText() const {
        char buf[512];
        int n = snprintf(buf, sizeof(buf), "P: %d / %d", downCount(), seenCount());
        std::string out(buf, n > 0 ? (size_t)std::min(n, (int)sizeof(buf) - 1) : 0);
        for (int i = 0; i < kMaxSlots; i++) {
            const Contact& c = mContacts[i];
            if (!c.seen) continue;
            float vx, vy;
            velocity(i, vx, vy);
            n = snprintf(buf, sizeof(buf),
                         "  X: %.1f  Y: %.1f  Xv: %.3f  Yv: %.3f  Prs: %.2f  Size: %.2f",
                         c.x, c.y, vx, vy, c.pressure, c.size);
            if (n > 0) out.append(buf, (size_t)std::min(n, (int)sizeof(buf) - 1));
        }
        return out;
    }

 private:
    Contact* slotAt(int slot) {
        return (slot >= 0 && slot < kMaxSlots) ? &mContacts[slot] : nullptr;
    }
    Contact mContacts[kMaxSlots];
};

// The evdev codes EvdevBatch reads (linux/input-event-codes.h; NanoMenuRender.cpp checks them
// against the kernel's header), here so the model and its test need no kernel header.
constexpr int kEvSyn = 0x00, kEvKey = 0x01, kEvAbs = 0x03;
constexpr int kSynReport = 0, kSynDropped = 3;
constexpr int kBtnTouch = 0x14a;
constexpr int kAbsMtSlot = 0x2f, kAbsMtTouchMajor = 0x30, kAbsMtPositionX = 0x35,
              kAbsMtPositionY = 0x36, kAbsMtTrackingId = 0x39, kAbsMtPressure = 0x3a;

// One touchscreen's evdev events into the Model, a report at a time, as Android's InputReader
// takes them: the events of a report (up to its SYN_REPORT) are gathered per slot, and only the
// report as a whole moves a contact. So a new contact whose X comes before its Y lands once, at
// (x, y), never at (x, the slot's old y); a diagonal move is one trail point. A tracking id >= 0
// is a new contact even where the panel left X and Y out (MT-B sends only what changed), -1 its
// lift. After SYN_DROPPED every event up to and including the next SYN_REPORT is dropped, as the
// kernel's protocol says, and the caller reads the device's state back (resync()). Positions are
// raw: map(rawX, rawY, x, y) turns them into panel pixels (NanoMenu::touchMapRaw) and may refuse
// one (no range yet), which leaves that contact out. A panel without slots has one contact, down
// while BTN_TOUCH is.
class EvdevBatch {
 public:
    // The panel's ABS_MT_PRESSURE and ABS_MT_TOUCH_MAJOR maxima (EVIOCGABS); 0 when it reports
    // none, where Prs reads 1.00 and Size 0.00, as Android shows them for such a panel.
    void setRanges(int pressureMax, int majorMax) {
        mPressureMax = pressureMax;
        mMajorMax = majorMax;
    }
    void setSlotted(bool slotted) { mSlotted = slotted; }

    // One event. True at the SYN_REPORT whose report changed the model.
    template <typename Map>
    bool feed(Model& m, int type, int code, int value, int64_t ms, Map&& map) {
        if (mDropping) {
            if (type == kEvSyn && code == kSynReport) {
                mDropping = false;
                mResync = true;
            }
            return false;
        }
        if (type == kEvSyn) {
            if (code == kSynDropped) {
                for (int i = 0; i < kMaxSlots; i++) { mPend[i] = mDone[i]; mNewId[i] = false; }
                mBtn = mBtnDone;
                mDropping = true;
                return false;
            }
            return code == kSynReport ? apply(m, ms, map) : false;
        }
        if (type == kEvKey) {
            if (code == kBtnTouch) mBtn = value != 0;
            return false;
        }
        if (type != kEvAbs) return false;
        if (code == kAbsMtSlot) {
            mSlot = value;
            return false;
        }
        const int slot = mSlotted ? mSlot : 0;
        if (slot < 0 || slot >= kMaxSlots) return false;
        Slot& s = mPend[slot];
        switch (code) {
            case kAbsMtTrackingId:
                // The id the slot already has is the same contact: resync() read it from the device
                // before the event that brought it was read.
                if (value >= 0 && value != s.id) mNewId[slot] = true;
                s.id = value;
                break;
            case kAbsMtPositionX: s.x = value; s.hasX = true; break;
            case kAbsMtPositionY: s.y = value; s.hasY = true; break;
            case kAbsMtPressure: s.pressure = value; break;
            case kAbsMtTouchMajor: s.major = value; break;
            default: break;
        }
        return false;
    }

    // A drop was read to its end: the caller reads the device (EVIOCGMTSLOTS) and calls resync().
    bool needsResync() const { return mResync || mDropping; }

    // The device's state after a drop, a drain or when the reader starts: its slot selector, BTN_TOUCH, and
    // per slot (n of them) the tracking id and raw position. Applied as one report.
    template <typename Map>
    bool resync(Model& m, int slot, bool btn, const int* ids, const int* xs, const int* ys, int n,
                int64_t ms, Map&& map) {
        mDropping = false;
        mResync = false;
        mSlot = slot;
        mBtn = btn;
        for (int i = 0; i < kMaxSlots; i++) {
            Slot& s = mPend[i];
            const int id = i < n ? ids[i] : -1;
            if (id >= 0 && id != mDone[i].id) mNewId[i] = true;
            s.id = id;
            if (i < n) {   // a lifted slot's too: the next contact sends only what differs from them
                s.x = xs[i]; s.y = ys[i];
                s.hasX = s.hasY = true;
            }
        }
        return apply(m, ms, map);
    }

    // Lifts every contact this panel put down (its device went, or the drawing stopped) and
    // forgets the panel's state. True when the model changed.
    bool reset(Model& m, int64_t ms) {
        bool changed = false;
        for (int i = 0; i < kMaxSlots; i++) {
            if (mDown[i]) { m.up(i, ms); changed = true; }
            mPend[i] = mDone[i] = Slot{};
            mNewId[i] = mDown[i] = false;
        }
        mSlot = 0;
        mBtn = mBtnDone = false;
        mDropping = mResync = false;
        return changed;
    }

 private:
    struct Slot {
        int id = -1;
        int x = 0, y = 0;
        bool hasX = false, hasY = false;
        int pressure = -1, major = -1;
    };

    template <typename Map>
    bool apply(Model& m, int64_t ms, Map&& map) {
        bool changed = false;
        for (int i = 0; i < kMaxSlots; i++) {
            const Slot& p = mPend[i];
            const Slot& d = mDone[i];
            const bool down = mSlotted ? p.id >= 0 : (i == 0 && mBtn);
            float x = 0, y = 0;
            const bool placed = down && p.hasX && p.hasY && map(p.x, p.y, x, y);
            // A new tracking id in a slot still down is a lift and a new contact in one report.
            if (mDown[i] && (!placed || (mSlotted && mNewId[i]))) {
                m.up(i, ms);
                mDown[i] = false;
                changed = true;
            }
            const float prs = mPressureMax > 0 && p.pressure >= 0
                    ? std::min(1.0f, (float)p.pressure / (float)mPressureMax) : 1.0f;
            const float size = mMajorMax > 0 && p.major >= 0
                    ? std::min(1.0f, (float)p.major / (float)mMajorMax) : 0.0f;
            if (placed && !mDown[i]) {
                m.down(i, x, y, ms, prs, size);
                mDown[i] = true;
                changed = true;
            } else if (placed && (p.x != d.x || p.y != d.y || p.pressure != d.pressure
                                  || p.major != d.major)) {
                m.move(i, x, y, ms, prs, size);
                changed = true;
            }
            mDone[i] = p;
            mNewId[i] = false;
        }
        mBtnDone = mBtn;
        return changed;
    }

    Slot mPend[kMaxSlots];      // the panel as this report's events so far leave it
    Slot mDone[kMaxSlots];      // as the last applied report left it
    bool mNewId[kMaxSlots] = {};   // a tracking id >= 0 came in this report
    bool mDown[kMaxSlots] = {};    // this panel holds the slot's contact down in the model
    int mSlot = 0;
    bool mSlotted = true;
    bool mBtn = false, mBtnDone = false;
    bool mDropping = false, mResync = false;
    int mPressureMax = 0, mMajorMax = 0;
};

}  // namespace nanotouchviz
}  // namespace android
