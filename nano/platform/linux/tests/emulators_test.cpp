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
// EmulatorPaths seam's BIOS layout from the definitions (the BIOS path fixtures). Last, the same over
// the definitions the image ships (ShippedDefinitions).

#include "Emulators.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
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
#include "NanoDsLayoutIo.h"
#include "NanoEmuDefs.h"
#include "NanoJson.h"
#include "NanoPlatform.h"
#include "Volumes.h"
#include "compat_test_util.h"
#include "platform/seams/EmulatorPaths.h"

#ifndef PLAT_TEST_DATA_DIR
#error "platform.mk defines PLAT_TEST_DATA_DIR"
#endif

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

// Definitions for these tests, in the shipped ones' form but not their copies: PPSSPP's devices block is
// made up, to have an emulator a device hides (the shipped one shows everywhere). The shipped ones
// themselves are ShippedDefinitions' below.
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
// A program started through a wrapper script of its own folder.
const char kWrappedDef[] = R"({"schema": 1, "id": "exampleds", "name": "Example DS", "kind": "standalone",
  "packages": ["com.example.exampleds"], "systems": ["nds"], "extensions": [".nds", ".zip"],
  "config": {"home": "/storage/.config/exampleds", "main": "/storage/.config/exampleds/config/exampleds.cfg"},
  "launch": {"linux": [{"id": "exampleds", "argv": ["/usr/share/exampleds/exampleds-run", "{file.path}"], "sdl": true}]}})";

// SeedlessDS's (mods/emulators/seedlessds.json, parity-17).
const char kSeedlessDef[] = R"({"schema": 1, "id": "seedlessds", "name": "SeedlessDS", "kind": "standalone",
  "packages": ["com.seedlessds.app"], "systems": ["nds"], "extensions": [".nds", ".zip"],
  "defaults": [{"system": "nds"}],
  "config": {"home": "/storage/.config/seedlessds",
             "main": "/storage/.config/seedlessds/shared_prefs/seedless_config.xml"},
  "bios": [{"slot": "seedlessds", "dir": "{home}/system"}],
  "launch": {"linux": [{"id": "seedlessds", "argv": ["/usr/bin/seedlessds", "{file.path}"],
                        "env": {"HOME": "/storage"}, "hook": "linked", "sdl": true}]}})";

// mods/emulators/joey64.json, cut down (CU-JOEY64-LINUX-2).
const char kJoey64Def[] = R"({"schema": 1, "id": "joey64", "name": "Joey64", "kind": "standalone",
  "packages": ["com.joeysretro.joey64"], "systems": ["n64", "n64dd"], "extensions": [".z64", ".ndd"],
  "config": {"home": "/storage/.local/share/joey64"},
  "bios": [{"slot": "joey64", "dir": "{card}/emulator_config/joey64/bios", "no_card_dir": "{home}/files/bios"}],
  "defaults": [{"system": "n64"}, {"system": "n64dd"}],
  "launch": {"linux": [{"id": "joey64", "argv": ["/usr/share/thimsy/joey64/joey64-run", "{file.path}"],
                        "sdl": true, "hook": "linked"},
                       {"id": "app", "argv": ["/usr/share/thimsy/joey64/joey64-run"], "sdl": true, "hook": "linked"}]}})";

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
    o.defs = emudefs::LoadOptions();
    o.defs->root = dir.path();   // never this computer's own definitions
    o.facts = emudefs::DeviceFacts{"rk3566", 1024};
    EXPECT_FALSE(nanolinux::makeEmulators(o)->coreInstalled("snes9x_libretro_android.so"));
}

TEST_F(EmulatorsTest, NoDefinitionNoApp) {
    EXPECT_FALSE(emus->appInstalled("org.ppsspp.ppsspp"));
    EXPECT_FALSE(emus->appInstalled("com.retroarch.aarch64"));
    EXPECT_FALSE(emus->appInstalled("com.example.exampleds"));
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
        mkdirs(root + "/usr/share/exampleds");
        mkdirs(root + "/usr/share/thimsy/portmaster");   // W40-D10's start and run-port
    }
    void define(const std::string& folder, const std::string& name, const std::string& text) {
        writeText(root + folder + "/" + name + ".json", text.c_str());
    }
    void install(const std::string& program) {
        mkdirs(root + program.substr(0, program.rfind('/')));
        writeText(root + program, "#!/bin/sh\n");
        ASSERT_EQ(chmod((root + program).c_str(), 0755), 0);
    }
    void installCore(const std::string& core) {
        mkdirs(root + "/usr/lib/libretro");
        writeText(root + "/usr/lib/libretro/" + core + "_libretro.so", "\x7f" "ELF");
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
                          std::make_pair("scummvm", kScummvmDef), std::make_pair("exampleds", kWrappedDef)})
        define(emudefs::kImageDir, d.first, d.second);
    install("/usr/bin/retroarch");
    install("/usr/bin/ppsspp");
    install("/usr/share/exampleds/exampleds-run");   // ScummVM is defined, not installed
    std::optional<std::vector<nanoplat::PadActionApp>> apps = make({"rk3566", 1024})->padActionApps();
    ASSERT_TRUE(apps.has_value());
    std::vector<std::string> got;
    for (const nanoplat::PadActionApp& a : *apps) got.push_back(a.id + "=" + a.label);
    EXPECT_EQ(got, (std::vector<std::string>{"exampleds=Example DS", "ppsspp=PPSSPP", "retroarch=RetroArch"}));
    // OA-22: PPSSPP's devices block leaves rk3326 out.
    got.clear();
    apps = make({"rk3326", 1024})->padActionApps();
    ASSERT_TRUE(apps.has_value());
    for (const nanoplat::PadActionApp& a : *apps) got.push_back(a.id);
    EXPECT_EQ(got, (std::vector<std::string>{"exampleds", "retroarch"}));
}

// A core's own definition (mods/emulators/bsnes.json) offers no scope: its games run as RetroArch's
// definition, so rules saved for it would never act. The list is by name, not in the files' order.
TEST_F(DefinitionsTest, PerAppActionsHasOneScopeForRetroArchAndIsSortedByName) {
    define(emudefs::kImageDir, "bsnes", R"({"schema": 1, "id": "bsnes", "name": "bsnes", "kind": "retroarch",
  "systems": ["snes"], "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "launch": {"linux": [{"id": "bsnes", "core": "bsnes", "core_file": "{core}_libretro.so",
                        "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"]}]}})");
    define(emudefs::kImageDir, "retroarch", kRetroarchDef);
    define(emudefs::kImageDir, "a-player", R"({"schema": 1, "id": "a-player", "name": "Zed", "kind": "standalone",
  "systems": ["psp"], "extensions": [".iso"],
  "launch": {"linux": [{"id": "zed", "argv": ["/usr/bin/zed", "{file.path}"]}]}})");
    install("/usr/bin/retroarch");
    install("/usr/bin/zed");
    std::optional<std::vector<nanoplat::PadActionApp>> apps = make({"rk3588", 8192})->padActionApps();
    ASSERT_TRUE(apps.has_value());
    std::vector<std::string> got;
    for (const nanoplat::PadActionApp& a : *apps) got.push_back(a.id);
    EXPECT_EQ(got, (std::vector<std::string>{"retroarch", "a-player"}));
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

// CU-APP-ICONS: a listed app has its definition's icon while the file is there; without one it is still
// listed, with "" (Nano's placeholder).
TEST_F(DefinitionsTest, ApplicationsNamesEachAppsIcon) {
    const auto app = [](const std::string& id, const std::string& icon) {
        return R"({"schema": 1, "id": ")" + id + R"(", "name": ")" + id + R"(", "kind": "app", )" + icon +
               R"("launch": {"linux": [{"id": "x", "argv": ["/usr/bin/tool"]}]}})";
    };
    define(emudefs::kImageDir, "a", app("a", R"("icon": "/usr/share/thimsy/app-icons/a.png", )"));
    define(emudefs::kImageDir, "b", app("b", R"("icon": "/usr/share/thimsy/app-icons/b.png", )"));   // not installed
    define(nanolinux::kUserDefinitionsDir, "c", app("c", ""));
    install("/usr/bin/tool");
    install("/usr/share/thimsy/app-icons/a.png");
    std::optional<std::vector<nanoplat::ListedApp>> apps = make({"rk3566", 1024})->applications();
    ASSERT_TRUE(apps.has_value());
    ASSERT_EQ(apps->size(), 3u);
    const std::string end = "/usr/share/thimsy/app-icons/a.png";
    ASSERT_GE((*apps)[0].icon.size(), end.size());
    EXPECT_EQ((*apps)[0].icon.substr((*apps)[0].icon.size() - end.size()), end);
    EXPECT_EQ(access((*apps)[0].icon.c_str(), R_OK), 0);
    EXPECT_EQ((*apps)[1].icon, "");
    EXPECT_EQ((*apps)[2].icon, "");
    // The user's own picture, in their definition's folder; one from elsewhere leaves the app without one,
    // while an image definition with such a mistake is refused.
    const std::string user = nanolinux::kUserDefinitionsDir;
    define(nanolinux::kUserDefinitionsDir, "c", app("c", R"("icon": ")" + user + R"(/c/icon.png", )"));
    define(nanolinux::kUserDefinitionsDir, "d", app("d", R"("icon": ")" + user + R"(/c/icon.png", )"));
    define(emudefs::kImageDir, "e", app("e", R"("icon": "/data/e.png", )"));
    install(user + "/c/icon.png");
    apps = make({"rk3566", 1024})->applications();
    ASSERT_TRUE(apps.has_value());
    std::vector<std::string> got;
    for (const nanoplat::ListedApp& a : *apps) got.push_back(a.label + (a.icon.empty() ? "" : "=icon"));
    EXPECT_EQ(got, (std::vector<std::string>{"a=icon", "b", "c=icon", "d"}));
}

// Per-App Actions and Launch App listed PortMaster twice, its games and its browser: the games' row says so.
TEST_F(DefinitionsTest, PerAppActionsTellsPortMastersGamesFromItsBrowser) {
    define(emudefs::kImageDir, "portmaster", kPortsDef);
    define(emudefs::kImageDir, "portmaster-gui", kPortsGuiDef);
    install("/usr/share/thimsy/portmaster/run-port");
    std::optional<std::vector<nanoplat::PadActionApp>> apps = make({"rk3566", 1024})->padActionApps();
    ASSERT_TRUE(apps.has_value());
    ASSERT_EQ(apps->size(), 1u);
    EXPECT_EQ((*apps)[0].label, "PortMaster");   // the only one of the name
    install("/usr/share/thimsy/portmaster/start");
    auto emus = make({"rk3566", 1024});
    apps = emus->padActionApps();
    ASSERT_TRUE(apps.has_value());
    std::vector<std::string> got;
    for (const nanoplat::PadActionApp& a : *apps) got.push_back(a.id + "=" + a.label);
    EXPECT_EQ(got, (std::vector<std::string>{"portmaster-gui=PortMaster", "portmaster=PortMaster games"}));
    ASSERT_EQ(emus->platformSystems().size(), 1u);
    EXPECT_EQ(emus->platformSystems()[0].name, "PortMaster");   // the playlist's name stays
}

