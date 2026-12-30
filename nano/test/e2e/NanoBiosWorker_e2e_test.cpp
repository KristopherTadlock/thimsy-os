// The BIOS installer's worker end to end on a fixture tree (a fake /data and a card under a scratch
// folder, Env.root): what lands where, what is left alone, and what it runs. `m gammaos_nano_bios_e2e_tests`.
// Runs as any user: chown and SELinux label failures are only logged.

#include <gtest/gtest.h>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "NanoBiosCatalog.h"
#include "NanoBiosWorker.h"
#include "NanoJson.h"
#include "nano_test_fs.h"
#include "nano_test_zip.h"

using namespace android;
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
  mkdirs(p.substr(0, p.find_last_of('/')));
  const int fd = open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  ASSERT_GE(fd, 0) << p;
  ASSERT_EQ((ssize_t)text.size(), write(fd, text.data(), text.size()));
  close(fd);
}

std::string get(const std::string& p) {
  std::string out;
  const int fd = open(p.c_str(), O_RDONLY | O_NOFOLLOW);
  if (fd < 0) return "<none>";
  char buf[65536];
  for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0;) out.append(buf, (size_t)n);
  close(fd);
  return out;
}

bool exists(const std::string& p) { struct stat st; return lstat(p.c_str(), &st) == 0; }

// Every path under dir whose name holds needle.
void findNamed(const std::string& dir, const std::string& needle, std::vector<std::string>* out) {
  DIR* d = opendir(dir.c_str());
  if (!d) return;
  while (dirent* e = readdir(d)) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    const std::string p = dir + "/" + e->d_name;
    if (strstr(e->d_name, needle.c_str())) out->push_back(p);
    struct stat st;
    if (lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) findNamed(p, needle, out);
  }
  closedir(d);
}

std::string pattern(size_t n, unsigned seed) {
  std::string s(n, '\0');
  for (size_t i = 0; i < n; i++) s[i] = (char)((i * 31 + seed * 7 + (i >> 5)) & 0xff);
  return s;
}

// A 4 MiB PS2 BIOS image of nobody's: a ROMDIR (RESET, ROMDIR, ROMVER) and its version string.
std::string ps2Image(const char* romver) {
  std::string rom(4194304, '\0');
  auto entry = [&](size_t at, const char* name, uint32_t size) {
    memcpy(&rom[at], name, strlen(name));
    rom[at + 12] = (char)(size & 0xff);
    rom[at + 13] = (char)((size >> 8) & 0xff);
    rom[at + 14] = (char)((size >> 16) & 0xff);
    rom[at + 15] = (char)((size >> 24) & 0xff);
  };
  entry(0x100, "RESET", 0x100);    // at 0
  entry(0x110, "ROMDIR", 0x40);    // at 0x100 (this table)
  entry(0x120, "ROMVER", 0x10);    // at 0x140
  memcpy(&rom[0x140], romver, 14);
  for (size_t i = 0x1000; i < rom.size(); i += 4096) rom[i] = (char)(i >> 12);   // nothing in the catalogue
  return rom;
}

struct Recorder {
  std::mutex mu;
  std::vector<std::vector<std::string>> calls;
  std::set<std::string> forceStopped() {
    std::lock_guard<std::mutex> lk(mu);
    std::set<std::string> out;
    for (const auto& c : calls)
      if (c.size() == 3 && c[0] == "/system/bin/am" && c[1] == "force-stop") out.insert(c[2]);
    return out;
  }
};

class BiosE2e : public ::testing::Test {
protected:
  void SetUp() override {
    root = realDir(tmp);
    card = root + "/mnt/media_rw/TEST-0001";
    folder = card + "/bios";
    media = root + "/data/media/0";
    raSystem = media + "/RetroArch/system";
    armsx2Bios = media + "/Android/data/com.armsx2/files/bios";
    seedless = root + "/data/data/com.seedlessds.app/files/SeedlessDS/system";
    scummExtra = root + "/data/data/org.scummvm.scummvm/files/extra";
    raCfg = media + "/Android/data/com.retroarch.aarch64/files/retroarch.cfg";

    // The device's own folders, and the installed emulators (Vita3K, Flycast and others are not).
    put(root + "/data/system/packages.list",
        "com.retroarch.aarch64 10101 0 /data/user/0/com.retroarch.aarch64 default:targetSdkVersion=34 3003\n"
        "com.armsx2 10102 0 /data/user/0/com.armsx2 default 3003\n"
        "com.seedlessds.app 10103 0 /data/user/0/com.seedlessds.app default 3003\n"
        "org.scummvm.scummvm 10104 0 /data/user/0/org.scummvm.scummvm default 3003\n"
        "org.mupen64plusae.v3.fzurita 10105 0 /data/user/0/org.mupen64plusae.v3.fzurita default 3003\n");
    for (const char* pkg : {"com.retroarch.aarch64", "com.armsx2", "com.seedlessds.app", "org.scummvm.scummvm",
                            "org.mupen64plusae.v3.fzurita"})
      mkdirs(root + "/data/data/" + pkg);
    mkdirs(media + "/Android/data/com.armsx2");
    mkdirs(media + "/Android/obb");
    mkdirs(root + "/outside");
    put(raCfg, "video_driver = \"gl\"\nsystem_directory = \"/storage/emulated/0/RetroArch/system\"\n");
    put(root + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml",
        "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n    <string name=\"systemDir\"></string>\n</map>\n");
    put(root + "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml", "<map />\n");
    put(root + "/data/data/org.scummvm.scummvm/files/scummvm.ini", "[scummvm]\nsavepath=/data/data/org.scummvm.scummvm/files/saves\n");

    // The card's bios folder.
    lynx = pattern(512, 1);
    coleco = pattern(8192, 2);
    disksys = pattern(8192, 3);
    put(folder + "/lynx-boot.bin", lynx);          // any name: recognised by its SHA-1
    put(folder + "/sub/coleco.rom", coleco);
    fw = pattern(262144, 4);   // a DS Lite's
    memcpy(&fw[8], "MAC", 3);
    put(folder + "/firmware.bin", fw);
    ps2 = ps2Image("0220EC20060210");
    put(folder + "/my-ps2.bin", ps2);
    put(folder + "/my-ps2.nvm", pattern(1024, 5));
    put(folder + "/MT32_CONTROL.ROM", pattern(65536, 6));
    std::string pup = pattern(3 << 19, 7);
    memcpy(&pup[0], "SCEUF", 5);
    put(folder + "/PSP2UPDAT.PUP", pup);
    put(folder + "/notes.txt", "hello");
    // A link out of the chosen folder, to a file the catalogue knows: never followed.
    put(root + "/outside/disksys.rom", disksys);
    ASSERT_EQ(0, symlink((root + "/outside/disksys.rom").c_str(), (folder + "/disksys.rom").c_str()));

    // Synthetic SHA-1s in place of three real BIOS files' (same names, sizes and slots).
    catalog = files();
    sha.clear();
    sha.reserve(8);   // the catalogue points into these
    for (auto& f : catalog) {
      const std::string name = f.name;
      const std::string* data = name == "lynxboot.img" ? &lynx : name == "colecovision.rom" ? &coleco
                                : name == "disksys.rom" ? &disksys : nullptr;
      if (!data) continue;
      sha.push_back(sha1Hex(data->data(), data->size()));
      f.sha1 = sha.back().c_str();
    }
    ASSERT_EQ(3u, sha.size());
    setCatalogForTest(&catalog);

    env.root = root;
    env.region = REGION_EUR;
    env.run = [this](const std::vector<std::string>& args, std::string*, int) {
      std::lock_guard<std::mutex> lk(rec.mu);
      rec.calls.push_back(args);
      return 0;
    };
  }
  void TearDown() override { setCatalogForTest(nullptr); }

  InstallProgress install(bool fromManifest = false) {
    shared.cancel = false;
    shared.busy = shared.running = true;
    std::string next;
    EXPECT_FALSE(runInstall(env, shared, fromManifest ? std::string() : folder, fromManifest, raCfg, &next));
    std::lock_guard<std::mutex> lk(shared.mu);
    return shared.progress;
  }
  static bool hasLine(const InstallProgress& p, const std::string& needle) {
    return std::any_of(p.lines.begin(), p.lines.end(), [&](const std::string& l) { return l.find(needle) != std::string::npos; });
  }
  static std::string allLines(const InstallProgress& p) {
    std::string s;
    for (const auto& l : p.lines) s += l + "\n";
    return s;
  }

  TempDir tmp{"bios_e2e"};
  std::string root, card, folder, media, raSystem, armsx2Bios, seedless, scummExtra, raCfg;
  std::string lynx, coleco, disksys, ps2, fw;
  std::vector<File> catalog;
  std::vector<std::string> sha;
  Env env;
  InstallShared shared;
  Recorder rec;
};

}  // namespace

TEST_F(BiosE2e, FilesLandWhereEachEmulatorReadsThem) {
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_TRUE(p.done);
  EXPECT_FALSE(shared.busy);
  EXPECT_EQ(lynx, get(raSystem + "/lynxboot.img")) << report;
  EXPECT_EQ(coleco, get(raSystem + "/colecovision.rom")) << report;
  EXPECT_EQ(ps2, get(armsx2Bios + "/my-ps2.bin")) << report;
  EXPECT_TRUE(exists(armsx2Bios + "/my-ps2.nvm")) << report;
  EXPECT_EQ(fw, get(seedless + "/nds_firmware.bin")) << report;
  EXPECT_TRUE(exists(scummExtra + "/MT32_CONTROL.ROM")) << report;
  EXPECT_GE(p.installed, 5) << report;
  EXPECT_EQ(0, p.conflicts) << report;
  EXPECT_TRUE(hasLine(p, "Vita3K not installed")) << report;
  EXPECT_TRUE(hasLine(p, "ARMSX2 uses my-ps2.bin")) << report;
}

TEST_F(BiosE2e, SettingsAreWrittenForEmulatorsThatGotAFile) {
  install();
  const std::string armsx2 = get(root + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml");
  EXPECT_NE(std::string::npos,
            armsx2.find("<string name=\"bios\">/storage/emulated/0/Android/data/com.armsx2/files/bios/my-ps2.bin</string>"))
      << armsx2;
  EXPECT_NE(std::string::npos, armsx2.find("<string name=\"systemDir\"></string>")) << armsx2;   // the rest kept
  const std::string ini = get(root + "/data/data/org.scummvm.scummvm/files/scummvm.ini");
  EXPECT_EQ("[scummvm]\nsavepath=/data/data/org.scummvm.scummvm/files/saves\nextrapath=/data/data/org.scummvm.scummvm/files/extra\n", ini);
  // M64Plus FZ got nothing: its settings are untouched.
  EXPECT_EQ("<map />\n", get(root + "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml"));
}

TEST_F(BiosE2e, ForceStopOnlyForEmulatorsThatGotAFile) {
  install();
  EXPECT_EQ((std::set<std::string>{"com.armsx2", "org.scummvm.scummvm"}), rec.forceStopped());
  // restorecon for what was made in app folders, nothing for Vita3K (not installed).
  bool restorecon = false;
  for (const auto& c : rec.calls) {
    if (!c.empty() && c[0] == "/system/bin/restorecon") restorecon = true;
    for (const auto& a : c) EXPECT_EQ(std::string::npos, a.find("vita3k")) << a;
  }
  EXPECT_TRUE(restorecon);
}

TEST_F(BiosE2e, LinkOutOfTheChosenFolderIsIgnored) {
  const InstallProgress p = install();
  EXPECT_FALSE(exists(raSystem + "/disksys.rom")) << allLines(p);
  EXPECT_EQ(disksys, get(root + "/outside/disksys.rom"));
}

TEST_F(BiosE2e, DifferentFileIsAConflictAndKeptTheSameOneIsAlreadyThere) {
  put(raSystem + "/lynxboot.img", lynx);                    // the same: already there
  put(raSystem + "/colecovision.rom", "the user's own");    // different: kept
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ("the user's own", get(raSystem + "/colecovision.rom"));
  EXPECT_EQ(lynx, get(raSystem + "/lynxboot.img"));
  EXPECT_EQ(1, p.conflicts) << report;
  EXPECT_GE(p.already, 1) << report;
  EXPECT_TRUE(hasLine(p, "a different colecovision.rom is already there (kept)")) << report;
  EXPECT_TRUE(hasLine(p, "lynxboot.img already installed")) << report;
}

TEST_F(BiosE2e, LinkSwappedIntoTheTargetWritesNothingOutside) {
  mkdirs(raSystem);   // a real folder when it is checked
  const std::string target = root + "/outside/system";
  mkdirs(target);
  bool swapped = false;
  env.freeSpace = [&](const std::string&, uint64_t* bsize, uint64_t* avail) {
    if (!swapped) {   // after the check, before the copy
      swapped = true;
      rmdir(raSystem.c_str());
      EXPECT_EQ(0, symlink(target.c_str(), raSystem.c_str()));
    }
    *bsize = 4096;
    *avail = 1ull << 34;
    return true;
  };
  const InstallProgress p = install();
  ASSERT_TRUE(swapped);
  DIR* d = opendir(target.c_str());
  ASSERT_NE(nullptr, d);
  int n = 0;
  while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) n++;
  closedir(d);
  EXPECT_EQ(0, n) << allLines(p);
  EXPECT_TRUE(hasLine(p, "lynxboot.img could not be installed")) << allLines(p);
  EXPECT_TRUE(exists(armsx2Bios + "/my-ps2.bin"));   // other emulators' folders were fine
}

TEST_F(BiosE2e, FolderWithNothingRecognisedSaysSoAndChangesNothing) {
  folder = card + "/not-bios";
  put(folder + "/notes.txt", "hello");
  put(folder + "/game.bin", pattern(512, 11));   // a catalogue size, not a catalogue file
  const InstallProgress p = install();
  EXPECT_TRUE(p.done);
  EXPECT_TRUE(p.noneFound) << allLines(p);
  EXPECT_EQ(0, p.installed + p.already + p.conflicts) << allLines(p);
  EXPECT_EQ(1, p.unknown) << allLines(p);   // only the file of a catalogue size is looked at
  EXPECT_FALSE(exists(raSystem)) << allLines(p);
  EXPECT_TRUE(rec.forceStopped().empty());
}

