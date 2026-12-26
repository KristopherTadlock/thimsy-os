// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// NanoStreamList.h: the lists of Internet Radio and IPTV. A player keeps the stations they have whatever
// the network answers, and a new list comes when it is due.

#include <gtest/gtest.h>

#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <utime.h>

#include <string>
#include <vector>

#include "NanoStreamList.h"
#include "nano_test_fs.h"

namespace sl = android::streamlist;

namespace {

const char* const kStandard = "https://lists.example/standard.m3u";
const char* const kTwo = "#EXTM3U\n#EXTINF:-1,One\nhttp://a.example/1\n#EXTINF:-1,Two\nhttp://a.example/2\n";
const char* const kLoginPage = "<!DOCTYPE html>\n<html><a href=\"https://wifi.example/login\">Sign in</a></html>\n";

const sl::Rules kRadio = {true, "All Stations", 100, 3, 2, nullptr};
const sl::Rules kTv = {false, "Other", 100, 3, 2, sl::videoPage};

std::vector<std::string> names(const sl::List& l) {
    std::vector<std::string> out;
    for (const sl::Entry& e : l.entries) out.push_back(e.name);
    return out;
}

std::vector<std::string> parts(const sl::Group& g) {
    std::vector<std::string> out;
    for (const sl::Bucket& b : g.buckets) out.push_back(b.name);
    return out;
}

// A device: its files, what the network gives, and what the screen shows.
struct Device {
    nanotest::TempDir dir{"stream_list"};
    sl::Files files{dir.path() + "/list.m3u", dir.path() + "/list.m3u.tmp", dir.path() + "/list.url"};
    std::string network;        // what a download brings; empty: no network
    int fetches = 0;
    bool gone = false;          // the menu went for a game
    bool goneInFetch = false;   // ... while the download ran
    std::string on;             // the address of the list on the screen
    std::vector<std::vector<std::string>> screens;

