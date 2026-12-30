// Per-game Button Map labels (wiibmap53, NanoButtonLabels.h): each game's key, a label's cleaning, the
// labels file (read, edit, the damaged and newer files left alone, atomic 0600 writes), the order of
// the user's and Thimsy's labels, and where the file is.

#include <gtest/gtest.h>

#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>

#include "NanoButtonLabels.h"
#include "NanoButtonMapReaders.h"
#include "NanoJson.h"
#include "nano_test_fs.h"

using namespace android;
using namespace android::bmap;
namespace L = android::bmap::labels;

namespace {

std::string realDir(const nanotest::TempDir& t) {
    char buf[PATH_MAX];
    return realpath(t.path().c_str(), buf) ? std::string(buf) : t.path();
}

void writeFile(const std::string& path, const std::string& text) {
    for (size_t i = 1; i < path.size(); i++)
        if (path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    std::ofstream(path, std::ios::binary) << text;
}

std::string slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

Context game(const std::string& emu, const std::string& sys, const std::string& core, const std::string& rom) {
    Context c;
    c.kind = Context::kGame;
    c.emulator = emu;
    c.systemId = sys;
    c.core = core;
    c.romPath = rom;
    return c;
}

// A Wii or GameCube disc's header (id, Wii or GameCube magic).
std::string disc(const std::string& id6, bool wii) {
    std::string h(0x80, '\0');
    h.replace(0, 6, id6);
    const unsigned char wm[4] = {0x5D, 0x1C, 0x9E, 0xA3}, gm[4] = {0xC2, 0x33, 0x9F, 0x3D};
    for (int i = 0; i < 4; i++) {
        if (wii) h[0x18 + i] = (char)wm[i];
        else h[0x1C + i] = (char)gm[i];
    }
    return h + std::string(0x100, '\0');
}

void le32(std::string* b, size_t o, uint32_t v) {
    for (int i = 0; i < 4; i++) (*b)[o + i] = (char)((v >> (8 * i)) & 0xFF);
}
void le16(std::string* b, size_t o, uint32_t v) {
    (*b)[o] = (char)(v & 0xFF);
    (*b)[o + 1] = (char)((v >> 8) & 0xFF);
}

// A PBP (a PSP download game) whose PARAM.SFO names DISC_ID.
std::string pbp(const std::string& discId) {
    std::string sfo(20 + 16, '\0');
    const std::string keys = std::string("DISC_ID") + '\0';
    const std::string data = discId + '\0';
    sfo.replace(0, 4, std::string("\0PSF", 4));
    le32(&sfo, 8, (uint32_t)sfo.size());                   // key table
    le32(&sfo, 12, (uint32_t)(sfo.size() + keys.size()));  // data table
    le32(&sfo, 16, 1);
    le16(&sfo, 20, 0);
    le16(&sfo, 22, 0x0204);
    le32(&sfo, 24, (uint32_t)data.size());
    le32(&sfo, 28, (uint32_t)data.size());
    le32(&sfo, 32, 0);
    sfo += keys + data;
    std::string head(40, '\0');
    head.replace(0, 4, std::string("\0PBP", 4));
    le32(&head, 8, 40);
    le32(&head, 12, (uint32_t)(40 + sfo.size()));
    return head + sfo;
}

}  // namespace

// The key of each kind of game (case 1).
TEST(ButtonLabels, GameKeys) {
    nanotest::TempDir t("bmaplabels");
    ReaderEnv e;
    e.root = realDir(t);
    writeFile(e.root + "/data/media/0/ROMs/wii/Galaxy.iso", disc("RMGE01", true));
    writeFile(e.root + "/data/media/0/ROMs/gc/Melee.iso", disc("GALE01", false));
    writeFile(e.root + "/data/media/0/ROMs/wiiware/Bit Trip.wad", std::string(64, '\0'));
    writeFile(e.root + "/data/media/0/ROMs/psp/Game.pbp", pbp("ULUS10041"));
    EXPECT_EQ("dolphin:RMG", L::gameKey(e, game("dolphin", "wii", "", "/storage/emulated/0/ROMs/wii/Galaxy.iso"), nullptr));
    EXPECT_EQ("dolphin:GAL", L::gameKey(e, game("dolphin", "gc", "", "/storage/emulated/0/ROMs/gc/Melee.iso"), nullptr));
    // A .wad with no disc header: its system and file name.
    EXPECT_EQ("wiiware:bit trip", L::gameKey(e, game("dolphin", "wiiware", "", "/storage/emulated/0/ROMs/wiiware/Bit Trip.wad"), nullptr));
    EXPECT_EQ("psp:ULUS10041", L::gameKey(e, game("ppsspp", "psp", "", "/storage/emulated/0/ROMs/psp/Game.pbp"), nullptr));
    EXPECT_EQ("psp:ULUS10041", L::gameKey(e, game("retroarch", "psp", "ppsspp", "/storage/emulated/0/ROMs/psp/Game.pbp"), nullptr));
    // The three arcade cores share a set's key: the labels belong to its game buttons.
    for (const char* core : {"fbneo", "mamearcade", "mame2003_plus"})
        EXPECT_EQ("arcade:sf2", L::gameKey(e, game("retroarch", "arcade", core, "/storage/ABCD-1234/ROMs/arcade/sf2.zip"), nullptr));
    // A file whose name is not a set name (spaces): the system and file key.
    EXPECT_EQ("arcade:area 51", L::gameKey(e, game("retroarch", "arcade", "mamearcade", "/sdcard/ROMs/arcade/Area 51.chd"), nullptr));
    // A ROM: system and file name, the same from internal storage and the card, in any case.
    EXPECT_EQ("snes:super mario world",
              L::gameKey(e, game("retroarch", "snes", "snes9x", "/sdcard/ROMs/snes/Super Mario World.sfc"), nullptr));
    EXPECT_EQ("snes:super mario world",
              L::gameKey(e, game("retroarch", "snes", "snes9x", "/storage/ABCD-1234/Games/SNES/super  MARIO world.smc"), nullptr));
    // Every disc of a game shares its labels; an .m3u is its own stem.
    EXPECT_EQ("psx:final fantasy vii",
              L::gameKey(e, game("retroarch", "psx", "swanstation", "/sdcard/ROMs/psx/Final Fantasy VII (Disc 2).chd"), nullptr));
    EXPECT_EQ("psx:final fantasy vii",
              L::gameKey(e, game("retroarch", "psx", "swanstation", "/sdcard/ROMs/psx/Final Fantasy VII (CD 1).cue"), nullptr));
    EXPECT_EQ("psx:final fantasy vii",
              L::gameKey(e, game("retroarch", "psx", "swanstation", "/sdcard/ROMs/psx/Final Fantasy VII.m3u"), nullptr));
    EXPECT_EQ("psx:final fantasy vii (usa)",
              L::gameKey(e, game("retroarch", "psx", "swanstation", "/sdcard/ROMs/psx/Final Fantasy VII (USA) (Disc 3).chd"), nullptr));
    // Not a disc number: kept.
    EXPECT_EQ("psx:game (disc xy)", L::gameKey(e, game("retroarch", "psx", "x", "/sdcard/ROMs/psx/Game (Disc XY).chd"), nullptr));
    EXPECT_EQ("psx:game (disc 0)", L::gameKey(e, game("retroarch", "psx", "x", "/sdcard/ROMs/psx/Game (Disc 0).chd"), nullptr));
    EXPECT_EQ("psx:game (cd a)", L::gameKey(e, game("retroarch", "psx", "x", "/sdcard/ROMs/psx/Game (CD A).chd"), nullptr));
    EXPECT_EQ("psx:game (disc 1 of)", L::gameKey(e, game("retroarch", "psx", "x", "/sdcard/ROMs/psx/Game (Disc 1 of).chd"), nullptr));
    // The other disc forms (wiibmap53 review): "N of M" (TOSEC and many dumps), a disc or side letter;
    // each disc and the game's .m3u share the key.
    for (const char* f : {"Final Fantasy VII (Disc 1 of 3).chd", "Final Fantasy VII (Disk 2 of 3).cue",
                          "Final Fantasy VII (Disc A).chd", "Final Fantasy VII (Side B).chd", "Final Fantasy VII.m3u"})
        EXPECT_EQ("psx:final fantasy vii",
                  L::gameKey(e, game("retroarch", "psx", "swanstation", std::string("/sdcard/ROMs/psx/") + f), nullptr)) << f;
    EXPECT_EQ("psx:game (usa)", L::gameKey(e, game("retroarch", "psx", "x", "/sdcard/ROMs/psx/Game (USA) (Disc 2 of 2).chd"), nullptr));
    // The ROM's own system (Context.keySystem) wins over the drawing's: a Game Gear game on Genesis Plus GX
    // over the running game (the core's first system) keys as from Game Options (wiibmap53 review).
    Context gg = game("retroarch", "genesis", "genesis_plus_gx", "/sdcard/ROMs/gamegear/Sonic.gg");
    gg.keySystem = "gamegear";
    EXPECT_EQ("gamegear:sonic", L::gameKey(e, gg, nullptr));
    // Not known: nothing to edit.
    Context unknown = game("dolphin", "wii", "", "");
    unknown.gameUnknown = true;
    EXPECT_EQ("", L::gameKey(e, unknown, nullptr));
    Context browser;
    browser.kind = Context::kBrowser;
    browser.browserPkg = browser.package = "com.brave.browser";
    EXPECT_EQ("", L::gameKey(e, browser, nullptr));
    EXPECT_EQ("", L::gameKey(e, Context(), nullptr));
    // An app with no ROM: its package.
    Context app = game("", "pc", "", "");
    app.package = "com.example.game";
    EXPECT_EQ("app:com.example.game", L::gameKey(e, app, nullptr));
}

// A file name that every game's own folder has names no game: the folder does, so one game's labels never show
// on another. Straight in the system's folder the name is all there is.
TEST(ButtonLabels, GenericFileNamesGoByTheirFolder) {
    nanotest::TempDir t("bmaplabels");
    ReaderEnv e;
    e.root = realDir(t);
    auto dc = [&](const std::string& rest) {
        return L::gameKey(e, game("flycast", "dreamcast", "", "/storage/ABCD-1234/ROMs/dreamcast/" + rest), nullptr);
    };
    EXPECT_EQ("dreamcast:crazy taxi", dc("Crazy Taxi/disc.gdi"));
    EXPECT_EQ("dreamcast:dr. mario v1.2", dc("Dr. Mario v1.2/disc.gdi"));   // a folder has no extension
    // Every disc of a game shares its labels, whichever way the discs are kept.
    for (const char* f : {"Shenmue/Disc 1.chd", "Shenmue/disc2.gdi", "Shenmue/CD 3.cue", "Shenmue (Disc 1)/disc.gdi",
                          "Shenmue/Disc 2/disc.gdi", "Shenmue.m3u"})
        EXPECT_EQ("dreamcast:shenmue", dc(f)) << f;
    EXPECT_EQ("dreamcast:disc", dc("disc.gdi"));
    EXPECT_EQ("dreamcast:discworld", dc("Games/Discworld.gdi"));
    // PSP homebrew is always EBOOT.PBP, with the PSP SDK's stock disc id or none.
    auto psp = [&](const std::string& folder, const std::string& id) {
        writeFile(e.root + "/data/media/0/ROMs/psp/" + folder + "/EBOOT.PBP", id.empty() ? std::string("x") : pbp(id));
        return L::gameKey(e, game("ppsspp", "psp", "", "/storage/emulated/0/ROMs/psp/" + folder + "/EBOOT.PBP"), nullptr);
    };
    EXPECT_EQ("psp:kleleatoms", psp("KleleAtoms", "UCJS10041"));
    EXPECT_EQ("psp:other game", psp("Other Game", "UCJS10041"));
    EXPECT_EQ("psp:third", psp("Third", ""));
    EXPECT_EQ("psp:NPUG80001", psp("A Store Game", "NPUG80001"));
}

// RetroArch's history names the file inside an archive; the game list names the archive.
TEST(ButtonLabels, AnArchivesMemberIsTheArchive) {
    ReaderEnv e;
    for (const char* f : {"Game (USA).zip", "Game (USA).zip#Game (USA).sfc", "Game (USA).7z#folder/other.sfc"})
        EXPECT_EQ("snes:game (usa)",
                  L::gameKey(e, game("retroarch", "snes", "snes9x", std::string("/sdcard/ROMs/snes/") + f), nullptr)) << f;
    EXPECT_EQ("bowling #2", L::romStem("/sdcard/ROMs/snes/Bowling #2.zip"));
}

// Labels saved while "dreamcast:disc" was every disc.gdi's key: the game they were typed for keeps them, the
// others don't show them, and its next edit puts them under its own key.
TEST(ButtonLabels, LabelsSavedUnderAGenericNameStayTheirGames) {
    const std::string old = "{\"version\":1,\"items\":["
        "{\"game\":\"dreamcast:disc\",\"rom\":\"/storage/ABCD-1234/ROMs/dreamcast/Crazy Taxi/disc.gdi\",\"labels\":{\"btn-a\":\"Drive\"}},"
        "{\"game\":\"psp:UCJS10041\",\"rom\":\"/sdcard/ROMs/psp/KleleAtoms/EBOOT.PBP\",\"labels\":{\"btn-x\":\"Move\"}}]}";
    L::LabelMap m;
    ASSERT_EQ(L::Status::kOk, L::parseLabels(old, "dreamcast:crazy taxi", &m));
    EXPECT_EQ("Drive", m["btn-a"]);
    L::parseLabels(old, "psp:kleleatoms", &m);
    EXPECT_EQ("Move", m["btn-x"]);
    L::parseLabels(old, "dreamcast:shenmue", &m);
    EXPECT_TRUE(m.empty());
    L::Edit e;
    e.game = "dreamcast:crazy taxi";
    e.control = "btn-b";
    e.text = "Brake";
    std::string out;
    ASSERT_EQ(L::Status::kOk, L::applyEdit(old, true, e, &out));
    L::parseLabels(out, "dreamcast:crazy taxi", &m);
    EXPECT_EQ(L::LabelMap({{"btn-a", "Drive"}, {"btn-b", "Brake"}}), m);
    EXPECT_EQ(std::string::npos, out.find("\"dreamcast:disc\""));
    // Another game's edit leaves them alone.
    e.game = "dreamcast:shenmue";
    ASSERT_EQ(L::Status::kOk, L::applyEdit(old, true, e, &out));
    L::parseLabels(out, "dreamcast:crazy taxi", &m);
    EXPECT_EQ(L::LabelMap({{"btn-a", "Drive"}}), m);
}

// Labels typed over a running game while its key had the ROM's own folder or the core's first system for a
// system, or an archive's member for a name: that game still shows them, and an edit or a reset reaches them.
TEST(ButtonLabels, LabelsSavedUnderAnOldSystemOrMemberStayTheirGames) {
    struct Case { const char* game; const char* rom; const char* now; };
    const Case cases[] = {
        {"hacks:pokemon gold", "/storage/ABCD-1234/ROMs/gbc/Hacks/Pokemon Gold.gbc", "gbc:pokemon gold"},
        {"gb:pokemon gold", "/storage/ABCD-1234/ROMs/gbc/Hacks/Pokemon Gold.gbc", "gbc:pokemon gold"},
        {"final fantasy vii:final fantasy vii", "/sdcard/ROMs/psx/Final Fantasy VII/Final Fantasy VII.cue", "psx:final fantasy vii"},
        {"hacks:sonic", "/sdcard/ROMs/MegaDrive/Hacks/Sonic.md", "genesis:sonic"},   // the catalogue's name of the folder
        {"snes:game.zip#game", "/sdcard/ROMs/snes/Game.zip#Game.sfc", "snes:game"},
        {"snes:other", "/sdcard/ROMs/snes/Game.7z#folder/other.sfc", "snes:game"},
        {"hacks:game.zip#game", "/sdcard/ROMs/snes/Hacks/Game.zip#Game.sfc", "snes:game"},
        {"crazy taxi:disc", "/sdcard/ROMs/dreamcast/Crazy Taxi/disc.gdi", "dreamcast:crazy taxi"},
        {"trs_80:asylum", "/storage/ABCD-1234/ROMs/trs-80/Asylum.cmd", "trs-80:asylum"},   // the id Nano once gave it
    };
    for (const Case& c : cases) {
        const std::string old = std::string("{\"version\":1,\"items\":[{\"game\":\"") + c.game + "\",\"rom\":\"" + c.rom +
                                "\",\"labels\":{\"btn-a\":\"Jump\"}}]}";
        L::LabelMap m;
        ASSERT_EQ(L::Status::kOk, L::parseLabels(old, c.now, &m)) << c.game;
        EXPECT_EQ(L::LabelMap({{"btn-a", "Jump"}}), m) << c.game;
        L::Edit e;
        e.game = c.now;
        e.resetGame = true;
        std::string out;
        ASSERT_EQ(L::Status::kOk, L::applyEdit(old, true, e, &out)) << c.game;
        EXPECT_EQ(std::string::npos, out.find("Jump")) << c.game;
    }
    // Not another system's game of the same name, whose folder merely holds this one's.
    const std::string other = "{\"items\":["
        "{\"game\":\"sega32x:doom\",\"rom\":\"/sdcard/ROMs/genesis/sega32x/Doom.32x\",\"labels\":{\"btn-a\":\"Fire\"}},"
        "{\"game\":\"arcade:sf2\",\"rom\":\"/sdcard/ROMs/mame/sf2.zip\",\"labels\":{\"button1\":\"Jab\"}},"
        "{\"game\":\"dolphin:RMG\",\"rom\":\"/sdcard/ROMs/wii/RMG.iso\",\"labels\":{\"Shake\":\"Spin\"}}]}";
    L::LabelMap m;
    for (const char* key : {"genesis:doom", "mame:sf2", "wii:rmg"}) {
        L::parseLabels(other, key, &m);
        EXPECT_TRUE(m.empty()) << key;
    }
    // A list made of the subfolder itself keeps the key it has.
    const std::string own = "{\"items\":[{\"game\":\"hacks:x\",\"rom\":\"/sdcard/ROMs/gbc/Hacks/X.gbc\",\"labels\":{\"btn-a\":\"Jump\"}}]}";
    L::parseLabels(own, "hacks:x", &m);
    EXPECT_EQ(L::LabelMap({{"btn-a", "Jump"}}), m);
}

// The key two label files are merged by (Move ES-DE to microSD): two games' old "dreamcast:disc" are two games.
TEST(ButtonLabels, ItemKey) {
    auto key = [](const std::string& game, const std::string& rom) {
        njson::Value it = njson::Value::makeObject();
        it.set("game") = njson::Value::makeString(game);
        if (!rom.empty()) it.set("rom") = njson::Value::makeString(rom);
        return L::itemKey(it);
    };
    EXPECT_EQ("dreamcast:crazy taxi", key("dreamcast:disc", "/sdcard/ROMs/dreamcast/Crazy Taxi/disc.gdi"));
    EXPECT_EQ("dreamcast:shenmue", key("dreamcast:disc", "/sdcard/ROMs/dreamcast/Shenmue/disc.gdi"));
    EXPECT_EQ("dreamcast:disc", key("dreamcast:disc", ""));
    EXPECT_EQ("snes:game", key("snes:game.zip#game", "/sdcard/ROMs/snes/Game.zip#Game.sfc"));
    EXPECT_EQ("dolphin:RMG", key("dolphin:RMG", "/sdcard/ROMs/wii/Super Mario Galaxy.iso"));
    EXPECT_EQ("arcade:sf2", key("arcade:sf2", "/sdcard/ROMs/mame/sf2.zip"));
    EXPECT_EQ("app:com.example.game", key("app:com.example.game", ""));
}

// A label as stored (case 2).
TEST(ButtonLabels, CleanLabel) {
    EXPECT_EQ("Spin attack", L::cleanLabel("  Spin   attack "));
    EXPECT_EQ("Spin attack", L::cleanLabel("Spin\nattack"));
    EXPECT_EQ("Spin attack", L::cleanLabel("Spin\t\tattack\r\n"));
    EXPECT_EQ("Spinattack", L::cleanLabel(std::string("Spin\x01\x7f" "attack")));
    EXPECT_EQ("", L::cleanLabel("   "));
    EXPECT_EQ("", L::cleanLabel(""));
    EXPECT_EQ("abcdefghijklmnopqrstuvwx", L::cleanLabel("abcdefghijklmnopqrstuvwxyz"));
    // 24 characters, never cutting a character's bytes: Japanese (3 bytes each) and emoji (4).
    std::string ja;
    for (int i = 0; i < 30; i++) ja += "\xE3\x81\x82";   // あ
    EXPECT_EQ(24u * 3, L::cleanLabel(ja).size());
    std::string emoji;
    for (int i = 0; i < 30; i++) emoji += "\xF0\x9F\x8E\xAE";   // 🎮
    EXPECT_EQ(24u * 4, L::cleanLabel(emoji).size());
    // A broken sequence's bytes are dropped; a line separator is a space.
    EXPECT_EQ("ab", L::cleanLabel(std::string("a\xE3\x81" "b")));
    EXPECT_EQ("a b", L::cleanLabel("a\xE2\x80\xA8" "b"));
}

// Groups and the order of the labels (case 4).
TEST(ButtonLabels, GroupsAndPriority) {
    EXPECT_EQ("Nunchuk/Stick", L::groupOf("Nunchuk/Stick/Up"));
    EXPECT_EQ("Swing", L::groupOf("Swing/Forward"));
    EXPECT_EQ("Swing", L::groupOf("Swing/Backward"));
    EXPECT_EQ("D-Pad", L::groupOf("D-Pad/Left"));
    EXPECT_EQ("Classic/Left Stick", L::groupOf("Classic/Left Stick/Right"));
    EXPECT_EQ("GCPad/Main Stick", L::groupOf("GCPad/Main Stick/Up"));
    EXPECT_EQ("stick-l", L::groupOf("stick-l:up"));
    EXPECT_EQ("dpad", L::groupOf("dpad-down"));
    EXPECT_EQ("Shake", L::groupOf("Shake"));
    EXPECT_EQ("Buttons/A", L::groupOf("Buttons/A"));
    EXPECT_EQ("name:Up", L::groupOf("name:Up"));
    EXPECT_EQ("pad:l2", L::groupOf("pad:l2"));
    L::LabelMap m = {{"D-Pad", "Items"}, {"D-Pad/Up", "Midna"}, {"Classic/Triggers/L-Analog", "Item"}};
    ASSERT_NE(nullptr, L::lookup(m, "D-Pad/Up"));
    EXPECT_EQ("Midna", *L::lookup(m, "D-Pad/Up"));
    EXPECT_EQ("Items", *L::lookup(m, "D-Pad/Down"));
    EXPECT_EQ(nullptr, L::lookup(m, "Buttons/A"));
    // An alias: the Classic Controller's L and its analog half are one row.
    EXPECT_EQ("Item", *L::lookup(m, "Classic/Triggers/L", {"Classic/Triggers/L-Analog"}));
    // The GameCube pad's ids never meet a Wii Remote's.
    EXPECT_EQ(nullptr, L::lookup(m, "GCPad/D-Pad/Up"));
}

// The file (case 3).
TEST(ButtonLabels, Store) {
    nanotest::TempDir t("bmaplabels");
    const std::string path = realDir(t) + "/nano_button_labels.json";
    L::LabelMap m;
    EXPECT_EQ(L::Status::kMissing, L::readLabels(path, "dolphin:RMG", &m));
    EXPECT_TRUE(m.empty());
    L::Edit e;
    e.game = "dolphin:RMG";
    e.control = "Shake";
    e.text = "  Spin   attack ";
    e.title = "Super Mario Galaxy";
    e.rom = "/storage/ABCD-1234/roms/wii/Super Mario Galaxy.rvz";
    e.now = 1765900000;
    ASSERT_EQ(L::Status::kOk, L::writeEdit(path, e));
    struct stat st;
    ASSERT_EQ(0, stat(path.c_str(), &st));
    EXPECT_EQ(0600u, st.st_mode & 0777);
    EXPECT_NE(0, access((path + ".tmp").c_str(), F_OK));   // no temporary file left
    EXPECT_EQ(L::Status::kOk, L::readLabels(path, "dolphin:RMG", &m));
    EXPECT_EQ(1u, m.size());
    EXPECT_EQ("Spin attack", m["Shake"]);
    e.control = "Buttons/A";
    e.text = "Jump";
    ASSERT_EQ(L::Status::kOk, L::writeEdit(path, e));
    L::readLabels(path, "dolphin:RMG", &m);
    EXPECT_EQ(2u, m.size());
    EXPECT_EQ(L::Status::kOk, L::readLabels(path, "dolphin:SB4", &m));
    EXPECT_TRUE(m.empty());
    const std::string text = slurp(path);
    EXPECT_NE(std::string::npos, text.find("\"title\": \"Super Mario Galaxy\""));
    EXPECT_NE(std::string::npos, text.find("\"rom\": \"/storage/ABCD-1234/roms/wii/Super Mario Galaxy.rvz\""));
    EXPECT_NE(std::string::npos, text.find("\"updated\": 1765900000"));
    // An empty label removes it; the last one removes the game's item.
    e.text = "";
    ASSERT_EQ(L::Status::kOk, L::writeEdit(path, e));
    L::readLabels(path, "dolphin:RMG", &m);
    EXPECT_EQ(1u, m.size());
    EXPECT_EQ(0u, m.count("Buttons/A"));
    e.control = "Shake";
    ASSERT_EQ(L::Status::kOk, L::writeEdit(path, e));
    EXPECT_EQ(std::string::npos, slurp(path).find("dolphin:RMG"));
    // Reset all of a game.
    e.text = "Spin";
    L::writeEdit(path, e);
    e.control = "IR";
    e.text = "Aim";
    L::writeEdit(path, e);
    L::Edit other = e;
    other.game = "snes:super mario world";
    other.control = "btn-b";
    other.text = "Jump";
    L::writeEdit(path, other);
    L::Edit reset;
    reset.game = "dolphin:RMG";
    reset.resetGame = true;
    ASSERT_EQ(L::Status::kOk, L::writeEdit(path, reset));
    L::readLabels(path, "dolphin:RMG", &m);
    EXPECT_TRUE(m.empty());
    L::readLabels(path, "snes:super mario world", &m);
    EXPECT_EQ("Jump", m["btn-b"]);
    // No game key: nothing.
    L::Edit none;
    none.control = "Shake";
    none.text = "x";
    EXPECT_EQ(L::Status::kNoGame, L::writeEdit(path, none));
}

TEST(ButtonLabels, UnknownFieldsKeptAndNewerAndDamagedFilesLeftAlone) {
    nanotest::TempDir t("bmaplabels");
    const std::string path = realDir(t) + "/labels.json";
    writeFile(path, "{\"version\":1,\"note\":\"mine\",\"items\":[{\"game\":\"arcade:sf2\",\"color\":\"red\","
                    "\"labels\":{\"button1\":\"Jab\"}}]}");
    L::Edit e;
    e.game = "arcade:sf2";
    e.control = "button2";
    e.text = "Strong";
    ASSERT_EQ(L::Status::kOk, L::writeEdit(path, e));
    const std::string text = slurp(path);
    EXPECT_NE(std::string::npos, text.find("\"note\": \"mine\""));
    EXPECT_NE(std::string::npos, text.find("\"color\": \"red\""));
    L::LabelMap m;
    L::readLabels(path, "arcade:sf2", &m);
    EXPECT_EQ("Jab", m["button1"]);
    EXPECT_EQ("Strong", m["button2"]);
    // A newer Thimsy's file: read, never written.
    const std::string v2 = "{\"version\":2,\"items\":[{\"game\":\"arcade:sf2\",\"labels\":{\"button1\":\"Jab\"}}]}";
    writeFile(path, v2);
    EXPECT_EQ(L::Status::kNewer, L::readLabels(path, "arcade:sf2", &m));
    EXPECT_EQ("Jab", m["button1"]);
    EXPECT_EQ(L::Status::kNewer, L::writeEdit(path, e));
    EXPECT_EQ(v2, slurp(path));
    // A damaged file: no labels, and never written over (byte for byte as it was).
    const std::string bad = "{\"version\":1,\"items\":[{\"game\":\"arcade:sf2\",";
    writeFile(path, bad);
    EXPECT_EQ(L::Status::kDamaged, L::readLabels(path, "arcade:sf2", &m));
    EXPECT_TRUE(m.empty());
    EXPECT_EQ(L::Status::kDamaged, L::writeEdit(path, e));
    EXPECT_EQ(bad, slurp(path));
    writeFile(path, "{\"items\": 5}");
    EXPECT_EQ(L::Status::kDamaged, L::writeEdit(path, e));
    // Past the 4 MB bound: left alone.
    writeFile(path, "{\"items\":[],\"pad\":\"" + std::string(L::kMaxFileBytes, 'x') + "\"}");
    EXPECT_EQ(L::Status::kDamaged, L::readLabels(path, "arcade:sf2", &m));
    EXPECT_EQ(L::Status::kDamaged, L::writeEdit(path, e));
    // A save that would take the file past the bound is refused, the file as it was: it could not be read
    // again, and every label in it would be gone from the map.
    const std::string head = "{\"items\":[],\"pad\":\"", tail = "\"}";
    const std::string full = head + std::string(L::kMaxFileBytes - head.size() - tail.size(), 'x') + tail;
    writeFile(path, full);
    EXPECT_EQ(L::Status::kOk, L::readLabels(path, "arcade:sf2", &m));
    EXPECT_EQ(L::Status::kIoError, L::writeEdit(path, e));
    EXPECT_EQ(full, slurp(path));
    EXPECT_NE(0, access((path + ".tmp").c_str(), F_OK));
    // More values than a file of that size can hold as Nano writes it: not built in memory.
    std::string many = "{\"items\":[0";
    for (size_t i = 0; i < L::kMaxFileValues; i++) many += ",0";
    writeFile(path, many + "]}");
    EXPECT_EQ(L::Status::kDamaged, L::readLabels(path, "arcade:sf2", &m));
    // The texts a failed save shows.
    EXPECT_EQ(std::string("Your labels file could not be read; nothing was changed"), L::statusText(L::Status::kDamaged));
    EXPECT_EQ(std::string("Labels file is from a newer Thimsy; not changed"), L::statusText(L::Status::kNewer));
}

TEST(ButtonLabels, ApplyEditOnText) {
    std::string out;
    L::Edit e;
    e.game = "app:com.example";
    e.control = "btn-a";
    e.text = "Fire";
    ASSERT_EQ(L::Status::kOk, L::applyEdit("", false, e, &out));
    L::LabelMap m;
    EXPECT_EQ(L::Status::kOk, L::parseLabels(out, "app:com.example", &m));
    EXPECT_EQ("Fire", m["btn-a"]);
    // A second copy of the game's item (a hand edit) is merged into the first.
    const std::string twice = "{\"items\":[{\"game\":\"g\",\"labels\":{\"a\":\"1\"}},{\"game\":\"g\",\"labels\":{\"b\":\"2\"}}]}";
    e.game = "g";
    e.control = "c";
    e.text = "3";
    ASSERT_EQ(L::Status::kOk, L::applyEdit(twice, true, e, &out));
    L::parseLabels(out, "g", &m);
    EXPECT_EQ(3u, m.size());
    EXPECT_EQ(out.find("\"game\": \"g\""), out.rfind("\"game\": \"g\""));
}

// A control or a game written twice (the file edited by hand): the editor changes the label the map shows, the
// last one, and nothing older comes back.
TEST(ButtonLabels, DoubledControlsAndGamesEditWhatIsShown) {
    const std::string twice = "{\"items\":[{\"game\":\"g\",\"labels\":{\"a\":\"1\",\"b\":\"x\",\"a\":\"2\"}},"
                              "{\"game\":\"g\",\"labels\":{\"b\":\"y\",\"a\":\"\"}}]}";
    L::LabelMap m;
    L::parseLabels(twice, "g", &m);
    EXPECT_EQ(L::LabelMap({{"a", "2"}, {"b", "y"}}), m);
    auto edit = [&](const std::string& control, const std::string& text, const std::vector<std::string>& also) {
        L::Edit e;
        e.game = "g";
        e.control = control;
        e.text = text;
        e.alsoRemove = also;
        std::string out;
        EXPECT_EQ(L::Status::kOk, L::applyEdit(twice, true, e, &out));
        L::LabelMap now;
        L::parseLabels(out, "g", &now);
        return now;
    };
    EXPECT_EQ(L::LabelMap({{"a", "new"}, {"b", "y"}}), edit("a", "new", {}));
    EXPECT_EQ(L::LabelMap({{"b", "y"}}), edit("a", "", {}));
    EXPECT_EQ(L::LabelMap({{"c", "z"}, {"b", "y"}}), edit("c", "z", {"a"}));
    EXPECT_EQ(L::LabelMap({{"a", "2"}, {"b", "y"}, {"c", "z"}}), edit("c", "z", {}));
}

// An empty or blank file is no file (wiibmap53 review): a write the card lost holds nothing, and it must
// not lock every label for good. The first save starts it again.
TEST(ButtonLabels, EmptyFileIsNoFile) {
    nanotest::TempDir t("bmaplabels");
    const std::string path = realDir(t) + "/labels.json";
    for (const char* text : {"", "  \n\t\r\n"}) {
        writeFile(path, text);
        L::LabelMap m;
        EXPECT_EQ(L::Status::kMissing, L::readLabels(path, "arcade:sf2", &m));
        EXPECT_TRUE(m.empty());
        L::Edit e;
        e.game = "arcade:sf2";
        e.control = "button1";
        e.text = "Jab";
        ASSERT_EQ(L::Status::kOk, L::writeEdit(path, e));
        EXPECT_EQ(L::Status::kOk, L::readLabels(path, "arcade:sf2", &m));
        EXPECT_EQ("Jab", m["button1"]);
    }
    // Not JSON, though: still damaged and left as it is.
    writeFile(path, "x");
    L::Edit e;
    e.game = "arcade:sf2";
    e.control = "button1";
    e.text = "Jab";
    EXPECT_EQ(L::Status::kDamaged, L::writeEdit(path, e));
    EXPECT_EQ("x", slurp(path));
}

// An edit that changes nothing writes nothing: a reset (one row or all) with no file makes no file.
TEST(ButtonLabels, NoFileMadeForNothing) {
    nanotest::TempDir t("bmaplabels");
    const std::string path = realDir(t) + "/labels.json";
    L::Edit e;
    e.game = "arcade:sf2";
    e.control = "button1";
    EXPECT_EQ(L::Status::kOk, L::writeEdit(path, e));
    EXPECT_NE(0, access(path.c_str(), F_OK));
    e.resetGame = true;
    EXPECT_EQ(L::Status::kOk, L::writeEdit(path, e));
    EXPECT_NE(0, access(path.c_str(), F_OK));
    EXPECT_NE(0, access((path + ".tmp").c_str(), F_OK));
}

// One row's edit clears what would still show over it (wiibmap53 review), through Edit.alsoRemove.
TEST(ButtonLabels, RowEditsClearWhatWouldShow) {
    nanotest::TempDir t("bmaplabels");
    const std::string path = realDir(t) + "/labels.json";
    auto put = [&](const std::string& control, const std::string& text, const std::vector<std::string>& also) {
        L::Edit e;
        e.game = "dolphin:RZD";
        e.control = control;
        e.text = text;
        e.alsoRemove = also;
        return L::writeEdit(path, e);
    };
    auto user = [&]() {
        L::LabelMap m;
        L::readLabels(path, "dolphin:RZD", &m);
        return m;
    };
    // Twilight Princess: the user puts "Items" on D-pad Up, so the four directions fold into one "D-Pad"
    // row. Editing that row writes "D-Pad" and removes Up's own label, so all four show the new text.
    ASSERT_EQ(L::Status::kOk, put("D-Pad/Up", "Items", {}));
    std::vector<std::string> also = L::clearFor(user(), "D-Pad", {}, false);
    EXPECT_EQ(std::vector<std::string>({"D-Pad/Up"}), also);
    ASSERT_EQ(L::Status::kOk, put("D-Pad", "Item slots", also));
    L::LabelMap m = user();
    EXPECT_EQ(1u, m.size());
    EXPECT_EQ("Item slots", *L::lookup(m, "D-Pad/Up"));
    EXPECT_EQ("Item slots", *L::lookup(m, "D-Pad/Left"));
    // Resetting a direction whose label comes from the group removes the group's: Thimsy's shows again.
    EXPECT_TRUE(L::userLabelFromGroup(m, "D-Pad/Left", {}));
    EXPECT_FALSE(L::userLabelFromGroup(m, "D-Pad", {}));
    also = L::clearFor(m, "D-Pad/Left", {}, true);
    EXPECT_EQ(std::vector<std::string>({"D-Pad"}), also);
    ASSERT_EQ(L::Status::kOk, put("D-Pad/Left", "", also));
    EXPECT_TRUE(user().empty());
    // A "Swing" label shown on the split "Swing forward" row: its reset removes "Swing".
    ASSERT_EQ(L::Status::kOk, put("Swing", "Slash", {}));
    ASSERT_EQ(L::Status::kOk, put("Shake", "Spin", {}));
    also = L::clearFor(user(), "Swing/Forward", {}, true);
    EXPECT_EQ(std::vector<std::string>({"Swing"}), also);
    // Editing it (not a reset) keeps the group's label: the row gets its own.
    EXPECT_TRUE(L::clearFor(user(), "Swing/Forward", {}, false).empty());
    ASSERT_EQ(L::Status::kOk, put("Swing/Forward", "", also));
    m = user();
    EXPECT_EQ(1u, m.size());
    EXPECT_EQ("Spin", m["Shake"]);
    // Resetting a folded row removes its directions' own labels too.
    ASSERT_EQ(L::Status::kOk, put("Nunchuk/Stick/Up", "Walk", {}));
    ASSERT_EQ(L::Status::kOk, put("Nunchuk/Stick/Down", "Back", {}));
    also = L::clearFor(user(), "Nunchuk/Stick", {}, true);
    EXPECT_EQ(2u, also.size());
    ASSERT_EQ(L::Status::kOk, put("Nunchuk/Stick", "", also));
    EXPECT_EQ(1u, user().size());
    // An alias's label goes with its row: the Classic Controller's L and its analog half.
    ASSERT_EQ(L::Status::kOk, put("Classic/Triggers/L-Analog", "Item", {}));
    also = L::clearFor(user(), "Classic/Triggers/L", {"Classic/Triggers/L-Analog"}, true);
    EXPECT_EQ(std::vector<std::string>({"Classic/Triggers/L-Analog"}), also);
    ASSERT_EQ(L::Status::kOk, put("Classic/Triggers/L", "", also));
    EXPECT_EQ(1u, user().size());
    // An anchor group: "dpad" folds "dpad-up" ...
    L::LabelMap a = {{"dpad-up", "Jump"}, {"btn-a", "Fire"}};
    EXPECT_EQ(std::vector<std::string>({"dpad-up"}), L::clearFor(a, "dpad", {}, false));
    EXPECT_TRUE(L::clearFor(a, "btn-a", {}, true).empty());
}

// A newer Thimsy's file is not moved to the card (wiibmap53 review): merged into the card's version 1
// file it would lose the guard that keeps this Thimsy from writing it.
TEST(ButtonLabels, FileMovable) {
    EXPECT_TRUE(L::fileMovable("{\"version\":1,\"items\":[]}"));
    EXPECT_TRUE(L::fileMovable("{\"items\":[]}"));
    EXPECT_FALSE(L::fileMovable("{\"version\":2,\"items\":[]}"));
    EXPECT_FALSE(L::fileMovable("{\"items\":5}"));
    EXPECT_FALSE(L::fileMovable("{\"items\":["));
}

// Where the file is (case 5).
TEST(ButtonLabels, Path) {
    EXPECT_EQ("/data/system/nano_button_labels.json", L::labelsPath(""));
    EXPECT_EQ("/data/system/nano_button_labels.json", L::labelsPath("relative"));
    EXPECT_EQ("/storage/ABCD-1234/ES-DE/nano/button_labels.json", L::labelsPath("/storage/ABCD-1234/ES-DE/"));
}

// A game in a list the player made, or in a list's folder whose name is no system: Game Options has the list's
// key, a Quick Resume boot the folder's. The labels typed on one side show, change and reset on the other.
TEST(ButtonLabels, OneFileFromItsListAndFromAQuickResumeBoot) {
    struct Case { const char* list; const char* listRom; const char* boot; const char* bootRom; };
    const Case cases[] = {
        {"gbc_hacks:x", "/data/media/0/ROMs/gbc/Hacks/X.gbc", "gbc:x", "/storage/emulated/0/ROMs/gbc/Hacks/X.gbc"},
        {"gba:foo", "/mnt/media_rw/ABCD-1234/Homebrew/Foo.gba", "homebrew:foo", "/storage/ABCD-1234/Homebrew/Foo.gba"},
        {"snes_2:game", "/sdcard/Mine/Game.zip", "mine:game", "/storage/emulated/0/Mine/Game.zip#Game.sfc"},
    };
    for (const Case& c : cases) {
        for (const bool bootFirst : {false, true}) {
            const std::string from = bootFirst ? c.boot : c.list, fromRom = bootFirst ? c.bootRom : c.listRom;
            const std::string to = bootFirst ? c.list : c.boot, toRom = bootFirst ? c.listRom : c.bootRom;
            L::Edit e;
            e.game = from;
            e.rom = fromRom;
            e.control = "btn-a";
            e.text = "Jump";
            std::string one, two;
            ASSERT_EQ(L::Status::kOk, L::applyEdit("", false, e, &one)) << from;
            L::LabelMap m;
            L::parseLabels(one, to, &m, toRom);
            EXPECT_EQ(L::LabelMap({{"btn-a", "Jump"}}), m) << to;
            // Changed there, both sides show both labels.
            e.game = to;
            e.rom = toRom;
            e.control = "btn-b";
            e.text = "Run";
            ASSERT_EQ(L::Status::kOk, L::applyEdit(one, true, e, &two)) << to;
            const L::LabelMap both = {{"btn-a", "Jump"}, {"btn-b", "Run"}};
            L::parseLabels(two, to, &m, toRom);
            EXPECT_EQ(both, m) << to;
            L::parseLabels(two, from, &m, fromRom);
            EXPECT_EQ(both, m) << from;
            // Reset where they were typed first.
            e.game = from;
            e.rom = fromRom;
            e.resetGame = true;
            ASSERT_EQ(L::Status::kOk, L::applyEdit(two, true, e, &one)) << from;
            EXPECT_EQ(std::string::npos, one.find("Jump")) << from;
        }
    }
    // Not another file of that name, nor an arcade set's map for an app playing the same file.
    L::LabelMap m;
    const std::string items = "{\"items\":["
        "{\"game\":\"gba:foo\",\"rom\":\"/sdcard/Homebrew/Foo.gba\",\"labels\":{\"btn-a\":\"Jump\"}},"
        "{\"game\":\"arcade:sf2\",\"rom\":\"/sdcard/Sets/sf2.zip\",\"labels\":{\"button1\":\"Jab\"}}]}";
    L::parseLabels(items, "homebrew:foo", &m, "/storage/ABCD-1234/Homebrew/Foo.gba");
    EXPECT_TRUE(m.empty());
    L::parseLabels(items, "sets:sf2", &m, "/sdcard/Sets/sf2.zip");
    EXPECT_TRUE(m.empty());
}

// An edit over a Quick Resume boot leaves the item its list's key, and one from the list gives it that key: the
// labels are still the game's after a move, and those of its other disc.
TEST(ButtonLabels, AnItemHasItsListsKeyWhereverItIsEdited) {
    struct Case { const char* list; const char* boot; const char* rom; const char* later; };
    const Case cases[] = {
        {"gba:foo", "homebrew:foo", "/data/media/0/Homebrew/Foo.gba", "/mnt/media_rw/ABCD-1234/ROMs/gba/Foo.gba"},
        {"psx:foo", "homebrew:foo", "/data/media/0/Homebrew/Foo (Disc 1).chd", "/data/media/0/Homebrew/Foo (Disc 2).chd"},
        {"gbc_hacks:x", "gbc:x", "/data/media/0/ROMs/gbc/Hacks/X.gbc", "/mnt/media_rw/ABCD-1234/Hacks/X.gbc"},
        {"gbc_hacks:x", "best:x", "/data/media/0/gbc_hacks/Best/X.gbc", "/mnt/media_rw/ABCD-1234/gbc_hacks/X.gbc"},
    };
    const L::LabelMap both = {{"btn-a", "Jump"}, {"btn-b", "Run"}};
    for (const Case& c : cases) {
        for (const bool bootFirst : {false, true}) {
            L::Edit e;
            e.rom = c.rom;
            e.game = bootFirst ? c.boot : c.list;
            e.control = "btn-a";
            e.text = "Jump";
            std::string one, two;
            ASSERT_EQ(L::Status::kOk, L::applyEdit("", false, e, &one)) << c.rom;
            e.game = bootFirst ? c.list : c.boot;
            e.control = "btn-b";
            e.text = "Run";
            ASSERT_EQ(L::Status::kOk, L::applyEdit(one, true, e, &two)) << c.rom;
            L::LabelMap m;
            L::parseLabels(two, c.list, &m, c.later);
            EXPECT_EQ(both, m) << c.rom << " boot first: " << bootFirst;
            L::parseLabels(two, c.boot, &m, c.rom);
            EXPECT_EQ(both, m) << c.rom << " boot first: " << bootFirst;
        }
    }
    // Saved on both sides by an older build: one item, the list's.
    L::Edit e;
    e.game = "homebrew:foo";
    e.rom = "/storage/emulated/0/Homebrew/Foo.gba";
    e.control = "btn-x";
    e.text = "Map";
    std::string out;
    ASSERT_EQ(L::Status::kOk, L::applyEdit("{\"items\":["
        "{\"game\":\"homebrew:foo\",\"rom\":\"/storage/emulated/0/Homebrew/Foo.gba\",\"labels\":{\"btn-a\":\"Jump\"}},"
        "{\"game\":\"gba:foo\",\"rom\":\"/data/media/0/Homebrew/Foo.gba\",\"labels\":{\"btn-b\":\"Run\"}}]}", true, e, &out));
    L::LabelMap m;
    L::parseLabels(out, "gba:foo", &m);
    EXPECT_EQ(L::LabelMap({{"btn-a", "Jump"}, {"btn-b", "Run"}, {"btn-x", "Map"}}), m);
    // A system an older build named wrongly still goes: the labels would show on a Game Boy game of that name.
    e.game = "gbc:x";
    e.rom = "/storage/emulated/0/ROMs/gbc/Hacks/X.gbc";
    ASSERT_EQ(L::Status::kOk, L::applyEdit("{\"items\":[{\"game\":\"gb:x\","
        "\"rom\":\"/storage/emulated/0/ROMs/gbc/Hacks/X.gbc\",\"labels\":{\"btn-a\":\"Jump\"}}]}", true, e, &out));
    L::parseLabels(out, "gb:x", &m);
    EXPECT_TRUE(m.empty());
    L::parseLabels(out, "gbc:x", &m);
    EXPECT_EQ(L::LabelMap({{"btn-a", "Jump"}, {"btn-x", "Map"}}), m);
}

// A save the card refuses says so and leaves the file as it was. (A folder in the new file's place stands for a
// full or read-only card: it stops root too.)
TEST(ButtonLabels, ASaveThatFailsKeepsTheFile) {
    nanotest::TempDir t("bmaplabels");
    const std::string dir = realDir(t), path = dir + "/labels.json";
    const std::string old = "{\"version\":1,\"items\":[{\"game\":\"snes:game\",\"labels\":{\"btn-a\":\"Jump\"}}]}";
    writeFile(path, old);
    ASSERT_EQ(0, mkdir((path + ".tmp").c_str(), 0755));
    L::Edit e;
    e.game = "snes:game";
    e.control = "btn-a";
    e.text = "Run";
    EXPECT_EQ(L::Status::kIoError, L::writeEdit(path, e));
    EXPECT_EQ(old, slurp(path));
    EXPECT_EQ(std::string("The labels could not be saved"), L::statusText(L::Status::kIoError));
    // The card is out: its ES-DE folder is not made in its place.
    EXPECT_EQ(L::Status::kIoError, L::writeEdit(dir + "/out/ES-DE/nano/button_labels.json", e));
    EXPECT_NE(0, access((dir + "/out").c_str(), F_OK));
}
