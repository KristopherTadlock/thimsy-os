// padmerge56 provisioning engine (NanoHotkeys.cpp): onceIfDefault,
// ini_section, json_players, json_slots, ${flycast}/${ra_autoconfig}, and
// fail-closed unknown rules, run on the host with the shipped profiles'
// rules for tests/unit/test_padmerge56.py. THIMSY_HOTKEYS names the
// profiles' folder (mods/hotkeys), THIMSY_WORK a scratch folder.
#include <algorithm>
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
    // /data/data, never /data/user/0: that one is a symlink on Android and openTarget walks with O_NOFOLLOW
    // (padmerge56 review 3, PE-1).
    EXPECT_EQ(nanohotkeys::expandProvisionPath("${ra_autoconfig}/android/Thimsy Player.cfg"),
              "/data/data/com.retroarch.aarch64/autoconfig/android/Thimsy Player.cfg");
    EXPECT_EQ(nanohotkeys::expandProvisionPath("${bogus}/x"), "");
    EXPECT_EQ(nanohotkeys::expandProvisionPath("${unclosed/x"), "");
    // Relocated Flycast home is honoured after expansion.
    nanohotkeys::MovedFolders moved;
    moved.flycastHome = "/storage/ABCD/emulator_config/flycast";
    EXPECT_EQ(nanohotkeys::relocatedFile(
                  nanohotkeys::expandProvisionPath("${flycast}/emu.cfg"), moved),
              "/storage/ABCD/emulator_config/flycast/emu.cfg");
}

// The Cube, test 57: Move Emulator Files makes Dolphin's Config folder itself a link to the card. The steps
// that take the folder (slots56, the trigger pins) must get the card's folder, not the link.
TEST(PlayerProvision, AMovedDolphinFolderIsTheCardsFolder) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string card = app + "/card", files = app + "/files";
    for (const std::string& d : {card, card + "/Config", files}) ASSERT_EQ(mkdir(d.c_str(), 0700), 0);
    ASSERT_EQ(symlink((card + "/Config").c_str(), (files + "/Config").c_str()), 0);
    ASSERT_EQ(symlink(app.c_str(), (files + "/Elsewhere").c_str()), 0);
    auto onCard = [&](const std::string& p) { return p.compare(0, card.size() + 1, card + "/") == 0; };
    // What the steps used before: the link, unresolved.
    EXPECT_EQ(nanohotkeys::throughMoveLinks(files + "/Config", onCard), files + "/Config");
    EXPECT_EQ(nanohotkeys::folderThroughMoveLinks(files + "/Config", onCard), card + "/Config");
    EXPECT_EQ(nanohotkeys::folderThroughMoveLinks(files + "/Config/", onCard), card + "/Config");
    EXPECT_EQ(nanohotkeys::folderThroughMoveLinks(files, onCard), files);                         // no link
    EXPECT_EQ(nanohotkeys::folderThroughMoveLinks(files + "/GameSettings", onCard), files + "/GameSettings");
    EXPECT_EQ(nanohotkeys::folderThroughMoveLinks(files + "/Elsewhere", onCard), "");             // not the move's
}

