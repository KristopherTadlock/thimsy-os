// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The keys of one grabbed keyboard the menu has been told are down (overlay.md 5.4). The keyboard's
// own release may never come: it is unplugged with a key held (the kernel answers ENODEV before it
// hands out what was queued), or padd gives it back to the game. The menu then gets the releases from
// here, so no key stays down in it.
#pragma once

#include <linux/input.h>

#include <cstdint>
#include <set>
#include <vector>

#include "core/Merger.h"

namespace padd {

class HeldKeys {
 public:
    // One event sent on the tap.
    void sent(const OutEvent& e) {
        if (e.type != EV_KEY) return;
        if (e.value == 0) down_.erase(e.code);
        else down_.insert(e.code);
    }
    // A release for every key still down, in one batch for the tap; empty when none is.
    std::vector<OutEvent> letGo() {
        std::vector<OutEvent> out;
        for (uint16_t code : down_) out.push_back(OutEvent{Dev::Tap, EV_KEY, code, 0});
        if (!out.empty()) out.push_back(OutEvent{Dev::Tap, EV_SYN, SYN_REPORT, 0});
        down_.clear();
        return out;
    }

 private:
    std::set<uint16_t> down_;
};

}  // namespace padd
