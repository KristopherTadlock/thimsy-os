// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// Which game of a scrape service's answer is the one asked for, which of its pictures are tried in what
// order, and which system a folder is (NanoScrapeMatch.h).

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoScrapeMatch.h"

using namespace nanoscrapematch;

namespace {

Rank rank(const char* want, const char* have, bool allWords = false) {
    return rankName(makeName(want), makeName(have), allWords);
}

int closest(const char* want, const std::vector<std::string>& titles, bool allWords = false) {
    std::vector<Listed> games;
    for (const std::string& t : titles) {
        Listed g;
        g.names.push_back(t);
        games.push_back(g);
    }
    return closestGame(want, games, allWords);
}

Medium medium(const char* type, const char* region, const char* url) {
    Medium m;
    m.type = type; m.region = region; m.url = url;
    return m;
}

}  // namespace

TEST(ScrapeMatch, TheSameNameWinsOverAnEarlierOneThatHoldsIt) {
    EXPECT_EQ(1, closest("Doom", {"Doom II", "Doom"}));
    EXPECT_EQ(2, closest("Sonic the Hedgehog", {"Sonic the Hedgehog 2", "Sonic the Hedgehog Spinball", "Sonic The Hedgehog"}));
    EXPECT_EQ(1, closest("Mega Man X", {"Mega Man 10", "Mega Man X"}));
    EXPECT_EQ(0, closest("Doom", {"Doom", "Doom"}));   // as listed
}

TEST(ScrapeMatch, AnotherNumberIsAnotherGame) {
    EXPECT_EQ(-1, closest("Doom", {"Doom II"}));
    EXPECT_EQ(-1, closest("Sonic the Hedgehog", {"Sonic the Hedgehog 2"}, true));
    EXPECT_EQ(kNone, rank("Mega Man X", "Mega Man"));
    EXPECT_EQ(kNone, rank("Mega Man X4", "Mega Man X"));
    EXPECT_EQ(kNone, rank("Final Fantasy X-2", "Final Fantasy X"));
    EXPECT_EQ(kNone, rank("V-Rally", "V-Rally 3"));
    EXPECT_EQ(kNone, rank("Sonic 3", "Sonic 3D Blast"));
}

TEST(ScrapeMatch, APartOfAWordIsNoMatch) {
    EXPECT_EQ(kNone, rank("Doom", "Doomsday"));
    EXPECT_EQ(kNone, rank("Ninja", "Ninjabread Man"));
}

TEST(ScrapeMatch, ASubtitleOrASeriesNameIsStillTheGame) {
    EXPECT_EQ(kStart, rank("Street Fighter II", "Street Fighter II: The World Warrior"));
    EXPECT_EQ(kStart, rank("Street Fighter III", "Street Fighter III: 3rd Strike"));
    EXPECT_EQ(kStart, rank("Resident Evil 3", "Resident Evil 3: Nemesis"));
    EXPECT_EQ(kStart, rank("Metal Slug", "Metal Slug: Super Vehicle-001"));
    EXPECT_EQ(kStart, rank("Pokemon - Crystal Version", "Pok\xC3\xA9mon Crystal"));
    EXPECT_EQ(kInside, rank("Zelda - Ocarina of Time", "The Legend of Zelda: Ocarina of Time"));
    // A number that is part of the name, no sequel's.
    EXPECT_EQ(kStart, rank("GoldenEye", "GoldenEye 007"));
    EXPECT_EQ(kStart, rank("Mario Kart", "Mario Kart 64"));
    EXPECT_EQ(kStart, rank("X-Men - Children of the Atom", "X-Men"));
}

TEST(ScrapeMatch, TheClosestOfSeveralThatHoldTheName) {
    EXPECT_EQ(2, closest("Raiden", {"Team Raiden", "Raiden Fighters Jet", "Raiden Fighters"}));
}

