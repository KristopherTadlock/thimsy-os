// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// The list behind Internet Radio and behind IPTV (NanoMenuRadio.cpp, NanoMenuIptv.cpp): an .m3u playlist
// from the Internet, kept on the device and fetched again once a day. What the two share: which address is
// asked, how the playlist is read and grouped, and when a new one takes the saved one's place: only when it
// has something to play, so a Wi-Fi login page or an error page never costs the player their stations.
// Header only and plain C++, for the unit tests (test/unit/NanoStreamList_test.cpp).
#pragma once

#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace android {
namespace streamlist {

constexpr int64_t kMaxAgeSec = 24 * 60 * 60;              // a list this old is fetched again
constexpr int64_t kMaxFileBytes = 64LL * 1024 * 1024;     // a bigger file is not read

struct Entry { std::string name, url, group; };           // a station, a channel
struct Bucket { std::string name; std::vector<int> entries; };   // part of a group: places in List::entries
struct Group { std::string title; std::vector<Bucket> buckets; int total = 0; };
struct List { std::vector<Entry> entries; std::vector<Group> groups; };

struct Rules {
    bool bareUrls;          // an address without a name counts too, named by its host
    const char* noGroup;    // the group of the entries that name none
    size_t maxEntries;
    size_t flatMax;         // a group up to this size is one list ...
    size_t chunk;           // ... a larger one is cut into parts of this many
    bool (*skip)(const std::string& url);   // links this device cannot play (may be null)
};

// The saved list, the name a new one arrives under, and the address the saved one came from.
struct Files { std::string list, tmp, marker; };

inline std::string trimmed(const std::string& s) {
    const char* blank = " \t\r\n";
    const size_t a = s.find_first_not_of(blank);
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(blank) - a + 1);
}

// The address to ask: the player's own from the settings, else STANDARD. One typed without "http://" gets
// it, and "HTTP://" is as good. Anything else is asked as typed (and refused), never quietly replaced.
inline std::string address(const std::string& typed, const char* standard) {
    std::string u = trimmed(typed);
    if (u.empty()) return standard;
    const size_t scheme = u.find("://");
    if (scheme == std::string::npos || u.find_first_of("/?#.") < scheme) return "http://" + u;
    for (size_t i = 0; i < scheme; i++) u[i] = (char)tolower((unsigned char)u[i]);
    return u;
}

// Whether URL is on SITE ("twitch.tv") or a part of it ("www.twitch.tv"): its server, in any capitals, not
// the rest of the address, where a player's own relay has the page it plays
// ("http://192.168.1.5:8088/https://www.youtube.com/...").
inline bool onSite(const std::string& url, const std::string& site) {
    const size_t scheme = url.find("://");
    if (scheme == std::string::npos) return false;
    const size_t from = scheme + 3, to = std::min(url.find_first_of("/?#", from), url.size());
    std::string host = url.substr(from, to - from);
    const size_t login = host.rfind('@');
    if (login != std::string::npos) host.erase(0, login + 1);
    host.erase(std::min(host.find(':'), host.size()));
    for (char& c : host) c = (char)tolower((unsigned char)c);
    if (host.size() < site.size() || host.compare(host.size() - site.size(), site.size(), site) != 0) return false;
    return host.size() == site.size() || host[host.size() - site.size() - 1] == '.';
}

// A page of YouTube or Twitch, which is no stream the video player can open.
inline bool videoPage(const std::string& url) {
    return onSite(url, "youtube.com") || onSite(url, "youtu.be") || onSite(url, "twitch.tv");
}

// Whether a list saved at MTIME is due. One from the future (the clock was wrong then, or is now) is:
// its age would say "fresh" until the clock gets there.
inline bool due(time_t mtime, time_t now) {
    const int64_t age = (int64_t)now - (int64_t)mtime;
    return age < 0 || age >= kMaxAgeSec;
}

inline bool lessNoCase(const std::string& a, const std::string& b) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; i++) {
        const int ca = tolower((unsigned char)a[i]), cb = tolower((unsigned char)b[i]);
        if (ca != cb) return ca < cb;
    }
    return a.size() < b.size();
}

inline std::string attribute(const std::string& line, const std::string& name) {
    const std::string key = name + "=\"";
    const size_t p = line.find(key);
    if (p == std::string::npos) return std::string();
    const size_t s = p + key.size(), e = line.find('"', s);
    return e == std::string::npos ? std::string() : line.substr(s, e - s);
}