// Parity item 19 (Q6): a standalone with an "app" launch entry (one that starts it with no content) is
// in Applications under its first package, the key Android's background_pkgs holds; one without such an
// entry (Mupen64Plus, which has no screen of its own) is not.
TEST_F(DefinitionsTest, ApplicationsListsStandalonesThatStartWithoutAGame) {
    define(emudefs::kImageDir, "ppsspp", R"({"schema": 1, "id": "ppsspp", "name": "PPSSPP", "kind": "standalone",
  "packages": ["org.ppsspp.ppsspp", "org.ppsspp.ppssppgold"], "systems": ["psp"], "extensions": [".iso"],
  "launch": {"linux": [{"id": "ppsspp", "argv": ["/usr/bin/ppsspp", "--fullscreen", "{file.path}"]},
                       {"id": "app", "argv": ["/usr/bin/ppsspp", "--fullscreen"]}]}})");
    define(emudefs::kImageDir, "flycast", R"({"schema": 1, "id": "flycast", "name": "Flycast", "kind": "standalone",
  "packages": ["com.flycast.emulator"], "systems": ["dreamcast"], "extensions": [".chd"],
  "launch": {"linux": [{"id": "flycast", "argv": ["/usr/bin/flycast", "{file.path}"]},
                       {"id": "app", "argv": ["/usr/bin/flycast"]}]}})");
    define(emudefs::kImageDir, "scummvm", R"({"schema": 1, "id": "scummvm", "name": "ScummVM", "kind": "standalone",
  "packages": ["org.scummvm.scummvm"], "systems": ["scummvm"], "extensions": [".scummvm"],
  "launch": {"linux": [{"id": "scummvm", "argv": ["/usr/bin/scummvm", "{file.content}"]},
                       {"id": "app", "argv": ["/usr/bin/scummvm", "--fullscreen", "--config={config}"]}]}})");
    define(emudefs::kImageDir, "mupen64plus", R"({"schema": 1, "id": "mupen64plus", "name": "Mupen64Plus",
  "kind": "standalone", "packages": ["org.mupen64plusae.v3.fzurita"], "systems": ["n64"], "extensions": [".z64"],
  "launch": {"linux": [{"id": "mupen64plus", "argv": ["/usr/bin/mupen64plus", "{file.path}"]}]}})");
    for (const char* bin : {"/usr/bin/ppsspp", "/usr/bin/flycast", "/usr/bin/scummvm", "/usr/bin/mupen64plus"})
        install(bin);
    std::optional<std::vector<nanoplat::ListedApp>> apps = make({"rk3566", 2048})->applications();
    ASSERT_TRUE(apps.has_value());
    std::vector<std::string> got;
    for (const nanoplat::ListedApp& a : *apps) got.push_back(a.package + "=" + a.label);
    EXPECT_EQ(got, (std::vector<std::string>{"com.flycast.emulator=Flycast", "org.ppsspp.ppsspp=PPSSPP",
                                             "org.scummvm.scummvm=ScummVM"}));
}

// CU-ARCD-RA-MENU: RetroArch is in Applications under its package, once, with its icon. The definitions of
// single cores start the same program and are not apps of their own.
TEST_F(DefinitionsTest, ApplicationsListsRetroArchOnce) {
    const std::string text = R"({"schema": 1, "id": "retroarch", "name": "RetroArch", "kind": "retroarch",
  "icon": "/usr/share/thimsy/app-icons/retroarch.png", "packages": ["com.retroarch.aarch64", "com.retroarch"],
  "systems": ["snes"], "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "launch": {"linux": [{"id": "retroarch", "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"],
                        "core_file": "{core}_libretro.so", "frontend": "libretro"}]}})";
    define(emudefs::kImageDir, "retroarch", text);
    for (const char* id : {"bsnes", "swanstation"})
        define(emudefs::kImageDir, id, R"({"schema": 1, "id": ")" + std::string(id) + R"(", "name": ")" + id +
                                               R"(", "kind": "retroarch", "systems": ["snes"], "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "launch": {"linux": [{"id": ")" + id + R"(", "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"],
                        "core": ")" + id + R"(", "core_file": "{core}_libretro.so"}]}})");
    std::optional<std::vector<nanoplat::ListedApp>> apps = make({"rk3566", 1024})->applications();
    ASSERT_TRUE(apps.has_value());
    EXPECT_TRUE(apps->empty());   // its program is not in this image
    install("/usr/bin/retroarch");
    install("/usr/share/thimsy/app-icons/retroarch.png");
    apps = make({"rk3566", 1024})->applications();
    ASSERT_TRUE(apps.has_value());
    ASSERT_EQ(apps->size(), 1u);
    EXPECT_EQ((*apps)[0].package, "com.retroarch.aarch64");
    EXPECT_EQ((*apps)[0].label, "RetroArch");
    EXPECT_EQ((*apps)[0].icon, root + "/usr/share/thimsy/app-icons/retroarch.png");
}

TEST_F(DefinitionsTest, APortDefinitionBringsThePortMasterPlaylist) {
    define(emudefs::kImageDir, "portmaster", kPortsDef);
    EXPECT_TRUE(make({"rk3566", 1024})->platformSystems().empty());   // run-port is not installed
    install("/usr/share/thimsy/portmaster/run-port");
    std::vector<nanoplat::PlatformSystem> systems = make({"rk3566", 1024})->platformSystems();
    ASSERT_EQ(systems.size(), 1u);
    EXPECT_EQ(systems[0].romDir, "ports");
    EXPECT_EQ(systems[0].name, "PortMaster");
    EXPECT_EQ(systems[0].shortName, "PM");
    EXPECT_EQ(systems[0].folder, "/roms/ports");
    EXPECT_EQ(systems[0].package, "emu:portmaster");
    EXPECT_EQ(systems[0].exts, ".sh");
    EXPECT_EQ(systems[0].gamelist, "/roms/ports/gamelist.xml");   // gamelist-merge.py's, beside the ports
    EXPECT_EQ(systems[0].icon, "");   // the definition names none
    // Safe mode (S-26b) sets ports aside, and the playlist with them.
    EXPECT_TRUE(make({"rk3566", 1024}, true)->platformSystems().empty());
}

TEST_F(DefinitionsTest, APortWithoutAPictureHasThePortDefinitionsIcon) {
    const std::string icon = "/usr/share/thimsy/app-icons/portmaster-gui.png";
    std::string def = kPortsDef;
    def.insert(def.find("\"systems\""), "\"icon\": \"" + icon + "\", ");
    define(emudefs::kImageDir, "portmaster", def.c_str());
    install("/usr/share/thimsy/portmaster/run-port");
    std::vector<nanoplat::PlatformSystem> systems = make({"rk3566", 1024})->platformSystems();
    ASSERT_EQ(systems.size(), 1u);
    EXPECT_EQ(systems[0].icon, "");   // not in this image: Nano's placeholder
    install(icon);
    systems = make({"rk3566", 1024})->platformSystems();
    ASSERT_EQ(systems.size(), 1u);
    EXPECT_EQ(systems[0].icon, root + icon);
}

TEST_F(DefinitionsTest, BrowsersListTheRunnableBrowserDefinitions) {
    // CU-BROWSER: nano_browsers.txt's lines, and the generation bump a running Nano re-reads by
    // (a property, so this test has a store of its own).
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
    const char* kCogDef = R"({"schema": 1, "id": "cog", "name": "Cog", "kind": "app", "browser": true,
      "launch": {"linux": [{"id": "browser", "argv": ["/usr/libexec/thimsy/cog-start", "{url}"]}]}})";
    define(emudefs::kImageDir, "cog", kCogDef);
    define(emudefs::kImageDir, "ppsspp", kPpssppDef);
    install("/usr/bin/ppsspp");
    auto emus = make({"rk3566", 2048});
    EXPECT_TRUE(emus->listsBrowsers());
    std::optional<std::vector<nanoplat::BrowserApp>> browsers = emus->browsers();
    ASSERT_TRUE(browsers.has_value());
    EXPECT_TRUE(browsers->empty());   // cog-start is not installed: no browser row's target
    mkdirs(root + "/usr/libexec/thimsy");
    install("/usr/libexec/thimsy/cog-start");
    emus = make({"rk3566", 2048});
    browsers = emus->browsers();
    ASSERT_TRUE(browsers.has_value());
    ASSERT_EQ(browsers->size(), 1u);
    EXPECT_EQ((*browsers)[0].package, "emu:cog");
    EXPECT_EQ((*browsers)[0].label, "Cog");
    EXPECT_EQ((*browsers)[0].component, "emu:cog/browser");
    const std::string file = root + "/data/system/nano_browsers.txt";
    property_set("sys.gammaos.nano.browsers_generation", "7");
    ASSERT_TRUE(nanolinux::publishBrowserList(*browsers, file));
    FILE* f = fopen(file.c_str(), "rb");
    ASSERT_TRUE(f != nullptr);
    char buf[256] = {};
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    EXPECT_EQ(std::string(buf, n), "emu:cog|Cog|emu:cog/browser\n");
    char gen[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.browsers_generation", gen, "");
    EXPECT_EQ(std::string(gen), "8");
    ASSERT_TRUE(nanolinux::publishBrowserList({}, file));   // none: an empty file, still a bump
    property_get("sys.gammaos.nano.browsers_generation", gen, "");
    EXPECT_EQ(std::string(gen), "9");
    struct stat st;
    ASSERT_EQ(stat(file.c_str(), &st), 0);
    EXPECT_EQ(st.st_size, 0);   // the browser listed before is gone
}

// A user's browser whose name has a '|', the file's separator: the row keeps its three fields.
TEST_F(DefinitionsTest, ABrowsersNameKeepsTheListsFields) {
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
    define(nanolinux::kUserDefinitionsDir, "mine", R"({"schema": 1, "id": "mine", "name": "Web|Mine", "kind": "app",
      "browser": true, "launch": {"linux": [{"id": "browser", "argv": ["/usr/bin/mine", "{url}"]}]}})");
    install("/usr/bin/mine");
    const std::optional<std::vector<nanoplat::BrowserApp>> browsers = make({"rk3566", 2048})->browsers();
    ASSERT_TRUE(browsers.has_value());
    const std::string file = root + "/browsers.txt";
    ASSERT_TRUE(nanolinux::publishBrowserList(*browsers, file));
    EXPECT_EQ(compat_test::readFile(file), "emu:mine|Web Mine|emu:mine/browser\n");
}

