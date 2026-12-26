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

// The pixel format of DrmBuffersGbm.cpp's scanout targets, per card (CU-FIRST-BOOT-2).
//
// ABGR8888 (R, G, B, A in memory, as Android's R8G8B8A8) is the first choice, and the displays of the
// devices take it. A card whose ADDFB2 refuses it (QEMU's virtio-gpu) gets ARGB8888 buffers, with the
// framebuffer named XRGB8888 first: ADDFB2 of virtio-gpu takes both, but its primary plane lists only
// XRGB8888 (kernel 6.12, virtgpu_plane.c), so SETCRTC and a flip would refuse an ARGB8888 one. The
// bytes are the same, and nothing lies under the primary plane for the alpha to matter.
//
// What a card took is remembered by its device number, so a reopened card (drmReacquireForHome) and a
// lease of it (Dual Screen) are not asked again, and every buffer of a ring has one format: a page flip
// cannot change it.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <map>

#include <drm_fourcc.h>

namespace nanolinux {
namespace scanout {

struct Format {
    uint32_t buffer;        // the gbm_bo's and the EGL image's fourcc (GBM_FORMAT_* is DRM_FORMAT_*)
    uint32_t framebuffer;   // ADDFB2's
    bool bgra;              // B, G, R, A in memory
};

constexpr Format kFormats[] = {
    {DRM_FORMAT_ABGR8888, DRM_FORMAT_ABGR8888, false},
    {DRM_FORMAT_ARGB8888, DRM_FORMAT_XRGB8888, true},
    {DRM_FORMAT_ARGB8888, DRM_FORMAT_ARGB8888, true},
};
constexpr size_t kFormatCount = sizeof kFormats / sizeof kFormats[0];

// The formats to try on a card, [first, last) of kFormats: all of them until one was taken.
class Memory {
public:
    struct Range {
        size_t first, last;
    };
    Range range(dev_t card) const {
        const auto it = taken_.find(card);
        return it == taken_.end() ? Range{0, kFormatCount} : Range{it->second, it->second + 1};
    }
    void took(dev_t card, size_t format) { taken_[card] = format; }

private:
    std::map<dev_t, size_t> taken_;
};

// COUNT pixels of a B, G, R, A row as R, G, B, A.
inline void rowToRgba(uint32_t* out, const uint32_t* bgra, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t p = bgra[i];
        out[i] = (p & 0xff00ff00u) | ((p >> 16) & 0xffu) | ((p & 0xffu) << 16);
    }
}

}  // namespace scanout
}  // namespace nanolinux
