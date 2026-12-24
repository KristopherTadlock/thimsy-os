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

#include "NanoMonitorMode.h"

#include <cmath>
#include <cstdlib>
#include <sstream>

namespace android {
namespace monmode {

namespace {

// A whole number of 1 to 5 digits, as a width or height; -1 for anything else.
int dimension(const std::string& s) {
    if (s.empty() || s.size() > 5) return -1;
    for (char c : s)
        if (c < '0' || c > '9') return -1;
    return atoi(s.c_str());
}

// A rate as the framework writes it: digits, at most one dot, a digit on each side of it.
bool rateText(const std::string& s) {
    if (s.empty() || s.size() > 8) return false;
    int dots = 0;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '.') {
            if (++dots > 1 || i == 0 || i + 1 == s.size()) return false;
        } else if (s[i] < '0' || s[i] > '9') {
            return false;
        }
    }
    return true;
}

// The words of a line, split on spaces.
std::vector<std::string> words(const std::string& line) {
    std::vector<std::string> out;
    std::istringstream in(line);
    std::string w;
    while (in >> w) out.push_back(w);
    return out;
}

}  // namespace

float Mode::hz() const {
    return rate.empty() ? 0.0f : strtof(rate.c_str(), nullptr);
}

std::string Mode::text() const {
    if (!valid()) return std::string();
    return std::to_string(width) + "x" + std::to_string(height) + "@" + rate;
}

bool parseMode(const std::string& value, Mode* out) {
    const size_t x = value.find('x'), at = value.find('@');
    if (x == std::string::npos || at == std::string::npos || at < x) return false;
    const int w = dimension(value.substr(0, x)), h = dimension(value.substr(x + 1, at - x - 1));
    const std::string r = value.substr(at + 1);
    if (w <= 0 || h <= 0 || !rateText(r) || strtof(r.c_str(), nullptr) < 1.0f) return false;
    out->width = w;
    out->height = h;
    out->rate = r;
    return true;
}

bool sameSize(const Mode& a, const Mode& b) {
    return a.valid() && b.valid() && a.width == b.width && a.height == b.height;
}

bool sameMode(const Mode& a, const Mode& b) {
    return sameSize(a, b) && std::fabs(a.hz() - b.hz()) < 0.5f;
}

bool parseProp(const std::string& value, Mode* held, std::string* why) {
    const size_t semi = value.find(';');
    if (semi == std::string::npos) return false;
    Mode m;
    if (!parseMode(value.substr(0, semi), &m)) return false;
    *held = m;
    *why = value.substr(semi + 1);
    return true;
}

bool parseList(const std::string& text, List* out) {
    List l;
    bool held = false;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const std::vector<std::string> w = words(line);
        if (w.size() < 2) continue;
        Mode m;
        const bool isMode = parseMode(w[1], &m);
        if (w[0] == "held" && w.size() >= 3) {
            held = true;
            if (isMode) l.held = m;
            l.why = w[2];
        } else if (w[0] == "active" && isMode) {
            l.active = m;
        } else if (w[0] == "auto" && isMode) {
            l.autoMode = m;
        } else if (w[0] == "native") {
            const size_t x = w[1].find('x');
            const int nw = x == std::string::npos ? -1 : dimension(w[1].substr(0, x));
            const int nh = x == std::string::npos ? -1 : dimension(w[1].substr(x + 1));
            if (nw > 0 && nh > 0) {
                l.nativeWidth = nw;
                l.nativeHeight = nh;
            }
        } else if (w[0] == "nativeauto") {
            l.nativeAuto = w[1] != "off";
        } else if (w[0] == "stored" && isMode) {
            l.stored = m;
        } else if (w[0] == "mode" && isMode) {
            l.modes.push_back(m);
        }
    }
    if (!held) return false;
    *out = l;
    return true;
}

bool parseTrial(const std::string& text, Trial* out) {
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const std::vector<std::string> w = words(line);
        if (w.size() != 4 || w[0] != "trial") continue;
        Trial t;
        const int secs = dimension(w[2]);
        if (!parseMode(w[1], &t.mode) || secs < 0 || !parseMode(w[3], &t.revert)) continue;
        t.seconds = secs;
        *out = t;
        return true;
    }
    return false;
}

std::vector<Mode> offered(const std::vector<Mode>& modes, bool dualScreen) {
    std::vector<Mode> out;
    for (const Mode& m : modes)
        if (m.valid() && (!dualScreen || m.hz() >= kDualMinHz - 0.5f)) out.push_back(m);
    return out;
}