// main_linux's publish at start: the key that shows Nano's Applications row, and the browser list.
TEST_F(DefinitionsTest, PublishAppsListedShowsApplicationsOnlyWithSomethingToList) {
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir)));
    const std::string file = root + "/browsers.txt";
    ASSERT_EQ(setenv("THIMSY_BROWSERS_FILE", file.c_str(), 1), 0);
    define(emudefs::kImageDir, "cog", R"({"schema": 1, "id": "cog", "name": "Cog", "kind": "app", "browser": true,
      "launch": {"linux": [{"id": "browser", "argv": ["/usr/bin/cog", "{url}"]}]}})");
    char listed[PROPERTY_VALUE_MAX] = {};
    nanolinux::publishAppsListed(*make({"rk3566", 1024}));   // defined, not installed
    property_get(nanolinux::kAppsListedKey, listed, "");
    EXPECT_EQ(std::string(listed), "0");
    install("/usr/bin/cog");
    nanolinux::publishAppsListed(*make({"rk3566", 1024}));
    property_get(nanolinux::kAppsListedKey, listed, "");
    EXPECT_EQ(std::string(listed), "1");
    EXPECT_EQ(compat_test::readFile(file), "emu:cog|Cog|emu:cog/browser\n");
    unsetenv("THIMSY_BROWSERS_FILE");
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
                          std::make_pair("scummvm", kScummvmDef), std::make_pair("exampleds", kWrappedDef)})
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
    EXPECT_EQ(l.slotDirs.count("scummvm"), 0u);   // ScummVM's goes through its settings' extrapath
    EXPECT_EQ(l.scummvmIni, "/storage/.config/scummvm/scummvm.ini");
    EXPECT_EQ(l.scummvmExtraDefault, "/storage/.local/share/scummvm/extra");
    ASSERT_EQ(l.allowedRoots.size(), 1u);
    EXPECT_EQ(l.allowedRoots[0], "/storage");
    EXPECT_EQ(l.cardRoot, "/storage/1234-ABCD");
    // Installed: the definitions and the programs; an Android-only emulator never is.
    ASSERT_TRUE(static_cast<bool>(l.installed));
    EXPECT_TRUE(l.installed("com.retroarch.aarch64"));
    EXPECT_TRUE(l.installed("org.ppsspp.ppsspp"));
    EXPECT_FALSE(l.installed("org.scummvm.scummvm"));   // defined, not installed here
    EXPECT_FALSE(l.installed("com.example.exampleds"));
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
    // Android's apps with a romseed writer and no Linux definition: never installed here. (SeedlessDS
    // has one since parity-17: SeedlessDsIsInstalledButItsRomFolderIsNotSeeded.)
    for (const char* pkg : {"org.dolphinemu.dolphinemu", "com.armsx2", "org.azahar_emu.azahar",
                            "me.magnum.melondualds", "com.seedlessds.app"})
        EXPECT_FALSE(nanolinux::romSeedInstalledFor(defs.defs, {"rk3566", 1024}, root, pkg)) << pkg;
}

// parity-17 (CU-SEEDLESS-LINUX-6): with its definition and program, SeedlessDS is installed for
// seeding, but its writer edits rom_library.xml, SeedlessDS's own game library, which the Linux
// frontend does not have (Nano is the library): the settings file stays "", so the writer is inert.
TEST_F(DefinitionsTest, SeedlessDsIsInstalledButItsRomFolderIsNotSeeded) {
    define(emudefs::kImageDir, "seedlessds", kSeedlessDef);
    install("/usr/bin/seedlessds");
    emudefs::LoadOptions lo;
    lo.root = root;
    const emudefs::LoadResult defs = emudefs::load(lo);
    ASSERT_TRUE(defs.errors.empty()) << (defs.errors.empty() ? std::string() : defs.errors[0]);
    EXPECT_TRUE(nanolinux::romSeedInstalledFor(defs.defs, {"rk3566", 1024}, root, "com.seedlessds.app"));
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(defs.defs, "com.seedlessds.app"), "");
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

// YabaSanshiro 2's BIOS folder and the settings file that names the BIOS come from one definition, the
// first with the slot, wherever its files are; a definition with no settings file names none.
TEST(BiosLayout, Yaba2sSettingsFileIsItsOwnDefinitions) {
    auto def = [](const char* id, const char* home, const char* main, const char* slot) {
        emudefs::Definition d;
        d.id = id;
        d.configHome = home;
        d.configMain = main;
        emudefs::BiosTarget t;
        t.slot = slot;
        t.dir = "{home}/bios";
        d.bios.push_back(t);
        return d;
    };
    const auto shipped = def("yabasanshiro2", "/storage/.config/yabasanshiro2",
                             "/storage/.config/yabasanshiro2/yabasanshiro2.ini", "yabasanshiro2");
    const auto moved = def("mine", "/storage/yaba", "/storage/yaba/conf/settings.ini", "yabasanshiro2");
    const auto bare = def("bare", "/storage/yaba", "", "yabasanshiro2");
    const auto other = def("other", "/storage/other", "/storage/other/o.ini", "flycast");
    android::nanobios::Layout l;
    l.yaba2Ini = "/left/over";
    nanolinux::biosLayoutFor("", {other}, {"rk3566", 1024}, "", &l);
    EXPECT_EQ(l.yaba2Ini, "");
    nanolinux::biosLayoutFor("", {other, shipped}, {"rk3566", 1024}, "", &l);
    EXPECT_EQ(l.slotDirs["yabasanshiro2"], "/storage/.config/yabasanshiro2/bios");
    EXPECT_EQ(l.yaba2Ini, "/storage/.config/yabasanshiro2/yabasanshiro2.ini");
    nanolinux::biosLayoutFor("", {moved, shipped}, {"rk3566", 1024}, "", &l);
    EXPECT_EQ(l.slotDirs["yabasanshiro2"], "/storage/yaba/bios");
    EXPECT_EQ(l.yaba2Ini, "/storage/yaba/conf/settings.ini");
    nanolinux::biosLayoutFor("", {bare, shipped}, {"rk3566", 1024}, "", &l);
    EXPECT_EQ(l.slotDirs["yabasanshiro2"], "/storage/yaba/bios");
    EXPECT_EQ(l.yaba2Ini, "");   // never another definition's file
}

// A user's own second ScummVM, loaded after the shipped one: the extra folder and the settings file it is
// written into are both the first one's.
TEST(BiosLayout, ASecondScummvmDoesNotMoveTheFirstOnesExtraFolder) {
    auto def = [](const char* id, const char* main, const char* extra) {
        emudefs::Definition d;
        d.id = id;
        d.configMain = main;
        d.gameList = "scummvm_ini";
        emudefs::BiosTarget t;
        t.slot = "scummvm";
        t.dir = extra;
        d.bios.push_back(t);
        return d;
    };
    const auto shipped = def("scummvm", "/storage/.config/scummvm/scummvm.ini", "/storage/.local/share/scummvm/extra");
    const auto mine = def("scummvm-git", "/storage/.config/scummvm-git/scummvm.ini", "/storage/.config/scummvm-git/extra");
    android::nanobios::Layout l;
    nanolinux::biosLayoutFor("", {shipped, mine}, {"rk3566", 1024}, "", &l);
    EXPECT_EQ(l.scummvmIni, "/storage/.config/scummvm/scummvm.ini");
    EXPECT_EQ(l.scummvmExtraDefault, "/storage/.local/share/scummvm/extra");
    nanolinux::biosLayoutFor("", {mine}, {"rk3566", 1024}, "", &l);   // the same layout again: nothing left over
    EXPECT_EQ(l.scummvmIni, "/storage/.config/scummvm-git/scummvm.ini");
    EXPECT_EQ(l.scummvmExtraDefault, "/storage/.config/scummvm-git/extra");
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
                            "com.example.exampleds", ""})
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
// (JOEY64_HOME), seeded with plain paths; the same rules keep it under /storage and its home.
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

// The writers that run here are RetroArch's and those romSeedSettingsFileFor names a file for (one
// rule: a second list left Joey64 unseeded unless it was a system's player). YabaSanshiro 2's and
// SeedlessDS's are the Android apps' libraries, and Nano is the library on Linux, so seedersOf leaves
// them out; every other Android writer is inert the same way.
TEST(RomSeedWriterOnPlatform, EveryWriterWithASettingsFileAndRetroArch) {
    auto def = [](const char* id, std::vector<std::string> pkgs, const char* home, const std::string& main) {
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
        def("joey64", {"com.joeysretro.joey64"}, "/storage/.local/share/joey64", ""),
        def("yabasanshiro2", {"org.devmiyax.yabasanshioro2"}, "/storage/.config/yabasanshiro2",
            "/storage/.config/yabasanshiro2/yaba.ini"),
        def("seedlessds", {"com.seedlessds.app"}, "/storage/.local/share/seedlessds", ""),
        def("mupen64plus", {"org.mupen64plusae.v3.fzurita"}, "/storage/.config/mupen64plus",
            "/storage/.config/mupen64plus/mupen64plus.cfg"),
    };
    for (const char* pkg : {"com.retroarch.aarch64", "com.flycast.emulator", "org.ppsspp.ppsspp",
                            "org.ppsspp.ppssppgold", "com.joeysretro.joey64"})
        EXPECT_TRUE(nanolinux::romSeedWriterOnPlatformFor(defs, pkg)) << pkg;
    for (const char* pkg : {"org.devmiyax.yabasanshioro2", "com.seedlessds.app", "com.example.exampleds",
                            "org.dolphinemu.dolphinemu", "io.github.lime3ds.android",
                            "org.mupen64plusae.v3.fzurita", ""})
        EXPECT_FALSE(nanolinux::romSeedWriterOnPlatformFor(defs, pkg)) << pkg;
    // No file, no writer: Joey64's root outside the data partition, and no definitions at all.
    EXPECT_FALSE(nanolinux::romSeedWriterOnPlatformFor(
        {def("joey64", {"com.joeysretro.joey64"}, "/etc/joey64", "")}, "com.joeysretro.joey64"));
    EXPECT_TRUE(nanolinux::romSeedWriterOnPlatformFor({}, "com.retroarch.aarch64"));
    EXPECT_FALSE(nanolinux::romSeedWriterOnPlatformFor({}, "com.flycast.emulator"));
}

