// Emulators' ROM folders seeded from Nano's system folders (NanoRomSeed): the folder spellings, which
// folders each emulator gets (plan), what each settings file becomes (the merges: user entries kept,
// nothing added twice, a file that is not what it should be left alone) and the whole sync on an
// in-memory file system.

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoRomSeed.h"

using namespace android::nanoromseed;

namespace {

const char kHeader[] = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";
const char kTree[] = "content://com.android.externalstorage.documents/tree/";
const std::string kPs2 = std::string(kTree) + "primary%3ARoms%2FSony%20Playstation%202";
const std::string kGc = std::string(kTree) + "primary%3ARoms%2FNintendo%20GameCube";
const std::string kWii = std::string(kTree) + "primary%3ARoms%2FNintendo%20Wii";
const std::string kCardPs2 = std::string(kTree) + "1A2B-3C4D%3ARoms%2FSony%20Playstation%202";

std::string prefsWith(const std::string& body) { return std::string(kHeader) + "<map>\n" + body + "</map>\n"; }

Folder F(const std::string& volume, const std::string& rel) { return Folder{volume, rel}; }

std::string merged(Result (*fn)(std::string*, const std::vector<std::string>&, std::string*), std::string text,
                   const std::vector<std::string>& values, Result expect) {
    std::string why;
    const Result r = fn(&text, values, &why);
    EXPECT_EQ((int)expect, (int)r) << why;
    return text;
}

}  // namespace

TEST(RomSeedFolders, SpellingsOfOneFolder) {
    Folder f;
    ASSERT_TRUE(folderOf("/data/media/0/Roms/Sony Playstation 2", &f));
    EXPECT_EQ("primary", f.volume);
    EXPECT_EQ("Roms/Sony Playstation 2", f.rel);
    for (const char* p : {"/sdcard/Roms/Sony Playstation 2", "/storage/emulated/0/Roms/Sony Playstation 2/",
                          "/storage/self/primary/Roms/Sony Playstation 2"}) {
        Folder g;
        ASSERT_TRUE(folderOf(p, &g)) << p;
        EXPECT_TRUE(g == f) << p;
    }
    Folder card;
    ASSERT_TRUE(folderOf("/mnt/media_rw/1A2B-3C4D/Roms/Sony Playstation 2", &card));
    EXPECT_EQ("1A2B-3C4D", card.volume);
    EXPECT_EQ("/storage/1A2B-3C4D/Roms/Sony Playstation 2", folderPath(card));
    EXPECT_EQ("/storage/emulated/0/Roms/Sony Playstation 2", folderPath(f));
}

TEST(RomSeedFolders, RefusedPlaces) {
    Folder f;
    for (const char* p : {"/sdcard", "/sdcard/", "/storage/1A2B-3C4D", "/storage/1A2B-3C4D/", "/sdcard/Android/data/x",
                          "/sdcard/android/obb", "/sdcard/DCIM/Roms", "/sdcard/Nano Backup/Roms", "/sdcard/Roms/../x",
                          "/sdcard/Roms/./x", "/sdcard//Roms", "/sdcard/Roms/a:b", "/sdcard/Roms/a|b", "/sdcard/Roms/a\\b",
                          "/mnt/shares/nas/Roms", "/storage/emulated/10/Roms", "content://x/Roms", "Roms/x", "",
                          "/data/data/com.armsx2/files"})
        EXPECT_FALSE(folderOf(p, &f)) << p;
}

TEST(RomSeedFolders, UriAsTheFolderPickerWritesIt) {
    EXPECT_EQ(kPs2, folderUri(F("primary", "Roms/Sony Playstation 2")));
    EXPECT_EQ(std::string(kTree) + "0000-1111%3ARoms%2Fgc", folderUri(F("0000-1111", "Roms/gc")));
}

TEST(RomSeedFolders, SameFolderInAnySpelling) {
    const std::string k = sameFolderKey(kPs2);
    EXPECT_EQ(k, sameFolderKey("/storage/emulated/0/Roms/Sony Playstation 2"));
    EXPECT_EQ(k, sameFolderKey("/sdcard/roms/sony playstation 2/"));
    EXPECT_EQ(k, sameFolderKey(std::string(kTree) + "primary:Roms/Sony%20Playstation%202"));
    EXPECT_NE(k, sameFolderKey(kCardPs2));
    EXPECT_NE(k, sameFolderKey(kGc));
    EXPECT_EQ("something else", sameFolderKey("  Something Else "));
}

namespace {

std::vector<Seed> planFor(const std::string& root, const std::vector<SystemFolders>& systems,
                          const std::set<std::string>& mountedVolumes = {"primary"},
                          const std::set<std::string>& missing = {}) {
    return plan(root, systems, [&](const std::string& v) { return mountedVolumes.count(v) > 0; },
                [&](const std::string& p) { return missing.count(p) == 0; });
}

const Seed* seedOf(const std::vector<Seed>& seeds, const std::string& pkg) {
    for (const auto& s : seeds)
        if (s.pkg == pkg) return &s;
    return nullptr;
}

}  // namespace

