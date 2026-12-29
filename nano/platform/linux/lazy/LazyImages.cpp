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

// The picture libraries' functions that the image decoder calls (compat/src/imagedecoder.cpp), found at their
// first use (LazyLib.h). PNG stays linked: FreeType, which draws every letter, needs it anyway.

#include "LazyLib.h"

#include <stddef.h>
#include <stdio.h>

#ifdef NANO_LAZY_SONAME_JPEG
#include <jpeglib.h>

// libjpeg answers a failure by calling error_exit, which does not come back: the decoder's jumps out of the
// picture. So does this, from the first call that has an error handler.
NANO_LAZY3(jpeg, jpeg_CreateDecompress, a0->err->error_exit(reinterpret_cast<j_common_ptr>(a0)))
NANO_LAZY1(jpeg, jpeg_calc_output_dimensions, void())
NANO_LAZY1(jpeg, jpeg_destroy_decompress, void())
NANO_LAZY1(jpeg, jpeg_finish_decompress, FALSE)
NANO_LAZY3(jpeg, jpeg_mem_src, void())
NANO_LAZY2(jpeg, jpeg_read_header, JPEG_SUSPENDED)
NANO_LAZY3(jpeg, jpeg_read_scanlines, 0)
NANO_LAZY1(jpeg, jpeg_start_decompress, FALSE)
NANO_LAZY1(jpeg, jpeg_std_error, a0)
#endif

#ifdef NANO_LAZY_SONAME_WEBP
#include <webp/decode.h>

NANO_LAZY3(webp, WebPDecode, VP8_STATUS_OUT_OF_MEMORY)
NANO_LAZY1(webp, WebPFreeDecBuffer, void())
NANO_LAZY4(webp, WebPGetFeaturesInternal, VP8_STATUS_OUT_OF_MEMORY)
NANO_LAZY2(webp, WebPInitDecoderConfigInternal, 0)
#endif

#ifdef NANO_LAZY_SONAME_WEBPDEMUX
#include <webp/demux.h>

NANO_LAZY1(webpdemux, WebPAnimDecoderDelete, void())
NANO_LAZY1(webpdemux, WebPAnimDecoderGetDemuxer, nullptr)
NANO_LAZY2(webpdemux, WebPAnimDecoderGetInfo, 0)
NANO_LAZY3(webpdemux, WebPAnimDecoderGetNext, 0)
NANO_LAZY3(webpdemux, WebPAnimDecoderNewInternal, nullptr)
NANO_LAZY2(webpdemux, WebPAnimDecoderOptionsInitInternal, 0)
NANO_LAZY1(webpdemux, WebPAnimDecoderReset, void())
NANO_LAZY3(webpdemux, WebPDemuxGetFrame, 0)
NANO_LAZY1(webpdemux, WebPDemuxReleaseIterator, void())
#endif

#ifdef NANO_LAZY_SONAME_GIF
#include <gif_lib.h>

NANO_LAZY2(gif, DGifCloseFile, GIF_ERROR)
NANO_LAZY3(gif, DGifOpen, nullptr)
NANO_LAZY3(gif, DGifSavedExtensionToGCB, GIF_ERROR)
NANO_LAZY1(gif, DGifSlurp, GIF_ERROR)
#endif

#ifdef NANO_LAZY_SONAME_AVIF
#include <avif/avif.h>

NANO_LAZY0(avif, avifDecoderCreate, nullptr)
NANO_LAZY1(avif, avifDecoderDestroy, void())
NANO_LAZY1(avif, avifDecoderNextImage, AVIF_RESULT_UNKNOWN_ERROR)
NANO_LAZY2(avif, avifDecoderNthImage, AVIF_RESULT_UNKNOWN_ERROR)
NANO_LAZY3(avif, avifDecoderNthImageTiming, AVIF_RESULT_UNKNOWN_ERROR)
NANO_LAZY1(avif, avifDecoderParse, AVIF_RESULT_UNKNOWN_ERROR)
NANO_LAZY3(avif, avifDecoderSetIOMemory, AVIF_RESULT_UNKNOWN_ERROR)
NANO_LAZY2(avif, avifImageYUVToRGB, AVIF_RESULT_UNKNOWN_ERROR)
NANO_LAZY2(avif, avifRGBImageSetDefaults, void())
#endif
