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

#include "NanoEsdeSystemName.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "nano_test_catalog.h"

using namespace android::esdesys;
using nanotest::catalogPlatforms;
using nanotest::dataDir;
using nanotest::kNoEsdeSystem;

TEST(EsdeSystemName, KnownNamesAndFolderAliases) {
    EXPECT_EQ("colecovision", esdeThemeSystemName("colecovision", "CV"));
    EXPECT_EQ("psx", esdeThemeSystemName("PS", ""));
    EXPECT_EQ("atarilynx", esdeThemeSystemName("lynx", ""));
    EXPECT_EQ("megadrive", esdeThemeSystemName("", "MD"));
    EXPECT_EQ("Coleco ColecoVision", esdeSystemFullName("colecovision"));
    EXPECT_EQ("", esdeSystemFullName("coleco"));
}

// CU-YABA2-LINUX-1 review: the image's emulator defaults are keyed by system names ("wonderswan"),
// the catalog by platform ids ("ws"); a new system's auto-add pick and emuPlatformFor share this map.
TEST(EsdeSystemName, EmulatorCatalogAliases) {
    EXPECT_EQ("ws", emuCatalogAlias("wonderswan"));
    EXPECT_EQ("wsc", emuCatalogAlias("WonderSwanColor"));
    EXPECT_EQ("master", emuCatalogAlias("mastersystem"));
    EXPECT_EQ("master", emuCatalogAlias("sms"));
    EXPECT_EQ("tg16", emuCatalogAlias("pcengine"));
    EXPECT_EQ("lynx", emuCatalogAlias("atarilynx"));
    EXPECT_EQ("coleco", emuCatalogAlias("colecovision"));
    EXPECT_EQ("mame", emuCatalogAlias("arcade"));
    EXPECT_EQ("trs-80", emuCatalogAlias("trs_80"));
    EXPECT_EQ("", emuCatalogAlias("saturn"));
    EXPECT_EQ("", emuCatalogAlias(""));
    EXPECT_TRUE(emuCatalogPlatformOf("wonderswan", "ws"));
    EXPECT_TRUE(emuCatalogPlatformOf("mastersystem", "master"));
    EXPECT_TRUE(emuCatalogPlatformOf("saturn", "SATURN"));
    EXPECT_FALSE(emuCatalogPlatformOf("wonderswan", "wsc"));
    EXPECT_FALSE(emuCatalogPlatformOf("saturn", "ws"));
    EXPECT_FALSE(emuCatalogPlatformOf("", "ws"));
    EXPECT_FALSE(emuCatalogPlatformOf("ws", ""));
}

// W40-D10: Linux's PortMaster ports list their gameinfo.xml in the ports folder's gamelist.xml. It is
// read before ES-DE's, so ES-DE's entry wins for a game both list (the later read replaces it).
TEST(EsdeSystemName, ThePlatformsGamelistIsReadBeforeEsdes) {
    const std::vector<std::string> esde = {"/es/gamelists/ports/gamelist.xml"};
    EXPECT_EQ(std::vector<std::string>({"/roms/ports/gamelist.xml", "/es/gamelists/ports/gamelist.xml"}),
              gamelistsInReadOrder(esde, "/roms/ports/gamelist.xml"));
    // No platform gamelist (Android, or a system of another folder): ES-DE's alone, as before.
    EXPECT_EQ(esde, gamelistsInReadOrder(esde, ""));
    // With no ES-DE gamelist (a folder ES-DE has no name for), the platform's alone.
    EXPECT_EQ(std::vector<std::string>({"/roms/ports/gamelist.xml"}),
              gamelistsInReadOrder({}, "/roms/ports/gamelist.xml"));
    // Each file read once, the platform's still first; an empty path is not a file.
    EXPECT_EQ(std::vector<std::string>({"/roms/ports/gamelist.xml", "/a/gamelist.xml"}),
              gamelistsInReadOrder({"", "/a/gamelist.xml", "/roms/ports/gamelist.xml", "/a/gamelist.xml"},
                                   "/roms/ports/gamelist.xml"));
}

