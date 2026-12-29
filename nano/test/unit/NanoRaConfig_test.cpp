// RetroArch's config rewrite when its folder moves to the microSD card (Move Emulator Files), and the
// file it leaves: RetroArch must still be able to read and save it.

#include <gtest/gtest.h>

#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "NanoHotkeys.h"
#include "NanoJson.h"
#include "NanoRaConfig.h"
#include "NanoSharedFiles.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android::nanora;
using nanotest::TempDir;

namespace {

const std::string kCard = "/storage/1234-ABCD/emulator_config/retroarch";

std::string readFile(const std::string& p) {
  std::ifstream in(p);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void writeFile(const std::string& p, const std::string& text) { std::ofstream(p) << text; }

void copyFile(const std::string& from, const std::string& to) { writeFile(to, readFile(from)); }

// key -> value of every `key = "value"` line, and how often each key appears.
std::map<std::string, std::string> parse(const std::string& text, std::map<std::string, int>* count = nullptr) {
  std::map<std::string, std::string> kv;
  std::istringstream in(text);
  std::string l;
  while (std::getline(in, l)) {
    const size_t eq = l.find(" = \"");
    if (eq == std::string::npos || l.back() != '"') continue;
    const std::string k = l.substr(0, eq);
    kv[k] = l.substr(eq + 4, l.size() - eq - 5);
    if (count) (*count)[k]++;
  }
  return kv;
}

// The move's rewrite of one config (NanoMenu::retroarchFolderRewrite).
bool rewriteForMove(const std::string& path, const std::string& from, const std::string& to) {
  const PathMap keys = raMoveKeys(from, to);
  return raRewriteFile(path, raPrefixMap(from, to), &keys);
}

class Umask {
 public:
  explicit Umask(mode_t m) : mOld(umask(m)) {}
  ~Umask() { umask(mOld); }

 private:
  mode_t mOld;
};

}  // namespace

TEST(RaConfig, MoveToCardPointsTheFoldersAtTheCard) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  copyFile(nanotest::fixture("retroarch/retroarch.cfg"), cfg);
  ASSERT_TRUE(rewriteForMove(cfg, "", kCard));
  const std::string text = readFile(cfg);
  std::map<std::string, int> count;
  auto kv = parse(text, &count);

  // Moved folders, including the ones set to "default" or left empty.
  EXPECT_EQ(kCard + "/system", kv["system_directory"]);
  EXPECT_EQ(kCard + "/saves", kv["savefile_directory"]);
  EXPECT_EQ(kCard + "/states", kv["savestate_directory"]);
  EXPECT_EQ(kCard + "/screenshots", kv["screenshot_directory"]);
  EXPECT_EQ(kCard + "/playlists", kv["playlist_directory"]);
  EXPECT_EQ(kCard + "/playlists/builtin/content_history.lpl", kv["content_history_path"]);
  EXPECT_EQ(kCard + "/config", kv["rgui_config_directory"]);
  EXPECT_EQ(kCard + "/logs", kv["log_dir"]);
  // Added where the config had none.
  EXPECT_EQ(kCard + "/recordings", kv["recording_output_directory"]);
  EXPECT_EQ(kCard + "/config/remaps", kv["input_remapping_directory"]);
  // Box art and RetroArch's own app folder stay.
  EXPECT_EQ(kRaDefThumbs, kv["thumbnails_directory"]);
  EXPECT_EQ("/data/user/0/com.retroarch.aarch64/shaders", kv["video_shader_dir"]);
  EXPECT_EQ("/data/user/0/com.retroarch.aarch64/overlays/gamepads/neo-retropad/neo-retropad.cfg", kv["input_overlay"]);
  EXPECT_EQ("/data/user/0/com.retroarch.aarch64/autoconfig", kv["joypad_autoconfig_dir"]);
  EXPECT_EQ("/data/user/0/com.retroarch.aarch64/cores", kv["libretro_directory"]);
  // The user's own folders, including one whose name only starts like RetroArch's.
  EXPECT_EQ("/storage/emulated/0/ROMs", kv["rgui_browser_directory"]);
  EXPECT_EQ("/storage/emulated/0/RetroArchCheats", kv["cheat_database_path"]);
  // Thimsy's own settings (the Back button's menu key among them) are kept.
  EXPECT_EQ("f1", kv["input_menu_toggle"]);
  EXPECT_EQ("97", kv["input_player1_a_btn"]);
  EXPECT_EQ("false", kv["menu_show_start_screen"]);

  for (const auto& c : count) EXPECT_EQ(1, c.second) << c.first;
  // RetroArch reaches the card only through /storage: a raw mount path would be a folder it cannot open.
  EXPECT_EQ(std::string::npos, text.find("/mnt/media_rw")) << text;
  EXPECT_EQ(std::string::npos, text.find("/data/media")) << text;
  for (const auto& e : kv)
    if (e.second.find("1234-ABCD") != std::string::npos) EXPECT_EQ(0u, e.second.find("/storage/1234-ABCD/")) << e.first;
}

TEST(RaConfig, MoveBackToTheDefaults) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  writeFile(cfg, "savefile_directory = \"" + kCard + "/saves\"\n"
                 "video_shader = \"" + kCard + "/shaders/crt.slangp\"\n"
                 "thumbnails_directory = \"" + std::string(kRaDefThumbs) + "\"\n");
  ASSERT_TRUE(rewriteForMove(cfg, kCard, ""));
  auto kv = parse(readFile(cfg));
  EXPECT_EQ("/storage/emulated/0/RetroArch/saves", kv["savefile_directory"]);
  // An earlier version's card copy of the shaders lands in the RetroArch folder, not the app folder.
  EXPECT_EQ("/storage/emulated/0/RetroArch/shaders/crt.slangp", kv["video_shader"]);
  EXPECT_EQ(kRaDefThumbs, kv["thumbnails_directory"]);
  EXPECT_EQ("/data/user/0/com.retroarch.aarch64/autoconfig", kv["joypad_autoconfig_dir"]);
}

TEST(RaConfig, PrefixMapIsLongestFirst) {
  const PathMap m = raPrefixMap("", kCard);
  ASSERT_EQ(2u, m.size());
  EXPECT_EQ(PathMap::value_type(kRaDefThumbs, kRaDefThumbs), m[0]);
  EXPECT_EQ(PathMap::value_type(kRaDefSd, kCard), m[1]);
  const PathMap back = raPrefixMap(kCard, "");
  for (size_t i = 1; i < back.size(); i++) EXPECT_GE(back[i - 1].first.size(), back[i].first.size());
}

// Test 26: root's rewrite (umask 077) left RetroArch's default config owned by root, mode 0600.
// RetroArch could not read it (it started with its defaults: no Back button) nor save it ("Failed
// saving config to").
TEST(RaConfig, RewriteKeepsTheFilesModeAndOwner) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  copyFile(nanotest::fixture("retroarch/retroarch.cfg"), cfg);
  ASSERT_EQ(0, chmod(cfg.c_str(), 0664));
  // A group of ours other than the default one, when there is one, shows the group is kept too.
  std::vector<gid_t> groups(64);
  const int n = getgroups((int)groups.size(), groups.data());
  for (int i = 0; i < n; i++)
    if (groups[i] != getegid()) { ASSERT_EQ(0, chown(cfg.c_str(), (uid_t)-1, groups[i])); break; }
  struct stat before, after;
  ASSERT_EQ(0, stat(cfg.c_str(), &before));
  {
    Umask u(077);   // as init starts Nano
    ASSERT_TRUE(rewriteForMove(cfg, "", kCard));
  }
  ASSERT_EQ(0, stat(cfg.c_str(), &after));
  EXPECT_NE(before.st_ino, after.st_ino);   // replaced, not written over
  EXPECT_EQ(0664u, after.st_mode & 0777);
  EXPECT_EQ(before.st_uid, after.st_uid);
  EXPECT_EQ(before.st_gid, after.st_gid);
  EXPECT_NE(0, access((cfg + ".nanotmp").c_str(), F_OK));
}

TEST(RaConfig, UnchangedFileIsLeftAlone) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  writeFile(cfg, "input_menu_toggle = \"f1\"\n");
  struct stat before, after;
  ASSERT_EQ(0, stat(cfg.c_str(), &before));
  ASSERT_TRUE(raRewriteFile(cfg, raPrefixMap("", kCard), nullptr));
  ASSERT_EQ(0, stat(cfg.c_str(), &after));
  EXPECT_EQ(before.st_ino, after.st_ino);
  EXPECT_FALSE(raRewriteFile(t / "missing.cfg", raPrefixMap("", kCard), nullptr));
}

TEST(RaConfig, TreeRewritesConfigsAndPresetsOnly) {
  TempDir t("racfg");
  const std::string dir = t / "config";
  const std::string core = dir + "/Snes9x";
  ASSERT_EQ(0, mkdir(dir.c_str(), 0755));
  ASSERT_EQ(0, mkdir(core.c_str(), 0755));
  for (const char* f : {"Snes9x.cfg", "Snes9x.slangp", "notes.txt"})
    copyFile(nanotest::fixture(std::string("retroarch/config/Snes9x/") + f), core + "/" + f);
  // A config that is a link to a file elsewhere is not written through.
  const std::string outside = t / "outside.cfg";
  writeFile(outside, "savefile_directory = \"/storage/emulated/0/RetroArch/saves\"\n");
  ASSERT_EQ(0, symlink(outside.c_str(), (core + "/link.cfg").c_str()));

  raRewriteTree(dir, raPrefixMap("", kCard));
  EXPECT_EQ(kCard + "/shaders/crt.slangp", parse(readFile(core + "/Snes9x.cfg"))["video_shader"]);
  EXPECT_EQ("/data/user/0/com.retroarch.aarch64/overlays/gamepads/snes.cfg",
            parse(readFile(core + "/Snes9x.cfg"))["input_overlay"]);
  EXPECT_EQ(kCard + "/shaders/shaders_slang/crt/crt-easymode.slang", parse(readFile(core + "/Snes9x.slangp"))["shader0"]);
  EXPECT_EQ(readFile(nanotest::fixture("retroarch/config/Snes9x/notes.txt")), readFile(core + "/notes.txt"));
  EXPECT_EQ("savefile_directory = \"/storage/emulated/0/RetroArch/saves\"\n", readFile(outside));
}

// Root rewrites the default config in RetroArch's own folder, which RetroArch (and any core it
// downloaded) can change: a link there must not make root read or replace another file.
TEST(RaConfig, RewriteNeverFollowsALinkToTheConfig) {
  TempDir t("racfg");
  const std::string outside = t / "secret.txt";
  const std::string body = "token = \"/storage/emulated/0/RetroArch/x\"\n";
  writeFile(outside, body);
  const std::string link = t / "retroarch.cfg";
  ASSERT_EQ(0, symlink(outside.c_str(), link.c_str()));
  EXPECT_FALSE(rewriteForMove(link, "", kCard));
  EXPECT_EQ(body, readFile(outside));
  struct stat st;
  ASSERT_EQ(0, lstat(link.c_str(), &st));
  EXPECT_TRUE(S_ISLNK(st.st_mode));
}

