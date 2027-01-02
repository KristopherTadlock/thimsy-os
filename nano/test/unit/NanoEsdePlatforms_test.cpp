#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoEsdePlatforms.h"

using namespace nanoesdeplatforms;

namespace {
struct Sys { std::string id; std::vector<std::string> roms; };
struct Played { std::string romPath, romDir; };

// The same file spelled with the /sdcard or the /data/media/0 prefix.
bool sameSpelling(const std::string& a, const std::string& b) {
    auto cut = [](const std::string& p) {
        for (const char* pre : {"/data/media/0/", "/sdcard/"})
            if (p.rfind(pre, 0) == 0) return p.substr(std::string(pre).size());
        return p;
    };
    return cut(a) == cut(b);
}

using Strings = std::vector<std::string>;

struct Home {
    std::vector<Sys> library = {{"nes", {"/sdcard/roms/nes/Mario.nes", "/sdcard/roms/nes/Zelda.nes"}},
                                {"snes", {"/sdcard/roms/snes/Metroid.sfc"}}};
    std::vector<Played> played;
    RecentGames recent;
    Strings roms;

    bool stale() const { return recent.stale(library, played, roms); }
    void update() {
        recent.update(library, played, [this](const Played& p) {
            for (size_t s = 0; s < library.size(); s++) if (library[s].id == p.romDir) return (int)s;
            return -1;
        }, sameSpelling, &roms);
    }
    // The library's game of ROW, "" when it has none.
    std::string game(int row) const {
        int s = -1, g = -1;
        return recent.at(library, roms, row, &s, &g) ? library[s].id + ":" + library[s].roms[g] : std::string();
    }
};
}  // namespace

// ---- the platforms list

TEST(EsdePlatforms, ApplicationsThenRecentlyPlayedAfterTheSystems) {
    std::vector<int> list = {3, 0, 7};
    append(&list, true, true);
    EXPECT_EQ(list, (std::vector<int>{3, 0, 7, kApps, kRecent}));
}

TEST(EsdePlatforms, EachIsLeftOutAlone) {
    std::vector<int> list = {0};
    append(&list, false, true);
    EXPECT_EQ(list, (std::vector<int>{0, kRecent}));
    list = {0};
    append(&list, true, false);
    EXPECT_EQ(list, (std::vector<int>{0, kApps}));
}

TEST(EsdePlatforms, NeverWithoutASystemOfTheLibrary) {
    std::vector<int> list;
    append(&list, true, true);
    EXPECT_TRUE(list.empty());
}

TEST(EsdePlatforms, TheirIdsAreNoPlaceInALibrary) {
    EXPECT_TRUE(isExtra(kApps));
    EXPECT_TRUE(isExtra(kRecent));
    EXPECT_FALSE(isExtra(-1));
    EXPECT_FALSE(isExtra(0));
    EXPECT_GT(kApps, 100000);
}

// ---- from one game list to the next

TEST(EsdePlatforms, AnOpenGameListPassesOverApplicationsBothWays) {
    const std::vector<int> list = {4, 5, kApps, kRecent};
    EXPECT_EQ(step(list, 1, +1, false), 3);
    EXPECT_EQ(step(list, 3, -1, false), 1);
    EXPECT_EQ(step(list, 3, +1, false), 0);
    EXPECT_EQ(step(list, 0, -1, false), 3);
}

TEST(EsdePlatforms, ApplicationsLastIsPassedOverAroundTheEnd) {
    const std::vector<int> list = {4, 5, kApps};
    EXPECT_EQ(step(list, 1, +1, false), 0);
    EXPECT_EQ(step(list, 0, -1, false), 1);
}

TEST(EsdePlatforms, BesideAMonitorThePanelStopsOnApplications) {
    const std::vector<int> list = {4, 5, kApps, kRecent};
    EXPECT_EQ(step(list, 1, +1, true), 2);
    EXPECT_EQ(step(list, 2, +1, true), 3);
    EXPECT_EQ(step(list, 3, -1, true), 2);
}

