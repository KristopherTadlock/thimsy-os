// Per-game RetroArch multitap files (padmerge56, player_slots_plan.md section 15.1.3, Q12;
// T-N19): writeMultitapOnce writes a game's .rmp / .opt once, only where none exists, holding the
// adapter keys over the user's core-level keys (RetroArch reads only the most specific file, so a
// game file with the adapter keys alone would shadow every core-level option and remap).
//
// Apart from NanoRaConfig_test (which needs NanoHotkeys) so the host runner can build it:
// NanoRaConfig.cpp, NanoJson.cpp and NanoOwnedFiles.cpp are all it takes.

#include <gtest/gtest.h>

#include <fcntl.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "NanoJson.h"
#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"
#include "nano_test_fs.h"
#include "nano_test_util.h"

using namespace android::nanora;
using nanotest::TempDir;

namespace {

std::string readFile(const std::string& p) {
  std::ifstream in(p);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void writeFile(const std::string& p, const std::string& text) { std::ofstream(p) << text; }

bool exists(const std::string& p) {
  struct stat st;
  return stat(p.c_str(), &st) == 0;
}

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

// A RetroArch config folder (retroarch.cfg beside config/ and config/remaps/) with a core's folders.
struct Ra {
  TempDir t{"multitap"};
  std::string cfgDir = t / "config";
  std::string remaps = t / "config/remaps";
  std::string cfg = t / "retroarch.cfg";
  Ra() {
    mkdir(cfgDir.c_str(), 0755);
    mkdir(remaps.c_str(), 0755);
    writeFile(cfg, "rgui_config_directory = \"" + cfgDir + "\"\n");
  }
  void core(const std::string& name) {
    mkdir((cfgDir + "/" + name).c_str(), 0755);
    mkdir((remaps + "/" + name).c_str(), 0755);
  }
  std::string opt(const std::string& core, const std::string& game) const { return cfgDir + "/" + core + "/" + game + ".opt"; }
  std::string rmp(const std::string& core, const std::string& game) const { return remaps + "/" + core + "/" + game + ".rmp"; }
  Multitap multitap(const std::string& table) const {
    Multitap m;
    m.table = table;
    m.raConfig = cfg;
    m.defaultCfgDir = cfgDir;
    m.sidecar = t / "sidecar.json";
    return m;
  }
};

std::string row(const std::string& core, const std::string& game, const std::string& remap, const std::string& options) {
  return "{\"core\":\"" + core + "\",\"game\":\"" + game + "\",\"users\":4,\"remap\":{" + remap + "},\"options\":{" +
         options + "}}";
}
std::string table(const std::vector<std::string>& rows) {
  std::string s = "{\"games\":[";
  for (size_t i = 0; i < rows.size(); i++) s += (i ? "," : "") + rows[i];
  return s + "]}";
}

}  // namespace

TEST(RaMultitap, GameFileMergesCoreLevelKeys) {
  // Review M5/XM4: RetroArch reads only the most specific .opt/.rmp, so a game file holding only the
  // adapter key would shadow the user's core-level options and remaps for that game. The written
  // file carries those keys too (the adapter wins a clash, once); a user's own game file is untouched.
  Ra ra;
  ra.core("Core");
  writeFile(ra.opt("Core", "Core"), "user_opt = \"keep\"\nadapter_opt = \"user\"\n adapter_opt = byhand\n# a comment\n");
  writeFile(ra.rmp("Core", "Core"), "input_player1_joypad_index = \"3\"\ninput_libretro_device_p2 = \"1\"\n");
  writeFile(ra.opt("Core", "Mine"), "mine = \"1\"\n");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "\"adapter_opt\":\"enabled\""),
                        row("Core", "Mine", "", "\"adapter_opt\":\"enabled\"")}));
  Multitap m = ra.multitap(tbl);
  int written = -1;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(2, written);   // Party .opt + .rmp; Mine's own .opt kept, no .rmp row
  std::map<std::string, int> optCount;
  auto opt = parse(readFile(ra.opt("Core", "Party")), &optCount);
  EXPECT_EQ("keep", opt["user_opt"]);
  EXPECT_EQ("enabled", opt["adapter_opt"]);   // adapter wins the clash, once
  EXPECT_EQ(1, optCount["adapter_opt"]);
  EXPECT_EQ(std::string::npos, readFile(ra.opt("Core", "Party")).find("byhand"));   // RetroArch would keep the first
  EXPECT_NE(std::string::npos, readFile(ra.opt("Core", "Party")).find("# a comment"));
  auto rmp = parse(readFile(ra.rmp("Core", "Party")));
  EXPECT_EQ("3", rmp["input_player1_joypad_index"]);
  EXPECT_EQ("257", rmp["input_libretro_device_p2"]);
  EXPECT_EQ("mine = \"1\"\n", readFile(ra.opt("Core", "Mine")));
  EXPECT_FALSE(exists(ra.rmp("Core", "Mine")));
  // Once only: a deleted game file stays deleted.
  ASSERT_EQ(0, unlink(ra.opt("Core", "Party").c_str()));
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
  EXPECT_FALSE(exists(ra.opt("Core", "Party")));
}

TEST(RaMultitap, NoCoreFileMeansOnlyTheAdapterKeys) {
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(1, written);
  const auto rmp = parse(readFile(ra.rmp("Core", "Party")));
  EXPECT_EQ(1u, rmp.size());
  EXPECT_EQ("257", rmp.at("input_libretro_device_p2"));
  EXPECT_FALSE(exists(ra.opt("Core", "Party")));   // no options in the row: no .opt
}

