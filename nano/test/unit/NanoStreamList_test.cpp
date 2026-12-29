// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// NanoStreamList.h: the lists of Internet Radio and IPTV. A player keeps the stations they have whatever
// the network answers, and a new list comes when it is due. And the address the player gives, of any length.

#include <gtest/gtest.h>

#include <dirent.h>
#include <stdio.h>
#include <string.h>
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
        // Not time(): from Linux 6.13 on a new file's time can be up to 4 ms ahead of its clock, so a list saved
        // as the second turned came from the future, and was fetched once more.
        struct timespec now;
        clock_gettime(CLOCK_REALTIME, &now);
        return sl::refresh(files, rules, url, now.tv_sec, &on,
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

// The player's own address: the setting and, for a long one, its file. The logins are made up.
struct AddressStore {
    nanotest::TempDir dir{"stream_address"};
    const std::string file = dir.path() + "/tv.address";
    const sl::AddressSetting setting{"test.url", file.c_str()};
    std::string value;          // the property
    bool refuses = false;       // the platform does not take a write
    int writes = 0;

    bool save(const std::string& typed) {
        return sl::saveAddress(setting, value, typed, [this](const std::string& v) {
            writes++;
            // As a property. The test's own folder may have a longer path than the real file's, which fits.
            if (refuses || (v.size() > 91 && v != file)) return false;
            value = v;
            return true;
        });
    }
    std::string shown() const { return sl::addressOf(setting, value); }
    std::string asked() const { return sl::addressToAsk(setting, value, kStandard); }
    bool hasFile() const { return access(file.c_str(), F_OK) == 0; }
    int files() const {   // in the folder, a temporary one left behind included
        int n = 0;
        if (DIR* d = opendir(dir.path().c_str())) {
            while (const dirent* e = readdir(d)) n += strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
            closedir(d);
        }
        return n;
    }
};

// An address of exactly SIZE bytes that ends in TAIL.
std::string sized(size_t size, const std::string& tail = "") {
    std::string s = "http://tv.example/get.php?username=anna&password=";
    s.append(size - s.size() - tail.size(), 'x');
    return s + tail;
}

}  // namespace

// The names every device already has its lists under.
TEST(NanoStreamList, TheFilesKeepTheirNames) {
    const sl::Files f = sl::filesAt("/state/nano_iptv_ftv", ".m3u8");
    EXPECT_EQ(f.list, "/state/nano_iptv_ftv.m3u8");
    EXPECT_EQ(f.tmp, "/state/nano_iptv_ftv.m3u8.tmp");
    EXPECT_EQ(f.marker, "/state/nano_iptv_ftv.url");
}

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
    // A file name as it is on the player's own server.
    EXPECT_EQ(sl::address("192.168.1.5:8000/Anna's TV.m3u", kStandard), "http://192.168.1.5:8000/Anna%27s%20TV.m3u");
    EXPECT_EQ(sl::address("http://a.example/My%20List.m3u", kStandard), "http://a.example/My%20List.m3u");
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

// A list the player wrote for the files on their own server: each address can be asked.
TEST(NanoStreamList, AddressesAsPeopleWriteThem) {
    const std::string text = "#EXTM3U\n#EXTINF:-1,Blank\nhttp://a.example/Channel One.m3u8\n"
                             "#EXTINF:-1,Quote\nhttp://a.example:8000/Bob's Radio.mp3\n"
                             "#EXTINF:-1,Capitals\nHTTP://A.example/Live\n"
                             "#EXTINF:-1,Secure\nHttps://a.example/x\n"
                             "#EXTINF:-1,Page\nHTTPS://www.youtube.com/watch\n"
                             "#EXTINF:-1,Local\nhttp:/a.example/x\n#EXTINF:-1,Short\nhttp\n";
    const sl::List tv = sl::parse(text, kTv);
    ASSERT_EQ(names(tv), Names({"Blank", "Quote", "Capitals", "Secure"}));
    EXPECT_EQ(tv.entries[0].url, "http://a.example/Channel%20One.m3u8");
    EXPECT_EQ(tv.entries[1].url, "http://a.example:8000/Bob%27s%20Radio.mp3");
    EXPECT_EQ(tv.entries[2].url, "http://A.example/Live");
    EXPECT_EQ(tv.entries[3].url, "https://a.example/x");

    const sl::List pls = sl::parse("[playlist]\nFile1=HTTP://a.example/Bob's Radio.mp3\nTitle1=Bob's Radio\n"
                                   "File2=http://b.example/My Song.mp3\n", kRadio);
    ASSERT_EQ(names(pls), Names({"Bob's Radio", "b.example"}));
    EXPECT_EQ(pls.entries[0].url, "http://a.example/Bob%27s%20Radio.mp3");
    EXPECT_EQ(pls.entries[1].url, "http://b.example/My%20Song.mp3");
}

