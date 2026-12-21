// Thimsy's Wii Remote layouts for Dolphin (NanoDolphinWii.h, wiictl53): the shipped profiles and the
// per-game table (test/fixtures/dolphinwii, the copy tools/dolphin-wii/wii_layouts.py writes of
// mods/dolphin-wii), each checked against the pad's input names and the position rule; then the run
// over a scratch Config folder, one concrete case per test, with the owner's WiimoteNew.ini of
// 2026-12-16 (Wii Remote 1 with no binds, the Android motion-sensor defaults).

#include <gtest/gtest.h>

#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "NanoDolphinWii.h"
#include "NanoOwnedFiles.h"
#include "NanoTriggerPins.h"
#include "nano_test_fs.h"

using namespace android;

namespace {

const char kPad[] = "Xbox Wireless Controller";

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

bool exists(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

const dolwii::Data& data() {
    static dolwii::Data d = [] {
        dolwii::Data x;
        std::string why;
        EXPECT_TRUE(dolwii::loadData(nanotest::fixture("dolphinwii"), &x, &why)) << why;
        return x;
    }();
    return d;
}

std::string owner() { return slurp(nanotest::fixture("dolphinwii/owner/WiimoteNew.ini")); }

// One root under t: <t>/files/Config and <t>/files/GameSettings, the sidecar beside them.
dolwii::Places places(const nanotest::TempDir& t, const std::string& files = "files") {
    dolwii::Places p;
    p.roots.push_back({t / (files + "/Config"), t / (files + "/GameSettings")});
    p.data = data();
    p.padName = kPad;
    p.sidecar = t / "owned.json";
    return p;
}

std::string prof(const nanotest::TempDir& t, const std::string& name) {
    return t / ("files/Config/Profiles/Wiimote/" + name + ".ini");
}
std::string gs(const nanotest::TempDir& t, const std::string& id3) { return t / ("files/GameSettings/" + id3 + ".ini"); }

const dolwii::Game* game(const std::string& id3) {
    for (const auto& g : data().games)
        if (g.id3 == id3) return &g;
    return nullptr;
}

std::string value(const std::vector<std::pair<std::string, std::string>>& lines, const std::string& key) {
    for (const auto& kv : lines)
        if (kv.first == key) return kv.second;
    return std::string();
}

// ---- profile lint ----

// Every key Dolphin 2609 reads in a Wii Remote profile (WiimoteEmu.cpp, Nunchuk.cpp, Classic.cpp and
// the Cursor, Force, Shake and Tilt groups): a key spelled otherwise is silently ignored.
const std::set<std::string>& knownKeys() {
    static const std::set<std::string> k = [] {
        std::set<std::string> s = {"Device", "Extension", "Rumble/Motor", "Options/Sideways Wiimote",
                                   "Options/Upright Wiimote", "Options/Speaker Pan", "Options/Battery",
                                   "Hotkeys/Sideways Toggle", "Hotkeys/Upright Toggle", "Hotkeys/Sideways Hold",
                                   "Hotkeys/Upright Hold"};
        for (const char* b : {"A", "B", "1", "2", "-", "+", "Home"}) s.insert(std::string("Buttons/") + b);
        for (const char* d : {"Up", "Down", "Left", "Right"}) s.insert(std::string("D-Pad/") + d);
        for (const char* i : {"Up", "Down", "Left", "Right", "Hide", "Recenter", "Relative Input Hold", "Dead Zone",
                              "Relative Input", "Auto-Hide", "Vertical Offset", "Total Yaw", "Total Pitch"})
            s.insert(std::string("IR/") + i);
        for (const std::string pre : {"", "Nunchuk/"}) {
            for (const char* x : {"X", "Y", "Z", "Intensity", "Frequency"}) s.insert(pre + "Shake/" + x);
            for (const char* x : {"Forward", "Backward", "Left", "Right", "Modifier", "Angle", "Velocity"})
                s.insert(pre + "Tilt/" + x);
            for (const char* x : {"Up", "Down", "Left", "Right", "Forward", "Backward", "Distance", "Speed",
                                  "Return Speed", "Angle"})
                s.insert(pre + "Swing/" + x);
        }
        for (const char* x : {"C", "Z"}) s.insert(std::string("Nunchuk/Buttons/") + x);
        for (const char* d : {"Up", "Down", "Left", "Right"}) {
            s.insert(std::string("Nunchuk/Stick/") + d);
            s.insert(std::string("Classic/Left Stick/") + d);
            s.insert(std::string("Classic/Right Stick/") + d);
            s.insert(std::string("Classic/D-Pad/") + d);
        }
        for (const char* b : {"A", "B", "X", "Y", "ZL", "ZR", "-", "+", "Home"}) s.insert(std::string("Classic/Buttons/") + b);
        for (const char* t : {"L", "R", "L-Analog", "R-Analog"}) s.insert(std::string("Classic/Triggers/") + t);
        return s;
    }();
    return k;
}

// The built-in pad's names as Dolphin's Android backend gives them (gammapad's Xbox pad): the face
// buttons, shoulders, stick clicks, Start, Select, both sticks, the hat and the analog triggers.
const std::set<std::string>& padNames() {
    static const std::set<std::string> n = {
        "Button A", "Button B", "Button X", "Button Y", "Button L1", "Button R1", "Button L3", "Button R3", "Start",
        "Select", "Axis 0-", "Axis 0+", "Axis 1-", "Axis 1+", "Axis 11-", "Axis 11+", "Axis 14-", "Axis 14+",
        "Axis 15-", "Axis 15+", "Axis 16-", "Axis 16+", "Axis 17+", "Axis 18+"};
    return n;
}

// The inputs an expression names: `quoted` names, and bare words other than Dolphin's functions.
std::vector<std::string> inputsOf(const std::string& expr) {
    std::vector<std::string> out;
    std::string word;
    for (size_t i = 0; i < expr.size(); i++) {
        const char c = expr[i];
        if (c == '`') {
            const size_t e = expr.find('`', i + 1);
            if (e == std::string::npos) { out.push_back(expr.substr(i)); break; }
            out.push_back(expr.substr(i + 1, e - i - 1));
            i = e;
        } else if (isalnum((unsigned char)c)) {
            word += c;
            continue;
        }
        if (!word.empty() && word != "toggle") out.push_back(word);
        word.clear();
    }
    if (!word.empty() && word != "toggle") out.push_back(word);
    return out;
}

bool isNumber(const std::string& v) {
    char* e = nullptr;
    strtod(v.c_str(), &e);
    return !v.empty() && e && *e == '\0';
}

void lint(const std::string& name) {
    SCOPED_TRACE(name);
    const dolwii::Profile* p = data().profile(name);
    ASSERT_NE(nullptr, p);
    EXPECT_EQ(0u, p->text.find("# Thimsy profile v1\n[Profile]\n"));
    EXPECT_EQ(std::string::npos, p->text.find('\r'));
    const auto lines = dolwii::profileLines(*p, kPad);
    ASSERT_FALSE(lines.empty());
    EXPECT_EQ(std::string("Android/1/") + kPad, value(lines, "Device"));
    std::set<std::string> seen;
    for (const auto& kv : lines) {
        SCOPED_TRACE(kv.first + " = " + kv.second);
        EXPECT_TRUE(knownKeys().count(kv.first) > 0);
        EXPECT_TRUE(seen.insert(kv.first).second);   // no key twice (Dolphin keeps the last)
        if (kv.first == "Device" || kv.first == "Extension" || kv.first == "Rumble/Motor") continue;
        if (kv.second == "True" || kv.second == "False" || isNumber(kv.second)) continue;
        const auto ins = inputsOf(kv.second);
        EXPECT_FALSE(ins.empty());
        for (const auto& in : ins) {
            EXPECT_TRUE(padNames().count(in) > 0) << in;
            // Never the trigger keys (the pad sends the axes only), Mode, the Anbernic button (F10:
            // the Quick Menu stays reachable) or Thimsy's virtual hotkey keys.
            for (const char* banned : {"Button L2", "Button R2", "Mode", "F10", "Virtual F2", "Virtual F4", "Virtual F6"})
                EXPECT_NE(std::string(banned), in);
        }
    }
    EXPECT_EQ("`Android/0/Device Sensors:Motor 0`", value(lines, "Rumble/Motor"));
    // The game's two IMU sensors are not bound: the Cube has none, and their polling stops.
    for (const auto& kv : lines) EXPECT_EQ(std::string::npos, kv.first.find("IMU"));
    // Nothing for the trigger-pin step to move (it rewrites `Button L2`/`Button R2` in Dolphin's files).
    std::string text = dolwii::profileText(*p, kPad);
    EXPECT_FALSE(trigpins::dolphinPins(&text, kPad));
    EXPECT_EQ(dolwii::profileText(*p, kPad), text);
}

}  // namespace

// ---- the shipped data ----

TEST(DolphinWiiData, TheTableAndItsProfilesLoad) {
    EXPECT_EQ(12u, data().profiles.size());
    EXPECT_EQ(33u, data().games.size());
    for (const char* n : {"Thimsy Nunchuk", "Thimsy Sideways", "Thimsy Classic", "Thimsy NSMB Wii", "Thimsy Mario Galaxy",
                          "Thimsy Twilight Princess", "Thimsy Skyward Sword", "Thimsy Metroid Prime 3",
                          "Thimsy Metroid Other M", "Thimsy Gestures", "Thimsy Nunchuk Plus", "Thimsy Sluggers"})
        EXPECT_NE(nullptr, data().profile(n)) << n;
}

// Every games.json entry names a shipped profile (or "default"), and its id is 3 letters.
TEST(DolphinWiiData, EveryGameNamesAShippedProfile) {
    std::set<std::string> ids;
    for (const auto& g : data().games) {
        SCOPED_TRACE(g.id3);
        EXPECT_EQ(3u, g.id3.size());
        EXPECT_TRUE(ids.insert(g.id3).second);
        EXPECT_TRUE(g.profile == "default" || data().profile(g.profile) != nullptr);
        // The GameCube pad is unplugged exactly for the Classic Controller games.
        EXPECT_EQ(g.profile == "Thimsy Classic" ? 0 : -1, g.sidevice0);
    }
}

// The owner's 34 Wii discs (33 games, Monster Hunter Tri twice), by the id in each disc's header
// (wiidev/ids.txt, read on the Cube 2026-12-16): every one is in the table.
TEST(DolphinWiiData, TheTableCoversEveryOwnerGame) {
    const char* const kOwner[] = {"RUUE01", "SF8E01", "RFEE01", "RHMEE9", "RHOE8P", "SUKE01", "SLSEXJ", "SOUE01",
                                  "RZDE01", "RMCE01", "R4QE01", "RMBE01", "R3OE01", "RM3E01", "RMHE08", "RMHE08",
                                  "RKME5D", "RX9E69", "SMNE01", "RPBE01", "SOJE41", "R5WEA4", "R2VE01", "SNCE8P",
                                  "SPDE52", "RSTE64", "SFUE64", "RMGE01", "SB4E01", "R8PE01", "STKE08", "RH8E4F",
                                  "S3XE78", "SX4E01"};
    int files = 0;
    for (const char* id6 : kOwner) {
        const dolwii::Game* g = game(std::string(id6).substr(0, 3));
        EXPECT_NE(nullptr, g) << id6;
    }
    for (const auto& g : data().games) files += g.profile != "default";
    // The four Nunchuk games use Wii Remote 1 (no file): 29 files for 33 games.
    EXPECT_EQ(29, files);
    for (const char* id3 : {"RUU", "RHM", "RHO", "R4Q"}) EXPECT_EQ("default", game(id3)->profile) << id3;
}

TEST(DolphinWiiData, GameFileText) {
    EXPECT_EQ("# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = Thimsy Classic\n[Core]\nSIDevice0 = 0\n",
              dolwii::gameText(*game("RMC")));
    EXPECT_EQ("# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = Thimsy Skyward Sword\n",
              dolwii::gameText(*game("SOU")));
}

// The history holds every shipped text's hash, the current ones included.
TEST(DolphinWiiData, HistoryHasTheShippedHashes) {
    for (const auto& p : data().profiles)
        EXPECT_TRUE(dolwii::shippedHash(data(), p.name + ".ini", dolwii::textHash(p.text, ""))) << p.name;
    for (const auto& g : data().games)
        if (g.profile != "default")
            EXPECT_TRUE(dolwii::shippedHash(data(), "GameSettings/" + g.id3 + ".ini",
                                            nanoowned::sha256Hex(dolwii::gameText(g)))) << g.id3;
}

TEST(DolphinWiiLint, Nunchuk) { lint("Thimsy Nunchuk"); }
TEST(DolphinWiiLint, Sideways) { lint("Thimsy Sideways"); }
TEST(DolphinWiiLint, Classic) { lint("Thimsy Classic"); }
TEST(DolphinWiiLint, NsmbWii) { lint("Thimsy NSMB Wii"); }
TEST(DolphinWiiLint, MarioGalaxy) { lint("Thimsy Mario Galaxy"); }
TEST(DolphinWiiLint, TwilightPrincess) { lint("Thimsy Twilight Princess"); }
TEST(DolphinWiiLint, SkywardSword) { lint("Thimsy Skyward Sword"); }
TEST(DolphinWiiLint, MetroidPrime3) { lint("Thimsy Metroid Prime 3"); }
TEST(DolphinWiiLint, MetroidOtherM) { lint("Thimsy Metroid Other M"); }
TEST(DolphinWiiLint, Gestures) { lint("Thimsy Gestures"); }
TEST(DolphinWiiLint, NunchukPlus) { lint("Thimsy Nunchuk Plus"); }
TEST(DolphinWiiLint, Sluggers) { lint("Thimsy Sluggers"); }

// The position rule (controller_layout_plan.md: Wii A on the bottom button; sideways 2 = right,
// 1 = bottom; the Classic Controller by the SNES rule), for ABXY Swap off: gammapad's swap moves
// every `Button A` bind with the button, as for every other emulator.
TEST(DolphinWiiLint, ThePositionRule) {
    const auto n = dolwii::profileLines(*data().profile("Thimsy Nunchuk"), kPad);
    EXPECT_EQ("`Button A`", value(n, "Buttons/A"));
    EXPECT_EQ("`Axis 18+` | `Button B`", value(n, "Buttons/B"));   // the remote's trigger on R2
    EXPECT_EQ("`Button L1`", value(n, "Nunchuk/Buttons/C"));         // C above Z, as on the Nunchuk
    EXPECT_EQ("`Axis 17+`", value(n, "Nunchuk/Buttons/Z"));
    EXPECT_EQ("@(Select+`Button R3`)", value(n, "Buttons/Home"));
    const auto s = dolwii::profileLines(*data().profile("Thimsy Sideways"), kPad);
    EXPECT_EQ("True", value(s, "Options/Sideways Wiimote"));
    EXPECT_NE(std::string::npos, value(s, "Buttons/1").find("`Button A`"));
    EXPECT_NE(std::string::npos, value(s, "Buttons/2").find("`Button B`"));
    const auto c = dolwii::profileLines(*data().profile("Thimsy Classic"), kPad);
    EXPECT_EQ("`Button B`", value(c, "Classic/Buttons/A"));
    EXPECT_EQ("`Button A`", value(c, "Classic/Buttons/B"));
    EXPECT_EQ("`Button Y`", value(c, "Classic/Buttons/X"));
    EXPECT_EQ("`Button X`", value(c, "Classic/Buttons/Y"));
    EXPECT_EQ("`Axis 17+`", value(c, "Classic/Buttons/ZL"));
    EXPECT_EQ("`Axis 18+`", value(c, "Classic/Buttons/ZR"));
    EXPECT_EQ("Classic", value(c, "Extension"));
}

// A profile written for another pad name hashes as shipped (the name is put back as @PAD@).
TEST(DolphinWiiData, AnyPadNameHashesAsShipped) {
    const dolwii::Profile& p = *data().profile("Thimsy Sideways");
    EXPECT_EQ(dolwii::textHash(p.text, ""), dolwii::textHash(dolwii::profileText(p, "Other Pad"), "Other Pad"));
    std::string crlf = dolwii::profileText(p, kPad);
    for (size_t at = crlf.find('\n'); at != std::string::npos; at = crlf.find('\n', at + 2)) crlf.insert(at, "\r");
    EXPECT_EQ(dolwii::textHash(p.text, ""), dolwii::textHash(crlf, kPad));
}

// ---- the run ----

// Case 1: a missing profile is written whole, with the marker and the pad's name.
TEST(DolphinWiiRun, AMissingProfileIsWrittenWhole) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_TRUE(r.ran == dolwii::Ran::kDone);
    for (const auto& p : data().profiles) {
        const std::string text = slurp(prof(t, p.name));
        EXPECT_EQ(dolwii::profileText(p, kPad), text) << p.name;
        EXPECT_EQ(0u, text.find("# Thimsy profile v1\n"));
        EXPECT_NE(std::string::npos, text.find("Device = Android/1/Xbox Wireless Controller\n"));
        EXPECT_EQ(std::string::npos, text.find("@PAD@"));
    }
}

