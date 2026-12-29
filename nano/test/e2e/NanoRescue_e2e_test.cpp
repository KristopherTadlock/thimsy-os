// The GPU-lock case end to end (PLAN.md section 7.1): a game wedges the GPU, the overlay's render
// thread blocks inside a GL call, the Quick Menu is summoned, and the real nano-rescue logic
// (NanoRescueCore, NanoGpuStall, NanoRescueMenu, NanoConfirm, NanoCpuRaster) must notice, draw the
// CPU Quick Menu, ask before closing, close the game, and see the overlay come back.
//
// The overlay is a real thread writing a real heartbeat file (NanoRescueShm.h) and then blocking on a
// condition variable it is never given: the "GPU lock". Killing the game is what releases it, as a
// driver releases a GPU when the process holding it dies. The clock, the controller, the surface and
// system_server are fakes.

#include <gtest/gtest.h>

#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "NanoCpuRaster.h"
#include "NanoRescueAsyncSurface.h"
#include "NanoRescueCore.h"
#include "NanoRescueProcs.h"
#include "NanoRescueShm.h"

using namespace android;
using nanoconfirm::Key;
using nanorescuecore::CallResult;
using nanostall::Verdict;

namespace {

const char* const kRetroArch = "com.retroarch.aarch64";
const char* const kBrave = "com.brave.browser";

class FakeClock : public nanorescuecore::Clock {
public:
    int64_t nowMs() override { return ms.load(); }
    uint64_t nowNs() const { return (uint64_t)ms.load() * 1000000ull; }
    void advance(int64_t d) { ms += d; }
    std::atomic<int64_t> ms{100000};
};

class FakeSurface : public nanorescuecore::Surface {
public:
    FakeSurface(int w, int h, int rot) : w(w), h(h), rot(rot), px((size_t)w * h, 0) {}
    bool lock(nanoraster::Canvas* out, const std::vector<nanoraster::Rect>&) override {
        locks++;
        if (!lockOk) return false;
        *out = nanoraster::Canvas{px.data(), w, h, w, rot};
        return true;
    }
    void post() override {
        posts++;
        if (presenting) presented++;
    }
    void show(bool on) override {
        shown = on;
        if (on) postsAtShow = posts;
    }
    uint64_t presentedFrames() override { return presented; }
    void logicalSize(int* lw, int* lh) override {
        const nanoraster::Canvas c{px.data(), w, h, w, rot};
        *lw = c.lw();
        *lh = c.lh();
    }
    uint64_t displayChanges() override { return changes; }
    nanoraster::Canvas canvas() { return nanoraster::Canvas{px.data(), w, h, w, rot}; }

    int w, h, rot;
    std::vector<nanoraster::Pixel> px;
    uint64_t changes = 0;   // the displays seen changing
    int locks = 0, posts = 0;
    int postsAtShow = -1;   // the frames posted when the layer was last shown
    uint64_t presented = 0;
    bool presenting = true;   // false: SurfaceFlinger is stuck too (no present fence)
    bool lockOk = true;       // false: no buffer to paint into at all
    bool shown = false;
};

// SurfaceFlinger behind AsyncSurface (the device's SfBackend), which can get stuck inside a buffer
// call (dequeue, post) until released, as a stuck display does. As the device's layer, it keeps the last
// frame posted while hidden and comes up with it. It writes down what the render thread does, in order.
enum class Stuck { Never, InLock, InPost };

class StuckBackend : public nanorescuecore::SurfaceBackend {
public:
    StuckBackend(int w, int h, int rot, Stuck where) : w(w), h(h), rot(rot), where(where), px((size_t)w * h, 0) {}
    bool lock(nanoraster::Canvas* out) override {
        maybeStick(Stuck::InLock);
        if (!gives) return false;
        *out = nanoraster::Canvas{px.data(), w, h, w, rot};
        return true;
    }
    void post() override {
        maybeStick(Stuck::InPost);
        did("frame");
        presented++;
        posts++;
    }
    void show(bool on) override {
        if (on) atShow = px;
        did(on ? "show" : "hide");
        shown = on;
    }
    uint64_t presentedFrames() override { return presented.load(); }
    nanorescuecore::DisplayCheck follow(bool) override {
        did("look");
        return nanorescuecore::DisplayCheck();
    }
    std::vector<std::string> done() {
        std::lock_guard<std::mutex> lk(m);
        return steps;
    }

    // Waits (real time) until the render thread is stuck in the call.
    bool waitStuck(int ms) {
        std::unique_lock<std::mutex> lk(m);
        return cv.wait_for(lk, std::chrono::milliseconds(ms), [this] { return stuck; });
    }
    void release() {
        {
            std::lock_guard<std::mutex> lk(m);
            released = true;
        }
        cv.notify_all();
    }
    nanoraster::Canvas canvas() { return nanoraster::Canvas{px.data(), w, h, w, rot}; }

    const int w, h, rot;
    const Stuck where;
    std::vector<nanoraster::Pixel> px;
    std::vector<nanoraster::Pixel> atShow;   // the layer's picture as it last came up (read it once shown)
    std::atomic<uint64_t> presented{0}, posts{0};
    std::atomic<bool> shown{false};
    std::atomic<bool> gives{true};   // false: no buffer to be had (lock fails at once)

private:
    void did(const char* step) {
        std::lock_guard<std::mutex> lk(m);
        steps.push_back(step);
    }
    void maybeStick(Stuck at) {
        if (where != at) return;
        std::unique_lock<std::mutex> lk(m);
        stuck = true;
        cv.notify_all();
        cv.wait(lk, [this] { return released; });   // the display never gives the buffer back
    }
    std::mutex m;
    std::condition_variable cv;
    bool stuck = false, released = false;
    std::vector<std::string> steps;   // under m
};

// SurfaceFlinger with the screens switching under the menu (a monitor taking the main screen): the
// render thread's next look at the displays moves the layer to the new size, as SfBackend does.
class MovingBackend : public nanorescuecore::SurfaceBackend {
public:
    MovingBackend(int w, int h) : w(w), h(h), px((size_t)w * h, 0) {}
    bool lock(nanoraster::Canvas* out) override {
        std::lock_guard<std::mutex> lk(m);
        *out = nanoraster::Canvas{px.data(), w, h, w, 0};
        return true;
    }
    void post() override {
        presented++;
        posts++;
    }
    void show(bool on) override { shown = on; }
    uint64_t presentedFrames() override { return presented.load(); }
    nanorescuecore::DisplayCheck follow(bool shownNow) override {
        nanorescuecore::DisplayCheck c;
        std::lock_guard<std::mutex> lk(m);
        if (pendingW > 0) {
            w = pendingW;
            h = pendingH;
            pendingW = 0;
            px.assign((size_t)w * h, 0);
            c.changed = pendingChanged;
            c.moved = true;
            c.g = nanorescuecore::Geometry{w, h, 0};
            movedWhileShown = shownNow;
            moves++;
        }
        return c;
    }
    // The next look finds the main screen at this size. displaysChanged false: only the layer moves
    // (it follows the overlay's UI to the panel in dual screen), no display came or went.
    void moveTo(int nw, int nh, bool displaysChanged = true) {
        std::lock_guard<std::mutex> lk(m);
        pendingW = nw;
        pendingH = nh;
        pendingChanged = displaysChanged;
    }
    nanoraster::Canvas canvas() {
        std::lock_guard<std::mutex> lk(m);
        return nanoraster::Canvas{px.data(), w, h, w, 0};
    }

    std::atomic<uint64_t> presented{0}, posts{0};
    std::atomic<bool> shown{false}, movedWhileShown{false};
    std::atomic<int> moves{0};

private:
    std::mutex m;
    int w, h;
    int pendingW = 0, pendingH = 0;
    bool pendingChanged = true;
    std::vector<nanoraster::Pixel> px;
};

// Waits (real time, at most ms) for pred.
template <typename P>
bool eventually(P pred, int ms = 2000) {
    for (int i = 0; i < ms / 5; i++) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return pred();
}

// The overlay process: a heartbeat writer and a render thread that gets stuck in the GPU.
class FakeOverlay {
public:
    FakeOverlay(FakeClock& clock, const std::string& path) : clock(clock), path(path) {
        hb = nanorescue::map(path.c_str(), true);
        nanorescue::writerInit(hb, (uint32_t)getpid());
    }
    ~FakeOverlay() {
        release();
        if (thread.joinable()) thread.join();
        nanorescue::unmap(hb);
        unlink(path.c_str());
    }
    // The overlay up as Nano's home (the wallpaper), drawing.
    void showAsHome() {
        nanorescue::setState(hb, nanorescue::OverlayState::Shown);
        nanorescue::setFlag(hb, nanorescue::kFlagLauncher, true);
    }
    // Draws n frames the healthy way.
    void drawFrames(int n) {
        for (int i = 0; i < n; i++) {
            nanorescue::gpuBegin(hb, clock.nowNs());
            nanorescue::gpuEnd(hb, clock.nowNs(), true);
        }
    }
    // The raise starts and the render thread enters a GL call that never returns until released.
    void raiseAndWedge() {
        nanorescue::setState(hb, nanorescue::OverlayState::Raising);
        thread = std::thread([this] {
            nanorescue::gpuBegin(hb, clock.nowNs());
            {
                std::lock_guard<std::mutex> lk(m);
                inGpu = true;
            }
            cv.notify_all();
            std::unique_lock<std::mutex> lk(m);
            cv.wait(lk, [this] { return released; });   // the GPU lock
            lk.unlock();
            // The GPU is free again: the frame completes and the overlay goes on drawing.
            nanorescue::gpuEnd(hb, clock.nowNs(), true);
            nanorescue::setState(hb, nanorescue::OverlayState::Shown);
            drawFrames(3);
        });
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [this] { return inGpu; });
    }
    void release() {
        {
            std::lock_guard<std::mutex> lk(m);
            released = true;
        }
        cv.notify_all();
    }
    void joinRecovered() {
        if (thread.joinable()) thread.join();
    }

