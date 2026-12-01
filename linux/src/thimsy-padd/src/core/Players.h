// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Player numbers for padd's devices (docs/linux/controls.md 4.7 and 4.11). Which pad has which
// number is nano/NanoPadMerge.h's PlayerPlan, the rule gammapad shares (OA-72, OA-73), which the
// Router keeps: the built-in pad (Thimsy Gamepad) is player 1; with Merge Controllers on, the first
// external controller is merged into it and is player 1 too; every other external pad takes the
// lowest free number of 2 or more when it is added, and whenever the merged pad changes (merge turned
// on or off, a promotion) the others are numbered 2 to N again with no gap ("the rest are players
// 2 - N"). Pure.
//
// padd publishes the numbers: in each device's phys ("thimsy-padd/p<N>/...") and as
// sys.thimsy.padd.player.<N> (playerValue), which the launch reads to pin RetroArch's ports, and the
// merged pad as sys.thimsy.padd.merged.
#pragma once

#include <string>

#include "thimsy/padd_protocol.h"

namespace padd {

struct Players {
    static constexpr int kBuiltIn = 1;  // Thimsy Gamepad, and the merged pad
};

// The value of sys.thimsy.padd.player.<N>: "<event node> <vendor>:<product> <name>" (vendor and
// product as four hex digits; "-" for an unknown node), cut to the store's 91 bytes.
std::string playerValue(const std::string& eventNode, int vendor, int product, const std::string& name);
// kPlayerKeyPrefix, and kMaxPublishedPlayers, the most players padd publishes keys for (numbers
// above it still work, unpublished): thimsy/padd_protocol.h.
using thimsy::padd::kMaxPublishedPlayers;
using thimsy::padd::kPlayerKeyPrefix;

}  // namespace padd
