// The button map's per-emulator readers on fixture trees laid out like the device (T1, T2), and
// build()'s rows through the pad model. Each fixture is an excerpt of a shipped config (RetroArch's
// payload) or written from the emulator's format at the shipped version (button_map_overlay_plan.md §3).

#include <gtest/gtest.h>

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>

#include "NanoButtonLabels.h"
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
    if (!d) {
        ADD_FAILURE() << "no fixture folder " << from;   // else an empty root, which reads as "defaults"
        return;
    }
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
            struct stat got;
            if (stat(dst.c_str(), &got) != 0 || got.st_size != st.st_size) ADD_FAILURE() << "cannot copy " << src;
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
    std::ofstream f(path, std::ios::binary);
    f << text;
    f.close();
    if (!f) ADD_FAILURE() << "cannot write " << path;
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

// consoleId -> "Your controller", as the overlay shows it. A text row is keyed by its name, or (an
// arcade row since wiibmap53, whose console column is "Macro" or "Button 3") by Thimsy's label for it,
// the name it had before.
std::map<std::string, std::string> rows(const MapResult& r, const PadModel& pad) {
    std::map<std::string, std::string> m;
    for (const auto& row : r.rows)
        m[!row.consoleId.empty() ? row.consoleId : !row.labelDefault.empty() ? row.labelDefault : row.consoleName] =
            rowKeys(row, pad);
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
    // A line added by hand under RetroArch's own: the game uses the first, so the map names its button.
    EXPECT_EQ("96", cfgValue("input_player1_a_btn = \"96\"\ninput_player1_a_btn = \"100\"\n", "input_player1_a_btn"));
    EXPECT_EQ("", cfgValue("k = \"\"\nk = \"2\"\n", "k"));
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

// What the map shows for RetroArch's menu besides the shipped L3 + R3: Linux's default, L1 + R1 + Start +
// Select (3); and Hold Start (7), where Nano moves L3 + R3 while the hotkey combo is L3 + R3 too
// (hotkey_combo_plan.md D6). None (0) has no line.
TEST(ButtonMapRetroArch, MenuCombos) {
    for (const auto& [value, want] : std::vector<std::pair<std::string, std::string>>{
             {"3", "L1 + R1 + Start + Select"}, {"7", "Hold Start"}, {"0", ""}}) {
        nanotest::TempDir t("bmapmenu");
        const std::string r = realDir(t);
        copyTree(nanotest::fixture("buttonmap/retroarch/shipped"), r);
        const std::string path = r + "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
        std::string cfg = slurp(path);
        const std::string shipped = "input_menu_toggle_gamepad_combo = \"2\"";
        const size_t at = cfg.find(shipped);
        ASSERT_NE(std::string::npos, at);
        cfg.replace(at, shipped.size(), "input_menu_toggle_gamepad_combo = \"" + value + "\"");
        writeFile(path, cfg);
        ReaderEnv e;
        e.root = r;
        e.dev = cubeDev();
        auto h = hotkeys(build(e, game("retroarch", "snes", "snes9x"), cube(), cat()));
        EXPECT_EQ(want, h["RetroArch menu"]) << value;
    }
}

// Android since 2026-12-27 (DECISIONS.md CU-ARCD-RA-MENU-3): the menu on L1 + R1 + Start + Select, and none
// of RetroArch's own hotkeys on Select. A hotkey the user puts back is shown again.
TEST(ButtonMapRetroArch, TheMenuComboWithNoHotkeysOnSelect) {
    nanotest::TempDir t("bmapmenu");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/retroarch/shipped"), r);
    const std::string path = r + "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
    std::string cfg;
    std::istringstream in(slurp(path));
    for (std::string l; std::getline(in, l);) {
        const std::string key = l.substr(0, l.find(' '));
        const bool pad = key.size() > 4 && key.compare(key.size() - 4, 4, "_btn") == 0;
        if (key == "input_menu_toggle_gamepad_combo") l = key + " = \"3\"";
        else if (key == "input_menu_toggle_btn" || key == "input_toggle_fast_forward_btn") l = key + " = \"1000\"";
        else if (pad && key.compare(0, 12, "input_player") != 0) l = key + " = \"nul\"";
        cfg += l + "\n";
    }
    writeFile(path, cfg);
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    auto h = hotkeys(build(e, game("retroarch", "snes", "snes9x"), cube(), cat()));
    EXPECT_EQ("L1 + R1 + Start + Select", h["RetroArch menu"]);
    for (const char* gone : {"Save state", "Load state", "Fast forward", "Rewind"}) EXPECT_EQ(0u, h.count(gone)) << gone;
    for (const auto& kv : std::vector<std::pair<std::string, std::string>>{
             {"input_enable_hotkey_btn", "109"}, {"input_rewind_btn", "97"}}) {
        const std::string off = kv.first + " = \"nul\"";
        const size_t at = cfg.find(off);
        ASSERT_NE(std::string::npos, at) << kv.first;
        cfg.replace(at, off.size(), kv.first + " = \"" + kv.second + "\"");
    }
    writeFile(path, cfg);
    h = hotkeys(build(e, game("retroarch", "snes", "snes9x"), cube(), cat()));
    EXPECT_EQ("Select + A", h["Rewind"]);
    EXPECT_EQ(0u, h.count("Save state"));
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
    // In front of the shipped lines: of two lines with one key RetroArch keeps the first.
    cfg = "input_player1_a_btn = \"100\"\ninput_player1_x_btn = \"97\"\n"
          "rgui_config_directory = \"" + card + "/config\"\n" + cfg;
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

// The fixture with one of retroarch.cfg's settings changed.
MapResult withRaSetting(const std::string& fixture, const std::string& was, const std::string& is, const Context& c) {
    nanotest::TempDir t("bmapraset");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/retroarch/" + fixture), r);
    const std::string path = r + "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg";
    std::string cfg = slurp(path);
    const size_t at = cfg.find(was);
    if (at == std::string::npos) {
        ADD_FAILURE() << "not in the fixture: " << was;
        return MapResult();
    }
    cfg.replace(at, was.size(), is);
    writeFile(path, cfg);
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    return build(e, c, cube(), cat());
}

// Remap Binds off: the game's remap (L and R swapped, Select unmapped) moves nothing and is not named.
TEST(ButtonMapRetroArch, RemapBindsOffMovesNoButton) {
    const MapResult r = withRaSetting("remaps", "input_remap_binds_enable = \"true\"", "input_remap_binds_enable = \"false\"",
                                      game("retroarch", "snes", "snes9x", "/storage/emulated/0/ROMs/SNES/Super Metroid (USA).sfc"));
    auto m = rows(r, cube());
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("Select", m["btn-select"]);
    for (const auto& n : r.notes) EXPECT_EQ(std::string::npos, n.find("remap")) << n;
}

// Analog to Digital Type "Right Analog": the right stick is the D-pad of a core that reads no stick, and
// stays a stick for one that does.
TEST(ButtonMapRetroArch, RightStickAsTheDpad) {
    const std::string was = "input_player1_analog_dpad_mode = \"1\"", is = "input_player1_analog_dpad_mode = \"2\"";
    MapResult r = withRaSetting("shipped", was, is, game("retroarch", "snes", "snes9x"));
    auto m = rows(r, cube());
    EXPECT_EQ("D-pad / Right stick", m["dpad"]);
    r = withRaSetting("psx_dualshock", was, is, game("retroarch", "psx", "mednafen_psx_hw"));
    m = rows(r, cube());
    EXPECT_EQ("D-pad", m["dpad"]);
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
    // Held together (wiictl53): `X` & `M` reads "M + X", the modifier first (`Button A` is 96, the bottom).
    EXPECT_EQ("B + L1", m["stick-r:up"]);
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

// ---- wiictl53: Dolphin's Wii Remote ----
// Thimsy's profiles (test/fixtures/dolphinwii, the copy of mods/dolphin-wii) read as Wii Remote 1 or
// through a game's GameSettings; the pad in hand is gammapad's virtual pad (the Cube's labels by
// position, the triggers as axes).

namespace {

const std::string kWiiCfg = "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config";
const std::string kWiiGs = "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/GameSettings";

std::string wiiProfile(const std::string& stem) {
    std::string t = slurp(nanotest::fixture("dolphinwii/profiles/" + stem + ".ini"));
    for (size_t at = t.find("@PAD@"); at != std::string::npos; at = t.find("@PAD@")) t.replace(at, 5, "Xbox Wireless Controller");
    return t;
}

// A profile's lines as Wii Remote 1 (what Nano's fill writes, or Dolphin saves).
std::string asWiimote1(const std::string& profile) {
    std::string t = profile;
    t.replace(t.find("[Profile]"), 9, "[Wiimote1]");
    return t + "[Wiimote2]\nDevice = Android/1/Xbox Wireless Controller\n";
}

ReaderEnv wiiEnv(const nanotest::TempDir& t, const std::string& wiimoteNew) {
    const std::string r = realDir(t);
    writeFile(r + kWiiCfg + "/WiimoteNew.ini", wiimoteNew);
    ReaderEnv e;
    e.root = r;
    e.dev = gammapadDev();
    return e;
}

// A disc image's first bytes: the header (id, revision, Wii or GameCube magic) at off.
std::string discImage(const std::string& id6, int rev, bool wii, size_t off = 0, const std::string& lead = std::string()) {
    std::string h(0x80, '\0');
    h.replace(0, 6, id6);
    h[7] = (char)rev;
    const unsigned char wm[4] = {0x5D, 0x1C, 0x9E, 0xA3}, gm[4] = {0xC2, 0x33, 0x9F, 0x3D};
    for (int i = 0; i < 4; i++) {
        if (wii) h[0x18 + i] = (char)wm[i];
        else h[0x1C + i] = (char)gm[i];
    }
    std::string img = lead;
    img.resize(off, '\0');
    return img + h + std::string(0x100, '\0');
}

std::string label(const PadModel& pad, std::initializer_list<Phys> ps) { return physLabel(std::vector<Phys>(ps), pad); }

const Row* rowNamed(const MapResult& r, const std::string& name) {
    for (const auto& row : r.rows)
        if ((row.consoleId.empty() ? row.consoleName : row.consoleId) == name) return &row;
    return nullptr;
}

bool hasNote(const std::vector<std::string>& notes, const std::string& n) {
    return std::find(notes.begin(), notes.end(), n) != notes.end();
}

}  // namespace

// The owner's Wii Remote 1 of 2026-12-16 (no binds, Dolphin's motion-sensor defaults): not mapped,
// the Nunchuk drawing with every control dimmed, and where to map it. The cause of the blank overlay.
TEST(ButtonMapDolphin, WiiUnbound) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    const MapResult r = build(wiiEnv(t, slurp(nanotest::fixture("dolphinwii/owner/WiimoteNew.ini"))),
                              game("dolphin", "wii"), pad, cat());
    EXPECT_EQ(Source::kNotMapped, r.source);
    EXPECT_EQ("wii", r.drawing);
    EXPECT_EQ("Dolphin > Settings > Wii Input", r.notMappedWhere);
    ASSERT_GE(r.rows.size(), 10u);
    for (const auto& row : r.rows) {
        EXPECT_TRUE(row.unbound()) << row.consoleId;
        EXPECT_EQ("\xE2\x80\x94", rowKeys(row, pad)) << row.consoleId;
        EXPECT_FALSE(row.consoleId.empty());
    }
    EXPECT_NE(nullptr, rowNamed(r, "btn-a"));
    EXPECT_NE(nullptr, rowNamed(r, "btn-c"));
    EXPECT_NE(nullptr, rowNamed(r, "dpad"));
    EXPECT_EQ(nullptr, rowNamed(r, "dpad-up"));   // the d-pad as one row
    EXPECT_TRUE(hasNote(r.headerNotes, "Game not known: Dolphin's global settings shown"));
}

TEST(ButtonMapDolphin, WiiNunchuk) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    const MapResult r = build(wiiEnv(t, asWiimote1(wiiProfile("nunchuk"))), game("dolphin", "wii"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_EQ("wii", r.drawing);
    EXPECT_TRUE(hasNote(r.headerNotes, "Extension: Nunchuk"));
    auto m = rows(r, pad);
    EXPECT_EQ(label(pad, {Phys::South}), m["btn-a"]);
    EXPECT_EQ(label(pad, {Phys::East, Phys::R2}), m["btn-b"]);
    EXPECT_EQ("L1", m["btn-c"]);
    EXPECT_EQ("L2", m["btn-z"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    EXPECT_EQ("D-pad", m["dpad"]);
    EXPECT_EQ("Select + R3", m["btn-home"]);
    EXPECT_EQ("Right stick", m["Pointer"]);
    EXPECT_EQ("R3", m["Recenter pointer"]);
    EXPECT_EQ("R1", m["Shake"]);
    EXPECT_EQ("L3", m["Nunchuk shake"]);
    EXPECT_EQ(0u, m.count("Swing"));   // no row for a group that binds nothing
    EXPECT_EQ(0u, m.count("Motion"));
    for (const auto& row : r.rows) EXPECT_NE("advanced", row.note) << row.consoleName;
}

TEST(ButtonMapDolphin, WiiSideways) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    const MapResult r = build(wiiEnv(t, asWiimote1(wiiProfile("sideways"))), game("dolphin", "wii"), pad, cat());
    EXPECT_EQ("wii_sideways", r.drawing);
    EXPECT_TRUE(hasNote(r.headerNotes, "Wii Remote held sideways"));
    auto m = rows(r, pad);
    EXPECT_EQ(label(pad, {Phys::South, Phys::West}), m["btn-1"]);
    EXPECT_EQ(label(pad, {Phys::East, Phys::North}), m["btn-2"]);
    EXPECT_EQ("L1", m["btn-a"]);
    EXPECT_EQ("L2", m["btn-b"]);
    EXPECT_EQ("D-pad / Left stick", m["dpad"]);
    EXPECT_EQ("R1 / R2", m["Shake"]);
    EXPECT_EQ(0u, m.count("btn-c"));   // no Nunchuk
}

TEST(ButtonMapDolphin, WiiUpright) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    std::string s = asWiimote1(wiiProfile("sideways"));
    s.replace(s.find("Options/Sideways Wiimote = True"), 31, "Options/Sideways Wiimote = False");
    const MapResult r = build(wiiEnv(t, s), game("dolphin", "wii"), pad, cat());
    EXPECT_EQ("wii_remote", r.drawing);
    EXPECT_FALSE(hasNote(r.headerNotes, "Wii Remote held sideways"));
}

TEST(ButtonMapDolphin, WiiClassic) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    const MapResult r = build(wiiEnv(t, asWiimote1(wiiProfile("classic"))), game("dolphin", "wii"), pad, cat());
    EXPECT_EQ("wii_classic", r.drawing);
    EXPECT_TRUE(hasNote(r.headerNotes, "Classic Controller"));
    auto m = rows(r, pad);
    EXPECT_EQ(label(pad, {Phys::East}), m["btn-a"]);    // the SNES rule by position
    EXPECT_EQ(label(pad, {Phys::South}), m["btn-b"]);
    EXPECT_EQ(label(pad, {Phys::North}), m["btn-x"]);
    EXPECT_EQ(label(pad, {Phys::West}), m["btn-y"]);
    EXPECT_EQ("L2", m["btn-zl"]);
    EXPECT_EQ("R2", m["btn-zr"]);
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    EXPECT_EQ("Right stick", m["stick-r"]);
    EXPECT_EQ("Select + R3", m["btn-home"]);
    EXPECT_EQ(0u, m.count("Pointer"));
    EXPECT_EQ(0u, m.count("btn-1"));
}

// Each game profile's layers, as rows.
TEST(ButtonMapDolphin, WiiSkywardSwordLayers) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("skyward_sword"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ("R1 + Right stick", m["Pointer"]);
    EXPECT_EQ(label(pad, {Phys::East}) + " (toggle) + Right stick", m["Tilt"]);
    EXPECT_EQ(label(pad, {Phys::R3, Phys::RUp, Phys::RDown, Phys::RLeft, Phys::RRight}), m["Swing"]);
    EXPECT_EQ("R2", m["btn-b"]);
    EXPECT_EQ("L3", m["Nunchuk shake"]);
    EXPECT_EQ(0u, m.count("Shake"));
}

TEST(ButtonMapDolphin, WiiMarioGalaxyUprightToggle) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("mario_galaxy"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ("L3", m["Upright on/off"]);
    EXPECT_EQ("L3 (toggle) + Left stick", m["Tilt"]);
    EXPECT_EQ("R1", m["Shake"]);
    EXPECT_EQ(0u, m.count("Nunchuk shake"));
}

// Thimsy Party: L3 turns the remote; the controls that turn with it show both ways.
TEST(ButtonMapDolphin, WiiPartySidewaysToggle) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("party"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ("L3", m["Sideways on/off"]);
    EXPECT_EQ("R1", m["Shake"]);
    EXPECT_EQ("Left stick", m["Tilt"]);
    EXPECT_EQ(label(pad, {Phys::South, Phys::L1}), m["btn-a"]);
    EXPECT_EQ(label(pad, {Phys::North}) + " / L3 (toggle) + " + label(pad, {Phys::East}), m["btn-2"]);
    EXPECT_EQ("R2 + R3 / Right stick", m["Swing"]);
    EXPECT_EQ("Right stick", m["Pointer"]);
    // The D-pad's four rows fold to one that names the whole controls, not Up's (it did before).
    EXPECT_EQ("D-pad / L3 (toggle) + Left stick", m["dpad"]);
    EXPECT_EQ(0u, m.count("dpad-up"));
    // One direction on a combination of its own: the rows stay apart.
    nanotest::TempDir u("bmapwii");
    std::string s = asWiimote1(wiiProfile("party"));
    const std::string down = "D-Pad/Down = `Axis 16+` | (`Axis 1+` & toggle(`Button L3`))";
    ASSERT_NE(std::string::npos, s.find(down));
    s.replace(s.find(down), down.size(), "D-Pad/Down = `Axis 16+` | (`Axis 1+` & `Button R1`)");
    m = rows(build(wiiEnv(u, s), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ(0u, m.count("dpad"));
    EXPECT_EQ("D-pad Up / L3 (toggle) + Left stick Up", m["dpad-up"]);
    EXPECT_EQ("D-pad Down / R1 + Left stick Down", m["dpad-down"]);
}

// Thimsy ProStreet: held sideways until L3 is pressed, so drawn sideways, with L3 as the switch.
TEST(ButtonMapDolphin, WiiProStreetStartsSideways) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    const MapResult r = build(wiiEnv(t, asWiimote1(wiiProfile("prostreet"))), game("dolphin", "wii"), pad, cat());
    EXPECT_EQ("wii_sideways", r.drawing);
    auto m = rows(r, pad);
    EXPECT_EQ("L3", m["Sideways on/off"]);
    for (const auto& row : r.rows) EXPECT_NE("advanced", row.note) << row.consoleName;
    // Party's plain toggle starts upright.
    nanotest::TempDir u("bmapwii");
    EXPECT_EQ("wii_remote",
              build(wiiEnv(u, asWiimote1(wiiProfile("party"))), game("dolphin", "wii"), pad, cat()).drawing);
}

// Thimsy Excite Truck: L1 beside the D-pad's Up; the D-pad's rows stay apart.
TEST(ButtonMapDolphin, WiiExciteTruckTurbo) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("excite_truck"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ(label(pad, {Phys::L1, Phys::DUp}), m["dpad-up"]);
    EXPECT_EQ(label(pad, {Phys::DDown}), m["dpad-down"]);
    EXPECT_EQ("Left stick", m["Tilt"]);
}

// Thimsy Classic No Pointer: IR/Hide = +1 is a setting, not a control, and never a row.
TEST(ButtonMapDolphin, WiiPointerAlwaysHiddenIsNoRow) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("classic_no_pointer"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ(0u, m.count("Hide pointer"));
    nanotest::TempDir u("bmapwii");
    auto c = rows(build(wiiEnv(u, asWiimote1(wiiProfile("classic"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ(c, m);   // else as Thimsy Classic
    // On a layout whose pointer rows are shown: still no row, and nothing "advanced".
    nanotest::TempDir v("bmapwii");
    std::string s = asWiimote1(wiiProfile("nunchuk"));
    s.insert(s.find("Extension = "), "IR/Hide = +1\n");
    const MapResult r = build(wiiEnv(v, s), game("dolphin", "wii"), pad, cat());
    m = rows(r, pad);
    EXPECT_EQ("Right stick", m["Pointer"]);
    EXPECT_EQ(0u, m.count("Hide pointer"));
    for (const auto& row : r.rows) EXPECT_NE("advanced", row.note) << row.consoleName;
}

TEST(ButtonMapDolphin, WiiMetroidOtherMFirstPerson) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("metroid_other_m"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ("Shown while L2 held", m["Hide pointer"]);
    // Y cancels sideways too: held, the remote is upright only (Concentration).
    EXPECT_EQ(label(pad, {Phys::L2, Phys::North}), m["Sideways (hold)"]);
    EXPECT_EQ(label(pad, {Phys::North}), m["Upright (hold)"]);
    EXPECT_EQ(label(pad, {Phys::North, Phys::R2}), m["btn-a"]);
}

TEST(ButtonMapDolphin, WiiMetroidPrime3Gestures) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("metroid_prime_3"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ(label(pad, {Phys::DUp, Phys::DDown}), m["Swing"]);
    EXPECT_EQ(label(pad, {Phys::DLeft, Phys::DRight}), m["Tilt"]);
    EXPECT_EQ("L3 / L2 + " + label(pad, {Phys::DUp}), m["Nunchuk swing"]);
    EXPECT_EQ("R3", m["Shake"]);
    EXPECT_EQ("Right stick", m["Pointer"]);
    EXPECT_EQ(label(pad, {Phys::South, Phys::R2}), m["btn-a"]);
    EXPECT_EQ(0u, m.count("dpad"));   // the D-pad is the gestures'
    EXPECT_EQ(label(pad, {Phys::East}), m["dpad-down"]);   // but for the missile, the game's D-pad Down
    EXPECT_EQ("R1", m["btn-b"]);
}

TEST(ButtonMapDolphin, WiiGesturesGrip) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("gestures"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ("L1 + Right stick", m["Pointer"]);
    EXPECT_EQ(label(pad, {Phys::R1, Phys::R3, Phys::RUp, Phys::RDown, Phys::RLeft, Phys::RRight}), m["Swing"]);
    EXPECT_EQ(label(pad, {Phys::East}), m["Shake"]);
    EXPECT_EQ(label(pad, {Phys::East}), m["Nunchuk shake"]);
    EXPECT_EQ(label(pad, {Phys::R1, Phys::L3}), m["Nunchuk swing"]);
}

TEST(ButtonMapDolphin, WiiSluggersSwing) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("sluggers"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ("R1 / R2", m["Swing"]);
    EXPECT_EQ("R2", m["Shake"]);
    EXPECT_EQ("Right stick", m["Tilt"]);
    EXPECT_EQ(0u, m.count("Pointer"));
}

TEST(ButtonMapDolphin, WiiNunchukPlusPulls) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    auto m = rows(build(wiiEnv(t, asWiimote1(wiiProfile("nunchuk_plus"))), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ(label(pad, {Phys::East}), m["Swing"]);
    EXPECT_EQ(label(pad, {Phys::East}), m["Nunchuk swing"]);
    EXPECT_EQ(label(pad, {Phys::R1, Phys::L3}), m["Nunchuk shake"]);
}

// The GameSettings -> profile chain: the disc's id (an RVZ's copy of the header) names RMG.ini (Thimsy's
// 3-letter file), whose profile replaces Wii Remote 1; a user's RMGE01.ini wins over it; a revision
// file and a 1-letter file are read too.
TEST(ButtonMapDolphin, WiiProfileThroughGameSettings) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    ReaderEnv e = wiiEnv(t, asWiimote1(wiiProfile("nunchuk")));
    writeFile(e.root + kWiiCfg + "/Profiles/Wiimote/Thimsy Mario Galaxy.ini", wiiProfile("mario_galaxy"));
    writeFile(e.root + kWiiCfg + "/Profiles/Wiimote/Thimsy Sideways.ini", wiiProfile("sideways"));
    writeFile(e.root + kWiiCfg + "/Profiles/Wiimote/Thimsy Classic.ini", wiiProfile("classic"));
    writeFile(e.root + kWiiGs + "/RMG.ini", "# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = Thimsy Mario Galaxy\n");
    writeFile(e.root + "/data/media/0/ROMs/wii/Galaxy.rvz", discImage("RMGE01", 0, true, 0x58, std::string("RVZ\x01", 4)));
    const Context c = game("dolphin", "wii", "", "/storage/emulated/0/ROMs/wii/Galaxy.rvz");
    MapResult r = build(e, c, pad, cat());
    EXPECT_TRUE(hasNote(r.notes, "Game profile: Thimsy Mario Galaxy"));
    EXPECT_EQ("L3", rows(r, pad)["Upright on/off"]);
    EXPECT_FALSE(hasNote(r.headerNotes, "Game not known: Dolphin's global settings shown"));
    // The user's RMGE01.ini (its 6-letter file) is read after Thimsy's 3-letter one.
    writeFile(e.root + kWiiGs + "/RMGE01.ini", "[Controls]\nWiimoteProfile1 = Thimsy Sideways\n");
    r = build(e, c, pad, cat());
    EXPECT_TRUE(hasNote(r.notes, "Game profile: Thimsy Sideways"));
    EXPECT_EQ("wii_sideways", r.drawing);
    // A revision's own file, last.
    writeFile(e.root + kWiiGs + "/RMGE01r0.ini", "[Controls]\nWiimoteProfile1 = Thimsy Classic\n");
    EXPECT_EQ("wii_classic", build(e, c, pad, cat()).drawing);
    // The 1-letter file, first: alone it is read; the others win over it.
    nanotest::TempDir u("bmapwii");
    ReaderEnv f = wiiEnv(u, asWiimote1(wiiProfile("nunchuk")));
    writeFile(f.root + kWiiCfg + "/Profiles/Wiimote/Thimsy Sideways.ini", wiiProfile("sideways"));
    writeFile(f.root + kWiiGs + "/R.ini", "[Controls]\nWiimoteProfile1 = Thimsy Sideways\n");
    writeFile(f.root + "/data/media/0/ROMs/wii/Galaxy.iso", discImage("RMGE01", 0, true));
    EXPECT_EQ("wii_sideways", build(f, game("dolphin", "wii", "", "/storage/emulated/0/ROMs/wii/Galaxy.iso"), pad, cat()).drawing);
    // A profile that is not there leaves Wii Remote 1.
    writeFile(f.root + kWiiGs + "/RMG.ini", "[Controls]\nWiimoteProfile1 = Gone\n");
    EXPECT_EQ("wii", build(f, game("dolphin", "wii", "", "/storage/emulated/0/ROMs/wii/Galaxy.iso"), pad, cat()).drawing);
}

// Source 0: Wii Remote 1 is off (nothing to show but where to map it); 2: a real Wii Remote.
TEST(ButtonMapDolphin, WiiSourceNoneAndReal) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    std::string s = asWiimote1(wiiProfile("nunchuk"));
    s.insert(s.find("Device = "), "Source = 0\n");
    MapResult r = build(wiiEnv(t, s), game("dolphin", "wii"), pad, cat());
    EXPECT_EQ(Source::kNotMapped, r.source);
    EXPECT_EQ("Dolphin > Settings > Wii Input", r.notMappedWhere);
    s.replace(s.find("Source = 0"), 10, "Source = 2");
    nanotest::TempDir u("bmapwii");
    r = build(wiiEnv(u, s), game("dolphin", "wii"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_TRUE(hasNote(r.headerNotes, "Real Wii Remote (Bluetooth)"));
    EXPECT_TRUE(r.rows.empty());
    EXPECT_EQ("wii_remote", r.drawing);
}

// The GameCube pad gets a view of its own only when the game's settings plug it in (SIDevice0 = 6) and
// it is bound; absent or 0 (Thimsy's Classic games unplug it), none.
TEST(ButtonMapDolphin, WiiGameCubePortView) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    ReaderEnv e = wiiEnv(t, asWiimote1(wiiProfile("nunchuk")));
    writeFile(e.root + kWiiCfg + "/GCPadNew.ini", slurp(nanotest::fixture(
        "buttonmap/dolphin/axis/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini")));
    writeFile(e.root + "/data/media/0/ROMs/wii/kart.iso", discImage("RMCE01", 0, true));
    const Context c = game("dolphin", "wii", "", "/storage/emulated/0/ROMs/wii/kart.iso");
    EXPECT_TRUE(build(e, c, pad, cat()).views.empty());
    writeFile(e.root + kWiiGs + "/RMC.ini", "[Core]\nSIDevice0 = 0\n");
    EXPECT_TRUE(build(e, c, pad, cat()).views.empty());
    writeFile(e.root + kWiiGs + "/RMCE01.ini", "[Core]\nSIDevice0 = 6\n");
    const MapResult r = build(e, c, pad, cat());
    ASSERT_EQ(1u, r.views.size());
    EXPECT_EQ("GameCube pad", r.views[0].title);
    EXPECT_EQ("gamecube", r.views[0].drawing);
    bool found = false;
    for (const auto& row : r.views[0].rows)
        if (row.consoleId == "btn-l") { found = true; EXPECT_EQ("L2", rowKeys(row, pad)); }
    EXPECT_TRUE(found);
    // Plugged in, but bound to nothing: no view.
    writeFile(e.root + kWiiCfg + "/GCPadNew.ini", "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\n");
    EXPECT_TRUE(build(e, c, pad, cat()).views.empty());
}

// Wii or GameCube by the disc's header, whatever the folder; then the system's name.
TEST(ButtonMapDolphin, DiscMagic) {
    nanotest::TempDir t("bmapdisc");
    ReaderEnv e;
    e.root = realDir(t);
    writeFile(e.root + "/data/media/0/ROMs/gc/a.iso", discImage("RSBE01", 1, true));
    DolphinDisc d = dolphinDisc(e, "/storage/emulated/0/ROMs/gc/a.iso", "gc");
    EXPECT_TRUE(d.isWii);
    EXPECT_EQ("RSBE01", d.id6);
    EXPECT_EQ(1, d.rev);
    writeFile(e.root + "/data/media/0/ROMs/wii/b.iso", discImage("GALE01", 2, false));
    d = dolphinDisc(e, "/storage/emulated/0/ROMs/wii/b.iso", "wii");
    EXPECT_TRUE(d.isGc);
    EXPECT_FALSE(d.isWii);
    EXPECT_EQ(2, d.rev);
    writeFile(e.root + "/data/media/0/ROMs/wii/c.rvz", discImage("SOUE01", 2, true, 0x58, std::string("RVZ\x01", 4)));
    d = dolphinDisc(e, "/storage/emulated/0/ROMs/wii/c.rvz", "gc");
    EXPECT_TRUE(d.isWii);
    EXPECT_EQ("SOUE01", d.id6);
    writeFile(e.root + "/data/media/0/ROMs/wii/d.wbfs", discImage("SMNE01", 1, true, 0x200, "WBFS"));
    d = dolphinDisc(e, "/storage/emulated/0/ROMs/wii/d.wbfs", "gc");
    EXPECT_TRUE(d.isWii);
    EXPECT_EQ("SMNE01", d.id6);
    writeFile(e.root + "/data/media/0/ROMs/gc/e.ciso", discImage("GZLE01", 0, false, 0x8000, "CISO"));
    d = dolphinDisc(e, "/storage/emulated/0/ROMs/gc/e.ciso", "wii");
    EXPECT_TRUE(d.isGc);
    EXPECT_EQ("GZLE01", d.id6);
    // GCZ: the header in the first block, stored, or zlib.
    auto gcz = [](const std::string& disc, bool stored) {
        std::string block = disc;
        block.resize(0x4000, '\0');
        std::string z = block;
        if (!stored) {
            uLongf n = compressBound(block.size());
            z.resize(n);
            compress2((Bytef*)&z[0], &n, (const Bytef*)block.data(), block.size(), 9);
            z.resize(n);
        }
        auto le = [](uint64_t v, int n) {
            std::string o;
            for (int i = 0; i < n; i++) o += (char)(v >> (8 * i) & 0xFF);
            return o;
        };
        std::string img = std::string("\x01\xC0\x0B\xB1", 4) + le(1, 4) + le(z.size() * 2, 8) + le(0x8000, 8) +
                          le(0x4000, 4) + le(2, 4);
        img += le(stored ? (1ull << 63) : 0, 8) + le((stored ? (1ull << 63) : 0) | z.size(), 8) + le(0, 4) + le(0, 4);
        return img + z + z;
    };
    writeFile(e.root + "/data/media/0/ROMs/wii/g.gcz", gcz(discImage("RMCE01", 0, true), false));
    d = dolphinDisc(e, "/storage/emulated/0/ROMs/wii/g.gcz", "gc");
    EXPECT_TRUE(d.isWii);
    EXPECT_EQ("RMCE01", d.id6);
    writeFile(e.root + "/data/media/0/ROMs/gc/h.gcz", gcz(discImage("GFZE01", 0, false), true));
    d = dolphinDisc(e, "/storage/emulated/0/ROMs/gc/h.gcz", "wii");
    EXPECT_TRUE(d.isGc);
    EXPECT_EQ("GFZE01", d.id6);
    // A broken GCZ: by the system's name.
    writeFile(e.root + "/data/media/0/ROMs/wii/i.gcz", std::string("\x01\xC0\x0B\xB1", 4) + std::string(0x40, '\xFF'));
    d = dolphinDisc(e, "/storage/emulated/0/ROMs/wii/i.gcz", "wii");
    EXPECT_TRUE(d.isWii);
    EXPECT_TRUE(d.id6.empty());
    // An .m3u (a menu's focus): its first disc, beside it.
    writeFile(e.root + "/data/media/0/ROMs/wii/Galaxy (Disc 1).iso", discImage("RMGE01", 0, true));
    writeFile(e.root + "/data/media/0/ROMs/wii/Galaxy.m3u", "\xEF\xBB\xBF# discs\r\n\r\nGalaxy (Disc 1).iso\r\nGalaxy (Disc 2).iso\r\n");
    d = dolphinDisc(e, "/storage/emulated/0/ROMs/wii/Galaxy.m3u", "gc");
    EXPECT_TRUE(d.isWii);
    EXPECT_EQ("RMGE01", d.id6);
    writeFile(e.root + "/data/media/0/ROMs/x/f.wad", std::string(0x100, 'x'));
    EXPECT_TRUE(dolphinDisc(e, "/storage/emulated/0/ROMs/x/f.wad", "gc").isWii);
    EXPECT_TRUE(dolphinDisc(e, "", "wiiware").isWii);
    EXPECT_TRUE(dolphinDisc(e, "", "gc").isGc);
    EXPECT_EQ((std::vector<std::string>{"R.ini", "RMG.ini", "RMGE01.ini", "RMGE01r1.ini"}),
              dolphinGameInis(DolphinDisc{"RMGE01", 1, true, false}));
    EXPECT_TRUE(dolphinGameInis(DolphinDisc()).empty());
}

// The expression forms the shipped profiles use, one each.
TEST(ButtonMapDolphin, ExpressionForms) {
    EmuBind b;
    dolphinExpression("@(Select+Start)", &b);
    ASSERT_EQ(1u, b.combos.size());
    EXPECT_EQ(Input::key(109), b.combos[0][0].any[0]);
    EXPECT_EQ(Input::key(108), b.combos[0][1].any[0]);
    EXPECT_TRUE(b.note.empty());
    b = EmuBind();
    dolphinExpression("`Axis 14-` & `Button R1`", &b);   // X & M: "M + X"
    ASSERT_EQ(1u, b.combos.size());
    EXPECT_EQ(Input::key(103), b.combos[0][0].any[0]);
    EXPECT_EQ(Input::axis(14, -1), b.combos[0][1].any[0]);
    b = EmuBind();
    dolphinExpression("`Axis 16-` & !`Axis 17+`", &b);   // X & !G: the guard left out
    EXPECT_EQ(std::vector<Input>{Input::axis(16, -1)}, b.in);
    EXPECT_TRUE(b.combos.empty());
    b = EmuBind();
    dolphinExpression("`Axis 14-` & !(`Button R1` | toggle(`Button B`))", &b);
    EXPECT_EQ(std::vector<Input>{Input::axis(14, -1)}, b.in);
    b = EmuBind();
    dolphinExpression("`Axis 1-` & toggle(`Button L3`)", &b);   // "T (toggle) + X"
    ASSERT_EQ(1u, b.combos.size());
    EXPECT_TRUE(b.combos[0][0].toggle);
    EXPECT_EQ(Input::key(106), b.combos[0][0].any[0]);
    EXPECT_EQ(Input::axis(1, -1), b.combos[0][1].any[0]);
    b = EmuBind();
    dolphinExpression("!`Axis 17+`", &b);   // !X alone
    EXPECT_EQ(std::vector<Input>{Input::axis(17, 1)}, b.in);
    EXPECT_EQ("Shown while %s held", b.keysFormat);
    b = EmuBind();
    dolphinExpression("(`Axis 14+` & !`Button L1`) | `Button R1`", &b);
    EXPECT_EQ((std::vector<Input>{Input::axis(14, 1), Input::key(103)}), b.in);
    b = EmuBind();
    dolphinExpression("`Axis 17+`&`Axis 23+`", &b);   // one trigger's two axes: unchanged
    EXPECT_EQ(std::vector<Input>{Input::axis(17, 1)}, b.in);
    EXPECT_TRUE(b.combos.empty());
    // Anything else stays as written.
    for (const char* e : {"`Button A` ^ `Button B`", "sin(`Axis 0+`)", "`Button A` * 2", "!(`A` | `B`)",
                          "(`Button A` | `Button B`) & `Button R1`", "`Button A` &", "toggle(`A` | `B`)"}) {
        b = EmuBind();
        dolphinExpression(e, &b);
        EXPECT_EQ("advanced", b.note) << e;
    }
}

// Every expression of every shipped profile is one of those forms (none falls back to "advanced").
TEST(ButtonMapDolphin, EveryShippedProfileParses) {
    int n = 0;
    for (const char* stem : {"nunchuk", "sideways", "classic", "nsmb_wii", "mario_galaxy", "twilight_princess",
                             "skyward_sword", "metroid_prime_3", "metroid_other_m", "gestures", "nunchuk_plus",
                             "sluggers", "super_paper_mario", "party", "racer", "nunchuk_tilt", "classic_no_pointer",
                             "prime_trilogy", "excite_truck", "prostreet", "co_star"}) {
        const std::string text = wiiProfile(stem);
        ASSERT_FALSE(text.empty()) << stem;
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            const size_t eq = line.find(" = ");
            if (eq == std::string::npos || line[0] == '#') continue;
            const std::string key = line.substr(0, eq), v = line.substr(eq + 3);
            if (key == "Device" || key == "Extension" || key.find("Options/") == 0 || v == "True" || v == "False" ||
                isdigit((unsigned char)v[0]) || v == "+1")
                continue;
            // The Co-Star's hiding expression has a variable, and is players 2-4's: shown as written, never
            // on player 1's map.
            if (v.find("$joined") != std::string::npos) {
                EXPECT_STREQ("co_star", stem);
                continue;
            }
            EmuBind b;
            dolphinExpression(v, &b);
            EXPECT_NE("advanced", b.note) << stem << ": " << line;
            EXPECT_TRUE(!b.in.empty() || !b.combos.empty()) << stem << ": " << line;
            n++;
        }
    }
    EXPECT_GT(n, 440);
}

// Wii Remote motion bound to the handheld's own sensors (Dolphin's Android default): one row, greyed
// on a handheld with no motion sensor (the Cube).
TEST(ButtonMapDolphin, WiiMotionSensorRow) {
    nanotest::TempDir t("bmapwii");
    std::string s = slurp(nanotest::fixture("dolphinwii/owner/WiimoteNew.ini"));
    s.insert(s.find("Extension = Nunchuk"), "Buttons/A = `Button A`\n");
    PadModel pad = cube(true);
    MapResult r = build(wiiEnv(t, s), game("dolphin", "wii"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    const Row* motion = rowNamed(r, "Motion");
    ASSERT_NE(nullptr, motion);
    EXPECT_TRUE(motion->dim);
    EXPECT_EQ("Needs a motion sensor", rowKeys(*motion, pad));
    pad.motionSensor = true;
    r = build(wiiEnv(t, s), game("dolphin", "wii"), pad, cat());
    motion = rowNamed(r, "Motion");
    ASSERT_NE(nullptr, motion);
    EXPECT_FALSE(motion->dim);
    EXPECT_EQ("Motion sensor", rowKeys(*motion, pad));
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

// Azahar 2127.0 on: the binds are in config/config.ini of its user folder (CITRA_DIRECTORY), one host input
// for each 3DS button. azahar/v2127 is 2127.1.1's own default config.ini (default_ini.h) after Auto-map on the
// Xbox pad, Thimsy's trigger pins (ZL/ZR on the axes) and its F-key hotkeys; its SharedPreferences still hold
// 2126's old entries, which 2127 no longer reads (InputMapping_Migrated).
TEST(ButtonMapAzahar, Config2127IniIsRead) {
    const Context c = game("azahar", "n3ds");
    for (const bool viaGammapad : {true, false}) {
        const PadModel pad = cube(viaGammapad);
        const MapResult r = build(env("azahar/v2127", viaGammapad ? gammapadDev() : cubeDev()), c, pad, cat());
        EXPECT_EQ(Source::kConfig, r.source);
        auto m = rows(r, pad);
        EXPECT_EQ("A", m["btn-a"]);
        EXPECT_EQ("B", m["btn-b"]);
        EXPECT_EQ("X", m["btn-x"]);
        EXPECT_EQ("Left stick", m["stick-l"]);
        EXPECT_EQ("L2", m["btn-zl"]);   // the axis, not 2126's key 104 left in the preferences
        EXPECT_EQ("R2", m["btn-zr"]);
        EXPECT_NE("L2", m["btn-l"]);
    }
}

// A ZL still on key 104 in config.ini (Auto-map before Nano's trigger pins ran) shows as that key; an
// axis with direction -1 is the axis pulled the other way. An axis with no direction, or one other than
// 1 / -1, presses nothing in Azahar (InputMappingManager.register) and is not shown. A hand-made binding
// with both a code and an axis presses on either. Only [Controls] is read: Azahar's reader would take a
// key from any section, but it always writes them there, so this is a deliberate difference that only
// a hand-edited file shows.
TEST(ButtonMapAzahar, Config2127KeyAndAxisDirections) {
    nanotest::TempDir t("bmapaz2127");
    const std::string root = realDir(t);
    writeFile(root + "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml",
              "<map>\n    <string name=\"CITRA_DIRECTORY\">content://com.android.externalstorage.documents/tree/"
              "primary%3Aazahar</string>\n</map>\n");
    writeFile(root + "/data/media/0/azahar/config/config.ini",
              "[Controls]\nbutton_a = engine:gamepad,code:97\nbutton_zl = engine:gamepad,code:104\n"
              "button_zr = engine:gamepad,axis:18,threshold:0.5\ncirclepad_up = junk\n"
              "button_l = engine:gamepad,axis:17,threshold:0.5,direction:2\n"
              "button_r = engine:gamepad,code:103,axis:18,threshold:0.5,direction:1\n"
              "cstick_up = engine:gamepad,axis:14,direction:-1\n"
              "button_x = engine:keyboard,code:100\n[Core]\nbutton_y = engine:gamepad,code:99\n");
    ReaderEnv e;
    e.root = root;
    e.dev = gammapadDev();
    const ReadResult rr = readAzahar(e, game("azahar", "n3ds"));
    EXPECT_EQ(Source::kConfig, rr.source);
    auto has = [&](const char* id, const Input& in) {
        for (const auto& b : rr.binds)
            if (b.id == id) return std::find(b.in.begin(), b.in.end(), in) != b.in.end();
        return false;
    };
    EXPECT_TRUE(has("btn-a", Input::key(97)));
    EXPECT_TRUE(has("btn-zl", Input::key(104)));
    auto bound = [&](const char* id) {
        for (const auto& b : rr.binds)
            if (b.id == id) return !b.in.empty();
        return false;
    };
    EXPECT_FALSE(bound("btn-zr"));                    // no direction: Azahar ignores it
    EXPECT_FALSE(bound("btn-l"));                     // direction 2: never matches a pushed axis
    EXPECT_TRUE(has("btn-r", Input::key(103)));       // code and axis: both press it
    EXPECT_TRUE(has("btn-r", Input::axis(18, 1)));
    EXPECT_TRUE(has("stick-r:up", Input::axis(14, -1)));
    EXPECT_FALSE(has("btn-x", Input::key(100)));      // not a gamepad binding
    EXPECT_FALSE(has("btn-y", Input::key(99)));       // not in [Controls] (deliberate, see above)
}

// config.ini as Azahar re-saves it after Auto-map on the Xbox pad (ini4j's "key = value", every unset
// key as "key = " with a trailing space, blank lines gone): read the same as the hand-shaped files. ZL/ZR
// are still on keys 104/105 here (Nano's trigger pins have not run yet).
TEST(ButtonMapAzahar, Config2127AsAzaharResavesIt) {
    nanotest::TempDir t("bmapaz2127r");
    const std::string root = realDir(t);
    writeFile(root + "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml",
              "<map>\n    <string name=\"CITRA_DIRECTORY\">content://com.android.externalstorage.documents/tree/"
              "primary%3Aazahar</string>\n    <boolean name=\"InputMapping_Migrated\" value=\"true\" />\n</map>\n");
    writeFile(root + "/data/media/0/azahar/config/config.ini",
              slurp(nanotest::fixture("azahar/config-2127.1.1-automap-resaved.ini")));
    ReaderEnv e;
    e.root = root;
    e.dev = cubeDev();
    const ReadResult rr = readAzahar(e, game("azahar", "n3ds"));
    EXPECT_EQ(Source::kConfig, rr.source);
    auto has = [&](const char* id, const Input& in) {
        for (const auto& b : rr.binds)
            if (b.id == id) return std::find(b.in.begin(), b.in.end(), in) != b.in.end();
        return false;
    };
    EXPECT_TRUE(has("btn-a", Input::key(97)));
    EXPECT_TRUE(has("btn-zl", Input::key(104)));
    EXPECT_TRUE(has("btn-zr", Input::key(105)));
    EXPECT_TRUE(has("stick-l:up", Input::axis(1, -1)));
    EXPECT_TRUE(has("stick-r:right", Input::axis(11, 1)));
    for (const auto& b : rr.binds)
        if (b.id == "btn-home") EXPECT_TRUE(b.in.empty());   // "button_home = ": unbound
}

// 2127 has run (InputMapping_Migrated) and nothing is bound in config.ini (2127.1.1's default file): not
// mapped, even with 2126's old entries left in the preferences. Before 2127's first run (no
// InputMapping_Migrated), the preferences are still what it will take over.
TEST(ButtonMapAzahar, Config2127NothingBoundAndBeforeTheFirstRun) {
    nanotest::TempDir t("bmapaz2127n");
    const std::string root = realDir(t);
    const std::string prefs = root + "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml";
    const std::string dir = "    <string name=\"CITRA_DIRECTORY\">content://com.android.externalstorage.documents/tree/"
                            "primary%3Aazahar</string>\n";
    writeFile(root + "/data/media/0/azahar/config/config.ini", slurp(nanotest::fixture("azahar/config-2127.1.1-default.ini")));
    writeFile(prefs, "<map>\n" + dir + "    <boolean name=\"InputMapping_Migrated\" value=\"true\" />\n"
                     "    <int name=\"InputMapping_HostAxis_97\" value=\"700\" />\n</map>\n");
    ReaderEnv e;
    e.root = root;
    e.dev = cubeDev();
    const PadModel pad = cube();
    MapResult r = build(e, game("azahar", "n3ds"), pad, cat());
    EXPECT_EQ(Source::kNotMapped, r.source);
    EXPECT_EQ("Azahar > Settings > Controls > Auto-map", r.notMappedWhere);
    writeFile(prefs, "<map>\n" + dir + "    <int name=\"InputMapping_HostAxis_97\" value=\"700\" />\n</map>\n");
    r = build(e, game("azahar", "n3ds"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_EQ("A", rows(r, pad)["btn-a"]);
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
    // dslayout53-8: L3 swaps the screens, R3 goes to the next screen profile.
    EXPECT_EQ("L3", hotkeys(r)["Swap screens"]);
    EXPECT_EQ("R3", hotkeys(r)["Next screen layout"]);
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

// The name M64Plus FZ gives a game's settings: the MD5 of its big-endian bytes, in capitals.
static std::string m64Md5(const std::string& z64) {
    nanodigest::Digest d(EVP_md5());
    d.update(z64.data(), z64.size());
    return nanodigest::toHex(d.finish(), true);
}

TEST(ButtonMapM64, PerGameProfileByRomMd5) {
    nanotest::TempDir t("bmapm64");
    const std::string r = realDir(t);
    const std::string rom = "N64 ROM BYTES\n";
    writeFile(r + "/data/media/0/ROMs/n64/Game.z64", rom);
    const std::string hex = m64Md5(rom);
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

// The settings are found whatever byte order the game's file has: a .v64 has its byte pairs swapped, an .n64
// its words.
TEST(ButtonMapM64, PerGameProfileInEveryByteOrder) {
    nanotest::TempDir t("bmapm64order");
    const std::string r = realDir(t);
    std::string z64 = "\x80\x37\x12\x40";
    for (int i = 0; i < 70000; i++) z64 += (char)(i % 251);   // past one read of 64 KiB, whole words
    std::string v64 = z64, n64 = z64;
    for (size_t i = 0; i + 3 < z64.size(); i += 4) {
        v64[i] = z64[i + 1]; v64[i + 1] = z64[i]; v64[i + 2] = z64[i + 3]; v64[i + 3] = z64[i + 2];
        for (size_t k = 0; k < 4; k++) n64[i + k] = z64[i + 3 - k];
    }
    writeFile(r + "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/" + m64Md5(z64) + "_preferences.xml",
              "<map>\n    <string name=\"controllerProfile1Game\">Xbox</string>\n</map>\n");
    ReaderEnv e;
    e.root = r;
    for (const auto& f : {std::make_pair("Game.z64", z64), std::make_pair("Game.v64", v64), std::make_pair("Game.n64", n64)}) {
        writeFile(r + "/data/media/0/ROMs/n64/" + f.first, f.second);
        const Context c = game("mupen64plus-fz", "n64", "", std::string("/storage/emulated/0/ROMs/n64/") + f.first);
        EXPECT_EQ("Game profile: Xbox", readM64PlusFz(e, c).notes.at(0)) << f.first;
    }
}

// Reading a whole game from a card holds the menu: it is not read while no game has settings of its own, and
// once at most while the file stays as it is. Told by a file whose bytes change under the same size and time.
TEST(ButtonMapM64, TheGameIsReadOnlyWhenItsMd5IsNeeded) {
    nanotest::TempDir t("bmapm64once");
    const std::string r = realDir(t);
    const std::string rom = r + "/data/media/0/ROMs/n64/Once.z64";
    const auto put = [&](const std::string& bytes, long mtime) {
        writeFile(rom, bytes);
        const struct timespec at[2] = {{mtime, 0}, {mtime, 0}};
        EXPECT_EQ(0, utimensat(AT_FDCWD, rom.c_str(), at, 0));
    };
    const std::string prefs = r + "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/";
    writeFile(prefs + "org.mupen64plusae.v3.fzurita_preferences.xml", "<map/>\n");   // the app's own, no game's
    ReaderEnv e;
    e.root = r;
    const Context c = game("mupen64plus-fz", "n64", "", "/storage/emulated/0/ROMs/n64/Once.z64");
    const auto note = [&] { return readM64PlusFz(e, c).notes.at(0); };
    put("GAME AAA", 1000);
    EXPECT_EQ("Profile: Android Gamepad", note());
    put("GAME BBB", 1000);
    writeFile(prefs + m64Md5("GAME BBB") + "_preferences.xml",
              "<map>\n    <string name=\"controllerProfile1Game\">Xbox</string>\n</map>\n");
    EXPECT_EQ("Game profile: Xbox", note());               // AAA was never read
    put("GAME CCC", 1000);
    EXPECT_EQ("Game profile: Xbox", note());               // BBB's MD5 is kept
    put("GAME CCC", 2000);
    EXPECT_EQ("Profile: Android Gamepad", note());         // a changed file is read again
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

// ---- Joey64 (joeyfix52-2) ----

TEST(ButtonMapJoey64, SeededByPositionAndItsHotkeys) {
    const PadModel pad = cube();
    MapResult r = build(env("joey64/seeded"), game("joey64", "n64"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_EQ("Joey64", r.emulatorName);
    auto m = rows(r, pad);
    EXPECT_EQ("B", m["btn-a"]);        // k96: the bottom button, printed B on the Cube
    EXPECT_EQ("Y", m["btn-b"]);        // k99: the left button
    EXPECT_EQ("L2", m["btn-z"]);
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("Right stick Up", m["c-up"]);
    EXPECT_EQ("Left stick", m["stick-l"]);
    // F2, F4, F6 and F8 are keyboard keys Thimsy's hotkeys press: not rows of the map. The rest are.
    auto h = hotkeys(r);
    EXPECT_EQ(h.end(), h.find("Save state"));
    EXPECT_EQ(h.end(), h.find("Quit game"));
    EXPECT_EQ(h.end(), h.find("Rewind"));   // off until Rewind is turned on in Joey64
    EXPECT_NE(h.end(), h.find("Next state slot"));
}

TEST(ButtonMapJoey64, CustomExtraInputsStickAndGameOverride) {
    const PadModel pad = cube();
    ReadResult rr = readJoey64(env("joey64/custom"), game("joey64", "n64"));
    ASSERT_NE(nullptr, bind(rr, "btn-a"));
    EXPECT_EQ(Input::key(97), bind(rr, "btn-a")->in.at(0));
    EXPECT_EQ(Input::key(100), bind(rr, "btn-a")->in.at(1));   // an extra input
    EXPECT_EQ(Input::axis(18, 1), bind(rr, "btn-z")->in.at(0));
    EXPECT_EQ(Input::axis(aaxis::kZ, -1), bind(rr, "stick-l:left")->in.at(0));   // RightStick
    EXPECT_EQ(Input::axis(aaxis::kRZ, 1), bind(rr, "stick-l:down")->in.at(0));
    EXPECT_EQ(Input::key(akey::kMode), rr.hotkeys.at(0).chord.at(0));            // the hotkey button
    // A game's own row replaces All games' for that row only.
    rr = readJoey64(env("joey64/custom"), game("joey64", "n64", "", "/storage/emulated/0/ROMs/n64/Mario64.z64"));
    EXPECT_EQ(Input::key(106), bind(rr, "btn-b")->in.at(0));
    EXPECT_EQ(Input::key(97), bind(rr, "btn-a")->in.at(0));   // not in the game's own list
    EXPECT_EQ("Game override: Mario64", rr.notes.at(0));
}

TEST(ButtonMapJoey64, NoControllerOrAnotherPadIsNotMapped) {
    EXPECT_EQ(Source::kNotMapped, readJoey64(env("joey64/none"), game("joey64", "n64")).source);
    const ReadResult o = readJoey64(env("joey64/otherpad"), game("joey64", "n64"));
    EXPECT_EQ(Source::kNotMapped, o.source);
    EXPECT_EQ("Joey64 > Controls > Player 1", o.notMappedWhere);
}

TEST(ButtonMapJoey64, NeverUsedShowsItsDefaults) {
    // A pad Joey64 does not know (here gammapad's virtual pad): its Auto map's position rule.
    nanotest::TempDir t("bmapjoey");
    ReaderEnv e;
    e.root = realDir(t);
    e.dev = gammapadDev();
    const ReadResult rr = readJoey64(e, game("joey64", "n64"));
    EXPECT_EQ(Source::kDefaults, rr.source);
    EXPECT_EQ(Input::key(96), bind(rr, "btn-a")->in.at(0));
    EXPECT_EQ(Input::key(akey::kSelect), rr.hotkeys.at(0).chord.at(0));
    // Joey64 is a known emulator for its package: the overlay has a reader, not "No reader for".
    EXPECT_NE(Source::kUnknown, build(e, game("joey64", "n64"), cube(), cat()).source);
}

TEST(ButtonMapJoey64, AnUnreadableControlsFileIsNotShownAsTheDefaults) {
    // Review 52: all.json caught mid-write or garbled is the player's map unread, not a first run.
    nanotest::TempDir t("bmapjoeybad");
    ReaderEnv e;
    e.root = realDir(t);
    e.dev = gammapadDev();
    writeFile(e.root + "/data/data/com.joeysretro.joey64/files/controls/all.json", R"({"version":1,"players":[{"dev)");
    const ReadResult rr = readJoey64(e, game("joey64", "n64"));
    EXPECT_EQ(Source::kUnknown, rr.source);
    EXPECT_EQ(nullptr, bind(rr, "btn-a"));
    ASSERT_FALSE(rr.notes.empty());
    EXPECT_EQ("Joey64's controls file could not be read", rr.notes.at(0));
}

TEST(ButtonMapJoey64, ALongGameNameIsCutAsJoey64CutsIt) {
    // review52: ControlsStore.safe keeps 150 characters as Kotlin counts them (UTF-16), not 150 bytes, and
    // never half a character: 140 ASCII then 15 Japanese ones (3 bytes each) keep the first 10 of those.
    nanotest::TempDir t("bmapjoeyname");
    ReaderEnv e;
    e.root = realDir(t);
    e.dev = cubeDev();
    const std::string dir = e.root + "/data/data/com.joeysretro.joey64/files/controls/";
    writeFile(dir + "all.json", R"({"version":1,"players":[{"device":{"kind":"builtin"},"buttons":{"A":"k97","B":"k99"}}]})");
    std::string kana;
    for (int i = 0; i < 15; i++) kana += "\xE3\x83\x9E";   // U+30DE
    const std::string stem = std::string(140, 'a') + kana;
    std::string kept = std::string(140, 'a');
    for (int i = 0; i < 10; i++) kept += "\xE3\x83\x9E";
    writeFile(dir + "games/" + kept + ".json", R"({"version":1,"players":[{"buttons":{"B":"k106"}}]})");
    const ReadResult rr = readJoey64(e, game("joey64", "n64", "", "/storage/emulated/0/ROMs/n64/" + stem + ".z64"));
    ASSERT_NE(nullptr, bind(rr, "btn-b"));
    EXPECT_EQ(Input::key(106), bind(rr, "btn-b")->in.at(0));
    ASSERT_FALSE(rr.notes.empty());
    EXPECT_EQ("Game override: " + kept, rr.notes.at(0));
}

TEST(ButtonMapJoey64, NeverUsedOnTheCubesPadClaimsNothing) {
    // review52: Joey64 knows the Cube's own pad (as the RG477M) and its first-run Auto map puts N64 A on
    // the right button, not the position rule: with no all.json nothing is claimed, the hint says where.
    nanotest::TempDir t("bmapjoeycube");
    ReaderEnv e;
    e.root = realDir(t);
    e.dev = cubeDev();
    const ReadResult rr = readJoey64(e, game("joey64", "n64"));
    EXPECT_EQ(Source::kNotMapped, rr.source);
    EXPECT_EQ("Joey64 > Controls > Player 1", rr.notMappedWhere);
    EXPECT_EQ(nullptr, bind(rr, "btn-a"));
    EXPECT_EQ(Input::key(akey::kSelect), rr.hotkeys.at(0).chord.at(0));   // its hotkeys are still shown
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

// ---- YabaSanshiro 2 (bmapyaba53) ----

namespace {

const char kYabaKeymapPath[] = "/data/media/0/Android/data/org.devmiyax.yabasanshioro2/files/yabause/keymap_v2.json";
// The owner's keymap_v2.json with some keys changed (key -> its value as JSON text).
std::string yabaKeymap(const std::map<std::string, std::string>& change) {
    std::map<std::string, std::string> v = {
        {"BUTTON_UP", "-2147450864"}, {"BUTTON_DOWN", "-2147483632"}, {"BUTTON_LEFT", "-2147450865"},
        {"BUTTON_RIGHT", "-2147483633"}, {"BUTTON_LEFT_TRIGGER", "-2147483631"}, {"BUTTON_RIGHT_TRIGGER", "-2147483630"},
        {"BUTTON_START", "108"}, {"BUTTON_A", "96"}, {"BUTTON_B", "97"}, {"BUTTON_C", "103"}, {"BUTTON_X", "99"},
        {"BUTTON_Y", "100"}, {"BUTTON_Z", "102"}, {"PERANALOG_AXIS_X", "-1879048192"}, {"PERANALOG_AXIS_Y", "-1879048191"},
        {"PERANALOG_AXIS_LTRIGGER", "104"}, {"PERANALOG_AXIS_RTRIGGER", "105"}, {"MENU", "109"}};
    for (const auto& kv : change) {
        if (kv.second.empty()) v.erase(kv.first);
        else v[kv.first] = kv.second;
    }
    std::string s = "{";
    for (const auto& kv : v) s += (s.size() > 1 ? "," : "") + ("\"" + kv.first + "\":" + kv.second);
    return s + ",\"IS_LTRIGGER_ANALOG\":false,\"IS_RTRIGGER_ANALOG\":false}";
}

ReaderEnv yabaEnv(const nanotest::TempDir& t, const std::string* text, DeviceId d = cubeDev()) {
    ReaderEnv e;
    e.root = realDir(t);
    e.dev = d;
    if (text) writeFile(e.root + kYabaKeymapPath, *text);
    return e;
}

Context yabaGame() { return game("yabasanshiro2", "saturn"); }

bool hasInput(const ReadResult& r, const std::string& id, const Input& in) {
    const EmuBind* b = bind(r, id);
    return b && std::find(b->in.begin(), b->in.end(), in) != b->in.end();
}

}  // namespace

// The owner's file from the Cube (2026-12-15: the Saturn buttons by position, as Beetle Saturn has them).
TEST(ButtonMapYabaSanshiro2, OwnersBeetleLayout) {
    const PadModel pad = cube();
    const MapResult r = build(env("yaba2/owner"), yabaGame(), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_EQ("YabaSanshiro 2", r.emulatorName);
    EXPECT_EQ("saturn", r.console);
    EXPECT_EQ("Saturn", r.consoleName);
    EXPECT_EQ("saturn", r.drawing);
    EXPECT_EQ((std::vector<std::string>{"3D pad mode not shown"}), r.notes);
    auto m = rows(r, pad);
    EXPECT_EQ("B", m["btn-a"]);       // 96: the bottom button, printed B on the Cube
    EXPECT_EQ("A", m["btn-b"]);       // 97: the right one
    EXPECT_EQ("R1", m["btn-c"]);
    EXPECT_EQ("Y", m["btn-x"]);       // 99: the left one
    EXPECT_EQ("X", m["btn-y"]);       // 100: the top one
    EXPECT_EQ("L1", m["btn-z"]);
    EXPECT_EQ("L2", m["btn-l"]);      // the trigger's axis and its key (PERANALOG_AXIS_LTRIGGER 104)
    EXPECT_EQ("R2", m["btn-r"]);
    EXPECT_EQ("Start", m["btn-start"]);
    EXPECT_EQ("D-pad", m["dpad"]);    // the hat, each way
    const ReadResult rr = readEmulator(env("yaba2/owner"), yabaGame(), cat());
    EXPECT_TRUE(hasInput(rr, "dpad-up", Input::axis(aaxis::kHatY, -1)));
    EXPECT_TRUE(hasInput(rr, "dpad-down", Input::axis(aaxis::kHatY, 1)));
    EXPECT_TRUE(hasInput(rr, "dpad-left", Input::axis(aaxis::kHatX, -1)));
    EXPECT_TRUE(hasInput(rr, "dpad-right", Input::axis(aaxis::kHatX, 1)));
    EXPECT_TRUE(hasInput(rr, "btn-l", Input::axis(aaxis::kLTrigger, 1)));
    EXPECT_TRUE(hasInput(rr, "btn-l", Input::key(akey::kL2)));
    EXPECT_TRUE(hasInput(rr, "btn-r", Input::axis(aaxis::kRTrigger, 1)));
    EXPECT_TRUE(hasInput(rr, "btn-r", Input::key(akey::kR2)));
    // MENU on Select, and Start + X + Y + Z (the app's own chord) as the Saturn buttons sit.
    auto h = hotkeys(r);
    EXPECT_EQ("Select / Start + Y + X + L1", h["YabaSanshiro 2 menu"]);
    // F2, F4, F6 and F8 are Thimsy's hotkeys (the profile's chord rows), not the reader's.
    EXPECT_EQ(1u, h.size());
}

// The same file with gammapad on: the face buttons by position, ABXY Swap or not (controller position rule).
TEST(ButtonMapYabaSanshiro2, ByPositionThroughGammapad) {
    for (bool swap : {false, true}) {
        SCOPED_TRACE(swap ? "swap" : "no swap");
        const PadModel pad = cube(true, swap);
        const MapResult r = build(env("yaba2/owner", gammapadDev()), yabaGame(), pad, cat());
        const auto keys = rows(r, pad);
        for (const char* id : {"btn-a", "btn-b", "btn-x", "btn-y", "btn-z"}) EXPECT_EQ(1u, keys.count(id)) << id;
        for (const auto& row : r.rows) {
            if (row.consoleId == "btn-a") EXPECT_EQ((std::vector<Phys>{swap ? Phys::East : Phys::South}), row.phys);
            if (row.consoleId == "btn-b") EXPECT_EQ((std::vector<Phys>{swap ? Phys::South : Phys::East}), row.phys);
            if (row.consoleId == "btn-x") EXPECT_EQ((std::vector<Phys>{swap ? Phys::North : Phys::West}), row.phys);
            if (row.consoleId == "btn-y") EXPECT_EQ((std::vector<Phys>{swap ? Phys::West : Phys::North}), row.phys);
            if (row.consoleId == "btn-z") EXPECT_EQ((std::vector<Phys>{Phys::L1}), row.phys);
        }
    }
}

// An earlier layout (the file before the owner's change): read as it stands.
TEST(ButtonMapYabaSanshiro2, EarlierLayout) {
    const PadModel pad = cube();
    const MapResult r = build(env("yaba2/earlier"), yabaGame(), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("Y", m["btn-a"]);    // 99
    EXPECT_EQ("B", m["btn-b"]);    // 96
    EXPECT_EQ("A", m["btn-c"]);    // 97
    EXPECT_EQ("X", m["btn-x"]);    // 100
    EXPECT_EQ("L1", m["btn-y"]);   // 102
    EXPECT_EQ("R1", m["btn-z"]);   // 103
}

// No file yet: the defaults the app writes for the player-1 pad. gammapad's pad (045e:0b13) and the Cube's
// own get the generic Xbox text: the triggers on BRAKE and GAS, the menu on Back, which the app never
// maps (no row), and the 3D pad's trigger slots, axes, do nothing in the digital pad.
TEST(ButtonMapYabaSanshiro2, NoFileGammapadGetsGenericXbox) {
    nanotest::TempDir t("bmapyaba");
    const ReaderEnv e = yabaEnv(t, nullptr, gammapadDev());
    const ReadResult rr = readEmulator(e, yabaGame(), cat());
    EXPECT_EQ(Source::kDefaults, rr.source);
    EXPECT_EQ((std::vector<std::string>{"3D pad mode not shown"}), rr.notes);
    EXPECT_EQ((std::vector<Input>{Input::axis(aaxis::kBrake, 1)}), bind(rr, "btn-l")->in);
    EXPECT_EQ((std::vector<Input>{Input::axis(aaxis::kGas, 1)}), bind(rr, "btn-r")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonA)}), bind(rr, "btn-a")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kR1)}), bind(rr, "btn-c")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kL1)}), bind(rr, "btn-z")->in);
    ASSERT_EQ(1u, rr.hotkeys.size());   // Start + X + Y + Z only
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kStart), Input::key(akey::kButtonX), Input::key(akey::kButtonY),
                                  Input::key(akey::kL1)}),
              rr.hotkeys[0].chord);
    const MapResult r = build(e, yabaGame(), cube(true), cat());
    EXPECT_NE(Source::kUnknown, r.source);
    EXPECT_EQ("saturn", r.drawing);
    EXPECT_FALSE(r.rows.empty());
}

TEST(ButtonMapYabaSanshiro2, NoFileRg405vSwapsFaces) {
    nanotest::TempDir t("bmapyaba");
    DeviceId d;
    d.vendor = 18507;
    d.product = 4353;
    const ReadResult rr = readEmulator(yabaEnv(t, nullptr, d), yabaGame(), cat());
    EXPECT_EQ(Source::kDefaults, rr.source);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonB)}), bind(rr, "btn-a")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonA)}), bind(rr, "btn-b")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonY)}), bind(rr, "btn-x")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonX)}), bind(rr, "btn-y")->in);
    ASSERT_EQ(2u, rr.hotkeys.size());   // MENU on Select, and the chord
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kSelect)}), rr.hotkeys[0].chord);
    // The Odin's has no trigger axes; its triggers are the 3D pad slots' keys, the digital L and R.
    d.vendor = 8224;
    d.product = 274;
    const ReadResult odin = readEmulator(yabaEnv(t, nullptr, d), yabaGame(), cat());
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kL2)}), bind(odin, "btn-l")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kR2)}), bind(odin, "btn-r")->in);
}

