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

#include "NanoButtonLabels.h"

#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoButtonMapArcade.h"
#include "NanoButtonMapReaders.h"
#include "NanoJson.h"
#include "NanoSystemsHeal.h"

namespace android {
namespace bmap {
namespace labels {

namespace {

// The length of the UTF-8 sequence starting with c (0: not a lead byte).
size_t seqLen(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return c >= 0xC2 ? 2 : 0;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return c <= 0xF4 ? 4 : 0;
    return 0;
}

bool endsWith(const std::string& s, const std::string& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

std::string lowerAscii(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

// A disc number at p: 1-99 (no leading zero). Its length, 0 when there is none.
size_t discNumber(const std::string& s, size_t p) {
    size_t digits = 0;
    while (p + digits < s.size() && isdigit((unsigned char)s[p + digits])) digits++;
    if (digits < 1 || digits > 2 || s[p] == '0') return 0;
    return digits;
}

// Disc tokens in a lower-cased name, with the space before: "(disc 2)", "(disk 12)", "(cd 1)" (1-99),
// "(disc 1 of 2)" (TOSEC and many dumps), and a disc or side letter, "(disc a)", "(side b)".
std::string withoutDiscTokens(const std::string& in) {
    std::string s = in;
    for (size_t at = 0; (at = s.find('(', at)) != std::string::npos;) {
        size_t p = at + 1;
        size_t word = 0;
        bool side = false;
        for (const char* w : {"disc ", "disk ", "cd ", "side "})
            if (s.compare(p, strlen(w), w) == 0) { word = strlen(w); side = w[0] == 's'; }
        if (!word) { at++; continue; }
        p += word;
        size_t n = side ? 0 : discNumber(s, p);
        if (n) {
            // "of M" after the number
            if (s.compare(p + n, 4, " of ") == 0) {
                const size_t m = discNumber(s, p + n + 4);
                if (m) n += 4 + m;
            }
        } else if (p < s.size() && s[p] >= 'a' && s[p] <= 'z' && (side || word != 3)) {
            n = 1;   // a letter: "(disc a)", "(side b)" (not "(cd a)")
        }
        if (!n || p + n >= s.size() || s[p + n] != ')') { at++; continue; }
        size_t from = at;
        if (from > 0 && s[from - 1] == ' ') from--;
        s.erase(from, p + n + 1 - from);
        at = from;
    }
    return s;
}

bool blank(const std::string& s) {
    for (char c : s)
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return false;
    return true;
}

std::string collapseSpaces(const std::string& in) {
    std::string out;
    for (char c : in) {
        if (c == ' ' || c == '\t') {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else {
            out += c;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool readBounded(const std::string& path, std::string* out, bool* exists) {
    *exists = false;
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        *exists = errno != ENOENT && errno != ENOTDIR;
        return false;
    }
    *exists = true;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || (uint64_t)st.st_size > kMaxFileBytes) {
        close(fd);
        return false;
    }
    out->clear();
    char buf[16384];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { close(fd); return false; }
        if (n == 0) break;
        out->append(buf, (size_t)n);
        if (out->size() > kMaxFileBytes) { close(fd); return false; }
    }
    close(fd);
    return true;
}

}  // namespace

std::string cleanLabel(const std::string& text) {
    std::string out;
    size_t chars = 0;
    bool space = false;
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = (unsigned char)text[i];
        const size_t n = seqLen(c);
        bool ok = n > 0 && i + n <= text.size();
        for (size_t k = 1; ok && k < n; k++) ok = ((unsigned char)text[i + k] & 0xC0) == 0x80;
        if (!ok) { i++; continue; }   // a broken sequence: its bytes are dropped
        if (n == 1 && (c < 0x20 || c == 0x7F)) {   // a control character or a line end: a space
            if (c == '\t' || c == '\n' || c == '\r') space = true;
            i++;
            continue;
        }
        // U+0080..U+009F (C1 controls), U+2028 / U+2029 (line and paragraph separators)
        if (n == 2 && c == 0xC2 && (unsigned char)text[i + 1] < 0xA0) { i += n; continue; }
        if (n == 3 && c == 0xE2 && (unsigned char)text[i + 1] == 0x80 &&
            ((unsigned char)text[i + 2] == 0xA8 || (unsigned char)text[i + 2] == 0xA9)) {
            space = true;
            i += n;
            continue;
        }
        if (n == 1 && c == ' ') { space = true; i++; continue; }
        if (space && !out.empty()) {
            if (chars >= kMaxLabelChars) break;
            out += ' ';
            chars++;
        }
        space = false;
        if (chars >= kMaxLabelChars) break;
        out.append(text, i, n);
        chars++;
        i += n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string groupOf(const std::string& control) {
    const size_t colon = control.find(':');
    if (colon != std::string::npos && control.compare(0, 5, "name:") != 0 && control.compare(0, 4, "pad:") != 0 &&
        control.compare(0, 5, "axis:") != 0)
        return control.substr(0, colon);
    for (const char* d : {"dpad-up", "dpad-down", "dpad-left", "dpad-right"})
        if (control == d) return "dpad";
    for (const char* tail : {"/Up", "/Down", "/Left", "/Right", "/Forward", "/Backward"})
        if (endsWith(control, tail) && control.size() > strlen(tail)) return control.substr(0, control.size() - strlen(tail));
    return control;
}

const std::string* lookup(const LabelMap& m, const std::string& control, const std::vector<std::string>& aliases) {
    if (m.empty() || control.empty()) return nullptr;
    auto exact = [&](const std::string& k) -> const std::string* {
        auto it = m.find(k);
        return it == m.end() || it->second.empty() ? nullptr : &it->second;
    };
    if (const std::string* v = exact(control)) return v;
    for (const auto& a : aliases)
        if (const std::string* v = exact(a)) return v;
    const std::string g = groupOf(control);
    if (g != control)
        if (const std::string* v = exact(g)) return v;
    for (const auto& a : aliases) {
        const std::string ga = groupOf(a);
        if (ga != a)
            if (const std::string* v = exact(ga)) return v;
    }
    return nullptr;
}

std::string withoutMember(const std::string& path) {
    const std::string low = lowerAscii(path);
    for (const char* ext : {".zip#", ".7z#"}) {
        const size_t at = low.find(ext);
        if (at != std::string::npos) return path.substr(0, at + strlen(ext) - 1);
    }
    return path;
}

namespace {

// The file name without folder, extension and disc number, in lowercase (romStem of a path that names no
// archive member; of one that does, the member's name, as labels were keyed once).
std::string fileStem(const std::string& path) {
    std::string b = path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1);
    const size_t dot = b.find_last_of('.');
    if (dot != std::string::npos && dot > 0) b.resize(dot);
    return collapseSpaces(withoutDiscTokens(lowerAscii(b)));
}

// A file name (as romStem gives it) that is the same in every game's own folder: a PSP homebrew's EBOOT.PBP,
// a Dreamcast disc.gdi, "Disc 1.chd".
bool genericName(const std::string& n) {
    if (n == "eboot") return true;
    for (const char* w : {"disc", "disk", "cd"}) {
        size_t p = strlen(w);
        if (n.compare(0, p, w) != 0) continue;
        if (p < n.size() && n[p] == ' ') p++;
        size_t digits = 0;
        while (p + digits < n.size() && isdigit((unsigned char)n[p + digits])) digits++;
        if (digits <= 2 && p + digits == n.size()) return true;
    }
    return false;
}

// The name a game's key has: its file's, or for a generic one the nearest folder's that says more, up to the
// system's own folder (a file straight in there keeps its name).
std::string gameStem(const std::string& path, const std::string& system) {
    const std::string romPath = withoutMember(path);
    const std::string stem = fileStem(romPath);
    if (!genericName(stem)) return stem;
    const std::vector<std::string> own = nanosys::romFolderAliases(system);
    size_t end = romPath.find_last_of('/');
    while (end != std::string::npos && end > 0) {
        const size_t slash = romPath.find_last_of('/', end - 1);
        const size_t from = slash == std::string::npos ? 0 : slash + 1;
        const std::string name = lowerAscii(romPath.substr(from, end - from));
        if (std::find(own.begin(), own.end(), name) != own.end()) break;
        const std::string folder = collapseSpaces(withoutDiscTokens(name));
        if (!folder.empty() && !genericName(folder)) return folder;
        end = slash;
    }
    return stem;
}

// The PSP SDK's stock DISC_ID: homebrew that sets none of its own has it, so it names no game.
constexpr const char* kPspStockId = "UCJS10041";
bool isPbp(const std::string& romPath) { return endsWith(lowerAscii(romPath), ".pbp"); }

}  // namespace

std::string romStem(const std::string& romPath) { return fileStem(withoutMember(romPath)); }

std::string itemKey(const njson::Value& item) {
    const std::string game = item.getString("game"), rom = item.getString("rom");
    const size_t colon = game.find(':');
    if (colon == std::string::npos || rom.empty()) return game;
    const std::string sys = game.substr(0, colon), id = game.substr(colon + 1);
    const bool stock = sys == "psp" && id == kPspStockId && isPbp(rom);
    if (!stock && !genericName(id) && id != fileStem(rom)) return game;   // a disc's id, an arcade set
    return sys + ":" + gameStem(rom, sys);
}

namespace {

// Whether an item of the file is of the game with this key: by its own key, or, when it is keyed by its
// file's name, by the system its ROM lies under. Over a running game the system was once the ROM's own
// folder ("hacks:x" for gbc/Hacks/x.gbc) or the core's first one ("gb:x"). The key's own system counts
// too: a list may be of any folder, and an app started without one has its default system. romNow: the
// game's file ("" not known); an item of that very file is its own whatever list each was typed from: the
// player's own list ("gbc_hacks:x") is not known over a Quick Resume boot, which names the folder.
bool itemIsOf(const njson::Value& it, const std::string& game, const std::string& romNow) {
    if (itemKey(it) == game) return true;
    const std::string own = it.getString("game"), rom = it.getString("rom");
    const size_t colon = game.find(':'), ownColon = own.find(':');
    if (rom.empty() || colon == std::string::npos || ownColon == std::string::npos) return false;
    const std::string sys = game.substr(0, colon), id = game.substr(colon + 1);
    // The arcade cores' sets have a map of their own, not the one of an app playing the same file.
    if (sys == "arcade" || own.compare(0, ownColon, "arcade") == 0) return false;
    const std::string ownId = own.substr(ownColon + 1);
    if (ownId != fileStem(rom) && ownId != gameStem(rom, own.substr(0, ownColon))) return false;
    const std::string stem = romStem(rom);
    if (stem != id && !genericName(stem)) return false;   // most items: no look at the folders
    if (sameRomPath(rom, romNow)) return true;
    const std::string under = nearestFolder(withoutMember(rom), nanosys::isSystemFolder);
    if (under.empty() || gameStem(rom, under) != id) return false;
    const std::vector<std::string> names = nanosys::romFolderAliases(under);
    return std::find(names.begin(), names.end(), sys) != names.end();
}

// Whether a key's system is only what the file's folders say, as over a Quick Resume boot (resolveContext):
// the nearest system's folder, or the file's own.
bool isFoldersKey(const std::string& key, const std::string& rom) {
    const std::string path = withoutMember(rom);
    const std::vector<std::string> names = nanosys::romFolderAliases(key.substr(0, key.find(':')));
    const std::string system = nearestFolder(path, nanosys::isSystemFolder);
    const std::string own = nearestFolder(path, [](const std::string& f) { return !f.empty(); });
    return std::any_of(names.begin(), names.end(),
                       [&](const std::string& n) { return !n.empty() && (n == system || n == own); });
}

// Whether an edited item keeps its own key: the edit's is only the folders', the item's is its list's, which
// also finds the game after a move and its other discs. A system an older build named wrongly ("gb:x" for
// gbc/Hacks/x.gbc) goes.
bool keepsKey(const njson::Value& it, const Edit& e) {
    const std::string own = itemKey(it);
    if (own == e.game || !isFoldersKey(e.game, e.rom) || isFoldersKey(own, it.getString("rom"))) return false;
    return !nanosys::isSystemFolder(own.substr(0, own.find(':'))) || !itemIsOf(it, e.game, std::string());
}

}  // namespace

std::string gameKey(const ReaderEnv& env, const Context& ctx, const Catalog* cat) {
    if (ctx.kind != Context::kGame) return std::string();
    if (ctx.gameUnknown && ctx.romPath.empty()) return std::string();
    if (ctx.emulator == "dolphin" && !ctx.romPath.empty()) {
        const DolphinDisc d = dolphinDisc(env, ctx.romPath, ctx.systemId);
        if (d.id6.size() >= 3) return "dolphin:" + d.id6.substr(0, 3);
    }
    if ((ctx.emulator == "ppsspp" || ctx.core == "ppsspp") && !ctx.romPath.empty()) {
        const std::string id = pspDiscId(env, ctx.romPath);
        if (!id.empty() && !(id == kPspStockId && isPbp(ctx.romPath))) return "psp:" + id;
    }
    if (ctx.emulator == "retroarch" && !arcade::tableFor(ctx.core).empty() && !ctx.romPath.empty()) {
        const std::string set = arcade::arcadeKey(ctx.romPath);
        if (!set.empty()) return "arcade:" + set;
    }
    if (!ctx.romPath.empty()) {
        const std::string& own = ctx.keySystem.empty() ? ctx.systemId : ctx.keySystem;
        std::string sys = cat ? knownSystem(*cat, own) : std::string();
        if (sys.empty()) sys = lowerAscii(own);
        const std::string stem = gameStem(ctx.romPath, sys);
        if (sys.empty() || stem.empty()) return std::string();
        return sys + ":" + stem;
    }
    if (ctx.emulator.empty() && !ctx.package.empty()) return "app:" + ctx.package;
    return std::string();
}

std::string labelsPath(const std::string& esdeDirIn) {
    std::string dir = esdeDirIn;
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    if (dir.size() <= 1 || dir[0] != '/') return kInternalPath;
    return dir + "/" + kEsdeRel;
}

const char* statusText(Status s) {
    switch (s) {
        case Status::kDamaged: return "Your labels file could not be read; nothing was changed";
        case Status::kNewer: return "Labels file is from a newer Thimsy; not changed";
        case Status::kIoError: return "The labels could not be saved";
        case Status::kNoGame: return "Game not known: labels can't be set here";
        case Status::kOk:
        case Status::kMissing: break;
    }
    return "";
}

namespace {

// The file's root, checked: an object whose "items" (when there) is an array. *version its version.
bool parseRoot(const std::string& text, njson::Value* root, int* version) {
    if (!njson::parse(text, root, kMaxFileValues) || !root->isObject()) return false;
    const njson::Value* items = root->find("items");
    if (items && !items->isArray()) return false;
    *version = root->getInt("version", 1);
    return true;
}

}  // namespace

Status parseLabels(const std::string& text, const std::string& game, LabelMap* out, const std::string& rom) {
    out->clear();
    if (game.empty()) return Status::kNoGame;
    njson::Value root;
    int version = 1;
    if (!parseRoot(text, &root, &version)) return Status::kDamaged;
    if (const njson::Value* items = root.find("items"))
        for (const auto& it : items->arr) {
            if (!it.isObject() || !itemIsOf(it, game, rom)) continue;
            if (const njson::Value* l = it.find("labels"); l && l->isObject())
                for (const auto& kv : l->obj) {
                    const std::string v = cleanLabel(kv.second.asString());
                    if (!kv.first.empty() && !v.empty()) (*out)[kv.first] = v;
                }
        }
    return version > 1 ? Status::kNewer : Status::kOk;
}

Status applyEdit(const std::string& text, bool exists, const Edit& e, std::string* out) {
    if (e.game.empty()) return Status::kNoGame;
    njson::Value root = njson::Value::makeObject();
    if (exists) {
        int version = 1;
        if (!parseRoot(text, &root, &version)) return Status::kDamaged;
        if (version > 1) return Status::kNewer;
    }
    root.set("version") = njson::Value::makeNumber(1);
    njson::Value& items = root.set("items");
    if (!items.isArray()) items = njson::Value::makeArray();
    const std::string label = e.resetGame ? std::string() : cleanLabel(e.text);
    // The game's item (the first; a second copy of the same game, from a hand edit, is merged into it).
    // Its labels are folded as parseLabels reads them, the last one that is not empty for each control: a
    // control written twice in the file would keep the label the player just replaced or reset.
    // One pass (review54: erasing and starting over for each copy was quadratic, a crafted file on the
    // card froze the menu for minutes); the copies are dropped together afterwards.
    njson::Value* item = nullptr;
    size_t first = 0;
    std::string key = e.game;
    std::vector<bool> drop;
    std::vector<std::pair<std::string, njson::Value>> folded;
    std::map<std::string, size_t> at;
    auto fold = [&](const njson::Value& it) {
        const njson::Value* l = it.find("labels");
        if (!l || !l->isObject()) return;
        for (const auto& kv : l->obj) {
            const auto placed = at.emplace(kv.first, folded.size());
            if (placed.second) folded.push_back(kv);
            else if (!cleanLabel(kv.second.asString()).empty()) folded[placed.first->second] = kv;
        }
    };
    for (size_t i = 0; i < items.arr.size(); i++) {
        njson::Value& it = items.arr[i];
        if (!it.isObject() || !itemIsOf(it, e.game, e.rom)) continue;
        if (key == e.game && keepsKey(it, e)) key = itemKey(it);
        fold(it);
        if (!item) { item = &it; first = i; continue; }
        if (drop.empty()) drop.assign(items.arr.size(), false);
        drop[i] = true;
    }
    if (!drop.empty()) {
        std::vector<njson::Value> kept;
        kept.reserve(items.arr.size());
        for (size_t i = 0; i < items.arr.size(); i++)
            if (!drop[i]) kept.push_back(std::move(items.arr[i]));
        items.arr.swap(kept);
        item = &items.arr[first];   // nothing before it was dropped
    }
    if (!item) {
        if (e.resetGame || label.empty() || e.control.empty()) {
            // Nothing to remove: a no-op that succeeds. With no file, nothing to write ("" out:
            // writeEdit makes no empty file); else the file as it was (normalised).
            if (!exists) { out->clear(); return Status::kOk; }
            *out = njson::serialize(root, true);
            return Status::kOk;
        }
        njson::Value o = njson::Value::makeObject();
        o.set("game") = njson::Value::makeString(e.game);
        items.arr.push_back(std::move(o));
        item = &items.arr.back();
    }
    item->set("game") = njson::Value::makeString(key);   // (itemIsOf: it may have been saved under another)
    if (!e.title.empty()) item->set("title") = njson::Value::makeString(e.title);
    if (!e.rom.empty()) item->set("rom") = njson::Value::makeString(e.rom);
    item->set("updated") = njson::Value::makeNumber((double)e.now);
    njson::Value& labels = item->set("labels");
    if (!labels.isObject()) labels = njson::Value::makeObject();
    labels.obj.swap(folded);
    if (e.resetGame) {
        labels.obj.clear();
    } else if (!e.control.empty()) {
        std::set<std::string> gone(e.alsoRemove.begin(), e.alsoRemove.end());
        gone.erase(e.control);
        gone.erase(std::string());
        if (!gone.empty())
            labels.obj.erase(std::remove_if(labels.obj.begin(), labels.obj.end(),
                                            [&](const std::pair<std::string, njson::Value>& kv) { return gone.count(kv.first) != 0; }),
                             labels.obj.end());
        auto it = std::find_if(labels.obj.begin(), labels.obj.end(),
                               [&](const std::pair<std::string, njson::Value>& kv) { return kv.first == e.control; });
        if (label.empty()) {
            if (it != labels.obj.end()) labels.obj.erase(it);
        } else {
            labels.set(e.control) = njson::Value::makeString(label);
        }
    }
    // An item with no label left goes.
    bool any = false;
    for (const auto& kv : labels.obj) any = any || !cleanLabel(kv.second.asString()).empty();
    if (!any) {
        for (size_t i = 0; i < items.arr.size(); i++)
            if (&items.arr[i] == item) { items.arr.erase(items.arr.begin() + (long)i); break; }
    }
    *out = njson::serialize(root, true);
    return Status::kOk;
}

Status readLabels(const std::string& path, const std::string& game, LabelMap* out, const std::string& rom) {
    out->clear();
    if (game.empty()) return Status::kNoGame;
    std::string text;
    bool exists = false;
    if (!readBounded(path, &text, &exists)) return exists ? Status::kDamaged : Status::kMissing;
    if (blank(text)) return Status::kMissing;   // an empty file: a write the card lost, nothing in it
    return parseLabels(text, game, out, rom);
}

Status writeEdit(const std::string& path, const Edit& e) {
    if (e.game.empty()) return Status::kNoGame;
    std::string text;
    bool exists = false;
    if (!readBounded(path, &text, &exists) && exists) return Status::kDamaged;
    if (exists && blank(text)) {   // an empty file is no file: started again
        exists = false;
        text.clear();
    }
    std::string next;
    const Status s = applyEdit(text, exists, e, &next);
    if (s != Status::kOk) return s;
    if (exists ? next == text : next.empty()) return Status::kOk;   // nothing changed: nothing written
    if (next.size() > kMaxFileBytes) return Status::kIoError;       // it could not be read again
    // The card's nano/ folder may not be there yet (a library moved before this file existed).
    const std::string dir = path.substr(0, path.find_last_of('/'));
    if (!dir.empty() && endsWith(dir, "/nano")) mkdir(dir.c_str(), 0775);
    const std::string tmp = path + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return Status::kIoError;
    size_t done = 0;
    while (done < next.size()) {
        const ssize_t n = write(fd, next.data() + done, next.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += (size_t)n;
    }
    const bool ok = done == next.size() && fsync(fd) == 0;
    close(fd);
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
        unlink(tmp.c_str());
        return Status::kIoError;
    }
    chmod(path.c_str(), 0600);
    // The rename itself made lasting (a power cut right after a save keeps the new file).
    const int dfd = open(dir.empty() ? "/" : dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        fsync(dfd);
        close(dfd);
    }
    return Status::kOk;
}

bool fileMovable(const std::string& text) {
    njson::Value root;
    int version = 1;
    return parseRoot(text, &root, &version) && version <= 1;
}

bool userLabelFromGroup(const LabelMap& user, const std::string& control, const std::vector<std::string>& aliases) {
    auto has = [&](const std::string& k) {
        auto it = user.find(k);
        return it != user.end() && !it->second.empty();
    };
    if (control.empty() || has(control)) return false;
    for (const auto& a : aliases)
        if (has(a)) return false;
    return lookup(user, control, aliases) != nullptr;
}

std::vector<std::string> clearFor(const LabelMap& user, const std::string& control,
                                  const std::vector<std::string>& aliases, bool reset) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    auto add = [&](const std::string& k) {
        if (!k.empty() && k != control && user.count(k) && seen.insert(k).second) out.push_back(k);
    };
    for (const auto& a : aliases) add(a);
    // A folded row: its id is the group of others.
    for (const auto& kv : user)
        if (kv.first != control && groupOf(kv.first) == control) add(kv.first);
    if (reset && userLabelFromGroup(user, control, aliases)) {
        add(groupOf(control));
        for (const auto& a : aliases) add(groupOf(a));
    }
    return out;
}

}  // namespace labels
}  // namespace bmap
}  // namespace android
