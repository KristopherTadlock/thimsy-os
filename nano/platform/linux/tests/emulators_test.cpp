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

// The Linux Emulators (Emulators.h, W8-EMU, CU-EMU-DEFS, CU-CORES): cores answered from a scratch core
// folder and hidden where their definition does not show the device, apps from the emulator
// definitions in a scratch root (installed, shown on the device, the user's set aside in safe mode),
// the image defaults from the image definitions' "defaults" lists for the device, and the
// EmulatorPaths seam's BIOS layout from the definitions (the BIOS path fixtures).

#include "Emulators.h"

#include <stdio.h>
#include <sys/stat.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <nanocompat/nanocompat.h>

#include "NanoBiosWorker.h"
#include "NanoEmuDefs.h"
#include "NanoPlatform.h"
#include "Volumes.h"
#include "compat_test_util.h"
#include "platform/seams/EmulatorPaths.h"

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

// mods/emulators/joey64.json and joey64-app.json, cut down (CU-JOEY64-LINUX-2).
const char kJoey64Def[] = R"({"schema": 1, "id": "joey64", "name": "Joey64", "kind": "standalone",
  "packages": ["com.joeysretro.joey64"], "systems": ["n64", "n64dd"], "extensions": [".z64", ".ndd"],
  "config": {"home": "/storage/.local/share/joey64"},
  "bios": [{"slot": "joey64", "dir": "{card}/emulator_config/joey64/bios", "no_card_dir": "{home}/files/bios"}],
  "defaults": [{"system": "n64"}, {"system": "n64dd"}],
  "launch": {"linux": [{"id": "joey64", "argv": ["/usr/share/thimsy/joey64/joey64-run", "{file.path}"],
                        "sdl": true, "hook": "linked"}]}})";
const char kJoey64AppDef[] = R"({"schema": 1, "id": "joey64-app", "name": "Joey64", "kind": "app",
  "launch": {"linux": [{"id": "joey64-app", "argv": ["/usr/share/thimsy/joey64/joey64-run"], "sdl": true}]}})";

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
        mkdirs(root + "/usr/share/thimsy/portmaster");   // W40-D10's start and run-port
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

// W40-D5b (CU-W40-D5-6): Per-App Actions offers the definitions that run here, by id (what padd
// matches sys.thimsy.game.definition against), sorted by name.
TEST_F(DefinitionsTest, PerAppActionsOffersTheDefinitionsThatRunHere) {
    for (const auto& d : {std::make_pair("retroarch", kRetroarchDef), std::make_pair("ppsspp", kPpssppDef),
                          std::make_pair("scummvm", kScummvmDef), std::make_pair("drastic", kDrasticDef)})
        define(emudefs::kImageDir, d.first, d.second);
    install("/usr/bin/retroarch");
    install("/usr/bin/ppsspp");
    install("/usr/share/drastic/drastic-run");   // ScummVM is defined, not installed
    std::optional<std::vector<nanoplat::PadActionApp>> apps = make({"rk3566", 1024})->padActionApps();
    ASSERT_TRUE(apps.has_value());
    std::vector<std::string> got;
    for (const nanoplat::PadActionApp& a : *apps) got.push_back(a.id + "=" + a.label);
    EXPECT_EQ(got, (std::vector<std::string>{"drastic=DraStic", "ppsspp=PPSSPP", "retroarch=RetroArch"}));
    // OA-22: PPSSPP's devices block leaves rk3326 out.
    got.clear();
    apps = make({"rk3326", 1024})->padActionApps();
    ASSERT_TRUE(apps.has_value());
    for (const nanoplat::PadActionApp& a : *apps) got.push_back(a.id);
    EXPECT_EQ(got, (std::vector<std::string>{"drastic", "retroarch"}));
}

TEST_F(EmulatorsTest, PerAppActionsWithNoDefinitionsIsAnEmptyList) {
    std::optional<std::vector<nanoplat::PadActionApp>> apps = emus->padActionApps();
    ASSERT_TRUE(apps.has_value());   // Linux lists its own, never Android's packages
    EXPECT_TRUE(apps->empty());
}

// W40-D10 (CU-W40-D10-1, -2): Applications lists the definitions of kind app that run here, and each
// port definition that runs here brings the PortMaster playlist.
const char kPortsDef[] = R"({"schema": 1, "id": "portmaster", "name": "PortMaster", "kind": "port",
  "systems": ["ports"], "extensions": [".sh"],
  "launch": {"linux": [{"id": "port", "argv": ["/usr/share/thimsy/portmaster/run-port", "{file.path}"]}]}})";
const char kPortsGuiDef[] = R"({"schema": 1, "id": "portmaster-gui", "name": "PortMaster", "kind": "app",
  "launch": {"linux": [{"id": "gui", "argv": ["/usr/share/thimsy/portmaster/start"]}]}})";
const char kToolDef[] = R"({"schema": 1, "id": "a-tool", "name": "a Tool", "kind": "app",
  "packages": ["org.example.tool"], "devices": {"families": ["rk3326"]},
  "launch": {"linux": [{"id": "tool", "argv": ["/usr/bin/a-tool"]}]}})";

