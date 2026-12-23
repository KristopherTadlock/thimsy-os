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

// The firmware's external controllers (NanoPlatform.h's ExternalPads; player_slots_plan.md sections 7.8 and
// 10.1): gammapad's. The list is its slots file (/data/misc/gammapad/slots; canVibrate is its `rumble`
// field, `seen` lines are not listed); assign, vibrate and identify write the sys.gammaos.gamepad.*
// properties it watches, and its reports come back in two more. A device whose gammapad has not published
// the file: available() is false and the screen shows its note rows.

#define LOG_TAG "GammaOSNano"

#include "ExternalPads.h"

#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>

#include "NanoExtPads.h"
#include "NanoSlots.h"   // kSlotsFile, the one slots-file path

namespace nanofirmware {

namespace {

namespace extpads = android::extpads;

constexpr const char* kAssignProp = "sys.gammaos.gamepad.assign";
constexpr const char* kVibrateProp = "sys.gammaos.gamepad.vibrate";
constexpr const char* kIdentifyProp = "sys.gammaos.gamepad.identify";
constexpr const char* kPressedProp = "sys.gammaos.gamepad.pressed";
constexpr const char* kVibratedProp = "sys.gammaos.gamepad.vibrated";

// This boot's id, read once (it cannot change while Nano runs), trimmed as gammapad trims it. The slots
// file outlives a reboot, so a file whose `boot` line differs is last boot's list (NM-3/X2): extpads::
// parseSlots reads it as not ok. Empty when the id cannot be read: nothing is then called stale.
const std::string& currentBootId() {
    static const std::string id = [] {
        std::string out;
        FILE* f = std::fopen("/proc/sys/kernel/random/boot_id", "r");
        if (!f) return out;
        char buf[128];
        const size_t n = std::fread(buf, 1, sizeof(buf), f);
        std::fclose(f);
        out.assign(buf, n);
        const size_t b = out.find_first_not_of(" \t\r\n");
        if (b == std::string::npos) return std::string();
        const size_t e = out.find_last_not_of(" \t\r\n");
        return out.substr(b, e - b + 1);
    }();
    return id;
}

bool readSlots(extpads::SlotsFile* out) {
    FILE* f = std::fopen(android::nanoslots::kSlotsFile, "r");
    if (!f) return false;
    std::string text;
    char buf[4096];
    size_t n;
    while (text.size() < (256u << 10) &&
           (n = std::fread(buf, 1, sizeof(buf), f)) > 0)
        text.append(buf, n);
    std::fclose(f);
    *out = extpads::parseSlots(text, currentBootId());
    return out->ok;
}

std::string propValue(const char* prop) {
    char value[PROPERTY_VALUE_MAX] = {};
    property_get(prop, value, "");
    return value;
}

class FirmwareExternalPads : public nanoplat::ExternalPads {
 public:
    bool available() override {
        extpads::SlotsFile slots;
        return readSlots(&slots);
    }

    std::vector<nanoplat::ExternalPad> list() override {
        extpads::SlotsFile slots;
        if (!readSlots(&slots)) return {};
        return std::move(slots.pads);
    }

    bool read(std::vector<nanoplat::ExternalPad>* out) override {
        extpads::SlotsFile slots;
        if (!readSlots(&slots)) {
            out->clear();
            return false;
        }
        *out = std::move(slots.pads);
        return true;
    }

    // Never for the built-in member: the screen offers no path, and gammapad ignores one (req 13).
    bool assign(int id, int player) override {
        const int seq = extpads::nextSeq(propValue(kAssignProp));
        return property_set(kAssignProp, extpads::formatAssign(seq, id, player).c_str()) == 0;
    }

    // One buzz of 400 ms (section 7.7).
    bool vibrate(int id) override {
        const int seq = extpads::nextSeq(propValue(kVibrateProp));
        if (property_set(kVibrateProp, extpads::formatVibrate(seq, id).c_str()) != 0) return false;
        mVibrateSeq = seq;
        return true;
    }
    int lastVibrateSeq() const override { return mVibrateSeq; }

    bool identify(bool on) override {
        const int seq = extpads::nextSeq(propValue(kIdentifyProp));
        return property_set(kIdentifyProp, extpads::formatIdentify(seq, on).c_str()) == 0;
    }

    const char* pressedKey() const override { return kPressedProp; }
    const char* vibratedKey() const override { return kVibratedProp; }
    bool needsControllerEnable() const override { return true; }

 private:
    int mVibrateSeq = -1;
};

}  // namespace

std::unique_ptr<nanoplat::ExternalPads> createExternalPads() {
    return std::unique_ptr<nanoplat::ExternalPads>(new FirmwareExternalPads);
}

}  // namespace nanofirmware
