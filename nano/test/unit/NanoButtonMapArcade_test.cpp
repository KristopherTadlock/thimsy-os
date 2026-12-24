// The button map's arcade tables (NanoButtonMapArcade): the bounded binary search over a sorted
// table, one "=parent" step, the refusals, and each core's RetroPad -> game button layout. The
// fixtures (test/fixtures/buttonmap/arcade) are excerpts of older tables of tools/arcade-inputs; the tables
// the image ships (mods/buttonmap-arcade in the build repo) are read too, and held to the fixtures' buttons.

#include <gtest/gtest.h>

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "NanoButtonMapArcade.h"
#include "nano_test_fs.h"

using namespace android::bmap::arcade;

namespace {

std::string table(const std::string& name) { return nanotest::fixture("buttonmap/arcade/" + name); }

std::string writeTemp(const nanotest::TempDir& t, const std::string& name, const std::string& text) {
    const std::string p = t / name;
    std::ofstream(p, std::ios::binary) << text;
    return p;
}

// A table of ten-byte lines ("a\t-\tstick\n") after an eight-byte header.
std::string tiny(std::initializer_list<const char*> sets) {
    std::string t = "#core\tm\n";
    for (const char* s : sets) t += std::string(s) + "\t-\tstick\n";
    return t;
}

// The cores with a table, and the settings that pick a game's layout: device type, MAME's button profiles.
struct Core {
    const char* name;
    std::vector<std::pair<int, bool>> settings;
};
const std::vector<Core>& cores() {
    static const std::vector<Core> all = {{"mamearcade", {{1, true}, {1, false}}},
                                          {"mame2003_plus", {{1, false}, {257, false}, {513, false}, {769, false}}},
                                          {"fbneo", {{1, false}, {517, false}, {261, false}}}};
    return all;
}

}  // namespace

TEST(ArcadeKey, NormalisesTheZipName) {
    EXPECT_EQ("sf2", arcadeKey("/storage/emulated/0/ROMs/arcade/SF2.ZIP"));
    EXPECT_EQ("kof98", arcadeKey("/storage/1234-ABCD/ROMs/neogeo/kof98.7z"));
    EXPECT_EQ("1942", arcadeKey("1942.zip"));
    EXPECT_EQ("mslug", arcadeKey("/x/mslug"));
    EXPECT_EQ("", arcadeKey("/x/Some Homebrew (v1).zip"));   // not a set name
    EXPECT_EQ("", arcadeKey("/x/sf2.chd"));
    EXPECT_EQ("", arcadeKey("/x/"));
    EXPECT_EQ("", arcadeKey(""));
    EXPECT_EQ("", arcadeKey("/x/" + std::string(65, 'a') + ".zip"));
}

TEST(ArcadeTable, TablesForTheShippedCores) {
    EXPECT_EQ("mame.tsv", tableFor("mamearcade"));
    EXPECT_EQ("mame2003_plus.tsv", tableFor("mame2003_plus"));
    EXPECT_EQ("fbneo.tsv", tableFor("fbneo"));
    EXPECT_EQ("", tableFor("snes9x"));
}

// The tables the image ships (the build repo's mods/buttonmap-arcade) by the reader's own rules: a line it
// refuses means no button names for that game, and nothing says so. Each line is read in a small table of
// its own, with its parent's line where it names one; some are looked up in the whole file as well.
TEST(ArcadeTable, EveryShippedLineIsRead) {
    const std::string thimsy = nanotest::buildRepo("mods/buttonmap-arcade/mame.tsv");
    if (thimsy.empty()) GTEST_SKIP() << "the build repo's mods/buttonmap-arcade is not reachable (THIMSY_DIR)";
    // What a layout may name: RetroPad's buttons, "-" or nothing for none.
    const std::set<std::string> pads = {"", "-", "b", "a", "y", "x", "l", "r", "l2", "r2", "l3", "r3"};
    for (const Core& c : cores()) {
        const std::string file = thimsy + "/mods/buttonmap-arcade/" + tableFor(c.name);
        ArcadeHeader h;
        ASSERT_TRUE(readArcadeHeader(file, &h)) << file;
        EXPECT_EQ(std::string(c.name), h.core);
        EXPECT_TRUE(h.soSize > 0) << file;   // else the note on a table made for another core never shows
        for (const auto& layout : h.layouts)
            for (const std::string& id : layout.second)
                EXPECT_TRUE(pads.count(id.substr(0, id.find('='))) == 1) << file << " " << layout.first << ": " << id;
        std::map<std::string, std::string> lines;   // set -> its line
        std::ifstream in(file, std::ios::binary);
        for (std::string line; std::getline(in, line);)
            if (line.empty() || line[0] != '#') lines[line.substr(0, line.find('\t'))] = line + "\n";
        ASSERT_FALSE(lines.empty()) << file;
        int n = 0;
        for (const auto& kv : lines) {
            std::string text = kv.second;
            const size_t eq = text.find("\t=");
            if (eq != std::string::npos) {
                const auto parent = lines.find(text.substr(eq + 2, text.size() - eq - 3));
                if (parent != lines.end())
                    text = parent->first < kv.first ? parent->second + text : text + parent->second;
            }
            ArcadeGame g;
            const Lookup r = lookupArcadeText("#core\tx\n" + text, kv.first, &g);
            EXPECT_EQ(Lookup::kFound, r) << file << ": " << kv.second;
            if (r != Lookup::kFound) continue;
            if (n++ % 97 == 0) {
                EXPECT_EQ(Lookup::kFound, lookupArcadeGame(file, kv.first, &g)) << file << ": " << kv.first;
            }
            if (g.viaParent) continue;
            for (const auto& s : c.settings)
                EXPECT_TRUE(layoutFor(g, h, c.name, s.first, s.second).ok) << file << " " << s.first << ": " << kv.second;
        }
    }
}

// The exact buttons the tests below ask of the fixtures are the shipped tables' too, for every game of the
// fixtures and every setting. Layout names are numbered anew at each refresh, and names are added: neither counts.
TEST(ArcadeTable, ShippedGamesHaveTheFixturesButtons) {
    const std::string thimsy = nanotest::buildRepo("mods/buttonmap-arcade/mame.tsv");
    if (thimsy.empty()) GTEST_SKIP() << "the build repo's mods/buttonmap-arcade is not reachable (THIMSY_DIR)";
    for (const Core& c : cores()) {
        const std::string shipped = thimsy + "/mods/buttonmap-arcade/" + tableFor(c.name);
        int games = 0;
        std::ifstream in(table(tableFor(c.name)), std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            if (line.empty() || line[0] == '#') continue;
            const std::string set = line.substr(0, line.find('\t'));
            const std::string where = std::string(c.name) + " " + set;
            games++;
            ArcadeHeader wantHeader, h;
            ArcadeGame want, g;
            ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table(tableFor(c.name)), set, &want, &wantHeader)) << where;
            ASSERT_EQ(Lookup::kFound, lookupArcadeGame(shipped, set, &g, &h)) << where;
            EXPECT_EQ(want.cls, g.cls) << where;
            EXPECT_EQ(want.ways, g.ways) << where;
            EXPECT_EQ(want.buttons, g.buttons) << where;
            EXPECT_EQ(want.buttonsKnown, g.buttonsKnown) << where;
            for (const auto& s : c.settings) {
                const ArcadeLayout a = layoutFor(want, wantHeader, c.name, s.first, s.second);
                const ArcadeLayout b = layoutFor(g, h, c.name, s.first, s.second);
                EXPECT_TRUE(b.ok) << where << " " << s.first;
                EXPECT_TRUE(a.button == b.button) << where << " " << s.first;
                EXPECT_TRUE(a.macro == b.macro) << where << " " << s.first;
            }
        }
        EXPECT_TRUE(games > 0) << c.name;
    }
}