TEST(EsdePlatforms, OneSystemAndApplicationsStaysOnTheSystem) {
    EXPECT_EQ(step({4, kApps}, 0, +1, false), 0);
    EXPECT_EQ(step({4, kApps}, 0, -1, false), 0);
    EXPECT_EQ(step({4}, 0, +1, true), 0);
}

// ---- the games of Recently Played

TEST(EsdePlatforms, RecentGamesNewestFirstEachInItsOwnSystem) {
    Home h;
    h.played = {{"/sdcard/roms/snes/Metroid.sfc", "snes"}, {"/sdcard/roms/nes/Zelda.nes", "nes"}};
    h.update();
    EXPECT_EQ(h.roms, (Strings{"/sdcard/roms/snes/Metroid.sfc", "/sdcard/roms/nes/Zelda.nes"}));
    EXPECT_EQ(h.game(0), "snes:/sdcard/roms/snes/Metroid.sfc");
    EXPECT_EQ(h.game(1), "nes:/sdcard/roms/nes/Zelda.nes");
}

TEST(EsdePlatforms, AGameTheLibraryDoesNotHaveIsLeftOut) {
    Home h;
    h.played = {{"/sdcard/roms/nes/Gone.nes", "nes"}, {"/sdcard/roms/nes/Zelda.nes", "nes"}};
    h.update();
    EXPECT_EQ(h.roms, (Strings{"/sdcard/roms/nes/Zelda.nes"}));
}

TEST(EsdePlatforms, AFileInTwoSystemsIsTheOneItWasPlayedIn) {
    Home h;
    h.library = {{"gb", {"/roms/x/Game.zip"}}, {"gbc", {"/roms/x/Game.zip"}}};
    h.played = {{"/roms/x/Game.zip", "gbc"}};
    h.update();
    EXPECT_EQ(h.game(0), "gbc:/roms/x/Game.zip");
}

TEST(EsdePlatforms, AnEntryWithoutAKnownSystemIsFoundByItsPath) {
    Home h;
    h.played = {{"/sdcard/roms/snes/Metroid.sfc", ""}};
    h.update();
    EXPECT_EQ(h.game(0), "snes:/sdcard/roms/snes/Metroid.sfc");
}

TEST(EsdePlatforms, AnotherSpellingGivesTheLibrarysOwn) {
    Home h;
    h.played = {{"/data/media/0/roms/nes/Zelda.nes", "nes"}, {"/data/media/0/roms/snes/Metroid.sfc", ""}};
    h.update();
    EXPECT_EQ(h.roms, (Strings{"/sdcard/roms/nes/Zelda.nes", "/sdcard/roms/snes/Metroid.sfc"}));
}

TEST(EsdePlatforms, OneGameIsOneRow) {
    Home h;
    h.played = {{"/sdcard/roms/nes/Zelda.nes", "nes"}, {"/data/media/0/roms/nes/Zelda.nes", "nes"}};
    h.update();
    EXPECT_EQ(h.roms.size(), 1u);
}

TEST(EsdePlatforms, ARowIsNeverAnotherGame) {
    Home h;
    h.played = {{"/sdcard/roms/nes/Mario.nes", "nes"}};
    h.update();
    EXPECT_EQ(h.game(-1), "");
    EXPECT_EQ(h.game(1), "");
    std::swap(h.library[0].roms[0], h.library[0].roms[1]);   // sorted again
    EXPECT_EQ(h.game(0), "");
    h.library.clear();
    EXPECT_EQ(h.game(0), "");
}

// ---- when it is read again

TEST(EsdePlatforms, NothingChangedNothingRead) {
    Home h;
    h.played = {{"/sdcard/roms/nes/Gone.nes", "nes"}, {"/sdcard/roms/nes/Zelda.nes", "nes"}};
    EXPECT_TRUE(h.stale());
    h.update();
    EXPECT_FALSE(h.stale());
}

TEST(EsdePlatforms, AGamePlayedIsRead) {
    Home h;
    h.played = {{"/sdcard/roms/nes/Zelda.nes", "nes"}};
    h.update();
    h.played.insert(h.played.begin(), {"/sdcard/roms/nes/Mario.nes", "nes"});
    EXPECT_TRUE(h.stale());
    h.update();
    std::swap(h.played[0], h.played[1]);   // the same games, the other one last
    EXPECT_TRUE(h.stale());
}

