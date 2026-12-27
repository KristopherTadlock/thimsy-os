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

// thimsy-sharefs: one WebDAV or FTP share as a FUSE file system (README.md). thimsy-session's Shares
// module starts it as nano for a switched-on slot, with the opened /dev/fuse, the password, a
// status pipe and a "go" pipe (linux/src/thimsy-session/src/io/ShareIo.h):
//   1. read the password to its end;
//   2. reach the share's folder and sign in; on failure exit 20 + the error (ShareTypes.h);
//   3. write "probed" on the status pipe and wait for "go" (the session mounts in between);
//   4. serve the mount until it is taken down or a signal ends it; exit 0.
// Its log lines go to stderr, which the session appends to /run/thimsy/log/shares.log. Never the
// password: it is only in memory and in libcurl's handle.

#include <curl/curl.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

#include "Backend.h"
#include "FsCore.h"
#include "FuseGlue.h"
#include "Options.h"
#include "ShareTypes.h"
#include "Url.h"

using namespace thimsysharefs;

namespace {

int gSlot = 0;

void say(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char* fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    fprintf(stderr, "thimsy-sharefs[%d]: %s\n", gSlot, msg);
}

// The password: at most a few dozen bytes (Nano's limit is 45), read until the session's end of it.
bool readAll(int fd, std::string* out) {
    char buf[256];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return false;
        if (n == 0) return true;
        out->append(buf, static_cast<size_t>(n));
        if (out->size() > 4096) return false;
    }
}

bool writeAll(int fd, const std::string& s) {
    size_t done = 0;
    while (done < s.size()) {
        const ssize_t n = write(fd, s.data() + done, s.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += static_cast<size_t>(n);
    }
    return true;
}

// The session's line once it has mounted: "go". Anything else (its end of the pipe closed) means
// it did not mount.
std::string readLine(int fd) {
    std::string line;
    char c = 0;
    for (;;) {
        const ssize_t n = read(fd, &c, 1);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || c == '\n') return line;
        line.push_back(c);
        if (line.size() > 64) return line;
    }
}

// What a client before this one left in the spool folder (its files are unlinked as soon as they
// are made, so only a crash between the two leaves one).
void clearSpool(const std::string& dir) {
    if (dir.empty()) return;
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return;
    while (struct dirent* e = readdir(d)) {
        if (strncmp(e->d_name, "write-", 6) == 0) unlinkat(dirfd(d), e->d_name, 0);
    }
    closedir(d);
}

int64_t monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

void wipe(std::string* s) {
    volatile char* p = s->empty() ? nullptr : &(*s)[0];
    for (size_t i = 0; p != nullptr && i < s->size(); i++) p[i] = 0;
    s->clear();
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) args.push_back(argv[i]);
    Options o;
    std::string err;
    if (!parseOptions(args, &o, &err)) {
        fprintf(stderr, "thimsy-sharefs: %s\n%s", err.c_str(), usage().c_str());
        return exitCodeFor(Error::Failed);
    }
    gSlot = o.slot;
    // No core file and no ptrace by another process of the same user: the password is in memory.
    prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
    signal(SIGPIPE, SIG_IGN);
    if (o.passwordFd >= 0) {
        const bool ok = readAll(o.passwordFd, &o.password);
        close(o.passwordFd);
        // The session writes the bytes alone; a person at a shell ends them with a newline, which a
        // share's password never has (the session refuses one).
        while (!o.password.empty() && (o.password.back() == '\n' || o.password.back() == '\r'))
            o.password.pop_back();
        if (!ok) {
            say("cannot read the password");
            wipe(&o.password);
            return exitCodeFor(Error::Failed);
        }
    }
    if (geteuid() == 0 && !o.probeOnly) {
        // It parses what a server sends: never as root (CU-WEBDAV-2). A person at a root shell may
        // still probe.
        say("refusing to run as root: thimsy-session starts it as nano");
        wipe(&o.password);
        return exitCodeFor(Error::Failed);
    }

    const Endpoint ep = endpointFor(o);
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
        say("libcurl could not start");
        return exitCodeFor(Error::Failed);
    }
    std::unique_ptr<Backend> backend = o.protocol == Protocol::Webdav ? makeDavBackend(o) : makeFtpBackend(o);
    std::string detail;
    const Error e = backend->probe(&detail);
    if (e != Error::None) {
        say("share %d (%s): cannot reach %s: %s (%s)", o.slot, o.name.c_str(), urlOf(ep, "/", true).c_str(),
            errorKey(e), detail.c_str());
        if (o.probeOnly) printf("%s\n", errorKey(e));
        backend.reset();
        wipe(&o.password);
        curl_global_cleanup();
        return exitCodeFor(e);
    }
    say("share %d (%s): %s answered", o.slot, o.name.c_str(), urlOf(ep, "/", true).c_str());
    if (o.probeOnly) {
        printf("ok\n");
        backend.reset();
        wipe(&o.password);
        curl_global_cleanup();
        return 0;
    }

    clearSpool(o.spoolDir);
    const bool told = writeAll(o.statusFd, "probed\n");
    close(o.statusFd);
    const std::string go = told ? readLine(o.goFd) : std::string();
    close(o.goFd);
    if (go != "go") {
        // The session did not mount (it failed, or it is stopping): nothing to serve.
        say("share %d: no mount to serve", o.slot);
        backend.reset();
        wipe(&o.password);
        curl_global_cleanup();
        return 0;
    }

    FsOptions fo;
    fo.readOnly = o.readOnly;
    fo.spoolDir = o.spoolDir;
    fo.uid = getuid();
    fo.gid = o.gid >= 0 ? static_cast<gid_t>(o.gid) : getgid();
    int r = 0;
    {
        FsCore fs(*backend, fo, monotonicMs);
        r = runFuse(fs, o.fuseFd);
        if (fs.openHandles() > 0) say("share %d: %zu files were still open", o.slot, fs.openHandles());
    }
    // The descriptor is libfuse's now (its session closes it); the process ends here anyway.
    say("share %d: %s", o.slot, r == 0 ? "the mount was taken down" : strerror(-r));
    backend.reset();
    wipe(&o.password);
    curl_global_cleanup();
    return r == 0 ? 0 : exitCodeFor(Error::Failed);
}
