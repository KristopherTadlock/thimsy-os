// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Player numbers for padd's devices (docs/linux/controls.md 4.7 and 4.11). Which pad has which
// number is core/PadPlanV1.h's PlayerPlan (gammapad has moved to nano/NanoPadMerge.h's owner56-1
// plan; padd follows it, CU-SYNC57-6), which the Router keeps: the built-in pad (Thimsy Gamepad) is player 1; with Merge Controllers on, one external
// controller is merged into it and is player 1 too; every other external pad takes the lowest free
// number when it is added and keeps it until it goes (OA-77: assigned once; nobody is promoted or
// renumbered), unless the player reassigns it in Nano's External Controllers sub-section. Pure.
//
// padd publishes the numbers: in each device's phys ("thimsy-padd/p<N>/...") and as
// sys.thimsy.padd.player.<N> (playerValue), which the launch reads to pin RetroArch's ports, the
// merged pad as sys.thimsy.padd.merged, and every pad's id and number as sys.thimsy.padd.pads.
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
