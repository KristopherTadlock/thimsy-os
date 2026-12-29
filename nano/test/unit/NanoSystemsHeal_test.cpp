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

#include "NanoSystemsHeal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "NanoEsdeSystemName.h"
#include "NanoJson.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android::nanosys;

namespace {

SysCore core(const char* id, const char* coreSo, bool builtin = true) {
    SysCore s;
    s.id = id;
    s.romDir = id;
    s.builtin = builtin;
    s.libretro = true;
    s.coreSo = coreSo;
    return s;
}

SysCore app(const char* id, bool builtin = true) {
    SysCore s;
    s.id = id;
    s.romDir = id;
    s.builtin = builtin;
    return s;
}

// Nano's own table (kXmbSystemDefs in NanoMenuXmb.cpp), its RetroArch systems.
const std::vector<std::pair<std::string, std::string>> kNanoCores = {
    {"nes", "nestopia_libretro_android.so"},          {"snes", "snes9x_libretro_android.so"},
    {"gb", "gambatte_libretro_android.so"},           {"gbc", "gambatte_libretro_android.so"},
    {"gba", "gpsp_libretro_android.so"},              {"genesis", "genesis_plus_gx_libretro_android.so"},
    {"mastersystem", "genesis_plus_gx_libretro_android.so"}, {"gamegear", "genesis_plus_gx_libretro_android.so"},
    {"psx", "pcsx_rearmed_libretro_android.so"},      {"ngpc", "mednafen_ngp_libretro_android.so"},
    {"pico8", "fake08_libretro_android.so"},
};

// What Nano's first start saved (seedSystemsConfig with its own table).
std::vector<SysCore> nanoSeed() {
    std::vector<SysCore> v;
    for (const auto& c : kNanoCores) v.push_back(core(c.first.c_str(), c.second.c_str()));
    v.push_back(app("n64"));
    v.push_back(app("nds"));
    v.push_back(app("psp"));
    v.push_back(app("dreamcast"));
    return v;
}

// The build's systems (Thimsy's mods/nano-systems.txt), a part of them.
std::vector<SysCore> thimsyBundled() {
    return {
        core("nes", "mesen_libretro_android.so"),       core("snes", "snes9x_libretro_android.so"),
        core("gb", "sameboy_libretro_android.so"),      core("gbc", "sameboy_libretro_android.so"),
        core("gba", "mgba_libretro_android.so"),        app("n64"),
        app("nds"),                                     core("genesis", "genesis_plus_gx_libretro_android.so"),
        core("psx", "mednafen_psx_hw_libretro_android.so"), core("pico8", "fake08_libretro_android.so"),
        core("saturn", "mednafen_saturn_libretro_android.so"), app("gc"),
    };
}

// The cores Thimsy's setup installs (mods/retroarch-cores.lock), a part of them.
std::function<bool(const std::string&)> thimsyCores(std::vector<std::string>* asked = nullptr) {
    return [asked](const std::string& so) {
        static const std::set<std::string> shipped = {
            "mesen_libretro_android.so",   "fceumm_libretro_android.so",   "snes9x_libretro_android.so",
            "sameboy_libretro_android.so", "gpsp_libretro_android.so",     "mgba_libretro_android.so",
            "genesis_plus_gx_libretro_android.so", "pcsx_rearmed_libretro_android.so",
            "mednafen_psx_hw_libretro_android.so", "mednafen_ngp_libretro_android.so",
            "fake08_libretro_android.so",  "mednafen_saturn_libretro_android.so",
            "mednafen_wswan_libretro_android.so",
        };
        if (asked) asked->push_back(so);
        return shipped.count(so) > 0;
    };
}

std::vector<std::pair<std::string, std::string>> named(const std::vector<SysCore>& systems,
                                                       const std::vector<CoreRepair>& repairs) {
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& r : repairs) out.push_back({systems.at(r.index).id, r.coreSo});
    return out;
}

}  // namespace

// The test-27 report: NES and Game Boy said "emulator not installed" because the config held Nano's
// Nestopia and Gambatte, which Thimsy does not ship.
TEST(NanoSystemsHeal, SeededTableGetsTheBuildsCores) {
    const auto systems = nanoSeed();
    const auto repairs = staleCoreRepairs(systems, thimsyBundled(), kNanoCores, thimsyCores());
    const std::vector<std::pair<std::string, std::string>> want = {
        {"nes", "mesen_libretro_android.so"},
        {"gb", "sameboy_libretro_android.so"},
        {"gbc", "sameboy_libretro_android.so"},
    };
    EXPECT_EQ(named(systems, repairs), want);
}

// A core Nano's table names that the build ships still works: GBA stays on gpSP, PlayStation on
// PCSX ReARMed, though the build's defaults are mGBA and Beetle PSX HW.
TEST(NanoSystemsHeal, InstalledCoreIsKept) {
    std::vector<SysCore> systems = {core("gba", "gpsp_libretro_android.so"), core("psx", "pcsx_rearmed_libretro_android.so")};
    EXPECT_TRUE(staleCoreRepairs(systems, thimsyBundled(), kNanoCores, thimsyCores()).empty());
}

TEST(NanoSystemsHeal, UsersChoiceIsKept) {
    // FCEUmm picked in the Game Systems editor, and a core the user downloaded and later deleted:
    // neither is Nano's default for the system.
    std::vector<SysCore> systems = {core("nes", "fceumm_libretro_android.so"),
                                    core("snes", "bsnes_libretro_android.so")};
    EXPECT_TRUE(staleCoreRepairs(systems, thimsyBundled(), kNanoCores, thimsyCores()).empty());
    // An app chosen for a system Nano runs in RetroArch.
    systems = {app("nes")};
    EXPECT_TRUE(staleCoreRepairs(systems, thimsyBundled(), kNanoCores, thimsyCores()).empty());
}

TEST(NanoSystemsHeal, CustomSystemIsKept) {
    std::vector<SysCore> systems = {core("nes", "nestopia_libretro_android.so", false)};
    EXPECT_TRUE(staleCoreRepairs(systems, thimsyBundled(), kNanoCores, thimsyCores()).empty());
}

// Before the user is unlocked no core can be read: nothing changes then, the repair waits.
TEST(NanoSystemsHeal, NothingWhileNoCoreIsReadable) {
    const auto none = [](const std::string&) { return false; };
    EXPECT_TRUE(staleCoreRepairs(nanoSeed(), thimsyBundled(), kNanoCores, none).empty());
}

TEST(NanoSystemsHeal, BuildCoreMustBeInstalled) {
    auto bundled = thimsyBundled();
    for (auto& b : bundled)
        if (b.id == "nes") b.coreSo = "quicknes_libretro_android.so";   // not installed
    std::vector<SysCore> systems = {core("nes", "nestopia_libretro_android.so")};
    EXPECT_TRUE(staleCoreRepairs(systems, bundled, kNanoCores, thimsyCores()).empty());
}

TEST(NanoSystemsHeal, BuildRunningAnAppIsNotACoreRepair) {
    std::vector<SysCore> bundled = {app("nes")};
    std::vector<SysCore> systems = {core("nes", "nestopia_libretro_android.so")};
    EXPECT_TRUE(staleCoreRepairs(systems, bundled, kNanoCores, thimsyCores()).empty());
}

// A build without its own systems file (GammaOS Next) has nothing to repair to.
TEST(NanoSystemsHeal, NoBundledSystems) {
    EXPECT_TRUE(staleCoreRepairs(nanoSeed(), {}, kNanoCores, thimsyCores()).empty());
}

TEST(NanoSystemsHeal, AsksOnlyAboutCandidates) {
    std::vector<std::string> asked;
    std::vector<SysCore> systems = {core("snes", "bsnes_libretro_android.so"), app("nds"),
                                    core("nes", "nestopia_libretro_android.so")};
    staleCoreRepairs(systems, thimsyBundled(), kNanoCores, thimsyCores(&asked));
    const std::vector<std::string> want = {"nestopia_libretro_android.so", "mesen_libretro_android.so"};
    EXPECT_EQ(asked, want);
}

TEST(NanoSystemsHeal, MissingBundledSystems) {
    // Saturn and GameCube are the build's; Nano's seed has neither.
    const auto bundled = thimsyBundled();
    std::vector<std::string> ids;
    for (size_t i : missingBundledSystems(nanoSeed(), bundled)) ids.push_back(bundled.at(i).id);
    EXPECT_EQ(ids, (std::vector<std::string>{"saturn", "gc"}));
}

TEST(NanoSystemsHeal, MissingBundledSystemsMatchesIdOrFolder) {
    std::vector<SysCore> systems = nanoSeed();
    SysCore saturn = core("saturn_2", "mednafen_saturn_libretro_android.so", false);
    saturn.romDir = "Saturn";   // the user's own system for the same folder
    systems.push_back(saturn);
    systems.push_back(core("gc", "dolphin_libretro_android.so", false));   // a custom system with the id
    EXPECT_TRUE(missingBundledSystems(systems, thimsyBundled()).empty());
}

TEST(NanoSystemsHeal, MissingBundledSystemsSkipsCustomOnes) {
    std::vector<SysCore> bundled = {core("extra", "mesen_libretro_android.so", false)};
    EXPECT_TRUE(missingBundledSystems({}, bundled).empty());
}

namespace {

// A system the emulator catalog made from a card folder (gsAutoAddFromRoot after a microSD move):
// the catalog's platform id as id and folder, the card folder chosen.
SysCore catalogMade(const char* id, const char* shortname, const char* cardFolder) {
    SysCore s = core(id, "", false);
    s.libretro = false;
    s.shortname = shortname;
    s.folders = {std::string("/storage/1234-ABCD/ROMs/") + cardFolder};
    return s;
}

std::vector<SysCore> moreBundled() {
    std::vector<SysCore> v = {core("colecovision", "gearcoleco_libretro_android.so"), app("n3ds"),
                              core("pcenginecd", "mednafen_pce_fast_libretro_android.so"),
                              core("pcengine", "mednafen_pce_fast_libretro_android.so"),
                              core("fds", "mesen_libretro_android.so")};
    v[0].shortname = "CV";
    v[1].shortname = "3DS";
    v[2].shortname = "TGCD";
    v[3].shortname = "TG16";
    v[4].shortname = "FDS";
    return v;
}

std::vector<std::string> missingIds(const std::vector<SysCore>& systems, const std::vector<SysCore>& bundled) {
    std::vector<std::string> ids;
    for (size_t i : missingBundledSystems(systems, bundled)) ids.push_back(bundled.at(i).id);
    return ids;
}

}  // namespace

TEST(NanoSystemsHeal, CatalogColecoIsColecoVision) {
    auto systems = nanoSeed();
    systems.push_back(catalogMade("coleco", "COL", "coleco"));
    const auto ids = missingIds(systems, moreBundled());
    EXPECT_EQ(std::count(ids.begin(), ids.end(), "colecovision"), 0);
}

TEST(NanoSystemsHeal, Catalog3dsIsN3ds) {
    auto systems = nanoSeed();
    systems.push_back(catalogMade("3ds", "3DS", "3ds"));
    const auto ids = missingIds(systems, moreBundled());
    EXPECT_EQ(std::count(ids.begin(), ids.end(), "n3ds"), 0);
}

TEST(NanoSystemsHeal, CatalogTgcdIsPcEngineCd) {
    auto systems = nanoSeed();
    systems.push_back(catalogMade("tgcd", "TGCD", "tgcd"));
    const auto ids = missingIds(systems, moreBundled());
    EXPECT_EQ(std::count(ids.begin(), ids.end(), "pcenginecd"), 0);
    // TurboGrafx-16 is another system.
    EXPECT_EQ(std::count(ids.begin(), ids.end(), "pcengine"), 1);
}

// A second catalog system for the platform gets a numbered id; its card folder still names it.
TEST(NanoSystemsHeal, NumberedCatalogSystemMatchesByItsFolder) {
    auto systems = nanoSeed();
    systems.push_back(catalogMade("coleco_2", "COL", "ColecoVision"));
    const auto ids = missingIds(systems, moreBundled());
    EXPECT_EQ(std::count(ids.begin(), ids.end(), "colecovision"), 0);
}

// A second PlayStation the player added (its own folder, its own games) is not the first: a heal never takes
// one for the other.
TEST(NanoSystemsHeal, ASecondSystemOfAPlatformIsItsOwn) {
    const SysCore second = catalogMade("psx_2", "Sony PlayS", "PSX Hacks");
    EXPECT_FALSE(sameSystem(second, core("psx", "pcsx_rearmed_libretro_android.so")));
    EXPECT_FALSE(sameSystem(second, catalogMade("psx_3", "Sony PlayS", "PSX Translations")));
}

// A handheld card's short folder name: only ES-DE's names say that FC is the NES.
TEST(NanoSystemsHeal, AShortFolderNameIsItsConsole) {
    EXPECT_TRUE(sameSystem(catalogMade("fc", "FC", "FC"), core("nes", "mesen_libretro_android.so")));
    EXPECT_FALSE(sameSystem(catalogMade("fc", "FC", "FC"), core("snes", "snes9x_libretro_android.so")));
}

TEST(NanoSystemsHeal, OverlappingFoldersAreOneSystem) {
    SysCore a = core("mine", "fceumm_libretro_android.so", false);
    a.folders = {"/storage/1234-ABCD/Games/Retro"};
    SysCore b = core("theirs", "mesen_libretro_android.so");
    b.folders = {"/storage/1234-abcd/games/retro/nes/"};
    EXPECT_TRUE(sameSystem(a, b));
    EXPECT_TRUE(sameSystem(b, a));
    b.folders = {"/storage/1234-ABCD/Games/RetroArch"};   // a neighbour, not inside
    EXPECT_FALSE(sameSystem(a, b));
}

