// hkfirst53: hotkeys from the very first game. Nano's provisioning (NanoHotkeys.cpp provisionFile)
// run on the host with the shipped profiles' rules, for tests/unit/test_hotkeys_first_game.py:
// WatermelonDS's files/controller_config.json and SeedlessDS's shared_prefs/keymap.xml (files the
// apps make late or only when the user changes the controls) made from nothing as the app writes
// them plus the binds, an app's own file given only the binds, the user's binds kept; ARMSX2's
// preferences; the folders and files made like the app's own; and the profiles a launch provisions
// (launchProfiles) and the launch-time run itself (provisionForLaunch: a busy lock, a running or
// kept app, hotkeys off, the launch mark). THIMSY_HOTKEYS names the profiles' folder (mods/hotkeys), THIMSY_WORK a folder
// for the apps' stand-ins.

#include <gtest/gtest.h>

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#include <cutils/properties.h>

#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "NanoHotkeys.h"
#include "NanoProvisionFile.h"
#include "NanoJson.h"
#include "NanoOwnedFiles.h"

using namespace android;

// SELinux labels on the host (m64_provision_test.cpp tells the folders' labels apart): with gLabel set every folder Nano reads
// through /proc/self/fd/ has that label, and gLabelled records what Nano gave each new file or folder.
namespace {
std::string gLabel;
std::map<std::string, std::string> gLabelled;

std::string fdPath(int fd) {
    char buf[4096];
    const ssize_t n = readlink(("/proc/self/fd/" + std::to_string(fd)).c_str(), buf, sizeof(buf) - 1);
    return n > 0 ? std::string(buf, (size_t)n) : std::string();
}
}  // namespace

extern "C" ssize_t getxattr(const char* path, const char* name, void* value, size_t size) __THROW {
    if (gLabel.empty() || strcmp(name, "security.selinux") != 0 || strncmp(path, "/proc/self/fd/", 14) != 0) {
        errno = ENODATA;
        return -1;
    }
    if (size < gLabel.size() + 1) { errno = ERANGE; return -1; }
    memcpy(value, gLabel.c_str(), gLabel.size() + 1);
    return (ssize_t)gLabel.size() + 1;
}

extern "C" int fsetxattr(int fd, const char* name, const void* value, size_t size, int) __THROW {
    if (strcmp(name, "security.selinux") != 0) { errno = EACCES; return -1; }
    gLabelled[fdPath(fd)] = std::string(static_cast<const char*>(value), size ? size - 1 : 0);
    return 0;
}

namespace {

const char kAppLabel[] = "u:object_r:app_data_file:s0:c512,c768";
const char kHead[] = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";

struct LabelScope {
    LabelScope() { gLabel = kAppLabel; gLabelled.clear(); }
    ~LabelScope() { gLabel.clear(); gLabelled.clear(); }
};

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

// A new folder standing in for /data/data/<package> right after an install or a Clear Data: the
// app's own folder, with nothing of the app's in it.
std::string appFolder() {
    const char* work = getenv("THIMSY_WORK");
    std::string tmpl = std::string(work && *work ? work : "/tmp") + "/first-XXXXXX";
    const char* d = mkdtemp(&tmpl[0]);
    return d ? d : "";
}

bool loadProfile(const std::string& id, njson::Value* out) {
    const char* dir = getenv("THIMSY_HOTKEYS");
    return dir && njson::parse(slurp(std::string(dir) + "/" + id + ".json"), out) && out->isObject();
}

// Every rule of profile `id`, in its order, on the stand-in `app` for /data/data/<its package>
// (the rules' files and their "requires" files moved there). Returns the rules run.
int runProfile(const std::string& id, const std::string& app) {
    njson::Value profile;
    if (!loadProfile(id, &profile)) return -1;
    const std::string prefix = "/data/data/" + profile.find("packages")->arr[0].asString();
    auto moved = [&](const std::string& f) {
        return f.compare(0, prefix.size(), prefix) == 0 ? app + f.substr(prefix.size()) : f;
    };
    int n = 0;
    for (const auto& r : profile.find("provision")->arr) {
        njson::Value rule = r;
        if (const njson::Value* req = r.find("requires")) {
            njson::Value q = *req;
            q.set("file") = njson::Value::makeString(moved(req->getString("file")));
            rule.set("requires") = q;
        }
        nanohotkeys::provisionFile(moved(r.getString("file")), rule);
        n++;
    }
    return n;
}

// The rule of profile `id` whose file is `device` (its "template" and "binds").
njson::Value ruleOf(const std::string& id, const std::string& device) {
    njson::Value profile;
    if (loadProfile(id, &profile))
        for (const auto& r : profile.find("provision")->arr)
            if (r.getString("file") == device) return r;
    return njson::Value();
}

const char kMelonControls[] = "/data/data/me.magnum.melondualds/files/controller_config.json";
const char kSeedlessKeymap[] = "/data/data/com.seedlessds.app/shared_prefs/keymap.xml";

// WatermelonDS 0.8.0.rc3's defaults (DefaultControllerConfigurationFactory) with the profile's
// binds on their inputs, in the form Nano writes the file (compact, one line): the F-keys, and L3/R3
// for Swap Screens and Cycle Layout (dslayout53-8: bound while the hotkey combo is not L3 + R3, as
// with the default ProvisionState).
std::string melonWant() {
    const njson::Value r = ruleOf("watermelonds", kMelonControls);
    njson::Value root;
    if (!njson::parse(r.getString("template"), &root)) return "";
    njson::Value profile;
    if (!loadProfile("watermelonds", &profile)) return "";
    std::vector<const njson::Value*> binds;
    for (const auto& rule : profile.find("provision")->arr)
        if (rule.getString("file") == kMelonControls && rule.find("binds")) binds.push_back(rule.find("binds"));
    for (auto& kv : root.obj) {
        if (kv.first != "inputMapper") continue;
        for (auto& e : kv.second.arr) {
            const njson::Value* b = nullptr;
            for (const njson::Value* bs : binds)
                if (!b) b = bs->find(e.getString("input"));
            if (!b) continue;
            njson::Value a = njson::Value::makeObject();
            a.set("type") = njson::Value::makeString("key");
            a.set("deviceId") = njson::Value();
            a.set("keyCode") = njson::Value::makeNumber(atoi(b->asString().c_str()));
            e.set("assignment") = a;
        }
    }
    return njson::serialize(root, false) + "\n";
}

// The assignment of `input` in a controller_config.json: "key:<code>", "none", "axis:<code>:<dir>".
std::string melonAssignment(const std::string& text, const std::string& input, const char* which = "assignment") {
    njson::Value root;
    if (!njson::parse(text, &root)) return "unparsed";
    const njson::Value* m = root.find("inputMapper");
    for (const auto& e : m ? m->arr : std::vector<njson::Value>()) {
        if (e.getString("input") != input) continue;
        const njson::Value* a = e.find(which);
        if (!a) return "none";
        const std::string type = a->getString("type");
        if (type == "key") return "key:" + std::to_string(a->getInt("keyCode"));
        if (type == "axis") return "axis:" + std::to_string(a->getInt("axisCode")) + ":" + a->getString("direction");
        return type;
    }
    return "missing";
}

// The Dual screen preset is no longer provisioned (dslayout53): the screen profile writes it at each
// launch (NanoDsLayout.h), after these rules have made the preferences.
const char kMelonPrefsMade[] =
    "<map>\n"
    "    <long name=\"last_version\" value=\"34\" />\n"
    "</map>\n";

}  // namespace

