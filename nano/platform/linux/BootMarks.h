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
// Volumes (the first drive scan) and SetupInstall (the wizard's installing step, parity-01);
// S00base makes the folder at every boot, root's and 0755, so Nano only reads.
#pragma once

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace nanolinux {

struct DeferredMarks {
    bool folder = false;     // the breadcrumbs' folder is there (S00base makes it at every boot)
    bool done = false;       // deferred-done is there
    double startedAt = -1;   // deferred-start's stamp; below 0 when it is not there or holds no number
    double now = 0;          // the seconds since boot now
};

// The breadcrumbs in `dir` as they are now, `now` being the seconds since boot.
inline DeferredMarks readDeferredMarks(const std::string& dir, double now) {
    DeferredMarks m;
    m.now = now;
    struct stat st;
    m.folder = stat(dir.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
    if (!m.folder) return m;
    m.done = access((dir + "/deferred-done").c_str(), F_OK) == 0;
    if (!m.done) {
        const int fd = ::open((dir + "/deferred-start").c_str(), O_RDONLY | O_CLOEXEC);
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

}  // namespace nanolinux
