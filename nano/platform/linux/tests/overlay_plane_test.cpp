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

// `nano --overlay`'s plane (display/DisplayOverlayPlane.h; OVERLAY-NANO, DECISIONS.md CU-OVERLAY-NANO)
// and the Linux overlay layer over it (OverlayLayer.cpp):
//   - overlay.sock's lines, read as the hook writes them (linux/src/libthimsy-plane's menu_proto.c and
//     shadestate.c: the lines below are what tp_proto_* and tp_shade_report_line produce), and the
//     lines Nano writes, in the hook's format;
//   - the render form per path, the mirrors, the buffers' release rule, the predicted size, the
//     first-frame timeout;
//   - the plane against a fake hook on a real SOCK_SEQPACKET socket and a fake Gpu (no EGL): the
//     buffers imported, `frame` only after the fence, `show` after the frame before it, `hide` dropping
//     unsent frames, `release`, `alloc` answered with Nano's own buffers, path (d)'s frozen frame and
//     form, the heartbeat to the hook and the stage, `heartbeat off`, the miss, a reconnect told the
//     gate again, the relayout (on the link thread, never a summon's pump) and the size it carries,
//     the stale path of an earlier launch, the linear set, the hook's buffers after Nano's own;
//   - the seam: available only in the overlay process, create at the hook's size with no window,
//     show, hide and the gate as lines;
//   - Follow Screen over the game (W40-D12b, display/OverlayRgbFollow.cpp): the shared request from
//     the keys, the `sample` and `samples` lines in the hook's format, the hook's seqlock read back,
//     and the plane asking, mapping and publishing the shared pipeline's colour, off again, and asking
//     again at a new connection.

#include "display/DisplayOverlayPlane.h"
#include "display/OverlayRgbFollow.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <EGL/egl.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <cutils/properties.h>

#include "GamePause.h"
#include "NanoPlatform.h"
#include "compat_test_util.h"
#include "platform/seams/OverlayLayer.h"
#include "thimsy/users.h"

using namespace nanolinux::overlayplane;

// OverlayLayer.cpp's present() swaps the caller's surface when there is no layer; libEGL is not linked.
extern "C" EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface) { return EGL_TRUE; }

namespace {

constexpr uint32_t kAr24 = 0x34325241;   // DRM_FORMAT_ARGB8888
constexpr uint64_t kAfbc = 0x0800000000000001ull;

std::string get(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

bool parse(const std::string& line, Msg* m) { return parseLine(line.data(), line.size(), m); }

// ---- The fake Gpu ----------------------------------------------------------------------------------

// Which dma-buf an fd is: the same number for every fd of one buffer, on both ends of the socket.
ino_t bufferOf(int fd) {
    struct stat st;
    return fstat(fd, &st) == 0 ? st.st_ino : 0;
}

struct Target {
    ino_t buffer = 0;   // 0: no such target
    Layout layout;
};

struct GpuLog {
    std::mutex mu;
    std::vector<std::string> calls;
    std::vector<std::pair<int, Alpha>> finishes;
    std::atomic<bool> holdFences{false};
    std::atomic<bool> failFences{false};   // a wait fails, as after a GPU reset
    std::atomic<int> fencesMade{0};
    std::atomic<int> fencesDropped{0};
    std::atomic<bool> offThread{false};    // a GL call came on a thread without the context
    bool noFences = false;                 // a driver without EGL_KHR_fence_sync
    bool failAlloc = false;
    bool frozen = false;
    Layout frozenLayout;
    Target targets[kBufs];
    const std::thread::id glThread = std::this_thread::get_id();
    void gl() {
        if (std::this_thread::get_id() != glThread) offThread = true;
    }
    void add(const std::string& c) {
        std::lock_guard<std::mutex> l(mu);
        calls.push_back(c);
    }
    int count(const std::string& prefix) {
        std::lock_guard<std::mutex> l(mu);
        int n = 0;
        for (const std::string& c : calls)
            if (c.compare(0, prefix.size(), prefix) == 0) n++;
        return n;
    }
    std::pair<int, Alpha> lastFinish() {
        std::lock_guard<std::mutex> l(mu);
        return finishes.empty() ? std::make_pair(-1, Alpha::Premult) : finishes.back();
    }
};

class FakeGpu : public Gpu {
 public:
    explicit FakeGpu(GpuLog* log) : log_(log) {}
    bool begin(int w, int h) override {
        log_->gl();
        log_->add("begin " + std::to_string(w) + "x" + std::to_string(h));
        return true;
    }
    void bindCanvas() override { log_->gl(); }
    bool importTarget(int idx, int fd, const Layout& l) override {
        log_->gl();
        log_->add("import " + std::to_string(idx) + " " + std::to_string(l.w) + "x" + std::to_string(l.h));
        log_->targets[idx].buffer = bufferOf(fd);   // 0 for an fd the plane no longer owns
        log_->targets[idx].layout = l;
        return log_->targets[idx].buffer != 0;
    }
    void dropTarget(int idx) override {
        log_->gl();
        log_->add("drop " + std::to_string(idx));
        log_->targets[idx] = Target();
    }
    // As GBM may answer: the last modifier offered, and rows longer than the picture.
    bool allocTargets(int first, int n, uint32_t format, uint32_t w, uint32_t h, const std::vector<uint64_t>& mods,
                      std::vector<int>* fds, Layout* out) override {
        log_->gl();
        log_->add("alloc " + std::to_string(first) + " " + std::to_string(n));
        if (log_->failAlloc) return false;
        out->format = format;
        out->modifier = mods.back();
        out->w = w;
        out->h = h;
        out->pitch = w * 4 + 64;
        out->offset = 0;
        for (int i = 0; i < n; i++) {
            int p[2];
            if (pipe2(p, O_CLOEXEC) != 0) return false;
            close(p[1]);
            fds->push_back(p[0]);
            log_->targets[first + i].buffer = bufferOf(p[0]);
            log_->targets[first + i].layout = *out;
        }
        return true;
    }
    bool importFrozen(int fd, const Layout& layout) override {
        log_->gl();
        std::lock_guard<std::mutex> l(log_->mu);
        log_->frozen = fd >= 0;
        log_->frozenLayout = layout;
        return fd >= 0;
    }
    void dropFrozen() override {
        log_->gl();
        std::lock_guard<std::mutex> l(log_->mu);
        log_->frozen = false;
    }
    bool finish(int idx, Alpha form) override {
        log_->gl();
        if (log_->targets[idx].buffer == 0) return false;
        std::lock_guard<std::mutex> l(log_->mu);
        log_->finishes.emplace_back(idx, form);
        return true;
    }
    void* fence() override {
        log_->gl();
        if (log_->noFences) return nullptr;
        log_->fencesMade++;
        return reinterpret_cast<void*>(static_cast<uintptr_t>(++next_));
    }
    int waitFence(void*, int timeoutMs) override {
        if (log_->failFences.load()) return -1;
        if (!log_->holdFences.load()) return 1;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeoutMs, 5)));
        return 0;
    }
    void dropFence(void*) override { log_->fencesDropped++; }
    void end() override {
        log_->gl();
        log_->add("end");
        for (Target& t : log_->targets) t = Target();
    }

 private:
    GpuLog* log_;
    uintptr_t next_ = 0;
};

// ---- The fake hook ---------------------------------------------------------------------------------

class FakeHook {
 public:
    explicit FakeHook(const std::string& path) {
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        if (path.size() >= sizeof addr.sun_path) return;
        memcpy(addr.sun_path, path.c_str(), path.size());
        fd_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (fd_ >= 0 && connect(fd_, reinterpret_cast<struct sockaddr*>(&addr), sizeof addr) != 0) {
            close(fd_);
            fd_ = -1;
        }
    }
    ~FakeHook() {
        if (fd_ >= 0) close(fd_);
    }
    bool ok() const { return fd_ >= 0; }

    // One line with nfds stand-in dma-bufs (pipe ends).
    bool send(const std::string& line, int nfds = 0) {
        std::vector<int> fds;
        for (int i = 0; i < nfds; i++) {
            int p[2];
            if (pipe2(p, O_CLOEXEC) != 0) return false;
            close(p[1]);
            fds.push_back(p[0]);
        }
        return sendFds(line, fds);
    }
    // One line with these fds (closed here once sent).
    bool sendFds(const std::string& line, const std::vector<int>& fds) {
        struct msghdr msg;
        memset(&msg, 0, sizeof msg);
        struct iovec iov;
        iov.iov_base = const_cast<char*>(line.data());
        iov.iov_len = line.size();
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        union {
            char buf[CMSG_SPACE(sizeof(int) * 3)];
            struct cmsghdr align;
        } u;
        if (!fds.empty()) {
            sent.clear();
            for (int fd : fds) sent.push_back(bufferOf(fd));
            memset(&u, 0, sizeof u);
            msg.msg_control = u.buf;
            msg.msg_controllen = CMSG_SPACE(sizeof(int) * fds.size());
            struct cmsghdr* c = CMSG_FIRSTHDR(&msg);
            c->cmsg_level = SOL_SOCKET;
            c->cmsg_type = SCM_RIGHTS;
            c->cmsg_len = CMSG_LEN(sizeof(int) * fds.size());
            memcpy(CMSG_DATA(c), fds.data(), sizeof(int) * fds.size());
        }
        const bool ok = sendmsg(fd_, &msg, MSG_NOSIGNAL) == static_cast<ssize_t>(line.size());
        for (int fd : fds) close(fd);
        return ok;
    }

    // The next line within timeoutMs, heartbeats skipped unless asked for; "" on a timeout.
    std::string next(int timeoutMs = 2000, bool heartbeats = false) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            const int left = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count());
            if (left < 0) return "";
            struct pollfd p = {fd_, POLLIN, 0};
            if (poll(&p, 1, left) <= 0) return "";
            char buf[256];
            union {
                char b[CMSG_SPACE(sizeof(int) * 3)];
                struct cmsghdr align;
            } u;
            struct msghdr msg;
            memset(&msg, 0, sizeof msg);
            struct iovec iov;
            iov.iov_base = buf;
            iov.iov_len = sizeof buf;
            msg.msg_iov = &iov;
            msg.msg_iovlen = 1;
            msg.msg_control = u.b;
            msg.msg_controllen = sizeof u.b;
            const ssize_t n = recvmsg(fd_, &msg, 0);
            if (n <= 0) return "";
            got.clear();
            for (struct cmsghdr* c = CMSG_FIRSTHDR(&msg); c != nullptr; c = CMSG_NXTHDR(&msg, c)) {
                if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
                const size_t count = (c->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                for (size_t i = 0; i < count; i++) {
                    int fd;
                    memcpy(&fd, CMSG_DATA(c) + sizeof(int) * i, sizeof(int));
                    got.push_back(bufferOf(fd));
                    close(fd);
                }
            }
            std::string line(buf, static_cast<size_t>(n));
            if (!heartbeats && line == "heartbeat\n") continue;
            return line;
        }
    }

    // Whether Nano ends this connection within timeoutMs; lines still on their way are skipped. A hook
    // whose connection ends lifts its gate and takes the menu down (2A.6).
    bool closed(int timeoutMs = 2000) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        for (;;) {
            const int left = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count());
            if (left < 0) return false;
            struct pollfd p = {fd_, POLLIN, 0};
            if (poll(&p, 1, left) <= 0) return false;
            char buf[256];
            const ssize_t n = recv(fd_, buf, sizeof buf, 0);
            if (n == 0 || (n < 0 && errno == ECONNRESET)) return true;
            if (n < 0) return false;
        }
    }

    std::vector<ino_t> sent;   // the buffers of the last line sent with fds
    std::vector<ino_t> got;    // the buffers that came with the last line next() returned

 private:
    int fd_ = -1;
};

