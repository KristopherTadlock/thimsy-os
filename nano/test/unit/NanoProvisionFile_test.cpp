// NanoProvisionFile: an emulator's settings file written by a provision rule (the hotkey profiles'
// rules, NanoHotkeys.cpp; Linux's per-launch rotation settings, W40-D2e): the ini format, the set
// rule with its starting file, the lock every provisioning run takes, and what is left alone; the
// "once" rules (owner54-6) with each of provisionFile's answers for them, and bmapsize56's size limit.

#include <gtest/gtest.h>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "NanoOwnedFiles.h"
#include "NanoProvisionFile.h"
#include "nano_test_fs.h"

using namespace android;
namespace prov = android::nanoprovision;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

void spit(const std::string& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary);
    f << text;
}

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

}  // namespace

TEST(ProvisionFile, SetRuleChangesOnlyItsKeysInItsSection) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "scummvm.ini";
    spit(ini, "[scummvm]\nrotation_mode=0\ngfx_mode=opengl\n\n[monkey1]\nrotation_mode=180\n");
    EXPECT_TRUE(prov::provisionFile(ini, prov::iniSetRule("scummvm", {{"rotation_mode", "270"}})));
    EXPECT_EQ("[scummvm]\nrotation_mode = 270\ngfx_mode=opengl\n\n[monkey1]\nrotation_mode=180\n", slurp(ini));
    // The same value again writes nothing (the file keeps its inode).
    struct stat before, after;
    ASSERT_EQ(0, stat(ini.c_str(), &before));
    // Nothing to write is still the rule holding: true.
    EXPECT_TRUE(prov::provisionFile(ini, prov::iniSetRule("scummvm", {{"rotation_mode", "270"}})));
    ASSERT_EQ(0, stat(ini.c_str(), &after));
    EXPECT_EQ(before.st_ino, after.st_ino);
}

TEST(ProvisionFile, SetRuleAddsAMissingSectionAndMakesAMissingFile) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "a.ini";
    spit(ini, "[Graphics]\nX = 1\n");
    prov::provisionFile(ini, prov::iniSetRule("Other", {{"K", "v"}}));
    EXPECT_EQ("[Graphics]\nX = 1\n[Other]\nK = v\n", slurp(ini));
    const std::string fresh = dir / "b.ini";
    EXPECT_TRUE(prov::provisionFile(fresh, prov::iniSetRule("scummvm", {{"rotation_mode", "90"}})));
    EXPECT_EQ("[scummvm]\nrotation_mode = 90\n", slurp(fresh));
    // A missing folder is the emulator's to make: nothing is written, and the caller is told so.
    EXPECT_FALSE(prov::provisionFile(dir / "none/c.ini", prov::iniSetRule("s", {{"k", "v"}})));
    EXPECT_FALSE(exists(dir / "none"));
    // A missing file with no starting file in the rule is the emulator's to make too.
    njson::Value bare = prov::iniSetRule("s", {{"k", "v"}});
    bare.set("template") = njson::Value::makeString("");
    EXPECT_FALSE(prov::provisionFile(dir / "d.ini", bare));
    EXPECT_FALSE(exists(dir / "d.ini"));
}

TEST(ProvisionFile, LeavesALinkAlone) {
    nanotest::TempDir dir("provision");
    spit(dir / "real.ini", "[s]\nk = 0\n");
    ASSERT_EQ(0, symlink((dir / "real.ini").c_str(), (dir / "link.ini").c_str()));
    EXPECT_FALSE(prov::provisionFile(dir / "link.ini", prov::iniSetRule("s", {{"k", "1"}})));
    EXPECT_EQ("[s]\nk = 0\n", slurp(dir / "real.ini"));
}

// Review fix for #20: a run that wrote nothing is not a success. The lock was taken, so `locked`
// tells the two failures apart; a rule that fails does not stop the next one.
TEST(ProvisionFile, LockedSaysWhenARuleWasNotApplied) {
    nanotest::TempDir dir("provision");
    const std::string lock = dir / "provision.lock";
    spit(dir / "real.ini", "[s]\nk = 0\n");
    ASSERT_EQ(0, symlink((dir / "real.ini").c_str(), (dir / "link.ini").c_str()));
    bool locked = false;
    EXPECT_FALSE(prov::provisionFileLocked(lock, dir / "link.ini", {prov::iniSetRule("s", {{"k", "1"}})}, &locked));
    EXPECT_TRUE(locked);
    EXPECT_EQ("[s]\nk = 0\n", slurp(dir / "real.ini"));
    // One rule of two fails (an unknown format): false, and the other is still applied.
    njson::Value unknown = prov::iniSetRule("a", {{"k", "1"}});
    unknown.set("format") = njson::Value::makeString("toml");
    locked = false;
    EXPECT_FALSE(prov::provisionFileLocked(lock, dir / "x.ini", {unknown, prov::iniSetRule("b", {{"k", "2"}})}, &locked));
    EXPECT_TRUE(locked);
    EXPECT_EQ("[a]\n[b]\nk = 2\n", slurp(dir / "x.ini"));
    // The lock cannot be taken: false, and locked says nothing was tried.
    locked = true;
    EXPECT_FALSE(prov::provisionFileLocked(dir / "none/lock", dir / "y.ini", {prov::iniSetRule("a", {{"k", "1"}})},
                                           &locked));
    EXPECT_FALSE(locked);
}

