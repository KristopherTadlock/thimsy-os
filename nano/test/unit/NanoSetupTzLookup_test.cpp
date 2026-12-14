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

// NanoSetupTzLookup.h's rules (W40-D9a): the setup wizard's time zone lookup, the same on both builds.
#include <gtest/gtest.h>

#include "NanoSetupTzLookup.h"

using namespace android::tzlookup;

TEST(SetupTzLookup, TheRequestIsTheOldCurlWords) {
    // curl -s --max-time 6 URL: no redirects, no User-Agent of its own.
    const auto r = request(kPrimaryUrl);
    EXPECT_EQ(r.url, "https://ipapi.co/timezone/");
    EXPECT_EQ(r.timeoutSec, 6);
    EXPECT_FALSE(r.followRedirects);
    EXPECT_TRUE(r.userAgent.empty());
    EXPECT_TRUE(r.headers.empty());
    EXPECT_FALSE(r.headOnly);
    EXPECT_TRUE(nanoseam::http::requestAllowed(r));
    EXPECT_STREQ(kFallbackUrl, "http://ip-api.com/line/?fields=timezone");
    EXPECT_TRUE(nanoseam::http::requestAllowed(request(kFallbackUrl)));
}

TEST(SetupTzLookup, AnAnswerIsAZoneOnItsFirstLine) {
    EXPECT_EQ(zoneFrom("America/Los_Angeles\n"), "America/Los_Angeles");
    EXPECT_EQ(zoneFrom("Europe/Berlin"), "Europe/Berlin");
    EXPECT_EQ(zoneFrom("America/Argentina/Buenos_Aires \r\n"), "America/Argentina/Buenos_Aires");
    EXPECT_EQ(zoneFrom("Etc/GMT+5\nsecond line"), "Etc/GMT+5");
    EXPECT_EQ(zoneFrom("America/Port-au-Prince\n"), "America/Port-au-Prince");
}

TEST(SetupTzLookup, AnythingElseIsNoAnswer) {
    EXPECT_EQ(zoneFrom(""), "");
    EXPECT_EQ(zoneFrom("UTC\n"), "");                         // no "/"
    EXPECT_EQ(zoneFrom("<html><body>Too many requests"), "");  // an error page
    EXPECT_EQ(zoneFrom("RateLimited / try later\n"), "");      // a space inside
    EXPECT_EQ(zoneFrom("Europe/Berlin;reboot\n"), "");
    EXPECT_EQ(zoneFrom("\nEurope/Berlin\n"), "");               // only the first line counts
    EXPECT_EQ(zoneFrom(std::string(49, 'a') + "/b"), "");       // too long
    EXPECT_EQ(zoneFrom("a/" + std::string(200, 'b')), "");      // cut at 127, still too long
}

TEST(SetupTzLookup, TheCapLeavesRoomForALine) {
    EXPECT_GE(kCapBytes, 128);
    EXPECT_EQ(kMaxIdLength, 48u);
}
