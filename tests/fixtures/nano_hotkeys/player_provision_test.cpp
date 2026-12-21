// padmerge56 provisioning engine (NanoHotkeys.cpp): onceIfDefault,
// ini_section, json_players, json_slots, ${flycast}/${ra_autoconfig}, and
// fail-closed unknown rules, run on the host with the shipped profiles'
// rules for tests/unit/test_padmerge56.py. THIMSY_HOTKEYS names the
// profiles' folder (mods/hotkeys), THIMSY_WORK a scratch folder.
#include <gtest/gtest.h>

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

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
std::string appFolder() {
    const char* work = getenv("THIMSY_WORK");
    std::string tmpl = std::string(work && *work ? work : "/tmp") + "/player-XXXXXX";
    const char* d = mkdtemp(&tmpl[0]);
    return d ? d : "";
}
njson::Value profile(const std::string& id) {
    const char* dir = getenv("THIMSY_HOTKEYS");
    njson::Value p;
    if (dir) njson::parse(slurp(std::string(dir) + "/" + id + ".json"), &p);
    return p;
}
// Rules of profile id matching format (and section when given), in order.
std::vector<njson::Value> rules(const std::string& id, const std::string& format,
                                const std::string& section = "") {
    std::vector<njson::Value> out;
    const njson::Value p = profile(id);
    const njson::Value* list = p.find("provision");
    for (const auto& r : list ? list->arr : std::vector<njson::Value>())
        if (r.getString("format") == format &&
            (section.empty() || r.getString("section") == section))
            out.push_back(r);
    return out;
}
nanohotkeys::ProvisionState state(const std::string& app) {
    nanohotkeys::ProvisionState st;
    st.sidecar = app + "/owned";
    return st;
}
const char kHead[] = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";
const char kD1[] = "13295b2d080291d8e751f037f844c0226cd17f35";
const char kD2[] = "63a73400230e9f5a500c46059b938258c80a3140";

}  // namespace

TEST(PlayerProvision, PathVariables) {
    EXPECT_EQ(nanohotkeys::expandProvisionPath("${sdcard}/RetroArch"),
              "/storage/emulated/0/RetroArch");
    EXPECT_EQ(nanohotkeys::expandProvisionPath("${flycast}/emu.cfg"),
              "/storage/emulated/0/Android/data/com.flycast.emulator/files/emu.cfg");
    EXPECT_EQ(nanohotkeys::expandProvisionPath("${ra_autoconfig}/android/Thimsy Player.cfg"),
              "/data/user/0/com.retroarch.aarch64/autoconfig/android/Thimsy Player.cfg");
    EXPECT_EQ(nanohotkeys::expandProvisionPath("${bogus}/x"), "");
    EXPECT_EQ(nanohotkeys::expandProvisionPath("${unclosed/x"), "");
    // Relocated Flycast home is honoured after expansion.
    nanohotkeys::MovedFolders moved;
    moved.flycastHome = "/storage/ABCD/emulator_config/flycast";
    EXPECT_EQ(nanohotkeys::relocatedFile(
                  nanohotkeys::expandProvisionPath("${flycast}/emu.cfg"), moved),
              "/storage/ABCD/emulator_config/flycast/emu.cfg");
}

