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
// (CU-GROUP-W40-4). Free of the platform. The code is Rust: rust/crates/nano-core/src/locale_code.rs.
#pragma once

#include <algorithm>
#include <string>
#include <vector>

#include "NanoFfiCall.h"

namespace android {
namespace nanolocale {

// The subtags of a locale, lower-cased ("zh-Hant-TW": zh, hant, tw; "es_ES": es, es). Empty subtags
// are dropped.
inline std::vector<std::string> subtags(const std::string& locale) {
    return nanoffi::call<std::vector<std::string>>(nano_ffi_locale_subtags, locale);
}

// The region of a locale, in capitals ("en-GB": GB, "zh-Hant-TW": TW, "es-419": 419), "" when it names
// none. Android's Regional preferences (temperature, first day of the week) follow the region as an
// extension, "en-GB-u-mu-celsius": what comes after a subtag of one letter is no region.
inline std::string regionOf(const std::string& locale) {
    return nanoffi::call<std::string>(nano_ffi_locale_region, locale);
}

// The code: the language, Android's older spellings read as the new ones (iw, no), Chinese split by
// script: the script subtag says which where there is one, whatever the region ("zh-Hans-HK" is
// simplified), else the regions that write the traditional one. It names a file, so only a plain
// language code comes through, never a path; empty and anything else is English. A language Nano has no
// translation for keeps its own code: the caller's English.
inline std::string i18nCodeForLocale(const std::string& persistSysLocale) {
    return nanoffi::call<std::string>(nano_ffi_locale_code, persistSysLocale);
}

// Whether a stored locale already means this choice of System Language (i18nCodeForLocale's code), so
// choosing the language again keeps the region the player has ("en-GB" for English, "es-MX" for
// Spanish, "zh-HK" for Traditional Chinese). Nothing stored, and what only falls back to English,
// is not a choice.
inline bool namesChoice(const std::string& stored, const std::string& code) {
    return nanoffi::call<bool>(nano_ffi_locale_names_choice, stored, code);
}

// Android's list of languages (Settings.System system_locales: "en-GB,fr-FR"; the first one Android has is
// the apps') once `picked` was chosen as System Language. A list that starts with that language stays, its
// region included. Else the player's own entry for it moves to the front, or `picked` is put there when
// there is none; the others keep their order. An empty list stays empty: Android then takes persist.sys.locale.
inline std::string localeListFor(const std::string& list, const std::string& picked) {
    return nanoffi::call<std::string>(nano_ffi_locale_list, list, picked);
}

// The locale as an ES-DE theme names its languages ("en_GB", "zh_TW"). ES-DE has two Chinese ones, told
// apart by region alone, so every Chinese tag becomes the one Nano's own texts are in: "zh-Hant-TW" and
// "zh-HK" match neither, and the theme would take the first Chinese it declares. Language and region only,
// or "en-GB-u-mu-celsius" would match no English and get the first one. Nothing stored is en_US.
inline std::string themeLocale(const std::string& locale) {
    return nanoffi::call<std::string>(nano_ffi_locale_theme, locale);
}

}  // namespace nanolocale
}  // namespace android