    FakeClock& clock;
    std::string path;
    nanorescue::OverlayHeartbeat* hb = nullptr;
    std::thread thread;
    std::mutex m;
    std::condition_variable cv;
    bool inGpu = false, released = false;
};

class FakeEnv : public nanorescuecore::Env {
public:
    explicit FakeEnv(const std::string& hbPath) { reader = nanorescue::map(hbPath.c_str(), false); }
    ~FakeEnv() override { nanorescue::unmap(reader); }
    nanorescuecore::Inputs read() override { return in; }
    nanorescue::Snapshot heartbeat() override { return nanorescue::read(*reader); }
    // A native game is asked about by its own pid.
    bool targetAlive(const nanofocus::Focus& f, int nativePid) override {
        return alive && (f.kind != nanofocus::FocusKind::NativeGame || nativePid == in.nativePid);
    }
    // As the device: the heartbeat's pid is alive.
    bool overlayRunning(const nanorescue::Snapshot& hb) override { return hb.pid > 1 && kill((pid_t)hb.pid, 0) == 0; }

    nanorescuecore::Inputs in;
    bool alive = true;
    nanorescue::OverlayHeartbeat* reader = nullptr;
};

// Each verb is counted by itself and written, with whom it was for, in steps: the order they came in.
class FakeActions : public nanorescuecore::Actions {
public:
    CallResult suspend(const nanofocus::Focus& f, int nativePid) override {
        suspended.push_back(f.pkg);
        step("suspend", f, nativePid);
        return suspendResult;
    }
    CallResult resume(const nanofocus::Focus& f, int nativePid) override {
        resumed.push_back(f.pkg);
        step("resume", f, nativePid);
        return resumeResult;
    }
    CallResult terminate(const nanofocus::Focus& f, int nativePid) override {
        terminated.push_back(f.pkg);
        step("terminate", f, nativePid);
        if (terminateResult == CallResult::Ok && onKill) onKill();
        return terminateResult;
    }
    bool killDirect(const nanofocus::Focus& f, int nativePid) override {
        killedDirect.push_back(f.pkg);
        step("kill", f, nativePid);
        if (!directKillFinds) return false;
        if (onKill) onKill();
        return true;
    }
    void thawDirect(const nanofocus::Focus& f, int nativePid) override {
        thawedDirect.push_back(f.pkg);
        step("thaw", f, nativePid);
    }
    void power(bool reboot) override { powers.push_back(reboot); }
    void restartOverlay() override {
        overlayRestarts++;
        steps.push_back("restart overlay");
    }
    void setDropInput(bool on) override {
        dropInput = on;
        steps.push_back(on ? "take pads" : "give pads back");
    }
    void setRescueActive(bool on) override {
        rescueActive = on;
        steps.push_back(on ? "menu up" : "menu down");
    }
    void clearSummon(bool overlayToo) override {
        summonCleared++;
        if (overlayToo) overlayLowered++;
        steps.push_back(overlayToo ? "clear summon, lower overlay" : "clear summon");
    }
    void raiseHome() override {
        homeRaised++;
        steps.push_back("raise home");
    }
    void log(const std::string& line) override { logs.push_back(line); }

    std::vector<std::string> suspended, resumed, terminated, killedDirect, thawedDirect, logs, steps;
    std::vector<bool> powers;
    int overlayRestarts = 0, summonCleared = 0, overlayLowered = 0, homeRaised = 0;
    bool dropInput = false, rescueActive = false;
    CallResult terminateResult = CallResult::Ok;
    CallResult resumeResult = CallResult::Ok;
    CallResult suspendResult = CallResult::Ok;
    bool directKillFinds = true;   // killDirect finds a process to kill
    std::function<void()> onKill;

private:
    void step(const char* verb, const nanofocus::Focus& f, int nativePid) {
        const bool native = f.kind == nanofocus::FocusKind::NativeGame;
        steps.push_back(std::string(verb) + " " + (native ? "pid " + std::to_string(nativePid) : f.pkg));
    }
};
using Steps = std::vector<std::string>;

// A pid that no process has (a child that exited and was reaped).
uint32_t deadPid() {
    const pid_t pid = fork();
    if (pid == 0) _exit(0);
    int status = 0;
    waitpid(pid, &status, 0);
    return (uint32_t)pid;
}

std::string tempHb() {
    char tmpl[] = "/tmp/nano-rescue-e2e-XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd >= 0) close(fd);
    unlink(tmpl);
    return tmpl;
}

// The focus a RetroArch ROM launch gives, RetroArch in front.
nanofocus::FocusInputs romInRetroArch() {
    nanofocus::FocusInputs f;
    f.fgPkg = kRetroArch;
    f.launchedPkg = kRetroArch;
    f.romHostPkg = kRetroArch;
    f.romLaunch = true;
    return f;
}

// Whether label is drawn in rect the way the menu draws text (left inset by margin/2, centred
// vertically, white unless color says otherwise), on background bg: every fully covered pixel of the
// glyphs has that color and every empty one is bg.
bool showsText(nanoraster::Canvas c, const nanoraster::Rect& r, int inset, const std::string& label, int textH,
               nanoraster::Pixel bg, nanoraster::Pixel color = nanoraster::Theme().text) {
    nanoraster::BitmapText bt;
    const nanoraster::AlphaImage img = bt.render(label, textH);
    const int x0 = r.x + inset, y0 = r.y + (r.h - img.h) / 2;
    int checked = 0;
    for (int y = 0; y < img.h; y++)
        for (int x = 0; x < img.w && x0 + x < r.right() - inset; x++) {
            const uint8_t a = img.at(x, y);
            const nanoraster::Pixel p = *c.at(x0 + x, y0 + y);
            if (a == 255 && p != color) return false;
            if (a == 0 && p != bg) return false;
            checked++;
        }
    return checked > 0;
}

struct Rig {
    explicit Rig(int w = 720, int h = 720, int rot = 0)
        : path(tempHb()), overlay(clock, path), env(path), surface(w, h, rot),
          core(clock, surface, env, actions, text, nullptr) {
        actions.onKill = [this] { overlay.release(); };
        overlay.drawFrames(5);
        env.in.focus = romInRetroArch();
        env.in.romPath = "/sdcard/ROMs/snes/Super Mario World (USA).sfc";
        env.in.appLabel = "RetroArch";
    }
    // The summon: PhoneWindowManager sets qs_summon and show_overlay.
    void summon(int code = 1) {
        env.in.qsSummon = code;
        env.in.showOverlay = true;
        core.tick();
    }
    // Advances the clock in 50 ms ticks for ms.
    void run(int64_t ms) {
        for (int64_t t = 0; t < ms; t += 50) {
            clock.advance(50);
            core.tick();
        }
    }
    bool rowShows(int row, const std::string& label, bool selected) {
        const nanoraster::Layout& l = core.layout();
        const nanoraster::Theme th;
        return showsText(surface.canvas(), l.rows[row], l.margin / 2, label, l.textH, selected ? th.selected : th.panel);
    }

    FakeClock clock;
    std::string path;
    FakeOverlay overlay;
    FakeEnv env;
    FakeSurface surface;
    FakeActions actions;
    nanoraster::BitmapText text;
    nanorescuecore::Core core;
};

// The device's arrangement: the core paints into AsyncSurface, whose render thread alone calls
// SurfaceFlinger (here a StuckBackend).
struct AsyncRig {
    explicit AsyncRig(Stuck where, int w = 720, int h = 720)
        : path(tempHb()), overlay(clock, path), env(path), backend(w, h, 0, where),
          surface(backend, nanorescuecore::Geometry{w, h, 0}), core(clock, surface, env, actions, text, nullptr) {
        actions.onKill = [this] { overlay.release(); };
        overlay.drawFrames(5);
        env.in.focus = romInRetroArch();
        env.in.romPath = "/sdcard/ROMs/snes/Super Mario World (USA).sfc";
        env.in.appLabel = "RetroArch";
    }
    // The render thread must leave the backend before AsyncSurface can end.
    ~AsyncRig() { backend.release(); }
    void summon(int code = 1) {
        env.in.qsSummon = code;
        env.in.showOverlay = true;
        core.tick();
    }
    void run(int64_t ms) {
        for (int64_t t = 0; t < ms; t += 50) {
            clock.advance(50);
            core.tick();
        }
    }

    FakeClock clock;
    std::string path;
    FakeOverlay overlay;
    FakeEnv env;
    StuckBackend backend;
    nanorescuecore::AsyncSurface surface;
    FakeActions actions;
    nanoraster::BitmapText text;
    nanorescuecore::Core core;
};

}  // namespace

