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

// log/log.h, utils/Log.h and android/log.h: the macros (LOG_NDEBUG, _IF, SLOG, fatal), the line
// format, the ring file and the priority filter.

#define LOG_TAG "LogTest"

#include <utils/Log.h>

#include <android/log.h>
#include <log/log.h>

#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <thread>
#include <vector>

#include "compat_test_util.h"

int logNdebug_on();
int logNdebug_off();
int logNdebug_default();
void logVerbose_on(int* evaluated);
void logVerbose_off(int* evaluated);
void logVerbose_default(int* evaluated);

namespace {

struct Line {
    int prio;
    std::string tag, msg;
};

class Captured : public ::testing::Test {
 protected:
    void SetUp() override {
        nanocompat::setLogMinPriority(ANDROID_LOG_VERBOSE);
        nanocompat::setLogSink([this](int prio, const char* tag, const char* msg) {
            lines_.push_back(Line{prio, tag, msg});
        });
    }
    void TearDown() override {
        nanocompat::setLogSink(nullptr);
        nanocompat::setLogFile("");
        nanocompat::setLogMinPriority(ANDROID_LOG_VERBOSE);
    }
    std::vector<Line> lines_;
};

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start < text.size()) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) nl = text.size();
        out.push_back(text.substr(start, nl - start));
        start = nl + 1;
    }
    return out;
}

// "<digits> <letter> <rest>"
bool hasPrefix(const std::string& line, char letter, const std::string& rest) {
    size_t i = 0;
    while (i < line.size() && line[i] >= '0' && line[i] <= '9') i++;
    if (i == 0 || i + 3 > line.size() || line[i] != ' ' || line[i + 1] != letter || line[i + 2] != ' ') return false;
    return line.substr(i + 3) == rest;
}

// Runs fn in a child with stderr captured; returns the child's wait status and its stderr.
template <class Fn>
int runChild(Fn fn, std::string* err) {
    int fds[2];
    if (pipe(fds) != 0) return -1;
    fflush(stdout);
    fflush(stderr);
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], STDERR_FILENO);
        close(fds[0]);
        close(fds[1]);
        nanocompat::setLogSink(nullptr);
        fn();
        _exit(0);
    }
    close(fds[1]);
    char buf[4096];
    ssize_t n;
    while ((n = read(fds[0], buf, sizeof buf)) > 0) err->append(buf, size_t(n));
    close(fds[0]);
    int status = 0;
    waitpid(pid, &status, 0);
    return status;
}

int sideEffects = 0;
int bump() { return ++sideEffects; }

}  // namespace

TEST_F(Captured, PriorityMacrosUseTheTag) {
    ALOGD("d %d", 1);
    ALOGI("i %s", "two");
    ALOGW("w");
    ALOGE("e %c", '!');
    ASSERT_EQ(lines_.size(), 4u);
    EXPECT_EQ(lines_[0].prio, ANDROID_LOG_DEBUG);
    EXPECT_EQ(lines_[0].tag, "LogTest");
    EXPECT_EQ(lines_[0].msg, "d 1");
    EXPECT_EQ(lines_[1].prio, ANDROID_LOG_INFO);
    EXPECT_EQ(lines_[1].msg, "i two");
    EXPECT_EQ(lines_[2].prio, ANDROID_LOG_WARN);
    EXPECT_EQ(lines_[3].prio, ANDROID_LOG_ERROR);
    EXPECT_EQ(lines_[3].msg, "e !");
}

TEST_F(Captured, IfFormsEvaluateTheConditionOnce) {
    sideEffects = 0;
    ALOGE_IF(bump() > 100, "not logged %d", bump());
    EXPECT_EQ(sideEffects, 1);  // the arguments of a false _IF are not evaluated
    ALOGW_IF(bump() == 2, "logged %d", 7);
    EXPECT_EQ(sideEffects, 2);
    ALOGI_IF(false, "no");
    ALOGD_IF(true, "yes");
    ASSERT_EQ(lines_.size(), 2u);
    EXPECT_EQ(lines_[0].msg, "logged 7");
    EXPECT_EQ(lines_[1].msg, "yes");
}

