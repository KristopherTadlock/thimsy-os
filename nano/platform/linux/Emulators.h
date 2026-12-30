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

// The Linux platform's Emulators (docs/linux/IMPLEMENTATION.md B.6, W8-EMU; LIBRARY-FORMAT.md 5).
//
// "Installed" and "there" below ask Programs.h first: a program or core that is a file on the games drive
// counts, unless that drive is ready and has it not (CU-PROGRAMS, linux/docs/programs.md 7.1).
//
// - coreInstalled: Nano names a core by its Android file name (<core>_libretro_android.so), as the
//   launcher reads it (launcher::coreName); the core can run when the image ships it, a non-empty
//   regular file <coreDir>/<core>_libretro.so, the file the launcher starts RetroArch with, and the
//   device may show it (CU-CORES-5: an image definition whose launch entry names the core, such as
//   mods/emulators/mednafen-saturn.json, hides it on a device its devices block leaves out; OA-22).
//   Anything else, a name that names no core included, is false: Linux fails closed.
// - appInstalled (CU-EMU-DEFS): the emulator definitions say (NanoEmuDefs.h). A package (an Android
//   package a definition stands for, its id, or "emu:<id>") can run when a definition names it, its
//   first launch.linux entry's program is installed (an executable argv[0]), and the device may show
//   it (its devices block: OA-22's per-device visibility). Anything else is false: Linux fails
//   closed. The launcher builds a standalone's argv from the same definition (LAUNCH-NANO,
//   CU-LAUNCH-NANO-3).
// - imageDefaults (CU-CORES-1): the image's default emulator per system on this device, from the
//   image's definitions' "defaults" lists (imageDefaultsFor), read once, at the first call: Nano
//   writes them into the device's store of defaults on its first run (OA-38). Only
//   what is installed counts (CU-PARITY03-2): a core the image does not ship leaves the system to the
//   next default, or to none.
// - padActionApps (W40-D5b, CU-W40-D5-6): Per-App Actions' apps are the emulator definitions that can
//   run here (installed, shown on this device), by id, which is what the session writes in
//   sys.thimsy.game.definition and padd matches a scope's pa<N>_pkg against; named as the definition
//   names itself, sorted by name (padActionAppsFor). RetroArch's cores are under RetroArch's.
// - shippedLabelPicks: false. No Linux build has shipped, so there are no picks in ES-DE's labels to
//   import (OA-55 Q5; per_device_config_plan.md 6.2).
#pragma once

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "Launcher.h"
#include "NanoDsLayout.h"
#include "NanoEmuDefs.h"
#include "NanoPlatform.h"

namespace android {
namespace nanobios {
struct Layout;   // NanoBiosWorker.h
}  // namespace nanobios
}  // namespace android

namespace nanolinux {

struct EmulatorsOptions {
    std::string coreDir = launcher::Options().coreDir;  // where the image's cores are
    // Where the definitions are (LoadOptions::root also roots the installed-program check). Unset:
    // the process's own set, emulatorDefinitions().
    std::optional<android::nanoemudefs::LoadOptions> defs;
    // The device, for OA-22's visibility. Unset: deviceFacts().
    std::optional<android::nanoemudefs::DeviceFacts> facts;
};

// Where the user's own emulator definitions are (LIBRARY-FORMAT.md 4.27, proposed path).
extern const char kUserDefinitionsDir[];

// The emulator definitions this process uses: the image's (/usr/share/thimsy/emulators) and the
// user's (/storage/.config/thimsy/emulators), loaded once at the first call. While the one-boot
// safe mode is on (sys.thimsy.safe_mode, read then) only the image's, and no port (S-26b). Each
// file refused is logged once.
const android::nanoemudefs::LoadResult& emulatorDefinitions();
// thimsy-session's reader takes this text (LoadOptions::readable). It is stricter than Nano's: a key given
// twice or a letter that is not UTF-8 would list an emulator whose every launch the session refuses. False
// with *why, which names the line.
bool sessionCanRead(const std::string& text, std::string* why);
// ro.thimsy.family and ro.thimsy.device.ram_mb (thimsy-prop's, from device.json), read once.
android::nanoemudefs::DeviceFacts deviceFacts();
// The definition `package` names that can run here (installed, shown on this device), or nullptr.
const android::nanoemudefs::Definition* runnableDefinition(const std::vector<android::nanoemudefs::Definition>& defs,
                                                           const std::string& package,
                                                           const android::nanoemudefs::DeviceFacts& facts,
                                                           const std::string& root = std::string());

// Per-App Actions' apps (padActionApps): each definition that can run here (installed under `root`,
// visibleOn the device), its id and name ("" names it by id), sorted by name, case ignored. Not the
// image's definitions of single cores (bsnes.json and the like): a core runs under RetroArch's
// definition, whose scope covers it (CU-W40-D5-6), so a scope of its own would never act. A port
// definition named like another row is its games' ("PortMaster games" beside PortMaster's browser); the
// ports' playlist keeps the definition's name.
std::vector<nanoplat::PadActionApp> padActionAppsFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                                     const android::nanoemudefs::DeviceFacts& facts,
                                                     const std::string& root = std::string());

