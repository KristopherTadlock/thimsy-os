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

// A streaming MD5 or SHA-1 over libcrypto's EVP interface, which BoringSSL (Android) and OpenSSL 3
// (Linux) both keep. OpenSSL 3 deprecates MD5_Init/SHA1_Init and their kin, so the BIOS catalogue,
// the button map's ROM hashes and the N64 ROM check use this instead (CU-W40-A3-4).
#pragma once

#include <openssl/evp.h>

#include <cstddef>
#include <string>

namespace android {
namespace nanodigest {

class Digest {
 public:
    explicit Digest(const EVP_MD* md) : mCtx(EVP_MD_CTX_new()) {
        if (mCtx != nullptr && EVP_DigestInit_ex(mCtx, md, nullptr) != 1) drop();
    }
    ~Digest() { drop(); }
    Digest(const Digest&) = delete;
    Digest& operator=(const Digest&) = delete;

    void update(const void* data, size_t len) {
        if (mCtx != nullptr && EVP_DigestUpdate(mCtx, data, len) != 1) drop();
    }
    // The digest's bytes, or an empty string if libcrypto failed at any step. The digest is spent.
    std::string finish() {
        unsigned char d[EVP_MAX_MD_SIZE];
        unsigned int n = 0;
        const bool ok = mCtx != nullptr && EVP_DigestFinal_ex(mCtx, d, &n) == 1;
        drop();
        return ok ? std::string(reinterpret_cast<const char*>(d), n) : std::string();
    }

 private:
    void drop() {
        EVP_MD_CTX_free(mCtx);   // takes nullptr
        mCtx = nullptr;
    }
    EVP_MD_CTX* mCtx;
};

// The bytes as two hex digits each: lower case, or upper with upper set.
inline std::string toHex(const std::string& bytes, bool upper = false) {
    static const char kLower[] = "0123456789abcdef", kUpper[] = "0123456789ABCDEF";
    const char* digits = upper ? kUpper : kLower;
    std::string out;
    out.reserve(bytes.size() * 2);
    for (unsigned char b : bytes) {
        out += digits[b >> 4];
        out += digits[b & 15];
    }
    return out;
}

inline std::string md5Hex(const void* data, size_t len) {
    Digest d(EVP_md5());
    d.update(data, len);
    return toHex(d.finish());
}

}  // namespace nanodigest
}  // namespace android
