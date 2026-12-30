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

// Linux's PackIns: what of the image's pack-in games a library gets, and Beneath a Steel Sky in ScummVM's list.

#include <gtest/gtest.h>

#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

#include "NanoScummvmList.h"
#include "PackInsFiles.h"
#include "compat_test_util.h"

namespace pk = nanolinux::packins;
using compat_test::readFile;
using compat_test::ScratchDir;
using nanoseam::packins::Work;

namespace {

struct PowerCut {};

const char kList[] = "/data/system/nano_scummvm/org.scummvm.scummvm/scummvm";
const std::string kSky = "ROMs/scummvm/Beneath a Steel Sky";

void makeDirs(const std::string& path) {
    for (size_t at = path.find('/', 1); at != std::string::npos; at = path.find('/', at + 1))
        mkdir(path.substr(0, at).c_str(), 0755);
    mkdir(path.c_str(), 0755);
}

void put(const std::string& path, const std::string& text) {
    makeDirs(path.substr(0, path.find_last_of('/')));
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_NE(f, nullptr) << path;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

bool there(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0;
}

void removeAll(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path.c_str());
        return;
    }
    std::vector<std::string> names;
    if (DIR* d = opendir(path.c_str())) {
        while (dirent* e = readdir(d)) names.push_back(e->d_name);
        closedir(d);
    }
    for (const std::string& n : names)
        if (n != "." && n != "..") removeAll(path + "/" + n);
    rmdir(path.c_str());
}

