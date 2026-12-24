// Thimsy's per-game arcade remaps (NanoArcadeRemap, arcade_controls_plan.md §6.2, phase 5): the
// decision from the arcade tables (the fixtures in test/fixtures/buttonmap/arcade), the button
// remap that puts a game's buttons where the layout wants them, and the launch-time runner on a
// scratch RetroArch folder: never over the player's files, its own file gone once theirs appears,
// still its own after RetroArch saves it again on exit and after its remap folder moves to the card, a
// reset that takes only its own, nothing while RetroArch runs (and written once it has closed), never
// over the player's own device type.

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "NanoArcadeRemap.h"
#include "NanoOwnedFiles.h"
#include "nano_test_fs.h"

using namespace android;
using namespace android::nanoarcade;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void put(const std::string& path, const std::string& text) {
    for (size_t i = 1; i < path.size(); i++)
        if (path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    std::ofstream(path, std::ios::binary) << text;
}

bool exists(const std::string& p) { return access(p.c_str(), F_OK) == 0; }

std::string arcadeDir() { return nanotest::fixture("buttonmap/arcade"); }

GameFacts facts(const std::string& core, const std::string& set) {
    return gameFacts(arcadeDir(), core, "/storage/emulated/0/ROMs/arcade/" + set + ".zip");
}

// A RetroArch folder in a temp dir (its config naming it), and a launch of `core` with `rom` there.
struct Folder {
    nanotest::TempDir t{"arcrmp"};
    std::string cfgDir() const { return t / "config"; }
    std::string remaps(const std::string& lib) const { return t / "config/remaps/" + lib; }
    Folder() {
        put(t / "retroarch.cfg", "auto_remaps_enable = \"true\"\nrgui_config_directory = \"" + cfgDir() +
                                     "\"\ninput_remapping_directory = \"" + (t / "config/remaps") + "\"\n");
        mkdir((t / "config").c_str(), 0755);
        mkdir((t / "config/remaps").c_str(), 0755);
    }
    Launch launch(const std::string& core, const std::string& rom) const {
        Launch l;
        l.core = core;
        l.romPath = rom;
        l.arcadeDir = arcadeDir();
        l.raConfig = t / "retroarch.cfg";
        l.defaultCfgDir = cfgDir();
        l.sidecar = t / "owned.json";
        return l;
    }
};

const char* const kKof = "/storage/emulated/0/ROMs/neogeo/kof98.zip";

// What RetroArch 1.22.2 writes over the remap in use when the game closes (input_remapping_save_file,
// remap_save_on_exit on): no comment, the button keys that differ, then for each of `ports` ports its
// device, analog-to-d-pad mode and remap port, then the turbo settings. `p1` overrides port 1's
// keys (its device, its mode) and adds others.
std::string raResave(const std::map<std::string, std::string>& p1, int ports = 5,
                     const std::map<std::string, std::string>& turbo = {}) {
    std::string t;
    std::map<std::string, std::string> keys;
    for (int i = 1; i <= ports; i++) {
        const std::string n = std::to_string(i);
        keys["input_libretro_device_p" + n] = "1";
        keys["input_player" + n + "_analog_dpad_mode"] = "0";
        keys["input_remap_port_p" + n] = std::to_string(i - 1);
    }
    for (const auto& kv : p1) keys[kv.first] = kv.second;
    std::map<std::string, std::string> tb = {{"input_turbo_enable", "true"}, {"input_turbo_allow_dpad", "false"},
                                             {"input_turbo_mode", "0"},      {"input_turbo_bind", "-1"},
                                             {"input_turbo_button", "0"},    {"input_turbo_period", "6"},
                                             {"input_turbo_duty_cycle", "0"}};
    for (const auto& kv : turbo) tb[kv.first] = kv.second;
    for (const auto& kv : keys) t += kv.first + " = \"" + kv.second + "\"\n";
    for (const auto& kv : tb) t += kv.first + " = \"" + kv.second + "\"\n";
    return t;
}

}  // namespace

// The remap is a permutation of the face buttons: the targeted positions, and no button lost.
TEST(ArcadeRemap, ButtonRemap) {
    EXPECT_EQ(0, retroPadId("b"));
    EXPECT_EQ(9, retroPadId("x"));
    EXPECT_EQ(15, retroPadId("r3"));
    EXPECT_EQ(-1, retroPadId("z"));
    const std::map<int, std::string> mini = {{1, "y"}, {2, "b"}, {3, "x"}, {4, "a"}};
    // MAME's layout B (Samurai Shodown II: A Y, B X, C B, D A) to the NEOGEO mini pad: B and X swap.
    EXPECT_EQ((std::map<int, int>{{0, 9}, {9, 0}}), buttonRemap({"y", "x", "b", "a", "l", "r"}, mini));
    // Layout C (Samurai Shodown IV: A Y, B X, C A, D B).
    EXPECT_EQ((std::map<int, int>{{0, 9}, {8, 0}, {9, 8}}), buttonRemap({"y", "x", "a", "b"}, mini));
    // Already the mini layout: nothing.
    EXPECT_TRUE(buttonRemap({"y", "b", "x", "a"}, mini).empty());
    // Six buttons over MAME 2003-Plus's RetroPad (B A Y X L R), to Y L X B A R.
    const std::map<int, int> mk =
        buttonRemap({"b", "a", "y", "x", "l", "r"}, {{1, "y"}, {2, "l"}, {3, "x"}, {4, "b"}, {5, "a"}, {6, "r"}});
    EXPECT_EQ((std::map<int, int>{{0, 9}, {1, 0}, {8, 10}, {9, 1}, {10, 8}}), mk);
    // Fewer buttons than targets, and a target on a position the core does not use: still a
    // permutation (every id sent once).
    const std::map<int, int> two = buttonRemap({"b", "a"}, {{1, "y"}, {2, "x"}});
    std::map<int, int> sent;
    for (int s : {0, 1, 8, 9}) sent[two.count(s) ? two.at(s) : s]++;
    for (const auto& kv : sent) EXPECT_EQ(1, kv.second) << kv.first;
    EXPECT_EQ(0, two.at(1));   // Y sends B: game button 1
    EXPECT_EQ(8, two.at(9));   // X sends A: game button 2
}

TEST(ArcadeRemap, Facts) {
    GameFacts g = facts("fbneo", "kof98");
    EXPECT_TRUE(g.found);
    EXPECT_EQ("neogeo", g.cls);
    EXPECT_EQ((std::vector<std::string>{"b", "a", "y", "x"}), g.coreIds);   // Classic's numbered entries
    EXPECT_FALSE(g.modernIsClassic);
    g = facts("fbneo", "ms5pcb");   // a Neo Geo PCB set: HW_NEOGEO leaves it out, Modern is Classic
    EXPECT_EQ("neogeo", g.cls);
    EXPECT_TRUE(g.modernIsClassic);
    EXPECT_FALSE(facts("fbneo", "sf2").modernIsClassic);
    g = facts("mamearcade", "samsho2");
    EXPECT_EQ("fourb", g.mameProfile);
    EXPECT_EQ((std::vector<std::string>{"y", "x", "b", "a", "l", "r", "l3", "r3"}), g.coreIds);
    g = facts("mame2003_plus", "sf2");
    EXPECT_EQ("sf6", g.mameProfile);   // MAME's profile for the same set
    EXPECT_EQ("b", g.coreIds.at(0));
    g = facts("mame2003_plus", "mk2");
    EXPECT_EQ("mk", g.mameProfile);
    EXPECT_FALSE(facts("fbneo", "notagame").found);
    EXPECT_FALSE(facts("snes9x", "kof98").found);
    EXPECT_EQ("", libraryFor("snes9x"));
    EXPECT_EQ("MAME 2003-Plus", libraryFor("mame2003_plus"));
}