TEST(EsdePlatforms, AGameThatComesBackIsRead) {
    Home h;
    h.library[1].roms.clear();   // its card is out
    h.played = {{"/sdcard/roms/snes/Metroid.sfc", "snes"}};
    h.update();
    EXPECT_TRUE(h.roms.empty());
    h.library[1].roms = {"/sdcard/roms/snes/Metroid.sfc"};
    EXPECT_TRUE(h.stale());
    h.update();
    EXPECT_EQ(h.roms.size(), 1u);
}

TEST(EsdePlatforms, AListSortedAgainOrAMovedSystemIsRead) {
    Home h;
    h.played = {{"/sdcard/roms/nes/Mario.nes", "nes"}};
    h.update();
    std::swap(h.library[0].roms[0], h.library[0].roms[1]);
    EXPECT_TRUE(h.stale());
    h.update();
    EXPECT_EQ(h.game(0), "nes:/sdcard/roms/nes/Mario.nes");
    std::swap(h.library[0], h.library[1]);
    EXPECT_TRUE(h.stale());
}

TEST(EsdePlatforms, ByReleaseAppsThenRecentThenTheCollectionThenYears) {
    const std::vector<std::string> dirs = {"snes", "ports", "scummvm", "nes", "arcade", "genesis"};
    const std::vector<int> years = {1990, kNoYear, 1990, 1983, kNoYear, 1988};
    std::vector<int> list = {0, 1, 2, 3, 4, 5, kApps, kRecent};
    orderByRelease(&list, [&](int id) { return dirs[id] == "ports"; }, [&](int id) { return years[id]; },
                   [&](int id) { return dirs[id]; });
    EXPECT_EQ(list, (std::vector<int>{kApps, kRecent, 1, 3, 5, 2, 0, 4}));
}

TEST(EsdePlatforms, ByReleaseWithoutTheExtrasOrTheCollection) {
    std::vector<int> list = {0, 1};
    orderByRelease(&list, [](int) { return false; }, [](int id) { return id == 0 ? 1994 : 1985; },
                   [](int) { return std::string("x"); });
    EXPECT_EQ(list, (std::vector<int>{1, 0}));
}

TEST(EsdePlatforms, TheHomeStartsOnRecentlyPlayedWhenItHasGames) {
    EXPECT_EQ(startPlace({kApps, kRecent, 0, 1}), 1);
    EXPECT_EQ(startPlace({kApps, 0, 1}), -1);
    EXPECT_EQ(startPlace({}), -1);
}

TEST(EsdePlatforms, PlatformSortFollowsTheRowElseTheTheme) {
    EXPECT_TRUE(byReleaseYear("", true));
    EXPECT_FALSE(byReleaseYear("", false));
    EXPECT_TRUE(byReleaseYear("release", false));
    EXPECT_FALSE(byReleaseYear("name", true));
}

TEST(EsdePlatforms, TheTilesPlatformsViewTakesTheBackgroundColour) {
    EXPECT_TRUE(backgroundElement(kTilesSet, false, "background"));
    // The top banner stays transparent (owner, 2027-01-01): only the page takes the colour.
    EXPECT_FALSE(backgroundElement(kTilesSet, false, "system-name-background"));
    EXPECT_FALSE(backgroundElement(kTilesSet, true, "background"));
    EXPECT_FALSE(backgroundElement(kTilesSet, false, "system-metadata-background"));
    // The game list's background takes the same Background Colour as the tile view.
    EXPECT_TRUE(gamelistBackgroundElement(kTilesSet, true, "gamelist-background"));
    EXPECT_FALSE(gamelistBackgroundElement(kTilesSet, false, "gamelist-background"));
    EXPECT_FALSE(gamelistBackgroundElement("colorful-simplified-es-de", true, "gamelist-background"));
    EXPECT_FALSE(backgroundElement("colorful-simplified-es-de", false, "background"));
    EXPECT_TRUE(tilesPlatforms(kTilesSet, false));
    EXPECT_FALSE(tilesPlatforms(kTilesSet, true));
    EXPECT_FALSE(tilesPlatforms("colorful-simplified-es-de", false));
}