TEST(RescueE2E, AGpuLockedGameIsClosedFromTheCpuQuickMenu) {
    Rig rig;
    rig.overlay.raiseAndWedge();   // the game holds the GPU: the overlay's first frame never completes
    rig.summon();
    EXPECT_FALSE(rig.core.shown());
    // Not before 750-800 ms: a healthy overlay gets its chance.
    rig.run(700);
    EXPECT_FALSE(rig.core.shown());
    rig.run(150);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.core.reason() == Verdict::Stall);
    EXPECT_TRUE(rig.surface.shown);
    EXPECT_TRUE(rig.actions.rescueActive);
    EXPECT_TRUE(rig.actions.dropInput);
    // The game is frozen while the menu is up.
    ASSERT_EQ(rig.actions.suspended.size(), 1u);
    EXPECT_EQ(rig.actions.suspended[0], kRetroArch);
    // The surface shows "Close Game" on the top row, selected.
    EXPECT_TRUE(rig.rowShows(0, "Close Game", true));
    EXPECT_TRUE(rig.rowShows(1, "Resume", false));
    EXPECT_TRUE(rig.rowShows(3, "Power Off", false));

    // A opens the dialog on No; nothing is closed.
    rig.core.key(Key::A);
    EXPECT_TRUE(rig.core.menu().confirmOpen());
    EXPECT_TRUE(rig.actions.terminated.empty());
    const nanoraster::DialogLayout& d = rig.core.dialogLayout();
    const nanoraster::Theme th;
    const int inset = rig.core.layout().s * 4;
    EXPECT_TRUE(showsText(rig.surface.canvas(), d.title, inset, "Close Game?", rig.core.layout().textH, th.dialog));
    EXPECT_TRUE(showsText(rig.surface.canvas(), d.no, std::max(0, (d.no.w - 2 * 8 * rig.core.layout().s) / 2), "No",
                          rig.core.layout().textH, th.selected));
    // The reflex second A is No: still nothing closed, back on the menu.
    rig.core.key(Key::A);
    EXPECT_FALSE(rig.core.menu().confirmOpen());
    EXPECT_TRUE(rig.actions.terminated.empty());
    EXPECT_TRUE(rig.rowShows(0, "Close Game", true));

    // A, Right, A: closed.
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    EXPECT_EQ(rig.actions.terminated[0], kRetroArch);
    EXPECT_TRUE(rig.actions.killedDirect.empty());
    EXPECT_FALSE(rig.core.shown());
    EXPECT_FALSE(rig.surface.shown);
    EXPECT_FALSE(rig.actions.rescueActive);

    // Killing the game freed the GPU: the overlay's frame completes and it draws again. The rescue
    // sees it come back and leaves it alone.
    rig.overlay.joinRecovered();
    EXPECT_TRUE(rig.core.watchingRecovery());
    rig.run(100);
    EXPECT_FALSE(rig.core.watchingRecovery());
    EXPECT_EQ(rig.actions.overlayRestarts, 0);
}

TEST(RescueE2E, SystemServerStuckTooKillsTheGameDirectly) {
    // No answer, or a close that failed on the way: either way the game is still there to kill.
    for (CallResult answer : {CallResult::TimedOut, CallResult::Failed}) {
        SCOPED_TRACE(answer == CallResult::TimedOut ? "no answer" : "failed");
        Rig rig;
        rig.actions.terminateResult = answer;
        rig.env.in.overlayHome = true;
        rig.overlay.raiseAndWedge();
        rig.summon();
        rig.run(850);
        ASSERT_TRUE(rig.core.shown());
        rig.core.key(Key::A);
        rig.core.key(Key::Right);
        rig.core.key(Key::A);
        ASSERT_EQ(rig.actions.terminated.size(), 1u);
        ASSERT_EQ(rig.actions.killedDirect.size(), 1u);
        EXPECT_EQ(rig.actions.killedDirect[0], kRetroArch);
        EXPECT_EQ(rig.actions.homeRaised, 0);   // the overlay is up already
        rig.overlay.joinRecovered();
        rig.run(100);
        EXPECT_EQ(rig.actions.overlayRestarts, 0);
    }
}

TEST(RescueE2E, ADirectKillThatFindsNothingLeavesTheMenuUp) {
    // No answer from system_server, and no process of the app could be found to kill (a uid not in
    // packages.list): it still runs, so it was not closed. The menu stays up, the app still counts as
    // suspended, and Resume thaws it.
    Rig rig;
    rig.actions.terminateResult = CallResult::TimedOut;
    rig.actions.directKillFinds = false;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.killedDirect.size(), 1u);
    EXPECT_TRUE(rig.core.shown());
    EXPECT_FALSE(rig.core.watchingRecovery());
    EXPECT_TRUE(rig.actions.rescueActive);
    rig.core.key(Key::B);   // Resume
    EXPECT_FALSE(rig.core.shown());
    ASSERT_EQ(rig.actions.resumed.size(), 1u);
    EXPECT_EQ(rig.actions.resumed[0], kRetroArch);
    // Found nothing, but the app is gone anyway (system_server's close landed late): closed.
    Rig gone;
    gone.actions.terminateResult = CallResult::TimedOut;
    gone.actions.directKillFinds = false;
    gone.overlay.raiseAndWedge();
    gone.summon();
    gone.run(850);
    ASSERT_TRUE(gone.core.shown());
    gone.env.alive = false;
    gone.core.key(Key::A);
    gone.core.key(Key::Right);
    gone.core.key(Key::A);
    EXPECT_FALSE(gone.core.shown());
    EXPECT_TRUE(gone.core.watchingRecovery());
}

TEST(RescueE2E, AnOverlayThatStaysStuckAfterTheCloseIsRestarted) {
    Rig rig;
    rig.actions.onKill = nullptr;   // the driver never lets go of the overlay
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    rig.env.alive = false;
    EXPECT_TRUE(rig.actions.dropInput);
    // show_overlay is still up and the overlay's GPU call still old: the menu that was just closed does
    // not open again over it.
    for (int i = 0; i < 98; i++) {
        rig.run(50);
        ASSERT_FALSE(rig.core.shown());
    }
    EXPECT_EQ(rig.actions.overlayRestarts, 0);
    rig.run(200);
    EXPECT_EQ(rig.actions.overlayRestarts, 1);
    EXPECT_FALSE(rig.actions.dropInput);   // never leave the pad held back with nothing on screen
    // Nor while the new overlay starts, which init counts as not running for a moment.
    rig.env.in.overlayAlive = false;
    rig.run(3000);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_TRUE(rig.core.watchingRecovery());
    rig.env.in.overlayAlive = true;
    nanorescue::writerInit(rig.overlay.hb, deadPid());   // the new process, by its pid
    rig.run(2000);
    EXPECT_FALSE(rig.core.watchingRecovery());
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.overlayRestarts, 1);
}

TEST(RescueE2E, AnOverlayThatNeverComesBackLeavesTheMenu) {
    // The restart did not help either: the menu opens again (Restart and Power Off are the way out),
    // with no row for the game that was closed.
    Rig rig;
    rig.actions.onKill = nullptr;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    rig.env.alive = false;
    rig.run(nanorescuecore::kRecoverMs + nanorescuecore::kRestartMs - 100);
    EXPECT_FALSE(rig.core.shown());
    rig.run(200);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_EQ(rig.actions.overlayRestarts, 1);
    EXPECT_TRUE(rig.actions.dropInput);
    ASSERT_EQ(rig.core.menu().rowList().size(), 3u);
    EXPECT_TRUE(rig.rowShows(0, "Resume", true));
}

TEST(RescueE2E, ASummonWhileTheOverlayIsStillStuckOpensTheMenu) {
    // The user presses the function button again before the overlay is back: that is answered.
    Rig rig;
    rig.actions.onKill = nullptr;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    rig.env.in.showOverlay = false;
    rig.run(1000);
    ASSERT_FALSE(rig.core.shown());
    rig.summon();
    EXPECT_TRUE(rig.core.shown());
    // The overlay is restarted under the menu, which keeps the pads.
    rig.run(nanorescuecore::kRecoverMs);
    EXPECT_EQ(rig.actions.overlayRestarts, 1);
    EXPECT_TRUE(rig.actions.dropInput);
}

TEST(RescueE2E, AnOverlayThatDiedIsReplacedAtOnceAndLeftToInitAfterTheClose) {
    Rig rig;
    rig.env.in.overlayAlive = false;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());   // no waiting for a frame that cannot come
    EXPECT_TRUE(rig.core.reason() == Verdict::OverlayDead);
    EXPECT_EQ(rig.actions.suspended.size(), 1u);
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    rig.env.alive = false;
    rig.run(1000);
    EXPECT_FALSE(rig.core.shown());
    // init has started it again: nothing to restart.
    rig.env.in.overlayAlive = true;
    nanorescue::writerInit(rig.overlay.hb, deadPid());
    rig.run(6000);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.overlayRestarts, 0);
}

TEST(RescueE2E, AnOverlayThatCannotDrawIsRestartedAfterTheClose) {
    // It gave its layer up and only runs its loop: that is not coming back, a new process is.
    Rig rig;
    nanorescue::setState(rig.overlay.hb, nanorescue::OverlayState::GpuUnavailable);
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.core.reason() == Verdict::GpuUnavailable);
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    rig.env.alive = false;
    for (int i = 0; i < 102; i++) {
        nanorescue::progress(rig.overlay.hb);
        rig.run(50);
    }
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.overlayRestarts, 1);
    nanorescue::writerInit(rig.overlay.hb, deadPid());
    rig.run(1000);
    EXPECT_FALSE(rig.core.watchingRecovery());
    EXPECT_FALSE(rig.core.shown());
}

TEST(RescueE2E, ACloseWithSystemServerStuckAndTheOverlayDownRaisesTheHome) {
    // The function button held, nothing raised: the menu closes the game by itself. The framework, which
    // raises Nano's home when an app dies, is what is stuck, so the rescue raises it.
    for (bool answers : {false, true}) {
        SCOPED_TRACE(answers ? "system_server answers the close" : "no answer");
        Rig rig;
        rig.env.in.overlayHome = true;
        rig.env.in.fgPublished = true;
        rig.env.in.appLaunched = true;
        rig.env.in.systemStuck = true;
        rig.env.in.functionHeldMs = nanostall::kHoldMs;
        rig.core.tick();
        ASSERT_TRUE(rig.core.shown());
        rig.env.in.functionHeldMs = 0;
        rig.actions.terminateResult = answers ? CallResult::Ok : CallResult::TimedOut;
        rig.actions.steps.clear();
        rig.core.key(Key::A);
        rig.core.key(Key::Right);
        rig.core.key(Key::A);
        const std::string app = kRetroArch;
        const Steps want = answers ? Steps{"terminate " + app, "clear summon", "menu down"}
                                   : Steps{"terminate " + app, "kill " + app, "raise home", "menu down"};
        EXPECT_EQ(rig.actions.steps, want);
        EXPECT_TRUE(rig.actions.dropInput);   // the home takes the pads
    }
}

