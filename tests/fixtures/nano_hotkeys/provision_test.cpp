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
#include "NanoOwnedFiles.h"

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

// Every rule of profile `id` for the file at `device` (its path on the device), run on `local`. A
// rule's "requires" file (hkfirst53) is looked for beside `local`, under its own name.
int provision(const std::string& id, const std::string& device, const std::string& local,
              const nanohotkeys::ProvisionState& st = nanohotkeys::ProvisionState()) {
    const char* dir = getenv("THIMSY_HOTKEYS");
    njson::Value profile;
    if (!dir || !njson::parse(slurp(std::string(dir) + "/" + id + ".json"), &profile)) return -1;
    const njson::Value* rules = profile.find("provision");
    int n = 0;
    for (const auto& r : rules ? rules->arr : std::vector<njson::Value>())
        if (r.getString("file") == device) {
            njson::Value rule = r;
            if (const njson::Value* req = r.find("requires")) {
                const std::string f = req->getString("file");
                njson::Value q = *req;
                q.set("file") = njson::Value::makeString(local.substr(0, local.rfind('/') + 1) + f.substr(f.rfind('/') + 1));
                rule.set("requires") = q;
            }
            nanohotkeys::provisionFile(local, rule, st);
            n++;
        }
    return n;
}

const char kSeedless[] = "/data/data/com.seedlessds.app/shared_prefs/seedless_config.xml";
const char kSeedlessKeys[] = "/data/data/com.seedlessds.app/shared_prefs/keymap.xml";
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
                             // The layout itself (_DefaultLayout, the nudges) is the screen profile's,
                             // written at each launch (NanoDsLayout.h, dslayout53): no default here.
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
    // The update mark's rule only: the Dual screen preset is the screen profile's now (dslayout53).
    ASSERT_EQ(provision("watermelonds", kMelon, melon), 1);
    EXPECT_FALSE(exists(app + "/me.magnum.melondualds"));
}

// dslayout53: WatermelonDS's Dual screen preset is no longer provisioned (it forced the swap flag on
// one display too, swapping Thimsy's layouts); the screen profile writes "off" at each launch
// (NanoDsLayout.h). Provisioning leaves the preferences as they are; its one rule there is the update
// mark (hkfirst53), which a WatermelonDS that has run already has.
TEST(Provision, WatermelonDsPreferencesAreLeftToTheScreenProfiles) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/me.magnum.melondualds_preferences.xml";
    const std::string entries = std::string(kHead) +
        "<map>\n"
        "    <string name=\"input_layout_id\">0b3f7c1e-6c1a-4a39-9d55-2f5a8e7c4d10</string>\n"
        "    <long name=\"last_version\" value=\"41\" />\n"   // WatermelonDS has run: its own mark stays
        "    <string name=\"dual_screen_preset\">internal_top_external_bottom</string>\n"
        "</map>\n";
    spit(file, entries);
    EXPECT_EQ(provision("watermelonds", kMelon, file), 1);
    EXPECT_EQ(slurp(file), entries);
    // No preset at all: none is added.
    const std::string none = std::string(kHead) + "<map>\n    <long name=\"last_version\" value=\"41\" />\n</map>\n";
    spit(file, none);
    provision("watermelonds", kMelon, file);
    EXPECT_EQ(slurp(file), none);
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
    EXPECT_EQ(provision("azahar", kRule, file), 2);   // the F-keys, and L3/R3 (dslayout53-8)
    EXPECT_FALSE(exists(file));
    spit(file, defaults);
    ASSERT_EQ(provision("azahar", kRule, file), 2);
    std::string want = defaults;
    for (const auto& kv : {std::make_pair("hotkey_close", "138"), std::make_pair("hotkey_quickload", "134"),
                           std::make_pair("hotkey_quicksave", "132"), std::make_pair("hotkey_turbo_toggle", "136"),
                           std::make_pair("hotkey_swap", "106"), std::make_pair("hotkey_cycle_layout", "107")}) {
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
    ASSERT_EQ(provision("azahar", kRule, file), 2);
    std::string want = resaved;
    for (const auto& kv : {std::make_pair("hotkey_close", "138"), std::make_pair("hotkey_quickload", "134"),
                           std::make_pair("hotkey_quicksave", "132"), std::make_pair("hotkey_turbo_toggle", "136"),
                           std::make_pair("hotkey_swap", "106"), std::make_pair("hotkey_cycle_layout", "107")}) {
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
    ASSERT_EQ(provision("seedlessds", kSeedlessKeys, file), 2);
    EXPECT_EQ(slurp(file), std::string(kHead) +
                               "<map>\n"
                               "    <int name=\"s_1\" value=\"136\" />\n"
                               "    <int name=\"s_2\" value=\"132\" />\n"
                               "    <int name=\"s_3\" value=\"134\" />\n"
                               "    <int name=\"s_4\" value=\"106\" />\n"
                               "    <int name=\"s_5\" value=\"107\" />\n"
                               "</map>\n");
}

// ---- dslayout53-8 (owner 2026-12-16): L3 swaps the screens and R3 goes to the next screen profile in
// WatermelonDS and Azahar, bound in their own settings; never over a bind of the user's; taken off
// while the hotkey combo is L3 + R3 (every chord would swap and cycle too) and back after.

namespace {

const char kMelonControls[] = "/data/data/me.magnum.melondualds/files/controller_config.json";
const char kAzaharRule[] = "${azahar}/config/config.ini";

nanohotkeys::ProvisionState state(const std::string& sidecar, bool comboOnSticks) {
    nanohotkeys::ProvisionState st;
    st.sidecar = sidecar;
    st.comboOnSticks = comboOnSticks;
    return st;
}

// The assignment of `input` in a controller_config.json: "key:<code>", "none", or "" when not there.
std::string melonBind(const std::string& text, const std::string& input, const char* field = "assignment") {
    njson::Value root;
    if (!njson::parse(text, &root)) return "parse error";
    const njson::Value* list = root.find("inputMapper");
    for (const auto& e : list ? list->arr : std::vector<njson::Value>()) {
        if (e.getString("input") != input) continue;
        const njson::Value* a = e.find(field);
        if (!a) return "";
        const std::string type = a->getString("type");
        return type == "key" ? "key:" + std::to_string(a->getInt("keyCode", -1)) : type;
    }
    return "";
}

// WatermelonDS's preferences with its update mark, beside the stand-in controls in `app`: its F-key
// rule binds only once that mark is there (hkfirst53 "requires").
void melonMarked(const std::string& app) {
    spit(app + "/me.magnum.melondualds_preferences.xml",
         std::string(kHead) + "<map>\n    <long name=\"last_version\" value=\"41\" />\n</map>\n");
}

std::string melonFile(const std::string& extra = "") {
    return "{\"inputMapper\":[{\"input\":\"A\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":97},"
           "\"altAssignment\":{\"type\":\"none\"}}" + extra + "]}";
}

std::string iniValue(const std::string& text, const std::string& key) {
    const std::string from = "\n" + key + " =";
    const size_t at = text.find(from);
    if (at == std::string::npos) return "missing";
    const size_t eol = text.find('\n', at + 1);
    std::string v = text.substr(at + from.size(), eol - at - from.size());
    while (!v.empty() && v.front() == ' ') v.erase(0, 1);
    while (!v.empty() && v.back() == ' ') v.pop_back();
    return v;
}

}  // namespace

