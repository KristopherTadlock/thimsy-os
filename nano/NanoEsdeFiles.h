/*
 * Copyright (C) 2026 GammaOS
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

// Reading the ES-DE folder's files. Anything can write to the card they are on, and Nano reads them as
// root: only a regular file of a sensible size is read, and a game's path stays below its ROM folder.
// The code is Rust (rust/crates/nano-core/src/esde_files.rs); host-tested (test/unit/NanoEsdeFiles_test.cpp).
#pragma once

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "NanoFfiCall.h"

namespace android {
namespace esdefiles {

constexpr long long kMaxBytes = 64LL << 20;

// Whether a file of the ES-DE folder is one Nano reads (its stat).
inline bool readable(const struct stat& st) {
    return nanoffi::call<bool>(nano_ffi_esde_file_readable, (bool)S_ISREG(st.st_mode), (int64_t)st.st_size);
}

// The whole file in *out. false: not there, not such a file, or not read to its end; *out is as it was.
inline bool readFile(const std::string& path, std::string* out) {
    auto text = nanoffi::call<std::optional<std::string>>(nano_ffi_esde_file_read, path);
    if (text) *out = std::move(*text);
    return text.has_value();
}

// Whether a folder holds anything. One that is there and cannot be listed counts as holding something.
inline bool folderHolds(const std::string& path) {
    return nanoffi::call<bool>(nano_ffi_esde_folder_holds, path);
}

// The names in the media folders that a search over many games goes through. Each folder is read once, when
// it is first asked for, so a game costs a look in memory and not one on the card per file type. Upper and
// lower case are the same (ASCII), as on a card: what is found here is still to be looked for by its path.
class FolderNames {
public:
    // Whether dir holds a file of this name with an extension. The name can have folders ("Game/EBOOT").
    bool has(const std::string& dir, const std::string& name) {
        return mNames.call<bool>(nano_ffi_esde_folder_names_has, dir, name);
    }

private:
    nanoffi::Object mNames{nano_ffi_esde_folder_names, nano_ffi_esde_folder_names_free, nullptr};
};

// A game's path as a gamelist or collection gives it (below its ROM folder): it names something, and no
// folder of it is "..".
inline bool gameRelOk(const std::string& rel) {
    return nanoffi::call<bool>(nano_ffi_esde_is_game_path, rel);
}

}  // namespace esdefiles
}  // namespace android
