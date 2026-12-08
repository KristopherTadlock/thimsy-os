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

// The overlay's heartbeat, shared with nano-rescue (PLAN.md section 4.2). The overlay (gammaos-nano
// --overlay) writes it with plain atomic stores, no syscall per frame; nano-rescue maps it read-only
// and decides from it whether the overlay's GPU work is stuck (NanoGpuStall.h). It lives on tmpfs,
// /dev/nano/overlay_hb (made by init, gammaos-nano.rc), so both processes see it whatever their mount
// namespace.
//
// The overlay brackets each frame's GL work (from the first GL call of render() to the return of
// eglSwapBuffers) and its other long GL sections with gpuBegin()/gpuEnd(): a GPU wedged by an app
// leaves gpuOpStartNs set and old. frameSeq advances once per presented frame; progressSeq once per
// render-loop iteration, including the ones that draw nothing (so a slow CPU-side XMB build still
// shows progress); state says what the overlay is doing. displayChangeNs marks a display change under
// way (markDisplayChange), when the overlay's frames may wait on the display without anything being
// stuck.
#pragma once

#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>

namespace android {
namespace nanorescue {

constexpr const char* kHeartbeatDir = "/dev/nano";
constexpr const char* kHeartbeatPath = "/dev/nano/overlay_hb";
constexpr uint32_t kVersion = 1;

enum class OverlayState : uint32_t {
    Hidden = 0,          // parked behind an app, or not up yet
    Raising = 1,         // a raise is being prepared (the XMB may be building: see Building)
    Shown = 2,           // drawing frames
    GpuUnavailable = 3,  // EGL or the SurfaceFlinger layer could not be set up: it cannot draw at all
};

// Flags.
constexpr uint32_t kFlagBuilding = 1u << 0;  // a CPU-heavy XMB build (first raise, wave scene): no frame expected yet
constexpr uint32_t kFlagRaising = 1u << 1;   // a raise is under way, up to its first presented frame
constexpr uint32_t kFlagLauncher = 1u << 2;  // up as Nano's home (the wallpaper): no app behind it
// Dual screen: the overlay's UI is on the panel beside the monitor (nanodisplay::uiOnPanel, over a game
// always). It follows the UI, raised or not; it counts only while the overlay is up (uiOnPanel below).
constexpr uint32_t kFlagUiOnPanel = 1u << 3;

struct OverlayHeartbeat {
    std::atomic<uint32_t> version;
    std::atomic<uint32_t> pid;           // the overlay process
    std::atomic<uint32_t> state;         // OverlayState
    std::atomic<uint32_t> flags;
    std::atomic<uint64_t> frameSeq;      // presented frames
    std::atomic<uint64_t> progressSeq;   // render-loop iterations
    std::atomic<uint64_t> gpuOpStartNs;  // CLOCK_MONOTONIC when the current GPU section began, 0 when none
    std::atomic<uint64_t> lastFrameNs;   // when the last frame was queued
    std::atomic<int32_t> nativeFrozenPid;  // a drastic-nano pid the overlay froze (0: none), for a thaw if it dies
    std::atomic<uint32_t> summonSeq;     // raises the overlay took
    std::atomic<uint64_t> displayChangeNs;  // CLOCK_MONOTONIC of the last display-change mark, 0 when none
};

static_assert(std::atomic<uint64_t>::is_always_lock_free, "the heartbeat needs lock-free 64-bit atomics");
static_assert(sizeof(OverlayHeartbeat) <= 64, "the heartbeat fits one cache line");

// A plain copy, read field by field (a torn read between fields is harmless: each verdict uses
// them independently and re-reads every tick).
struct Snapshot {
    uint32_t version = 0;
    uint32_t pid = 0;
    OverlayState state = OverlayState::Hidden;
    uint32_t flags = 0;
    uint64_t frameSeq = 0;
    uint64_t progressSeq = 0;
    uint64_t gpuOpStartNs = 0;
    uint64_t lastFrameNs = 0;
    int32_t nativeFrozenPid = 0;
    uint32_t summonSeq = 0;
    uint64_t displayChangeNs = 0;
};

inline Snapshot read(const OverlayHeartbeat& hb) {
    Snapshot s;
    s.version = hb.version.load(std::memory_order_acquire);
    s.pid = hb.pid.load(std::memory_order_relaxed);
    s.state = static_cast<OverlayState>(hb.state.load(std::memory_order_relaxed));
    // Acquire: gpuEnd counts the frame before it clears the flags, so a reader that sees them
    // cleared also sees the new frameSeq (never "no frame, no longer raising").
    s.flags = hb.flags.load(std::memory_order_acquire);
    s.frameSeq = hb.frameSeq.load(std::memory_order_relaxed);
    s.progressSeq = hb.progressSeq.load(std::memory_order_relaxed);
    s.gpuOpStartNs = hb.gpuOpStartNs.load(std::memory_order_relaxed);
    s.lastFrameNs = hb.lastFrameNs.load(std::memory_order_relaxed);
    s.nativeFrozenPid = hb.nativeFrozenPid.load(std::memory_order_relaxed);
    s.summonSeq = hb.summonSeq.load(std::memory_order_relaxed);
    s.displayChangeNs = hb.displayChangeNs.load(std::memory_order_acquire);
    return s;
}

// The overlay is up as Nano's home, with no app behind it (PLAN.md section 2.0): Nano's menus have
// focus, whatever fg_pkg says, and lowering it would show nothing. Only what the overlay last wrote:
// the reader also checks that the overlay still runs (the heartbeat outlives it).
inline bool shownAsHome(const Snapshot& s) {
    return s.state != OverlayState::Hidden && (s.flags & kFlagLauncher) != 0;
}

// The overlay is up with its UI on the panel beside the monitor (dual screen): the CPU Quick Menu goes
// on the same screen, over the overlay's own (nanodisplay::rescuePlace). Again only what it last wrote.
inline bool uiOnPanel(const Snapshot& s) {
    return s.state != OverlayState::Hidden && (s.flags & kFlagUiOnPanel) != 0;
}

// The writer's side (the overlay).
inline void writerInit(OverlayHeartbeat* hb, uint32_t pid) {
    hb->pid.store(pid, std::memory_order_relaxed);
    hb->state.store(static_cast<uint32_t>(OverlayState::Hidden), std::memory_order_relaxed);
    hb->flags.store(0, std::memory_order_relaxed);
    hb->gpuOpStartNs.store(0, std::memory_order_relaxed);
    hb->displayChangeNs.store(0, std::memory_order_relaxed);
    hb->version.store(kVersion, std::memory_order_release);
}
inline void setState(OverlayHeartbeat* hb, OverlayState s) {
    hb->state.store(static_cast<uint32_t>(s), std::memory_order_release);
}
inline void setFlag(OverlayHeartbeat* hb, uint32_t flag, bool on) {
    if (on) hb->flags.fetch_or(flag, std::memory_order_relaxed);
    else hb->flags.fetch_and(~flag, std::memory_order_relaxed);
}
// The overlay ends without a hide (the DRM hand-off to drastic-nano, a stop): nothing up, nothing in
// flight. Lock-free stores only, so a signal handler may call it. A kill or a crash writes nothing,
// which is why the reader checks the pid too.
inline void writerGone(OverlayHeartbeat* hb) {
    hb->flags.fetch_and(~(kFlagBuilding | kFlagRaising | kFlagLauncher | kFlagUiOnPanel), std::memory_order_relaxed);
    hb->gpuOpStartNs.store(0, std::memory_order_relaxed);
    hb->state.store(static_cast<uint32_t>(OverlayState::Hidden), std::memory_order_release);
}
inline void gpuBegin(OverlayHeartbeat* hb, uint64_t nowNs) {
    hb->gpuOpStartNs.store(nowNs ? nowNs : 1, std::memory_order_release);
}
// Ends the GPU section; frame says it ended with a presented frame (eglSwapBuffers returned).
inline void gpuEnd(OverlayHeartbeat* hb, uint64_t nowNs, bool frame) {
    hb->gpuOpStartNs.store(0, std::memory_order_release);
    if (frame) {
        hb->lastFrameNs.store(nowNs, std::memory_order_relaxed);
        hb->frameSeq.fetch_add(1, std::memory_order_release);
        // The raise's first frame is out. After the count (see read()).
        hb->flags.fetch_and(~(kFlagBuilding | kFlagRaising), std::memory_order_release);
    }
}
// A CPU-heavy XMB build (seconds, no frame meanwhile), wherever it runs, even on a frame inside
// render()'s GPU section: Building is set, and an open GPU section is paused for the build and
// reopened after, so the build's CPU time is never taken for a GL call stuck for 750 ms. The build's
// own GL work is then under the build cap, as the first raise's always was.
class BuildScope {
public:
    explicit BuildScope(OverlayHeartbeat* hb, uint64_t (*now)()) : mHb(hb), mNow(now) {
        if (!mHb) return;
        mWasBuilding = (mHb->flags.load(std::memory_order_relaxed) & kFlagBuilding) != 0;
        mSection = mHb->gpuOpStartNs.load(std::memory_order_relaxed) != 0;
        setFlag(mHb, kFlagBuilding, true);
        if (mSection) mHb->gpuOpStartNs.store(0, std::memory_order_release);
    }
    ~BuildScope() {
        if (!mHb) return;
        if (mSection) gpuBegin(mHb, mNow());
        if (!mWasBuilding) setFlag(mHb, kFlagBuilding, false);
    }
    BuildScope(const BuildScope&) = delete;
    BuildScope& operator=(const BuildScope&) = delete;

private:
    OverlayHeartbeat* mHb;
    uint64_t (*mNow)();
    bool mWasBuilding = false, mSection = false;
};

// A GPU section inside whatever section is already open (texture uploads on a frame): the outer one
// keeps watching and is left open; alone, it opens and closes its own.
class GpuSub {
public:
    GpuSub(OverlayHeartbeat* hb, uint64_t nowNs) : mHb(hb) {
        if (!mHb) return;
        mOwn = mHb->gpuOpStartNs.load(std::memory_order_relaxed) == 0;
        if (mOwn) gpuBegin(mHb, nowNs);
    }
    void end(uint64_t nowNs) {
        if (mHb && mOwn) gpuEnd(mHb, nowNs, false);
        mOwn = false;
    }
    GpuSub(const GpuSub&) = delete;
    GpuSub& operator=(const GpuSub&) = delete;

private:
    OverlayHeartbeat* mHb;
    bool mOwn = false;
};

// A display change under way (PLAN.md section 4.3): a monitor or dock connecting or leaving (the
// DisplayPort link trains, SurfaceFlinger adds or drops the monitor, layer stack 0 moves), or the
// overlay moving to another display or rebuilding its surface. The overlay's frames can wait on the
// display meanwhile (the panel's frames stopped for 1.5 s while a monitor's link trained, test 47):
// a pause, not a stall. The overlay marks it before each frame while it lasts; nano-rescue gives a
// GPU section that starts within nanostall::kDisplayChangeWindowMs of a mark kDisplayChangeCapMs.
inline void markDisplayChange(OverlayHeartbeat* hb, uint64_t nowNs) {
    hb->displayChangeNs.store(nowNs ? nowNs : 1, std::memory_order_release);
}

inline void progress(OverlayHeartbeat* hb) {
    hb->progressSeq.fetch_add(1, std::memory_order_relaxed);
}

// Maps the heartbeat at path. The writer creates it (0644 so nano-rescue can map it read-only) and
// sizes it; the reader opens an existing file. nullptr when it cannot be mapped.
inline OverlayHeartbeat* map(const char* path, bool writer) {
    const int fd = writer ? open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0644) : open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return nullptr;
    if (writer) {
        struct stat st;
        if (fstat(fd, &st) != 0 || (st.st_size < (off_t)sizeof(OverlayHeartbeat) &&
                                    ftruncate(fd, sizeof(OverlayHeartbeat)) != 0)) {
            close(fd);
            return nullptr;
        }
        fchmod(fd, 0644);
    } else {
        struct stat st;
        if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(OverlayHeartbeat)) {
            close(fd);
            return nullptr;
        }
    }
    void* p = mmap(nullptr, sizeof(OverlayHeartbeat), writer ? (PROT_READ | PROT_WRITE) : PROT_READ, MAP_SHARED,
                   fd, 0);
    close(fd);
    return p == MAP_FAILED ? nullptr : static_cast<OverlayHeartbeat*>(p);
}

inline void unmap(OverlayHeartbeat* hb) {
    if (hb) munmap(static_cast<void*>(hb), sizeof(OverlayHeartbeat));
}

}  // namespace nanorescue
}  // namespace android
