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

// `nano --overlay`'s side of the plane hook (OVERLAY-NANO; docs/linux/overlay.md 2A.3, 2A.4, 4.4, 7,
// section 8 guard 2): the Linux overlay layer's plane (platform/seams/OverlayLayer.h's Linux
// implementation, OverlayLayer.cpp, drives it).
//
// What it does:
//   - serves /run/thimsy/overlay.sock ($THIMSY_OVERLAY_SOCK), SOCK_SEQPACKET, for the hook inside the
//     game (linux/src/libthimsy-plane, PLANE-MENU), peers checked by uid (thimsy_is_hook_peer: the
//     game's or the app's own user, this process's, or root);
//   - takes the hook's menu buffers (`buffers`, its dumb buffers) or allocates them itself (`alloc`,
//     VOP2's Cluster0: AFBC on the render node) and imports them as render targets (the Gpu below);
//   - Nano draws every overlay frame into a canvas of its own (an RGBA texture at the layout size).
//     present() copies the canvas into a free menu buffer in the form the plane blends (premultiplied,
//     straight, or opaque over path (d)'s frozen frame), turned the right way up for scanout, fences
//     it, and the link thread sends `frame <idx>` only once the fence has signalled (2A.3: no in-fence
//     ever reaches the kernel), in order with `show` and `hide`;
//   - `release <idx>` gives a buffer back; frames not yet sent at a `hide` are dropped, so the hook
//     never shows a stale frame at the next raise;
//   - sends `heartbeat` every 500 ms to the hook and to the stage while the menu is shown or the gate
//     holds, and `heartbeat off` to the stage when neither does (CU-STAGE-CORE-5);
//   - mirrors the hook's `path`, `shader`, `grid` and `target` lines into the store (sys.thimsy.overlay.path,
//     sys.gammaos.shader.status, sys.thimsy.shader.reason, sys.gammaos.renderengine.active,
//     sys.gammaos.shader.crop.state, sys.gammaos.shader.custom.target_now) and passes `path` to the
//     stage; with no hook by launch.json's first_frame_timeout_s it publishes `none` (overlay.md 4.5);
//   - the Screenshot tile (parity-09): asks the hook for one picture of the game's panel (`shot`),
//     hands its fd to the writer (Screenshot.cpp) on a worker thread, drops a shot unanswered in 3 s;
//   Follow Screen over the game (W40-D12b): asks the hook for samples of the game's frame (`sample`),
//     maps them (`samples` + a memfd) and turns them into the LEDs' colour (OverlayRgbFollow.h).
//
// The protocol is reimplemented here from overlay.md 2A.3 and the hook's documented lines (I5: Nano's
// Apache code and the MIT hook share no source); overlay_plane_test checks it against copies of the
// lines the hook writes, so a change of menu_proto.c's lines changes them there too. Unknown verbs are
// ignored, as on the hook's side.
//
// Threads. The render thread (Nano's, the one that calls the seam) owns every GL object: it imports,
// allocates and drops buffers in pump(), which each seam call runs first, and draws in present(). The
// link thread owns the socket: it accepts, reads, waits for fences, sends, beats the heart and writes
// the mirrors. No per-frame cost while the menu is hidden: the link thread sleeps in poll() with no
// timeout (the first-frame timeout is the one timer, once per game), and nothing reads a key or a
// file per frame.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "thimsy/padd_protocol.h"   // kOverlayPathKey, the contract padd reads it by

