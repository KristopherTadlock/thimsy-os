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

// Variables of NanoMenuDrm.cpp, which the app does not build ([android-drop]), that shared code reads and
// a generated stub gets wrong: it makes a zero, and these start as something else, or are arrays, which
// the generator does not do. The values are NanoMenuDrm.cpp's own: no DRM device, vsync not decided yet,
// a picture that is not turned, no ring buffers. They go when AL-05 takes the DRM paths out.
#include "NanoMenuDrm.h"

namespace android {

int sDrmFd = -1;
int sVsyncEnabled = -1;
float sDrmRotMat[4] = {1.0f, 0.0f, 0.0f, 1.0f};
AhbRenderTarget sAhbRingPrimary[AHB_RING_DEPTH] = {};
AhbRenderTarget sAhbRingSecondary[AHB_RING_DEPTH] = {};
EGLSyncKHR sAhbRingSyncPrimary[AHB_RING_DEPTH] = {};

}  // namespace android