// A port's first launch gives it an ES-DE entry with a play count and no text: its name and
// description from the platform's gamelist stay. What ES-DE's entry does say wins.
TEST(EsdeSystemName, AnEsdeEntryWithoutTextsKeepsThePlatforms) {
    struct Entry {   // NanoMenu::ScrapeEntry's fields that are read here
        std::string title, synopsis, genre, players, rating, releaseDate, developer, publisher, playCount;
        bool favorite = false;
    };
    auto entry = [](const char* title, const char* synopsis, const char* playCount, bool favorite) {
        Entry e;
        e.title = title;
        e.synopsis = synopsis;
        e.playCount = playCount;
        e.favorite = favorite;
        return e;
    };
    const std::vector<std::pair<std::string, Entry>> lists = {
        {"/roms/ports/Celeste.sh", entry("Celeste", "Climb.", "9", true)},
        {"/roms/ports/Doom.sh", entry("Doom", "Shoot.", "", false)},
        {"/roms/ports/Celeste.sh", entry("", "", "1", false)},
        {"/roms/ports/Doom.sh", entry("My Doom", "", "", true)},
        {"/roms/ports/Bare.sh", entry("", "", "2", false)},
    };
    auto games = lists;
    keepPlatformTexts(&games, 2);
    ASSERT_EQ(5u, games.size());
    EXPECT_EQ("Celeste", games[2].second.title);
    EXPECT_EQ("Climb.", games[2].second.synopsis);
    EXPECT_EQ("1", games[2].second.playCount);   // ES-DE's alone, the flags too
    EXPECT_FALSE(games[2].second.favorite);
    EXPECT_EQ("My Doom", games[3].second.title);
    EXPECT_EQ("Shoot.", games[3].second.synopsis);
    EXPECT_TRUE(games[3].second.favorite);
    EXPECT_EQ("", games[4].second.title);
    // Without a platform gamelist (Android) two entries of one game stay as they were read.
    games = lists;
    keepPlatformTexts(&games, 0);
    EXPECT_EQ("", games[2].second.title);
}

// The platform's gamelist keeps <path>s relative to its own folder (./Celeste.sh, the reader strips
// the ./): a game in that folder or below it has one, any other game none.
TEST(EsdeSystemName, APlatformGamelistsPathIsBelowItsFolder) {
    EXPECT_EQ("Celeste.sh", gamelistRelPath("/roms/ports/gamelist.xml", "/roms/ports/Celeste.sh"));
    EXPECT_EQ("celeste/Celeste.sh", gamelistRelPath("/roms/ports/gamelist.xml", "/roms/ports/celeste/Celeste.sh"));
    EXPECT_EQ("", gamelistRelPath("/roms/ports/gamelist.xml", "/roms/portsx/Celeste.sh"));   // a sibling folder
    EXPECT_EQ("", gamelistRelPath("/roms/ports/gamelist.xml", "/roms/ports/"));              // the folder itself
    EXPECT_EQ("", gamelistRelPath("/roms/ports/gamelist.xml", "/storage/ports/Celeste.sh")); // by name only
    EXPECT_EQ("", gamelistRelPath("gamelist.xml", "Celeste.sh"));                            // no folder
}

// A system the microSD move or a folder scan adds from the catalog keeps the platform id as its
// folder; themes name their art after the ES-DE system.
TEST(EsdeSystemName, CatalogPlatformIdsDrawAsTheirEsdeSystem) {
    EXPECT_EQ("colecovision", esdeThemeSystemName("coleco", "COLECOVISION"));
    EXPECT_EQ("colecovision", esdeThemeSystemName("COLECO", ""));
    EXPECT_EQ("n3ds", esdeThemeSystemName("3ds", ""));
    EXPECT_EQ("tg-cd", esdeThemeSystemName("tgcd", ""));
    EXPECT_EQ("mastersystem", esdeThemeSystemName("master", ""));
    EXPECT_EQ("psvita", esdeThemeSystemName("vita", ""));
    EXPECT_EQ("Nintendo 3DS", esdeSystemFullName(esdeThemeSystemName("3ds", "")));
    // gamelists/ and downloaded_media/ keep the folders they always used.
    EXPECT_EQ("coleco", esdeCanonSystemName("coleco", ""));
    EXPECT_EQ("my_games", esdeThemeSystemName("my_games", "MG"));
}

