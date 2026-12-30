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

// The letters are Rust: rust/crates/nano-core/src/utf8_case.rs.

#include "NanoUtf8Case.h"

#include "NanoFfiCall.h"

namespace android {

enum class Case { Upper, Lower, Capitalize };

static std::string convert(const std::string& s, Case to) {
    return nanoffi::call<std::string>(nano_ffi_case_convert, s, to);
}

uint32_t nanoToUpperCp(uint32_t cp) { return nanoffi::call<uint32_t>(nano_ffi_case_upper, cp); }
uint32_t nanoToLowerCp(uint32_t cp) { return nanoffi::call<uint32_t>(nano_ffi_case_lower, cp); }
std::string nanoUtf8Upper(const std::string& s) { return convert(s, Case::Upper); }
std::string nanoUtf8Lower(const std::string& s) { return convert(s, Case::Lower); }
std::string nanoUtf8Capitalize(const std::string& s) { return convert(s, Case::Capitalize); }

}  // namespace android
