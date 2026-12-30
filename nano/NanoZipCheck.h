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

// Asked before libziparchive opens a zip. A zip that says it has files, in a list ("central directory") of
// no bytes, ends the program there: the library maps the empty list, gets address 0 for it and reads its
// first record from there. On Android it is the system's own library, so Nano refuses such a file first,
// on both builds. Everything else, damaged or not understood here, is left to the library, so that a zip
// it opens is never refused. The Rust is rust/crates/nano-core/src/archive/zip_check.rs.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "NanoFfiCall.h"

namespace nanoarc {

// Whether a zip of fileBytes bytes says it has files and has no room for one in its list. The library
// refuses every such list itself but the one of no bytes. readAt(offset, buffer, bytes) reads all the bytes
// or returns false.
template <typename ReadAt>
bool zipListMissing(uint64_t fileBytes, ReadAt readAt) {
    const android::nanoffi::Host host([&](uint32_t, android::nanoffi::In& in, android::nanoffi::Out& out) {
        const auto [at, bytes] = in.take<std::pair<uint64_t, size_t>>();
        std::optional<std::vector<uint8_t>> read(bytes);
        if (!readAt(at, read->data(), bytes)) read.reset();
        out(read);
    });
    return android::nanoffi::call<bool>(nano_ffi_zip_list_missing, host, fileBytes);
}

// The same for a file. false when it can't be read: the library then says what is wrong. It reads the end
// of the file once, which the library reads again from memory.
inline bool zipFileListMissing(const std::string& path) {
    return android::nanoffi::call<bool>(nano_ffi_zip_file_list_missing, path);
}

}  // namespace nanoarc