// The neighbouring systems stay apart: restored beside one another.
TEST(NanoSystemsHeal, RelatedSystemsAreNotTheSame) {
    EXPECT_FALSE(sameSystem(core("nes", ""), core("fds", "")));
    EXPECT_FALSE(sameSystem(core("gb", ""), core("gbc", "")));
    EXPECT_FALSE(sameSystem(core("pcengine", ""), core("pcenginecd", "")));
    EXPECT_FALSE(sameSystem(core("genesis", ""), core("segacd", "")));
    EXPECT_FALSE(sameSystem(core("wonderswan", ""), core("wonderswancolor", "")));
    const auto ids = missingIds(nanoSeed(), moreBundled());
    EXPECT_EQ(ids, (std::vector<std::string>{"colecovision", "n3ds", "pcenginecd", "pcengine", "fds"}));
}

// WiiWare and MSU-MD games draw with their console's art, but are systems of their own: the build's
// Wii and Genesis still come back beside them.
TEST(NanoSystemsHeal, GamesForAConsoleAreNotTheConsole) {
    EXPECT_FALSE(sameSystem(catalogMade("wiiware", "WIIWARE", "wiiware"), app("wii")));
    EXPECT_FALSE(sameSystem(catalogMade("genesismsu", "MSU-MD", "genesismsu"), core("genesis", "")));
    std::vector<SysCore> systems = {catalogMade("wiiware", "WIIWARE", "wiiware")};
    EXPECT_EQ(missingIds(systems, {app("wii")}), (std::vector<std::string>{"wii"}));
}

TEST(NanoSystemsHeal, AliasesKeepTheGivenFolderFirst) {
    const auto a = romFolderAliases("N3DS");
    ASSERT_FALSE(a.empty());
    EXPECT_EQ(a.front(), "N3DS");
    EXPECT_NE(std::find(a.begin(), a.end(), "3ds"), a.end());
}

TEST(NanoSystemsHeal, SystemFoldersAreWholeNamesOfAGroup) {
    for (const char* f : {"gbc", "MegaDrive", "n3ds", "wii", "microvsn", "neogeo"}) EXPECT_TRUE(isSystemFolder(f)) << f;
    for (const char* f : {"", "Hacks", "ROMs", "gb,gameboy", "mega", "drive", "eogeo"}) EXPECT_FALSE(isSystemFolder(f)) << f;
}

namespace {

// WonderSwan's catalog players (ps3xmb/daijishou/WonderSwan.json) as Nano keeps them: the 64-bit
// RetroArch one and the app, uid prefix dropped.
std::vector<Player> wonderSwanPlayers() {
    Player app;
    app.name = "com.explusalpha.SwanEmu";
    app.package = "com.explusalpha.SwanEmu";
    Player ra;
    ra.name = "Retroarch 64 - Beetle Cygne";
    ra.libretro = true;
    ra.coreSo = "mednafen_wswan_libretro_android.so";
    return {app, ra};
}

// What the microSD move's auto-add made of a card's ws folder before it checked players.
SysCore swanEmuSystem() {
    SysCore s = catalogMade("ws", "WS", "ws");
    s.package = "com.explusalpha.SwanEmu";
    return s;
}

const auto kNoApps = [](const std::string&) { return false; };

}  // namespace

TEST(NanoSystemsHeal, SwanEmuSystemGetsBeetleCygne) {
    const auto players = wonderSwanPlayers();
    const int pi = playerRepair(swanEmuSystem(), players, thimsyCores(), kNoApps);
    ASSERT_GE(pi, 0);
    EXPECT_TRUE(players[pi].libretro);
    EXPECT_EQ(players[pi].coreSo, "mednafen_wswan_libretro_android.so");
}

TEST(NanoSystemsHeal, NothingWhenNoPlayerRuns) {
    const auto none = [](const std::string&) { return false; };   // also: before unlock, no core readable
    EXPECT_EQ(playerRepair(swanEmuSystem(), wonderSwanPlayers(), none, kNoApps), -1);
}

TEST(NanoSystemsHeal, InstalledPlayerIsKept) {
    const auto swanEmu = [](const std::string& pkg) { return pkg == "com.explusalpha.SwanEmu"; };
    EXPECT_EQ(playerRepair(swanEmuSystem(), wonderSwanPlayers(), thimsyCores(), swanEmu), -1);
    // A core that is installed, whoever chose it.
    SysCore s = catalogMade("ws", "WS", "ws");
    s.libretro = true;
    s.coreSo = "mednafen_wswan_libretro_android.so";
    EXPECT_EQ(playerRepair(s, wonderSwanPlayers(), thimsyCores(), kNoApps), -1);
}

TEST(NanoSystemsHeal, PlayerRepairLeavesOtherSystems) {
    // Built-in systems are the core repair's.
    SysCore builtin = swanEmuSystem();
    builtin.builtin = true;
    EXPECT_EQ(playerRepair(builtin, wonderSwanPlayers(), thimsyCores(), kNoApps), -1);
    // A launch the catalog does not have for the platform (typed in by the user).
    SysCore typed = swanEmuSystem();
    typed.package = "org.example.myswan";
    EXPECT_EQ(playerRepair(typed, wonderSwanPlayers(), thimsyCores(), kNoApps), -1);
}

// OA-38 (W8-EMU-20): a custom system's launch with no default that runs takes the catalog's first
// player that does, in the emulator picker's order, whatever the system names (a typed-in app too).
TEST(NanoSystemsHeal, FirstPlayerThatRunsIsThePickersFirst) {
    const auto players = wonderSwanPlayers();
    const int pi = firstPlayerThatRuns(players, thimsyCores(), kNoApps);
    ASSERT_GE(pi, 0);
    EXPECT_EQ(players[pi].coreSo, "mednafen_wswan_libretro_android.so");
    // Only the app runs: the app.
    const auto none = [](const std::string&) { return false; };
    const auto swanEmu = [](const std::string& pkg) { return pkg == "com.explusalpha.SwanEmu"; };
    const int app = firstPlayerThatRuns(players, none, swanEmu);
    ASSERT_GE(app, 0);
    EXPECT_EQ(players[app].package, "com.explusalpha.SwanEmu");
    // Both run: RetroArch first.
    EXPECT_EQ(firstPlayerThatRuns(players, thimsyCores(), swanEmu), pi);
}

TEST(NanoSystemsHeal, FirstPlayerThatRunsNoneWhenNothingRuns) {
    const auto none = [](const std::string&) { return false; };
    EXPECT_EQ(firstPlayerThatRuns(wonderSwanPlayers(), none, kNoApps), -1);
    EXPECT_EQ(firstPlayerThatRuns({}, thimsyCores(), kNoApps), -1);
    // A player with no core or package never runs, whatever the checks say.
    Player blank;
    blank.libretro = true;
    const auto all = [](const std::string&) { return true; };
    EXPECT_EQ(firstPlayerThatRuns({blank}, all, all), -1);
}

TEST(NanoSystemsHeal, PlayerChoicesListRetroArchFirst) {
    // Both run: the core comes first though the catalog spells it "Retroarch".
    const auto players = wonderSwanPlayers();
    bool noneReady = true;
    const auto order = playerChoices(players, [](const Player&) { return true; }, &noneReady);
    EXPECT_FALSE(noneReady);
    EXPECT_EQ(order, (std::vector<size_t>{1, 0}));
    // None runs: all of them, the same order.
    const auto all = playerChoices(players, [](const Player&) { return false; }, &noneReady);
    EXPECT_TRUE(noneReady);
    EXPECT_EQ(all, (std::vector<size_t>{1, 0}));
}

TEST(NanoSystemsHeal, PlayerLabel) {
    EXPECT_EQ(playerLabel("RetroArch 64 - mgba"), "mgba (RetroArch)");
    EXPECT_EQ(playerLabel("com.explusalpha.SwanEmu"), "com.explusalpha.SwanEmu");
    EXPECT_EQ(playerLabel("Retroarch 64 - Beetle Cygne"), "Beetle Cygne (RetroArch)");
}

// The file types a system lists with a catalog player: the player's, less those its platform leaves out.
TEST(NanoSystemsHeal, CatalogExtsLeaveOutThePlatforms) {
    const std::string any = R"(^(?!(?:\._|\.).*).*$)";   // every file that is not hidden
    // DuckStation opens a .bin, but PlayStation's list leaves the tracks beside a .cue out.
    EXPECT_EQ(catalogExts("^(.*).(?:bin|chd|cue|psexe)$", R"(^(?!(?:\._|\.).*).*(?<!bin)$)"), ".chd,.cue,.psexe");
    EXPECT_EQ(catalogExts("^(.*).(?:lst|chd|zip|bin)$", R"(^(?!(?:\._|\.).*).*(?<!bin|chd)$)"), ".lst,.zip");
    // Never a system that lists nothing.
    EXPECT_EQ(catalogExts("^(.*).(?:bin)$", R"(^(?!(?:\._|\.).*).*(?<!bin)$)"), ".bin");
    // A platform that leaves none out: a Mega Drive .bin is a game.
    EXPECT_EQ(catalogExts("^(.*).(?:md|bin)$", any), ".md,.bin");
    // A name with a regex in it is no file type; an empty one, or no list, gives none.
    EXPECT_EQ(catalogExts(R"(^(.*).(?:gb|z\.ip||gbc)$)", any), ".gb,.gbc");
    EXPECT_EQ(catalogExts("^(.*)$", any), "");
    EXPECT_EQ(catalogExts("^(.*).(?:gb", any), "");
    EXPECT_EQ(catalogExts("", ""), "");
}

// Infocom's ZORK1.DAT is a game; a .dat beside arcade games is not, though their emulators open one.
TEST(NanoSystemsHeal, DatFilesAreGamesForInfocomOnly) {
    EXPECT_TRUE(datFilesAreGames({".dat", ".z1", ".z3"}));
    EXPECT_FALSE(datFilesAreGames({".bin", ".chd", ".dat", ".lst", ".zip"}));   // Atomiswave, NAOMI
    EXPECT_FALSE(datFilesAreGames({".z1", ".z3"}));                             // the player took .dat out
    EXPECT_FALSE(datFilesAreGames({}));
}

namespace {

SeededLaunch coreLaunch(const std::string& so) {
    SeededLaunch l;
    l.coreSo = so;
    return l;
}

SeededLaunch appLaunch(const std::string& package, const std::string& intent) {
    SeededLaunch l;
    l.libretro = false;
    l.packageName = l.launchPkg = package;
    l.launchIntent = intent;
    return l;
}

}  // namespace

// A system's extra arguments stay when its emulator is picked again, and go with another one.
// ---- the user's own emulators in the emulator catalog ----

namespace {

std::vector<CatalogEntry> smallCatalog() {
    const std::string any = R"(^(?!(?:\._|\.).*).*$)";
    return {
        {"Nintendo DS", "nds", "RetroArch 64 - melondsds",
         "-n com.retroarch.aarch64/com.retroarch.browser.retroactivity.RetroActivityFuture -e LIBRETRO melondsds",
         "^(.*)\\.(?:nds|dsi)$", any},
        {"Nintendo DS", "nds", "melonDS", "-n me.magnum.melonds/.ui.emulator.EmulatorActivity -a LAUNCH --es uri {file.uri}",
         "^(.*)\\.(?:nds|zip)$", any},
        {"Nintendo DS", "nds", "melonDS (nightly)", "-n me.magnum.melonds/.Nightly", "^(.*)\\.(?:nds)$", any},
        {"Sega Genesis", "genesis", "RetroArch 64 - picodrive", "-n com.retroarch.aarch64/x -e LIBRETRO picodrive",
         "^(.*)\\.(?:md|bin)$", any},
        {"Sony PlayStation", "psx", "DuckStation", "-n com.github.stenzek.duckstation/.EmulationActivity",
         "^(.*)\\.(?:bin|cue|chd)$", R"(^(?!(?:\._|\.).*).*(?<!bin)$)"},
    };
}

std::vector<std::string> rowsOf(const std::vector<CatalogEntry>& catalog, const std::string& platformId) {
    std::vector<std::string> out;
    for (const CatalogEntry& e : catalog)
        if (e.platformId == platformId) out.push_back(e.player);
    return out;
}

}  // namespace

// The owner, 2026-12-27: an emulator the user added is listed under its own name.
TEST(OwnEmulator, HasARowOfItsOwn) {
    std::vector<CatalogEntry> c = smallCatalog();
    addOwnEmulator(&c, "My DS", "emu:myds", {}, "nds", ".nds,.srl");
    EXPECT_EQ(rowsOf(c, "nds"),
              (std::vector<std::string>{"RetroArch 64 - melondsds", "melonDS", "melonDS (nightly)", "My DS"}));
    EXPECT_EQ(c.back().amArgs, "-n emu:myds");   // what systems and games keep of the choice
    EXPECT_EQ(c.back().platform, "Nintendo DS");
    EXPECT_EQ(catalogExts(c.back().playerRegex, c.back().platformRegex), ".nds,.srl");
    // The same system by another folder name is not a second row.
    addOwnEmulator(&c, "My DS", "emu:myds", {}, "ds", ".nds,.srl");
    EXPECT_EQ(rowsOf(c, "nds").size(), 4u);
    EXPECT_EQ(c.size(), smallCatalog().size() + 1);
}

// One that stands for an app of the list takes that app's row and name; the launch text stays, so what had
// it picked still has.
TEST(OwnEmulator, TakesTheRowOfAnAppItStandsFor) {
    std::vector<CatalogEntry> c = smallCatalog();
    addOwnEmulator(&c, "My DS", "emu:myds", {"org.example.myds", "me.magnum.melonds"}, "nds", ".nds");
    EXPECT_EQ(rowsOf(c, "nds"), (std::vector<std::string>{"RetroArch 64 - melondsds", "My DS"}));
    EXPECT_EQ(c[1].amArgs, smallCatalog()[1].amArgs);
    EXPECT_EQ(catalogExts(c[1].playerRegex, c[1].platformRegex), ".nds");
    // Only for the systems it plays.
    c = smallCatalog();
    addOwnEmulator(&c, "My DS", "emu:myds", {"com.github.stenzek.duckstation"}, "nds", ".nds");
    EXPECT_EQ(rowsOf(c, "psx"), (std::vector<std::string>{"DuckStation"}));
}

