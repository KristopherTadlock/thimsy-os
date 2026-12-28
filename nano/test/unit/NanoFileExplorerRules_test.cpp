// nano/NanoFileExplorerRules.h: what the File Explorer never moves or deletes, and where a paste goes.

#include "NanoFileExplorerRules.h"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "nano_test_fs.h"

using namespace android;
using fexp::Paste;
using nanotest::TempDir;

namespace {

void makeDir(const std::string& p) { ASSERT_EQ(0, ::mkdir(p.c_str(), 0755)) << p; }
void makeFile(const std::string& p) {
    const int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    ASSERT_GE(fd, 0) << p;
    ::close(fd);
}

}  // namespace

// Delete on any of these would empty a drive.
TEST(FileExplorerRules, AWholeDriveIsNeverMovedOrDeleted) {
    for (const char* p : {"/", "/storage", "/data", "/sdcard", "/mnt", "/storage/emulated", "/storage/emulated/0",
                          "/storage/self/primary", "/storage/1234-ABCD", "/storage/nas", "/data/media", "/data/media/0",
                          "/mnt/media_rw", "/mnt/media_rw/1234-ABCD", "/mnt/shares", "/mnt/shares/nas",
                          "/mnt/user/0", "/mnt/user/0/1234-ABCD", "/mnt/user/0/emulated/0", "/storage/1234-ABCD/"})
        EXPECT_TRUE(fexp::isDriveTop(p)) << p;
}

TEST(FileExplorerRules, WhatIsOnADriveMayBeMovedAndDeleted) {
    for (const char* p : {"/storage/emulated/0/ROMs", "/storage/self/primary/ROMs", "/storage/1234-ABCD/ROMs",
                          "/data/media/0/ROMs", "/mnt/media_rw/1234-ABCD/a.zip", "/mnt/shares/nas/0",
                          "/mnt/user/0/emulated/0/ROMs", "/data/local/tmp"})
        EXPECT_FALSE(fexp::isDriveTop(p)) << p;
}

TEST(FileExplorerRules, TheDeleteQuestionNamesTheEmulatorsFolder) {
    for (const char* p : {"/storage/emulated/0/Android", "/sdcard/Android", "/data/media/0/Android", "/storage/1234-ABCD/Android",
                          "/mnt/shares/nas/ANDROID", "/storage/emulated/0/Android/data"})
        EXPECT_TRUE(fexp::isAndroidFolder(p)) << p;
    for (const char* p : {"/storage/emulated/0/Android/media", "/storage/emulated/0/ROMs/Android", "/storage/emulated/0/data",
                          "/storage/emulated/0/Android Games", "/storage/emulated/0/Android/data/com.armsx2"})
        EXPECT_FALSE(fexp::isAndroidFolder(p)) << p;
}

// Without internal storage's Android folder no game starts: deleted or moved away, it is there again.
TEST(FileExplorerRules, TheAndroidFolderIsMadeAgain) {
    TempDir t("fexp");
    const std::string dir = t / "Android";
    makeDir(dir);
    ASSERT_EQ(0, ::chmod(dir.c_str(), 0770));
    makeFile(dir + "/save");
    const fexp::KeptFolder kept(dir.c_str());
    ASSERT_EQ(0, ::rename(dir.c_str(), (t / "Android old").c_str()));
    EXPECT_TRUE(kept.keep());
    struct stat st;
    ASSERT_EQ(0, ::lstat(dir.c_str(), &st));
    EXPECT_TRUE(S_ISDIR(st.st_mode));
    EXPECT_EQ(0770, (int)(st.st_mode & 07777));
    EXPECT_NE(0, ::access((dir + "/save").c_str(), F_OK));
    EXPECT_EQ(0, ::access((t / "Android old/save").c_str(), F_OK));
}

