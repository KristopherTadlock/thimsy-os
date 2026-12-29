// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-readahead, run as a program (its path is in THIMSY_READAHEAD): the start's read-ahead (BOOT-1500).
// It must never hold a start up or fail it, whatever is on the card.
#include <gtest/gtest.h>
#include <sched.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "test_util.h"
#include "thimsy/atomic_file.h"
#include "thimsy/session_weight.h"

using thimsy_test::ScratchDir;

namespace {

double now() {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) / 1e9;
}

class ReadAheadTool : public ::testing::Test {
 protected:
    void SetUp() override {
        const char* p = getenv("THIMSY_READAHEAD");
        ASSERT_TRUE(p && *p) << "THIMSY_READAHEAD is not set";
        tool = p;
        ASSERT_EQ(mkdir((dir / "boot").c_str(), 0755), 0);
        thimsy_test::spit(dir / "lib", std::string(300 * 1024, 'x'));
    }
    thimsy_test::ToolResult run(std::vector<std::string> args) {
        args.insert(args.begin(), tool);
        return thimsy_test::runTool(args);
    }
    // Reads the list and returns what the report says.
    std::string readList(const std::string& list, std::vector<std::string> more = {}) {
        thimsy_test::spit(dir / "list", list);
        std::vector<std::string> args = {"--root", dir.path(), "--report", dir / "boot"};
        args.insert(args.end(), more.begin(), more.end());
        args.push_back(dir / "list");
        auto r = run(args);
        EXPECT_TRUE(thimsy_test::exitedWith(r.status, 0)) << r.err;
        EXPECT_EQ(r.out + r.err, "");
        std::string text;
        thimsy::readFile(dir / "boot/readahead.txt", &text);
        return text;
    }
    bool said(const std::string& report, const std::string& what) {
        if (report.find(what) != std::string::npos) return true;
        ADD_FAILURE() << "\"" << what << "\" is not in: " << report;
        return false;
    }

    ScratchDir dir;
    std::string tool;
};

TEST_F(ReadAheadTool, PartsAndWholeFilesAreRead) {
    const std::string r = readList("# made with the image\n0 0 /lib\n4096 8192 /lib\n\n");
    said(r, " 308 KiB read, 2 parts, 0 missing; the whole list");   // 300 and 8
    for (const char* mark : {"boot/readahead-start", "boot/readahead-done"}) {
        std::string at;
        ASSERT_TRUE(thimsy::readFile(dir / mark, &at)) << mark;
        EXPECT_GT(atof(at.c_str()), 0.0) << mark;
    }
}

TEST_F(ReadAheadTool, MoreThanOneRequestIsReadToItsEnd) {
    // 1 MiB at a time, in 64 KiB buffers: neither of them ends a part early or reads past it.
    thimsy_test::spit(dir / "big", std::string(2560 * 1024 + 3, 'x'));
    said(readList("0 0 /big\n"), " 2560 KiB read, 1 parts, 0 missing; the whole list");
    said(readList("4096 1130496 /big\n"), " 1104 KiB read, 1 parts");         // 1 MiB, 64 KiB and 16 KiB
    said(readList("1048576 1048576 /big\n0 1024 /big\n"), " 1025 KiB read, 2 parts");
    said(readList("2097152 1048576 /big\n"), " 512 KiB read, 1 parts");       // to the file's end
}

TEST_F(ReadAheadTool, NoListIsNoError) {
    auto r = run({"--report", dir / "boot", dir / "none"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 0));
    EXPECT_EQ(r.out + r.err, "");
    // Nor is a report folder that is not there.
    thimsy_test::spit(dir / "list", "0 0 /lib\n");
    r = run({"--root", dir.path(), "--report", dir / "none", dir / "list"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 0));
}

TEST_F(ReadAheadTool, AListOfAnotherImageCostsNothingButTime) {
    // A file that has gone, a part past the file's end, damaged lines.
    said(readList("0 0 /gone\n900000 4096 /lib\nx 1 /lib\n0 /lib\n-1 5 /lib\n0 4096 /lib\n"),
         " 4 KiB read, 2 parts, 1 missing; the whole list");
}

TEST_F(ReadAheadTool, LinksAndFifosAreNotRead) {
    // What Nano's user could put into its folders.
    ASSERT_EQ(symlink((dir / "lib").c_str(), (dir / "link").c_str()), 0);
    ASSERT_EQ(mkfifo((dir / "fifo").c_str(), 0600), 0);
    said(readList("0 0 /link\n0 0 /fifo\n0 0 /boot\n"), " 0 KiB read, 0 parts, 3 missing; the whole list");
}