// ES-DE's folder name for a console the catalog calls something else, and a handheld card's.
TEST(OwnEmulator, GoesToTheConsoleItsFolderNames) {
    for (const char* folder : {"genesis", "megadrive", "md", "megadrivejp"}) {
        std::vector<CatalogEntry> c = smallCatalog();
        addOwnEmulator(&c, "My MD", "emu:mymd", {}, folder, ".md");
        EXPECT_EQ(rowsOf(c, "genesis"), (std::vector<std::string>{"RetroArch 64 - picodrive", "My MD"})) << folder;
    }
}

TEST(OwnEmulator, OpensThePlatformsFilesWhenItDoesNotSayWhich) {
    std::vector<CatalogEntry> c = smallCatalog();
    addOwnEmulator(&c, "My DS", "emu:myds", {}, "nds", "");
    EXPECT_EQ(catalogExts(c.back().playerRegex, c.back().platformRegex), ".nds,.dsi,.zip");
    addOwnEmulator(&c, "melonDS mine", "emu:mymelon", {"me.magnum.melonds"}, "nds", "");
    EXPECT_EQ(catalogExts(c[1].playerRegex, c[1].platformRegex), ".nds,.zip");   // that app's
    // A disc's .bin tracks stay out of the list, as with every emulator of the platform.
    addOwnEmulator(&c, "My PS", "emu:myps", {}, "psx", ".bin,.cue");
    EXPECT_EQ(catalogExts(c.back().playerRegex, c.back().platformRegex), ".cue");
}

// A system the catalog has no emulator for: a platform of its own, named as ES-DE names it.
TEST(OwnEmulator, MakesAPlatformTheCatalogDoesNotKnow) {
    std::vector<CatalogEntry> c = smallCatalog();
    addOwnEmulator(&c, "My 3DO", "emu:my3do", {}, "3do", ".iso");
    EXPECT_EQ(c.back().platformId, "3do");
    EXPECT_EQ(c.back().platform, "3DO Interactive Multiplayer");
    EXPECT_EQ(catalogExts(c.back().playerRegex, c.back().platformRegex), ".iso");
    addOwnEmulator(&c, "Mine", "emu:mine", {}, "mysystem", "");
    EXPECT_EQ(c.back().platform, "mysystem");
    EXPECT_EQ(catalogExts(c.back().playerRegex, c.back().platformRegex), "");
    EXPECT_EQ(c.size(), smallCatalog().size() + 2);
}

TEST(NanoSystemsHeal, SameEmulatorIsTheSameCoreOrApp) {
    const SeededLaunch duck = appLaunch("com.github.stenzek.duckstation", "-e bootPath {file.uri}");
    EXPECT_TRUE(sameEmulator(duck, appLaunch("com.github.stenzek.duckstation", "-e bootPath {file.path}")));
    EXPECT_FALSE(sameEmulator(duck, appLaunch("com.epsxe.ePSXe", "-e bootPath {file.uri}")));
    EXPECT_TRUE(sameEmulator(coreLaunch("a.so"), coreLaunch("a.so")));
    EXPECT_FALSE(sameEmulator(coreLaunch("a.so"), coreLaunch("b.so")));
    EXPECT_FALSE(sameEmulator(coreLaunch(""), appLaunch("", "")));
}

// Recently Played after the system's emulator was changed: the new one, an app or a core.
TEST(NanoSystemsHeal, ARecentGameStartsWithItsSystemsEmulatorAsItIsNow) {
    const SeededLaunch played = coreLaunch("snes9x.so");
    const SeededLaunch core = coreLaunch("bsnes.so"), app = appLaunch("com.explusalpha.Snes9xPlus", "-d {file.uri}");
    EXPECT_EQ(recentLaunch(played, &core, nullptr).coreSo, "bsnes.so");
    EXPECT_EQ(recentLaunch(played, &app, nullptr).launchPkg, "com.explusalpha.Snes9xPlus");
    EXPECT_EQ(recentLaunch(played, &app, nullptr).launchIntent, "-d {file.uri}");
    EXPECT_EQ(recentLaunch(app, &core, nullptr).coreSo, "bsnes.so");
    EXPECT_EQ(recentLaunch(app, &core, nullptr).launchPkg, "");
}

// A game with an emulator of its own keeps it, whatever its system's is now.
TEST(NanoSystemsHeal, ARecentGameKeepsItsOwnEmulator) {
    const SeededLaunch played = coreLaunch("snes9x.so"), system = coreLaunch("bsnes.so"), own = coreLaunch("mesen-s.so");
    EXPECT_EQ(recentLaunch(played, &system, &own).coreSo, "mesen-s.so");
    EXPECT_EQ(recentLaunch(played, nullptr, &own).coreSo, "mesen-s.so");
}

// A game whose system is gone, or has no emulator on this device, starts with what it was played with.
TEST(NanoSystemsHeal, ARecentGameWithoutItsSystemStartsAsItWasPlayed) {
    const SeededLaunch played = coreLaunch("snes9x.so"), none = coreLaunch("");
    EXPECT_EQ(recentLaunch(played, nullptr, nullptr).coreSo, "snes9x.so");
    EXPECT_EQ(recentLaunch(played, &none, nullptr).coreSo, "snes9x.so");
}

// One row of the picker is Active, also where the catalog starts one app in two ways.
TEST(NanoSystemsHeal, ActiveRowIsTheOneThatWasPicked) {
    const std::string duck = "com.github.stenzek.duckstation";
    const std::vector<SeededLaunch> rows = {coreLaunch("mednafen_psx_hw.so"), coreLaunch("swanstation.so"),
                                            appLaunch(duck, "-e bootPath {file.uri}"),
                                            appLaunch(duck, "-e bootPath {file.path}")};
    EXPECT_EQ(activeRow(rows, rows[2]), 2);
    EXPECT_EQ(activeRow(rows, rows[3]), 3);
    EXPECT_EQ(activeRow(rows, appLaunch(duck, "typed by hand")), 2);
    // A core has no intent; one left from an app before it does not count.
    SeededLaunch swan = coreLaunch("swanstation.so");
    swan.launchIntent = "-e bootPath {file.uri}";
    EXPECT_EQ(activeRow(rows, swan), 1);
    EXPECT_EQ(activeRow(rows, appLaunch("com.epsxe.ePSXe", "")), -1);
    EXPECT_EQ(activeRow(rows, coreLaunch("")), -1);   // a system with no emulator here
}

// Neo Geo CD discs need a CD core: a neogeocd folder is not FBNeo's Neo Geo system.
TEST(NanoSystemsHeal, ArcadeBoardsAreSystemsOfTheirOwn) {
    EXPECT_FALSE(sameSystem(core("neogeo", "fbneo_libretro_android.so"), catalogMade("neogeocd", "NGCD", "neogeocd")));
    EXPECT_FALSE(sameSystem(catalogMade("naomi", "NAOMI", "naomi"), catalogMade("naomi2", "NAOMI2", "naomi2")));
    EXPECT_FALSE(sameSystem(catalogMade("naomi", "NAOMI", "naomi"), catalogMade("atomiswave", "AW", "atomiswave")));
    EXPECT_FALSE(sameSystem(catalogMade("stv", "STV", "stv"), core("saturn", "mednafen_saturn_libretro_android.so")));
    EXPECT_FALSE(sameSystem(catalogMade("stv", "STV", "stv"), core("arcade", "mamearcade_libretro_android.so")));
    EXPECT_FALSE(sameSystem(catalogMade("cps1", "CPS1", "cps1"), catalogMade("cps2", "CPS2", "cps2")));
    // ES-DE's other folder names for the same boards.
    EXPECT_TRUE(sameSystem(catalogMade("neogeocd", "NGCD", "neogeocdjp"), catalogMade("neogeocd", "NGCD", "neogeocd")));
    EXPECT_TRUE(sameSystem(catalogMade("naomi", "NAOMI", "naomigd"), catalogMade("naomi", "NAOMI", "naomi")));
}

// The folder auto-add's platform for a ROM folder, the catalog's platforms in its order (by name).
TEST(NanoSystemsHeal, PlatformForFolder) {
    const std::vector<std::string> ids = {"fbneo", "mame", "varcade", "atomiswave", "cps1", "neogeo", "neogeocd",
                                          "naomi", "naomi2", "stv", "ps3", "switch"};
    auto platform = [&](const char* folder) {
        const int i = platformForFolder(folder, ids);
        return i < 0 ? std::string() : ids[i];
    };
    EXPECT_EQ(platform("neogeo"), "neogeo");
    EXPECT_EQ(platform("neogeocd"), "neogeocd");
    EXPECT_EQ(platform("NeoGeoCDJP"), "neogeocd");
    EXPECT_EQ(platform("neocd"), "neogeocd");   // the folder FBNeo needs for discs
    EXPECT_EQ(platform("naomigd"), "naomi");
    EXPECT_EQ(platform("naomi2"), "naomi2");
    EXPECT_EQ(platform("STV"), "stv");
    EXPECT_EQ(platform("arcade"), "mame");
    EXPECT_EQ(platform("fba"), "fbneo");
    EXPECT_EQ(platform("TATE"), "varcade");
    EXPECT_EQ(platform("playstation3"), "ps3");
    EXPECT_EQ(platform("media"), "");
    EXPECT_EQ(platform(""), "");
}

// A folder of games with a catalog platform of its own is another system, never folded into the
// console's: SuperGrafx (not Beetle PCE Fast), ZX81 (not Fuse), the SNES and N64 add-ons, Super
// Game Boy.
TEST(NanoSystemsHeal, FoldersGoToTheirOwnPlatform) {
    EXPECT_FALSE(sameSystem(core("pcengine", "mednafen_pce_fast_libretro_android.so"), catalogMade("supergrafx", "SGX", "supergrafx")));
    EXPECT_FALSE(sameSystem(catalogMade("zxspectrum", "ZXS", "zxspectrum"), catalogMade("zx81", "ZX81", "zx81")));
    EXPECT_FALSE(sameSystem(core("gb", "sameboy_libretro_android.so"), catalogMade("sgb", "SGB", "sgb")));
    EXPECT_FALSE(sameSystem(core("snes", "snes9x_libretro_android.so"), catalogMade("satellaview", "BSX", "satellaview")));
    EXPECT_FALSE(sameSystem(core("snes", "snes9x_libretro_android.so"), catalogMade("sufami", "ST", "sufami")));
    EXPECT_FALSE(sameSystem(app("n64"), catalogMade("n64dd", "64DD", "n64dd")));
    EXPECT_FALSE(sameSystem(catalogMade("msx", "MSX", "msx"), catalogMade("msxturbor", "MSXR", "msxturbor")));
    EXPECT_FALSE(sameSystem(catalogMade("c64", "C64", "c64"), catalogMade("c128", "C128", "c128")));
    EXPECT_FALSE(sameSystem(catalogMade("amiga", "AMI", "amiga"), catalogMade("amigacd32", "CD32", "amigacd32")));
    EXPECT_FALSE(sameSystem(catalogMade("windows", "WIN", "windows"), catalogMade("windows9x", "W9X", "windows9x")));
    EXPECT_TRUE(sameSystem(catalogMade("laserdisc", "LD", "daphne"), catalogMade("laserdisc", "LD", "laserdisc")));
    const std::vector<std::string> ids = {"gb", "laserdisc", "msx", "msxturbor", "n64", "n64dd", "satellaview", "sgb", "snes",
                                          "sufami", "supergrafx", "tg16", "zx81", "zxspectrum"};
    auto platform = [&](const char* folder) {
        const int i = platformForFolder(folder, ids);
        return i < 0 ? std::string() : ids[i];
    };
    EXPECT_EQ(platform("supergrafx"), "supergrafx");
    EXPECT_EQ(platform("pcengine"), "tg16");
    EXPECT_EQ(platform("zx81"), "zx81");
    EXPECT_EQ(platform("spectrum"), "zxspectrum");
    EXPECT_EQ(platform("sgb"), "sgb");
    EXPECT_EQ(platform("gameboy"), "gb");
    EXPECT_EQ(platform("snes"), "snes");
    EXPECT_EQ(platform("satellaview"), "satellaview");
    EXPECT_EQ(platform("sufami"), "sufami");
    EXPECT_EQ(platform("64dd"), "n64dd");
    EXPECT_EQ(platform("nintendo64"), "n64");
    EXPECT_EQ(platform("turbor"), "msxturbor");
    EXPECT_EQ(platform("daphne"), "laserdisc");
}

// ---- the split-off folders heal ----

namespace {

void touch(const std::string& path) {
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ASSERT_GE(fd, 0) << path;
    close(fd);
}

void mkdirs(const std::string& path) {
    for (size_t p = path.find('/', 1); ; p = path.find('/', p + 1)) {
        mkdir(path.substr(0, p).c_str(), 0755);
        if (p == std::string::npos) break;
    }
}

const std::vector<std::string> kSplitIds = {"snes", "satellaview", "sgb", "sufami", "n64", "n64dd", "neogeo",
                                            "neogeocd", "tg16", "supergrafx", "zxspectrum", "zx81", "c64", "c128"};

std::string extsOf(int platform) {
    const std::string id = kSplitIds[platform];
    if (id == "satellaview") return ".bs,.sfc";
    if (id == "sgb") return ".gb,.gbc";
    if (id == "neogeocd") return ".cue";
    return ".rom";
}

FoundFolder found(const char* name, const std::string& path) {
    FoundFolder f;
    f.name = name;
    f.path = path;
    f.platform = platformForFolder(name, kSplitIds);
    return f;
}

}  // namespace

