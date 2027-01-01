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
#include <stdlib.h>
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
        } else if (c == '$' || (word.empty() && isdigit((unsigned char)c))) {
            // A variable ($joined), or a number with a point (0.5): no input. A bare whole number stays in
            // the list: Dolphin would look for an input of that name first.
            size_t e = i + 1;
            while (e < expr.size() && (isalnum((unsigned char)expr[e]) || expr[e] == '.')) e++;
            const std::string n = expr.substr(i, e - i);
            if (c != '$' && n.find('.') == std::string::npos) out.push_back(n);
            i = e - 1;
            continue;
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
    EXPECT_EQ(21u, data().profiles.size());
    EXPECT_EQ(150u, data().games.size());   // the owner's 33 and 117 multiplayer games (2026-12-23)
    for (const char* n : {"Thimsy Nunchuk", "Thimsy Sideways", "Thimsy Classic", "Thimsy NSMB Wii", "Thimsy Mario Galaxy",
                          "Thimsy Twilight Princess", "Thimsy Skyward Sword", "Thimsy Metroid Prime 3",
                          "Thimsy Metroid Other M", "Thimsy Super Paper Mario", "Thimsy Gestures", "Thimsy Nunchuk Plus",
                          "Thimsy Sluggers",
                          "Thimsy Co-Star", "Thimsy Party", "Thimsy Racer", "Thimsy Nunchuk Tilt",
                          "Thimsy Classic No Pointer", "Thimsy Prime Trilogy", "Thimsy Excite Truck",
                          "Thimsy ProStreet"})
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
        // The GameCube pads are unplugged exactly for the Classic Controller games and the two
        // Bombermans, where each would be one more player.
        const bool noPads = g.profile == "Thimsy Classic" || g.profile == "Thimsy Classic No Pointer" ||
                            g.id3 == "WM8" || g.id3 == "RB6";
        EXPECT_EQ(noPads ? 0 : -1, g.sidevice0);
        // Only the Mario Galaxy games give players 2-4 a layout of their own (the Co-Star's).
        EXPECT_EQ(g.profile == "Thimsy Mario Galaxy" ? "Thimsy Co-Star" : "", g.others);
    }
}

// The games whose shipped layout plays on the D-pad keep it as their default on a device with no left stick
// (CU-DPAD-AXIS-13): these and no others, each with a D-pad bound in its profile.
TEST(DolphinWiiData, TheGamesThatKeepTheDpad) {
    const std::set<std::string> want = {"SF8", "SUK", "RPB", "RB6", "WM8", "ST7", "RK5", "RMK", "S2L", "R7P",
                                        "SIL", "SMN", "R8P", "R3O", "RSS", "RNC", "RJZ", "SVM", "RKF", "RGS",
                                        "SBD", "RM8", "SSQ", "SUP", "RG2", "R3N", "SOJ", "RF7", "RKM", "RFE"};
    std::set<std::string> got;
    for (const auto& g : data().games) {
        if (!g.dpad) continue;
        got.insert(g.id3);
        const dolwii::Profile* p = data().profile(g.profile == "default" ? dolwii::kDefaultProfile : g.profile);
        ASSERT_NE(nullptr, p) << g.id3;
        EXPECT_NE(std::string::npos, p->text.find("D-Pad/")) << g.id3 << " " << p->name;
    }
    EXPECT_EQ(want, got);
}

TEST(DolphinWiiData, TheShippedDpadDefault) {
    const std::string dolphin = dolwii::kPackage, mmjr = dolwii::kPackageMmjr;
    EXPECT_TRUE(dolwii::shipsDpad(data(), dolphin, true, true, "SF8E01"));
    EXPECT_TRUE(dolwii::shipsDpad(data(), mmjr, true, true, "SF8P01"));
    EXPECT_FALSE(dolwii::shipsDpad(data(), dolphin, false, true, "SF8E01"));    // Wii Layouts off
    EXPECT_FALSE(dolwii::shipsDpad(data(), dolphin, true, false, "SF8E01"));    // a GameCube disc
    EXPECT_FALSE(dolwii::shipsDpad(data(), "com.retroarch.aarch64", true, true, "SF8E01"));
    EXPECT_FALSE(dolwii::shipsDpad(data(), dolphin, true, true, "RUUE01"));     // a Nunchuk game
    EXPECT_FALSE(dolwii::shipsDpad(data(), dolphin, true, true, "ZZZE01"));     // not in the table
    EXPECT_FALSE(dolwii::shipsDpad(data(), dolphin, true, true, "SF8"));        // no disc id
}

// One of each kind of the multiplayer games.
TEST(DolphinWiiData, MultiplayerGamesTakeTheirLayout) {
    const std::pair<const char*, const char*> kSome[] = {
        {"RSB", "Thimsy Classic"}, {"SVM", "Thimsy Classic"}, {"RMK", "Thimsy Sideways"}, {"RK5", "Thimsy Sideways"},
        {"RM8", "Thimsy Party"}, {"SSQ", "Thimsy Party"}, {"SUP", "Thimsy Party"}, {"REX", "Thimsy Excite Truck"},
        {"RX3", "Thimsy Racer"}, {"RNP", "Thimsy ProStreet"}, {"RTH", "Thimsy Racer"}, {"R3M", "Thimsy Prime Trilogy"},
        {"RZJ", "Thimsy Nunchuk Tilt"}, {"RDB", "Thimsy Classic No Pointer"}, {"RDS", "Thimsy Classic No Pointer"},
        {"RMU", "Thimsy Gestures"}, {"RSN", "Thimsy Nunchuk Plus"}, {"SCJ", "default"}};
    for (const auto& s : kSome) {
        ASSERT_NE(nullptr, game(s.first)) << s.first;
        EXPECT_EQ(s.second, game(s.first)->profile) << s.first;
    }
}

// Players 2-4 on a layout of their own: its P2-P4 copies, player 1's the game's profile.
TEST(DolphinWiiData, OthersNameTheirOwnCopies) {
    const dolwii::Game& g = *game("RMG");
    EXPECT_EQ("Thimsy Mario Galaxy", g.playerProfile(1));
    EXPECT_EQ("Thimsy Co-Star P2", g.playerProfile(2));
    EXPECT_EQ("Thimsy Co-Star P4", g.playerProfile(4));
    EXPECT_EQ("Thimsy Classic P3", game("RMC")->playerProfile(3));
    EXPECT_EQ("# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\n"
              "WiimoteProfile2 = Thimsy Co-Star P2\nWiimoteProfile3 = Thimsy Co-Star P3\n"
              "WiimoteProfile4 = Thimsy Co-Star P4\n",
              dolwii::gameText(g));
    // The text shipped before (everyone on Mario Galaxy's) is still in the history: it is updated.
    dolwii::Game before = g;
    before.others.clear();
    EXPECT_TRUE(dolwii::shippedHash(data(), "GameSettings/RMG.ini", nanoowned::sha256Hex(dolwii::gameText(before))));
}

// A table whose players 2-4 name no shipped profile, or have one where player 1 has none, is refused.
TEST(DolphinWiiData, OthersMustBeAShippedProfile) {
    nanotest::TempDir t("dolwii");
    put(t / "profiles/nunchuk.ini", data().profile("Thimsy Nunchuk")->text);
    auto load = [&](const std::string& profile, const std::string& others) {
        put(t / "games.json", "{\"profiles\": [{\"name\": \"Thimsy Nunchuk\", \"file\": \"profiles/nunchuk.ini\"}], "
                              "\"games\": [{\"id3\": \"RMG\", \"profile\": \"" + profile + "\", \"others\": \"" + others + "\"}]}");
        dolwii::Data d;
        std::string why;
        return dolwii::loadData(t / "", &d, &why);
    };
    EXPECT_TRUE(load("Thimsy Nunchuk", "Thimsy Nunchuk"));
    EXPECT_TRUE(load("Thimsy Nunchuk", ""));
    EXPECT_FALSE(load("Thimsy Nunchuk", "Thimsy Nope"));
    EXPECT_FALSE(load("default", "Thimsy Nunchuk"));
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
    std::set<std::string> ids;
    for (const char* id6 : kOwner) {
        const dolwii::Game* g = game(std::string(id6).substr(0, 3));
        ASSERT_NE(nullptr, g) << id6;
        if (ids.insert(g->id3).second) files += g->profile != "default";
    }
    // The four Nunchuk games use Wii Remote 1 (no file): 29 files for 33 games.
    EXPECT_EQ(29, files);
    for (const char* id3 : {"RUU", "RHM", "RHO", "R4Q"}) EXPECT_EQ("default", game(id3)->profile) << id3;
}