TEST(RomSeedPlan, FoldersOfTheSystemsEachEmulatorPlays) {
    const std::vector<Seed> seeds = planFor(
        "/storage/emulated/0/Roms",
        {{"ps2", "com.armsx2", {"/data/media/0/Roms/Sony Playstation 2", "/sdcard/Roms/Sony Playstation 2"}},
         {"gc", "org.dolphinemu.dolphinemu", {"/storage/emulated/0/Roms/Nintendo GameCube"}},
         {"wii", "org.dolphinemu.dolphinemu", {"/storage/emulated/0/Roms/Nintendo Wii"}},
         {"psx", kRetroarchPkg, {"/storage/emulated/0/Roms/Sony Playstation"}},
         {"snes", kRetroarchPkg, {"/storage/emulated/0/Roms/Super Nintendo"}},
         {"xbox", "com.rfandango.haku_x", {"/storage/emulated/0/Roms/xbox"}}});
    ASSERT_EQ(3u, seeds.size());   // hakuX is Nano's own follower's: no writer here
    const Seed* arm = seedOf(seeds, "com.armsx2");
    ASSERT_TRUE(arm != nullptr);
    ASSERT_EQ(1u, arm->folders.size());   // /data/media/0 and /sdcard are one folder
    EXPECT_EQ("Roms/Sony Playstation 2", arm->folders[0].rel);
    const Seed* dol = seedOf(seeds, "org.dolphinemu.dolphinemu");
    ASSERT_TRUE(dol != nullptr);
    ASSERT_EQ(2u, dol->folders.size());
    EXPECT_EQ("Roms/Nintendo GameCube", dol->folders[0].rel);
    EXPECT_EQ("Roms/Nintendo Wii", dol->folders[1].rel);
    EXPECT_TRUE(seedOf(seeds, "com.rfandango.haku_x") == nullptr);
}

TEST(RomSeedPlan, RetroArchGetsTheRomsFolderOrTheOneTheyShare) {
    std::vector<Seed> seeds = planFor("/storage/emulated/0/Roms",
                                      {{"psx", kRetroarchPkg, {"/storage/emulated/0/Roms/Sony Playstation"}},
                                       {"snes", kRetroarchPkg, {"/storage/emulated/0/Roms/Super Nintendo"}}});
    ASSERT_EQ(1u, seeds.size());
    ASSERT_EQ(1u, seeds[0].folders.size());
    EXPECT_EQ("Roms", seeds[0].folders[0].rel);
    // ES-DE's folder is not where the systems are: the folder they share.
    seeds = planFor("/storage/emulated/0/Elsewhere", {{"psx", kRetroarchPkg, {"/sdcard/Games/psx"}},
                                                      {"snes", kRetroarchPkg, {"/sdcard/Games/snes"}}});
    ASSERT_EQ(1u, seeds.size());
    EXPECT_EQ("Games", seeds[0].folders[0].rel);
    // No common folder: left alone rather than guessed.
    seeds = planFor("", {{"psx", kRetroarchPkg, {"/sdcard/A/psx"}}, {"snes", kRetroarchPkg, {"/sdcard/B/snes"}}});
    EXPECT_TRUE(seeds.empty());
}

TEST(RomSeedPlan, OnlyFoldersThatAreThereOnAMountedVolume) {
    const std::vector<std::string> dirs = {"/storage/emulated/0/Roms/gc", "/storage/1A2B-3C4D/Roms/gc",
                                           "/mnt/shares/nas/Roms/gc", "/storage/emulated/0/Roms/gone"};
    std::vector<Seed> seeds =
        planFor("", {{"gc", "org.dolphinemu.dolphinemu", dirs}}, {"primary"}, {"/storage/emulated/0/Roms/gone"});
    ASSERT_EQ(1u, seeds.size());
    ASSERT_EQ(1u, seeds[0].folders.size());   // the card is out, the NAS cannot be given, one folder is gone
    EXPECT_EQ("primary", seeds[0].folders[0].volume);
    // The card in: internal storage first, then the card.
    seeds = planFor("", {{"gc", "org.dolphinemu.dolphinemu", {"/storage/1A2B-3C4D/Roms/gc", "/storage/emulated/0/Roms/gc"}}},
                    {"primary", "1A2B-3C4D"});
    ASSERT_EQ(2u, seeds[0].folders.size());
    EXPECT_EQ("primary", seeds[0].folders[0].volume);
    EXPECT_EQ("1A2B-3C4D", seeds[0].folders[1].volume);
    // A card's FAT names in two cases are one folder.
    seeds = planFor("", {{"gc", "org.dolphinemu.dolphinemu", {"/storage/1A2B-3C4D/Roms/gc", "/storage/1A2B-3C4D/roms/GC"}}},
                    {"1A2B-3C4D"});
    EXPECT_EQ(1u, seeds[0].folders.size());
    EXPECT_TRUE(planFor("", {}).empty());
}