TEST(Provision, WatermelonDsL3SwapsR3Cycles) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/controller_config.json";
    const std::string sc = app + "/owned";
    melonMarked(app);
    spit(file, melonFile());
    EXPECT_EQ(provision("watermelonds", kMelonControls, file, state(sc, false)), 2);
    std::string t = slurp(file);
    EXPECT_EQ(melonBind(t, "SWAP_SCREENS"), "key:106");
    EXPECT_EQ(melonBind(t, "CYCLE_LAYOUT"), "key:107");
    EXPECT_EQ(melonBind(t, "SWAP_SCREENS", "altAssignment"), "none");
    EXPECT_EQ(melonBind(t, "QUICK_SAVE"), "key:132");   // the F-key rule as before
    nanoowned::FileRecord rec;
    ASSERT_TRUE(nanoowned::fileRecord(sc, file + "#l3r3", &rec));
    EXPECT_EQ(rec.owner, "l3r3-binds");
    EXPECT_EQ(rec.values["SWAP_SCREENS"], "106");
    EXPECT_EQ(rec.values["CYCLE_LAYOUT"], "107");
    // Again: nothing changes.
    provision("watermelonds", kMelonControls, file, state(sc, false));
    EXPECT_EQ(slurp(file), t);
    // The hotkey combo becomes L3 + R3: Nano's two come off, everything else stays.
    provision("watermelonds", kMelonControls, file, state(sc, true));
    t = slurp(file);
    EXPECT_EQ(melonBind(t, "SWAP_SCREENS"), "none");
    EXPECT_EQ(melonBind(t, "CYCLE_LAYOUT"), "none");
    EXPECT_EQ(melonBind(t, "QUICK_SAVE"), "key:132");
    EXPECT_FALSE(nanoowned::fileRecord(sc, file + "#l3r3", &rec));
    provision("watermelonds", kMelonControls, file, state(sc, true));
    EXPECT_EQ(slurp(file), t);
    // And back to Start + Select: bound again.
    provision("watermelonds", kMelonControls, file, state(sc, false));
    EXPECT_EQ(melonBind(slurp(file), "SWAP_SCREENS"), "key:106");
    EXPECT_EQ(melonBind(slurp(file), "CYCLE_LAYOUT"), "key:107");
}

TEST(Provision, WatermelonDsL3R3NeverOverTheUsersBinds) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/controller_config.json";
    const std::string sc = app + "/owned";
    // The user's own Swap Screens (on L2), and L3 on the DS's X as a second button.
    spit(file, melonFile(",{\"input\":\"SWAP_SCREENS\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":104},"
                         "\"altAssignment\":{\"type\":\"none\"}},"
                         "{\"input\":\"X\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":99},"
                         "\"altAssignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":107}}"));
    provision("watermelonds", kMelonControls, file, state(sc, false));
    std::string t = slurp(file);
    EXPECT_EQ(melonBind(t, "SWAP_SCREENS"), "key:104");   // the user's
    EXPECT_EQ(melonBind(t, "CYCLE_LAYOUT"), "");          // R3 is the user's X: no Cycle Layout
    EXPECT_EQ(melonBind(t, "X", "altAssignment"), "key:107");
    nanoowned::FileRecord rec;
    EXPECT_FALSE(nanoowned::fileRecord(sc, file + "#l3r3", &rec));
    // The user's own L3 Swap Screens, there before Nano: the combo never takes it off.
    const std::string own = app + "/own.json";
    spit(own, melonFile(",{\"input\":\"SWAP_SCREENS\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":106},"
                        "\"altAssignment\":{\"type\":\"none\"}}"));
    provision("watermelonds", kMelonControls, own, state(sc, false));
    EXPECT_EQ(melonBind(slurp(own), "CYCLE_LAYOUT"), "key:107");
    provision("watermelonds", kMelonControls, own, state(sc, true));
    EXPECT_EQ(melonBind(slurp(own), "SWAP_SCREENS"), "key:106");   // the user's: stays
    EXPECT_EQ(melonBind(slurp(own), "CYCLE_LAYOUT"), "none");      // Nano's: off
    // Nano's bind the user moved to another controller (a deviceId): theirs now, kept.
    const std::string moved = app + "/moved.json";
    spit(moved, melonFile());
    provision("watermelonds", kMelonControls, moved, state(sc, false));
    std::string m = slurp(moved);
    const std::string from = "{\"type\":\"key\",\"deviceId\":null,\"keyCode\":107}";
    ASSERT_NE(m.find(from), std::string::npos);
    m.replace(m.find(from), from.size(), "{\"type\":\"key\",\"deviceId\":7,\"keyCode\":107}");
    spit(moved, m);
    provision("watermelonds", kMelonControls, moved, state(sc, true));
    EXPECT_EQ(melonBind(slurp(moved), "CYCLE_LAYOUT"), "key:107");
    EXPECT_EQ(melonBind(slurp(moved), "SWAP_SCREENS"), "none");
}