// An address that could be asked before is the same to the byte: playlists and the player's rows know it by that.
TEST(NanoStreamList, AnAddressThatWorksIsNotChanged) {
    const Names addresses = {"http://a.example/Channel%20One%27s.m3u8",
                             "https://u:p%40x@A.example:8443/L?t=a+b&u=HTTP://x",
                             "http://a.example/%7Bid%7D/[ID]/{W}?q=\"x\"#Frag", "http://a.example/caf\xC3\xA9"};
    for (const std::string& url : addresses) {
        const sl::List l = sl::parse("#EXTINF:-1,One\n" + url + "\n", kTv);
        ASSERT_EQ(l.entries.size(), 1u) << url;
        EXPECT_EQ(l.entries[0].url, url);
    }
}

// "Internet Radio Playlist URL" takes a .pls too.
TEST(NanoStreamList, APlsIsAListOfStations) {
    const std::string pls = "[playlist]\nNumberOfEntries=3\n"
                            "File1=https://a.example/1\nTitle1=One\nLength1=-1\n"
                            "File2=http://b.example:8000/2\nLength2=-1\n"
                            "File3=http://c.example/3\nTitle3=Three = 3\nVersion=2\n";
    Device d;
    d.network = pls;
    EXPECT_TRUE(d.open().refreshed);
    EXPECT_EQ(d.screens.back(), Names({"One", "b.example:8000", "Three = 3"}));
    // The saved copy opens without the network, after a restart too.
    d.network.clear();
    d.on.clear();
    EXPECT_TRUE(d.open().shown);
    EXPECT_EQ(d.screens.back(), Names({"One", "b.example:8000", "Three = 3"}));
    EXPECT_EQ(d.fetches, 1);

    const sl::List l = sl::parse(pls, kRadio);
    ASSERT_EQ(l.entries.size(), 3u);
    EXPECT_EQ(l.entries[0].url, "https://a.example/1");
    EXPECT_EQ(l.entries[2].url, "http://c.example/3");
    ASSERT_EQ(l.groups.size(), 1u);
    EXPECT_EQ(l.groups[0].title, "All Stations");
    EXPECT_EQ(l.groups[0].total, 3);
    EXPECT_TRUE(sl::parse(pls, kTv).entries.empty());   // IPTV takes none, as before
}

TEST(NanoStreamList, APlsTitleStandsBeforeOrAfterItsFile) {
    EXPECT_EQ(names(sl::parse("[playlist]\nFile1=http://a.example/1\nFile2=http://a.example/2\n"
                              "Title2=Two\nTitle1=One\n", kRadio)), Names({"One", "Two"}));
    EXPECT_EQ(names(sl::parse("[playlist]\nTitle1=One\nTitle2=Two\n"
                              "File2=http://a.example/2\nFile1=http://a.example/1\n", kRadio)), Names({"Two", "One"}));
}

TEST(NanoStreamList, APlsAsPeopleWriteThem) {
    // A Windows editor's mark and line ends, capitals, blanks, and no [playlist] line or last line end.
    const sl::List l = sl::parse("\xEF\xBB\xBF" "file1 = http://a.example/1\r\nTITLE1\t=  One \r\n"
                                 "FILE2=http://b.example/2\r\ntitle2=\r\n File3= http://c.example/3", kRadio);
    EXPECT_EQ(names(l), Names({"One", "b.example", "c.example"}));
    EXPECT_EQ(l.entries[0].url, "http://a.example/1");
    EXPECT_EQ(l.entries[2].url, "http://c.example/3");
    EXPECT_EQ(names(sl::parse("[playlist]\nFile1=http://a.example/1\n", kRadio)), Names({"a.example"}));
}

