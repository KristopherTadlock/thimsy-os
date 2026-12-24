// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-readfile, run as a program (its path is in THIMSY_READFILE): what root's scripts read a
// name of nano's with (review round 2, what CU-REVIEW-26 and -28 left).
#include <gtest/gtest.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "test_util.h"
#include "thimsy/atomic_file.h"

using thimsy_test::ScratchDir;

namespace {

class ReadFileTool : public ::testing::Test {
 protected:
    void SetUp() override {
        const char* p = getenv("THIMSY_READFILE");
        // Not a skip: both builds set it, and a skipped suite still counts as passed.
        ASSERT_TRUE(p && *p) << "THIMSY_READFILE is not set";
        tool = p;
    }
    thimsy_test::ToolResult run(std::vector<std::string> args) {
        args.insert(args.begin(), tool);
        return thimsy_test::runTool(args);
    }

    ScratchDir dir;
    std::string tool;
};

TEST_F(ReadFileTool, ARegularFileIsWrittenOutWhole) {
    const std::string text = "persist.a=0\npersist.thimsy.ssh.enabled=1\n";
    thimsy_test::spit(dir / "persist.props", text);
    auto r = run({dir / "persist.props"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 0)) << r.err;
    EXPECT_EQ(r.out, text);
    EXPECT_EQ(r.err, "");
    // An empty file is read too: nothing out, and 0.
    thimsy_test::spit(dir / "empty", "");
    r = run({dir / "empty"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 0)) << r.err;
    EXPECT_EQ(r.out, "");
}

TEST_F(ReadFileTool, AMissingFileIsOneAndQuiet) {
    auto r = run({dir / "none"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 1));
    EXPECT_EQ(r.out, "");
    EXPECT_EQ(r.err, "");
}

TEST_F(ReadFileTool, ALinkIsNotFollowed) {
    thimsy_test::spit(dir / "elsewhere", "persist.thimsy.ssh.enabled=1\n");
    ASSERT_EQ(symlink((dir / "elsewhere").c_str(), (dir / "link").c_str()), 0);
    auto r = run({dir / "link"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 1));
    EXPECT_EQ(r.out, "");
    EXPECT_NE(r.err.find("is a link"), std::string::npos) << r.err;
}

TEST_F(ReadFileTool, AFifoIsNeitherWaitedOnNorRead) {
    const std::string fifo = dir / "fifo";
    ASSERT_EQ(mkfifo(fifo.c_str(), 0600), 0);
    // A child with an alarm runs the tool: an open that waited for a writer would never return.
    const int status = thimsy_test::runInChild([&] {
        alarm(20);
        auto r = run({fifo});
        if (!thimsy_test::exitedWith(r.status, 1)) return 3;
        if (!r.out.empty()) return 4;
        return r.err.find("not a regular file") != std::string::npos ? 0 : 5;
    });
    EXPECT_TRUE(thimsy_test::exitedWith(status, 0)) << status;
    // One with a writer and data waiting is refused all the same.
    const int wr = open(fifo.c_str(), O_RDWR | O_NONBLOCK);
    ASSERT_GE(wr, 0);
    ASSERT_EQ(write(wr, "x=1\n", 4), 4);
    auto r = run({fifo});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 1));
    EXPECT_EQ(r.out, "");
    close(wr);
}

TEST_F(ReadFileTool, AFolderIsRefused) {
    ASSERT_EQ(mkdir((dir / "folder").c_str(), 0755), 0);
    auto r = run({dir / "folder"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 1));
    EXPECT_EQ(r.out, "");
}

TEST_F(ReadFileTool, AFileOverTheLimitIsRefusedAndNothingOfItIsWritten) {
    thimsy_test::spit(dir / "ten", "0123456789");
    auto r = run({"--max", "10", dir / "ten"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 0)) << r.err;
    EXPECT_EQ(r.out, "0123456789");
    r = run({"--max", "9", dir / "ten"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 1));
    EXPECT_EQ(r.out, "");
    EXPECT_NE(r.err.find("over 9 bytes"), std::string::npos) << r.err;
    // The default limit is 1 MiB.
    thimsy_test::spit(dir / "big", std::string((1u << 20) + 1, 'x'));
    r = run({dir / "big"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 1));
    EXPECT_EQ(r.out, "");
    r = run({"--max", "2000000", dir / "big"});
    EXPECT_TRUE(thimsy_test::exitedWith(r.status, 0));
    EXPECT_EQ(r.out.size(), (1u << 20) + 1);
}

TEST_F(ReadFileTool, UsageErrorsAre64) {
    thimsy_test::spit(dir / "f", "x");
    for (const auto& args : std::vector<std::vector<std::string>>{
             {}, {""}, {"--max"}, {"--max", "10"}, {"--max", "-1", dir / "f"}, {"--max", "1k", dir / "f"},
             {"--max", "", dir / "f"}, {dir / "f", dir / "f"}}) {
        auto r = run(args);
        EXPECT_TRUE(thimsy_test::exitedWith(r.status, 64)) << args.size();
        EXPECT_EQ(r.out, "");
    }
}

}  // namespace
