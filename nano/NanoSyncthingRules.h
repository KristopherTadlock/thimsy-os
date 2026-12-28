// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// What the Syncthing screens and their client decide without the daemon or the menu: a new folder's
// path and ID, whether a typed device ID can be one, what is sent when one thing changed, which row
// stays highlighted when a list is built again.
// Header only and plain C++, for the unit tests.
#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstddef>
#include <random>
#include <string>
#include <vector>

#include "NanoJson.h"

namespace android {
namespace nanost {

// One part of a request's address. Folder IDs are chosen by the other devices: a space, a "&" or a
// line break in one would otherwise change the request, which carries the API key.
inline std::string urlPart(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (char c : s) {
        const unsigned char u = (unsigned char)c;
        const bool plain = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') ||
                           u == '-' || u == '_' || u == '.' || u == '~';
        if (plain) { out += c; continue; }
        out += '%';
        out += hex[u >> 4];
        out += hex[u & 15];
    }
    return out;
}

// text with {1} and {2} replaced by a and b. Names from other devices are put in as they are, a "{2}"
// in one included.
inline std::string fillIn(const std::string& text, const std::string& a, const std::string& b) {
    std::string out;
    for (size_t i = 0; i < text.size(); i++) {
        if (text.compare(i, 3, "{1}") == 0) { out += a; i += 2; }
        else if (text.compare(i, 3, "{2}") == 0) { out += b; i += 2; }
        else out += text[i];
    }
    return out;
}

// Whether the web interface's address lets other devices in ("0.0.0.0:8384", ":8384", an address of
// the network). Only this device's own names keep them out.
inline bool openToNetwork(const std::string& address) {
    if (address.empty()) return false;   // not known
    std::string host = address.substr(0, address.rfind(':'));
    if (host.size() > 1 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
    return host.rfind("127.", 0) != 0 && host != "localhost" && host != "::1";
}

// The port of the web interface's address; the daemon's own, 8384, when it names none.
inline int guiPort(const std::string& address) {
    const size_t colon = address.rfind(':');
    const std::string digits = colon == std::string::npos ? std::string() : address.substr(colon + 1);
    int port = 0;
    if (digits.size() <= 5) {
        for (char c : digits) {
            if (c < '0' || c > '9') return 8384;
            port = port * 10 + (c - '0');
        }
    }
    return port >= 1 && port <= 65535 ? port : 8384;
}

// The device's address for the web interface's row, from /proc/net/fib_trie's text: the first that is
// not loopback, "" when there is none. The table is in the addresses' order, so Linux's USB Debugging
// link (thimsy-session's UsbGadget.h kDebugAddress) comes before a 192.168 network: only the computer
// on the cable can open that one, and it is named only when there is no other.
inline std::string deviceIp(const std::string& fibTrie) {
    static const char kDebugLink[] = "10.73.0.1";
    std::string prev;
    bool debugLink = false;
    for (size_t at = 0; at < fibTrie.size();) {
        size_t end = fibTrie.find('\n', at);
        if (end == std::string::npos) end = fibTrie.size();
        const std::string line = fibTrie.substr(at, end - at);
        at = end + 1;
        if (line.find("/32 host LOCAL") != std::string::npos) {
            std::string ip = prev.substr(0, prev.find_last_not_of(' ') + 1);
            ip = ip.substr(ip.find_last_of(' ') + 1);
            if (ip == kDebugLink) debugLink = true;
            else if (!ip.empty() && ip.rfind("127.", 0) != 0) return ip;
        }
        prev = line;
    }
    return debugLink ? kDebugLink : "";
}

// How the client reaches the daemon, from its config.xml. The web interface can move it to another
// port, which is followed. Set to HTTPS, or to one address of the network, it does not answer plain
// HTTP on 127.0.0.1, and the client goes nowhere else: its key would go along.
struct GuiAccess {
    std::string apiKey;      // "" when the file has none (yet)
    int port = 8384;
    bool reachable = true;
};

// Only the <gui> block counts: a device has an <address> as well.
inline GuiAccess guiAccess(const std::string& configXml) {
    GuiAccess out;
    size_t at = configXml.find("<gui>");
    if (at == std::string::npos) at = configXml.find("<gui ");
    const size_t open = at == std::string::npos ? at : configXml.find('>', at);
    const size_t end = open == std::string::npos ? open : configXml.find("</gui>", open);
    if (end == std::string::npos) return out;
    const std::string tag = configXml.substr(at, open - at);
    const std::string block = configXml.substr(open + 1, end - open - 1);
    const auto text = [&block](const std::string& name) {
        const std::string start = "<" + name + ">";
        const size_t a = block.find(start);
        const size_t b = a == std::string::npos ? a : block.find("</" + name + ">", a);
        return b == std::string::npos ? std::string() : block.substr(a + start.size(), b - a - start.size());
    };
    out.apiKey = text("apikey");
    const std::string address = text("address");
    const std::string host = address.substr(0, address.rfind(':'));
    out.port = guiPort(address);
    out.reachable = tag.find(" tls=\"true\"") == std::string::npos &&
                    (host.empty() || host == "0.0.0.0" || host == "[::]" || host == "127.0.0.1" || host == "localhost");
    return out;
}

// Where a new folder goes: base, or "base 2", "base 3" and so on when another folder has it, so two
// offers of the same name don't mix their files. Case doesn't count: cards and Android's storage
// don't tell "Saves" from "saves".
inline std::string freePath(const std::string& base, const std::vector<std::string>& used) {
    auto lower = [](std::string s) {
        for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        return s;
    };
    auto taken = [&](const std::string& path) {
        for (const std::string& u : used) if (lower(u) == lower(path)) return true;
        return false;
    };
    std::string path = base;
    for (int n = 2; taken(path); n++) path = base + " " + std::to_string(n);
    return path;
}

// A new folder's ID, in the web interface's form: xxxxx-xxxxx. Two devices join their folders by it, so
// two folders with the same one would mix their files.
inline std::string newFolderId() {
    static const char alphabet[] = "abcdefghijkmnpqrstuvwxyz23456789";
    std::random_device rnd;
    std::string id;
    for (int i = 0; i < 11; i++) id += i == 5 ? '-' : alphabet[rnd() % 32];
    return id;
}

// The device ID the user typed, with or without dashes, in its usual form (8 groups of 7). False when it
// is none. The last of every 14 characters checks the 13 before it (Luhn's rule, in base 32), so one
// wrong character is told here: the daemon would refuse it only after the whole screen was filled in.
inline bool normaliseDeviceId(const std::string& in, std::string& out) {
    std::string s;
    for (char c : in) {
        if (c == '-' || c == ' ' || c == '\n' || c == '\r') continue;
        s += c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    if (s.size() != 56) return false;
    int sum = 0;
    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];
        const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
        if (v < 0) return false;
        const size_t at = i % 14;
        if (at == 13) {
            if ((sum + v) % 32 != 0) return false;
            sum = 0;
        } else {
            const int add = at % 2 == 0 ? v : 2 * v;
            sum += add / 32 + add % 32;
        }
    }
    out.clear();
    for (size_t i = 0; i < s.size(); i += 7) {
        if (i > 0) out += '-';
        out += s.substr(i, 7);
    }
    return true;
}

// What to change in the daemon's defaults for a new folder, so that the folders it accepts by itself
// (Auto Accept Folders) go into root, Nano's own Syncthing folder. Its factory path is "~", its home,
// which the player cannot reach. now: the path it has; usable: whether that is a place for folders at
// all, so one chosen in the web interface stays. No permission bits, as in every folder made here:
// cards have none. An empty object when there is nothing to change.
inline njson::Value newFolderDefaults(const std::string& now, bool usable, const std::string& root) {
    njson::Value change = njson::Value::makeObject();
    if (root.empty() || now == root || usable) return change;
    change.set("path") = njson::Value::makeString(root);
    change.set("ignorePerms") = njson::Value::makeBool(true);
    return change;
}

// The daemon makes a folder it accepts by itself for its own user only (0700), which hides it from the
// games and apps it is for: it gets the bits of the folders beside it. One that others may enter
// already is left as it is. Whether it was changed.
inline bool openAcceptedFolder(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || (st.st_mode & 077) != 0) return false;
    return chmod(path.c_str(), (st.st_mode & 07777) | 0775) == 0;
}

// A folder's "devices" with one device added or taken out. The others keep all the daemon stores for
// them (an untrusted device's encryption password, who introduced it).
inline njson::Value withDevice(const njson::Value* devices, const std::string& id, bool on) {
    njson::Value out = njson::Value::makeArray();
    bool there = false;
    if (devices != nullptr && devices->isArray()) {
        for (const njson::Value& d : devices->arr) {
            const bool same = d.getString("deviceID") == id;
            if (!same || (on && !there)) out.arr.push_back(d);
            there = there || same;
        }
    }
    if (on && !there) {
        njson::Value d = njson::Value::makeObject();
        d.set("deviceID") = njson::Value::makeString(id);
        out.arr.push_back(d);
    }
    return out;
}

// The one setting of a versioning type that the menu shows, by the daemon's name ("" for none).
inline std::string versioningKey(const std::string& type) {
    if (type == "trashcan") return "cleanoutDays";
    if (type == "simple") return "keep";
    if (type == "staggered") return "maxAge";
    return std::string();
}

// A folder's "versioning" with the type and that setting changed ("" is the daemon's default). The
// rest of what is stored stays (where the old copies are kept, how often they are cleaned out).
inline njson::Value withVersioning(const njson::Value* stored, const std::string& type, const std::string& param) {
    njson::Value out = stored != nullptr && stored->isObject() ? *stored : njson::Value::makeObject();
    const bool same = out.getString("type") == type;
    const std::string key = versioningKey(type);
    njson::Value params = njson::Value::makeObject();
    const njson::Value* old = out.find("params");
    if (same && old != nullptr && old->isObject()) params = *old;
    // Sent empty when it was cleared: a setting left out may be kept as it was.
    if (!key.empty() && (same || !param.empty())) params.set(key) = njson::Value::makeString(param);
    out.set("type") = njson::Value::makeString(type);
    out.set("params") = params;
    return out;
}

// The free space the daemon leaves on its own drive ("minHomeDiskFree"), as text: "1%", "0.5%", or an
// amount, which only the web interface sets: "5 GB". "1%", the daemon's default, when there is none.
inline std::string freeSpaceText(const njson::Value* stored) {
    if (stored == nullptr || !stored->isObject()) return "1%";
    const njson::Value* value = stored->find("value");
    const std::string unit = stored->getString("unit");
    char number[32];
    snprintf(number, sizeof(number), "%.10g", value != nullptr ? value->asNumber() : 0.0);
    return number + (unit == "%" ? unit : " " + (unit.empty() ? "B" : unit));
}

// The number of a percentage, to type over; "" for an amount.
inline std::string freeSpacePercent(const std::string& text) {
    return !text.empty() && text.back() == '%' ? text.substr(0, text.size() - 1) : std::string();
}

// What to send when `typed` was entered over the free space shown as `was`: an empty object when it was
// left as it was or is no percentage, so 5 GB never becomes 5%, typed or only confirmed. The decimals may
// follow a comma, and the % may be typed too.
inline njson::Value freeSpaceChange(const std::string& was, const std::string& typed) {
    njson::Value change = njson::Value::makeObject();
    std::string number = typed;
    std::replace(number.begin(), number.end(), ',', '.');
    while (!number.empty() && number.back() == ' ') number.pop_back();
    if (!number.empty() && number.back() == '%') number.pop_back();
    while (!number.empty() && number.back() == ' ') number.pop_back();
    if (number.empty() || number == freeSpacePercent(was)) return change;
    if (number.find_first_not_of("0123456789.") != std::string::npos) return change;
    char* end = nullptr;
    const double percent = strtod(number.c_str(), &end);
    if (*end != '\0') return change;   // "." or "1.2.3"
    change.set("value") = njson::Value::makeNumber(std::min(percent, 100.0));
    change.set("unit") = njson::Value::makeString("%");
    return change;
}

// One edit of an ignore list that may have changed since it was shown: `was` at row `at` becomes `now`
// ("" removes it); an empty `was` adds `now` at the end. False when `was` is not in the list any more.
inline bool editIgnores(std::vector<std::string>& lines, int at, const std::string& was, const std::string& now) {
    if (was.empty()) {
        if (!now.empty()) lines.push_back(now);
        return true;
    }
    size_t i = at >= 0 ? (size_t)at : lines.size();
    if (i >= lines.size() || lines[i] != was) i = (size_t)(std::find(lines.begin(), lines.end(), was) - lines.begin());
    if (i >= lines.size()) return false;
    if (now.empty()) lines.erase(lines.begin() + (std::ptrdiff_t)i);
    else lines[i] = now;
    return true;
}

// The row to highlight in a list built again: the one that was, wherever it is now, else the nearest
// one above it that is still there. So a row that goes never moves the highlight onto the next action
// (Rescan Now to Override Changes). SAME(a, b): whether two rows are the same one.
template <typename Rows, typename Same>
int keepRow(const Rows& before, int was, const Rows& now, Same same) {
    for (int i = std::min(was, (int)before.size() - 1); i >= 0; i--) {
        const auto& row = before[(size_t)i];
        if (i < (int)now.size() && same(row, now[(size_t)i])) return i;
        for (size_t k = 0; k < now.size(); k++) if (same(row, now[k])) return (int)k;
    }
    return 0;
}

}  // namespace nanost
}  // namespace android