namespace nanolinux {
namespace overlayfollow {
class GameFollow;   // OverlayRgbFollow.h
}
namespace overlayplane {

// ---- Names ---------------------------------------------------------------------------------------

constexpr const char* kOverlaySockEnv = "THIMSY_OVERLAY_SOCK";   // set by thimsy-stage (overlay.md 4.4)
constexpr const char* kDefaultOverlaySock = "/run/thimsy/overlay.sock";
constexpr const char* kLaunchJson = "/run/thimsy/launch.json";   // LAUNCH-NANO's: the timeout, and its kind
constexpr const char* kLaunchJsonEnv = "THIMSY_LAUNCH_JSON";     // tests

// The keys (overlay.md 4.2; global-shaders.md 6.1).
constexpr const char* kPathKey = thimsy::padd::kOverlayPathKey;   // "<a|b|c|d|none> <why>"
constexpr const char kProcessKey[] = "sys.thimsy.overlay.process";        // "1" in the overlay process
constexpr const char kLaunchKey[] = "sys.thimsy.overlay.launch";          // the stage whose path it is
constexpr const char kLayoutKey[] = "sys.thimsy.overlay.layout";          // "<w>x<h>": the size a relayout
                                                                         // restarts this launch's overlay at
constexpr const char kShaderStatusKey[] = "sys.gammaos.shader.status";
constexpr const char kShaderReasonKey[] = "sys.thimsy.shader.reason";
constexpr const char kRenderEngineKey[] = "sys.gammaos.renderengine.active";
constexpr const char kCropStateKey[] = "sys.gammaos.shader.crop.state";
constexpr const char kTargetNowKey[] = "sys.gammaos.shader.custom.target_now";

constexpr int kShotTimeoutMs = 3000;          // parity-09: no `shot` answer in this long, it is dropped
constexpr int kHeartbeatMs = 500;             // overlay.md section 8, guard 2
constexpr int kStuckMs = 1500;                // a frame's fence pending this long stops the heartbeat
constexpr int kFreeWaitMs = 34;               // present() waits this long (2 frames) for a free buffer
constexpr int kFenceSliceMs = 50;             // the link thread's longest single fence wait
constexpr size_t kKeyValueMax = 91;           // PROPERTY_VALUE_MAX - 1

// ---- overlay.sock's lines ------------------------------------------------------------------------

constexpr int kProtoVersion = 1;
constexpr int kSetSize = 3;                   // one set of menu buffers
constexpr int kBufs = 6;                      // set 0 (indices 0-2) and VOP2's linear set (3-5)
constexpr int kLinearSet = 3;
constexpr size_t kLineMax = 256;
constexpr int kMaxFds = 3;
constexpr int kModsMax = 8;

// The alpha form a menu buffer is blended in (2A.3), as the hook names it.
enum class Alpha { Premult, Straight, Opaque };

// How the menu reaches the screen (2A.4). Unknown: no `path` line yet.
enum class Path { Unknown, A, B, C, D, None };

// The lines Nano reads (hook -> overlay).
enum class Kind { Unknown, Hello, Buffers, Alloc, Use, Release, Shown, Hidden, Path, Frozen, Shader, Grid, Target, Samples, Shot };

struct Msg {
    Kind kind = Kind::Unknown;
    int first = 0;           // buffers, alloc, use
    int n = 0;               // buffers, alloc; samples (8-256 a side)
    int idx = -1;            // release
    uint32_t format = 0;     // buffers, alloc, frozen (a DRM fourcc)
    uint64_t modifier = 0;   // buffers, frozen
    uint32_t w = 0, h = 0;   // buffers, alloc, frozen
    uint32_t pitch = 0;      // buffers, frozen
    uint32_t offset = 0;     // frozen
    Alpha alpha = Alpha::Premult;   // buffers, alloc
    std::vector<uint64_t> mods;     // alloc
    int version = 0, pid = 0;       // hello
    int shotId = 0;                 // shot: the counter requestShot sent; text is the failure's why
    std::string text;        // path, shader, grid, target: the words after the verb
};

// One line (len bytes, not NUL-terminated; a trailing newline is dropped). false for a malformed line
// or a verb Nano does not read (out->kind is then Unknown); the rules are the hook's (menu_proto.c):
// indices within the two sets, counts at most a set, sizes and pitches not zero.
bool parseLine(const char* line, size_t len, Msg* out);

const char* alphaName(Alpha a);   // "premult", "straight", "opaque"
const char* pathName(Path p);     // "a" ... "none"; "" for Unknown
Path pathOf(const std::string& text);   // the first word of a `path` line's text

// The lines Nano writes (overlay -> hook), each with its trailing newline.
std::string buffersLine(int first, int n, uint32_t format, uint64_t modifier, uint32_t w, uint32_t h,
                        uint32_t pitch, Alpha alpha);
std::string frameLine(int idx);
std::string shotLine(int id);   // `shot <n>` (parity-09)

// The form Nano renders a frame in (2A.3, "As written in O2"): (a) and (b) the buffers' own form,
// (c) premultiplied (the hook's quad blends ONE, ONE_MINUS_SRC_ALPHA), (d) opaque over the frozen
// frame; before the hook names a path, the buffers' form. An opaque layer (setOpaque: the overlay as
// the launcher) is opaque on every path.
Alpha renderForm(Path path, Alpha buffersForm, bool opaqueLayer);

// ---- The mirrors -----------------------------------------------------------------------------------

struct KeyWrite {
    std::string key;
    std::string value;
};

// A store value: one line (control characters become spaces), at most kKeyValueMax bytes.
std::string keyValue(const std::string& text);

// The keys a hook line sets (CU-OVERLAY-NANO-7): `shader <status> <reason>` sets the status, the
// reason and sys.gammaos.renderengine.active=gl (Linux has one engine, GLES); `grid <state>` the
// pixel grid's state; `target <surface|composition>` the custom preset's resolved target; `path ...`
// sys.thimsy.overlay.path. Nothing for any other line.
std::vector<KeyWrite> mirrorsFor(const Msg& m);

// ---- Nano's side of the buffers --------------------------------------------------------------------

// The menu buffers as Nano sees them (the hook's release rule, 2A.3): Free (Nano may draw into it),
// Pending (a frame is drawn into it and its `frame` line waits for the fence), Sent (`frame` went out;
// the hook holds it until its `release`). Pure.
class Buffers {
 public:
    enum class State { Absent, Free, Pending, Sent };

