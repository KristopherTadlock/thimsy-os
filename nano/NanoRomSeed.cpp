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

#include "NanoRomSeed.h"
#include "platform/seams/StorageNames.h"   // the storage names respelled below (CU-W40-C1-6)

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <algorithm>
#include <set>

namespace android {
namespace nanoromseed {

namespace {

const char kTree[] = "content://com.android.externalstorage.documents/tree/";

std::string lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char)s[a])) a++;
    while (b > a && isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

bool isVolumeId(const std::string& v) {
    return !v.empty() && v.find_first_not_of("0123456789ABCDEFabcdef-") == std::string::npos;
}

bool startsWith(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }

// A folder below a volume's root by plain folder names, not in a folder system_server never gives
// (the same rules as NanoUriGrant.allowedFolder, stricter on Android).
bool allowedRel(const std::string& rel) {
    if (rel.empty()) return false;
    size_t a = 0;
    bool first = true;
    while (a <= rel.size()) {
        size_t b = rel.find('/', a);
        if (b == std::string::npos) b = rel.size();
        const std::string part = rel.substr(a, b - a);
        if (part.empty() || part == "." || part == "..") return false;
        for (unsigned char c : part)
            if (c < 0x20 || c == 0x7f || c == ':' || c == '|' || c == '\\') return false;
        if (first) {
            const std::string l = lower(part);
            for (const char* p : {"android", "dcim", "pictures", "movies", "recordings", "documents", "nano backup"})
                if (l == p) return false;
        }
        first = false;
        a = b + 1;
    }
    return true;
}

std::string pctEncode(const std::string& s) {
    static const char kHex[] = "0123456789ABCDEF";
    std::string u;
    for (unsigned char c : s) {
        if (isalnum(c) || strchr("_-!.~'()*", c)) u += (char)c;
        else { u += '%'; u += kHex[c >> 4]; u += kHex[c & 15]; }
    }
    return u;
}

std::string pctDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

// The character references of Android's settings files (what FastXmlSerializer writes).
std::string xmlDecode(const std::string& v) {
    std::string out;
    for (size_t i = 0; i < v.size(); i++) {
        const size_t semi = v[i] == '&' ? v.find(';', i) : std::string::npos;
        if (semi == std::string::npos || semi - i > 10) {
            out += v[i];
            continue;
        }
        const std::string ent = v.substr(i + 1, semi - i - 1);
        if (ent == "lt") out += '<';
        else if (ent == "gt") out += '>';
        else if (ent == "amp") out += '&';
        else if (ent == "quot") out += '"';
        else if (ent == "apos") out += '\'';
        else if (ent.size() > 1 && ent[0] == '#') {
            const bool hex = ent[1] == 'x' || ent[1] == 'X';
            char* end = nullptr;
            const long c = strtol(ent.c_str() + (hex ? 2 : 1), &end, hex ? 16 : 10);
            if (!end || *end || c <= 0 || c > 0x7f) { out += v[i]; continue; }
            out += (char)c;
        } else {
            out += v[i];
            continue;
        }
        i = semi;
    }
    return out;
}

std::string xmlEscape(const std::string& v) {
    std::string esc;
    for (unsigned char c : v) {
        if (c < 0x20) esc += "&#" + std::to_string(c) + ";";
        else if (c == '"') esc += "&quot;";
        else if (c == '&') esc += "&amp;";
        else if (c == '<') esc += "&lt;";
        else if (c == '>') esc += "&gt;";
        else esc += (char)c;
    }
    return esc;
}

// ---- Android settings files (<map> of <string name="..">) ----

bool prefsReady(std::string* text, std::string* why) {
    if (text->find("<map") == std::string::npos) {
        *why = "not a settings file";
        return false;
    }
    const size_t empty = text->find("<map />");
    if (empty != std::string::npos) text->replace(empty, 7, "<map>\n</map>");
    if (text->rfind("</map>") == std::string::npos) {
        *why = "settings file is cut short";
        return false;
    }
    return true;
}

struct Spot {
    enum Kind { kAbsent, kEmpty, kValue, kBad } kind = kAbsent;
    size_t tagBegin = 0, tagEnd = 0;   // the whole element
    size_t valBegin = 0, valEnd = 0;   // its text (kValue)
};

// The element <tag name="NAME"> ... </tag>, or <tag name="NAME" /> (Android writes an empty one so).
Spot findElement(const std::string& t, const char* tag, const std::string& name) {
    Spot s;
    const std::string open = std::string("<") + tag + " name=\"" + name + "\"";
    const std::string close = std::string("</") + tag + ">";
    const size_t a = t.find(open);
    if (a == std::string::npos) return s;
    size_t e = a + open.size();
    while (e < t.size() && t[e] == ' ') e++;
    s.tagBegin = a;
    if (t.compare(e, 2, "/>") == 0) {
        s.kind = Spot::kEmpty;
        s.tagEnd = e + 2;
        return s;
    }
    if (e >= t.size() || t[e] != '>') {
        s.kind = Spot::kBad;
        return s;
    }
    s.valBegin = e + 1;
    const size_t b = t.find(close, s.valBegin);
    if (b == std::string::npos) {
        s.kind = Spot::kBad;
        return s;
    }
    s.valEnd = b;
    s.tagEnd = b + close.size();
    s.kind = Spot::kValue;
    return s;
}

// <string name="NAME">raw</string> where it is (raw already escaped), else before </map>.
void putString(std::string* t, const std::string& name, const std::string& rawEscaped) {
    const Spot s = findElement(*t, "string", name);
    const std::string el = "<string name=\"" + name + "\">" + rawEscaped + "</string>";
    if (s.kind == Spot::kValue) t->replace(s.valBegin, s.valEnd - s.valBegin, rawEscaped);
    else if (s.kind == Spot::kEmpty) t->replace(s.tagBegin, s.tagEnd - s.tagBegin, el);
    else t->insert(t->rfind("</map>"), "    " + el + "\n");
}

std::string readString(const std::string& t, const std::string& name) {
    const Spot s = findElement(t, "string", name);
    return s.kind == Spot::kValue ? xmlDecode(t.substr(s.valBegin, s.valEnd - s.valBegin)) : std::string();
}

// ---- JSON list of strings (ARMSX2's romsDirs), read as org.json writes and reads it ----

bool parseJsonStrings(const std::string& j, std::vector<std::string>* out, size_t* closePos) {
    size_t i = 0;
    auto ws = [&]() { while (i < j.size() && isspace((unsigned char)j[i])) i++; };
    ws();
    if (i >= j.size() || j[i] != '[') return false;
    i++;
    ws();
    if (i < j.size() && j[i] == ']') {
        *closePos = i;
        i++;
        ws();
        return i == j.size();
    }
    for (;;) {
        ws();
        if (i >= j.size() || j[i] != '"') return false;
        i++;
        std::string s;
        for (;;) {
            if (i >= j.size()) return false;
            const char c = j[i++];
            if (c == '"') break;
            if (c != '\\') { s += c; continue; }
            if (i >= j.size()) return false;
            const char e = j[i++];
            switch (e) {
                case '"': case '\\': case '/': s += e; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                case 'u': {
                    if (i + 4 > j.size()) return false;
                    char* end = nullptr;
                    const std::string h = j.substr(i, 4);
                    const long u = strtol(h.c_str(), &end, 16);
                    if (!end || *end) return false;
                    i += 4;
                    if (u < 0x80) s += (char)u;
                    else if (u < 0x800) { s += (char)(0xC0 | (u >> 6)); s += (char)(0x80 | (u & 0x3F)); }
                    else { s += (char)(0xE0 | (u >> 12)); s += (char)(0x80 | ((u >> 6) & 0x3F)); s += (char)(0x80 | (u & 0x3F)); }
                    break;
                }
                default: return false;
            }
        }
        out->push_back(s);
        ws();
        if (i < j.size() && j[i] == ',') { i++; continue; }
        if (i < j.size() && j[i] == ']') {
            *closePos = i;
            i++;
            ws();
            return i == j.size();
        }
        return false;
    }
}

std::string jsonQuote(const std::string& s) {   // as org.json: / is written \/
    std::string q = "\"";
    for (unsigned char c : s) {
        if (c == '"') q += "\\\"";
        else if (c == '\\') q += "\\\\";
        else if (c == '/') q += "\\/";
        else if (c == '\n') q += "\\n";
        else if (c == '\r') q += "\\r";
        else if (c == '\t') q += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); q += b; }
        else q += (char)c;
    }
    return q + "\"";
}