TEST(RescueE2E, BlindModeStillClosesWithARightA) {
    Rig rig;
    rig.surface.presenting = false;   // SurfaceFlinger is stuck behind the GPU too
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_FALSE(rig.core.blind());
    rig.run(1100);
    EXPECT_TRUE(rig.core.blind());
    // A stray A, A does nothing.
    rig.core.key(Key::A);
    rig.core.key(Key::A);
    EXPECT_TRUE(rig.actions.terminated.empty());
    // The fixed sequence closes it.
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    EXPECT_EQ(rig.actions.terminated[0], kRetroArch);
}

TEST(RescueE2E, TheSettingShowsTheCpuMenuAtOnceAndAtTheHomeHasNoCloseRow) {
    Rig rig;
    rig.env.in.forced = true;
    rig.env.in.focus = nanofocus::FocusInputs();
    rig.env.in.focus.nanoShownAsHome = true;   // Nano's menus have focus
    rig.summon();
    ASSERT_TRUE(rig.core.shown());   // no waiting: the overlay is healthy, the setting asks for it
    EXPECT_TRUE(rig.core.reason() == Verdict::Forced);
    ASSERT_EQ(rig.core.menu().rowList().size(), 3u);
    EXPECT_TRUE(rig.rowShows(0, "Resume", true));
    EXPECT_TRUE(rig.actions.suspended.empty());   // nothing to suspend
    // B closes it: the summon is cleared. The home stays up over nothing (show_overlay is left as
    // it is), and the pads stay with it.
    rig.core.key(Key::B);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.summonCleared, 1);
    EXPECT_EQ(rig.actions.overlayLowered, 0);
    EXPECT_TRUE(rig.actions.dropInput);
    EXPECT_TRUE(rig.actions.resumed.empty());
}

TEST(RescueE2E, AfterTheSettingsCloseTheOverlayCanRaiseTheHome) {
    // The overlay leaves a Quick Menu summon to this menu while the setting is on, and would leave the
    // home's raise too if the summon stayed: the Close clears it before the menu counts as down, and
    // leaves show_overlay to the framework.
    Rig rig;
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    rig.actions.steps.clear();
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.steps, (Steps{std::string("terminate ") + kRetroArch, "clear summon", "menu down"}));
    rig.env.in.qsSummon = 0;
    rig.overlay.drawFrames(1);
    rig.run(1000);
    EXPECT_FALSE(rig.core.shown());
}

TEST(RescueE2E, OverAnAppResumeLowersTheSummonAndGivesThePadBack) {
    Rig rig;
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::B);
    EXPECT_EQ(rig.actions.summonCleared, 1);
    EXPECT_EQ(rig.actions.overlayLowered, 1);
    EXPECT_FALSE(rig.actions.dropInput);
}

TEST(RescueE2E, AnAppThatIsNotRunningIsNotTheFocus) {
    // Test 47: RetroArch exited an hour before; fg_pkg and Nano's launch state still named it. The CPU
    // Quick Menu must not offer to close it or try to suspend it.
    Rig rig;
    rig.env.alive = false;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_FALSE(rig.core.menu().context().focus.any());
    ASSERT_EQ(rig.core.menu().rowList().size(), 3u);
    EXPECT_TRUE(rig.rowShows(0, "Resume", true));
    EXPECT_TRUE(rig.actions.suspended.empty());
    bool logged = false;
    for (const std::string& l : rig.actions.logs) logged |= l.find("is not running") != std::string::npos;
    EXPECT_TRUE(logged);
}

TEST(RescueE2E, TheOverlayUpAsTheHomeMeansNanosMenusHaveFocus) {
    // fg_pkg and the launch state still name the game that exited (stale), but the overlay's heartbeat
    // says it is up as Nano's home: no app has focus, nothing is suspended, and Resume leaves the home
    // up instead of lowering it onto a black screen.
    Rig rig;
    rig.overlay.showAsHome();
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_FALSE(rig.core.menu().context().focus.any());
    EXPECT_TRUE(rig.actions.suspended.empty());
    rig.core.key(Key::B);   // Resume
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.overlayLowered, 0);
    EXPECT_TRUE(rig.actions.dropInput);
    EXPECT_TRUE(rig.actions.resumed.empty());
    // show_overlay stays up: no new summon, the menu does not come back by itself.
    rig.env.in.forced = false;
    rig.overlay.drawFrames(3);
    rig.run(2000);
    EXPECT_FALSE(rig.core.shown());
}

TEST(RescueE2E, AHomeLeftInTheHeartbeatByAnOverlayThatEndedIsNotTheHome) {
    // The overlay was up as the home when it handed the screen to a native game (the DRM path) and
    // exited, or was stopped: the heartbeat still says Shown and Launcher. The game hangs and the
    // function button is held: the menu is for the game, which it freezes and can close.
    Rig rig;
    rig.overlay.showAsHome();
    rig.overlay.hb->pid.store(deadPid());
    rig.env.in.focus = nanofocus::FocusInputs();
    rig.env.in.focus.nativeSession = true;
    rig.env.in.nativePid = 4242;
    rig.env.in.romPath = "/sdcard/ROMs/nds/Mario Kart DS (USA).nds";
    rig.env.in.overlayHome = true;
    rig.env.in.systemStuck = true;
    rig.env.in.functionHeldMs = nanostall::kHoldMs;
    rig.core.tick();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.core.reason() == Verdict::HoldNoSummon);
    EXPECT_TRUE(rig.core.menu().context().focus.kind == nanofocus::FocusKind::NativeGame);
    EXPECT_TRUE(rig.rowShows(0, "Close Game", true));
    EXPECT_EQ(rig.actions.suspended.size(), 1u);
    // Resume goes back to the game: the summon cleared, the pads given back, no home raised.
    rig.env.in.functionHeldMs = 0;
    rig.core.key(Key::Down);
    rig.core.key(Key::A);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.resumed.size(), 1u);
    EXPECT_EQ(rig.actions.overlayLowered, 1);
    EXPECT_EQ(rig.actions.homeRaised, 0);
    EXPECT_FALSE(rig.actions.dropInput);
    // It has no package: every call names its process, and the pads are held before it is frozen.
    EXPECT_EQ(rig.actions.steps, (Steps{"menu up", "take pads", "suspend pid 4242", "resume pid 4242",
                                        "clear summon, lower overlay", "give pads back", "menu down"}));
    // Held again, and closed with no answer: the same process is killed.
    rig.env.in.functionHeldMs = nanostall::kHoldMs;
    rig.core.tick();
    ASSERT_TRUE(rig.core.shown());
    rig.env.in.functionHeldMs = 0;
    rig.actions.terminateResult = CallResult::TimedOut;
    rig.actions.steps.clear();
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_GE(rig.actions.steps.size(), 2u);
    EXPECT_EQ(rig.actions.steps[0], "terminate pid 4242");
    EXPECT_EQ(rig.actions.steps[1], "kill pid 4242");
    EXPECT_FALSE(rig.core.shown());
}

TEST(RescueE2E, AnOverlayStoppedAsTheHomeLeavesTheAppInFrontItsFocus) {
    // A stop or a crash while up as the home: the heartbeat still says Launcher, with the dead pid.
    // RetroArch, started since, is in front and has focus.
    Rig rig;
    rig.overlay.showAsHome();
    rig.overlay.hb->pid.store(deadPid());
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.core.menu().context().focus.kind == nanofocus::FocusKind::Game);
    EXPECT_TRUE(rig.rowShows(0, "Close Game", true));
}

TEST(RescueE2E, ALiveNativeSessionIsInFrontOfTheHomeTheHeartbeatShows) {
    // The overlay still runs and its heartbeat says Launcher, but a native session is live: the
    // game is in front.
    Rig rig;
    rig.overlay.showAsHome();
    rig.env.in.focus = nanofocus::FocusInputs();
    rig.env.in.focus.nativeSession = true;
    rig.env.in.nativePid = 4242;
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.core.menu().context().focus.kind == nanofocus::FocusKind::NativeGame);
    // A session that ended (no pid) is not: the home is.
    rig.core.key(Key::B);
    rig.env.in.nativePid = 0;
    rig.env.in.showOverlay = false;
    rig.core.tick();
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_FALSE(rig.core.menu().context().focus.any());
}

TEST(RescueE2E, AnAppThatDiesUnderTheMenuLeavesNanosHomeUp) {
    // The CPU menu is up over RetroArch when RetroArch dies (killed after a GPU fault, say). The
    // framework raises the overlay as the home (show_overlay=1, app_launched=0), which waits while the
    // menu is up. Resume must not lower it onto nothing: the home rises.
    Rig rig;
    rig.env.in.overlayHome = true;
    rig.env.in.fgPublished = true;
    rig.env.in.appLaunched = true;
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    ASSERT_EQ(rig.actions.suspended.size(), 1u);
    rig.env.in.forced = false;
    rig.env.alive = false;
    rig.env.in.focus.fgPkg = "";
    rig.env.in.appLaunched = false;
    rig.run(100);
    ASSERT_EQ(rig.core.menu().rowList().size(), 3u);   // the Close row went with the app
    rig.core.key(Key::A);   // Resume
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.overlayLowered, 0);
    EXPECT_EQ(rig.actions.homeRaised, 1);
    EXPECT_TRUE(rig.actions.dropInput);   // the home takes the pads
    EXPECT_FALSE(rig.actions.rescueActive);
    // show_overlay up for the home is no new summon.
    rig.overlay.drawFrames(3);
    rig.run(2000);
    EXPECT_FALSE(rig.core.shown());
}