    // A set's buffers exist (made, or replaced): indices first .. first+n-1 are Free, the rest of the
    // set Absent. Each index's epoch moves on, so a frame queued for the old buffer is never sent.
    void made(int first, int n);
    void dropped(int first);
    void dropAll();
    // The set Nano draws into (`use`): 0 or kLinearSet.
    void use(int first);
    int activeFirst() const { return active_; }

    // A Free buffer of the active set, the one free the longest, now Pending; -1 when there is none.
    int take();
    // A Pending frame's fence signalled: Sent when the line goes out, else Free (dropped at a hide or
    // a loss). Ignored when idx is not Pending or its epoch moved on.
    void signalled(int idx, uint32_t epoch, bool sent);
    // `release <idx>`: Sent becomes Free.
    void released(int idx);

    State state(int idx) const;
    uint32_t epoch(int idx) const;
    bool anyFreeInActiveSet() const;
    bool anyInActiveSet() const;

 private:
    State st_[kBufs] = {State::Absent, State::Absent, State::Absent, State::Absent, State::Absent, State::Absent};
    uint32_t epoch_[kBufs] = {0, 0, 0, 0, 0, 0};
    uint64_t freedAt_[kBufs] = {0, 0, 0, 0, 0, 0};
    uint64_t tick_ = 0;
    int active_ = 0;
};

// ---- Sizes and the timeout ---------------------------------------------------------------------------

struct Size {
    int w = 0;
    int h = 0;
};

// "<w>x<h>" (kLayoutKey's value); 0 x 0 for anything else.
Size parseSize(const std::string& text);
std::string sizeText(const Size& s);

// The size Nano lays out at before the hook's first `buffers` (CU-OVERLAY-NANO-3; Q-1-docked): the
// mode of the output the game will run on, read from sysfs without opening the card
// (<drmSysfs>/card*-<connector>/modes, one "WxH" or "WxHi" per line, the preferred first). `output`
// is the session's sys.thimsy.display.output: a connector name (docked), or "" / "panel" for the
// built-in panel (the first connected DSI, eDP, LVDS, DPI or SPI connector, else the first connected
// one). A named output that is not connected (just unplugged) is the panel too, as for the home.
// `monitorMode` is what the home holds that monitor at (sys.gammaos.display.monitor_mode,
// "WxH@HZ;why"): the player's Output Resolution, or Auto, which runs a 1440p monitor at 1440p.
// Without one, or with one the connector does not list, it is display::pickOutputMode's choice, as the
// home falls back too. `firstMode` is for a program that sets the connector's first mode whatever the
// home holds (launchTakesFirstMode). 640x480 when nothing is found. The hook's buffers, at the game's
// CRTC mode, are the truth: a different size relayouts the overlay (CU-OVERLAY-NANO-4).
Size predictSize(const std::string& drmSysfs, const std::string& output,
                 const std::string& monitorMode = std::string(), bool firstMode = false);

// Whether launch.json's program is RetroArch: its KMS driver takes the connector's first mode (1.22.2's
// gfx_ctx_drm_set_video_mode, with no fullscreen size set, and Nano sets none), so neither the player's
// Output Resolution nor Auto reaches it. False without the file.
bool launchTakesFirstMode(const std::string& launchJsonPath);

// launch.json's first_frame_timeout_s in ms, by the definitions' rule (NanoEmuDefs.h: 20 s without the
// file or field, 300 s at most). Only this process waits for it.
int firstFrameTimeoutMs(const std::string& launchJsonPath);

// Whether launch.json's program is a port (PortMaster's scripts). False without the file.
bool launchIsPort(const std::string& launchJsonPath);

// ---- The GPU -----------------------------------------------------------------------------------------

// A dma-buf's layout (one plane).
struct Layout {
    uint32_t format = 0;     // DRM fourcc
    uint64_t modifier = 0;   // DRM_FORMAT_MOD_LINEAR = 0
    uint32_t w = 0, h = 0;
    uint32_t pitch = 0;
    uint32_t offset = 0;
};

// What the plane needs of EGL and GLES (OverlayPlaneEgl.cpp; a fake in overlay_plane_test). Every
// call but waitFence and dropFence is made on the render thread with Nano's context current.
class Gpu {
 public:
    virtual ~Gpu() = default;
    // The canvas at w x h, bound as the framebuffer Nano draws into. false: no canvas.
    virtual bool begin(int w, int h) = 0;
    // The canvas bound again (after something bound another framebuffer).
    virtual void bindCanvas() = 0;
    // Menu buffer idx from a dma-buf (the fd stays the caller's).
    virtual bool importTarget(int idx, int fd, const Layout& l) = 0;
    virtual void dropTarget(int idx) = 0;
    // Nano's own buffers for an `alloc` (VOP2's Cluster0): n buffers of w x h in `format` with one of
    // `mods`, imported as targets first .. first+n-1; their dma-buf fds (the caller closes them) and
    // their common layout, at offset 0.
    virtual bool allocTargets(int first, int n, uint32_t format, uint32_t w, uint32_t h,
                              const std::vector<uint64_t>& mods, std::vector<int>* fds, Layout* out) = 0;
    // Path (d)'s frozen frame (the fd stays the caller's), or none.
    virtual bool importFrozen(int fd, const Layout& l) = 0;
    virtual void dropFrozen() = 0;
    // The canvas into target idx in `form`, the right way up for scanout (opaque: over the frozen
    // frame, black without one); the canvas is bound again afterwards and Nano's GL state is as it was.
    virtual bool finish(int idx, Alpha form) = 0;
    // A fence after everything issued so far, flushed; nullptr when fences are not available (the
    // work is then finished before it returns).
    virtual void* fence() = 0;
    // Any thread: 1 signalled, 0 not yet (after timeoutMs), -1 failed (taken as signalled).
    virtual int waitFence(void* f, int timeoutMs) = 0;
    // Any thread: the link thread drops the fences it has waited for.
    virtual void dropFence(void* f) = 0;
    // Everything dropped (the layer is going).
    virtual void end() = 0;
};

// The EGL and GLES implementation (OverlayPlaneEgl.cpp): eglDisplay and eglContext are Nano's.
std::unique_ptr<Gpu> createEglGpu(void* eglDisplay, void* eglContext);
using GpuFactory = std::function<std::unique_ptr<Gpu>(void* eglDisplay, void* eglContext)>;

// ---- The plane layer ---------------------------------------------------------------------------------

struct Options {
    std::string sockPath;       // overlay.sock; "" = $THIMSY_OVERLAY_SOCK, else kDefaultOverlaySock
    std::string stagePath;      // stage.sock; "" = gamepause::stagePath()
    int firstFrameTimeoutMs = 0;   // 0 = launch.json's ($THIMSY_LAUNCH_JSON, else kLaunchJson)
    // Defaults: gamepause::sendStageVerb; a store write when the value changes; CLOCK_MONOTONIC.
    std::function<bool(const std::string& verb, bool logFailure)> stageSend;
    std::function<void(const std::string& key, const std::string& value)> setKey;
    std::function<int64_t()> nowMs;
    // The buffers' size is not the layout's and the menu is hidden and ungated: start again at the
    // hook's size (CU-OVERLAY-NANO-4). Called on the link thread, never from a summon's pump, after
    // kLayoutKey holds the hook's size. Default: kill(getpid(), SIGTERM), so the shared handler ends
    // the process and thimsy-stage starts it again.
    std::function<void()> relayout;
    uid_t allowUid = 0;         // Nano's own user, let in with root, a game and an app; 0 = getuid()
    // Follow Screen over the game (W40-D12b), or none: the link thread asks the hook for samples and
    // hands it the `samples` maps (main_linux: the Linux seam's; tests: fakes).
    std::shared_ptr<overlayfollow::GameFollow> follow;
    // The Screenshot tile's picture (parity-09): takes ownership of fd (a sealed memfd of RGBA8888
    // rows). Called on the link thread; it must not block (the default writes on a worker thread).
    // Empty: the default writer (Screenshot.cpp) in the overlay process, nothing in tests that do
    // not set it -- the fd is then closed and the shot logged.
    std::function<void(int fd, uint32_t w, uint32_t h, uint32_t stride)> shotSink;
};

class PlaneLayer {
 public:
    explicit PlaneLayer(Options options);
    ~PlaneLayer();
    PlaneLayer(const PlaneLayer&) = delete;
    PlaneLayer& operator=(const PlaneLayer&) = delete;

