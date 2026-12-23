// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The shell's io on the host: the cgroup files on a fake tree of plain files, the SEQPACKET helpers
// on a real socketpair and a real listening socket, the connector status files on a fake sysfs.
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "io/Cgroup.h"
#include "io/Proc.h"
#include "io/Seqpacket.h"
#include "thimsy/atomic_file.h"

using namespace thimsy::stage;

namespace {

std::string tempDir(const char* name) {
    std::string tmpl = testing::TempDir() + "/thimsy-stage-" + name + "-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* d = mkdtemp(buf.data());
    return d ? std::string(d) : std::string();
}

void put(const std::string& path, const std::string& text) {
    ASSERT_TRUE(thimsy::writeFileAtomic(path, text, {0644, false}));
}

std::string get(const std::string& path) {
    std::string s;
    thimsy::readFile(path, &s);
    return s;
}

// A fake game cgroup: the four files the session chowns to nano.
std::string fakeCgroup() {
    const std::string dir = tempDir("cg");
    put(dir + "/cgroup.events", "populated 1\nfrozen 0\n");
    put(dir + "/cgroup.freeze", "0\n");
    put(dir + "/cgroup.kill", "");
    put(dir + "/cgroup.procs", "");
    return dir;
}

}  // namespace

TEST(Cgroup, TheGamesCgroupIsTheStagesSibling) {
    EXPECT_EQ(gameCgroupFromSelf("0::/thimsy/launch-3/stage\n"), "/sys/fs/cgroup/thimsy/launch-3/game");
    EXPECT_EQ(gameCgroupFromSelf("12:cpu:/x\n0::/thimsy/launch-12/stage\n", "/cg"), "/cg/thimsy/launch-12/game");
    EXPECT_EQ(gameCgroupFromSelf("0::/user.slice\n"), "");
    EXPECT_EQ(gameCgroupFromSelf("0::/stage\n"), "");   // not under a launch: no sibling to own
    EXPECT_EQ(gameCgroupFromSelf(""), "");
}

TEST(Cgroup, EventsParse) {
    bool pop = true, frozen = true;
    ASSERT_TRUE(parseCgroupEvents("populated 0\nfrozen 1\n", &pop, &frozen));
    EXPECT_FALSE(pop);
    EXPECT_TRUE(frozen);
    EXPECT_FALSE(parseCgroupEvents("populated 1\n", &pop, &frozen));
}

TEST(Cgroup, FreezeAndKillWriteTheirFiles) {
    const std::string dir = fakeCgroup();
    Cgroup cg(dir);
    ASSERT_TRUE(cg.present());
    std::string err;
    ASSERT_TRUE(cg.freeze(true, &err)) << err;
    EXPECT_EQ(get(dir + "/cgroup.freeze"), "1");
    ASSERT_TRUE(cg.freeze(false, &err)) << err;
    EXPECT_EQ(get(dir + "/cgroup.freeze"), "0");
    ASSERT_TRUE(cg.kill(&err)) << err;
    EXPECT_EQ(get(dir + "/cgroup.kill"), "1");
    bool pop = false, frozen = true;
    ASSERT_TRUE(cg.events(&pop, &frozen));
    EXPECT_TRUE(pop);
    EXPECT_FALSE(frozen);
}

TEST(Cgroup, TheLaunchsProcessorTimeIsReadFromCpuStat) {
    EXPECT_EQ(parseCpuStat("usage_usec 1234567\nuser_usec 1000000\nsystem_usec 234567\n"), 1234567);
    EXPECT_EQ(parseCpuStat("user_usec 5\nusage_usec 9\n"), 9);
    EXPECT_EQ(parseCpuStat("user_usec 5\n"), -1);
    EXPECT_EQ(parseCpuStat(""), -1);
    const std::string dir = fakeCgroup();
    Cgroup cg(dir);
    EXPECT_EQ(cg.cpuUsec(), -1);   // no cpu.stat: the main process's own time is read instead
    put(dir + "/cpu.stat", "usage_usec 42\nuser_usec 40\nsystem_usec 2\n");
    EXPECT_EQ(cg.cpuUsec(), 42);
}

