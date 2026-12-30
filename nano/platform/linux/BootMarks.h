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

// rcD's breadcrumbs in /run/thimsy/boot (linux/docs/init.md): deferred-start before the first
// deferred script and deferred-done after the last, stamped with the seconds since boot as
// /proc/uptime gives them. They stay for the boot, so a later Nano finds them there. Shared by
// Volumes (the boot's first drive scan) and SetupInstall (the wizard's installing step waits for
// the same signal, parity-01); S00base makes the folder at every boot, root's and 0755, so Nano
// only reads.
#pragma once

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include <thimsy/boot_marks.h>

namespace nanolinux {

struct DeferredMarks {
    bool folder = false;     // the breadcrumbs' folder is there (S00base makes it at every boot)
    bool done = false;       // deferred-done is there (rcD finished; the session may not have read yet)
    bool sessionDone = false;  // the session's sys.thimsy.boot.deferred_done is "1" (rcD reaped)
    bool portsDone = false;  // ports-done is there: D61ports' work has ended, well or not
    double startedAt = -1;   // deferred-start's stamp; below 0 when it is not there or holds no number
    double now = 0;          // the seconds since boot now
};

// How long after deferred-start a missing deferred-done is waited for: an rcD that was killed, or
// hangs in a script, must not hold the drive list or the setup wizard up for the whole boot. The
// session gives its key up by the same number (libthimsy's thimsy/boot_marks.h).
using thimsy::bootmarks::kDeferredGiveUpSec;

// The seconds since boot: CLOCK_BOOTTIME, the clock /proc/uptime shows and the breadcrumbs are
// stamped with; 0 when it cannot be read.
inline double bootSeconds() {
    struct timespec t;
    if (clock_gettime(CLOCK_BOOTTIME, &t) != 0) return 0;
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

// The breadcrumbs in `dir` as they are now, `now` being the seconds since boot and `sessionDone`
// the session's deferred-done key.
inline DeferredMarks readDeferredMarks(const std::string& dir, double now, bool sessionDone = false) {
    DeferredMarks m;
    m.now = now;
    m.sessionDone = sessionDone;
    struct stat st;
    m.folder = stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    if (!m.folder) return m;
    m.done = access((dir + "/" + thimsy::bootmarks::kDeferredDone).c_str(), F_OK) == 0;
    m.portsDone = access((dir + "/" + thimsy::bootmarks::kPortsDone).c_str(), F_OK) == 0;
    if (!m.done) {
        const int fd = ::open((dir + "/" + thimsy::bootmarks::kDeferredStart).c_str(), O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            char buf[64] = {};
            const ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
            ::close(fd);
            if (n > 0) {
                char* end = nullptr;
                const double at = strtod(buf, &end);
                if (end != buf && at >= 0) m.startedAt = at;
            }
        }
    }
    return m;
}

// The boot's first drive scan has happened: the session's key says so (sessionDone; the session
// sets it when it reaps rcD, after it has read the uevents that were waiting, D60firstboot's new
// games drive among them). rcD's deferred-done breadcrumb alone does not count: it is written
// before the session's loop has read that event (CU-SESSION-ROWS). Also, so that nothing waits
// for a signal that cannot come: when the folder is missing (no init of Thimsy's writes
// breadcrumbs here), and when rcD started more than kDeferredGiveUpSec ago (killed, or hung in a
// script, or a session that died before it could reap it).
inline bool firstScanDoneIn(const DeferredMarks& m) {
    if (m.sessionDone || !m.folder) return true;
    return m.startedAt >= 0 && m.now - m.startedAt > kDeferredGiveUpSec;
}

}  // namespace nanolinux
