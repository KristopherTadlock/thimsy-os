// The microSD move's source allowlist (audit H4) and the emulator settings parsers it reads.

#include <gtest/gtest.h>

#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <string>
#include <vector>

#include "NanoAppFiles.h"
#include "nano_test_fs.h"

using namespace android;
using nanotest::TempDir;

namespace {

std::string realDir(const TempDir& t) {
  char buf[PATH_MAX];
  return realpath(t.path().c_str(), buf) ? std::string(buf) : t.path();
}

void mkdirs(const std::string& p) {
  for (size_t i = 1; i <= p.size(); i++)
    if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0755);
}

}  // namespace

// ---- H4: where a move may take an emulator's files from ----

TEST(SdSourceRoot, RefusesSystemFoldersTheOldCheckLetThrough) {
  // sdTooBroad alone accepted these (the audit's sdmove_check); the allowlist must not.
  for (const char* p : {"/data/system", "/data/misc/wifi", "/data/app", "/data/system/users/0", "/data",
                        "/data/data/com.android.providers.contacts", "/data/data/com.android.providers.contacts/databases",
                        "/system/etc", "/", "/proc/self"}) {
    EXPECT_EQ("", sdSourceRoot(p, "com.flycast.emulator")) << p;
  }
}

TEST(SdSourceRoot, RefusesAnotherAppsFolders) {
  EXPECT_EQ("", sdSourceRoot("/data/data/org.ppsspp.ppsspp/files", "com.flycast.emulator"));
  EXPECT_EQ("", sdSourceRoot("/data/user/0/org.ppsspp.ppsspp/files", "com.flycast.emulator"));
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0/Android/data/org.ppsspp.ppsspp/files", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/data/media/0/Android/obb/com.armsx2", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/data/media/0/Android/data", "com.armsx2"));
  // No package named: another app's folder is refused.
  EXPECT_EQ("", sdSourceRoot("/data/data/com.flycast.emulator/files", ""));
}

TEST(SdSourceRoot, RefusesARootItselfAndDotDot) {
  EXPECT_EQ("", sdSourceRoot("/data/media/0", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/mnt/media_rw/1234-ABCD", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/data/data/com.armsx2", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/data/media/0/../../system", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0/Flycast/../../../data/system", "com.flycast.emulator"));
  EXPECT_EQ("", sdSourceRoot("relative/path", "com.armsx2"));
}

// Every spelling an emulator's settings use for shared storage, a card or its app folder.
TEST(SdSourceRoot, AcceptsEverySpellingOfSharedStorageAndCards) {
  const char* pkg = "com.flycast.emulator";
  EXPECT_EQ("/data/media/0", sdSourceRoot("/storage/emulated/0/Flycast", pkg));
  EXPECT_EQ("/data/media/0", sdSourceRoot("/sdcard/Flycast", pkg));
  EXPECT_EQ("/data/media/0", sdSourceRoot("/storage/self/primary/Flycast", pkg));
  EXPECT_EQ("/data/media/0", sdSourceRoot("/data/media/0/Flycast", pkg));
  EXPECT_EQ("/data/media/0", sdSourceRoot("/storage/emulated/0/Flycast/", pkg));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD", sdSourceRoot("/storage/1234-ABCD/Flycast", pkg));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD", sdSourceRoot("/mnt/media_rw/1234-ABCD/Flycast", pkg));
  EXPECT_EQ("/data/data/com.flycast.emulator", sdSourceRoot("/data/user/0/com.flycast.emulator/files", pkg));
  EXPECT_EQ("/data/data/com.flycast.emulator", sdSourceRoot("/data/data/com.flycast.emulator/files", pkg));
  EXPECT_EQ("/data/media/0/Android/data/com.flycast.emulator",
            sdSourceRoot("/storage/emulated/0/Android/data/com.flycast.emulator/files", pkg));
  EXPECT_EQ("/data/media/0/Android/data/com.flycast.emulator",
            sdSourceRoot("/sdcard/Android/data/com.flycast.emulator/files/data", pkg));
}

// What the emulators' settings give today, untouched, and the paths emuMoveStart builds from
// them (rawStoragePath of the folder or one of its parts): all still accepted.
TEST(SdSourceRoot, AcceptsTodaysDefaultSourcesOfEveryEmulator) {
  struct Case { std::string src; const char* pkg; };
  bool internal = false, chosen = false;
  const Case cases[] = {
      {flycastHomeFrom(""), "com.flycast.emulator"},                                         // Flycast, unset
      {flycastHomeFrom("<map><string name=\"home_directory\">/storage/emulated/0/Flycast/</string></map>") + "/emu.cfg",
       "com.flycast.emulator"},
      {mupenDataDirFrom("", &internal) + "/GameData", "org.mupen64plusae.v3.fzurita"},        // M64Plus FZ, unset
      {"/data/data/org.mupen64plusae.v3.fzurita/files/GameData", "org.mupen64plusae.v3.fzurita"},   // internal
      {mupenDataDirFrom("<map><string name=\"gameDataStoragePath\">file:///storage/emulated/0/My%20N64</string></map>",
                        &internal) + "/GameData", "org.mupen64plusae.v3.fzurita"},
      {armsx2SystemDirFrom("<map />", &chosen), "com.armsx2"},                                 // ARMSX2, unset
      {armsx2SystemDirFrom("<map><string name=\"systemDir\">/storage/1234-ABCD/ARMSX2</string></map>", &chosen), "com.armsx2"},
      {scummvmSavePath(""), "org.scummvm.scummvm"},                                           // ScummVM, unset
      {scummvmSavePath("[scummvm]\nsavepath=/sdcard/ScummVM/Saves\n"), "org.scummvm.scummvm"},
      {appdef::kVita3kDefPref, "org.vita3k.emulator"},                                         // Vita3K, unset
      {vita3kPrefPath("pref-path: /storage/emulated/0/vita/\n"), "org.vita3k.emulator"},
  };
  for (const auto& c : cases) {
    ASSERT_FALSE(c.src.empty());
    EXPECT_NE("", sdSourceRoot(c.src, c.pkg)) << c.src;
    EXPECT_FALSE(sdTooBroad(c.src, false)) << c.src;
  }
}

