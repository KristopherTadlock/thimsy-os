#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "NanoBackToGames.h"

using namespace nanobackgames;

namespace {
struct Cat { std::string name; };

State at(Top top, int game, int category) {
    State s;
    s.top = top;
    s.home = true;
    s.game = game;
    s.category = category;
    return s;
}
}  // namespace

TEST(NanoBackToGames, TheXmbMovesToGameAndStaysThere) {
    EXPECT_EQ(Act::ShowGame, atTop(at(Top::Bar, 5, 1)));
    EXPECT_EQ(Act::ShowGame, atTop(at(Top::Bar, 5, 7)));
    EXPECT_EQ(Act::AsBefore, atTop(at(Top::Bar, 5, 5)));
}

TEST(NanoBackToGames, DsiAndMinimaEnterGameFromEveryCategory) {
    EXPECT_EQ(Act::OpenGame, atTop(at(Top::Categories, 5, 1)));
    EXPECT_EQ(Act::OpenGame, atTop(at(Top::Categories, 5, 5)));   // on Game too: its list is what opens
}

TEST(NanoBackToGames, TheEsdeRootMenuLeadsToThePlatforms) {
    EXPECT_EQ(Act::Platforms, atTop(at(Top::EsdeCategories, 5, 0)));
    EXPECT_EQ(Act::Platforms, atTop(at(Top::EsdeCategories, 5, 5)));
}

TEST(NanoBackToGames, BelowTheTopLevelBackIsUntouched) {
    EXPECT_EQ(Act::AsBefore, atTop(at(Top::None, 5, 1)));
}

TEST(NanoBackToGames, OverAnAppBackStillReturnsToIt) {
    for (Top top : {Top::Bar, Top::Categories, Top::EsdeCategories}) {
        State s = at(top, 5, 1);
        s.home = false;
        EXPECT_EQ(Act::AsBefore, atTop(s));
    }
}

TEST(NanoBackToGames, AHiddenGameIsNotOpened) {
    EXPECT_EQ(Act::AsBefore, atTop(at(Top::Bar, -1, 1)));
    EXPECT_EQ(Act::AsBefore, atTop(at(Top::Categories, -1, 1)));
}

TEST(NanoBackToGames, ASummonedQuickMenuKeepsItsBack) {
    State s = at(Top::Bar, 5, 0);
    s.quickSummoned = true;
    EXPECT_EQ(Act::AsBefore, atTop(s));
    s.held = true;
    EXPECT_EQ(Act::AsBefore, atTop(s));
}

TEST(NanoBackToGames, BackHeldForTheWayHomeLeavesTheHomeWhereItIs) {
    for (Top top : {Top::Bar, Top::Categories, Top::EsdeCategories}) {
        State s = at(top, 5, 1);
        s.held = true;
        EXPECT_EQ(Act::Stay, atTop(s));
        s.home = false;   // over an app it is no hold of the home's
        EXPECT_EQ(Act::AsBefore, atTop(s));
    }
    State below = at(Top::None, 5, 1);
    below.held = true;
    EXPECT_EQ(Act::AsBefore, atTop(below));   // a level goes up, as before
}

TEST(NanoBackToGames, ThePromptNamesWhereBackLeads) {
    EXPECT_STREQ("Game", prompt(Act::OpenGame));
    EXPECT_STREQ("Game", prompt(Act::Platforms));
    EXPECT_STREQ("Back", prompt(Act::AsBefore));
}

TEST(NanoBackToGames, GameIsFoundByItsName) {
    EXPECT_EQ(2, gameCategory(std::vector<Cat>{{"Quick Menu"}, {"Settings"}, {"Game"}, {"Network"}}));
    EXPECT_EQ(-1, gameCategory(std::vector<Cat>{{"Quick Menu"}, {"Settings"}}));
    EXPECT_EQ(-1, gameCategory(std::vector<Cat>{}));
}