TEST_F(DefinitionsTest, ApplicationsListsTheAppDefinitionsThatRunHere) {
    define(emudefs::kImageDir, "ppsspp", kPpssppDef);
    define(emudefs::kImageDir, "portmaster", kPortsDef);
    define(emudefs::kImageDir, "portmaster-gui", kPortsGuiDef);
    define(emudefs::kImageDir, "a-tool", kToolDef);
    install("/usr/bin/ppsspp");   // an emulator, not an application
    install("/usr/bin/a-tool");
    std::optional<std::vector<nanoplat::ListedApp>> apps = make({"rk3566", 1024})->applications();
    ASSERT_TRUE(apps.has_value());
    EXPECT_TRUE(apps->empty());   // PortMaster's start is not installed; a-tool is rk3326's only
    install("/usr/share/thimsy/portmaster/start");
    apps = make({"rk3326", 1024})->applications();
    ASSERT_TRUE(apps.has_value());
    std::vector<std::string> got;
    for (const nanoplat::ListedApp& a : *apps) got.push_back(a.package + "=" + a.label);
    // By name, case ignored; a definition that stands for a package by it, else by "emu:<id>".
    EXPECT_EQ(got, (std::vector<std::string>{"org.example.tool=a Tool", "emu:portmaster-gui=PortMaster"}));
}

TEST_F(DefinitionsTest, APortDefinitionBringsThePortMasterPlaylist) {
    define(emudefs::kImageDir, "portmaster", kPortsDef);
    EXPECT_TRUE(make({"rk3566", 1024})->platformSystems().empty());   // run-port is not installed
    install("/usr/share/thimsy/portmaster/run-port");
    std::vector<nanoplat::PlatformSystem> systems = make({"rk3566", 1024})->platformSystems();
    ASSERT_EQ(systems.size(), 1u);
    EXPECT_EQ(systems[0].romDir, "ports");
    EXPECT_EQ(systems[0].name, "PortMaster");
    EXPECT_EQ(systems[0].folder, "/roms/ports");
    EXPECT_EQ(systems[0].package, "emu:portmaster");
    EXPECT_EQ(systems[0].exts, ".sh");
    // Safe mode (S-26b) sets ports aside, and the playlist with them.
    EXPECT_TRUE(make({"rk3566", 1024}, true)->platformSystems().empty());
}

TEST_F(EmulatorsTest, NoAppDefinitionsListsNoApplications) {
    std::optional<std::vector<nanoplat::ListedApp>> apps = emus->applications();
    ASSERT_TRUE(apps.has_value());   // Linux lists its own, never Android's packages
    EXPECT_TRUE(apps->empty());
    EXPECT_TRUE(emus->platformSystems().empty());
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

TEST_F(DefinitionsTest, RomSeedInstalledIsARunnableDefinition) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDef);
    define(emudefs::kImageDir, "ppsspp", kPpssppDef);
    emudefs::LoadOptions lo;
    lo.root = root;
    emudefs::LoadResult defs = emudefs::load(lo);
    // Defined, but the program is not there yet: not seeded.
    EXPECT_FALSE(nanolinux::romSeedInstalledFor(defs.defs, {"rk3566", 1024}, root, "com.retroarch.aarch64"));
    install("/usr/bin/retroarch");
    defs = emudefs::load(lo);
    EXPECT_TRUE(nanolinux::romSeedInstalledFor(defs.defs, {"rk3566", 1024}, root, "com.retroarch.aarch64"));
    // Android's apps with a romseed writer have no Linux definition: never installed here.
    for (const char* pkg : {"org.dolphinemu.dolphinemu", "com.armsx2", "org.azahar_emu.azahar",
                            "me.magnum.melondualds", "com.seedlessds.app"})
        EXPECT_FALSE(nanolinux::romSeedInstalledFor(defs.defs, {"rk3566", 1024}, root, pkg)) << pkg;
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

// Joey64's 64DD IPL (CU-JOEY64-LINUX-6): its data folder's bios/ on the card in use, else Joey64's own files/bios.
TEST_F(DefinitionsTest, Joey64sBiosSlotWithAndWithoutACard) {
    define(emudefs::kImageDir, "joey64", kJoey64Def);
    mkdirs(root + "/usr/share/thimsy/joey64");
    install("/usr/share/thimsy/joey64/joey64-run");
    emudefs::LoadOptions lo;
    lo.root = root;
    const emudefs::LoadResult defs = emudefs::load(lo);
    ASSERT_TRUE(defs.errors.empty()) << (defs.errors.empty() ? std::string() : defs.errors[0]);
    android::nanobios::Layout l;
    nanolinux::biosLayoutFor("/storage/1234-ABCD", defs.defs, {"rk3566", 1024}, root, &l);
    EXPECT_EQ(l.slotDirs["joey64"], "/storage/1234-ABCD/emulator_config/joey64/bios");
    ASSERT_TRUE(static_cast<bool>(l.installed));
    EXPECT_TRUE(l.installed("com.joeysretro.joey64"));
    nanolinux::biosLayoutFor("", defs.defs, {"rk3566", 1024}, root, &l);
    EXPECT_EQ(l.slotDirs["joey64"], "/storage/.local/share/joey64/files/bios");
    EXPECT_TRUE(nanolinux::romSeedInstalledFor(defs.defs, {"rk3566", 1024}, root, "com.joeysretro.joey64"));
}