TEST(SdSourceRoot, AcceptsNamesPeopleGiveFolders) {
  EXPECT_EQ("/data/media/0", sdSourceRoot("/storage/emulated/0/Bob's Games/Flycast", "com.flycast.emulator"));
  EXPECT_EQ("/data/media/0", sdSourceRoot("/sdcard/Emus & Saves (old)/Flycast", "com.flycast.emulator"));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD", sdSourceRoot("/storage/1234-ABCD/Kid's (2) & co/ARMSX2", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0/a\nb", "com.armsx2"));
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0/a\tb", "com.armsx2"));
}

TEST(SdSourceRoot, CardAppFoldersAsInternalOnes) {
  const char* pkg = "com.armsx2";
  EXPECT_EQ("/mnt/media_rw/1234-ABCD/Android/data/com.armsx2",
            sdSourceRoot("/storage/1234-ABCD/Android/data/com.armsx2/files", pkg));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD/android/DATA/com.armsx2",
            sdSourceRoot("/mnt/media_rw/1234-ABCD/android/DATA/com.armsx2/files", pkg));   // FAT: any case
  EXPECT_EQ("", sdSourceRoot("/storage/1234-ABCD/Android/data/org.ppsspp.ppsspp/files", pkg));
  EXPECT_EQ("", sdSourceRoot("/storage/1234-ABCD/ANDROID/Data/org.ppsspp.ppsspp/files", pkg));
  EXPECT_EQ("", sdSourceRoot("/storage/1234-ABCD/Android/data/com.armsx2", pkg));   // its folder itself
  EXPECT_EQ("", sdSourceRoot("/storage/1234-ABCD/Android/data", pkg));
  EXPECT_EQ("", sdSourceRoot("/storage/1234-ABCD/Android/obb/com.armsx2", pkg));
  EXPECT_EQ("", sdSourceRoot("/storage/1234-ABCD/android/OBB", pkg));
  EXPECT_EQ("", sdSourceRoot("/storage/1234-ABCD/Android/data/com.armsx2/files", ""));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD", sdSourceRoot("/storage/1234-ABCD/Android Games/x", pkg));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD", sdSourceRoot("/storage/1234-ABCD/Android/media/x", pkg));
}

TEST(SdSourceRoot, ResolvesLinksBeforeChecking) {
  TempDir t("srcroot");
  const std::string root = realDir(t);
  mkdirs(root + "/data/media/0/Emu/saves");
  mkdirs(root + "/data/system/secret");
  ASSERT_EQ(0, symlink((root + "/data/system").c_str(), (root + "/data/media/0/Link").c_str()));
  ASSERT_EQ(0, symlink((root + "/data/system").c_str(), (root + "/data/media/0/Emu/inner").c_str()));
  EXPECT_EQ(root + "/data/media/0", sdSourceRoot(root + "/data/media/0/Emu", "com.armsx2", root));
  EXPECT_EQ(root + "/data/media/0", sdSourceRoot(root + "/data/media/0/Emu/saves", "com.armsx2", root));
  EXPECT_EQ("", sdSourceRoot(root + "/data/media/0/Link", "com.armsx2", root));
  EXPECT_EQ("", sdSourceRoot(root + "/data/media/0/Link/secret", "com.armsx2", root));
  EXPECT_EQ("", sdSourceRoot(root + "/data/media/0/Emu/inner/not-there-yet", "com.armsx2", root));
}

TEST(SdTooBroad, StorageRootsAndStandardFolders) {
  EXPECT_TRUE(sdTooBroad("/storage/emulated/0", false));
  EXPECT_TRUE(sdTooBroad("/sdcard", false));
  EXPECT_TRUE(sdTooBroad("/storage/emulated/0/DCIM", false));
  EXPECT_TRUE(sdTooBroad("/storage/1234-ABCD/ROMs", false));
  EXPECT_TRUE(sdTooBroad("/storage/emulated/0/Android/data", false));
  EXPECT_TRUE(sdTooBroad("/storage/emulated/0/ES-DE", false));
  EXPECT_FALSE(sdTooBroad("/storage/emulated/0/ES-DE", true));
  EXPECT_TRUE(sdTooBroad("/data", false));
  EXPECT_FALSE(sdTooBroad("/storage/emulated/0/RetroArch", false));
}

// ES-DE's media folder is typed by hand, and internal storage takes "android/data" for Android/data: moved
// to the card, every app's files would go with it.
TEST(SdTooBroad, FolderNamesInAnyCase) {
  EXPECT_TRUE(sdTooBroad("/storage/emulated/0/android/data", false));
  EXPECT_TRUE(sdTooBroad("/storage/emulated/0/ANDROID/Obb/", false));
  EXPECT_TRUE(sdTooBroad("/storage/1234-ABCD/android/media", false));
  EXPECT_TRUE(sdTooBroad("/storage/emulated/0/nano backup", false));
  EXPECT_TRUE(sdTooBroad("/storage/emulated/0/es-de", false));
  EXPECT_FALSE(sdTooBroad("/storage/emulated/0/es-de", true));
  EXPECT_FALSE(sdTooBroad("/storage/emulated/0/es-de/downloaded_media", false));
  EXPECT_FALSE(sdTooBroad("/storage/emulated/0/Covers/android/art", false));
}

TEST(SdSourceRoot, InternalAppFoldersInAnyCase) {
  const char* pkg = "com.armsx2";
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0/android/data", pkg));
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0/android/data/org.ppsspp.ppsspp/files", pkg));
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0/ANDROID/obb/com.armsx2", pkg));
  EXPECT_EQ("", sdSourceRoot("/storage/emulated/0/Android/data/com.armsx2", pkg));   // its folder itself
  EXPECT_EQ("/data/media/0/android/data/com.armsx2", sdSourceRoot("/storage/emulated/0/android/data/com.armsx2/files", pkg));
  EXPECT_EQ("/data/media/0", sdSourceRoot("/storage/emulated/0/Android Games/x", pkg));
}