TEST_F(ReadAheadTool, AFolderIsReadUpToItsLimit) {
    for (const char* d : {"cache", "cache/a", "cache/a/b", "cache/a/b/c"})
        ASSERT_EQ(mkdir((dir / d).c_str(), 0755), 0);
    for (const char* f : {"cache/1", "cache/a/2", "cache/a/b/3", "cache/a/b/c/too-deep"})
        thimsy_test::spit(dir / f, std::string(10 * 1024, 'y'));
    ASSERT_EQ(symlink((dir / "lib").c_str(), (dir / "cache/link").c_str()), 0);
    said(readList("dir 1000000 /cache\n"), " 30 KiB read, 3 parts, 0 missing");
    said(readList("dir 16384 /cache\n"), " 16 KiB read, 2 parts, 0 missing");
    said(readList("dir 1000 /nowhere\n"), " 0 KiB read, 0 parts, 1 missing");
}

TEST_F(ReadAheadTool, TheMenuEndsIt) {
    const std::string shown = dir / "shown";
    thimsy_test::spit(shown, "0");
    said(readList("0 0 /lib\n", {"--until", shown}), "; the whole list");
    thimsy_test::spit(shown, "1");   // as the store writes it, without a newline
    said(readList("0 0 /lib\n", {"--until", shown}), " 0 KiB read, 0 parts, 0 missing; the menu is on the screen");
}

TEST_F(ReadAheadTool, WaitingForStorageEndsWithTheTime) {
    // A start whose /storage never comes: the program must not stay for ever.
    const double t0 = now();
    said(readList("0 0 /lib\nwait /boot/s00-done\n0 0 /lib\n", {"--limit", "1"}),
         " 300 KiB read, 1 parts, 0 missing; the time was up");
    EXPECT_LT(now() - t0, 10.0);
    thimsy_test::spit(dir / "boot/s00-done", "1.3\n");
    said(readList("0 0 /lib\nwait /boot/s00-done\n0 0 /lib\n", {"--limit", "10"}), " 600 KiB read, 2 parts");
}

TEST_F(ReadAheadTool, AReadErrorEndsTheWholeList) {
    // A failing card: the next file's retries would hold up Nano's own reads. Reading a process's memory
    // at address 0 is a regular file that fails with EIO.
    ASSERT_EQ(symlink("/proc", (dir / "p").c_str()), 0);
    said(readList("0 4096 /lib\n0 4096 /p/self/mem\n0 0 /lib\n"), " 4 KiB read, 2 parts, 0 missing; a read error");
}

TEST_F(ReadAheadTool, ItsSessionHasTheLeastWeight) {
    // CONFIG_SCHED_AUTOGROUP shares a core between sessions before it looks at SCHED_IDLE.
    ASSERT_EQ(mkdir((dir / "proc").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((dir / "proc/self").c_str(), 0755), 0);
    thimsy_test::spit(dir / "proc/self/autogroup", "0");
    readList("0 0 /lib\n");
    EXPECT_EQ(thimsy_test::slurp(dir / "proc/self/autogroup"), "19");
}

TEST_F(ReadAheadTool, TheWeightIsSetOnceProcIsMounted) {
    // S00base starts this before it mounts /proc. The list waits for a file that comes after it.
    // A mount brings the folder and its files at once: one without the file is a kernel without groups.
    thimsy_test::spit(dir / "list", "wait /boot/go\n");
    const std::vector<std::string> script = {"/bin/sh", "-c",
        "\"$1\" --root \"$2\" --limit 20 \"$2/list\" & sleep 0.2; mkdir -p \"$2/new/self\"; "
        "echo 0 > \"$2/new/self/autogroup\"; mv \"$2/new\" \"$2/proc\"; i=0; "
        "until grep -q 19 \"$2/proc/self/autogroup\" || [ $i -ge 100 ]; do i=$((i+1)); sleep 0.1; done; "
        ": > \"$2/boot/go\"; wait $!",
        "x", tool, dir.path()};
    EXPECT_TRUE(thimsy_test::exitedWith(thimsy_test::runTool(script).status, 0));
    EXPECT_EQ(thimsy_test::slurp(dir / "proc/self/autogroup").substr(0, 2), "19");
}

TEST_F(ReadAheadTool, RunRaisesTheProgramOnceItIsWaitedFor) {
    // rcD waits for the radios' drivers: from then on a busy game must not starve them.
    ASSERT_EQ(mkdir((dir / "proc").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((dir / "proc/self").c_str(), 0755), 0);
    thimsy_test::spit(dir / "proc/self/autogroup", "0");
    const std::string program =
        "cat \"$1/proc/self/autogroup\"; echo; mkdir \"$1/proc/$$\"; : > \"$1/proc/$$/autogroup\"; : > \"$1/wanted\"; "
        "i=0; while [ ! -s \"$1/proc/$$/autogroup\" ] && [ $i -lt 100 ]; do sleep 0.05; i=$((i + 1)); done; "
        "sleep 0.1; cat \"$1/proc/$$/autogroup\"; echo; sed -n 's/^policy *: *//p' /proc/$$/sched; exit 5";
    auto r = run({"--run", "--root", dir.path(), dir / "wanted", "sh", "-c", program, "x", dir.path()});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 5));
    if (geteuid() == 0 && r.out != "19\n0\n") {   // only root may leave SCHED_IDLE again
        EXPECT_EQ(r.out, "19\n0\n" + std::to_string(SCHED_OTHER) + "\n");
    } else {
        EXPECT_EQ(r.out.substr(0, 5), "19\n0\n");
    }
    // One that is waited for already starts at the usual priorities.
    thimsy_test::spit(dir / "proc/self/autogroup", "0");
    r = run({"--run", "--root", dir.path(), dir / "wanted", "sh", "-c", "sed -n 's/^policy *: *//p' /proc/$$/sched"});
    EXPECT_TRUE(r.out.empty() || r.out == std::to_string(SCHED_OTHER) + "\n") << r.out;
    EXPECT_EQ(thimsy_test::slurp(dir / "proc/self/autogroup"), "0");
}