TEST_F(BiosE2e, NoRoomInstallsNothing) {
  env.freeSpace = [](const std::string&, uint64_t* bsize, uint64_t* avail) {
    *bsize = 4096;
    *avail = 1 << 20;   // less than the 8 MB kept free
    return true;
  };
  const InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "Not enough space on Internal storage")) << allLines(p);
  EXPECT_EQ(0, p.installed);
  EXPECT_FALSE(p.noneFound);   // files were recognised, there was no room for them
  EXPECT_FALSE(exists(raSystem + "/lynxboot.img"));
  EXPECT_FALSE(exists(armsx2Bios + "/my-ps2.bin"));
  EXPECT_TRUE(rec.forceStopped().empty());
}

TEST_F(BiosE2e, CancelLeavesNoTempFiles) {
  env.wakeThrottled = [&]() {
    std::lock_guard<std::mutex> lk(shared.mu);
    if (shared.progress.current == "my-ps2.bin" && shared.progress.scanned == shared.progress.total) shared.cancel = true;
  };
  const InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "Install cancelled.")) << allLines(p);
  EXPECT_FALSE(exists(armsx2Bios + "/my-ps2.bin"));
  std::vector<std::string> tmps;
  findNamed(root, ".nanobios-", &tmps);
  findNamed(root, ".nanotmp", &tmps);
  EXPECT_TRUE(tmps.empty()) << tmps[0];
  EXPECT_TRUE(rec.forceStopped().count("com.armsx2") == 0);
}

TEST_F(BiosE2e, ManifestRecordsWhatWentWhereAndReinstallPutsItBack) {
  install();
  njson::Value m;
  ASSERT_TRUE(njson::parse(get(root + kManifestPath), &m)) << get(root + kManifestPath);
  const njson::Value* list = m.find("files");
  ASSERT_TRUE(list && list->isArray());
  bool sawLynx = false, sawPs2 = false;
  for (const auto& e : list->arr) {
    if (e.getString("file") == "lynxboot.img") {
      sawLynx = true;
      EXPECT_EQ(sha1Hex(lynx.data(), lynx.size()), e.getString("sha1"));
      EXPECT_EQ(folder + "/lynx-boot.bin", e.getString("source"));
      const njson::Value* t = e.find("targets");
      ASSERT_TRUE(t && t->isArray() && t->arr.size() == 1);
      EXPECT_EQ(raSystem + "/lynxboot.img", t->arr[0].asString());
    }
    if (e.getString("row") == "ps2" && e.getString("name") == "my-ps2.bin") {
      sawPs2 = true;
      EXPECT_EQ(REGION_EUR, e.getInt("region", -1));
    }
  }
  EXPECT_TRUE(sawLynx);
  EXPECT_TRUE(sawPs2);

  // After a move the emulators' copies are gone; a reinstall puts back what the manifest has.
  unlink((raSystem + "/lynxboot.img").c_str());
  unlink((armsx2Bios + "/my-ps2.bin").c_str());
  put(root + kReinstallMarker, "");
  rec.calls.clear();
  install(true);
  EXPECT_EQ(lynx, get(raSystem + "/lynxboot.img"));
  EXPECT_EQ(ps2, get(armsx2Bios + "/my-ps2.bin"));
  EXPECT_FALSE(exists(root + kReinstallMarker));   // every folder was there: done
  // ARMSX2's setting still names a file that is there: left alone.
  EXPECT_EQ(0u, rec.forceStopped().count("com.armsx2"));
}

TEST_F(BiosE2e, SettingsFileThatIsALinkIsNeverWritten) {
  const std::string ini = root + "/data/data/org.scummvm.scummvm/files/scummvm.ini";
  put(root + "/outside/secret.conf", "psk=hunter2\n");
  unlink(ini.c_str());
  ASSERT_EQ(0, symlink((root + "/outside/secret.conf").c_str(), ini.c_str()));
  install();
  EXPECT_EQ("psk=hunter2\n", get(root + "/outside/secret.conf"));
  struct stat st;
  ASSERT_EQ(0, lstat(ini.c_str(), &st));
  EXPECT_TRUE(S_ISLNK(st.st_mode));
}

TEST_F(BiosE2e, FoldersWithQuotesSpacesAndAmpersandsWork) {
  const std::string sys = media + "/Bob's RetroArch (1) & co/system";
  put(raCfg, "system_directory = \"/storage/emulated/0/Bob's RetroArch (1) & co/system\"\n");
  const InstallProgress p = install();
  EXPECT_EQ(lynx, get(sys + "/lynxboot.img")) << allLines(p);
  EXPECT_FALSE(exists(raSystem + "/lynxboot.img"));
}

// SeedlessDS reads the DS BIOS and a 256 KB firmware from files/SeedlessDS/system in its app folder.
TEST_F(BiosE2e, SeedlessDsGetsTheDsFilesWhenInstalled) {
  const std::string bios7 = pattern(16384, 8), bios9 = pattern(4096, 9);
  const std::string sha7 = sha1Hex(bios7.data(), bios7.size()), sha9 = sha1Hex(bios9.data(), bios9.size());
  for (auto& f : catalog) {
    if (!strcmp(f.row, "nds") && !strcmp(f.name, "bios7.bin")) f.sha1 = sha7.c_str();
    if (!strcmp(f.row, "nds") && !strcmp(f.name, "bios9.bin")) f.sha1 = sha9.c_str();
  }
  put(folder + "/ds/arm7.bin", bios7);
  put(folder + "/ds/arm9.bin", bios9);

  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ(bios7, get(seedless + "/nds_bios_arm7.bin")) << report;
  EXPECT_EQ(bios9, get(seedless + "/nds_bios_arm9.bin")) << report;
  EXPECT_EQ(fw, get(seedless + "/nds_firmware.bin")) << report;
  EXPECT_FALSE(hasLine(p, "SeedlessDS not installed")) << report;
  EXPECT_EQ(0u, rec.forceStopped().count("com.seedlessds.app"));   // no settings of its are written
}

TEST_F(BiosE2e, ADsFirmwareOfAnotherSizeIsForNoEmulator) {
  std::string old = pattern(131072, 10);
  memcpy(&old[8], "MAC", 3);
  put(folder + "/firmware.bin", old);
  const InstallProgress p = install();
  EXPECT_FALSE(exists(seedless + "/nds_firmware.bin")) << allLines(p);
}

// The manifest of an older image may name a 128 KB firmware it gave a DS player that read it: a
// reinstall leaves that file where it is and gives it to nobody else.
TEST_F(BiosE2e, AReinstallTakesNoFirmwareOfASizeTheCatalogueLeft) {
  std::string old = pattern(131072, 10);
  memcpy(&old[8], "MAC", 3);
  const std::string at = root + "/data/data/com.example.dsplayer/files/system/nds_firmware.bin";
  put(at, old);
  put(root + kManifestPath, "{\"version\": 1, \"files\": [{\"row\": \"ndsfw\", \"file\": \"firmware.bin\", \"name\": \"firmware.bin\", "
                            "\"sha1\": \"" + sha1Hex(old.data(), old.size()) + "\", \"targets\": [\"" + at + "\"]}]}");
  const InstallProgress p = install(true);
  EXPECT_FALSE(exists(seedless + "/nds_firmware.bin")) << allLines(p);
  EXPECT_EQ(old, get(at));
}

TEST_F(BiosE2e, SeedlessDsSkippedWhenNotInstalled) {
  std::string pkgs = get(root + "/data/system/packages.list");
  const size_t a = pkgs.find("com.seedlessds.app "), b = pkgs.find('\n', a);
  ASSERT_NE(std::string::npos, a);
  pkgs.erase(a, b + 1 - a);
  put(root + "/data/system/packages.list", pkgs);

  const InstallProgress p = install();
  EXPECT_FALSE(exists(root + "/data/data/com.seedlessds.app/files")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "SeedlessDS not installed")) << allLines(p);
}

// MAME4droid 2024 (not shipped) gets its files in its own roms folder, which Nano's launch commands put
// in its -rompath; nothing is written for it when it is not installed. A stand-in file with a slot of
// its (MAME's zips are recognised by real ROMs).
TEST_F(BiosE2e, Mame4droidGetsItsFilesInItsRomsFolderWhenInstalled) {
  const std::string data = pattern(4096, 12);
  const std::string sha = sha1Hex(data.data(), data.size());
  catalog.push_back(File{"m4d_gamate", "m4d-test.zip", "", MATCH_SHA1, 4096, 0, sha.c_str(), "", REC_ALL,
                         {Slot{SLOT_MAME4DROID, "", 0}}});
  put(folder + "/mame/whatever.bin", data);
  const std::string roms = media + "/Android/data/com.seleuco.mame4d2024/files/roms";

  InstallProgress p = install();
  EXPECT_FALSE(exists(roms + "/m4d-test.zip")) << allLines(p);
  EXPECT_FALSE(exists(media + "/Android/data/com.seleuco.mame4d2024")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "MAME4droid 2024 not installed")) << allLines(p);

  put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
      "com.seleuco.mame4d2024 10107 0 /data/user/0/com.seleuco.mame4d2024 default 3003\n");
  mkdirs(root + "/data/data/com.seleuco.mame4d2024");
  p = install();
  EXPECT_EQ(data, get(roms + "/m4d-test.zip")) << allLines(p);
  EXPECT_FALSE(hasLine(p, "MAME 2003-Plus")) << allLines(p);
}

// hakuX reads console/mcpx.bin, bios.bin and eeprom.bin; dumps usually keep xemu's names. A synthetic
// MD5 stands in for the real MCPX's. Of several BIOSes the first in the catalogue is installed.
TEST_F(BiosE2e, XboxDumpsUnderXemuNamesLandInHakuX) {
  const std::string mcpx = pattern(512, 13), bios = pattern(262144, 14), flash = pattern(1048576, 15),
                    eeprom = pattern(256, 16);
  put(folder + "/xbox/mcpx_1.0.bin", mcpx);
  put(folder + "/xbox/Complex_4627.bin", bios);
  put(folder + "/xbox/old/flash.bin", flash);
  put(folder + "/xbox/eeprom.bin", eeprom);
  put(folder + "/other/mcpx.bin", pattern(512, 17));   // the name alone is not enough
  std::string sha, md5;
  ASSERT_TRUE(hashFile(folder + "/xbox/mcpx_1.0.bin", &sha, &md5));
  int rows = 0;
  for (auto& f : catalog)
    if (!strcmp(f.row, "xbox") && f.match == MATCH_MD5) { f.md5 = md5.c_str(); rows++; }
  ASSERT_EQ(1, rows);
  put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
      "com.rfandango.haku_x 10108 0 /data/user/0/com.rfandango.haku_x default 3003\n");
  mkdirs(root + "/data/data/com.rfandango.haku_x");
  const std::string console = root + "/data/data/com.rfandango.haku_x/files/console";

  InstallProgress p = install();
  std::string report = allLines(p);
  EXPECT_EQ(mcpx, get(console + "/mcpx.bin")) << report;
  EXPECT_EQ(bios, get(console + "/bios.bin")) << report;
  EXPECT_EQ(eeprom, get(console + "/eeprom.bin")) << report;
  EXPECT_FALSE(exists(console + "/mcpx_1.0.bin")) << report;
  EXPECT_FALSE(exists(console + "/Complex_4627.bin")) << report;
  EXPECT_FALSE(exists(console + "/flash.bin")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: mcpx_1.0.bin installed")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: Complex_4627.bin installed")) << report;
  EXPECT_FALSE(hasLine(p, "flash.bin")) << report;
  EXPECT_TRUE(std::any_of(p.lines.begin(), p.lines.end(), [](const std::string& l) {
    return l.find("not recognised: ") != std::string::npos && l.find("mcpx.bin") != std::string::npos;
  })) << report;
  EXPECT_EQ(0, p.conflicts) << report;

  // Again: the same files are already there, and the other BIOS still never replaces the first.
  p = install();
  report = allLines(p);
  EXPECT_TRUE(hasLine(p, "Xbox: mcpx_1.0.bin already installed")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: Complex_4627.bin already installed")) << report;
  EXPECT_EQ(bios, get(console + "/bios.bin")) << report;
  EXPECT_EQ(0, p.conflicts) << report;
}

// The Xbox BIOS names have a catalogue row for each size: a reinstall (after hakuX's data was cleared)
// puts back the one that was installed, of either size.
TEST_F(BiosE2e, AReinstallPutsBackAnXboxBiosOfEitherSize) {
  put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
      "com.rfandango.haku_x 10108 0 /data/user/0/com.rfandango.haku_x default 3003\n");
  mkdirs(root + "/data/data/com.rfandango.haku_x");
  const std::string installed = root + "/data/data/com.rfandango.haku_x/files/console/bios.bin";
  const std::string source = folder + "/xbox/Complex_4627.bin";
  for (const size_t size : {(size_t)262144, (size_t)1048576}) {
    const std::string bios = pattern(size, 41);
    put(source, bios);
    InstallProgress p = install();
    ASSERT_EQ(bios, get(installed)) << size << "\n" << allLines(p);
    ASSERT_EQ(0, unlink(installed.c_str()));
    p = install(true);
    EXPECT_EQ(bios, get(installed)) << size << "\n" << allLines(p);
    unlink(installed.c_str());
  }
}

// ---- GameCube (Dolphin) and the Xbox dashboard (hakuX), test 43's findings

