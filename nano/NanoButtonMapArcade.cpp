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

#include "NanoButtonMapArcade.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <functional>

namespace android {
namespace bmap {
namespace arcade {

namespace {

// Where the bytes come from: the file (bounded preads) or a string.
struct Source {
    uint64_t size = 0;
    std::function<bool(uint64_t off, size_t n, std::string* out)> read;   // exactly n bytes
};

bool validSet(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s)
        if (!(islower((unsigned char)c) || isdigit((unsigned char)c) || c == '_')) return false;
    return true;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t i = 0;
    while (true) {
        const size_t e = s.find(sep, i);
        out.push_back(s.substr(i, e == std::string::npos ? std::string::npos : e - i));
        if (e == std::string::npos) break;
        i = e + 1;
        if (out.size() > 256) break;
    }
    return out;
}

bool smallInt(const std::string& s, int maxValue, int* out) {
    if (s.empty() || s.size() > 4) return false;
    int v = 0;
    for (char c : s) {
        if (!isdigit((unsigned char)c)) return false;
        v = v * 10 + (c - '0');
    }
    if (v > maxValue) return false;
    *out = v;
    return true;
}

// The line starting at off, without its '\n'. False when it is longer than kMaxLine or has no end.
bool lineAt(const Source& src, uint64_t off, std::string* line) {
    if (off >= src.size) return false;
    const size_t n = (size_t)std::min<uint64_t>(kMaxLine + 1, src.size - off);
    std::string buf;
    if (!src.read(off, n, &buf)) return false;
    const size_t nl = buf.find('\n');
    if (nl == std::string::npos) return false;
    line->assign(buf, 0, nl);
    return true;
}

// The offset of the first line starting at or after off (> lo); src.size when none. False when no
// line ends within kMaxLine bytes of off (a malformed table).
bool nextLineStart(const Source& src, uint64_t off, uint64_t* start) {
    // A line starts at off when the byte before it ends a line.
    uint64_t at = off - 1;
    while (at < src.size) {
        const size_t n = (size_t)std::min<uint64_t>(kBlock, src.size - at);
        std::string buf;
        if (!src.read(at, n, &buf)) return false;
        const size_t nl = buf.find('\n');
        if (nl != std::string::npos) {
            *start = at + nl + 1;
            return true;
        }
        at += n;
        if (at - off > kMaxLine) return false;
    }
    *start = src.size;
    return true;
}

bool parseHeader(const Source& src, ArcadeHeader* h) {
    *h = ArcadeHeader();
    if (src.size == 0 || src.size > kMaxTable) return false;
    const size_t n = (size_t)std::min<uint64_t>(kMaxHeader, src.size);
    std::string buf;
    if (!src.read(0, n, &buf)) return false;
    size_t pos = 0;
    bool core = false;
    while (pos < buf.size() && buf[pos] == '#') {
        const size_t nl = buf.find('\n', pos);
        if (nl == std::string::npos || nl - pos > kMaxLine) return false;
        const std::vector<std::string> f = split(buf.substr(pos + 1, nl - pos - 1), '\t');
        const std::string& key = f[0];
        if (key == "layout") {
            if (f.size() != 3 || f[1].empty() || f[1].size() > 32) return false;
            std::vector<std::string> ids = split(f[2], ',');
            if (ids.size() > 32) return false;
            h->layouts[f[1]] = ids;
        } else if (f.size() >= 2) {
            const std::string& v = f[1];
            if (key == "core") { h->core = v; core = !v.empty(); }
            else if (key == "lockSha256") h->lockSha256 = v;
            else if (key == "soSize") h->soSize = strtoull(v.c_str(), nullptr, 10);
            else if (key == "soSha256") h->soSha256 = v;
            else if (key == "upstream") h->upstream = v;
            else if (key == "mame") h->mame = v;
            else if (key == "generator") h->generator = v;
            else if (key == "licence") h->licence = v;
        }
        pos = nl + 1;
    }
    if (pos >= kMaxHeader && pos < src.size) return false;   // the header did not fit
    h->dataStart = pos;
    return core;
}

// A game line's fields. False when malformed.
bool parseGame(const std::string& line, ArcadeGame* g) {
    const std::vector<std::string> f = split(line, '\t');
    if (f.size() < 2 || f.size() > 9 || !validSet(f[0])) return false;
    *g = ArcadeGame();
    g->set = f[0];
    if (f[1].size() > 1 && f[1][0] == '=') {
        if (f.size() != 2 || !validSet(f[1].substr(1))) return false;
        g->parent = f[1].substr(1);
        return true;
    }
    if (f[1] != "-" && !validSet(f[1])) return false;
    g->parent = f[1] == "-" ? std::string() : f[1];
    auto field = [&](size_t i) { return i < f.size() ? f[i] : std::string(); };
    g->cls = field(2);
    if (g->cls.size() > 16) return false;
    for (char c : g->cls) if (!islower((unsigned char)c)) return false;
    if (!field(3).empty() && !smallInt(field(3), 16, &g->players)) return false;
    if (!field(4).empty() && !smallInt(field(4), 16, &g->ways)) return false;
    std::string b = field(5);
    g->buttonsKnown = !b.empty() && b[0] != '~';
    if (!b.empty() && b[0] == '~') b = b.substr(1);
    if (!b.empty() && !smallInt(b, 255, &g->buttons)) return false;
    if (!field(6).empty()) {
        for (const auto& part : split(field(6), ';')) {
            const size_t colon = part.find(':');
            if (colon == std::string::npos) g->layout[part] = part;   // "dev"
            else g->layout[part.substr(0, colon)] = part.substr(colon + 1);
        }
    }
    if (!field(7).empty()) g->labels = split(field(7), '|');
    if (!field(8).empty()) g->extras = split(field(8), ';');
    return true;
}

std::string keyOf(const std::string& line) { return line.substr(0, line.find('\t')); }

// The binary search over [hdr.dataStart, size). Every key read must lie between the keys that
// bound the range so far, so an unsorted table is refused where the search goes through it.
Lookup search(const Source& src, const ArcadeHeader& hdr, const std::string& set, std::string* found) {
    uint64_t lo = hdr.dataStart, hi = src.size;
    std::string loKey, hiKey;   // "" = unbounded
    for (int guard = 0; lo < hi && guard < 128; guard++) {
        const uint64_t mid = lo + (hi - lo) / 2;
        uint64_t s = lo;
        if (mid > lo && !nextLineStart(src, mid, &s)) return Lookup::kBadTable;
        if (s >= hi) {
            hi = mid;
            continue;
        }
        std::string line;
        if (!lineAt(src, s, &line)) return Lookup::kBadTable;
        const std::string key = keyOf(line);
        if (!validSet(key)) return Lookup::kBadTable;
        if ((!loKey.empty() && key <= loKey) || (!hiKey.empty() && key >= hiKey)) return Lookup::kBadTable;
        if (key == set) {
            *found = line;
            return Lookup::kFound;
        }
        if (key < set) {
            lo = s + line.size() + 1;
            loKey = key;
        } else {
            hi = s > lo ? mid : lo;
            hiKey = key;
            if (s == lo) break;
        }
    }
    return Lookup::kNotFound;
}

Lookup lookup(const Source& src, const std::string& set, ArcadeGame* out, ArcadeHeader* hdrOut) {
    ArcadeHeader hdr;
    if (!parseHeader(src, &hdr)) return Lookup::kBadTable;
    if (hdrOut) *hdrOut = hdr;
    if (!validSet(set)) return Lookup::kNotFound;
    std::string line;
    Lookup r = search(src, hdr, set, &line);
    if (r != Lookup::kFound) return r;
    ArcadeGame g;
    if (!parseGame(line, &g)) return Lookup::kBadTable;
    if (g.cls.empty() && !g.parent.empty() && line.find("\t=") != std::string::npos) {
        // A clone with its parent's controls: the parent's line, one step only.
        std::string pline;
        r = search(src, hdr, g.parent, &pline);
        if (r == Lookup::kNotFound) return Lookup::kBadTable;   // the table names a parent it lacks
        if (r != Lookup::kFound) return r;
        ArcadeGame p;
        if (!parseGame(pline, &p) || pline.find("\t=") != std::string::npos) return Lookup::kBadTable;
        p.set = g.set;
        p.parent = g.parent;
        p.viaParent = true;
        g = p;
    }
    *out = g;
    return Lookup::kFound;
}

}  // namespace

std::string arcadeKey(const std::string& romPath) {
    std::string b = romPath.substr(romPath.find_last_of('/') + 1);
    std::string lower = b;
    for (char& c : lower) c = (char)tolower((unsigned char)c);
    for (const char* ext : {".zip", ".7z"}) {
        const size_t n = strlen(ext);
        if (lower.size() > n && lower.compare(lower.size() - n, n, ext) == 0) {
            lower.resize(lower.size() - n);
            break;
        }
    }
    return validSet(lower) ? lower : std::string();
}

std::string tableFor(const std::string& core) {
    if (core == "mamearcade") return "mame.tsv";
    if (core == "mame2003_plus") return "mame2003_plus.tsv";
    if (core == "fbneo") return "fbneo.tsv";
    return std::string();
}

bool readArcadeHeader(const std::string& path, ArcadeHeader* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode);
    if (ok) {
        Source src;
        src.size = (uint64_t)st.st_size;
        src.read = [fd](uint64_t off, size_t n, std::string* b) {
            b->resize(n);
            size_t got = 0;
            while (got < n) {
                const ssize_t r = pread(fd, &(*b)[got], n - got, (off_t)(off + got));
                if (r <= 0) return false;
                got += (size_t)r;
            }
            return true;
        };
        ok = parseHeader(src, out);
    }
    close(fd);
    return ok;
}

Lookup lookupArcadeGame(const std::string& path, const std::string& set, ArcadeGame* out, ArcadeHeader* hdr) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return Lookup::kNoTable;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return Lookup::kNoTable;
    }
    Source src;
    src.size = (uint64_t)st.st_size;
    // Each read is clamped to the file (the last block), and a short read fails it.
    src.read = [fd, &src](uint64_t off, size_t n, std::string* b) {
        if (off >= src.size) return false;
        n = (size_t)std::min<uint64_t>(n, src.size - off);
        b->resize(n);
        size_t got = 0;
        while (got < n) {
            const ssize_t r = pread(fd, &(*b)[got], n - got, (off_t)(off + got));
            if (r <= 0) return false;
            got += (size_t)r;
        }
        return true;
    };
    const Lookup r = lookup(src, set, out, hdr);
    close(fd);
    return r;
}