TEST(ArcadeLookup, HitMissAndHeader) {
    ArcadeGame g;
    ArcadeHeader h;
    ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table("mame.tsv"), "sf2", &g, &h));
    EXPECT_EQ("mamearcade", h.core);
    EXPECT_EQ(256938184u, h.soSize);
    EXPECT_EQ("0.289", h.mame);
    EXPECT_EQ(64u, h.lockSha256.size());
    EXPECT_EQ(8u, h.layouts["sf6"].size());
    EXPECT_EQ("sf2", g.set);
    EXPECT_EQ("stick", g.cls);
    EXPECT_EQ(2, g.players);
    EXPECT_EQ(8, g.ways);
    EXPECT_EQ(6, g.buttons);
    EXPECT_TRUE(g.buttonsKnown);
    EXPECT_FALSE(g.viaParent);
    EXPECT_EQ("sf6", g.layout["on"]);
    EXPECT_EQ("std", g.layout["off"]);
    // The first and last lines, and names before, between and after them.
    EXPECT_EQ(Lookup::kFound, lookupArcadeGame(table("mame.tsv"), "1942", &g));
    EXPECT_EQ(Lookup::kFound, lookupArcadeGame(table("mame.tsv"), "umk3", &g));
    for (const char* miss : {"0000", "zzzz", "sf1", "sf2z", "kof97", "a"})
        EXPECT_EQ(Lookup::kNotFound, lookupArcadeGame(table("mame.tsv"), miss, &g)) << miss;
    EXPECT_EQ(Lookup::kNotFound, lookupArcadeGame(table("mame.tsv"), "", &g));
    EXPECT_EQ(Lookup::kNoTable, lookupArcadeGame(table("none.tsv"), "sf2", &g));
    EXPECT_EQ(Lookup::kNoTable, lookupArcadeGame(nanotest::fixture("buttonmap/arcade"), "sf2", &g));   // a folder
    ASSERT_TRUE(readArcadeHeader(table("mame2003_plus.tsv"), &h));
    EXPECT_EQ("mame2003_plus", h.core);
    EXPECT_EQ(10u, h.layouts["769"].size());
}

TEST(ArcadeLookup, CloneTakesItsParentsLine) {
    ArcadeGame g;
    ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table("mame.tsv"), "sf2ua", &g));
    EXPECT_EQ("sf2ua", g.set);
    EXPECT_EQ("sf2", g.parent);
    EXPECT_TRUE(g.viaParent);
    EXPECT_EQ(6, g.buttons);
    EXPECT_EQ("sf6", g.layout["on"]);
    ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table("mame.tsv"), "pacman", &g));
    EXPECT_EQ("puckman", g.parent);
    EXPECT_EQ(4, g.ways);
    EXPECT_EQ(0, g.buttons);
}

TEST(ArcadeLookup, ParentChainFollowedOneStepOnly) {
    // c names b, which names a: a malformed table (merge.py never writes a chain), not a loop.
    const std::string t = "#core\tm\na\t-\tstick\t1\t8\t2\nb\t=a\nc\t=b\nd\t=zz\n";
    ArcadeGame g;
    EXPECT_EQ(Lookup::kFound, lookupArcadeText(t, "b", &g));
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText(t, "c", &g));
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText(t, "d", &g));   // a parent the table lacks
}

TEST(ArcadeLookup, MalformedLinesAreRefused) {
    ArcadeGame g;
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("#core\tm\nSF2\t-\tstick\n", "sf2", &g));       // not a set name
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("#core\tm\nsf2\t-\tstick\tx\n", "sf2", &g));    // players
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("#core\tm\nsf2\t-\tStick\n", "sf2", &g));       // class
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("#core\tm\nsf2\t=a\tb\n", "sf2", &g));          // =parent plus more
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("#core\tm\nsf2\t-\tstick\t2\t8\t999\n", "sf2", &g));
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("#core\tm\na\t-\tstick\n#late\tx\n", "b", &g));  // a header after games
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("no header\n", "sf2", &g));
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("", "sf2", &g));
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("#core\tm\nsf2\t-\tstick", "sf2", &g));         // no line end
}

TEST(ArcadeLookup, UnsortedTableIsRefused) {
    ArcadeGame g;
    // The search reads "q" (smaller than "z": go right), then "c", which can't follow "q".
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText(tiny({"a", "b", "q", "c"}), "z", &g));
    EXPECT_EQ(Lookup::kFound, lookupArcadeText(tiny({"a", "b", "c", "q"}), "c", &g));
    // Equal neighbours are as wrong as falling ones.
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText(tiny({"a", "b", "q", "q"}), "z", &g));
}

TEST(ArcadeLookup, LastBlockIsClampedToTheFile) {
    // Files smaller than one read and a game on the very last line: each read stops at the end.
    nanotest::TempDir t("arcade");
    ArcadeGame g;
    const std::string small = writeTemp(t, "small.tsv", tiny({"a", "b", "c"}));
    EXPECT_EQ(Lookup::kFound, lookupArcadeGame(small, "c", &g));
    EXPECT_EQ(Lookup::kFound, lookupArcadeGame(small, "a", &g));
    std::string big = "#core\tm\n";
    char name[16];
    for (int i = 0; i < 3000; i++) {
        snprintf(name, sizeof(name), "g%05d", i);
        big += std::string(name) + "\t-\tstick\t2\t8\t" + std::to_string(i % 7) + "\n";
    }
    const std::string bigPath = writeTemp(t, "big.tsv", big);
    for (int i : {0, 1, 1499, 2998, 2999}) {
        snprintf(name, sizeof(name), "g%05d", i);
        ASSERT_EQ(Lookup::kFound, lookupArcadeGame(bigPath, name, &g)) << name;
        EXPECT_EQ(i % 7, g.buttons);
    }
    EXPECT_EQ(Lookup::kNotFound, lookupArcadeGame(bigPath, "g03000", &g));
    // A last line cut short (no line end) is refused when the search reaches it.
    const std::string cut = writeTemp(t, "cut.tsv", big.substr(0, big.size() - 1));
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeGame(cut, "g02999", &g));
}

TEST(ArcadeLookup, OverlongLineIsBounded) {
    ArcadeGame g;
    const std::string longLine = "b\t-\tstick\t2\t8\t2\t\t" + std::string(5000, 'x') + "\n";
    const std::string t = "#core\tm\na\t-\tstick\n" + longLine + "c\t-\tstick\n";
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText(t, "b", &g));
    // A header line over the limit is refused too.
    EXPECT_EQ(Lookup::kBadTable, lookupArcadeText("#licence\t" + std::string(2000, 'x') + "\na\t-\tstick\n", "a", &g));
}

