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

// The system's locale (persist.sys.locale: "en-US", "zh-Hant-TW", "iw-IL", ...) to the code of Nano's
// translation file for it ("en", "zh-tw", "he"): the one reading of it, for the menu
// (nanoInitLocaleFromSystem), the CPU Quick Menu and nano-rescue (NanoRescueText.cpp) and the language
// a game gets on Linux (platform/linux/Launcher.cpp posixLocale), so all of them speak one language
// (CU-GROUP-W40-4). Header-only and free of the platform.
#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace android {
namespace nanolocale {

// The subtags of a locale, lower-cased ("zh-Hant-TW": zh, hant, tw; "es_ES": es, es). Empty subtags
// are dropped.
inline std::vector<std::string> subtags(const std::string& locale) {
    std::vector<std::string> out(1);
    for (char c : locale) {
        if (c == '-' || c == '_') out.emplace_back();
        else out.back() += (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    out.erase(std::remove(out.begin(), out.end(), std::string()), out.end());
    return out;
}

// The region of a locale, in capitals ("en-GB": GB, "zh-Hant-TW": TW, "es-419": 419), "" when it names
// none. Android's Regional preferences (temperature, first day of the week) follow the region as an
// extension, "en-GB-u-mu-celsius": what comes after a subtag of one letter is no region.
inline std::string regionOf(const std::string& locale) {
    const std::vector<std::string> tags = subtags(locale);
    for (size_t i = 1; i < tags.size() && tags[i].size() > 1; i++) {
        const bool letters = tags[i].find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos;
        const bool digits = tags[i].find_first_not_of("0123456789") == std::string::npos;
        if (!(letters && tags[i].size() == 2) && !(digits && tags[i].size() == 3)) continue;   // a script
        std::string region = tags[i];
        for (char& c : region) if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        return region;
    }
    return std::string();
}

// Whether Chinese with these subtags is the traditional script: the script subtag says so where there
// is one, whatever the region ("zh-Hans-HK" is simplified), else the regions that write it.
inline bool traditionalChinese(const std::vector<std::string>& tags) {
    auto has = [&tags](const char* want) { return std::find(tags.begin(), tags.end(), want) != tags.end(); };
    if (has("hant")) return true;
    if (has("hans")) return false;
    return has("tw") || has("hk") || has("mo");
}

// The code: the language, Android's older spellings read as the new ones (iw, no), Chinese split by
// script. It names a file, so only a plain language code comes through, never a path; empty and anything
// else is English. A language Nano has no translation for keeps its own code: the caller's English.
inline std::string i18nCodeForLocale(const std::string& persistSysLocale) {
    if (!persistSysLocale.empty() && (persistSysLocale[0] == '-' || persistSysLocale[0] == '_'))
        return "en";   // a region with no language names no language
    const std::vector<std::string> tags = subtags(persistSysLocale);
    const std::string lang = tags.empty() ? std::string() : tags[0];
    if (lang.size() < 2 || lang.size() > 3 ||
        lang.find_first_not_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos)
        return "en";
    if (lang == "iw") return "he";
    if (lang == "no") return "nb";
    if (lang == "zh") return traditionalChinese(tags) ? "zh-tw" : "zh-cn";
    return lang;
}

// Whether a stored locale already means this choice of System Language (i18nCodeForLocale's code), so
// choosing the language again keeps the region the player has ("en-GB" for English, "es-MX" for
// Spanish, "zh-HK" for Traditional Chinese). Nothing stored, and what only falls back to English,
// is not a choice.
inline bool namesChoice(const std::string& stored, const std::string& code) {
    if (i18nCodeForLocale(stored) != code) return false;
    const std::vector<std::string> tags = subtags(stored);
    return code != "en" || (!tags.empty() && tags[0] == "en");
}

// Android's list of languages (Settings.System system_locales: "en-GB,fr-FR"; the first one Android has is
// the apps') once `picked` was chosen as System Language. A list that starts with that language stays, its
// region included. Else the player's own entry for it moves to the front, or `picked` is put there when
// there is none; the others keep their order. An empty list stays empty: Android then takes persist.sys.locale.
inline std::string localeListFor(const std::string& list, const std::string& picked) {
    std::vector<std::string> tags(1);
    for (char c : list) {
        if (c == ',') tags.emplace_back();
        else tags.back() += c;
    }
    tags.erase(std::remove(tags.begin(), tags.end(), std::string()), tags.end());
    if (tags.empty() || picked.empty()) return list;
    const std::string code = i18nCodeForLocale(picked);
    const auto own = std::find_if(tags.begin(), tags.end(),
                                  [&code](const std::string& tag) { return namesChoice(tag, code); });
    if (own == tags.begin()) return list;
    if (own == tags.end()) tags.insert(tags.begin(), picked);
    else std::rotate(tags.begin(), own, own + 1);
    std::string out;
    for (const std::string& tag : tags) out += (out.empty() ? "" : ",") + tag;
    return out;
}

// The locale as an ES-DE theme names its languages ("en_GB", "zh_TW"). ES-DE has two Chinese ones, told
// apart by region alone, so every Chinese tag becomes the one Nano's own texts are in: "zh-Hant-TW" and
// "zh-HK" match neither, and the theme would take the first Chinese it declares. Language and region only,
// or "en-GB-u-mu-celsius" would match no English and get the first one. Nothing stored is en_US.
inline std::string themeLocale(const std::string& locale) {
    const std::string code = i18nCodeForLocale(locale);
    if (code == "zh-tw") return "zh_TW";
    if (code == "zh-cn") return "zh_CN";
    const std::vector<std::string> tags = subtags(locale);
    if (tags.empty()) return "en_US";
    const std::string region = regionOf(locale);
    return region.empty() ? tags[0] : tags[0] + "_" + region;
}

}  // namespace nanolocale
}  // namespace android