Lookup lookupArcadeText(const std::string& text, const std::string& set, ArcadeGame* out, ArcadeHeader* hdr) {
    Source src;
    src.size = text.size();
    src.read = [&text](uint64_t off, size_t n, std::string* b) {
        if (off >= text.size()) return false;
        *b = text.substr((size_t)off, n);
        return true;
    };
    return lookup(src, set, out, hdr);
}

FbneoDevice fbneoDevice(int id) {
    switch (id) {
        case 1:
        case 5: return FbneoDevice::kClassic;
        case 517: return FbneoDevice::kModern;
        case 261: return FbneoDevice::kSixButton;
        default: return FbneoDevice::kOther;
    }
}

ArcadeLayout layoutFor(const ArcadeGame& game, const ArcadeHeader& header, const std::string& core, int device,
                       bool profilesOn) {
    ArcadeLayout out;
    std::string name;
    auto pick = [&](const char* key) {
        auto it = game.layout.find(key);
        return it == game.layout.end() ? std::string() : it->second;
    };
    if (core == "mamearcade") {
        name = pick(profilesOn ? "on" : "off");
    } else if (core == "mame2003_plus") {
        if (game.layout.count("dev")) {
            name = (device == 257 || device == 513 || device == 769) ? std::to_string(device) : std::string("1");
        }
    } else if (core == "fbneo") {
        switch (fbneoDevice(device)) {
            case FbneoDevice::kClassic: name = pick("c"); break;
            case FbneoDevice::kModern: name = pick("m"); break;
            case FbneoDevice::kSixButton: name = pick("6"); break;
            case FbneoDevice::kOther: break;
        }
    }
    auto it = header.layouts.find(name);
    if (name.empty() || it == header.layouts.end()) return out;
    out.name = name;
    int k = 0;
    for (const std::string& e : it->second) {
        const size_t eq = e.find('=');
        if (eq != std::string::npos) {
            const std::string text = cleanLabel(e.substr(eq + 1));
            if (eq > 0 && !text.empty()) out.macro[e.substr(0, eq)] = text;
            continue;
        }
        k++;
        out.joy.push_back(e.empty() ? std::string("-") : e);
        if (e == "-" || e.empty()) continue;
        if (game.buttonsKnown && k > game.buttons) continue;
        if (!out.button.emplace(e, k).second) out.more.emplace_back(e, k);
    }
    for (const std::string& e : game.extras) {
        const size_t eq = e.find('=');
        if (eq == std::string::npos) {
            if (e == "keyboard") out.keyboard = true;
            continue;
        }
        if (e.compare(0, eq, "names") == 0) continue;   // where the names come from (namesFrom), no control
        const std::string text = cleanLabel(e.substr(eq + 1));
        if (eq > 0 && !text.empty()) out.extra[e.substr(0, eq)] = text;
    }
    out.ok = true;
    return out;
}

