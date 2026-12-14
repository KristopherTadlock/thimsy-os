// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "thimsy/atomic_file.h"

#include <errno.h>
#include <gtest/gtest.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include "test_util.h"

using thimsy_test::ScratchDir;

namespace {
void killSelf(const char*) { raise(SIGKILL); }
std::string seenTemp;
void recordTemp(const char* p) { seenTemp = p; }
}  // namespace

TEST(AtomicFile, WritesAndReplaces) {
    ScratchDir d;
    const std::string f = d / "f.txt";
    std::string err;
    ASSERT_TRUE(thimsy::writeFileAtomic(f, "one", {}, &err)) << err;
    EXPECT_EQ(thimsy_test::slurp(f), "one");
    ASSERT_TRUE(thimsy::writeFileAtomic(f, std::string("two\0bytes", 9)));
    EXPECT_EQ(thimsy_test::slurp(f), std::string("two\0bytes", 9));
    ASSERT_TRUE(thimsy::writeFileAtomic(f, ""));
    EXPECT_EQ(thimsy_test::slurp(f), "");
    EXPECT_EQ(thimsy_test::listDir(d.path()).size(), 1u);  // no temp file left behind
}

TEST(AtomicFile, ModeIgnoresTheUmask) {
    ScratchDir d;
    const mode_t old = umask(077);
    thimsy::AtomicWriteOptions o;
    o.mode = 0644;
    EXPECT_TRUE(thimsy::writeFileAtomic(d / "a", "x", o));
    umask(0);
    o.mode = 0600;
    o.durable = false;
    EXPECT_TRUE(thimsy::writeFileAtomic(d / "b", "x", o));
    umask(old);
    struct stat st;
    ASSERT_EQ(stat((d / "a").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0644u);
    ASSERT_EQ(stat((d / "b").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0600u);
}

// OA-27: root's write keeps a file nano owns nano's; without keepOwner the writer owns it.
TEST(AtomicFile, KeepOwner) {
    if (geteuid() != 0) GTEST_SKIP();
    ScratchDir d;
    thimsy::AtomicWriteOptions o;
    o.mode = 0600;
    o.durable = false;
    ASSERT_TRUE(thimsy::writeFileAtomic(d / "p", "1", o));
    ASSERT_EQ(chown((d / "p").c_str(), 1000, 1000), 0);
    o.keepOwner = true;
    ASSERT_TRUE(thimsy::writeFileAtomic(d / "p", "2", o));
    struct stat st;
    ASSERT_EQ(stat((d / "p").c_str(), &st), 0);
    EXPECT_EQ(st.st_uid, 1000u);
    EXPECT_EQ(st.st_gid, 1000u);
    EXPECT_EQ(st.st_mode & 0777, 0600u);
    o.keepOwner = false;
    ASSERT_TRUE(thimsy::writeFileAtomic(d / "p", "3", o));
    ASSERT_EQ(stat((d / "p").c_str(), &st), 0);
    EXPECT_EQ(st.st_uid, 0u);
    // A new file: the writer's.
    o.keepOwner = true;
    ASSERT_TRUE(thimsy::writeFileAtomic(d / "n", "1", o));
    ASSERT_EQ(stat((d / "n").c_str(), &st), 0);
    EXPECT_EQ(st.st_uid, 0u);
}

TEST(AtomicFile, TempFileIsBesideTheTargetAndHidden) {
    ScratchDir d;
    thimsy::setAtomicWriteTestHook(recordTemp);
    EXPECT_TRUE(thimsy::writeFileAtomic(d / "name.props", "x"));
    thimsy::setAtomicWriteTestHook(nullptr);
    EXPECT_EQ(seenTemp.rfind(d / ".name.props.tmp.", 0), 0u) << seenTemp;
    EXPECT_EQ(thimsy::atomicTempPrefix("/a/b/name.props"), ".name.props.tmp.");
}

TEST(AtomicFile, KilledBeforeRenameKeepsTheOldContent) {
    ScratchDir d;
    const std::string f = d / "state.json";
    ASSERT_TRUE(thimsy::writeFileAtomic(f, "{\"old\":true}"));
    const int status = thimsy_test::runInChild([&] {
        thimsy::setAtomicWriteTestHook(killSelf);
        thimsy::writeFileAtomic(f, "{\"new\":true}");
        return 0;
    });
    ASSERT_TRUE(WIFSIGNALED(status));
    EXPECT_EQ(thimsy_test::slurp(f), "{\"old\":true}");
    EXPECT_EQ(thimsy_test::listDir(d.path()).size(), 2u);  // the target and the stray temp
    thimsy::removeStaleTemps(f);
    const auto left = thimsy_test::listDir(d.path());
    ASSERT_EQ(left.size(), 1u);
    EXPECT_EQ(left[0], "state.json");
}

TEST(AtomicFile, FailsCleanlyWithoutTheDirectory) {
    ScratchDir d;
    std::string err;
    EXPECT_FALSE(thimsy::writeFileAtomic(d / "missing/f", "x", {}, &err));
    EXPECT_NE(err.find("missing"), std::string::npos) << err;
    std::string out = "keep";
    EXPECT_FALSE(thimsy::readFile(d / "missing/f", &out));
    EXPECT_EQ(out, "keep");
}

// Review fix (round 2) for #58: what root reads under a name nano may have made. Only a regular
// file under that very name; a link is not followed, and a FIFO is neither waited on nor read.
TEST(AtomicFile, ReadRegularFileReadsOnlyARegularFileUnderTheName) {
    ScratchDir d;
    ASSERT_TRUE(thimsy::writeFileAtomic(d / "plain", "text"));
    std::string out = "keep";
    EXPECT_TRUE(thimsy::readRegularFile(d / "plain", &out));
    EXPECT_EQ(out, "text");

    out = "keep";
    errno = 0;
    EXPECT_FALSE(thimsy::readRegularFile(d / "missing", &out));
    EXPECT_EQ(errno, ENOENT);
    EXPECT_EQ(out, "keep");

    ASSERT_EQ(symlink((d / "plain").c_str(), (d / "link").c_str()), 0);
    errno = 0;
    EXPECT_FALSE(thimsy::readRegularFile(d / "link", &out));
    EXPECT_EQ(errno, ELOOP);
    EXPECT_EQ(out, "keep");
    EXPECT_TRUE(thimsy::readFile(d / "link", &out));   // readFile still follows one
    EXPECT_EQ(out, "text");

    out = "keep";
    ASSERT_EQ(mkdir((d / "folder").c_str(), 0700), 0);
    errno = 0;
    EXPECT_FALSE(thimsy::readRegularFile(d / "folder", &out));
    EXPECT_EQ(errno, EINVAL);
    EXPECT_EQ(out, "keep");
}

TEST(AtomicFile, ReadRegularFileDoesNotWaitOnAFifo) {
    ScratchDir d;
    const std::string fifo = d / "fifo";
    ASSERT_EQ(mkfifo(fifo.c_str(), 0600), 0);
    // In a child with an alarm: a blocking open of a FIFO nobody writes would never return.
    const int status = thimsy_test::runInChild([&] {
        alarm(20);
        std::string out = "keep";
        errno = 0;
        if (thimsy::readRegularFile(fifo, &out)) return 3;
        if (errno != EINVAL) return 4;
        return out == "keep" ? 0 : 5;
    });
    EXPECT_TRUE(thimsy_test::exitedWith(status, 0)) << status;
}

// What CU-REVIEW-26 left (round 2, P1): a name another user can fill is read up to a limit only.
TEST(AtomicFile, ReadRegularFileRefusesAFileOverItsLimit) {
    ScratchDir d;
    ASSERT_TRUE(thimsy::writeFileAtomic(d / "ten", "0123456789"));
    std::string out = "keep";
    EXPECT_TRUE(thimsy::readRegularFile(d / "ten", &out, 10));
    EXPECT_EQ(out, "0123456789");
    out = "keep";
    errno = 0;
    EXPECT_FALSE(thimsy::readRegularFile(d / "ten", &out, 9));
    EXPECT_EQ(errno, EFBIG);
    EXPECT_EQ(out, "keep");
    // Bigger than one read's buffer: the limit holds across reads.
    ASSERT_TRUE(thimsy::writeFileAtomic(d / "big", std::string(20000, 'x')));
    EXPECT_TRUE(thimsy::readRegularFile(d / "big", &out, 20000));
    EXPECT_EQ(out.size(), 20000u);
    out = "keep";
    EXPECT_FALSE(thimsy::readRegularFile(d / "big", &out, 19999));
    EXPECT_EQ(out, "keep");
    EXPECT_TRUE(thimsy::readRegularFile(d / "big", &out));   // no limit
    EXPECT_EQ(out.size(), 20000u);
}

TEST(AtomicFile, MakeDirs) {
    ScratchDir d;
    EXPECT_TRUE(thimsy::makeDirs(d / "a/b/c", 0700));
    EXPECT_TRUE(thimsy::makeDirs(d / "a/b/c"));  // existing is fine
    struct stat st;
    ASSERT_EQ(stat((d / "a/b/c").c_str(), &st), 0);
    EXPECT_TRUE(S_ISDIR(st.st_mode));
    ASSERT_TRUE(thimsy::writeFileAtomic(d / "file", "x"));
    EXPECT_FALSE(thimsy::makeDirs(d / "file"));
    EXPECT_FALSE(thimsy::makeDirs(""));
}
