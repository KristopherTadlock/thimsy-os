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
// - coreInstalled: Nano names a core by its Android file name (<core>_libretro_android.so), as the
//   launcher reads it (launcher::coreName); the core can run when the image ships it, a non-empty
//   regular file <coreDir>/<core>_libretro.so, the file the launcher starts RetroArch with. Anything
//   else, a name that names no core included, is false: Linux fails closed.
// - appInstalled (CU-EMU-DEFS): the emulator definitions say (NanoEmuDefs.h). A package (an Android
//   package a definition stands for, its id, or "emu:<id>") can run when a definition names it, its
//   first launch.linux entry's program is installed (an executable argv[0]), and the device may show
//   it (its devices block: OA-22's per-device visibility). Anything else is false: Linux fails
//   closed. The launcher starts a standalone only once LAUNCH-NANO builds its argv from the
//   definition (wave 3); until then a recognised standalone's launch is refused by the launcher.
// - imageDefaults: Linux's table of the image's default emulator per system (defaultEmulators()),
//   whole: Nano writes it into the device's store of defaults on its first run (OA-38), and a launch
//   uses a default only when coreInstalled says the image ships its core (an image built without
//   some of the cores, apps-alpha's, keeps every system's entry for a later image's cores).
// - shippedLabelPicks: false. No Linux build has shipped, so there are no picks in ES-DE's labels to
//   import (OA-55 Q5; per_device_config_plan.md 6.2).
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "Launcher.h"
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
// ro.thimsy.family and ro.thimsy.device.ram_mb (thimsy-prop's, from device.json), read once.
android::nanoemudefs::DeviceFacts deviceFacts();
// The definition `package` names that can run here (installed, shown on this device), or nullptr.
const android::nanoemudefs::Definition* runnableDefinition(const std::vector<android::nanoemudefs::Definition>& defs,
                                                           const std::string& package,
                                                           const android::nanoemudefs::DeviceFacts& facts,
                                                           const std::string& root = std::string());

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

// Linux's table: the default core for each system Linux has one for, every entry a core (the
// cores of linux/configs/fragments/apps-alpha.fragment and apps-v1.fragment), in Nano's names.
const std::vector<nanoplat::SystemEmulator>& defaultEmulators();

std::unique_ptr<nanoplat::Emulators> makeEmulators(EmulatorsOptions options = EmulatorsOptions());

}  // namespace nanolinux