// The menu asks romSeedWriterOnPlatform first (seedersOf), then romSeedSettingsFile: a package only the
// second one knows is never seeded (as Joey64 once was). RetroArch is the one writer whose file
// is the Launcher seam's.
TEST(RomSeedWriterOnPlatform, EveryPackageWithASettingsFileHasAWriterAndTheOtherWayRound) {
    for (const char* pkg : {"com.retroarch.aarch64", "com.flycast.emulator", "org.ppsspp.ppsspp", "org.ppsspp.ppssppgold",
                            "com.joeysretro.joey64", "org.devmiyax.yabasanshioro2", "com.seedlessds.app",
                            "me.magnum.melondualds", "com.armsx2", "org.dolphinemu.dolphinemu", "org.azahar_emu.azahar",
                            "org.mupen64plusae.v3.fzurita"}) {
        emudefs::Definition d;
        d.id = "x";
        d.packages = {pkg};
        d.configHome = "/storage/.config/x";
        const bool psp = std::string(pkg).compare(0, 10, "org.ppsspp") == 0;
        d.configMain = std::string("/storage/.config/x/") + (psp ? "ppsspp.ini" : "emu.cfg");
        const bool file = !nanolinux::romSeedSettingsFileFor({d}, pkg).empty();
        const bool launcherSeam = std::string(pkg) == "com.retroarch.aarch64";
        EXPECT_EQ(nanolinux::romSeedWriterOnPlatformFor({d}, pkg), file || launcherSeam) << pkg;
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
    ra.configHome = "/";
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({ra}, false), "/saves");
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({ra}, true), "/states");
    ra.configHome = "//";   // the slashes trimmed to the root, then no doubled slash
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({ra}, false), "/saves");
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor({ra}, true), "/states");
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

// CU-YABA2-LINUX-1: with no package list, a runnable definition makes a catalog
// standalone ready. (The firmware counts the package list alone.)
TEST_F(DefinitionsTest, CatalogReadyFollowsTheDefinitions) {
    define(emudefs::kImageDir, "ppsspp", kPpssppDef);
    auto emus = make({"rk3566", 1024});
    EXPECT_FALSE(emus->catalogAppReady("org.ppsspp.ppsspp", false));   // defined, not installed
    EXPECT_TRUE(emus->choicesReady());   // the definitions are read: that nothing runs is an answer
    install("/usr/bin/ppsspp");
    emus = make({"rk3566", 1024});
    EXPECT_TRUE(emus->catalogAppReady("org.ppsspp.ppsspp", false));
    EXPECT_FALSE(emus->catalogAppReady("org.scummvm.scummvm", false));   // no definition
    EXPECT_FALSE(emus->catalogAppReady("org.scummvm.scummvm", true));   // nor by a stray packages.list
}

TEST_F(EmulatorsTest, NoDefinitionsNoDefaults) {
    // The image's defaults come from its definitions (CU-CORES-1); with none, there are none, and Nano
    // seeds no store from this platform. Nor does a heal choose from nothing.
    EXPECT_TRUE(emus->imageDefaults().empty());
    EXPECT_FALSE(emus->choicesReady());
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
// The shipped DoubleCherryGB shows on every device; "tst" is a made-up one, for the name's capitals below.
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
    // parity-03: only installed emulators are defaults, so the image ships them all here.
    for (const char* core : {"fceumm", "mgba", "gpsp", "mame2003_plus", "mamearcade",
                             "mednafen_saturn", "pcsx_rearmed"})
        installCore(core);
    install("/usr/bin/ppsspp");
    install("/bin/bash");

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


// parity-03: a default names only an emulator installed on this image, with ordered fallbacks.
const char kRetroarchN64Saturn[] = R"({"schema": 1, "id": "retroarch", "name": "RetroArch",
  "kind": "retroarch", "packages": ["com.retroarch.aarch64"], "systems": ["n64", "saturn"],
  "extensions": "core_info",
  "cores": {"dir": "/usr/lib/libretro", "info_dir": "/usr/share/libretro/info"},
  "defaults": [
    {"system": "n64", "core": "mupen64plus_next"},
    {"system": "saturn", "core": "yabasanshiro"},
    {"system": "saturn", "core": "mednafen_saturn", "devices": {"families": ["rk3588"]}}
  ],
  "launch": {"linux": [{"id": "retroarch", "argv": ["/usr/bin/retroarch", "-L", "{core.path}", "{file.path}"],
                        "core_file": "{core}_libretro.so", "frontend": "libretro", "hook": "linked"}]}})";
const char kMupenDefaults[] = R"({"schema": 1, "id": "mupen64plus", "name": "Mupen64Plus",
  "kind": "standalone", "packages": ["org.mupen64plusae.v3.fzurita"], "systems": ["n64"],
  "extensions": [".z64"], "defaults": [{"system": "n64"}],
  "launch": {"linux": [{"id": "mupen64plus", "argv": ["/usr/bin/mupen64plus", "{file.path}"], "sdl": true}]}})";

TEST_F(DefinitionsTest, ImageDefaultsSkipAnEmulatorThatIsNotInstalled) {
    define(emudefs::kImageDir, "ppsspp", kPpssppDefaults);   // visible, program missing
    EXPECT_EQ(bySystem(make({"rk3566", 1024})->imageDefaults()).count("psp"), 0u);
    install("/usr/bin/ppsspp");
    EXPECT_EQ(bySystem(make({"rk3566", 1024})->imageDefaults())["psp"].package, "org.ppsspp.ppsspp");
}

TEST_F(DefinitionsTest, ImageDefaultsSkipACoreThatIsNotInstalled) {
    define(emudefs::kImageDir, "retroarch", kRetroarchN64Saturn);
    auto d = bySystem(make({"rk3566", 1024})->imageDefaults());
    EXPECT_EQ(d.count("n64"), 0u);
    EXPECT_EQ(d.count("saturn"), 0u);
    installCore("yabasanshiro");
    d = bySystem(make({"rk3566", 1024})->imageDefaults());
    EXPECT_EQ(d["saturn"].coreSo, "yabasanshiro_libretro_android.so");
    EXPECT_EQ(d.count("n64"), 0u);
}

TEST_F(DefinitionsTest, ImageDefaultsFallToTheStandaloneWhenTheCoreIsMissing) {
    define(emudefs::kImageDir, "retroarch", kRetroarchN64Saturn);
    define(emudefs::kImageDir, "mupen64plus", kMupenDefaults);
    install("/usr/bin/mupen64plus");   // the mupen64plus_next core is not in the image
    const auto d = bySystem(make({"rk3566", 1024})->imageDefaults());
    EXPECT_EQ(d.at("n64").package, "org.mupen64plusae.v3.fzurita");
    EXPECT_TRUE(d.at("n64").coreSo.empty());
}

TEST_F(DefinitionsTest, ImageDefaultsPreferRetroArchWhenBothAreInstalled) {
    define(emudefs::kImageDir, "mupen64plus", kMupenDefaults);
    define(emudefs::kImageDir, "retroarch", kRetroarchN64Saturn);
    install("/usr/bin/mupen64plus");
    installCore("mupen64plus_next");
    const auto d = bySystem(make({"rk3566", 1024})->imageDefaults());
    EXPECT_EQ(d.at("n64").coreSo, "mupen64plus_next_libretro_android.so");
}

TEST_F(DefinitionsTest, ADeviceSpecificDefaultStillWins) {
    define(emudefs::kImageDir, "retroarch", kRetroarchN64Saturn);
    define(emudefs::kImageDir, "mednafen-saturn", kSaturnDef);
    installCore("yabasanshiro");
    installCore("mednafen_saturn");
    EXPECT_EQ(bySystem(make({"rk3588", 8192})->imageDefaults()).at("saturn").coreSo,
              "mednafen_saturn_libretro_android.so");
    // The specific core not installed: the plain installed one is the default there too.
    ASSERT_EQ(remove((root + "/usr/lib/libretro/mednafen_saturn_libretro.so").c_str()), 0);
    EXPECT_EQ(bySystem(make({"rk3588", 8192})->imageDefaults()).at("saturn").coreSo,
              "yabasanshiro_libretro_android.so");
}

// Also a standalone's, over the RetroArch core that is the default elsewhere.
TEST_F(DefinitionsTest, ADeviceSpecificStandaloneWinsOverRetroArchsPlainCore) {
    std::string mupen = kMupenDefaults;
    const std::string plain = R"({"system": "n64"})";
    mupen.replace(mupen.find(plain), plain.size(), R"({"system": "n64", "devices": {"families": ["rk3588"]}})");
    define(emudefs::kImageDir, "mupen64plus", mupen.c_str());
    define(emudefs::kImageDir, "retroarch", kRetroarchN64Saturn);
    install("/usr/bin/mupen64plus");
    installCore("mupen64plus_next");
    EXPECT_EQ(bySystem(make({"rk3588", 8192})->imageDefaults())["n64"].package, "org.mupen64plusae.v3.fzurita");
    EXPECT_EQ(bySystem(make({"rk3566", 1024})->imageDefaults())["n64"].coreSo,
              "mupen64plus_next_libretro_android.so");
}

// Joey64 is the n64 and 64DD default on every device, the 1 GB ARC-S and the 2 GB ARC-D alike (the design's open
// question 1, decided (b)), and its library is an Applications entry. Mupen64Plus, whose file comes after Joey64's,
// is N64's default only on an image without Joey64 (only installed emulators count, CU-PARITY03-2).
TEST_F(DefinitionsTest, Joey64IsTheN64DefaultOnEveryDeviceAndAnApplication) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDefaults);
    define(emudefs::kImageDir, "joey64", kJoey64Def);
    define(emudefs::kImageDir, "mupen64plus", kMupenDefaults);
    install("/usr/bin/mupen64plus");
    installCore("fceumm");
    auto without = bySystem(make({"rk3566", 1000})->imageDefaults());
    EXPECT_EQ(without["n64"].package, "org.mupen64plusae.v3.fzurita");
    EXPECT_EQ(without.count("n64dd"), 0u);
    install("/usr/share/thimsy/joey64/joey64-run");
    for (int ram : {1000, 2000}) {
        auto d = bySystem(make({"rk3566", ram})->imageDefaults());
        EXPECT_EQ(d["n64"].package, "com.joeysretro.joey64") << ram;
        EXPECT_EQ(d["n64dd"].package, "com.joeysretro.joey64") << ram;
        EXPECT_TRUE(d["n64"].coreSo.empty()) << ram;
        EXPECT_EQ(d["nes"].coreSo, "fceumm_libretro_android.so") << ram;
    }
    for (int ram : {1000, 2000}) {
        std::optional<std::vector<nanoplat::ListedApp>> apps = make({"rk3566", ram})->applications();
        ASSERT_TRUE(apps.has_value());
        std::vector<std::string> got;
        for (const nanoplat::ListedApp& a : *apps) got.push_back(a.package + "=" + a.label);
        EXPECT_EQ(got, (std::vector<std::string>{"com.joeysretro.joey64=Joey64"})) << ram;
        EXPECT_TRUE(make({"rk3566", ram})->appInstalled("com.joeysretro.joey64")) << ram;
    }
}

