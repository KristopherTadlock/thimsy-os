// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy/padd_protocol.h's two tables, kPaddSettings and kWatchedKeys: the header's base lists
// followed by the packages' padd_settings.d fragments (CU-REG-BUILD). Their order means nothing, so
// the lookups padd and Nano use must not depend on it; the header's static_asserts already hold the
// tables free of duplicates and every setting heard.
#include <cstring>
#include <set>
#include <string>

#include "gtest/gtest.h"
#include "thimsy/padd_protocol.h"

namespace tp = thimsy::padd;

TEST(ProtocolTables, EverySettingIsFoundWhateverItsPlace) {
    for (const char* k : tp::kPaddSettings) {
        EXPECT_TRUE(tp::isPaddSetting(k)) << k;
        EXPECT_TRUE(tp::isWatched(k)) << k;  // padd hears every setting change
    }
    // The base list's first and last, and the merge key in the middle.
    EXPECT_TRUE(tp::isPaddSetting(tp::kSwapKey));
    EXPECT_TRUE(tp::isPaddSetting(tp::kBindingsKey));
    EXPECT_TRUE(tp::isPaddSetting(tp::kMergeKey));
}

TEST(ProtocolTables, KeysOutsideTheTableAreNotSettings) {
    EXPECT_FALSE(tp::isPaddSetting(""));
    EXPECT_FALSE(tp::isPaddSetting("persist.gammaos.hotkeys.enabled"));  // Universal Hotkeys is ".enable"
    EXPECT_FALSE(tp::isPaddSetting(tp::kInterceptKey));                  // watched, not a setting
    EXPECT_FALSE(tp::isPaddSetting(std::string(tp::kSwapKey) + "x"));
}

TEST(ProtocolTables, WatchedKeysAndPrefixes) {
    EXPECT_TRUE(tp::isWatched(tp::kInterceptKey));
    EXPECT_TRUE(tp::isWatched(tp::kAssignKey));
    EXPECT_TRUE(tp::isWatched(tp::kStagePidKey));                   // under "sys.thimsy.stage."
    EXPECT_TRUE(tp::isWatched("persist.gammaos.gamepad.anything"));  // a prefix ending in '.'
    EXPECT_FALSE(tp::isWatched("persist.gammaos.gamepad"));          // the prefix without its '.'
    EXPECT_FALSE(tp::isWatched(tp::kPadsKey));                       // padd writes it itself
    EXPECT_FALSE(tp::isWatched(tp::kMergedKey));
}

TEST(PaddRequest, EachIsAskedBehindTheOthers) {
    EXPECT_EQ(tp::paddRequestValue("", "quit-game"), "1:quit-game");
    // A padd started again goes on from the number in the key.
    EXPECT_EQ(tp::paddRequestValue("9:wake", "browser-cursor:on"), "9:wake\n10:browser-cursor:on");
    // Not one of padd's own: the numbers begin.
    EXPECT_EQ(tp::paddRequestValue("quit-game", "wake"), "1:wake");
}

TEST(PaddRequest, TheOldestGoWhenTheStoreHasNoRoom) {
    std::string v;
    for (int i = 0; i < 120; ++i) v = tp::paddRequestValue(v, tp::kPadShellVerb);
    EXPECT_EQ(v, "115:pad-shell\n116:pad-shell\n117:pad-shell\n118:pad-shell\n119:pad-shell\n120:pad-shell");
    v = tp::paddRequestValue(v, "quit-game");
    EXPECT_LE(v.size(), 91u);
    EXPECT_EQ(v.substr(v.rfind('\n') + 1), "121:quit-game");
}

TEST(PaddRequest, CommandsThatWaitTogetherHaveKeysOfTheirOwn) {
    EXPECT_EQ(tp::padShellKey(1), "sys.thimsy.padd.shell.1");
    EXPECT_EQ(tp::padShellKey(9), tp::padShellKey(1));   // long read by then
    std::string v;
    std::set<std::string> keys;
    size_t lines = 0;
    for (unsigned long long n = 1; v.size() + 12 <= 91; ++n) {   // as many as fit at their shortest
        v = tp::paddRequestValue(v, tp::kPadShellVerb);
        keys.insert(tp::padShellKey(n));
        ++lines;
    }
    EXPECT_EQ(keys.size(), lines);
}

