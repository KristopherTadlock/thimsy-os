// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// nano/NanoSyncthingRules.h: what the Syncthing screens send, and where their highlight stays.

#include "NanoSyncthingRules.h"

#include <string>
#include <vector>

#include <gtest/gtest.h>

using namespace android;
using namespace android::nanost;

namespace {

njson::Value parsed(const std::string& text) {
    njson::Value v;
    EXPECT_TRUE(njson::parse(text, &v)) << text;
    return v;
}
std::string sent(const njson::Value& v) { return njson::serialize(v, false); }

struct Row {
    int action;
    std::string id;
};
bool sameRow(const Row& a, const Row& b) { return a.action == b.action && a.id == b.id; }
int kept(const std::vector<Row>& before, int was, const std::vector<Row>& now) { return keepRow(before, was, now, sameRow); }

}  // namespace

// A line break in an offered folder's ID would end the request line and start a header of its own.
TEST(NanoSyncthingRules, AFolderIdStaysOnePartOfTheAddress) {
    EXPECT_EQ("saves-1_a.b~c", urlPart("saves-1_a.b~c"));
    EXPECT_EQ("a%2Fb%3Fc%26d%20e%25", urlPart("a/b?c&d e%"));
    EXPECT_EQ("x%0D%0ADELETE%20%2F", urlPart("x\r\nDELETE /"));
    EXPECT_EQ("%C3%A9", urlPart("\xC3\xA9"));
}

TEST(NanoSyncthingRules, ANameWithAPlaceholderInItIsShownAsItIs) {
    EXPECT_EQ("{2} from 10.0.0.2", fillIn("{1} from {2}", "{2}", "10.0.0.2"));
    EXPECT_EQ("10.0.0.2: {1}", fillIn("{2}: {1}", "{1}", "10.0.0.2"));
}

TEST(NanoSyncthingRules, OnlyThisDevicesOwnAddressesKeepTheWebInterfaceOffTheNetwork) {
    EXPECT_FALSE(openToNetwork("127.0.0.1:8384"));
    EXPECT_FALSE(openToNetwork("127.0.1.1:8384"));
    EXPECT_FALSE(openToNetwork("localhost:8384"));
    EXPECT_FALSE(openToNetwork("[::1]:8384"));
    EXPECT_FALSE(openToNetwork(""));
    EXPECT_TRUE(openToNetwork("0.0.0.0:8384"));
    EXPECT_TRUE(openToNetwork(":8384"));
    EXPECT_TRUE(openToNetwork("[::]:8384"));
    EXPECT_TRUE(openToNetwork("192.168.1.5:8384"));
    EXPECT_TRUE(openToNetwork("localhost.example:8384"));
}

// Two devices offer a folder named Saves: the second gets its own directory.
TEST(NanoSyncthingRules, ANewFolderIsNotPutIntoAnotherOnesDirectory) {
    EXPECT_EQ("/s/Saves", freePath("/s/Saves", {"/s/Roms"}));
    EXPECT_EQ("/s/Saves 2", freePath("/s/Saves", {"/s/Saves"}));
    EXPECT_EQ("/s/Saves 3", freePath("/s/Saves", {"/s/saves 2", "/s/SAVES"}));
}

// Sharing with one more device keeps the others' entries: without its password an untrusted device
// would get the files unencrypted.
TEST(NanoSyncthingRules, SharingKeepsTheOtherDevicesEntries) {
    const njson::Value had = parsed(R"([{"deviceID":"A","encryptionPassword":"pw"},{"deviceID":"B","introducedBy":"A"}])");
    EXPECT_EQ(R"([{"deviceID":"A","encryptionPassword":"pw"},{"deviceID":"B","introducedBy":"A"},{"deviceID":"C"}])",
              sent(withDevice(&had, "C", true)));
    EXPECT_EQ(R"([{"deviceID":"A","encryptionPassword":"pw"}])", sent(withDevice(&had, "B", false)));
    EXPECT_EQ(sent(had), sent(withDevice(&had, "A", true)));
    EXPECT_EQ(sent(had), sent(withDevice(&had, "C", false)));
    EXPECT_EQ(R"([{"deviceID":"C"}])", sent(withDevice(nullptr, "C", true)));
}