TEST(FirstGame, WatermelonDsFromNothing) {
    // Just installed or its data cleared: no shared_prefs, no files. Its preferences get the mark
    // that its updates up to version 34 are done (else its first start would delete the controls as
    // an old-format file, Migration33to34); its controls are its own defaults plus the hotkeys and
    // the L3/R3 screen keys.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(runProfile("watermelonds", app), 3);   // the update mark, the controls, L3/R3
    EXPECT_EQ(std::string(kHead) + kMelonPrefsMade,
              slurp(app + "/shared_prefs/me.magnum.melondualds_preferences.xml"));
    const std::string controls = slurp(app + "/files/controller_config.json");
    EXPECT_EQ(melonWant(), controls);
    EXPECT_EQ("key:132", melonAssignment(controls, "QUICK_SAVE"));
    EXPECT_EQ("key:134", melonAssignment(controls, "QUICK_LOAD"));
    EXPECT_EQ("key:136", melonAssignment(controls, "FAST_FORWARD"));
    EXPECT_EQ("key:137", melonAssignment(controls, "REWIND"));
    EXPECT_EQ("key:138", melonAssignment(controls, "EXIT_GAME"));
    // The pad as WatermelonDS sets it: an input missing from the file would be unbound.
    EXPECT_EQ("key:97", melonAssignment(controls, "A"));
    EXPECT_EQ("key:96", melonAssignment(controls, "B"));
    EXPECT_EQ("key:100", melonAssignment(controls, "X"));
    EXPECT_EQ("key:99", melonAssignment(controls, "Y"));
    EXPECT_EQ("axis:15:NEGATIVE", melonAssignment(controls, "LEFT"));
    EXPECT_EQ("axis:0:NEGATIVE", melonAssignment(controls, "LEFT", "altAssignment"));
    EXPECT_EQ("axis:16:POSITIVE", melonAssignment(controls, "DOWN"));
    EXPECT_EQ("key:110", melonAssignment(controls, "PAUSE"));
    EXPECT_EQ("key:106", melonAssignment(controls, "SWAP_SCREENS"));   // L3 (dslayout53-8)
    EXPECT_EQ("key:107", melonAssignment(controls, "CYCLE_LAYOUT"));   // R3
    EXPECT_EQ("none", melonAssignment(controls, "RESET"));
    // The folders and files as the app's own: its owner, the folder's mode, 0660.
    struct stat top, prefs, files, file;
    ASSERT_EQ(0, stat(app.c_str(), &top));
    ASSERT_EQ(0, lstat((app + "/shared_prefs").c_str(), &prefs));
    ASSERT_EQ(0, lstat((app + "/files").c_str(), &files));
    ASSERT_EQ(0, lstat((app + "/files/controller_config.json").c_str(), &file));
    EXPECT_EQ(top.st_mode & 0777, prefs.st_mode & 0777);
    EXPECT_EQ(top.st_mode & 0777, files.st_mode & 0777);
    EXPECT_EQ(top.st_uid, file.st_uid);
    EXPECT_EQ(0660u, file.st_mode & 0777u);
    // Again: nothing changes.
    ASSERT_EQ(runProfile("watermelonds", app), 3);
    struct stat again;
    ASSERT_EQ(0, lstat((app + "/files/controller_config.json").c_str(), &again));
    EXPECT_EQ(file.st_ino, again.st_ino);
    EXPECT_FALSE(exists(app + "/files/controller_config.json.nanohotkeys"));
}

