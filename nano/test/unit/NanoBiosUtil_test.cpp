// The BIOS installer's path, ownership and space helpers, and root's reads and writes of an app's
// settings files (never through a link the app controls).

#include <gtest/gtest.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <string>

#include "NanoBiosUtil.h"
#include "nano_test_fs.h"

using namespace android::nanobios;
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

void put(const std::string& p, const std::string& text) {
  const int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  ASSERT_GE(fd, 0) << p;
  ASSERT_EQ((ssize_t)text.size(), write(fd, text.data(), text.size()));
  close(fd);
}

std::string get(const std::string& p) {
  std::string out;
  const int fd = open(p.c_str(), O_RDONLY);
  if (fd < 0) return "<none>";
  char buf[4096];
  for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0;) out.append(buf, (size_t)n);
  close(fd);
  return out;
}

int runCount = 0;
int fakeRun(const std::vector<std::string>&, std::string*, int) { runCount++; return 0; }

}  // namespace

TEST(BiosUtil, SafePath) {
  EXPECT_TRUE(safePath("/data/media/0/RetroArch/system"));
  EXPECT_TRUE(safePath("/data/data/com.example.player/shared_prefs/_Pl$y3r_FS$_.xml"));
  EXPECT_TRUE(safePath("/a/..b/c."));
  EXPECT_FALSE(safePath(""));
  EXPECT_FALSE(safePath("relative"));
  EXPECT_FALSE(safePath("/a/../b"));
  EXPECT_FALSE(safePath("/a/./b"));
  EXPECT_FALSE(safePath("/a/.."));
  // Nothing reaches a shell: names people give folders are fine.
  EXPECT_TRUE(safePath("/data/media/0/Bob's Games (2) & more/RetroArch"));
  EXPECT_FALSE(safePath("/a\tb"));
  EXPECT_FALSE(safePath(std::string("/a\0b", 4)));
  EXPECT_FALSE(safePath("/a\nb"));
  EXPECT_FALSE(safePath("/a\rb"));
}

TEST(BiosUtil, UnderAndPkgAfter) {
  EXPECT_TRUE(under("/data/media/0/x", "/data/media/0"));
  EXPECT_FALSE(under("/data/media/0", "/data/media/0"));
  EXPECT_FALSE(under("/data/media/00/x", "/data/media/0"));
  EXPECT_EQ("com.armsx2", pkgAfter("/data/data/com.armsx2/files/bios", "/data/data"));
  EXPECT_EQ("com.armsx2", pkgAfter("/data/data/com.armsx2", "/data/data"));
}

TEST(BiosUtil, OwnerFor) {
  EXPECT_EQ(OWN_APPEXT, ownerFor("/data/media/0/Android/data/com.armsx2/files/bios/x.bin", "com.armsx2").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/media/0/Android/data/org.ppsspp.ppsspp/files/x", "com.armsx2").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/media/0/Android/data", "com.armsx2").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/media/0/Android/obb/com.armsx2/x", "com.armsx2").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/media/0/Android/data/x/y", "").kind);
  EXPECT_EQ(OWN_APPDATA, ownerFor("/data/data/org.scummvm.scummvm/files/extra/MT32_CONTROL.ROM", "org.scummvm.scummvm").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/data/org.scummvm.scummvm/files/extra/x", "com.armsx2").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/data", "com.armsx2").kind);
  EXPECT_EQ(OWN_SHARED, ownerFor("/data/media/0/RetroArch/system/x.bin", "com.retroarch.aarch64").kind);
  EXPECT_EQ(OWN_NONE, ownerFor("/mnt/media_rw/1234-ABCD/RetroArch/system/x", "com.retroarch.aarch64").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/system/packages.list", "").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/misc/wifi/x", "").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/system/etc/x", "").kind);
  // Under a root, the same places count only there.
  EXPECT_EQ(OWN_APPEXT, ownerFor("/r/data/media/0/Android/data/com.armsx2/files/x", "com.armsx2", "/r").kind);
  EXPECT_EQ(OWN_REFUSED, ownerFor("/data/media/0/Android/data/com.armsx2/files/x", "com.armsx2", "/r").kind);
  EXPECT_EQ(OWN_NONE, ownerFor("/r/mnt/media_rw/X/y", "", "/r").kind);
}

