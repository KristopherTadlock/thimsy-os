/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// System Update's file list, and the watch over Android's flasher (NanoOtaRules.h).

#include "NanoOtaRules.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using nanoota::FlasherWatch;
using nanoota::UpdateFile;

namespace {

UpdateFile file(const std::string& dir, const std::string& name, uint64_t size, int64_t mtime) {
    UpdateFile f;
    f.path = dir + "/" + name;
    f.name = name;
    f.size = size;
    f.mtime = mtime;
    return f;
}

}  // namespace

TEST(OtaRules, AMacsCompanionFileIsNotOffered) {
    EXPECT_TRUE(nanoota::offered("thimsy-57.zip", ".zip"));
    EXPECT_FALSE(nanoota::offered("._thimsy-57.zip", ".zip"));
    EXPECT_TRUE(nanoota::offered("thimsy-linux-0.2.0.update.tar", ".update.tar"));
    EXPECT_FALSE(nanoota::offered("._thimsy-linux-0.2.0.update.tar", ".update.tar"));
    EXPECT_FALSE(nanoota::offered("saves.tar", ".update.tar"));
    EXPECT_FALSE(nanoota::offered(".zip", ".zip"));
    EXPECT_FALSE(nanoota::offered("", ".zip"));
}

TEST(OtaRules, OfTwoFilesWithOneNameAndSizeTheNewerIsListed) {
    // A test package built again keeps its name, and often its size: the one copied last is meant,
    // whichever folder is looked at first.
    const std::vector<UpdateFile> list = nanoota::listed({
            file("/sdcard", "test.zip", 1000, 10),
            file("/sdcard", "other.zip", 1000, 20),
            file("/sdcard/Download", "test.zip", 1000, 30),
            file("/data/gammaos_ota", "test.zip", 2000, 5),
    });
    ASSERT_EQ(3u, list.size());
    EXPECT_EQ("/sdcard/Download/test.zip", list[0].path);
    EXPECT_EQ("/sdcard/other.zip", list[1].path);
    EXPECT_EQ("/data/gammaos_ota/test.zip", list[2].path);   // another size: another package
}

TEST(OtaRules, AFlasherThatEndsIsNoticed) {
    const int64_t gone = FlasherWatch::kGoneMs;
    FlasherWatch w;
    w.start(1000);
    EXPECT_FALSE(w.gone(false, 0, 1100));   // init has not started it yet
    EXPECT_FALSE(w.seen());
    EXPECT_FALSE(w.gone(true, 0, 2000));
    EXPECT_FALSE(w.gone(true, 0, 2000 + 10 * gone));   // slow is not gone
    EXPECT_TRUE(w.seen());
    const int64_t last = 2000 + 10 * gone;
    EXPECT_FALSE(w.gone(false, 0, last + gone));
    EXPECT_TRUE(w.gone(false, 0, last + gone + 1));
}

TEST(OtaRules, AFlasherThatNeverStartsIsNoticed) {
    FlasherWatch w;
    w.start(1000);
    EXPECT_FALSE(w.gone(false, 0, 1000 + FlasherWatch::kGoneMs));
    EXPECT_TRUE(w.gone(false, 0, 1001 + FlasherWatch::kGoneMs));
    EXPECT_FALSE(w.seen());
    w.start(500000);   // Install again
    EXPECT_FALSE(w.gone(false, 0, 500100));
}

TEST(OtaRules, ProgressCountsAsAlive) {
    // Copied to memory it may run outside init's service: its percentage still speaks for it.
    FlasherWatch w;
    w.start(0);
    EXPECT_FALSE(w.gone(false, 10, 50000));
    EXPECT_FALSE(w.gone(false, 11, 109000));
    EXPECT_FALSE(w.gone(false, 11, 109000 + FlasherWatch::kGoneMs));
    EXPECT_TRUE(w.gone(false, 11, 109001 + FlasherWatch::kGoneMs));
}

// ---- Android's package while it is unpacked, and the online check's answer ----

TEST(OtaRules, APackageTheFlasherHasIsKeptWhenNanoStarts) {
    EXPECT_TRUE(nanoota::flasherHasPackage("running", ""));
    EXPECT_TRUE(nanoota::flasherHasPackage("", "1"));        // asked for, init has not started it yet
    EXPECT_TRUE(nanoota::flasherHasPackage("stopped", "1"));
    EXPECT_FALSE(nanoota::flasherHasPackage("", ""));        // after a restart of the device
    EXPECT_FALSE(nanoota::flasherHasPackage("stopped", ""));
}