std::string seedlessKey(const std::string& name, int code) {
    return "    <int name=\"" + name + "\" value=\"" + std::to_string(code) + "\" />\n";
}

// CU-ARCD-21, CU-DS-SIDE-DEFAULT: SeedlessDS's L3 (Swap Screens, s_4) and R3 (swap layouts 1 and 2, s_5), never over a bind of the
// user's. "is" is what the file has, "wanted" what it has after a run.
TEST(Provision, SeedlessDsL3R3NeverOverTheUsersBinds) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/keymap.xml", sc = app + "/owned";
    const std::string hot = seedlessKey("s_1", 136) + seedlessKey("s_2", 132) + seedlessKey("s_3", 134);
    const struct {
        const char* what;
        std::string is, added;
    } cases[] = {
        {"nothing of the user's", "", seedlessKey("s_4", 106) + seedlessKey("s_5", 107)},
        {"their own keys for both", seedlessKey("s_4", 104) + seedlessKey("s_5", 105), ""},
        {"their own swap on R3", seedlessKey("s_4", 107), ""},
        {"L3 is their DS button", seedlessKey("k_6", 106), seedlessKey("s_5", 107)},
        {"L3 is their noise", seedlessKey("s_7", 106), seedlessKey("s_5", 107)},
        {"R3 is their touch pointer (Linux)", seedlessKey("s_10", 107), seedlessKey("s_4", 106)},
        {"another key map has them", seedlessKey("p1_s_1", 106) + seedlessKey("p2_k_4", 107),
         seedlessKey("s_4", 106) + seedlessKey("s_5", 107)},
        {"unbound with a 0", seedlessKey("s_4", 0) + seedlessKey("s_5", 107), "="},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.what);
        nanoowned::testOwnedFiles().erase(sc);
        spit(file, std::string(kHead) + "<map>\n" + hot + c.is + "</map>\n");
        provision("seedlessds", kSeedlessKeys, file, state(sc, false));
        const std::string want = std::string(c.added) == "=" ? seedlessKey("s_4", 106) + seedlessKey("s_5", 107) : c.is + c.added;
        EXPECT_EQ(std::string(kHead) + "<map>\n" + hot + want + "</map>\n", slurp(file));
        // A second run changes nothing.
        provision("seedlessds", kSeedlessKeys, file, state(sc, false));
        EXPECT_EQ(std::string(kHead) + "<map>\n" + hot + want + "</map>\n", slurp(file));
        // The combo becomes L3 + R3: only what Nano bound goes.
        provision("seedlessds", kSeedlessKeys, file, state(sc, true));
        const std::string left = std::string(c.added) == "=" ? seedlessKey("s_5", 107) : c.is;
        EXPECT_EQ(std::string(kHead) + "<map>\n" + hot + left + "</map>\n", slurp(file));
    }
    nanoowned::testOwnedFiles().erase(sc);
}

TEST(Provision, SeedlessDsL3R3FollowTheCombo) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/keymap.xml", sc = app + "/owned";
    nanoowned::testOwnedFiles().erase(sc);
    auto has = [&](const std::string& entry) { return slurp(file).find(entry) != std::string::npos; };
    // The combo on the sticks before the first game: the hotkeys, and neither of the two.
    provision("seedlessds", kSeedlessKeys, file, state(sc, true));
    EXPECT_TRUE(has(seedlessKey("s_2", 132)));
    EXPECT_FALSE(has("s_4") || has("s_5"));
    // Another combo: both. Back again: neither, and once more both.
    provision("seedlessds", kSeedlessKeys, file, state(sc, false));
    EXPECT_TRUE(has(seedlessKey("s_4", 106)) && has(seedlessKey("s_5", 107)));
    nanoowned::FileRecord rec;
    ASSERT_TRUE(nanoowned::fileRecord(sc, file + "#l3r3", &rec));
    EXPECT_EQ("106", rec.values["s_4"]);
    provision("seedlessds", kSeedlessKeys, file, state(sc, true));
    EXPECT_FALSE(has("s_4") || has("s_5"));
    EXPECT_FALSE(nanoowned::fileRecord(sc, file + "#l3r3", &rec));
    provision("seedlessds", kSeedlessKeys, file, state(sc, false));
    // The user gives the layouts L2: theirs, the combo leaves it.
    std::string t = slurp(file);
    const std::string from = seedlessKey("s_5", 107);
    ASSERT_NE(t.find(from), std::string::npos);
    t.replace(t.find(from), from.size(), seedlessKey("s_5", 104));
    spit(file, t);
    provision("seedlessds", kSeedlessKeys, file, state(sc, true));
    EXPECT_TRUE(has(seedlessKey("s_5", 104)));
    EXPECT_FALSE(has("s_4"));
    nanoowned::testOwnedFiles().erase(sc);
}

