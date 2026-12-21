// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// io/RunPaths.h over temporary folders: a folder is given its owner and mode through its own
// descriptor and a link in its place is refused with its target untouched; a folder the group or
// others can write is not the session's own; a job file that is a link, a FIFO or too long is
// refused, and the FIFO without waiting on it; a log file is made in a folder only its owner can
// write only, never through a link or a second name.
#include <dirent.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "io/RunPaths.h"

using namespace thimsy::session;

namespace {

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        chmod(path.c_str(), 0700);
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

struct Tmp {
    Tmp() {
        std::string t = "/tmp/thimsy-runpaths-XXXXXX";
        std::vector<char> buf(t.begin(), t.end());
        buf.push_back('\0');
        if (mkdtemp(buf.data())) root = buf.data();
    }
    ~Tmp() {
        if (!root.empty()) removeTree(root);
    }
    std::string p(const std::string& rel) const { return root + "/" + rel; }
    void write(const std::string& rel, const std::string& text) const {
        const int fd = open(p(rel).c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        ASSERT_GE(fd, 0) << rel;
        ASSERT_EQ(::write(fd, text.data(), text.size()), static_cast<ssize_t>(text.size()));
        close(fd);
    }
    std::string root;
};

mode_t modeOf(const std::string& path) {
    struct stat st;
    return lstat(path.c_str(), &st) == 0 ? (st.st_mode & 07777) : 0;
}

}  // namespace

TEST(RunPaths, AFolderIsMadeAndGivenItsMode) {
    Tmp t;
    ASSERT_FALSE(t.root.empty());
    std::string err;
    ASSERT_TRUE(ownDir(t.p("nano"), geteuid(), getegid(), 0750, &err)) << err;
    EXPECT_EQ(modeOf(t.p("nano")), 0750u);
    // Again, with another mode: the same folder, changed in place.
    ASSERT_TRUE(ownDir(t.p("nano"), geteuid(), getegid(), 0700, &err)) << err;
    EXPECT_EQ(modeOf(t.p("nano")), 0700u);
}

TEST(RunPaths, ALinkWhereTheFolderWasIsRefusedAndItsTargetUntouched) {
    Tmp t;
    ASSERT_EQ(mkdir(t.p("victim").c_str(), 0755), 0);
    ASSERT_EQ(symlink(t.p("victim").c_str(), t.p("nano").c_str()), 0);
    std::string err;
    EXPECT_FALSE(ownDir(t.p("nano"), geteuid(), getegid(), 0700, &err));
    EXPECT_NE(err.find("no link followed"), std::string::npos) << err;
    EXPECT_EQ(modeOf(t.p("victim")), 0755u);   // a path-based chmod would have made it 0700
    // A dangling link, and a file, are refused the same way.
    ASSERT_EQ(symlink(t.p("nowhere").c_str(), t.p("dangling").c_str()), 0);
    EXPECT_FALSE(ownDir(t.p("dangling"), geteuid(), getegid(), 0700, &err));
    struct stat st;
    EXPECT_NE(lstat(t.p("nowhere").c_str(), &st), 0);   // nothing was made through the link
    t.write("file", "x");
    EXPECT_FALSE(ownDir(t.p("file"), geteuid(), getegid(), 0700, &err));
    EXPECT_EQ(modeOf(t.p("file")), 0644u);
}

TEST(RunPaths, OnlyAFolderNobodyElseCanWriteIsTheSessionsOwn) {
    Tmp t;
    std::string err;
    EXPECT_FALSE(trustedDir(t.p("usb"), false, &err));   // not there, and not made
    ASSERT_TRUE(trustedDir(t.p("usb"), true, &err)) << err;
    EXPECT_EQ(modeOf(t.p("usb")), 0755u);
    EXPECT_TRUE(trustedDir(t.p("usb"), false, &err)) << err;
    ASSERT_EQ(chmod(t.p("usb").c_str(), 0775), 0);
    EXPECT_FALSE(trustedDir(t.p("usb"), true, &err));
    EXPECT_NE(err.find("not the session's own folder"), std::string::npos) << err;
    ASSERT_EQ(chmod(t.p("usb").c_str(), 0757), 0);
    EXPECT_FALSE(trustedDir(t.p("usb"), true, &err));
    // A link to a folder that would pass is still not the folder.
    ASSERT_EQ(mkdir(t.p("real").c_str(), 0755), 0);
    ASSERT_EQ(symlink(t.p("real").c_str(), t.p("link").c_str()), 0);
    EXPECT_FALSE(trustedDir(t.p("link"), true, &err));
}

TEST(RunPaths, AJobFileIsReadOnlyWhenItIsARegularFileOfTheFolder) {
    Tmp t;
    ASSERT_EQ(mkdir(t.p("shaderc").c_str(), 0755), 0);
    t.write("shaderc/job", "id 7\npreset /a.slangp\n");
    std::string text, err;
    ASSERT_TRUE(readRegularIn(t.p("shaderc"), "job", 64 * 1024, &text, &err)) << err;
    EXPECT_EQ(text, "id 7\npreset /a.slangp\n");
    // Too long.
    EXPECT_FALSE(readRegularIn(t.p("shaderc"), "job", 8, &text, &err));
    EXPECT_NE(err.find("longer than 8"), std::string::npos) << err;
    EXPECT_EQ(text, "");
    // Not there, or a name with a folder in it.
    EXPECT_FALSE(readRegularIn(t.p("shaderc"), "none", 64, &text, &err));
    EXPECT_FALSE(readRegularIn(t.root, "shaderc/job", 64 * 1024, &text, &err));
}

TEST(RunPaths, AFifoForTheJobIsRefusedWithoutWaitingOnIt) {
    Tmp t;
    ASSERT_EQ(mkdir(t.p("shaderc").c_str(), 0755), 0);
    ASSERT_EQ(mkfifo(t.p("shaderc/job").c_str(), 0644), 0);
    // A plain open(O_RDONLY) of a FIFO nobody writes would never return; the alarm ends the test
    // if this one waits.
    alarm(20);
    std::string text, err;
    EXPECT_FALSE(readRegularIn(t.p("shaderc"), "job", 64 * 1024, &text, &err));
    alarm(0);
    EXPECT_NE(err.find("not a regular file"), std::string::npos) << err;
}

TEST(RunPaths, ALinkForTheJobOrForItsFolderIsNotFollowed) {
    Tmp t;
    ASSERT_EQ(mkdir(t.p("shaderc").c_str(), 0755), 0);
    ASSERT_EQ(mkdir(t.p("secret").c_str(), 0755), 0);
    t.write("secret/job", "id 1\npreset /root-only\n");
    ASSERT_EQ(symlink(t.p("secret/job").c_str(), t.p("shaderc/job").c_str()), 0);
    std::string text, err;
    EXPECT_FALSE(readRegularIn(t.p("shaderc"), "job", 64 * 1024, &text, &err));
    EXPECT_EQ(text, "");
    // The folder swapped for a link to another folder that holds a file named job.
    ASSERT_EQ(symlink(t.p("secret").c_str(), t.p("swapped").c_str()), 0);
    EXPECT_FALSE(readRegularIn(t.p("swapped"), "job", 64 * 1024, &text, &err));
    EXPECT_NE(err.find("no link followed"), std::string::npos) << err;
    EXPECT_EQ(text, "");
}

TEST(RunPaths, ALogFileIsMadeForItsUserInAnOwnerOnlyFolderOnly) {
    Tmp t;
    ASSERT_EQ(mkdir(t.p("log").c_str(), 0755), 0);
    std::string err;
    ASSERT_TRUE(giveFileIn(t.p("log"), "overlay.log", geteuid(), getegid(), 0644, &err)) << err;
    EXPECT_EQ(modeOf(t.p("log/overlay.log")), 0644u);
    // One that is there keeps what it holds and takes the mode.
    t.write("log/nano.log", "kept\n");
    ASSERT_EQ(chmod(t.p("log/nano.log").c_str(), 0600), 0);
    ASSERT_TRUE(giveFileIn(t.p("log"), "nano.log", geteuid(), getegid(), 0644, &err)) << err;
    EXPECT_EQ(modeOf(t.p("log/nano.log")), 0644u);
    std::string text;
    ASSERT_TRUE(readRegularIn(t.p("log"), "nano.log", 64, &text, &err)) << err;
    EXPECT_EQ(text, "kept\n");
    // A link in the folder is not followed: the name is dropped and the log
    // remade, the link's target untouched, and nothing made through a
    // dangling one.
    t.write("victim", "root's\n");
    ASSERT_EQ(chmod(t.p("victim").c_str(), 0600), 0);
    ASSERT_EQ(symlink(t.p("victim").c_str(), t.p("log/rescue.log").c_str()), 0);
    ASSERT_TRUE(giveFileIn(t.p("log"), "rescue.log", geteuid(), getegid(), 0644, &err)) << err;
    EXPECT_EQ(modeOf(t.p("victim")), 0600u);
    EXPECT_EQ(modeOf(t.p("log/rescue.log")), 0644u);
    struct stat st;
    ASSERT_EQ(lstat(t.p("log/rescue.log").c_str(), &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    ASSERT_EQ(symlink(t.p("made").c_str(), t.p("log/game.log").c_str()), 0);
    ASSERT_TRUE(giveFileIn(t.p("log"), "game.log", geteuid(), getegid(), 0644, &err)) << err;
    EXPECT_NE(lstat(t.p("made").c_str(), &st), 0);
    // A second name of another file (a hard link): only this name goes, the
    // other file keeps its mode and contents, and the log is a fresh file.
    ASSERT_EQ(link(t.p("victim").c_str(), t.p("log/stage.log").c_str()), 0);
    ASSERT_TRUE(giveFileIn(t.p("log"), "stage.log", geteuid(), getegid(), 0644, &err)) << err;
    EXPECT_EQ(modeOf(t.p("victim")), 0600u);
    ASSERT_EQ(stat(t.p("victim").c_str(), &st), 0);
    EXPECT_EQ(st.st_nlink, 1);
    text.clear();
    ASSERT_TRUE(readRegularIn(t.p("log"), "stage.log", 64, &text, &err)) << err;
    EXPECT_EQ(text, "");
    // A FIFO and an empty folder under a log's name are dropped the same way,
    // without waiting on the FIFO.
    ASSERT_EQ(mkfifo(t.p("log/fifo.log").c_str(), 0644), 0);
    ASSERT_TRUE(giveFileIn(t.p("log"), "fifo.log", geteuid(), getegid(), 0644, &err)) << err;
    ASSERT_EQ(mkdir(t.p("log/dir.log").c_str(), 0755), 0);
    ASSERT_TRUE(giveFileIn(t.p("log"), "dir.log", geteuid(), getegid(), 0644, &err)) << err;
    // Another owner's regular file renamed in (one name, no link): never
    // handed over. It is dropped and the log remade as uid's, empty; the
    // renamed inode is not the log. (Root only: the test must chown.)
    if (geteuid() == 0) {
        t.write("props-secret", "root's\n");
        struct stat before;
        ASSERT_EQ(stat(t.p("props-secret").c_str(), &before), 0);
        ASSERT_EQ(rename(t.p("props-secret").c_str(), t.p("log/renamed.log").c_str()), 0);
        ASSERT_TRUE(giveFileIn(t.p("log"), "renamed.log", 1000, 1000, 0644, &err)) << err;
        ASSERT_EQ(stat(t.p("log/renamed.log").c_str(), &st), 0);
        EXPECT_EQ(st.st_uid, 1000u);
        EXPECT_NE(st.st_ino, before.st_ino);
        text.clear();
        ASSERT_TRUE(readRegularIn(t.p("log"), "renamed.log", 64, &text, &err)) << err;
        EXPECT_EQ(text, "");
        // And a file already uid's keeps its contents (nano.log above, as
        // the test's own user): only its mode is set.
    }
    // A folder others can write is nobody's own: a file there could be swapped under root. (The
    // folder Nano's logs live in is nano's own 0700, which onlyOwnerWrites takes; a test running
    // as one user cannot make a folder another user's to show it.)
    ASSERT_EQ(chmod(t.p("log").c_str(), 0777), 0);
    EXPECT_FALSE(giveFileIn(t.p("log"), "new.log", geteuid(), getegid(), 0644, &err));
    EXPECT_NE(err.find("only its owner can write"), std::string::npos) << err;
    EXPECT_NE(access(t.p("log/new.log").c_str(), F_OK), 0);
}

// Another owner's regular file renamed into the log folder, as any user can run it (Host tests run
// as the runner user, not root, so the root-only case in the test above never runs in CI): the
// test's own file is another owner's for uid + 1. It is dropped, never handed over: the remade
// log's chown to uid + 1 then fails (EPERM, not root; as root it is made uid + 1's), but the
// renamed inode lost its name in the folder and kept its owner and contents. An open descriptor
// keeps that inode alive, so the remade file cannot reuse its number.
TEST(RunPaths, AnotherOwnersFileRenamedInIsDroppedNotHandedOver) {
    Tmp t;
    ASSERT_EQ(mkdir(t.p("log").c_str(), 0755), 0);
    std::string err, text;
    struct stat st;
    t.write("props-secret", "secret\n");
    struct stat before;
    ASSERT_EQ(stat(t.p("props-secret").c_str(), &before), 0);
    const int keep = open(t.p("props-secret").c_str(), O_RDONLY | O_CLOEXEC);
    ASSERT_GE(keep, 0);
    ASSERT_EQ(rename(t.p("props-secret").c_str(), t.p("log/renamed.log").c_str()), 0);
    EXPECT_EQ(giveFileIn(t.p("log"), "renamed.log", geteuid() + 1, getegid(), 0644, &err), geteuid() == 0)
        << err;
    ASSERT_EQ(lstat(t.p("log/renamed.log").c_str(), &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    EXPECT_NE(st.st_ino, before.st_ino);
    text.clear();
    ASSERT_TRUE(readRegularIn(t.p("log"), "renamed.log", 64, &text, &err)) << err;
    EXPECT_EQ(text, "");
    struct stat kept;
    ASSERT_EQ(fstat(keep, &kept), 0);
    EXPECT_EQ(kept.st_nlink, 0u);
    EXPECT_EQ(kept.st_uid, before.st_uid);
    EXPECT_EQ(kept.st_mode, before.st_mode);
    char buf[16] = {};
    EXPECT_EQ(pread(keep, buf, sizeof buf - 1, 0), 7);
    EXPECT_STREQ(buf, "secret\n");
    close(keep);
}
