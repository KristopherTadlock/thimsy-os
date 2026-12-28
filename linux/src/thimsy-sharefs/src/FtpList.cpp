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

#include "FtpList.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include <algorithm>

namespace thimsysharefs {

namespace {

struct Token {
    size_t start;
    size_t end;
};

// The first max whitespace-separated tokens' positions.
std::vector<Token> tokens(const std::string& line, size_t max) {
    std::vector<Token> out;
    size_t i = 0;
    while (i < line.size() && out.size() < max) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) i++;
        if (i >= line.size()) break;
        size_t j = i;
        while (j < line.size() && line[j] != ' ' && line[j] != '\t') j++;
        out.push_back(Token{i, j});
        i = j;
    }
    return out;
}

std::string text(const std::string& line, const Token& t) {
    return line.substr(t.start, t.end - t.start);
}

// The blanks s starts with.
size_t blanks(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
    return i;
}

// What follows token t: the name, which may hold spaces (one separator is dropped; a name that
// starts with a space keeps the rest).
std::string rest(const std::string& line, const Token& t) {
    return t.end < line.size() ? line.substr(t.end + 1) : std::string();
}

bool allDigits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (!isdigit(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

bool toU64(const std::string& s, uint64_t* out) {
    if (!allDigits(s)) return false;
    errno = 0;
    const unsigned long long v = strtoull(s.c_str(), nullptr, 10);
    if (errno != 0) return false;
    *out = static_cast<uint64_t>(v);
    return true;
}

std::string stripCr(const std::string& line) {
    std::string l = line;
    while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
    return l;
}

bool goodName(const std::string& name) {
    return !name.empty() && name != "." && name != ".." && name.find('/') == std::string::npos;
}

// MLSD's modify fact: YYYYMMDDHHMMSS, perhaps with fractions.
time_t mlsdTime(const std::string& v) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    if (v.size() < 14 || sscanf(v.c_str(), "%4d%2d%2d%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) != 6) return 0;
    return utcTime(y, mo - 1, d, h, mi, s);
}

bool parseDos(const std::string& line, Entry* out) {
    // 01-15-26  03:45PM       <DIR>          Folder
    // 2026-01-15  15:45             1234 file.txt (some servers)
    const std::vector<Token> t = tokens(line, 3);
    if (t.size() < 3) return false;
    int a = 0, b = 0, c = 0, h = 0, mi = 0;
    char ampm[3] = {};
    const std::string date = text(line, t[0]);
    const std::string time = text(line, t[1]);
    if (sscanf(date.c_str(), "%d-%d-%d", &a, &b, &c) != 3) return false;
    const int n = sscanf(time.c_str(), "%d:%d%2s", &h, &mi, ampm);
    if (n < 2) return false;
    if (n == 3) {
        const bool pm = strcasecmp(ampm, "PM") == 0;
        if (!pm && strcasecmp(ampm, "AM") != 0) return false;
        if (h == 12) h = 0;
        if (pm) h += 12;
    }
    int year = c;
    int month = a;
    int day = b;
    if (a > 31) {   // ISO order
        year = a;
        month = b;
        day = c;
    }
    if (year < 70) {
        year += 2000;
    } else if (year < 100) {
        year += 1900;
    }
    const std::string kind = text(line, t[2]);
    Entry e;
    if (strcasecmp(kind.c_str(), "<DIR>") == 0) {
        e.dir = true;
    } else if (!toU64(kind, &e.size)) {
        return false;
    }
    e.name = rest(line, t[2]);
    e.name.erase(0, blanks(e.name));   // the DOS layout pads "<DIR>" and the size
    if (!goodName(e.name)) return false;
    e.mtime = utcTime(year, month - 1, day, h, mi, 0);
    *out = e;
    return true;
}

// *padding is lowered to the blanks the name starts with, when the line has a date and a name.
bool parseUnix(const std::string& line, time_t now, size_t* padding, Entry* out) {
    const std::vector<Token> t = tokens(line, 9);
    if (t.size() < 6) return false;
    const std::string perms = text(line, t[0]);
    if (perms.size() < 10) return false;
    const char type = perms[0];
    if (type != '-' && type != 'd' && type != 'l') return false;   // devices, sockets, pipes: left out
    // The date is three tokens: a month, a day, and a time (this year) or a year. Owner and group
    // come before the size in most layouts, only one of them in some.
    for (size_t k = 3; k + 2 < t.size(); k++) {
        const std::string month = text(line, t[k]);
        const std::string day = text(line, t[k + 1]);
        const std::string when = text(line, t[k + 2]);
        const int mon = monthIndex(month.c_str());
        if (mon < 0 || !allDigits(day)) continue;
        int year = 0, h = 0, mi = 0;
        bool thisYear = false;
        if (sscanf(when.c_str(), "%d:%d", &h, &mi) == 2 && when.find(':') != std::string::npos) {
            thisYear = true;
        } else if (allDigits(when) && when.size() == 4) {
            year = atoi(when.c_str());
        } else {
            continue;
        }
        Entry e;
        if (!toU64(text(line, t[k - 1]), &e.size)) continue;
        e.dir = type == 'd';
        if (e.dir) e.size = 0;
        e.name = rest(line, t[k + 2]);
        if (blanks(e.name) < e.name.size()) *padding = std::min(*padding, blanks(e.name));
        if (type == 'l') {
            const size_t arrow = e.name.find(" -> ");
            if (arrow != std::string::npos) e.name.erase(arrow);
            e.size = 0;
            e.link = true;
        }
        if (!goodName(e.name)) return false;
        const int d = atoi(day.c_str());
        if (thisYear) {
            struct tm nowTm;
            gmtime_r(&now, &nowTm);
            year = nowTm.tm_year + 1900;
            e.mtime = utcTime(year, mon, d, h, mi, 0);
            if (e.mtime > now + 86400) e.mtime = utcTime(year - 1, mon, d, h, mi, 0);
        } else {
            e.mtime = utcTime(year, mon, d, 0, 0, 0);
        }
        *out = e;
        return true;
    }
    return false;
}

}  // namespace

bool parseMlsdLine(const std::string& raw, Entry* out) {
    const std::string line = stripCr(raw);
    const size_t sp = line.find(' ');
    if (sp == std::string::npos) return false;
    const std::string facts = line.substr(0, sp);
    Entry e;
    e.name = line.substr(sp + 1);
    if (!goodName(e.name)) return false;
    std::string type;
    size_t i = 0;
    while (i < facts.size()) {
        size_t j = facts.find(';', i);
        if (j == std::string::npos) j = facts.size();
        const std::string fact = facts.substr(i, j - i);
        i = j + 1;
        const size_t eq = fact.find('=');
        if (eq == std::string::npos) continue;
        std::string key = fact.substr(0, eq);
        for (char& c : key) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        std::string value = fact.substr(eq + 1);
        if (key == "type") {
            for (char& c : value) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
            type = value;
        } else if (key == "size" || key == "sizd") {
            toU64(value, &e.size);
        } else if (key == "modify") {
            e.mtime = mlsdTime(value);
        }
    }
    if (type == "dir") {
        e.dir = true;
        e.size = 0;
    } else if (type.compare(0, 13, "os.unix=slink") == 0 || type.compare(0, 15, "os.unix=symlink") == 0) {
        e.link = true;   // "OS.unix=slink:/target" or "OS.unix=symlink"
        e.size = 0;      // the length of its target's name, not of a file
    } else if (type != "file") {
        return false;   // cdir, pdir, a device, or a type this client does not know
    }
    *out = e;
    return true;
}

// One LIST line. A Unix date without a year is this year's, or last year's when that would put it
// more than a day after now. A link is as MLSD's. padding: parseUnix's.
static bool parseListLine(const std::string& raw, time_t now, size_t* padding, Entry* out) {
    const std::string line = stripCr(raw);
    if (line.empty() || line.compare(0, 6, "total ") == 0) return false;
    if (isdigit(static_cast<unsigned char>(line[0]))) return parseDos(line, out);
    return parseUnix(line, now, padding, out);
}

std::vector<Entry> parseListing(const std::string& listing, bool mlsd, time_t now, size_t* seen) {
    std::vector<Entry> out;
    size_t padding = seen != nullptr ? *seen : std::string::npos;
    size_t pos = 0;
    while (pos < listing.size()) {
        size_t eol = listing.find('\n', pos);
        if (eol == std::string::npos) eol = listing.size();
        const std::string line = listing.substr(pos, eol - pos);
        pos = eol + 1;
        Entry e;
        const bool ok = mlsd ? parseMlsdLine(line, &e) : parseListLine(line, now, &padding, &e);
        if (ok) out.push_back(e);
    }
    if (seen != nullptr) *seen = padding;
    // Blanks before every name are the server's padding, not the names': left in, no file of such a
    // share would open. A name with more of them than the rest keeps what it has over them.
    if (padding == 0 || padding == std::string::npos) return out;
    for (Entry& e : out) e.name.erase(0, std::min(padding, blanks(e.name)));
    out.erase(std::remove_if(out.begin(), out.end(), [](const Entry& e) { return !goodName(e.name); }), out.end());
    return out;
}

bool hasReply(const std::string& replies, int code) {
    const std::string start = std::to_string(code) + " ";
    return replies.compare(0, start.size(), start) == 0 || replies.find("\n" + start) != std::string::npos;
}

}  // namespace thimsysharefs
