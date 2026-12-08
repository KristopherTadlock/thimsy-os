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

// The Linux Emulators (Emulators.h, W8-EMU, CU-EMU-DEFS): cores answered from a scratch core folder,
// apps from the emulator definitions in a scratch root (installed, shown on the device, the user's
// set aside in safe mode), the image defaults (Linux's whole table, each entry a core), and the
// EmulatorPaths seam's BIOS layout from the definitions (the BIOS path fixtures).

#include "Emulators.h"

#include <stdio.h>
#include <sys/stat.h>

#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoBiosWorker.h"
#include "NanoEmuDefs.h"
#include "NanoPlatform.h"
#include "compat_test_util.h"

namespace {

void writeText(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_TRUE(f != nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++)
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
}

namespace emudefs = android::nanoemudefs;

// The shipped definitions' shape (mods/emulators/), cut down to what these tests read.
const char kPpssppDef[] = R"({"schema": 1, "id": "ppsspp", "name": "PPSSPP", "kind": "standalone",
  "packages": ["org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"], "systems": ["psp"], "extensions": [".iso", ".cso"],
  "config": {"home": "/storage/.config/ppsspp"},
  "bios": [{"slot": "ppsspp_font", "dir": "{card}/emulator_config/ppsspp/PSP/flash0/font",
            "no_card_dir": "{home}/PSP/flash0/font"}],
  "devices": {"not_families": ["rk3326"]},
  "launch": {"linux": [{"id": "ppsspp", "argv": ["/usr/bin/ppsspp", "{file.path}"], "sdl": true}]}})";
const char kRetroarchDef[] = R"({"schema": 1, "id": "retroarch", "name": "RetroArch", "kind": "retroarch",
  "packages": ["com.retroarch.aarch64"], "systems": ["nes"], "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "bios": [{"slot": "retroarch", "dir": "{card}/emulator_config/retroarch/system",
            "no_card_dir": "/storage/.config/retroarch/system"}],
  "launch": {"linux": [{"id": "retroarch", "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"],
                        "core_file": "{core}_libretro.so", "frontend": "libretro", "hook": "linked"}]}})";
const char kScummvmDef[] = R"({"schema": 1, "id": "scummvm", "name": "ScummVM", "kind": "standalone",
  "packages": ["org.scummvm.scummvm", "org.scummvm.scummvm.debug"], "systems": ["scummvm"],
  "extensions": [".scummvm"], "game_list": "scummvm_ini",
  "config": {"home": "/storage/.config/scummvm", "main": "/storage/.config/scummvm/scummvm.ini"},
  "bios": [{"slot": "scummvm", "dir": "/storage/.local/share/scummvm/extra"}],
  "launch": {"linux": [{"id": "scummvm", "argv": ["/usr/bin/scummvm", "--config={config}", "{file.content}"]}]}})";
const char kDrasticDef[] = R"({"schema": 1, "id": "drastic", "name": "DraStic", "kind": "standalone",
  "packages": ["com.dsemu.drastic"], "systems": ["nds"], "extensions": [".nds", ".zip"],
  "config": {"home": "/storage/.config/drastic", "main": "/storage/.config/drastic/config/drastic.cfg"},
  "folders": {"data": "/storage/.config/drastic", "cheats": "/storage/.config/drastic/cheats"},
  "bios": [{"slot": "drastic", "dir": "{home}/system"}],
  "launch": {"linux": [{"id": "drastic", "argv": ["/usr/share/drastic/drastic-run", "{file.path}"], "sdl": true}]}})";

class EmulatorsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        ASSERT_FALSE(dir.path().empty());
        cores = dir / "libretro";
        ASSERT_EQ(mkdir(cores.c_str(), 0755), 0);
        nanolinux::EmulatorsOptions o;
        o.coreDir = cores;
        o.defs = emudefs::LoadOptions();
        o.defs->root = dir.path();   // no definitions there: no app
        o.facts = emudefs::DeviceFacts{"rk3566", 1024};
        emus = nanolinux::makeEmulators(o);
    }
    void ship(const std::string& name) { writeText(cores + "/" + name + "_libretro.so", "\x7f" "ELF"); }

    compat_test::ScratchDir dir;
    std::string cores;
    std::unique_ptr<nanoplat::Emulators> emus;
};

TEST_F(EmulatorsTest, ACoreRunsWhenTheImageShipsIt) {
    ship("pcsx_rearmed");
    EXPECT_TRUE(emus->coreInstalled("pcsx_rearmed_libretro_android.so"));
    // The path Android's launch fields hold names the same core.
    EXPECT_TRUE(emus->coreInstalled("/data/data/com.retroarch.aarch64/cores/pcsx_rearmed_libretro_android.so"));
    // Android's PlayStation pick, which Linux does not build.
    EXPECT_FALSE(emus->coreInstalled("mednafen_psx_hw_libretro_android.so"));
    // No core to check.
    EXPECT_TRUE(emus->coreInstalled(""));
}