namespace {

const char kIplHeader[] = "(C) 1999-2001 Nintendo.  All rights reserved.(C) 1999 ArtX Inc.  All rights reserved.";

// A 2 MiB GameCube IPL of nobody's: the console's header, then bytes in no catalogue, fonts at
// Dolphin's two offsets.
std::string iplImage(bool pal, unsigned seed) {
  std::string rom = pattern(kGcIplSize, seed);
  std::string head = std::string(kIplHeader) + (pal ? "PAL  Revision 1.0  " : "");
  head.resize(0x100, '\0');
  memcpy(&rom[0], head.data(), head.size());
  memcpy(&rom[0x1aff00], "Yay0", 4);
  memcpy(&rom[0x1fcf00], "Yay0", 4);
  return rom;
}

std::string zipOf(const std::vector<std::pair<std::string, std::string>>& members) {
  std::vector<nanotest::ZipMember> ms;
  for (const auto& m : members) {
    nanotest::ZipMember z;
    z.name = m.first;
    z.data.assign(m.second.begin(), m.second.end());
    z.method = 8;
    ms.push_back(z);
  }
  const std::vector<uint8_t> z = nanotest::makeZip(ms);
  return std::string(z.begin(), z.end());
}

// Removes a tree (no links followed).
void removeTree(const std::string& p) {
  struct stat st;
  if (lstat(p.c_str(), &st) != 0) return;
  if (S_ISDIR(st.st_mode)) {
    if (DIR* d = opendir(p.c_str())) {
      std::vector<std::string> names;
      while (dirent* e = readdir(d)) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name);
      closedir(d);
      for (const auto& n : names) removeTree(p + "/" + n);
    }
    rmdir(p.c_str());
  } else {
    unlink(p.c_str());
  }
}

class GcXboxE2e : public BiosE2e {
protected:
  void SetUp() override {
    BiosE2e::SetUp();
    put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
        "org.dolphinemu.dolphinemu 10109 0 /data/user/0/org.dolphinemu.dolphinemu default 3003\n"
        "com.rfandango.haku_x 10108 0 /data/user/0/com.rfandango.haku_x default 3003\n");
    mkdirs(root + "/data/data/org.dolphinemu.dolphinemu");
    mkdirs(root + "/data/data/com.rfandango.haku_x");
    dolphinFiles = media + "/Android/data/org.dolphinemu.dolphinemu/files";
    mkdirs(dolphinFiles);
    gc = dolphinFiles + "/GC";
    cdrive = root + "/data/data/com.rfandango.haku_x/files/native/hdd/Partition2";
  }
  std::string dolphinFiles, gc, cdrive;
};

// YabaSanshiro 2 (owner, build 51: "doesn't preinstall bios"): the Saturn BIOS goes to its own app folder,
// files/bios, and its setting (pref_bios_type "file", pref_bios_selected) follows, since it runs a built-in
// BIOS that cannot start most games until it is told otherwise.
class SaturnE2e : public BiosE2e {
protected:
  void SetUp() override {
    BiosE2e::SetUp();
    put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
        "org.devmiyax.yabasanshioro2 10110 0 /data/user/0/org.devmiyax.yabasanshioro2 default 3003\n");
    app = root + "/data/data/org.devmiyax.yabasanshioro2";
    mkdirs(app);
    bios = app + "/files/bios";
    prefsPath = app + "/shared_prefs/org.devmiyax.yabasanshioro2_preferences.xml";
    metaPath = app + "/shared_prefs/app_metadata.xml";
  }
  // A stand-in for a real Saturn BIOS image: the catalogue knows it by name and a synthetic SHA-1.
  std::string fake(const char* name, unsigned seed) {
    const std::string data = pattern(524288, seed);
    const size_t known = sha.size();
    for (auto& f : catalog)
      if (!strcmp(f.name, name) && !strcmp(f.row, "saturn")) {
        sha.push_back(sha1Hex(data.data(), data.size()));   // reserved room: catalog keeps pointing into sha
        f.sha1 = sha.back().c_str();
      }
    EXPECT_EQ(known + 1, sha.size()) << "the catalogue has no Saturn file " << name;
    put(folder + "/" + name, data);
    return data;
  }
  std::string prefs() { return get(prefsPath); }
  std::string app, bios, prefsPath, metaPath;
};

}  // namespace

// The owner's IPL.bin (test 43) is no Redump-verified dump: recognised by its header, installed to
// the folders of its region, and said to be unverified.
TEST_F(GcXboxE2e, AnyGameCubeIplIsRecognisedByItsHeader) {
  const std::string ntsc = iplImage(false, 21);
  put(folder + "/IPL.bin", ntsc);
  InstallProgress p = install();
  std::string report = allLines(p);
  EXPECT_EQ(ntsc, get(gc + "/USA/IPL.bin")) << report;
  EXPECT_EQ(ntsc, get(gc + "/JAP/IPL.bin")) << report;
  EXPECT_FALSE(exists(gc + "/EUR")) << report;
  EXPECT_TRUE(hasLine(p, "GameCube: IPL.bin installed")) << report;
  EXPECT_TRUE(hasLine(p, "IPL.bin is not a known good dump")) << report;
  EXPECT_FALSE(hasLine(p, "IPL.bin was not recognised")) << report;

  p = install();   // again: already there
  report = allLines(p);
  EXPECT_TRUE(hasLine(p, "GameCube: IPL.bin already installed")) << report;
  EXPECT_EQ(0, p.conflicts) << report;
}

TEST_F(GcXboxE2e, APalIplGoesToEurOnly) {
  const std::string pal = iplImage(true, 22);
  put(folder + "/gc/europe-ipl.bin", pal);   // any name
  const InstallProgress p = install();
  EXPECT_EQ(pal, get(gc + "/EUR/IPL.bin")) << allLines(p);
  EXPECT_FALSE(exists(gc + "/USA")) << allLines(p);
  EXPECT_FALSE(exists(gc + "/JAP")) << allLines(p);
}

// After Move Emulator Files to microSD, files/GC is a link to /storage/<card>/emulator_config/dolphin/GC:
// the IPL and the DSP ROMs go to the card's folder, the link stays a link.
TEST_F(GcXboxE2e, DolphinsMovedGcFolderGetsItsFilesOnTheCard) {
  const std::string cardGc = card + "/emulator_config/dolphin/GC";
  mkdirs(cardGc + "/USA/Card A");
  ASSERT_EQ(0, symlink("/storage/TEST-0001/emulator_config/dolphin/GC", gc.c_str()));
  const std::string ntsc = iplImage(false, 23), dsp = pattern(8192, 24);
  put(folder + "/IPL.bin", ntsc);
  put(folder + "/dsp_rom.bin", dsp);
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ(ntsc, get(cardGc + "/USA/IPL.bin")) << report;
  EXPECT_EQ(ntsc, get(cardGc + "/JAP/IPL.bin")) << report;
  EXPECT_EQ(dsp, get(cardGc + "/dsp_rom.bin")) << report;
  EXPECT_FALSE(hasLine(p, "Dolphin has no folder")) << report;
  struct stat st;
  ASSERT_EQ(0, lstat(gc.c_str(), &st));
  EXPECT_TRUE(S_ISLNK(st.st_mode));
  // The manifest names the card's copies, so a reinstall finds them.
  EXPECT_NE(std::string::npos, get(root + kManifestPath).find(cardGc + "/USA/IPL.bin"));
}

TEST_F(GcXboxE2e, AMovedGcFolderWithTheCardOutInstallsNothing) {
  ASSERT_EQ(0, symlink("/storage/OTHER-0002/emulator_config/dolphin/GC", gc.c_str()));
  put(folder + "/IPL.bin", iplImage(false, 25));
  const InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "Dolphin has no folder set up yet")) << allLines(p);
  EXPECT_FALSE(exists(root + "/mnt/media_rw/OTHER-0002")) << allLines(p);
}

// The move's links name the card's own mount when the emulators can write there (NanoSdMove's
// sdLinkTarget: /mnt/media_rw/<card>/emulator_config/dolphin/GC): the same card folder.
TEST_F(GcXboxE2e, DolphinsDirectGcLinkGetsItsFilesOnTheCard) {
  const std::string cardGc = card + "/emulator_config/dolphin/GC";
  mkdirs(cardGc + "/USA");
  ASSERT_EQ(0, symlink("/mnt/media_rw/TEST-0001/emulator_config/dolphin/GC", gc.c_str()));
  const std::string ntsc = iplImage(false, 29);
  put(folder + "/IPL.bin", ntsc);
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ(ntsc, get(cardGc + "/USA/IPL.bin")) << report;
  EXPECT_EQ(ntsc, get(cardGc + "/JAP/IPL.bin")) << report;
  EXPECT_FALSE(hasLine(p, "Dolphin has no folder")) << report;
  struct stat st;
  ASSERT_EQ(0, lstat(gc.c_str(), &st));
  EXPECT_TRUE(S_ISLNK(st.st_mode));
}

TEST_F(GcXboxE2e, ADirectGcLinkWithTheCardOutInstallsNothing) {
  ASSERT_EQ(0, symlink("/mnt/media_rw/OTHER-0002/emulator_config/dolphin/GC", gc.c_str()));
  put(folder + "/IPL.bin", iplImage(false, 30));
  const InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "Dolphin has no folder set up yet")) << allLines(p);
  EXPECT_FALSE(exists(root + "/mnt/media_rw/OTHER-0002")) << allLines(p);
}

// A file with a catalogue file's name and size whose contents no check knows is named with its system
// (test 43: the IPL.bin was at most one of "N other files"); font files are said to be unused.
TEST_F(GcXboxE2e, AKnownNameWithUnknownContentsIsSaid) {
  put(folder + "/IPL.bin", pattern(kGcIplSize, 26));   // no IPL header
  put(folder + "/font_western.bin", pattern(6478, 27));
  put(folder + "/aaa1.bin", pattern(512, 28));         // a catalogue size, nothing known
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_TRUE(hasLine(p, "GameCube: IPL.bin was not recognised (not a known dump)")) << report;
  EXPECT_TRUE(hasLine(p, "GameCube: font_western.bin is not used: Dolphin takes its fonts from IPL.bin")) << report;
  EXPECT_FALSE(exists(gc + "/USA/IPL.bin")) << report;
  bool other = false;
  for (const auto& l : p.lines)
    if (l.find("other files were not recognised: ") != std::string::npos) {
      other = true;
      EXPECT_EQ(std::string::npos, l.find("IPL.bin")) << l;
      EXPECT_NE(std::string::npos, l.find("aaa1.bin")) << l;
    }
  EXPECT_TRUE(other) << report;
}

// An arcade BIOS zip without the files its emulators need (an old set's, or one cut short) is said with its
// system, once; another zip (a game's) is not spoken of.
TEST_F(GcXboxE2e, AnArcadeBiosZipThatIsNotTheSetIsSaid) {
  put(folder + "/NeoGeo.zip", zipOf({{"readme.txt", "an old set"}}));
  put(folder + "/pgm.zip", "PK, and no more");
  put(folder + "/some game.zip", zipOf({{"game.bin", "a game"}}));
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_TRUE(hasLine(p, "Neo Geo: NeoGeo.zip was not recognised (not a known dump)")) << report;
  EXPECT_TRUE(hasLine(p, "pgm.zip was not recognised (not a known dump)")) << report;
  EXPECT_FALSE(hasLine(p, "some game.zip")) << report;
  EXPECT_EQ(2, p.unknown) << report;
  EXPECT_FALSE(hasLine(p, "other files were not recognised")) << report;
  std::vector<std::string> copied;
  findNamed(media, "neogeo.zip", &copied);
  EXPECT_TRUE(copied.empty()) << report;
}

