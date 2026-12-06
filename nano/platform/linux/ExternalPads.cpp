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

// The Linux external controllers (ExternalPads.h): thimsy-padd's keys in the store.

#define LOG_TAG "ThimsyPads"

#include "ExternalPads.h"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace externalpads {

namespace {

namespace pp = thimsy::padd;

std::string prop(const std::string& key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key.c_str(), v, "");
    return v;
}

class LinuxExternalPads : public nanoplat::ExternalPads {
 public:
    bool available() override { return true; }

    std::vector<nanoplat::ExternalPad> list() override {
        std::vector<nanoplat::ExternalPad> out;
        for (const pp::PadPlace& p : pp::parsePads(prop(pp::kPadsKey))) {
            nanoplat::ExternalPad pad;
            pad.id = p.id;
            pad.player = p.player;
            if (p.player == 1) {
                pad.name = pp::nameOfPlayerValue(prop(pp::kMergedKey));
            } else if (p.player <= pp::kMaxPublishedPlayers) {
                pad.name = pp::nameOfPlayerValue(prop(pp::kPlayerKeyPrefix + std::to_string(p.player)));
            }
            out.push_back(pad);
        }
        return out;
    }

    bool assign(int id, int player) override {
        // One request after another, each with a new seq, so padd acts on every one (it acts on a
        // change of the key's value).
        std::lock_guard<std::mutex> lock(mutex_);
        long seq = 0;
        int lastId = 0, lastPlayer = 0;
        if (!pp::parseAssign(prop(pp::kAssignKey), &seq, &lastId, &lastPlayer)) seq = 0;
        const std::string v = pp::assignValue(seq + 1, id, player);
        if (property_set(pp::kAssignKey, v.c_str()) != 0) {
            ALOGW("pads: the request for pad %d as player %d could not be written", id, player);
            return false;
        }
        return true;
    }

 private:
    std::mutex mutex_;
};

}  // namespace

std::unique_ptr<nanoplat::ExternalPads> create() {
    return std::unique_ptr<nanoplat::ExternalPads>(new LinuxExternalPads);
}

}  // namespace externalpads
}  // namespace nanolinux