// A file the app cannot read, or one missing a key: loadDefault(), whose hat and trigger codes carry no
// axis flag (keys to the app), and the note.
TEST(ButtonMapYabaSanshiro2, BrokenJsonAndMissingKeyGiveLoadDefault) {
    for (const std::string& text : {std::string("{\"BUTTON_UP\":"), yabaKeymap({{"MENU", ""}}),
                                    yabaKeymap({{"BUTTON_A", "true"}}), yabaKeymap({{"BUTTON_A", "\"nan\""}}),
                                    std::string()}) {
        SCOPED_TRACE(text);
        nanotest::TempDir t("bmapyaba");
        const ReadResult rr = readEmulator(yabaEnv(t, &text), yabaGame(), cat());
        EXPECT_EQ(Source::kDefaults, rr.source);
        EXPECT_EQ((std::vector<std::string>{"Settings file not readable by YabaSanshiro 2, defaults shown",
                                            "3D pad mode not shown"}),
                  rr.notes);
        EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonA)}), bind(rr, "btn-a")->in);
        EXPECT_EQ((std::vector<Input>{Input::key(akey::kR1)}), bind(rr, "btn-c")->in);
        EXPECT_EQ((std::vector<Input>{Input::key(aaxis::kHatY)}), bind(rr, "dpad-down")->in);   // KEYCODE_9
        EXPECT_TRUE(bind(rr, "dpad-up")->in.empty());       // 0x8010: no key
        // 17 is BUTTON_LEFT_TRIGGER's and then the 3D pad's L: a key code (KEYCODE_STAR) that presses L.
        EXPECT_EQ((std::vector<Input>{Input::key(aaxis::kLTrigger)}), bind(rr, "btn-l")->in);
        ASSERT_FALSE(rr.hotkeys.empty());
        EXPECT_EQ((std::vector<Input>{Input::key(akey::kSelect)}), rr.hotkeys[0].chord);
    }
}

