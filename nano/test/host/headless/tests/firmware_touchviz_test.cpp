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

// The firmware's Show Touches / Pointer Location seam (platform/firmware/TouchViz.cpp; parity-13):
// Android's framework draws both above every window, so Nano never does, whatever a test sets. This
// is what keeps every parity-13 drawing path (the home's frame, the parked overlay's reader and its
// wait) off on Android.

#include <gtest/gtest.h>

#include "platform/seams/TouchViz.h"

TEST(FirmwareTouchViz, NanoNeverDraws) {
    EXPECT_FALSE(nanoseam::touchviz::nanoDraws());
    nanoseam::touchviz::setNanoDrawsForTest(true);
    EXPECT_FALSE(nanoseam::touchviz::nanoDraws());
}