// The values whose folder is not among `have` (a key set), each once, in order.
std::vector<std::string> missingFrom(const std::vector<std::string>& values, std::set<std::string> have) {
    std::vector<std::string> add;
    for (const auto& v : values)
        if (have.insert(sameFolderKey(v)).second) add.push_back(v);
    return add;
}

// ---- line files ----

struct Lines {
    std::vector<std::string> v;   // each as it was, a CR kept
    bool finalNewline = false;
    bool crlf = false;
};

Lines splitLines(const std::string& t) {
    Lines l;
    l.crlf = t.find("\r\n") != std::string::npos;
    size_t a = 0;
    while (a < t.size()) {
        const size_t b = t.find('\n', a);
        if (b == std::string::npos) {
            l.v.push_back(t.substr(a));
            a = t.size();
        } else {
            l.v.push_back(t.substr(a, b - a));
            a = b + 1;
            if (a == t.size()) l.finalNewline = true;
        }
    }
    return l;
}

std::string joinLines(const Lines& l) {
    std::string out;
    for (size_t i = 0; i < l.v.size(); i++) {
        out += l.v[i];
        if (i + 1 < l.v.size() || l.finalNewline) out += '\n';
    }
    return out;
}

std::string noCr(std::string s) {
    while (!s.empty() && s.back() == '\r') s.pop_back();
    return s;
}