// D2, D7: what each core needs to even out, per setting.
TEST(ArcadeRemap, Wanted) {
    // FinalBurn Neo's Neo Geo games: the Modern device for the NEOGEO mini pad; nothing for Classic.
    Wanted w = wantedRemap(facts("fbneo", "kof98"), NeoLayout::kMini, Choice::kAuto, false);
    ASSERT_TRUE(w.write);
    EXPECT_EQ(std::vector<std::string>{"input_libretro_device_p1"}, w.keys);
    EXPECT_NE(std::string::npos, w.text.find("input_libretro_device_p1 = \"517\"\n"));
    EXPECT_EQ(std::string::npos, w.text.find("input_player1_btn_"));   // a device-only file: no button keys
    EXPECT_FALSE(wantedRemap(facts("fbneo", "kof98"), NeoLayout::kClassic, Choice::kAuto, false).write);
    // The Neo Geo PCB sets: 517 would change nothing, so button keys put A Y, B B, C X, D A.
    w = wantedRemap(facts("fbneo", "ms5pcb"), NeoLayout::kMini, Choice::kAuto, false);
    ASSERT_TRUE(w.write);
    EXPECT_EQ(std::string::npos, w.text.find("input_libretro_device_p1"));
    EXPECT_EQ((std::vector<std::string>{"input_player1_btn_b", "input_player1_btn_y", "input_player1_btn_a",
                                        "input_player1_btn_x"}),
              w.keys);
    EXPECT_NE(std::string::npos, w.text.find("input_player1_btn_b = \"8\"\ninput_player1_btn_y = \"0\"\n"
                                             "input_player1_btn_a = \"9\"\ninput_player1_btn_x = \"1\"\n"));
    EXPECT_FALSE(wantedRemap(facts("fbneo", "ms5pcb"), NeoLayout::kClassic, Choice::kAuto, false).write);
    EXPECT_FALSE(wantedRemap(facts("fbneo", "sf2"), NeoLayout::kMini, Choice::kAuto, false).write);
    // Arcade Layout: Fight pad is Modern for any game; Core default writes nothing.
    w = wantedRemap(facts("fbneo", "sf2"), NeoLayout::kMini, Choice::kFightPad, false);
    EXPECT_NE(std::string::npos, w.text.find("\"517\""));
    // For a Neo Geo PCB set too, where that device moves nothing: the same buttons by keys beside it.
    w = wantedRemap(facts("fbneo", "ms5pcb"), NeoLayout::kClassic, Choice::kFightPad, false);
    EXPECT_EQ((Settings{{"input_libretro_device_p1", "517"}, {"input_player1_btn_b", "8"}, {"input_player1_btn_y", "0"},
                        {"input_player1_btn_a", "9"}, {"input_player1_btn_x", "1"}}),
              w.values);
    EXPECT_TRUE(setsOnly(w.values, w.text, {}));
    EXPECT_FALSE(wantedRemap(facts("fbneo", "kof98"), NeoLayout::kMini, Choice::kCoreDefault, false).write);
    // libretro MAME, profiles on: layout B evened out to mini, the Neo Geo profile left as it is; with
    // Classic every Neo Geo game remapped; with profiles off (the player's choice) nothing.
    w = wantedRemap(facts("mamearcade", "samsho2"), NeoLayout::kMini, Choice::kAuto, true);
    ASSERT_TRUE(w.write);
    EXPECT_EQ((std::vector<std::string>{"input_player1_btn_b", "input_player1_btn_x"}), w.keys);
    EXPECT_NE(std::string::npos, w.text.find("input_player1_btn_b = \"9\"\ninput_player1_btn_x = \"0\"\n"));
    EXPECT_FALSE(wantedRemap(facts("mamearcade", "kof98"), NeoLayout::kMini, Choice::kAuto, true).write);
    const Wanted classic = wantedRemap(facts("mamearcade", "kof98"), NeoLayout::kClassic, Choice::kAuto, true);
    ASSERT_TRUE(classic.write);
    EXPECT_EQ(4u, classic.keys.size());
    const Wanted classicB = wantedRemap(facts("mamearcade", "samsho2"), NeoLayout::kClassic, Choice::kAuto, true);
    EXPECT_NE(w.text, classicB.text);   // D2's two settings choose different files
    EXPECT_FALSE(wantedRemap(facts("mamearcade", "samsho2"), NeoLayout::kMini, Choice::kAuto, false).write);
    EXPECT_FALSE(wantedRemap(facts("mamearcade", "sf2"), NeoLayout::kMini, Choice::kAuto, true).write);
    // MAME 2003-Plus: Street Fighter II on the 6-Button device, the Neo Geo by keys.
    w = wantedRemap(facts("mame2003_plus", "sf2"), NeoLayout::kMini, Choice::kAuto, false);
    EXPECT_NE(std::string::npos, w.text.find("input_libretro_device_p1 = \"769\""));
    EXPECT_EQ((Settings{{"input_libretro_device_p1", "769"}}), w.values);
    GameFacts six;   // six buttons named punches and kicks, and no profile in MAME's table
    six.found = six.punchKick = true;
    six.core = "mame2003_plus";
    six.buttons = 6;
    EXPECT_EQ((Settings{{"input_libretro_device_p1", "769"}}), wantedRemap(six, NeoLayout::kMini, Choice::kAuto, false).values);
    w = wantedRemap(facts("mame2003_plus", "kof98"), NeoLayout::kMini, Choice::kAuto, false);
    EXPECT_EQ(4u, w.keys.size());
    EXPECT_EQ(4u, w.values.size());
    for (const auto& k : w.keys) EXPECT_NE(std::string::npos, w.text.find(k + " = \"" + w.values.at(k) + "\"\n")) << k;
    EXPECT_FALSE(wantedRemap(facts("mame2003_plus", "kof98"), NeoLayout::kClassic, Choice::kAuto, false).write);
    w = wantedRemap(facts("mame2003_plus", "kof98"), NeoLayout::kMini, Choice::kFightPad, false);
    EXPECT_NE(std::string::npos, w.text.find("\"257\""));
    EXPECT_FALSE(wantedRemap(facts("mame2003_plus", "arkanoid"), NeoLayout::kMini, Choice::kAuto, false).write);
}