TEST(PlayerProvision, RetroArchOnceIfDefault) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/retroarch.cfg";
    spit(file,
         "input_player1_reserved_device = \"\"\n"
         "input_player1_device_reservation_type = \"0\"\n"
         "input_player2_reserved_device = \"My Pad\"\n"
         "input_max_users = \"5\"\n"
         "android_input_disconnect_workaround = \"false\"\n");
    auto rs = rules("retroarch", "retroarch_cfg");
    const njson::Value* rule = nullptr;
    for (const auto& r : rs)
        if (r.getString("mode") == "onceIfDefault") rule = &r;
    ASSERT_TRUE(rule != nullptr);
    nanohotkeys::provisionFile(file, *rule, state(app));
    const std::string t = slurp(file);
    EXPECT_NE(t.find("input_player1_reserved_device = \"Thimsy Player 1\""), std::string::npos);
    EXPECT_NE(t.find("input_player2_reserved_device = \"My Pad\""), std::string::npos);  // user's
    EXPECT_NE(t.find("input_player8_reserved_device = \"Thimsy Player 8\""), std::string::npos);
    EXPECT_NE(t.find("input_max_users = \"8\""), std::string::npos);
    EXPECT_NE(t.find("android_input_disconnect_workaround = \"true\""), std::string::npos);
    // Recorded: a later user change is never written over.
    spit(file, "input_max_users = \"3\"\n");
    nanohotkeys::provisionFile(file, *rule, state(app));
    EXPECT_EQ(slurp(file), "input_max_users = \"3\"\n");
}

TEST(PlayerProvision, FlycastAndDolphinSections) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string emu = app + "/emu.cfg";
    spit(emu, "[input]\nmaple_13295b2d080291d8e751f037f844c0226cd17f35 = 3\n");
    auto fly = rules("flycast", "ini", "input");
    ASSERT_EQ(fly.size(), 1u);
    nanohotkeys::provisionFile(emu, fly[0], state(app));
    std::string t = slurp(emu);
    EXPECT_NE(t.find("maple_13295b2d080291d8e751f037f844c0226cd17f35 = 3"), std::string::npos);
    EXPECT_NE(t.find("maple_63a73400230e9f5a500c46059b938258c80a3140 = 1"), std::string::npos);
    EXPECT_NE(t.find("device4 = 0"), std::string::npos);

    const std::string gc = app + "/GCPadNew.ini";
    spit(gc, "[GCPad1]\nDevice = Android/0/Some Pad\nButtons/A = `Button B`\n");
    auto gc1 = rules("dolphin", "ini_section", "GCPad1");
    auto gc2 = rules("dolphin", "ini_section", "GCPad2");
    ASSERT_TRUE(!gc1.empty() && !gc2.empty());
    nanohotkeys::provisionFile(gc, gc1[0], state(app));
    t = slurp(gc);
    EXPECT_NE(t.find("Device = Android/0/Some Pad"), std::string::npos);  // user's section kept
    EXPECT_EQ(t.find("Thimsy Player 1"), std::string::npos);
    // GCPad2 settles independently of GCPad1 (namespaced records).
    nanohotkeys::provisionFile(gc, gc2[0], state(app));
    t = slurp(gc);
    EXPECT_NE(t.find("[GCPad2]"), std::string::npos);
    EXPECT_NE(t.find("Device = Android/2/Thimsy Player 2"), std::string::npos);
    EXPECT_NE(t.find("Rumble/Motor = `Motor 0`"), std::string::npos);
    // Dolphin's own default section (Device + the LoadDefaults rumble a
    // used install saves) is replaced, GCPad1 keeping that rumble.
    const std::string gc1file = app + "/GCPad1.ini";
    spit(gc1file, "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\n"
                  "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n");
    nanohotkeys::provisionFile(gc1file, gc1[0], state(app));
    t = slurp(gc1file);
    EXPECT_NE(t.find("Device = Android/1/Thimsy Player 1"), std::string::npos);
    EXPECT_NE(t.find("Buttons/A = `Button A`"), std::string::npos);
    EXPECT_NE(t.find("Rumble/Motor = `Android/0/Device Sensors:Motor 0`"), std::string::npos);
    // The same default section for GCPad2 gets the slot's own motor.
    const std::string gc2file = app + "/GCPad2.ini";
    spit(gc2file, "[GCPad2]\nDevice = Android/1/Xbox Wireless Controller\n"
                  "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n");
    nanohotkeys::provisionFile(gc2file, gc2[0], state(app));
    t = slurp(gc2file);
    EXPECT_NE(t.find("Device = Android/2/Thimsy Player 2"), std::string::npos);
    EXPECT_NE(t.find("Rumble/Motor = `Motor 0`"), std::string::npos);
    // A rumble the user chose is theirs: recorded, section left alone.
    const std::string gc4file = app + "/GCPad4.ini";
    const std::string gc4text = "[GCPad4]\nDevice = Android/0/Mine\nRumble/Motor = `Motor 1`\n";
    spit(gc4file, gc4text);
    auto gc4 = rules("dolphin", "ini_section", "GCPad4");
    nanohotkeys::provisionFile(gc4file, gc4[0], state(app));
    EXPECT_EQ(slurp(gc4file), gc4text);
    // A Wii Remote still None (Source 0) with the default rumble is
    // written; a Real Wii Remote choice (Source 2) stands.
    const std::string wm2file = app + "/Wiimote2.ini";
    spit(wm2file, "[Wiimote2]\nSource = 0\nDevice = Android/1/Xbox Wireless Controller\n"
                  "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n");
    auto wm2 = rules("dolphin", "ini_section", "Wiimote2");
    nanohotkeys::provisionFile(wm2file, wm2[0], state(app));
    t = slurp(wm2file);
    EXPECT_NE(t.find("Source = 1"), std::string::npos);
    EXPECT_NE(t.find("Device = Android/2/Thimsy Player 2"), std::string::npos);
    const std::string wm3file = app + "/Wiimote3.ini";
    const std::string wm3text = "[Wiimote3]\nSource = 2\nDevice = Android/0/Real\n";
    spit(wm3file, wm3text);
    auto wm3 = rules("dolphin", "ini_section", "Wiimote3");
    nanohotkeys::provisionFile(wm3file, wm3[0], state(app));
    EXPECT_EQ(slurp(wm3file), wm3text);
    // Device-only section is replaced.
    const std::string gc3 = app + "/GCPad3.ini";
    spit(gc3, "[GCPad3]\nDevice = Android/0/Old\n[Other]\nx = 1\n");
    auto g3 = rules("dolphin", "ini_section", "GCPad3");
    nanohotkeys::provisionFile(gc3, g3[0], state(app));
    t = slurp(gc3);
    EXPECT_NE(t.find("Device = Android/3/Thimsy Player 3"), std::string::npos);
    EXPECT_NE(t.find("[Other]"), std::string::npos);
}