// hakuX's dashboard, from a zip as its own install takes one: into C: (Partition2), names merged in
// any case with what is there, the zip's other files left out; never again once C: has one.
TEST_F(GcXboxE2e, DashboardZipGoesToHakuXsCDrive) {
  mkdirs(cdrive + "/XODASH");   // the core made it in capitals
  put(folder + "/my dashboard.zip", zipOf({{"5960/C/xboxdash.xbe", "xbe"},
                                           {"5960/C/xboxdashdata.185ead00/default.xip", "xip"},
                                           {"5960/C/xodash/xonlinedash.xbe", "online"},
                                           {"5960/E/UDATA/save.bin", "not C:"},
                                           {"readme.txt", "hello"}}));
  InstallProgress p = install();
  std::string report = allLines(p);
  EXPECT_EQ("xbe", get(cdrive + "/xboxdash.xbe")) << report;
  EXPECT_EQ("xip", get(cdrive + "/xboxdashdata.185ead00/default.xip")) << report;
  EXPECT_EQ("online", get(cdrive + "/XODASH/xonlinedash.xbe")) << report;
  EXPECT_FALSE(exists(cdrive + "/xodash")) << report;
  EXPECT_FALSE(exists(cdrive + "/E")) << report;
  EXPECT_FALSE(exists(cdrive + "/5960")) << report;
  EXPECT_FALSE(exists(cdrive + "/readme.txt")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: my dashboard.zip (xboxdash.xbe) installed")) << report;
  EXPECT_FALSE(hasLine(p, "no dashboard found")) << report;
  bool restorecon = false;
  for (const auto& c : rec.calls)
    if (c.size() == 3 && c[0] == "/system/bin/restorecon" && c[2] == cdrive) restorecon = true;
  EXPECT_TRUE(restorecon) << report;

  // C: has one now: left alone, whatever else the zip holds.
  unlink((cdrive + "/xboxdash.xbe").c_str());
  put(cdrive + "/XBOXDASH.XBE", "the user's own");
  p = install();
  report = allLines(p);
  EXPECT_EQ("the user's own", get(cdrive + "/XBOXDASH.XBE")) << report;
  EXPECT_FALSE(exists(cdrive + "/xboxdash.xbe")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: my dashboard.zip (xboxdash.xbe) already installed")) << report;

  // A reinstall (hakuX installed again: its files gone) puts it back from the zip.
  removeTree(root + "/data/data/com.rfandango.haku_x/files");
  install(true);
  EXPECT_EQ("xbe", get(cdrive + "/xboxdash.xbe"));
  EXPECT_EQ("online", get(cdrive + "/xodash/xonlinedash.xbe"));
}

TEST_F(GcXboxE2e, DashboardFolderAndWhatIsNotOne) {
  put(folder + "/xbox/C drive/xboxdash.xbe", "xbe");
  put(folder + "/xbox/C drive/xboxdashdata.185ead00/default.xip", "xip");
  put(folder + "/xbox/C drive/fonts/XBox Book.xtf", "font");
  put(folder + "/xbox/C drive/XODASH/xonlinedash.xbe", "online");
  put(folder + "/xbox/C drive/xboxdashdata.185ead00/sized.xip", pattern(512, 30));   // a catalogue size
  put(folder + "/xbox/C drive/E/UDATA/save.bin", pattern(512, 32));   // beside it, not the dashboard's
  put(folder + "/unknown.bin", pattern(512, 31));
  put(folder + "/loose/xboxdash.xbe", "alone");   // no data folder: not installed, said why
  put(folder + "/xbox_hdd.qcow2", "QFI");          // an image: hakuX's own import
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ("xbe", get(cdrive + "/xboxdash.xbe")) << report;
  EXPECT_EQ("font", get(cdrive + "/fonts/XBox Book.xtf")) << report;
  EXPECT_EQ("online", get(cdrive + "/XODASH/xonlinedash.xbe")) << report;
  EXPECT_FALSE(exists(cdrive + "/E")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: C drive (xboxdash.xbe) installed")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: xboxdash.xbe needs its xboxdashdata folder beside it; not installed")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: xbox_hdd.qcow2 is a hard disk image: import it with hakuX's own hard disk import")) << report;
  EXPECT_EQ(pattern(512, 30), get(cdrive + "/xboxdashdata.185ead00/sized.xip")) << report;
  // The dashboard's own files are not counted among the unrecognised ones, nor is the PS2 BIOS's
  // companion (my-ps2.nvm, recognised after the scan); another file is, the one beside the dashboard too.
  EXPECT_TRUE(hasLine(p, "PlayStation 2: my-ps2.nvm installed")) << report;
  EXPECT_TRUE(hasLine(p, "2 other files were not recognised: unknown.bin, save.bin")) << report;
  EXPECT_FALSE(hasLine(p, "sized.xip")) << report;
  EXPECT_FALSE(hasLine(p, "my-ps2.nvm, ")) << report;
  EXPECT_EQ(2, p.unknown) << report;
}

// The owner's way (test 43): the dashboard loose in the chosen folder. Only its own parts go to C:
// (xboxdash.xbe, xboxdashdata.*, xodash, fonts, audio), never the folder's other files.
TEST_F(GcXboxE2e, DashboardLooseInTheChosenFolderTakesOnlyItsOwnParts) {
  put(folder + "/XBOXDASH.XBE", "xbe");
  put(folder + "/xboxdashdata.185ead00/default.xip", "xip");
  put(folder + "/audio/MainAudio/a.wav", "wav");
  put(folder + "/fonts/Xbox.xtf", "font");
  put(folder + "/photos/me.jpg", "not the dashboard's");
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ("xbe", get(cdrive + "/XBOXDASH.XBE")) << report;
  EXPECT_EQ("xip", get(cdrive + "/xboxdashdata.185ead00/default.xip")) << report;
  EXPECT_EQ("wav", get(cdrive + "/audio/MainAudio/a.wav")) << report;
  EXPECT_EQ("font", get(cdrive + "/fonts/Xbox.xtf")) << report;
  for (const char* n : {"/photos", "/notes.txt", "/lynx-boot.bin", "/sub", "/my-ps2.bin", "/PSP2UPDAT.PUP"})
    EXPECT_FALSE(exists(cdrive + n)) << n << "\n" << report;
  EXPECT_TRUE(hasLine(p, "Xbox: bios (xboxdash.xbe) installed")) << report;
  EXPECT_FALSE(hasLine(p, "needs its xboxdashdata")) << report;
}

// A zip with an xboxdash.xbe and no data folder is said, never dropped without a word.
TEST_F(GcXboxE2e, ADashboardZipWithNoDataFolderIsSaid) {
  put(folder + "/dash.zip", zipOf({{"C/xboxdash.xbe", "xbe"}, {"C/xodash/xonlinedash.xbe", "online"}}));
  const InstallProgress p = install();
  EXPECT_FALSE(exists(cdrive)) << allLines(p);
  EXPECT_TRUE(hasLine(p, "Xbox: xboxdash.xbe (dash.zip) needs its xboxdashdata folder beside it; not installed")) << allLines(p);
}

// A dashboard whose other files did not all go in (a cancel here, after its first file) gets no
// xboxdash.xbe, which is written last ('.' sorts before "data"), so neither hakuX nor the next install
// takes C: as holding one; the report says it could not be installed.
TEST_F(GcXboxE2e, APartlyInstalledDashboardHasNoXbeAndIsNotCalledInstalled) {
  put(folder + "/C/xboxdash.xbe", "xbe");
  put(folder + "/C/xboxdashdata.185ead00/a.xip", "a");
  put(folder + "/C/xboxdashdata.185ead00/default.xip", "xip");
  env.wakeThrottled = [&]() {   // cancelled as its second file starts
    std::lock_guard<std::mutex> lk(shared.mu);
    if (shared.progress.current == "default.xip" && shared.progress.scanned == shared.progress.total) shared.cancel = true;
  };
  InstallProgress p = install();
  std::string report = allLines(p);
  EXPECT_TRUE(hasLine(p, "Install cancelled.")) << report;
  EXPECT_EQ("a", get(cdrive + "/xboxdashdata.185ead00/a.xip")) << report;
  EXPECT_FALSE(exists(cdrive + "/xboxdash.xbe")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: C (xboxdash.xbe) could not be installed")) << report;
  EXPECT_FALSE(hasLine(p, "Xbox: C (xboxdash.xbe) installed")) << report;
  // The next install finishes it.
  env.wakeThrottled = nullptr;
  p = install();
  report = allLines(p);
  EXPECT_EQ("xip", get(cdrive + "/xboxdashdata.185ead00/default.xip")) << report;
  EXPECT_EQ("xbe", get(cdrive + "/xboxdash.xbe")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: C (xboxdash.xbe) installed")) << report;
}

// A known good IPL already in place beside an unverified one in the folder: "not a known good dump"
// would be about a file Dolphin does not use, so it is not said.
TEST_F(GcXboxE2e, AKnownIplInPlaceIsNotCalledUnverified) {
  const std::string known = pattern(kGcIplSize, 33);
  for (auto& f : catalog)
    if (!strcmp(f.row, "gc") && f.match == MATCH_SHA1 && !strcmp(f.desc, "NTSC v1.2 (USA, Japan)")) {
      sha.push_back(sha1Hex(known.data(), known.size()));   // reserved room: catalog keeps pointing into sha
      f.sha1 = sha.back().c_str();
    }
  put(gc + "/USA/IPL.bin", known);
  put(gc + "/JAP/IPL.bin", known);
  put(folder + "/IPL.bin", iplImage(false, 34));
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ(known, get(gc + "/USA/IPL.bin")) << report;
  EXPECT_TRUE(hasLine(p, "GameCube: IPL.bin already installed")) << report;
  EXPECT_FALSE(hasLine(p, "not a known good dump")) << report;
}

// A Brazil (MPAL) IPL that is no known dump is an NTSC one to Dolphin: USA/ and JAP/, never EUR/.
TEST_F(GcXboxE2e, AnUnknownMpalIplGoesToTheNtscFolders) {
  std::string rom = iplImage(false, 35);
  const std::string head = std::string(kIplHeader) + "MPAL Revision 1.1  ";
  memcpy(&rom[0], head.data(), head.size());
  put(folder + "/IPL.bin", rom);
  const InstallProgress p = install();
  EXPECT_EQ(rom, get(gc + "/USA/IPL.bin")) << allLines(p);
  EXPECT_FALSE(exists(gc + "/EUR")) << allLines(p);
}

// Test 43: the owner's Xbox files (MCPX, BIOS, EEPROM) were taken for the dashboard. With Xbox files
// and no dashboard anywhere, the report says what hakuX takes as one.
TEST_F(GcXboxE2e, XboxFilesWithoutADashboardSaySo) {
  put(folder + "/bios.bin", pattern(1048576, 29));
  InstallProgress p = install();
  EXPECT_TRUE(exists(root + "/data/data/com.rfandango.haku_x/files/console/bios.bin")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "Xbox: no dashboard found (xboxdash.xbe with its xboxdashdata folder, as a folder or zip). "
                         "hakuX plays games without it.")) << allLines(p);
  put(cdrive + "/xboxdash.xbe", "there");   // hakuX has one: nothing to say
  p = install();
  EXPECT_FALSE(hasLine(p, "no dashboard found")) << allLines(p);
}

// ---- A platform layout (CU-EMU-DEFS-6): Linux's places, as the EmulatorPaths seam's biosLayout gives them

// With no packages.list, the platform says which emulators are there (here RetroArch and SeedlessDS, as
// their definitions would); each goes to the folder the layout fixes, under /storage, and the
// manifest to the layout's folder. Android's places get nothing: no app folder and no Android
// manifest. Emulators the layout does not name are not installed, even when Android's
// packages.list (left in the fixture) lists them.
TEST_F(BiosE2e, PlatformLayoutUsesItsOwnFoldersAndEmulators) {
  const std::string linuxRa = "/storage/X/emulator_config/retroarch/system";
  const std::string linuxDs = "/storage/.local/share/seedlessds/system";
  const std::string manifestDir = "/storage/.config/thimsy/nano_bios";
  mkdirs(root + "/storage/.config/thimsy");
  env.layout.packagesList = "";
  env.layout.installed = [](const std::string& pkg) {
    return pkg == "com.retroarch.aarch64" || pkg == "com.seedlessds.app";
  };
  env.layout.slotDirs = {{"retroarch", linuxRa}, {"seedlessds", linuxDs}};
  env.layout.allowedRoots = {"/storage"};
  env.layout.manifestDir = manifestDir;
  env.layout.scummvmIni = "/storage/.config/scummvm/scummvm.ini";
  env.layout.scummvmExtraDefault = "/storage/.config/scummvm/extra";

  // A PSX BIOS, the DS BIOS (the fixture's firmware.bin is a DS one) and a GameCube IPL.
  const std::string psx = pattern(524288, 30), bios7 = pattern(16384, 31), bios9 = pattern(4096, 32);
  const std::string shaPsx = sha1Hex(psx.data(), psx.size()), sha7 = sha1Hex(bios7.data(), bios7.size()),
                    sha9 = sha1Hex(bios9.data(), bios9.size());
  for (auto& f : catalog) {
    if (!strcmp(f.row, "psx") && !strcmp(f.name, "scph5501.bin")) f.sha1 = shaPsx.c_str();
    if (!strcmp(f.row, "nds") && !strcmp(f.name, "bios7.bin")) f.sha1 = sha7.c_str();
    if (!strcmp(f.row, "nds") && !strcmp(f.name, "bios9.bin")) f.sha1 = sha9.c_str();
  }
  put(folder + "/psx/scph5501.bin", psx);
  put(folder + "/ds/arm7.bin", bios7);
  put(folder + "/ds/arm9.bin", bios9);
  put(folder + "/gc/IPL.bin", iplImage(false, 34));

  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_TRUE(p.done) << report;
  EXPECT_EQ(psx, get(root + linuxRa + "/scph5501.bin")) << report;
  EXPECT_EQ(lynx, get(root + linuxRa + "/lynxboot.img")) << report;
  EXPECT_EQ(bios7, get(root + linuxDs + "/nds_bios_arm7.bin")) << report;
  EXPECT_EQ(bios9, get(root + linuxDs + "/nds_bios_arm9.bin")) << report;
  EXPECT_TRUE(exists(root + linuxDs + "/nds_firmware.bin")) << report;
  EXPECT_EQ(0, p.conflicts) << report;

  // Nothing in Android's places.
  EXPECT_FALSE(exists(raSystem)) << report;
  EXPECT_FALSE(exists(seedless)) << report;
  EXPECT_FALSE(exists(armsx2Bios + "/my-ps2.bin")) << report;
  EXPECT_FALSE(exists(root + kManifestPath)) << report;
  // The emulators the layout does not name.
  EXPECT_TRUE(hasLine(p, "ARMSX2 not installed")) << report;
  EXPECT_TRUE(hasLine(p, "Dolphin not installed")) << report;
  EXPECT_TRUE(hasLine(p, "ScummVM not installed")) << report;
  EXPECT_FALSE(exists(root + "/storage/.config/scummvm/extra")) << report;

  // The manifest, in the layout's folder, names the Linux targets.
  const std::string manifest = get(root + manifestDir + "/" + kManifestName);
  njson::Value m;
  ASSERT_TRUE(njson::parse(manifest, &m)) << manifest;
  EXPECT_NE(std::string::npos, manifest.find(root + linuxRa + "/scph5501.bin")) << manifest;
}

TEST_F(SaturnE2e, TheBiosGoesToYabaSanshiro2AndItsSettingNamesTheRegionsFile) {
  const std::string usa = fake("mpr-17933.bin", 41), jpn = fake("sega_101.bin", 42);
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ(usa, get(bios + "/mpr-17933.bin")) << report;
  EXPECT_EQ(jpn, get(bios + "/sega_101.bin")) << report;
  EXPECT_EQ(usa, get(raSystem + "/mpr-17933.bin")) << report;   // Beetle Saturn's as before
  EXPECT_FALSE(hasLine(p, "YabaSanshiro 2 not installed")) << report;
  const std::string x = prefs();
  EXPECT_NE(std::string::npos, x.find("<string name=\"pref_bios_type\">file</string>")) << x;
  EXPECT_NE(std::string::npos, x.find("<string name=\"pref_bios_selected\">mpr-17933.bin</string>")) << x;   // Europe
  EXPECT_NE(std::string::npos, x.find("<string name=\"pref_bios_filename\">mpr-17933.bin</string>")) << x;
  EXPECT_EQ(1u, rec.forceStopped().count("org.devmiyax.yabasanshioro2"));
  // The app's first start must not take the settings for an old release's and reset them.
  EXPECT_NE(std::string::npos, get(metaPath).find("<int name=\"last_version_code\" value=\"372\" />")) << get(metaPath);
}

TEST_F(SaturnE2e, AVersionNoteTheAppMadeIsKept) {
  fake("mpr-17933.bin", 48);
  put(metaPath, "<map>\n    <int name=\"last_version_code\" value=\"380\" />\n</map>\n");
  install();
  EXPECT_NE(std::string::npos, get(metaPath).find("value=\"380\"")) << get(metaPath);
  EXPECT_EQ(std::string::npos, get(metaPath).find("372")) << get(metaPath);
}

TEST_F(SaturnE2e, ADeviceInJapanTakesTheJapaneseFile) {
  env.region = REGION_JPN;
  fake("mpr-17933.bin", 43);
  fake("sega_101.bin", 44);
  install();
  EXPECT_NE(std::string::npos, prefs().find("<string name=\"pref_bios_selected\">sega_101.bin</string>")) << prefs();
}

TEST_F(SaturnE2e, AChoiceMadeInTheAppIsKeptAndAGoneFileIsReplaced) {
  fake("mpr-17933.bin", 45);
  put(prefsPath, "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
                 "    <string name=\"pref_bios_type\">builtin</string>\n</map>\n");
  install();
  EXPECT_NE(std::string::npos, prefs().find("<string name=\"pref_bios_type\">builtin</string>")) << prefs();
  EXPECT_EQ(std::string::npos, prefs().find("pref_bios_selected")) << prefs();
  EXPECT_TRUE(exists(bios + "/mpr-17933.bin"));   // the file is there for when it is wanted
  EXPECT_EQ(0u, rec.forceStopped().count("org.devmiyax.yabasanshioro2"));
  // A file chosen that is still there: left alone. One that is gone: the region's file instead.
  put(bios + "/mine.bin", "mine");
  put(prefsPath, "<map>\n    <string name=\"pref_bios_type\">file</string>\n"
                 "    <string name=\"pref_bios_selected\">mine.bin</string>\n</map>\n");
  install();
  EXPECT_NE(std::string::npos, prefs().find("<string name=\"pref_bios_selected\">mine.bin</string>")) << prefs();
  unlink((bios + "/mine.bin").c_str());
  install();
  EXPECT_NE(std::string::npos, prefs().find("<string name=\"pref_bios_selected\">mpr-17933.bin</string>")) << prefs();
}

TEST_F(SaturnE2e, TheSpareNameIsTakenWhenItIsAllThereIs) {
  const std::string spare = fake("saturn_bios.bin", 46);
  install();
  EXPECT_EQ(spare, get(bios + "/saturn_bios.bin"));
  EXPECT_NE(std::string::npos, prefs().find("<string name=\"pref_bios_selected\">saturn_bios.bin</string>")) << prefs();
}

TEST_F(SaturnE2e, WithoutTheAppNothingIsMadeForIt) {
  put(root + "/data/system/packages.list",
      "com.retroarch.aarch64 10101 0 /data/user/0/com.retroarch.aarch64 default:targetSdkVersion=34 3003\n");
  fake("mpr-17933.bin", 47);
  const InstallProgress p = install();
  EXPECT_FALSE(exists(bios)) << allLines(p);
  EXPECT_FALSE(exists(prefsPath));
  EXPECT_TRUE(hasLine(p, "YabaSanshiro 2 not installed")) << allLines(p);
}

// ---- YabaSanshiro 2 on Linux (CU-YABA2-LINUX-1): the BIOS goes to the standalone's bios folder, as
// the layout fixes it, and its settings file (yabasanshiro2.ini beside that folder) names the
// region's file: unset, gone or path-like takes it, a built-in BIOS chosen there stays, and a missing
// file gets the one line (the frontend adds its other defaults at its next start). Nothing of
// Android's (the app's data folder, its prefs, its version note) is made.
namespace {

class SaturnLinuxE2e : public BiosE2e {
protected:
  void SetUp() override {
    BiosE2e::SetUp();
    mkdirs(root + "/storage/.config/thimsy");
    env.layout.packagesList = "";
    env.layout.installed = [](const std::string& pkg) { return pkg == "org.devmiyax.yabasanshioro2"; };
    env.layout.slotDirs = {{"yabasanshiro2", "/storage/.config/yabasanshiro2/bios"}};
    env.layout.yaba2Ini = "/storage/.config/yabasanshiro2/yabasanshiro2.ini";
    env.layout.allowedRoots = {"/storage"};
    env.layout.manifestDir = "/storage/.config/thimsy/nano_bios";
    env.layout.scummvmIni = "/storage/.config/scummvm/scummvm.ini";
    env.layout.scummvmExtraDefault = "/storage/.config/scummvm/extra";
    bios = root + "/storage/.config/yabasanshiro2/bios";
    ini = root + "/storage/.config/yabasanshiro2/yabasanshiro2.ini";
  }
  std::string fake(const char* name, unsigned seed) {
    const std::string data = pattern(524288, seed);
    const size_t known = sha.size();
    for (auto& f : catalog)
      if (!strcmp(f.name, name) && !strcmp(f.row, "saturn")) {
        sha.push_back(sha1Hex(data.data(), data.size()));   // reserved room: catalog keeps pointing into sha
        f.sha1 = sha.back().c_str();
      }
    EXPECT_EQ(known + 1, sha.size()) << "the catalogue has no Saturn file " << name;
    put(folder + "/" + name, data);
    return data;
  }
  std::string bios, ini;
};

}  // namespace

TEST_F(SaturnLinuxE2e, AMissingSettingsFileGetsTheRegionsFile) {
  const std::string eur = fake("mpr-17933.bin", 51);
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ(eur, get(bios + "/mpr-17933.bin")) << report;
  EXPECT_EQ("bios=mpr-17933.bin\n", get(ini)) << report;
  EXPECT_FALSE(exists(root + "/data/data/org.devmiyax.yabasanshioro2/shared_prefs")) << report;
}

TEST_F(SaturnLinuxE2e, AnUnsetBiosIsSetAndTheOtherSettingsKept) {
  fake("mpr-17933.bin", 52);
  mkdirs(bios);
  put(ini, "filter=7\nbios=\nvolume=80\n");
  const InstallProgress p = install();
  EXPECT_EQ("filter=7\nbios=mpr-17933.bin\nvolume=80\n", get(ini)) << allLines(p);
}

TEST_F(SaturnLinuxE2e, TheBuiltInBiosChosenIsKept) {
  fake("mpr-17933.bin", 53);
  mkdirs(bios);
  put(ini, "bios=builtin\n");
  const InstallProgress p = install();
  EXPECT_TRUE(exists(bios + "/mpr-17933.bin")) << allLines(p);   // there for when it is wanted
  EXPECT_EQ("bios=builtin\n", get(ini)) << allLines(p);
}

TEST_F(SaturnLinuxE2e, AGoneOrPathLikeBiosIsReplacedAndAPresentOneKept) {
  fake("mpr-17933.bin", 54);
  mkdirs(bios);
  put(bios + "/mine.bin", "mine");
  put(ini, "bios=mine.bin\n");
  install();
  EXPECT_EQ("bios=mine.bin\n", get(ini));
  put(ini, "bios=gone.bin\n");
  install();
  EXPECT_EQ("bios=mpr-17933.bin\n", get(ini));
  put(ini, "bios=../../../etc/x.bin\n");
  install();
  EXPECT_EQ("bios=mpr-17933.bin\n", get(ini));
}

TEST_F(SaturnLinuxE2e, TheLayoutsSettingsFileIsUsedWhereverItIs) {
  fake("mpr-17933.bin", 55);
  mkdirs(root + "/storage/yaba/conf");
  env.layout.yaba2Ini = "/storage/yaba/conf/settings.ini";
  const InstallProgress p = install();
  EXPECT_EQ("bios=mpr-17933.bin\n", get(root + "/storage/yaba/conf/settings.ini")) << allLines(p);
  EXPECT_FALSE(exists(ini)) << allLines(p);
}

TEST_F(SaturnLinuxE2e, NoSettingsFileWritesNoSetting) {
  const std::string eur = fake("mpr-17933.bin", 56);
  env.layout.yaba2Ini.clear();
  const InstallProgress p = install();
  EXPECT_EQ(eur, get(bios + "/mpr-17933.bin")) << allLines(p);
  EXPECT_FALSE(exists(ini)) << allLines(p);
  EXPECT_FALSE(exists(root + "/data/data/org.devmiyax.yabasanshioro2")) << allLines(p);   // nor Android's
}

// ---- Joey64's 64DD IPL (CU-JOEY64-LINUX-6): a layout-only slot ----

namespace {

// A 64DD IPL stand-in: the catalogue knows it by its size and a synthetic SHA-1.
std::string fake64dd(std::vector<File>* catalog, std::vector<std::string>* sha, const std::string& folder) {
  const std::string data = pattern(4194304, 51);
  const size_t known = sha->size();
  for (auto& f : *catalog)
    if (!strcmp(f.row, "64dd") && !strcmp(f.name, "64DD_IPL.bin")) {
      sha->push_back(sha1Hex(data.data(), data.size()));   // reserved room: the catalogue keeps pointing into sha
      f.sha1 = sha->back().c_str();
    }
  EXPECT_EQ(known + 1, sha->size()) << "the catalogue has no 64DD_IPL.bin";
  put(folder + "/64dd/ipl.n64", data);
  return data;
}

}  // namespace

// Android: Joey64 is installed (Medium and Heavy) but asks for its 64DD IPL itself (joey64-4), and the
// firmware's layout fixes no folder for its slot. The installer skips the slot without a word: no "Joey64
// has no folder set up yet", nothing written in its app folder, and a manifest reinstall still ends
// (its marker goes) because nothing waits for a Joey64 folder.
TEST_F(BiosE2e, Joey64sSlotIsSilentOnTheFirmware) {
  put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
      "com.joeysretro.joey64 10111 0 /data/user/0/com.joeysretro.joey64 default 3003\n");
  mkdirs(root + "/data/data/com.joeysretro.joey64/files");
  const std::string ipl = fake64dd(&catalog, &sha, folder);
  InstallProgress p = install();
  std::string report = allLines(p);
  EXPECT_TRUE(p.done) << report;
  EXPECT_EQ(ipl, get(raSystem + "/Mupen64plus/IPL.n64")) << report;   // RetroArch's, as before
  EXPECT_FALSE(hasLine(p, "Joey64 has no folder")) << report;
  EXPECT_FALSE(hasLine(p, "Joey64 not installed")) << report;
  std::vector<std::string> copies;
  findNamed(root, "IPL_JPN.n64", &copies);
  EXPECT_TRUE(copies.empty()) << report;
  // A reinstall from the manifest (after a move) is done when every folder was there.
  unlink((raSystem + "/Mupen64plus/IPL.n64").c_str());
  put(root + kReinstallMarker, "");
  p = install(true);
  report = allLines(p);
  EXPECT_EQ(ipl, get(raSystem + "/Mupen64plus/IPL.n64")) << report;
  EXPECT_FALSE(exists(root + kReinstallMarker)) << report;
}

// Linux: Joey64's definition names its data folder's bios/ ({card}/emulator_config/joey64/bios), and the
// IPL goes there under the name Joey64's own import gives it. With no folder for the slot (no card and no
// no_card_dir) the slot is skipped as on the firmware.
TEST_F(BiosE2e, Joey64sSlotUsesTheLayoutsFolder) {
  const std::string joey = "/storage/X/emulator_config/joey64/bios";
  mkdirs(root + "/storage/.config/thimsy");
  env.layout.packagesList = "";
  env.layout.installed = [](const std::string& pkg) { return pkg == "com.joeysretro.joey64"; };
  env.layout.slotDirs = {{"joey64", joey}};
  env.layout.allowedRoots = {"/storage"};
  env.layout.manifestDir = "/storage/.config/thimsy/nano_bios";
  const std::string ipl = fake64dd(&catalog, &sha, folder);
  InstallProgress p = install();
  std::string report = allLines(p);
  EXPECT_TRUE(p.done) << report;
  EXPECT_EQ(ipl, get(root + joey + "/IPL_JPN.n64")) << report;
  EXPECT_FALSE(hasLine(p, "Joey64 has no folder")) << report;
  EXPECT_FALSE(hasLine(p, "Joey64 not installed")) << report;
  EXPECT_NE(std::string::npos, get(root + "/storage/.config/thimsy/nano_bios/" + kManifestName)
                                   .find(root + joey + "/IPL_JPN.n64")) << report;

  // No folder for it: nothing said, nothing written.
  unlink((root + joey + "/IPL_JPN.n64").c_str());
  env.layout.slotDirs.clear();
  p = install();
  report = allLines(p);
  EXPECT_FALSE(exists(root + joey + "/IPL_JPN.n64")) << report;
  EXPECT_FALSE(hasLine(p, "Joey64 has no folder")) << report;
  EXPECT_FALSE(hasLine(p, "Joey64 not installed")) << report;
}

// hakuX on Linux (CU-HAKUX-LINUX-4): the console files go where its definition says, not in Android's app folder.
TEST_F(BiosE2e, HakuXsConsoleFilesUseTheLayoutsFolder) {
  const std::string console = "/storage/.local/share/hakux/files/console";
  mkdirs(root + "/storage/.config/thimsy");
  env.layout.packagesList = "";
  env.layout.installed = [](const std::string& pkg) { return pkg == "com.rfandango.haku_x"; };
  env.layout.slotDirs = {{"hakux", console}, {"hakux_c", "/storage/CARD/emulator_config/hakux/native/hdd/Partition2"}};
  env.layout.allowedRoots = {"/storage"};
  env.layout.manifestDir = "/storage/.config/thimsy/nano_bios";
  const std::string eeprom = pattern(256, 77);
  put(folder + "/xbox/eeprom.bin", eeprom);
  const InstallProgress p = install();
  EXPECT_TRUE(p.done) << allLines(p);
  EXPECT_EQ(eeprom, get(root + console + "/eeprom.bin")) << allLines(p);
}

// ---- PR 160 round six: settings that cannot be read, a layout's folders, a dashboard cut short ----

namespace {

// A settings file that is there but is never read (appFileRead takes less than 64 MiB): a sparse one.
void unreadable(const std::string& p) {
  put(p, "the user's settings");
  ASSERT_EQ(0, truncate(p.c_str(), 64ll << 20)) << p;
}

// Still the file unreadable() made: its size and its first bytes.
bool untouched(const std::string& p) {
  struct stat st;
  if (lstat(p.c_str(), &st) != 0 || st.st_size != (off_t)(64ll << 20)) return false;
  char head[19] = {};
  const int fd = open(p.c_str(), O_RDONLY);
  const bool ok = fd >= 0 && read(fd, head, sizeof(head)) == (ssize_t)sizeof(head);
  if (fd >= 0) close(fd);
  return ok && !memcmp(head, "the user's settings", sizeof(head));
}

}  // namespace

// A settings file that is there but cannot be read is never replaced by one holding a single setting.
TEST_F(BiosE2e, ASettingsFileThatCannotBeReadIsLeftAsItIs) {
  const std::string armsx2 = root + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml";
  const std::string scummvm = root + "/data/data/org.scummvm.scummvm/files/scummvm.ini";
  unreadable(armsx2);
  unreadable(scummvm);
  const InstallProgress p = install();
  EXPECT_EQ(ps2, get(armsx2Bios + "/my-ps2.bin")) << allLines(p);   // the BIOS itself goes in
  EXPECT_TRUE(untouched(armsx2)) << allLines(p);
  EXPECT_TRUE(untouched(scummvm)) << allLines(p);
  EXPECT_FALSE(hasLine(p, "ARMSX2 uses")) << allLines(p);
}

// SharedPreferences' backup stands for the file: one that cannot be read keeps both.
TEST_F(BiosE2e, ABackupThatCannotBeReadKeepsTheSettings) {
  const std::string armsx2 = root + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml";
  const std::string was = get(armsx2);
  unreadable(armsx2 + ".bak");
  const InstallProgress p = install();
  EXPECT_EQ(was, get(armsx2)) << allLines(p);
  EXPECT_TRUE(untouched(armsx2 + ".bak")) << allLines(p);
}

// ARMSX2 saves the user's choice as it is stopped: read again after the stop, and kept.
TEST_F(BiosE2e, AChoiceSavedAsTheAppStopsIsKept) {
  const std::string armsx2 = root + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml";
  put(armsx2Bios + "/mine.bin", "mine");
  const std::string chosen = "<map>\n    <string name=\"bios\">/storage/emulated/0/Android/data/com.armsx2/files/bios/mine.bin</string>\n</map>\n";
  env.run = [&](const std::vector<std::string>& args, std::string*, int) {
    if (args.size() == 3 && args[1] == "force-stop" && args[2] == "com.armsx2") put(armsx2, chosen);
    return 0;
  };
  const InstallProgress p = install();
  EXPECT_EQ(chosen, get(armsx2)) << allLines(p);
}

TEST_F(SaturnE2e, SettingsThatCannotBeReadAreLeftAsTheyAre) {
  fake("mpr-17933.bin", 61);
  unreadable(prefsPath);
  const InstallProgress p = install();
  EXPECT_TRUE(exists(bios + "/mpr-17933.bin")) << allLines(p);
  EXPECT_TRUE(untouched(prefsPath)) << allLines(p);
}

TEST_F(SaturnLinuxE2e, SettingsThatCannotBeReadAreLeftAsTheyAre) {
  fake("mpr-17933.bin", 62);
  mkdirs(bios);
  unreadable(ini);
  const InstallProgress p = install();
  EXPECT_TRUE(exists(bios + "/mpr-17933.bin")) << allLines(p);
  EXPECT_TRUE(untouched(ini)) << allLines(p);
}

// After a cancel no setting is written; the next install, which finds the file there, writes it.
TEST_F(SaturnE2e, ACancelWritesNoSettingAndTheNextInstallDoes) {
  fake("mpr-17933.bin", 63);
  mkdirs(bios);
  put(bios + "/mpr-17933.bin", get(folder + "/mpr-17933.bin"));
  env.wakeThrottled = [&]() {
    std::lock_guard<std::mutex> lk(shared.mu);
    if (shared.progress.scanned == shared.progress.total) shared.cancel = true;   // every file recognised
  };
  install();
  EXPECT_FALSE(exists(prefsPath));
  env.wakeThrottled = nullptr;
  install();
  EXPECT_NE(std::string::npos, prefs().find("<string name=\"pref_bios_selected\">mpr-17933.bin</string>")) << prefs();
}

// Linux: the N64 emulator's definition answers to M64Plus FZ's name and names no BIOS folder. Its slot is
// skipped; the 64DD IPL never goes to Android's folder, which no program there reads.
TEST_F(BiosE2e, ALayoutThatFixesNoFolderGetsNothingInAndroidsPlaces) {
  mkdirs(root + "/storage/.config/thimsy");
  env.layout.packagesList = "";
  env.layout.installed = [](const std::string& pkg) { return pkg == "org.mupen64plusae.v3.fzurita"; };
  env.layout.slotDirs.clear();
  env.layout.allowedRoots = {"/storage"};
  env.layout.manifestDir = "/storage/.config/thimsy/nano_bios";
  mkdirs(media + "/Android/data/org.mupen64plusae.v3.fzurita/files");
  fake64dd(&catalog, &sha, folder);
  const InstallProgress p = install();
  std::vector<std::string> made;
  findNamed(media + "/Android/data/org.mupen64plusae.v3.fzurita/files", "", &made);   // any name
  EXPECT_TRUE(made.empty()) << allLines(p);
  EXPECT_FALSE(hasLine(p, "has no folder set up yet")) << allLines(p);
  EXPECT_EQ("<map />\n", get(root + "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml"));
}

// A dashboard with a file that cannot be taken (its folders deeper than eight) is not complete: its other
// files go in, its xboxdash.xbe does not, and the report says it could not be installed.
TEST_F(GcXboxE2e, ADashboardWithAPartThatCannotBeTakenHasNoXbe) {
  put(folder + "/C/xboxdash.xbe", "xbe");
  put(folder + "/C/xboxdashdata.185ead00/default.xip", "xip");
  put(folder + "/C/xboxdashdata.185ead00/a/b/c/d/e/f/g/h/deep.xip", "deep");
  const InstallProgress p = install();
  const std::string report = allLines(p);
  EXPECT_EQ("xip", get(cdrive + "/xboxdashdata.185ead00/default.xip")) << report;
  EXPECT_FALSE(exists(cdrive + "/xboxdash.xbe")) << report;
  EXPECT_TRUE(hasLine(p, "Xbox: C (xboxdash.xbe) could not be installed")) << report;
}

// A reinstall whose copy fails (a card pulled out; here a file in the folder's place) stays pending for the
// next start, which finishes it.
TEST_F(GcXboxE2e, AReinstallWhoseCopyFailsStaysPending) {
  install();
  ASSERT_EQ(lynx, get(raSystem + "/lynxboot.img"));
  removeTree(raSystem);
  put(raSystem, "in the way");
  put(root + kReinstallMarker, "");
  install(true);
  EXPECT_TRUE(exists(root + kReinstallMarker));
  unlink(raSystem.c_str());
  install(true);
  EXPECT_EQ(lynx, get(raSystem + "/lynxboot.img"));
  EXPECT_FALSE(exists(root + kReinstallMarker));
}

// Files known by name alone (here PSP fonts): an empty one is not taken, so it never keeps the real one out,
// and of several of one name the largest is.
TEST_F(BiosE2e, AnEmptyOrShorterFileDoesNotTakeTheRealOnesPlace) {
  const std::string font = "/storage/X/PSP/flash0/font";
  mkdirs(root + "/storage/.config/thimsy");
  env.layout.packagesList = "";
  env.layout.installed = [](const std::string& pkg) { return pkg == "org.ppsspp.ppsspp"; };
  env.layout.slotDirs = {{"ppsspp_font", font}};
  env.layout.allowedRoots = {"/storage"};
  env.layout.manifestDir = "/storage/.config/thimsy/nano_bios";
  put(folder + "/a/ltn0.pgf", "");
  put(folder + "/b/ltn0.pgf", pattern(900, 40));
  put(folder + "/c/ltn0.pgf", pattern(4000, 41));
  put(folder + "/a/ltn1.pgf", "");
  const InstallProgress p = install();
  EXPECT_EQ(pattern(4000, 41), get(root + font + "/ltn0.pgf")) << allLines(p);
  EXPECT_FALSE(exists(root + font + "/ltn1.pgf")) << allLines(p);
  EXPECT_EQ(0, p.conflicts) << allLines(p);
}

// A PS Vita package that broke off as it was downloaded is said, and Vita3K (which would install what there
// is of it) is not started.
TEST_F(BiosE2e, APsVitaPackageCutShortIsNotGivenToVita3K) {
  const std::string list = root + "/data/system/packages.list";
  put(list, get(list) + "org.vita3k.emulator 10110 0 /data/user/0/org.vita3k.emulator default:targetSdkVersion=34 3003\n");
  unlink((folder + "/PSP2UPDAT.PUP").c_str());
  std::string pup(3 << 19, '\0');
  memcpy(&pup[0], "SCEUF", 5);
  pup[0x12] = 0x65; pup[0x13] = 0x03;   // 3.65
  pup[0x18] = 1;                        // one part
  pup[0x89] = 0x01;                     // at 0x100
  pup[0x93] = 0x07;                     // of 112 MB
  put(folder + "/PSVUPDAT.PUP", pup);
  const InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "PSVUPDAT.PUP (3.65) could not be installed")) << allLines(p);
  for (const auto& c : rec.calls)
    for (const auto& a : c) EXPECT_EQ(std::string::npos, a.find("vita3k")) << a;
}

