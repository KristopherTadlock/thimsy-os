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

// Decoding a picture file with stb_image after its size is checked. A picture's header states its size
// and the decoder takes that much memory first, so a damaged or prepared file of a few bytes could ask
// for gigabytes. One limit for the user's pictures (box art, themes, album art), the same on both
// builds; stb_image's implementation is in NanoMenuPS3Icons.cpp.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>

#include "stb_image.h"

namespace android {
namespace nanoimage {

constexpr int kMaxSide = 16384;
constexpr int64_t kMaxPixels = 40000000;          // 160 MB of RGBA: an 8K picture fits
constexpr int64_t kMaxFileBytes = 128LL << 20;

// Whether a picture of this size is decoded at all.
constexpr bool sizeOk(int64_t w, int64_t h) {
    return w > 0 && h > 0 && w <= kMaxSide && h <= kMaxSide && w * h <= kMaxPixels;
}

// The JPEG, PNG or BMP file as RGBA (free with stbi_image_free); null when it is none, or too large.
inline stbi_uc* loadRgba(const char* path, int* w, int* h) {
    struct stat st;
    int n = 0;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size > kMaxFileBytes) return nullptr;
    if (!stbi_info(path, w, h, &n) || !sizeOk(*w, *h)) return nullptr;
    return stbi_load(path, w, h, &n, 4);
}

// The same for a picture in memory.
inline stbi_uc* loadRgba(const unsigned char* data, size_t size, int* w, int* h) {
    int n = 0;
    if (!data || size == 0 || size > (size_t)kMaxFileBytes) return nullptr;
    if (!stbi_info_from_memory(data, (int)size, w, h, &n) || !sizeOk(*w, *h)) return nullptr;
    return stbi_load_from_memory(data, (int)size, w, h, &n, 4);
}

}  // namespace nanoimage
}  // namespace android