// Mortal Kombat under MAME 2003-Plus: its device 1 (B A Y X L R) already puts MAME 2003-Plus's buttons
// (Low Punch, Low Kick, High Punch, High Kick, Block, Block 2: midtunit.c) where MAME's Mortal Kombat
// profile does, so nothing is written: Low Punch stays on B, High Punch on Y, Block on L.
TEST(ArcadeRemap, MortalKombatUnderMame2003PlusIsLeftAsItIs) {
    const GameFacts g = facts("mame2003_plus", "mk2");
    ASSERT_TRUE(g.found);
    EXPECT_EQ("mk", g.mameProfile);
    ASSERT_GE(g.coreIds.size(), 6u);   // device 1's ids: b a y x l r, then l2 r2 l3 r3
    EXPECT_EQ("b", g.coreIds[0]);   // button 1, Low Punch
    EXPECT_EQ("y", g.coreIds[2]);   // button 3, High Punch
    EXPECT_EQ("l", g.coreIds[4]);   // button 5, Block
    EXPECT_FALSE(wantedRemap(g, NeoLayout::kMini, Choice::kAuto, false).write);   // not even the 6-Button device
    EXPECT_FALSE(wantedRemap(g, NeoLayout::kClassic, Choice::kAuto, false).write);
    EXPECT_NE(std::string::npos, wantedRemap(g, NeoLayout::kMini, Choice::kFightPad, false).text.find("\"257\""));
    Folder f;
    EXPECT_EQ(Ran::kNothing, beforeLaunch(f.launch("mame2003_plus", "/storage/emulated/0/ROMs/arcade/mk2.zip")));
    EXPECT_FALSE(exists(f.remaps("MAME 2003-Plus") + "/mk2.rmp"));
}

TEST(ArcadeRemap, Plan) {
    Wanted w;
    w.write = true;
    w.text = "x";
    Existing ex;
    EXPECT_EQ(Act::kWrite, planRemap(ex, w));
    ex.game = true;   // the player's game file
    EXPECT_EQ(Act::kNone, planRemap(ex, w));
    ex.gameOwned = true;
    ex.gameText = "x";
    EXPECT_EQ(Act::kNone, planRemap(ex, w));   // already the one wanted
    ex.gameText = "old";
    EXPECT_EQ(Act::kWrite, planRemap(ex, w));
    ex.folder = true;   // the player's folder remap appeared
    EXPECT_EQ(Act::kDelete, planRemap(ex, w));
    ex = Existing();
    ex.core = true;
    EXPECT_EQ(Act::kNone, planRemap(ex, w));
    ex = Existing();
    ex.game = ex.gameOwned = true;
    EXPECT_EQ(Act::kDelete, planRemap(ex, Wanted()));
    ex.gameText = "RetroArch's save of x";   // the same settings as x, saved again by RetroArch
    ex.gameAsWanted = true;
    EXPECT_EQ(Act::kNone, planRemap(ex, w));
}

// What RetroArch's save on exit adds, and the value it has when the player changed nothing.
TEST(ArcadeRemap, RetroArchSaveValues) {
    std::string v;
    EXPECT_TRUE(raSaveValue("input_libretro_device_p3", {}, &v));
    EXPECT_EQ("1", v);
    EXPECT_TRUE(raSaveValue("input_remap_port_p3", {}, &v));
    EXPECT_EQ("2", v);
    EXPECT_TRUE(raSaveValue("input_player16_analog_dpad_mode", {}, &v));
    EXPECT_EQ("0", v);
    EXPECT_TRUE(raSaveValue("input_turbo_period", {}, &v));
    EXPECT_EQ("6", v);
    EXPECT_TRUE(raSaveValue("input_player1_analog_dpad_mode", {{"input_player1_analog_dpad_mode", "1"}}, &v));
    EXPECT_EQ("1", v);   // the setting in force
    for (const char* k : {"input_player1_btn_b", "input_player1_key_b", "input_player1_stk_l_x+", "input_remap_port_p0",
                          "input_remap_port_p17", "input_libretro_device_p01", "input_playerX_analog_dpad_mode", "foo"})
        EXPECT_FALSE(raSaveValue(k, {}, &v)) << k;
    const Settings values = {{"input_libretro_device_p1", "517"}};
    EXPECT_TRUE(setsOnly(values, "# Thimsy's\ninput_libretro_device_p1 = \"517\"\n", {}));
    EXPECT_TRUE(setsOnly(values, raResave({{"input_libretro_device_p1", "517"}}), {}));
    EXPECT_FALSE(setsOnly(values, raResave({{"input_libretro_device_p1", "1"}}), {}));
    EXPECT_FALSE(setsOnly(values, raResave({{"input_libretro_device_p1", "517"}, {"input_player1_btn_b", "8"}}), {}));
    EXPECT_FALSE(setsOnly(values, raResave({{"input_libretro_device_p1", "517"}, {"input_player1_key_b", "98"}}), {}));
    EXPECT_FALSE(setsOnly(values, raResave({{"input_libretro_device_p1", "517"}}, 5, {{"input_turbo_enable", "false"}}), {}));
    EXPECT_TRUE(setsOnly(values, raResave({{"input_libretro_device_p1", "517"}}, 5, {{"input_turbo_enable", "false"}}),
                         {{"input_turbo_enable", "false"}}));
    EXPECT_FALSE(setsOnly({}, "", {}));
}

// RetroArch saves Thimsy's file again whenever the game closes (remap_save_on_exit is on by default):
// the comment goes and every port's device, d-pad mode and remap port and the turbo settings come in.
// Still Thimsy's: kept as it is while it is what is wanted, removed or replaced when the setting
// changes, taken by a reset.
TEST(ArcadeRemap, StillThimsysAfterRetroArchSavesItAgain) {
    Folder f;
    const std::string game = f.remaps("FinalBurn Neo") + "/kof98.rmp";
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    nanoowned::FileRecord r;
    ASSERT_TRUE(nanoowned::fileRecord(f.t / "owned.json", remapRecordKey(game), &r));
    EXPECT_EQ((std::map<std::string, std::string>{{"input_libretro_device_p1", "517"}}), r.values);
    const std::string resaved = raResave({{"input_libretro_device_p1", "517"}});
    put(game, resaved);
    std::string why;
    EXPECT_EQ(Ran::kKept, beforeLaunch(f.launch("fbneo", kKof), &why)) << why;
    EXPECT_EQ(resaved, slurp(game));   // not written again
    Launch l = f.launch("fbneo", kKof);
    l.neo = NeoLayout::kClassic;   // nothing wanted now: Thimsy's file goes
    EXPECT_EQ(Ran::kDeleted, beforeLaunch(l, &why)) << why;
    EXPECT_FALSE(exists(game));

    // Button keys, re-saved; then the Neo Geo layout setting changes to one that wants other keys.
    const std::string m2 = f.remaps("MAME 2003-Plus") + "/kof98.rmp";
    const std::string kofArc = "/storage/emulated/0/ROMs/arcade/kof98.zip";
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("mame2003_plus", kofArc)));
    const Wanted w = wantedRemap(facts("mame2003_plus", "kof98"), NeoLayout::kMini, Choice::kAuto, false);
    put(m2, raResave(w.values));
    EXPECT_EQ(Ran::kKept, beforeLaunch(f.launch("mame2003_plus", kofArc), &why)) << why;
    l = f.launch("mame2003_plus", kofArc);
    l.choice = Choice::kFightPad;
    EXPECT_EQ(Ran::kWrote, beforeLaunch(l, &why)) << why;
    EXPECT_NE(std::string::npos, slurp(m2).find("\"257\""));
    put(m2, raResave({{"input_libretro_device_p1", "257"}}));
    EXPECT_EQ(1, removeOwned(f.t / "owned.json", f.t / "config/remaps"));   // the reset takes the re-saved file too
    EXPECT_FALSE(exists(m2));
}

