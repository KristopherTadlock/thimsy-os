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

// Watches of thimsy-session's keys that Nano reads every menu frame (parity plan item 5: the power
// hold's count and the shutdown under way, nanoplat::Power::takePowerHold and shutdownStarted).
// Header-only: Linux's Power and the host's fake use it over the same property store, so both
// answer alike and the tests of either cover the rule.
//
// No added per-frame cost: the value is read only when the key's serial has moved, as the menu's
// nav hook does (NanoMenuInput.cpp), so an unchanged key is one integer compare. A key that does not
// exist yet is looked up again on each call until it does (the session writes it on its first use).
// One thread: the caller's (the menu's poll).
//
// SleepWatch answers Power::sleepEnded for the home's sleep loop, from the session's two keys.
#pragma once

#include <stdint.h>

#include <string>

#include <cutils/properties.h>
#include <sys/system_properties.h>

namespace nanolinux {
namespace sessionkeys {

// The key's serial: 0 while it does not exist (the compat store never gives an existing key 0).
inline uint32_t serialOf(const char* key, const prop_info** pi) {
    if (*pi == nullptr) *pi = __system_property_find(key);
    return *pi == nullptr ? 0 : __system_property_serial(*pi);
}

// A count the session bumps once per event (sys.thimsy.key.power_long): take() is true once for each
// new value. The first call only records the value it finds, so a count left from before this Nano
// started opens nothing; a key created later is a change from "". The value is compared as written,
// not parsed: a count that wraps or restarts still differs from the last one seen.
class CountWatch {
 public:
    explicit CountWatch(const char* key) : key_(key) {}

    bool take() {
        const uint32_t serial = serialOf(key_, &pi_);
        if (seen_ && serial == serial_) return false;
        serial_ = serial;
        char v[PROPERTY_VALUE_MAX] = {};
        if (pi_ != nullptr) property_get(key_, v, "");
        const bool first = !seen_;
        seen_ = true;
        const bool changed = !first && last_ != v;
        last_ = v;
        return changed;
    }

 private:
    const char* key_;
    const prop_info* pi_ = nullptr;
    uint32_t serial_ = 0;
    bool seen_ = false;   // the first call has recorded the value
    std::string last_;    // the last value seen
};

// A flag the session sets to "1" (sys.thimsy.shutdown_started): on() is the key's value, read again
// only when its serial moves.
class FlagWatch {
 public:
    explicit FlagWatch(const char* key) : key_(key) {}

    bool on() {
        const uint32_t serial = serialOf(key_, &pi_);
        if (serial == serial_) return on_;
        serial_ = serial;
        char v[PROPERTY_VALUE_MAX] = {};
        if (pi_ != nullptr) property_get(key_, v, "");
        const std::string s(v);
        const size_t b = s.find_first_not_of(" \t\r\n");
        on_ = b != std::string::npos && s.compare(b, s.find_last_not_of(" \t\r\n") + 1 - b, "1") == 0;
        return on_;
    }

 private:
    const char* key_;
    const prop_info* pi_ = nullptr;
    uint32_t serial_ = 0;   // 0: not seen, or not there (then on_ stays false)
    bool on_ = false;
};

// Whether the session has woken the device since begin(). Two ways to know:
//   held   sys.thimsy.power.held went from "1" to "0": a sleep without a suspend is over, at once.
//   state  sys.thimsy.power.state changed since begin() and reads "awake" on two looks kSettleMs
//          apart. Twice, because a wake that stays dark (a charger's blip, PlugWake) says "awake" for a
//          moment before the session sleeps again.
class SleepWatch {
 public:
    static constexpr int64_t kSettleMs = 250;

    SleepWatch(const char* stateKey, const char* heldKey) : stateKey_(stateKey), held_(heldKey) {}

    void begin() {
        beganSerial_ = serialOf(stateKey_, &pi_);
        heldSeen_ = held_.on();
        awakeSince_ = -1;
    }

    bool ended(int64_t nowMs) {
        if (held_.on()) {
            heldSeen_ = true;
            awakeSince_ = -1;
            return false;
        }
        if (heldSeen_) return true;
        const uint32_t serial = serialOf(stateKey_, &pi_);
        if (serial == beganSerial_) return false;
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(stateKey_, v, "");
        if (std::string(v) != "awake") {
            awakeSince_ = -1;
            return false;
        }
        if (awakeSince_ < 0 || serial != awakeSerial_) {
            awakeSince_ = nowMs;
            awakeSerial_ = serial;
            return false;
        }
        return nowMs - awakeSince_ >= kSettleMs;
    }

 private:
    const char* stateKey_;
    FlagWatch held_;
    const prop_info* pi_ = nullptr;
    uint32_t beganSerial_ = 0;
    uint32_t awakeSerial_ = 0;
    int64_t awakeSince_ = -1;
    bool heldSeen_ = false;
};

}  // namespace sessionkeys
}  // namespace nanolinux