TEST(Proc, AProcesssProcessorTimeIsReadFromItsStat) {
    // utime 7 and stime 3 are fields 14 and 15; the name may hold spaces and brackets.
    EXPECT_EQ(parseStatTicks("12 (a (b) c) S 1 12 12 0 -1 4194304 100 0 0 0 7 3 0 0 20 0 1 0 5\n"), 10);
    EXPECT_EQ(parseStatTicks("12 (flycast) S 1 12"), -1);
    EXPECT_EQ(parseStatTicks(""), -1);
    EXPECT_GE(processCpuUsec(getpid()), 0);
    EXPECT_EQ(processCpuUsec(0), -1);
}

TEST(Cgroup, AMissingCgroupIsNotPresentAndItsWritesFail) {
    Cgroup cg(testing::TempDir() + "/no-such-cgroup");
    EXPECT_FALSE(cg.present());
    std::string err;
    EXPECT_FALSE(cg.kill(&err));
    EXPECT_FALSE(err.empty());
    Cgroup none("");
    EXPECT_FALSE(none.present());
}

TEST(Cgroup, TheWatchSeesAChangeOfCgroupEvents) {
    const std::string dir = fakeCgroup();
    Cgroup cg(dir);
    std::string err;
    const int fd = cg.watch(&err);
    ASSERT_GE(fd, 0) << err;
    // Write in place (cgroupfs changes the file; a rename would replace the watched inode).
    int w = open((dir + "/cgroup.events").c_str(), O_WRONLY | O_TRUNC);
    ASSERT_GE(w, 0);
    const char text[] = "populated 0\nfrozen 0\n";
    ASSERT_EQ(write(w, text, sizeof text - 1), static_cast<ssize_t>(sizeof text - 1));
    close(w);
    struct pollfd p = {fd, POLLIN, 0};
    ASSERT_EQ(poll(&p, 1, 1000), 1);
    cg.drainWatch();
    EXPECT_EQ(poll(&p, 1, 0), 0);
    bool pop = true, frozen = true;
    ASSERT_TRUE(cg.events(&pop, &frozen));
    EXPECT_FALSE(pop);
}

TEST(Seqpacket, PacketsCarryFds) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv), 0);
    int pipefd[2];
    ASSERT_EQ(pipe(pipefd), 0);
    ASSERT_TRUE(sendPacket(sv[0], "spawn stdin stderr", {pipefd[0], pipefd[1]}));
    std::string text;
    std::vector<int> fds;
    ASSERT_GT(recvPacket(sv[1], &text, &fds), 0);
    EXPECT_EQ(text, "spawn stdin stderr");
    ASSERT_EQ(fds.size(), 2u);
    // The received write end reaches the original read end.
    ASSERT_EQ(write(fds[1], "x", 1), 1);
    char c = 0;
    ASSERT_EQ(read(pipefd[0], &c, 1), 1);
    EXPECT_EQ(c, 'x');
    EXPECT_NE(fcntl(fds[0], F_GETFD) & FD_CLOEXEC, 0);
    for (int fd : fds) close(fd);
    close(pipefd[0]);
    close(pipefd[1]);
    // Nothing waiting: EAGAIN; the peer gone: end of stream.
    EXPECT_EQ(recvPacket(sv[1], &text, &fds), -1);
    close(sv[0]);
    EXPECT_EQ(recvPacket(sv[1], &text, &fds), 0);
    close(sv[1]);
}

TEST(Seqpacket, ThePeerIsThisUser) {
    int sv[2];
    ASSERT_EQ(socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv), 0);
    uid_t uid = 12345;
    pid_t pid = 0;
    ASSERT_TRUE(peerUid(sv[0], &uid, &pid));
    EXPECT_EQ(uid, getuid());
    EXPECT_EQ(pid, getpid());
    close(sv[0]);
    close(sv[1]);
}

