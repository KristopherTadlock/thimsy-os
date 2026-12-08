// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The update record: one 512-byte sector on the boot card that thimsy-update and the boot script
// (board/<family>/uboot/boot.cmd) share, so U-Boot can count the new system's boots and fall back
// to the old one after three that never reached Nano's first frame (linux/docs/update.md, "The
// record"). Little-endian u32 words, so boot.cmd reads them with setexpr.l and writes them with
// mw.l:
//
//   +0   magic   "THIM" (0x4d494854)
//   +4   magic   "UPDT" (0x54445055)
//   +8   state   0 none, 1 trial (boot the halves named *_next), 2 failed (U-Boot gave up)
//   +12  tries   boots of the new system left; U-Boot takes one before each
//   +16  format  1
//   +20  flags   bit 0: uboot_next holds a new U-Boot; bit 1: boot; bit 2: root
//   +24  check   state ^ tries ^ 0xa5a5a5a5 (what U-Boot can compute; a torn or stray sector fails)
//   +28  0
//   +32  version the update's version, NUL-padded (64 bytes; for the messages only)
//   +96  boot id the kernel's boot_id when thimsy-update wrote the trial, NUL-padded (40 bytes), so
//        a later start of the session in that same boot never mistakes it for a stale record
//   rest 0
//
// No CRC: U-Boot changes state and tries in place and has no CRC it could store little-endian, so
// the check word guards the two fields it writes, and the magic the rest.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace thimsy {
namespace update {

constexpr uint32_t kRecordMagic0 = 0x4d494854;   // "THIM"
constexpr uint32_t kRecordMagic1 = 0x54445055;   // "UPDT"
constexpr uint32_t kRecordCheckXor = 0xa5a5a5a5;
constexpr uint32_t kRecordFormat = 1;
constexpr uint32_t kRecordBytes = 512;
// Boots the new system gets before U-Boot falls back (linux_handheld_plan.md 5.2: "rollback after
// three failed boots").
constexpr uint32_t kTrialBoots = 3;

enum class RecordState : uint32_t { None = 0, Trial = 1, Failed = 2 };

enum RecordFlags : uint32_t { kFlagUboot = 1u << 0, kFlagBoot = 1u << 1, kFlagRoot = 1u << 2 };

struct Record {
    RecordState state = RecordState::None;
    uint32_t tries = 0;
    uint32_t flags = 0;
    std::string version;
    std::string bootId;

    // The sector's bytes (kRecordBytes).
    std::vector<uint8_t> encode() const;
    // False for a sector that is not a record (no magic, a bad check word, an unknown format or
    // state): the card then has no update pending, whatever the sector holds.
    static bool decode(const uint8_t* sector, size_t len, Record* out);
};

}  // namespace update
}  // namespace thimsy
