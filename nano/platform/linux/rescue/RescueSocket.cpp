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

// rescue.sock and the hook's dumb buffers (RescueSocket.h).

#define LOG_TAG "ThimsyRescue"

#include "rescue/RescueSocket.h"
#include "thimsy/users.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <log/log.h>

namespace nanolinux {
namespace rescue {

namespace nraster = android::nanoraster;

namespace {

std::string trimmed(const std::string& s) {
    std::string t = s;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r')) t.pop_back();
    return t;
}

// Whole decimal numbers only, each in 1..limit (0..limit when zeroOk).
bool scanInts(const std::string& rest, int* out, int n, int limit) {
    size_t p = 0;
    for (int i = 0; i < n; i++) {
        if (p >= rest.size() || rest[p] != ' ') return false;
        p++;
        const size_t start = p;
        while (p < rest.size() && rest[p] >= '0' && rest[p] <= '9' && p - start < 9) p++;
        if (p == start) return false;
        out[i] = atoi(rest.substr(start, p - start).c_str());
        if (out[i] > limit) return false;
    }
    return p == rest.size();
}

bool startsWith(const std::string& s, const char* word) {
    const size_t n = strlen(word);
    return s.size() >= n && s.compare(0, n, word) == 0;
}

int64_t monoMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void syncBuffer(int fd, bool start) {
    struct dma_buf_sync s;
    memset(&s, 0, sizeof s);
    s.flags = (start ? DMA_BUF_SYNC_START : DMA_BUF_SYNC_END) | DMA_BUF_SYNC_WRITE;
    // A buffer that is not a dmabuf (the host tests' memfd) has nothing to sync.
    (void)ioctl(fd, DMA_BUF_IOCTL_SYNC, &s);
}

}  // namespace

bool parseHello(const std::string& msg, Hello* out) {
    const std::string m = trimmed(msg);
    if (!startsWith(m, "hello")) return false;
    int v[3];
    if (!scanInts(m.substr(5), v, 3, 16384) || v[0] == 0 || v[1] == 0) return false;
    if (v[2] != 0 && v[2] != 90 && v[2] != 180 && v[2] != 270) return false;
    if (out) *out = Hello{v[0], v[1], v[2]};
    return true;
}

bool parseBuffers(const std::string& msg, Buffers* out) {
    const std::string m = trimmed(msg);
    if (!startsWith(m, "buffers")) return false;
    int v[3];
    if (!scanInts(m.substr(7), v, 3, 65536) || v[0] == 0 || v[1] == 0 || v[2] < v[0] * 4) return false;
    if (out) *out = Buffers{v[0], v[1], v[2]};
    return true;
}

bool parsePresented(const std::string& msg, int* idx) {
    const std::string m = trimmed(msg);
    if (!startsWith(m, "presented")) return false;
    int v[1];
    if (!scanInts(m.substr(9), v, 1, kBufferCount - 1)) return false;
    if (idx) *idx = v[0];
    return true;
}

std::string frameMessage(int idx) { return "frame " + std::to_string(idx); }

nrc::Geometry geometryOf(const Hello& h) {
    nrc::Geometry g;
    g.w = h.w;
    g.h = h.h;
    g.rot = (h.rot == 90 || h.rot == 180 || h.rot == 270) ? h.rot : 0;
    return g;
}

// ---- SockBackend ----------------------------------------------------------------------------------

SockBackend::SockBackend(const std::string& path) : mPath(path) {
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof addr.sun_path) {
        ALOGE("rescue.sock: path too long or empty: %s", path.c_str());
        return;
    }
    memcpy(addr.sun_path, path.data(), path.size());
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    unlink(path.c_str());   // a stale socket from an earlier run
    if (bind(fd, (struct sockaddr*)&addr, sizeof addr) != 0 || listen(fd, 4) != 0) {
        ALOGE("rescue.sock: %s: %s", path.c_str(), strerror(errno));
        close(fd);
        return;
    }
    // A game's or an app's hook is another user (ROOT-ORDERS-1): accept() asks who it is.
    chmod(path.c_str(), 0666);
    mListen = fd;
}

SockBackend::~SockBackend() {
    dropConnection();
    if (mListen >= 0) {
        close(mListen);
        unlink(mPath.c_str());
    }
}

void SockBackend::dropBuffers() {
    for (int i = 0; i < kBufferCount; i++) {
        if (mMap[i]) munmap(mMap[i], mMapLen);
        if (mFd[i] >= 0) close(mFd[i]);
        mMap[i] = nullptr;
        mFd[i] = -1;
    }
    mMapLen = 0;
    mBuf = Buffers();
    mAllocSent = false;
    mLocked = -1;
    mNext = 0;
}

void SockBackend::dropConnection() {
    dropBuffers();
    if (mConn >= 0) close(mConn);
    mConn = -1;
    mGeometry = nrc::Geometry();
    mFrameMissed = false;   // the next hook's hello is a move of its own
}

void SockBackend::accept() {
    const int fd = accept4(mListen, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) return;
    struct ucred cred;
    socklen_t len = sizeof cred;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 || !thimsy_is_hook_peer(cred.uid, geteuid())) {
        ALOGW("rescue.sock: a peer of uid %u refused", (unsigned)cred.uid);
        close(fd);
        return;
    }
    // The newest hook is the game's (a reopened device, or the next game): it replaces the last.
    dropConnection();
    mConn = fd;
    mConnections++;
    ALOGI("rescue.sock: the hook of pid %d connected", (int)cred.pid);
    if (mShown) send("show");
}