TEST(RescueE2E, ResumeOverAHomeThatCrashedWaitsForTheNewOverlay) {
    // The overlay crashes inside a frame while it is up as the home, and init starts it again. The new
    // process takes seconds to its own heartbeat; until then the dead one's is there, its GPU section
    // open and old. Resume in that time brings the home, not the same menu again. A new overlay that
    // never comes up still leaves the menu.
    for (bool comes : {true, false}) {
        SCOPED_TRACE(comes ? "the new overlay comes up" : "it never does");
        Rig rig;
        rig.env.in.focus = nanofocus::FocusInputs();
        rig.env.in.overlayHome = true;
        rig.env.in.fgPublished = true;
        rig.overlay.showAsHome();
        rig.summon(0);
        rig.overlay.drawFrames(3);
        rig.run(1000);
        ASSERT_FALSE(rig.core.shown());
        nanorescue::gpuBegin(rig.overlay.hb, rig.clock.nowNs());
        rig.overlay.hb->pid.store(deadPid());
        rig.env.in.overlayAlive = false;
        rig.run(50);
        ASSERT_TRUE(rig.core.shown());
        EXPECT_TRUE(rig.core.reason() == Verdict::OverlayDead);
        rig.env.in.overlayAlive = true;   // init's service runs again
        rig.run(1000);
        rig.core.key(Key::A);   // Resume
        EXPECT_FALSE(rig.core.shown());
        EXPECT_EQ(rig.actions.homeRaised, 1);
        rig.run(3000);
        EXPECT_FALSE(rig.core.shown());
        EXPECT_EQ(rig.actions.overlayRestarts, 0);
        if (comes) {
            nanorescue::writerInit(rig.overlay.hb, (uint32_t)getpid());
            rig.overlay.showAsHome();
            rig.overlay.drawFrames(3);
        }
        rig.run(nanorescuecore::kRestartMs);
        EXPECT_EQ(rig.core.shown(), !comes);
    }
}

TEST(RescueE2E, AStaleFgPkgForAnAppThatIsGoneStillRaisesTheHome) {
    // Test 47: the app exited before the menu opened and fg_pkg still names it (the framework had not
    // cleared it yet). The overlay is down; a lowered overlay would leave nothing in front.
    Rig rig;
    rig.env.in.overlayHome = true;
    rig.env.in.fgPublished = true;
    rig.env.alive = false;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_FALSE(rig.core.menu().context().focus.any());
    rig.core.key(Key::A);   // Resume
    EXPECT_EQ(rig.actions.overlayLowered, 0);
    EXPECT_EQ(rig.actions.homeRaised, 1);
}

TEST(RescueE2E, WithTheOverlayAsTheHomeResumeOverALiveAppStillLowers) {
    Rig rig;
    rig.env.in.overlayHome = true;
    rig.env.in.fgPublished = true;
    rig.env.in.appLaunched = true;
    rig.env.in.forced = true;
    rig.summon();
    rig.core.key(Key::B);
    EXPECT_EQ(rig.actions.overlayLowered, 1);
    EXPECT_EQ(rig.actions.homeRaised, 0);
    EXPECT_FALSE(rig.actions.dropInput);
}

TEST(RescueE2E, TheSettingOverAGameFreezesAndResumesIt) {
    Rig rig;
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    ASSERT_EQ(rig.actions.suspended.size(), 1u);
    EXPECT_TRUE(rig.rowShows(0, "Close Game", true));
    rig.core.key(Key::Down);   // Resume
    EXPECT_TRUE(rig.rowShows(0, "Close Game", false));
    EXPECT_TRUE(rig.rowShows(1, "Resume", true));
    rig.core.key(Key::A);
    EXPECT_FALSE(rig.core.shown());
    ASSERT_EQ(rig.actions.resumed.size(), 1u);
    EXPECT_EQ(rig.actions.resumed[0], kRetroArch);
    EXPECT_TRUE(rig.actions.terminated.empty());
}

TEST(RescueE2E, AResumeSystemServerDoesNotAnswerThawsDirectly) {
    // Whatever the answer is but a yes: a game the menu froze never stays frozen.
    for (CallResult answer : {CallResult::TimedOut, CallResult::Failed, CallResult::Refused}) {
        SCOPED_TRACE((int)answer);
        Rig rig;
        rig.env.in.forced = true;
        rig.actions.resumeResult = answer;
        rig.summon();
        rig.core.key(Key::B);
        ASSERT_EQ(rig.actions.thawedDirect.size(), 1u);
        EXPECT_EQ(rig.actions.thawedDirect[0], kRetroArch);
    }
}

TEST(RescueE2E, AGameResumedWhileItHoldsTheGpuCanStillBeClosed) {
    // Resume by mistake: the game still holds the GPU. The menu stays away until the next summon, which
    // brings it back at once.
    Rig rig;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::B);
    EXPECT_EQ(rig.actions.overlayLowered, 1);
    rig.env.in.showOverlay = false;
    rig.run(3000);
    EXPECT_FALSE(rig.core.shown());
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_EQ(rig.actions.suspended.size(), 2u);
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    EXPECT_EQ(rig.actions.terminated[0], kRetroArch);
}

TEST(RescueE2E, TheStuckAppIsABrowserTheGameOpened) {
    // fg_pkg names the browser; launch_rom and launched_pkg still name the game.
    Rig rig;
    rig.env.in.focus.fgPkg = kBrave;
    rig.env.in.appLabel = "Brave";
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.rowShows(0, "Close App", true));
    EXPECT_EQ(rig.core.menu().context().targetName, "Brave");
    ASSERT_EQ(rig.actions.suspended.size(), 1u);
    EXPECT_EQ(rig.actions.suspended[0], kBrave);
    rig.core.key(Key::A);
    EXPECT_EQ(rig.core.menu().confirmTitle(), "Close App?");
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    EXPECT_EQ(rig.actions.terminated[0], kBrave);   // never the game's package
}

TEST(RescueE2E, AnAppThatExitsWhileTheDialogIsUpCancelsIt) {
    Rig rig;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.env.alive = false;   // the game exits by itself (it crashed under the freeze's thaw, say)
    rig.run(50);
    EXPECT_FALSE(rig.core.menu().confirmOpen());
    ASSERT_EQ(rig.core.menu().rowList().size(), 3u);
    EXPECT_TRUE(rig.rowShows(0, "Resume", true));
    rig.core.key(Key::A);   // Resume: nothing left to close
    EXPECT_TRUE(rig.actions.terminated.empty());
}

TEST(RescueE2E, AControllerViewSummonDuringAStallSaysTheViewIsUnavailable) {
    Rig rig;
    rig.overlay.raiseAndWedge();
    rig.summon(3);
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.core.menu().context().mapRequested);
    // Its header has the status line and the controller-view line.
    EXPECT_GE(rig.core.layout().header.size(), 2u);
}

TEST(RescueE2E, AHealthyOverlayIsNeverReplaced) {
    Rig rig;
    rig.summon();
    rig.overlay.drawFrames(1);   // the overlay answers
    rig.run(5000);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_TRUE(rig.actions.suspended.empty());
}

TEST(RescueE2E, NothingOpensOverTheSetup) {
    // The first-boot setup, with every reason there is to open: the setting, and a GPU call stuck.
    Rig rig;
    rig.env.in.setupActive = true;
    rig.env.in.forced = true;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(3000);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_TRUE(rig.actions.steps.empty());
}

TEST(RescueE2E, AHomeRaisedDuringTheSleepIsNoStallAtTheWake) {
    // The game exits with the screen off: the framework raises the home, and the overlay draws it at the
    // wake, not before. Its wait for a frame starts there.
    for (bool draws : {true, false}) {
        SCOPED_TRACE(draws ? "the overlay draws" : "the overlay is stuck");
        Rig rig;
        rig.env.in.screenOn = false;
        rig.summon(0);
        rig.run(20000);
        EXPECT_FALSE(rig.core.shown());
        rig.env.in.screenOn = true;
        rig.run(1000);
        EXPECT_FALSE(rig.core.shown());
        if (draws) rig.overlay.drawFrames(1);
        rig.run(nanostall::kDisplayChangeCapMs);
        EXPECT_EQ(rig.core.shown(), !draws);   // still caught, after what a display coming on may take
    }
}

TEST(RescueE2E, RestartAndPowerOffAskAndThenGoThroughInit) {
    Rig rig;
    rig.env.in.forced = true;
    rig.summon();
    rig.core.key(Key::Down);
    rig.core.key(Key::Down);   // Restart
    rig.core.key(Key::A);
    rig.core.key(Key::A);      // No
    EXPECT_TRUE(rig.actions.powers.empty());
    rig.core.key(Key::Down);   // Power Off
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.powers.size(), 1u);
    EXPECT_FALSE(rig.actions.powers[0]);
    // Yes under "Restart?" restarts.
    Rig again;
    again.env.in.forced = true;
    again.summon();
    again.core.key(Key::Down);
    again.core.key(Key::Down);
    again.core.key(Key::A);
    EXPECT_EQ(again.core.menu().confirmTitle(), "Restart?");
    again.core.key(Key::Right);
    again.core.key(Key::A);
    ASSERT_EQ(again.actions.powers.size(), 1u);
    EXPECT_TRUE(again.actions.powers[0]);
}

TEST(RescueE2E, ARotatedPortraitPanelDrawsTheSameMenu) {
    // RG556-style 1080x1920 panel used landscape (90 degrees): the menu reads the same.
    Rig rig(1080, 1920, 90);
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_EQ(rig.core.layout().s, 4);
    EXPECT_TRUE(rig.rowShows(0, "Close Game", true));
}