TEST(RaConfig, RewriteNeverGoesThroughALinkedFolder) {
  TempDir t("racfg");
  const std::string real = t / "elsewhere";
  ASSERT_EQ(0, mkdir(real.c_str(), 0755));
  const std::string body = "savefile_directory = \"\"\n";
  writeFile(real + "/retroarch.cfg", body);
  ASSERT_EQ(0, symlink(real.c_str(), (t / "files").c_str()));
  EXPECT_FALSE(rewriteForMove(t / "files/retroarch.cfg", "", kCard));
  EXPECT_EQ(body, readFile(real + "/retroarch.cfg"));
  EXPECT_NE(0, access((real + "/retroarch.cfg.nanotmp").c_str(), F_OK));
  EXPECT_FALSE(raRepairOwner(t / "files/retroarch.cfg"));
}

// A FIFO in the config's place would block the move's worker in open() for good.
TEST(RaConfig, RewriteDoesNotWaitOnAFifo) {
  TempDir t("racfg");
  const std::string fifo = t / "retroarch.cfg";
  ASSERT_EQ(0, mkfifo(fifo.c_str(), 0600));
  const pid_t pid = fork();
  ASSERT_GE(pid, 0);
  if (pid == 0) {
    alarm(5);
    _exit(rewriteForMove(fifo, "", kCard) ? 0 : 1);
  }
  int status = 0;
  ASSERT_EQ(pid, waitpid(pid, &status, 0));
  ASSERT_TRUE(WIFEXITED(status)) << "blocked on the FIFO";
  EXPECT_EQ(1, WEXITSTATUS(status));
}

// Lines longer than any read buffer stay one line, bytes after a NUL included.
TEST(RaConfig, RewriteKeepsLongLinesWhole) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  const std::string longValue(6000, 'x');
  std::string nul = "binary = \"a";
  nul += '\0';
  nul += "b\"";
  const std::string text = "input_overlay = \"/storage/emulated/0/RetroArch/" + longValue + ".cfg\"\n"
                           "notes = \"" + longValue + "\"\n" + nul + "\n";
  writeFile(cfg, text);
  ASSERT_TRUE(raRewriteFile(cfg, raPrefixMap("", kCard), nullptr));
  const std::string want = "input_overlay = \"" + kCard + "/" + longValue + ".cfg\"\n"
                           "notes = \"" + longValue + "\"\n" + nul + "\n";
  EXPECT_EQ(want, readFile(cfg));
}

// A file far bigger than any config (a hostile one on the card) is not read into memory.
TEST(RaConfig, RewriteLeavesAHugeFileAlone) {
  TempDir t("racfg");
  const std::string cfg = t / "huge.cfg";
  writeFile(cfg, "savefile_directory = \"/storage/emulated/0/RetroArch/saves\"\n");
  ASSERT_EQ(0, truncate(cfg.c_str(), 64 << 20));   // sparse
  EXPECT_FALSE(raRewriteFile(cfg, raPrefixMap("", kCard), nullptr));
  struct stat st;
  ASSERT_EQ(0, stat(cfg.c_str(), &st));
  EXPECT_EQ(64 << 20, st.st_size);
  std::ifstream in(cfg);
  std::string first;
  std::getline(in, first);
  EXPECT_EQ("savefile_directory = \"/storage/emulated/0/RetroArch/saves\"", first);
}

TEST(RaConfig, RepairLeavesFilesNotOwnedByRootAlone) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  writeFile(cfg, "x = \"1\"\n");
  ASSERT_EQ(0, chmod(cfg.c_str(), 0600));
  if (geteuid() != 0) EXPECT_FALSE(raRepairOwner(cfg));
  EXPECT_FALSE(raRepairOwner(t / "missing.cfg"));
  EXPECT_FALSE(raRepairOwner("retroarch.cfg"));
  ASSERT_EQ(0, symlink(cfg.c_str(), (t / "link.cfg").c_str()));
  EXPECT_FALSE(raRepairOwner(t / "link.cfg"));
}

TEST(RaConfig, RepairGivesRootsFileToTheFoldersOwner) {
  if (geteuid() != 0) GTEST_SKIP() << "needs root to make a root-owned file in another owner's folder";
  TempDir t("racfg");
  const std::string dir = t / "files";
  ASSERT_EQ(0, mkdir(dir.c_str(), 0770));
  ASSERT_EQ(0, chown(dir.c_str(), 10123, 1078));
  const std::string cfg = dir + "/retroarch.cfg";
  {
    Umask u(077);
    writeFile(cfg, "x = \"1\"\n");
  }
  ASSERT_TRUE(raRepairOwner(cfg));
  struct stat st;
  ASSERT_EQ(0, stat(cfg.c_str(), &st));
  EXPECT_EQ(10123u, st.st_uid);
  EXPECT_EQ(1078u, st.st_gid);
  EXPECT_EQ(0600u, st.st_mode & 0600);
  EXPECT_FALSE(raRepairOwner(cfg));   // once
}

// Which config the launches pass (raLaunchConfig), from the cases RootWindowContainer's copy of the
// rule runs too (test/java/NanoRetroArchConfigCheck.java).
TEST(RaConfig, LaunchConfigSharedCases) {
  std::ifstream in(nanotest::fixture("retroarch/launch_config_cases.tsv"));
  ASSERT_TRUE(in.good());
  const std::string def = std::string(kRaDefCfgDir) + "/retroarch.cfg";
  std::string line;
  int cases = 0;
  while (std::getline(in, line)) {
    if (line.empty() || line[0] == '#') continue;
    std::vector<std::string> f;
    std::istringstream ls(line);
    for (std::string col; std::getline(ls, col, '\t');) f.push_back(col);
    ASSERT_EQ(4u, f.size()) << line;
    const std::string dir = f[0] == "-" ? "" : f[0];
    std::string mounts;
    if (f[1] != "-") {
      std::istringstream ms(f[1]);
      for (std::string mp; ms >> mp;) mounts += "/dev/fuse " + mp + " fuse rw,nosuid 0 0\n";
    }
    const std::string root = raVolumeRoot(dir);
    const bool mounted = root.empty() || raMountListed(mounts, root);
    EXPECT_EQ(f[3] == "default" ? def : f[3], raLaunchConfig(dir, mounted, f[2] == "1")) << line;
    cases++;
  }
  EXPECT_GE(cases, 10);
}

TEST(RaConfig, VolumeRoot) {
  EXPECT_EQ("/storage/1234-ABCD", raVolumeRoot(kCard));
  EXPECT_EQ("/storage/1234-ABCD", raVolumeRoot("/storage/1234-ABCD"));
  EXPECT_EQ("/storage/emulated", raVolumeRoot("/storage/emulated/0/RetroArch"));
  EXPECT_EQ("/storage/emulated", raVolumeRoot("/storage/self/primary/RetroArch"));
  EXPECT_EQ("", raVolumeRoot("/storage/"));
  EXPECT_EQ("", raVolumeRoot("/storage"));
  EXPECT_EQ("", raVolumeRoot("/mnt/media_rw/1234-ABCD/retroarch"));
  EXPECT_EQ("", raVolumeRoot(""));
}

TEST(RaConfig, MountListedMatchesTheMountPointOnly) {
  const std::string m =
      "/dev/block/vold/public:179,1 /mnt/media_rw/1234-ABCD vfat rw 0 0\n"
      "/dev/fuse /storage/emulated fuse rw 0 0\n"
      "/dev/fuse /storage/1234-ABCD fuse rw 0 0";   // the last line has no newline
  EXPECT_TRUE(raMountListed(m, "/storage/1234-ABCD"));
  EXPECT_TRUE(raMountListed(m, "/storage/emulated"));
  EXPECT_FALSE(raMountListed(m, "/storage/1234-ABC"));
  EXPECT_FALSE(raMountListed(m, "/storage"));
  EXPECT_FALSE(raMountListed(m, "fuse"));
  EXPECT_FALSE(raMountListed(m, "/dev/fuse"));
  EXPECT_FALSE(raMountListed(m, ""));
  EXPECT_FALSE(raMountListed("", "/storage/1234-ABCD"));
  EXPECT_FALSE(raMountListed("garbage\n\n /\n", "/storage/1234-ABCD"));
}

TEST(RaConfig, RawPath) {
  EXPECT_EQ("/data/media/0", raRawPath("/storage/emulated/0"));
  EXPECT_EQ("/data/media/0/RetroArch", raRawPath("/storage/emulated/0/RetroArch"));
  EXPECT_EQ("/mnt/media_rw/1234-ABCD/emulator_config/retroarch", raRawPath(kCard));
  EXPECT_EQ("/storage/self/primary/RetroArch", raRawPath("/storage/self/primary/RetroArch"));
  EXPECT_EQ("/data/media/0x", raRawPath("/data/media/0x"));
}

TEST(RaConfig, LaunchConfigNowLooksForTheFile) {
  TempDir t("racfg");
  const std::string def = std::string(kRaDefCfgDir) + "/retroarch.cfg";
  const std::string dir = t / "ra";
  ASSERT_EQ(0, mkdir(dir.c_str(), 0755));
  std::string verified = "stale";
  EXPECT_EQ(def, raLaunchConfigNow(dir, &verified));
  EXPECT_EQ("", verified);
  writeFile(dir + "/retroarch.cfg", "x = \"1\"\n");
  EXPECT_EQ(dir + "/retroarch.cfg", raLaunchConfigNow(dir, &verified));
  EXPECT_EQ(dir, verified);
  EXPECT_EQ(dir + "/retroarch.cfg", raLaunchConfigNow(dir, nullptr));
  EXPECT_EQ(def, raLaunchConfigNow("", &verified));
  EXPECT_EQ("", verified);
  // A card that is not mounted here.
  EXPECT_EQ(def, raLaunchConfigNow("/storage/0000-NONE/emulator_config/retroarch", &verified));
  EXPECT_EQ("", verified);
}

namespace {

const char* const kRaProfile = "mods/hotkeys/retroarch.json";

// The rule of Thimsy's RetroArch hotkey profile, in the build repo, that binds the keys.
android::njson::Value raHotkeyRule() {
  android::njson::Value profile;
  EXPECT_TRUE(android::njson::parse(readFile(nanotest::buildRepo(kRaProfile) + "/" + kRaProfile), &profile));
  if (const android::njson::Value* rules = profile.find("provision"))
    for (const auto& rule : rules->arr)
      if (rule.getString("format") == "retroarch_cfg" && rule.getString("mode") == "add") return rule;
  ADD_FAILURE() << kRaProfile << " binds no keys";
  return android::njson::Value();
}

}  // namespace

// Launches use the card's config when RetroArch's folder is there, so the hotkeys are bound in it too.
TEST(RaConfig, HotkeysCoverTheConfigLaunchesUse) {
  using android::nanohotkeys::ruleFiles;
  const std::string def = std::string(kRaDefCfgDir) + "/retroarch.cfg";
  const std::string card = kCard + "/retroarch.cfg";
  EXPECT_EQ((std::vector<std::string>{def, card}), ruleFiles(def, card));
  EXPECT_EQ(std::vector<std::string>{def}, ruleFiles(def, def));
  EXPECT_EQ(std::vector<std::string>{def}, ruleFiles(def, ""));
  const std::string other = "/storage/emulated/0/Android/data/org.ppsspp.ppsspp/files/PSP/SYSTEM/ppsspp.ini";
  EXPECT_EQ(std::vector<std::string>{other}, ruleFiles(other, card));
}