// ---- PR 160 round nine: an emulator left open behind the home (Env::keptOpen) ----

// Its game may not be saved: it is neither stopped nor given a setting, and the report says so. The BIOS
// goes in, and the next install, with it closed, makes the setting.
TEST_F(BiosE2e, AnOpenEmulatorIsLeftAloneAndSetUpByTheNextInstall) {
  const std::string armsx2 = root + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml", was = get(armsx2);
  env.keptOpen = [](const std::string& pkg) { return pkg == "com.armsx2"; };
  InstallProgress p = install();
  EXPECT_EQ(ps2, get(armsx2Bios + "/my-ps2.bin")) << allLines(p);
  EXPECT_EQ(was, get(armsx2)) << allLines(p);
  EXPECT_EQ((std::set<std::string>{"org.scummvm.scummvm"}), rec.forceStopped());   // the others as before
  EXPECT_TRUE(hasLine(p, "ARMSX2 is still open, so it was not set up.")) << allLines(p);
  EXPECT_FALSE(hasLine(p, "ScummVM is still open")) << allLines(p);

  env.keptOpen = [](const std::string&) { return false; };
  p = install();
  EXPECT_NE(std::string::npos, get(armsx2).find("files/bios/my-ps2.bin</string>")) << allLines(p);
  EXPECT_EQ(1u, rec.forceStopped().count("com.armsx2"));
  EXPECT_FALSE(hasLine(p, "still open")) << allLines(p);
}