TEST(ProvisionFile, LockedRunsEachRuleUnderTheLock) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "x.ini";
    const std::string lock = dir / "provision.lock";
    ASSERT_TRUE(prov::provisionFileLocked(lock, ini, {prov::iniSetRule("a", {{"k", "1"}}),
                                                      prov::iniSetRule("b", {{"k", "2"}})}));
    EXPECT_EQ("[a]\nk = 1\n[b]\nk = 2\n", slurp(ini));
    // The lock is released afterwards.
    const int fd = open(lock.c_str(), O_RDWR | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    EXPECT_EQ(0, flock(fd, LOCK_EX | LOCK_NB));
    close(fd);
    // No lock file can be made: nothing written.
    EXPECT_FALSE(prov::provisionFileLocked(dir / "none/lock", dir / "y.ini", {prov::iniSetRule("a", {{"k", "1"}})}));
    EXPECT_FALSE(exists(dir / "y.ini"));
}

// ---- "once" rules (owner54-6, nano-144 8a0ad128; CU-SYNC56-3): ported onto RuleState with provisionFile's bool.

namespace {

njson::Value rule(const std::string& json) {
    njson::Value v;
    EXPECT_TRUE(njson::parse(json, &v)) << json;
    return v;
}

prov::RuleState withSidecar(const std::string& sidecar) {
    prov::RuleState st;
    st.sidecar = sidecar;
    return st;
}

// The keys recorded as set once for `file` (empty when there is no record).
std::vector<std::string> onceKeys(const std::string& sidecar, const std::string& file) {
    nanoowned::FileRecord r;
    if (!nanoowned::fileRecord(sidecar, file + "#once", &r) || r.owner != "settings-once") return {};
    return r.keys;
}

// A folder where writeLines puts its temporary file: the write fails, as an I/O error would.
void blockWrites(const std::string& file) { ASSERT_EQ(0, mkdir((file + ".nanohotkeys").c_str(), 0700)); }
void unblockWrites(const std::string& file) { ASSERT_EQ(0, rmdir((file + ".nanohotkeys").c_str())); }

// Linux's YabaSanshiro 2 rule (#119): an ini with no section, "=" with no spaces, made from a template.
const char kYabaRule[] =
    R"({"format": "ini", "assign": "=", "mode": "once", "always": true,
        "template": "# Thimsy: sharp bilinear once (owner54-6)\n",
        "values": {"filter": "7", "custom_shader": "/usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp"}})";

}  // namespace

// The first game is sharp: no ini yet, so the template is made with the once keys; the frontend's own
// writeFileIfAbsent then leaves it. The user's later filter stays, run after run.
TEST(ProvisionFileOnce, IniWithNoSectionFromItsTemplateThenTheUsersPickStays) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "yabasanshiro2.ini";
    const std::string sc = dir / "owned.json";
    EXPECT_TRUE(prov::provisionFile(ini, rule(kYabaRule), withSidecar(sc)));
    EXPECT_EQ("# Thimsy: sharp bilinear once (owner54-6)\nfilter=7\n"
              "custom_shader=/usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp\n",
              slurp(ini));
    EXPECT_EQ((std::vector<std::string>{"custom_shader", "filter"}), onceKeys(sc, ini));
    spit(ini, "filter=0\ncustom_shader=\nfullscreen=1\n");
    EXPECT_TRUE(prov::provisionFile(ini, rule(kYabaRule), withSidecar(sc)));
    EXPECT_TRUE(prov::provisionFile(ini, rule(kYabaRule), withSidecar(sc)));
    EXPECT_EQ("filter=0\ncustom_shader=\nfullscreen=1\n", slurp(ini));
}

// An ini the frontend made first (every default, filter 0): set once, the other lines kept.
TEST(ProvisionFileOnce, IniThereAlreadyIsSetOnceWhateverItHolds) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "yabasanshiro2.ini";
    const std::string sc = dir / "owned.json";
    spit(ini, "fullscreen=1\nfilter=0\n\n[Pad]\nup=1\n");
    EXPECT_TRUE(prov::provisionFile(ini, rule(kYabaRule), withSidecar(sc)));
    EXPECT_EQ("fullscreen=1\nfilter=7\n"
              "custom_shader=/usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp\n\n"
              "[Pad]\nup=1\n",
              slurp(ini));
}