TEST_F(DefinitionsTest, AUserDefinitionsDefaultsAreNotRead) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDefaults);
    installCore("fceumm");
    define(nanolinux::kUserDefinitionsDir, "ppsspp", kPpssppDefaults);
    auto d = bySystem(make({"rk3566", 1024})->imageDefaults());
    EXPECT_EQ(d.count("psp"), 0u);
    EXPECT_EQ(d.count("nes"), 1u);
}

// A user definition in a shipped one's place keeps the shipped one's defaults, and is what starts.
TEST_F(DefinitionsTest, AReplacedDefinitionKeepsItsDefaults) {
    define(emudefs::kImageDir, "ppsspp", kPpssppDefaults);
    define(nanolinux::kUserDefinitionsDir, "ppsspp", R"({"schema": 1, "id": "ppsspp", "name": "Mine",
      "kind": "standalone", "systems": ["psp"], "launch": {"linux": [{"id": "p", "argv": ["/usr/bin/mine"]}]}})");
    EXPECT_EQ(bySystem(make({"rk3566", 1024})->imageDefaults()).count("psp"), 0u);   // not installed
    install("/usr/bin/mine");
    auto d = bySystem(make({"rk3566", 1024})->imageDefaults());
    ASSERT_EQ(d.count("psp"), 1u);
    EXPECT_EQ(d["psp"].package, "org.ppsspp.ppsspp");
}

TEST_F(DefinitionsTest, ImageDefaultsAreReadOnce) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDefaults);
    installCore("fceumm");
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
// Not the shipped entries, which set the software renderer and no more: two that overlap, for the merge.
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
// read), not rcD's deferred-done breadcrumb alone. The only test here that installs the platform,
// which a process may do once.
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
    EXPECT_FALSE(nanoseam::romFoldersReady());
    publish(drive("mounted"));
    EXPECT_FALSE(nanoseam::romSeedReady());   // listed mounted, its mount not showing yet
    cardMounted = true;
    EXPECT_TRUE(nanoseam::romSeedReady());    // the games drive is mounted
    EXPECT_TRUE(nanoseam::romFoldersReady());
    // None of Android's keys were set (ext_storage_ready, the bridge's generations).
    EXPECT_EQ(property_get_int32("sys.gammaos.nano.net_generation", 0), 0);
    EXPECT_FALSE(property_get_bool("sys.gammaos.nano.ext_storage_ready", false));
    property_set("sys.boot_completed", "0");
    EXPECT_FALSE(nanoseam::romSeedReady());   // before the first frame, whatever the drives
    platform->volumes.reset();                // it holds this test's isMount
}

// ---- SeedlessDS (parity-17, DECISIONS.md CU-SEEDLESS-LINUX) ----

// A definition the user made for an older image: a BIOS slot the installer no longer knows and the old
// "folders" key are left out, and the emulator still starts. The image's own must name known slots.
TEST_F(DefinitionsTest, AUserDefinitionWithARetiredBiosSlotStillStarts) {
    const char kOld[] = R"({"schema": 1, "id": "myds", "name": "My DS", "kind": "standalone",
      "packages": ["com.example.myds"], "systems": ["nds"], "extensions": [".nds"],
      "config": {"home": "/storage/.config/myds"}, "folders": {"saves": "{home}/backup"},
      "bios": [{"slot": "retired_slot", "dir": "{home}/system"}, {"slot": "retroarch", "dir": "{home}/ra"}],
      "launch": {"linux": [{"id": "myds", "argv": ["/usr/bin/myds", "{file.path}"], "sdl": true}]}})";
    install("/usr/bin/myds");
    emudefs::LoadOptions lo;
    lo.root = root;
    lo.userDirs = {nanolinux::kUserDefinitionsDir};

    define(nanolinux::kUserDefinitionsDir, "myds", kOld);
    emudefs::LoadResult r = emudefs::load(lo);
    ASSERT_EQ(r.defs.size(), 1u);
    EXPECT_TRUE(r.errors.empty());
    ASSERT_EQ(r.notes.size(), 1u);
    EXPECT_NE(r.notes[0].find("retired_slot"), std::string::npos);
    ASSERT_EQ(r.defs[0].bios.size(), 1u);   // the slot it does know is kept
    EXPECT_EQ(r.defs[0].bios[0].slot, "retroarch");
    EXPECT_TRUE(make({"rk3566", 1024})->appInstalled("com.example.myds"));

    ASSERT_EQ(unlink((root + nanolinux::kUserDefinitionsDir + "/myds.json").c_str()), 0);
    define(emudefs::kImageDir, "myds", kOld);
    r = emudefs::load(lo);
    EXPECT_TRUE(r.defs.empty());
    ASSERT_EQ(r.errors.size(), 1u);
    EXPECT_NE(r.errors[0].find("retired_slot"), std::string::npos);
}

// The owner, 2026-12-27: an emulator the user adds is in Game Systems under its own name. Each system it
// plays, with the file types of the entry that starts it; the shipped ones are in the catalog already.
TEST_F(DefinitionsTest, AUsersOwnEmulatorIsListedForEachOfItsSystems) {
    const char kMine[] = R"({"schema": 1, "id": "myds", "name": "My DS", "kind": "standalone",
      "packages": ["com.example.myds"], "systems": ["nds", "gba"], "extensions": [".nds", ".zip"],
      "config": {"home": "/storage/.config/myds"},
      "launch": {"linux": [{"id": "myds", "argv": ["/usr/bin/myds", "{file.path}"], "sdl": true},
                           {"id": "gba", "systems": ["gba", "gb"], "extensions": [".gba"],
                            "argv": ["/usr/bin/myds", "--gba", "{file.path}"], "sdl": true},
                           {"id": "app", "argv": ["/usr/bin/myds"], "sdl": true}]}})";
    define(emudefs::kImageDir, "ppsspp", kPpssppDef);
    install("/usr/bin/ppsspp");
    define(nanolinux::kUserDefinitionsDir, "myds", kMine);
    auto rows = [](nanoplat::Emulators& e) {
        std::vector<std::string> out;
        for (const nanoplat::OwnEmulator& o : e.ownEmulators())
            out.push_back(o.name + "|" + o.package + "|" + (o.packages.empty() ? "" : o.packages[0]) + "|" + o.system +
                          "|" + o.exts);
        return out;
    };
    EXPECT_TRUE(rows(*make({"rk3566", 1024})).empty());   // its program is not there
    install("/usr/bin/myds");
    EXPECT_EQ(rows(*make({"rk3566", 1024})),
              (std::vector<std::string>{"My DS|emu:myds|com.example.myds|nds|.nds,.zip",
                                        "My DS|emu:myds|com.example.myds|gba|.gba",
                                        "My DS|emu:myds|com.example.myds|gb|.gba"}));
    EXPECT_TRUE(rows(*make({"rk3566", 1024}, true)).empty());   // safe mode: the image's only
}

// One in a shipped definition's place is the user's too; one this device hides, an app and a port are not
// game system emulators.
TEST_F(DefinitionsTest, OnlyAUsersStandaloneThatRunsHereIsListed) {
    std::string mine = kPpssppDef;
    mine.replace(mine.find("\"PPSSPP\""), 8, "\"My PSP\"");
    define(emudefs::kImageDir, "ppsspp", kPpssppDef);
    install("/usr/bin/ppsspp");
    EXPECT_TRUE(make({"rk3566", 1024})->ownEmulators().empty());
    define(nanolinux::kUserDefinitionsDir, "ppsspp", mine);
    const std::vector<nanoplat::OwnEmulator> own = make({"rk3566", 1024})->ownEmulators();
    ASSERT_EQ(own.size(), 1u);
    EXPECT_EQ(own[0].name, "My PSP");
    EXPECT_EQ(own[0].system, "psp");
    EXPECT_EQ(own[0].packages[0], "org.ppsspp.ppsspp");
    EXPECT_TRUE(make({"rk3326", 1024})->ownEmulators().empty());   // its devices block leaves this one out

    for (const char* kind : {"app", "port"})
        define(nanolinux::kUserDefinitionsDir, std::string("my") + kind,
               std::string(R"({"schema": 1, "id": "my)") + kind + R"(", "name": "Mine", "kind": ")" + kind +
                   R"(", "systems": ["ports"],
               "launch": {"linux": [{"id": "run", "argv": ["/usr/bin/ppsspp"]}]}})");
    const std::unique_ptr<nanoplat::Emulators> emus = make({"rk3566", 1024});
    const std::optional<std::vector<nanoplat::ListedApp>> apps = emus->applications();   // both are loaded
    ASSERT_TRUE(apps.has_value());
    ASSERT_EQ(apps->size(), 1u);
    EXPECT_EQ((*apps)[0].package, "emu:myapp");
    ASSERT_EQ(emus->platformSystems().size(), 1u);
    EXPECT_EQ(emus->platformSystems()[0].package, "emu:myport");
    EXPECT_EQ(emus->ownEmulators().size(), 1u);
}

// PR 160: thimsy-session refuses these three, so Nano must not list an emulator from them.
TEST_F(DefinitionsTest, AUsersFileTheSessionCannotReadIsRefused) {
    install("/usr/bin/ppsspp");
    emudefs::LoadOptions lo;
    lo.root = root;
    lo.userDirs = {nanolinux::kUserDefinitionsDir};
    lo.readable = nanolinux::sessionCanRead;
    const std::string good = kPpssppDef;
    define(nanolinux::kUserDefinitionsDir, "ppsspp", good.c_str());
    EXPECT_EQ(emudefs::load(lo).defs.size(), 1u);
    define(nanolinux::kUserDefinitionsDir, "ppsspp", ("\xEF\xBB\xBF" + good).c_str());   // saved by a Windows editor
    EXPECT_EQ(emudefs::load(lo).defs.size(), 1u);
    const std::string twice = "{\n\"id\": \"ppsspp\"," + good.substr(1);
    const std::string latin1 = "{\n\"notes\": [\"Pok\xe9mon\"]," + good.substr(1);
    const std::string comma = good.substr(0, good.rfind('}')) + ",\n}";
    for (const std::string& bad : {twice, latin1, comma}) {
        define(nanolinux::kUserDefinitionsDir, "ppsspp", bad.c_str());
        const emudefs::LoadResult r = emudefs::load(lo);
        EXPECT_TRUE(r.defs.empty()) << bad;
        ASSERT_EQ(r.errors.size(), 1u) << bad;
        EXPECT_NE(r.errors[0].find("ppsspp.json: line "), std::string::npos) << r.errors[0];
    }
}