TEST(ScrapeMatch, TagsArticlesAndSignsDoNotCount) {
    EXPECT_EQ(kSame, rank("Legend of Zelda, The - Ocarina of Time (USA) (Rev 2)", "The Legend of Zelda: Ocarina of Time"));
    EXPECT_EQ(kSame, rank("Sonic & Knuckles", "Sonic and Knuckles"));
    EXPECT_EQ(kSame, rank("SuperMarioWorld", "Super Mario World"));
    EXPECT_EQ(kSame, rank("Castlevania III - Dracula's Curse", "Castlevania III: Dracula\xE2\x80\x99s Curse"));
    EXPECT_EQ(kSame, rank("The", "The"));   // a name of articles alone keeps them
}

TEST(ScrapeMatch, RomanNumbersAreNumbers) {
    EXPECT_EQ(kSameNumbers, rank("Final Fantasy VII", "Final Fantasy 7"));
    EXPECT_EQ(kSame, rank("Tekken3", "Tekken 3"));
    EXPECT_EQ(kStart, rank("Golden Axe I", "Golden Axe"));         // the first of a series often has none
    EXPECT_EQ(kStart, rank("Final Fantasy VII Disc 2", "Final Fantasy VII"));
}

TEST(ScrapeMatch, TheWordsInAnotherOrder) {
    EXPECT_EQ(kSameWords, rank("Ultimate Mortal Kombat 3", "Mortal Kombat 3 Ultimate"));
    // Every word asked for, with others between: only where the service matched the name itself.
    EXPECT_EQ(kNone, rank("Tony Hawk Skater 3", "Tony Hawk Pro Skater 3"));
    EXPECT_EQ(kAllWords, rank("Tony Hawk Skater 3", "Tony Hawk Pro Skater 3", true));
    EXPECT_EQ(-1, closest("Doom", {"Quake"}, true));               // the only result is no match for being that
}

TEST(ScrapeMatch, JapaneseNamesCompare) {
    const std::string dq = "\xE3\x83\x89\xE3\x83\xA9\xE3\x82\xAF\xE3\x82\xA8";   // four katakana
    EXPECT_EQ(1, closest(dq.c_str(), {dq + "\xE2\x85\xA2", dq}));                 // with a Roman three, and without
    EXPECT_EQ(kSame, rank((dq + "\xE2\x85\xA2").c_str(), (dq + "3").c_str()));
    EXPECT_EQ(kSame, rank("\xEF\xBC\xA6\xEF\xBC\x8D\xEF\xBC\xBA\xEF\xBC\xA5\xEF\xBC\xB2\xEF\xBC\xAF", "F-Zero"));   // full-width
    EXPECT_EQ(kNone, rank("", ""));
    EXPECT_EQ(kNone, rank("\xFF\xE3\x83", "\xFF\xE3\x83"));                       // broken bytes are no name
}

TEST(ScrapeMatch, AnyNameOfAGameCounts) {
    std::vector<Listed> games(2);
    games[0].names = {"Resident Evil 2"};
    games[1].names = {"Resident Evil", "Biohazard"};
    EXPECT_EQ(1, closestGame("Biohazard", games, true));
    EXPECT_EQ(-1, closestGame("Biohazard", std::vector<Listed>(2), true));       // games without a name
}

TEST(ScrapeMatch, TheSystemAskedForComesFirst) {
    std::vector<Listed> games(2);
    games[0].names = {"Aladdin"};
    games[0].system = false;
    games[1].names = {"Disney's Aladdin"};
    EXPECT_EQ(1, closestGame("Aladdin", games, true));
    games[1].names = {"The Lion King"};
    EXPECT_EQ(0, closestGame("Aladdin", games, true));
}

TEST(ScrapeMatch, WhatAServiceIsAskedFor) {
    EXPECT_EQ("Super Mario World", cleanName("Super_Mario.World (USA) [!]"));
    EXPECT_EQ("Dr Mario", cleanName("Dr. Mario"));
    EXPECT_EQ("a e", cleanName("a (b (c) d) e"));
    EXPECT_EQ("Doom unfinished", cleanName("Doom (unfinished"));   // the rest of the name is not lost
    EXPECT_EQ("Zelda", cleanName("(Zelda)"));
    EXPECT_EQ("", cleanName(""));
}