TEST(SdCanon, MapsAppSpellings) {
  EXPECT_EQ("/data/media/0/x", sdCanon("/storage/emulated/0/x"));
  EXPECT_EQ("/data/media/0/x", sdCanon("/sdcard/x/"));
  EXPECT_EQ("/data/media/0", sdCanon("/storage/self/primary"));
  EXPECT_EQ("/mnt/media_rw/AB12-CD34/x", sdCanon("/storage/AB12-CD34/x"));
  EXPECT_EQ("/data/data/pkg/files", sdCanon("/data/user/0/pkg/files"));
  EXPECT_EQ("/data/media/10/x", sdCanon("/storage/emulated/10/x"));
}

// ---- the parsers ----

TEST(Parsers, Flycast) {
  EXPECT_EQ(appdef::kFlycastDefHome, flycastHomeFrom(""));
  EXPECT_EQ("/storage/emulated/0/Flycast",
            flycastHomeFrom("<map><string name=\"home_directory\">/storage/emulated/0/Flycast/</string></map>"));
  EXPECT_EQ("", flycastHomeFrom("<map><string name=\"home_directory\">content://x</string></map>"));
  EXPECT_EQ("", flycastHomeFrom("<map><string name=\"home_directory\"></string></map>"));
  // Android writes the & of a folder's name as &amp;: taken as it stands, the home is a folder that is not
  // there, so the move to the card leaves Flycast out and a BIOS goes where Flycast does not look.
  EXPECT_EQ("/storage/emulated/0/Games & Saves",
            flycastHomeFrom("<map><string name=\"home_directory\">/storage/emulated/0/Games &amp; Saves/</string></map>"));
  // Cut short: not known, and not the rest of the file.
  EXPECT_EQ("", flycastHomeFrom("<map><string name=\"home_directory\">/storage/emulated/0/Fly"));
}

TEST(Parsers, Mupen) {
  bool internal = true;
  EXPECT_EQ(appdef::kMupenDefDir, mupenDataDirFrom("", &internal));
  EXPECT_FALSE(internal);
  EXPECT_EQ("", mupenDataDirFrom("<map><string name=\"gameDataStorageType\">internal</string></map>", &internal));
  EXPECT_TRUE(internal);
  EXPECT_EQ("/storage/emulated/0/My N64",
            mupenDataDirFrom("<map><string name=\"gameDataStoragePath\">file:///storage/emulated/0/My%20N64/</string></map>", &internal));
  EXPECT_EQ("", mupenDataDirFrom("<map><string name=\"gameDataStoragePath\">content://tree/x</string></map>", &internal));
  EXPECT_EQ("file:///storage/1234-ABCD/emulator_config/m64plus%20x", sdFileUri("/storage/1234-ABCD/emulator_config/m64plus x"));
  EXPECT_EQ("/a b/c%", sdUriDecode("/a%20b/c%"));
}

TEST(Parsers, Armsx2) {
  bool chosen = true;
  EXPECT_EQ(appdef::kArmsx2DefDir, armsx2SystemDirFrom("<map />", &chosen));
  EXPECT_FALSE(chosen);
  EXPECT_EQ("/storage/emulated/0/ARMSX2",
            armsx2SystemDirFrom("<map><string name=\"systemDir\">/sdcard/ARMSX2/</string></map>", &chosen));
  EXPECT_TRUE(chosen);
}

TEST(Parsers, Ppsspp) {
  bool set = false;
  EXPECT_EQ("/storage/emulated/0/PSP", ppssppMemstickFrom("/storage/emulated/0/PSP/\n", &set));
  EXPECT_TRUE(set);
  EXPECT_EQ("", ppssppMemstickFrom("content://com.android.externalstorage.documents/tree/x\n", &set));
  EXPECT_TRUE(set);
  EXPECT_EQ("", ppssppMemstickFrom(" \n", &set));
  EXPECT_FALSE(set);
}

TEST(Parsers, Vita3k) {
  EXPECT_EQ("", vita3kPrefPath("modules-mode: 0\n"));
  EXPECT_EQ("/storage/emulated/0/vita", vita3kPrefPath("a: 1\npref-path: /sdcard/vita/\nb: 2\n"));
  EXPECT_EQ("a: 1\npref-path: /x/\n", vita3kSetPrefPath("a: 1\npref-path: /old/\n", "/x"));
  EXPECT_EQ("a: 1\npref-path: /x/\n...\n", vita3kSetPrefPath("a: 1\n...\n", "/x"));
  EXPECT_EQ("a: 1\npref-path: /x/\n", vita3kSetPrefPath("a: 1", "/x"));
}

TEST(Parsers, Scummvm) {
  EXPECT_EQ(appdef::kScummvmDefSaves, scummvmSavePath(""));
  EXPECT_EQ(appdef::kScummvmDefSaves, scummvmSavePath("[monkey]\nsavepath=/x\n"));
  EXPECT_EQ("/storage/emulated/0/saves", scummvmSavePath("[ScummVM]\n SavePath = \"/sdcard/saves/\"\n"));
  EXPECT_EQ("", scummvmSavePath("[scummvm]\nsavepath=/saf/tree/x\n"));
  const std::string out = scummvmSetSavePath("[scummvm]\nsavepath=/old\n[monkey]\nsavepath=/old/monkey\n[other]\nsavepath=/elsewhere\n",
                                             "/old", "/new");
  EXPECT_EQ("[scummvm]\nsavepath=/new\n[monkey]\nsavepath=/new/monkey\n[other]\nsavepath=/elsewhere\n", out);
  EXPECT_EQ("[scummvm]\nsavepath=/new\n[g]\nx=1\n", scummvmSetSavePath("[g]\nx=1\n", "/old", "/new"));
}