TEST(RaMultitap, AUsersRemapOrOptionsFileIsNeverTouched) {
  // Each kind on its own: the user's own .rmp stays byte for byte while the .opt is still written,
  // and the other way round. Nothing is merged into a user's file.
  Ra ra;
  ra.core("Core");
  writeFile(ra.rmp("Core", "A"), "input_player1_joypad_index = \"2\"\n");
  writeFile(ra.opt("Core", "B"), "core_option = \"user\"\n");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "A", "\"input_libretro_device_p2\":\"257\"", "\"adapter_opt\":\"on\""),
                        row("Core", "B", "\"input_libretro_device_p2\":\"257\"", "\"adapter_opt\":\"on\"")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(2, written);   // A's .opt and B's .rmp
  EXPECT_EQ("input_player1_joypad_index = \"2\"\n", readFile(ra.rmp("Core", "A")));
  EXPECT_EQ("core_option = \"user\"\n", readFile(ra.opt("Core", "B")));
  EXPECT_EQ("on", parse(readFile(ra.opt("Core", "A")))["adapter_opt"]);
  EXPECT_EQ("257", parse(readFile(ra.rmp("Core", "B")))["input_libretro_device_p2"]);
}

TEST(RaMultitap, AZeroLengthLeftoverIsRewrittenButAnyContentIsTheUsers) {
  // The batch is flushed once at its end, not per file, so a power loss can leave a zero-length file
  // of an unrecorded run; it would shadow the core-level options with nothing. Such a file counts as
  // none. A file with anything in it, even a comment, is the user's.
  Ra ra;
  ra.core("Core");
  writeFile(ra.opt("Core", "Core"), "keep_me = \"1\"\n");
  writeFile(ra.opt("Core", "Torn"), "");
  writeFile(ra.opt("Core", "Mine"), "# my own\n");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Torn", "", "\"adapter_opt\":\"on\""),
                        row("Core", "Mine", "", "\"adapter_opt\":\"on\"")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(1, written);
  const auto torn = parse(readFile(ra.opt("Core", "Torn")));
  EXPECT_EQ("on", torn.at("adapter_opt"));
  EXPECT_EQ("1", torn.at("keep_me"));
  EXPECT_EQ("# my own\n", readFile(ra.opt("Core", "Mine")));
}

TEST(RaMultitap, CrLfInTheCoreFileDoesNotLeakIntoTheGameFile) {
  Ra ra;
  ra.core("Core");
  writeFile(ra.opt("Core", "Core"), "keep_me = \"1\"\r\nother = \"2\"\r\n");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "", "\"adapter_opt\":\"on\"")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  const std::string text = readFile(ra.opt("Core", "Party"));
  EXPECT_EQ(std::string::npos, text.find('\r'));
  EXPECT_EQ("1", parse(text)["keep_me"]);
}

TEST(RaMultitap, TheUsersSwitchesWinAndAreRetried) {
  // auto_remaps_enable / game_specific_options false: the user's setting wins, nothing is written
  // and nothing recorded, so turning it back on gets the files. RetroArch running: tried later.
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "\"adapter_opt\":\"on\"")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  writeFile(ra.cfg, "rgui_config_directory = \"" + ra.cfgDir + "\"\nauto_remaps_enable = \"false\"\n");
  EXPECT_EQ(MultitapRan::kRemapsOff, writeMultitapOnce(m, &written, &why));
  writeFile(ra.cfg, "rgui_config_directory = \"" + ra.cfgDir + "\"\ngame_specific_options = \"false\"\n");
  EXPECT_EQ(MultitapRan::kRemapsOff, writeMultitapOnce(m, &written, &why));
  EXPECT_FALSE(exists(ra.rmp("Core", "Party")));
  EXPECT_FALSE(exists(ra.opt("Core", "Party")));
  writeFile(ra.cfg, "rgui_config_directory = \"" + ra.cfgDir + "\"\n");
  m.retroarchRunning = true;
  EXPECT_EQ(MultitapRan::kRunning, writeMultitapOnce(m, &written, &why));
  EXPECT_FALSE(exists(ra.rmp("Core", "Party")));
  m.retroarchRunning = false;
  EXPECT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_TRUE(exists(ra.rmp("Core", "Party")));
  EXPECT_TRUE(exists(ra.opt("Core", "Party")));
}

TEST(RaMultitap, ANewTableWritesOnlyItsNewGames) {
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Old", "\"input_libretro_device_p2\":\"257\"", "")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  ASSERT_EQ(0, unlink(ra.rmp("Core", "Old").c_str()));   // the user deleted it
  writeFile(tbl, table({row("Core", "Old", "\"input_libretro_device_p2\":\"257\"", ""),
                        row("Core", "New", "\"input_libretro_device_p2\":\"257\"", "")}));
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(1, written);
  EXPECT_FALSE(exists(ra.rmp("Core", "Old")));   // a deleted file stays deleted across tables
  EXPECT_TRUE(exists(ra.rmp("Core", "New")));
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
}

TEST(RaMultitap, AnUnwritableRowFailsAndIsNotRecorded) {
  // A name that cannot be a file name (or a key that is not an identifier) is a build bug: the run
  // fails without recording, so it is retried and reported, never silently dropped for good.
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Good", "\"input_libretro_device_p2\":\"257\"", ""),
                        row("Core", "Bad/Game", "\"input_libretro_device_p2\":\"257\"", "")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  EXPECT_EQ(MultitapRan::kFailed, writeMultitapOnce(m, &written, &why));
  EXPECT_FALSE(android::nanoowned::migrationDone(m.sidecar, "ra-multitap-x"));
  EXPECT_EQ(MultitapRan::kFailed, writeMultitapOnce(m, &written, &why));   // retried, not recorded
  writeFile(tbl, table({row("Core", "Good", "\"bad key\":\"1\"", "")}));
  EXPECT_EQ(MultitapRan::kFailed, writeMultitapOnce(m, &written, &why));
  writeFile(tbl, "not json");
  EXPECT_EQ(MultitapRan::kNoTable, writeMultitapOnce(m, &written, &why));
  m.table = ra.t / "missing.json";
  EXPECT_EQ(MultitapRan::kNoTable, writeMultitapOnce(m, &written, &why));
}