TEST(RaConfig, HotkeysBindKeysInTheCardConfig) {
  if (nanotest::buildRepo(kRaProfile).empty()) GTEST_SKIP() << "the build repo's mods/hotkeys is not reachable (THIMSY_DIR)";
  const android::njson::Value rule = raHotkeyRule();
  const android::njson::Value* binds = rule.find("values");
  ASSERT_TRUE(binds != nullptr);
  TempDir t("racfg");
  const std::string dir = t / "retroarch";
  ASSERT_EQ(0, mkdir(dir.c_str(), 0775));
  const std::string cfg = dir + "/retroarch.cfg";
  writeFile(cfg, "input_menu_toggle = \"f1\"\ninput_save_state = \"\"\ninput_rewind = \"backspace\"\n");
  ASSERT_EQ(0, chmod(cfg.c_str(), 0664));
  struct stat before, after;
  ASSERT_EQ(0, stat(cfg.c_str(), &before));
  {
    Umask u(077);
    android::nanohotkeys::provisionFile(cfg, rule);
  }
  std::map<std::string, int> count;
  auto kv = parse(readFile(cfg), &count);
  EXPECT_EQ("f1", kv["input_menu_toggle"]);
  EXPECT_EQ("f2", kv["input_save_state"]);
  for (const auto& b : binds->obj)   // the user's own key stays
    EXPECT_EQ(b.first == "input_rewind" ? std::string("backspace") : b.second.str, kv[b.first]) << b.first;
  for (const auto& c : count) EXPECT_EQ(1, c.second) << c.first;
  ASSERT_EQ(0, stat(cfg.c_str(), &after));
  EXPECT_EQ(0664u, after.st_mode & 0777);
  EXPECT_EQ(before.st_uid, after.st_uid);
  EXPECT_EQ(before.st_gid, after.st_gid);
  EXPECT_NE(0, access((cfg + ".nanohotkeys").c_str(), F_OK));
  EXPECT_NE(0, access((cfg + ".nanotmp").c_str(), F_OK));

  android::nanohotkeys::provisionFile(cfg, rule);   // nothing left to bind
  struct stat again;
  ASSERT_EQ(0, stat(cfg.c_str(), &again));
  EXPECT_EQ(after.st_ino, again.st_ino);
}

TEST(RaConfig, HotkeysNeverWriteThroughALink) {
  if (nanotest::buildRepo(kRaProfile).empty()) GTEST_SKIP() << "the build repo's mods/hotkeys is not reachable (THIMSY_DIR)";
  TempDir t("racfg");
  const std::string outside = t / "secret.cfg";
  const std::string body = "input_menu_toggle = \"f1\"\n";
  writeFile(outside, body);
  const std::string dir = t / "retroarch";
  ASSERT_EQ(0, mkdir(dir.c_str(), 0775));
  ASSERT_EQ(0, symlink(outside.c_str(), (dir + "/retroarch.cfg").c_str()));
  android::nanohotkeys::provisionFile(dir + "/retroarch.cfg", raHotkeyRule());
  EXPECT_EQ(body, readFile(outside));

  const std::string real = t / "elsewhere";
  ASSERT_EQ(0, mkdir(real.c_str(), 0775));
  writeFile(real + "/retroarch.cfg", body);
  ASSERT_EQ(0, symlink(real.c_str(), (t / "linked").c_str()));
  android::nanohotkeys::provisionFile(t / "linked/retroarch.cfg", raHotkeyRule());
  EXPECT_EQ(body, readFile(real + "/retroarch.cfg"));
}

// ---- Move Emulator Files: the shipped config, other spellings, read-back, and the heal ----

namespace {

const std::string kInternal = "/storage/emulated/0/RetroArch";

std::string slurp(const std::string& p) { return readFile(p); }

ino_t inode(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0 ? st.st_ino : 0;
}

}  // namespace

// The default retroarch.cfg the build ships (its folder and path settings): every internal folder
// moves, box art and RetroArch's app folder stay, and saves stay beside the games.
TEST(RaConfig, ShippedConfigMovesEveryInternalFolder) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  copyFile(nanotest::fixture("retroarch/retroarch_shipped.cfg"), cfg);
  const auto before = parse(slurp(cfg));
  ASSERT_TRUE(rewriteForMove(cfg, "", kCard));
  const auto kv = parse(slurp(cfg));
  int moved = 0;
  for (const auto& e : before) {
    const std::string& v = e.second;
    if (v.compare(0, kInternal.size() + 1, kInternal + "/") == 0 && v.compare(0, strlen(kRaDefThumbs), kRaDefThumbs) != 0) {
      EXPECT_EQ(kCard + v.substr(kInternal.size()), kv.at(e.first)) << e.first;
      moved++;
    } else if (!v.empty() && v != "default") {
      EXPECT_EQ(v, kv.at(e.first)) << e.first;
    }
  }
  EXPECT_EQ(16, moved);
  EXPECT_EQ(kRaDefThumbs, kv.at("thumbnails_directory"));
  EXPECT_EQ("true", kv.at("savefiles_in_content_dir"));
  EXPECT_EQ("true", kv.at("savestates_in_content_dir"));
  EXPECT_EQ(kCard + "/recordings", kv.at("recording_output_directory"));
  EXPECT_TRUE(raStaleKeys(slurp(cfg), raPrefixMap("", kCard), nullptr).empty());
}

// RetroArch, a frontend or the user may spell a storage folder another way: each is moved, in the
// /storage form apps use, whatever its letter case. Folders that only look alike stay.
TEST(RaConfig, OtherSpellingsOfTheFolderMove) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  writeFile(cfg,
            "system_directory = \"/sdcard/RetroArch/system\"\n"
            "savefile_directory = \"/storage/self/primary/RetroArch/saves\"\n"
            "screenshot_directory = \"/data/media/0/RetroArch/screenshots\"\n"
            "playlist_directory = \"/storage/emulated/0/retroarch/playlists\"\n"
            "savestate_directory = \"/storage/emulated/0/RetroArch/states/\"\n"
            "cache_directory = \":/temp\"\n"
            "log_dir = \"~/RetroArch/logs\"\n"
            "rgui_browser_directory = \"/sdcard/ROMs\"\n"
            "cheat_database_path = \"/sdcard/RetroArchCheats\"\n"
            "thumbnails_directory = \"/sdcard/RetroArch/thumbnails\"\n");
  ASSERT_TRUE(raRewriteFile(cfg, raPrefixMap("", kCard), nullptr));
  const auto kv = parse(slurp(cfg));
  EXPECT_EQ(kCard + "/system", kv.at("system_directory"));
  EXPECT_EQ(kCard + "/saves", kv.at("savefile_directory"));
  EXPECT_EQ(kCard + "/screenshots", kv.at("screenshot_directory"));
  EXPECT_EQ(kCard + "/playlists", kv.at("playlist_directory"));
  EXPECT_EQ(kCard + "/states/", kv.at("savestate_directory"));
  EXPECT_EQ(":/temp", kv.at("cache_directory"));
  EXPECT_EQ("~/RetroArch/logs", kv.at("log_dir"));
  EXPECT_EQ("/sdcard/ROMs", kv.at("rgui_browser_directory"));
  EXPECT_EQ("/sdcard/RetroArchCheats", kv.at("cheat_database_path"));
  EXPECT_EQ("/sdcard/RetroArch/thumbnails", kv.at("thumbnails_directory"));   // stays, as written

  // A card's raw mount path moves with the card's folder.
  writeFile(cfg, "savefile_directory = \"/mnt/media_rw/1234-ABCD/emulator_config/retroarch/saves\"\n");
  ASSERT_TRUE(raRewriteFile(cfg, raPrefixMap(kCard, ""), nullptr));
  EXPECT_EQ(kInternal + "/saves", parse(slurp(cfg)).at("savefile_directory"));

  // So does a folder an earlier version set by another spelling, in either spelling.
  for (const std::string from : {"/storage/self/primary/RetroArchSet", "/data/media/0/RetroArchSet"}) {
    writeFile(cfg, "savefile_directory = \"/storage/self/primary/RetroArchSet/saves\"\n"
                   "savestate_directory = \"/storage/emulated/0/RetroArchSet/states\"\n");
    ASSERT_TRUE(rewriteForMove(cfg, from, kCard));
    const auto moved = parse(slurp(cfg));
    EXPECT_EQ(kCard + "/saves", moved.at("savefile_directory")) << from;
    EXPECT_EQ(kCard + "/states", moved.at("savestate_directory")) << from;
    const PathMap keys = raMoveKeys(from, kCard);
    EXPECT_TRUE(raStaleKeys(slurp(cfg), raPrefixMap(from, kCard), &keys).empty()) << from;
  }
}

TEST(RaConfig, SecondRewriteChangesNothing) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  copyFile(nanotest::fixture("retroarch/retroarch_shipped.cfg"), cfg);
  ASSERT_TRUE(rewriteForMove(cfg, "", kCard));
  const std::string once = slurp(cfg);
  const ino_t ino = inode(cfg);
  ASSERT_TRUE(rewriteForMove(cfg, "", kCard));
  EXPECT_EQ(once, slurp(cfg));
  EXPECT_EQ(ino, inode(cfg));   // not even replaced
}

TEST(RaConfig, MissingConfigIsReportedOrMade) {
  TempDir t("racfg");
  const PathMap keys = raMoveKeys("", kCard);
  EXPECT_EQ(ENOENT, raRewriteFileEx(t / "retroarch.cfg", raPrefixMap("", kCard), &keys));
  EXPECT_NE(0, access((t / "retroarch.cfg").c_str(), F_OK));
  EXPECT_EQ(0, raRewriteFileEx(t / "retroarch.cfg", raPrefixMap("", kCard), &keys, true));
  // Every folder setting, by name: one left out here would keep RetroArch's internal folder unseen.
  const std::string app = "/data/user/0/com.retroarch.aarch64";
  const std::map<std::string, std::string> want = {
      {"system_directory", kCard + "/system"},
      {"savefile_directory", kCard + "/saves"},
      {"savestate_directory", kCard + "/states"},
      {"screenshot_directory", kCard + "/screenshots"},
      {"recording_output_directory", kCard + "/recordings"},
      {"recording_config_directory", kCard + "/records_config"},
      {"rgui_config_directory", kCard + "/config"},
      {"input_remapping_directory", kCard + "/config/remaps"},
      {"cheat_database_path", kCard + "/cheats"},
      {"playlist_directory", kCard + "/playlists"},
      {"thumbnails_directory", kRaDefThumbs},
      {"core_assets_directory", kCard + "/downloads"},
      {"log_dir", kCard + "/logs"},
      {"cache_directory", kCard + "/temp"},
      {"content_favorites_path", kCard + "/playlists/builtin/content_favorites.lpl"},
      {"content_history_path", kCard + "/playlists/builtin/content_history.lpl"},
      {"content_image_history_path", kCard + "/playlists/builtin/content_image_history.lpl"},
      {"content_music_history_path", kCard + "/playlists/builtin/content_music_history.lpl"},
      {"content_video_history_path", kCard + "/playlists/builtin/content_video_history.lpl"},
      {"video_shader_dir", app + "/shaders"},
      {"overlay_directory", app + "/overlays"},
      {"osk_overlay_directory", app + "/overlays/keyboards"},
      {"audio_filter_dir", app + "/filters/audio"},
      {"video_filter_dir", app + "/filters/video"},
      {"joypad_autoconfig_dir", app + "/autoconfig"},
  };
  EXPECT_TRUE(want == parse(slurp(t / "retroarch.cfg"))) << slurp(t / "retroarch.cfg");
  struct stat st;
  ASSERT_EQ(0, stat((t / "retroarch.cfg").c_str(), &st));
  EXPECT_EQ(0660u, st.st_mode & 0777);
  std::vector<std::string> stale;
  EXPECT_EQ(0, raStaleKeysIn(t / "retroarch.cfg", raPrefixMap("", kCard), &keys, &stale));
  EXPECT_TRUE(stale.empty());
  EXPECT_EQ(ENOENT, raStaleKeysIn(t / "none.cfg", raPrefixMap("", kCard), &keys, &stale));
}