// ---- The stage, as the plane sees it -----------------------------------------------------------------

struct StageLog {
    std::mutex mu;
    std::vector<std::string> verbs;
    void add(const std::string& v) {
        std::lock_guard<std::mutex> l(mu);
        verbs.push_back(v);
    }
    bool has(const std::string& v) {
        std::lock_guard<std::mutex> l(mu);
        for (const std::string& x : verbs)
            if (x == v) return true;
        return false;
    }
    int count(const std::string& v) {
        std::lock_guard<std::mutex> l(mu);
        int n = 0;
        for (const std::string& x : verbs) n += x == v;
        return n;
    }
};

class PlaneTest : public compat_test::StoreTest {
 protected:
    // A layer and a process plane a failed test left behind go before the fixture they report to.
    void TearDown() override {
        nanoseam::overlaylayer::destroy();
        stopOverlayProcess();
        EXPECT_FALSE(gpu.offThread.load()) << "a GL call without Nano's context";
        EXPECT_EQ(gpu.fencesDropped.load(), gpu.fencesMade.load());   // one leaked a frame adds up
    }
    Options options(int firstFrameMs = 60000) {
        Options o;
        o.sockPath = sock;
        o.stagePath = dir_ / "stage.sock";
        o.firstFrameTimeoutMs = firstFrameMs;
        o.stageSend = [this](const std::string& v, bool) {
            stage.add(v);
            return true;
        };
        o.relayout = [this] {
            if (std::this_thread::get_id() == testThread) relayoutOnTestThread = true;
            relayouts++;
        };
        return o;
    }
    std::unique_ptr<PlaneLayer> started(int firstFrameMs = 60000) {
        std::unique_ptr<PlaneLayer> p(new PlaneLayer(options(firstFrameMs)));
        EXPECT_TRUE(p->start());
        return p;
    }
    // A hook connected with its set 0 imported into an attached layer (the render thread is the test's).
    void connectWithBuffers(PlaneLayer* p, FakeHook* hook, const std::string& alpha = "premult", int w = 640,
                            int h = 480) {
        ASSERT_TRUE(hook->ok());
        ASSERT_TRUE(hook->send("hello 1 4242\n"));
        ASSERT_TRUE(hook->send("buffers 0 3 0x34325241 0x0 " + std::to_string(w) + " " + std::to_string(h) + " " +
                                   std::to_string(w * 4) + " " + alpha + "\n",
                               3));
        ASSERT_TRUE(compat_test::eventually([&] { return p->connected() && p->bufferSize().w == w; }));
        ASSERT_TRUE(p->attach(std::unique_ptr<Gpu>(new FakeGpu(&gpu)), w, h));
        ASSERT_EQ(gpu.count("import "), 3);
    }
    // Every line the hook sent has been read: the link thread writes this one's key after them.
    bool allRead(FakeHook* hook) {
        const std::string mark = "mark" + std::to_string(++marks);
        return hook->send("grid " + mark + "\n") &&
               compat_test::eventually([&] { return get(kCropStateKey) == mark; });
    }

    int marks = 0;
    std::string sock = dir_ / "overlay.sock";
    GpuLog gpu;
    StageLog stage;
    std::atomic<int> relayouts{0};
    const std::thread::id testThread = std::this_thread::get_id();
    std::atomic<bool> relayoutOnTestThread{false};   // a pump (a summon's ready()) started it
};

}  // namespace

// ---- overlay.sock's lines --------------------------------------------------------------------------

TEST(OverlayPlaneProto, ReadsTheHooksLines) {
    Msg m;
    ASSERT_TRUE(parse("hello 1 4242\n", &m));
    EXPECT_TRUE(m.kind == Kind::Hello);
    EXPECT_EQ(m.version, 1);
    EXPECT_EQ(m.pid, 4242);

    ASSERT_TRUE(parse("buffers 0 3 0x34325241 0x0 640 480 2560 straight\n", &m));
    EXPECT_TRUE(m.kind == Kind::Buffers);
    EXPECT_EQ(m.first, 0);
    EXPECT_EQ(m.n, 3);
    EXPECT_EQ(m.format, kAr24);
    EXPECT_EQ(m.modifier, 0u);
    EXPECT_EQ(m.w, 640u);
    EXPECT_EQ(m.h, 480u);
    EXPECT_EQ(m.pitch, 2560u);
    EXPECT_TRUE(m.alpha == Alpha::Straight);

    ASSERT_TRUE(parse("buffers 3 3 0x34325241 0x0 480 640 1920 premult\n", &m));
    EXPECT_EQ(m.first, kLinearSet);

    ASSERT_TRUE(parse("alloc 0 3 0x34325241 480 640 premult 0x800000000000001,0x800000000000051\n", &m));
    EXPECT_TRUE(m.kind == Kind::Alloc);
    ASSERT_EQ(m.mods.size(), 2u);
    EXPECT_EQ(m.mods[0], kAfbc);
    EXPECT_EQ(m.mods[1], 0x800000000000051ull);

    ASSERT_TRUE(parse("use 3\n", &m));
    EXPECT_TRUE(m.kind == Kind::Use);
    EXPECT_EQ(m.first, 3);
    ASSERT_TRUE(parse("release 5\n", &m));
    EXPECT_TRUE(m.kind == Kind::Release);
    EXPECT_EQ(m.idx, 5);
    ASSERT_TRUE(parse("shown\n", &m));
    EXPECT_TRUE(m.kind == Kind::Shown);
    ASSERT_TRUE(parse("hidden", &m));
    EXPECT_TRUE(m.kind == Kind::Hidden);

    ASSERT_TRUE(parse("path a overlay 45 above the game (zpos 4)\n", &m));
    EXPECT_TRUE(m.kind == Kind::Path);
    EXPECT_EQ(m.text, "a overlay 45 above the game (zpos 4)");
    EXPECT_TRUE(pathOf(m.text) == Path::A);
    ASSERT_TRUE(parse("path none -\n", &m));
    EXPECT_TRUE(pathOf(m.text) == Path::None);

    ASSERT_TRUE(parse("frozen 0x34325258 0x0 640 480 2560 0\n", &m));
    EXPECT_TRUE(m.kind == Kind::Frozen);
    EXPECT_EQ(m.format, 0x34325258u);
    EXPECT_EQ(m.pitch, 2560u);

    // tp_shade_report_line keeps an empty reason's space.
    ASSERT_TRUE(parse("shader ok \n", &m));
    EXPECT_TRUE(m.kind == Kind::Shader);
    EXPECT_EQ(m.text, "ok");
    ASSERT_TRUE(parse("grid x=320/2.250/bilinear y=unlocked(bob)\n", &m));
    EXPECT_TRUE(m.kind == Kind::Grid);
    EXPECT_EQ(m.text, "x=320/2.250/bilinear y=unlocked(bob)");
    ASSERT_TRUE(parse("shot 7 640 480 2560\n", &m));
    EXPECT_TRUE(m.kind == Kind::Shot);
    EXPECT_EQ(m.shotId, 7);
    EXPECT_EQ(m.pitch, 2560u);
    ASSERT_TRUE(parse("shot 7 fail no-frame\n", &m));
    EXPECT_EQ(m.text, "no-frame");
    EXPECT_EQ(shotLine(7), "shot 7\n");
    ASSERT_TRUE(parse("target composition\n", &m));
    EXPECT_TRUE(m.kind == Kind::Target);
    EXPECT_EQ(m.text, "composition");
}

TEST(OverlayPlaneProto, RefusesWhatTheHookWouldRefuse) {
    Msg m;
    EXPECT_FALSE(parse("", &m));
    EXPECT_FALSE(parse("buffers 0 3 0x34325241 0x0 0 480 2560 premult\n", &m));     // no width
    EXPECT_FALSE(parse("buffers 1 3 0x34325241 0x0 640 480 2560 premult\n", &m));   // not a set's start
    EXPECT_FALSE(parse("buffers 0 4 0x34325241 0x0 640 480 2560 premult\n", &m));   // more than a set
    EXPECT_FALSE(parse("buffers 0 3 0x34325241 0x0 640 480 2560 blended\n", &m));   // no such form
    EXPECT_FALSE(parse("alloc 0 3 0x34325241 480 640 premult 0x1,\n", &m));          // a trailing comma
    EXPECT_FALSE(parse("release 6\n", &m));
    EXPECT_FALSE(parse("release -1\n", &m));
    EXPECT_FALSE(parse("path e nowhere\n", &m));
    EXPECT_FALSE(parse("target both\n", &m));
    EXPECT_FALSE(parse("shown\nhidden\n", &m));                                      // one line only
    EXPECT_FALSE(parse(std::string(300, 'x'), &m));
    // Nano's own verbs and unknown ones are not read (ignored, as on the hook's side).
    EXPECT_FALSE(parse("frame 1\n", &m));
    EXPECT_FALSE(parse("heartbeat\n", &m));
    EXPECT_FALSE(parse("colour 1 2 3\n", &m));
    EXPECT_TRUE(m.kind == Kind::Unknown);
}

TEST(OverlayPlaneProto, WritesTheHooksFormat) {
    // tp_proto_buffers' format: the fourcc as 0x%08x, the modifier as 0x%llx.
    EXPECT_EQ(buffersLine(0, 3, kAr24, kAfbc, 480, 640, 1920, Alpha::Premult),
              "buffers 0 3 0x34325241 0x800000000000001 480 640 1920 premult\n");
    EXPECT_EQ(buffersLine(3, 2, kAr24, 0, 640, 480, 2560, Alpha::Straight), "buffers 3 2 0x34325241 0x0 640 480 2560 straight\n");
    EXPECT_EQ(frameLine(4), "frame 4\n");
    Msg m;
    ASSERT_TRUE(parse(buffersLine(0, 3, kAr24, kAfbc, 480, 640, 1920, Alpha::Opaque), &m));
    EXPECT_EQ(m.modifier, kAfbc);
    EXPECT_TRUE(m.alpha == Alpha::Opaque);
}

TEST(OverlayPlaneProto, TheFormFollowsThePath) {
    // 2A.3 "As written in O2": (a) and (b) the buffers' form, (c) premultiplied, (d) opaque.
    EXPECT_TRUE(renderForm(Path::A, Alpha::Straight, false) == Alpha::Straight);
    EXPECT_TRUE(renderForm(Path::B, Alpha::Premult, false) == Alpha::Premult);
    EXPECT_TRUE(renderForm(Path::C, Alpha::Straight, false) == Alpha::Premult);
    EXPECT_TRUE(renderForm(Path::D, Alpha::Straight, false) == Alpha::Opaque);
    EXPECT_TRUE(renderForm(Path::Unknown, Alpha::Straight, false) == Alpha::Straight);
    EXPECT_TRUE(renderForm(Path::A, Alpha::Premult, true) == Alpha::Opaque);   // the overlay as the launcher
}