std::string cleanLabel(const std::string& label) {
    // Spaces collapsed and trimmed, control characters dropped.
    std::string s;
    for (char c : label) {
        const unsigned char u = (unsigned char)c;
        if (u < 0x20 || u == 0x7f || c == ' ') {
            if (!s.empty() && s.back() != ' ') s += ' ';
            continue;
        }
        s += c;
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    // The player prefixes: "P1 ", "1P ", and MAME 2003-Plus's "B1: " (a button number and a colon).
    auto stripPrefix = [&s]() {
        if (s.size() > 3 && (s[0] == 'P' || s[0] == 'p') && s[1] == '1' && s[2] == ' ') { s.erase(0, 3); return true; }
        if (s.size() > 3 && s[0] == '1' && (s[1] == 'P' || s[1] == 'p') && s[2] == ' ') { s.erase(0, 3); return true; }
        size_t i = 0;
        if (s.size() > 3 && (s[0] == 'B' || s[0] == 'b')) {
            i = 1;
            while (i < s.size() && i < 4 && isdigit((unsigned char)s[i])) i++;
            if (i > 1 && i + 1 < s.size() && s[i] == ':' && s[i + 1] == ' ') { s.erase(0, i + 2); return true; }
        }
        return false;
    };
    while (stripPrefix()) {}
    if (s.size() > kMaxLabel) {
        size_t n = kMaxLabel;
        while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;   // not inside a UTF-8 sequence
        s.resize(n);
        while (!s.empty() && s.back() == ' ') s.pop_back();
    }
    return s;
}

std::string gameLabel(const ArcadeGame& game, int k) {
    if (k < 1 || (size_t)k > game.labels.size()) return std::string();
    return cleanLabel(game.labels[(size_t)k - 1]);
}

bool madeForAnotherCore(const std::string& soPath, uint64_t soSize) {
    if (soSize == 0 || soPath.empty()) return false;
    struct stat st;
    if (lstat(soPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    return (uint64_t)st.st_size != soSize;
}

std::string classWords(const std::string& cls) {
    static const std::pair<const char*, const char*> kWords[] = {
        {"lightgun", "Light gun"}, {"driving", "Steering wheel"}, {"dial", "Spinner"},
        {"trackball", "Trackball"}, {"twinstick", "Twin stick"}, {"analog", "Analog stick"},
        {"keypad", "Needs a keyboard"}, {"mahjong", "Needs a keyboard"},
        {"gambling", "Not supported on a controller"}};
    for (const auto& w : kWords)
        if (cls == w.first) return w.second;
    return std::string();
}

// ---- phase 4: drawings and header notes ----

std::string drawingFor(const ArcadeGame& game) {
    static const std::pair<const char*, const char*> kByClass[] = {
        {"neogeo", "neogeo"},   {"twinstick", "twinstick"}, {"dial", "dial"},         {"trackball", "trackball"},
        {"lightgun", "lightgun"}, {"driving", "driving"},   {"analog", "flight"},      {"mahjong", ""},
        {"keypad", ""},         {"gambling", ""}};
    for (const auto& c : kByClass)
        if (game.cls == c.first) return c.second;
    if (game.buttons >= 5) return "arcade6";
    return "arcade" + std::to_string(std::max(1, game.buttons));
}

namespace {

std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

}  // namespace

std::vector<std::string> headerNotes(const ArcadeGame& game, const ArcadeLayout& layout) {
    std::vector<std::string> out;
    if (game.ways == 4) out.push_back("4-way stick");
    else if (game.ways == 2) out.push_back("2-way stick");
    if (game.cls == "dial") out.push_back("Spinner: left stick");
    if (game.cls == "twinstick") {
        bool named = false, aims = false;
        for (const auto& kv : layout.extra) {
            if (kv.first != "r_x" && kv.first != "r_y") continue;
            named = true;
            const std::string l = lower(kv.second);
            for (const char* w : {"fire", "aim", "shoot", "dir"})
                if (l.find(w) != std::string::npos) aims = true;
        }
        if (!named || aims) out.push_back("Aim: right stick");
    }
    if (game.cls == "mahjong" || game.cls == "keypad" || layout.keyboard) out.push_back("Needs a keyboard");
    if (game.cls == "gambling") out.push_back("Not supported on a controller");
    return out;
}

// ---- phase 5: libretro MAME's cfg ----

std::string mameCfgFolder(const SaveDirInputs& in) {
    auto parentOf = [](const std::string& p) {
        const size_t s = p.find_last_of('/');
        return s == std::string::npos ? std::string() : p.substr(0, s);
    };
    auto trimSlash = [](std::string d) {
        while (d.size() > 1 && d.back() == '/') d.pop_back();
        return d;
    };
    std::string dir = in.savefileDirectory == "default" ? in.defaultDir : in.savefileDirectory;
    if (dir.empty() || in.inContentDir) dir = parentOf(in.romPath);
    dir = trimSlash(dir);
    if (dir.empty()) return std::string();
    if (in.sortByContent) {
        const std::string folder = parentOf(in.romPath);
        const std::string name = folder.substr(folder.find_last_of('/') + 1);
        if (!name.empty()) dir += "/" + name;
    }
    if (in.sortByCore && !in.library.empty()) dir += "/" + in.library;
    return dir + "/mame/cfg";
}

namespace {

// A start tag's attribute value ("" when absent): name="value" (MAME writes double quotes).
std::string tagAttr(const std::string& tag, const char* name) {
    const std::string key = std::string(" ") + name + "=\"";
    const size_t at = tag.find(key);
    if (at == std::string::npos) return std::string();
    const size_t v = at + key.size(), end = tag.find('"', v);
    return end == std::string::npos ? std::string() : tag.substr(v, end - v);
}

// The number after prefix in s ("P1_BUTTON3" -> 3); 0 when s is not prefix + 1..16.
int numberAfter(const std::string& s, const char* prefix) {
    const size_t n = strlen(prefix);
    int v = 0;
    if (s.compare(0, n, prefix) != 0 || !smallInt(s.substr(n), 16, &v) || v < 1) return 0;
    return v;
}

// The text without its <!-- comments -->, which MAME's XML reader skips; one that never closes ends it.
std::string withoutComments(const std::string& text) {
    std::string out;
    size_t pos = 0;
    while (true) {
        const size_t open = text.find("<!--", pos);
        out.append(text, pos, open == std::string::npos ? std::string::npos : open - pos);
        if (open == std::string::npos) return out;
        const size_t close = text.find("-->", open + 4);
        if (close == std::string::npos) return out;
        pos = close + 3;
    }
}

// The joystick buttons in a sequence that press it on their own, each once: of each "OR" alternative its
// one input. An alternative of two inputs is pressed by both held together, so by neither alone; one
// after "NOT" must be up and is no part of the press.
std::vector<int> sequenceButtons(const std::string& seq) {
    std::vector<int> out;
    int inputs = 0, button = 0;   // this alternative's inputs so far, and the last one's button (0: another input)
    bool isNot = false;           // the next input is a "NOT" one
    auto endAlternative = [&]() {
        if (inputs == 1 && button && std::find(out.begin(), out.end(), button) == out.end()) out.push_back(button);
        inputs = button = 0;
        isNot = false;
    };
    size_t i = 0;
    while (i < seq.size()) {
        while (i < seq.size() && isspace((unsigned char)seq[i])) i++;
        size_t e = i;
        while (e < seq.size() && !isspace((unsigned char)seq[e])) e++;
        const std::string token = seq.substr(i, e - i);
        i = e;
        if (token.empty()) break;   // the spaces after the last one
        if (token == "OR") {
            endAlternative();
        } else if (token == "NOT") {
            isNot = true;
        } else if (isNot) {
            isNot = false;
        } else {
            inputs++;
            button = numberAfter(token, "JOYCODE_1_BUTTON");
        }
    }
    endAlternative();
    return out;
}

}  // namespace

bool parseMameCfg(const std::string& cfgText, const std::string& system, MameCfgButtons* out) {
    out->clear();
    if (cfgText.size() > kMaxMameCfg || system.empty()) return false;
    const std::string text = withoutComments(cfgText);
    if (text.find("<mameconfig") == std::string::npos) return false;
    // The <system name="..."> element: its start tag, then its end.
    const std::string open = "<system name=\"" + system + "\"";
    size_t at = text.find(open);
    while (at != std::string::npos) {
        const char c = at + open.size() < text.size() ? text[at + open.size()] : '\0';
        if (c == '>' || c == ' ' || c == '/' || c == '\t' || c == '\n' || c == '\r') break;
        at = text.find(open, at + 1);
    }
    if (at == std::string::npos) return false;
    const size_t startEnd = text.find('>', at);
    if (startEnd == std::string::npos) return false;
    if (text[startEnd - 1] == '/') return true;   // <system ... />: nothing set
    const size_t end = text.find("</system>", startEnd);
    if (end == std::string::npos) return false;
    MameCfgButtons got;
    size_t pos = startEnd;
    for (int guard = 0; guard < 4096; guard++) {
        const size_t p = text.find("<port", pos);
        if (p == std::string::npos || p >= end) break;
        const size_t te = text.find('>', p);
        if (te == std::string::npos || te >= end) return false;
        const std::string tag = text.substr(p, te - p + 1);
        pos = te + 1;
        if (tag.size() >= 2 && tag[tag.size() - 2] == '/') continue;   // <port ... />
        const size_t close = text.find("</port>", pos);
        if (close == std::string::npos || close > end) return false;
        const std::string body = text.substr(pos, close - pos);
        pos = close + 7;
        const int k = numberAfter(tagAttr(tag, "type"), "P1_BUTTON");
        if (!k) continue;
        // The standard sequence; a port may also carry increment / decrement ones (analog).
        size_t s = 0;
        while ((s = body.find("<newseq", s)) != std::string::npos) {
            const size_t se = body.find('>', s);
            if (se == std::string::npos) return false;
            const std::string stag = body.substr(s, se - s + 1);
            const size_t sclose = body.find("</newseq>", se);
            if (sclose == std::string::npos) return false;
            if (tagAttr(stag, "type") == "standard") {
                got[k] = sequenceButtons(body.substr(se + 1, sclose - se - 1));
                break;
            }
            s = sclose + 9;
        }
    }
    *out = std::move(got);
    return true;
}

bool applyMameCfg(const MameCfgButtons& cfg, ArcadeLayout* layout, int buttons) {
    // Every game button with its RetroPad button, in the game buttons' order.
    std::vector<std::pair<int, std::string>> was;
    for (const auto& b : layout->button) was.emplace_back(b.second, b.first);
    for (const auto& b : layout->more) was.emplace_back(b.second, b.first);
    std::sort(was.begin(), was.end());
    std::vector<std::pair<int, std::string>> now = was;
    for (const auto& kj : cfg) {
        const int k = kj.first;
        // Not a button this game has (default.cfg is every game's), or, its count not known, past the layout's.
        if (k > (buttons >= 0 ? buttons : (int)layout->joy.size())) continue;
        now.erase(std::remove_if(now.begin(), now.end(),
                                 [k](const std::pair<int, std::string>& b) { return b.first == k; }),
                  now.end());
        for (const int j : kj.second)
            if (j >= 1 && (size_t)j <= layout->joy.size() && layout->joy[(size_t)j - 1] != "-")
                now.emplace_back(k, layout->joy[(size_t)j - 1]);
    }
    std::sort(now.begin(), now.end());
    if (now == was) return false;
    layout->button.clear();
    layout->more.clear();
    for (const auto& b : now)   // as layoutFor: a pad button's first game button, then its further ones
        if (!layout->button.emplace(b.second, b.first).second) layout->more.emplace_back(b.second, b.first);
    return true;
}

// ---- build 44: names per RetroPad button ----

std::map<std::string, std::string> retroPadNames(const ArcadeGame& game, const ArcadeLayout& layout) {
    std::map<std::string, std::string> out;
    if (!layout.ok) return out;
    static const char* const kPads[] = {"b", "a", "y", "x", "l", "r", "l2", "r2", "l3", "r3"};
    auto isPad = [](const std::string& p) {
        for (const char* k : kPads)
            if (p == k) return true;
        return false;
    };
    for (const auto& kv : layout.button) {
        if (!isPad(kv.first)) continue;
        const int k = kv.second;
        if (!game.buttonsKnown && k > game.buttons) continue;   // a count only: its first N buttons
        const std::string label = game.buttonsKnown ? gameLabel(game, k) : std::string();
        out[kv.first] = !label.empty() ? label : "Button " + std::to_string(k);
    }
    for (const auto& kv : layout.macro)
        if (isPad(kv.first) && !out.count(kv.first)) out[kv.first] = kv.second;
    for (const auto& kv : layout.extra) {
        if (isPad(kv.first)) {
            if (!out.count(kv.first)) out[kv.first] = kv.second;
        } else if (kv.first == "l_x" || kv.first == "l_y" || kv.first == "r_x" || kv.first == "r_y") {
            out[kv.first] = kv.second;
        }
    }
    out["select"] = "Coin";
    out["start"] = "Start";
    const std::string words = classWords(game.cls);
    if (game.cls == "dial" || game.cls == "driving") {
        out["left"] = out["right"] = words;
    } else if (game.cls == "trackball" || game.cls == "lightgun") {
        for (const char* d : {"up", "down", "left", "right"}) out[d] = words;
    } else if (game.ways != 0 || game.cls == "stick" || game.cls == "neogeo" || game.cls == "twinstick") {
        out["left"] = "Left";
        out["right"] = "Right";
        if (game.ways != 2) {
            out["up"] = "Up";
            out["down"] = "Down";
        }
    }
    return out;
}

NamesFrom namesFrom(const ArcadeGame& game, std::string* fbneoSet) {
    for (const std::string& e : game.extras) {
        if (e == "names=thimsy") return NamesFrom::kThimsy;
        static const char kFb[] = "names=fbneo:";
        if (e.compare(0, sizeof(kFb) - 1, kFb) == 0 && validSet(e.substr(sizeof(kFb) - 1))) {
            if (fbneoSet) *fbneoSet = e.substr(sizeof(kFb) - 1);
            return NamesFrom::kFbneo;
        }
    }
    return NamesFrom::kCore;
}

bool borrowFbneoNames(const ArcadeGame& fb, ArcadeGame* game) {
    if (!game->buttonsKnown || !fb.buttonsKnown || fb.buttons != game->buttons || game->buttons < 1) return false;
    if (namesFrom(fb) != NamesFrom::kCore) return false;   // Thimsy's names in fbneo.tsv are no FinalBurn Neo names
    if (fb.labels.size() != (size_t)fb.buttons) return false;
    bool any = false;
    for (int k = 1; k <= fb.buttons; k++) any = any || !gameLabel(fb, k).empty();
    if (!any) return false;
    game->labels = fb.labels;
    return true;
}

std::string namesNote(NamesFrom from, const ArcadeGame& game) {
    if (from == NamesFrom::kCore || !game.buttonsKnown) return std::string();
    bool any = false;
    for (int k = 1; k <= game.buttons; k++) any = any || !gameLabel(game, k).empty();
    if (!any) return std::string();
    return from == NamesFrom::kFbneo ? "Button names from FinalBurn Neo" : "Button names written by Thimsy";
}

std::string installedArcadeCore(const std::string& coresDir, const std::string& core) {
    if (core.empty() || core.size() > 64 || coresDir.empty()) return std::string();
    for (char c : core)
        if (!(islower((unsigned char)c) || isdigit((unsigned char)c) || c == '_')) return std::string();
    const std::string name = core + "_libretro_android.so";
    const std::string so = coresDir + "/" + name;
    struct stat st;
    if (lstat(so.c_str(), &st) != 0 || !S_ISREG(st.st_mode) || (uint64_t)st.st_size >= kMaxWrapper) return so;
    const std::string real = coresDir + "/thimsy-real/" + name;
    struct stat rs;
    if (lstat(real.c_str(), &rs) == 0 && S_ISREG(rs.st_mode)) return real;
    return so;
}

}  // namespace arcade
}  // namespace bmap
}  // namespace android