// The re-save carries the settings in force: retroarch.cfg's and the overrides' values are still
// Thimsy's file; a change the player made in the game (saved on exit) makes it theirs.
TEST(ArcadeRemap, RetroArchSaveWithTheSettingsInForce) {
    Folder f;
    put(f.t / "retroarch.cfg", slurp(f.t / "retroarch.cfg") + "input_player1_analog_dpad_mode = \"1\"\n");
    put(f.cfgDir() + "/FinalBurn Neo/FinalBurn Neo.cfg", "input_turbo_period = \"4\"\n");
    const std::string game = f.remaps("FinalBurn Neo") + "/kof98.rmp";
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    put(game, raResave({{"input_libretro_device_p1", "517"}, {"input_player1_analog_dpad_mode", "1"}}, 5,
                       {{"input_turbo_period", "4"}}));
    std::string why;
    EXPECT_EQ(Ran::kKept, beforeLaunch(f.launch("fbneo", kKof), &why)) << why;
    // The player turned the left stick's d-pad off for this game (Quick Menu > Controls), saved on exit.
    const std::string theirs = raResave({{"input_libretro_device_p1", "517"}, {"input_player1_analog_dpad_mode", "0"}}, 5,
                                        {{"input_turbo_period", "4"}});
    put(game, theirs);
    Launch l = f.launch("fbneo", kKof);
    l.neo = NeoLayout::kClassic;
    EXPECT_EQ(Ran::kNothing, beforeLaunch(l, &why)) << why;
    EXPECT_EQ(theirs, slurp(game));
    EXPECT_EQ(0, removeOwned(f.t / "owned.json", f.t / "config/remaps"));
    EXPECT_TRUE(exists(game));
}

// The sidecar cannot take the record (here it is a folder): the file just written goes again, so no
// file of Thimsy's is left that it could never change or remove.
TEST(ArcadeRemap, UnrecordedWriteIsTakenBack) {
    Folder f;
    mkdir((f.t / "owned.json").c_str(), 0755);
    std::string why;
    EXPECT_EQ(Ran::kFailed, beforeLaunch(f.launch("fbneo", kKof), &why)) << why;
    EXPECT_FALSE(exists(f.remaps("FinalBurn Neo") + "/kof98.rmp"));
}

// The runner: written once, kept, never over the player's game file.
TEST(ArcadeRemap, WritesOnceAndKeeps) {
    Folder f;
    const std::string game = f.remaps("FinalBurn Neo") + "/kof98.rmp";
    std::string why;
    EXPECT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof), &why)) << why;
    const std::string text = slurp(game);
    EXPECT_NE(std::string::npos, text.find("input_libretro_device_p1 = \"517\""));
    nanoowned::FileRecord r;
    ASSERT_TRUE(nanoowned::fileRecord(f.t / "owned.json", remapRecordKey(game), &r));
    EXPECT_EQ(kOwner, r.owner);
    EXPECT_EQ(nanoowned::sha256Hex(text), r.sha256);
    EXPECT_EQ(Ran::kKept, beforeLaunch(f.launch("fbneo", kKof), &why)) << why;
    // Another core, a game the table lacks, no ROM: nothing.
    EXPECT_EQ(Ran::kNotArcade, beforeLaunch(f.launch("snes9x", kKof)));
    EXPECT_EQ(Ran::kNotArcade, beforeLaunch(f.launch("fbneo", "")));
    EXPECT_EQ(Ran::kNothing, beforeLaunch(f.launch("fbneo", "/storage/emulated/0/ROMs/neogeo/homebrew.zip")));
}

TEST(ArcadeRemap, NeverOverThePlayersFiles) {
    for (const char* level : {"kof98", "neogeo", "FinalBurn Neo"}) {
        Folder f;
        const std::string user = f.remaps("FinalBurn Neo") + "/" + level + ".rmp";
        put(user, "input_libretro_device_p1 = \"5\"\n");
        std::string why;
        EXPECT_EQ(Ran::kNothing, beforeLaunch(f.launch("fbneo", kKof), &why)) << level;
        EXPECT_EQ("input_libretro_device_p1 = \"5\"\n", slurp(user)) << level;
        EXPECT_FALSE(exists(f.remaps("FinalBurn Neo") + "/kof98.rmp") && std::string(level) != "kof98") << level;
        EXPECT_TRUE(nanoowned::fileRecords(f.t / "owned.json").empty()) << level;
    }
}

// The player saves a folder or core remap after Thimsy's game file: the game file goes (it would hide
// theirs), and only while it is still Thimsy's text.
TEST(ArcadeRemap, OwnedGameFileGoesWhenThePlayersAppears) {
    for (const char* level : {"neogeo", "FinalBurn Neo"}) {
        Folder f;
        const std::string game = f.remaps("FinalBurn Neo") + "/kof98.rmp";
        ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
        put(f.remaps("FinalBurn Neo") + "/" + level + ".rmp", "input_libretro_device_p1 = \"261\"\n");
        std::string why;
        EXPECT_EQ(Ran::kDeleted, beforeLaunch(f.launch("fbneo", kKof), &why)) << level;
        EXPECT_FALSE(exists(game)) << level;
        nanoowned::FileRecord r;
        EXPECT_FALSE(nanoowned::fileRecord(f.t / "owned.json", remapRecordKey(game), &r));
        EXPECT_TRUE(exists(f.remaps("FinalBurn Neo") + "/" + level + ".rmp"));
    }
}

// The player saved over Thimsy's file in RetroArch: the content no longer matches its record, so it is
// theirs, kept as it is whatever the settings say.
TEST(ArcadeRemap, HashMismatchLeavesTheFile) {
    Folder f;
    const std::string game = f.remaps("FinalBurn Neo") + "/kof98.rmp";
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    put(game, "input_libretro_device_p1 = \"517\"\ninput_player1_btn_b = \"8\"\n");
    Launch l = f.launch("fbneo", kKof);
    l.neo = NeoLayout::kClassic;   // Thimsy would delete its own file now
    EXPECT_EQ(Ran::kNothing, beforeLaunch(l));
    EXPECT_EQ("input_libretro_device_p1 = \"517\"\ninput_player1_btn_b = \"8\"\n", slurp(game));
    EXPECT_EQ(0, removeOwned(f.t / "owned.json", f.t / "config/remaps"));   // nor does a reset touch it
    EXPECT_TRUE(exists(game));
}