TEST(FirstGame, WatermelonDsAppHasRunNoControls) {
    // WatermelonDS has run (its own mark, version 41) but the user never changed its controls: its
    // preferences stay byte for byte, the controls file is made.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/shared_prefs").c_str(), 0771));
    ASSERT_EQ(0, mkdir((app + "/files").c_str(), 0771));
    const std::string prefs = std::string(kHead) +
                              "<map>\n"
                              "    <long name=\"last_version\" value=\"41\" />\n"
                              "    <string name=\"dual_screen_preset\">off</string>\n"
                              "</map>\n";
    spit(app + "/shared_prefs/me.magnum.melondualds_preferences.xml", prefs);
    runProfile("watermelonds", app);
    EXPECT_EQ(prefs, slurp(app + "/shared_prefs/me.magnum.melondualds_preferences.xml"));
    EXPECT_EQ(melonWant(), slurp(app + "/files/controller_config.json"));
}

TEST(FirstGame, WatermelonDsDefaultFileGetsTheBinds) {
    // The app's own file with its defaults (written when the user saved the controls once): only
    // the hotkeys' inputs change.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/shared_prefs").c_str(), 0771));
    ASSERT_EQ(0, mkdir((app + "/files").c_str(), 0771));
    spit(app + "/shared_prefs/me.magnum.melondualds_preferences.xml",
         std::string(kHead) + "<map>\n    <long name=\"last_version\" value=\"41\" />\n</map>\n");
    spit(app + "/files/controller_config.json", ruleOf("watermelonds", kMelonControls).getString("template"));
    runProfile("watermelonds", app);
    EXPECT_EQ(melonWant(), slurp(app + "/files/controller_config.json"));
}

TEST(FirstGame, WatermelonDsUsersBindsStay) {
    // The user put Quick Save on Y's key (99) and Swap Screens on F4 (134): both stay; F4 is not
    // taken for Quick Load; the other hotkeys are added; the user's pad stays as it is.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/shared_prefs").c_str(), 0771));
    ASSERT_EQ(0, mkdir((app + "/files").c_str(), 0771));
    spit(app + "/shared_prefs/me.magnum.melondualds_preferences.xml",
         std::string(kHead) + "<map>\n    <long name=\"last_version\" value=\"41\" />\n</map>\n");
    const std::string mine =
        "{\"inputMapper\":[{\"input\":\"A\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":96}},"
        "{\"input\":\"QUICK_SAVE\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":99}},"
        "{\"input\":\"SWAP_SCREENS\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":134}},"
        "{\"input\":\"QUICK_LOAD\",\"assignment\":{\"type\":\"none\"}}],"
        "\"slot2AnalogMapping\":{\"useDeviceFilter\":false}}";
    spit(app + "/files/controller_config.json", mine);
    runProfile("watermelonds", app);
    const std::string got = slurp(app + "/files/controller_config.json");
    EXPECT_EQ("key:96", melonAssignment(got, "A"));
    EXPECT_EQ("key:99", melonAssignment(got, "QUICK_SAVE"));
    EXPECT_EQ("key:134", melonAssignment(got, "SWAP_SCREENS"));
    EXPECT_EQ("none", melonAssignment(got, "QUICK_LOAD"));
    EXPECT_EQ("key:136", melonAssignment(got, "FAST_FORWARD"));
    EXPECT_EQ("key:138", melonAssignment(got, "EXIT_GAME"));
    EXPECT_EQ("missing", melonAssignment(got, "B"));   // the user's file: no defaults added
}

TEST(FirstGame, WatermelonDsNoMarkNoControls) {
    // Its preferences could not get the mark (here: a folder in the file's place): no controls file,
    // which WatermelonDS's first start would delete.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/shared_prefs").c_str(), 0771));
    ASSERT_EQ(0, mkdir((app + "/shared_prefs/me.magnum.melondualds_preferences.xml").c_str(), 0771));
    runProfile("watermelonds", app);
    EXPECT_FALSE(exists(app + "/files/controller_config.json"));
}

TEST(FirstGame, SeedlessDsFromNothing) {
    // Just installed or its data cleared: keymap.xml as SeedlessDS's first game writes it
    // (_KeyMapVer 2, KeyMap.migrate: an older or missing version erases the k_ keys, never the s_
    // shortcuts) plus Fast Forward, Quick Save and Quick Load, and L3 and R3 for the screens
    // (CU-ARCD-21); its display settings too.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    runProfile("seedlessds", app);
    EXPECT_EQ(std::string(kHead) +
                  "<map>\n"
                  "    <int name=\"_KeyMapVer\" value=\"2\" />\n"
                  "    <int name=\"s_1\" value=\"136\" />\n"
                  "    <int name=\"s_2\" value=\"132\" />\n"
                  "    <int name=\"s_3\" value=\"134\" />\n"
                  "    <int name=\"s_4\" value=\"106\" />\n"
                  "    <int name=\"s_5\" value=\"107\" />\n"
                  "</map>\n",
              slurp(app + "/shared_prefs/keymap.xml"));
    EXPECT_NE(std::string::npos, slurp(app + "/shared_prefs/seedless_config.xml").find("_DsKeepRatio"));
    struct stat top, prefs;
    ASSERT_EQ(0, stat(app.c_str(), &top));
    ASSERT_EQ(0, lstat((app + "/shared_prefs").c_str(), &prefs));
    EXPECT_EQ(top.st_mode & 0777, prefs.st_mode & 0777);
}

TEST(FirstGame, SeedlessDsVersion2Keymap) {
    // The file SeedlessDS's first game left on the owner's Cube (20:17): only _KeyMapVer 2.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/shared_prefs").c_str(), 0771));
    spit(app + "/shared_prefs/keymap.xml", std::string(kHead) + "<map>\n    <int name=\"_KeyMapVer\" value=\"2\" />\n</map>\n");
    runProfile("seedlessds", app);
    EXPECT_EQ(std::string(kHead) +
                  "<map>\n"
                  "    <int name=\"_KeyMapVer\" value=\"2\" />\n"
                  "    <int name=\"s_1\" value=\"136\" />\n"
                  "    <int name=\"s_2\" value=\"132\" />\n"
                  "    <int name=\"s_3\" value=\"134\" />\n"
                  "    <int name=\"s_4\" value=\"106\" />\n"
                  "    <int name=\"s_5\" value=\"107\" />\n"
                  "</map>\n",
              slurp(app + "/shared_prefs/keymap.xml"));
}