TEST(RescueE2E, TheSmallestPanelFitsTheMenuAndDialog) {
    Rig rig(640, 480, 0);
    rig.overlay.raiseAndWedge();
    rig.summon(3);   // the most header lines
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    const nanoraster::Layout& l = rig.core.layout();
    EXPECT_TRUE(l.screen.contains(l.panel));
    rig.core.key(Key::A);
    EXPECT_TRUE(l.screen.contains(rig.core.dialogLayout().box));
}

TEST(RescueE2E, ALongNameNeverPushesOutThatProgressIsLost) {
    // 640x480: 34 characters a line, three lines.
    const struct { const char* rom; std::vector<std::string> body; } cases[] = {
        {"Super Mario World (USA)",
         {"Super Mario World (USA) will be", "closed. Anything you haven't saved", "will be lost."}},
        {"The Legend of Zelda - A Link to the Past & Four Swords (USA, Australia)",
         {"The Legend of Zelda - A Link to...", "will be closed. Anything you", "haven't saved will be lost."}},
        {"Shin_Megami_Tensei_Digital_Devil_Saga_2_USA_Undub_v1.1",
         {"Shin_Megami_Tensei_Digital_Devi...", "will be closed. Anything you", "haven't saved will be lost."}},
    };
    for (const auto& k : cases) {
        SCOPED_TRACE(k.rom);
        Rig rig(640, 480, 0);
        rig.env.in.romPath = std::string("/sdcard/ROMs/snes/") + k.rom + ".sfc";
        rig.overlay.raiseAndWedge();
        rig.summon();
        rig.run(850);
        ASSERT_TRUE(rig.core.shown());
        rig.core.key(Key::A);
        const nanoraster::DialogLayout& d = rig.core.dialogLayout();
        ASSERT_EQ(d.body.size(), k.body.size());
        const nanoraster::Theme th;
        for (size_t i = 0; i < k.body.size(); i++)
            EXPECT_TRUE(showsText(rig.surface.canvas(), d.body[i], rig.core.layout().s * 4, k.body[i],
                                  rig.core.layout().textH, th.dialog, th.dimText)) << k.body[i];
    }
}

TEST(RescueE2E, ANameTheFontCannotDrawIsNotARowOfBoxes) {
    // A Japanese ROM name, an app's Japanese label and a mixed one in an English menu: 34 characters a line.
    const auto dialogStarts = [](Rig& rig, const std::string& line) {
        rig.overlay.raiseAndWedge();
        rig.summon();
        rig.run(850);
        if (!rig.core.shown()) return false;
        rig.core.key(Key::A);
        const nanoraster::DialogLayout& d = rig.core.dialogLayout();
        return !d.body.empty() && showsText(rig.surface.canvas(), d.body[0], rig.core.layout().s * 4, line,
                                            rig.core.layout().textH, nanoraster::Theme().dialog,
                                            nanoraster::Theme().dimText);
    };
    for (const char* rom : {"ゼルダの伝説", "Zelda ゼルダの伝説"}) {
        SCOPED_TRACE(rom);
        Rig rig(640, 480, 0);
        rig.env.in.romPath = std::string("/sdcard/ROMs/snes/") + rom + ".sfc";
        EXPECT_TRUE(dialogStarts(rig, "Game will be closed. Anything you"));
    }
    Rig app(640, 480, 0);
    app.env.in.focus = nanofocus::FocusInputs();
    app.env.in.focus.fgPkg = "jp.co.memoapp";
    app.env.in.romPath.clear();
    app.env.in.appLabel = "メモ帳";
    EXPECT_TRUE(dialogStarts(app, "jp.co.memoapp will be closed."));
}

TEST(RescueE2E, ASentenceOfFourLinesKeepsItsWarning) {
    // 720x720 (RG Cube): 24 characters a line. Cut at three lines, Power Off lost the word "lost".
    Rig rig(720, 720, 0);
    rig.env.in.forced = true;
    rig.summon();
    for (int i = 0; i < 3; i++) rig.core.key(Key::Down);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.core.menu().confirmTitle(), "Power Off?");
    const std::vector<std::string> body = {"The system will power", "off. Anything you",
                                           "haven't saved will be", "lost."};
    const nanoraster::DialogLayout& d = rig.core.dialogLayout();
    ASSERT_EQ(d.body.size(), body.size());
    EXPECT_TRUE(rig.core.layout().screen.contains(d.box));
    const nanoraster::Theme th;
    for (size_t i = 0; i < body.size(); i++)
        EXPECT_TRUE(showsText(rig.surface.canvas(), d.body[i], rig.core.layout().s * 4, body[i],
                              rig.core.layout().textH, th.dialog, th.dimText)) << body[i];
    // German's is as long, and a close's too: more lines then, and the name stays whole.
    nanoraster::BitmapText bt;   // 8 pixels a character at 16
    EXPECT_EQ(nanorescuecore::dialogBody(bt, "Das System wird neu gestartet. Alles, was Sie nicht gespeichert "
                                             "haben, geht verloren.", "", 24 * 8, 16),
              (std::vector<std::string>{"Das System wird neu", "gestartet. Alles, was", "Sie nicht gespeichert",
                                        "haben, geht verloren."}));
    EXPECT_EQ(nanorescuecore::dialogBody(bt, "%s wird geschlossen. Alles, was Sie nicht gespeichert haben, "
                                             "geht verloren.", "Super Mario World (USA)", 24 * 8, 16),
              (std::vector<std::string>{"Super Mario World (USA)", "wird geschlossen. Alles,", "was Sie nicht",
                                        "gespeichert haben, geht", "verloren."}));
}

TEST(RescueE2E, AJapaneseDialogKeepsItsWarning) {
    nanoraster::BitmapText bt;   // 8 pixels a character at 16
    const std::string fmt = "%sを閉じます。保存していない内容は失われます。";
    EXPECT_EQ(nanorescuecore::dialogBody(bt, fmt, "大乱闘スマッシュブラザーズDX", 21 * 8, 16),
              (std::vector<std::string>{"大乱闘スマッシュブラザーズDXを閉じます。", "保存していない内容は失われます。"}));
    // A name of several lines is cut, not the warning after it.
    std::string name;
    for (int i = 0; i < 8; i++) name += "ぼくのなつやすみ";
    EXPECT_EQ(nanorescuecore::dialogBody(bt, fmt, name, 21 * 8, 16),
              (std::vector<std::string>{"ぼくのなつやすみぼくのなつやすみぼく...", "を閉じます。保存していない内容は失われま", "す。"}));
}

TEST(RescueE2E, ADisplayStuckInABufferCallStillTakesTheClose) {
    // SurfaceFlinger is stuck too, and the menu's buffer call (the dequeue in Surface::lock, or
    // unlockAndPost) never returns. Only the render thread waits: the loop goes on taking input,
    // the blind timer runs, and A, Right, A closes the game.
    for (Stuck where : {Stuck::InLock, Stuck::InPost}) {
        SCOPED_TRACE(where == Stuck::InLock ? "stuck in lock" : "stuck in post");
        AsyncRig rig(where);
        rig.overlay.raiseAndWedge();
        rig.summon();
        rig.run(850);
        ASSERT_TRUE(rig.core.shown());
        ASSERT_TRUE(rig.backend.waitStuck(2000));
        EXPECT_FALSE(rig.core.blind());
        rig.run(1100);
        EXPECT_TRUE(rig.core.blind());
        rig.core.key(Key::A);
        rig.core.key(Key::Right);
        rig.core.key(Key::A);
        ASSERT_EQ(rig.actions.terminated.size(), 1u);
        EXPECT_EQ(rig.actions.terminated[0], kRetroArch);
        EXPECT_FALSE(rig.core.shown());
        rig.overlay.joinRecovered();
        rig.run(100);
        EXPECT_FALSE(rig.core.watchingRecovery());
    }
}

TEST(RescueE2E, AHealthyDisplayGetsTheMenuFromTheRenderThread) {
    AsyncRig rig(Stuck::Never);
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    ASSERT_TRUE(eventually([&] { return rig.backend.posts.load() >= 1 && rig.surface.presentedFrames() >= 1; }));
    ASSERT_TRUE(eventually([&] { return rig.backend.shown.load(); }));
    const nanoraster::Layout& l = rig.core.layout();
    const nanoraster::Theme th;
    EXPECT_TRUE(showsText(rig.backend.canvas(), l.rows[0], l.margin / 2, "Close Game", l.textH, th.selected));
    rig.run(1100);
    EXPECT_FALSE(rig.core.blind());
    // A cursor move repaints two rows; the rest of the frame is kept.
    rig.core.key(Key::Down);
    ASSERT_TRUE(eventually([&] { return rig.backend.posts.load() >= 2; }));
    EXPECT_TRUE(showsText(rig.backend.canvas(), l.rows[0], l.margin / 2, "Close Game", l.textH, th.panel));
    EXPECT_TRUE(showsText(rig.backend.canvas(), l.rows[1], l.margin / 2, "Resume", l.textH, th.selected));
    rig.core.key(Key::A);   // Resume
    EXPECT_FALSE(rig.core.shown());
    EXPECT_TRUE(eventually([&] { return !rig.backend.shown.load(); }));
}

