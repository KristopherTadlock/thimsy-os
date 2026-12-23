// Nano's provisioning (NanoHotkeys.cpp provisionFile) run on the host with the shipped M64Plus FZ
// profile's rules (m64hk53), for tests/unit/test_m64_hotkeys.py: the "Thimsy" controller profile in
// files/Profiles/controller.cfg (made with its folder when M64Plus FZ has none) and the profile
// choice controllerProfile1, set only when unset and only once the profile is there. THIMSY_HOTKEYS
// names the profiles' folder (mods/hotkeys), and THIMSY_WORK a folder for the app's stand-in.

#include <gtest/gtest.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>

#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include "NanoHotkeys.h"
#include "NanoJson.h"

using namespace android;

// SELinux labels on the host: the host's folders have none, so these stand in for libc's getxattr
// and fsetxattr (this program's own symbols win over libc's). With gLabel set, every folder Nano
// reads through /proc/self/fd/ has that label; gLabelled records what Nano gave each new file or
// folder (by its path at the time), and gRefuse makes every labelling fail.
namespace {
std::string gLabel;
bool gRefuse = false;
int gRefuseWith = EACCES;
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

// A file's own label (lgetxattr on /proc/self/fd/<folder>/<name>), by its real path: none unless a
// test puts one in gFileLabels (a label an earlier build left).
std::map<std::string, std::string> gFileLabels;

extern "C" ssize_t lgetxattr(const char* path, const char* name, void* value, size_t size) __THROW {
    std::string real;
    if (strcmp(name, "security.selinux") == 0 && strncmp(path, "/proc/self/fd/", 14) == 0) {
        const char* slash = strchr(path + 14, '/');
        if (slash) real = fdPath(atoi(path + 14)) + slash;
    }
    const auto it = gFileLabels.find(real);
    if (real.empty() || it == gFileLabels.end()) { errno = ENODATA; return -1; }
    if (size < it->second.size() + 1) { errno = ERANGE; return -1; }
    memcpy(value, it->second.c_str(), it->second.size() + 1);
    return (ssize_t)it->second.size() + 1;
}

extern "C" int fsetxattr(int fd, const char* name, const void* value, size_t size, int) __THROW {
    if (gRefuse || strcmp(name, "security.selinux") != 0) { errno = gRefuseWith; return -1; }
    gLabelled[fdPath(fd)] = std::string(static_cast<const char*>(value), size ? size - 1 : 0);
    return 0;
}

namespace {

// The label an app's own data has on the Cube (its category pair), for the label tests.
const char kAppLabel[] = "u:object_r:app_data_file:s0:c512,c768";

struct LabelScope {
    explicit LabelScope(bool refuse = false) { gLabel = kAppLabel; gRefuse = refuse; gLabelled.clear(); }
    ~LabelScope() { gLabel.clear(); gRefuse = false; gRefuseWith = EACCES; gLabelled.clear(); gFileLabels.clear(); }
};

const char kCfg[] = "/data/data/org.mupen64plusae.v3.fzurita/files/Profiles/controller.cfg";
const char kPrefs[] =
    "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml";
const char kHead[] = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n";

// M64Plus FZ 3.0.335's built-in "Android Gamepad" map (assets/mupen64plus_data/profiles/controller.cfg),
// the profile a pad gets when none was picked.
const char kGamepadMap[] =
    "0:22,0:-31,1:21,1:-32,2:20,2:-33,3:19,3:-34,4:107,4:108,4:66,5:104,5:106,5:-35,5:-47,5:-37,5:40,6:99,6:42,"
    "7:96,7:41,8:-23,8:43,9:-24,9:38,10:-29,10:39,11:-30,11:37,12:103,12:44,13:102,13:55,16:-1,16:32,17:-2,17:29,"
    "18:-3,18:47,19:-4,19:51,32:97,32:100,32:111,";

// The "Thimsy" section as Nano writes it: the default map plus save slot (21) on F2, load slot (22)
// on F4 and fast forward (26) on F6, in M64Plus FZ's own "key=value" form.
std::string thimsySection() {
    return std::string("[Thimsy]\n") + "map=" + kGamepadMap + "21:132,22:134,26:136,\n" +
           "deadzone=0\nsensitivity_x=100\nsensitivity_y=100\n";
}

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

// A new folder standing in for /data/data/org.mupen64plusae.v3.fzurita, in THIMSY_WORK (else /tmp),
// with files/ and shared_prefs/ as an app that has run has them (drwxrwx--x).
std::string appFolder(bool withFiles = true) {
    const char* work = getenv("THIMSY_WORK");
    std::string tmpl = std::string(work && *work ? work : "/tmp") + "/m64-XXXXXX";
    const char* d = mkdtemp(&tmpl[0]);
    if (!d) return "";
    const std::string app = d;
    for (const char* sub : {"/files", "/shared_prefs"}) {
        if (!withFiles && std::string(sub) == "/files") continue;
        if (mkdir((app + sub).c_str(), 0771) != 0 || chmod((app + sub).c_str(), 0771) != 0) return "";
    }
    return app;
}

// The profile's rule for `device`, with its "requires" file moved to the stand-in folder `app`.
bool rule(const std::string& device, const std::string& app, njson::Value* out) {
    const char* dir = getenv("THIMSY_HOTKEYS");
    njson::Value profile;
    if (!dir || !njson::parse(slurp(std::string(dir) + "/mupen64plus-fz.json"), &profile)) return false;
    const njson::Value* rules = profile.find("provision");
    if (!rules) return false;
    for (const auto& r : rules->arr) {
        if (r.getString("file") != device) continue;
        *out = r;
        if (const njson::Value* req = r.find("requires")) {
            njson::Value moved = *req;
            const std::string prefix = "/data/data/org.mupen64plusae.v3.fzurita";
            const std::string f = req->getString("file");
            if (f.compare(0, prefix.size(), prefix) == 0)
                moved.set("file") = njson::Value::makeString(app + f.substr(prefix.size()));
            out->set("requires") = moved;
        }
        return true;
    }
    return false;
}

void provisionCfg(const std::string& app) {
    njson::Value r;
    ASSERT_TRUE(rule(kCfg, app, &r));
    nanohotkeys::provisionFile(app + "/files/Profiles/controller.cfg", r);
}

void provisionPrefs(const std::string& app) {
    njson::Value r;
    ASSERT_TRUE(rule(kPrefs, app, &r));
    nanohotkeys::provisionFile(app + "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml", r);
}

// The owner's preferences: M64Plus FZ's own, with no profile picked (no controllerProfile1).
std::string ownerPrefs() {
    return std::string(kHead) +
           "<map>\n"
           "    <boolean name=\"holdButtonForMenu\" value=\"true\" />\n"
           "    <string name=\"gameDataStorageType\">internal</string>\n"
           "    <int name=\"appVersion\" value=\"335\" />\n"
           "</map>\n";
}

}  // namespace

TEST(M64Provision, ProfileMadeWithItsFolder) {
    // The owner's Cube: files/ is there, files/Profiles is not (no custom profile saved yet).
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    provisionCfg(app);
    struct stat files, profiles, cfg;
    ASSERT_EQ(0, stat((app + "/files").c_str(), &files));
    ASSERT_EQ(0, lstat((app + "/files/Profiles").c_str(), &profiles));
    EXPECT_TRUE(S_ISDIR(profiles.st_mode));
    EXPECT_EQ(files.st_mode & 0777, profiles.st_mode & 0777);   // drwxrwx--x, as files/
    EXPECT_EQ(files.st_uid, profiles.st_uid);
    EXPECT_EQ(files.st_gid, profiles.st_gid);
    const std::string file = app + "/files/Profiles/controller.cfg";
    ASSERT_EQ(0, lstat(file.c_str(), &cfg));
    EXPECT_EQ(0660u, cfg.st_mode & 0777u);
    EXPECT_EQ(files.st_uid, cfg.st_uid);
    EXPECT_EQ(thimsySection(), slurp(file));
    // Again: nothing changes.
    provisionCfg(app);
    EXPECT_EQ(thimsySection(), slurp(file));
    EXPECT_FALSE(exists(file + ".nanohotkeys"));
}

TEST(M64Provision, FilesFolderMadeToo) {
    // hkfirst53: M64Plus FZ never started (just installed, or its data cleared) and Nano launches a
    // game: files/ and files/Profiles are made (mkdir 2), each like the folder above it, then the
    // profile, so the first game already has the hotkeys.
    const std::string app = appFolder(false);
    ASSERT_TRUE(!app.empty());
    provisionCfg(app);
    struct stat top, files, profiles;
    ASSERT_EQ(0, stat(app.c_str(), &top));
    ASSERT_EQ(0, lstat((app + "/files").c_str(), &files));
    ASSERT_EQ(0, lstat((app + "/files/Profiles").c_str(), &profiles));
    EXPECT_TRUE(S_ISDIR(files.st_mode));
    EXPECT_EQ(top.st_mode & 0777, files.st_mode & 0777);
    EXPECT_EQ(top.st_mode & 0777, profiles.st_mode & 0777);
    EXPECT_EQ(top.st_uid, profiles.st_uid);
    EXPECT_EQ(thimsySection(), slurp(app + "/files/Profiles/controller.cfg"));
}

TEST(M64Provision, NoAppFolderNothingMade) {
    // M64Plus FZ not installed: its own folder is not there, and no folder above files/ is ever made.
    const std::string app = appFolder(false);
    ASSERT_TRUE(!app.empty());
    njson::Value r;
    ASSERT_TRUE(rule(kCfg, app, &r));
    nanohotkeys::provisionFile(app + "/gone/files/Profiles/controller.cfg", r);
    EXPECT_FALSE(exists(app + "/gone"));
}

TEST(M64Provision, WithoutMkdirNoFolderNoFile) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    njson::Value r;
    ASSERT_TRUE(rule(kCfg, app, &r));
    ASSERT_TRUE(r.getBool("mkdir"));
    r.set("mkdir") = njson::Value::makeBool(false);
    nanohotkeys::provisionFile(app + "/files/Profiles/controller.cfg", r);
    EXPECT_FALSE(exists(app + "/files/Profiles"));
}