    // Binds overlay.sock (a stale socket file is replaced) and starts the link thread. Any thread,
    // once, before the hook can connect (main_linux, before Nano's thread).
    bool start();
    // Stops the link thread and closes the sockets (the socket file is removed).
    void stop();
    // A switch has started another game under this overlay (overlay.md 4.4): its hook is waited for as the
    // first game's was, from now and for its own timeout. Any thread.
    void nextGame(int timeoutMs);

    // ---- Render thread ----
    // The layer is made: the Gpu and the layout size (the canvas). false when the canvas cannot be made.
    bool attach(std::unique_ptr<Gpu> gpu, int w, int h);
    // The layer goes: `pause off` when the gate holds, every GL object dropped, the hook hung up on (it
    // connects again and sends its buffers to the next layer).
    void detach();
    // The link's work that needs the GL context: imports, allocations, drops, the frozen frame.
    void pump();
    // The canvas bound again as Nano's framebuffer (a frame's start: shared code that binds
    // framebuffer 0 as "the screen" would otherwise draw on the pbuffer until the next present).
    void bindCanvas();
    // The frame Nano drew into the canvas goes out (OverlayLayer.h present()). false when it did not:
    // no layer, no hook, or no free buffer within kFreeWaitMs.
    bool present();
    // `show`, `hide`, `pause on`, `pause off`, in order with the frames; false with no hook connected.
    // `hide` drops every frame not yet sent.
    bool sendVerb(const std::string& verb);
    // The Screenshot tile (parity-09): ask the hook for one picture of the game's panel. Any
    // thread, never blocks. false (logged) with no hook, or while a shot is already pending: one
    // at a time, as a second `screencap` would race on Android. The answer goes to Options::shotSink.
    bool requestShot();
    bool shotPending() const;
    // The layer's state after each change of the Book (OverlayLayer.cpp): the heartbeat runs while
    // either holds, and a new hook connection is told them again.
    void setActivity(bool shown, bool gated);
    void setOpaque(bool opaque);
    // Whether what an opaque layer shows is to stay on the screen when the game ends (the hook's `keep`,
    // CU-ARCD-19): yes from each show of one, no once a switch closes the game for the next.
    void keepPicture(bool keep);

