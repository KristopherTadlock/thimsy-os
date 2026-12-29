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

// The home's ring of screen buffers (NanoMenuDrm.h, AHB_RING_DEPTH) at Nano's first picture, where the
// platform asks for that (sDrmPlatformLateRing). The ring shows a picture two turns after it was drawn, so
// the first one waited two refreshes for nothing. Instead slot 0 is made alone, drawn, and shown at once as
// the single buffer is (drmFrameEnd); the other slots are made behind it, and the ring goes on at slot 1.
// Host-tested apart from any screen (test/unit/NanoDrmRing_test.cpp).
#pragma once

namespace android {
namespace drmring {

struct Start {
    int render;    // sRingRenderIdx: the slot drawn next
    int present;   // sRingPresentIdx: the slot shown next
    int primed;    // sRingPrimedCount: two pictures are drawn before one is shown
};

// Where the ring starts. With slot 0 on the screen already its picture stays until slot 1's is shown, and it
// is drawn again only when every other slot has been: by then slot 1 is on both screens (with two, the
// second shows each slot one flip later).
inline constexpr Start start(bool slot0Shown) { return slot0Shown ? Start{1, 1, 0} : Start{0, 0, 0}; }

// Makes the slots from `from` on, all or none: `sec` is null with one screen. alloc(target, primary, slot)
// fills one or leaves it empty and says false; release(target) frees one, an empty one too. A slot must also
// go to the screen the way slot 0 does (drmFbId: scanned out itself, or copied), since the picture is drawn
// upside down for the first way.
template <class Target, class Alloc, class Release>
bool allocRest(Target* prim, Target* sec, int from, int depth, Alloc alloc, Release release) {
    const auto like = [](const Target& slot0, const Target& t) { return (slot0.drmFbId != 0) == (t.drmFbId != 0); };
    bool ok = true;
    for (int i = from; ok && i < depth; i++) {
        ok = alloc(&prim[i], true, i) && like(prim[0], prim[i]);
        if (ok && sec != nullptr) ok = alloc(&sec[i], false, i) && like(sec[0], sec[i]);
    }
    for (int i = from; !ok && i < depth; i++) {
        release(prim[i]);
        if (sec != nullptr) release(sec[i]);
    }
    return ok;
}

}  // namespace drmring
}  // namespace android