TEST(FirstGame, SeedlessDsUsersBindsStay) {
    // The user's Quick Save is on 99, F4 (134) is their Swap Screens (s_4) and F6 (136) their DS A
    // (k_4): all kept, and neither F4 nor F6 is given to a second shortcut (SeedlessDS takes a key for
    // the first shortcut naming it, so Quick Load on F4 would win over their Swap Screens).
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/shared_prefs").c_str(), 0771));
    const std::string mine = std::string(kHead) +
                             "<map>\n"
                             "    <int name=\"_KeyMapVer\" value=\"2\" />\n"
                             "    <int name=\"k_4\" value=\"136\" />\n"
                             "    <int name=\"s_2\" value=\"99\" />\n"
                             "    <int name=\"s_4\" value=\"134\" />\n"
                             "    <int name=\"p1_s_1\" value=\"132\" />\n";
    spit(app + "/shared_prefs/keymap.xml", mine + "</map>\n");
    runProfile("seedlessds", app);
    // R3 was free: it swaps the two layouts (s_5).
    EXPECT_EQ(mine + "    <int name=\"s_5\" value=\"107\" />\n</map>\n", slurp(app + "/shared_prefs/keymap.xml"));
    // Another key map profile's shortcut (p1_) is not the first profile's: it does not block.
    const std::string other = std::string(kHead) +
                              "<map>\n"
                              "    <int name=\"_KeyMapVer\" value=\"2\" />\n"
                              "    <int name=\"p1_s_2\" value=\"132\" />\n"
                              "</map>\n";
    spit(app + "/shared_prefs/keymap.xml", other);
    runProfile("seedlessds", app);
    EXPECT_NE(std::string::npos, slurp(app + "/shared_prefs/keymap.xml").find("<int name=\"s_2\" value=\"132\" />"));
}

TEST(FirstGame, Armsx2FromNothing) {
    // ARMSX2 reads its hotkeys from its "ARMSX2" preferences (KEYCODE_UNKNOWN when missing) and
    // keys a new install off config.global, not off the file: a file made before its first start
    // only holds the hotkeys.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    runProfile("armsx2", app);
    EXPECT_EQ(std::string(kHead) +
                  "<map>\n"
                  "    <int name=\"pad.savestate.keycode\" value=\"132\" />\n"
                  "    <int name=\"pad.loadstate.keycode\" value=\"134\" />\n"
                  "    <int name=\"pad.fastforwardtoggle.keycode\" value=\"136\" />\n"
                  "    <int name=\"pad.saveandexit.keycode\" value=\"138\" />\n"
                  "</map>\n",
              slurp(app + "/shared_prefs/ARMSX2.xml"));
}

TEST(FirstGame, NewFoldersAndFilesTakeTheAppsLabel) {
    // A device that enforces SELinux: every folder and file made takes the label of the folder above.
    LabelScope labels;
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    runProfile("watermelonds", app);
    char real[4096];
    ASSERT_TRUE(realpath(app.c_str(), real));
    const std::string r = real;
    EXPECT_EQ(kAppLabel, gLabelled[r + "/shared_prefs"]);
    EXPECT_EQ(kAppLabel, gLabelled[r + "/files"]);
    EXPECT_EQ(kAppLabel, gLabelled[r + "/shared_prefs/me.magnum.melondualds_preferences.xml.nanohotkeys"]);
    EXPECT_EQ(kAppLabel, gLabelled[r + "/files/controller_config.json.nanohotkeys"]);
}

TEST(FirstGame, NoAppFolderNothingMade) {
    // Not installed: no folder of its own, so nothing is made for it.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    for (const char* id : {"watermelonds", "seedlessds", "armsx2", "mupen64plus-fz"}) runProfile(id, app + "/gone");
    EXPECT_FALSE(exists(app + "/gone"));
}

namespace {
std::vector<nanohotkeys::Profile> shippedProfiles() {
    std::vector<nanohotkeys::Profile> out;
    for (const char* id : {"watermelonds", "seedlessds", "dolphin", "fallback", "hakux", "retroarch", "armsx2",
                           "mupen64plus-fz"}) {
        nanohotkeys::Profile p;
        if (!loadProfile(id, &p.json)) continue;
        p.id = p.json.getString("id");
        for (const auto& v : p.json.find("packages")->arr) p.packages.push_back(v.asString());
        out.push_back(p);
    }
    return out;
}

std::vector<std::string> ids(const std::vector<const nanohotkeys::Profile*>& ps) {
    std::vector<std::string> out;
    for (const auto* p : ps) out.push_back(p->id);
    return out;
}
}  // namespace