TEST(NanoSyncthingRules, AVersioningSettingKeepsTheRestOfIt) {
    const njson::Value had = parsed(R"({"type":"simple","params":{"keep":"5","cleanoutDays":"9"},"cleanupIntervalS":60,"fsPath":"/old"})");
    EXPECT_EQ(R"({"type":"simple","params":{"keep":"8","cleanoutDays":"9"},"cleanupIntervalS":60,"fsPath":"/old"})",
              sent(withVersioning(&had, "simple", "8")));
    EXPECT_EQ(R"({"type":"simple","params":{"keep":"","cleanoutDays":"9"},"cleanupIntervalS":60,"fsPath":"/old"})",
              sent(withVersioning(&had, "simple", "")));
    // Another type: the old one's settings mean nothing to it.
    EXPECT_EQ(R"({"type":"staggered","params":{},"cleanupIntervalS":60,"fsPath":"/old"})",
              sent(withVersioning(&had, "staggered", "")));
    EXPECT_EQ(R"({"type":"trashcan","params":{"cleanoutDays":"30"}})", sent(withVersioning(nullptr, "trashcan", "30")));
}

TEST(NanoSyncthingRules, AnIgnoreEditIsMadeInTheListAsItIsNow) {
    using Lines = std::vector<std::string>;
    Lines lines = {"new", "a", "b"};   // "new" came from elsewhere after "a" was shown as row 0
    EXPECT_TRUE(editIgnores(lines, 0, "a", "a2"));
    EXPECT_EQ((Lines{"new", "a2", "b"}), lines);
    EXPECT_TRUE(editIgnores(lines, 2, "b", ""));
    EXPECT_EQ((Lines{"new", "a2"}), lines);
    EXPECT_TRUE(editIgnores(lines, -1, "", "c"));
    EXPECT_EQ((Lines{"new", "a2", "c"}), lines);
    EXPECT_FALSE(editIgnores(lines, 1, "a", "a3"));   // gone meanwhile: not added again
    EXPECT_EQ((Lines{"new", "a2", "c"}), lines);
}

TEST(NanoSyncthingRules, OfTwoEqualPatternsTheChosenOneIsRemoved) {
    std::vector<std::string> lines = {"x", "!y", "x"};
    EXPECT_TRUE(editIgnores(lines, 2, "x", ""));
    EXPECT_EQ((std::vector<std::string>{"x", "!y"}), lines);
}

// The folder screen: "Out of Sync" (1) comes and goes above "Rescan Now" (2) and "Override" (3).
TEST(NanoSyncthingRules, TheHighlightStaysOnItsAction) {
    const std::vector<Row> with = {{0, ""}, {1, ""}, {2, ""}, {3, ""}}, without = {{0, ""}, {2, ""}, {3, ""}};
    EXPECT_EQ(1, kept(with, 2, without));
    EXPECT_EQ(2, kept(without, 1, with));
    EXPECT_EQ(3, kept(with, 3, with));
}

// Its own row went (another client removed the folder): the one above, or the first.
TEST(NanoSyncthingRules, TheHighlightOfARowThatWentMovesUp) {
    const std::vector<Row> had = {{5, "a"}, {5, "b"}, {5, "c"}, {6, ""}};
    EXPECT_EQ(0, kept(had, 1, {{5, "a"}, {5, "c"}, {6, ""}}));
    EXPECT_EQ(0, kept(had, 0, {{5, "b"}, {5, "c"}, {6, ""}}));
    EXPECT_EQ(0, kept(had, 3, {}));
    EXPECT_EQ(0, kept({}, 0, had));
}