TEST(RescueE2E, AMenuOpenedAgainComesUpWithItsOwnPicture) {
    // The CPU Quick Menu setting: a game closed from the menu leaves its Close dialog as the layer's last
    // frame. The next menu's first frame goes before the show, or that dialog would come up in its place.
    AsyncRig rig(Stuck::Never);
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    ASSERT_TRUE(eventually([&] { return rig.backend.shown.load(); }));
    EXPECT_TRUE(rig.backend.atShow == rig.backend.px);
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_FALSE(rig.core.shown());
    ASSERT_TRUE(eventually([&] { return !rig.backend.shown.load(); }));
    rig.env.in.qsSummon = 0;
    rig.env.in.showOverlay = false;
    rig.overlay.drawFrames(1);
    rig.run(100);
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    ASSERT_TRUE(eventually([&] { return rig.backend.shown.load(); }));
    EXPECT_TRUE(rig.backend.atShow == rig.backend.px);
    const nanoraster::Layout& l = rig.core.layout();
    EXPECT_TRUE(showsText(rig.backend.canvas(), l.rows[0], l.margin / 2, "Close Game", l.textH,
                          nanoraster::Theme().selected));
    // Each show came straight after a frame, the looks at the displays apart.
    int shows = 0;
    std::string last;
    for (const std::string& step : rig.backend.done()) {
        if (step == "look") continue;
        if (step == "show") {
            shows++;
            EXPECT_EQ(last, "frame") << "show " << shows;
        }
        last = step;
    }
    EXPECT_EQ(shows, 2);
}

TEST(RescueE2E, TheCorePaintsBeforeItShowsAtEveryOpen) {
    Rig rig;
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_EQ(rig.surface.postsAtShow, 1);
    rig.core.key(Key::B);
    ASSERT_FALSE(rig.core.shown());
    rig.env.in.showOverlay = false;
    rig.run(100);
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_EQ(rig.surface.postsAtShow, 2);
}

TEST(RescueE2E, AMenuWithNoBufferToPaintIntoIsStillShown) {
    // The buffer call fails at once: the frame is lost, the show is not, and the keys work.
    AsyncRig rig(Stuck::Never);
    rig.backend.gives = false;
    rig.env.in.forced = true;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(eventually([&] { return rig.backend.shown.load(); }));
    EXPECT_EQ(rig.backend.posts.load(), 0u);
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    EXPECT_EQ(rig.actions.terminated.size(), 1u);
}

TEST(RescueE2E, AShowAskedForWhileTheBufferIsSlowGoesBeforeTheLook) {
    // The first frame's buffer takes longer than the look at the displays is due in: the show goes out
    // with the frame, not after the look, which a slow SurfaceFlinger can hold for long.
    AsyncRig rig(Stuck::InLock);
    nanoraster::Canvas c;
    ASSERT_TRUE(rig.surface.lock(&c, {}));
    rig.surface.post();
    ASSERT_TRUE(rig.backend.waitStuck(2000));
    rig.surface.show(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(nanorescuecore::AsyncSurface::kIdlePollMs + 100));
    rig.backend.release();
    ASSERT_TRUE(eventually([&] { return rig.backend.shown.load(); }));
    const std::vector<std::string> steps = rig.backend.done();
    size_t at = 0;
    while (at < steps.size() && steps[at] != "frame") at++;
    ASSERT_LT(at + 1, steps.size());
    EXPECT_EQ(steps[at + 1], "show");
}

TEST(RescueE2E, NoBufferAtAllStillGoesBlind) {
    Rig rig;
    rig.surface.lockOk = false;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.run(1100);
    EXPECT_TRUE(rig.core.blind());
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
}

TEST(RescueE2E, ASuspendWithNoAnswerIsStillResumed) {
    // The suspend timed out in nano-rescue but may still land in system_server: dismissing the menu
    // sends Resume all the same (system_server drops the late suspend: NanoAppSuspendPolicy.Ordering).
    Rig rig;
    rig.env.in.forced = true;
    rig.actions.suspendResult = CallResult::TimedOut;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::B);
    ASSERT_EQ(rig.actions.resumed.size(), 1u);
    EXPECT_EQ(rig.actions.resumed[0], kRetroArch);
    // A suspend that definitely failed left the app running: nothing to resume.
    Rig failed;
    failed.env.in.forced = true;
    failed.actions.suspendResult = CallResult::Failed;
    failed.summon();
    failed.core.key(Key::B);
    EXPECT_TRUE(failed.actions.resumed.empty());
    EXPECT_TRUE(failed.actions.thawedDirect.empty());
}

TEST(RescueE2E, ARefusedCloseKillsNothing) {
    // system_server answered the close with a refusal: that is final. Nothing is killed directly
    // (the direct kill is only for no answer at all), and the menu stays up for Resume or Restart.
    Rig rig;
    rig.actions.terminateResult = CallResult::Refused;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    EXPECT_TRUE(rig.actions.killedDirect.empty());
    EXPECT_TRUE(rig.core.shown());
    EXPECT_FALSE(rig.core.watchingRecovery());
    EXPECT_TRUE(rig.actions.rescueActive);
    EXPECT_TRUE(rig.rowShows(0, "Close Game", true));
}

namespace {
// AsyncSurface over a MovingBackend: the device's arrangement with the screens switching.
struct MovingRig {
    MovingRig()
        : path(tempHb()), overlay(clock, path), env(path), backend(720, 720),
          surface(backend, nanorescuecore::Geometry{720, 720, 0}), core(clock, surface, env, actions, text, nullptr) {
        overlay.drawFrames(5);
        env.in.focus = romInRetroArch();
        env.in.romPath = "/sdcard/ROMs/snes/Super Mario World (USA).sfc";
        env.in.appLabel = "RetroArch";
        env.in.forced = true;
    }
    void summon() {
        env.in.qsSummon = 1;
        env.in.showOverlay = true;
        core.tick();
    }
    void run(int64_t ms) {
        for (int64_t t = 0; t < ms; t += 50) {
            clock.advance(50);
            core.tick();
        }
    }
    // The core ticks (fake time) until pred holds (real time, at most 2 s).
    template <typename P>
    bool tickUntil(P pred) {
        return eventually([&] {
            run(50);
            return pred();
        });
    }
    bool rowShows(int row, const std::string& label, bool selected) {
        const nanoraster::Layout& l = core.layout();
        const nanoraster::Theme th;
        return showsText(backend.canvas(), l.rows[row], l.margin / 2, label, l.textH, selected ? th.selected : th.panel);
    }

    FakeClock clock;
    std::string path;
    FakeOverlay overlay;
    FakeEnv env;
    MovingBackend backend;
    nanorescuecore::AsyncSurface surface;
    FakeActions actions;
    nanoraster::BitmapText text;
    nanorescuecore::Core core;
};

bool logged(const FakeActions& a, const std::string& part) {
    for (const std::string& l : a.logs)
        if (l.find(part) != std::string::npos) return true;
    return false;
}
}  // namespace

TEST(RescueE2E, TheOpenMenuFollowsAMonitorTakingTheScreen) {
    // Test 47: the CPU menu opened on the panel, then the monitor took the main screen and the panel
    // went off. The menu moves to the monitor, laid out for it, still up.
    MovingRig rig;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    ASSERT_TRUE(eventually([&] { return rig.backend.shown.load() && rig.backend.posts.load() >= 1; }));
    EXPECT_EQ(rig.core.layout().screen.w, 720);
    rig.backend.moveTo(1920, 1080);
    ASSERT_TRUE(rig.tickUntil([&] { return rig.core.layout().screen.w == 1920; }));
    EXPECT_TRUE(rig.backend.movedWhileShown.load());
    EXPECT_EQ(rig.core.layout().screen.h, 1080);
    EXPECT_TRUE(rig.core.shown());
    ASSERT_TRUE(eventually([&] { return rig.rowShows(0, "Close Game", true); }));
    EXPECT_TRUE(rig.backend.shown.load());
    EXPECT_TRUE(logged(rig.actions, "the display is changing"));
    // Still a working menu there: Resume closes it.
    rig.core.key(Key::Down);
    rig.core.key(Key::A);
    EXPECT_FALSE(rig.core.shown());
}

TEST(RescueE2E, TheLayerFollowingTheOverlayUiIsNoDisplayChange) {
    // Dual screen: the layer follows the overlay's UI to the panel at every raise and back at every
    // hide, with no display coming or going. The open menu is laid out for its new screen, but no
    // display change is marked: a GPU stuck at the next raise is still caught in 0.75 s, not 5 s.
    MovingRig rig;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    ASSERT_TRUE(eventually([&] { return rig.backend.shown.load() && rig.backend.posts.load() >= 1; }));
    rig.backend.moveTo(1280, 720, false);
    ASSERT_TRUE(rig.tickUntil([&] { return rig.core.layout().screen.w == 1280; }));
    EXPECT_TRUE(rig.core.shown());
    ASSERT_TRUE(eventually([&] { return rig.rowShows(0, "Close Game", true); }));
    EXPECT_FALSE(logged(rig.actions, "the display is changing"));
}

TEST(RescueE2E, TheMenuLooksAtTheScreensAsItShows) {
    // The screens changed since the last look (the layer was still on the panel): the look made as
    // the layer shows moves it, and the menu is laid out again for the monitor.
    MovingRig rig;
    rig.backend.moveTo(1920, 1080);
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    ASSERT_TRUE(rig.tickUntil([&] { return rig.core.layout().screen.w == 1920; }));
    EXPECT_EQ(rig.backend.moves.load(), 1);
    ASSERT_TRUE(eventually([&] { return rig.backend.shown.load() && rig.rowShows(0, "Close Game", true); }));
}

TEST(RescueE2E, ADialogUpDuringAMoveIsPaintedOnTheNewScreen) {
    MovingRig rig;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    rig.core.key(Key::A);
    ASSERT_TRUE(rig.core.menu().confirmOpen());
    rig.backend.moveTo(1280, 720);
    ASSERT_TRUE(rig.tickUntil([&] { return rig.core.layout().screen.w == 1280; }));
    EXPECT_TRUE(rig.core.menu().confirmOpen());
    const nanoraster::Theme th;
    ASSERT_TRUE(eventually([&] {
        const nanoraster::DialogLayout& d = rig.core.dialogLayout();
        return showsText(rig.backend.canvas(), d.title, rig.core.layout().s * 4, "Close Game?", rig.core.layout().textH,
                         th.dialog);
    }));
}