TEST(FirstGame, LaunchProvisionsOnlyTheLaunchedApp) {
    const auto profiles = shippedProfiles();
    ASSERT_EQ(8u, profiles.size());
    const std::set<std::string> none;
    EXPECT_EQ(std::vector<std::string>{"watermelonds"},
              ids(nanohotkeys::launchProfiles(profiles, "me.magnum.melondualds", none)));
    EXPECT_EQ(std::vector<std::string>{"seedlessds"}, ids(nanohotkeys::launchProfiles(profiles, "com.seedlessds.app", none)));
    EXPECT_EQ(std::vector<std::string>{"armsx2"}, ids(nanohotkeys::launchProfiles(profiles, "com.armsx2", none)));
    EXPECT_EQ(std::vector<std::string>{"mupen64plus-fz"},
              ids(nanohotkeys::launchProfiles(profiles, "org.mupen64plusae.v3.fzurita", none)));
    // Dolphin's, RetroArch's (and PPSSPP's, Flycast's, Azahar's) files are on shared storage or the
    // card: left to the background run, which the launch must not wait on.
    EXPECT_TRUE(nanohotkeys::launchProfiles(profiles, "org.dolphinemu.mmjr", none).empty());
    EXPECT_TRUE(nanohotkeys::launchProfiles(profiles, "com.retroarch.aarch64", none).empty());
    // Another app running does not matter; the launched one running (kept in the background) does.
    EXPECT_EQ(std::vector<std::string>{"seedlessds"},
              ids(nanohotkeys::launchProfiles(profiles, "com.seedlessds.app", {"me.magnum.melondualds"})));
    EXPECT_TRUE(nanohotkeys::launchProfiles(profiles, "com.seedlessds.app", {"com.seedlessds.app"}).empty());
    EXPECT_TRUE(nanohotkeys::launchProfiles(profiles, "com.armsx2", {"com.armsx2"}).empty());
}

TEST(FirstGame, LaunchOfAnAppWithoutRulesDoesNothing) {
    const auto profiles = shippedProfiles();
    const std::set<std::string> none;
    EXPECT_TRUE(nanohotkeys::launchProfiles(profiles, "org.vita3k.emulator", none).empty());   // no rules
    EXPECT_TRUE(nanohotkeys::launchProfiles(profiles, "com.example.notes", none).empty());      // no profile
    EXPECT_TRUE(nanohotkeys::launchProfiles(profiles, "*", none).empty());                      // the fallback's
    EXPECT_TRUE(nanohotkeys::launchProfiles(profiles, "", none).empty());
}

TEST(FirstGame, WatermelonDsKeyOnAnAlternateOrChordStays) {
    // The user put F2 (132) on Swap Screens' alternate assignment and F4 (134) as the key held in a
    // chord for Reset: neither key is given to Quick Save or Quick Load (one key, one action); F6 is.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/shared_prefs").c_str(), 0771));
    ASSERT_EQ(0, mkdir((app + "/files").c_str(), 0771));
    spit(app + "/shared_prefs/me.magnum.melondualds_preferences.xml",
         std::string(kHead) + "<map>\n    <long name=\"last_version\" value=\"41\" />\n</map>\n");
    const std::string mine =
        "{\"inputMapper\":[{\"input\":\"SWAP_SCREENS\",\"assignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":99},"
        "\"altAssignment\":{\"type\":\"key\",\"deviceId\":null,\"keyCode\":132}},"
        "{\"input\":\"RESET\",\"assignment\":{\"type\":\"chord\",\"deviceId\":null,\"keyCode\":108,\"modifierKeyCode\":134}},"
        "{\"input\":\"QUICK_SAVE\",\"assignment\":{\"type\":\"none\"}},"
        "{\"input\":\"QUICK_LOAD\",\"assignment\":{\"type\":\"none\"}}],"
        "\"slot2AnalogMapping\":{\"useDeviceFilter\":false}}";
    spit(app + "/files/controller_config.json", mine);
    runProfile("watermelonds", app);
    const std::string got = slurp(app + "/files/controller_config.json");
    EXPECT_EQ("none", melonAssignment(got, "QUICK_SAVE"));
    EXPECT_EQ("none", melonAssignment(got, "QUICK_LOAD"));
    EXPECT_EQ("key:132", melonAssignment(got, "SWAP_SCREENS", "altAssignment"));
    EXPECT_EQ("key:136", melonAssignment(got, "FAST_FORWARD"));
}

TEST(FirstGame, NeverTheAppsOwnFolder) {
    // Whatever "mkdir" says, Nano never makes /data/data/<package> or a folder above it.
    for (const char* d : {"/", "", "/data", "/data/data", "/data/data/", "/data/user", "/data/user/0", "/data/user/10/",
                          "/data/user_de/0"})
        EXPECT_TRUE(nanoprovision::isAppDataRoot(d)) << d;
    for (const char* d : {"/data/data/com.armsx2", "/data/user/0/com.armsx2", "/data/user/0x", "/data/media/0",
                          "/data/data/me.magnum.melondualds/files"})
        EXPECT_FALSE(nanoprovision::isAppDataRoot(d)) << d;
}

namespace {
// The shipped profiles with their /data/data/ files moved below `root` (root/<package> stands for
// the app's own folder), for the launch-time run.
std::vector<nanohotkeys::Profile> profilesUnder(const std::string& root) {
    std::vector<nanohotkeys::Profile> out = shippedProfiles();
    auto moved = [&](const std::string& f) {
        return f.compare(0, 11, "/data/data/") == 0 ? root + "/" + f.substr(11) : f;
    };
    for (auto& p : out) {
        njson::Value* rules = nullptr;
        for (auto& kv : p.json.obj) if (kv.first == "provision") rules = &kv.second;
        if (!rules) continue;
        for (auto& r : rules->arr) {
            r.set("file") = njson::Value::makeString(moved(r.getString("file")));
            if (const njson::Value* req = r.find("requires")) {
                njson::Value q = *req;
                q.set("file") = njson::Value::makeString(moved(req->getString("file")));
                r.set("requires") = q;
            }
        }
    }
    return out;
}

struct Launch {
    std::string root;
    std::vector<nanohotkeys::Profile> profiles;
    nanohotkeys::LaunchInputs in;
    int listed = 0;   // how often the process list was read
    std::set<std::string> procs;
    explicit Launch(const std::set<std::string>& installed) {
        testProperties().clear();
        root = appFolder();
        profiles = profilesUnder(root);
        for (const auto& pkg : installed) mkdir((root + "/" + pkg).c_str(), 0751);
        in.lockPath = root + "/provision.lock";
        in.appRoots = {root + "/"};
        in.waitMs = 100;
        in.nowMs = 5000000;
        in.running = [this]() { listed++; return procs; };
    }
    nanohotkeys::LaunchRun run(const std::string& pkg) { return nanohotkeys::provisionForLaunch(profiles, pkg, in); }
};

long nowMs() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}
}  // namespace