// The BIOS slot the schema and NanoEmuDefs accept, and its folder: the definition's system folder.
TEST_F(DefinitionsTest, SeedlessDsBiosSlotIsItsSystemFolder) {
    define(emudefs::kImageDir, "seedlessds", kSeedlessDef);
    install("/usr/bin/seedlessds");
    emudefs::LoadOptions lo;
    lo.root = root;
    const emudefs::LoadResult defs = emudefs::load(lo);
    ASSERT_TRUE(defs.errors.empty()) << (defs.errors.empty() ? std::string() : defs.errors[0]);
    ASSERT_EQ(defs.defs.size(), 1u);
    android::nanobios::Layout l;
    nanolinux::biosLayoutFor("/storage/1234-ABCD", defs.defs, {"rk3566", 1024}, root, &l);
    EXPECT_EQ(l.slotDirs["seedlessds"], "/storage/.config/seedlessds/system");
    nanolinux::biosLayoutFor("", defs.defs, {"rk3566", 1024}, root, &l);
    EXPECT_EQ(l.slotDirs["seedlessds"], "/storage/.config/seedlessds/system");   // no card: the same
    ASSERT_TRUE(static_cast<bool>(l.installed));
    EXPECT_TRUE(l.installed("com.seedlessds.app"));
}

// The nds default is SeedlessDS's, by its package.
TEST_F(DefinitionsTest, SeedlessDsIsTheNdsDefault) {
    define(emudefs::kImageDir, "retroarch", kRetroarchDefaults);
    define(emudefs::kImageDir, "seedlessds", kSeedlessDef);
    install("/usr/bin/seedlessds");
    auto d = bySystem(make({"rk3566", 1024})->imageDefaults());
    ASSERT_EQ(d.count("nds"), 1u);
    EXPECT_EQ(d["nds"].package, "com.seedlessds.app");
    EXPECT_TRUE(d["nds"].coreSo.empty());
    EXPECT_TRUE(make({"rk3566", 1024})->appInstalled("com.seedlessds.app"));
}

TEST_F(DefinitionsTest, SeedlessDataDirIsTheRunnableDefinitionsConfigHome) {
    define(emudefs::kImageDir, "seedlessds", kSeedlessDef);
    emudefs::LoadOptions lo;
    lo.root = root;
    emudefs::LoadResult defs = emudefs::load(lo);
    EXPECT_EQ(nanolinux::seedlessDataDirFor(defs.defs, {"rk3566", 1024}, root), "");   // not installed
    install("/usr/bin/seedlessds");
    defs = emudefs::load(lo);
    EXPECT_EQ(nanolinux::seedlessDataDirFor(defs.defs, {"rk3566", 1024}, root), "/storage/.config/seedlessds");
    EXPECT_EQ(nanolinux::seedlessDataDirFor({}, {"rk3566", 1024}, root), "");
    // A user definition in the shipped one's place cannot point Nano's writes outside /storage.
    lo.userDirs = {nanolinux::kUserDefinitionsDir};
    std::string text = kSeedlessDef;
    const std::string home = "\"home\": \"/storage/.config/seedlessds\"";
    text.replace(text.find(home), home.size(), "\"home\": \"/etc/seedlessds\"");
    define(nanolinux::kUserDefinitionsDir, "seedlessds", text.c_str());
    defs = emudefs::load(lo);
    ASSERT_NE(nanolinux::runnableDefinition(defs.defs, "com.seedlessds.app", {"rk3566", 1024}, root), nullptr);
    EXPECT_EQ(nanolinux::seedlessDataDirFor(defs.defs, {"rk3566", 1024}, root), "");
}

TEST(SeedlessPrefsVersion, OneNumber) {
    EXPECT_EQ(nanolinux::seedlessPrefsVersion("111\n"), 111);
    EXPECT_EQ(nanolinux::seedlessPrefsVersion(" 115 "), 115);
    EXPECT_EQ(nanolinux::seedlessPrefsVersion(""), -1);
    EXPECT_EQ(nanolinux::seedlessPrefsVersion("1.0.1"), -1);
    EXPECT_EQ(nanolinux::seedlessPrefsVersion("111 112"), -1);
}

// The DS layout step's places on Linux: SeedlessDS only, its config home, prefs-version, never Dual
// Screen, and the shared file Io, with which the shared step writes 1.0.1's files under
// /storage/.config/seedlessds/shared_prefs.
TEST_F(DefinitionsTest, DsLayoutPlacesForSeedlessDs) {
    define(emudefs::kImageDir, "seedlessds", kSeedlessDef);
    emudefs::LoadOptions lo;
    lo.root = root;
    emudefs::LoadResult defs = emudefs::load(lo);
    android::nanodsl::Screens screens;
    screens.mode = android::nanodsl::Mode::kHandheld;
    screens.main = {640, 480};
    screens.panel = {640, 480};
    android::nanodsl::Places p;
    p.pkg = "com.seedlessds.app";
    // Not installed: nothing (no Io).
    nanolinux::dsLayoutPlacesFor(p.pkg, defs.defs, {"rk3566", 1024}, root, screens, "111\n", {}, &p);
    EXPECT_FALSE(static_cast<bool>(p.io.read));
    install("/usr/bin/seedlessds");
    defs = emudefs::load(lo);
    // WatermelonDS and Azahar have no Linux definition: nothing.
    for (const char* other : {"me.magnum.melondualds", "org.azahar_emu.azahar"}) {
        android::nanodsl::Places o;
        o.pkg = other;
        nanolinux::dsLayoutPlacesFor(other, defs.defs, {"rk3566", 1024}, root, screens, "111\n", {}, &o);
        EXPECT_FALSE(static_cast<bool>(o.io.read)) << other;
    }
    nanolinux::dsLayoutPlacesFor(p.pkg, defs.defs, {"rk3566", 1024}, root, screens, "111\n",
                                 {"com.retroarch.aarch64"}, &p);
    ASSERT_TRUE(static_cast<bool>(p.io.read));
    EXPECT_FALSE(static_cast<bool>(p.io.relabel));
    EXPECT_EQ(p.seedlessData, "/storage/.config/seedlessds");
    EXPECT_EQ(p.seedlessVersion, 111);
    EXPECT_FALSE(p.seedlessDual);
    EXPECT_EQ(p.seedlessRotation, 0);
    EXPECT_EQ(p.running, (std::set<std::string>{"com.retroarch.aarch64"}));
    EXPECT_EQ(p.screens.main, (android::nanodsl::Size{640, 480}));
    // Dual Screen never reaches the step on Linux: one output per game.
    android::nanodsl::Screens dual = screens;
    dual.mode = android::nanodsl::Mode::kDual;
    dual.second = {1920, 1080};
    android::nanodsl::Places q;
    q.pkg = p.pkg;
    nanolinux::dsLayoutPlacesFor(q.pkg, defs.defs, {"rk3566", 1024}, root, dual, "115", {}, &q);
    EXPECT_EQ(q.screens.mode, android::nanodsl::Mode::kDocked);
    EXPECT_EQ(q.screens.second, (android::nanodsl::Size{}));
    EXPECT_EQ(q.seedlessVersion, 115);

    // The shared step with these places: 1.0.1's files under the config home, through the shared file Io.
    p.choicesFile = root + "/choices.json";
    p.sidecar = root + "/owned.json";
    p.romPath = "/storage/1234-ABCD/roms/nds/Game.nds";
    p.running.clear();
    EXPECT_EQ(android::nanodsl::run(p).ran, android::nanodsl::Ran::kNotSetUp);   // no shared_prefs yet
    ASSERT_EQ(p.io.mkdirs("/storage/.config/seedlessds/shared_prefs"), 0);
    const android::nanodsl::Result r = android::nanodsl::run(p);
    ASSERT_EQ(r.ran, android::nanodsl::Ran::kWritten);
    std::string text;
    ASSERT_TRUE(p.io.read("/storage/.config/seedlessds/shared_prefs/seedless_config.xml", &text));
    EXPECT_NE(text.find("sharp_bilinear"), std::string::npos);
    EXPECT_NE(text.find("name=\"_RotationMode\" value=\"0\""), std::string::npos) << text;
    // 640x480: SeedlessDS's own Side by Side Big + Little, no moves (CU-DS-SIDE-DEFAULT).
    EXPECT_NE(text.find("name=\"_DefaultLayout\" value=\"1\""), std::string::npos) << text;
    ASSERT_TRUE(p.io.read("/storage/.config/seedlessds/shared_prefs/ctrl_layout.xml", &text));
    EXPECT_NE(text.find("name=\"top_scale\" value=\"1.0\""), std::string::npos) << text;
    EXPECT_EQ(android::nanodsl::run(p).ran, android::nanodsl::Ran::kUnchanged);
    // While SeedlessDS runs, nothing is written.
    p.running = {"com.seedlessds.app"};
    EXPECT_EQ(android::nanodsl::run(p).ran, android::nanodsl::Ran::kRunning);
    // 1.0.4's prefs-version: left alone.
    p.running.clear();
    p.seedlessVersion = nanolinux::seedlessPrefsVersion("115");
    EXPECT_EQ(android::nanodsl::run(p).ran, android::nanodsl::Ran::kNotSetUp);
}

