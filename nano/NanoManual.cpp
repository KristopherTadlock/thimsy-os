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

#include "NanoManual.h"

#include <tuple>
#include <utility>

#include "NanoFfiCall.h"

// The rules are Rust, rust/crates/nano-core/src/manual.rs.
namespace nanomanual {

namespace nanoffi = android::nanoffi;

const char* const kManualExts[] = {".pdf", ".cbz", ".cb7", ".cbr", nullptr};

Kind kindOf(const std::string& path) { return nanoffi::call<Kind>(nano_ffi_manual_kind_of, path); }

nanoarc::Format comicFormat(const std::string& path) { return comicFormat(path, nanoarc::Format::None); }

nanoarc::Format comicFormat(const std::string& path, nanoarc::Format content) {
    return nanoffi::call<nanoarc::Format>(nano_ffi_manual_comic_format, path, content);
}

bool unsupportedFormat(nanoarc::Err err) {
    return err == nanoarc::Err::Rar || err == nanoarc::Err::Unsupported;
}

bool isPageName(const std::string& entryPath) { return nanoffi::call<bool>(nano_ffi_manual_is_page_name, entryPath); }

bool naturalLess(const std::string& a, const std::string& b) {
    return nanoffi::call<bool>(nano_ffi_manual_natural_less, a, b);
}

std::vector<std::string> comicPages(const std::vector<nanoarc::Entry>& entries) {
    return nanoffi::call<std::vector<std::string>>(nano_ffi_manual_comic_pages, entries);
}

bool pageDecodable(int iw, int ih) { return nanoffi::call<bool>(nano_ffi_manual_page_decodable, iw, ih); }

void pageSize(int iw, int ih, int zoom, int boxW, int boxH, int* w, int* h) {
    std::tie(*w, *h) = nanoffi::call<std::pair<int, int>>(nano_ffi_manual_page_size, iw, ih, zoom, boxW, boxH);
}

}  // namespace nanomanual