TEST(FirstGame, LaunchRunsTheAppsRules) {
    Launch l({"com.seedlessds.app"});
    ASSERT_TRUE(!l.root.empty());
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("com.seedlessds.app"));
    EXPECT_EQ(1, l.listed);
    EXPECT_NE(std::string::npos, slurp(l.root + "/com.seedlessds.app/shared_prefs/keymap.xml").find("\"s_2\" value=\"132\""));
    EXPECT_EQ("com.seedlessds.app 5000000", testProperties()[nanohotkeys::kLaunchMarkProp]);
}

TEST(FirstGame, LaunchRunsTheRulesUnderEveryRoot) {
    // Linux keeps its emulators' settings in two places (hotkeyLaunchRoots): an app whose files are in
    // the second gets its rules as one in the first does, and an app in neither gets none.
    Launch l({"com.seedlessds.app"});
    ASSERT_TRUE(!l.root.empty());
    l.in.appRoots = {l.root + "/elsewhere/", l.root + "/"};
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("com.seedlessds.app"));
    EXPECT_TRUE(exists(l.root + "/com.seedlessds.app/shared_prefs/keymap.xml"));
    Launch other({"com.seedlessds.app"});
    ASSERT_TRUE(!other.root.empty());
    other.in.appRoots = {other.root + "/elsewhere/", other.root + "/another/"};
    EXPECT_EQ(nanohotkeys::LaunchRun::kNoRules, other.run("com.seedlessds.app"));
    EXPECT_FALSE(exists(other.root + "/com.seedlessds.app/shared_prefs"));
}

TEST(FirstGame, LaunchWaitsForABusyLockThenRuns) {
    // A background run holds the lock and ends 150 ms later: the launch waits for it, then runs.
    Launch l({"me.magnum.melondualds"});
    ASSERT_TRUE(!l.root.empty());
    l.in.waitMs = 3000;
    const int held = open(l.in.lockPath.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(held, 0);
    ASSERT_EQ(0, flock(held, LOCK_EX));
    std::thread bg([held]() { usleep(150000); close(held); });
    const long t0 = nowMs();
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("me.magnum.melondualds"));
    const long took = nowMs() - t0;
    bg.join();
    EXPECT_GE(took, 100);
    EXPECT_LT(took, 2500);
    EXPECT_EQ("key:132", melonAssignment(slurp(l.root + "/me.magnum.melondualds/files/controller_config.json"), "QUICK_SAVE"));
}

TEST(FirstGame, LaunchLockStaysBusy) {
    // The lock stays busy past the wait: the launch goes on without touching the app (the run
    // holding the lock sees the launch mark and leaves the app alone too).
    Launch l({"com.seedlessds.app"});
    ASSERT_TRUE(!l.root.empty());
    const int held = open(l.in.lockPath.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_GE(held, 0);
    ASSERT_EQ(0, flock(held, LOCK_EX));
    const long t0 = nowMs();
    EXPECT_EQ(nanohotkeys::LaunchRun::kBusy, l.run("com.seedlessds.app"));
    const long took = nowMs() - t0;
    close(held);
    EXPECT_GE(took, 100);
    EXPECT_LT(took, 1000);
    EXPECT_EQ(0, l.listed);
    EXPECT_FALSE(exists(l.root + "/com.seedlessds.app/shared_prefs"));
    EXPECT_EQ("com.seedlessds.app 5000000", testProperties()[nanohotkeys::kLaunchMarkProp]);
}

TEST(FirstGame, LaunchOfARunningAppTouchesNothing) {
    Launch l({"com.seedlessds.app"});
    ASSERT_TRUE(!l.root.empty());
    l.procs = {"com.seedlessds.app"};
    EXPECT_EQ(nanohotkeys::LaunchRun::kRunning, l.run("com.seedlessds.app"));
    EXPECT_EQ(1, l.listed);
    EXPECT_FALSE(exists(l.root + "/com.seedlessds.app/shared_prefs"));
}

TEST(FirstGame, LaunchOfAKeptAppTouchesNothing) {
    // A kept app (Keep in background) may be running under a process name the list misses.
    Launch l({"com.armsx2"});
    ASSERT_TRUE(!l.root.empty());
    l.in.kept = true;
    EXPECT_EQ(nanohotkeys::LaunchRun::kKept, l.run("com.armsx2"));
    EXPECT_EQ(0, l.listed);
    EXPECT_FALSE(exists(l.root + "/com.armsx2/shared_prefs"));
    EXPECT_EQ("com.armsx2 5000000", testProperties()[nanohotkeys::kLaunchMarkProp]);   // still marked
}

// CU-DS-SIDE-DEFAULT: the launch step writes SeedlessDS's screens after the rules, so the rules run once
// more when it moved them (nanodsl::beforeLaunch): L3 and R3 are off for this very game, and back with a
// layout of the app's own.
TEST(FirstGame, LaunchOfSeedlessDsFollowsItsLayout) {
    Launch l({"com.seedlessds.app"});
    ASSERT_TRUE(!l.root.empty());
    l.in.state = [&l] {
        nanohotkeys::ProvisionState s;
        s.sidecar = l.root + "/owned";
        return s;
    };
    const std::string dir = l.root + "/com.seedlessds.app/shared_prefs";
    auto bound = [&dir] {
        const std::string keys = slurp(dir + "/keymap.xml");
        return (keys.find("name=\"s_4\"") != std::string::npos ? 1 : 0) + (keys.find("name=\"s_5\"") != std::string::npos ? 1 : 0);
    };
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("com.seedlessds.app"));   // no layout yet: the app's own
    EXPECT_EQ(2, bound());
    const std::string moved = std::string(kHead) + "<map>\n    <float name=\"top_scale\" value=\"2.0\" />\n</map>\n";
    spit(dir + "/ctrl_layout.xml", moved);
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("com.seedlessds.app"));
    EXPECT_EQ(0, bound());
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("com.seedlessds.app"));   // the next game: still off
    EXPECT_EQ(0, bound());
    spit(dir + "/ctrl_layout.xml", std::string(kHead) + "<map>\n    <float name=\"top_scale\" value=\"1.0\" />\n</map>\n");
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("com.seedlessds.app"));
    EXPECT_EQ(2, bound());
}