TEST(NanoStreamList, APlsWithOddNumbers) {
    const std::string huge(400, '9');
    EXPECT_EQ(names(sl::parse("File0=http://a.example/0\nTitle0=Zero\nTitle" + huge + "=Huge\n"
                              "File" + huge + "=http://a.example/h\nFile4294967296=http://a.example/w\n"
                              "File-1=http://a.example/m\nFile=http://a.example/n\nFile7\nTitle7=No file\n", kRadio)),
              Names({"Zero", "Huge", "a.example"}));
    // Files this device cannot open: their titles name no other station.
    EXPECT_EQ(names(sl::parse("File1=http://a.example/1\nFile1=C:\\Music\\a.mp3\nTitle1=Song\n"
                              "File2=\nTitle2=Nothing\n", kRadio)), Names({"a.example"}));
    EXPECT_TRUE(sl::parse("[playlist]\nTitle1=One\nNumberOfEntries=1\n", kRadio).entries.empty());
}

TEST(NanoStreamList, SeveralPlsPutTogetherKeepTheirTitles) {
    EXPECT_EQ(names(sl::parse("File1=http://a.example/1\nTitle1=A\nFile1=http://b.example/1\nTitle1=B\n", kRadio)),
              Names({"A", "B"}));
    EXPECT_EQ(names(sl::parse("Title1=A\nFile1=http://a.example/1\nTitle1=B\nFile1=http://b.example/1\n", kRadio)),
              Names({"A", "B"}));
    EXPECT_EQ(names(sl::parse("[playlist]\nFile1=http://a.example/1\n"
                              "[playlist]\nTitle1=B\nFile1=http://b.example/1\n", kRadio)), Names({"a.example", "B"}));
}

TEST(NanoStreamList, APlsTakesNoMoreThanTheListHolds) {
    std::string files, titles;
    for (int i = 1; i <= 150; i++) {
        files += "File" + std::to_string(i) + "=http://a.example/" + std::to_string(i) + "\n";
        titles += "Title" + std::to_string(i) + "=S" + std::to_string(i) + "\n";
    }
    for (const std::string& text : {files + titles, titles + files}) {
        const sl::List l = sl::parse(text, kRadio);   // up to 100
        ASSERT_EQ(l.entries.size(), 100u);
        EXPECT_EQ(l.entries.front().name, "S1");
        EXPECT_EQ(l.entries.back().name, "S100");
        EXPECT_EQ(l.entries.back().url, "http://a.example/100");
    }
    std::string same;
    for (int i = 0; i < 150; i++) same += "File1=http://a.example/\n";
    EXPECT_EQ(sl::parse(same, kRadio).entries.size(), 100u);
}

TEST(NanoStreamList, AVeryLongPlsTitleIsCutBetweenCharacters) {
    const auto nameFor = [](const std::string& title) {
        const sl::List l = sl::parse("File1=http://a.example/1\nTitle1=" + title + "\n", kRadio);
        return l.entries.size() == 1 ? l.entries[0].name : std::string();
    };
    EXPECT_EQ(nameFor(std::string(200, 'x')), std::string(200, 'x'));
    EXPECT_EQ(nameFor(std::string(100000, 'x')), std::string(197, 'x') + "...");
    EXPECT_EQ(nameFor(std::string(196, 'x') + "\xC3\x89" + std::string(50, 'x')), std::string(196, 'x') + "...");
}