TEST(RaMultitap, FilesGoWhereRetroArchLooksForThemByLibraryName) {
  // The folder is the core's library_name with its spaces ("Genesis Plus GX"), under the config and
  // remap folders retroarch.cfg names (a remap folder of its own included).
  Ra ra;
  const std::string remapDir = ra.t / "my remaps";
  mkdir(remapDir.c_str(), 0755);
  writeFile(ra.cfg, "rgui_config_directory = \"" + ra.cfgDir + "\"\ninput_remapping_directory = \"" + remapDir + "\"\n");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Genesis Plus GX", "NBA Jam (USA)", "\"input_libretro_device_p2\":\"1793\"", "")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ("1793", parse(readFile(remapDir + "/Genesis Plus GX/NBA Jam (USA).rmp"))["input_libretro_device_p2"]);
}

TEST(RaMultitap, TheShippedTableWritesCleanly) {
  // The real table (THIMSY_MULTITAP_TABLE, set by the host runner; mods/retroarch-multitap/games.json):
  // every row writes (no unsafe name or key, none over the sidecar's limits), each file holds its
  // adapter keys, a second run changes nothing.
  const char* path = getenv("THIMSY_MULTITAP_TABLE");
  if (!path) GTEST_SKIP() << "THIMSY_MULTITAP_TABLE is not set";
  Ra ra;
  const std::string tbl = readFile(path);
  ASSERT_FALSE(tbl.empty());
  android::njson::Value v;
  ASSERT_TRUE(android::njson::parse(tbl, &v));
  const android::njson::Value* games = v.find("games");
  ASSERT_TRUE(games != nullptr);
  size_t files = 0;
  std::set<std::string> cores;
  for (const auto& g : games->arr) {
    cores.insert(g.getString("core"));
    for (const char* kind : {"remap", "options"}) {
      const android::njson::Value* kv = g.find(kind);
      if (kv && kv->isObject() && !kv->obj.empty()) files++;
    }
  }
  for (const std::string& c : cores) ra.core(c);
  Multitap m = ra.multitap(path);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ((int)files, written);
  EXPECT_GT(written, 1000);
  for (const auto& g : games->arr) {
    for (int kind = 0; kind < 2; kind++) {
      const android::njson::Value* kv = g.find(kind ? "options" : "remap");
      if (!kv || !kv->isObject() || kv->obj.empty()) continue;
      const std::string file = kind ? ra.opt(g.getString("core"), g.getString("game"))
                                    : ra.rmp(g.getString("core"), g.getString("game"));
      const auto got = parse(readFile(file));
      for (const auto& e : kv->obj) EXPECT_EQ(e.second.str, got.count(e.first) ? got.at(e.first) : "(missing)") << file;
    }
  }
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
}

// ---- prov2: a sidecar that cannot be read writes nothing; the "already done" memo ----

TEST(RaMultitap, AnUnreadableSidecarWritesNothing) {
  // Fail closed: a sidecar that is there but cannot be read (not JSON, not an object, "migrations" of
  // the wrong type, an earlier table's record without its file list) may well record files the user
  // has deleted since. Nothing is written, the sidecar is not replaced, and a good sidecar written
  // over it later gets the run as usual.
  struct Case { const char* label; const char* sidecar; };
  const Case cases[] = {
      {"not json", "this is not json"},
      {"not an object", "[1, 2]"},
      {"migrations is a number", "{\"version\": 1, \"migrations\": 5}"},
      {"migrations is null", "{\"version\": 1, \"migrations\": null}"},
      {"an earlier record has no file list", "{\"version\": 1, \"migrations\": {\"ra-multitap-old\": {}}}"},
      {"an earlier record's list is not an array", "{\"version\": 1, \"migrations\": {\"ra-multitap-old\": {\"files\": \"a\"}}}"},
      {"an earlier record lists a non-string", "{\"version\": 1, \"migrations\": {\"ra-multitap-old\": {\"files\": [1]}}}"},
  };
  for (const Case& c : cases) {
    Ra ra;
    ra.core("Core");
    const std::string tbl = ra.t / "games.json";
    writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "\"adapter_opt\":\"on\"")}));
    Multitap m = ra.multitap(tbl);
    writeFile(m.sidecar, c.sidecar);
    int written = 7;
    std::string why;
    const MultitapRan ran = writeMultitapOnce(m, &written, &why);
    EXPECT_TRUE(ran == MultitapRan::kAlreadyDone || ran == MultitapRan::kFailed) << c.label << " -> " << (int)ran;
    EXPECT_EQ(0, written) << c.label;
    EXPECT_FALSE(exists(ra.rmp("Core", "Party"))) << c.label;
    EXPECT_FALSE(exists(ra.opt("Core", "Party"))) << c.label;
    EXPECT_EQ(std::string(c.sidecar), readFile(m.sidecar)) << c.label;   // never replaced
    EXPECT_FALSE(exists(m.sidecar + ".nanotmp")) << c.label;
  }
}