std::string withEol(const Lines& l, const std::string& line) { return l.crlf ? line + "\r" : line; }

// "key = value" (any spaces): the value, trimmed. False when the line is not that key.
bool keyValue(const std::string& line, const char* key, std::string* value) {
    const size_t eq = line.find('=');
    if (eq == std::string::npos) return false;
    if (strcasecmp(trim(line.substr(0, eq)).c_str(), key) != 0) return false;
    *value = trim(line.substr(eq + 1));
    return true;
}

}  // namespace

bool folderOf(const std::string& path, Folder* out) {
    std::string p = path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    if (p.empty() || p[0] != '/' || p.find("//") != std::string::npos) return false;
    const nanoseam::storage::Names& n = nanoseam::storage::names();
    std::string volume, rest;
    for (const char* pre : n.internalWithSelf) {
        if (startsWith(p, pre)) {
            volume = "primary";
            rest = p.substr(strlen(pre));
            break;
        }
    }
    if (volume.empty()) {
        for (const char* pre : {n.volumes, n.volumesRaw}) {
            if (!startsWith(p, pre)) continue;
            const size_t sl = p.find('/', strlen(pre));
            if (sl == std::string::npos) return false;
            volume = p.substr(strlen(pre), sl - strlen(pre));
            rest = p.substr(sl + 1);
            break;
        }
        if (!isVolumeId(volume)) return false;
    }
    if (!allowedRel(rest)) return false;
    out->volume = volume;
    out->rel = rest;
    return true;
}

std::string folderPath(const Folder& f) {
    const nanoseam::storage::Names& n = nanoseam::storage::names();
    return (f.volume == "primary" ? std::string(n.internalStorage)
                                  : n.volumes + f.volume + "/") + f.rel;
}

std::string folderUri(const Folder& f) { return std::string(kTree) + pctEncode(f.volume + ":" + f.rel); }

std::string sameFolderKey(const std::string& value) {
    const std::string v = trim(value);
    auto key = [](const std::string& volume, std::string rel) {
        while (!rel.empty() && rel.front() == '/') rel.erase(0, 1);
        while (!rel.empty() && rel.back() == '/') rel.pop_back();
        return lower(volume) + ":" + lower(rel);
    };
    if (startsWith(v, kTree)) {
        const std::string id = pctDecode(v.substr(strlen(kTree)));
        const size_t colon = id.find(':');
        if (colon != std::string::npos) return key(id.substr(0, colon), id.substr(colon + 1));
        return lower(v);
    }
    Folder f;
    if (folderOf(v, &f)) return key(f.volume, f.rel);
    std::string t = lower(v);
    while (t.size() > 1 && t.back() == '/') t.pop_back();
    return t;
}