TEST(OverlayPlaneProto, TheMirrors) {
    Msg m;
    ASSERT_TRUE(parse("shader compile_fail pass 2: 'texture' undeclared\n", &m));
    std::vector<KeyWrite> w = mirrorsFor(m);
    ASSERT_EQ(w.size(), 3u);
    EXPECT_EQ(w[0].key, kShaderStatusKey);
    EXPECT_EQ(w[0].value, "compile_fail");
    EXPECT_EQ(w[1].key, kShaderReasonKey);
    EXPECT_EQ(w[1].value, "pass 2: 'texture' undeclared");
    EXPECT_EQ(w[2].key, kRenderEngineKey);
    EXPECT_EQ(w[2].value, "gl");
    ASSERT_TRUE(parse("shader passes:3 \n", &m));
    w = mirrorsFor(m);
    EXPECT_EQ(w[0].value, "passes:3");
    EXPECT_EQ(w[1].value, "");
    ASSERT_TRUE(parse("grid x=320/2.250/bilinear y=unlocked(bob)\n", &m));
    w = mirrorsFor(m);
    ASSERT_EQ(w.size(), 1u);
    EXPECT_EQ(w[0].key, kCropStateKey);
    ASSERT_TRUE(parse("target surface\n", &m));
    w = mirrorsFor(m);
    ASSERT_EQ(w.size(), 1u);
    EXPECT_EQ(w[0].key, kTargetNowKey);
    EXPECT_EQ(w[0].value, "surface");
    ASSERT_TRUE(parse("path c 3 refusals of the menu plane\n", &m));
    w = mirrorsFor(m);
    ASSERT_EQ(w.size(), 1u);
    EXPECT_EQ(w[0].key, kPathKey);
    EXPECT_EQ(w[0].value, "c 3 refusals of the menu plane");
    ASSERT_TRUE(parse("hidden\n", &m));
    EXPECT_TRUE(mirrorsFor(m).empty());
    // A store value is one line of at most 91 bytes.
    EXPECT_EQ(keyValue(std::string(200, 'r')).size(), kKeyValueMax);
    EXPECT_EQ(keyValue("a\nb"), "a b");
    EXPECT_EQ(keyValue("1:2:\tno\x1b"), "1:2: no ");   // a GL driver's log
}

// ---- Nano's side of the buffers --------------------------------------------------------------------

TEST(OverlayPlaneBuffers, TheReleaseRule) {
    Buffers b;
    EXPECT_EQ(b.take(), -1);   // no set yet
    b.made(0, 3);
    const int a = b.take();
    const int c = b.take();
    const int d = b.take();
    EXPECT_EQ(b.take(), -1);   // all three Pending
    EXPECT_TRUE(a >= 0 && c >= 0 && d >= 0 && a != c && c != d && a != d);
    b.signalled(a, b.epoch(a), true);
    EXPECT_TRUE(b.state(a) == Buffers::State::Sent);
    b.released(a);
    EXPECT_TRUE(b.state(a) == Buffers::State::Free);
    b.signalled(c, b.epoch(c), false);   // dropped at a hide: free at once
    EXPECT_TRUE(b.state(c) == Buffers::State::Free);
    // The one free the longest goes first.
    EXPECT_EQ(b.take(), a);
    // A frame queued for a buffer the set replaced is never counted.
    const uint32_t old = b.epoch(d);
    b.made(0, 3);
    b.signalled(d, old, true);
    EXPECT_TRUE(b.state(d) == Buffers::State::Free);
    b.released(d);   // not Sent: nothing
    EXPECT_TRUE(b.state(d) == Buffers::State::Free);
}

TEST(OverlayPlaneBuffers, TheActiveSet) {
    Buffers b;
    b.made(0, 3);
    b.made(kLinearSet, 3);
    b.use(kLinearSet);
    const int i = b.take();
    EXPECT_GE(i, kLinearSet);
    b.use(0);
    EXPECT_LT(b.take(), kLinearSet);
    b.dropAll();
    EXPECT_FALSE(b.anyInActiveSet());
    EXPECT_EQ(b.activeFirst(), 0);
}

// ---- Sizes and the timeout -------------------------------------------------------------------------

namespace {
void writeFile(const std::string& path, const std::string& text) {
    if (FILE* f = fopen(path.c_str(), "w")) {
        fputs(text.c_str(), f);
        fclose(f);
    }
}
void connector(const compat_test::ScratchDir& d, const std::string& name, const std::string& status,
               const std::string& modes) {
    mkdir((d / name).c_str(), 0755);
    writeFile(d / (name + "/status"), status + "\n");
    writeFile(d / (name + "/modes"), modes);
}
}  // namespace

TEST(OverlayPlaneSize, ThePanelOrTheDockedOutput) {
    compat_test::ScratchDir d;
    connector(d, "card0-DSI-1", "connected", "480x640\n");
    connector(d, "card0-HDMI-A-1", "connected", "3840x2160\n1920x1080i\n1920x1080\n1280x720\n");
    mkdir((d / "renderD128").c_str(), 0755);   // not a connector
    Size s = predictSize(d.path(), "");
    EXPECT_EQ(s.w, 480);
    EXPECT_EQ(s.h, 640);
    s = predictSize(d.path(), "panel");
    EXPECT_EQ(s.w, 480);
    // Docked (Q-1-docked): the TV's mode as the home picks it, at most 1080p, progressive.
    s = predictSize(d.path(), "HDMI-A-1");
    EXPECT_EQ(s.w, 1920);
    EXPECT_EQ(s.h, 1080);
    // A named output that is gone: the panel.
    s = predictSize(d.path(), "DP-1");
    EXPECT_EQ(s.w, 480);
    // Just unplugged: its connector stays, without modes. The panel, as the home does.
    connector(d, "card0-DP-2", "disconnected", "");
    s = predictSize(d.path(), "DP-2");
    EXPECT_EQ(s.w, 480);
    EXPECT_EQ(s.h, 640);
    // Nothing at all.
    compat_test::ScratchDir empty;
    s = predictSize(empty.path(), "");
    EXPECT_EQ(s.w, 640);
    EXPECT_EQ(s.h, 480);
}

// The home runs a 1440p monitor at 1440p (Auto) or at the player's Output Resolution, and a game that keeps
// the mode it finds has that size. Laid out at another, the overlay would start again after its first menu.
TEST(OverlayPlaneSize, TheMonitorsHeldMode) {
    compat_test::ScratchDir d;
    connector(d, "card0-DSI-1", "connected", "480x640\n");
    connector(d, "card0-HDMI-A-1", "connected", "2560x1440\n2560x1440\n1920x1080\n1280x720\n720x480i\n");
    const auto docked = [&](const char* held) { return sizeText(predictSize(d.path(), "HDMI-A-1", held)); };
    EXPECT_EQ(docked("2560x1440@59.95;auto"), "2560x1440");
    EXPECT_EQ(docked("1280x720@60;user"), "1280x720");
    // None held, or not this monitor's (a size it does not list, no size at all): the home's own fallback.
    for (const char* other : {"", "3840x2160@30;user", "2560x1440", "@60;auto", "none"})
        EXPECT_EQ(docked(other), "1920x1080") << other;
    // The panel's size is never the monitor's, nor is it once the monitor is unplugged.
    EXPECT_EQ(sizeText(predictSize(d.path(), "panel", "2560x1440@59.95;auto")), "480x640");
    connector(d, "card0-DP-2", "disconnected", "");
    EXPECT_EQ(sizeText(predictSize(d.path(), "DP-2", "2560x1440@59.95;auto")), "480x640");
}

// RetroArch sets the connector's first mode, whatever the home holds: a 1080p TV held at 720p, and a 4K one
// held at 1080p.
TEST(OverlayPlaneSize, RetroArchTakesTheFirstMode) {
    compat_test::ScratchDir d;
    writeFile(d / "retroarch.json", "{\"definition\": \"retroarch\", \"kind\": \"retroarch\", \"argv\": []}");
    writeFile(d / "ppsspp.json", "{\"definition\": \"ppsspp\", \"kind\": \"standalone\", \"argv\": []}");
    EXPECT_TRUE(launchTakesFirstMode(d / "retroarch.json"));
    EXPECT_FALSE(launchTakesFirstMode(d / "ppsspp.json"));
    EXPECT_FALSE(launchTakesFirstMode(d / "missing.json"));

    compat_test::ScratchDir drm;
    connector(drm, "card0-DSI-1", "connected", "480x640\n");
    connector(drm, "card0-HDMI-A-1", "connected", "1920x1080\n1920x1080\n1280x720\n");
    EXPECT_EQ(sizeText(predictSize(drm.path(), "HDMI-A-1", "1280x720@60;user", true)), "1920x1080");
    EXPECT_EQ(sizeText(predictSize(drm.path(), "HDMI-A-1", "1280x720@60;user", false)), "1280x720");
    connector(drm, "card0-HDMI-A-2", "connected", "3840x2160\n1920x1080\n");
    EXPECT_EQ(sizeText(predictSize(drm.path(), "HDMI-A-2", "1920x1080@60;auto", true)), "3840x2160");
    // On the handheld's own screen it is the panel's mode, as for every game.
    EXPECT_EQ(sizeText(predictSize(drm.path(), "panel", "", true)), "480x640");
}

TEST(OverlayPlaneSize, TheCarriedSizesText) {
    EXPECT_EQ(sizeText(Size{1280, 720}), "1280x720");
    const Size s = parseSize("1280x720");
    EXPECT_EQ(s.w, 1280);
    EXPECT_EQ(s.h, 720);
    for (const char* bad : {"", "1280", "1280x", "x720", "0x720", "1280x720i", "1280x720 ", "99999x5"}) {
        const Size b = parseSize(bad);
        EXPECT_EQ(b.w, 0) << bad;
        EXPECT_EQ(b.h, 0) << bad;
    }
}

TEST(OverlayPlaneSize, TheFirstFrameTimeout) {
    compat_test::ScratchDir d;
    // The definitions' rule (emulator-def.schema.json): 1 to 300 s, 20 when not given.
    EXPECT_EQ(firstFrameTimeoutMs(d / "missing.json"), 20000);
    writeFile(d / "a.json", "{\"definition\": \"ppsspp\", \"first_frame_timeout_s\" : 4, \"argv\": []}");
    EXPECT_EQ(firstFrameTimeoutMs(d / "a.json"), 4000);
    writeFile(d / "b.json", "{\"first_frame_timeout_s\": 300}");
    EXPECT_EQ(firstFrameTimeoutMs(d / "b.json"), 300000);
    writeFile(d / "c.json", "{\"first_frame_timeout_s\": 900}");
    EXPECT_EQ(firstFrameTimeoutMs(d / "c.json"), 300000);
    writeFile(d / "d.json", "{\"definition\": \"x\"}");
    EXPECT_EQ(firstFrameTimeoutMs(d / "d.json"), 20000);
}

// What a switch reads of the game it started (OverlayLaunch.cpp).
TEST(OverlayPlaneSize, TheNextGamesLaunchJson) {
    compat_test::ScratchDir d;
    const std::string path = d / "launch.json";
    setenv(kLaunchJsonEnv, path.c_str(), 1);
    NextGame next = nextGame();   // no file
    EXPECT_EQ(next.firstFrameTimeoutMs, 20000);
    EXPECT_FALSE(next.port);
    writeFile(path, "{\"definition\": \"portmaster\", \"kind\": \"port\", \"first_frame_timeout_s\": 60}");
    next = nextGame();
    EXPECT_EQ(next.firstFrameTimeoutMs, 60000);
    EXPECT_TRUE(next.port);
    writeFile(path, "{\"definition\": \"joey64\", \"kind\": \"standalone\", \"first_frame_timeout_s\": 60}");
    next = nextGame();
    EXPECT_EQ(next.firstFrameTimeoutMs, 60000);
    EXPECT_FALSE(next.port);
    unsetenv(kLaunchJsonEnv);
}