TEST(RaConfig, StaleKeysNameWhatStillPointsInside) {
  const PathMap map = raPrefixMap("", kCard);
  const PathMap keys = {{"system_directory", kCard + "/system"}, {"log_dir", kCard + "/logs"},
                        {"cache_directory", kCard + "/temp"}};
  const std::string text =
      "savefile_directory = \"/storage/emulated/0/RetroArch/saves\"\n"
      "screenshot_directory = \"/sdcard/RetroArch/screenshots\"\n"
      "thumbnails_directory = \"/storage/emulated/0/RetroArch/thumbnails\"\n"
      "rgui_browser_directory = \"/storage/emulated/0/ROMs\"\n"
      "system_directory = \"default\"\n"
      "log_dir = \"" + kCard + "/logs\"\n";
  EXPECT_EQ((std::vector<std::string>{"savefile_directory", "screenshot_directory", "system_directory", "cache_directory"}),
            raStaleKeys(text, map, &keys));
  EXPECT_EQ((std::vector<std::string>{"savefile_directory", "screenshot_directory"}), raStaleKeys(text, map, nullptr));
}

// A RetroArch session that could not read its config saves its internal defaults into it; the heal
// points the folders at the card again and leaves everything else.
TEST(RaConfig, HealPointsADefaultsSessionsConfigAtTheCard) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  copyFile(nanotest::fixture("retroarch/retroarch_shipped.cfg"), cfg);
  std::string text = slurp(cfg) + "input_menu_toggle = \"f1\"\n";
  writeFile(cfg, text);
  ASSERT_EQ(0, chmod(cfg.c_str(), 0660));
  std::vector<std::string> fixed;
  ASSERT_EQ(0, raHealConfig(cfg, kCard, &fixed));
  EXPECT_FALSE(fixed.empty());
  EXPECT_NE(fixed.end(), std::find(fixed.begin(), fixed.end(), "savefile_directory"));
  const auto kv = parse(slurp(cfg));
  EXPECT_EQ(kCard + "/saves", kv.at("savefile_directory"));
  EXPECT_EQ(kCard + "/playlists/builtin/content_history.lpl", kv.at("content_history_path"));
  EXPECT_EQ("f1", kv.at("input_menu_toggle"));
  EXPECT_EQ(kRaDefThumbs, kv.at("thumbnails_directory"));
  struct stat st;
  ASSERT_EQ(0, stat(cfg.c_str(), &st));
  EXPECT_EQ(0660u, st.st_mode & 0777);
  // Right now: nothing to do, and the file is left as it is.
  const ino_t ino = inode(cfg);
  ASSERT_EQ(0, raHealConfig(cfg, kCard, &fixed));
  EXPECT_TRUE(fixed.empty());
  EXPECT_EQ(ino, inode(cfg));
  EXPECT_EQ(ENOENT, raHealConfig(t / "none.cfg", kCard, &fixed));
}

// Card to card: a per-core override, its core options and a playlist entry for content kept in the
// folder move with it; ROMs elsewhere stay.
TEST(RaConfig, TreeRewritesCoreOptionsAndPlaylists) {
  TempDir t("racfg");
  const std::string other = "/storage/9999-0000/emulator_config/retroarch";
  const std::string core = t / "config";
  ASSERT_EQ(0, mkdir(core.c_str(), 0755));
  writeFile(core + "/Snes9x.opt", "snes9x_bios = \"" + kCard + "/system/bs-x.bin\"\n");
  const std::string pl = t / "playlists";
  ASSERT_EQ(0, mkdir(pl.c_str(), 0755));
  const std::string lpl =
      "{\n  \"version\": \"1.5\",\n  \"items\": [\n    {\n"
      "      \"path\": \"" + kCard + "/downloads/game.zip\",\n"
      "      \"core_path\": \"/data/user/0/com.retroarch.aarch64/cores/snes9x_libretro_android.so\",\n"
      "      \"db_name\": \"Nintendo - SNES.lpl\"\n    },\n    {\n"
      "      \"path\": \"/storage/emulated/0/ROMs/snes/Mario.sfc\",\n"
      "      \"label\": \"" + kCard + "/not a path key\"\n    }\n  ]\n}\n";
  writeFile(pl + "/Nintendo - SNES.lpl", lpl);
  raRewriteTree(core, raPrefixMap(kCard, other));
  raRewriteTree(pl, raPrefixMap(kCard, other));
  EXPECT_EQ("snes9x_bios = \"" + other + "/system/bs-x.bin\"\n", slurp(core + "/Snes9x.opt"));
  std::string want = lpl;
  want.replace(want.find(kCard + "/downloads"), kCard.size(), other);
  EXPECT_EQ(want, slurp(pl + "/Nintendo - SNES.lpl"));
}

TEST(RaConfig, EditFileKeepsModeAndNeverFollowsALink) {
  TempDir t("racfg");
  const std::string f = t / "emu.cfg";
  writeFile(f, "a = 1\n");
  ASSERT_EQ(0, chmod(f.c_str(), 0640));
  {
    Umask u(077);
    EXPECT_EQ(0, raEditFile(f, [](std::string* s) { *s += "b = 2\n"; return true; }));
  }
  EXPECT_EQ("a = 1\nb = 2\n", slurp(f));
  struct stat st;
  ASSERT_EQ(0, stat(f.c_str(), &st));
  EXPECT_EQ(0640u, st.st_mode & 0777);
  ASSERT_EQ(0, symlink(f.c_str(), (t / "link.cfg").c_str()));
  EXPECT_EQ(ELOOP, raEditFile(t / "link.cfg", [](std::string* s) { s->clear(); return true; }));
  EXPECT_EQ("a = 1\nb = 2\n", slurp(f));
  EXPECT_EQ(ENOENT, raEditFile(t / "none.cfg", [](std::string*) { return true; }));
}

// The hotkey rules name PPSSPP's and Flycast's folders by their defaults; after the move they bind
// the keys where the emulator now keeps its files.
TEST(RaConfig, HotkeyRulesFollowTheMovedFolders) {
  using android::nanohotkeys::MovedFolders;
  using android::nanohotkeys::relocatedFile;
  const std::string psp = "/storage/emulated/0/PSP/SYSTEM/controls.ini";
  const std::string fly = "/storage/emulated/0/Android/data/com.flycast.emulator/files/mappings/Android_Virtual.cfg";
  MovedFolders m;
  EXPECT_EQ(psp, relocatedFile(psp, m));
  EXPECT_EQ(fly, relocatedFile(fly, m));
  m.ppssppMemstick = "/storage/1234-ABCD/emulator_config/ppsspp";
  m.flycastHome = "/storage/1234-ABCD/emulator_config/flycast/";
  EXPECT_EQ("/storage/1234-ABCD/emulator_config/ppsspp/PSP/SYSTEM/controls.ini", relocatedFile(psp, m));
  EXPECT_EQ("/storage/1234-ABCD/emulator_config/flycast/mappings/Android_Virtual.cfg", relocatedFile(fly, m));
  m.ppssppMemstick = "/storage/1234-ABCD/games/PSP";   // a memory stick that is itself the PSP folder
  EXPECT_EQ("/storage/1234-ABCD/games/PSP/SYSTEM/controls.ini", relocatedFile(psp, m));
  m.ppssppMemstick = "/storage/emulated/0";
  EXPECT_EQ(psp, relocatedFile(psp, m));
  const std::string other = "/storage/emulated/0/PSPX/a.ini";
  EXPECT_EQ(other, relocatedFile(other, m));
}

TEST(RaConfig, HotkeysWriteThroughOnlyTheMovesLinks) {
  using android::nanohotkeys::isCardEmulatorFolder;
  using android::nanohotkeys::folderThroughMoveLinks;
  using android::nanohotkeys::throughMoveLinks;
  EXPECT_TRUE(isCardEmulatorFolder("/storage/1234-ABCD/emulator_config/dolphin/Config"));
  EXPECT_FALSE(isCardEmulatorFolder("/storage/emulated/0/emulator_config/dolphin/Config"));
  EXPECT_FALSE(isCardEmulatorFolder("/storage/1234-ABCD/emulator_config/../../data/system"));
  EXPECT_FALSE(isCardEmulatorFolder("/storage/1234-ABCD/emulator_config"));
  EXPECT_FALSE(isCardEmulatorFolder("/data/system/emulator_config/x"));
  // The direct form sdcard-speed writes (review44 round 1): the card's own mount.
  EXPECT_TRUE(isCardEmulatorFolder("/mnt/media_rw/1234-ABCD/emulator_config/dolphin/Config"));
  EXPECT_TRUE(isCardEmulatorFolder("/mnt/media_rw/1234-ABCD/emulator_config/hakux/native"));
  EXPECT_FALSE(isCardEmulatorFolder("/mnt/media_rw/1234-ABCD/emulator_config"));
  EXPECT_FALSE(isCardEmulatorFolder("/mnt/media_rw/1234-ABCD"));
  EXPECT_FALSE(isCardEmulatorFolder("/mnt/media_rw/1234-ABCD/emulator_config/../../../data/system"));
  EXPECT_FALSE(isCardEmulatorFolder("/mnt/media_rw/1234-ABCD/emulator_config/./x"));
  EXPECT_FALSE(isCardEmulatorFolder("/mnt/media_rw/1234-ABCD/Android/data/x"));
  EXPECT_FALSE(isCardEmulatorFolder("/mnt/media_rw/emulated/emulator_config/x"));
  EXPECT_FALSE(isCardEmulatorFolder("/mnt/media_rw//emulator_config/x"));
  EXPECT_FALSE(isCardEmulatorFolder("/mnt/other/1234-ABCD/emulator_config/x"));

  TempDir t("racfg");
  const std::string card = t / "card";
  const std::string files = t / "files";
  ASSERT_EQ(0, mkdir(card.c_str(), 0755));
  ASSERT_EQ(0, mkdir((card + "/Config").c_str(), 0755));
  ASSERT_EQ(0, mkdir(files.c_str(), 0755));
  ASSERT_EQ(0, symlink((card + "/Config").c_str(), (files + "/Config").c_str()));
  auto onCard = [&](const std::string& p) { return p.compare(0, card.size() + 1, card + "/") == 0; };
  EXPECT_EQ(card + "/Config/Hotkeys.ini", throughMoveLinks(files + "/Config/Hotkeys.ini", onCard));
  EXPECT_EQ(files + "/Other/Hotkeys.ini", throughMoveLinks(files + "/Other/Hotkeys.ini", onCard));   // no link
  // A link somewhere the move never points: nothing is written.
  ASSERT_EQ(0, symlink(t.path().c_str(), (files + "/Elsewhere").c_str()));
  EXPECT_EQ("", throughMoveLinks(files + "/Elsewhere/Hotkeys.ini", onCard));
  // The linked folder itself (test 57: Dolphin's Config was given back as the link and passed by).
  EXPECT_EQ(card + "/Config", folderThroughMoveLinks(files + "/Config", onCard));
  EXPECT_EQ(card + "/Config", folderThroughMoveLinks(files + "/Config/", onCard));
  EXPECT_EQ(files, folderThroughMoveLinks(files, onCard));                          // a real folder
  EXPECT_EQ(files + "/Other", folderThroughMoveLinks(files + "/Other", onCard));   // not there
  EXPECT_EQ("", folderThroughMoveLinks(files + "/Elsewhere", onCard));
}