// Case 2: a profile the user saved (Dolphin drops the marker) is kept byte for byte.
TEST(DolphinWiiRun, AProfileTheUserSavedIsKept) {
    nanotest::TempDir t("dolwii");
    const std::string mine = "[Profile]\r\nDevice = Android/1/Xbox Wireless Controller\r\nButtons/A = `Button Y`\r\n";
    put(prof(t, "Thimsy Nunchuk"), mine);
    dolwii::run(places(t));
    EXPECT_EQ(mine, slurp(prof(t, "Thimsy Nunchuk")));
    // Its games still name it: it is there.
    EXPECT_TRUE(exists(gs(t, "SF8")));
}

// Case 3: a profile with an earlier shipped hash is updated.
TEST(DolphinWiiRun, AnEarlierShippedVersionIsUpdated) {
    nanotest::TempDir t("dolwii");
    dolwii::Places p = places(t);
    const std::string old = "# Thimsy profile v1\n[Profile]\nDevice = Android/1/@PAD@\nButtons/A = `Button A`\n";
    p.data.history.push_back({"Thimsy Nunchuk.ini", 0, dolwii::textHash(old, "")});
    std::string written = old;
    written.replace(written.find("@PAD@"), 5, kPad);
    put(prof(t, "Thimsy Nunchuk"), written);
    const dolwii::Result r = dolwii::run(p);
    EXPECT_EQ(dolwii::profileText(*data().profile("Thimsy Nunchuk"), kPad), slurp(prof(t, "Thimsy Nunchuk")));
    EXPECT_TRUE(std::find(r.written.begin(), r.written.end(), prof(t, "Thimsy Nunchuk")) != r.written.end());
    // The same old text without its hash in the history (another tool's file) is left alone.
    nanotest::TempDir u("dolwii");
    put(prof(u, "Thimsy Nunchuk"), written);
    dolwii::run(places(u));
    EXPECT_EQ(written, slurp(prof(u, "Thimsy Nunchuk")));
}