TEST(PlayerProvision, XmlPlayers) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/shared_prefs").c_str(), 0771), 0);
    const std::string arms = app + "/shared_prefs/ARMSX2.xml";
    for (const auto& r : rules("armsx2", "xml_prefs"))
        if (r.getString("mode") == "onceIfDefault")
            nanohotkeys::provisionFile(arms, r, state(app));
    std::string t = slurp(arms);
    EXPECT_NE(t.find("pad_router_pinned"), std::string::npos);
    EXPECT_NE(t.find(kD1), std::string::npos);
    EXPECT_NE(t.find("pad_router_all_p1"), std::string::npos);
    // A user's pin map stands (fresh sidecar folder).
    const std::string app2 = appFolder();
    const std::string arms2 = app2 + "/ARMSX2.xml";
    spit(arms2, std::string(kHead) +
                    "<map>\n    <string name=\"pad_router_pinned\">{\"mine\":0}</string>\n</map>\n");
    for (const auto& r : rules("armsx2", "xml_prefs"))
        if (r.getString("mode") == "onceIfDefault" && r.find("values")->find("pad_router_pinned"))
            nanohotkeys::provisionFile(arms2, r, state(app2));
    EXPECT_NE(slurp(arms2).find("mine"), std::string::npos);

    const std::string m64 = app + "/m64.xml";
    spit(m64, std::string(kHead) + "<map>\n</map>\n");
    for (const auto& r : rules("mupen64plus-fz", "xml_prefs"))
        if (r.getString("mode") == "onceIfDefault")
            nanohotkeys::provisionFile(m64, r, state(app));
    t = slurp(m64);
    EXPECT_NE(t.find(std::string("1$") + kD1), std::string::npos);
    EXPECT_NE(t.find("controllerProfile4"), std::string::npos);
    EXPECT_NE(t.find("inputShareController"), std::string::npos);

    // YabaSanshiro 2 player 1 is "once", not "set": it overrides the
    // app's arbitrary first-run pick, and a later user re-pick stands.
    const std::string yaba = app + "/yaba.xml";
    spit(yaba, std::string(kHead) +
                   "<map>\n    <string name=\"pref_player1_inputdevice\">arbitrary</string>\n</map>\n");
    for (const auto& r : rules("yabasanshiro2", "xml_prefs"))
        if (r.getString("mode") == "once" || r.getString("mode") == "onceIfDefault")
            nanohotkeys::provisionFile(yaba, r, state(app));
    t = slurp(yaba);
    EXPECT_NE(t.find(kD1), std::string::npos);
    EXPECT_NE(t.find(kD2), std::string::npos);
    EXPECT_EQ(t.find("arbitrary"), std::string::npos);
    spit(yaba, std::string(kHead) +
                   "<map>\n    <string name=\"pref_player1_inputdevice\">mine</string>\n</map>\n");
    for (const auto& r : rules("yabasanshiro2", "xml_prefs"))
        if (r.getString("mode") == "once" || r.getString("mode") == "onceIfDefault")
            nanohotkeys::provisionFile(yaba, r, state(app));
    EXPECT_NE(slurp(yaba).find("mine"), std::string::npos);
}

