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
    const std::string was = text;
    const Result r = fn(&text, values, &why);
    EXPECT_EQ((int)expect, (int)r) << why;
    if (r != Result::kMerged) EXPECT_EQ(was, text);   // nothing merged: not a byte changed
    if (r == Result::kSkip) EXPECT_FALSE(why.empty());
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
                          "/data/data/com.armsx2/files",
                          // review 52: a space at either end of a name does not survive the grant command's trim
                          "/sdcard/Roms/ gc/x", "/sdcard/Roms/gc /x"})
        EXPECT_FALSE(folderOf(p, &f)) << p;
    EXPECT_TRUE(folderOf("/sdcard/Roms/Game Cube/x", &f));   // a space inside a name is fine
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
    merged(mergeDolphin, "[General]\nISOPaths = 1\n[General]\nISOPath0 = x\n", {kGc}, Result::kSkip);
    merged(mergeDolphin, "[General]\nISOPaths = many\n", {kGc}, Result::kSkip);
    // A number no list has (the next one would not fit): left alone.
    merged(mergeDolphin, "[General]\nISOPaths = 1\nISOPath9999999999999999999 = /a\n", {kGc}, Result::kSkip);
    merged(mergePpsspp, "[PinnedPaths]\nPath9999999999999999999 = /a\n", {"/storage/emulated/0/ROMs/psp"}, Result::kSkip);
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

// romlib52 follow-up (flycastlib52): Flycast's game folder, [config] Dreamcast.ContentPath of emu.cfg, is
// filled only while it is empty or missing; the player's folders (one or several) stay.
TEST(RomSeedFlycast, ContentPathOnlyWhileEmpty) {
    const std::string dc = "/storage/1A2B-3C4D/Roms/Sega Dreamcast";
    const std::string line = "Dreamcast.ContentPath = " + dc + "\n";
    // As Flycast writes it on the Cube: the key there and empty ("key = ", a trailing space).
    std::string out = merged(mergeFlycast, "[config]\nDreamcast.BiosPath = \nDreamcast.ContentPath = \nDreamcast.SavePath = \n[input]\na = 1\n",
                             {dc}, Result::kMerged);
    EXPECT_EQ("[config]\nDreamcast.BiosPath = \n" + line + "Dreamcast.SavePath = \n[input]\na = 1\n", out);
    merged(mergeFlycast, out, {dc}, Result::kUnchanged);   // again: nothing changes
    // No spaces round the "=", a quoted empty value, and a key of another case.
    EXPECT_EQ("[config]\n" + line,
              merged(mergeFlycast, "[config]\nDreamcast.ContentPath=\n", {dc}, Result::kMerged));
    EXPECT_EQ("[config]\n" + line, merged(mergeFlycast, "[config]\nDreamcast.ContentPath = \"\"\n", {dc}, Result::kMerged));
    EXPECT_EQ("[config]\n" + line, merged(mergeFlycast, "[config]\ndreamcast.contentpath = \n", {dc}, Result::kMerged));
    // Several folders are joined with ';'.
    const std::string two = "/storage/emulated/0/Roms/dc";
    EXPECT_EQ("[config]\nDreamcast.ContentPath = " + two + ";" + dc + "\n",
              merged(mergeFlycast, "[config]\nDreamcast.ContentPath = \n", {two, dc}, Result::kMerged));
}

TEST(RomSeedFlycast, ThePlayersFoldersAreNeverTouched) {
    const std::string dc = "/storage/1A2B-3C4D/Roms/Sega Dreamcast";
    for (const char* mine : {"[config]\nDreamcast.ContentPath = /sdcard/Games\n",
                             "[config]\nDreamcast.ContentPath = /sdcard/Games;/sdcard/More\n",
                             "[config]\nDreamcast.ContentPath = \"/sdcard/A;B;C\"\n",
                             "[config]\nDreamcast.ContentPath = /storage/1A2B-3C4D/Roms/Sega Dreamcast\n",   // Nano's own already
                             "[config]\nDreamcast.ContentPath = \n\nDreamcast.ContentPath = /mine\n"})   // the last line counts
        merged(mergeFlycast, mine, {dc}, Result::kUnchanged);
    // Another section's ContentPath-like key is not the setting.
    EXPECT_EQ("[other]\nDreamcast.ContentPath = /x\n[config]\nDreamcast.ContentPath = " + dc + "\n",
              merged(mergeFlycast, "[other]\nDreamcast.ContentPath = /x\n[config]\nDreamcast.ContentPath = \n", {dc}, Result::kMerged));
}

TEST(RomSeedFlycast, KeyOrSectionMissingAndLineEnds) {
    const std::string dc = "/storage/emulated/0/Roms/Sega Dreamcast";
    const std::string line = "Dreamcast.ContentPath = " + dc;
    // Key missing: added at the end of [config], before the next section; comments and blank lines after the
    // last setting stay after it.
    EXPECT_EQ("[config]\nrend.Resolution = 480\n" + line + "\n\n[input]\nx = 1\n",
              merged(mergeFlycast, "[config]\nrend.Resolution = 480\n\n[input]\nx = 1\n", {dc}, Result::kMerged));
    EXPECT_EQ("[config]\n" + line + "\n[input]\nx = 1\n",
              merged(mergeFlycast, "[config]\n[input]\nx = 1\n", {dc}, Result::kMerged));
    EXPECT_EQ("[config]\na = 1\n" + line + "\n", merged(mergeFlycast, "[config]\na = 1", {dc}, Result::kMerged));   // no final newline
    EXPECT_EQ("[config]\na = 1\n" + line + "\n", merged(mergeFlycast, "[config]\na = 1\n", {dc}, Result::kMerged));
    // No [config] section (or an empty file): one is added at the end, the rest as it was.
    EXPECT_EQ("[input]\nx = 1\n[config]\n" + line + "\n", merged(mergeFlycast, "[input]\nx = 1\n", {dc}, Result::kMerged));
    EXPECT_EQ("[config]\n" + line + "\n", merged(mergeFlycast, "", {dc}, Result::kMerged));
    // CRLF: every new line ends as the file's do.
    EXPECT_EQ("[config]\r\nDreamcast.ContentPath = " + dc + "\r\nb = 2\r\n",
              merged(mergeFlycast, "[config]\r\nDreamcast.ContentPath = \r\nb = 2\r\n", {dc}, Result::kMerged));
    EXPECT_EQ("[config]\r\na = 1\r\n" + line + "\r\n", merged(mergeFlycast, "[config]\r\na = 1\r\n", {dc}, Result::kMerged));
    // A section header in any case and with spaces round it.
    merged(mergeFlycast, "  [CONFIG]  \nDreamcast.ContentPath = /mine\n", {dc}, Result::kUnchanged);
    // Two [config] sections: left alone, with a reason.
    std::string why, t = "[config]\na = 1\n[config]\nb = 2\n";
    EXPECT_EQ((int)Result::kSkip, (int)mergeFlycast(&t, {dc}, &why));
    EXPECT_FALSE(why.empty());
    EXPECT_EQ("[config]\na = 1\n[config]\nb = 2\n", t);
    // A folder that cannot be listed (';' splits the list, a quote starts a quoted one) is not offered.
    merged(mergeFlycast, "[config]\nDreamcast.ContentPath = \n", {"/sdcard/a;b"}, Result::kUnchanged);
    merged(mergeFlycast, "[config]\nDreamcast.ContentPath = \n", {"/sdcard/a\"b"}, Result::kUnchanged);
    merged(mergeFlycast, "[config]\nDreamcast.ContentPath = \n", {}, Result::kUnchanged);
    EXPECT_EQ("[config]\nDreamcast.ContentPath = " + dc + "\n",
              merged(mergeFlycast, "[config]\nDreamcast.ContentPath = \n", {"/sdcard/a;b", dc}, Result::kMerged));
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
    merged(mergeAzahar, "<map>\n<string name=\"game_path\">x\n</map>", {kGc}, Result::kSkip);
}

TEST(RomSeedSets, WatermelonAndSeedless) {
    const std::string mine = "content://user/tree/x";
    const std::string text = prefsWith("    <set name=\"rom_search_dirs\">\n        <string>" + mine + "</string>\n    </set>\n");
    std::string out = merged(mergeWatermelon, text, {kPs2}, Result::kMerged);
    EXPECT_EQ(prefsWith("    <set name=\"rom_search_dirs\">\n        <string>" + mine + "</string>\n        <string>" + kPs2
                        + "</string>\n    </set>\n"),
              out);
    merged(mergeWatermelon, out, {kPs2}, Result::kUnchanged);
    // romseed53-7: SeedlessDS's key is read from its source (RomLibrary.kt): a file without the set gets one, as
    // WatermelonDS's (upstream's key) does; one with an empty set gets the folders.
    {
        const std::string nothing = prefsWith("    <int name=\"a\" value=\"1\" />\n");
        out = merged(mergeSeedless, nothing, {kPs2}, Result::kMerged);
        EXPECT_EQ(prefsWith("    <int name=\"a\" value=\"1\" />\n    <set name=\"folders\">\n        <string>" + kPs2
                            + "</string>\n    </set>\n"),
                  out);
        out = merged(mergeWatermelon, nothing, {kPs2}, Result::kMerged);
        EXPECT_NE(std::string::npos, out.find("    <set name=\"rom_search_dirs\">\n        <string>" + kPs2 + "</string>\n    </set>\n</map>"));
        out = merged(mergeSeedless, prefsWith("    <set name=\"folders\" />\n"), {kPs2}, Result::kMerged);
        EXPECT_NE(std::string::npos, out.find("<set name=\"folders\">\n        <string>" + kPs2 + "</string>\n    </set>"));
    }
    out = merged(mergeWatermelon, prefsWith("    <set name=\"rom_search_dirs\" />\n"), {kPs2}, Result::kMerged);
    EXPECT_NE(std::string::npos, out.find("<set name=\"rom_search_dirs\">\n        <string>" + kPs2 + "</string>\n    </set>"));
    // A set of something else is left alone.
    merged(mergeWatermelon, prefsWith("    <set name=\"rom_search_dirs\">\n        <int value=\"1\" />\n    </set>\n"), {kPs2},
           Result::kSkip);
    merged(mergeSeedless, "not settings", {kPs2}, Result::kSkip);
}

// romlib52: a fresh install has no folder for the system yet: the emulator's first one is made and seeded.
TEST(RomSeedPlan, MakesTheSystemsFolderOnAFreshInstall) {
    std::vector<std::string> made;
    std::set<std::string> there;
    auto exists = [&](const std::string& p) { return there.count(p) > 0; };
    auto make = [&](const std::string& p) {
        made.push_back(p);
        there.insert(p);
        return true;
    };
    auto mounted = [](const std::string& v) { return v == "primary"; };
    SystemFolders ps2{"ps2", "com.armsx2", {"/storage/emulated/0/ROMs/ps2"}, "/storage/emulated/0/ROMs/ps2"};
    std::vector<Seed> seeds = plan("", {ps2}, mounted, exists, make);
    ASSERT_EQ(1u, seeds.size());
    ASSERT_EQ(1u, seeds[0].folders.size());
    EXPECT_EQ("ROMs/ps2", seeds[0].folders[0].rel);
    ASSERT_EQ(1u, made.size());
    // It is there now: nothing is made again.
    seeds = plan("", {ps2}, mounted, exists, make);
    EXPECT_EQ(1u, made.size());
    EXPECT_EQ(1u, seeds.size());
    // A folder of the system that is there already (another spelling of the place) stops it.
    made.clear();
    there = {"/storage/emulated/0/Games/ps2"};
    SystemFolders other{"ps2", "com.armsx2", {"/storage/emulated/0/Games/ps2"}, "/storage/emulated/0/ROMs/ps2"};
    seeds = plan("", {other}, mounted, exists, make);
    EXPECT_TRUE(made.empty());
    ASSERT_EQ(1u, seeds.size());
    EXPECT_EQ("Games/ps2", seeds[0].folders[0].rel);
    // No makeDir (RetroArch's cores, a chosen folder), no make function, a card that is out, a make that
    // fails: nothing made, nothing seeded.
    there.clear();
    EXPECT_TRUE(plan("", {SystemFolders{"ps2", "com.armsx2", {}, ""}}, mounted, exists, make).empty());
    EXPECT_TRUE(plan("", {ps2}, mounted, exists).empty());
    EXPECT_TRUE(plan("", {SystemFolders{"ps2", "com.armsx2", {}, "/storage/1A2B-3C4D/ROMs/ps2"}}, mounted, exists, make).empty());
    EXPECT_TRUE(plan("", {ps2}, mounted, exists, [](const std::string&) { return false; }).empty());
    EXPECT_TRUE(made.empty());
}

TEST(RomSeedFolders, VolumeOfAPath) {
    EXPECT_EQ("primary", volumeOf("/storage/emulated/0/ROMs"));
    EXPECT_EQ("primary", volumeOf("/sdcard"));
    EXPECT_EQ("primary", volumeOf("/storage/emulated/0/ES-DE/../ROMs"));
    // Each name of internal storage, at itself and below it (one list, StorageNames.h).
    EXPECT_EQ("primary", volumeOf("/data/media/0"));
    EXPECT_EQ("primary", volumeOf("/data/media/0/ROMs"));
    EXPECT_EQ("primary", volumeOf("/storage/emulated/0"));
    EXPECT_EQ("primary", volumeOf("/storage/self/primary"));
    EXPECT_EQ("primary", volumeOf("/storage/self/primary/ROMs"));
    EXPECT_EQ("", volumeOf("/sdcard2/ROMs"));
    EXPECT_EQ("1A2B-3C4D", volumeOf("/storage/1A2B-3C4D/ROMs"));
    EXPECT_EQ("1A2B-3C4D", volumeOf("/mnt/media_rw/1A2B-3C4D"));
    EXPECT_EQ("", volumeOf("/storage/emulated"));
    EXPECT_EQ("", volumeOf("/storage/emulated/10/ROMs"));
    EXPECT_EQ("", volumeOf("content://com.android.externalstorage.documents/tree/primary%3AROMs"));
    EXPECT_EQ("", volumeOf("/data/data/com.armsx2"));
    EXPECT_EQ("", volumeOf(""));
}

