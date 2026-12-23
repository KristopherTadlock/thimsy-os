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

// The emulators' saved L2/R2 key pins moved to the trigger axes (NanoTriggerPins.h has what and why).

#include "NanoTriggerPins.h"

#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"

#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <map>
#include <utility>

namespace android {
namespace trigpins {
namespace {

constexpr size_t kMaxListed = 4096;   // files taken from one folder
const char* const kBom = "\xEF\xBB\xBF";

struct Line {
    std::string body;
    std::string eol;   // "\n", "\r\n" or "" (the last line, with no end)
};

std::vector<Line> splitLines(const std::string& t) {
    std::vector<Line> out;
    size_t pos = 0;
    while (pos < t.size()) {
        Line l;
        const size_t nl = t.find('\n', pos);
        if (nl == std::string::npos) {
            l.body = t.substr(pos);
            pos = t.size();
        } else {
            l.body = t.substr(pos, nl - pos);
            l.eol = "\n";
            pos = nl + 1;
            if (!l.body.empty() && l.body.back() == '\r') {
                l.body.pop_back();
                l.eol = "\r\n";
            }
        }
        out.push_back(std::move(l));
    }
    return out;
}

std::string joinLines(const std::vector<Line>& lines) {
    std::string out;
    for (const auto& l : lines) out += l.body + l.eol;
    return out;
}

std::string trim(const std::string& s) {
    const size_t a = s.find_first_not_of(" \t");
    if (a == std::string::npos) return std::string();
    return s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

bool isHeader(const std::string& body) {
    const std::string t = trim(body);
    return t.size() >= 2 && t.front() == '[' && t.back() == ']';
}

// key = value, the value without its quotes. False for a line with none, or a comment.
bool keyValue(const std::string& body, std::string* key, std::string* value) {
    const size_t eq = body.find('=');
    if (eq == std::string::npos) return false;
    *key = trim(body.substr(0, eq));
    if (key->empty() || (*key)[0] == '#' || (*key)[0] == ';') return false;
    *value = trim(body.substr(eq + 1));
    if (value->size() >= 2 && value->front() == '"' && value->back() == '"') *value = value->substr(1, value->size() - 2);
    return true;
}

bool allDigits(const std::string& s, size_t from, size_t to) {
    if (from >= to) return false;
    for (size_t i = from; i < to; i++)
        if (!isdigit((unsigned char)s[i])) return false;
    return true;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    size_t from = 0;
    for (;;) {
        const size_t at = s.find(sep, from);
        out.push_back(s.substr(from, at == std::string::npos ? std::string::npos : at - from));
        if (at == std::string::npos) return out;
        from = at + 1;
    }
}

// ---- SharedPreferences XML entries ----

struct Entry {
    bool found = false;
    size_t begin = 0, end = 0;   // its lines, with their line end
    std::string tag;             // int, boolean, string, set, ...
    std::string value;           // value="..." or a string's text
    std::vector<std::string> strings;   // a set's
    std::string eol;             // the line end after it
};

bool blankAt(const std::string& t, size_t i) { return i < t.size() && isspace((unsigned char)t[i]); }

// Whether pos is inside an XML comment.
bool inComment(const std::string& t, size_t pos) {
    const size_t open = t.rfind("<!--", pos);
    if (open == std::string::npos) return false;
    const size_t close = t.find("-->", open + 4);
    return close == std::string::npos || close > pos;
}

Entry findEntry(const std::string& t, const std::string& name) {
    const std::string attr = "name=\"" + name + "\"";
    for (size_t pos = t.find(attr); pos != std::string::npos; pos = t.find(attr, pos + attr.size())) {
        if (pos == 0 || !blankAt(t, pos - 1) || inComment(t, pos)) continue;
        const size_t lt = t.rfind('<', pos);
        if (lt == std::string::npos) continue;
        const size_t gtBefore = t.find('>', lt);
        if (gtBefore != std::string::npos && gtBefore < pos) continue;
        size_t te = lt + 1;
        while (te < t.size() && isalpha((unsigned char)t[te])) te++;
        Entry e;
        e.tag = t.substr(lt + 1, te - lt - 1);
        if (e.tag.empty() || !blankAt(t, te)) continue;
        const size_t gt = t.find('>', pos);
        if (gt == std::string::npos) return Entry();
        size_t end;
        if (t[gt - 1] == '/') {
            end = gt + 1;
            const size_t v = t.find("value=\"", pos);
            if (v != std::string::npos && v < gt) {
                const size_t q = t.find('"', v + 7);
                if (q == std::string::npos || q > gt) return Entry();
                e.value = t.substr(v + 7, q - v - 7);
            }
        } else {
            const std::string close = "</" + e.tag + ">";
            const size_t c = t.find(close, gt);
            if (c == std::string::npos) return Entry();
            end = c + close.size();
            const std::string inner = t.substr(gt + 1, c - gt - 1);
            if (e.tag == "set") {
                for (size_t s = inner.find("<string>"); s != std::string::npos; s = inner.find("<string>", s)) {
                    const size_t f = inner.find("</string>", s);
                    if (f == std::string::npos) break;
                    e.strings.push_back(inner.substr(s + 8, f - s - 8));
                    s = f;
                }
            } else {
                e.value = inner;
            }
        }
        size_t b = lt;
        while (b > 0 && (t[b - 1] == ' ' || t[b - 1] == '\t')) b--;
        e.begin = b;
        size_t en = end;
        if (en < t.size() && t[en] == '\r') en++;
        if (en < t.size() && t[en] == '\n') en++;
        e.eol = t.substr(end, en - end);
        e.end = en;
        e.found = true;
        return e;
    }
    return Entry();
}

std::string intLine(const std::string& name, const std::string& v) {
    return "    <int name=\"" + name + "\" value=\"" + v + "\" />";
}
std::string boolLine(const std::string& name, const std::string& v) {
    return "    <boolean name=\"" + name + "\" value=\"" + v + "\" />";
}
std::string stringLine(const std::string& name, const std::string& v) {
    return "    <string name=\"" + name + "\">" + v + "</string>";
}
std::string setLines(const std::string& name, const std::vector<std::string>& vals) {
    std::string out = "    <set name=\"" + name + "\">\n";
    for (const auto& v : vals) out += "        <string>" + v + "</string>\n";
    return out + "    </set>";
}

// The entry `name` set to `line`: in its place, or as a new line before </map>. False when the text
// has no </map>.
bool putEntry(std::string* t, const std::string& name, const std::string& line) {
    const Entry e = findEntry(*t, name);
    if (e.found) {
        t->replace(e.begin, e.end - e.begin, line + (e.eol.empty() ? "\n" : e.eol));
        return true;
    }
    const size_t m = t->rfind("</map>");
    if (m == std::string::npos) return false;
    size_t b = m;
    while (b > 0 && ((*t)[b - 1] == ' ' || (*t)[b - 1] == '\t')) b--;
    t->insert(b, line + "\n");
    return true;
}

// ---- the run ----

bool absent(int err) { return err == ENOENT || err == ENOTDIR; }

// A file's text, read as raEditFile reads it and never written: 0 or the errno.
int readText(const std::string& path, std::string* out) {
    return nanora::raEditFile(path, [out](std::string* t) {
        *out = *t;
        return false;
    });
}

// The names in dir (never through a link) that are folders (dirs) or plain files ending in suffix.
// *complete turns false when dir is there but could not be read to its end.
std::vector<std::string> listed(const std::string& dir, bool dirs, const std::string& suffix, bool* complete) {
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (!d) {
        if (!absent(errno)) *complete = false;
        return out;
    }
    for (;;) {
        errno = 0;
        const dirent* e = readdir(d);
        if (!e) {
            if (errno) *complete = false;
            break;
        }
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (!dirs && (n.size() <= suffix.size() || n.compare(n.size() - suffix.size(), suffix.size(), suffix) != 0)) continue;
        struct stat st;
        if (lstat((dir + "/" + n).c_str(), &st) != 0) continue;
        if (dirs ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)) continue;
        out.push_back(dir + "/" + n);
        if (out.size() >= kMaxListed) break;
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

bool anyRunning(const Places& p, std::initializer_list<const char*> pkgs) {
    for (const char* pkg : pkgs)
        if (p.running.count(pkg)) return true;
    return false;
}

// Whether dir, as root reaches it, is on a card or drive that is not mounted now. Nothing is mounted on a
// folder of kRaVolumes that is on the same file system as kRaVolumes itself.
bool onAbsentVolume(const std::string& dir) {
    static const std::string kVolumes = nanora::kRaVolumes;
    if (dir.compare(0, kVolumes.size(), kVolumes) != 0) return false;
    const std::string volume = dir.substr(0, dir.find('/', kVolumes.size()));
    struct stat st, above;
    return lstat(volume.c_str(), &st) != 0 || lstat(kVolumes.c_str(), &above) != 0 || st.st_dev == above.st_dev;
}

// One emulator's one-time step over files: edit gets each file's text (and the file's path, for
// its notes). Absent files are skipped; recorded once at least one was there, none failed and the list
// was complete (list turns *complete false when it could not see everything: the files it did find are
// still edited, and the step is tried again). The list is made only when the step is to run: a
// recorded step reads and lists nothing.
Ran once(const Places& p, const std::string& id, bool running,
         const std::function<std::vector<std::string>(bool* complete)>& list,
         const std::function<bool(const std::string&, std::string*)>& edit, Result* r) {
    if (nanoowned::migrationDone(p.sidecar, id)) return Ran::kAlreadyDone;
    if (running) return Ran::kRunning;
    bool complete = true;
    const std::vector<std::string> files = list(&complete);
    bool any = false, failed = false;
    std::vector<std::string> done, written;
    for (const auto& f : files) {
        if (std::find(done.begin(), done.end(), f) != done.end()) continue;
        done.push_back(f);
        bool did = false;
        const int err = nanora::raEditFile(f, [&](std::string* t) {
            did = edit(f, t);
            return did;
        });
        if (absent(err)) continue;
        if (err) {
            failed = true;
            r->notes.push_back(f + ": could not be rewritten (" + std::to_string(err) + "); tried again");
            continue;
        }
        any = true;
        if (did) written.push_back(f);
    }
    r->changed.insert(r->changed.end(), written.begin(), written.end());
    if (failed || !complete) return Ran::kFailed;
    if (!any) return Ran::kNoFile;
    return nanoowned::recordMigration(p.sidecar, id, written) ? Ran::kDone : Ran::kFailed;
}

// The sum of several steps' results (RetroArch's configs, Dolphin's folders).
Ran worse(Ran a, Ran b) {
    auto rank = [](Ran x) {
        switch (x) {
            case Ran::kFailed: return 4;
            case Ran::kRunning: return 3;
            case Ran::kDone: return 2;
            case Ran::kNoFile: return 1;
            case Ran::kAlreadyDone: return 0;
        }
        return 0;
    };
    return rank(a) >= rank(b) ? a : b;
}

}  // namespace

std::string retroarchStepId(const std::string& config) {
    return std::string(kRetroArchId) + ":" + config;
}

std::string dolphinStepId(const std::string& configDir) {
    return std::string(kDolphinId) + ":" + configDir;
}

AnalogTriggers seedlessAnalogTriggers(const std::string& configText) {
    const Entry e = findEntry(configText, "_AnalogTriggers");
    if (e.found && e.tag == "boolean" && e.value == "false") return AnalogTriggers::kOff;
    if (e.found && e.tag == "boolean" && e.value == "true") return AnalogTriggers::kOn;
    // Named, but not in a form this reads: not taken for unset.
    return configText.find("\"_AnalogTriggers\"") == std::string::npos ? AnalogTriggers::kOn : AnalogTriggers::kUnknown;
}

bool retroarchPins(std::string* text) {
    std::vector<Line> lines = splitLines(*text);
    // Each setting's line, as RetroArch reads it: the first with its key; a later one means nothing.
    std::vector<nanora::CfgLine> read(lines.size());
    std::map<std::string, size_t> at;
    for (size_t i = 0; i < lines.size(); i++)
        if (nanora::cfgLine(lines[i].body, &read[i]) && !read[i].key.empty()) at.emplace(read[i].key, i);
    auto valueOf = [&](size_t i) { return lines[i].body.substr(read[i].begin, read[i].end - read[i].begin); };
    bool changed = false;
    std::vector<std::pair<size_t, Line>> inserts;
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string key = read[i].key;
        const auto first = at.find(key);
        if (first == at.end() || first->second != i) continue;
        const std::string val = valueOf(i);
        if (val != "104" && val != "105") continue;
        if (key.size() <= 10 || key.compare(0, 6, "input_") != 0 || key.compare(key.size() - 4, 4, "_btn") != 0) continue;
        const std::string base = key.substr(0, key.size() - 4);
        const std::string axisKey = base + "_axis";
        const auto it = at.find(axisKey);
        const std::string axisVal = it == at.end() ? std::string() : valueOf(it->second);
        if (!axisVal.empty() && axisVal != "nul") continue;   // the user's own axis bind: theirs
        // input_player<N>_<button>: a player's bind; any other input_<name>: a hotkey.
        static const std::string kPlayer = "input_player";
        size_t d = kPlayer.size();
        while (base.compare(0, kPlayer.size(), kPlayer) == 0 && d < base.size() && isdigit((unsigned char)base[d])) d++;
        const bool player = d > kPlayer.size() && d < base.size() && base[d] == '_';
        const std::string button = player ? base.substr(d + 1) : std::string();
        lines[i].body = nanora::cfgLineWith(lines[i].body, read[i], "nul");
        changed = true;
        // The trigger pins themselves: the pad's autoconfig gives L2/R2 (+6/+7 for the Xbox pad).
        if (player && ((button == "l2" && val == "104") || (button == "r2" && val == "105"))) continue;
        const std::string axis = val == "104" ? "+6" : "+7";
        if (it != at.end()) {
            lines[it->second].body = nanora::cfgLineWith(lines[it->second].body, read[it->second], axis);
        } else {
            inserts.push_back({i + 1, Line{axisKey + " = \"" + axis + "\"", lines[i].eol}});
            if (lines[i].eol.empty()) lines[i].eol = "\n";
        }
    }
    for (auto ins = inserts.rbegin(); ins != inserts.rend(); ++ins) lines.insert(lines.begin() + ins->first, ins->second);
    if (changed) *text = joinLines(lines);
    return changed;
}

bool dolphinPins(std::string* text, const std::string& padName) {
    // "Android/<n>/<pad's name>", Dolphin's name for the pad.
    auto isPad = [&](const std::string& dev) {
        static const std::string kAndroid = "Android/";
        if (dev.compare(0, kAndroid.size(), kAndroid) != 0) return false;
        const size_t slash = dev.find('/', kAndroid.size());
        return slash != std::string::npos && allDigits(dev, kAndroid.size(), slash) && dev.substr(slash + 1) == padName;
    };
    auto control = [](const std::string& c) -> std::string {
        if (c == "Button L2") return "Axis 17+";
        if (c == "Button R2") return "Axis 18+";
        return std::string();
    };
    std::vector<Line> lines = splitLines(*text);
    std::vector<size_t> sectionOf(lines.size());
    std::map<size_t, std::string> device;   // section's first line -> its Device
    size_t sec = 0;
    for (size_t i = 0; i < lines.size(); i++) {
        if (isHeader(lines[i].body)) sec = i + 1;
        sectionOf[i] = sec;
        std::string k, v;
        if (keyValue(lines[i].body, &k, &v) && k == "Device" && !device.count(sec)) device[sec] = v;
    }
    bool changed = false;
    for (size_t i = 0; i < lines.size(); i++) {
        std::string& body = lines[i].body;
        const size_t eq = body.find('=');
        if (eq == std::string::npos || isHeader(body) || trim(body.substr(0, eq)) == "Device") continue;
        const auto dev = device.find(sectionOf[i]);
        const bool padSection = dev != device.end() && isPad(dev->second);
        std::string out = body.substr(0, eq + 1);
        size_t pos = eq + 1;
        bool did = false;
        for (;;) {
            const size_t a = body.find('`', pos);
            const size_t b = a == std::string::npos ? std::string::npos : body.find('`', a + 1);
            if (b == std::string::npos) break;
            std::string tok = body.substr(a + 1, b - a - 1);
            const size_t colon = tok.rfind(':');
            if (colon == std::string::npos) {
                const std::string c = control(tok);
                if (padSection && !c.empty()) { tok = c; did = true; }
            } else if (isPad(tok.substr(0, colon))) {
                const std::string c = control(tok.substr(colon + 1));
                if (!c.empty()) { tok = tok.substr(0, colon + 1) + c; did = true; }
            }
            out += body.substr(pos, a - pos) + "`" + tok + "`";
            pos = b + 1;
        }
        if (!did) continue;
        body = out + body.substr(pos);
        changed = true;
    }
    if (changed) *text = joinLines(lines);
    return changed;
}

bool ppssppPins(std::string* text) {
    const bool bom = text->compare(0, 3, kBom) == 0;
    std::vector<Line> lines = splitLines(bom ? text->substr(3) : *text);
    bool in = false, changed = false;
    for (auto& l : lines) {
        if (isHeader(l.body)) {
            in = trim(l.body) == "[ControlMapping]";
            continue;
        }
        const size_t eq = l.body.find('=');
        if (!in || eq == std::string::npos) continue;
        size_t vs = eq + 1;
        while (vs < l.body.size() && (l.body[vs] == ' ' || l.body[vs] == '\t')) vs++;
        std::vector<std::string> out;
        bool did = false;
        for (const auto& raw : split(trim(l.body.substr(vs)), ',')) {
            const std::string tok = trim(raw);
            std::string mapped;
            bool replaced = false;
            for (const auto& part : split(tok, ':')) {   // PPSSPP's key combos: a:b
                std::string p = part;
                if (p == "10-104") { p = "10-4034"; replaced = true; }   // L2 key -> LTRIGGER+ (4000 + 2 * 17)
                else if (p == "10-105") { p = "10-4036"; replaced = true; }   // R2 key -> RTRIGGER+
                mapped += p + ":";
            }
            mapped.pop_back();   // split gives at least one part
            if (replaced) {
                did = true;
                if (std::find(out.begin(), out.end(), mapped) != out.end()) continue;   // the axis is there already
            }
            out.push_back(replaced ? mapped : tok);
        }
        if (!did) continue;
        std::string v;
        for (size_t i = 0; i < out.size(); i++) v += (i ? "," : "") + out[i];
        l.body = l.body.substr(0, vs) + v;
        changed = true;
    }
    if (changed) *text = (bom ? std::string(kBom) : std::string()) + joinLines(lines);
    return changed;
}

bool azaharPins(std::string* text, std::vector<std::string>* left) {
    // Azahar's guest buttons a trigger can press (NativeLibrary.ButtonType) and their settings.
    struct Guest {
        const char* code;
        const char* setting;
    };
    static const Guest kGuests[] = {{"707", "button_zl"}, {"708", "button_zr"}, {"773", "button_l"}, {"774", "button_r"}};
    std::string t = *text;
    bool changed = false;
    for (const int key : {kKeyL2, kKeyR2}) {
        const std::string keyName = "InputMapping_HostAxis_" + std::to_string(key);
        Entry e = findEntry(t, keyName);
        if (!e.found || (e.tag != "int" && e.tag != "set")) continue;
        const std::string axis = std::to_string(key == kKeyL2 ? kAxisL : kAxisR);
        const std::string axisKey = "InputMapping_HostAxis_" + axis;
        const std::vector<std::string> codes = e.tag == "set" ? e.strings : std::vector<std::string>{e.value};
        std::vector<std::string> keep;
        bool moved = false;
        for (const auto& code : codes) {
            const Guest* g = nullptr;
            for (const auto& c : kGuests) if (code == c.code) g = &c;
            if (!g) {
                keep.push_back(code);
                if (left) left->push_back("key " + std::to_string(key) + " still binds " + code + " (no trigger axis for it)");
                continue;
            }
            const Entry gb = findEntry(t, axisKey + "_GuestButton");
            if (gb.found && gb.value != "-1" && gb.value != code) {
                keep.push_back(code);
                if (left) left->push_back(std::string(g->setting) + " stays on key " + std::to_string(key) + ": axis " + axis + " presses " + gb.value);
                continue;
            }
            bool ok = true;
            if (!gb.found || gb.value != code) {
                ok = putEntry(&t, axisKey + "_GuestButton", intLine(axisKey + "_GuestButton", code))
                     && putEntry(&t, axisKey + "_GuestOrientation", intLine(axisKey + "_GuestOrientation", "0"))
                     && putEntry(&t, axisKey + "_Inverted", boolLine(axisKey + "_Inverted", "false"));
            }
            const std::string reverse = std::string("InputMapping_ReverseMapping_") + g->setting;
            ok = ok && putEntry(&t, g->setting, stringLine(g->setting, "Axis " + axis + "+"))
                 && putEntry(&t, reverse, stringLine(reverse, axisKey));
            if (!ok) return false;   // no </map>: not a preferences file to touch
            moved = true;
        }
        if (!moved) continue;
        e = findEntry(t, keyName);   // the text moved
        if (!e.found) return false;
        const std::string eol = e.eol.empty() ? "" : e.eol;
        t.replace(e.begin, e.end - e.begin, keep.empty() ? std::string() : setLines(keyName, keep) + (eol.empty() ? "\n" : eol));
        changed = true;
    }
    if (changed) *text = t;
    return changed;
}

namespace {

// An Azahar 2127 binding ("engine:gamepad,code:104", "engine:gamepad,axis:17,threshold:0.5,direction:1"):
// its parameters, InputMappingSetting.valueFromString's way. Empty for anything but a gamepad binding.
std::map<std::string, std::string> azaharParams(const std::string& value) {
    std::map<std::string, std::string> out;
    for (const auto& part : split(value, ',')) {
        const size_t colon = part.find(':');
        if (colon == std::string::npos) continue;
        out[part.substr(0, colon)] = part.substr(colon + 1);
    }
    if (out["engine"] != "gamepad") out.clear();
    return out;
}

// Whether params[name] is a whole number, as Kotlin's toIntOrNull takes it (an optional sign, digits).
bool isInt(const std::map<std::string, std::string>& params, const char* name) {
    auto it = params.find(name);
    if (it == params.end()) return false;
    const std::string& v = it->second;
    size_t i = !v.empty() && (v[0] == '-' || v[0] == '+') ? 1 : 0;
    if (i == v.size() || v.size() - i > 9) return false;
    for (; i < v.size(); i++) if (!isdigit((unsigned char)v[i])) return false;
    return true;
}

}  // namespace

bool azaharIniPins(std::string* text, std::vector<std::string>* left) {
    // The four settings a trigger can press (InputMappingSetting.kt), in the order they are tried.
    static const char* const kMovable[] = {"button_zl", "button_zr", "button_l", "button_r"};
    std::vector<Line> lines = splitLines(*text);
    struct Bind {
        size_t line;
        std::string key;
        std::map<std::string, std::string> params;
    };
    std::vector<Bind> binds;   // every [Controls] gamepad binding
    bool controls = false;
    for (size_t i = 0; i < lines.size(); i++) {
        if (isHeader(lines[i].body)) {
            controls = trim(lines[i].body) == "[Controls]";
            continue;
        }
        std::string key, value;
        if (!controls || !keyValue(lines[i].body, &key, &value)) continue;
        auto params = azaharParams(value);
        if (!params.empty()) binds.push_back({i, key, std::move(params)});
    }
    // Whether another setting already has the axis pressed the trigger's way (direction 1). An axis
    // binding without a direction presses nothing in Azahar (InputMappingManager.register keys axes by
    // axis and direction), so it takes nothing.
    auto axisTakenBy = [&binds](const std::string& axis, const std::string& self) -> std::string {
        for (const auto& b : binds) {
            if (b.key == self) continue;
            auto a = b.params.find("axis");
            if (a == b.params.end() || a->second != axis) continue;
            auto d = b.params.find("direction");
            if (d != b.params.end() && isInt(b.params, "direction") && std::stol(d->second) == 1) return b.key;
        }
        return std::string();
    };
    bool changed = false;
    for (const char* name : kMovable) {
        for (auto& b : binds) {
            if (b.key != name) continue;
            auto c = b.params.find("code");
            if (c == b.params.end() || (c->second != std::to_string(kKeyL2) && c->second != std::to_string(kKeyR2))) continue;
            const std::string axis = std::to_string(c->second == std::to_string(kKeyL2) ? kAxisL : kAxisR);
            const std::string other = axisTakenBy(axis, b.key);
            if (!other.empty()) {
                if (left) left->push_back(b.key + " stays on key " + c->second + ": axis " + axis + " presses " + other);
                continue;
            }
            Line& l = lines[b.line];
            const size_t eq = l.body.find('=');
            size_t vs = eq + 1;
            while (vs < l.body.size() && (l.body[vs] == ' ' || l.body[vs] == '\t')) vs++;
            // InputMappingSetting.valueToString's order; 0.5 is what its migration and Azahar's axis
            // binding dialog use.
            l.body = l.body.substr(0, vs) + "engine:gamepad,axis:" + axis + ",threshold:0.5,direction:1";
            b.params = azaharParams("engine:gamepad,axis:" + axis + ",threshold:0.5,direction:1");
            changed = true;
        }
    }
    if (left) {
        for (const auto& b : binds) {
            auto c = b.params.find("code");
            if (c != b.params.end() && (c->second == std::to_string(kKeyL2) || c->second == std::to_string(kKeyR2))
                && std::find_if(std::begin(kMovable), std::end(kMovable), [&](const char* n) { return b.key == n; }) == std::end(kMovable))
                left->push_back(b.key + " is on key " + c->second + ", which the triggers no longer send");
        }
    }
    if (changed) *text = joinLines(lines);
    return changed;
}

bool seedlessPins(std::string* text, std::vector<std::string>* left) {
    std::string t = *text;
    bool changed = false;
    for (const char* prefix : {"", "p1_", "p2_"}) {   // its three key map profiles
        for (const auto& kv : {std::make_pair(8, "104"), std::make_pair(9, "105")}) {   // DS L on L2, DS R on R2
            const std::string name = std::string(prefix) + "k_" + std::to_string(kv.first);
            const Entry e = findEntry(t, name);
            if (!e.found || e.tag != "int" || e.value != kv.second) continue;
            t.replace(e.begin, e.end - e.begin, intLine(name, "-1") + (e.eol.empty() ? "\n" : e.eol));
            changed = true;
        }
    }
    if (left) {
        for (size_t pos = t.find("<int name=\""); pos != std::string::npos; pos = t.find("<int name=\"", pos + 1)) {
            const size_t ns = pos + 11, ne = t.find('"', ns);
            const size_t vs = t.find("value=\"", pos), gt = t.find('>', pos);
            if (ne == std::string::npos || vs == std::string::npos || gt == std::string::npos || vs > gt) continue;
            const std::string name = t.substr(ns, ne - ns), value = t.substr(vs + 7, t.find('"', vs + 7) - vs - 7);
            if (value != "104" && value != "105") continue;
            size_t at = 0;
            if (name.size() > 3 && name[0] == 'p' && isdigit((unsigned char)name[1]) && name[2] == '_') at = 3;
            if (name.size() > at + 2 && (name[at] == 'k' || name[at] == 's') && name[at + 1] == '_'
                && allDigits(name, at + 2, name.size()))
                left->push_back(name + " is on key " + value + ", which the triggers no longer send");
        }
    }
    if (changed) *text = t;
    return changed;
}

bool yabaPins(std::string* text) {
    std::string t = *text;
    bool changed = false;
    size_t pos = 0;
    while ((pos = t.find('"', pos)) != std::string::npos) {
        const size_t q = t.find('"', pos + 1);
        if (q == std::string::npos) break;
        const std::string key = t.substr(pos + 1, q - pos - 1);
        size_t c = q + 1;
        while (c < t.size() && isspace((unsigned char)t[c])) c++;
        if (c >= t.size() || t[c] != ':') {
            pos = q + 1;
            continue;
        }
        c++;
        while (c < t.size() && isspace((unsigned char)t[c])) c++;
        const size_t vs = c;
        if (c < t.size() && t[c] == '-') c++;
        while (c < t.size() && isdigit((unsigned char)t[c])) c++;
        const std::string v = t.substr(vs, c - vs);
        if (v == "104" || v == "105") {
            // YabaSanshiro's codes: 0x80000000 | axis is the axis pressed past its point, 0x90000000 |
            // axis its analog value (PadManagerV16.kt), as signed 32-bit numbers.
            const long long axis = v == "104" ? kAxisL : kAxisR;
            const long long flag = key.compare(0, 10, "PERANALOG_") == 0 ? 0x90000000LL : 0x80000000LL;
            const std::string nv = std::to_string((flag | axis) - 0x100000000LL);
            t.replace(vs, c - vs, nv);
            c = vs + nv.size();
            changed = true;
        }
        pos = c;
    }
    if (changed) *text = t;
    return changed;
}

Result run(const Places& p) {
    Result r;
    // The pad still has its L2/R2 keys (another identity, digital_triggers, gammapad off): every step
    // waits, unrecorded, for a pad with the trigger axes only.
    if (!p.padAnalogOnly) return r;
    auto noted = [&r](const std::string& f, const std::vector<std::string>& left) {
        for (const auto& l : left) r.notes.push_back(f + ": " + l);
    };

    // RetroArch: each config (default and launch) with the overrides in its config folder
    // (<core>/*.cfg), a step of its own: the card's launch config is done when it is there, also when
    // an earlier run found only the internal default (the card not mounted yet).
    const bool raRunning = anyRunning(p, {"com.retroarch.aarch64", "com.retroarch", "com.retroarch.ra32"});
    std::vector<std::string> cfgs;
    for (const auto& cfg : p.raConfigs)
        if (!cfg.empty() && std::find(cfgs.begin(), cfgs.end(), cfg) == cfgs.end()) cfgs.push_back(cfg);
    r.retroarch = cfgs.empty() ? Ran::kNoFile : Ran::kAlreadyDone;
    for (const auto& cfg : cfgs) {
        const Ran one = once(p, retroarchStepId(cfg), raRunning,
                             [&p, &cfg, &r](bool* complete) {
                                 std::vector<std::string> ra{cfg};
                                 std::string text;
                                 r.looked++;
                                 if (const int err = readText(cfg, &text)) {
                                     if (!absent(err)) *complete = false;
                                     return ra;
                                 }
                                 const std::string dir = nanora::raConfigDirFor(text, p.raDefaultConfigDir, nullptr);
                                 if (dir.empty()) return ra;
                                 // The config is internal, its overrides on a card that is out (or not
                                 // mounted yet): the config now, the step again for them.
                                 if (onAbsentVolume(dir)) {
                                     *complete = false;
                                     return ra;
                                 }
                                 r.looked++;
                                 for (const auto& core : listed(dir, true, std::string(), complete)) {
                                     r.looked++;
                                     for (const auto& f : listed(core, false, ".cfg", complete)) ra.push_back(f);
                                 }
                                 return ra;
                             },
                             [](const std::string&, std::string* t) { return retroarchPins(t); }, &r);
        r.retroarch = worse(r.retroarch, one);
    }

    // Dolphin: the pad's settings and its saved profiles, a step for each Config folder: one that is on a
    // card that is out is done when it is back, whatever the other one has.
    const std::string pad = p.padName;
    // MMJR shares the dolphin-emu folder (mods/hotkeys/dolphin.json names both).
    const bool dolphinRunning = anyRunning(p, {"org.dolphinemu.dolphinemu", "org.dolphinemu.mmjr"});
    if (nanoowned::migrationDone(p.sidecar, kDolphinId)) {
        r.dolphin = Ran::kAlreadyDone;   // by a build that had one step for all the folders
    } else {
        std::vector<std::string> dirs;
        struct stat st;
        for (const auto& dir : p.dolphinConfigDirs)
            if (lstat(dir.c_str(), &st) == 0 && std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) dirs.push_back(dir);
        if (!dirs.empty()) r.dolphin = Ran::kAlreadyDone;
        for (const auto& dir : dirs) {
            const Ran one = once(p, dolphinStepId(dir), dolphinRunning,
                                 [&p, &dir, &r](bool* complete) {
                                     std::vector<std::string> dol;
                                     // Files that may still name the old pad: their pins would not be seen.
                                     if (!p.dolphinRenameId.empty()
                                         && !nanoowned::migrationDone(p.sidecar, p.dolphinRenameId + dir)) {
                                         *complete = false;
                                         return dol;
                                     }
                                     dol.push_back(dir + "/GCPadNew.ini");
                                     dol.push_back(dir + "/WiimoteNew.ini");
                                     for (const char* sub : {"/Profiles/GCPad", "/Profiles/Wiimote"}) {
                                         r.looked++;
                                         for (const auto& f : listed(dir + sub, false, ".ini", complete)) dol.push_back(f);
                                     }
                                     return dol;
                                 },
                                 [&pad](const std::string&, std::string* t) { return dolphinPins(t, pad); }, &r);
            r.dolphin = worse(r.dolphin, one);
        }
    }

    // PPSSPP: controls.ini and the per-game settings beside it.
    r.ppsspp = once(p, kPpssppId, anyRunning(p, {"org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"}),
                    [&p, &r](bool* complete) {
                        std::vector<std::string> psp;
                        if (!p.ppssppSystemDir.empty()) {
                            r.looked++;
                            psp.push_back(p.ppssppSystemDir + "/controls.ini");
                            for (const auto& f : listed(p.ppssppSystemDir, false, "_ppsspp.ini", complete)) psp.push_back(f);
                        }
                        return psp;
                    },
                    [](const std::string&, std::string* t) { return ppssppPins(t); }, &r);

    // SeedlessDS: with its analog-trigger path turned off by the user (D7 keeps that), DS L / R keep
    // their key binds, so the digital_triggers switch still brings the old behaviour back. When that
    // cannot be told, nothing is cleared and the step is tried again.
    bool seedlessAnalogOff = false;
    r.seedless = once(p, kSeedlessId, anyRunning(p, {"com.seedlessds.app"}),
                      [&p, &r, &seedlessAnalogOff](bool* complete) {
                          std::string cfg;
                          r.looked++;
                          const int err = p.seedlessConfig.empty() ? ENOENT : readText(p.seedlessConfig, &cfg);
                          AnalogTriggers analog = AnalogTriggers::kOn;   // no file: the app's default
                          if (!absent(err)) analog = err ? AnalogTriggers::kUnknown : seedlessAnalogTriggers(cfg);
                          if (analog == AnalogTriggers::kUnknown) {
                              r.notes.push_back(p.seedlessConfig + ": _AnalogTriggers could not be read; tried again");
                              *complete = false;
                              return std::vector<std::string>();
                          }
                          seedlessAnalogOff = analog == AnalogTriggers::kOff;
                          return p.seedlessKeymaps;
                      },
                      [&noted, &seedlessAnalogOff](const std::string& f, std::string* t) {
                          std::vector<std::string> left;
                          if (seedlessAnalogOff) {
                              std::string probe = *t;
                              if (seedlessPins(&probe, &left))
                                  left.insert(left.begin(), "DS L/R keep their L2/R2 key binds: _AnalogTriggers is off");
                              noted(f, left);
                              return false;
                          }
                          const bool did = seedlessPins(t, &left);
                          noted(f, left);
                          return did;
                      }, &r);

    r.yaba = once(p, kYabaId, anyRunning(p, {"org.devmiyax.yabasanshioro2"}), [&p](bool*) { return p.yabaKeymaps; },
                  [](const std::string&, std::string* t) { return yabaPins(t); }, &r);

    // Azahar: every time (its Auto-map puts ZL/ZR back on the keys), never while it runs. Its
    // SharedPreferences (2126, and 2127 until its first run moves them), then its config.ini and the
    // per-game files beside it (2127.0 on).
    if (anyRunning(p, {"org.azahar_emu.azahar"})) {
        r.azahar = Ran::kRunning;
    } else {
        auto one = [&](const std::string& file, bool (*step)(std::string*, std::vector<std::string>*)) {
            bool did = false;
            std::vector<std::string> left;
            const int err = nanora::raEditFile(file, [&](std::string* t) {
                left.clear();
                did = step(t, &left);
                return did;
            });
            noted(file, left);
            if (absent(err)) return Ran::kNoFile;
            if (err) {
                r.notes.push_back(file + ": could not be rewritten (" + std::to_string(err) + ")");
                return Ran::kFailed;
            }
            if (did) r.changed.push_back(file);
            return Ran::kDone;
        };
        if (!p.azaharPrefs.empty()) r.azahar = worse(r.azahar, one(p.azaharPrefs, azaharPins));
        if (!p.azaharConfigDir.empty()) {
            // Not counted in looked (the one-time steps' reads): like the preferences, read at every run.
            std::vector<std::string> inis{p.azaharConfigDir + "/config.ini"};
            bool complete = true;   // not asked: this runs every time
            for (const auto& f : listed(p.azaharConfigDir + "/custom", false, ".ini", &complete)) inis.push_back(f);
            for (const auto& f : inis) r.azahar = worse(r.azahar, one(f, azaharIniPins));
        }
    }
    return r;
}

}  // namespace trigpins
}  // namespace android