// D2 Classic or mini choose different files; the setting changing takes Thimsy's file with it.
TEST(ArcadeRemap, NeoGeoLayoutSetting) {
    Folder f;
    put(f.cfgDir() + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n");
    const std::string sam = f.remaps("MAME") + "/samsho2.rmp";
    const std::string samRom = "/storage/emulated/0/ROMs/arcade/samsho2.zip";
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("mamearcade", samRom)));
    const std::string mini = slurp(sam);
    Launch l = f.launch("mamearcade", samRom);
    l.neo = NeoLayout::kClassic;
    ASSERT_EQ(Ran::kWrote, beforeLaunch(l));
    EXPECT_NE(mini, slurp(sam));
    // FinalBurn Neo: mini writes, Classic removes it.
    const std::string kof = f.remaps("FinalBurn Neo") + "/kof98.rmp";
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    l = f.launch("fbneo", kKof);
    l.neo = NeoLayout::kClassic;
    EXPECT_EQ(Ran::kDeleted, beforeLaunch(l));
    EXPECT_FALSE(exists(kof));
    // A per-game samsho2.opt turning MAME's profiles off: the player chose the numbered layout.
    put(f.cfgDir() + "/MAME/samsho2.opt", "mame_buttons_profiles = \"disabled\"\n");
    EXPECT_EQ(Ran::kDeleted, beforeLaunch(f.launch("mamearcade", samRom)));
    EXPECT_FALSE(exists(sam));
}

TEST(ArcadeRemap, NothingWhileRetroArchRunsOrRemapsAreOff) {
    Folder f;
    Launch l = f.launch("fbneo", kKof);
    l.retroarchRunning = true;
    EXPECT_EQ(Ran::kRetroArchRuns, beforeLaunch(l));
    EXPECT_FALSE(exists(f.remaps("FinalBurn Neo")));
    put(f.t / "retroarch.cfg", "auto_remaps_enable = \"false\"\nrgui_config_directory = \"" + f.cfgDir() + "\"\n");
    EXPECT_EQ(Ran::kRemapsOff, beforeLaunch(f.launch("fbneo", kKof)));
    EXPECT_FALSE(exists(f.remaps("FinalBurn Neo")));
}

// bmapsize56: a retroarch.cfg past 1 MB is still read (to Nano's settings limit, as the Button Map
// reads it): remaps off there stay off, not taken for no file (RetroArch's default, remaps on).
TEST(ArcadeRemap, LargeRetroArchConfigIsRead) {
    Folder f;
    std::string cfg = "auto_remaps_enable = \"false\"\nrgui_config_directory = \"" + f.cfgDir() + "\"\n";
    while (cfg.size() <= (1u << 20) + 4096) cfg += "# " + std::string(8000, 'x') + "\n";
    put(f.t / "retroarch.cfg", cfg);
    EXPECT_EQ(Ran::kRemapsOff, beforeLaunch(f.launch("fbneo", kKof)));
    EXPECT_FALSE(exists(f.remaps("FinalBurn Neo")));
}

// Game Options > Arcade Layout: Core default takes Thimsy's file away, Fight pad writes the fight
// pad's device; the choice is stored per set.
TEST(ArcadeRemap, ArcadeLayoutChoice) {
    Folder f;
    const std::string store = f.t / "layouts.json";
    EXPECT_EQ(Choice::kAuto, choiceFor(store, "kof98"));
    ASSERT_TRUE(setChoice(store, "kof98", Choice::kCoreDefault));
    ASSERT_TRUE(setChoice(store, "sf2", Choice::kFightPad));
    EXPECT_EQ(Choice::kCoreDefault, choiceFor(store, "kof98"));
    EXPECT_EQ(Choice::kFightPad, choiceFor(store, "sf2"));
    ASSERT_TRUE(setChoice(store, "kof98", Choice::kAuto));
    EXPECT_EQ(Choice::kAuto, choiceFor(store, "kof98"));
    EXPECT_EQ(std::string::npos, slurp(store).find("kof98"));
    EXPECT_EQ(Choice::kCoreDefault, nextChoice(Choice::kAuto));
    EXPECT_EQ(Choice::kAuto, nextChoice(Choice::kFightPad));
    // libretro MAME has no device types: Fight pad is Auto there, so its menu cycles Auto and Core
    // default only, and shows a stored Fight pad as Auto.
    EXPECT_EQ(Choice::kCoreDefault, nextChoice(Choice::kAuto, "mamearcade"));
    EXPECT_EQ(Choice::kAuto, nextChoice(Choice::kCoreDefault, "mamearcade"));
    EXPECT_EQ(Choice::kCoreDefault, nextChoice(Choice::kFightPad, "mamearcade"));
    EXPECT_EQ(Choice::kAuto, shownChoice(Choice::kFightPad, "mamearcade"));
    EXPECT_EQ(Choice::kFightPad, nextChoice(Choice::kCoreDefault, "fbneo"));
    EXPECT_EQ(Choice::kFightPad, nextChoice(Choice::kCoreDefault, "mame2003_plus"));
    EXPECT_EQ(Choice::kFightPad, shownChoice(Choice::kFightPad, "fbneo"));
    EXPECT_STREQ("Fight pad", choiceLabel(Choice::kFightPad));
    EXPECT_EQ(Choice::kFightPad, choiceFrom(choiceId(Choice::kFightPad)));

    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    Launch l = f.launch("fbneo", kKof);
    l.choice = Choice::kCoreDefault;
    EXPECT_EQ(Ran::kDeleted, beforeLaunch(l));
    l = f.launch("mame2003_plus", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    l.choice = Choice::kFightPad;
    ASSERT_EQ(Ran::kWrote, beforeLaunch(l));
    EXPECT_NE(std::string::npos, slurp(f.remaps("MAME 2003-Plus") + "/sf2.rmp").find("\"257\""));
}

// A reset takes every file Thimsy still owns, and nothing else.
TEST(ArcadeRemap, ResetRemovesOnlyOwnedFiles) {
    Folder f;
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("mame2003_plus", "/storage/emulated/0/ROMs/arcade/sf2.zip")));
    const std::string user = f.remaps("FinalBurn Neo") + "/sf2.rmp";
    put(user, "input_libretro_device_p1 = \"517\"\n");
    EXPECT_EQ(2, removeOwned(f.t / "owned.json", f.t / "config/remaps"));
    EXPECT_FALSE(exists(f.remaps("FinalBurn Neo") + "/kof98.rmp"));
    EXPECT_FALSE(exists(f.remaps("MAME 2003-Plus") + "/sf2.rmp"));
    EXPECT_TRUE(exists(user));
    EXPECT_TRUE(nanoowned::fileRecords(f.t / "owned.json").empty());
}

