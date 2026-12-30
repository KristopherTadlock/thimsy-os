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

// The functions are Rust: rust/crates/nano-core/src/bidi.rs.

#include <string>

#include "NanoBidi.h"
#include "NanoFfiCall.h"
#include "NanoTextDirection.h"

namespace android {

// Whether anything of this can be in s: the letters that read right-to-left and the characters of no width all begin
// with a byte from 0xD6 on. Some lines ask every frame, and most are in Latin letters.
static bool mayMatter(const char* s) {
    while (*s && (unsigned char)*s < 0xD6) s++;
    return *s != 0;
}

bool nanoTextIsRtl(const char* s) {
    return s && mayMatter(s) && nanoffi::call<bool>(nano_ffi_bidi_is_rtl, s, nanoLanguageIsRtl());
}

bool nanoTextHasRtl(const char* s) { return s && mayMatter(s) && nanoffi::call<bool>(nano_ffi_bidi_has_rtl, s); }

std::string nanoBidiLtr(const std::string& s) { return nanoffi::call<std::string>(nano_ffi_bidi_ltr, s); }

std::string nanoBidiVisual(const std::string& s) {
    return nanoffi::call<std::string>(nano_ffi_bidi_visual, s, nanoLanguageIsRtl());
}

} // namespace android
