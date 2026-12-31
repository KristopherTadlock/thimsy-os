// RetroArch's menu combo following the hotkey combo (NanoHotkeys.cpp raComboSync, hotkey_combo_plan.md
// D6), run on the host over real files, for tests/unit/test_ra_menu_combo.py. THIMSY_WORK names a
// folder for RetroArch's configs and the lock. provision and raComboSync are NanoHotkeys.cpp's
// provisionWith and raComboSyncWith with the firmware's Host, as NanoHotkeysRun.cpp builds it from
// nanoplat (platform/firmware/Launcher.cpp's retroarchFiles; W37-arcade), here over the stubs; no
// emulator runs (a test names the app that runs as provision's skipPkg). CoreOptions: W40-D2d's core
// options (Host::coreOptions, Linux's from the definitions' core_options), written ifUnset by the
// same provisioning run.

#include <gtest/gtest.h>

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <cutils/properties.h>

#include "NanoDeviceKeys.h"
#include "NanoHotkeys.h"
#include "NanoRaConfig.h"
#include "platform/seams/HotkeyPaths.h"   // loadProfiles' folders (SYNC54)

using namespace android;

namespace android {
namespace nanohotkeys {
namespace {

Host firmwareHost() {
    Host h = nanoHost();
    h.running = [] { return std::set<std::string>(); };
    h.files = [] {
        RaFiles f;
        f.defaultCfg = std::string(nanora::kRaDefCfgDir) + "/retroarch.cfg";
        f.defaultCfgDir = std::string(nanora::kRaDefSd) + "/config";
        char raDir[PROPERTY_VALUE_MAX] = {};
        property_get(nanora::kRaDirProp, raDir, "");
        f.launchCfg = nanora::raLaunchConfigNow(raDir, nullptr);
        f.raw = [](const std::string& p) { return nanora::raRawPath(p); };
        return f;
    };
    return h;
}

}  // namespace

std::vector<Profile> loadProfiles() { return loadProfilesFrom(nanoseam::hotkeyProfileDirs()); }
void provision(const std::string& skipPkg) { provisionWith(firmwareHost(), skipPkg); }
void raComboSync() { raComboSyncWith(firmwareHost()); }

}  // namespace nanohotkeys
}  // namespace android

namespace {

const char kCombo[] = "persist.gammaos.hotkeys.combo";
const char kMarker[] = "persist.gammaos.hotkeys.ra_combo_moved";
const char kL3R3[] = "BUTTON_THUMBL+BUTTON_THUMBR";
const char kStartSelect[] = "BUTTON_START+BUTTON_SELECT";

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

// A config as RetroArch writes it, with its menu combo v.
std::string config(const std::string& v) {
    return "audio_latency = \"64\"\ninput_menu_toggle_gamepad_combo = \"" + v +
           "\"\nmenu_swap_ok_cancel_buttons = \"false\"\nvideo_smooth = \"false\"\n";
}

std::string marker() {
    const auto it = testProperties().find(kMarker);
    return it == testProperties().end() ? "" : it->second;
}

// A fresh start, with no setting set: RetroArch's default config (in def, with the shipped 2) and
// the path of a card copy (in card, not there yet, nor what the launches pass).
void setUp(std::string* def, std::string* card) {
    testProperties().clear();
    devkeys::testMap().stickClicks = true;
    const char* work = getenv("THIMSY_WORK");
    std::string tmpl = std::string(work && *work ? work : "/tmp") + "/ra-XXXXXX";
    const char* d = mkdtemp(&tmpl[0]);
    ASSERT_TRUE(d != nullptr);
    const std::string root = d;
    ASSERT_EQ(mkdir((root + "/def").c_str(), 0771), 0);
    ASSERT_EQ(mkdir((root + "/card").c_str(), 0771), 0);
    snprintf(nanora::kRaDefCfgDir, sizeof(nanora::kRaDefCfgDir), "%s/def", root.c_str());
    snprintf(nanora::kRaConfigLock, sizeof(nanora::kRaConfigLock), "%s/lock", root.c_str());
    *def = root + "/def/retroarch.cfg";
    *card = root + "/card/retroarch.cfg";
    spit(*def, config("2"));
}

}  // namespace

TEST(RaMenuCombo, MovesToHoldStartAndBack) {
    std::string def, card;
    setUp(&def, &card);
    testProperties()[kCombo] = kStartSelect;
    nanohotkeys::raComboSync();   // nothing to do
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(marker(), "");
    testProperties().erase(kCombo);   // nobody chose: no combo, nothing to do (CU-COMBO-DEFAULT-1)
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(marker(), "");
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("7"));   // only that line changes
    EXPECT_EQ(marker(), "1");
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("7"));
    testProperties()[kCombo] = kStartSelect;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(marker(), "0");
}