// The app's keymap maps a code to one button: of two keys with the same code the later (in its order) wins;
// a key the text repeats is its last value (org.json); a numeric string is read as its number.
TEST(ButtonMapYabaSanshiro2, DuplicateCodeLaterKeyWins) {
    nanotest::TempDir t("bmapyaba");
    std::string text = yabaKeymap({{"BUTTON_B", "96"}, {"BUTTON_C", "\"103\""}});
    text.insert(1, "\"BUTTON_Z\":99,");   // repeated: the later 102 stands
    const ReadResult rr = readEmulator(yabaEnv(t, &text), yabaGame(), cat());
    EXPECT_EQ(Source::kConfig, rr.source);
    EXPECT_TRUE(bind(rr, "btn-a")->in.empty());
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonA)}), bind(rr, "btn-b")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kR1)}), bind(rr, "btn-c")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kL1)}), bind(rr, "btn-z")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonX)}), bind(rr, "btn-x")->in);
    // A trigger key on both its slots, the 3D pad's (later) one taking it, is still L in the digital pad.
    text = yabaKeymap({{"BUTTON_LEFT_TRIGGER", "104"}});
    const ReadResult l = readEmulator(yabaEnv(t, &text), yabaGame(), cat());
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kL2)}), bind(l, "btn-l")->in);
}

