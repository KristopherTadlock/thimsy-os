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
// by someone else while Nano was hidden. With the firmware's SystemLocale: Android's own list of languages.

#include <string>

#include <cutils/properties.h>
#include <gtest/gtest.h>
#include <nanocompat/nanocompat.h>

#include "NanoMenuStrings.h"
#include "headless_test_util.h"
#include "platform/firmware/SystemLocale.h"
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
        ASSERT_EQ(property_set("sys.boot_completed", "1"), 0);
    }
    void TearDown() override {
        EXPECT_TRUE(nanofirmware::finishLanguageList(20000));   // no worker into the next test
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
    // Android's list of languages as `settings get` prints it; the other commands answer `status`.
    void androidList(const std::string& printed, int status = 0) {
        shell::Rule get;
        get.match = kGet;
        get.exact = true;
        get.out = printed;
        shell::setRules({get}, status);
    }
    // Every command the gate saw that starts so (its events quote the whole command).
    size_t ran(const std::string& start) {
        const std::string l = log(), want = "\"cmd\":\"" + start;
        size_t n = 0;
        for (size_t at = l.find(want); at != std::string::npos; at = l.find(want, at + 1)) n++;
        return n;
    }
    bool listStored(const std::string& list) {
        return log().find("\"cmd\":" + jsonQuote("settings put system system_locales '" + list + "' 2>/dev/null")) !=
               std::string::npos;
    }
    void pick(NanoLocale locale) {
        nanoSetLocale(locale);
        EXPECT_TRUE(nanoApplyLocaleToSystem());
        EXPECT_TRUE(nanofirmware::finishLanguageList(20000));
    }

    static constexpr const char* kGet = "settings get system system_locales 2>/dev/null";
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

// The font's face is chosen by it (NanoCjkFace.h): the two Chinese ones are told apart.
TEST_F(MenuLocaleTest, TheCodeIsTheTranslationFiles) {
    startWith("zh-Hant-HK");
    EXPECT_STREQ(nanoLocaleCode(), "zh-tw");
    nanoSetLocale(LOCALE_ZH_CN);
    EXPECT_STREQ(nanoLocaleCode(), "zh-cn");
    nanoSetLocale(LOCALE_JA);
    EXPECT_STREQ(nanoLocaleCode(), "ja");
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

// Android's own list, once it is set, is what its apps read.
TEST_F(MenuLocaleTest, AndroidsListGetsThePickedLanguageFirst) {
    startWith("en-GB");
    androidList("en-GB,fr-FR\n");
    pick(LOCALE_DE);
    EXPECT_TRUE(stored("de-DE"));
    EXPECT_TRUE(listStored("de-DE,en-GB,fr-FR")) << log();
}

TEST_F(MenuLocaleTest, AListThatWasNeverSetIsLeftToAndroid) {
    startWith("en-US");
    androidList("null\n");
    pick(LOCALE_DE);
    EXPECT_TRUE(stored("de-DE"));
    EXPECT_EQ(ran("settings get"), 1u);
    EXPECT_EQ(ran("settings put"), 0u) << log();
}

TEST_F(MenuLocaleTest, AListThatStartsWithTheLanguageStays) {
    startWith("de-DE");
    androidList("en-GB,de-DE\n");
    pick(LOCALE_EN);
    EXPECT_TRUE(stored("en-US"));
    EXPECT_EQ(ran("settings put"), 0u) << log();
}

// A language an earlier version stored without the list: choosing it again cures it.
TEST_F(MenuLocaleTest, TheSameLanguageAgainBringsTheListInLine) {
    startWith("de-DE");
    androidList("en-US\n");
    pick(LOCALE_DE);
    EXPECT_EQ(ran("setprop"), 0u);
    EXPECT_TRUE(listStored("de-DE,en-US")) << log();
}

// A list that cannot be read is not written over.
TEST_F(MenuLocaleTest, AListThatCannotBeReadIsLeft) {
    startWith("en-US");
    shell::Rule prop, get;
    prop.match = "setprop ";
    get.match = kGet;
    get.status = 20;
    shell::setRules({prop, get}, 0);
    pick(LOCALE_DE);
    EXPECT_EQ(ran("settings get"), 1u);
    EXPECT_EQ(ran("settings put"), 0u) << log();
}

// One that cannot be stored leaves Nano's language as it was picked.
TEST_F(MenuLocaleTest, AListThatCannotBeStoredKeepsNanosLanguage) {
    startWith("de-DE");   // stored already, so only the list is written
    androidList("en-US\n", 1);
    pick(LOCALE_DE);
    EXPECT_EQ(ran("settings put"), 1u);
    EXPECT_EQ(nanoGetLocale(), LOCALE_DE);
}

TEST_F(MenuLocaleTest, ALanguageThatWasNotStoredLeavesTheList) {
    startWith("en-US");
    androidList("en-US\n", 1);
    nanoSetLocale(LOCALE_DE);
    EXPECT_FALSE(nanoApplyLocaleToSystem());
    EXPECT_TRUE(nanofirmware::finishLanguageList(20000));
    EXPECT_EQ(ran("settings"), 0u) << log();
}

// The list's text comes from a setting: it stays one word.
TEST_F(MenuLocaleTest, TheListNeverRunsAsACommand) {
    startWith("en-US");
    androidList("en-US;reboot\n");
    pick(LOCALE_DE);
    EXPECT_TRUE(listStored("de-DE,en-US;reboot")) << log();
}

// The setup wizard is there before Android's settings: the list waits for them, the latest pick counts, and
// a restart does not wait for what cannot be written.
TEST_F(MenuLocaleTest, TheListWaitsForAndroid) {
    startWith("en-US");
    androidList("en-US\n");
    ASSERT_EQ(property_set("sys.boot_completed", "0"), 0);
    nanoSetLocale(LOCALE_FR);
    EXPECT_TRUE(nanoApplyLocaleToSystem());
    nanoSetLocale(LOCALE_DE);
    EXPECT_TRUE(nanoApplyLocaleToSystem());
    EXPECT_FALSE(nanofirmware::finishLanguageList(20000));
    EXPECT_EQ(ran("settings"), 0u) << log();
    ASSERT_EQ(property_set("sys.boot_completed", "1"), 0);
    EXPECT_TRUE(nanofirmware::finishLanguageList(20000));
    EXPECT_EQ(ran("settings put"), 1u) << log();
    EXPECT_TRUE(listStored("de-DE,en-US")) << log();
}
