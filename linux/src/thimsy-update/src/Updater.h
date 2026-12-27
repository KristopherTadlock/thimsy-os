// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// System Update on the card (linux/docs/update.md; DECISIONS.md CU-UPDATER): the A/B update of
// linux_handheld_plan.md 5.2, written anew (FlipBase's gptslot and mkupdate.py are BaseOS's files).
//
// The card's uboot, boot and root entries each sit in a pair of equal halves tiled from 8 MiB
// (IMPLEMENTATION.md E.6, gpt_check's tiling rule): the entry names one half, the other is spare.
//
//   apply   checks the update file against this unit, writes each image into its spare half while
//           hashing it, reads every half back and compares, then names the new halves in entries 7
//           to 9 (uboot_next, boot_next, root_next) and writes the record: a trial of three boots.
//           Entries 1 to 3 are not touched, so the card still boots the system it has.
//   (boot)  boot.cmd finds the trial in the record, takes one of its boots and boots boot_next with
//           root=PARTUUID of root_next and thimsy.slot=next; after three it marks the record failed
//           and boots entries 1 to 3 as before.
//   commit  at Nano's first frame on a trial boot (the session's Update module): entries 2 and 3
//           (and 1, see below) take the new halves' ranges, entries 7 to 9 go, the record is
//           cleared. From then on the new system is the card's.
//   settle  at Nano's first frame on any other boot: a failed or abandoned trial is cleared, and
//           sys.thimsy.update.result says the update was rolled back.
//
// U-Boot itself: the SPL may load u-boot.itb from the entry named uboot or from a fixed sector.
// Until Phase 0 says which (kSplFollowsUbootEntry, check U1), a new U-Boot is written to the uboot
// spare and copied over the running one at commit, after the new kernel and root proved they
// boot; an unchanged U-Boot is not written at all.
//
// Pure apart from the files it is given (Options), so tests/updater_test.cpp runs every step on an
// image file with a fake GPT under a temporary root.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "Gpt.h"
#include "Record.h"
#include "UpdateFile.h"

namespace thimsy {
namespace update {

// The layout (IMPLEMENTATION.md E.6): the slotted regions are tiled from 8 MiB.
constexpr uint64_t kLayoutBaseBytes = 8ull << 20;
// The record's sector: the last sector before the first slotted region, inside the idbloader's
// reserved area, which the idbloader never fills (22-uboot.sh caps it at 16320 sectors from sector
// 64, and the RK3566 idbloader is far smaller). boot.cmd reads and writes the same sector
// (3fff); tests/fixtures/trial.txt holds both to it.
// TODO(Phase 0, check U2 in linux/docs/update.md): the bootrom, the SPL and U-Boot never read or
// write sector 16383, and boot.cmd's "mmc write" there works on the SD slot.
constexpr uint64_t kRecordOffset = kLayoutBaseBytes - kRecordBytes;
// Whether the SPL follows the uboot entry (true) or loads u-boot.itb from sector 16384 whatever
// the entry says (false).
// TODO(Phase 0, check U1 in linux/docs/update.md): read the rk3566 SPL's
// CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_USE_PARTITION(_NAME) and try a flipped uboot entry on the ARC.
constexpr bool kSplFollowsUbootEntry = false;

// The entries an apply fills, and their names.
constexpr size_t kUbootNextEntry = 7;
constexpr size_t kBootNextEntry = 8;
constexpr size_t kRootNextEntry = 9;

// The regions an update replaces, in the card's order.
extern const char* const kRegions[3];   // "uboot", "boot", "root"

// One slotted region: the entry, its pair's start, its size and the half that is spare.
struct Slot {
    std::string name;
    size_t entry = 0;           // the entry that names the active half (1 to 3)
    uint64_t pairFirst = 0;     // LBA of the pair's first half
    uint64_t sectors = 0;       // one half
    uint64_t activeFirst = 0;
    uint64_t spareFirst = 0;
    bool activeIsSecond() const { return activeFirst != pairFirst; }
};

// The three slots from the table. False with *err ("layout: ...") when the card does not have the
// A/B layout: a missing entry, an entry that is in neither half of its pair, or data inside a pair.
bool computeSlots(const Gpt& gpt, std::vector<Slot>* out, std::string* err);

struct Options {
    std::string root;      // prefix for /run, /sys and /proc ("" on a unit; the tests' temp dir)
    std::string disk;      // the boot card's whole-disk node; "" reads /run/thimsy/bootdisk
    std::string device;    // ro.thimsy.device.id
    std::string family;    // ro.thimsy.family
    bool splFollowsUbootEntry = kSplFollowsUbootEntry;
    size_t chunk = 1u << 20;   // bytes per read and write
    // Progress: a state ("checking", "writing", "verifying", "ready", "committing") and 0 to 100.
    std::function<void(const std::string& state, int percent)> progress;
    // A line for the log.
    std::function<void(const std::string& line)> log;
};

struct Outcome {
    bool ok = false;
    // A short reason when not ok (linux/docs/update.md lists them; Nano's Linux Updater turns each
    // into a sentence): nofile, format, damaged, device, family, signature, nodisk, emmc, layout,
    // busy, space, io, readback. Done steps: "none" (nothing to do), "installed", "rolled-back".
    std::string reason;
    std::string detail;    // for the log
    std::string version;   // the update's version, when known
};

// Reads the update file's manifest and checks it against the unit (device, family, signature).
// With hashImages, also reads every image and compares its SHA-256 (thimsy-update check).
Outcome check(const Options& o, const std::string& file, bool hashImages, Manifest* manifest = nullptr);
Outcome apply(const Options& o, const std::string& file);
Outcome commit(const Options& o);
Outcome settle(const Options& o);
// Key=value lines about the card: the slots, the next entries, the record.
std::string status(const Options& o);

// Helpers the module and the tests share.
bool bootedTrial(const std::string& cmdline);   // "thimsy.slot=next" is on the command line

}  // namespace update
}  // namespace thimsy