TEST(Parsers, Azahar) {
  std::string uri;
  EXPECT_EQ("", azaharDir("", &uri));
  const std::string set = azaharTreeUri("1234-ABCD", "emulator_config/azahar");
  EXPECT_EQ("content://com.android.externalstorage.documents/tree/1234-ABCD%3Aemulator_config%2Fazahar", set);
  EXPECT_EQ("/storage/1234-ABCD/emulator_config/azahar",
            azaharDir("<map><string name=\"CITRA_DIRECTORY\">" + set + "</string></map>", &uri));
  EXPECT_EQ("/storage/emulated/0/azahar",
            azaharDir("<map><string name=\"CITRA_DIRECTORY\">" + azaharTreeUri("primary", "azahar") + "</string></map>", &uri));
  EXPECT_EQ("", azaharDir("<map><string name=\"CITRA_DIRECTORY\">content://other/tree/x</string></map>", &uri));
}

TEST(Parsers, PrefsText) {
  EXPECT_EQ("a<b>&\"'", sdPrefsGet("<map><string name=\"k\">a&lt;b&gt;&amp;&quot;&apos;</string></map>", "k"));
  EXPECT_EQ("&lt;", sdPrefsGet("<map><string name=\"k\">&amp;lt;</string></map>", "k"));
  std::string p;
  ASSERT_TRUE(sdPrefsSet(&p, "k", "a&b"));
  EXPECT_EQ("a&b", sdPrefsGet(p, "k"));
  ASSERT_TRUE(sdPrefsSet(&p, "k", "c"));
  EXPECT_EQ("c", sdPrefsGet(p, "k"));
  std::string e = "<map />";
  ASSERT_TRUE(sdPrefsSet(&e, "x", "1"));
  EXPECT_EQ("1", sdPrefsGet(e, "x"));
  sdPrefsRemove(&e, "x");
  EXPECT_EQ("", sdPrefsGet(e, "x"));
  EXPECT_EQ("/storage/emulated/0/x", sdTrimDir(" '/sdcard/x/' "));
  EXPECT_EQ("/data/data/p/f", sdTrimDir("/data/user/0/p/f"));
}

TEST(Parsers, PrefsInt) {
  EXPECT_EQ(7, sdPrefsGetInt("<map />", "_SaveLocation", 7));
  EXPECT_EQ(1, sdPrefsGetInt("<map>\n    <int name=\"_SaveLocation\" value=\"1\" />\n</map>", "_SaveLocation", 0));
  EXPECT_EQ(-1, sdPrefsGetInt("<map><int name=\"s_1\" value=\"-1\" /></map>", "s_1", 0));
  EXPECT_EQ(0, sdPrefsGetInt("<map><int name=\"_SaveLocation\" value=\"x\" /></map>", "_SaveLocation", 0));
  EXPECT_EQ(0, sdPrefsGetInt("<map><int name=\"_SaveLocationOld\" value=\"2\" /></map>", "_SaveLocation", 0));
  std::string p = "<map />";
  ASSERT_TRUE(sdPrefsSetInt(&p, "_SaveLocation", 2));
  EXPECT_EQ(2, sdPrefsGetInt(p, "_SaveLocation", 0));
  ASSERT_TRUE(sdPrefsSet(&p, "_SaveFolder", "content://x"));
  ASSERT_TRUE(sdPrefsSetInt(&p, "_SaveLocation", 1));
  EXPECT_EQ(1, sdPrefsGetInt(p, "_SaveLocation", 0));
  EXPECT_EQ(std::string::npos, p.find("value=\"2\""));
  EXPECT_EQ("content://x", sdPrefsGet(p, "_SaveFolder"));
  std::string none;
  ASSERT_TRUE(sdPrefsSetInt(&none, "k", 3));
  EXPECT_EQ(3, sdPrefsGetInt(none, "k", 0));
}

// SeedlessDS: _SaveLocation 0 (beside each game, its default), 1 (its app folder), 2 (a picked folder).
TEST(Parsers, SeedlessDs) {
  int loc = -1;
  std::string uri;
  EXPECT_EQ("", seedlessSaveDir("", &loc, &uri));
  EXPECT_EQ(kSeedlessSaveBesideGames, loc);
  EXPECT_EQ("", seedlessSaveDir("<map><int name=\"_SaveLocation\" value=\"0\" /></map>", &loc, &uri));
  EXPECT_EQ(appdef::kSeedlessUserDir,
            seedlessSaveDir("<map><int name=\"_SaveLocation\" value=\"1\" /></map>", &loc, &uri));
  EXPECT_EQ(kSeedlessSaveApp, loc);
  const std::string card = azaharTreeUri("1234-ABCD", "emulator_config/seedlessds");
  const std::string prefs = "<map>\n    <string name=\"_SaveFolder\">" + card +
                            "</string>\n    <int name=\"_SaveLocation\" value=\"2\" />\n</map>\n";
  EXPECT_EQ("/storage/1234-ABCD/emulator_config/seedlessds", seedlessSaveDir(prefs, &loc, &uri));
  EXPECT_EQ(kSeedlessSaveFolder, loc);
  EXPECT_EQ(card, uri);
  EXPECT_EQ("/storage/emulated/0/DS Saves",
            seedlessSaveDir("<map><string name=\"_SaveFolder\">" + azaharTreeUri("primary", "DS Saves") +
                            "</string><int name=\"_SaveLocation\" value=\"2\" /></map>", &loc, &uri));
  // Picked but no folder (or not a storage folder): nothing to move.
  EXPECT_EQ("", seedlessSaveDir("<map><int name=\"_SaveLocation\" value=\"2\" /></map>", &loc, &uri));
  EXPECT_EQ("", seedlessSaveDir("<map><string name=\"_SaveFolder\">content://com.example.docs/tree/1</string>"
                                "<int name=\"_SaveLocation\" value=\"2\" /></map>", &loc, &uri));
}