// W37-arcade: provision and the arcade remap with a platform's Host (NanoHotkeys.h), here Linux's
// layout in a scratch HOME: RetroArch's config at ~/.config/retroarch/retroarch.cfg naming its
// folders with "~/", as RetroArch on Linux saves them, which the Host's raw leads to the HOME.
namespace {

struct LinuxHost {
  TempDir t{"rahost"};
  bool retroarchRuns = false;
  std::string build = "com.retroarch.aarch64";   // the RetroArch that runs then
  bool ready = true;
  std::string ra() const { return t / ".config/retroarch"; }
  LinuxHost() {
    for (const char* d : {".config", ".config/retroarch", ".config/retroarch/config",
                          ".config/retroarch/config/remaps", ".config/retroarch/config/MAME"})
      mkdir((t / d).c_str(), 0755);
    writeFile(ra() + "/retroarch.cfg", "rgui_config_directory = \"~/.config/retroarch/config\"\n"
                                       "input_remapping_directory = \"~/.config/retroarch/config/remaps\"\n");
  }
  android::nanohotkeys::Host host() {
    android::nanohotkeys::Host h;
    h.running = [this] {
      return retroarchRuns ? std::set<std::string>{build} : std::set<std::string>();
    };
    const std::string home = t.path();
    h.files = [this, home] {
      android::nanohotkeys::RaFiles f;
      f.ready = ready;
      f.defaultCfg = home + "/.config/retroarch/retroarch.cfg";
      f.launchCfg = f.defaultCfg;
      f.defaultCfgDir = home + "/.config/retroarch/config";
      f.raw = [home](const std::string& p) { return p.compare(0, 2, "~/") == 0 ? home + p.substr(1) : p; };
      return f;
    };
    h.lock = t / "hotkeys.lock";
    h.arcadeDirs = {t / "no-tables-here", nanotest::fixture("buttonmap/arcade")};
    h.choicesFile = t / "arcade_layouts.json";
    h.sidecar = t / "owned.json";
    return h;
  }
};

const char* const kLinuxFbneo = "/usr/lib/libretro/fbneo_libretro.so";
const char* const kLinuxKof = "/storage/roms/neogeo/kof98.zip";

}  // namespace

// Nothing while RetroArch runs or while its settings folder is not there; then the game's remap is
// written where retroarch.cfg's "~/" folder leads, with a Linux core path (only its name counts).
TEST(RaConfig, ArcadeRemapWithTheLinuxHost) {
  LinuxHost l;
  const std::string game = l.ra() + "/config/remaps/FinalBurn Neo/kof98.rmp";
  l.retroarchRuns = true;
  android::nanohotkeys::arcadeRemapWith(l.host(), kLinuxFbneo, kLinuxKof);
  EXPECT_NE(0, access(game.c_str(), F_OK));
  l.retroarchRuns = false;
  l.ready = false;
  android::nanohotkeys::arcadeRemapWith(l.host(), kLinuxFbneo, kLinuxKof);
  EXPECT_NE(0, access(game.c_str(), F_OK));
  l.ready = true;
  android::nanohotkeys::arcadeRemapWith(l.host(), kLinuxFbneo, kLinuxKof);
  EXPECT_NE(std::string::npos, readFile(game).find("input_libretro_device_p1 = \"517\"")) << game;
  EXPECT_NE(std::string::npos, readFile(l.t / "owned.json").find("kof98.rmp"));
}

// D1 (MAME's button profiles, once) in the config folder retroarch.cfg names with "~/", through the
// Host's raw; not while RetroArch runs, and nothing of RetroArch's while its folder is not there.
TEST(RaConfig, ProvisionTurnsMameProfilesOnThroughTheHostsPaths) {
  LinuxHost l;
  const std::string opt = l.ra() + "/config/MAME/MAME.opt";
  writeFile(opt, "mame_buttons_profiles = \"disabled\"\n");
  l.retroarchRuns = true;
  android::nanohotkeys::provisionWith(l.host(), "");
  EXPECT_EQ("mame_buttons_profiles = \"disabled\"\n", readFile(opt));
  // Another build of RetroArch shares the folder and writes MAME.opt back when it closes; the step is
  // recorded once, so written under it, it would be undone for good.
  l.build = "com.retroarch.ra32";
  android::nanohotkeys::provisionWith(l.host(), "");
  EXPECT_EQ("mame_buttons_profiles = \"disabled\"\n", readFile(opt));
  l.retroarchRuns = false;
  l.ready = false;
  android::nanohotkeys::provisionWith(l.host(), "");
  EXPECT_EQ("mame_buttons_profiles = \"disabled\"\n", readFile(opt));
  l.ready = true;
  android::nanohotkeys::provisionWith(l.host(), "");
  EXPECT_EQ("mame_buttons_profiles = \"enabled\"\n", readFile(opt));
}

// Without a defaultCfg, ruleFiles names Android's; with one, that config is RetroArch's default.
TEST(RaConfig, RuleFilesWithAPlatformsDefaultConfig) {
  using android::nanohotkeys::ruleFiles;
  const std::string linuxCfg = "/storage/.config/retroarch/retroarch.cfg";
  const std::string card = kCard + "/retroarch.cfg";
  EXPECT_EQ((std::vector<std::string>{linuxCfg, card}), ruleFiles(linuxCfg, card, linuxCfg));
  EXPECT_EQ(std::vector<std::string>{linuxCfg}, ruleFiles(linuxCfg, linuxCfg, linuxCfg));
  EXPECT_EQ(std::vector<std::string>{linuxCfg}, ruleFiles(linuxCfg, card));   // not Android's default
}

// A retroarch.cfg edited by hand on a PC: RetroArch takes these lines, so the move sets them where they
// stand. A setting it did not recognise was added at the end instead, where RetroArch, which keeps the
// first line of a key, never saw it: the saves were moved and RetroArch went on with the old folder.
TEST(RaConfig, HandEditedLinesMoveWhereTheyStand) {
  TempDir t("racfg");
  const std::string cfg = t / "retroarch.cfg";
  const PathMap map = raPrefixMap("", kCard);
  const PathMap keys = {{"savefile_directory", kCard + "/saves"}, {"savestate_directory", kCard + "/states"},
                        {"system_directory", kCard + "/system"}, {"log_dir", kCard + "/logs"}};
  const std::string comment = "# savefile_directory = \"/storage/emulated/0/RetroArch/old\"\r\n";
  const std::string roms = "rgui_browser_directory = /storage/emulated/0/ROMs\r\n";
  const std::string text = comment + "  savefile_directory = \"\"\r\n"
                           "savestate_directory = /storage/emulated/0/RetroArch/states\r\n"
                           "\tsystem_directory=\"/sdcard/RetroArch/system\" # was \"default\"\r\n"
                           "log_dir =\r\n" + roms;
  EXPECT_EQ((std::vector<std::string>{"savefile_directory", "savestate_directory", "system_directory", "log_dir"}),
            raStaleKeys(text, map, &keys));
  writeFile(cfg, text);
  ASSERT_EQ(0, raRewriteFileEx(cfg, map, &keys));
  EXPECT_EQ(comment + "  savefile_directory = \"" + kCard + "/saves\"\r\n"
            "savestate_directory = \"" + kCard + "/states\"\r\n"
            "\tsystem_directory = \"" + kCard + "/system\" # was \"default\"\r\n"
            "log_dir = \"" + kCard + "/logs\"\r\n" + roms,
            slurp(cfg));
  EXPECT_TRUE(raStaleKeys(slurp(cfg), map, &keys).empty());
}

// A shader preset names another one in a line that starts with #; other such lines are comments.
TEST(RaConfig, PresetReferenceMovesAndCommentsStay) {
  TempDir t("racfg");
  const std::string preset = t / "game.slangp";
  const std::string comment = "# shader0 = \"/storage/emulated/0/RetroArch/shaders/old.slang\"\n";
  writeFile(preset, "#reference \"/storage/emulated/0/RetroArch/shaders/crt.slangp\"\n" + comment);
  ASSERT_TRUE(raRewriteFile(preset, raPrefixMap("", kCard), nullptr));
  EXPECT_EQ("#reference \"" + kCard + "/shaders/crt.slangp\"\n" + comment, slurp(preset));
}

// The folder Nano reads from a config is the one RetroArch uses.
TEST(RaConfig, ReadsTheFirstLineOfAKeyQuotedOrNot) {
  EXPECT_EQ("/first", raConfigDirFor("# rgui_config_directory = \"/comment\"\n rgui_config_directory = /first\r\n"
                                     "rgui_config_directory = \"/second\"\n", "/default", nullptr));
}

// The arcade remap and the Wii profiles take their own files away again with it.
TEST(RaConfig, RemoveFileIfAsksFirstAndFollowsNoLink) {
  TempDir t("racfg");
  const std::string f = t / "game.rmp";
  writeFile(f, "nano's\n");
  const auto yes = [](const std::string&) { return true; };
  EXPECT_EQ(ECANCELED, raRemoveFileIf(f, [](const std::string& now) { return now != "nano's\n"; }));
  EXPECT_EQ("nano's\n", slurp(f));
  ASSERT_EQ(0, symlink(f.c_str(), (t / "link.rmp").c_str()));
  EXPECT_EQ(ELOOP, raRemoveFileIf(t / "link.rmp", yes));
  EXPECT_EQ("nano's\n", slurp(f));
  EXPECT_EQ(0, raRemoveFileIf(f, yes));
  EXPECT_NE(0, access(f.c_str(), F_OK));
  EXPECT_EQ(ENOENT, raRemoveFileIf(f, yes));
}

