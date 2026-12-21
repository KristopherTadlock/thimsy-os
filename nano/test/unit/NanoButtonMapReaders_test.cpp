// The button map's per-emulator readers on fixture trees laid out like the device (T1, T2), and
// build()'s rows through the pad model. Each fixture is an excerpt of a shipped config (RetroArch's
// payload) or written from the emulator's format at the shipped version (button_map_overlay_plan.md §3).

#include <gtest/gtest.h>

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "NanoButtonMap.h"
#include "NanoButtonMapReaders.h"
#include "NanoDigest.h"
#include "nano_test_fs.h"

using namespace android;
using namespace android::bmap;

namespace {

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

std::string nanoDir() { return nanotest::fixtureDir() + "/../.."; }

const Catalog& cat() {
    static Catalog c = [] {
        Catalog x;
        EXPECT_TRUE(loadCatalogFrom(nanoDir() + "/ps3xmb/controllers", nanoDir() + "/ps3xmb/buttonmap", &x));
        return x;
    }();
    return c;
}

// Readers walk the root without following links, so it is the fixture's real path.
// Make cannot install data files whose names have spaces or parentheses, so the fixtures spell
// them "~20", "~28", "~29"; root() copies a fixture into a temp dir under the real names.
std::string decodeName(const std::string& n) {
    std::string out;
    for (size_t i = 0; i < n.size(); i++) {
        if (n[i] == '~' && i + 2 < n.size() && isxdigit((unsigned char)n[i + 1]) && isxdigit((unsigned char)n[i + 2])) {
            out += (char)strtol(n.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else {
            out += n[i];
        }
    }
    return out;
}

void copyTree(const std::string& from, const std::string& to) {
    mkdir(to.c_str(), 0755);
    DIR* d = opendir(from.c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        const std::string src = from + "/" + n, dst = to + "/" + decodeName(n);
        struct stat st;
        if (lstat(src.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            copyTree(src, dst);
        } else if (S_ISREG(st.st_mode)) {
            std::ifstream in(src, std::ios::binary);
            std::ofstream(dst, std::ios::binary) << in.rdbuf();
        }
    }
    closedir(d);
}

std::string root(const std::string& rel) {
    static nanotest::TempDir cache("bmapfix");
    static std::map<std::string, std::string> copied;
    auto it = copied.find(rel);
    if (it != copied.end()) return it->second;
    std::string flat = rel;
    for (char& c : flat)
        if (c == '/') c = '_';
    const std::string dst = cache / flat;
    copyTree(nanotest::fixture("buttonmap/" + rel), dst);
    char buf[PATH_MAX];
    return copied[rel] = realpath(dst.c_str(), buf) ? std::string(buf) : dst;
}

std::string realDir(const nanotest::TempDir& t) {
    char buf[PATH_MAX];
    return realpath(t.path().c_str(), buf) ? std::string(buf) : t.path();
}

void writeFile(const std::string& path, const std::string& text) {
    for (size_t i = 1; i < path.size(); i++)
        if (path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    std::ofstream(path, std::ios::binary) << text;
}

PadModel cube(bool gammapad = false, bool swap = false) {
    PadSpec s;
    EXPECT_TRUE(padSpecFromJson(slurp(nanotest::fixture("buttonmap/pads/rg_cube.json")), &s));
    GamepadState gp;
    gp.running = gammapad;
    gp.swap = swap;
    return padModel(s, gp);
}

DeviceId cubeDev() {
    DeviceId d;
    d.vendor = 0x484b;
    d.product = 0x1101;
    d.name = "retrogame_joypad";
    d.descriptor = "cubedesc";
    return d;
}

DeviceId gammapadDev() {
    DeviceId d;
    d.vendor = 0x045e;
    d.product = 0x0b13;
    d.name = "Xbox Wireless Controller";
    return d;
}

ReaderEnv env(const std::string& rel, DeviceId d = cubeDev()) {
    ReaderEnv e;
    e.root = root(rel);
    e.dev = d;
    return e;
}

Context game(const std::string& emu, const std::string& sys, const std::string& core = std::string(),
             const std::string& rom = std::string()) {
    Context c;
    c.kind = Context::kGame;
    c.emulator = emu;
    c.systemId = sys;
    c.core = core;
    c.romPath = rom;
    return c;
}

// consoleId -> "Your controller", as the overlay shows it.
std::map<std::string, std::string> rows(const MapResult& r, const PadModel& pad) {
    std::map<std::string, std::string> m;
    for (const auto& row : r.rows) m[row.consoleId.empty() ? row.consoleName : row.consoleId] = rowKeys(row, pad);
    return m;
}

std::map<std::string, std::string> hotkeys(const MapResult& r) {
    std::map<std::string, std::string> m;
    for (const auto& h : r.hotkeys) m[h.action] = h.keys;
    return m;
}

const EmuBind* bind(const ReadResult& r, const std::string& id) {
    for (const auto& b : r.binds) if (b.id == id || (b.id.empty() && b.name == id)) return &b;
    return nullptr;
}

}  // namespace

// ---- the shared readers ----

TEST(ButtonMapRead, BoundedAndNoLinks) {
    nanotest::TempDir t("bmapread");
    const std::string r = realDir(t);
    writeFile(r + "/data/data/a.pkg/files/x.cfg", "a = \"1\"\n");
    writeFile(r + "/data/data/a.pkg/files/big.cfg", std::string(4096, 'x'));
    ReaderEnv e;
    e.root = r;
    std::string out;
    EXPECT_TRUE(readAppFile(e, "/data/user/0/a.pkg/files/x.cfg", &out));
    EXPECT_EQ("1", cfgValue(out, "a"));
    EXPECT_FALSE(readAppFile(e, "/data/data/a.pkg/files/big.cfg", &out, 1024));
    EXPECT_FALSE(readAppFile(e, "/data/data/a.pkg/files/../files/x.cfg", &out));
    ASSERT_EQ(0, symlink((r + "/data/data/a.pkg/files/x.cfg").c_str(), (r + "/data/data/a.pkg/files/link.cfg").c_str()));
    EXPECT_FALSE(readAppFile(e, "/data/data/a.pkg/files/link.cfg", &out));
    // An app folder that is a link is not read at all.
    mkdir((r + "/data/data/real").c_str(), 0755);
    writeFile(r + "/data/data/real/y.cfg", "k = v\n");
    ASSERT_EQ(0, symlink((r + "/data/data/real").c_str(), (r + "/data/data/b.pkg").c_str()));
    EXPECT_FALSE(readAppFile(e, "/data/data/b.pkg/y.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/data/data/none.pkg/y.cfg", &out));
}

TEST(ButtonMapRead, IniAndCfg) {
    const std::string ini = "top = 1\n[A]\nk = v\n; c = d\n[B]\nk = w\nk = x\n";
    EXPECT_EQ("v", iniValue(ini, "A", "k"));
    EXPECT_EQ("x", iniValue(ini, "B", "k"));
    EXPECT_EQ("1", iniValue(ini, "", "top"));
    bool found = true;
    EXPECT_EQ("", iniValue(ini, "A", "c", &found));
    EXPECT_FALSE(found);
    EXPECT_TRUE(iniHasSection(ini, "B"));
    EXPECT_FALSE(iniHasSection(ini, "C"));
    EXPECT_EQ("a b", cfgValue("k = \"a b\"\n# k = no\n", "k"));
    EXPECT_EQ("bare", cfgValue("k=bare", "k"));
}

// A file past the 4096th line is still read, up to the per-file line bound.
TEST(ButtonMapRead, LongFilesReadToTheLineBound) {
    std::string cfg, ini = "[S]\n";
    for (int i = 0; i < 6000; i++) {
        cfg += "pad_" + std::to_string(i) + " = \"x\"\n";
        ini += "k" + std::to_string(i) + " = x\n";
    }
    EXPECT_EQ("late", cfgValue(cfg + "k = \"late\"\n", "k"));
    EXPECT_EQ("late", iniValue(ini + "last = late\n", "S", "last"));
}

// SharedPreferences entities decode once, in one pass: a large escaped string is not a stall.
TEST(ButtonMapRead, PrefsEntitiesDecodeOnceAndQuickly) {
    nanotest::TempDir t("bmapprefs");
    const std::string r = realDir(t);
    std::string big;
    for (int i = 0; i < 150000; i++) big += "&quot;";
    writeFile(r + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml",
              "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
              "    <string name=\"blob\">" + big + "</string>\n"
              "    <string name=\"pad.lstick.mode\">&amp;lt;a&quot;&apos;&gt;</string>\n</map>\n");
    ReaderEnv e;
    e.root = r;
    const auto t0 = std::chrono::steady_clock::now();
    const ReadResult rr = readArmsx2(e, game("armsx2", "ps2"));
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(ms, 1000);
    bool seen = false;
    for (const auto& n : rr.notes) seen = seen || n == "Left stick: &lt;a\"'> mode";
    EXPECT_TRUE(seen);
}

// ---- RetroArch (T1, T2) ----

TEST(ButtonMapRetroArch, ShippedBindsOnTheCube) {
    const ReaderEnv e = env("retroarch/shipped");
    const Context c = game("retroarch", "snes", "snes9x");
    const ReadResult rr = readRetroArch(e, c, cat());
    EXPECT_EQ(Source::kConfig, rr.source);
    EXPECT_EQ("RetroArch Snes9x", rr.emulatorName);
    const MapResult r = build(e, c, cube(), cat());
    EXPECT_EQ("snes", r.drawing);
    auto m = rows(r, cube());
    EXPECT_EQ("B", m["btn-b"]);   // RetroPad B is 96: the bottom button with gammapad off
    EXPECT_EQ("A", m["btn-a"]);
    EXPECT_EQ("Y", m["btn-y"]);
    EXPECT_EQ("X", m["btn-x"]);
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("Start", m["btn-start"]);
    EXPECT_EQ("Select", m["btn-select"]);
    EXPECT_EQ("D-pad / Left stick", m["dpad"]);   // analog_dpad_mode 1, a core that never reads a stick
    auto h = hotkeys(r);
    EXPECT_EQ("Select + R2", h["Save state"]);
    EXPECT_EQ("Select + L2", h["Load state"]);
    EXPECT_EQ("Select + R1", h["Fast forward"]);
    EXPECT_EQ("Select + A", h["Rewind"]);
    EXPECT_EQ("L3 + R3", h["RetroArch menu"]);   // input_menu_toggle_gamepad_combo 2; 189 is no pad key
}

// §5's example: SNES on Snes9x in each gammapad state.
TEST(ButtonMapRetroArch, AbxySwapExample) {
    const Context c = game("retroarch", "snes", "snes9x");
    struct State { bool on, swap; const char* bottom; const char* right; const char* top; const char* left; };
    const State kStates[] = {
        {false, false, "btn-b", "btn-a", "btn-x", "btn-y"},
        {true, false, "btn-b", "btn-a", "btn-x", "btn-y"},
        {true, true, "btn-a", "btn-b", "btn-y", "btn-x"},
    };
    for (const auto& s : kStates) {
        SCOPED_TRACE(std::to_string(s.on) + std::to_string(s.swap));
        const PadModel pad = cube(s.on, s.swap);
        const MapResult r = build(env("retroarch/shipped", s.on ? gammapadDev() : cubeDev()), c, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("B", m[s.bottom]);
        EXPECT_EQ("A", m[s.right]);
        EXPECT_EQ("X", m[s.top]);
        EXPECT_EQ("Y", m[s.left]);
    }
}

TEST(ButtonMapRetroArch, AutoconfigFillsOnlyNulBinds) {
    // The gammapad virtual pad matches the Xbox profile by VID:PID; the pinned player binds still win,
    // and its trigger axes fill the nul l2/r2 axes.
    const ReadResult rr = readRetroArch(env("retroarch/shipped", gammapadDev()), game("retroarch", "psx", "pcsx_rearmed"), cat());
    bool pad = false;
    for (const auto& n : rr.notes) pad = pad || n == "Pad profile: Xbox Wireless Controller 2020.cfg";
    EXPECT_TRUE(pad);
    const EmuBind* l2 = bind(rr, "btn-l2");
    ASSERT_NE(nullptr, l2);
    bool key = false, axis = false;
    for (const auto& in : l2->in) {
        key = key || in == Input::key(104);
        axis = axis || in == Input::axis(aaxis::kLTrigger, 1);
    }
    EXPECT_TRUE(key);
    EXPECT_TRUE(axis);
    // The built-in pad matches retrogame_joypad.cfg, which has no trigger axes.
    const ReadResult cubeRr = readRetroArch(env("retroarch/shipped"), game("retroarch", "psx", "pcsx_rearmed"), cat());
    EXPECT_EQ(1u, bind(cubeRr, "btn-l2")->in.size());
}

// An autoconfig folder that is a link is neither listed nor read: no pad profile comes from it.
TEST(ButtonMapRetroArch, LinkedAutoconfigFolderIsNotUsed) {
    nanotest::TempDir t("bmaplink");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/retroarch/shipped"), r);
    const std::string ac = r + "/data/data/com.retroarch.aarch64/autoconfig";
    ASSERT_EQ(0, rename(ac.c_str(), (r + "/data/data/elsewhere").c_str()));
    ASSERT_EQ(0, symlink((r + "/data/data/elsewhere").c_str(), ac.c_str()));
    ReaderEnv e;
    e.root = r;
    e.dev = gammapadDev();
    const ReadResult rr = readRetroArch(e, game("retroarch", "psx", "pcsx_rearmed"), cat());
    for (const auto& n : rr.notes) EXPECT_EQ(std::string::npos, n.find("Pad profile")) << n;
}

// While the hotkey combo is L3 + R3, Nano moves RetroArch's own menu combo to Hold Start (7), which
// the map shows as such (hotkey_combo_plan.md D6).
TEST(ButtonMapRetroArch, HoldStartMenuCombo) {
    nanotest::TempDir t("bmaphold");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/retroarch/shipped"), r);
    const std::string path = r + "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
    std::string cfg = slurp(path);
    const std::string shipped = "input_menu_toggle_gamepad_combo = \"2\"";
    const size_t at = cfg.find(shipped);
    ASSERT_NE(std::string::npos, at);
    cfg.replace(at, shipped.size(), "input_menu_toggle_gamepad_combo = \"7\"");
    writeFile(path, cfg);
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    auto h = hotkeys(build(e, game("retroarch", "snes", "snes9x"), cube(), cat()));
    EXPECT_EQ("Hold Start", h["RetroArch menu"]);
}

// RetroArch's folder moved to the card: launches pass the card's retroarch.cfg, so the map reads it
// (raConfig), with its override and remap folders on the card too, not the default config.
TEST(ButtonMapRetroArch, ReadsTheConfigTheLaunchesPass) {
    nanotest::TempDir t("bmapcard");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/retroarch/shipped"), r);
    const std::string card = "/storage/ABCD-1234/RetroArch";
    const std::string raw = r + "/mnt/media_rw/ABCD-1234/RetroArch";
    std::string cfg = slurp(r + "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg");
    cfg += "input_player1_a_btn = \"100\"\ninput_player1_x_btn = \"97\"\n";
    cfg += "rgui_config_directory = \"" + card + "/config\"\n";
    writeFile(raw + "/retroarch.cfg", cfg);
    writeFile(raw + "/config/Snes9x/Snes9x.cfg", "input_player1_l_btn = \"103\"\ninput_player1_r_btn = \"102\"\n");
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    const Context c = game("retroarch", "snes", "snes9x");
    auto def = rows(build(e, c, cube(), cat()), cube());
    EXPECT_EQ("A", def["btn-a"]);
    EXPECT_EQ("L1", def["btn-l"]);
    e.raConfig = card + "/retroarch.cfg";
    const MapResult m = build(e, c, cube(), cat());
    auto onCard = rows(m, cube());
    EXPECT_EQ("X", onCard["btn-a"]);   // 100: the top button
    EXPECT_EQ("A", onCard["btn-x"]);
    EXPECT_EQ("R1", onCard["btn-l"]);   // the card's core override
    EXPECT_EQ("L1", onCard["btn-r"]);
    EXPECT_EQ(Source::kConfig, readRetroArch(e, c, cat()).source);
    // A card path is read at its raw folder, still without following a link.
    std::string out;
    EXPECT_TRUE(readAppFile(e, card + "/retroarch.cfg", &out));
    ASSERT_EQ(0, symlink((raw + "/retroarch.cfg").c_str(), (raw + "/link.cfg").c_str()));
    EXPECT_FALSE(readAppFile(e, card + "/link.cfg", &out));
}

// A /storage path is read at a card's raw folder only for a card's volume id: no "..", no other
// name under /storage.
TEST(ButtonMapReaders, StoragePathsReadOnlyACardsFolder) {
    nanotest::TempDir t("bmapvol");
    const std::string r = realDir(t);
    writeFile(r + "/mnt/media_rw/ABCD-1234/a.cfg", "x = \"1\"\n");
    writeFile(r + "/mnt/media_rw/emulated/a.cfg", "x = \"1\"\n");
    writeFile(r + "/mnt/media_rw/odd_vol/a.cfg", "x = \"1\"\n");
    writeFile(r + "/data/secret.cfg", "x = \"1\"\n");
    ReaderEnv e;
    e.root = r;
    std::string out;
    EXPECT_TRUE(readAppFile(e, "/storage/ABCD-1234/a.cfg", &out));
    writeFile(r + "/mnt/media_rw/public:179,1/a.cfg", "x = \"1\"\n");
    EXPECT_TRUE(readAppFile(e, "/storage/public:179,1/a.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/storage/ABCD-1234/../../../data/secret.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/storage/../data/secret.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/storage/emulatedX/a.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/storage/emulated/a.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/storage/odd_vol/a.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/storage/self/a.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/storage//ABCD-1234/a.cfg", &out));
    EXPECT_FALSE(readAppFile(e, "/storage/", &out));
}

TEST(ButtonMapRetroArch, NoConfigUsesTheProfile) {
    const ReadResult rr = readRetroArch(env("retroarch/nocfg"), game("retroarch", "snes", "snes9x"), cat());
    EXPECT_EQ(Source::kDefaults, rr.source);
    const EmuBind* b = bind(rr, "btn-b");
    ASSERT_NE(nullptr, b);
    ASSERT_FALSE(b->in.empty());
    EXPECT_EQ(Input::key(96), b->in[0]);
}

TEST(ButtonMapRetroArch, CoreOverride) {
    const Context c = game("retroarch", "snes", "snes9x");
    const MapResult r = build(env("retroarch/override"), c, cube(), cat());
    auto m = rows(r, cube());
    EXPECT_EQ("X", m["btn-a"]);   // input_player1_a_btn = 100: the top button
    EXPECT_EQ("A", m["btn-x"]);
    EXPECT_EQ("Core override: Snes9x.cfg", r.notes.at(0));
}

TEST(ButtonMapRetroArch, RemapPrecedenceGameThenFolderThenCore) {
    const PadModel pad = cube();
    // Game remap: L and R swapped, Select unmapped.
    MapResult r = build(env("retroarch/remaps"), game("retroarch", "snes", "snes9x", "/storage/emulated/0/ROMs/SNES/Super Metroid (USA).sfc"),
                        pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("R1", m["btn-l"]);
    EXPECT_EQ("L1", m["btn-r"]);
    EXPECT_EQ("\xE2\x80\x94", m["btn-select"]);
    EXPECT_EQ("B", m["btn-b"]);   // remaps don't stack: the core remap is not applied
    bool note = false;
    for (const auto& n : r.notes) note = note || n == "Game remap: Super Metroid (USA).rmp";
    EXPECT_TRUE(note);
    // Folder remap (the ROM's folder is SNES): Y and X swapped.
    r = build(env("retroarch/remaps"), game("retroarch", "snes", "snes9x", "/storage/emulated/0/ROMs/SNES/Other.sfc"), pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("Y", m["btn-x"]);
    EXPECT_EQ("X", m["btn-y"]);
    // Core remap: B and A swapped.
    r = build(env("retroarch/remaps"), game("retroarch", "snes", "snes9x", "/storage/emulated/0/ROMs/x/Other.sfc"), pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("B", m["btn-a"]);
    EXPECT_EQ("A", m["btn-b"]);
}

TEST(ButtonMapRetroArch, DeviceTypeFromTheRemap) {
    const PadModel pad = cube();
    MapResult r = build(env("retroarch/shipped"), game("retroarch", "psx", "mednafen_psx_hw"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ(0u, m.count("stick-l"));   // a digital pad: no sticks
    EXPECT_EQ("D-pad / Left stick", m["dpad"]);
    r = build(env("retroarch/psx_dualshock"), game("retroarch", "psx", "mednafen_psx_hw"), pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("Left stick", m["stick-l"]);
    EXPECT_EQ("Right stick", m["stick-r"]);
    EXPECT_EQ("L3", m["btn-l3"]);
    EXPECT_EQ("D-pad", m["dpad"]);   // the core reads the stick: no left-stick D-pad
    bool ds = false;
    for (const auto& n : r.notes) ds = ds || n == "DualShock";
    EXPECT_TRUE(ds);
}

TEST(ButtonMapRetroArch, CoreOptionsAndSystems) {
    const PadModel pad = cube();
    auto m = rows(build(env("retroarch/mesen_shift"), game("retroarch", "nes", "mesen"), pad, cat()), pad);
    EXPECT_EQ("B", m["btn-a"]);   // shifted clockwise: NES A on RetroPad B
    EXPECT_EQ("Y", m["btn-b"]);
    m = rows(build(env("retroarch/shipped"), game("retroarch", "nes", "mesen"), pad, cat()), pad);
    EXPECT_EQ("A", m["btn-a"]);
    // Genesis Plus GX on the Master System: 1 and 2.
    const MapResult sms = build(env("retroarch/shipped"), game("retroarch", "mastersystem", "genesis_plus_gx"), pad, cat());
    m = rows(sms, pad);
    EXPECT_EQ("mastersystem", sms.drawing);
    EXPECT_EQ("B", m["btn-1"]);
    EXPECT_EQ("A", m["btn-2"]);
    EXPECT_EQ(0u, m.count("btn-mode"));
    // (No N64 RetroArch core is shipped any more: Joey64 and M64Plus FZ are the Nintendo 64 emulators.)
}

// Beetle WonderSwan (libretro.c update_input): landscape X1-X4 on the D-pad, Y1-Y4 on R2/R1/L2/L1;
// the portrait layout when its options turn the buttons with the screen.
TEST(ButtonMapRetroArch, WonderSwanLandscapeAndPortrait) {
    const PadModel pad = cube();
    for (const char* sys : {"wonderswan", "wonderswancolor"}) {
        SCOPED_TRACE(sys);
        const MapResult r = build(env("retroarch/shipped"), game("retroarch", sys, "mednafen_wswan"), pad, cat());
        EXPECT_EQ(Source::kConfig, r.source);
        EXPECT_EQ(sys, r.console);
        EXPECT_EQ("wonderswan", r.drawing);
        EXPECT_EQ("RetroArch Beetle WonderSwan", r.emulatorName);
        auto m = rows(r, pad);
        EXPECT_EQ("D-pad Up / Left stick Up", m["btn-x1"]);   // analog_dpad_mode 1
        EXPECT_EQ("D-pad Right / Left stick Right", m["btn-x2"]);
        EXPECT_EQ("D-pad Down / Left stick Down", m["btn-x3"]);
        EXPECT_EQ("D-pad Left / Left stick Left", m["btn-x4"]);
        EXPECT_EQ("R2", m["btn-y1"]);
        EXPECT_EQ("R1", m["btn-y2"]);
        EXPECT_EQ("L2", m["btn-y3"]);
        EXPECT_EQ("L1", m["btn-y4"]);
        EXPECT_EQ("A", m["btn-a"]);
        EXPECT_EQ("B", m["btn-b"]);
        EXPECT_EQ("Start", m["btn-start"]);
        EXPECT_EQ("Select", m["Rotate"]);
        for (const auto& row : r.rows) EXPECT_FALSE(row.unbound()) << row.consoleId;
    }
    EXPECT_EQ("WonderSwan Color",
              build(env("retroarch/shipped"), game("retroarch", "wonderswancolor", "mednafen_wswan"), pad, cat()).consoleName);

    nanotest::TempDir t("bmapwswan");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/retroarch/shipped"), r);
    const std::string opt = r + "/data/media/0/RetroArch/config/Beetle WonderSwan/Beetle WonderSwan.opt";
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    const Context c = game("retroarch", "wonderswan", "mednafen_wswan");
    struct Case { const char* opts; bool portrait; };
    const Case kCases[] = {
        {"wswan_rotate_display = \"manual\"\nwswan_rotate_keymap = \"auto\"\n", false},
        {"wswan_rotate_display = \"portrait\"\nwswan_rotate_keymap = \"auto\"\n", true},
        {"wswan_rotate_display = \"portrait\"\nwswan_rotate_keymap = \"disabled\"\n", false},
        {"wswan_rotate_display = \"landscape\"\nwswan_rotate_keymap = \"enabled\"\n", true},
    };
    for (const auto& k : kCases) {
        SCOPED_TRACE(k.opts);
        writeFile(opt, k.opts);
        auto m = rows(build(e, c, pad, cat()), pad);
        if (k.portrait) {
            EXPECT_EQ("Y", m["btn-x1"]);   // RetroPad Y, X, A, B
            EXPECT_EQ("X", m["btn-x2"]);
            EXPECT_EQ("A", m["btn-x3"]);
            EXPECT_EQ("B", m["btn-x4"]);
            EXPECT_EQ("D-pad Left / Left stick Left", m["btn-y1"]);
            EXPECT_EQ("D-pad Up / Left stick Up", m["btn-y2"]);
            EXPECT_EQ("D-pad Right / Left stick Right", m["btn-y3"]);
            EXPECT_EQ("D-pad Down / Left stick Down", m["btn-y4"]);
            EXPECT_EQ("L1", m["btn-a"]);
            EXPECT_EQ("R1", m["btn-b"]);
        } else {
            EXPECT_EQ("D-pad Up / Left stick Up", m["btn-x1"]);
            EXPECT_EQ("R2", m["btn-y1"]);
            EXPECT_EQ("A", m["btn-a"]);
            EXPECT_EQ("B", m["btn-b"]);
        }
        EXPECT_EQ("Start", m["btn-start"]);
    }
}

TEST(ButtonMapRetroArch, UnknownCoreShowsTheRetroPad) {
    const MapResult r = build(env("retroarch/shipped"), game("retroarch", "", "someday_core"), cube(), cat());
    EXPECT_EQ("modern", r.drawing);
    auto m = rows(r, cube());
    EXPECT_EQ("B", m["btn-a"]);   // RetroPad B on the generic pad's bottom button
}

TEST(ButtonMapRetroArch, MalformedConfigIsSafe) {
    const ReadResult rr = readRetroArch(env("retroarch/malformed"), game("retroarch", "snes", "snes9x"), cat());
    EXPECT_EQ(Source::kConfig, rr.source);
    for (const auto& b : rr.binds)
        for (const auto& in : b.in) EXPECT_NE(Input::kOther, in.kind);
}

// ---- PPSSPP ----

TEST(ButtonMapPpsspp, ShippedControlsByPosition) {
    const PadModel pad = cube();
    const MapResult r = build(env("ppsspp/shipped"), game("ppsspp", "psp"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("B", m["btn-cross"]);   // the bottom button
    EXPECT_EQ("A", m["btn-circle"]);
    EXPECT_EQ("Y", m["btn-square"]);
    EXPECT_EQ("X", m["btn-triangle"]);
    EXPECT_EQ("D-pad", m["dpad"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    auto h = hotkeys(r);
    EXPECT_EQ("R2", h["Fast forward (hold)"]);   // the keyboard's 1-62 and the provisioned F2/F4 are not shown
    EXPECT_EQ("L2", h["Pause menu"]);
    EXPECT_EQ(0u, h.count("Save state"));
}

TEST(ButtonMapPpsspp, MissingKeysAreUnboundAndOtherDevicesIgnored) {
    const PadModel pad = cube();
    auto m = rows(build(env("ppsspp/mixed"), game("ppsspp", "psp"), pad, cat()), pad);
    EXPECT_EQ("A", m["btn-cross"]);            // 1-62 and 0-96 dropped, 10-97 kept
    EXPECT_EQ("L1 + B", m["btn-circle"]);      // a chord
    EXPECT_EQ("\xE2\x80\x94", m["btn-square"]);  // the section exists: a missing key is unbound
    EXPECT_EQ("D-pad Up", m["dpad-up"]);
}

TEST(ButtonMapPpsspp, NoSectionMeansDefaults) {
    const PadModel pad = cube();
    const MapResult r = build(env("ppsspp/nosection"), game("ppsspp", "psp"), pad, cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    EXPECT_EQ("B", rows(r, pad)["btn-cross"]);
    nanotest::TempDir t("bmapnone");
    ReaderEnv e;
    e.root = realDir(t);
    EXPECT_EQ(Source::kDefaults, readPpsspp(e, game("ppsspp", "psp")).source);
}

namespace {
// A 40 KB ISO 9660 image whose root folder holds UMD_DATA.BIN.
std::string tinyPspIso(const std::string& id) {
    std::string img(20 * 2048, '\0');
    char* pvd = &img[16 * 2048];
    pvd[0] = 1;
    memcpy(pvd + 1, "CD001", 5);
    auto le32 = [](char* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (char)(v >> (8 * i)); };
    le32(pvd + 156 + 2, 18);      // the root folder at sector 18
    le32(pvd + 156 + 10, 2048);
    char* dir = &img[18 * 2048];
    dir[0] = 33 + 14;
    le32(dir + 2, 19);            // UMD_DATA.BIN at sector 19
    dir[32] = 14;
    memcpy(dir + 33, "UMD_DATA.BIN;1", 14);
    memcpy(&img[19 * 2048], id.data(), id.size());
    return img;
}
}  // namespace

TEST(ButtonMapPpsspp, PerGameIniReplacesControls) {
    nanotest::TempDir t("bmapppsspp");
    const std::string r = realDir(t);
    writeFile(r + "/data/media/0/PSP/SYSTEM/ppsspp.ini", "[General]\n");
    writeFile(r + "/data/media/0/PSP/SYSTEM/controls.ini", "[ControlMapping]\nCross = 10-96\n");
    writeFile(r + "/data/media/0/ROMs/psp/Game.iso", tinyPspIso("ULUS-10041|0001|G"));
    ReaderEnv e;
    e.root = r;
    EXPECT_EQ("ULUS10041", pspDiscId(e, "/storage/emulated/0/ROMs/psp/Game.iso"));
    const Context c = game("ppsspp", "psp", "", "/storage/emulated/0/ROMs/psp/Game.iso");
    // A game file with no [ControlMapping]: PPSSPP's built-in defaults, not controls.ini.
    writeFile(r + "/data/media/0/PSP/SYSTEM/ULUS10041_ppsspp.ini", "[Graphics]\nx = 1\n");
    ReadResult rr = readPpsspp(e, c);
    EXPECT_EQ(Source::kDefaults, rr.source);
    writeFile(r + "/data/media/0/PSP/SYSTEM/ULUS10041_ppsspp.ini", "[ControlMapping]\nCross = 10-100\n");
    rr = readPpsspp(e, c);
    EXPECT_EQ(Source::kConfig, rr.source);
    EXPECT_EQ(Input::key(100), bind(rr, "btn-cross")->in.at(0));
    // Not a disc image.
    writeFile(r + "/data/media/0/ROMs/psp/junk.iso", std::string(100, 'x'));
    EXPECT_EQ("", pspDiscId(e, "/storage/emulated/0/ROMs/psp/junk.iso"));
}

// ---- Dolphin ----

TEST(ButtonMapDolphin, ExpressionsAndDevice) {
    const PadModel pad = cube();
    const MapResult r = build(env("dolphin/bound"), game("dolphin", "gc"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["btn-a"]);            // `Button B` is 97: the right button
    EXPECT_EQ("B", m["btn-b"]);
    EXPECT_EQ("X / Y", m["btn-x"]);        // an alternative
    EXPECT_EQ("Y", m["btn-y"]);            // a qualified input
    EXPECT_EQ("Left stick", m["stick-l"]);
    EXPECT_EQ("D-pad", m["dpad"]);
    EXPECT_EQ("`Button L1` & `Button A`", m["stick-r:up"]);   // advanced: shown as written
}

TEST(ButtonMapDolphin, AnotherPadsBindsAndNoBinds) {
    const PadModel pad = cube();
    const MapResult other = build(env("dolphin/otherpad"), game("dolphin", "gc"), pad, cat());
    EXPECT_EQ("Xbox Wireless Controller", rows(other, pad)["btn-a"]);
    EXPECT_EQ("Bound to Xbox Wireless Controller", other.notes.at(0));
    const MapResult empty = build(env("dolphin/empty"), game("dolphin", "gc"), pad, cat());
    EXPECT_EQ(Source::kNotMapped, empty.source);
    EXPECT_EQ("Dolphin > Settings > GameCube Input", empty.notMappedWhere);
    nanotest::TempDir t("bmapdolphin");
    ReaderEnv e;
    e.root = realDir(t);
    EXPECT_EQ(Source::kNotMapped, readDolphin(e, game("dolphin", "wii")).source);
    EXPECT_EQ("Dolphin > Settings > Wii Input", readDolphin(e, game("dolphin", "wii")).notMappedWhere);
}

TEST(ButtonMapDolphin, GameProfileFromTheDiscHeader) {
    nanotest::TempDir t("bmapdolphingame");
    const std::string r = realDir(t);
    const std::string cfg = r + "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config";
    writeFile(cfg + "/GCPadNew.ini", "[GCPad1]\nButtons/A = `Button A`\n");
    writeFile(cfg + "/Profiles/GCPad/Mine.ini", "[Profile]\nButtons/A = `Button Y`\n");
    writeFile(r + "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/GameSettings/GALE01.ini",
              "[Controls]\nPadProfile1 = Mine\n");
    writeFile(r + "/data/media/0/ROMs/gc/Melee.iso", "GALE01" + std::string(0x60, '\0'));
    ReaderEnv e;
    e.root = r;
    const ReadResult rr = readDolphin(e, game("dolphin", "gc", "", "/storage/emulated/0/ROMs/gc/Melee.iso"));
    EXPECT_EQ(Input::key(100), bind(rr, "btn-a")->in.at(0));
    EXPECT_EQ("Game profile: Mine", rr.notes.at(0));
}

// An app's file can hold any amount of text: what reaches the panel is clipped, on a character.
TEST(ButtonMapDolphin, LongTextIsClipped) {
    nanotest::TempDir t("bmapdolphinlong");
    const std::string r = realDir(t);
    std::string expr, name;
    for (int i = 0; i < 20000; i++) expr += "`Button A` & ";
    for (int i = 0; i < 20000; i++) name += "\xC3\xA9";
    writeFile(r + "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini",
              "[GCPad1]\nDevice = Android/0/" + name + "\nButtons/A = `Button A`\nButtons/B = " + expr + "`Button B`\n");
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    MapResult m = build(e, game("dolphin", "gc"), cube(), cat());
    ASSERT_FALSE(m.notes.empty());
    EXPECT_LE(m.notes[0].size(), 200u);
    EXPECT_EQ(0, m.notes[0].compare(0, 9, "Bound to "));
    const std::string tail = m.notes[0].substr(9);
    EXPECT_EQ(std::count(tail.begin(), tail.end(), '\xC3'), std::count(tail.begin(), tail.end(), '\xA9'));
    for (const auto& row : m.rows) EXPECT_LE(rowKeys(row, cube()).size(), 200u) << row.consoleId;
    writeFile(r + "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini",
              "[GCPad1]\nButtons/B = " + expr + "`Button B`\n");
    m = build(e, game("dolphin", "gc"), cube(), cat());
    bool found = false;
    for (const auto& row : m.rows) {
        if (row.consoleId != "btn-b") continue;
        found = true;
        EXPECT_LE(row.offPad.size(), 200u);
        EXPECT_EQ(0, row.offPad.compare(0, 13, "`Button A` & "));
    }
    EXPECT_TRUE(found);
}

// Move Emulator Files to microSD leaves Dolphin's Config and GameSettings as links to
// <card>/emulator_config/dolphin: its binds are read there, not taken for "not mapped".
TEST(ButtonMapDolphin, ConfigMovedToTheCard) {
    nanotest::TempDir t("bmapdolphinmoved");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/dolphin/moved"), r);
    const std::string files = r + "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files";
    const std::string card = "/storage/1234-ABCD/emulator_config/dolphin";
    writeFile(files + "/StateSaves/.keep", "");
    ASSERT_EQ(0, symlink((card + "/Config").c_str(), (files + "/Config").c_str()));
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    const PadModel pad = cube();
    MapResult m = build(e, game("dolphin", "gc"), pad, cat());
    EXPECT_EQ(Source::kConfig, m.source);
    EXPECT_EQ("gamecube", m.drawing);
    auto rw = rows(m, pad);
    EXPECT_EQ("A", rw["btn-a"]);   // `Button B` is 97: the right button
    EXPECT_EQ("B", rw["btn-b"]);
    EXPECT_EQ("X", rw["btn-x"]);
    EXPECT_EQ("Y", rw["btn-y"]);
    EXPECT_EQ("R1", rw["btn-z"]);
    EXPECT_EQ("L2", rw["btn-l"]);
    EXPECT_EQ("Left stick", rw["stick-l"]);
    EXPECT_EQ("Right stick", rw["stick-r"]);
    EXPECT_EQ("D-pad", rw["dpad"]);
    m = build(e, game("dolphin", "wii"), pad, cat());
    EXPECT_EQ(Source::kConfig, m.source);
    EXPECT_EQ("Start", rows(m, pad)["btn-plus"]);

    // A game's profile, with GameSettings moved as well.
    writeFile(r + "/mnt/media_rw/1234-ABCD/emulator_config/dolphin/GameSettings/GALE01.ini", "[Controls]\nPadProfile1 = Mine\n");
    writeFile(r + "/mnt/media_rw/1234-ABCD/emulator_config/dolphin/Config/Profiles/GCPad/Mine.ini",
              "[Profile]\nButtons/A = `Button Y`\n");
    ASSERT_EQ(0, symlink((card + "/GameSettings").c_str(), (files + "/GameSettings").c_str()));
    writeFile(r + "/data/media/0/ROMs/gc/Melee.iso", "GALE01" + std::string(0x60, '\0'));
    const ReadResult rr = readDolphin(e, game("dolphin", "gc", "", "/storage/emulated/0/ROMs/gc/Melee.iso"));
    ASSERT_NE(nullptr, bind(rr, "btn-a"));
    ASSERT_FALSE(bind(rr, "btn-a")->in.empty());
    EXPECT_EQ(Input::key(100), bind(rr, "btn-a")->in[0]);
    EXPECT_EQ("Game profile: Mine", rr.notes.at(0));
}

// Only a link into a card's emulator_config is followed; any other leaves the file unread.
TEST(ButtonMapRead, MoveLinksLeadOnlyToTheCardsEmulatorFolders) {
    nanotest::TempDir t("bmapmovelinks");
    const std::string r = realDir(t);
    const std::string app = r + "/data/media/0/Android/data/a.pkg/files";
    writeFile(app + "/keep", "");
    writeFile(r + "/mnt/media_rw/1234-ABCD/emulator_config/a/Config/x.ini", "k = \"card\"\n");
    writeFile(r + "/mnt/media_rw/1234-ABCD/other/Config/x.ini", "k = \"other\"\n");
    writeFile(r + "/data/media/0/Elsewhere/x.ini", "k = \"internal\"\n");
    writeFile(r + "/data/secret/x.ini", "k = \"secret\"\n");
    ReaderEnv e;
    e.root = r;
    const std::string dev = "/storage/emulated/0/Android/data/a.pkg/files/Config/x.ini";
    std::string out;
    auto linkTo = [&](const std::string& target) {
        unlink((app + "/Config").c_str());
        return symlink(target.c_str(), (app + "/Config").c_str()) == 0;
    };
    ASSERT_TRUE(linkTo("/storage/1234-ABCD/emulator_config/a/Config/"));
    EXPECT_EQ("/storage/1234-ABCD/emulator_config/a/Config/x.ini", throughMoveLinks(e, dev));
    ASSERT_TRUE(readMovedAppFile(e, dev, &out));
    EXPECT_EQ("card", cfgValue(out, "k"));
    EXPECT_FALSE(readAppFile(e, dev, &out));   // the plain read still follows no link
    for (const char* bad : {"/storage/1234-ABCD/other/Config", "/storage/emulated/0/Elsewhere", "/data/secret",
                            "/storage/1234-ABCD/emulator_config/../other/Config", "../../../../secret",
                            "/storage/self/primary/emulator_config/a/Config", "/storage/odd_vol/emulator_config/a/Config",
                            "/storage/1234-ABCD/emulator_config"}) {
        SCOPED_TRACE(bad);
        ASSERT_TRUE(linkTo(bad));
        EXPECT_EQ("", throughMoveLinks(e, dev));
        EXPECT_FALSE(readMovedAppFile(e, dev, &out));
    }
    // GAMMAOS (Thimsy): the card's own mount, which Nano's links name when the emulators can write
    // there, is the same card folder; held to the same rule.
    ASSERT_TRUE(linkTo("/mnt/media_rw/1234-ABCD/emulator_config/a/Config"));
    EXPECT_EQ("/mnt/media_rw/1234-ABCD/emulator_config/a/Config/x.ini", throughMoveLinks(e, dev));
    ASSERT_TRUE(readMovedAppFile(e, dev, &out));
    EXPECT_EQ("card", cfgValue(out, "k"));
    for (const char* bad : {"/mnt/media_rw/1234-ABCD/other/Config", "/mnt/media_rw/1234-ABCD/emulator_config",
                            "/mnt/media_rw/1234-ABCD/emulator_config/../other/Config",
                            "/mnt/media_rw/odd_vol/emulator_config/a/Config", "/mnt/media_rw/emulated/emulator_config/a",
                            "/mnt/media_rw", "/mnt/media_rw/1234-ABCD", "/mnt/media_rw/1234-ABCD/emulator_config/a/../../../../data/secret",
                            "/mnt/media_rwx/1234-ABCD/emulator_config/a/Config"}) {
        SCOPED_TRACE(bad);
        ASSERT_TRUE(linkTo(bad));
        EXPECT_EQ("", throughMoveLinks(e, dev));
        EXPECT_FALSE(readMovedAppFile(e, dev, &out));
    }
    // A link on the card itself is held to the same rule.
    ASSERT_TRUE(linkTo("/storage/1234-ABCD/emulator_config/a/Config"));
    const std::string cardCfg = r + "/mnt/media_rw/1234-ABCD/emulator_config/a/Config";
    ASSERT_EQ(0, rename(cardCfg.c_str(), (cardCfg + ".real").c_str()));
    ASSERT_EQ(0, symlink((r + "/data/secret").c_str(), cardCfg.c_str()));
    EXPECT_FALSE(readMovedAppFile(e, dev, &out));
    // A link the leaf is never followed; a path with no link reads as before.
    unlink(cardCfg.c_str());
    ASSERT_EQ(0, rename((cardCfg + ".real").c_str(), cardCfg.c_str()));
    ASSERT_EQ(0, symlink((cardCfg + "/x.ini").c_str(), (cardCfg + "/leaf.ini").c_str()));
    EXPECT_FALSE(readMovedAppFile(e, "/storage/emulated/0/Android/data/a.pkg/files/Config/leaf.ini", &out));
    writeFile(app + "/plain.ini", "k = \"plain\"\n");
    ASSERT_TRUE(readMovedAppFile(e, "/storage/emulated/0/Android/data/a.pkg/files/plain.ini", &out));
    EXPECT_EQ("plain", cfgValue(out, "k"));

    // A card folder swapped for a link after the links were checked: the read follows none.
    ASSERT_TRUE(linkTo("/storage/1234-ABCD/emulator_config/a/Config"));
    const std::string moved = throughMoveLinks(e, dev);
    ASSERT_EQ("/storage/1234-ABCD/emulator_config/a/Config/x.ini", moved);
    ASSERT_EQ(0, rename(cardCfg.c_str(), (cardCfg + ".real").c_str()));
    ASSERT_EQ(0, symlink((r + "/data/secret").c_str(), cardCfg.c_str()));
    EXPECT_FALSE(readAppFile(e, moved, &out));
    unlink(cardCfg.c_str());
    ASSERT_EQ(0, rename((cardCfg + ".real").c_str(), cardCfg.c_str()));
    // A card that is not in: nothing to read.
    ASSERT_TRUE(linkTo("/storage/9999-0000/emulator_config/a/Config"));
    EXPECT_FALSE(readMovedAppFile(e, dev, &out));
    // Links from card folder to card folder, as far as the hop limit.
    const std::string cardTop = r + "/mnt/media_rw/1234-ABCD/emulator_config";
    for (int i = 1; i <= 4; i++)
        ASSERT_EQ(0, symlink(("/storage/1234-ABCD/emulator_config/hop" + std::to_string(i + 1)).c_str(),
                             (cardTop + "/hop" + std::to_string(i)).c_str()));
    ASSERT_EQ(0, symlink("/storage/1234-ABCD/emulator_config/a", (cardTop + "/hop5").c_str()));
    ASSERT_TRUE(linkTo("/storage/1234-ABCD/emulator_config/hop4/Config"));
    EXPECT_EQ("/storage/1234-ABCD/emulator_config/a/Config/x.ini", throughMoveLinks(e, dev));
    ASSERT_TRUE(linkTo("/storage/1234-ABCD/emulator_config/hop1/Config"));
    EXPECT_EQ("", throughMoveLinks(e, dev));
}

// ---- Azahar ----

TEST(ButtonMapAzahar, BindsAndNotMapped) {
    const PadModel pad = cube();
    const MapResult r = build(env("azahar/bound"), game("azahar", "n3ds"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["btn-a"]);
    EXPECT_EQ("B", m["btn-b"]);
    EXPECT_EQ("X", m["btn-x"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    EXPECT_EQ("L2", m["btn-zl"]);
    const MapResult none = build(env("azahar/unbound"), game("azahar", "n3ds"), pad, cat());
    EXPECT_EQ(Source::kNotMapped, none.source);
    EXPECT_EQ("Azahar > Settings > Controls > Auto-map", none.notMappedWhere);
}

// ---- Flycast ----

TEST(ButtonMapFlycast, PerDeviceFileAndDefaults) {
    const PadModel pad = cube();
    MapResult r = build(env("flycast/cube"), game("flycast", "dreamcast"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["btn-a"]);
    EXPECT_EQ("B", m["btn-b"]);
    EXPECT_EQ("L2", m["btn-l"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    EXPECT_EQ("D-pad", m["dpad"]);
    EXPECT_EQ("Select", hotkeys(r)["Flycast menu"]);
    // The gammapad virtual pad has its own file; another pad's file is not this one's.
    r = build(env("flycast/cube", gammapadDev()), game("flycast", "dreamcast"), cube(true), cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    r = build(env("flycast/xbox", gammapadDev()), game("flycast", "dreamcast"), cube(true), cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_EQ("B", rows(r, cube(true))["btn-a"]);   // 96 through gammapad: the bottom button
    r = build(env("flycast/xbox"), game("flycast", "dreamcast"), pad, cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    EXPECT_EQ("B", rows(r, pad)["btn-a"]);
    EXPECT_EQ("Select", hotkeys(r)["Flycast menu"]);
}

// ---- ARMSX2 ----

TEST(ButtonMapArmsx2, PartialPrefsFirstActionWinsAndPerGame) {
    const PadModel pad = cube();
    MapResult r = build(env("armsx2/partial"), game("armsx2", "ps2"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["btn-cross"]);
    EXPECT_EQ("B", m["btn-circle"]);
    EXPECT_EQ("\xE2\x80\x94", m["btn-square"]);   // 97 is Cross's already
    EXPECT_EQ("\xE2\x80\x94", m["btn-l3"]);       // 0: unbound
    EXPECT_EQ("X", m["btn-triangle"]);
    EXPECT_EQ("L2", m["btn-l2"]);
    EXPECT_EQ("D-pad / Left stick", m["dpad"]);   // the left stick in D-pad mode
    EXPECT_EQ("R3", hotkeys(r)["Save state"]);
    bool macros = false;
    for (const auto& n : r.notes) macros = macros || n == "Macros not shown";
    EXPECT_TRUE(macros);
    r = build(env("armsx2/partial"), game("armsx2", "ps2", "", "/storage/emulated/0/ROMs/ps2/Ico (USA).iso"), pad, cat());
    EXPECT_EQ("L1", rows(r, pad)["btn-triangle"]);
    nanotest::TempDir t("bmaparmsx2");
    ReaderEnv e;
    e.root = realDir(t);
    EXPECT_EQ(Source::kDefaults, readArmsx2(e, game("armsx2", "ps2")).source);
}

// ---- Vita3K ----

TEST(ButtonMapVita3k, ThroughSdl) {
    const PadModel pad = cube();
    auto m = rows(build(env("vita3k/swapped"), game("vita3k", "vita"), pad, cat()), pad);
    EXPECT_EQ("A", m["btn-cross"]);   // binds[0] = 1: SDL EAST, keycode 97
    EXPECT_EQ("B", m["btn-circle"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    nanotest::TempDir t("bmapvita");
    ReaderEnv e;
    e.root = realDir(t);
    const MapResult d = build(e, game("vita3k", "vita"), pad, cat());
    EXPECT_EQ(Source::kDefaults, d.source);
    EXPECT_EQ("B", rows(d, pad)["btn-cross"]);
}

// ---- WatermelonDS ----

TEST(ButtonMapWatermelonDs, Assignments) {
    const PadModel pad = cube();
    const MapResult r = build(env("watermelonds/custom"), game("watermelonds", "nds"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("B", m["btn-a"]);
    EXPECT_EQ("A", m["btn-b"]);
    EXPECT_EQ("\xE2\x80\x94", m["btn-x"]);              // 96 is A's: the first input in list order takes it
    EXPECT_EQ("D-pad Up", m["dpad-up"]);                // the other controller's axis is not this pad's
    EXPECT_EQ("Select + L1", m["btn-l"]);               // a chord
    EXPECT_EQ("\xE2\x80\x94", m["btn-start"]);          // missing from the file: unbound
    EXPECT_EQ("R1", hotkeys(r)["Save state"]);
}

TEST(ButtonMapWatermelonDs, UnknownInputOrBrokenFileMeansDefaults) {
    const PadModel pad = cube();
    for (const char* c : {"watermelonds/unknown", "watermelonds/broken"}) {
        const MapResult r = build(env(c), game("watermelonds", "nds"), pad, cat());
        EXPECT_EQ(Source::kDefaults, r.source) << c;
        auto m = rows(r, pad);
        EXPECT_EQ("A", m["btn-a"]) << c;   // DS A on the right button, as the app's defaults put it
        EXPECT_EQ("B", m["btn-b"]) << c;
        EXPECT_EQ("Anbernic", hotkeys(r)["Pause menu"]);
    }
}

// ---- drastic-nano and DraStic ----

TEST(ButtonMapDrastic, NanoSeedPropsAndOverride) {
    const PadModel pad = cube();
    std::map<std::string, std::string> props;
    ReaderEnv e = env("drastic-nano/override");
    e.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    MapResult r = build(e, game("drastic-nano", "nds"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["btn-a"]);   // 96 here is evdev 304: the right button, printed A
    EXPECT_EQ("B", m["btn-b"]);
    EXPECT_EQ("X", m["btn-x"]);
    EXPECT_EQ("Y", m["btn-y"]);
    EXPECT_EQ("D-pad / Left stick", m["dpad"]);   // the hat and the stick always drive it
    auto h = hotkeys(r);
    EXPECT_EQ("L2", h["Swap screens"]);
    EXPECT_EQ("R3", h["Touch cursor"]);
    // A code bound twice: the higher slot wins (Menu, 20, over A, 3).
    props["persist.gammaos.drastic_nano.key.20"] = "96";
    r = build(e, game("drastic-nano", "nds"), pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("\xE2\x80\x94", m["btn-a"]);   // and BTN_SOUTH, taken, gets no fallback
    EXPECT_EQ("A", hotkeys(r)["DraStic menu"]);
    props.clear();
    // The game's override swaps A and B and puts fast forward on evdev 312.
    r = build(e, game("drastic-nano", "nds", "", "/storage/emulated/0/ROMs/nds/Mario Kart DS.nds"), pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("B", m["btn-a"]);
    EXPECT_EQ("A", m["btn-b"]);
    EXPECT_EQ("L2", hotkeys(r)["Fast forward"]);
    EXPECT_EQ("Game override: Mario Kart DS.cfg", r.notes.at(0));
}

// drastic-nano plays the face buttons by position through ABXY Swap; the pad model names gammapad's
// buttons by print, so with the swap on DS A is the bottom button.
TEST(ButtonMapDrastic, NanoFollowsAbxySwap) {
    std::map<std::string, std::string> props = {{"init.svc.gammapad", "running"}};
    ReaderEnv e = env("drastic-nano/override", gammapadDev());
    e.prop = [&](const std::string& k) { auto it = props.find(k); return it == props.end() ? std::string() : it->second; };
    MapResult r = build(e, game("drastic-nano", "nds"), cube(true), cat());
    auto m = rows(r, cube(true));
    EXPECT_EQ("A", m["btn-a"]);
    EXPECT_EQ("B", m["btn-b"]);
    props["persist.gammaos.gamepad.abxy_swap"] = "1";
    r = build(e, game("drastic-nano", "nds"), cube(true, true), cat());
    m = rows(r, cube(true, true));
    EXPECT_EQ("B", m["btn-a"]);
    EXPECT_EQ("A", m["btn-b"]);
    EXPECT_EQ("Y", m["btn-x"]);
    EXPECT_EQ("X", m["btn-y"]);
}

TEST(ButtonMapDrastic, AppProfileZero) {
    const PadModel pad = cube();
    // Built here: Soong refuses a data file with '$' in its name.
    nanotest::TempDir prefs("bmapdrasticp");
    ReaderEnv pe;
    pe.root = realDir(prefs);
    pe.dev = cubeDev();
    writeFile(pe.root + "/data/data/com.dsemu.drastic/shared_prefs/_Dra$t1c_Pref$_.xml",
              "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
              "    <int name=\"_KeyMapConfigs_0_3\" value=\"97\" />\n"
              "    <int name=\"_KeyMapConfigs_0_2\" value=\"96\" />\n"
              "    <int name=\"_KeyMapConfigs_0_17\" value=\"105\" />\n"
              "    <int name=\"_KeyMapConfigs_1_3\" value=\"100\" />\n</map>\n");
    const MapResult r = build(pe, game("drastic", "nds"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["btn-a"]);   // DraStic's _KeyMapConfigs_0_3 = 97, an Android keycode
    EXPECT_EQ("B", m["btn-b"]);
    EXPECT_EQ("Mapping read from DraStic profile 1 (assumed)", r.notes.at(0));
    nanotest::TempDir t("bmapdrastic");
    ReaderEnv e;
    e.root = realDir(t);
    const MapResult d = build(e, game("drastic", "nds"), pad, cat());
    EXPECT_EQ(Source::kDefaults, d.source);
    EXPECT_EQ("B", rows(d, pad)["btn-a"]);   // DraStic's default puts DS A on BUTTON_A, the bottom
}

// ---- M64Plus FZ ----

TEST(ButtonMapM64, UserProfileAndBuiltIn) {
    const PadModel pad = cube();
    MapResult r = build(env("m64/user"), game("mupen64plus-fz", "n64"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("A / Y", m["btn-a"]);   // two codes for one command
    EXPECT_EQ("B", m["btn-b"]);
    EXPECT_EQ("L2", m["btn-z"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    EXPECT_EQ("Right stick Right", m["c-right"]);
    EXPECT_EQ("Anbernic", hotkeys(r)["M64Plus menu"]);
    r = build(env("m64/builtin"), game("mupen64plus-fz", "n64"), pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("B", m["btn-a"]);   // "Android Gamepad": A on 96, the bottom button
    EXPECT_EQ("Y", m["btn-b"]);   // B on 99
    EXPECT_EQ("Profile: Android Gamepad", r.notes.at(0));
    EXPECT_EQ("A / X", hotkeys(r)["M64Plus menu"]);   // 97 and 100 (and Escape, not on the pad)
}

TEST(ButtonMapM64, PerGameProfileByRomMd5) {
    nanotest::TempDir t("bmapm64");
    const std::string r = realDir(t);
    const std::string rom = "N64 ROM BYTES\n";
    writeFile(r + "/data/media/0/ROMs/n64/Game.z64", rom);
    const std::string hex = nanodigest::md5Hex(rom.data(), rom.size());
    const std::string prefs = r + "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/";
    writeFile(prefs + std::string(hex) + "_preferences.xml",
              "<map>\n    <string name=\"controllerProfile1Game\">Xbox</string>\n</map>\n");
    ReaderEnv e;
    e.root = r;
    const Context c = game("mupen64plus-fz", "n64", "", "/storage/emulated/0/ROMs/n64/Game.z64");
    ReadResult rr = readM64PlusFz(e, c);
    EXPECT_EQ("Game profile: Xbox", rr.notes.at(0));
    EXPECT_EQ(Input::key(96), bind(rr, "btn-a")->in.at(0));
    writeFile(prefs + std::string(hex) + "_preferences.xml", "<map>\n    <string name=\"controllerProfile1Game\"></string>\n</map>\n");
    rr = readM64PlusFz(e, c);
    EXPECT_EQ(Source::kNotMapped, rr.source);
}

// ---- SeedlessDS ----

TEST(ButtonMapSeedless, ProfilesAndOldVersion) {
    const PadModel pad = cube();
    MapResult r = build(env("seedless/p2"), game("seedlessds", "nds"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["btn-a"]);                    // profile 2's p2_k_4 = 97
    EXPECT_EQ("B", m["btn-b"]);
    EXPECT_EQ("\xE2\x80\x94", m["btn-x"]);          // 96 is B's: the first in list order wins
    EXPECT_EQ("\xE2\x80\x94", m["btn-l"]);          // cleared, and _AnalogTriggers is off
    EXPECT_EQ("D-pad / Left stick", m["dpad"]);
    EXPECT_EQ("Key map profile 3", r.notes.at(0));
    r = build(env("seedless/oldver"), game("seedlessds", "nds"), pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("B", m["btn-a"]);                    // _KeyMapVer 1: the app erases k_ keys
    EXPECT_EQ("L1 / L2", m["btn-l"]);              // the trigger presses L too
}

// ---- hakuX ----

TEST(ButtonMapHakuX, UnitThenModelThenDefaults) {
    const PadModel pad = cube();
    MapResult r = build(env("hakux/profiles"), game("hakux", "xbox"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["btn-a"]);   // the unit's profile: k97
    EXPECT_EQ("Left stick Up", m["stick-l:up"]);   // a whole axis: both halves
    EXPECT_EQ("Left stick Down", m["stick-l:down"]);
    EXPECT_EQ("R2", m["btn-rt"]);
    EXPECT_EQ("Profile for this controller", r.notes.at(0));
    r = build(env("hakux/profiles", gammapadDev()), game("hakux", "xbox"), cube(true), cat());
    EXPECT_EQ("Profile for this model", r.notes.at(0));
    EXPECT_EQ("B", rows(r, cube(true))["btn-a"]);   // k96 through gammapad: the bottom button
    DeviceId other;
    other.vendor = 0x1234;
    other.name = "Other";
    r = build(env("hakux/profiles", other), game("hakux", "xbox"), pad, cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    m = rows(r, pad);
    EXPECT_EQ("B", m["btn-a"]);
    EXPECT_EQ("Right stick", m["stick-r"]);
}

// ---- ScummVM ----

TEST(ButtonMapScummvm, EngineDefaultsAndOverrides) {
    const PadModel pad = cube();
    MapResult r = build(env("scummvm/keymap"), game("scummvm", "scummvm"), pad, cat());
    EXPECT_EQ("", r.drawing);   // a pointer-and-click table
    auto m = rows(r, pad);
    EXPECT_EQ("A", m["Left click"]);       // JOY_B = 97: the right button
    EXPECT_EQ("B", m["Right click"]);      // JOY_A plus the keyboard's F2
    EXPECT_EQ("\xE2\x80\x94", m["Skip line"]);  // set empty: unbound
    EXPECT_EQ("X", m["Skip"]);
    EXPECT_EQ("Left stick", m["Move the pointer"]);
    nanotest::TempDir t("bmapscumm");
    ReaderEnv e;
    e.root = realDir(t);
    r = build(e, game("scummvm", "scummvm"), pad, cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    EXPECT_EQ("B", rows(r, pad)["Left click"]);
}

TEST(ButtonMapReaders, UnknownEmulator) {
    const MapResult r = build(env("retroarch/shipped"), game("whatever", "snes"), cube(), cat());
    EXPECT_EQ(Source::kUnknown, r.source);
    EXPECT_TRUE(r.rows.empty());
}

// Every reader on an empty root, and on a root of junk files: no crash, and a result.
TEST(ButtonMapReaders, EmptyAndJunkRoots) {
    nanotest::TempDir t("bmapjunk");
    const std::string r = realDir(t);
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    const char* const kEmus[] = {"retroarch", "ppsspp", "dolphin", "azahar", "flycast", "armsx2", "vita3k", "watermelonds",
                                 "drastic-nano", "drastic", "mupen64plus-fz", "scummvm", "seedlessds", "hakux"};
    for (const char* emu : kEmus) {
        const MapResult m = build(e, game(emu, defaultSystemFor(emu).empty() ? "snes" : defaultSystemFor(emu), "snes9x"), cube(), cat());
        EXPECT_NE(Source::kUnknown, m.source) << emu;
    }
    const std::string junk = std::string("\x00\xff[<map>\"\"{{{{[[[", 16) + std::string(5000, '<');
    for (const char* f : {"/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg", "/data/media/0/PSP/SYSTEM/controls.ini",
                          "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini",
                          "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml",
                          "/data/data/com.armsx2/shared_prefs/ARMSX2.xml", "/data/data/me.magnum.melondualds/files/controller_config.json",
                          "/data/data/com.dsemu.drastic/shared_prefs/_Dra$t1c_Pref$_.xml",
                          "/data/data/org.mupen64plusae.v3.fzurita/files/Profiles/controller.cfg",
                          "/data/data/org.scummvm.scummvm/files/scummvm.ini", "/data/data/com.seedlessds.app/shared_prefs/keymap.xml",
                          "/data/data/com.rfandango.haku_x/files/controllers.json",
                          "/data/media/0/Android/data/org.vita3k.emulator/files/config.yml"})
        writeFile(r + f, junk);
    for (const char* emu : kEmus)
        build(e, game(emu, defaultSystemFor(emu).empty() ? "snes" : defaultSystemFor(emu), "snes9x"), cube(), cat());
}

// Every note, hotkey and action row a reader writes on the fixtures is a string the panel translates
// (bmap::uiStrings, which the i18n check holds every language to).
TEST(ButtonMapRead, EveryReaderTextIsTranslatable) {
    auto marker = [](const char* s) -> const char* {
        static std::map<std::string, std::string> seen;
        std::string& v = seen[s];
        if (v.empty()) v = std::string("<") + s + ">";
        return v.c_str();
    };
    const std::vector<std::pair<std::string, std::vector<std::string>>> emus = {
        {"retroarch", {"retroarch"}}, {"ppsspp", {"ppsspp"}}, {"dolphin", {"dolphin"}}, {"azahar", {"azahar"}},
        {"flycast", {"flycast"}}, {"armsx2", {"armsx2"}}, {"vita3k", {"vita3k"}}, {"watermelonds", {"watermelonds"}},
        {"drastic-nano", {"drastic-nano", "drastic"}}, {"m64", {"mupen64plus-fz"}}, {"scummvm", {"scummvm"}},
        {"seedless", {"seedlessds"}}, {"hakux", {"hakux"}}};
    const std::vector<std::pair<std::string, std::string>> raCores = {
        {"snes9x", "snes"}, {"mgba", "gba"}, {"mesen", "nes"}, {"genesis_plus_gx", "genesis"},
        {"mednafen_psx_hw", "psx"}, {"fbneo", "arcade"}};
    int checked = 0;
    auto check = [&](const std::string& what, const std::string& text) {
        if (text.empty()) return;
        checked++;
        EXPECT_NE(text, translate(text, marker)) << what << ": \"" << text << "\" is not in bmap::uiStrings()";
    };
    for (const auto& e : emus) {
        DIR* d = opendir(nanotest::fixture("buttonmap/" + e.first).c_str());
        ASSERT_NE(nullptr, d) << e.first;
        std::vector<std::string> cases;
        while (dirent* de = readdir(d))
            if (de->d_name[0] != '.') cases.push_back(de->d_name);
        closedir(d);
        for (const auto& c : cases) {
            for (const auto& emu : e.second) {
                std::vector<Context> ctxs;
                if (emu == "retroarch") {
                    for (const auto& rc : raCores) ctxs.push_back(game(emu, rc.second, rc.first, "/sdcard/ROMs/x/game.bin"));
                } else {
                    ctxs.push_back(game(emu, defaultSystemFor(emu)));
                }
                for (const auto& ctx : ctxs) {
                    const ReadResult rr = readEmulator(env(e.first + "/" + c), ctx, cat());
                    const std::string where = e.first + "/" + c + " " + emu + " " + ctx.core;
                    for (const auto& n : rr.notes) check(where + " note", n);
                    for (const auto& h : rr.hotkeys) check(where + " hotkey", h.action);
                    // A console's printed name ("Z", the PS2's "Analog") and a binding's own words (a
                    // Dolphin expression, another pad's name) are shown as they are.
                    for (const auto& b : rr.binds) {
                        if (b.id.empty() && emu != "retroarch" && b.name.size() > 2 && b.name != "Analog")
                            check(where + " row", b.name);
                        for (const auto& in : b.in)
                            if (in.kind == Input::kOther && (in.text.rfind("Keyboard ", 0) == 0 || in.text == "Another controller"))
                                check(where + " bound to", in.text);
                    }
                }
            }
        }
    }
    EXPECT_GT(checked, 40);
}

// ---- arcade (arcade_controls_plan.md phases 0 and 1) ----

namespace {

// RetroArch's shipped configs plus `files` (raw device paths under the root), with the arcade
// tables of test/fixtures/buttonmap/arcade.
ReaderEnv arcadeEnv(const nanotest::TempDir& t, const std::map<std::string, std::string>& files) {
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/retroarch/shipped"), r);
    for (const auto& kv : files) writeFile(r + kv.first, kv.second);
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    e.arcadeDir = nanotest::fixture("buttonmap/arcade");
    return e;
}

const std::string kArcCfg = "/data/media/0/RetroArch/config";

bool hasNote(const MapResult& r, const std::string& n) {
    return std::find(r.notes.begin(), r.notes.end(), n) != r.notes.end();
}

}  // namespace

// Phase 0: FinalBurn Neo's Classic device puts the Neo Geo macros on the shoulders
// (retro_input.cpp:2029-2038 at 85c8923): AB R1, CD L1, ABC R2, BCD L2.
TEST(ButtonMapArcade, FbneoNeoGeoShoulderMacros) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const MapResult r = build(arcadeEnv(t, {}), game("retroarch", "neogeo", "fbneo", "/storage/emulated/0/ROMs/neogeo/kof98.zip"),
                              pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("neogeo", r.drawing);
    EXPECT_EQ("R1", m["AB"]);
    EXPECT_EQ("L1", m["CD"]);
    EXPECT_EQ("R2", m["ABC"]);
    EXPECT_EQ("L2", m["BCD"]);
    EXPECT_EQ("B", m["btn-a"]);
    EXPECT_EQ("A", m["btn-b"]);
}

// Phase 0: the badge shows only notes[0], so the per-game note comes first even with a game override
// and a game remap (they used to hide it). From phase 2 the note is FinalBurn Neo's own; from phase 5
// a remap file in effect comes before it (the player's here).
TEST(ButtonMapArcade, PerGameNoteFirstWithOverrideAndRemap) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/FinalBurn Neo/kof98.cfg", "video_smooth = \"false\"\n"},
                                      {kArcCfg + "/remaps/FinalBurn Neo/kof98.rmp", "input_libretro_device_p1 = \"5\"\n"}});
    const MapResult r = build(e, game("retroarch", "neogeo", "fbneo", "/storage/emulated/0/ROMs/neogeo/kof98.zip"), pad, cat());
    ASSERT_GE(r.notes.size(), 4u);
    EXPECT_EQ("From your remap file", r.notes[0]);
    EXPECT_EQ("FinalBurn Neo's layout for this game", r.notes[1]);
    EXPECT_TRUE(hasNote(r, "Game override: kof98.cfg"));
    EXPECT_TRUE(hasNote(r, "Game remap: kof98.rmp"));
}

// Phase 1, D1: Street Fighter II under libretro MAME with its button profiles on (MAME.opt) and off.
TEST(ButtonMapArcade, MameSf2ProfilesOnAndOff) {
    const PadModel pad = cube();
    const Context sf2 = game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r = build(arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt",
                                                 "mame_alternate_renderer = \"disabled\"\nmame_buttons_profiles = \"enabled\"\n"}}),
                                  sf2, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("arcade6", r.drawing);
        EXPECT_EQ("Y", m["btn-1"]);    // the punches on Y X L1
        EXPECT_EQ("X", m["btn-2"]);
        EXPECT_EQ("L1", m["btn-3"]);
        EXPECT_EQ("B", m["btn-4"]);    // the kicks on B A R1
        EXPECT_EQ("A", m["btn-5"]);
        EXPECT_EQ("R1", m["btn-6"]);
        EXPECT_EQ(0u, m.count("Button 7"));   // six buttons: no L3 row
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ("MAME button profile", r.notes[0]);
    }
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r = build(arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"disabled\"\n"}}), sf2, pad,
                                  cat());
        auto m = rows(r, pad);
        EXPECT_EQ("B", m["btn-1"]);
        EXPECT_EQ("A", m["btn-2"]);
        EXPECT_EQ("Y", m["btn-3"]);
        EXPECT_EQ("X", m["btn-4"]);
        EXPECT_EQ("L1", m["btn-5"]);
        EXPECT_EQ("R1", m["btn-6"]);
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ("Button profiles off (core option)", r.notes[0]);
    }
    {
        // No MAME.opt at all: the core's default, off.
        nanotest::TempDir t("bmaparc");
        const MapResult r = build(arcadeEnv(t, {}), sf2, pad, cat());
        EXPECT_EQ("B", rows(r, pad)["btn-1"]);
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ("Button profiles off (core option)", r.notes[0]);
    }
}

// A per-game sf2.opt replaces MAME.opt (RetroArch reads one .opt): its "disabled" wins. A clone
// takes its parent's line.
TEST(ButtonMapArcade, PerGameOptBeatsMameOpt) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"},
                                      {kArcCfg + "/MAME/sf2.opt", "mame_buttons_profiles = \"disabled\"\n"}});
    MapResult r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2.zip"), pad, cat());
    EXPECT_EQ("B", rows(r, pad)["btn-1"]);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("Button profiles off (core option)", r.notes[0]);
    r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2ua.zip"), pad, cat());
    EXPECT_EQ("Y", rows(r, pad)["btn-1"]);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("MAME button profile", r.notes[0]);
}

// King of Fighters '98 under libretro MAME: the Neo Geo panel with the NEOGEO mini layout (D2).
TEST(ButtonMapArcade, MameKof98NeoGeoPanel) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const MapResult r = build(arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"}}),
                              game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/kof98.zip"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("neogeo", r.drawing);
    EXPECT_EQ("Y", m["btn-a"]);
    EXPECT_EQ("B", m["btn-b"]);
    EXPECT_EQ("X", m["btn-c"]);
    EXPECT_EQ("A", m["btn-d"]);
    EXPECT_EQ("Select", m["btn-select"]);
    EXPECT_EQ(0u, m.count("btn-5"));
}

// A game the table lacks keeps the generic row, the badge saying so first; no ROM path means no
// arcade layer; without the tables (drastic-nano) nothing changes.
TEST(ButtonMapArcade, UnknownGameAndNoRomKeepTheGenericRow) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"}});
    MapResult r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/myhomebrew.zip"), pad, cat());
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("Generic (game not in Thimsy's list)", r.notes[0]);
    auto m = rows(r, pad);
    EXPECT_EQ("B", m["btn-1"]);
    EXPECT_EQ("L3", m["Button 7"]);
    r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/My Game (v2).zip"), pad, cat());
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("Generic (game not in Thimsy's list)", r.notes[0]);
    r = build(e, game("retroarch", "arcade", "mamearcade"), pad, cat());
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("Per-game layout", r.notes[0]);
    EXPECT_FALSE(hasNote(r, "Generic (game not in Thimsy's list)"));
    ReaderEnv none = e;
    none.arcadeDir.clear();
    r = build(none, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2.zip"), pad, cat());
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("Per-game layout", r.notes[0]);
    EXPECT_EQ("B", rows(r, pad)["btn-1"]);
}

// MAME 2003-Plus follows its device type: RetroPad (1) numbers B A Y X L R, 6-Button (769) is
// Y X L / B A R. A spinner game's class words come after the badge.
TEST(ButtonMapArcade, Mame2003DeviceTypeAndClassWords) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"}});
    MapResult r = build(e, game("retroarch", "arcade", "mame2003_plus", "/storage/emulated/0/ROMs/arcade/sf2.zip"), pad, cat());
    EXPECT_EQ("B", rows(r, pad)["btn-1"]);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("Per-game layout", r.notes[0]);
    nanotest::TempDir t2("bmaparc");
    const ReaderEnv six = arcadeEnv(t2, {{kArcCfg + "/remaps/MAME 2003-Plus/sf2.rmp", "input_libretro_device_p1 = \"769\"\n"}});
    r = build(six, game("retroarch", "arcade", "mame2003_plus", "/storage/emulated/0/ROMs/arcade/sf2.zip"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("Y", m["btn-1"]);
    EXPECT_EQ("L1", m["btn-3"]);
    EXPECT_EQ("B", m["btn-4"]);
    EXPECT_EQ("R1", m["btn-6"]);
    ASSERT_GE(r.notes.size(), 2u);
    EXPECT_EQ("From your remap file", r.notes[0]);
    EXPECT_EQ("Per-game layout", r.notes[1]);
    r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/arkanoid.zip"), pad, cat());
    ASSERT_GE(r.notes.size(), 2u);
    EXPECT_EQ("MAME button profile", r.notes[0]);
    EXPECT_EQ("Spinner", r.notes[1]);
}

// ---- arcade phases 2 and 3: FinalBurn Neo's table, the games' own names ----

namespace {

// The row on anchor `id`, or the text row named `id`; nullptr when there is none.
const Row* rowFor(const MapResult& r, const std::string& id) {
    for (const auto& row : r.rows)
        if (row.consoleId == id || (row.consoleId.empty() && row.consoleName == id)) return &row;
    return nullptr;
}

std::string nameOf(const MapResult& r, const std::string& id) {
    const Row* row = rowFor(r, id);
    return row ? row->consoleName : std::string("(no row)");
}

const std::string kFbRemaps = kArcCfg + "/remaps/FinalBurn Neo/";

}  // namespace

// FinalBurn Neo's device type, from the effective .rmp: none (RetroArch's RetroPad, 1) and 5 are
// Classic, 517 Modern, 261 the 6-Button Panel. Street Fighter II's names are the game's own.
TEST(ButtonMapArcade, FbneoSf2DeviceTypes) {
    const PadModel pad = cube();
    const Context sf2 = game("retroarch", "arcade", "fbneo", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    for (const char* rmp : {"", "input_libretro_device_p1 = \"5\"\n"}) {
        nanotest::TempDir t("bmaparc");
        std::map<std::string, std::string> files;
        if (*rmp) files[kFbRemaps + "sf2.rmp"] = rmp;
        const MapResult r = build(arcadeEnv(t, files), sf2, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("arcade6", r.drawing);
        EXPECT_EQ("Y", m["btn-1"]) << rmp;
        EXPECT_EQ("X", m["btn-2"]);
        EXPECT_EQ("L1", m["btn-3"]);
        EXPECT_EQ("B", m["btn-4"]);
        EXPECT_EQ("A", m["btn-5"]);
        EXPECT_EQ("R1", m["btn-6"]);
        EXPECT_EQ("L2", m["3x Punch"]);
        EXPECT_EQ("R2", m["3x Kick"]);
        EXPECT_EQ("Weak Punch", nameOf(r, "btn-1"));
        EXPECT_EQ("Strong Kick", nameOf(r, "btn-6"));
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ(*rmp ? "From your remap file" : "FinalBurn Neo's layout for this game", r.notes[0]);
        EXPECT_TRUE(hasNote(r, "FinalBurn Neo's layout for this game"));
    }
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r =
            build(arcadeEnv(t, {{kFbRemaps + "sf2.rmp", "input_libretro_device_p1 = \"517\"\n"}}), sf2, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("R1", m["btn-3"]);   // Modern: HP R1, HK R2
        EXPECT_EQ("R2", m["btn-6"]);
        EXPECT_EQ("L1", m["3x Punch"]);
        EXPECT_EQ("L2", m["3x Kick"]);
        ASSERT_GE(r.notes.size(), 2u);
        EXPECT_EQ("From your remap file", r.notes[0]);
        EXPECT_EQ("FinalBurn Neo's layout for this game", r.notes[1]);
        EXPECT_TRUE(hasNote(r, "Game remap: sf2.rmp"));
    }
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r =
            build(arcadeEnv(t, {{kFbRemaps + "sf2.rmp", "input_libretro_device_p1 = \"261\"\n"}}), sf2, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("Y", m["btn-1"]);   // 6-Button Panel: the SF games as Classic
        EXPECT_EQ("L1", m["btn-3"]);
        EXPECT_EQ("R1", m["btn-6"]);
    }
}

// Metal Slug 5's JAMMA PCB set under FinalBurn Neo: a Neo Geo panel (A-D, no macros: HW_NEOGEO
// leaves the PCB sets out), Classic by default, and the NEOGEO mini pad through the button keys
// NanoArcadeRemap writes for it (Modern is the same as Classic there).
TEST(ButtonMapArcade, FbneoNeoGeoPcbSet) {
    const PadModel pad = cube();
    const Context ms5 = game("retroarch", "neogeo", "fbneo", "/storage/emulated/0/ROMs/neogeo/ms5pcb.zip");
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r = build(arcadeEnv(t, {}), ms5, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("neogeo", r.drawing);
        EXPECT_EQ("B", m["btn-a"]);
        EXPECT_EQ("A", m["btn-b"]);
        EXPECT_EQ("Y", m["btn-c"]);
        EXPECT_EQ("X", m["btn-d"]);
        EXPECT_EQ(0u, m.count("AB"));
    }
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r = build(arcadeEnv(t, {{kFbRemaps + "ms5pcb.rmp",
                                                 "input_player1_btn_b = \"8\"\ninput_player1_btn_y = \"0\"\n"
                                                 "input_player1_btn_a = \"9\"\ninput_player1_btn_x = \"1\"\n"}}),
                                  ms5, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("neogeo", r.drawing);
        EXPECT_EQ("Y", m["btn-a"]);
        EXPECT_EQ("B", m["btn-b"]);
        EXPECT_EQ("X", m["btn-c"]);
        EXPECT_EQ("A", m["btn-d"]);
    }
}

// King of Fighters '98 under FinalBurn Neo: the table replaces retropad.json's neogeo variant for a
// game it has. Classic A-D on S, E, W, N with AB R1, CD L1, ABC R2, BCD L2; the Neo Geo's Select on
// L3 and RetroArch's Select the coin; Modern is the NEOGEO mini pad; the 6-Button Panel W, N, L1, S
// with AB on E.
TEST(ButtonMapArcade, FbneoKof98DeviceTypes) {
    const PadModel pad = cube();
    const Context kof = game("retroarch", "neogeo", "fbneo", "/storage/emulated/0/ROMs/neogeo/kof98.zip");
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r = build(arcadeEnv(t, {}), kof, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("neogeo", r.drawing);
        EXPECT_EQ("B", m["btn-a"]);
        EXPECT_EQ("A", m["btn-b"]);
        EXPECT_EQ("Y", m["btn-c"]);
        EXPECT_EQ("X", m["btn-d"]);
        EXPECT_EQ("R1", m["AB"]);
        EXPECT_EQ("L1", m["CD"]);
        EXPECT_EQ("R2", m["ABC"]);
        EXPECT_EQ("L2", m["BCD"]);
        EXPECT_EQ("L3", m["btn-select"]);
        EXPECT_EQ("Select", m["Coin"]);
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ("FinalBurn Neo's layout for this game", r.notes[0]);
    }
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r =
            build(arcadeEnv(t, {{kFbRemaps + "kof98.rmp", "input_libretro_device_p1 = \"517\"\n"}}), kof, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("Y", m["btn-a"]);
        EXPECT_EQ("B", m["btn-b"]);
        EXPECT_EQ("X", m["btn-c"]);
        EXPECT_EQ("A", m["btn-d"]);
        EXPECT_EQ("R2", m["AB"]);
        EXPECT_EQ("R1", m["CD"]);
    }
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r =
            build(arcadeEnv(t, {{kFbRemaps + "kof98.rmp", "input_libretro_device_p1 = \"261\"\n"}}), kof, pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("Y", m["btn-a"]);
        EXPECT_EQ("X", m["btn-b"]);
        EXPECT_EQ("L1", m["btn-c"]);
        EXPECT_EQ("B", m["btn-d"]);
        EXPECT_EQ("A", m["AB"]);
    }
    {
        // A Neo Geo game the table lacks keeps retropad.json's variant.
        nanotest::TempDir t("bmaparc");
        const MapResult r = build(arcadeEnv(t, {}), game("retroarch", "neogeo", "fbneo", "/storage/emulated/0/ROMs/neogeo/kof99.zip"),
                                  pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("R1", m["AB"]);
        EXPECT_EQ("B", m["btn-a"]);
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ("Generic (game not in Thimsy's list)", r.notes[0]);
    }
}

// OutRun and Robotron under FinalBurn Neo: the driving panel (phase 4) with the accelerator, brake and
// gear on the triggers and R1, the wheel on the left stick and the d-pad's left and right; the twin
// stick panel with the right stick.
TEST(ButtonMapArcade, FbneoDrivingAndTwinStick) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {});
    MapResult r = build(e, game("retroarch", "arcade", "fbneo", "/storage/emulated/0/ROMs/arcade/outrun.zip"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("driving", r.drawing);
    EXPECT_EQ("R2", m["pedal-gas"]);
    EXPECT_EQ("Accelerator", nameOf(r, "pedal-gas"));
    EXPECT_EQ("L2", m["pedal-brake"]);
    EXPECT_EQ("Brake", nameOf(r, "pedal-brake"));
    EXPECT_EQ("R1", m["btn-gear"]);
    EXPECT_EQ("Gear Shift", nameOf(r, "btn-gear"));
    ASSERT_NE(nullptr, rowFor(r, "wheel"));
    EXPECT_FALSE(rowFor(r, "wheel")->unbound());
    EXPECT_EQ(nullptr, rowFor(r, "Steering"));
    EXPECT_EQ(nullptr, rowFor(r, "dpad-up"));   // the wheel turns; up and down do nothing
    ASSERT_GE(r.notes.size(), 2u);
    EXPECT_EQ("Steering wheel", r.notes[1]);
    r = build(e, game("retroarch", "arcade", "fbneo", "/storage/emulated/0/ROMs/arcade/robotron.zip"), pad, cat());
    EXPECT_EQ("twinstick", r.drawing);
    ASSERT_NE(nullptr, rowFor(r, "stick-r"));
    EXPECT_FALSE(rowFor(r, "stick-r")->unbound());
    EXPECT_EQ(nullptr, rowFor(r, "Fire Left / Right"));
    EXPECT_EQ(nullptr, rowFor(r, "btn-1"));   // no buttons
    EXPECT_NE(r.headerNotes.end(), std::find(r.headerNotes.begin(), r.headerNotes.end(), "Aim: right stick"));
}

// MAME's names (phase 3) on the drawing's buttons; OutRun's gear on button 3 and its pedals.
TEST(ButtonMapArcade, MameNamesAndPedals) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"}});
    MapResult r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2.zip"), pad, cat());
    // MAME's Jab / Strong / Fierce names, as the tables' CANON names them (one name per button in
    // MAME and FinalBurn Neo: MAME's "Strong Punch" is the medium punch).
    EXPECT_EQ("Weak Punch", nameOf(r, "btn-1"));
    EXPECT_EQ("Medium Punch", nameOf(r, "btn-2"));
    EXPECT_EQ("Strong Kick", nameOf(r, "btn-6"));
    EXPECT_EQ("Y", rows(r, pad)["btn-1"]);
    r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/outrun.zip"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("driving", r.drawing);
    EXPECT_EQ("Y", m["btn-gear"]);   // button 3, by its name
    EXPECT_EQ("Gear Shift", nameOf(r, "btn-gear"));
    EXPECT_EQ("R2", m["pedal-gas"]);   // MAME's pedals (extras)
    EXPECT_EQ("Accelerate", nameOf(r, "pedal-gas"));
    EXPECT_EQ("L2", m["pedal-brake"]);
    EXPECT_EQ(0u, m.count("btn-4"));
    // MAME 2003-Plus: MAME 0.289's names by set name (D5), with Capcom's Jab / Strong / Fierce, as the
    // core itself names them in RetroArch's Controls menu (merge.py's CANON groups skip this table).
    r = build(e, game("retroarch", "arcade", "mame2003_plus", "/storage/emulated/0/ROMs/arcade/sf2.zip"), pad, cat());
    EXPECT_EQ("Jab Punch", nameOf(r, "btn-1"));
    // A game without names keeps the drawing's.
    r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/1942.zip"), pad, cat());
    const Row* b1 = rowFor(r, "btn-1");
    ASSERT_NE(nullptr, b1);
    EXPECT_FALSE(b1->consoleName.empty());
    EXPECT_NE("btn-1", b1->consoleName);
}

// "Made for an earlier version of this core": the installed core's size is not the table's
// #soSize. Nothing when it is, or when Nano can't see the file.
TEST(ButtonMapArcade, EarlierCoreNote) {
    const PadModel pad = cube();
    const Context sf2 = game("retroarch", "arcade", "fbneo", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    // /data/user/0/com.retroarch.aarch64/cores, as the readers' root lays out /data/user/0 (/data/data).
    const std::string so = "/data/data/com.retroarch.aarch64/cores/fbneo_libretro_android.so";
    {
        nanotest::TempDir t("bmaparc");
        const MapResult r = build(arcadeEnv(t, {}), sf2, pad, cat());
        EXPECT_FALSE(hasNote(r, "Made for an earlier version of this core"));
    }
    for (const off_t size : {(off_t)76151456, (off_t)76151457}) {
        nanotest::TempDir t("bmaparc");
        const ReaderEnv e = arcadeEnv(t, {{so, ""}});
        ASSERT_EQ(0, truncate((e.root + so).c_str(), size));   // sparse: no real bytes written
        const MapResult r = build(e, sf2, pad, cat());
        EXPECT_EQ(size != 76151456, hasNote(r, "Made for an earlier version of this core")) << size;
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ("FinalBurn Neo's layout for this game", r.notes[0]);
    }
    // Thimsy's MAME names wrapper (a small file under the core's name): the note looks at the core it
    // loads, cores/thimsy-real/, by the same name.
    const Context sf2m = game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    const std::string cores = "/data/data/com.retroarch.aarch64/cores/";
    for (const off_t size : {(off_t)256938184, (off_t)256938185}) {
        nanotest::TempDir t("bmaparc");
        const ReaderEnv e = arcadeEnv(t, {{cores + "mamearcade_libretro_android.so", std::string(4096, 'w')},
                                          {cores + "thimsy-real/mamearcade_libretro_android.so", ""}});
        ASSERT_EQ(0, truncate((e.root + cores + "thimsy-real/mamearcade_libretro_android.so").c_str(), size));
        const MapResult r = build(e, sf2m, pad, cat());
        EXPECT_EQ(size != 256938184, hasNote(r, "Made for an earlier version of this core")) << size;
    }
}

// Every arcade term the build repo's merge.py counted (ps3xmb/buttonmap/arcade_terms.txt) is in
// uiStrings(), so the panel translates it.
TEST(ButtonMapArcade, ArcadeTermsAreTranslatable) {
    std::ifstream in(nanoDir() + "/ps3xmb/buttonmap/arcade_terms.txt");
    ASSERT_TRUE(in.good());
    std::set<std::string> ui;
    for (const char* s : uiStrings()) ui.insert(s);
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        EXPECT_TRUE(ui.count(line)) << line;
        n++;
    }
    EXPECT_GE(n, 40);
}

// ---- arcade phase 4: the class drawings, the header's notes, the coin hint, the service row ----

namespace {

bool hasHeader(const MapResult& r, const std::string& n) {
    return std::find(r.headerNotes.begin(), r.headerNotes.end(), n) != r.headerNotes.end();
}

}  // namespace

TEST(ButtonMapArcade, ClassDrawingsAndHeaderNotes) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"}});
    auto mame = [&](const char* set) {
        return build(e, game("retroarch", "arcade", "mamearcade", std::string("/storage/emulated/0/ROMs/arcade/") + set + ".zip"),
                     pad, cat());
    };
    // Arkanoid: the spinner panel; the left stick and the d-pad's left and right turn it.
    MapResult r = mame("arkanoid");
    EXPECT_EQ("dial", r.drawing);
    ASSERT_NE(nullptr, rowFor(r, "dial"));
    EXPECT_FALSE(rowFor(r, "dial")->unbound());
    EXPECT_EQ(nullptr, rowFor(r, "dpad-up"));
    EXPECT_EQ("B", rows(r, pad)["btn-1"]);
    EXPECT_TRUE(hasHeader(r, "Spinner: left stick"));
    // Pac-Man: one button's panel (it has none) and its 4-way stick.
    r = mame("pacman");
    EXPECT_EQ("arcade1", r.drawing);
    EXPECT_TRUE(hasHeader(r, "4-way stick"));
    // Tekken 3: four buttons in two rows; Street Fighter II: six.
    EXPECT_EQ("arcade4", mame("tekken3").drawing);
    EXPECT_EQ("arcade6", mame("sf2").drawing);
    EXPECT_EQ("arcade2", mame("1942").drawing);
    // A mahjong game: the table only; the header, not the badge, says it needs a keyboard.
    r = mame("mjsister");
    EXPECT_EQ("", r.drawing);
    EXPECT_TRUE(hasHeader(r, "Needs a keyboard"));
    EXPECT_FALSE(hasNote(r, "Needs a keyboard"));
    // No drawing, so every row is words: no anchor id ever shows as a name.
    for (const auto& row : r.rows) {
        EXPECT_TRUE(row.consoleId.empty()) << row.consoleId;
        EXPECT_EQ(std::string::npos, row.consoleName.find("btn-")) << row.consoleName;
        EXPECT_EQ(std::string::npos, row.consoleName.find("dpad")) << row.consoleName;
        EXPECT_EQ(std::string::npos, row.consoleName.find("stick-")) << row.consoleName;
    }
    EXPECT_EQ("Select", rows(r, pad)["Coin"]);
    EXPECT_EQ("B", rows(r, pad)["Button 1"]);
    EXPECT_TRUE(hasHeader(r, "Insert a coin with Select, then press Start"));
    // Operation Wolf under FinalBurn Neo: the light gun, aimed with the left stick.
    r = build(e, game("retroarch", "arcade", "fbneo", "/storage/emulated/0/ROMs/arcade/opwolf.zip"), pad, cat());
    EXPECT_EQ("lightgun", r.drawing);
    ASSERT_NE(nullptr, rowFor(r, "gun"));
    EXPECT_FALSE(rowFor(r, "gun")->unbound());
    // Every row's anchor is on the drawing it shows (nothing falls back to an anchor id as a name).
    for (const char* set : {"arkanoid", "pacman", "tekken3", "sf2", "outrun", "robotron", "kof98", "1942"}) {
        const MapResult m = mame(set);
        const Drawing* dr = cat().drawing(m.drawing);
        ASSERT_NE(nullptr, dr) << set;
        for (const auto& row : m.rows) {
            if (row.consoleId.empty()) continue;
            EXPECT_NE(nullptr, dr->find(row.consoleId.substr(0, row.consoleId.find(':')))) << set << " " << row.consoleId;
            EXPECT_EQ(std::string::npos, row.consoleName.find("btn-")) << set << " " << row.consoleName;
        }
    }
}

// The coin hint through the pad's own labels; with two players the other pads' note (D8).
TEST(ButtonMapArcade, CoinHintAndPlayersNote) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    ReaderEnv e = arcadeEnv(t, {});
    const Context sf2 = game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    const std::string p2 = "Each pad is its own player; its Select and Start are that player's Coin and Start";
    MapResult r = build(e, sf2, pad, cat());
    EXPECT_TRUE(hasHeader(r, "Insert a coin with Select, then press Start"));
    EXPECT_FALSE(hasHeader(r, p2));
    e.players = 2;
    r = build(e, sf2, pad, cat());
    EXPECT_TRUE(hasHeader(r, p2));
    // FinalBurn Neo's Neo Geo: RetroArch's Select is the coin (the panel's Select is the Neo Geo's own).
    r = build(e, game("retroarch", "neogeo", "fbneo", "/storage/emulated/0/ROMs/neogeo/kof98.zip"), pad, cat());
    EXPECT_TRUE(hasHeader(r, "Insert a coin with Select, then press Start"));
    // A console core has none of it.
    r = build(e, game("retroarch", "snes", "snes9x", "/storage/emulated/0/ROMs/snes/x.sfc"), pad, cat());
    EXPECT_TRUE(r.headerNotes.empty());
    // Translated in two parts: the pad's labels inside the sentence.
    const Translator tr = [](const char* k) -> const char* {
        if (!strcmp(k, "Insert a coin with %s, then press %s")) return "%2$s after %1$s";
        if (!strcmp(k, "Select")) return "SEL";
        return nullptr;
    };
    EXPECT_EQ("Start after SEL", translate("Insert a coin with Select, then press Start", tr));
}

// FinalBurn Neo's service menu: its Diagnostic Input option (default Hold Start), through the pad.
TEST(ButtonMapArcade, FbneoServiceRow) {
    const PadModel pad = cube();
    const Context sf2 = game("retroarch", "arcade", "fbneo", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    {
        nanotest::TempDir t("bmaparc");
        EXPECT_EQ("Hold Start", hotkeys(build(arcadeEnv(t, {}), sf2, pad, cat()))["Service menu"]);
    }
    {
        nanotest::TempDir t("bmaparc");
        const ReaderEnv e =
            arcadeEnv(t, {{kArcCfg + "/FinalBurn Neo/FinalBurn Neo.opt", "fbneo-diagnostic-input = \"Start + A + B\"\n"}});
        EXPECT_EQ("Start + A + B", hotkeys(build(e, sf2, pad, cat()))["Service menu"]);
    }
    {
        nanotest::TempDir t("bmaparc");
        const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/FinalBurn Neo/FinalBurn Neo.opt", "fbneo-diagnostic-input = \"None\"\n"}});
        EXPECT_EQ(0u, hotkeys(build(e, sf2, pad, cat())).count("Service menu"));
    }
    // MAME's service keys are keyboard keys: no row (open question 7).
    nanotest::TempDir t("bmaparc");
    const MapResult r = build(arcadeEnv(t, {}), game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2.zip"),
                              pad, cat());
    EXPECT_EQ(0u, hotkeys(r).count("Service menu"));
}

// ---- arcade phase 5: whose remap, and MAME's own input settings ----

// The badge says whether the remap file in effect is Thimsy's own (its record in the ownership
// sidecar still matches) or the player's.
TEST(ButtonMapArcade, OwnedOrPlayersRemapBadge) {
    const PadModel pad = cube();
    const std::string device = "/storage/emulated/0/RetroArch/config/remaps/FinalBurn Neo/kof98.rmp";
    const std::string thimsy = "# Thimsy's arcade layout for kof98\ninput_libretro_device_p1 = \"517\"\n";
    const Context kof = game("retroarch", "neogeo", "fbneo", "/storage/emulated/0/ROMs/neogeo/kof98.zip");
    for (const bool edited : {false, true}) {
        nanotest::TempDir t("bmaparc");
        ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/remaps/FinalBurn Neo/kof98.rmp",
                                     edited ? thimsy + "input_player1_btn_b = \"8\"\n" : thimsy}});
        std::string seenPath;
        std::map<std::string, std::string> seenSettings;
        e.ownedRemap = [&](const std::string& path, const std::string& text, const std::map<std::string, std::string>& settings) {
            seenPath = path;
            seenSettings = settings;
            return text == thimsy;   // what the sidecar says (nanoarcade::ownsRemap), in NanoMenuButtonMap.cpp
        };
        const MapResult r = build(e, kof, pad, cat());
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ(edited ? "From your remap file" : "Thimsy's layout for this game", r.notes[0]);
        EXPECT_EQ(device, seenPath);
        EXPECT_FALSE(seenSettings.empty());   // the RetroArch settings the check compares a re-save with
        EXPECT_EQ("Y", rows(r, pad)["btn-a"]);   // the Modern device either way
    }
}

namespace {

const std::string kMameCfgDir = "/data/media/0/RetroArch/saves/MAME/mame/cfg/";

std::string mameCfg(const std::string& system, std::initializer_list<std::pair<int, int>> buttons) {
    std::string ports;
    for (const auto& kj : buttons)
        ports += "<port tag=\":IN1\" type=\"P1_BUTTON" + std::to_string(kj.first) + "\" mask=\"1\" defvalue=\"0\">"
                 "<newseq type=\"standard\">JOYCODE_1_BUTTON" + std::to_string(kj.second) + "</newseq></port>\n";
    return "<?xml version=\"1.0\"?>\n<mameconfig version=\"10\">\n<system name=\"" + system + "\">\n<input>\n" + ports +
           "</input>\n</system>\n</mameconfig>\n";
}

}  // namespace

// MAME's cfg/<set>.cfg (the owner's "MAME has a controller config for each game"): each P1 button's
// joystick button through the layout in effect, profile off or on, the Neo Geo profile and layout B.
TEST(ButtonMapArcade, MameCfgOverTheLayout) {
    const PadModel pad = cube();
    const std::string on = "mame_buttons_profiles = \"enabled\"\n";
    auto mame = [&](const std::map<std::string, std::string>& files, const char* set) {
        nanotest::TempDir t("bmaparc");
        return build(arcadeEnv(t, files), game("retroarch", "arcade", "mamearcade",
                                               std::string("/storage/emulated/0/ROMs/arcade/") + set + ".zip"),
                     pad, cat());
    };
    const std::string swap13 = mameCfg("sf2", {{1, 3}, {3, 1}});
    MapResult r = mame({{kMameCfgDir + "sf2.cfg", swap13}}, "sf2");   // profiles off: button 3 is Y
    EXPECT_EQ("Y", rows(r, pad)["btn-1"]);
    EXPECT_EQ("B", rows(r, pad)["btn-3"]);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("MAME input settings: sf2.cfg", r.notes[0]);
    EXPECT_TRUE(hasNote(r, "Button profiles off (core option)"));
    r = mame({{kArcCfg + "/MAME/MAME.opt", on}, {kMameCfgDir + "sf2.cfg", swap13}}, "sf2");   // on: button 3 is L
    EXPECT_EQ("L1", rows(r, pad)["btn-1"]);
    EXPECT_EQ("Y", rows(r, pad)["btn-3"]);
    r = mame({{kArcCfg + "/MAME/MAME.opt", on}, {kMameCfgDir + "kof98.cfg", mameCfg("kof98", {{1, 2}, {2, 1}})}}, "kof98");
    EXPECT_EQ("B", rows(r, pad)["btn-a"]);   // the Neo Geo profile: joystick button 2 is B
    EXPECT_EQ("Y", rows(r, pad)["btn-b"]);
    r = mame({{kArcCfg + "/MAME/MAME.opt", on}, {kMameCfgDir + "samsho2.cfg", mameCfg("samsho2", {{1, 3}})}}, "samsho2");
    EXPECT_EQ("B", rows(r, pad)["btn-a"]);   // layout B: joystick button 3 is B
    // default.cfg when the game has none.
    r = mame({{kMameCfgDir + "default.cfg", mameCfg("default", {{1, 2}, {2, 1}})}}, "sf2");
    EXPECT_EQ("A", rows(r, pad)["btn-1"]);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("MAME input settings: default.cfg", r.notes[0]);
    // A cfg that sets nothing new, a malformed one, one over 256 KB: the layout as it was, no note.
    for (const std::string& bad : {mameCfg("sf2", {{1, 1}}), swap13.substr(0, swap13.size() / 2),
                                   swap13 + "<!--" + std::string(256u << 10, 'x') + "-->"}) {
        r = mame({{kMameCfgDir + "sf2.cfg", bad}}, "sf2");
        EXPECT_EQ("B", rows(r, pad)["btn-1"]);
        ASSERT_FALSE(r.notes.empty());
        EXPECT_EQ("Button profiles off (core option)", r.notes[0]);
    }
    // savefile_directory and the sort settings say where the cfg folder is.
    r = mame({{kArcCfg + "/MAME/sf2.cfg", "savefile_directory = \"/storage/emulated/0/saves2\"\nsort_savefiles_enable = \"false\"\n"},
              {"/data/media/0/saves2/mame/cfg/sf2.cfg", swap13}}, "sf2");
    EXPECT_EQ("Y", rows(r, pad)["btn-1"]);
    r = mame({{kArcCfg + "/MAME/sf2.cfg", "sort_savefiles_by_content_enable = \"true\"\n"},
              {"/data/media/0/RetroArch/saves/arcade/MAME/mame/cfg/sf2.cfg", swap13}}, "sf2");
    EXPECT_EQ("Y", rows(r, pad)["btn-1"]);
    r = mame({{kArcCfg + "/MAME/sf2.cfg", "sort_savefiles_by_content_enable = \"true\"\n"},
              {kMameCfgDir + "sf2.cfg", swap13}}, "sf2");   // not where RetroArch would look
    EXPECT_EQ("B", rows(r, pad)["btn-1"]);
}

// default.cfg holds MAME's input changes for every game: one to a button the game lacks (button 3 for
// 1942, which has 2) puts no "Button 3" on the pad and leaves the game's button 1 where it is.
TEST(ButtonMapArcade, MameDefaultCfgButtonTheGameLacks) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const Context g1942 = game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/1942.zip");
    MapResult r = build(arcadeEnv(t, {{kMameCfgDir + "default.cfg", mameCfg("default", {{3, 1}})}}), g1942, pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("B", m["btn-1"]);
    EXPECT_NE("B", m["btn-3"]);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("Button profiles off (core option)", r.notes[0]);   // nothing changed: no MAME settings note
    EXPECT_FALSE(hasNote(r, "MAME input settings: default.cfg"));
    // Its own button 2 to joystick button 1 still moves.
    nanotest::TempDir t2("bmaparc");
    r = build(arcadeEnv(t2, {{kMameCfgDir + "default.cfg", mameCfg("default", {{3, 1}, {2, 1}})}}), g1942, pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("B", m["btn-2"]);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("MAME input settings: default.cfg", r.notes[0]);
}

// The player's own device type from an override (Thimsy's Auto remap gives way to it,
// NanoArcadeRemap.h): the map is that device's, and the badge names the override first.
TEST(ButtonMapArcade, DeviceTypeFromAnOverride) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/MAME 2003-Plus/MAME 2003-Plus.cfg", "input_libretro_device_p1 = \"769\"\n"}});
    const MapResult r = build(e, game("retroarch", "arcade", "mame2003_plus", "/storage/emulated/0/ROMs/arcade/sf2.zip"), pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("Y", m["btn-1"]);   // the 6-Button device, as from a remap
    EXPECT_EQ("R1", m["btn-6"]);
    ASSERT_GE(r.notes.size(), 2u);
    EXPECT_EQ("Core override: MAME 2003-Plus.cfg", r.notes[0]);
    EXPECT_EQ("Per-game layout", r.notes[1]);
    int count = 0;
    for (const auto& n : r.notes) count += n == "Core override: MAME 2003-Plus.cfg";
    EXPECT_EQ(1, count);
    // An override that sets something else: its note where it was, the badge the table's.
    nanotest::TempDir t2("bmaparc");
    const MapResult r2 = build(arcadeEnv(t2, {{kArcCfg + "/MAME 2003-Plus/MAME 2003-Plus.cfg", "input_turbo_period = \"4\"\n"}}),
                               game("retroarch", "arcade", "mame2003_plus", "/storage/emulated/0/ROMs/arcade/sf2.zip"), pad, cat());
    ASSERT_FALSE(r2.notes.empty());
    EXPECT_EQ("Per-game layout", r2.notes[0]);
    EXPECT_EQ("B", rows(r2, pad)["btn-1"]);
}

// ---- build 44, plan §15.6: names beyond the core's own ----

namespace {

bool hasHeaderNote(const MapResult& r, const std::string& n) {
    return std::find(r.headerNotes.begin(), r.headerNotes.end(), n) != r.headerNotes.end();
}

}  // namespace

// FinalBurn Neo's names for a reviewed Capcom set under MAME and MAME 2003-Plus: mame.tsv holds only
// the mark, the names come from fbneo.tsv beside it, on MAME's own layout, and the header says so.
TEST(ButtonMapArcade, NamesFromFinalBurnNeo) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    const ReaderEnv e = arcadeEnv(t, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"}});
    MapResult r = build(e, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/ssf2t.zip"), pad, cat());
    EXPECT_EQ("Weak Punch", nameOf(r, "btn-1"));
    EXPECT_EQ("Strong Kick", nameOf(r, "btn-6"));
    auto m = rows(r, pad);
    EXPECT_EQ("Y", m["btn-1"]);    // MAME's sf6 profile: the punches on Y X L1, the kicks on B A R1
    EXPECT_EQ("R1", m["btn-6"]);
    EXPECT_TRUE(hasHeaderNote(r, "Button names from FinalBurn Neo"));
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("MAME button profile", r.notes[0]);   // the layout is still MAME's
    // MAME 2003-Plus: Final Fight's Attack / Jump / Special on its own device table.
    r = build(e, game("retroarch", "arcade", "mame2003_plus", "/storage/emulated/0/ROMs/arcade/ffight.zip"), pad, cat());
    EXPECT_EQ("Attack", nameOf(r, "btn-1"));
    EXPECT_EQ("Special", nameOf(r, "btn-3"));
    EXPECT_EQ("B", rows(r, pad)["btn-1"]);
    EXPECT_TRUE(hasHeaderNote(r, "Button names from FinalBurn Neo"));
    // FinalBurn Neo's own core: its names, no note.
    r = build(e, game("retroarch", "arcade", "fbneo", "/storage/emulated/0/ROMs/arcade/ssf2t.zip"), pad, cat());
    EXPECT_EQ("Weak Punch", nameOf(r, "btn-1"));
    EXPECT_FALSE(hasHeaderNote(r, "Button names from FinalBurn Neo"));
    // Without fbneo.tsv beside the table: MAME's layout, the drawing's own names, no note.
    nanotest::TempDir t2("bmaparc");
    ReaderEnv bare = arcadeEnv(t2, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"}});
    bare.arcadeDir = realDir(t2) + "/arcade";
    mkdir(bare.arcadeDir.c_str(), 0755);
    {
        std::ifstream in(nanotest::fixture("buttonmap/arcade/mame.tsv"), std::ios::binary);
        std::ofstream(bare.arcadeDir + "/mame.tsv", std::ios::binary) << in.rdbuf();
    }
    r = build(bare, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/ssf2t.zip"), pad, cat());
    EXPECT_NE("Weak Punch", nameOf(r, "btn-1"));
    EXPECT_EQ("Y", rows(r, pad)["btn-1"]);
    EXPECT_FALSE(hasHeaderNote(r, "Button names from FinalBurn Neo"));
}

// Thimsy's own names (thimsy_names.tsv in the build repo) on Metal Slug in each core, on each core's
// own positions for the Neo Geo's A, B and C, with the header's note.
TEST(ButtonMapArcade, ThimsysNamesInEachCore) {
    const PadModel pad = cube();
    struct Case {
        const char* core;
        const char* opt;
        const char *shoot, *jump, *grenade;
    } cases[] = {
        {"mamearcade", "enabled", "Y", "B", "X"},    // MAME's profile: the NEOGEO mini pad
        {"mamearcade", "disabled", "B", "A", "Y"},
        {"fbneo", "", "B", "A", "Y"},                // FinalBurn Neo's Classic (no .rmp)
        {"mame2003_plus", "", "B", "A", "Y"},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(std::string(c.core) + " " + c.opt);
        nanotest::TempDir t("bmaparc");
        std::map<std::string, std::string> files;
        if (*c.opt) files[kArcCfg + "/MAME/MAME.opt"] = std::string("mame_buttons_profiles = \"") + c.opt + "\"\n";
        const MapResult r = build(arcadeEnv(t, files), game("retroarch", std::string(c.core) == "fbneo" ? "neogeo" : "arcade", c.core, "/storage/emulated/0/ROMs/neogeo/mslug.zip"),
                                  pad, cat());
        auto m = rows(r, pad);
        EXPECT_EQ("neogeo", r.drawing);
        EXPECT_EQ("Shoot", nameOf(r, "btn-a"));
        EXPECT_EQ("Jump", nameOf(r, "btn-b"));
        EXPECT_EQ("Grenade", nameOf(r, "btn-c"));
        EXPECT_EQ(c.shoot, m["btn-a"]);
        EXPECT_EQ(c.jump, m["btn-b"]);
        EXPECT_EQ(c.grenade, m["btn-c"]);
        EXPECT_TRUE(hasHeaderNote(r, "Button names written by Thimsy"));
        EXPECT_FALSE(hasHeaderNote(r, "Button names from FinalBurn Neo"));
    }
    // FinalBurn Neo's Modern device: A on Y, as the NEOGEO mini pad.
    nanotest::TempDir t("bmaparc");
    const MapResult r = build(arcadeEnv(t, {{kFbRemaps + "mslug.rmp", "input_libretro_device_p1 = \"517\"\n"}}),
                              game("retroarch", "neogeo", "fbneo", "/storage/emulated/0/ROMs/neogeo/mslug.zip"), pad, cat());
    EXPECT_EQ("Y", rows(r, pad)["btn-a"]);
    EXPECT_EQ("Shoot", nameOf(r, "btn-a"));
}

// ---- Linux paths (CU-BMAP: FEATURE-GAPS Q-9 readers, C-13's badges) ----
//
// The fixtures in test/fixtures/buttonmap/linux lay out Thimsy Base's /storage ("~2econfig" is
// ".config"); the readers take its places as nanoseam::buttonMapPaths gives them on Linux
// (platform/linux/ButtonMapPaths.cpp pathsFor, whose own values buttonmappaths_test checks).

namespace {

const std::string kLinuxRaCfg = "/storage/.config/retroarch/retroarch.cfg";

// Linux's places (pathsFor's), with Thimsy Gamepad's usual keys and axes.
ReaderPaths linuxPaths() {
    ReaderPaths p;
    p.plainPaths = true;
    p.raLaunchConfig = "/storage/.config/retroarch/retroarch.cfg";
    p.raConfigDir = "/storage/.config/retroarch/config";
    p.raAutoconfigDir = "/run/thimsy/input/autoconfig";   // padd's
    p.raSavesDir = "/storage/.config/retroarch/saves";
    p.raHistory = "/storage/.config/retroarch/playlists/builtin/content_history.lpl";
    p.raJoypadDriver = "udev";
    p.raCoreDir = "/usr/lib/libretro";
    p.raCoreSuffix = "_libretro.so";
    p.raCoreCommitDir = "/usr/share/libretro/thimsy-commits";
    p.raRaw = [](const std::string& s) { return s.compare(0, 2, "~/") == 0 ? "/storage" + s.substr(1) : s; };
    // BTN_SOUTH, EAST, NORTH, WEST, TL, TR, TL2, TR2, SELECT, START, MODE, THUMBL, THUMBR
    p.padKeys = {0x130, 0x131, 0x133, 0x134, 0x136, 0x137, 0x138, 0x139, 0x13a, 0x13b, 0x13c, 0x13d, 0x13e};
    // ABS_X, Y, Z, RX, RY, RZ, HAT0X, HAT0Y
    p.padAbs = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x10, 0x11};
    p.padDev.vendor = 0x5448;
    p.padDev.product = 0x0001;
    p.padDev.name = "Thimsy Gamepad";
    p.sdlPads = true;
    p.ppssppMemstick = "/storage/.config/ppsspp";
    p.scummvmIni = "/storage/.config/scummvm/scummvm.ini";
    p.drasticCfg = "/storage/.config/drastic/config/drastic.cfg";
    p.flycastHome = "/storage/.config/flycast";
    p.flycastSystemMappings = "/etc/flycast/mappings";
    p.m64Cfg = "/storage/.config/mupen64plus/mupen64plus.cfg";
    p.m64DataDir = "/usr/share/mupen64plus";
    p.portsSystem = "ports";
    return p;
}

DeviceId thimsyGamepadDev() {
    DeviceId d;
    d.vendor = 0x5448;
    d.product = 0x0001;
    d.name = "Thimsy Gamepad";
    return d;
}

// The pad in hand on Linux: Thimsy Gamepad by the gamepad.rst positions (generic labels).
PadModel thimsyPad() { return padModel(standardPadSpec(thimsyGamepadDev()), GamepadState()); }

ReaderEnv linuxEnvAt(const std::string& root) {
    ReaderEnv e;
    e.root = root;
    e.dev = thimsyGamepadDev();
    e.raConfig = kLinuxRaCfg;
    e.paths = linuxPaths();
    return e;
}

ReaderEnv linuxEnv(const std::string& rel) { return linuxEnvAt(root("linux/" + rel)); }

bool hasNoteIn(const std::vector<std::string>& notes, const std::string& n) {
    return std::find(notes.begin(), notes.end(), n) != notes.end();
}

}  // namespace

// RetroArch's udev binds are button numbers of Thimsy Gamepad: padd's autoconfig in
// /run/thimsy/input/autoconfig (by position) fills the nul binds, RetroArch's own hotkeys are read the
// same way, and the folders are "~/" ones.
TEST(ButtonMapLinux, RetroArchUdevThroughPaddsAutoconfig) {
    const ReaderEnv e = linuxEnv("retroarch");
    const PadModel pad = thimsyPad();
    const Context c = game("retroarch", "snes", "snes9x");
    const ReadResult rr = readRetroArch(e, c, cat());
    EXPECT_EQ(Source::kConfig, rr.source);
    EXPECT_TRUE(hasNoteIn(rr.notes, "Pad profile: Thimsy Gamepad.cfg"));
    const MapResult r = build(e, c, pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-b"]);
    EXPECT_EQ("Right", m["btn-a"]);
    EXPECT_EQ("Left", m["btn-y"]);
    EXPECT_EQ("Top", m["btn-x"]);
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("Start", m["btn-start"]);
    EXPECT_EQ("Select", m["btn-select"]);
    EXPECT_EQ("D-pad", m["dpad"]);
    auto h = hotkeys(r);
    EXPECT_EQ("Home + R1", h["Save state"]);
    EXPECT_EQ("Home + L1", h["Load state"]);
}

// The launches point joypad_autoconfig_dir at padd's folder in their append config, so a
// retroarch.cfg that names another folder (empty here) does not hide padd's profile.
TEST(ButtonMapLinux, PaddsAutoconfigWinsOverRetroarchCfg) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/linux/retroarch"), r);
    writeFile(r + kLinuxRaCfg, slurp(r + kLinuxRaCfg) + "joypad_autoconfig_dir = \"~/.config/retroarch/autoconfig\"\n");
    const ReaderEnv e = linuxEnvAt(r);
    const PadModel pad = thimsyPad();
    const Context c = game("retroarch", "snes", "snes9x");
    EXPECT_TRUE(hasNoteIn(readRetroArch(e, c, cat()).notes, "Pad profile: Thimsy Gamepad.cfg"));
    EXPECT_EQ("Bottom", rows(build(e, c, pad, cat()), pad)["btn-b"]);
}

// The same files under Android's places are never found on Linux, and Android's places are not
// read through Linux's: the platform's paths decide.
TEST(ButtonMapLinux, AndroidPlacesReadNothingHere) {
    ReaderEnv e = linuxEnv("retroarch");
    e.paths = ReaderPaths();
    e.raConfig.clear();
    EXPECT_EQ(Source::kDefaults, readRetroArch(e, game("retroarch", "snes", "snes9x"), cat()).source);
    // The Android RetroArch fixture under Linux's places: nothing.
    ReaderEnv a = env("retroarch/shipped");
    a.paths = linuxPaths();
    a.raConfig = kLinuxRaCfg;
    EXPECT_EQ(Source::kDefaults, readRetroArch(a, game("retroarch", "snes", "snes9x"), cat()).source);
    // Flycast and Mupen64Plus (CU-PARITY-11): Linux's files under Android's places, and the
    // Android apps' files under Linux's, are not read.
    ReaderEnv f = linuxEnv("flycast");
    f.paths = ReaderPaths();
    EXPECT_EQ(Source::kDefaults, readFlycast(f, game("flycast", "dreamcast")).source);
    ReaderEnv fa = env("flycast/cube");
    fa.paths = linuxPaths();
    EXPECT_EQ(Source::kDefaults, readFlycast(fa, game("flycast", "dreamcast")).source);
    ReaderEnv m = linuxEnv("m64-auto");
    m.paths = ReaderPaths();
    EXPECT_EQ("M64Plus FZ", readM64PlusFz(m, game("mupen64plus-fz", "n64")).emulatorName);
    ReaderEnv ma = env("m64/user");
    ma.paths = linuxPaths();
    ma.paths.padAbs = {0x00, 0x01, 0x03, 0x04, 0x10, 0x11};
    EXPECT_EQ(Source::kNotMapped, readM64PlusFz(ma, game("mupen64plus-fz", "n64")).source);
}

// A game remap in the "~/" remap folder, and a retroarch.cfg that names no joypad driver (the
// platform's, udev, is RetroArch's default there).
TEST(ButtonMapLinux, RetroArchRemapAndDefaultDriver) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/linux/retroarch"), r);
    std::string cfg = slurp(r + kLinuxRaCfg);
    cfg.replace(cfg.find("input_joypad_driver"), std::string("input_joypad_driver = \"udev\"").size(), "# no driver");
    writeFile(r + kLinuxRaCfg, cfg);
    writeFile(r + "/storage/.config/retroarch/config/remaps/Snes9x/game.rmp", "input_player1_btn_b = \"8\"\n");
    const ReaderEnv e = linuxEnvAt(r);
    const PadModel pad = thimsyPad();
    const Context c = game("retroarch", "snes", "snes9x", "/storage/roms/snes/game.sfc");
    const MapResult res = build(e, c, pad, cat());
    EXPECT_TRUE(hasNoteIn(res.notes, "Game remap: game.rmp"));
    auto m = rows(res, pad);
    EXPECT_EQ("Bottom / Right", m["btn-a"]);   // the bottom button sends A too
    EXPECT_EQ("\xE2\x80\x94", m["btn-b"]);
}

// C-13: Thimsy's arcade remap is told from the player's on Linux too (the "~/" remap folder), and
// "Made for an earlier version of this core" compares the Linux core's build commit with the
// table's, never Android's size.
TEST(ButtonMapLinux, ArcadeBadgesOnLinuxPaths) {
    const PadModel pad = thimsyPad();
    const std::string thimsy = "# Thimsy's arcade layout for kof98\ninput_libretro_device_p1 = \"517\"\n";
    const std::string remap = "/storage/.config/retroarch/config/remaps/FinalBurn Neo/kof98.rmp";
    const Context kof = game("retroarch", "neogeo", "fbneo", "/storage/roms/neogeo/kof98.zip");
    for (const bool edited : {false, true}) {
        nanotest::TempDir t("bmaplinux");
        const std::string r = realDir(t);
        copyTree(nanotest::fixture("buttonmap/linux/retroarch"), r);
        writeFile(r + remap, edited ? thimsy + "input_player1_btn_b = \"8\"\n" : thimsy);
        ReaderEnv e = linuxEnvAt(r);
        e.arcadeDir = nanotest::fixture("buttonmap/arcade");
        std::string seenPath;
        e.ownedRemap = [&](const std::string& path, const std::string& text, const std::map<std::string, std::string>&) {
            seenPath = path;
            return text == thimsy;
        };
        const MapResult res = build(e, kof, pad, cat());
        ASSERT_FALSE(res.notes.empty());
        EXPECT_EQ(edited ? "From your remap file" : "Thimsy's layout for this game", res.notes[0]);
        EXPECT_EQ(remap, seenPath);
    }
    const std::string so = "/usr/lib/libretro/fbneo_libretro.so";
    const std::string stamp = "/usr/share/libretro/thimsy-commits/fbneo";
    const Context sf2 = game("retroarch", "arcade", "fbneo", "/storage/roms/arcade/sf2.zip");
    struct Case {
        bool core;
        const char* commit;   // nullptr: no stamp
        bool note;
    };
    const Case cases[] = {
        {true, "85c89235d5358aa3282d78d837e7682f77dee82f\n", false},   // the table's commit
        {true, "85c8923 libretro/FBNeo\n", false},                     // a short id of it
        {true, "0123456789abcdef0123456789abcdef01234567\n", true},    // another build
        {true, nullptr, false},                                         // commit unknown
        {false, "0123456789abcdef0123456789abcdef01234567\n", false},  // core not installed
        {true, "not a commit\n", false},
    };
    for (const Case& k : cases) {
        nanotest::TempDir t("bmaplinux");
        const std::string r = realDir(t);
        copyTree(nanotest::fixture("buttonmap/linux/retroarch"), r);
        if (k.core) writeFile(r + so, "");   // Android's #soSize never matches: not looked at here
        if (k.commit) writeFile(r + stamp, k.commit);
        ReaderEnv e = linuxEnvAt(r);
        e.arcadeDir = nanotest::fixture("buttonmap/arcade");
        const MapResult res = build(e, sf2, pad, cat());
        EXPECT_EQ(k.note, hasNoteIn(res.notes, "Made for an earlier version of this core"))
            << k.core << " " << (k.commit ? k.commit : "(none)");
    }
}

// PPSSPP's SDL build: the game controller's buttons as NKCODE_BUTTON_n, by position on Thimsy Gamepad.
TEST(ButtonMapLinux, PpssppSdlControls) {
    const ReaderEnv e = linuxEnv("ppsspp");
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("ppsspp", "psp"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-cross"]);
    EXPECT_EQ("Right", m["btn-circle"]);
    EXPECT_EQ("Left", m["btn-square"]);
    EXPECT_EQ("Top", m["btn-triangle"]);
    EXPECT_EQ("Start", m["btn-start"]);
    EXPECT_EQ("Select", m["btn-select"]);
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("D-pad", m["dpad"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    auto h = hotkeys(r);
    EXPECT_EQ("Home", h["Pause menu"]);
    EXPECT_EQ("L2", h["Fast forward (hold)"]);
    EXPECT_EQ("Select + L1", h["Load state"]);
    EXPECT_EQ(0u, h.count("Save state"));   // a keyboard bind
}

TEST(ButtonMapLinux, PpssppSdlDefaults) {
    nanotest::TempDir t("bmaplinux");
    const ReaderEnv e = linuxEnvAt(realDir(t));
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("ppsspp", "psp"), pad, cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-cross"]);
    EXPECT_EQ("Top", m["btn-triangle"]);
    EXPECT_EQ("Home", hotkeys(r)["Pause menu"]);
}

// ScummVM's SDL backend: the same JOY_* names by SDL's positions; the Android backend's keymap is
// not shown.
TEST(ButtonMapLinux, ScummvmSdlKeymap) {
    const ReaderEnv e = linuxEnv("scummvm");
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("scummvm", "scummvm"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("Right", m["Left click"]);
    EXPECT_EQ("Right", m["Right click"]);
    EXPECT_EQ("Left", m["Skip line"]);
    EXPECT_EQ("L1", m["Game menu"]);
    EXPECT_EQ("Home", m["ScummVM menu"]);
    EXPECT_EQ("\xE2\x80\x94", m["Virtual keyboard"]);
    EXPECT_EQ("Left stick", m["Move the pointer"]);
    EXPECT_EQ(0u, m.count("Slow mouse"));
}

// DraStic's Linux build: drastic.cfg's joystick set by button and axis number, its keyboard set off
// the pad, an unbound 65535, and DraStic's own actions.
TEST(ButtonMapLinux, DrasticCfg) {
    const ReaderEnv e = linuxEnv("drastic");
    const PadModel pad = thimsyPad();
    const Context c = game("drastic", "nds");
    const ReadResult rr = readEmulator(e, c, cat());
    EXPECT_EQ(Source::kConfig, rr.source);
    const EmuBind* down = bind(rr, "dpad-down");
    ASSERT_NE(nullptr, down);
    EXPECT_NE(down->in.end(), std::find(down->in.begin(), down->in.end(), Input::evAbs(0x01, 1)));
    const EmuBind* up = bind(rr, "dpad-up");
    ASSERT_NE(nullptr, up);
    EXPECT_NE(up->in.end(), std::find(up->in.begin(), up->in.end(), Input::other("Keyboard Up")));
    const MapResult r = build(e, c, pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("Right", m["btn-a"]);
    EXPECT_EQ("Bottom", m["btn-b"]);
    EXPECT_EQ("Top", m["btn-x"]);
    EXPECT_EQ("Left", m["btn-y"]);
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("Start", m["btn-start"]);
    EXPECT_EQ("Select", m["btn-select"]);
    auto h = hotkeys(r);
    EXPECT_EQ("Home", h["DraStic menu"]);
    EXPECT_EQ("L3", h["Save state"]);
    EXPECT_EQ(0u, h.count("Swap screens"));   // a value no input has
    // No drastic.cfg yet (DraStic writes it at the first save of its controls): every row unbound.
    nanotest::TempDir t("bmaplinux");
    const ReadResult none = readEmulator(linuxEnvAt(realDir(t)), c, cat());
    EXPECT_EQ(Source::kDefaults, none.source);
    for (const auto& b : none.binds) EXPECT_TRUE(b.in.empty()) << b.id;
}

// The Ports system's games are PortMaster ports on Linux; Android has none.
TEST(ButtonMapLinux, PortsContext) {
    ContextInputs in;
    in.where = Where::kNanoMenus;
    in.trigger = Trigger::kFunctionSouth;
    in.focus = ContextInputs::kFocusGame;
    in.systemId = "ports";
    in.romPath = "/storage/ports/stardew.sh";
    in.portsSystem = "ports";
    Context c = resolveContext(in, cat());
    EXPECT_EQ(Context::kGame, c.kind);
    EXPECT_EQ("portmaster", c.emulator);
    EXPECT_EQ("/storage/ports/stardew.sh", c.romPath);
    in.focus = ContextInputs::kFocusSystem;
    EXPECT_EQ(Context::kNone, resolveContext(in, cat()).kind);
    in.focus = ContextInputs::kFocusGame;
    in.portsSystem.clear();
    EXPECT_NE("portmaster", resolveContext(in, cat()).emulator);
    ContextInputs over;
    over.where = Where::kOverGame;
    over.trigger = Trigger::kFunctionSouth;
    over.launchSystem = "ports";
    over.launchGame = "/storage/ports/stardew.sh";
    over.portsSystem = "ports";
    c = resolveContext(over, cat());
    EXPECT_EQ("portmaster", c.emulator);
    EXPECT_EQ("/storage/ports/stardew.sh", c.romPath);
    EXPECT_EQ("ports", defaultSystemFor("portmaster"));
}

// A port's .gptk: the map gptokeyb is given in its launch script, else the first in its folder; each
// pad button's key or mouse action; gptokeyb's own Select + Start quit.
TEST(ButtonMapLinux, PortMasterGptk) {
    const ReaderEnv e = linuxEnv("ports");
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("portmaster", "ports", "", "/storage/ports/stardew.sh"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    ASSERT_FALSE(r.notes.empty());
    EXPECT_EQ("Mapping: stardew.gptk", r.notes[0]);
    EXPECT_EQ("", r.drawing);
    auto m = rows(r, pad);
    EXPECT_EQ("Select", m["Keyboard Esc"]);
    EXPECT_EQ("Start", m["Keyboard Enter"]);
    EXPECT_EQ("Bottom", m["Keyboard X"]);
    EXPECT_EQ("Right", m["Right click"]);
    EXPECT_EQ("Left stick", m["Move the pointer"]);
    EXPECT_EQ(1u, m.count("Keyboard Up"));
    EXPECT_EQ("Select + Start", hotkeys(r)["Quit game"]);

    const MapResult plain = build(e, game("portmaster", "ports", "", "/storage/ports/plain.sh"), pad, cat());
    ASSERT_FALSE(plain.notes.empty());
    EXPECT_EQ("Mapping: controls.gptk", plain.notes[0]);
    auto pm = rows(plain, pad);
    EXPECT_EQ("Bottom", pm["Keyboard Space"]);
    EXPECT_EQ("L1", pm["Left click"]);

    // A script that names a .gptk with a space ("$GAMEDIR/My Game.gptk") is cut at the space; the
    // name can't be read, so the first .gptk in the folder is used.
    const MapResult spaced = build(e, game("portmaster", "ports", "", "/storage/ports/spaced.sh"), pad, cat());
    EXPECT_EQ(Source::kConfig, spaced.source);
    ASSERT_FALSE(spaced.notes.empty());
    EXPECT_EQ("Mapping: My Game.gptk", spaced.notes[0]);
    EXPECT_EQ("Bottom", rows(spaced, pad)["Keyboard Space"]);

    const ReadResult nopad = readEmulator(e, game("portmaster", "ports", "", "/storage/ports/nopad.sh"), cat());
    EXPECT_EQ(Source::kUnknown, nopad.source);
    EXPECT_TRUE(nopad.binds.empty());
    EXPECT_TRUE(nopad.hotkeys.empty());
    EXPECT_EQ(Source::kUnknown, readEmulator(e, game("portmaster", "ports", "", "/storage/ports/none.sh"), cat()).source);
}

// Every note, hotkey and row the Linux readers write on their fixtures is a string the panel
// translates (as EveryReaderTextIsTranslatable holds Android's).
TEST(ButtonMapLinux, EveryLinuxReaderTextIsTranslatable) {
    auto marker = [](const char* s) -> const char* {
        static std::map<std::string, std::string> seen;
        std::string& v = seen[s];
        if (v.empty()) v = std::string("<") + s + ">";
        return v.c_str();
    };
    const std::vector<std::pair<std::string, Context>> cases = {
        {"retroarch", game("retroarch", "snes", "snes9x", "/storage/roms/snes/game.sfc")},
        {"ppsspp", game("ppsspp", "psp")},
        {"scummvm", game("scummvm", "scummvm")},
        {"drastic", game("drastic", "nds")},
        {"flycast", game("flycast", "dreamcast")},
        {"flycast-none", game("flycast", "dreamcast")},
        {"m64-manual", game("mupen64plus-fz", "n64")},
        {"m64-auto", game("mupen64plus-fz", "n64")},
        {"ports", game("portmaster", "ports", "", "/storage/ports/stardew.sh")},
        {"ports", game("portmaster", "ports", "", "/storage/ports/plain.sh")}};
    int checked = 0;
    for (const auto& c : cases) {
        const ReadResult rr = readEmulator(linuxEnv(c.first), c.second, cat());
        auto check = [&](const std::string& text) {
            if (text.empty()) return;
            checked++;
            EXPECT_NE(text, translate(text, marker)) << c.first << ": \"" << text << "\" is not in bmap::uiStrings()";
        };
        for (const auto& n : rr.notes) check(n);
        for (const auto& h : rr.hotkeys) check(h.action);
        for (const auto& b : rr.binds) {
            if (b.id.empty() && c.second.emulator != "retroarch" && b.name.size() > 2) check(b.name);
            for (const auto& in : b.in)
                if (in.kind == Input::kOther && in.text.rfind("Keyboard ", 0) == 0) check(in.text);
        }
    }
    EXPECT_GT(checked, 20);
}

// Flycast on Linux (CU-PARITY-11): SDL_<pad>.cfg's joystick numbers through the pad in hand,
// a hat bind, analog binds and the screenshot hotkey.
TEST(ButtonMapLinux, FlycastSdlMapping) {
    const ReaderEnv e = linuxEnv("flycast");
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("flycast", "dreamcast"), pad, cat());
    EXPECT_EQ("Flycast", r.emulatorName);
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_TRUE(hasNoteIn(r.notes, "Mapping: SDL_Thimsy Gamepad.cfg"));
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-a"]);
    EXPECT_EQ("Right", m["btn-b"]);
    EXPECT_EQ("Left", m["btn-x"]);
    EXPECT_EQ("Top", m["btn-y"]);
    EXPECT_EQ("Start", m["btn-start"]);
    EXPECT_EQ("D-pad Up", m["dpad-up"]);
    EXPECT_EQ("L2", m["btn-l"]);
    EXPECT_EQ("R2", m["btn-r"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    auto h = hotkeys(r);
    EXPECT_EQ("Home", h["Screenshot"]);
    EXPECT_EQ("Select", h["Flycast menu"]);
}

// No mapping file: Flycast's SDL defaults. Thimsy Gamepad has no trigger axes, so L and R are
// the L2/R2 keys and the shoulders are Z and C; Back is the menu, Guide is service.
TEST(ButtonMapLinux, FlycastSdlDefaultsWithoutTriggerAxes) {
    ReaderEnv e = linuxEnv("flycast-none");
    e.paths.padAbs = {0x00, 0x01, 0x03, 0x04, 0x10, 0x11};   // merge room: no ABS_Z/ABS_RZ
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("flycast", "dreamcast"), pad, cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    EXPECT_TRUE(hasNoteIn(r.notes, "Flycast's defaults for this pad"));
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-a"]);
    EXPECT_EQ("Right", m["btn-b"]);
    EXPECT_EQ("Left", m["btn-x"]);
    EXPECT_EQ("Top", m["btn-y"]);
    EXPECT_EQ("L2", m["btn-l"]);   // BTN_TL2: the standard pad's L2 is a key too
    EXPECT_EQ("R2", m["btn-r"]);   // BTN_TR2
    EXPECT_EQ("L1", m["Z"]);
    EXPECT_EQ("R1", m["C"]);
    EXPECT_EQ("D-pad", m["dpad"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    auto h = hotkeys(r);
    EXPECT_EQ("Select", h["Flycast menu"]);
    EXPECT_EQ("Home", h["Service"]);
}

// The user's mappings folder wins over the package's system mappings; the system one is read
// when the user has none. A per-game file beside it is noted, not resolved.
TEST(ButtonMapLinux, FlycastSystemMappingsAfterUsers) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    const std::string user = "/storage/.config/flycast/mappings/SDL_Thimsy Gamepad.cfg";
    const std::string sys = "/etc/flycast/mappings/SDL_Thimsy Gamepad.cfg";
    auto mapping = [](int button) {
        return "[emulator]\nversion = 4\n[digital]\nbind0 = " + std::to_string(button) + ":btn_a\n";
    };
    writeFile(r + sys, mapping(1));
    const PadModel pad = thimsyPad();
    MapResult res = build(linuxEnvAt(r), game("flycast", "dreamcast"), pad, cat());
    EXPECT_EQ(Source::kConfig, res.source);
    EXPECT_EQ("Right", rows(res, pad)["btn-a"]);
    writeFile(r + user, mapping(0));
    writeFile(r + "/storage/.config/flycast/mappings/SDL_Thimsy Gamepad-some_game.cfg", mapping(1));
    res = build(linuxEnvAt(r), game("flycast", "dreamcast"), pad, cat());
    EXPECT_EQ("Bottom", rows(res, pad)["btn-a"]);
    // The badge shows the first note: the mapping in use, then the per-game warning.
    ASSERT_FALSE(res.notes.empty());
    EXPECT_EQ("Mapping: SDL_Thimsy Gamepad.cfg", res.notes[0]);
    EXPECT_TRUE(hasNoteIn(res.notes, "This game may use its own mapping"));
    // With no mapping of the user's or the system's, the defaults' note comes first.
    unlink((r + user).c_str());
    unlink((r + sys).c_str());
    res = build(linuxEnvAt(r), game("flycast", "dreamcast"), pad, cat());
    EXPECT_EQ(Source::kDefaults, res.source);
    ASSERT_FALSE(res.notes.empty());
    EXPECT_EQ("Flycast's defaults for this pad", res.notes[0]);
    EXPECT_TRUE(hasNoteIn(res.notes, "This game may use its own mapping"));
}

// NAOMI and Atomiswave read the _arcade mapping file.
TEST(ButtonMapLinux, FlycastArcadeName) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    writeFile(r + "/storage/.config/flycast/mappings/SDL_Thimsy Gamepad_arcade.cfg",
              "[emulator]\nversion = 4\n[digital]\nbind0 = 1:btn_a\n");
    const PadModel pad = thimsyPad();
    MapResult res = build(linuxEnvAt(r), game("flycast", "naomi"), pad, cat());
    EXPECT_EQ(Source::kConfig, res.source);
    EXPECT_TRUE(hasNoteIn(res.notes, "Mapping: SDL_Thimsy Gamepad_arcade.cfg"));
    EXPECT_EQ("Right", rows(res, pad)["btn-a"]);
    res = build(linuxEnvAt(r), game("flycast", "dreamcast"), pad, cat());
    EXPECT_EQ(Source::kDefaults, res.source);
}

// Mupen64Plus manual mode (CU-PARITY-11): the section's binds, a keyboard part beside a
// button, and the CoreEvents joystick hotkeys.
TEST(ButtonMapLinux, Mupen64plusManual) {
    ReaderEnv e = linuxEnv("m64-manual");
    e.paths.padAbs = {0x00, 0x01, 0x03, 0x04, 0x10, 0x11};
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("mupen64plus-fz", "n64"), pad, cat());
    EXPECT_EQ("Mupen64Plus", r.emulatorName);
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_TRUE(hasNoteIn(r.notes, "Mapping: mupen64plus.cfg"));
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-a"]);
    EXPECT_EQ("Left", m["btn-b"]);
    EXPECT_EQ("L2", m["btn-z"]);   // BTN_TL2
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("Start", m["btn-start"]);
    EXPECT_EQ("D-pad", m["dpad"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    EXPECT_EQ("Right stick Right", m["c-right"]);
    EXPECT_EQ("Right stick Left", m["c-left"]);
    auto h = hotkeys(r);
    EXPECT_EQ("L1", h["Save state"]);
    EXPECT_EQ("Home", h["Quit game"]);
}

// Fully automatic: the Thimsy Gamepad section of InputAutoCfg.ini, not the cfg's stale section.
TEST(ButtonMapLinux, Mupen64plusAutoFromInputAutoCfg) {
    ReaderEnv e = linuxEnv("m64-auto");
    e.paths.padAbs = {0x00, 0x01, 0x03, 0x04, 0x10, 0x11};
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("mupen64plus-fz", "n64"), pad, cat());
    EXPECT_EQ("Mupen64Plus", r.emulatorName);
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_TRUE(hasNoteIn(r.notes, "Profile: Thimsy Gamepad"));
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-a"]);
    EXPECT_EQ("Left", m["btn-b"]);
    EXPECT_EQ("L2", m["btn-z"]);   // BTN_TL2
    EXPECT_EQ("Right stick Up", m["c-up"]);
}

// No section matches (another OS's prefix does not): the keyboard has the controller.
TEST(ButtonMapLinux, Mupen64plusNoProfileIsKeyboard) {
    ReaderEnv e = linuxEnv("m64-nomatch");
    e.paths.padAbs = {0x00, 0x01, 0x03, 0x04, 0x10, 0x11};
    const ReadResult rr = readM64PlusFz(e, game("mupen64plus-fz", "n64"));
    EXPECT_EQ(Source::kNotMapped, rr.source);
    EXPECT_EQ("Mupen64Plus uses the keyboard for this controller", rr.notMappedWhere);
}

// input-sdl's name rule: OS prefix, every word present in any order and case, best score wins.
TEST(ButtonMapLinux, Mupen64plusNameMatchRule) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    writeFile(r + "/storage/.config/mupen64plus/mupen64plus.cfg",
              "[Input-SDL-Control1]\nmode = 2\n");
    writeFile(r + "/usr/share/mupen64plus/InputAutoCfg.ini",
              "[Gamepad]\nA Button = \"button(1)\"\n"
              "[Linux:gamepad THIMSY]\nA Button = \"button(0)\"\n"
              "[Thimsy]\nA Button = \"button(2)\"\n"
              "[Thimsy Gamepad Pro]\nA Button = \"button(3)\"\n");
    ReaderEnv e = linuxEnvAt(r);
    e.paths.padAbs = {0x00, 0x01, 0x03, 0x04, 0x10, 0x11};
    const ReadResult rr = readM64PlusFz(e, game("mupen64plus-fz", "n64"));
    EXPECT_EQ(Source::kConfig, rr.source);
    EXPECT_TRUE(hasNoteIn(rr.notes, "Profile: Linux:gamepad THIMSY"));
    const PadModel pad = thimsyPad();
    EXPECT_EQ("Bottom", rows(build(e, game("mupen64plus-fz", "n64"), pad, cat()), pad)["btn-a"]);
}
