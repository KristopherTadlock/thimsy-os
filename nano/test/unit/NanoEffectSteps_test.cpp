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

// The particle wallpapers keep their speed when the menu draws fewer frames.
#include <gtest/gtest.h>

#include "NanoEffectSteps.h"

using android::effectsteps::stepsFor;

TEST(NanoEffectSteps, SixtyFramesASecondIsOneStepEach) {
    EXPECT_EQ(stepsFor(1.0f / 60.0f), 1);
    EXPECT_EQ(stepsFor(0.0145f), 1);   // a frame a little early or late
    EXPECT_EQ(stepsFor(0.019f), 1);
}

TEST(NanoEffectSteps, TheSettledMenusSlowerFramesMoveAsFarASecond) {
    EXPECT_EQ(stepsFor(33333e-6f), 2);   // its idle rate, 30 fps
    EXPECT_EQ(stepsFor(0.0319f), 2);
    EXPECT_EQ(stepsFor(0.0355f), 2);
    EXPECT_EQ(stepsFor(0.05f), 3);       // persist.gammaos.nano.ps3xmb.idlefps set to 20
}

TEST(NanoEffectSteps, NeverNoneAndNeverMoreThanATenthOfASecond) {
    EXPECT_EQ(stepsFor(0.0f), 1);
    EXPECT_EQ(stepsFor(0.001f), 1);
    EXPECT_EQ(stepsFor(0.1f), 6);
    EXPECT_EQ(stepsFor(5.0f), 6);
}
