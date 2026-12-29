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

// The firmware FileOps (platform/seams/FileOps.h; CU-HTTP-SEAM): the programs NanoMenuEsdeMenu.cpp's
// theme installer ran through esdeRunProc before the seam, with the same arguments:
//
//   /system/bin/mkdir -p DIR          /system/bin/rm -rf PATH          /system/bin/mv FROM TO
//   /system/bin/chown [-R] system:system PATH                          /system/bin/restorecon [-R] PATH
//
// Each runs by fork and execv (no shell), its stdout and stderr appended to Options::diagLog (the
// installer passes its /data/local/tmp/esde_dl.log), and the call returns whether it exited 0. Nano's
// own process creates nothing here, so the files get the programs' SELinux contexts as before. The
// theme installer (NanoEsdeThemeDownload.h, from NanoMenuEsdeMenu.cpp) calls it since ESDE-THEMES.

#define LOG_TAG "GammaOSNano"

#include "platform/seams/FileOps.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <log/log.h>

namespace nanoseam {
namespace fileops {

namespace {

// fork/exec argv, stdout and stderr to `log` (or /dev/null); the exit status, -1 on a spawn failure,
// an abnormal end or a program still running after timeoutMs (> 0; then it is killed). The child
// runs at the normal priority, as NanoSdMove's runArgv ran nano-144's restorecon: a caller on the
// render thread's real-time priority would otherwise stall system_server. Failures are logged, as
// esdeRunProc logged them.
int run(const std::vector<std::string>& argv, const std::string& log, int timeoutMs = 0) {
    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const std::string& s : argv) cargv.push_back(const_cast<char*>(s.c_str()));
    cargv.push_back(nullptr);
    const char* out = log.empty() ? "/dev/null" : log.c_str();
    const int flags = log.empty() ? O_WRONLY : (O_WRONLY | O_CREAT | O_APPEND);
    const pid_t pid = fork();
    if (pid < 0) {
        ALOGE("fileops: fork failed: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {   // only async-signal-safe calls here
        const sched_param sp = {};
        sched_setscheduler(0, SCHED_OTHER, &sp);
        setpriority(PRIO_PROCESS, 0, 0);
        const int fd = open(out, flags, 0644);
        if (fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO) close(fd);
        }
        execv(cargv[0], cargv.data());
        _exit(127);
    }
    int status = 0;
    if (timeoutMs > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        const int64_t end = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 + timeoutMs;
        for (;;) {
            const pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid) break;
            if (r < 0 && errno != EINTR) return -1;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            if ((int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 >= end) {
                kill(pid, SIGKILL);
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
                }
                ALOGW("fileops: '%s' still running after %d ms, stopped", argv.empty() ? "?" : argv[0].c_str(),
                      timeoutMs);
                return -1;
            }
            usleep(20000);
        }
    } else {
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
    const int rc = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (rc != 0) ALOGW("fileops: '%s' exited rc=%d", argv.empty() ? "?" : argv[0].c_str(), rc);
    return rc;
}

}  // namespace

bool makeDirs(const std::string& path, const Options& opt) {
    if (path.empty()) return false;
    return run({"/system/bin/mkdir", "-p", path}, opt.diagLog) == 0;
}

bool removeTree(const std::string& path, const Options& opt) {
    if (!removablePath(path)) {
        ALOGW("fileops: refused to remove '%s'", path.c_str());
        return false;
    }
    return run({"/system/bin/rm", "-rf", path}, opt.diagLog) == 0;
}

bool moveTo(const std::string& from, const std::string& to, const Options& opt) {
    if (from.empty() || to.empty()) return false;
    return run({"/system/bin/mv", from, to}, opt.diagLog) == 0;
}

bool fixOwnership(const std::string& path, Owner owner, bool recursive, const Options& opt) {
    if (path.empty()) return false;
    bool ok = true;
    if (owner == Owner::System) {
        std::vector<std::string> chown = {"/system/bin/chown"};
        if (recursive) chown.push_back("-R");
        chown.push_back("system:system");
        chown.push_back(path);
        ok = run(chown, opt.diagLog) == 0;
    }
    std::vector<std::string> label = {"/system/bin/restorecon"};
    if (recursive) label.push_back(inAppData(path) ? "-RD" : "-R");
    label.push_back(path);
    return run(label, opt.diagLog, opt.timeoutMs) == 0 && ok;
}

}  // namespace fileops
}  // namespace nanoseam