// Applications (W40-D10, CU-W40-D10-1): each definition of kind app, each standalone with an "app"
// launch entry (one that starts it with no content: parity item 19, Q6), and RetroArch itself, the
// "frontend": "libretro" definition, which starts in its own menu (CU-ARCD-RA-MENU; the definitions of
// single cores are not listed), that can run here (installed under `root`, visibleOn the device), as
// Nano launches it ("emu:<id>", or its first package when it stands for one) with its name ("" names it
// by id), sorted by name, case ignored. PortMaster's browser
// is one; Nano's Applications list shows them in place of Android's packages. Each has its definition's
// icon while that file is there, else "" (CU-APP-ICONS).
std::vector<nanoplat::ListedApp> applicationsFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                                 const android::nanoemudefs::DeviceFacts& facts,
                                                 const std::string& root = std::string());

// The systems the platform brings (W40-D10, CU-W40-D10-2): for each definition of kind port that can
// run here, one playlist of its games, the counterpart of Android Games: ES-DE's "ports" folder
// (/roms/ports, its scripts there and not below), named as the definition names itself, launched by
// "emu:<id>". Nano adds each once (NanoMenu::platformSystemsAdd). Its gamelist is the one
// thimsy-portmaster's gamelist-merge.py keeps beside the ports (/roms/ports/gamelist.xml), each
// port's gameinfo.xml merged in, which Nano reads before ES-DE's, whose entries win
// (esdeEnsureGamelistLoaded), and finds the ports' pictures by (NanoPlatformArt.h). A port without one
// has the definition's icon.
std::vector<nanoplat::PlatformSystem> platformSystemsFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                                         const android::nanoemudefs::DeviceFacts& facts,
                                                         const std::string& root = std::string());

// The user's own emulators (the owner, 2026-12-27: listed in Game Systems under their own names): each
// standalone definition of the user's that can run here, one in a shipped definition's place too, once for
// each system it plays: the definition's, then those only a launch entry names, as the launcher picks an
// entry (never "app", which starts it without a game). Its file types for a system are that entry's, else
// the definition's. A user's app is in Applications and a port in the ports playlist (platformSystemsFor).
std::vector<nanoplat::OwnEmulator> ownEmulatorsFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                                   const android::nanoemudefs::DeviceFacts& facts,
                                                   const std::string& root = std::string());

// The browsers (CU-BROWSER): each runnable browser definition, as Nano's browser list holds it
// (package "emu:<id>", its name, component "emu:<id>/<entry>"), sorted by name.
std::vector<nanoplat::BrowserApp> browsersFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                              const android::nanoemudefs::DeviceFacts& facts,
                                              const std::string& root = std::string());
// Write nano_browsers.txt (shared loadInstalledBrowsers' file) at `path` and bump
// sys.gammaos.nano.browsers_generation, so a running Nano re-reads it. False when the file
// cannot be written. THIMSY_BROWSERS_FILE overrides the path in publishAppsListed (tests).
bool publishBrowserList(const std::vector<nanoplat::BrowserApp>& browsers, const std::string& path);
extern const char kBrowsersFile[];

// The runtime key Cap::Applications reads (Capabilities.cpp), "1" while applicationsFor lists one.
extern const char kAppsListedKey[];
// Publish it for this process's definitions (main_linux, at start, home and overlay alike).
void publishAppsListed(nanoplat::Emulators& emulators);

// The BIOS installer's places on Linux (the EmulatorPaths seam's biosLayout, CU-EMU-DEFS-6): the
// manifest under /storage/.config/thimsy/nano_bios; each slot's folder from the definitions' bios
// targets, {card} the card in use (cardRoot; "" for none: the targets' no_card_dir); ScummVM's
// settings file from its definition; installs allowed under /storage; an emulator installed when
// runnableDefinition says so.
void biosLayoutFor(const std::string& cardRoot, const std::vector<android::nanoemudefs::Definition>& defs,
                   const android::nanoemudefs::DeviceFacts& facts, const std::string& root,
                   android::nanobios::Layout* layout);