// Move Emulator Files takes RetroArch's settings to the card: input_remapping_directory names the
// card's folder and the .rmp files move with it. The record is keyed by the library and name
// (remapRecordKey), so the file is still Thimsy's there; a record from before, under the full path,
// is still read, and the next write keys it anew.
TEST(ArcadeRemap, RecordFollowsTheRemapFolder) {
    Folder f;
    const std::string game = f.remaps("FinalBurn Neo") + "/kof98.rmp";
    EXPECT_EQ("retroarch-remaps/FinalBurn Neo/kof98.rmp", remapRecordKey(game));
    EXPECT_EQ("retroarch-remaps/FinalBurn Neo/kof98.rmp",
              remapRecordKey("/storage/1234-ABCD/emulator_config/retroarch/config/remaps/FinalBurn Neo/kof98.rmp"));
    EXPECT_EQ("/kof98.rmp", remapRecordKey("/kof98.rmp"));
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    const std::string resaved = raResave({{"input_libretro_device_p1", "517"}});
    put(game, resaved);   // RetroArch saved it again on exit
    // The move: the folder to the card, the setting with it.
    const std::string card = f.t / "card/remaps";
    mkdir((f.t / "card").c_str(), 0755);
    ASSERT_EQ(0, rename((f.t / "config/remaps").c_str(), card.c_str()));
    put(f.t / "retroarch.cfg", "auto_remaps_enable = \"true\"\nrgui_config_directory = \"" + f.cfgDir() +
                                   "\"\ninput_remapping_directory = \"" + card + "\"\n");
    const std::string moved = card + "/FinalBurn Neo/kof98.rmp";
    std::string why;
    EXPECT_EQ(Ran::kKept, beforeLaunch(f.launch("fbneo", kKof), &why)) << why;
    EXPECT_TRUE(ownsRemap(f.t / "owned.json", moved, resaved, Settings()));
    Launch l = f.launch("fbneo", kKof);
    l.neo = NeoLayout::kClassic;   // nothing wanted now: Thimsy's file goes, on the card
    EXPECT_EQ(Ran::kDeleted, beforeLaunch(l, &why)) << why;
    EXPECT_FALSE(exists(moved));
    // A reset finds a record in the folder named now.
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    EXPECT_EQ(0, removeOwned(f.t / "owned.json", std::string()));   // no folder named: kept
    EXPECT_TRUE(exists(moved));
    EXPECT_EQ(1u, nanoowned::fileRecords(f.t / "owned.json").size());
    EXPECT_EQ(1, removeOwned(f.t / "owned.json", card));
    EXPECT_FALSE(exists(moved));
    EXPECT_TRUE(nanoowned::fileRecords(f.t / "owned.json").empty());

    // A record written under the full path (before this key): still Thimsy's file, and the next write
    // keeps one record, under the key.
    Folder g;
    const std::string old = g.remaps("FinalBurn Neo") + "/kof98.rmp";
    const Wanted w = wantedRemap(facts("fbneo", "kof98"), NeoLayout::kMini, Choice::kAuto, false);
    put(old, w.text + "input_player1_btn_b = \"0\"\n");   // not what is wanted now: rewritten
    nanoowned::FileRecord r;
    r.file = old;
    r.owner = kOwner;
    r.keys = {"input_libretro_device_p1", "input_player1_btn_b"};
    r.values = {{"input_libretro_device_p1", "517"}, {"input_player1_btn_b", "0"}};
    r.sha256 = nanoowned::sha256Hex(slurp(old));
    ASSERT_TRUE(nanoowned::recordFile(g.t / "owned.json", r));
    EXPECT_TRUE(ownsRemap(g.t / "owned.json", old, slurp(old), Settings()));
    EXPECT_EQ(Ran::kWrote, beforeLaunch(g.launch("fbneo", kKof), &why)) << why;
    const std::vector<nanoowned::FileRecord> recs = nanoowned::fileRecords(g.t / "owned.json");
    ASSERT_EQ(1u, recs.size());
    EXPECT_EQ(remapRecordKey(old), recs[0].file);
}

// An Auto device type (FinalBurn Neo's 517, MAME 2003-Plus's 769) gives way to one the player set in
// retroarch.cfg or a core, folder or game override (RetroArch applies the game remap after them);
// Thimsy's own file goes. Button keys and Fight pad are written as before.
TEST(ArcadeRemap, PlayersDeviceTypeWins) {
    const std::string sf2 = "/storage/emulated/0/ROMs/arcade/sf2.zip";
    for (const char* where : {"retroarch.cfg", "MAME 2003-Plus.cfg", "arcade.cfg", "sf2.cfg"}) {
        Folder f;
        const std::string game = f.remaps("MAME 2003-Plus") + "/sf2.rmp";
        ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("mame2003_plus", sf2))) << where;
        EXPECT_NE(std::string::npos, slurp(game).find("\"769\"")) << where;
        const std::string line = "input_libretro_device_p1 = \"257\"\n";
        if (std::string(where) == "retroarch.cfg") put(f.t / "retroarch.cfg", slurp(f.t / "retroarch.cfg") + line);
        else put(f.cfgDir() + "/MAME 2003-Plus/" + where, line);
        std::string why;
        EXPECT_EQ(Ran::kDeleted, beforeLaunch(f.launch("mame2003_plus", sf2), &why)) << where;
        EXPECT_NE(std::string::npos, why.find("the player's device type 257")) << why;
        EXPECT_FALSE(exists(game)) << where;
        EXPECT_EQ(Ran::kNothing, beforeLaunch(f.launch("mame2003_plus", sf2), &why)) << where;
        EXPECT_NE(std::string::npos, why.find("the player's device type 257")) << why;
        EXPECT_FALSE(exists(game)) << where;
        // Fight pad is the player's choice in Nano: written over it.
        Launch l = f.launch("mame2003_plus", sf2);
        l.choice = Choice::kFightPad;
        EXPECT_EQ(Ran::kWrote, beforeLaunch(l, &why)) << why;
    }
    // A device type of 1 (RetroArch's own RetroPad, what retroarch.cfg holds by default) is none.
    Folder f;
    put(f.t / "retroarch.cfg", slurp(f.t / "retroarch.cfg") + "input_libretro_device_p1 = \"1\"\n");
    EXPECT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", kKof)));
    // A device type the core does not have (5, from another core's settings): RetroArch gives it the
    // RetroPad, which the button keys are made for.
    Folder g;
    put(g.t / "retroarch.cfg", slurp(g.t / "retroarch.cfg") + "input_libretro_device_p1 = \"5\"\n");
    EXPECT_EQ(Ran::kWrote, beforeLaunch(g.launch("mame2003_plus", "/storage/emulated/0/ROMs/arcade/kof98.zip")));
}

// From the in-game overlay over a RetroArch game the writer runs once that game is closed
// (NanoMenuOverlay.cpp overlayLaunchCommand): while it still runs nothing is written, after it the
// file is.
TEST(ArcadeRemap, WrittenOnceRetroArchHasClosed) {
    Folder f;
    Launch l = f.launch("fbneo", kKof);
    l.retroarchRunning = true;
    std::string why;
    EXPECT_EQ(Ran::kRetroArchRuns, beforeLaunch(l, &why));
    EXPECT_EQ("RetroArch is running", why);
    l.retroarchRunning = false;
    EXPECT_EQ(Ran::kWrote, beforeLaunch(l, &why));
    EXPECT_EQ(0u, why.find("wrote ")) << why;
}