// Case 4: Profiles and Profiles/Wiimote get Config's owner, group and mode (set-group-ID too).
TEST(DolphinWiiRun, TheProfileFoldersAreMadeLikeConfig) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    ASSERT_EQ(0, chmod((t / "files/Config").c_str(), 02771));
    struct stat cfg;
    ASSERT_EQ(0, stat((t / "files/Config").c_str(), &cfg));
    dolwii::run(places(t));
    for (const char* d : {"files/Config/Profiles", "files/Config/Profiles/Wiimote"}) {
        struct stat st;
        ASSERT_EQ(0, stat((t / d).c_str(), &st)) << d;
        EXPECT_EQ(cfg.st_uid, st.st_uid) << d;
        EXPECT_EQ(cfg.st_gid, st.st_gid) << d;
        EXPECT_EQ(cfg.st_mode & 07777, st.st_mode & 07777) << d;
    }
    struct stat f;
    ASSERT_EQ(0, stat(prof(t, "Thimsy Classic").c_str(), &f));
    EXPECT_EQ(0660u, f.st_mode & 0777);   // as Dolphin's own files (raReplaceFile's new file)
}

// Case 5: no game file while its profile is missing or could not be written.
TEST(DolphinWiiRun, NoGameFileWithoutItsProfile) {
    nanotest::TempDir t("dolwii");
    mkdir((t / "files").c_str(), 0755);
    mkdir((t / "files/Config").c_str(), 0755);
    // A folder where Thimsy Classic would go: it cannot be written.
    put(prof(t, "Thimsy Classic") + "/x", "");
    const dolwii::Result r = dolwii::run(places(t));
    for (const auto& g : data().games) {
        if (g.profile == "default") continue;
        EXPECT_EQ(g.profile != "Thimsy Classic", exists(gs(t, g.id3))) << g.id3;
    }
    EXPECT_FALSE(r.notes.empty());
    // Not "deleted by the user": once it can be written, it and its games' files are.
    ASSERT_EQ(0, unlink((prof(t, "Thimsy Classic") + "/x").c_str()));
    ASSERT_EQ(0, rmdir(prof(t, "Thimsy Classic").c_str()));
    dolwii::run(places(t));
    EXPECT_TRUE(exists(prof(t, "Thimsy Classic")));
    EXPECT_TRUE(exists(gs(t, "RMC")));
}

