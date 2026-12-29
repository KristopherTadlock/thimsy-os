// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The GPU pack's environment (linux/package/thimsy-gpu-pack): each card's root has
// /usr/share/thimsy/gpu.json, {"driver": "swrast", "env": {"GALLIUM_DRIVER": "softpipe", ...}, ...}.
// The session gives "env" to Nano, to each game and to the stage, whose overlay inherits it, on top
// of its own environment (linux/docs/session.md, "At start").
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace thimsy {
namespace session {

// gpu.json's "env" as NAME=VALUE entries, in the file's order. A missing "env" (or a missing file,
// given as empty text) is no entries. False (with *err) for text that is not a JSON object, or an
// "env" that is not an object. An entry whose name is not [A-Za-z_][A-Za-z0-9_]* or whose value is
// not a string without NUL is left out and named in *skipped.
bool gpuEnvFromJson(std::string_view text, std::vector<std::string>* env, std::string* err = nullptr,
                    std::vector<std::string>* skipped = nullptr);

// The most a shader cache of Mesa's may take (CU-DATA-ROOM-5): its own limit is 1 GB for each cache
// folder, and /storage may have 256 MiB in all. 64 MB, or 16 MB when /storage (storageBytes, the whole
// file system; 0 when unknown) is under 1 GiB. An entry that is there already, the pack's, stays; a
// definition's own value wins too (launch::mergeGameEnvironment).
constexpr const char* kMesaCacheLimitKey = "MESA_SHADER_CACHE_MAX_SIZE";
constexpr uint64_t kSmallStorage = 1ull << 30;
void addMesaCacheLimit(uint64_t storageBytes, std::vector<std::string>* env);

}  // namespace session
}  // namespace thimsy