// No sidecar to record in: nothing is set, by design, and that is not a failure (true).
TEST(ProvisionFileOnce, NoSidecarSetsNothing) {
    nanotest::TempDir dir("provision");
    const std::string cfg = dir / "retroarch.cfg";
    spit(cfg, "video_shader_enable = \"false\"\n");
    const njson::Value r = rule(R"({"format": "retroarch_cfg", "mode": "once", "values": {"video_shader_enable": "true"}})");
    EXPECT_TRUE(prov::provisionFile(cfg, r, prov::RuleState()));
    EXPECT_EQ("video_shader_enable = \"false\"\n", slurp(cfg));
    const njson::Value f = rule(R"({"onceFile": true, "template": "#reference \"x.glslp\"\n"})");
    EXPECT_TRUE(prov::provisionFile(dir / "global.glslp", f, prov::RuleState()));
    EXPECT_FALSE(exists(dir / "global.glslp"));
}

// Settled (every key recorded): true at once, nothing written, even with its "requires" file gone (a
// settled rule does not read it).
TEST(ProvisionFileOnce, SettledRuleIsDoneWithoutItsRequirement) {
    nanotest::TempDir dir("provision");
    const std::string cfg = dir / "retroarch.cfg";
    const std::string sc = dir / "owned.json";
    spit(dir / "preset.glslp", "shaders = 1\nshader0 = shaders/sharp-bilinear-simple.glsl\n");
    spit(cfg, "video_shader_enable = \"false\"\n");
    njson::Value r = rule(R"({"format": "retroarch_cfg", "mode": "once", "values": {"video_shader_enable": "true"}})");
    njson::Value req = njson::Value::makeObject();
    req.set("file") = njson::Value::makeString(dir / "preset.glslp");
    req.set("contains") = njson::Value::makeString("shader0");
    r.set("requires") = req;
    EXPECT_TRUE(prov::provisionFile(cfg, r, withSidecar(sc)));
    EXPECT_EQ("video_shader_enable = \"true\"\n", slurp(cfg));
    spit(cfg, "video_shader_enable = \"false\"\n");
    unlink((dir / "preset.glslp").c_str());
    EXPECT_TRUE(prov::provisionFile(cfg, r, withSidecar(sc)));
    EXPECT_EQ("video_shader_enable = \"false\"\n", slurp(cfg));
    // Not settled and the requirement not met: true (a later run applies it), nothing set or recorded.
    const std::string other = dir / "other.cfg";
    spit(other, "video_shader_enable = \"false\"\n");
    EXPECT_TRUE(prov::provisionFile(other, r, withSidecar(sc)));
    EXPECT_EQ("video_shader_enable = \"false\"\n", slurp(other));
    EXPECT_TRUE(onceKeys(sc, other).empty());
}

// "onceFile": made once and recorded as "@file"; deleted by the user, it stays gone; one the user had
// already is kept and recorded too.
TEST(ProvisionFileOnce, OnceFileMadeOnceAndAUsersDeleteStays) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json";
    const njson::Value f = rule(
        R"({"onceFile": true, "mkdir": true,
            "template": "#reference \"/usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp\"\n"})");
    const std::string glslp = dir / "config/global.glslp";
    EXPECT_TRUE(prov::provisionFile(glslp, f, withSidecar(sc)));
    EXPECT_EQ("#reference \"/usr/share/retroarch/shaders/shaders_glsl/thimsy/sharp-bilinear-simple.glslp\"\n",
              slurp(glslp));
    EXPECT_EQ((std::vector<std::string>{"@file"}), onceKeys(sc, glslp));
    unlink(glslp.c_str());
    EXPECT_TRUE(prov::provisionFile(glslp, f, withSidecar(sc)));
    EXPECT_FALSE(exists(glslp));
    const std::string mine = dir / "config/mine.glslp";
    spit(mine, "#reference \"crt.glslp\"\n");
    EXPECT_TRUE(prov::provisionFile(mine, f, withSidecar(sc)));
    EXPECT_EQ("#reference \"crt.glslp\"\n", slurp(mine));
    EXPECT_EQ((std::vector<std::string>{"@file"}), onceKeys(sc, mine));
}

