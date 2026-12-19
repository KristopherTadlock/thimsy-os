#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoReturnPlace.h"

using namespace nanoreturnplace;

namespace {
struct Sys { std::string id; std::vector<std::string> roms; };

// The same file spelled with the /sdcard or the /data/media/0 prefix.
bool sameSpelling(const std::string& a, const std::string& b) {
    auto cut = [](const std::string& p) {
        for (const char* pre : {"/data/media/0/", "/sdcard/", "/storage/emulated/0/"})
            if (p.rfind(pre, 0) == 0) return p.substr(std::string(pre).size());
        return p;
    };
    return cut(a) == cut(b);
}

std::vector<Sys> lists() {
    return {{"nes", {"/sdcard/roms/nes/Zelda.nes", "/sdcard/roms/nes/Mario.nes"}},
            {"psx", {"/sdcard/roms/psx/Crash.cue", "/sdcard/roms/psx/FF7.m3u", "/sdcard/roms/psx/Mario.cue"}},
            {"snes", {}}};
}
}  // namespace

TEST(ReturnPlace, TheExactPathInItsOwnSystem) {
    const Place p = resolve(lists(), "psx", "/sdcard/roms/psx/FF7.m3u", sameSpelling);
    EXPECT_EQ(p.kind, Kind::Exact);
    EXPECT_EQ(p.sys, 1);
    EXPECT_EQ(p.game, 1);
}

TEST(ReturnPlace, AMultiDiscPlaylistIsAGameLikeAny) {
    const Place p = resolve(lists(), "psx", "/sdcard/roms/psx/FF7.m3u", sameSpelling);
    EXPECT_EQ(p.kind, Kind::Exact);
    EXPECT_EQ(p.game, 1);
}

TEST(ReturnPlace, AnotherSpellingOfTheSameFile) {
    const Place p = resolve(lists(), "psx", "/data/media/0/roms/psx/Mario.cue", sameSpelling);
    EXPECT_EQ(p.kind, Kind::SameFile);
    EXPECT_EQ(p.sys, 1);
    EXPECT_EQ(p.game, 2);
}

TEST(ReturnPlace, ASystemIdKeepsTheSameNameInTwoSystemsApart) {
    // Mario.nes and Mario.cue differ here, but a copy of one file in two systems must stay in its own.
    std::vector<Sys> two = {{"a", {"/sdcard/roms/x/Game.bin"}}, {"b", {"/sdcard/roms/x/Game.bin"}}};
    const Place p = resolve(two, "b", "/sdcard/roms/x/Game.bin", sameSpelling);
    EXPECT_EQ(p.kind, Kind::Exact);
    EXPECT_EQ(p.sys, 1);
    EXPECT_EQ(p.game, 0);
}

TEST(ReturnPlace, TheGameGoneFromItsSystemFallsBackToTheSystemTop) {
    const Place p = resolve(lists(), "psx", "/sdcard/roms/psx/Removed.cue", sameSpelling);
    EXPECT_EQ(p.kind, Kind::SystemOnly);
    EXPECT_EQ(p.sys, 1);
    EXPECT_EQ(p.game, 0);
}

TEST(ReturnPlace, TheGameIsNeverFoundInAnotherSystem) {
    // The path is in nes, the id says psx: not found, and never the nes game.
    const Place p = resolve(lists(), "psx", "/sdcard/roms/nes/Zelda.nes", sameSpelling);
    EXPECT_EQ(p.kind, Kind::SystemOnly);
    EXPECT_EQ(p.sys, 1);
}

TEST(ReturnPlace, TheSystemGoneMeansNothingToDo) {
    const Place p = resolve(lists(), "saturn", "/sdcard/roms/saturn/X.cue", sameSpelling);
    EXPECT_EQ(p.kind, Kind::None);
    EXPECT_EQ(p.sys, -1);
    EXPECT_EQ(p.game, -1);
}