// An emulator saves its file while Nano's new text for it is being written: what it saved stays. A test's
// `may` stands for that moment, after Nano looked at the file.
TEST(RaConfig, ReplaceFileKeepsWhatWasSavedMeanwhile) {
  TempDir t("racfg");
  const std::string f = t / "Thimsy Nunchuk.ini";
  writeFile(f, "old\n");
  EXPECT_EQ(ECANCELED, raReplaceFile(f, "nano's\n", [&](bool exists, const std::string& now) {
    EXPECT_TRUE(exists);
    EXPECT_EQ("old\n", now);
    writeFile(f, "the player's\n");
    return true;
  }));
  EXPECT_EQ("the player's\n", slurp(f));
  // Deleted meanwhile: not made again.
  EXPECT_EQ(ECANCELED, raReplaceFile(f, "nano's\n", [&](bool, const std::string&) { return unlink(f.c_str()) == 0; }));
  EXPECT_NE(0, access(f.c_str(), F_OK));
  // Not there, and made meanwhile.
  EXPECT_EQ(EEXIST, raReplaceFile(f, "nano's\n", [&](bool exists, const std::string&) {
    writeFile(f, "the player's\n");
    return !exists;
  }));
  EXPECT_EQ("the player's\n", slurp(f));
  EXPECT_NE(0, access((f + ".nanotmp").c_str(), F_OK));
  // Left alone, it is replaced.
  EXPECT_EQ(0, raReplaceFile(f, "nano's\n", [](bool, const std::string&) { return true; }));
  EXPECT_EQ("nano's\n", slurp(f));
}

// The same for a file edited in place: RetroArch saves its settings while Nano writes the new text.
TEST(RaConfig, EditFileKeepsWhatWasSavedMeanwhile) {
  TempDir t("racfg");
  const std::string f = t / "retroarch.cfg";
  writeFile(f, "a = \"1\"\n");
  const std::string saved = "a = \"1\"\nb = \"the player's\"\n";
  EXPECT_EQ(ECANCELED, raEditFile(f, [&](std::string* text) {
    writeFile(f, saved);
    *text = "a = \"nano's\"\n";
    return true;
  }));
  EXPECT_EQ(saved, slurp(f));
  EXPECT_NE(0, access((f + ".nanotmp").c_str(), F_OK));
  EXPECT_EQ(0, raEditFile(f, [](std::string* text) { *text += "c = \"3\"\n"; return true; }));
  EXPECT_EQ(saved + "c = \"3\"\n", slurp(f));
}

// A game whose name starts with a dot has its own override; what a Mac or Syncthing leaves is not RetroArch's.
TEST(RaConfig, TreeRewritesAGameThatStartsWithADot) {
  TempDir t("racfg");
  const std::string core = t / "Play!";
  ASSERT_EQ(0, mkdir(core.c_str(), 0755));
  ASSERT_EQ(0, mkdir((t / ".stversions").c_str(), 0755));
  const std::string old = "savefile_directory = \"/storage/emulated/0/RetroArch/saves\"\n";
  const std::string game = core + "/.hack - Infection Part 1 (USA).cfg";
  for (const std::string& f : {game, core + "/._Play!.cfg", t / ".stversions/Play!.cfg"}) writeFile(f, old);
  std::vector<std::string> left = {"stale"};
  EXPECT_EQ(0, raRewriteTree(t.path(), raPrefixMap("", kCard), &left));
  EXPECT_TRUE(left.empty());
  EXPECT_EQ("savefile_directory = \"" + kCard + "/saves\"\n", slurp(game));
  EXPECT_EQ(old, slurp(core + "/._Play!.cfg"));
  EXPECT_EQ(old, slurp(t / ".stversions/Play!.cfg"));
}

// A file that can never be rewritten is named and does not stop the rest, nor the move; no folder is no error.
TEST(RaConfig, TreeNamesWhatItLeaves) {
  TempDir t("racfg");
  const std::string old = "savefile_directory = \"/storage/emulated/0/RetroArch/saves\"\n";
  writeFile(t / "huge.cfg", old);
  ASSERT_EQ(0, truncate((t / "huge.cfg").c_str(), 64 << 20));   // sparse
  writeFile(t / "game.cfg", old);
  std::vector<std::string> left;
  EXPECT_EQ(0, raRewriteTree(t.path(), raPrefixMap("", kCard), &left));
  ASSERT_EQ(1u, left.size());
  EXPECT_EQ(0u, left[0].find(t / "huge.cfg (")) << left[0];
  EXPECT_EQ("savefile_directory = \"" + kCard + "/saves\"\n", slurp(t / "game.cfg"));
  EXPECT_EQ(0, raRewriteTree(t / "none", raPrefixMap("", kCard), &left));
  EXPECT_TRUE(left.empty());
}

// The file is a link by the time its new text is ready: the reason is told, and nothing is written.
TEST(RaConfig, EditFileTellsWhyItCouldNotLookAgain) {
  TempDir t("racfg");
  const std::string f = t / "retroarch.cfg", other = t / "other.cfg";
  writeFile(f, "a = \"1\"\n");
  writeFile(other, "b = \"2\"\n");
  EXPECT_EQ(ELOOP, raEditFile(f, [&](std::string* text) {
    *text = "a = \"nano's\"\n";
    return unlink(f.c_str()) == 0 && symlink(other.c_str(), f.c_str()) == 0;
  }));
  EXPECT_EQ("b = \"2\"\n", slurp(other));
  EXPECT_NE(0, access((f + ".nanotmp").c_str(), F_OK));
}

namespace {

const std::string kOldSaves = "savefile_directory = \"/storage/emulated/0/RetroArch/saves\"\n";
const std::string kCardSaves = "savefile_directory = \"" + kCard + "/saves\"\n";

}  // namespace

// Syncthing or a computer saves an override while its new text is written: what it saved is kept and gets the
// new folder too.
TEST(RaConfig, TreeRewritesWhatWasSavedMeanwhile) {
  TempDir t("racfg");
  const std::string f = t / "game.cfg";
  writeFile(f, kOldSaves);
  int writes = 0;
  std::vector<std::string> left;
  EXPECT_EQ(0, raRewriteTree(t.path(), raPrefixMap("", kCard), &left, "", [&](RaTreeStep step, const std::string& path) {
    if (step == RaTreeStep::kWrite && writes++ == 0) writeFile(path, kOldSaves + "video_smooth = \"true\"\n");
    return 0;
  }));
  EXPECT_EQ(2, writes);
  EXPECT_TRUE(left.empty());
  EXPECT_EQ(kCardSaves + "video_smooth = \"true\"\n", slurp(f));
}

// One saved again each time still names the old folder: the move must not go on.
TEST(RaConfig, TreeFailsForAFileThatKeepsChanging) {
  TempDir t("racfg");
  const std::string f = t / "game.cfg";
  writeFile(f, kOldSaves);
  int writes = 0;
  std::vector<std::string> left;
  EXPECT_EQ(ECANCELED,
            raRewriteTree(t.path(), raPrefixMap("", kCard), &left, "", [&](RaTreeStep step, const std::string& path) {
              if (step == RaTreeStep::kWrite) writeFile(path, kOldSaves + "n = \"" + std::to_string(++writes) + "\"\n");
              return 0;
            }));
  ASSERT_EQ(1u, left.size());
  EXPECT_EQ(0u, left[0].find(f + " (")) << left[0];
  EXPECT_EQ(kOldSaves + "n = \"" + std::to_string(writes) + "\"\n", slurp(f));   // as last saved
  EXPECT_NE(0, access((f + ".nanotmp").c_str(), F_OK));
}

// An old playlist on a bad sector of the card stops no move; one the move brought does, and so does a card
// that is full, whoever's file it is.
TEST(RaConfig, TreeFailsOnlyForUnreadableFilesThatMoved) {
  TempDir t("racfg"), from("racfg");
  const std::string f = t / "old.lpl";
  writeFile(f, "{}\n");
  writeFile(t / "game.cfg", kOldSaves);
  const RaTreeFail badSector = [&](RaTreeStep step, const std::string& path) {
    return step == RaTreeStep::kRead && path == f ? EIO : 0;
  };
  const PathMap map = raPrefixMap("", kCard);
  std::vector<std::string> left;
  EXPECT_EQ(0, raRewriteTree(t.path(), map, &left, from.path(), badSector));
  ASSERT_EQ(1u, left.size());
  EXPECT_EQ(0u, left[0].find(f + " (")) << left[0];
  EXPECT_EQ(kCardSaves, slurp(t / "game.cfg"));   // the rest goes on
  writeFile(from / "old.lpl", "{ \"another\": 1 }\n");   // a clash: the card's own file stayed
  EXPECT_EQ(0, raRewriteTree(t.path(), map, &left, from.path(), badSector));
  writeFile(from / "old.lpl", "{}\n");
  EXPECT_EQ(EIO, raRewriteTree(t.path(), map, &left, from.path(), badSector));
  writeFile(t / "game.cfg", kOldSaves);
  EXPECT_EQ(ENOSPC, raRewriteTree(t.path(), map, &left, from.path(), [](RaTreeStep step, const std::string&) {
    return step == RaTreeStep::kWrite ? ENOSPC : 0;
  }));
  EXPECT_EQ(kOldSaves, slurp(t / "game.cfg"));
}

// A folder whose listing breaks off may hold more overrides: an error when the folder came with the move.
TEST(RaConfig, TreeFailsForAListingThatBreaksOff) {
  TempDir t("racfg"), from("racfg");
  const std::string core = t / "Snes9x";
  ASSERT_EQ(0, mkdir(core.c_str(), 0755));
  const RaTreeFail broken = [&](RaTreeStep step, const std::string& path) {
    return step == RaTreeStep::kListed && path == core ? EIO : 0;
  };
  const PathMap map = raPrefixMap("", kCard);
  std::vector<std::string> left;
  EXPECT_EQ(0, raRewriteTree(t.path(), map, &left, from.path(), broken));   // the card's own from before
  ASSERT_EQ(1u, left.size());
  EXPECT_EQ(0u, left[0].find(core + " (")) << left[0];
  ASSERT_EQ(0, mkdir((from / "Snes9x").c_str(), 0755));
  EXPECT_EQ(EIO, raRewriteTree(t.path(), map, &left, from.path(), broken));
}

// A move whose card is full at an override changes no config. Overwrite on SD Card, where RetroArch uses the
// card's folder already and its config was just put back with the old folders in it, points the config at the
// card all the same, and tells that not all was done.
TEST(RaConfig, AMoveThatStopsLeavesAConfigThatWorks) {
  TempDir t("racfg");
  RaFolderMove m;
  m.from = t / "usb";
  m.to = t / "card";
  m.def = t / "default.cfg";
  for (const std::string& d : {m.from, m.to, m.to + "/config"}) ASSERT_EQ(0, mkdir(d.c_str(), 0755));
  const std::string cfg = m.to + "/retroarch.cfg", game = m.to + "/config/game.cfg";
  const std::string old = "savefile_directory = \"" + m.from + "/saves\"\n";
  for (const std::string& f : {cfg, game, m.def}) writeFile(f, old);
  const RaTreeFail full = [](RaTreeStep step, const std::string&) { return step == RaTreeStep::kWrite ? ENOSPC : 0; };
  std::vector<std::string> notes;
  EXPECT_FALSE(raRewriteMoved(m, &notes, full));
  EXPECT_FALSE(notes.empty());
  for (const std::string& f : {cfg, game, m.def}) EXPECT_EQ(old, slurp(f));

  m.inUse = true;
  EXPECT_FALSE(raRewriteMoved(m, &notes, full));
  EXPECT_EQ(m.to + "/saves", parse(slurp(cfg))["savefile_directory"]);
  EXPECT_EQ(m.to + "/saves", parse(slurp(m.def))["savefile_directory"]);
  EXPECT_EQ(old, slurp(game));

  m.inUse = false;
  notes.clear();
  EXPECT_TRUE(raRewriteMoved(m, &notes));
  EXPECT_TRUE(notes.empty());
  EXPECT_EQ("savefile_directory = \"" + m.to + "/saves\"\n", slurp(game));
}

