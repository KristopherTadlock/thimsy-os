// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The record kept when the plane hook does not reach a game (docs/linux/overlay.md 4.5). Pure.
//
// Key: persist.thimsy.overlay.miss.<id>, one per game:
//   a port:      port.<script's name>.<hash>       (its launch script)
//   any other:   <definition>.<rom's name>.<hash>  (the definition plus the ROM)
//                <definition>                       (a launch with no ROM)
// Names keep [A-Za-z0-9_-] (anything else becomes '_') and at most 40 characters; <hash> is the
// FNV-1a 32-bit hash of the whole path in 8 hex digits, so two ROMs of one name in different
// folders get different keys. Store keys allow [A-Za-z0-9_.:@-], so the key is always valid.
// Value: "<YYYY-MM-DD> <reason>", at most 91 bytes (the store's limit), printable ASCII.
//
// Informational only (OA-69 Q9): Game Settings shows "Nano menu: not available (reason)", and the
// next launch tries again. The core emits the record (Act Miss: the key and the reason) when the
// overlay reports the hook's `path none`, and the shell logs it with missValue(today, reason).
// Writing it to the store, the first-frame timeout and the Game Settings row are STAGE-2's
// (OV-O5-miss), which owns the rule for when a record is kept or cleared.
#pragma once

#include <cstdint>
#include <string>

#include "core/LaunchInfo.h"

namespace thimsy {
namespace stage {

// The keys' root, without the '.' that follows it: the settings inventory (tools/nano-tree's prefs
// scan) reads a literal ending in '.' as a prefix that needs a key family, and these keys are the
// stage's alone (prefs.d/stage-core.json).
constexpr const char* kMissKeyRoot = "persist.thimsy.overlay.miss";
inline const std::string kMissPrefix = std::string(kMissKeyRoot) + ".";

uint32_t fnv1a32(const std::string& s);
// [A-Za-z0-9_-] kept, anything else '_', cut to maxLen; "x" when empty.
std::string keySlug(const std::string& s, size_t maxLen = 40);

// The full key for a launch; "" when the launch names no definition.
std::string missKey(const LaunchInfo& launch);
// The value: date ("2026-12-08") and reason, cut to the store's 91 bytes.
std::string missValue(const std::string& date, const std::string& reason);

}  // namespace stage
}  // namespace thimsy
