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

// The EmulatorPaths seam (CU-EMU-DEFS; nano/platform/seams/README.md): where an emulator's files are
// on this platform, for the shared code that reads or writes them. The firmware's answers are the
// Android constants the shared code used before, moved here verbatim (platform/firmware/
// EmulatorPaths.cpp); Linux's come from the emulator definitions (NanoEmuDefs.h) and the Linux
// layout (LIBRARY-FORMAT.md 4.15 to 4.19; platform/linux/EmulatorPaths.cpp); the host's are the
// firmware's (platform/host/EmulatorPaths.cpp).
//
// Every function may be called from any thread. None blocks for long: the Linux answers read the
// definitions once per process (at the first call) and a property, never per frame.
#pragma once

#include <string>

namespace android {
namespace nanobios {
struct Layout;   // NanoBiosWorker.h
}  // namespace nanobios
namespace nanodsl {
struct Places;   // NanoDsLayout.h
}  // namespace nanodsl
}  // namespace android

namespace nanoseam {

// ---- ScummVM's games (NanoScummvmList.h, E-24) ----

// `package` (a system's launch package) is the ScummVM whose game list Nano shows: the firmware's
// ScummVM app or its debug build; on Linux any package of a definition whose game_list is
// scummvm_ini.
bool scummvmListsGames(const std::string& package);
// Its settings file, which holds the game list: the firmware's /data/data/<package>/files/
// scummvm.ini; Linux's the definition's config.main (/storage/.config/scummvm/scummvm.ini,
// LIBRARY-FORMAT.md 4.19).
std::string scummvmIniPath(const std::string& package);
// The emulator is gone from this device, so its game list is emptied: the firmware's app data
// folder is missing; on Linux the definition is missing or not installed.
bool scummvmGone(const std::string& package);

// ---- DraStic's folders (S-1/drastic: the DraStic Data Folder and DraStic Cheats Folder rows) ----

// The rows are shown: on the firmware only with drastic-nano (the caller's existing gate), so
// false here; on Linux while a DraStic definition is installed and shown on this device.
bool drasticFolderRows();
// The folders a DS launch uses: the row's choice (persist.gammaos.drastic.data_dir, .cheats_dir),
// else the default: the firmware's drastic-nano folders, Linux's DraStic definition's folders. No
// caller yet: they are for LAUNCH-NANO. Linux's drastic-run keeps its own copy of the same defaults
// (CU-EMU-DEFS-7; test_emulator_defs.py checks the two agree).
std::string drasticDataDir();
std::string drasticCheatsDir();
// The rows' descriptions (NanoMenuPS3Data.h): the firmware's text unchanged, Linux's naming its own
// default folder. Address constants, so the static row tables take them.
extern const char kDrasticDataFolderDesc[];
extern const char kDrasticCheatsFolderDesc[];

// ---- SeedlessDS's files (parity-17, DECISIONS.md CU-SEEDLESS-LINUX) ----

// SeedlessDS's data folder, which holds shared_prefs/ (keymap.xml, seedless_config.xml,
// profiles.xml, ctrl_layout.xml) and files/SeedlessDS/. The firmware's: the app's
// /data/data/com.seedlessds.app. Linux's: the config.home of the definition that names
// com.seedlessds.app and can run here (/storage/.config/seedlessds), "" when none does. The host's:
// the firmware's.
std::string seedlessDataDir();
// The DS screen layout step's places for a launch of `pkg` (NanoDsLayoutApply.cpp beforeLaunch,
// which holds the provisioning lock around it and then runs nanodsl::run). The platform fills
// screens, running, the apps' versions and data folders, the shader properties and Io (with its
// relabel step, if any); the shared step has set pkg, romPath and sidecar before the call. An Io
// left without read means "not on this platform": nothing is written. The firmware's: the
// gathering NanoDsLayoutApply.cpp did itself before the seam, moved verbatim (SurfaceComposerClient's
// displays, the package manager's versionCode, the /proc scan, the properties, an Io that writes as
// root and relabels with restorecon). Linux's: SeedlessDS only (the one DS app with a Linux
// definition), its definition's config.home as seedlessData, its versionCode from
// /usr/share/seedlessds/prefs-version, the size of the output the game runs on (no Dual Screen),
// the launcher's running emulators and the shared file Io (NanoDsLayoutIo.h) (platform/linux/DsLayoutPlaces.cpp). The
// host's: nothing (no Io).
void dsLayoutPlaces(const std::string& pkg, android::nanodsl::Places* p);

// ---- Content extensions (C-7d/m3u: the multi-disc rule) ----

// The file types the emulator that runs `coreSo` (a RetroArch core, Nano's name for it) or
// `package` opens, as NanoDiscs' extsAccept reads them (".cue,.m3u"); "" when this platform leaves
// the choice to the system's and the catalog's lists (the firmware). Linux: the definitions'
// extensions, a core's from its core info file (read once per core).
std::string contentExtensions(const std::string& coreSo, const std::string& package);

// ---- The BIOS installer (S-29) ----

// Fills *layout (NanoBiosWorker.h) with this platform's places: the manifest's folder, how an
// emulator counts as installed, each slot's folder where it is fixed (Linux: under the card in use,
// nanoplat::Volumes::cardRoot), ScummVM's settings file and extra folder, and the folders installs
// may go to. The firmware leaves the defaults, which are Android's, and reads nothing.
void biosLayout(android::nanobios::Layout* layout);
// Where the BIOS installer's manifest (installed.json) and its reinstall marker are.
std::string biosManifestDir();

// ---- ROM folder seeding (romseed, NanoRomSeed.h; C1 and C2) ----
// Whether the emulator `package` is installed for seeding: the firmware's app data folder
// (/data/data/<package>) is a folder, as NanoMenuRomSeed.cpp read it before the seam. Linux: the
// emulator definition `package` names can run here (nanolinux::romSeedInstalledFor, C2), so
// RetroArch is seeded and Android's apps never are. The host: false.
bool romSeedInstalled(const std::string& package);
// Whether this platform has a seeding writer for `package` at all. False is cleanly
// inert (the seeding neither waits for nor retries its settings file); true with no
// settings file yet is waited for. Linux: RetroArch, and every package
// romSeedSettingsFile names a file for (Flycast, PPSSPP, Joey64). YabaSanshiro 2's
// Linux frontend and SeedlessDS's have no game-folder list (Nano is the library;
// CU-YABA2-LINUX-1, CU-SEEDLESS-LINUX), and the other Android writers have no Linux
// build. The firmware and the host: true (their writers are the Android ones).
bool romSeedWriterOnPlatform(const std::string& package);
// The settings file of `package` that romseed edits (NanoRomSeed.h's writers, as Env::fileOf
// gives it); "" when this platform names none, or it is not there to edit. The firmware's: the
// Android files the writer table named before the seam (ARMSX2's, Dolphin's, Azahar's,
// WatermelonDS's, SeedlessDS's, Joey64's, M64Plus FZ's library and YabaSanshiro 2's), and
// Flycast's and PPSSPP's in the home and memory stick their own settings name.
// Linux (SYNC54 slice 2): the definition's config.main for the writers whose file format the
// Linux build shares -- Flycast's emu.cfg (Dreamcast.ContentPath) and PPSSPP's ppsspp.ini
// (PinnedPaths/CurrentDirectory) -- and Joey64's launcher DataStore under its config.home
// (CU-JOEY64-LINUX-5); "" for every other writer, so those are inert on
// Linux: ARMSX2, Dolphin, Azahar and WatermelonDS have no Linux build, Mupen64Plus has no
// library file like M64Plus FZ's, and the Linux SeedlessDS and YabaSanshiro 2 have no library.
// RetroArch stays "" everywhere (the menu's, through Launcher::retroarchFiles). The host: "".
std::string romSeedSettingsFile(const std::string& package);
// CU-JOEY64-LINUX-5: whether this platform gives `package` plain folders (absolute paths, no grant), so
// the writer's plain form edits the file (NanoRomSeed.h Writer::mergePlain: Joey64's rom_folders as paths).
// The firmware and the host: false (Android's apps read folders through grants). Linux: true for Joey64,
// whose Linux build reads plain paths from the DataStore key that holds tree URIs on Android.
bool romSeedPlainFolders(const std::string& package);
// A writer's version note (NanoRomSeed.h Writer::versionNote: YabaSanshiro 2's
// app_metadata.xml, set before its settings so its first start does not reset them);
// "" when this platform has none. The firmware's: that Android file. Linux and the host:
// "" (YabaSanshiro 2's Linux frontend keeps no app_metadata.xml: its settings are
// yabasanshiro2.ini).
std::string romSeedVersionNoteFile(const std::string& package);
// What the seeding waits for after a cold boot, where the home starts before storage is up: true
// once the folders it reads and the settings files it writes can be trusted. One look, no wait: the
// caller (NanoMenuRomSeed.cpp's worker thread, never the render thread) asks again each second.
// The firmware's: the test the menu made itself before the seam, unchanged (the boot is complete,
// primary storage is served to apps, every drive under /mnt/media_rw is served under /storage, and
// NanoNetBridge is up for the grants). Linux's: Nano's first frame is out (sys.boot_completed) and
// thimsy-session's drive list (/run/thimsy/volumes.json) could be read and has no drive still on
// its way (none being checked, none listed mounted before its mount shows); Linux has no storage
// service or bridge to wait for. The host's: false, as the firmware's test always was there.
bool romSeedReady();
// The folders games are in can be trusted now: the drives this boot will have are mounted, so an
// empty look means there are no games there, not that the storage is still coming. The split-off
// folders heal (NanoMenuXmb.cpp splitFoldersHealTick), which runs once per config, waits for it.
// The firmware's: its test before the seam (primary storage is served to apps and every drive under
// /mnt/media_rw is served under /storage). Linux: romSeedReady's. The host: false. One look, no
// wait; the render thread asks, at most every two seconds and only until the heal is done.
bool romFoldersReady();

// ---- RetroArch's default folders (C-7d/m3u: the disc index file and the auto save state) ----
// The folder RetroArch uses when retroarch.cfg's savefile_directory, or savestate_directory, is
// "default" (NanoDiscs.h SaveDir::defaultDir). Firmware: the Cube's RetroArch,
// /storage/emulated/0/RetroArch/saves and /states. Linux: saves/ and states/ beside its config
// (its definition's config home, /storage/.config/retroarch; RetroArch's unix defaults, as
// ButtonMapPaths.cpp's raSavesDir already read them; CU-W40-C1-7), "" when no definition names
// one. The host: "", RetroArch's own rule without a frontend default: beside the content
// (NanoDiscs saveFolder). Not verified against a Linux build of RetroArch on a device.
std::string retroarchDefaultSaveDir();
std::string retroarchDefaultStateDir();

}  // namespace nanoseam