// The record cannot be written (a folder where the sidecar should be): nothing is written, and the caller
// is told (false), so the setting is never forced later over a pick the record would have kept.
TEST(ProvisionFileOnce, NoRecordNoWrite) {
    nanotest::TempDir dir("provision");
    const std::string bad = dir / "owned-dir";
    ASSERT_EQ(0, mkdir(bad.c_str(), 0700));
    const std::string ini = dir / "ppsspp.ini";
    spit(ini, "[Graphics]\nExternalDisplay = 1\n");
    const njson::Value r = rule(
        R"({"section": "PostShaderList", "mode": "once", "values": {"PostShader1": "UpscaleSharpBilinear"}})");
    EXPECT_FALSE(prov::provisionFile(ini, r, withSidecar(bad)));
    EXPECT_EQ("[Graphics]\nExternalDisplay = 1\n", slurp(ini));
    const njson::Value f = rule(R"({"onceFile": true, "template": "#reference \"x.glslp\"\n"})");
    EXPECT_FALSE(prov::provisionFile(dir / "global.glslp", f, withSidecar(bad)));
    EXPECT_FALSE(exists(dir / "global.glslp"));
}

// A write that fails after its record puts the record back (false): the next run sets it.
TEST(ProvisionFileOnce, FailedWriteRestoresTheRecord) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json";
    const std::string ini = dir / "ppsspp.ini";
    spit(ini, "[Graphics]\nExternalDisplay = 1\n");
    const njson::Value r = rule(
        R"({"section": "PostShaderList", "mode": "once", "values": {"PostShader1": "UpscaleSharpBilinear"}})");
    blockWrites(ini);
    EXPECT_FALSE(prov::provisionFile(ini, r, withSidecar(sc)));
    EXPECT_EQ("[Graphics]\nExternalDisplay = 1\n", slurp(ini));
    EXPECT_TRUE(onceKeys(sc, ini).empty());
    unblockWrites(ini);
    EXPECT_TRUE(prov::provisionFile(ini, r, withSidecar(sc)));
    EXPECT_EQ("[Graphics]\nExternalDisplay = 1\n[PostShaderList]\nPostShader1 = UpscaleSharpBilinear\n", slurp(ini));
    // The template of an "onceFile" rule that cannot be written: not made, the record back as it was.
    const std::string glslp = dir / "global.glslp";
    const njson::Value f = rule(R"({"onceFile": true, "template": "#reference \"x.glslp\"\n"})");
    blockWrites(glslp);
    EXPECT_FALSE(prov::provisionFile(glslp, f, withSidecar(sc)));
    EXPECT_FALSE(exists(glslp));
    EXPECT_TRUE(onceKeys(sc, glslp).empty());
    unblockWrites(glslp);
    EXPECT_TRUE(prov::provisionFile(glslp, f, withSidecar(sc)));
    EXPECT_EQ("#reference \"x.glslp\"\n", slurp(glslp));
}

// "json_keys": a JSON object's top-level string keys, only as "once" (Joey64's video file on Android).
TEST(ProvisionFileOnce, JsonKeysOnceOnly) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json";
    const std::string json = dir / "all.json";
    spit(json, "{\"aspect\": \"stretch\"}\n");
    const njson::Value r = rule(R"({"format": "json_keys", "mode": "once", "values": {"shader": "sharp"}})");
    EXPECT_TRUE(prov::provisionFile(json, r, withSidecar(sc)));
    njson::Value v;
    ASSERT_TRUE(njson::parse(slurp(json), &v));
    EXPECT_EQ("sharp", v.getString("shader"));
    EXPECT_EQ("stretch", v.getString("aspect"));
    spit(json, "{\"shader\": \"none\"}\n");
    EXPECT_TRUE(prov::provisionFile(json, r, withSidecar(sc)));
    EXPECT_EQ("{\"shader\": \"none\"}\n", slurp(json));
    // Any other mode, or a file that is not a JSON object: nothing done (false).
    const njson::Value add = rule(R"({"format": "json_keys", "values": {"shader": "sharp"}})");
    spit(dir / "b.json", "{}\n");
    EXPECT_FALSE(prov::provisionFile(dir / "b.json", add, withSidecar(sc)));
    spit(dir / "c.json", "not json");
    EXPECT_FALSE(prov::provisionFile(dir / "c.json", r, withSidecar(sc)));
    EXPECT_EQ("not json", slurp(dir / "c.json"));
}

// A key a later version adds to the rule (Joey64's renderer on Linux) is set once on a card that already had the
// others, and the user's pick of either stays from then on.
TEST(ProvisionFileOnce, JsonKeyAddedToTheRuleLaterIsSetOnce) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json";
    const std::string json = dir / "all.json";
    spit(json, "{}\n");
    const njson::Value before = rule(R"({"format": "json_keys", "mode": "once", "values": {"shader": "sharp"}})");
    ASSERT_TRUE(prov::provisionFile(json, before, withSidecar(sc)));
    spit(json, "{\"shader\": \"none\"}\n");
    const njson::Value now = rule(
        R"({"format": "json_keys", "mode": "once", "values": {"shader": "sharp", "renderer": "gliden64"}})");
    EXPECT_TRUE(prov::provisionFile(json, now, withSidecar(sc)));
    njson::Value v;
    ASSERT_TRUE(njson::parse(slurp(json), &v));
    EXPECT_EQ("none", v.getString("shader"));
    EXPECT_EQ("gliden64", v.getString("renderer"));
    spit(json, "{\"shader\": \"none\", \"renderer\": \"parallel\"}\n");
    EXPECT_TRUE(prov::provisionFile(json, now, withSidecar(sc)));
    EXPECT_EQ("{\"shader\": \"none\", \"renderer\": \"parallel\"}\n", slurp(json));
}

// "xml_prefs" once (YabaSanshiro 2's preferences on Android): recorded by the escaped name.
TEST(ProvisionFileOnce, XmlPrefsOnceAndTheUsersPickStays) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json";
    const std::string xml = dir / "prefs.xml";
    spit(xml, "<map>\n    <string name=\"pref_filter\">0</string>\n</map>\n");
    const njson::Value r = rule(R"({"format": "xml_prefs", "mode": "once", "values": {"pref_filter": "7"}})");
    EXPECT_TRUE(prov::provisionFile(xml, r, withSidecar(sc)));
    EXPECT_EQ("<map>\n    <string name=\"pref_filter\">7</string>\n</map>\n", slurp(xml));
    spit(xml, "<map>\n    <string name=\"pref_filter\">2</string>\n</map>\n");
    EXPECT_TRUE(prov::provisionFile(xml, r, withSidecar(sc)));
    EXPECT_EQ("<map>\n    <string name=\"pref_filter\">2</string>\n</map>\n", slurp(xml));
}

// ---- player rules (padmerge56, player_slots_plan.md section 15; CU-SYNC57-2): "onceIfDefault" and the three
// player formats, with provisionFile's answers. The shipped rules run in tests/fixtures/nano_hotkeys.

namespace {

const char kD1[] = "13295b2d080291d8e751f037f844c0226cd17f35";
const char kD2[] = "63a73400230e9f5a500c46059b938258c80a3140";
const char kPad2[] =
    R"({"format": "ini_section", "mode": "onceIfDefault", "section": "GCPad2", "template": "[GCPad2]\n",
        "values": {"Device": "Android/2/Thimsy Player 2", "Buttons/A": "`Button A`"}})";

}  // namespace

