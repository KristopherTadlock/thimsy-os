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

#include <stdint.h>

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

// A volume whose folders system_server gives (NanoUriGrant.parse, the same forms: one it refuses holds up every
// other folder): 1234-ABCD, an NTFS drive's 16 hex digits, 32 of them, or a UUID.
bool grantVolume(const std::string& v) {
    if (v == "primary") return true;
    std::string form;
    for (char c : v) form += c == '-' ? '-' : 'x';
    return isVolumeId(v) && (form == "xxxx-xxxx" || form == std::string(16, 'x') || form == std::string(32, 'x') ||
                             form == "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx");
}

bool startsWith(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }

// Whether s is text the emulators' settings can hold (UTF-8, as Java and protobuf check it). A card can hold
// a folder whose name is not; written into a settings file it can make the app drop the whole file.
bool isUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        const size_t n = c < 0x80 ? 1 : c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
        if (n == 0 || i + n > s.size()) return false;
        for (size_t k = 1; k < n; k++)
            if (((unsigned char)s[i + k] & 0xC0) != 0x80) return false;
        const unsigned char d = n > 2 ? (unsigned char)s[i + 1] : 0;
        // Longer than needed, half a surrogate pair, or above the last code point.
        if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) return false;
        i += n;
    }
    return true;
}