TEST(NanoSystemsSplitHeal, SplitOffFolders) {
    const auto& f = splitOffFolders();
    for (const char* n : {"satellaview", "sufami", "sgb", "n64dd", "neogeocd", "neogeocdjp", "neocd", "supergrafx", "zx81",
                          "segacd32x", "msxturbor", "spectravideo", "c128", "amigacd32"})
        EXPECT_NE(std::find(f.begin(), f.end(), n), f.end()) << n;
    for (const char* n : {"snes", "n64", "neogeo", "pcengine", "zxspectrum", "gb", "nes"})
        EXPECT_EQ(std::find(f.begin(), f.end(), n), f.end()) << n;
    // Each is a group of its own now: none is another folder's alias any more.
    for (const auto& n : f)
        for (const auto& a : romFolderAliases(n))
            for (const char* parent : {"snes", "n64", "neogeo", "pcengine", "zxspectrum", "gb", "c64", "amiga", "msx"})
                EXPECT_NE(a, parent) << n;
}

TEST(NanoSystemsSplitHeal, FolderHasRom) {
    nanotest::TempDir t("splitheal");
    mkdirs(t / "empty");
    mkdirs(t / "other");
    touch(t / "other/readme.txt");
    touch(t / "other/.hidden.bs");
    mkdirs(t / "bs");
    touch(t / "bs/Game.BS");
    mkdirs(t / "deep/Game Folder");
    touch(t / "deep/Game Folder/Disc.cue");
    mkdirs(t / "zipped");
    touch(t / "zipped/Game.zip");
    EXPECT_FALSE(folderHasRom(t / "empty", ".bs,.sfc"));
    EXPECT_FALSE(folderHasRom(t / "other", ".bs,.sfc"));
    EXPECT_TRUE(folderHasRom(t / "bs", ".bs,.sfc"));
    EXPECT_FALSE(folderHasRom(t / "bs", ".gb"));
    EXPECT_TRUE(folderHasRom(t / "deep", ".cue"));
    EXPECT_TRUE(folderHasRom(t / "zipped", ".gb"));
    EXPECT_FALSE(folderHasRom(t / "missing", ".bs"));
}

// Only the first 12 subfolders were looked in, in the file system's order.
TEST(NanoSystemsSplitHeal, FolderHasRomLooksInEverySubfolder) {
    nanotest::TempDir t("splitheal");
    for (int i = 10; i < 50; i++) {
        const std::string dir = t / ("psx/Game " + std::to_string(i));
        mkdirs(dir);
        touch(dir + "/readme.txt");
    }
    EXPECT_FALSE(folderHasRom(t / "psx", ".cue"));
    // In each in turn: which 12 come first is the file system's choice.
    for (int i = 10; i < 50; i++) {
        const std::string game = t / ("psx/Game " + std::to_string(i) + "/Game.cue");
        touch(game);
        EXPECT_TRUE(folderHasRom(t / "psx", ".cue")) << game;
        unlink(game.c_str());
    }
}

// Disc games sorted by region or letter, each in a folder of its own.
TEST(NanoSystemsSplitHeal, FolderHasRomTwoFoldersDown) {
    nanotest::TempDir t("splitheal");
    mkdirs(t / "psx/Europe");
    mkdirs(t / "psx/USA/Game");
    touch(t / "psx/USA/Game/Game.cue");
    EXPECT_TRUE(folderHasRom(t / "psx", ".cue"));
    mkdirs(t / "saturn/USA/Game/Extras");
    touch(t / "saturn/USA/Game/Extras/Demo.cue");
    EXPECT_FALSE(folderHasRom(t / "saturn", ".cue"));
}

// A Linux handheld's ports: scripts, each port's files in a folder beside its script. Two folders down only
// the platform's own types count, or the port's data would make a Ports system.
TEST(NanoSystemsSplitHeal, FolderHasRomTakesNoGamesDataForGames) {
    nanotest::TempDir t("splitheal");
    mkdirs(t / "ports/port/data");
    touch(t / "ports/Port.sh");
    touch(t / "ports/port/data/x.bin");
    touch(t / "ports/port/data/x.zip");
    EXPECT_FALSE(folderHasRom(t / "ports", ".port", autoAddExts(".port")));
    touch(t / "ports/port/data/x.port");
    EXPECT_TRUE(folderHasRom(t / "ports", ".port", autoAddExts(".port")));
    // An archive two folders down is a game where the platform's games come in archives.
    mkdirs(t / "nes/USA/A");
    touch(t / "nes/USA/A/Game.zip");
    EXPECT_TRUE(folderHasRom(t / "nes", ".nes,.zip", autoAddExts(".nes,.zip")));
    // One folder down both count, as before.
    mkdirs(t / "gb/USA");
    touch(t / "gb/USA/Game.zip");
    EXPECT_TRUE(folderHasRom(t / "gb", ".gb", autoAddExts(".gb")));
    mkdirs(t / "saturn/Game");
    touch(t / "saturn/Game/Game.bin");
    EXPECT_TRUE(folderHasRom(t / "saturn", ".cue", autoAddExts(".cue")));
}

// What the ROM scan would not list makes no system.
TEST(NanoSystemsSplitHeal, FolderHasRomCountsWhatTheScanLists) {
    nanotest::TempDir t("splitheal");
    mkdirs(t / "psx/Game.cue");             // a folder named like a game
    touch(t / "psx/Game.cue/readme.txt");
    mkdirs(t / "psx/.hidden");
    touch(t / "psx/.hidden/Game.cue");
    touch(t / "real.cue");
    ASSERT_EQ(symlink((t / "real.cue").c_str(), (t / "psx/Link.cue").c_str()), 0);
    ASSERT_EQ(symlink(t.path().c_str(), (t / "psx/Loop").c_str()), 0);
    EXPECT_FALSE(folderHasRom(t / "psx", ".cue"));
}

TEST(NanoSystemsSplitHeal, FindsSplitOffFoldersWithGames) {
    nanotest::TempDir internal("splitint"), card("splitcard");
    mkdirs(internal / "satellaview");
    touch(internal / "satellaview/Game.bs");
    mkdirs(internal / "sgb");                       // empty: no system
    mkdirs(internal / "snes");                      // not split off
    touch(internal / "snes/Game.sfc");
    mkdirs(internal / "neocd");
    touch(internal / "neocd/notes.txt");            // no game of its platform
    mkdirs(card / "Satellaview");                   // any case
    touch(card / "Satellaview/Other.sfc");
    mkdirs(card / "NeoGeoCDJP/Game");
    touch(card / "NeoGeoCDJP/Game/Game.cue");
    mkdirs(card / "segacd32x");                     // no catalog platform here
    touch(card / "segacd32x/Game.rom");
    touch(card / "zx81");                           // a file, not a folder
    auto got = findSplitOffFolders({internal.path(), card.path(), card / "missing"}, kSplitIds, extsOf);
    std::sort(got.begin(), got.end(), [](const FoundFolder& a, const FoundFolder& b) { return a.path < b.path; });
    std::vector<std::string> paths, platforms;
    for (const auto& f : got) {
        paths.push_back(f.path);
        platforms.push_back(kSplitIds[f.platform]);
    }
    std::vector<std::string> wantPaths = {internal / "satellaview", card / "NeoGeoCDJP", card / "Satellaview"};
    std::sort(wantPaths.begin(), wantPaths.end());
    EXPECT_EQ(paths, wantPaths);
    for (size_t i = 0; i < got.size(); i++)
        EXPECT_EQ(platforms[i], got[i].path.find("NeoGeo") != std::string::npos ? "neogeocd" : "satellaview");
}

TEST(NanoSystemsSplitHeal, AddsOneSystemPerPlatform) {
    const std::vector<SysCore> systems = {core("snes", "snes9x_libretro_android.so"), app("n64"),
                                          core("neogeo", "fbneo_libretro_android.so"),
                                          core("pcengine", "mednafen_pce_fast_libretro_android.so")};
    const std::vector<FoundFolder> f = {
        found("satellaview", "/storage/emulated/0/ROMs/satellaview"),
        found("neocd", "/storage/emulated/0/ROMs/neocd"),
        found("Satellaview", "/storage/1234-ABCD/ROMs/Satellaview"),
        found("supergrafx", "/storage/emulated/0/ROMs/supergrafx"),
        found("satellaview", "/storage/emulated/0/ROMs/satellaview"),   // found twice
        found("media", "/storage/emulated/0/ROMs/media"),              // no platform
    };
    const auto adds = splitFolderAdds(systems, f, kSplitIds);
    ASSERT_EQ(adds.size(), 3u);
    EXPECT_EQ(kSplitIds[adds[0].platform], "satellaview");
    EXPECT_EQ(adds[0].folders, (std::vector<std::string>{"/storage/emulated/0/ROMs/satellaview",
                                                         "/storage/1234-ABCD/ROMs/Satellaview"}));
    EXPECT_EQ(kSplitIds[adds[1].platform], "neogeocd");
    EXPECT_EQ(adds[1].folders, (std::vector<std::string>{"/storage/emulated/0/ROMs/neocd"}));
    EXPECT_EQ(kSplitIds[adds[2].platform], "supergrafx");
}

// Never a second system for games a system already shows.
TEST(NanoSystemsSplitHeal, NoDuplicates) {
    const std::vector<FoundFolder> f = {found("satellaview", "/storage/emulated/0/ROMs/satellaview"),
                                        found("sgb", "/storage/1234-ABCD/ROMs/sgb"),
                                        found("n64dd", "/storage/emulated/0/ROMs/n64dd")};
    // A Satellaview system the folder auto-add made, a system with that card folder as a source, a
    // system scanning the whole ROMs folder.
    SysCore bsx = catalogMade("satellaview", "BSX", "satellaview");
    SysCore gb = core("gb", "sameboy_libretro_android.so");
    gb.folders = {"/storage/1234-ABCD/ROMs/sgb"};
    SysCore all = app("n64");
    all.folders = {"/storage/emulated/0/ROMs"};
    EXPECT_TRUE(splitFolderAdds({bsx, gb, all}, f, kSplitIds).empty());
    // The same, with the Satellaview one under another folder name: the same platform.
    SysCore bsx2 = catalogMade("satellaview2", "BSX", "bsx");
    const auto adds = splitFolderAdds({bsx2}, f, kSplitIds);
    ASSERT_EQ(adds.size(), 2u);
    EXPECT_EQ(kSplitIds[adds[0].platform], "sgb");
    EXPECT_EQ(kSplitIds[adds[1].platform], "n64dd");
    // And nothing without folders.
    EXPECT_TRUE(splitFolderAdds({}, {}, kSplitIds).empty());
}

// The heal waits for every drive vold has mounted to be mounted for apps too, so a card's folders are
// looked for only once they can be seen.
TEST(NanoSystemsSplitHeal, DrivesServed) {
    nanotest::TempDir rw("splitrw");
    const std::string internal = "/dev/fuse /storage/emulated fuse rw,lazytime 0 0\n";
    EXPECT_TRUE(drivesServed(rw / "missing", ""));
    EXPECT_TRUE(drivesServed(rw.path(), internal));   // no drive
    mkdirs(rw / "1234-ABCD");
    touch(rw / "stray");                               // not a drive
    EXPECT_FALSE(drivesServed(rw.path(), internal));
    EXPECT_FALSE(drivesServed(rw.path(), internal + "/dev/block/vold/public:179,1 /mnt/media_rw/1234-ABCD vfat rw 0 0\n"));
    EXPECT_FALSE(drivesServed(rw.path(), internal + "/dev/fuse /storage/1234-ABCD/sub fuse rw 0 0\n"));
    EXPECT_TRUE(drivesServed(rw.path(), internal + "/dev/fuse /storage/1234-ABCD fuse rw,nosuid 0 0"));
    mkdirs(rw / "5678-EF01");
    EXPECT_FALSE(drivesServed(rw.path(), internal + "/dev/fuse /storage/1234-ABCD fuse rw 0 0\n"));
    EXPECT_TRUE(drivesServed(rw.path(), "/dev/fuse /storage/5678-EF01 fuse rw 0 0\n/dev/fuse /storage/1234-ABCD fuse rw 0 0\n"));
    // The drive it waits for is named for the log.
    EXPECT_EQ("1234-ABCD", driveNotServed(rw.path(), internal + "/dev/fuse /storage/5678-EF01 fuse rw 0 0\n"));
    EXPECT_EQ("", driveNotServed(rw / "missing", ""));
}

// drives52: the RG Cube's vendor init makes /mnt/media_rw/usbdisk at every boot and never mounts it. A
// bare folder not named like a volume is no drive: it held back every ROM-folder seed, hakuX folder
// sync and split-folder repair on the Cube for good. One something is mounted on is still a drive.
TEST(NanoSystemsSplitHeal, BareVendorMountPointIsNoDrive) {
    nanotest::TempDir rw("usbrw");
    const std::string card = "/dev/block/vold/public:179,1 /mnt/media_rw/00000000-0000-0000-0000-000000000001 exfat rw 0 0\n"
                             "/dev/fuse /storage/00000000-0000-0000-0000-000000000001 fuse rw 0 0\n";
    mkdirs(rw / "00000000-0000-0000-0000-000000000001");
    mkdirs(rw / "usbdisk");
    EXPECT_TRUE(drivesServed(rw.path(), card));
    EXPECT_EQ("", driveNotServed(rw.path(), card));
    // The card itself is still waited for until apps see it.
    EXPECT_FALSE(drivesServed(rw.path(), "/dev/fuse /storage/emulated fuse rw 0 0\n"));
    EXPECT_EQ("00000000-0000-0000-0000-000000000001", driveNotServed(rw.path(), "/dev/fuse /storage/emulated fuse rw 0 0\n"));
    // A drive mounted on the vendor's folder is waited for like any other.
    const std::string usb = card + "/dev/block/sda1 " + rw.path() + "/usbdisk vfat rw 0 0\n";
    EXPECT_FALSE(drivesServed(rw.path(), usb));
    EXPECT_EQ("usbdisk", driveNotServed(rw.path(), usb));
    EXPECT_TRUE(drivesServed(rw.path(), usb + "/dev/fuse /storage/usbdisk fuse rw 0 0\n"));
    // Volume names: FAT/exFAT, NTFS and ext4 UUIDs are drives even before their mount.
    for (const char* v : {"ABCD-1234", "0123456789ABCDEF", "12345678-9abc-def0-1234-56789abcdef0", "public:179,1"}) {
        mkdirs(rw / v);
        EXPECT_EQ(v, driveNotServed(rw.path(), usb + "/dev/fuse /storage/usbdisk fuse rw 0 0\n")) << v;
        rmdir((rw / v).c_str());
    }
    // A mount point with a space is written \040 in the mounts: still that folder.
    mkdirs(rw / "my disk");
    const std::string spaced = usb + "/dev/fuse /storage/usbdisk fuse rw 0 0\n/dev/block/sdb1 " + rw.path() + "/my\\040disk vfat rw 0 0\n";
    EXPECT_EQ("my disk", driveNotServed(rw.path(), spaced));
    EXPECT_TRUE(drivesServed(rw.path(), spaced + "/dev/fuse /storage/my\\040disk fuse rw 0 0\n"));
}

