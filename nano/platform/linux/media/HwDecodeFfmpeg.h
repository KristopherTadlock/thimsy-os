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

// HwDecode.h's choices applied to FFmpeg's decoder (decision OA-64, A59;
// docs/linux/video-decode.md). For the Linux media back end of OA-24, which opens each video
// like this:
//
//   Stream s = ff::streamOf(par);
//   Choice c = policy().choose(s);
//   avcodec_parameters_to_context(ctx, par);
//   if (c.output == Output::kSoftware || !ff::prepareHardware(ctx)) {
//       if (c.output != Output::kSoftware) policy().report(s.codec, Failure::kOpen);
//       ff::prepareSoftware(ctx);
//   }
//   avcodec_open2(ctx, codec, nullptr);
//
// then, for the first frame of a hardware open, !ff::isHardwareFrame(frame) means FFmpeg fell
// back inside get_format (the hwaccel did not start): report kOpen if policy().takes() the
// stream the frame shows, and reopen in software, so the software decoder gets its threads. A
// decode error on the hardware path: reopen in software from that position, and report kDecode
// when the software decoder takes what hardware refused (HwTrial). Each hardware frame goes to
// PrimeImporter::bind() through ff::primeFrameOf() (kHardwareZeroCopy), or through
// ff::copyToSoftware() into the YUV textures (kHardwareCopy, and for the rest of this video when
// primeFrameOf or bind fails). Only a frame that bind refused says something about the GPU: report
// kImport then, and not for one that primeFrameOf refused, which is a property of that video.
//
// Built only with NANO_MEDIA_FFMPEG, which cmake/features.d/media.cmake defines with
// NANO_WITH_MEDIA=ON together with the libavcodec, libavformat, libavutil, libswresample and
// libswscale link (thimsy-ffmpeg); without it this file and HwDecodeFfmpeg.cpp compile to nothing.
// The media back end (compat/src/ndk_media_ffmpeg.cpp, CU-MEDIA-CORE) follows the sequence above.
// Written, not compiled yet (decision OA-36).
#pragma once

#ifdef NANO_MEDIA_FFMPEG

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
}

#include "HwDecode.h"
#include "PrimeFrame.h"

namespace nanolinux {
namespace media {
namespace ff {

Codec codecOf(enum AVCodecID id);

// The stream as the policy sees it: codec, size, and bit depth and chroma from its pixel format.
Stream streamOf(const AVCodecParameters* par);
// The same from a frame in memory, for a stream whose format was not known when it was opened.
Stream streamOf(Codec c, const AVFrame* f);
// The bit depth and chroma of what a hardware decoder is giving (ctx->sw_pix_fmt, which the codec
// knows once it has decoded), size left unknown. For streams whose parameters did not tell.
Stream decodedStreamOf(Codec c, const AVCodecContext* ctx);

// Before avcodec_open2: the shared v4l2request device, a get_format that takes DRM_PRIME when it
// is offered and a software format otherwise, one decoding thread (the VPU does the work) and four
// extra frames for the ones held outside the decoder (two output buffers, the frame queued for the
// next draw, the one on screen). False when FFmpeg has no v4l2request device type or the device
// cannot be made; ctx is then as it was.
bool prepareHardware(AVCodecContext* ctx);

// Before avcodec_open2 on the software path: frame and slice threads, as many as the CPU has.
void prepareSoftware(AVCodecContext* ctx);

bool isHardwareFrame(const AVFrame* f);

// The size of the picture to show. A hardware frame's width and height are without the stream's
// right and bottom crop only (FFmpeg leaves crop_left and crop_top on it); a frame in memory comes
// cropped. The size memoryFrame() gives the same frame (MediaSink.h).
struct FrameSize {
    int width = 0;
    int height = 0;
};
FrameSize visibleSizeOf(const AVFrame* f);

// A DRM_PRIME frame as dma-bufs; false for anything else, for a frame of several layers (one per
// plane), or one cropped at the left or top (the import has no offset for that).
bool primeFrameOf(const AVFrame* f, PrimeFrame* out);

// The copy path: the frame's planes into sw (which must hold no buffer; its format is chosen by
// the hwdevice: NV12 for 8-bit, P010 for 10-bit). 0, or a negative AVERROR.
int copyToSoftware(const AVFrame* hw, AVFrame* sw);

}  // namespace ff
}  // namespace media
}  // namespace nanolinux

#endif  // NANO_MEDIA_FFMPEG