TEST(DolphinWiiData, GameFileText) {
    // All four remotes named (the invariant), Classic unplugs all four GC pads.
    EXPECT_EQ("# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = Thimsy Classic\n"
              "WiimoteProfile2 = Thimsy Classic P2\nWiimoteProfile3 = Thimsy Classic P3\n"
              "WiimoteProfile4 = Thimsy Classic P4\n[Core]\nSIDevice0 = 0\nSIDevice1 = 0\n"
              "SIDevice2 = 0\nSIDevice3 = 0\n",
              dolwii::gameText(*game("RMC")));
    EXPECT_EQ("# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = Thimsy Skyward Sword\n"
              "WiimoteProfile2 = Thimsy Skyward Sword P2\nWiimoteProfile3 = Thimsy Skyward Sword P3\n"
              "WiimoteProfile4 = Thimsy Skyward Sword P4\n",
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
TEST(DolphinWiiLint, SuperPaperMario) { lint("Thimsy Super Paper Mario"); }
TEST(DolphinWiiLint, Gestures) { lint("Thimsy Gestures"); }
TEST(DolphinWiiLint, NunchukPlus) { lint("Thimsy Nunchuk Plus"); }
TEST(DolphinWiiLint, Sluggers) { lint("Thimsy Sluggers"); }
TEST(DolphinWiiLint, CoStar) { lint("Thimsy Co-Star"); }
TEST(DolphinWiiLint, Party) { lint("Thimsy Party"); }
TEST(DolphinWiiLint, Racer) { lint("Thimsy Racer"); }
TEST(DolphinWiiLint, ExciteTruck) { lint("Thimsy Excite Truck"); }
TEST(DolphinWiiLint, ProStreet) { lint("Thimsy ProStreet"); }
TEST(DolphinWiiLint, NunchukTilt) { lint("Thimsy Nunchuk Tilt"); }
TEST(DolphinWiiLint, ClassicNoPointer) { lint("Thimsy Classic No Pointer"); }
TEST(DolphinWiiLint, PrimeTrilogy) { lint("Thimsy Prime Trilogy"); }

// What each multiplayer layout is for (what its expressions do was run in Dolphin's own parser, 2026-12-23).
TEST(DolphinWiiLint, TheMultiplayerLayouts) {
    // The Co-Star: a remote alone, its star on either stick, hidden until that player joins, then never
    // hidden again (Auto-Hide would drop it while it holds an enemy).
    const auto c = dolwii::profileLines(*data().profile("Thimsy Co-Star"), kPad);
    EXPECT_EQ("None", value(c, "Extension"));
    for (const auto& kv : c) EXPECT_EQ(std::string::npos, kv.first.find("Nunchuk")) << kv.first;
    EXPECT_EQ("`Axis 11-` | `Axis 0-`", value(c, "IR/Left"));
    EXPECT_EQ("False", value(c, "IR/Auto-Hide"));
    EXPECT_EQ(0u, value(c, "IR/Hide").find("!($joined = $joined | ("));
    // Party: L3 turns the remote, and the face buttons and the left stick turn with it.
    const auto p = dolwii::profileLines(*data().profile("Thimsy Party"), kPad);
    EXPECT_EQ("toggle(`Button L3`)", value(p, "Options/Sideways Wiimote"));
    EXPECT_EQ("`Button Y` | (`Button B` & toggle(`Button L3`))", value(p, "Buttons/2"));
    EXPECT_EQ("`Button L1` | (`Button A` & !toggle(`Button L3`))", value(p, "Buttons/A"));
    // Racer: gas on R2 (the remote's 2), steered by tilting only.
    const auto r = dolwii::profileLines(*data().profile("Thimsy Racer"), kPad);
    EXPECT_EQ("True", value(r, "Options/Sideways Wiimote"));
    EXPECT_EQ("`Button B` | `Axis 18+`", value(r, "Buttons/2"));
    EXPECT_EQ("`Axis 0-`", value(r, "Tilt/Left"));
    EXPECT_EQ("`Axis 15-`", value(r, "D-Pad/Left"));
    // Excite Truck: the turbo is the remote's D-pad, and the left thumb steers, so L1 presses it (and is
    // no other button).
    const auto e = dolwii::profileLines(*data().profile("Thimsy Excite Truck"), kPad);
    EXPECT_EQ("`Axis 16-` | `Button L1`", value(e, "D-Pad/Up"));
    EXPECT_EQ("`Button X`", value(e, "Buttons/A"));
    // ProStreet: sideways until L3, which points the remote for a drag race: gas (B) on R2, the right
    // stick flicks up and down to shift instead of moving the pointer.
    const auto d = dolwii::profileLines(*data().profile("Thimsy ProStreet"), kPad);
    EXPECT_EQ("!toggle(`Button L3`)", value(d, "Options/Sideways Wiimote"));
    EXPECT_EQ("`Button Y` | (`Axis 18+` & toggle(`Button L3`))", value(d, "Buttons/B"));
    EXPECT_EQ("`Axis 14-` & toggle(`Button L3`)", value(d, "Swing/Up"));
    EXPECT_EQ("`Axis 14-` & !toggle(`Button L3`)", value(d, "IR/Up"));
    // Nunchuk Tilt: L1 is the twist, a roll only (a pitch would move the aim), so the right thumb still aims.
    const auto n = dolwii::profileLines(*data().profile("Thimsy Nunchuk Tilt"), kPad);
    EXPECT_EQ("`Axis 11-`", value(n, "IR/Left"));
    EXPECT_EQ("`Button L1`", value(n, "Tilt/Right"));
    EXPECT_EQ("90", value(n, "Tilt/Angle"));
    for (const char* k : {"Tilt/Left", "Tilt/Forward", "Tilt/Backward"}) EXPECT_EQ("", value(n, k)) << k;
    EXPECT_EQ("`Button B`", value(n, "Nunchuk/Buttons/C"));
    EXPECT_EQ("`Axis 18+`", value(n, "Buttons/B"));
    // "+1", never "1": Dolphin would take a bare 1 for an input of that name.
    EXPECT_EQ("+1", value(dolwii::profileLines(*data().profile("Thimsy Classic No Pointer"), kPad), "IR/Hide"));
    // Prime Trilogy: Prime 3's, with missiles (the D-pad's Down) on R1 and off the jump button.
    const auto t = dolwii::profileLines(*data().profile("Thimsy Prime Trilogy"), kPad);
    EXPECT_EQ("`Button R1`", value(t, "D-Pad/Down"));
    EXPECT_EQ("`Button B`", value(t, "Buttons/B"));
}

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
    // A folder that cannot be written needs a disk file system (root's chattr +i is refused on tmpfs). The host
    // runner points TMPDIR at tmpfs for speed (a run writes near 200 files, each fsynced: minutes on a slow disk),
    // so this one test keeps its folder on /var/tmp.
    const char* const oldTmp = getenv("TMPDIR");
    const std::string keepTmp = oldTmp ? oldTmp : "";
    struct stat vt;
    if (stat("/var/tmp", &vt) == 0 && S_ISDIR(vt.st_mode)) setenv("TMPDIR", "/var/tmp", 1);
    nanotest::TempDir t("dolwii");
    if (oldTmp) setenv("TMPDIR", keepTmp.c_str(), 1);
    else unsetenv("TMPDIR");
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
    EXPECT_EQ(dolwii::gameText(*game("RMC")), slurp(gs(t, "RMC")));
    EXPECT_EQ(dolwii::gameText(*game("SF8")), slurp(gs(t, "SF8")));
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
    // Dolphin MMJR writes the same folder.
    p.running = {"org.dolphinemu.mmjr"};
    EXPECT_TRUE(dolwii::run(p).ran == dolwii::Ran::kRunning);
    EXPECT_EQ(owner(), slurp(t / "files/Config/WiimoteNew.ini"));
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

// The Co-Star's layout deleted: Mario Galaxy's files name it, so they go too; the other games stay.
TEST(DolphinWiiRun, ADeletedCoStarTakesTheGalaxyFiles) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_TRUE(exists(gs(t, "RMG")));
    ASSERT_EQ(0, unlink(prof(t, "Thimsy Co-Star P2").c_str()));
    dolwii::run(places(t));
    EXPECT_FALSE(exists(gs(t, "RMG")));
    EXPECT_FALSE(exists(gs(t, "SB4")));
    EXPECT_TRUE(exists(prof(t, "Thimsy Mario Galaxy")));
    EXPECT_TRUE(exists(gs(t, "RMC")));
}

// The Galaxy file shipped before the Co-Star (all four on Mario Galaxy's layout) is updated.
TEST(DolphinWiiRun, AnEarlierGalaxyFileGetsTheCoStar) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Game before = *game("RMG");
    before.others.clear();
    put(gs(t, "RMG"), dolwii::gameText(before));
    dolwii::run(places(t));
    EXPECT_EQ(dolwii::gameText(*game("RMG")), slurp(gs(t, "RMG")));
}