TEST_F(Captured, SystemLogMacros) {
    SLOGE_IF(true, "slog %d", 1);  // NanoMenu.cpp uses SLOGE_IF
    SLOGE_IF(false, "never");
    SLOGW("w");
    SLOGI("i");
    SLOGD("d");
    SLOGE("e");
    ASSERT_EQ(lines_.size(), 5u);
    EXPECT_EQ(lines_[0].prio, ANDROID_LOG_ERROR);
    EXPECT_EQ(lines_[0].msg, "slog 1");
    EXPECT_EQ(lines_[0].tag, "LogTest");
    EXPECT_EQ(lines_[1].prio, ANDROID_LOG_WARN);
    EXPECT_EQ(lines_[2].prio, ANDROID_LOG_INFO);
    EXPECT_EQ(lines_[3].prio, ANDROID_LOG_DEBUG);
    EXPECT_EQ(lines_[4].prio, ANDROID_LOG_ERROR);
}

TEST_F(Captured, NdkCalls) {
    __android_log_print(ANDROID_LOG_INFO, "Ndk", "n=%d", 5);
    __android_log_write(ANDROID_LOG_WARN, "Ndk", "plain %d text");
    __android_log_buf_print(LOG_ID_SYSTEM, ANDROID_LOG_ERROR, "Ndk", "buf %s", "x");
    __android_log_buf_write(LOG_ID_MAIN, ANDROID_LOG_DEBUG, nullptr, nullptr);
    ALOG(LOG_INFO, "Alog", "alog %d", 3);
    LOG_PRI(ANDROID_LOG_ERROR, "Pri", "pri");
    ASSERT_EQ(lines_.size(), 6u);
    EXPECT_EQ(lines_[0].msg, "n=5");
    EXPECT_EQ(lines_[1].msg, "plain %d text");
    EXPECT_EQ(lines_[2].msg, "buf x");
    EXPECT_EQ(lines_[3].tag, "");
    EXPECT_EQ(lines_[4].tag, "Alog");
    EXPECT_EQ(lines_[4].prio, ANDROID_LOG_INFO);
    EXPECT_EQ(lines_[5].tag, "Pri");
}

TEST_F(Captured, LongMessagesAreWhole) {
    const std::string big(5000, 'q');
    ALOGI("%s|", big.c_str());
    ASSERT_EQ(lines_.size(), 1u);
    EXPECT_EQ(lines_[0].msg, big + "|");
}

TEST_F(Captured, LogNdebugAsOnAndroid) {
    EXPECT_EQ(LOG_NDEBUG, 0);  // this file: no NDEBUG
    EXPECT_EQ(logNdebug_on(), 0);
    EXPECT_EQ(logNdebug_off(), 1);
    EXPECT_EQ(logNdebug_default(), 1);  // NDEBUG and no LOG_NDEBUG

    int evaluated = 0;
    logVerbose_on(&evaluated);
    EXPECT_EQ(evaluated, 4);
    ASSERT_EQ(lines_.size(), 4u);
    EXPECT_EQ(lines_[0].prio, ANDROID_LOG_VERBOSE);
    EXPECT_EQ(lines_[0].tag, "VerboseOn");
    EXPECT_EQ(lines_[0].msg, "v 1");
    EXPECT_EQ(lines_[3].msg, "s_if 4");

    lines_.clear();
    evaluated = 0;
    logVerbose_off(&evaluated);
    logVerbose_default(&evaluated);
    EXPECT_EQ(evaluated, 0);  // compiled out: not even the arguments run
    EXPECT_TRUE(lines_.empty());
}

TEST_F(Captured, MinPriorityFilters) {
    nanocompat::setLogMinPriority(ANDROID_LOG_WARN);
    ALOGI("dropped");
    ALOGW("kept");
    ASSERT_EQ(lines_.size(), 1u);
    EXPECT_EQ(lines_[0].msg, "kept");
    EXPECT_EQ(__android_log_is_loggable(ANDROID_LOG_INFO, "x", ANDROID_LOG_INFO), 0);
    EXPECT_EQ(__android_log_is_loggable(ANDROID_LOG_ERROR, "x", ANDROID_LOG_INFO), 1);
    EXPECT_FALSE(android_testLog(ANDROID_LOG_DEBUG, "x"));
}