Result mergeArmsx2(std::string* text, const std::vector<std::string>& values, std::string* why) {
    std::string t = *text;
    if (!prefsReady(&t, why)) return Result::kSkip;
    const Spot s = findElement(t, "string", "romsDirs");
    if (s.kind == Spot::kBad) {
        *why = "romsDirs is cut short";
        return Result::kSkip;
    }
    std::string raw = s.kind == Spot::kValue ? xmlDecode(t.substr(s.valBegin, s.valEnd - s.valBegin)) : std::string();
    std::vector<std::string> have;
    size_t close = 0;
    if (!trim(raw).empty()) {
        if (!parseJsonStrings(raw, &have, &close)) {
            *why = "romsDirs is not a list ARMSX2 wrote";
            return Result::kSkip;
        }
        std::set<std::string> keys;
        for (const auto& h : have) keys.insert(sameFolderKey(h));
        const std::vector<std::string> add = missingFrom(values, keys);
        if (add.empty()) return Result::kUnchanged;
        std::string more;
        for (const auto& a : add) more += (have.empty() && more.empty() ? "" : ",") + jsonQuote(a);
        raw.insert(close, more);
    } else {
        // ARMSX2 reads its older single "roms" folder only while romsDirs is missing, so it goes first.
        std::vector<std::string> list;
        const std::string legacy = trim(readString(t, "roms"));
        if (!legacy.empty()) list.push_back(legacy);
        std::set<std::string> keys;
        if (!legacy.empty()) keys.insert(sameFolderKey(legacy));
        for (const auto& a : missingFrom(values, keys)) list.push_back(a);
        if (list.empty()) return Result::kUnchanged;
        raw = "[";
        for (size_t i = 0; i < list.size(); i++) raw += (i ? "," : "") + jsonQuote(list[i]);
        raw += "]";
    }
    putString(&t, "romsDirs", xmlEscape(raw));
    *text = t;
    return Result::kMerged;
}

Result mergeDolphin(std::string* text, const std::vector<std::string>& values, std::string* why) {
    Lines l = splitLines(*text);
    int general = -1, generals = 0;
    for (size_t i = 0; i < l.v.size(); i++) {
        const std::string t = trim(noCr(l.v[i]));
        if (!t.empty() && t[0] == '[') {
            if (strcasecmp(t.c_str(), "[General]") == 0) {
                generals++;
                general = (int)i;
            }
        }
    }
    if (generals > 1) {
        *why = "more than one [General] section";
        return Result::kSkip;
    }
    size_t end = l.v.size(), countLine = (size_t)-1, lastIso = (size_t)-1, lastBody = (size_t)-1;
    long count = 0, maxIndex = -1;
    std::set<std::string> keys;
    if (general >= 0) {
        for (size_t i = (size_t)general + 1; i < l.v.size(); i++) {
            const std::string t = trim(noCr(l.v[i]));
            if (!t.empty() && t[0] == '[') { end = i; break; }
            if (!t.empty() && t[0] != '#' && t[0] != ';') lastBody = i;
            std::string v;
            if (keyValue(t, "ISOPaths", &v)) {
                char* e = nullptr;
                count = strtol(v.c_str(), &e, 10);
                if (v.empty() || !e || *e || count < 0 || count > 100000) {
                    *why = "ISOPaths is not a count";
                    return Result::kSkip;
                }
                countLine = i;
                continue;
            }
            const size_t eq = t.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = trim(t.substr(0, eq));
            if (k.size() > 7 && strncasecmp(k.c_str(), "ISOPath", 7) == 0 && k.find_first_not_of("0123456789", 7) == std::string::npos) {
                const long idx = strtol(k.c_str() + 7, nullptr, 10);
                maxIndex = std::max(maxIndex, idx);
                lastIso = i;
                const std::string val = trim(t.substr(eq + 1));
                if (!val.empty()) keys.insert(sameFolderKey(val));
            }
        }
    }
    const std::vector<std::string> add = missingFrom(values, keys);
    if (add.empty()) return Result::kUnchanged;
    const long n = std::max(count, maxIndex + 1);
    std::vector<std::string> fresh;
    for (size_t i = 0; i < add.size(); i++) fresh.push_back(withEol(l, "ISOPath" + std::to_string(n + (long)i) + " = " + add[i]));
    const std::string countText = withEol(l, "ISOPaths = " + std::to_string(n + (long)add.size()));
    if (general < 0) {
        l.v.push_back(withEol(l, "[General]"));
        l.v.push_back(countText);
        for (const auto& f : fresh) l.v.push_back(f);
        l.finalNewline = true;
    } else {
        size_t at = lastIso != (size_t)-1 ? lastIso + 1
                    : countLine != (size_t)-1 ? countLine + 1
                    : lastBody != (size_t)-1 ? lastBody + 1 : (size_t)general + 1;
        if (at > end) at = end;
        if (countLine != (size_t)-1) l.v[countLine] = countText;   // in place: no line moves
        l.v.insert(l.v.begin() + (long)at, fresh.begin(), fresh.end());
        if (countLine == (size_t)-1) l.v.insert(l.v.begin() + (long)at, countText);
    }
    *text = joinLines(l);
    return Result::kMerged;
}