// PE-1: the autoconfig rule's file is reached through the /data/data path. On Android /data/user/0 is a
// symlink to /data/data and provisionFile's walk refuses every link (O_NOFOLLOW), so a rule written
// through it could never open its target. This pins both halves: the expansion names no /data/user, and
// a path whose parent is a link fails closed (nothing made, nothing through the link) while the real
// path writes the file once.
TEST(PlayerProvision, AutoconfigRuleNeedsTheRealPathNotALink) {
    auto rs = rules("retroarch", "ini");
    const njson::Value* rule = nullptr;
    for (const auto& r : rs)
        if (r.getBool("onceFile") && r.getString("file").find("${ra_autoconfig}") == 0) rule = &r;
    ASSERT_TRUE(rule != nullptr);
    const std::string expanded = nanohotkeys::expandProvisionPath(rule->getString("file"));
    EXPECT_EQ(expanded.compare(0, 11, "/data/data/"), 0) << expanded;
    EXPECT_EQ(expanded.find("/data/user"), std::string::npos) << expanded;
    // The same layout on the host: <app>/data/<pkg>/autoconfig/android, and <app>/user0 -> data.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(mkdir((app + "/data").c_str(), 0700), 0);
    ASSERT_EQ(mkdir((app + "/data/pkg").c_str(), 0700), 0);
    ASSERT_EQ(mkdir((app + "/data/pkg/autoconfig").c_str(), 0700), 0);
    ASSERT_EQ(mkdir((app + "/data/pkg/autoconfig/android").c_str(), 0700), 0);
    ASSERT_EQ(symlink("data", (app + "/user0").c_str()), 0);
    const std::string leaf = "/pkg/autoconfig/android/Thimsy Player.cfg";
    nanohotkeys::provisionFile(app + "/user0" + leaf, *rule, state(app));
    EXPECT_FALSE(exists(app + "/data" + leaf)) << "written through a symlinked parent";
    // The sidecar was not used up by the refused try: the real path still writes the file once.
    nanohotkeys::provisionFile(app + "/data" + leaf, *rule, state(app));
    EXPECT_TRUE(exists(app + "/data" + leaf));
    EXPECT_NE(slurp(app + "/data" + leaf).find("input_device = \"Thimsy Player 1\""), std::string::npos);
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

// PE-3: GCPadNew.ini does not exist on a fresh Dolphin until its controller settings are saved. The four
// [GCPadN] rules carry a "[GCPadN]" template, so the first run makes the file and fills all four
// sections; after that the file is never touched again (owner: the Dolphin INI must not change).
TEST(PlayerProvision, GcPadFileIsMadeFromTheTemplateOnce) {
    std::vector<njson::Value> pads;
    for (int n = 1; n <= 4; n++) {
        auto r = rules("dolphin", "ini_section", "GCPad" + std::to_string(n));
        ASSERT_FALSE(r.empty());
        for (const auto& one : r) {
            EXPECT_EQ(one.getString("template"), "[GCPad" + std::to_string(n) + "]\n");
            EXPECT_TRUE(one.find("mkdir") == nullptr);   // never a folder: only where Dolphin's Config is
        }
        pads.push_back(r[0]);
    }
    // Controller Enable off, or no sidecar to record in: no file at all (an empty [GCPadN] would unplug the pad).
    const std::string offApp = appFolder();
    ASSERT_TRUE(!offApp.empty());
    nanohotkeys::ProvisionState off = state(offApp);
    off.controllerEnable = false;
    nanohotkeys::provisionFile(offApp + "/GCPadNew.ini", pads[0], off);
    EXPECT_FALSE(exists(offApp + "/GCPadNew.ini"));
    nanohotkeys::provisionFile(offApp + "/GCPadNew.ini", pads[0], nanohotkeys::ProvisionState());
    EXPECT_FALSE(exists(offApp + "/GCPadNew.ini"));
    // A sidecar that cannot be written: the section cannot be recorded or filled, so the file made from the
    // template a moment before is taken away again (no empty [GCPad1] left for Dolphin to read).
    nanohotkeys::ProvisionState broken = state(offApp);
    broken.sidecar = offApp;   // a folder where the sidecar should be: never writable (as the stub, and the device)
    nanohotkeys::provisionFile(offApp + "/GCPadNew.ini", pads[0], broken);
    EXPECT_FALSE(exists(offApp + "/GCPadNew.ini"));
    // No Config folder (Dolphin never started): the rule makes none.
    nanohotkeys::provisionFile(offApp + "/Config/GCPadNew.ini", pads[0], state(offApp));
    EXPECT_FALSE(exists(offApp + "/Config"));

    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string gc = app + "/GCPadNew.ini";
    ASSERT_FALSE(exists(gc));
    for (const auto& r : pads) nanohotkeys::provisionFile(gc, r, state(app));
    ASSERT_TRUE(exists(gc));
    std::string t = slurp(gc);
    for (int n = 1; n <= 4; n++) {
        const std::string head = "[GCPad" + std::to_string(n) + "]\n";
        EXPECT_NE(t.find(head), std::string::npos) << t;
        EXPECT_EQ(t.find(head), t.rfind(head)) << "section " << n << " twice";
        EXPECT_NE(t.find("Device = Android/" + std::to_string(n) + "/Thimsy Player " + std::to_string(n)),
                  std::string::npos);
    }
    // Written once: a second run changes nothing, and neither does a user's edit afterwards.
    const std::string first = t;
    for (const auto& r : pads) nanohotkeys::provisionFile(gc, r, state(app));
    EXPECT_EQ(slurp(gc), first);
    spit(gc, "[GCPad1]\nDevice = Android/0/Mine\n");
    for (const auto& r : pads) nanohotkeys::provisionFile(gc, r, state(app));
    EXPECT_EQ(slurp(gc), "[GCPad1]\nDevice = Android/0/Mine\n");
    // A file Dolphin (or the user) removed is not made again: the records stand.
    unlink(gc.c_str());
    for (const auto& r : pads) nanohotkeys::provisionFile(gc, r, state(app));
    EXPECT_FALSE(exists(gc));
}

// PE-7: a Flycast that has run saves its default "no device" (MDT_None = 10, core/hw/maple/maple_cfg.h, v2.7)
// into emu.cfg for ports 2-4, so a present "10" is still the default and must be bound; another device the
// user chose there is theirs.
TEST(PlayerProvision, FlycastPortsSavedAsNone) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string emu = app + "/emu.cfg";
    spit(emu, "[input]\ndevice1 = 0\ndevice2 = 10\ndevice2.1 = 10\ndevice3 = 10\ndevice4 = 1\n");
    auto fly = rules("flycast", "ini", "input");
    ASSERT_EQ(fly.size(), 1u);
    nanohotkeys::provisionFile(emu, fly[0], state(app));
    const std::string t = slurp(emu);
    EXPECT_NE(t.find("device2 = 0\n"), std::string::npos) << t;
    EXPECT_NE(t.find("device3 = 0\n"), std::string::npos) << t;
    EXPECT_NE(t.find("device4 = 1\n"), std::string::npos) << t;     // the user's choice
    EXPECT_NE(t.find("device2.1 = 10\n"), std::string::npos) << t;  // expansion slots untouched
    EXPECT_EQ(t.find("device2 = 10"), std::string::npos) << t;
}

