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

// NanoM3u.h and NanoM3uFile.h: the player's changes to a music playlist, written into its .m3u file.

#include <gtest/gtest.h>

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "NanoM3u.h"
#include "NanoM3uFile.h"
#include "nano_test_fs.h"

using android::nanom3u::Edit;
using android::nanom3u::layOver;
using android::nanom3u::mergeScan;
using android::nanom3u::modeWithout;
using android::nanom3u::Playlist;
using android::nanom3u::removeFile;
using android::nanom3u::settle;
using android::nanom3u::Written;
using android::nanom3u::fileNameFor;
using android::nanom3u::giveFile;
using android::nanom3u::inCardFolder;
using android::nanom3u::moveToFolder;

namespace {

const char* const kCard = "/storage/1234-ABCD/Music/";
const char* const kList = "/storage/1234-ABCD/Music/mix.m3u";

Edit add(const std::string& file) {
    Edit e;
    e.file = file;
    return e;
}
Edit removed(const std::string& file) {
    Edit e;
    e.kind = Edit::Kind::Remove;
    e.file = file;
    return e;
}
// dir -1: file goes before other; 1: after it.
Edit moved(const std::string& file, const std::string& other, int dir) {
    Edit e;
    e.kind = Edit::Kind::Move;
    e.file = file;
    e.other = other;
    e.dir = dir;
    return e;
}

std::string after(const std::string& text, const std::vector<Edit>& edits) {
    Playlist list(text, kList);
    for (const Edit& e : edits) EXPECT_TRUE(list.apply(e)) << e.file;
    return list.text();
}
std::string song(const char* name) { return std::string(kCard) + name; }

// writeEdits, for changes the file can hold all of.
int writeEdits(const std::string& path, const std::vector<Edit>& edits,
               const std::function<void()>& beforeCheck = nullptr) {
    std::vector<Edit> left;
    const int err = android::nanom3u::writeEdits(path, edits, &left, beforeCheck);
    EXPECT_TRUE(left.empty());
    return err;
}
// The changes with their numbers, from `first` on.
std::vector<Edit> numbered(uint64_t first, std::vector<Edit> edits) {
    for (Edit& e : edits) e.seq = first++;
    return edits;
}
std::vector<uint64_t> numbersOf(const std::vector<Edit>& edits) {
    std::vector<uint64_t> out;
    for (const Edit& e : edits) out.push_back(e.seq);
    return out;
}

std::string slurp(const std::string& path) {
    std::string s;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return "<none>";
    int c;
    while ((c = fgetc(f)) != EOF) s.push_back((char)c);
    fclose(f);
    return s;
}
void put(const std::string& path, const std::string& text) {
    FILE* f = fopen(path.c_str(), "wb");
    ASSERT_NE(nullptr, f);
    EXPECT_EQ(text.size(), fwrite(text.data(), 1, text.size(), f));
    fclose(f);
}
int filesIn(const std::string& dir) {
    int n = 0;
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) if (e->d_name[0] != '.' || e->d_name[1] > '.') n++;
        closedir(d);
    }
    return n;
}

// NanoMenu::MusicPlaylist, as far as a scan's results go.
struct List {
    std::string name;
    std::string m3uPath;
    std::vector<std::string> files;
    std::vector<Edit> unsaved;
    uint64_t editSeq = 0;
    bool saveFailed = false, saveTold = false;
};
List listOf(const std::string& m3u, const std::vector<std::string>& files, uint64_t editSeq = 0) {
    List l;
    l.m3uPath = m3u;
    l.files = files;
    l.editSeq = editSeq;
    return l;
}
std::vector<std::string> pathsOf(const std::vector<List>& lists) {
    std::vector<std::string> out;
    for (const List& l : lists) out.push_back(l.m3uPath);
    return out;
}

}  // namespace

TEST(M3u, EntriesAreFullPathsAsTheLibraryNamesThem) {
    const Playlist list("\xEF\xBB\xBF" "a.mp3\r\n# a note\r\n\r\n./b.mp3\nRock\\c.mp3\n../Other/d.mp3\n"
                        "/storage/emulated/0/Music/e.mp3\nhttp://radio.example/f.mp3\n  g.mp3  ", kList);
    const std::vector<std::string> want = {
        song("a.mp3"), song("b.mp3"), song("Rock/c.mp3"), "/storage/1234-ABCD/Other/d.mp3",
        "/storage/emulated/0/Music/e.mp3", "http://radio.example/f.mp3", song("g.mp3")};
    EXPECT_EQ(want, list.entries());
}

