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

// owner54-7: the image's YabaSanshiro 2 build in place of an older one (NanoAppRefresh.h), at the home, as the
// MaliSX2 refresh runs (NanoMenuMaliSx2.cpp): when the home starts and each time the overlay home is back after a
// game, never while a game starts or runs, one run at a time in a thread of its own. Once nothing is left it
// does not run again in this process; a running app or a game that started is tried at the next home, a failed
// install at most kMaxFailures times a process.

#define LOG_TAG "NanoMenu"

#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <mutex>
#include <string>
#include <thread>

#include <cutils/properties.h>
#include <utils/Log.h>

#include "NanoAppRefresh.h"
#include "NanoHakuxSetup.h"
#include "NanoMenu.h"
#include "NanoMenuUtils.h"
#include "NanoSdMove.h"

namespace android {
namespace nanoapprefresh {

namespace {

constexpr int kMaxFailures = 3;
std::mutex sLock;
bool sBusy = false;      // guarded by sLock
bool sSettled = false;   // guarded by sLock
int sFailures = 0;       // guarded by sLock
std::string sInstalling; // guarded by sLock: the package pm is installing now, "" none

bool gameStarting() { return property_get_bool("sys.gammaos.nano.app_launched", false); }

// The package manager is up (a cold boot starts the home first).
bool bootDone() {
    for (int i = 0; i < 120; i++) {
        if (gameStarting()) return false;
        if (property_get_bool("sys.boot_completed", false)) return true;
        sleep(1);
    }
    return false;
}

bool readSmall(const std::string& path, std::string* out) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    out->clear();
    char buf[8192];
    ssize_t n;
    while ((n = read(fd, buf, sizeof buf)) > 0 && out->size() < (1u << 20)) out->append(buf, (size_t)n);
    close(fd);
    return n == 0;
}

// Byte for byte, in chunks (two APKs of some 20 MB, once a process).
bool sameBytes(const std::string& a, const std::string& b) {
    struct stat sa, sb;
    if (stat(a.c_str(), &sa) != 0 || stat(b.c_str(), &sb) != 0) return false;
    if (sa.st_size != sb.st_size) return false;
    const int fa = open(a.c_str(), O_RDONLY | O_CLOEXEC), fb = open(b.c_str(), O_RDONLY | O_CLOEXEC);
    bool same = fa >= 0 && fb >= 0;
    static char ba[1 << 16], bb[1 << 16];
    while (same) {
        const ssize_t na = read(fa, ba, sizeof ba), nb = read(fb, bb, sizeof bb);
        if (na != nb || na < 0) { same = false; break; }
        if (na == 0) break;
        same = memcmp(ba, bb, (size_t)na) == 0;
    }
    if (fa >= 0) close(fa);
    if (fb >= 0) close(fb);
    return same;
}

}  // namespace

void appRefreshFollow() {
    {
        std::lock_guard<std::mutex> lk(sLock);
        if (sBusy || sSettled || sFailures >= kMaxFailures) return;
        if (gameStarting()) return;
        sBusy = true;
    }
    std::thread([]() {
        nanoThreadNormalPriority();
        // Below the home's own I/O (the service runs at the real-time I/O class): the idle class, as the M64Plus
        // FZ library's reading (NanoMenuRomSeed.cpp).
        constexpr int kIoprioWhoProcess = 1, kIoprioClassShift = 13, kIoprioClassIdle = 3;
        syscall(SYS_ioprio_set, kIoprioWhoProcess, (int)gettid(), kIoprioClassIdle << kIoprioClassShift);
        Outcome outcome = Outcome::kWaiting;
        if (bootDone()) {
            Env env;
            env.readFile = readSmall;
            env.exists = [](const std::string& p) { return access(p.c_str(), R_OK) == 0; };
            env.run = [](const std::vector<std::string>& args, std::string* out, int timeoutMs) {
                return runArgv(args, out, timeoutMs);
            };
            env.sameBytes = sameBytes;
            env.running = [](const std::string& pkg) { return nanohakux::packageRunning(pkg); };
            env.stop = gameStarting;
            env.installing = [](const std::string& pkg) {
                std::lock_guard<std::mutex> lk(sLock);
                sInstalling = pkg;
            };
            const Report r = refresh(env);
            for (const auto& n : r.notes) ALOGI("apps: %s", n.c_str());
            outcome = r.outcome;
        }
        std::lock_guard<std::mutex> lk(sLock);
        sBusy = false;
        if (outcome == Outcome::kNothing || outcome == Outcome::kDone) sSettled = true;
        if (outcome == Outcome::kFailed) sFailures++;
    }).detach();
}

void waitWhileInstalling(const std::string& pkg, int maxMs) {
    for (int waited = 0; waited < maxMs; waited += 100) {
        {
            std::lock_guard<std::mutex> lk(sLock);
            if (pkg.empty() || sInstalling != pkg) return;
        }
        if (waited == 0) ALOGI("apps: %s is being brought to the image's build; its launch waits", pkg.c_str());
        usleep(100 * 1000);
    }
}

}  // namespace nanoapprefresh
}  // namespace android