// A folder below a volume's root by plain folder names, not in a folder system_server never gives
// (the same rules as NanoUriGrant.allowedFolder, stricter on Android).
bool allowedRel(const std::string& rel) {
    if (rel.empty() || !isUtf8(rel)) return false;
    size_t a = 0;
    bool first = true;
    while (a <= rel.size()) {
        size_t b = rel.find('/', a);
        if (b == std::string::npos) b = rel.size();
        const std::string part = rel.substr(a, b - a);
        if (part.empty() || part == "." || part == "..") return false;
        // A space at either end does not survive the grant command's trim (review 52, as hakuX's isFolderName).
        if (part.front() == ' ' || part.back() == ' ') return false;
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
        size_t semi = std::string::npos;   // a reference is short: no look further than that
        for (size_t j = i + 1; v[i] == '&' && semi == std::string::npos && j < v.size() && j <= i + 10; j++)
            if (v[j] == ';') semi = j;
        if (semi == std::string::npos) {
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
    // Android writes none; an element inside one would be taken for a setting.
    if (text->find("<!--") != std::string::npos) {
        *why = "holds a comment";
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

// A line's text for section and key matching: no CR, no byte order mark (PPSSPP writes one before [General]).
std::string iniText(const Lines& l, size_t i) {
    std::string t = noCr(l.v[i]);
    if (i == 0 && t.compare(0, 3, "\xEF\xBB\xBF") == 0) t.erase(0, 3);
    return trim(t);
}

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
    auto key = [](const std::string& volume, const std::string& rel) {
        const size_t a = rel.find_first_not_of('/');
        if (a == std::string::npos) return lower(volume) + ":";
        return lower(volume) + ":" + lower(rel.substr(a, rel.find_last_not_of('/') - a + 1));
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
        const std::string t = iniText(l, i);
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
            const std::string t = iniText(l, i);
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
                if (idx > 100000) {   // as the count: no list Dolphin wrote
                    *why = "an ISOPath number is too high";
                    return Result::kSkip;
                }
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

Result mergeFlycast(std::string* text, const std::vector<std::string>& values, std::string* why) {
    std::string joined;
    for (const auto& v : values) {
        if (v.empty() || v.find(';') != std::string::npos || v.find('"') != std::string::npos) continue;
        joined += (joined.empty() ? "" : ";") + v;
    }
    if (joined.empty()) return Result::kUnchanged;
    Lines l = splitLines(*text);
    int config = -1, configs = 0;
    for (size_t i = 0; i < l.v.size(); i++) {
        const std::string t = iniText(l, i);
        if (!t.empty() && t[0] == '[' && strcasecmp(t.c_str(), "[config]") == 0) {
            configs++;
            config = (int)i;
        }
    }
    if (configs > 1) {
        *why = "more than one [config] section";
        return Result::kSkip;
    }
    const std::string line = "Dreamcast.ContentPath = " + joined;
    if (config < 0) {
        l.v.push_back(withEol(l, "[config]"));
        l.v.push_back(withEol(l, line));
        l.finalNewline = true;
        *text = joinLines(l);
        return Result::kMerged;
    }
    size_t end = l.v.size(), at = (size_t)-1, lastBody = (size_t)-1;
    std::string current;
    for (size_t i = (size_t)config + 1; i < l.v.size(); i++) {
        const std::string t = iniText(l, i);
        if (!t.empty() && t[0] == '[') { end = i; break; }
        if (!t.empty() && t[0] != '#' && t[0] != ';') lastBody = i;
        std::string v;
        if (keyValue(t, "Dreamcast.ContentPath", &v)) {
            at = i;   // the last one counts
            current = v;
        }
    }
    if (at != (size_t)-1) {
        if (current.size() >= 2 && current.front() == '"' && current.back() == '"') current = trim(current.substr(1, current.size() - 2));
        if (!current.empty()) return Result::kUnchanged;   // the player's folders, one or several
        l.v[at] = withEol(l, line);
    } else {
        const size_t pos = std::min(lastBody != (size_t)-1 ? lastBody + 1 : (size_t)config + 1, end);
        l.v.insert(l.v.begin() + (long)pos, withEol(l, line));
        if (pos == l.v.size() - 1) l.finalNewline = true;
    }
    *text = joinLines(l);
    return Result::kMerged;
}

namespace {

// One of the seam's folder names (StorageNames.h), without its trailing '/'.
std::string withoutSlash(const char* name) { return std::string(name, strlen(name) - 1); }

// The length of the name of internal shared storage that path is at or below, without its '/'; 0 for a
// path on none of them.
size_t internalLen(const std::string& path) {
    for (const char* name : nanoseam::storage::names().internalWithSelf) {
        const std::string dir = withoutSlash(name);
        if (path == dir || startsWith(path, name)) return dir.size();
    }
    return 0;
}

// A place as PPSSPP might spell it, compared: /storage spelling, no slash at the end, lower case.
std::string ppssppPlace(std::string p) {
    p = trim(p);
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    const nanoseam::storage::Names& n = nanoseam::storage::names();
    if (const size_t len = internalLen(p)) p = withoutSlash(n.internalStorage) + p.substr(len);
    else if (startsWith(p, n.volumesRaw)) p = n.volumes + p.substr(strlen(n.volumesRaw));
    return lower(p);
}

}  // namespace

Result mergePpssppAt(std::string* text, const std::vector<std::string>& values, const std::string& iniPath,
                     std::string* why) {
    if (values.empty()) return Result::kUnchanged;
    Lines l = splitLines(*text);
    int general = -1, generals = 0, pinned = -1, pinneds = 0;
    for (size_t i = 0; i < l.v.size(); i++) {
        const std::string t = iniText(l, i);
        if (t.empty() || t[0] != '[') continue;
        if (strcasecmp(t.c_str(), "[General]") == 0) { generals++; general = (int)i; }
        if (strcasecmp(t.c_str(), "[PinnedPaths]") == 0) { pinneds++; pinned = (int)i; }
    }
    if (generals > 1 || pinneds > 1) {
        *why = generals > 1 ? "more than one [General] section" : "more than one [PinnedPaths] section";
        return Result::kSkip;
    }
    // The end of a section (the next one's header) and its last line that is not blank or a comment.
    auto bounds = [&](int at, size_t* end, size_t* lastBody) {
        *end = l.v.size();
        *lastBody = (size_t)at;
        for (size_t i = (size_t)at + 1; i < l.v.size(); i++) {
            const std::string t = iniText(l, i);
            if (!t.empty() && t[0] == '[') { *end = i; break; }
            if (!t.empty() && t[0] != '#' && t[0] != ';') *lastBody = i;
        }
    };
    bool changed = false;
    // [General] CurrentDirectory: only from PPSSPP's own default places.
    if (general >= 0) {
        std::string stick;
        if (iniPath.size() > strlen(kPpssppIniRel) &&
            strcasecmp(iniPath.c_str() + iniPath.size() - strlen(kPpssppIniRel), kPpssppIniRel) == 0)
            stick = ppssppPlace(iniPath.substr(0, iniPath.size() - strlen(kPpssppIniRel)));
        std::set<std::string> defaults = {"", "/storage/emulated/0", "/storage/emulated/0/psp"};
        if (!stick.empty()) {
            defaults.insert(stick);
            defaults.insert(stick + "/psp");
        }
        size_t end, lastBody, at = (size_t)-1;
        bounds(general, &end, &lastBody);
        std::string current;
        for (size_t i = (size_t)general + 1; i < end; i++) {
            std::string v;
            if (keyValue(iniText(l, i), "CurrentDirectory", &v)) {
                at = i;   // the last one counts
                current = v;
            }
        }
        const std::string line = withEol(l, "CurrentDirectory = " + values[0]);
        if (defaults.count(ppssppPlace(current)) && ppssppPlace(current) != ppssppPlace(values[0])) {
            if (at != (size_t)-1) {
                l.v[at] = line;
            } else {
                l.v.insert(l.v.begin() + (long)(lastBody + 1), line);
                if (pinned > (int)lastBody) pinned++;
            }
            changed = true;
        }
    }
    // [PinnedPaths] Path<n>: the folders it does not list yet.
    std::set<std::string> keys;
    long maxIndex = -1;
    size_t end = l.v.size(), lastBody = 0, lastPath = (size_t)-1;
    if (pinned >= 0) {
        bounds(pinned, &end, &lastBody);
        for (size_t i = (size_t)pinned + 1; i < end; i++) {
            const std::string t = iniText(l, i);
            const size_t eq = t.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = trim(t.substr(0, eq));
            if (k.size() > 4 && strncasecmp(k.c_str(), "Path", 4) == 0 && k.find_first_not_of("0123456789", 4) == std::string::npos) {
                const long idx = strtol(k.c_str() + 4, nullptr, 10);
                if (idx > 100000) {
                    *why = "a pinned path's number is too high";
                    return Result::kSkip;
                }
                maxIndex = std::max(maxIndex, idx);
                lastPath = i;
                const std::string v = trim(t.substr(eq + 1));
                if (!v.empty()) keys.insert(sameFolderKey(v));
            }
        }
    }
    const std::vector<std::string> add = missingFrom(values, keys);
    if (!add.empty()) {
        std::vector<std::string> fresh;
        for (size_t i = 0; i < add.size(); i++)
            fresh.push_back(withEol(l, "Path" + std::to_string(maxIndex + 1 + (long)i) + " = " + add[i]));
        if (pinned < 0) {
            l.v.push_back(withEol(l, "[PinnedPaths]"));
            for (const auto& f : fresh) l.v.push_back(f);
            l.finalNewline = true;
        } else {
            const size_t at = std::min(lastPath != (size_t)-1 ? lastPath + 1 : lastBody + 1, end);
            l.v.insert(l.v.begin() + (long)at, fresh.begin(), fresh.end());
            if (at + fresh.size() == l.v.size()) l.finalNewline = true;
        }
        changed = true;
    }
    if (!changed) return Result::kUnchanged;
    *text = joinLines(l);
    return Result::kMerged;
}

Result mergePpsspp(std::string* text, const std::vector<std::string>& values, std::string* why) {
    return mergePpssppAt(text, values, std::string(), why);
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

// The <set> NAME of tree URIs gets the missing folders (made when the file has none).
Result mergeSet(std::string* text, const char* name, const std::vector<std::string>& values, std::string* why) {
    std::string t = *text;
    if (!prefsReady(&t, why)) return Result::kSkip;
    const Spot s = findElement(t, "set", name);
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
    return mergeSet(text, "folders", values, why);
}

Result mergeYaba2(std::string* text, const std::vector<std::string>& values, std::string* why) {
    static const char kKey[] = "pref_game_directory";
    std::string t = *text;
    if (!prefsReady(&t, why)) return Result::kSkip;
    const Spot s = findElement(t, "string", kKey);
    if (s.kind == Spot::kBad) {
        *why = std::string(kKey) + " is cut short";
        return Result::kSkip;
    }
    const std::string cur = s.kind == Spot::kValue ? xmlDecode(t.substr(s.valBegin, s.valEnd - s.valBegin)) : std::string();
    std::set<std::string> have;
    for (size_t a = 0; a <= cur.size();) {
        size_t b = cur.find(';', a);
        if (b == std::string::npos) b = cur.size();
        if (b > a) have.insert(sameFolderKey(cur.substr(a, b - a)));
        a = b + 1;
    }
    std::vector<std::string> listable;
    for (const auto& v : values)
        if (v.find(';') == std::string::npos && !trim(v).empty()) listable.push_back(v);
    const std::vector<std::string> add = missingFrom(listable, have);
    if (add.empty()) return Result::kUnchanged;
    // As the app's saveDirectoryList writes it: each folder followed by ';'. What is there stays as it is.
    std::string next = cur;
    if (!next.empty() && next.back() != ';') next += ';';
    for (const auto& a : add) next += a + ";";
    putString(&t, kKey, xmlEscape(next));
    *text = t;
    return Result::kMerged;
}

Result mergeVersionNote(std::string* text, int code, std::string* why) {
    std::string t = *text;
    if (!prefsReady(&t, why)) return Result::kSkip;
    // Android writes an int as <int name="NAME" value="N" />.
    const std::string open = "<int name=\"last_version_code\"";
    const size_t a = t.find(open);
    const std::string el = "<int name=\"last_version_code\" value=\"" + std::to_string(code) + "\" />";
    if (a == std::string::npos) {
        t.insert(t.rfind("</map>"), "    " + el + "\n");
    } else {
        const size_t end = t.find("/>", a);
        const size_t v = t.find("value=\"", a);
        if (end == std::string::npos || v == std::string::npos || v > end) {
            *why = "last_version_code is not as Android writes it";
            return Result::kSkip;
        }
        const size_t q = t.find('"', v + 7);
        if (q == std::string::npos || q > end) {
            *why = "last_version_code is not as Android writes it";
            return Result::kSkip;
        }
        const std::string n = t.substr(v + 7, q - v - 7);
        char* stop = nullptr;
        const long have = strtol(n.c_str(), &stop, 10);
        if (n.empty() || *stop) {
            *why = "last_version_code is not a number";
            return Result::kSkip;
        }
        if (have != 0) return Result::kUnchanged;   // the app's own note (or one Nano wrote) stays
        t.replace(a, end + 2 - a, el);
    }
    *text = t;
    return Result::kMerged;
}

// ---- Joey64's launcher settings: an androidx DataStore Preferences file (a protobuf) ----
//
// The file is repeated field 1, one per setting: a message with the key (field 1, a string) and the value
// (field 2). A value that is a set of strings is field 6 holding repeated field 1 strings (rom_folders, the
// folders Joey64 lists games from). Only that one setting is touched: every other entry is copied as it is.

namespace {

bool pbReadVarint(const std::string& s, size_t* pos, size_t end, uint64_t* v) {
    *v = 0;
    for (int shift = 0; *pos < end && shift < 64; shift += 7) {
        const unsigned char b = (unsigned char)s[(*pos)++];
        *v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

void pbPutVarint(std::string* out, uint64_t v) {
    while (v >= 0x80) {
        out->push_back((char)((v & 0x7f) | 0x80));
        v >>= 7;
    }
    out->push_back((char)v);
}

// One length-delimited field: its tag byte, its length and its bytes.
void pbPutField(std::string* out, char tag, const std::string& body) {
    out->push_back(tag);
    pbPutVarint(out, body.size());
    out->append(body);
}

// The next length-delimited field of [*pos, end) with the tag byte `tag`: its bytes in *body.
bool pbReadField(const std::string& s, size_t* pos, size_t end, char tag, std::string* body) {
    if (*pos >= end || s[*pos] != tag) return false;
    (*pos)++;
    uint64_t len;
    if (!pbReadVarint(s, pos, end, &len) || len > end - *pos) return false;
    body->assign(s, *pos, (size_t)len);
    *pos += (size_t)len;
    return true;
}

}  // namespace

Result mergeJoey64(std::string* text, const std::vector<std::string>& values, std::string* why) {
    const std::string setting = "rom_folders";
    const std::string& t = *text;
    std::string out;
    bool found = false, changed = false;
    for (size_t pos = 0; pos < t.size();) {
        const size_t entryStart = pos;
        std::string entry;
        if (!pbReadField(t, &pos, t.size(), 0x0a, &entry)) {
            *why = "not a DataStore settings file";
            return Result::kSkip;
        }
        size_t e = 0;
        std::string key, value;
        if (!pbReadField(entry, &e, entry.size(), 0x0a, &key) || !pbReadField(entry, &e, entry.size(), 0x12, &value) ||
            e != entry.size()) {
            *why = "a setting is not as Joey64 writes it";
            return Result::kSkip;
        }
        if (key != setting) {
            out.append(t, entryStart, pos - entryStart);   // copied byte for byte
            continue;
        }
        if (found) {
            *why = setting + " is there twice";
            return Result::kSkip;
        }
        found = true;
        size_t v = 0;
        std::string set;
        if (!pbReadField(value, &v, value.size(), 0x32, &set) || v != value.size()) {
            *why = setting + " is not a set of folders";
            return Result::kSkip;
        }
        std::set<std::string> keys;
        for (size_t i = 0; i < set.size();) {
            std::string one;
            if (!pbReadField(set, &i, set.size(), 0x0a, &one)) {
                *why = setting + " is not a set of folders";
                return Result::kSkip;
            }
            keys.insert(sameFolderKey(one));
        }
        const std::vector<std::string> add = missingFrom(values, keys);
        if (add.empty()) {
            out.append(t, entryStart, pos - entryStart);
            continue;
        }
        for (const auto& a : add) pbPutField(&set, 0x0a, a);
        std::string newValue, newEntry;
        pbPutField(&newValue, 0x32, set);
        pbPutField(&newEntry, 0x0a, key);
        pbPutField(&newEntry, 0x12, newValue);
        pbPutField(&out, 0x0a, newEntry);
        changed = true;
    }
    if (!found) {
        const std::vector<std::string> add = missingFrom(values, {});
        if (add.empty()) return Result::kUnchanged;
        std::string set, value, entry;
        for (const auto& a : add) pbPutField(&set, 0x0a, a);
        pbPutField(&value, 0x32, set);
        pbPutField(&entry, 0x0a, setting);
        pbPutField(&entry, 0x12, value);
        pbPutField(&out, 0x0a, entry);
        changed = true;
    }
    if (!changed) return Result::kUnchanged;
    *text = out;
    return Result::kMerged;
}

const std::vector<Writer>& writers() {
    static const std::vector<Writer> kWriters = {
        {"com.armsx2", true, false, true, mergeArmsx2, nullptr},
        {"org.dolphinemu.dolphinemu", true, true, true, mergeDolphin, nullptr},
        {kRetroarchPkg, false, true, false, mergeRetroarch, nullptr, true},
        {"org.azahar_emu.azahar", true, false, true, mergeAzahar, nullptr, true},
        {"me.magnum.melondualds", true, false, true, mergeWatermelon, nullptr},
        // romseed53-7: made when SeedlessDS has none (never opened, or its data cleared): it reads a missing file as an
        // empty library.
        {"com.seedlessds.app", true, false, true, mergeSeedless, nullptr, false, false, true},
        // CU-JOEY64-LINUX-5: on Linux (plain folders) the same setting takes absolute paths, with no grant.
        {"com.joeysretro.joey64", true, false, true, mergeJoey64, nullptr, false, false, false, false, 0, mergeJoey64},
        // Flycast's emu.cfg is in its home folder, which the device finds (fileOf); plain paths, no grant.
        {kFlycastPkg, false, true, false, mergeFlycast, nullptr, true},
        // PPSSPP's ppsspp.ini is on its memory stick (memstick_dir.txt), which the device finds (fileOf); plain
        // paths, no grant (Nano gives it all-files access).
        {kPpssppPkg, false, true, false, mergePpsspp, mergePpssppAt},
        // romseed53-3: M64Plus FZ has no folder setting. Its library (files/romInfoCache.cfg) is written by
        // NanoM64Library (Env::library) after the folders are granted: it opens each game by a document URI
        // under one of its grants.
        {"org.mupen64plusae.v3.fzurita", true, false, true, nullptr, nullptr, false, true},
        // romseed53-7: YabaSanshiro 2's game folders (pref_game_directory), plain paths: it has All files access and
        // reads its folders by path. Made when it has no settings file, with its version note first (its first
        // start would otherwise reset every setting).
        {"org.devmiyax.yabasanshioro2", false, false, false, mergeYaba2, nullptr, false, false, true,
         true, kYaba2VersionCode},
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

const Writer* writerFor(const std::string& pkg, const std::function<bool(const std::string&)>& plainFolders,
                        Writer* scratch) {
    const Writer* w = nullptr;
    for (const auto& x : writers())
        if (pkg == x.pkg) w = &x;
    if (!w || !w->mergePlain || !plainFolders || !plainFolders(pkg)) return w;
    *scratch = *w;
    scratch->needsGrant = false;   // the platform's own files: nothing to grant
    scratch->uri = false;          // absolute paths
    scratch->shared = true;        // edited in place, its owner and mode kept (as Flycast's emu.cfg on Linux)
    scratch->merge = w->mergePlain;
    scratch->mergeAt = nullptr;
    scratch->create = false;       // its first-run seed (or the emulator) makes it
    return scratch;
}

bool hasWriter(const std::string& pkg) {
    for (const auto& w : writers())
        if (pkg == w.pkg) return true;
    return false;
}

std::vector<std::string> seedersFor(const std::vector<std::string>& names, const std::string& player, bool retroarchCan) {
    // The systems each standalone emulator with a writer was made for (ES-DE's names and Nano's folder names).
    static const struct { const char* pkg; std::vector<const char*> systems; } kCanPlay[] = {
        {"com.armsx2", {"ps2"}},
        {"org.dolphinemu.dolphinemu", {"gc", "gamecube", "ngc", "wii", "triforce"}},
        {"org.azahar_emu.azahar", {"n3ds", "3ds"}},
        {"me.magnum.melondualds", {"nds"}},
        {"com.seedlessds.app", {"nds"}},
        {"com.joeysretro.joey64", {"n64"}},
        {kFlycastPkg, {"dreamcast", "dc", "naomi", "naomi2", "naomigd", "atomiswave"}},
        {kPpssppPkg, {"psp", "pspminis"}},
        {kM64Pkg, {"n64"}},   // romseed53-3: its library, not a folder setting
        {kYaba2Pkg, {"saturn", "saturnjp"}},   // romseed53-7
    };
    std::vector<std::string> out;
    auto addOnce = [&](const std::string& p) {
        if (hasWriter(p) && std::find(out.begin(), out.end(), p) == out.end()) out.push_back(p);
    };
    if (!player.empty()) addOnce(player);
    for (const auto& row : kCanPlay) {
        bool can = false;
        for (const auto& n : names)
            for (const char* sys : row.systems) can = can || lower(trim(n)) == sys;
        if (can) addOnce(row.pkg);
    }
    if (retroarchCan) addOnce(kRetroarchPkg);
    return out;
}

std::string volumeOf(const std::string& path) {
    if (internalLen(path)) return "primary";
    const nanoseam::storage::Names& n = nanoseam::storage::names();
    for (const char* pre : {n.volumes, n.volumesRaw}) {
        if (!startsWith(path, pre)) continue;
        const size_t start = strlen(pre);
        const size_t sl = path.find('/', start);
        const std::string v = path.substr(start, sl == std::string::npos ? std::string::npos : sl - start);
        return isVolumeId(v) ? v : std::string();
    }
    return std::string();
}

std::string makeDirFor(const std::string& romsRoot, const std::string& configuredRoot, const std::string& romDir,
                       const std::function<bool(const std::string& volume)>& mounted,
                       const std::set<std::string>& done, const std::vector<std::string>& aliases) {
    const std::string dir = (romsRoot.empty() ? std::string("/storage/emulated/0/ROMs") : romsRoot) + "/" + romDir;
    Folder f;
    if (!folderOf(dir, &f)) return std::string();
    const std::string want = volumeOf(configuredRoot);
    if (want.empty() || want != f.volume || !mounted(f.volume)) return std::string();
    if (done.count(sameFolderKey(folderUri(f)))) return std::string();
    // The system has a folder offered or made before, on any volume (a card that is out or not mounted
    // yet too): a done key whose last part is one of its folder names.
    for (const auto& k : done) {
        const size_t cut = k.find_last_of("/:");
        const std::string last = cut == std::string::npos ? k : k.substr(cut + 1);
        if (last.empty()) continue;
        for (const auto& a : aliases)
            if (lower(a) == last) return std::string();
    }
    return dir;
}

std::vector<Seed> plan(const std::string& romsRoot, const std::vector<SystemFolders>& systems,
                       const std::function<bool(const std::string& volume)>& mounted,
                       const std::function<bool(const std::string& path)>& exists,
                       const std::function<bool(const std::string& path)>& make) {
    std::vector<Seed> seeds;
    for (const auto& s : systems) {
        if (!hasWriter(s.pkg)) continue;
        Seed* seed = nullptr;
        for (auto& x : seeds)
            if (x.pkg == s.pkg) seed = &x;
        std::vector<std::string> dirs = s.dirs;
        // A fresh install has no folder for the system yet: the emulator is given the one Nano would scan
        // first, made now, so it is set up before the first game is copied in.
        if (make && !s.makeDir.empty()) {
            bool there = false;
            for (const auto& d : dirs) {
                Folder f;
                there = there || (folderOf(d, &f) && mounted(f.volume) && exists(d));
            }
            Folder f;
            if (!there && folderOf(s.makeDir, &f) && mounted(f.volume) && make(s.makeDir)) dirs.push_back(s.makeDir);
        }
        for (const auto& d : dirs) {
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
                    // (a system whose folder is the ROMs folder itself counts: never the folder above it)
                    if (f.volume == root.volume && startsWith(lower(f.rel) + "/", lower(root.rel) + "/")) {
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
            // ES-DE's ROM folder first (romseed53 review: a single setting takes the first folder, and an empty
            // internal default must not win over the card the games are on), then internal storage, then the
            // cards by volume.
            Folder root;
            const bool haveRoot = !romsRoot.empty() && folderOf(romsRoot, &root);
            auto inRoot = [&](const Folder& f) {
                return haveRoot && f.volume == root.volume && startsWith(lower(f.rel) + "/", lower(root.rel) + "/");
            };
            std::stable_sort(seed.folders.begin(), seed.folders.end(), [&](const Folder& a, const Folder& b) {
                const bool ar = inRoot(a), br = inRoot(b);
                if (ar != br) return ar;
                const bool ap = a.volume != "primary", bp = b.volume != "primary";
                return ap != bp ? !ap : (ap && a.volume < b.volume);
            });
        }
        out.push_back(seed);
    }
    return out;
}

namespace {

// romseed53-3: an emulator with no folder setting whose game library Nano writes (M64Plus FZ). Its folders are
// granted first (it opens each game by a document URI under one of its grants; a scan of its own drops the
// games no grant covers), then the library is written by env.library. Not while it runs.
Report seedLibrary(const Env& env, const Seed& seed) {
    Report r;
    r.pkg = seed.pkg;
    auto done = [&](Outcome o, const std::string& note) {
        r.outcome = o;
        r.note = note;
        return r;
    };
    if (!env.library) return done(Outcome::kSkipped, "no library writer");
    if (env.running(seed.pkg)) return done(Outcome::kLater, "running");
    const std::set<std::string> before = env.offered ? env.offered(seed.pkg) : std::set<std::string>();
    const std::set<std::string> given = env.grantedOf ? env.grantedOf(seed.pkg) : before;
    std::vector<std::string> keys;
    Seed able;   // the folders that can be given: a game in another would not open
    able.pkg = seed.pkg;
    for (const auto& f : seed.folders)
        if (grantVolume(f.volume)) able.folders.push_back(f);
    if (able.folders.empty()) return done(Outcome::kUnchanged, "on a drive whose folders are never given");
    for (const auto& f : able.folders) {
        const std::string k = sameFolderKey(folderUri(f));
        if (!given.count(k) && !env.grant(seed.pkg, f)) return done(Outcome::kLater, "a folder was not given");
        if (!before.count(k)) keys.push_back(k);
    }
    if (env.noteOffered && !keys.empty() && !env.noteOffered(seed.pkg, keys)) return done(Outcome::kLater, kNotRecorded);
    Report lib = env.library(able);
    lib.pkg = seed.pkg;
    return lib;
}

// romseed53-7: the writer's version note set (mergeVersionNote), made when it is not there. True when it holds a
// version now.
bool noteVersion(const Env& env, const Writer& w) {
    const std::string path = env.versionNoteOf ? env.versionNoteOf(w.pkg) : std::string();
    if (path.empty()) return false;   // no note on this platform: never write without it
    std::string text;
    bool made = false;
    if (!env.read(path, false, &text)) {
        if (!env.absent || !env.absent(path, false)) return false;
        text = kEmptyPrefs;
        made = true;
    }
    std::string out = text, why;
    const Result r = mergeVersionNote(&out, w.versionCode, &why);
    if (r == Result::kUnchanged) return true;
    if (r == Result::kSkip) return false;
    return env.write(path, false, made ? std::string() : text, out);
}

// Whether an app's settings hold no folder setting at all: the app is new (installed again, its data cleared),
// for one whose list was emptied keeps the setting, empty. Only the apps known to keep it so.
bool folderNeverSet(const std::string& pkg, const std::string& text) {
    static const struct { const char* pkg; const char* tag; const char* name; } kSettings[] = {
        {"com.armsx2", "string", "romsDirs"},
        {"com.armsx2", "string", "roms"},   // its older single folder
        {"org.azahar_emu.azahar", "string", "game_path"},
        {"me.magnum.melondualds", "set", "rom_search_dirs"},
        {"com.seedlessds.app", "set", "folders"},
        {kYaba2Pkg, "string", "pref_game_directory"},
    };
    if (pkg == "com.joeysretro.joey64") return text.find("rom_folders") == std::string::npos;
    if (pkg == "org.dolphinemu.dolphinemu") return lower(text).find("isopath") == std::string::npos;
    bool known = false;
    for (const auto& s : kSettings) {
        if (pkg != s.pkg) continue;
        known = true;
        if (findElement(text, s.tag, s.name).kind != Spot::kAbsent) return false;
    }
    return known;
}

// One settings file of an emulator seeded; rec names its record (the package, or "<pkg>@<file>").
Report seedFile(const Env& env, const Writer& w, const Seed& seed, const std::string& file, const std::string& rec) {
    Report r;
    r.pkg = seed.pkg;
    if (rec != seed.pkg) r.file = file;
    auto done = [&](Outcome o, const std::string& note) {
        r.outcome = o;
        r.note = note;
        return r;
    };
    if (file.empty()) return done(Outcome::kLater, kNoSettingsYet);
    std::string text;
    // romseed53-7: an app that reads a missing file as empty (SeedlessDS's library, YabaSanshiro 2's settings) gets
    // one from Nano, so its list is there the first time it opens (owner 2026-12-16: "seedless library is no
    // preseeded"). Only a file that is surely not there: one that cannot be read is waited for, as before.
    bool made = false;
    if (!env.read(file, w.shared, &text)) {
        if (!w.create || !env.absent || !env.absent(file, w.shared)) return done(Outcome::kLater, kNoSettingsYet);
        text = kEmptyPrefs;
        made = true;
    }
    if (text.size() > kMaxFileSize) return done(Outcome::kSkipped, "settings file too big");
    auto merge = [&](std::string* t, const std::vector<std::string>& v, std::string* why) {
        return w.mergeAt ? w.mergeAt(t, v, file, why) : w.merge(t, v, why);
    };
    // Whether a single setting names the folder, as written or with JSON's escaped slashes.
    // A whole value only (review53): a longer path or URI the value begins (ROMs/psp for ROMs) is another
    // folder. The value ends at the text's end or a separator; a trailing slash is the same folder.
    auto listedIn = [](const std::string& t, const std::string& v) {
        auto ends = [&](size_t at) {
            if (at < t.size() && t[at] == '/') at++;
            else if (at + 1 < t.size() && t[at] == '\\' && t[at + 1] == '/') at += 2;
            if (at >= t.size()) return true;
            const char c = t[at];
            return c == '"' || c == '\'' || c == ';' || c == ',' || c == '\n' || c == '\r' || c == '<'
                    || c == ']' || c == '|' || c == ' ' || c == '\t' || c == '&';
        };
        auto whole = [&](const std::string& x) {
            if (x.empty()) return false;
            for (size_t at = t.find(x); at != std::string::npos; at = t.find(x, at + 1))
                if (ends(at + x.size())) return true;
            return false;
        };
        std::string escaped;
        for (char c : v) {
            if (c == '/') escaped += '\\';
            escaped += c;
        }
        return whole(v) || whole(escaped);
    };
    // Whether the file lists the folder: for a list, its merge has nothing to add (in any spelling: a folder the
    // user picked before can be spelt in another case, and is granted again just the same).
    auto listed = [&](const std::string& v) {
        if (w.single) return listedIn(text, v);
        std::string t = text, ignore;
        return merge(&t, {v}, &ignore) == Result::kUnchanged;
    };
    // Folders Nano offered this emulator before are not offered again: one the user took out of the
    // emulator's list stays out. A file Nano makes is the app's first: its data was cleared (or it was reinstalled)
    // since any earlier offer, which went with it, so every folder is offered again (romseed53-7).
    std::set<std::string> before = made || !env.offered ? std::set<std::string>() : env.offered(rec);
    // What the emulator holds a grant for now (rec may be "<pkg>@<file>": the grant is the package's).
    const std::set<std::string> given = env.grantedOf ? env.grantedOf(seed.pkg) : before;
    // The same when the app (its first start, a first-run hook) made the file: no folder setting in it, and none of
    // the folders offered is still granted, where a grant is needed.
    if (folderNeverSet(seed.pkg, text) &&
        !(w.needsGrant && std::any_of(before.begin(), before.end(), [&](const std::string& k) { return given.count(k) > 0; })))
        before.clear();
    std::vector<std::string> values, keys;
    std::vector<Folder> fresh;
    std::vector<Folder> regrant;
    for (const auto& f : seed.folders) {
        if (w.needsGrant && !grantVolume(f.volume)) continue;   // its refusal would hold up the others for good
        const std::string v = w.uri ? folderUri(f) : folderPath(f);
        const std::string k = sameFolderKey(v);
        if (before.count(k)) {
            // romseed53: offered before and still listed, but not granted now (reinstalled or its data cleared,
            // its settings restored from the card): given again.
            if (w.needsGrant && !given.count(k) && listed(v)) regrant.push_back(f);
            continue;
        }
        values.push_back(v);
        keys.push_back(k);
        fresh.push_back(f);
    }
    for (const auto& f : regrant)
        if (!env.grant(seed.pkg, f)) return done(Outcome::kLater, "a folder was not given");
    if (values.empty()) return done(Outcome::kUnchanged, "offered before");
    std::string merged = text, why;
    const Result res = merge(&merged, values, &why);
    if (res == Result::kSkip) return done(Outcome::kSkipped, why);
    // A single setting takes one folder, and none while it holds a value: only the folders the file names
    // after the merge were offered (romseed53 review: Flycast's ContentPath set in build 52 kept a newly
    // eligible NAOMI folder from ever being offered). The rest are offered again at a later run.
    if (w.single) {
        const std::string& now = res == Result::kMerged ? merged : text;
        std::vector<std::string> v2, k2;
        std::vector<Folder> f2;
        for (size_t i = 0; i < values.size(); i++) {
            if (!listedIn(now, values[i])) continue;
            v2.push_back(values[i]);
            k2.push_back(keys[i]);
            f2.push_back(fresh[i]);
        }
        values.swap(v2);
        keys.swap(k2);
        fresh.swap(f2);
    }
    // False: the folders are in the file but not in Nano's record. The next run finds them listed and only
    // writes the record.
    auto remember = [&]() { return !env.noteOffered || keys.empty() || env.noteOffered(rec, keys); };
    if (res == Result::kUnchanged) {
        // Listed already, but never offered by this Nano: settings that came back from the card (a fresh
        // install, an adopted card) name the folders, whose grants were the old install's. Folders the
        // file names are given again (the same grant twice changes nothing); without the grant ARMSX2
        // and Dolphin list no games (review51).
        // The first refusal stops the round: each grant can wait seconds for the bridge.
        if (w.needsGrant) {
            for (size_t i = 0; i < fresh.size(); i++) {
                if (!listed(values[i]) || (env.grantedOf && given.count(keys[i]))) continue;   // granted already
                if (!env.grant(seed.pkg, fresh[i])) return done(Outcome::kLater, "a folder was not given");
            }
        }
        if (!remember()) return done(Outcome::kLater, kNotRecorded);
        return done(Outcome::kUnchanged, "");
    }
    // It writes its settings back from memory when it closes: not while it runs.
    if (env.running(seed.pkg)) return done(Outcome::kLater, "running");
    if (w.needsGrant) {
        for (const auto& f : fresh)
            if (!env.grant(seed.pkg, f)) return done(Outcome::kLater, "a folder was not given");
        if (env.running(seed.pkg)) return done(Outcome::kLater, "running");
    }
    // romseed53-7: the version note first (YabaSanshiro 2 resets every setting at a start with settings and no note).
    if (w.versionNote && !noteVersion(env, w)) return done(Outcome::kLater, "version note not written");
    // A file Nano makes has nothing to keep a copy of.
    if (!made && !env.backup(seed.pkg, file, text)) return done(Outcome::kLater, "no backup copy");
    if (!env.write(file, w.shared, made ? std::string() : text, merged)) return done(Outcome::kLater, "write failed");
    std::string again, ignore;
    const bool verified = env.read(file, w.shared, &again) && merge(&again, values, &ignore) == Result::kUnchanged;
    if (!remember()) return done(Outcome::kLater, kNotRecorded);
    return done(Outcome::kSeeded, verified ? std::to_string(values.size()) + " folder(s)" : "written, not verified");
}

}  // namespace

std::vector<Report> sync(const Env& env, const std::vector<Seed>& seeds) {
    std::vector<Report> reports;
    // The settings files first, the libraries (which read every new game) last.
    std::vector<const Seed*> order;
    for (int pass = 0; pass < 2; pass++)
        for (const auto& seed : seeds) {
            bool lib = false;
            for (const auto& x : writers())
                if (seed.pkg == x.pkg) lib = x.library;
            if (lib == (pass == 1)) order.push_back(&seed);
        }
    for (const Seed* sp : order) {
        const Seed& seed = *sp;
        Writer plain;
        const Writer* w = writerFor(seed.pkg, env.plainFolders, &plain);
        if (!w || seed.folders.empty()) continue;
        if (!env.installed(seed.pkg)) {
            Report r;
            r.pkg = seed.pkg;
            r.outcome = Outcome::kNotInstalled;
            reports.push_back(r);
            continue;
        }
        if (w->library) {
            reports.push_back(seedLibrary(env, seed));
            continue;
        }
        // The settings file is the platform's (Env::fileOf: the EmulatorPaths seam for a fixed
        // file, found for RetroArch/Flycast/PPSSPP), never a path in this table.
        const std::string file = env.fileOf ? env.fileOf(seed.pkg) : std::string();
        reports.push_back(seedFile(env, *w, seed, file, seed.pkg));
        // romseed53: RetroArch's launches can pass another config than its default one (its folder on the card):
        // each is seeded, with its own record.
        if (env.moreFilesOf) {
            std::vector<std::string> seen = {file};
            for (const auto& more : env.moreFilesOf(seed.pkg)) {
                if (more.empty() || std::find(seen.begin(), seen.end(), more) != seen.end()) continue;
                seen.push_back(more);
                reports.push_back(seedFile(env, *w, seed, more, seed.pkg + "@" + more));
            }
        }
    }
    return reports;
}

bool allSettled(const std::vector<Report>& reports) {
    for (const auto& r : reports)
        if (r.outcome == Outcome::kLater) return false;
    return true;
}

namespace {
bool onlyAwaitsSettings(const Report& r, const std::set<std::string>& players) {
    return r.outcome == Outcome::kLater && r.note == kNoSettingsYet && !players.count(r.pkg);
}
}  // namespace

bool allSettled(const std::vector<Report>& reports, const std::set<std::string>& players) {
    for (const auto& r : reports)
        if (r.outcome == Outcome::kLater && !onlyAwaitsSettings(r, players)) return false;
    return true;
}

std::set<std::string> awaitingSettings(const std::vector<Report>& reports, const std::set<std::string>& players) {
    std::set<std::string> out;
    for (const auto& r : reports)
        if (onlyAwaitsSettings(r, players)) out.insert(r.pkg);
    return out;
}

// ---- urigrants.xml ----

namespace {

// One <uri-grant>'s attributes that count.
struct UriGrant {
    std::string targetPkg, uri;
    long long targetUserId = 0, modeFlags = 0;
    bool haveUser = false, haveMode = false;
};

void takeGrant(const UriGrant& g, const std::string& pkg, std::set<std::string>* keys) {
    if (g.targetPkg == pkg && !g.uri.empty() && g.haveMode && (g.modeFlags & 1) && (!g.haveUser || g.targetUserId == 0))
        keys->insert(sameFolderKey(g.uri));
}

// Android's binary XML (BinaryXmlSerializer / FastDataOutput): "ABX\0", then tokens: a byte, its low four bits
// the command, its high four the value's type; names are interned strings (a u16 index, or 0xFFFF and a new
// string); strings a u16 length and modified UTF-8; numbers big-endian.
bool abxGrants(const std::string& b, const std::string& pkg, std::set<std::string>* keys) {
    size_t at = 4;
    std::vector<std::string> pool;
    auto u16 = [&](unsigned* v) {
        if (at + 2 > b.size()) return false;
        *v = ((unsigned)(unsigned char)b[at] << 8) | (unsigned char)b[at + 1];
        at += 2;
        return true;
    };
    auto utf = [&](std::string* out) {
        unsigned n;
        if (!u16(&n) || at + n > b.size()) return false;
        *out = b.substr(at, n);
        at += n;
        return true;
    };
    auto interned = [&](std::string* out) {
        unsigned i;
        if (!u16(&i)) return false;
        if (i == 0xFFFF) {
            if (!utf(out)) return false;
            pool.push_back(*out);
            return true;
        }
        if (i >= pool.size()) return false;
        *out = pool[i];
        return true;
    };
    auto number = [&](size_t n, long long* out) {
        if (at + n > b.size()) return false;
        unsigned long long v = 0;
        for (size_t i = 0; i < n; i++) v = (v << 8) | (unsigned char)b[at + i];
        at += n;
        *out = n == 4 ? (long long)(int32_t)(uint32_t)v : (long long)v;
        return true;
    };
    // A value of a type: its text for the strings, its number for the integers.
    auto value = [&](int type, std::string* text, long long* num, bool* isNum) {
        *isNum = false;
        unsigned n;
        switch (type) {
            case 1: case 12: case 13: return true;                          // null, true, false
            case 2: return utf(text);
            case 3: return interned(text);
            case 4: case 5: return u16(&n) && (at += n) <= b.size();     // bytes
            case 6: case 7: *isNum = true; return number(4, num);           // int
            case 8: case 9: *isNum = true; return number(8, num);           // long
            case 10: return number(4, num);                                 // float
            case 11: return number(8, num);                                 // double
            default: return false;
        }
    };
    bool inGrant = false;
    UriGrant g;
    while (at < b.size()) {
        const int token = (unsigned char)b[at++];
        const int cmd = token & 0x0f, type = token >> 4;
        if (cmd == 2 || cmd == 3) {   // a start or end tag: its name
            std::string name;
            if (!interned(&name)) return false;
            if (inGrant) takeGrant(g, pkg, keys);
            inGrant = cmd == 2 && name == "uri-grant";
            g = UriGrant();
        } else if (cmd == 15) {       // an attribute: its name, then its value
            std::string name, text;
            long long num = 0;
            bool isNum;
            if (!interned(&name) || !value(type, &text, &num, &isNum)) return false;
            if (!inGrant) continue;
            if (name == "targetPkg") g.targetPkg = text;
            else if (name == "uri") g.uri = text;
            else if (name == "targetUserId" && isNum) { g.targetUserId = num; g.haveUser = true; }
            else if (name == "userHandle" && isNum) { g.targetUserId = num; g.haveUser = true; }
            else if (name == "modeFlags" && isNum) { g.modeFlags = num; g.haveMode = true; }
        } else if (cmd <= 10) {       // document, text, comment and the like: a value of its type
            std::string text;
            long long num;
            bool isNum;
            if (!value(type, &text, &num, &isNum)) return false;
        } else {
            return false;
        }
    }
    if (inGrant) takeGrant(g, pkg, keys);
    return true;
}

// The text form (persist.sys.binary_xml off): <uri-grant name="value" ... />.
bool textGrants(const std::string& t, const std::string& pkg, std::set<std::string>* keys) {
    if (t.find("<uri-grants") == std::string::npos) return false;
    for (size_t at = t.find("<uri-grant "); at != std::string::npos; at = t.find("<uri-grant ", at + 1)) {
        const size_t end = t.find('>', at);
        if (end == std::string::npos) return false;
        const std::string el = t.substr(at, end - at);
        UriGrant g;
        auto attr = [&](const char* name, std::string* out) {
            const std::string pre = std::string(" ") + name + "=\"";
            const size_t a = el.find(pre);
            if (a == std::string::npos) return false;
            const size_t q = el.find('"', a + pre.size());
            if (q == std::string::npos) return false;
            *out = xmlDecode(el.substr(a + pre.size(), q - a - pre.size()));
            return true;
        };
        std::string v;
        attr("targetPkg", &g.targetPkg);
        attr("uri", &g.uri);
        if (attr("targetUserId", &v) || attr("userHandle", &v)) { g.targetUserId = strtoll(v.c_str(), nullptr, 10); g.haveUser = true; }
        if (attr("modeFlags", &v)) { g.modeFlags = strtoll(v.c_str(), nullptr, 10); g.haveMode = true; }
        takeGrant(g, pkg, keys);
    }
    return true;
}

}  // namespace

bool persistedGrants(const std::string& file, const std::string& pkg, std::set<std::string>* keys) {
    keys->clear();
    if (file.empty()) return true;
    if (file.size() >= 4 && file.compare(0, 4, std::string("ABX\0", 4)) == 0) {
        if (abxGrants(file, pkg, keys)) return true;
        keys->clear();
        return false;
    }
    if (textGrants(file, pkg, keys)) return true;
    keys->clear();
    return false;
}

}  // namespace nanoromseed
}  // namespace android
