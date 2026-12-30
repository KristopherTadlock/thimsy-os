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

// The Linux platform's Volumes (docs/linux/IMPLEMENTATION.md B.6, G7-volumes). thimsy-session owns
// the drives and lists them in /run/thimsy/volumes.json (linux/docs/session.md is the contract),
// bumping sys.thimsy.volumes.serial after each write. This reads that file, again only after the
// key changed, and answers NanoPlatform.h's questions from it, not from /storage's folders: on
// Linux /storage/<id> is a permanent folder on the data partition, there whether the drive is in
// or not, and /storage also holds the data partition's own folders.
//
// A drive counts as in only while its state is "mounted" and its path is a mount (plan 7.3: its
// st_dev differs from /storage's), so a list the session has not yet rewritten after a card was
// pulled is not believed. An id that is not shaped like a volume id (XXXX-XXXX or a UUID) is no
// drive the session can list, so present() and absent() ask the filesystem for it, as Android does.
//
// ext2/3/4 drives (OA-29): Nano runs as `nano` (OA-27), and a drive made on a PC carries the PC
// user's uids. The session mounts it through an idmapped mount, and where it cannot, read-only with
// "ownership": "needs_decision"; such a drive is not writable (cardRoot, writableFolders) until the
// user agrees that Thimsy takes its top folder: requestTakeOwnership() asks the session for that.
// If the user declines, requestKeepReadOnly() tells the session, which keeps that per drive and
// lists the drive as "declined" from then on, so Nano does not ask at every insert (taking it later
// still works). "fs_error" is a drive whose filesystem went read-only by itself (ext4 errors):
// read-only, nothing to ask. The shared prompt that asks the user, and the nanoplat call it will
// use, come with that prompt.
//
// The card emulator files are kept on (W37-storage): rawRoot(id) is the drive's own mount, its
// listed path (/storage/<id>; /mnt/media_rw/<id> only links there); rawMounted(id) is the drive in
// use as above; slotVolumePresent() is an "sd" drive being checked, or listed mounted before its
// folder is a mount, so a launch waits for a card that is on its way; directMountOk() is false, as
// /storage/<id> has no FUSE layer to skip. Nothing here opens a block device (decision I40).
//
// The card emulator files are kept on (CU-CARD-FILES): emulatorCard() is the boot card's games drive
// when Nano can write to it, else cardRoot()'s answer. With slot 2 in use as well, the saves so stay with
// the library's card, whichever slot is listed first.
//
// The default store (G1, CU-ESDE-STORE): bootGamesDrive() and defaultStoreFolder() below name the
// boot card's games drive and its ES-DE folder, which become Nano's store at the first start.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "BootMarks.h"
#include "NanoPlatform.h"