// ---- The plane against a fake hook -----------------------------------------------------------------

TEST_F(PlaneTest, TakesTheHooksBuffersAndSendsAFrame) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    EXPECT_EQ(gpu.count("begin 640x480"), 1);
    ASSERT_TRUE(p->present());
    const std::string line = hook.next();
    ASSERT_EQ(line.compare(0, 6, "frame "), 0) << line;
    const int idx = atoi(line.c_str() + 6);
    EXPECT_TRUE(idx >= 0 && idx < kSetSize);
    EXPECT_EQ(gpu.lastFinish().first, idx);
    EXPECT_TRUE(gpu.lastFinish().second == Alpha::Premult);
    EXPECT_FALSE(p->relayoutWanted());
}

TEST_F(PlaneTest, FrameOnlyAfterTheFenceAndShowAfterIt) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    gpu.holdFences = true;
    ASSERT_TRUE(p->present());
    ASSERT_TRUE(p->sendVerb("show"));
    EXPECT_EQ(hook.next(150), "");   // nothing passes the frame that waits for its fence
    gpu.holdFences = false;
    EXPECT_EQ(hook.next().compare(0, 6, "frame "), 0);
    EXPECT_EQ(hook.next(), "show\n");
}

TEST_F(PlaneTest, HideDropsFramesNotYetSent) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    gpu.holdFences = true;
    ASSERT_TRUE(p->present());
    ASSERT_TRUE(p->sendVerb("hide"));
    gpu.holdFences = false;
    EXPECT_EQ(hook.next(), "hide\n");   // the frame drawn before the hide never reaches the hook
    EXPECT_EQ(hook.next(150), "");
    // Its buffer is Nano's again: three frames go out with no release.
    for (int i = 0; i < 3; i++) {
        ASSERT_TRUE(p->present()) << i;
        EXPECT_EQ(hook.next().compare(0, 6, "frame "), 0);
    }
}

TEST_F(PlaneTest, AReleaseGivesABufferBack) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    std::vector<int> sent;
    for (int i = 0; i < 3; i++) {
        ASSERT_TRUE(p->present());
        const std::string line = hook.next();
        ASSERT_EQ(line.compare(0, 6, "frame "), 0);
        sent.push_back(atoi(line.c_str() + 6));
    }
    EXPECT_FALSE(p->present());   // the hook holds all three: the frame is dropped after kFreeWaitMs
    ASSERT_TRUE(hook.send("release " + std::to_string(sent[0]) + "\n"));
    ASSERT_TRUE(compat_test::eventually([&] { return p->present(); }));
    EXPECT_EQ(hook.next(), "frame " + std::to_string(sent[0]) + "\n");
}

TEST_F(PlaneTest, MirrorsTheHooksLinesAndTellsTheStageThePath) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    ASSERT_TRUE(hook.ok());
    ASSERT_TRUE(hook.send("hello 1 4242\n"));
    ASSERT_TRUE(hook.send("shader compile_fail pass 2 failed\n"));
    ASSERT_TRUE(hook.send("grid x=320/2.250/bilinear y=unlocked(bob)\n"));
    ASSERT_TRUE(hook.send("target composition\n"));
    ASSERT_TRUE(hook.send("path a overlay 45 above the game\n"));
    ASSERT_TRUE(compat_test::eventually([] { return get(kPathKey) == "a overlay 45 above the game"; }));
    EXPECT_EQ(get(kShaderStatusKey), "compile_fail");
    EXPECT_EQ(get(kShaderReasonKey), "pass 2 failed");
    EXPECT_EQ(get(kRenderEngineKey), "gl");
    EXPECT_EQ(get(kCropStateKey), "x=320/2.250/bilinear y=unlocked(bob)");
    EXPECT_EQ(get(kTargetNowKey), "composition");
    EXPECT_TRUE(p->path() == Path::A);
    ASSERT_TRUE(compat_test::eventually([&] { return stage.has("path a overlay 45 above the game"); }));
}

TEST_F(PlaneTest, HeartbeatWhileShownOrGatedThenOff) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    p->setActivity(true, false);
    EXPECT_EQ(hook.next(2000, true), "heartbeat\n");
    ASSERT_TRUE(compat_test::eventually([&] { return stage.count("heartbeat") >= 2; }, 2000));   // every 500 ms
    p->setActivity(false, true);   // the gate alone still beats
    const int before = stage.count("heartbeat");
    ASSERT_TRUE(compat_test::eventually([&] { return stage.count("heartbeat") > before; }, 2000));
    EXPECT_FALSE(stage.has("heartbeat off"));
    p->setActivity(false, false);
    ASSERT_TRUE(compat_test::eventually([&] { return stage.has("heartbeat off"); }));
}

TEST_F(PlaneTest, NoHeartbeatWhileAFenceIsStuck) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    gpu.holdFences = true;
    ASSERT_TRUE(p->present());
    p->setActivity(true, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(kStuckMs + 700));
    const int beats = stage.count("heartbeat");
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
    EXPECT_EQ(stage.count("heartbeat"), beats);   // stopped: the watchdogs see a hung overlay
    gpu.holdFences = false;
    ASSERT_TRUE(compat_test::eventually([&] { return stage.count("heartbeat") > beats; }, 2000));
}

TEST_F(PlaneTest, NoHookByTheFirstFrameTimeoutIsAMiss) {
    std::unique_ptr<PlaneLayer> p = started(1000);
    ASSERT_TRUE(compat_test::eventually([] { return get(kPathKey) == "none no hook within 1 s"; }, 4000));
    EXPECT_TRUE(p->path() == Path::None);
    ASSERT_TRUE(compat_test::eventually([&] { return stage.has("path none no-hook"); }));
    // A hook that comes after all says its own path.
    FakeHook hook(sock);
    ASSERT_TRUE(hook.send("hello 1 7\n"));
    ASSERT_TRUE(hook.send("path a late but here\n"));
    ASSERT_TRUE(compat_test::eventually([] { return get(kPathKey) == "a late but here"; }));
}

// Parity item 4: another game started under the same overlay. The old game's hook says nothing of the new one,
// and without its own miss the stage would take a program no hook reaches for one that never started.
TEST_F(PlaneTest, ASwitchsNextGameWithoutAHookIsAMissToo) {
    std::unique_ptr<PlaneLayer> p = started();
    {
        FakeHook old(sock);
        ASSERT_TRUE(old.send("hello 1 4242\n"));
        ASSERT_TRUE(old.send("path a the old game\n"));
        ASSERT_TRUE(compat_test::eventually([] { return get(kPathKey) == "a the old game"; }));
    }
    ASSERT_TRUE(compat_test::eventually([&] { return !p->connected(); }));
    p->nextGame(1000);
    EXPECT_TRUE(p->path() != Path::A);
    ASSERT_TRUE(compat_test::eventually([] { return get(kPathKey) == "none no hook within 1 s"; }, 4000));
    ASSERT_TRUE(compat_test::eventually([&] { return stage.has("path none no-hook"); }));
    // A port that had only been unpacking says its path when it draws.
    FakeHook hook(sock);
    ASSERT_TRUE(hook.send("hello 1 7\n"));
    ASSERT_TRUE(hook.send("path a late but here\n"));
    ASSERT_TRUE(compat_test::eventually([] { return get(kPathKey) == "a late but here"; }));
}

// Its hook connected before the session had answered: no miss.
TEST_F(PlaneTest, ASwitchsNextGameWhoseHookIsHereAlreadyIsNoMiss) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    ASSERT_TRUE(hook.send("hello 1 7\n"));
    ASSERT_TRUE(hook.send("path a here\n"));
    ASSERT_TRUE(compat_test::eventually([] { return get(kPathKey) == "a here"; }));
    p->nextGame(100);
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    EXPECT_EQ(get(kPathKey), "a here");
    EXPECT_FALSE(stage.has("path none no-hook"));
}

TEST_F(PlaneTest, AllocIsAnsweredWithNanosOwnBuffers) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    ASSERT_TRUE(hook.send("hello 1 4242\n"));
    ASSERT_TRUE(hook.send("alloc 0 3 0x34325241 480 640 premult 0x800000000000001,0x800000000000051\n"));
    ASSERT_TRUE(compat_test::eventually([&] { return p->connected() && p->bufferSize().w == 480; }));
    ASSERT_TRUE(p->attach(std::unique_ptr<Gpu>(new FakeGpu(&gpu)), 480, 640));   // pumps
    EXPECT_EQ(gpu.count("alloc 0 3"), 1);
    // The layout the buffers have, not the one asked for, and each buffer at its own index.
    EXPECT_EQ(hook.next(), "buffers 0 3 0x34325241 0x800000000000051 480 640 1984 premult\n");
    ASSERT_EQ(hook.got.size(), 3u);
    for (size_t i = 0; i < 3; i++) EXPECT_EQ(hook.got[i], gpu.targets[i].buffer) << i;
    ASSERT_TRUE(p->present());
    EXPECT_EQ(hook.next().compare(0, 6, "frame "), 0);
}

TEST_F(PlaneTest, PathDDrawsOpaqueOverTheFrozenFrame) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook, "straight");
    ASSERT_TRUE(p->present());
    EXPECT_TRUE(gpu.lastFinish().second == Alpha::Straight);   // (a) on H700's straight plane
    hook.next();
    ASSERT_TRUE(hook.send("path d the plane was refused\n"));
    ASSERT_TRUE(hook.send("frozen 0x34325258 0x0 640 480 2624 4096\n", 1));
    ASSERT_TRUE(compat_test::eventually([&] { return p->path() == Path::D; }));
    ASSERT_TRUE(compat_test::eventually([&] {
        p->pump();
        std::lock_guard<std::mutex> l(gpu.mu);
        return gpu.frozen;
    }));
    EXPECT_EQ(gpu.frozenLayout.pitch, 2624u);
    EXPECT_EQ(gpu.frozenLayout.offset, 4096u);
    ASSERT_TRUE(p->present());
    EXPECT_TRUE(gpu.lastFinish().second == Alpha::Opaque);
    // The primary refused it after all: drawn by the game's own swap, over the running game. An opaque
    // frame would hide the game, and the quad blends premultiplied whatever the plane took.
    ASSERT_TRUE(hook.send("path c drawn into the game's frame, the game not held\n"));
    ASSERT_TRUE(compat_test::eventually([&] { return p->path() == Path::C; }));
    ASSERT_TRUE(p->present());
    EXPECT_TRUE(gpu.lastFinish().second == Alpha::Premult);
    // A hide drops the frozen frame (the next pause sends a new one).
    p->sendVerb("hide");
    p->pump();
    std::lock_guard<std::mutex> l(gpu.mu);
    EXPECT_FALSE(gpu.frozen);
}

TEST_F(PlaneTest, AnOpaqueLayerIsOpaqueOnEveryPath) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook, "straight");
    p->setOpaque(true);
    ASSERT_TRUE(p->present());
    EXPECT_TRUE(gpu.lastFinish().second == Alpha::Opaque);
}

TEST_F(PlaneTest, ANewConnectionIsToldTheGateAndTheMenu) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook first(sock);
    connectWithBuffers(p.get(), &first);
    p->setActivity(true, true);
    FakeHook second(sock);
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(second.next(), "pause on\n");
    EXPECT_EQ(second.next(), "show\n");
    // The first connection is closed (its hook lifts its gate, 2A.6), and its buffers went with it.
    EXPECT_TRUE(first.closed());
    EXPECT_FALSE(p->present());
}

