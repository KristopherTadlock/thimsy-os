// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Player numbers for padd's devices (docs/linux/controls.md 4). Which controller has which number is
// nano/NanoPadMerge.h's PlayerPlan, which the Router keeps (core/Router.h). Pure.
//
// padd publishes the numbers: in each device's name and phys ("Thimsy Player N", "thimsy-padd/p<N>"), as
// sys.thimsy.padd.player.<N> (playerValue), which the launch reads to pin RetroArch's ports, the pad
// Merge Controllers put in player 1 as sys.thimsy.padd.merged, every controller's id and number as
// sys.thimsy.padd.pads, and all of it in the slots file (thimsy/padd_protocol.h's kSlotsFile).
#pragma once

#include <string>

#include "thimsy/padd_protocol.h"

namespace padd {

struct Players {
    static constexpr int kBuiltIn = 1;  // Thimsy Gamepad
};

// The value of sys.thimsy.padd.player.<N>: "<event node> <vendor>:<product> <name>" (vendor and
// product as four hex digits; "-" for an unknown node), cut to the store's 91 bytes.
std::string playerValue(const std::string& eventNode, int vendor, int product, const std::string& name);
// kPlayerKeyPrefix, and kMaxPublishedPlayers, the most players there are:
// thimsy/padd_protocol.h.
using thimsy::padd::kMaxPublishedPlayers;
using thimsy::padd::kPlayerKeyPrefix;

}  // namespace padd
