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

// The ES-DE theme engine's pictures (NanoThemeEngine.cpp): which stay in graphics memory, and at which
// size one is made that is drawn at a changing size. The textures themselves are the engine's. The rules
// are Rust: rust/crates/nano-core/src/esde_art.rs.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "NanoFfiCall.h"

namespace android {
namespace esdeart {

// The pictures in graphics memory by their cache key: a theme's, the games' and the frames of an
// animation. Over the limit the ones not drawn for the longest go, never one drawn in this frame or the
// last, so a screen that needs more than the limit keeps all it draws. An animation goes after the pictures:
// they come back from the decode workers, but it is decoded whole on the render thread.
class Use {
public:
    static constexpr size_t kMaxBytes = 128u << 20;

    // A texture was made for key, or made again at another size; or all of an animation's.
    void made(const std::string& key, size_t bytes, bool animation = false) {
        mUse.call<void>(nano_ffi_esde_art_use_made, key, bytes, animation);
    }
    void drawn(const std::string& key) { mUse.call<void>(nano_ffi_esde_art_use_drawn, key); }
    void forget(const std::string& key) { mUse.call<void>(nano_ffi_esde_art_use_forget, key); }
    void clear() { mUse.call<void>(nano_ffi_esde_art_use_clear); }
    // A new frame begins.
    void frame() { mUse.call<void>(nano_ffi_esde_art_use_frame); }

    // The keys whose textures are to go, already forgotten here. Only after a texture was made: what one
    // screen drew over the limit is still there after a menu was open over it. Down to three quarters of
    // the limit, so that not every new picture sends one away; animations only down to the limit, and the
    // one drawn last before those on screen stays, or a step back and forth would decode it each time.
    std::vector<std::string> over() {
        return mUse.call<std::vector<std::string>>(nano_ffi_esde_art_use_over);
    }

    size_t bytes() const { return sizes().first; }
    size_t size() const { return sizes().second; }

private:
    std::pair<size_t, size_t> sizes() const {
        return mUse.call<std::pair<size_t, size_t>>(nano_ffi_esde_art_use_size);
    }
    nanoffi::Object mUse{nano_ffi_esde_art_use, nano_ffi_esde_art_use_free, nullptr};
};

// The scale to make a picture at that is drawn at `now`, on its way between two scales it rests at: one
// of the two, so it is made twice and no more, and at rest it is made at the very size it is drawn. On
// the way it is the larger one drawn smaller, but never at less than half its size, where a texture
// without mipmaps shimmers.
inline float restingScale(float now, float a, float b) {
    return nanoffi::call<float>(nano_ffi_esde_art_resting_scale, now, a, b);
}

// The size of a w x h picture fitted into a box, its shape kept.
inline std::pair<int, int> fit(int w, int h, int boxW, int boxH) {
    return nanoffi::call<std::pair<int, int>>(nano_ffi_esde_art_fit, w, h, boxW, boxH);
}

// Whether a picture w wide stands in better than one bestW wide (0: none yet) for one that is still being
// made at wantW: the smallest that is large enough, else the largest.
inline bool standsInBetter(int w, int bestW, int wantW) {
    return nanoffi::call<bool>(nano_ffi_esde_art_stands_in_better, w, bestW, wantW);
}

}  // namespace esdeart
}  // namespace android