    static void write(const std::string& path, const std::string& text) {
        FILE* f = fopen(path.c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
    }
    static std::string text(const std::string& path) {
        std::string out;
        if (FILE* f = fopen(path.c_str(), "r")) {
            for (int c = fgetc(f); c != EOF; c = fgetc(f)) out += (char)c;
            fclose(f);
        }
        return out;
    }
    void saved(const std::string& list, const std::string& from, long ageSec) {
        write(files.list, list);
        write(files.marker, from);
        struct utimbuf t;
        t.actime = t.modtime = time(nullptr) - ageSec;
        ASSERT_EQ(utime(files.list.c_str(), &t), 0);
    }
    sl::Result open(const std::string& url = kStandard, const sl::Rules& rules = kRadio) {
        return sl::refresh(files, rules, url, time(nullptr), &on,
                [this](const std::string&, const std::string& dst, bool* answered) {
                    fetches++;
                    if (goneInFetch) gone = true;
                    *answered = !network.empty();
                    if (network.empty()) return false;
                    write(dst, network);
                    return true;
                },
                [this](sl::List& l) { screens.push_back(names(l)); }, [this] { return gone; });
    }
};

using Names = std::vector<std::string>;
const std::vector<Names> kSavedShown(1, Names({"One", "Two"}));   // the screen got kTwo, once

}  // namespace

TEST(NanoStreamList, AWifiLoginPageNeverReplacesTheSavedStations) {
    Device d;
    d.saved(kTwo, kStandard, 2 * 24 * 3600);
    d.network = kLoginPage;
    const sl::Result r = d.open();
    EXPECT_TRUE(r.shown);
    EXPECT_TRUE(r.failed);
    EXPECT_EQ(d.screens, kSavedShown);
    EXPECT_EQ(Device::text(d.files.list), kTwo);
    EXPECT_NE(access(d.files.tmp.c_str(), F_OK), 0);
    // Signed in: the next opening fetches again, not a day later.
    d.network = "#EXTINF:-1,New\nhttp://a.example/new\n";
    EXPECT_TRUE(d.open().refreshed);
    EXPECT_EQ(d.screens.back(), Names({"New"}));
    EXPECT_EQ(Device::text(d.files.list), d.network);
    // ... and the one after that has a fresh list.
    d.open();
    EXPECT_EQ(d.fetches, 2);
}

TEST(NanoStreamList, ASavedListWithoutStationsIsFetchedAgainAtOnce) {
    Device d;   // a login page saved an hour ago by an earlier version
    d.saved(kLoginPage, kStandard, 3600);
    d.network = kTwo;
    EXPECT_TRUE(d.open().refreshed);
    EXPECT_EQ(d.screens, kSavedShown);
}

TEST(NanoStreamList, WithoutANetworkTheSavedListShowsAndTheFirstOpeningSaysWhy) {
    Device d;
    d.saved(kTwo, kStandard, 2 * 24 * 3600);
    EXPECT_TRUE(d.open().shown);
    EXPECT_EQ(d.screens, kSavedShown);

    Device fresh;
    sl::Result r = fresh.open();
    EXPECT_FALSE(r.shown);
    EXPECT_FALSE(r.answered);   // "No network connection"
    fresh.network = kLoginPage;
    r = fresh.open();
    EXPECT_FALSE(r.shown);
    EXPECT_TRUE(r.answered);    // "Could not read the station list"
}

TEST(NanoStreamList, AnotherAddressThatGivesNoListKeepsTheOldOne) {
    Device d;
    d.saved(kTwo, kStandard, 3600);
    const std::string mine = "http://mine.example/list.m3u";
    sl::Result r = d.open(mine);
    EXPECT_TRUE(r.changed && r.failed && r.shown);   // the player is told
    EXPECT_EQ(d.screens, kSavedShown);
    EXPECT_EQ(Device::text(d.files.marker), kStandard);   // asked again at the next opening
    d.network = "http://mine.example/live\n";
    r = d.open(mine);
    EXPECT_TRUE(r.refreshed);
    EXPECT_EQ(d.screens.back(), Names({"mine.example"}));
    EXPECT_EQ(Device::text(d.files.marker), mine);
}

// The menu over a game had shown the standard list; the player then gave their own address at home, and the
// home has fetched it. The next look over a game takes that one, without asking the network again.
TEST(NanoStreamList, AListFetchedByTheHomeReplacesTheOneOfTheOldAddress) {
    Device overlay;
    overlay.saved(kTwo, kStandard, 3600);
    overlay.open();
    EXPECT_EQ(overlay.screens, kSavedShown);
    const std::string mine = "http://mine.example/list.m3u";
    overlay.saved("#EXTINF:-1,Mine\nhttp://mine.example/1\n", mine, 60);
    EXPECT_TRUE(overlay.open(mine).shown);
    EXPECT_EQ(overlay.screens.back(), Names({"Mine"}));
    EXPECT_EQ(overlay.on, mine);
    // It is not read again at each opening.
    overlay.open(mine);
    EXPECT_EQ(overlay.screens.size(), 2u);
    EXPECT_EQ(overlay.fetches, 0);
}

// A provider's address and its list hold the player's name and password.
TEST(NanoStreamList, TheSavedListAndItsAddressAreForNanoAlone) {
    const auto mode = [](const std::string& path) {
        struct stat st;
        return stat(path.c_str(), &st) == 0 ? (int)(st.st_mode & 0777) : -1;
    };
    Device d;
    d.network = kTwo;
    EXPECT_TRUE(d.open().refreshed);
    EXPECT_EQ(mode(d.files.list), 0600);
    EXPECT_EQ(mode(d.files.marker), 0600);
    // Saved by an earlier version: closed at the next opening, without a download.
    ASSERT_EQ(chmod(d.files.list.c_str(), 0644), 0);
    ASSERT_EQ(chmod(d.files.marker.c_str(), 0644), 0);
    d.open();
    EXPECT_EQ(d.fetches, 1);
    EXPECT_EQ(mode(d.files.list), 0600);
    EXPECT_EQ(mode(d.files.marker), 0600);
}

TEST(NanoStreamList, AMenuThatWentDuringTheDownloadIsLeftAlone) {
    Device d;
    d.saved(kTwo, kStandard, 2 * 24 * 3600);
    d.network = "http://a.example/new\n";
    d.goneInFetch = true;
    d.open();
    EXPECT_EQ(d.screens, kSavedShown);   // the saved list, before it went; nothing after
    EXPECT_EQ(Device::text(d.files.list), kTwo);
    EXPECT_NE(access(d.files.tmp.c_str(), F_OK), 0);
}

TEST(NanoStreamList, DueAfterADayOrWhenTheClockWasWrong) {
    const time_t now = 1800000000;
    EXPECT_FALSE(sl::due(now, now));
    EXPECT_FALSE(sl::due(now - 24 * 3600 + 1, now));
    EXPECT_TRUE(sl::due(now - 24 * 3600, now));
    EXPECT_TRUE(sl::due(now + 365 * 24 * 3600, now));   // saved while the clock was a year ahead
    EXPECT_TRUE(sl::due(now, 3600));                    // no clock yet: 1970
    EXPECT_TRUE(sl::due(3600, now));                    // saved in 1970
}

TEST(NanoStreamList, TheAddressAPlayerTypes) {
    EXPECT_EQ(sl::address("", kStandard), kStandard);
    EXPECT_EQ(sl::address(" \n", kStandard), kStandard);
    EXPECT_EQ(sl::address(" https://a.example/L.m3u ", kStandard), "https://a.example/L.m3u");
    EXPECT_EQ(sl::address("HTTP://a.example/L.m3u", kStandard), "http://a.example/L.m3u");
    EXPECT_EQ(sl::address("a.example/L.m3u", kStandard), "http://a.example/L.m3u");
    EXPECT_EQ(sl::address("a.example/get?u=http://b.example", kStandard), "http://a.example/get?u=http://b.example");
    EXPECT_EQ(sl::address("ftp://a.example/L.m3u", kStandard), "ftp://a.example/L.m3u");   // refused, and the player told
}

TEST(NanoStreamList, NamesWithQuotesAndCommas) {
    EXPECT_EQ(sl::nameOf("#EXTINF:-1,Plain"), "Plain");
    EXPECT_EQ(sl::nameOf("#EXTINF:-1 tvg-name=\"A, B\" group-title=\"News, World\",Radio One, Live"), "Radio One, Live");
    EXPECT_EQ(sl::nameOf("#EXTINF:-1 group-title=\"Pop\",The \"Best\" Mix, Live"), "The \"Best\" Mix, Live");
    EXPECT_EQ(sl::nameOf("#EXTINF:-1,\"Quoted\""), "Quoted");
    EXPECT_EQ(sl::nameOf("#EXTINF:-1, - Listed"), "Listed");
    EXPECT_EQ(sl::nameOf("#EXTINF:-1 group-title=\"Pop\""), "");
}

TEST(NanoStreamList, WhatEachListTakes) {
    const std::string text = "\xEF\xBB\xBFhttp://bare.example/live\r\n"
                             "#EXTINF:-1 group-title=\"News\",Old protocol\r\nrtmp://a.example/x\r\n"
                             "http://next.example/live\r\n"   // not "Old protocol"
                             "#EXTINF:-1 group-title=\"News\",Page\r\nhttps://www.youtube.com/watch\r\n"
                             "#EXTINF:-1 group-title=\"News\",Good\r\n#EXTVLCOPT:x\r\nhttps://a.example/good\r\n";
    const sl::List radio = sl::parse(text, kRadio);
    EXPECT_EQ(names(radio), Names({"bare.example", "next.example", "Page", "Good"}));
    ASSERT_EQ(radio.groups.size(), 2u);
    EXPECT_EQ(radio.groups[0].title, "All Stations");
    EXPECT_EQ(radio.groups[1].title, "News");
    const sl::List tv = sl::parse(text, kTv);
    EXPECT_EQ(names(tv), Names({"Good"}));
    EXPECT_EQ(tv.entries[0].url, "https://a.example/good");
}

TEST(NanoStreamList, PagesOfYouTubeAndTwitchAreNoStreams) {
    EXPECT_TRUE(sl::videoPage("https://www.youtube.com/@news/live"));
    EXPECT_TRUE(sl::videoPage("https://www.YouTube.com/watch?v=x"));
    EXPECT_TRUE(sl::videoPage("https://youtu.be/x"));
    EXPECT_TRUE(sl::videoPage("https://twitch.tv:443/x"));
    // A relay at home that plays the page, and servers that only sound alike.
    EXPECT_FALSE(sl::videoPage("http://192.168.1.5:8088/https://www.youtube.com/@news/live"));
    EXPECT_FALSE(sl::videoPage("http://relay.example?url=https://twitch.tv/x"));
    EXPECT_FALSE(sl::videoPage("https://notyoutube.com/live.m3u8"));
    EXPECT_FALSE(sl::videoPage("https://youtube.com.example/live.m3u8"));
    EXPECT_FALSE(sl::videoPage("http://twitch.tv:pass@tv.example/live.m3u8"));   // a login, not a server
}

TEST(NanoStreamList, BlanksAroundAGroupsNameMakeNoOtherGroup) {
    const sl::List l = sl::parse("#EXTINF:-1 group-title=\"News\",A\nhttp://a.example/1\n"
                                 "#EXTINF:-1 group-title=\" News \",B\nhttp://a.example/2\n"
                                 "#EXTINF:-1 group-title=\" \",C\nhttp://a.example/3\n", kTv);
    ASSERT_EQ(l.groups.size(), 2u);
    EXPECT_EQ(l.groups[0].title, "News");
    EXPECT_EQ(l.groups[0].total, 2);
    EXPECT_EQ(l.groups[1].title, "Other");   // a row without a name otherwise
}

TEST(NanoStreamList, NeighbouringPartsHaveDifferentNames) {
    const auto partsOf = [](const Names& in) {
        std::string text;
        for (const std::string& n : in) text += "#EXTINF:-1," + n + "\nhttp://a.example/\n";
        const sl::List l = sl::parse(text, kRadio);
        return parts(l.groups[0]);
    };
    EXPECT_EQ(partsOf({"Dance", "alpha", "Beat", "Cool"}), Names({"A - B", "C - D"}));
    EXPECT_EQ(partsOf({"Radio Delta", "Radio Alfa", "Radio Bravo", "Radio Charlie"}),
              Names({"Radio A - Radio B", "Radio C - Radio D"}));
    // Whole characters, not bytes: C3 89 is a capital E with an accent.
    EXPECT_EQ(partsOf({"\xC3\x89" "a", "\xC3\x89" "b", "\xC3\x89" "c", "\xC3\x89" "d"}),
              Names({"\xC3\x89" "a - \xC3\x89" "b", "\xC3\x89" "c - \xC3\x89" "d"}));
    EXPECT_EQ(partsOf({"Same", "Same", "Same", "Same"}), Names({"Same", "Same"}));   // it ends
}

TEST(NanoStreamList, ARowOpensItsOwnGroupAfterANewListCame) {
    std::vector<sl::Group> now(3);
    now[0].title = "Arts";   // new: the groups moved down one
    now[1].title = "News";
    now[2].title = "Pop";
    now[0].buckets.resize(1);
    now[1].buckets.resize(1);
    now[2].buckets.resize(2);
    now[2].buckets[0].name = "A - K";
    now[2].buckets[1].name = "L - Z";
    EXPECT_EQ(sl::placeOf(now, "News", "", 0).group, 1);
    EXPECT_EQ(sl::placeOf(now, "News", "", 0).bucket, 0);
    EXPECT_EQ(sl::placeOf(now, "Pop", "L - Z", 0).bucket, 1);
    EXPECT_EQ(sl::placeOf(now, "Pop", "M - Z", 1).bucket, 1);   // cut at another letter now
    EXPECT_EQ(sl::placeOf(now, "Pop", "T - Z", 4).bucket, 1);
    EXPECT_EQ(sl::placeOf(now, "Gone", "", 0).group, -1);
}

// A player's own list of bare addresses on one server: every station, and so every part, has the same name.
TEST(NanoStreamList, EveryPartOpensWhenAllHaveTheSameName) {
    std::string text;
    for (int i = 1; i <= 6; i++) text += "http://stream.example/" + std::to_string(i) + "\n";
    const sl::List l = sl::parse(text, kRadio);
    ASSERT_EQ(l.groups.size(), 1u);
    ASSERT_EQ(parts(l.groups[0]), Names({"stream.example", "stream.example", "stream.example"}));
    for (int row = 0; row < 3; row++) {
        const sl::Place at = sl::placeOf(l.groups, "All Stations", "stream.example", row);
        EXPECT_EQ(at.group, 0);
        EXPECT_EQ(at.bucket, row);
    }
    // A shorter list came since: the row past its end opens a part that is there.
    EXPECT_EQ(sl::placeOf(l.groups, "All Stations", "stream.example", 7).bucket, 0);
}