// The manifest's folder on Linux.
extern const char kBiosManifestDir[];
// romseed's "installed" on Linux (the EmulatorPaths seam's romSeedInstalled, C2): the definition
// `package` names can run here (runnableDefinition), the rule biosLayoutFor's installed uses.
// Installed is not seeded: whether a writer runs here is romSeedWriterOnPlatformFor's (Mupen64Plus's
// definition stands for M64Plus FZ, whose library writer is Android's).
bool romSeedInstalledFor(const std::vector<android::nanoemudefs::Definition>& defs,
                         const android::nanoemudefs::DeviceFacts& facts, const std::string& root,
                         const std::string& package);
// The settings file romseed edits on Linux (the EmulatorPaths seam's romSeedSettingsFile,
// SYNC54 slice 2): the definition's config.main for Flycast (emu.cfg) and PPSSPP
// (ppsspp.ini), whose writers' formats the Linux builds share; "" for every other package,
// so the Android-only writers stay inert. The file must sit under /storage and under the
// definition's config home, with the writer's own name and no ".." part: a user definition
// cannot point the seeding at another program's file.
// CU-JOEY64-LINUX-5: Joey64's launcher DataStore, <config.home>/files/datastore/
// launcher_settings.preferences_pb (its JOEY64_HOME root, the fork's item 4 section 2), under the
// same rules, for the plain-folder form of its writer (romSeedPlainFoldersFor).
std::string romSeedSettingsFileFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                   const std::string& package);
// CU-JOEY64-LINUX-5: true for a package whose Linux build reads plain folders from the file
// romSeedSettingsFileFor answers (Joey64: rom_folders); false for every other package.
bool romSeedPlainFoldersFor(const std::vector<android::nanoemudefs::Definition>& defs, const std::string& package);
// romseed's writers on Linux (the EmulatorPaths seam's romSeedWriterOnPlatform): RetroArch, whose
// config is the menu's, and every package romSeedSettingsFileFor names a file for. One rule, so an
// emulator that gets its file here is seeded whether or not it is a system's player.
bool romSeedWriterOnPlatformFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                const std::string& package);
// RetroArch's default save folder on Linux (the EmulatorPaths seam's retroarchDefaultSaveDir and
// retroarchDefaultStateDir, CU-W40-C1-7): RetroArch's unix defaults sit beside its config
// (frontend_unix.c: the config's folder is its base, as ButtonMapPaths.cpp's raSavesDir reads it),
// so saves/ and states/ under the libretro frontend definition's config home
// (/storage/.config/retroarch for the image's). "" when no definition is the frontend or it names
// no config home: beside the content, RetroArch's rule without a frontend default.
std::string retroarchDefaultDirFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                   bool state);
// SeedlessDS on Linux (parity-17, DECISIONS.md CU-SEEDLESS-LINUX). Its Android package, which its
// definition (mods/emulators/seedlessds.json) stands for.
inline constexpr const char* kSeedlessPackage = "com.seedlessds.app";
// Where its frontend keeps its versionCode-equivalent: the settings model it follows (111, 1.0.1's;
// android::nanodsl::kSeedlessVersionCode), installed by its package.
inline constexpr const char* kSeedlessPrefsVersionFile = "/usr/share/seedlessds/prefs-version";
// SeedlessDS's data folder on Linux (the EmulatorPaths seam's seedlessDataDir): the config.home of
// the definition that names com.seedlessds.app and can run here, no trailing slash; "" when none can
// (no package in the image, or hidden on this device), so nothing reads or writes its files.
std::string seedlessDataDirFor(const std::vector<android::nanoemudefs::Definition>& defs,
                               const android::nanoemudefs::DeviceFacts& facts, const std::string& root);
// prefs-version's text as a versionCode: one decimal number, blanks around it allowed; -1 otherwise.
long long seedlessPrefsVersion(const std::string& text);
// The DS layout step's places on Linux (the EmulatorPaths seam's dsLayoutPlaces): SeedlessDS only.
// For any other package, or with no runnable SeedlessDS definition, *p is left alone (no Io: the
// step writes nothing). Else: `screens` as the platform measured them (never Dual Screen: Linux holds
// a game on one output, as Android holds SeedlessDS, CU-SEEDLESS-LINUX), `running`, seedlessData the
// definition's config.home, seedlessVersion from prefs-version's text (`prefsVersion`), Dual Screen
// off, and the shared file Io under `root` (NanoDsLayoutIo.h; no relabel: Linux's files carry no labels).
void dsLayoutPlacesFor(const std::string& pkg, const std::vector<android::nanoemudefs::Definition>& defs,
                       const android::nanoemudefs::DeviceFacts& facts, const std::string& root,
                       const android::nanodsl::Screens& screens, const std::string& prefsVersion,
                       const std::set<std::string>& running, android::nanodsl::Places* p);
// The size a game started turned by `rotation` degrees (launcher::launchRotation's) lays itself out on:
// the screen's own, its sides swapped by a quarter turn.
android::nanodsl::Size launchedSize(android::nanodsl::Size native, int rotation);

