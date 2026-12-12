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

// NanoProxyKey.h (W40-D15a, CU-W40-D15-1): persist.thimsy.net.proxy as a URL for Nano's fetches and
// as the environment thimsy-session gives the scraper and the games.
#include <gtest/gtest.h>

#include <map>

#include "NanoProxyKey.h"

using namespace android::netproxy;

TEST(ProxyKey, UrlFromKey) {
    EXPECT_EQ(urlFromKey(""), "");
    EXPECT_EQ(urlFromKey(" \t\n"), "");
    EXPECT_EQ(urlFromKey("10.0.0.2:3128"), "http://10.0.0.2:3128");
    EXPECT_EQ(urlFromKey("proxy.lan"), "http://proxy.lan:8080");
    EXPECT_EQ(urlFromKey(" proxy.lan:81\n"), "http://proxy.lan:81");
    EXPECT_EQ(urlFromKey("http://p:1"), "http://p:1");
    EXPECT_EQ(urlFromKey("[fd00::1]"), "http://[fd00::1]:8080");
    EXPECT_EQ(urlFromKey("[fd00::1]:3128"), "http://[fd00::1]:3128");
}

TEST(ProxyKey, EnvironmentForAProxy) {
    std::map<std::string, std::string> env;
    for (const auto& kv : environmentFor("proxy.lan:3128")) env[kv.first] = kv.second;
    EXPECT_EQ(env["http_proxy"], "http://proxy.lan:3128");
    EXPECT_EQ(env["https_proxy"], "http://proxy.lan:3128");
    EXPECT_EQ(env["HTTPS_PROXY"], "http://proxy.lan:3128");
    EXPECT_EQ(env["no_proxy"], "localhost,127.0.0.1,::1");
    EXPECT_EQ(env["NO_PROXY"], "localhost,127.0.0.1,::1");
    EXPECT_EQ(env.count("HTTP_PROXY"), 0u);   // httpoxy: never set
    EXPECT_EQ(env.size(), 5u);
}

TEST(ProxyKey, NoEnvironmentWithoutAProxyOrForBadText) {
    EXPECT_TRUE(environmentFor("").empty());
    EXPECT_TRUE(environmentFor("  ").empty());
    EXPECT_TRUE(environmentFor("proxy lan").empty());
    EXPECT_TRUE(environmentFor("proxy\nlan").empty());
    EXPECT_TRUE(environmentFor(std::string("proxy\0lan", 9)).empty());
}