// Dolphin's own copy of the Galaxy lines (its per-game settings saved on the earlier build) wins over the
// 3-letter file: it gets the Co-Star too, once; the user's other settings in it stay.
TEST(DolphinWiiRun, AnEarlierGalaxyCopyGetsTheCoStar) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    put(gs(t, "RMGE01"), "[Core]\nCPUThread = True\n[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\n"
                         "WiimoteProfile2 = Thimsy Mario Galaxy P2\nWiimoteProfile3 = Thimsy Mario Galaxy P3\n"
                         "WiimoteProfile4 = Thimsy Mario Galaxy P4\n");
    dolwii::run(places(t));
    EXPECT_EQ("[Core]\nCPUThread = True\n[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\n"
              "WiimoteProfile2 = Thimsy Co-Star P2\nWiimoteProfile3 = Thimsy Co-Star P3\n"
              "WiimoteProfile4 = Thimsy Co-Star P4\n", slurp(gs(t, "RMGE01")));
    EXPECT_TRUE(dolwii::run(places(t)).written.empty());
}

// The slots56 step completes a user's own 3-letter Galaxy file with the Co-Star, as Thimsy's names it.
TEST(DolphinWiiRun, Slots56GivesAUsersGalaxyFileTheCoStar) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    put(gs(t, "RMG"), "[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\n[Core]\nCPUThread = True\n");
    dolwii::Places p = places(t);
    p.padName = "Thimsy Player 1";
    p.oldPadName = kPad;
    dolwii::run(p);
    EXPECT_EQ("[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\nWiimoteProfile2 = Thimsy Co-Star P2\n"
              "WiimoteProfile3 = Thimsy Co-Star P3\nWiimoteProfile4 = Thimsy Co-Star P4\n[Core]\nCPUThread = True\n",
              slurp(gs(t, "RMG")));
}

// The switch off, cut short (the power gone) after its deletions: what is about to be deleted is recorded
// first, so on again brings the files back and never takes them for the user's deletions. The cut: the
// folder refuses the deletions, then the files go by hand.
TEST(DolphinWiiRun, ASwitchOffCutShortLosesNoGame) {
    const char* const oldTmp = getenv("TMPDIR");
    const std::string keepTmp = oldTmp ? oldTmp : "";
    struct stat vt;   // a disk folder, as AFailedUpdateKeepsTheGameFiles
    if (stat("/var/tmp", &vt) == 0 && S_ISDIR(vt.st_mode)) setenv("TMPDIR", "/var/tmp", 1);
    nanotest::TempDir t("dolwii");
    if (oldTmp) setenv("TMPDIR", keepTmp.c_str(), 1);
    else unsetenv("TMPDIR");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    dolwii::run(p);
    p.gameLayouts = false;
    const std::string dir = t / "files/GameSettings";
    if (!lockDir(dir, true)) GTEST_SKIP() << "this file system cannot make a folder unwritable";
    const dolwii::Result r = dolwii::run(p);
    ASSERT_TRUE(lockDir(dir, false));
    EXPECT_TRUE(r.removed.empty());
    ASSERT_TRUE(exists(gs(t, "RSB")));
    ASSERT_EQ(0, unlink(gs(t, "RSB").c_str()));   // gone, and the rest still there
    p.gameLayouts = true;
    dolwii::run(p);
    EXPECT_TRUE(exists(gs(t, "RSB")));
    EXPECT_TRUE(exists(gs(t, "RMC")));
    nanoowned::FileRecord rec;
    ASSERT_TRUE(nanoowned::fileRecord(p.sidecar, gs(t, "RMC"), &rec));
    EXPECT_EQ("written", rec.values["state"]);   // the ones left in place are Thimsy's again
}

// Move Emulator Files (review58-5): the folders on the card, the records still of the internal ones. A
// profile and a game file the user deleted before the move are not written again on the card.
TEST(DolphinWiiRun, AMoveKeepsTheUsersDeletions) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_EQ(0, unlink(gs(t, "SOU").c_str()));
    ASSERT_EQ(0, unlink(prof(t, "Thimsy Classic").c_str()));
    dolwii::run(places(t));   // recorded as the user's deletions
    ASSERT_EQ(0, mkdir((t / "card").c_str(), 0755));
    ASSERT_EQ(0, rename((t / "files").c_str(), (t / "card/files").c_str()));   // what the move copied
    dolwii::Places p = places(t);
    p.roots[0] = {t / "card/files/Config", t / "card/files/GameSettings", t / "files/Config", t / "files/GameSettings"};
    const dolwii::Result r = dolwii::run(p);
    EXPECT_FALSE(exists(t / "card/files/GameSettings/SOU.ini"));
    EXPECT_FALSE(exists(t / "card/files/Config/Profiles/Wiimote/Thimsy Classic.ini"));
    EXPECT_TRUE(exists(t / "card/files/GameSettings/RZD.ini"));
    EXPECT_TRUE(r.written.empty());
    // Without the records before the move, both would come back (the test is of the fallback).
    dolwii::Places unmoved = places(t);
    unmoved.roots[0] = {t / "card/files/Config", t / "card/files/GameSettings"};
    unmoved.sidecar = t / "other.json";
    dolwii::run(unmoved);
    EXPECT_TRUE(exists(t / "card/files/Config/Profiles/Wiimote/Thimsy Classic.ini"));
}

// The switch off while the records cannot be saved (a full /data, review58-6): nothing is deleted, so no
// file is lost to a record that still says written.
TEST(DolphinWiiRun, ASwitchOffNotRecordedDeletesNothing) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    dolwii::run(p);
    p.gameLayouts = false;
    if (!lockDir(t.path(), true)) GTEST_SKIP() << "this file system cannot make a folder unwritable";
    const dolwii::Result r = dolwii::run(p);
    ASSERT_TRUE(lockDir(t.path(), false));
    EXPECT_TRUE(r.removed.empty());
    EXPECT_TRUE(exists(gs(t, "RSB")));
    EXPECT_TRUE(exists(gs(t, "RMC")));
    p.gameLayouts = true;
    dolwii::run(p);
    EXPECT_TRUE(exists(gs(t, "RSB")));
}