// Missing, empty or one of the rule's defaults: set. The user's value: kept. Each recorded either way.
TEST(ProvisionFilePlayers, OnceIfDefaultKeepsTheUsersValue) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json", cfg = dir / "retroarch.cfg";
    spit(cfg, "a = \"\"\nb = \"5\"\nc = \"mine\"\n");
    const njson::Value r = rule(R"({"format": "retroarch_cfg", "mode": "onceIfDefault", "defaults": {"b": ["5"], "c": ["5"]},
        "values": {"a": "1", "b": "8", "c": "8", "d": "4"}})");
    EXPECT_TRUE(prov::provisionFile(cfg, r, withSidecar(sc)));
    EXPECT_EQ("a = \"1\"\nb = \"8\"\nc = \"mine\"\nd = \"4\"\n", slurp(cfg));
    EXPECT_EQ((std::vector<std::string>{"retroarch_cfg|a", "retroarch_cfg|b", "retroarch_cfg|c", "retroarch_cfg|d"}),
              onceKeys(sc, cfg));
    spit(cfg, "b = \"5\"\n");   // the user's own default later on stays
    EXPECT_TRUE(prov::provisionFile(cfg, r, withSidecar(sc)));
    EXPECT_EQ("b = \"5\"\n", slurp(cfg));
}

// "onlyDefaults" (PPSSPP's L and R, CU-ARCD-PAD-MENUS-3): the wrong default is corrected and nothing else. A key
// the user cleared stays cleared, and a missing key or section is left for PPSSPP, which reads a
// [ControlMapping] without a button as that button unbound.
TEST(ProvisionFilePlayers, OnlyDefaultsLeavesWhatIsMissingOrCleared) {
    nanotest::TempDir dir("provision");
    const njson::Value r = rule(R"({"format": "ini", "section": "ControlMapping", "mode": "onceIfDefault",
        "onlyDefaults": true, "defaults": {"L": ["1-45,10-194"], "R": ["1-51,10-195"]},
        "values": {"L": "1-45,10-193", "R": "1-51,10-192"}})");
    const struct { const char* name; const char* before; const char* after; size_t recorded; } cases[] = {
        {"both", "[ControlMapping]\nL = 1-45,10-194\nR = 1-51,10-195\n", "[ControlMapping]\nL = 1-45,10-193\nR = 1-51,10-192\n", 2},
        {"right", "[ControlMapping]\nL = 1-45,10-193\nR = 1-51,10-192\n", nullptr, 2},
        {"own", "[ControlMapping]\nL = 10-100\nR = 1-51,10-195\n", "[ControlMapping]\nL = 10-100\nR = 1-51,10-192\n", 2},
        {"cleared", "[ControlMapping]\nL = \nR = 1-51,10-192\n", nullptr, 2},
        {"missing", "[ControlMapping]\nUp = 1-19\nR = 1-51,10-192\n", nullptr, 1},
        {"nosection", "[Other]\nx = 1\n", nullptr, 0},
        {"empty", "", nullptr, 0},
    };
    for (const auto& c : cases) {
        const std::string sc = dir / (std::string(c.name) + ".json"), ini = dir / (std::string(c.name) + ".ini");
        spit(ini, c.before);
        EXPECT_TRUE(prov::provisionFile(ini, r, withSidecar(sc))) << c.name;
        EXPECT_EQ(c.after ? c.after : c.before, slurp(ini)) << c.name;
        EXPECT_EQ(c.recorded, onceKeys(sc, ini).size()) << c.name;
    }
    // Any other mode or format with it is a profile bug and is refused whole.
    const std::string file = R"({"file": "/storage/x.ini", "onlyDefaults": true, "values": {"L": "1"}, )";
    const std::string defaults = R"("defaults": {"L": ["2"]}, )";
    EXPECT_TRUE(prov::validRule(rule(file + defaults + R"("format": "ini", "mode": "onceIfDefault"})")));
    EXPECT_FALSE(prov::validRule(rule(file + R"("format": "ini", "mode": "set"})")));
    EXPECT_FALSE(prov::validRule(rule(file + defaults + R"("format": "retroarch_cfg", "mode": "onceIfDefault"})")));
}

// RetroArch ports an older Linux launcher reserved for one physical pad ("vid:pid name") go to the player's
// device; a name the user wrote, and one that only looks like ids, stay; without the token so does the pad.
TEST(ProvisionFilePlayers, APadByItsIdsIsAnOldDefault) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json", cfg = dir / "retroarch.cfg";
    const std::string old =
        "a = \"045e:028e Microsoft X-Box 360 pad\"\nb = \"2DC8:6006 8BitDo\"\nc = \"My pad\"\n"
        "d = \"045e:028e\"\ne = \"045g:028e Pad\"\nf = \"045e:028e Pad\"\n";
    spit(cfg, old);
    const njson::Value r = rule(R"({"format": "retroarch_cfg", "mode": "onceIfDefault",
        "defaults": {"a": ["", "<vid:pid name>"], "b": ["<vid:pid name>"], "c": ["<vid:pid name>"], "d": ["<vid:pid name>"],
                     "e": ["<vid:pid name>"], "f": [""]},
        "values": {"a": "Thimsy Gamepad", "b": "Thimsy Player 2", "c": "x", "d": "x", "e": "x", "f": "x"}})");
    EXPECT_TRUE(prov::provisionFile(cfg, r, withSidecar(sc)));
    EXPECT_EQ("a = \"Thimsy Gamepad\"\nb = \"Thimsy Player 2\"\nc = \"My pad\"\n"
              "d = \"045e:028e\"\ne = \"045g:028e Pad\"\nf = \"045e:028e Pad\"\n", slurp(cfg));
    spit(cfg, old);   // recorded: one chosen in RetroArch's own menu later stays
    EXPECT_TRUE(prov::provisionFile(cfg, r, withSidecar(sc)));
    EXPECT_EQ(old, slurp(cfg));
}