TEST_F(BiosE2e, AnOpenScummVmOrM64PlusFzIsLeftAlone) {
  const std::string ini = root + "/data/data/org.scummvm.scummvm/files/scummvm.ini", iniWas = get(ini);
  const std::string mupen = root + "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml";
  mkdirs(media + "/Android/data/org.mupen64plusae.v3.fzurita/files");
  fake64dd(&catalog, &sha, folder);
  env.keptOpen = [](const std::string& pkg) { return pkg != "com.armsx2"; };
  InstallProgress p = install();
  EXPECT_EQ(iniWas, get(ini)) << allLines(p);
  EXPECT_EQ("<map />\n", get(mupen)) << allLines(p);
  EXPECT_EQ((std::set<std::string>{"com.armsx2"}), rec.forceStopped());
  EXPECT_TRUE(hasLine(p, "ScummVM is still open")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "M64Plus FZ is still open")) << allLines(p);

  env.keptOpen = nullptr;
  p = install();
  EXPECT_NE(std::string::npos, get(ini).find("extrapath=")) << allLines(p);
  EXPECT_NE(std::string::npos, get(mupen).find("japanIdlPath64dd")) << allLines(p);
}

// Once its setting is made, an emulator is not stopped again by another install, and one that is open is not
// said to be not set up.
TEST_F(BiosE2e, AnEmulatorThatIsSetUpIsNotStoppedAgain) {
  install();
  rec.calls.clear();
  env.keptOpen = [](const std::string&) { return true; };
  const InstallProgress p = install();
  EXPECT_EQ(std::set<std::string>(), rec.forceStopped()) << allLines(p);
  EXPECT_FALSE(hasLine(p, "still open")) << allLines(p);
}

TEST_F(SaturnE2e, AnOpenYabaSanshiro2IsLeftAlone) {
  const std::string eur = fake("mpr-17933.bin", 64);
  env.keptOpen = [](const std::string& pkg) { return pkg == "org.devmiyax.yabasanshioro2"; };
  const InstallProgress p = install();
  EXPECT_EQ(eur, get(bios + "/mpr-17933.bin")) << allLines(p);
  EXPECT_FALSE(exists(prefsPath)) << allLines(p);
  EXPECT_EQ(0u, rec.forceStopped().count("org.devmiyax.yabasanshioro2"));
  EXPECT_TRUE(hasLine(p, "YabaSanshiro 2 is still open")) << allLines(p);
}

// Linux: a parked program would write its settings over this one as it closes.
TEST_F(SaturnLinuxE2e, AParkedYabaSanshiro2KeepsItsSettingsFile) {
  fake("mpr-17933.bin", 65);
  mkdirs(bios);
  put(ini, "filter=7\n");
  env.keptOpen = [](const std::string& pkg) { return pkg == "org.devmiyax.yabasanshioro2"; };
  InstallProgress p = install();
  EXPECT_EQ("filter=7\n", get(ini)) << allLines(p);
  EXPECT_TRUE(hasLine(p, "YabaSanshiro 2 is still open")) << allLines(p);
  env.keptOpen = nullptr;
  p = install();
  EXPECT_NE(std::string::npos, get(ini).find("bios=mpr-17933.bin")) << allLines(p);
}

// Vita3K installs its firmware itself, so an open one is not restarted for it.
TEST_F(BiosE2e, AnOpenVita3kIsNotRestarted) {
  put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
      "org.vita3k.emulator 10112 0 /data/user/0/org.vita3k.emulator default 3003\n");
  mkdirs(root + "/data/data/org.vita3k.emulator");
  mkdirs(media + "/Android/data/org.vita3k.emulator/files");
  env.keptOpen = [](const std::string& pkg) { return pkg == "org.vita3k.emulator"; };
  const InstallProgress p = install();
  for (const auto& c : rec.calls)
    for (const auto& a : c) EXPECT_EQ(std::string::npos, a.find("vita3k")) << a;
  EXPECT_FALSE(exists(root + "/data/data/org.vita3k.emulator/shared_prefs")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "Vita3K is still open")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "could not be installed")) << allLines(p);
}