TEST(ProtocolTables, TheCompileTimeChecksAgreeWithTheRuntimeOnes) {
    static_assert(tp::detail::heardThrough("persist.gammaos.gamepad.x", "persist.gammaos.gamepad."), "");
    static_assert(!tp::detail::heardThrough("persist.gammaos.gamepad", "persist.gammaos.gamepad."), "");
    static_assert(tp::detail::heardThrough("sys.a", "sys.a"), "");
    static_assert(!tp::detail::heardThrough("sys.ab", "sys.a"), "");
    constexpr const char* dup[] = {"a", "b", "a"};
    constexpr const char* distinct[] = {"a", "b", "ab"};
    static_assert(!tp::detail::allDistinct(dup), "");
    static_assert(tp::detail::allDistinct(distinct), "");
    constexpr const char* watch[] = {"p.", "q"};
    constexpr const char* heard[] = {"p.x", "q"};
    constexpr const char* unheard[] = {"p.x", "qq"};
    static_assert(tp::detail::allHeard(heard, watch), "");
    static_assert(!tp::detail::allHeard(unheard, watch), "");
    for (const char* k : tp::kPaddSettings) {
        bool viaTable = false;
        for (const char* w : tp::kWatchedKeys) viaTable = viaTable || tp::detail::heardThrough(k, w);
        EXPECT_EQ(viaTable, tp::isWatched(k)) << k;
    }
}

// PADD-ROUTER's names (padd_settings.d/router.inc): the launch's definition and sleep wake padd's
// loop; safe mode is read when a launch starts; the tap's request words are no settings and no keys
// padd hears.
TEST(ProtocolTables, TheRoutersNames) {
    EXPECT_TRUE(tp::isWatched(tp::kGameDefinitionKey));
    EXPECT_TRUE(tp::isWatched(tp::kPowerStateKey));
    EXPECT_TRUE(tp::isWatched(tp::kGameKindKey));
    EXPECT_STREQ(tp::kGameKindKey, "sys.thimsy.game.kind");  // the session's Launch module's
    EXPECT_FALSE(tp::isWatched(tp::kSafeModeKey));
    EXPECT_FALSE(tp::isPaddSetting(tp::kGameDefinitionKey));
    EXPECT_STREQ(tp::kGameDefinitionKey, "sys.thimsy.game.definition");  // the session's Launch module's
    EXPECT_STREQ(tp::kPowerStateKey, "sys.thimsy.power.state");          // the session's
    EXPECT_STREQ(tp::kTapLeaseOn, "intercept on");
    EXPECT_STREQ(tp::kTapLeaseOff, "intercept off");
    EXPECT_EQ(std::strlen(tp::kTapKeyRequest), 4u);  // "key " then the code
    EXPECT_STREQ(tp::kTapActionRequest, "action ");  // then the action's name ("menu")
    EXPECT_FALSE(tp::isWatched(tp::kTapActionRequest));
    EXPECT_FALSE(tp::isWatched(tp::kTapLeaseOn));
}

// The summon's number (CU-ARCD-20): padd writes it, the overlay reads it; no setting, not watched.
TEST(ProtocolTables, TheSummonNumbersKey) {
    EXPECT_STREQ(tp::kSummonSeqKey, "sys.thimsy.padd.summon_seq");
    EXPECT_FALSE(tp::isPaddSetting(tp::kSummonSeqKey));
    EXPECT_FALSE(tp::isWatched(tp::kSummonSeqKey));
}

// The clean hold's key and value (CU-W40-D13-4): padd writes it, thimsy-rescue reads it; it is no
// setting and padd does not watch it.
TEST(ProtocolTables, TheFunctionHoldKeyAndValue) {
    EXPECT_STREQ(tp::kFnHoldKey, "sys.thimsy.padd.fn_hold");
    EXPECT_FALSE(tp::isPaddSetting(tp::kFnHoldKey));
    EXPECT_FALSE(tp::isWatched(tp::kFnHoldKey));
    long long since = -1;
    EXPECT_TRUE(tp::parseFnHold(tp::fnHoldValue(123456), &since));
    EXPECT_EQ(since, 123456);
    EXPECT_TRUE(tp::parseFnHold(tp::fnHoldValue(0), &since));   // never the no-hold "0"
    EXPECT_EQ(since, 1);
    for (const char* v : {"", "0", "-5", "12a", " 12", "9999999999999999999"}) {
        EXPECT_FALSE(tp::parseFnHold(v, &since)) << v;
    }
    EXPECT_EQ(tp::kFnHoldFreshMs, 10000);  // the recovery hold ends every clean hold
}