TEST(RomSeedSettingsFile, FlycastAndPpssppFromTheirDefinitionsTheRestInert) {
    // SYNC54 slice 2: the shipped set's writers. Flycast's emu.cfg and PPSSPP's ppsspp.ini
    // are their definitions' config.main; every Android-only writer answers "" (inert),
    // Mupen64Plus's package included, and RetroArch's config is the menu's seam.
    auto def = [](const char* id, std::vector<std::string> pkgs, const char* home, const char* main) {
        emudefs::Definition d;
        d.id = id;
        d.packages = std::move(pkgs);
        d.configHome = home;
        d.configMain = main;
        return d;
    };
    const std::vector<emudefs::Definition> defs = {
        def("flycast", {"com.flycast.emulator"}, "/storage/.config/flycast", "/storage/.config/flycast/emu.cfg"),
        def("ppsspp", {"org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"}, "/storage/.config/ppsspp",
            "/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini"),
        def("mupen64plus", {"org.mupen64plusae.v3.fzurita"}, "/storage/.config/mupen64plus",
            "/storage/.config/mupen64plus/mupen64plus.cfg"),
        def("retroarch", {"com.retroarch.aarch64"}, "/storage/.config/retroarch",
            "/storage/.config/retroarch/retroarch.cfg"),
    };
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs, "com.flycast.emulator"), "/storage/.config/flycast/emu.cfg");
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs, "org.ppsspp.ppsspp"),
              "/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini");
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs, "org.ppsspp.ppssppgold"),
              "/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini");
    for (const char* pkg : {"org.mupen64plusae.v3.fzurita",   // M64Plus FZ's library: Android-only
                            "com.seedlessds.app", "org.devmiyax.yabasanshioro2",
                            "com.armsx2", "org.dolphinemu.dolphinemu", "org.azahar_emu.azahar",
                            "me.magnum.melondualds", "com.retroarch.aarch64", "org.scummvm.scummvm",
                            "com.dsemu.drastic", ""})
        EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs, pkg), "") << pkg;
    // No definition, no file; and a definition cannot point the seeding elsewhere: outside
    // /storage, outside its config home, another file's name, or through "..".
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor({}, "com.flycast.emulator"), "");
    for (const char* main : {"/etc/flycast/emu.cfg", "/storage/.config/other/emu.cfg",
                             "/storage/.config/flycast/retroarch.cfg",
                             "/storage/.config/flycast/../ppsspp/emu.cfg",
                             "/storage/.config/flycast//emu.cfg", "emu.cfg"}) {
        const std::vector<emudefs::Definition> bad = {
            def("flycast", {"com.flycast.emulator"}, "/storage/.config/flycast", main)};
        EXPECT_EQ(nanolinux::romSeedSettingsFileFor(bad, "com.flycast.emulator"), "") << main;
    }
    // Joey64 has no Linux definition here: inert, as every Android-only writer.
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs, "com.joeysretro.joey64"), "");
    EXPECT_FALSE(nanolinux::romSeedPlainFoldersFor(defs, "com.joeysretro.joey64"));
}

// CU-JOEY64-LINUX-5 (amending CU-SYNC54-7): Joey64's launcher DataStore under its definition's root
// (JOEY64_HOME), seeded with plain paths in its Linux key; the same rules keep it under /storage and its home.
TEST(RomSeedSettingsFile, Joey64sDataStoreWithPlainFolders) {
    auto joey = [](const char* home) {
        emudefs::Definition d;
        d.id = "joey64";
        d.packages = {"com.joeysretro.joey64"};
        d.configHome = home;
        return d;
    };
    std::vector<emudefs::Definition> defs = {joey("/storage/.local/share/joey64")};
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs, "com.joeysretro.joey64"),
              "/storage/.local/share/joey64/files/datastore/launcher_settings.preferences_pb");
    EXPECT_TRUE(nanolinux::romSeedPlainFoldersFor(defs, "com.joeysretro.joey64"));
    defs = {joey("/storage/.local/share/joey64/")};
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs, "com.joeysretro.joey64"),
              "/storage/.local/share/joey64/files/datastore/launcher_settings.preferences_pb");
    // Only Joey64 takes plain folders this way: Flycast's and PPSSPP's writers have one form.
    EXPECT_FALSE(nanolinux::romSeedPlainFoldersFor(defs, "com.flycast.emulator"));
    for (const char* home : {"/etc/joey64", "/storage/../etc/joey64", "/storage//joey64", "joey64", ""}) {
        defs = {joey(home)};
        EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs, "com.joeysretro.joey64"), "") << home;
        EXPECT_FALSE(nanolinux::romSeedPlainFoldersFor(defs, "com.joeysretro.joey64")) << home;
    }
}

