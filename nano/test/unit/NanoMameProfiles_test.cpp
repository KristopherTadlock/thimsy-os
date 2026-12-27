// D1 (arcade_controls_plan.md §6.3): libretro MAME's per-game button profiles turned on once in
// MAME/MAME.opt (NanoRaConfig migrateMameProfiles), recorded in the ownership sidecar
// (NanoOwnedFiles), so a player who turns them off afterwards keeps that.

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "NanoOwnedFiles.h"
#include "NanoRaConfig.h"
#include "nano_test_fs.h"

using namespace android;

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

// A RetroArch default config naming <root>/config, and the migration's settings for it.
nanora::MameMigration setup(const nanotest::TempDir& t) {
    put(t / "files/retroarch.cfg", "video_driver = \"vulkan\"\nrgui_config_directory = \"" + (t / "config") + "\"\n");
    nanora::MameMigration m;
    m.defaultCfg = t / "files/retroarch.cfg";
    m.sidecar = t / "owned.json";
    m.defaultDir = t / "defaultconfig";
    return m;
}

}  // namespace

TEST(MameProfiles, TextOnlyDisabledBecomesEnabled) {
    std::string t = "mame_alternate_renderer = \"disabled\"\nmame_buttons_profiles = \"disabled\"\nmame_mouse_enable = \"disabled\"\n";
    EXPECT_TRUE(nanora::mameProfilesOn(&t));
    EXPECT_EQ("mame_alternate_renderer = \"disabled\"\nmame_buttons_profiles = \"enabled\"\nmame_mouse_enable = \"disabled\"\n", t);
    EXPECT_FALSE(nanora::mameProfilesOn(&t));   // already on: unchanged
    std::string crlf = "a = \"1\"\r\nmame_buttons_profiles=disabled\r\nb = \"2\"";
    EXPECT_TRUE(nanora::mameProfilesOn(&crlf));
    EXPECT_EQ("a = \"1\"\r\nmame_buttons_profiles = \"enabled\"\r\nb = \"2\"", crlf);
    std::string other = "mame_buttons_profiles_x = \"disabled\"\n# mame_buttons_profiles\n";
    EXPECT_FALSE(nanora::mameProfilesOn(&other));
    std::string empty;
    EXPECT_FALSE(nanora::mameProfilesOn(&empty));
}

TEST(MameProfiles, OptFileFromTheConfigFolder) {
    EXPECT_EQ("/x/config/MAME/MAME.opt", nanora::mameOptFor("rgui_config_directory = \"/x/config/\"\n", "/d"));
    EXPECT_EQ("/d/MAME/MAME.opt", nanora::mameOptFor("rgui_config_directory = \"default\"\n", "/d"));
    EXPECT_EQ("/d/MAME/MAME.opt", nanora::mameOptFor("video_driver = \"gl\"\n", "/d"));
    // As root reaches it: shared storage at /data/media/0, a card at /mnt/media_rw.
    EXPECT_EQ("/data/media/0/RetroArch/config/MAME/MAME.opt",
              nanora::mameOptFor("rgui_config_directory = \"/storage/emulated/0/RetroArch/config\"\n", "/d"));
    EXPECT_EQ("/mnt/media_rw/1234-ABCD/RetroArch/config/MAME/MAME.opt",
              nanora::mameOptFor("rgui_config_directory = \"/storage/1234-ABCD/RetroArch/config\"\n", "/d"));
    // A platform's own mapping (W37-arcade): Linux leads RetroArch's "~/" to the game's HOME, and
    // leaves /storage paths as they are (no FUSE there).
    const auto home = [](const std::string& p) { return p.compare(0, 2, "~/") == 0 ? "/storage" + p.substr(1) : p; };
    EXPECT_EQ("/storage/.config/retroarch/config/MAME/MAME.opt",
              nanora::mameOptFor("rgui_config_directory = \"~/.config/retroarch/config\"\n", "/d", home));
    EXPECT_EQ("/storage/1234-ABCD/RetroArch/config/MAME/MAME.opt",
              nanora::mameOptFor("rgui_config_directory = \"/storage/1234-ABCD/RetroArch/config\"\n", "/d", home));
}