TEST(ArcadeLayout, MameProfilesOnAndOff) {
    ArcadeHeader h;
    ArcadeGame g;
    auto layout = [&](const char* set, bool on) {
        EXPECT_EQ(Lookup::kFound, lookupArcadeGame(table("mame.tsv"), set, &g, &h)) << set;
        return layoutFor(g, h, "mamearcade", 1, on);
    };
    // Street Fighter II: punches Y X L, kicks B A R with profiles on; numbered B A Y X L R off.
    ArcadeLayout l = layout("sf2", true);
    ASSERT_TRUE(l.ok);
    EXPECT_EQ("sf6", l.name);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["x"]);
    EXPECT_EQ(3, l.button["l"]);
    EXPECT_EQ(4, l.button["b"]);
    EXPECT_EQ(5, l.button["a"]);
    EXPECT_EQ(6, l.button["r"]);
    EXPECT_EQ(0u, l.button.count("l3"));   // no button 7
    l = layout("sf2", false);
    EXPECT_EQ("std", l.name);
    EXPECT_EQ(1, l.button["b"]);
    EXPECT_EQ(2, l.button["a"]);
    EXPECT_EQ(3, l.button["y"]);
    EXPECT_EQ(4, l.button["x"]);
    EXPECT_EQ(5, l.button["l"]);
    EXPECT_EQ(6, l.button["r"]);
    // King of Fighters '98: the NEOGEO mini pad, A Y, B B, C X, D A; no L or R (four buttons).
    l = layout("kof98", true);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["b"]);
    EXPECT_EQ(3, l.button["x"]);
    EXPECT_EQ(4, l.button["a"]);
    EXPECT_EQ(0u, l.button.count("l"));
    EXPECT_EQ(4u, l.button.size());
    // Samurai Shodown II: layout B (its name list comes before the Neo Geo profile).
    l = layout("samsho2", true);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["x"]);
    EXPECT_EQ(3, l.button["b"]);
    EXPECT_EQ(4, l.button["a"]);
    // Samurai Shodown IV: layout C.
    l = layout("samsho4", true);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["x"]);
    EXPECT_EQ(3, l.button["a"]);
    EXPECT_EQ(4, l.button["b"]);
    // Mortal Kombat II: HP Y, Block L, HK X, LP B, LK A, Run R.
    l = layout("mk2", true);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["l"]);
    EXPECT_EQ(3, l.button["x"]);
    EXPECT_EQ(4, l.button["b"]);
    EXPECT_EQ(5, l.button["a"]);
    EXPECT_EQ(6, l.button["r"]);
    // Tekken 3: four limbs on the diamond.
    l = layout("tekken3", true);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["x"]);
    EXPECT_EQ(3, l.button["b"]);
    EXPECT_EQ(4, l.button["a"]);
    // Pac-Man: a stick and no buttons, either way.
    l = layout("pacman", true);
    EXPECT_TRUE(l.ok);
    EXPECT_TRUE(l.button.empty());
    // A spinner game: -listxml gives a count only, MAME's ports (phase 3) place its one button.
    l = layout("arkanoid", true);
    EXPECT_TRUE(g.buttonsKnown);
    EXPECT_EQ(1u, l.button.size());
    EXPECT_EQ(1, l.button["b"]);
    // A count only (mahjong, no ports read): every position, since which buttons exist is not known.
    l = layout("mjsister", true);
    EXPECT_FALSE(g.buttonsKnown);
    EXPECT_EQ(8u, l.button.size());
    // OutRun: the gear is button 3 (on Y, profiles or not); the pedals are on R2 and L2 (extras).
    l = layout("outrun", true);
    EXPECT_EQ(3, g.buttons);
    EXPECT_EQ(3, l.button["y"]);
    EXPECT_EQ(3u, l.button.size());
    EXPECT_EQ("Gear Shift", gameLabel(g, 3));
    EXPECT_EQ("", gameLabel(g, 1));
    EXPECT_EQ("Accelerate", l.extra["r2"]);
    EXPECT_EQ("Brake", l.extra["l2"]);
}

// FinalBurn Neo's table (phase 2, fbneo_dump.cpp): each device's layout from the core's own input
// code. No .rmp (1) and Classic (5) are the same.
TEST(ArcadeLayout, FbneoTablePerDevice) {
    ArcadeHeader h;
    ArcadeGame g;
    auto layout = [&](const char* set, int device) {
        EXPECT_EQ(Lookup::kFound, lookupArcadeGame(table("fbneo.tsv"), set, &g, &h)) << set;
        return layoutFor(g, h, "fbneo", device, false);
    };
    EXPECT_TRUE(layout("sf2", 1).ok);
    EXPECT_EQ("fbneo", h.core);
    EXPECT_EQ(76151456u, h.soSize);
    // Street Fighter II, Classic: LP Y, MP X, HP L1, LK B, MK A, HK R1; 3x Punch L2, 3x Kick R2.
    for (int dev : {1, 5}) {
        ArcadeLayout l = layout("sf2", dev);
        ASSERT_TRUE(l.ok) << dev;
        EXPECT_EQ(1, l.button["y"]);
        EXPECT_EQ(2, l.button["x"]);
        EXPECT_EQ(3, l.button["l"]);
        EXPECT_EQ(4, l.button["b"]);
        EXPECT_EQ(5, l.button["a"]);
        EXPECT_EQ(6, l.button["r"]);
        EXPECT_EQ("3x Punch", l.macro["l2"]);
        EXPECT_EQ("3x Kick", l.macro["r2"]);
    }
    EXPECT_EQ("Weak Punch", gameLabel(g, 1));
    EXPECT_EQ("Strong Kick", gameLabel(g, 6));
    // Modern: HP R1, HK R2, the 3x macros on L1 / L2.
    ArcadeLayout l = layout("sf2", 517);
    EXPECT_EQ(3, l.button["r"]);
    EXPECT_EQ(6, l.button["r2"]);
    EXPECT_EQ("3x Punch", l.macro["l"]);
    EXPECT_EQ("3x Kick", l.macro["l2"]);
    // King of Fighters '98, Classic: A-D on S, E, W, N; AB R1, CD L1, ABC R2, BCD L2; Select on L3.
    l = layout("kof98", 5);
    EXPECT_EQ(1, l.button["b"]);
    EXPECT_EQ(2, l.button["a"]);
    EXPECT_EQ(3, l.button["y"]);
    EXPECT_EQ(4, l.button["x"]);
    EXPECT_EQ("AB", l.macro["r"]);
    EXPECT_EQ("CD", l.macro["l"]);
    EXPECT_EQ("ABC", l.macro["r2"]);
    EXPECT_EQ("BCD", l.macro["l2"]);
    EXPECT_EQ("Select", l.macro["l3"]);
    // Modern (the NEOGEO mini pad): W, S, N, E.
    l = layout("kof98", 517);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["b"]);
    EXPECT_EQ(3, l.button["x"]);
    EXPECT_EQ(4, l.button["a"]);
    // 6-Button Panel: W, N, L1, S; AB on E.
    l = layout("kof98", 261);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["x"]);
    EXPECT_EQ(3, l.button["l"]);
    EXPECT_EQ(4, l.button["b"]);
    EXPECT_EQ("AB", l.macro["a"]);
    EXPECT_EQ("", gameLabel(g, 1));   // "Button A": the drawing's own name
    // Mortal Kombat: HP Y, Block L1, HK X, LP B, LK A, Block 2 R1.
    l = layout("mk", 5);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(2, l.button["l"]);
    EXPECT_EQ(3, l.button["x"]);
    EXPECT_EQ(4, l.button["b"]);
    EXPECT_EQ(5, l.button["a"]);
    EXPECT_EQ(6, l.button["r"]);
    EXPECT_EQ("Block", gameLabel(g, 2));
    // Killer Instinct: numbered B A Y X R1 L1 (no special case).
    l = layout("kinst", 5);
    EXPECT_EQ(1, l.button["b"]);
    EXPECT_EQ(2, l.button["a"]);
    EXPECT_EQ(3, l.button["y"]);
    EXPECT_EQ(4, l.button["x"]);
    EXPECT_EQ(5, l.button["r"]);
    EXPECT_EQ(6, l.button["l"]);
    // OutRun: Accelerator R2, Brake L2, Gear Shift R1; steering on the left stick.
    l = layout("outrun", 5);
    EXPECT_EQ(1, l.button["r2"]);
    EXPECT_EQ(2, l.button["l2"]);
    EXPECT_EQ(3, l.button["r"]);
    EXPECT_EQ("Steering", l.extra["l_x"]);
    // Robotron: no buttons; the right stick fires.
    l = layout("robotron", 5);
    EXPECT_TRUE(l.button.empty());
    EXPECT_EQ("Fire Left / Right", l.extra["r_x"]);
    EXPECT_EQ("Fire Up / Down", l.extra["r_y"]);
    // Mouse and gun devices have no table layout.
    EXPECT_FALSE(layout("sf2", 773).ok);
}

