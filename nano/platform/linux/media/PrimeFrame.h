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

// A hardware-decoded frame as dma-bufs, and the EGL attributes that import it (decision OA-64, A59;
// docs/linux/video-decode.md).
//
// FFmpeg's v4l2-request hwaccel hands out AV_PIX_FMT_DRM_PRIME frames: an AVDRMFrameDescriptor of
// dma-buf objects and layers (HwDecodeFfmpeg.cpp turns one into a PrimeFrame). Nano imports the
// frame with EGL_EXT_image_dma_buf_import as one EGLImage and binds it to a GL_TEXTURE_EXTERNAL_OES
// texture (PrimeImport.cpp), the texture type NanoVideo already samples on Android, so nothing is
// copied. The GPU converts YUV to RGB itself, told the colour space, range and chroma siting by
// the EXT_image_dma_buf_import hints.
//
// primeAttribs() is the pure part: no EGL header, so the host tests build it alone
// (platform/linux/tests/primeframe_test.cpp). The token values are Khronos's (eglext.h, egl.h);
// PrimeImport.cpp checks them against the real headers at compile time.
#pragma once

#include <stdint.h>

#include <vector>

namespace nanolinux {
namespace media {

// EGL tokens primeAttribs() writes (egl.h and eglext.h, EGL_EXT_image_dma_buf_import and
// EGL_EXT_image_dma_buf_import_modifiers).
namespace egltok {
constexpr int32_t kNone = 0x3038;
constexpr int32_t kHeight = 0x3056;
constexpr int32_t kWidth = 0x3057;
constexpr int32_t kLinuxDrmFourcc = 0x3271;
constexpr int32_t kPlaneFd[3] = {0x3272, 0x3275, 0x3278};
constexpr int32_t kPlaneOffset[3] = {0x3273, 0x3276, 0x3279};
constexpr int32_t kPlanePitch[3] = {0x3274, 0x3277, 0x327A};
constexpr int32_t kPlaneModifierLo[3] = {0x3443, 0x3445, 0x3447};
constexpr int32_t kPlaneModifierHi[3] = {0x3444, 0x3446, 0x3448};
constexpr int32_t kYuvColorSpaceHint = 0x327B;
constexpr int32_t kSampleRangeHint = 0x327C;
constexpr int32_t kChromaHorizontalSitingHint = 0x327D;
constexpr int32_t kChromaVerticalSitingHint = 0x327E;
constexpr int32_t kItuRec601 = 0x327F;
constexpr int32_t kItuRec709 = 0x3280;
constexpr int32_t kItuRec2020 = 0x3281;
constexpr int32_t kYuvFullRange = 0x3282;
constexpr int32_t kYuvNarrowRange = 0x3283;
constexpr int32_t kChromaSiting0 = 0x3284;
constexpr int32_t kChromaSiting0_5 = 0x3285;
}  // namespace egltok

// drm_fourcc.h's values for the layouts the Rockchip decoders produce.
constexpr uint32_t drmFourcc(char a, char b, char c, char d) {
    return (uint32_t)(uint8_t)a | ((uint32_t)(uint8_t)b << 8) | ((uint32_t)(uint8_t)c << 16) |
           ((uint32_t)(uint8_t)d << 24);
}
constexpr uint32_t kDrmNv12 = drmFourcc('N', 'V', '1', '2');     // 8-bit 4:2:0, Y then CbCr
constexpr uint32_t kDrmNv16 = drmFourcc('N', 'V', '1', '6');     // 8-bit 4:2:2
constexpr uint32_t kDrmNv15 = drmFourcc('N', 'V', '1', '5');     // 10-bit packed 4:2:0 (rkvdec)
constexpr uint32_t kDrmP010 = drmFourcc('P', '0', '1', '0');     // 10-bit in 16, 4:2:0
constexpr uint32_t kDrmYuv420 = drmFourcc('Y', 'U', '1', '2');   // three planes
constexpr uint64_t kDrmModLinear = 0;
constexpr uint64_t kDrmModInvalid = 0x00ffffffffffffffULL;

// How many planes a known layout has; 0 for a layout this file does not know.
int planesOf(uint32_t drmFourcc);

enum class YuvSpace { kUnknown, kBt601, kBt709, kBt2020 };
enum class YuvRange { kUnknown, kNarrow, kFull };
// Where the chroma samples sit: kLeft is MPEG-2's and H.264's default (co-sited horizontally,
// between the rows vertically), kCenter MPEG-1's and JPEG's, kTopLeft H.265's 4:2:2 and BT.2020's.
enum class ChromaSiting { kUnknown, kLeft, kCenter, kTopLeft };

struct PrimePlane {
    int fd = -1;               // a dma-buf (several planes may share one)
    uint32_t offset = 0;       // bytes into it
    uint32_t pitch = 0;        // bytes per row
    uint64_t modifier = kDrmModInvalid;
};

struct PrimeFrame {
    int width = 0;             // the visible size
    int height = 0;
    uint32_t fourcc = 0;       // a DRM_FORMAT_*
    int planeCount = 0;
    PrimePlane planes[3];
    YuvSpace space = YuvSpace::kUnknown;
    YuvRange range = YuvRange::kUnknown;
    ChromaSiting siting = ChromaSiting::kUnknown;
};

// The attribute list for eglCreateImageKHR(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr,
// attribs), ending with EGL_NONE; empty when the frame cannot be imported: no size, no or too
// many planes, a plane without a dma-buf, a known layout with the wrong number of planes, or a
// tiled or compressed modifier when the display lacks EGL_EXT_image_dma_buf_import_modifiers
// (withModifiers false). With withModifiers, every plane names its modifier when any plane has
// one (the extension asks for all or none). Unknown colour facts get the usual guesses: BT.709 at
// 720 rows and more, BT.601 below; narrow range; kLeft siting.
std::vector<int32_t> primeAttribs(const PrimeFrame& f, bool withModifiers);

}  // namespace media
}  // namespace nanolinux
