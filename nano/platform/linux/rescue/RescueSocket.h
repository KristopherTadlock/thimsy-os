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

// The CPU Quick Menu's screen on Linux (RESCUE, W40-D13; docs/linux/overlay.md 8.1): not a layer of
// its own, since only the game's DRM fd can put a buffer on the game's CRTC, but two dumb buffers the
// plane hook allocates on that fd and shows with its solo commit. thimsy-rescue serves
// /run/thimsy/rescue.sock and the hook connects to it at attach, beside overlay.sock.
//
// The wire (SOCK_SEQPACKET, one ASCII message per packet, a trailing newline ignored; the hook's
// side is libthimsy-plane's core/menu_proto.h and shell/rescue_link.c, W40-D13b):
//   hook -> rescue  hello <w> <h> <rot>         at connect: the menu buffer's size in panel pixels
//                                                (the game's mode) and the clockwise turn from the
//                                                menu's picture to the panel (0, 90, 180, 270)
//                   buffers <w> <h> <stride>    the answer to alloc, with SCM_RIGHTS: the two dumb
//                                                buffers' dmabufs (XBGR8888, NanoCpuRaster's RGBX)
//                   presented <idx>             the commit that showed buffer idx returned
//   rescue -> hook  alloc                        make the two buffers (once per connection)
//                   frame <idx>                  buffer idx is painted: show it while shown
//                   show | hide                  the CPU menu over the game, or the game again
//
// SockBackend is the AsyncSurface's back end (NanoRescueAsyncSurface.h), so its calls, which may
// wait on the hook, run on the render thread and never on the loop that reads the pad. A new hook
// connection (a new game, or the game reopened its device) is a display change: the core lays the
// menu out again for its geometry. Peers are checked as for stage.sock: this uid or root.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>

#include "NanoRescueAsyncSurface.h"

namespace nanolinux {
namespace rescue {

namespace nrc = android::nanorescuecore;

constexpr const char* kRescueSock = "/run/thimsy/rescue.sock";
constexpr int kBufferCount = 2;
// How long lock() waits for the hook's buffers after an alloc. The hook can take longer (its thread
// waits behind a commit of the game's, or for contiguous memory): that frame is dropped, and follow()
// asks for another once the buffers are here.
constexpr int kAllocWaitMs = 250;

// ---- The wire, pure --------------------------------------------------------------------------------

struct Hello {
    int w = 0, h = 0, rot = 0;
};
struct Buffers {
    int w = 0, h = 0, stride = 0;   // stride in bytes
};
// Each parser takes one packet's text (a trailing newline ignored) and is false for anything else.
bool parseHello(const std::string& msg, Hello* out);
bool parseBuffers(const std::string& msg, Buffers* out);
bool parsePresented(const std::string& msg, int* idx);
std::string frameMessage(int idx);

// A hello's geometry for the AsyncSurface (rot 0 when it is not 0, 90, 180 or 270).
nrc::Geometry geometryOf(const Hello& h);

// ---- The back end ------------------------------------------------------------------------------------

class SockBackend : public nrc::SurfaceBackend {
public:
    // Listens on path (a stale socket file is replaced). ok() is false when it could not.
    explicit SockBackend(const std::string& path = kRescueSock);
    ~SockBackend() override;
    bool ok() const { return mListen >= 0; }

    bool lock(android::nanoraster::Canvas* out) override;
    void post() override;
    void show(bool on) override;
    uint64_t presentedFrames() override;
    nrc::DisplayCheck follow(bool shown) override;

    // Reads what the hook sent, waiting up to waitMs for the first packet (0: what is there now).
    void pump(int waitMs);
    bool connected() const { return mConn >= 0; }
    nrc::Geometry geometry() const { return mGeometry; }

private:
    void dropConnection();
    void dropBuffers();
    void accept();
    void handle(const std::string& msg, const int* fds, size_t nfds);
    bool send(const std::string& msg);

    std::string mPath;
    int mListen = -1;
    int mConn = -1;
    uint64_t mConnections = 0, mConnectionsSeen = 0;
    nrc::Geometry mGeometry, mGeometrySeen;
    bool mAllocSent = false;
    // A frame was dropped because the hook's buffers had not come within kAllocWaitMs: when they do,
    // follow() says so, and the core paints the menu again.
    bool mFrameMissed = false;
    bool mShown = false;
    int mFd[kBufferCount] = {-1, -1};
    void* mMap[kBufferCount] = {nullptr, nullptr};
    size_t mMapLen = 0;
    Buffers mBuf;
    int mNext = 0;
    int mLocked = -1;
    uint64_t mPresented = 0;
};

}  // namespace rescue
}  // namespace nanolinux