// A failed update of an earlier Thimsy profile (a card error) keeps its games' files: the earlier
// version is still there for them, and the update is tried again.
namespace {
// A folder nothing can be written into: read-only, and for root (whom that does not stop) immutable.
bool lockDir(const std::string& dir, bool on) {
    if (geteuid() != 0) return chmod(dir.c_str(), on ? 0555 : 0755) == 0;
    const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return false;
    int flags = 0;
    bool ok = ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0;
    flags = on ? (flags | FS_IMMUTABLE_FL) : (flags & ~FS_IMMUTABLE_FL);
    ok = ok && ioctl(fd, FS_IOC_SETFLAGS, &flags) == 0;
    close(fd);
    return ok;
}
}  // namespace

TEST(DolphinWiiRun, AFailedUpdateKeepsTheGameFiles) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    dolwii::run(p);
    const std::string old = "# Thimsy profile v1\n[Profile]\nDevice = Android/1/@PAD@\nExtension = Classic\n";
    p.data.history.push_back({"Thimsy Classic.ini", 0, dolwii::textHash(old, "")});
    std::string written = old;
    written.replace(written.find("@PAD@"), 5, kPad);
    put(prof(t, "Thimsy Classic"), written);
    const std::string dir = t / "files/Config/Profiles/Wiimote";
    if (!lockDir(dir, true)) GTEST_SKIP() << "this file system cannot make a folder unwritable";
    const dolwii::Result r = dolwii::run(p);
    ASSERT_TRUE(lockDir(dir, false));
    EXPECT_EQ(written, slurp(prof(t, "Thimsy Classic")));
    EXPECT_TRUE(exists(gs(t, "RMC")));
    EXPECT_TRUE(exists(gs(t, "SX4")));
    EXPECT_TRUE(r.removed.empty());
    EXPECT_TRUE(std::any_of(r.notes.begin(), r.notes.end(),
                            [](const std::string& n) { return n.find("Thimsy Classic.ini: could not be written") != std::string::npos; }));
    dolwii::run(p);
    EXPECT_EQ(dolwii::profileText(*data().profile("Thimsy Classic"), kPad), slurp(prof(t, "Thimsy Classic")));
    EXPECT_TRUE(exists(gs(t, "RMC")));
}

// Profiles/Wiimote that cannot be made (a file in the way): no game file is deleted.
TEST(DolphinWiiRun, AProfileFolderThatCannotBeMadeDeletesNothing) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    nftw((t / "files/Config/Profiles").c_str(), [](const char* p, const struct stat*, int, struct FTW*) { return remove(p); },
         16, FTW_DEPTH | FTW_PHYS);
    put(t / "files/Config/Profiles", "not a folder");
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_TRUE(r.removed.empty());
    for (const auto& g : data().games)
        if (g.profile != "default") EXPECT_TRUE(exists(gs(t, g.id3))) << g.id3;
}

// Case 6: a user's own 3-letter file is kept, and that game is skipped.
TEST(DolphinWiiRun, AUsersOwnGameFileIsKept) {
    nanotest::TempDir t("dolwii");
    mkdir((t / "files").c_str(), 0755);
    mkdir((t / "files/Config").c_str(), 0755);
    const std::string mine = "[Controls]\nWiimoteProfile1 = My Kart\n";
    put(gs(t, "RMC"), mine);
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_EQ(mine, slurp(gs(t, "RMC")));
    EXPECT_TRUE(std::any_of(r.notes.begin(), r.notes.end(),
                            [](const std::string& n) { return n.find("RMC.ini: the user's own") != std::string::npos; }));
    EXPECT_TRUE(exists(gs(t, "SX4")));
}

// Case 7: a Classic Controller game's file unplugs the GameCube pad; a sideways game's has no [Core].
TEST(DolphinWiiRun, ClassicGamesUnplugTheGameCubePad) {
    nanotest::TempDir t("dolwii");
    mkdir((t / "files").c_str(), 0755);
    mkdir((t / "files/Config").c_str(), 0755);
    dolwii::run(places(t));
    EXPECT_EQ("# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = Thimsy Classic\n[Core]\nSIDevice0 = 0\n",
              slurp(gs(t, "RMC")));
    EXPECT_EQ("# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = Thimsy Sideways\n", slurp(gs(t, "SF8")));
    for (const char* id3 : {"RUU", "RHM", "RHO", "R4Q"}) EXPECT_FALSE(exists(gs(t, id3))) << id3;
}

