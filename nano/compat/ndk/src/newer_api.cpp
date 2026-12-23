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

// NDK functions newer than Android 11, the app's lowest version (nanondk/prefix.h). They are looked up by
// name once, so the library loads on Android 11; where one is missing the caller gets the same answer as
// from a failed call: an animated picture shows its first frame, and no performance hints are sent.
// This file uses Android's own names.
#undef AImageDecoderFrameInfo_create
#undef AImageDecoderFrameInfo_delete
#undef AImageDecoderFrameInfo_getDuration
#undef AImageDecoder_advanceFrame
#undef AImageDecoder_getFrameInfo
#undef APerformanceHint_getManager
#undef APerformanceHint_createSession
#undef APerformanceHint_reportActualWorkDuration

#include <dlfcn.h>
#include <errno.h>

namespace {

// Both libraries are linked, so they are loaded already and the lookup opens nothing.
template <typename Fn>
Fn* find(const char* name) {
    return reinterpret_cast<Fn*>(dlsym(RTLD_DEFAULT, name));
}

}  // namespace

extern "C" {

AImageDecoderFrameInfo* nanondk_AImageDecoderFrameInfo_create() {
    static auto* const fn = find<AImageDecoderFrameInfo*()>("AImageDecoderFrameInfo_create");
    return fn ? fn() : nullptr;
}

void nanondk_AImageDecoderFrameInfo_delete(AImageDecoderFrameInfo* info) {
    static auto* const fn = find<void(AImageDecoderFrameInfo*)>("AImageDecoderFrameInfo_delete");
    if (fn && info) fn(info);
}

int64_t nanondk_AImageDecoderFrameInfo_getDuration(const AImageDecoderFrameInfo* info) {
    static auto* const fn = find<int64_t(const AImageDecoderFrameInfo*)>("AImageDecoderFrameInfo_getDuration");
    return fn && info ? fn(info) : 0;
}

int nanondk_AImageDecoder_advanceFrame(AImageDecoder* decoder) {
    static auto* const fn = find<int(AImageDecoder*)>("AImageDecoder_advanceFrame");
    return fn ? fn(decoder) : ANDROID_IMAGE_DECODER_INVALID_STATE;
}

int nanondk_AImageDecoder_getFrameInfo(AImageDecoder* decoder, AImageDecoderFrameInfo* info) {
    static auto* const fn = find<int(AImageDecoder*, AImageDecoderFrameInfo*)>("AImageDecoder_getFrameInfo");
    return fn && info ? fn(decoder, info) : ANDROID_IMAGE_DECODER_BAD_PARAMETER;
}

APerformanceHintManager* nanondk_APerformanceHint_getManager() {
    static auto* const fn = find<APerformanceHintManager*()>("APerformanceHint_getManager");
    return fn ? fn() : nullptr;
}

APerformanceHintSession* nanondk_APerformanceHint_createSession(APerformanceHintManager* manager,
                                                                const int32_t* threadIds, size_t size,
                                                                int64_t nanos) {
    static auto* const fn = find<APerformanceHintSession*(APerformanceHintManager*, const int32_t*, size_t, int64_t)>(
        "APerformanceHint_createSession");
    return fn && manager ? fn(manager, threadIds, size, nanos) : nullptr;
}

int nanondk_APerformanceHint_reportActualWorkDuration(APerformanceHintSession* session, int64_t nanos) {
    static auto* const fn = find<int(APerformanceHintSession*, int64_t)>("APerformanceHint_reportActualWorkDuration");
    return fn && session ? fn(session, nanos) : EINVAL;
}

}  // extern "C"