// A launch turned by the app's Screen Orientation lays its screens out on the turned window; the layout
// step used the landscape panel for it, so a portrait SeedlessDS had its screens side by side off the edge.
TEST_F(DefinitionsTest, TheDsLayoutIsForTheTurnedScreen) {
    using android::nanodsl::Size;
    // A portrait-native panel (mounted turned by 90) and a landscape one.
    EXPECT_EQ(nanolinux::launchedSize({480, 640}, 0), (Size{480, 640}));
    EXPECT_EQ(nanolinux::launchedSize({480, 640}, 90), (Size{640, 480}));
    EXPECT_EQ(nanolinux::launchedSize({480, 640}, 180), (Size{480, 640}));
    EXPECT_EQ(nanolinux::launchedSize({480, 640}, 270), (Size{640, 480}));
    EXPECT_EQ(nanolinux::launchedSize({640, 480}, 0), (Size{640, 480}));
    EXPECT_EQ(nanolinux::launchedSize({640, 480}, 270), (Size{480, 640}));

    define(emudefs::kImageDir, "seedlessds", kSeedlessDef);
    install("/usr/bin/seedlessds");
    emudefs::LoadOptions lo;
    lo.root = root;
    const emudefs::LoadResult defs = emudefs::load(lo);
    std::string layout[2];
    int at = 0;
    for (const Size main : {Size{640, 480}, Size{480, 640}}) {
        android::nanodsl::Screens screens;
        screens.mode = android::nanodsl::Mode::kHandheld;
        screens.main = main;
        screens.panel = {640, 480};
        android::nanodsl::Places p;
        p.pkg = "com.seedlessds.app";
        const std::string dir = root + "/turn" + std::to_string(at);
        mkdir(dir.c_str(), 0755);
        nanolinux::dsLayoutPlacesFor(p.pkg, defs.defs, {"rk3566", 1024}, root, screens, "111", {}, &p);
        ASSERT_TRUE(static_cast<bool>(p.io.read));
        EXPECT_EQ(p.screens.main, main);
        p.seedlessData = "/turn" + std::to_string(at);
        p.choicesFile = dir + "/choices.json";
        p.sidecar = dir + "/owned.json";
        ASSERT_EQ(p.io.mkdirs(p.seedlessData + "/shared_prefs"), 0);
        ASSERT_EQ(android::nanodsl::run(p).ran, android::nanodsl::Ran::kWritten);
        ASSERT_TRUE(p.io.read(p.seedlessData + "/shared_prefs/ctrl_layout.xml", &layout[at]));
        std::string config;
        ASSERT_TRUE(p.io.read(p.seedlessData + "/shared_prefs/seedless_config.xml", &config));
        layout[at] += config;
        at++;
    }
    EXPECT_NE(layout[0], layout[1]);
}

