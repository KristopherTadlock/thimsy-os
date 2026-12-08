// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// LUT decoding (docs/linux/slang-global-shaders.md 4.5.4): every LUT becomes raw RGBA8 in the
// bundle, top row first, so neither runner needs an image decoder. stb_image (public domain or MIT)
// is the copy already in nano/ (nano/stb_image.h), compiled here in its own translation unit with
// the formats RetroArch's image loader reads that stb_image also reads: PNG, JPEG, BMP and TGA.
#include "Image.h"

#include <cstdint>
#include <cstring>

// stb_image is someone else's code: its warnings are not ours to fix (the tests build with -Werror).
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wunused-variable"
#pragma clang diagnostic ignored "-Wunused-but-set-variable"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wshadow"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#pragma clang diagnostic ignored "-Wtype-limits"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_MAX_DIMENSIONS SB_LUT_MAX_SIDE
#include "stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace thimsy {
namespace shaderc {

bool decodeRgba8(const std::string& data, DecodedImage* out, std::string* why) {
    if (data.empty() || data.size() > static_cast<size_t>(INT32_MAX)) {
        *why = "empty or too large";
        return false;
    }
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(data.data()), static_cast<int>(data.size()), &w, &h,
                                        &comp, 4);
    if (px == nullptr) {
        const char* r = stbi_failure_reason();
        *why = r ? r : "cannot decode";
        return false;
    }
    if (w < 1 || h < 1 || w > SB_LUT_MAX_SIDE || h > SB_LUT_MAX_SIDE) {
        stbi_image_free(px);
        *why = "larger than 8192 on a side";
        return false;
    }
    out->width = w;
    out->height = h;
    out->rgba.assign(reinterpret_cast<const char*>(px), static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    stbi_image_free(px);
    return true;
}

}  // namespace shaderc
}  // namespace thimsy
