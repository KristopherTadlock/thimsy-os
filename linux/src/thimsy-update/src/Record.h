// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The update record: one 512-byte sector, kept twice on the boot card, that thimsy-update, the start
// system (thimsy-start) and U-Boot's boot script (board/<family>/uboot/boot.cmd) share. It says what
// the next start does, how often that may still be tried and what follows when the tries are used up
// (linux/docs/update.md, "The record"). Little-endian u32 words, so boot.cmd reads them with
// setexpr.l and writes them with mw.l:
//
//   +0   magic   "THIM" (0x4d494854), +4 "UPD2" (0x32445055)
//   +8   go      0 the card's system; 1 the new kernel (boot_next) with the card's system; 2 the
//                start system in the card's boot half
//   +12  tries   starts of that kind left; U-Boot takes one before each
//   +16  nonce   a random number; U-Boot hands it to the start system, which so knows its card
//   +20  else    go once the tries are used up, or cannot be counted: 0 or 2
//   +24  step    where the update is (Step), +28 result, +32 reason (Result, Reason: for the notice)
//   +36  attempts of writing the system, +40 good starts of the new one, +44 flags
//   +48  the first sector of the old boot half, +52 of the new one
//   +64  sizes in bytes, u64: system.bak (the old system), system.new, the new system, the new boot image
//   +96  their SHA-256s, 32 bytes each, in the same order
//   +224 the old version, +272 the new one (48 bytes each, NUL padded), +320 the language (8), +328 the
//        kernel's boot_id when the update was prepared (40)
//   +504 CRC-32 of bytes 0 to 503, high byte first; +508 the same CRC, low byte first
//
// The CRC is there in both byte orders because U-Boot's "crc32 ADDR LEN DEST" stores it in the one or
// the other, by its configuration; boot.cmd takes the word that matches what its own command stored,
// and writes what its command stored into both. A reader here takes either word in either order.
//
// Two copies, and the order they are written in, are what a power cut cannot spoil: first the copy
// that is not in use (the reader takes A when it is good, else B), flushed and read back, then the
// other. So one good copy is on the card at every moment, and what a start reads is the old record or
// the new one.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Disk.h"

namespace thimsy {
namespace update {

constexpr uint32_t kRecordMagic0 = 0x4d494854;   // "THIM"
constexpr uint32_t kRecordMagic1 = 0x32445055;   // "UPD2"
constexpr uint32_t kRecordBytes = 512;
constexpr uint32_t kRecordCrcBytes = 504;   // what the CRC covers
// Copy A is the last sector before the uboot entry (8 MiB), copy B the last one of the 2 MiB before
// that: both in the first loader's reserved area, far behind its end (22-uboot.sh keeps it clear), and
// not in one erase block of the card. boot.cmd has them as 3fff and 2fff; tests/fixtures/trial.txt
// holds both sides to it.
constexpr uint64_t kRecordOffsetA = (8ull << 20) - kRecordBytes;
constexpr uint64_t kRecordOffsetB = (6ull << 20) - kRecordBytes;
// Starts of the new system, and of the start system before it has begun, that U-Boot gives.
constexpr uint32_t kTrialBoots = 3;

enum class Step : uint32_t { Idle = 0, Ready = 1, Writing = 2, Trial = 3, Restoring = 4 };
enum class Result : uint32_t { None = 0, Installed = 1, RolledBack = 2, NotInstalled = 3 };
// Why (for the log; the notice only needs the result).
enum class Reason : uint32_t {
    None = 0,
    TrialFailed = 1,    // three starts of the new system without the menu
    FilesChanged = 2,   // system.new or system.bak is not what was prepared
    NeverStarted = 3,   // the start system did not come up
    WriteFailed = 4,    // writing the new system failed five times
};

enum RecordFlags : uint32_t {
    kFlagBackup = 1u << 0,    // system.bak holds the old system
    kFlagWhole = 1u << 1,     // system.new needs no block of the old system
    kFlagRetried = 1u << 2,   // without a backup: the new system had its second three starts
    kFlagFilesLeft = 1u << 3,   // idle, and system.bak or system.new may still be on the games drive
    kFlagRewritten = 1u << 4,   // the last way out wrote the new system once more after its starts had failed
};

struct Record {
    uint32_t go = 0, tries = 0, nonce = 0, otherwise = 0;
    Step step = Step::Idle;
    Result result = Result::None;
    Reason reason = Reason::None;
    uint32_t attempts = 0, good = 0, flags = 0;
    uint32_t oldHalf = 0, newHalf = 0;   // LBAs
    uint64_t bakSize = 0, newSize = 0, rootSize = 0, bootSize = 0;
    std::string bakSha, newSha, rootSha, bootSha;   // 64 hex digits, "" for none
    std::string fromVersion, version, language, bootId;

    std::vector<uint8_t> encode() const;
    // False for a sector that is no record: no magic, a wrong CRC, an unknown go or step.
    static bool decode(const uint8_t* sector, size_t len, Record* out);

    // The record for a step (docs/update.md, "The steps"): go, tries and otherwise are set with it.
    void enter(Step s);
};

// Both copies as the card has them.
struct RecordPair {
    bool goodA = false, goodB = false;
    bool same = false;   // both good and equal, byte for byte
    Record value;        // what a reader takes: A when good, else B, else an idle record
    bool any() const { return goodA || goodB; }
};

bool readRecords(const Disk& disk, RecordPair* out, std::string* err);
// Writes both copies in the order above. False with *err when either could not be written or read back.
bool writeRecords(Disk& disk, const Record& r, std::string* err);

const char* stepName(Step s);

}  // namespace update
}  // namespace thimsy