// CU-DS-SIDE-DEFAULT: only while SeedlessDS lays its screens out itself. With moves in ctrl_layout.xml
// (Nano's Stacked and Stacked Big + Little, or the user's own) both would push the screens off the display:
// Nano's binds go, the user's stay, and they come back with the moves gone.
TEST(Provision, SeedlessDsL3R3OnlyInItsOwnLayouts) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string file = app + "/shared_prefs/keymap.xml", sc = app + "/owned";
    const std::string both = seedlessKey("s_4", 106) + seedlessKey("s_5", 107);
    const std::string hot = seedlessKey("s_1", 136) + seedlessKey("s_2", 132) + seedlessKey("s_3", 134);
    auto moves = [&](const std::string& body) {
        spit(app + "/shared_prefs/ctrl_layout.xml", std::string(kHead) + "<map>\n" + body + "</map>\n");
    };
    auto number = [](const char* name, const char* v) {
        return "    <float name=\"" + std::string(name) + "\" value=\"" + v + "\" />\n";
    };
    const std::string own = number("top_scale", "1.0") + number("top_offx", "0.0") + number("bot_scale", "1.0000001")
                            + number("bot_offy", "-0.0") + number("ext_scale", "0.5") + number("dpad_x", "0.2")
                            + number("dpad_scale", "1.4");   // its touch buttons and second display are no matter
    const struct {
        const char* what;
        std::string ctrl;
        bool bound;
    } steps[] = {
        {"Stacked Big + Little on the Cube", number("top_scale", "2.0") + number("top_offx", "0.5") + number("top_offy", "-0.125")
                                                 + number("bot_scale", "0.6666667"), false},
        {"the app's own layout", own, true},
        {"Stacked at 4:3: places alone", number("top_scale", "1.0") + number("top_offx", "0.25") + number("top_offy", "-0.25"), false},
        {"no settings", "", true},
        {"the bottom screen alone", number("bot_offy", "0.375"), false},
        {"an older file: one move for both", number("screen_scale", "1.2"), false},
        {"the app's own again", own, true},
    };
    nanoowned::testOwnedFiles().erase(sc);
    for (const auto& s : steps) {
        SCOPED_TRACE(s.what);
        moves(s.ctrl);
        for (int again = 0; again < 2; again++) {   // a second run changes nothing
            provision("seedlessds", kSeedlessKeys, file, state(sc, false));
            const std::string t = slurp(file);
            EXPECT_EQ(s.bound, t.find(both) != std::string::npos);
            EXPECT_TRUE(s.bound || (t.find("s_4") == std::string::npos && t.find("s_5") == std::string::npos));
            EXPECT_NE(t.find(hot), std::string::npos);   // the hotkeys do not depend on it
        }
        // The combo on the sticks has the last word.
        provision("seedlessds", kSeedlessKeys, file, state(sc, true));
        EXPECT_EQ(slurp(file).find("s_4"), std::string::npos);
        provision("seedlessds", kSeedlessKeys, file, state(sc, false));
    }
    // The user's own binds of the same keys stay with the moves.
    nanoowned::testOwnedFiles().erase(sc);
    const std::string mine = std::string(kHead) + "<map>\n" + hot + seedlessKey("s_4", 106) + seedlessKey("s_8", 107) + "</map>\n";
    spit(file, mine);
    moves(number("top_scale", "2.0"));
    provision("seedlessds", kSeedlessKeys, file, state(sc, false));
    EXPECT_EQ(mine, slurp(file));
    nanoowned::testOwnedFiles().erase(sc);
}

// With the combo already L3 + R3 before Nano ever bound them: nothing bound.
TEST(Provision, L3R3NotBoundWhileTheComboIsOnTheSticks) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/controller_config.json";
    melonMarked(app);
    spit(file, melonFile());
    provision("watermelonds", kMelonControls, file, state(app + "/owned", true));
    EXPECT_EQ(melonBind(slurp(file), "SWAP_SCREENS"), "");
    EXPECT_EQ(melonBind(slurp(file), "QUICK_SAVE"), "key:132");
    const char* def = getenv("THIMSY_AZAHAR_INI");
    ASSERT_TRUE(def && *def);
    const std::string ini = app + "/config.ini";
    spit(ini, slurp(def));
    provision("azahar", kAzaharRule, ini, state(app + "/owned", true));
    EXPECT_EQ(iniValue(slurp(ini), "hotkey_swap"), "");
    EXPECT_EQ(iniValue(slurp(ini), "hotkey_quicksave"), "engine:gamepad,code:132");
}

TEST(Provision, AzaharL3SwapsR3Cycles) {
    const char* def = getenv("THIMSY_AZAHAR_INI");
    ASSERT_TRUE(def && *def);
    const std::string defaults = slurp(def);
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/config.ini";
    const std::string sc = app + "/owned";
    spit(file, defaults);
    provision("azahar", kAzaharRule, file, state(sc, false));
    std::string t = slurp(file);
    EXPECT_EQ(iniValue(t, "hotkey_swap"), "engine:gamepad,code:106");
    EXPECT_EQ(iniValue(t, "hotkey_cycle_layout"), "engine:gamepad,code:107");
    // The combo becomes L3 + R3: Nano's two come off (left empty, as Azahar writes an unbound key).
    provision("azahar", kAzaharRule, file, state(sc, true));
    t = slurp(file);
    EXPECT_EQ(iniValue(t, "hotkey_swap"), "");
    EXPECT_EQ(iniValue(t, "hotkey_cycle_layout"), "");
    EXPECT_EQ(iniValue(t, "hotkey_quicksave"), "engine:gamepad,code:132");
    // Back: bound again.
    provision("azahar", kAzaharRule, file, state(sc, false));
    EXPECT_EQ(iniValue(slurp(file), "hotkey_swap"), "engine:gamepad,code:106");
    // The user rebinds Cycle Layout to L2: theirs, the combo leaves it.
    t = slurp(file);
    t.replace(t.find("hotkey_cycle_layout = engine:gamepad,code:107"), 45, "hotkey_cycle_layout = engine:gamepad,code:104");
    spit(file, t);
    provision("azahar", kAzaharRule, file, state(sc, true));
    EXPECT_EQ(iniValue(slurp(file), "hotkey_cycle_layout"), "engine:gamepad,code:104");
    EXPECT_EQ(iniValue(slurp(file), "hotkey_swap"), "");
}

