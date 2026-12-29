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

// The firmware's Http (platform/firmware/Http.cpp) with a shell script in place of /system/bin/curl and
// /system/bin/gammaos-net: the words it starts them with, the priority they run at, and what is left
// of them after a stop. Each script gets the program's path as $1 and the program's words after it.

#include <sched.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "headless_test_util.h"
#include "platform/seams/Http.h"

namespace {

using headless_test::TmpDir;
using headless_test::readFile;
using headless_test::writeFile;
using nanoseam::http::Request;
using nanoseam::http::Response;
using nanoseam::http::Status;

char gScript[4096];

// What the child was when it reached execv, in memory shared with it.
struct AtExec {
    int policy;
    pid_t pid;
    pid_t group;
};
AtExec* gAtExec = nullptr;

bool useScript(const TmpDir& dir, const std::string& text) {
    if (!gAtExec) {
        void* m = mmap(nullptr, sizeof(AtExec), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) return false;
        gAtExec = static_cast<AtExec*>(m);
    }
    *gAtExec = AtExec{-1, 0, 0};
    const std::string path = dir / "program.sh";
    if (path.size() >= sizeof(gScript)) return false;
    memcpy(gScript, path.c_str(), path.size() + 1);
    return writeFile(path, text);
}

int64_t nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

Request requestFor(const std::string& url) {
    Request r;
    r.url = url;
    return r;
}

}  // namespace

// In the forked child: nothing here allocates.
extern "C" int __real_execv(const char* path, char* const argv[]);
extern "C" int __wrap_execv(const char* path, char* const argv[]) {
    gAtExec->policy = sched_getscheduler(0);
    gAtExec->pid = getpid();
    gAtExec->group = getpgrp();
    static char sh[] = "sh";
    char* words[64] = {sh, gScript, const_cast<char*>(path)};
    size_t n = 3;
    for (size_t i = 1; argv[i] && n < 63; i++) words[n++] = argv[i];
    words[n] = nullptr;
    return __real_execv("/bin/sh", words);
}

// A channel's address with a placeholder in it: without -g the curl program takes [] for a range of
// addresses and {} for a list of them, and the channel never plays.
TEST(FirmwareHttp, CurlGetsTheAddressAsItIs) {
    TmpDir dir;
    ASSERT_TRUE(useScript(dir, "printf '%s\\n' \"$@\"\n"));
    Request req = requestFor("https://tv.example/live.m3u8?device=[DEVICE_ID]&size={W}x{H}");
    req.userAgent = "gammaos-nano-iptv";
    req.failOnError = true;
    req.acceptIcy = true;
    req.headers = {"Icy-MetaData: 0"};
    req.rangeFirst = 0;
    req.rangeLast = 8191;
    req.timeoutSec = 8;
    std::string body;
    const Response r = nanoseam::http::get(req, &body, 4096);
    EXPECT_TRUE(r.ok());
    EXPECT_EQ(body,
              "/system/bin/curl\n-s\n-g\n-f\n-L\n--max-time\n8\n--http0.9\n-H\nIcy-MetaData: 0\n-r\n0-8191\n"
              "-A\ngammaos-nano-iptv\nhttps://tv.example/live.m3u8?device=[DEVICE_ID]&size={W}x{H}\n");
}

TEST(FirmwareHttp, TheProgramsExitDecides) {
    TmpDir dir;
    ASSERT_TRUE(useScript(dir, "exit 22\n"));
    std::string body;
    const Response r = nanoseam::http::get(requestFor("http://h/x"), &body, 4096);
    EXPECT_TRUE(r.status == Status::HttpError);
    EXPECT_EQ(r.transportCode, 22);
}

// A list's address that is an endless stream ends with curl's --max-time: that bytes had come tells it from a
// network that is away (NanoMediaFetch.h's fetchList).
TEST(FirmwareHttp, ADownloadThatRanOutOfTimeSaysWhatHadCome) {
    TmpDir dir;
    const std::string path = dir / "list.tmp";
    ASSERT_TRUE(useScript(dir, "while [ \"$1\" != -o ]; do shift; done\nprintf 12345 > \"$2\"\nexit 28\n"));
    Response r = nanoseam::http::download(requestFor("http://h/live"), path);
    EXPECT_TRUE(r.status == Status::Timeout);
    EXPECT_EQ(r.bytes, 5);
    unlink(path.c_str());
    ASSERT_TRUE(useScript(dir, "exit 28\n"));
    r = nanoseam::http::download(requestFor("http://h/live"), path);
    EXPECT_TRUE(r.status == Status::Timeout);
    EXPECT_EQ(r.bytes, 0);
}

// The theme downloader's worker starts from the render thread and has its real-time priority. A test
// cannot have that one without root: SCHED_BATCH stands for it.
TEST(FirmwareHttp, TheProgramRunsAtTheNormalPriorityInItsOwnGroup) {
    TmpDir dir;
    ASSERT_TRUE(useScript(dir, "exit 0\n"));
    const sched_param sp = {};
    ASSERT_EQ(sched_setscheduler(0, SCHED_BATCH, &sp), 0);
    Request req = requestFor("https://h/theme.zip");
    req.systemNetwork = true;
    const Response r = nanoseam::http::download(req, dir / "theme.zip");
    EXPECT_EQ(sched_getscheduler(0), SCHED_BATCH);  // the caller's own stays
    sched_setscheduler(0, SCHED_OTHER, &sp);
    EXPECT_TRUE(r.ok());
    EXPECT_EQ(gAtExec->policy, SCHED_OTHER);
    EXPECT_GT(gAtExec->pid, 0);
    EXPECT_EQ(gAtExec->group, gAtExec->pid);
}

// gammaos-net in a binder call takes no notice of SIGTERM: the stop still returns. The script ends by
// itself after 30 s, so a stop that only waits fails here instead of hanging.
TEST(FirmwareHttp, ACancelReturnsWhenTheProgramIgnoresSigterm) {
    TmpDir dir;
    ASSERT_TRUE(useScript(dir,
                          "trap '' TERM\necho x\ni=0\n"
                          "while [ $i -lt 30 ]; do sleep 1; i=$((i+1)); done\n"));
    std::string body;
    const int64_t start = nowMs();
    const Response r = nanoseam::http::get(requestFor("http://h/x"), &body, 4096, [&body] { return !body.empty(); });
    EXPECT_TRUE(r.status == Status::Cancelled);
    EXPECT_EQ(r.transportCode, -1);
    EXPECT_LT(nowMs() - start, 20000);
}

// The helper is a script with the real downloader under it. A part left running after a cancel would
// write its file over what is there, or over what the next download fetched.
TEST(FirmwareHttp, ACancelLeavesNothingOfTheHelperRunning) {
    TmpDir dir;
    const std::string path = dir / "theme.zip";
    ASSERT_TRUE(writeFile(path, "old"));
    ASSERT_TRUE(useScript(dir,
                          "( trap '' TERM; sleep 4; echo late > \"$4.part\"; mv \"$4.part\" \"$4\" ) &\n"
                          "echo half > \"$4.part\"\nwait\n"));
    Request req = requestFor("https://h/theme.zip");
    req.systemNetwork = true;
    req.timeoutSec = 0;
    bool begun = false;
    const Response r = nanoseam::http::download(
        req, path, [&begun](int64_t, int64_t) { begun = true; }, [&begun] { return begun; });
    EXPECT_TRUE(r.status == Status::Cancelled);
    usleep(5000000);   // past the late write
    EXPECT_EQ(readFile(path), "old");
    EXPECT_NE(access((path + ".part").c_str(), F_OK), 0);
}