TEST(M64Provision, UsersProfilesStayByteForByte) {
    // A controller.cfg M64Plus FZ saved (ConfigFile.save: "key=value", sections as the user made them).
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/files/Profiles").c_str(), 0700));
    const std::string file = app + "/files/Profiles/controller.cfg";
    const std::string mine = std::string("[My Pad]\nmap=") + kGamepadMap + "21:99,\ndeadzone=5\nsensitivity_x=100\n" +
                             "sensitivity_y=100\n\n[Couch]\nmap=0:22,1:21,\ndeadzone=0\nsensitivity_x=100\n" +
                             "sensitivity_y=100\n";
    spit(file, mine);
    chmod(file.c_str(), 0600);
    provisionCfg(app);
    const std::string got = slurp(file);
    ASSERT_GE(got.size(), mine.size());
    EXPECT_EQ(mine, got.substr(0, mine.size()));
    EXPECT_EQ(thimsySection(), got.substr(mine.size()));
    struct stat st;
    ASSERT_EQ(0, stat(file.c_str(), &st));
    EXPECT_EQ(0600u, st.st_mode & 0777u);   // an edited file keeps its mode
}

TEST(M64Provision, UsersThimsyMapStays) {
    // The user changed the "Thimsy" profile in M64Plus FZ: add mode leaves every value it has.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/files/Profiles").c_str(), 0700));
    const std::string file = app + "/files/Profiles/controller.cfg";
    const std::string mine = "[Thimsy]\nmap=0:22,7:96,21:132,\ndeadzone=7\nsensitivity_x=90\nsensitivity_y=100\n";
    spit(file, mine);
    provisionCfg(app);
    EXPECT_EQ(mine, slurp(file));
}