TEST(ArcadeLabel, CleanUp) {
    EXPECT_EQ("Weak Punch", cleanLabel("P1 Weak Punch"));
    EXPECT_EQ("Jab Punch", cleanLabel("1P Jab Punch"));
    EXPECT_EQ("Jab Punch", cleanLabel("B1: Jab Punch"));
    EXPECT_EQ("Fierce", cleanLabel("B12: Fierce"));
    EXPECT_EQ("Gear Shift", cleanLabel("  Gear \t Shift  "));
    EXPECT_EQ("P2 Start", cleanLabel("P2 Start"));        // another player's name is not stripped
    EXPECT_EQ("B1:", cleanLabel("B1:"));                   // nothing after the prefix: kept as is
    EXPECT_EQ("Bomb", cleanLabel("Bomb"));
    EXPECT_EQ("", cleanLabel("   "));
    EXPECT_EQ("", cleanLabel(""));
    // At most kMaxLabel bytes, never inside a UTF-8 sequence.
    const std::string longName(40, 'x');
    EXPECT_EQ(std::string(kMaxLabel, 'x'), cleanLabel(longName));
    std::string utf8(kMaxLabel - 1, 'a');
    utf8 += "\xC3\xA9";   // an e with acute accent across the limit
    EXPECT_EQ(std::string(kMaxLabel - 1, 'a'), cleanLabel(utf8));
    ArcadeGame g;
    g.labels = {"P1 Shot", "", "B3: Bomb"};
    EXPECT_EQ("Shot", gameLabel(g, 1));
    EXPECT_EQ("", gameLabel(g, 2));
    EXPECT_EQ("Bomb", gameLabel(g, 3));
    EXPECT_EQ("", gameLabel(g, 4));
    EXPECT_EQ("", gameLabel(g, 0));
}

TEST(ArcadeLayout, ExtrasAndKeyboard) {
    const std::string t = "#core\tfbneo\n#layout\tk\tb\n"
                          "mjgame\t-\tmahjong\t1\t0\t1\tc:k;m:k;6:k\t\tkeyboard\n"
                          "twin\t-\ttwinstick\t2\t8\t0\tc:k;m:k;6:k\t\tr_x=P1 Fire;r_y=  ;bad\n";
    ArcadeHeader h;
    ArcadeGame g;
    ASSERT_EQ(Lookup::kFound, lookupArcadeText(t, "mjgame", &g, &h));
    ArcadeLayout l = layoutFor(g, h, "fbneo", 5, false);
    EXPECT_TRUE(l.keyboard);
    EXPECT_TRUE(l.extra.empty());
    ASSERT_EQ(Lookup::kFound, lookupArcadeText(t, "twin", &g, &h));
    l = layoutFor(g, h, "fbneo", 5, false);
    EXPECT_FALSE(l.keyboard);
    EXPECT_EQ("Fire", l.extra["r_x"]);
    EXPECT_EQ(0u, l.extra.count("r_y"));   // nothing left after the clean-up
    EXPECT_EQ(1u, l.extra.size());
}

// The "earlier version" note: only a stat of the installed core against #soSize; nothing when the
// size or the file is unknown.
TEST(ArcadeCore, MadeForAnotherCore) {
    nanotest::TempDir t("arcso");
    const std::string so = writeTemp(t, "fbneo_libretro_android.so", std::string(100, 'x'));
    EXPECT_FALSE(madeForAnotherCore(so, 100));
    EXPECT_TRUE(madeForAnotherCore(so, 101));
    EXPECT_FALSE(madeForAnotherCore(so, 0));
    EXPECT_FALSE(madeForAnotherCore(t / "none.so", 101));
    EXPECT_FALSE(madeForAnotherCore(t.path(), 101));   // a folder
    EXPECT_FALSE(madeForAnotherCore("", 101));
}

// Thimsy's MAME names wrapper is installed under the core's own name; the core it loads is in
// cores/thimsy-real/. A full-size file under the name is a core (RetroArch's updater put it back).
TEST(ArcadeCore, InstalledThroughTheWrapper) {
    nanotest::TempDir t("arcso");
    const std::string dir = t.path();
    EXPECT_EQ(dir + "/mamearcade_libretro_android.so", installedArcadeCore(dir, "mamearcade"));   // none yet
    writeTemp(t, "mamearcade_libretro_android.so", std::string(4096, 'w'));
    EXPECT_EQ(dir + "/mamearcade_libretro_android.so", installedArcadeCore(dir, "mamearcade"));   // no real core
    ASSERT_EQ(0, mkdir((t / "thimsy-real").c_str(), 0700));
    writeTemp(t, "thimsy-real/mamearcade_libretro_android.so", std::string(100, 'x'));
    EXPECT_EQ(dir + "/thimsy-real/mamearcade_libretro_android.so", installedArcadeCore(dir, "mamearcade"));
    EXPECT_TRUE(madeForAnotherCore(installedArcadeCore(dir, "mamearcade"), 101));
    EXPECT_FALSE(madeForAnotherCore(installedArcadeCore(dir, "mamearcade"), 100));
    // A core-sized file under the name is the core itself (sparse: no bytes written).
    ASSERT_EQ(0, truncate((t / "mamearcade_libretro_android.so").c_str(), (off_t)kMaxWrapper));
    EXPECT_EQ(dir + "/mamearcade_libretro_android.so", installedArcadeCore(dir, "mamearcade"));
    EXPECT_EQ("", installedArcadeCore(dir, "../x"));
    EXPECT_EQ("", installedArcadeCore(dir, ""));
    EXPECT_EQ("", installedArcadeCore("", "mamearcade"));
}

// What each RetroPad button does, for the Button Map's rows and RetroArch's Quick Menu > Controls
// (the wrapper core): the game's names through the layout, macros, pedals, Coin, Start, directions.
TEST(ArcadeNames, RetroPadNames) {
    ArcadeHeader h;
    ArcadeGame g;
    auto names = [&](const char* file, const char* set, const char* core, int device, bool on) {
        EXPECT_EQ(Lookup::kFound, lookupArcadeGame(table(file), set, &g, &h)) << set;
        return retroPadNames(g, layoutFor(g, h, core, device, on));
    };
    // Street Fighter II with button profiles off: libretro MAME's numbered B A Y X L R.
    std::map<std::string, std::string> n = names("mame.tsv", "sf2", "mamearcade", 1, false);
    EXPECT_EQ("Weak Punch", n["b"]);
    EXPECT_EQ("Medium Punch", n["a"]);
    EXPECT_EQ("Strong Punch", n["y"]);
    EXPECT_EQ("Weak Kick", n["x"]);
    EXPECT_EQ("Medium Kick", n["l"]);
    EXPECT_EQ("Strong Kick", n["r"]);
    EXPECT_EQ("Coin", n["select"]);
    EXPECT_EQ("Start", n["start"]);
    EXPECT_EQ("Up", n["up"]);
    EXPECT_EQ("Right", n["right"]);
    EXPECT_EQ(0u, n.count("l2"));
    EXPECT_EQ(0u, n.count("l3"));   // no button 7
    // Profiles on: punches on Y X L, kicks on B A R.
    n = names("mame.tsv", "sf2", "mamearcade", 1, true);
    EXPECT_EQ("Weak Punch", n["y"]);
    EXPECT_EQ("Medium Punch", n["x"]);
    EXPECT_EQ("Strong Punch", n["l"]);
    EXPECT_EQ("Weak Kick", n["b"]);
    EXPECT_EQ("Strong Kick", n["r"]);
    // A clone takes its parent's names.
    EXPECT_EQ("Weak Punch", names("mame.tsv", "sf2ua", "mamearcade", 1, true)["y"]);
    // OutRun: the gear on button 3, the pedals on R2 / L2, the wheel left and right.
    n = names("mame.tsv", "outrun", "mamearcade", 1, true);
    EXPECT_EQ("Gear Shift", n["y"]);
    EXPECT_EQ("Button 1", n["b"]);
    EXPECT_EQ("Accelerate", n["r2"]);
    EXPECT_EQ("Brake", n["l2"]);
    EXPECT_EQ("Steering wheel", n["left"]);
    EXPECT_EQ(0u, n.count("up"));
    // King of Fighters '98: no names in MAME, the buttons by number on the NEOGEO mini layout.
    n = names("mame.tsv", "kof98", "mamearcade", 1, true);
    EXPECT_EQ("Button 1", n["y"]);
    EXPECT_EQ("Button 4", n["a"]);
    EXPECT_EQ(0u, n.count("l"));
    // A 4-way game says so only through its directions; a game with no buttons has only Coin and Start.
    n = names("mame.tsv", "puckman", "mamearcade", 1, true);
    EXPECT_EQ(0u, n.count("b"));
    EXPECT_EQ("Up", n["up"]);
    // A dial: the spinner on left and right.
    n = names("mame.tsv", "arkanoid", "mamearcade", 1, true);
    EXPECT_EQ("Spinner", n["left"]);
    EXPECT_EQ(0u, n.count("up"));
    // A trackball and a gun on all four directions.
    ArcadeLayout plain;
    plain.ok = true;
    for (const auto& c : {std::make_pair("trackball", "Trackball"), std::make_pair("lightgun", "Light gun")}) {
        ArcadeGame aimed;
        aimed.cls = c.first;
        n = retroPadNames(aimed, plain);
        EXPECT_EQ(c.second, n["left"]);
        EXPECT_EQ(c.second, n["up"]);
    }
    // FinalBurn Neo: its macros on their pads; MAME 2003-Plus by device type.
    n = names("fbneo.tsv", "sf2", "fbneo", 1, false);
    EXPECT_EQ("3x Punch", n["l2"]);
    EXPECT_EQ("Weak Punch", n["y"]);
    n = names("mame2003_plus.tsv", "sf2", "mame2003_plus", 769, false);
    EXPECT_EQ("Jab Punch", n["y"]);   // MAME 2003-Plus keeps Capcom's names (no CANON groups)
    EXPECT_EQ("Fierce Punch", n["l"]);
    // A count only ("~26": positions not known) names its first buttons by number; a bad layout nothing.
    n = names("mame.tsv", "mjsister", "mamearcade", 1, false);
    EXPECT_EQ("Button 1", n["b"]);
    EXPECT_TRUE(retroPadNames(g, ArcadeLayout()).empty());
}