// Nano once stored the catalog's trs-80 as trs_80: such a system has the TRS-80's art and name, a second one
// (trs_80_2) its art, and both keep the gamelist and media folders they have.
TEST(EsdeSystemName, ATrs80StoredWithAnUnderscoreIsTheTrs80) {
    EXPECT_EQ("trs-80", esdeThemeSystemName("trs_80", "Tandy TRS-"));
    EXPECT_EQ("trs-80", esdeArtSystemName("trs_80", "Tandy TRS-"));
    EXPECT_EQ("trs-80", esdePlayedSystemName("trs_80", "Tandy TRS-"));
    EXPECT_EQ("Tandy TRS-80", esdeSystemFullName(esdeThemeSystemName("trs_80", "Tandy TRS-")));
    EXPECT_EQ("trs-80", esdeArtSystemName("trs_80_2", "Tandy TRS-"));
    EXPECT_EQ("trs-80", esdeArtSystemName("trs-80_2", "Tandy TRS-"));
    EXPECT_EQ("trs_80", esdeCanonSystemName("trs_80", "Tandy TRS-"));
    EXPECT_EQ("trs_80_2", esdeCanonSystemName("trs_80_2", "Tandy TRS-"));
}

// WiiWare draws with the Wii's art, though it is not the Wii system.
TEST(EsdeSystemName, GamesForAConsoleDrawAsTheConsole) {
    EXPECT_EQ("wii", esdeThemeSystemName("wiiware", ""));
    EXPECT_EQ("wiiware", esdePlatformSystemName("wiiware", ""));
    EXPECT_EQ("genesis", esdeThemeSystemName("genesismsu", ""));
    EXPECT_EQ("genesismsu", esdePlatformSystemName("genesismsu", ""));
    EXPECT_EQ("colecovision", esdePlatformSystemName("coleco", ""));
    EXPECT_EQ("n3ds", esdePlatformSystemName("3ds", ""));
}

// The catalog's pico is the Sega Pico, which ES-DE has no system for; PICO-8 is pico8.
TEST(EsdeSystemName, SegaPicoIsNotPico8) {
    EXPECT_EQ("pico", esdeThemeSystemName("pico", ""));
    EXPECT_EQ("pico", esdePlatformSystemName("pico", ""));
    EXPECT_EQ("pico", esdeCanonSystemName("pico", ""));
    EXPECT_EQ("pico8", esdeThemeSystemName("pico8", ""));
    EXPECT_EQ("pico8", esdeThemeSystemName("PICO8", ""));
}

// The Videopac+ draws with the Videopac's art, though it is not the Videopac system.
TEST(EsdeSystemName, VideopacPlusDrawsAsTheVideopac) {
    EXPECT_EQ("videopac", esdeThemeSystemName("g7400", ""));
    EXPECT_EQ("g7400", esdePlatformSystemName("g7400", ""));
}

// Boards and models ES-DE has no system for draw as their family's when it is the same machine; the
// Namco System 246 keeps its own name (the Thimsy build draws it rather than a generic arcade).
TEST(EsdeSystemName, ModelsDrawAsTheirFamily) {
    EXPECT_EQ("c64", esdeThemeSystemName("c128", ""));
    EXPECT_EQ("c128", esdePlatformSystemName("c128", ""));
    EXPECT_EQ("sega32x", esdeThemeSystemName("segacd32x", ""));
    EXPECT_EQ("namcops2", esdeThemeSystemName("namcops2", ""));
}

// ES-DE calls the Bally Astrocade astrocde; themes name its art astrocade.
TEST(EsdeSystemName, AstrocadeArtIsNamedAstrocade) {
    EXPECT_EQ("astrocade", esdeThemeSystemName("astrocade", ""));
    EXPECT_EQ("astrocade", esdeThemeSystemName("astrocde", ""));
    EXPECT_EQ("astrocde", esdePlatformSystemName("astrocade", ""));
    EXPECT_EQ("Bally Astrocade", esdeSystemFullName(esdeThemeSystemName("astrocade", "")));
    EXPECT_EQ("Bally Astrocade", esdeSystemFullName("astrocde"));
}

// Add System names a second system of a platform "<first>_<number>" (nano_makeUniqueSystem).
TEST(EsdeSystemName, OnlyNanosNumberMakesASecondSystem) {
    EXPECT_EQ("psx", secondSystemOf("psx_2"));
    EXPECT_EQ("psx", secondSystemOf("psx_9"));
    EXPECT_EQ("naomi2", secondSystemOf("naomi2_2"));
    EXPECT_EQ("new_system", secondSystemOf("new_system_2"));
    for (const char* own : {"", "_2", "psx", "ps2", "naomi2", "psx_1", "psx_02", "pc_88", "trs_80", "ps_2", "PS_2"})
        EXPECT_EQ("", secondSystemOf(own)) << own;
}

