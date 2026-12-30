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

// Linux's share secrets (platform/seams/ShareSecrets.h; SHARES, docs/linux/DECISIONS.md CU-SHARES).
//
// A share's password is kept as its bytes in lowercase hex, without a key, in
// persist.gammaos.share.<n>.pass. The config store keeps persist.* keys in its persist file,
// kSecretStore below (mode 0600: root only; Nano runs as nano and reaches it through the store's
// own access, nanocompat), and libthimsy's isSecretKey keeps the value out of every log ("pass").
// thimsy-session's Shares module reads the same key and decodes the hex itself
// (rust/crates/thimsy-session/src/core/share_mounts.rs, decode_password): the two follow this one
// documented rule, they share no code (I5).
//
// SECRETS (the catch-up's fscrypt store) moves isSecretKey keys to an encrypted file; it changes
// kSecretStore here and nothing else.

#include <string>

#include "platform/seams/ShareSecrets.h"

namespace nanoseam {
namespace sharesecrets {

namespace {

// Where the stored value lives (for the reader of this file; the store finds it itself).
[[maybe_unused]] constexpr const char kSecretStore[] = "/storage/.config/thimsy/persist.props";

constexpr int kMaxShares = 4;   // NanoShareConfig.h's kMaxShares

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

std::string encode(const std::string& plain) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(plain.size() * 2);
    for (char ch : plain) {
        const unsigned char c = static_cast<unsigned char>(ch);
        out.push_back(kHex[c >> 4]);
        out.push_back(kHex[c & 0xF]);
    }
    return out;
}

std::string decode(const std::string& stored) {
    if (stored.size() % 2 != 0) return std::string();
    std::string out;
    out.reserve(stored.size() / 2);
    for (size_t i = 0; i < stored.size(); i += 2) {
        const int hi = hexValue(stored[i]);
        const int lo = hexValue(stored[i + 1]);
        if (hi < 0 || lo < 0) return std::string();
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return out;
}

std::string errorKey(int slot) {
    if (slot < 1 || slot > kMaxShares) return std::string();
    return "sys.gammaos.share." + std::to_string(slot) + ".error";
}

// thimsy-session's Shares module mounts a tmpfs here and each share in it
// (rust/crates/thimsy-session/src/core/share_mounts.rs, SHARES_ROOT).
std::string mountRoot() {
    return "/mnt/shares";
}

}  // namespace sharesecrets
}  // namespace nanoseam