// "freeKey": L3 or R3 already on a 3DS button (or another hotkey) of the user's: that key stays unbound.
TEST(Provision, AzaharL3R3OnlyOnFreeButtons) {
    const char* def = getenv("THIMSY_AZAHAR_INI");
    ASSERT_TRUE(def && *def);
    std::string defaults = slurp(def);
    const std::string from = "\nbutton_home =\n";
    ASSERT_NE(defaults.find(from), std::string::npos);
    defaults.replace(defaults.find(from), from.size(), "\nbutton_home = engine:gamepad,code:106\n");
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/config.ini";
    spit(file, defaults);
    provision("azahar", kAzaharRule, file, state(app + "/owned", false));
    const std::string t = slurp(file);
    EXPECT_EQ(iniValue(t, "hotkey_swap"), "");   // L3 is Home: left unbound
    EXPECT_EQ(iniValue(t, "hotkey_cycle_layout"), "engine:gamepad,code:107");
    EXPECT_EQ(iniValue(t, "button_home"), "engine:gamepad,code:106");
}

// A button the user later gives to one of their own controls (review53 dslayout53): Nano's L3/R3 bind on
// it comes off at the next provisioning run, and comes back when the button is free again.
TEST(Provision, WatermelonDsL3R3OffWhenTheUserLaterUsesTheKey) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/controller_config.json";
    const std::string sc = app + "/owned";
    spit(file, melonFile());
    provision("watermelonds", kMelonControls, file, state(sc, false));
    ASSERT_EQ(melonBind(slurp(file), "CYCLE_LAYOUT"), "key:107");
    // The user puts R3 on the DS's X as its second button.
    std::string t = slurp(file);
    const size_t end = t.rfind("]}");
    ASSERT_NE(end, std::string::npos);
    t.insert(end, ",{\"input\":\"X\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":99},"
                                    "\"altAssignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":107}}");
    spit(file, t);
    provision("watermelonds", kMelonControls, file, state(sc, false));
    t = slurp(file);
    EXPECT_EQ(melonBind(t, "CYCLE_LAYOUT"), "none");             // Nano's: off
    EXPECT_EQ(melonBind(t, "X", "altAssignment"), "key:107");    // the user's: kept
    EXPECT_EQ(melonBind(t, "SWAP_SCREENS"), "key:106");          // L3 still free: kept
    nanoowned::FileRecord rec;
    ASSERT_TRUE(nanoowned::fileRecord(sc, file + "#l3r3", &rec));
    EXPECT_EQ(rec.values.count("CYCLE_LAYOUT"), 0u);
    provision("watermelonds", kMelonControls, file, state(sc, false));
    EXPECT_EQ(slurp(file), t);   // stays off
    // The user's X goes back to one button: R3 is free, Cycle Layout bound again.
    const std::string alt = "\"altAssignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":107}";
    ASSERT_NE(t.find(alt), std::string::npos);
    t.replace(t.find(alt), alt.size(), "\"altAssignment\":{\"type\":\"none\"}");
    spit(file, t);
    provision("watermelonds", kMelonControls, file, state(sc, false));
    EXPECT_EQ(melonBind(slurp(file), "CYCLE_LAYOUT"), "key:107");
}

// A key in a chord of the user's, as the chord's key or the one held with it, is in use for L3/R3 too
// (merged with hkfirst53's chord-aware check, OWNER_DECISIONS_45.md dslayout53-9): never bound first,
// and Nano's bind comes off when the user later puts the key in a chord.
TEST(Provision, WatermelonDsL3R3ChordCountsAsInUse) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string sc = app + "/owned";
    // Before Nano: L3 held with another key on the DS's Y, R3 as the key of a chord on the DS's X.
    const std::string file = app + "/controller_config.json";
    spit(file, melonFile(",{\"input\":\"Y\",\"assignment\":{\"type\":\"chord\",\"deviceId\":null,\"keyCode\":100,"
                         "\"modifierKeyCode\":106},\"altAssignment\":{\"type\":\"none\"}},"
                         "{\"input\":\"X\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":99},"
                         "\"altAssignment\":{\"type\":\"chord\",\"deviceId\":null,\"keyCode\":107,\"modifierKeyCode\":104}}"));
    const std::string before = slurp(file);
    provision("watermelonds", kMelonControls, file, state(sc, false));
    EXPECT_EQ(slurp(file), before);   // both keys are the user's: nothing bound
    nanoowned::FileRecord rec;
    EXPECT_FALSE(nanoowned::fileRecord(sc, file + "#l3r3", &rec));
    // After Nano bound both: the user puts R3 as the held key of a chord on another input.
    const std::string later = app + "/later.json";
    spit(later, melonFile());
    provision("watermelonds", kMelonControls, later, state(sc, false));
    std::string t = slurp(later);
    ASSERT_EQ(melonBind(t, "CYCLE_LAYOUT"), "key:107");
    ASSERT_EQ(melonBind(t, "SWAP_SCREENS"), "key:106");
    const size_t end = t.rfind("]}");
    ASSERT_NE(end, std::string::npos);
    t.insert(end, ",{\"input\":\"X\",\"assignment\":{\"type\":\"chord\",\"deviceId\":null,\"keyCode\":108,"
                  "\"modifierKeyCode\":107},\"altAssignment\":{\"type\":\"none\"}}");
    spit(later, t);
    provision("watermelonds", kMelonControls, later, state(sc, false));
    t = slurp(later);
    EXPECT_EQ(melonBind(t, "CYCLE_LAYOUT"), "none");    // Nano's: off
    EXPECT_EQ(melonBind(t, "X"), "chord");              // the user's: kept
    EXPECT_EQ(melonBind(t, "SWAP_SCREENS"), "key:106");   // L3 still free: kept
    ASSERT_TRUE(nanoowned::fileRecord(sc, later + "#l3r3", &rec));
    EXPECT_EQ(rec.values.count("CYCLE_LAYOUT"), 0u);
    EXPECT_EQ(rec.values["SWAP_SCREENS"], "106");
    provision("watermelonds", kMelonControls, later, state(sc, false));
    EXPECT_EQ(slurp(later), t);   // stays off
}

