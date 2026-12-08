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

// The copy path's frame layouts and colour conversion (decision OA-64, A59; YuvCopy.h): how each
// in-memory YUV frame is uploaded into GLES 2 textures, and the matrix that turns its samples into
// RGB. Used for every video frame that is not imported as dma-bufs: software decoding, and hardware
// frames copied out after the GPU refused an import.
//
// The layouts:
//   kNv12     Y (GL_LUMINANCE), CbCr interleaved (GL_LUMINANCE_ALPHA: L = Cb, A = Cr)
//   kP010     10 bits in the top of 16, little-endian: Y (GL_LUMINANCE_ALPHA: L = low byte,
//             A = high byte), CbCr (GL_RGBA: R, G = Cb's bytes, B, A = Cr's)
//   kI420     Y, Cb, Cr planes (GL_LUMINANCE each)
//   kI420Ten  10 bits in the bottom of 16, little-endian: three GL_LUMINANCE_ALPHA planes
// GLES 2 has no 16-bit texture and no GL_UNPACK_ROW_LENGTH, so a plane's texture is as wide as its
// row in memory (linesize / bytes per texel) and the shader scales the horizontal coordinate to
// the visible part. The 16-bit layouts sample with GL_NEAREST: filtering a value's two bytes
// separately would mix them wrongly.
//
// No GL or FFmpeg header here: the host tests build this file alone (tests/yuvlayout_test.cpp).
#pragma once

#include <stdint.h>

#include "PrimeFrame.h"

namespace nanolinux {
namespace media {

enum class YuvLayout { kNone, kNv12, kP010, kI420, kI420Ten };

// The texture format of a plane (GL's values: GL_LUMINANCE, GL_LUMINANCE_ALPHA, GL_RGBA).
constexpr uint32_t kGlLuminance = 0x1909;
constexpr uint32_t kGlLuminanceAlpha = 0x190A;
constexpr uint32_t kGlRgba = 0x1908;

struct PlaneUpload {
    uint32_t glFormat = 0;      // also the internal format (GLES 2)
    int bytesPerTexel = 1;
    int texWidth = 0;           // linesize / bytesPerTexel
    int texHeight = 0;          // the plane's rows
    float uScale = 1.0f;        // visible samples / texWidth
};

struct UploadPlan {
    YuvLayout layout = YuvLayout::kNone;
    int planes = 0;             // 2 or 3
    PlaneUpload plane[3];
    bool nearest = false;       // GL_NEAREST (16-bit layouts) instead of GL_LINEAR
};

// The upload of a width x height frame whose planes are linesize[0..2] bytes per row; layout kNone
// (planes 0) when a linesize is not a whole number of texels or the size is empty.
UploadPlan planUpload(YuvLayout layout, int width, int height, const int linesize[3]);

// rgb = matrix * (yuv * sampleScale - offset), the matrix column-major as glUniformMatrix3fv takes
// it. yuv are the shader's samples: an 8-bit layout's texel / 255; a 16-bit layout's value / 65535,
// put together from its two bytes.
struct YuvMatrix {
    float matrix[9];
    float offset[3];
    float sampleScale = 1.0f;
};

// The conversion for a layout and the frame's colour facts. Unknown facts get the guesses
// primeAttribs() uses for the dma-buf import (PrimeFrame.h): BT.709 at 720 rows and more, BT.601
// below; narrow range.
YuvMatrix yuvMatrix(YuvLayout layout, YuvSpace space, YuvRange range, int height);

}  // namespace media
}  // namespace nanolinux
