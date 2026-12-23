// NanoKeepRule: Keep Running in Background's package list, what is never kept, and what a launch means for
// the parked apps, read by Nano, thimsy-padd and thimsy-session (CU-GROUP-PARITY-B-1, CU-BATCH-NEXT1-1).
#include <gtest/gtest.h>

#include <map>

#include "NanoKeepRule.h"
#include "NanoLaunchGuard.h"

using namespace android::keeprule;

namespace {

struct Store {
    std::map<std::string, std::string> keys;
    std::string operator()(const std::string& k) const {
        auto it = keys.find(k);
        return it == keys.end() ? std::string() : it->second;
    }
};

using List = std::vector<std::string>;
const std::string kBase = kBackgroundPkgsKey;

}  // namespace

TEST(NanoKeepRule, TheListsKeyIsTheOneAppOptionsWrite) {
    EXPECT_EQ(kBase, "persist.gammaos.nano.background_pkgs");
}

TEST(NanoKeepRule, AnEmptyStoreIsAnEmptyList) {
    const Store s;
    EXPECT_TRUE(listRead(s, kBase).empty());
    EXPECT_FALSE(listHas(s, kBase, "org.ppsspp.ppsspp"));
}

TEST(NanoKeepRule, SpacesAndEmptyItemsAreLeftOut) {
    Store s;
    s.keys[kBase] = " org.ppsspp.ppsspp ,,\tcom.flycast.emulator\t, ,";
    EXPECT_EQ(listRead(s, kBase), (List{"org.ppsspp.ppsspp", "com.flycast.emulator"}));
}

TEST(NanoKeepRule, ContinuationsAreReadUntilAGap) {
    Store s;
    s.keys[kBase] = "a.a";
    s.keys[kBase + "_1"] = "b.b,c.c";
    s.keys[kBase + "_2"] = "d.d";
    s.keys[kBase + "_4"] = "after.the.gap";
    EXPECT_EQ(listRead(s, kBase), (List{"a.a", "b.b", "c.c", "d.d"}));
    EXPECT_TRUE(listHas(s, kBase, "d.d"));
    EXPECT_FALSE(listHas(s, kBase, "after.the.gap"));
}

// An empty base does not end the list: the one answer for Nano's rows, padd's Back hold and the
// session's park, which had two.
TEST(NanoKeepRule, AnEmptyBaseStillReadsItsContinuations) {
    Store s;
    s.keys[kBase + "_1"] = "org.ppsspp.ppsspp";
    EXPECT_EQ(listRead(s, kBase), (List{"org.ppsspp.ppsspp"}));
}

TEST(NanoKeepRule, OnlyAWholeNameIsOnTheList) {
    Store s;
    s.keys[kBase] = "org.ppsspp.ppsspp";
    EXPECT_TRUE(listHas(s, kBase, "org.ppsspp.ppsspp"));
    EXPECT_FALSE(listHas(s, kBase, "org.ppsspp"));
    EXPECT_FALSE(listHas(s, kBase, "org.ppsspp.ppsspp2"));
    EXPECT_FALSE(listHas(s, kBase, ""));
}

TEST(NanoKeepRule, AStoreThatAnswersEveryKeyEnds) {
    const auto always = [](const std::string&) { return std::string("x"); };
    EXPECT_EQ(listRead(always, kBase).size(), static_cast<size_t>(kMaxParts + 1));
}

TEST(NanoKeepRule, RetroArchAndTheDsPlayerAreNeverKeptInAnyCase) {
    for (const char* pkg : {"com.retroarch.aarch64", "com.retroarch", "org.RetroArch.dev", "com.dsemu.drastic",
                            "com.dsemu.DraStic"}) {
        EXPECT_TRUE(neverKept(pkg)) << pkg;
        // The launch guard's ESC apps are the same ones: Nano's way home and its launches ask that name.
        EXPECT_TRUE(nanolaunchguard::isEscApp(pkg)) << pkg;
    }
    for (const char* pkg : {"org.ppsspp.ppsspp", "emu:portmaster-gui", "com.flycast.emulator", ""}) {
        EXPECT_FALSE(neverKept(pkg)) << pkg;
        EXPECT_FALSE(nanolaunchguard::isEscApp(pkg)) << pkg;
    }
}

namespace {

struct Parked {
    int n;
    std::string package;
    std::string rom;
    bool closing;
};

std::string choice(const std::vector<Parked>& parked, const char* pkg, const char* rom, const char* url = "") {
    const ParkedChoice c = parkedChoice(parked, pkg, rom, url);
    return std::string(c.use == ParkedUse::Launch ? "launch" : c.use == ParkedUse::Resume ? "resume " : "replace ") +
           (c.n > 0 ? std::to_string(c.n) : "");
}

}  // namespace

TEST(NanoKeepRule, TheSameContentComesBackAndOtherContentMakesWay) {
    const std::vector<Parked> parked = {{3, "a.b", "/x", false}, {5, "emu:cog", "", false}, {6, "a.b", "/y", false}};
    EXPECT_EQ(choice(parked, "a.b", "/y"), "resume 6");
    EXPECT_EQ(choice(parked, "a.b", ""), "resume 6");      // Applications: whatever it holds
    EXPECT_EQ(choice(parked, "a.b", "/x"), "replace 6");   // the newest counts
    EXPECT_EQ(choice(parked, "emu:cog", ""), "resume 5");
    EXPECT_EQ(choice(parked, "emu:cog", "", "https://example.org/"), "replace 5");
    EXPECT_EQ(choice(parked, "c.d", "/x"), "launch");
    EXPECT_EQ(choice(parked, "", ""), "launch");
}

// A copy whose ladder runs neither comes back nor is closed again, whoever had it closed; its end is waited
// for, and an older or newer copy that stays is still the answer.
TEST(NanoKeepRule, ACopyThatClosesIsWaitedForAndNeverChosen) {
    const std::vector<Parked> closing = {{3, "a.b", "/x", true}, {4, "c.d", "/x", false}};
    EXPECT_EQ(choice(closing, "a.b", "/x"), "launch");
    EXPECT_EQ(choice(closing, "a.b", "/y"), "launch");
    EXPECT_TRUE(parkedCloses(closing, "a.b"));
    EXPECT_FALSE(parkedCloses(closing, "c.d"));
    EXPECT_FALSE(parkedCloses(closing, "e.f"));
    EXPECT_FALSE(parkedCloses(closing, ""));
    EXPECT_EQ(choice({{3, "a.b", "/x", true}, {4, "a.b", "/x", false}}, "a.b", "/x"), "resume 4");
    EXPECT_EQ(choice({{3, "a.b", "/x", false}, {4, "a.b", "/x", true}}, "a.b", "/x"), "resume 3");
}