// 65535 is the app's "not set", Back (4) never reaches its keymap: unbound rows, no menu row.
TEST(ButtonMapYabaSanshiro2, Unbound65535) {
    nanotest::TempDir t("bmapyaba");
    const std::string text = yabaKeymap({{"BUTTON_A", "65535"}, {"BUTTON_C", "4"}, {"MENU", "4"},
                                         {"BUTTON_LEFT_TRIGGER", "65535"}, {"PERANALOG_AXIS_LTRIGGER", "65535"}});
    const PadModel pad = cube();
    const MapResult r = build(yabaEnv(t, &text), yabaGame(), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("—", m["btn-a"]);
    EXPECT_EQ("—", m["btn-c"]);
    EXPECT_EQ("—", m["btn-l"]);
    auto h = hotkeys(r);
    EXPECT_EQ("Start + Y + X + L1", h["YabaSanshiro 2 menu"]);
}

// Start + X + Y + Z counts keys only: with X on an axis there is no chord row.
TEST(ButtonMapYabaSanshiro2, StartXYZMenuChord) {
    nanotest::TempDir t("bmapyaba");
    std::string text = yabaKeymap({});
    ReadResult rr = readEmulator(yabaEnv(t, &text), yabaGame(), cat());
    ASSERT_EQ(2u, rr.hotkeys.size());
    EXPECT_EQ("YabaSanshiro 2 menu", rr.hotkeys[1].action);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kStart), Input::key(akey::kButtonX), Input::key(akey::kButtonY),
                                  Input::key(akey::kL1)}),
              rr.hotkeys[1].chord);
    text = yabaKeymap({{"BUTTON_X", "-2147483637"}});   // the right stick's Z axis, positive
    rr = readEmulator(yabaEnv(t, &text), yabaGame(), cat());
    ASSERT_EQ(1u, rr.hotkeys.size());
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kSelect)}), rr.hotkeys[0].chord);
    EXPECT_EQ((std::vector<Input>{Input::axis(aaxis::kZ, 1)}), bind(rr, "btn-x")->in);
}

// Numbers past int64's range clamp as org.json's getInt does (a Double's intValue), without the cast that
// would be undefined (UBSan in gammaos_nano_unit_tests): 1e30 and 1e19 are INT_MAX (not a key), -1e19 is
// INT_MIN (0x80000000, the X axis' positive half). An integer literal past 32 bits wraps (a Long's intValue).
TEST(ButtonMapYabaSanshiro2, NumbersPastInt64Clamp) {
    nanotest::TempDir t("bmapyaba");
    const std::string text = yabaKeymap({{"BUTTON_A", "1e30"}, {"BUTTON_Z", "1e19"}, {"BUTTON_C", "-1e19"},
                                         {"BUTTON_B", "4294967392"}});   // 2^32 + 96
    const ReadResult rr = readEmulator(yabaEnv(t, &text), yabaGame(), cat());
    EXPECT_EQ(Source::kConfig, rr.source);
    EXPECT_TRUE(bind(rr, "btn-a")->in.empty());
    EXPECT_TRUE(bind(rr, "btn-z")->in.empty());
    EXPECT_EQ((std::vector<Input>{Input::axis(aaxis::kX, 1)}), bind(rr, "btn-c")->in);
    EXPECT_EQ((std::vector<Input>{Input::key(akey::kButtonA)}), bind(rr, "btn-b")->in);
}

// Over the game: the context the chord resolves (the yabasanshiro2 profile, started from Nano or not)
// has a reader, the Saturn drawing and rows (it was "No reader for yabasanshiro2" in build 52).
TEST(ButtonMapYabaSanshiro2, OverTheGameHasAReader) {
    for (bool fromNano : {true, false}) {
        SCOPED_TRACE(fromNano ? "from Nano" : "outside Nano");
        ContextInputs in;
        in.where = Where::kOverGame;
        in.fgPkg = "org.devmiyax.yabasanshioro2";
        in.profiles = {{"ppsspp", {"org.ppsspp.ppsspp"}}, {"yabasanshiro2", {"org.devmiyax.yabasanshioro2"}}};
        in.launchApp = fromNano ? in.fgPkg : "org.ppsspp.ppsspp";
        in.launchSystem = fromNano ? "saturn" : "psp";
        const Context c = resolveContext(in, cat());
        ASSERT_EQ(Context::kGame, c.kind);
        EXPECT_EQ("saturn", c.systemId);
        const MapResult r = build(env("yaba2/owner"), c, cube(), cat());
        EXPECT_EQ(Source::kConfig, r.source);
        EXPECT_EQ("saturn", r.drawing);
        EXPECT_EQ("Saturn", r.consoleName);
        for (const auto& n : r.notes) EXPECT_EQ(std::string::npos, n.find("No reader")) << n;
        EXPECT_GE(r.rows.size(), 10u);
    }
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
                                 "mupen64plus-fz", "scummvm", "seedlessds", "hakux", "joey64",
                                 "yabasanshiro2"};
    for (const char* emu : kEmus) {
        const MapResult m = build(e, game(emu, defaultSystemFor(emu).empty() ? "snes" : defaultSystemFor(emu), "snes9x"), cube(), cat());
        EXPECT_NE(Source::kUnknown, m.source) << emu;
    }
    const std::string junk = std::string("\x00\xff[<map>\"\"{{{{[[[", 16) + std::string(5000, '<');
    for (const char* f : {"/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg", "/data/media/0/PSP/SYSTEM/controls.ini",
                          "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini",
                          "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml",
                          "/data/data/com.armsx2/shared_prefs/ARMSX2.xml", "/data/data/me.magnum.melondualds/files/controller_config.json",
                          "/data/data/org.mupen64plusae.v3.fzurita/files/Profiles/controller.cfg",
                          "/data/data/org.scummvm.scummvm/files/scummvm.ini", "/data/data/com.seedlessds.app/shared_prefs/keymap.xml",
                          "/data/data/com.rfandango.haku_x/files/controllers.json",
                          "/data/data/com.joeysretro.joey64/files/controls/all.json", "/data/data/com.joeysretro.joey64/files/controls/hotkeys.json",
                          "/data/media/0/Android/data/org.vita3k.emulator/files/config.yml",
                          "/data/media/0/Android/data/org.devmiyax.yabasanshioro2/files/yabause/keymap_v2.json"})
        writeFile(r + f, junk);
    for (const char* emu : kEmus)
        build(e, game(emu, defaultSystemFor(emu).empty() ? "snes" : defaultSystemFor(emu), "snes9x"), cube(), cat());
}

// ---- settings files past 1 MB, and ones that can't be read (bmapsize56) ----

namespace {

// rel's fixture copied to t (each case changes its copy); t as it is for rel "".
std::string freshRoot(const nanotest::TempDir& t, const std::string& rel) {
    const std::string r = realDir(t);
    if (!rel.empty()) copyTree(nanotest::fixture("buttonmap/" + rel), r);
    return r;
}

// path's text grown past `bytes` with what an emulator keeps in such a file and the reader passes
// over: a SharedPreferences <set> of games (as Azahar's), comment lines in an ini, cfg or yml, a JSON
// member. Nothing a reader takes changes.
void growPast(const std::string& path, size_t bytes) {
    std::string s = slurp(path);
    ASSERT_FALSE(s.empty()) << path;
    const std::string chunk(8000, 'x');
    const size_t n = bytes / chunk.size() + 1;
    const std::string ext = path.substr(path.find_last_of('.'));
    if (ext == ".xml") {
        std::string set = "    <set name=\"ThimsyTestGames\">\n";
        for (size_t i = 0; i < n; i++) set += "        <string>{&quot;title&quot;:&quot;" + chunk + "&quot;}</string>\n";
        set += "    </set>\n";
        const size_t at = s.rfind("</map>");
        ASSERT_NE(std::string::npos, at) << path;
        s.insert(at, set);
    } else if (ext == ".json") {
        const size_t at = s.find('{');
        ASSERT_NE(std::string::npos, at) << path;
        std::string member = "\"thimsyTestFiller\": [";
        for (size_t i = 0; i < n; i++) member += (i ? ",\"" : "\"") + chunk + "\"";
        s.insert(at + 1, member + "],");
    } else {
        if (s.back() != '\n') s += '\n';
        for (size_t i = 0; i < n; i++) s += "# " + chunk + "\n";
    }
    ASSERT_GT(s.size(), bytes) << path;
    writeFile(path, s);
}

// path made a file one byte past Nano's settings limit (sparse: nothing is written).
void pastTheLimit(const std::string& path) {
    writeFile(path, std::string());
    ASSERT_EQ(0, truncate(path.c_str(), (off_t)appdef::kMaxSettingsFile + 1)) << path;
}

const char kAzaharPrefsAt[] = "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml";
const char kAzaharDir[] = "    <string name=\"CITRA_DIRECTORY\">content://com.android.externalstorage.documents/tree/"
                          "primary%3ARoms%2FNintendo%203DS</string>\n";
const char kAzaharIniAt[] = "/data/media/0/Roms/Nintendo 3DS/config/config.ini";
const char kAzaharControls[] =
    "[Controls]\nbutton_a = engine:gamepad,code:97\nbutton_b = engine:gamepad,code:96\n"
    "button_x = engine:gamepad,code:100\nbutton_y = engine:gamepad,code:99\n"
    "button_zl = engine:gamepad,axis:17,threshold:0.5,direction:1\n"
    "circlepad_up = engine:gamepad,axis:1,threshold:0.5,direction:-1\n"
    "circlepad_down = engine:gamepad,axis:1,threshold:0.5,direction:1\n"
    "circlepad_left = engine:gamepad,axis:0,threshold:0.5,direction:-1\n"
    "circlepad_right = engine:gamepad,axis:0,threshold:0.5,direction:1\n";

// Azahar's SharedPreferences as on the owner's Cube (test 56): its game list, a <set name="Games"> of
// one JSON string per game, about 1 MB for 110 games, with CITRA_DIRECTORY after it; 2127 has run.
std::string azaharPrefsWithItsGames(size_t games) {
    std::string set = "    <set name=\"Games\">\n";
    for (size_t i = 0; i < games; i++)
        set += "        <string>{&quot;title&quot;:&quot;Game " + std::to_string(i) + "&quot;,&quot;path&quot;:&quot;"
               "content://com.android.externalstorage.documents/tree/primary%3ARoms%2FNintendo%203DS/document/"
               "primary%3ARoms%2FNintendo%203DS%2FGame%20" + std::to_string(i) + ".3ds&quot;,&quot;icon&quot;:&quot;" +
               std::string(9400, 'A') + "&quot;}</string>\n";
    set += "    </set>\n";
    return "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n" + set +
           "    <boolean name=\"InputMapping_Migrated\" value=\"true\" />\n"
           "    <int name=\"InputMapping_HostAxis_97\" value=\"701\" />\n" + kAzaharDir + "</map>\n";
}

}  // namespace

// The owner's Cube (test 56): Azahar's SharedPreferences were 1,066,080 bytes with its game list, past
// the 1 MB the reader took, so its user folder was never found and the 3DS map said "Not mapped in
// Azahar" over a config.ini with every button bound. Read to the settings limit, the map is config.ini's.
TEST(ButtonMapAzahar, PreferencesWithALargeGameListStillLeadToConfigIni) {
    nanotest::TempDir t("bmapazbig");
    const std::string r = realDir(t);
    const std::string prefs = azaharPrefsWithItsGames(110);
    EXPECT_GT(prefs.size(), (size_t)(1u << 20));
    writeFile(r + kAzaharPrefsAt, prefs);
    writeFile(r + kAzaharIniAt, kAzaharControls);
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    const ReadResult rr = readAzahar(e, game("azahar", "n3ds"));
    EXPECT_EQ(Source::kConfig, rr.source);
    ASSERT_NE(nullptr, bind(rr, "btn-a"));
    EXPECT_EQ(std::vector<Input>{Input::key(97)}, bind(rr, "btn-a")->in);   // config.ini's, not the prefs' 701
    ASSERT_NE(nullptr, bind(rr, "btn-zl"));
    EXPECT_EQ(std::vector<Input>{Input::axis(17, 1)}, bind(rr, "btn-zl")->in);
    const PadModel pad = cube();
    const MapResult m = build(e, game("azahar", "n3ds"), pad, cat());
    EXPECT_EQ(Source::kConfig, m.source);
    auto rw = rows(m, pad);
    EXPECT_EQ("A", rw["btn-a"]);
    EXPECT_EQ("B", rw["btn-b"]);
    EXPECT_EQ("Left stick", rw["stick-l"]);
    EXPECT_EQ("L2", rw["btn-zl"]);
}

// The owner's Cube exactly (test 56): the user folder is on the microSD card (CITRA_DIRECTORY a tree on
// the card's volume), reached through the card's own mount, /mnt/media_rw/<uuid>, with the large
// preferences in front of it.
TEST(ButtonMapAzahar, CardTreeUserFolderWithALargeGameList) {
    nanotest::TempDir t("bmapazcard");
    const std::string r = realDir(t);
    std::string prefs = azaharPrefsWithItsGames(110);
    const std::string primary = kAzaharDir;
    const size_t at = prefs.find(primary);
    ASSERT_NE(std::string::npos, at);
    prefs.replace(at, primary.size(),
                  "    <string name=\"CITRA_DIRECTORY\">content://com.android.externalstorage.documents/tree/"
                  "1234-ABCD%3ARoms%2FNintendo%203DS</string>\n");
    EXPECT_GT(prefs.size(), (size_t)(1u << 20));
    writeFile(r + kAzaharPrefsAt, prefs);
    writeFile(r + "/mnt/media_rw/1234-ABCD/Roms/Nintendo 3DS/config/config.ini", kAzaharControls);
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    const ReadResult rr = readAzahar(e, game("azahar", "n3ds"));
    EXPECT_EQ(Source::kConfig, rr.source);
    ASSERT_NE(nullptr, bind(rr, "btn-a"));
    EXPECT_EQ(std::vector<Input>{Input::key(97)}, bind(rr, "btn-a")->in);
    const PadModel pad = cube();
    const MapResult m = build(e, game("azahar", "n3ds"), pad, cat());
    EXPECT_EQ(Source::kConfig, m.source);
    auto rw = rows(m, pad);
    EXPECT_EQ("A", rw["btn-a"]);
    EXPECT_EQ("Left stick", rw["stick-l"]);
    EXPECT_EQ("L2", rw["btn-zl"]);
}

// SharedPreferences that are there but can't be read (past the limit, or in an app folder that is a
// link): neither the user folder nor whether 2127 moved the binds is known, so the map says the file
// could not be read, never "Not mapped in Azahar" or the old preferences' binds. A config.ini that is
// there but can't be read is the same, and not taken for an Azahar before 2127.
TEST(ButtonMapAzahar, UnreadPreferencesAreNotNotMapped) {
    const PadModel pad = cube();
    auto check = [&](const ReaderEnv& e, const char* why) {
        const ReadResult rr = readAzahar(e, game("azahar", "n3ds"));
        EXPECT_EQ(Source::kUnknown, rr.source) << why;
        ASSERT_FALSE(rr.notes.empty()) << why;
        EXPECT_EQ("Azahar's settings file could not be read", rr.notes[0]) << why;
        for (const auto& b : rr.binds) EXPECT_TRUE(b.in.empty()) << why << " " << b.id;
        const MapResult m = build(e, game("azahar", "n3ds"), pad, cat());
        EXPECT_EQ(Source::kUnknown, m.source) << why;
        EXPECT_NE(Source::kNotMapped, m.source) << why;
        EXPECT_EQ("Azahar's settings file could not be read", m.notes.at(0)) << why;
    };
    {   // past the limit
        nanotest::TempDir t("bmapazunread1");
        ReaderEnv e;
        e.root = realDir(t);
        e.dev = cubeDev();
        writeFile(e.root + kAzaharIniAt, kAzaharControls);
        pastTheLimit(e.root + kAzaharPrefsAt);
        check(e, "past the limit");
    }
    {   // the app's folder a link: readAppFile reads nothing through it
        nanotest::TempDir t("bmapazunread2");
        ReaderEnv e;
        e.root = realDir(t);
        e.dev = cubeDev();
        writeFile(e.root + "/data/data/elsewhere/shared_prefs/org.azahar_emu.azahar_preferences.xml",
                  "<map>\n    <int name=\"InputMapping_HostAxis_97\" value=\"700\" />\n</map>\n");
        ASSERT_EQ(0, symlink((e.root + "/data/data/elsewhere").c_str(), (e.root + "/data/data/org.azahar_emu.azahar").c_str()));
        check(e, "folder a link");
    }
    {   // the preferences read, config.ini past the limit: not the old preferences' binds
        nanotest::TempDir t("bmapazunread3");
        ReaderEnv e;
        e.root = realDir(t);
        e.dev = cubeDev();
        writeFile(e.root + kAzaharPrefsAt, std::string("<map>\n") + kAzaharDir +
                                               "    <int name=\"InputMapping_HostAxis_97\" value=\"700\" />\n</map>\n");
        pastTheLimit(e.root + kAzaharIniAt);
        check(e, "config.ini past the limit");
    }
    {   // nothing there at all is still Azahar not set up: not mapped, as before
        nanotest::TempDir t("bmapazunread4");
        ReaderEnv e;
        e.root = realDir(t);
        e.dev = cubeDev();
        EXPECT_EQ(Source::kNotMapped, readAzahar(e, game("azahar", "n3ds")).source);
    }
}