// A whole ini section: made with its file, not over a section the user bound, and each section on its own.
TEST(ProvisionFilePlayers, IniSectionOnce) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json", ini = dir / "GCPadNew.ini", mine = dir / "mine.ini";
    EXPECT_TRUE(prov::provisionFile(ini, rule(kPad2), withSidecar(sc)));
    const std::string made = slurp(ini);
    EXPECT_NE(std::string::npos, made.find("Device = Android/2/Thimsy Player 2\n")) << made;
    EXPECT_EQ((std::vector<std::string>{"ini_section|GCPad2|@section"}), onceKeys(sc, ini));
    spit(mine, "[GCPad2]\nDevice = Android/0/Mine\nButtons/A = `Button B`\n");
    EXPECT_TRUE(prov::provisionFile(mine, rule(kPad2), withSidecar(sc)));
    EXPECT_EQ("[GCPad2]\nDevice = Android/0/Mine\nButtons/A = `Button B`\n", slurp(mine));
}

// A section that cannot be written: false, no record, and no file left with an empty player section.
TEST(ProvisionFilePlayers, IniSectionThatFailsLeavesNothing) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json", ini = dir / "GCPadNew.ini";
    blockWrites(ini);
    EXPECT_FALSE(prov::provisionFile(ini, rule(kPad2), withSidecar(sc)));
    EXPECT_FALSE(exists(ini));
    EXPECT_TRUE(onceKeys(sc, ini).empty());
    unblockWrites(ini);
    EXPECT_TRUE(prov::provisionFile(ini, rule(kPad2), withSidecar(sc)));
    EXPECT_TRUE(exists(ini));
}

// Joey64's players: a free one is bound, the user's own pad stays; a missing file is not made.
TEST(ProvisionFilePlayers, JsonPlayers) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json", json = dir / "all.json";
    const njson::Value r = rule(std::string(R"({"format": "json_players", "mode": "onceIfDefault", "players": [)") +
        R"({"descriptor": ")" + kD1 + R"(", "name": "Thimsy Player 1"}, {"descriptor": ")" + kD2 +
        R"(", "name": "Thimsy Player 2"}]})");
    EXPECT_FALSE(prov::provisionFile(json, r, withSidecar(sc)));
    EXPECT_FALSE(exists(json));
    spit(json, R"({"players": [{"device": {"kind": "builtin"}}, {"device": {"kind": "pad", "descriptor": "mine"}}]})");
    EXPECT_TRUE(prov::provisionFile(json, r, withSidecar(sc)));
    njson::Value v;
    ASSERT_TRUE(njson::parse(slurp(json), &v));
    ASSERT_EQ(2u, v.find("players")->arr.size());
    EXPECT_EQ(kD1, v.find("players")->arr[0].find("device")->getString("descriptor"));
    EXPECT_EQ("mine", v.find("players")->arr[1].find("device")->getString("descriptor"));
}

// hakuX's slots: "auto" is bound, "off" stays.
TEST(ProvisionFilePlayers, JsonSlots) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json", json = dir / "controllers.json";
    spit(json, R"({"slots": [{"mode": "auto"}, {"mode": "off"}]})");
    const njson::Value r = rule(R"({"format": "json_slots", "mode": "onceIfDefault", "slots": [
        {"mode": "device", "key": "u:1", "name": "Thimsy Player 1"}, {"mode": "device", "key": "u:2", "name": "Thimsy Player 2"}]})");
    EXPECT_TRUE(prov::provisionFile(json, r, withSidecar(sc)));
    njson::Value v;
    ASSERT_TRUE(njson::parse(slurp(json), &v));
    EXPECT_EQ("u:1", v.find("slots")->arr[0].getString("key"));
    EXPECT_EQ("off", v.find("slots")->arr[1].getString("mode"));
}

