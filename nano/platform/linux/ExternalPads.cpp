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

#include "NanoExtPads.h"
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
        // The built-in controls: always player 1 and always there, whatever padd's list of external
        // pads holds (Android's slots file has a line for them).
        nanoplat::ExternalPad builtIn;
        builtIn.id = kBuiltInPadId;
        builtIn.player = 1;
        builtIn.builtIn = true;
        out.push_back(builtIn);
        for (const pp::PadPlace& p : pp::parsePads(prop(pp::kPadsKey))) {
            nanoplat::ExternalPad pad;
            pad.id = p.id;
            pad.player = p.player;
            pad.order = p.id;   // padd's handles count up as pads connect
            if (p.player == 1) {
                pad.name = pp::nameOfPlayerValue(prop(pp::kMergedKey));
            } else if (p.player <= pp::kMaxPublishedPlayers) {
                pad.name = pp::nameOfPlayerValue(prop(pp::kPlayerKeyPrefix + std::to_string(p.player)));
            }
            out.push_back(pad);
        }
        return out;
    }

    bool read(std::vector<nanoplat::ExternalPad>* out) override {
        *out = list();
        return true;
    }

    // padd's Router still has the plan before the player slots (its core/PadPlanV1.h): no Automatic
    // (0), no player past the ones it publishes, and a number another pad holds is swapped. What it
    // cannot do is not asked for, so the screen does not show a number that would not come.
    bool assign(int id, int player) override {
        if (player < 1 || player > pp::kMaxPublishedPlayers) return false;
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

    // padd has no vibrate, identify or press-report key yet (CU-SYNC57-6). list() says no pad can
    // vibrate, so the screen shows no Vibrate prompt; identify is answered so that it is not asked
    // again every frame.
    bool vibrate(int /*id*/) override { return false; }
    int lastVibrateSeq() const override { return -1; }
    bool identify(bool /*on*/) override { return true; }
    const char* pressedKey() const override { return ""; }
    const char* vibratedKey() const override { return ""; }
    bool needsControllerEnable() const override { return false; }

 private:
    std::mutex mutex_;
};

}  // namespace

std::unique_ptr<nanoplat::ExternalPads> create() {
    return std::unique_ptr<nanoplat::ExternalPads>(new LinuxExternalPads);
}

}  // namespace externalpads
}  // namespace nanolinux
