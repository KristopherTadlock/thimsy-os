// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The Thimsy OS Project
//
// What a scrape may fetch, and which files count as a game's picture (NanoScrapeFetch.h).

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "NanoScrapeFetch.h"
#include "nano_test_util.h"

using namespace nanoscrapefetch;

namespace {

bool isPublic(const char* ip) {
    if (strchr(ip, ':')) {
        struct sockaddr_in6 a;
        memset(&a, 0, sizeof(a));
        a.sin6_family = AF_INET6;
        EXPECT_EQ(1, inet_pton(AF_INET6, ip, &a.sin6_addr)) << ip;
        return publicAddress(AF_INET6, &a);
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    EXPECT_EQ(1, inet_pton(AF_INET, ip, &a.sin_addr)) << ip;
    return publicAddress(AF_INET, &a);
}

void put(const std::string& path, const std::string& bytes) {
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_NE(nullptr, f) << path;
    EXPECT_EQ(bytes.size(), fwrite(bytes.data(), 1, bytes.size(), f));
    fclose(f);
}

const std::string kPng("\x89PNG\r\n\x1A\n....", 12);

}  // namespace

TEST(ScrapeFetch, AnAddressWithALoginIsAskedForEncrypted) {
    EXPECT_EQ("https://s.example/m.php?devid=a&devpassword=b", fetchUrl("http://s.example/m.php?devid=a&devpassword=b"));
    EXPECT_EQ("https://s.example/m.php?ssPassword=b", fetchUrl("HTTP://s.example/m.php?ssPassword=b"));
    EXPECT_EQ("http://cdn.example/a.jpg", fetchUrl("http://cdn.example/a.jpg"));   // nothing to hide: as it is
    EXPECT_EQ("https://cdn.example/a.jpg", fetchUrl("https://cdn.example/a.jpg"));
    EXPECT_TRUE(carriesLogin("https://api.example/?apikey=x"));
    EXPECT_FALSE(carriesLogin("https://cdn.example/password.jpg"));
}

TEST(ScrapeFetch, OnlyTheWebIsAskedForAFile) {
    for (const char* url : {"file:///data/system/users/0.xml", "ftp://h/a", "//h/a", "http:/h", "", "httpsx://h"})
        EXPECT_EQ("", fetchUrl(url)) << url;
}

TEST(ScrapeFetch, NoAnswerLeadsIntoTheHomeNetwork) {
    for (const char* ip : {"127.0.0.1", "0.0.0.0", "10.1.2.3", "172.16.0.1", "172.31.255.255", "192.168.1.1",
                           "169.254.169.254", "224.0.0.1", "255.255.255.255", "::", "::1", "fe80::1", "fc00::1",
                           "fd12::1", "ff02::1", "::ffff:192.168.1.1"})
        EXPECT_FALSE(isPublic(ip)) << ip;
    for (const char* ip : {"8.8.8.8", "172.15.0.1", "172.32.0.1", "192.167.1.1", "169.253.0.1", "100.64.0.1",
                           "198.18.0.1", "2606:4700::1111", "64:ff9b::808:808", "::ffff:8.8.8.8"})
        EXPECT_TRUE(isPublic(ip)) << ip;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    EXPECT_FALSE(publicAddress(AF_UNIX, &a));
}

TEST(ScrapeFetch, ANameWithoutAPictureInItIsNoPicture) {
    const std::string dir = nanotest::makeTempDir("scrapefetch");
    put(dir + "/good.png", kPng);
    put(dir + "/empty.png", "");
    put(dir + "/page.png", "<html>404 Not Found</html>");
    ASSERT_EQ(0, mkdir((dir + "/folder.png").c_str(), 0755));
    ASSERT_EQ(0, mkfifo((dir + "/pipe.png").c_str(), 0600));
    EXPECT_TRUE(pictureThere(dir + "/good.png"));
    for (const char* n : {"/empty.png", "/page.png", "/folder.png", "/pipe.png", "/none.png"})
        EXPECT_FALSE(pictureThere(dir + n)) << n;
    // A manual or a video only has to be a file with something in it.
    EXPECT_TRUE(fileThere(dir + "/page.png"));
    for (const char* n : {"/empty.png", "/folder.png", "/pipe.png", "/none.png"}) EXPECT_FALSE(fileThere(dir + n)) << n;
    for (const char* n : {"/good.png", "/empty.png", "/page.png", "/pipe.png"}) unlink((dir + n).c_str());
    rmdir((dir + "/folder.png").c_str());
    rmdir(dir.c_str());
}

TEST(ScrapeFetch, ThePicturesNanoCanDraw) {
    auto head = [](const std::string& s) {
        return isPictureHead(reinterpret_cast<const unsigned char*>(s.data()), s.size());
    };
    EXPECT_TRUE(head(kPng));
    EXPECT_TRUE(head("\xFF\xD8\xFF\xE0"));
    EXPECT_TRUE(head("GIF89a"));
    EXPECT_TRUE(head("BM.."));
    EXPECT_TRUE(head("RIFF....WEBP"));
    EXPECT_FALSE(head("RIFF....WAVE"));
    EXPECT_FALSE(head("RIFF....WEB"));
    EXPECT_FALSE(head("BM"));
}

TEST(ScrapeFetch, WhereNothingCanBeSavedNoGameIsLookedUp) {
    const std::string dir = nanotest::makeTempDir("scrapeplace");
    ASSERT_FALSE(dir.empty());
    const auto noRoot = [](const std::string&) { return false; };
    const auto everyRoot = [](const std::string&) { return true; };
    const std::string cover = dir + "/covers/game.png";   // its folder is made with the first cover
    EXPECT_EQ(Place::Ok, placeFor(cover, 1, noRoot));
    EXPECT_EQ(Place::Full, placeFor(cover, UINT64_MAX, noRoot));
    EXPECT_EQ(Place::Away, placeFor(cover, 1, everyRoot));             // the card's own folder is gone
    EXPECT_EQ(Place::Ok, placeFor(dir + "/game.png", 1, everyRoot));   // it is there
    rmdir(dir.c_str());
}

TEST(ScrapeFetch, AShareThatTellsNoSizeIsNotFull) {
    struct statvfs v;
    memset(&v, 0, sizeof(v));
    EXPECT_FALSE(tooFull(v, kPictureRoom));
    v.f_blocks = 1000;
    v.f_frsize = 4096;
    EXPECT_TRUE(tooFull(v, kPictureRoom));
    v.f_bavail = kPictureRoom / 4096;
    EXPECT_FALSE(tooFull(v, kPictureRoom));
}

TEST(ScrapeFetch, WhichAnswersRefuseTheAccount) {
    for (const char* a : {"Votre quota de scrape est d\xC3\xA9pass\xC3\xA9 pour aujourd'hui !",
                          "Faite du tri dans vos fichiers roms et repassez demain !",
                          "Erreur de login : V\xC3\xA9rifier vos identifiants d\xC3\xA9veloppeur !"})
        EXPECT_TRUE(accountRefused(a)) << a;
    // One game's request, or something that passes by itself: the next game is asked for.
    for (const char* a : {"", "Erreur : Rom/Iso/Dossier non trouv\xC3\xA9""e !", "API ferm\xC3\xA9",
                          "Le nombre de threads autoris\xC3\xA9 est atteint", "<html>502 Bad Gateway</html>"})
        EXPECT_FALSE(accountRefused(a)) << a;
}