// RetroArch's menu combo (CU-ARCD-RA-MENU), Linux's rule: L1 + R1 + Start + Select (3) once, over RetroArch's
// own values, and over a 7 only when Nano moved it there. It binds no player: Controller Enable off or on.
TEST(ProvisionFile, RetroArchsMenuComboOnce) {
    const std::string kKey = "input_menu_toggle_gamepad_combo";
    const njson::Value r = rule(R"({"format": "retroarch_cfg", "mode": "onceIfDefault", "always": true,
        "defaults": {")" + kKey + R"(": ["0", "2", ")" + prov::kRaMovedDefault + R"("]}, "values": {")" + kKey + R"(": "3"}})");
    const struct {
        const char* before;
        bool moved;
        const char* after;
    } kCases[] = {{"0", false, "3"}, {"2", false, "3"}, {"2", true, "3"}, {"", false, "3"}, {"7", true, "3"},
                  {"7", false, "7"}, {"4", false, "4"}, {"4", true, "4"}, {"3", false, "3"}, {"3", true, "3"}};
    for (const auto& c : kCases) {
        for (bool enable : {true, false}) {
            nanotest::TempDir dir("provision");
            const std::string sc = dir / "owned.json", cfg = dir / "retroarch.cfg";
            spit(cfg, "a = \"1\"\n" + kKey + " = \"" + c.before + "\"\nz = \"2\"\n");
            prov::RuleState st = withSidecar(sc);
            st.raComboMoved = c.moved;
            st.controllerEnable = enable;
            EXPECT_TRUE(prov::provisionFile(cfg, r, st));
            EXPECT_EQ("a = \"1\"\n" + kKey + " = \"" + c.after + "\"\nz = \"2\"\n", slurp(cfg)) << c.before << c.moved;
            EXPECT_EQ((std::vector<std::string>{"retroarch_cfg|" + kKey}), onceKeys(sc, cfg)) << c.before << c.moved;
            const std::string none = kKey + " = \"0\"\n";   // None, picked by the user afterwards
            spit(cfg, none);
            EXPECT_TRUE(prov::provisionFile(cfg, r, st));
            EXPECT_EQ(none, slurp(cfg)) << c.before << c.moved;
        }
    }
}

// Controller Enable off: a player rule does and records nothing (true), so it runs once it is on.
TEST(ProvisionFilePlayers, ControllerEnableOffWaits) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json", ini = dir / "GCPadNew.ini";
    prov::RuleState off = withSidecar(sc);
    off.controllerEnable = false;
    EXPECT_TRUE(prov::provisionFile(ini, rule(kPad2), off));
    EXPECT_FALSE(exists(ini));
    EXPECT_TRUE(onceKeys(sc, ini).empty());
    EXPECT_TRUE(prov::provisionFile(ini, rule(kPad2), withSidecar(sc)));
    EXPECT_TRUE(exists(ini));
}

// What the microSD sync's restore asks: whether a text has Thimsy's players, and a record without theirs.
TEST(ProvisionFilePlayers, NamesASlotAndItsRecords) {
    EXPECT_TRUE(prov::namesSlot("input_player2_reserved_device = \"Thimsy Player 2\""));
    EXPECT_TRUE(prov::namesSlot(std::string("1$") + kD1));
    EXPECT_FALSE(prov::namesSlot("1$userpad"));
    EXPECT_EQ((std::set<std::string>{"json_keys|ask", "pref_filter"}),
              prov::withoutPlayerKeys({"json_keys|ask", "pref_filter", "xml_prefs|playerMap", "json_players|player1",
                                       "json_slots|slot1"}));
}

// bmapsize56: a settings file past 1 MB (a long recent list) is still provisioned, the rest kept; one past
// appdef::kMaxSettingsFile (16 MB) is left alone.
TEST(ProvisionFile, SettingsFilesUpToSixteenMegabytes) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "ppsspp.ini";
    std::string recent = "[Recent]\n";
    for (int i = 0; recent.size() <= (2u << 20); i++) recent += "FileName" + std::to_string(i) + " = " + std::string(4000, 'g') + "\n";
    spit(ini, recent);
    EXPECT_TRUE(prov::provisionFile(ini, prov::iniSetRule("Graphics", {{"ExternalDisplay", "1"}})));
    EXPECT_EQ(recent + "[Graphics]\nExternalDisplay = 1\n", slurp(ini));
    const std::string big = dir / "big.ini";
    spit(big, "");
    ASSERT_EQ(0, truncate(big.c_str(), prov::kMaxSettingsFile + 1));
    EXPECT_FALSE(prov::provisionFile(big, prov::iniSetRule("Graphics", {{"ExternalDisplay", "1"}})));
    struct stat st;
    ASSERT_EQ(0, stat(big.c_str(), &st));
    EXPECT_EQ(prov::kMaxSettingsFile + 1, st.st_size);
    EXPECT_EQ((off_t)16 << 20, prov::kMaxSettingsFile);
}

// ---- Android's preferences files as they can be found (PR 160).

// A text of several lines is one entry: all of it is replaced, and nothing of it left behind, which would make
// Android drop every setting in the file.
TEST(ProvisionFileXml, ATextOfSeveralLinesIsOneEntry) {
    nanotest::TempDir dir("provision");
    const std::string xml = dir / "prefs.xml";
    const std::string other = "    <string name=\"other\">a\nb</string>\n</map>\n";
    spit(xml, "<map>\n    <string name=\"k\">one\ntwo\nthree</string>\n" + other);
    const njson::Value set = rule(R"({"format": "xml_prefs", "mode": "set", "values": {"k": "new"}})");
    EXPECT_TRUE(prov::provisionFile(xml, set));
    EXPECT_EQ("<map>\n    <string name=\"k\">new</string>\n" + other, slurp(xml));
    // One that does not end: the file is left as it is.
    const std::string cut = "<map>\n    <string name=\"k\">one\ntwo\n";
    spit(xml, cut);
    EXPECT_FALSE(prov::provisionFile(xml, set));
    EXPECT_EQ(cut, slurp(xml));
}