TEST(RaMultitap, ADeletedFileStaysDeletedWhenAnEarlierRecordIsDamaged) {
  // The case that used to write the files back: the done check passes (the new table is not recorded),
  // the earlier table's record is the damaged one, and an empty file list read as "nothing was written".
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Old", "\"input_libretro_device_p2\":\"257\"", "")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  ASSERT_EQ(0, unlink(ra.rmp("Core", "Old").c_str()));   // the user deleted it
  // The sidecar is damaged in the earlier record only, then a new table arrives.
  std::string side = readFile(m.sidecar);
  const size_t files = side.find("\"files\"");
  ASSERT_NE(std::string::npos, files);
  const size_t arr = side.find('[', files);
  const size_t end = side.find(']', arr);
  ASSERT_TRUE(arr != std::string::npos && end != std::string::npos);
  side.replace(arr, end - arr + 1, "\"gone\"");
  writeFile(m.sidecar, side);
  writeFile(tbl, table({row("Core", "Old", "\"input_libretro_device_p2\":\"257\"", ""),
                        row("Core", "New", "\"input_libretro_device_p2\":\"257\"", "")}));
  EXPECT_EQ(MultitapRan::kFailed, writeMultitapOnce(m, &written, &why));
  EXPECT_EQ(0, written);
  EXPECT_FALSE(exists(ra.rmp("Core", "Old")));
  EXPECT_FALSE(exists(ra.rmp("Core", "New")));
  EXPECT_EQ(side, readFile(m.sidecar));
}

namespace {
void aBitLater() { usleep(40 * 1000); }   // a file system's timestamps move in ticks of a few ms
}  // namespace

TEST(RaMultitap, TheDoneCheckCostsNoTableReadOnceMemoised) {
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "")}));
  Multitap m = ra.multitap(tbl);
  m.memoQuietSeconds = 0;
  int written = 0;
  std::string why;
  uint64_t reads = multitapTableReads();
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(reads + 1, multitapTableReads());
  aBitLater();
  // The first pass that finds it recorded reads the table once and remembers.
  ASSERT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
  EXPECT_EQ(reads + 2, multitapTableReads());
  // Every pass after it (a launch) reads and hashes nothing, and writes nothing.
  const std::string sidecarBefore = readFile(m.sidecar);
  for (int i = 0; i < 5; i++) {
    written = 9;
    ASSERT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
    EXPECT_EQ(0, written);
  }
  EXPECT_EQ(reads + 2, multitapTableReads());
  EXPECT_EQ(sidecarBefore, readFile(m.sidecar));
  // A file the user deletes stays deleted through the memo too.
  ASSERT_EQ(0, unlink(ra.rmp("Core", "Party").c_str()));
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
  EXPECT_FALSE(exists(ra.rmp("Core", "Party")));
}

TEST(RaMultitap, AFreshlyTouchedFileIsNotTrustedByTheMemo) {
  // Default quiet period: files made a moment ago may still change within the same clock tick, so
  // nothing is remembered and every pass checks in full (never a stale skip).
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "")}));
  Multitap m = ra.multitap(tbl);
  ASSERT_EQ(2, m.memoQuietSeconds);
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  const uint64_t reads = multitapTableReads();
  for (int i = 1; i <= 3; i++) {
    ASSERT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
    EXPECT_EQ(reads + i, multitapTableReads());
  }
}

TEST(RaMultitap, TheMemoNeverSkipsAWriteAChangedInputNeeds) {
  // Each input the answer depends on, changed while the memo holds: the full check runs again.
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  const std::string rowA = row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "");
  writeFile(tbl, table({rowA}));
  Multitap m = ra.multitap(tbl);
  m.memoQuietSeconds = 0;
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  aBitLater();
  auto memoised = [&]() {
    ASSERT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
    const uint64_t reads = multitapTableReads();
    ASSERT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
    ASSERT_EQ(reads, multitapTableReads());
  };
  memoised();

  // (a) A table of the same size, with its modification time put back, that names another game.
  const std::string rowB = row("Core", "Parte", "\"input_libretro_device_p2\":\"257\"", "");
  ASSERT_EQ(rowA.size(), rowB.size());
  struct stat st;
  ASSERT_EQ(0, stat(tbl.c_str(), &st));
  const struct timespec times[2] = {st.st_atim, st.st_mtim};
  aBitLater();
  writeFile(tbl, table({rowB}));
  ASSERT_EQ(0, utimensat(AT_FDCWD, tbl.c_str(), times, 0));
  uint64_t reads = multitapTableReads();
  EXPECT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(reads + 1, multitapTableReads());
  EXPECT_EQ(1, written);
  EXPECT_TRUE(exists(ra.rmp("Core", "Parte")));
  aBitLater();
  memoised();

  // (b) The table replaced by a new file of the same name (another inode).
  aBitLater();
  writeFile(tbl + ".new", table({rowB, row("Core", "Extra", "\"input_libretro_device_p2\":\"257\"", "")}));
  ASSERT_EQ(0, rename((tbl + ".new").c_str(), tbl.c_str()));
  EXPECT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(1, written);
  EXPECT_TRUE(exists(ra.rmp("Core", "Extra")));
  aBitLater();
  memoised();

  // (c) retroarch.cfg turns the per-game files off, then on again: the user's setting is seen at once.
  aBitLater();
  writeFile(ra.cfg, "rgui_config_directory = \"" + ra.cfgDir + "\"\nauto_remaps_enable = \"false\"\n");
  EXPECT_EQ(MultitapRan::kRemapsOff, writeMultitapOnce(m, &written, &why));
  aBitLater();
  writeFile(ra.cfg, "rgui_config_directory = \"" + ra.cfgDir + "\"\n");
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
  aBitLater();
  memoised();

  // (d) A config that moves the remap folder is another folder pair: a full check, recorded anew, and its
  // own files written there (review NR-2: RetroArch reads the new folder, not the one the files went to
  // before; what each folder was given once is that folder's, so nothing in the first one comes back).
  const std::string other = ra.t / "other_remaps";
  mkdir(other.c_str(), 0755);
  mkdir((other + "/Core").c_str(), 0755);
  aBitLater();
  writeFile(ra.cfg, "rgui_config_directory = \"" + ra.cfgDir + "\"\ninput_remapping_directory = \"" + other + "\"\n");
  reads = multitapTableReads();
  EXPECT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(reads + 1, multitapTableReads());
  EXPECT_EQ(2, written);   // Parte and Extra, in the folder RetroArch now reads
  EXPECT_TRUE(exists(other + "/Core/Parte.rmp"));
  EXPECT_TRUE(exists(other + "/Core/Extra.rmp"));
  aBitLater();
  memoised();

  // (e) The sidecar deleted: nothing records the run any more, so the files are looked at again, and
  // the rows whose files are not there are written.
  aBitLater();
  ASSERT_EQ(0, unlink((other + "/Core/Extra.rmp").c_str()));
  ASSERT_EQ(0, unlink(m.sidecar.c_str()));
  reads = multitapTableReads();
  EXPECT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(reads + 1, multitapTableReads());
  EXPECT_EQ(1, written);   // Extra again; Parte is there
  EXPECT_TRUE(exists(other + "/Core/Extra.rmp"));
  EXPECT_TRUE(exists(other + "/Core/Parte.rmp"));
  aBitLater();
  memoised();

  // (f) The sidecar replaced by something unreadable: fail closed, never the memo's old answer, and
  // nothing the user deleted comes back.
  ASSERT_EQ(0, unlink((other + "/Core/Parte.rmp").c_str()));
  aBitLater();
  writeFile(m.sidecar, "garbage");
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
  EXPECT_EQ(0, written);
  EXPECT_FALSE(exists(other + "/Core/Parte.rmp"));
  EXPECT_EQ("garbage", readFile(m.sidecar));
  reads = multitapTableReads();
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
  EXPECT_EQ(reads + 1, multitapTableReads());   // not remembered: it was never read as recorded
  // ... and being unreadable it is not remembered as recorded: a good sidecar is looked at in full.
  aBitLater();
  ASSERT_EQ(0, unlink(m.sidecar.c_str()));
  reads = multitapTableReads();
  EXPECT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(reads + 1, multitapTableReads());
}

