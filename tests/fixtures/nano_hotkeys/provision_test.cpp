// Nano's provisioning (NanoHotkeys.cpp provisionFile) run on the host with the shipped profiles'
// rules for the DS emulators' display settings (ds_layouts_plan.md option 2), for
// tests/unit/test_ds_layouts.py. THIMSY_HOTKEYS names the profiles' folder (mods/hotkeys), and
// THIMSY_WORK a folder for the apps' stand-ins.

#include <gtest/gtest.h>

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>
#include <utility>

#include "NanoHotkeys.h"
#include "NanoJson.h"

using namespace android;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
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

// A new folder standing in for an app's /data/data/<package>, in THIMSY_WORK (else /tmp). No link
// may be on its way: provisioning follows none.
std::string appFolder() {
    const char* work = getenv("THIMSY_WORK");
    std::string tmpl = std::string(work && *work ? work : "/tmp") + "/app-XXXXXX";
    const char* d = mkdtemp(&tmpl[0]);
    return d ? d : "";
}

// Every rule of profile `id` for the file at `device` (its path on the device), run on `local`.
int provision(const std::string& id, const std::string& device, const std::string& local) {
    const char* dir = getenv("THIMSY_HOTKEYS");
    njson::Value profile;
    if (!dir || !njson::parse(slurp(std::string(dir) + "/" + id + ".json"), &profile)) return -1;
    const njson::Value* rules = profile.find("provision");
    int n = 0;
    for (const auto& rule : rules ? rules->arr : std::vector<njson::Value>())
        if (rule.getString("file") == device) {
            nanohotkeys::provisionFile(local, rule);
            n++;
        }
    return n;
}

const char kSeedless[] = "/data/data/com.seedlessds.app/shared_prefs/seedless_config.xml";
const char kMelon[] = "/data/data/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml";
const char kHead[] = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";

}  // namespace

TEST(Provision, SeedlessDsGetsItsDisplayDefaults) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/seedless_config.xml";
    // SeedlessDS writes its settings only once they are saved: a new file, from the rule's start.
    ASSERT_EQ(provision("seedlessds", kSeedless, file), 3);
    const std::string want = std::string(kHead) +
                             "<map>\n"
                             "    <boolean name=\"_DsKeepRatio\" value=\"true\" />\n"
                             "    <boolean name=\"_DsSameSize\" value=\"false\" />\n"
                             "    <int name=\"_DefaultLayout\" value=\"1\" />\n"
                             "    <int name=\"_ScreenLayout2\" value=\"2\" />\n"
                             "    <int name=\"_ExtDisplayDelay\" value=\"0\" />\n"
                             // Xbox-style triggers: DS L/R from the trigger axes (its default, made sure of).
                             "    <boolean name=\"_AnalogTriggers\" value=\"true\" />\n"
                             "</map>\n";
    EXPECT_EQ(slurp(file), want);
    // Again: nothing changes.
    struct stat before, after;
    ASSERT_EQ(lstat(file.c_str(), &before), 0);
    provision("seedlessds", kSeedless, file);
    ASSERT_EQ(lstat(file.c_str(), &after), 0);
    EXPECT_EQ(before.st_ino, after.st_ino);
    EXPECT_EQ(slurp(file), want);
}