// review52 round 2: the folder made on a fresh install goes only where ES-DE keeps the ROMs, while that
// volume is mounted, and never again once made or offered.
TEST(RomSeedPlan, MakesTheFolderOnlyWhereTheRomsAreKept) {
    std::set<std::string> cardsIn;
    auto mounted = [&](const std::string& v) { return v == "primary" || cardsIn.count(v) > 0; };
    const std::set<std::string> none;
    // A fresh install: no ROM folder found, ES-DE set to internal storage (or no ES-DE at all).
    EXPECT_EQ("/storage/emulated/0/ROMs/ps2", makeDirFor("", "/storage/emulated/0/ROMs", "ps2", mounted, none));
    EXPECT_EQ("/storage/emulated/0/ROMs/ps2", makeDirFor("/storage/emulated/0/ROMs", "/storage/emulated/0/ROMs", "ps2", mounted, none));
    // The ROMs are on a card that is out (or not mounted yet at boot): nothing on internal storage in their
    // place, whether no ROM folder was found or ES-DE found one in its place on internal storage.
    EXPECT_EQ("", makeDirFor("", "/storage/1A2B-3C4D/ROMs", "ps2", mounted, none));
    EXPECT_EQ("", makeDirFor("/storage/emulated/0/ROMs", "/storage/1A2B-3C4D/ROMs", "ps2", mounted, none));
    // The card is in: its folder is made, on the card.
    cardsIn.insert("1A2B-3C4D");
    EXPECT_EQ("/storage/1A2B-3C4D/ROMs/ps2", makeDirFor("/storage/1A2B-3C4D/ROMs", "/storage/1A2B-3C4D/ROMs", "ps2", mounted, none));
    // A card that holds the ROMs but has no ROM folder yet: none is made on internal storage either.
    EXPECT_EQ("", makeDirFor("", "/storage/1A2B-3C4D/ROMs", "ps2", mounted, none));
    // ES-DE's folder on a card that is out: its ROMs beside it are on that card.
    EXPECT_EQ("", makeDirFor("", "/storage/5E6F-7A8B/ROMs", "ps2", mounted, none));
    // A place that is not a volume (a content URI): nothing.
    EXPECT_EQ("", makeDirFor("", "content://x/tree/primary%3AROMs", "ps2", mounted, none));
    // Made before (or offered) and deleted by the user since: not made again, in any spelling.
    Folder f;
    ASSERT_TRUE(folderOf("/storage/emulated/0/ROMs/wii", &f));
    const std::set<std::string> done = {sameFolderKey(folderUri(f))};
    EXPECT_EQ("", makeDirFor("", "/storage/emulated/0/ROMs", "wii", mounted, done));
    EXPECT_EQ("", makeDirFor("/sdcard/ROMs", "/storage/emulated/0/ROMs", "WII", mounted, done));
    EXPECT_EQ("/storage/emulated/0/ROMs/gc", makeDirFor("", "/storage/emulated/0/ROMs", "gc", mounted, done));
}

// review52 round 3: with no ES-DE (or ES-DE set to internal storage) the configured root is internal, so a
// library Nano offered from a card gets no internal folder made in its place while the card is out or
// mounts late: a done key on any volume, under any of the system's folder names, stops the make.
TEST(RomSeedPlan, MakesNoInternalFolderForALibraryOfferedElsewhere) {
    auto mounted = [](const std::string& v) { return v == "primary"; };   // the card is out
    // ARMSX2 was given the card's ps2 folder before.
    const std::set<std::string> ps2OnCard = {"1a2b-3c4d:roms/ps2"};
    EXPECT_EQ("", makeDirFor("", "/storage/emulated/0/ROMs", "ps2", mounted, ps2OnCard, {"ps2", "playstation2"}));
    // Dolphin was given the card's gamecube folder: gc is the same system under another name.
    const std::set<std::string> gamecubeOnCard = {"1a2b-3c4d:roms/gamecube"};
    EXPECT_EQ("", makeDirFor("", "/storage/emulated/0/ROMs", "gc", mounted, gamecubeOnCard, {"gc", "gamecube", "ngc"}));
    // Another system of the same emulator still gets its folder: Dolphin's wii after a gc folder was offered.
    const std::set<std::string> gcOnCard = {"1a2b-3c4d:roms/gc"};
    EXPECT_EQ("/storage/emulated/0/ROMs/wii", makeDirFor("", "/storage/emulated/0/ROMs", "wii", mounted, gcOnCard, {"wii"}));
    // Nothing offered for the system anywhere: made, as before.
    EXPECT_EQ("/storage/emulated/0/ROMs/ps2", makeDirFor("", "/storage/emulated/0/ROMs", "ps2", mounted, gcOnCard,
                                                         {"ps2", "playstation2"}));
    // A volume's root or another folder name is not the system's folder.
    const std::set<std::string> other = {"1a2b-3c4d:", "primary:games/ps2x"};
    EXPECT_EQ("/storage/emulated/0/ROMs/ps2", makeDirFor("", "/storage/emulated/0/ROMs", "ps2", mounted, other,
                                                         {"ps2", "playstation2"}));
}

namespace {

void pbField(std::string* out, char tag, const std::string& body) {
    out->push_back(tag);
    ASSERT_LT(body.size(), 16384u);
    if (body.size() >= 128) out->push_back((char)(0x80 | (body.size() & 0x7f)));
    out->push_back((char)(body.size() >= 128 ? body.size() >> 7 : body.size()));
    out->append(body);
}

// A DataStore entry: key, then a string (field 5), a bool (field 1) or a string set (field 6).
std::string pbEntry(const std::string& key, char kind, const std::vector<std::string>& v = {}) {
    std::string value, entry, file;
    if (kind == 'b') value = std::string("\x08\x01", 2);
    else if (kind == 's') pbField(&value, 0x2a, v[0]);
    else {
        std::string set;
        for (const auto& x : v) pbField(&set, 0x0a, x);
        pbField(&value, 0x32, set);
    }
    pbField(&entry, 0x0a, key);
    pbField(&entry, 0x12, value);
    pbField(&file, 0x0a, entry);
    return file;
}

const std::string kN64 = std::string(kTree) + "primary%3AROMs%2Fn64";
const std::string kN64dd = std::string(kTree) + "primary%3AROMs%2Fn64dd";

}  // namespace

TEST(RomSeedJoey64, AddsToTheSetAndKeepsEveryOtherSetting) {
    const std::string before = pbEntry("import_asked", 'b') + pbEntry("data_folder", 's', {"content://x/tree/1A2B-3C4D%3Ajoey"});
    const std::string after = pbEntry("setup_done", 'b');
    // Listed already: unchanged, and in another spelling of the same folder too.
    std::string text = before + pbEntry("rom_folders", 'S', {kN64}) + after;
    EXPECT_EQ(text, merged(mergeJoey64, text, {kN64}, Result::kUnchanged));
    merged(mergeJoey64, text, {std::string(kTree) + "primary:ROMs/n64"}, Result::kUnchanged);
    // The folder the user picked stays, in its place; the new one follows; the neighbours are the same bytes.
    text = before + pbEntry("rom_folders", 'S', {"content://x/tree/primary%3AGames"}) + after;
    const std::string got = merged(mergeJoey64, text, {kN64, kN64dd}, Result::kMerged);
    EXPECT_EQ(before + pbEntry("rom_folders", 'S', {"content://x/tree/primary%3AGames", kN64, kN64dd}) + after, got);
    // Again: nothing more.
    merged(mergeJoey64, got, {kN64, kN64dd}, Result::kUnchanged);
    // A file with no rom_folders gets the setting; an empty file is an empty map.
    EXPECT_EQ(before + pbEntry("rom_folders", 'S', {kN64}), merged(mergeJoey64, before, {kN64}, Result::kMerged));
    EXPECT_EQ(pbEntry("rom_folders", 'S', {kN64}), merged(mergeJoey64, "", {kN64}, Result::kMerged));
}

TEST(RomSeedJoey64, FilesItDoesNotUnderstandAreLeftAlone) {
    const std::string good = pbEntry("rom_folders", 'S', {kN64});
    for (const std::string& bad :
         {std::string("<map></map>"), good.substr(0, good.size() - 3),            // text, cut short
          pbEntry("rom_folders", 's', {"a string, not a set"}),                    // another kind of value
          good + good,                                                             // twice
          std::string("\x10\x01", 2) + good}) {                                  // a field a map has none of
        std::string text = bad, why;
        EXPECT_EQ((int)Result::kSkip, (int)mergeJoey64(&text, {kN64dd}, &why));
        EXPECT_EQ(bad, text);
        EXPECT_FALSE(why.empty());
    }
}

TEST(RomSeedWriters, TheTable) {
    std::set<std::string> pkgs;
    for (const auto& w : writers()) {
        EXPECT_TRUE(pkgs.insert(w.pkg).second) << w.pkg;
        EXPECT_EQ(!w.library, w.merge != nullptr) << w.pkg;   // a library writer has no folder setting to merge
        EXPECT_TRUE(hasWriter(w.pkg));
    }
    EXPECT_EQ((std::set<std::string>{"com.armsx2", "org.dolphinemu.dolphinemu", kRetroarchPkg, "org.azahar_emu.azahar",
                                     "me.magnum.melondualds", kSeedlessPkg, "com.joeysretro.joey64", kFlycastPkg, kPpssppPkg,
                                     kM64Pkg, kYaba2Pkg}),
              pkgs);
    EXPECT_FALSE(hasWriter("com.rfandango.haku_x"));   // Nano's own follower keeps hakuX's
    // The ones that read only through a grant, and RetroArch's plain path.
    for (const auto& w : writers()) {
        const std::string p = w.pkg;
        EXPECT_EQ(p == "com.armsx2" || p == "org.dolphinemu.dolphinemu" || p == "org.azahar_emu.azahar" || p == "me.magnum.melondualds" || p == "com.seedlessds.app" || p == "com.joeysretro.joey64" || p == kM64Pkg,
                  w.needsGrant) << p;
        EXPECT_EQ(p != kRetroarchPkg && p != kFlycastPkg && p != kPpssppPkg && p != kYaba2Pkg, w.uri) << p;   // those take plain paths
        // On shared storage or a card (edited in place), not in the app's own folder.
        EXPECT_EQ(p == "org.dolphinemu.dolphinemu" || p == kRetroarchPkg || p == kFlycastPkg || p == kPpssppPkg, w.shared) << p;
        // Flycast/PPSSPP files are found by the device (Env::fileOf), not named in the table.
        EXPECT_EQ(p == kPpssppPkg, w.mergeAt != nullptr) << p;   // PPSSPP's memory stick is its ini file's
        // One value, set only while empty (romseed53 review): only what the file then names counts as offered.
        EXPECT_EQ(p == kRetroarchPkg || p == "org.azahar_emu.azahar" || p == kFlycastPkg, w.single) << p;
        // romseed53-3: M64Plus FZ alone has its library written (no folder setting).
        EXPECT_EQ(p == kM64Pkg, w.library) << p;
        // romseed53-7: SeedlessDS's and YabaSanshiro 2's files are made when missing; only YabaSanshiro 2 has a
        // version note (at its build's versionCode).
        EXPECT_EQ(p == kSeedlessPkg || p == kYaba2Pkg, w.create) << p;
        EXPECT_EQ(p == kYaba2Pkg, w.versionNote) << p;   // its path is the platform's (Env::versionNoteOf)
        if (w.versionNote) EXPECT_EQ(372, w.versionCode);
    }
    EXPECT_TRUE(hasWriter(kM64Pkg));
    EXPECT_TRUE(hasWriter(kYaba2Pkg));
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
    if (pkg == "com.joeysretro.joey64")
        return "/data/data/com.joeysretro.joey64/files/datastore/launcher_settings.preferences_pb";
    if (pkg == kM64Pkg) return "/data/data/org.mupen64plusae.v3.fzurita/files/romInfoCache.cfg";
    if (pkg == kYaba2Pkg)
        return "/data/data/org.devmiyax.yabasanshioro2/shared_prefs/org.devmiyax.yabasanshioro2_preferences.xml";
    return std::string();
}

struct Disk {
    std::map<std::string, std::string> files;
    std::set<std::string> installed, running;
    std::set<std::string> granted;   // "pkg|uri"
    std::set<std::string> refuseGrant;   // a package, or "pkg|uri" for one folder
    std::set<std::string> sharedPaths, ownPaths;          // read or written as shared files, as an app's own
    std::map<std::string, std::string> backups;   // pkg -> text kept first
    bool failWrite = false, failBackup = false;
    bool failRecord = false;                              // Nano's record cannot be written (a full /data)
    bool record = false;                                  // Nano keeps its record of what it offered
    std::map<std::string, std::set<std::string>> offeredKeys;
    std::string raCfg;
    std::vector<std::string> moreFiles;                   // Env::moreFilesOf (RetroArch's launch config)
    bool grantState = false;   // Env::grantedOf from `granted` (the device reads urigrants.xml): what is held now
    // romseed53-7: Env::absent (a file not in `files` and not in `unreadable`); off = no Env::absent at all.
    bool knowsAbsent = true;
    std::set<std::string> unreadable;   // there, but cannot be read (not absent)
    std::set<std::string> failWriteAt;  // writes of these paths fail
    std::vector<std::string> writes;    // the paths written, in order

