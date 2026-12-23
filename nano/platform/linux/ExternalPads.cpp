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

// The Linux external controllers (ExternalPads.h): thimsy-padd's slots file and its keys in the store.

#define LOG_TAG "ThimsyPads"

#include "ExternalPads.h"

#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <log/log.h>

#include "NanoExtPads.h"
#include "NanoSlots.h"

namespace nanolinux {
namespace externalpads {

namespace {

namespace pp = thimsy::padd;
namespace extpads = android::extpads;

std::string trimmed(const std::string& s) {
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return std::string();
    return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

class LinuxExternalPads : public nanoplat::ExternalPads {
 public:
    explicit LinuxExternalPads(Options options) : options_(std::move(options)) {
        if (options_.bootId.empty())
            options_.bootId = trimmed(android::nanoslots::readTextFile("/proc/sys/kernel/random/boot_id", 128));
    }

    bool available() override {
        std::vector<nanoplat::ExternalPad> pads;
        return read(&pads);
    }

    std::vector<nanoplat::ExternalPad> list() override {
        std::vector<nanoplat::ExternalPad> pads;
        read(&pads);
        return pads;
    }

    bool read(std::vector<nanoplat::ExternalPad>* out) override {
        extpads::SlotsFile slots = extpads::parseSlots(
                android::nanoslots::readTextFile(options_.slotsFile.c_str(), 256u << 10), options_.bootId);
        *out = std::move(slots.pads);
        return slots.ok;
    }

    // Never for the built-in controls: the screen offers no way to, and padd ignores one.
    bool assign(int id, int player) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const int seq = extpads::nextSeq(prop(pp::kAssignKey));
        return put(pp::kAssignKey, extpads::formatAssign(seq, id, player));
    }

    bool vibrate(int id) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const int seq = extpads::nextSeq(prop(pp::kVibrateKey));
        if (!put(pp::kVibrateKey, extpads::formatVibrate(seq, id))) return false;
        vibrateSeq_ = seq;
        return true;
    }
    int lastVibrateSeq() const override {
        std::lock_guard<std::mutex> lock(mutex_);
        return vibrateSeq_;
    }

    bool identify(bool on) override {
        std::lock_guard<std::mutex> lock(mutex_);
        const int seq = extpads::nextSeq(prop(pp::kIdentifyKey));
        return put(pp::kIdentifyKey, extpads::formatIdentify(seq, on));
    }

    const char* pressedKey() const override { return pp::kPressedKey; }
    const char* vibratedKey() const override { return pp::kVibratedKey; }
    bool needsControllerEnable() const override { return false; }

 private:
    static bool put(const char* key, const std::string& value) {
        if (property_set(key, value.c_str()) == 0) return true;
        ALOGW("pads: %s could not be written: %s", key, value.c_str());
        return false;
    }

    Options options_;
    mutable std::mutex mutex_;   // one command after another, each with a new seq
    int vibrateSeq_ = -1;
};

}  // namespace

std::unique_ptr<nanoplat::ExternalPads> create(Options options) {
    return std::unique_ptr<nanoplat::ExternalPads>(new LinuxExternalPads(std::move(options)));
}

void useSlotNames() {
    android::nanoslots::Names& n = android::nanoslots::names();
    n.slotsFile = pp::kSlotsFile;
    n.slotsGen = pp::kSlotsGenKey;
    n.playersFile = pp::kPlayersFile;
    n.enableKey = nullptr;
    n.serviceKey = nullptr;
}

}  // namespace externalpads
}  // namespace nanolinux
