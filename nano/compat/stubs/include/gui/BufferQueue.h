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

// Stub (layer 2, see nanostubs/stub.h) of libgui's <gui/BufferQueue.h>, declared only: inert in
// compat/stubs/src/ndk_media.cpp (no buffer queue can be made; createBufferQueue leaves both ends
// null), and with the Linux media back end (NANO_MEDIA_FFMPEG) platform/linux/media/
// GlConsumerLinux.cpp's (a queue of decoded frames, CU-MEDIA-CORE).
#pragma once

#include <gui/IGraphicBufferConsumer.h>
#include <gui/IGraphicBufferProducer.h>
#include <nanostubs/stub.h>

namespace android {

class BufferQueue {
 public:
    static void createBufferQueue(sp<IGraphicBufferProducer>* outProducer, sp<IGraphicBufferConsumer>* outConsumer,
                                  bool consumerIsSurfaceFlinger = false);
};

}  // namespace android