// Case 8: the owner's Wii Remote 1 becomes the Nunchuk layout: the motion-sensor defaults go, the
// pad's name, extension and rumble stay, and Wii Remotes 2-4 and the Balance Board are as they were.
TEST(DolphinWiiRun, TheOwnersWiiRemote1GetsTheNunchukLayout) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    const std::string text = slurp(t / "files/Config/WiimoteNew.ini");
    std::string want = "[Wiimote1]\nDevice = Android/1/Xbox Wireless Controller\nExtension = Nunchuk\n"
                       "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n";
    for (const auto& kv : dolwii::profileLines(*data().profile("Thimsy Nunchuk"), kPad))
        if (kv.first != "Device" && kv.first != "Extension" && kv.first != "Rumble/Motor")
            want += kv.first + " = " + kv.second + "\n";
    want += "[Wiimote2]\nDevice = Android/1/Xbox Wireless Controller\n[Wiimote3]\nDevice = Android/1/Xbox Wireless "
            "Controller\n[Wiimote4]\nDevice = Android/1/Xbox Wireless Controller\n[BalanceBoard]\nDevice = "
            "Android/1/Xbox Wireless Controller\n";
    EXPECT_EQ(want, text);
    EXPECT_EQ(std::string::npos, text.find("IMU"));
    EXPECT_TRUE(dolwii::wiimoteBound(text));
    EXPECT_TRUE(dolwii::sameBinds(dolwii::sectionLines(text, "Wiimote1"),
                                  dolwii::profileLines(*data().profile("Thimsy Nunchuk"), kPad)));
}

// Case 9: a Wii Remote 1 with even one bind of the user's is left alone.
TEST(DolphinWiiRun, OneUserBindLeavesWiiRemote1Alone) {
    nanotest::TempDir t("dolwii");
    std::string mine = owner();
    mine.insert(mine.find("Extension = Nunchuk"), "Buttons/A = `Button A`\n");
    put(t / "files/Config/WiimoteNew.ini", mine);
    dolwii::run(places(t));
    EXPECT_EQ(mine, slurp(t / "files/Config/WiimoteNew.ini"));
    EXPECT_TRUE(nanoowned::migrationDone(t / "owned.json", std::string(dolwii::kFillId) + (t / "files/Config")));
}

// Case 10: a motion-sensor line that is not Dolphin's default text is kept.
TEST(DolphinWiiRun, AChangedMotionLineIsKept) {
    nanotest::TempDir t("dolwii");
    std::string mine = owner();
    const std::string from = "IMUAccelerometer/Up = `Android/0/Device Sensors:Accel Up`";
    const std::string to = "IMUAccelerometer/Up = `Android/0/Device Sensors:Accel Down`";
    mine.replace(mine.find(from), from.size(), to);
    put(t / "files/Config/WiimoteNew.ini", mine);
    dolwii::run(places(t));
    const std::string text = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_NE(std::string::npos, text.find(to + "\n"));
    EXPECT_EQ(std::string::npos, text.find("IMUAccelerometer/Down"));
    EXPECT_NE(std::string::npos, text.find("Buttons/A = `Button A`\n"));
}

// Case 11: a missing WiimoteNew.ini is made with [Wiimote1] only; a missing Config is not made.
TEST(DolphinWiiRun, AMissingWiimoteNewIsMadeButNotAMissingConfig) {
    nanotest::TempDir t("dolwii");
    mkdir((t / "files").c_str(), 0755);
    mkdir((t / "files/Config").c_str(), 0755);
    dolwii::run(places(t));
    const std::string text = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_EQ(0u, text.find("[Wiimote1]\nDevice = Android/1/Xbox Wireless Controller\nButtons/A = `Button A`\n"));
    EXPECT_EQ(std::string::npos, text.find("[Wiimote2]"));
    nanotest::TempDir u("dolwii");
    mkdir((u / "files").c_str(), 0755);
    const dolwii::Result r = dolwii::run(places(u));
    EXPECT_FALSE(exists(u / "files/Config"));
    EXPECT_FALSE(exists(u / "files/GameSettings"));
    EXPECT_TRUE(r.written.empty());
}

// Case 12: the game profile Dolphin saved into a Thimsy Wii Remote 1 during the game Nano launched is
// put back, once; the same in a Wii Remote 1 the user bound is not.
namespace {
// Thimsy Skyward Sword as Dolphin saves it into Wii Remote 1 (no marker, its own spelling of the
// defaults: a setting at its default is not written, a number as 15.000000).
std::string leakedSkyward() {
    std::string leaked = "[Wiimote1]\r\nDevice = Android/1/Xbox Wireless Controller\r\n";
    for (const auto& kv : dolwii::profileLines(*data().profile("Thimsy Skyward Sword"), kPad))
        if (kv.first != "Device" && kv.second != "False")
            leaked += kv.first + " = " + (kv.second == "15" ? std::string("15.000000") : kv.second) + "\r\n";
    return leaked + "[Wiimote2]\r\nDevice = Android/1/Xbox Wireless Controller\r\n";
}
bool isNunchuk(const std::string& ini) {
    return dolwii::sameBinds(dolwii::sectionLines(ini, "Wiimote1"),
                             dolwii::profileLines(*data().profile("Thimsy Nunchuk"), kPad));
}
}  // namespace

TEST(DolphinWiiRun, ALeakedGameProfileIsPutBack) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    dolwii::Places launch = places(t);
    launch.launchId3 = "SOU";   // Nano launches Skyward Sword
    dolwii::run(launch);
    put(t / "files/Config/WiimoteNew.ini", leakedSkyward());
    const dolwii::Result r = dolwii::run(places(t));
    const std::string fixed = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_TRUE(isNunchuk(fixed));
    EXPECT_NE(std::string::npos, fixed.find("\r\n[Wiimote2]\r\n"));   // the file's line ends kept
    EXPECT_TRUE(std::any_of(r.notes.begin(), r.notes.end(),
                            [](const std::string& n) { return n.find("Thimsy Skyward Sword's binds") != std::string::npos; }));
    // Once: the same binds again with no launch since are the user's (Thimsy Skyward Sword chosen in
    // Dolphin's settings), kept from now on.
    put(t / "files/Config/WiimoteNew.ini", leakedSkyward());
    dolwii::run(places(t));
    EXPECT_EQ(leakedSkyward(), slurp(t / "files/Config/WiimoteNew.ini"));
    // A user's Wii Remote 1 (never filled by Thimsy) that holds the same binds is theirs, launch or not.
    nanotest::TempDir u("dolwii");
    put(u / "files/Config/WiimoteNew.ini", leakedSkyward());
    dolwii::Places lu = places(u);
    lu.launchId3 = "SOU";
    dolwii::run(lu);
    put(u / "files/Config/WiimoteNew.ini", leakedSkyward());
    dolwii::run(places(u));
    EXPECT_EQ(leakedSkyward(), slurp(u / "files/Config/WiimoteNew.ini"));
}