// A reinstall after a move that found an emulator open stays pending: the next start sets it.
TEST_F(BiosE2e, AReinstallThatFoundAnEmulatorOpenStaysPending) {
  env.keptOpen = [](const std::string& pkg) { return pkg == "com.armsx2"; };
  install();
  put(root + kReinstallMarker, "");
  install(true);
  EXPECT_TRUE(exists(root + kReinstallMarker));
  env.keptOpen = nullptr;
  install(true);
  EXPECT_FALSE(exists(root + kReinstallMarker));
  EXPECT_NE(std::string::npos, get(root + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml").find("my-ps2.bin"));
}

// ---- PR 160 round nine: the settings each emulator keeps, two drives, a dashboard zip made to do harm ----

namespace {

const char kArmsx2Xml[] = "/data/data/com.armsx2/shared_prefs/ARMSX2.xml";
const char kMupenXml[] =
    "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml";

// SharedPreferences text with one string set.
std::string prefsWith(const std::string& name, const std::string& value) {
  return "<map>\n    <string name=\"" + name + "\">" + value + "</string>\n</map>\n";
}

mode_t modeOf(const std::string& p) {
  struct stat st;
  return lstat(p.c_str(), &st) == 0 ? (st.st_mode & 0777) : 0;
}

}  // namespace

// The PS2 BIOS the user chose stays while its file is there, and so does a choice that is no plain path; one
// whose file is gone is replaced.
TEST_F(BiosE2e, Armsx2sChosenBiosIsKeptUnlessItsFileIsGone) {
  const std::string mine = prefsWith("bios", "/storage/emulated/0/Android/data/com.armsx2/files/bios/mine.bin");
  const std::string uri = prefsWith("bios", "content://com.android.externalstorage.documents/document/primary%3Amine.bin");
  put(armsx2Bios + "/mine.bin", "mine");
  put(root + kArmsx2Xml, mine);
  InstallProgress p = install();
  EXPECT_TRUE(exists(armsx2Bios + "/my-ps2.bin")) << allLines(p);   // there for when it is wanted
  EXPECT_EQ(mine, get(root + kArmsx2Xml)) << allLines(p);
  put(root + kArmsx2Xml, uri);
  p = install();
  EXPECT_EQ(uri, get(root + kArmsx2Xml)) << allLines(p);
  EXPECT_EQ(0u, rec.forceStopped().count("com.armsx2"));
  EXPECT_FALSE(hasLine(p, "ARMSX2 uses")) << allLines(p);

  put(root + kArmsx2Xml, mine);
  unlink((armsx2Bios + "/mine.bin").c_str());
  p = install();
  EXPECT_NE(std::string::npos, get(root + kArmsx2Xml).find("files/bios/my-ps2.bin</string>")) << allLines(p);
}

// Of two PS2 BIOSes ARMSX2 is set to the one of the device's region, not to the first found.
TEST_F(BiosE2e, Armsx2TakesTheBiosOfTheDevicesRegion) {
  env.region = REGION_USA;
  put(folder + "/us-ps2.bin", ps2Image("0160AC20020207"));   // found after my-ps2.bin, a European one
  const InstallProgress p = install();
  EXPECT_TRUE(exists(armsx2Bios + "/my-ps2.bin")) << allLines(p);
  EXPECT_NE(std::string::npos, get(root + kArmsx2Xml).find("files/bios/us-ps2.bin</string>")) << get(root + kArmsx2Xml);
}

TEST_F(BiosE2e, M64PlusFzIsToldItsIplAndAChosenOneIsKept) {
  fake64dd(&catalog, &sha, folder);
  InstallProgress p = install();
  const std::string files = "/Android/data/org.mupen64plusae.v3.fzurita/files/64DD_IPL.bin";
  EXPECT_TRUE(exists(media + files)) << allLines(p);
  EXPECT_EQ(prefsWith("japanIdlPath64dd", "file:///storage/emulated/0" + files), get(root + kMupenXml)) << allLines(p);
  const std::string mine = prefsWith("japanIdlPath64dd", "file:///storage/emulated/0/mine.n64");
  put(root + kMupenXml, mine);
  rec.calls.clear();
  p = install();
  EXPECT_EQ(mine, get(root + kMupenXml)) << allLines(p);
  EXPECT_EQ(0u, rec.forceStopped().count("org.mupen64plusae.v3.fzurita"));
}

// An extra folder the user set in ScummVM gets the files and stays set.
TEST_F(BiosE2e, ScummVmsOwnExtraFolderIsUsedAndKept) {
  const std::string ini = root + "/data/data/org.scummvm.scummvm/files/scummvm.ini";
  const std::string text = "[scummvm]\nextrapath=/storage/emulated/0/MyExtra\n";
  mkdirs(media + "/MyExtra");
  put(ini, text);
  const InstallProgress p = install();
  EXPECT_TRUE(exists(media + "/MyExtra/MT32_CONTROL.ROM")) << allLines(p);
  EXPECT_FALSE(exists(scummExtra)) << allLines(p);
  EXPECT_EQ(text, get(ini)) << allLines(p);
}

// Linux: the extra folder the first install set (/storage/.local/share/...) is a real path, not a card's name,
// so the next install and a reinstall find it again.
TEST_F(BiosE2e, ScummVmsFolderOnLinuxIsFoundAgain) {
  const std::string extra = "/storage/.local/share/scummvm/extra";
  mkdirs(root + "/storage/.config/thimsy");
  env.layout.packagesList = "";
  env.layout.installed = [](const std::string& pkg) { return pkg == "org.scummvm.scummvm"; };
  env.layout.allowedRoots = {"/storage"};
  env.layout.manifestDir = "/storage/.config/thimsy/nano_bios";
  env.layout.scummvmIni = "/storage/.config/scummvm/scummvm.ini";
  env.layout.scummvmExtraDefault = extra;
  InstallProgress p = install();
  EXPECT_TRUE(exists(root + extra + "/MT32_CONTROL.ROM")) << allLines(p);
  EXPECT_EQ("[scummvm]\nextrapath=" + extra + "\n", get(root + "/storage/.config/scummvm/scummvm.ini")) << allLines(p);
  unlink((root + extra + "/MT32_CONTROL.ROM").c_str());
  p = install();
  EXPECT_TRUE(exists(root + extra + "/MT32_CONTROL.ROM")) << allLines(p);
  EXPECT_FALSE(hasLine(p, "has no folder set up yet")) << allLines(p);
}

// Linux, once ScummVM's folder is on the card (CU-CARD-FILES): the files go through the link, and the setting
// has the folder's fixed name, not that card's. With the card out nothing is made in its place.
TEST_F(BiosE2e, ScummVmsFolderOnTheCardIsFilledThroughItsLink) {
  const std::string extra = "/storage/.local/share/scummvm/extra";
  const std::string card = "/storage/1234-ABCD", there = card + "/emulator_config/scummvm/extra";
  mkdirs(root + "/storage/.config/thimsy");
  mkdirs(root + "/storage/.local/share/scummvm");
  ASSERT_EQ(0, symlink(there.c_str(), (root + extra).c_str()));
  env.layout.packagesList = "";
  env.layout.installed = [](const std::string& pkg) { return pkg == "org.scummvm.scummvm"; };
  env.layout.allowedRoots = {"/storage"};
  env.layout.manifestDir = "/storage/.config/thimsy/nano_bios";
  env.layout.scummvmIni = "/storage/.config/scummvm/scummvm.ini";
  env.layout.scummvmExtraDefault = extra;
  InstallProgress p = install();
  EXPECT_FALSE(exists(root + card)) << allLines(p);
  EXPECT_FALSE(exists(root + "/storage/.config/scummvm/scummvm.ini")) << allLines(p);
  mkdirs(root + there);
  mkdirs(root + "/mnt/media_rw");   // the session's alias of a mounted card
  ASSERT_EQ(0, symlink((root + card).c_str(), (root + "/mnt/media_rw/1234-ABCD").c_str()));
  p = install();
  EXPECT_TRUE(exists(root + there + "/MT32_CONTROL.ROM")) << allLines(p);
  EXPECT_EQ("[scummvm]\nextrapath=" + extra + "\n", get(root + "/storage/.config/scummvm/scummvm.ini")) << allLines(p);
}

// Setup installs before any emulator was started: no retroarch.cfg, no app settings, no folders of theirs.
TEST_F(BiosE2e, EmulatorsNeverStartedGetTheirFilesAndSettings) {
  unlink(raCfg.c_str());
  removeTree(media + "/Android/data/com.armsx2");
  removeTree(root + "/data/data/com.armsx2/shared_prefs");
  removeTree(root + "/data/data/org.scummvm.scummvm/files");
  const InstallProgress p = install();
  EXPECT_EQ(lynx, get(raSystem + "/lynxboot.img")) << allLines(p);   // RetroArch's default system folder
  EXPECT_EQ(ps2, get(armsx2Bios + "/my-ps2.bin")) << allLines(p);
  EXPECT_NE(std::string::npos, get(root + kArmsx2Xml).find("files/bios/my-ps2.bin</string>")) << allLines(p);
  EXPECT_TRUE(exists(scummExtra + "/MT32_CONTROL.ROM")) << allLines(p);
  EXPECT_EQ("[scummvm]\nextrapath=/data/data/org.scummvm.scummvm/files/extra\n",
            get(root + "/data/data/org.scummvm.scummvm/files/scummvm.ini")) << allLines(p);
}

// What the report says and counts, and that the screen is woken for it; a second install finds it all there and
// adds nothing to the manifest.
TEST_F(BiosE2e, TheCountsAreExactAndASecondInstallChangesNothing) {
  int woken = 0;
  env.wake = [&]() {
    std::lock_guard<std::mutex> lk(shared.mu);
    if (shared.progress.done && !shared.progress.running) woken++;   // the report is there when it wakes
  };
  // lynx, coleco, the DS firmware, the PS2 BIOS and its .nvm, MT32_CONTROL.ROM
  InstallProgress p = install();
  EXPECT_EQ(1, woken);
  EXPECT_EQ(6, p.installed) << allLines(p);
  EXPECT_EQ(0, p.already) << allLines(p);
  EXPECT_EQ(0, p.conflicts) << allLines(p);
  EXPECT_EQ(0, p.unknown) << allLines(p);
  const std::string manifest = get(root + kManifestPath);
  njson::Value m;
  ASSERT_TRUE(njson::parse(manifest, &m)) << manifest;
  const njson::Value* list = m.find("files");
  ASSERT_TRUE(list && list->isArray());
  EXPECT_EQ(6u, list->arr.size()) << manifest;

  p = install();
  EXPECT_EQ(0, p.installed) << allLines(p);
  EXPECT_EQ(6, p.already) << allLines(p);
  EXPECT_EQ(0, p.conflicts) << allLines(p);
  EXPECT_EQ(manifest, get(root + kManifestPath));
}

// The emulators read what root wrote: the modes of files and folders in an app's external folder, in its data
// folder and on shared storage (the owners need root); a rewritten settings file keeps its own.
TEST_F(BiosE2e, WhatIsInstalledCanBeReadByItsEmulator) {
  chmod((root + kArmsx2Xml).c_str(), 0640);
  const InstallProgress p = install();
  EXPECT_EQ((mode_t)0660, modeOf(armsx2Bios + "/my-ps2.bin")) << allLines(p);
  EXPECT_EQ((mode_t)0770, modeOf(armsx2Bios)) << allLines(p);
  EXPECT_EQ((mode_t)0660, modeOf(seedless + "/nds_firmware.bin")) << allLines(p);
  EXPECT_EQ((mode_t)0771, modeOf(seedless)) << allLines(p);
  EXPECT_EQ(modeOf(media), modeOf(raSystem)) << allLines(p);
  EXPECT_EQ((mode_t)(modeOf(media) & 0666), modeOf(raSystem + "/lynxboot.img")) << allLines(p);
  EXPECT_NE(std::string::npos, get(root + kArmsx2Xml).find("my-ps2.bin")) << allLines(p);
  EXPECT_EQ((mode_t)0640, modeOf(root + kArmsx2Xml)) << allLines(p);
}

// The ROMs dumped with a PS2 BIOS go beside it; those of another BIOS do not.
TEST_F(BiosE2e, APs2BiosBringsItsOwnCompanions) {
  for (const char* ext : {".mec", ".rom1", ".rom2", ".erom"}) put(folder + "/my-ps2" + ext, std::string("my") + ext);
  put(folder + "/other.nvm", "other");
  const InstallProgress p = install();
  for (const char* ext : {".mec", ".rom1", ".rom2", ".erom"})
    EXPECT_EQ(std::string("my") + ext, get(armsx2Bios + "/my-ps2" + ext)) << allLines(p);
  EXPECT_FALSE(exists(armsx2Bios + "/other.nvm")) << allLines(p);
}

// RetroArch's system folder on the card, everything else on internal storage: a full card is named, and what
// goes to internal storage still does; with room on the card the next install adds the rest.
TEST_F(BiosE2e, AFullCardKeepsNothingFromInternalStorage) {
  put(raCfg, "system_directory = \"/storage/TEST-0001/RetroArch/system\"\n");
  auto onCard = [this](const std::string& p) { return p.compare(0, card.size(), card) == 0; };
  uint64_t cardFree = 1 << 20;   // less than the 8 MB kept free
  env.device = [&](const std::string& p) { return (dev_t)(onCard(p) ? 2 : 1); };
  env.freeSpace = [&](const std::string& p, uint64_t* bsize, uint64_t* avail) {
    *bsize = 4096;
    *avail = onCard(p) ? cardFree : 1ull << 34;
    return true;
  };
  InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "Not enough space on microSD card")) << allLines(p);
  EXPECT_FALSE(hasLine(p, "Not enough space on Internal storage")) << allLines(p);
  EXPECT_FALSE(exists(card + "/RetroArch/system/lynxboot.img")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "lynxboot.img could not be installed")) << allLines(p);
  EXPECT_EQ(ps2, get(armsx2Bios + "/my-ps2.bin")) << allLines(p);
  EXPECT_EQ(4, p.installed) << allLines(p);

  cardFree = 1ull << 34;
  p = install();
  EXPECT_EQ(lynx, get(card + "/RetroArch/system/lynxboot.img")) << allLines(p);
  EXPECT_EQ(2, p.installed) << allLines(p);
  EXPECT_FALSE(hasLine(p, "Not enough space")) << allLines(p);
}