// The name on an #EXTINF line: what follows the first comma after the last attribute (key="value"), so
// both a value and the name may have commas, and the name may have quotes. Without the blanks and the
// "- " some lists put before it, and without quotes around the whole.
inline std::string nameOf(const std::string& line) {
    size_t from = 0;
    for (;;) {
        const size_t q = line.find("=\"", from);
        const size_t e = q == std::string::npos ? q : line.find('"', q + 2);
        if (e == std::string::npos) break;
        from = e + 1;
    }
    const size_t comma = line.find(',', from);
    if (comma == std::string::npos) return std::string();
    std::string s = trimmed(line.substr(comma + 1));
    while (s.compare(0, 2, "- ") == 0) s = trimmed(s.substr(2));
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    return s;
}

// The first N characters (UTF-8) of a name, the first one a capital; "#" for no name.
inline std::string lead(const std::string& name, size_t n) {
    if (name.empty()) return "#";
    size_t end = 0;
    for (size_t i = 0; i < n && end < name.size(); i++) {
        const unsigned char c = (unsigned char)name[end];
        end += c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    }
    std::string s = name.substr(0, end);
    while (s.size() > 1 && s.back() == ' ') s.pop_back();
    if ((unsigned char)s[0] < 0x80) s[0] = (char)toupper((unsigned char)s[0]);
    return s;
}

// The parts of a large group's sorted entries, each named by its first and last one's first letter.
// Neighbours that would be named the same ("R", "R", "R": most stations are called "Radio ...") get as
// many letters as tell them apart.
inline std::vector<Bucket> cut(const std::vector<Entry>& entries, const std::vector<int>& sorted, size_t chunk) {
    std::vector<Bucket> out;
    for (size_t i = 0; i < sorted.size(); i += chunk) {
        Bucket b;
        b.entries.assign(sorted.begin() + (std::ptrdiff_t)i,
                         sorted.begin() + (std::ptrdiff_t)std::min(sorted.size(), i + chunk));
        out.push_back(std::move(b));
    }
    const auto label = [&entries](const Bucket& b, size_t letters) {
        const std::string first = lead(entries[(size_t)b.entries.front()].name, letters);
        const std::string last = lead(entries[(size_t)b.entries.back()].name, letters);
        return first == last ? first : first + " - " + last;
    };
    for (Bucket& b : out) b.name = label(b, 1);
    for (size_t k = 0, end; k < out.size(); k = end) {
        end = k + 1;
        while (end < out.size() && out[end].name == out[k].name) end++;
        bool apart = end == k + 1;
        for (size_t letters = 2; !apart && letters <= 24; letters++) {
            apart = true;
            for (size_t i = k; i < end; i++) {
                out[i].name = label(out[i], letters);
                if (i > k && out[i].name == out[i - 1].name) apart = false;
            }
        }
    }
    return out;
}

inline List parse(const std::string& text, const Rules& rules) {
    List out;
    std::map<std::string, std::vector<int>> byGroup;
    std::string name, group;
    bool named = false;   // an #EXTINF line waits for its address
    size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;   // a list saved by a Windows editor
    while (pos < text.size() && out.entries.size() < rules.maxEntries) {
        const size_t eol = std::min(text.find('\n', pos), text.size());
        std::string line = trimmed(text.substr(pos, eol - pos));
        pos = eol + 1;
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (line.compare(0, 8, "#EXTINF:") == 0) {
                name = nameOf(line);
                group = trimmed(attribute(line, "group-title"));   // "News " is no second "News"
                named = true;
            }
            continue;
        }
        Entry e;
        if (named) {
            e.name = name;
            e.group = group;
        }
        const bool known = named;
        named = false;   // the line after an #EXTINF is its own, also one that cannot be played
        if (line.compare(0, 7, "http://") != 0 && line.compare(0, 8, "https://") != 0) continue;
        if (rules.skip && rules.skip(line)) continue;
        if (!rules.bareUrls && (!known || e.name.empty())) continue;
        if (e.name.empty()) {
            const size_t host = line.find("://") + 3;
            e.name = line.substr(host, line.find('/', host) - host);
            if (e.name.empty()) e.name = line;
        }
        if (e.group.empty()) e.group = rules.noGroup;
        e.url = std::move(line);
        byGroup[e.group].push_back((int)out.entries.size());
        out.entries.push_back(std::move(e));
    }
    for (auto& g : byGroup) {
        std::vector<int>& in = g.second;
        std::sort(in.begin(), in.end(), [&out](int x, int y) {
            return lessNoCase(out.entries[(size_t)x].name, out.entries[(size_t)y].name);
        });
        Group made;
        made.title = g.first;
        made.total = (int)in.size();
        if (in.size() <= rules.flatMax) {
            made.buckets.resize(1);
            made.buckets[0].entries = std::move(in);
        } else {
            made.buckets = cut(out.entries, in, rules.chunk);
        }
        out.groups.push_back(std::move(made));
    }
    std::sort(out.groups.begin(), out.groups.end(),
              [](const Group& a, const Group& b) { return lessNoCase(a.title, b.title); });
    return out;
}