TEST(RomSeedArmsx2, AddsToTheListAndKeepsTheUsersFolders) {
    const std::string text = prefsWith(
        "    <boolean name=\"setupComplete\" value=\"true\" />\n"
        "    <string name=\"romsDirs\">[&quot;content:\\/\\/com.android.externalstorage.documents\\/tree\\/primary%3AGames%2FPS2&quot;]</string>\n");
    const std::string out = merged(mergeArmsx2, text, {kPs2}, Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("primary%3AGames%2FPS2&quot;,&quot;content:\\/\\/com.android.externalstorage"
                                          ".documents\\/tree\\/primary%3ARoms%2FSony%20Playstation%202&quot;]"));
    EXPECT_NE(std::string::npos, out.find("<boolean name=\"setupComplete\" value=\"true\" />"));   // the rest as it was
    const size_t keep = text.find("&quot;]");
    EXPECT_EQ(text.substr(0, keep), out.substr(0, keep));   // her entry byte for byte
    // Twice: nothing more.
    merged(mergeArmsx2, out, {kPs2}, Result::kUnchanged);
    // The same folder spelled as a path is not added again.
    merged(mergeArmsx2, out, {"/storage/emulated/0/Games/PS2"}, Result::kUnchanged);
}

TEST(RomSeedArmsx2, NoListYet) {
    // A new settings file: the list is made.
    std::string out = merged(mergeArmsx2, prefsWith("    <boolean name=\"setupComplete\" value=\"true\" />\n"), {kPs2, kCardPs2},
                             Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("<string name=\"romsDirs\">[&quot;content:\\/\\/"));
    EXPECT_NE(std::string::npos, out.find("&quot;,&quot;content:\\/\\/"));
    merged(mergeArmsx2, out, {kPs2, kCardPs2}, Result::kUnchanged);
    // An empty element, written as Android writes one.
    out = merged(mergeArmsx2, prefsWith("    <string name=\"romsDirs\" />\n"), {kPs2}, Result::kMerged);
    EXPECT_EQ(std::string::npos, out.find("<string name=\"romsDirs\" />"));
    // An older single folder ("roms", read only while the list is missing) goes first and stays there.
    out = merged(mergeArmsx2, prefsWith("    <string name=\"roms\">content://old/tree/x</string>\n"), {kPs2}, Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("<string name=\"roms\">content://old/tree/x</string>"));
    EXPECT_NE(std::string::npos, out.find("[&quot;content:\\/\\/old\\/tree\\/x&quot;,&quot;content:\\/\\/com.android"));
    // An empty list gets the folder alone.
    out = merged(mergeArmsx2, prefsWith("    <string name=\"romsDirs\">[]</string>\n"), {kPs2}, Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("[&quot;content:\\/\\/com.android"));
}

TEST(RomSeedArmsx2, FilesItDoesNotUnderstandAreLeftAlone) {
    std::string why;
    for (const char* bad : {"", "plain text", "<map>\n    <string name=\"romsDirs\">[&quot;a&quot;</string>\n</map>\n",
                            "<map>\n    <string name=\"romsDirs\">not json</string>\n</map>\n",
                            "<map>\n    <string name=\"romsDirs\">[1,2]</string>\n</map>\n",
                            "<map>\n    <string name=\"romsDirs\">[&quot;a&quot;] x</string>\n</map>\n",
                            "<map>\n    <string name=\"romsDirs\">[&quot;a&quot;]\n"}) {
        std::string t = bad;
        why.clear();
        EXPECT_EQ((int)Result::kSkip, (int)mergeArmsx2(&t, {kPs2}, &why)) << bad;
        EXPECT_EQ(std::string(bad), t);   // never changed on a skip
        EXPECT_NE(std::string(), why);
    }
}

TEST(RomSeedDolphin, AppendsAfterTheUsersPaths) {
    const std::string mine = "/storage/emulated/0/Games/GC";
    const std::string text =
        "[General]\nLastFilename = x\nISOPaths = 1\nISOPath0 = " + mine + "\nRecursiveISOPaths = False\n[Core]\nCPUCore = 4\n";
    const std::string out = merged(mergeDolphin, text, {kGc, kWii}, Result::kMerged);
    EXPECT_EQ("[General]\nLastFilename = x\nISOPaths = 3\nISOPath0 = " + mine + "\nISOPath1 = " + kGc + "\nISOPath2 = " + kWii
                  + "\nRecursiveISOPaths = False\n[Core]\nCPUCore = 4\n",
              out);
    merged(mergeDolphin, out, {kGc, kWii}, Result::kUnchanged);
    // The user's own spelling of a folder: not added again.
    merged(mergeDolphin, text, {"/sdcard/games/gc"}, Result::kUnchanged);
}