TEST(ArcadeLayout, Mame2003PlusDeviceTypes) {
    ArcadeHeader h;
    ArcadeGame g;
    ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table("mame2003_plus.tsv"), "sf2", &g, &h));
    ArcadeLayout l = layoutFor(g, h, "mame2003_plus", 1, false);
    EXPECT_EQ("1", l.name);
    EXPECT_EQ(1, l.button["b"]);
    EXPECT_EQ(6, l.button["r"]);
    l = layoutFor(g, h, "mame2003_plus", 769, false);   // 6-Button: Y X L / B A R
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ(3, l.button["l"]);
    EXPECT_EQ(6, l.button["r"]);
    EXPECT_EQ(0u, l.button.count("l2"));   // six buttons only
    l = layoutFor(g, h, "mame2003_plus", 257, false);   // Fightstick: HP on R, HK on R2
    EXPECT_EQ(3, l.button["r"]);
    EXPECT_EQ(6, l.button["r2"]);
    l = layoutFor(g, h, "mame2003_plus", 513, false);   // 8-Button: HP on L, HK on L2
    EXPECT_EQ(3, l.button["l"]);
    EXPECT_EQ(6, l.button["l2"]);
    EXPECT_EQ("1", layoutFor(g, h, "mame2003_plus", 12345, false).name);   // unknown: RetroPad
    EXPECT_FALSE(layoutFor(g, h, "mamearcade", 1, true).ok);   // a line without on/off
}

TEST(ArcadeLayout, FbneoDevicesAndMacros) {
    EXPECT_EQ(FbneoDevice::kClassic, fbneoDevice(1));   // no .rmp: RetroArch's RetroPad is Classic
    EXPECT_EQ(FbneoDevice::kClassic, fbneoDevice(5));
    EXPECT_EQ(FbneoDevice::kModern, fbneoDevice(517));
    EXPECT_EQ(FbneoDevice::kSixButton, fbneoDevice(261));
    EXPECT_EQ(FbneoDevice::kOther, fbneoDevice(773));
    // Phase 2's FBNeo lines name a layout per device; macros ride along.
    const std::string t = "#core\tfbneo\n#layout\tneoc\tb,a,y,x,r=AB,l=CD,r2=ABC,l2=BCD\n"
                          "#layout\tneom\ty,b,x,a,r2=AB,r=CD,l2=ABC,l=BCD\n"
                          "kof98\t-\tneogeo\t2\t8\t4\tc:neoc;m:neom;6:neoc\n";
    ArcadeHeader h;
    ArcadeGame g;
    ASSERT_EQ(Lookup::kFound, lookupArcadeText(t, "kof98", &g, &h));
    ArcadeLayout l = layoutFor(g, h, "fbneo", 1, false);
    EXPECT_EQ("neoc", l.name);
    EXPECT_EQ(1, l.button["b"]);
    EXPECT_EQ("AB", l.macro["r"]);
    EXPECT_EQ("BCD", l.macro["l2"]);
    l = layoutFor(g, h, "fbneo", 517, false);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ("CD", l.macro["r"]);
    EXPECT_FALSE(layoutFor(g, h, "fbneo", 773, false).ok);
}

TEST(ArcadeLayout, ClassWords) {
    EXPECT_EQ("Spinner", classWords("dial"));
    EXPECT_EQ("Needs a keyboard", classWords("mahjong"));
    EXPECT_EQ("Needs a keyboard", classWords("keypad"));
    EXPECT_EQ("Not supported on a controller", classWords("gambling"));
    EXPECT_EQ("Light gun", classWords("lightgun"));
    EXPECT_EQ("", classWords("stick"));
    EXPECT_EQ("", classWords("neogeo"));
}

// ---- phase 4: the class drawings and the header's notes ----

TEST(ArcadeDrawing, EachClassItsPanel) {
    ArcadeHeader h;
    ArcadeGame g;
    auto drawing = [&](const char* tsv, const char* set) {
        EXPECT_EQ(Lookup::kFound, lookupArcadeGame(table(tsv), set, &g, &h)) << set;
        return drawingFor(g);
    };
    EXPECT_EQ("arcade6", drawing("mame.tsv", "sf2"));
    EXPECT_EQ("neogeo", drawing("mame.tsv", "kof98"));
    EXPECT_EQ("arcade4", drawing("mame.tsv", "tekken3"));
    EXPECT_EQ("arcade2", drawing("mame.tsv", "1942"));
    EXPECT_EQ("arcade1", drawing("mame.tsv", "pacman"));   // no buttons: the stick and one
    EXPECT_EQ("dial", drawing("mame.tsv", "arkanoid"));
    EXPECT_EQ("driving", drawing("mame.tsv", "outrun"));
    EXPECT_EQ("twinstick", drawing("mame.tsv", "robotron"));
    EXPECT_EQ("", drawing("mame.tsv", "mjsister"));         // mahjong: the table only
    EXPECT_EQ("lightgun", drawing("fbneo.tsv", "opwolf"));
    EXPECT_EQ("arcade3", drawing("fbneo.tsv", "ddonpach"));
    EXPECT_EQ("flight", drawing("mame2003_plus.tsv", "outrun"));   // MAME 2003-Plus calls it analog
    ArcadeGame t;
    for (const char* c : {"trackball", "keypad", "gambling"}) {
        t.cls = c;
        EXPECT_EQ(std::string(c) == "trackball" ? "trackball" : "", drawingFor(t)) << c;
    }
    t.cls = "buttons";
    t.buttons = 8;
    EXPECT_EQ("arcade6", drawingFor(t));
    t.buttons = 5;   // no panel of five: a button 5 would have no place on arcade4
    EXPECT_EQ("arcade6", drawingFor(t));
}