// The list in the file at PATH. False when there is none, or nothing to play in it.
inline bool readList(const std::string& path, const Rules& rules, List* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    std::string text;
    if (fstat(fd, &st) == 0 && st.st_size > 0 && (int64_t)st.st_size <= kMaxFileBytes) {
        text.resize((size_t)st.st_size);
        const ssize_t n = read(fd, &text[0], text.size());
        text.resize(n > 0 ? (size_t)n : 0);
    }
    close(fd);
    *out = parse(text, rules);
    return !out->entries.empty();
}

inline std::string readMarker(const std::string& path) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return std::string();
    char buf[4096];
    const ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    const std::string s(buf, n > 0 ? (size_t)n : 0);
    const size_t e = s.find_last_not_of(" \t\r\n");
    return e == std::string::npos ? std::string() : s.substr(0, e + 1);
}

// A provider's address holds the player's name and password, and so do the addresses in its list: both
// files are for Nano alone.
constexpr mode_t kPrivate = 0600;

// One that could not be written only means another download.
inline void writeMarker(const std::string& path, const std::string& url) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, kPrivate);
    if (fd < 0) return;
    (void)!write(fd, url.c_str(), url.size());
    close(fd);
}

struct Result {
    bool changed = false;     // the address is another one than the saved list came from
    bool shown = false;       // there is a list on the screen
    bool refreshed = false;   // a new list came
    bool failed = false;      // one was asked for and did not come ...
    bool answered = false;    // ... though something answered, or the address itself is no good
};

// A look at the list, on a worker thread. ON: the address of the list that is on the screen already, empty
// for none; it is kept up to date.
//   fetch(url, file, &answered)   downloads; true: a file is there
//   show(list)                    puts a list on the screen, and may take it
//   quit()                        the menu is going: nothing of it may be used any more
// The saved list is shown first (the network can be slow, or away), then a new one is fetched if it is due,
// or came from another address, or has nothing to play in it. The home and the menu over a game are two
// programs with one saved list: one that still shows the list of an address the player has changed since
// takes the saved one.
template <class Fetch, class Show, class Quit>
Result refresh(const Files& f, const Rules& rules, const std::string& url, time_t now, std::string* on,
               Fetch fetch, Show show, Quit quit) {
    Result r;
    const bool current = *on == url;
    r.shown = !on->empty();
    for (const std::string* file : {&f.list, &f.marker}) (void)!chmod(file->c_str(), kPrivate);   // 0644 before
    const std::string saved = readMarker(f.marker);
    r.changed = saved != url;
    struct stat st;
    bool ask = r.changed || stat(f.list.c_str(), &st) != 0 || due(st.st_mtime, now);
    List list;
    const auto put = [&](const std::string& from) {
        if (quit()) return;
        show(list);
        *on = from;
        r.shown = true;
    };
    if (!r.changed && !current) {
        if (readList(f.list, rules, &list)) put(url);
        else ask = true;
    }
    if (!ask || quit()) return r;

    const bool came = fetch(url, f.tmp, &r.answered);
    if (came && !quit() && readList(f.tmp, rules, &list)) {
        (void)!chmod(f.tmp.c_str(), kPrivate);
        if (rename(f.tmp.c_str(), f.list.c_str()) == 0) {
            (void)!chown(f.list.c_str(), 0, 0);
            writeMarker(f.marker, url);   // the address asked, not the setting's now: it may have changed since
        } else {
            unlink(f.tmp.c_str());
        }
        r.refreshed = true;
        put(url);
        return r;
    }
    unlink(f.tmp.c_str());   // the saved list stays
    r.failed = true;
    r.answered = r.answered || came;
    if (!r.shown && r.changed && readList(f.list, rules, &list)) put(saved);
    return r;
}

// Where a row of an open menu points now: a new list may have come since the menu was made. GROUP is -1
// when its group is gone. A part is the one at its old place when that has its name (cut() can give
// several one name), else the first with its name, else again the one at its old place.
struct Place { int group = -1, bucket = -1; };
inline Place placeOf(const std::vector<Group>& groups, const std::string& title, const std::string& part, int was) {
    Place p;
    for (size_t g = 0; g < groups.size() && p.group < 0; g++) {
        if (groups[g].title == title) p.group = (int)g;
    }
    if (p.group < 0) return p;
    const std::vector<Bucket>& in = groups[(size_t)p.group].buckets;
    if (was >= 0 && was < (int)in.size() && in[(size_t)was].name == part) p.bucket = was;
    for (size_t k = 0; k < in.size() && p.bucket < 0; k++) {
        if (in[k].name == part) p.bucket = (int)k;
    }
    if (p.bucket < 0) p.bucket = std::max(0, std::min(was, (int)in.size() - 1));
    return p;
}

}  // namespace streamlist
}  // namespace android