TEST(BiosUtil, RoundUpAndAdmit) {
  EXPECT_EQ(0u, roundUp(0, 4096));
  EXPECT_EQ(4096u, roundUp(1, 4096));
  EXPECT_EQ(4096u, roundUp(4096, 4096));
  EXPECT_EQ(8192u, roundUp(4097, 4096));
  EXPECT_EQ(5u, roundUp(5, 0));
  EXPECT_EQ(32768u, roundUp(512, 32768));   // a 32 KB cluster card

  const uint64_t spare = 8ull << 20;
  uint64_t admitted = 0;
  EXPECT_TRUE(admit(&admitted, 4096, spare, spare + 8192));
  EXPECT_TRUE(admit(&admitted, 4096, spare, spare + 8192));
  EXPECT_FALSE(admit(&admitted, 1, spare, spare + 8192));   // the spare stays free
  EXPECT_EQ(8192u, admitted);
  uint64_t a2 = 0;
  EXPECT_FALSE(admit(&a2, 4096, spare, spare));
  EXPECT_FALSE(admit(&a2, 1, spare, 100));                   // less free than the spare
  EXPECT_FALSE(admit(&a2, UINT64_MAX - 10, spare, UINT64_MAX - 5));   // never wraps into "fits"
  uint64_t a3 = UINT64_MAX - spare - 10;
  EXPECT_FALSE(admit(&a3, 20, spare, UINT64_MAX));
  EXPECT_TRUE(admit(&a3, 10, spare, UINT64_MAX));
}

TEST(BiosUtil, Views) {
  EXPECT_EQ("/storage/emulated/0/RetroArch", appView("/data/media/0/RetroArch"));
  EXPECT_EQ("/storage/1234-ABCD/bios", appView("/mnt/media_rw/1234-ABCD/bios"));
  EXPECT_EQ("/data/data/x", appView("/data/data/x"));
  EXPECT_EQ("/data/media/0/RetroArch", rawView("/storage/emulated/0/RetroArch"));
  EXPECT_EQ("/data/media/0/RetroArch", rawView("/sdcard/RetroArch"));
  EXPECT_EQ("/data/media/0", rawView("/storage/self/primary"));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD/bios", rawView("/storage/1234-ABCD/bios"));
  EXPECT_EQ("/data/data/x/y", rawView("/data/user/0/x/y"));
  EXPECT_EQ("/sdcardx/y", rawView("/sdcardx/y"));
}

TEST(BiosUtil, IniMain) {
  EXPECT_EQ("", iniMainGet("[scummvm]\nsavepath=/x\n", "extrapath"));
  EXPECT_EQ("/storage/emulated/0/extra", iniMainGet("[ScummVM]\r\nExtraPath = /sdcard/extra/\r\n", "extrapath"));
  EXPECT_EQ("", iniMainGet("[monkey]\nextrapath=/x\n", "extrapath"));
  EXPECT_EQ("[scummvm]\nsavepath=/x\nextrapath=/e\n[g]\n", iniMainSet("[scummvm]\nsavepath=/x\n[g]\n", "extrapath", "/e"));
  EXPECT_EQ("[scummvm]\nextrapath=/e\n[g]\na=1", iniMainSet("[g]\na=1", "extrapath", "/e"));
  EXPECT_EQ("[scummvm]\nextrapath=/e\n", iniMainSet("", "extrapath", "/e"));
}