// A second PlayStation has PlayStation's art, commands and definition; its own name and the folders of its
// gamelist and media stay its own, so what a player has under them is still found.
TEST(EsdeSystemName, ASecondSystemPlaysAsTheFirst) {
    EXPECT_EQ("psx", esdeArtSystemName("psx_2", "Sony PlayS"));
    EXPECT_EQ("psx", esdePlayedSystemName("psx_2", "Sony PlayS"));
    EXPECT_EQ("n3ds", esdeArtSystemName("3ds_2", ""));       // by the catalog's id
    EXPECT_EQ("n3ds", esdePlayedSystemName("3ds_2", ""));
    EXPECT_EQ("wonderswan", esdeArtSystemName("ws_3", ""));   // by a folder's short name
    EXPECT_EQ("wii", esdeArtSystemName("wiiware_2", ""));
    EXPECT_EQ("wiiware_2", esdePlayedSystemName("wiiware_2", ""));   // no ES-DE system, as wiiware
    EXPECT_EQ("astrocade", esdeArtSystemName("astrocade_2", ""));
    EXPECT_EQ("astrocde", esdePlayedSystemName("astrocade_2", ""));

    EXPECT_EQ("psx_2", esdeCanonSystemName("psx_2", "Sony PlayS"));
    EXPECT_EQ("psx_2", esdePlatformSystemName("psx_2", "Sony PlayS"));
    EXPECT_EQ("psx_2", esdeThemeSystemName("psx_2", "Sony PlayS"));
    EXPECT_EQ("", esdeSystemFullName(esdeThemeSystemName("psx_2", "Sony PlayS")));   // so Nano's name shows
}

// Any other system is what it was.
TEST(EsdeSystemName, OtherSystemsKeepTheirOwnNames) {
    for (const char* own : {"psx", "PS", "naomi2", "ps_2", "pc_88", "my_games", "new_system_2", "Hacks_2"}) {
        EXPECT_EQ(esdeThemeSystemName(own, ""), esdeArtSystemName(own, "")) << own;
        EXPECT_EQ(esdePlatformSystemName(own, ""), esdePlayedSystemName(own, "")) << own;
    }
    EXPECT_EQ("megadrive", esdeArtSystemName("", "MD"));
    EXPECT_EQ("", esdeArtSystemName("", ""));
}

TEST(EsdeSystemName, ASecondSystemOfEveryCatalogPlatformHasItsArt) {
    const std::vector<std::string> uids = catalogPlatforms();
    ASSERT_GT(uids.size(), 100u) << dataDir();
    for (const auto& uid : uids) {
        EXPECT_EQ(esdeThemeSystemName(uid, ""), esdeArtSystemName(uid, "")) << uid;
        EXPECT_EQ(esdeThemeSystemName(uid, ""), esdeArtSystemName(uid + "_2", "")) << uid;
    }
}

TEST(EsdeSystemName, EmulatorKeys) {
    EXPECT_EQ("core:snes9x", esdeEmulatorKey(true, "snes9x_libretro_android.so", ""));
    EXPECT_EQ("core:snes9x", esdeEmulatorKey(true, "/data/data/x/cores/snes9x_libretro_android.so", "x"));
    EXPECT_EQ("", esdeEmulatorKey(true, "snes9x.so", ""));
    EXPECT_EQ("pkg:org.ppsspp.ppsspp", esdeEmulatorKey(false, "", "org.ppsspp.ppsspp"));
    EXPECT_EQ("", esdeEmulatorKey(false, "snes9x_libretro_android.so", ""));
}