TEST(ArcadeDrawing, HeaderNotes) {
    ArcadeHeader h;
    ArcadeGame g;
    auto notes = [&](const char* tsv, const char* set, const char* core) {
        EXPECT_EQ(Lookup::kFound, lookupArcadeGame(table(tsv), set, &g, &h)) << set;
        return headerNotes(g, layoutFor(g, h, core, 1, true));
    };
    EXPECT_EQ(std::vector<std::string>{"4-way stick"}, notes("mame.tsv", "pacman", "mamearcade"));
    EXPECT_EQ(std::vector<std::string>{}, notes("mame.tsv", "sf2", "mamearcade"));
    EXPECT_EQ(std::vector<std::string>{"Spinner: left stick"}, notes("mame.tsv", "arkanoid", "mamearcade"));
    EXPECT_EQ(std::vector<std::string>{"Needs a keyboard"}, notes("mame.tsv", "mjsister", "mamearcade"));
    // MAME's twin stick names no axis; FinalBurn Neo's Robotron fires with the right stick.
    EXPECT_EQ(std::vector<std::string>{"Aim: right stick"}, notes("mame.tsv", "robotron", "mamearcade"));
    EXPECT_EQ(std::vector<std::string>{"Aim: right stick"}, notes("fbneo.tsv", "robotron", "fbneo"));
    ArcadeGame t;
    t.cls = "twinstick";
    ArcadeLayout throttle;
    throttle.extra["r_y"] = "Throttle";   // After Burner's right stick (FinalBurn Neo classes it twin stick)
    EXPECT_TRUE(headerNotes(t, throttle).empty());
    t.cls = "gambling";
    EXPECT_EQ(std::vector<std::string>{"Not supported on a controller"}, headerNotes(t, ArcadeLayout()));
    t.cls = "stick";
    t.ways = 2;
    ArcadeLayout kb;
    kb.keyboard = true;
    EXPECT_EQ((std::vector<std::string>{"2-way stick", "Needs a keyboard"}), headerNotes(t, kb));
}

// ---- phase 5: libretro MAME's own input settings ----

namespace {

std::string cfgFor(const std::string& system, const std::string& ports) {
    return "<?xml version=\"1.0\"?>\n<!-- This file is autogenerated; comments and unknown tags will be stripped -->\n"
           "<mameconfig version=\"10\">\n    <system name=\"" + system + "\">\n        <input>\n" + ports +
           "        </input>\n    </system>\n</mameconfig>\n";
}

std::string port(int k, const std::string& seq) {
    return "            <port tag=\":IN1\" type=\"P1_BUTTON" + std::to_string(k) + "\" mask=\"16\" defvalue=\"0\">\n"
           "                <newseq type=\"standard\">\n                    " + seq + "\n                </newseq>\n"
           "            </port>\n";
}

ArcadeLayout mameLayout(const char* set, bool on) {
    ArcadeHeader h;
    ArcadeGame g;
    EXPECT_EQ(Lookup::kFound, lookupArcadeGame(table("mame.tsv"), set, &g, &h)) << set;
    return layoutFor(g, h, "mamearcade", 1, on);
}

}  // namespace

TEST(MameCfg, Folder) {
    SaveDirInputs in;
    in.savefileDirectory = "default";
    in.defaultDir = "/storage/emulated/0/RetroArch/saves";
    in.romPath = "/storage/emulated/0/ROMs/arcade/sf2.zip";
    in.library = "MAME";
    // RetroArch's defaults: sorted by core.
    EXPECT_EQ("/storage/emulated/0/RetroArch/saves/MAME/mame/cfg", mameCfgFolder(in));
    in.sortByCore = false;
    EXPECT_EQ("/storage/emulated/0/RetroArch/saves/mame/cfg", mameCfgFolder(in));
    in.sortByContent = true;   // the content folder's name, then the core's
    in.sortByCore = true;
    EXPECT_EQ("/storage/emulated/0/RetroArch/saves/arcade/MAME/mame/cfg", mameCfgFolder(in));
    in.savefileDirectory = "/storage/1234-ABCD/saves/";
    in.sortByContent = false;
    EXPECT_EQ("/storage/1234-ABCD/saves/MAME/mame/cfg", mameCfgFolder(in));
    in.inContentDir = true;   // saves beside the content
    EXPECT_EQ("/storage/emulated/0/ROMs/arcade/MAME/mame/cfg", mameCfgFolder(in));
    in.inContentDir = false;
    in.savefileDirectory = "";   // an empty setting: the content's folder too
    EXPECT_EQ("/storage/emulated/0/ROMs/arcade/MAME/mame/cfg", mameCfgFolder(in));
}

TEST(MameCfg, ParsesTheGamesButtons) {
    MameCfgButtons b;
    const std::string text = cfgFor("sf2", port(1, "JOYCODE_1_BUTTON3") + port(2, "KEYCODE_LCONTROL OR JOYCODE_1_BUTTON5") +
                                               port(3, "NONE") + port(4, "JOYCODE_2_BUTTON1") +
                                               "            <port tag=\":IN0\" type=\"P1_JOYSTICK_UP\" mask=\"1\" "
                                               "defvalue=\"1\">\n<newseq type=\"standard\">JOYCODE_1_HAT1UP</newseq>\n"
                                               "</port>\n");
    ASSERT_TRUE(parseMameCfg(text, "sf2", &b));
    EXPECT_EQ(4u, b.size());
    EXPECT_EQ(std::vector<int>{3}, b[1]);
    EXPECT_EQ(std::vector<int>{5}, b[2]);
    EXPECT_TRUE(b[3].empty());   // NONE
    EXPECT_TRUE(b[4].empty());   // player 2's pad: not on this one
    // Another game's settings, or default.cfg's own system.
    EXPECT_FALSE(parseMameCfg(text, "sf2ua", &b));
    ASSERT_TRUE(parseMameCfg(cfgFor("default", port(1, "JOYCODE_1_BUTTON2")), "default", &b));
    EXPECT_EQ(std::vector<int>{2}, b[1]);
}

// "OR" gives a button a second pad button.
TEST(MameCfg, EveryAlternativeOfASequence) {
    MameCfgButtons b;
    ASSERT_TRUE(parseMameCfg(cfgFor("sf2", port(1, "JOYCODE_1_BUTTON3 OR KEYCODE_LCONTROL OR JOYCODE_1_BUTTON1") +
                                               port(2, "JOYCODE_1_BUTTON5 JOYCODE_1_BUTTON6 OR JOYCODE_1_BUTTON5")),
                             "sf2", &b));
    EXPECT_EQ((std::vector<int>{3, 1}), b[1]);
    EXPECT_EQ(std::vector<int>{5}, b[2]);
    ArcadeLayout l = mameLayout("sf2", false);   // B A Y X L R
    ASSERT_TRUE(applyMameCfg({{1, {3, 1}}}, &l, 6));
    EXPECT_EQ(1, l.button["b"]);
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ((std::vector<std::pair<std::string, int>>{{"y", 3}}), l.more);
}

// Two buttons pressed one after the other in MAME's menu are saved as both held together, and one pressed
// twice as "NOT" it: neither may be shown as a button that presses it.
TEST(MameCfg, HeldTogetherAndNot) {
    const std::pair<const char*, std::vector<int>> cases[] = {
        {"JOYCODE_1_BUTTON5 JOYCODE_1_BUTTON6", {}},
        {"KEYCODE_LSHIFT JOYCODE_1_BUTTON5", {}},
        {"JOYCODE_1_BUTTON5 JOYCODE_1_BUTTON6 OR JOYCODE_1_BUTTON2", {2}},
        {"JOYCODE_1_BUTTON1 NOT JOYCODE_1_BUTTON2", {1}},
        {"NOT JOYCODE_1_BUTTON2 JOYCODE_1_BUTTON1", {1}},
        {"KEYCODE_LCONTROL NOT JOYCODE_1_BUTTON2 OR JOYCODE_1_BUTTON3", {3}},
        {"NOT JOYCODE_1_BUTTON2", {}},
        {"\n                JOYCODE_1_BUTTON4\n            ", {4}},   // as MAME lays the file out
    };
    for (const auto& c : cases) {
        MameCfgButtons b;
        ASSERT_TRUE(parseMameCfg(cfgFor("sf2", port(1, c.first)), "sf2", &b)) << c.first;
        ASSERT_EQ(1u, b.count(1)) << c.first;
        EXPECT_EQ(c.second, b[1]) << c.first;
    }
    // On the map: L alone keeps its own Medium Kick and does not get Weak Punch, which no button has.
    ArcadeLayout l = mameLayout("sf2", false);   // B A Y X L R
    const std::map<std::string, int> before = l.button;
    ASSERT_TRUE(applyMameCfg({{1, std::vector<int>()}}, &l, 6));
    EXPECT_EQ(before.at("l"), l.button["l"]);
    EXPECT_TRUE(l.more.empty());
    for (const auto& kv : l.button) EXPECT_NE(1, kv.second) << kv.first;
}