TEST(RetroarchDefaultDirs, BesideTheConfigFromTheDefinition) {
    // CU-W40-C1-7: RetroArch's unix defaults sit beside its config, so the "default" save and
    // state folders are saves/ and states/ under the frontend definition's config home.
    emudefs::Definition ra;
    ra.kind = emudefs::Kind::RetroArch;
    ra.launch.push_back(emudefs::LinuxLaunch());
    ra.launch[0].frontendLibretro = true;
    ra.configHome = "/storage/.config/retroarch";
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({ra}, false), "/storage/.config/retroarch/saves");
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({ra}, true), "/storage/.config/retroarch/states");
    ra.configHome = "/storage/.config/retroarch/";
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({ra}, false), "/storage/.config/retroarch/saves");
    // No frontend, or none naming a config home: no default folder (beside the content).
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({}, false), "");
    ra.configHome.clear();
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({ra}, true), "");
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

TEST_F(EmulatorsTest, NoDefinitionsNoDefaults) {
    // The image's defaults come from its definitions (CU-CORES-1); with none, there are none, and Nano
    // seeds no store from this platform.
    EXPECT_TRUE(emus->imageDefaults().empty());
}

// The definitions' "defaults" lists (CU-CORES-1) and the cores they hide (CU-CORES-5), in a scratch root.
const char kRetroarchDefaults[] = R"({"schema": 1, "id": "retroarch", "name": "RetroArch", "kind": "retroarch",
  "packages": ["com.retroarch.aarch64"], "systems": ["nes", "gba", "psx", "arcade"], "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "defaults": [
    {"system": "nes", "core": "fceumm"},
    {"system": "gba", "core": "mgba"},
    {"system": "gba", "core": "gpsp", "devices": {"families": ["rk3326"]}},
    {"system": "arcade", "core": "mame2003_plus"},
    {"system": "arcade", "core": "mamearcade", "devices": {"min_ram_mb": 2048}},
    {"system": "saturn", "core": "mednafen_saturn"},
    {"system": "PSX", "core": "pcsx_rearmed"}
  ],
  "launch": {"linux": [{"id": "retroarch", "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"],
                        "core_file": "{core}_libretro.so", "frontend": "libretro", "hook": "linked"}]}})";
const char kSaturnDef[] = R"({"schema": 1, "id": "mednafen-saturn", "name": "Beetle Saturn", "kind": "retroarch",
  "systems": ["saturn"], "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "devices": {"families": ["rk3588", "sm8250"]},
  "launch": {"linux": [{"id": "mednafen-saturn", "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"],
                        "core": "mednafen_saturn", "core_file": "{core}_libretro.so", "hook": "linked"}]}})";
const char kDoubleCherryDef[] = R"({"schema": 1, "id": "doublecherrygb", "name": "DoubleCherryGB", "kind": "retroarch",
  "systems": ["gb", "gbc"], "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "devices": {"not_families": ["tst"]},
  "launch": {"linux": [{"id": "doublecherrygb", "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"],
                        "core": "doublecherrygb", "core_file": "{core}_libretro.so", "hook": "linked"}]}})";
const char kPpssppDefaults[] = R"({"schema": 1, "id": "ppsspp", "name": "PPSSPP", "kind": "standalone",
  "packages": ["org.ppsspp.ppsspp"], "systems": ["psp"], "extensions": [".iso"],
  "defaults": [{"system": "psp"}], "devices": {"not_families": ["rk3326"]},
  "launch": {"linux": [{"id": "ppsspp", "argv": ["/usr/bin/ppsspp", "{file.path}"], "sdl": true}]}})";
const char kPortsDefaults[] = R"({"schema": 1, "id": "portmaster", "name": "Ports", "kind": "port",
  "systems": ["ports"], "extensions": [".sh"], "defaults": [{"system": "ports"}],
  "launch": {"linux": [{"id": "port", "argv": ["/bin/bash", "{file.path}"]}]}})";

std::map<std::string, nanoplat::SystemEmulator> bySystem(const std::vector<nanoplat::SystemEmulator>& list) {
    std::map<std::string, nanoplat::SystemEmulator> out;
    for (const nanoplat::SystemEmulator& e : list) {
        EXPECT_TRUE(out.emplace(e.system, e).second) << "two defaults for " << e.system;
    }
    return out;
}