TEST(OtaRules, TheOverlayStaysAwayWhileTheFlasherHasTheScreen) {
    EXPECT_TRUE(nanoota::flasherHasScreen("running", true));
    EXPECT_FALSE(nanoota::flasherHasScreen("running", false));   // still preparing: Nano shows the progress
}

TEST(OtaRules, AFlasherThatEndedGivesTheScreenBack) {
    EXPECT_FALSE(nanoota::flasherHasScreen("stopped", true));    // staged stays set until the next Install
    EXPECT_FALSE(nanoota::flasherHasScreen("", false));          // no update since the device started
}

TEST(OtaRules, TheOverlayHasTimeToComeBackAfterAFlasherThatEnded) {
    nanoota::FlasherScreen s;
    EXPECT_TRUE(s.overlayAway(true, 100000));
    EXPECT_TRUE(s.overlayAway(true, 700000));     // a long installation
    EXPECT_TRUE(s.overlayAway(false, 700050));    // it ended with no restart of the device
    EXPECT_TRUE(s.overlayAway(false, 705050));    // init's next start of the overlay
}

TEST(OtaRules, AnOverlayThatDoesNotComeBackAfterTheFlasherIsDead) {
    nanoota::FlasherScreen s;
    EXPECT_TRUE(s.overlayAway(true, 700000));
    EXPECT_TRUE(s.overlayAway(false, 710000));
    EXPECT_FALSE(s.overlayAway(false, 710001));   // the CPU Quick Menu may open
    EXPECT_TRUE(s.overlayAway(true, 800000));     // a second try
}

TEST(OtaRules, WithoutAnUpdateTheOverlayIsNotAway) {
    nanoota::FlasherScreen s;
    EXPECT_FALSE(s.overlayAway(false, 0));        // nor in the first seconds after the start
    EXPECT_FALSE(s.overlayAway(false, 5000));
}

TEST(OtaRules, AMemberStaysInThePackageFolder) {
    EXPECT_TRUE(nanoota::safeMemberName("manifest.json"));
    EXPECT_TRUE(nanoota::safeMemberName("images/system..img"));
    EXPECT_FALSE(nanoota::safeMemberName(""));
    EXPECT_FALSE(nanoota::safeMemberName("/data/x"));
    EXPECT_FALSE(nanoota::safeMemberName("../x"));
    EXPECT_FALSE(nanoota::safeMemberName("images/../../x"));
    EXPECT_FALSE(nanoota::safeMemberName("images/.."));
    EXPECT_FALSE(nanoota::safeMemberName("images\\x"));
    EXPECT_FALSE(nanoota::safeMemberName(std::string("a\0b", 3)));
}

TEST(OtaRules, SizesThatWouldWrapStayTooBig) {
    EXPECT_EQ(5u, nanoota::addSizes(2, 3));
    EXPECT_EQ(UINT64_MAX, nanoota::addSizes(UINT64_MAX - 1, 2));
    EXPECT_EQ(UINT64_MAX, nanoota::addSizes(UINT64_MAX, 64u << 20));
    EXPECT_EQ(UINT64_MAX, nanoota::addSizes(UINT64_MAX - 1, 1));
}

TEST(OtaRules, PercentHoldsForEverySize) {
    EXPECT_EQ(100, nanoota::percentOf(0, 0));
    EXPECT_EQ(0, nanoota::percentOf(0, 200));
    EXPECT_EQ(50, nanoota::percentOf(100, 200));
    EXPECT_EQ(99, nanoota::percentOf(199, 200));
    EXPECT_EQ(100, nanoota::percentOf(300, 200));
    EXPECT_EQ(50, nanoota::percentOf(UINT64_MAX / 2, UINT64_MAX));
}

TEST(OtaRules, AFileLongerShorterOrOtherThanTheZipSaysIsRefused) {
    nanoota::MemberCheck good(10, 0x1234);
    EXPECT_TRUE(good.take(4));
    EXPECT_FALSE(good.whole(0x1234));   // cut off
    EXPECT_TRUE(good.take(6));
    EXPECT_TRUE(good.whole(0x1234));
    EXPECT_FALSE(good.whole(0x1235));   // whole in length, damaged on the card
    EXPECT_FALSE(good.take(1));         // more than the space check counted
    nanoota::MemberCheck empty(0, 0);
    EXPECT_TRUE(empty.whole(0));
}