// Nano's emulators by the labels ES-DE gives them (a gamelist's <altemulator> and <alternativeEmulator>).
TEST(EsdeSystemName, EmulatorLabels) {
    EXPECT_EQ("Snes9x - Current", esdeLabelForKey("snes", "core:snes9x"));
    EXPECT_EQ("Beetle PSX HW", esdeLabelForKey("psx", "core:mednafen_psx_hw"));
    EXPECT_EQ("PPSSPP (Standalone)", esdeLabelForKey("psp", "pkg:org.ppsspp.ppsspp"));
    EXPECT_EQ("M64Plus FZ (Standalone)", esdeLabelForKey("n64", "pkg:org.mupen64plusae.v3.fzurita"));
    // melonDS's own command can start WatermelonDS too; WatermelonDS's is the one made for it.
    EXPECT_EQ("WatermelonDS (Standalone)", esdeLabelForKey("nds", "pkg:me.magnum.melondualds"));
    EXPECT_EQ("SeedlessDS (Standalone)", esdeLabelForKey("nds", "pkg:com.seedlessds.app"));
    // One app with a command per media type: none of them is the app's.
    EXPECT_EQ("", esdeLabelForKey("adam", "pkg:com.seleuco.mame4d2024"));
    EXPECT_EQ("Snes9x - Current", esdeDefaultLabel("snes"));
    EXPECT_EQ("core:mesen-s", esdeKeysForLabel("snes", "Mesen-S").at(0));
    EXPECT_EQ("", esdeLabelForKey("snes", "core:not_a_core"));
    EXPECT_EQ("", esdeLabelForKey("not_a_system", "core:snes9x"));
    EXPECT_EQ(std::vector<std::string>({"core:snes9x"}), esdeKeysForLabel("snes", "Snes9x - Current"));
    EXPECT_EQ(std::vector<std::string>(), esdeKeysForLabel("snes", "No Such Emulator"));
}

TEST(EsdeSystemName, CommandsAndDefinitions) {
    const std::vector<EsdeCommand> cmds = esdeSystemCommands("3do");
    ASSERT_FALSE(cmds.empty());
    EXPECT_EQ("Opera", cmds[0].label);   // ES-DE's default first
    EXPECT_NE(std::string::npos, cmds[0].command.find("/cores/opera_libretro_android.so %EXTRA_ROM%=%ROM%"));
    EXPECT_EQ(0u, cmds[0].command.find("%EMULATOR_RETROARCH% "));
    std::string ext, platform, theme;
    ASSERT_TRUE(esdeSystemDef("n64dd", &ext, &platform, &theme));
    EXPECT_NE(std::string::npos, ext.find(".z64"));
    EXPECT_EQ("n64", platform);
    EXPECT_EQ("n64dd", theme);
    EXPECT_FALSE(esdeSystemDef("not_a_system", &ext, &platform, &theme));
}

// The emulators table and the full names table are from the same es_systems.xml.
TEST(EsdeSystemName, EveryEsdeSystemHasItsCommands) {
    for (const char* sys : {"3do", "arcade", "gb", "gba", "n3ds", "nds", "psx", "psp", "snes", "tg-cd"}) {
        EXPECT_TRUE(esdeKnownSystem(sys)) << sys;
        EXPECT_FALSE(esdeSystemCommands(sys).empty()) << sys;
        EXPECT_TRUE(esdeSystemDef(sys, nullptr, nullptr, nullptr)) << sys;
    }
}

TEST(EsdeSystemName, EveryCatalogPlatformHasAnEsdeSystemOrIsListed) {
    const std::vector<std::string> uids = catalogPlatforms();
    ASSERT_GT(uids.size(), 100u) << dataDir();
    std::set<std::string> seen;
    for (const auto& uid : uids) {
        seen.insert(uid);
        const std::string sys = esdeThemeSystemName(uid, std::string());
        if (kNoEsdeSystem.count(uid))
            EXPECT_FALSE(esdeKnownSystem(sys)) << uid << " maps to " << sys << ": drop it from kNoEsdeSystem";
        else
            EXPECT_TRUE(esdeKnownSystem(sys) || sys == "astrocade") << uid << " has no ES-DE system: map it in esdeThemeSystemName "
                                                 "or list it in kNoEsdeSystem";
    }
    for (const auto& uid : kNoEsdeSystem) EXPECT_TRUE(seen.count(uid)) << uid << " is not in the catalog";
}

TEST(EsdeSystemName, ReleaseYears) {
    EXPECT_EQ(android::esdesys::esdeSystemReleaseYear("nes"), 1985);
    EXPECT_EQ(android::esdesys::esdeSystemReleaseYear("scummvm"), 1990);
    EXPECT_EQ(android::esdesys::esdeSystemReleaseYear("arcade"), 0);
    EXPECT_EQ(android::esdesys::esdeSystemReleaseYear("no-such-system"), 0);
}