TEST(M3u, AFileWithNoChangeStaysAsItIs) {
    for (const char* text : {"", "a.mp3", "a.mp3\n", "\xEF\xBB\xBF#EXTM3U\r\na.mp3\nb.mp3\r\n\r\n", "\n\n#x"})
        EXPECT_EQ(*text ? std::string(text) : std::string("#EXTM3U\n"), after(text, {})) << text;
}

TEST(M3u, ASongIsRemovedWithTheLinesAboutItOnly) {
    EXPECT_EQ("#EXTM3U\r\n# my list\r\n#EXTINF:2,B\r\nb.mp3\r\nmissing.mp3\r\n",
              after("#EXTM3U\r\n#EXTINF:1,A\r\n# my list\r\na.mp3\r\n#EXTINF:2,B\r\nb.mp3\r\nmissing.mp3\r\n",
                    {removed(song("a.mp3"))}));
    // Listed twice: both go. One that is not there is no failure.
    EXPECT_EQ("b.mp3\n", after("a.mp3\nb.mp3\n./a.mp3\n", {removed(song("a.mp3")), removed(song("z.mp3"))}));
    // The last line had no line end, and the new last one has none.
    EXPECT_EQ("a.mp3", after("a.mp3\nb.mp3", {removed(song("b.mp3"))}));
}

TEST(M3u, TheLastSongRemovedLeavesAPlaylist) {
    EXPECT_EQ("#EXTM3U\r\n", after("a.mp3\r\n", {removed(song("a.mp3"))}));
}

TEST(M3u, ASongIsAddedTheWayTheFileWritesItsOwn) {
    EXPECT_EQ("#EXTM3U\na.mp3\nRock/b.mp3\n", after("#EXTM3U\na.mp3\n", {add(song("Rock/b.mp3"))}));
    EXPECT_EQ("a.mp3\r\nb.mp3\r\nc.mp3", after("a.mp3\r\nb.mp3", {add(song("c.mp3"))}));
    EXPECT_EQ("Pop\\a.mp3\nRock\\b.mp3\n", after("Pop\\a.mp3\n", {add(song("Rock/b.mp3"))}));
    EXPECT_EQ("/storage/1234-ABCD/Music/a.mp3\n/storage/1234-ABCD/Music/b.mp3\n",
              after("/storage/1234-ABCD/Music/a.mp3\n", {add(song("b.mp3"))}));
    // Beside the playlist's folder on the same card, and on another storage.
    EXPECT_EQ("a.mp3\n../Other/b.mp3\n", after("a.mp3\n", {add("/storage/1234-ABCD/Other/b.mp3")}));
    EXPECT_EQ("a.mp3\n/storage/emulated/0/Music/b.mp3\n", after("a.mp3\n", {add("/storage/emulated/0/Music/b.mp3")}));
    // The same for a network share, and from one share to another.
    Playlist share("a.mp3\n", "/mnt/shares/Den/Music/mix.m3u");
    EXPECT_TRUE(share.apply(add("/mnt/shares/Den/b.mp3")));
    EXPECT_TRUE(share.apply(add("/mnt/shares/Attic/c.mp3")));
    EXPECT_EQ("a.mp3\n../b.mp3\n/mnt/shares/Attic/c.mp3\n", share.text());
    // Not twice, and never as a comment.
    EXPECT_EQ("a.mp3\n", after("a.mp3\n", {add(song("a.mp3"))}));
    EXPECT_EQ("a.mp3\n./#1.mp3\n", after("a.mp3\n", {add(song("#1.mp3"))}));
}

TEST(M3u, ANameTheFormatCannotHoldIsRefused) {
    Playlist list("a.mp3\n", kList);
    EXPECT_FALSE(list.apply(add(song("two\nlines.mp3"))));
    EXPECT_FALSE(list.apply(add(song("back\\slash.mp3"))));
    EXPECT_EQ("a.mp3\n", list.text());
}

