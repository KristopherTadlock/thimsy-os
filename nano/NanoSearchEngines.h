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

// The Internet Search engines (CU-BROWSER): shared by Nano's Network rows and, on Linux, the
// launcher, which hands the chosen engine's query template and home to the browser
// (THIMSY_SEARCH_URL / THIMSY_HOME_URL) so its address bar searches the same engine. Pure: the
// caller reads persist.gammaos.nano.search_engine and asks by key; unknown or empty is Google,
// as before the table moved here.
#pragma once

#include <cstring>

namespace android {
namespace nanosearch {

struct Engine { const char* key; const char* label; const char* query; const char* home; };

inline constexpr Engine kEngines[] = {
    { "google",     "Google",     "https://www.google.com/search?q=%s",           "https://www.google.com"     },
    { "bing",       "Bing",       "https://www.bing.com/search?q=%s",             "https://www.bing.com"       },
    { "duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q=%s",                 "https://duckduckgo.com"     },
    { "brave",      "Brave",      "https://search.brave.com/search?q=%s",         "https://search.brave.com"   },
    { "startpage",  "Startpage",  "https://www.startpage.com/sp/search?query=%s", "https://www.startpage.com"  },
    { "ecosia",     "Ecosia",     "https://www.ecosia.org/search?q=%s",           "https://www.ecosia.org"     },
};
inline constexpr int kEngineCount = (int)(sizeof(kEngines) / sizeof(kEngines[0]));

inline const Engine& engineFor(const char* key) {
    if (key)
        for (const Engine& e : kEngines)
            if (!std::strcmp(key, e.key)) return e;
    return kEngines[0];
}

}  // namespace nanosearch
}  // namespace android
