#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoSearchHome.h"

using namespace nanosearchhome;

namespace {
std::vector<Recent> recents(int n) {
    std::vector<Recent> v;
    for (int i = 0; i < n; i++) v.push_back({"r" + std::to_string(i), true});
    return v;
}
// Favorites named f00, f01, ...: alphabetical order equals index order, so a test that does not care
// about the sort sees them as given.
std::vector<Fav> favs(int n) {
    std::vector<Fav> v;
    for (int i = 0; i < n; i++) {
        Fav f;
        f.key = "f" + std::to_string(i);
        f.name = std::string("f") + (i < 10 ? "0" : "") + std::to_string(i);
        v.push_back(f);
    }
    return v;
}
Fav fav(const std::string& key, const std::string& name, bool resolved = true) {
    Fav f;
    f.key = key; f.name = name; f.resolved = resolved;
    return f;
}
size_t count(const std::vector<Row>& rows, Section s) {
    size_t c = 0;
    for (const Row& r : rows) if (r.section == s) c++;
    return c;
}
}  // namespace

TEST(SearchHome, NothingInNothingOut) {
    EXPECT_TRUE(build({}, {}).empty());
    EXPECT_TRUE(buildAllRecents({}).empty());
}

TEST(SearchHome, TheLimitIsFive) {
    EXPECT_EQ(kMaxRecent, 5u);
}

TEST(SearchHome, FewerThanFiveRecentsAllShownNewestFirstAndNoSeeMore) {
    const auto rows = build(recents(3), {});
    ASSERT_EQ(rows.size(), 3u);
    for (size_t i = 0; i < 3; i++) { EXPECT_EQ(rows[i].section, Section::Recent); EXPECT_EQ(rows[i].src, i); }
    EXPECT_EQ(count(rows, Section::SeeMore), 0u);
}

TEST(SearchHome, ExactlyFiveRecentsShowNoSeeMore) {
    const auto rows = build(recents(5), {});
    ASSERT_EQ(rows.size(), 5u);
    EXPECT_EQ(count(rows, Section::SeeMore), 0u);
}

TEST(SearchHome, OnlyTheFiveNewestRecentsAreShownThenSeeMoreAsTheSixthRow) {
    const auto rows = build(recents(25), {});
    ASSERT_EQ(rows.size(), 6u);
    for (size_t i = 0; i < 5; i++) { EXPECT_EQ(rows[i].section, Section::Recent); EXPECT_EQ(rows[i].src, i); }
    EXPECT_EQ(rows[5].section, Section::SeeMore);
}

TEST(SearchHome, SixPlayableRecentsShowSeeMore) {
    const auto rows = build(recents(6), {});
    ASSERT_EQ(rows.size(), 6u);
    EXPECT_EQ(rows[5].section, Section::SeeMore);
}

TEST(SearchHome, SeeMoreComesBeforeTheFavorites) {
    const auto rows = build(recents(8), favs(2));
    ASSERT_EQ(rows.size(), 8u);
    EXPECT_EQ(rows[5].section, Section::SeeMore);
    EXPECT_EQ(rows[6].section, Section::Favorite);
    EXPECT_EQ(rows[7].section, Section::Favorite);
}

TEST(SearchHome, AMissingGameIsSkippedBeforeCounting) {
    auto r = recents(14);
    r[0].exists = r[1].exists = r[3].exists = false;
    const auto rows = build(r, {});
    ASSERT_EQ(rows.size(), 6u);   // five shown although three of the newest are gone, and See more
    EXPECT_EQ(rows[0].src, 2u);
    for (size_t i = 0; i < 5; i++) EXPECT_TRUE(rows[i].src != 0 && rows[i].src != 1 && rows[i].src != 3);
    EXPECT_EQ(rows[4].src, 7u);
    EXPECT_EQ(rows[5].section, Section::SeeMore);
}

TEST(SearchHome, SeeMoreCountsOnlyPlayableGames) {
    // Eight entries, but only five are playable: nothing more to see, so no row.
    auto r = recents(8);
    r[1].exists = r[4].exists = r[6].exists = false;
    const auto rows = build(r, {});
    EXPECT_EQ(rows.size(), 5u);
    EXPECT_EQ(count(rows, Section::SeeMore), 0u);
}

TEST(SearchHome, ARepeatedRecentKeyShowsOnceTheNewestWins) {
    std::vector<Recent> r = {{"a", true}, {"b", true}, {"a", true}, {"c", true}};
    const auto rows = build(r, {});
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0].src, 0u);
    EXPECT_EQ(rows[1].src, 1u);
    EXPECT_EQ(rows[2].src, 3u);
}