TEST(M3u, TwoSongsChangePlacesWithTheirLines) {
    const std::string text = "#EXTM3U\n#EXTINF:1,A\na.mp3\n# note\nmissing.mp3\n#EXTINF:2,B\nb.mp3";
    const std::string turned = "#EXTM3U\n#EXTINF:2,B\nb.mp3\n# note\nmissing.mp3\n#EXTINF:1,A\na.mp3";
    EXPECT_EQ(turned, after(text, {moved(song("a.mp3"), song("b.mp3"), 1)}));
    EXPECT_EQ(turned, after(text, {moved(song("b.mp3"), song("a.mp3"), -1)}));
    // Made again on a file that has it, or without the other song: nothing.
    EXPECT_EQ(turned, after(turned, {moved(song("a.mp3"), song("b.mp3"), 1)}));
    EXPECT_EQ("a.mp3\n", after("a.mp3\n", {moved(song("a.mp3"), song("b.mp3"), 1)}));
}

TEST(M3u, WhatNamesASongTheFileCannotHoldIsLeftUntilTheSongIsRemoved) {
    const std::string odd = song("AC\\DC.mp3");
    const std::vector<Edit> edits = numbered(
        1, {add(odd), moved(odd, song("b.mp3"), -1), moved(song("a.mp3"), odd, 1), removed(song("c.mp3"))});
    Playlist list("a.mp3\nb.mp3\nc.mp3\n", kList);
    const std::vector<Edit> left = list.applyAll(edits);
    EXPECT_EQ((std::vector<uint64_t>{1, 2, 3}), numbersOf(left));
    EXPECT_EQ("a.mp3\nb.mp3\n", list.text());

    std::vector<Edit> more = edits;
    more.push_back(removed(odd));
    Playlist again("a.mp3\nb.mp3\nc.mp3\n", kList);
    EXPECT_TRUE(again.applyAll(more).empty());
}

TEST(M3u, ASongTheFileCannotHoldIsShownInItsPlace) {
    const std::string odd = song("AC\\DC.mp3"), a = song("a.mp3"), b = song("b.mp3");
    std::vector<std::string> files = {a, b};
    layOver(&files, {add(odd)});
    EXPECT_EQ((std::vector<std::string>{a, b, odd}), files);
    layOver(&files, {add(odd), moved(odd, b, -1)});
    EXPECT_EQ((std::vector<std::string>{a, odd, b}), files);
    layOver(&files, {add(odd), moved(a, odd, 1)});   // a moved down past it
    EXPECT_EQ((std::vector<std::string>{odd, a, b}), files);
    // The file's own songs changed places since: they stay as the file has them.
    files = {b, a};
    layOver(&files, {add(odd), moved(odd, b, -1), moved(odd, a, -1)});
    EXPECT_EQ((std::vector<std::string>{odd, b, a}), files);
}

TEST(M3uWritten, ATurnWithNothingToDoDoesNotHideAFailure) {
    // Five quick moves on a share that may only be read: turn 1 has change 1, turn 2 all, 3 to 5 nothing.
    List list = listOf("/m/mix.m3u", {});
    list.unsaved = numbered(1, {add("/m/1"), add("/m/2"), add("/m/3"), add("/m/4"), add("/m/5")});
    Written w;
    w.tried({list.unsaved[0]}, EACCES, {});
    EXPECT_FALSE(settle(&list, w));
    w.tried(list.unsaved, EACCES, {});
    for (int turn = 2; turn <= 5; turn++) {
        EXPECT_FALSE(settle(&list, w));
        EXPECT_TRUE(list.saveFailed) << turn;
    }
    EXPECT_EQ(5u, list.unsaved.size());
    // The share may be written again.
    list.saveTold = true;
    w.tried(list.unsaved, 0, {});
    EXPECT_TRUE(settle(&list, w));
    EXPECT_TRUE(list.unsaved.empty());
    EXPECT_FALSE(list.saveFailed || list.saveTold);
}

TEST(M3uWritten, OnlyWhatTheFileCannotHoldIsMadeAgain) {
    List list = listOf("/m/mix.m3u", {});
    list.unsaved = numbered(1, {add("/m/AC\\DC"), removed("/m/b")});
    Written w;
    w.tried(list.unsaved, 0, {list.unsaved[0]});
    EXPECT_TRUE(settle(&list, w));
    EXPECT_EQ(std::vector<uint64_t>{1}, numbersOf(list.unsaved));   // b may come back into the file
    EXPECT_TRUE(list.saveFailed);
    // The song is removed again: nothing is left.
    Edit gone = removed("/m/AC\\DC");
    gone.seq = 3;
    list.unsaved.push_back(gone);
    std::vector<Edit> turn = list.unsaved;
    w.dropWritten(&turn);
    EXPECT_EQ((std::vector<uint64_t>{1, 3}), numbersOf(turn));
    w.tried(turn, 0, {});
    EXPECT_TRUE(settle(&list, w));
    EXPECT_TRUE(list.unsaved.empty());
    EXPECT_FALSE(list.saveFailed);
}

