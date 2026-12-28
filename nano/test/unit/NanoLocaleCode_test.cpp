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

// nano/NanoLocaleCode.h: persist.sys.locale to the code of Nano's translation file, for the menu, the
// CPU Quick Menu and a game's LANG on Linux.

#include "NanoLocaleCode.h"

#include <gtest/gtest.h>

using android::nanolocale::i18nCodeForLocale;
using android::nanolocale::localeListFor;
using android::nanolocale::namesChoice;
using android::nanolocale::regionOf;
using android::nanolocale::subtags;
using android::nanolocale::themeLocale;

TEST(LocaleCode, TheLanguageIsTheFilesName) {
    EXPECT_EQ(i18nCodeForLocale("en-US"), "en");
    EXPECT_EQ(i18nCodeForLocale(""), "en");
    EXPECT_EQ(i18nCodeForLocale("es-ES"), "es");
    EXPECT_EQ(i18nCodeForLocale("es"), "es");
    EXPECT_EQ(i18nCodeForLocale("pt-BR"), "pt");
    EXPECT_EQ(i18nCodeForLocale("JA-JP"), "ja");
    EXPECT_EQ(i18nCodeForLocale("es_ES"), "es");        // the POSIX spelling too
    EXPECT_EQ(i18nCodeForLocale("id-ID"), "id");        // no translation: the caller shows English
    EXPECT_EQ(i18nCodeForLocale("sr-Latn-RS"), "sr");
}

TEST(LocaleCode, AndroidsOlderSpellings) {
    EXPECT_EQ(i18nCodeForLocale("iw-IL"), "he");
    EXPECT_EQ(i18nCodeForLocale("he-IL"), "he");
    EXPECT_EQ(i18nCodeForLocale("no-NO"), "nb");
    EXPECT_EQ(i18nCodeForLocale("nb-NO"), "nb");
}

// Chinese: the script where one is written, else the region.
TEST(LocaleCode, ChineseIsSplitByScriptThenRegion) {
    EXPECT_EQ(i18nCodeForLocale("zh"), "zh-cn");
    EXPECT_EQ(i18nCodeForLocale("zh-CN"), "zh-cn");
    EXPECT_EQ(i18nCodeForLocale("zh-SG"), "zh-cn");
    EXPECT_EQ(i18nCodeForLocale("zh-TW"), "zh-tw");
    EXPECT_EQ(i18nCodeForLocale("zh-HK"), "zh-tw");
    EXPECT_EQ(i18nCodeForLocale("zh-MO"), "zh-tw");
    EXPECT_EQ(i18nCodeForLocale("zh-Hant"), "zh-tw");
    EXPECT_EQ(i18nCodeForLocale("zh-Hant-TW"), "zh-tw");
    EXPECT_EQ(i18nCodeForLocale("zh-Hant-HK"), "zh-tw");
    EXPECT_EQ(i18nCodeForLocale("zh-Hant-CN"), "zh-tw");
    EXPECT_EQ(i18nCodeForLocale("zh-Hans-CN"), "zh-cn");
    EXPECT_EQ(i18nCodeForLocale("zh-Hans-HK"), "zh-cn");
    EXPECT_EQ(i18nCodeForLocale("zh-Hans-MO"), "zh-cn");
}

// The code names a translation file: no path, no empty language.
TEST(LocaleCode, OnlyAPlainLanguageComesThrough) {
    EXPECT_EQ(i18nCodeForLocale("../../etc/passwd"), "en");
    EXPECT_EQ(i18nCodeForLocale("-ES"), "en");
    EXPECT_EQ(i18nCodeForLocale("_ES"), "en");
    EXPECT_EQ(i18nCodeForLocale("e-ES"), "en");
    EXPECT_EQ(i18nCodeForLocale("english-US"), "en");
}

TEST(LocaleCode, Subtags) {
    EXPECT_EQ(subtags("zh-Hant-TW"), (std::vector<std::string>{"zh", "hant", "tw"}));
    EXPECT_EQ(subtags("es_ES"), (std::vector<std::string>{"es", "es"}));
    EXPECT_EQ(subtags("de--DE-"), (std::vector<std::string>{"de", "de"}));
    EXPECT_TRUE(subtags("").empty());
}

TEST(LocaleCode, TheRegion) {
    EXPECT_EQ(regionOf("en-GB"), "GB");
    EXPECT_EQ(regionOf("pt-BR"), "BR");
    EXPECT_EQ(regionOf("es_ES"), "ES");
    EXPECT_EQ(regionOf("es-419"), "419");
    EXPECT_EQ(regionOf("zh-Hant-TW"), "TW");    // after a script
    EXPECT_EQ(regionOf("zh-Hans-CN"), "CN");
    EXPECT_EQ(regionOf("sr-Latn-RS"), "RS");
    EXPECT_EQ(regionOf("ca-ES-valencia"), "ES");
    EXPECT_EQ(regionOf("sr-Latn"), "");
    EXPECT_EQ(regionOf("de"), "");
    EXPECT_EQ(regionOf(""), "");
}

// Android's Regional preferences add an extension: "mu" and "celsius" are no regions.
TEST(LocaleCode, AnExtensionIsNoRegion) {
    EXPECT_EQ(regionOf("en-GB-u-mu-celsius"), "GB");
    EXPECT_EQ(regionOf("en-US-u-fw-mon-mu-celsius"), "US");
    EXPECT_EQ(regionOf("zh-Hant-TW-u-fw-mon"), "TW");
    EXPECT_EQ(regionOf("es-419-u-mu-celsius"), "419");
    EXPECT_EQ(regionOf("de-u-mu-celsius"), "");
    EXPECT_EQ(i18nCodeForLocale("en-GB-u-mu-celsius"), "en");
    EXPECT_EQ(i18nCodeForLocale("zh-Hant-TW-u-fw-mon"), "zh-tw");
    EXPECT_TRUE(namesChoice("en-GB-u-mu-celsius", "en"));   // picked again, the stored value stays whole
}