// The songs, photos and videos of a card that was out come back by themselves: what makes a library scan.
TEST(NanoStorageRoots, WhatIsMountedAndWhatHasCome) {
    using Roots = std::set<std::string>;
    const std::string internal = "tmpfs /storage tmpfs rw 0 0\n/dev/fuse /storage/emulated fuse rw,lazytime 0 0\n";
    const std::string card = "/dev/fuse /storage/1234-ABCD fuse rw 0 0\n";
    const std::string nas = "//nas/media /mnt/shares/nas cifs rw 0 0\n//nas/media /storage/nas cifs rw 0 0\n";
    // Only what is right under the two folders; a share once; a folder nothing is mounted on is not there.
    EXPECT_EQ((Roots{"/storage/emulated"}), storageRoots(internal));
    EXPECT_EQ((Roots{"/storage/1234-ABCD", "/storage/emulated"}),
              storageRoots(internal + card + "/dev/x /storage/1234-ABCD/sub ext4 rw 0 0\n/dev/y /mnt/media_rw/1234-ABCD vfat rw 0 0"));
    EXPECT_EQ((Roots{"/mnt/shares/nas", "/storage/emulated"}), storageRoots(internal + nas));
    EXPECT_EQ((Roots{"/storage/my disk"}), storageRoots("/dev/sda1 /storage/my\\040disk vfat rw 0 0\n"));
    EXPECT_TRUE(storageRoots("").empty());

    const Roots without = storageRoots(internal), with = storageRoots(internal + card);
    EXPECT_FALSE(storageCame(without, without, {}));
    EXPECT_TRUE(storageCame(without, with, {}));        // its Music folder counts, chosen or not
    EXPECT_FALSE(storageCame(with, with, {}));          // told once
    EXPECT_FALSE(storageCame(with, without, {}));       // taken out: the lists stay as they are
    EXPECT_TRUE(storageCame(without, with, {}));        // and put in again
    EXPECT_TRUE(storageCame({}, without, {}));          // internal storage that mounts late in the boot
    // A share is only read for a library with a folder on it.
    const Roots share = storageRoots(internal + nas);
    EXPECT_FALSE(storageCame(without, share, {"/storage/emulated/0/Music", "/mnt/shares/nas2/Music"}));
    EXPECT_TRUE(storageCame(without, share, {"/mnt/shares/nas/Music"}));
    EXPECT_TRUE(storageCame(without, share, {"/mnt/shares/nas"}));
}

// OA-46: a system the card has keeps the card's launch fields as read; the rest is this device's.
TEST(NanoSystemsCard, KeepsTheCardsLaunchFields) {
    android::njson::Value mine, card;
    ASSERT_TRUE(android::njson::parse(R"({"id": "psx", "enabled": true, "launchType": "libretro-core",
        "coreSo": "pcsx_rearmed_libretro_android.so", "package": "", "launchArgs": "", "intentTemplate": "",
        "order": 3})", &mine));
    ASSERT_TRUE(android::njson::parse(R"({"id": "psx", "enabled": false, "launchType": "custom-package",
        "package": "com.github.stenzek.duckstation", "intentTemplate": "-n a/b", "order": 9})", &card));
    keepCardLaunchFields(&mine, card);
    EXPECT_EQ(mine.getString("launchType"), "custom-package");
    EXPECT_EQ(mine.getString("package"), "com.github.stenzek.duckstation");
    EXPECT_EQ(mine.getString("intentTemplate"), "-n a/b");
    EXPECT_EQ(mine.find("coreSo"), nullptr);       // the card's entry has none: none written
    EXPECT_EQ(mine.find("launchArgs"), nullptr);
    EXPECT_TRUE(mine.getBool("enabled"));           // the other fields stay this device's
    EXPECT_EQ(mine.getInt("order"), 3);
    ASSERT_GE(mine.obj.size(), 3u);
    EXPECT_EQ(mine.obj[0].first, "id");             // in their places
    EXPECT_EQ(mine.obj[2].first, "launchType");
}

TEST(NanoSystemsCard, NothingWithoutObjects) {
    android::njson::Value mine, card;
    ASSERT_TRUE(android::njson::parse(R"({"id": "nes", "coreSo": "fceumm_libretro_android.so"})", &mine));
    keepCardLaunchFields(&mine, card);   // card is null
    EXPECT_EQ(mine.getString("coreSo"), "fceumm_libretro_android.so");
    keepCardLaunchFields(nullptr, mine);
    android::njson::Value list = android::njson::Value::makeArray();
    keepCardLaunchFields(&list, mine);   // *mine is no object
    EXPECT_TRUE(list.isArray());
}

// ---- cardSystems and deviceOnlyViewIds: OA-56's view of this device's own systems and the card's ----

using Shown = std::vector<std::pair<size_t, std::string>>;

static LocalSystem local(const char* id, bool deviceOnly, bool cards = false) {
    LocalSystem l;
    l.id = id;
    l.deviceOnly = deviceOnly;
    l.cards = cards;
    return l;
}

TEST(NanoSystemsMergedView, OnlyTheCardsSystemsGoIntoItsLists) {
    // esdeSystemsJson (nano/systems.json) and esdeStoreWriteCustomSystems (es_systems.xml) write these.
    EXPECT_EQ(cardSystems({false, true, false, true}), (std::vector<size_t>{0, 2}));
    EXPECT_TRUE(cardSystems({true, true}).empty());
    EXPECT_TRUE(cardSystems({}).empty());
}

TEST(NanoSystemsMergedView, ThisDevicesOwnSystemsStayBesideTheCards) {
    // nano_systems.json as stored: gb and snes are the card's; pico8 and the PSP were made here while
    // no card was in use. The view shows each of this device's own as it is.
    const std::vector<LocalSystem> stored = {local("gb", false), local("pico8", true), local("snes", false),
                                             local("psp", true)};
    EXPECT_EQ(deviceOnlyViewIds(stored, {"gb", "snes"}), (Shown{{1, "pico8"}, {3, "psp"}}));
    EXPECT_TRUE(deviceOnlyViewIds({}, {"psp"}).empty());
}

TEST(NanoSystemsMergedView, ALaterCardNeverDropsThisDevicesOwn) {
    // The review's case: psx auto-added here, card A with its own psx (the same system: card A's entry
    // shows it, and nano_systems.json keeps it as it was), then card B with no psx. Adoption keeps every
    // device-only system as stored, so after card B the view shows this device's psx as itself.
    const std::vector<LocalSystem> withA = {local("psx", false), local("nes", false), local("psx", true, true)};
    EXPECT_TRUE(deviceOnlyViewIds(withA, {"psx", "nes"}).empty());   // shown by card A's entry
    const std::vector<LocalSystem> withB = {local("gb", false), local("psx", true)};
    EXPECT_EQ(deviceOnlyViewIds(withB, {"gb"}), (Shown{{1, "psx"}}));
    // No card's systems at all: the same.
    EXPECT_EQ(deviceOnlyViewIds({local("psx", true)}, {}), (Shown{{0, "psx"}}));
}

TEST(NanoSystemsMergedView, SameFoldersOneSystem) {
    // A psx auto-added here from /sdcard/ROMs/psx, then a card whose psx scans its default folders,
    // /sdcard/ROMs/psx among them: one system, the card's entry.
    const std::vector<std::string> cards = {"/data/media/0/ROMs/psx", "/sdcard/ROMs/psx/",
                                            "/storage/emulated/0/ROMs/psx"};
    const std::vector<std::string> unscanned = foldersNotScanned({"/sdcard/ROMs/psx"}, cards);
    EXPECT_TRUE(unscanned.empty());
    EXPECT_TRUE(deviceOnlyIsCards(true, true));
    // A custom system with the card's ROM folder name (OA-60: they share a ROM folder name).
    EXPECT_TRUE(deviceOnlyIsCards(false, true));
    // The card's entry shows it: the view gives it no id of its own.
    const std::vector<LocalSystem> stored = {local("psx", false), local("pico8", true), local("psx", true, true)};
    EXPECT_EQ(deviceOnlyViewIds(stored, {"psx"}), (Shown{{1, "pico8"}}));
}

TEST(NanoSystemsMergedView, OnePlatformWithFoldersOfItsOwnIsStillOneSystem) {
    // An auto-added psx from a folder the card's psx has not: one system; the card's entry scans that
    // folder too (deviceSources), so its games stay in the view.
    const std::vector<std::string> unscanned =
        foldersNotScanned({"/sdcard/ROMs/psx", "/sdcard/Games/PlayStation", "/sdcard/Games/PlayStation/"},
                          {"/sdcard/ROMs/psx"});
    EXPECT_EQ(unscanned, (std::vector<std::string>{"/sdcard/Games/PlayStation"}));
    EXPECT_TRUE(deviceOnlyIsCards(true, false));   // psx and ps1: one catalog platform
}

TEST(NanoSystemsMergedView, ADifferentCustomSystemIsShownUnderAViewId) {
    // OA-60: no platform and another ROM folder name: a different system (folders do not decide).
    EXPECT_FALSE(deviceOnlyIsCards(false, false));
    const std::vector<LocalSystem> two = {local("new_system", true), local("new_system_2", false)};
    EXPECT_EQ(deviceOnlyViewIds(two, {"new_system", "new_system_3"}), (Shown{{0, "new_system_4"}}));
    // None of them on the card: each is shown under its own id.
    const std::vector<LocalSystem> here = {local("pico8", true), local("new_system", true)};
    EXPECT_EQ(deviceOnlyViewIds(here, {}), (Shown{{0, "pico8"}, {1, "new_system"}}));
    EXPECT_EQ(deviceOnlyViewIds(here, {"new_system"}), (Shown{{0, "pico8"}, {1, "new_system_2"}}));
    // Two of them clash: each gets its own.
    const std::vector<LocalSystem> both = {local("new_system", true), local("new_system_2", true)};
    EXPECT_EQ(deviceOnlyViewIds(both, {"new_system", "new_system_2"}),
              (Shown{{0, "new_system_3"}, {1, "new_system_2_2"}}));
    EXPECT_EQ(deviceOnlyViewIds(both, {"new_system"}), (Shown{{0, "new_system_3"}, {1, "new_system_2"}}));
    // Two of this device's own with one id (none on the card): the second is shown apart.
    EXPECT_EQ(deviceOnlyViewIds({local("x", true), local("x", true)}, {}), (Shown{{0, "x"}, {1, "x_2"}}));
}

TEST(NanoSystemsMergedView, OnePlatformWhateverTheIds) {
    // OA-60: two devices' "New System" share a ROM folder name, folders of its own or not: one system.
    EXPECT_TRUE(deviceOnlyIsCards(false, true));
    // This device's ps1 and the card's psx (one catalog platform): the card's psx entry shows it.
    EXPECT_EQ(shownByCard("ps1", {"gb", "psx"}, {false, true}), 1);
    // Two of the card's are the platform: the one with its id, else the first.
    EXPECT_EQ(shownByCard("psx", {"playstation", "psx"}, {true, true}), 1);
    EXPECT_EQ(shownByCard("ps1", {"playstation", "psx"}, {true, true}), 0);
    // None is: shown apart.
    EXPECT_EQ(shownByCard("pico8", {"gb", "psx"}, {false, false}), -1);
    EXPECT_EQ(shownByCard("psx", {}, {}), -1);
    EXPECT_EQ(shownByCard("psx", {"psx"}, {}), -1);   // same shorter than cardIds: not one system
}

TEST(NanoSystemsMergedView, ADifferentSystemWithTheSameNameGetsANumber) {
    // OA-60: "New System 2" in the view only, whatever the ids; the stored names are unchanged.
    EXPECT_EQ(deviceOnlyViewNames({"Game Boy", "New System"}, {"New System", "Pico-8"}),
              (std::vector<std::string>{"New System 2", "Pico-8"}));
    // Two of this device's own with one name: the second is numbered.
    EXPECT_EQ(deviceOnlyViewNames({}, {"New System", "New System"}),
              (std::vector<std::string>{"New System", "New System 2"}));
    EXPECT_EQ(deviceOnlyViewNames({"new system", "New System 2"}, {"New System"}),
              (std::vector<std::string>{"New System 3"}));
    EXPECT_TRUE(deviceOnlyViewNames({"Game Boy"}, {}).empty());
}

TEST(NanoSystemsMergedView, AViewIdComesWithANameOfItsOwn) {
    EXPECT_EQ(distinctName("New System", {"New System"}), "New System 2");
    EXPECT_EQ(distinctName("New System", {"new system", "New System 2"}), "New System 3");
    EXPECT_EQ(distinctName("Pico-8", {"New System"}), "Pico-8");   // the view tells them apart already
    EXPECT_EQ(distinctName("Pico-8", {}), "Pico-8");
}