void walk(const std::string& dir, const std::string& rel, std::map<std::string, std::string>* out) {
    DIR* d = opendir((dir + "/" + rel).c_str());
    if (!d) return;
    while (dirent* e = readdir(d)) {
        const std::string name = e->d_name, at = rel.empty() ? name : rel + "/" + name;
        if (name == "." || name == "..") continue;
        struct stat st;
        if (lstat((dir + "/" + at).c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) walk(dir, at, out);
        else (*out)[at] = readFile(dir + "/" + at);
    }
    closedir(d);
}

void dropTemps(const std::string& dir) {
    std::map<std::string, std::string> files;
    walk(dir, "", &files);
    for (const auto& f : files)
        if (f.first.find(".tmp") != std::string::npos) unlink((dir + "/" + f.first).c_str());
}

std::string item(const std::string& rom, const std::string& media, const std::string& title) {
    std::string s = "{\"rom\": \"" + rom + "\", \"scraper\": \"pack-in\", \"when\": 0, \"box\": \"@GAMES@/ES-DE/downloaded_media/" +
                    media + "\", \"title\": \"" + title + "\", \"desc\": \"About " + title + "\", \"date\": \"1994\"}";
    return s;
}

class PackInsTest : public ::testing::Test {
 protected:
    void SetUp() override {
        const std::string media = source + "/ES-DE/downloaded_media/";
        put(source + "/ROMs/gb/Big2Small.gb", std::string(700000, 'b'));   // more than one piece
        put(source + "/ROMs/gb/Big2Small.gb.license.txt", "GPL");
        put(media + "gb/covers/Big2Small.png", "big cover");
        put(source + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc", "tobu");
        put(source + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc.license.txt", "MIT");
        put(media + "gbc/covers/Tobu Tobu Girl Deluxe.png", "tobu cover");
        put(media + "gbc/screenshots/Tobu Tobu Girl Deluxe.png", "tobu shot");
        put(source + "/ROMs/psp/KleleAtoms/EBOOT.PBP", "eboot");
        put(source + "/ROMs/psp/KleleAtoms/resources.pak", "pak");
        put(source + "/ROMs/psp/KleleAtoms/third-party-licenses/zlib/README", "zlib");
        put(media + "psp/covers/KleleAtoms.png", "atoms");
        put(media + "psp/covers/KleleAtoms/EBOOT.png", "atoms");
        put(source + "/" + kSky + ".scummvm", "sky");
        put(source + "/" + kSky + ".scummvm.license.txt", "readme");
        put(source + "/" + kSky + "/sky.dsk", "dsk");
        put(source + "/" + kSky + "/sky.dnr", "dnr");
        put(source + "/" + kSky + "/LICENSE.txt", "readme");
        put(media + "scummvm/covers/Beneath a Steel Sky.png", "sky cover");
        put(source + "/nano-index.json",
            "{\"version\": 2, \"items\": [" +
                item("@GAMES@/ROMs/gb/Big2Small.gb", "gb/covers/Big2Small.png", "Big2Small") + ", " +
                item("@GAMES@/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc", "gbc/covers/Tobu Tobu Girl Deluxe.png", "Tobu Tobu Girl Deluxe") + ", " +
                item("@GAMES@/ROMs/psp/KleleAtoms/EBOOT.PBP", "psp/covers/KleleAtoms/EBOOT.png", "KleleAtoms") + ", " +
                item("@GAMES@/" + kSky + ".scummvm", "scummvm/covers/Beneath a Steel Sky.png", "Beneath a Steel Sky") + ", " +
                item(std::string(kList) + "/Beneath a Steel Sky.scummvm", "scummvm/covers/Beneath a Steel Sky.png", "Beneath a Steel Sky") +
                "]}");
        makeDirs(drive + "/ES-DE");
        makeDirs(config + "/scummvm");
        makeDirs(data);
    }

    pk::Options options() {
        pk::Options o;
        o.source = source;
        o.drive = drive;
        o.scummvmIni = ini;
        o.scummvmList = kList;
        o.marker = marker;
        o.lockPath = data + "/lock";
        o.room = [this](const std::string&) { return room; };
        o.before = [this](const char* step, const std::string& path) {
            if (cutAt >= 0 && cutAt-- == 0) throw PowerCut();
            // An error of the drive: the file's temporary one is gone when it is to be renamed.
            if (!failing.empty() && std::string(step) == "rename" && path.find(failing) != std::string::npos)
                dropTemps(path.substr(0, path.find_last_of('/')));
        };
        return o;
    }

    // One start of the home: the games, then their rows in the lists.
    std::vector<std::string> start() {
        const Work w = pk::bringGames(options());
        std::vector<std::string> roms;
        for (const auto& r : w.rows) roms.push_back(r.rom);
        if (!w.rows.empty()) pk::rowsListed(options());
        return roms;
    }

    std::map<std::string, std::string> tree(const std::string& root, const std::string& rel) {
        std::map<std::string, std::string> out;
        walk(root, rel, &out);
        return out;
    }
    std::string record() { return readFile(drive + "/ES-DE/nano/pack-ins.txt"); }

    ScratchDir dir;
    const std::string source = dir.path() + "/pack", drive = dir.path() + "/storage/8EF2-CC49",
                      config = dir.path() + "/config", data = dir.path() + "/data",
                      ini = config + "/scummvm/scummvm.ini", marker = data + "/pack-in-sky";
    uint64_t room = (uint64_t)10 << 30;
    int cutAt = -1;
    std::string failing;   // a file whose path has this cannot be written
};

// A drive the first start has just filled: nothing is copied, every game gets its row once.
TEST_F(PackInsTest, FreshDriveOnlyGetsItsRows) {
    for (const char* top : {"ROMs", "ES-DE"})
        for (const auto& f : tree(source, top)) put(drive + "/" + f.first, f.second);
    const Work w = pk::bringGames(options());
    EXPECT_FALSE(w.rescan);
    ASSERT_EQ(4u, w.rows.size());
    EXPECT_EQ(drive + "/ROMs/gb/Big2Small.gb", w.rows[0].rom);
    EXPECT_EQ(drive + "/ES-DE/downloaded_media/gb/covers/Big2Small.png", w.rows[0].box);
    EXPECT_EQ("About Big2Small", w.rows[0].synopsis);
    // ScummVM's game under the name Nano lists it by.
    EXPECT_EQ(std::string(kList) + "/Beneath a Steel Sky.scummvm", w.rows[3].rom);
    // Owed until they are in the lists, then never again.
    EXPECT_EQ(4u, pk::bringGames(options()).rows.size());
    pk::rowsListed(options());
    EXPECT_TRUE(pk::bringGames(options()).rows.empty());
}

// The owner's ARC-D: a kept library with the last image's games gets the two this one brings.
TEST_F(PackInsTest, KeptLibraryGetsTheGamesItNeverHad) {
    put(drive + "/ROMs/gb/Big2Small.gb", "the player's own file");
    put(drive + "/ES-DE/downloaded_media/gb/covers/Big2Small.jpg", "a scraped cover");
    put(drive + "/ROMs/gbc/Wario Land 3.gbc", "wario");
    const Work w = pk::bringGames(options());
    EXPECT_TRUE(w.rescan);
    EXPECT_EQ(4u, w.rows.size());
    // Whole, with everything that belongs to them.
    auto want = tree(source, "ROMs");
    want["ROMs/gb/Big2Small.gb"] = "the player's own file";   // never written over
    want["ROMs/gbc/Wario Land 3.gbc"] = "wario";
    want.erase("ROMs/gb/Big2Small.gb.license.txt");           // a game that was there: its pictures only
    EXPECT_EQ(want, tree(drive, "ROMs"));
    // The scraped cover stays the only one, and is the one listed.
    EXPECT_FALSE(there(drive + "/ES-DE/downloaded_media/gb/covers/Big2Small.png"));
    EXPECT_EQ(drive + "/ES-DE/downloaded_media/gb/covers/Big2Small.jpg", w.rows[0].box);
    EXPECT_EQ("tobu shot", readFile(drive + "/ES-DE/downloaded_media/gbc/screenshots/Tobu Tobu Girl Deluxe.png"));
    EXPECT_EQ("atoms", readFile(drive + "/ES-DE/downloaded_media/psp/covers/KleleAtoms/EBOOT.png"));
}

TEST_F(PackInsTest, DeletedGameStaysAway) {
    EXPECT_EQ(4u, start().size());
    ASSERT_EQ(0, unlink((drive + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc").c_str()));
    ASSERT_EQ(0, unlink((drive + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc.license.txt").c_str()));
    ASSERT_EQ(0, unlink((drive + "/ES-DE/downloaded_media/gbc/covers/Tobu Tobu Girl Deluxe.png").c_str()));
    EXPECT_TRUE(start().empty());
    EXPECT_FALSE(there(drive + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc"));
    EXPECT_FALSE(there(drive + "/ES-DE/downloaded_media/gbc/covers/Tobu Tobu Girl Deluxe.png"));
}

// Before there was a record: Nano's Delete Game leaves the license file, or the pictures.
TEST_F(PackInsTest, GameDeletedBeforeTheRecordStaysAway) {
    put(drive + "/ROMs/gb/Big2Small.gb.license.txt", "GPL");
    put(drive + "/ES-DE/downloaded_media/gbc/covers/Tobu Tobu Girl Deluxe.png", "tobu cover");
    EXPECT_EQ(2u, start().size());
    EXPECT_FALSE(there(drive + "/ROMs/gb/Big2Small.gb"));
    EXPECT_FALSE(there(drive + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc"));
    EXPECT_NE(std::string::npos, record().find("ok gb/Big2Small.gb\n"));
}

// A later image's game: only it is new.
TEST_F(PackInsTest, LaterImageBringsItsOwnGameOnly) {
    EXPECT_EQ(4u, start().size());
    ASSERT_EQ(0, unlink((drive + "/ROMs/gb/Big2Small.gb").c_str()));
    put(source + "/ROMs/nes/Lala.nes", "lala");
    std::string index = readFile(source + "/nano-index.json");
    index.insert(index.rfind(']'), ", " + item("@GAMES@/ROMs/nes/Lala.nes", "nes/covers/Lala.png", "Lala"));
    put(source + "/nano-index.json", index);
    EXPECT_EQ((std::vector<std::string>{drive + "/ROMs/nes/Lala.nes"}), start());
    EXPECT_EQ("lala", readFile(drive + "/ROMs/nes/Lala.nes"));
    EXPECT_FALSE(there(drive + "/ROMs/gb/Big2Small.gb"));
}

TEST_F(PackInsTest, NoRoomTriesAgainLater) {
    room = ((uint64_t)256 << 20) + 100000;   // room for all but the 700000 bytes of Big2Small
    EXPECT_EQ(3u, start().size());
    EXPECT_FALSE(there(drive + "/ROMs/gb/Big2Small.gb"));
    EXPECT_FALSE(there(drive + "/ROMs/gb/Big2Small.gb.license.txt"));
    EXPECT_EQ(std::string::npos, record().find("Big2Small"));
    room = (uint64_t)10 << 30;
    EXPECT_EQ(1u, start().size());
    EXPECT_TRUE(there(drive + "/ROMs/gb/Big2Small.gb"));
}

// A kept library's game, with too little room for its pictures: it is listed without them, and they come,
// and are listed, when there is room.
TEST_F(PackInsTest, NoRoomForPicturesTriesAgainLater) {
    put(drive + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc", "tobu");
    room = (uint64_t)256 << 20;
    Work w = pk::bringGames(options());
    ASSERT_EQ(1u, w.rows.size());
    EXPECT_EQ("", w.rows[0].box);
    pk::rowsListed(options());
    EXPECT_NE(std::string::npos, record().find("art gbc/Tobu Tobu Girl Deluxe.gbc\n"));
    EXPECT_TRUE(start().empty());   // still no room: its row is not given at every start
    room = (uint64_t)10 << 30;
    w = pk::bringGames(options());
    ASSERT_EQ(4u, w.rows.size());
    EXPECT_EQ(drive + "/ES-DE/downloaded_media/gbc/covers/Tobu Tobu Girl Deluxe.png", w.rows[1].box);
    EXPECT_EQ("tobu shot", readFile(drive + "/ES-DE/downloaded_media/gbc/screenshots/Tobu Tobu Girl Deluxe.png"));
    pk::rowsListed(options());
    EXPECT_NE(std::string::npos, record().find("ok gbc/Tobu Tobu Girl Deluxe.gbc\n"));
    EXPECT_TRUE(start().empty());
}

// One picture that fails takes neither the others nor, for a new game, the game with it.
TEST_F(PackInsTest, FailedPictureTriesAgainLater) {
    put(drive + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc", "tobu");
    failing = "/covers/";
    EXPECT_EQ(4u, start().size());
    EXPECT_EQ(tree(source, "ROMs/gb"), tree(drive, "ROMs/gb"));
    EXPECT_TRUE(there(drive + "/ES-DE/downloaded_media/gbc/screenshots/Tobu Tobu Girl Deluxe.png"));
    EXPECT_EQ(std::string::npos, record().find("\nok "));
    EXPECT_TRUE(start().empty());
    failing.clear();
    EXPECT_EQ(4u, start().size());
    EXPECT_EQ(tree(source, "ES-DE/downloaded_media"), tree(drive, "ES-DE/downloaded_media"));
    EXPECT_TRUE(start().empty());
    EXPECT_EQ(std::string::npos, record().find("\nart "));
}

// The player scraped the picture meanwhile, or deleted the game: nothing is copied over that.
TEST_F(PackInsTest, OwedPicturesFollowThePlayer) {
    failing = "/covers/";
    EXPECT_EQ(4u, start().size());
    failing.clear();
    put(drive + "/ES-DE/downloaded_media/gb/covers/Big2Small.jpg", "a scraped cover");
    ASSERT_EQ(0, unlink((drive + "/ROMs/psp/KleleAtoms/EBOOT.PBP").c_str()));
    EXPECT_EQ(3u, start().size());
    EXPECT_FALSE(there(drive + "/ES-DE/downloaded_media/gb/covers/Big2Small.png"));
    EXPECT_FALSE(there(drive + "/ES-DE/downloaded_media/psp/covers/KleleAtoms.png"));
    EXPECT_NE(std::string::npos, record().find("ok psp/KleleAtoms/EBOOT.PBP\n"));
    EXPECT_TRUE(start().empty());
}

// A file of the game that fails keeps the game's own file back: a scan never lists half a game.
TEST_F(PackInsTest, FailedGameFileHoldsTheGameBack) {
    failing = "resources.pak";
    EXPECT_EQ(3u, start().size());
    EXPECT_FALSE(there(drive + "/ROMs/psp/KleleAtoms/EBOOT.PBP"));
    failing.clear();
    EXPECT_EQ((std::vector<std::string>{drive + "/ROMs/psp/KleleAtoms/EBOOT.PBP"}), start());
    EXPECT_EQ(tree(source, "ROMs"), tree(drive, "ROMs"));
}

// The power goes at each step in turn: every file is whole or missing, and the next start ends the job.
TEST_F(PackInsTest, PowerCutAtEveryStep) {
    // A game of its own files and one in a folder: each step syncs, which a busy disk takes its time for.
    for (const char* gone : {"/ROMs/gbc", "/ROMs/scummvm", "/ES-DE/downloaded_media/gbc", "/ES-DE/downloaded_media/scummvm"})
        removeAll(source + gone);
    put(source + "/nano-index.json",
        "{\"items\": [" + item("@GAMES@/ROMs/gb/Big2Small.gb", "gb/covers/Big2Small.png", "Big2Small") + ", " +
            item("@GAMES@/ROMs/psp/KleleAtoms/EBOOT.PBP", "psp/covers/KleleAtoms/EBOOT.png", "KleleAtoms") + "]}");
    int cuts = 0;
    for (;; cuts++) {
        ASSERT_LT(cuts, 200);
        removeAll(drive);
        makeDirs(drive + "/ES-DE");
        cutAt = cuts;
        bool cut = false;
        try {
            (void)start();
        } catch (const PowerCut&) {
            cut = true;
        }
        cutAt = -1;
        const auto want = tree(source, "ROMs");
        for (const auto& f : tree(drive, "ROMs")) {
            if (f.first.find("/.") != std::string::npos) continue;   // a copy that was under way
            EXPECT_EQ(want.at(f.first), f.second) << f.first << " after a cut at step " << cuts;
        }
        (void)start();
        EXPECT_EQ(want, tree(drive, "ROMs")) << "cut at step " << cuts;   // no temporary file either
        EXPECT_EQ(tree(source, "ES-DE/downloaded_media"), tree(drive, "ES-DE/downloaded_media")) << cuts;
        EXPECT_TRUE(start().empty()) << cuts;
        if (!cut) break;
    }
    EXPECT_GT(cuts, 15);
}

// The same for a library that has the games and lacks their pictures.
TEST_F(PackInsTest, PowerCutAtEveryStepOfTheKeptGamesPictures) {
    int cuts = 0;
    for (;; cuts++) {
        ASSERT_LT(cuts, 200);
        removeAll(drive);
        makeDirs(drive + "/ES-DE");
        for (const auto& f : tree(source, "ROMs")) put(drive + "/" + f.first, f.second);
        cutAt = cuts;
        bool cut = false;
        try {
            (void)start();
        } catch (const PowerCut&) {
            cut = true;
        }
        cutAt = -1;
        (void)start();
        EXPECT_EQ(tree(source, "ES-DE/downloaded_media"), tree(drive, "ES-DE/downloaded_media")) << cuts;
        EXPECT_TRUE(start().empty()) << cuts;
        if (!cut) break;
    }
    EXPECT_GT(cuts, 10);
}

// What a cut left of a copy fills the drive: it goes before the room is asked for, and so does the record's.
TEST_F(PackInsTest, LeftoversGoWithoutRoom) {
    put(drive + "/ROMs/gb/.Big2Small.gb.123-4.tmp", "half");
    put(drive + "/ROMs/gb/.other.gb.123-4.tmp", "not ours");
    put(drive + "/ES-DE/nano/pack-ins.txt", "new gb/Big2Small.gb\n");
    put(drive + "/ES-DE/nano/.pack-ins.txt.123-5.tmp", "half");
    room = (uint64_t)256 << 20;
    EXPECT_TRUE(start().empty());
    EXPECT_FALSE(there(drive + "/ROMs/gb/.Big2Small.gb.123-4.tmp"));
    EXPECT_TRUE(there(drive + "/ROMs/gb/.other.gb.123-4.tmp"));
    room = (uint64_t)10 << 30;
    EXPECT_EQ(4u, start().size());
    EXPECT_FALSE(there(drive + "/ES-DE/nano/.pack-ins.txt.123-5.tmp"));
}

// A game starts, so the home ends: the piece under way is dropped, and the next start goes on.
TEST_F(PackInsTest, StopsBetweenTwoPieces) {
    pk::Options o = options();
    int asked = 0;
    o.stop = [&asked] { return ++asked > 3; };
    EXPECT_FALSE(pk::bringGames(o).rescan);
    for (const auto& f : tree(drive, "")) EXPECT_EQ(std::string::npos, f.first.find(".tmp")) << f.first;
    EXPECT_EQ(4u, start().size());
    EXPECT_EQ(tree(source, "ROMs"), tree(drive, "ROMs"));
}

// A system whose programs are on the games drive: the index is there, its games were in the image's bundle.
// Nothing is written for a game the drive lacks, and a later system that has the files brings all of them.
TEST_F(PackInsTest, IndexWithoutFilesPromisesNothing) {
    for (const char* top : {"/ROMs", "/ES-DE"}) ASSERT_EQ(0, rename((source + top).c_str(), (data + top).c_str()));
    const auto before = tree(drive, "");
    for (int i = 0; i < 2; i++) {
        const Work w = pk::bringGames(options());
        EXPECT_FALSE(w.rescan);
        EXPECT_TRUE(w.rows.empty());
        EXPECT_EQ(before, tree(drive, ""));      // no record
        EXPECT_FALSE(there(drive + "/ROMs"));    // and no folder
    }
    for (const char* top : {"/ROMs", "/ES-DE"}) ASSERT_EQ(0, rename((data + top).c_str(), (source + top).c_str()));
    EXPECT_EQ(4u, start().size());
    EXPECT_EQ(tree(source, "ROMs"), tree(drive, "ROMs"));
}

// The same system, and a library that has Beneath a Steel Sky without the art that is new, one game half copied
// by an earlier system, and one the player deleted: the row comes once, the pictures stay owed.
TEST_F(PackInsTest, IndexWithoutFilesKeepsTheArtOwed) {
    for (const auto& f : tree(source, "ROMs/scummvm")) put(drive + "/" + f.first, f.second);
    put(drive + "/ROMs/gb/Big2Small.gb.license.txt", "GPL");
    put(drive + "/ES-DE/nano/pack-ins.txt", "new psp/KleleAtoms/EBOOT.PBP\n");
    for (const char* top : {"/ROMs", "/ES-DE"}) ASSERT_EQ(0, rename((source + top).c_str(), (data + top).c_str()));
    const Work w = pk::bringGames(options());
    ASSERT_EQ(1u, w.rows.size());
    EXPECT_EQ(std::string(kList) + "/Beneath a Steel Sky.scummvm", w.rows[0].rom);
    EXPECT_EQ("", w.rows[0].box);
    pk::rowsListed(options());
    const std::string owed = record();
    EXPECT_NE(std::string::npos, owed.find("art scummvm/Beneath a Steel Sky.scummvm\n"));
    EXPECT_NE(std::string::npos, owed.find("new psp/KleleAtoms/EBOOT.PBP\n"));
    EXPECT_NE(std::string::npos, owed.find("ok gb/Big2Small.gb\n"));
    EXPECT_EQ(std::string::npos, owed.find("Tobu"));
    EXPECT_TRUE(start().empty());   // not at every start
    EXPECT_EQ(owed, record());
    EXPECT_FALSE(there(drive + "/ROMs/psp"));
    EXPECT_TRUE(pk::listSky(options()));   // it needs the drive's files alone
    for (const char* top : {"/ROMs", "/ES-DE"}) ASSERT_EQ(0, rename((data + top).c_str(), (source + top).c_str()));
    EXPECT_EQ(3u, start().size());
    EXPECT_EQ("sky cover", readFile(drive + "/ES-DE/downloaded_media/scummvm/covers/Beneath a Steel Sky.png"));
    EXPECT_EQ(tree(source, "ROMs/psp"), tree(drive, "ROMs/psp"));
    EXPECT_TRUE(there(drive + "/ROMs/gbc/Tobu Tobu Girl Deluxe.gbc"));
    EXPECT_FALSE(there(drive + "/ROMs/gb/Big2Small.gb"));
    EXPECT_EQ(std::string::npos, record().find("\nart "));
    EXPECT_TRUE(start().empty());
}

TEST_F(PackInsTest, UnreadableRecordCopiesNothing) {
    makeDirs(drive + "/ES-DE/nano/pack-ins.txt");   // a folder in its place
    EXPECT_TRUE(start().empty());
    EXPECT_TRUE(tree(drive, "ROMs").empty());
}

TEST_F(PackInsTest, NoLibraryNoWork) {
    ASSERT_EQ(0, rmdir((drive + "/ES-DE").c_str()));
    EXPECT_TRUE(start().empty());
    EXPECT_FALSE(there(drive + "/ES-DE"));
}

// ---- ScummVM ----

TEST_F(PackInsTest, NewSettingsPartitionGetsTheGame) {
    EXPECT_FALSE(pk::listSky(options()));   // no files on the drive yet
    EXPECT_FALSE(there(ini));
    (void)start();
    EXPECT_TRUE(pk::listSky(options()));
    EXPECT_EQ("[scummvm]\nversioninfo = 2026.3.0\n[sky]\ndescription = Beneath a Steel Sky (CD/DOS/English)\n"
              "engineid = sky\ngameid = sky\nextra = CD\nlanguage = en\nplatform = pc\npath = " + drive + "/" + kSky + "\n",
              readFile(ini));
    // As Nano's list reads it, whole, under the name its art has.
    const auto games = android::nanoscummvm::parseGames(readFile(ini));
    ASSERT_EQ(1u, games.size());
    EXPECT_EQ("sky", games[0].target);
    EXPECT_TRUE(android::nanoscummvm::iniComplete(readFile(ini)));
    EXPECT_EQ("Beneath a Steel Sky.scummvm", android::nanoscummvm::fileNames(games)[0]);
    EXPECT_FALSE(pk::listSky(options()));
}

// The lists' ES-DE folder is on another card (Move ES-DE to microSD): the game's files are on the drive all
// the same, so ScummVM lists it, while no game is copied and no row given.
TEST_F(PackInsTest, EsdeFolderOnAnotherCard) {
    for (const auto& f : tree(source, "ROMs/scummvm")) put(drive + "/" + f.first, f.second);
    const auto before = tree(drive, "");
    const Work w = pk::bring(options(), dir.path() + "/storage/1234-ABCD/ES-DE", nullptr);
    EXPECT_TRUE(w.rescan);
    EXPECT_TRUE(w.rows.empty());
    EXPECT_EQ(before, tree(drive, ""));
    EXPECT_NE(std::string::npos, readFile(ini).find("path = " + drive + "/" + kSky + "\n"));
}

// The seam's whole work on the drive's own library: the games first, so the list has the one just copied.
TEST_F(PackInsTest, BringDoesBoth) {
    const std::string store = drive + "/ES-DE";
    EXPECT_EQ(4u, pk::bring(options(), store, [] { return true; }).rows.size());
    EXPECT_FALSE(there(ini));   // ScummVM runs
    pk::Options o = options();
    o.stop = [] { return true; };
    (void)pk::bring(o, store, nullptr);
    EXPECT_FALSE(there(ini));
    EXPECT_TRUE(pk::bring(options(), store, [] { return false; }).rescan);
    EXPECT_TRUE(there(ini));
    o = options();
    o.drive.clear();   // the drive is not in
    EXPECT_TRUE(pk::bring(o, "/ES-DE", nullptr).rows.empty());
}

TEST_F(PackInsTest, KeepsWhatThePlayerHas) {
    (void)start();
    const std::string have = "[scummvm]\nversioninfo=2.9.0\ngfx_mode=opengl\n\n[monkey]\ngameid=monkey\npath=/storage/x/Monkey\n";
    put(ini, have);
    EXPECT_TRUE(pk::listSky(options()));
    EXPECT_EQ(0u, readFile(ini).find(have));
    EXPECT_EQ(2u, android::nanoscummvm::parseGames(readFile(ini)).size());
}

TEST_F(PackInsTest, RemovedInScummvmStaysRemoved) {
    (void)start();
    ASSERT_TRUE(pk::listSky(options()));
    put(ini, "[scummvm]\nversioninfo=2026.3.0\n");
    EXPECT_FALSE(pk::listSky(options()));
    EXPECT_EQ("[scummvm]\nversioninfo=2026.3.0\n", readFile(ini));
    // The settings partition is new: neither file is there.
    ASSERT_EQ(0, unlink(ini.c_str()));
    ASSERT_EQ(0, unlink(marker.c_str()));
    EXPECT_TRUE(pk::listSky(options()));
}

TEST_F(PackInsTest, ThePlayersOwnEntryIsLeftAlone) {
    (void)start();
    for (const std::string own : {"[scummvm]\n\n[bass]\ngameid=sky\npath=/storage/x/bass\n",
                                  "[scummvm]\n\n[Sky]\ngameid=sky\npath=/storage/gone/sky\n"}) {
        put(ini, own);
        unlink(marker.c_str());
        EXPECT_FALSE(pk::listSky(options()));
        EXPECT_FALSE(pk::listSky(options()));
        EXPECT_EQ(own, readFile(ini));
    }
}

// The drive was replaced (another serial), the settings kept.
TEST_F(PackInsTest, ThePathFollowsTheDrive) {
    (void)start();
    ASSERT_TRUE(pk::listSky(options()));
    // ScummVM has written the file since, with its own settings of the game.
    put(ini, readFile(ini) + "music_volume=200\n");
    pk::Options o = options();
    o.drive = dir.path() + "/storage/1234-ABCD";
    makeDirs(o.drive + "/ES-DE");
    (void)pk::bringGames(o);
    EXPECT_FALSE(pk::listSky(o));   // both drives are in: the entry works
    removeAll(drive);
    EXPECT_TRUE(pk::listSky(o));
    const std::string now = readFile(ini);
    EXPECT_NE(std::string::npos, now.find("\npath = " + o.drive + "/" + kSky + "\n"));
    EXPECT_EQ(std::string::npos, now.find("8EF2-CC49"));
    EXPECT_NE(std::string::npos, now.find("music_volume=200"));
    EXPECT_FALSE(pk::listSky(o));
}

TEST_F(PackInsTest, CutBetweenTheListAndItsMark) {
    (void)start();
    cutAt = 1;
    bool cut = false;
    try {
        (void)pk::listSky(options());
    } catch (const PowerCut&) {
        cut = true;
    }
    EXPECT_TRUE(cut);
    cutAt = -1;
    EXPECT_FALSE(there(marker));
    const std::string written = readFile(ini);
    EXPECT_FALSE(pk::listSky(options()));
    EXPECT_EQ(written, readFile(ini));
    EXPECT_EQ(drive + "/" + kSky + "\n", readFile(marker));
}

}  // namespace