    // ---- State (any thread) ----
    bool connected() const;
    Path path() const;
    Size bufferSize() const;      // the hook's buffers' size, 0 x 0 before any
    bool relayoutWanted() const;  // the buffers' size is not the layout's: start again once hidden
    // The hook's size an earlier overlay of this launch was laid out again for (kLayoutKey, read at
    // start() when kLaunchKey names this process's stage; CU-OVERLAY-NANO-4), 0 x 0 when none.
    Size carriedSize() const;
    bool started() const;
    std::string sockPath() const { return sockPath_; }

 private:
    struct Job;
    struct Out;
    void linkLoop();
    void acceptLocked(std::vector<KeyWrite>* writes, std::vector<std::string>* stage);
    void queueLineLocked(const std::string& line);
    void readLocked(int64_t now, std::vector<KeyWrite>* writes, std::vector<std::string>* stage);
    void onMessageLocked(const Msg& m, std::vector<int>& fds, int64_t now, std::vector<KeyWrite>* writes,
                         std::vector<std::string>* stage);
    void loseLocked(const char* why);
    void queueJobLocked(std::unique_ptr<Job> j);
    void activityLocked(bool shown, bool gated);
    bool sendLocked(const std::string& line, const std::vector<int>& fds);
    void wake();
    int64_t now() const;

