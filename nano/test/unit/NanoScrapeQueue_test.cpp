// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// Which games a running scrape takes when a system is queued again (jobKeyText, runHasJob,
// NanoScrapeQueue.h): the same scrape is left out, one asked for another way goes in.

#include <gtest/gtest.h>

#include <set>
#include <string>

#include "NanoScrapeQueue.h"

using namespace android::nanoscraper;

namespace {

QueueJob game() {
    QueueJob j;
    j.romPath = "/storage/1234-ABCD/ROMs/megadrive/Game.zip";
    j.displayName = "Game";
    j.sysName = "Mega Drive";
    j.plat.ss = 1;
    j.plat.tgdb = 36;
    j.art.box = "/storage/1234-ABCD/ES-DE/downloaded_media/megadrive/covers/Game.png";
    j.art.fan = "/storage/1234-ABCD/ES-DE/downloaded_media/megadrive/fanart/Game.jpg";
    j.art.keep = true;
    ExtraMediaJob x;
    x.type = 1;
    x.stem = "/storage/1234-ABCD/ES-DE/downloaded_media/megadrive/titlescreens/Game";
    j.extras.push_back(x);
    return j;
}

std::string key(const QueueJob& j, const std::string& region = "us", const std::string& user = "") {
    Credentials c;
    c.region = region;
    c.ssUser = user;
    return jobKeyText(Queue(), j, c, j.art.keep);
}

// The run was given HAS and is asked for J.
bool leftOut(const QueueJob& has, const QueueJob& j) {
    const Queue q;
    const Credentials c;
    const std::set<size_t> keys = {jobKey(q, has, c, has.art.keep)};
    return runHasJob(keys, jobKey(q, j, c, j.art.keep), q, j, c);
}

}  // namespace

TEST(ScrapeQueue, TheSameSystemQueuedTwiceIsOneScrape) {
    EXPECT_EQ(key(game()), key(game()));
    QueueJob j = game();
    j.sysName = "Genesis";       // only its name on screen
    j.displayName = "Game (USA)";
    j.needMeta = true;           // a lookup for the art brings the metadata too
    EXPECT_EQ(key(game()), key(j));
}

TEST(ScrapeQueue, OverwriteTurnedOnAsksAgain) {
    QueueJob j = game();
    j.art.keep = false;
    EXPECT_NE(key(game()), key(j));
    EXPECT_FALSE(leftOut(game(), j));
    EXPECT_TRUE(leftOut(j, j));
}

// Queued with Overwrite on, then again (Scrape All Systems) with it off: the first fetches everything.
TEST(ScrapeQueue, OverwriteTurnedOffAsksForNothingNew) {
    QueueJob on = game(), off = game(), other = game();
    on.art.keep = false;
    off.needMeta = true;
    EXPECT_TRUE(leftOut(on, off));
    EXPECT_TRUE(leftOut(off, off));
    other.plat.ss = 19;          // asked for another way too: it goes in
    EXPECT_FALSE(leftOut(on, other));
    EXPECT_FALSE(runHasJob(std::set<size_t>(), 1, Queue(), off, Credentials()));
}

// The region is changed while a request waits: it keeps the one it was queued with.
TEST(ScrapeQueue, ARequestKeepsItsRegion) {
    Credentials now;
    now.region = "us";
    now.ssUser = "player";
    Queue q;
    EXPECT_EQ("us", requestCredentials(q, now).region);
    q.region = "jp";
    EXPECT_EQ("jp", requestCredentials(q, now).region);
    EXPECT_EQ("player", requestCredentials(q, now).ssUser);
}

// A system whose platform was wrong, or the second system of one folder.
TEST(ScrapeQueue, AnotherPlatformAsksAgain) {
    QueueJob ss = game(), tgdb = game();
    ss.plat.ss = 19;
    tgdb.plat.tgdb = 33;
    EXPECT_NE(key(game()), key(ss));
    EXPECT_NE(key(game()), key(tgdb));
}

TEST(ScrapeQueue, AnotherRegionAccountServiceOrNameAsksAgain) {
    EXPECT_NE(key(game()), key(game(), "eu"));
    EXPECT_NE(key(game()), key(game(), "us", "player"));
    QueueJob service = game(), name = game();
    service.engine = ENGINE_THEGAMESDB;
    name.queryName = "Another Name";
    EXPECT_NE(key(game()), key(service));
    EXPECT_NE(key(game()), key(name));
}

TEST(ScrapeQueue, AnotherPlaceOrKindOfArtAsksAgain) {
    QueueJob box = game(), stem = game(), more = game(), noBox = game();
    box.art.box = "/storage/emulated/0/ES-DE/downloaded_media/megadrive/covers/Game.png";
    stem.extras[0].stem = "/storage/1234-ABCD/ES-DE/downloaded_media/genesis/titlescreens/Game";
    more.extras.push_back(more.extras[0]);
    more.extras[1].type = 2;
    noBox.wantBox = false;
    EXPECT_NE(key(game()), key(box));
    EXPECT_NE(key(game()), key(stem));
    EXPECT_NE(key(game()), key(more));
    EXPECT_NE(key(game()), key(noBox));
}