TEST(FirstGame, LaunchWithHotkeysOffRunsOnlyAlwaysRules) {
    // Universal Hotkeys off: SeedlessDS gets its trigger setting and L3 and R3 (marked "always"), no hotkeys.
    Launch l({"com.seedlessds.app"});
    ASSERT_TRUE(!l.root.empty());
    l.in.hotkeysOn = false;
    ASSERT_EQ(0, mkdir((l.root + "/com.seedlessds.app/shared_prefs").c_str(), 0771));
    spit(l.root + "/com.seedlessds.app/shared_prefs/seedless_config.xml", std::string(kHead) + "<map>\n</map>\n");
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("com.seedlessds.app"));
    const std::string keys = slurp(l.root + "/com.seedlessds.app/shared_prefs/keymap.xml");
    EXPECT_NE(std::string::npos, keys.find("<int name=\"s_4\" value=\"106\" />"));
    EXPECT_NE(std::string::npos, keys.find("<int name=\"s_5\" value=\"107\" />"));
    for (const char* hotkey : {"s_1", "s_2", "s_3"}) EXPECT_EQ(std::string::npos, keys.find(hotkey)) << hotkey;
    const std::string cfg = slurp(l.root + "/com.seedlessds.app/shared_prefs/seedless_config.xml");
    EXPECT_NE(std::string::npos, cfg.find("_AnalogTriggers"));
    EXPECT_EQ(std::string::npos, cfg.find("_DsKeepRatio"));
}

TEST(FirstGame, M64PlayersHaveTheirProfileWithHotkeysOff) {
    // M64Plus FZ's first game on this device: players 2-4 are given the "Thimsy" controller profile with Universal
    // Hotkeys off too, so the profile has to be made then too, or those players have no controller. Player 1
    // keeps the app's own default profile then: the choice of "Thimsy" is for the hotkeys.
    const std::string pkg = "org.mupen64plusae.v3.fzurita";
    for (const bool on : {true, false}) {
        Launch l({pkg});
        ASSERT_TRUE(!l.root.empty());
        nanohotkeys::ProvisionState st;
        st.sidecar = l.root + "/owned";
        l.in.state = [st]() { return st; };
        l.in.hotkeysOn = on;
        EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run(pkg));
        const std::string app = l.root + "/" + pkg;
        const std::string prefs = slurp(app + "/shared_prefs/" + pkg + "_preferences.xml");
        for (const char* player : {"2", "3", "4"})
            EXPECT_NE(std::string::npos,
                      prefs.find(std::string("name=\"controllerProfile") + player + "\">Thimsy</string>")) << player;
        EXPECT_EQ(0u, slurp(app + "/files/Profiles/controller.cfg").find("[Thimsy]\nmap=0:22,"));
        EXPECT_EQ(on, prefs.find("\"controllerProfile1\"") != std::string::npos);
    }
}

TEST(FirstGame, M64DeletedProfileComesBackWithHotkeysOff) {
    // Players 2-4 were given the "Thimsy" profile before and it is gone from controller.cfg: deleted in the
    // app, or never made by an earlier build with Universal Hotkeys off. The next launch adds it, off too.
    const std::string pkg = "org.mupen64plusae.v3.fzurita";
    Launch l({pkg});
    ASSERT_TRUE(!l.root.empty());
    nanohotkeys::ProvisionState st;
    st.sidecar = l.root + "/owned";
    l.in.state = [st]() { return st; };
    l.in.hotkeysOn = false;
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run(pkg));
    const std::string cfg = l.root + "/" + pkg + "/files/Profiles/controller.cfg";
    const std::string prefs = l.root + "/" + pkg + "/shared_prefs/" + pkg + "_preferences.xml";
    const std::string players = slurp(prefs);
    EXPECT_NE(std::string::npos, players.find("name=\"playerMap\""));
    spit(cfg, "[My Pad]\nmap=0:22,\n");
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run(pkg));
    const std::string got = slurp(cfg);
    EXPECT_EQ(0u, got.find("[My Pad]\nmap=0:22,\n"));
    EXPECT_NE(std::string::npos, got.find("[Thimsy]\nmap=0:22,0:-31,"));
    EXPECT_EQ(players, slurp(prefs));
    // A Clear Data: the profile is made again, but the players' settings are set only once on a device
    // (HOTKEYS.md, "onceIfDefault"), so the app keeps its own: no map, every controller is player 1.
    ASSERT_EQ(0, unlink(cfg.c_str()));
    ASSERT_EQ(0, unlink(prefs.c_str()));
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run(pkg));
    EXPECT_EQ(0u, slurp(cfg).find("[Thimsy]\nmap=0:22,0:-31,"));
    EXPECT_EQ(std::string::npos, slurp(prefs).find("playerMap"));
    EXPECT_EQ(std::string::npos, slurp(prefs).find("controllerProfile"));
}

