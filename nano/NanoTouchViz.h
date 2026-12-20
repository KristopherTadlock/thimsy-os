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

}  // namespace nanotouchviz
}  // namespace android
