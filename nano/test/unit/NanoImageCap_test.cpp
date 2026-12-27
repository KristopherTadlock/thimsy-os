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

#include <gtest/gtest.h>

#include "NanoImageCap.h"

using android::nanoimage::sizeOk;

TEST(NanoImageCap, OrdinaryPicturesAreDecoded) {
    EXPECT_TRUE(sizeOk(1, 1));
    EXPECT_TRUE(sizeOk(1920, 1080));
    EXPECT_TRUE(sizeOk(7680, 4320));   // 8K
    EXPECT_TRUE(sizeOk(16384, 2000));
}

TEST(NanoImageCap, SizesThatTakeTooMuchMemoryAreRefused) {
    EXPECT_FALSE(sizeOk(0, 100));
    EXPECT_FALSE(sizeOk(100, -1));
    EXPECT_FALSE(sizeOk(16385, 1));
    EXPECT_FALSE(sizeOk(16384, 16384));
    EXPECT_FALSE(sizeOk(65535, 65535));             // the largest a JPEG header can state
    EXPECT_FALSE(sizeOk(2147483647, 2147483647));   // the product stays in 64 bits
}