TEST(M3uWritten, AChangeMadeSinceTheWriteWaits) {
    List list = listOf("/m/mix.m3u", {});
    list.unsaved = numbered(1, {add("/m/1"), add("/m/2")});
    Written w;
    w.tried({list.unsaved[0]}, 0, {});
    EXPECT_TRUE(settle(&list, w));
    EXPECT_EQ(std::vector<uint64_t>{2}, numbersOf(list.unsaved));
    EXPECT_FALSE(list.saveFailed);
}

TEST(M3uFile, ChangesTheFileAsItIsNow) {
    const nanotest::TempDir dir("m3u");
    const std::string list = dir / "mix.m3u";
    // Another program added c after the scan.
    put(list, "a.mp3\nb.mp3\nc.mp3\n");
    ASSERT_EQ(0, chmod(list.c_str(), 0640));
    EXPECT_EQ(0, writeEdits(list, {removed(dir / "a.mp3"), add(dir / "d.mp3")}));
    EXPECT_EQ("b.mp3\nc.mp3\nd.mp3\n", slurp(list));
    struct stat st;
    ASSERT_EQ(0, stat(list.c_str(), &st));
    EXPECT_EQ(0640u, (unsigned)(st.st_mode & 0777));
    EXPECT_EQ(1, filesIn(dir.path()));   // nothing beside it
}

TEST(M3uFile, NothingToChangeWritesNothing) {
    const nanotest::TempDir dir("m3u");
    const std::string list = dir / "mix.m3u";
    put(list, "a.mp3\n");
    struct stat was, now;
    ASSERT_EQ(0, stat(list.c_str(), &was));
    EXPECT_EQ(0, writeEdits(list, {add(dir / "a.mp3")}));
    ASSERT_EQ(0, stat(list.c_str(), &now));
    EXPECT_EQ(was.st_ino, now.st_ino);
}

TEST(M3uFile, ALinkToAPlaylistStaysALink) {
    const nanotest::TempDir dir("m3u");
    ASSERT_EQ(0, mkdir((dir / "real").c_str(), 0755));
    put(dir / "real/mix.m3u", "a.mp3\n");
    ASSERT_EQ(0, symlink((dir / "real/mix.m3u").c_str(), (dir / "mix.m3u").c_str()));
    EXPECT_EQ(0, writeEdits(dir / "mix.m3u", {add(dir / "b.mp3")}));
    EXPECT_EQ("a.mp3\nb.mp3\n", slurp(dir / "real/mix.m3u"));
    struct stat st;
    ASSERT_EQ(0, lstat((dir / "mix.m3u").c_str(), &st));
    EXPECT_TRUE(S_ISLNK(st.st_mode));
}

TEST(M3uFile, AFileThatIsGoneIsNotMadeAgain) {
    const nanotest::TempDir dir("m3u");
    EXPECT_EQ(ENOENT, writeEdits(dir / "mix.m3u", {add(dir / "a.mp3")}));
    EXPECT_EQ(0, filesIn(dir.path()));
}

TEST(M3uFile, AFolderThatCannotBeWrittenLeavesTheFileAsItWas) {
    if (geteuid() == 0) GTEST_SKIP() << "root writes everywhere";
    const nanotest::TempDir dir("m3u");
    const std::string list = dir / "mix.m3u";
    put(list, "a.mp3\n");
    ASSERT_EQ(0, chmod(dir.path().c_str(), 0500));
    EXPECT_EQ(EACCES, writeEdits(list, {add(dir / "b.mp3")}));
    ASSERT_EQ(0, chmod(dir.path().c_str(), 0700));
    EXPECT_EQ("a.mp3\n", slurp(list));
    EXPECT_EQ(1, filesIn(dir.path()));
}