TEST(SearchHome, TheRepeatedKeyDoesNotUseUpARecentSlot) {
    std::vector<Recent> r;
    for (int i = 0; i < 12; i++) r.push_back({i % 2 ? "x" : "y", true});   // only two games
    r.push_back({"z", true});
    const auto rows = build(r, {});
    EXPECT_EQ(rows.size(), 3u);
}

TEST(SearchHome, TheSeeMoreListHoldsEveryPlayableRecentNewestFirst) {
    auto r = recents(12);
    r[2].exists = false;
    r.push_back({"r0", true});   // a repeat of the newest: dropped
    const auto rows = buildAllRecents(r);
    ASSERT_EQ(rows.size(), 11u);
    size_t prev = 0; bool first = true;
    for (const Row& row : rows) {
        EXPECT_EQ(row.section, Section::Recent);
        EXPECT_NE(row.src, 2u);
        EXPECT_NE(row.src, 12u);
        if (!first) EXPECT_GT(row.src, prev);   // the order given (newest first) is kept
        prev = row.src; first = false;
    }
    EXPECT_EQ(rows.front().src, 0u);
    EXPECT_EQ(rows.back().src, 11u);
}

TEST(SearchHome, TheSeeMoreListHasNoSeeMoreRowAndNoFavorites) {
    const auto rows = buildAllRecents(recents(20));
    EXPECT_EQ(rows.size(), 20u);
    EXPECT_EQ(count(rows, Section::SeeMore), 0u);
    EXPECT_EQ(count(rows, Section::Favorite), 0u);
}

TEST(SearchHome, FavoritesComeAfterTheRecentsAlphabetically) {
    const auto rows = build(recents(2), favs(3));
    ASSERT_EQ(rows.size(), 5u);
    EXPECT_EQ(rows[1].section, Section::Recent);
    EXPECT_EQ(rows[2].section, Section::Favorite);
    EXPECT_EQ(rows[2].src, 0u);
    EXPECT_EQ(rows[4].src, 2u);
}

TEST(SearchHome, FavoritesAreSortedByNameNotByTheOrderGiven) {
    std::vector<Fav> f = {fav("k1", "Zelda"), fav("k2", "mario"), fav("k3", "Alpha"), fav("k4", "Beta")};
    const auto rows = build({}, f);
    ASSERT_EQ(rows.size(), 4u);
    EXPECT_EQ(rows[0].src, 2u);   // Alpha
    EXPECT_EQ(rows[1].src, 3u);   // Beta
    EXPECT_EQ(rows[2].src, 1u);   // mario (case does not matter)
    EXPECT_EQ(rows[3].src, 0u);   // Zelda
}

TEST(SearchHome, FavoritesWithTheSameNameKeepTheOrderGiven) {
    std::vector<Fav> f = {fav("k1", "Sonic"), fav("k2", "SONIC"), fav("k3", "sonic")};
    const auto rows = build({}, f);
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows[0].src, 0u);
    EXPECT_EQ(rows[1].src, 1u);
    EXPECT_EQ(rows[2].src, 2u);
}

TEST(SearchHome, TheSortDoesNotTouchTheRecents) {
    // Recents are by time: the order given, whatever the names are (the helper never sees them).
    const auto rows = build(recents(4), {fav("k", "b"), fav("j", "a")});
    ASSERT_EQ(rows.size(), 6u);
    for (size_t i = 0; i < 4; i++) EXPECT_EQ(rows[i].src, i);
    EXPECT_EQ(rows[4].src, 1u);
    EXPECT_EQ(rows[5].src, 0u);
}

TEST(SearchHome, CompareNamesIsCaseInsensitiveAndLocaleFree) {
    EXPECT_LT(compareNames("apple", "Banana"), 0);
    EXPECT_GT(compareNames("Banana", "apple"), 0);
    EXPECT_EQ(compareNames("Sonic", "sONIC"), 0);
    EXPECT_LT(compareNames("Sonic", "Sonic 2"), 0);   // a prefix sorts first
    EXPECT_LT(compareNames("10 Yard Fight", "Asteroids"), 0);   // digits before letters
    EXPECT_LT(compareNames("Zelda", "\xC3\x89""clair"), 0);   // bytes of non-ASCII letters sort after ASCII ones
    EXPECT_EQ(compareNames("", ""), 0);
    EXPECT_LT(compareNames("", "a"), 0);
}