// ---- padmerge56 round 3: review NR-2 and NR-3 ----

TEST(RaMultitap, AnotherConfigFolderGetsItsOwnFilesNotTheFirstFoldersMemory) {
  // NR-2: the "written earlier" set was keyed by the relative path alone, so a run against folder A
  // suppressed every file for folder B: RetroArch's folder on a card that was not mounted yet when the
  // home first provisioned (the launch config then named the default folders), or moved by the user.
  Ra a;
  a.core("Core");
  Ra b;
  b.core("Core");
  const std::string tbl = a.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "\"adapter_opt\":\"on\"")}));
  Multitap ma = a.multitap(tbl);
  Multitap mb = b.multitap(tbl);
  mb.sidecar = ma.sidecar;   // one ownership sidecar, two RetroArch folders
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(ma, &written, &why)) << why;
  EXPECT_EQ(2, written);
  EXPECT_FALSE(exists(b.rmp("Core", "Party")));
  // Folder B: its files are written, whatever folder A recorded.
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(mb, &written, &why)) << why;
  EXPECT_EQ(2, written);
  EXPECT_TRUE(exists(b.rmp("Core", "Party")));
  EXPECT_TRUE(exists(b.opt("Core", "Party")));
  // A again: recorded, nothing rewritten; a file the user deleted in A stays deleted, B's is untouched.
  ASSERT_EQ(0, unlink(a.opt("Core", "Party").c_str()));
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(ma, &written, &why));
  EXPECT_FALSE(exists(a.opt("Core", "Party")));
  EXPECT_TRUE(exists(b.opt("Core", "Party")));
  // A new table on A: deleted-stays-deleted still holds for A (its own record), and B's deletion
  // is B's: a file deleted in B is not brought back by A's record or the other way round.
  ASSERT_EQ(0, unlink(b.rmp("Core", "Party").c_str()));
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "\"adapter_opt\":\"on\""),
                        row("Core", "New", "\"input_libretro_device_p2\":\"257\"", "")}));
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(ma, &written, &why)) << why;
  EXPECT_EQ(1, written);   // New only
  EXPECT_FALSE(exists(a.opt("Core", "Party")));
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(mb, &written, &why)) << why;
  EXPECT_EQ(1, written);   // New in B; B's deleted Party.rmp stays deleted
  EXPECT_FALSE(exists(b.rmp("Core", "Party")));
  EXPECT_TRUE(exists(b.rmp("Core", "New")));
}

