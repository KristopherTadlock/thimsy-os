// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/StartSelect.h"

#include <linux/input.h>

namespace padd {

namespace {

bool isChordKey(uint16_t code) { return code == BTN_START || code == BTN_SELECT; }

}  // namespace

void StartSelect::keys(int controller, const std::vector<KeyEdge>& edges) {
    for (const KeyEdge& e : edges) {
        if (!isChordKey(e.code)) continue;
        if (e.down) {
            held_[controller].insert(e.code);
        } else {
            auto it = held_.find(controller);
            if (it == held_.end()) continue;
            it->second.erase(e.code);
            if (it->second.empty()) held_.erase(it);
        }
    }
}

void StartSelect::keysGone(int controller, const std::set<uint16_t>& codes) {
    auto it = held_.find(controller);
    if (it == held_.end()) return;
    for (uint16_t c : codes) it->second.erase(c);
    if (it->second.empty()) held_.erase(it);
}

bool StartSelect::together() const {
    for (const auto& h : held_) {
        if (h.second.count(BTN_START) && h.second.count(BTN_SELECT)) return true;
    }
    return false;
}

bool StartSelect::take(std::string* value) {
    const bool want = enabled_ && together();
    if (want == published_) return false;
    published_ = want;
    *value = want ? "1" : "0";
    return true;
}

}  // namespace padd