    Env env() {
        Env e;
        e.installed = [this](const std::string& p) { return installed.count(p) > 0; };
        e.running = [this](const std::string& p) { return running.count(p) > 0; };
        e.read = [this](const std::string& path, bool shared, std::string* out) {
            (shared ? sharedPaths : ownPaths).insert(path);
            if (unreadable.count(path)) return false;
            auto it = files.find(path);
            if (it == files.end()) return false;
            *out = it->second;
            return true;
        };
        e.write = [this](const std::string& path, bool shared, const std::string& original, const std::string& updated) {
            (shared ? sharedPaths : ownPaths).insert(path);
            if (failWrite || failWriteAt.count(path) || unreadable.count(path)) return false;
            const auto it = files.find(path);   // "" = made, or an empty file replaced
            if (it == files.end() ? !original.empty() : it->second != original) return false;
            files[path] = updated;
            writes.push_back(path);
            return true;
        };
        if (knowsAbsent)
            e.absent = [this](const std::string& path, bool) { return !files.count(path) && !unreadable.count(path); };
        e.backup = [this](const std::string& pkg, const std::string&, const std::string& text) {
            if (failBackup) return false;
            if (!backups.count(pkg)) backups[pkg] = text;
            return true;
        };
        e.grant = [this](const std::string& pkg, const Folder& f) {
            if (refuseGrant.count(pkg) || refuseGrant.count(pkg + "|" + folderUri(f))) return false;
            granted.insert(pkg + "|" + folderUri(f));
            return true;
        };
        e.fileOf = [this](const std::string& pkg) {
            // RetroArch's launch config, and the files the device finds (Flycast's emu.cfg,
            // PPSSPP's ppsspp.ini): the fixture's one settings file.
            return pkg == kRetroarchPkg || pkg == kFlycastPkg || pkg == kPpssppPkg ? raCfg
                                                                                   : androidSettingsFile(pkg);
        };
        if (!moreFiles.empty()) e.moreFilesOf = [this](const std::string&) { return moreFiles; };
        e.versionNoteOf = [](const std::string& pkg) {
            return pkg == kYaba2Pkg
                       ? std::string("/data/data/org.devmiyax.yabasanshioro2/shared_prefs/app_metadata.xml")
                       : std::string();
        };
        if (grantState)
            e.grantedOf = [this](const std::string& pkg) {
                std::set<std::string> keys;
                for (const auto& g : granted)
                    if (g.compare(0, pkg.size() + 1, pkg + "|") == 0) keys.insert(sameFolderKey(g.substr(pkg.size() + 1)));
                return keys;
            };
        if (record) {
            e.offered = [this](const std::string& p) { return offeredKeys[p]; };
            e.noteOffered = [this](const std::string& p, const std::vector<std::string>& k) {
                if (failRecord) return false;
                offeredKeys[p].insert(k.begin(), k.end());
                return true;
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
    EXPECT_EQ((std::set<std::string>{kDolphinFile}), d.sharedPaths);     // on shared storage; ARMSX2's is its own
    EXPECT_EQ((std::set<std::string>{kArmsx2File}), d.ownPaths);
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

// romlib52: Joey64's folder list, a binary file, is seeded and granted like the others.
TEST(RomSeedSync, Joey64GetsItsNewFolderAndTheGrant) {
    Disk d;
    d.record = true;
    d.installed = {"com.joeysretro.joey64"};
    const char file[] = "/data/data/com.joeysretro.joey64/files/datastore/launcher_settings.preferences_pb";
    const std::vector<Seed> seeds = {{"com.joeysretro.joey64", {F("primary", "ROMs/n64"), F("primary", "ROMs/n64dd")}}};
    // Not started yet: nothing is created, and it is tried again.
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_FALSE(allSettled(r));
    EXPECT_TRUE(d.files.count(file) == 0);
    d.files[file] = pbEntry("rom_folders", 'S', {kN64}) + pbEntry("import_asked", 'b');
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(pbEntry("rom_folders", 'S', {kN64, kN64dd}) + pbEntry("import_asked", 'b'), d.files[file]);
    EXPECT_EQ(1u, d.granted.count("com.joeysretro.joey64|" + kN64dd));
    EXPECT_EQ(1u, d.backups.count("com.joeysretro.joey64"));
}

// A settings file that is there and empty (a DataStore with nothing set) is seeded as any other.
TEST(RomSeedSync, Joey64sEmptyFileIsSeeded) {
    Disk d;
    d.record = true;
    d.installed = {"com.joeysretro.joey64"};
    const std::string file = androidSettingsFile("com.joeysretro.joey64");
    d.files[file] = "";
    const std::vector<Report> r = sync(d.env(), {{"com.joeysretro.joey64", {F("primary", "ROMs/n64")}}});
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(pbEntry("rom_folders", 'S', {kN64}), d.files[file]);
}

// CU-JOEY64-LINUX-5: Joey64's Linux build reads the same rom_folders as Android's, holding plain paths. The
// platform says so (Env::plainFolders, the EmulatorPaths seam's romSeedPlainFolders): no grant, absolute paths,
// every other setting kept byte for byte, and the file is never made by Nano (its first-run seed makes it).
TEST(RomSeedSync, Joey64OnLinuxGetsPlainFolders) {
    Disk d;
    d.record = true;
    d.installed = {"com.joeysretro.joey64"};
    const std::string file = "/storage/.local/share/joey64/files/datastore/launcher_settings.preferences_pb";
    Env e = d.env();
    e.fileOf = [&file](const std::string& pkg) { return pkg == "com.joeysretro.joey64" ? file : std::string(); };
    e.plainFolders = [](const std::string& pkg) { return pkg == "com.joeysretro.joey64"; };
    const std::vector<Seed> seeds = {{"com.joeysretro.joey64", {F("ABCD-1234", "ROMs/n64"), F("E0F1-5678", "ROMs/n64")}}};
    const std::string card = folderPath(F("ABCD-1234", "ROMs/n64")), usb = folderPath(F("E0F1-5678", "ROMs/n64"));
    ASSERT_EQ('/', card[0]);
    // No DataStore yet (Joey64 never started, its seed not run): nothing made, tried again.
    std::vector<Report> r = sync(e, seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(0u, d.files.count(file));
    // The seed's DataStore with its first folder.
    d.files[file] = pbEntry("rom_folders", 'S', {card}) + pbEntry("import_asked", 'b');
    r = sync(e, seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(pbEntry("rom_folders", 'S', {card, usb}) + pbEntry("import_asked", 'b'), d.files[file]);
    EXPECT_TRUE(d.granted.empty());   // the platform's own files: nothing to grant
    r = sync(e, seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome) << r[0].note;
    // The firmware (no plainFolders): the same seeds go in as tree URIs, with grants.
    Disk a;
    a.installed = {"com.joeysretro.joey64"};
    const std::string afile = "/data/data/com.joeysretro.joey64/files/datastore/launcher_settings.preferences_pb";
    a.files[afile] = pbEntry("import_asked", 'b');
    r = sync(a.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(std::string::npos, a.files[afile].find(card));
    EXPECT_NE(std::string::npos, a.files[afile].find("content://"));
    EXPECT_EQ(2u, a.granted.size());
}

TEST(RomSeedJoey64, PlainPathsAreMergedAsTreeUrisAre) {
    const std::string asked = pbEntry("import_asked", 'b');
    const std::string one = pbEntry("rom_folders", 'S', {"/storage/A/ROMs/n64"});
    EXPECT_EQ(asked + one, merged(mergeJoey64, asked, {"/storage/A/ROMs/n64"}, Result::kMerged));
    EXPECT_EQ(one + asked, merged(mergeJoey64, one + asked, {"/storage/A/ROMs/n64/"}, Result::kUnchanged));
    EXPECT_EQ(pbEntry("rom_folders", 'S', {"/storage/A/ROMs/n64", "/storage/B/ROMs/n64"}) + asked,
              merged(mergeJoey64, one + asked, {"/storage/B/ROMs/n64"}, Result::kMerged));
    std::string twice = one + pbEntry("rom_folders", 'S', {"/x"}), why;
    EXPECT_EQ((int)Result::kSkip, (int)mergeJoey64(&twice, {"/y"}, &why));
    EXPECT_EQ("rom_folders is there twice", why);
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
    EXPECT_TRUE(d.backups.empty());
    d.failBackup = false;
    d.failWrite = true;
    d.record = true;
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(orig, d.files[kArmsx2File]);
    EXPECT_TRUE(d.offeredKeys["com.armsx2"].empty());   // not offered yet: tried again, and seeded then
    d.failWrite = false;
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(orig, d.backups["com.armsx2"]);
    EXPECT_EQ(1u, d.offeredKeys["com.armsx2"].size());
}

// The second folder of two refused: the file waits whole, and both are listed once it is given.
TEST(RomSeedSync, OneFolderRefusedHoldsTheFileBack) {
    Disk d;
    d.record = true;
    d.installed = {"org.dolphinemu.dolphinemu"};
    d.files[kDolphinFile] = "[General]\nISOPaths = 0\n";
    d.refuseGrant = {"org.dolphinemu.dolphinemu|" + kWii};
    std::vector<Report> r = sync(d.env(), {twoSeeds()[1]});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ("[General]\nISOPaths = 0\n", d.files[kDolphinFile]);
    EXPECT_TRUE(d.offeredKeys["org.dolphinemu.dolphinemu"].empty());
    d.refuseGrant.clear();
    r = sync(d.env(), {twoSeeds()[1]});
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ("[General]\nISOPaths = 2\nISOPath0 = " + kGc + "\nISOPath1 = " + kWii + "\n", d.files[kDolphinFile]);
}

// An NTFS drive's name is sixteen hex digits: its folder is given and listed as a card's is.
TEST(RomSeedSync, AnNtfsDrivesFolderIsGivenAndListed) {
    const Folder ntfs = F("0123456789ABCDEF", "ROMs/gc");
    const std::string uri = std::string(kTree) + "0123456789ABCDEF%3AROMs%2Fgc";
    Disk d;
    d.record = true;
    d.installed = {"org.dolphinemu.dolphinemu"};
    d.files[kDolphinFile] = "[General]\nISOPaths = 0\n";
    std::vector<Report> r = sync(d.env(), {{"org.dolphinemu.dolphinemu", {F("primary", "Roms/Nintendo GameCube"), ntfs}}});
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(1u, d.granted.count("org.dolphinemu.dolphinemu|" + uri));
    EXPECT_EQ("[General]\nISOPaths = 2\nISOPath0 = " + kGc + "\nISOPath1 = " + uri + "\n", d.files[kDolphinFile]);
}

// A volume name in a form Android does not take is refused every time: the other folders are not held up by it.
TEST(RomSeedSync, AFolderNeverGivenDoesNotHoldUpTheOthers) {
    const Folder odd = F("0123456789ABCDE", "ROMs/gc");
    Disk d;
    d.record = true;
    d.installed = {"org.dolphinemu.dolphinemu"};
    d.files[kDolphinFile] = "[General]\nISOPaths = 0\n";
    d.refuseGrant = {"org.dolphinemu.dolphinemu|" + folderUri(odd)};
    std::vector<Report> r = sync(d.env(), {{"org.dolphinemu.dolphinemu", {F("primary", "Roms/Nintendo GameCube"), odd}}});
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ("[General]\nISOPaths = 1\nISOPath0 = " + kGc + "\n", d.files[kDolphinFile]);
    EXPECT_EQ(1u, d.offeredKeys["org.dolphinemu.dolphinemu"].size());
    r = sync(d.env(), {{"org.dolphinemu.dolphinemu", {odd}}});
    EXPECT_TRUE(allSettled(r));
}

// A folder the user picked is listed in their spelling (another case): it is given again all the same.
TEST(RomSeedSync, AListedFolderInAnotherSpellingIsGrantedAgain) {
    Disk d;
    d.record = true;
    d.installed = {"org.dolphinemu.dolphinemu"};
    const std::string ini = "[General]\nISOPaths = 1\nISOPath0 = " + std::string(kTree) + "primary%3Aroms%2Fnintendo%20gamecube\n";
    d.files[kDolphinFile] = ini;
    const std::vector<Seed> seeds = {{"org.dolphinemu.dolphinemu", {F("primary", "Roms/Nintendo GameCube")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(ini, d.files[kDolphinFile]);
    EXPECT_EQ(1u, d.granted.count("org.dolphinemu.dolphinemu|" + kGc));
    // Offered before, and its grants gone since (its data cleared).
    d.grantState = true;
    d.granted.clear();
    r = sync(d.env(), seeds);
    EXPECT_EQ(1u, d.granted.count("org.dolphinemu.dolphinemu|" + kGc));
}

TEST(RomSeedSync, NotInstalledNoFileAndBadFiles) {
    Disk d;
    std::vector<Report> r = sync(d.env(), twoSeeds());
    EXPECT_EQ((int)Outcome::kNotInstalled, (int)r[0].outcome);
    EXPECT_TRUE(allSettled(r));
    d.installed = {"com.armsx2", "org.dolphinemu.dolphinemu"};
    r = sync(d.env(), twoSeeds());   // installed, never started: no settings file yet
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_TRUE(d.files.empty());    // a file is never created (ARMSX2, Dolphin: not Writer::create)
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

TEST(RomSeedSync, FlycastGetsItsContentPathFromItsOwnEmuCfg) {
    Disk d;
    d.record = true;
    d.installed = {kFlycastPkg};
    const std::string card = "1A2B-3C4D";
    std::vector<Seed> seeds = {{kFlycastPkg, {F("primary", "Roms/Sega Dreamcast"), F(card, "Roms/Sega Dreamcast")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);   // its home folder is not known
    EXPECT_FALSE(allSettled(r));
    d.raCfg = "/mnt/media_rw/" + card + "/emulator_config/flycast/emu.cfg";
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);   // never opened: no emu.cfg, and none is made
    EXPECT_EQ("no settings file yet", r[0].note);
    EXPECT_TRUE(d.files.empty());
    const std::string orig = "[config]\nDreamcast.BoxartPath = \nDreamcast.ContentPath = \n";
    d.files[d.raCfg] = orig;
    d.running = {kFlycastPkg};   // it writes its settings back when it closes: not while it runs
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(orig, d.files[d.raCfg]);
    d.running.clear();
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    // Internal storage first, the card after; plain paths, nothing to grant.
    EXPECT_EQ("[config]\nDreamcast.BoxartPath = \nDreamcast.ContentPath = /storage/emulated/0/Roms/Sega Dreamcast;/storage/" + card
                  + "/Roms/Sega Dreamcast\n",
              d.files[d.raCfg]);
    EXPECT_TRUE(d.granted.empty());
    EXPECT_EQ(orig, d.backups[kFlycastPkg]);
    // Again: nothing changes.
    const std::string after = d.files[d.raCfg];
    d.backups.clear();
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(after, d.files[d.raCfg]);
    EXPECT_TRUE(d.backups.empty());
    // The player empties the list on purpose: what Nano offered is not offered again.
    d.files[d.raCfg] = orig;
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(orig, d.files[d.raCfg]);
}

TEST(RomSeedSync, FlycastWithAFolderOfTheirsIsLeftAlone) {
    Disk d;
    d.installed = {kFlycastPkg};
    d.raCfg = "/data/media/0/Android/data/com.flycast.emulator/files/emu.cfg";
    const std::string mine = "[config]\nDreamcast.ContentPath = /sdcard/Games;/sdcard/More\n";
    d.files[d.raCfg] = mine;
    const std::vector<Seed> seeds = {{kFlycastPkg, {F("primary", "Roms/Sega Dreamcast")}}};
    const std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(mine, d.files[d.raCfg]);
    EXPECT_TRUE(d.backups.empty());
}

TEST(RomSeedPlan, FlycastPlaysEverySystemAssignedToIt) {
    auto mounted = [](const std::string&) { return true; };
    auto exists = [](const std::string&) { return true; };
    // Only the systems Nano gives to Flycast (a system whose player is a RetroArch core is not Flycast's).
    const std::vector<Seed> seeds =
        plan("", {{"dreamcast", kFlycastPkg, {"/storage/1A2B-3C4D/Roms/Sega Dreamcast"}},
                  {"naomi", kFlycastPkg, {"/storage/emulated/0/Roms/Sega Naomi"}},
                  {"atomiswave", kRetroarchPkg, {"/storage/emulated/0/Roms/Atomiswave"}}},
             mounted, exists);
    const Seed* fly = nullptr;
    for (const auto& s : seeds)
        if (s.pkg == kFlycastPkg) fly = &s;
    ASSERT_TRUE(fly != nullptr);
    ASSERT_EQ(2u, fly->folders.size());
    EXPECT_EQ("primary", fly->folders[0].volume);   // internal first
    EXPECT_EQ("Roms/Sega Dreamcast", fly->folders[1].rel);
}

// ---- romseed53 ----

// romseed53-1 (owner 2026-12-16): every installed emulator that can play a system gets its folders, not only
// the player. The caller keeps the installed ones; the table names only the systems each was made for.
TEST(RomSeedSeeders, ThePlayerThenEveryOtherEmulatorThatCanPlayIt) {
    // NDS: WatermelonDS plays it; SeedlessDS can too; RetroArch when ES-DE has a core for it.
    EXPECT_EQ((std::vector<std::string>{"me.magnum.melondualds", "com.seedlessds.app", kRetroarchPkg}),
              seedersFor({"nds", "nds", "nds"}, "me.magnum.melondualds", true));
    // N64: Joey64, then M64Plus FZ (its library is written, romseed53-3); M64Plus FZ first when it is the player.
    EXPECT_EQ((std::vector<std::string>{"com.joeysretro.joey64", kM64Pkg}), seedersFor({"n64"}, "com.joeysretro.joey64", false));
    EXPECT_EQ((std::vector<std::string>{kM64Pkg, "com.joeysretro.joey64"}), seedersFor({"n64"}, kM64Pkg, false));
    // Its table names n64 only: a 64DD folder is its only when it is that system's player.
    EXPECT_EQ((std::vector<std::string>{kM64Pkg}), seedersFor({"n64dd"}, kM64Pkg, false));
    EXPECT_TRUE(seedersFor({"n64dd"}, "com.joeysretro.joey64", false) == std::vector<std::string>{"com.joeysretro.joey64"});
    // A second N64 system: its own id and folder, and the first's name (seedersOf in NanoMenuRomSeed.cpp).
    EXPECT_EQ((std::vector<std::string>{kRetroarchPkg, "com.joeysretro.joey64", kM64Pkg}),
              seedersFor({"n64_2", "n64_2", "n64"}, kRetroarchPkg, true));
    // PSP played by a core: RetroArch first, PPSSPP too.
    EXPECT_EQ((std::vector<std::string>{kRetroarchPkg, kPpssppPkg}), seedersFor({"psp"}, kRetroarchPkg, true));
    // GameCube by Nano's id or ES-DE's name, any case; the player is not listed twice.
    EXPECT_EQ((std::vector<std::string>{"org.dolphinemu.dolphinemu"}),
              seedersFor({"GC", "GameCube", "gc"}, "org.dolphinemu.dolphinemu", false));
    // A mixed arcade folder is not Flycast's: only the systems it was made for.
    EXPECT_EQ((std::vector<std::string>{kRetroarchPkg}), seedersFor({"arcade", "mame"}, kRetroarchPkg, true));
    EXPECT_EQ((std::vector<std::string>{kRetroarchPkg, kFlycastPkg}), seedersFor({"naomi"}, kRetroarchPkg, true));
    // A player with no writer (hakuX) is left out; the others still count.
    EXPECT_TRUE(seedersFor({"xbox"}, "com.rfandango.haku_x", false).empty());
    // romseed53-7: Saturn played by Beetle Saturn (a core): RetroArch, then YabaSanshiro 2; it first as the player.
    EXPECT_EQ((std::vector<std::string>{kRetroarchPkg, kYaba2Pkg}), seedersFor({"saturn"}, kRetroarchPkg, true));
    EXPECT_EQ((std::vector<std::string>{kYaba2Pkg}), seedersFor({"Saturn"}, kYaba2Pkg, false));
    EXPECT_EQ((std::vector<std::string>{"com.armsx2"}), seedersFor({"ps2"}, "xyz.other.ps2", false));
    // Every other name in the table.
    const std::vector<std::pair<std::string, std::vector<const char*>>> table = {
        {"org.dolphinemu.dolphinemu", {"gc", "gamecube", "ngc", "wii"}},
        {"org.azahar_emu.azahar", {"n3ds", "3ds"}},
        {kFlycastPkg, {"dreamcast", "dc", "naomi", "naomi2", "naomigd", "atomiswave"}},
        {kPpssppPkg, {"psp", "pspminis"}}};
    for (const auto& row : table)
        for (const char* sys : row.second) EXPECT_EQ((std::vector<std::string>{row.first}), seedersFor({sys}, "", false)) << sys;
}

TEST(RomSeedPlan, EveryEmulatorOfASystemGetsItsFolders) {
    auto mounted = [](const std::string&) { return true; };
    std::set<std::string> made;
    auto exists = [&](const std::string& p) { return p != "/storage/emulated/0/ROMs/nds" || made.count(p) > 0; };
    auto make = [&](const std::string& p) { made.insert(p); return true; };
    // The player's entry first (it may make the folder), then the others with the same folders and the made one.
    const std::vector<Seed> seeds =
        plan("", {{"nds", "me.magnum.melondualds", {"/storage/1A2B-3C4D/Roms/Nintendo DS"}, "/storage/emulated/0/ROMs/nds"},
                  {"nds", "com.seedlessds.app", {"/storage/1A2B-3C4D/Roms/Nintendo DS", "/storage/emulated/0/ROMs/nds"}, ""}},
             mounted, exists, make);
    ASSERT_EQ(2u, seeds.size());
    EXPECT_TRUE(made.empty());   // the card's folder is there: nothing is made
    for (const auto& s : seeds) {
        ASSERT_EQ(1u, s.folders.size()) << s.pkg;
        EXPECT_EQ("Roms/Nintendo DS", s.folders[0].rel) << s.pkg;
    }
    // A fresh install: the player's folder is made, and the other emulator is offered it too.
    const std::vector<Seed> fresh =
        plan("", {{"nds", "me.magnum.melondualds", {}, "/storage/emulated/0/ROMs/nds"},
                  {"nds", "com.seedlessds.app", {"/storage/emulated/0/ROMs/nds"}, ""}},
             mounted, exists, make);
    ASSERT_EQ(2u, fresh.size());
    EXPECT_EQ(1u, made.size());
    EXPECT_EQ("ROMs/nds", fresh[1].folders[0].rel);
}

namespace {

// The owner's ppsspp.ini (build 52, b52dev): a byte order mark, its memory stick on the card, the Games tab
// at the old internal memory stick's PSP folder, no pinned folders.
const char kOwnerIniHead[] = "\xEF\xBB\xBF[General]\nFirstRun = False\nRunCount = 13\nCurrentDirectory = /storage/emulated/0/PSP\n"
                             "ShowDebuggerOnLoad = False\n";
const char kOwnerIniTail[] = "[Recent]\nMaxRecent = 60\nFileName0 = content://com.android.externalstorage.documents/tree/"
                             "00000000-0000-0000-0000-000000000001%3ARoms%2FSony%20PSP/document/x.chd\n[Log]\nSYSTEMEnabled = True\n";
const char kOwnerStick[] = "/mnt/media_rw/00000000-0000-0000-0000-000000000001/emulator_config/ppsspp";
const char kCardPsp[] = "/storage/00000000-0000-0000-0000-000000000001/Roms/Sony PSP";

Result ppsspp(std::string* text, const std::vector<std::string>& v, const std::string& stick = kOwnerStick) {
    std::string why;
    return mergePpssppAt(text, v, stick + std::string(kPpssppIniRel), &why);
}

}  // namespace

TEST(RomSeedPpsspp, TheOwnersFileGetsTheFolderPinnedAndOpened) {
    std::string t = std::string(kOwnerIniHead) + kOwnerIniTail;
    ASSERT_EQ((int)Result::kMerged, (int)ppsspp(&t, {kCardPsp}));
    // CurrentDirectory was one of PPSSPP's default places: the Games tab opens at the PSP folder now. The BOM,
    // every other line and their order stay; the pinned folder goes in a new section at the end.
    EXPECT_EQ(std::string("\xEF\xBB\xBF[General]\nFirstRun = False\nRunCount = 13\nCurrentDirectory = ") + kCardPsp +
                  "\nShowDebuggerOnLoad = False\n" + kOwnerIniTail + "[PinnedPaths]\nPath0 = " + kCardPsp + "\n",
              t);
    const std::string once = t;
    EXPECT_EQ((int)Result::kUnchanged, (int)ppsspp(&t, {kCardPsp}));
    EXPECT_EQ(once, t);
}

TEST(RomSeedPpsspp, AFolderThePlayerBrowsedToStays) {
    const std::string mine = "[General]\nCurrentDirectory = /storage/emulated/0/Games/psp\n[PinnedPaths]\nPath0 = /storage/emulated/0/Games/psp\n";
    std::string t = mine;
    ASSERT_EQ((int)Result::kMerged, (int)ppsspp(&t, {kCardPsp}));
    EXPECT_EQ("[General]\nCurrentDirectory = /storage/emulated/0/Games/psp\n[PinnedPaths]\nPath0 = /storage/emulated/0/Games/psp\n"
              "Path1 = " + std::string(kCardPsp) + "\n",
              t);
}

TEST(RomSeedPpsspp, PpssppsOwnDefaultPlacesCountAsUnset) {
    const std::string set = std::string("CurrentDirectory = ") + kCardPsp;
    for (const char* cur : {"CurrentDirectory = ", "CurrentDirectory = /storage/emulated/0", "CurrentDirectory = /sdcard/",
                            "CurrentDirectory = /storage/emulated/0/PSP/",
                            "CurrentDirectory = /storage/00000000-0000-0000-0000-000000000001/emulator_config/ppsspp",
                            "CurrentDirectory = /storage/00000000-0000-0000-0000-000000000001/emulator_config/ppsspp/PSP"}) {
        std::string t = std::string("[General]\n") + cur + "\nLanguage = en_US\n";
        ASSERT_EQ((int)Result::kMerged, (int)ppsspp(&t, {kCardPsp})) << cur;
        EXPECT_EQ("[General]\n" + set + "\nLanguage = en_US\n[PinnedPaths]\nPath0 = " + kCardPsp + "\n", t) << cur;
    }
    // No CurrentDirectory at all: added at the end of [General].
    std::string t = "[General]\nLanguage = en_US\n\n[Log]\nX = 1\n";
    ASSERT_EQ((int)Result::kMerged, (int)ppsspp(&t, {kCardPsp}));
    EXPECT_EQ("[General]\nLanguage = en_US\n" + set + "\n\n[Log]\nX = 1\n[PinnedPaths]\nPath0 = " + kCardPsp + "\n", t);
    // Another memory stick's PSP folder is not a default of this one: kept.
    std::string other = "[General]\nCurrentDirectory = /storage/ABCD-1234/PSP\n[PinnedPaths]\nPath0 = " + std::string(kCardPsp) + "\n";
    const std::string keep = other;
    EXPECT_EQ((int)Result::kUnchanged, (int)ppsspp(&other, {kCardPsp}));
    EXPECT_EQ(keep, other);
}

TEST(RomSeedPpsspp, PinsInAnySpellingGapsAndLineEnds) {
    // The same folder in another case, another spelling or with a slash at the end is not pinned again; a new
    // one gets the next number after the highest; CRLF stays.
    std::string t = "[General]\r\nCurrentDirectory = /storage/emulated/0/Games\r\n[PinnedPaths]\r\nPath0 = /sdcard/roms/PSP/\r\n"
                    "Path3 = /storage/emulated/0/Other\r\n[Log]\r\n";
    ASSERT_EQ((int)Result::kMerged,
              (int)ppsspp(&t, {"/storage/emulated/0/ROMs/psp", "/storage/emulated/0/ROMs/pspminis"}));
    EXPECT_EQ("[General]\r\nCurrentDirectory = /storage/emulated/0/Games\r\n[PinnedPaths]\r\nPath0 = /sdcard/roms/PSP/\r\n"
              "Path3 = /storage/emulated/0/Other\r\nPath4 = /storage/emulated/0/ROMs/pspminis\r\n[Log]\r\n",
              t);
}

TEST(RomSeedPpsspp, FilesItDoesNotUnderstandAreLeftAlone) {
    for (const char* bad : {"[General]\nA = 1\n[General]\nB = 2\n", "[PinnedPaths]\nPath0 = /x\n[PinnedPaths]\n"}) {
        std::string t = bad, why;
        EXPECT_EQ((int)Result::kSkip, (int)mergePpssppAt(&t, {kCardPsp}, "", &why)) << bad;
        EXPECT_EQ(bad, t);
        EXPECT_FALSE(why.empty());
    }
    // Its memory stick not known (mergePpsspp): only PPSSPP's fixed defaults count.
    std::string t = "[General]\nCurrentDirectory = /storage/ABCD-1234/emulator_config/ppsspp\n";
    std::string why;
    ASSERT_EQ((int)Result::kMerged, (int)mergePpsspp(&t, {kCardPsp}, &why));
    EXPECT_NE(std::string::npos, t.find("CurrentDirectory = /storage/ABCD-1234/emulator_config/ppsspp\n"));
}

TEST(RomSeedSync, PpssppIsSeededInTheIniOnItsMemoryStick) {
    Disk d;
    d.record = true;
    d.installed = {kPpssppPkg};
    const std::string card = "00000000-0000-0000-0000-000000000001";
    const std::vector<Seed> seeds = {{kPpssppPkg, {F(card, "Roms/Sony PSP")}}};
    d.raCfg = std::string(kOwnerStick) + kPpssppIniRel;
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);   // never started: no ini, none is made
    EXPECT_TRUE(d.files.empty());
    const std::string orig = std::string(kOwnerIniHead) + kOwnerIniTail;
    d.files[d.raCfg] = orig;
    d.running = {kPpssppPkg};   // it saves its ini when it closes
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ("running", r[0].note);
    d.running.clear();
    r = sync(d.env(), seeds);
    ASSERT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ("1 folder(s)", r[0].note);   // verified: the memory stick came from the file's path
    EXPECT_NE(std::string::npos, d.files[d.raCfg].find(std::string("CurrentDirectory = ") + kCardPsp + "\n"));
    EXPECT_NE(std::string::npos, d.files[d.raCfg].find(std::string("[PinnedPaths]\nPath0 = ") + kCardPsp + "\n"));
    EXPECT_TRUE(d.granted.empty());   // plain paths: all-files access
    EXPECT_EQ(orig, d.backups[kPpssppPkg]);
}

// romseed53 (owner build 52: RetroArch's ROM folder not set although the log said "seeded, 1 folder(s)"): at
// boot the seeding ran before Nano set RetroArch's folder, so the default config got the ROMs folder while
// every launch passes the card's config. Each config is seeded, each with its own record.
TEST(RomSeedSync, RetroarchSeedsEveryConfigItsLaunchesUse) {
    Disk d;
    d.record = true;
    d.installed = {kRetroarchPkg};
    const std::string card = "00000000-0000-0000-0000-000000000001";
    const std::vector<Seed> seeds = {{kRetroarchPkg, {F(card, "ROMs")}}};
    d.raCfg = "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
    const std::string launch = "/mnt/media_rw/" + card + "/emulator_config/retroarch/retroarch.cfg";
    // The owner's state after build 52: the default config seeded and recorded, the card's still "default".
    d.files[d.raCfg] = "rgui_browser_directory = \"/storage/" + card + "/ROMs\"\n";
    d.offeredKeys[kRetroarchPkg] = {sameFolderKey("/storage/" + card + "/ROMs")};
    d.files[launch] = "config_save_on_exit = \"true\"\nrgui_browser_directory = \"default\"\n";
    d.moreFiles = {d.raCfg, launch};   // the default one again is not seeded twice
    std::vector<Report> r = sync(d.env(), seeds);
    ASSERT_EQ(2u, r.size());
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ("", r[0].file);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[1].outcome) << r[1].note;
    EXPECT_EQ(launch, r[1].file);
    EXPECT_EQ("config_save_on_exit = \"true\"\nrgui_browser_directory = \"/storage/" + card + "/ROMs\"\n", d.files[launch]);
    EXPECT_EQ(1u, d.offeredKeys[std::string(kRetroarchPkg) + "@" + launch].size());
    // The player sets it back to default in the card's config: not offered again there.
    d.files[launch] = "rgui_browser_directory = \"default\"\n";
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[1].outcome);
    EXPECT_EQ("rgui_browser_directory = \"default\"\n", d.files[launch]);
    // RetroArch running: both wait (it saves its config when it closes).
    Disk run;
    run.installed = {kRetroarchPkg};
    run.running = {kRetroarchPkg};
    run.raCfg = d.raCfg;
    run.files[run.raCfg] = "rgui_browser_directory = \"default\"\n";
    run.files[launch] = "rgui_browser_directory = \"default\"\n";
    run.moreFiles = {launch};
    r = sync(run.env(), seeds);
    ASSERT_EQ(2u, r.size());
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ((int)Outcome::kLater, (int)r[1].outcome);
}

// romseed53: an emulator reinstalled, or its data cleared (Settings > Clear storage, pm clear: the data folder
// stays, its grants go), and its settings restored from the card lists folders Nano offered before, but holds
// no grant for them: WatermelonDS scans only folders it holds a persisted grant for
// (FileSystemRomsRepository.hasPersistedReadPermission), so its list stays empty. Env::grantedOf is the real
// grant state (urigrants.xml on the device), so both are seen; a folder the user removed (not listed) is not
// given again.
TEST(RomSeedSync, AnEmulatorWithoutItsGrantsIsGivenItsListedFoldersAgain) {
    Disk d;
    d.record = true;
    d.grantState = true;
    d.installed = {"me.magnum.melondualds"};
    const char file[] = "/data/data/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml";
    const std::string cardDs = std::string(kTree) + "00000000-0000-0000-0000-000000000001%3ARoms%2FNintendo%20DS";
    const std::string intDs = std::string(kTree) + "primary%3AROMs%2Fnds";
    const std::vector<Seed> seeds = {{"me.magnum.melondualds",
                                      {F("primary", "ROMs/nds"), F("00000000-0000-0000-0000-000000000001", "Roms/Nintendo DS"),
                                       F("primary", "ROMs/ndsi")}}};
    // The owner's file (build 52 dump): both folders listed; Nano's record has all three offered (ndsi removed by the user).
    d.files[file] = prefsWith("    <long name=\"last_version\" value=\"41\" />\n    <set name=\"rom_search_dirs\">\n        <string>" +
                              intDs + "</string>\n        <string>" + cardDs + "</string>\n    </set>\n    <set name=\"bios_dir\" />\n");
    for (const auto& f : seeds[0].folders) d.offeredKeys["me.magnum.melondualds"].insert(sameFolderKey(folderUri(f)));
    const std::string orig = d.files[file];
    d.refuseGrant = {"me.magnum.melondualds"};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);   // not given: tried again
    d.refuseGrant.clear();
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(2u, d.granted.size());
    EXPECT_EQ(1u, d.granted.count("me.magnum.melondualds|" + intDs));
    EXPECT_EQ(1u, d.granted.count("me.magnum.melondualds|" + cardDs));
    EXPECT_EQ(orig, d.files[file]);   // the settings are not touched
    EXPECT_TRUE(d.backups.empty());
    // Held now: not asked again.
    int asked = 0;
    Env counting = d.env();
    counting.grant = [&](const std::string&, const Folder&) { asked++; return true; };
    r = sync(counting, seeds);
    EXPECT_EQ(0, asked);
    // Its data cleared (the same data folder, so an install id kept by Nano would not see it): the grants are
    // gone, and they are given again.
    d.granted.clear();
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(2u, d.granted.size());
    // One grant of the two lost: only that one is given.
    d.granted.erase("me.magnum.melondualds|" + cardDs);
    counting = d.env();
    std::vector<std::string> what;
    counting.grant = [&](const std::string&, const Folder& f) { what.push_back(folderUri(f)); return true; };
    sync(counting, seeds);
    EXPECT_EQ((std::vector<std::string>{cardDs}), what);
    // Listed but never offered by this Nano, and held already (an adopted card's settings): not asked again.
    Disk h;
    h.grantState = true;
    h.record = true;
    h.installed = d.installed;
    h.files[file] = orig;
    h.granted = {"me.magnum.melondualds|" + intDs, "me.magnum.melondualds|" + cardDs};
    counting = h.env();
    asked = 0;
    counting.grant = [&](const std::string&, const Folder&) { asked++; return true; };
    r = sync(counting, {{"me.magnum.melondualds", {F("primary", "ROMs/nds"), F("00000000-0000-0000-0000-000000000001", "Roms/Nintendo DS")}}});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(0, asked);
    EXPECT_EQ(2u, h.offeredKeys["me.magnum.melondualds"].size());
}

namespace {

// Android's binary XML as BinaryXmlSerializer writes urigrants.xml (UriGrantsManagerService.writeGrantedUriPermissions).
struct Abx {
    std::string b = std::string("ABX\0", 4);
    std::vector<std::string> pool;
    void u16(unsigned v) { b += (char)(v >> 8); b += (char)(v & 0xff); }
    void utf(const std::string& s) { u16((unsigned)s.size()); b += s; }
    void interned(const std::string& s) {
        for (size_t i = 0; i < pool.size(); i++)
            if (pool[i] == s) return u16((unsigned)i);
        u16(0xFFFF);
        utf(s);
        pool.push_back(s);
    }
    void token(int cmd, int type) { b += (char)((type << 4) | cmd); }
    void startDoc() { token(0, 1); }
    void endDoc() { token(1, 1); }
    void start(const std::string& n) { token(2, 3); interned(n); }
    void end(const std::string& n) { token(3, 3); interned(n); }
    void attrInt(const std::string& n, int v) { token(15, 6); interned(n); for (int s = 24; s >= 0; s -= 8) b += (char)((unsigned)v >> s); }
    void attrLong(const std::string& n, long long v) { token(15, 8); interned(n); for (int s = 56; s >= 0; s -= 8) b += (char)((unsigned long long)v >> s); }
    void attrInterned(const std::string& n, const std::string& v) { token(15, 3); interned(n); interned(v); }
    void attr(const std::string& n, const std::string& v) { token(15, 2); interned(n); utf(v); }
    void attrBool(const std::string& n, bool v) { token(15, v ? 12 : 13); interned(n); }
    void grant(int user, const std::string& pkg, const std::string& uri, int mode) {
        start("uri-grant");
        attrInt("sourceUserId", user);
        attrInt("targetUserId", user);
        attrInterned("sourcePkg", "com.android.externalstorage.documents");
        attrInterned("targetPkg", pkg);
        attr("uri", uri);
        attrBool("prefix", true);
        attrInt("modeFlags", mode);
        attrLong("createdTime", 1765870582000LL);
        end("uri-grant");
    }
};

}  // namespace

// romseed53 review: what an emulator holds is read from system_server's urigrants.xml, in either of its forms.
TEST(RomSeedGrants, PersistedGrantsOfAPackage) {
    const std::string intDs = std::string(kTree) + "primary%3AROMs%2Fnds";
    const std::string cardDs = std::string(kTree) + "00000000-0000-0000-0000-000000000001%3ARoms%2FNintendo%20DS";
    Abx x;
    x.startDoc();
    x.start("uri-grants");
    x.attrInt("thimsyReset", 1);
    x.grant(0, "me.magnum.melondualds", intDs, 3);
    x.grant(0, "com.armsx2", kPs2, 3);
    x.grant(0, "me.magnum.melondualds", cardDs, 3);         // the package's name now an interned index
    x.grant(10, "me.magnum.melondualds", kGc, 3);           // another user's
    x.grant(0, "me.magnum.melondualds", kWii, 2);           // write only: not readable
    x.end("uri-grants");
    x.endDoc();
    std::set<std::string> keys;
    ASSERT_TRUE(persistedGrants(x.b, "me.magnum.melondualds", &keys));
    EXPECT_EQ((std::set<std::string>{sameFolderKey(intDs), sameFolderKey(cardDs)}), keys);
    ASSERT_TRUE(persistedGrants(x.b, "com.armsx2", &keys));
    EXPECT_EQ((std::set<std::string>{sameFolderKey(kPs2)}), keys);
    ASSERT_TRUE(persistedGrants(x.b, "com.seedlessds.app", &keys));
    EXPECT_TRUE(keys.empty());
    // No file: no grants. Cut short or not a grants file: not understood (the caller then gives nothing again).
    ASSERT_TRUE(persistedGrants("", "com.armsx2", &keys));
    EXPECT_TRUE(keys.empty());
    EXPECT_FALSE(persistedGrants(x.b.substr(0, x.b.size() / 2), "com.armsx2", &keys));
    EXPECT_TRUE(keys.empty());
    EXPECT_FALSE(persistedGrants("garbage", "com.armsx2", &keys));
    // The text form (binary XML off).
    const std::string text = std::string("<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<uri-grants>\n") +
                             "<uri-grant sourceUserId=\"0\" targetUserId=\"0\" sourcePkg=\"com.android.externalstorage.documents\" "
                             "targetPkg=\"me.magnum.melondualds\" uri=\"" + cardDs + "\" prefix=\"true\" modeFlags=\"3\" createdTime=\"1\" />\n"
                             "<uri-grant userHandle=\"0\" sourcePkg=\"com.android.externalstorage.documents\" "
                             "targetPkg=\"me.magnum.melondualds\" uri=\"" + intDs + "\" modeFlags=\"1\" />\n"
                             "<uri-grant sourceUserId=\"0\" targetUserId=\"0\" sourcePkg=\"x\" targetPkg=\"com.armsx2\" uri=\"" + kPs2 +
                             "\" modeFlags=\"3\" />\n</uri-grants>\n";
    ASSERT_TRUE(persistedGrants(text, "me.magnum.melondualds", &keys));
    EXPECT_EQ((std::set<std::string>{sameFolderKey(intDs), sameFolderKey(cardDs)}), keys);
}

// romseed53 review: a single setting takes the folder in ES-DE's ROM folder, not an empty internal default
// that sorts first (PPSSPP's CurrentDirectory, Azahar's game_path).
TEST(RomSeedPlan, TheFolderInEsdesRomFolderComesFirst) {
    auto mounted = [](const std::string&) { return true; };
    auto exists = [](const std::string&) { return true; };
    const std::string card = "/storage/00000000-0000-0000-0000-000000000001";
    const std::vector<Seed> seeds =
        plan(card + "/Roms", {{"psp", kPpssppPkg, {"/storage/emulated/0/ROMs/psp", card + "/Roms/Sony PSP"}},
                              {"3ds", "org.azahar_emu.azahar", {"/storage/emulated/0/ROMs/3ds", "/storage/ABCD-1234/3ds", card + "/Roms/Nintendo 3DS"}}},
             mounted, exists);
    ASSERT_EQ(2u, seeds.size());
    ASSERT_EQ(2u, seeds[0].folders.size());
    EXPECT_EQ("Roms/Sony PSP", seeds[0].folders[0].rel);
    EXPECT_EQ("ROMs/psp", seeds[0].folders[1].rel);
    ASSERT_EQ(3u, seeds[1].folders.size());
    EXPECT_EQ("Roms/Nintendo 3DS", seeds[1].folders[0].rel);   // ES-DE's, then internal, then the other card
    EXPECT_EQ("primary", seeds[1].folders[1].volume);
    EXPECT_EQ("ABCD-1234", seeds[1].folders[2].volume);
    // The PPSSPP ini then opens at the card's folder, with both pinned.
    std::string t = std::string(kOwnerIniHead) + kOwnerIniTail;
    std::vector<std::string> values;
    for (const auto& f : seeds[0].folders) values.push_back(folderPath(f));
    ASSERT_EQ((int)Result::kMerged, (int)ppsspp(&t, values));
    EXPECT_NE(std::string::npos, t.find(std::string("CurrentDirectory = ") + kCardPsp + "\n"));
    EXPECT_NE(std::string::npos, t.find("Path1 = /storage/emulated/0/ROMs/psp\n"));
}

// romseed53 review: an emulator that is no system's player and was never opened (no settings file) does not
// keep the run open; the player's missing file still does.
TEST(RomSeedSync, OnlyAPlayersMissingSettingsHoldTheRunOpen) {
    Disk d;
    d.record = true;
    d.installed = {"me.magnum.melondualds", "com.seedlessds.app"};
    const char melon[] = "/data/data/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml";
    const char seedless[] = "/data/data/com.seedlessds.app/shared_prefs/rom_library.xml";
    d.files[seedless] = prefsWith("    <set name=\"folders\" />\n");
    const std::vector<Seed> seeds = {{"me.magnum.melondualds", {F("primary", "ROMs/nds")}},
                                     {"com.seedlessds.app", {F("primary", "ROMs/nds")}}};
    const std::set<std::string> players = {"com.seedlessds.app"};
    std::vector<Report> r = sync(d.env(), seeds);
    ASSERT_EQ(2u, r.size());
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);   // WatermelonDS never opened: its file is not made
    EXPECT_EQ(kNoSettingsYet, r[0].note);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[1].outcome);
    EXPECT_EQ(0u, d.files.count(melon));
    EXPECT_FALSE(allSettled(r));
    EXPECT_TRUE(allSettled(r, players));
    EXPECT_EQ((std::set<std::string>{"me.magnum.melondualds"}), awaitingSettings(r, players));
    // WatermelonDS is the player (a system it plays): its file is waited for.
    EXPECT_FALSE(allSettled(r, {"me.magnum.melondualds"}));
    EXPECT_TRUE(awaitingSettings(r, {"me.magnum.melondualds"}).empty());
    // Any other wait still holds it open, player or not.
    d.files.erase(seedless);
    d.unreadable.insert(seedless);   // the player's file is there but cannot be read: waited for, never made
    d.files[melon] = prefsWith("    <set name=\"rom_search_dirs\" />\n");
    d.running = {"me.magnum.melondualds"};
    r = sync(d.env(), seeds);
    EXPECT_FALSE(allSettled(r, players));   // the player's file cannot be read
    EXPECT_FALSE(allSettled(r, {}));        // WatermelonDS runs
    EXPECT_TRUE(awaitingSettings(r, players).empty());
    EXPECT_EQ(0u, d.files.count(seedless));
}

// romseed53 review: a single setting that holds a value (Flycast's ContentPath set by build 52) takes no new
// folder, and the folder it did not take is not recorded as offered: once the setting is empty it is offered.
// review53: a setting holding a folder inside the offered one (ROMs/dreamcast/favourites for ROMs/dreamcast)
// does not list it: it is not recorded as offered, so it goes in once the setting is empty again.
TEST(RomSeedSync, AFolderInsideTheOfferedOneIsAnotherFolder) {
    Disk d;
    d.record = true;
    d.installed = {kFlycastPkg};
    d.raCfg = "/data/media/0/Android/data/com.flycast.emulator/files/emu.cfg";
    const std::string dc = "/storage/emulated/0/ROMs/dreamcast";
    d.files[d.raCfg] = "[config]\nDreamcast.ContentPath = " + dc + "/favourites\n";
    const std::vector<Seed> seeds = {{kFlycastPkg, {F("primary", "ROMs/dreamcast")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ("[config]\nDreamcast.ContentPath = " + dc + "/favourites\n", d.files[d.raCfg]);
    EXPECT_TRUE(d.offeredKeys[kFlycastPkg].empty());
    d.files[d.raCfg] = "[config]\nDreamcast.ContentPath = \n";
    r = sync(d.env(), seeds);
    ASSERT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ("[config]\nDreamcast.ContentPath = " + dc + "\n", d.files[d.raCfg]);
    // The same folder with a trailing slash is the same folder.
    Disk s;
    s.record = true;
    s.installed = {kFlycastPkg};
    s.raCfg = d.raCfg;
    s.files[s.raCfg] = "[config]\nDreamcast.ContentPath = " + dc + "/\n";
    r = sync(s.env(), seeds);
    EXPECT_EQ((std::set<std::string>{sameFolderKey(dc)}), s.offeredKeys[kFlycastPkg]);
}

TEST(RomSeedSync, ASingleSettingRecordsOnlyWhatItTook) {
    Disk d;
    d.record = true;
    d.installed = {kFlycastPkg};
    d.raCfg = "/data/media/0/Android/data/com.flycast.emulator/files/emu.cfg";
    const std::string dc = "/storage/emulated/0/ROMs/dreamcast", naomi = "/storage/emulated/0/ROMs/naomi";
    d.files[d.raCfg] = "[config]\nDreamcast.ContentPath = " + dc + "\n";
    d.offeredKeys[kFlycastPkg] = {sameFolderKey(dc)};   // build 52 wrote it
    const std::vector<Seed> seeds = {{kFlycastPkg, {F("primary", "ROMs/dreamcast"), F("primary", "ROMs/naomi")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_TRUE(allSettled(r));
    EXPECT_EQ((std::set<std::string>{sameFolderKey(dc)}), d.offeredKeys[kFlycastPkg]);   // NAOMI not taken, not recorded
    // The player empties it: NAOMI (never offered) goes in; Dreamcast (offered before) stays out.
    d.files[d.raCfg] = "[config]\nDreamcast.ContentPath = \n";
    r = sync(d.env(), seeds);
    ASSERT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ("[config]\nDreamcast.ContentPath = " + naomi + "\n", d.files[d.raCfg]);
    EXPECT_EQ(2u, d.offeredKeys[kFlycastPkg].size());
    // Azahar takes one folder: only that one is recorded and granted, the other stays open.
    Disk a;
    a.record = true;
    a.installed = {"org.azahar_emu.azahar"};
    const char az[] = "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml";
    a.files[az] = prefsWith("    <int name=\"a\" value=\"1\" />\n");
    r = sync(a.env(), {{"org.azahar_emu.azahar", {F("ABCD-1234", "Roms/3ds"), F("primary", "ROMs/3ds")}}});
    ASSERT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ("1 folder(s)", r[0].note);
    const std::string first = folderUri(F("ABCD-1234", "Roms/3ds"));
    EXPECT_EQ((std::set<std::string>{sameFolderKey(first)}), a.offeredKeys["org.azahar_emu.azahar"]);
    EXPECT_EQ((std::set<std::string>{"org.azahar_emu.azahar|" + first}), a.granted);
}

// ---- romseed53-3: M64Plus FZ, a library writer ----

// Its folders are granted before its library is written (it opens each game by a document URI under one of
// its grants), only what it does not hold already; the library run gets the seed; it comes after every
// settings file; nothing while it runs; no library writer here: left alone.
TEST(RomSeedSync, M64PlusGetsItsFoldersGrantedThenItsLibrary) {
    Disk d;
    d.record = true;
    d.grantState = true;
    d.installed = {kM64Pkg, "com.armsx2"};
    d.files[kArmsx2File] = prefsWith("");
    const Seed m64{kM64Pkg, {F("primary", "ROMs/n64"), F("1A2B-3C4D", "ROMs/n64")}};
    std::vector<std::string> calls;
    Env e = d.env();
    e.library = [&](const Seed& s) {
        calls.push_back(s.pkg);
        EXPECT_EQ(2u, s.folders.size());
        // Granted by now.
        EXPECT_EQ(1u, d.granted.count(std::string(kM64Pkg) + "|" + folderUri(F("primary", "ROMs/n64"))));
        EXPECT_EQ(1u, d.granted.count(std::string(kM64Pkg) + "|" + folderUri(F("1A2B-3C4D", "ROMs/n64"))));
        Report r;
        r.outcome = Outcome::kSeeded;
        r.note = "2 added, 0 updated, 0 removed";
        return r;
    };
    std::vector<Report> r = sync(e, {m64, twoSeeds()[0]});
    ASSERT_EQ(2u, r.size());
    EXPECT_EQ("com.armsx2", r[0].pkg);   // the settings files first
    EXPECT_EQ(kM64Pkg, r[1].pkg);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[1].outcome) << r[1].note;
    EXPECT_EQ(1u, calls.size());
    EXPECT_EQ(2u, d.offeredKeys[kM64Pkg].size());
    // Held already: not asked again; the library still runs (new games).
    const size_t before = d.granted.size();
    e = d.env();
    e.library = [&](const Seed&) { calls.push_back("again"); return Report(); };
    r = sync(e, {m64});
    EXPECT_EQ(before, d.granted.size());
    EXPECT_EQ(2u, calls.size());
    // A grant refused: tried again later, the library not written.
    Disk refused;
    refused.installed = {kM64Pkg};
    refused.refuseGrant = {kM64Pkg};
    e = refused.env();
    e.library = [&](const Seed&) { calls.push_back("refused"); return Report(); };
    r = sync(e, {m64});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(2u, calls.size());
    // Running: nothing, tried again later.
    Disk running;
    running.installed = running.running = {kM64Pkg};
    e = running.env();
    e.library = [&](const Seed&) { calls.push_back("running"); return Report(); };
    r = sync(e, {m64});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ("running", r[0].note);
    EXPECT_TRUE(running.granted.empty());
    // No library writer (a host without one): left alone; not installed: said so.
    Disk none;
    none.installed = {kM64Pkg};
    r = sync(none.env(), {m64});
    EXPECT_EQ((int)Outcome::kSkipped, (int)r[0].outcome);
    Disk absent;
    r = sync(absent.env(), {m64});
    EXPECT_EQ((int)Outcome::kNotInstalled, (int)r[0].outcome);
}

// The plan gives M64Plus FZ the N64 folders as any other emulator of the system: ES-DE's ROM folder first.
TEST(RomSeedPlan, M64PlusGetsTheN64Folders) {
    auto mounted = [](const std::string&) { return true; };
    auto exists = [](const std::string&) { return true; };
    const std::vector<Seed> seeds =
        plan("/storage/1A2B-3C4D/ROMs",
             {{"n64", "com.joeysretro.joey64", {"/storage/emulated/0/ROMs/n64", "/storage/1A2B-3C4D/ROMs/n64"}, ""},
              {"n64", kM64Pkg, {"/storage/emulated/0/ROMs/n64", "/storage/1A2B-3C4D/ROMs/n64"}, ""}},
             mounted, exists);
    ASSERT_EQ(2u, seeds.size());
    EXPECT_EQ(kM64Pkg, seeds[1].pkg);
    ASSERT_EQ(2u, seeds[1].folders.size());
    EXPECT_EQ("1A2B-3C4D", seeds[1].folders[0].volume);
}

// ---- romseed53-7: SeedlessDS's library and YabaSanshiro 2's game folders, made when the app has none ----

namespace {

const char kSeedlessFile[] = "/data/data/com.seedlessds.app/shared_prefs/rom_library.xml";
const char kYabaFile[] = "/data/data/org.devmiyax.yabasanshioro2/shared_prefs/org.devmiyax.yabasanshioro2_preferences.xml";
const char kYabaNote[] = "/data/data/org.devmiyax.yabasanshioro2/shared_prefs/app_metadata.xml";
const std::string kCardNds = std::string(kTree) + "1A2B-3C4D%3ARoms%2FNintendo%20DS";
const std::string kCardRoms = std::string(kTree) + "1A2B-3C4D%3ARoms";
// The owner's rom_library.xml on the Cube (2026-12-16), after adding the two folders by hand in SeedlessDS: the
// card's Roms and Roms/Nintendo DS, as its folder picker gave them (the card's id here is a stand-in).
const std::string kOwnersLibrary = prefsWith("    <set name=\"folders\">\n        <string>" + kCardRoms
                                             + "</string>\n        <string>" + kCardNds + "</string>\n    </set>\n");
const std::string kYabaDefault = "/storage/emulated/0/Android/media/org.devmiyax.yabasanshioro2/games/";

std::string yabaDirs(const std::string& v) {
    return prefsWith("    <string name=\"pref_game_directory\">" + v + "</string>\n");
}

}  // namespace

TEST(RomSeedYaba2, FoldersAddedAtTheEndTheAppsAndTheUsersKept) {
    const std::string sat = "/storage/1A2B-3C4D/Roms/Sega Saturn";
    // No folder setting yet: made, each folder followed by ';' as the app writes it.
    EXPECT_EQ(prefsWith("    <string name=\"pref_game_directory\">" + sat + ";</string>\n"),
              merged(mergeYaba2, prefsWith(""), {sat}, Result::kMerged));
    // The app's own first value (its default games folder, no ';' after it) stays first.
    EXPECT_EQ(yabaDirs(kYabaDefault + ";" + sat + ";"), merged(mergeYaba2, yabaDirs(kYabaDefault), {sat}, Result::kMerged));
    // A list the user made in the app: every folder stays where it is, Nano's go at the end.
    const std::string mine = "/storage/emulated/0/Saturn games;content://com.android.externalstorage.documents/tree/primary%3ASS;";
    EXPECT_EQ(yabaDirs(mine + sat + ";"), merged(mergeYaba2, yabaDirs(mine), {sat}, Result::kMerged));
    // Listed already in another spelling (case, a slash at the end, its tree URI): nothing added.
    merged(mergeYaba2, yabaDirs("/storage/1a2b-3c4d/roms/sega saturn/;"), {sat}, Result::kUnchanged);
    merged(mergeYaba2, yabaDirs(std::string(kTree) + "1A2B-3C4D%3ARoms%2FSega%20Saturn;"), {sat}, Result::kUnchanged);
    // Each once; a folder with ';' in its name cannot be listed and is left out.
    EXPECT_EQ(yabaDirs(sat + ";"), merged(mergeYaba2, yabaDirs(""), {sat, sat + "/", "/storage/emulated/0/a;b"}, Result::kMerged));
    merged(mergeYaba2, yabaDirs(""), {"/storage/emulated/0/a;b"}, Result::kUnchanged);
    // Escaped as XML; the other settings stay as they are.
    const std::string other = "    <string name=\"pref_bios_type\">file</string>\n    <boolean name=\"pref_fps\" value=\"true\" />\n";
    EXPECT_EQ(prefsWith(other + "    <string name=\"pref_game_directory\">/storage/emulated/0/R&amp;B;</string>\n"),
              merged(mergeYaba2, prefsWith(other), {"/storage/emulated/0/R&B"}, Result::kMerged));
    // An empty element as Android writes one.
    EXPECT_EQ(yabaDirs(sat + ";"), merged(mergeYaba2, prefsWith("    <string name=\"pref_game_directory\" />\n"), {sat}, Result::kMerged));
}

TEST(RomSeedYaba2, FilesItDoesNotUnderstandAreLeftAlone) {
    for (const std::string& bad : {std::string("not settings"),
                                  std::string("<map>\n    <string name=\"pref_game_directory\">x\n</map>\n"),
                                  std::string("<map>\n")}) {
        std::string t = bad, why;
        EXPECT_EQ((int)Result::kSkip, (int)mergeYaba2(&t, {"/storage/emulated/0/ROMs/saturn"}, &why)) << bad;
        EXPECT_FALSE(why.empty());
        EXPECT_EQ(bad, t);
    }
}

TEST(RomSeedYaba2, VersionNoteOnlyWhileUnset) {
    // Missing (an app never started): added.
    std::string why, t = prefsWith("");
    EXPECT_EQ((int)Result::kMerged, (int)mergeVersionNote(&t, 372, &why));
    EXPECT_EQ(prefsWith("    <int name=\"last_version_code\" value=\"372\" />\n"), t);
    // 0: set; the other keys stay.
    t = prefsWith("    <boolean name=\"x\" value=\"true\" />\n    <int name=\"last_version_code\" value=\"0\" />\n");
    EXPECT_EQ((int)Result::kMerged, (int)mergeVersionNote(&t, 372, &why));
    EXPECT_EQ(prefsWith("    <boolean name=\"x\" value=\"true\" />\n    <int name=\"last_version_code\" value=\"372\" />\n"), t);
    // The app's own note (any version) stays.
    for (const char* v : {"372", "380", "12"}) {
        std::string k = prefsWith(std::string("    <int name=\"last_version_code\" value=\"") + v + "\" />\n");
        const std::string was = k;
        EXPECT_EQ((int)Result::kUnchanged, (int)mergeVersionNote(&k, 372, &why)) << v;
        EXPECT_EQ(was, k);
    }
    // Not as Android writes it: left alone.
    for (const char* v : {"    <int name=\"last_version_code\" value=\"x\" />\n", "    <int name=\"last_version_code\" />\n"}) {
        std::string k = prefsWith(v);
        EXPECT_EQ((int)Result::kSkip, (int)mergeVersionNote(&k, 372, &why)) << v;
        EXPECT_EQ(prefsWith(v), k);
    }
}

// Owner (2026-12-16): "seedless library is no preseeded": SeedlessDS had never saved rom_library.xml, so the
// seeding waited for it. Now the file is made: the library lists the DS games the first time it opens.
TEST(RomSeedSync, SeedlessNeverOpenedGetsItsLibraryFile) {
    Disk d;
    d.record = true;
    d.grantState = true;
    d.installed = {kSeedlessPkg};
    const std::vector<Seed> seeds = {{kSeedlessPkg, {F("1A2B-3C4D", "Roms/Nintendo DS"), F("primary", "ROMs/nds")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    ASSERT_EQ(1u, r.size());
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ("2 folder(s)", r[0].note);   // read back as written
    EXPECT_EQ(std::string(kEmptyPrefs).substr(0, std::string(kEmptyPrefs).size() - 7)
                  + "    <set name=\"folders\">\n        <string>" + kCardNds + "</string>\n        <string>" + kTree
                  + "primary%3AROMs%2Fnds</string>\n    </set>\n</map>\n",
              d.files[kSeedlessFile]);
    EXPECT_EQ(1u, d.granted.count(std::string(kSeedlessPkg) + "|" + kCardNds));   // it lists only what it may read
    EXPECT_EQ(1u, d.granted.count(std::string(kSeedlessPkg) + "|" + kTree + "primary%3AROMs%2Fnds"));
    EXPECT_TRUE(d.backups.empty());   // nothing was there to keep
    // Again: unchanged, nothing asked.
    const std::string was = d.files[kSeedlessFile];
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(was, d.files[kSeedlessFile]);
    EXPECT_EQ(1u, d.writes.size());
}

// The owner's real file: their two folders stay exactly as they are; a folder of theirs that is the seeded one is not
// added twice; another NDS folder goes at the end.
TEST(RomSeedSync, SeedlessKeepsTheOwnersFolders) {
    Disk d;
    d.record = true;
    d.grantState = true;
    d.installed = {kSeedlessPkg};
    d.files[kSeedlessFile] = kOwnersLibrary;
    d.granted = {std::string(kSeedlessPkg) + "|" + kCardRoms, std::string(kSeedlessPkg) + "|" + kCardNds};   // picked in the app
    std::vector<Report> r = sync(d.env(), {{kSeedlessPkg, {F("1A2B-3C4D", "Roms/Nintendo DS")}}});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(kOwnersLibrary, d.files[kSeedlessFile]);
    EXPECT_EQ(2u, d.granted.size());   // held already: not asked again
    EXPECT_TRUE(d.writes.empty());
    // Their grants gone (data restored, app reinstalled): the listed folder is given again, the file untouched.
    Disk g;
    g.record = true;
    g.grantState = true;
    g.installed = {kSeedlessPkg};
    g.files[kSeedlessFile] = kOwnersLibrary;
    r = sync(g.env(), {{kSeedlessPkg, {F("1A2B-3C4D", "Roms/Nintendo DS")}}});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(1u, g.granted.count(std::string(kSeedlessPkg) + "|" + kCardNds));
    EXPECT_EQ(kOwnersLibrary, g.files[kSeedlessFile]);
    // A second NDS folder (internal storage): added after theirs, theirs byte for byte in their place.
    r = sync(d.env(), {{kSeedlessPkg, {F("1A2B-3C4D", "Roms/Nintendo DS"), F("primary", "ROMs/nds")}}});
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    const std::string now = d.files[kSeedlessFile];
    const std::string head = kOwnersLibrary.substr(0, kOwnersLibrary.find("\n    </set>"));
    EXPECT_EQ(0u, now.find(head));
    EXPECT_EQ(head + "\n        <string>" + kTree + "primary%3AROMs%2Fnds</string>\n    </set>\n</map>\n", now);
    EXPECT_EQ(kOwnersLibrary, d.backups[kSeedlessPkg]);   // their file kept before Nano's first edit
}

// A data clear (or a reinstall) takes the library and Nano's earlier offer with it: every folder is offered again.
// A folder the user removed in the app while its library file was there stays removed.
TEST(RomSeedSync, SeedlessDataClearedGetsItsFoldersAgainAUserRemovalStays) {
    Disk d;
    d.record = true;
    d.installed = {kSeedlessPkg};
    const std::vector<Seed> seeds = {{kSeedlessPkg, {F("primary", "ROMs/nds")}}};
    sync(d.env(), seeds);
    ASSERT_NE(std::string::npos, d.files[kSeedlessFile].find("ROMs%2Fnds"));
    // Removed in the app: the set is empty, the file stays. Not added back.
    d.files[kSeedlessFile] = prefsWith("    <set name=\"folders\" />\n");
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(prefsWith("    <set name=\"folders\" />\n"), d.files[kSeedlessFile]);
    // Data cleared: no file. Made again with the folder.
    d.files.erase(kSeedlessFile);
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_NE(std::string::npos, d.files[kSeedlessFile].find("ROMs%2Fnds"));
}

// Never while it runs (it writes its in-memory library back), and never over a file that cannot be read.
TEST(RomSeedSync, SeedlessRunningOrUnreadableIsLeftAlone) {
    Disk d;
    d.installed = {kSeedlessPkg};
    d.running = {kSeedlessPkg};
    const std::vector<Seed> seeds = {{kSeedlessPkg, {F("primary", "ROMs/nds")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ("running", r[0].note);
    EXPECT_TRUE(d.files.empty());
    EXPECT_TRUE(d.granted.empty());
    d.running.clear();
    d.unreadable.insert(kSeedlessFile);
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(kNoSettingsYet, r[0].note);
    EXPECT_TRUE(d.files.empty());
    // Without a way to tell "not there" from "not readable" nothing is made either.
    Disk n;
    n.knowsAbsent = false;
    n.installed = {kSeedlessPkg};
    r = sync(n.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_TRUE(n.files.empty());
    // Made between the read and the write (the app started and saved): the write refuses.
    Disk m;
    m.installed = {kSeedlessPkg};
    Env e = m.env();
    auto realRead = e.read;
    e.read = [&](const std::string& p, bool sh, std::string* out) {
        const bool ok = realRead(p, sh, out);
        if (!ok && p == kSeedlessFile) m.files[kSeedlessFile] = prefsWith("    <set name=\"folders\" />\n");
        return ok;
    };
    e.absent = [](const std::string&, bool) { return true; };
    r = sync(e, seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ("write failed", r[0].note);
    EXPECT_EQ(prefsWith("    <set name=\"folders\" />\n"), m.files[kSeedlessFile]);
}

// Owner (2026-12-16): "yabasanshiro's game library is not preseeded". Its folder setting gets the Saturn folders
// (plain paths: it has All files access), its version note first so its first start keeps them.
TEST(RomSeedSync, YabaNeverOpenedGetsItsFoldersAndItsVersionNote) {
    Disk d;
    d.record = true;
    d.installed = {kYaba2Pkg};
    const std::vector<Seed> seeds = {{kYaba2Pkg, {F("1A2B-3C4D", "Roms/Sega Saturn"), F("primary", "ROMs/saturn")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    ASSERT_EQ(1u, r.size());
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(std::string(kEmptyPrefs).substr(0, std::string(kEmptyPrefs).size() - 7)
                  + "    <string name=\"pref_game_directory\">/storage/1A2B-3C4D/Roms/Sega Saturn;/storage/emulated/0/ROMs/saturn;</string>\n</map>\n",
              d.files[kYabaFile]);
    EXPECT_EQ(std::string(kEmptyPrefs).substr(0, std::string(kEmptyPrefs).size() - 7)
                  + "    <int name=\"last_version_code\" value=\"372\" />\n</map>\n",
              d.files[kYabaNote]);
    EXPECT_EQ((std::vector<std::string>{kYabaNote, kYabaFile}), d.writes);   // the note first
    EXPECT_TRUE(d.granted.empty());   // plain paths: no grant
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(2u, d.writes.size());
}

// The settings the app (or Nano's BIOS setup) wrote: every other setting and the user's folders stay; the version
// note is left as the app wrote it; the file is kept once before Nano's first edit.
TEST(RomSeedSync, YabaKeepsTheUsersFoldersAndSettings) {
    Disk d;
    d.record = true;
    d.installed = {kYaba2Pkg};
    const std::string other = "    <string name=\"pref_bios_type\">file</string>\n    <string name=\"pref_bios_selected\">mpr-17933.bin</string>\n";
    const std::string mine = "/storage/emulated/0/My Saturn;";
    const std::string was = prefsWith(other + "    <string name=\"pref_game_directory\">" + mine + "</string>\n");
    d.files[kYabaFile] = was;
    const std::string note = prefsWith("    <int name=\"last_version_code\" value=\"372\" />\n");
    d.files[kYabaNote] = note;
    const std::vector<Seed> seeds = {{kYaba2Pkg, {F("primary", "ROMs/saturn")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(prefsWith(other + "    <string name=\"pref_game_directory\">" + mine + "/storage/emulated/0/ROMs/saturn;</string>\n"),
              d.files[kYabaFile]);
    EXPECT_EQ(note, d.files[kYabaNote]);
    EXPECT_EQ(was, d.backups[kYaba2Pkg]);
    // The user takes Nano's folder out in the app: not added back.
    d.files[kYabaFile] = was;
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome);
    EXPECT_EQ(was, d.files[kYabaFile]);
}

// Settings there (Nano's BIOS setup ran first) but no version note: the note is written first; if it cannot be,
// nothing is (the app's first start would reset the folders with every other setting).
TEST(RomSeedSync, YabaWithoutItsVersionNoteGetsItFirstOrNothing) {
    Disk d;
    d.installed = {kYaba2Pkg};
    const std::string bios = prefsWith("    <string name=\"pref_bios_type\">file</string>\n");
    d.files[kYabaFile] = bios;
    d.failWriteAt.insert(kYabaNote);
    const std::vector<Seed> seeds = {{kYaba2Pkg, {F("primary", "ROMs/saturn")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ("version note not written", r[0].note);
    EXPECT_EQ(bios, d.files[kYabaFile]);
    EXPECT_EQ(0u, d.files.count(kYabaNote));
    // A note of 0 is set; a note that cannot be read is not written over (and the folders wait).
    d.failWriteAt.clear();
    d.files[kYabaNote] = prefsWith("    <int name=\"last_version_code\" value=\"0\" />\n");
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(prefsWith("    <int name=\"last_version_code\" value=\"372\" />\n"), d.files[kYabaNote]);
    Disk u;
    u.installed = {kYaba2Pkg};
    u.files[kYabaFile] = bios;
    u.unreadable.insert(kYabaNote);
    r = sync(u.env(), seeds);
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(bios, u.files[kYabaFile]);
}

// Never while YabaSanshiro 2 runs: neither its settings nor its note.
TEST(RomSeedSync, YabaRunningIsLeftAlone) {
    Disk d;
    d.installed = {kYaba2Pkg};
    d.running = {kYaba2Pkg};
    std::vector<Report> r = sync(d.env(), {{kYaba2Pkg, {F("primary", "ROMs/saturn")}}});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ("running", r[0].note);
    EXPECT_TRUE(d.files.empty());
}

// The plan gives YabaSanshiro 2 the Saturn folders as any other emulator of the system: ES-DE's ROM folder first.
TEST(RomSeedPlan, YabaGetsTheSaturnFolders) {
    auto mounted = [](const std::string&) { return true; };
    auto exists = [](const std::string&) { return true; };
    const std::vector<Seed> seeds =
        plan("/storage/1A2B-3C4D/Roms",
             {{"saturn", kRetroarchPkg, {"/storage/emulated/0/ROMs/saturn", "/storage/1A2B-3C4D/Roms/Sega Saturn"}, ""},
              {"saturn", kYaba2Pkg, {"/storage/emulated/0/ROMs/saturn", "/storage/1A2B-3C4D/Roms/Sega Saturn"}, ""}},
             mounted, exists);
    const Seed* y = nullptr;
    for (const auto& sd : seeds)
        if (sd.pkg == kYaba2Pkg) y = &sd;
    ASSERT_NE(nullptr, y);
    ASSERT_EQ(2u, y->folders.size());
    EXPECT_EQ("1A2B-3C4D", y->folders[0].volume);
    EXPECT_EQ("Roms/Sega Saturn", y->folders[0].rel);
}

// ---- PR 160 round six ----

// The app's data was cleared (or it was installed again) and the app, or a first-run hook, made its settings
// file before Nano looked: it holds no folder setting and no grant, so the folders are offered again. A list
// the user emptied keeps the setting, and stays empty; so does one while a folder is still granted.
TEST(RomSeedSync, SettingsAnAppMadeAfreshGetTheFoldersAgain) {
    Disk d;
    d.record = true;
    d.grantState = true;
    d.installed = {"com.armsx2"};
    d.files[kArmsx2File] = prefsWith("");
    const std::vector<Seed> seeds = {twoSeeds()[0]};
    std::vector<Report> r = sync(d.env(), seeds);
    ASSERT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    const std::string fresh = prefsWith("    <boolean name=\"setupComplete\" value=\"true\" />\n");
    // The setting gone, the grant still held: not a new app; nothing is offered.
    d.files[kArmsx2File] = fresh;
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(fresh, d.files[kArmsx2File]);
    // The user emptied the list: it stays so, granted or not.
    d.granted.clear();
    const std::string emptied = prefsWith("    <string name=\"romsDirs\">[]</string>\n");
    d.files[kArmsx2File] = emptied;
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(emptied, d.files[kArmsx2File]);
    // Data cleared: no setting, no grant.
    d.files[kArmsx2File] = fresh;
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_NE(std::string::npos, d.files[kArmsx2File].find("Sony%20Playstation%202"));
    EXPECT_NE(std::string::npos, d.files[kArmsx2File].find("setupComplete"));
    EXPECT_EQ(1u, d.granted.count("com.armsx2|" + kPs2));
}

// YabaSanshiro 2's data cleared, and Nano's BIOS setup wrote its settings first: the folders come back. The list
// emptied in the app ("") stays empty.
TEST(RomSeedSync, YabaSettingsMadeByTheBiosSetupGetTheFoldersAgain) {
    Disk d;
    d.record = true;
    d.installed = {kYaba2Pkg};
    const std::vector<Seed> seeds = {{kYaba2Pkg, {F("primary", "ROMs/saturn")}}};
    std::vector<Report> r = sync(d.env(), seeds);
    ASSERT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    const std::string emptied = prefsWith("    <string name=\"pref_game_directory\"></string>\n");
    d.files[kYabaFile] = emptied;
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(emptied, d.files[kYabaFile]);
    d.files[kYabaFile] = prefsWith("    <string name=\"pref_bios_type\">file</string>\n");
    r = sync(d.env(), seeds);
    EXPECT_EQ((int)Outcome::kSeeded, (int)r[0].outcome) << r[0].note;
    EXPECT_NE(std::string::npos, d.files[kYabaFile].find("/storage/emulated/0/ROMs/saturn;"));
    EXPECT_NE(std::string::npos, d.files[kYabaFile].find("pref_bios_type"));
}

// A byte order mark before the first section (an editor on a PC adds one): the section is found, never written a
// second time, which would override the user's folders.
TEST(RomSeedWriters, AByteOrderMarkHidesNoSection) {
    const std::string bom = "\xEF\xBB\xBF";
    EXPECT_EQ(bom + "[General]\nISOPath0 = " + kGc + "\nISOPath1 = " + kWii + "\nISOPaths = 2\n",
              merged(mergeDolphin, bom + "[General]\nISOPath0 = " + kGc + "\nISOPaths = 1\n", {kGc, kWii}, Result::kMerged));
    merged(mergeFlycast, bom + "[config]\nDreamcast.ContentPath = /storage/emulated/0/Mine\n", {"/storage/emulated/0/ROMs/dc"},
           Result::kUnchanged);
}

// Android writes no comment in a settings file; one that has some was edited by hand and is left alone.
TEST(RomSeedWriters, ASettingsFileWithACommentIsLeftAlone) {
    merged(mergeArmsx2, prefsWith("    <!-- <string name=\"romsDirs\">[]</string> -->\n"), {kPs2}, Result::kSkip);
}

// A folder name that is no UTF-8 (a card written by an old system) never goes into an emulator's settings.
TEST(RomSeedFolders, ANameThatIsNotUtf8IsRefused) {
    Folder f;
    EXPECT_TRUE(folderOf("/sdcard/Roms/Pok\xC3\xA9mon", &f));
    EXPECT_TRUE(folderOf("/sdcard/Roms/\xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0", &f));
    EXPECT_TRUE(folderOf("/sdcard/Roms/\xF0\x9F\x8E\xAE", &f));
    for (const char* p : {"/sdcard/Roms/Pok\xE9mon", "/sdcard/Roms/x\xC3", "/sdcard/Roms/\xC0\xAF", "/sdcard/Roms/\xE0\x80\xAF",
                          "/sdcard/Roms/\xED\xA0\x80", "/sdcard/Roms/\xF5\x80\x80\x80", "/sdcard/\x80/x"})
        EXPECT_FALSE(folderOf(p, &f)) << p;
}

// Long runs of '/' and '&' cost no more than their length.
TEST(RomSeedFolders, LongRunsAreReadInOneGo) {
    const std::string slashes(300000, '/');
    EXPECT_EQ("primary:roms", sameFolderKey(std::string(kTree) + "primary%3A" + slashes + "Roms" + slashes));
    EXPECT_EQ("primary:", sameFolderKey(std::string(kTree) + "primary%3A" + slashes));
    merged(mergeAzahar, prefsWith("    <string name=\"game_path\">" + std::string(300000, '&') + "</string>\n"), {kPs2},
           Result::kUnchanged);
}

// ES-DE's other systems of the same emulators.
TEST(RomSeedSeeders, JapaneseSaturnAndTriforce) {
    EXPECT_EQ((std::vector<std::string>{kRetroarchPkg, kYaba2Pkg}), seedersFor({"saturnjp"}, kRetroarchPkg, true));
    EXPECT_EQ((std::vector<std::string>{"org.dolphinemu.dolphinemu"}), seedersFor({"triforce"}, "", false));
}

// A system whose folder is the ROMs folder itself: RetroArch starts there, never in the folder above it.
TEST(RomSeedPlan, RetroArchGetsARomsFolderThatIsASystemsOwn) {
    const std::vector<Seed> seeds =
        planFor("/storage/emulated/0/Games/Roms", {{"psx", kRetroarchPkg, {"/storage/emulated/0/Games/Roms"}}});
    const Seed* ra = seedOf(seeds, kRetroarchPkg);
    ASSERT_NE(nullptr, ra);
    ASSERT_EQ(1u, ra->folders.size());
    EXPECT_EQ("Games/Roms", ra->folders[0].rel);
}

// Nano's record could not be written (storage full): the run is not done, and the next one writes the record
// without touching the file again. Until then a folder the user removes would come back at the next start.
TEST(RomSeedSync, AFolderNotRecordedIsNotDone) {
    Disk d;
    d.record = d.grantState = true;
    d.failRecord = true;
    d.installed = {"com.armsx2"};
    d.files[kArmsx2File] = prefsWith("");
    std::vector<Report> r = sync(d.env(), {twoSeeds()[0]});
    ASSERT_EQ(1u, r.size());
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(kNotRecorded, r[0].note);
    EXPECT_FALSE(allSettled(r, {"com.armsx2"}));
    EXPECT_FALSE(allSettled(r, {}));   // no player: held open all the same
    const std::string seeded = d.files[kArmsx2File];
    EXPECT_NE(prefsWith(""), seeded);
    // Still full: the folder is listed, only the record is missing.
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(kNotRecorded, r[0].note);
    d.failRecord = false;
    r = sync(d.env(), {twoSeeds()[0]});
    EXPECT_EQ((int)Outcome::kUnchanged, (int)r[0].outcome) << r[0].note;
    EXPECT_EQ(1u, d.offeredKeys["com.armsx2"].size());
    EXPECT_EQ(seeded, d.files[kArmsx2File]);
    EXPECT_EQ(1u, d.writes.size());
}

// The same for M64Plus FZ, whose library waits for the record.
TEST(RomSeedSync, M64PlusWaitsForNanosRecord) {
    Disk d;
    d.record = d.grantState = true;
    d.failRecord = true;
    d.installed = {kM64Pkg};
    const Seed m64{kM64Pkg, {F("primary", "ROMs/n64")}};
    int runs = 0;
    Env e = d.env();
    e.library = [&](const Seed&) { runs++; return Report(); };
    std::vector<Report> r = sync(e, {m64});
    ASSERT_EQ(1u, r.size());
    EXPECT_EQ((int)Outcome::kLater, (int)r[0].outcome);
    EXPECT_EQ(kNotRecorded, r[0].note);
    EXPECT_EQ(0, runs);
    d.failRecord = false;
    r = sync(e, {m64});
    EXPECT_TRUE(allSettled(r));
    EXPECT_EQ(1, runs);
    EXPECT_EQ(1u, d.offeredKeys[kM64Pkg].size());
}
