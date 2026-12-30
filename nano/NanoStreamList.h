// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// The list behind Internet Radio and behind IPTV (NanoMenuRadio.cpp, NanoMenuIptv.cpp): an .m3u playlist
// from the Internet (the radio's may be a .pls), kept on the device and fetched again once a day. What the
// two share: which address is asked, how the playlist is read and grouped, and when a new one takes the
// saved one's place: only when it has something to play, so a Wi-Fi login page or an error page never costs
// the player their stations. And where the player's own address is kept when it is too long for its setting.
// The code is Rust: rust/crates/nano-core/src/stream_list.rs. Host-tested (test/unit/NanoStreamList_test.cpp).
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
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "NanoAtomicFile.h"
#include "NanoFfiCall.h"
#include "NanoHttpAddress.h"

namespace android {
namespace streamlist {

constexpr int64_t kMaxAgeSec = 24 * 60 * 60;              // a list this old is fetched again

struct Entry { std::string name, url, group; };           // a station, a channel
struct Bucket { std::string name; std::vector<int> entries; };   // part of a group: places in List::entries
struct Group { std::string title; std::vector<Bucket> buckets; int total = 0; };
struct List { std::vector<Entry> entries; std::vector<Group> groups; };
template <class W>
void wire(W& w, Entry& e) { w(e.name, e.url, e.group); }
template <class W>
void wire(W& w, Bucket& b) { w(b.name, b.entries); }
template <class W>
void wire(W& w, Group& g) { w(g.title, g.buckets, g.total); }
template <class W>
void wire(W& w, List& l) { w(l.entries, l.groups); }

struct Rules {
    bool bareUrls;          // an address without a name counts too, named by its host
    const char* noGroup;    // the group of the entries that name none
    size_t maxEntries;
    size_t flatMax;         // a group up to this size is one list ...
    size_t chunk;           // ... a larger one is cut into parts of this many
    bool (*skip)(const std::string& url);   // links this device cannot play (may be null)
};
template <class W>
void wire(W& w, Rules& r) {                 // to Rust only; skip goes as a Skip
    std::string noGroup = r.noGroup;
    w(r.bareUrls, noGroup, r.maxEntries, r.flatMax, r.chunk);
}

// The saved list, the name a new one arrives under, and the address the saved one came from.
struct Files { std::string list, tmp, marker; };
template <class W>
void wire(W& w, Files& f) { w(f.list, f.tmp, f.marker); }

// The three beside each other: "<base><ext>", that with ".tmp", and "<base>.url".
inline Files filesAt(const std::string& base, const std::string& ext) {
    return {base + ext, base + ext + ".tmp", base + ".url"};
}

inline std::string trimmed(const std::string& s) { return nanoffi::call<std::string>(nano_ffi_streams_trimmed, s); }

// TEXT in at most LIMIT bytes: a longer one's beginning, and "...".
inline std::string shortened(const std::string& text, size_t limit) {
    return nanoffi::call<std::string>(nano_ffi_streams_shortened, text, limit);
}

// The address to ask: the player's own from the settings, else STANDARD. One typed without "http://" gets
// it, "HTTP://" is as good, and a blank or a quote in it is escaped. Anything else is asked as typed (and
// refused), never quietly replaced.
inline std::string address(const std::string& typed, const char* standard) {
    return nanoffi::call<std::string>(nano_ffi_streams_address, typed, standard);
}

// Whether URL is on SITE ("twitch.tv") or a part of it ("www.twitch.tv"): its server, in any capitals, not
// the rest of the address, where a player's own relay has the page it plays
// ("http://192.168.1.5:8088/https://www.youtube.com/...").
inline bool onSite(const std::string& url, const std::string& site) {
    return nanoffi::call<bool>(nano_ffi_streams_on_site, url, site);
}

// A page of YouTube or Twitch, which is no stream the video player can open.
inline bool videoPage(const std::string& url) { return nanoffi::call<bool>(nano_ffi_streams_is_video_page, url); }

// Whether a list saved at MTIME is due. One from the future (the clock was wrong then, or is now) is:
// its age would say "fresh" until the clock gets there.
inline bool due(time_t mtime, time_t now) {
    return nanoffi::call<bool>(nano_ffi_streams_is_due, (int64_t)mtime, (int64_t)now);
}

inline std::string attribute(const std::string& line, const std::string& name) {
    return nanoffi::call<std::string>(nano_ffi_streams_attribute, line, name);
}

// The name on an #EXTINF line: what follows the first comma after the last attribute (key="value"), so
// both a value and the name may have commas, and the name may have quotes. Without the blanks and the
// "- " some lists put before it, and without quotes around the whole.
inline std::string nameOf(const std::string& line) {
    return nanoffi::call<std::string>(nano_ffi_streams_name_of, line);
}

// The first N characters (UTF-8) of a name, the first one a capital; "#" for no name.
inline std::string lead(const std::string& name, size_t n) {
    return nanoffi::call<std::string>(nano_ffi_streams_lead, name, n);
}

// How Rust knows which links are left out: it knows videoPage() itself, and asks for any other rule (question 4).
enum class Skip { None = 0, VideoPages = 1, Ask = 2 };
inline Skip skipOf(const Rules& rules) {
    return !rules.skip ? Skip::None : rules.skip == videoPage ? Skip::VideoPages : Skip::Ask;
}
inline nanoffi::Ask askedBy(const Rules& rules) {
    return [skip = rules.skip](uint32_t, nanoffi::In& in, nanoffi::Out& out) { out(skip(in.take<std::string>())); };
}

// The entries of an .m3u or, with bareUrls and only where that has none, of a .pls. A group's are sorted by
// their names, and a large group is cut into parts, each named by its first and last one's first letters.
inline List parse(const std::string& text, const Rules& rules) {
    const nanoffi::Host host(askedBy(rules));
    return nanoffi::call<List>(nano_ffi_streams_parse, host, text, rules, skipOf(rules));
}

// The list in the file at PATH. False when there is none, or nothing to play in it.
inline bool readList(const std::string& path, const Rules& rules, List* out) {
    const nanoffi::Host host(askedBy(rules));
    auto list = nanoffi::call<std::optional<List>>(nano_ffi_streams_read_list, host, path, rules, skipOf(rules));
    *out = list ? std::move(*list) : List();
    return list.has_value();
}

// The address the saved list came from.
inline std::string readMarker(const std::string& path) {
    return nanoffi::call<std::string>(nano_ffi_streams_read_marker, path);
}

// ---- The player's own address ----
//
// Its setting is a property, which holds 91 bytes, and a provider's address with a login is often longer. A
// longer one is the one line of a file that only Nano reads, and the setting holds that file's path. Any
// other value is the address itself, as every value stored before this was.

constexpr size_t kPropertyBytes = 91;   // PROPERTY_VALUE_MAX less its NUL
constexpr size_t kMaxAddress = 2000;    // the Http seam takes less than 4000, the keyboard 4096

struct AddressSetting { const char* key; const char* file; };
inline constexpr AddressSetting kIptvAddress = {"persist.gammaos.nano.iptv.url", "/data/system/nano_iptv.address"};
inline constexpr AddressSetting kRadioAddress = {"persist.gammaos.nano.radio.url", "/data/system/nano_radio.address"};

// The address setting stored under KEY, or null for any other setting.
inline const AddressSetting* addressSetting(const std::string& key) {
    if (key == kIptvAddress.key) return &kIptvAddress;
    if (key == kRadioAddress.key) return &kRadioAddress;
    return nullptr;
}

// The longest text the setting KEY takes.
inline size_t textLimit(const std::string& key) { return addressSetting(key) ? kMaxAddress : kPropertyBytes; }

// The address a stored VALUE stands for. Empty when it names the file and that is gone or cut short.
inline std::string addressOf(const AddressSetting& s, const std::string& value) {
    return nanoffi::call<std::string>(nano_ffi_streams_address_of, s.file, value);
}

// The address to ask for a stored VALUE: address()'s rules. Without its file the player's address is lost;
// the value itself, which is no address, is then asked and refused, so that the player is told and does
// not get the standard list without a word.
inline std::string addressToAsk(const AddressSetting& s, const std::string& value, const char* standard) {
    return nanoffi::call<std::string>(nano_ffi_streams_address_to_ask, s.file, value, standard);
}

// Saves the address the player typed (empty: the standard list). OLD is the stored value, STORE(value) puts
// one in the setting and is false when it could not. The file is written before the setting names it, and
// goes once the setting no longer does: it holds a login. False: the address in use stays as it is.
template <class Store>
bool saveAddress(const AddressSetting& s, const std::string& old, const std::string& typed, Store store) {
    const nanoffi::Host host([&store](uint32_t, nanoffi::In& in, nanoffi::Out& out) {
        const std::string value = in.take<std::string>();
        out((bool)store(value));
    });
    return nanoffi::call<bool>(nano_ffi_streams_save_address, host, s.file, old, typed);
}

// An address on its settings row: a long one's beginning, so the row is never longer than it could be before.
inline std::string rowText(const std::string& address) {
    return nanoffi::call<std::string>(nano_ffi_streams_row_text, address);
}

struct Result {
    bool changed = false;     // the address is another one than the saved list came from
    bool shown = false;       // there is a list on the screen
    bool refreshed = false;   // a new list came
    bool failed = false;      // one was asked for and did not come ...
    bool answered = false;    // ... though something answered, or the address itself is no good
};
template <class W>
void wire(W& w, Result& r) { w(r.changed, r.shown, r.refreshed, r.failed, r.answered); }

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
    const nanoffi::Host host([&](uint32_t which, nanoffi::In& in, nanoffi::Out& out) {
        if (which == 1) {
            const auto [from, file] = in.take<std::pair<std::string, std::string>>();
            bool answered = false;
            const bool came = fetch(from, file, &answered);
            out(came, answered);
        } else if (which == 2) {
            auto [from, list] = in.take<std::pair<std::string, List>>();
            show(list);
            *on = from;
        } else if (which == 3) {
            out((bool)quit());
        } else {
            out(rules.skip(in.take<std::string>()));
        }
    });
    return nanoffi::call<Result>(nano_ffi_streams_refresh, host, f, rules, skipOf(rules), url, (int64_t)now, *on);
}

// Where a row of an open menu points now: a new list may have come since the menu was made. GROUP is -1
// when its group is gone. A part is the one at its old place when that has its name (cut() can give
// several one name), else the first with its name, else again the one at its old place.
struct Place { int group = -1, bucket = -1; };
inline Place placeOf(const std::vector<Group>& groups, const std::string& title, const std::string& part, int was) {
    // The names are enough, without the channels.
    std::vector<std::pair<std::string, std::vector<std::string>>> named;
    for (const Group& g : groups) {
        named.emplace_back(g.title, std::vector<std::string>());
        for (const Bucket& b : g.buckets) named.back().second.push_back(b.name);
    }
    const auto [group, bucket] = nanoffi::call<std::pair<int, int>>(nano_ffi_streams_place_of, named, title, part, was);
    return {group, bucket};
}

}  // namespace streamlist
}  // namespace android