bool SockBackend::send(const std::string& msg) {
    if (mConn < 0) return false;
    if (::send(mConn, msg.data(), msg.size(), MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)msg.size()) return true;
    if (errno != EAGAIN) {
        ALOGW("rescue.sock: the hook went away (%s)", strerror(errno));
        dropConnection();
    }
    return false;
}

void SockBackend::handle(const std::string& msg, const int* fds, size_t nfds) {
    Hello h;
    Buffers b;
    int idx = 0;
    if (parseHello(msg, &h)) {
        mGeometry = geometryOf(h);
    } else if (parseBuffers(msg, &b) && nfds == kBufferCount && b.w == mGeometry.w && b.h == mGeometry.h) {
        dropBuffers();
        mAllocSent = true;
        const size_t len = (size_t)b.stride * b.h;
        // The descriptors and the length are the backend's from here, so dropBuffers closes each
        // descriptor once and unmaps what was mapped when a later buffer is refused.
        for (int i = 0; i < kBufferCount; i++) mFd[i] = fds[i];
        mMapLen = len;
        for (int i = 0; i < kBufferCount; i++) {
            // A buffer shorter than the message says would map and then fault (SIGBUS) at the
            // first pixel past its end. Its size by lseek: a dmabuf answers SEEK_END with its
            // size, as a memfd does (the host tests' buffers).
            const off_t size = lseek(fds[i], 0, SEEK_END);
            if (size < 0 || (uint64_t)size < (uint64_t)len) {
                ALOGW("rescue.sock: buffer %d holds %lld bytes, %zu needed: refused", i, (long long)size, len);
                dropBuffers();
                return;
            }
            void* p = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, fds[i], 0);
            if (p == MAP_FAILED) {
                ALOGW("rescue.sock: buffer %d cannot be mapped: %s", i, strerror(errno));
                dropBuffers();
                return;
            }
            mMap[i] = p;
        }
        mBuf = b;
        return;
    } else if (parsePresented(msg, &idx)) {
        mPresented++;
    } else {
        ALOGW("rescue.sock: unknown message from the hook: %.40s", msg.c_str());
    }
    for (size_t k = 0; k < nfds; k++) close(fds[k]);
}