// W40-D2d: the options file a core reads: its own .opt under the config folder (the same folder rule
// as MAME's), or with global_core_options RetroArch's one global file, which sits beside the config
// file RetroArch was started with (or where core_options_path says), not in the config folder
// (review fix for #19).
TEST(CoreOptionsFile, FromTheConfigFolderAndItsGlobalSetting) {
    const auto home = [](const std::string& p) { return p.compare(0, 2, "~/") == 0 ? "/storage" + p.substr(1) : p; };
    const std::string cfg = "/storage/.config/retroarch/retroarch.cfg";
    EXPECT_EQ("/storage/.config/retroarch/config/Beetle PSX HW/Beetle PSX HW.opt",
              nanora::coreOptFor("rgui_config_directory = \"~/.config/retroarch/config\"\n", cfg, "/d", "Beetle PSX HW",
                                 home));
    EXPECT_EQ("/d/Beetle PSX HW/Beetle PSX HW.opt", nanora::coreOptFor("", cfg, "/d", "Beetle PSX HW", home));
    EXPECT_EQ("/d/Beetle PSX HW/Beetle PSX HW.opt",
              nanora::coreOptFor("global_core_options = \"false\"\n", cfg, "/d", "Beetle PSX HW", home));
    // Global: beside the config file, whatever the config folder is.
    EXPECT_EQ("/storage/.config/retroarch/retroarch-core-options.cfg",
              nanora::coreOptFor("global_core_options = \"true\"\n", cfg, "/d", "Beetle PSX HW", home));
    EXPECT_EQ("/storage/.config/retroarch/retroarch-core-options.cfg",
              nanora::coreOptFor("global_core_options = \"true\"\nrgui_config_directory = \"/elsewhere\"\n"
                                 "core_options_path = \"\"\n",
                                 cfg, "/d", "Beetle PSX HW", home));
    EXPECT_EQ("/run/thimsy/retroarch-core-options.cfg",
              nanora::coreOptFor("global_core_options = \"true\"\n", "/run/thimsy/launch.cfg", "/d", "Core", home));
    // core_options_path names the global file when set; a path that is not absolute is never written.
    EXPECT_EQ("/storage/opts/all.cfg",
              nanora::coreOptFor("global_core_options = \"true\"\ncore_options_path = \"~/opts/all.cfg\"\n", cfg, "/d",
                                 "Core", home));
    EXPECT_EQ("", nanora::coreOptFor("global_core_options = \"true\"\ncore_options_path = \"opts/all.cfg\"\n", cfg,
                                     "/d", "Core", home));
    EXPECT_EQ("", nanora::coreOptFor("global_core_options = \"true\"\n", "retroarch.cfg", "/d", "Core", home));
    // core_options_path is only read with global_core_options on.
    EXPECT_EQ("/d/Core/Core.opt",
              nanora::coreOptFor("core_options_path = \"/storage/opts/all.cfg\"\n", cfg, "/d", "Core", home));
    // A library name that is no file name is never written.
    for (const char* bad : {"", ".", "..", "a/b", "../x", "a\nb"})
        EXPECT_EQ("", nanora::coreOptFor("", cfg, "/d", bad, home)) << bad;
    // mameOptFor keeps its folder rule (it never followed global_core_options).
    EXPECT_EQ("/d/MAME/MAME.opt", nanora::mameOptFor("global_core_options = \"true\"\n", "/d", home));
}

TEST(CoreOptionsFile, OncePerFolderFromEachConfig) {
    nanotest::TempDir t("coreopts");
    put(t / "a/retroarch.cfg", "rgui_config_directory = \"" + (t / "cfgA") + "\"\n");
    put(t / "b/retroarch.cfg", "rgui_config_directory = \"" + (t / "cfgA") + "\"\n");
    const auto same = [](const std::string& p) { return p; };
    EXPECT_EQ((std::vector<std::string>{t / "cfgA/Core/Core.opt"}),
              nanora::coreOptFiles({t / "a/retroarch.cfg", t / "b/retroarch.cfg", ""}, t / "d", "Core", same));
    put(t / "b/retroarch.cfg", "rgui_config_directory = \"default\"\n");
    EXPECT_EQ((std::vector<std::string>{t / "cfgA/Core/Core.opt", t / "d/Core/Core.opt"}),
              nanora::coreOptFiles({t / "a/retroarch.cfg", t / "b/retroarch.cfg"}, t / "d", "Core", same));
    // A config not there yet names the default folder (RetroArch's own default).
    EXPECT_EQ((std::vector<std::string>{t / "d/Core/Core.opt"}),
              nanora::coreOptFiles({t / "none/retroarch.cfg"}, t / "d", "Core", same));
}

// Review fix for #19: with global_core_options each config's global file is beside that config.
TEST(CoreOptionsFile, TheGlobalFileIsBesideEachConfig) {
    nanotest::TempDir t("coreoptsglobal");
    put(t / "a/retroarch.cfg", "global_core_options = \"true\"\nrgui_config_directory = \"" + (t / "cfgA") + "\"\n");
    put(t / "b/retroarch.cfg", "rgui_config_directory = \"" + (t / "cfgA") + "\"\n");
    const auto same = [](const std::string& p) { return p; };
    EXPECT_EQ((std::vector<std::string>{t / "a/retroarch-core-options.cfg", t / "cfgA/Core/Core.opt"}),
              nanora::coreOptFiles({t / "a/retroarch.cfg", t / "b/retroarch.cfg"}, t / "d", "Core", same));
}