// A file with anything an .m3u has gives what it gave before .pls was read.
TEST(NanoStreamList, AnM3uWithPlsLinesInItIsReadAsAnM3u) {
    const sl::List l = sl::parse("#EXTM3U\nFile1=http://no.example/1\nTitle1=No\n"
                                 "#EXTINF:-1 group-title=\"News\",Lost\nFile2=http://no.example/2\n"
                                 "http://bare.example/1\n"
                                 "#EXTINF:-1 group-title=\"News\",Good\nhttp://a.example/2\n", kRadio);
    EXPECT_EQ(names(l), Names({"bare.example", "Good"}));
    ASSERT_EQ(l.groups.size(), 2u);
    EXPECT_EQ(l.groups[0].title, "All Stations");
    EXPECT_EQ(l.groups[1].title, "News");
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
    ASSERT_EQ(parts(l.groups[0]), Names({"Stream.example", "Stream.example", "Stream.example"}));
    for (int row = 0; row < 3; row++) {
        const sl::Place at = sl::placeOf(l.groups, "All Stations", "Stream.example", row);
        EXPECT_EQ(at.group, 0);
        EXPECT_EQ(at.bucket, row);
    }
    // A shorter list came since: the row past its end opens a part that is there.
    EXPECT_EQ(sl::placeOf(l.groups, "All Stations", "Stream.example", 7).bucket, 0);
}

TEST(NanoStreamAddress, OneThatFitsIsStoredAsBefore) {
    AddressStore s;
    for (const std::string& typed : {std::string("tv.example/list.m3u"), sized(91)}) {
        ASSERT_TRUE(s.save(typed));
        EXPECT_EQ(s.value, typed);
        EXPECT_EQ(s.shown(), typed);
        EXPECT_FALSE(s.hasFile());
    }
}

TEST(NanoStreamAddress, WhatADeviceAlreadyHoldsIsReadAsBefore) {
    AddressStore s;
    EXPECT_EQ(s.asked(), kStandard);
    s.value = "tv.example/list.m3u";
    EXPECT_EQ(s.shown(), s.value);
    EXPECT_EQ(s.asked(), "http://tv.example/list.m3u");
    s.value = "/data/other/file";   // no other path is a file to read
    EXPECT_EQ(s.shown(), s.value);
}

TEST(NanoStreamAddress, ALongerOneIsInAFileForNanoAlone) {
    AddressStore s;
    for (const size_t size : {(size_t)92, (size_t)400, sl::kMaxAddress}) {
        const std::string typed = sized(size);
        ASSERT_TRUE(s.save(typed));
        EXPECT_EQ(s.value, s.file);   // the login is in no property
        EXPECT_EQ(s.shown(), typed);
        EXPECT_EQ(s.asked(), typed);
        struct stat st;
        ASSERT_EQ(stat(s.file.c_str(), &st), 0);
        EXPECT_EQ((int)(st.st_mode & 0777), 0600);
        EXPECT_EQ(s.files(), 1);
    }
    EXPECT_EQ(s.writes, 1);   // the setting named the file already
}

TEST(NanoStreamAddress, AShortOrNoAddressRemovesTheFile) {
    AddressStore s;
    ASSERT_TRUE(s.save(sized(300)));
    ASSERT_TRUE(s.save("http://tv.example/2.m3u"));
    EXPECT_EQ(s.asked(), "http://tv.example/2.m3u");
    EXPECT_FALSE(s.hasFile());
    ASSERT_TRUE(s.save(sized(300)));
    ASSERT_TRUE(s.save(""));
    EXPECT_EQ(s.value, "");
    EXPECT_EQ(s.asked(), kStandard);
    EXPECT_FALSE(s.hasFile());
}

TEST(NanoStreamAddress, OneThatIsTooLongOrHasALineBreakChangesNothing) {
    AddressStore s;
    const std::string mine = sized(300);
    ASSERT_TRUE(s.save(mine));
    EXPECT_FALSE(s.save(sized(sl::kMaxAddress + 1)));
    EXPECT_FALSE(s.save(sized(300, "\nx")));
    EXPECT_EQ(s.value, s.file);
    EXPECT_EQ(s.shown(), mine);
    EXPECT_EQ(s.files(), 1);
}

TEST(NanoStreamAddress, AFileThatCannotBeWrittenLeavesTheAddressInUse) {
    AddressStore s;
    s.value = "http://tv.example/1.m3u";
    ASSERT_EQ(mkdir(s.file.c_str(), 0700), 0);   // a folder in its place: no rename over it
    EXPECT_FALSE(s.save(sized(300)));
    EXPECT_EQ(s.value, "http://tv.example/1.m3u");
    EXPECT_EQ(s.writes, 0);
    EXPECT_EQ(s.files(), 1);   // the folder, and no part of the login beside it
}

