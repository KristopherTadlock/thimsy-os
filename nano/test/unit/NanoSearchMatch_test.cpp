// How the search finds and ranks names, and where its highlight goes when the list is made again
// (NanoSearchMatch.h).
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoSearchMatch.h"

using namespace nanosearchmatch;

namespace {
Rank rank(const std::string& typed, const std::string& name) { return Query(typed).rank(name); }

std::string folded(const std::string& name) {
    std::string out;
    fold(name, &out);
    return out;
}

// Hits on NAMES in the order given, with their ranks.
std::vector<Hit> hits(const std::vector<std::string>& names, const std::vector<Rank>& ranks) {
    std::vector<Hit> out;
    for (size_t i = 0; i < names.size(); i++) out.push_back({ranks[i], &names[i], 0, (int)i});
    return out;
}
std::vector<int> places(const std::vector<Hit>& hits) {
    std::vector<int> out;
    for (const Hit& h : hits) out.push_back(h.at);
    return out;
}

struct Row { int section, kind; std::string sysId, payload; };
}  // namespace

TEST(SearchMatch, WhateverTheCase) {
    EXPECT_EQ(rank("ZELDA", "The Legend of Zelda"), kPhrase);
    EXPECT_EQ(rank("zelda", "ZELDA II"), kStart);
    EXPECT_EQ(rank("zelda", "Metroid"), kNone);
}

TEST(SearchMatch, WordsInAnyOrder) {
    EXPECT_EQ(rank("kart mario", "Mario Kart 64"), kWords);
    EXPECT_EQ(rank("mario kart", "Mario Kart 64"), kStart);
    EXPECT_EQ(rank("mario tennis", "Mario Kart 64"), kNone);   // every word, not one of them
}

TEST(SearchMatch, SpacesAroundAndBetweenTheWordsDoNotCount) {
    EXPECT_EQ(rank("  mario \t kart ", "Mario Kart 64"), kStart);
}

TEST(SearchMatch, NothingTypedIsNoSearch) {
    EXPECT_TRUE(Query("").empty());
    EXPECT_TRUE(Query(" \t ").empty());
    EXPECT_EQ(rank(" ", "Mario"), kNone);
}

TEST(SearchMatch, AccentsDoNotCountOnEitherSide) {
    EXPECT_EQ(rank("pokemon", "Pok\xC3\xA9mon Red"), kStart);
    EXPECT_EQ(rank("pok\xC3\xA9mon", "Pokemon Red"), kStart);
    EXPECT_EQ(rank("pokemon", "Poke\xCC\x81mon Red"), kStart);   // the accent as a character of its own
    EXPECT_EQ(rank("lodz", "\xC5\x81\xC3\xB3""d\xC5\xBA"), kStart);
    EXPECT_EQ(rank("strasse", "Stra\xC3\x9F""e"), kStart);
}

TEST(SearchMatch, GreekAndCyrillicWhateverTheCase) {
    EXPECT_EQ(folded("\xCE\x91\xCE\xB8\xCE\xAE\xCE\xBD\xCE\xB1"), "\xCE\xB1\xCE\xB8\xCE\xB7\xCE\xBD\xCE\xB1");
    EXPECT_EQ(folded("\xD0\xA2\xD0\x95\xD0\xA2\xD0\xA0\xD0\x98\xD0\xA1"),
              "\xD1\x82\xD0\xB5\xD1\x82\xD1\x80\xD0\xB8\xD1\x81");
}

TEST(SearchMatch, OtherScriptsAndBrokenTextStayAsTheyAre) {
    EXPECT_EQ(folded("\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80"), "\xE3\x82\xBC\xE3\x83\xAB\xE3\x83\x80");
    EXPECT_EQ(folded("a\xC3"), "a\xC3");   // cut in the middle of a character
    EXPECT_EQ(folded("\xFF\x80Z"), "\xFF\x80z");
}

TEST(SearchMatch, TheTablesEnds) {
    EXPECT_EQ(folded("\xC3\x80\xC3\x9F\xC3\xBF"), "assy");                  // U+00C0, U+00DF, U+00FF
    EXPECT_EQ(folded("\xC4\x80\xC4\xB1\xC5\x8B\xC5\xB8\xC5\xBF"), "ainys");  // U+0100, U+0131, U+014B, U+0178, U+017F
    EXPECT_EQ(folded("\xC3\x97\xC3\x9E\xC3\x86\xC5\x93"), "\xC3\x97\xC3\xBE" "aeoe");   // the times sign, thorn, AE, oe
}

TEST(SearchMatch, ATracksWordsMayBeInItsTitleArtistAndAlbum) {
    const std::string title = "One More Time", artist = "Daft Punk", album = "Discovery";
    EXPECT_EQ(Query("punk time").rankAny({&title, &artist, &album}), kWords);
    EXPECT_EQ(Query("daft").rankAny({&title, &artist, &album}), kStart);
    EXPECT_EQ(Query("more time").rankAny({&title, &artist, &album}), kPhrase);
    EXPECT_EQ(Query("punk rock").rankAny({&title, &artist, &album}), kNone);
}