TEST(RomSeedDolphin, NoPathsYetOrNoSection) {
    std::string out =
        merged(mergeDolphin, "[General]\nISOPaths = 0\nRecursiveISOPaths = False\n[Core]\nx = 1\n", {kGc}, Result::kMerged);
    EXPECT_EQ("[General]\nISOPaths = 1\nISOPath0 = " + kGc + "\nRecursiveISOPaths = False\n[Core]\nx = 1\n", out);
    out = merged(mergeDolphin, "[General]\nRecursiveISOPaths = False\n", {kGc}, Result::kMerged);
    EXPECT_EQ("[General]\nRecursiveISOPaths = False\nISOPaths = 1\nISOPath0 = " + kGc + "\n", out);
    out = merged(mergeDolphin, "[General]\n\n[Core]\nx = 1\n", {kGc}, Result::kMerged);
    EXPECT_EQ("[General]\nISOPaths = 1\nISOPath0 = " + kGc + "\n\n[Core]\nx = 1\n", out);
    out = merged(mergeDolphin, "[Core]\nx = 1", {kGc}, Result::kMerged);   // no section, no final newline
    EXPECT_EQ("[Core]\nx = 1\n[General]\nISOPaths = 1\nISOPath0 = " + kGc + "\n", out);
    out = merged(mergeDolphin, "", {kGc}, Result::kMerged);
    EXPECT_EQ("[General]\nISOPaths = 1\nISOPath0 = " + kGc + "\n", out);
}

TEST(RomSeedDolphin, GapsAndLineEnds) {
    // A count lower than the numbers in use: numbers go on after the highest.
    std::string out = merged(mergeDolphin, "[General]\nISOPaths = 1\nISOPath0 = /a\nISOPath4 = /b\n", {kGc}, Result::kMerged);
    EXPECT_EQ("[General]\nISOPaths = 6\nISOPath0 = /a\nISOPath4 = /b\nISOPath5 = " + kGc + "\n", out);
    // Windows line ends stay.
    out = merged(mergeDolphin, "[General]\r\nISOPaths = 0\r\n", {kGc}, Result::kMerged);
    EXPECT_EQ("[General]\r\nISOPaths = 1\r\nISOPath0 = " + kGc + "\r\n", out);
    // Empty entries are not folders; a lower-case key counts.
    out = merged(mergeDolphin, "[General]\nISOPaths = 1\nisopath0 =\n", {kGc}, Result::kMerged);
    EXPECT_EQ("[General]\nISOPaths = 2\nisopath0 =\nISOPath1 = " + kGc + "\n", out);
}

TEST(RomSeedDolphin, FilesItDoesNotUnderstandAreLeftAlone) {
    std::string why;
    std::string t = "[General]\nISOPaths = 1\n[General]\nISOPath0 = x\n";
    EXPECT_EQ((int)Result::kSkip, (int)mergeDolphin(&t, {kGc}, &why));
    t = "[General]\nISOPaths = many\n";
    EXPECT_EQ((int)Result::kSkip, (int)mergeDolphin(&t, {kGc}, &why));
    EXPECT_EQ("[General]\nISOPaths = many\n", t);
}

TEST(RomSeedRetroarch, StartFolderOnlyWhileUnset) {
    const std::string dir = "/storage/emulated/0/Roms";
    std::string out = merged(mergeRetroarch, "video_driver = \"vulkan\"\nrgui_browser_directory = \"default\"\naudio = 1\n", {dir},
                             Result::kMerged);
    EXPECT_EQ("video_driver = \"vulkan\"\nrgui_browser_directory = \"" + dir + "\"\naudio = 1\n", out);
    merged(mergeRetroarch, out, {dir}, Result::kUnchanged);
    out = merged(mergeRetroarch, "rgui_browser_directory = \"\"\n", {dir}, Result::kMerged);
    EXPECT_EQ("rgui_browser_directory = \"" + dir + "\"\n", out);
    out = merged(mergeRetroarch, "a = \"1\"", {dir}, Result::kMerged);   // missing: added at the end
    EXPECT_EQ("a = \"1\"\nrgui_browser_directory = \"" + dir + "\"\n", out);
    out = merged(mergeRetroarch, "", {dir}, Result::kMerged);
    EXPECT_EQ("rgui_browser_directory = \"" + dir + "\"\n", out);
    // The user's own folder, in any form, stays.
    for (const char* mine : {"rgui_browser_directory = \"/storage/1A2B-3C4D/Games\"\n", "rgui_browser_directory = /sdcard/x\n"})
        merged(mergeRetroarch, mine, {dir}, Result::kUnchanged);
    // The last line counts, as RetroArch reads it.
    merged(mergeRetroarch, "rgui_browser_directory = \"default\"\nrgui_browser_directory = \"/mine\"\n", {dir}, Result::kUnchanged);
    EXPECT_EQ("rgui_browser_directory = \"/x\"\r\nrgui_browser_directory = \"" + dir + "\"\r\n",
              merged(mergeRetroarch, "rgui_browser_directory = \"/x\"\r\nrgui_browser_directory = \"default\"\r\n", {dir},
                     Result::kMerged));
}