namespace {

// A settings file of each reader, on its fixture: the main one (unreadNote, the note when it is there
// but unread) or another it reads.
struct SettingsCase {
    const char* rel;   // fixture ("" = made by prep)
    Context ctx;
    std::string file;   // root-relative
    const char* unreadNote;   // the main file past the limit: this note; nullptr: not the main file
    std::function<void(const std::string&)> prep;
};

std::vector<SettingsCase> settingsFileCases() {
    const std::string kFlyHome = "/data/media/0/Android/data/com.flycast.emulator/files";
    return std::vector<SettingsCase>{
        {"retroarch/shipped", game("retroarch", "snes", "snes9x"),
         "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg", "RetroArch's settings file could not be read", nullptr},
        {"ppsspp/mixed", game("ppsspp", "psp"), "/data/media/0/PSP/SYSTEM/controls.ini",
         "PPSSPP's settings file could not be read", nullptr},
        {"dolphin/bound", game("dolphin", "gc"),
         "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini",
         "Dolphin's settings file could not be read", nullptr},
        {"azahar/v2127", game("azahar", "n3ds"), kAzaharPrefsAt, "Azahar's settings file could not be read", nullptr},
        {"azahar/v2127", game("azahar", "n3ds"), "/data/media/0/azahar/config/config.ini",
         "Azahar's settings file could not be read", nullptr},
        {"armsx2/partial", game("armsx2", "ps2"), "/data/data/com.armsx2/shared_prefs/ARMSX2.xml",
         "ARMSX2's settings file could not be read", nullptr},
        {"vita3k/swapped", game("vita3k", "vita"), "/data/media/0/Android/data/org.vita3k.emulator/files/config.yml",
         "Vita3K's settings file could not be read", nullptr},
        {"watermelonds/custom", game("watermelonds", "nds"), "/data/data/me.magnum.melondualds/files/controller_config.json",
         "WatermelonDS's settings file could not be read", nullptr},
        {"m64/user", game("mupen64plus-fz", "n64"),
         "/data/data/org.mupen64plusae.v3.fzurita/shared_prefs/org.mupen64plusae.v3.fzurita_preferences.xml",
         "M64Plus FZ's settings file could not be read", nullptr},
        {"m64/user", game("mupen64plus-fz", "n64"), "/data/data/org.mupen64plusae.v3.fzurita/files/Profiles/controller.cfg",
         "M64Plus FZ's settings file could not be read", nullptr},
        {"scummvm/keymap", game("scummvm", "scummvm"), "/data/data/org.scummvm.scummvm/files/scummvm.ini",
         "ScummVM's settings file could not be read", nullptr},
        {"seedless/p2", game("seedlessds", "nds"), "/data/data/com.seedlessds.app/shared_prefs/keymap.xml",
         "SeedlessDS's settings file could not be read", nullptr},
        {"seedless/p2", game("seedlessds", "nds"), "/data/data/com.seedlessds.app/shared_prefs/seedless_config.xml",
         nullptr, nullptr},
        {"hakux/profiles", game("hakux", "xbox"), "/data/data/com.rfandango.haku_x/files/controllers.json",
         "hakuX's settings file could not be read", nullptr},
        {"joey64/custom", game("joey64", "n64"), "/data/data/com.joeysretro.joey64/files/controls/all.json",
         "Joey64's controls file could not be read", nullptr},
        {"joey64/custom", game("joey64", "n64"), "/data/data/com.joeysretro.joey64/files/controls/hotkeys.json",
         nullptr, nullptr},
        {"yaba2/owner", game("yabasanshiro2", "saturn"),
         "/data/media/0/Android/data/org.devmiyax.yabasanshioro2/files/yabause/keymap_v2.json",
         "YabaSanshiro 2's settings file could not be read", nullptr},
        // Flycast's emu.cfg names where its controller mappings are: read past 1 MB, the mapping is found.
        {"flycast/cube", game("flycast", "dreamcast"), kFlyHome + "/emu.cfg", nullptr,
         [=](const std::string& r) {
             const std::string from = r + kFlyHome + "/mappings/Android_retrogame_joypad.cfg";
             writeFile(r + "/data/media/0/flymaps/Android_retrogame_joypad.cfg", slurp(from));
             ASSERT_EQ(0, unlink(from.c_str()));
             writeFile(r + kFlyHome + "/emu.cfg", "[config]\nDreamcast.MappingsPath = /storage/emulated/0/flymaps\n");
         }},
    };
}

}  // namespace

// Every reader's own settings files grown past 1 MB (2 MB, ARMSX2's limit before) read as before; the
// main one past Nano's settings limit says it could not be read instead of showing defaults, "not
// mapped" or a first-run table as the player's.
TEST(ButtonMapRead, SettingsFilesPastOneMegabyte) {
    const PadModel pad = cube();
    const std::vector<SettingsCase> cases = settingsFileCases();
    const size_t bytes = (2u << 20) + 4096;
    for (const SettingsCase& c : cases) {
        const std::string what = std::string(c.rel) + " " + c.file;
        nanotest::TempDir t0("bmapbig0"), t1("bmapbig1"), t2("bmapbig2");
        const std::string r0 = freshRoot(t0, c.rel), r1 = freshRoot(t1, c.rel), r2 = freshRoot(t2, c.rel);
        if (c.prep) { c.prep(r0); c.prep(r1); c.prep(r2); }
        ReaderEnv e0, e1, e2;
        e0.root = r0; e1.root = r1; e2.root = r2;
        e0.dev = e1.dev = e2.dev = cubeDev();
        const MapResult before = build(e0, c.ctx, pad, cat());
        EXPECT_NE(Source::kUnknown, before.source) << what;
        growPast(r1 + c.file, bytes);
        const MapResult big = build(e1, c.ctx, pad, cat());
        EXPECT_EQ(before.source, big.source) << what;
        EXPECT_EQ(rows(before, pad), rows(big, pad)) << what;
        EXPECT_EQ(hotkeys(before), hotkeys(big)) << what;
        EXPECT_EQ(before.notes, big.notes) << what;
        if (std::string(c.rel) == "flycast/cube") EXPECT_EQ(Source::kConfig, big.source) << what;   // the mapping found
        if (!c.unreadNote) continue;
        pastTheLimit(r2 + c.file);
        const ReadResult unread = readEmulator(e2, c.ctx, cat());
        EXPECT_EQ(Source::kUnknown, unread.source) << what;
        ASSERT_FALSE(unread.notes.empty()) << what;
        EXPECT_EQ(c.unreadNote, unread.notes[0]) << what;
        EXPECT_EQ(Source::kUnknown, build(e2, c.ctx, pad, cat()).source) << what;
    }
}

// A link (even to a readable copy of the file) or a folder at a settings file's own path is no file:
// never followed, and not "could not be read" either (settingsUnread is for a plain file that is there).
// The map is what it is with nothing at that path, as before bmapsize56. Joey64's all.json keeps its own
// stricter rule (review 52).
TEST(ButtonMapRead, LinkOrFolderAtASettingsFileIsNoFile) {
    const PadModel pad = cube();
    for (const SettingsCase& c : settingsFileCases()) {
        const std::string what = std::string(c.rel) + " " + c.file;
        nanotest::TempDir t0("bmapnone"), t1("bmaplink"), t2("bmapfold");
        const std::string r0 = freshRoot(t0, c.rel), r1 = freshRoot(t1, c.rel), r2 = freshRoot(t2, c.rel);
        if (c.prep) { c.prep(r0); c.prep(r1); c.prep(r2); }
        ReaderEnv e0, e1, e2;
        e0.root = r0; e1.root = r1; e2.root = r2;
        e0.dev = e1.dev = e2.dev = cubeDev();
        const std::string text = slurp(r1 + c.file);
        ASSERT_FALSE(text.empty()) << what;
        const MapResult read = build(e1, c.ctx, pad, cat());   // the file itself, for the link's sake
        // nothing there
        ASSERT_EQ(0, unlink((r0 + c.file).c_str())) << what;
        const MapResult none = build(e0, c.ctx, pad, cat());
        // a link to a readable copy elsewhere
        const std::string copy = r1 + "/data/elsewhere" + c.file;
        writeFile(copy, text);
        ASSERT_EQ(0, unlink((r1 + c.file).c_str())) << what;
        ASSERT_EQ(0, symlink(copy.c_str(), (r1 + c.file).c_str())) << what;
        const MapResult link = build(e1, c.ctx, pad, cat());
        // a folder
        ASSERT_EQ(0, unlink((r2 + c.file).c_str())) << what;
        ASSERT_EQ(0, mkdir((r2 + c.file).c_str(), 0755)) << what;
        const MapResult folder = build(e2, c.ctx, pad, cat());
        for (const auto& p : {std::make_pair("link", &link), std::make_pair("folder", &folder)}) {
            const MapResult& m = *p.second;
            if (c.unreadNote && std::string(c.unreadNote) == "Joey64's controls file could not be read") {
                // Joey64 since review 52: anything at all.json that is not its readable JSON (a link, a
                // folder, a garbled or half-written file) is the player's map unread, never its first-run
                // table as theirs.
                EXPECT_EQ(Source::kUnknown, m.source) << what << " " << p.first;
                ASSERT_FALSE(m.notes.empty()) << what << " " << p.first;
                EXPECT_EQ(c.unreadNote, m.notes[0]) << what << " " << p.first;
                continue;
            }
            EXPECT_EQ(none.source, m.source) << what << " " << p.first;
            EXPECT_EQ(rows(none, pad), rows(m, pad)) << what << " " << p.first;
            EXPECT_EQ(hotkeys(none), hotkeys(m)) << what << " " << p.first;
            EXPECT_EQ(none.notes, m.notes) << what << " " << p.first;
            for (const auto& n : m.notes) EXPECT_EQ(std::string::npos, n.find("could not be read")) << what << " " << n;
        }
        // The case means something: the file read gives another map than no file (but for those whose
        // missing file is the same as their fixture's, which only the link's equality covers).
        if (c.unreadNote) EXPECT_TRUE(read.source != none.source || rows(read, pad) != rows(none, pad) ||
                                      read.notes != none.notes) << what;
    }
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
        {"m64", {"mupen64plus-fz"}}, {"scummvm", {"scummvm"}},
        {"seedless", {"seedlessds"}}, {"hakux", {"hakux"}}, {"joey64", {"joey64"}},
        {"yaba2", {"yabasanshiro2"}}};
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
// arcade layer; without the tables nothing changes.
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
        if (row.consoleId == id || (row.consoleId.empty() && (row.consoleName == id || row.labelDefault == id))) return &row;
    return nullptr;
}

// The game's name for a row (wiibmap53: Thimsy's label, the "In game" column), else its console name.
std::string nameOf(const MapResult& r, const std::string& id) {
    const Row* row = rowFor(r, id);
    return !row ? std::string("(no row)") : !row->labelDefault.empty() ? row->labelDefault : row->consoleName;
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
    EXPECT_EQ("B", rows(r, pad)["btn-c"]);   // which still presses the game's button 3 as well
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
    EXPECT_EQ("B", m["btn-1"]);   // MAME presses both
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
    p.yabasanshiro2Keymap = "/storage/.config/yabasanshiro2/keymap_v2.json";
    p.flycastHome = "/storage/.config/flycast";
    p.flycastSystemMappings = "/etc/flycast/mappings";
    p.m64Cfg = "/storage/.config/mupen64plus/mupen64plus.cfg";
    p.m64DataDir = "/usr/share/mupen64plus";
    p.seedlessData = "/storage/.config/seedlessds";
    p.seedlessBoundTriggerIsNoShoulder = true;
    p.joey64Files = "/storage/.local/share/joey64/files";
    p.hakuxFiles = "/storage/.local/share/hakux/files";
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
    // The shoulders as gpl/patches/ppsspp 0001 has them, by the codes SDL's build sends (192 is R1).
    EXPECT_EQ("L1", m["btn-l"]);
    EXPECT_EQ("R1", m["btn-r"]);
    EXPECT_EQ("L2 / Home", hotkeys(r)["Pause menu"]);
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

// On a handheld without a stick the D-pad moves ScummVM's pointer (gpl/patches/scummvm 0001), a
// connected controller's stick too; a direction the user bound shows the user's.
TEST(ButtonMapLinux, ScummvmPointerWithoutAStick) {
    const PadModel pad = thimsyPad();
    {
        ReaderEnv e = linuxEnv("scummvm");
        e.paths.scummvmDpadPointer = true;
        auto m = rows(build(e, game("scummvm", "scummvm"), pad, cat()), pad);
        EXPECT_NE(std::string::npos, m["Move the pointer"].find("D-pad")) << m["Move the pointer"];
        EXPECT_NE(std::string::npos, m["Move the pointer"].find("Left stick")) << m["Move the pointer"];
    }
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    writeFile(r + "/storage/.config/scummvm/scummvm.ini",
              "[keymapper]\nkeymap_global_VMOUSEUP=JOY_Y\nkeymap_global_VMOUSEDOWN=JOY_A\n"
              "keymap_global_VMOUSELEFT=JOY_X\nkeymap_global_VMOUSERIGHT=JOY_B\n");
    ReaderEnv e = linuxEnvAt(r);
    e.paths.scummvmDpadPointer = true;
    auto m = rows(build(e, game("scummvm", "scummvm"), pad, cat()), pad);
    EXPECT_EQ(std::string::npos, m["Move the pointer"].find("D-pad")) << m["Move the pointer"];
    EXPECT_EQ(std::string::npos, m["Move the pointer"].find("stick")) << m["Move the pointer"];
    EXPECT_NE(std::string::npos, m["Move the pointer"].find("Top")) << m["Move the pointer"];
}

// SeedlessDS's Linux frontend (parity-17, CU-SEEDLESS-LINUX-3): keymap.xml holds Android key codes on
// both builds, and the frontend sends for each SDL element the code Android's built-in pad gives at
// that position, so the reader maps a code back to the element: X (99) is the left button, Y (100)
// the top one, as on Android (controls.md C-5A).
TEST(ButtonMapLinux, SeedlessKeyTableIsByPosition) {
    const std::vector<std::pair<std::string, int>> want = {
        {"a", 96}, {"b", 97}, {"x", 99}, {"y", 100}, {"leftshoulder", 102}, {"rightshoulder", 103},
        {"lefttrigger", 104}, {"righttrigger", 105}, {"leftstick", 106}, {"rightstick", 107},
        {"start", 108}, {"back", 109}, {"guide", 110}, {"dpup", 19}, {"dpdown", 20}, {"dpleft", 21},
        {"dpright", 22}};
    EXPECT_EQ(want, seedlessSdlKeyTable());
}

TEST(ButtonMapLinux, SeedlessDefaultsByPosition) {
    nanotest::TempDir t("bmaplinux");
    const ReaderEnv e = linuxEnvAt(realDir(t));   // no keymap.xml yet: 1.0.1's defaults
    const PadModel pad = thimsyPad();
    const Context c = game("seedlessds", "nds");
    const ReadResult rr = readEmulator(e, c, cat());
    EXPECT_EQ(Source::kDefaults, rr.source);
    for (const auto& b : rr.binds)
        for (const auto& in : b.in) EXPECT_NE(Input::kKey, in.kind) << b.id;   // no Android key is left
    const MapResult r = build(e, c, pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-a"]);
    EXPECT_EQ("Right", m["btn-b"]);
    EXPECT_EQ("Left", m["btn-x"]);
    EXPECT_EQ("Top", m["btn-y"]);
    EXPECT_EQ("L1 / L2", m["btn-l"]);   // _AnalogTriggers unset is on: the trigger presses L
    EXPECT_EQ("R1 / R2", m["btn-r"]);
    EXPECT_EQ("Start", m["btn-start"]);
    EXPECT_EQ("Select", m["btn-select"]);
    EXPECT_EQ("D-pad / Left stick", m["dpad"]);
}

TEST(ButtonMapLinux, SeedlessKeymapUnderItsConfigHome) {
    const ReaderEnv e = linuxEnv("seedlessds");
    const PadModel pad = thimsyPad();
    const Context c = game("seedlessds", "nds");
    EXPECT_EQ(Source::kConfig, readEmulator(e, c, cat()).source);
    auto m = rows(build(e, c, pad, cat()), pad);
    EXPECT_EQ("Top", m["btn-x"]);    // k_6 = 100: BUTTON_Y, the top button
    EXPECT_EQ("Left", m["btn-y"]);   // k_7 = 99: BUTTON_X, the left button
    EXPECT_EQ("Bottom", m["btn-a"]);
    EXPECT_EQ("L1", m["btn-l"]);     // _AnalogTriggers false: L2 sends 104, which k_8 does not hold
    EXPECT_EQ("R1", m["btn-r"]);
    // Android's places hold nothing on Linux, and Linux's folder is not Android's.
    ReaderEnv a = e;
    a.paths.seedlessData.clear();
    EXPECT_EQ(Source::kDefaults, readEmulator(a, c, cat()).source);
}

// SeedlessDS's triggers with _AnalogTriggers on (CU-SEEDLESS-LINUX-4). Linux's program: a trigger is
// what key 104/105 is bound to, and L/R only while it is bound to nothing. The Android app: its axis
// presses L/R whatever the key does (EmulatorActivity.onGenericMotionEvent, 1.0.1).
namespace {

struct SeedlessTriggers {
    std::map<std::string, std::string> linuxRows;   // Thimsy Gamepad, Linux's paths
    ReadResult android;                             // the same files in the Android app's folder
};

SeedlessTriggers seedlessTriggers(const std::string& keymap, const std::string& config) {
    nanotest::TempDir t("bmapseedless");
    const std::string r = realDir(t);
    const std::string head = "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n";
    for (const char* data : {"/storage/.config/seedlessds", "/data/data/com.seedlessds.app"}) {
        writeFile(r + data + "/shared_prefs/keymap.xml", head + keymap + "</map>\n");
        if (!config.empty()) writeFile(r + data + "/shared_prefs/seedless_config.xml", head + config + "</map>\n");
    }
    const Context c = game("seedlessds", "nds");
    const PadModel pad = thimsyPad();
    SeedlessTriggers out;
    out.linuxRows = rows(build(linuxEnvAt(r), c, pad, cat()), pad);
    ReaderEnv a;
    a.root = r;
    a.dev = cubeDev();
    out.android = readSeedlessDs(a, c);
    return out;
}

std::string seedlessInt(const char* name, int value) {
    return std::string("    <int name=\"") + name + "\" value=\"" + std::to_string(value) + "\" />\n";
}
const std::string kSeedlessVer = seedlessInt("_KeyMapVer", 2);
const std::string kAnalogOn = "    <boolean name=\"_AnalogTriggers\" value=\"true\" />\n";
const std::string kAnalogOff = "    <boolean name=\"_AnalogTriggers\" value=\"false\" />\n";
const std::vector<Input> kAndroidL = {Input::key(102), Input::axis(aaxis::kLTrigger, 1)};
const std::vector<Input> kAndroidR = {Input::key(103), Input::axis(aaxis::kRTrigger, 1)};

}  // namespace

// Two DS keys with one key code: both programs give it to the first of A, B, X, Y, L, R, Start, Select,
// Up, Down, Left, Right (KeyMap.buttons; keymap_read), and the other has nothing. SeedlessDS's key map
// screen writes such a file: DS Up on the top button removes DS Y's own entry, which is 100 by default.
TEST(ButtonMapSeedlessDoubles, TheDPadOnAButtonsDefaultLeavesItToTheButton) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_0", 100), kAnalogOff);
    EXPECT_EQ("Top", t.linuxRows["btn-y"]);
    EXPECT_EQ(std::vector<Input>{Input::key(100)}, bind(t.android, "btn-y")->in);
    // DS Up keeps what is fixed in the programs, the stick and the hat, and not the button.
    const std::vector<Input> fixedUp = {Input::axis(aaxis::kY, -1), Input::axis(aaxis::kHatY, -1)};
    EXPECT_EQ(fixedUp, bind(t.android, "dpad-up")->in);
}

TEST(ButtonMapSeedlessDoubles, TheDPadOnAMovedButtonIsTheDPads) {
    // DS Y moved to the left stick's click: the top button is DS Up's alone.
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_0", 100) + seedlessInt("k_7", 106), kAnalogOff);
    EXPECT_EQ("L3", t.linuxRows["btn-y"]);
    EXPECT_EQ(std::vector<Input>{Input::key(106)}, bind(t.android, "btn-y")->in);
    const std::vector<Input> up = {Input::key(100), Input::axis(aaxis::kY, -1), Input::axis(aaxis::kHatY, -1)};
    EXPECT_EQ(up, bind(t.android, "dpad-up")->in);
}

TEST(ButtonMapSeedlessDoubles, OfTwoButtonsTheFirstInTheProgramsOrderHasIt) {
    // DS Select on DS A's default: A is before it.
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_11", 96), kAnalogOff);
    EXPECT_EQ("Bottom", t.linuxRows["btn-a"]);
    EXPECT_EQ("\xE2\x80\x94", t.linuxRows["btn-select"]);
    EXPECT_TRUE(bind(t.android, "btn-select")->in.empty());
}

TEST(ButtonMapSeedlessDoubles, OfTwoDPadKeysTheFirstHasIt) {
    // DS Down on DS Up's default: Up is before it.
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_1", 19), kAnalogOff);
    const std::vector<Input> up = {Input::key(19), Input::axis(aaxis::kY, -1), Input::axis(aaxis::kHatY, -1)};
    const std::vector<Input> down = {Input::axis(aaxis::kY, 1), Input::axis(aaxis::kHatY, 1)};
    EXPECT_EQ(up, bind(t.android, "dpad-up")->in);
    EXPECT_EQ(down, bind(t.android, "dpad-down")->in);
}

TEST(ButtonMapSeedlessDoubles, TheRowsKeepTheirOrder) {
    const SeedlessTriggers t = seedlessTriggers(kSeedlessVer, kAnalogOff);
    std::vector<std::string> ids;
    for (const auto& b : t.android.binds) ids.push_back(b.id);
    EXPECT_EQ((std::vector<std::string>{"dpad-up", "dpad-down", "dpad-left", "dpad-right", "btn-a", "btn-b", "btn-x",
                                        "btn-y", "btn-l", "btn-r", "btn-start", "btn-select"}), ids);
}

TEST(ButtonMapSeedlessTriggers, UnboundTheyAreLAndR) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer, kAnalogOn);
    EXPECT_EQ("L1 / L2", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1 / R2", t.linuxRows["btn-r"]);
    EXPECT_EQ(kAndroidL, bind(t.android, "btn-l")->in);
    EXPECT_EQ(kAndroidR, bind(t.android, "btn-r")->in);
}

TEST(ButtonMapSeedlessTriggers, OneBoundToADsKeyIsThatKeyAlone) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_5", 104), kAnalogOn);   // DS B
    EXPECT_EQ("L2", t.linuxRows["btn-b"]);
    EXPECT_EQ("L1", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1 / R2", t.linuxRows["btn-r"]);   // the other trigger is still R
    EXPECT_EQ(std::vector<Input>{Input::key(104)}, bind(t.android, "btn-b")->in);
    EXPECT_EQ(kAndroidL, bind(t.android, "btn-l")->in);   // the app: B by the key, L by the axis
}

TEST(ButtonMapSeedlessTriggers, OneBoundToAFunctionIsNotR) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("s_4", 105), kAnalogOn);   // Swap screens
    EXPECT_EQ("L1 / L2", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1", t.linuxRows["btn-r"]);
    EXPECT_EQ(kAndroidR, bind(t.android, "btn-r")->in);
}

TEST(ButtonMapSeedlessTriggers, OneBoundToTheTouchPointerIsNotR) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("s_10", 105), kAnalogOn);
    EXPECT_EQ("L1 / L2", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1", t.linuxRows["btn-r"]);
    EXPECT_EQ(kAndroidR, bind(t.android, "btn-r")->in);   // the app has no touch pointer
}

TEST(ButtonMapSeedlessTriggers, BoundToLAndRTheyAreShownOnce) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_8", 104) + seedlessInt("k_9", 105), kAnalogOn);
    EXPECT_EQ("L2", t.linuxRows["btn-l"]);
    EXPECT_EQ("R2", t.linuxRows["btn-r"]);
    EXPECT_EQ((std::vector<Input>{Input::key(104), Input::axis(aaxis::kLTrigger, 1)}), bind(t.android, "btn-l")->in);
}

