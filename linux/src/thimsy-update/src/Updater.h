// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// System Update on the running device (linux/docs/update.md; DECISIONS.md CU-ONE-COPY). The card has one
// copy of the system, which is running and so cannot be written; its boot half (the kernel and the start
// system) is there twice.
//
//   apply     checks the update file against this device, copies the system to system.bak on the games
//             drive and puts what makes the new one into system.new beside it, reads both back, fills the
//             boot half that is not in use, and writes the record: the next start is the start system's
//   (start)   the start system writes the new system and gives it three starts (Starter.h)
//   commit    on a start on trial that has proved itself: the new boot half becomes the card's, the record is
//             cleared and the two files go
//   programs  copies programs the user wants back from an update file (docs/programs.md, 6.5)
//   settle    at the menu of any other start: says how an update ended, and makes the two records, the two
//             partition tables and the drive's folder what they are with no update. Before D60firstboot has
//             finished a new card's table it leaves the table alone
//
// Pure apart from the files it is given (Options), so tests/updater_test.cpp runs every step on an image
// file and cuts the power between any two writes.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "Card.h"
#include "Record.h"
#include "UpdateFile.h"

namespace thimsy {
namespace update {

// Starts of the new system that show the menu before the update is kept.
constexpr uint32_t kGoodStarts = 1;
// The least battery to install with, and how much of the games drive an update leaves free.
constexpr int kApplyBattery = 30;
constexpr uint64_t kDriveSpare = 16ull << 20;

struct Options {
    std::string root;      // prefix for /run, /sys, /proc, /storage and /usr ("" on a unit; the tests' folder)
    std::string disk;      // the boot card's whole-disk node; "" reads /run/thimsy/bootdisk
    std::string games;     // the games drive's folder; "" looks it up in /proc/self/mountinfo
    std::string device;    // ro.thimsy.device.id
    std::string family;    // ro.thimsy.family
    std::string version;   // ro.thimsy.version, the running one's
    std::string language;  // the screen's language, for the start system
    bool withoutBackup = false;   // the user agreed to have no way back
    // Progress: a state ("checking", "writing", "verifying", "ready", "committing"; getPrograms' "copying") and 0 to 100.
    std::function<void(const std::string& state, int percent)> progress;
    std::function<void(const std::string& line)> log;
};

struct Outcome {
    bool ok = false;
    // A short reason when not ok (linux/docs/update.md lists them; Nano's Linux Updater turns each into a
    // sentence): nofile, format, needs, signature, damaged, device, family, layout, loader, start:<version>,
    // nodisk, emmc, busy, reset, battery, nodrive, space:<MB needed>:<MB missing>, nobackup, io, readback.
    // Done steps: "none" (nothing to do), "ready", "installed", "rolled-back", "not-installed"; getPrograms' "done".
    std::string reason;
    std::string detail;    // for the log
    std::string version;   // the update's version, when known
    // commit and settle: done but for the update's files, as the games drive is not mounted yet. A settle
    // once it is deletes them.
    bool filesLeft = false;
};

// Reads the update file's manifest and shape and checks them against the unit. With hashImages, also
// reads the blocks, the boot image and the programs and compares their SHA-256 (thimsy-update check).
Outcome check(const Options& o, const std::string& file, bool hashImages, UpdateFile* out = nullptr);
Outcome apply(const Options& o, const std::string& file);
Outcome commit(const Options& o);
Outcome settle(const Options& o);
// Copies each program of the group ("*": of all) that the running system's list names and the games drive
// does not have, from any update file for this device that has it. "version" when the file has none of them.
Outcome getPrograms(const Options& o, const std::string& file, const std::string& group);
// Key=value lines about the card: the halves, the system, the record's two copies.
std::string status(const Options& o);

bool bootedTrial(const std::string& cmdline);   // "thimsy.slot=next" is on the command line

}  // namespace update
}  // namespace thimsy