// A Thimsy layout the user loads into Wii Remote 1 on purpose (no game launched) is theirs: kept, and
// still kept after a later launch of a game with that layout.
TEST(DolphinWiiRun, AThimsyLayoutTheUserChoseIsKept) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    std::string mine = "[Wiimote1]\nDevice = Android/1/Xbox Wireless Controller\n";
    for (const auto& kv : dolwii::profileLines(*data().profile("Thimsy Sideways"), kPad))
        if (kv.first != "Device") mine += kv.first + " = " + kv.second + "\n";
    put(t / "files/Config/WiimoteNew.ini", mine);
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_EQ(mine, slurp(t / "files/Config/WiimoteNew.ini"));
    EXPECT_TRUE(std::any_of(r.notes.begin(), r.notes.end(),
                            [](const std::string& n) { return n.find("changed by the user") != std::string::npos; }));
    dolwii::Places launch = places(t);
    launch.launchId3 = "SF8";   // Donkey Kong Country Returns: Thimsy Sideways
    dolwii::run(launch);
    dolwii::run(places(t));
    EXPECT_EQ(mine, slurp(t / "files/Config/WiimoteNew.ini"));
    // A leak watch is only for the launched game's profile: Sideways after a Galaxy launch is the user's.
    nanotest::TempDir u("dolwii");
    put(u / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places lu = places(u);
    lu.launchId3 = "RMG";
    dolwii::run(lu);
    put(u / "files/Config/WiimoteNew.ini", mine);
    dolwii::run(places(u));
    EXPECT_EQ(mine, slurp(u / "files/Config/WiimoteNew.ini"));
}

// A Wii Remote 1 still as Thimsy filled it gets a later version of the Nunchuk layout; the motion lines
// the fill kept stay.
TEST(DolphinWiiRun, AnEarlierFillIsUpdated) {
    nanotest::TempDir t("dolwii");
    std::string ini = owner();
    const std::string from = "IMUAccelerometer/Up = `Android/0/Device Sensors:Accel Up`";
    const std::string to = "IMUAccelerometer/Up = `Android/0/Device Sensors:Accel Down`";
    ini.replace(ini.find(from), from.size(), to);
    put(t / "files/Config/WiimoteNew.ini", ini);
    dolwii::Places old = places(t);
    for (auto& pr : old.data.profiles)
        if (pr.name == "Thimsy Nunchuk") pr.text.replace(pr.text.find("IR/Dead Zone = 15"), 17, "IR/Dead Zone = 20");
    dolwii::run(old);
    ASSERT_NE(std::string::npos, slurp(t / "files/Config/WiimoteNew.ini").find("IR/Dead Zone = 20\n"));
    const dolwii::Result r = dolwii::run(places(t));
    const std::string now = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_TRUE(isNunchuk(now));
    EXPECT_NE(std::string::npos, now.find("IR/Dead Zone = 15\n"));
    EXPECT_NE(std::string::npos, now.find(to + "\n"));
    EXPECT_NE(std::string::npos, now.find("[Wiimote2]\n"));
    EXPECT_TRUE(std::find(r.written.begin(), r.written.end(), t / "files/Config/WiimoteNew.ini") != r.written.end());
    EXPECT_TRUE(dolwii::run(places(t)).written.empty());
}

// The fill on an unbound Wii Remote 1 set to another extension or held sideways: the Nunchuk, upright.
TEST(DolphinWiiRun, TheFillMakesTheExtensionTheNunchuk) {
    nanotest::TempDir t("dolwii");
    std::string ini = owner();
    ini.replace(ini.find("Extension = Nunchuk"), 19, "Extension = Classic\nOptions/Sideways Wiimote = True");
    put(t / "files/Config/WiimoteNew.ini", ini);
    dolwii::run(places(t));
    const std::string text = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_EQ("Nunchuk", value(dolwii::sectionLines(text, "Wiimote1"), "Extension"));
    EXPECT_EQ(std::string::npos, text.find("Extension = Classic"));
    EXPECT_EQ(std::string::npos, text.find("Options/Sideways Wiimote"));
    EXPECT_TRUE(isNunchuk(text));
    // Extension = None, the same.
    nanotest::TempDir u("dolwii");
    std::string none = owner();
    none.replace(none.find("Extension = Nunchuk"), 19, "Extension = None");
    put(u / "files/Config/WiimoteNew.ini", none);
    dolwii::run(places(u));
    EXPECT_EQ("Nunchuk", value(dolwii::sectionLines(slurp(u / "files/Config/WiimoteNew.ini"), "Wiimote1"), "Extension"));
}

// Case 13: while Dolphin has a process (a cached one too) only the profiles and the 3-letter files are
// written (Dolphin reads them at a game's start and never writes them); WiimoteNew.ini and the
// <ID6>.ini files Dolphin writes wait for a run without it.
TEST(DolphinWiiRun, OnlyProfilesAndGameFilesWhileDolphinRuns) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    const std::string copy = "[Controls]\nWiimoteProfile1 = Thimsy Classic\nPadType0 = 0\n";
    put(gs(t, "RMCE01"), copy);
    dolwii::Places p = places(t);
    p.running.insert("org.dolphinemu.dolphinemu");
    p.gameLayouts = false;
    dolwii::run(p);
    EXPECT_EQ(copy, slurp(gs(t, "RMCE01")));
    p.gameLayouts = true;
    const dolwii::Result r = dolwii::run(p);
    EXPECT_TRUE(r.ran == dolwii::Ran::kRunning);
    EXPECT_TRUE(exists(prof(t, "Thimsy Nunchuk")));
    EXPECT_TRUE(exists(gs(t, "SOU")));
    EXPECT_EQ(owner(), slurp(t / "files/Config/WiimoteNew.ini"));
    EXPECT_FALSE(nanoowned::migrationDone(t / "owned.json", std::string(dolwii::kFillId) + (t / "files/Config")));
    p.running.clear();
    dolwii::run(p);
    EXPECT_TRUE(isNunchuk(slurp(t / "files/Config/WiimoteNew.ini")));
}

