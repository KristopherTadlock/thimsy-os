// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// CardNotice: tells the player why a card or USB drive shows nothing when its partition table is the
// reason. The kernel then shows partitions of an earlier use of the card, none of which the session mounts
// (REFACTORING-197), and only the session's log said so.
//
// volumes.json names such disks ("wrong_table"; VolumeManager::wrongTableDisks has the rule). At each
// sys.thimsy.volumes.serial the module waits until the list has been still for 2 s, as a card's partitions
// are announced one by one, and then writes one wrong_table notice for Nano's shared banner (Battery.h has
// the format) when a disk is there that it has not told of. A disk is told of once while it is in: the
// disks are kept in /run/thimsy/session, so a session started again does not repeat it, and one that has
// gone from the list is forgotten, so putting the card in again says it again.
//
// The cards that are in at boot are found about when the home comes up. The notice is therefore one of
// those the home also shows when it finds them at its first look (nanoprompt::startNotice). One that no
// Nano has shown by the time its card is out is taken back, so no home says it later with no card in.
//
// The same for an NTFS drive that is mounted read-only for what Windows left on it (CU-DRIVERS-4;
// volumes.json "read_only_why"): games save nothing on it, and the player can only guess why. One notice
// for each reason. With a wrong_table one to say as well, it comes when that one's time is over.
#pragma once

#include <memory>

#include "core/Module.h"

namespace thimsy {
namespace session {
namespace cardnotice {

constexpr const char* kNotice = "wrong_table";   // Nano's kWrongTableKey (nano/NanoPrompt.h)
constexpr const char* kUncleanNotice = "drive_unclean";         // Nano's kDriveUncleanKey
constexpr const char* kHibernatedNotice = "drive_hibernated";   // Nano's kDriveHibernatedKey
constexpr const char* kReadOnlyToldFile = "/run/thimsy/session/read-only-told";   // "<device> <why>", a line each
constexpr const char* kToldFile = "/run/thimsy/session/wrong-table-told";   // the disks told of, a line each
constexpr const char* kShownKey = "sys.gammaos.prompt.toast_start";   // the last such notice Nano showed
constexpr Ms kStillMs = 2000;
constexpr Ms kShownMs = 10000;   // the longest Nano shows a banner

}  // namespace cardnotice

std::unique_ptr<Module> makeCardNoticeModule();

}  // namespace session
}  // namespace thimsy
