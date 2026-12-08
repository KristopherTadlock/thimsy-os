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

// The keys the speaker EQ reads, as one immutable snapshot (FEATURE-GAPS S-15; DECISIONS.md CU-EQ).
//
// EqWatch (EqWatch.h) builds a new Snapshot each time one of these keys changes in the config store
// and hands it to the audio thread, which loads GammaEqDsp.h's stages from it under a PropScope:
// GammaEqDsp.h's property_get calls (compat/cutils/properties.h) then read the snapshot. Nothing
// here reads a file.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <string>

namespace thimsyeq {

// Every key the EQ reads, by name (EqProps.cpp): the 51 persist keys of the chain's parameters and
// switches (persist.sys.gammaeq.*, persist.sys.spk.*: the names Android's AudioFlinger and
// DrasticRunner's sink read through nano/GammaEqDsp.h), then the session's two audio keys (the card
// and the headphone jack). EqWatch follows exactly these, so a key GammaEqDsp.h starts reading must
// join the list (tests/test_golden.py checks it).
extern const char* const kEqKeys[];
extern const size_t kEqKeyCount;

// The gate's keys (GammaEqDsp.h's gammaeqMasterEnabled, gammaeqForceAllOutputs and
// gammaeqSpeakerOnlyEnabled; their defaults: off, off, on).
constexpr const char kKeyEnable[] = "persist.sys.gammaeq.enable";
constexpr const char kKeyForce[] = "persist.sys.gammaeq.force";
constexpr const char kKeySpeakerOnly[] = "persist.sys.gammaeq.spk_only";
// The session's keys: the card it chose (AUDIO-ROUTE's AudioCard module: "0" to "7") and "1" while
// something is plugged into the headphone jack (EQ's Jack module).
constexpr const char kKeyAudioCard[] = "sys.thimsy.audio.card";
constexpr const char kKeyHeadphones[] = "sys.thimsy.audio.headphones";

struct Snapshot {
    // Every key of kEqKeys that has a value (std::less<> so a lookup by const char*
    // makes no std::string).
    std::map<std::string, std::string, std::less<>> values;
    // sys.thimsy.audio.card as a card index; -1 when unset or not a number (an A2DP output, later).
    int routeCard = -1;

    // The value, or nullptr when the key has none.
    const std::string* find(const char* key) const;
};

// A card index from the session's card key: one or more digits, nothing else; -1 otherwise.
int parseCardIndex(const std::string* value);

// While a PropScope lives, compat/cutils/properties.h's calls on this thread read `snap`. Scopes
// nest; the previous one comes back when an inner one ends.
class PropScope {
 public:
    explicit PropScope(const Snapshot& snap);
    ~PropScope();
    PropScope(const PropScope&) = delete;
    PropScope& operator=(const PropScope&) = delete;

 private:
    const Snapshot* prev_;
};

// Android's libcutils rules for one value (nullptr or empty: the default), as
// compat/cutils/properties.h documents them. The gate uses them too, so a key reads the same in
// the gate as in GammaEqDsp.h.
bool androidBool(const std::string* value, bool def);
int32_t androidInt32(const std::string* value, int32_t def);

}  // namespace thimsyeq