// The same move, and a table without one of the games: its file goes from the card too.
TEST(DolphinWiiRun, AGameOutOfTheTableAfterAMoveLosesItsFile) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_EQ(0, mkdir((t / "card").c_str(), 0755));
    ASSERT_EQ(0, rename((t / "files").c_str(), (t / "card/files").c_str()));
    dolwii::Places p = places(t);
    p.roots[0] = {t / "card/files/Config", t / "card/files/GameSettings", t / "files/Config", t / "files/GameSettings"};
    auto& games = p.data.games;
    games.erase(std::remove_if(games.begin(), games.end(), [](const dolwii::Game& g) { return g.id3 == "RMC"; }),
                games.end());
    dolwii::run(p);
    EXPECT_FALSE(exists(t / "card/files/GameSettings/RMC.ini"));
    EXPECT_TRUE(exists(t / "card/files/GameSettings/RZD.ini"));
}

// Co-Star's player 1 copy names no game (Mario Galaxy's player 1 has its own layout): deleted, it takes
// no game file with it (review58-7).
TEST(DolphinWiiRun, AnUnusedCoStarCopyTakesNothing) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_TRUE(exists(prof(t, "Thimsy Co-Star")));
    ASSERT_EQ(0, unlink(prof(t, "Thimsy Co-Star").c_str()));
    dolwii::run(places(t));
    dolwii::run(places(t));
    EXPECT_TRUE(exists(gs(t, "RMG")));
    EXPECT_TRUE(exists(gs(t, "SB4")));
    EXPECT_FALSE(exists(prof(t, "Thimsy Co-Star")));
}

// Every file's record is in the sidecar after a run, though they are written together.
TEST(DolphinWiiRun, EveryFileIsRecorded) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    const dolwii::Result r = dolwii::run(places(t));
    size_t files = 0;
    for (const auto& g : data().games) files += g.profile != "default";
    // Four copies of each profile, the game files, and Wii Remote 1.
    EXPECT_EQ(4 * data().profiles.size() + files + 1, r.written.size());
    nanoowned::FileRecord rec;
    for (const auto& f : r.written)
        EXPECT_TRUE(nanoowned::fileRecord(t / "owned.json", f.find("WiimoteNew.ini") == std::string::npos ? f : f + "#Wiimote1", &rec)) << f;
}

// A run cut short before its records were written (the sidecar as it was): the next one knows the
// files as Thimsy's, writes none again and records them.
TEST(DolphinWiiRun, ARunCutShortIsRecordedByTheNext) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_EQ(0, unlink((t / "owned.json").c_str()));
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_TRUE(r.written.empty());
    nanoowned::FileRecord rec;
    EXPECT_TRUE(nanoowned::fileRecord(t / "owned.json", prof(t, "Thimsy Party P3"), &rec));
    EXPECT_TRUE(nanoowned::fileRecord(t / "owned.json", gs(t, "RSB"), &rec));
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
    // Its profile is there: the invariant completes the user's copy with P2-P4.
    EXPECT_EQ("[Controls]\nWiimoteProfile1 = Thimsy Sideways\nWiimoteProfile2 = Thimsy Sideways P2\n"
              "WiimoteProfile3 = Thimsy Sideways P3\nWiimoteProfile4 = Thimsy Sideways P4\n",
              slurp(gs(t, "SF8E01")));
}

TEST(DolphinWiiData, DropCopiedLines) {
    std::string t = "[Controls]\r\nWiimoteProfile1 = Thimsy Classic\r\nPadType0 = 0\r\nPadType1 = 0\r\n[Core]\r\nSIDevice0 = 0\r\n";
    EXPECT_TRUE(dolwii::dropCopiedLines(&t, "Thimsy Classic", 0));
    EXPECT_EQ("[Controls]\r\n[Core]\r\n", t);   // PadType0..3 all go for a Classic game
    t = "[Controls]\nWiimoteProfile1 = Thimsy Sideways\nPadType0 = 0\n";
    EXPECT_TRUE(dolwii::dropCopiedLines(&t, "Thimsy Sideways", -1));
    EXPECT_EQ("[Controls]\nPadType0 = 0\n", t);   // not a Classic game: the user's pad choice stays
    t = "[Controls]\nWiimoteProfile1 = Thimsy Classic\n";
    EXPECT_FALSE(dolwii::dropCopiedLines(&t, "Thimsy Sideways", -1));
    t = "[Core]\nWiimoteProfile1 = Thimsy Classic\n";   // not in [Controls]
    EXPECT_FALSE(dolwii::dropCopiedLines(&t, "Thimsy Classic", 0));
    // Players 2-4 on the Co-Star's layout, or still on the earlier one: both go with player 1's line.
    t = "[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\nWiimoteProfile2 = Thimsy Co-Star P2\n"
        "WiimoteProfile3 = Thimsy Mario Galaxy P3\nWiimoteProfile4 = Mine\n";
    EXPECT_TRUE(dolwii::dropCopiedLines(&t, "Thimsy Mario Galaxy", -1, "Thimsy Co-Star"));
    EXPECT_EQ("[Controls]\nWiimoteProfile4 = Mine\n", t);
}

// All four lines as Thimsy wrote them before the Co-Star: players 2-4 move to it. Any line of the user's
// own keeps the file as it is.
TEST(DolphinWiiData, MoveToOthers) {
    const std::string before = "[Controls]\r\nWiimoteProfile1 = Thimsy Mario Galaxy\r\nWiimoteProfile2 = Thimsy Mario Galaxy P2\r\n"
                               "PadType0 = 0\r\nWiimoteProfile3 = Thimsy Mario Galaxy P3\r\nWiimoteProfile4 = Thimsy Mario Galaxy P4\r\n";
    std::string t = before;
    EXPECT_TRUE(dolwii::moveToOthers(&t, "Thimsy Mario Galaxy", "Thimsy Co-Star"));
    EXPECT_EQ("[Controls]\r\nWiimoteProfile1 = Thimsy Mario Galaxy\r\nWiimoteProfile2 = Thimsy Co-Star P2\r\n"
              "PadType0 = 0\r\nWiimoteProfile3 = Thimsy Co-Star P3\r\nWiimoteProfile4 = Thimsy Co-Star P4\r\n", t);
    EXPECT_FALSE(dolwii::moveToOthers(&t, "Thimsy Mario Galaxy", "Thimsy Co-Star"));   // once
    t = before;
    EXPECT_FALSE(dolwii::moveToOthers(&t, "Thimsy Mario Galaxy", ""));   // the game has no other layout
    t.replace(t.find("Thimsy Mario Galaxy P3"), 22, "Mine");
    const std::string mine = t;
    EXPECT_FALSE(dolwii::moveToOthers(&t, "Thimsy Mario Galaxy", "Thimsy Co-Star"));
    EXPECT_EQ(mine, t);
}

// A user's Galaxy file naming player 1's layout only: players 2-4 get the Co-Star's.
TEST(DolphinWiiData, CompleteProfilesWithOthers) {
    std::string t = "[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\n";
    EXPECT_TRUE(dolwii::completeProfiles(&t, "Thimsy Mario Galaxy", "Thimsy Co-Star"));
    EXPECT_EQ("[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\nWiimoteProfile2 = Thimsy Co-Star P2\n"
              "WiimoteProfile3 = Thimsy Co-Star P3\nWiimoteProfile4 = Thimsy Co-Star P4\n", t);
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

// padmerge56 section 15.3: P2-P4 profile copies bind their slot, rumble unqualified, no IMU.
TEST(DolphinWiiRun, PlayerProfilesBindTheirSlot) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    for (int n = 2; n <= 4; n++) {
        const std::string text = slurp(prof(t, "Thimsy Nunchuk P" + std::to_string(n)));
        EXPECT_NE(std::string::npos,
                  text.find("Device = Android/" + std::to_string(n) + "/Thimsy Player " +
                            std::to_string(n) + "\n")) << n;
        EXPECT_NE(std::string::npos, text.find("Rumble/Motor = `Motor 0`")) << n;
        EXPECT_EQ(std::string::npos, text.find("Device Sensors")) << n;
    }
}