TEST(NanoSystemsMergedView, AnIconFileAnotherSystemUsesIsNeverTaken) {
    const std::string dir = "/data/system/nano_user_icons";
    // This device's own new_system (held behind the card's entry, or shown as new_system_2) has
    // new_system.png: the card's new_system imports to another file, and its removal leaves that one.
    const std::vector<std::string> refs = {"builtin:3", "file:/data/system/nano_user_icons/new_system.png"};
    EXPECT_TRUE(iconFileUsed(dir + "/new_system.png", refs));
    EXPECT_FALSE(iconFileUsed(dir + "/psx.png", refs));
    EXPECT_EQ(iconFileFor(dir, "new_system", refs), dir + "/new_system_2.png");
    EXPECT_EQ(iconFileFor(dir, "new_system", {"file:/data/system/nano_user_icons/new_system.png",
                                              "file:/data/system/nano_user_icons/new_system_2.png"}),
              dir + "/new_system_3.png");
    // No other system has it: <id>.png, as before.
    EXPECT_EQ(iconFileFor(dir, "psx", refs), dir + "/psx.png");
    EXPECT_EQ(iconFileFor(dir, "psx", {}), dir + "/psx.png");
}

TEST(NanoSystemsMergedView, AGameIsInAFolderByWholeNames) {
    // recentSystemIndex: two systems with one romDir told apart by the game's folders.
    EXPECT_TRUE(inFolder("/sdcard/ROMs/new_system/a.p8", "/sdcard/ROMs/new_system"));
    EXPECT_TRUE(inFolder("/sdcard/ROMs/new_system/sub/a.p8", "/sdcard/ROMs/new_system/"));
    EXPECT_TRUE(inFolder("/sdcard/ROMs/new_system", "/sdcard/ROMs/new_system"));
    EXPECT_FALSE(inFolder("/sdcard/ROMs/new_system_2/a.p8", "/sdcard/ROMs/new_system"));
    EXPECT_FALSE(inFolder("/sdcard/ROMs/a.p8", ""));
    EXPECT_TRUE(inFolder("/sdcard/a.p8", "/"));
}

// ---- LabelImport: the one-time label import, gamelist by gamelist (OA-55 Q5) ----

TEST(NanoLabelImport, AnUnreadableGamelistHoldsUpOnlyItself) {
    const LabelImport first;   // the first pass reads every gamelist
    EXPECT_TRUE(labelImportReads(first, "snes"));
    EXPECT_TRUE(labelImportReads(first, "psx"));
    bool done = true;
    const LabelImport second = labelImportAfter(first, {"psx", "n64", "psx"}, &done);
    EXPECT_FALSE(done);   // the others are imported; these two are read again, and only they
    EXPECT_TRUE(second.retryOnly);
    EXPECT_EQ(second.retry, (std::vector<std::string>{"n64", "psx"}));
    EXPECT_FALSE(labelImportReads(second, "snes"));
    EXPECT_TRUE(labelImportReads(second, "psx"));
    EXPECT_TRUE(labelImportReads(second, "n64"));
    const LabelImport third = labelImportAfter(second, {"psx"}, &done);   // n64 read now
    EXPECT_FALSE(done);
    EXPECT_EQ(third.retry, (std::vector<std::string>{"psx"}));
    EXPECT_FALSE(labelImportReads(third, "n64"));
    const LabelImport last = labelImportAfter(third, {}, &done);   // psx read at last
    EXPECT_TRUE(done);
    EXPECT_TRUE(last.retry.empty());
}

TEST(NanoLabelImport, AFolderThePassDidNotReadIsNotKept) {
    LabelImport s;
    s.retryOnly = true;
    s.retry = {"psx"};
    bool done = false;
    // snes was imported at an earlier pass (the other Nano process may name it): not read again.
    EXPECT_TRUE(labelImportAfter(s, {"snes"}, &done).retry.empty());
    EXPECT_TRUE(done);
    EXPECT_EQ(labelImportAfter(s, {"psx"}, nullptr).retry, (std::vector<std::string>{"psx"}));
}

// ---- FileLock: the two Nano processes around nano_game_emulators.json (OA-46) ----

namespace {

int readCount(const std::string& path) {
    char buf[32] = {};
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    const ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return n > 0 ? atoi(buf) : 0;
}

// A load-change-save as setGameEmulator makes it: read, add one, write a temp file, rename it over.
void addOne(const std::string& path) {
    const std::string text = std::to_string(readCount(path) + 1);
    const std::string tmp = path + ".tmp";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    const bool ok = write(fd, text.data(), text.size()) == (ssize_t)text.size();
    close(fd);
    if (ok) rename(tmp.c_str(), path.c_str());
}

}  // namespace

TEST(NanoFileLock, HeldUntilItGoes) {
    nanotest::TempDir t("filelock");
    ASSERT_FALSE(t.path().empty());
    const std::string path = t / "picks.json.lock";
    {
        const FileLock lock(path);
        ASSERT_TRUE(lock.held());
        const int other = open(path.c_str(), O_RDWR | O_CLOEXEC);   // as the other Nano process opens it
        ASSERT_GE(other, 0);
        EXPECT_NE(flock(other, LOCK_EX | LOCK_NB), 0);
        EXPECT_EQ(errno, EWOULDBLOCK);
        close(other);
    }
    const int other = open(path.c_str(), O_RDWR | O_CLOEXEC);
    ASSERT_GE(other, 0);
    EXPECT_EQ(flock(other, LOCK_EX | LOCK_NB), 0);   // released with it
    close(other);
    struct stat st;
    ASSERT_EQ(stat(path.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600u);
}

TEST(NanoFileLock, NotHeldWhereNoFileCanBeMade) {
    nanotest::TempDir t("filelockno");
    ASSERT_FALSE(t.path().empty());
    const FileLock lock(t / "missing/picks.json.lock");
    EXPECT_FALSE(lock.held());
}

// Two processes each make 200 load-change-saves of one file under the lock: none is lost.
TEST(NanoFileLock, TwoProcessesLoseNoChange) {
    nanotest::TempDir t("filelockrace");
    ASSERT_FALSE(t.path().empty());
    const std::string file = t / "picks.json", lockPath = file + ".lock";
    constexpr int kEach = 200;
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    for (int i = 0; i < kEach; i++) {
        const FileLock lock(lockPath);
        if (!lock.held() && child == 0) _exit(1);
        addOne(file);
    }
    if (child == 0) _exit(0);
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
    EXPECT_EQ(readCount(file), 2 * kEach);
}

TEST(ApplyImageDefault, ACoreDefaultClearsTheAppsFields) {
    SeededLaunch l;
    l.id = l.romDir = "nds";
    l.libretro = false;
    l.packageName = l.launchPkg = "com.example.ds";
    l.launchIntent = "-n com.example.ds/.Main {file.uri}";
    l.launchArgs = "--app-args";
    applyImageDefault({"melondsds_libretro_android.so", "", ""}, &l);
    EXPECT_EQ(l.id, "nds");
    EXPECT_TRUE(l.libretro);
    EXPECT_EQ(l.coreSo, "melondsds_libretro_android.so");
    EXPECT_EQ(l.packageName, "");
    EXPECT_EQ(l.launchPkg, "");
    EXPECT_EQ(l.launchIntent, "");
    EXPECT_EQ(l.launchArgs, "");
}

TEST(ApplyImageDefault, AnAppDefaultClearsTheCore) {
    SeededLaunch l;
    l.id = l.romDir = "psp";
    l.coreSo = "ppsspp_libretro_android.so";
    l.launchArgs = "--core-args";
    applyImageDefault({"", "org.ppsspp.ppsspp", "-n org.ppsspp.ppsspp/.PpssppActivity"}, &l);
    EXPECT_FALSE(l.libretro);
    EXPECT_EQ(l.coreSo, "");
    EXPECT_EQ(l.packageName, "org.ppsspp.ppsspp");
    EXPECT_EQ(l.launchPkg, "org.ppsspp.ppsspp");
    EXPECT_EQ(l.launchIntent, "-n org.ppsspp.ppsspp/.PpssppActivity");
    EXPECT_EQ(l.launchArgs, "");
}

TEST(TakeImageDefaults, CoreDefaultReplacesTheSeedPlayer) {
    // parity-02: GBA seeds with Android's gpsp, Linux's default is mgba.
    SeededLaunch gba;
    gba.id = gba.romDir = "gba";
    gba.libretro = true;
    gba.coreSo = "gpsp_libretro_android.so";
    gba.launchArgs = "--seed-args";
    std::vector<SeededLaunch> systems = {gba};
    takeImageDefaults(&systems, {{"gba", {"mgba_libretro_android.so", "", ""}}});
    EXPECT_TRUE(systems[0].libretro);
    EXPECT_EQ(systems[0].coreSo, "mgba_libretro_android.so");
    EXPECT_EQ(systems[0].launchArgs, "");
}

TEST(TakeImageDefaults, PackageDefaultReplacesACoreSeed) {
    SeededLaunch nds;
    nds.id = nds.romDir = "nds";
    nds.libretro = true;
    nds.coreSo = "melonds_libretro_android.so";
    std::vector<SeededLaunch> systems = {nds};
    takeImageDefaults(&systems, {{"nds", {"", "com.example.ds", "-n com.example.ds/.Main {file.uri}"}}});
    EXPECT_FALSE(systems[0].libretro);
    EXPECT_EQ(systems[0].coreSo, "");
    EXPECT_EQ(systems[0].packageName, "com.example.ds");
    EXPECT_EQ(systems[0].launchPkg, "com.example.ds");
    EXPECT_EQ(systems[0].launchIntent, "-n com.example.ds/.Main {file.uri}");
}

TEST(TakeImageDefaults, LookupIsRomDirThenId) {
    SeededLaunch s;
    s.id = "custom-id";
    s.romDir = "gba";
    s.coreSo = "gpsp_libretro_android.so";
    std::vector<SeededLaunch> systems = {s};
    takeImageDefaults(&systems, {{"custom-id", {"by_id.so", "", ""}}, {"gba", {"by_romdir.so", "", ""}}});
    EXPECT_EQ(systems[0].coreSo, "by_romdir.so");
    systems = {s};
    takeImageDefaults(&systems, {{"custom-id", {"by_id.so", "", ""}}});
    EXPECT_EQ(systems[0].coreSo, "by_id.so");
}

TEST(TakeImageDefaults, NoDefaultLeavesTheSystemUnchanged) {
    SeededLaunch s;
    s.id = s.romDir = "saturn";
    s.libretro = false;
    s.packageName = s.launchPkg = "org.example.saturn";
    s.launchIntent = "-n org.example.saturn/.Main";
    s.launchArgs = "--keep";
    std::vector<SeededLaunch> systems = {s};
    takeImageDefaults(&systems, {{"gba", {"mgba_libretro_android.so", "", ""}}});
    EXPECT_FALSE(systems[0].libretro);
    EXPECT_EQ(systems[0].launchPkg, "org.example.saturn");
    EXPECT_EQ(systems[0].launchArgs, "--keep");
}

TEST(FindImageDefault, RomDirThenIdThenNone) {
    // The one lookup takeImageDefaults and NanoMenu::emuDefaultFields share (parity-02).
    const std::map<std::string, ImageDefault> defaults = {
        {"gba", {"mgba_libretro_android.so", "", ""}}, {"my-psp", {"", "org.ppsspp.ppsspp", "-n x/.y"}}};
    auto it = findImageDefault(defaults, "gba", "custom-id");
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "gba");
    it = findImageDefault(defaults, "psp", "my-psp");
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "my-psp");
    EXPECT_EQ(it->second.package, "org.ppsspp.ppsspp");
    EXPECT_TRUE(findImageDefault(defaults, "saturn", "saturn") == defaults.end());
    const std::map<std::string, ImageDefault> none;
    EXPECT_TRUE(findImageDefault(none, "gba", "gba") == none.end());
}

TEST(FindImageDefault, ASecondSystemHasItsPlatforms) {
    std::map<std::string, ImageDefault> defaults = {
        {"psx", {"pcsx_rearmed_libretro_android.so", "", ""}}, {"wonderswan", {"mednafen_wswan_libretro_android.so", "", ""}}};
    auto it = findImageDefault(defaults, "psx_2", "psx_2");
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "psx");
    it = findImageDefault(defaults, "ws_2", "ws_2");
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "wonderswan");
    EXPECT_TRUE(findImageDefault(defaults, "new_system_2", "new_system_2") == defaults.end());
    defaults["psx_2"] = {"swanstation_libretro_android.so", "", ""};   // one of its own comes first
    it = findImageDefault(defaults, "psx_2", "psx_2");
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "psx_2");
}

TEST(FindImageDefault, AnEmulatorCatalogsNameForTheSystem) {
    // The store's keys are ES-DE's names, the catalog's systems have its own ("ws" for WonderSwan).
    const std::map<std::string, ImageDefault> defaults = {
        {"wonderswan", {"mednafen_wswan_libretro_android.so", "", ""}},
        {"n3ds", {"", "org.azahar_emu.azahar", ""}},
        {"mastersystem", {"genesis_plus_gx_libretro_android.so", "", ""}},
        {"tg16", {"exact.so", "", ""}},
        {"pcengine", {"alias.so", "", ""}},
    };
    auto it = findImageDefault(defaults, "ws", "ws");
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "wonderswan");
    it = findImageDefault(defaults, "WS", "custom");   // the folder's case does not matter
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "wonderswan");
    it = findImageDefault(defaults, "my-3ds-folder", "3ds");   // the id, when the folder names nothing
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "n3ds");
    it = findImageDefault(defaults, "tg16", "tg16");   // a key of its own comes before another's alias
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "tg16");
    it = findImageDefault(defaults, "master", "3ds");   // the folder before the id
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "mastersystem");
    it = findImageDefault(defaults, "ws", "n3ds");   // an exact id before the folder's alias
    ASSERT_TRUE(it != defaults.end());
    EXPECT_EQ(it->first, "n3ds");
    EXPECT_TRUE(findImageDefault(defaults, "", "") == defaults.end());
    EXPECT_TRUE(findImageDefault(defaults, "wsc", "wsc") == defaults.end());   // WonderSwan Color is another
}

