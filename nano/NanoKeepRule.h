// SPDX-License-Identifier: Apache-2.0 OR MIT
// Copyright (C) 2026 The Thimsy OS Project
//
// Keep Running in Background's rule (parity item 19; docs/linux/DECISIONS.md KEEPRUN-1,
// CU-GROUP-PARITY-B-1): which packages are on its list, which are never kept whatever the list says, and
// what a launch means for the apps parked behind the home. Nano's launch guard, package lists and Linux
// launcher, thimsy-padd's Back hold and thimsy-session's park read this one copy, so it is Apache-2.0 OR
// MIT (decision I5).
//
// A per-app package list is a comma-separated value in <base>, continued in <base>_1, <base>_2, ... so
// a long list fits the ~91-character value cap (NanoPkgList.h writes them). Header only and plain C++:
// the store is read through GET (std::string(const std::string& key)), at a launch or an event, never
// per frame.
#pragma once

#include <string>
#include <vector>

namespace android {
namespace keeprule {

// Keep Running in Background's list, written by an app's options.
constexpr const char kBackgroundPkgsKey[] = "persist.gammaos.nano.background_pkgs";

// Continuations read at most (a few hundred packages), so a store that answers every key ends too.
constexpr int kMaxParts = 64;

// The list's packages in order, trimmed, empty items left out. The first empty continuation ends it; an
// empty base does not (its continuations are read, as Nano always has).
template <typename Get>
std::vector<std::string> listRead(const Get& get, const std::string& base) {
    std::vector<std::string> out;
    for (int part = 0; part <= kMaxParts; part++) {
        const std::string value = get(part == 0 ? base : base + "_" + std::to_string(part));
        if (part > 0 && value.empty()) break;
        for (size_t start = 0; start <= value.size();) {
            size_t end = value.find(',', start);
            if (end == std::string::npos) end = value.size();
            const std::string item = value.substr(start, end - start);
            const size_t first = item.find_first_not_of(" \t");
            if (first != std::string::npos)
                out.push_back(item.substr(first, item.find_last_not_of(" \t") - first + 1));
            start = end + 1;
        }
    }
    return out;
}

// Whether PKG is on the list by its whole name (an empty PKG never is).
template <typename Get>
bool listHas(const Get& get, const std::string& base, const std::string& pkg) {
    if (pkg.empty()) return false;
    for (const std::string& p : listRead(get, base))
        if (p == pkg) return true;
    return false;
}

// RetroArch and the DS player (DraStic) are never kept running behind the home: they quit and save on
// ESC. Their package names contain "retroarch" or "drastic", in any case.
inline bool neverKept(const std::string& pkg) {
    std::string low;
    for (char c : pkg) low += (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    return low.find("retroarch") != std::string::npos || low.find("drastic") != std::string::npos;
}

// What a launch means for the parked apps, ENTRIES being all of them, oldest first (the newest match
// wins; anything with n, package, rom and closing). Resume: the same package with the same content, or
// none asked (Applications): it comes back as it was. Replace: the same package with other content, or any
// page for a browser (the user may have browsed away from the one it started on): no Linux program takes a
// new game or page while it runs, so the parked one is closed by its ladder (it saves; the browser keeps
// its tabs), then the new launch starts. Launch: this package is not parked, or its parked copy is closing,
// whose end the launch waits for (parkedCloses); another package's stays parked.
//
// The session decides by it at each launch, on its own list (CU-GROUP-PARITY-B-2). Nano asks it on the
// session's copy of the list, only to have a copy it would replace closed before the new game's settings
// are written (CU-SEEDLESS-LINUX-9).
enum class ParkedUse { Launch, Resume, Replace };
struct ParkedChoice {
    ParkedUse use = ParkedUse::Launch;
    int n = 0;   // the parked launch's number (Resume, Replace)
};
template <typename Entries>
ParkedChoice parkedChoice(const Entries& entries, const std::string& package, const std::string& rom,
                          const std::string& url = std::string()) {
    ParkedChoice c;
    if (package.empty()) return c;
    for (const auto& e : entries) {
        if (e.closing || e.package != package) continue;
        c.n = e.n;
        c.use = url.empty() && (rom.empty() || rom == e.rom) ? ParkedUse::Resume : ParkedUse::Replace;
    }
    return c;
}

// Whether a parked copy of the package is closing: until it has ended its program may still write its
// files, so no other copy starts and nothing is written for one.
template <typename Entries>
bool parkedCloses(const Entries& entries, const std::string& package) {
    if (package.empty()) return false;
    for (const auto& e : entries)
        if (e.closing && e.package == package) return true;
    return false;
}

}  // namespace keeprule
}  // namespace android