// PE-5: YabaSanshiro 2 stores "65535" as "no pad" for player 2 (its own default, saved when Settings is opened):
// that is still the default and is bound; "-1" (Disconnect, the user's pick) stands.
TEST(PlayerProvision, YabaPlayerTwoDefaultsAreNotTheUsers) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    std::vector<njson::Value> p2;
    for (const auto& r : rules("yabasanshiro2", "xml_prefs"))
        if (r.getString("mode") == "onceIfDefault") p2.push_back(r);
    ASSERT_EQ(p2.size(), 1u);
    for (const char* stored : {"65535", ""}) {
        const std::string f = app + "/p2_" + (*stored ? stored : "empty") + ".xml";
        spit(f, std::string(kHead) + "<map>\n    <string name=\"pref_player2_inputdevice\">" + stored +
                    "</string>\n</map>\n");
        nanohotkeys::provisionFile(f, p2[0], state(app));
        EXPECT_NE(slurp(f).find(kD2), std::string::npos) << "stored " << stored;
    }
    const std::string keep = app + "/p2_disconnect.xml";
    const std::string text = std::string(kHead) +
        "<map>\n    <string name=\"pref_player2_inputdevice\">-1</string>\n</map>\n";
    spit(keep, text);
    nanohotkeys::provisionFile(keep, p2[0], state(app));
    EXPECT_EQ(slurp(keep), text);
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

