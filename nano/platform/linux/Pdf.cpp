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

// Linux's PDF renderer (platform/seams/Pdf.h, PdfLinux.h; CU-PDF, linux/docs/manuals.md):
// thimsy-pdf-render, one process per open manual.
//
// The helper is started with posix_spawn (the platform's own process start, OA-5: never through the
// shell gate) as Nano's user, with its standard input and output on one end of a socket pair and
// standard error on Nano's. A socket, not two pipes, so a write to a helper that died fails with
// EPIPE (send with MSG_NOSIGNAL) instead of raising SIGPIPE in Nano. The helper lowers its own
// limits and asks the OOM killer to take it first (linux/src/thimsy-pdf-render, main.cpp), so a
// damaged manual costs the helper, never Nano.
//
// Nothing here runs on the render thread or per frame: the viewer's worker opens, renders and closes
// (NanoMenuPdf.cpp), and nothing at all runs while no manual is open.

#define LOG_TAG "ThimsyPdf"

#include "PdfLinux.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>

#include <log/log.h>

#include "NanoJson.h"

extern char** environ;

namespace nanolinux {
namespace pdf {

namespace {

std::string& helperRef() {
    static std::string path = kHelperPath;
    return path;
}

}  // namespace

void setHelperForTests(const std::string& path) { helperRef() = path; }
const std::string& helperPath() { return helperRef(); }

bool parseOpenReply(const std::string& line, int* pages, nanoseam::PdfErr* err) {
    *pages = 0;
    int n = 0, used = 0;
    if (sscanf(line.c_str(), "ok %d%n", &n, &used) == 1 && used == (int)line.size() && n >= 0 && n <= 1000000) {
        *pages = n;
        *err = nanoseam::PdfErr::None;
        return true;
    }
    *err = line == "error password" ? nanoseam::PdfErr::Password : nanoseam::PdfErr::Open;
    return false;
}

bool parseSizeReply(const std::string& line, float* pw, float* ph) {
    float a = 0.0f, b = 0.0f;
    int used = 0;
    if (sscanf(line.c_str(), "ok %f %f%n", &a, &b, &used) != 2 || used != (int)line.size()) return false;
    // On the bits (NanoJson.h): Nano is built with -ffast-math, which may drop a std::isfinite.
    if (android::njson::nonFinite(a) || android::njson::nonFinite(b) || a > 1e6f || b > 1e6f) return false;
    *pw = a < 1.0f ? 1.0f : a;
    *ph = b < 1.0f ? 1.0f : b;
    return true;
}

bool parseRenderReply(const std::string& line, int w, int h) {
    int a = 0, b = 0, used = 0;
    return sscanf(line.c_str(), "ok %d %d%n", &a, &b, &used) == 2 && used == (int)line.size() && a == w && b == h;
}

}  // namespace pdf
}  // namespace nanolinux