TEST(RaMenuCombo, UniversalHotkeysOffPutsItBack) {
    std::string def, card;
    setUp(&def, &card);
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("7"));
    testProperties()["persist.gammaos.hotkeys.enable"] = "0";
    nanohotkeys::provision("");   // before its Universal Hotkeys check
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(marker(), "0");
    testProperties()["persist.gammaos.hotkeys.enable"] = "1";
    nanohotkeys::provision("");
    EXPECT_EQ(slurp(def), config("7"));
}

// Moving RetroArch's folder to the card copies its config, with Nano's 7 in it: that 7 is put back
// too, and the same when it is moved back.
TEST(RaMenuCombo, ACopyOfAMovedConfigIsPutBack) {
    std::string def, card;
    setUp(&def, &card);
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    ASSERT_EQ(slurp(def), config("7"));
    spit(card, slurp(def));
    testProperties()["test.ra_launch_config"] = card;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("7"));
    EXPECT_EQ(slurp(card), config("7"));
    EXPECT_EQ(marker(), "1");
    testProperties()[kCombo] = kStartSelect;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(slurp(card), config("2"));
    EXPECT_EQ(marker(), "0");
    // Moved back: the card's config, with Nano's 7, becomes the default one again.
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    ASSERT_EQ(slurp(card), config("7"));
    spit(def, slurp(card));
    testProperties().erase("test.ra_launch_config");
    testProperties()[kCombo] = kStartSelect;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(marker(), "0");
}

TEST(RaMenuCombo, TheUsersValuesStay) {
    std::string def, card;
    setUp(&def, &card);
    spit(def, config("4"));
    spit(card, config("2"));
    testProperties()["test.ra_launch_config"] = card;
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("4"));
    EXPECT_EQ(slurp(card), config("7"));
    testProperties()[kCombo] = "NONE";
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("4"));
    EXPECT_EQ(slurp(card), config("2"));
    // A 7 the user set while the marker is clear is theirs, with any combo.
    spit(card, config("7"));
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(card), config("7"));
    spit(def, config("7"));
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    testProperties()[kCombo] = kStartSelect;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("7"));
    EXPECT_EQ(slurp(card), config("7"));
    EXPECT_EQ(marker(), "0");
}

// RetroArch's folder is on a card that is out: launches pass the default config meanwhile. The marker stays
// for the card's 7, which goes back to 2 when the card is there again, and the marker goes then.
TEST(RaMenuCombo, TheMarkerWaitsForACardThatIsOut) {
    std::string def, card;
    setUp(&def, &card);
    spit(def, config("3"));
    spit(card, config("2"));
    testProperties()["persist.gammaos.retroarch.dir"] = card.substr(0, card.rfind('/'));
    testProperties()["test.ra_launch_config"] = card;
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    ASSERT_EQ(slurp(card), config("7"));
    ASSERT_EQ(marker(), "1");
    testProperties().erase("test.ra_launch_config");   // out
    testProperties()[kCombo] = kStartSelect;
    nanohotkeys::raComboSync();
    EXPECT_EQ(marker(), "1");
    EXPECT_EQ(slurp(card), config("7"));
    testProperties()["test.ra_launch_config"] = card;   // back
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(card), config("2"));
    EXPECT_EQ(marker(), "0");
}

// Android's once-only step sees the default config and the one the launches pass, and whether a 7 is Nano's;
// not while RetroArch runs; with Universal Hotkeys off too.
TEST(RaMenuCombo, ProvisioningAsksForEachConfigOnce) {
    std::string def, card;
    setUp(&def, &card);
    spit(card, config("2"));
    testProperties()["test.ra_launch_config"] = card;
    nanora::testMenuCombo().clear();
    nanohotkeys::provision("com.retroarch.aarch64");
    EXPECT_TRUE(nanora::testMenuCombo().empty());
    testProperties()["persist.gammaos.hotkeys.enable"] = "false";
    nanohotkeys::provision("");
    EXPECT_TRUE(nanora::testMenuCombo() == (std::vector<std::string>{def, card}));
    testProperties()["persist.gammaos.hotkeys.enable"] = "true";
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    ASSERT_EQ(marker(), "1");
    nanora::testMenuCombo().clear();
    nanohotkeys::provision("");
    EXPECT_TRUE(nanora::testMenuCombo() == (std::vector<std::string>{def + " 7", card + " 7"}));
}