TEST(M3uFile, OneChangeTheFileCannotHoldDoesNotStopTheOthers) {
    const nanotest::TempDir dir("m3u");
    const std::string list = dir / "mix.m3u";
    put(list, "a.mp3\n");
    std::vector<Edit> left;
    EXPECT_EQ(0, android::nanom3u::writeEdits(
                     list, numbered(1, {add(dir / "two\nlines.mp3"), add(dir / "b.mp3")}), &left));
    EXPECT_EQ("a.mp3\nb.mp3\n", slurp(list));
    EXPECT_EQ(std::vector<uint64_t>{1}, numbersOf(left));
}

TEST(M3uFile, AnOwnerThatCannotBeKeptCanStillWriteTheFile) {
    EXPECT_EQ(0664u, (unsigned)modeWithout(0100644, false, true));   // through the group they share
    EXPECT_EQ(0646u, (unsigned)modeWithout(0100644, false, false));  // or as anybody
    EXPECT_EQ(0644u, (unsigned)modeWithout(0100640, true, false));   // the old group reads it still
    EXPECT_EQ(0640u, (unsigned)modeWithout(0100640, true, true));
}

TEST(M3uFile, WhatAnotherProgramWritesWhileTheNewFileGoesToTheDiskStays) {
    const nanotest::TempDir dir("m3u");
    const std::string list = dir / "mix.m3u";
    put(list, "a.mp3\n");
    int looks = 0;
    EXPECT_EQ(0, writeEdits(list, {add(dir / "b.mp3")}, [&] {
        if (looks++ == 0) put(list, "a.mp3\nsynced1.mp3\nsynced2.mp3\n");
    }));
    EXPECT_EQ(2, looks);
    EXPECT_EQ("a.mp3\nsynced1.mp3\nsynced2.mp3\nb.mp3\n", slurp(list));
    EXPECT_EQ(1, filesIn(dir.path()));
}

TEST(M3uFile, AFileThatNeverRestsIsLeftToTheOtherProgram) {
    const nanotest::TempDir dir("m3u");
    const std::string list = dir / "mix.m3u";
    put(list, "a.mp3\n");
    std::string text = "a.mp3\n";
    EXPECT_EQ(EBUSY, writeEdits(list, {add(dir / "b.mp3")}, [&] { put(list, text += "more.mp3\n"); }));
    EXPECT_EQ(text, slurp(list));
    EXPECT_EQ(1, filesIn(dir.path()));
}

TEST(M3uFile, AFileDeletedWhileTheNewOneGoesToTheDiskIsNotMadeAgain) {
    const nanotest::TempDir dir("m3u");
    const std::string list = dir / "mix.m3u";
    put(list, "a.mp3\n");
    EXPECT_EQ(ENOENT, writeEdits(list, {add(dir / "b.mp3")}, [&] { EXPECT_EQ(0, removeFile(list)); }));
    EXPECT_EQ(0, filesIn(dir.path()));
}

TEST(M3uFile, DeletesAFileOrALinkButNeverAFolder) {
    const nanotest::TempDir dir("m3u");
    ASSERT_EQ(0, mkdir((dir / "folder.m3u").c_str(), 0755));
    EXPECT_EQ(EISDIR, removeFile(dir / "folder.m3u"));
    put(dir / "real.m3u", "a.mp3\n");
    ASSERT_EQ(0, symlink((dir / "real.m3u").c_str(), (dir / "mix.m3u").c_str()));
    EXPECT_EQ(0, removeFile(dir / "mix.m3u"));
    EXPECT_EQ("a.mp3\n", slurp(dir / "real.m3u"));   // the link went, not what it points to
    EXPECT_EQ(0, removeFile(dir / "mix.m3u"));       // gone already
    EXPECT_EQ(2, filesIn(dir.path()));
}

TEST(M3uScan, APlaylistDeletedAfterTheScanReadItStaysAway) {
    // The scan began at change 4 and read mix; mix was deleted as change 5, before its results were taken.
    std::vector<List> now = {listOf("/m/other.m3u", {"a"})};
    const std::vector<List> found = {listOf("/m/mix.m3u", {"b"}), listOf("/m/other.m3u", {"a"})};
    EXPECT_TRUE(mergeScan(&now, found, 4, {{"/m/mix.m3u", 5}}));
    EXPECT_EQ(std::vector<std::string>{"/m/other.m3u"}, pathsOf(now));
    // A scan that began after it found a new file of that name.
    EXPECT_FALSE(mergeScan(&now, found, 5, {{"/m/mix.m3u", 5}}));
    EXPECT_EQ((std::vector<std::string>{"/m/mix.m3u", "/m/other.m3u"}), pathsOf(now));
}