TEST(ButtonMapSeedlessTriggers, CrossedTheyAreEachOthersShoulder) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_8", 105) + seedlessInt("k_9", 104), kAnalogOn);
    EXPECT_EQ("R2", t.linuxRows["btn-l"]);
    EXPECT_EQ("L2", t.linuxRows["btn-r"]);
}

TEST(ButtonMapSeedlessTriggers, OnlyTheProfileInUseBindsThem) {
    // Profile 2 is in use: profile 1's binds do not count, profile 2's own do.
    const std::string other = kSeedlessVer + seedlessInt("_KeyMapId", 1) + seedlessInt("k_5", 104) + seedlessInt("s_4", 105);
    SeedlessTriggers t = seedlessTriggers(other, kAnalogOn);
    EXPECT_EQ("L1 / L2", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1 / R2", t.linuxRows["btn-r"]);
    t = seedlessTriggers(other + seedlessInt("p1_s_4", 104), kAnalogOn);
    EXPECT_EQ("L1", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1 / R2", t.linuxRows["btn-r"]);
}

TEST(ButtonMapSeedlessTriggers, AnOldFilesDsKeysAreForgottenItsFunctionsAreNot) {
    SeedlessTriggers t = seedlessTriggers(seedlessInt("_KeyMapVer", 1) + seedlessInt("k_5", 104) + seedlessInt("s_4", 105),
                                          kAnalogOn);
    EXPECT_EQ("Right", t.linuxRows["btn-b"]);
    EXPECT_EQ("L1 / L2", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1", t.linuxRows["btn-r"]);
}

TEST(ButtonMapSeedlessTriggers, OffTheyAreOnlyTheirBinds) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_5", 104), kAnalogOff);
    EXPECT_EQ("L2", t.linuxRows["btn-b"]);
    EXPECT_EQ("L1", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1", t.linuxRows["btn-r"]);
    EXPECT_EQ(std::vector<Input>{Input::key(102)}, bind(t.android, "btn-l")->in);
}

TEST(ButtonMapSeedlessTriggers, NoSettingsFileIsOn) {
    SeedlessTriggers t = seedlessTriggers(kSeedlessVer + seedlessInt("k_5", 104), "");
    EXPECT_EQ("L2", t.linuxRows["btn-b"]);
    EXPECT_EQ("L1", t.linuxRows["btn-l"]);
    EXPECT_EQ("R1 / R2", t.linuxRows["btn-r"]);
}

// Joey64 (CU-JOEY64-LINUX-3): one reader for both builds. Its files carry Android key codes on Linux too
// (the fork's shared core translates SDL's events to them), so readJoey64 ignores sdlPads and reads only
// another folder: ReaderPaths::joey64Files. The same controls files give the same binds under Android's
// folder and Linux's, and Thimsy Gamepad's standard pad spec (which carries both codes of each button)
// resolves them by position.
namespace {

std::string joey64LinuxRoot(const nanotest::TempDir& t, const std::string& fixture) {
    const std::string r = realDir(t);
    writeFile(r + "/storage/.local/share/joey64/files/.keep", "");
    copyTree(nanotest::fixture("buttonmap/joey64/" + fixture + "/data/data/com.joeysretro.joey64/files/controls"),
             r + "/storage/.local/share/joey64/files/controls");
    return r;
}

ReaderEnv joey64LinuxEnv(const std::string& r) {
    ReaderEnv e = linuxEnvAt(r);
    e.raConfig.clear();
    return e;
}

void expectSameBinds(const ReadResult& a, const ReadResult& l) {
    EXPECT_EQ(a.source, l.source);
    ASSERT_EQ(a.binds.size(), l.binds.size());
    for (size_t i = 0; i < a.binds.size(); i++) {
        EXPECT_EQ(a.binds[i].id, l.binds[i].id);
        EXPECT_EQ(a.binds[i].in, l.binds[i].in) << a.binds[i].id;
    }
    ASSERT_EQ(a.hotkeys.size(), l.hotkeys.size());
    for (size_t i = 0; i < a.hotkeys.size(); i++) {
        EXPECT_EQ(a.hotkeys[i].action, l.hotkeys[i].action);
        EXPECT_EQ(a.hotkeys[i].chord, l.hotkeys[i].chord) << a.hotkeys[i].action;
    }
    EXPECT_EQ(a.notes, l.notes);
    EXPECT_EQ(a.notMappedWhere, l.notMappedWhere);
}

}  // namespace

TEST(ButtonMapLinux, Joey64ReadsItsFilesFolder) {
    for (const char* fx : {"seeded", "custom", "none"}) {
        nanotest::TempDir t("bmapjoeylinux");
        const ReaderEnv l = joey64LinuxEnv(joey64LinuxRoot(t, fx));
        ReaderEnv a = env(std::string("joey64/") + fx, thimsyGamepadDev());
        expectSameBinds(readJoey64(a, game("joey64", "n64")), readJoey64(l, game("joey64", "n64")));
        // A game's own rows: games/<save name>.json in the same folder.
        expectSameBinds(readJoey64(a, game("joey64", "n64", "", "/storage/emulated/0/ROMs/n64/Mario64.z64")),
                        readJoey64(l, game("joey64", "n64", "", "/storage/ABCD-1234/ROMs/n64/Mario64.z64")));
    }
    // Android's folder is not read through Linux's paths: a Linux root with only Android's files is a
    // Joey64 that was never set up (its position defaults), not the player's map.
    nanotest::TempDir t("bmapjoeylinux");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/joey64/none"), r);
    EXPECT_EQ(Source::kDefaults, readJoey64(joey64LinuxEnv(r), game("joey64", "n64")).source);
}

// hakuX on Linux (CU-HAKUX-LINUX-3): SDL's numbers in the same file under HAKUX_HOME.
TEST(ButtonMapLinux, HakuXReadsSdlNumbersFromItsHome) {
    nanotest::TempDir t("bmaphakux");
    const ReaderEnv e = linuxEnvAt(t.path());
    const PadModel pad = thimsyPad();
    const std::string file = t.path() + "/storage/.local/share/hakux/files/controllers.json";
    MapResult r = build(e, game("hakux", "xbox"), pad, cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    const auto def = rows(r, pad);   // every button by position
    writeFile(file, R"({"slots": [], "profiles": {"m:5448:0001:Thimsy Gamepad": {"bind": {
        "A": ["k1"], "B": ["k0"], "WHITE": ["k99", "x", "a9+"], "RT": ["a5+"], "LS_Y": ["a1-", "a1+"]}}}})");
    r = build(e, game("hakux", "xbox"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_EQ("Profile for this model", r.notes.at(0));
    auto m = rows(r, pad);
    EXPECT_EQ(def.at("btn-b"), m["btn-a"]);
    EXPECT_EQ(def.at("btn-a"), m["btn-b"]);
    EXPECT_EQ(def.at("btn-rt"), m["btn-rt"]);
    EXPECT_NE(def.at("btn-white"), m["btn-white"]);   // no such button or axis: none
    // The unit's profile (a pad with no id of its own: its name) comes before the model's.
    writeFile(file, R"({"profiles": {"m:5448:0001:Thimsy Gamepad": {"bind": {"A": ["k1"]}},
        "u:5448:0001:Thimsy Gamepad": {"bind": {"A": ["k3"]}}}})");
    r = build(e, game("hakux", "xbox"), pad, cat());
    EXPECT_EQ("Profile for this controller", r.notes.at(0));
    EXPECT_EQ(def.at("btn-y"), rows(r, pad)["btn-a"]);
}

TEST(ButtonMapLinux, Joey64SeededResolvesOnThimsyGamepadByPosition) {
    nanotest::TempDir t("bmapjoeylinux");
    const ReaderEnv e = joey64LinuxEnv(joey64LinuxRoot(t, "seeded"));
    const PadModel pad = thimsyPad();
    const MapResult r = build(e, game("joey64", "n64"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("Bottom", m["btn-a"]);          // k96 (BUTTON_A): BTN_SOUTH
    EXPECT_EQ("Left", m["btn-b"]);            // k99 (BUTTON_X): BTN_WEST
    EXPECT_EQ("L2", m["btn-z"]);              // k104
    EXPECT_EQ("Right stick Up", m["c-up"]);   // a14- (AXIS_RZ): ABS_RY toward up
    EXPECT_EQ("Left stick", m["stick-l"]);
    // F2, F4, F6 and F8 are Thimsy Keys' keys, not rows; the hotkey button's rows are.
    auto h = hotkeys(r);
    EXPECT_EQ(h.end(), h.find("Save state"));
    EXPECT_NE(h.end(), h.find("Next state slot"));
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
        {"flycast", game("flycast", "dreamcast")},
        {"flycast-none", game("flycast", "dreamcast")},
        {"m64-manual", game("mupen64plus-fz", "n64")},
        {"m64-auto", game("mupen64plus-fz", "n64")},
        {"seedlessds", game("seedlessds", "nds")},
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

// ---- xboxpad52: gammapad's virtual pad has the triggers as axes only ----
// Apps get LTRIGGER/BRAKE and RTRIGGER/GAS, never key 104/105 (unless digital_triggers=1). A bind on the
// axis shows on the trigger; a leftover RetroArch, Dolphin or Azahar pin on 104/105 shows as what it is
// (no button of this pad sends it); emulators that press 104/105 from the axis themselves (ARMSX2,
// Joey64, hakuX's defaults) still show it.

namespace {
GamepadState digitalTriggers() {
    GamepadState gp;
    gp.running = true;
    gp.l2Key = gp.r2Key = true;
    return gp;
}
}  // namespace

TEST(ButtonMapXboxPad, RetroArchTriggersAndStateHotkeysOnTheAxes) {
    const PadModel pad = cube(true);
    const Context c = game("retroarch", "psx", "pcsx_rearmed");
    const MapResult r = build(env("retroarch/xboxpad", gammapadDev()), c, pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("L2", m["btn-l2"]);   // the Xbox 2020 profile's +6: l2_btn is nul
    EXPECT_EQ("R2", m["btn-r2"]);
    auto h = hotkeys(r);
    EXPECT_EQ("Select + L2", h["Load state"]);   // input_load_state_axis "+6"
    EXPECT_EQ("Select + R2", h["Save state"]);
    EXPECT_EQ("Select + R1", h["Fast forward"]);
    EXPECT_EQ("L2 + R2", h["RetroArch menu"]);   // combo 10 through the trigger axes
    // gammapad off, the built-in pad (no pad profile in this tree): its own trigger axis is LTRIGGER too.
    const MapResult off = build(env("retroarch/xboxpad"), c, cube(), cat());
    EXPECT_EQ("Select + L2", hotkeys(off)["Load state"]);   // the axis is its trigger too
}

TEST(ButtonMapXboxPad, RetroArchLeftoverPinsOnTheVirtualPad) {
    // The shipped retroarch.cfg pins l2/r2 to 104/105: the profile's axes still press L2/R2 (RetroArch
    // tries the bind's axis when its button does nothing), but Save/Load state on 105/104 can't be pressed.
    const PadModel pad = cube(true);
    const Context c = game("retroarch", "psx", "pcsx_rearmed");
    MapResult r = build(env("retroarch/shipped", gammapadDev()), c, pad, cat());
    auto m = rows(r, pad);
    EXPECT_EQ("L2", m["btn-l2"]);
    EXPECT_EQ("R2", m["btn-r2"]);
    auto h = hotkeys(r);
    EXPECT_EQ(0u, h.count("Save state"));
    EXPECT_EQ(0u, h.count("Load state"));
    EXPECT_EQ("Select + R1", h["Fast forward"]);
    // digital_triggers=1: as before.
    PadSpec s;
    ASSERT_TRUE(padSpecFromJson(slurp(nanotest::fixture("buttonmap/pads/rg_cube.json")), &s));
    const PadModel dig = padModel(s, digitalTriggers());
    r = build(env("retroarch/shipped", gammapadDev()), c, dig, cat());
    EXPECT_EQ("Select + R2", hotkeys(r)["Save state"]);
    // A pin with no axis behind it (no pad profile) is unreachable: it says what it is bound to.
    nanotest::TempDir t("bmapralo");
    const std::string root = realDir(t);
    writeFile(root + "/data/media/0/Android/data/com.retroarch.aarch64/files/retroarch.cfg",
              "input_player1_l2_btn = \"104\"\ninput_player1_l2_axis = \"nul\"\ninput_player1_r2_axis = \"+7\"\n");
    ReaderEnv e;
    e.root = root;
    e.dev = gammapadDev();
    m = rows(build(e, c, pad, cat()), pad);
    EXPECT_EQ("BUTTON_L2", m["btn-l2"]);
    EXPECT_EQ("R2", m["btn-r2"]);
    m = rows(build(e, c, cube(), cat()), cube());
    EXPECT_EQ("L2", m["btn-l2"]);   // the built-in pad with gammapad off sends 104
}

TEST(ButtonMapXboxPad, DolphinAxisTokens) {
    const PadModel pad = cube(true);
    const DeviceId dev = gammapadDev();
    MapResult r = build(env("dolphin/axis", dev), game("dolphin", "gc"), pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("L2", m["btn-l"]);   // `Axis 17+`, and `Axis 17+`&`Axis 23+` for the analog half
    EXPECT_EQ("R2", m["btn-r"]);
    for (const auto& row : r.rows) EXPECT_NE("advanced", row.note) << row.consoleId;
    // The owner's file (build 51): L on `Button L2`, L-Analog on both axes. The axes still reach it.
    nanotest::TempDir t("bmapdolax");
    const std::string root = realDir(t);
    const std::string cfg = root + "/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini";
    writeFile(cfg, "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\nButtons/A = `Button A`\n"
                   "Triggers/L = `Button L2`\nTriggers/R = `Button R2`\n"
                   "Triggers/L-Analog = `Axis 17+`&`Axis 23+`\nTriggers/R-Analog = `Axis 18+`&`Axis 22+`\n");
    ReaderEnv e;
    e.root = root;
    e.dev = dev;
    m = rows(build(e, game("dolphin", "gc"), pad, cat()), pad);
    EXPECT_EQ("L2", m["btn-l"]);
    EXPECT_EQ("R2", m["btn-r"]);
    // Only the L click, on the leftover key: unreachable.
    writeFile(cfg, "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\nButtons/A = `Button A`\nTriggers/L = `Button L2`\n");
    m = rows(build(e, game("dolphin", "gc"), pad, cat()), pad);
    EXPECT_EQ("BUTTON_L2", m["btn-l"]);
    // Two different triggers ANDed, or a trigger with a button, are held together (wiictl53: "M + X").
    writeFile(cfg, "[GCPad1]\nDevice = Android/1/Xbox Wireless Controller\nButtons/A = `Button A`\n"
                   "Triggers/L = `Axis 17+`&`Axis 18+`\nTriggers/R = `Axis 18+`&`Button A`\n");
    const ReadResult rr = readDolphin(e, game("dolphin", "gc"));
    EXPECT_EQ("", bind(rr, "btn-l")->note);
    EXPECT_EQ(1u, bind(rr, "btn-l")->combos.size());
    m = rows(build(e, game("dolphin", "gc"), pad, cat()), pad);
    EXPECT_EQ("R2 + L2", m["btn-l"]);
    EXPECT_EQ("B + R2", m["btn-r"]);
}

TEST(ButtonMapXboxPad, AzaharAxisAndLeftoverKey) {
    const PadModel pad = cube(true);
    EXPECT_EQ("L2", rows(build(env("azahar/bound", gammapadDev()), game("azahar", "n3ds"), pad, cat()), pad)["btn-zl"]);
    nanotest::TempDir t("bmapazlo");
    const std::string root = realDir(t);
    writeFile(root + "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml",
              "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
              "    <int name=\"InputMapping_HostAxis_97\" value=\"700\" />\n"
              "    <int name=\"InputMapping_HostAxis_105\" value=\"708\" />\n"
              "    <int name=\"InputMapping_HostAxis_18_GuestButton\" value=\"774\" />\n</map>\n");
    ReaderEnv e;
    e.root = root;
    e.dev = gammapadDev();
    auto m = rows(build(e, game("azahar", "n3ds"), pad, cat()), pad);
    EXPECT_EQ("BUTTON_R2", m["btn-zr"]);   // Auto-map's key from before: no button sends it now
    EXPECT_EQ("R2", m["btn-r"]);
    EXPECT_EQ("R2", rows(build(e, game("azahar", "n3ds"), cube(), cat()), cube())["btn-zr"]);
}

TEST(ButtonMapXboxPad, AzaharZlZrMovedToTheAxesByTheTriggerPins) {
    // azahar/pinned is what NanoTriggerPins' azaharPins leaves after Auto-map (NanoTriggerPins_test's
    // kAzaharOnAxes): ZL/ZR on InputMapping_HostAxis_17/18_GuestButton = 707/708, no key 104/105 left.
    const PadModel pad = cube(true);
    const Context c = game("azahar", "n3ds");
    MapResult r = build(env("azahar/pinned", gammapadDev()), c, pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    auto m = rows(r, pad);
    EXPECT_EQ("L2", m["btn-zl"]);
    EXPECT_EQ("R2", m["btn-zr"]);
    EXPECT_NE("L2", m["btn-l"]);
    EXPECT_NE("R2", m["btn-r"]);
    // gammapad off: the built-in pad's own trigger axes are LTRIGGER/RTRIGGER too.
    m = rows(build(env("azahar/pinned", cubeDev()), c, cube(), cat()), cube());
    EXPECT_EQ("L2", m["btn-zl"]);
    EXPECT_EQ("R2", m["btn-zr"]);
    // digital_triggers=1: the axis binds still draw on the triggers.
    PadSpec s;
    ASSERT_TRUE(padSpecFromJson(slurp(nanotest::fixture("buttonmap/pads/rg_cube.json")), &s));
    const PadModel dig = padModel(s, digitalTriggers());
    m = rows(build(env("azahar/pinned", gammapadDev()), c, dig, cat()), dig);
    EXPECT_EQ("L2", m["btn-zl"]);
    EXPECT_EQ("R2", m["btn-zr"]);
    // L/R (773/774) a user put on the trigger axes show on the triggers; ZL/ZR then stay unbound.
    nanotest::TempDir t("bmapazlr");
    const std::string root = realDir(t);
    writeFile(root + "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml",
              "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
              "    <int name=\"InputMapping_HostAxis_97\" value=\"700\" />\n"
              "    <int name=\"InputMapping_HostAxis_17_GuestButton\" value=\"773\" />\n"
              "    <int name=\"InputMapping_HostAxis_17_GuestOrientation\" value=\"0\" />\n"
              "    <boolean name=\"InputMapping_HostAxis_17_Inverted\" value=\"false\" />\n"
              "    <int name=\"InputMapping_HostAxis_18_GuestButton\" value=\"774\" />\n"
              "    <int name=\"InputMapping_HostAxis_18_GuestOrientation\" value=\"0\" />\n"
              "    <boolean name=\"InputMapping_HostAxis_18_Inverted\" value=\"false\" />\n</map>\n");
    ReaderEnv e;
    e.root = root;
    e.dev = gammapadDev();
    m = rows(build(e, c, pad, cat()), pad);
    EXPECT_EQ("L2", m["btn-l"]);
    EXPECT_EQ("R2", m["btn-r"]);
    EXPECT_NE("L2", m["btn-zl"]);
    EXPECT_NE("R2", m["btn-zr"]);
    // An unbound axis (-1, Azahar's "clear") presses nothing.
    writeFile(root + "/data/data/org.azahar_emu.azahar/shared_prefs/org.azahar_emu.azahar_preferences.xml",
              "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
              "    <int name=\"InputMapping_HostAxis_97\" value=\"700\" />\n"
              "    <int name=\"InputMapping_HostAxis_17_GuestButton\" value=\"-1\" />\n</map>\n");
    m = rows(build(e, c, pad, cat()), pad);
    EXPECT_NE("L2", m["btn-zl"]);
    EXPECT_NE("L2", m["btn-l"]);
}

TEST(ButtonMapXboxPad, PpssppDefaultsUseTheTriggerAxes) {
    for (const PadModel& pad : {cube(true), cube(false)}) {
        const MapResult r = build(env("ppsspp/nosection", pad.viaGammapad ? gammapadDev() : cubeDev()),
                                  game("ppsspp", "psp"), pad, cat());
        EXPECT_EQ(Source::kDefaults, r.source);
        auto h = hotkeys(r);
        EXPECT_EQ("R2", h["Fast forward (hold)"]) << pad.viaGammapad;
        EXPECT_EQ("L2", h["Pause menu"]) << pad.viaGammapad;
    }
    nanotest::TempDir t("bmapppd");
    ReaderEnv e;
    e.root = realDir(t);
    const ReadResult rr = readPpsspp(e, game("ppsspp", "psp"));
    for (const auto& hk : rr.hotkeys)
        for (const auto& in : hk.chord) {
            EXPECT_FALSE(in == Input::key(akey::kL2)) << hk.action;
            EXPECT_FALSE(in == Input::key(akey::kR2)) << hk.action;
        }
    // The owner's controls.ini keeps 10-104/10-105 beside the axes: the axes show, the keys add nothing.
    const MapResult s = build(env("ppsspp/shipped", gammapadDev()), game("ppsspp", "psp"), cube(true), cat());
    EXPECT_EQ("R2", hotkeys(s)["Fast forward (hold)"]);
    EXPECT_EQ("L2", hotkeys(s)["Pause menu"]);
}

TEST(ButtonMapXboxPad, EmulatorsThatPressTheKeyFromTheAxis) {
    const PadModel pad = cube(true);
    const DeviceId dev = gammapadDev();
    // ARMSX2: pad.map.l2 = 104 is pressed by LTRIGGER/BRAKE; a hotkey on 105 by the right trigger.
    nanotest::TempDir t("bmapaxkey");
    const std::string root = realDir(t);
    writeFile(root + "/data/data/com.armsx2/shared_prefs/ARMSX2.xml",
              "<?xml version='1.0' encoding='utf-8' standalone='yes' ?>\n<map>\n"
              "    <int name=\"pad.fastforward.keycode\" value=\"105\" />\n</map>\n");
    ReaderEnv e;
    e.root = root;
    e.dev = dev;
    MapResult r = build(e, game("armsx2", "ps2"), pad, cat());
    EXPECT_EQ("L2", rows(r, pad)["btn-l2"]);
    EXPECT_EQ("R2", rows(r, pad)["btn-r2"]);
    EXPECT_EQ("R2", hotkeys(r)["Fast forward (hold)"]);
    // Joey64: Z = "k104" is the left trigger past Stick feel's threshold; Select + R2 fast-forwards.
    r = build(env("joey64/seeded", dev), game("joey64", "n64"), pad, cat());
    EXPECT_EQ("L2", rows(r, pad)["btn-z"]);
    writeFile(root + "/data/data/com.joeysretro.joey64/files/controls/all.json",
              "{\"version\": 1, \"players\": [{\"device\": {\"kind\": \"builtin\"}, \"buttons\": {\"Z\": \"k104\"}}]}");
    r = build(e, game("joey64", "n64"), pad, cat());
    EXPECT_EQ("Select + R2", hotkeys(r)["Fast forward"]);   // no hotkeys.json: Joey64's defaults
    writeFile(root + "/data/data/com.joeysretro.joey64/files/controls/hotkeys.json",
              "{\"button\": 109, \"rewindOn\": true, \"keys\": {\"Rewind\": 104, \"Save\": 105}, \"alone\": [\"Save\"]}");
    r = build(e, game("joey64", "n64"), pad, cat());
    EXPECT_EQ("Select + L2", hotkeys(r)["Rewind"]);
    EXPECT_EQ("R2", hotkeys(r)["Save state"]);
    // hakuX's defaults: LT/RT on the axis and the key.
    r = build(env("hakux/profiles", DeviceId()), game("hakux", "xbox"), pad, cat());
    EXPECT_EQ(Source::kDefaults, r.source);
    EXPECT_EQ("L2", rows(r, pad)["btn-lt"]);
    EXPECT_EQ("R2", rows(r, pad)["btn-rt"]);
}

// Dolphin started outside Nano (its own game list), so its game is not known: Wii Remote 1 first,
// whatever the folder name defaults to, with the GameCube pad as a view of its own; with no Wii
// Remote bound but a GameCube pad, that pad.
TEST(ButtonMapDolphin, GameNotKnownShowsWiiRemote1AndTheGameCubePad) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    ContextInputs in;
    in.where = Where::kOverGame;
    in.fgPkg = "org.dolphinemu.dolphinemu";
    in.profiles = {{"dolphin", {"org.dolphinemu.dolphinemu"}}, {"ppsspp", {"org.ppsspp.ppsspp"}}};
    in.launchApp = "org.ppsspp.ppsspp";   // the last Nano launch was another emulator's
    in.launchSystem = "psp";
    const Context c = resolveContext(in, cat());
    ASSERT_EQ("dolphin", c.emulator);
    EXPECT_TRUE(c.gameUnknown);
    ReaderEnv e = wiiEnv(t, asWiimote1(wiiProfile("nunchuk")));
    const std::string gc = slurp(nanotest::fixture(
        "buttonmap/dolphin/axis/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini"));
    writeFile(e.root + kWiiCfg + "/GCPadNew.ini", gc);
    MapResult r = build(e, c, pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_EQ("wii", r.drawing);
    EXPECT_TRUE(hasNote(r.headerNotes, "Game not known: Dolphin's global settings shown"));
    ASSERT_EQ(1u, r.views.size());
    EXPECT_EQ("GameCube pad", r.views[0].title);
    // Wii Remote 1 bound to nothing (the owner's file before the fill): the GameCube pad.
    nanotest::TempDir u("bmapwii");
    ReaderEnv f = wiiEnv(u, slurp(nanotest::fixture("dolphinwii/owner/WiimoteNew.ini")));
    writeFile(f.root + kWiiCfg + "/GCPadNew.ini", gc);
    r = build(f, c, pad, cat());
    EXPECT_EQ(Source::kConfig, r.source);
    EXPECT_EQ("gamecube", r.drawing);
    EXPECT_TRUE(hasNote(r.headerNotes, "Game not known: Dolphin's global settings shown"));
    // Neither: Wii Remote 1, not mapped.
    nanotest::TempDir v("bmapwii");
    r = build(wiiEnv(v, slurp(nanotest::fixture("dolphinwii/owner/WiimoteNew.ini"))), c, pad, cat());
    EXPECT_EQ(Source::kNotMapped, r.source);
    EXPECT_EQ("Dolphin > Settings > Wii Input", r.notMappedWhere);
    // A GameCube game Nano launched, with the same files: the GameCube pad only.
    nanotest::TempDir w("bmapwii");
    ReaderEnv g = wiiEnv(w, asWiimote1(wiiProfile("nunchuk")));
    writeFile(g.root + kWiiCfg + "/GCPadNew.ini", gc);
    writeFile(g.root + "/data/media/0/ROMs/gc/fzero.iso", discImage("GFZE01", 0, false));
    r = build(g, game("dolphin", "gc", "", "/storage/emulated/0/ROMs/gc/fzero.iso"), pad, cat());
    EXPECT_EQ("gamecube", r.drawing);
    EXPECT_TRUE(r.views.empty());
}

// Mario Galaxy's mode switch is the orientation setting bound to toggle(`Button L3`): a row like the
// hotkey's; a plain True or False is none.
TEST(ButtonMapDolphin, AnOrientationSettingBoundToAnInput) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    std::string s = asWiimote1(wiiProfile("nunchuk"));
    s.insert(s.find("Extension = "), "Options/Upright Wiimote = toggle(`Button L3`)\nOptions/Sideways Wiimote = False\n");
    auto m = rows(build(wiiEnv(t, s), game("dolphin", "wii"), pad, cat()), pad);
    EXPECT_EQ("L3", m["Upright on/off"]);
    EXPECT_EQ(0u, m.count("Sideways on/off"));
}

// ---- wiibmap53: per-game labels (NanoButtonLabels.h) and the Wii games' actions (games.json) ----

namespace {

// A Wii game launched through Nano: its disc, Thimsy's profile for it named by its 3-letter GameSettings
// file (as Nano writes them while Wii Layouts is on; profileName "" writes none), Wii Remote 1 as wiimote1,
// Thimsy's table (test/fixtures/dolphinwii) and the user's labels.
struct WiiGame {
    ReaderEnv env;
    Context ctx;
};
WiiGame wiiGame(const nanotest::TempDir& t, const std::string& id6, const std::string& stem, const std::string& profileName,
                const std::string& wiimote1 = std::string(), const bmap::labels::LabelMap& user = {}) {
    WiiGame g;
    g.env = wiiEnv(t, wiimote1.empty() ? asWiimote1(wiiProfile("nunchuk")) : wiimote1);
    if (!profileName.empty()) {
        writeFile(g.env.root + kWiiCfg + "/Profiles/Wiimote/" + profileName + ".ini", wiiProfile(stem));
        writeFile(g.env.root + kWiiGs + "/" + id6.substr(0, 3) + ".ini",
                  "# Thimsy game settings v1\n[Controls]\nWiimoteProfile1 = " + profileName + "\n");
    }
    writeFile(g.env.root + "/data/media/0/ROMs/wii/game.iso", discImage(id6, 0, true));
    g.env.wiiDataDir = nanotest::fixture("dolphinwii");
    g.env.labelsWritable = true;
    const std::string key = "dolphin:" + id6.substr(0, 3);
    g.env.labelsFor = [user, key](const std::string& k) { return k == key ? user : bmap::labels::LabelMap(); };
    g.ctx = game("dolphin", "wii", "", "/storage/emulated/0/ROMs/wii/game.iso");
    return g;
}

const Row* labelRow(const MapResult& r, const std::string& name) {
    for (const auto& row : r.rows)
        if ((row.consoleId.empty() ? row.consoleName : row.consoleId) == name) return &row;
    return nullptr;
}
std::string labelOf(const MapResult& r, const std::string& name) {
    const Row* row = labelRow(r, name);
    return row ? row->label() : std::string("(no row)");
}

}  // namespace

// Case 8: Super Mario Galaxy with its profile: the motions with what they do, the key and editing.
TEST(ButtonMapLabels, WiiMarioGalaxyActions) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    const WiiGame g = wiiGame(t, "RMGE01", "mario_galaxy", "Thimsy Mario Galaxy");
    const MapResult r = build(g.env, g.ctx, pad, cat());
    EXPECT_EQ("dolphin:RMG", r.gameKey);
    EXPECT_TRUE(r.labelsEditable);
    EXPECT_EQ("Spin", labelOf(r, "Shake"));
    EXPECT_EQ("Jump", labelOf(r, "btn-a"));
    EXPECT_EQ("Shoot Star Bits", labelOf(r, "btn-b"));
    EXPECT_EQ("Tilt mode", labelOf(r, "Upright on/off"));
    EXPECT_EQ("Star Pointer", labelOf(r, "Pointer"));
    EXPECT_EQ("Move", labelOf(r, "stick-l"));      // the Nunchuk stick's group, folded
    EXPECT_EQ("Crouch", labelOf(r, "btn-z"));
    const Row* shake = labelRow(r, "Shake");
    ASSERT_NE(nullptr, shake);
    EXPECT_EQ("Shake", shake->control);
    EXPECT_EQ("R1", rowKeys(*shake, pad));
    EXPECT_TRUE(shake->labelUser.empty());
    const Row* a = labelRow(r, "btn-a");
    ASSERT_NE(nullptr, a);
    EXPECT_EQ("Buttons/A", a->control);
    // The same game, another region: the same key.
    nanotest::TempDir u("bmapwiil");
    EXPECT_EQ("dolphin:RMG", build(wiiGame(u, "RMGP01", "mario_galaxy", "Thimsy Mario Galaxy").env,
                                   wiiGame(u, "RMGP01", "mario_galaxy", "Thimsy Mario Galaxy").ctx, pad, cat()).gameKey);
}

// Case 9: Mario Super Sluggers: Swing is two rows, forward on R2 and back on R1.
TEST(ButtonMapLabels, WiiSluggersSwingSplit) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    const WiiGame g = wiiGame(t, "RMBE01", "sluggers", "Thimsy Sluggers");
    const MapResult r = build(g.env, g.ctx, pad, cat());
    EXPECT_EQ(nullptr, labelRow(r, "Swing"));
    const Row* fwd = labelRow(r, "Swing forward");
    const Row* back = labelRow(r, "Swing back");
    ASSERT_NE(nullptr, fwd);
    ASSERT_NE(nullptr, back);
    EXPECT_EQ("R2", rowKeys(*fwd, pad));
    EXPECT_EQ("Swing, pitch, throw", fwd->label());
    EXPECT_EQ("Swing/Forward", fwd->control);
    EXPECT_EQ("R1", rowKeys(*back, pad));
    EXPECT_EQ("Charge", back->label());
    EXPECT_EQ("", labelOf(r, "Tilt"));   // the manual curves pitches with the Nunchuk stick
    EXPECT_EQ("Move, curve pitch", labelOf(r, "stick-l"));
}

// Need for Speed: ProStreet: sideways at first in the table's eyes too, so its labels show.
TEST(ButtonMapLabels, WiiProStreetLabels) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    const WiiGame g = wiiGame(t, "RNPE69", "prostreet", "Thimsy ProStreet");
    const MapResult r = build(g.env, g.ctx, pad, cat());
    EXPECT_EQ("wii_sideways", r.drawing);
    EXPECT_EQ("Drag race grip", labelOf(r, "Sideways on/off"));
    EXPECT_EQ("Shift gear", labelOf(r, "Swing"));
    EXPECT_EQ("Nitrous, drag gas", labelOf(r, "btn-b"));
    EXPECT_FALSE(hasNote(r.headerNotes, "In-game actions are for Thimsy's layout for this game"));
}

// Mario Party 8: what L3 does is labelled as Mario Galaxy's toggle is.
TEST(ButtonMapLabels, WiiPartyTurnsTheRemote) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    const WiiGame g = wiiGame(t, "RM8E01", "party", "Thimsy Party");
    const MapResult r = build(g.env, g.ctx, pad, cat());
    EXPECT_EQ("dolphin:RM8", r.gameKey);
    EXPECT_EQ("Turn remote", labelOf(r, "Sideways on/off"));
}

// Case 10: Skyward Sword: the stick's swing is the sword, R3's thrust its own row; the D-pad's Down
// calls Fi, so the D-pad's four rows stay apart (only folded when all four do the same).
TEST(ButtonMapLabels, WiiSkywardSwordSplit) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    const WiiGame g = wiiGame(t, "SOUE01", "skyward_sword", "Thimsy Skyward Sword");
    const MapResult r = build(g.env, g.ctx, pad, cat());
    const Row* swing = labelRow(r, "Swing");
    const Row* thrust = labelRow(r, "Swing forward");
    ASSERT_NE(nullptr, swing);
    ASSERT_NE(nullptr, thrust);
    EXPECT_EQ("Sword", swing->label());
    EXPECT_EQ("Swing", swing->control);
    EXPECT_EQ("Right stick", rowKeys(*swing, pad));
    EXPECT_EQ("Thrust", thrust->label());
    EXPECT_EQ("R3", rowKeys(*thrust, pad));
    EXPECT_EQ(nullptr, labelRow(r, "dpad"));
    EXPECT_EQ("Call Fi", labelOf(r, "dpad-down"));
    EXPECT_EQ("", labelOf(r, "dpad-up"));
    EXPECT_EQ("Dowse, look", labelOf(r, "btn-c"));
    // An estimate (Tilt "Balance") waits for the Cube (owner question Q7).
    EXPECT_EQ("", labelOf(r, "Tilt"));
}