TEST(SdSourceRoot, AcceptsSeedlessDsFolders) {
  const char* pkg = "com.seedlessds.app";
  for (const char* part : {"/backup", "/savestates"}) {
    const std::string src = std::string(appdef::kSeedlessUserDir) + part;
    EXPECT_EQ("/data/data/com.seedlessds.app", sdSourceRoot(src, pkg)) << src;
    EXPECT_FALSE(sdTooBroad(src, false)) << src;
    EXPECT_EQ("", sdSourceRoot(src, "me.magnum.melondualds")) << src;
  }
  EXPECT_EQ("/data/data/com.seedlessds.app", sdSourceRoot("/data/user/0/com.seedlessds.app/files/SeedlessDS/user/backup", pkg));
  int loc = 0;
  std::string uri;
  const std::string picked = seedlessSaveDir(
      "<map><string name=\"_SaveFolder\">" + azaharTreeUri("primary", "DS Saves") + "</string>"
      "<int name=\"_SaveLocation\" value=\"2\" /></map>", &loc, &uri);
  EXPECT_EQ("/data/media/0", sdSourceRoot(picked, pkg));
  EXPECT_FALSE(sdTooBroad(picked, false));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD", sdSourceRoot("/storage/1234-ABCD/DS Saves", pkg));
}

TEST(SeedlessDs, SavesOnlyFolder) {
  TempDir t("seedless");
  const std::string d = realDir(t);
  auto touch = [](const std::string& p) { FILE* f = fopen(p.c_str(), "w"); if (f) fclose(f); };
  EXPECT_TRUE(seedlessSavesOnly(d));   // empty
  touch(d + "/Mario Kart DS.dsv");
  touch(d + "/Mario Kart DS_0.dss");
  touch(d + "/Mario Kart DS_0.ra");
  touch(d + "/Other.SAV");
  mkdirs(d + "/p-1234567");
  touch(d + "/p-1234567/Mario Kart DS_8.dss");
  mkdirs(d + "/p42");
  EXPECT_TRUE(seedlessSavesOnly(d));
  touch(d + "/p42/game.nds");   // a game in a profile's folder
  EXPECT_FALSE(seedlessSavesOnly(d));
  unlink((d + "/p42/game.nds").c_str());
  mkdirs(d + "/p42/deeper");
  EXPECT_FALSE(seedlessSavesOnly(d));
  rmdir((d + "/p42/deeper").c_str());
  touch(d + "/Mario Kart DS.nds");   // the games' own folder
  EXPECT_FALSE(seedlessSavesOnly(d));
  unlink((d + "/Mario Kart DS.nds").c_str());
  mkdirs(d + "/subfolder");
  EXPECT_FALSE(seedlessSavesOnly(d));
  rmdir((d + "/subfolder").c_str());
  ASSERT_EQ(0, symlink("/etc/passwd", (d + "/link.dsv").c_str()));
  EXPECT_FALSE(seedlessSavesOnly(d));
  unlink((d + "/link.dsv").c_str());
  EXPECT_TRUE(seedlessSavesOnly(d));
  EXPECT_FALSE(seedlessSavesOnly(d + "/not-there"));
}

// Flycast's emu.cfg names folders by full path once one is chosen in its settings; the move rewrites
// the ones in what moved.
TEST(FlycastCfg, PathSettingsFollowTheMove) {
  const std::string home = "/storage/emulated/0/Android/data/com.flycast.emulator/files";
  const std::string card = "/storage/1234-ABCD/emulator_config/flycast";
  const std::string cfg =
      "[config]\n"
      "Dreamcast.ContentPath = /storage/emulated/0/ROMs/dc;" + home + "/roms/\n"
      "Dreamcast.SavestatePath = " + home + "/data/\n"
      "Dreamcast.VMUPath = /sdcard/Android/data/com.flycast.emulator/files/data\n"
      "Dreamcast.BiosPath = \n"
      "Dreamcast.BoxartPath = \"" + home + "/a;b\"\n"
      "rend.Resolution = 960\n"
      "Dreamcast.Broadcast = 4\n";
  const std::string whole = flycastRewriteCfg(cfg, {{home, card}});
  EXPECT_EQ(
      "[config]\n"
      "Dreamcast.ContentPath = /storage/emulated/0/ROMs/dc;" + card + "/roms/\n"
      "Dreamcast.SavestatePath = " + card + "/data/\n"
      "Dreamcast.VMUPath = " + card + "/data\n"
      "Dreamcast.BiosPath = \n"
      "Dreamcast.BoxartPath = \"" + home + "/a;b\"\n"
      "rend.Resolution = 960\n"
      "Dreamcast.Broadcast = 4\n",
      whole);
  // A chosen home moves only its data, mappings and textures.
  const std::string parts = flycastRewriteCfg(cfg, {{home + "/data", card + "/data"}, {home + "/mappings", card + "/mappings"}});
  EXPECT_NE(std::string::npos, parts.find(home + "/roms/"));
  EXPECT_NE(std::string::npos, parts.find("Dreamcast.SavestatePath = " + card + "/data/\n"));
  EXPECT_EQ("rend.Resolution = 960\n", flycastRewriteCfg("rend.Resolution = 960\n", {{home, card}}));
}