TEST(BiosUtil, IniPlain) {
  EXPECT_EQ("", iniPlainGet("", "bios"));
  EXPECT_EQ("", iniPlainGet("filter=7\nbios=\n", "bios"));
  EXPECT_EQ("a b.bin", iniPlainGet("filter=7\r\n bios = a b.bin \r\n", "bios"));
  EXPECT_EQ("2.bin", iniPlainGet("bios=1.bin\nbios=2.bin", "bios"));   // the last one counts
  EXPECT_EQ("", iniPlainGet("#bios=1.bin\n[bios=x]\nBIOS=2.bin\nbios\nbios2=3.bin\n", "bios"));
  EXPECT_EQ("1.bin", iniPlainGet("[a]\nbios=1.bin\n", "bios"));   // a header does not hide a key
  EXPECT_EQ("bios=x\n", iniPlainSet("", "bios", "x"));
  EXPECT_EQ("filter=7\nbios=x\n", iniPlainSet("filter=7", "bios", "x"));
  EXPECT_EQ("filter=7\nbios=x\nvolume=80\n", iniPlainSet("filter=7\nbios=\nvolume=80\n", "bios", "x"));
  EXPECT_EQ("#bios=1\nbios=x\r\nvolume=80", iniPlainSet("#bios=1\n bios = 2 \r\nvolume=80", "bios", "x"));
  // The line that counts is the one rewritten, so what was set is what is read.
  EXPECT_EQ("bios=1\nbios=x\n", iniPlainSet("bios=1\nbios=2\n", "bios", "x"));
  EXPECT_EQ("x", iniPlainGet(iniPlainSet("bios=1\nbios=2\n", "bios", "x"), "bios"));
}

TEST(BiosUtil, PrefsBool) {
  std::string p;
  ASSERT_TRUE(prefsSetBool(&p, "initial_setup_completed", true));
  EXPECT_EQ(1, prefsGetBool(p, "initial_setup_completed"));
  ASSERT_TRUE(prefsSetBool(&p, "initial_setup_completed", false));
  EXPECT_EQ(0, prefsGetBool(p, "initial_setup_completed"));
  prefsRemoveBool(&p, "initial_setup_completed");
  EXPECT_EQ(-1, prefsGetBool(p, "initial_setup_completed"));
}

// ---- an app's settings files ----

class AppFiles : public ::testing::Test {
protected:
  void SetUp() override {
    root = realDir(tmp);
    prefsDir = root + "/data/data/com.armsx2/shared_prefs";
    mkdirs(prefsDir);
    mkdirs(root + "/data/system");
    put(root + "/data/system/secret.conf", "psk=hunter2\n");
    prefs = prefsDir + "/ARMSX2.xml";
  }
  TempDir tmp{"appfiles"};
  std::string root, prefsDir, prefs;
};

TEST_F(AppFiles, ReadsAndWritesAPlainFile) {
  put(prefs, "<map />\n");
  chmod(prefs.c_str(), 0640);
  put(prefs + ".bak", "<map><string name=\"bios\">old</string></map>\n");
  std::string text;
  ASSERT_TRUE(appPrefsRead(prefs, &text, root));   // its backup when there is one
  EXPECT_NE(std::string::npos, text.find("old"));
  ASSERT_TRUE(appFileRead(prefs, &text, root));
  EXPECT_EQ("<map />\n", text);
  runCount = 0;
  ASSERT_TRUE(appFileWrite(prefs, "<map>new</map>\n", fakeRun, root));
  EXPECT_EQ("<map>new</map>\n", get(prefs));
  EXPECT_EQ("<none>", get(prefs + ".bak"));   // SharedPreferences would restore it over the new file
  EXPECT_EQ("<none>", get(prefs + ".nanotmp"));
  struct stat st;
  ASSERT_EQ(0, stat(prefs.c_str(), &st));
  EXPECT_EQ(0640u, st.st_mode & 0777);   // the old file's mode
  EXPECT_EQ(1, runCount);                // restorecon
}

TEST_F(AppFiles, ABackupThatIsNotPreferencesIsKept) {
  // A copy somebody made before editing: no emulator restores it, so it is not Nano's to remove.
  const std::string dir = root + "/storage/.config/scummvm", ini = dir + "/scummvm.ini";
  mkdirs(dir);
  put(ini, "[scummvm]\n");
  put(ini + ".bak", "[scummvm]\n[monkey]\n");
  std::string text;
  ASSERT_TRUE(appPrefsRead(ini, &text, root));
  EXPECT_EQ("[scummvm]\n", text);   // the file itself: an old copy never stands for it
  ASSERT_TRUE(appFileWrite(ini, iniMainSet(text, "extrapath", "/e"), fakeRun, root));
  EXPECT_EQ("[scummvm]\nextrapath=/e\n", get(ini));
  EXPECT_EQ("[scummvm]\n[monkey]\n", get(ini + ".bak"));
}