TEST(RomSeedAzahar, GameFolderOnlyWhileEmpty) {
    std::string out = merged(mergeAzahar, prefsWith("    <int name=\"a\" value=\"1\" />\n"), {kGc}, Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("<string name=\"game_path\">" + kGc + "</string>"));
    merged(mergeAzahar, out, {kWii}, Result::kUnchanged);   // set now: never changed
    out = merged(mergeAzahar, prefsWith("    <string name=\"game_path\" />\n"), {kGc}, Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("<string name=\"game_path\">" + kGc + "</string>"));
    out = merged(mergeAzahar, prefsWith("    <string name=\"game_path\"></string>\n"), {kGc}, Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("<string name=\"game_path\">" + kGc + "</string>"));
    merged(mergeAzahar, prefsWith("    <string name=\"game_path\">content://user/tree/x</string>\n"), {kGc}, Result::kUnchanged);
    std::string why, t = "<map>\n<string name=\"game_path\">x\n</map>";
    EXPECT_EQ((int)Result::kSkip, (int)mergeAzahar(&t, {kGc}, &why));
}

TEST(RomSeedSets, WatermelonAndSeedless) {
    const std::string mine = "content://user/tree/x";
    const std::string text = prefsWith("    <set name=\"rom_search_dirs\">\n        <string>" + mine + "</string>\n    </set>\n");
    std::string out = merged(mergeWatermelon, text, {kPs2}, Result::kMerged);
    EXPECT_EQ(prefsWith("    <set name=\"rom_search_dirs\">\n        <string>" + mine + "</string>\n        <string>" + kPs2
                        + "</string>\n    </set>\n"),
              out);
    merged(mergeWatermelon, out, {kPs2}, Result::kUnchanged);
    // SeedlessDS's key is not checked against its source: a file without the set is left alone, one with an
    // empty set gets the folders. WatermelonDS's key is upstream's: a missing set is created.
    {
        std::string w1, nothing = prefsWith("    <int name=\"a\" value=\"1\" />\n");
        EXPECT_EQ((int)Result::kSkip, (int)mergeSeedless(&nothing, {kPs2}, &w1));
        EXPECT_FALSE(w1.empty());
        out = merged(mergeWatermelon, nothing, {kPs2}, Result::kMerged);
        EXPECT_NE(std::string::npos, out.find("    <set name=\"rom_search_dirs\">\n        <string>" + kPs2 + "</string>\n    </set>\n</map>"));
        out = merged(mergeSeedless, prefsWith("    <set name=\"folders\" />\n"), {kPs2}, Result::kMerged);
        EXPECT_NE(std::string::npos, out.find("<set name=\"folders\">\n        <string>" + kPs2 + "</string>\n    </set>"));
    }
    out = merged(mergeWatermelon, prefsWith("    <set name=\"rom_search_dirs\" />\n"), {kPs2}, Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("<set name=\"rom_search_dirs\">\n        <string>" + kPs2 + "</string>\n    </set>"));
    // A set of something else is left alone.
    std::string why, t = prefsWith("    <set name=\"rom_search_dirs\">\n        <int value=\"1\" />\n    </set>\n");
    EXPECT_EQ((int)Result::kSkip, (int)mergeWatermelon(&t, {kPs2}, &why));
    t = "not settings";
    EXPECT_EQ((int)Result::kSkip, (int)mergeSeedless(&t, {kPs2}, &why));
}

TEST(RomSeedWriters, TheTable) {
    std::set<std::string> pkgs;
    for (const auto& w : writers()) {
        EXPECT_TRUE(pkgs.insert(w.pkg).second) << w.pkg;
        EXPECT_TRUE(w.merge != nullptr);
        EXPECT_TRUE(hasWriter(w.pkg));
    }
    EXPECT_FALSE(hasWriter("com.rfandango.haku_x"));   // Nano's own follower keeps hakuX's
    // The ones that read only through a grant, and RetroArch's plain path.
    for (const auto& w : writers()) {
        const std::string p = w.pkg;
        EXPECT_EQ(p == "com.armsx2" || p == "org.dolphinemu.dolphinemu" || p == "org.azahar_emu.azahar" || p == "me.magnum.melondualds" || p == "com.seedlessds.app",
                  w.needsGrant) << p;
        EXPECT_EQ(p != kRetroarchPkg, w.uri) << p;
    }
}