TEST_F(EmulatorsTest, FailsClosed) {
    writeText(cores + "/empty_libretro.so", "");
    EXPECT_FALSE(emus->coreInstalled("empty_libretro_android.so"));   // an empty file is no core
    ASSERT_EQ(mkdir((cores + "/dir_libretro.so").c_str(), 0755), 0);
    EXPECT_FALSE(emus->coreInstalled("dir_libretro_android.so"));     // nor is a folder
    EXPECT_FALSE(emus->coreInstalled(".so"));                         // a name that names no core
    nanolinux::EmulatorsOptions o;
    o.coreDir = dir / "missing";
    EXPECT_FALSE(nanolinux::makeEmulators(o)->coreInstalled("snes9x_libretro_android.so"));
}

TEST_F(EmulatorsTest, NoDefinitionNoApp) {
    EXPECT_FALSE(emus->appInstalled("org.ppsspp.ppsspp"));
    EXPECT_FALSE(emus->appInstalled("com.retroarch.aarch64"));
    EXPECT_FALSE(emus->appInstalled("com.dsemu.drastic"));
    EXPECT_TRUE(emus->appInstalled(""));
}

// A scratch root with the image's and the user's definition folders and the programs they run.
class DefinitionsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        ASSERT_FALSE(dir.path().empty());
        root = dir.path();
        mkdirs(root + emudefs::kImageDir);
        mkdirs(root + nanolinux::kUserDefinitionsDir);
        mkdirs(root + "/usr/bin");
        mkdirs(root + "/usr/share/drastic");
    }
    void define(const std::string& folder, const std::string& name, const char* text) {
        writeText(root + folder + "/" + name + ".json", text);
    }
    void install(const std::string& program) {
        writeText(root + program, "#!/bin/sh\n");
        ASSERT_EQ(chmod((root + program).c_str(), 0755), 0);
    }
    std::unique_ptr<nanoplat::Emulators> make(const emudefs::DeviceFacts& facts, bool safeMode = false) {
        nanolinux::EmulatorsOptions o;
        o.coreDir = root + "/usr/lib/libretro";
        o.defs = emudefs::LoadOptions();
        o.defs->root = root;
        o.defs->userDirs = {nanolinux::kUserDefinitionsDir};
        o.defs->safeMode = safeMode;
        o.facts = facts;
        return nanolinux::makeEmulators(o);
    }

    compat_test::ScratchDir dir;
    std::string root;
};

TEST_F(DefinitionsTest, AStandaloneRunsWhenItsProgramIsInstalled) {
    define(emudefs::kImageDir, "ppsspp", kPpssppDef);
    EXPECT_FALSE(make({"rk3566", 1024})->appInstalled("org.ppsspp.ppsspp"));   // defined, not installed
    install("/usr/bin/ppsspp");
    auto emus = make({"rk3566", 1024});
    EXPECT_TRUE(emus->appInstalled("org.ppsspp.ppsspp"));
    EXPECT_TRUE(emus->appInstalled("org.ppsspp.ppssppgold"));   // every package it stands for
    EXPECT_TRUE(emus->appInstalled("emu:ppsspp"));              // and its portable key
    EXPECT_FALSE(emus->appInstalled("org.scummvm.scummvm"));    // no definition
    // OA-22: a device the definition is not for does not show it.
    EXPECT_FALSE(make({"rk3326", 1024})->appInstalled("org.ppsspp.ppsspp"));
}

TEST_F(DefinitionsTest, SafeModeSetsTheUsersDefinitionsAside) {
    define(nanolinux::kUserDefinitionsDir, "ppsspp", kPpssppDef);
    install("/usr/bin/ppsspp");
    EXPECT_TRUE(make({"", 0})->appInstalled("org.ppsspp.ppsspp"));
    EXPECT_FALSE(make({"", 0}, true)->appInstalled("org.ppsspp.ppsspp"));
}