TEST(OtaRules, AnAddressIsNeverAnOptionAndHttpsOnly) {
    const std::vector<std::string> a = nanoota::fetchArgs({"-fL", "--connect-timeout", "30"}, 77, "/out", "--config=/x");
    const std::vector<std::string> want = {"-fL", "--connect-timeout", "30", "--proto", "=https", "--proto-redir",
                                           "=https", "--max-filesize", "77", "-o", "/out", "--", "--config=/x"};
    EXPECT_EQ(want, a);
}

namespace {

std::string entry(const std::string& version, const std::string& date, const std::string& file,
                  const std::string& type = "unofficial") {
    return "{\"datetime\":" + date + ",\"filename\":\"" + file + "\",\"id\":\"1\",\"romtype\":\"" + type +
           "\",\"size\":1000,\"url\":\"https:\\/\\/example.test\\/" + file + "\",\"version\":\"" + version + "\"}";
}

std::string answer(const std::string& entries) { return "{\"response\":[" + entries + "]}"; }

nanoota::InstalledBuild installed() {
    nanoota::InstalledBuild b;
    b.version = "1.3.1";
    b.releaseType = "UNOFFICIAL";
    b.date = 1000;
    return b;
}

}  // namespace

TEST(OtaRules, TheNewestBuildForThisSystemIsOffered) {
    nanoota::PublishedBuild b;
    ASSERT_EQ(nanoota::Answer::Update,
              nanoota::newestBuild(answer(entry("1.3.1", "2000", "a.zip") + "," + entry("1.10", "3000", "b.zip") + "," +
                                          entry("1.4", "2500", "c.zip") + "," + entry("1.2", "9000", "old.zip") + "," +
                                          entry("9", "9000", "other.zip", "nightly")),
                                   installed(), &b));
    EXPECT_EQ("b.zip", b.filename);
    EXPECT_EQ("1.10", b.version);
    EXPECT_EQ("https://example.test/b.zip", b.url);
    EXPECT_EQ(1000u, b.size);
    EXPECT_EQ(3000, b.date);
}

TEST(OtaRules, NothingNewerIsNoUpdate) {
    nanoota::PublishedBuild b;
    EXPECT_EQ(nanoota::Answer::NoUpdate, nanoota::newestBuild(answer(""), installed(), &b));
    EXPECT_EQ(nanoota::Answer::NoUpdate, nanoota::newestBuild(answer(entry("1.3.1", "1000", "a.zip")), installed(), &b));
    nanoota::InstalledBuild down = installed();
    down.allowDowngrade = true;
    EXPECT_EQ(nanoota::Answer::Update, nanoota::newestBuild(answer(entry("1.3.1", "900", "a.zip")), down, &b));
}

TEST(OtaRules, ABracketInANameSplitsNothingAndOtherListsAreNotRead) {
    nanoota::PublishedBuild b;
    ASSERT_EQ(nanoota::Answer::Update,
              nanoota::newestBuild(answer(entry("1.4", "2000", "a}{].zip")), installed(), &b));
    EXPECT_EQ("a}{].zip", b.filename);
    EXPECT_EQ(nanoota::Answer::NoUpdate,
              nanoota::newestBuild("{\"note\":\"response\",\"response\":[],\"older\":[" + entry("1.4", "2000", "a.zip") + "]}",
                                   installed(), &b));
}

TEST(OtaRules, ABrokenAnswerIsNotUpToDate) {
    nanoota::PublishedBuild b;
    const std::string whole = answer(entry("1.4", "2000", "a.zip"));
    for (const std::string& body : {std::string(), std::string("<html>"), std::string("{}"),
                                    std::string("{\"response\":{}}"), answer("123"), answer("{}"),
                                    whole.substr(0, whole.size() - 3),
                                    answer(entry("", "2000", "a.zip")),        // no version
                                    answer(entry("1.4", "-5", "a.zip")),       // no date
                                    answer(entry("1.4", "2000.5", "a.zip")),
                                    answer(entry("1.4", "2000", ""))}) {       // no name
        EXPECT_EQ(nanoota::Answer::Unreadable, nanoota::newestBuild(body, installed(), &b)) << body;
    }
    std::string http = whole;
    http.replace(http.find("https:"), 6, "http:");
    EXPECT_EQ(nanoota::Answer::Unreadable, nanoota::newestBuild(http, installed(), &b));
}

TEST(OtaRules, ABrokenNewestEntryLeavesTheNextOne) {
    nanoota::PublishedBuild b;
    ASSERT_EQ(nanoota::Answer::Update,
              nanoota::newestBuild(answer(entry("1.5", "9000", "") + "," + entry("1.4", "2000", "a.zip")), installed(), &b));
    EXPECT_EQ("a.zip", b.filename);
}
