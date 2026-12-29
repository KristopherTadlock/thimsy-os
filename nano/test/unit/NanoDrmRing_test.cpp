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

// The home's ring of screen buffers when the first picture is shown before the ring is made.
#include <gtest/gtest.h>

#include <vector>

#include "NanoDrmRing.h"

using android::drmring::allocRest;
using android::drmring::start;

namespace {

constexpr int kDepth = 5;   // AHB_RING_DEPTH

// A play of the home's loop (NanoMenuRender.cpp's ring step, drmFlipRingSlot's one flip delay of the second
// screen). Fails when a slot is drawn that either screen still shows.
struct Play {
    int render, present, primed;
    int main, second;          // the slots on the screens, -1: none
    int held = -1;             // the second screen's next slot
    std::vector<int> shown;

    Play(bool slot0Shown, int heldSlot)
        : render(start(slot0Shown).render), present(start(slot0Shown).present), primed(start(slot0Shown).primed),
          main(slot0Shown ? 0 : -1), second(slot0Shown ? 0 : -1), held(heldSlot) {}

    void frame() {
        EXPECT_NE(render, main) << "after " << shown.size() << " flips";
        EXPECT_NE(render, second) << "after " << shown.size() << " flips";
        render = (render + 1) % kDepth;
        if (primed < 2) {
            primed++;
            return;
        }
        second = held >= 0 ? held : present;
        held = main = present;
        shown.push_back(present);
        present = (present + 1) % kDepth;
    }
};

struct Slot {
    int ahb = 0;
    unsigned drmFbId = 0;
};

struct Rings {
    Slot prim[kDepth], sec[kDepth];
    int made = 0, freed = 0;
    int failAt = -1, copyAt = -1;   // the allocation that fails, the one that gets no framebuffer

    explicit Rings(unsigned fb) { prim[0] = sec[0] = Slot{1, fb}; }
    bool finish(bool two) {
        return allocRest(
                prim, two ? sec : nullptr, 1, kDepth,
                [&](Slot* t, bool primary, int i) {
                    EXPECT_EQ(t, primary ? &prim[i] : &sec[i]);
                    if (made == failAt) return false;
                    *t = Slot{1, made == copyAt ? 0 : prim[0].drmFbId};
                    made++;
                    return true;
                },
                [&](Slot& t) {
                    if (t.ahb) freed++;
                    t = Slot{};
                });
    }
    int left() const {
        int n = 0;
        for (int i = 0; i < kDepth; i++) n += prim[i].ahb + sec[i].ahb;
        return n;
    }
};

}  // namespace

TEST(NanoDrmRing, WithoutAFirstPictureTheRingStartsAsBefore) {
    Play p(false, -1);
    for (int i = 0; i < 4; i++) p.frame();
    EXPECT_EQ(p.shown, (std::vector<int>{0, 1}));   // the third turn shows the first picture
    for (int i = 0; i < 60; i++) p.frame();
}

TEST(NanoDrmRing, AfterTheFirstPictureNoSlotIsDrawnWhileAScreenShowsIt) {
    for (int held : {-1, 0}) {   // the second screen's flip delay, begun by the first picture's flip or not
        Play p(true, held);
        for (int i = 0; i < 4; i++) p.frame();
        EXPECT_EQ(p.shown, (std::vector<int>{1, 2}));   // slot 0 is not shown twice
        for (int i = 0; i < 60; i++) p.frame();
        for (size_t i = 0; i < p.shown.size(); i++) EXPECT_EQ(p.shown[i], (int)(i + 1) % kDepth);
    }
}

TEST(NanoDrmRing, TheOtherSlotsAreMadeForOneScreenAndForTwo) {
    Rings one(7);
    EXPECT_TRUE(one.finish(false));
    EXPECT_EQ(one.made, kDepth - 1);
    Rings two(7);
    EXPECT_TRUE(two.finish(true));
    EXPECT_EQ(two.made, 2 * (kDepth - 1));
    EXPECT_EQ(two.freed, 0);
    EXPECT_EQ(two.left(), 2 * kDepth);
}

TEST(NanoDrmRing, OneThatFailsFreesTheOthersAndLeavesTheFirst) {
    for (int at = 0; at < 2 * (kDepth - 1); at++) {
        Rings r(7);
        r.failAt = at;
        EXPECT_FALSE(r.finish(true)) << at;
        EXPECT_EQ(r.freed, at);
        EXPECT_EQ(r.left(), 2) << at;   // slot 0 of each screen
        EXPECT_EQ(r.prim[0].ahb, 1);
    }
}

// The picture is drawn upside down for a slot the display reads itself: one that must be copied instead
// cannot join it. Where every slot is copied they all may.
TEST(NanoDrmRing, ASlotShownAnotherWayThanTheFirstCountsAsFailed) {
    for (int at : {0, 3, 7}) {
        Rings r(7);
        r.copyAt = at;
        EXPECT_FALSE(r.finish(true)) << at;
        EXPECT_EQ(r.left(), 2) << at;
    }
    Rings copied(0);
    EXPECT_TRUE(copied.finish(true));
}