// A user's GameSettings copy naming only WiimoteProfile1 is completed, nothing else touched.
TEST(DolphinWiiRun, AUsersCopyIsCompletedToFourRemotes) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    put(gs(t, "RMCE01"), "[Controls]\nWiimoteProfile1 = Thimsy Classic\n[Video_Settings]\nInternalResolution = 2\n");
    dolwii::run(places(t));
    EXPECT_EQ("[Controls]\nWiimoteProfile1 = Thimsy Classic\nWiimoteProfile2 = Thimsy Classic P2\n"
              "WiimoteProfile3 = Thimsy Classic P3\nWiimoteProfile4 = Thimsy Classic P4\n"
              "[Video_Settings]\nInternalResolution = 2\n", slurp(gs(t, "RMCE01")));
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_TRUE(r.written.empty());
}

// slots56: Device lines naming the old pad are renamed once, Hotkeys.ini never.
TEST(DolphinWiiRun, Slots56RenamesTheOldPadOnce) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    put(t / "files/Config/GCPadNew.ini",
        "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\n"
        "Buttons/A = `Android/1/Xbox Wireless Controller:Button A`\n"
        // A real Xbox pad (controller number 3) the user bound to port 2 is not the old virtual
        // pad: it is never moved onto player 1 (section 15.3 renames Android/1/<old name> only).
        "[GCPad2]\nDevice = Android/3/Xbox Wireless Controller\n"
        "Buttons/A = `Android/3/Xbox Wireless Controller:Button A`\n"
        // A longer name is another device, and Android/10/ is not controller number 1.
        "[GCPad3]\nDevice = Android/1/Xbox Wireless Controller Elite\n"
        "[GCPad4]\nDevice = Android/10/Xbox Wireless Controller\n");
    put(t / "files/Config/Hotkeys.ini", "[Hotkeys]\nDevice = Android/1/Xbox Wireless Controller\n");
    dolwii::Places p = places(t);
    p.padName = "Thimsy Player 1";
    p.oldPadName = kPad;
    dolwii::run(p);
    const std::string gc = slurp(t / "files/Config/GCPadNew.ini");
    EXPECT_NE(std::string::npos, gc.find("Device = Android/1/Thimsy Player 1\n"));
    EXPECT_NE(std::string::npos, gc.find("`Android/1/Thimsy Player 1:Button A`"));
    EXPECT_NE(std::string::npos, gc.find("[GCPad2]\nDevice = Android/3/Xbox Wireless Controller\n"
                                         "Buttons/A = `Android/3/Xbox Wireless Controller:Button A`\n"));
    EXPECT_NE(std::string::npos, gc.find("Device = Android/1/Xbox Wireless Controller Elite\n"));
    EXPECT_NE(std::string::npos, gc.find("Device = Android/10/Xbox Wireless Controller\n"));
    EXPECT_EQ("[Hotkeys]\nDevice = Android/1/Xbox Wireless Controller\n",
              slurp(t / "files/Config/Hotkeys.ini"));
    // Once: a later old-name line is the user's, left alone.
    put(t / "files/Config/GCPadNew.ini", "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\n");
    dolwii::run(p);
    EXPECT_EQ("[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\n",
              slurp(t / "files/Config/GCPadNew.ini"));
}

// A Config that is a link (the caller resolves Move Emulator Files' links first): nothing is written through
// it, nothing is recorded as done, and it says so (test 57 passed such a folder by without a word).
TEST(DolphinWiiRun, ALinkedConfigIsNotedNotDone) {
    nanotest::TempDir t("dolwii");
    const std::string gc = "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\n";
    put(t / "card/Config/GCPadNew.ini", gc);
    put(t / "files/x", "");
    ASSERT_EQ(0, symlink((t / "card/Config").c_str(), (t / "files/Config").c_str()));
    dolwii::Places p = places(t);
    p.padName = "Thimsy Player 1";
    p.oldPadName = kPad;
    const dolwii::Result r = dolwii::run(p);
    ASSERT_EQ(1u, r.notes.size());
    EXPECT_NE(std::string::npos, r.notes[0].find("/Config: a link"));
    EXPECT_EQ(gc, slurp(t / "card/Config/GCPadNew.ini"));
    // The folder it points at, as the caller now gives it: renamed.
    p.roots[0].config = t / "card/Config";
    dolwii::run(p);
    EXPECT_EQ("[GCPad1]\nDevice = Android/1/Thimsy Player 1\n", slurp(t / "card/Config/GCPadNew.ini"));
}

// PROV-2: with Controller Enable off there is no slot device and Android/1/<old name> is a real pad (a
// built-in pad of that name, say). Nothing is renamed, Thimsy's own profiles and Wii Remote 1 name that
// pad too, and nothing is recorded, so turning the setting on renames it all then.
TEST(DolphinWiiRun, ControllerEnableOffKeepsTheRealPad) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    const std::string gc = "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\n"
                           "Buttons/A = `Android/1/Xbox Wireless Controller:Button A`\n";
    put(t / "files/Config/GCPadNew.ini", gc);
    const std::string mine = "[Profile]\nDevice = Android/1/Xbox Wireless Controller\nButtons/A = `Button A`\n";
    put(t / "files/Config/Profiles/GCPad/Mine.ini", mine);
    // Thimsy's profile as test 56 wrote it, for the pad that is there.
    const dolwii::Profile* nunchuk = data().profile(dolwii::kDefaultProfile);
    ASSERT_TRUE(nunchuk != nullptr);
    const std::string was = dolwii::profileText(*nunchuk, kPad);
    put(prof(t, dolwii::kDefaultProfile), was);
    dolwii::Places p = places(t);
    p.padName = "Thimsy Player 1";
    p.oldPadName = kPad;
    p.controllerEnable = false;
    for (int launch = 0; launch < 2; launch++) {   // provisioning, then the run before a launch
        dolwii::run(p);
        EXPECT_EQ(gc, slurp(t / "files/Config/GCPadNew.ini"));
        EXPECT_EQ(mine, slurp(t / "files/Config/Profiles/GCPad/Mine.ini"));
        EXPECT_EQ(was, slurp(prof(t, dolwii::kDefaultProfile)));
        const auto w1 = dolwii::sectionLines(slurp(t / "files/Config/WiimoteNew.ini"), "Wiimote1");
        EXPECT_EQ("Android/1/Xbox Wireless Controller", value(w1, "Device"));
        EXPECT_FALSE(value(w1, "Buttons/A").empty());   // the layout is still filled in
        p.launchId3 = "RMC";
    }
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, std::string(dolwii::kSlots56Id) + p.roots[0].config));
    // On: renamed now, everywhere.
    p.launchId3.clear();
    p.controllerEnable = true;
    dolwii::run(p);
    EXPECT_NE(std::string::npos, slurp(t / "files/Config/GCPadNew.ini").find("Device = Android/1/Thimsy Player 1\n"));
    EXPECT_NE(std::string::npos, slurp(t / "files/Config/Profiles/GCPad/Mine.ini").find("Android/1/Thimsy Player 1\n"));
    EXPECT_EQ(dolwii::profileText(*nunchuk, "Thimsy Player 1"), slurp(prof(t, dolwii::kDefaultProfile)));
    EXPECT_EQ("Android/1/Thimsy Player 1",
              value(dolwii::sectionLines(slurp(t / "files/Config/WiimoteNew.ini"), "Wiimote1"), "Device"));
    EXPECT_TRUE(nanoowned::migrationDone(p.sidecar, std::string(dolwii::kSlots56Id) + p.roots[0].config));
}

// A folder renamed while Controller Enable was on keeps the slot device's name when the setting goes off
// (nothing is undone: a release note), so Thimsy's profiles and the user's files keep naming one pad.
TEST(DolphinWiiRun, ControllerEnableOffAfterTheRenameUndoesNothing) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    p.padName = "Thimsy Player 1";
    p.oldPadName = kPad;
    dolwii::run(p);
    p.controllerEnable = false;
    EXPECT_TRUE(dolwii::run(p).written.empty());
    EXPECT_NE(std::string::npos,
              slurp(prof(t, dolwii::kDefaultProfile)).find("Device = Android/1/Thimsy Player 1\n"));
}