TEST(M64Provision, ProfileChosenOnlyWhenUnsetAndThere) {
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string prefs = app + "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml";
    spit(prefs, ownerPrefs());
    // No Thimsy profile yet: the choice stays unset (a missing profile would leave no controller).
    provisionPrefs(app);
    EXPECT_EQ(ownerPrefs(), slurp(prefs));
    provisionCfg(app);
    provisionPrefs(app);
    std::string want = ownerPrefs();
    want.insert(want.find("</map>"), "    <string name=\"controllerProfile1\">Thimsy</string>\n");
    EXPECT_EQ(want, slurp(prefs));
    provisionPrefs(app);
    EXPECT_EQ(want, slurp(prefs));
}

TEST(M64Provision, UsersProfileChoiceStays) {
    // "" (controller off), a built-in ("Xbox") and a profile of the user's own are all kept.
    for (const char* choice : {"", "Xbox", "My Pad"}) {
        const std::string app = appFolder();
        ASSERT_TRUE(!app.empty());
        provisionCfg(app);
        const std::string prefs = app + "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml";
        const std::string mine = std::string(kHead) + "<map>\n    <string name=\"controllerProfile1\">" + choice +
                                 "</string>\n</map>\n";
        spit(prefs, mine);
        provisionPrefs(app);
        EXPECT_EQ(mine, slurp(prefs)) << choice;
    }
}

TEST(M64Provision, PrefsMadeWhenMissing) {
    // hkfirst53: no preferences yet (a first launch from Nano right after an install or a Clear
    // Data): made as Android writes an empty one, with the choice; M64Plus FZ adds its own defaults
    // beside it (setDefaultValues sets only missing keys).
    const std::string app = appFolder(false);
    ASSERT_TRUE(!app.empty());
    provisionCfg(app);
    provisionPrefs(app);
    EXPECT_EQ(std::string(kHead) + "<map>\n    <string name=\"controllerProfile1\">Thimsy</string>\n</map>\n",
              slurp(app + "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml"));
}

TEST(M64Provision, NoProfileNoPrefsMade) {
    // The profile could not be made: no preferences are made either (the choice needs the profile).
    const std::string app = appFolder(false);
    ASSERT_TRUE(!app.empty());
    provisionPrefs(app);
    EXPECT_FALSE(exists(app + "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml"));
}