TEST(RaMultitap, ARecordOfAnOlderBuildHoldsItsFolderThroughItsId) {
  // Records written before the fix list bare relative paths under "ra-multitap-<table>-<folder>": the
  // id attributes them, so the same folder keeps its deleted files deleted, and another folder is not
  // held back by them (no migration of the sidecar).
  Ra a;
  a.core("Core");
  Ra b;
  b.core("Core");
  const std::string tbl = a.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "")}));
  Multitap ma = a.multitap(tbl);
  Multitap mb = b.multitap(tbl);
  mb.sidecar = ma.sidecar;
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(ma, &written, &why)) << why;
  ASSERT_EQ(0, unlink(a.rmp("Core", "Party").c_str()));   // the user deleted it
  // An older table's record of folder A (what the older build wrote: the id's second hash is A's).
  std::vector<android::nanoowned::MigrationRecord> recs;
  ASSERT_TRUE(android::nanoowned::migrationRecords(ma.sidecar, "ra-multitap-", &recs));
  ASSERT_EQ(1u, recs.size());
  const std::string folderA = recs[0].id.substr(recs[0].id.rfind('-') + 1);
  ASSERT_EQ(1u, recs[0].files.size());
  EXPECT_EQ("remap/Core/Party.rmp", recs[0].files[0]);   // bare, as before
  ASSERT_TRUE(android::nanoowned::recordMigration(ma.sidecar, "ra-multitap-0123456789abcdef-" + folderA,
                                                  {"remap/Core/Party.rmp"}));
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", ""),
                        row("Core", "New", "\"input_libretro_device_p2\":\"257\"", "")}));
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(ma, &written, &why)) << why;
  EXPECT_EQ(1, written);
  EXPECT_FALSE(exists(a.rmp("Core", "Party")));
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(mb, &written, &why)) << why;
  EXPECT_EQ(2, written);   // both, in B
}

TEST(RaMultitap, TableRevisionsLeaveOneRecordPerFolder) {
  // Each record lists all the folder's files, so the older ones ('-part' too) are removed with the
  // write: kept, they fill the shared sidecar to its 1 MiB limit after some updates.
  Ra a;
  a.core("Core");
  Ra b;
  b.core("Core");
  const std::string tbl = a.t / "games.json";
  const std::string remap = "\"input_libretro_device_p2\":\"257\"";
  Multitap ma = a.multitap(tbl);
  Multitap mb = b.multitap(tbl);
  mb.sidecar = ma.sidecar;
  int written = 0;
  std::string why;
  std::vector<std::string> rows{row("Core", "G0", remap, "")};
  writeFile(tbl, table({rows[0]}));
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(mb, &written, &why)) << why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(ma, &written, &why)) << why;
  ASSERT_EQ(0, unlink(a.rmp("Core", "G0").c_str()));   // the user deleted it
  // A revision with an unsafe row leaves a '-part' record.
  writeFile(tbl, table({rows[0], row("Core", "P", remap, ""), row("..", "Bad", remap, "")}));
  ASSERT_EQ(MultitapRan::kFailed, writeMultitapOnce(ma, &written, &why)) << why;
  std::vector<android::nanoowned::MigrationRecord> recs;
  ASSERT_TRUE(android::nanoowned::migrationRecords(ma.sidecar, "ra-multitap-", &recs));
  EXPECT_EQ(2u, recs.size()) << "one for each folder";
  for (int i = 1; i <= 3; i++) {
    rows.push_back(row("Core", "G" + std::to_string(i), remap, ""));
    std::string body = rows[0];
    for (size_t k = 1; k < rows.size(); k++) body += "," + rows[k];
    writeFile(tbl, table({body}));
    ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(ma, &written, &why)) << why;
    recs.clear();
    ASSERT_TRUE(android::nanoowned::migrationRecords(ma.sidecar, "ra-multitap-", &recs));
    EXPECT_EQ(2u, recs.size()) << i;
    EXPECT_FALSE(exists(a.rmp("Core", "G0"))) << i;
  }
}

TEST(RaMultitap, ARowThatCannotBeWrittenDoesNotStopTheOthers) {
  // NR-3: a game file's place taken by a folder (or a link, or a file where the core's folder goes)
  // skips that row; the rows after it are written and the run is recorded, so the next home start
  // does not read and hash the table again.
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  const std::string remap = "\"input_libretro_device_p2\":\"257\"";
  writeFile(tbl, table({row("Core", "First", remap, ""), row("Core", "AFolder", remap, ""),
                        row("Core", "ALink", remap, ""), row("Core", "Last", remap, ""),
                        row("NotAFolder", "Orphan", remap, ""), row("Core", "AfterTheCore", remap, "")}));
  mkdir(ra.rmp("Core", "AFolder").c_str(), 0755);                 // EINVAL: not a regular file
  ASSERT_EQ(0, symlink("/etc/passwd", ra.rmp("Core", "ALink").c_str()));   // ELOOP: never followed
  writeFile(ra.remaps + "/NotAFolder", "a file where the core's folder goes");   // ENOTDIR
  Multitap m = ra.multitap(tbl);
  int written = -1;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(3, written);   // First, Last, AfterTheCore
  EXPECT_TRUE(exists(ra.rmp("Core", "First")));
  EXPECT_TRUE(exists(ra.rmp("Core", "Last")));
  EXPECT_TRUE(exists(ra.rmp("Core", "AfterTheCore")));
  EXPECT_NE(std::string::npos, why.find("left out")) << why;   // said, for the log
  // Not touched: the folder and the link are as they were (the link's target is not written through).
  struct stat st;
  ASSERT_EQ(0, lstat(ra.rmp("Core", "AFolder").c_str(), &st));
  EXPECT_TRUE(S_ISDIR(st.st_mode));
  ASSERT_EQ(0, lstat(ra.rmp("Core", "ALink").c_str(), &st));
  EXPECT_TRUE(S_ISLNK(st.st_mode));
  // Recorded: the next pass is "already done" without another table read once the memo holds.
  m.memoQuietSeconds = 0;
  aBitLater();
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
  aBitLater();
  const uint64_t reads = multitapTableReads();
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
  EXPECT_EQ(reads, multitapTableReads());
}

