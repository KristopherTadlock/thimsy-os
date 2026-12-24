// RetroArch's disc keys (the disc_next hotkey: tray open, next disc, tray closed) bound by Nano's
// provisioning (NanoHotkeys.cpp provisionFile) with the shipped RetroArch profile's rule, on the host,
// for tests/unit/test_disc_hotkey.py. THIMSY_HOTKEYS names the profiles' folder (mods/hotkeys), and
// THIMSY_WORK a folder for RetroArch's config.

#include <gtest/gtest.h>

#include <stdlib.h>
#include <sys/stat.h>

#include <fstream>
#include <sstream>
#include <string>

#include "NanoHotkeys.h"
#include "NanoJson.h"

using namespace android;

namespace {

const char kConfig[] = "${sdcard}/Android/data/com.retroarch.aarch64/files/retroarch.cfg";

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

// A new folder standing in for RetroArch's files folder, in THIMSY_WORK (else /tmp).
std::string configPath() {
    const char* work = getenv("THIMSY_WORK");
    std::string tmpl = std::string(work && *work ? work : "/tmp") + "/ra-XXXXXX";
    const char* d = mkdtemp(&tmpl[0]);
    return d ? std::string(d) + "/retroarch.cfg" : "";
}

// The RetroArch profile's rules for its default config, run on `local`. Returns how many ran.
int provision(const std::string& local) {
    const char* dir = getenv("THIMSY_HOTKEYS");
    njson::Value profile;
    if (!dir || !njson::parse(slurp(std::string(dir) + "/retroarch.json"), &profile)) return -1;
    const njson::Value* rules = profile.find("provision");
    int n = 0;
    for (const auto& rule : rules ? rules->arr : std::vector<njson::Value>())
        // The hotkey rules (the shader setting, a "once" rule on the same file, has its own test: owner54-6;
        // the player bindings, "onceIfDefault" rules on it, have theirs: padmerge56 player_provision_test).
        if (rule.getString("file") == kConfig && rule.getString("mode") != "once" &&
            rule.getString("mode") != "onceIfDefault") {
            nanohotkeys::provisionFile(local, rule);
            n++;
        }
    return n;
}

// The shipped config's hotkey lines, with the disc keys as given.
std::string config(const std::string& eject, const std::string& next) {
    return "input_disk_eject_toggle = \"" + eject + "\"\n"
           "input_disk_eject_toggle_axis = \"nul\"\n"
           "input_disk_eject_toggle_btn = \"nul\"\n"
           "input_disk_next = \"" + next + "\"\n"
           "input_disk_next_axis = \"nul\"\n"
           "input_disk_next_btn = \"nul\"\n"
           "input_disk_prev = \"nul\"\n"
           "input_load_state = \"f4\"\n"
           "input_rewind = \"r\"\n"
           "input_save_state = \"f2\"\n"
           "input_toggle_fast_forward = \"space\"\n";
}

}  // namespace

TEST(RaDiscKeys, UnboundKeysGetPageUpAndPageDown) {
    // RetroArch writes an unbound key as "nul", as its shipped config has the disc keys.
    const std::string file = configPath();
    ASSERT_TRUE(!file.empty());
    spit(file, config("nul", "nul"));
    ASSERT_EQ(provision(file), 1);
    EXPECT_EQ(slurp(file), config("pageup", "pagedown"));
    // Again: nothing changes.
    struct stat before, after;
    ASSERT_EQ(lstat(file.c_str(), &before), 0);
    provision(file);
    ASSERT_EQ(lstat(file.c_str(), &after), 0);
    EXPECT_EQ(before.st_ino, after.st_ino);
}

TEST(RaDiscKeys, MissingKeysAreAdded) {
    const std::string file = configPath();
    ASSERT_TRUE(!file.empty());
    spit(file, "input_save_state = \"f2\"\n");
    provision(file);
    const std::string got = slurp(file);
    EXPECT_NE(got.find("input_disk_eject_toggle = \"pageup\"\n"), std::string::npos) << got;
    EXPECT_NE(got.find("input_disk_next = \"pagedown\"\n"), std::string::npos) << got;
}

TEST(RaDiscKeys, TheUsersOwnDiscKeysStay) {
    const std::string file = configPath();
    ASSERT_TRUE(!file.empty());
    spit(file, config("home", "end"));
    provision(file);
    EXPECT_EQ(slurp(file), config("home", "end"));
}