TEST_F(Captured, LineFormatAndMultiLineMessages) {
    compat_test::ScratchDir dir;
    const std::string path = dir / "nano.log";
    nanocompat::setLogFile(path);
    ALOGI("one");
    ALOGW("first\nsecond\n");
    __android_log_write(ANDROID_LOG_ERROR, "T", "");
    const std::vector<std::string> got = splitLines(compat_test::readFile(path));
    ASSERT_EQ(got.size(), 4u);
    EXPECT_TRUE(hasPrefix(got[0], 'I', "LogTest: one")) << got[0];
    EXPECT_TRUE(hasPrefix(got[1], 'W', "LogTest: first")) << got[1];
    EXPECT_TRUE(hasPrefix(got[2], 'W', "LogTest: second")) << got[2];
    EXPECT_TRUE(hasPrefix(got[3], 'E', "T: ")) << got[3];
}

TEST_F(Captured, RingFileKeepsTwoHalves) {
    compat_test::ScratchDir dir;
    const std::string path = dir / "ring.log";
    nanocompat::setLogFile(path, 2000);
    for (int i = 0; i < 200; i++) ALOGI("line %03d of the ring test", i);
    struct stat cur, old;
    ASSERT_EQ(stat(path.c_str(), &cur), 0);
    ASSERT_EQ(stat((path + ".1").c_str(), &old), 0);
    EXPECT_LE(cur.st_size, 1000);
    EXPECT_LE(old.st_size, 1000);
    EXPECT_GT(old.st_size, 900);
    const std::string text = compat_test::readFile(path);
    EXPECT_NE(text.find("line 199 of the ring test"), std::string::npos);
}

// Nano's log folder is its own now (log/nano), so a link or a FIFO can be planted where the ring
// file goes: the ring drops it and makes its file, never writing through the link and never
// waiting on the FIFO (the alarm ends the test if it does).
TEST_F(Captured, RingFileDropsAPlantedLinkOrFifo) {
    compat_test::ScratchDir dir;
    const std::string victim = dir / "victim";
    const std::string path = dir / "nano.log";
    ASSERT_EQ(symlink(victim.c_str(), path.c_str()), 0);
    nanocompat::setLogFile(path);
    ALOGI("through no link");
    struct stat st;
    EXPECT_NE(stat(victim.c_str(), &st), 0);  // nothing was made through the link
    EXPECT_NE(compat_test::readFile(path).find("through no link"), std::string::npos);

    nanocompat::setLogFile("");
    ASSERT_EQ(unlink(path.c_str()), 0);
    ASSERT_EQ(mkfifo(path.c_str(), 0644), 0);
    alarm(20);
    nanocompat::setLogFile(path);
    ALOGI("past no fifo");
    alarm(0);
    ASSERT_EQ(stat(path.c_str(), &st), 0);
    EXPECT_TRUE(S_ISREG(st.st_mode));
    EXPECT_NE(compat_test::readFile(path).find("past no fifo"), std::string::npos);
}

TEST_F(Captured, StderrGetsOneLinePerLine) {
    std::string err;
    const int status = runChild([] { ALOGW("to %s", "stderr"); }, &err);
    ASSERT_TRUE(WIFEXITED(status));
    const std::vector<std::string> got = splitLines(err);
    ASSERT_EQ(got.size(), 1u) << err;
    EXPECT_TRUE(hasPrefix(got[0], 'W', "LogTest: to stderr")) << err;
}

