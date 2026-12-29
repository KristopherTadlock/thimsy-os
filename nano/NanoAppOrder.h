// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// The Applications lists of the ES-DE home, which has no Pinned Apps list of its own: the pinned apps come
// first. Header only and plain C++, for the unit tests.
#pragma once

#include <stddef.h>

#include <string>
#include <vector>

namespace android {
namespace apporder {

struct Order {
    std::vector<int> at;   // for each row, the app's place in the list the order was made from
    int pinned = 0;        // how many of the first rows are pinned apps
};

// APPS (PKGOF(app) is an app's package) with those of PINS first, in the order of PINS, then the others in
// theirs. Each app has one row; a pin whose app is not in the list has none.
template <typename Apps, typename PkgOf>
Order pinnedFirst(const Apps& apps, PkgOf pkgOf, const std::vector<std::string>& pins) {
    Order out;
    out.at.reserve(apps.size());
    std::vector<char> placed(apps.size(), 0);
    for (const std::string& pin : pins) {
        for (size_t i = 0; i < apps.size(); i++) {
            if (placed[i] || pkgOf(apps[i]) != pin) continue;
            placed[i] = 1;
            out.at.push_back((int)i);
            break;
        }
    }
    out.pinned = (int)out.at.size();
    for (size_t i = 0; i < apps.size(); i++)
        if (!placed[i]) out.at.push_back((int)i);
    return out;
}

}  // namespace apporder
}  // namespace android