namespace {

// The settings files the firmware names (platform/firmware/EmulatorPaths.cpp's romSeedSettingsFile,
// CU-W40-C1), as the menu's Env::fileOf hands them to sync on the device.
std::string androidSettingsFile(const std::string& pkg) {
    if (pkg == "com.armsx2") return "/data/data/com.armsx2/shared_prefs/ARMSX2.xml";
    if (pkg == "org.dolphinemu.dolphinemu")
        return "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/Dolphin.ini";
    if (pkg == "org.azahar_emu.azahar")
        return "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml";
    if (pkg == "me.magnum.melondualds")
        return "/data/data/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml";
    if (pkg == "com.seedlessds.app") return "/data/data/com.seedlessds.app/shared_prefs/rom_library.xml";
    return std::string();
}

struct Disk {
    std::map<std::string, std::string> files;
    std::set<std::string> installed, running;
    std::set<std::string> granted;   // "pkg|uri"
    std::set<std::string> refuseGrant;
    std::map<std::string, std::string> backups;   // pkg -> text kept first
    bool failWrite = false, failBackup = false;
    bool record = false;                                  // Nano keeps its record of what it offered
    std::map<std::string, std::set<std::string>> offeredKeys;
    std::string raCfg;

    Env env() {
        Env e;
        e.installed = [this](const std::string& p) { return installed.count(p) > 0; };
        e.running = [this](const std::string& p) { return running.count(p) > 0; };
        e.read = [this](const std::string& path, bool, std::string* out) {
            auto it = files.find(path);
            if (it == files.end()) return false;
            *out = it->second;
            return true;
        };
        e.write = [this](const std::string& path, bool, const std::string& original, const std::string& updated) {
            if (failWrite || files[path] != original) return false;
            files[path] = updated;
            return true;
        };
        e.backup = [this](const std::string& pkg, const std::string&, const std::string& text) {
            if (failBackup) return false;
            if (!backups.count(pkg)) backups[pkg] = text;
            return true;
        };
        e.grant = [this](const std::string& pkg, const Folder& f) {
            if (refuseGrant.count(pkg)) return false;
            granted.insert(pkg + "|" + folderUri(f));
            return true;
        };
        e.fileOf = [this](const std::string& pkg) { return pkg == kRetroarchPkg ? raCfg : androidSettingsFile(pkg); };
        if (record) {
            e.offered = [this](const std::string& p) { return offeredKeys[p]; };
            e.noteOffered = [this](const std::string& p, const std::vector<std::string>& k) {
                offeredKeys[p].insert(k.begin(), k.end());
            };
        }
        return e;
    }
};

const char kArmsx2File[] = "/data/data/com.armsx2/shared_prefs/ARMSX2.xml";
const char kDolphinFile[] = "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/Dolphin.ini";

std::vector<Seed> twoSeeds() {
    return {{"com.armsx2", {F("primary", "Roms/Sony Playstation 2")}},
            {"org.dolphinemu.dolphinemu", {F("primary", "Roms/Nintendo GameCube"), F("primary", "Roms/Nintendo Wii")}}};
}

}  // namespace

TEST(RomSeedSync, SeedsGrantsBacksUpAndIsIdempotent) {
    Disk d;
    d.record = true;   // as on the device: what was offered is remembered
    d.installed = {"com.armsx2", "org.dolphinemu.dolphinemu"};
    const std::string armOrig = prefsWith("    <boolean name=\"setupComplete\" value=\"true\" />\n");
    d.files[kArmsx2File] = armOrig;
    d.files[kDolphinFile] = "[General]\nISOPaths = 0\n";
    std::vector<Report> r = sync(d.env(), twoSeeds());
    ASSERT_EQ(2u, r.size());
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[1].outcome) << r[1].note;
    EXPECT_TRUE(allSettled(r));
    EXPECT_NE(std::string::npos, d.files[kArmsx2File].find("Sony%20Playstation%202"));
    EXPECT_NE(std::string::npos, d.files[kDolphinFile].find("ISOPath1 = " + kWii));
    EXPECT_EQ(armOrig, d.backups["com.armsx2"]);                         // the original, before the edit
    EXPECT_EQ(1u, d.granted.count("com.armsx2|" + kPs2));                // ARMSX2 reads it only through a grant
    EXPECT_EQ(1u, d.granted.count("org.dolphinemu.dolphinemu|" + kGc));  // and so is Dolphin's
    // Again: nothing changes, no grant and no backup are asked for again.
    const std::map<std::string, std::string> before = d.files;
    d.granted.clear();
    d.backups.clear();
    r = sync(d.env(), twoSeeds());
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[1].outcome);
    EXPECT_TRUE(before == d.files);
    EXPECT_TRUE(d.granted.empty());
    EXPECT_TRUE(d.backups.empty());
}