// As thimsy-session starts Nano: stdout and stderr appended to the ring file itself.
TEST_F(Captured, RingFileThatIsStderrGetsEachLineOnceAndKeepsStdio) {
    compat_test::ScratchDir dir;
    const std::string path = dir / "nano.log";
    std::string unused;
    const int status = runChild(
        [&path] {
            const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            close(fd);
            nanocompat::setLogFile(path, 2000);
            for (int i = 0; i < 100; i++) {
                ALOGI("line %03d of the ring test", i);
                dprintf(STDERR_FILENO, "stderr %03d\n", i);   // a child's or stdio's own output
            }
            ALOGI("last");
            dprintf(STDERR_FILENO, "after the last\n");
        },
        &unused);
    ASSERT_TRUE(WIFEXITED(status));
    const std::string cur = compat_test::readFile(path);
    const std::string old = compat_test::readFile(path + ".1");
    const std::string both = old + cur;
    size_t n = 0;
    for (size_t at = both.find("line 099 of the ring test"); at != std::string::npos;
         at = both.find("line 099 of the ring test", at + 1))
        n++;
    EXPECT_EQ(n, 1u) << both;
    // Stderr followed the rotations: its last write is in the current half, and the halves stay
    // bounded although stdio wrote to them too.
    EXPECT_NE(cur.find("after the last"), std::string::npos) << cur;
    struct stat st;
    ASSERT_EQ(stat(path.c_str(), &st), 0);
    EXPECT_LE(st.st_size, 1100);
    ASSERT_EQ(stat((path + ".1").c_str(), &st), 0);
    EXPECT_LE(st.st_size, 1100);
}

TEST_F(Captured, AlwaysFatalAborts) {
    std::string err;
    int status = runChild([] { LOG_ALWAYS_FATAL("boom %d", 42); }, &err);
    ASSERT_TRUE(WIFSIGNALED(status));
    EXPECT_EQ(WTERMSIG(status), SIGABRT);
    EXPECT_NE(err.find(" F LogTest: boom 42"), std::string::npos) << err;

    err.clear();
    status = runChild([] { LOG_ALWAYS_FATAL_IF(1 + 1 == 2, "math %s", "works"); }, &err);
    ASSERT_TRUE(WIFSIGNALED(status));
    EXPECT_NE(err.find("Assertion failed: 1 + 1 == 2: math works"), std::string::npos) << err;

    err.clear();
    status = runChild([] { LOG_ALWAYS_FATAL_IF(true); }, &err);
    ASSERT_TRUE(WIFSIGNALED(status));
    EXPECT_NE(err.find("Assertion failed: true"), std::string::npos) << err;

    err.clear();
    status = runChild([] { __android_log_assert("cond", "Tag", "msg %d", 1); }, &err);
    ASSERT_TRUE(WIFSIGNALED(status));
    EXPECT_NE(err.find("F Tag: Assertion failed: cond: msg 1"), std::string::npos) << err;

    LOG_ALWAYS_FATAL_IF(false, "not fatal");  // and this process goes on
    LOG_FATAL_IF(false);
}

// The end of Nano's main: the status given, what was printed written, and no static object destroyed
// under the threads left behind.
TEST(Log, EndProcessLeavesTheGlobalsAlone) {
    std::string err;
    const int status = runChild(
            [] {
                static struct Global {
                    ~Global() { fputs("destroyed", stderr); }
                } global;
                (void)global;
                static char buf[256];
                setvbuf(stderr, buf, _IOFBF, sizeof(buf));
                fputs("the last line", stderr);
                nanocompat::endProcess(7);
            },
            &err);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 7);
    EXPECT_EQ(err, "the last line");
}

// A launch while a worker still reads a gamelist from a share that stopped answering: the worker holds
// its stream's lock, and the end of Nano must not wait for it (the session drops the launch after 5 s).
TEST(Log, EndProcessDoesNotWaitForAWorkerInsideAFileRead) {
    std::string err;
    const int status = runChild(
            [] {
                alarm(20);  // ends the child if it waits
                int fds[2];
                if (pipe(fds) != 0) _exit(1);
                FILE* silent = fdopen(fds[0], "r");  // nothing is ever written to it
                if (silent == nullptr) _exit(2);
                std::thread([silent] { (void)fgetc(silent); }).detach();
                while (ftrylockfile(silent) == 0) {  // until the worker is inside its read
                    funlockfile(silent);
                    usleep(1000);
                }
                dup2(STDERR_FILENO, STDOUT_FILENO);
                fputs("printed", stdout);
                nanocompat::endProcess(7);
            },
            &err);
    ASSERT_TRUE(WIFEXITED(status)) << "ended by signal " << WTERMSIG(status);
    EXPECT_EQ(WEXITSTATUS(status), 7);
    EXPECT_EQ(err, "printed");
}