TEST_F(AppFiles, OnlyPreferencesWaitForTheirBackup) {
  // The settings sync sends no file to the card while this says so. A player's copy of Vita3K's settings stays
  // there for good: taken for a write in progress, it would keep config.yml from the card for good too.
  const std::string dir = root + "/data/media/0/Android/data/org.vita3k.emulator/files", yml = dir + "/config.yml";
  mkdirs(dir);
  put(yml, "a: 1\n");
  put(yml + ".bak", "a: 0\n");
  EXPECT_FALSE(prefsBackupThere(yml));
  put(prefs, "<map />\n");
  EXPECT_FALSE(prefsBackupThere(prefs));
  put(prefs + ".bak", "<map />\n");
  EXPECT_TRUE(prefsBackupThere(prefs));
  ASSERT_EQ(0, unlink(prefs.c_str()));   // set aside, the new one not written yet
  EXPECT_TRUE(prefsBackupThere(prefs));
}

TEST_F(AppFiles, MakesTheFolderAnAppNeverMade) {
  const std::string ini = root + "/data/data/org.scummvm.scummvm/files/scummvm.ini";
  mkdirs(root + "/data/data/org.scummvm.scummvm");
  ASSERT_TRUE(appFileWrite(ini, "[scummvm]\n", fakeRun, root));
  EXPECT_EQ("[scummvm]\n", get(ini));
}

// review53 (romseed53-7): a file Nano makes (SeedlessDS's library, YabaSanshiro 2's settings) is made only where
// none is, up to the last step.
TEST_F(AppFiles, CreateMakesAFileOnlyWhereNoneIs) {
  runCount = 0;
  ASSERT_TRUE(appFileCreate(prefs, "<map>nano</map>\n", fakeRun, root));
  EXPECT_EQ("<map>nano</map>\n", get(prefs));
  EXPECT_EQ(1, runCount);   // restorecon
  // There now (the app saved its own): refused, the app's file kept.
  put(prefs, "<map>app</map>\n");
  EXPECT_FALSE(appFileCreate(prefs, "<map>nano</map>\n", fakeRun, root));
  EXPECT_EQ("<map>app</map>\n", get(prefs));
}

TEST_F(AppFiles, CreateRefusesWhereOnlyTheBackupIs) {
  // SharedPreferences would load its backup in the file's place: that is the app's file, and it is kept.
  put(prefs + ".bak", "<map>app</map>\n");
  EXPECT_FALSE(appFileCreate(prefs, "<map>nano</map>\n", fakeRun, root));
  EXPECT_EQ("<none>", get(prefs));
  EXPECT_EQ("<map>app</map>\n", get(prefs + ".bak"));
}

TEST_F(AppFiles, CreateMakesTheFolderAnAppNeverMade) {
  const std::string lib = root + "/data/data/com.seedlessds.app/shared_prefs/rom_library.xml";
  mkdirs(root + "/data/data/com.seedlessds.app");
  ASSERT_TRUE(appFileCreate(lib, "<map />\n", fakeRun, root));
  EXPECT_EQ("<map />\n", get(lib));
}