TEST(Provision, TheOwnersSeedlessDsChoicesStay) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/seedless_config.xml";
    // As SeedlessDS writes it after a settings save: every key, the owner's choices among them.
    const std::string saved = std::string(kHead) +
                              "<map>\n"
                              "    <int name=\"_ScreenLayout2\" value=\"1\" />\n"
                              "    <boolean name=\"_DsSameSize\" value=\"true\" />\n"
                              "    <int name=\"_DefaultLayout\" value=\"2\" />\n"
                              "    <int name=\"_ExtDisplayDelay\" value=\"1\" />\n"
                              "    <boolean name=\"_DsKeepRatio\" value=\"false\" />\n"
                              "    <boolean name=\"_AnalogTriggers\" value=\"false\" />\n"   // owner decision D7: kept
                              "</map>\n";
    spit(file, saved);
    provision("seedlessds", kSeedless, file);
    EXPECT_EQ(slurp(file), saved);
    // Landscape 1:1 is 0: a layout chosen, not an unbound key. Only the missing keys are added.
    const std::string some = std::string(kHead) + "<map>\n    <int name=\"_DefaultLayout\" value=\"0\" />\n</map>\n";
    spit(file, some);
    provision("seedlessds", kSeedless, file);
    EXPECT_EQ(slurp(file), std::string(kHead) +
                               "<map>\n"
                               "    <int name=\"_DefaultLayout\" value=\"0\" />\n"
                               "    <boolean name=\"_DsKeepRatio\" value=\"true\" />\n"
                               "    <boolean name=\"_DsSameSize\" value=\"false\" />\n"
                               "    <int name=\"_ScreenLayout2\" value=\"2\" />\n"
                               "    <int name=\"_ExtDisplayDelay\" value=\"0\" />\n"
                               "    <boolean name=\"_AnalogTriggers\" value=\"true\" />\n"
                               "</map>\n");
}

TEST(Provision, NoFolderNoSettingsFile) {
    // The app is not installed (no folder of its own): no folder and no file is made. With its folder
    // there, the rules make shared_prefs and the files (hkfirst53, first_game_test.cpp).
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string gone = app + "/com.seedlessds.app";
    provision("seedlessds", kSeedless, gone + "/shared_prefs/seedless_config.xml");
    EXPECT_FALSE(exists(gone));
    const std::string melon = app + "/me.magnum.melondualds/shared_prefs/me.magnum.melondualds_preferences.xml";
    ASSERT_EQ(provision("watermelonds", kMelon, melon), 2);   // the update mark's rule and the preset's
    EXPECT_FALSE(exists(app + "/me.magnum.melondualds"));
}

TEST(Provision, WatermelonDsGetsTheTopOnTheMonitorPreset) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    const std::string entries =
        "<map>\n"
        "    <string name=\"input_layout_id\">0b3f7c1e-6c1a-4a39-9d55-2f5a8e7c4d10</string>\n"
        "    <long name=\"last_version\" value=\"41\" />\n"   // WatermelonDS has run: its own mark stays
        "    <boolean name=\"external_display_keep_aspect_ratio\" value=\"true\" />\n";
    spit(file, kHead + entries + "</map>\n");
    ASSERT_EQ(provision("watermelonds", kMelon, file), 2);
    // The enum's name in lower case, as WatermelonDS's setDualScreenPreset writes it.
    EXPECT_EQ(slurp(file), kHead + entries +
                               "    <string name=\"dual_screen_preset\">internal_top_external_bottom</string>\n"
                               "</map>\n");
    // A preset the owner chose (Disabled is "off") stays.
    const std::string off = std::string(kHead) +
                            "<map>\n    <string name=\"dual_screen_preset\">off</string>\n"
                            "    <long name=\"last_version\" value=\"41\" />\n</map>\n";
    spit(file, off);
    provision("watermelonds", kMelon, file);
    EXPECT_EQ(slurp(file), off);
}