// One entry of an image definition's "defaults" list (CU-CORES-1; the schema's `defaults`, a key
// NanoEmuDefs does not read): the image's default emulator for `system`, which is the core `core`
// in a RetroArch definition and the definition's own emulator in any other (core ""), on the
// devices `devices` allows (OA-22's block; hasDevices false: every device).
struct ImageDefault {
    std::string system;   // ES-DE folder name, lower case
    std::string core;     // a RetroArch definition's core ("fceumm"); "" for the definition's own emulator
    android::nanoemudefs::Devices devices;
    bool hasDevices = false;
};
// At most this many defaults in one definition.
constexpr size_t kMaxImageDefaults = 64;

// The "defaults" list of a definition's file text, for a definition of `kind`. False with *error for
// a wrong shape, an unknown key, a default with no core in a RetroArch definition or with one in
// any other; true with none when the file has no list.
bool parseImageDefaults(const std::string& text, android::nanoemudefs::Kind kind, std::vector<ImageDefault>* out,
                        std::string* error);

// The image's default emulator for each system on this device (CU-CORES-1, parity-03): the
// image's definitions only (a user definition's defaults are never read), each shown on the
// device (visibleOn), their files read again under `root` for the list. A default counts only
// when its emulator is installed on this image: a core default when the core file is in its
// definition's core folder and the core is not hidden on this device (coreHiddenOn), a
// standalone default when its program is installed. Per system, among the installed
// candidates: one with a devices block wins over one without, then RetroArch's definition
// over another, then the definitions' order. A default's devices block applies only where
// the facts it names are known and match (unlike visibleOn, where an unknown fact hides
// nothing), so an unknown device gets the plain defaults. A system with no installed
// candidate gets no default. In Nano's terms:
// a core as "<core>_libretro_android.so", the definition's own emulator as its first package, else
// "emu:<id>". Reads files: called on Nano's first run, never per frame.
std::vector<nanoplat::SystemEmulator> imageDefaultsFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                                       const android::nanoemudefs::DeviceFacts& facts,
                                                       const std::string& root = std::string());

// One entry of a core definition's "core_options" list (CU-CORES-4; the schema's `core_options`, a
// key NanoEmuDefs does not read): option values for the devices `devices` allows (hasDevices false:
// every device).
struct CoreOptionsEntry {
    android::nanoemudefs::Devices devices;
    bool hasDevices = false;
    std::vector<std::pair<std::string, std::string>> options;   // key, value, in the file's order
};
// At most this many entries in one definition, and options in one entry (the schema's limits).
constexpr size_t kMaxCoreOptionEntries = 16;
constexpr size_t kMaxCoreOptionsPerEntry = 64;

// The "core_options" list of a definition's file text, for a definition of `kind`. False with *error
// for a wrong shape, an unknown key, a key that is not [A-Za-z0-9_]{1,128}, a value that is not a
// string or holds a quote or a control character, or an entry with no options; true with none when
// the file has no list. `kind` is not checked: only a launch entry that names a core uses the list.
bool parseCoreOptions(const std::string& text, android::nanoemudefs::Kind kind, std::vector<CoreOptionsEntry>* out,
                      std::string* error);

// The core options this device's image sets (W40-D2d, CU-CORES-4), for the hotkey provisioning to
// write ifUnset: the image's definitions shown on the device (a user definition's are never read, as
// with defaults), their files read again under `root`; each entry whose devices block applies (as a
// default's: only where the facts it names are known and match); for each core the definition's
// launch entries name whose .so is in the definition's core folder, by its info file's corename (the
// library_name RetroArch names the options file by; a core without one is left out). Per core the
// first value for a key wins. Each core once, in the definitions' order. Reads files: called by the
// provisioning, never per frame.
std::vector<nanoplat::CoreOptions> coreOptionsFor(const std::vector<android::nanoemudefs::Definition>& defs,
                                                  const android::nanoemudefs::DeviceFacts& facts,
                                                  const std::string& root = std::string());

// The core `coreSo` (any name launcher::coreName reads) is hidden on this device (CU-CORES-5): an
// image definition's launch.linux entry names it (case-blind, since the buildbot's DoubleCherryGB
// keeps its capitals) and none of the definitions naming it may show the device. A core no
// definition names is never hidden. No file is read.
bool coreHiddenOn(const std::vector<android::nanoemudefs::Definition>& defs, const std::string& coreSo,
                  const android::nanoemudefs::DeviceFacts& facts);

std::unique_ptr<nanoplat::Emulators> makeEmulators(EmulatorsOptions options = EmulatorsOptions());

}  // namespace nanolinux
