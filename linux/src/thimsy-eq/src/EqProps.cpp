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

// The snapshot and the property calls GammaEqDsp.h makes (EqProps.h, compat/cutils/properties.h).

#include "EqProps.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include <cutils/properties.h>

namespace thimsyeq {

namespace {

// The snapshot the property calls read on this thread (PropScope); nullptr: every key is unset.
thread_local const Snapshot* tCurrent = nullptr;

const std::string* currentValue(const char* key) {
    if (tCurrent == nullptr || key == nullptr) return nullptr;
    return tCurrent->find(key);
}

}  // namespace

const char* const kEqKeys[] = {
    // The gate and the global gains.
    "persist.sys.gammaeq.enable",
    "persist.sys.gammaeq.force",
    "persist.sys.gammaeq.postgain_db",
    "persist.sys.gammaeq.preamp_db",
    "persist.sys.gammaeq.spk_only",
    // CrystalizerLite (cryst.limit: the menu's row; the stage does not read it).
    "persist.sys.spk.cryst",
    "persist.sys.spk.cryst.amount",
    "persist.sys.spk.cryst.hz",
    "persist.sys.spk.cryst.limit",
    "persist.sys.spk.cryst.mix",
    "persist.sys.spk.cryst.postgain_db",
    "persist.sys.spk.cryst.pregain_db",
    "persist.sys.spk.cryst.seq",
    // Low Band Protector.
    "persist.sys.spk.lbp",
    "persist.sys.spk.lbp.atk",
    "persist.sys.spk.lbp.fc",
    "persist.sys.spk.lbp.rel",
    "persist.sys.spk.lbp.seq",
    "persist.sys.spk.lbp.thr",
    // Mid Protector.
    "persist.sys.spk.mp",
    "persist.sys.spk.mp.atk",
    "persist.sys.spk.mp.hpf",
    "persist.sys.spk.mp.lpf",
    "persist.sys.spk.mp.rel",
    "persist.sys.spk.mp.seq",
    "persist.sys.spk.mp.thr",
    // The speaker PEQ's two stages.
    "persist.sys.spk.peq",
    "persist.sys.spk.peq.a1",
    "persist.sys.spk.peq.a2",
    "persist.sys.spk.peq.b0",
    "persist.sys.spk.peq.b1",
    "persist.sys.spk.peq.b2",
    "persist.sys.spk.peq.keepheadroom",
    "persist.sys.spk.peq.limit",
    "persist.sys.spk.peq.pregain",
    "persist.sys.spk.peq.seq",
    "persist.sys.spk.peq2",
    "persist.sys.spk.peq2.a1",
    "persist.sys.spk.peq2.a2",
    "persist.sys.spk.peq2.b0",
    "persist.sys.spk.peq2.b1",
    "persist.sys.spk.peq2.b2",
    "persist.sys.spk.peq2.seq",
    // StereoWidenerHB (wide.fc: the menu's Widener Centre; the stage's corner is wide.hpf).
    "persist.sys.spk.wide",
    "persist.sys.spk.wide.amount",
    "persist.sys.spk.wide.fc",
    "persist.sys.spk.wide.hpf",
    "persist.sys.spk.wide.limit",
    "persist.sys.spk.wide.mix",
    "persist.sys.spk.wide.pre",
    "persist.sys.spk.wide.seq",
    // The session's.
    kKeyAudioCard,
    kKeyHeadphones,
};
const size_t kEqKeyCount = sizeof(kEqKeys) / sizeof(kEqKeys[0]);

const std::string* Snapshot::find(const char* key) const {
    auto it = values.find(key);
    if (it == values.end() || it->second.empty()) return nullptr;
    return &it->second;
}

int parseCardIndex(const std::string* value) {
    if (value == nullptr || value->empty() || value->size() > 3) return -1;
    int n = 0;
    for (char c : *value) {
        if (c < '0' || c > '9') return -1;
        n = n * 10 + (c - '0');
    }
    return n;
}

PropScope::PropScope(const Snapshot& snap) : prev_(tCurrent) { tCurrent = &snap; }

PropScope::~PropScope() { tCurrent = prev_; }

bool androidBool(const std::string* value, bool def) {
    if (value == nullptr || value->empty()) return def;
    // At most PROPERTY_VALUE_MAX - 1 bytes reach libcutils' parser.
    const std::string v = value->substr(0, PROPERTY_VALUE_MAX - 1);
    if (v.size() == 1) {
        if (v[0] == '0' || v[0] == 'n') return false;
        if (v[0] == '1' || v[0] == 'y') return true;
        return def;
    }
    if (v == "no" || v == "false" || v == "off") return false;
    if (v == "yes" || v == "true" || v == "on") return true;
    return def;
}

int32_t androidInt32(const std::string* value, int32_t def) {
    if (value == nullptr || value->empty()) return def;
    const std::string v = value->substr(0, PROPERTY_VALUE_MAX - 1);
    const int saved = errno;
    errno = 0;
    char* end = nullptr;
    const intmax_t r = strtoimax(v.c_str(), &end, 0);
    const bool overflow = (r == INTMAX_MIN || r == INTMAX_MAX) && errno == ERANGE;
    errno = saved;
    if (overflow || end == v.c_str() || r < INT32_MIN || r > INT32_MAX) return def;
    return static_cast<int32_t>(r);
}

}  // namespace thimsyeq

// ---- compat/cutils/properties.h ----------------------------------------------------------------

int property_get(const char* key, char* value, const char* default_value) {
    const std::string* v = thimsyeq::currentValue(key);
    const char* src = v != nullptr ? v->c_str() : default_value;
    if (src == nullptr) {
        value[0] = '\0';
        return 0;
    }
    const size_t n = strnlen(src, PROPERTY_VALUE_MAX - 1);
    memcpy(value, src, n);
    value[n] = '\0';
    return static_cast<int>(n);
}

int8_t property_get_bool(const char* key, int8_t default_value) {
    return thimsyeq::androidBool(thimsyeq::currentValue(key), default_value != 0) ? 1 : 0;
}

int32_t property_get_int32(const char* key, int32_t default_value) {
    return thimsyeq::androidInt32(thimsyeq::currentValue(key), default_value);
}