// padmerge56 review (Xm6): the L2/R2 pin step records itself done once it has looked at the Dolphin
// files, and looks for "Thimsy Player 1" (trigpins::Places::padName). NanoHotkeys provision() therefore
// runs this step's slots56 rename first; this is the engine contract that order rests on: after the
// rename the pin step moves the old pad's L2/R2 to the trigger axes; run the other way round it
// finds nothing and never comes back.
TEST(DolphinWiiRun, Slots56RenamesBeforeThePinStepSoItsTriggersMove) {
    const std::string old = "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\n"
                            "Triggers/L = `Button L2`\nTriggers/R = `Button R2`\n";
    auto pins = [](const nanotest::TempDir& t) {
        trigpins::Places tp;
        tp.dolphinConfigDirs.push_back(t / "files/Config");
        tp.padName = "Thimsy Player 1";
        tp.sidecar = t / "owned.json";
        tp.padAnalogOnly = true;
        return trigpins::run(tp);
    };
    {   // The order provision() has: rename, then pins.
        nanotest::TempDir t("dolwii");
        put(t / "files/Config/WiimoteNew.ini", owner());
        put(t / "files/Config/GCPadNew.ini", old);
        dolwii::Places p = places(t);
        p.padName = "Thimsy Player 1";
        p.oldPadName = kPad;
        dolwii::run(p);
        pins(t);
        EXPECT_EQ("[GCPad1]\nDevice = Android/1/Thimsy Player 1\n"
                  "Triggers/L = `Axis 17+`\nTriggers/R = `Axis 18+`\n",
                  slurp(t / "files/Config/GCPadNew.ini"));
    }
    {   // The reverse (what the code did before this review): nothing moved, and recorded done.
        nanotest::TempDir t("dolwii");
        put(t / "files/Config/WiimoteNew.ini", owner());
        put(t / "files/Config/GCPadNew.ini", old);
        pins(t);
        dolwii::Places p = places(t);
        p.padName = "Thimsy Player 1";
        p.oldPadName = kPad;
        dolwii::run(p);
        pins(t);
        EXPECT_NE(std::string::npos, slurp(t / "files/Config/GCPadNew.ini").find("`Button L2`"));
    }
}

// slots56 (section 15.3): a user's own game file naming only WiimoteProfile1 = <their profile> is completed:
// the profile's P2-P4 copies (Device changed, nothing else), a copy the user already has kept, then the lines.
// A file naming a profile that is not there is left as it is.
TEST(DolphinWiiRun, Slots56CompletesAUsersOwnProfile) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    const std::string mine =
        "[Profile]\nDevice = Android/1/Xbox Wireless Controller\nButtons/A = `Button A`\n"
        "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n";
    put(t / "files/Config/Profiles/Wiimote/My Kart.ini", mine);
    const std::string own3 = "[Profile]\nDevice = Android/3/Thimsy Player 3\nButtons/A = `Button B`\n";
    put(t / "files/Config/Profiles/Wiimote/My Kart P3.ini", own3);
    put(gs(t, "ZZZE01"), "[Controls]\nWiimoteProfile1 = My Kart\n[Video_Settings]\nInternalResolution = 2\n");
    const std::string ghost = "[Controls]\nWiimoteProfile1 = Ghost\n";
    put(gs(t, "ZZYE01"), ghost);
    dolwii::Places p = places(t);
    p.padName = "Thimsy Player 1";
    p.oldPadName = kPad;
    dolwii::run(p);
    EXPECT_EQ("[Profile]\nDevice = Android/1/Thimsy Player 1\nButtons/A = `Button A`\n"
              "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n",
              slurp(prof(t, "My Kart")));
    EXPECT_EQ("[Profile]\nDevice = Android/2/Thimsy Player 2\nButtons/A = `Button A`\n"
              "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n",
              slurp(prof(t, "My Kart P2")));
    EXPECT_EQ("[Profile]\nDevice = Android/4/Thimsy Player 4\nButtons/A = `Button A`\n"
              "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n",
              slurp(prof(t, "My Kart P4")));
    EXPECT_EQ(own3, slurp(prof(t, "My Kart P3")));
    EXPECT_EQ("[Controls]\nWiimoteProfile1 = My Kart\nWiimoteProfile2 = My Kart P2\n"
              "WiimoteProfile3 = My Kart P3\nWiimoteProfile4 = My Kart P4\n"
              "[Video_Settings]\nInternalResolution = 2\n",
              slurp(gs(t, "ZZZE01")));
    EXPECT_EQ(ghost, slurp(gs(t, "ZZYE01")));
    EXPECT_FALSE(exists(prof(t, "Ghost P2")));
    // Once: the next run changes nothing.
    EXPECT_TRUE(dolwii::run(p).written.empty());
}

TEST(DolphinWiiData, UserProfileCopyChangesOnlyTheDeviceLine) {
    EXPECT_EQ("[Profile]\r\nDevice = Android/2/Thimsy Player 2\r\nButtons/A = `Button A`\r\n",
              dolwii::userProfileCopy("[Profile]\r\nDevice = Android/1/Xbox Wireless Controller\r\n"
                                      "Buttons/A = `Button A`\r\n", 2));
    // No Device line: one is added under [Profile].
    EXPECT_EQ("[Profile]\nDevice = Android/4/Thimsy Player 4\nButtons/A = `Button A`\n",
              dolwii::userProfileCopy("[Profile]\nButtons/A = `Button A`\n", 4));
    // Not a profile file: as it is.
    EXPECT_EQ("[Wiimote1]\nDevice = x\n", dolwii::userProfileCopy("[Wiimote1]\nDevice = x\n", 2));
    EXPECT_EQ("My Kart", dolwii::gameProfile1("[Core]\nA = 1\n[Controls]\nWiimoteProfile1 = My Kart\n"));
    EXPECT_EQ("", dolwii::gameProfile1("[Controls]\nWiimoteProfile2 = X\n"));
}

// One bind the user adds to the Wii Remote 1 Thimsy filled makes it theirs: a later version of the layout
// does not take the bind away.
TEST(DolphinWiiRun, ABindAddedToThimsysLayoutIsKept) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    dolwii::run(p);
    std::string mine = slurp(t / "files/Config/WiimoteNew.ini");
    mine.insert(mine.find("[Wiimote2]"), "Swing/Forward = `Button Y`\n");
    put(t / "files/Config/WiimoteNew.ini", mine);
    for (auto& pr : p.data.profiles)   // the next version of the layout
        if (pr.name == "Thimsy Nunchuk") pr.text += "IR/Total Yaw = 20\n";
    dolwii::run(p);
    EXPECT_EQ(mine, slurp(t / "files/Config/WiimoteNew.ini"));
}

// Dolphin adds "Source = 1" (an emulated remote) to Wii Remote 1 when it saves the file: no change of the
// user's, so a game's layout saved with it is still put back, and the line stays.
TEST(DolphinWiiRun, ALeakSavedWithTheRemotesSourceIsPutBack) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places launch = places(t);
    launch.launchId3 = "SOU";
    dolwii::run(launch);
    std::string leaked = leakedSkyward();
    leaked.insert(leaked.find("[Wiimote2]"), "Source = 1\r\n");
    put(t / "files/Config/WiimoteNew.ini", leaked);
    dolwii::run(places(t));
    const std::string fixed = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_TRUE(isNunchuk(fixed));
    EXPECT_EQ("1", value(dolwii::sectionLines(fixed, "Wiimote1"), "Source"));
}

