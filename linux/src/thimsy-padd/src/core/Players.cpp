// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Players.h"

#include <cstdio>

namespace padd {

int Players::take() {
    int n = kBuiltIn + 1;
    while (taken_.count(n)) ++n;
    taken_.insert(n);
    return n;
}

void Players::give(int player) {
    if (player != kBuiltIn) taken_.erase(player);
}

std::string playerValue(const std::string& eventNode, int vendor, int product, const std::string& name) {
    char ids[24];
    std::snprintf(ids, sizeof ids, "%04x:%04x", static_cast<unsigned>(vendor & 0xffff),
                  static_cast<unsigned>(product & 0xffff));
    std::string v = (eventNode.empty() ? std::string("-") : eventNode) + " " + ids + " " + name;
    if (v.size() > 91) v.resize(91);
    return v;
}

}  // namespace padd
