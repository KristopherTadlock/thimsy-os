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

// System Language stored and followed (NanoMenuStrings.cpp) against the property shims and the host's
// record-only shell gate: the player's region, a language that could not be stored, and one changed
// by someone else while Nano was hidden.

#include <string>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "NanoMenuStrings.h"
#include "headless_test_util.h"
#include "platform/host/HostControl.h"
#include "platform/host/ShellGateHost.h"

using namespace android;
using namespace nanohost;
using headless_test::TmpDir;

namespace {

class MenuLocaleTest : public ::testing::Test {
 protected:
    void SetUp() override {
        resetForTest();
        nanocompat::InitOptions o;
        o.persistFile = dir / "persist.props";
        o.runDir = dir / "run";
        o.watch = false;
        std::string err;
        ASSERT_TRUE(nanocompat::init(o, &err)) << err;
        events = dir / "events.jsonl";
        ASSERT_TRUE(openEvents(events));
        shell::setRules({}, 0);   // every command "succeeds"
    }
    void TearDown() override {
        shell::setRules({}, 127);
        resetForTest();
    }
    // Nano started with this system language.
    void startWith(const char* locale) {
        ASSERT_EQ(property_set("persist.sys.locale", locale), 0);
        nanoInitLocaleFromSystem();
    }
    std::string log() { return headless_test::readFile(events); }
    bool stored(const std::string& locale) {
        return log().find("\"cmd\":" + jsonQuote("setprop persist.sys.locale " + locale)) != std::string::npos;
    }

    TmpDir dir;
    std::string events;
};

}  // namespace

TEST_F(MenuLocaleTest, TheSameLanguageIsNotStoredAgain) {
    startWith("en-GB");
    ASSERT_EQ(nanoGetLocale(), LOCALE_EN);
    EXPECT_TRUE(nanoApplyLocaleToSystem());
    EXPECT_EQ(log().find("setprop"), std::string::npos);   // still en-GB
    EXPECT_FALSE(nanoFollowSystemLocale());
}

TEST_F(MenuLocaleTest, AnotherLanguageIsStoredWithItsRegion) {
    startWith("en-GB");
    nanoSetLocale(LOCALE_DE);
    EXPECT_TRUE(nanoApplyLocaleToSystem());
    EXPECT_TRUE(stored("de-DE"));
    nanoSetLocale(LOCALE_ZH_TW);
    EXPECT_TRUE(nanoApplyLocaleToSystem());
    EXPECT_TRUE(stored("zh-TW"));
}

TEST_F(MenuLocaleTest, ALanguageThatCannotBeStoredIsTold) {
    startWith("en-US");
    shell::setRules({}, 1);
    nanoSetLocale(LOCALE_DE);
    EXPECT_FALSE(nanoApplyLocaleToSystem());
}

TEST_F(MenuLocaleTest, ALanguageChangedElsewhereIsFollowed) {
    startWith("en-US");
    EXPECT_FALSE(nanoFollowSystemLocale());   // nothing changed
    ASSERT_EQ(property_set("persist.sys.locale", "fr-CA"), 0);
    EXPECT_TRUE(nanoFollowSystemLocale());
    EXPECT_EQ(nanoGetLocale(), LOCALE_FR);
    EXPECT_FALSE(nanoFollowSystemLocale());   // once
}