TEST(PlayerProvision, JsonPlayersAndSlots) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string all = app + "/all.json";
    spit(all,
         "{\"version\":1,\"players\":["
         "{\"device\":{\"kind\":\"builtin\"},\"buttons\":{\"A\":\"k96\"},\"stick\":\"LeftStick\"},"
         "{\"device\":{\"kind\":\"none\"},\"buttons\":{}},"
         "{\"device\":{\"kind\":\"pad\",\"descriptor\":\"userpad\",\"name\":\"Mine\"}},"
         "{\"device\":{\"kind\":\"none\"}}],\"extra\":true}");
    auto jp = rules("joey64", "json_players");
    ASSERT_EQ(jp.size(), 1u);
    nanohotkeys::provisionFile(all, jp[0], state(app));
    njson::Value root;
    ASSERT_TRUE(njson::parse(slurp(all), &root));
    const njson::Value* players = root.find("players");
    ASSERT_TRUE(players && players->arr.size() == 4);
    EXPECT_EQ(players->arr[0].find("device")->getString("descriptor"), kD1);
    EXPECT_EQ(players->arr[0].find("buttons")->getString("A"), "k96");  // preserved
    // The rest of the map and the stick are filled in around it.
    EXPECT_EQ(players->arr[0].find("buttons")->getString("B"), "k99");
    EXPECT_EQ(players->arr[0].find("buttons")->getString("CRight"), "a11+");
    EXPECT_EQ(players->arr[0].getString("stick"), "LeftStick");
    EXPECT_EQ(players->arr[1].find("device")->getString("descriptor"), kD2);
    // An empty buttons object gets the whole map.
    EXPECT_EQ(players->arr[1].find("buttons")->getString("A"), "k96");
    EXPECT_EQ(players->arr[1].getString("stick"), "LeftStick");
    // The user's own pad is not given a map it never named.
    EXPECT_TRUE(players->arr[2].find("buttons") == nullptr);
    EXPECT_EQ(players->arr[2].find("device")->getString("descriptor"), "userpad");
    EXPECT_TRUE(root.find("extra") && root.find("extra")->b);
    // Fewer than four players: the appended ones are complete entries,
    // device, full button map and stick, not device-only.
    const std::string app3 = appFolder();
    const std::string shortAll = app3 + "/all.json";
    spit(shortAll, "{\"version\":1,\"players\":[{\"device\":{\"kind\":\"builtin\"},"
                   "\"buttons\":{\"A\":\"\",\"B\":\"k100\"},\"stick\":\"RightStick\"}]}");
    nanohotkeys::provisionFile(shortAll, jp[0], state(app3));
    ASSERT_TRUE(njson::parse(slurp(shortAll), &root));
    players = root.find("players");
    ASSERT_TRUE(players && players->arr.size() == 4);
    EXPECT_EQ(players->arr[0].find("buttons")->getString("A"), "");  // cleared stays cleared
    EXPECT_EQ(players->arr[0].find("buttons")->getString("B"), "k100");
    EXPECT_EQ(players->arr[0].getString("stick"), "RightStick");
    for (size_t i = 1; i < 4; i++) {
        EXPECT_TRUE(players->arr[i].find("device") != nullptr);
        EXPECT_EQ(players->arr[i].find("buttons")->getString("A"), "k96");
        EXPECT_EQ(players->arr[i].find("buttons")->getString("Z"), "k104");
        EXPECT_EQ(players->arr[i].getString("stick"), "LeftStick");
    }
    // Missing all.json is not invented.
    const std::string missing = app + "/controls/all.json";
    nanohotkeys::provisionFile(missing, jp[0], state(app));
    EXPECT_FALSE(exists(missing));
    EXPECT_FALSE(exists(app + "/controls"));

    const std::string conn = app + "/connecting.json";
    spit(conn, "{\"ask\":\"Every\"}");
    for (const auto& r : rules("joey64", "json_keys"))
        if (r.getString("mode") == "onceIfDefault")
            nanohotkeys::provisionFile(conn, r, state(app));
    EXPECT_NE(slurp(conn).find("Never"), std::string::npos);

    const std::string hakux = app + "/controllers.json";
    spit(hakux,
         "{\"slots\":[{\"mode\":\"auto\"},{\"mode\":\"off\"},"
         "{\"mode\":\"device\",\"key\":\"u:mine\",\"name\":\"Mine\"},{\"mode\":\"auto\"}]}");
    auto js = rules("hakux", "json_slots");
    ASSERT_EQ(js.size(), 1u);
    nanohotkeys::provisionFile(hakux, js[0], state(app));
    ASSERT_TRUE(njson::parse(slurp(hakux), &root));
    const njson::Value* slots = root.find("slots");
    ASSERT_TRUE(slots && slots->arr.size() == 4);
    EXPECT_EQ(slots->arr[0].getString("key"), std::string("u:") + kD1);
    EXPECT_EQ(slots->arr[1].getString("mode"), "off");
    EXPECT_EQ(slots->arr[2].getString("key"), "u:mine");
    EXPECT_NE(slots->arr[3].getString("name").find("Player 4"), std::string::npos);
    // Missing file: the complete template is made, then recorded.
    const std::string app2 = appFolder();
    ASSERT_EQ(mkdir((app2 + "/files").c_str(), 0771), 0);
    const std::string made = app2 + "/files/controllers.json";
    nanohotkeys::provisionFile(made, js[0], state(app2));
    EXPECT_TRUE(exists(made));
    EXPECT_NE(slurp(made).find(kD1), std::string::npos);
}