// Case 14: both roots, the card's (Move Emulator Files' link target, as the caller resolves it) too; a
// root whose Config is not there (the card out) is skipped.
TEST(DolphinWiiRun, BothRootsAndTheCard) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    put(t / "card/emulator_config/dolphin/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    p.roots.push_back({t / "card/emulator_config/dolphin/Config", t / "card/emulator_config/dolphin/GameSettings"});
    p.roots.push_back({t / "gone/Config", t / "gone/GameSettings"});
    dolwii::run(p);
    for (const std::string& base : {t / "files", t / "card/emulator_config/dolphin"}) {
        EXPECT_TRUE(exists(base + "/Config/Profiles/Wiimote/Thimsy Gestures.ini")) << base;
        EXPECT_TRUE(exists(base + "/GameSettings/SFU.ini")) << base;
        EXPECT_NE(std::string::npos, slurp(base + "/Config/WiimoteNew.ini").find("Buttons/A = `Button A`")) << base;
    }
    EXPECT_FALSE(exists(t / "gone"));
}

// Case 15: a Thimsy file the user deleted is not written again.
TEST(DolphinWiiRun, AFileTheUserDeletedIsNotWrittenAgain) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_EQ(0, unlink(gs(t, "SOU").c_str()));
    ASSERT_EQ(0, unlink(prof(t, "Thimsy Sluggers").c_str()));
    dolwii::run(places(t));
    dolwii::run(places(t));
    EXPECT_FALSE(exists(gs(t, "SOU")));
    EXPECT_FALSE(exists(prof(t, "Thimsy Sluggers")));
    EXPECT_TRUE(exists(gs(t, "RZD")));
}

// Case 16: a deleted profile takes its Thimsy game files with it (no "profile does not exist" stop).
TEST(DolphinWiiRun, ADeletedProfileTakesItsGameFiles) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_TRUE(exists(gs(t, "SPD")));
    ASSERT_EQ(0, unlink(prof(t, "Thimsy Gestures").c_str()));
    // A user's file for one of its games stays.
    put(gs(t, "SFU"), "[Controls]\nWiimoteProfile1 = Thimsy Gestures\n# mine\n");
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_FALSE(exists(gs(t, "SPD")));
    EXPECT_FALSE(exists(gs(t, "RST")));
    EXPECT_TRUE(exists(gs(t, "SFU")));
    EXPECT_TRUE(std::find(r.removed.begin(), r.removed.end(), gs(t, "RST")) != r.removed.end());
    dolwii::run(places(t));
    EXPECT_FALSE(exists(gs(t, "SPD")));
    EXPECT_FALSE(exists(prof(t, "Thimsy Gestures")));
}

// Case 17: the switch off removes only Thimsy's game files; on again writes them again.
TEST(DolphinWiiRun, TheSwitchRemovesAndRestoresOnlyThimsysGameFiles) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    const std::string mine = "[Controls]\nWiimoteProfile1 = Thimsy Classic\n";
    put(gs(t, "RMC"), mine);
    put(gs(t, "GFZ") , "[Core]\nCPUThread = True\n");   // another game's settings
    dolwii::Places p = places(t);
    p.gameLayouts = false;
    dolwii::run(p);
    for (const auto& g : data().games)
        if (g.profile != "default" && g.id3 != "RMC") EXPECT_FALSE(exists(gs(t, g.id3))) << g.id3;
    EXPECT_EQ(mine, slurp(gs(t, "RMC")));
    EXPECT_TRUE(exists(gs(t, "GFZ")));
    EXPECT_TRUE(exists(prof(t, "Thimsy Classic")));   // the profiles and Wii Remote 1 stay
    EXPECT_NE(std::string::npos, slurp(t / "files/Config/WiimoteNew.ini").find("Buttons/A = `Button A`"));
    p.gameLayouts = true;
    dolwii::run(p);
    EXPECT_TRUE(exists(gs(t, "SOU")));
    EXPECT_TRUE(exists(gs(t, "SX4")));
    EXPECT_EQ(mine, slurp(gs(t, "RMC")));
}

// Case 18: the Wii Remote 1 fill is done once (its migration id), even when the user clears it.
TEST(DolphinWiiRun, TheFillIsDoneOnce) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    put(t / "files/Config/WiimoteNew.ini", owner());   // the user cleared Wii Remote 1 in Dolphin
    dolwii::run(places(t));
    EXPECT_EQ(owner(), slurp(t / "files/Config/WiimoteNew.ini"));
}

// Dolphin installed again (its folders gone and made anew): Thimsy's files and the fill come back,
// whatever the records said.
TEST(DolphinWiiRun, AFreshDolphinGetsEverythingAgain) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_EQ(0, unlink(gs(t, "SOU").c_str()));
    dolwii::run(places(t));   // recorded as deleted by the user
    ASSERT_FALSE(exists(gs(t, "SOU")));
    nftw((t / "files").c_str(), [](const char* p, const struct stat*, int, struct FTW*) { return remove(p); }, 16,
         FTW_DEPTH | FTW_PHYS);
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    EXPECT_TRUE(exists(gs(t, "SOU")));
    EXPECT_TRUE(exists(prof(t, "Thimsy Nunchuk")));
    EXPECT_NE(std::string::npos, slurp(t / "files/Config/WiimoteNew.ini").find("Buttons/A = `Button A`"));
}

// The files the lead pushed by hand before this step existed (design 4.3): recognised by their
// shipped hashes and adopted, Wii Remote 1 too, so later versions update them.
TEST(DolphinWiiRun, FilesPushedByHandAreAdopted) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    nanotest::TempDir pre("dolwii");
    put(pre / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(pre));   // what the hand-made files are
    put(prof(t, "Thimsy Nunchuk"), slurp(prof(pre, "Thimsy Nunchuk")));
    put(gs(t, "RMC"), slurp(gs(pre, "RMC")));
    put(t / "files/Config/WiimoteNew.ini", slurp(pre / "files/Config/WiimoteNew.ini"));
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_TRUE(std::find(r.written.begin(), r.written.end(), prof(t, "Thimsy Nunchuk")) == r.written.end());
    EXPECT_TRUE(std::find(r.written.begin(), r.written.end(), t / "files/Config/WiimoteNew.ini") == r.written.end());
    nanoowned::FileRecord rec;
    EXPECT_TRUE(nanoowned::fileRecord(t / "owned.json", prof(t, "Thimsy Nunchuk"), &rec));
    EXPECT_TRUE(nanoowned::fileRecord(t / "owned.json", gs(t, "RMC"), &rec));
    EXPECT_TRUE(nanoowned::fileRecord(t / "owned.json", t / "files/Config/WiimoteNew.ini#Wiimote1", &rec));
}