TEST_F(DefinitionsTest, ImageDefaultsComeFromTheDefinitions) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDefaults);
    define(emudefs::kImageDir, "mednafen-saturn", kSaturnDef);
    define(emudefs::kImageDir, "ppsspp", kPpssppDefaults);
    define(emudefs::kImageDir, "portmaster", kPortsDefaults);

    // An RK3566 with 1 GB: the plain defaults; the standalones by their package, or emu:<id> with none.
    auto d = bySystem(make({"rk3566", 1024})->imageDefaults());
    EXPECT_EQ(d["nes"].coreSo, "fceumm_libretro_android.so");
    EXPECT_TRUE(d["nes"].package.empty());
    EXPECT_TRUE(d["nes"].intent.empty());
    EXPECT_EQ(d["gba"].coreSo, "mgba_libretro_android.so");
    EXPECT_EQ(d["arcade"].coreSo, "mame2003_plus_libretro_android.so");
    EXPECT_EQ(d["psx"].coreSo, "pcsx_rearmed_libretro_android.so");   // a system's name read case-blind
    EXPECT_EQ(d["psp"].package, "org.ppsspp.ppsspp");
    EXPECT_TRUE(d["psp"].coreSo.empty());
    EXPECT_EQ(d["ports"].package, "emu:portmaster");
    // Beetle Saturn's definition does not show an RK3566: no default that would run it there.
    EXPECT_EQ(d.count("saturn"), 0u);

    // A default with a devices block wins on a device it allows, wherever it is in the list.
    d = bySystem(make({"rk3326", 2048})->imageDefaults());
    EXPECT_EQ(d["gba"].coreSo, "gpsp_libretro_android.so");
    EXPECT_EQ(d["arcade"].coreSo, "mamearcade_libretro_android.so");
    // A definition the device may not show gives no default there (OA-55 Q15: PSP needs a pick).
    EXPECT_EQ(d.count("psp"), 0u);

    d = bySystem(make({"rk3588", 8192})->imageDefaults());
    EXPECT_EQ(d["saturn"].coreSo, "mednafen_saturn_libretro_android.so");
    EXPECT_EQ(d["gba"].coreSo, "mgba_libretro_android.so");

    // An unknown device: no definition hides anything from it (NanoEmuDefs' rule), so Beetle Saturn's
    // default is there, but no device-specific default applies to it: the plain ones.
    d = bySystem(make({"", 0})->imageDefaults());
    EXPECT_EQ(d["saturn"].coreSo, "mednafen_saturn_libretro_android.so");
    EXPECT_EQ(d["arcade"].coreSo, "mame2003_plus_libretro_android.so");
    EXPECT_EQ(d["gba"].coreSo, "mgba_libretro_android.so");
    // Known family, unknown memory: the RAM rule does not apply.
    d = bySystem(make({"rk3326", 0})->imageDefaults());
    EXPECT_EQ(d["gba"].coreSo, "gpsp_libretro_android.so");
    EXPECT_EQ(d["arcade"].coreSo, "mame2003_plus_libretro_android.so");
}

// Joey64 is the n64 and 64DD default on every device, the 1 GB ARC-S and the 2 GB ARC-D alike (the design's open
// question 1, decided (b)), and its library is an Applications entry.
TEST_F(DefinitionsTest, Joey64IsTheN64DefaultOnEveryDeviceAndAnApplication) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDefaults);
    define(emudefs::kImageDir, "joey64", kJoey64Def);
    define(emudefs::kImageDir, "joey64-app", kJoey64AppDef);
    for (int ram : {1000, 2000}) {
        auto d = bySystem(make({"rk3566", ram})->imageDefaults());
        EXPECT_EQ(d["n64"].package, "com.joeysretro.joey64") << ram;
        EXPECT_EQ(d["n64dd"].package, "com.joeysretro.joey64") << ram;
        EXPECT_TRUE(d["n64"].coreSo.empty()) << ram;
        EXPECT_EQ(d["nes"].coreSo, "fceumm_libretro_android.so") << ram;
    }
    mkdirs(root + "/usr/share/thimsy/joey64");
    install("/usr/share/thimsy/joey64/joey64-run");
    for (int ram : {1000, 2000}) {
        std::optional<std::vector<nanoplat::ListedApp>> apps = make({"rk3566", ram})->applications();
        ASSERT_TRUE(apps.has_value());
        std::vector<std::string> got;
        for (const nanoplat::ListedApp& a : *apps) got.push_back(a.package + "=" + a.label);
        EXPECT_EQ(got, (std::vector<std::string>{"emu:joey64-app=Joey64"})) << ram;
        EXPECT_TRUE(make({"rk3566", ram})->appInstalled("com.joeysretro.joey64")) << ram;
    }
}

TEST_F(DefinitionsTest, AUserDefinitionsDefaultsAreNotRead) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDefaults);
    define(nanolinux::kUserDefinitionsDir, "ppsspp", kPpssppDefaults);
    auto d = bySystem(make({"rk3566", 1024})->imageDefaults());
    EXPECT_EQ(d.count("psp"), 0u);
    EXPECT_EQ(d.count("nes"), 1u);
}

TEST_F(DefinitionsTest, ImageDefaultsAreReadOnce) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDefaults);
    auto emus = make({"rk3566", 1024});
    const size_t n = emus->imageDefaults().size();
    EXPECT_GT(n, 0u);
    ASSERT_EQ(remove((root + emudefs::kImageDir + "/retroarch.json").c_str()), 0);
    EXPECT_EQ(emus->imageDefaults().size(), n);   // the first answer stays: no file read again
}