// CU-ARCD-19: the launcher's picture stays when the game ends; a menu over the game never does.
TEST_F(PlaneTest, OnlyTheLaunchersPictureIsKept) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    ASSERT_TRUE(hook.ok());
    ASSERT_TRUE(compat_test::eventually([&] { return p->connected(); }));
    ASSERT_TRUE(p->sendVerb("show"));
    EXPECT_EQ(hook.next(), "show\n");
    p->setOpaque(true);                       // the Quick Menu became the launcher
    EXPECT_EQ(hook.next(), "keep on\n");
    p->setOpaque(true);
    p->setOpaque(false);
    EXPECT_EQ(hook.next(), "keep off\n");    // said once, and taken back
    ASSERT_TRUE(p->sendVerb("hide"));
    EXPECT_EQ(hook.next(), "hide\n");
    p->setOpaque(true);                       // before the raise: with its show
    EXPECT_EQ(hook.next(150), "");
    ASSERT_TRUE(p->sendVerb("show"));
    p->setActivity(true, false);
    EXPECT_EQ(hook.next(), "show\n");
    EXPECT_EQ(hook.next(), "keep on\n");
    ASSERT_TRUE(p->sendVerb("hide"));         // the hook forgets it, so the next raise says it again
    EXPECT_EQ(hook.next(), "hide\n");
    ASSERT_TRUE(p->sendVerb("show"));
    EXPECT_EQ(hook.next(), "show\n");
    EXPECT_EQ(hook.next(), "keep on\n");
}

TEST_F(PlaneTest, ASwitchKeepsNoPicture) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook first(sock);
    ASSERT_TRUE(first.ok());
    ASSERT_TRUE(compat_test::eventually([&] { return p->connected(); }));
    p->setOpaque(true);
    ASSERT_TRUE(p->sendVerb("show"));
    EXPECT_EQ(first.next(), "show\n");
    EXPECT_EQ(first.next(), "keep on\n");
    FakeHook again(sock);                     // the game's process that attached last
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.next(), "show\n");
    EXPECT_EQ(again.next(), "keep on\n");
    p->keepPicture(false);
    EXPECT_EQ(again.next(), "keep off\n");
    FakeHook next(sock);                      // the next game's, with the launcher still up
    ASSERT_TRUE(next.ok());
    EXPECT_EQ(next.next(), "show\n");
    EXPECT_EQ(next.next(150), "");
    p->keepPicture(true);                     // the switch was refused
    EXPECT_EQ(next.next(), "keep on\n");
    ASSERT_TRUE(p->sendVerb("hide"));
    EXPECT_EQ(next.next(), "hide\n");
    p->keepPicture(true);
    EXPECT_EQ(next.next(150), "");            // nothing is up
}

TEST_F(PlaneTest, ADifferentSizeLaysOutAgainOnlyWhileHidden) {
    std::unique_ptr<PlaneLayer> p = started();
    EXPECT_EQ(p->carriedSize().w, 0);
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    p->setActivity(true, false);
    ASSERT_TRUE(hook.send("buffers 0 3 0x34325241 0x0 1280 720 5120 premult\n", 3));   // the game set a mode
    ASSERT_TRUE(compat_test::eventually([&] { return p->relayoutWanted(); }));
    p->pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_EQ(relayouts.load(), 0);   // shown: drawn scaled, never torn down under the user
    // The hide, in OverlayLayer.cpp's order: the render thread pumps while still shown, then the Book
    // hides. The link thread starts the relayout; no later pump does.
    p->pump();
    p->setActivity(false, false);
    ASSERT_TRUE(compat_test::eventually([&] { return relayouts.load() == 1; }));
    EXPECT_FALSE(relayoutOnTestThread.load());
    EXPECT_FALSE(p->relayoutWanted());
    EXPECT_EQ(get(kLayoutKey), "1280x720");   // carried to the overlay the relayout starts
    p->setActivity(false, false);
    p->pump();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_EQ(relayouts.load(), 1);   // once

    // The overlay thimsy-stage starts again for the same launch lays out at the hook's size, even
    // before the hook's `buffers` come (CU-OVERLAY-NANO-4).
    p.reset();
    std::unique_ptr<PlaneLayer> next = started();
    EXPECT_EQ(next->bufferSize().w, 0);
    EXPECT_EQ(next->carriedSize().w, 1280);
    EXPECT_EQ(next->carriedSize().h, 720);
}

TEST_F(PlaneTest, ASummonsPumpNeverLaysOutAgain) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    // The menu stays shown while the buffers change: ready() and present() pump on the render thread
    // (a raise's first frame), and none of them restarts the overlay.
    p->setActivity(true, false);
    ASSERT_TRUE(hook.send("buffers 0 3 0x34325241 0x0 1280 720 5120 premult\n", 3));
    ASSERT_TRUE(compat_test::eventually([&] { return p->relayoutWanted(); }));
    for (int i = 0; i < 5; i++) {
        p->pump();
        p->bindCanvas();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_EQ(relayouts.load(), 0);
    EXPECT_TRUE(p->relayoutWanted());
    EXPECT_FALSE(relayoutOnTestThread.load());
    // A layout that disagrees with buffers already there (attach after `buffers`): the link thread is
    // woken and lays out again once the layer is idle, not the attach's own pump. The layer that went
    // hung up on the hook, which connects again.
    p->detach();
    FakeHook again(sock);
    ASSERT_TRUE(again.ok());
    ASSERT_TRUE(again.send("buffers 0 3 0x34325241 0x0 1280 720 5120 premult\n", 3));
    ASSERT_TRUE(compat_test::eventually([&] { return p->connected() && p->bufferSize().w == 1280; }));
    ASSERT_TRUE(p->attach(std::unique_ptr<Gpu>(new FakeGpu(&gpu)), 640, 480));
    ASSERT_TRUE(compat_test::eventually([&] { return relayouts.load() == 1; }));
    EXPECT_FALSE(relayoutOnTestThread.load());
}

TEST_F(PlaneTest, ANewLaunchClearsTheLastLaunchsPath) {
    property_set(kLaunchKey, "1");
    property_set(kPathKey, "a an earlier game");
    property_set(kLayoutKey, "1920x1080");
    {
        std::unique_ptr<PlaneLayer> p = started();
        EXPECT_EQ(get(kPathKey), "");
        EXPECT_EQ(get(kLayoutKey), "");   // an earlier launch's size is not this game's
        EXPECT_EQ(p->carriedSize().w, 0);
        EXPECT_EQ(get(kLaunchKey), std::to_string(static_cast<long>(getppid())));
    }
    // The same stage's overlay again (a respawn): the path stays.
    property_set(kPathKey, "c 3 refusals");
    std::unique_ptr<PlaneLayer> p = started();
    EXPECT_EQ(get(kPathKey), "c 3 refusals");
}

TEST_F(PlaneTest, VerbsNeedAHook) {
    std::unique_ptr<PlaneLayer> p = started();
    EXPECT_FALSE(p->sendVerb("show"));
    EXPECT_FALSE(p->present());   // no layer
    ASSERT_TRUE(p->attach(std::unique_ptr<Gpu>(new FakeGpu(&gpu)), 640, 480));
    EXPECT_FALSE(p->present());   // no hook, no buffers
    p->detach();
    EXPECT_EQ(gpu.count("end"), 1);
}

// ---- The seam over the plane -------------------------------------------------------------------------

namespace ol = nanoseam::overlaylayer;

namespace {
// The platform's game pause, which the layer hands its gate. A process installs its platform once.
void installPlatform() {
    static bool installed = false;
    if (installed) return;
    installed = true;
    std::unique_ptr<nanoplat::Platform> platform(new nanoplat::Platform());
    nanolinux::gamepause::Options po;
    po.stagePath = "/nonexistent/stage.sock";
    platform->pause = nanolinux::gamepause::create(po);
    nanoplat::install(std::move(platform));
}
}  // namespace