// With global_core_options MAME's profiles option is in RetroArch's one file: beside retroarch.cfg, or
// where core_options_path says; never in the config folder.
TEST(ArcadeRemap, GlobalCoreOptionsFile) {
    const std::string samRom = "/storage/emulated/0/ROMs/arcade/samsho2.zip";
    const std::string on = "mame_buttons_profiles = \"enabled\"\n";
    const struct { const char* file; const char* path; Ran want; } kCases[] = {
        {"retroarch-core-options.cfg", "", Ran::kWrote},
        {"config/retroarch-core-options.cfg", "", Ran::kNothing},
        {"all.cfg", "all.cfg", Ran::kWrote}};
    for (const auto& c : kCases) {
        Folder f;
        std::string cfg = slurp(f.t / "retroarch.cfg") + "global_core_options = \"true\"\n";
        if (*c.path) cfg += "core_options_path = \"" + (f.t / c.path) + "\"\n";
        put(f.t / "retroarch.cfg", cfg);
        put(f.t / c.file, on);
        EXPECT_EQ(c.want, beforeLaunch(f.launch("mamearcade", samRom))) << c.file;
    }
}

// A game in a folder of its own name (kof98/kof98.zip): its game remap and its folder's are one file, so
// Thimsy's own is not the player's folder remap. It stays at every launch, and a file the player saved
// there stays theirs.
TEST(ArcadeRemap, GameInAFolderOfItsOwnName) {
    const std::string rom = "/storage/emulated/0/ROMs/neogeo/kof98/kof98.zip";
    Folder f;
    const std::string game = f.remaps("FinalBurn Neo") + "/kof98.rmp";
    std::string why;
    EXPECT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", rom), &why)) << why;
    const std::string resaved = raResave({{"input_libretro_device_p1", "517"}});
    put(game, resaved);   // RetroArch closed
    for (int start = 2; start <= 4; start++) {
        EXPECT_EQ(Ran::kKept, beforeLaunch(f.launch("fbneo", rom), &why)) << start << ": " << why;
        EXPECT_EQ(resaved, slurp(game)) << start;
    }
    // A card takes KOF98 and kof98 for one name: one file under both (here a second link to it).
    ASSERT_EQ(0, link(game.c_str(), (f.remaps("FinalBurn Neo") + "/KOF98.rmp").c_str()));
    EXPECT_EQ(Ran::kKept, beforeLaunch(f.launch("fbneo", "/storage/1234-ABCD/ROMs/KOF98/kof98.zip"), &why)) << why;
    // The player's own.
    const std::string theirs = "input_libretro_device_p1 = \"261\"\n";
    put(game, theirs);
    EXPECT_EQ(Ran::kNothing, beforeLaunch(f.launch("fbneo", rom), &why)) << why;
    EXPECT_EQ(theirs, slurp(game));
}

// Another game in that folder (a clone beside its parent): Thimsy's file for the game the folder is named
// after is not the player's folder remap either. Once the player changed it, it is.
TEST(ArcadeRemap, ThimsysFileOfTheFoldersGameIsNotThePlayers) {
    Folder f;
    const std::string dir = "/storage/emulated/0/ROMs/kof98/";
    const std::string parent = f.remaps("FinalBurn Neo") + "/kof98.rmp", other = f.remaps("FinalBurn Neo") + "/mslug.rmp";
    std::string why;
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", dir + "kof98.zip"), &why)) << why;
    EXPECT_EQ(Ran::kWrote, beforeLaunch(f.launch("fbneo", dir + "mslug.zip"), &why)) << why;
    EXPECT_EQ(Ran::kKept, beforeLaunch(f.launch("fbneo", dir + "mslug.zip"), &why)) << why;
    const std::string theirs = "input_libretro_device_p1 = \"261\"\n";
    put(parent, theirs);
    EXPECT_EQ(Ran::kDeleted, beforeLaunch(f.launch("fbneo", dir + "mslug.zip"), &why)) << why;
    EXPECT_FALSE(exists(other));
    EXPECT_EQ(theirs, slurp(parent));
}

// The same on a card, which finds sf2.rmp for a folder SF2 too (here a second link to it): Fight pad for the
// clone is written. A file of another spelling that is not the same file is the player's.
TEST(ArcadeRemap, ThimsysFileOfTheFoldersGameInAnotherLetterCase) {
    Folder f;
    const std::string dir = "/storage/1234-ABCD/ROMs/SF2/", rmp = f.remaps("MAME 2003-Plus");
    std::string why;
    ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("mame2003_plus", dir + "sf2.zip"), &why)) << why;
    ASSERT_EQ(0, link((rmp + "/sf2.rmp").c_str(), (rmp + "/SF2.rmp").c_str()));
    Launch clone = f.launch("mame2003_plus", dir + "sf2ua.zip");
    clone.choice = Choice::kFightPad;
    EXPECT_EQ(Ran::kWrote, beforeLaunch(clone, &why)) << why;
    EXPECT_NE(std::string::npos, slurp(rmp + "/sf2ua.rmp").find("input_libretro_device_p1 = \"257\""));
    // Linux's own file systems tell the two names apart.
    unlink((rmp + "/SF2.rmp").c_str());
    const std::string theirs = slurp(rmp + "/sf2.rmp");
    put(rmp + "/SF2.rmp", theirs);
    EXPECT_EQ(Ran::kDeleted, beforeLaunch(clone, &why)) << why;
    EXPECT_EQ(theirs, slurp(rmp + "/SF2.rmp"));
    EXPECT_TRUE(exists(rmp + "/sf2.rmp"));
}

// A game that is to have no file of Thimsy's would get the one of the game its folder is named after, as
// RetroArch's folder remap: that file goes, and comes back at its own game's next start. The player's stays.
TEST(ArcadeRemap, TheFoldersGamesFileIsNotUsedForAnother) {
    const std::string dir = "/storage/emulated/0/ROMs/sf2/";
    enum Why { kCoreDefault, kTheirDevice, kTheirCoreRemap };
    for (const Why c : {kCoreDefault, kTheirDevice, kTheirCoreRemap}) {
        Folder f;
        const std::string rmp = f.remaps("MAME 2003-Plus");
        const Launch parent = f.launch("mame2003_plus", dir + "sf2.zip");
        Launch clone = f.launch("mame2003_plus", dir + "sf2ua.zip");
        std::string why;
        ASSERT_EQ(Ran::kWrote, beforeLaunch(parent, &why)) << c << ": " << why;
        ASSERT_EQ(Ran::kWrote, beforeLaunch(clone, &why)) << c << ": " << why;
        if (c == kCoreDefault) clone.choice = Choice::kCoreDefault;
        if (c == kTheirDevice) put(f.cfgDir() + "/MAME 2003-Plus/sf2ua.cfg", "input_libretro_device_p1 = \"513\"\n");
        if (c == kTheirCoreRemap) put(rmp + "/MAME 2003-Plus.rmp", "input_libretro_device_p1 = \"513\"\n");
        EXPECT_EQ(Ran::kDeleted, beforeLaunch(clone, &why)) << c << ": " << why;
        EXPECT_FALSE(exists(rmp + "/sf2ua.rmp")) << c;
        EXPECT_FALSE(exists(rmp + "/sf2.rmp")) << c;
        EXPECT_EQ(Ran::kNothing, beforeLaunch(clone, &why)) << c << ": " << why;
        EXPECT_EQ(c == kTheirCoreRemap, exists(rmp + "/MAME 2003-Plus.rmp")) << c;
        if (c == kTheirCoreRemap) continue;
        // The folder's game has its layout again; the other one, with no file of its own now, takes it away.
        EXPECT_EQ(Ran::kWrote, beforeLaunch(parent, &why)) << c << ": " << why;
        EXPECT_EQ(Ran::kDeleted, beforeLaunch(clone, &why)) << c << ": " << why;
        EXPECT_FALSE(exists(rmp + "/sf2.rmp")) << c;
        // Changed by the player, it is theirs.
        const std::string theirs = "input_libretro_device_p1 = \"257\"\n";
        put(rmp + "/sf2.rmp", theirs);
        EXPECT_EQ(Ran::kNothing, beforeLaunch(clone, &why)) << c << ": " << why;
        EXPECT_EQ(theirs, slurp(rmp + "/sf2.rmp")) << c;
    }
}