TEST(EsdePlatforms, SelectionTextIsDarkOnLightColoursAndWhiteOnDark) {
    // Thimsy Blue 1a1a2e and Thimsy Red ca1b22 take white text; white and yellow take dark.
    EXPECT_FALSE(darkTextOn(0x1a / 255.0f, 0x1a / 255.0f, 0x2e / 255.0f));
    EXPECT_FALSE(darkTextOn(0xca / 255.0f, 0x1b / 255.0f, 0x22 / 255.0f));
    EXPECT_FALSE(darkTextOn(0.0f, 0.0f, 0.0f));
    EXPECT_TRUE(darkTextOn(1.0f, 1.0f, 1.0f));
    EXPECT_TRUE(darkTextOn(1.0f, 1.0f, 0.0f));
}

TEST(EsdePlatforms, TheOldColorfulTilesNameStillMeansThimsy) {
    EXPECT_EQ(migratedSet("colorful-tiles-es-de"), "thimsy-es-de");
    EXPECT_EQ(migratedSet("thimsy-es-de"), "thimsy-es-de");
    EXPECT_EQ(migratedSet("colorful-simplified-es-de"), "colorful-simplified-es-de");
    EXPECT_EQ(std::string(kTilesSet), "thimsy-es-de");
}

// ---- one vertical step in a grid (owner, 2027-01-02)

TEST(EsdePlatforms, GridDownIntoAPartialLastRowLandsOnItsFirstEntry) {
    // 10 in 4 columns: rows 0-3, 4-7, 8-9. The last column of the second-to-last row has
    // no entry below it; down takes the first position of the last row, not the top.
    EXPECT_EQ(gridVerticalStep(7, 10, 4, +1, true), 8);
    EXPECT_EQ(gridVerticalStep(6, 10, 4, +1, true), 8);
    EXPECT_EQ(gridVerticalStep(5, 10, 4, +1, true), 9);   // its column exists below
    EXPECT_EQ(gridVerticalStep(4, 10, 4, +1, true), 8);
    EXPECT_EQ(gridVerticalStep(3, 10, 4, +1, true), 7);
    EXPECT_EQ(gridVerticalStep(0, 10, 4, +1, true), 4);
    // 7 in 3 columns: rows 0-2, 3-5, 6.
    EXPECT_EQ(gridVerticalStep(5, 7, 3, +1, true), 6);
    EXPECT_EQ(gridVerticalStep(4, 7, 3, +1, true), 6);
    EXPECT_EQ(gridVerticalStep(3, 7, 3, +1, true), 6);
    EXPECT_EQ(gridVerticalStep(2, 7, 3, +1, true), 5);
    // 5 in 2 columns: rows 0-1, 2-3, 4.
    EXPECT_EQ(gridVerticalStep(3, 5, 2, +1, true), 4);
    EXPECT_EQ(gridVerticalStep(2, 5, 2, +1, true), 4);
    EXPECT_EQ(gridVerticalStep(1, 5, 2, +1, true), 3);
}

TEST(EsdePlatforms, GridWrapAtTheEndsKeepsTheColumnWhereItExists) {
    // Down from the (partial) last row wraps to the top in the same column.
    EXPECT_EQ(gridVerticalStep(8, 10, 4, +1, true), 0);
    EXPECT_EQ(gridVerticalStep(9, 10, 4, +1, true), 1);
    EXPECT_EQ(gridVerticalStep(6, 7, 3, +1, true), 0);
    EXPECT_EQ(gridVerticalStep(4, 5, 2, +1, true), 0);
    // Up from the first row wraps to the last row: same column, else its first entry.
    EXPECT_EQ(gridVerticalStep(0, 10, 4, -1, true), 8);
    EXPECT_EQ(gridVerticalStep(1, 10, 4, -1, true), 9);
    EXPECT_EQ(gridVerticalStep(2, 10, 4, -1, true), 8);
    EXPECT_EQ(gridVerticalStep(3, 10, 4, -1, true), 8);
    EXPECT_EQ(gridVerticalStep(0, 7, 3, -1, true), 6);
    EXPECT_EQ(gridVerticalStep(2, 7, 3, -1, true), 6);
    EXPECT_EQ(gridVerticalStep(1, 5, 2, -1, true), 4);
    // Up from the last row is a plain row step.
    EXPECT_EQ(gridVerticalStep(9, 10, 4, -1, true), 5);
    EXPECT_EQ(gridVerticalStep(6, 7, 3, -1, true), 3);
    EXPECT_EQ(gridVerticalStep(4, 5, 2, -1, true), 2);
}