// Azahar 2127.0 on: the F-key hotkeys go in [Controls] of config/config.ini in its user folder
// (${azahar}), on its own empty "hotkey_... =" lines. THIMSY_AZAHAR_INI is 2127.1.1's own default
// config.ini (default_ini.h, the patch's test/fixtures/azahar). A hotkey the user bound stays; no
// file is made before Azahar made its own.
TEST(Provision, AzaharHotkeysInItsConfig2127) {
    const char* def = getenv("THIMSY_AZAHAR_INI");
    ASSERT_TRUE(def && *def);
    const std::string defaults = slurp(def);
    ASSERT_NE(std::string::npos, defaults.find("\nhotkey_quicksave =\n"));
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/config").c_str(), 0771), 0);
    const std::string file = app + "/config/config.ini";
    const char kRule[] = "${azahar}/config/config.ini";
    EXPECT_EQ(provision("azahar", kRule, file), 1);
    EXPECT_FALSE(exists(file));
    spit(file, defaults);
    ASSERT_EQ(provision("azahar", kRule, file), 1);
    std::string want = defaults;
    for (const auto& kv : {std::make_pair("hotkey_close", "138"), std::make_pair("hotkey_quickload", "134"),
                           std::make_pair("hotkey_quicksave", "132"), std::make_pair("hotkey_turbo_toggle", "136")}) {
        const std::string from = std::string("\n") + kv.first + " =\n";
        const size_t at = want.find(from);
        ASSERT_NE(std::string::npos, at) << kv.first;
        want.replace(at, from.size(), std::string("\n") + kv.first + " = engine:gamepad,code:" + kv.second + "\n");
    }
    EXPECT_EQ(slurp(file), want);
    provision("azahar", kRule, file);
    EXPECT_EQ(slurp(file), want);
    // The user's own quick save button (Azahar wrote it, ini4j's way): kept.
    std::string mine = defaults;
    mine.replace(mine.find("\nhotkey_quicksave =\n"), 20, "\nhotkey_quicksave = engine:gamepad,code:99\n");
    spit(file, mine);
    provision("azahar", kRule, file);
    EXPECT_NE(std::string::npos, slurp(file).find("\nhotkey_quicksave = engine:gamepad,code:99\n"));
    EXPECT_NE(std::string::npos, slurp(file).find("\nhotkey_quickload = engine:gamepad,code:134\n"));
}

// The same file as Azahar re-saves it after Auto-map (ini4j: "key = value", an unset key "key = " with a
// trailing space, no blank lines): the four empty hotkey lines get the F-keys, nothing else changes.
TEST(Provision, AzaharHotkeysInItsResavedConfig2127) {
    const char* path = getenv("THIMSY_AZAHAR_INI_RESAVED");
    ASSERT_TRUE(path && *path);
    const std::string resaved = slurp(path);
    ASSERT_NE(std::string::npos, resaved.find("\nhotkey_quicksave = \n"));
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/config").c_str(), 0771), 0);
    const std::string file = app + "/config/config.ini";
    const char kRule[] = "${azahar}/config/config.ini";
    spit(file, resaved);
    ASSERT_EQ(provision("azahar", kRule, file), 1);
    std::string want = resaved;
    for (const auto& kv : {std::make_pair("hotkey_close", "138"), std::make_pair("hotkey_quickload", "134"),
                           std::make_pair("hotkey_quicksave", "132"), std::make_pair("hotkey_turbo_toggle", "136")}) {
        const std::string from = std::string("\n") + kv.first + " = \n";
        const size_t at = want.find(from);
        ASSERT_NE(std::string::npos, at) << kv.first;
        want.replace(at, from.size(), std::string("\n") + kv.first + " = engine:gamepad,code:" + kv.second + "\n");
    }
    EXPECT_EQ(slurp(file), want);
    provision("azahar", kRule, file);
    EXPECT_EQ(slurp(file), want);
}

TEST(Provision, SeedlessDsShortcutsStillBind) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/keymap.xml";
    spit(file, std::string(kHead) + "<map>\n    <int name=\"s_1\" value=\"0\" />\n</map>\n");
    ASSERT_EQ(provision("seedlessds", "/data/data/com.seedlessds.app/shared_prefs/keymap.xml", file), 1);
    EXPECT_EQ(slurp(file), std::string(kHead) +
                               "<map>\n"
                               "    <int name=\"s_1\" value=\"136\" />\n"
                               "    <int name=\"s_2\" value=\"132\" />\n"
                               "    <int name=\"s_3\" value=\"134\" />\n"
                               "</map>\n");
}
