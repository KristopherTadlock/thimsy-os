/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The Linux nanoplat::ExternalPads (W31-external-controllers; OA-77 F1; docs/linux/controls.md 4.11).
// thimsy-padd owns the external pads and their numbers (nano/NanoPadMerge.h's PlayerPlan in its
// Router) and says them in the store, under thimsy/padd_protocol.h's names:
//   - list: sys.thimsy.padd.pads ("<id>:<player>" pairs, lowest player first), each pad's name from
//     sys.thimsy.padd.player.<N>, or sys.thimsy.padd.merged for player 1 (no name past the players
//     padd publishes, kMaxPublishedPlayers);
//   - assign: a request "<seq> <id> <player>" in sys.thimsy.padd.assign, the seq one past the one
//     there, which padd's loop hears and acts on once (a number another pad holds is swapped; a
//     request the rule refuses changes nothing).
// The list is what padd last published; a request shows in it once padd has acted, a moment later.
#pragma once

#include <memory>

#include "NanoPlatform.h"

namespace nanolinux {
namespace externalpads {

std::unique_ptr<nanoplat::ExternalPads> create();

}  // namespace externalpads
}  // namespace nanolinux