TEST(PlayerProvision, UnknownRulesFailClosed) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    for (const char* text :
         {"{\"file\":\"/data/data/x/f.ini\",\"format\":\"ini\",\"mode\":\"bogus\","
          "\"template\":\"[x]\\n\",\"mkdir\":true,\"values\":{\"a\":\"1\"}}",
          "{\"file\":\"/data/data/x/f.ini\",\"format\":\"bogus\",\"mode\":\"add\","
          "\"template\":\"[x]\\n\",\"mkdir\":true,\"values\":{\"a\":\"1\"}}",
          "{\"file\":\"${bogus}/f.ini\",\"format\":\"ini\",\"mode\":\"add\","
          "\"template\":\"[x]\\n\",\"mkdir\":true,\"values\":{\"a\":\"1\"}}",
          "{\"file\":\"/data/data/x/f.ini\",\"format\":\"ini\",\"mode\":\"onceIfDefault\","
          "\"template\":\"[x]\\n\",\"mkdir\":true,\"values\":{\"a\":\"1\"}}",
          "{\"file\":\"/data/data/x/f.json\",\"format\":\"json_players\","
          "\"mode\":\"onceIfDefault\",\"template\":\"{}\\n\",\"mkdir\":true,"
          "\"players\":[{\"descriptor\":\"d\",\"name\":\"n\"}]}"}) {
        njson::Value rule;
        ASSERT_TRUE(njson::parse(text, &rule));
        const std::string target = app + "/sub/f.ini";
        nanohotkeys::provisionFile(target, rule, state(app));
        EXPECT_FALSE(exists(target)) << text;
        EXPECT_FALSE(exists(app + "/sub")) << text;
    }
    // No sidecar: onceIfDefault writes nothing.
    const std::string file = app + "/ra.cfg";
    spit(file, "input_max_users = \"5\"\n");
    auto rs = rules("retroarch", "retroarch_cfg");
    for (const auto& r : rs)
        if (r.getString("mode") == "onceIfDefault")
            nanohotkeys::provisionFile(file, r, nanohotkeys::ProvisionState());
    EXPECT_EQ(slurp(file), "input_max_users = \"5\"\n");
}

