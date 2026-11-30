// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Player numbers for padd's devices (docs/linux/controls.md 4.7), as Android's InputReader numbers
// controllers with gammapad off: the built-in pad (Thimsy Gamepad) is player 1, and each external
// pad takes the lowest free number when it is added and gives it back when it goes. Pure.
//
// padd publishes the numbers: in each device's phys ("thimsy-padd/p<N>/...") and as
// sys.thimsy.padd.player.<N> (playerValue), which the launch reads to pin RetroArch's ports.
#pragma once

#include <set>
#include <string>

#include "thimsy/padd_protocol.h"

namespace padd {

class Players {
 public:
    static constexpr int kBuiltIn = 1;

    Players() { taken_.insert(kBuiltIn); }

    // The lowest free number (2 or more: 1 is the built-in pad's).
    int take();
    // Gives a number back; the built-in pad's is kept.
    void give(int player);
    bool taken(int player) const { return taken_.count(player) > 0; }
    const std::set<int>& all() const { return taken_; }

 private:
    std::set<int> taken_;
};

// The value of sys.thimsy.padd.player.<N>: "<event node> <vendor>:<product> <name>" (vendor and
// product as four hex digits; "-" for an unknown node), cut to the store's 91 bytes.
std::string playerValue(const std::string& eventNode, int vendor, int product, const std::string& name);
// kPlayerKeyPrefix, and kMaxPublishedPlayers, the most players padd publishes keys for (numbers
// above it still work, unpublished): thimsy/padd_protocol.h.
using thimsy::padd::kMaxPublishedPlayers;
using thimsy::padd::kPlayerKeyPrefix;

}  // namespace padd