TEST(M3uScan, WhatThePlayerChangedSinceItBeganIsKept) {
    std::vector<List> now = {listOf("", {"own"}), listOf("/m/mix.m3u", {"a", "new"}, 5), listOf("/m/old.m3u", {"x"}, 3)};
    EXPECT_TRUE(mergeScan(&now, {listOf("/m/mix.m3u", {"a"}), listOf("/m/old.m3u", {"y"})}, 4, {}));
    ASSERT_EQ(3u, now.size());
    EXPECT_EQ(std::vector<std::string>{"own"}, now[0].files);   // made in Nano: no scan finds it
    EXPECT_EQ((std::vector<std::string>{"a", "new"}), now[1].files);
    EXPECT_EQ(std::vector<std::string>{"y"}, now[2].files);
}

TEST(M3uScan, ChangesAFileCouldNotTakeStayWithIt) {
    List locked = listOf("/m/locked.m3u", {"a"}, 2), away = listOf("/m/away.m3u", {"b"}, 3);
    locked.unsaved = {add("/m/a")};
    locked.saveFailed = locked.saveTold = true;
    away.unsaved = {add("/m/b")};
    std::vector<List> now = {locked, away, listOf("/m/gone.m3u", {"c"}, 1)};
    EXPECT_TRUE(mergeScan(&now, {listOf("/m/locked.m3u", {"a"})}, 4, {}));
    // away's card is out; gone was deleted by another program and had nothing to keep.
    ASSERT_EQ((std::vector<std::string>{"/m/locked.m3u", "/m/away.m3u"}), pathsOf(now));
    EXPECT_EQ(1u, now[0].unsaved.size());
    EXPECT_TRUE(now[0].saveFailed && now[0].saveTold);   // not told again at each scan
    EXPECT_EQ(1u, now[1].unsaved.size());
}

// ---- Playlists made in Nano go on the card (LIBRARY-FORMAT.md 4.22) ----

namespace {
const char* const kLists = "/storage/1234-ABCD/Thimsy/playlists/";

List madeInNano(const std::string& name, const std::vector<std::string>& files) {
    List l;
    l.name = name;
    l.files = files;
    return l;
}
List onCard(const std::string& name, const std::vector<std::string>& files) {
    List l = madeInNano(name, files);
    l.m3uPath = std::string(kLists) + name + ".m3u8";
    return l;
}
}  // namespace

TEST(M3uCard, ANameIsOneEveryCardCanHave) {
    EXPECT_EQ("Road Trip", fileNameFor("Road Trip"));
    EXPECT_EQ("AC_DC_ best_", fileNameFor("AC/DC: best?"));
    EXPECT_EQ("_hidden", fileNameFor(".hidden"));
    EXPECT_EQ("a", fileNameFor("  a. . "));
    EXPECT_EQ("Playlist", fileNameFor(""));
    EXPECT_EQ("a_b", fileNameFor("a\nb"));
    // Cut between two characters: 100 of three bytes each.
    std::string kana;
    for (int i = 0; i < 100; i++) kana += "\xE3\x81\x82";
    EXPECT_EQ(120u, fileNameFor(kana).size());
    EXPECT_EQ(117u, fileNameFor(kana, 119).size());
}

TEST(M3uCard, TheDevicesPlaylistsGoToTheCardWithTheirSongs) {
    std::vector<List> lists = {madeInNano("Mix", {song("a.mp3"), "/storage/emulated/0/Music/b.mp3"}),
                               listOf(kList, {song("a.mp3")}), madeInNano("Empty", {})};
    uint64_t seq = 7;
    EXPECT_TRUE(moveToFolder(&lists, kLists, "RG Cube", &seq));
    EXPECT_EQ((std::vector<std::string>{std::string(kLists) + "Mix.m3u8", kList, std::string(kLists) + "Empty.m3u8"}),
              pathsOf(lists));
    EXPECT_EQ((std::vector<uint64_t>{8, 9, 10}), numbersOf(lists[0].unsaved));
    EXPECT_EQ(Edit::Kind::Make, lists[0].unsaved[0].kind);
    EXPECT_EQ(10u, lists[0].editSeq);   // a scan that runs now does not take it away
    EXPECT_EQ(11u, seq);
    EXPECT_FALSE(moveToFolder(&lists, kLists, "RG Cube", &seq));   // once
}