TEST_F(PlaneTest, TheSeamInTheOverlayProcess) {
    EXPECT_FALSE(ol::available());   // not the overlay process
    installPlatform();
    GpuLog* log = &gpu;
    ASSERT_TRUE(enableOverlayProcess(options(), [log](void*, void*) { return std::unique_ptr<Gpu>(new FakeGpu(log)); }));
    EXPECT_TRUE(ol::available());
    PlaneLayer* p = processPlane();
    ASSERT_NE(p, nullptr);
    EXPECT_EQ(ol::appBehind(), ol::AppBehind::Starting);   // the game loads: the menu is not built yet
    FakeHook hook(sock);
    ASSERT_TRUE(hook.send("hello 1 4242\n"));
    ASSERT_TRUE(hook.send("buffers 0 3 0x34325241 0x0 480 640 1920 premult\n", 3));
    ASSERT_TRUE(compat_test::eventually([&] { return p->bufferSize().w == 480; }));
    EXPECT_EQ(ol::appBehind(), ol::AppBehind::Up);         // its picture is up

    ol::Spec spec;
    spec.width = 1920;   // readyToRun's guess: the layer's own size wins
    spec.height = 1080;
    // ORIENT (W40-D4a): the buffers are at the portrait panel's mode; the home published its turn.
    property_set("sys.thimsy.display.rotation", "270");
    // The Screen Orientation row on Landscape (reverse), Nano's own turn on top (parity item 20).
    property_set("persist.gammaos.nano.orientation", "rev_landscape");
    ol::Created made;
    ASSERT_TRUE(ol::create(spec, &made));
    property_set("persist.gammaos.nano.orientation", "");
    EXPECT_EQ(made.window, nullptr);   // Nano draws into the plane's canvas
    EXPECT_EQ(made.width, 480);
    EXPECT_EQ(made.height, 640);
    EXPECT_EQ(made.turnDeg, 90);       // 270 + 180: Nano lays out 640x480 and draws turned
    EXPECT_EQ(made.homeTurnDeg, 180);  // the row's part, which the canvas takes apart (CU-GROUP-W40-7)
    EXPECT_TRUE(ol::ready());
    EXPECT_EQ(gpu.count("import "), 3);

    // A raise: the first frame, then the show; the gate as `pause on`.
    int display = 0, surface = 0;
    ASSERT_TRUE(ol::present(&display, &surface));
    ol::show();
    EXPECT_EQ(hook.next().compare(0, 6, "frame "), 0);
    EXPECT_EQ(hook.next(), "show\n");
    ol::Gate gate = ol::gamePauseGate();
    ASSERT_TRUE(static_cast<bool>(gate));
    EXPECT_TRUE(gate(true));
    EXPECT_EQ(hook.next(), "pause on\n");
    ASSERT_TRUE(compat_test::eventually([&] { return stage.has("heartbeat"); }));
    // Parity item 20: the live turn goes to the hook on the same connection, through the verb sender
    // the layer handed the pause with its gate. A config program (ScummVM) launched unturned on this
    // landscape panel, turned Portrait over it: the hook's copy turns it 90, counter-clockwise
    // as every program's turn (CU-APPS-TURN-1).
    const std::string launch = dir_ / "launch.json";
    {
        FILE* f = fopen(launch.c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs(R"({"rotation":0,"rotation_mode":"config","sdl_program":"0","close":"sigterm"})", f);
        fclose(f);
        setenv("THIMSY_LAUNCH_JSON", launch.c_str(), 1);
        EXPECT_TRUE(nanoplat::get().pause->turnLive("portrait"));
        EXPECT_EQ(hook.next(), "turn 90\n");
        EXPECT_TRUE(nanoplat::get().pause->turnLive("landscape"));   // the launch's own: the copy off
        EXPECT_EQ(hook.next(), "turn 0\n");
    }
    // The pause ends with the menu still up, and comes back.
    EXPECT_TRUE(gate(false));
    EXPECT_EQ(hook.next(), "pause off\n");
    EXPECT_TRUE(gate(true));
    EXPECT_EQ(hook.next(), "pause on\n");
    ol::hide();
    EXPECT_EQ(hook.next(), "hide\n");
    // The parked banner over the game comes and goes with its crop.
    ol::setCrop(10, 10, 200, 60, ol::Visibility::Show);
    EXPECT_EQ(hook.next(), "show\n");
    ol::setCrop(20, 10, 200, 60, ol::Visibility::Keep);
    ol::setCrop(0, 0, 0, 0, ol::Visibility::Hide);
    EXPECT_EQ(hook.next(), "hide\n");
    // destroy opens the gate the hide left (the Book's rule: hide already opened it, so nothing more).
    ol::destroy();
    EXPECT_FALSE(ol::ready());
    EXPECT_EQ(gpu.count("end"), 1);
    // With the layer gone the pause has no hook connection: a live turn is not sent.
    EXPECT_FALSE(nanoplat::get().pause->turnLive("portrait"));
    unsetenv("THIMSY_LAUNCH_JSON");
    ASSERT_TRUE(compat_test::eventually([&] { return stage.has("heartbeat off"); }));
    stopOverlayProcess();
    EXPECT_FALSE(ol::available());
    struct stat st;
    EXPECT_NE(lstat(sock.c_str(), &st), 0);   // the socket file goes with the plane
}

// A game that makes its video again has no hook for a second. A gate asked for or lifted then is what the
// next hook is told: else the game runs on under the menu, or stands still with the menu gone.
TEST_F(PlaneTest, TheGateAskedForWithNoHookReachesTheNextOne) {
    installPlatform();
    // This launch's earlier overlay was laid out again at the hook's size. The new one takes it, or it
    // would start again and again.
    property_set(kLaunchKey, std::to_string(static_cast<long>(getppid())).c_str());
    property_set(kLayoutKey, "1234x567");
    GpuLog* log = &gpu;
    ASSERT_TRUE(enableOverlayProcess(options(), [log](void*, void*) { return std::unique_ptr<Gpu>(new FakeGpu(log)); }));
    PlaneLayer* p = processPlane();
    ASSERT_NE(p, nullptr);
    ol::Created made;
    ASSERT_TRUE(ol::create(ol::Spec(), &made));
    EXPECT_EQ(made.width, 1234);
    EXPECT_EQ(made.height, 567);
    ol::Gate gate = ol::gamePauseGate();
    ASSERT_TRUE(static_cast<bool>(gate));
    EXPECT_FALSE(gate(true));
    ol::show();
    {
        FakeHook hook(sock);
        ASSERT_TRUE(hook.ok());
        EXPECT_EQ(hook.next(), "pause on\n");
        EXPECT_EQ(hook.next(), "show\n");
    }
    ASSERT_TRUE(compat_test::eventually([&] { return !p->connected(); }));
    EXPECT_FALSE(gate(false));
    FakeHook second(sock);
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(second.next(), "show\n");
    // The overlay ends with the game paused under it: hung up on, the hook lets the game go.
    EXPECT_TRUE(gate(true));
    EXPECT_EQ(second.next(), "pause on\n");
    ol::destroy();
    EXPECT_TRUE(second.closed());
}

// ---- Follow Screen over the game (W40-D12b) -----------------------------------------------------------

namespace {

using nanolinux::overlayfollow::GameFollow;
using nanolinux::overlayfollow::readSamples;
using nanolinux::overlayfollow::sampleBytes;
using nanolinux::overlayfollow::sampleLine;

// The hook's writer (core/menu_proto.c's tp_sample_init, tp_sample_next_slot, tp_sample_commit), as
// its documentation gives it: the header, then sample seq in slot seq & 1, seq published last.
struct HookSamples {
    explicit HookSamples(int n) : n(n), bytes(sampleBytes(n)) {
        fd = memfd_create("test-samples", MFD_CLOEXEC);
        if (fd < 0 || ftruncate(fd, static_cast<off_t>(bytes)) != 0) return;
        map = static_cast<uint8_t*>(mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        if (map == MAP_FAILED) {
            map = nullptr;
            return;
        }
        const uint32_t head[3] = {0x504d5354u, static_cast<uint32_t>(n), 0u};
        memcpy(map, head, sizeof head);
    }
    ~HookSamples() {
        if (map) munmap(map, bytes);
        if (fd >= 0) close(fd);
    }
    uint32_t seq() const { return __atomic_load_n(reinterpret_cast<const uint32_t*>(map) + 2, __ATOMIC_ACQUIRE); }
    // One sample of a single colour.
    void write(uint8_t r, uint8_t g, uint8_t b) {
        const uint32_t next = seq() + 1;
        uint8_t* slot = map + 64 + static_cast<size_t>(next & 1u) * n * n * 4;
        for (int i = 0; i < n * n; i++) {
            slot[i * 4 + 0] = r;
            slot[i * 4 + 1] = g;
            slot[i * 4 + 2] = b;
            slot[i * 4 + 3] = 255;
        }
        __atomic_store_n(reinterpret_cast<uint32_t*>(map) + 2, next, __ATOMIC_RELEASE);
    }
    int dupFd() const { return fcntl(fd, F_DUPFD_CLOEXEC, 0); }
    const int n;
    const size_t bytes;
    int fd = -1;
    uint8_t* map = nullptr;
};

// What the shared pipeline makes of a single colour.
std::string pipelineHex(uint8_t r, uint8_t g, uint8_t b, int n, float level) {
    std::vector<uint8_t> px(static_cast<size_t>(n) * n * 4);
    for (int i = 0; i < n * n; i++) {
        px[i * 4 + 0] = r;
        px[i * 4 + 1] = g;
        px[i * 4 + 2] = b;
        px[i * 4 + 3] = 255;
    }
    int R = 0, G = 0, B = 0;
    if (!nanorgbfollow::colourOf(px.data(), n, n, n * 4, level, R, G, B)) return "";
    return gammargb::toHex(R, G, B);
}

class FollowTest : public PlaneTest {
 protected:
    std::unique_ptr<PlaneLayer> startedWithFollow() {
        nanolinux::overlayfollow::Env env;
        env.request = [this] {
            std::lock_guard<std::mutex> l(mu);
            return req;
        };
        env.screenLevel = [] { return 1.0f; };
        env.publish = [this](const std::string& hex) {
            std::lock_guard<std::mutex> l(mu);
            published.push_back(hex);
        };
        env.rampHere = false;
        Options o = options();
        o.follow = std::make_shared<GameFollow>(std::move(env));
        std::unique_ptr<PlaneLayer> p(new PlaneLayer(std::move(o)));
        EXPECT_TRUE(p->start());
        return p;
    }
    void setRequest(bool on, int n = 16, int fps = 30, bool preFx = true) {
        std::lock_guard<std::mutex> l(mu);
        req.on = on;
        req.n = n;
        req.fps = fps;
        req.preFx = preFx;
    }
    std::vector<std::string> colours() {
        std::lock_guard<std::mutex> l(mu);
        return published;
    }
    std::mutex mu;
    nanorgbfollow::GameRequest req;
    std::vector<std::string> published;
};

}  // namespace

TEST(OverlayFollowProto, TheSharedRequestFromTheKeys) {
    compat_test::ScratchDir dir;
    std::string err;
    ASSERT_TRUE(nanocompat::init(compat_test::storeOptions(dir, false), &err)) << err;
    const nanorgbfollow::GateDefaults linuxGate{true, "follow"};
    nanorgbfollow::GameRequest r = nanorgbfollow::readGameRequest(linuxGate, true);
    EXPECT_TRUE(r.on);   // unset: on, Follow Screen (OQ-RGBFOLLOW)
    EXPECT_EQ(r.n, 64);
    EXPECT_EQ(r.fps, 6);
    EXPECT_TRUE(r.preFx);
    property_set("persist.gammaos.rgb.sample_size_px", "32");
    property_set("persist.gammaos.rgb.fps", "90");
    property_set("persist.gammaos.rgb.sample.pre_fx", "0");
    r = nanorgbfollow::readGameRequest(linuxGate, true);
    EXPECT_EQ(r.n, 32);
    EXPECT_EQ(r.fps, 60);   // Sampling FPS's own clamp
    EXPECT_FALSE(r.preFx);
    EXPECT_FALSE(nanorgbfollow::readGameRequest(linuxGate, false).on);   // the screen off
    property_set("persist.gammaos.rgb.effect", "rainbow");
    EXPECT_FALSE(nanorgbfollow::readGameRequest(linuxGate, true).on);    // another effect owns the LEDs
    EXPECT_TRUE(nanorgbfollow::readGameRequest(linuxGate, false) == nanorgbfollow::GameRequest());
}

TEST(OverlayFollowProto, TheLinesInTheHooksFormat) {
    nanorgbfollow::GameRequest r;
    EXPECT_EQ(sampleLine(r), "sample off\n");   // tp_proto_sample(0, ...)
    r.on = true;
    r.n = 24;
    r.fps = 30;
    EXPECT_EQ(sampleLine(r), "sample 24 30 1\n");
    r.preFx = false;
    r.n = 300;
    EXPECT_EQ(sampleLine(r), "sample 256 30 0\n");
    Msg m;
    ASSERT_TRUE(parse("samples 24\n", &m));   // tp_proto_samples
    EXPECT_TRUE(m.kind == Kind::Samples);
    EXPECT_EQ(m.n, 24);
    EXPECT_FALSE(parse("samples 4\n", &m));
    EXPECT_FALSE(parse("samples 257\n", &m));
    EXPECT_FALSE(parse("samples\n", &m));
    EXPECT_FALSE(parse("samples 16 1\n", &m));
    EXPECT_FALSE(parse("sample 16 30 1\n", &m));   // Nano's own line
}

TEST(OverlayFollowProto, ReadsTheHooksSeqlock) {
    EXPECT_EQ(sampleBytes(8), 64u + 512u);
    EXPECT_EQ(sampleBytes(7), 0u);
    HookSamples h(8);
    ASSERT_NE(h.map, nullptr);
    uint8_t out[8 * 8 * 4];
    int n = 0;
    EXPECT_EQ(readSamples(h.map, h.bytes, out, sizeof out, &n), 0u);   // none yet
    EXPECT_EQ(n, 8);
    h.write(10, 20, 30);
    EXPECT_EQ(readSamples(h.map, h.bytes, out, sizeof out, &n), 1u);
    EXPECT_EQ(out[0], 10);
    EXPECT_EQ(out[255], 255);
    h.write(40, 50, 60);
    EXPECT_EQ(readSamples(h.map, h.bytes, out, sizeof out, &n), 2u);
    EXPECT_EQ(out[2], 60);
    EXPECT_EQ(readSamples(h.map, h.bytes, out, 16, &n), 0u);           // out too small
    EXPECT_EQ(readSamples(h.map, 100, out, sizeof out, &n), 0u);        // a map too small for its n
    h.map[0] = 0;
    EXPECT_EQ(readSamples(h.map, h.bytes, out, sizeof out, &n), 0u);    // not the samples
}

// A hook that never rests against the reader: no copy taken for whole may mix two samples. With a
// seq one higher taken for whole it did (the hook, done with the other slot, was already writing
// the copied one again). The writer fills a slot from its end, a byte at a time: over what a copy
// under way has yet to reach, and slower than the copy.
TEST(OverlayFollowProto, ACopyTheHookOvertookIsNotTakenForWhole) {
    const int n = 256;
    const size_t one = static_cast<size_t>(n) * n * 4;
    HookSamples h(n);
    ASSERT_NE(h.map, nullptr);
    const auto write = [&h, one](uint8_t v) {
        const uint32_t next = h.seq() + 1;
        uint8_t* slot = h.map + 64 + static_cast<size_t>(next & 1u) * one;
        for (size_t i = one; i-- > 0;) __atomic_store_n(&slot[i], v, __ATOMIC_RELAXED);
        __atomic_store_n(reinterpret_cast<uint32_t*>(h.map) + 2, next, __ATOMIC_RELEASE);
    };
    write(1);
    std::atomic<bool> stop{false};
    std::thread hook([&] {
        for (uint8_t v = 2; !stop.load(); v = static_cast<uint8_t>(v == 255 ? 1 : v + 1)) write(v);
    });
    std::vector<uint8_t> out(one);
    int whole = 0, torn = 0, got = 0;
    const int reads = 4000;
    for (int r = 0; r < reads; r++) {
        if (readSamples(h.map, h.bytes, out.data(), out.size(), &got) == 0) continue;
        whole++;
        bool mixed = out[one - 1] != out[0];
        for (size_t i = 61; !mixed && i < one; i += 61) mixed = out[i] != out[0];
        if (mixed) torn++;
    }
    stop.store(true);
    hook.join();
    EXPECT_EQ(torn, 0) << "of " << whole << " copies taken for whole";
    EXPECT_GT(whole, reads / 2);
}

// The link thread wakes when tick() says, and every wake at Sampling FPS reads a sample: a wake
// rounded down came before the shared Follower's period was over, read nothing, and the sample came
// a whole wait later (3 a second for 6 asked).
TEST(OverlayFollowPacing, ReadsSamplesAtTheRateAsked) {
    for (int fps : {6, 7, 30, 60}) {
        HookSamples h(8);
        ASSERT_NE(h.map, nullptr);
        nanolinux::overlayfollow::Env env;
        env.request = [fps] {
            nanorgbfollow::GameRequest r;
            r.on = true;
            r.n = 8;
            r.fps = fps;
            r.preFx = true;
            return r;
        };
        env.rates = [fps] {
            nanorgbfollow::Rates r;
            r.fps = fps;
            r.fade = false;
            return r;
        };
        env.screenLevel = [] { return 1.0f; };
        env.publish = [](const std::string&) {};
        GameFollow f(std::move(env));
        f.onSamples(8, h.dupFd());
        ASSERT_TRUE(f.mapped());
        int64_t now = 5000;
        const int64_t end = now + 10 * 1000;
        while (now < end) {
            h.write(static_cast<uint8_t>(now), 0, 0);   // the game draws faster than the reader asks
            int wait = -1;
            f.tick(now, true, &wait);
            ASSERT_GE(wait, 0);
            now += std::max(wait, 1);
        }
        EXPECT_GE(f.samplesRead(), fps * 10 * 95 / 100) << fps << " a second asked";
        EXPECT_LE(f.samplesRead(), fps * 10 + 1) << fps << " a second asked";
    }
}

TEST_F(FollowTest, AsksMapsAndPublishesTheSharedColour) {
    setRequest(true, 16, 30, true);
    std::unique_ptr<PlaneLayer> p = startedWithFollow();
    FakeHook hook(sock);
    ASSERT_TRUE(hook.ok());
    ASSERT_TRUE(hook.send("hello 1 4242\n"));
    EXPECT_EQ(hook.next(), "sample 16 30 1\n");
    HookSamples h(16);
    ASSERT_NE(h.map, nullptr);
    h.write(255, 0, 0);
    ASSERT_TRUE(hook.sendFds("samples 16\n", {h.dupFd()}));
    const std::string red = pipelineHex(255, 0, 0, 16, 1.0f);
    ASSERT_FALSE(red.empty());
    ASSERT_TRUE(compat_test::eventually([&] { return !colours().empty(); })) << "no colour published";
    EXPECT_EQ(colours().back(), red);
    // A new sample, a new colour; the same sample again publishes nothing.
    h.write(0, 0, 255);
    const std::string blue = pipelineHex(0, 0, 255, 16, 1.0f);
    ASSERT_TRUE(compat_test::eventually([&] { return colours().back() == blue; }));
    const size_t had = colours().size();
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    EXPECT_EQ(colours().size(), had);
    // Off: `sample off` within a look, and the colour is left alone.
    setRequest(false);
    EXPECT_EQ(hook.next(2500), "sample off\n");
    h.write(0, 255, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    EXPECT_EQ(colours().size(), had);
    // On again as shown: asked again with prefx 0, and the map the hook already gave is read.
    setRequest(true, 16, 30, false);
    EXPECT_EQ(hook.next(2500), "sample 16 30 0\n");
    const std::string green = pipelineHex(0, 255, 0, 16, 1.0f);
    ASSERT_TRUE(compat_test::eventually([&] { return colours().back() == green; }));
}

TEST_F(FollowTest, ANewConnectionIsAskedAgainAndAWrongMapIsRefused) {
    setRequest(true, 16, 10, true);
    std::unique_ptr<PlaneLayer> p = startedWithFollow();
    {
        FakeHook hook(sock);
        ASSERT_TRUE(hook.ok());
        EXPECT_EQ(hook.next(), "sample 16 10 1\n");
        HookSamples wrong(8);   // `samples 16` with an 8 x 8 map
        wrong.write(255, 0, 0);
        ASSERT_TRUE(hook.sendFds("samples 16\n", {wrong.dupFd()}));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        EXPECT_TRUE(colours().empty());
    }
    ASSERT_TRUE(compat_test::eventually([&] { return !p->connected(); }));
    FakeHook again(sock);
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.next(), "sample 16 10 1\n");   // at once, not at the next look
}

TEST_F(PlaneTest, NoFollowNoSampleLine) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    ASSERT_TRUE(hook.ok());
    ASSERT_TRUE(hook.send("hello 1 4242\n"));
    EXPECT_EQ(hook.next(300), "");
    ASSERT_TRUE(hook.send("samples 16\n", 1));   // ignored, its fd closed
    EXPECT_TRUE(p->connected());
}

// The Screenshot tile (parity-09): `shot <n>` to the hook, its fd to the writer, one at a time,
// and an unanswered shot dropped after kShotTimeoutMs.
TEST_F(PlaneTest, TheShotAnswerReachesTheWriter) {
    std::atomic<int64_t> clock{100000};
    std::mutex mu;
    std::vector<std::string> shots;
    Options o = options();
    o.nowMs = [&clock] { return clock.load(); };
    o.shotSink = [&](int fd, uint32_t w, uint32_t h, uint32_t stride) {
        std::lock_guard<std::mutex> l(mu);
        shots.push_back(std::to_string(w) + "x" + std::to_string(h) + "/" + std::to_string(stride));
        close(fd);
    };
    std::unique_ptr<PlaneLayer> p(new PlaneLayer(o));
    ASSERT_TRUE(p->start());
    EXPECT_FALSE(p->requestShot());   // no hook yet
    FakeHook hook(sock);
    ASSERT_TRUE(hook.ok());
    ASSERT_TRUE(hook.send("hello 1 4242\n"));
    ASSERT_TRUE(compat_test::eventually([&] { return p->connected(); }));
    ASSERT_TRUE(p->requestShot());
    EXPECT_TRUE(p->shotPending());
    EXPECT_FALSE(p->requestShot());   // one at a time
    EXPECT_EQ(hook.next(), "shot 1\n");
    ASSERT_TRUE(hook.send("shot 1 640 480 2560\n", 1));
    ASSERT_TRUE(compat_test::eventually([&] {
        std::lock_guard<std::mutex> l(mu);
        return shots.size() == 1;
    }));
    {
        std::lock_guard<std::mutex> l(mu);
        EXPECT_EQ(shots[0], "640x480/2560");
    }
    EXPECT_FALSE(p->shotPending());
    // A failure clears the pending shot too.
    ASSERT_TRUE(p->requestShot());
    EXPECT_EQ(hook.next(), "shot 2\n");
    ASSERT_TRUE(hook.send("shot 2 fail no-frame\n"));
    ASSERT_TRUE(compat_test::eventually([&] { return !p->shotPending(); }));
    // No answer in 3 s: dropped, and the next tap asks again.
    ASSERT_TRUE(p->requestShot());
    EXPECT_EQ(hook.next(), "shot 3\n");
    clock += kShotTimeoutMs + 1;
    ASSERT_TRUE(hook.send("shown\n"));   // wakes the link thread to notice the deadline
    ASSERT_TRUE(compat_test::eventually([&] { return !p->shotPending(); }));
    ASSERT_TRUE(p->requestShot());
    EXPECT_EQ(hook.next(), "shot 4\n");
    ASSERT_TRUE(hook.send("shot 4 640 480 2560\n", 1));
    ASSERT_TRUE(compat_test::eventually([&] { return !p->shotPending(); }));
}

// PR 160: what a lost hook asked for or was to be told never reaches the next one: neither the buffers
// it wanted made nor the lines that waited behind a frame.
TEST_F(PlaneTest, ALostHooksWorkIsNotTheNextOnes) {
    std::unique_ptr<PlaneLayer> p = started();
    ASSERT_TRUE(p->attach(std::unique_ptr<Gpu>(new FakeGpu(&gpu)), 480, 640));
    {
        FakeHook lost(sock);
        ASSERT_TRUE(lost.ok());
        ASSERT_TRUE(lost.send("alloc 0 3 0x34325241 480 640 premult 0x800000000000001\n"));
        ASSERT_TRUE(compat_test::eventually([&] { return p->bufferSize().w == 480; }));   // read, not pumped
    }
    ASSERT_TRUE(compat_test::eventually([&] { return !p->connected(); }));
    FakeHook second(sock);
    ASSERT_TRUE(second.ok());
    ASSERT_TRUE(compat_test::eventually([&] { return p->connected(); }));
    p->pump();
    EXPECT_EQ(gpu.count("alloc"), 0);
    EXPECT_FALSE(p->present());         // no buffers of this hook's yet
    EXPECT_EQ(second.next(200), "");    // no `buffers` it did not ask for

    // Its own buffers; then a line and a shot wait behind a frame's fence while a third hook comes.
    ASSERT_TRUE(second.send("buffers 0 3 0x34325241 0x0 480 640 1920 premult\n", 3));
    ASSERT_TRUE(compat_test::eventually([&] { return p->present(); }));
    EXPECT_EQ(second.next().compare(0, 6, "frame "), 0);
    gpu.holdFences = true;
    ASSERT_TRUE(p->present());
    ASSERT_TRUE(p->sendVerb("turn 90"));
    ASSERT_TRUE(p->requestShot());
    FakeHook third(sock);
    ASSERT_TRUE(third.ok());
    ASSERT_TRUE(compat_test::eventually([&] { return !p->shotPending(); }));   // the second is lost
    gpu.holdFences = false;
    EXPECT_EQ(third.next(300), "");
}

// PR 160: a hook that connects right after a line is told the state that line made.
TEST_F(PlaneTest, TheStateMovesWithItsLine) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook first(sock);
    ASSERT_TRUE(first.ok());
    ASSERT_TRUE(compat_test::eventually([&] { return p->connected(); }));
    ASSERT_TRUE(p->sendVerb("pause on"));
    ASSERT_TRUE(p->sendVerb("show"));
    EXPECT_EQ(first.next(), "pause on\n");
    EXPECT_EQ(first.next(), "show\n");
    FakeHook second(sock);
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(second.next(), "pause on\n");
    EXPECT_EQ(second.next(), "show\n");
    ASSERT_TRUE(p->sendVerb("hide"));   // opens the gate too (2A.6)
    EXPECT_EQ(second.next(), "hide\n");
    FakeHook third(sock);
    ASSERT_TRUE(third.ok());
    EXPECT_EQ(third.next(300), "");
}