// A second game launched while Dolphin's process is still there (cached): its layout is the one watched
// for, so it is put back too. A leak of the first game that still waits keeps the first game's watch.
TEST(DolphinWiiRun, ALaunchIntoACachedDolphinIsWatched) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places first = places(t);
    first.launchId3 = "RMG";
    dolwii::run(first);
    dolwii::Places second = places(t);
    second.launchId3 = "SOU";
    second.running.insert("org.dolphinemu.dolphinemu");
    const std::string before = slurp(t / "files/Config/WiimoteNew.ini");
    dolwii::run(second);
    EXPECT_EQ(before, slurp(t / "files/Config/WiimoteNew.ini"));
    put(t / "files/Config/WiimoteNew.ini", leakedSkyward());
    // Another launch before Dolphin is gone: Skyward Sword's leak is still there, and still known.
    dolwii::Places third = places(t);
    third.launchId3 = "RMG";
    third.running.insert("org.dolphinemu.dolphinemu");
    dolwii::run(third);
    EXPECT_EQ(leakedSkyward(), slurp(t / "files/Config/WiimoteNew.ini"));
    dolwii::run(places(t));
    EXPECT_TRUE(isNunchuk(slurp(t / "files/Config/WiimoteNew.ini")));
}

// ---- the user's own lines in Wii Remote 1 ----

namespace {
// The owner's file with a rumble motor and a battery level of the user's.
std::string withOwnLines() {
    std::string ini = owner();
    const std::string rumble = "Rumble/Motor = `Android/0/Device Sensors:Motor 0`";
    ini.replace(ini.find(rumble), rumble.size(), "Rumble/Motor = `Motor 1`\nOptions/Battery = 50");
    return ini;
}
// The next version of the Nunchuk layout.
void nextLayout(dolwii::Places* p) {
    for (auto& pr : p->data.profiles)
        if (pr.name == "Thimsy Nunchuk") pr.text += "IR/Total Yaw = 20\n";
}
std::string wiimote1Value(const std::string& ini, const std::string& key) {
    return value(dolwii::sectionLines(ini, "Wiimote1"), key);
}
}  // namespace

// What the fill keeps, the next run and a later version of the layout keep too.
TEST(DolphinWiiRun, TheUsersOtherLinesStay) {
    nanotest::TempDir t("dolwii");
    const std::string file = t / "files/Config/WiimoteNew.ini";
    put(file, withOwnLines());
    dolwii::Places p = places(t);
    dolwii::run(p);
    const std::string filled = slurp(file);
    EXPECT_TRUE(isNunchuk(filled));
    EXPECT_TRUE(dolwii::run(p).written.empty());
    EXPECT_EQ(filled, slurp(file));
    nextLayout(&p);
    dolwii::run(p);
    EXPECT_EQ("20", wiimote1Value(slurp(file), "IR/Total Yaw"));
    EXPECT_EQ("`Motor 1`", wiimote1Value(slurp(file), "Rumble/Motor"));
    EXPECT_EQ("50", wiimote1Value(slurp(file), "Options/Battery"));
}

// Rumble the user took out of Wii Remote 1 does not come back with a later version of the layout.
TEST(DolphinWiiRun, RumbleTheUserTookOutStaysOut) {
    nanotest::TempDir t("dolwii");
    const std::string file = t / "files/Config/WiimoteNew.ini";
    put(file, owner());
    dolwii::Places p = places(t);
    dolwii::run(p);
    std::string mine = slurp(file);
    const std::string rumble = "Rumble/Motor = `Android/0/Device Sensors:Motor 0`\n";
    ASSERT_NE(std::string::npos, mine.find(rumble));
    mine.erase(mine.find(rumble), rumble.size());
    put(file, mine);
    nextLayout(&p);
    dolwii::run(p);
    EXPECT_EQ("20", wiimote1Value(slurp(file), "IR/Total Yaw"));
    EXPECT_EQ(std::string::npos, slurp(file).find("Rumble/Motor"));
}

// A game's layout saved over Wii Remote 1 takes the user's lines away with it: they come back with the binds.
TEST(DolphinWiiRun, ALeakGivesTheUsersLinesBack) {
    nanotest::TempDir t("dolwii");
    const std::string file = t / "files/Config/WiimoteNew.ini";
    put(file, owner());
    dolwii::Places launch = places(t);
    launch.launchId3 = "SOU";
    dolwii::run(launch);
    // Changed after the fill, with the same game launched again.
    std::string mine = slurp(file);
    const std::string rumble = "Rumble/Motor = `Android/0/Device Sensors:Motor 0`";
    mine.replace(mine.find(rumble), rumble.size(), "Rumble/Motor = `Motor 1`\nOptions/Battery = 50");
    put(file, mine);
    dolwii::run(launch);
    EXPECT_EQ(mine, slurp(file));
    put(file, leakedSkyward());
    dolwii::run(places(t));
    const std::string fixed = slurp(file);
    EXPECT_TRUE(isNunchuk(fixed));
    EXPECT_EQ("`Motor 1`", wiimote1Value(fixed, "Rumble/Motor"));
    EXPECT_EQ("50", wiimote1Value(fixed, "Options/Battery"));
}

// ---- files edited by hand, as Dolphin reads them ----

TEST(DolphinWiiRun, BindsInASecondSectionOrAfterAByteOrderMarkAreSeen) {
    const std::string pad = "Device = Android/1/Xbox Wireless Controller\n";
    for (const std::string& mine : {"[Wiimote1]\n" + pad + "[Wiimote2]\n" + pad + "[Wiimote1]\nButtons/A = `Button Y`\n",
                                    "[wiimote1]\n" + pad + "buttons/a = `Button Y`\n",
                                    "\xEF\xBB\xBF[Wiimote1]\n" + pad + "Buttons/A = `Button Y`\n"}) {
        SCOPED_TRACE(mine);
        nanotest::TempDir t("dolwii");
        put(t / "files/Config/WiimoteNew.ini", mine);
        dolwii::run(places(t));
        EXPECT_EQ(mine, slurp(t / "files/Config/WiimoteNew.ini"));
    }
    // With no bind anywhere it is filled, as one section; the others keep their order.
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini",
        "\xEF\xBB\xBF[Wiimote1]\n" + pad + "[Wiimote2]\n" + pad + "[Wiimote1]\nSource = 1\n[BalanceBoard]\n" + pad);
    dolwii::run(places(t));
    const std::string text = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_TRUE(isNunchuk(text));
    EXPECT_EQ(0u, text.find("[Wiimote1]\n" + pad + "Source = 1\n"));
    EXPECT_EQ(std::string::npos, text.find("[Wiimote1]", 1));
    EXPECT_NE(std::string::npos, text.find("\n[Wiimote2]\n" + pad + "[BalanceBoard]\n" + pad));
}

TEST(DolphinWiiData, DropCopiedLinesReadsTheFileAsDolphinDoes) {
    std::string t = "[Controls]\nPadType1 = 6\n[Core]\nCPUThread = True\n[Controls]\nWiimoteProfile1 = Thimsy Classic\nPadType0 = 0\n";
    EXPECT_TRUE(dolwii::dropCopiedLines(&t, "Thimsy Classic", 0));
    EXPECT_EQ("[Controls]\nPadType1 = 6\n[Core]\nCPUThread = True\n", t);
    // The last line of a key counts: the user's own profile, whose pad choice stays.
    const std::string mine = "[Controls]\nWiimoteProfile1 = Thimsy Classic\nWiimoteProfile1 = My Kart\nPadType0 = 0\n";
    t = mine;
    EXPECT_FALSE(dolwii::dropCopiedLines(&t, "Thimsy Classic", 0));
    EXPECT_EQ(mine, t);
}

// ---- files that are gone ----

// WiimoteNew.ini deleted (to start again): Dolphin would make it with no Wii button bound.
TEST(DolphinWiiRun, ADeletedWiimoteNewIsFilledAgain) {
    nanotest::TempDir t("dolwii");
    const std::string file = t / "files/Config/WiimoteNew.ini";
    std::string mine = owner();
    mine.insert(mine.find("Extension = Nunchuk"), "Buttons/A = `Button A`\n");
    put(file, mine);   // the user's own binds, never Thimsy's
    dolwii::run(places(t));
    ASSERT_EQ(mine, slurp(file));
    ASSERT_EQ(0, unlink(file.c_str()));
    dolwii::run(places(t));
    EXPECT_TRUE(isNunchuk(slurp(file)));
    EXPECT_TRUE(dolwii::run(places(t)).written.empty());
}