namespace {

// Nano's own place for one test: Linux's settings store.
class PrivatePlace {
 public:
  explicit PrivatePlace(const std::string& dir) { nanoshared::privateRoots().push_back(dir); }
  ~PrivatePlace() { nanoshared::privateRoots().pop_back(); }
};

}  // namespace

// A game on Linux can write RetroArch's config and its folders: neither a link there nor a folder the
// config names leads Nano's writes into the settings store.
TEST(RaConfig, NothingIsWrittenInNanosOwnPlaces) {
  TempDir t("racfg");
  char real[PATH_MAX];
  ASSERT_NE(nullptr, realpath(t.path().c_str(), real));
  const std::string root = real, store = root + "/store";
  for (const char* d : {"/store", "/store/MAME", "/ra"}) ASSERT_EQ(0, mkdir((root + d).c_str(), 0755));
  writeFile(store + "/MAME/MAME.opt", "old\n");
  ASSERT_EQ(0, symlink(store.c_str(), (root + "/ra/config").c_str()));
  PrivatePlace own(store);
  for (const std::string& dir : {root + "/ra/config", store}) {
    EXPECT_EQ(ELOOP, raEditFile(dir + "/MAME/MAME.opt", [](std::string* s) { *s = "new\n"; return true; }));
    EXPECT_EQ(ELOOP, raReplaceFile(dir + "/MAME/game.opt", "new\n", [](bool, const std::string&) { return true; }));
    EXPECT_EQ(ELOOP, raRemoveFileIf(dir + "/MAME/MAME.opt", [](const std::string&) { return true; }));
    EXPECT_EQ(ELOOP, raMakeDirLike(dir + "/MAME/Core"));
  }
  EXPECT_EQ(ELOOP, raMakeDirLike(store));   // itself, though it is there
  EXPECT_EQ("old\n", slurp(store + "/MAME/MAME.opt"));
  EXPECT_NE(0, access((store + "/MAME/game.opt").c_str(), F_OK));
  EXPECT_NE(0, access((store + "/MAME/Core").c_str(), F_OK));
  EXPECT_EQ(0, raMakeDirLike(root + "/ra/Core"));
}

// The folder RetroArch sorts saves into, made before it runs: RetroArch must be able to save in it. Android's
// shared storage has the set-group-ID bit on every folder.
TEST(RaConfig, ANewFolderIsAsItsParent) {
  TempDir t("racfg");
  const std::string roms = t / "psx", core = roms + "/SwanStation";
  ASSERT_EQ(0, mkdir(roms.c_str(), 0700));
  ASSERT_EQ(0, chmod(roms.c_str(), 02770));
  Umask nanos(077);
  struct stat st;
  EXPECT_EQ(0, raMakeDirLike(core));
  ASSERT_EQ(0, stat(core.c_str(), &st));
  EXPECT_EQ(02770u, st.st_mode & 07777);
  EXPECT_EQ(0, raMakeDirLike(core));   // there already
  // The folder above is gone (a card that is out): nothing is made in its place.
  EXPECT_EQ(ENOENT, raMakeDirLike(t / "card/SwanStation"));
  EXPECT_NE(0, access((t / "card").c_str(), F_OK));
}

// The same through a provisioning run, with the store's file as RetroArch's one core options file.
TEST(RaConfig, CoreOptionsNeverGoIntoNanosOwnPlaces) {
  LinuxHost l;
  char real[PATH_MAX];
  ASSERT_NE(nullptr, realpath(l.t.path().c_str(), real));
  const std::string store = std::string(real) + "/store", settings = store + "/settings";
  ASSERT_EQ(0, mkdir(store.c_str(), 0755));
  writeFile(settings, "volume=5\n");
  const std::string elsewhere = std::string(real) + "/all.cfg";
  android::nanohotkeys::Host h = l.host();
  h.coreOptions = [] {
    CoreOptions o;
    o.library = "Core";
    o.options.emplace_back("core_renderer", "gl");
    return std::vector<CoreOptions>{o};
  };
  PrivatePlace own(store);
  for (const std::string& file : {settings, elsewhere}) {
    writeFile(l.ra() + "/retroarch.cfg", "global_core_options = \"true\"\ncore_options_path = \"" + file + "\"\n");
    android::nanohotkeys::provisionWith(h, "");
  }
  EXPECT_EQ("volume=5\n", slurp(settings));
  EXPECT_NE(std::string::npos, slurp(elsewhere).find("core_renderer = \"gl\""));
}

// ---- RetroArch's menu on L1 + R1 + Start + Select, once (Android; DECISIONS.md CU-ARCD-RA-MENU-3) ----
namespace {

// The pad hotkeys of the config Thimsy shipped, between settings of other kinds: a keyboard hotkey, a
// player's bind, a setting only the name of which looks like one.
const std::string kRaShippedMenu =
    "input_enable_hotkey = \"nul\"\n"
    "input_enable_hotkey_btn = \"109\"\n"
    "input_exit_emulator_btn = \"190\"\n"
    "input_fps_toggle_btn = \"99\"\n"
    "input_hold_fast_forward_btn = \"nul\"\n"
    "input_load_state = \"f4\"\n"
    "input_load_state_axis = \"+6\"\n"
    "input_load_state_btn = \"nul\"\n"
    "input_menu_toggle_btn = \"189\"\n"
    "input_menu_toggle_gamepad_combo = \"2\"\n"
    "input_player1_l_btn = \"102\"\n"
    "input_rewind_btn = \"97\"\n"
    "input_save_state = \"f2\"\n"
    "input_save_state_axis = \"+7\"\n"
    "input_save_state_btn = \"nul\"\n"
    "input_screenshot_btn = \"100\"\n"
    "input_shader_next_axis = \"+2\"\n"
    "input_shader_prev_axis = \"-2\"\n"
    "input_shader_toggle_btn = \"107\"\n"
    "input_toggle_fast_forward_btn = \"103\"\n"
    "input_toggle_slowmotion_btn = \"102\"\n"
    "input_toggle_statistics_btn = \"96\"\n"
    "menu_show_load_content_btn = \"9\"\n";
const std::string kRaMenuDone =
    "input_enable_hotkey = \"nul\"\n"
    "input_enable_hotkey_btn = \"nul\"\n"
    "input_exit_emulator_btn = \"nul\"\n"
    "input_fps_toggle_btn = \"nul\"\n"
    "input_hold_fast_forward_btn = \"nul\"\n"
    "input_load_state = \"f4\"\n"
    "input_load_state_axis = \"nul\"\n"
    "input_load_state_btn = \"nul\"\n"
    "input_menu_toggle_btn = \"1000\"\n"
    "input_menu_toggle_gamepad_combo = \"3\"\n"
    "input_player1_l_btn = \"102\"\n"
    "input_rewind_btn = \"nul\"\n"
    "input_save_state = \"f2\"\n"
    "input_save_state_axis = \"nul\"\n"
    "input_save_state_btn = \"nul\"\n"
    "input_screenshot_btn = \"nul\"\n"
    "input_shader_next_axis = \"nul\"\n"
    "input_shader_prev_axis = \"nul\"\n"
    "input_shader_toggle_btn = \"nul\"\n"
    "input_toggle_fast_forward_btn = \"1000\"\n"
    "input_toggle_slowmotion_btn = \"nul\"\n"
    "input_toggle_statistics_btn = \"nul\"\n"
    "menu_show_load_content_btn = \"9\"\n";
const std::string kRaMenuMark = "thimsy_menu_combo_set = \"true\"\n";

// text with the line of key set to value.
std::string withSetting(const std::string& text, const std::string& key, const std::string& value) {
  const size_t at = ("\n" + text).find("\n" + key + " = ");
  if (at == std::string::npos) return text + key + " = \"" + value + "\"\n";
  return text.substr(0, at) + key + " = \"" + value + "\"" + text.substr(text.find('\n', at));
}

// A folder with a retroarch.cfg and its config folder.
struct RaMenuCase {
  TempDir t{"ramenu"};
  const std::string cfg = t / "retroarch.cfg", dir = t / "config";
  explicit RaMenuCase(const std::string& text) {
    mkdir(dir.c_str(), 0755);
    writeFile(cfg, text);
  }
  RaMenu run(bool nanosSeven = false) {
    return raMenuComboOnce(cfg, dir, [](const std::string& p) { return p; }, nanosSeven);
  }
  std::string text() const { return readFile(cfg); }
  void overrideFile(const std::string& name, const std::string& text) {
    mkdir((dir + "/mGBA").c_str(), 0755);
    writeFile(dir + "/mGBA/" + name, text);
  }
};

}  // namespace

// The shipped setup: the combo, the hotkey button and all it guards, in one go. Keyboard hotkeys, the
// players' binds and everything else stay as they are.
TEST(RaMenuOnce, TheShippedSetupChangesWhole) {
  RaMenuCase c(kRaShippedMenu);
  EXPECT_TRUE(c.run() == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + kRaMenuMark, c.text());
  EXPECT_TRUE(c.run() == RaMenu::kAlreadyDone);
  EXPECT_EQ(kRaMenuDone + kRaMenuMark, c.text());
}

// Save and load state still on the trigger keys (the trigger pins' step has not run).
TEST(RaMenuOnce, TheStateHotkeysOnTheTriggerKeysToo) {
  std::string text = kRaShippedMenu;
  for (const auto& kv : std::vector<std::pair<std::string, std::string>>{
           {"input_save_state_axis", "nul"}, {"input_save_state_btn", "105"},
           {"input_load_state_axis", "nul"}, {"input_load_state_btn", "104"}})
    text = withSetting(text, kv.first, kv.second);
  RaMenuCase c(text);
  EXPECT_TRUE(c.run() == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + kRaMenuMark, c.text());
}

// A 7 is Thimsy's only when Nano moved it there.
TEST(RaMenuOnce, HoldStartOnlyWhenNanoPutItThere) {
  const std::string seven = withSetting(kRaShippedMenu, "input_menu_toggle_gamepad_combo", "7");
  RaMenuCase nanos(seven);
  EXPECT_TRUE(nanos.run(true) == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + kRaMenuMark, nanos.text());
  RaMenuCase users(seven);
  EXPECT_TRUE(users.run(false) == RaMenu::kKept);
  EXPECT_EQ(seven + kRaMenuMark, users.text());
}

