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

// The firmware's external controllers (OA-77 F1; NanoPlatform.h's ExternalPads). On Android the
// gamepad service, gammapad, owns the external pads and their numbers, and build 44's gammapad
// neither numbers them by the shared rule (NanoPadMerge.h's PlayerPlan) nor says which pad has which
// number, and Nano cannot tell from the input devices it opens: they are gammapad's sources, not its
// players. So until the AOSP job (TODO.md: gammapad serves the same list and request through the same
// shared rule, under the keys thimsy-padd uses on Linux) this platform lists nothing and takes no
// request: available() is false, and the External Controllers sub-section and the legacy Settings
// tree's Gamepad > External Controllers page (OA-77; the owner's 2026-12-06 answer) show their Merge
// Controllers row and say the list is not available here yet.
//
// TODO(AOSP job, TODO.md "External Controllers on Android"): read gammapad's pads key and player keys
// and write its request key, as platform/linux/ExternalPads.cpp does for thimsy-padd.

#define LOG_TAG "GammaOSNano"

#include "ExternalPads.h"

#include <memory>
#include <vector>

namespace nanofirmware {

namespace {

class FirmwareExternalPads : public nanoplat::ExternalPads {
 public:
    bool available() override { return false; }
    std::vector<nanoplat::ExternalPad> list() override { return {}; }
    bool assign(int /*id*/, int /*player*/) override { return false; }
};

}  // namespace

std::unique_ptr<nanoplat::ExternalPads> createExternalPads() {
    return std::unique_ptr<nanoplat::ExternalPads>(new FirmwareExternalPads);
}

}  // namespace nanofirmware