// The storage is not mounted yet: a folder made in its place would let games start without their files.
TEST(FileExplorerRules, AFolderThatWasNotThereIsNotMade) {
    TempDir t("fexp");
    const std::string dir = t / "Android";
    const fexp::KeptFolder kept(dir.c_str());
    EXPECT_FALSE(kept.keep());
    EXPECT_NE(0, ::access(dir.c_str(), F_OK));
}

TEST(FileExplorerRules, AFolderThatStayedKeepsItsFiles) {
    TempDir t("fexp");
    const std::string dir = t / "Android";
    makeDir(dir);
    makeFile(dir + "/save");
    const fexp::KeptFolder kept(dir.c_str());
    EXPECT_TRUE(kept.keep());
    EXPECT_EQ(0, ::access((dir + "/save").c_str(), F_OK));
}

// A rename of 100 ms shows no window; a copy whose window opened just before its end is not a flash.
TEST(FileExplorerRules, TheProgressWindowDoesNotFlash) {
    EXPECT_FALSE(fexp::progressDue(5000, 5100));
    EXPECT_TRUE(fexp::progressDue(5000, 6000));
    EXPECT_FALSE(fexp::progressMayEnd(6000, 6050));
    EXPECT_TRUE(fexp::progressMayEnd(6000, 7000));
    EXPECT_TRUE(fexp::progressMayEnd(0, 100));   // none open: the result shows at once
}

// The window opens under a thumb that was scrolling the list: that press cancels no copy.
TEST(FileExplorerRules, APressForTheListDoesNotCancel) {
    EXPECT_FALSE(fexp::progressCloseMeant(true, 6000, 6100));
    EXPECT_TRUE(fexp::progressCloseMeant(true, 6000, 8000));
    EXPECT_TRUE(fexp::progressCloseMeant(true, 0, 100));   // an archive's, which the player opened
}

// Power held during a copy: Nano puts the window and the explorer away for the Power menu, and the copy goes on.
TEST(FileExplorerRules, ThePowerMenuDoesNotCancel) {
    EXPECT_FALSE(fexp::progressCloseMeant(false, 6000, 600000));
    EXPECT_FALSE(fexp::progressCloseMeant(false, 0, 600000));
}

// Cancelled while thousands of originals are deleted on a share, or a copy there is taken back: that can take
// minutes, and is not given up while it gets on. A server that is gone is, 30 s after the last sign of it.
TEST(FileExplorerRules, ACancelledOperationIsGivenUpOnlyWhenItStandsStill) {
    EXPECT_FALSE(fexp::cancelStuck(0, 1000, 900000));   // not cancelled
    EXPECT_FALSE(fexp::cancelStuck(10000, 9000, 39000));
    EXPECT_TRUE(fexp::cancelStuck(10000, 9000, 40000));
    EXPECT_FALSE(fexp::cancelStuck(10000, 299000, 300000));
    EXPECT_TRUE(fexp::cancelStuck(10000, 299000, 329000));
    EXPECT_FALSE(fexp::cancelStuck(10000, 10050, 10040));   // the worker's clock is read later than ours
}

// The explorer's first screen: a Move there would put the file in memory and delete the original.
TEST(FileExplorerRules, NothingIsPastedBesideTheDrives) {
    TempDir t("fexp");
    makeFile(t / "game.sav");
    std::string dst;
    for (const char* dir : {"/", "/storage", "/storage/emulated", "/mnt", "/mnt/shares", "/mnt/media_rw", "/data/media",
                            "/mnt/user/0", "/mnt/user/0/emulated"}) {
        EXPECT_TRUE(fexp::holdsDrives(dir)) << dir;
        EXPECT_EQ(Paste::NotHere, fexp::planPaste(t / "game.sav", dir, true, &dst)) << dir;
    }
    for (const char* dir : {"/storage/1234-ABCD", "/storage/emulated/0", "/sdcard", "/mnt/shares/nas", "/mnt/media_rw/1234-ABCD",
                            "/data/media/0", "/data/local", "/mnt/user/0/emulated/0", "/mnt/user/0/1234-ABCD"})
        EXPECT_FALSE(fexp::holdsDrives(dir)) << dir;
}