// One thing of it changed by the user: all of it stays, so no hotkey loses its guard and the combo never
// goes to 3 beside a hotkey button that blocks it.
TEST(RaMenuOnce, AChangedSetupStaysWhole) {
  for (const auto& kv : std::vector<std::pair<std::string, std::string>>{
           {"input_menu_toggle_gamepad_combo", "0"},        // no combo
           {"input_menu_toggle_gamepad_combo", "4"},        // Start + Select
           {"input_menu_toggle_gamepad_combo", "3"},        // set by hand, with Select still the hotkey button
           {"input_enable_hotkey_btn", "108"},              // Start as the hotkey button
           {"input_enable_hotkey_btn", "nul"},              // none
           {"input_rewind_btn", "100"},                     // a hotkey on another button
           {"input_save_state_axis", "+9"},
           {"input_cheat_toggle_btn", "106"},               // one more hotkey
           {"input_pause_toggle_axis", "-3"},
           {"input_screenshot_mbtn", "2"}}) {               // on a mouse button
    SCOPED_TRACE(kv.first + " " + kv.second);
    const std::string text = withSetting(kRaShippedMenu, kv.first, kv.second);
    ASSERT_NE(kRaShippedMenu, text);
    RaMenuCase c(text);
    EXPECT_TRUE(c.run() == RaMenu::kKept);
    EXPECT_EQ(text + kRaMenuMark, c.text());
    EXPECT_TRUE(c.run() == RaMenu::kAlreadyDone);
  }
}

// A hotkey the user took off needs no guard: the rest is still the shipped setup.
TEST(RaMenuOnce, AHotkeyTakenOffIsNoReasonToKeepTheRest) {
  RaMenuCase c(withSetting(kRaShippedMenu, "input_rewind_btn", "nul"));
  EXPECT_TRUE(c.run() == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + kRaMenuMark, c.text());
}

// RetroArch takes a "nul" hotkey from the controller's autoconfig profile, and those bring a menu button and a
// fast forward button: the two get a button no controller has, also where they were off or had no line.
TEST(RaMenuOnce, NoAutoconfigProfileBringsItsOwnHotkey) {
  RaMenuCase off(withSetting(withSetting(kRaShippedMenu, "input_menu_toggle_btn", "nul"),
                             "input_toggle_fast_forward_btn", "nul"));
  EXPECT_TRUE(off.run() == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + kRaMenuMark, off.text());
  RaMenuCase none("input_enable_hotkey_btn = \"109\"\ninput_menu_toggle_gamepad_combo = \"2\"\n");
  EXPECT_TRUE(none.run() == RaMenu::kSet);
  EXPECT_EQ("input_enable_hotkey_btn = \"nul\"\ninput_menu_toggle_gamepad_combo = \"3\"\n"
            "input_menu_toggle_btn = \"1000\"\ninput_toggle_fast_forward_btn = \"1000\"\n" + kRaMenuMark, none.text());
}

// A config with none of the settings (after Clear Data, before RetroArch saved its own).
TEST(RaMenuOnce, AConfigWithoutTheSettingsStays) {
  RaMenuCase c("video_smooth = \"false\"\n");
  EXPECT_TRUE(c.run() == RaMenu::kKept);
  EXPECT_EQ("video_smooth = \"false\"\n" + kRaMenuMark, c.text());
}

// Every later choice stays, the old setup set again included. RetroArch keeps the mark when it saves.
TEST(RaMenuOnce, LaterChoicesStay) {
  RaMenuCase c(kRaShippedMenu);
  ASSERT_TRUE(c.run() == RaMenu::kSet);
  for (const std::string& text : {withSetting(kRaMenuDone, "input_menu_toggle_gamepad_combo", "2"),
                                  withSetting(kRaMenuDone, "input_menu_toggle_gamepad_combo", "0"),
                                  withSetting(kRaMenuDone, "input_enable_hotkey_btn", "109"), kRaShippedMenu}) {
    writeFile(c.cfg, kRaMenuMark + text);
    EXPECT_TRUE(c.run(true) == RaMenu::kAlreadyDone);
    EXPECT_EQ(kRaMenuMark + text, c.text());
  }
}

// RetroArch's folder moved to a card after the step: the copy has the mark, also after the move's rewrite,
// so a choice made since is not overwritten there.
TEST(RaMenuOnce, ACopyOnACardIsSettledToo) {
  RaMenuCase c(kRaShippedMenu);
  ASSERT_TRUE(c.run() == RaMenu::kSet);
  writeFile(c.cfg, withSetting(c.text(), "input_menu_toggle_gamepad_combo", "2"));
  RaMenuCase card(c.text());
  ASSERT_TRUE(rewriteForMove(card.cfg, "", kCard));
  const std::string moved = card.text();
  EXPECT_NE(std::string::npos, moved.find(kRaMenuMark));
  EXPECT_TRUE(card.run() == RaMenu::kAlreadyDone);
  EXPECT_EQ(moved, card.text());
}

// A card that was out has its config changed once it is back, whatever became of the internal one.
TEST(RaMenuOnce, AConfigThatIsNotThereGetsItsTurnLater) {
  RaMenuCase internal(kRaShippedMenu), card("");
  ASSERT_EQ(0, unlink(card.cfg.c_str()));
  EXPECT_TRUE(internal.run() == RaMenu::kSet);
  EXPECT_TRUE(card.run() == RaMenu::kNoFile);
  EXPECT_NE(0, access(card.cfg.c_str(), F_OK));   // none is made
  writeFile(card.cfg, kRaShippedMenu);
  EXPECT_TRUE(card.run() == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + kRaMenuMark, card.text());
}

// A core's or game's override with a pad hotkey counts on the hotkey button: all of it stays. One without
// (the players' binds, a hotkey that is off, a comment) is no reason.
TEST(RaMenuOnce, AnOverrideWithAHotkeyKeepsTheSetup) {
  RaMenuCase with(kRaShippedMenu);
  with.overrideFile("game.cfg", "input_player1_a_btn = \"97\"\ninput_state_slot_increase_btn = \"103\"\n");
  EXPECT_TRUE(with.run() == RaMenu::kKept);
  EXPECT_EQ(kRaShippedMenu + kRaMenuMark, with.text());
  RaMenuCase without(kRaShippedMenu);
  without.overrideFile("mGBA.cfg", "input_player1_a_btn = \"97\"\ninput_rewind_btn = \"nul\"\n# input_rewind_btn = \"97\"\n");
  EXPECT_TRUE(without.run() == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + kRaMenuMark, without.text());
}

// The overrides are on a card that is out: nothing is decided, not even the mark, until they can be seen.
TEST(RaMenuOnce, OverridesOnACardThatIsOutAreWaitedFor) {
  const std::string away = "rgui_config_directory = \"" + std::string(kRaVolumes) + "THIMSY-NO-CARD/retroarch/config\"\n";
  RaMenuCase c(kRaShippedMenu + away);
  EXPECT_TRUE(c.run() == RaMenu::kWaits);
  EXPECT_EQ(kRaShippedMenu + away, c.text());
  const std::string here = "rgui_config_directory = \"" + c.dir + "\"\n";
  writeFile(c.cfg, kRaShippedMenu + here);
  EXPECT_TRUE(c.run() == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + here + kRaMenuMark, c.text());
}

// A file edited on a PC, its last line without an end.
TEST(RaMenuOnce, WindowsLineEndsAndNoLastNewline) {
  RaMenuCase c("input_enable_hotkey_btn = \"109\"\r\ninput_menu_toggle_gamepad_combo = \"2\"\r\ninput_rewind_btn = 97");
  EXPECT_TRUE(c.run() == RaMenu::kSet);
  EXPECT_EQ("input_enable_hotkey_btn = \"nul\"\r\ninput_menu_toggle_gamepad_combo = \"3\"\r\n"
            "input_rewind_btn = \"nul\"\ninput_menu_toggle_btn = \"1000\"\ninput_toggle_fast_forward_btn = \"1000\"\n" +
            kRaMenuMark, c.text());
}

// Of two lines with one key RetroArch keeps the first: a dead line neither counts nor changes.
TEST(RaMenuOnce, TheFirstLineOfAKeyCounts) {
  const std::string dead = "input_rewind_btn = \"100\"\ninput_enable_hotkey_btn = \"108\"\n";
  RaMenuCase c(kRaShippedMenu + dead);
  EXPECT_TRUE(c.run() == RaMenu::kSet);
  EXPECT_EQ(kRaMenuDone + dead + kRaMenuMark, c.text());
}

// Through a provisioning run: Android's only, not while RetroArch runs or is being launched. Linux's config gets its combo from its profile's rule.
TEST(RaMenuOnce, ByProvisioningOnAndroidWithRetroArchClosed) {
  LinuxHost l;
  const std::string dirs = readFile(l.ra() + "/retroarch.cfg");
  writeFile(l.ra() + "/retroarch.cfg", dirs + kRaShippedMenu);
  android::nanohotkeys::provisionWith(l.host(), "");
  EXPECT_EQ(dirs + kRaShippedMenu, readFile(l.ra() + "/retroarch.cfg"));   // Linux
  android::nanohotkeys::Host android = l.host();
  android.androidSteps = true;
  l.retroarchRuns = true;
  android::nanohotkeys::provisionWith(android, "");
  EXPECT_EQ(dirs + kRaShippedMenu, readFile(l.ra() + "/retroarch.cfg"));
  l.retroarchRuns = false;
  android::nanohotkeys::provisionWith(android, "com.retroarch.aarch64");
  EXPECT_EQ(dirs + kRaShippedMenu, readFile(l.ra() + "/retroarch.cfg"));
  android::nanohotkeys::provisionWith(android, "");
  EXPECT_EQ(dirs + kRaMenuDone + kRaMenuMark, readFile(l.ra() + "/retroarch.cfg"));
}

// RetroArch's folder on a card that comes in after the home's start: the sync Nano's watcher asks for then
// (NanoMenuPS3Folder.cpp retroarchConfigWatchStart) settles the card's config, so the first game has the menu.
TEST(RaMenuOnce, ACardThatComesInLaterIsSettledByTheSync) {
  LinuxHost l;
  const std::string card = l.t / "card.cfg";
  const std::string dirs = readFile(l.ra() + "/retroarch.cfg");
  android::nanohotkeys::Host android = l.host();
  android.androidSteps = true;
  android::nanohotkeys::provisionWith(android, "");
  writeFile(card, dirs + kRaShippedMenu);
  const auto files = android.files;
  android.files = [files, card] {
    android::nanohotkeys::RaFiles f = files();
    f.launchCfg = card;
    return f;
  };
  l.retroarchRuns = true;
  android::nanohotkeys::raComboSyncWith(android);
  EXPECT_EQ(dirs + kRaShippedMenu, readFile(card));
  l.retroarchRuns = false;
  android::nanohotkeys::Host linuxHost = android;
  linuxHost.androidSteps = false;
  android::nanohotkeys::raComboSyncWith(linuxHost);
  EXPECT_EQ(dirs + kRaShippedMenu, readFile(card));
  android::nanohotkeys::raComboSyncWith(android);
  EXPECT_EQ(dirs + kRaMenuDone + kRaMenuMark, readFile(card));
}