TEST(ImageDefaults, TheListsShape) {
    std::vector<nanolinux::ImageDefault> out;
    std::string error;
    EXPECT_TRUE(nanolinux::parseImageDefaults(R"({"id": "x"})", emudefs::Kind::RetroArch, &out, &error));
    EXPECT_TRUE(out.empty());   // no list: none
    ASSERT_TRUE(nanolinux::parseImageDefaults(
        R"({"defaults": [{"system": "GBA", "core": "gpsp", "devices": {"families": ["RK3326"], "min_ram_mb": 512}}]})",
        emudefs::Kind::RetroArch, &out, &error))
        << error;
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].system, "gba");
    EXPECT_EQ(out[0].core, "gpsp");
    EXPECT_TRUE(out[0].hasDevices);
    ASSERT_EQ(out[0].devices.families.size(), 1u);
    EXPECT_EQ(out[0].devices.families[0], "rk3326");
    EXPECT_EQ(out[0].devices.minRamMb, 512);

    const struct {
        const char* text;
        emudefs::Kind kind;
    } bad[] = {
        {R"({"defaults": [{"system": "nes"}]})", emudefs::Kind::RetroArch},   // a core default needs its core
        {R"({"defaults": [{"system": "psp", "core": "ppsspp"}]})", emudefs::Kind::Standalone},   // RetroArch's only
        {R"({"defaults": [{"system": "nes", "core": "Fceumm"}]})", emudefs::Kind::RetroArch},   // not a core's name
        {R"({"defaults": [{"system": "n e s", "core": "fceumm"}]})", emudefs::Kind::RetroArch},
        {R"({"defaults": [{"core": "fceumm"}]})", emudefs::Kind::RetroArch},              // no system
        {R"({"defaults": [{"system": "nes", "core": "fceumm", "rank": 1}]})", emudefs::Kind::RetroArch},
        {R"({"defaults": [{"system": "nes", "core": "fceumm", "devices": {"gpu": "mali"}}]})",
         emudefs::Kind::RetroArch},
        {R"({"defaults": [{"system": "nes", "core": "fceumm", "devices": {"min_ram_mb": -1}}]})",
         emudefs::Kind::RetroArch},
        {R"({"defaults": {"system": "nes"}})", emudefs::Kind::RetroArch},
        {R"({"defaults": ["nes"]})", emudefs::Kind::RetroArch},
        {"not json", emudefs::Kind::RetroArch},
    };
    for (const auto& b : bad) {
        error.clear();
        EXPECT_FALSE(nanolinux::parseImageDefaults(b.text, b.kind, &out, &error)) << b.text;
        EXPECT_FALSE(error.empty()) << b.text;
    }
}

TEST_F(DefinitionsTest, ACoreItsDefinitionHidesIsNotInstalledThere) {
    define(emudefs::kImageDir, "mednafen-saturn", kSaturnDef);
    define(emudefs::kImageDir, "doublecherrygb", kDoubleCherryDef);
    mkdirs(root + "/usr/lib/libretro");
    for (const char* core : {"mednafen_saturn", "DoubleCherryGB", "opera"})
        writeText(root + "/usr/lib/libretro/" + core + "_libretro.so", "\x7f" "ELF");
    // OA-22: shown on the strong families, hidden on the others; an unknown family hides nothing.
    EXPECT_TRUE(make({"rk3588", 8192})->coreInstalled("mednafen_saturn_libretro_android.so"));
    EXPECT_FALSE(make({"h700", 1024})->coreInstalled("mednafen_saturn_libretro_android.so"));
    EXPECT_FALSE(make({"rk3566", 2048})->coreInstalled("/data/data/com.retroarch.aarch64/cores/"
                                                       "mednafen_saturn_libretro_android.so"));
    EXPECT_TRUE(make({"", 0})->coreInstalled("mednafen_saturn_libretro_android.so"));
    // A core no definition names is never hidden.
    EXPECT_TRUE(make({"h700", 1024})->coreInstalled("opera_libretro_android.so"));
    // The buildbot's capitals: Android's pick names DoubleCherryGB; its definition names it in lower case.
    EXPECT_TRUE(make({"h700", 1024})->coreInstalled("DoubleCherryGB_libretro_android.so"));
    EXPECT_FALSE(make({"tst", 1024})->coreInstalled("DoubleCherryGB_libretro_android.so"));
}

TEST_F(DefinitionsTest, AUserDefinitionHidesNoCore) {
    define(nanolinux::kUserDefinitionsDir, "mednafen-saturn", kSaturnDef);
    mkdirs(root + "/usr/lib/libretro");
    writeText(root + "/usr/lib/libretro/mednafen_saturn_libretro.so", "\x7f" "ELF");
    EXPECT_TRUE(make({"h700", 1024})->coreInstalled("mednafen_saturn_libretro_android.so"));
}

TEST(CoreHidden, NamedByAnyShownDefinition) {
    emudefs::Definition shown, hidden;
    shown.id = "a";
    hidden.id = "b";
    hidden.devices.families = {"rk3588"};
    emudefs::LinuxLaunch e;
    e.id = "x";
    e.core = "bsnes";
    shown.launch = {e};
    hidden.launch = {e};
    const emudefs::DeviceFacts h700{"h700", 1024};
    EXPECT_TRUE(nanolinux::coreHiddenOn({hidden}, "bsnes_libretro_android.so", h700));
    EXPECT_FALSE(nanolinux::coreHiddenOn({hidden, shown}, "bsnes_libretro_android.so", h700));   // one shows it
    EXPECT_FALSE(nanolinux::coreHiddenOn({hidden}, "snes9x_libretro_android.so", h700));          // not named
    EXPECT_FALSE(nanolinux::coreHiddenOn({hidden}, "", h700));
    hidden.origin = emudefs::Origin::User;
    EXPECT_FALSE(nanolinux::coreHiddenOn({hidden}, "bsnes_libretro_android.so", h700));          // the image's only
}

}  // namespace