// The records cannot be read: what is not there may have been deleted by the user, and stays away.
TEST(DolphinWiiRun, UnreadableRecordsBringNoDeletedFileBack) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    ASSERT_EQ(0, unlink(gs(t, "SOU").c_str()));
    ASSERT_EQ(0, unlink(prof(t, "Thimsy Sluggers").c_str()));
    dolwii::run(places(t));
    put(t / "owned.json", "{ cut off");
    const dolwii::Result r = dolwii::run(places(t));
    EXPECT_TRUE(r.written.empty());
    EXPECT_TRUE(r.removed.empty());
    EXPECT_FALSE(r.notes.empty());
    EXPECT_FALSE(exists(gs(t, "SOU")));
    EXPECT_FALSE(exists(prof(t, "Thimsy Sluggers")));
    EXPECT_TRUE(exists(gs(t, "RZD")));
}

// A game file is taken away only once that is recorded: otherwise the next run would take it for deleted by
// the user, and Wii Layouts on again would not bring it back.
TEST(DolphinWiiRun, ASwitchOffThatCannotBeRecordedWaits) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    dolwii::run(p);
    p.gameLayouts = false;
    const std::string block = t / "owned.json.nanotmp";   // a folder where the new sidecar would be written
    ASSERT_EQ(0, mkdir(block.c_str(), 0755));
    const dolwii::Result r = dolwii::run(p);
    EXPECT_TRUE(r.removed.empty());
    EXPECT_FALSE(r.notes.empty());
    EXPECT_TRUE(exists(gs(t, "SOU")));
    ASSERT_EQ(0, rmdir(block.c_str()));
    dolwii::run(p);
    EXPECT_FALSE(exists(gs(t, "SOU")));
    p.gameLayouts = true;
    dolwii::run(p);
    EXPECT_TRUE(exists(gs(t, "SOU")));
}

// A game file the user deleted just before switching Wii Layouts off stays deleted when it is on again.
TEST(DolphinWiiRun, AFileDeletedBeforeTheSwitchStaysDeleted) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    dolwii::run(p);
    ASSERT_EQ(0, unlink(gs(t, "SOU").c_str()));
    p.gameLayouts = false;
    dolwii::run(p);
    p.gameLayouts = true;
    dolwii::run(p);
    EXPECT_FALSE(exists(gs(t, "SOU")));
    EXPECT_TRUE(exists(gs(t, "RZD")));
}

// The fill counts as done only with its record, which the leak repair and later layouts need: here the
// sidecar takes no new record at first.
TEST(DolphinWiiRun, TheFillIsDoneOnlyOnceRecorded) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::Places p = places(t);
    p.data.games.clear();
    p.data.profiles = {*data().profile("Thimsy Nunchuk")};
    std::string full = "{\"files\": {";
    for (size_t i = 0; i < nanoowned::kMaxFiles; i++)
        full += (i ? ", " : "") + ("\"f" + std::to_string(i)) + "\": {\"sha256\": \"" + std::string(64, 'a') + "\"}";
    put(p.sidecar, full + "}}");
    const std::string id = std::string(dolwii::kFillId) + p.roots[0].config;
    dolwii::run(p);
    const std::string filled = slurp(t / "files/Config/WiimoteNew.ini");
    EXPECT_TRUE(isNunchuk(filled));
    EXPECT_FALSE(nanoowned::migrationDone(p.sidecar, id));
    put(p.sidecar, "{}");
    dolwii::run(p);
    EXPECT_EQ(filled, slurp(t / "files/Config/WiimoteNew.ini"));
    EXPECT_TRUE(nanoowned::migrationDone(p.sidecar, id));
    nanoowned::FileRecord rec;
    EXPECT_TRUE(nanoowned::fileRecord(p.sidecar, t / "files/Config/WiimoteNew.ini#Wiimote1", &rec));
}

// ---- a table that changed ----

// A game taken out of the table, or on Wii Remote 1 now: the file Thimsy wrote for it goes, the user's
// stays, and a later table that has the game again writes it again.
TEST(DolphinWiiRun, AGameOutOfTheTableLosesItsFile) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    dolwii::run(places(t));
    const std::string mine = "[Controls]\nWiimoteProfile1 = My Zelda\n";
    put(gs(t, "RZD"), mine);
    dolwii::Places next = places(t);
    auto& games = next.data.games;
    games.erase(std::remove_if(games.begin(), games.end(),
                               [](const dolwii::Game& g) { return g.id3 == "RMC" || g.id3 == "RZD"; }),
                games.end());
    for (auto& g : games)
        if (g.id3 == "SOU") g.profile = "default";
    const dolwii::Result r = dolwii::run(next);
    EXPECT_EQ(2u, r.removed.size());
    EXPECT_FALSE(exists(gs(t, "RMC")));
    EXPECT_FALSE(exists(gs(t, "SOU")));
    EXPECT_EQ(mine, slurp(gs(t, "RZD")));
    EXPECT_TRUE(exists(gs(t, "SX4")));
    dolwii::run(places(t));
    EXPECT_TRUE(exists(gs(t, "RMC")));
    EXPECT_TRUE(exists(gs(t, "SOU")));
    EXPECT_EQ(mine, slurp(gs(t, "RZD")));
}

// Super Paper Mario had Thimsy Sideways before it had its own layout. Dolphin's copy of that goes with the
// switch off; with it on the player's file is left as it is.
TEST(DolphinWiiRun, TheSwitchTakesACopyOfAnEarlierLayoutBack) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    const std::string copy = "[Controls]\nWiimoteProfile1 = Thimsy Sideways\n[Core]\nCPUThread = True\n";
    put(gs(t, "R8PE01"), copy);
    // Never Thimsy's layout for this game: chosen by the user.
    const std::string chosen = "[Controls]\nWiimoteProfile1 = Thimsy Gestures\n";
    put(gs(t, "R8PP01"), chosen);
    dolwii::Places p = places(t);
    dolwii::run(p);
    EXPECT_EQ(copy, slurp(gs(t, "R8PE01")));
    p.gameLayouts = false;
    dolwii::run(p);
    EXPECT_EQ("[Controls]\n[Core]\nCPUThread = True\n", slurp(gs(t, "R8PE01")));
    EXPECT_EQ(chosen, slurp(gs(t, "R8PP01")));
}

// The same for a layout with one of its own for players 2-4: all four lines of the copy go.
TEST(DolphinWiiRun, TheSwitchTakesAnEarlierCoStarCopyBack) {
    nanotest::TempDir t("dolwii");
    put(t / "files/Config/WiimoteNew.ini", owner());
    put(gs(t, "RMGE01"), "[Core]\nCPUThread = True\n[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\n"
                         "WiimoteProfile2 = Thimsy Co-Star P2\nWiimoteProfile3 = Thimsy Co-Star P3\n"
                         "WiimoteProfile4 = Thimsy Co-Star P4\n");
    dolwii::Places p = places(t);
    for (auto& g : p.data.games)   // a later table with another layout for the game
        if (g.id3 == "RMG") {
            g.profile = "Thimsy Gestures";
            g.others.clear();
        }
    p.gameLayouts = false;
    dolwii::run(p);
    EXPECT_EQ("[Core]\nCPUThread = True\n[Controls]\n", slurp(gs(t, "RMGE01")));
}

// The last line of a key counts, as Dolphin reads it: a user's choice after Thimsy's line stays.
TEST(DolphinWiiData, MoveToOthersReadsTheFileAsDolphinDoes) {
    const std::string mine = "[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\nWiimoteProfile2 = Thimsy Mario Galaxy P2\n"
                             "WiimoteProfile3 = Thimsy Mario Galaxy P3\nWiimoteProfile4 = Thimsy Mario Galaxy P4\n"
                             "[Core]\nCPUThread = True\n[Controls]\nWiimoteProfile2 = Mine\n";
    std::string t = mine;
    EXPECT_FALSE(dolwii::moveToOthers(&t, "Thimsy Mario Galaxy", "Thimsy Co-Star"));
    EXPECT_EQ(mine, t);
}