// After a move of the emulators' files to a card with no room left: tried again at the next start.
TEST_F(BiosE2e, AReinstallWithoutRoomStaysPending) {
  put(raCfg, "system_directory = \"/storage/TEST-0001/RetroArch/system\"\n");
  auto onCard = [this](const std::string& p) { return p.compare(0, card.size(), card) == 0; };
  uint64_t cardFree = 1ull << 34;
  env.device = [&](const std::string& p) { return (dev_t)(onCard(p) ? 2 : 1); };
  env.freeSpace = [&](const std::string& p, uint64_t* bsize, uint64_t* avail) {
    *bsize = 4096;
    *avail = onCard(p) ? cardFree : 1ull << 34;
    return true;
  };
  install();
  const std::string there = card + "/RetroArch/system/lynxboot.img";
  ASSERT_EQ(lynx, get(there));
  ASSERT_EQ(0, unlink(there.c_str()));
  put(root + kReinstallMarker, "");
  cardFree = 1 << 20;   // less than the 8 MB kept free
  install(true);
  EXPECT_FALSE(exists(there));
  EXPECT_TRUE(exists(root + kReinstallMarker));

  cardFree = 1ull << 34;
  install(true);
  EXPECT_EQ(lynx, get(there));
  EXPECT_FALSE(exists(root + kReinstallMarker));
}

// Linux: the card is /storage/<id>, and is called the microSD card there too.
TEST_F(BiosE2e, AFullCardIsNamedOnLinux) {
  mkdirs(root + "/storage/.config/thimsy");
  mkdirs(root + "/storage/X");
  env.layout.packagesList = "";
  env.layout.installed = [](const std::string& pkg) { return pkg == "com.retroarch.aarch64"; };
  env.layout.slotDirs = {{"retroarch", "/storage/X/emulator_config/retroarch/system"}};
  env.layout.allowedRoots = {"/storage"};
  env.layout.cardRoot = "/storage/X";
  env.layout.manifestDir = "/storage/.config/thimsy/nano_bios";
  env.freeSpace = [](const std::string&, uint64_t* bsize, uint64_t* avail) {
    *bsize = 4096;
    *avail = 1 << 20;
    return true;
  };
  const InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "Not enough space on microSD card")) << allLines(p);
  EXPECT_FALSE(hasLine(p, "Internal storage")) << allLines(p);
}

// Members of a dashboard zip that point outside it are left out, whatever their slashes; the rest goes in.
TEST_F(GcXboxE2e, ADashboardZipCannotWriteOutsideTheCDrive) {
  put(folder + "/dash.zip", zipOf({{"C/xboxdash.xbe", "xbe"},
                                   {"C/xboxdashdata.185ead00/default.xip", "xip"},
                                   {"C/../../../../../../../outside/evil1.bin", "evil"},
                                   {"C/fonts/../../evil2.bin", "evil"},
                                   {"C\\..\\evil3.bin", "evil"}}));
  const InstallProgress p = install();
  std::vector<std::string> evil;
  findNamed(root, "evil", &evil);
  EXPECT_TRUE(evil.empty()) << evil[0];
  EXPECT_EQ("xip", get(cdrive + "/xboxdashdata.185ead00/default.xip")) << allLines(p);
  EXPECT_EQ("xbe", get(cdrive + "/xboxdash.xbe")) << allLines(p);
}

// A zip can hold xboxdash.xbe twice, in two spellings: the second would go in before the dashboard's other files,
// and a cancelled install would leave C: with an xbe and no data.
TEST_F(GcXboxE2e, ADashboardZipWithTwoXbesInstallsOneLast) {
  put(folder + "/dash.zip", zipOf({{"C/xboxdash.xbe", "xbe"},
                                   {"C/XBOXDASH.XBE", "second"},
                                   {"C/xboxdashdata.185ead00/a.xip", "a"},
                                   {"C/xboxdashdata.185ead00/default.xip", "xip"}}));
  env.wakeThrottled = [&]() {   // cancelled as its second file starts
    std::lock_guard<std::mutex> lk(shared.mu);
    if (shared.progress.current == "default.xip" && shared.progress.scanned == shared.progress.total) shared.cancel = true;
  };
  InstallProgress p = install();
  EXPECT_EQ("a", get(cdrive + "/xboxdashdata.185ead00/a.xip")) << allLines(p);
  EXPECT_FALSE(exists(cdrive + "/XBOXDASH.XBE")) << allLines(p);
  EXPECT_FALSE(exists(cdrive + "/xboxdash.xbe")) << allLines(p);
  env.wakeThrottled = nullptr;
  p = install();
  EXPECT_EQ("xbe", get(cdrive + "/xboxdash.xbe")) << allLines(p);
  EXPECT_FALSE(exists(cdrive + "/XBOXDASH.XBE")) << allLines(p);
}

// Two dashboards are never mixed on C:.
TEST_F(GcXboxE2e, OfTwoDashboardsOneIsInstalled) {
  put(folder + "/a.zip", zipOf({{"xboxdash.xbe", "a"}, {"xboxdashdata.1/a.xip", "a"}}));
  put(folder + "/b.zip", zipOf({{"xboxdash.xbe", "b"}, {"xboxdashdata.2/b.xip", "b"}}));
  const InstallProgress p = install();
  EXPECT_EQ("a", get(cdrive + "/xboxdash.xbe")) << allLines(p);
  EXPECT_FALSE(exists(cdrive + "/xboxdashdata.2")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "Xbox: another dashboard (b.zip) was ignored")) << allLines(p);
}

// A reinstall with the card out stays pending, and the next start with the card in finishes it.
TEST_F(GcXboxE2e, AReinstallWithTheCardOutStaysPending) {
  const std::string cardGc = card + "/emulator_config/dolphin/GC";
  mkdirs(cardGc);
  ASSERT_EQ(0, symlink("/storage/TEST-0001/emulator_config/dolphin/GC", gc.c_str()));
  const std::string ntsc = iplImage(false, 71);
  put(folder + "/IPL.bin", ntsc);
  install();
  ASSERT_EQ(ntsc, get(cardGc + "/USA/IPL.bin"));
  unlink((cardGc + "/USA/IPL.bin").c_str());
  unlink(gc.c_str());
  ASSERT_EQ(0, symlink("/storage/OTHER-0002/emulator_config/dolphin/GC", gc.c_str()));   // a card that is not in
  put(root + kReinstallMarker, "");
  install(true);
  EXPECT_TRUE(exists(root + kReinstallMarker));
  unlink(gc.c_str());
  ASSERT_EQ(0, symlink("/storage/TEST-0001/emulator_config/dolphin/GC", gc.c_str()));
  install(true);
  EXPECT_EQ(ntsc, get(cardGc + "/USA/IPL.bin"));
  EXPECT_FALSE(exists(root + kReinstallMarker));
}

// ---- Vita3K's firmware: a whole install, and one that was cut off ----

namespace {

class VitaE2e : public BiosE2e {
protected:
  void SetUp() override {
    BiosE2e::SetUp();
    put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
        "org.vita3k.emulator 10112 0 /data/user/0/org.vita3k.emulator default 3003\n");
    mkdirs(root + "/data/data/org.vita3k.emulator");
    vita = media + "/Android/data/org.vita3k.emulator/files/vita";
    mkdirs(vita);
    font = vita + "/sa0/data/font/pvf/ltn0.pvf";   // the fixture's PSP2UPDAT.PUP is a font package
    shell = vita + "/vs0/vsh/shell/shell.self";
  }
  // The system software's package: one of 64 MB or more (sparse here).
  void putSystemPackage() {
    put(folder + "/PSVUPDAT.PUP", "SCEUF");
    ASSERT_EQ(0, truncate((folder + "/PSVUPDAT.PUP").c_str(), 64 << 20));
    env.freeSpace = [](const std::string&, uint64_t* bsize, uint64_t* avail) {
      *bsize = 4096;
      *avail = 1ull << 34;
      return true;
    };
  }
  // The next install only looks: Vita3K is open, so what is not there already is not installed.
  void leaveVita3kOpen() {
    env.keptOpen = [](const std::string& pkg) { return pkg == "org.vita3k.emulator"; };
  }
  // Vita3K as the installer sees it: it writes a file of the package and its work folder, and logs how it ended.
  void playVita3k(const std::string& fontEnding, const std::string& systemEnding = "") {
    env.run = [this, fontEnding, systemEnding](const std::vector<std::string>& args, std::string* out, int) {
      std::lock_guard<std::mutex> lk(rec.mu);
      rec.calls.push_back(args);
      if (args[0] == "/system/bin/pidof" && out) *out = "4321\n";
      if (args[0] == "/system/bin/logcat" && out) *out = "Vita3K Android initialised\n" + logged + "\n";
      if (args.size() > 1 && args[1] == "start-foreground-service") {
        const bool system = args.back().find("PSVUPDAT.PUP") != std::string::npos;
        put(system ? shell : font, system ? "shell" : "font");
        logged = system ? systemEnding : fontEnding;
        put(vita + "/PUP_DEC/PUP/a.pkg", "a part");
        put(vita + "/PUP_DEC/PUP_dec/sa0.img", "an image");
      }
      return 0;
    };
  }
  // The report calls the package already installed.
  static bool already(const InstallProgress& p, const std::string& package = "PSP2UPDAT.PUP") {
    return std::any_of(p.lines.begin(), p.lines.end(), [&](const std::string& l) {
      return l.find(package) != std::string::npos && l.find("already installed") != std::string::npos;
    });
  }
  std::string vita, font, shell, logged;
};

}  // namespace

TEST_F(VitaE2e, AWholeInstallIsNotMadeAgain) {
  put(font, "font");
  const InstallProgress p = install();
  EXPECT_TRUE(already(p)) << allLines(p);
  EXPECT_EQ(0u, rec.forceStopped().count("org.vita3k.emulator"));
}

// The device went off in the middle: the font is there, and so is Vita3K's work folder.
TEST_F(VitaE2e, AnInstallThatWasCutOffIsMadeAgain) {
  put(font, "fo");
  put(vita + "/PUP_DEC/PUP/a.pkg", "a part");
  playVita3k("Firmware installed successfully");
  InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "PS Vita font package installed in Vita3K")) << allLines(p);
  EXPECT_FALSE(already(p)) << allLines(p);
  EXPECT_EQ("font", get(font));
  // Complete now, though Vita3K was stopped before it removed the folder: never offered again.
  EXPECT_FALSE(exists(vita + "/PUP_DEC"));
  p = install();
  EXPECT_TRUE(already(p)) << allLines(p);
}

// One that failed keeps the folder, so the next install tries again.
TEST_F(VitaE2e, AFailedInstallIsNotCalledInstalledLater) {
  playVita3k("Firmware installation failed");
  InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "Vita3K could not install PSP2UPDAT.PUP")) << allLines(p);
  EXPECT_TRUE(exists(vita + "/PUP_DEC")) << allLines(p);
  p = install();
  EXPECT_FALSE(already(p)) << allLines(p);
  EXPECT_TRUE(hasLine(p, "Vita3K could not install PSP2UPDAT.PUP")) << allLines(p);
}

// Cut off before (which package, nothing says), then only the font package is installed: the system software
// is still not whole.
TEST_F(VitaE2e, AFontInstallDoesNotFinishACutOffSystemInstall) {
  put(shell, "sh");
  put(vita + "/PUP_DEC/PUP/a.pkg", "a part");
  playVita3k("Firmware installed successfully");
  InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "PS Vita font package installed in Vita3K")) << allLines(p);
  EXPECT_FALSE(exists(vita + "/PUP_DEC")) << allLines(p);
  putSystemPackage();
  leaveVita3kOpen();
  p = install();
  EXPECT_FALSE(already(p, "PSVUPDAT.PUP")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "PSVUPDAT.PUP could not be installed")) << allLines(p);
  EXPECT_TRUE(already(p)) << allLines(p);
}

// Both in one run, the first one failing: the second does not make it count as installed.
TEST_F(VitaE2e, ASystemInstallThatFailedBeforeTheFontIsNotCalledInstalledLater) {
  putSystemPackage();
  playVita3k("Firmware installed successfully", "Firmware installation failed");
  InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "Vita3K could not install PSVUPDAT.PUP")) << allLines(p);
  EXPECT_TRUE(hasLine(p, "PS Vita font package installed in Vita3K")) << allLines(p);
  leaveVita3kOpen();
  p = install();
  EXPECT_FALSE(already(p, "PSVUPDAT.PUP")) << allLines(p);
  EXPECT_TRUE(already(p)) << allLines(p);
}

// The other way round: a font package that keeps failing does not have the whole system software made again.
TEST_F(VitaE2e, AFailedFontInstallLeavesTheSystemSoftwareInstalled) {
  putSystemPackage();
  playVita3k("Firmware installation failed", "Firmware installed successfully");
  InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "PS Vita system software installed in Vita3K")) << allLines(p);
  EXPECT_TRUE(exists(vita + "/PUP_DEC")) << allLines(p);
  leaveVita3kOpen();
  p = install();
  EXPECT_TRUE(already(p, "PSVUPDAT.PUP")) << allLines(p);
  EXPECT_FALSE(already(p)) << allLines(p);
}

// The same PS Vita package downloaded twice: only one is given to Vita3K, and the other is not called
// "already installed" (here Vita3K is open, so none is).
TEST_F(BiosE2e, ASecondCopyOfAVitaPackageIsNotCalledInstalled) {
  put(root + "/data/system/packages.list", get(root + "/data/system/packages.list") +
      "org.vita3k.emulator 10112 0 /data/user/0/org.vita3k.emulator default 3003\n");
  mkdirs(root + "/data/data/org.vita3k.emulator");
  mkdirs(media + "/Android/data/org.vita3k.emulator/files");
  put(folder + "/PSP2UPDAT (1).PUP", get(folder + "/PSP2UPDAT.PUP"));
  env.keptOpen = [](const std::string& pkg) { return pkg == "org.vita3k.emulator"; };
  const InstallProgress p = install();
  EXPECT_TRUE(hasLine(p, "could not be installed")) << allLines(p);
  EXPECT_FALSE(hasLine(p, "already installed")) << allLines(p);
  EXPECT_EQ(0, p.already) << allLines(p);
}