// W40-D2d: the definitions' core_options (CU-CORES-4), for the hotkey provisioning to write ifUnset.
const char kBeetlePsxHw[] = R"({"schema": 1, "id": "mednafen-psx-hw", "name": "Beetle PSX HW", "kind": "retroarch",
  "systems": ["psx"], "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "devices": {"not_families": ["h700"]},
  "core_options": [
    {"devices": {"families": ["rk3588"]}, "options": {"beetle_psx_hw_renderer": "software"}},
    {"options": {"beetle_psx_hw_renderer": "hardware", "beetle_psx_hw_bios_skip": "enabled"}}
  ],
  "launch": {"linux": [{"id": "mednafen-psx-hw", "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"],
                        "core": "mednafen_psx_hw", "core_file": "{core}_libretro.so", "hook": "linked"}]}})";

TEST_F(DefinitionsTest, CoreOptionsForTheDeviceByTheCoresLibraryName) {
    define(emudefs::kImageDir, "mednafen-psx-hw", kBeetlePsxHw);
    mkdirs(root + "/usr/lib/libretro");
    mkdirs(root + "/usr/share/libretro/info");
    // Not on the image yet: nothing to set.
    EXPECT_TRUE(make({"rk3588", 8192})->coreOptions().empty());
    writeText(root + "/usr/lib/libretro/mednafen_psx_hw_libretro.so", "\x7f" "ELF");
    // No info file, so no library name to name the options file by: left out.
    EXPECT_TRUE(make({"rk3588", 8192})->coreOptions().empty());
    writeText(root + "/usr/share/libretro/info/mednafen_psx_hw_libretro.info",
              "display_name = \"Sony - PlayStation (Beetle PSX HW)\"\ncorename = \"Beetle PSX HW\"\n");

    // A device the first entry names: its value first, the later entry adds only the key it lacks.
    auto c = make({"rk3588", 8192})->coreOptions();
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].library, "Beetle PSX HW");
    EXPECT_EQ(c[0].options, (std::vector<std::pair<std::string, std::string>>{
                                {"beetle_psx_hw_renderer", "software"}, {"beetle_psx_hw_bios_skip", "enabled"}}));
    // Another device, and an unknown one (a devices block applies only where its facts are known).
    for (const emudefs::DeviceFacts& f : {emudefs::DeviceFacts{"sm8250", 8192}, emudefs::DeviceFacts{"", 0}}) {
        c = make(f)->coreOptions();
        ASSERT_EQ(c.size(), 1u) << f.family;
        EXPECT_EQ(c[0].options[0], (std::pair<std::string, std::string>{"beetle_psx_hw_renderer", "hardware"}));
    }
    // A device the definition does not show: none.
    EXPECT_TRUE(make({"h700", 1024})->coreOptions().empty());
}

TEST_F(DefinitionsTest, AUserDefinitionsCoreOptionsAreNotRead) {
    define(nanolinux::kUserDefinitionsDir, "mednafen-psx-hw", kBeetlePsxHw);
    mkdirs(root + "/usr/lib/libretro");
    mkdirs(root + "/usr/share/libretro/info");
    writeText(root + "/usr/lib/libretro/mednafen_psx_hw_libretro.so", "\x7f" "ELF");
    writeText(root + "/usr/share/libretro/info/mednafen_psx_hw_libretro.info", "corename = \"Beetle PSX HW\"\n");
    EXPECT_TRUE(make({"rk3588", 8192})->coreOptions().empty());
}

TEST(CoreOptions, TheListsShape) {
    std::vector<nanolinux::CoreOptionsEntry> out;
    std::string error;
    EXPECT_TRUE(nanolinux::parseCoreOptions(R"({"id": "x"})", emudefs::Kind::RetroArch, &out, &error));
    EXPECT_TRUE(out.empty());
    ASSERT_TRUE(nanolinux::parseCoreOptions(
        R"({"core_options": [{"devices": {"families": ["RK3566"]}, "options": {"a_b": "x y", "C1": ""}}]})",
        emudefs::Kind::RetroArch, &out, &error))
        << error;
    ASSERT_EQ(out.size(), 1u);
    EXPECT_TRUE(out[0].hasDevices);
    EXPECT_EQ(out[0].devices.families, std::vector<std::string>{"rk3566"});
    EXPECT_EQ(out[0].options, (std::vector<std::pair<std::string, std::string>>{{"a_b", "x y"}, {"C1", ""}}));
    for (const char* bad : {
             R"({"core_options": [{"options": {"x": 1}}]})",              // not a string
             R"({"core_options": [{"options": {"x": "a\"b"}}]})",         // a quote would end the value
             R"({"core_options": [{"options": {"x": "a\nb"}}]})",         // a control character
             R"({"core_options": [{"options": {"x-y": "a"}}]})",          // not an option's name
             R"({"core_options": [{"options": {"": "a"}}]})",
             R"({"core_options": [{"devices": {"families": ["rk3566"]}}]})",   // no options
             R"({"core_options": [{"options": {"x": "a"}, "when": 1}]})", // unknown key
             R"({"core_options": [{"options": {"x": "a"}, "devices": {"gpu": "mali"}}]})",
             R"({"core_options": {"options": {"x": "a"}}})",
             "not json",
         }) {
        error.clear();
        EXPECT_FALSE(nanolinux::parseCoreOptions(bad, emudefs::Kind::RetroArch, &out, &error)) << bad;
        EXPECT_FALSE(error.empty()) << bad;
    }
}