Result mergeRetroarch(std::string* text, const std::vector<std::string>& values, std::string* why) {
    (void)why;
    if (values.empty()) return Result::kUnchanged;
    Lines l = splitLines(*text);
    size_t at = (size_t)-1;
    std::string current;
    for (size_t i = 0; i < l.v.size(); i++) {
        std::string v;
        if (keyValue(noCr(l.v[i]), "rgui_browser_directory", &v)) {
            at = i;   // the last one counts, as RetroArch reads it
            current = v;
        }
    }
    if (at != (size_t)-1) {
        if (current.size() >= 2 && current.front() == '"' && current.back() == '"') current = trim(current.substr(1, current.size() - 2));
        if (!current.empty() && strcasecmp(current.c_str(), "default") != 0) return Result::kUnchanged;   // the user's
    }
    const std::string line = withEol(l, "rgui_browser_directory = \"" + values[0] + "\"");
    if (at != (size_t)-1) {
        l.v[at] = line;
    } else {
        l.v.push_back(line);
        l.finalNewline = true;
    }
    *text = joinLines(l);
    return Result::kMerged;
}

Result mergeAzahar(std::string* text, const std::vector<std::string>& values, std::string* why) {
    if (values.empty()) return Result::kUnchanged;
    std::string t = *text;
    if (!prefsReady(&t, why)) return Result::kSkip;
    const Spot s = findElement(t, "string", "game_path");
    if (s.kind == Spot::kBad) {
        *why = "game_path is cut short";
        return Result::kSkip;
    }
    if (!trim(readString(t, "game_path")).empty()) return Result::kUnchanged;   // the user's folder
    putString(&t, "game_path", xmlEscape(values[0]));
    *text = t;
    return Result::kMerged;
}

namespace {

// onlyIfThere: the set is edited only when the file already has it (a key not read from the emulator's
// source is never created).
Result mergeSet(std::string* text, const char* name, const std::vector<std::string>& values, std::string* why,
                bool onlyIfThere = false) {
    std::string t = *text;
    if (!prefsReady(&t, why)) return Result::kSkip;
    const Spot s = findElement(t, "set", name);
    if (onlyIfThere && s.kind != Spot::kValue && s.kind != Spot::kEmpty && s.kind != Spot::kBad) {
        *why = std::string(name) + " is not in the file (key not checked against the emulator's source)";
        return Result::kSkip;
    }
    if (s.kind == Spot::kBad) {
        *why = std::string(name) + " is cut short";
        return Result::kSkip;
    }
    std::set<std::string> keys;
    size_t lastEnd = std::string::npos;
    if (s.kind == Spot::kValue) {
        size_t i = s.valBegin;
        while (i < s.valEnd) {
            if (isspace((unsigned char)t[i])) { i++; continue; }
            if (t.compare(i, 8, "<string>") != 0) {
                *why = std::string(name) + " holds something other than strings";
                return Result::kSkip;
            }
            const size_t b = t.find("</string>", i + 8);
            if (b == std::string::npos || b > s.valEnd) {
                *why = std::string(name) + " is cut short";
                return Result::kSkip;
            }
            keys.insert(sameFolderKey(xmlDecode(t.substr(i + 8, b - i - 8))));
            i = b + 9;
            lastEnd = i;
        }
    }
    const std::vector<std::string> add = missingFrom(values, keys);
    if (add.empty()) return Result::kUnchanged;
    std::string kids;
    for (const auto& a : add) kids += "        <string>" + xmlEscape(a) + "</string>\n";
    const std::string open = std::string("<set name=\"") + name + "\">";
    if (lastEnd != std::string::npos) {
        t.insert(lastEnd, "\n" + kids.substr(0, kids.size() - 1));
    } else if (s.kind == Spot::kValue || s.kind == Spot::kEmpty) {
        t.replace(s.tagBegin, s.tagEnd - s.tagBegin, open + "\n" + kids + "    </set>");
    } else {
        t.insert(t.rfind("</map>"), "    " + open + "\n" + kids + "    </set>\n");
    }
    *text = t;
    return Result::kMerged;
}

}  // namespace