TEST(MameProfiles, NoFileWritesNothing) {
    nanotest::TempDir t("mameopt");
    const nanora::MameMigration m = setup(t);
    std::vector<std::string> changed;
    EXPECT_EQ(nanora::MameMigrated::kNoFile, nanora::migrateMameProfiles(m, &changed));
    EXPECT_TRUE(changed.empty());
    EXPECT_FALSE(exists(t / "config/MAME/MAME.opt"));   // the payload covers new images
    EXPECT_FALSE(exists(m.sidecar));                    // tried again once MAME has run
}

TEST(MameProfiles, DisabledBecomesEnabledOnceAndIsRecorded) {
    nanotest::TempDir t("mameopt");
    const nanora::MameMigration m = setup(t);
    const std::string opt = t / "config/MAME/MAME.opt";
    put(opt, "mame_alternate_renderer = \"disabled\"\nmame_buttons_profiles = \"disabled\"\nmame_cheats_enable = \"disabled\"\n");
    put(t / "config/MAME/sf2.opt", "mame_buttons_profiles = \"disabled\"\n");      // a per-game file
    put(t / "config/MAME/arcade.opt", "mame_buttons_profiles = \"disabled\"\n");   // a folder file
    std::vector<std::string> changed;
    ASSERT_EQ(nanora::MameMigrated::kDone, nanora::migrateMameProfiles(m, &changed));
    ASSERT_EQ(1u, changed.size());
    EXPECT_EQ(opt, changed[0]);
    // Other keys and their order kept; per-game and folder files untouched.
    EXPECT_EQ("mame_alternate_renderer = \"disabled\"\nmame_buttons_profiles = \"enabled\"\nmame_cheats_enable = \"disabled\"\n",
              slurp(opt));
    EXPECT_EQ("mame_buttons_profiles = \"disabled\"\n", slurp(t / "config/MAME/sf2.opt"));
    EXPECT_EQ("mame_buttons_profiles = \"disabled\"\n", slurp(t / "config/MAME/arcade.opt"));
    EXPECT_TRUE(nanoowned::migrationDone(m.sidecar, nanoowned::kMameProfilesD1));
    EXPECT_NE(std::string::npos, slurp(m.sidecar).find(opt));
    // The player turns profiles off again: the migration never runs a second time.
    put(opt, "mame_buttons_profiles = \"disabled\"\n");
    EXPECT_EQ(nanora::MameMigrated::kAlreadyDone, nanora::migrateMameProfiles(m, &changed));
    EXPECT_EQ("mame_buttons_profiles = \"disabled\"\n", slurp(opt));
}

TEST(MameProfiles, AlreadyEnabledIsRecordedWithNothingWritten) {
    nanotest::TempDir t("mameopt");
    const nanora::MameMigration m = setup(t);
    put(t / "config/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n");
    std::vector<std::string> changed;
    EXPECT_EQ(nanora::MameMigrated::kDone, nanora::migrateMameProfiles(m, &changed));
    EXPECT_TRUE(changed.empty());
    EXPECT_TRUE(nanoowned::migrationDone(m.sidecar, nanoowned::kMameProfilesD1));
}

TEST(MameProfiles, SkippedWhileRetroArchRuns) {
    nanotest::TempDir t("mameopt");
    nanora::MameMigration m = setup(t);
    const std::string opt = t / "config/MAME/MAME.opt";
    put(opt, "mame_buttons_profiles = \"disabled\"\n");
    m.retroarchRunning = true;
    std::vector<std::string> changed;
    EXPECT_EQ(nanora::MameMigrated::kRetroArchRuns, nanora::migrateMameProfiles(m, &changed));
    EXPECT_EQ("mame_buttons_profiles = \"disabled\"\n", slurp(opt));
    EXPECT_FALSE(nanoowned::migrationDone(m.sidecar, nanoowned::kMameProfilesD1));
    m.retroarchRunning = false;   // the next provision
    EXPECT_EQ(nanora::MameMigrated::kDone, nanora::migrateMameProfiles(m, &changed));
    EXPECT_EQ("mame_buttons_profiles = \"enabled\"\n", slurp(opt));
}