TEST_F(ReadAheadTool, RunGivesTheProgramTheLowPriority) {
    const std::string wanted = dir / "wanted";   // never there
    auto r = run({"--run", wanted, "sh", "-c", "sed -n 's/^policy *: *//p' /proc/self/sched; echo \"$1\"; exit 3", "x", "a b"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 3));
    EXPECT_NE(r.out.find("a b\n"), std::string::npos);
    if (r.out != "a b\n") {   // a kernel with SCHED_DEBUG says the policy
        EXPECT_EQ(r.out, std::to_string(SCHED_IDLE) + "\na b\n");
    }
    EXPECT_TRUE(thimsy_test::exitedWith(run({"--run", wanted, dir / "none"}).status, 127));
}

TEST_F(ReadAheadTool, RunKeepsAProgramNothingWaitsForLow) {
    ASSERT_EQ(mkdir((dir / "proc").c_str(), 0755), 0);
    ASSERT_EQ(mkdir((dir / "proc/self").c_str(), 0755), 0);
    thimsy_test::spit(dir / "proc/self/autogroup", "0");
    auto r = run({"--run", "--root", dir.path(), "-", "sh", "-c",
                  "[ \"$(ps -o sid= -p $$ | tr -d ' ')\" = $$ ] && echo own; "
                  "sed -n 's/^policy *: *//p' /proc/$$/sched; exit 4"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 4));
    EXPECT_EQ(r.out.substr(0, 4), "own\n");
    if (r.out != "own\n") {   // a kernel with SCHED_DEBUG says the policy
        EXPECT_EQ(r.out, "own\n" + std::to_string(SCHED_IDLE) + "\n");
    }
    EXPECT_EQ(thimsy_test::slurp(dir / "proc/self/autogroup"), "19");
}

// thimsy/session_weight.h, which thimsy-session uses too.
TEST_F(ReadAheadTool, TheSessionsWeightOfAnyProcess) {
    ASSERT_EQ(mkdir((dir / "proc").c_str(), 0755), 0);
    EXPECT_FALSE(thimsy::setSessionNice(dir.path().c_str(), "42", 10));   // gone, or a kernel without it
    ASSERT_EQ(mkdir((dir / "proc/42").c_str(), 0755), 0);
    EXPECT_FALSE(thimsy::setSessionNice(dir.path().c_str(), "42", 10));
    EXPECT_NE(access((dir / "proc/42/autogroup").c_str(), F_OK), 0);      // never made
    thimsy_test::spit(dir / "proc/42/autogroup", "");
    EXPECT_TRUE(thimsy::setSessionNice(dir.path().c_str(), "42", 10));
    EXPECT_EQ(thimsy_test::slurp(dir / "proc/42/autogroup"), "10");
    EXPECT_FALSE(thimsy::setSessionNice(std::string(5000, 'x').c_str(), "42", 10));
    EXPECT_FALSE(thimsy::writeSessionNice("/dev/full", "10"));            // refused
}

TEST_F(ReadAheadTool, WrongArgumentsAreAUsageError) {
    for (const std::vector<std::string>& args :
         std::vector<std::vector<std::string>>{{}, {"--run"}, {"--run", "wanted"}, {"--run", "--root", "/x", "wanted"},
                                               {"--limit", "x", "list"}, {"--what", "1", "list"},
                                               {"a", "b"}, {"--limit"}}) {
        EXPECT_TRUE(thimsy_test::exitedWith(run(args).status, 64)) << args.size();
    }
}

}  // namespace