// Settings that came back from the card already list the folders (a fresh install): unchanged, but the
// folders they name are granted to this install, once (review51).
TEST(RomSeedSync, FoldersListedButNeverOfferedAreGrantedAgain) {
    Disk d;
    d.record = true;
    d.installed = {"org.dolphinemu.dolphinemu"};
    d.files[kDolphinFile] = "[General]\nISOPaths = 0\n";
    sync(d.env(), {twoSeeds()[1]});
    const std::string listed = d.files[kDolphinFile];
    Disk fresh;   // the fresh install: the same file, no record, no grants
    fresh.record = true;
    fresh.installed = d.installed;
    fresh.files[kDolphinFile] = listed;
    fresh.refuseGrant = {"org.dolphinemu.dolphinemu"};
    std::vector<Report> r = sync(fresh.env(), {twoSeeds()[1]});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);   // a refused grant is tried again
    EXPECT_FALSE(allSettled(r));
    fresh.refuseGrant.clear();
    r = sync(fresh.env(), {twoSeeds()[1]});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(1u, fresh.granted.count("org.dolphinemu.dolphinemu|" + kGc));
    EXPECT_EQ(1u, fresh.granted.count("org.dolphinemu.dolphinemu|" + kWii));
    EXPECT_EQ(listed, fresh.files[kDolphinFile]);
    fresh.granted.clear();
    r = sync(fresh.env(), {twoSeeds()[1]});   // remembered now: not asked again
    EXPECT_TRUE(fresh.granted.empty());
}

// ARMSX2 keeps its folders as JSON in its prefs, slashes escaped ("content:\/\/..."): found the same.
TEST(RomSeedSync, Armsx2sEscapedFoldersAreGrantedAgain) {
    Disk d;
    d.record = true;
    d.installed = {"com.armsx2"};
    d.files[kArmsx2File] = prefsWith("    <boolean name=\"setupComplete\" value=\"true\" />\n");
    sync(d.env(), {twoSeeds()[0]});
    const std::string listed = d.files[kArmsx2File];
    ASSERT_NE(std::string::npos, listed.find("content:\\/\\/"));   // written the org.json way
    Disk fresh;
    fresh.record = true;
    fresh.installed = d.installed;
    fresh.files[kArmsx2File] = listed;
    std::vector<Report> r = sync(fresh.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(1u, fresh.granted.count("com.armsx2|" + kPs2));
    EXPECT_EQ(listed, fresh.files[kArmsx2File]);
}

TEST(RomSeedSync, AFolderTheUserRemovedIsNotOfferedAgain) {
    Disk d;
    d.record = true;
    d.installed = {"org.dolphinemu.dolphinemu"};
    d.files[kDolphinFile] = "[General]\nISOPaths = 0\n";
    std::vector<Report> r = sync(d.env(), {twoSeeds()[1]});
    ASSERT_EQ(1u, r.size());
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_NE(std::string::npos, d.files[kDolphinFile].find(kWii));
    // The user takes both out in Dolphin; the next run (a reboot, another trigger) puts nothing back.
    d.files[kDolphinFile] = "[General]\nISOPaths = 0\n";
    d.granted.clear();
    r = sync(d.env(), {twoSeeds()[1]});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ("[General]\nISOPaths = 0\n", d.files[kDolphinFile]);
    EXPECT_TRUE(d.granted.empty());
    // A folder added later is still offered.
    std::vector<Seed> more = twoSeeds();
    more[1].folders.push_back(F("primary", "Roms/Nintendo Wii U"));
    r = sync(d.env(), {more[1]});
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_NE(std::string::npos, d.files[kDolphinFile].find("Nintendo%20Wii%20U"));
    EXPECT_EQ(std::string::npos, d.files[kDolphinFile].find(kWii + "\n"));
}

TEST(RomSeedSync, AnEmulatorThatRunsIsLeftAndTriedAgain) {
    Disk d;
    d.installed = {"com.armsx2"};
    d.running = {"com.armsx2"};
    const std::string orig = prefsWith("");
    d.files[kArmsx2File] = orig;
    std::vector<Report> r = sync(d.env(), {twoSeeds()[0]});
    ASSERT_EQ(1u, r.size());
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_FALSE(allSettled(r));
    EXPECT_EQ(orig, d.files[kArmsx2File]);
    EXPECT_TRUE(d.granted.empty());   // nothing given for a file that is not written
    d.running.clear();
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome);
    // Already seeded and running: nothing to wait for.
    d.running = {"com.armsx2"};
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
}