namespace nanoseam {

namespace pdf = nanolinux::pdf;

struct PdfDoc {
    pid_t pid = -1;
    int fd = -1;
    bool dead = false;      // the helper has ended: the next page starts another
    bool gone = false;      // it ended by itself: its socket closed
    std::string pending;    // bytes read past the last line
    std::string path;       // for the log
};

namespace {

long long nowMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

// Sends all of s; false when the helper is gone.
bool sendAll(int fd, const std::string& s) {
    size_t done = 0;
    while (done < s.size()) {
        const ssize_t n = send(fd, s.data() + done, s.size() - done, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += (size_t)n;
    }
    return true;
}

// Waits until the socket is readable, at most until deadline (nowMs's clock).
bool waitReadable(int fd, long long deadline) {
    for (;;) {
        const long long left = deadline - nowMs();
        if (left <= 0) return false;
        struct pollfd p = {fd, POLLIN, 0};
        const int r = poll(&p, 1, (int)(left > 60000 ? 60000 : left));
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return false;
        if (r > 0) return true;
    }
}

// Reads more bytes into d->pending; false on end of stream, an error or the deadline.
bool readMore(PdfDoc* d, long long deadline) {
    if (!waitReadable(d->fd, deadline)) return false;
    char buf[4096];
    for (;;) {
        const ssize_t n = recv(d->fd, buf, sizeof(buf), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            d->gone = true;
            return false;
        }
        d->pending.append(buf, (size_t)n);
        return true;
    }
}

// One line, without its '\n'; false when none comes in time or it is too long.
bool readLine(PdfDoc* d, long long deadline, std::string* line) {
    for (;;) {
        const size_t nl = d->pending.find('\n');
        if (nl != std::string::npos) {
            if (nl > pdf::kMaxLine) return false;
            line->assign(d->pending, 0, nl);
            d->pending.erase(0, nl + 1);
            return true;
        }
        if (d->pending.size() > pdf::kMaxLine) return false;
        if (!readMore(d, deadline)) return false;
    }
}

// Exactly n bytes into dst; false when they don't all come in time.
bool readExact(PdfDoc* d, long long deadline, uint8_t* dst, size_t n) {
    size_t got = std::min(n, d->pending.size());
    memcpy(dst, d->pending.data(), got);
    d->pending.erase(0, got);
    while (got < n) {
        if (!waitReadable(d->fd, deadline)) return false;
        const ssize_t r = recv(d->fd, dst + got, n - got, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

// Ends the helper: "quit", a short grace, then SIGKILL; always reaped.
void endHelper(PdfDoc* d) {
    if (d->fd >= 0) {
        if (!d->dead) sendAll(d->fd, "quit\n");
        shutdown(d->fd, SHUT_RDWR);
        close(d->fd);
        d->fd = -1;
    }
    if (d->pid <= 0) return;
    const long long deadline = nowMs() + pdf::kQuitGraceMs;
    for (;;) {
        const pid_t r = waitpid(d->pid, nullptr, WNOHANG);
        if (r == d->pid || (r < 0 && errno != EINTR)) {   // ended, or not ours to wait for
            d->pid = -1;
            return;
        }
        if (r == 0 && nowMs() >= deadline) break;
        if (r == 0) usleep(10 * 1000);
    }
    kill(d->pid, SIGKILL);
    while (waitpid(d->pid, nullptr, 0) < 0 && errno == EINTR) {}
    d->pid = -1;
}

// A reply that broke the protocol: the helper's state is unknown, so it is ended. The next page
// starts another (startHelper).
void fail(PdfDoc* d, const char* what) {
    ALOGW("%s: thimsy-pdf-render %s", d->path.c_str(), what);
    d->dead = true;
    endHelper(d);
}

std::atomic<bool> gMissingLogged{false};

// Starts the helper for path; false when it can't be started.
bool spawnHelper(PdfDoc* d, const std::string& path) {
    const std::string& helper = pdf::helperPath();
    if (access(helper.c_str(), X_OK) != 0) {
        if (!gMissingLogged.exchange(true))
            ALOGW("%s is not in this image: PDF manuals can't be opened (Cap::ManualViewer)", helper.c_str());
        return false;
    }
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
        ALOGE("socketpair: %s", strerror(errno));
        return false;
    }
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_init(&fa);
    posix_spawnattr_init(&attr);
    // The helper's stdin and stdout; dup2 clears close-on-exec on 0 and 1, and every other
    // descriptor Nano holds is close-on-exec (sv's own two are).
    posix_spawn_file_actions_adddup2(&fa, sv[1], 0);
    posix_spawn_file_actions_adddup2(&fa, sv[1], 1);
    // Default signal actions and an empty mask, whatever the worker thread had.
    sigset_t def, none;
    sigemptyset(&def);
    sigaddset(&def, SIGPIPE);
    sigaddset(&def, SIGCHLD);
    sigaddset(&def, SIGTERM);
    sigaddset(&def, SIGINT);
    sigemptyset(&none);
    posix_spawnattr_setsigdefault(&attr, &def);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setflags(&attr, (short)(POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK));
    std::vector<char*> argv = {const_cast<char*>(helper.c_str()), const_cast<char*>(path.c_str()), nullptr};
    pid_t pid = -1;
    const int err = posix_spawn(&pid, helper.c_str(), &fa, &attr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&attr);
    close(sv[1]);
    if (err != 0) {
        ALOGE("%s: can't start %s: %s", path.c_str(), helper.c_str(), strerror(err));
        close(sv[0]);
        return false;
    }
    d->pid = pid;
    d->fd = sv[0];
    return true;
}

// Starts d's helper and waits until it has the manual open. False, with *err set and no helper left,
// when it can't.
bool startHelper(PdfDoc* d, int* pages, PdfErr* err) {
    *pages = 0;
    d->pending.clear();
    d->dead = true;   // until it answers
    d->gone = false;
    if (!spawnHelper(d, d->path)) {
        *err = PdfErr::Unsupported;
        return false;
    }
    std::string line;
    if (!readLine(d, nowMs() + pdf::kOpenTimeoutMs, &line)) {
        ALOGW("%s: thimsy-pdf-render gave no answer", d->path.c_str());
        endHelper(d);
        *err = PdfErr::Open;
        return false;
    }
    if (!pdf::parseOpenReply(line, pages, err)) {
        ALOGI("%s: %s", d->path.c_str(), line.c_str());
        endHelper(d);
        return false;
    }
    d->dead = false;
    return true;
}

// Asks for a page's size into *line, starting the helper again when the last one has ended: the system
// ends it first when memory runs out, and a page that broke it must not take the others with it. A
// helper found ended here had not begun on this page, so the page gets a second one; no more than that.
bool askSize(PdfDoc* d, int page, std::string* line) {
    for (int tries = 0; tries < 2; tries++) {
        int pages = 0;
        PdfErr err = PdfErr::None;
        if (d->dead && !startHelper(d, &pages, &err)) return false;
        if (!sendAll(d->fd, "size " + std::to_string(page) + "\n")) {
            d->gone = true;
        } else if (readLine(d, nowMs() + pdf::kSizeTimeoutMs, line)) {
            return true;
        }
        const bool gone = d->gone;
        fail(d, gone ? "is gone" : "gave no page size");
        if (!gone) return false;
    }
    return false;
}

}  // namespace

PdfDoc* pdfDocOpen(const std::string& path, int* pageCount, PdfErr* err) {
    PdfDoc* d = new PdfDoc();
    d->path = path;
    if (startHelper(d, pageCount, err)) return d;
    delete d;
    return nullptr;
}

bool pdfDocRender(PdfDoc* d, int page, int zoom, int boxW, int boxH, int* w, int* h, std::vector<uint8_t>* out) {
    out->clear();
    *w = *h = 0;
    if (!d) return false;
    std::string line;
    if (!askSize(d, page, &line)) return false;
    float pw = 1.0f, ph = 1.0f;
    if (!pdf::parseSizeReply(line, &pw, &ph)) {
        if (line.compare(0, 6, "error ") == 0) return false;   // this page only
        fail(d, "gave a malformed page size");
        return false;
    }
    int pxW = 0, pxH = 0;
    pdfPageFit(pw, ph, zoom, boxW, boxH, &pxW, &pxH);
    if (!sendAll(d->fd, "render " + std::to_string(page) + " " + std::to_string(pxW) + " " + std::to_string(pxH) + "\n")) {
        fail(d, "is gone");
        return false;
    }
    const long long deadline = nowMs() + pdf::kRenderTimeoutMs;
    if (!readLine(d, deadline, &line)) {
        fail(d, "gave no page");
        return false;
    }
    if (!pdf::parseRenderReply(line, pxW, pxH)) {
        if (line.compare(0, 6, "error ") == 0) return false;   // this page only
        fail(d, "gave a page of the wrong size");
        return false;
    }
    // At most kPdfMaxDim x kPdfMaxDim x 4 (pdfPageFit's bound), the limit NanoManual.h sets a page.
    out->resize((size_t)pxW * (size_t)pxH * 4);
    if (!readExact(d, deadline, out->data(), out->size())) {
        out->clear();
        fail(d, "stopped part way through a page");
        return false;
    }
    for (size_t i = 3; i < out->size(); i += 4) (*out)[i] = 0xFF;   // opaque, whatever it sent
    *w = pxW;
    *h = pxH;
    return true;
}

void pdfDocClose(PdfDoc* d) {
    if (!d) return;
    endHelper(d);
    delete d;
}

}  // namespace nanoseam