TEST(Provision, AzaharL3R3OffWhenTheUserLaterUsesTheButton) {
    const char* def = getenv("THIMSY_AZAHAR_INI");
    ASSERT_TRUE(def && *def);
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/config.ini";
    const std::string sc = app + "/owned";
    spit(file, slurp(def));
    provision("azahar", kAzaharRule, file, state(sc, false));
    std::string t = slurp(file);
    ASSERT_EQ(iniValue(t, "hotkey_swap"), "engine:gamepad,code:106");
    // The user maps the 3DS Home button to L3 in Azahar.
    const std::string from = "\nbutton_home =\n";
    ASSERT_NE(t.find(from), std::string::npos);
    t.replace(t.find(from), from.size(), "\nbutton_home = engine:gamepad,code:106\n");
    spit(file, t);
    provision("azahar", kAzaharRule, file, state(sc, false));
    t = slurp(file);
    EXPECT_EQ(iniValue(t, "hotkey_swap"), "");                                   // Nano's: off
    EXPECT_EQ(iniValue(t, "button_home"), "engine:gamepad,code:106");            // the user's
    EXPECT_EQ(iniValue(t, "hotkey_cycle_layout"), "engine:gamepad,code:107");    // R3 free: kept
    provision("azahar", kAzaharRule, file, state(sc, false));
    EXPECT_EQ(slurp(file), t);
    // Home moves off L3: Swap Screens comes back.
    t.replace(t.find("button_home = engine:gamepad,code:106"), 37, "button_home =");
    spit(file, t);
    provision("azahar", kAzaharRule, file, state(sc, false));
    EXPECT_EQ(iniValue(slurp(file), "hotkey_swap"), "engine:gamepad,code:106");
}

// ---- owner54-6: sharp-bilinear-simple set once in the emulators that have shaders ("once" rules).

namespace {

const char kYaba[] = "/data/data/org.devmiyax.yabasanshioro2/shared_prefs/org.devmiyax.yabasanshioro2_preferences.xml";
const char kYabaShader[] = "/storage/emulated/0/GammaShader/thimsy/sharp-bilinear-simple.glslp";

// The value of <string name="key"> in a SharedPreferences file, "" when not there.
std::string prefString(const std::string& t, const std::string& key) {
    const std::string open = "<string name=\"" + key + "\">";
    const size_t a = t.find(open);
    if (a == std::string::npos) return "";
    const size_t b = t.find("</string>", a);
    return t.substr(a + open.size(), b - a - open.size());
}

// The shader the "requires" of the shader rules looks for, beside `local`.
void shaderBeside(const std::string& app, const char* name) {
    spit(app + "/" + name, "shaders = 1\n\nshader0 = shaders/sharp-bilinear-simple.glsl\nfilter_linear0 = true\n");
}

}  // namespace

TEST(Provision, YabaSanshiroGetsSharpBilinearOnceAndKeepsTheUsersPick) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/prefs.xml";
    const std::string sc = app + "/owned";
    spit(file, std::string(kHead) + "<map>\n    <string name=\"pref_filter\">0</string>\n</map>\n");
    // No shader in GammaShader yet: nothing is set (and nothing recorded).
    provision("yabasanshiro2", kYaba, file, state(sc, false));
    EXPECT_EQ(prefString(slurp(file), "pref_filter"), "0");
    shaderBeside(app, "sharp-bilinear-simple.glslp");
    // The shader rule, and (padmerge56 15.9) the two player rules: player 1's descriptor once and
    // player 2's where it is still the default. Three rules write into this file.
    EXPECT_EQ(provision("yabasanshiro2", kYaba, file, state(sc, false)), 3);
    std::string t = slurp(file);
    EXPECT_EQ(prefString(t, "pref_filter"), "7");
    EXPECT_EQ(prefString(t, "pref_custom_shader"), kYabaShader);
    EXPECT_NE(prefString(t, "pref_player1_inputdevice"), "");
    EXPECT_NE(prefString(t, "pref_player2_inputdevice"), "");
    nanoowned::FileRecord rec;
    ASSERT_TRUE(nanoowned::fileRecord(sc, file + "#once", &rec));
    EXPECT_EQ(rec.owner, "settings-once");
    // The user picks another filter: it stays, run after run.
    t.replace(t.find(">7<"), 3, ">2<");
    spit(file, t);
    provision("yabasanshiro2", kYaba, file, state(sc, false));
    provision("yabasanshiro2", kYaba, file, state(sc, false));
    EXPECT_EQ(slurp(file), t);
    // A sidecar that cannot be written (here a folder in its place): nothing is set, so nothing is forced
    // again at the next run either.
    const std::string third = app + "/prefs3.xml";
    const std::string badSc = app + "/owned-dir";
    mkdir(badSc.c_str(), 0700);
    spit(third, std::string(kHead) + "<map>\n    <string name=\"pref_filter\">0</string>\n</map>\n");
    provision("yabasanshiro2", kYaba, third, state(badSc, false));
    EXPECT_EQ(prefString(slurp(third), "pref_filter"), "0");
    // With no sidecar to record it in, a "once" rule sets nothing.
    const std::string other = app + "/prefs2.xml";
    spit(other, std::string(kHead) + "<map>\n</map>\n");
    provision("yabasanshiro2", kYaba, other, nanohotkeys::ProvisionState());
    EXPECT_EQ(prefString(slurp(other), "pref_filter"), "");
}