Result mergeWatermelon(std::string* text, const std::vector<std::string>& values, std::string* why) {
    return mergeSet(text, "rom_search_dirs", values, why);
}

Result mergeSeedless(std::string* text, const std::vector<std::string>& values, std::string* why) {
    return mergeSet(text, "folders", values, why, true);
}

const std::vector<Writer>& writers() {
    static const std::vector<Writer> kWriters = {
        {"com.armsx2", true, false, true, mergeArmsx2},
        {"org.dolphinemu.dolphinemu", true, true, true, mergeDolphin},
        {kRetroarchPkg, false, true, false, mergeRetroarch},
        {"org.azahar_emu.azahar", true, false, true, mergeAzahar},
        {"me.magnum.melondualds", true, false, true, mergeWatermelon},
        {"com.seedlessds.app", true, false, true, mergeSeedless},
    };
    return kWriters;
}

std::string retroarchSeedFile(bool ready, const std::string& defaultConfig, const std::string& launchConfig,
                              const std::function<std::string(const std::string&)>& raw) {
    if (!ready) return std::string();
    const std::string& cfg = launchConfig.empty() ? defaultConfig : launchConfig;
    if (cfg.empty()) return std::string();
    return raw ? raw(cfg) : cfg;
}

bool hasWriter(const std::string& pkg) {
    for (const auto& w : writers())
        if (pkg == w.pkg) return true;
    return false;
}

std::vector<Seed> plan(const std::string& romsRoot, const std::vector<SystemFolders>& systems,
                       const std::function<bool(const std::string& volume)>& mounted,
                       const std::function<bool(const std::string& path)>& exists) {
    std::vector<Seed> seeds;
    for (const auto& s : systems) {
        if (!hasWriter(s.pkg)) continue;
        Seed* seed = nullptr;
        for (auto& x : seeds)
            if (x.pkg == s.pkg) seed = &x;
        for (const auto& d : s.dirs) {
            Folder f;
            if (!folderOf(d, &f) || !mounted(f.volume) || !exists(d)) continue;
            if (!seed) {
                seeds.push_back(Seed{s.pkg, {}});
                seed = &seeds.back();
            }
            bool have = false;
            for (const auto& x : seed->folders) have = have || (x.volume == f.volume && lower(x.rel) == lower(f.rel));
            if (!have) seed->folders.push_back(f);
        }
    }
    std::vector<Seed> out;
    for (auto& seed : seeds) {
        if (seed.folders.empty()) continue;
        if (seed.pkg == kRetroarchPkg) {
            // One start folder: the ROMs folder when it holds a system folder of the cores, else the
            // folder all of them share.
            Folder root;
            std::vector<Folder> one;
            if (!romsRoot.empty() && folderOf(romsRoot, &root) && mounted(root.volume) && exists(romsRoot)) {
                for (const auto& f : seed.folders)
                    if (f.volume == root.volume && startsWith(lower(f.rel), lower(root.rel) + "/")) {
                        one.push_back(root);
                        break;
                    }
            }
            if (one.empty()) {
                bool same = true;
                Folder parent;
                for (size_t i = 0; i < seed.folders.size(); i++) {
                    const size_t sl = seed.folders[i].rel.rfind('/');
                    if (sl == std::string::npos) { same = false; break; }
                    const Folder p{seed.folders[i].volume, seed.folders[i].rel.substr(0, sl)};
                    if (i == 0) parent = p;
                    else if (p.volume != parent.volume || lower(p.rel) != lower(parent.rel)) { same = false; break; }
                }
                if (same) one.push_back(parent);
            }
            if (one.empty()) continue;
            seed.folders = one;
        } else {
            std::stable_sort(seed.folders.begin(), seed.folders.end(), [](const Folder& a, const Folder& b) {
                const bool ap = a.volume != "primary", bp = b.volume != "primary";
                return ap != bp ? !ap : (ap && a.volume < b.volume);
            });
        }
        out.push_back(seed);
    }
    return out;
}

