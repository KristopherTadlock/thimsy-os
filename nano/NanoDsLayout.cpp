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

#include "NanoDsLayout.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "NanoAtomicFile.h"
#include "NanoOwnedFiles.h"

namespace android {
namespace nanodsl {

namespace {

constexpr double kEps = 1e-9;

bool readSmall(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    out->clear();
    char buf[4096];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0) {
        out->append(buf, (size_t)n);
        if (out->size() > (1u << 20)) { close(fd); return false; }
    }
    close(fd);
    return n == 0;
}

// Whether something is at PATH, readable or not: only "no such file" counts as nothing there.
bool onDisk(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 || (errno != ENOENT && errno != ENOTDIR);
}

bool blank(const std::string& s) { return s.find_first_not_of(" \t\r\n") == std::string::npos; }

std::string fmtNum(double v, int decimals) {
    char b[64];
    snprintf(b, sizeof b, "%.*f", decimals, v);
    std::string s = b;
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

// A float as Java's Float.toString would read it back: at most 7 significant digits, ".0" on whole ones.
std::string fmtFloat(double v) {
    if (std::fabs(v) < 5e-8) v = 0;
    char b[64];
    snprintf(b, sizeof b, "%.7g", v);
    std::string s = b;
    if (s.find_first_of(".e") == std::string::npos) s += ".0";
    return s;
}

std::string xmlEscape(const std::string& s) {
    std::string o;
    for (char c : s) {
        switch (c) {
            case '&': o += "&amp;"; break;
            case '<': o += "&lt;"; break;
            case '>': o += "&gt;"; break;
            case '"': o += "&quot;"; break;
            case '\'': o += "&apos;"; break;
            default: o += c;
        }
    }
    return o;
}

std::string xmlUnescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '&') { o += s[i]; continue; }
        static const struct { const char* ent; char c; } kEnt[] = {
            {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
        bool done = false;
        for (const auto& e : kEnt) {
            const size_t n = strlen(e.ent);
            if (s.compare(i, n, e.ent) == 0) { o += e.c; i += n - 1; done = true; break; }
        }
        if (!done) o += s[i];
    }
    return o;
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t eol = text.find('\n', pos);
        if (eol == std::string::npos) eol = text.size();
        out.push_back(text.substr(pos, eol - pos));
        pos = eol + 1;
    }
    return out;
}

std::string joinLines(const std::vector<std::string>& lines) {
    std::string o;
    for (const auto& l : lines) o += l + "\n";
    return o;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return std::string();
    const size_t b = s.find_last_not_of(" \t\r");
    return s.substr(a, b - a + 1);
}

// Whether a part of PATH below BASE that exists is a symbolic link (lstat, part by part; what does not
// exist yet Nano makes itself). A PATH not under BASE counts as one.
bool linkOnTheWay(const std::string& base, const std::string& path) {
    if (path.size() <= base.size() || path.compare(0, base.size(), base) != 0 || path[base.size()] != '/')
        return true;
    size_t pos = base.size();
    while (pos < path.size()) {
        size_t next = path.find('/', pos + 1);
        if (next == std::string::npos) next = path.size();
        struct stat st;
        if (lstat(path.substr(0, next).c_str(), &st) != 0) return false;
        if (S_ISLNK(st.st_mode)) return true;
        pos = next;
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------- profiles

const char* profileId(Profile p) {
    switch (p) {
        case Profile::kAuto: return "auto";
        case Profile::kSingle: return "single";
        case Profile::kStacked: return "stacked";
        case Profile::kStackedBL: return "stacked_bl";
        case Profile::kSide: return "side";
        case Profile::kSideBL: return "side_bl";
        case Profile::kOwn: return "own";
    }
    return "auto";
}

bool profileFrom(const std::string& id, Profile* out) {
    for (Profile p : {Profile::kAuto, Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide,
                      Profile::kSideBL, Profile::kOwn}) {
        if (id == profileId(p)) { *out = p; return true; }
    }
    return false;
}

const char* profileLabel(Profile p) {
    switch (p) {
        case Profile::kAuto: return "Auto";
        case Profile::kSingle: return "Single Screen";
        case Profile::kStacked: return "Stacked";
        case Profile::kStackedBL: return "Stacked Big + Little";
        case Profile::kSide: return "Side by Side";
        case Profile::kSideBL: return "Side by Side Big + Little";
        case Profile::kOwn: return "Emulator's Own";
    }
    return "Auto";
}

Profile nextProfile(Profile p) {
    switch (p) {
        case Profile::kAuto: return Profile::kSingle;
        case Profile::kSingle: return Profile::kStacked;
        case Profile::kStacked: return Profile::kStackedBL;
        case Profile::kStackedBL: return Profile::kSide;
        case Profile::kSide: return Profile::kSideBL;
        case Profile::kSideBL: return Profile::kOwn;
        case Profile::kOwn: return Profile::kAuto;
    }
    return Profile::kAuto;
}

Size screenSize(Console c, bool top) {
    if (c == Console::kDs) return {256, 192};
    return top ? Size{400, 240} : Size{320, 240};
}

// ---------------------------------------------------------------- geometry

namespace {

struct Pair {
    RectF first, second;
    double scale = 0, k = 1;
};

// The first screen A above the second a (a at k times A's scale), the pair centred.
Pair stackedPair(Size A, Size a, double k, int W, int H) {
    Pair p;
    p.k = k;
    const double bwU = std::max((double)A.w, k * a.w), bhU = A.h + k * a.h;
    const double S = std::min(W / bwU, H / bhU);
    p.scale = S;
    const double bw = bwU * S, bh = bhU * S, ox = (W - bw) / 2, oy = (H - bh) / 2;
    p.first = {ox + (bw - A.w * S) / 2, oy, A.w * S, A.h * S};
    p.second = {ox + (bw - k * a.w * S) / 2, oy + A.h * S, k * a.w * S, k * a.h * S};
    return p;
}

// A left of a, the pair centred, each centred vertically.
Pair sidePair(Size A, Size a, double k, int W, int H) {
    Pair p;
    p.k = k;
    const double bwU = A.w + k * a.w, bhU = std::max((double)A.h, k * a.h);
    const double S = std::min(W / bwU, H / bhU);
    p.scale = S;
    const double bw = bwU * S, bh = bhU * S, ox = (W - bw) / 2, oy = (H - bh) / 2;
    p.first = {ox, oy + (bh - A.h * S) / 2, A.w * S, A.h * S};
    p.second = {ox + A.w * S, oy + (bh - k * a.h * S) / 2, k * a.w * S, k * a.h * S};
    return p;
}

double clampK(double k) { return std::max(kMinK, std::min(1.0, k)); }

Pair stackedBL(Size A, Size a, int W, int H) {
    const double S = (double)W / A.w;
    return stackedPair(A, a, clampK((H / S - A.h) / a.h), W, H);
}

Pair sideBL(Size A, Size a, int W, int H) {
    const double S = (double)H / A.h;
    return sidePair(A, a, clampK((W / S - A.w) / a.w), W, H);
}

}  // namespace

Profile autoProfile(int w, int h) {
    return w > 0 && h > 0 && 4LL * w >= 5LL * h ? Profile::kSideBL : Profile::kStackedBL;
}

Profile autoProfileBefore(Console c, bool swap, int w, int h) {
    if (w <= 0 || h <= 0) return Profile::kStackedBL;
    const Size T = screenSize(c, true), B = screenSize(c, false);
    const Size A = swap ? B : T, a = swap ? T : B;
    const Pair st = stackedBL(A, a, w, h), sd = sideBL(A, a, w, h);
    return sd.scale > st.scale + kEps ? Profile::kSideBL : Profile::kStackedBL;
}

Geometry layout(Console c, Profile p, bool swap, int w, int h) {
    Geometry g;
    if (p == Profile::kAuto) p = autoProfile(w, h);
    if (p == Profile::kOwn) p = Profile::kSingle;
    g.profile = p;
    g.swap = swap;
    if (w <= 0 || h <= 0) return g;
    const Size T = screenSize(c, true), B = screenSize(c, false);
    const Size A = swap ? B : T, a = swap ? T : B;
    Pair pr;
    switch (p) {
        case Profile::kSingle: {
            const double S = std::min((double)w / A.w, (double)h / A.h);
            pr.scale = S;
            pr.first = {(w - A.w * S) / 2, (h - A.h * S) / 2, A.w * S, A.h * S};
            g.showTop = !swap;
            g.showBottom = swap;
            break;
        }
        case Profile::kStacked: pr = stackedPair(A, a, 1.0, w, h); break;
        case Profile::kSide: pr = sidePair(A, a, 1.0, w, h); break;
        case Profile::kStackedBL: pr = stackedBL(A, a, w, h); break;
        default: pr = sideBL(A, a, w, h); break;
    }
    g.scale = pr.scale;
    g.k = pr.k;
    RectF& first = swap ? g.bottom : g.top;
    RectF& second = swap ? g.top : g.bottom;
    first = pr.first;
    if (p != Profile::kSingle) second = pr.second;
    return g;
}

Rect pixels(const RectF& r, int w, int h) {
    Rect o{(int)std::lround(r.x), (int)std::lround(r.y), (int)std::lround(r.w), (int)std::lround(r.h)};
    o.x = std::max(0, std::min(o.x, w));
    o.y = std::max(0, std::min(o.y, h));
    o.w = std::max(0, std::min(o.w, w - o.x));
    o.h = std::max(0, std::min(o.h, h - o.y));
    return o;
}

// ---------------------------------------------------------------- choices

std::string systemKey(Console c) { return c == Console::kDs ? "nds" : "3ds"; }

std::string romKey(const std::string& romPath) {
    if (romPath.rfind("/data/media/0/", 0) == 0) return "/sdcard/" + romPath.substr(14);
    if (romPath.rfind("/mnt/media_rw/", 0) == 0) return "/storage/" + romPath.substr(14);
    if (romPath.rfind("/storage/emulated/0/", 0) == 0) return "/sdcard/" + romPath.substr(20);
    return romPath;
}

namespace {

bool choiceFrom(const njson::Value& v, bool game, Choice* c) {
    if (!v.isObject()) return false;
    if (const njson::Value* l = v.find("layout")) {
        Profile p;
        if (l->isString() && profileFrom(l->str, &p)) { c->hasProfile = true; c->profile = p; }
    }
    if (!game && !c->hasProfile) { c->hasProfile = true; c->profile = Profile::kAuto; }
    if (const njson::Value* s = v.find("swap")) {
        if (s->isBool()) { c->hasSwap = true; c->swap = s->b; }
    }
    if (!game && !c->hasSwap) { c->hasSwap = true; c->swap = false; }
    if (const njson::Value* pk = v.find("picked")) {
        const int n = pk->asInt(0);   // clamped to the int range; at its end it is no count of picks
        if (n > 0 && n < INT_MAX) c->picked = n;
    }
    return true;
}

njson::Value choiceTo(const Choice& c) {
    njson::Value v = njson::Value::makeObject();
    if (c.hasProfile) v.set("layout") = njson::Value::makeString(profileId(c.profile));
    if (c.hasSwap) v.set("swap") = njson::Value::makeBool(c.swap);
    if (c.picked) v.set("picked") = njson::Value::makeNumber((double)c.picked);
    return v;
}

}  // namespace

long long listedVersionCode(const std::string& listing, const std::string& pkg) {
    const std::string head = "package:" + pkg + " ", key = "versionCode:";
    for (size_t pos = 0; pos < listing.size();) {
        const size_t end = std::min(listing.find('\n', pos), listing.size());
        const std::string line = listing.substr(pos, end - pos);
        pos = end + 1;
        if (line.compare(0, head.size(), head) != 0) continue;
        const size_t at = line.find(key, head.size());
        if (at == std::string::npos || at + key.size() >= line.size()) continue;
        if (!std::isdigit((unsigned char)line[at + key.size()])) continue;
        return strtoll(line.c_str() + at + key.size(), nullptr, 10);
    }
    return -1;
}

bool parseChoices(const std::string& text, Choices* out) {
    *out = Choices();
    njson::Value root;
    if (!njson::parse(text, &root) || !root.isObject()) return false;
    out->counter = (long long)root.getInt("counter", 0);
    if (const njson::Value* s = root.find("systems"); s && s->isObject())
        for (const auto& kv : s->obj) {
            Choice c;
            if (choiceFrom(kv.second, false, &c)) out->systems[kv.first] = c;
        }
    if (const njson::Value* g = root.find("games"); g && g->isObject())
        for (const auto& kv : g->obj) {
            Choice c;
            if (choiceFrom(kv.second, true, &c) && (c.hasProfile || c.hasSwap || c.picked)) out->games[kv.first] = c;
        }
    if (const njson::Value* k = root.find("kept"); k && k->isArray())
        for (const auto& e : k->arr)
            if (e.isString()) out->kept.insert(e.str);
    if (const njson::Value* m = root.find("watermelonGames"); m && m->isObject())
        for (const auto& kv : m->obj)
            if (kv.second.isString() && !kv.second.str.empty()) out->melonGames[kv.first] = kv.second.str;
    // The next pick is newer than every pick here, also in a file whose counter is missing or too low.
    for (const auto* list : {&out->systems, &out->games})
        for (const auto& kv : *list) out->counter = std::max(out->counter, kv.second.picked);
    return true;
}

std::string choicesText(const Choices& c) {
    njson::Value root = njson::Value::makeObject();
    root.set("version") = njson::Value::makeNumber(1);
    root.set("counter") = njson::Value::makeNumber((double)c.counter);
    njson::Value& s = root.set("systems");
    s = njson::Value::makeObject();
    for (const auto& kv : c.systems) s.set(kv.first) = choiceTo(kv.second);
    njson::Value& g = root.set("games");
    g = njson::Value::makeObject();
    for (const auto& kv : c.games)
        if (kv.second.hasProfile || kv.second.hasSwap || kv.second.picked) g.set(kv.first) = choiceTo(kv.second);
    njson::Value& k = root.set("kept");
    k = njson::Value::makeArray();
    for (const auto& p : c.kept) k.arr.push_back(njson::Value::makeString(p));
    if (!c.melonGames.empty()) {
        njson::Value& m = root.set("watermelonGames");
        m = njson::Value::makeObject();
        for (const auto& kv : c.melonGames) m.set(kv.first) = njson::Value::makeString(kv.second);
    }
    return njson::serialize(root, true) + "\n";
}

Choices loadChoices(const std::string& path, bool* unreadable) {
    Choices c;
    std::string text;
    const bool ok = readSmall(path, &text) ? blank(text) || parseChoices(text, &c) : !onDisk(path);
    if (unreadable) *unreadable = !ok;
    return c;
}

bool saveChoices(const std::string& path, const Choices& c) { return atomicfile::writeFile(path, choicesText(c), 0600); }

Resolved resolve(const Choices& c, Console con, const std::string& key) {
    Resolved r;
    long long sysPicked = 0;
    if (auto it = c.systems.find(systemKey(con)); it != c.systems.end()) {
        if (it->second.hasProfile) r.profile = it->second.profile;
        if (it->second.hasSwap) r.swap = it->second.swap;
        sysPicked = it->second.picked;
    }
    r.picked = sysPicked;
    if (!key.empty())
        if (auto it = c.games.find(key); it != c.games.end()) {
            if (it->second.hasProfile) { r.profile = it->second.profile; r.fromGame = true; }
            if (it->second.hasSwap) { r.swap = it->second.swap; r.fromGame = true; }
            r.picked = std::max(r.picked, it->second.picked);
        }
    return r;
}

std::vector<std::string> consolePackages(Console con) {
    if (con == Console::kDs) return {kMelonPkg, kSeedlessPkg};
    return {kAzaharPkg};
}

Console consoleOf(const std::string& pkg, bool* known) {
    *known = true;
    if (pkg == kMelonPkg || pkg == kSeedlessPkg) return Console::kDs;
    if (pkg == kAzaharPkg) return Console::k3ds;
    *known = false;
    return Console::kDs;
}

namespace {

void picked(Choices* c, Console con, Choice* e) {
    e->picked = ++c->counter;
    for (const auto& p : consolePackages(con)) c->kept.erase(p);
}

}  // namespace

void cycleSystem(Choices* c, Console con, Item item) {
    Choice& e = c->systems[systemKey(con)];
    if (!e.hasProfile) { e.hasProfile = true; e.profile = Profile::kAuto; }
    if (!e.hasSwap) { e.hasSwap = true; e.swap = false; }
    if (item == Item::kLayout) e.profile = nextProfile(e.profile);
    else e.swap = !e.swap;
    picked(c, con, &e);
}

void cycleGame(Choices* c, Console con, const std::string& key, Item item) {
    if (key.empty()) return;
    Choice& e = c->games[key];
    if (item == Item::kLayout) {
        // System Default -> Auto -> ... -> Emulator's own -> System Default
        if (!e.hasProfile) { e.hasProfile = true; e.profile = Profile::kAuto; }
        else if (e.profile == Profile::kOwn) e.hasProfile = false;
        else e.profile = nextProfile(e.profile);
    } else {
        // System Default -> Off -> On -> System Default
        if (!e.hasSwap) { e.hasSwap = true; e.swap = false; }
        else if (!e.swap) e.swap = true;
        else e.hasSwap = false;
    }
    // Back at System Default for both, the entry holds this pick alone: this game's next launch writes the
    // system's choice, and the other games, for which nothing was picked, keep a layout changed in the app.
    picked(c, con, &e);
}

std::string systemValue(const Choices& c, Console con, Item item) {
    const Resolved r = resolve(c, con, std::string());
    if (item == Item::kLayout) return profileLabel(r.profile);
    return r.swap ? "On" : "Off";
}

std::string gameValue(const Choices& c, Console, const std::string& key, Item item) {
    auto it = c.games.find(key);
    if (item == Item::kLayout) {
        if (it == c.games.end() || !it->second.hasProfile) return "System Default";
        return profileLabel(it->second.profile);
    }
    if (it == c.games.end() || !it->second.hasSwap) return "System Default";
    return it->second.swap ? "On" : "Off";
}

bool melonGameValue(const Choices& c, const std::string& key, Item item, std::string* value) {
    auto it = c.melonGames.find(key);
    if (it == c.melonGames.end()) return false;
    Profile p;
    bool swap = false;
    if (!melonIdProfile(it->second, &p, &swap)) {
        *value = profileLabel(Profile::kOwn);   // a layout of the user's in WatermelonDS
        return true;
    }
    *value = item == Item::kLayout ? profileLabel(p) : swap ? "On" : "Off";
    return true;
}

// ---------------------------------------------------------------- WatermelonDS

namespace {

// Thimsy's fixed layout ids: index 1..5 the resolved profiles, +10 when swapped.
std::string melonId(int index) {
    char b[64];
    snprintf(b, sizeof b, "7468696d-7379-4473-9000-0000000000%02d", index);
    return b;
}

int profileIndex(Profile p) {
    switch (p) {
        case Profile::kSingle: return 1;
        case Profile::kStacked: return 2;
        case Profile::kStackedBL: return 3;
        case Profile::kSide: return 4;
        case Profile::kSideBL: return 5;
        case Profile::kAuto: return 6;
        default: return 1;
    }
}

bool profileOfIndex(int i, Profile* p) {
    for (Profile q : {Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide, Profile::kSideBL,
                      Profile::kAuto})
        if (profileIndex(q) == i) { *p = q; return true; }
    return false;
}

njson::Value num(double v) { return njson::Value::makeNumber(v); }
njson::Value str(const std::string& s) { return njson::Value::makeString(s); }
njson::Value null() { return njson::Value(); }

njson::Value rectJ(const Rect& r) {
    njson::Value v = njson::Value::makeObject();
    v.set("x") = num(r.x);
    v.set("y") = num(r.y);
    v.set("width") = num(r.w);
    v.set("height") = num(r.h);
    return v;
}

njson::Value component(const Rect& r, const char* name) {
    njson::Value v = njson::Value::makeObject();
    v.set("rect") = rectJ(r);
    v.set("component") = str(name);
    v.set("alpha") = num(1);       // as the app saves it (PositionedLayoutComponentDto)
    v.set("onTop") = njson::Value::makeBool(false);
    return v;
}

njson::Value displayJ(int id, const char* type, Size s) {
    njson::Value v = njson::Value::makeObject();
    v.set("id") = num(id);
    v.set("type") = str(type);
    v.set("width") = num(s.w);
    v.set("height") = num(s.h);
    return v;
}

njson::Value screenLayout(const njson::Value* components) {
    njson::Value v = njson::Value::makeObject();
    v.set("backgroundId") = null();
    v.set("backgroundMode") = str("FIT_CENTER");
    v.set("components") = components ? *components : null();
    return v;
}

njson::Value variantKey(Size ui, const njson::Value& main, const njson::Value* second) {
    njson::Value v = njson::Value::makeObject();
    njson::Value& u = v.set("uiSize");
    u = njson::Value::makeObject();
    u.set("x") = num(ui.w);
    u.set("y") = num(ui.h);
    njson::Value& in = v.set("insets");
    in = njson::Value::makeObject();
    in.set("left") = num(0);
    in.set("top") = num(0);
    in.set("right") = num(0);
    in.set("bottom") = num(0);
    v.set("orientation") = str(ui.h > ui.w ? "PORTRAIT" : "LANDSCAPE");
    v.set("folds") = njson::Value::makeArray();
    njson::Value& d = v.set("displays");
    d = njson::Value::makeObject();
    d.set("mainScreenDisplay") = main;
    d.set("secondaryScreenDisplay") = second ? *second : null();
    return v;
}

njson::Value entry(const njson::Value& key, const njson::Value& mainLayout, const njson::Value& secondLayout) {
    njson::Value e = njson::Value::makeObject();
    e.set("variant") = key;
    njson::Value& l = e.set("layout");
    l = njson::Value::makeObject();
    l.set("mainScreenLayoutDto") = mainLayout;
    l.set("secondaryScreenLayoutDto") = secondLayout;
    return e;
}

// One screen fitted 4:3 (or 5:3) and centred in a display.
Rect fitOne(Size scr, Size d) {
    const double S = std::min((double)d.w / scr.w, (double)d.h / scr.h);
    return pixels({(d.w - scr.w * S) / 2, (d.h - scr.h * S) / 2, scr.w * S, scr.h * S}, d.w, d.h);
}

void addUnique(std::vector<Size>* v, Size s) {
    if (s.w > 0 && s.h > 0 && std::find(v->begin(), v->end(), s) == v->end()) v->push_back(s);
}

// The two screen layouts (main, secondary) of one variant. One display: the profile's geometry at
// that size (Auto resolved for it). Dual Screen (`second` set): one console screen per display,
// whatever the profile (Q5): the top screen on display 0, the bottom (touch) screen on the other;
// Swapped the other way.
std::pair<njson::Value, njson::Value> variantLayouts(Console c, Profile p, bool swap, Size ui, const Size* second) {
    if (!second) {
        const Geometry g = layout(c, p, swap, ui.w, ui.h);
        njson::Value comps = njson::Value::makeArray();
        if (g.showTop) comps.arr.push_back(component(pixels(g.top, ui.w, ui.h), "TOP_SCREEN"));
        if (g.showBottom) comps.arr.push_back(component(pixels(g.bottom, ui.w, ui.h), "BOTTOM_SCREEN"));
        return {screenLayout(&comps), screenLayout(nullptr)};
    }
    const Size topS = screenSize(c, true), botS = screenSize(c, false);
    njson::Value mainComps = njson::Value::makeArray(), secComps = njson::Value::makeArray();
    mainComps.arr.push_back(component(fitOne(swap ? botS : topS, ui), swap ? "BOTTOM_SCREEN" : "TOP_SCREEN"));
    secComps.arr.push_back(component(fitOne(swap ? topS : botS, *second), swap ? "TOP_SCREEN" : "BOTTOM_SCREEN"));
    return {screenLayout(&mainComps), screenLayout(&secComps)};
}

njson::Value layoutHead(Profile p, bool swap) {
    njson::Value e = njson::Value::makeObject();
    e.set("id") = str(melonLayoutId(p, swap));
    e.set("name") = str(std::string("Thimsy ") + profileLabel(p) + (swap ? " (Swapped)" : ""));
    e.set("type") = str("CUSTOM");
    e.set("orientation") = str("FOLLOW_SYSTEM");
    e.set("useCustomOpacity") = njson::Value::makeBool(false);
    e.set("opacity") = num(50);
    return e;
}

}  // namespace

std::string melonLayoutId(Profile p, bool swap) { return melonId(profileIndex(p) + (swap ? 10 : 0)); }

bool isMelonThimsyId(const std::string& id) {
    for (int i = 1; i <= 6; i++)
        if (id == melonId(i) || id == melonId(i + 10)) return true;
    return false;
}

bool melonIdProfile(const std::string& id, Profile* p, bool* swap) {
    for (int i = 1; i <= 6; i++)
        for (bool sw : {false, true})
            if (id == melonId(i + (sw ? 10 : 0)) && profileOfIndex(i, p)) {
                *swap = sw;
                return true;
            }
    return false;
}

namespace {

std::string percentDecode(const std::string& in) {
    std::string out;
    for (size_t i = 0; i < in.size(); i++) {
        if (in[i] == '%' && i + 2 < in.size() && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {
            out += (char)strtol(in.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += in[i];
        }
    }
    return out;
}

// The file a WatermelonDS ROM uri names, as a path ("" not known): a document of the external storage
// provider ("primary:ROMs/nds/a.nds" is /sdcard/ROMs/nds/a.nds, "1234-ABCD:..." /storage/1234-ABCD/...,
// "raw:/path"), or a file:// uri.
std::string melonUriPath(const std::string& uri) {
    if (uri.rfind("file://", 0) == 0) return percentDecode(uri.substr(7));
    if (uri.rfind("content://com.android.externalstorage.documents/", 0) != 0) return std::string();
    size_t at = uri.rfind("/document/");
    const size_t skip = at != std::string::npos ? 10 : 6;
    if (at == std::string::npos) at = uri.rfind("/tree/");
    if (at == std::string::npos) return std::string();
    const std::string doc = percentDecode(uri.substr(at + skip));
    if (doc.rfind("raw:", 0) == 0) return doc.substr(4);
    const size_t colon = doc.find(':');
    if (colon == std::string::npos) return std::string();
    const std::string vol = doc.substr(0, colon), rel = doc.substr(colon + 1);
    const bool home = vol == "home";   // the provider's own name for the Documents folder
    return (home || vol == "primary" ? std::string("/sdcard") : "/storage/" + vol) + (home ? "/Documents/" : "/") + rel;
}

}  // namespace

bool melonGameLayout(const std::string& romDataJson, const std::string& romPath, std::string* layoutId) {
    layoutId->clear();
    njson::Value root;
    if (romPath.empty() || !njson::parse(romDataJson, &root) || !root.isArray()) return false;
    const std::string want = romKey(romPath);
    const size_t slash = romPath.rfind('/');
    const std::string name = slash == std::string::npos ? romPath : romPath.substr(slash + 1);
    const njson::Value* hit = nullptr;
    const njson::Value* byName = nullptr;
    int named = 0;
    for (const auto& e : root.arr) {
        if (!e.isObject()) continue;
        const std::string path = melonUriPath(e.getString("uri"));
        if (!path.empty() && romKey(path) == want) { hit = &e; break; }
        // Its uri names another file: a game of the same name in another folder, not this one.
        if (path.empty() && e.getString("fileName") == name) { byName = &e; named++; }
    }
    if (!hit && named == 1) hit = byName;
    if (!hit) return false;
    if (const njson::Value* cfg = hit->find("config"); cfg && cfg->isObject())
        if (const njson::Value* id = cfg->find("layoutId"); id && id->isString()) *layoutId = id->str;
    return true;
}

std::string melonCycleValue(bool swap, Mode mode) {
    if (mode == Mode::kDual) return setValue({kMelonNoCycleId});
    std::vector<std::string> ids;
    for (Profile p : {Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide, Profile::kSideBL})
        ids.push_back(melonLayoutId(p, swap));
    return setValue(ids);
}

std::vector<Size> monitorSizes() { return {{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}}; }

std::vector<Size> knownSizes() {
    std::vector<Size> v{{720, 720},   {640, 480},   {960, 720},   {1024, 768}, {1280, 960}, {1280, 720},
                        {1920, 1080}, {2560, 1440}, {3840, 2160}, {960, 544},  {960, 640},  {1620, 1080},
                        {1600, 1440}, {1334, 750},  {1240, 1080}, {1080, 1240}, {800, 480}, {480, 800}};
    return v;
}

MelonSizes melonSizes(const Screens& s) {
    MelonSizes m;
    const Size panel = s.panel.w > 0 ? s.panel : (s.mode == Mode::kHandheld ? s.main : Size{});
    m.panel = panel;
    addUnique(&m.single, panel);
    std::vector<Size> monitors = monitorSizes();
    // The monitor seen now, when it is not one of Thimsy's four (never the panel).
    if (s.mode == Mode::kDocked) addUnique(&monitors, s.main);
    if (s.mode == Mode::kDual && !s.secondBuiltIn) addUnique(&monitors, s.panelMain ? s.second : s.main);
    for (Size mon : monitors) addUnique(&m.single, mon);
    addUnique(&m.single, s.main);
    if (panel.w > 0)
        for (Size mon : monitors) {
            m.dual.push_back({mon, panel});                                          // monitor as main
            if (s.mode == Mode::kDual && s.panelMain) m.dual.push_back({panel, mon});   // panel as main
        }
    if (s.mode == Mode::kDual && s.secondBuiltIn && s.main.w > 0 && s.second.w > 0) m.dual.push_back({s.main, s.second});
    return m;
}

njson::Value melonLayout(Console c, Profile p, bool swap, const MelonSizes& sizes) {
    if (p == Profile::kOwn) p = Profile::kSingle;
    njson::Value e = layoutHead(p, swap);
    njson::Value& variants = e.set("layoutVariants");
    variants = njson::Value::makeArray();
    static const char* const kTypes[] = {"BUILT_IN", "EXTERNAL"};
    for (const Size ui : sizes.single) {
        const auto lay = variantLayouts(c, p, swap, ui, nullptr);
        // The app types a display by its name: exactly "Built-in Screen" is BUILT_IN, anything else
        // (a monitor; "Built-in Screen (port 0)" as recorded for the Cube) EXTERNAL. The panel's size is
        // written both ways until device test T9 shows the names.
        for (const char* type : kTypes) {
            if (!strcmp(type, "BUILT_IN") && !(ui == sizes.panel)) continue;
            variants.arr.push_back(entry(variantKey(ui, displayJ(0, type, ui), nullptr), lay.first, lay.second));
        }
    }
    // Dual Screen: both displays' types written both ways (display 0 may keep the panel's name when
    // the monitor takes it; TODO.md T9). The secondary's id is not matched by the app.
    for (const auto& pr : sizes.dual) {
        const auto lay = variantLayouts(c, p, swap, pr.first, &pr.second);
        for (const char* mainType : kTypes)
            for (const char* secType : kTypes) {
                const njson::Value second = displayJ(2, secType, pr.second);
                variants.arr.push_back(entry(variantKey(pr.first, displayJ(0, mainType, pr.first), &second), lay.first,
                                             lay.second));
            }
    }
    return e;
}

namespace {

njson::Value canonical(const njson::Value& v) {
    if (v.isObject()) {
        std::vector<std::pair<std::string, njson::Value>> kids;
        for (const auto& kv : v.obj)
            if (!kv.second.isNull()) kids.emplace_back(kv.first, canonical(kv.second));
        std::sort(kids.begin(), kids.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        njson::Value o = njson::Value::makeObject();
        o.obj = std::move(kids);
        return o;
    }
    if (v.isArray()) {
        njson::Value a = njson::Value::makeArray();
        for (const auto& e : v.arr) a.arr.push_back(canonical(e));
        return a;
    }
    return v;
}

}  // namespace

std::string entryHash(const njson::Value& e) { return nanoowned::sha256Hex(njson::serialize(canonical(e), false)); }

bool melonEntryIsNanos(Console c, const njson::Value& e) {
    if (!e.isObject()) return false;
    const std::string id = e.getString("id");
    if (!isMelonThimsyId(id)) return false;
    const int idx = atoi(id.substr(id.size() - 2).c_str());
    const bool swap = idx > 10;
    Profile p;
    if (!profileOfIndex(swap ? idx - 10 : idx, &p)) return false;
    // The layout's own fields.
    njson::Value head = e;
    head.obj.erase(std::remove_if(head.obj.begin(), head.obj.end(),
                                  [](const auto& kv) { return kv.first == "layoutVariants"; }),
                   head.obj.end());
    if (entryHash(head) != entryHash(layoutHead(p, swap))) return false;
    const njson::Value* vs = e.find("layoutVariants");
    if (!vs || !vs->isArray()) return false;
    // Every variant: its key as it is, its screens as Nano lays them out for that key.
    for (const auto& v : vs->arr) {
        const njson::Value* key = v.find("variant");
        if (!key || !key->isObject()) return false;
        const njson::Value* ui = key->find("uiSize");
        const njson::Value* d = key->find("displays");
        if (!ui || !d) return false;
        const Size u{ui->getInt("x"), ui->getInt("y")};
        if (u.w <= 0 || u.h <= 0) return false;
        const njson::Value* sd = d->find("secondaryScreenDisplay");
        Size second;
        const bool dual = sd && sd->isObject();
        if (dual) second = {sd->getInt("width"), sd->getInt("height")};
        if (dual && (second.w <= 0 || second.h <= 0)) return false;
        auto gives = [&](Profile q) {
            const auto lay = variantLayouts(c, q, swap, u, dual ? &second : nullptr);
            return entryHash(v) == entryHash(entry(*key, lay.first, lay.second));
        };
        // Auto also as an older Nano resolved it.
        if (!gives(p) && (p != Profile::kAuto || !gives(autoProfileBefore(c, swap, u.w, u.h)))) return false;
    }
    return true;
}

bool arrayElements(const std::string& text, std::vector<std::string>* out) {
    out->clear();
    size_t i = text.find_first_not_of(" \t\r\n");
    if (i == std::string::npos || text[i] != '[') return false;
    i++;
    int depth = 0;
    bool inStr = false;
    size_t start = std::string::npos;
    for (; i < text.size(); i++) {
        const char ch = text[i];
        if (inStr) {
            if (ch == '\\') i++;
            else if (ch == '"') inStr = false;
            continue;
        }
        if (ch == '"') { inStr = true; if (start == std::string::npos) start = i; continue; }
        if (ch == '{' || ch == '[') { if (depth == 0 && start == std::string::npos) start = i; depth++; continue; }
        if (ch == '}' || ch == ']') {
            if (depth == 0) {   // the array's own end
                if (start != std::string::npos) out->push_back(trim(text.substr(start, i - start)));
                return text.find_first_not_of(" \t\r\n", i + 1) == std::string::npos;
            }
            depth--;
            continue;
        }
        if (ch == ',' && depth == 0) {
            if (start == std::string::npos) return false;
            out->push_back(trim(text.substr(start, i - start)));
            start = std::string::npos;
            continue;
        }
        if (start == std::string::npos && ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') start = i;
    }
    return false;
}

bool melonEntryValid(const njson::Value& e, std::string* why) {
    auto bad = [&](const std::string& w) { if (why) *why = w; return false; };
    if (!e.isObject()) return bad("not an object");
    const std::string id = e.getString("id");
    if (id.size() != 36 || id[8] != '-' || id[13] != '-' || id[18] != '-' || id[23] != '-') return bad("id");
    for (size_t i = 0; i < id.size(); i++)
        if (i != 8 && i != 13 && i != 18 && i != 23 && !isxdigit((unsigned char)id[i])) return bad("id");
    if (e.getString("type") != "CUSTOM") return bad("type");
    if (e.getString("orientation") != "FOLLOW_SYSTEM") return bad("orientation");
    const njson::Value* vs = e.find("layoutVariants");
    if (!vs || !vs->isArray() || vs->arr.empty()) return bad("layoutVariants");
    for (const auto& le : vs->arr) {
        const njson::Value* var = le.find("variant");
        const njson::Value* lay = le.find("layout");
        if (!var || !lay) return bad("variant/layout");
        const std::string o = var->getString("orientation");   // read case-sensitively (enumValueOf)
        if (o != "LANDSCAPE" && o != "PORTRAIT") return bad("variant orientation");
        if (!var->find("uiSize") || !var->find("insets") || !var->find("folds") || !var->find("displays"))
            return bad("variant key");
        const njson::Value* d = var->find("displays");
        const njson::Value* m = d->find("mainScreenDisplay");
        if (!m || !m->isObject()) return bad("mainScreenDisplay");
        const njson::Value* sd = d->find("secondaryScreenDisplay");
        for (const njson::Value* x : {m, sd}) {
            if (!x || x->isNull()) continue;
            const std::string t = x->getString("type");
            if (t != "BUILT_IN" && t != "EXTERNAL") return bad("display type");
        }
        const njson::Value* ms = lay->find("mainScreenLayoutDto");
        const njson::Value* ss = lay->find("secondaryScreenLayoutDto");
        if (!ms || !ms->isObject() || !ss || !ss->isObject()) return bad("screen layouts");
        if (ms->getString("backgroundMode").empty() || ss->getString("backgroundMode").empty()) return bad("backgroundMode");
        const njson::Value* mc = ms->find("components");
        if (!mc || !mc->isArray()) return bad("main components");   // null would take the Default's
        const bool dual = sd && !sd->isNull();
        const njson::Value* sc = ss->find("components");
        if (dual && (!sc || !sc->isArray())) return bad("secondary components");
        for (const njson::Value* list : {mc, sc}) {
            if (!list || !list->isArray()) continue;
            for (const auto& c : list->arr) {
                const std::string n = c.getString("component");
                if (n != "TOP_SCREEN" && n != "BOTTOM_SCREEN") return bad("component");
                if (!c.find("rect")) return bad("rect");
            }
        }
    }
    return true;
}

bool melonMerge(const std::string& existing, const std::vector<njson::Value>& entries,
                const std::map<std::string, std::string>& owned, MelonMerge* out,
                const std::function<bool(const njson::Value&)>& nanos) {
    *out = MelonMerge();
    std::vector<std::string> raw;
    if (!trim(existing).empty()) {
        njson::Value all;
        if (!njson::parse(existing, &all) || !all.isArray()) return false;
        for (const auto& e : all.arr)
            if (!e.isObject()) return false;
        if (!arrayElements(existing, &raw) || raw.size() != all.arr.size()) return false;
    }
    std::map<std::string, const njson::Value*> mine;
    for (const auto& e : entries) mine[e.getString("id")] = &e;
    std::set<std::string> placed;
    std::vector<std::string> parts;
    for (const auto& r : raw) {
        njson::Value e;
        njson::parse(r, &e);
        const std::string id = e.getString("id");
        auto it = mine.find(id);
        if (it == mine.end() || placed.count(id)) {
            if (it != mine.end()) continue;   // a second copy of a Thimsy id: dropped (the app keys by id)
            parts.push_back(r);
            continue;
        }
        placed.insert(id);
        const std::string now = entryHash(e), want = entryHash(*it->second);
        auto rec = owned.find(id);
        if (now == want) {
            parts.push_back(r);
            out->written[id] = now;
        } else if ((rec != owned.end() && rec->second == now) || (nanos && nanos(e))) {
            parts.push_back(njson::serialize(*it->second, false));
            out->written[id] = want;
        } else {
            parts.push_back(r);   // the user's edit (or one Nano has no record of): theirs
            out->kept.push_back(id);
        }
    }
    for (const auto& e : entries) {
        const std::string id = e.getString("id");
        if (placed.count(id)) continue;
        parts.push_back(njson::serialize(e, false));
        out->written[id] = entryHash(e);
    }
    std::string t = "[";
    for (size_t i = 0; i < parts.size(); i++) t += (i ? "," : "") + parts[i];
    out->text = t + "]";
    return true;
}

// ---------------------------------------------------------------- SharedPreferences

namespace {

// The lines [first, last] of a pref: one line, or a string set's <set name=...> ... </set> block.
bool prefLines(const std::vector<std::string>& lines, const std::string& name, size_t* first, size_t* last) {
    const std::string attr = "name=\"" + xmlEscape(name) + "\"";
    for (size_t i = 0; i < lines.size(); i++) {
        const size_t at = lines[i].find(attr);
        if (at == std::string::npos) continue;
        const size_t lt = lines[i].find('<');
        if (lt == std::string::npos || lt > at) continue;
        *first = *last = i;
        if (lines[i].compare(lt, 5, "<set ") == 0 && lines[i].find("/>") == std::string::npos
            && lines[i].find("</set>") == std::string::npos) {
            size_t j = i + 1;
            while (j < lines.size() && lines[j].find("</set>") == std::string::npos) j++;
            *last = j < lines.size() ? j : lines.size() - 1;
        }
        return true;
    }
    return false;
}

}  // namespace

std::string setValue(std::vector<std::string> items) {
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
    std::string out;
    for (const auto& i : items) out += (out.empty() ? "" : ",") + i;
    return out;
}

bool prefGet(const std::string& xml, const std::string& name, std::string* value, std::string* type) {
    const std::string attr = "name=\"" + xmlEscape(name) + "\"";
    const std::vector<std::string> all = splitLines(xml);
    size_t first = 0, last = 0;
    if (prefLines(all, name, &first, &last) && all[first].find("<set ") != std::string::npos) {
        // A string set: its members sorted, joined by ',' (setValue).
        if (type) *type = "set";
        std::vector<std::string> items;
        for (size_t i = first; i <= last; i++) {
            const std::string& l = all[i];
            for (size_t a = l.find("<string>"); a != std::string::npos; a = l.find("<string>", a + 1)) {
                const size_t b = l.find("</string>", a);
                if (b == std::string::npos) break;
                items.push_back(xmlUnescape(l.substr(a + 8, b - a - 8)));
            }
        }
        *value = setValue(items);
        return true;
    }
    for (const auto& line : all) {
        const size_t at = line.find(attr);
        if (at == std::string::npos) continue;
        const size_t lt = line.find('<');
        if (lt == std::string::npos || lt > at) continue;
        const size_t sp = line.find_first_of(" \t", lt);
        const std::string t = line.substr(lt + 1, sp - lt - 1);
        if (type) *type = t;
        size_t v = line.find("value=\"", at);
        if (v != std::string::npos) {
            v += 7;
            *value = xmlUnescape(line.substr(v, line.find('"', v) - v));
        } else {
            const size_t a = line.find('>', at), b = line.find("</", at);
            *value = (a != std::string::npos && b != std::string::npos && b > a) ? xmlUnescape(line.substr(a + 1, b - a - 1))
                                                                                  : std::string();
        }
        return true;
    }
    if (type) type->clear();
    value->clear();
    return false;
}

std::string emptyPrefs() { return "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n</map>\n"; }

bool prefSet(std::string* xml, const std::vector<Pref>& prefs) {
    std::vector<std::string> lines = splitLines(*xml);
    for (auto& l : lines)
        if (trim(l) == "<map />" || trim(l) == "<map/>") {
            l = "<map>";
            lines.push_back("</map>");
            break;
        }
    for (const auto& p : prefs) {
        const std::string attr = "name=\"" + xmlEscape(p.name) + "\"";
        std::vector<std::string> block;
        if (p.type == "set") {
            // As Android writes a string set (p.value: its members joined by ',').
            std::vector<std::string> items;
            for (size_t from = 0; !p.value.empty() && from <= p.value.size();) {
                const size_t c = p.value.find(',', from);
                items.push_back(p.value.substr(from, c == std::string::npos ? std::string::npos : c - from));
                if (c == std::string::npos) break;
                from = c + 1;
            }
            if (items.empty()) {
                block.push_back("    <set " + attr + " />");
            } else {
                block.push_back("    <set " + attr + ">");
                for (const auto& it : items) block.push_back("        <string>" + xmlEscape(it) + "</string>");
                block.push_back("    </set>");
            }
        } else {
            block.push_back(p.type == "string" ? "    <string " + attr + ">" + xmlEscape(p.value) + "</string>"
                                               : "    <" + p.type + " " + attr + " value=\"" + xmlEscape(p.value) + "\" />");
        }
        size_t first = 0, last = 0;
        if (prefLines(lines, p.name, &first, &last)) {
            lines.erase(lines.begin() + first, lines.begin() + last + 1);
            lines.insert(lines.begin() + first, block.begin(), block.end());
            continue;
        }
        size_t end = lines.size();
        for (size_t i = 0; i < lines.size(); i++)
            if (lines[i].find("</map>") != std::string::npos) { end = i; break; }
        if (end == lines.size()) return false;
        lines.insert(lines.begin() + end, block.begin(), block.end());
    }
    *xml = joinLines(lines);
    return true;
}

bool prefErase(std::string* xml, const std::string& name) {
    std::vector<std::string> lines = splitLines(*xml);
    size_t first = 0, last = 0;
    if (!prefLines(lines, name, &first, &last)) return false;
    lines.erase(lines.begin() + first, lines.begin() + last + 1);
    *xml = joinLines(lines);
    return true;
}

// ---------------------------------------------------------------- SeedlessDS

namespace {

void fitAspect(double maxW, double maxH, double* w, double* h) {
    const double a = 256.0 / 192.0;
    if (maxW / maxH > a) { *w = maxH * a; *h = maxH; }
    else { *w = maxW; *h = maxW / a; }
}

Nudge solve(const RectF& base, const RectF& target, int w, int h) {
    Nudge n;
    if (base.w <= 0) return n;
    const double cx = w / 2.0, cy = h / 2.0;
    n.scale = target.w / base.w;
    n.offx = (target.x - cx - (base.x - cx) * n.scale) / w;
    n.offy = (target.y - cy - (base.y - cy) * n.scale) / h;
    return n;
}

Pref pb(const char* n, bool v) { return {n, "boolean", v ? "true" : "false"}; }
Pref pi(const char* n, int v) { return {n, "int", std::to_string(v)}; }
Pref pf(const char* n, double v) { return {n, "float", fmtFloat(v)}; }

}  // namespace

RectF seedlessBase(bool right, int w, int h) {
    const double half = w / 2.0;
    double sw, sh;
    fitAspect(half, h, &sw, &sh);
    const double y = (h - sh) / 2;
    return {right ? half + (half - sw) / 2 : (half - sw) / 2, y, sw, sh};
}

RectF seedlessXform(const RectF& r, int w, int h, const Nudge& n) {
    const double cx = w / 2.0, cy = h / 2.0;
    return {cx + (r.x - cx) * n.scale + n.offx * w, cy + (r.y - cy) * n.scale + n.offy * h, r.w * n.scale, r.h * n.scale};
}

bool seedlessMoved(Profile p) { return p == Profile::kStacked || p == Profile::kStackedBL; }

SeedlessNudges seedlessNudges(const Geometry& g, int w, int h, bool before) {
    SeedlessNudges n;
    if (!g.showTop || !g.showBottom || w <= 0 || h <= 0) return n;
    if (!before && !seedlessMoved(g.profile)) return n;
    n.top = solve(seedlessBase(false, w, h), g.top, w, h);
    n.bot = solve(seedlessBase(true, w, h), g.bottom, w, h);
    return n;
}

std::vector<Pref> seedlessConfig(const Geometry& g, Mode mode, bool swap, int rotation, bool before) {
    // One of the app's own layouts, with its own swap.
    const bool own = mode != Mode::kDual && !before && !seedlessMoved(g.profile);
    std::vector<Pref> v{pb("_IntegerScale", false), pb("_DsKeepRatio", true), pb("_DsSameSize", false),
                        pi("_RotationMode", rotation), pi("_ExtDisplayDelay", 0),
                        pi("_DefaultLayout", own && g.profile == Profile::kSideBL ? 1 : 0),
                        pb("_ScreenSwap", own && swap)};
    if (mode == Mode::kDual) {
        for (const Pref& p : {pi("_DualScreenPreset", swap ? 2 : 1), pi("_ExtDisplayType", 2),
                              pi("_ExtDisplayScreen", swap ? 0 : 1), pb("_SingleScreen", true),
                              pb("_SingleScreenBottom", swap), pi("_DsIntAlign", 1), pi("_DsExtAlign", 1),
                              pb("_DsIntFillW", false), pb("_DsIntFillH", false), pb("_DsExtFillW", false),
                              pb("_DsExtFillH", false), pi("_ExtDisplayBorder", 0)})
            v.push_back(p);
    } else {
        const bool single = g.profile == Profile::kSingle;
        for (const Pref& p : {pi("_DualScreenPreset", 0), pi("_ExtDisplayType", 0), pb("_SingleScreen", single),
                              pb("_SingleScreenBottom", single && swap && !own)})
            v.push_back(p);
        // What R3 goes to (s_5 puts one in the other's place): the other side by side layout. One screen
        // looks the same in both, so there R3 finds the layout in use and changes nothing.
        if (own) v.push_back(pi("_ScreenLayout2", g.profile == Profile::kSide ? 1 : 0));
    }
    return v;
}

std::vector<Pref> seedlessCtrl(const SeedlessNudges& n) {
    return {pf("top_scale", n.top.scale), pf("top_offx", n.top.offx), pf("top_offy", n.top.offy),
            pf("bot_scale", n.bot.scale), pf("bot_offx", n.bot.offx), pf("bot_offy", n.bot.offy),
            pf("screen_scale", n.top.scale), pf("screen_offx", n.top.offx), pf("screen_offy", n.top.offy),
            pf("ext_scale", 1.0)};
}

int32_t javaHash(const std::string& s) {
    uint32_t h = 0;
    auto unit = [&](uint32_t u) { h = 31u * h + u; };
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        uint32_t cp;
        int n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6) { cp = c & 0x1f; n = 2; }
        else if ((c >> 4) == 14) { cp = c & 0x0f; n = 3; }
        else if ((c >> 3) == 30) { cp = c & 0x07; n = 4; }
        else { cp = 0xfffd; n = 1; }
        if (i + n > s.size()) { cp = 0xfffd; n = 1; }
        for (int k = 1; k < n; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3f);
        i += n;
        if (cp >= 0x10000) {
            cp -= 0x10000;
            unit(0xd800 + (cp >> 10));
            unit(0xdc00 + (cp & 0x3ff));
        } else {
            unit(cp);
        }
    }
    return (int32_t)h;
}

namespace {

std::string seedlessSuffix(const std::string& profilesXml) {
    std::string cur;
    if (!prefGet(profilesXml, "_current", &cur) || cur.empty() || cur == "Default") return std::string();
    return "__" + std::to_string(javaHash(cur));
}

}  // namespace

std::string seedlessConfigName(const std::string& profilesXml) {
    return "seedless_config" + seedlessSuffix(profilesXml) + ".xml";
}

std::string seedlessPerGameName(const std::string& profilesXml, const std::string& romPath) {
    std::string base = romPath.substr(romPath.find_last_of('/') + 1);
    const size_t dot = base.find_last_of('.');
    if (dot != std::string::npos) base = base.substr(0, dot);
    return "pg" + seedlessSuffix(profilesXml) + "_" + std::to_string(javaHash(base)) + ".xml";
}

bool seedlessPerGameLayout(const std::string& pg) {
    std::string v;
    if (!prefGet(pg, "_HasPerGame", &v) || v != "true") return false;
    for (const char* k : {"_DefaultLayout", "_SingleScreen", "_SingleScreenBottom", "_ScreenSwap", "_DualScreenPreset",
                          "_ExtDisplayType", "_ExtDisplayScreen", "_IntegerScale"})
        if (prefGet(pg, k, &v)) return true;
    return false;
}

bool seedlessOwnLayout(const std::string& cfg) {
    std::string v;
    // 0 is the app's default; 1 is what build 43's ifUnset rule wrote, and Nano's own Side by Side Big +
    // Little.
    if (prefGet(cfg, "_DefaultLayout", &v) && v != "0" && v != "1") return true;
    if (prefGet(cfg, "_SingleScreen", &v) && v == "true") return true;
    if (prefGet(cfg, "_ScreenSwap", &v) && v == "true") return true;
    if (prefGet(cfg, "_DualScreenPreset", &v) && v != "0") return true;
    return false;
}

// ---------------------------------------------------------------- Azahar

Size azaharMinimum(int option, bool swap, double p) {
    switch (option) {
        case 1: return {swap ? 320 : 400, 240};
        case 3: return {720, 240};
        case 2: {
            const int lw = swap ? 320 : 400, lh = 240;
            const int sw = (int)((swap ? 400 : 320) / p), sh = (int)(240 / p);
            return {lw + sw, std::max(lh, sh)};   // MiddleRight; BelowLarge is handled by the caller
        }
        default: return {400, 480};
    }
}

std::string iniGet(const std::string& text, const std::string& section, const std::string& key, bool* found) {
    if (found) *found = false;
    std::string cur;
    for (const auto& raw : splitLines(text)) {
        const std::string l = trim(raw);
        if (l.empty() || l[0] == '#' || l[0] == ';') continue;
        if (l[0] == '[') { cur = l.substr(1, l.find(']') - 1); continue; }
        if (cur != section) continue;
        const size_t eq = l.find('=');
        if (eq == std::string::npos || trim(l.substr(0, eq)) != key) continue;
        if (found) *found = true;
        return trim(l.substr(eq + 1));
    }
    return std::string();
}

void iniSet(std::string* text, const std::string& section, const std::string& key, const std::string& value) {
    std::vector<std::string> lines = splitLines(*text);
    const std::string line = key + " = " + value;
    std::string cur;
    int sectionAt = -1, lastInSection = -1;
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string l = trim(lines[i]);
        if (!l.empty() && l[0] == '[') {
            cur = l.substr(1, l.find(']') - 1);
            if (cur == section) { sectionAt = (int)i; lastInSection = (int)i; }
            continue;
        }
        if (cur != section) continue;
        if (!l.empty() && l[0] != '#' && l[0] != ';') lastInSection = (int)i;
        const size_t eq = l.find('=');
        if (l.empty() || l[0] == '#' || l[0] == ';' || eq == std::string::npos) continue;
        if (trim(l.substr(0, eq)) == key) {
            lines[i] = line;
            *text = joinLines(lines);
            return;
        }
    }
    if (sectionAt < 0) {
        if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back("");
        lines.push_back("[" + section + "]");
        lines.push_back(line);
    } else {
        lines.insert(lines.begin() + lastInSection + 1, line);
    }
    *text = joinLines(lines);
}

AzaharPlan azaharPlan(const Geometry& g, Mode mode, int w, int h) {
    AzaharPlan a;
    auto L = [&](const char* k, const std::string& v) { a.ini.push_back({"Layout", k, v}); };
    // On/off settings as Azahar's settings screen writes them back (BooleanSetting: "true"/"false").
    L("screen_gap", "0");
    L("upright_screen", "false");
    a.ini.push_back({"Renderer", "use_integer_scaling", "false"});
    a.swapScreens = g.swap;
    if (mode == Mode::kDual) {
        L("layout_option", "1");
        L("aspect_ratio", "0");
        L("enable_secondary_display", "true");
        L("secondary_display_layout", "4");   // the other screen; follows the swap
        return a;
    }
    auto customKeys = [&](const char* prefix) {
        const Rect t = g.showTop ? pixels(g.top, w, h) : Rect{};
        const Rect b = g.showBottom ? pixels(g.bottom, w, h) : Rect{};
        const std::string p = prefix;
        L((p + "top_x").c_str(), std::to_string(t.x));
        L((p + "top_y").c_str(), std::to_string(t.y));
        L((p + "top_width").c_str(), std::to_string(t.w));
        L((p + "top_height").c_str(), std::to_string(t.h));
        L((p + "bottom_x").c_str(), std::to_string(b.x));
        L((p + "bottom_y").c_str(), std::to_string(b.y));
        L((p + "bottom_width").c_str(), std::to_string(b.w));
        L((p + "bottom_height").c_str(), std::to_string(b.h));
        // Read from [Renderer] (config.cpp; FloatSetting SECOND_SCREEN_OPACITY): the bottom screen of a
        // Custom layout drawn solid.
        a.ini.push_back({"Renderer", "custom_second_layer_opacity", "100"});
        // Each screen's own keys hold its own place: no swap, so Azahar exchanges nothing
        // (CustomFrameLayout swaps the two rects when swapped).
        a.swapScreens = false;
        a.custom = true;
    };
    if (h > w) {   // a portrait window: only Azahar's portrait layouts apply; Custom portrait for all
        L("portrait_layout_option", "1");
        customKeys("custom_portrait_");
        return a;
    }
    int option = 1;
    double p = 0;
    bool below = false;
    switch (g.profile) {
        case Profile::kSingle: option = 1; break;
        case Profile::kStacked: option = 0; break;
        case Profile::kSide: option = 3; break;
        case Profile::kStackedBL: option = 2; p = 1.0 / g.k; below = true; break;
        default: option = 2; p = 1.0 / g.k; break;
    }
    Size min = azaharMinimum(option, g.swap, p > 0 ? p : 1);
    if (option == 2 && below) {
        const int lw = g.swap ? 320 : 400, sw = (int)((g.swap ? 400 : 320) / p), sh = (int)(240 / p);
        min = {std::max(lw, sw), 240 + sh};
    }
    if (w < min.w || h < min.h) {
        L("layout_option", "5");
        customKeys("custom_");
        return a;
    }
    L("layout_option", std::to_string(option));
    if (option == 1) L("aspect_ratio", "0");
    if (option == 2) {
        L("small_screen_position", below ? "7" : "1");
        L("large_screen_proportion", fmtNum(p, 4));
        a.proportion = p;
    } else {
        // R3's big + little stop (azaharCycle) is Auto's arrangement here: its position and proportion
        // are written beside, so Azahar's Cycle Layout lands on Thimsy's Large Screen, not its default.
        const Geometry gb = layout(Console::k3ds, autoProfile(w, h), g.swap, w, h);
        const AzaharPlan pb = azaharPlan(gb, mode, w, h);
        if (!pb.custom)
            for (const auto& k : pb.ini)
                if (k.key == "small_screen_position" || k.key == "large_screen_proportion") a.beside.push_back(k);
    }
    return a;
}

std::vector<AzaharStop> azaharCycle(Profile chosen, bool swap, Mode mode, int w, int h) {
    if (chosen == Profile::kOwn) return {};
    if (mode == Mode::kDual) return {{1, chosen}};   // one screen per display: nothing to cycle
    if (w <= 0 || h <= 0 || h > w) return {};       // portrait: Azahar cycles its own two portrait layouts
    const Profile cur = chosen == Profile::kAuto ? autoProfile(w, h) : chosen;
    const bool curBL = cur == Profile::kStackedBL || cur == Profile::kSideBL;
    const Profile bl = curBL ? cur : autoProfile(w, h);
    std::vector<AzaharStop> out;
    for (Profile sp : {Profile::kSingle, Profile::kStacked, bl, Profile::kSide}) {
        const AzaharPlan ps = azaharPlan(layout(Console::k3ds, sp, swap, w, h), mode, w, h);
        if (ps.custom && sp != cur) continue;   // its preset would be cut off here
        int option = 1;
        for (const auto& k : ps.ini)
            if (k.key == "layout_option") option = atoi(k.value.c_str());
        // The big + little stop: the big + little profile chosen, else Auto (whose arrangement it is).
        const bool blStop = sp == Profile::kStackedBL || sp == Profile::kSideBL;
        out.push_back({option, blStop && !(chosen == Profile::kStackedBL || chosen == Profile::kSideBL) ? Profile::kAuto : sp});
    }
    return out;
}

std::string azaharCycleText(const std::vector<AzaharStop>& stops) {
    std::string out;
    for (const auto& s : stops) out += (out.empty() ? "" : ", ") + std::to_string(s.option);
    return out;
}

std::string azaharCycleMap(const std::vector<AzaharStop>& stops) {
    std::string out;
    for (const auto& s : stops) out += (out.empty() ? "" : ",") + std::to_string(s.option) + "=" + profileId(s.profile);
    return out;
}

std::vector<IniKey> azaharShaderKeys(bool on) {
    if (!on) return {};
    return {{"Renderer", "graphics_api", "1"}, {"Renderer", "filter_mode", "1"},
            {"Renderer", "pp_shader_name", "thimsy-sharp-bilinear"}};
}

// ---------------------------------------------------------------- the launch step

const char* ranName(Ran r) {
    switch (r) {
        case Ran::kWritten: return "written";
        case Ran::kUnchanged: return "unchanged";
        case Ran::kOwn: return "emulator's own";
        case Ran::kKept: return "kept the user's";
        case Ran::kRunning: return "running";
        case Ran::kNotSetUp: return "not set up";
        case Ran::kFailed: return "failed";
        case Ran::kNotDs: return "not a DS/3DS app";
    }
    return "?";
}

namespace {

// One file this step edits: its layout keys (a change by the user stands Nano down) and its extra
// keys (the shader options: left alone once the user changed them, never a reason to stand down).
struct Edit {
    enum Kind { kPrefs, kIni } kind = kPrefs;
    std::string path;
    bool create = false;          // may be made (SeedlessDS's files: it makes them only when it saves)
    std::vector<Pref> prefs, extraPrefs;
    std::vector<IniKey> ini, extraIni;
    // What R3 goes through (dslayout53-8): like the extra keys, but a list the user set in the app
    // before Nano ever wrote one is theirs and stays.
    std::vector<Pref> cyclePrefs;
    std::vector<IniKey> cycleIni;
    std::vector<std::pair<std::string, std::string>> meta;   // "ds:" values recorded beside (azaharAdopt)
};

// A cycle list that is not the user's own: missing, or Azahar's empty or default one (its settings
// screen writes "layouts_to_cycle = " back, and every layout is its default).
bool cycleUnset(const std::string& key, bool found, const std::string& cur) {
    if (!found) return true;
    std::string digits;
    for (char ch : cur) if (ch != ' ' && ch != '\t') digits += ch;
    if (key == "Layout/layouts_to_cycle") return digits.empty() || digits == "0,1,2,3,4,5";
    // R3's Large Screen keys beside another profile (AzaharPlan::beside): Azahar's defaults (BottomRight,
    // 4) are not the user's.
    if (key == "Layout/small_screen_position") return digits.empty() || digits == "2";
    if (key == "Layout/large_screen_proportion")
        return digits.empty() || std::fabs(strtod(digits.c_str(), nullptr) - 4.0) <= 1e-4;
    return false;
}

std::string recKey(const Pref& p) { return p.name; }
std::string recKey(const IniKey& k) { return k.section + "/" + k.key; }

std::string boolAsNum(const std::string& v) {
    if (v == "true") return "1";
    if (v == "false") return "0";
    return v;
}

// Numbers compare by value (Azahar and SeedlessDS write "3" back as "3.0" or "3.000000"); on/off as
// true/false or 1/0 alike.
bool sameValue(const std::string&, const std::string& a0, const std::string& b0) {
    if (a0 == b0) return true;
    const std::string a = boolAsNum(a0), b = boolAsNum(b0);
    if (a == b) return true;
    char* e1 = nullptr;
    char* e2 = nullptr;
    const double x = strtod(a.c_str(), &e1), y = strtod(b.c_str(), &e2);
    if (a.empty() || b.empty() || *e1 || *e2) return false;
    return std::fabs(x - y) <= 1e-4;
}

std::string currentOf(const Edit& e, const std::string& text, const std::string& key, std::string* type, bool* found) {
    if (e.kind == Edit::kPrefs) {
        std::string v;
        *found = prefGet(text, key, &v, type);
        return v;
    }
    const size_t slash = key.find('/');
    type->clear();
    return iniGet(text, key.substr(0, slash), key.substr(slash + 1), found);
}

}  // namespace

bool azaharAdopt(const std::string& sidecar, const std::string& ini, const std::string& prefs,
                 const std::function<bool(const std::string&, std::string*)>& read, Choices* c, std::string* note) {
    nanoowned::FileRecord ri;
    if (!nanoowned::fileRecord(sidecar, ini, &ri) || ri.owner != kOwner) return false;
    auto val = [](const nanoowned::FileRecord& r, const std::string& k) {
        auto it = r.values.find(k);
        return it == r.values.end() ? std::string() : it->second;
    };
    const std::string stops = val(ri, "ds:cycle");
    const std::string rom = val(ri, "ds:rom");
    // A pick in Nano since Nano wrote this, of the game's or the 3DS system's choice: Nano's pick wins.
    // (A pick for another game or for the DS does not count.)
    const std::string recorded = val(ri, "ds:picked");
    if (stops.empty() || recorded.empty() || resolve(*c, Console::k3ds, rom).picked > atoll(recorded.c_str()))
        return false;
    auto meta = [](const std::string& k) { return k.rfind("ds:", 0) == 0 || k.rfind("x:", 0) == 0 || k.rfind("prev:", 0) == 0; };
    std::string text;
    if (!read(ini, &text)) return false;
    bool moved = false, flipped = false;
    std::string option;
    for (const auto& k : ri.keys) {
        auto want = ri.values.find(k);
        const size_t slash = k.find('/');
        if (meta(k) || want == ri.values.end() || slash == std::string::npos) continue;
        bool found = false;
        const std::string cur = iniGet(text, k.substr(0, slash), k.substr(slash + 1), &found);
        if (found && sameValue("", cur, want->second)) continue;
        if (k != "Layout/layout_option" || !found) return false;   // something else changed: the user's
        moved = true;
        option = trim(cur);
    }
    nanoowned::FileRecord rp;
    std::string ptext;
    if (nanoowned::fileRecord(sidecar, prefs, &rp) && rp.owner == kOwner && read(prefs, &ptext)) {
        for (const auto& k : rp.keys) {
            auto want = rp.values.find(k);
            if (meta(k) || want == rp.values.end()) continue;
            std::string cur, type;
            const bool found = prefGet(ptext, k, &cur, &type);
            if (found && sameValue(type, cur, want->second)) continue;
            if (k != "EmulationMenuSettings_SwapScreens" || !found) return false;
            flipped = true;
        }
    }
    if (!moved && !flipped) return false;
    Profile prof;
    if (!profileFrom(val(ri, "ds:profile"), &prof)) return false;
    bool swap = val(ri, "ds:swap") == "1";
    if (moved) {
        bool hit = false;
        for (size_t from = 0; from < stops.size() && !hit;) {   // "1=single,0=stacked,..."
            const size_t comma = stops.find(',', from);
            const std::string e = stops.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
            const size_t eq = e.find('=');
            Profile sp;
            if (eq != std::string::npos && e.substr(0, eq) == option && profileFrom(e.substr(eq + 1), &sp)) {
                prof = sp;
                hit = true;
            }
            if (comma == std::string::npos) break;
            from = comma + 1;
        }
        if (!hit) return false;   // a layout R3 does not go to: the user chose it in Azahar's settings
    }
    if (flipped) swap = !swap;   // what L3 did to the screens as they were shown
    Choice* game = nullptr;
    if (!rom.empty()) {
        auto it = c->games.find(rom);
        if (it != c->games.end()) game = &it->second;
    }
    Choice& sys = c->systems[systemKey(Console::k3ds)];
    if (!sys.hasProfile) { sys.hasProfile = true; sys.profile = Profile::kAuto; }
    if (!sys.hasSwap) { sys.hasSwap = true; sys.swap = false; }
    const long long pick = ++c->counter;
    std::string where;
    if (moved) {
        Choice& e = game && game->hasProfile ? *game : sys;
        e.profile = prof;
        e.picked = pick;
        where = &e == &sys ? "the 3DS system" : "the game";
    }
    if (flipped) {
        Choice& e = game && game->hasSwap ? *game : sys;
        e.swap = swap;
        e.picked = pick;
        if (where.empty()) where = &e == &sys ? "the 3DS system" : "the game";
    }
    c->kept.erase(kAzaharPkg);
    *note = std::string("Azahar's Cycle Layout / Swap Screens taken as ") + where + "'s choice: " + profileLabel(prof)
            + (swap ? ", swapped" : "");
    return true;
}

Result run(const Places& p) {
    Result r;
    bool known = false;
    const Console con = consoleOf(p.pkg, &known);
    if (!known) return r;
    if (p.running.count(p.pkg)) { r.ran = Ran::kRunning; return r; }
    bool unreadable = false;
    Choices choices = loadChoices(p.choicesFile, &unreadable);
    if (unreadable) {
        // The choices are there but not known: the app keeps what it has, and nothing is saved over them.
        r.ran = Ran::kFailed;
        r.notes.push_back(p.choicesFile + ": there, but not readable; the layout is left alone");
        return r;
    }
    if (p.pkg == kAzaharPkg && !p.azaharUser.empty()) {
        // What R3 and L3 did in Azahar last time (dslayout53-8), taken as the choice in Nano.
        std::string note;
        if (azaharAdopt(p.sidecar, p.azaharUser + "/config/config.ini",
                        p.azaharData + "/shared_prefs/org.azahar_emu.azahar_preferences.xml", p.io.read, &choices,
                        &note)) {
            saveChoices(p.choicesFile, choices);
            r.notes.push_back(note);
        }
    }
    const Resolved res = resolve(choices, con, p.romPath.empty() ? std::string() : romKey(p.romPath));
    if (res.profile == Profile::kOwn) { r.ran = Ran::kOwn; return r; }
    Screens s = p.screens;
    if (p.pkg == kSeedlessPkg && s.mode == Mode::kDual && !p.seedlessDual) {
        // Held until device test T7 (Q15): SeedlessDS takes the first presentation display without
        // skipping its own, so its bottom screen could open over the game on the monitor. Until then
        // it runs as on a monitor alone, both screens there.
        s.mode = Mode::kDocked;
        s.second = Size{};
        r.notes.push_back(std::string("SeedlessDS in Dual Screen: both screens on display 0 (")
                          + (s.panelMain ? "the panel" : s.secondBuiltIn ? "the first panel" : "the monitor")
                          + ") until test T7 passes");
    }
    // Dual Screen's layout is one screen per display whatever the profile; Auto is resolved for the
    // panel then (the size it returns to at an undock), whichever display the panel is.
    const Size view = s.mode != Mode::kDual ? s.main
                      : s.panel.w > 0     ? s.panel
                      : (s.panelMain || s.secondBuiltIn) ? s.main
                                                         : s.second;
    if (view.w <= 0 || view.h <= 0) {
        r.ran = Ran::kFailed;
        r.notes.push_back("no window size");
        return r;
    }
    const Geometry g = layout(con, res.profile, res.swap, view.w, view.h);
    r.geometry = g;

    std::vector<Edit> edits;
    std::string layoutsPath;            // WatermelonDS's layouts.json
    std::vector<njson::Value> layouts;
    std::vector<std::pair<std::string, std::string>> copies;   // shader: from -> to
    std::string copyDir;
    bool userOwn = false;                // the one-time look at an install Nano never wrote to

    if (p.pkg == kMelonPkg) {
        if (p.melonVersion != kMelonVersionCode) {
            r.ran = Ran::kNotSetUp;
            r.notes.push_back("WatermelonDS versionCode " + std::to_string(p.melonVersion) + " is not "
                              + std::to_string(kMelonVersionCode) + ": its layouts are left alone");
            return r;
        }
        const std::string prefs = p.melonData + "/shared_prefs/me.magnum.melondualds_preferences.xml";
        std::string text;
        if (!p.io.isDir(p.melonData + "/files") || !p.io.read(prefs, &text)) {
            r.ran = Ran::kNotSetUp;
            return r;
        }
        layoutsPath = p.melonData + "/files/layouts.json";
        const MelonSizes sizes = melonSizes(s);
        for (Profile pr : {Profile::kSingle, Profile::kStacked, Profile::kStackedBL, Profile::kSide, Profile::kSideBL,
                           Profile::kAuto})
            for (bool sw : {false, true}) layouts.push_back(melonLayout(con, pr, sw, sizes));
        Edit e;
        e.path = prefs;
        // No Dual screen preset in any mode: WatermelonDS forces its swap flag from it on every layout,
        // one display too (applyDualScreenPresetSwapState), which would swap Thimsy's layouts; the
        // Dual variants put one screen on each display exactly.
        // Auto: Thimsy's Auto layout, whose variants follow a dock or undock with the arrangement too.
        const std::string inUse = melonLayoutId(res.profile == Profile::kAuto ? Profile::kAuto : g.profile, g.swap);
        e.prefs = {{"input_layout_id", "string", inUse}, {"dual_screen_preset", "string", "off"}};
        // R3 (its Cycle Layout): the five arrangements with this swap; in Dual Screen the one in use.
        e.cyclePrefs = {{"input_cycle_layout_ids", "set", melonCycleValue(g.swap, s.mode)}};
        // The game's own layout in WatermelonDS (its game settings, or R3 during the game): it wins over
        // Nano's choice there. Recorded for the menu, which shows it (review53 dslayout53, Q16).
        if (!p.romPath.empty()) {
            std::string romData, own;
            const bool listed = p.io.read(p.melonData + "/files/rom_data.json", &romData)
                                && melonGameLayout(romData, p.romPath, &own);
            const std::string key = romKey(p.romPath);
            auto it = choices.melonGames.find(key);
            const bool had = it != choices.melonGames.end();
            if (listed && !own.empty()) {
                if (!had || it->second != own) {
                    choices.melonGames[key] = own;
                    saveChoices(p.choicesFile, choices);
                }
                r.notes.push_back("the game has its own layout in WatermelonDS (" + own + "): it wins over Nano's choice");
            } else if (listed && had) {
                choices.melonGames.erase(it);
                saveChoices(p.choicesFile, choices);
            }
        }
        if (p.melonShader) {
            e.extraPrefs = {{"video_filtering", "string", "retroarch"},
                            {"video_retroarch_shader_source", "string", "internal"},
                            {"video_retroarch_shader_preset", "string", "thimsy/sharp-bilinear.slangp"}};
            // Under the shader pack's own root folder when the app unpacked one (installed.json).
            std::string manifest, sub;
            njson::Value mj;
            if (p.io.read(p.melonData + "/files/retroarch-shaders/installed.json", &manifest) && njson::parse(manifest, &mj))
                sub = mj.getString("rootSubdirectory");
            if (sub.find("..") != std::string::npos || (!sub.empty() && sub[0] == '/')) sub.clear();
            // Only a plain folder name (review54): the name is the app's, and Nano writes as root.
            if (!std::all_of(sub.begin(), sub.end(), [](char c) {
                    return std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.' || c == '/' || c == ' ';
                }))
                sub.clear();
            copyDir = p.melonData + "/files/retroarch-shaders/installed" + (sub.empty() ? "" : "/" + sub) + "/thimsy";
            // Never through a link in the app's folders on the way (one could lead Nano's folders and
            // files anywhere): checked while the app is not running, so it cannot swap one in after.
            if (linkOnTheWay(p.melonData, copyDir)) {
                r.notes.push_back(copyDir + ": a link on the way; the shader is not copied");
            } else {
                for (const char* f : {"sharp-bilinear.slangp", "sharp-bilinear.slang"})
                    copies.push_back({p.dataDir + "/watermelonds/thimsy/" + f, copyDir + "/" + f});
            }
        }
        std::string id;
        if (prefGet(text, "input_layout_id", &id) && !id.empty() && id != kMelonDefaultId && !isMelonThimsyId(id))
            userOwn = true;
        edits.push_back(e);
    } else if (p.pkg == kSeedlessPkg) {
        if (p.seedlessVersion != kSeedlessVersionCode) {
            r.ran = Ran::kNotSetUp;
            r.notes.push_back("SeedlessDS versionCode " + std::to_string(p.seedlessVersion) + " is not "
                              + std::to_string(kSeedlessVersionCode) + " (1.0.1): its layout is left alone");
            return r;
        }
        const std::string dir = p.seedlessData + "/shared_prefs";
        if (!p.io.isDir(dir)) { r.ran = Ran::kNotSetUp; return r; }
        std::string profiles;
        p.io.read(dir + "/profiles.xml", &profiles);
        std::string pg;
        if (!p.romPath.empty() && p.io.read(dir + "/" + seedlessPerGameName(profiles, p.romPath), &pg)
            && seedlessPerGameLayout(pg)) {
            r.ran = Ran::kKept;
            r.notes.push_back("per-game layout in SeedlessDS kept");
            return r;
        }
        Edit cfg;
        cfg.path = dir + "/" + seedlessConfigName(profiles);
        cfg.create = true;
        cfg.prefs = seedlessConfig(g, s.mode, g.swap, p.seedlessRotation);
        cfg.extraPrefs = {{"_CurrentFx", "string", "sharp_bilinear"}};
        Edit ctrl;
        ctrl.path = seedlessCtrlFile(p.seedlessData);
        ctrl.create = true;
        const SeedlessNudges n = s.mode == Mode::kDual ? SeedlessNudges() : seedlessNudges(g, s.main.w, s.main.h);
        ctrl.prefs = seedlessCtrl(n);
        std::string text;
        if (p.io.read(cfg.path, &text) && seedlessOwnLayout(text)) userOwn = true;
        if (p.io.read(ctrl.path, &text)) {
            for (const Pref& d : seedlessCtrl(SeedlessNudges())) {   // every key Nano writes, at no nudge
                std::string v;
                if (!prefGet(text, d.name, &v)) continue;
                const double want = strtod(d.value.c_str(), nullptr);
                if (std::fabs(strtod(v.c_str(), nullptr) - want) > 1e-4) userOwn = true;
            }
        }
        edits.push_back(cfg);
        edits.push_back(ctrl);
    } else {
        if (p.azaharUser.empty()) { r.ran = Ran::kNotSetUp; return r; }
        const std::string ini = p.azaharUser + "/config/config.ini";
        const std::string prefs = p.azaharData + "/shared_prefs/org.azahar_emu.azahar_preferences.xml";
        std::string text, ptext;
        if (!p.io.read(ini, &text) || !p.io.read(prefs, &ptext)) { r.ran = Ran::kNotSetUp; return r; }
        const AzaharPlan plan = azaharPlan(g, s.mode, view.w, view.h);
        Edit e;
        e.kind = Edit::kIni;
        e.path = ini;
        e.ini = plan.ini;
        e.extraIni = azaharShaderKeys(p.azaharShader);
        if (p.azaharShader) {
            copyDir = p.azaharUser + "/shaders";
            copies.push_back({p.dataDir + "/azahar/thimsy-sharp-bilinear.glsl", copyDir + "/thimsy-sharp-bilinear.glsl"});
        }
        if (iniGet(text, "Layout", "layout_option") == "5") userOwn = true;
        // R3 (its Cycle Layout) goes through Thimsy's profiles for this window; what each stop is, and
        // what was chosen, recorded for azaharAdopt at the next launch.
        const std::vector<AzaharStop> stops = azaharCycle(res.profile, res.swap, s.mode, view.w, view.h);
        if (!stops.empty()) e.cycleIni = {{"Layout", "layouts_to_cycle", azaharCycleText(stops)}};
        // R3's Large Screen position and proportion beside another profile: like the cycle list, a value
        // the user set in Azahar stays theirs.
        for (const auto& k : plan.beside) e.cycleIni.push_back(k);
        e.meta = {{"ds:cycle", azaharCycleMap(stops)},
                  {"ds:rom", p.romPath.empty() ? std::string() : romKey(p.romPath)},
                  {"ds:profile", profileId(res.profile)},
                  {"ds:swap", res.swap ? "1" : "0"}};
        Edit sw;
        sw.path = prefs;
        sw.prefs = {{"EmulationMenuSettings_SwapScreens", "boolean", plan.swapScreens ? "true" : "false"}};
        edits.push_back(e);
        edits.push_back(sw);
    }

    // ---- what Nano's formula gives on any screen size it may have written for (a card copy from
    // another device, or this one docked), and what it gave there before CU-DS-SIDE-DEFAULT: per edit, one
    // key -> value map for each.
    std::vector<std::vector<std::map<std::string, std::string>>> cands(edits.size());
    {
        std::vector<Size> sizes = knownSizes();
        for (Size z : {s.main, s.second, s.panel, view}) addUnique(&sizes, z);
        // The mode now only (Handheld and Docked write the same keys): Dual's Single layout in Azahar
        // would otherwise pass for a Single the user picked in it after a Dual Screen game.
        const Mode m = s.mode == Mode::kDual ? Mode::kDual : Mode::kHandheld;
        auto add = [&](Size z, Profile as, bool before) {
            const Geometry cg = layout(con, as, res.swap, z.w, z.h);
            std::vector<std::vector<std::pair<std::string, std::string>>> kv(edits.size());
            if (p.pkg == kMelonPkg) {
                // Size-independent (Auto is its own layout).
                for (const auto& pr : edits[0].prefs) kv[0].push_back({recKey(pr), pr.value});
            } else if (p.pkg == kSeedlessPkg) {
                for (const auto& pr : seedlessConfig(cg, m, cg.swap, p.seedlessRotation, before)) kv[0].push_back({recKey(pr), pr.value});
                const SeedlessNudges cn = m == Mode::kDual ? SeedlessNudges() : seedlessNudges(cg, z.w, z.h, before);
                for (const auto& pr : seedlessCtrl(cn)) kv[1].push_back({recKey(pr), pr.value});
            } else {
                const AzaharPlan cp = azaharPlan(cg, m, z.w, z.h);
                for (const auto& k : cp.ini) kv[0].push_back({recKey(k), k.value});
                kv[1].push_back({"EmulationMenuSettings_SwapScreens", cp.swapScreens ? "true" : "false"});
            }
            for (size_t i = 0; i < edits.size(); i++)
                cands[i].push_back(std::map<std::string, std::string>(kv[i].begin(), kv[i].end()));
        };
        for (Size z : sizes) {
            add(z, res.profile, false);
            add(z, res.profile == Profile::kAuto ? autoProfileBefore(con, res.swap, z.w, z.h) : res.profile, true);
        }
    }
    auto holds = [&](size_t i, const std::string& text, const std::map<std::string, std::string>& c) {
        for (const auto& kv : c) {
            std::string type;
            bool found = false;
            const std::string cur = currentOf(edits[i], text, kv.first, &type, &found);
            if (!found || !sameValue(type, cur, kv.second)) return false;
        }
        return !c.empty();
    };
    // A file whose layout keys all hold what the formula gives for some size and mode: Nano's.
    auto explained = [&](size_t i, const std::string& text) {
        // SeedlessDS's settings only together with the moves of the same layout: what L3 or R3 saved there
        // can read like Nano's settings for another one (layout 0, not swapped, goes with every move). Its
        // moves alone, unless there are none: that is also what its Edit controls save after a reset.
        std::string other;
        const bool pair = p.pkg == kSeedlessPkg && p.io.read(edits[1 - i].path, &other);
        std::map<std::string, std::string> none;
        for (const Pref& pr : seedlessCtrl(SeedlessNudges())) none[recKey(pr)] = pr.value;
        for (size_t n = 0; n < cands[i].size(); n++) {
            const bool both = pair && (i == 0 || holds(1, text, none));
            if (holds(i, text, cands[i][n]) && (!both || holds(1 - i, other, cands[1 - i][n]))) return true;
        }
        return false;
    };

    // ---- the ownership rule (section 8 of the design)
    std::vector<nanoowned::FileRecord> records(edits.size());
    std::vector<bool> hasRec(edits.size(), false);
    long long recordedPick = 0;   // the last pick given when a file was written, the older file's: later ones are due
    bool any = false;
    for (size_t i = 0; i < edits.size(); i++) {
        hasRec[i] = nanoowned::fileRecord(p.sidecar, edits[i].path, &records[i]) && records[i].owner == kOwner;
        if (!hasRec[i]) continue;
        auto it = records[i].values.find("ds:picked");
        const long long pick = it != records[i].values.end() ? atoll(it->second.c_str()) : 0;
        recordedPick = any ? std::min(recordedPick, pick) : pick;
        any = true;
    }
    // A record newer than the last pick given: the choices file was lost and counts from the start again,
    // so any pick in it was made since.
    const bool explicitPick = res.picked > recordedPick || (recordedPick > choices.counter && res.picked > 0);
    if (!explicitPick) {
        bool changed = false;
        if (any) {
            for (size_t i = 0; i < edits.size() && !changed; i++) {
                if (!hasRec[i]) continue;
                std::string text;
                if (!p.io.read(edits[i].path, &text)) continue;   // gone: written again
                std::string why;
                bool holdsAny = false;   // a layout key Nano wrote is still in the file
                for (const auto& k : records[i].keys) {
                    if (k.rfind("ds:", 0) == 0 || k.rfind("x:", 0) == 0 || k.rfind("prev:", 0) == 0) continue;
                    auto want = records[i].values.find(k);
                    if (want == records[i].values.end()) continue;
                    std::string type;
                    bool found = false;
                    const std::string cur = currentOf(edits[i], text, k, &type, &found);
                    holdsAny = holdsAny || found;
                    if (why.empty() && (!found || !sameValue(type, cur, want->second)))
                        why = edits[i].path + ": " + k + " changed in the app (" + cur + ")";
                }
                if (why.empty()) continue;
                // Settings the app always has, with none of Nano's keys: its data was cleared, and this is
                // a new file, not a change of the user's.
                if (!holdsAny && edits[i].kind == Edit::kPrefs && !edits[i].create) continue;
                if (explained(i, text)) {
                    // Not what Nano wrote here last, but Nano's formula for another size (the card
                    // brought it from another device, or an older copy won the sync): still Nano's.
                    r.notes.push_back(edits[i].path + ": Nano's layout for another screen size: rewritten");
                    continue;
                }
                changed = true;
                r.notes.push_back(why);
            }
        } else {
            if (userOwn) {
                // Files Nano's formula explains came with the card from a device Nano wrote on.
                bool allNanos = true, anyFile = false;
                for (size_t i = 0; i < edits.size(); i++) {
                    std::string text;
                    if (!p.io.read(edits[i].path, &text)) continue;
                    anyFile = true;
                    if (!explained(i, text)) { allNanos = false; break; }
                }
                if (anyFile && allNanos) userOwn = false;
            }
            changed = userOwn;
            if (userOwn) r.notes.push_back("the app has its own layout from before: kept");
        }
        if (changed) {
            if (!choices.kept.count(p.pkg)) {
                choices.kept.insert(p.pkg);
                saveChoices(p.choicesFile, choices);
            }
            r.ran = Ran::kKept;
            return r;
        }
    }
    if (choices.kept.erase(p.pkg)) saveChoices(p.choicesFile, choices);

    // ---- writing
    bool wrote = false, failed = false;
    // Every pick up to now is older than this write, this game's or not: a change the user makes in the app
    // from here on is newer than all of them, whichever game is launched next.
    const std::string pickedText = std::to_string(choices.counter);
    for (size_t i = 0; i < edits.size(); i++) {
        Edit& e = edits[i];
        std::string text;
        const bool there = p.io.read(e.path, &text);
        if (!there) {
            if (!e.create) { failed = true; r.notes.push_back(e.path + ": not there"); continue; }
            if (onDisk(e.path)) {   // the user's settings are in it: never replaced by a new file
                failed = true;
                r.notes.push_back(e.path + ": there, but not readable; left alone");
                continue;
            }
            text = emptyPrefs();
        }
        const std::string before = text;
        if (e.kind == Edit::kPrefs && blank(text)) text = emptyPrefs();   // an empty file: no settings yet
        nanoowned::FileRecord rec;
        rec.file = e.path;
        rec.owner = kOwner;
        auto keep = [&](const std::string& k, const std::string& v) {
            rec.keys.push_back(k);
            rec.values[k] = v;
        };
        // Layout keys (one already holding the value, as the app wrote it back, is left as it is).
        auto differs = [&](const std::string& key, const std::string& want) {
            std::string ctype;
            bool found = false;
            const std::string cur = currentOf(e, text, key, &ctype, &found);
            return !found || !sameValue(ctype, cur, want);
        };
        if (e.kind == Edit::kPrefs) {
            std::vector<Pref> change;
            for (const auto& pr : e.prefs)
                if (differs(recKey(pr), pr.value)) change.push_back(pr);
            if (!prefSet(&text, change)) { failed = true; r.notes.push_back(e.path + ": no </map>"); continue; }
            for (const auto& pr : e.prefs) keep(recKey(pr), pr.value);
        } else {
            for (const auto& k : e.ini) {
                if (differs(recKey(k), k.value)) iniSet(&text, k.section, k.key, k.value);
                keep(recKey(k), k.value);
            }
        }
        // Extra keys: set while still Nano's (or never set by it); the value before Nano kept, to put back
        // when the option is turned off. Earlier extras no longer wanted are put back while still Nano's.
        // keepUsers (the cycle lists): one the user set before Nano ever wrote one is left as it is.
        // Once the user changed one, Nano's own value stays recorded, so every later launch sees the change
        // too. A key that is gone (the app's data cleared) is set again, as is a cycle list back at the
        // app's default when a layout was picked in Nano since.
        auto extra = [&](const std::string& key, const std::string& want, const std::string& type, bool keepUsers,
                         auto setFn) {
            std::string ctype;
            bool found = false;
            const std::string cur = currentOf(e, before, key, &ctype, &found);
            const std::string rk = "x:" + key;
            const bool reset = !found || (explicitPick && cycleUnset(key, found, cur));
            if (hasRec[i] && records[i].values.count(rk) && !reset) {
                if (records[i].values.count("prev:" + key)) keep("prev:" + key, records[i].values["prev:" + key]);
                if (!sameValue(type, cur, records[i].values[rk])) {   // the user's now
                    keep(rk, records[i].values[rk]);
                    return;
                }
            } else {
                // A value Nano wrote here as a layout key (a big + little profile before) is not the user's.
                const bool nanos = hasRec[i] && records[i].values.count(key) && found
                                   && sameValue(type, cur, records[i].values[key]);
                if (keepUsers && !nanos && !cycleUnset(key, found, cur)) return;
                keep("prev:" + key, found && !nanos ? cur : std::string("\x01"));
            }
            if (!found || !sameValue(type, cur, want)) setFn(want);
            keep(rk, want);
        };
        std::set<std::string> extrasNow;
        for (const auto& pr : e.extraPrefs) {
            extrasNow.insert(pr.name);
            extra(pr.name, pr.value, pr.type, false, [&](const std::string& v) { prefSet(&text, {{pr.name, pr.type, v}}); });
        }
        for (const auto& k : e.extraIni) {
            extrasNow.insert(recKey(k));
            extra(recKey(k), k.value, "", false, [&](const std::string& v) { iniSet(&text, k.section, k.key, v); });
        }
        for (const auto& pr : e.cyclePrefs) {
            extrasNow.insert(pr.name);
            extra(pr.name, pr.value, pr.type, true, [&](const std::string& v) { prefSet(&text, {{pr.name, pr.type, v}}); });
        }
        for (const auto& k : e.cycleIni) {
            extrasNow.insert(recKey(k));
            extra(recKey(k), k.value, "", true, [&](const std::string& v) { iniSet(&text, k.section, k.key, v); });
        }
        for (const auto& kv : e.meta) keep(kv.first, kv.second);
        // Out of Dual Screen: Azahar's second screen, which Nano turned on for it, back to Azahar's default
        // (an empty value, as in its own config.ini).
        if (hasRec[i] && e.kind == Edit::kIni)
            for (const char* k : {"Layout/enable_secondary_display", "Layout/secondary_display_layout"}) {
                if (rec.values.count(k) || !records[i].values.count(k) || differs(k, records[i].values[k])) continue;
                iniSet(&text, "Layout", k + strlen("Layout/"), "");
            }
        if (hasRec[i]) {
            std::set<std::string> layoutKeys;   // written as layout keys this time: never put back
            for (const auto& pr : e.prefs) layoutKeys.insert(recKey(pr));
            for (const auto& k : e.ini) layoutKeys.insert(recKey(k));
            for (const auto& kv : records[i].values) {
                if (kv.first.rfind("x:", 0) != 0) continue;
                const std::string key = kv.first.substr(2);
                if (extrasNow.count(key) || layoutKeys.count(key)) continue;
                std::string ctype;
                bool found = false;
                const std::string cur = currentOf(e, before, key, &ctype, &found);
                if (!found || !sameValue(ctype, cur, kv.second)) continue;   // the user's: left
                auto prev = records[i].values.find("prev:" + key);
                if (prev == records[i].values.end()) continue;
                if (e.kind == Edit::kPrefs) {
                    if (prev->second == "\x01") {
                        prefErase(&text, key);   // was not there: back to the app's default
                    } else {
                        prefSet(&text, {{key, ctype.empty() ? "string" : ctype, prev->second}});
                    }
                } else {
                    const size_t slash = key.find('/');
                    iniSet(&text, key.substr(0, slash), key.substr(slash + 1), prev->second == "\x01" ? "" : prev->second);
                }
            }
        }
        rec.keys.push_back("ds:picked");
        rec.values["ds:picked"] = pickedText;
        rec.keys.push_back("ds:version");
        rec.values["ds:version"] = std::to_string(kVersion);
        if (text != before || !there) {
            const int err = there ? p.io.write(e.path, text) : p.io.create(e.path, text);
            if (err) {
                failed = true;
                r.notes.push_back(e.path + ": not written (" + std::to_string(err) + ")");
                continue;
            }
            wrote = true;
            r.written.push_back(e.path);
        }
        rec.sha256 = nanoowned::sha256Hex(text);
        if (!nanoowned::recordFile(p.sidecar, rec)) r.notes.push_back("sidecar not written for " + e.path);
    }

    // WatermelonDS's layouts: merged by id, every other layout's text kept.
    if (!layoutsPath.empty()) {
        std::string text;
        const bool there = p.io.read(layoutsPath, &text);
        nanoowned::FileRecord old;
        std::map<std::string, std::string> owned;
        if (nanoowned::fileRecord(p.sidecar, layoutsPath, &old) && old.owner == kOwner)
            for (const auto& kv : old.values)
                if (isMelonThimsyId(kv.first)) owned[kv.first] = kv.second;
        MelonMerge m;
        if (!there && onDisk(layoutsPath)) {
            failed = true;
            r.notes.push_back(layoutsPath + ": there, but not readable; left alone");
        } else if (!melonMerge(there ? text : std::string(), layouts, owned, &m,
                        [con](const njson::Value& e) { return melonEntryIsNanos(con, e); })) {
            failed = true;
            r.notes.push_back(layoutsPath + ": not a list of layouts the app can read; left alone");
        } else {
            for (const auto& id : m.kept) r.notes.push_back("Thimsy layout " + id + " was edited in the app: kept");
            if (!there || m.text != text) {
                if (there) p.io.create(layoutsPath + ".thimsy-prev", text);   // one generation back
                const int err = there ? p.io.write(layoutsPath, m.text) : p.io.create(layoutsPath, m.text);
                if (err) {
                    failed = true;
                    r.notes.push_back(layoutsPath + ": not written (" + std::to_string(err) + ")");
                } else {
                    wrote = true;
                    r.written.push_back(layoutsPath);
                }
            }
            if (!failed) {
                nanoowned::FileRecord rec;
                rec.file = layoutsPath;
                rec.owner = kOwner;
                for (const auto& kv : m.written) {
                    rec.keys.push_back(kv.first);
                    rec.values[kv.first] = kv.second;
                }
                rec.values["ds:version"] = std::to_string(kVersion);
                rec.sha256 = nanoowned::sha256Hex(m.text);
                nanoowned::recordFile(p.sidecar, rec);
            }
        }
    }

    // The shader files, copied only when they differ (the app's own "update shaders" may replace them).
    if (!copies.empty()) {
        const int derr = p.io.mkdirs(copyDir);
        if (derr) r.notes.push_back(copyDir + ": not made (" + std::to_string(derr) + ")");
        for (const auto& c : copies) {
            std::string want, have;
            if (!p.io.read(c.first, &want)) { r.notes.push_back(c.first + ": not in the image"); continue; }
            if (p.io.read(c.second, &have) && have == want) continue;
            const int err = p.io.create(c.second, want);
            if (err) { failed = true; r.notes.push_back(c.second + ": not written (" + std::to_string(err) + ")"); continue; }
            wrote = true;
            r.written.push_back(c.second);
            nanoowned::FileRecord rec;
            rec.file = c.second;
            rec.owner = kOwner;
            rec.sha256 = nanoowned::sha256Hex(want);
            nanoowned::recordFile(p.sidecar, rec);
        }
    }
    r.ran = failed ? Ran::kFailed : wrote ? Ran::kWritten : Ran::kUnchanged;
    return r;
}

}  // namespace nanodsl
}  // namespace android