TEST(RescueE2E, AFrameWaitingOnAMonitorConnectIsNotAStall) {
    // Test 47: a monitor connected at the wake; its DisplayPort link trained for 1.5 s and the
    // overlay's frame waited on the display. The overlay had marked the dock's change: no CPU menu.
    Rig rig;
    nanorescue::markDisplayChange(rig.overlay.hb, rig.clock.nowNs());
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(1500);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_TRUE(logged(rig.actions, "the display is changing"));
    rig.overlay.release();   // the link is up: the frame completes and the overlay draws on
    rig.overlay.joinRecovered();
    rig.run(6000);
    EXPECT_FALSE(rig.core.shown());
    EXPECT_TRUE(rig.actions.suspended.empty());
}

TEST(RescueE2E, AGpuLockedDuringAMonitorConnectIsStillCaught) {
    Rig rig;
    nanorescue::markDisplayChange(rig.overlay.hb, rig.clock.nowNs());
    rig.overlay.raiseAndWedge();
    rig.summon();
    // The dock keeps marking the change; the stuck frame still gets kDisplayChangeCapMs, no more.
    for (int i = 0; i < 49; i++) {
        nanorescue::markDisplayChange(rig.overlay.hb, rig.clock.nowNs());
        rig.run(100);
    }
    EXPECT_FALSE(rig.core.shown());
    rig.run(200);
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.core.reason() == Verdict::Stall);
}

TEST(RescueE2E, TheDisplaysChangingOrTheScreenComingOnIsADisplayChange) {
    // What nano-rescue sees itself, with no mark from the overlay: its surface saw the displays change
    // (SurfaceFlinger added the monitor), or the screen came on (the panel powering up).
    {
        Rig rig;
        rig.surface.changes++;
        rig.core.tick();
        rig.overlay.raiseAndWedge();
        rig.summon();
        rig.run(1500);
        EXPECT_FALSE(rig.core.shown());
    }
    {
        Rig rig;
        rig.env.in.screenOn = false;
        rig.core.tick();
        rig.env.in.screenOn = true;
        rig.core.tick();
        rig.overlay.raiseAndWedge();
        rig.summon();
        rig.run(1500);
        EXPECT_FALSE(rig.core.shown());
    }
    {
        // Without either: the stall at 800 ms as ever.
        Rig rig;
        rig.overlay.raiseAndWedge();
        rig.summon();
        rig.run(850);
        EXPECT_TRUE(rig.core.shown());
    }
}

TEST(RescueE2E, ASurfaceFlingerStuckAsTheRescueStartsStillTakesTheClose) {
    // nano-rescue starts again while SurfaceFlinger is stuck: its render thread waits for the connection
    // and there is no layer and no size yet. The loop opens the menu blind and takes its keys, and the
    // menu is drawn once SurfaceFlinger answers.
    FakeClock clock;
    const std::string path = tempHb();
    FakeOverlay overlay(clock, path);
    FakeEnv env(path);
    env.in.focus = romInRetroArch();
    env.in.forced = true;
    MovingBackend backend(720, 720);
    backend.moveTo(720, 720, false);   // what the first look at the displays finds
    std::atomic<bool> connected{false};
    FakeActions actions;
    nanoraster::BitmapText text;
    nanorescuecore::AsyncSurface surface(backend, nanorescuecore::Geometry(), [&connected] {
        while (!connected.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    nanorescuecore::Core core(clock, surface, env, actions, text, nullptr);
    auto tick = [&] {
        clock.advance(50);
        core.tick();
    };
    env.in.qsSummon = 1;
    env.in.showOverlay = true;
    core.tick();
    EXPECT_TRUE(core.shown());
    for (int i = 0; i < 22; i++) tick();
    EXPECT_TRUE(core.blind());
    core.key(Key::A);
    EXPECT_TRUE(core.menu().confirmOpen());
    EXPECT_EQ(backend.posts.load(), 0u);
    connected = true;   // before any ASSERT: the surface ends only once its thread runs
    ASSERT_TRUE(eventually([&] {
        tick();
        return core.layout().screen.w == 720;
    }));
    ASSERT_TRUE(eventually([&] { return backend.shown.load() && backend.posts.load() >= 1; }));
    EXPECT_TRUE(core.menu().confirmOpen());
    core.key(Key::Right);
    core.key(Key::A);
    ASSERT_EQ(actions.terminated.size(), 1u);
    EXPECT_EQ(actions.terminated[0], kRetroArch);
}

TEST(RescueE2E, ASuspendThatFrozeNothingIsAskedAgainWhileTheMenuIsUp) {
    // The app's binder was busy (Dolphin): it would run on under the menu with no controller.
    Rig rig;
    rig.env.in.forced = true;
    rig.actions.suspendResult = CallResult::Failed;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    rig.run(150);
    EXPECT_EQ(rig.actions.suspended.size(), 1u);
    rig.actions.suspendResult = CallResult::Ok;
    rig.run(50);
    EXPECT_EQ(rig.actions.suspended.size(), 2u);
    rig.run(3000);
    EXPECT_EQ(rig.actions.suspended.size(), 2u);
    rig.core.key(Key::B);
    EXPECT_EQ(rig.actions.resumed.size(), 1u);
    // Given up after the overlay's three tries; a refusal is not asked again at all.
    for (CallResult answer : {CallResult::Failed, CallResult::Refused}) {
        Rig never;
        never.env.in.forced = true;
        never.actions.suspendResult = answer;
        never.summon();
        never.run(3000);
        EXPECT_EQ(never.actions.suspended.size(), answer == CallResult::Failed ? 4u : 1u);
    }
}

TEST(RescueE2E, AnOverlayThatDiesUnderTheMenuDoesNotLeaveTheGameRunning) {
    // The overlay had suspended the game and got stuck, and nano-rescue suspended it too. The overlay's
    // process then ends: system_server resumes the game for it, so it is suspended again, once.
    Rig rig;
    rig.overlay.raiseAndWedge();
    rig.summon();
    rig.run(850);
    ASSERT_TRUE(rig.core.shown());
    rig.run(3000);
    EXPECT_EQ(rig.actions.suspended.size(), 1u);
    rig.env.in.overlayAlive = false;
    rig.run(nanorescuecore::kOverlayGoneMs + 50);
    EXPECT_EQ(rig.actions.suspended.size(), 2u);
    // init starts the overlay again under the menu: nothing more to do.
    rig.overlay.hb->pid.store(deadPid());
    rig.env.in.overlayAlive = true;
    rig.run(3000);
    EXPECT_EQ(rig.actions.suspended.size(), 2u);
    rig.core.key(Key::B);
    EXPECT_EQ(rig.actions.resumed.size(), 1u);
    // Dead just before the menu opened: the same, as system_server may hear of it after the suspend.
    Rig dead;
    dead.env.in.overlayAlive = false;
    dead.summon();
    ASSERT_TRUE(dead.core.shown());
    EXPECT_EQ(dead.actions.suspended.size(), 1u);
    dead.run(3000);
    EXPECT_EQ(dead.actions.suspended.size(), 2u);
}

TEST(RescueE2E, OverAndroidsSettingsResumeGoesBackToThem) {
    // A system app: system_server neither freezes nor closes it. A close leaves the menu up and kills
    // nothing another way, and Resume shows Settings again, not Nano's home. Whether they run is
    // answered as nano_rescue.cpp's targetAlive answers it: uid 1000, no process of theirs looked for.
    Rig rig;
    rig.env.alive = nanoprocs::countsAsRunning(1000, false);
    rig.env.in.focus = nanofocus::FocusInputs();
    rig.env.in.focus.fgPkg = "com.android.settings";
    rig.env.in.overlayHome = true;
    rig.env.in.fgPublished = true;
    rig.env.in.appLaunched = true;
    rig.env.in.forced = true;
    rig.actions.suspendResult = CallResult::Refused;
    rig.actions.terminateResult = CallResult::Refused;
    rig.summon();
    ASSERT_TRUE(rig.core.shown());
    EXPECT_TRUE(rig.core.menu().context().focus.kind == nanofocus::FocusKind::App);
    EXPECT_TRUE(rig.rowShows(0, "Close App", true));
    rig.core.key(Key::A);
    rig.core.key(Key::Right);
    rig.core.key(Key::A);
    ASSERT_EQ(rig.actions.terminated.size(), 1u);
    EXPECT_TRUE(rig.actions.killedDirect.empty());
    EXPECT_TRUE(rig.core.shown());
    rig.core.key(Key::B);   // Resume
    EXPECT_FALSE(rig.core.shown());
    EXPECT_EQ(rig.actions.homeRaised, 0);
    EXPECT_EQ(rig.actions.overlayLowered, 1);
    EXPECT_FALSE(rig.actions.dropInput);
}

TEST(RescuePace, ControllerEventsDoNotMakeTheLoopLookAtTheSystem) {
    nanorescuecore::Pace pace;
    EXPECT_TRUE(pace.due(5000, false, false));   // the first look is at once
    int looks = 0;
    for (int64_t t = 5002; t <= 7000; t += 2) looks += pace.due(t, false, false);   // a stick in a game
    EXPECT_EQ(looks, 2);
    EXPECT_EQ(pace.waitMs(7400, false), 600);
    EXPECT_TRUE(pace.due(7400, false, true));    // a summon: at once
    EXPECT_EQ(pace.waitMs(7410, true), 40);
    EXPECT_FALSE(pace.due(7449, true, false));
    EXPECT_TRUE(pace.due(7450, true, false));
    EXPECT_EQ(pace.waitMs(9000, true), 0);       // late: no wait
}