// Review fix for #53: ROM seeding's readiness is the platform's (the EmulatorPaths seam's
// romSeedReady). The shared test read Android's storage and bridge keys, which nothing on Linux
// writes, so on Linux the seeding waited 120 seconds and gave up, every time. Linux is ready once
// Nano's first frame is out (sys.boot_completed) and the session's drive list is read with no drive
// on its way; none of Android's keys is needed. Round 2 (S1): the list counts only once the boot's
// first drive scan has happened, since the session's first list is empty whatever is plugged in;
// the signal is the session's sys.thimsy.boot.deferred_done (rcD reaped, its waiting uevents
// read), not rcD's deferred-done breadcrumb alone. Last in this file: it installs the platform.
TEST(RomSeedReady, LinuxWaitsForTheFirstFrameAndTheDriveList) {
    compat_test::ScratchDir dir;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
    std::unique_ptr<nanoplat::Platform> owned(new nanoplat::Platform());
    nanoplat::Platform* platform = owned.get();
    nanoplat::install(std::move(owned));
    const std::string file = dir / "volumes.json";
    const std::string card = dir / "AAAA-0001";
    bool cardMounted = false;
    int serial = 0;
    const auto publish = [&](const std::string& volumes) {
        FILE* f = fopen(file.c_str(), "wb");
        ASSERT_TRUE(f != nullptr);
        fputs(("{\"version\": 1, \"volumes\": [" + volumes + "]}\n").c_str(), f);
        fclose(f);
        property_set("sys.thimsy.volumes.serial", std::to_string(++serial).c_str());
    };
    const auto drive = [&](const char* state) {
        return "{\"id\": \"AAAA-0001\", \"state\": \"" + std::string(state) + "\", \"path\": \"" + card +
               "\", \"kind\": \"sd\"}";
    };

    EXPECT_FALSE(nanoseam::romSeedReady());   // nothing yet: no first frame, no Volumes
    property_set("sys.boot_completed", "1");
    EXPECT_FALSE(nanoseam::romSeedReady());   // the platform has no Volumes
    nanolinux::VolumesOptions o;
    o.file = file;
    o.storageDir = dir.path();
    o.isMount = [&](const std::string& p) { return p == card && cardMounted; };
    o.bootMarksDir = dir / "boot";
    o.uptime = [] { return 10.0; };   // the seconds since boot, against the breadcrumbs' 9.50
    ASSERT_EQ(mkdir(o.bootMarksDir.c_str(), 0755), 0);
    const auto mark = [&](const char* name) {
        FILE* f = fopen((o.bootMarksDir + "/" + name).c_str(), "wb");
        ASSERT_TRUE(f != nullptr);
        fputs("9.50\n", f);
        fclose(f);
    };
    platform->volumes = nanolinux::makeVolumes(o);
    EXPECT_FALSE(nanoseam::romSeedReady());   // the session's list is not there
    publish("");
    EXPECT_FALSE(nanoseam::romSeedReady());   // the session's first list: no drive scanned yet
    mark("deferred-start");
    EXPECT_FALSE(nanoseam::romSeedReady());   // rcD is announcing the drives (D10cards)
    mark("deferred-done");
    EXPECT_FALSE(nanoseam::romSeedReady());   // rcD done; the session has not read its events yet
    property_set("sys.thimsy.boot.deferred_done", "1");
    EXPECT_TRUE(nanoseam::romSeedReady());    // scanned, no drive: internal storage, ready
    publish(drive("checking"));
    EXPECT_FALSE(nanoseam::romSeedReady());   // the games drive is being checked
    publish(drive("mounted"));
    EXPECT_FALSE(nanoseam::romSeedReady());   // listed mounted, its mount not showing yet
    cardMounted = true;
    EXPECT_TRUE(nanoseam::romSeedReady());    // the games drive is mounted
    // None of Android's keys were set (ext_storage_ready, the bridge's generations).
    EXPECT_EQ(property_get_int32("sys.gammaos.nano.net_generation", 0), 0);
    EXPECT_FALSE(property_get_bool("sys.gammaos.nano.ext_storage_ready", false));
    property_set("sys.boot_completed", "0");
    EXPECT_FALSE(nanoseam::romSeedReady());   // before the first frame, whatever the drives
    platform->volumes.reset();                // it holds this test's isMount
}