TEST(SearchMatch, OneQueryIsAskedAboutManyNames) {
    Query q("kart mario");
    EXPECT_EQ(q.rank("Mario Party"), kNone);
    EXPECT_EQ(q.rank("Go Kart"), kNone);   // the word the name before held does not count here
    EXPECT_EQ(q.rank("Mario Kart"), kWords);
}

TEST(SearchMatch, TheBestAreKeptWhereverTheyWereFound) {
    const std::vector<std::string> names = {"A Mario", "B Mario", "Super Mario", "Mario Z", "Mario A"};
    std::vector<Hit> h = hits(names, {kPhrase, kPhrase, kPhrase, kStart, kStart});
    EXPECT_TRUE(keepBest(&h, 3));
    EXPECT_EQ(places(h), (std::vector<int>{0, 3, 4}));   // both that start with it, then the first by name
}

TEST(SearchMatch, EqualNamesKeepTheOneFoundFirst) {
    const std::vector<std::string> names = {"Tetris", "TETRIS", "Tetris"};
    std::vector<Hit> h = hits(names, {kStart, kStart, kStart});
    EXPECT_TRUE(keepBest(&h, 2));
    EXPECT_EQ(places(h), (std::vector<int>{0, 1}));
}

TEST(SearchMatch, AllAreKeptWhenTheyFit) {
    const std::vector<std::string> names = {"B", "A"};
    std::vector<Hit> h = hits(names, {kWords, kStart});
    EXPECT_FALSE(keepBest(&h, 2));
    EXPECT_EQ(places(h), (std::vector<int>{0, 1}));
}

TEST(SearchMatch, TheHighlightStaysOnItsGameWhenAnotherComesBeforeIt) {
    const std::vector<Row> now = {{0, 3, "snes", "/a"}, {0, 3, "snes", "/b"}, {0, 3, "snes", "/c"}};
    EXPECT_EQ(samePlace(now, Row{0, 3, "snes", "/b"}, 0), 1);
}

TEST(SearchMatch, TheSameGameInAnotherSectionOrSystemIsAnotherRow) {
    const std::vector<Row> now = {{5, 4, "", "/a"}, {6, 3, "nes", "/a"}, {6, 3, "snes", "/a"}};
    EXPECT_EQ(samePlace(now, Row{6, 3, "snes", "/a"}, 0), 2);
}

TEST(SearchMatch, TheHighlightGoesToTheNearestRowWhenItsGameIsGone) {
    const std::vector<Row> now = {{0, 3, "snes", "/a"}, {0, 3, "snes", "/c"}};
    EXPECT_EQ(samePlace(now, Row{0, 3, "snes", "/b"}, 1), 1);
    EXPECT_EQ(samePlace(now, Row{0, 3, "snes", "/z"}, 5), 1);
    EXPECT_EQ(samePlace(std::vector<Row>(), Row{0, 3, "snes", "/z"}, 5), 0);
}

TEST(SearchMatch, ANameAndItsTextThatFitAreDrawnAsTheyAre) {
    const Fit f = fitRow(200.0f, 10.0f, 50.0f, 140.0f);
    EXPECT_FLOAT_EQ(f.name, 1.0f);
    EXPECT_FLOAT_EQ(f.sub, 1.0f);
}

TEST(SearchMatch, ALongNameGetsTheRoomItsTextLeaves) {
    const Fit f = fitRow(200.0f, 10.0f, 300.0f, 40.0f);
    EXPECT_FLOAT_EQ(f.sub, 1.0f);
    EXPECT_FLOAT_EQ(f.name, 0.5f);   // 150 for a name of 300
}

TEST(SearchMatch, ALongTextNeverTakesTheNamesRoom) {
    const Fit f = fitRow(200.0f, 10.0f, 90.0f, 400.0f);
    EXPECT_FLOAT_EQ(f.sub, 0.25f);   // 100 for a text of 400
    EXPECT_FLOAT_EQ(f.name, 1.0f);
    const Fit g = fitRow(200.0f, 10.0f, 20.0f, 340.0f);
    EXPECT_FLOAT_EQ(g.sub, 0.5f);    // a short name leaves it 170
    EXPECT_FLOAT_EQ(g.name, 1.0f);
}

TEST(SearchMatch, NothingIsDrawnAtNoSizeOrLess) {
    const Fit f = fitRow(-5.0f, 10.0f, 90.0f, 400.0f);
    EXPECT_FLOAT_EQ(f.name, 0.2f);
    EXPECT_FLOAT_EQ(f.sub, 0.2f);
}