// ARMSX2 resolves a relative [Folders] entry against its data folder and keeps its BIOS in its app
// folder (Pcsx2Config.cpp LoadPathFromSettings; native-lib.cpp pins Folders/Bios).
TEST(Armsx2Ini, FoldersFollowTheMoveButTheBiosStays) {
  const std::string from = "/storage/emulated/0/Android/data/com.armsx2/files";
  const std::string to = "/storage/1234-ABCD/emulator_config/armsx2";
  const std::string bios = from + "/bios";
  const std::string ini =
      "[EmuCore]\nSavestates = " + from + "/sstates\n"
      "[Folders]\n"
      "Bios = " + from + "/bios\n"
      "Snapshots = snaps\n"
      "Savestates = " + from + "/sstates\n"
      "MemoryCards = /sdcard/Android/data/com.armsx2/files/memcards\n"
      "Cache = " + from + "/cache\n"
      "Logs = " + from + "/logs\n"
      "Cheats = /storage/emulated/0/PS2/cheats\n"
      "[Hotkeys]\nX = " + from + "/x\n";
  EXPECT_EQ(
      "[EmuCore]\nSavestates = " + from + "/sstates\n"
      "[Folders]\n"
      "Bios = " + bios + "\n"
      "Snapshots = snaps\n"
      "Savestates = " + to + "/sstates\n"
      "MemoryCards = " + to + "/memcards\n"
      "Cache = " + from + "/cache\n"
      "Logs = " + from + "/logs\n"
      "Cheats = /storage/emulated/0/PS2/cheats\n"
      "[Hotkeys]\nX = " + from + "/x\n",
      armsx2RewriteIni(ini, from, to, bios));
  // A relative Bios would look on the card, where no BIOS goes.
  EXPECT_EQ("[Folders]\nBios = " + bios + "\n", armsx2RewriteIni("[Folders]\nBios = bios\n", from, to, bios));
  // A BIOS folder of the user's own stays theirs.
  EXPECT_EQ("[Folders]\nBios = /storage/emulated/0/BIOS\n",
            armsx2RewriteIni("[Folders]\nBios = /storage/emulated/0/BIOS\n", from, to, bios));
}

// ARMSX2's own folder on the card (<card>/Android/data/com.armsx2/files): Android deletes it with the app,
// so the move merges it into emulator_config instead of leaving it there (armsx2cfg-1).
TEST(Armsx2Twin, AppPrivateFolderOnTheCard) {
  const std::string cube = "00000000-0000-0000-0000-000000000001", sd = "/storage/" + cube;
  const std::string tree = "content://com.android.externalstorage.documents/tree/";
  for (const std::string& p : {sd + "/Android/data/com.armsx2/files", sd + "/Android/data/com.armsx2",
                               "/mnt/media_rw/" + cube + "/Android/data/com.armsx2/files/memcards",
                               sd + "/android/DATA/COM.ARMSX2/files",   // FAT: any case
                               "/storage/" + cube + "/Android/data/com.armsx2/files/"})
    EXPECT_TRUE(sdIsAppPrivateFolder(p, sd, "com.armsx2")) << p;
  for (const std::string& p : {sd + "/emulator_config/armsx2", sd + "/Android/data/com.armsx22/files",
                               sd + "/Android/data/org.ppsspp.ppsspp/files", sd + "/Android/data/com.armsx2.evil",
                               sd + "/Android/obb/com.armsx2", sd + "/Android/data", sd,
                               std::string("/storage/emulated/0/Android/data/com.armsx2/files"),   // internal storage: not this card
                               std::string("/storage/5E6F-7A8B/Android/data/com.armsx2/files"),    // another card
                               std::string()})
    EXPECT_FALSE(sdIsAppPrivateFolder(p, sd, "com.armsx2")) << p;
  EXPECT_FALSE(sdIsAppPrivateFolder(sd + "/Android/data/com.armsx2/files", sd, ""));
  // sdCardPlace still says "left on the card" for it: only the move's ARMSX2 block treats it otherwise.
  EXPECT_EQ(kSdLeftOnCard, sdCardPlace(sd + "/Android/data/com.armsx2/files", sd));
  (void)tree;
}

TEST(Armsx2Twin, ItsFilesAreAllowedAsASource) {
  const std::string cube = "00000000-0000-0000-0000-000000000001";
  EXPECT_EQ("/mnt/media_rw/" + cube + "/Android/data/com.armsx2",
            sdSourceRoot("/storage/" + cube + "/Android/data/com.armsx2/files", "com.armsx2"));
}

TEST(Armsx2Twin, RewriteIniWithResourcesFollowing) {
  const std::string from = "/storage/c/Android/data/com.armsx2/files", to = "/storage/c/emulator_config/armsx2";
  const std::string bios = "/storage/emulated/0/Android/data/com.armsx2/files/bios";
  const std::string ini = "[Folders]\nBios = " + bios + "\nUserResources = " + from + "/resources\nCache = " + from + "/cache\n";
  EXPECT_EQ("[Folders]\nBios = " + bios + "\nUserResources = " + from + "/resources\nCache = " + from + "/cache\n",
            armsx2RewriteIni(ini, from, to, bios));   // as before: resources stay
  EXPECT_EQ("[Folders]\nBios = " + bios + "\nUserResources = " + to + "/resources\nCache = " + from + "/cache\n",
            armsx2RewriteIni(ini, from, to, bios, true));
}

TEST(Armsx2Twin, RewriteJsonFollowsOnlyWholeStrings) {
  const std::string from = "/storage/c/Android/data/com.armsx2/files", to = "/storage/c/emulator_config/armsx2";
  const std::string bs(1, '\\');
  // A string that is the folder or inside it follows; a longer name, a note that only mentions it, other keys do not.
  EXPECT_EQ("{\"a\":\"" + to + "\",\"b\":\"" + to + "/memcards/x.ps2\",\"c\":3}",
            armsx2RewriteJson("{\"a\":\"" + from + "\",\"b\":\"" + from + "/memcards/x.ps2\",\"c\":3}", from, to));
  const std::string keep = "{\"d\":\"" + from + "2/x\",\"e\":\"see " + from + "/x\",\"f\":\"/other/" + from + "\"}";
  EXPECT_EQ(keep, armsx2RewriteJson(keep, from, to));
  // Android's JSON writer escapes the slashes.
  auto esc = [&](std::string s) {
    std::string o;
    for (char c : s) o += c == '/' ? bs + "/" : std::string(1, c);
    return o;
  };
  EXPECT_EQ("{\"a\":\"" + esc(to) + esc("/covers") + "\"}", armsx2RewriteJson("{\"a\":\"" + esc(from) + esc("/covers") + "\"}", from, to));
  EXPECT_EQ("", armsx2RewriteJson("", from, to));
  EXPECT_EQ("{\"a\":1}", armsx2RewriteJson("{\"a\":1}", from, from));
  EXPECT_EQ("{\"a\":\"" + from + "\"}", armsx2RewriteJson("{\"a\":\"" + from + "\"}", "", to));
}

