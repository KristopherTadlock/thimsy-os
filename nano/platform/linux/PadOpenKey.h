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

// PadOpen's rule for Linux and the host (platform/seams/PadOpen.h; CU-W40-D5-9): read
// sys.thimsy.padd.open, clear it, and give its id while it is fresh. Header-only: the Linux seam file
// and the host's both use it over their own property store and clock.
#pragma once

#include <stdint.h>
#include <time.h>

#include <functional>
#include <optional>
#include <string>

#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace padopen {

// CLOCK_MONOTONIC in milliseconds, padd's clock for the request.
inline int64_t monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// The request in VALUE at NOWMS: its id when well formed and no older than kPadOpenFreshMs (nor
// from the future by more than a second: a clock that went back is not trusted either).
inline std::optional<std::string> accept(const std::string& value, int64_t nowMs) {
    long long ms = 0;
    std::string id;
    if (!::thimsy::padd::parsePadOpen(value, &ms, &id)) return std::nullopt;
    if (ms > nowMs + 1000 || nowMs - ms > ::thimsy::padd::kPadOpenFreshMs) return std::nullopt;
    return id;
}

// The key holds a request (read through GET; nothing is written). One take() would refuse counts
// too: take() is what clears it.
inline bool pending(const std::function<std::string(const char*)>& get) {
    return !get(::thimsy::padd::kPadOpenKey).empty();
}

// Reads the key through GET, clears it through SET when it holds anything, and accepts it.
inline std::optional<std::string> take(const std::function<std::string(const char*)>& get,
                                       const std::function<void(const char*, const char*)>& set,
                                       int64_t nowMs) {
    const std::string value = get(::thimsy::padd::kPadOpenKey);
    if (value.empty()) return std::nullopt;
    set(::thimsy::padd::kPadOpenKey, "");
    return accept(value, nowMs);
}

}  // namespace padopen
}  // namespace nanolinux
