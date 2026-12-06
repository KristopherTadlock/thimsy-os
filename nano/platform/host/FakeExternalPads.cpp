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

// The host's fake external controllers (FakeExternalPads.h).

#define LOG_TAG "NanoHost"

#include "FakeExternalPads.h"

#include <memory>
#include <string>
#include <vector>

#include "HostControl.h"

namespace nanohost {

namespace {

class FakeExternalPads : public nanoplat::ExternalPads {
 public:
    bool available() override { return true; }
    std::vector<nanoplat::ExternalPad> list() override { return {}; }
    bool assign(int id, int player) override {
        event("pads", "\"op\":\"assign\",\"id\":" + std::to_string(id) + ",\"player\":" + std::to_string(player));
        return true;
    }
};

}  // namespace

std::unique_ptr<nanoplat::ExternalPads> createFakeExternalPads() {
    return std::unique_ptr<nanoplat::ExternalPads>(new FakeExternalPads);
}

}  // namespace nanohost