// ---- Move Emulator Files: a folder on the card already, Azahar's own folders, games ----

TEST(SdVolume, EverySpellingOfACard) {
  const std::string cube = "00000000-0000-0000-0000-000000000001";
  for (const std::string& p : {"/storage/" + cube, "/storage/" + cube + "/Roms/Nintendo 3DS", "/mnt/media_rw/" + cube + "/x",
                               "content://com.android.externalstorage.documents/tree/" + cube + "%3ARoms%2FNintendo%203DS",
                               "content://com.android.externalstorage.documents/tree/" + cube + "%3A"})
    EXPECT_EQ(cube, sdVolumeOf(p)) << p;
  for (const char* p : {"/storage/emulated/0/3DS", "/sdcard/RetroArch", "/data/media/0", "/storage/self/primary/PSP",
                        "content://com.android.externalstorage.documents/tree/primary%3A3DS"})
    EXPECT_EQ("primary", sdVolumeOf(p)) << p;
  for (const char* p : {"", "relative", "/data/data/org.azahar_emu.azahar/files", "/mnt/media_rw",
                        "content://com.android.providers.downloads.documents/tree/raw%3A%2Fx", "smb://nas/roms"})
    EXPECT_EQ("", sdVolumeOf(p)) << p;
}

TEST(SdVolume, SameVolume) {
  EXPECT_TRUE(sdSameVolume("/storage/1A2B-3C4D/Roms/Nintendo 3DS", "/storage/1A2B-3C4D"));
  EXPECT_TRUE(sdSameVolume("/mnt/media_rw/1a2b-3c4d/ROMs", "/storage/1A2B-3C4D"));   // a FAT serial: any case
  EXPECT_TRUE(sdSameVolume("content://com.android.externalstorage.documents/tree/1A2B-3C4D%3ARoms%2F3DS",
                           "/mnt/media_rw/1A2B-3C4D/emulator_config"));
  EXPECT_FALSE(sdSameVolume("/storage/1A2B-3C4D/Roms", "/storage/5E6F-7A8B"));
  EXPECT_FALSE(sdSameVolume("/storage/emulated/0/3DS", "/storage/1A2B-3C4D"));
  EXPECT_FALSE(sdSameVolume("/data/data/org.azahar_emu.azahar/files", "/data/data/org.azahar_emu.azahar"));   // no volume
}

TEST(SdVolume, AFakeRootsCard) {
  TempDir t("sdvolume");
  const std::string root = realDir(t);
  mkdirs(root + "/mnt/media_rw/1A2B-3C4D/Roms");
  mkdirs(root + "/data/media/0/3DS");
  EXPECT_EQ("1A2B-3C4D", sdVolumeOf(root + "/mnt/media_rw/1A2B-3C4D/Roms", root));
  EXPECT_EQ("primary", sdVolumeOf(root + "/data/media/0/3DS", root));
  EXPECT_TRUE(sdSameVolume(root + "/mnt/media_rw/1A2B-3C4D/Roms", "/storage/1A2B-3C4D", root));
  EXPECT_EQ("", sdVolumeOf(root + "/mnt/media_rw/1A2B-3C4D/Roms"));   // without the root: not a volume
}

// The owner's card (test 42): Azahar's folder picked through Android is the card's 3DS games folder.
TEST(SdCardPlace, AFolderOnTheCardIsLeftThere) {
  const std::string cube = "00000000-0000-0000-0000-000000000001", sd = "/storage/" + cube;
  const std::string tree = "content://com.android.externalstorage.documents/tree/";
  for (const std::string& p : {tree + cube + "%3ARoms%2FNintendo%203DS", sd + "/Roms/Nintendo 3DS",
                               "/mnt/media_rw/" + cube + "/Roms/Nintendo 3DS", sd, sd + "/emulator_configs/azahar",
                               sd + "/RetroArch"})
    EXPECT_EQ(kSdLeftOnCard, sdCardPlace(p, sd)) << p;
  // In emulator_config: moved before (any spelling and any case: the card is FAT).
  for (const std::string& p : {sd + "/emulator_config/azahar", "/mnt/media_rw/" + cube + "/emulator_config",
                               tree + cube + "%3Aemulator_config%2Fazahar", sd + "/Emulator_Config/retroarch"})
    EXPECT_EQ(kSdMovedBefore, sdCardPlace(p, sd)) << p;
  EXPECT_EQ(kSdLeftOnCard, sdCardPlace("/storage/1a2b-3c4d/ROMs", "/mnt/media_rw/1A2B-3C4D"));   // a FAT serial
  EXPECT_EQ(kSdMovedBefore, sdCardPlace("/storage/1a2b-3c4d/emulator_config/ppsspp", "/storage/1A2B-3C4D"));
  // Elsewhere: it moves.
  for (const std::string& p : {std::string("/storage/emulated/0/3DS"), std::string("/sdcard/PSP"),
                               tree + "primary%3A3DS", std::string("/storage/5E6F-7A8B/3DS"),
                               std::string("/data/data/org.azahar_emu.azahar/files"), std::string()})
    EXPECT_EQ(kSdElsewhere, sdCardPlace(p, sd)) << p;
}

TEST(SdCardPlace, AFakeRootsCard) {
  TempDir t("sdcardplace");
  const std::string root = realDir(t), card = root + "/mnt/media_rw/1A2B-3C4D";
  mkdirs(card + "/Roms/Nintendo 3DS");
  mkdirs(card + "/emulator_config/azahar");
  mkdirs(root + "/data/media/0/3DS");
  EXPECT_EQ(kSdLeftOnCard, sdCardPlace(card + "/Roms/Nintendo 3DS", card, root));
  EXPECT_EQ(kSdMovedBefore, sdCardPlace(card + "/emulator_config/azahar", card, root));
  EXPECT_EQ(kSdElsewhere, sdCardPlace(root + "/data/media/0/3DS", card, root));
}