TEST(Provision, PpssppSharpBilinearUpscalerOnceAndOffStaysOff) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/ppsspp.ini";
    const std::string sc = app + "/owned";
    spit(file, "[Graphics]\nExternalDisplay = 1\n[PostShaderList]\nPostShader1 = Vignette\n");
    provision("ppsspp", "${sdcard}/PSP/SYSTEM/ppsspp.ini", file, state(sc, false));
    std::string t = slurp(file);
    EXPECT_NE(t.find("[PostShaderList]\nPostShader1 = UpscaleSharpBilinear\n"), std::string::npos) << t;
    // PPSSPP removes the key when the shader is turned off: Nano does not put it back.
    t.replace(t.find("PostShader1 = UpscaleSharpBilinear\n"), 35, "");
    spit(file, t);
    provision("ppsspp", "${sdcard}/PSP/SYSTEM/ppsspp.ini", file, state(sc, false));
    EXPECT_EQ(slurp(file), t);
}

// bmapsize56: a settings file past 1 MB (PPSSPP's recent list with long paths here; Azahar's
// SharedPreferences hold its whole game list) is still an app's settings file: provisioned, the rest
// kept as it was. One past Nano's settings limit (appdef::kMaxSettingsFile, 16 MB) is left alone.
TEST(Provision, SettingsFilePastOneMegabyteIsProvisioned) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/ppsspp.ini";
    const std::string sc = app + "/owned";
    std::string recent = "[Recent]\n";
    for (int i = 0; recent.size() <= (1u << 20) + 4096; i++)
        recent += "FileName" + std::to_string(i) + " = /storage/1234-ABCD/Roms/PSP/" + std::string(4000, 'g') + ".iso\n";
    spit(file, "[Graphics]\nExternalDisplay = 1\n" + recent);
    provision("ppsspp", "${sdcard}/PSP/SYSTEM/ppsspp.ini", file, state(sc, false));
    const std::string t = slurp(file);
    EXPECT_NE(t.find("[PostShaderList]\nPostShader1 = UpscaleSharpBilinear\n"), std::string::npos);
    EXPECT_NE(t.find(recent), std::string::npos);   // the recent list as it was
    // Past the limit: not read, not written.
    const std::string big = app + "/big/ppsspp.ini";
    mkdir((app + "/big").c_str(), 0755);
    spit(big, "");
    ASSERT_EQ(0, truncate(big.c_str(), (off_t)(16u << 20) + 1));
    provision("ppsspp", "${sdcard}/PSP/SYSTEM/ppsspp.ini", big, state(app + "/big/owned", false));
    struct stat st;
    ASSERT_EQ(0, stat(big.c_str(), &st));
    EXPECT_EQ((off_t)(16u << 20) + 1, st.st_size);
}

// bmapsize56 review: Azahar's SharedPreferences (its user folder, for ${azahar} and the trigger pins)
// are read as provisioning reads a settings file, not with no bound and through any link: a file past
// 1 MB (its game list) is read whole; past 16 MB, a link at the file or on its way, a folder or a FIFO
// there, or nothing there, gives nothing.
TEST(Provision, AppSettingsReadIsBoundedAndFollowsNoLink) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    mkdir((app + "/shared_prefs").c_str(), 0755);
    const std::string prefs = app + "/shared_prefs/org.azahar_emu.azahar_preferences.xml";
    std::string games = "<map>\n    <set name=\"Games\">\n";
    while (games.size() <= (1u << 20) + 4096) games += "        <string>" + std::string(9400, 'A') + "</string>\n";
    const std::string text = games + "    </set>\n    <string name=\"CITRA_DIRECTORY\">content://x</string>\n</map>\n";
    spit(prefs, text);
    std::string out = "stale";
    ASSERT_TRUE(nanohotkeys::readSettingsFile(prefs, &out));
    EXPECT_EQ(text, out);
    // A link at the file, even to a readable one: nothing read.
    const std::string atLink = app + "/shared_prefs/linked.xml";
    ASSERT_EQ(0, symlink(prefs.c_str(), atLink.c_str()));
    out = "stale";
    EXPECT_FALSE(nanohotkeys::readSettingsFile(atLink, &out));
    EXPECT_EQ("", out);
    // A link on the way (the app's folder replaced by one): nothing read.
    ASSERT_EQ(0, symlink((app + "/shared_prefs").c_str(), (app + "/via").c_str()));
    EXPECT_FALSE(nanohotkeys::readSettingsFile(app + "/via/org.azahar_emu.azahar_preferences.xml", &out));
    // A folder, a FIFO (never waited on) or nothing at the path.
    mkdir((app + "/shared_prefs/dir.xml").c_str(), 0755);
    EXPECT_FALSE(nanohotkeys::readSettingsFile(app + "/shared_prefs/dir.xml", &out));
    ASSERT_EQ(0, mkfifo((app + "/shared_prefs/fifo.xml").c_str(), 0644));
    EXPECT_FALSE(nanohotkeys::readSettingsFile(app + "/shared_prefs/fifo.xml", &out));
    EXPECT_FALSE(nanohotkeys::readSettingsFile(app + "/shared_prefs/none.xml", &out));
    // Past Nano's settings limit (appdef::kMaxSettingsFile): not read.
    ASSERT_EQ(0, truncate(prefs.c_str(), (off_t)(16u << 20) + 1));
    out = "stale";
    EXPECT_FALSE(nanohotkeys::readSettingsFile(prefs, &out));
    EXPECT_EQ("", out);
    ASSERT_EQ(0, truncate(prefs.c_str(), (off_t)(16u << 20)));
    EXPECT_TRUE(nanohotkeys::readSettingsFile(prefs, &out));
    EXPECT_EQ((size_t)(16u << 20), out.size());
}