TEST(RomSeedSync, NothingIsWrittenWhenAStepFails) {
    Disk d;
    d.installed = {"com.armsx2"};
    const std::string orig = prefsWith("");
    d.files[kArmsx2File] = orig;
    d.refuseGrant = {"com.armsx2"};
    std::vector<Report> r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(orig, d.files[kArmsx2File]);
    d.refuseGrant.clear();
    d.failBackup = true;   // no copy of the original, no edit
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(orig, d.files[kArmsx2File]);
    d.failBackup = false;
    d.failWrite = true;
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(orig, d.files[kArmsx2File]);
}

TEST(RomSeedSync, NotInstalledNoFileAndBadFiles) {
    Disk d;
    std::vector<Report> r = sync(d.env(), twoSeeds());
    EXPECT_EQ((int)Outcome::kNotInstalled, (int)r[0].outcome);
    EXPECT_TRUE(allSettled(r));
    d.installed = {"com.armsx2", "org.dolphinemu.dolphinemu"};
    r = sync(d.env(), twoSeeds());   // installed, never started: no settings file yet
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_TRUE(d.files.empty());    // a file is never created
    d.files[kArmsx2File] = "<map>\n    <string name=\"romsDirs\">garbage</string>\n</map>\n";
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kSkipped, (int)r[0].outcome);
    EXPECT_NE(std::string(), r[0].note);
    EXPECT_TRUE(allSettled(r));
    EXPECT_EQ("<map>\n    <string name=\"romsDirs\">garbage</string>\n</map>\n", d.files[kArmsx2File]);
    EXPECT_TRUE(d.backups.empty());
    // Too big a file is not edited.
    d.files[kDolphinFile] = std::string(kMaxFileSize + 1, '#');
    r = sync(d.env(), {twoSeeds()[1]});
    EXPECT_EQ((int)Outcome::kSkipped, (int)r[0].outcome);
}

// A platform that names no settings file for an emulator (Linux, until C2: EmulatorPaths'
// romSeedSettingsFile is "" there) edits nothing and creates nothing (CU-W40-C1).
TEST(RomSeedSync, NoFileNamedByThePlatformWritesNothing) {
    Disk d;
    d.installed = {"com.armsx2", "org.dolphinemu.dolphinemu"};
    d.files[kArmsx2File] = prefsWith("");
    Env e = d.env();
    e.fileOf = [](const std::string&) { return std::string(); };
    std::vector<Report> r = sync(e, twoSeeds());
    ASSERT_EQ(2u, r.size());
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ("no settings file yet", r[0].note);
    EXPECT_EQ(prefsWith(""), d.files[kArmsx2File]);
    EXPECT_EQ(1u, d.files.size());
    e.fileOf = nullptr;   // none given at all: the same
    r = sync(e, twoSeeds());
    EXPECT_EQ((int)Outcome::kLater, (int)r[1].outcome);
    EXPECT_TRUE(d.backups.empty());
}

TEST(RomSeedSync, RetroarchUsesPlainPathsAndItsOwnConfig) {
    Disk d;
    d.installed = {kRetroarchPkg};
    std::vector<Seed> seeds = {{kRetroarchPkg, {F("primary", "Roms")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);   // no config found
    d.raCfg = "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);   // not there
    d.files[d.raCfg] = "rgui_browser_directory = \"default\"\n";
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ("rgui_browser_directory = \"/storage/emulated/0/Roms\"\n", d.files[d.raCfg]);
    EXPECT_TRUE(d.granted.empty());   // a path: nothing to give
}

TEST(RomSeedRetroarchFile, TheLaunchConfigAsRootReachesIt) {
    const auto raw = [](const std::string& p) { return "/raw" + p; };
    // The firmware's: the launch config (raLaunchConfigNow) through raRawPath.
    EXPECT_EQ("/raw/storage/emulated/0/RetroArch/retroarch.cfg",
              retroarchSeedFile(true, "/default/retroarch.cfg", "/storage/emulated/0/RetroArch/retroarch.cfg", raw));
    // Linux's: one retroarch.cfg, paths as they are.
    EXPECT_EQ("/storage/.config/retroarch/retroarch.cfg",
              retroarchSeedFile(true, "/storage/.config/retroarch/retroarch.cfg",
                                "/storage/.config/retroarch/retroarch.cfg", nullptr));
    // No launch config: the default one.
    EXPECT_EQ("/raw/default/retroarch.cfg", retroarchSeedFile(true, "/default/retroarch.cfg", "", raw));
    // RetroArch's settings folder is not there: nothing named, so the seed waits.
    EXPECT_EQ("", retroarchSeedFile(false, "/default/retroarch.cfg", "/x/retroarch.cfg", raw));
    EXPECT_EQ("", retroarchSeedFile(true, "", "", raw));
}