TEST(AzaharMove, OnlyItsOwnFolders) {
  TempDir t("azaharmove");
  const std::string from = realDir(t) + "/3DS";
  mkdirs(from + "/Config");
  mkdirs(from + "/SDMC");
  mkdirs(from + "/Games");
  const auto parts = azaharMoveParts(from, "/card/azahar");
  std::vector<std::string> names;
  for (const auto& p : parts) {
    EXPECT_EQ("/card/azahar/", p.second.substr(0, 13));
    names.push_back(p.second.substr(13));
    if (names.back() == "config") {
      EXPECT_EQ(from + "/Config", p.first);   // its own spelling
    } else if (names.back() == "sdmc") {
      EXPECT_EQ(from + "/SDMC", p.first);
    } else if (names.back() == "nand") {
      EXPECT_EQ(from + "/nand", p.first);
    }
  }
  EXPECT_EQ((std::vector<std::string>{"config", "sdmc", "nand", "sysdata", "cheats", "external_dlls", "dump", "load",
                                      "states", "icons", "gpu_drivers"}),
            names);
  for (const char* left : {"Games", "cache", "log", "shaders"})
    for (const auto& p : parts) EXPECT_NE(from + "/" + left, p.first) << left;
}

TEST(AzaharMove, GameExtensions) {
  const auto has = [](const std::string& emu, const char* ext) {
    const auto v = sdGameExts(emu);
    return std::find(v.begin(), v.end(), ext) != v.end();
  };
  for (const char* x : {"3ds", "cci", "cia", "cxi"}) EXPECT_TRUE(has("azahar", x)) << x;
  for (const char* x : {"bcci", "bcxi", "bcia"}) EXPECT_TRUE(has("azahar", x)) << x;   // 2127.0's ROM bundles
  EXPECT_FALSE(has("azahar", "3dsx"));   // homebrew in sdmc/3ds moves with it
  for (const char* x : {"iso", "cso", "chd"}) EXPECT_TRUE(has("ppsspp", x) && has("armsx2", x)) << x;
  EXPECT_FALSE(has("azahar", "zip"));    // Azahar's gpu_drivers holds drivers as .zip
  EXPECT_FALSE(has("ppsspp", "pbp"));    // PSP/GAME's homebrew moves
  EXPECT_TRUE(sdGameExts("vita3k").empty());
}

// ARMSX2's data folder may be the PS2 games' own (ROMs/ps2). Every kind of file Nano lists there as a game stays;
// a kind the image's list gains and the move does not know would go to the card and out of the game list.
TEST(Armsx2Move, EveryKindOfPs2GameStays) {
  const auto anywhere = sdGameExts("armsx2"), top = sdTopGameExts("armsx2");
  const auto in = [](const std::vector<std::string>& v, const std::string& x) { return std::find(v.begin(), v.end(), x) != v.end(); };
  // A PS2 memory card may be named .bin, and one kept as a folder holds files of any name: only at the top.
  for (const char* x : {"bin", "img"}) EXPECT_TRUE(in(top, x) && !in(anywhere, x)) << x;
  EXPECT_TRUE(in(top, "cue"));   // goes with its .bin
  EXPECT_FALSE(in(anywhere, "ps2") || in(top, "ps2"));   // memory cards
  EXPECT_TRUE(sdTopGameExts("ppsspp").empty());
  const char* const kList = "mods/nano-systems.txt";
  const std::string repo = nanotest::buildRepo(kList);
  if (repo.empty()) GTEST_SKIP() << "the build repo's mods/nano-systems.txt is not reachable (THIMSY_DIR)";
  std::ifstream list(repo + "/" + kList);
  std::string line, exts;
  while (std::getline(list, line)) {
    const size_t at = line.find(" exts=");
    if (line.compare(0, 4, "ps2 ") == 0 && at != std::string::npos) exts = line.substr(at + 6);
  }
  while (!exts.empty() && (exts.back() == '\r' || exts.back() == ' ')) exts.pop_back();
  ASSERT_FALSE(exts.empty());
  for (size_t a = 0; a < exts.size();) {   // ".iso,.chd,..."
    const size_t b = std::min(exts.find(',', a), exts.size());
    ASSERT_LT(a + 1, b);
    const std::string x = exts.substr(a + 1, b - a - 1);
    EXPECT_TRUE(in(anywhere, x) || in(top, x)) << x;
    a = b + 1;
  }
}

TEST(ShareFolder, IsToldByItsSpelling) {
  const std::vector<std::string> shares = {"nas", "My Music"};
  EXPECT_TRUE(sdOnShare("/mnt/shares/nas/ROMs", shares));
  EXPECT_TRUE(sdOnShare("/storage/nas", shares));
  EXPECT_TRUE(sdOnShare("/storage/My Music/ROMs", shares));
  EXPECT_FALSE(sdOnShare("/storage/nas2/ROMs", shares));   // another volume whose name starts the same
  EXPECT_FALSE(sdOnShare("/storage/emulated/0/nas", shares));
  EXPECT_FALSE(sdOnShare("/mnt/media_rw/1234-5678/ROMs", shares));
  EXPECT_TRUE(sdOnShare("/mnt/shares/gone/ROMs", {}));   // not mounted: still a share's path
}

TEST(ShareFolder, HasOneSpellingWithoutALook) {
  const std::vector<std::string> shares = {"nas"};
  EXPECT_EQ("/mnt/shares/nas/media", sdLexical("/storage/nas/media/", shares));
  EXPECT_EQ("/mnt/shares/nas/media", sdLexical("/mnt/shares/nas/media", shares));
  EXPECT_EQ("/mnt/shares/nas", sdLexical("/storage/nas", shares));
  EXPECT_EQ("/mnt/media_rw/nas2/media", sdLexical("/storage/nas2/media", shares));
  EXPECT_EQ("/data/media/0/ES-DE", sdLexical("/storage/emulated/0/ES-DE", shares));
}