TEST(MameProfiles, LaunchConfigOnTheCardToo) {
    nanotest::TempDir t("mameopt");
    nanora::MameMigration m = setup(t);
    put(t / "card/RetroArch/retroarch.cfg", "rgui_config_directory = \"" + (t / "card/RetroArch/config") + "\"\n");
    m.launchCfg = t / "card/RetroArch/retroarch.cfg";
    put(t / "config/MAME/MAME.opt", "mame_buttons_profiles = \"disabled\"\n");
    put(t / "card/RetroArch/config/MAME/MAME.opt", "x = \"1\"\nmame_buttons_profiles = \"disabled\"\n");
    std::vector<std::string> changed;
    EXPECT_EQ(nanora::MameMigrated::kDone, nanora::migrateMameProfiles(m, &changed));
    EXPECT_EQ(2u, changed.size());
    EXPECT_EQ("mame_buttons_profiles = \"enabled\"\n", slurp(t / "config/MAME/MAME.opt"));
    EXPECT_EQ("x = \"1\"\nmame_buttons_profiles = \"enabled\"\n", slurp(t / "card/RetroArch/config/MAME/MAME.opt"));
    // The same folder named by both configs is edited once.
    nanotest::TempDir u("mameopt");
    nanora::MameMigration same = setup(u);
    same.launchCfg = same.defaultCfg;
    put(u / "config/MAME/MAME.opt", "mame_buttons_profiles = \"disabled\"\n");
    EXPECT_EQ(nanora::MameMigrated::kDone, nanora::migrateMameProfiles(same, &changed));
    EXPECT_EQ(1u, changed.size());
}

// A card pulled out as its config is read (here a folder in the config's place): nothing is written and
// nothing recorded, or the card's MAME.opt would never be looked at again.
TEST(MameProfiles, WaitsForAConfigThatCannotBeRead) {
    nanotest::TempDir t("mameopt");
    nanora::MameMigration m = setup(t);
    m.launchCfg = t / "card/retroarch.cfg";
    const std::string opt = t / "config/MAME/MAME.opt", card = t / "card/config/MAME/MAME.opt";
    put(opt, "mame_buttons_profiles = \"disabled\"\n");
    put(card, "mame_buttons_profiles = \"disabled\"\n");
    ASSERT_EQ(0, mkdir(m.launchCfg.c_str(), 0755));
    std::vector<std::string> changed;
    EXPECT_EQ(nanora::MameMigrated::kFailed, nanora::migrateMameProfiles(m, &changed));
    EXPECT_TRUE(changed.empty());
    EXPECT_EQ("mame_buttons_profiles = \"disabled\"\n", slurp(opt));
    EXPECT_FALSE(nanoowned::migrationDone(m.sidecar, nanoowned::kMameProfilesD1));
    ASSERT_EQ(0, rmdir(m.launchCfg.c_str()));
    put(m.launchCfg, "rgui_config_directory = \"" + (t / "card/config") + "\"\n");
    EXPECT_EQ(nanora::MameMigrated::kDone, nanora::migrateMameProfiles(m, &changed));
    EXPECT_EQ("mame_buttons_profiles = \"enabled\"\n", slurp(opt));
    EXPECT_EQ("mame_buttons_profiles = \"enabled\"\n", slurp(card));
}

TEST(OwnedFiles, SidecarKeepsWhatItDoesNotKnow) {
    nanotest::TempDir t("owned");
    const std::string p = t / "owned.json";
    put(p, "{\"version\": 1, \"files\": {\"/x.rmp\": {\"hash\": \"ab\"}}}");
    EXPECT_FALSE(nanoowned::migrationDone(p, "m1"));
    EXPECT_TRUE(nanoowned::recordMigration(p, "m1", {"/a", "/b"}));
    EXPECT_TRUE(nanoowned::migrationDone(p, "m1"));
    EXPECT_FALSE(nanoowned::migrationDone(p, "m2"));
    const std::string text = slurp(p);
    EXPECT_NE(std::string::npos, text.find("/x.rmp"));
    EXPECT_NE(std::string::npos, text.find("\"/b\""));
    struct stat st;
    ASSERT_EQ(0, stat(p.c_str(), &st));
    EXPECT_EQ(0600u, (unsigned)(st.st_mode & 0777));
    // Missing: no migration recorded. Unparsable: it may hold the record, so a one-time change does
    // not run again, and it is never replaced (what it holds is not lost to one bad read).
    EXPECT_FALSE(nanoowned::migrationDone(t / "none.json", "m2"));
    EXPECT_TRUE(nanoowned::recordMigration(t / "none.json", "m2", {}));
    EXPECT_TRUE(nanoowned::migrationDone(t / "none.json", "m2"));
    put(p, "{not json");
    EXPECT_TRUE(nanoowned::migrationDone(p, "m1"));
    EXPECT_FALSE(nanoowned::recordMigration(p, "m2", {}));
    EXPECT_EQ("{not json", slurp(p));
}