// Button keys are made for the plain RetroPad. With a device type of the player's that has the game's
// buttons elsewhere they would mix them up: Thimsy's file goes. Where that type leaves them (Modern for a
// Neo Geo PCB set) they are right.
TEST(ArcadeRemap, PlayersDeviceTypeAndButtonKeys) {
    const std::string kof = "/storage/emulated/0/ROMs/arcade/kof98.zip";
    for (const char* type : {"257", "513", "769"}) {
        Folder f;
        const std::string game = f.remaps("MAME 2003-Plus") + "/kof98.rmp";
        ASSERT_EQ(Ran::kWrote, beforeLaunch(f.launch("mame2003_plus", kof))) << type;
        put(f.cfgDir() + "/MAME 2003-Plus/MAME 2003-Plus.cfg", std::string("input_libretro_device_p1 = \"") + type + "\"\n");
        std::string why;
        EXPECT_EQ(Ran::kDeleted, beforeLaunch(f.launch("mame2003_plus", kof), &why)) << why;
        EXPECT_NE(std::string::npos, why.find(std::string("the player's device type ") + type)) << why;
        EXPECT_FALSE(exists(game)) << type;
    }
    const struct { const char* type; Ran want; } kPcb[] = {{"517", Ran::kWrote}, {"261", Ran::kNothing}};
    for (const auto& c : kPcb) {
        Folder f;
        put(f.cfgDir() + "/FinalBurn Neo/FinalBurn Neo.cfg", std::string("input_libretro_device_p1 = \"") + c.type + "\"\n");
        EXPECT_EQ(c.want, beforeLaunch(f.launch("fbneo", "/storage/emulated/0/ROMs/neogeo/ms5pcb.zip"))) << c.type;
    }
}

// retroarch.cfg edited by hand, read as RetroArch reads it: a remark after a value, no quotes, blanks
// before the key, 0 for false, and the first of two lines with one key.
TEST(ArcadeRemap, HandEditedRetroArchConfig) {
    const struct { const char* lines; Ran want; } kCases[] = {
        {"auto_remaps_enable = \"false\"   # mine\n", Ran::kRemapsOff},
        {"  auto_remaps_enable=false\r\n", Ran::kRemapsOff},
        {"auto_remaps_enable = \"0\"\n", Ran::kRemapsOff},
        {"auto_remaps_enable = \"false\"\nauto_remaps_enable = \"true\"\n", Ran::kRemapsOff},
        {"auto_remaps_enable = \"true\"\nauto_remaps_enable = \"false\"\n", Ran::kWrote},
        {"# auto_remaps_enable = \"false\"\n", Ran::kWrote}};
    for (const auto& c : kCases) {
        Folder f;
        put(f.t / "retroarch.cfg", std::string(c.lines) + "rgui_config_directory = \"" + f.cfgDir() + "\"\n");
        EXPECT_EQ(c.want, beforeLaunch(f.launch("fbneo", kKof))) << c.lines;
    }
}

// A remap file with a line neither Thimsy nor RetroArch writes is the player's, also where RetroArch would
// take the same settings from it.
TEST(ArcadeRemap, AHandEditedRemapIsThePlayers) {
    const Settings values = {{"input_libretro_device_p1", "517"}};
    const std::string ours = "input_libretro_device_p1 = \"517\"\n";
    EXPECT_TRUE(setsOnly(values, ours, {}));
    EXPECT_FALSE(setsOnly(values, "input_libretro_device_p1 = \"261\"\n" + ours, {}));
    EXPECT_FALSE(setsOnly(values, ours + "input_libretro_device_p1 = \"261\"\n", {}));
    EXPECT_FALSE(setsOnly(values, "input_libretro_device_p1 = \"517\" # Modern, I like it\n", {}));
    EXPECT_FALSE(setsOnly(values, ours + "#include \"mine.rmp\"\n", {}));
}

// A settings file that is there but cannot be read (here a link, which no reader of Nano's follows) may
// turn remaps off or set the player's device type: nothing is written on a guess.
TEST(ArcadeRemap, UnreadSettingsWriteNothing) {
    for (const char* file : {"retroarch.cfg", "config/FinalBurn Neo/FinalBurn Neo.cfg"}) {
        Folder f;
        mkdir((f.t / "config/FinalBurn Neo").c_str(), 0755);
        put(f.t / "real.cfg", std::string(file) == "retroarch.cfg" ? slurp(f.t / "retroarch.cfg") : std::string());
        unlink((f.t / file).c_str());
        ASSERT_EQ(0, symlink((f.t / "real.cfg").c_str(), (f.t / file).c_str())) << file;
        std::string why;
        EXPECT_EQ(Ran::kFailed, beforeLaunch(f.launch("fbneo", kKof), &why)) << file;
        EXPECT_NE(std::string::npos, why.find("could not read ")) << why;
        EXPECT_FALSE(exists(f.remaps("FinalBurn Neo"))) << file;
    }
}

// Folders RetroArch's config leaves at "default", or no config yet (RetroArch never ran): the platform's
// config folder and the remaps folder in it. Neo Geo Layout as the setting stores it.
TEST(ArcadeRemap, DefaultFolders) {
    for (const bool there : {true, false}) {
        Folder f;
        if (there)
            put(f.t / "retroarch.cfg", "rgui_config_directory = \"default\"\ninput_remapping_directory = \"default\"\n");
        else
            unlink((f.t / "retroarch.cfg").c_str());
        Launch l = f.launch("fbneo", kKof);
        l.raConfig.clear();
        l.defaultCfg = f.t / "retroarch.cfg";
        l.neo = neoLayoutFrom("mini");
        std::string why;
        EXPECT_EQ(Ran::kWrote, beforeLaunch(l, &why)) << there << ": " << why;
        EXPECT_TRUE(exists(f.remaps("FinalBurn Neo") + "/kof98.rmp")) << there;
        l.neo = neoLayoutFrom("classic");
        EXPECT_EQ(Ran::kDeleted, beforeLaunch(l, &why)) << there << ": " << why;
    }
}