    Options opts_;
    std::string sockPath_;
    std::string stagePath_;

    mutable std::mutex mu_;
    std::condition_variable freeCv_;
    std::thread thread_;
    bool running_ = false;      // guarded by mu_
    int listenFd_ = -1;
    int connFd_ = -1;           // guarded by mu_
    int wakeFd_ = -1;

    // Guarded by mu_.
    bool connected_ = false;      // a hook's connection is accepted on connFd_ (its `hello` is only logged)
    bool everConnected_ = false;
    bool missReported_ = false;
    int64_t startedMs_ = 0;       // since when this game's hook is waited for
    uint64_t gen_ = 0;            // moves on at each hide and loss: older frames are not sent
    uint64_t link_ = 0;           // moves on at each loss: a lost hook's jobs are not done
    Buffers bufs_;
    Alpha bufAlpha_ = Alpha::Premult;
    Size bufSize_;
    Size layout_;
    Path path_ = Path::Unknown;
    bool shown_ = false, gated_ = false, opaque_ = false;
    bool keeps_ = false;   // `keep on` holds: only while shown_ and opaque_
    bool beating_ = false;        // the stage has had a `heartbeat` since the last `heartbeat off`
    int64_t nextBeatMs_ = 0;
    int64_t showSentMs_ = 0, hideSentMs_ = 0;
    int64_t showWaitedMs_ = 0;    // how long the last `show` waited in the outbox
    std::deque<std::unique_ptr<Job>> jobs_;   // for pump()
    std::deque<std::unique_ptr<Out>> outbox_; // for the link thread, in order
    bool relayout_ = false;       // the link thread restarts the overlay once neither shown nor gated
    Size carried_;                // carriedSize()
    bool stageFailLogged_ = false;
    int shotNextId_ = 1;          // parity-09
    int shotPendingId_ = 0;       // 0: none
    int64_t shotDeadlineMs_ = 0;

    // Render thread only.
    std::unique_ptr<Gpu> gpu_;
};

// ---- The process ---------------------------------------------------------------------------------------

// main_linux --overlay: the overlay layer of this process is the plane (OverlayLayer.cpp): starts it,
// and remembers the Gpu factory OverlayLayer's create() uses. false when overlay.sock cannot be served.
bool enableOverlayProcess(Options options, GpuFactory factory);
// Whether this process is the overlay with its plane started (OverlayLayer.h available()).
bool overlayProcess();
// The plane of this process, or null (OverlayLayer.cpp).
PlaneLayer* processPlane();
GpuFactory processGpuFactory();
// The game a switch has just started, from its launch.json ($THIMSY_LAUNCH_JSON, else kLaunchJson); the
// process's plane, if any, waits for that game's hook from now. Reads the file: the launch worker's.
struct NextGame {
    int firstFrameTimeoutMs = 0;
    bool port = false;
};
NextGame nextGame();
// The process plane's requestShot(), for the Control Center seam (ControlCenter.cpp): false with
// no plane (no hook, single panel) or a shot already pending.
bool requestShot();
// Stops the process's plane (the socket file goes) and forgets it: the overlay is ending, or a test.
void stopOverlayProcess();

}  // namespace overlayplane

}  // namespace nanolinux
