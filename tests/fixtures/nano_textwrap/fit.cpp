// Runs Nano's description wrap (NanoTextWrap: wrap, clip, descLineCap, as drawDesc uses them) on
// texts measured with a table of glyph advances, for tests/unit/test_text_fit.py.
//
// usage: fit CASES_FILE. The file (UTF-8): a line "<n>", n lines "<code point> <advance px>", then
// one case a line: "<maxW> <screen W> <screen H> <first baseline> <line height> <descent>\t<text>".
// Prints one line a case: "<lines needed> <line cap> <lines shown> <widest shown line px>".
// Exits 2 on a code point the table lacks.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

#include "NanoTextWrap.h"

using namespace android;

static std::map<uint32_t, float> sAdvance;

static float measure(const std::string& s) {
    float w = 0;
    for (size_t k = 0; k < s.size();) {
        const unsigned char b = (unsigned char)s[k];
        size_t len = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (k + len > s.size()) len = s.size() - k;
        uint32_t cp = len == 1 ? b : (uint32_t)(b & (0x7F >> len));
        for (size_t j = 1; j < len; j++) cp = (cp << 6) | ((unsigned char)s[k + j] & 0x3F);
        k += len;
        const auto it = sAdvance.find(cp);
        if (it == sAdvance.end()) {
            fprintf(stderr, "no advance for U+%04X\n", cp);
            exit(2);
        }
        w += it->second;
    }
    return w;
}

int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: fit CASES_FILE\n");
        return 1;
    }
    std::ifstream in(argv[1], std::ios::binary);
    std::string line;
    if (!std::getline(in, line)) return 1;
    const int n = atoi(line.c_str());
    for (int i = 0; i < n && std::getline(in, line); i++) {
        std::istringstream f(line);
        uint32_t cp = 0;
        float adv = 0;
        f >> cp >> adv;
        sAdvance[cp] = adv;
    }
    const textwrap::Measure meas = measure;
    while (std::getline(in, line)) {
        const size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        std::istringstream f(line.substr(0, tab));
        float maxW, w, h, y0, lineH, descent;
        f >> maxW >> w >> h >> y0 >> lineH >> descent;
        const std::string text = line.substr(tab + 1);
        const auto wrapped = textwrap::wrap(text, maxW, meas);
        const int cap = textwrap::descLineCap(w, h, y0, lineH, descent);
        const auto shown = textwrap::clip(wrapped, (size_t)cap, maxW, meas);
        float widest = 0;
        for (const auto& l : shown) widest = std::max(widest, measure(l));
        std::cout << wrapped.size() << ' ' << cap << ' ' << shown.size() << ' ' << widest << '\n';
    }
    return 0;
}