TEST(Seqpacket, ListenAcceptAndAStaleSocketFile) {
    const std::string dir = tempDir("sock");
    const std::string path = dir + "/stage.sock";
    std::string err;
    int l1 = listenSeqpacket(path, &err);
    ASSERT_GE(l1, 0) << err;
    close(l1);   // leaves the socket file behind, as a crashed stage would
    int l = listenSeqpacket(path, &err);
    ASSERT_GE(l, 0) << err;
    struct stat st;
    ASSERT_EQ(stat(path.c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777, 0666u);

    int c = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, path.c_str(), path.size());
    ASSERT_EQ(connect(c, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr), 0);
    // The client sends and closes at once, as nanoplat::GamePause does: the packet is still read.
    ASSERT_TRUE(sendPacket(c, "close now"));
    close(c);
    struct pollfd p = {l, POLLIN, 0};
    ASSERT_EQ(poll(&p, 1, 1000), 1);
    int a = acceptConnection(l);
    ASSERT_GE(a, 0);
    std::string text;
    ASSERT_GT(recvPacket(a, &text, nullptr), 0);
    EXPECT_EQ(text, "close now");
    EXPECT_EQ(recvPacket(a, &text, nullptr), 0);
    // An answer to a client that has gone fails quietly (no SIGPIPE).
    EXPECT_FALSE(sendPacket(a, "ok"));
    close(a);
    close(l);
    unlink(path.c_str());
}

TEST(Proc, ConnectorStatusOnAFakeSysfs) {
    const std::string root = tempDir("sysfs");
    ASSERT_TRUE(thimsy::makeDirs(root + "/class/drm/card0-HDMI-A-1"));
    ASSERT_TRUE(thimsy::makeDirs(root + "/class/drm/card0-HDMI-A-11"));
    ASSERT_TRUE(thimsy::makeDirs(root + "/class/drm/card0-DSI-1"));
    put(root + "/class/drm/card0-HDMI-A-1/status", "connected\n");
    put(root + "/class/drm/card0-HDMI-A-11/status", "disconnected\n");
    const std::string path = connectorStatusPath(root, "HDMI-A-1");
    EXPECT_EQ(path, root + "/class/drm/card0-HDMI-A-1/status");
    EXPECT_TRUE(connectorConnected(path));
    put(path, "disconnected\n");
    EXPECT_FALSE(connectorConnected(path));
    EXPECT_EQ(connectorStatusPath(root, "DP-1"), "");
    EXPECT_FALSE(connectorConnected(""));
}

// DUAL-1: the overlay inherits the stage's lease as fd 9, closed-on-exec in the stage; the stdio
// dup2s do not close it even when the stage's copy is a low number.
TEST(Proc, TheChildKeepsOneDescriptorAsTheNumberAsked) {
    const std::string dir = tempDir("keep");
    put(dir + "/lease", "");
    for (int low : {false, true}) {
        const std::string out = dir + (low ? "/out-low" : "/out");
        int fd = open((dir + "/lease").c_str(), O_RDONLY | O_CLOEXEC);
        ASSERT_GE(fd, 0);
        int saved = -1;
        if (low) {   // the stage's copy on fd 1, which the child's stdout replaces
            saved = dup(1);
            ASSERT_EQ(dup2(fd, 1), 1);
            ::close(fd);
            fd = 1;
        }
        ChildSpec spec;
        spec.argv = {"/bin/sh", "-c", "readlink /proc/self/fd/9 > '" + out + "'"};
        spec.keepFd = fd;
        spec.keepAs = 9;
        std::string err;
        const pid_t pid = spawnChild(spec, &err);
        if (low) {
            dup2(saved, 1);
            ::close(saved);
        } else {
            ::close(fd);
        }
        ASSERT_GT(pid, 0) << err;
        int status = 0;
        ASSERT_EQ(waitpid(pid, &status, 0), pid);
        char* real = realpath((dir + "/lease").c_str(), nullptr);
        ASSERT_NE(real, nullptr);
        EXPECT_EQ(get(out), std::string(real) + "\n") << (low ? "from fd 1" : "from a high fd");
        free(real);
    }
}

TEST(Proc, SplitWords) {
    std::vector<std::string> w = splitWords("/usr/bin/thimsy-nano  --overlay ");
    ASSERT_EQ(w.size(), 2u);
    EXPECT_EQ(w[0], "/usr/bin/thimsy-nano");
    EXPECT_EQ(w[1], "--overlay");
}

TEST(Proc, TodayIsADate) {
    const std::string d = todayDate();
    ASSERT_EQ(d.size(), 10u);
    EXPECT_EQ(d[4], '-');
    EXPECT_EQ(d[7], '-');
}