TEST(ScrapeMatch, PicturesAreTriedByRegionThenTypeThenAnyRegion) {
    const std::vector<Medium> all = {
        medium("box-3D", "us", "3d-us"), medium("box-2D", "jp", "2d-jp"), medium("box-2D", "us", "2d-us"),
        medium("box-2D", "us", ""), medium("ss", "us", "shot"), medium("box-2D", "wor", "2d-us"),
        medium("box-2D", "kr", "2d-kr"),
    };
    // The 2D box of the region, its 3D box, then the other regions' 2D boxes; one address once.
    EXPECT_EQ((std::vector<size_t>{2, 0, 1, 6}), mediaOrder(all, {"box-2D", "box-3D"}, {"us", "wor"}));
    EXPECT_EQ((std::vector<size_t>{2, 0}), mediaOrder(all, {"box-2D", "box-3D"}, {"us", "wor"}, 2));
    EXPECT_TRUE(mediaOrder(all, {"fanart"}, {"us"}).empty());
}

TEST(ScrapeMatch, TheMostWantedRegionsDateIsTaken) {
    const std::vector<std::pair<std::string, std::string>> dates = {{"kr", ""}, {"jp", "1990"}, {"us", "1991"}};
    EXPECT_EQ("1991", textByRegion(dates, {"us", "jp"}));
    EXPECT_EQ("1990", textByRegion(dates, {"jp", "us"}));
    EXPECT_EQ("1990", textByRegion(dates, {"eu"}));
    EXPECT_EQ("", textByRegion({}, {"us"}));
}

TEST(ScrapeMatch, BothPlatformIdsAreOneSystems) {
    static const PlatformRow kRows[] = {{"pico8", 234, -1}, {"pc", 135, 1}, {"genesis", 1, 18}};
    const PlatformRow* r = platformRow(kRows, {"pico8", "pico8", "PC"});
    ASSERT_NE(nullptr, r);
    EXPECT_EQ(234, r->ss);
    EXPECT_EQ(-1, r->tgdb);   // not the PC's
    r = platformRow(kRows, {"my games", "", "Gene-sis"});   // the first name the table has
    ASSERT_NE(nullptr, r);
    EXPECT_EQ(18, r->tgdb);
    EXPECT_EQ(nullptr, platformRow(kRows, {"", "x"}));
}

// A second system of a platform is scraped as that platform: "msx_2" is an MSX, not the MSX2.
TEST(ScrapeMatch, ASecondSystemIsItsPlatform) {
    static const PlatformRow kRows[] = {{"psx", 57, 10}, {"msx", 113, 4929}, {"msx2", 116, 4929}, {"ps2", 58, 11}};
    const PlatformRow* r = systemRow(kRows, "psx_2", "Sony PlayS", "Sony PlayStation");
    ASSERT_NE(nullptr, r);
    EXPECT_EQ(57, r->ss);
    r = systemRow(kRows, "msx_2", "MSX", "MSX");
    ASSERT_NE(nullptr, r);
    EXPECT_EQ(113, r->ss);
    r = systemRow(kRows, "msx2", "MSX2", "MSX2");
    ASSERT_NE(nullptr, r);
    EXPECT_EQ(116, r->ss);
    r = systemRow(kRows, "PS_2", "", "");   // a folder's own name
    ASSERT_NE(nullptr, r);
    EXPECT_EQ(58, r->ss);
    EXPECT_EQ(nullptr, systemRow(kRows, "new_system_2", "New System", "New System 2"));
}

TEST(ScrapeMatch, ATypedPlatformIdIsAWholeNumber) {
    EXPECT_EQ(75, typedPlatformId(" 75 "));
    for (const char* bad : {"", " ", "12abc", "-3", "0", "99999999999", "1 2"}) EXPECT_EQ(-1, typedPlatformId(bad)) << bad;
}