TEST(Provision, DolphinSharpBilinearResamplingOnce) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/GFX.ini";
    const std::string sc = app + "/owned";
    spit(file, "[Settings]\nDriverLibName = libvulkan_malisx2.so\n");
    provision("dolphin", "${sdcard}/Android/data/org.dolphinemu.dolphinemu/files/Config/GFX.ini", file, state(sc, false));
    EXPECT_EQ(slurp(file), "[Settings]\nDriverLibName = libvulkan_malisx2.so\n[Enhancements]\nOutputResampling = 5\n");
    // Default picked again (Dolphin drops the key): it stays.
    spit(file, "[Settings]\nDriverLibName = libvulkan_malisx2.so\n[Enhancements]\n");
    provision("dolphin", "${sdcard}/Android/data/org.dolphinemu.dolphinemu/files/Config/GFX.ini", file, state(sc, false));
    EXPECT_EQ(slurp(file), "[Settings]\nDriverLibName = libvulkan_malisx2.so\n[Enhancements]\n");
}

TEST(Provision, Joey64SharpPixelsOnceInItsVideoFile) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string sc = app + "/owned";
    // Never opened its Video settings: the file is made (its folder too) with the shader.
    const std::string file = app + "/video/all.json";
    provision("joey64", "/data/data/com.joeysretro.joey64/files/video/all.json", file, state(sc, false));
    njson::Value v;
    ASSERT_TRUE(njson::parse(slurp(file), &v)) << slurp(file);
    EXPECT_EQ(v.getString("shader"), "sharp");
    // The user's pick stays; the other settings are kept.
    spit(file, "{\"shader\": \"none\", \"aspect\": \"stretch\"}\n");
    provision("joey64", "/data/data/com.joeysretro.joey64/files/video/all.json", file, state(sc, false));
    ASSERT_TRUE(njson::parse(slurp(file), &v));
    EXPECT_EQ(v.getString("shader"), "none");
    // The file gone (a Clear Data, or storage not mounted yet at boot): never set again, so a missing file
    // can never force it over the user's pick (review round 3).
    unlink(file.c_str());
    provision("joey64", "/data/data/com.joeysretro.joey64/files/video/all.json", file, state(sc, false));
    EXPECT_FALSE(exists(file));
    // A file that is not JSON is left alone.
    const std::string other = app + "/video/bad.json";
    spit(other, "not json");
    provision("joey64", "/data/data/com.joeysretro.joey64/files/video/all.json", other, state(sc, false));
    EXPECT_EQ(slurp(other), "not json");
}

TEST(Provision, RetroArchGlobalPresetsMadeOnceAndShadersOn) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string sc = app + "/owned";
    shaderBeside(app, "sharp-bilinear-simple.slangp");
    shaderBeside(app, "sharp-bilinear-simple.glslp");
    const std::string slangp = app + "/global.slangp";
    provision("retroarch", "${sdcard}/RetroArch/config/global.slangp", slangp, state(sc, false));
    EXPECT_EQ(slurp(slangp),
              "#reference \"/storage/emulated/0/GammaShader/thimsy/sharp-bilinear-simple.slangp\"\n");
    // Removed in RetroArch (it deletes the file): not made again.
    unlink(slangp.c_str());
    provision("retroarch", "${sdcard}/RetroArch/config/global.slangp", slangp, state(sc, false));
    EXPECT_FALSE(exists(slangp));
    // The user's own global preset stays as it is.
    const std::string glslp = app + "/global.glslp";
    spit(glslp, "#reference \"mine.glslp\"\n");
    provision("retroarch", "${sdcard}/RetroArch/config/global.glslp", glslp, state(sc, false));
    EXPECT_EQ(slurp(glslp), "#reference \"mine.glslp\"\n");
    // Shaders on once in retroarch.cfg; turned off later, they stay off.
    const std::string cfg = app + "/retroarch.cfg";
    spit(cfg, "video_shader_enable = \"false\"\n");
    provision("retroarch", "${sdcard}/Android/data/com.retroarch.aarch64/files/retroarch.cfg", cfg, state(sc, false));
    EXPECT_NE(slurp(cfg).find("video_shader_enable = \"true\""), std::string::npos) << slurp(cfg);
    std::string t = slurp(cfg);
    t.replace(t.find("video_shader_enable = \"true\""), 28, "video_shader_enable = \"false\"");
    spit(cfg, t);
    provision("retroarch", "${sdcard}/Android/data/com.retroarch.aarch64/files/retroarch.cfg", cfg, state(sc, false));
    EXPECT_NE(slurp(cfg).find("video_shader_enable = \"false\""), std::string::npos);
}