namespace {
// The permission-failure case, as the user the writer cannot read a file of: root reads everything, so
// when this runs as root the scenario runs in a child that has dropped to "nobody" (the folder handed to
// it first). Returns "" when every check held, else what failed.
std::string retryScenario(Ra& ra, const std::string& tbl) {
  std::string bad;
  auto check = [&](bool ok, const char* what) { if (!ok) bad += std::string(what) + "; "; };
  Multitap m = ra.multitap(tbl);
  int written = -1;
  std::string why;
  check(MultitapRan::kFailed == writeMultitapOnce(m, &written, &why), "the first run fails (retried later)");
  check(2 == written, "the rows around the locked file are written");
  check(exists(ra.rmp("Core", "Before")) && exists(ra.rmp("Core", "After")), "Before and After exist");
  check(unlink(ra.rmp("Core", "Before").c_str()) == 0, "the user deletes Before");   // before the next pass
  check(chmod(ra.rmp("Core", "Locked").c_str(), 0644) == 0, "the lock is lifted");
  check(MultitapRan::kDone == writeMultitapOnce(m, &written, &why), "the next run completes");
  check(0 == written, "nothing is rewritten");
  check(!exists(ra.rmp("Core", "Before")), "the deleted file stays deleted (recorded by the failed run)");
  check("the user's" == readFile(ra.rmp("Core", "Locked")), "the user's file is untouched");
  return bad;
}
}  // namespace

TEST(RaMultitap, ARowTheFileSystemMayAcceptLaterIsRetriedAndWhatWasWrittenIsRecorded) {
  // A permission failure on one game's file: the rows around it are written, the run is not recorded
  // (the next pass retries), and what was written is already recorded so a file the user deletes before
  // that pass stays deleted.
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  const std::string remap = "\"input_libretro_device_p2\":\"257\"";
  writeFile(tbl, table({row("Core", "Before", remap, ""), row("Core", "Locked", remap, ""), row("Core", "After", remap, "")}));
  writeFile(ra.rmp("Core", "Locked"), "the user's");
  ASSERT_EQ(0, chmod(ra.rmp("Core", "Locked").c_str(), 0));
  if (geteuid() != 0) {
    const std::string bad = retryScenario(ra, tbl);
    EXPECT_EQ("", bad);
    return;
  }
  // As root: the whole tree handed to nobody, the scenario run as nobody in a child.
  ASSERT_EQ(0, system(("chown -R 65534:65534 '" + ra.t.path() + "'").c_str()));
  ASSERT_EQ(0, chmod(ra.t.path().c_str(), 0755));
  const pid_t pid = fork();
  ASSERT_GE(pid, 0);
  if (pid == 0) {
    if (setgroups(0, nullptr) != 0 || setgid(65534) != 0 || setuid(65534) != 0 || geteuid() != 65534) _exit(2);
    const std::string bad = retryScenario(ra, tbl);
    if (!bad.empty()) fprintf(stderr, "retry scenario: %s\n", bad.c_str());
    _exit(bad.empty() ? 0 : 1);
  }
  int status = 0;
  ASSERT_EQ(pid, waitpid(pid, &status, 0));
  EXPECT_TRUE(WIFEXITED(status));
  EXPECT_EQ(0, WEXITSTATUS(status));
}

TEST(RaMultitap, AnUnsafeRowStillFailsButWhatWasWrittenStaysDeletedWhenDeleted) {
  // The existing fail-closed rule for a table the writer cannot write (a build bug) holds, and the files
  // the failed run made are recorded as a partial record of the folder.
  Ra ra;
  ra.core("Core");
  const std::string tbl = ra.t / "games.json";
  const std::string remap = "\"input_libretro_device_p2\":\"257\"";
  writeFile(tbl, table({row("Core", "Good", remap, ""), row("Core", "Bad/Game", remap, "")}));
  Multitap m = ra.multitap(tbl);
  int written = 0;
  std::string why;
  EXPECT_EQ(MultitapRan::kFailed, writeMultitapOnce(m, &written, &why));
  EXPECT_EQ(1, written);
  ASSERT_EQ(0, unlink(ra.rmp("Core", "Good").c_str()));
  EXPECT_EQ(MultitapRan::kFailed, writeMultitapOnce(m, &written, &why));   // retried, still not recorded as done
  EXPECT_EQ(0, written);
  EXPECT_FALSE(exists(ra.rmp("Core", "Good")));
}

// ---- PROV-1: the batch in passes, and a lock that is not waited for without end ----

TEST(RaMultitap, PassesWriteTheWholeTableAndRecordEachOne) {
  // maxFiles: a call writes that many files, records them and says kPart, so the caller can let the config
  // lock go; the next call goes on from the record. A file the user deletes between two passes stays
  // deleted, a file of the user's is not counted, and the end is recorded as one whole run.
  Ra ra;
  ra.core("Core");
  std::vector<std::string> rows;
  for (int i = 0; i < 5; i++)
    rows.push_back(row("Core", "G" + std::to_string(i), "", "\"adapter_opt\":\"on\""));
  writeFile(ra.opt("Core", "G1"), "mine = \"1\"\n");
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table(rows));
  Multitap m = ra.multitap(tbl);
  m.maxFiles = 2;
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kPart, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(2, written);   // G0 and G2
  EXPECT_TRUE(exists(ra.opt("Core", "G2")));
  EXPECT_FALSE(exists(ra.opt("Core", "G3")));
  ASSERT_EQ(0, unlink(ra.opt("Core", "G0").c_str()));
  // RetroArch started between the passes: nothing more until it is closed.
  m.retroarchRunning = true;
  EXPECT_EQ(MultitapRan::kRunning, writeMultitapOnce(m, &written, &why));
  EXPECT_FALSE(exists(ra.opt("Core", "G3")));
  m.retroarchRunning = false;
  MultitapRan ran = MultitapRan::kPart;
  int total = 0, calls = 0;
  while (ran == MultitapRan::kPart && calls++ < 10) {
    ran = writeMultitapOnce(m, &written, &why);
    total += written;
  }
  EXPECT_EQ(MultitapRan::kDone, ran) << why;
  EXPECT_EQ(2, total);   // G3 and G4, no more
  EXPECT_FALSE(exists(ra.opt("Core", "G0")));
  EXPECT_EQ("mine = \"1\"\n", readFile(ra.opt("Core", "G1")));
  EXPECT_TRUE(exists(ra.opt("Core", "G4")));
  std::vector<android::nanoowned::MigrationRecord> recs;
  ASSERT_TRUE(android::nanoowned::migrationRecords(m.sidecar, "ra-multitap-", &recs));
  ASSERT_EQ(1u, recs.size());   // the "-part" records gave way to the whole one
  EXPECT_EQ(std::string::npos, recs[0].id.find("-part"));
  EXPECT_EQ(4u, recs[0].files.size());
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why));
}