TEST(FirstGame, LaunchL3R3FollowTheCombo) {
    // The launch-time run gives the "stickClicks" rule the same state as the background run
    // (dslayout53-8): with the hotkey combo on L3 + R3 nothing is bound on the first game; once it is
    // not, L3/R3 are bound and recorded in the sidecar, and taken off again when it is.
    Launch l({"me.magnum.melondualds"});
    ASSERT_TRUE(!l.root.empty());
    const std::string sidecar = l.root + "/owned.json";
    nanoowned::testOwnedFiles().erase(sidecar);
    bool onSticks = true;
    int read = 0;
    l.in.state = [&]() {
        read++;
        nanohotkeys::ProvisionState s;
        s.comboOnSticks = onSticks;
        s.sidecar = sidecar;
        return s;
    };
    const std::string file = l.root + "/me.magnum.melondualds/files/controller_config.json";
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("me.magnum.melondualds"));
    EXPECT_EQ(1, read);
    std::string got = slurp(file);
    EXPECT_EQ("key:132", melonAssignment(got, "QUICK_SAVE"));
    EXPECT_EQ("none", melonAssignment(got, "SWAP_SCREENS"));
    EXPECT_EQ("none", melonAssignment(got, "CYCLE_LAYOUT"));
    nanoowned::FileRecord rec;
    EXPECT_FALSE(nanoowned::fileRecord(sidecar, file + "#l3r3", &rec));
    onSticks = false;
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("me.magnum.melondualds"));
    got = slurp(file);
    EXPECT_EQ("key:106", melonAssignment(got, "SWAP_SCREENS"));
    EXPECT_EQ("key:107", melonAssignment(got, "CYCLE_LAYOUT"));
    ASSERT_TRUE(nanoowned::fileRecord(sidecar, file + "#l3r3", &rec));
    EXPECT_EQ("106", rec.values["SWAP_SCREENS"]);
    onSticks = true;
    EXPECT_EQ(nanohotkeys::LaunchRun::kDone, l.run("me.magnum.melondualds"));
    got = slurp(file);
    EXPECT_EQ("none", melonAssignment(got, "SWAP_SCREENS"));
    EXPECT_EQ("key:132", melonAssignment(got, "QUICK_SAVE"));
    EXPECT_FALSE(nanoowned::fileRecord(sidecar, file + "#l3r3", &rec));
    // Read only when rules run: not for a running or kept app, nor for one without rules.
    l.procs = {"me.magnum.melondualds"};
    EXPECT_EQ(nanohotkeys::LaunchRun::kRunning, l.run("me.magnum.melondualds"));
    l.procs.clear();
    l.in.kept = true;
    EXPECT_EQ(nanohotkeys::LaunchRun::kKept, l.run("me.magnum.melondualds"));
    l.in.kept = false;
    EXPECT_EQ(nanohotkeys::LaunchRun::kNoRules, l.run("org.vita3k.emulator"));
    EXPECT_EQ(3, read);
    nanoowned::testOwnedFiles().erase(sidecar);
}

TEST(FirstGame, LaunchOfAnAppWithoutPrivateRulesDoesNothing) {
    // Vita3K has no rules (hakuX has had its player-slot rule since padmerge56): no mark, no lock. Dolphin's rules are on shared storage: marked (the
    // background run leaves it alone while it starts), but nothing done at the launch.
    Launch l({});
    ASSERT_TRUE(!l.root.empty());
    EXPECT_EQ(nanohotkeys::LaunchRun::kNoRules, l.run("org.vita3k.emulator"));
    EXPECT_EQ(0u, testProperties().count(nanohotkeys::kLaunchMarkProp));
    EXPECT_EQ(nanohotkeys::LaunchRun::kNoRules, l.run("org.dolphinemu.dolphinemu"));
    EXPECT_EQ("org.dolphinemu.dolphinemu 5000000", testProperties()[nanohotkeys::kLaunchMarkProp]);
    EXPECT_EQ(nanohotkeys::LaunchRun::kNoRules, l.run(""));
    EXPECT_EQ(0, l.listed);
    EXPECT_FALSE(exists(l.in.lockPath));
}

TEST(FirstGame, LaunchMarkCovers) {
    // provision() skips a profile whose app was launched in the last 10 s.
    const auto profiles = shippedProfiles();
    const nanohotkeys::Profile* dol = nullptr;
    for (const auto& p : profiles) if (p.id == "dolphin") dol = &p;
    ASSERT_TRUE(dol);
    EXPECT_TRUE(nanohotkeys::launchMarkCovers("org.dolphinemu.mmjr 1000", *dol, 1000));
    EXPECT_TRUE(nanohotkeys::launchMarkCovers("org.dolphinemu.dolphinemu 1000", *dol, 10999));
    EXPECT_FALSE(nanohotkeys::launchMarkCovers("org.dolphinemu.dolphinemu 1000", *dol, 11000));   // too old
    EXPECT_FALSE(nanohotkeys::launchMarkCovers("org.dolphinemu.dolphinemu 1000", *dol, 999));     // a later boot
    EXPECT_FALSE(nanohotkeys::launchMarkCovers("com.seedlessds.app 1000", *dol, 1000));
    EXPECT_FALSE(nanohotkeys::launchMarkCovers("org.dolphinemu.dolphinemu", *dol, 1000));
    EXPECT_FALSE(nanohotkeys::launchMarkCovers("org.dolphinemu.dolphinemu 1x", *dol, 1000));
    EXPECT_FALSE(nanohotkeys::launchMarkCovers("", *dol, 1000));
}