TEST(ReturnPlace, NoSystemIdSearchesEverySystemButNeverGuesses) {
    // A Recently Played entry knows only the path.
    Place p = resolve(lists(), "", "/sdcard/roms/nes/Mario.nes", sameSpelling);
    EXPECT_EQ(p.kind, Kind::Exact);
    EXPECT_EQ(p.sys, 0);
    EXPECT_EQ(p.game, 1);
    p = resolve(lists(), "", "/sdcard/roms/nes/Gone.nes", sameSpelling);
    EXPECT_EQ(p.kind, Kind::None);   // no system to fall back to
}

TEST(ReturnPlace, AnEmptySystemListsNothing) {
    const Place p = resolve(lists(), "snes", "/sdcard/roms/snes/A.sfc", sameSpelling);
    EXPECT_EQ(p.kind, Kind::SystemOnly);
    EXPECT_EQ(p.sys, 2);
    EXPECT_EQ(resolve(std::vector<Sys>(), "psx", "x", sameSpelling).kind, Kind::None);
}

TEST(ReturnPlace, TheExactPathBeatsAnEarlierSameFile) {
    std::vector<Sys> s = {{"psx", {"/data/media/0/roms/G.cue", "/sdcard/roms/G.cue"}}};
    const Place p = resolve(s, "psx", "/sdcard/roms/G.cue", sameSpelling);
    EXPECT_EQ(p.kind, Kind::Exact);
    EXPECT_EQ(p.game, 1);
}

TEST(ReturnPlace, EncodeDecodeRoundTrip) {
    const std::string v = encode("psx", "key|with|bars");
    EXPECT_EQ(v, "psx|key|with|bars");
    std::string id, key;
    ASSERT_TRUE(decode(v, &id, &key));
    EXPECT_EQ(id, "psx");
    EXPECT_EQ(key, "key|with|bars");
}

TEST(ReturnPlace, MalformedInputIsRefused) {
    EXPECT_EQ(encode("", "k"), "");
    EXPECT_EQ(encode("psx", ""), "");
    EXPECT_EQ(encode("p|sx", "k"), "");
    std::string id, key;
    EXPECT_FALSE(decode("", &id, &key));
    EXPECT_FALSE(decode("psx", &id, &key));
    EXPECT_FALSE(decode("|key", &id, &key));
    EXPECT_FALSE(decode("psx|", &id, &key));
}

// Item searchui52: a search opened from a game list's Game Options launches while the ES-DE home wears the
// Minima theme (mEsdeTheme false, mEsdeSettingsMinima true). That is still the ES-DE home: the menu is placed
// by the ES-DE cursor, and the place does not go in the property the ES-DE home never reads.
TEST(ReturnPlace, TheEsdeHomeIsEitherFlag) {
    EXPECT_TRUE(esdeHome(true, false));
    EXPECT_TRUE(esdeHome(false, true));    // the old rule (mEsdeTheme alone) said "not ES-DE" here
    EXPECT_FALSE(esdeHome(false, false));
}

TEST(ReturnPlace, ThePropertyIsOnlyForAHomeWithNoPlaceOfItsOwn) {
    EXPECT_TRUE(usesProperty(true, false, false, false));    // XMB, Minima
    EXPECT_FALSE(usesProperty(false, false, false, false));  // this process stays
    EXPECT_FALSE(usesProperty(true, true, false, false));    // ES-DE
    EXPECT_FALSE(usesProperty(true, false, true, false));    // ES-DE lent to Minima: the same home
    EXPECT_FALSE(usesProperty(true, false, false, true));    // DSi
}

// The place a search hit gets is the hit's own game in every entry state: the lists the search was opened
// from play no part in it.
TEST(ReturnPlace, TheHitsOwnGameWhateverTheListItWasOpenedFromHeld) {
    // The list the search was opened from held game 0 of nes; the hit is game 2 of psx.
    const Place p = resolve(lists(), "psx", "/sdcard/roms/psx/Mario.cue", sameSpelling);
    EXPECT_EQ(p.kind, Kind::Exact);
    EXPECT_EQ(p.sys, 1);
    EXPECT_EQ(p.game, 2);
}
