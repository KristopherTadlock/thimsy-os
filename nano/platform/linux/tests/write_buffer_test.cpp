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

// Linux's WriteBuffer seam (platform/seams/WriteBuffer.h; W40-D8f, CU-W40-D8-6): Nano asks the session
// for the cap through sys.thimsy.wbuf.cap, and reads a request the session has not applied yet as the
// cap in force, so a request in flight is not taken for a change by someone else.
#include <stdio.h>

#include <string>

#include <gtest/gtest.h>

#include <cutils/properties.h>

#include "NanoWriteBufferCap.h"
#include "compat_test_util.h"
#include "platform/seams/WriteBuffer.h"

using compat_test::ScratchDir;
namespace wb = nanoseam::writebuffer;
using namespace android::writebuf;

namespace {

class LinuxWriteBuffer : public ::testing::Test {
 protected:
    ScratchDir dir;
    void SetUp() override {
        std::string err;
        ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir), &err)) << err;
    }
    std::string key(const char* k) {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(k, v, "");
        return v;
    }
};

}  // namespace

TEST_F(LinuxWriteBuffer, TheCapIsAskedOfTheSession) {
    EXPECT_TRUE(wb::setCap(8 * kMiB, kIdleCap));
    EXPECT_EQ(key(kCapRequestKey), "8388608");
    EXPECT_TRUE(wb::setCap(kIdleCap, 8 * kMiB));
    EXPECT_EQ(key(kCapRequestKey), "33554432");
}

TEST_F(LinuxWriteBuffer, ACapOutOfRangeIsNotAsked) {
    EXPECT_FALSE(wb::setCap(kMinCap - 1, -1));
    EXPECT_FALSE(wb::setCap(kMaxCap + 1, -1));
    EXPECT_FALSE(wb::setCap(0, -1));
    EXPECT_EQ(key(kCapRequestKey), "");
}

TEST_F(LinuxWriteBuffer, ARequestInFlightIsTheCapInForce) {
    ASSERT_TRUE(wb::setCap(12 * kMiB, kIdleCap));
    // The session has not answered: the request.
    EXPECT_EQ(wb::currentCap(), 12 * kMiB);
    // It answered an older one, or an older one failed: the request.
    ASSERT_EQ(property_set(kCapAppliedKey, "8388608"), 0);
    EXPECT_EQ(wb::currentCap(), 12 * kMiB);
    ASSERT_EQ(property_set(kCapAppliedKey, "error:8388608"), 0);
    EXPECT_EQ(wb::currentCap(), 12 * kMiB);
}

namespace {

int64_t kernelFile() {
    int64_t v = -1;
    if (FILE* f = fopen(kDirtyBytes, "r")) {
        char buf[32] = {};
        if (fgets(buf, sizeof buf, f) && !parseCap(buf, &v)) v = -1;
        fclose(f);
    }
    return v;
}

}  // namespace

TEST_F(LinuxWriteBuffer, AFailedRequestReadsBackAsTheKernelHasIt) {
    // As on Android, where a write that did not take reads back as the file's own value: the loop
    // sees the difference and tries again at its next look.
    ASSERT_TRUE(wb::setCap(12 * kMiB, kIdleCap));
    ASSERT_EQ(property_set(kCapAppliedKey, "error:12582912"), 0);
    EXPECT_EQ(wb::currentCap(), kernelFile());
}

TEST_F(LinuxWriteBuffer, OnceAppliedTheKernelSays) {
    ASSERT_TRUE(wb::setCap(12 * kMiB, kIdleCap));
    ASSERT_EQ(property_set(kCapAppliedKey, "12582912"), 0);
    // The kernel's own file (this machine's here): whatever it holds, or -1 where it cannot be read;
    // never the request just because the keys agree.
    EXPECT_EQ(wb::currentCap(), kernelFile());
}