// ---- Linux's own rules (mods/hotkeys/linux; docs/linux/DECISIONS.md OA-86), through the same engine ----

TEST(LinuxPlayerProvision, RetroArchsSixteenPorts) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/retroarch.cfg";
    // As RetroArch saves it: every key at its default, but a port the user reserved for a pad of their own.
    std::string cfg = "input_max_users = \"16\"\n";
    for (int n = 1; n <= 16; n++) {
        const std::string p = "input_player" + std::to_string(n);
        cfg += p + "_reserved_device = \"" + (n == 3 ? "My Pad" : "") + "\"\n" + p + "_device_reservation_type = \"" +
               (n == 3 ? "2" : "0") + "\"\n" + p + "_analog_dpad_mode = \"0\"\n";
    }
    spit(file, cfg);
    auto rs = rules("linux/retroarch", "retroarch_cfg");
    // Not the menu combo's rule, which binds no player (ra_combo_test.cpp).
    rs.erase(std::remove_if(rs.begin(), rs.end(), [](const njson::Value& r) {
        const njson::Value* values = r.find("values");
        return values && values->find("input_menu_toggle_gamepad_combo");
    }), rs.end());
    int ran = 0;
    for (const auto& r : rs)
        if (r.getString("mode") == "onceIfDefault") { nanohotkeys::provisionFile(file, r, state(app)); ran++; }
    EXPECT_EQ(ran, 1);
    const std::string t = slurp(file);
    auto has = [&t](const std::string& line) { return t.find(line + "\n") != std::string::npos; };
    EXPECT_TRUE(has("input_player1_reserved_device = \"Thimsy Gamepad\"")) << t;
    EXPECT_TRUE(has("input_player1_analog_dpad_mode = \"1\""));
    EXPECT_TRUE(has("input_player2_reserved_device = \"Thimsy Player 2\""));
    EXPECT_TRUE(has("input_player2_device_reservation_type = \"1\""));
    EXPECT_TRUE(has("input_player2_analog_dpad_mode = \"1\""));
    EXPECT_TRUE(has("input_player3_reserved_device = \"My Pad\""));
    EXPECT_TRUE(has("input_player3_device_reservation_type = \"2\""));
    EXPECT_TRUE(has("input_player16_reserved_device = \"Thimsy Player 16\""));
    // Once: a port the user frees afterwards stays free.
    std::string freed = t;
    const std::string two = "input_player2_reserved_device = \"Thimsy Player 2\"";
    freed.replace(freed.find(two), two.size(), "input_player2_reserved_device = \"\"");
    spit(file, freed);
    for (const auto& r : rs)
        if (r.getString("mode") == "onceIfDefault") nanohotkeys::provisionFile(file, r, state(app));
    EXPECT_EQ(slurp(file), freed);
}

