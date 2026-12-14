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

// The GBM back end's scanout targets on a card the caller names (DrmBuffersGbm.cpp; DUAL-1b3,
// CU-DUAL-12). drmAllocAhbTarget, the shared Nano's, makes them on the home's card (sDrmFd); the
// second screen of the overlay process (`nano --overlay`, SecondScreenSeam.cpp) makes them on its
// Dual Screen lease, which is a card of its own: the framebuffers must be the lease's. The target is
// freed as drmStop's releaseSlot frees one, with RMFB on the same card.
#pragma once

#include <stdint.h>

#include <EGL/egl.h>

#include "NanoMenuDrm.h"

namespace android {

// dropHandle (round 2's D1, docs/linux/DECISIONS.md CU-REVIEW-46): once the framebuffer is made, the
// gbm_bo is destroyed, so drmFd's file keeps no GEM handle of it; the framebuffer, the dma-buf and the
// EGL image keep the memory. The overlay's lease asks for it: that file outlives an overlay that
// crashed, and then the framebuffer is all it still holds, which the next overlay removes
// (secondscreen::removeFileFbs). Such a target cannot be locked for reading (AHardwareBuffer_lock).
bool drmAllocAhbTargetOn(int drmFd, EGLDisplay eglDpy, uint32_t w, uint32_t h, AhbRenderTarget* target,
                         const char* label, bool dropHandle = false);

}  // namespace android
