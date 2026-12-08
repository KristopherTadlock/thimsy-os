// Button Remap and Axis Remap through NanoPadRemap.h (C-4a, MENU-A; docs/linux/DECISIONS.md
// CU-MENU-A-5). Nano's pickers used their own parser and writer (gpParseRemap, gpSerializeRemap in
// NanoMenuPS3Menu.cpp) until MENU-A moved them to padremap::parseRemap and serializeRemap, the rules
// gammapad and thimsy-padd read the values by. The old functions are kept here, verbatim, as the
// reference: every value Nano's pickers ever read or wrote must give the same map and the same text,
// so Android's rows show and store exactly what they did. Plain C++: also built and run on the host.

#include <gtest/gtest.h>

#include <stdlib.h>

#include <map>
#include <string>
#include <vector>

#include "NanoPadRemap.h"

using namespace android;

namespace {

// NanoMenuPS3Menu.cpp before MENU-A, verbatim.
std::map<int,int> gpParseRemap(const std::string& s) {
    std::map<int,int> m;
    size_t i = 0;
    while (i < s.size()) {
        size_t comma = s.find(',', i);
        std::string tok = s.substr(i, comma == std::string::npos ? std::string::npos : comma - i);
        size_t colon = tok.find(':');
        if (colon != std::string::npos) {
            long a = strtol(tok.c_str(), nullptr, 0);
            long b = strtol(tok.c_str() + colon + 1, nullptr, 0);
            if (a > 0 || (a == 0 && tok[0] == '0')) m[(int)a] = (int)b;
        }
        if (comma == std::string::npos) break;
        i = comma + 1;
    }
    return m;
}

std::string gpSerializeRemap(const std::map<int,int>& m) {
    std::string out;
    for (const auto& kv : m) {
        if (kv.second < 0 || kv.second == kv.first) continue;   // default / identity = drop
        if (!out.empty()) out += ',';
        out += std::to_string(kv.first); out += ':'; out += std::to_string(kv.second);
    }
    return out;
}

// Values the pickers write, values typed into the Settings tree's text rows, and malformed ones.
const std::vector<std::string>& values() {
    static const std::vector<std::string> v = {
        "",
        "304:305",
        "304:305,305:304",
        "0x130:0x131,0x133:0x134",
        "0:1,1:0",
        "0:3,3:0,1:4,4:1",
        "16:17,17:16",
        "304:-1",
        "304:304",
        "310:311,310:312",              // a later rule for a source replaces the earlier one
        ",304:305,,305:304,",
        " 304:305",                     // leading space: strtol skips it
        " 0:5",                         // 0 written after a space: not the digit 0 first, skipped
        "abc:5",                        // no number: reads 0, not written as 0, skipped
        "-5:7",
        "304",                          // no ':'
        "304:",                         // no target: reads 0
        ":305",
        "304:305x,306:307",
        "07:010",                       // octal, as strtol with base 0 reads it
        "0x13g:5",
        "2147483647:1",
        "304:305:306",
        "  ,  ",
    };
    return v;
}

}  // namespace

TEST(MenuARemap, TheHeaderReadsEveryValueAsThePickerDid) {
    for (const std::string& s : values()) {
        EXPECT_EQ(padremap::parseRemap(s), gpParseRemap(s)) << '"' << s << '"';
    }
}

TEST(MenuARemap, TheHeaderWritesEveryMapAsThePickerDid) {
    for (const std::string& s : values()) {
        const std::map<int, int> m = gpParseRemap(s);
        EXPECT_EQ(padremap::serializeRemap(m), gpSerializeRemap(m)) << '"' << s << '"';
    }
    const std::map<int, int> mixed = {{0, 3}, {1, 1}, {304, -1}, {305, 304}, {9, 10}};
    EXPECT_EQ(padremap::serializeRemap(mixed), gpSerializeRemap(mixed));
    EXPECT_EQ(padremap::serializeRemap(mixed), "0:3,9:10,305:304");
}

// QA_REMAP_SET's edit, on both functions: a target set, then Default (-1) or the source itself erases.
TEST(MenuARemap, APickerEditStoresTheSameText) {
    auto edit = [](std::map<int, int> m, int src, int target) {
        if (target < 0 || target == src) m.erase(src); else m[src] = target;
        return m;
    };
    const std::string stored = "305:304,304:305";
    std::map<int, int> m = padremap::parseRemap(stored);
    EXPECT_EQ(padremap::serializeRemap(edit(m, 307, 308)), "304:305,305:304,307:308");
    EXPECT_EQ(padremap::serializeRemap(edit(m, 304, -1)), "305:304");
    EXPECT_EQ(padremap::serializeRemap(edit(m, 305, 305)), "304:305");
    EXPECT_EQ(padremap::serializeRemap(edit(m, 304, -1)), gpSerializeRemap(edit(gpParseRemap(stored), 304, -1)));
}
