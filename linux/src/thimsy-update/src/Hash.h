// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The two checksums thimsy-update needs, written fresh: SHA-256 (FIPS 180-4) for the update file's
// images, and the CRC-32 GPT headers and entry arrays carry (IEEE 802.3, reflected, as zlib's
// crc32()). No library: the updater must not depend on anything an update could change under it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace thimsy {
namespace update {

class Sha256 {
 public:
    Sha256() { reset(); }
    void reset();
    void update(const void* data, size_t len);
    // The digest as 64 lower-case hex digits. Ends this hash; reset() starts another.
    std::string hex();

 private:
    void block(const uint8_t* p);

    uint32_t h_[8];
    uint8_t buf_[64];
    size_t used_ = 0;
    uint64_t total_ = 0;
};

// The SHA-256 of a buffer, as hex.
std::string sha256Hex(const void* data, size_t len);

// CRC-32 (IEEE, reflected, initial and final xor 0xffffffff). crc continues an earlier result.
uint32_t crc32(const void* data, size_t len, uint32_t crc = 0);

// True for 64 lower-case hex digits.
bool isSha256Hex(const std::string& s);

}  // namespace update
}  // namespace thimsy