TEST_F(AppFiles, MoveIntoPlaceIfFreeNeverReplaces) {
  // The last step itself: a file that appears after every check (the app saving its own) is never replaced.
  put(prefsDir + "/new.tmp", "nano\n");
  put(prefs, "app\n");
  const int dfd = open(prefsDir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  ASSERT_GE(dfd, 0);
  EXPECT_FALSE(moveIntoPlaceIfFree(dfd, "new.tmp", "ARMSX2.xml"));
  EXPECT_EQ("app\n", get(prefs));
  EXPECT_EQ("nano\n", get(prefsDir + "/new.tmp"));   // nothing moved
  ASSERT_EQ(0, unlink(prefs.c_str()));
  EXPECT_TRUE(moveIntoPlaceIfFree(dfd, "new.tmp", "ARMSX2.xml"));
  EXPECT_EQ("nano\n", get(prefs));
  EXPECT_EQ("<none>", get(prefsDir + "/new.tmp"));
  close(dfd);
}

TEST_F(AppFiles, NeverReadsOrWritesThroughALinkAtTheEnd) {
  ASSERT_EQ(0, symlink((root + "/data/system/secret.conf").c_str(), prefs.c_str()));
  std::string text;
  EXPECT_FALSE(appFileRead(prefs, &text, root));
  EXPECT_FALSE(appPrefsRead(prefs, &text, root));
  EXPECT_FALSE(appFileWrite(prefs, "pwned", fakeRun, root));
  EXPECT_EQ("psk=hunter2\n", get(root + "/data/system/secret.conf"));
  struct stat st;
  ASSERT_EQ(0, lstat(prefs.c_str(), &st));
  EXPECT_TRUE(S_ISLNK(st.st_mode));   // left as it was
}

TEST_F(AppFiles, NeverReadsOrWritesThroughALinkedFolder) {
  // shared_prefs swapped for a link to a system folder holding a file of the same name.
  put(root + "/data/system/ARMSX2.xml", "system's\n");
  ASSERT_EQ(0, rename(prefsDir.c_str(), (prefsDir + ".old").c_str()));
  ASSERT_EQ(0, symlink((root + "/data/system").c_str(), prefsDir.c_str()));
  std::string text;
  EXPECT_FALSE(appFileRead(prefs, &text, root));
  EXPECT_FALSE(appFileWrite(prefs, "pwned", fakeRun, root));
  EXPECT_EQ("system's\n", get(root + "/data/system/ARMSX2.xml"));
  EXPECT_EQ("<none>", get(root + "/data/system/ARMSX2.xml.nanotmp"));
}

TEST_F(AppFiles, RefusesWhenTheAppFolderItselfIsALink) {
  const std::string other = root + "/data/data/com.flycast.emulator";
  ASSERT_EQ(0, symlink((root + "/data/system").c_str(), other.c_str()));
  std::string text;
  EXPECT_EQ(-2, appOwnerUid(other + "/x", root));
  EXPECT_FALSE(appFileRead(other + "/secret.conf", &text, root));
  EXPECT_FALSE(appFileWrite(other + "/secret.conf", "pwned", fakeRun, root));
  EXPECT_EQ("psk=hunter2\n", get(root + "/data/system/secret.conf"));
}

TEST_F(AppFiles, NeverBlocksOnAFifo) {
  ASSERT_EQ(0, mkfifo(prefs.c_str(), 0644));
  std::string text;
  EXPECT_FALSE(appFileRead(prefs, &text, root));   // would hang in open() without O_NONBLOCK
  EXPECT_FALSE(appFileWrite(prefs, "x", fakeRun, root));
}

TEST_F(AppFiles, OwnerIsTheAppFolders) {
  struct stat st;
  ASSERT_EQ(0, stat((root + "/data/data/com.armsx2").c_str(), &st));
  EXPECT_EQ((int)st.st_uid, appOwnerUid(prefs, root));
  EXPECT_EQ(-1, appOwnerUid(root + "/data/media/0/RetroArch/retroarch.cfg", root));
}

// Move Emulator Files to microSD makes Dolphin's files/GC a link to /storage/<card>/emulator_config/
// dolphin/GC: installs go to the card's raw folder, never through /storage.
TEST(BiosUtil, CardMoveFolder) {
  EXPECT_TRUE(isCardMoveFolder("/storage/1234-ABCD/emulator_config/dolphin/GC"));
  EXPECT_TRUE(isCardMoveFolder("/storage/00000000-0000-0000-0000-000000000001/emulator_config/dolphin"));
  EXPECT_TRUE(isCardMoveFolder("/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC"));
  EXPECT_FALSE(isCardMoveFolder("/storage/emulated/emulator_config/dolphin"));
  EXPECT_FALSE(isCardMoveFolder("/storage/self/emulator_config/dolphin"));
  EXPECT_FALSE(isCardMoveFolder("/storage/1234-ABCD/emulator_config"));
  EXPECT_FALSE(isCardMoveFolder("/storage/1234-ABCD/other/dolphin/GC"));
  EXPECT_FALSE(isCardMoveFolder("/storage/1234-ABCD/emulator_config/../../data"));
  EXPECT_FALSE(isCardMoveFolder("/data/data/org.dolphinemu.dolphinemu/files/GC"));
  EXPECT_FALSE(isCardMoveFolder("storage/1234-ABCD/emulator_config/dolphin"));
}

TEST(BiosUtil, ThroughMoveLinks) {
  TempDir t("biosutil");
  const std::string root = realDir(t);
  const std::string files = root + "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files";
  const std::string card = root + "/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC";
  mkdirs(files);
  mkdirs(card);
  // Not a link: as it is.
  mkdirs(files + "/Config");
  EXPECT_EQ(files + "/Config", throughMoveLinks(files + "/Config", root));
  EXPECT_EQ(files + "/Wii", throughMoveLinks(files + "/Wii", root));   // not there: as it is
  // The move's link (as NanoSdMove makes it, to /storage/<card>): the card's raw folder.
  ASSERT_EQ(0, symlink("/storage/1234-ABCD/emulator_config/dolphin/GC", (files + "/GC").c_str()));
  EXPECT_EQ(card, throughMoveLinks(files + "/GC", root));
  EXPECT_EQ(card + "/USA", throughMoveLinks(files + "/GC/USA", root));
  // The same link in its direct form (NanoSdMove's sdLinkTarget, to the card's own mount): the same folder.
  ASSERT_EQ(0, unlink((files + "/GC").c_str()));
  ASSERT_EQ(0, symlink("/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GC", (files + "/GC").c_str()));
  EXPECT_EQ(card, throughMoveLinks(files + "/GC", root));
  EXPECT_EQ(card + "/USA", throughMoveLinks(files + "/GC/USA", root));
  // A link the move did not make: left for canonical() and the caller's checks.
  ASSERT_EQ(0, symlink((root + "/data/system").c_str(), (files + "/GBA").c_str()));
  EXPECT_EQ(files + "/GBA", throughMoveLinks(files + "/GBA", root));
  ASSERT_EQ(0, symlink("/storage/1234-ABCD/somewhere", (files + "/Load").c_str()));
  EXPECT_EQ(files + "/Load", throughMoveLinks(files + "/Load", root));
  // A whole moved app folder (a link higher up), to the raw spelling.
  const std::string moved = root + "/data/media/0/Android/data/com.example.moved";
  ASSERT_EQ(0, symlink("/mnt/media_rw/1234-ABCD/emulator_config/example", moved.c_str()));
  EXPECT_EQ(root + "/mnt/media_rw/1234-ABCD/emulator_config/example/files", throughMoveLinks(moved + "/files", root));
}

TEST(BiosUtil, WriteNewNeverReplaces) {
  TempDir t("biosutil");
  const std::string root = realDir(t);
  const std::string dir = root + "/mnt/media_rw/1234-ABCD/emulator_config/hakux";
  mkdirs(dir);
  Packages pk;
  std::string top;
  EXPECT_EQ(0, writeNew("dashboard", dir + "/C/xboxdash.xbe", "", pk, nullptr, &top, root));
  EXPECT_EQ("dashboard", get(dir + "/C/xboxdash.xbe"));
  EXPECT_EQ(dir + "/C", top);
  EXPECT_EQ(EEXIST, writeNew("other", dir + "/C/xboxdash.xbe", "", pk, nullptr, &top, root));
  EXPECT_EQ("dashboard", get(dir + "/C/xboxdash.xbe"));
  std::atomic<bool> cancel{true};
  EXPECT_EQ(ECANCELED, writeNew(std::string(3 << 20, 'x'), dir + "/C/big.bin", "", pk, &cancel, &top, root));
  EXPECT_EQ("<none>", get(dir + "/C/big.bin"));
  EXPECT_EQ("<none>", get(dir + "/C/.nanobios-big.bin.tmp"));
  // Another app's folder: refused.
  EXPECT_EQ(EPERM, writeNew("x", root + "/data/data/com.other/files/a", "com.rfandango.haku_x", pk, nullptr, &top, root));
}