// System Language picked again: the region the player has stays.
TEST(LocaleCode, TheSameLanguageKeepsItsRegion) {
    EXPECT_TRUE(namesChoice("en-GB", "en"));
    EXPECT_TRUE(namesChoice("es-MX", "es"));
    EXPECT_TRUE(namesChoice("pt-PT", "pt"));
    EXPECT_TRUE(namesChoice("zh-HK", "zh-tw"));
    EXPECT_TRUE(namesChoice("zh-Hans-SG", "zh-cn"));
    EXPECT_TRUE(namesChoice("iw-IL", "he"));
    EXPECT_FALSE(namesChoice("en-GB", "es"));      // another language is stored with its own region
    EXPECT_FALSE(namesChoice("zh-HK", "zh-cn"));   // and so is the other Chinese
}

// What only falls back to English is not English chosen: it is stored as en-US.
TEST(LocaleCode, EnglishByFallbackIsNoChoice) {
    EXPECT_FALSE(namesChoice("", "en"));
    EXPECT_FALSE(namesChoice("-", "en"));
    EXPECT_FALSE(namesChoice("e-ES", "en"));
    EXPECT_FALSE(namesChoice("id-ID", "en"));      // a language Nano has no translation for
}

// An ES-DE theme knows Chinese as zh_TW and zh_CN only; every other language keeps its region.
TEST(LocaleCode, TheThemesChineseIsTheMenus) {
    for (const char* l : {"zh-TW", "zh-HK", "zh-MO", "zh-Hant-TW", "zh-Hant-HK"}) EXPECT_EQ(themeLocale(l), "zh_TW") << l;
    for (const char* l : {"zh", "zh-CN", "zh-SG", "zh-Hans-CN", "zh-Hans-HK"}) EXPECT_EQ(themeLocale(l), "zh_CN") << l;
    EXPECT_EQ(themeLocale("en-GB"), "en_GB");
    EXPECT_EQ(themeLocale("pt_PT"), "pt_PT");
    EXPECT_EQ(themeLocale("id-ID"), "id_ID");   // a language only the theme has
    EXPECT_EQ(themeLocale(""), "en_US");
}

// A theme with several Englishes or Portugueses gets the player's own.
TEST(LocaleCode, TheThemesLocaleIsLanguageAndRegion) {
    EXPECT_EQ(themeLocale("en-GB-u-mu-celsius"), "en_GB");
    EXPECT_EQ(themeLocale("pt-PT-u-fw-mon"), "pt_PT");
    EXPECT_EQ(themeLocale("zh-Hant-TW-u-mu-celsius"), "zh_TW");
    EXPECT_EQ(themeLocale("pt-BR"), "pt_BR");
    EXPECT_EQ(themeLocale("es-419"), "es_419");
    EXPECT_EQ(themeLocale("sr-Latn-RS"), "sr_RS");
    EXPECT_EQ(themeLocale("de"), "de");
    EXPECT_EQ(themeLocale("de-u-mu-celsius"), "de");
}

// Android's list after a pick of System Language: the picked language first, the player's others after it.
TEST(LocaleList, ThePickedLanguageComesFirst) {
    EXPECT_EQ(localeListFor("en-US", "de-DE"), "de-DE,en-US");
    EXPECT_EQ(localeListFor("en-GB,fr-FR", "de-DE"), "de-DE,en-GB,fr-FR");
}

TEST(LocaleList, AListThatStartsWithItStays) {
    EXPECT_EQ(localeListFor("de-DE,en-US", "de-DE"), "de-DE,en-US");
    EXPECT_EQ(localeListFor("en-GB,de-DE", "en-US"), "en-GB,de-DE");   // the player's region
    EXPECT_EQ(localeListFor("iw-IL,en-US", "he-IL"), "iw-IL,en-US");   // the older spelling
}

TEST(LocaleList, ALanguageFurtherDownMovesUpAndIsNotDoubled) {
    EXPECT_EQ(localeListFor("en-GB,fr-FR,de-DE", "de-DE"), "de-DE,en-GB,fr-FR");
    EXPECT_EQ(localeListFor("en-GB,de-AT,fr-FR", "de-DE"), "de-AT,en-GB,fr-FR");   // with the player's region
    EXPECT_EQ(localeListFor("fr-FR,de-AT,de-CH", "de-DE"), "de-AT,fr-FR,de-CH");   // both are the player's
}

TEST(LocaleList, TheTwoChineseAreTwoLanguages) {
    EXPECT_EQ(localeListFor("zh-Hans-CN,en-US", "zh-TW"), "zh-TW,zh-Hans-CN,en-US");
    EXPECT_EQ(localeListFor("zh-Hans-CN,zh-Hant-HK", "zh-TW"), "zh-Hant-HK,zh-Hans-CN");
    EXPECT_EQ(localeListFor("zh-Hant-TW,en-US", "zh-TW"), "zh-Hant-TW,en-US");
}

// Never set: Android takes persist.sys.locale, and writes the list itself when it needs one.
TEST(LocaleList, AnEmptyListStaysEmpty) {
    EXPECT_EQ(localeListFor("", "de-DE"), "");
    EXPECT_EQ(localeListFor("en-US", ""), "en-US");   // nothing picked
}

// A language Nano has no translation for shows English in Nano, but is not English.
TEST(LocaleList, AnotherLanguageIsNotTakenForEnglish) {
    EXPECT_EQ(localeListFor("id-ID", "en-US"), "en-US,id-ID");
}
