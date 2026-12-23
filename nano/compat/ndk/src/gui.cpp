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

// The parts of Android's own window library (libgui) that NanoVideo.cpp and the menu's video code name.
// Apps have no such library; these refuse, as compat/stubs/src/ndk_media.cpp's do on Linux without
// media. AL-05 takes the calls out of the app's build.
#include <gui/BufferQueue.h>
#include <gui/GLConsumer.h>
#include <gui/Surface.h>

#include <nanostubs/stub.h>

namespace android {

void BufferQueue::createBufferQueue(sp<IGraphicBufferProducer>* outProducer, sp<IGraphicBufferConsumer>* outConsumer,
                                    bool /*consumerIsSurfaceFlinger*/) {
    NANOSTUB_ONCE();
    if (outProducer) outProducer->clear();
    if (outConsumer) outConsumer->clear();
}

GLConsumer::GLConsumer(const sp<IGraphicBufferConsumer>& /*bq*/, uint32_t /*tex*/, uint32_t /*textureTarget*/,
                       bool /*useFenceSync*/, bool /*isControlledByApp*/) {}

GLConsumer::~GLConsumer() {}

void GLConsumer::setName(const String8& /*name*/) {}

status_t GLConsumer::setDefaultBufferSize(uint32_t /*w*/, uint32_t /*h*/) {
    return NO_INIT;
}

status_t GLConsumer::updateTexImage() {
    NANOSTUB_ONCE();
    return NO_INIT;
}

void GLConsumer::getTransformMatrix(float mtx[16]) {
    for (int i = 0; i < 16; i++) mtx[i] = (i % 5 == 0) ? 1.0f : 0.0f;
}

Surface::Surface(const sp<IGraphicBufferProducer>& /*producer*/, bool /*controlledByApp*/) {}

int Surface::setMaxDequeuedBufferCount(int /*count*/) {
    NANOSTUB_ONCE();
    return NO_INIT;
}

}  // namespace android