// A setting put in a comment is not MAME's, wherever the comment stands; of two for one button the last counts.
TEST(MameCfg, CommentsAndASecondPort) {
    MameCfgButtons b;
    ASSERT_TRUE(parseMameCfg(cfgFor("sf2", "<!--" + port(1, "JOYCODE_1_BUTTON6") + "-->\n" + port(2, "JOYCODE_1_BUTTON4")),
                             "sf2", &b));
    EXPECT_EQ(0u, b.count(1));
    EXPECT_EQ(std::vector<int>{4}, b[2]);
    // A whole system in a comment before the real one.
    std::string text = cfgFor("sf2", port(1, "JOYCODE_1_BUTTON3"));
    text.insert(text.find("    <system"), "<!-- <system name=\"sf2\"><input></input></system> -->\n");
    ASSERT_TRUE(parseMameCfg(text, "sf2", &b));
    EXPECT_EQ(std::vector<int>{3}, b[1]);
    // A comment that never closes takes the rest of the file with it.
    EXPECT_FALSE(parseMameCfg(cfgFor("sf2", port(1, "JOYCODE_1_BUTTON3") + "<!--"), "sf2", &b));
    EXPECT_TRUE(b.empty());
    ASSERT_TRUE(parseMameCfg(cfgFor("sf2", port(1, "JOYCODE_1_BUTTON3") + port(1, "JOYCODE_1_BUTTON4")), "sf2", &b));
    EXPECT_EQ(std::vector<int>{4}, b[1]);
}

TEST(MameCfg, MalformedAndLargeChangeNothing) {
    MameCfgButtons b;
    EXPECT_FALSE(parseMameCfg("<html></html>", "sf2", &b));                     // not a MAME cfg
    std::string cut = cfgFor("sf2", port(1, "JOYCODE_1_BUTTON3"));
    EXPECT_FALSE(parseMameCfg(cut.substr(0, cut.find("</port>")), "sf2", &b));   // a port that never closes
    EXPECT_FALSE(parseMameCfg(cut.substr(0, cut.find("</system>")), "sf2", &b)); // nor the system
    EXPECT_TRUE(b.empty());
    std::string big = cfgFor("sf2", port(1, "JOYCODE_1_BUTTON3") + "<!--" + std::string(kMaxMameCfg, 'x') + "-->");
    EXPECT_FALSE(parseMameCfg(big, "sf2", &b));
    // Just under the cap it is read.
    std::string fits = cfgFor("sf2", port(1, "JOYCODE_1_BUTTON3"));
    fits.insert(fits.find("<mameconfig"), "<!--" + std::string(kMaxMameCfg - fits.size() - 7, 'x') + "-->");
    ASSERT_EQ(kMaxMameCfg, fits.size());
    EXPECT_TRUE(parseMameCfg(fits, "sf2", &b));
    EXPECT_EQ(std::vector<int>{3}, b[1]);
}

// The cfg's joystick button j is the RetroPad button the active layout reads for button j: with
// profiles off button 3 is Y, with Street Fighter's profile on L.
TEST(MameCfg, InvertedThroughTheActiveLayout) {
    const MameCfgButtons swap13 = {{1, {3}}, {3, {1}}};
    ArcadeLayout off = mameLayout("sf2", false);
    ASSERT_TRUE(applyMameCfg(swap13, &off));
    EXPECT_EQ(1, off.button["y"]);   // Jab moved to joystick button 3 = Y
    EXPECT_EQ(3, off.button["b"]);
    ArcadeLayout on = mameLayout("sf2", true);
    ASSERT_TRUE(applyMameCfg(swap13, &on));
    EXPECT_EQ(1, on.button["l"]);    // profile on: joystick button 3 is L
    EXPECT_EQ(3, on.button["y"]);
    // King of Fighters '98, the Neo Geo profile (Y B X A): A on joystick button 2 is B.
    ArcadeLayout neo = mameLayout("kof98", true);
    ASSERT_TRUE(applyMameCfg({{1, {2}}, {2, {1}}}, &neo));
    EXPECT_EQ(1, neo.button["b"]);
    EXPECT_EQ(2, neo.button["y"]);
    // Samurai Shodown II's layout B (Y X B A): button 4 set to NONE has no button; one to 3 is on B.
    ArcadeLayout b = mameLayout("samsho2", true);
    ASSERT_TRUE(applyMameCfg({{4, std::vector<int>()}, {1, {3}}}, &b));
    EXPECT_EQ(1, b.button["b"]);
    for (const auto& kv : b.button) EXPECT_NE(4, kv.second) << kv.first;
    // Settings that change nothing say so.
    ArcadeLayout same = mameLayout("sf2", true);
    EXPECT_FALSE(applyMameCfg({{1, {1}}, {2, {2}}}, &same));
    EXPECT_EQ(8u, same.joy.size());
    // A button past the game's own (default.cfg is every game's): nothing, with the count given.
    ArcadeLayout two = mameLayout("1942", false);
    const std::map<std::string, int> before = two.button;
    EXPECT_FALSE(applyMameCfg({{3, {1}}}, &two, 2));
    EXPECT_EQ(before, two.button);
    EXPECT_TRUE(applyMameCfg({{2, {1}}, {3, {2}}}, &two, 2));
    EXPECT_EQ((std::vector<std::pair<std::string, int>>{{"b", 2}}), two.more);   // beside button 1
    EXPECT_EQ(0u, two.button.count("a"));
    for (const auto& kv : two.button) EXPECT_NE(3, kv.second) << kv.first;
}

// MAME saves only the port the player changed: Street Fighter II's Weak Punch moved to joystick button 3
// (Y) leaves Strong Punch on Y too, and MAME presses both. The map used to lose Strong Punch.
TEST(MameCfg, TheButtonAlreadyThereStays) {
    ArcadeLayout l = mameLayout("sf2", false);
    ASSERT_TRUE(applyMameCfg({{1, {3}}}, &l, 6));
    EXPECT_EQ(0u, l.button.count("b"));
    EXPECT_EQ(1, l.button["y"]);
    EXPECT_EQ((std::vector<std::pair<std::string, int>>{{"y", 3}}), l.more);
    // The game's own cfg over default.cfg moves it back: the layout is as it was.
    const std::map<std::string, int> before = mameLayout("sf2", false).button;
    ASSERT_TRUE(applyMameCfg({{1, {1}}}, &l, 6));
    EXPECT_EQ(before, l.button);
    EXPECT_TRUE(l.more.empty());
}

// ---- build 44, plan §15.6: names beyond the core's own ----

namespace {

ArcadeGame lineOf(const std::string& line) {
    ArcadeGame g;
    const std::string set = line.substr(0, line.find('\t'));
    EXPECT_EQ(Lookup::kFound, lookupArcadeText("#core\tm\n#layout\tstd\tb,a,y,x,l,r\n" + line + "\n", set, &g)) << line;
    return g;
}

}  // namespace

