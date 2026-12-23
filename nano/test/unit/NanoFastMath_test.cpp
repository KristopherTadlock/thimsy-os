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

// The checks that must refuse "nan" and "inf" in a file or a setting. gammaos-nano is built with
// -ffast-math, under which v == v is always true, so they look at a number's bits. This file runs
// twice: with the other unit tests, and built -O2 -ffast-math as Nano is (gammaos_nano_json_fastmath_tests,
// and the host Makefile's FASTMATH_PROGRAMS). The numbers come from text, as they do in Nano, so the
// compiler cannot work the answers out beforehand.

#include <stdlib.h>

#include <gtest/gtest.h>

#include "NanoJson.h"
#include "NanoMonitorPolicy.h"
#include "shade/GlobalShaderModel.h"

TEST(NanoFastMath, JsonNumberTests) {
    for (const char* s : {"nan", "-nan"}) {
        EXPECT_TRUE(android::njson::isNaN(strtod(s, nullptr))) << s;
        EXPECT_TRUE(android::njson::nonFinite(strtod(s, nullptr))) << s;
    }
    for (const char* s : {"inf", "-inf", "1e999", "-1e999"}) {
        EXPECT_FALSE(android::njson::isNaN(strtod(s, nullptr))) << s;
        EXPECT_TRUE(android::njson::nonFinite(strtod(s, nullptr))) << s;
    }
    for (const char* s : {"0", "-1.5", "1e308"}) {
        EXPECT_FALSE(android::njson::isNaN(strtod(s, nullptr))) << s;
        EXPECT_FALSE(android::njson::nonFinite(strtod(s, nullptr))) << s;
    }
}

TEST(NanoFastMath, ShaderNumbersAreFinite) {
    for (const char* s : {"nan", "-nan", "inf", "-inf", "1e999", "-1e999"}) {
        EXPECT_FALSE(gs_finite(strtof(s, nullptr))) << s;
        int ok = 1;
        EXPECT_TRUE(gs_parse_float(s, &ok) == 0.0f) << s;
        EXPECT_EQ(0, ok) << s;
    }
    for (const char* s : {"0", "-1.5", "3e38"}) EXPECT_TRUE(gs_finite(strtof(s, nullptr))) << s;
    int ok = 0;
    EXPECT_TRUE(gs_parse_float("1.5", &ok) == 1.5f);
    EXPECT_EQ(1, ok);
}

TEST(NanoFastMath, MonitorRatesAreFinite) {
    android::monpolicy::Mode m;
    for (const char* hz : {"nan", "-nan", "inf", "-inf", "1e999", "0", "1001"})
        EXPECT_FALSE(android::monpolicy::of("1920", "1080", hz, &m)) << hz;
    ASSERT_TRUE(android::monpolicy::of("1920", "1080", "60", &m));
    EXPECT_TRUE(m.hz == 60.0f);
}