// Case 6 in a reader: Twilight Princess: Midna on D-pad Up, items on the other three.
TEST(ButtonMapLabels, WiiTwilightPrincessDpad) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    const WiiGame g = wiiGame(t, "RZDE01", "twilight_princess", "Thimsy Twilight Princess");
    const MapResult r = build(g.env, g.ctx, pad, cat());
    EXPECT_EQ("Midna", labelOf(r, "dpad-up"));
    for (const char* d : {"dpad-down", "dpad-left", "dpad-right"}) EXPECT_EQ("Items", labelOf(r, d)) << d;
    EXPECT_EQ("Sword", labelOf(r, "Shake"));
    EXPECT_EQ("Spin attack", labelOf(r, "Nunchuk shake"));
}

// Case 11: Thimsy's actions are for the kind of layout of Thimsy's profile for the game.
TEST(ButtonMapLabels, WiiActionsOnlyForTheSameKindOfLayout) {
    const PadModel pad = cube(true);
    {   // A "default" game: Wii Remote 1 is Thimsy Nunchuk whether Wii Layouts is on or off.
        nanotest::TempDir t("bmapwiil");
        const WiiGame g = wiiGame(t, "RUUE01", "nunchuk", "");
        const MapResult r = build(g.env, g.ctx, pad, cat());
        EXPECT_EQ("Talk, use", labelOf(r, "btn-a"));
        EXPECT_EQ("Walk", labelOf(r, "stick-l"));
        EXPECT_FALSE(hasNote(r.headerNotes, "In-game actions are for Thimsy's layout for this game"));
    }
    {   // Donkey Kong Country Returns is sideways; with Wii Layouts off it plays on the Nunchuk layout.
        nanotest::TempDir t("bmapwiil");
        const WiiGame g = wiiGame(t, "SF8E01", "sideways", "");
        const MapResult r = build(g.env, g.ctx, pad, cat());
        EXPECT_TRUE(hasNote(r.headerNotes, "In-game actions are for Thimsy's layout for this game"));
        for (const auto& row : r.rows) EXPECT_EQ("", row.labelDefault) << row.consoleName;
        // With it on: its sideways profile, and the actions.
        nanotest::TempDir u("bmapwiil");
        const WiiGame on = wiiGame(u, "SF8E01", "sideways", "Thimsy Sideways");
        const MapResult r2 = build(on.env, on.ctx, pad, cat());
        EXPECT_EQ("Jump", labelOf(r2, "btn-2"));
        EXPECT_EQ("Roll, pound, blow", labelOf(r2, "Shake"));
    }
    {   // The user's own Classic layout for a Nunchuk game: none of Thimsy's, but the user's labels show.
        nanotest::TempDir t("bmapwiil");
        const WiiGame g = wiiGame(t, "RUUE01", "nunchuk", "", asWiimote1(wiiProfile("classic")),
                                  {{"Classic/Buttons/A", "Talk"}});
        const MapResult r = build(g.env, g.ctx, pad, cat());
        EXPECT_TRUE(hasNote(r.headerNotes, "In-game actions are for Thimsy's layout for this game"));
        EXPECT_EQ("Talk", labelOf(r, "btn-a"));
        const Row* a = labelRow(r, "btn-a");
        ASSERT_NE(nullptr, a);
        EXPECT_EQ("", a->labelDefault);
        EXPECT_EQ("Talk", a->labelUser);
    }
}

// Case 12: the user's label wins over Thimsy's, and splits a motion row by itself.
TEST(ButtonMapLabels, UserLabelsWinAndSplit) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    const WiiGame g = wiiGame(t, "RMGE01", "mario_galaxy", "Thimsy Mario Galaxy", std::string(),
                              {{"Shake", "Spin attack"}, {"Tilt/Left", "Lean left"}});
    const MapResult r = build(g.env, g.ctx, pad, cat());
    const Row* shake = labelRow(r, "Shake");
    ASSERT_NE(nullptr, shake);
    EXPECT_EQ("Spin attack", shake->label());
    EXPECT_EQ("Spin", shake->labelDefault);
    const Row* left = labelRow(r, "Tilt left");
    ASSERT_NE(nullptr, left);
    EXPECT_EQ("Lean left", left->labelUser);
    EXPECT_EQ("Balance", left->labelDefault);   // Thimsy's for the group
    EXPECT_EQ("Tilt/Left", left->control);
    const Row* tilt = labelRow(r, "Tilt");
    ASSERT_NE(nullptr, tilt);
    EXPECT_EQ("Balance", tilt->label());
}

// Case 13: a game not known: nothing to edit, no labels, and why.
TEST(ButtonMapLabels, UnknownGameIsNotEditable) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    WiiGame g = wiiGame(t, "RMGE01", "mario_galaxy", "Thimsy Mario Galaxy");
    g.ctx.romPath.clear();
    g.ctx.gameUnknown = true;
    const MapResult r = build(g.env, g.ctx, pad, cat());
    EXPECT_EQ("", r.gameKey);
    EXPECT_FALSE(r.labelsEditable);
    EXPECT_EQ("Game not known: labels can't be set here", r.labelsWhyNot);
    for (const auto& row : r.rows) EXPECT_EQ("", row.label()) << row.consoleName;
    // Known, with the card out: shown, not editable, and why.
    nanotest::TempDir u("bmapwiil");
    WiiGame out = wiiGame(u, "RMGE01", "mario_galaxy", "Thimsy Mario Galaxy");
    out.env.labelsWritable = false;
    out.env.labelsWhyNot = "Put in the microSD card with your games to change labels";
    const MapResult r2 = build(out.env, out.ctx, pad, cat());
    EXPECT_FALSE(r2.labelsEditable);
    EXPECT_EQ("Put in the microSD card with your games to change labels", r2.labelsWhyNot);
}

// Case 14: an action on a control the layout leaves unbound gives no label (and no row).
TEST(ButtonMapLabels, ActionOnAnUnboundControlIsIgnored) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    WiiGame g = wiiGame(t, "RMGE01", "nunchuk", "");
    const std::string data = realDir(t) + "/wiidata";
    writeFile(data + "/profiles/nunchuk.ini", slurp(nanotest::fixture("dolphinwii/profiles/nunchuk.ini")));
    writeFile(data + "/games.json",
              "{\"games\":[{\"id3\":\"RMG\",\"profile\":\"default\",\"actions\":[{\"control\":\"Swing\",\"action\":\"Slash\","
              "\"basis\":\"known\"},{\"control\":\"Classic/Buttons/A\",\"action\":\"Jump\",\"basis\":\"known\"},"
              "{\"control\":\"Buttons/1\",\"action\":\"Map\",\"basis\":\"known\"}]}],"
              "\"profiles\":[{\"name\":\"Thimsy Nunchuk\",\"file\":\"profiles/nunchuk.ini\"}]}");
    g.env.wiiDataDir = data;
    const MapResult r = build(g.env, g.ctx, pad, cat());
    EXPECT_EQ(nullptr, labelRow(r, "Swing"));
    EXPECT_EQ("", labelOf(r, "btn-a"));
    EXPECT_EQ("Map", labelOf(r, "btn-1"));
    for (const auto& row : r.rows) EXPECT_NE("Slash", row.label());
}

// Case 15: the GameCube pad's rows have ids of their own.
TEST(ButtonMapLabels, GameCubeRowsHaveTheirOwnIds) {
    nanotest::TempDir t("bmapwiil");
    const PadModel pad = cube(true);
    ReaderEnv e = wiiEnv(t, asWiimote1(wiiProfile("nunchuk")));
    writeFile(e.root + kWiiCfg + "/GCPadNew.ini", slurp(nanotest::fixture(
        "buttonmap/dolphin/axis/data/media/0/Android/data/org.dolphinemu.dolphinemu/files/Config/GCPadNew.ini")));
    writeFile(e.root + "/data/media/0/ROMs/gc/melee.iso", discImage("GALE01", 0, false));
    e.labelsFor = [](const std::string& k) {
        return k == "dolphin:GAL" ? bmap::labels::LabelMap{{"GCPad/Buttons/A", "Attack"}, {"Buttons/A", "Wrong"}}
                                  : bmap::labels::LabelMap();
    };
    const MapResult r = build(e, game("dolphin", "gc", "", "/storage/emulated/0/ROMs/gc/melee.iso"), pad, cat());
    EXPECT_EQ("dolphin:GAL", r.gameKey);
    bool any = false;
    for (const auto& row : r.rows) {
        EXPECT_EQ(0u, row.control.compare(0, 6, "GCPad/")) << row.control;
        any = true;
    }
    EXPECT_TRUE(any);
    EXPECT_EQ("Attack", labelOf(r, "btn-a"));
}

