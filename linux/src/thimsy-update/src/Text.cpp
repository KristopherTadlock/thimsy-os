// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "Text.h"

#include <cstdio>
#include <sstream>

namespace thimsy {
namespace update {

std::string readSmall(const std::string& path) {
    std::string out;
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0 && out.size() < 65536) out.append(buf, n);
    fclose(f);
    return out;
}

std::string firstLine(const std::string& text) {
    std::string l = text.substr(0, text.find('\n'));
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    return l;
}

std::string valueOf(const std::string& text, const std::string& key) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (line.size() > key.size() && line.compare(0, key.size(), key) == 0 && line[key.size()] == '=') {
            return firstLine(line.substr(key.size() + 1));
        }
    }
    return std::string();
}

std::string wordOf(const std::string& cmdline, const std::string& key, bool* there) {
    std::istringstream in(cmdline);
    std::string word;
    if (there) *there = false;
    while (in >> word) {
        if (word.size() > key.size() && word.compare(0, key.size(), key) == 0 && word[key.size()] == '=') {
            if (there) *there = true;
            return word.substr(key.size() + 1);
        }
    }
    return std::string();
}

}  // namespace update
}  // namespace thimsy