TEST(M64Provision, ProfileDeletedIsAddedBack) {
    // The user deleted "Thimsy" in M64Plus FZ (its other profiles stay, controllerProfile1 still
    // names Thimsy): Nano's next run puts the profile back after them, and leaves the choice.
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/files/Profiles").c_str(), 0700));
    const std::string file = app + "/files/Profiles/controller.cfg";
    const std::string mine = "[My Pad]\nmap=0:22,1:21,\ndeadzone=0\nsensitivity_x=100\nsensitivity_y=100\n";
    spit(file, mine);
    const std::string prefs = app + "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml";
    const std::string chosen = std::string(kHead) + "<map>\n    <string name=\"controllerProfile1\">Thimsy</string>\n</map>\n";
    spit(prefs, chosen);
    provisionCfg(app);
    provisionPrefs(app);
    EXPECT_EQ(mine + thimsySection(), slurp(file));
    EXPECT_EQ(chosen, slurp(prefs));
}

TEST(M64Provision, NewFolderAndFileTakeTheAppsLabel) {
    // A device that enforces SELinux: the app can only open files/Profiles and controller.cfg with
    // its own label (and category pair), which Nano copies from the folder above each one.
    LabelScope labels;
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    provisionCfg(app);
    ASSERT_TRUE(exists(app + "/files/Profiles/controller.cfg"));
    char real[4096];
    ASSERT_TRUE(realpath((app + "/files/Profiles").c_str(), real));
    const std::string profiles = real;
    EXPECT_EQ(kAppLabel, gLabelled[profiles]);
    EXPECT_EQ(kAppLabel, gLabelled[profiles + "/controller.cfg.nanohotkeys"]);   // the new file, before its rename
    EXPECT_EQ(2u, gLabelled.size());
}

TEST(M64Provision, EditedFileTakesTheFoldersLabel) {
    // An existing controller.cfg (the user's profiles): the edit, a new file renamed over it, takes
    // the folder's label too (review54: Nano's own would lack the app's categories, and a file an
    // earlier build rewrote with Nano's label gets the app's back).
    LabelScope labels;
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/files/Profiles").c_str(), 0700));
    const std::string file = app + "/files/Profiles/controller.cfg";
    spit(file, "[My Pad]\nmap=0:22,\ndeadzone=0\nsensitivity_x=100\nsensitivity_y=100\n");
    char real[4096];
    ASSERT_TRUE(realpath(file.c_str(), real));
    gFileLabels[real] = "u:object_r:app_data_file:s0";   // as an earlier build's rewrite left it: no categories
    provisionCfg(app);
    EXPECT_NE(std::string::npos, slurp(file).find("[Thimsy]"));
    EXPECT_EQ(kAppLabel, gLabelled[std::string(real) + ".nanohotkeys"]);
    EXPECT_EQ(1u, gLabelled.size());
}

TEST(M64Provision, FolderThatCantBeLabelledIsRemoved) {
    // No label for files/Profiles: the folder goes again, so no controller.cfg and no profile choice.
    LabelScope labels(true);
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    const std::string prefs = app + "/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml";
    spit(prefs, ownerPrefs());
    provisionCfg(app);
    provisionPrefs(app);
    EXPECT_FALSE(exists(app + "/files/Profiles"));
    EXPECT_EQ(ownerPrefs(), slurp(prefs));
}

TEST(M64Provision, FileThatCantBeLabelledIsStillMade) {
    // Best effort for a file, as for the BIOS files (a folder on shared storage may refuse labels):
    // with files/Profiles already there, controller.cfg is made all the same.
    LabelScope labels(true);
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/files/Profiles").c_str(), 0700));
    provisionCfg(app);
    EXPECT_EQ(thimsySection(), slurp(app + "/files/Profiles/controller.cfg"));
    EXPECT_FALSE(exists(app + "/files/Profiles/controller.cfg.nanohotkeys"));
}

TEST(M64Provision, FullDiskKeepsTheOldFile) {
    // The disk has no room for the new file's label: the user's controller.cfg stays, not one the app cannot open.
    LabelScope labels(true);
    gRefuseWith = ENOSPC;
    const std::string app = appFolder();
    ASSERT_TRUE(!app.empty());
    ASSERT_EQ(0, mkdir((app + "/files/Profiles").c_str(), 0700));
    const std::string file = app + "/files/Profiles/controller.cfg";
    const std::string mine = "[My Pad]\nmap=0:22,\n";
    spit(file, mine);
    provisionCfg(app);
    EXPECT_EQ(mine, slurp(file));
    EXPECT_FALSE(exists(file + ".nanohotkeys"));
    gRefuse = false;   // room again: the next run writes it
    provisionCfg(app);
    EXPECT_NE(std::string::npos, slurp(file).find("[Thimsy]"));
}