TEST(ImageDefaultPlayer, ThePlatformsDefaultAmongItsPlayers) {
    auto core = [](const char* so) {
        Player p;
        p.libretro = true;
        p.coreSo = so;
        return p;
    };
    auto app = [](const char* package) {
        Player p;
        p.package = package;
        return p;
    };
    const std::map<std::string, ImageDefault> defaults = {
        {"saturn", {"", "org.devmiyax.yabasanshioro2", "-n x/.y"}},
        {"wonderswan", {"mednafen_wswan_libretro_android.so", "", ""}},
    };
    // Saturn's is the standalone, though a core comes first in the picker's order.
    const std::vector<Player> saturn = {core("mednafen_saturn_libretro_android.so"), app("org.devmiyax.yabasanshioro2")};
    EXPECT_EQ(imageDefaultPlayer(defaults, "saturn", saturn), 1);
    // The catalog's id is not the store's name.
    const std::vector<Player> ws = {app("com.swanemu"), core("mednafen_wswan_libretro_android.so")};
    EXPECT_EQ(imageDefaultPlayer(defaults, "ws", ws), 1);
    // The default does not run here (it is not among the players), or there is none.
    EXPECT_EQ(imageDefaultPlayer(defaults, "saturn", {saturn[0]}), -1);
    EXPECT_EQ(imageDefaultPlayer(defaults, "gba", {core("mgba_libretro_android.so")}), -1);
    EXPECT_EQ(imageDefaultPlayer(defaults, "saturn", {}), -1);
    // A core is never taken for an app of the same name, nor an app for a core.
    EXPECT_EQ(imageDefaultPlayer({{"x", {"a", "", ""}}}, "x", {app("a")}), -1);
    EXPECT_EQ(imageDefaultPlayer({{"x", {"", "a", ""}}}, "x", {core("a")}), -1);
}

// ---- the folders the auto-add takes for systems ----

// ROMs/wiiu holding only .wua files was passed over as empty: the common types have none of Wii U's.
TEST(NanoSystemsAutoAdd, AFolderWithOnlyItsOwnPlatformsTypesIsFound) {
    nanotest::TempDir t("autoadd");
    mkdirs(t / "wiiu");
    touch(t / "wiiu/Game.WUA");
    mkdirs(t / "psx/Game");
    touch(t / "psx/Game/Game.bin");
    mkdirs(t / "n3ds");
    touch(t / "n3ds/systeminfo.txt");
    EXPECT_TRUE(folderHasRom(t / "wiiu", autoAddExts(".iso,.wua,.wux")));
    EXPECT_FALSE(folderHasRom(t / "wiiu", autoAddExts("")));
    // The common types still count beside the platform's.
    EXPECT_TRUE(folderHasRom(t / "psx", autoAddExts(".chd,.cue")));
    // ES-DE's note in a folder it made is no game.
    EXPECT_FALSE(folderHasRom(t / "n3ds", autoAddExts(".3ds,.cci")));
}

TEST(NanoSystemsAutoAdd, MergeExtsKeepsEachTypeOnce) {
    EXPECT_EQ(mergeExts(".gb,.gbc", ".gbc,.sgb,.gb"), ".gb,.gbc,.sgb");
    EXPECT_EQ(mergeExts("", ".bs,.bs"), ".bs");
    EXPECT_EQ(mergeExts(".gbc", ".gb"), ".gbc,.gb");   // no part of another
    EXPECT_EQ(mergeExts(".gb", ""), ".gb");
    EXPECT_EQ(mergeExts("", ""), "");
}

// The folder's own platform before one that comes earlier with its alias.
TEST(NanoSystemsAutoAdd, AFoldersOwnPlatformComesBeforeItsAliases) {
    const std::vector<std::string> ids = {"arcade", "mame"};
    EXPECT_EQ(platformForFolder("MAME", ids), 1);
    EXPECT_EQ(platformForFolder("mame2003", ids), 0);
    EXPECT_EQ(platformForFolder("bios", ids), -1);
}

// The names of handheld cards and of ES-DE's variants that no alias group has.
TEST(NanoSystemsAutoAdd, ShortAndVariantFolderNamesAreTheirConsoles) {
    const std::vector<std::string> ids = {"amiga", "amigacd32", "cps1", "cps2", "cps3", "fbneo", "fds", "gc", "mame",
                                          "master", "nes", "ps2", "ps3", "psp", "psx", "sg-1000", "snes"};
    auto platform = [&](const char* folder) {
        const int i = autoAddPlatform(folder, ids);
        return i < 0 ? std::string() : ids[i];
    };
    for (const auto& [folder, want] : std::vector<std::pair<const char*, const char*>>{
             {"PS", "psx"}, {"ps", "psx"}, {"FC", "nes"}, {"SFC", "snes"}, {"amiga600", "amiga"},
             {"Amiga1200", "amiga"}, {"mark3", "master"}, {"cps", "mame"}})
        EXPECT_EQ(platform(folder), want) << folder;
    // A name that is another system's stays that one's.
    for (const char* own : {"ps2", "ps3", "psp", "cps1", "cps2", "cps3", "fds", "gc", "amigacd32", "fbneo", "sg-1000"})
        EXPECT_EQ(platform(own), own);
    EXPECT_EQ(platform("media"), "");
    EXPECT_EQ(platform(""), "");
    // A platform the catalog calls by the name itself comes first; one it has not is not made up.
    EXPECT_EQ(autoAddPlatform("PS", {"psx", "ps"}), 1);
    EXPECT_EQ(autoAddPlatform("PS", {"nes"}), -1);
    // A system does not begin to scan these folders by itself.
    for (const auto& a : romFolderAliases("psx")) EXPECT_NE(a, "ps");
    for (const auto& a : romFolderAliases("nes")) EXPECT_NE(a, "fc");
}

// A system the player made for such a folder keeps it: its games are not listed under PlayStation too.
TEST(NanoSystemsAutoAdd, APlayersSystemKeepsItsFolder) {
    SysCore psx = core("psx", "mednafen_psx_hw_libretro_android.so");
    SysCore mine = core("my_playstation", "pcsx_rearmed_libretro_android.so", false);
    mine.folders = {"/mnt/media_rw/1234-ABCD/Roms/PS/"};
    EXPECT_EQ(systemOfFolder({psx, mine}, "/mnt/media_rw/1234-ABCD/ROMs/PS"), 1);   // cards ignore case
    EXPECT_EQ(systemOfFolder({psx, mine}, "/data/media/0/ROMs/PS"), -1);            // another PS folder
    EXPECT_EQ(systemOfFolder({psx, mine}, "/mnt/media_rw/1234-ABCD/ROMs/PS/Disc 1"), -1);
    const SysCore named = catalogMade("ps", "PS", "PS");   // by its name, with no folder chosen
    EXPECT_EQ(systemOfFolder({psx, named}, "/data/media/0/ROMs/PS"), 1);
    EXPECT_EQ(systemOfFolder({named, mine}, "/mnt/media_rw/1234-ABCD/ROMs/PS"), 1);   // the chosen one first
    EXPECT_EQ(systemOfFolder({psx}, "/"), -1);
    EXPECT_EQ(autoAddExisting({psx, mine}, "/mnt/media_rw/1234-ABCD/ROMs/PS", "psx"), 1);
    EXPECT_EQ(autoAddExisting({psx, mine}, "/data/media/0/ROMs/PS", "psx"), 0);   // another PS folder: PlayStation's
}

// A folder goes to the platform's system, by its id, then by its folder's group; else a new one is made.
TEST(NanoSystemsAutoAdd, AFolderGoesToThePlatformsSystem) {
    const SysCore genesis = core("genesis", "genesis_plus_gx_libretro_android.so");
    const SysCore coleco = catalogMade("coleco", "COLECO", "coleco");
    EXPECT_EQ(autoAddExisting({coleco, genesis}, "/data/media/0/ROMs/megadrive", "genesis"), 1);
    EXPECT_EQ(autoAddExisting({genesis, coleco}, "/data/media/0/ROMs/ColecoVision", "coleco"), 1);
    EXPECT_EQ(autoAddExisting({genesis, coleco}, "/data/media/0/ROMs/nes", "nes"), -1);
    EXPECT_EQ(autoAddExisting({}, "/data/media/0/ROMs/nes", "nes"), -1);
}

// Nano once stored the catalog's trs-80 as trs_80. That system is found by ROMs/trs-80, whether it lists the
// folder or was added by hand, and scans it; the first of the copies made meanwhile is the one, and a copy
// left alone keeps the folder it lists.
TEST(NanoSystemsAutoAdd, ATrs80StoredWithAnUnderscoreIsFoundAgain) {
    const std::string folder = "/mnt/media_rw/1234-ABCD/ROMs/trs-80";
    SysCore imported = catalogMade("trs_80", "Tandy TRS-", "trs-80");
    SysCore copy = catalogMade("trs_80_2", "Tandy TRS-", "trs-80");
    imported.folders = {folder};
    copy.folders = {folder};
    SysCore byHand = imported;
    byHand.folders.clear();
    EXPECT_EQ(autoAddExisting({imported}, folder, "trs-80"), 0);
    EXPECT_EQ(autoAddExisting({byHand}, folder, "trs-80"), 0);
    EXPECT_EQ(autoAddExisting({copy, imported}, folder, "trs-80"), 1);
    EXPECT_EQ(autoAddExisting({copy}, folder, "trs-80"), 0);
    EXPECT_EQ(autoAddExisting({copy}, "/data/media/0/ROMs/trs-80", "trs-80"), -1);   // another folder
    // A list of several platforms' folders before the copy does not hide it.
    SysCore mixed = core("new_system", "", false);
    mixed.folders = {"/mnt/media_rw/1234-ABCD/ROMs/zx81", folder};
    EXPECT_EQ(autoAddExisting({mixed, copy}, folder, "trs-80"), 1);
    const auto scans = romFolderAliases("trs_80");
    EXPECT_EQ(scans.front(), "trs_80");
    EXPECT_NE(std::find(scans.begin(), scans.end(), "trs-80"), scans.end());
}

// A player's own list of several platforms' folders does not stop an import from making a platform's system.
TEST(NanoSystemsAutoAdd, AMixedListIsNoPlatformsSystem) {
    SysCore eightBit = core("new_system", "", false);
    eightBit.folders = {"/data/media/0/ROMs/c64", "/data/media/0/ROMs/zx81"};
    EXPECT_EQ(autoAddExisting({eightBit}, "/data/media/0/ROMs/c64", "c64"), -1);
    eightBit.id = eightBit.romDir = "new_system_2";
    EXPECT_EQ(autoAddExisting({eightBit}, "/data/media/0/ROMs/c64", "c64"), -1);
    SysCore gb = core("gb", "gambatte_libretro_android.so");
    gb.folders = {"/data/media/0/ROMs/gb", "/data/media/0/ROMs/sgb"};
    EXPECT_EQ(autoAddExisting({gb}, "/data/media/0/ROMs/sgb", "sgb"), -1);
    // A second system of the platform left alone is.
    SysCore psx2 = core("psx_2", "", false);
    psx2.folders = {"/data/media/0/ROMs/psx/"};
    EXPECT_EQ(autoAddExisting({eightBit, psx2}, "/data/media/0/ROMs/psx", "psx"), 1);
}

// A platform of a player's own catalog whose '-' Nano once stored as '_', which no folder group has.
TEST(NanoSystemsAutoAdd, AnOwnCatalogsSystemStoredWithAnUnderscoreIsFoundAgain) {
    const SysCore stored = core("my_system", "", false);
    EXPECT_EQ(autoAddExisting({stored}, "/data/media/0/ROMs/my-system", "my-system"), 0);
}

// A TRS-80 added by hand beside a stored trs_80 is a second system, as a second PlayStation is: under the id
// trs-80 it listed the same games again, and a card's entry took the stored one's place.
TEST(NanoSystemsAutoAdd, ASecondSystemGetsANumber) {
    EXPECT_EQ(uniqueSystemId("trs-80", {}), "trs-80");
    EXPECT_EQ(uniqueSystemId("trs-80", {"psx", "trs_80"}), "trs-80_2");
    EXPECT_EQ(uniqueSystemId("trs-80", {"trs-80"}), "trs-80_2");
    EXPECT_EQ(uniqueSystemId("trs-80", {"trs_80", "trs_80_2"}), "trs-80_3");
    EXPECT_EQ(uniqueSystemId("psx", {"psx", "psx_2", "ps2"}), "psx_3");
    EXPECT_EQ(uniqueSystemId("trs-80", {"trs_80_2"}), "trs-80");   // its first was removed
    // The two are not one platform to a card's view, and the second still plays as the TRS-80.
    EXPECT_EQ(platformForFolder("trs_80", {"trs-80"}), 0);
    EXPECT_EQ(platformForFolder("trs-80_2", {"trs-80"}), -1);
}

// The id becomes a folder's name and part of a property's: a player's own catalog may have any.
TEST(NanoSystemsAutoAdd, ACatalogIdMakesAPlainSystemId) {
    for (const auto& [uid, want] : std::vector<std::pair<const char*, const char*>>{
             {"trs-80", "trs-80"}, {"ps2", "ps2"}, {"My-System", "my-system"}, {"my  system!", "my_system"},
             {"../etc", "etc"}, {"a/b", "a_b"}, {"--", "system"}, {"", "system"}})
        EXPECT_EQ(catalogSystemId(uid), want) << uid;
}

// The picker's order among cores and among apps is by name, and the first that runs is taken from it.
TEST(NanoSystemsHeal, PlayerChoicesAreByNameWithinCoresAndApps) {
    auto player = [](const char* name, const char* so, const char* package) {
        Player p;
        p.name = name;
        p.libretro = *so != 0;
        p.coreSo = so;
        p.package = package;
        return p;
    };
    const std::vector<Player> players = {player("Zed", "", "org.zed"), player("RetroArch 64 - zeta", "zeta.so", ""),
                                         player("Retroarch 64 - Alpha", "alpha.so", ""), player("an app", "", "org.an")};
    bool noneReady = true;
    EXPECT_EQ(playerChoices(players, [](const Player&) { return true; }, &noneReady), (std::vector<size_t>{2, 1, 3, 0}));
    const auto all = [](const std::string&) { return true; };
    EXPECT_EQ(firstPlayerThatRuns(players, all, all), 2);
}