TEST(NanoStreamAddress, ASettingThatCannotBeWrittenLeavesTheAddressInUse) {
    AddressStore s;
    s.value = "http://tv.example/1.m3u";
    s.refuses = true;
    EXPECT_FALSE(s.save(sized(300)));
    EXPECT_EQ(s.shown(), "http://tv.example/1.m3u");
    EXPECT_EQ(s.files(), 0);   // the login is not left behind

    s.refuses = false;
    const std::string mine = sized(300);
    ASSERT_TRUE(s.save(mine));
    s.refuses = true;
    EXPECT_FALSE(s.save("http://tv.example/2.m3u"));
    EXPECT_FALSE(s.save(""));
    EXPECT_EQ(s.shown(), mine);   // its file is still there
}

TEST(NanoStreamAddress, WithoutItsFileThePlayerIsToldAndTheStandardListDoesNotTakeOver) {
    AddressStore s;
    Device d;
    ASSERT_TRUE(s.save(sized(300)));
    d.saved(kTwo, s.asked(), 3600);
    ASSERT_EQ(unlink(s.file.c_str()), 0);
    EXPECT_EQ(s.shown(), "");        // "-" on the row, and an empty keyboard
    EXPECT_EQ(s.asked(), s.file);    // no address: the fetch refuses it
    const sl::Result r = d.open(s.asked());
    EXPECT_TRUE(r.changed && r.failed && r.shown);
    EXPECT_EQ(d.screens, kSavedShown);
    // Cut short, it is no address either: the login would be wrong.
    Device::write(s.file, sized(200));
    EXPECT_EQ(s.shown(), "");
    EXPECT_EQ(s.asked(), s.file);
}

// Both have the same setting value, and differ only past the length a property holds.
TEST(NanoStreamAddress, TheSavedListBelongsToTheLongAddressItCameFrom) {
    AddressStore s;
    Device d;
    d.network = kTwo;
    ASSERT_TRUE(s.save(sized(300, "&list=1")));
    EXPECT_TRUE(d.open(s.asked()).refreshed);
    EXPECT_EQ(Device::text(d.files.marker), sized(300, "&list=1"));
    d.open(s.asked());
    EXPECT_EQ(d.fetches, 1);
    ASSERT_TRUE(s.save(sized(300, "&list=2")));
    EXPECT_TRUE(d.open(s.asked()).refreshed);
    EXPECT_EQ(d.fetches, 2);
    EXPECT_EQ(Device::text(d.files.marker), sized(300, "&list=2"));
}

TEST(NanoStreamAddress, TheRowShowsTheBeginningOfALongOne) {
    EXPECT_EQ(sl::rowText(""), "");
    EXPECT_EQ(sl::rowText(sized(91)), sized(91));
    EXPECT_EQ(sl::rowText(sized(92)), sized(92).substr(0, 88) + "...");
    // Never half a character: byte 88 is inside the e with an accent, which starts at 87.
    const std::string accent = std::string(87, 'a') + "\xc3\xa9" + std::string(20, 'b');
    EXPECT_EQ(sl::rowText(accent), std::string(87, 'a') + "...");
}

TEST(NanoStreamAddress, OnlyTheTwoPlaylistAddressesHaveAFile) {
    const sl::AddressSetting* tv = sl::addressSetting("persist.gammaos.nano.iptv.url");
    const sl::AddressSetting* radio = sl::addressSetting("persist.gammaos.nano.radio.url");
    ASSERT_TRUE(tv != nullptr && radio != nullptr);
    EXPECT_STRNE(tv->file, radio->file);
    EXPECT_LE(std::string(tv->file).size(), sl::kPropertyBytes);
    EXPECT_LE(std::string(radio->file).size(), sl::kPropertyBytes);
    EXPECT_EQ(sl::addressSetting("persist.gammaos.nano.iptv"), nullptr);
    // What "This is too long to be saved." goes by.
    EXPECT_EQ(sl::textLimit("persist.gammaos.nano.iptv.url"), 2000u);
    EXPECT_EQ(sl::textLimit("persist.gammaos.nano.system_name"), 91u);
}
