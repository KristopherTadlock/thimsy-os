// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The per-app package lists Nano's option menus keep in the config store (Keep Running in
// Background's persist.gammaos.nano.background_pkgs, Dual-Stack Display's, the pinned apps), read
// by the MIT programs as data (decision I5: no Nano code). Their documented form (nano/NanoPkgList.h,
// nano-144's DualStackPropertyUtils.java): a comma-separated value in <base>, continued in <base>_1,
// <base>_2, ... so a long list fits the ~91-character value cap; the first empty continuation ends
// it. Header only; every call reads the store through `get`, so it is never asked per frame.
//
// Keep Running (parity item 19) also never keeps RetroArch or the DS player, whatever the list says
// (Android's nanoKeepAppAlive; the shared code's isGame test): neverKept says which packages those are.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace thimsy {

// Keep Running in Background's list (nano/NanoMenuPS3Menu.cpp kBackgroundProp).
constexpr const char kBackgroundPkgsKey[] = "persist.gammaos.nano.background_pkgs";
// Continuations read at most (a list of a few hundred packages); a store that answers every key
// cannot loop.
constexpr int kPkgListMaxParts = 64;

using PkgListGet = std::function<std::string(const std::string& key)>;

// The list's packages in order, each trimmed of spaces; empty items are skipped.
inline std::vector<std::string> pkgListRead(const PkgListGet& get, const std::string& base) {
    std::vector<std::string> out;
    for (int part = 0; part <= kPkgListMaxParts; ++part) {
        const std::string value = get(part == 0 ? base : base + "_" + std::to_string(part));
        if (value.empty()) break;   // an empty base is an empty list
        size_t start = 0;
        while (start <= value.size()) {
            size_t comma = value.find(',', start);
            if (comma == std::string::npos) comma = value.size();
            size_t a = start, b = comma;
            while (a < b && (value[a] == ' ' || value[a] == '\t')) ++a;
            while (b > a && (value[b - 1] == ' ' || value[b - 1] == '\t')) --b;
            if (b > a) out.push_back(value.substr(a, b - a));
            start = comma + 1;
        }
    }
    return out;
}

// Whether pkg is in the list (an empty pkg never is).
inline bool pkgListHas(const PkgListGet& get, const std::string& base, const std::string& pkg) {
    if (pkg.empty()) return false;
    for (const std::string& p : pkgListRead(get, base)) {
        if (p == pkg) return true;
    }
    return false;
}

// RetroArch and the DS player (DraStic) are never kept running behind the home: their package names
// contain "retroarch" or "drastic", any case.
inline bool neverKept(const std::string& pkg) {
    std::string low;
    for (char c : pkg) low += (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    return low.find("retroarch") != std::string::npos || low.find("drastic") != std::string::npos;
}

}  // namespace thimsy