TEST(EsdePlatforms, GridWithoutWrapStopsAtTheEdgesButNotPastTheEnd) {
    // The gamelist grid: ES-DE's guard at the edges, the partial-row landing still applies
    // (a plain sel + cols from 7 of 10 in 4 columns stepped to 11, past the end).
    EXPECT_EQ(gridVerticalStep(7, 10, 4, +1, false), 8);
    EXPECT_EQ(gridVerticalStep(6, 10, 4, +1, false), 8);
    EXPECT_EQ(gridVerticalStep(8, 10, 4, +1, false), 8);
    EXPECT_EQ(gridVerticalStep(9, 10, 4, +1, false), 9);
    EXPECT_EQ(gridVerticalStep(0, 10, 4, -1, false), 0);
    EXPECT_EQ(gridVerticalStep(3, 10, 4, -1, false), 3);
    EXPECT_EQ(gridVerticalStep(5, 7, 3, +1, false), 6);
    EXPECT_EQ(gridVerticalStep(6, 7, 3, +1, false), 6);
    EXPECT_EQ(gridVerticalStep(2, 7, 3, -1, false), 2);
    EXPECT_EQ(gridVerticalStep(3, 5, 2, +1, false), 4);
    EXPECT_EQ(gridVerticalStep(4, 5, 2, +1, false), 4);
    EXPECT_EQ(gridVerticalStep(1, 5, 2, -1, false), 1);
}

TEST(EsdePlatforms, GridWithFullRowsStepsAndWrapsByColumn) {
    // 12 in 4, 6 in 3, 4 in 2: no partial row, every column exists in every row.
    EXPECT_EQ(gridVerticalStep(7, 12, 4, +1, true), 11);
    EXPECT_EQ(gridVerticalStep(11, 12, 4, +1, true), 3);
    EXPECT_EQ(gridVerticalStep(3, 12, 4, -1, true), 11);
    EXPECT_EQ(gridVerticalStep(0, 12, 4, -1, true), 8);
    EXPECT_EQ(gridVerticalStep(11, 12, 4, +1, false), 11);
    EXPECT_EQ(gridVerticalStep(3, 12, 4, -1, false), 3);
    EXPECT_EQ(gridVerticalStep(5, 6, 3, +1, true), 2);
    EXPECT_EQ(gridVerticalStep(2, 6, 3, -1, true), 5);
    EXPECT_EQ(gridVerticalStep(3, 4, 2, +1, true), 1);
    EXPECT_EQ(gridVerticalStep(1, 4, 2, -1, true), 3);
}

TEST(EsdePlatforms, GridDegenerateShapesStayInRange) {
    EXPECT_EQ(gridVerticalStep(2, 3, 4, +1, true), 2);    // one partial row: nowhere to go
    EXPECT_EQ(gridVerticalStep(1, 3, 4, -1, true), 1);
    EXPECT_EQ(gridVerticalStep(2, 3, 4, +1, false), 2);
    EXPECT_EQ(gridVerticalStep(0, 1, 4, +1, true), 0);
    EXPECT_EQ(gridVerticalStep(0, 0, 4, +1, true), 0);
    EXPECT_EQ(gridVerticalStep(5, 10, 4, 0, true), 5);    // no step asked for
    EXPECT_EQ(gridVerticalStep(1, 3, 0, +1, true), 2);    // no column count yet: one column
    EXPECT_EQ(gridVerticalStep(2, 3, 0, +1, true), 0);
}