// ---- the systems the build really ships ----

namespace {

struct Shipped {
    SysCore system;
    std::string platform;   // its player's platform in the emulator catalog, "" for a launch written out
};

// mods/nano-systems.txt: "<folder>  name=...  player=<platform>.ra64.<core>", or player=<platform>.<app>, or package=<app>.
std::vector<Shipped> shippedSystems(const std::string& repo) {
    std::vector<Shipped> out;
    std::ifstream f(repo + "/mods/nano-systems.txt");
    for (std::string line; std::getline(f, line);) {
        const std::string folder = line.substr(0, line.find(' '));
        if (folder.empty() || folder[0] == '#') continue;
        Shipped s;
        s.system = app(folder.c_str());
        const size_t at = line.find("  player=");
        if (at != std::string::npos) {
            std::string player = line.substr(at + 9);
            player = player.substr(0, player.find_first_of(" \r"));
            const size_t dot = player.find('.');
            s.platform = player.substr(0, dot);
            if (dot != std::string::npos && player.compare(dot, 6, ".ra64.") == 0)
                s.system = core(folder.c_str(), (player.substr(dot + 6) + "_libretro_android.so").c_str());
        }
        out.push_back(s);
    }
    return out;
}

// mods/retroarch-cores.txt: "<core>  # ..." or "D - <core>  # ...".
std::set<std::string> shippedCores(const std::string& repo) {
    std::set<std::string> out;
    std::ifstream f(repo + "/mods/retroarch-cores.txt");
    for (std::string line; std::getline(f, line);) {
        std::istringstream words(line.substr(0, line.find('#')));
        std::string word;
        while (words >> word)
            if (word != "D" && word != "-") out.insert(word + "_libretro_android.so");
    }
    return out;
}

}  // namespace

// The repair with the lists the image is made from: every system of Nano's own table ends on a core
// that is there, and exactly the build's other systems come back.
TEST(NanoSystemsShipped, NanosOwnTableIsRepairedToTheImages) {
    const std::string repo = nanotest::buildRepo("mods/nano-systems.txt");
    if (repo.empty()) GTEST_SKIP() << "the build repo's mods/nano-systems.txt is not reachable (THIMSY_DIR)";
    std::vector<SysCore> bundled;
    for (const auto& s : shippedSystems(repo)) bundled.push_back(s.system);
    const std::set<std::string> cores = shippedCores(repo);
    ASSERT_FALSE(bundled.empty());
    ASSERT_FALSE(cores.empty());
    auto systems = nanoSeed();
    const auto installed = [&cores](const std::string& so) { return cores.count(so) > 0; };
    for (const auto& r : staleCoreRepairs(systems, bundled, kNanoCores, installed)) systems[r.index].coreSo = r.coreSo;
    std::set<std::string> had;
    for (const auto& s : systems) {
        had.insert(s.id);
        if (s.libretro) {
            EXPECT_TRUE(cores.count(s.coreSo)) << s.id << " " << s.coreSo;
        }
    }
    std::vector<std::string> others, back;
    for (const auto& b : bundled)
        if (!had.count(b.id)) others.push_back(b.id);
    for (size_t i : missingBundledSystems(systems, bundled)) back.push_back(bundled[i].id);
    EXPECT_EQ(back, others);
}

// Arcade's Emulator screen searched for "ARC", which every RetroArch core's name has: its folder was not
// known for the catalog's MAME platform. Each system's folder names the platform its player is from, for
// the picker and the image defaults (emuCatalogPlatformOf) and for the auto-add (platformForFolder).
TEST(NanoSystemsShipped, EachIsItsPlayersPlatform) {
    const std::string repo = nanotest::buildRepo("mods/nano-systems.txt");
    if (repo.empty()) GTEST_SKIP() << "the build repo's mods/nano-systems.txt is not reachable (THIMSY_DIR)";
    const auto shipped = shippedSystems(repo);
    std::vector<std::string> platforms;
    for (const auto& s : shipped)
        if (!s.platform.empty()) platforms.push_back(s.platform);
    ASSERT_FALSE(platforms.empty());
    for (const auto& s : shipped) {
        if (s.platform.empty()) continue;
        SCOPED_TRACE(s.system.id + " played as " + s.platform);
        EXPECT_TRUE(android::esdesys::emuCatalogPlatformOf(s.system.id, s.platform));
        const int i = platformForFolder(s.system.id, platforms);
        ASSERT_GE(i, 0);
        EXPECT_EQ(platforms[i], s.platform);
    }
}

// The emulator of a system Nano adds by itself (PARITY.md PA-313), one rule on Android and Linux.

namespace {

Player autoAddCore(const char* so) {
    Player p;
    p.libretro = true;
    p.coreSo = so;
    return p;
}

Player autoAddApp(const char* package) {
    Player p;
    p.package = package;
    return p;
}

// An image's own systems, as Nano reads its nano_systems.json.
std::vector<SeededLaunch> imageSystems() {
    return {
        {"sgb", "sgb", true, "sameboy_libretro_android.so", "", "", "", ""},
        {"n64", "n64", false, "", "com.joeysretro.joey64", "com.joeysretro.joey64", "-n com.joeysretro.joey64/.M", ""},
        {"arcade", "arcade", true, "mamearcade_libretro_android.so", "", "", "", ""},
        {"pcengine", "pcengine", true, "mednafen_pce_fast_libretro_android.so", "", "", "", ""},
    };
}

}  // namespace

TEST(ImageDefaultsOf, EachSystemsOwnEmulator) {
    const auto d = imageDefaultsOf(imageSystems());
    ASSERT_EQ(d.size(), 4u);
    EXPECT_EQ(d.at("sgb").coreSo, "sameboy_libretro_android.so");
    EXPECT_EQ(d.at("sgb").package, "");
    EXPECT_EQ(d.at("n64").coreSo, "");
    EXPECT_EQ(d.at("n64").package, "com.joeysretro.joey64");
    EXPECT_EQ(d.at("n64").intent, "-n com.joeysretro.joey64/.M");
}

TEST(ImageDefaultsOf, NamesAndSystemsWithoutAnEmulator) {
    const auto d = imageDefaultsOf({
        {"custom-id", "", true, "by_id.so", "", "", "", ""},          // no ROM folder: its id
        {"other-id", "snes", true, "first.so", "", "", "", ""},       // the ROM folder before the id
        {"snes", "snes", true, "second.so", "", "", "", ""},          // the first of two
        {"", "", true, "nameless.so", "", "", "", ""},
        {"ports", "ports", true, "", "", "", "", ""},                 // no emulator
        {"intent", "intent", false, "x.so", "com.example", "", "", ""},   // a RetroArch intent: neither
    });
    ASSERT_EQ(d.size(), 2u);
    EXPECT_EQ(d.at("custom-id").coreSo, "by_id.so");
    EXPECT_EQ(d.at("snes").coreSo, "first.so");
    EXPECT_TRUE(imageDefaultsOf({}).empty());
}

TEST(AutoAddPlayer, TheImagesDefaultWhenItCanRun) {
    const auto d = imageDefaultsOf(imageSystems());
    EXPECT_EQ(autoAddPlayer(d, "sgb", {autoAddCore("mesen2_libretro_android.so"), autoAddCore("mgba_libretro_android.so"),
                                       autoAddCore("sameboy_libretro_android.so")}), 2);
    // An app, though a core comes first in the picker's order.
    EXPECT_EQ(autoAddPlayer(d, "n64", {autoAddCore("mupen64plus_next_libretro_android.so"),
                                       autoAddApp("com.joeysretro.joey64")}), 1);
}

TEST(AutoAddPlayer, TheFirstThatRunsWhenTheDefaultIsNotAmongThem) {
    // Its app or core is not installed, or hidden on this device: either way it is not among the ready.
    const auto d = imageDefaultsOf(imageSystems());
    EXPECT_EQ(autoAddPlayer(d, "sgb", {autoAddCore("mesen2_libretro_android.so"),
                                       autoAddCore("mgba_libretro_android.so")}), 0);
    EXPECT_EQ(autoAddPlayer(d, "n64", {autoAddApp("org.mupen64plusae.v3.fzurita"),
                                       autoAddApp("org.mupen64plusae.v3.alpha")}), 0);
}

TEST(AutoAddPlayer, TheFirstThatRunsWhenTheImageNamesNone) {
    const std::vector<Player> neocd = {autoAddCore("fbneo_libretro_android.so"), autoAddCore("neocd_libretro_android.so")};
    EXPECT_EQ(autoAddPlayer(imageDefaultsOf(imageSystems()), "neogeocd", neocd), 0);   // not listed
    EXPECT_EQ(autoAddPlayer({}, "neogeocd", neocd), 0);                                // no list at all
    EXPECT_EQ(autoAddPlayer(imageDefaultsOf(imageSystems()), "", neocd), 0);
}

TEST(AutoAddPlayer, NoneWhenNoneRuns) {
    // The caller then takes the catalog's first.
    EXPECT_EQ(autoAddPlayer(imageDefaultsOf(imageSystems()), "sgb", {}), -1);
}

TEST(AutoAddPlayer, TheCatalogsNameIsNotTheFolders) {
    const auto d = imageDefaultsOf(imageSystems());
    // esdesys::emuCatalogAlias's pair.
    EXPECT_EQ(autoAddPlayer(d, "tg16", {autoAddCore("mednafen_pce_libretro_android.so"),
                                        autoAddCore("mednafen_pce_fast_libretro_android.so")}), 1);
    // The folder "arcade" is the catalog's "mame", by emuCatalogAlias and by the folders' alias groups.
    const std::vector<Player> mame = {autoAddCore("mame2003_plus_libretro_android.so"),
                                      autoAddCore("mamearcade_libretro_android.so")};
    EXPECT_EQ(autoAddPlayer(d, "mame", mame), 1);
    EXPECT_EQ(autoAddPlayer(d, "MAME", mame), 1);
    // A platform's own entry comes before its group's ("mame" and "arcade" are both listed on Linux).
    EXPECT_EQ(autoAddPlayer({{"arcade", {"mamearcade_libretro_android.so", "", ""}},
                             {"mame", {"mame2003_plus_libretro_android.so", "", ""}}}, "mame", mame), 0);
    // Another arcade board is not MAME.
    EXPECT_EQ(autoAddPlayer(d, "fbneo", {autoAddCore("fbneo_libretro_android.so"),
                                         autoAddCore("mamearcade_libretro_android.so")}), 0);
}

TEST(AutoAddPlayer, TheSplitOffFoldersHeal) {
    // The heal adds the platforms no system has (splitFolderAdds) and asks for each of those alone:
    // Satellaview is there, with the emulator its user picked, and is not touched.
    const std::vector<std::string> ids = {"satellaview", "sgb"};
    SysCore bsx;
    bsx.id = bsx.romDir = "satellaview";
    bsx.libretro = true;
    bsx.coreSo = "bsnes_libretro_android.so";
    const std::vector<FoundFolder> found = {{"satellaview", "/r/satellaview", 0}, {"sgb", "/r/sgb", 1}};
    const auto adds = splitFolderAdds({bsx}, found, ids);
    ASSERT_EQ(adds.size(), 1u);
    EXPECT_EQ(ids[adds[0].platform], "sgb");
    EXPECT_EQ(autoAddPlayer(imageDefaultsOf(imageSystems()), ids[adds[0].platform],
                            {autoAddCore("mgba_libretro_android.so"), autoAddCore("sameboy_libretro_android.so")}), 1);
}

// One file of the catalog, as loadEmuCatalog and the startup worker read it (BOOT-1500).
TEST(AddCatalogFile, ThePlayersAsThePickerListsThem) {
    std::vector<CatalogEntry> c;
    addCatalogFile(R"({"platform": {"name": "Sony - PlayStation 2", "uniqueId": "ps2", "acceptedFilenameRegex": "^p$"},
        "playerList": [
          {"name": "ps2 - Aethersx2", "amStartArguments": "-n a.b/.C\n  -a  x\n", "acceptedFilenameRegex": "^q$"},
          {"name": "PS2 - play! core", "amStartArguments": "-n com.retroarch.aarch64/.R -e LIBRETRO play"},
          {"name": "ps2 - play! 32", "amStartArguments": "-n com.retroarch.ra32/.R -e LIBRETRO play"},
          {"name": "ps2 - play!", "amStartArguments": "-n com.retroarch/.R -e LIBRETRO play"},
          {"name": "ps2", "amStartArguments": "-n d.e/.F"},
          {"name": "", "amStartArguments": "-n g.h/.I"},
          {"name": "no command", "amStartArguments": " \n"}, 7]})", &c);
    ASSERT_EQ(c.size(), 3u);
    EXPECT_EQ(c[0].platform, "Sony - PlayStation 2");
    EXPECT_EQ(c[0].platformId, "ps2");
    EXPECT_EQ(c[0].player, "Aethersx2");
    EXPECT_EQ(c[0].amArgs, "-n a.b/.C -a x");
    EXPECT_EQ(c[0].playerRegex, "^q$");
    EXPECT_EQ(c[0].platformRegex, "^p$");
    EXPECT_EQ(c[1].player, "play! core");
    EXPECT_EQ(c[2].player, "ps2");
}

TEST(AddCatalogFile, APlatformWithoutANameIsLeftToTheCaller) {
    std::vector<CatalogEntry> c;
    addCatalogFile(R"({"playerList": [{"name": "A", "amStartArguments": "-n a/.B"}]})", &c);
    ASSERT_EQ(c.size(), 1u);
    EXPECT_EQ(c[0].platform, "");
    EXPECT_EQ(c[0].platformId, "");
}

TEST(AddCatalogFile, WhatIsNoCatalogFileAddsNothing) {
    std::vector<CatalogEntry> c;
    for (const char* text : {"", "{", "[]", R"({"platform": {"name": "X"}})", R"({"playerList": {"name": "A"}})"})
        addCatalogFile(text, &c);
    EXPECT_TRUE(c.empty());
}