TEST(M3uCard, ANameTheCardHasGetsTheDevicesBehindIt) {
    std::vector<List> lists = {onCard("mix", {song("x.mp3")}), madeInNano("Mix", {song("a.mp3")}),
                               onCard("Mix (RG Cube)", {song("y.mp3")})};
    uint64_t seq = 0;
    EXPECT_TRUE(moveToFolder(&lists, kLists, "RG Cube", &seq));
    ASSERT_EQ(3u, lists.size());
    EXPECT_EQ(std::vector<std::string>{song("x.mp3")}, lists[0].files);
    EXPECT_EQ("Mix (RG Cube) 2", lists[1].name);
    EXPECT_EQ(std::string(kLists) + "Mix (RG Cube) 2.m3u8", lists[1].m3uPath);
}

// The power went after the file was written and before nano_music.json said so.
TEST(M3uCard, APlaylistThatIsThereAlreadyIsNotMadeTwice) {
    std::vector<List> lists = {onCard("Mix", {song("a.mp3"), song("b.mp3")}), madeInNano("Mix", {song("a.mp3")})};
    uint64_t seq = 0;
    EXPECT_TRUE(moveToFolder(&lists, kLists, "RG Cube", &seq));
    EXPECT_EQ(1u, lists.size());
}

TEST(M3uCard, TheFileIsMadeOnACardThatIsIn) {
    const nanotest::TempDir card("m3u");
    const std::string folder = card / "Thimsy/playlists/";
    List l = madeInNano("Mix", {card / "Music/a.mp3", "/elsewhere/b.mp3"});
    uint64_t seq = 0;
    giveFile(&l, folder, "Mix", &seq);
    std::vector<Edit> left;
    const auto in = [&card](const std::string& dir) { return dir == card.path(); };
    // A folder of a card that is out is on the device: nothing is made in it.
    EXPECT_EQ(ENXIO, android::nanom3u::writeEdits(l.m3uPath, l.unsaved, &left));
    EXPECT_EQ(0, filesIn(card.path()));
    ASSERT_EQ(0, android::nanom3u::writeEdits(l.m3uPath, l.unsaved, &left, nullptr, in));
    EXPECT_TRUE(left.empty());
    // From the playlist's own folder, so the other device finds the song wherever it mounts the card.
    EXPECT_EQ("#EXTM3U\n../../Music/a.mp3\n/elsewhere/b.mp3\n", slurp(l.m3uPath));
    EXPECT_EQ(1, filesIn(folder));   // no temporary file
    // One the card had meanwhile keeps its songs.
    ASSERT_EQ(0, android::nanom3u::writeEdits(l.m3uPath, {l.unsaved[0], add(card / "Music/c.mp3")}, &left, nullptr, in));
    EXPECT_EQ("#EXTM3U\n../../Music/a.mp3\n/elsewhere/b.mp3\n../../Music/c.mp3\n", slurp(l.m3uPath));
    // Deleted by another program: a later change does not make it again.
    ASSERT_EQ(0, unlink(l.m3uPath.c_str()));
    EXPECT_EQ(ENOENT, android::nanom3u::writeEdits(l.m3uPath, {add(card / "Music/c.mp3")}, &left, nullptr, in));
}

TEST(M3uCard, NothingIsMadeBehindALinkOrElsewhere) {
    const nanotest::TempDir card("m3u"), other("m3u");
    ASSERT_EQ(0, symlink(other.path().c_str(), (card / "Thimsy").c_str()));
    Edit make;
    make.kind = Edit::Kind::Make;
    std::vector<Edit> left;
    const auto in = [](const std::string&) { return true; };
    EXPECT_NE(0, android::nanom3u::writeEdits(card / "Thimsy/playlists/a.m3u8", {make}, &left, nullptr, in));
    EXPECT_EQ(0, filesIn(other.path()));
    EXPECT_EQ(ENOENT, android::nanom3u::writeEdits(card / "Music/a.m3u8", {make}, &left, nullptr, in));
    EXPECT_TRUE(inCardFolder(std::string(kLists) + "a.m3u8"));
    EXPECT_FALSE(inCardFolder(kList));
    EXPECT_FALSE(inCardFolder("/Thimsy/playlists/a.m3u8"));   // no card before it
}