// Case 21: the trigger-pin step (Dolphin's `Button L2`/`Button R2` moved to the axes) changes no Thimsy
// profile and no filled Wii Remote 1.
TEST(DolphinWiiRun, TheTriggerPinStepLeavesThimsysFilesAlone) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    for (const auto& p : data().profiles) {
        std::string text = slurp(prof(t, p.name));
        EXPECT_FALSE(trigpins::dolphinPins(&text, kPad)) << p.name;
    }
    std::string ini = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_FALSE(trigpins::dolphinPins(&ini, kPad));
}

// A run with nothing to do writes nothing (provisioning runs at every overlay raise).
TEST(DolphinWiiRun, ASecondRunWritesNothing) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_TRUE(r.written.empty());
    EXPECT_TRUE(r.removed.empty());
    EXPECT_TRUE(r.notes.empty());
}

// No data (the image lacks /system/etc/nano_dolphin_wii): nothing is done.
TEST(DolphinWiiRun, NoDataNothingDone) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    p.data = dolwii::Data();
    EXPECT_TRUE(dolwii::run(p).ran == dolwii::Ran::kNoData);
    EXPECT_EQ(owner(), slurp(t / "files/Config/WiimoteNew.ini"));
    dolwii::Data d;
    std::string why;
    EXPECT_FALSE(dolwii::loadData(t / "none", &d, &why));
    EXPECT_FALSE(why.empty());
}

// Dolphin's copy of Thimsy's lines in a game's <ID6>.ini (its per-game settings saved): taken out with
// the switch off, and when the profile is gone; every other line, and a user's own profile line, stay.
TEST(DolphinWiiRun, DolphinsCopiesInId6FilesAreTakenOut) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    put(gs(t, "RMCE01"), "[Controls]\nPadType0 = 0\nWiimoteProfile1 = Thimsy Classic\n[Video_Settings]\nInternalResolution = 2\n");
    put(gs(t, "SX4E01r1"), "[Controls]\nWiimoteProfile1 = My Xeno\nPadType0 = 0\n");
    put(gs(t, "SPDE52"), "[Controls]\nWiimoteProfile1 = Thimsy Gestures\n");
    dolwii::Places p = places(t);
    p.gameLayouts = false;
    const dolwii::Result r = dolwii::run(p);
    EXPECT_EQ("[Controls]\n[Video_Settings]\nInternalResolution = 2\n", slurp(gs(t, "RMCE01")));
    EXPECT_EQ("[Controls]\nWiimoteProfile1 = My Xeno\nPadType0 = 0\n", slurp(gs(t, "SX4E01r1")));
    EXPECT_EQ("[Controls]\n", slurp(gs(t, "SPDE52")));
    EXPECT_TRUE(std::find(r.written.begin(), r.written.end(), gs(t, "RMCE01")) != r.written.end());
    // On again: the 3-letter files come back; a copy is not written again.
    p.gameLayouts = true;
    dolwii::run(p);
    EXPECT_TRUE(exists(gs(t, "RMC")));
    EXPECT_EQ("[Controls]\n", slurp(gs(t, "SPDE52")));
    // A profile the user deleted: its copies go, so Dolphin never stops at "No profiles found".
    put(gs(t, "RSTE64"), "[Controls]\nWiimoteProfile1 = Thimsy Gestures\n[Core]\nCPUThread = True\n");
    put(gs(t, "SF8E01"), "[Controls]\nWiimoteProfile1 = Thimsy Sideways\n");
    ASSERT_EQ(0, unlink(prof(t, "Thimsy Gestures").c_str()));
    dolwii::run(places(t));
    EXPECT_EQ("[Controls]\n[Core]\nCPUThread = True\n", slurp(gs(t, "RSTE64")));
    EXPECT_EQ("[Controls]\nWiimoteProfile1 = Thimsy Sideways\n", slurp(gs(t, "SF8E01")));   // its profile is there
}

TEST(DolphinWiiData, DropCopiedLines) {
    std::string t = "[Controls]\r\nWiimoteProfile1 = Thimsy Classic\r\nPadType0 = 0\r\nPadType1 = 0\r\n[Core]\r\nSIDevice0 = 0\r\n";
    EXPECT_TRUE(dolwii::dropCopiedLines(&t, "Thimsy Classic", 0));
    EXPECT_EQ("[Controls]\r\nPadType1 = 0\r\n[Core]\r\n", t);
    t = "[Controls]\nWiimoteProfile1 = Thimsy Sideways\nPadType0 = 0\n";
    EXPECT_TRUE(dolwii::dropCopiedLines(&t, "Thimsy Sideways", -1));
    EXPECT_EQ("[Controls]\nPadType0 = 0\n", t);   // not a Classic game: the user's pad choice stays
    t = "[Controls]\nWiimoteProfile1 = Thimsy Classic\n";
    EXPECT_FALSE(dolwii::dropCopiedLines(&t, "Thimsy Sideways", -1));
    t = "[Core]\nWiimoteProfile1 = Thimsy Classic\n";   // not in [Controls]
    EXPECT_FALSE(dolwii::dropCopiedLines(&t, "Thimsy Classic", 0));
}

// The pad's name changed (persist.gammaos.gamepad.device_name): Thimsy's profiles written for the old
// name are still Thimsy's, and get the new name.
TEST(DolphinWiiRun, APadRenamedGetsItsProfilesUpdated) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places old = places(t);
    old.padName = "Old Pad";
    dolwii::run(old);
    ASSERT_NE(std::string::npos, slurp(prof(t, "Thimsy Sideways")).find("Device = Android/1/Old Pad\n"));
    dolwii::run(places(t));
    for (const auto& pr : data().profiles)
        EXPECT_EQ(dolwii::profileText(pr, kPad), slurp(prof(t, pr.name))) << pr.name;
}
