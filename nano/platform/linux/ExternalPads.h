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

// The Linux nanoplat::ExternalPads (docs/linux/controls.md 4.11; player_slots_plan.md sections 10 and 19).
// thimsy-padd owns the controllers and their player numbers (its core/PadSlots.h, the rule gammapad's
// slots follow too) and says them in its slots file, in gammapad's own format, so NanoExtPads.h's one
// parser reads both. Under thimsy/padd_protocol.h's names:
//   - list: kSlotsFile, a whole new file each time and a new kSlotsGenKey after it; the built-in controls'
//     line, every external controller's name, player (0: waiting), whether it was set by hand, whether it
//     has a motor;
//   - assign, vibrate and identify: "<seq> ..." commands in kAssignKey, kVibrateKey and kIdentifyKey, each
//     seq one past the one there, which padd acts on once; its answers in kPressedKey and kVibratedKey.
// available() is false until padd has written the file of this boot. The list is what padd last wrote: a
// request shows in it once padd has acted, a moment later.
#pragma once

#include <memory>
#include <string>

#include "NanoPlatform.h"
#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace externalpads {

struct Options {
    std::string slotsFile = thimsy::padd::kSlotsFile;
    // This boot's id; "" reads the kernel's (a test's scratch file names its own).
    std::string bootId;
};

std::unique_ptr<nanoplat::ExternalPads> create(Options options = Options());

// Tells the shared player-slot readers (nano/NanoSlots.h's names()) that this platform's service is
// thimsy-padd: its slots file, generation key and players table, with no Controller Enable to look at
// (padd always runs). createPlatform() calls it, before anything of Nano reads them.
void useSlotNames();

}  // namespace externalpads
}  // namespace nanolinux