// PR 160: buffers sent again and again while nothing pumps: only the last set is kept and made.
TEST_F(PlaneTest, BuffersSentAgainReplaceTheOnesWaiting) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    ASSERT_TRUE(hook.ok());
    for (int i = 0; i < 10; i++) ASSERT_TRUE(hook.send("buffers 0 3 0x34325241 0x0 320 240 1280 premult\n", 3));
    connectWithBuffers(p.get(), &hook);   // checks that three were imported
    EXPECT_EQ(gpu.count("import 0 640x480"), 1);
}

// PR 160: a layer made again while the game runs. The hook sends its buffers once per connection, so
// the layer that goes hangs up, and the hook that comes back draws on the new one.
TEST_F(PlaneTest, ALayerMadeAgainPresentsAgain) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    ASSERT_TRUE(p->present());
    EXPECT_EQ(hook.next().compare(0, 6, "frame "), 0);
    p->detach();
    EXPECT_FALSE(p->connected());
    EXPECT_EQ(p->bufferSize().w, 0);
    EXPECT_TRUE(hook.closed());
    ASSERT_TRUE(p->attach(std::unique_ptr<Gpu>(new FakeGpu(&gpu)), 640, 480));
    EXPECT_FALSE(p->present());
    FakeHook again(sock);
    ASSERT_TRUE(again.ok());
    ASSERT_TRUE(again.send("buffers 0 3 0x34325241 0x0 640 480 2560 premult\n", 3));
    ASSERT_TRUE(compat_test::eventually([&] { return p->present(); }));
    EXPECT_EQ(gpu.count("import "), 6);
    EXPECT_EQ(again.next().compare(0, 6, "frame "), 0);
}

