// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// A LUT image to raw RGBA8, top row first (docs/linux/slang-global-shaders.md 4.5.4).
#ifndef THIMSY_SHADERC_IMAGE_H
#define THIMSY_SHADERC_IMAGE_H

#include <string>

#include "shade/ShadeBundle.h"

namespace thimsy {
namespace shaderc {

struct DecodedImage {
    int width = 0;
    int height = 0;
    std::string rgba;  // width * height * 4 bytes
};

// Decodes PNG, JPEG, BMP or TGA bytes. False with a reason for anything else, a broken file, or an
// image larger than SB_LUT_MAX_SIDE on a side.
bool decodeRgba8(const std::string& data, DecodedImage* out, std::string* why);

}  // namespace shaderc
}  // namespace thimsy

#endif  // THIMSY_SHADERC_IMAGE_H
