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

// A streaming MD5, SHA-1 or SHA-256 over libcrypto's EVP interface, which BoringSSL (Android) and OpenSSL 3
// (Linux) both keep. OpenSSL 3 deprecates MD5_Init/SHA1_Init and their kin, so the BIOS catalogue,
// the button map's ROM hashes and the N64 ROM check use this instead (CU-W40-A3-4).
// The calls are in Rust (rust/crates/nano-sys/src/digest.rs, nano-core's digest.rs). The kind stays libcrypto's own
// name for it, EVP_md5(), as the C++ callers have it.
#pragma once

#include <openssl/evp.h>

#include <cstddef>
#include <string>
#include <string_view>

#include "NanoFfiCall.h"

namespace android {
namespace nanodigest {

class Digest {
 public:
    // md: EVP_md5(), EVP_sha1() or EVP_sha256(); null (no libcrypto) gives no digest.
    explicit Digest(const EVP_MD* md) {
        if (md == nullptr) return;
        const int kind = md == EVP_md5() ? 0 : md == EVP_sha1() ? 1 : md == EVP_sha256() ? 2 : -1;
        if (kind >= 0) mDigest = nanoffi::Object(nano_ffi_digest, nano_ffi_digest_free, nullptr, kind);
    }

    void update(const void* data, size_t len) {
        if (mDigest) mDigest.call<void>(nano_ffi_digest_update, std::string_view(static_cast<const char*>(data), len));
    }
    // The digest's bytes, or an empty string if libcrypto failed at any step. The digest is spent.
    std::string finish() { return mDigest ? mDigest.call<std::string>(nano_ffi_digest_finish) : std::string(); }

 private:
    nanoffi::Object mDigest;
};

// The bytes as two hex digits each: lower case, or upper with upper set.
inline std::string toHex(const std::string& bytes, bool upper = false) {
    return nanoffi::call<std::string>(nano_ffi_digest_hex, bytes, upper);
}

inline std::string md5Hex(const void* data, size_t len) {
    return nanoffi::call<std::string>(nano_ffi_digest_md5_hex, std::string_view(static_cast<const char*>(data), len));
}

}  // namespace nanodigest
}  // namespace android