TEST(RaMultitap, APassEndsWhenItsTimeIsUp) {
  // maxMs, for a slow card: a call stops beginning files then, records what it wrote and says kPart; it
  // always writes one at least, so the passes end.
  Ra ra;
  const int kRows = 400;
  std::vector<std::string> rows;
  for (int i = 0; i < kRows; i++)
    rows.push_back(row("Core", "G" + std::to_string(i), "", "\"adapter_opt\":\"on\""));
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table(rows));
  Multitap m = ra.multitap(tbl);
  m.maxFiles = 0;
  m.maxMs = 1;
  int total = 0, calls = 0;
  std::string why;
  MultitapRan ran = MultitapRan::kPart;
  while (ran == MultitapRan::kPart && calls++ <= kRows) {
    int written = 0;
    ran = writeMultitapOnce(m, &written, &why);
    if (ran == MultitapRan::kPart) EXPECT_GE(written, 1);
    total += written;
  }
  EXPECT_EQ(MultitapRan::kDone, ran) << why;
  EXPECT_EQ(kRows, total);
  EXPECT_GT(calls, 1);
}

TEST(RaMultitap, ThePassesOfTheShippedTableEnd) {
  const char* shipped = getenv("THIMSY_MULTITAP_TABLE");
  if (!shipped || !*shipped) GTEST_SKIP();
  Ra ra;
  Multitap m = ra.multitap(shipped);
  m.maxFiles = 200;
  int total = 0, calls = 0;
  std::string why;
  MultitapRan ran = MultitapRan::kPart;
  while (ran == MultitapRan::kPart && calls++ < 50) {
    int written = 0;
    ran = writeMultitapOnce(m, &written, &why);
    EXPECT_LE(written, 200);
    total += written;
  }
  EXPECT_EQ(MultitapRan::kDone, ran) << why;
  EXPECT_GT(total, 1000);
  EXPECT_EQ((total + 199) / 200, calls);
}

TEST(RaMultitap, LinuxsHomeFolderNamesAreTheDefaultFolders) {
  // Linux (OA-86): before RetroArch's first start retroarch.cfg names no folder, and after it the same ones
  // as "~/.config/retroarch/config". The files go under the settings folder both times, and it is one run:
  // a file the user deleted in between stays deleted.
  Ra ra;
  const std::string tbl = ra.t / "games.json";
  writeFile(tbl, table({row("Core", "Party", "\"input_libretro_device_p2\":\"257\"", "\"adapter_opt\":\"on\"")}));
  Multitap m = ra.multitap(tbl);
  const std::string home = ra.t / "";
  m.raw = [home](const std::string& p) { return p.compare(0, 2, "~/") == 0 ? home + p.substr(2) : p; };
  writeFile(ra.cfg, "# Thimsy's hotkey binds\n");
  int written = 0;
  std::string why;
  ASSERT_EQ(MultitapRan::kDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_EQ(2, written);
  EXPECT_EQ("on", parse(readFile(ra.opt("Core", "Party")))["adapter_opt"]);
  EXPECT_EQ("257", parse(readFile(ra.rmp("Core", "Party")))["input_libretro_device_p2"]);
  ASSERT_EQ(0, unlink(ra.opt("Core", "Party").c_str()));
  writeFile(ra.cfg, "rgui_config_directory = \"~/config\"\ninput_remapping_directory = \"~/config/remaps\"\n");
  EXPECT_EQ(MultitapRan::kAlreadyDone, writeMultitapOnce(m, &written, &why)) << why;
  EXPECT_FALSE(exists(ra.opt("Core", "Party")));
  // The switches in a saved retroarch.cfg are the user's here too.
  writeFile(tbl, table({row("Core", "Later", "\"input_libretro_device_p2\":\"257\"", "")}));
  writeFile(ra.cfg, "rgui_config_directory = \"~/config\"\nauto_remaps_enable = \"false\"\n");
  EXPECT_EQ(MultitapRan::kRemapsOff, writeMultitapOnce(m, &written, &why));
}

TEST(RaMultitap, ALockWaitedForIsBounded) {
  // The render thread writes a disc index under the config lock: it waits so long and no longer.
  TempDir t("ralock");
  const std::string path = t / "lock";
  {
    RaConfigLock free(100, path.c_str());
    EXPECT_FALSE(free.busy());
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    RaConfigLock second(200, path.c_str());   // its own open file: held against the first
    clock_gettime(CLOCK_MONOTONIC, &b);
    EXPECT_TRUE(second.busy());
    const long ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    EXPECT_GE(ms, 200);
    EXPECT_LT(ms, 5000);
  }
  RaConfigLock again(0, path.c_str());   // let go with the first
  EXPECT_FALSE(again.busy());
  RaConfigLock nowhere(0, (t / "no/such/lock").c_str());   // no lock file: not held, not busy (as before)
  EXPECT_FALSE(nowhere.busy());
}
