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
    // SeedlessDS never started: no shared_prefs folder, so no file is made.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    provision("seedlessds", kSeedless, app + "/shared_prefs/seedless_config.xml");
    EXPECT_FALSE(exists(app + "/shared_prefs"));
    // WatermelonDS's rule has no start: its own settings file must be there first.
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string melon = app + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    ASSERT_EQ(provision("watermelonds", kMelon, melon), 1);
    EXPECT_FALSE(exists(melon));
}

TEST(Provision, WatermelonDsGetsTheTopOnTheMonitorPreset) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    const std::string entries =
        "<map>\n"
        "    <string name=\"input_layout_id\">0b3f7c1e-6c1a-4a39-9d55-2f5a8e7c4d10</string>\n"
        "    <boolean name=\"external_display_keep_aspect_ratio\" value=\"true\" />\n";
    spit(file, kHead + entries + "</map>\n");
    ASSERT_EQ(provision("watermelonds", kMelon, file), 1);
    // The enum's name in lower case, as WatermelonDS's setDualScreenPreset writes it.
    EXPECT_EQ(slurp(file), kHead + entries +
                               "    <string name=\"dual_screen_preset\">internal_top_external_bottom</string>\n"
                               "</map>\n");
    // A preset the owner chose (Disabled is "off") stays.
    const std::string off = std::string(kHead) + "<map>\n    <string name=\"dual_screen_preset\">off</string>\n</map>\n";
    spit(file, off);
    provision("watermelonds", kMelon, file);
    EXPECT_EQ(slurp(file), off);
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
