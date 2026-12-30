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

// NanoLogUrl: how a stream's address is written to the log. IPTV and radio addresses carry logins and
// tokens (user:password@, /live/<user>/<password>/, ?token=), so only the scheme and the host are
// kept. A local file's path, which the same players open, is kept whole. The code is Rust:
// rust/crates/nano-core/src/http_address.rs.
#pragma once

#include <string>

#include "NanoFfiCall.h"

inline std::string logUrl(const std::string& url) {
    return android::nanoffi::call<std::string>(nano_ffi_log_url, url);
}
