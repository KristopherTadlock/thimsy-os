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

#include <string>
#include <vector>

#include "NanoM3u.h"
#include "NanoM3uFile.h"
#include "nano_test_fs.h"

using android::nanom3u::Edit;
using android::nanom3u::Playlist;
using android::nanom3u::writeEdits;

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
    EXPECT_EQ(EINVAL, writeEdits(list, {add(dir / "two\nlines.mp3"), add(dir / "b.mp3")}));
    EXPECT_EQ("a.mp3\nb.mp3\n", slurp(list));
}