// Where a line's names come from: the core's own, Thimsy's ("names=thimsy"), or FinalBurn Neo's set
// in fbneo.tsv ("names=fbneo:SET"). The mark is no control: layoutFor leaves it out of the extras.
TEST(ArcadeNames, WhereTheNamesComeFrom) {
    std::string set;
    EXPECT_EQ(NamesFrom::kCore, namesFrom(lineOf("sf2\t-\tstick\t2\t8\t6\ton:std;off:std\tA|B|C|D|E|F"), &set));
    EXPECT_EQ(NamesFrom::kThimsy, namesFrom(lineOf("mslug\t-\tneogeo\t2\t8\t4\ton:std;off:std\tShoot|Jump|Grenade|\tnames=thimsy")));
    const ArcadeGame m = lineOf("ssf2t\t-\tstick\t2\t8\t6\ton:std;off:std\t\tr2=Accelerate;names=fbneo:ssf2t");
    EXPECT_EQ(NamesFrom::kFbneo, namesFrom(m, &set));
    EXPECT_EQ("ssf2t", set);
    EXPECT_EQ(NamesFrom::kCore, namesFrom(lineOf("x\t-\tstick\t2\t8\t1\ton:std;off:std\t\tnames=fbneo:Bad Set")));
    ArcadeHeader h;
    ArcadeGame g;
    ASSERT_EQ(Lookup::kFound, lookupArcadeText("#core\tmamearcade\n#layout\tstd\tb,a,y,x,l,r\n"
                                               "ssf2t\t-\tstick\t2\t8\t6\ton:std;off:std\t\tr2=Accelerate;names=fbneo:ssf2t\n",
                                               "ssf2t", &g, &h));
    const ArcadeLayout lay = layoutFor(g, h, "mamearcade", 1, true);
    ASSERT_TRUE(lay.ok);
    EXPECT_EQ(1u, lay.extra.size());   // the pedal, not the mark
    EXPECT_EQ("Accelerate", lay.extra.at("r2"));
    EXPECT_EQ(0u, retroPadNames(g, lay).count("names"));
}

// FinalBurn Neo's names onto a marked line: only with the same known number of buttons and names of
// FinalBurn Neo's own (not Thimsy's in fbneo.tsv).
TEST(ArcadeNames, BorrowFbneoNames) {
    ArcadeGame fb;
    ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table("fbneo.tsv"), "ssf2t", &fb));
    ArcadeGame g = lineOf("ssf2t\t-\tstick\t2\t8\t6\ton:std;off:std\t\tnames=fbneo:ssf2t");
    ASSERT_TRUE(borrowFbneoNames(fb, &g));
    EXPECT_EQ("Weak Punch", gameLabel(g, 1));
    EXPECT_EQ("Strong Kick", gameLabel(g, 6));
    EXPECT_EQ("Button names from FinalBurn Neo", namesNote(NamesFrom::kFbneo, g));
    ArcadeGame five = lineOf("x\t-\tstick\t2\t8\t5\ton:std;off:std\t\tnames=fbneo:ssf2t");
    EXPECT_FALSE(borrowFbneoNames(fb, &five));                    // another count
    EXPECT_TRUE(five.labels.empty());
    ArcadeGame count = lineOf("x\t-\tstick\t2\t8\t~6\ton:std;off:std\t\tnames=fbneo:ssf2t");
    EXPECT_FALSE(borrowFbneoNames(fb, &count));                   // positions not known
    ArcadeGame thimsyFb;
    ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table("fbneo.tsv"), "mslug", &thimsyFb));
    ArcadeGame neo = lineOf("mslug\t-\tneogeo\t2\t8\t4\ton:std;off:std\t\tnames=fbneo:mslug");
    EXPECT_FALSE(borrowFbneoNames(thimsyFb, &neo));               // Thimsy's names are no FinalBurn Neo names
    ArcadeGame generic;
    ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table("fbneo.tsv"), "kof98", &generic));
    ArcadeGame kof = lineOf("kof98\t-\tneogeo\t2\t8\t4\ton:std;off:std\t\tnames=fbneo:kof98");
    EXPECT_FALSE(borrowFbneoNames(generic, &kof));                // no names at all
}

TEST(ArcadeNames, Note) {
    const ArcadeGame mine = lineOf("mslug\t-\tneogeo\t2\t8\t4\ton:std;off:std\tShoot|Jump|Grenade|\tnames=thimsy");
    EXPECT_EQ("Button names written by Thimsy", namesNote(NamesFrom::kThimsy, mine));
    EXPECT_EQ("", namesNote(NamesFrom::kCore, mine));
    EXPECT_EQ("", namesNote(NamesFrom::kThimsy, lineOf("x\t-\tstick\t2\t8\t2\ton:std;off:std\t|\tnames=thimsy")));
    EXPECT_EQ("", namesNote(NamesFrom::kFbneo, lineOf("x\t-\tstick\t2\t8\t~2\ton:std;off:std\tA|B")));
}

// Thimsy's names follow each core's numbering and each device type or profile: Metal Slug's A
// (Shoot), B (Jump), C (Grenade) wherever the core puts the Neo Geo's A, B and C.
TEST(ArcadeNames, ThimsysNamesFollowEachCoresLayout) {
    struct Case {
        const char* table;
        const char* core;
        int device;
        bool profiles;
        const char *shoot, *jump, *grenade;
    } cases[] = {
        {"mame.tsv", "mamearcade", 1, true, "y", "b", "x"},         // MAME's profile: the NEOGEO mini pad
        {"mame.tsv", "mamearcade", 1, false, "b", "a", "y"},        // profiles off: numbered
        {"fbneo.tsv", "fbneo", 1, false, "b", "a", "y"},            // Classic (no .rmp)
        {"fbneo.tsv", "fbneo", 517, false, "y", "b", "x"},          // Modern
        {"fbneo.tsv", "fbneo", 261, false, "y", "x", "l"},          // 6-Button Panel
        {"mame2003_plus.tsv", "mame2003_plus", 1, false, "b", "a", "y"},
        {"mame2003_plus.tsv", "mame2003_plus", 769, false, "y", "x", "l"},
    };
    for (const Case& c : cases) {
        const std::string where = std::string(c.core) + " " + std::to_string(c.device) + (c.profiles ? " on" : "");
        ArcadeHeader h;
        ArcadeGame g;
        ASSERT_EQ(Lookup::kFound, lookupArcadeGame(table(c.table), "mslug", &g, &h));
        EXPECT_EQ(NamesFrom::kThimsy, namesFrom(g));
        const ArcadeLayout lay = layoutFor(g, h, c.core, c.device, c.profiles);
        ASSERT_TRUE(lay.ok) << where;
        const auto names = retroPadNames(g, lay);
        EXPECT_EQ("Shoot", names.at(c.shoot)) << where;
        EXPECT_EQ("Jump", names.at(c.jump)) << where;
        EXPECT_EQ("Grenade", names.at(c.grenade)) << where;
    }
}

// FinalBurn Neo puts two of Forgotten Worlds' buttons on one pad button, twice: the first is the pad's
// button, the other stays in `more`; one past the game's buttons is in neither.
TEST(ArcadeLayout, TwoGameButtonsOnOnePadButton) {
    const std::string t = "#core\tfbneo\n#layout\tp87\tr,b,a,b,a,r\n"
                          "forgottn\t-\ttwinstick\t2\t8\t5\tc:p87;m:p87;6:p87\n";
    ArcadeHeader h;
    ArcadeGame g;
    ASSERT_EQ(Lookup::kFound, lookupArcadeText(t, "forgottn", &g, &h));
    const ArcadeLayout l = layoutFor(g, h, "fbneo", 1, false);
    const std::map<std::string, int> first = {{"a", 3}, {"b", 2}, {"r", 1}};
    const std::vector<std::pair<std::string, int>> more = {{"b", 4}, {"a", 5}};
    EXPECT_EQ(first, l.button);
    EXPECT_EQ(more, l.more);
}