TEST(FileExplorerRules, APasteTakesAFreeName) {
    TempDir t("fexp");
    makeDir(t / "from");
    makeDir(t / "to");
    makeFile(t / "from/game.sav");
    std::string dst;
    EXPECT_EQ(Paste::Ok, fexp::planPaste(t / "from/game.sav", t / "to", true, &dst));
    EXPECT_EQ(t / "to/game.sav", dst);
    makeFile(t / "to/game.sav");
    EXPECT_EQ(Paste::Ok, fexp::planPaste(t / "from/game.sav", t / "to", true, &dst));
    EXPECT_EQ(t / "to/game copy.sav", dst);
    // A link to nothing has its name too.
    ASSERT_EQ(0, ::symlink("nothing", (t / "to/game copy.sav").c_str()));
    EXPECT_EQ(Paste::Ok, fexp::planPaste(t / "from/game.sav", t / "to", false, &dst));
    EXPECT_EQ(t / "to/game copy 2.sav", dst);
}

TEST(FileExplorerRules, InTheSameFolderACopyIsMadeAndAMoveRefused) {
    TempDir t("fexp");
    makeDir(t / "a");
    makeFile(t / "a/x");
    ASSERT_EQ(0, ::symlink((t / "a").c_str(), (t / "alias").c_str()));
    std::string dst;
    EXPECT_EQ(Paste::Ok, fexp::planPaste(t / "a/x", t / "a", false, &dst));
    EXPECT_EQ(t / "a/x copy", dst);
    EXPECT_EQ(Paste::SameFolder, fexp::planPaste(t / "a/x", t / "a", true, &dst));
    EXPECT_EQ(Paste::SameFolder, fexp::planPaste(t / "a/x", t / "alias", true, &dst));
}

TEST(FileExplorerRules, AFolderIsNotPastedIntoItself) {
    TempDir t("fexp");
    makeDir(t / "games");
    makeDir(t / "games/snes");
    makeDir(t / "games2");
    ASSERT_EQ(0, ::symlink((t / "games/snes").c_str(), (t / "shortcut").c_str()));
    std::string dst;
    for (const bool move : {false, true}) {
        EXPECT_EQ(Paste::IntoItself, fexp::planPaste(t / "games", t / "games", move, &dst));
        EXPECT_EQ(Paste::IntoItself, fexp::planPaste(t / "games", t / "games/snes", move, &dst));
        EXPECT_EQ(Paste::IntoItself, fexp::planPaste(t / "games", t / "shortcut", move, &dst));   // through a link
        EXPECT_EQ(Paste::Ok, fexp::planPaste(t / "games", t / "games2", move, &dst));             // only its name starts so
    }
    // A link to the folder is copied as a link, and that may lie in the folder.
    ASSERT_EQ(0, ::symlink((t / "games").c_str(), (t / "link").c_str()));
    EXPECT_EQ(Paste::Ok, fexp::planPaste(t / "link", t / "games", false, &dst));
    EXPECT_EQ(t / "games/link", dst);
}

// A share's folder is at /mnt/shares/<name> and at /storage/<name>: no link says so, only what the folder is.
TEST(FileExplorerRules, AFolderIsNotPastedIntoItselfThroughAnotherMount) {
    TempDir t("fexp");
    makeDir(t / "shares");
    makeDir(t / "shares/games");
    makeDir(t / "mounted");
    makeDir(t / "mounted/games");
    makeDir(t / "mounted/games/snes");
    makeDir(t / "mounted/other");
    const fexp::IdOf idOf = [&](const std::string& p, fexp::FolderId* out) {   // mounted/ shows what shares/ holds
        if (!fexp::folderId(p, out)) return false;
        const size_t n = p.size(), k = std::string("mounted/games").size();
        if (n >= k && p.compare(n - k, k, "mounted/games") == 0) return fexp::folderId(t / "shares/games", out);
        return true;
    };
    std::string dst;
    EXPECT_EQ(Paste::IntoItself, fexp::planPaste(t / "shares/games", t / "mounted/games", false, &dst, idOf));
    EXPECT_EQ(Paste::IntoItself, fexp::planPaste(t / "shares/games", t / "mounted/games/snes", true, &dst, idOf));
    EXPECT_EQ(Paste::Ok, fexp::planPaste(t / "shares/games", t / "mounted/other", true, &dst, idOf));
}

