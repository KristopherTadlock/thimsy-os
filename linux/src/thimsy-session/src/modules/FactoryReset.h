// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// FactoryReset: System Settings > Restore Default Settings (FEATURE-GAPS S-13; DECISIONS.md
// CU-SESSION-SYS; owner question OQ-RESET, answered with its recommendation by OA-83).
//
//   factory-reset   writes /storage/.factory-reset (durably) and reboots
//
// S00base, at the next boot and before any service reads a setting, erases the data partition's
// settings and state (/storage/.config: Thimsy's settings, Wi-Fi networks, Bluetooth pairings, SSH,
// Nano's state, RetroArch's configuration; and /storage/emulated/0, Android's internal storage)
// and keeps the games drive, as Android's reset erases userdata and keeps the microSD card. The
// first-boot tree and the default settings are then made again (S00base, S01props). The flag is
// removed last, so a power cut during the erase erases again at the next boot; it is removed after one
// full pass even when a name could not be erased, and S00base drops an order it does not know, so no
// order waits for a later boot (CU-FIRST-IMAGE-4).
//
// Refused while /storage is not the data partition (a tmpfs boot keeps nothing, so the flag would
// vanish and the reset would quietly do nothing).
#pragma once

#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace factoryreset {

constexpr const char* kFlag = "/storage/.factory-reset";
// The flag's text: S00base's RESET_ORDER. An earlier version's order ("1") is dropped, not carried out.
constexpr const char* kOrder = "erase-2\n";

// Makes the flag at `path`, durably. A full data partition (nothing on it is reserved for root) has no
// room for a file's text, and that is when a player may well want the reset: the flag is then a link
// whose target is the order, which ext4 keeps in the link itself. False with *err set when neither works.
bool writeFlag(const std::string& path, std::string* err);

// The filesystem type /proc/mounts gives for the mount point, or "" when it is not listed.
std::string mountType(const std::string& procMounts, const std::string& mountPoint);

}  // namespace factoryreset

std::unique_ptr<Module> makeFactoryResetModule();

}  // namespace session
}  // namespace thimsy