namespace {

// Output Resolution's entries, highest first.
struct Entry {
    int width;
    int height;
    float hz;
    const char* label;
};
constexpr Entry kEntries[] = {
    {3840, 2160, 60.0f, "4K60 (4:2:0)"},   // YCbCr 4:2:0 (the Y420 driver, SurfaceFlinger's NV12 frame)
    {3840, 2160, 30.0f, "4K30"},
    {2560, 1440, 60.0f, "2560 x 1440"},   // the size, as Output Resolution has always shown it
    {1920, 1080, 120.0f, "1080p 120Hz"},
    {1920, 1080, 60.0f, "1920 x 1080"},
    {1280, 720, 60.0f, "1280 x 720"},
};

bool isEntry(const Entry& e, const Mode& m) {
    return m.valid() && m.width == e.width && m.height == e.height && std::fabs(m.hz() - e.hz) <= kEntryHz;
}

// Whether a comes before b in Output Resolution: more lines, else wider, else the higher rate.
bool higher(const Mode& a, const Mode& b) {
    if (a.height != b.height) return a.height > b.height;
    if (a.width != b.width) return a.width > b.width;
    return a.hz() > b.hz();
}

}  // namespace

std::string entryLabel(const Mode& m) {
    for (const Entry& e : kEntries)
        if (isEntry(e, m)) return e.label;
    return std::string();
}

std::vector<Mode> entryChoices(const std::vector<Mode>& modes, const Mode& current, const Mode& native) {
    const Mode* kept = nullptr;   // current, when modes has it
    for (const Mode& m : modes)
        if (sameMode(m, current) && (!kept || std::fabs(m.hz() - current.hz()) < std::fabs(kept->hz() - current.hz())))
            kept = &m;
    bool keptIsEntry = false;
    std::vector<Mode> out;
    for (const Entry& e : kEntries) {
        const Mode* pick = nullptr;
        if (kept && isEntry(e, *kept)) {
            pick = kept;
            keptIsEntry = true;
        } else {
            for (const Mode& m : modes)
                if (isEntry(e, m) && (!pick || std::fabs(m.hz() - e.hz) < std::fabs(pick->hz() - e.hz) - 0.001f)) pick = &m;
        }
        if (pick) out.push_back(*pick);
    }
    auto insert = [&out](const Mode& m) {
        size_t at = 0;
        while (at < out.size() && higher(out[at], m)) at++;
        out.insert(out.begin() + at, m);
    };
    if (kept && !keptIsEntry) insert(*kept);
    if (native.valid() && indexOf(out, native, false) < 0) insert(native);
    return out;
}

Mode skippedNative(const std::vector<Mode>& modes, const List& list) {
    if (list.nativeAuto) return Mode();
    const int i = nativeIndex(modes, list.nativeWidth, list.nativeHeight);
    return i >= 0 && modes[(size_t)i].hz() >= kDualMinHz - 0.5f ? modes[(size_t)i] : Mode();
}

int indexOf(const std::vector<Mode>& choices, const Mode& current, bool sizesOnly) {
    for (size_t i = 0; i < choices.size(); i++)
        if (sizesOnly ? sameSize(choices[i], current) : sameMode(choices[i], current)) return (int)i;
    return -1;
}

int nativeIndex(const std::vector<Mode>& choices, int width, int height) {
    int best = -1;
    if (width <= 0 || height <= 0) return best;
    for (size_t i = 0; i < choices.size(); i++) {
        const Mode& m = choices[i];
        if (!m.valid() || m.width != width || m.height != height) continue;
        if (best < 0 || std::fabs(m.hz() - 60.0f) < std::fabs(choices[best].hz() - 60.0f) - 0.001f) best = (int)i;
    }
    return best;
}

std::vector<Mode> withoutAuto(const std::vector<Mode>& choices, const Mode& autoMode, int native, int* nativeOut) {
    std::vector<Mode> out;
    *nativeOut = -1;
    for (size_t i = 0; i < choices.size(); i++) {
        if (sameMode(choices[i], autoMode)) continue;
        if ((int)i == native) *nativeOut = (int)out.size();
        out.push_back(choices[i]);
    }
    return out;
}

std::string sizeText(const Mode& m) {
    return std::to_string(m.width) + " x " + std::to_string(m.height);
}

}  // namespace monmode
}  // namespace android