namespace nanolinux {

// One entry of volumes.json's "volumes" (the fields Nano uses).
struct VolumeEntry {
    std::string id;
    std::string state;
    std::string path;
    std::string mediaRw;
    std::string fs;
    std::string label;
    std::string kind;
    bool bootDisk = false;
    bool readOnly = false;
    std::string ownership;   // ext2/3/4 only: "nano", "idmapped", "needs_decision", "declined",
                             // "fs_error"; else ""
};

// Parses volumes.json's text. false, with *err set, on a syntax error, a version other than 1 or
// a member of the wrong type; members it does not know are ignored.
bool parseVolumesJson(std::string_view text, std::vector<VolumeEntry>* out, std::string* err);

// "XXXX-XXXX" (hex, either case) or a dashed UUID: the ids the session gives drives.
bool looksLikeVolumeId(const std::string& id);

// A mounted drive the session left read-only until the user decides whether Thimsy may take its
// top folder (OA-29).
bool needsOwnershipDecision(const VolumeEntry& v);

// A mounted drive the session keeps read-only for Nano: a decision pending, declined, or a
// filesystem error.
bool readOnlyForNano(const VolumeEntry& v);

// The thimsy-session request that takes drive `id`'s top folder for Nano, "take-ownership:<id>"
// (linux/docs/session.md); "" when `id` is not shaped like a volume id.
std::string takeOwnershipVerb(const std::string& id);

// The user agreed: asks thimsy-session to chown drive `id`'s top folder to `nano` and mount it
// writable. The request goes through `sessionRequest` (by default controlkeys::sessionRequest, the
// one sequence every request of Nano's shares); the answer comes in sys.thimsy.session.done, and the
// drive's new "ownership" in volumes.json. false, with nothing written, for an id that is not a
// volume id.
bool requestTakeOwnership(const std::string& id,
                          const std::function<void(const std::string& verb)>& sessionRequest = nullptr);

// The thimsy-session request that records the user's "no" for drive `id`, "keep-read-only:<id>";
// "" when `id` is not shaped like a volume id.
std::string keepReadOnlyVerb(const std::string& id);

// The user declined: asks thimsy-session to keep drive `id` read-only and not to list it as
// needing a decision again ("ownership" becomes "declined"). As requestTakeOwnership otherwise.
bool requestKeepReadOnly(const std::string& id,
                         const std::function<void(const std::string& verb)>& sessionRequest = nullptr);

// --- The default store (G1; CU-ESDE-STORE) -------------------------------------------------------
// Nano's store (the ES-DE folder) goes on the boot card's games drive at the first start, when none
// is set: LIBRARY-FORMAT.md section 9's default-store hook, decision I44 (the boot card's games
// drive is the default library). StorePaths.cpp's defaultStoreDir() asks it; the shared
// esdeStoreTick (NanoEsdeStore.cpp) then sets the store as esdeUseCard does.

// Of `list`, the boot card's games drive Nano can use: on the boot disk, "mounted", in use
// (`inUse`: its folder is a mount), not read-only, and not held read-only for Nano (OA-29). The first
// by path when there are several; "" when there is none. Never a drive of another card or USB drive:
// slot 2's card is the user's choice, not the default (G17, PCFG-A).
std::string bootGamesDriveIn(const std::vector<VolumeEntry>& list,
                             const std::function<bool(const std::string& path)>& inUse);

// What the folder browser opens on (Volumes::browseRoots, CU-FOLDERS-1): the boot card's games drive, then
// every other mounted drive by path, read-only ones too. Without a games drive that Nano can write to,
// internal storage comes first in its place.
std::vector<std::string> browseRootsIn(const std::vector<VolumeEntry>& list,
                                       const std::function<bool(const std::string& path)>& inUse);

// The boot card's games drive in `volumes` (Linux's, made by makeVolumes): its path when Nano can
// write to it, else "" (no such drive, being checked, pulled, read-only, or `volumes` is another
// platform's).
std::string bootGamesDrive(nanoplat::Volumes& volumes);

// <bootGamesDrive(volumes)>/ES-DE, made (mode 0775) when it is missing: the default store. "" when
// there is no such drive, or the folder is not there and cannot be made (a file in its place). Only
// ever under a drive that is in use, so never on the data partition (G12).
std::string defaultStoreFolder(nanoplat::Volumes& volumes);

// --- Drives settled (ROM seeding's readiness on Linux; the EmulatorPaths seam's romSeedReady) -----

// No drive of `list` is still on its way: none is being checked ("checking"), and none is listed
// "mounted" before its folder is a mount (`inUse` false). A drive that failed, was ejected, is a
// clone or is unsupported will not mount by itself, so it holds nothing up; an empty list is settled.
bool drivesSettledIn(const std::vector<VolumeEntry>& list, const std::function<bool(const VolumeEntry&)>& inUse);

// The boot's first drive scan (review round 2, S1). The session's list says nothing about the drives
// until the deferred services have run: thimsy-session writes an empty list at its start, the drives
// that were in at boot are announced to it only by D10cards, after Nano's first frame, and on a first
// boot D60firstboot makes the games drive later still. The exact signal is the session's key
// sys.thimsy.boot.deferred_done: the session sets it when it reaps rcD, after it has read the
// uevents that were waiting -- D60firstboot's announcement of the new games drive among them -- so
// the list already holds what they announced. rcD's own deferred-done breadcrumb (in
// /run/thimsy/boot, with deferred-start before the first deferred script; lib.sh's thimsy_mark,
// stamped with the seconds since boot) is written before the session's loop has read that event,
// so it alone does not count. With the games drive there already, the session says so by its own key
// (VolumesOptions' drivesScannedKey) once D10cards' announcements are read, and rcD's later scripts,
// which wait for the menu, are not waited for; the breadcrumbs remain for the give-up. They stay for the
// boot, so a later Nano finds them there; a session started again scans by itself and sets the
// key only once the breadcrumb is there (or an earlier session already set it), watching for it
// while an earlier session's rcD may still be running.
// DeferredMarks, readDeferredMarks, kDeferredGiveUpSec and firstScanDoneIn (the first scan has
// happened, or will not be waited for) are BootMarks.h's: the setup wizard's installing step waits
// for the same signal (SetupInstall, parity-01).

// The first scan has happened (firstScanDoneIn, from VolumesOptions' bootMarksDir), the session's
// list could be read (the newest, as every answer here) and drivesSettledIn says so. false while
// volumes.json is missing or unreadable (the session writes its first list before Nano starts), and
// for another platform's `volumes`.
bool drivesSettled(nanoplat::Volumes& volumes);

// How often drive `id` has come in, as far as the lists read here show: one more each time it is
// listed "mounted" and was not in the list read before. A card taken out and put back has its old
// folder and mostly its old device number (st_dev), so only this tells that it was away. 0 for a
// drive never seen mounted, and for another platform's `volumes`.
unsigned timesMounted(nanoplat::Volumes& volumes, const std::string& id);

struct VolumesOptions {
    std::string file = "/run/thimsy/volumes.json";
    std::string serialKey = "sys.thimsy.volumes.serial";   // watched through the property store
    std::string storageDir = "/storage";
    // Whether `path`, a mounted drive's folder, really is a mount: by default its st_dev differs
    // from storageDir's. Tests replace it.
    std::function<bool(const std::string& path)> isMount;
    // rcD's breadcrumbs (BootMarks.h's DeferredMarks), and the seconds since boot they are stamped with: by
    // default CLOCK_BOOTTIME, the clock /proc/uptime shows. Tests replace both.
    std::string bootMarksDir = thimsy::bootmarks::kDir;
    std::function<double()> uptime;
    // The session's deferred-done key (DeferredMarks' sessionDone), read through the property
    // store by default. Tests replace it.
    // The session's word that its list holds the drives that were in at boot, sooner than rcD's end when
    // the boot card has its games drive (boot_marks.h's kDrivesScannedKey; BOOT-1500). Either key will do.
    std::string deferredDoneKey = thimsy::bootmarks::kDeferredDoneKey;
    std::string drivesScannedKey = thimsy::bootmarks::kDrivesScannedKey;
    std::function<bool()> sessionDeferredDone;
};

std::unique_ptr<nanoplat::Volumes> makeVolumes(VolumesOptions options = VolumesOptions());

}  // namespace nanolinux
