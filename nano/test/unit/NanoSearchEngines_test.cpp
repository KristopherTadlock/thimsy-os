// NanoSearchEngines: the Internet Search engines (CU-BROWSER), which Nano's rows and Linux's launcher read.
#include <gtest/gtest.h>

#include <cstring>
#include <set>
#include <string>

#include "NanoSearchEngines.h"

using namespace android::nanosearch;

namespace {
bool starts(const char* s, const char* p) { return std::strncmp(s, p, std::strlen(p)) == 0; }
}  // namespace

TEST(NanoSearchEngines, EachKeyIsItsOwnEngine) {
    struct { const char* key; const char* label; const char* query; const char* home; } want[] = {
        {"google", "Google", "https://www.google.com/search?q=%s", "https://www.google.com"},
        {"bing", "Bing", "https://www.bing.com/search?q=%s", "https://www.bing.com"},
        {"duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q=%s", "https://duckduckgo.com"},
        {"brave", "Brave", "https://search.brave.com/search?q=%s", "https://search.brave.com"},
        {"startpage", "Startpage", "https://www.startpage.com/sp/search?query=%s", "https://www.startpage.com"},
        {"ecosia", "Ecosia", "https://www.ecosia.org/search?q=%s", "https://www.ecosia.org"},
    };
    EXPECT_EQ(kEngineCount, 6);
    for (const auto& w : want) {
        const Engine& e = engineFor(w.key);
        EXPECT_STREQ(e.key, w.key);
        EXPECT_STREQ(e.label, w.label);
        EXPECT_STREQ(e.query, w.query);
        EXPECT_STREQ(e.home, w.home);
    }
}

TEST(NanoSearchEngines, AnythingElseIsGoogle) {
    for (const char* key : {static_cast<const char*>(nullptr), "", "unknown", "BING", "bing "})
        EXPECT_STREQ(engineFor(key).key, "google") << (key ? key : "null");
}

TEST(NanoSearchEngines, EveryEngineHasOnePlaceForTheWords) {
    std::set<std::string> keys;
    for (const Engine& e : kEngines) {
        EXPECT_TRUE(keys.insert(e.key).second) << e.key;
        const char* percent = std::strchr(e.query, '%');
        ASSERT_NE(percent, nullptr) << e.key;
        EXPECT_EQ(percent[1], 's') << e.key;
        EXPECT_EQ(std::strchr(percent + 1, '%'), nullptr) << e.key;
        EXPECT_TRUE(starts(e.query, "https://")) << e.key;
        EXPECT_TRUE(starts(e.home, "https://")) << e.key;
        EXPECT_EQ(std::strchr(e.home, '%'), nullptr) << e.key;
    }
}