TEST_F(DefinitionsTest, BiosLayoutWithACardInUse) {
    for (const auto& d : {std::make_pair("retroarch", kRetroarchDef), std::make_pair("ppsspp", kPpssppDef),
                          std::make_pair("scummvm", kScummvmDef), std::make_pair("drastic", kDrasticDef)})
        define(emudefs::kImageDir, d.first, d.second);
    install("/usr/bin/retroarch");
    install("/usr/bin/ppsspp");
    emudefs::LoadOptions lo;
    lo.root = root;
    const emudefs::LoadResult defs = emudefs::load(lo);
    ASSERT_TRUE(defs.errors.empty()) << (defs.errors.empty() ? std::string() : defs.errors[0]);
    ASSERT_EQ(defs.defs.size(), 4u);

    android::nanobios::Layout l;
    nanolinux::biosLayoutFor("/storage/1234-ABCD", defs.defs, {"rk3566", 1024}, root, &l);
    EXPECT_EQ(l.manifestDir, "/storage/.config/thimsy/nano_bios");
    EXPECT_EQ(l.packagesList, "");
    EXPECT_EQ(l.slotDirs["retroarch"], "/storage/1234-ABCD/emulator_config/retroarch/system");
    EXPECT_EQ(l.slotDirs["ppsspp_font"], "/storage/1234-ABCD/emulator_config/ppsspp/PSP/flash0/font");
    EXPECT_EQ(l.slotDirs["drastic"], "/storage/.config/drastic/system");
    EXPECT_EQ(l.slotDirs.count("scummvm"), 0u);   // ScummVM's goes through its settings' extrapath
    EXPECT_EQ(l.scummvmIni, "/storage/.config/scummvm/scummvm.ini");
    EXPECT_EQ(l.scummvmExtraDefault, "/storage/.local/share/scummvm/extra");
    ASSERT_EQ(l.allowedRoots.size(), 1u);
    EXPECT_EQ(l.allowedRoots[0], "/storage");
    // Installed: the definitions and the programs; an Android-only emulator never is.
    ASSERT_TRUE(static_cast<bool>(l.installed));
    EXPECT_TRUE(l.installed("com.retroarch.aarch64"));
    EXPECT_TRUE(l.installed("org.ppsspp.ppsspp"));
    EXPECT_FALSE(l.installed("org.scummvm.scummvm"));   // defined, not installed here
    EXPECT_FALSE(l.installed("com.dsemu.drastic"));
    EXPECT_FALSE(l.installed("org.dolphinemu.dolphinemu"));
}

TEST_F(DefinitionsTest, BiosLayoutWithNoCard) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDef);
    define(emudefs::kImageDir, "ppsspp", kPpssppDef);
    emudefs::LoadOptions lo;
    lo.root = root;
    const emudefs::LoadResult defs = emudefs::load(lo);
    android::nanobios::Layout l;
    nanolinux::biosLayoutFor("", defs.defs, {"", 0}, root, &l);
    EXPECT_EQ(l.slotDirs["retroarch"], "/storage/.config/retroarch/system");
    EXPECT_EQ(l.slotDirs["ppsspp_font"], "/storage/.config/ppsspp/PSP/flash0/font");
    // No ScummVM definition: no settings file and no extra folder, so nothing goes there.
    EXPECT_EQ(l.scummvmIni, "");
    EXPECT_EQ(l.scummvmExtraDefault, "");
}

TEST(BiosLayout, TheDefaultsAreAndroids) {
    // A worker given no layout, and the firmware's (which changes none), keeps Android's places.
    const android::nanobios::Layout l;
    EXPECT_EQ(l.manifestDir, "/data/system/nano_bios");
    EXPECT_EQ(l.manifestDir + "/" + android::nanobios::kManifestName, android::nanobios::kManifestPath);
    EXPECT_EQ(l.manifestDir + "/" + android::nanobios::kReinstallMarkerName, android::nanobios::kReinstallMarker);
    EXPECT_EQ(l.packagesList, "/data/system/packages.list");
    EXPECT_TRUE(l.slotDirs.empty());
    EXPECT_TRUE(l.allowedRoots.empty());
}

TEST_F(EmulatorsTest, NoShippedLabelPicks) {
    EXPECT_FALSE(emus->shippedLabelPicks());   // OA-55 Q5: nothing to import on Linux
}

TEST_F(EmulatorsTest, ImageDefaultsAreLinuxsTable) {
    // Whole, shipped or not: a launch asks coreInstalled before it uses one.
    const std::vector<nanoplat::SystemEmulator> d = emus->imageDefaults();
    ASSERT_EQ(d.size(), nanolinux::defaultEmulators().size());
    for (size_t i = 0; i < d.size(); i++) {
        EXPECT_EQ(d[i].system, nanolinux::defaultEmulators()[i].system);
        EXPECT_EQ(d[i].coreSo, nanolinux::defaultEmulators()[i].coreSo);
        EXPECT_TRUE(d[i].intent.empty()) << d[i].system;
    }
    ship("pcsx_rearmed");
    for (const nanoplat::SystemEmulator& e : d) {
        if (e.system == "psx") {
            EXPECT_TRUE(emus->coreInstalled(e.coreSo));
        }
    }
}

TEST(EmulatorsTable, EveryEntryIsACoreInNanosNames) {
    std::set<std::string> seen;
    for (const nanoplat::SystemEmulator& e : nanolinux::defaultEmulators()) {
        EXPECT_TRUE(seen.insert(e.system).second) << "two entries for " << e.system;
        const std::string suffix = "_libretro_android.so";
        ASSERT_GT(e.coreSo.size(), suffix.size()) << e.system;
        EXPECT_EQ(e.coreSo.compare(e.coreSo.size() - suffix.size(), suffix.size(), suffix), 0) << e.coreSo;
        EXPECT_TRUE(e.package.empty()) << e.system;
    }
    // Nano's built-in systems but PSP (an app) have a Linux default.
    for (const char* s : {"nes", "snes", "gb", "gbc", "gba", "n64", "nds", "genesis", "mastersystem", "gamegear",
                          "psx", "dreamcast", "ngpc", "pico8"})
        EXPECT_TRUE(seen.count(s)) << s;
    EXPECT_FALSE(seen.count("psp"));
}

}  // namespace