// A file with no settings, as Android writes it.
TEST(ProvisionFileXml, AnEmptyMapTakesItsFirstSetting) {
    nanotest::TempDir dir("provision");
    const std::string xml = dir / "prefs.xml";
    const std::string head = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";
    spit(xml, head + "<map />\n");
    EXPECT_TRUE(prov::provisionFile(xml, rule(R"({"format": "xml_prefs", "type": "int", "values": {"s_1": "136"}})")));
    EXPECT_EQ(head + "<map>\n    <int name=\"s_1\" value=\"136\" />\n</map>\n", slurp(xml));
}

// The app was stopped while it saved (Android's "<file>.bak" is there): nothing written, made or recorded until
// Android has put that copy back.
TEST(ProvisionFileXml, WaitsWhileAndroidsBackupIsThere) {
    nanotest::TempDir dir("provision");
    const std::string sc = dir / "owned.json", xml = dir / "prefs.xml";
    const std::string text = "<map>\n    <string name=\"pref_filter\">0</string>\n</map>\n";
    const njson::Value r = rule(R"({"format": "xml_prefs", "mode": "once", "template": "<map>\n</map>\n",
        "values": {"pref_filter": "7"}})");
    spit(xml + ".bak", text);
    EXPECT_FALSE(prov::provisionFile(xml, r, withSidecar(sc)));
    EXPECT_FALSE(exists(xml));
    EXPECT_TRUE(onceKeys(sc, xml).empty());
    ASSERT_EQ(0, rename((xml + ".bak").c_str(), xml.c_str()));
    EXPECT_TRUE(prov::provisionFile(xml, r, withSidecar(sc)));
    EXPECT_EQ("<map>\n    <string name=\"pref_filter\">7</string>\n</map>\n", slurp(xml));
}

// A line of a damaged file that holds a NUL byte is kept whole when another key is written.
TEST(ProvisionFile, ALineWithANulByteIsKept) {
    nanotest::TempDir dir("provision");
    const std::string ini = dir / "a.ini";
    const std::string damaged = std::string("a = 1") + '\0' + "rest\n";
    spit(ini, "[s]\nk = 0\n" + damaged);
    EXPECT_TRUE(prov::provisionFile(ini, prov::iniSetRule("s", {{"k", "1"}})));
    EXPECT_EQ("[s]\nk = 1\n" + damaged, slurp(ini));
}

// The folders provisioning never makes, however the path is spelled (openTarget opens each of these).
TEST(ProvisionFile, AnAppsFolderIsAndroidsInEverySpelling) {
    for (const char* d : {"/data//user/0", "/data/./user/0", "/data/user/./0/", "//data/data", "/./"})
        EXPECT_TRUE(prov::isAppDataRoot(d)) << d;
    for (const char* d : {"/data//user/0/com.x", "/data/data/./com.x", "/data/user.x"})
        EXPECT_FALSE(prov::isAppDataRoot(d)) << d;
}

// A mistyped rule is refused: an entry type Android does not know would cost the app its whole file, and a
// "requires" with nothing to look for would wait for good.
TEST(ProvisionFile, AMistypedRuleIsRefused) {
    auto valid = [](const std::string& rest) {
        return prov::validRule(rule(R"({"file": "/data/data/x/shared_prefs/p.xml", "format": "xml_prefs", )" + rest +
                                    R"("values": {"k": "5"}})"));
    };
    for (const char* type : {"string", "int", "long", "boolean", "set"})
        EXPECT_TRUE(valid(std::string("\"type\": \"") + type + "\", ")) << type;
    EXPECT_TRUE(valid(""));
    EXPECT_FALSE(valid(R"("type": "integer", )"));
    EXPECT_TRUE(valid(R"("requires": {"file": "/a", "line": "x"}, )"));
    EXPECT_TRUE(valid(R"("requires": {"file": "/a", "contains": "x"}, )"));
    EXPECT_FALSE(valid(R"("requires": {"file": "/a"}, )"));
    EXPECT_FALSE(valid(R"("requires": {"line": "x"}, )"));
    // "while" (CU-DS-SIDE-DEFAULT): a file beside the rule's own, with numbers, for the stick clicks' rule.
    EXPECT_TRUE(valid(R"("stickClicks": true, "while": {"file": "a.xml", "values": {"n": 1, "m": 0}}, )"));
    EXPECT_FALSE(valid(R"("while": {"file": "a.xml", "values": {"n": 1}}, )"));
    EXPECT_FALSE(valid(R"("stickClicks": true, "while": {"file": "/a.xml", "values": {"n": 1}}, )"));
    EXPECT_FALSE(valid(R"("stickClicks": true, "while": {"file": "../a.xml", "values": {"n": 1}}, )"));
    EXPECT_FALSE(valid(R"("stickClicks": true, "while": {"values": {"n": 1}}, )"));
    EXPECT_FALSE(valid(R"("stickClicks": true, "while": {"file": "a.xml", "values": {}}, )"));
    EXPECT_FALSE(valid(R"("stickClicks": true, "while": {"file": "a.xml", "values": {"n": "1"}}, )"));
    EXPECT_FALSE(valid(R"("stickClicks": true, "while": "a.xml", )"));
}