void SockBackend::pump(int waitMs) {
    if (mListen < 0) return;
    int64_t until = monoMs() + waitMs;
    for (;;) {
        struct pollfd p[2] = {{mListen, POLLIN, 0}, {mConn, POLLIN, 0}};
        const int64_t left = until - monoMs();
        const int n = poll(p, mConn >= 0 ? 2 : 1, left > 0 ? (int)left : 0);
        if (n <= 0) return;
        if (p[0].revents & POLLIN) accept();
        if (mConn >= 0 && (p[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            char text[256];
            union {
                struct cmsghdr h;
                char space[CMSG_SPACE(sizeof(int) * kBufferCount)];
            } ctl;
            struct iovec iov = {text, sizeof text - 1};
            struct msghdr m;
            memset(&m, 0, sizeof m);
            m.msg_iov = &iov;
            m.msg_iovlen = 1;
            m.msg_control = ctl.space;
            m.msg_controllen = sizeof ctl.space;
            const ssize_t got = recvmsg(mConn, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
            if (got <= 0) {
                if (got == 0 || errno != EAGAIN) {
                    ALOGI("rescue.sock: the hook closed its connection");
                    dropConnection();
                }
            } else {
                int fds[kBufferCount + 2];
                size_t nfds = 0;
                for (struct cmsghdr* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
                    if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
                    const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                    for (size_t k = 0; k < count && nfds < sizeof fds / sizeof fds[0]; k++)
                        memcpy(&fds[nfds++], CMSG_DATA(c) + k * sizeof(int), sizeof(int));
                }
                text[got] = 0;
                handle(std::string(text, (size_t)got), fds, nfds);
            }
        }
        // The first packet is waited for; after it, only what is already there is read.
        until = monoMs();
    }
}

bool SockBackend::lock(nraster::Canvas* out) {
    pump(0);
    if (mConn < 0 || mGeometry.w <= 0) return false;
    if (mMap[0] == nullptr) {
        if (!mAllocSent) {
            if (!send("alloc")) return false;
            mAllocSent = true;
        }
        const int64_t until = monoMs() + kAllocWaitMs;
        while (mMap[0] == nullptr && mConn >= 0 && monoMs() < until) pump((int)(until - monoMs()));
        if (mMap[0] == nullptr) {
            mFrameMissed = mConn >= 0;
            return false;
        }
    }
    mFrameMissed = false;
    mLocked = mNext;
    syncBuffer(mFd[mLocked], true);
    *out = nraster::Canvas{static_cast<nraster::Pixel*>(mMap[mLocked]), mBuf.w, mBuf.h, mBuf.stride / 4,
                           mGeometry.rot};
    return true;
}

void SockBackend::post() {
    if (mLocked < 0) return;
    syncBuffer(mFd[mLocked], false);
    send(frameMessage(mLocked));
    mNext = (mLocked + 1) % kBufferCount;
    mLocked = -1;
}

void SockBackend::show(bool on) {
    mShown = on;
    send(on ? "show" : "hide");
}

uint64_t SockBackend::presentedFrames() {
    pump(0);
    return mPresented;
}

nrc::DisplayCheck SockBackend::follow(bool) {
    pump(0);
    nrc::DisplayCheck c;
    // A new hook (the game's device reopened, or the next game) or a new geometry: laid out again.
    if (mConnections != mConnectionsSeen || mGeometry != mGeometrySeen) {
        c.changed = mConnections != mConnectionsSeen;
        c.moved = true;
        c.g = mGeometry;
        mConnectionsSeen = mConnections;
        mGeometrySeen = mGeometry;
    }
    // The buffers a dropped frame waited for are here: the core paints again for a move, and nothing
    // else would (the menu is drawn once as it opens, then only for a key).
    if (mFrameMissed && mMap[0] != nullptr) {
        mFrameMissed = false;
        c.moved = true;
        c.g = mGeometry;
    }
    return c;
}

}  // namespace rescue
}  // namespace nanolinux
