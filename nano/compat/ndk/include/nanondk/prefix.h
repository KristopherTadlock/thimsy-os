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

// Read first by every Nano file in the Android app's build (AL-02, cmake/android.cmake passes it with
// -include). The NDK's own headers are used wherever it has them; the rest come from compat/include and
// compat/stubs/include, which are searched last. Two things need more than that:
//
//   - Properties. Nano's settings live in libthimsy's store, as on Linux, never in Android's system
//     properties. libc has functions by the same names, so Nano's are renamed here: a call can only
//     reach compat/src/properties.cpp, and no other library in the app sees them. The build fails if the
//     finished library asks libc for one (tools/nano-tree/android_build.py).
//   - Functions newer than Android 11, the app's lowest version. They go through compat/ndk/src/newer_api.cpp,
//     which calls Android's where the device has it and otherwise returns the function's own failure.
#pragma once

#define __system_property_set nanondk_property_set
#define __system_property_get nanondk_property_get
#define __system_property_find nanondk_property_find
#define __system_property_read nanondk_property_read
#define __system_property_read_callback nanondk_property_read_callback
#define __system_property_foreach nanondk_property_foreach
#define __system_property_serial nanondk_property_serial
#define __system_property_area_serial nanondk_property_area_serial
#define __system_property_wait nanondk_property_wait

#ifdef __cplusplus
#include <android/imagedecoder.h>
#include <android/performance_hint.h>
#ifndef NANONDK_OWN_KEY_NAMES
#include <linux/input.h>  // NanoMenu.h keeps a deque of input_event, which this libc++ wants whole
#endif
#include <stddef.h>
#include <stdint.h>

extern "C" {
// log/log.h's fatal macros; the declaration is in compat's <android/log.h>, which the NDK's replaces.
void nanocompat_log_fatal(const char* cond, const char* tag, const char* fmt, ...)
        __attribute__((__noreturn__, __format__(__printf__, 3, 4)));
// Android 12.
AImageDecoderFrameInfo* nanondk_AImageDecoderFrameInfo_create();
void nanondk_AImageDecoderFrameInfo_delete(AImageDecoderFrameInfo* info);
int64_t nanondk_AImageDecoderFrameInfo_getDuration(const AImageDecoderFrameInfo* info);
int nanondk_AImageDecoder_advanceFrame(AImageDecoder* decoder);
int nanondk_AImageDecoder_getFrameInfo(AImageDecoder* decoder, AImageDecoderFrameInfo* info);
// Android 13.
APerformanceHintManager* nanondk_APerformanceHint_getManager();
APerformanceHintSession* nanondk_APerformanceHint_createSession(APerformanceHintManager* manager,
                                                                const int32_t* threadIds, size_t size,
                                                                int64_t initialTargetWorkDurationNanos);
int nanondk_APerformanceHint_reportActualWorkDuration(APerformanceHintSession* session, int64_t nanos);
}

#define AImageDecoderFrameInfo_create nanondk_AImageDecoderFrameInfo_create
#define AImageDecoderFrameInfo_delete nanondk_AImageDecoderFrameInfo_delete
#define AImageDecoderFrameInfo_getDuration nanondk_AImageDecoderFrameInfo_getDuration
#define AImageDecoder_advanceFrame nanondk_AImageDecoder_advanceFrame
#define AImageDecoder_getFrameInfo nanondk_AImageDecoder_getFrameInfo
#define APerformanceHint_getManager nanondk_APerformanceHint_getManager
#define APerformanceHint_createSession nanondk_APerformanceHint_createSession
#define APerformanceHint_reportActualWorkDuration nanondk_APerformanceHint_reportActualWorkDuration
#endif  // __cplusplus