TEST(PlayerProvision, ControllerEnableOffGatesPlayerRules) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    nanohotkeys::ProvisionState off = state(app);
    off.controllerEnable = false;
    // A player rule writes and records nothing while off...
    const std::string gc = app + "/GCPadNew.ini";
    spit(gc, "[GCPad1]\nDevice = Android/0/Some Pad\n"
             "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n");
    auto gc1 = rules("dolphin", "ini_section", "GCPad1");
    ASSERT_TRUE(!gc1.empty());
    nanohotkeys::provisionFile(gc, gc1[0], off);
    EXPECT_EQ(slurp(gc).find("Thimsy Player 1"), std::string::npos);
    const std::string yaba = app + "/yaba.xml";
    spit(yaba, std::string(kHead) + "<map>\n</map>\n");
    for (const auto& r : rules("yabasanshiro2", "xml_prefs"))
        nanohotkeys::provisionFile(yaba, r, off);
    EXPECT_EQ(slurp(yaba).find(kD1), std::string::npos);
    const std::string all = app + "/all.json";
    spit(all, "{\"version\":1,\"players\":[]}");
    auto jp = rules("joey64", "json_players");
    nanohotkeys::provisionFile(all, jp[0], off);
    EXPECT_EQ(slurp(all), "{\"version\":1,\"players\":[]}");
    // ...and a non-player rule still runs.
    const std::string gfx = app + "/GFX.ini";
    spit(gfx, "[Enhancements]\n");
    for (const auto& r : rules("dolphin", "ini", "Enhancements"))
        nanohotkeys::provisionFile(gfx, r, off);
    EXPECT_NE(slurp(gfx).find("OutputResampling"), std::string::npos);
    // Turning Controller Enable on provisions the same rules with the
    // same sidecar: nothing was recorded while off.
    nanohotkeys::provisionFile(gc, gc1[0], state(app));
    EXPECT_NE(slurp(gc).find("Thimsy Player 1"), std::string::npos);
    for (const auto& r : rules("yabasanshiro2", "xml_prefs"))
        if (r.getString("mode") == "once" || r.getString("mode") == "onceIfDefault")
            nanohotkeys::provisionFile(yaba, r, state(app));
    EXPECT_NE(slurp(yaba).find(kD1), std::string::npos);
    nanohotkeys::provisionFile(all, jp[0], state(app));
    EXPECT_NE(slurp(all).find(kD1), std::string::npos);
}