// The game makes its video again with the menu open, while its hook held every buffer: the next hook is
// told the gate and the menu, and its own buffers carry the next frame.
TEST_F(PlaneTest, TheMenuComesBackWithTheNextHook) {
    std::unique_ptr<PlaneLayer> p = started();
    {
        FakeHook hook(sock);
        connectWithBuffers(p.get(), &hook, "straight");
        p->setActivity(true, true);
        for (int i = 0; i < 3; i++) ASSERT_TRUE(p->present()) << i;
        EXPECT_FALSE(p->present());
    }
    ASSERT_TRUE(compat_test::eventually([&] { return !p->connected(); }));
    EXPECT_FALSE(p->present());
    FakeHook again(sock);
    ASSERT_TRUE(again.ok());
    EXPECT_EQ(again.next(), "pause on\n");
    EXPECT_EQ(again.next(), "show\n");
    ASSERT_TRUE(again.send("colour 1 2 3\n"));   // a line Nano does not know is passed over
    ASSERT_TRUE(again.send("buffers 0 3 0x34325241 0x0 640 480 2560 premult\n", 3));
    ASSERT_TRUE(compat_test::eventually([&] { return p->present(); }));
    const int idx = gpu.lastFinish().first;
    ASSERT_TRUE(idx >= 0 && idx < kSetSize);
    EXPECT_TRUE(gpu.lastFinish().second == Alpha::Premult);
    EXPECT_EQ(gpu.targets[idx].buffer, again.sent[static_cast<size_t>(idx)]);
    EXPECT_EQ(again.next(), frameLine(idx));
}

// VOP2 (the ARC and the RGxx3): the menu's own plane takes AFBC only, so a menu on the game's plane
// (path d) is drawn into the hook's linear set while the hook names it.
TEST_F(PlaneTest, TheLinearSetIsDrawnIntoWhileTheHookNamesIt) {
    const std::string alloc = "alloc 0 3 0x34325241 480 640 premult 0x800000000000001\n";
    const std::string linear = "buffers 3 3 0x34325241 0x0 480 640 2048 premult\n";
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    ASSERT_TRUE(hook.ok());
    ASSERT_TRUE(hook.send(alloc));
    ASSERT_TRUE(compat_test::eventually([&] { return p->bufferSize().w == 480; }));
    ASSERT_TRUE(p->attach(std::unique_ptr<Gpu>(new FakeGpu(&gpu)), 480, 640));
    EXPECT_EQ(hook.next().compare(0, 10, "buffers 0 "), 0);

    ASSERT_TRUE(hook.send("path d replace on the primary\n"));
    ASSERT_TRUE(hook.send(linear, 3));
    ASSERT_TRUE(hook.send("use 3\n"));
    ASSERT_TRUE(allRead(&hook));
    for (int i = 0; i < 3; i++) {
        ASSERT_TRUE(p->present()) << i;
        const int idx = gpu.lastFinish().first;
        ASSERT_TRUE(idx >= kLinearSet && idx < kBufs) << idx;
        EXPECT_TRUE(gpu.lastFinish().second == Alpha::Opaque);
        const Target& t = gpu.targets[idx];
        EXPECT_EQ(t.buffer, hook.sent[static_cast<size_t>(idx - kLinearSet)]) << idx;
        EXPECT_EQ(t.layout.format, kAr24);
        EXPECT_EQ(t.layout.modifier, 0u);
        EXPECT_EQ(t.layout.w, 480u);
        EXPECT_EQ(t.layout.h, 640u);
        EXPECT_EQ(t.layout.pitch, 2048u);
        EXPECT_EQ(t.layout.offset, 0u);
        EXPECT_EQ(hook.next(), frameLine(idx));
    }
    EXPECT_FALSE(p->present());   // the hook holds all three
    ASSERT_TRUE(hook.send("release 4\n"));
    ASSERT_TRUE(allRead(&hook));
    ASSERT_TRUE(p->present());
    EXPECT_EQ(hook.next(), "frame 4\n");

    // A mode set under the menu: set 0 from now and made again, then the linear set again. The buffers
    // the hook held of the one before are never released.
    ASSERT_TRUE(hook.send("use 0\n"));
    ASSERT_TRUE(hook.send(alloc));
    ASSERT_TRUE(allRead(&hook));
    ASSERT_TRUE(p->present());
    EXPECT_EQ(hook.next().compare(0, 10, "buffers 0 "), 0);
    int idx = gpu.lastFinish().first;
    ASSERT_TRUE(idx >= 0 && idx < kSetSize) << idx;
    EXPECT_EQ(hook.next(), frameLine(idx));
    ASSERT_TRUE(hook.send(linear, 3));
    ASSERT_TRUE(hook.send("use 3\n"));
    ASSERT_TRUE(allRead(&hook));
    ASSERT_TRUE(p->present());
    idx = gpu.lastFinish().first;
    ASSERT_TRUE(idx >= kLinearSet && idx < kBufs) << idx;
    EXPECT_EQ(gpu.targets[idx].buffer, hook.sent[static_cast<size_t>(idx - kLinearSet)]);
    EXPECT_EQ(hook.next(), frameLine(idx));
}

// Nano's AFBC buffers refused by the kernel, or never made: the hook sends linear ones of its own for the
// same set on the same connection (REFACTORING-41), and the menu goes on in those.
TEST_F(PlaneTest, TheHooksOwnBuffersReplaceNanos) {
    const std::string alloc = "alloc 0 3 0x34325241 480 640 premult 0x800000000000001\n";
    const std::string own = "buffers 0 3 0x34325241 0x0 480 640 1920 premult\n";
    std::unique_ptr<PlaneLayer> p = started();
    ASSERT_TRUE(p->attach(std::unique_ptr<Gpu>(new FakeGpu(&gpu)), 480, 640));
    for (const bool made : {true, false}) {
        gpu.failAlloc = !made;
        FakeHook hook(sock);
        ASSERT_TRUE(hook.ok());
        ASSERT_TRUE(hook.send(alloc));
        ASSERT_TRUE(allRead(&hook));
        EXPECT_EQ(p->present(), made);
        if (made) {
            EXPECT_EQ(hook.next().compare(0, 10, "buffers 0 "), 0);
            EXPECT_EQ(hook.next(), frameLine(gpu.lastFinish().first));
        }
        ASSERT_TRUE(hook.send(own, 3));
        ASSERT_TRUE(allRead(&hook));
        for (int i = 0; i < 3; i++) {   // all three are free, the one the refused set had out too
            ASSERT_TRUE(p->present()) << i;
            const int idx = gpu.lastFinish().first;
            ASSERT_TRUE(idx >= 0 && idx < kSetSize) << idx;
            EXPECT_EQ(gpu.targets[idx].buffer, hook.sent[static_cast<size_t>(idx)]) << idx;
            EXPECT_EQ(gpu.targets[idx].layout.modifier, 0u);
            EXPECT_EQ(hook.next(), frameLine(idx));
        }
    }
}

// A driver without fences has finished the frame when fence() returns, and after a GPU reset a wait
// fails: the frame goes out in both, or the menu never shows.
TEST_F(PlaneTest, AFrameGoesOutWithNoFenceAndAfterAFailedOne) {
    std::unique_ptr<PlaneLayer> p = started();
    FakeHook hook(sock);
    connectWithBuffers(p.get(), &hook);
    gpu.noFences = true;
    ASSERT_TRUE(p->present());
    EXPECT_EQ(hook.next(), frameLine(gpu.lastFinish().first));
    gpu.noFences = false;
    gpu.failFences = true;
    ASSERT_TRUE(p->present());
    EXPECT_EQ(hook.next(), frameLine(gpu.lastFinish().first));
}

TEST(HookPeer, NanoRootAndLaunchedProgramsOnly) {
    EXPECT_TRUE(thimsy_is_hook_peer(THIMSY_UID_NANO, THIMSY_UID_NANO));
    EXPECT_TRUE(thimsy_is_hook_peer(0, THIMSY_UID_NANO));
    EXPECT_TRUE(thimsy_is_hook_peer(THIMSY_UID_GAME, THIMSY_UID_NANO));
    EXPECT_TRUE(thimsy_is_hook_peer(THIMSY_UID_APP, THIMSY_UID_NANO));
    EXPECT_FALSE(thimsy_is_hook_peer(THIMSY_UID_SYNCTHING, THIMSY_UID_NANO));
    EXPECT_FALSE(thimsy_is_hook_peer(65534, THIMSY_UID_NANO));
}

// overlay.sock can draw over the game and pause it: another user's program is turned away; root's and
// a game's or an app's (1001 and 1002, one of which may be the user that runs this) are not.
TEST_F(PlaneTest, AnotherUsersConnectionIsRefused) {
    Options o = options();
    o.allowUid = getuid() + 1;
    std::unique_ptr<PlaneLayer> p(new PlaneLayer(std::move(o)));
    ASSERT_TRUE(p->start());
    FakeHook hook(sock);
    ASSERT_TRUE(hook.ok());
    if (getuid() == 0 || thimsy_is_launch_uid(getuid())) {
        EXPECT_TRUE(compat_test::eventually([&] { return p->connected(); }));
        return;
    }
    EXPECT_TRUE(hook.closed());
    EXPECT_FALSE(p->connected());
}