// Case 16: an arcade game's names are Thimsy's labels of its game buttons; the console column is the
// panel's own; a user's label on game button 2 follows it to another pad button.
TEST(ButtonMapLabels, ArcadeNamesAreDefaults) {
    const PadModel pad = cube();
    const Context sf2 = game("retroarch", "arcade", "fbneo", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    nanotest::TempDir t("bmaparcl");
    ReaderEnv e = arcadeEnv(t, {});
    e.labelsFor = [](const std::string& k) {
        return k == "arcade:sf2" ? bmap::labels::LabelMap{{"button2", "Mid Punch"}} : bmap::labels::LabelMap();
    };
    MapResult r = build(e, sf2, pad, cat());
    EXPECT_EQ("arcade:sf2", r.gameKey);
    const Row* b1 = rowFor(r, "btn-1");
    ASSERT_NE(nullptr, b1);
    EXPECT_EQ("1", b1->consoleName);
    EXPECT_EQ("Weak Punch", b1->labelDefault);
    EXPECT_EQ("button1", b1->control);
    EXPECT_TRUE(b1->labelTranslatable);
    const Row* b2 = rowFor(r, "btn-2");
    ASSERT_NE(nullptr, b2);
    EXPECT_EQ("Mid Punch", b2->label());
    EXPECT_EQ("Y", rows(r, pad)["btn-1"]);
    // FinalBurn Neo's macro: "Macro" in the console column, its name the label.
    const Row* macro = rowFor(r, "3x Punch");
    ASSERT_NE(nullptr, macro);
    EXPECT_EQ("Macro", macro->consoleName);
    EXPECT_EQ("pad:l2", macro->control);
    // The coin and start rows have no label.
    const Row* coin = rowFor(r, "btn-coin");
    ASSERT_NE(nullptr, coin);
    EXPECT_EQ("coin", coin->control);
    EXPECT_EQ("", coin->label());
    // Modern (517): game button 2 on another pad button, the user's label with it.
    nanotest::TempDir u("bmaparcl");
    ReaderEnv m = arcadeEnv(u, {{kFbRemaps + "sf2.rmp", "input_libretro_device_p1 = \"517\"\n"}});
    m.labelsFor = e.labelsFor;
    r = build(m, sf2, pad, cat());
    b2 = rowFor(r, "btn-2");
    ASSERT_NE(nullptr, b2);
    EXPECT_EQ("Mid Punch", b2->label());
    EXPECT_EQ("button2", b2->control);
    // MAME's pedals on the driving panel: the panel's pedal, the game's name for it.
    nanotest::TempDir v("bmaparcl");
    const ReaderEnv d = arcadeEnv(v, {{kArcCfg + "/MAME/MAME.opt", "mame_buttons_profiles = \"enabled\"\n"}});
    r = build(d, game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/outrun.zip"), pad, cat());
    const Row* gas = rowFor(r, "pedal-gas");
    ASSERT_NE(nullptr, gas);
    EXPECT_EQ("Accelerate", gas->labelDefault);
    EXPECT_EQ("pad:r2", gas->control);
}

// Case 17: a PSP game's key is its disc id.
TEST(ButtonMapLabels, PpssppKeyFromTheDisc) {
    nanotest::TempDir t("bmappspl");
    ReaderEnv e;
    e.root = realDir(t);
    writeFile(e.root + "/data/media/0/ROMs/psp/Game.iso", tinyPspIso("ULUS-10041|0001|G"));
    const MapResult r = build(e, game("ppsspp", "psp", "", "/storage/emulated/0/ROMs/psp/Game.iso"), cube(), cat());
    EXPECT_EQ("psp:ULUS10041", r.gameKey);
    EXPECT_FALSE(r.labelsEditable);   // nothing can write here (labelsWritable off)
}

// Cases 6 and 7: a D-pad's four rows fold into one only when the four have the same label; with no
// labels anywhere the rows are as before wiibmap53 (the user's labels by the anchor ids, "dpad" the group).
TEST(ButtonMapLabels, DpadFoldsOnlyWithOneLabelAndNoLabelsChangeNothing) {
    ReaderEnv e = env("retroarch/shipped");
    const Context c = game("retroarch", "snes", "snes9x", "/storage/emulated/0/ROMs/snes/Super Mario World.sfc");
    const PadModel pad = cube();
    const MapResult plain = build(e, c, pad, cat());
    EXPECT_EQ("snes:super mario world", plain.gameKey);
    bmap::labels::LabelMap user;
    e.labelsFor = [&user](const std::string&) { return user; };
    MapResult r = build(e, c, pad, cat());
    ASSERT_EQ(plain.rows.size(), r.rows.size());
    for (size_t i = 0; i < r.rows.size(); i++) {
        EXPECT_EQ(plain.rows[i].consoleId, r.rows[i].consoleId);
        EXPECT_EQ(plain.rows[i].consoleName, r.rows[i].consoleName);
        EXPECT_EQ(rowKeys(plain.rows[i], pad), rowKeys(r.rows[i], pad));
        EXPECT_EQ("", r.rows[i].label());
    }
    ASSERT_NE(nullptr, rowFor(r, "dpad"));
    EXPECT_EQ("dpad", rowFor(r, "dpad")->control);
    user = {{"dpad", "Move"}, {"btn-b", "Jump"}};
    r = build(e, c, pad, cat());
    ASSERT_NE(nullptr, rowFor(r, "dpad"));
    EXPECT_EQ("Move", rowFor(r, "dpad")->label());
    EXPECT_EQ("Jump", rowFor(r, "btn-b")->labelUser);
    user = {{"dpad", "Move"}, {"dpad-up", "Look up"}};
    r = build(e, c, pad, cat());
    EXPECT_EQ(nullptr, rowFor(r, "dpad"));
    ASSERT_NE(nullptr, rowFor(r, "dpad-up"));
    EXPECT_EQ("Look up", rowFor(r, "dpad-up")->label());
    EXPECT_EQ("Move", rowFor(r, "dpad-left")->label());
}

// YabaSanshiro 2's Linux frontend: its keymap_v2.json (the app's keys, SDL names),
// defaults when absent, the note when unreadable (CU-YABA2-LINUX-1).
TEST(ButtonMapLinux, YabaSanshiro2Keymap) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    ReaderEnv e = linuxEnvAt(r);
    ReadResult rr = readEmulator(e, yabaGame(), cat());
    EXPECT_EQ(Source::kDefaults, rr.source);
    EXPECT_EQ("YabaSanshiro 2", rr.emulatorName);
    EXPECT_FALSE(bind(rr, "btn-a")->in.empty());
    // The Linux frontend has no in-game menu: no MENU key, no Start+X+Y+Z chord.
    EXPECT_TRUE(rr.hotkeys.empty());
    writeFile(r + "/storage/.config/yabasanshiro2/keymap_v2.json",
              "{\"BUTTON_A\":\"b\",\"BUTTON_B\":\"a\",\"MENU\":\"back\"}");
    rr = readEmulator(e, yabaGame(), cat());
    EXPECT_EQ(Source::kConfig, rr.source);
    EXPECT_NE(bind(rr, "btn-a")->in, bind(rr, "btn-b")->in);
    EXPECT_TRUE(rr.hotkeys.empty());
    writeFile(r + "/storage/.config/yabasanshiro2/keymap_v2.json", "{broken");
    rr = readEmulator(e, yabaGame(), cat());
    EXPECT_EQ(Source::kDefaults, rr.source);
    EXPECT_TRUE(hasNoteIn(rr.notes, "Settings file not readable by YabaSanshiro 2, defaults shown"));
}

// The values the frontend takes (yaba_linux_config.h's yabaPadName) and what it plays for each.
TEST(ButtonMapLinux, YabaSanshiro2KeymapValues) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    const ReaderEnv e = linuxEnvAt(r);
    const std::string keymap = r + "/storage/.config/yabasanshiro2/keymap_v2.json";
    const ReadResult defaults = readEmulator(e, yabaGame(), cat());
    // No SDL name, another type, or a repeated key ending in one: the slot's default, or the last name.
    writeFile(keymap, "{\"BUTTON_A\":\"zz\",\"BUTTON_B\":96,\"BUTTON_X\":\"y\",\"BUTTON_X\":\"zz\"}");
    ReadResult rr = readEmulator(e, yabaGame(), cat());
    EXPECT_EQ(Source::kConfig, rr.source);
    EXPECT_EQ(bind(defaults, "btn-a")->in, bind(rr, "btn-a")->in);
    EXPECT_EQ(bind(defaults, "btn-b")->in, bind(rr, "btn-b")->in);
    EXPECT_EQ(bind(defaults, "btn-y")->in, bind(rr, "btn-x")->in);
    // A stick on a button: its positive side. A name with no input on Thimsy Gamepad: none shown.
    writeFile(keymap, "{\"BUTTON_A\":\"rightx\",\"BUTTON_B\":\"righty\",\"BUTTON_X\":\"leftx\","
                      "\"BUTTON_Y\":\"lefty\",\"BUTTON_C\":\"paddle1\",\"BUTTON_Z\":\"touchpad\"}");
    rr = readEmulator(e, yabaGame(), cat());
    EXPECT_EQ(std::vector<Input>{Input::evAbs(0x03, 1)}, bind(rr, "btn-a")->in);
    EXPECT_EQ(std::vector<Input>{Input::evAbs(0x04, 1)}, bind(rr, "btn-b")->in);
    EXPECT_EQ(std::vector<Input>{Input::evAbs(0x00, 1)}, bind(rr, "btn-x")->in);
    EXPECT_EQ(std::vector<Input>{Input::evAbs(0x01, 1)}, bind(rr, "btn-y")->in);
    EXPECT_TRUE(bind(rr, "btn-c")->in.empty());
    EXPECT_TRUE(bind(rr, "btn-z")->in.empty());
}

// bmapsize56 on the Linux builds' own files: read up to 16 MB, and one that is there but unread is
// said to be, never shown as the defaults.
TEST(ButtonMapLinux, SettingsFilesPastOneMegabyteAndUnread) {
    {
        nanotest::TempDir t("bmaplinux");
        const std::string r = realDir(t);
        const std::string keymap = r + "/storage/.config/yabasanshiro2/keymap_v2.json";
        writeFile(keymap, "{\"BUTTON_A\":\"b\",\"BUTTON_B\":\"a\"}");
        const ReadResult small = readEmulator(linuxEnvAt(r), yabaGame(), cat());
        growPast(keymap, 2u << 20);
        const ReadResult rr = readEmulator(linuxEnvAt(r), yabaGame(), cat());
        EXPECT_EQ(Source::kConfig, rr.source);
        EXPECT_EQ(bind(small, "btn-a")->in, bind(rr, "btn-a")->in);
    }
    const struct { const char* file; const char* emulator; const char* console; const char* name; } kUnread[] = {
        {"/storage/.config/yabasanshiro2/keymap_v2.json", "yabasanshiro2", "saturn", "YabaSanshiro 2"},
        {"/storage/.config/mupen64plus/mupen64plus.cfg", "mupen64plus-fz", "n64", "Mupen64Plus"},
    };
    for (const auto& c : kUnread) {
        nanotest::TempDir t("bmaplinux");
        const std::string r = realDir(t);
        const std::string note = std::string(c.name) + "'s settings file could not be read";
        ReadResult rr = readEmulator(linuxEnvAt(r), game(c.emulator, c.console), cat());
        EXPECT_NE(Source::kUnknown, rr.source) << c.name;   // no file
        EXPECT_FALSE(hasNoteIn(rr.notes, note.c_str())) << c.name;
        pastTheLimit(r + c.file);
        rr = readEmulator(linuxEnvAt(r), game(c.emulator, c.console), cat());
        EXPECT_EQ(Source::kUnknown, rr.source) << c.name;
        EXPECT_TRUE(rr.binds.empty()) << c.name;
        ASSERT_FALSE(rr.notes.empty()) << c.name;
        EXPECT_EQ(note, rr.notes[0]);
    }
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
    EXPECT_EQ("", rr.notMappedWhere);   // shown as "Map it in %s", and Mupen64Plus has no such place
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

// ---- bounds on what a file may add up to (the map is built on the menu's thread) ----

// A line of thousands of binds, chords or parts, or a JSON file of a million values, gives a row a
// person can read, and quickly.
TEST(ButtonMapRead, ManyBindsStayBounded) {
    nanotest::TempDir t("bmapmany");
    const std::string r = realDir(t);
    ReaderEnv e;
    e.root = r;
    e.dev = cubeDev();
    // PPSSPP: 3,000 chords and 3,000 keys on Cross, a chord of 100 parts on Circle.
    std::string cross = "10-96", circle = "10-96";
    for (int i = 0; i < 3000; i++) cross += ",10-" + std::to_string(1 + i) + ",10-96:10-" + std::to_string(1 + i);
    for (int i = 0; i < 100; i++) circle += ":10-97";
    writeFile(r + "/data/media/0/PSP/SYSTEM/controls.ini", "[ControlMapping]\nCross = " + cross + "\nCircle = " + circle + "\n");
    writeFile(r + "/data/media/0/PSP/SYSTEM/ppsspp.ini", "[General]\n");
    ReadResult rr = readPpsspp(e, game("ppsspp", "psp"));
    EXPECT_EQ(Source::kConfig, rr.source);
    const EmuBind* b = bind(rr, "btn-cross");
    ASSERT_NE(nullptr, b);
    ASSERT_FALSE(b->in.empty());
    EXPECT_EQ(Input::key(96), b->in[0]);
    EXPECT_EQ(64u, b->in.size());
    EXPECT_EQ(16u, b->chords.size());
    b = bind(rr, "btn-circle");
    ASSERT_NE(nullptr, b);
    EXPECT_TRUE(b->in.empty() && b->chords.empty());
    // WatermelonDS: too many values is a file it cannot use, said so.
    std::string many = "{\"inputMapper\": [], \"x\": [0";
    for (int i = 0; i < 200000; i++) many += ",0";
    writeFile(r + "/data/data/me.magnum.melondualds/files/controller_config.json", many + "]}");
    rr = readWatermelonDs(e, game("watermelonds", "nds"));
    EXPECT_EQ(Source::kDefaults, rr.source);
    EXPECT_TRUE(hasNoteIn(rr.notes, "Settings file not readable by WatermelonDS, defaults shown"));
}

// Mupen64Plus: parts that never close end the value; a value of thousands of parts gives one row.
TEST(ButtonMapLinux, Mupen64plusLongValues) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    std::string open = "button(0)", keys;
    for (int i = 0; i < 20000; i++) open += "key(";
    for (int i = 0; i < 5000; i++) keys += "key(k" + std::to_string(i) + ")";
    writeFile(r + "/storage/.config/mupen64plus/mupen64plus.cfg",
              "[Input-SDL-Control1]\nmode = 0\nA Button = \"" + open + "\"\nB Button = \"" + keys + "\"\n");
    const ReadResult rr = readM64PlusFz(linuxEnvAt(r), game("mupen64plus-fz", "n64"));
    const EmuBind* a = bind(rr, "btn-a");
    const EmuBind* b = bind(rr, "btn-b");
    ASSERT_TRUE(a && b);
    EXPECT_EQ((std::vector<Input>{Input::evKey(0x130)}), a->in);
    EXPECT_EQ(64u, b->in.size());
}

// Dolphin: an alternative that cannot be shown puts the whole expression there, once, and leaves what
// another key of the same button gave.
TEST(ButtonMapDolphin, GuardAloneAmongAlternatives) {
    EmuBind b;
    dolphinExpression("`Button L1`", &b);
    dolphinExpression("`Button A` | !`Button R1`", &b);
    EXPECT_EQ("advanced", b.note);
    ASSERT_EQ(2u, b.in.size());
    EXPECT_EQ(Input::key(102), b.in[0]);
    EXPECT_EQ(Input::other("`Button A` | !`Button R1`"), b.in[1]);
}

// The GameCube pad's view in a Wii game says when its binds are another pad's, as the main map does.
TEST(ButtonMapDolphin, GameCubeViewOfAnotherPad) {
    nanotest::TempDir t("bmapwii");
    const PadModel pad = cube(true);
    ReaderEnv e = wiiEnv(t, asWiimote1(wiiProfile("nunchuk")));
    ASSERT_NE("Some Other Pad", e.dev.name);
    writeFile(e.root + kWiiCfg + "/GCPadNew.ini", "[GCPad1]\nDevice = Android/3/Some Other Pad\nButtons/A = `Button A`\n");
    writeFile(e.root + "/data/media/0/ROMs/wii/kart.iso", discImage("RMCE01", 0, true));
    writeFile(e.root + kWiiGs + "/RMCE01.ini", "[Core]\nSIDevice0 = 6\n");
    const MapResult r = build(e, game("dolphin", "wii", "", "/storage/emulated/0/ROMs/wii/kart.iso"), pad, cat());
    ASSERT_EQ(1u, r.views.size());
    EXPECT_TRUE(hasNoteIn(r.views[0].headerNotes, "Bound to Some Other Pad"));
    bool found = false;
    for (const auto& row : r.views[0].rows)
        if (row.consoleId == "btn-a") { found = true; EXPECT_EQ("Some Other Pad", rowKeys(row, pad)); }
    EXPECT_TRUE(found);
}

// RetroArch's one options file for every core (global_core_options): beside retroarch.cfg, or where
// core_options_path says.
TEST(ButtonMapArcade, GlobalCoreOptionsFile) {
    const PadModel pad = cube();
    const Context sf2 = game("retroarch", "arcade", "mamearcade", "/storage/emulated/0/ROMs/arcade/sf2.zip");
    const std::string raDir = "/data/media/0/Android/data/com.retroarch.aarch64/files";
    const std::string on = "mame_buttons_profiles = \"enabled\"\n";
    for (const bool named : {false, true}) {
        nanotest::TempDir t("bmaparc");
        const ReaderEnv e = arcadeEnv(t, {{named ? "/data/media/0/opts/all.cfg" : raDir + "/retroarch-core-options.cfg", on}});
        const std::string cfg = e.root + raDir + "/retroarch.cfg";
        // The shipped config's own core_options lines, replaced.
        std::string text;
        std::stringstream lines(slurp(cfg));
        for (std::string l; std::getline(lines, l);)
            if (l.find("core_options") == std::string::npos) text += l + "\n";
        text += "global_core_options = \"true\"\n";
        if (named) text += "core_options_path = \"/storage/emulated/0/opts/all.cfg\"\n";
        writeFile(cfg, text);
        EXPECT_EQ("Y", rows(build(e, sf2, pad, cat()), pad)["btn-1"]) << named;
    }
}

// A retroarch.cfg copied from Android names its driver; Linux's launches set udev whatever it says.
TEST(ButtonMapLinux, PlatformsJoypadDriverWins) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    copyTree(nanotest::fixture("buttonmap/linux/retroarch"), r);
    std::string cfg = slurp(r + kLinuxRaCfg);
    const std::string udev = "input_joypad_driver = \"udev\"";
    ASSERT_NE(std::string::npos, cfg.find(udev));
    cfg.replace(cfg.find(udev), udev.size(), "input_joypad_driver = \"android\"");
    writeFile(r + kLinuxRaCfg, cfg);
    const PadModel pad = thimsyPad();
    const MapResult res = build(linuxEnvAt(r), game("retroarch", "snes", "snes9x"), pad, cat());
    EXPECT_TRUE(hasNoteIn(res.notes, "Pad profile: Thimsy Gamepad.cfg"));
    EXPECT_EQ("Bottom", rows(res, pad)["btn-b"]);
}

// NAOMI 2 and NAOMI GD-ROM are arcade boards to Flycast too.
TEST(ButtonMapLinux, FlycastArcadeSystems) {
    nanotest::TempDir t("bmaplinux");
    const std::string r = realDir(t);
    writeFile(r + "/storage/.config/flycast/mappings/SDL_Thimsy Gamepad_arcade.cfg",
              "[emulator]\nversion = 4\n[digital]\nbind0 = 1:btn_a\n");
    for (const char* sys : {"naomi", "naomi2", "naomigd", "atomiswave"})
        EXPECT_EQ(Source::kConfig, readFlycast(linuxEnvAt(r), game("flycast", sys)).source) << sys;
}

// A direction with a chord of its own keeps the four rows apart: one "D-pad" row would show Up's chord
// for all of them.
TEST(ButtonMapPpsspp, ADirectionsOwnChordKeepsTheRows) {
    nanotest::TempDir t("bmapdirchord");
    ReaderEnv e;
    e.root = realDir(t);
    writeFile(e.root + "/data/media/0/PSP/SYSTEM/ppsspp.ini", "[General]\n");
    writeFile(e.root + "/data/media/0/PSP/SYSTEM/controls.ini",
              "[ControlMapping]\nUp = 10-19,10-102:10-96\nDown = 10-20\nLeft = 10-21\nRight = 10-22\n");
    const PadModel pad = cube();
    auto m = rows(build(e, game("ppsspp", "psp"), pad, cat()), pad);
    EXPECT_EQ(0u, m.count("dpad"));
    EXPECT_EQ("D-pad Up / L1 + B", m["dpad-up"]);
    EXPECT_EQ("D-pad Down", m["dpad-down"]);
}

// A control on the missing motion sensor or on two buttons held together: the buttons work, so they show.
TEST(ButtonMapDolphin, MotionOrAChordShowsTheChord) {
    nanotest::TempDir t("bmapwiichord");
    std::string s = slurp(nanotest::fixture("dolphinwii/owner/WiimoteNew.ini"));
    s.insert(s.find("Extension = Nunchuk"),
             "Buttons/2 = `Android/0/Device Sensors:Gyro Pitch Up` | (`Button L1` & `Button A`)\n");
    const PadModel pad = cube(true);
    const MapResult r = build(wiiEnv(t, s), game("dolphin", "wii"), pad, cat());
    const Row* two = rowNamed(r, "btn-2");
    ASSERT_NE(nullptr, two);
    EXPECT_FALSE(two->dim);
    EXPECT_EQ("B + L1", rowKeys(*two, pad));   // the first input written reads last (dolphinExpression)
}

// Games where FinalBurn Neo gives one pad button two things to do (fbneo.tsv's lines): each has its row
// with that button. The second used to be missing: Forgotten Worlds showed no way to turn.
TEST(ButtonMapArcade, APadButtonThatDoesTwoThingsHasTwoRows) {
    const PadModel pad = cube();
    nanotest::TempDir t("bmaparc");
    ReaderEnv e = arcadeEnv(t, {});
    e.arcadeDir = realDir(t) + "/arcade";
    writeFile(e.arcadeDir + "/fbneo.tsv",
              "#core\tfbneo\n"
              "#layout\tp113\tb,a,x,a,l=BCD,r=CD,l2=ABC,r2=AB\n"
              "#layout\tp87\tr,b,a,b,a\n"
              "#layout\tp97\ty,x,l,l=Rotate Left,r=Rotate Right\n"
              "forgottn\t-\ttwinstick\t2\t8\t5\tc:p87;m:p87;6:p87\t"
              "Attack|No Attack|Rotate (digital)|Turn - (digital)|Turn + (digital)\n"
              "gondo\t-\ttwinstick\t2\t8\t3\tc:p97;m:p97;6:p97\t||Fire 3 (Rotate)\n"
              "irrmaze\t-\tneogeo\t1\t\t4\tc:p113;m:p113;6:p113\n");
    const std::string roms = "/storage/emulated/0/ROMs/arcade/";
    auto m = rows(build(e, game("retroarch", "arcade", "fbneo", roms + "forgottn.zip"), pad, cat()), pad);
    EXPECT_EQ("R1", m["btn-1"]);
    EXPECT_EQ("B", m["btn-2"]);
    EXPECT_EQ("A", m["Rotate (digital)"]);
    EXPECT_EQ("B", m["Turn - (digital)"]);
    EXPECT_EQ("A", m["Turn + (digital)"]);
    // A macro on a game button's pad button.
    m = rows(build(e, game("retroarch", "arcade", "fbneo", roms + "gondo.zip"), pad, cat()), pad);
    EXPECT_EQ("L1", m["Rotate Left"]);
    EXPECT_EQ("L1", m["Fire 3 (Rotate)"]);
    EXPECT_EQ("R1", m["Rotate Right"]);
    // Two of the Neo Geo's buttons, each on the drawing.
    m = rows(build(e, game("retroarch", "arcade", "fbneo", roms + "irrmaze.zip"), pad, cat()), pad);
    EXPECT_EQ("B", m["btn-a"]);
    EXPECT_EQ("A", m["btn-b"]);
    EXPECT_EQ("X", m["btn-c"]);
    EXPECT_EQ("A", m["btn-d"]);
}
