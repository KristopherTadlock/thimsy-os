// Runs Nano's pop-up code (NanoPrompt) for tests/unit/test_thimsy_prompt.py.
//
// usage: fit layout CASES_FILE. The file (UTF-8): a line "<n>", n lines "<code point> <advance> <units
// per em>" (the glyph's advance in font units, of the first face that has it), then cases: a line
// "CASE <w> <h> <label>", lines "TITLE\t..", "ROW\t<0 or 1>\t..", "CHECK\t..", "DENY\t..", "ALLOW\t..",
// "FOOT\t..", and "END". Prints one line a case: "<label> <fits 0 or 1> <scale>". Text is measured as
// Nano's measureText does: each advance rounded to whole pixels at the raster size.
//
// usage: fit parse ID < JSON. Prints the request NanoPrompt reads from the JSON for request ID:
// "<result> <type> <ssid>|<bssid>|<fingerprint>|<checkbox>|<timeout_ms>".

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>

#include "NanoPrompt.h"

using namespace android;

static std::map<uint32_t, std::pair<int, int>> sAdvance;

static int raster(float em) {
    const int r = (int)std::floor(em + 0.5f);
    return r < 6 ? 6 : r > 64 ? 64 : r;
}

static float measure(const std::string& s, float em) {
    const int px = raster(em);
    float w = 0;
    for (size_t k = 0; k < s.size();) {
        const unsigned char b = (unsigned char)s[k];
        size_t len = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 1;
        if (k + len > s.size()) len = s.size() - k;
        uint32_t cp = len == 1 ? b : (uint32_t)(b & (0x7F >> len));
        for (size_t j = 1; j < len; j++) cp = (cp << 6) | ((unsigned char)s[k + j] & 0x3F);
        k += len;
        auto it = sAdvance.find(cp);
        if (it == sAdvance.end()) it = sAdvance.find('?');
        if (it == sAdvance.end()) {
            fprintf(stderr, "no advance for U+%04X\n", cp);
            exit(2);
        }
        w += std::floor((float)it->second.first * (float)px / (float)it->second.second + 0.5f);
    }
    return w;
}

static int layoutMode(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::string line;
    if (!std::getline(in, line)) return 1;
    const int n = atoi(line.c_str());
    for (int i = 0; i < n && std::getline(in, line); i++) {
        std::istringstream f(line);
        uint32_t cp = 0;
        int adv = 0, upem = 1;
        f >> cp >> adv >> upem;
        sAdvance[cp] = {adv, upem};
    }
    nanoprompt::Texts t;
    float w = 0, h = 0;
    std::string label;
    while (std::getline(in, line)) {
        const size_t tab = line.find('\t');
        const std::string tag = line.substr(0, tab), rest = tab == std::string::npos ? "" : line.substr(tab + 1);
        if (tag.rfind("CASE ", 0) == 0) {
            t = nanoprompt::Texts();
            std::istringstream f(tag.substr(5));
            f >> w >> h >> label;
        } else if (tag == "TITLE") {
            t.title = rest;
        } else if (tag == "ROW") {
            t.rows.push_back({rest.substr(2), rest[0] == '1'});
        } else if (tag == "CHECK") {
            t.check = rest;
        } else if (tag == "DENY") {
            t.deny = rest;
        } else if (tag == "ALLOW") {
            t.allow = rest;
        } else if (tag == "FOOT") {
            t.footer = rest;
        } else if (tag == "END") {
            const nanoprompt::Layout L = nanoprompt::layout(t, w, h, measure);
            std::cout << label << ' ' << (L.fits ? 1 : 0) << ' ' << L.scale << '\n';
        }
    }
    return 0;
}

static int parseMode(const char* id) {
    const std::string json((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
    nanoprompt::Request r;
    const nanoprompt::ParseResult pr = nanoprompt::parseRequest(json, atoll(id), &r);
    std::cout << (int)pr << ' ' << (int)r.type << ' ' << r.ssid << '|' << r.bssid << '|' << r.fingerprint << '|'
              << (r.checkbox ? 1 : 0) << '|' << r.timeoutMs << '\n';
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "layout") return layoutMode(argv[2]);
    if (argc == 3 && std::string(argv[1]) == "parse") return parseMode(argv[2]);
    fprintf(stderr, "usage: fit layout CASES_FILE | fit parse ID < JSON\n");
    return 1;
}