TEST(LinuxPlayerProvision, Mupen64PlussFourControllers) {
    const auto rs = rules("linux/mupen64plus-fz", "ini");
    ASSERT_EQ(rs.size(), 4u);
    {   // No mupen64plus.cfg yet: the first rule makes it, so the first game has its players.
        const std::string app = appFolder();
        ASSERT_TRUE(!app.empty());
        const std::string file = app + "/mupen64plus.cfg";
        for (const auto& r : rs) nanohotkeys::provisionFile(file, r, state(app));
        const std::string t = slurp(file);
        for (int n = 1; n <= 4; n++) {
            const std::string want = "[Input-SDL-Control" + std::to_string(n) + "]\n";
            const size_t at = t.find(want);
            ASSERT_TRUE(at != std::string::npos) << t;
            const std::string section = t.substr(at, t.find("[Input-SDL", at + 1) - at);
            EXPECT_NE(section.find("version = 2.000000\n"), std::string::npos) << section;
            EXPECT_NE(section.find("mode = 1\n"), std::string::npos) << section;
            const std::string name = n == 1 ? "Thimsy Gamepad" : "Thimsy Player " + std::to_string(n);
            EXPECT_NE(section.find("name = \"" + name + "\"\n"), std::string::npos) << section;
        }
    }
    {   // One the plugin saved: fully automatic, with the names it found (player 2's port had none); the
        // third is the user's own manual set.
        const std::string app = appFolder();
        ASSERT_TRUE(!app.empty());
        const std::string file = app + "/mupen64plus.cfg";
        const std::string mine = "[Input-SDL-Control3]\n\nversion = 2.000000\nmode = 0\ndevice = 0\nname = \"My Pad\"\n";
        spit(file, "[Core]\n\nVersion = 1.010000\n\n[Input-SDL-Control1]\n\nversion = 2.000000\nmode = 2\ndevice = 0\n"
                   "name = \"Thimsy Gamepad\"\nplugged = True\n\n[Input-SDL-Control2]\n\nversion = 2.000000\nmode = 2\n"
                   "device = -1\nname = \"\"\n\n" + mine);
        for (const auto& r : rs) nanohotkeys::provisionFile(file, r, state(app));
        const std::string t = slurp(file);
        EXPECT_NE(t.find("mode = 1\ndevice = 0\nname = \"Thimsy Gamepad\"\nplugged = True\n"), std::string::npos) << t;
        EXPECT_NE(t.find("mode = 1\ndevice = -1\nname = \"Thimsy Player 2\"\n"), std::string::npos) << t;
        EXPECT_NE(t.find(mine), std::string::npos) << t;
        EXPECT_NE(t.find("name = \"Thimsy Player 4\"\n"), std::string::npos) << t;
    }
}

TEST(LinuxPlayerProvision, FlycastsPorts) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/emu.cfg";
    spit(file, "[config]\nDreamcast.Region = 1\n\n[input]\ndevice1 = 0\ndevice2 = 10\ndevice3 = 4\ndevice4 = 10\n");
    for (const auto& r : rules("linux/flycast", "ini", "input")) nanohotkeys::provisionFile(file, r, state(app));
    EXPECT_EQ(slurp(file), "[config]\nDreamcast.Region = 1\n\n[input]\ndevice1 = 0\ndevice2 = 0\ndevice3 = 4\ndevice4 = 0\n");
}

TEST(LinuxPlayerProvision, Joey64sPlayers) {
    // A Joey64 an earlier Thimsy Base set up: player 1 on the built-in pad, no one else.
    const auto rs = rules("linux/joey64", "json_players");
    ASSERT_EQ(rs.size(), 1u);
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string file = app + "/all.json";
    spit(file, "{\"version\": 1, \"players\": [{\"device\": {\"kind\": \"builtin\"}, \"buttons\": {\"A\": \"k97\"}}]}");
    nanohotkeys::provisionFile(file, rs[0], state(app));
    njson::Value v;
    ASSERT_TRUE(njson::parse(slurp(file), &v));
    const njson::Value* players = v.find("players");
    ASSERT_TRUE(players != nullptr);
    ASSERT_EQ(players->arr.size(), 4u);
    for (int n = 1; n <= 4; n++) {
        const njson::Value* dev = players->arr[n - 1].find("device");
        ASSERT_TRUE(dev != nullptr);
        EXPECT_EQ(dev->getString("kind"), "pad");
        EXPECT_EQ(dev->getString("name"), n == 1 ? "Thimsy Gamepad" : "Thimsy Player " + std::to_string(n));
        EXPECT_EQ(dev->getString("descriptor"), "sdl:0600000048540000010000000" + std::to_string(n) + "000000");
        const njson::Value* buttons = players->arr[n - 1].find("buttons");
        ASSERT_TRUE(buttons != nullptr);
        EXPECT_EQ(buttons->getString("A"), n == 1 ? "k97" : "k96");   // the user's own button stays
        EXPECT_EQ(buttons->getString("Start"), "k108");
    }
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