TEST(FileExplorerRules, WhatIsGoneIsNotPasted) {
    TempDir t("fexp");
    std::string dst;
    EXPECT_EQ(Paste::Gone, fexp::planPaste(t / "gone", t.path(), false, &dst));
}

// /storage pasted into a share: the share is in /storage too, by a mount no folder above the target tells of.
TEST(FileExplorerRules, AFolderThatHoldsTheDrivesIsNotCopied) {
    TempDir t("fexp");
    const fexp::IdOf unknown = [](const std::string&, fexp::FolderId*) { return false; };
    std::string dst;
    EXPECT_EQ(Paste::NotHere, fexp::planPaste("/", t.path(), false, &dst, unknown));
    EXPECT_TRUE(dst.empty());
}

// A file beside the drives (/init) has no Move, Rename or Delete either.
TEST(FileExplorerRules, AFileInTheRootIsLeftAlone) {
    EXPECT_TRUE(fexp::isDriveTop("/init"));
    EXPECT_FALSE(fexp::holdsDrives("/init"));   // but may be copied
}

// The share is read-only: every file is tried, and the delete is not called done.
TEST(FileExplorerRules, ADeleteOnAShareThatFailsSaysSo) {
    fexp::ShareDelete job;
    job.paths = {"a", "b", "c"};
    std::vector<std::string> tried;
    fexp::runShareDelete(&job, [&](const std::string& p) { tried.push_back(p); return p != "b"; }, []() -> int64_t { return 0; });
    EXPECT_EQ(job.paths, tried);
    EXPECT_TRUE(job.done.load());
    EXPECT_FALSE(job.ok);
    EXPECT_EQ((std::vector<std::string>{"a", "c"}), job.gone);   // the music player drops these and keeps b
}

TEST(FileExplorerRules, AFileThatIsGoneAlreadyIsDeleted) {
    TempDir t("fexp");
    makeFile(t / "there");
    EXPECT_FALSE(fexp::goneAlready(t / "there"));
    EXPECT_TRUE(fexp::goneAlready(t / "song.mp3"));
    EXPECT_FALSE(fexp::goneAlready(t / "unmounted/song.mp3"));   // the share is not there
}

// A long delete that gets on is waited for; one whose files only fail, each after a wait, is not.
TEST(FileExplorerRules, ADeleteOnAShareIsWaitedForWhileFilesGo) {
    fexp::ShareDelete job;
    job.paths = {"a", "b", "c"};
    int64_t now = 1000;
    job.goneMs.store(now);
    std::vector<bool> stuck;
    fexp::runShareDelete(&job, [&](const std::string& p) {
        now += 20000;
        stuck.push_back(fexp::shareDeleteStuck(job, now));
        return p == "a";
    }, [&]() -> int64_t { return now; });
    EXPECT_EQ((std::vector<bool>{false, false, true}), stuck);   // 20 s, 20 s after a went, 40 s after it
}

TEST(FileExplorerRules, ADeleteGivenUpLeavesTheRest) {
    fexp::ShareDelete job;
    job.paths = {"a", "b", "c"};
    std::vector<std::string> tried;
    fexp::runShareDelete(&job, [&](const std::string& p) {
        tried.push_back(p);
        job.stop.store(true);   // the menu gave up while the server did not answer for this one
        return true;
    }, []() -> int64_t { return 0; });
    EXPECT_EQ(std::vector<std::string>{"a"}, tried);
    EXPECT_TRUE(job.done.load());
    EXPECT_FALSE(job.ok);
}