// The step's files, the shared Io: a link is never read or written through, a rewrite keeps the file's
// mode, a new file and a new folder take their folder's.
TEST_F(DefinitionsTest, DsLayoutFilesKeepModesAndFollowNoLink) {
    const android::nanodsl::Io io = android::nanodsl::fileIo(root);
    EXPECT_FALSE(static_cast<bool>(io.relabel));
    ASSERT_EQ(io.mkdirs("/storage"), 0);
    ASSERT_EQ(chmod((root + "/storage").c_str(), 0750), 0);
    ASSERT_EQ(io.mkdirs("/storage/x/y"), 0);
    EXPECT_TRUE(io.isDir("/storage/x/y"));
    EXPECT_EQ(io.write("/storage/x/y/a.xml", "one"), ENOENT);   // write needs the file
    ASSERT_EQ(io.create("/storage/x/y/a.xml", "one"), 0);
    struct stat st;
    ASSERT_EQ(stat((root + "/storage/x/y").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0750u);
    ASSERT_EQ(stat((root + "/storage/x/y/a.xml").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0660u);
    ASSERT_EQ(chmod((root + "/storage/x/y/a.xml").c_str(), 0640), 0);   // not 0600, the mode a rewrite's new file starts with
    ASSERT_EQ(io.write("/storage/x/y/a.xml", "two"), 0);
    std::string t;
    ASSERT_TRUE(io.read("/storage/x/y/a.xml", &t));
    EXPECT_EQ(t, "two");
    ASSERT_EQ(stat((root + "/storage/x/y/a.xml").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 07777, 0640u);
    ASSERT_EQ(symlink((root + "/storage/x/y/a.xml").c_str(), (root + "/storage/x/y/l.xml").c_str()), 0);
    EXPECT_FALSE(io.read("/storage/x/y/l.xml", &t));
    EXPECT_NE(io.create("/storage/x/y/l.xml", "three"), 0);
    ASSERT_TRUE(io.read("/storage/x/y/a.xml", &t));
    EXPECT_EQ(t, "two");
    // Nor a file in a folder that is a link.
    ASSERT_EQ(symlink((root + "/storage/x/y").c_str(), (root + "/storage/x/d").c_str()), 0);
    EXPECT_NE(io.write("/storage/x/d/a.xml", "three"), 0);
    EXPECT_NE(io.create("/storage/x/d/b.xml", "three"), 0);
    EXPECT_NE(io.mkdirs("/storage/x/d/z"), 0);
    EXPECT_FALSE(io.isDir("/storage/x/y/z"));
    ASSERT_TRUE(io.read("/storage/x/y/a.xml", &t));
    EXPECT_EQ(t, "two");
}

// A settings file too large to be read is not written over either: what is in it stays.
TEST_F(DefinitionsTest, DsLayoutFilesLeaveOneTooLargeToRead) {
    const android::nanodsl::Io io = android::nanodsl::fileIo(root);
    ASSERT_EQ(io.mkdirs("/storage/x"), 0);
    ASSERT_EQ(io.create("/storage/x/a.xml", "the player's"), 0);
    const std::string file = root + "/storage/x/a.xml";
    const off_t size = (16 << 20) + 1;
    ASSERT_EQ(truncate(file.c_str(), size), 0);
    std::string t;
    EXPECT_FALSE(io.read("/storage/x/a.xml", &t));
    EXPECT_EQ(io.write("/storage/x/a.xml", "short"), EFBIG);
    EXPECT_EQ(io.create("/storage/x/a.xml", "short"), EFBIG);
    struct stat st;
    ASSERT_EQ(stat(file.c_str(), &st), 0);
    EXPECT_EQ(st.st_size, size);
}

namespace {

// ---- The definitions the image ships (mods/emulators), all of them, with everything they run installed ----
//
// The tests above use definitions of their own. These read the real ones with Nano's own code and hold
// them to linux/tests/fixtures/shipped-emulators.json: each device's cores and default emulators.
// linux/tests/test_emulator_defs.py checks its copy of the rules against the same table, and
// test_defaults_installed.py that every tier's image holds the table's cores and the programs.
class ShippedDefinitions : public DefinitionsTest {
 protected:
    void SetUp() override {
        DefinitionsTest::SetUp();
        const std::string repo = std::string(PLAT_TEST_DATA_DIR) + "/../../../../..";
        ASSERT_TRUE(android::njson::parse(
            compat_test::readFile(repo + "/linux/tests/fixtures/shipped-emulators.json"), &table));
        for (const char* key : {"devices", "cores", "hidden_cores", "defaults"})
            ASSERT_TRUE(table.find(key) != nullptr) << key;
        // A copy, as thimsy-emulators installs them: every .json file of the folder.
        size_t files = 0;
        DIR* d = opendir((repo + "/mods/emulators").c_str());
        ASSERT_TRUE(d != nullptr);
        while (const dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name.size() <= 5 || name.compare(name.size() - 5, 5, ".json") != 0) continue;
            writeText(root + emudefs::kImageDir + "/" + name, compat_test::readFile(repo + "/mods/emulators/" + name));
            files++;
        }
        closedir(d);
        emudefs::LoadOptions lo;
        lo.root = root;
        loaded = emudefs::load(lo);
        for (const std::string& e : loaded.errors) ADD_FAILURE() << e;
        ASSERT_GT(files, 0u);
        ASSERT_EQ(loaded.defs.size(), files);   // none refused, none left out
        for (const emudefs::Definition& def : loaded.defs)
            for (const emudefs::LinuxLaunch& e : def.launch) install(e.argv[0]);
        for (const android::njson::Value& core : table.find("cores")->arr) installCore(core.str);
        // The library name core options are filed under is the core's own, from its info file.
        mkdirs(root + "/usr/share/libretro/info");
        writeText(root + "/usr/share/libretro/info/mednafen_psx_hw_libretro.info", "corename = \"Beetle PSX HW\"\n");
    }
    // Every family of the table with its memory, and a device whose family and memory are not known.
    std::vector<emudefs::DeviceFacts> devices() const {
        std::vector<emudefs::DeviceFacts> out;
        for (const auto& kv : table.find("devices")->obj) out.push_back({kv.first, kv.second.asInt()});
        out.push_back({"", 0});
        return out;
    }

    // Whether an entry of the table's defaults_not_on leaves this family out.
    static bool notOn(const android::njson::Value& entry, const emudefs::DeviceFacts& f) {
        for (const android::njson::Value& family : entry.find("families")->arr)
            if (family.str == f.family) return true;
        return false;
    }

    android::njson::Value table;
    emudefs::LoadResult loaded;
};

TEST_F(ShippedDefinitions, EachDeviceGetsTheTablesDefaultsAndTheyRunThere) {
    std::vector<std::string> all;
    for (const auto& kv : table.find("defaults")->obj) all.push_back(kv.first + "=" + kv.second.asString());
    ASSERT_FALSE(all.empty());
    for (const emudefs::DeviceFacts& f : devices()) {
        std::vector<std::string> want = all;
        for (const auto& kv : table.find("defaults_not_on")->obj)
            if (!notOn(kv.second, f)) want.push_back(kv.first + "=" + kv.second.find("emulator")->asString());
        // 3DS: Pocket Native, on the families named alone (CU-POCKET-NATIVE-3).
        for (const auto& kv : table.find("defaults_only_on")->obj)
            if (notOn(kv.second, f)) want.push_back(kv.first + "=" + kv.second.find("emulator")->asString());
        std::sort(want.begin(), want.end());
        auto emus = make(f);
        std::vector<std::string> got;
        for (const nanoplat::SystemEmulator& e : emus->imageDefaults()) {
            got.push_back(e.system + "=" + (e.coreSo.empty() ? e.package
                                                             : "core:" + nanolinux::launcher::coreName(e.coreSo)));
            EXPECT_TRUE(emus->coreInstalled(e.coreSo) && emus->appInstalled(e.package)) << f.family << " " << got.back();
        }
        std::sort(got.begin(), got.end());
        EXPECT_EQ(got, want) << "on " << f.family;
    }
}

TEST_F(ShippedDefinitions, EachDeviceHidesTheTablesCoresAndNoOthers) {
    const android::njson::Value& hidden = *table.find("hidden_cores");
    for (const emudefs::DeviceFacts& f : devices()) {
        auto emus = make(f);
        for (const android::njson::Value& core : table.find("cores")->arr) {
            bool shown = true;
            if (const android::njson::Value* families = hidden.find(core.str))
                for (const android::njson::Value& family : families->arr) shown = shown && family.str != f.family;
            EXPECT_EQ(emus->coreInstalled(core.str + "_libretro_android.so"), shown) << core.str << " on " << f.family;
        }
        // Beetle PSX HW's software renderer, on the Mali devices that show the core (CU-CORES-4).
        const bool software = std::set<std::string>{"rk3399", "rk3576", "rk3588", "s922x"}.count(f.family) != 0;
        const std::vector<nanoplat::CoreOptions> options = emus->coreOptions();
        ASSERT_EQ(options.size(), software ? 1u : 0u) << f.family;
        if (!software) continue;
        EXPECT_EQ(options[0].library, "Beetle PSX HW");
        EXPECT_EQ(options[0].options, (std::vector<std::pair<std::string, std::string>>{
                                          {"beetle_psx_hw_renderer", "software"}}));
    }
}

TEST_F(ShippedDefinitions, TheMenusListTheSameAppsOnEveryDevice) {
    for (const emudefs::DeviceFacts& f : devices()) {
        auto emus = make(f);
        const auto apps = emus->applications();
        const auto scopes = emus->padActionApps();
        const auto browsers = emus->browsers();
        ASSERT_TRUE(apps && scopes && browsers);
        std::vector<std::string> got;
        for (const nanoplat::ListedApp& a : *apps) got.push_back(a.package + "=" + a.label);
        const bool xbox = !notOn(*table.find("defaults_not_on")->find("xbox"), f);   // hakuX, where it is shown
        std::vector<std::string> want{"com.flycast.emulator=Flycast", "com.joeysretro.joey64=Joey64",
                                      "emu:portmaster-gui=PortMaster", "org.ppsspp.ppsspp=PPSSPP",
                                      "com.retroarch.aarch64=RetroArch", "org.scummvm.scummvm=ScummVM",
                                      "emu:cog=Web Browser"};
        if (xbox) want.insert(want.begin() + 1, "com.rfandango.haku_x=hakuX");
        // Pocket Native, which an unknown family hides nothing of (CU-POCKET-NATIVE-3).
        const bool native = f.family.empty() || notOn(*table.find("defaults_only_on")->find("n3ds"), f);
        if (native)
            want.insert(std::find(want.begin(), want.end(), "emu:portmaster-gui=PortMaster"), "emu:pocket-native=Pocket Native");
        EXPECT_EQ(got, want) << f.family;
        got.clear();
        std::set<std::string> labels;   // no two rows alike
        for (const nanoplat::PadActionApp& a : *scopes) {
            got.push_back(a.id);
            EXPECT_TRUE(labels.insert(a.label).second) << a.label;
        }
        want = {"flycast", "joey64", "mupen64plus", "portmaster-gui", "portmaster", "ppsspp",
                "retroarch", "scummvm", "seedlessds", "cog", "yabasanshiro2"};
        if (xbox) want.insert(want.begin() + 1, "hakux");
        if (native) want.insert(std::find(want.begin(), want.end(), "portmaster-gui"), "pocket-native");
        EXPECT_EQ(got, want) << f.family;
        ASSERT_EQ(browsers->size(), 1u);
        EXPECT_EQ((*browsers)[0].component, "emu:cog/browser");
        const std::vector<nanoplat::PlatformSystem> systems = emus->platformSystems();
        ASSERT_EQ(systems.size(), 1u);
        EXPECT_EQ(systems[0].package, "emu:portmaster");
        EXPECT_EQ(systems[0].exts, ".sh");
    }
}

// What the shipped emulators keep on the card, and where (LIBRARY-FORMAT.md 4.15; CU-CARD-FILES): the card's
// side is what Android's build of each reads, the other side is where the Linux build writes.
TEST_F(ShippedDefinitions, SavesAreInAndroidsFoldersOnTheCard) {
    std::set<std::string> got;
    for (const emudefs::Definition& d : loaded.defs)
        for (const emudefs::SharedFiles& f : d.shared)
            got.insert(f.local + (f.pattern.empty() ? "" : "/" + f.pattern) + (f.link ? " -> " : " => ") + d.cardFolder +
                       (f.card.empty() ? "" : "/" + f.card) + (f.whole ? " whole" : ""));
    const std::set<std::string> want = {
            "/storage/.config/ppsspp/PSP/SAVEDATA -> ppsspp/PSP/SAVEDATA whole",
            "/storage/.config/ppsspp/PSP/PPSSPP_STATE -> ppsspp/PSP/PPSSPP_STATE",
            "/storage/.config/ppsspp/PSP/GAME -> ppsspp/PSP/GAME whole",
            "/storage/.config/ppsspp/PSP/Cheats -> ppsspp/PSP/Cheats",
            "/storage/.config/ppsspp/PSP/TEXTURES -> ppsspp/PSP/TEXTURES whole",
            "/storage/.config/ppsspp/PSP/flash0/font -> ppsspp/PSP/flash0/font",
            "/storage/.local/share/flycast/data => flycast/data",
            "/storage/.local/share/flycast -> flycast/data",
            "/storage/.local/share/scummvm/saves -> scummvm/saves",
            "/storage/.local/share/scummvm/extra -> scummvm/extra",
            "/storage/.config/yabasanshiro2/states => yabasanshiro2/states",
            "/storage/.config/yabasanshiro2/bios => yabasanshiro2/bios",
            "/storage/.config/yabasanshiro2/*.ram => yabasanshiro2",
            "/storage/.local/share/mupen64plus/save -> mupen64plus/save",
            "/storage/.local/share/hakux/files/native/states => hakux/native/states",
            "/storage/.local/share/hakux/files/native -> hakux/native whole",
            "/storage/.config/retroarch/saves -> retroarch/saves",
            "/storage/.config/retroarch/states -> retroarch/states",
            "/storage/.config/retroarch/cheats -> retroarch/cheats",
            "/storage/.config/retroarch/screenshots -> retroarch/screenshots",
            "/storage/.config/retroarch/system => retroarch/system",
            "/storage/.config/seedlessds/user/backup -> seedlessds",
            "/storage/.config/seedlessds/user/savestates -> seedlessds",
            "/storage/.config/seedlessds/system -> seedlessds/system"};
    EXPECT_EQ(got, want);
    const emudefs::Definition* joey = emudefs::byId(loaded.defs, "joey64");   // told the card; it has its own folder
    ASSERT_TRUE(joey != nullptr);
    EXPECT_EQ(joey->cardFolder, "joey64");
    // Settings never move: no emulator's settings file is in a folder that goes to the card.
    for (const emudefs::Definition& d : loaded.defs)
        for (const emudefs::SharedFiles& f : d.shared)
            if (f.pattern.empty()) {
                EXPECT_NE(d.configMain.compare(0, f.local.size() + 1, f.local + "/"), 0) << f.local;
            }
}

// Where Nano writes for the shipped emulators: BIOS files and settings, all on the data partition or
// the card. A folder misspelt in a definition would leave the emulator without its BIOS.
TEST_F(ShippedDefinitions, BiosFoldersAndSettingsFilesAreTheEmulatorsOwn) {
    const emudefs::DeviceFacts f{"rk3566", 2048};
    android::nanobios::Layout l;
    nanolinux::biosLayoutFor("/storage/1234-ABCD", loaded.defs, f, root, &l);
    EXPECT_EQ(l.slotDirs, (std::map<std::string, std::string>{
                              {"flycast", "/storage/1234-ABCD/emulator_config/flycast/data"},
                              {"hakux", "/storage/.local/share/hakux/files/console"},
                              {"hakux_c", "/storage/1234-ABCD/emulator_config/hakux/native/hdd/Partition2"},
                              {"joey64", "/storage/1234-ABCD/emulator_config/joey64/bios"},
                              {"ppsspp_font", "/storage/1234-ABCD/emulator_config/ppsspp/PSP/flash0/font"},
                              {"retroarch", "/storage/1234-ABCD/emulator_config/retroarch/system"},
                              {"seedlessds", "/storage/1234-ABCD/emulator_config/seedlessds/system"},
                              {"yabasanshiro2", "/storage/1234-ABCD/emulator_config/yabasanshiro2/bios"}}));
    nanolinux::biosLayoutFor("", loaded.defs, f, root, &l);
    EXPECT_EQ(l.slotDirs, (std::map<std::string, std::string>{
                              {"flycast", "/storage/.local/share/flycast"},
                              {"hakux", "/storage/.local/share/hakux/files/console"},
                              {"hakux_c", "/storage/.local/share/hakux/files/native/hdd/Partition2"},
                              {"joey64", "/storage/.local/share/joey64/files/bios"},
                              {"ppsspp_font", "/storage/.config/ppsspp/PSP/flash0/font"},
                              {"retroarch", "/storage/.config/retroarch/system"},
                              {"seedlessds", "/storage/.config/seedlessds/system"},
                              {"yabasanshiro2", "/storage/.config/yabasanshiro2/bios"}}));
    EXPECT_EQ(l.scummvmIni, "/storage/.config/scummvm/scummvm.ini");
    EXPECT_EQ(l.scummvmExtraDefault, "/storage/.local/share/scummvm/extra");
    EXPECT_EQ(l.yaba2Ini, "/storage/.config/yabasanshiro2/yabasanshiro2.ini");
    // The emulators whose ROM folders Nano writes have their file.
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(loaded.defs, "com.flycast.emulator"), "/storage/.config/flycast/emu.cfg");
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(loaded.defs, "org.ppsspp.ppsspp"),
              "/storage/.config/ppsspp/PSP/SYSTEM/ppsspp.ini");
    EXPECT_EQ(nanolinux::romSeedSettingsFileFor(loaded.defs, "com.joeysretro.joey64"),
              "/storage/.local/share/joey64/files/datastore/launcher_settings.preferences_pb");
    EXPECT_EQ(nanolinux::seedlessDataDirFor(loaded.defs, f, root), "/storage/.config/seedlessds");
    EXPECT_EQ(nanolinux::retroarchDefaultDirFor(loaded.defs, false), "/storage/.config/retroarch/saves");
}

// The sample a user copies from mods/emulators/README.md is taken as it stands, beside the shipped ones.
TEST_F(ShippedDefinitions, TheReadmesSampleIsAUsersEmulator) {
    const std::string readme =
        compat_test::readFile(std::string(PLAT_TEST_DATA_DIR) + "/../../../../../mods/emulators/README.md");
    const size_t start = readme.find("    {\n      \"schema\": 1,\n");
    ASSERT_NE(start, std::string::npos);
    const size_t end = readme.find("\n    }\n", start);
    ASSERT_NE(end, std::string::npos);
    writeText(root + nanolinux::kUserDefinitionsDir + "/exampleds.json", readme.substr(start, end + 7 - start));
    install(std::string(nanolinux::kUserDefinitionsDir) + "/exampleds/exampleds");
    emudefs::LoadOptions lo;
    lo.root = root;
    lo.userDirs = {nanolinux::kUserDefinitionsDir};
    const emudefs::LoadResult r = emudefs::load(lo);
    EXPECT_EQ(r.errors, std::vector<std::string>());
    EXPECT_EQ(r.notes, std::vector<std::string>());
    const emudefs::Definition* def = emudefs::byId(r.defs, "exampleds");
    ASSERT_TRUE(def != nullptr);
    EXPECT_TRUE(emudefs::installed(*def, root));
    EXPECT_EQ(def->launch[0].cwd, def->configHome);   // which Nano makes for the first game
}

}  // namespace