std::vector<Report> sync(const Env& env, const std::vector<Seed>& seeds) {
    std::vector<Report> reports;
    for (const auto& seed : seeds) {
        const Writer* w = nullptr;
        for (const auto& x : writers())
            if (seed.pkg == x.pkg) w = &x;
        if (!w || seed.folders.empty()) continue;
        Report r;
        r.pkg = seed.pkg;
        auto done = [&](Outcome o, const std::string& note) {
            r.outcome = o;
            r.note = note;
            reports.push_back(r);
        };
        if (!env.installed(seed.pkg)) { done(Outcome::kNotInstalled, ""); continue; }
        const std::string file = env.fileOf ? env.fileOf(seed.pkg) : std::string();
        if (file.empty()) { done(Outcome::kLater, "no settings file yet"); continue; }
        std::string text;
        if (!env.read(file, w->shared, &text)) { done(Outcome::kLater, "no settings file yet"); continue; }
        if (text.size() > kMaxFileSize) { done(Outcome::kSkipped, "settings file too big"); continue; }
        // Folders Nano offered this emulator before are not offered again: one the user took out of the
        // emulator's list stays out.
        const std::set<std::string> before = env.offered ? env.offered(seed.pkg) : std::set<std::string>();
        std::vector<std::string> values, keys;
        std::vector<Folder> fresh;
        for (const auto& f : seed.folders) {
            const std::string v = w->uri ? folderUri(f) : folderPath(f);
            if (before.count(sameFolderKey(v))) continue;
            values.push_back(v);
            keys.push_back(sameFolderKey(v));
            fresh.push_back(f);
        }
        if (values.empty()) { done(Outcome::kUnchanged, "offered before"); continue; }
        auto remember = [&]() { if (env.noteOffered) env.noteOffered(seed.pkg, keys); };
        std::string merged = text, why;
        const Result res = w->merge(&merged, values, &why);
        if (res == Result::kSkip) { done(Outcome::kSkipped, why); continue; }
        if (res == Result::kUnchanged) {
            // Listed already, but never offered by this Nano: settings that came back from the card (a fresh
            // install, an adopted card) name the folders, whose grants were the old install's. Folders the
            // file names are given again (the same grant twice changes nothing); without the grant ARMSX2
            // and Dolphin list no games (review51).
            // As written (Dolphin.ini) or with JSON's escaped slashes (ARMSX2's romsDirs, org.json: "\/").
            // The first refusal stops the round: each grant can wait seconds for the bridge.
            if (w->needsGrant) {
                bool granted = true;
                for (size_t i = 0; i < fresh.size() && granted; i++) {
                    std::string escaped;
                    for (char c : values[i]) {
                        if (c == '/') escaped += '\\';
                        escaped += c;
                    }
                    if (text.find(values[i]) != std::string::npos || text.find(escaped) != std::string::npos)
                        granted = env.grant(seed.pkg, fresh[i]);
                }
                if (!granted) { done(Outcome::kLater, "a folder was not given"); continue; }
            }
            remember();
            done(Outcome::kUnchanged, "");
            continue;
        }
        // It writes its settings back from memory when it closes: not while it runs.
        if (env.running(seed.pkg)) { done(Outcome::kLater, "running"); continue; }
        if (w->needsGrant) {
            bool granted = true;
            for (const auto& f : fresh) granted = granted && env.grant(seed.pkg, f);
            if (!granted) { done(Outcome::kLater, "a folder was not given"); continue; }
            if (env.running(seed.pkg)) { done(Outcome::kLater, "running"); continue; }
        }
        if (!env.backup(seed.pkg, file, text)) { done(Outcome::kLater, "no backup copy"); continue; }
        if (!env.write(file, w->shared, text, merged)) { done(Outcome::kLater, "write failed"); continue; }
        std::string again, ignore;
        const bool verified = env.read(file, w->shared, &again) && w->merge(&again, values, &ignore) == Result::kUnchanged;
        remember();
        done(Outcome::kSeeded, verified ? std::to_string(values.size()) + " folder(s)" : "written, not verified");
    }
    return reports;
}

bool allSettled(const std::vector<Report>& reports) {
    for (const auto& r : reports)
        if (r.outcome == Outcome::kLater) return false;
    return true;
}

}  // namespace nanoromseed
}  // namespace android