TEST(RaMenuCombo, NotWhileRetroArchRuns) {
    std::string def, card;
    setUp(&def, &card);
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::provision("com.retroarch.aarch64");   // the app running now
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(marker(), "");
    nanohotkeys::provision("");
    EXPECT_EQ(slurp(def), config("7"));
}

// Nor while it is being launched (the launch mark): its process may not be there yet.
TEST(RaMenuCombo, NotWhileRetroArchIsBeingLaunched) {
    std::string def, card;
    setUp(&def, &card);
    testProperties()[kCombo] = kL3R3;
    struct timespec t;
    clock_gettime(CLOCK_BOOTTIME, &t);
    const long long now = (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
    testProperties()[nanohotkeys::kLaunchMarkProp] = "com.retroarch.aarch64 " + std::to_string(now);
    nanohotkeys::provision("");
    EXPECT_EQ(slurp(def), config("2"));
    testProperties()[nanohotkeys::kLaunchMarkProp] = "org.ppsspp.ppsspp " + std::to_string(now);   // another app
    nanohotkeys::provision("");
    EXPECT_EQ(slurp(def), config("7"));
}

// A device without stick clicks ("stick_clicks": false): a stored L3 + R3 is Start + Select there, as
// devkeys::hotkeyCombo() and PhoneWindowManager resolve it, so RetroArch's menu stays on L3 + R3.
TEST(RaMenuCombo, NoStickClicksKeepsItWhereRetroArchShipsIt) {
    std::string def, card;
    setUp(&def, &card);
    devkeys::testMap().stickClicks = false;
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(marker(), "");
    devkeys::testMap().stickClicks = true;
    nanohotkeys::raComboSync();
    EXPECT_EQ(slurp(def), config("7"));
}

// ---- Linux: L1 + R1 + Start + Select (3), Thimsy's default, and the right button confirms in RetroArch's
// menu. A config that still has RetroArch's own values, or Nano's own 7, gets them once. The rule is the shipped
// profile's (mods/hotkeys/linux/retroarch.json: THIMSY_LINUX_RULE, with "@DEF@" for the config's path). Android
// has no such rule: there it goes with RetroArch's Select hotkeys, all or nothing (nanora::raMenuComboOnce). ----
namespace {

nanohotkeys::Host ruleHost(const std::string& def, const char* ruleEnv) {
    const std::string dir = def.substr(0, def.rfind("/def/")) + "/profiles";
    mkdir(dir.c_str(), 0771);
    const char* rule = getenv(ruleEnv);
    std::string text = rule ? rule : "";
    const size_t at = text.find("@DEF@");
    if (at != std::string::npos) text.replace(at, 5, def);
    spit(dir + "/retroarch.json", text);
    nanohotkeys::Host h = nanohotkeys::firmwareHost();
    h.profileDirs = {dir};
    h.sidecar = def.substr(0, def.rfind("/def/")) + "/owned.json";
    return h;
}
constexpr const char* kRule = "THIMSY_LINUX_RULE";

}  // namespace

TEST(RaMenuDefault, RetroArchsOwnBecomesL1R1StartSelectOnce) {
    std::string def, card;
    setUp(&def, &card);
    const nanohotkeys::Host h = ruleHost(def, kRule);
    nanohotkeys::provisionWith(h, "");
    EXPECT_EQ(slurp(def), config("3"));   // only that line changes
    // The user's pick after that stays, None and the old default included.
    testProperties()[kCombo] = kStartSelect;   // with L3 + R3 their 2 moves: L3R3PickedLaterStillMoves
    for (const char* v : {"0", "2", "4", "7"}) {
        spit(def, config(v));
        nanohotkeys::provisionWith(h, "");
        EXPECT_EQ(slurp(def), config(v)) << v;
    }
    EXPECT_NE(marker(), "1");
}

TEST(RaMenuDefault, TheSevenNanoMovedBecomesItTooAndTheMarkerGoes) {
    for (const char* combo : {kL3R3, kStartSelect}) {   // still L3 + R3, or changed since with RetroArch open
        std::string def, card;
        setUp(&def, &card);
        testProperties()[kCombo] = kL3R3;
        nanohotkeys::raComboSync();   // the build before
        ASSERT_EQ(slurp(def), config("7"));
        ASSERT_EQ(marker(), "1");
        testProperties()[kCombo] = combo;
        nanohotkeys::provisionWith(ruleHost(def, kRule), "");
        EXPECT_EQ(slurp(def), config("3")) << combo;
        EXPECT_EQ(marker(), "0") << combo;
    }
}

TEST(RaMenuDefault, TheUsersOwnValuesStay) {
    for (const char* v : {"7", "4", "1"}) {   // a 7 without the marker is the user's
        std::string def, card;
        setUp(&def, &card);
        spit(def, config(v));
        nanohotkeys::provisionWith(ruleHost(def, kRule), "");
        EXPECT_EQ(slurp(def), config(v)) << v;
    }
}

// The user picks RetroArch's L3 + R3 again: Nano moves that off an L3 + R3 hotkey combo, and back.
TEST(RaMenuDefault, L3R3PickedLaterStillMoves) {
    std::string def, card;
    setUp(&def, &card);
    const nanohotkeys::Host h = ruleHost(def, kRule);
    nanohotkeys::provisionWith(h, "");
    ASSERT_EQ(slurp(def), config("3"));
    testProperties()[kCombo] = kL3R3;
    nanohotkeys::provisionWith(h, "");
    EXPECT_EQ(slurp(def), config("3"));   // Thimsy's own needs no move
    EXPECT_NE(marker(), "1");
    spit(def, config("2"));
    nanohotkeys::provisionWith(h, "");
    EXPECT_EQ(slurp(def), config("7"));
    EXPECT_EQ(marker(), "1");
    nanohotkeys::provisionWith(h, "");    // the 7 is Nano's, but this file had its default once
    EXPECT_EQ(slurp(def), config("7"));
    testProperties()[kCombo] = kStartSelect;
    nanohotkeys::provisionWith(h, "");
    EXPECT_EQ(slurp(def), config("2"));
    EXPECT_EQ(marker(), "0");
}

TEST(RaMenuDefault, NotWhileRetroArchRuns) {
    std::string def, card;
    setUp(&def, &card);
    const nanohotkeys::Host h = ruleHost(def, kRule);
    nanohotkeys::provisionWith(h, "com.retroarch.aarch64");
    EXPECT_EQ(slurp(def), config("2"));
    nanohotkeys::provisionWith(h, "");
    EXPECT_EQ(slurp(def), config("3"));
}

// Neither a universal hotkey nor a player binding: with both switches off too.
TEST(RaMenuDefault, WithUniversalHotkeysAndControllerEnableOff) {
    std::string def, card;
    setUp(&def, &card);
    testProperties()["persist.gammaos.hotkeys.enable"] = "0";
    testProperties()["persist.gammaos.gamepad.enable"] = "0";
    nanohotkeys::provisionWith(ruleHost(def, kRule), "");
    EXPECT_EQ(slurp(def), config("3"));
}

// RetroArch's own default there is none (0), and a file it wrote before Thimsy had a default has that.
TEST(RaMenuDefault, LinuxAlsoTakesNoneAndAMissingLineOnce) {
    for (const std::string& before : {config("0"), config("2"), std::string("video_smooth = \"false\"\n")}) {
        std::string def, card;
        setUp(&def, &card);
        spit(def, before);
        const nanohotkeys::Host h = ruleHost(def, kRule);
        nanohotkeys::provisionWith(h, "");
        EXPECT_NE(slurp(def).find("input_menu_toggle_gamepad_combo = \"3\"\n"), std::string::npos) << before;
        spit(def, config("0"));   // None, picked by the user
        nanohotkeys::provisionWith(h, "");
        EXPECT_EQ(slurp(def), config("0"));
    }
    std::string def, card;
    setUp(&def, &card);
    spit(def, config("3"));       // the first boot's file: nothing to write, and the user's pick after it stays
    const nanohotkeys::Host h = ruleHost(def, kRule);
    nanohotkeys::provisionWith(h, "");
    spit(def, config("0"));
    nanohotkeys::provisionWith(h, "");
    EXPECT_EQ(slurp(def), config("0"));
}

// RetroArch's own default (true) confirms in its menu with the bottom button. Once: a user's later pick stays,
// and what the file had of the menu combo makes no difference.
TEST(RaMenuDefault, TheRightButtonConfirmsOnce) {
    const std::string kSwap = "menu_swap_ok_cancel_buttons = ";
    for (const std::string& before : {kSwap + "\"true\"\n", std::string()}) {
        std::string def, card;
        setUp(&def, &card);
        spit(def, "input_menu_toggle_gamepad_combo = \"4\"\n" + before);
        const nanohotkeys::Host h = ruleHost(def, kRule);
        nanohotkeys::provisionWith(h, "com.retroarch.aarch64");   // running: not yet
        EXPECT_EQ(slurp(def), "input_menu_toggle_gamepad_combo = \"4\"\n" + before);
        nanohotkeys::provisionWith(h, "");
        EXPECT_EQ(slurp(def), "input_menu_toggle_gamepad_combo = \"4\"\n" + kSwap + "\"false\"\n");
        spit(def, kSwap + "\"true\"\n");
        nanohotkeys::provisionWith(h, "");
        EXPECT_EQ(slurp(def), kSwap + "\"true\"\n");
    }
}

// W40-D2d: a Host whose platform sets Beetle PSX HW's renderer, its default config in def (the
// config folder <root>/config).
namespace {

nanohotkeys::Host coreOptionsHost(const std::string& def, const std::string& cfgDir) {
    nanohotkeys::Host h = nanohotkeys::nanoHost();
    h.lock = nanora::kRaConfigLock;
    h.running = [] { return std::set<std::string>(); };
    h.files = [def, cfgDir] {
        nanohotkeys::RaFiles f;
        f.defaultCfg = def;
        f.defaultCfgDir = cfgDir;
        f.raw = [](const std::string& p) { return p; };
        return f;
    };
    h.coreOptions = [] {
        return std::vector<nanora::CoreOptions>{{"Beetle PSX HW", {{"beetle_psx_hw_renderer", "software"}}}};
    };
    return h;
}

}  // namespace

// No options file yet (the core never ran): its folder and file are made with the value, before
// RetroArch's first run writes the core's own default there.
TEST(CoreOptions, AMissingFileIsMadeWithTheValue) {
    std::string def, card;
    setUp(&def, &card);
    const std::string dir = def.substr(0, def.rfind("/def/")) + "/config";
    nanohotkeys::provisionWith(coreOptionsHost(def, dir), "");
    EXPECT_EQ(slurp(dir + "/Beetle PSX HW/Beetle PSX HW.opt"), "beetle_psx_hw_renderer = \"software\"\n");
    nanohotkeys::provisionWith(coreOptionsHost(def, dir), "");   // the second run changes nothing
    EXPECT_EQ(slurp(dir + "/Beetle PSX HW/Beetle PSX HW.opt"), "beetle_psx_hw_renderer = \"software\"\n");
}

// The player's value stays (ifUnset); a file without the key gets it after the others.
TEST(CoreOptions, TheUsersValueStays) {
    std::string def, card;
    setUp(&def, &card);
    const std::string dir = def.substr(0, def.rfind("/def/")) + "/config";
    ASSERT_EQ(mkdir(dir.c_str(), 0771), 0);
    ASSERT_EQ(mkdir((dir + "/Beetle PSX HW").c_str(), 0771), 0);
    const std::string opt = dir + "/Beetle PSX HW/Beetle PSX HW.opt";
    spit(opt, "beetle_psx_hw_renderer = \"hardware_gl\"\nbeetle_psx_hw_bios_skip = \"enabled\"\n");
    nanohotkeys::provisionWith(coreOptionsHost(def, dir), "");
    EXPECT_EQ(slurp(opt), "beetle_psx_hw_renderer = \"hardware_gl\"\nbeetle_psx_hw_bios_skip = \"enabled\"\n");
    spit(opt, "beetle_psx_hw_bios_skip = \"enabled\"\n");
    nanohotkeys::provisionWith(coreOptionsHost(def, dir), "");
    EXPECT_EQ(slurp(opt), "beetle_psx_hw_bios_skip = \"enabled\"\nbeetle_psx_hw_renderer = \"software\"\n");
}

// Not while RetroArch runs (it writes the file when the core closes); with Universal Hotkeys off too.
TEST(CoreOptions, NotWhileRetroArchRunsButWithHotkeysOff) {
    std::string def, card;
    setUp(&def, &card);
    const std::string dir = def.substr(0, def.rfind("/def/")) + "/config";
    const std::string opt = dir + "/Beetle PSX HW/Beetle PSX HW.opt";
    nanohotkeys::provisionWith(coreOptionsHost(def, dir), "com.retroarch.aarch64");
    EXPECT_EQ(slurp(opt), "");
    testProperties()["persist.gammaos.hotkeys.enable"] = "false";
    nanohotkeys::provisionWith(coreOptionsHost(def, dir), "");
    EXPECT_EQ(slurp(opt), "beetle_psx_hw_renderer = \"software\"\n");
}
