// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// What a launched game or app sees of the files (ROOT-ORDERS-2; linux/docs/session.md, "Launches").
//
// Games run as `game` and apps as `app` (core/Accounts.h), while everything Nano, the scraper, MTP
// and Syncthing write is nano's. Neither side should have to care: a save the game writes must be
// Nano's to back up, and a ROM the user copied over USB must be the game's to rename. So the owners
// on the disk do not change, and each launch gets, in its own mount namespace, a view of the shared
// folders in which nano's files are its own (an idmapped mount: uid 1000 on the disk is the launch's
// uid in the view, and what the launch makes is stored as 1000).
//
// Only the folders listed here are writable. Everything else of /storage keeps its owner and its mode
// for the launch: read where others may read. The config folder, which holds the settings, the
// passwords and the emulator definitions root acts on, is covered.
//
// This file is the plan (pure); io/LaunchViews.h carries it out.
#pragma once

#include <sys/types.h>

#include <string>
#include <vector>

#include "core/VolumePolicy.h"

namespace thimsy {
namespace session {

constexpr const char* kStorageDir = "/storage";
// Nano's config folder (S00base's THIMSY_CONFIG), covered in every launch.
constexpr const char* kConfigFolder = "/storage/.config/thimsy";
constexpr const char* kUserEmulatorFolder = "/storage/.config/thimsy/emulators";
// The caches of Nano and its helpers, which every launch sees read-only.
constexpr const char* kNanoCacheFolder = "/storage/.cache/thimsy";
constexpr const char* kSyncthingHome = "/storage/.config/thimsy/syncthing";
constexpr const char* kInternalStorage = "/storage/emulated/0";
// The ports: a folder of the games drive (core/PortsFolder.h), or a plain one.
constexpr const char* kPortsFolder = "/storage/ports";
// PortMaster's own definition (mods/emulators/portmaster-gui.json).
constexpr const char* kPortMasterDefinition = "portmaster-gui";
// Pocket Native's definition (mods/emulators/pocket-native.json) and, under a drive, the folder its
// translated games are in: a title.so each, which it loads with dlopen (CU-POCKET-NATIVE-4).
constexpr const char* kPocketNativeDefinition = "pocket-native";
constexpr const char* kPocketNativeGames = "emulator_config/pocket-native/games";
// The launch users' own /tmp folders: <kLaunchTmpRoot>/<uid>, bound over /tmp. One for each user, not
// for each launch: a kept game and a switch go on sharing it.
constexpr const char* kLaunchTmpRoot = "/run/thimsy-tmp";
// The bus's machine id, which dbus-run-session (the browser's start) reads.
constexpr const char* kBusIdFolder = "/tmp/dbus";
constexpr const char* kZoneInfo = "/usr/share/zoneinfo/";
constexpr const char* kZoneUtc = "/usr/share/zoneinfo/Etc/UTC";

enum class ViewAccess {
    ReadWrite,   // nano's files are the launch's own
    ReadOnly,    // the same, and nothing can be changed
    Hidden,      // an empty read-only folder in its place
};
const char* toString(ViewAccess a);

// Whether programs run from a view, where the folder's own mount does not decide it.
enum class ViewExec {
    AsMounted,
    Yes,   // though the folder's own mount lets none run (CU-PORTS-FOLDERS-3)
    No,
};

struct LaunchView {
    std::string path;
    ViewAccess access = ViewAccess::ReadWrite;
    mode_t makeMode = 0755;   // when the folder is missing it is made, nano's, with this mode
    ViewExec exec = ViewExec::AsMounted;
};

struct LaunchViewPlan {
    uid_t uid = 0;
    gid_t gid = 0;
    std::vector<LaunchView> views;   // in the order they are mounted: a parent before its children
    std::string emulatorId;          // the launch's own user definition, whose folder it may use; "" for none
    std::string emulatorHome;        // that definition's own settings folder (userEmulatorHome); "" for none
    std::string home;                // a folder directly in kConfigFolder that the cover shows; "" for none
    bool noexec = false;             // no program runs from any view
    std::string driveExec;           // a folder of each writable drive programs run from; "" for none
    bool coverSystem = false;        // hide what of the system's is on the drives (io/DriveCovers.h)
};

// The standalone emulators' and RetroArch's config folders (S00base's first_boot_tree makes the same
// ones; linux/tests/test_launch_views.py compares the two).
const std::vector<std::string>& emulatorConfigFolders();

// HOME and the cache folder of Nano and what runs as Nano: the overlay, the rescue, the scraper, the
// shader compiler. Init gives the session HOME=/, which is read-only: Mesa kept no shader cache and
// Nano looked for RetroArch's files in //.config. The caches are not in ~/.cache itself, which a
// game can write: Mesa loads what it finds there, and a game must not choose what Nano loads.
// root: the test root, "" on a device.
std::vector<std::string> nanoHomeEnvironment(const std::string& root);

// The plan for a launch of this kind. userDefinition: the definition is the user's own (from
// kUserEmulatorFolder), so its program folder there is opened to it. False for an unknown kind.
bool planLaunchViews(const std::string& kind, const std::string& definition, bool userDefinition,
                     LaunchViewPlan* plan);

// The settings folder a launch of the user's own definition may write, from the definition's config.home:
// a folder directly in /storage/.config that is not Nano's, not hidden and not in emulatorConfigFolders().
// /storage/.config is root's, so without it such a program could keep neither settings nor saves there.
// One that is there and is not nano's is given to nano first (io/LaunchViews.cpp).
// "" for any other path: those in .local, in ports or on a drive are a launch's already.
std::string userEmulatorHome(const std::string& configHome);

// The Syncthing daemon's (ROOT-ORDERS-9): what it syncs (internal storage, the ports, the emulators'
// saves in .local, the drives) and its own home, as its own user. No program runs from any of it.
LaunchViewPlan planSyncthingViews();

// One line of an id map: the id on the disk, and the id the launch sees it as.
struct IdLine {
    unsigned onDisk = 0;
    unsigned inView = 0;
};
// The maps for files whose owner on the disk is ownerUid:ownerGid (nano's 1000:1000 but for an ext
// drive made elsewhere): that owner is the launch. Group library stays itself, as a FAT drive's files
// carry it and the kernel lets nobody write a file whose group has no line in the map. For the same
// reason nano's group stays itself on a drive of another group (a PC user's 1000:100, or 1000:0 after
// `chown 1000`): what Nano and File Transfer make there is 1000:1000. Nothing else is mapped, so
// root's files belong to nobody in the view and cannot be changed.
std::vector<IdLine> viewUidMap(const LaunchViewPlan& plan, unsigned ownerUid);
std::vector<IdLine> viewGidMap(const LaunchViewPlan& plan, unsigned ownerGid);
// The map file's text.
std::string idMapText(const std::vector<IdLine>& lines);

// A drive a launch gets a view of.
struct LaunchDrive {
    std::string path;     // /storage/<id>
    std::string device;   // /dev/sda1
    std::string fs;
    bool readOnly = false;
    // The session mounted it idmapped already (an ext drive made elsewhere, io/Idmap.h): a mount
    // cannot be mapped twice, so the view is made from a second mount of the device.
    bool mapped = false;
};
// The drives mounted directly under /storage, from mountinfo: ext2/3/4, vfat, exfat and ntfs. The topmost
// mount at a path counts. A folder the plan has a view of is not a drive, whatever is mounted there:
// the ports are a folder of a drive, and a drive's view lets no program run.
// Network shares are not here: they are open to group library as they are.
std::vector<LaunchDrive> launchDrives(const std::vector<MountInfo>& mounts, const LaunchViewPlan& plan);

// The time zone link of the covered config folder, from the original link's target: the target when it
// is a clean path to a zone file, else UTC. "" (missing, not a link) gives UTC too.
std::string launchZoneTarget(const std::string& target);

}  // namespace session
}  // namespace thimsy