TEST(SearchHome, FavoritesAreNotLimited) {
    const auto rows = build({}, favs(40));
    EXPECT_EQ(count(rows, Section::Favorite), 40u);
}

TEST(SearchHome, AGameInBothSectionsShowsInBoth) {
    std::vector<Recent> r = {{"same", true}, {"other", true}};
    std::vector<Fav> f = {fav("same", "Same")};
    const auto rows = build(r, f);
    EXPECT_EQ(count(rows, Section::Recent), 2u);
    EXPECT_EQ(count(rows, Section::Favorite), 1u);
}

TEST(SearchHome, ARepeatedFavoriteKeyShowsOnce) {
    std::vector<Fav> f = {fav("a", "A"), fav("b", "B"), fav("a", "A")};
    const auto rows = build({}, f);
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_EQ(rows[1].src, 1u);
}

TEST(SearchHome, AFavoriteWhoseSystemIsGoneIsLeftOut) {
    std::vector<Fav> f = {fav("a", "A", false), fav("b", "B")};
    const auto rows = build({}, f);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].src, 1u);
}

TEST(SearchHome, ARecentKeyAndAFavoriteKeyDoNotCountAsRepeats) {
    // The two sections have their own repeat check.
    std::vector<Recent> r = {{"a", true}};
    std::vector<Fav> f = {fav("a", "A")};
    EXPECT_EQ(build(r, f).size(), 2u);
}

TEST(SearchHome, TheRecentLimitCanBeChanged) {
    EXPECT_EQ(count(build(recents(30), {}, 7), Section::Recent), 7u);
    EXPECT_EQ(count(build(recents(30), {}, 0), Section::Recent), 0u);
    EXPECT_EQ(count(build(recents(30), {}, 0), Section::SeeMore), 0u);
}

// Item searchui52: the search view is drawn the same whichever list opened it (ES-DE home).
TEST(SearchHome, TheSearchViewDrawsTheSameFromThePlatformListAndFromAGameList) {
    for (bool kb : {false, true}) {
        EsdeRoute fromPlatforms;   // no menu level open
        fromPlatforms.searchActive = true; fromPlatforms.modalOpen = true; fromPlatforms.keyboardOpen = kb;
        EsdeRoute fromGameList = fromPlatforms;   // Game Options level open behind the search
        fromGameList.nativeMenuLevel = true;
        EXPECT_TRUE(esdeDrawsXmbChrome(fromPlatforms)) << "keyboard " << kb;
        EXPECT_EQ(esdeDrawsXmbChrome(fromPlatforms), esdeDrawsXmbChrome(fromGameList)) << "keyboard " << kb;
    }
}

TEST(SearchHome, WithoutTheSearchTheOldRuleIsKept) {
    EsdeRoute r;
    EXPECT_FALSE(esdeDrawsXmbChrome(r));                       // the plain ES-DE home
    r.nativeMenuLevel = true;
    EXPECT_TRUE(esdeDrawsXmbChrome(r));                        // a menu level
    r = EsdeRoute(); r.modalOpen = true;
    EXPECT_TRUE(esdeDrawsXmbChrome(r));                        // a modal
    r.keyboardOpen = true;
    EXPECT_FALSE(esdeDrawsXmbChrome(r));                       // a keyboard alone sits over the home
    r.wizardOnThisPanel = true;
    EXPECT_TRUE(esdeDrawsXmbChrome(r));                        // the wizard's keyboard shares its panel
    r = EsdeRoute(); r.modalOpen = true; r.discList = true;
    EXPECT_FALSE(esdeDrawsXmbChrome(r));                       // the disc picker's own ES-DE list
}

// CU-LOOK-8: a message at the bare ES-DE home came with the XMB's menu bar behind it.
TEST(SearchHome, AWindowOverTheEsdeHomeLeavesTheHomeDrawn) {
    EsdeRoute r;
    r.modalOpen = true; r.overHome = true;
    EXPECT_FALSE(esdeDrawsXmbChrome(r));                       // a dialog, the progress or the BIOS window
    r.modalOpen = false;
    EXPECT_FALSE(esdeDrawsXmbChrome(r));                       // its closing fade
    r.modalOpen = true; r.searchActive = true;
    EXPECT_TRUE(esdeDrawsXmbChrome(r));                        // the search view keeps its own page
    r = EsdeRoute(); r.nativeMenuLevel = true;
    EXPECT_TRUE(esdeDrawsXmbChrome(r));                        // a menu level is no window over the home
}
