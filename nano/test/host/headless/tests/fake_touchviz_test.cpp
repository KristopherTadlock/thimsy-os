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

// The host's Show Touches / Pointer Location seam (platform/host/TouchViz.cpp; platform/seams/
// TouchViz.h; parity-13): Nano draws them, as on Linux, until a test or the host config's
// touch_viz_nano_draws says otherwise (HostPlatform.cpp).

#include <gtest/gtest.h>

#include "platform/seams/TouchViz.h"

TEST(FakeTouchViz, NanoDrawsUnlessSetOtherwise) {
    EXPECT_TRUE(nanoseam::touchviz::nanoDraws());
    nanoseam::touchviz::setNanoDrawsForTest(false);
    EXPECT_FALSE(nanoseam::touchviz::nanoDraws());
    nanoseam::touchviz::setNanoDrawsForTest(true);
    EXPECT_TRUE(nanoseam::touchviz::nanoDraws());
}
