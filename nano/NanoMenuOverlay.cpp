/*
 * Copyright (C) 2026 GammaOS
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

// Overlay XMB: the power-hold in-game overlay.
//
// This file implements the show/hide lifecycle for the overlay instance of
// gammaos-nano (launched as `gammaos-nano --overlay`, see main.cpp). The
// overlay reuses the exact same PS3 XMB renderer as the home menu, but is
// presented on a TRANSLUCENT, SurfaceFlinger-background-blurred layer that
// sits above the running app. The app keeps running; SurfaceFlinger composites
// the blur of whatever is beneath the overlay layer, so we never capture the
// app's framebuffer (which is why this only works while SF + the app are up,
// i.e. Nano mode).
//
// Surface creation (translucent RGBA, hidden, very high Z) happens in
// NanoMenu::readyToRun()'s SF path, branched on mOverlayMode, through the overlay
// layer seam (platform/seams/OverlayLayer.h, CU-OVERLAY-SEAM), which also shows,
// hides and presents the layer for the code below. Here we:
//   - overlayInitLayer(): apply the background blur radius once and confirm the
//     layer starts hidden;
//   - overlayPoll(): every tick, read sys.gammaos.nano.show_overlay (set by
//     PhoneWindowManager on a power-hold) and raise/dismiss accordingly;
//   - overlayShow()/overlayHide(): flip layer visibility + grab/release the
//     evdev input devices so navigation drives the XMB (not the app) while up.

#define LOG_TAG "GammaOSNano"

#include <fcntl.h>
#include <malloc.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/sysinfo.h>
#include "NanoMenu.h"
#include "NanoAbxy.h"
#include "NanoTriggerKeys.h"
#include "NanoDisplayTargetSf.h"
#include "NanoDockState.h"
#include "NanoMenuPS3.h"      // ps3::layoutComputeNative for the boot warm-up
#include "NanoMenuPS3Bg.h"    // ps3bg::init for the boot warm-up
#include "NanoMenuDrm.h"      // the panel's turn and viewport, for the Quick Menu drawn unseen
#include "NanoMenuStrings.h"  // nanoGetLocale
#include "NanoMenuPS3Particles.h"   // the glitter, set up with the menu built ahead at the home
#include "NanoWaveRules.h"    // whether the home's Quick Menu shows the wave
#include "NanoSdMove.h"      // emuMoveRunning for the overlay launch check
#include "NanoMenuUtils.h"    // launch/QR path files (readPathFile, setQrRomPath)
#include "NanoJson.h"        // per-app orientation override persistence
#include "NanoOrientToken.h" // orienttoken::resolve: the shared token (parity item 20)
#include "NanoHotkeys.h"
#include "NanoDeviceKeys.h"
#include "NanoLaunch.h"       // shared launch-intent builder, shell quoting, package checks
#include "NanoLaunchCommit.h" // commitLaunch: the launch handshake's writes
#include "NanoOverlayPause.h"
#include "NanoOverlayRaise.h"
#include "NanoLowMem.h"        // MemAvailable, for the menu built behind the app
#include "NanoPowerHold.h"     // overlayAction: the power hold over a game (parity plan item 5)
#include "NanoPlatform.h"     // GamePause: the game's pause under the overlays
#include "NanoScreenChoice.h"
#include "NanoMoveApp.h"      // Move to Other Screen: system_server's task move
#include "NanoI18n.h"         // trDyn for the Switch Screen notice
#include "NanoCloseLabel.h"   // Close Game / Close App and its confirmation
#include "NanoFocus.h"        // who has focus when the overlay is raised
#include "NanoOskFiles.h"      // the keyboard bridge's files, in a folder nobody vouches for
#include "NanoRescueShm.h"    // the heartbeat nano-rescue watches
#include "NanoOskText.h"   // wipe: the typed text may be a password
#include "NanoPkgList.h"   // Keep Running in Background's list
#include "platform/seams/Apps.h"           // force-stops (CU-W40-C1)
#include "platform/seams/Keyboards.h"      // the input-method switches (CU-W40-C1)
#include "platform/seams/LaunchWatch.h"    // the launch guard's facts (CU-W40-C3)
#include "platform/seams/MenuFeed.h"       // the number of the summon a raise answers; a touch-only menu's chords
#include "platform/seams/OverlayLaunch.h"  // parity item 4: close/start over a game
#include "platform/seams/OverlayLayer.h"   // the overlay's layer: ready, show, hide, opacity
#include "platform/seams/Programs.h"       // why a program on the games drive did not start
#include "platform/seams/SecondScreen.h"   // Dual Screen from the platform where it lights the second screen

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#include <signal.h>
#include <dirent.h>
#include <unistd.h>
#include <ctype.h>
#include <fcntl.h>
#include <set>
#include <thread>
#include <optional>
#include <tuple>
#include <mutex>
#include <condition_variable>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>     // WIFEXITED: the task move's answer
#include <linux/input.h>

#include <cutils/properties.h>
#include <sys/system_properties.h>
// Exported by libc but declared only in the internal <sys/_system_properties.h> (PropEdge).
extern "C" uint32_t __system_property_serial(const prop_info* __pi);
#include <utils/Log.h>
#include <utils/SystemClock.h>
#include <utils/Timers.h>       // systemTime()

#include <ui/DisplayState.h>   // ui::DisplayState for overlayUpdateSurfaceSize
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <inttypes.h>
#include <ui/DisplayMode.h>
#include <gui/SurfaceControl.h>
#include <gui/LayerState.h>

namespace android {

// Defined in NanoMenuDrm.cpp. Forward-declared here (rather than pulling in
// NanoMenuDrm.h, which drags in the DRM/NEON blit machinery) so the overlay
// surface can be recreated at the same EGLConfig it was born with.
EGLConfig getEglConfig(const EGLDisplay& display, bool wantAlpha);
void nanoSetOverlayRenderRotation(int rot);

// Records the PIDs frozen by the overlay so they can always be thawed if the
// overlay dies (graceful stop, crash, or kill) - prevents a wedged device.
static const char* kOverlayFrozenMarker = "/data/local/tmp/.nano_overlay_frozen";
#define NANO_IME "com.gammaos.shadercontrol/.NanoImeService"

static void overlayThawFromMarker();
static void overlayTermHandler(int);
// Defined further down (next to the launch builders) but used earlier by
// overlayQuitToHome.
static std::string overlayShq(const std::string& s);
static int overlaySignalPackage(const char* pkg, int sig);
static bool overlayHasForegroundService(const std::string& pkg);

// The monotonic clock nano-rescue's heartbeat uses (ns).
static uint64_t overlayNowNs() { return (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC); }
// The heartbeat, for the SIGTERM handler: an overlay that ends up as the home must not leave the
// heartbeat saying so (nano-rescue would take it for the home still being up).
static std::atomic<nanorescue::OverlayHeartbeat*> sOverlayHb{nullptr};

// The wave loads (ps3bg::setLoadWatch): CPU and disk, also inside a frame's GPU section, where nano-rescue
// took a load of over 750 ms for a wedged GPU. The menu's look or a small set without the wave leaves the load
// to the screen that shows it, and that is a frame.
static void overlayWaveLoads(bool loading) {
    static std::optional<nanorescue::BuildScope> sBuild;   // render thread only
    if (loading) sBuild.emplace(sOverlayHb.load(), overlayNowNs);
    else sBuild.reset();
}

// Shared with the threads, so a process that ends under them does not matter.
struct NanoMenu::OverlayKeep {
    enum { kNone, kPrepared, kStopped, kRefused, kFits, kOver };
    menumemory::Keeper keeper;         // one thread at a time: the next starts once the last has answered
    std::atomic<bool> stop{false};     // the menu is asked for
    std::atomic<int> answer{kNone};
    std::atomic<long> lockedMb{0};
};

// A menu closed over an app: what the press thread asks.
static std::atomic<bool> sParkedOverApp{false};

// The menu's small set first and always kept (NanoOverlayRaise.h's Ahead); 0 goes back.
static bool overlaySmallSetOn() { return property_get_bool("persist.gammaos.nano.raise.small_set", true); }

void NanoMenu::overlayInitLayer() {
    ps3bg::setLoadWatch(overlayWaveLoads);
    // Crash/kill recovery: if a previous overlay instance died while an app was
    // frozen, thaw it now. Then install a SIGTERM/SIGINT handler so a graceful
    // `stop gammaos-nano-overlay` also thaws (init does not restart a stopped
    // service, so the handler is the only safety net there).
    overlayThawFromMarker();
    // The same for a game an earlier overlay paused another way (the pause activity in front, a
    // toggled RetroArch): the platform undoes what its record says.
    nanoplat::get().pause->recover();
    {
        struct sigaction sa = {};
        sa.sa_handler = overlayTermHandler;
        sigaction(SIGTERM, &sa, nullptr);
        sigaction(SIGINT, &sa, nullptr);
    }

    // The overlay is always the PS3 XMB layout. Force it on regardless of the
    // persist.gammaos.nano.ps3xmb home-mode flag so the overlay is always the
    // real XMB and never the legacy carousel / text menu.
    mPs3Xmb = true;
    mXmbMode = false;

    if (!nanoseam::overlaylayer::ready()) {
        // SurfaceFlinger may not have produced a usable surface control yet (the
        // service can start at boot_completed before SF is fully ready). Do NOT
        // mark the layer initialised so the threadLoop gate retries on the next
        // tick; cap the retries so a permanently-null control cannot hot-loop.
        if (++mOverlayInitTries <= 150) {     // ~5s at the 33ms idle tick
            return;
        }
        ALOGW("overlay: giving up SF surface control init after %d tries "
              "(mFlingerSurfaceControl=%p)", mOverlayInitTries,
              mFlingerSurfaceControl.get());
        mOverlayInited = true;   // stop retrying; overlay stays inert this run
        // It can never draw: nano-rescue takes every summon (PLAN.md section 4.3).
        overlayHeartbeatInit();
        if (mHb) nanorescue::setState(mHb, nanorescue::OverlayState::GpuUnavailable);
        return;
    }

    // TRANSLUCENT layer (no opaque flag, no background blur): the running app
    // shows through live and we paint an 80% dark scrim + the XMB chrome over it
    // (render()). No capture/blur/freeze, so the overlay appears instantly. Just
    // make sure we start hidden.
    nanoseam::overlaylayer::hide();
    mOverlayShown = false;
    mOverlayInited = true;   // only NOW, after the surface control is confirmed
    overlayHeartbeatInit();   // nano-rescue watches it from now on (PLAN.md section 4.2)
    // GammaOS Nano: DRM-home XOR overlay. Latch that the overlay has run THIS session,
    // now that its SF layer is confirmed up. The crash-respawn trigger in gammaos-nano.rc
    // is gated on this (sys.gammaos.nano.overlay_ran) so it only re-raises a crashed
    // overlay-home AFTER the overlay has genuinely come up once - it can never fire at
    // the cold-boot home (where the overlay has never started) and hot-loop the DRM home.
    property_set("sys.gammaos.nano.overlay_ran", "1");
    // The home selects Nano Keyboard at boot, but it exits when it starts an app, which can cut
    // that short, and a stay in Boot Android hands text entry back to Android's keyboard. The
    // overlay lives as long as the app: select it again here.
    selectNanoIme();

    ALOGI("overlay: layer initialised (translucent live-app + scrim), waiting on "
          "sys.gammaos.nano.show_overlay");

    // Warm up the PS3 XMB NOW, at boot, so the FIRST show is instant. The overlay
    // renders nothing while hidden, so otherwise the expensive one-time init runs on
    // the first show and costs seconds: initPs3Menu() compiles the glass-icon shader,
    // bakes the console-icon normal maps, builds the categories and scans ROMs/apps,
    // and loads the theme; ps3bg::init() compiles the wave shader and loads its
    // geometry + sequence assets. Call them directly here (idempotent: initPs3Menu
    // gates on mPs3MenuBuilt, ps3bg::init on its own ready flag) while the layer is
    // still hidden - no render, no eglSwapBuffers, no input grab - so it is invisible
    // and safe. The GL context is current on this render thread. The first real show
    // then finds mPs3MenuBuilt=true and skips the rebuild, so it pops up immediately.
    // With an app in front (the overlay is started by the app-launch hand-off with
    // app_launched=1) it warms only on a device with room (overlayRoomy, 3 GB or more),
    // whose park keeps what the warm-up builds. Skipping it there made the first Quick
    // Menu of every game wait for this build: 1.6 s from the button on the Cube (draft
    // 47), against about 50 ms for every raise after it. On the 1 GB RG DS the park drops
    // the working set again, so warming then only competes with the launching game for
    // CPU, disk and ~100 MB of GPU memory: it builds on the first raise instead. When the
    // overlay is (re)started as the home (show_overlay=1) it is about to draw, so warm.
    const bool appInFront = property_get_bool("sys.gammaos.nano.app_launched", false)
                            && !property_get_bool("sys.gammaos.nano.show_overlay", false);
    const bool warm = !appInFront || overlayRoomy();
    if (mOverlayMode && !mPs3MenuBuilt && !warm)
        ALOGI("overlay: app in front, skipping the XMB warm-up (%s)",
              nanoseam::overlaylayer::appBehind() == nanoseam::overlaylayer::AppBehind::NotAsked
                      ? "built on first raise" : "built behind the app");
    if (mOverlayMode && !mPs3MenuBuilt && warm) {
        ALOGI("overlay: warming PS3 XMB (menu + wave)%s for instant first show",
              appInFront ? " behind the app" : " at boot");
        // Seconds of CPU work with no frame: a summon meanwhile gets the build cap, not
        // the 800 ms (NanoGpuStall.h), as the first raise's build does.
        nanorescue::BuildScope build(mHb, overlayNowNs);
        mPs3Xmb = true;
        initPs3Menu();
        ps3::layoutComputeNative(mWidth, mHeight);
        lookWaveUpdate();
        if (!(appInFront && overlaySmallSetOn() && overlayNoWave())) ps3bg::init();
        // In-game overlay perf: FREEZE the offscreen-only wave (the glass-icon
        // refraction source; the dark scrim hides the wave itself). It is rendered
        // ONCE and reused every frame - the animation is imperceptible in the small
        // glass icons on the 90% scrim, so it is visually identical while removing
        // the entire per-frame wave cost. Overlay process only; the home XMB and any
        // visible (composited) wave always render live.
        ps3bg::setScrimWaveFreeze(true);
        ALOGI("overlay: warm-up complete (menu built, glass + wave shaders ready)");
    }
}

// Send sig to every process of this package. The PIDs come from ActivityManager
// via dumpsys (binder) rather than a /proc walk: gammaos-nano runs in init's
// bootstrap mount namespace where readdir("/proc") does not enumerate other
// processes even with the readproc group, so /proc-based discovery found
// nothing. kill() on a known PID still works (we run as root). ProcessRecord
// lines read "<pid>:<pkg>[:tag]/uXXX", so grep that exact shape to get every
// process (main + helpers) of the package. Returns the count signalled.
// Return the PIDs of every process of a package (main + helpers), parsed from the
// ActivityManager binder dump - a /proc walk does not enumerate other processes
// from nano's bootstrap mount namespace, dumpsys does. Anchored on "ProcessRecord{"
// so the LRU "<uid>:<pkg>" lines cannot be mistaken for pids.
static std::set<int> overlayGetPids(const char* pkg) {
    std::set<int> pids;
    if (!nanolaunch::isValidPackageName(pkg)) return pids;
    const size_t pkgLen = strlen(pkg);
    const std::string cmd = "dumpsys activity processes " + overlayShq(pkg) + " 2>/dev/null";
    FILE* f = popen(cmd.c_str(), "r");
    if (!f) { ALOGW("overlay: popen dumpsys failed"); return pids; }
    std::string out;
    char buf[4096];
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, r);
    pclose(f);
    size_t rp = 0;
    const std::string rec = "ProcessRecord{";
    while ((rp = out.find(rec, rp)) != std::string::npos) {
        size_t i = rp + rec.size();
        while (i < out.size() && out[i] != ' ' && out[i] != '}') i++;
        if (i < out.size() && out[i] == ' ') i++;
        size_t ds = i;
        while (i < out.size() && out[i] >= '0' && out[i] <= '9') i++;
        // The whole package, not a prefix of another one ("com.foo" must not match "com.foo.bar").
        const size_t pe = i + 1 + pkgLen;
        if (i > ds && i < out.size() && out[i] == ':' &&
            out.compare(i + 1, pkgLen, pkg) == 0 && pe < out.size() &&
            (out[pe] == '/' || out[pe] == ':')) {
            pids.insert(atoi(out.substr(ds, i - ds).c_str()));
        }
        rp += rec.size();
    }
    return pids;
}

// True while any process of the package is still alive. Uses kill(pid,0) on a
// previously captured pid set - reliable even after dumpsys drops the
// ProcessRecord (which happens seconds before the process actually dies).
static bool overlayAnyAlive(const std::set<int>& pids) {
    for (int pid : pids) if (pid > 1 && kill(pid, 0) == 0) return true;
    return false;
}

static int overlaySignalPackage(const char* pkg, int sig) {
    std::set<int> pids = overlayGetPids(pkg);
    // Persist the frozen PIDs to a marker file BEFORE sending SIGSTOP so a SIGTERM
    // handler (graceful `stop`) or a startup-recovery pass after a crash/kill can
    // always thaw the app - otherwise a crash in the tiny window between freezing
    // and recording would leave the foreground app SIGSTOP'd with no record and
    // the device looks frozen. Writing the marker for a pid we then fail to stop
    // is harmless (a redundant SIGCONT later).
    if (sig == SIGSTOP) {
        unlink(kOverlayFrozenMarker);   // made new: the shell can leave a link under this name
        int fd = open(kOverlayFrozenMarker, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) {
            for (int pid : pids) {
                char line[16];
                int len = snprintf(line, sizeof(line), "%d\n", pid);
                if (len > 0) (void)!write(fd, line, len);
            }
            close(fd);
        }
    }
    int n = 0;
    for (int pid : pids) {
        if (pid > 1 && kill(pid, sig) == 0) n++;
    }
    if (sig == SIGCONT) {
        unlink(kOverlayFrozenMarker);
    }
    ALOGI("overlay: %zu pid(s) for %s, signalled %d", pids.size(), pkg, n);
    return n;
}

// Thaw every process listed in the frozen marker file, then remove it. Used both as crash recovery
// on overlay startup and from the SIGTERM handler. A line is a pid the sigstop driver stopped
// (platform/firmware/GamePause.cpp), continued here. Apps frozen through thimsy_app_control need nothing here:
// system_server resumes them when this process dies. kill() and the file syscalls here are
// async-signal-safe.
static void overlayThawFromMarker() {
    int fd = open(kOverlayFrozenMarker, O_RDONLY);
    if (fd < 0) return;
    char buf[1024];
    ssize_t got = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (got > 0) {
        buf[got] = '\0';
        char* p = buf;
        while (*p) {
            int pid = 0;
            while (*p >= '0' && *p <= '9') { pid = pid * 10 + (*p - '0'); p++; }
            if (pid > 1) kill(pid, SIGCONT);
            while (*p && (*p < '0' || *p > '9')) p++;
        }
    }
    unlink(kOverlayFrozenMarker);
}

static void overlayTermHandler(int) {
    if (nanorescue::OverlayHeartbeat* hb = sOverlayHb.load(std::memory_order_relaxed)) nanorescue::writerGone(hb);
    overlayThawFromMarker();
    // A Resume position or a playlist changed just before is written first (Linux kills after a second).
    libraryfile::waitWritten(800);
    _exit(0);
}

std::string NanoMenu::overlayResolveForegroundPkg(bool* pauseActivity) {
    if (pauseActivity) *pauseActivity = false;
    // Resolve the top resumed package via ActivityManager (binder, works from
    // nano's restricted namespace). Returns a validated real 3rd-party-looking
    // package, or empty if there is nothing we should act on.
    // The whole component ("package/class") is read, so the pause activity can be told apart below.
    char comp[384] = {};
    FILE* f = popen("dumpsys activity activities 2>/dev/null | "
                    "grep -m1 ResumedActivity | "
                    "sed -nE 's#.* ([a-zA-Z0-9_.]+/[^ }]+).*#\\1#p'", "r");
    if (f) {
        if (fgets(comp, sizeof(comp), f)) {
            size_t n = strlen(comp);
            while (n > 0 && (comp[n-1] == '\n' || comp[n-1] == '\r' || comp[n-1] == ' '))
                comp[--n] = '\0';
        }
        pclose(f);
    }
    // ShaderControl's pause activity is never the app under the overlay (NanoOverlayPause.h): it is in
    // front while the game is paused, and still for a moment after a close while the platform's worker
    // finishes it, so a raise in that moment would otherwise pause, close or keep ShaderControl in the
    // game's place. As no app, overlayShow falls back to the launch's package.
    if (overlaypause::isPauseActivity(comp)) {
        if (pauseActivity) *pauseActivity = true;
        return std::string();
    }
    char pkg[256] = {};
    {
        const char* slash = strchr(comp, '/');
        const size_t n = slash ? static_cast<size_t>(slash - comp) : strlen(comp);
        if (n < sizeof(pkg)) memcpy(pkg, comp, n);
    }
    // Never target the system; require a real package name with a dot. Do NOT
    // filter the whole "gammaos" namespace: the overlay is a separate --overlay
    // instance of this cc_binary with no package identity, so it can never be a
    // ResumedActivity, while com.gammaos.* apps are real foreground apps that
    // MUST be recognized here (otherwise the launch handoff never sees them come
    // to the front and the overlay only clears via its 12s backstop, leaving the
    // app hidden behind the XMB). quickKillApps
    // keeps its own independent gammaos kill-protection, so nothing gammaos gets
    // force-stopped by dropping the substring here.
    if (pkg[0] == '\0' || strchr(pkg, '.') == nullptr ||
        strcmp(pkg, "android") == 0 ||
        strncmp(pkg, "com.android.systemui", 20) == 0) {
        return std::string();
    }
    return std::string(pkg);
}

void NanoMenu::overlayGameHold(unsigned reasons, bool on) {
    if (on) {
        // Who it pauses. The menu's reason: this raise's focus (NanoFocus.h), nano-144's suspend
        // target; nothing without an app or game in focus. The clock's: the app under the overlay (mOverlayPausedPkg, which falls back to the
        // launch's package). Letting go is always safe.
        std::string pkg = mOverlayPausedPkg;
        if (reasons & overlaypause::kReasonMenu) {
            pkg = mRaiseFocus.pkg;
            if (!mRaiseFocus.any() || pkg.empty()) reasons &= ~overlaypause::kReasonMenu;
        }
        if ((reasons & overlaypause::kReasonClock) && mOverlayPausedPkg.empty())
            reasons &= ~overlaypause::kReasonClock;
        if (reasons == 0) return;
        if (!mGameHold.paused()) mGameHoldPkg = pkg;
    }
    // This raise suspended its focus (nano-144's mRaiseSuspended): every menu hold, however
    // raised, so overlayPauseApp/overlaySuspendTarget see it (CU-SYNC54 review).
    if (on && (reasons & overlaypause::kReasonMenu)) mRaiseSuspended = true;
    const overlaypause::Op op = on ? mGameHold.add(reasons) : mGameHold.remove(reasons);
    switch (op) {
    case overlaypause::Op::kPause:
        ALOGI("overlay: pausing %s (reasons %#x)", mGameHoldPkg.c_str(), mGameHold.reasons());
        mGameLetRun = false;
        mGameHeldRetroArch = mGameHoldPkg.find("retroarch") != std::string::npos;
        nanoplat::get().pause->pause(mGameHoldPkg, mGameHold.reasons());
        break;
    case overlaypause::Op::kChange:
        // The same game, another set of reasons: Android pauses the menu's and the clock's differently
        // (the menu on the clock's layer freezes the app too; the clock's close finishes its activity).
        // After letRun the menu's reason stays in the set, but the firmware's worker does not freeze the
        // app again for it until a new raise (overlaypause::PauseWorker), as nano-144 forgot its suspend.
        ALOGI("overlay: the hold's reasons are now %#x", mGameHold.reasons());
        nanoplat::get().pause->pause(mGameHoldPkg, mGameHold.reasons());
        break;
    case overlaypause::Op::kResume: {
        mGameHeldRetroArch = false;
        overlaypause::Target t;
        t.pkg = mGameHoldPkg;
        // A main screen change still holds this game (its resume waits, or the hold is in
        // force): the menu's close does not thaw it early, whichever path closes the menu
        // (overlayPauseApp or overlayHide). The waiting resume is (re-)armed for this game.
        bool swapWaits = false;
        {
            std::lock_guard<std::mutex> lk(mSwapResumeMutex);
            swapWaits = t.valid() &&
                        ((mSwapResumePending && mSwapResumeTarget == t) ||
                         (mSwapTarget == t &&
                          nanoscreen::swapHeld(mSwapFroze, (long)uptimeMillis(),
                                               (long)mSwapHoldUntilMs.load())));
        }
        if (swapWaits) {
            ALOGI("overlay: %s stays suspended until the screens have settled", t.pkg.c_str());
            swapResumeLater(t);
        } else {
            ALOGI("overlay: resuming the game");
            if (t.valid()) nanoplat::get().pause->resumeTarget(t.pkg);
            else nanoplat::get().pause->resume();
        }
        break;
    }
    case overlaypause::Op::kNone:
    case overlaypause::Op::kAbandon:
        break;
    }
}

bool NanoMenu::overlayGameRelease() {
    mGameHeldRetroArch = false;
    return mGameHold.close() == overlaypause::Op::kAbandon;
}

void NanoMenu::overlayPauseStopping(overlaypause::Release r) {
    if (overlaypause::releaseStopsFirst(r)) nanoplat::get().pause->stopping();
}

overlaypause::Target NanoMenu::overlayHoldTarget() const {
    overlaypause::Target t;
    t.pkg = mGameHoldPkg;
    return t;
}

void NanoMenu::overlayPauseRelease(overlaypause::Release r, const overlaypause::Target& held) {
    nanoplat::GamePause& gp = *nanoplat::get().pause;
    switch (r) {
    case overlaypause::Release::kNone:
        break;
    case overlaypause::Release::kResume:
        // Only the game this hold held (a swap's waiting resume for another game stands).
        if (held.valid()) gp.resumeTarget(held.pkg);
        else gp.resume();
        break;
    case overlaypause::Release::kResumeKept:
        gp.resumeKept();
        break;
    case overlaypause::Release::kAbandonExitKey:
        gp.abandon(true);
        break;
    case overlaypause::Release::kAbandonAfterGone:
        gp.abandon(false);
        break;
    }
}

// nano-144's overlayPauseApp, through the GamePause hold (CU-SYNC54): pause asks for the menu's
// hold (overlayGameHold), again only when the first ask did not take (needsSuspend: the suspend
// froze nothing, Dolphin's binder busy, build 52, or failed); resume lets the hold go, unless a
// main screen change holds the game still, when the resume waits out that hold (swapResumeLater).
void NanoMenu::overlayPauseApp(bool pause) {
    if (pause) {
        if (!property_get_bool(overlaypause::kSettingKey, overlaypause::kSettingDefault)) return;
        if (!mRaiseFocus.any() || mRaiseFocus.pkg.empty()) return;
        if (!overlaypause::needsSuspend(mRaiseSuspended,
                                        mRaiseSuspended && overlaySwapSuspended(overlaySuspendTarget())))
            return;
        overlaypause::Target t;
        t.pkg = mRaiseFocus.pkg;
        // A resume still waiting out a main screen change is cancelled; if it was for another game
        // it is made at once, or that game would stay frozen with nothing left to resume it. One
        // step under the mutex swapRefreeze decides under (review 52, round 3).
        {
            std::lock_guard<std::mutex> lk(mSwapResumeMutex);
            if (swapResumeCancelLocked(&t)) mSwapFroze = true;
        }
        overlayGameHold(overlaypause::kReasonMenu, true);
        ALOGI("overlay: suspending %s%s", t.pkg.c_str(),
              mRaiseSuspended ? " (again: the first suspend did not take)" : "");
        mRaiseSuspended = true;
    } else {
        if (!mRaiseSuspended) return;
        const overlaypause::Target t = overlaySuspendTarget();
        // The main screen is changing under the game (dualcrash52): it stays suspended until the
        // screens have settled. Decided and the flag cleared under the mutex swapRefreeze decides
        // under (review52b).
        bool later;
        uint32_t gen = 0;
        {
            std::lock_guard<std::mutex> lk(mSwapResumeMutex);
            later = nanoscreen::swapHeld(mSwapFroze, (long)uptimeMillis(), (long)mSwapHoldUntilMs.load());
            mSwapFroze = false;
            if (later) gen = swapResumeArmLocked(t);
            else swapResumeCancelLocked(&t);
        }
        overlayForgetSuspend();
        if (later) swapResumeWait(t, gen);
        else overlayGameHold(overlaypause::kReasonMenu, false);
    }
}

// Whether t is held now: the GamePause worker's own read-back (held, or a suspend scheduled to
// be tried again), or a main-screen-change resume still waiting out its hold for t (the worker
// holds it until that resume is queued). Not the menu's reckoning: a stale mSwapFroze or a hold
// the worker let run no longer counts (SYNC54 slice 5, nano-144 asked its client's queue).
bool NanoMenu::overlaySwapSuspended(const overlaypause::Target& t) {
    if (!t.valid()) return false;
    if (mSwapResumePending && mSwapResumeTarget == t) return true;
    return nanoplat::get().pause->held(t.pkg);
}

// The game is suspended before the main screen is asked to change (the Quick Menu over it is touch-only
// on the second screen and leaves it running): the swap gives display 0 another screen under it, and a
// game that is drawing when its size changes may crash (PPSSPP did). A game a menu suspended already
// stays so. With the overlay's suspend switched off (persist.gammaos.nano.overlay.pause=0) nothing is
// suspended and the swap runs as it did. The game held is remembered (mSwapTarget): the swap's answer sets
// when it runs again and when it is held again before the swap back (swapRefreeze).
void NanoMenu::swapFreezeGame() {
    swapDisarmRefreeze();
    mSwapFroze = false;
    mSwapHoldUntilMs.store(0);
    {
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        mSwapTarget = overlaypause::Target();
    }
    if (!mOverlayMode || mOverlayWallpaper || !mRaiseFocus.any()) return;
    overlayPauseApp(true);
    if (!mRaiseSuspended) return;
    mSwapFroze = true;
    mSwapHoldUntilMs.store((int64_t)uptimeMillis() + nanoscreen::kSwapHoldMaxMs);
    {
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        mSwapTarget = overlaySuspendTarget();
    }
    ALOGI("main screen: %s is held still while the screens change", mRaiseFocus.pkg.c_str());
}

// The game this swap held is gone (Close Game, it ended): nothing is held again for it, the refreeze
// timer is taken back, and a resume still waiting for it has no hold to wait for.
void NanoMenu::swapForgetTarget() {
    swapDisarmRefreeze();
    {
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        mSwapTarget = overlaypause::Target();
    }
    mSwapFroze = false;
    mSwapHoldUntilMs.store(0);
}

// system_server says the held game's task has ended while another app is in front (the properties
// overlayFocusTick reads; fg_pkg naming the game itself, or nothing, is never "gone").
bool NanoMenu::swapTargetGone(const overlaypause::Target& t) {
    if (t.pkg.empty()) return false;
    const std::string fg = android::base::GetProperty("sys.gammaos.gamepad.fg_pkg", "");
    if (fg.empty() || fg == t.pkg) return false;
    return android::base::GetProperty("sys.gammaos.gamepad.fg_prev_gone", "") == t.pkg;
}

// The swap was refused or never asked: the game runs again at once, unless the menu that is up is the
// kind that pauses a game (the single screen one), which then owns the pause as before. Nothing swaps
// back, so nothing is held again.
void NanoMenu::swapRefused() {
    swapDisarmRefreeze();
    {
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        mSwapTarget = overlaypause::Target();
    }
    mSwapHoldUntilMs.store(0);
    if (!mSwapFroze) return;
    mSwapFroze = false;
    if (nanoscreen::resumeWhenHoldEnds(mOverlayShown, mDualTouchOnly)) overlayPauseApp(false);
}

// The overlay came down (or the pause ended) while the game is held: it is resumed once the hold has
// ended. A worker waits it out (the hold is moved on by the answers meanwhile); a new suspend or resume
// for the game, which bumps mSwapResumeGen, cancels it.
void NanoMenu::swapResumeLater(const overlaypause::Target& t) {
    uint32_t gen;
    {
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        gen = swapResumeArmLocked(t);
    }
    swapResumeWait(t, gen);
}

// With mSwapResumeMutex held: t's resume is the one waiting now (a new generation). A resume still waiting for
// another game is made at once, as this one takes its place: nothing else would wake it (review52b). Its
// resume is queued under the mutex, as the worker's own (the queue's lock comes after this one).
uint32_t NanoMenu::swapResumeArmLocked(const overlaypause::Target& t) {
    const uint32_t gen = mSwapResumeGen.fetch_add(1) + 1;
    if (mSwapResumePending && !(mSwapResumeTarget == t)) {
        nanoplat::get().pause->resumeTarget(mSwapResumeTarget.pkg);
        ALOGI("main screen: %s runs again (another app waits for the screens now)", mSwapResumeTarget.pkg.c_str());
    }
    mSwapResumeTarget = t;
    mSwapResumePending = true;
    return gen;
}

// The worker for the resume armed as gen: it waits out the hold and resumes t, unless a newer suspend or
// resume took its generation.
void NanoMenu::swapResumeWait(const overlaypause::Target& t, uint32_t gen) {
    ALOGI("main screen: %s stays suspended until the screens have settled", t.pkg.c_str());
    std::thread([this, t, gen] {
        nanoThreadNormalPriority();
        for (;;) {
            const int64_t left = mSwapHoldUntilMs.load() - (int64_t)uptimeMillis();
            if (left > 0) {
                usleep((useconds_t)(left < 200 ? left : 200) * 1000);
                if (mSwapResumeGen.load() != gen) return;
                continue;
            }
            // The hold is read again under the mutex, and the resume is queued under it: a refreeze (which
            // moves the hold under the same mutex) lands either before it, and the wait goes on, or after,
            // and it sees the game running (its resume is queued) and suspends it again (hold52).
            std::lock_guard<std::mutex> lk(mSwapResumeMutex);
            if (mSwapResumeGen.load() != gen) return;
            if (mSwapHoldUntilMs.load() > (int64_t)uptimeMillis()) continue;
            mSwapResumePending = false;
            nanoplat::get().pause->resumeTarget(t.pkg);
            break;
        }
        swapLogSettleTiming(t.pkg, true);   // from this waiting thread
    }).detach();
}

// Timing for the settle-limit test (TODO.md check 17), wherever a hold on the game ends: the waiting resume
// (the overlay came down), mainScreenTick with the Quick Menu or the prompt up (runs: the game runs again;
// else a menu that pauses the game keeps it paused, and only the hold's end is timed). Relative to
// system_server's answer of this swap, with when display 0's logical size last changed. Any thread (atomics).
void NanoMenu::swapLogSettleTiming(const std::string& pkg, bool runs) {
    const long nowMs = (long)uptimeMillis(), answerMs = mSwapTryDoneMs.load(), sizeMs = mDisplaySizeChangedMs.load();
    const long askedMs = mSwapAskedMs.load();
    if (answerMs <= 0 || answerMs < askedMs) {   // no answer for this swap (refused, or an earlier swap's)
        if (runs) ALOGI("main screen: %s runs again", pkg.c_str());
        return;
    }
    if (runs)
        ALOGI("main screen: %s runs again, %ld ms after the answer (settle wait %ld ms)", pkg.c_str(), nowMs - answerMs,
              mSwapSettleMs.load());
    else
        ALOGI("main screen: the hold on %s ended %ld ms after the answer (settle wait %ld ms); the menu keeps it paused",
              pkg.c_str(), nowMs - answerMs, mSwapSettleMs.load());
    // Relative to the answer; negative when the size changed before the answer.
    if (sizeMs > 0 && sizeMs >= askedMs)
        ALOGI("main screen: display 0 settled %ld ms after the answer (negative: before it)", sizeMs - answerMs);
    else
        ALOGI("main screen: display 0's size change was not seen (the overlay was not drawing, or no change)");
}

// A new suspend or resume cancels a resume waiting out the hold. When that resume was for a game other
// than the one now being suspended or resumed (keep = its target), nothing else would wake it: it runs again
// now (review52b: also on a resume, the pausing menu over another app closing). True when the cancelled resume
// was for keep itself (that game is still held for the main screen change).
bool NanoMenu::swapResumeCancel(const overlaypause::Target* keep) {
    std::lock_guard<std::mutex> lk(mSwapResumeMutex);
    return swapResumeCancelLocked(keep);
}

// swapResumeCancel with mSwapResumeMutex held (the wake is queued under it, as the worker's resume is).
bool NanoMenu::swapResumeCancelLocked(const overlaypause::Target* keep) {
    bool same = false;
    mSwapResumeGen.fetch_add(1);
    if (mSwapResumePending) {
        mSwapResumePending = false;
        if (keep && !(*keep == mSwapResumeTarget)) {
            nanoplat::get().pause->resumeTarget(mSwapResumeTarget.pkg);
            ALOGI("main screen: %s runs again (another app is suspended or resumed now)", mSwapResumeTarget.pkg.c_str());
        } else if (keep) {
            same = true;
        }
    }
    return same;
}

// The game is held still again, or longer, until holdUntilMs: before the screens swap back under it (Nano's
// own revert, the end of the trial in system_server, the trial ending elsewhere) and, as at the first
// freeze, never for good. Callable from any thread (the refreeze timer's, the render thread's). The game
// held for this swap (mSwapTarget) is in one of three states, and each ends as a first freeze would:
//  - held already (suspended for the swap, or its resume waits out the hold): only the hold moves, which
//    the tick (overlay up) and the waiting resume (overlay down) both read;
//  - suspended by a menu that pauses it (the single screen Quick Menu): it is not suspended a second
//    time, it is only marked held (mSwapFroze), so that menu's close waits for the hold;
//  - running (settled, with the overlay down or a touch-only menu up): suspended again, and its resume
//    waits out the hold in swapResumeLater, which needs no render loop, but only while a swap back may
//    still come (swapSuspendWanted: before the prompt's end and kSwapAfterRevertMs after it); later the
//    game is left running and forgotten.
// False: no game was held for this swap (the home, a game Nano cannot suspend, a refused swap, a late call).
bool NanoMenu::swapRefreeze(long holdUntilMs, const char* why) {
    overlaypause::Target t;
    {
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        if (!mSwapTarget.valid()) return false;
        t = mSwapTarget;
    }
    // The game has run since the swap settled: it may have ended, and another may have taken its place
    // (not the game this swap held): nothing is suspended for it then, and the swap is not held for it.
    if (swapTargetGone(t)) {
        ALOGI("main screen: %s is no longer the app in front, not held again (%s)", t.pkg.c_str(), why);
        swapForgetTarget();
        return false;
    }
    // An app in front of it (a dialog, a picker, the PSP clock's pause activity) may leave it visible and
    // drawing: it is held as before (review52b round 2). Behind an opaque app it is held too; its resume is
    // never lost: a resume or suspend of another app wakes it (swapResumeCancelLocked, swapResumeArmLocked).
    bool held, forget = false, armed = false;
    uint32_t gen = 0;
    {
        // mSwapFroze counts only while the game really is suspended: a menu action that resumed it
        // (overlayEnsureAppRunning) leaves a stale flag. The hold moves, and the game is marked held or
        // suspended again, under the mutex the waiting resume and the overlay's resume decide under
        // (swapResumeLater, overlayPauseApp): neither can resume it between this look and the hold.
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        if (!mSwapTarget.valid()) return false;
        const bool suspendedNow = overlaySwapSuspended(t);
        held = mSwapResumePending || (mSwapFroze && suspendedNow);
        mSwapHoldUntilMs.store((int64_t)holdUntilMs);
        if (!held && suspendedNow) {
            mSwapFroze = true;   // a menu has it suspended already: not again, only held when that menu closes
        } else if (!held) {
            // A running game is frozen only for a swap back that may still come: a late answer (a revert, or
            // the trial found ended elsewhere when the overlay is raised long after it) finds the swap over.
            if (!nanoscreen::swapSuspendWanted((long)uptimeMillis(), (long)mSwapRevertHoldMs.load())) {
                forget = true;
            } else {
                nanoplat::get().pause->pause(t.pkg, overlaypause::kReasonMenu);
                gen = swapResumeArmLocked(t);   // as swapResumeLater(t), its worker started below
                armed = true;
            }
        }
    }
    if (held) {
        ALOGI("main screen: %s stays held still (%s)", t.pkg.c_str(), why);
        return true;
    }
    if (forget) {
        ALOGI("main screen: %s is not held again, no swap back is pending (%s)", t.pkg.c_str(), why);
        swapForgetTarget();
        return false;
    }
    if (armed) swapResumeWait(t, gen);
    ALOGI("main screen: %s is held still before the screens change back (%s)", t.pkg.c_str(), why);
    return true;
}

// At atMs (uptime ms, from the swap's answer) the game is held still again for the swap back, whichever
// state the overlay is in: a thread that waits for it, as swapResumeLater's does, because nothing draws
// while the Quick Menu is closed. An answer that makes it needless (Keep, a revert that held the game
// already, a refused swap, the next swap) takes the time back to 0; arming again moves it.
void NanoMenu::swapArmRefreeze(long atMs) {
    if (atMs <= 0) {
        swapDisarmRefreeze();
        return;
    }
    mSwapRefreezeAtMs.store((int64_t)atMs);
    std::thread([this, atMs] {
        nanoThreadNormalPriority();
        for (;;) {
            if (mSwapRefreezeAtMs.load() != (int64_t)atMs) return;   // answered, disarmed or armed again
            const int64_t left = (int64_t)atMs - (int64_t)uptimeMillis();
            if (left <= 0) break;
            usleep((useconds_t)(left < 100 ? left : 100) * 1000);
        }
        int64_t armed = atMs;
        if (!mSwapRefreezeAtMs.compare_exchange_strong(armed, 0)) return;   // once, and not after an answer
        swapRefreeze((long)mSwapRevertHoldMs.load(), "the countdown is about to end");
    }).detach();
}

// The answers move the hold while the game is suspended for the swap (mSwapFroze), and also while its
// resume already waits out the hold in swapResumeLater (the menu came down, or a touch-only re-raise
// that suspends nothing is up): there mSwapFroze is already false.
bool NanoMenu::swapHoldInForce() {
    std::lock_guard<std::mutex> lk(mSwapResumeMutex);
    return mSwapFroze || mSwapResumePending;
}

// Before anything the game must run for while the menu holds it (its Esc save and quit, a power-off, a
// save for Quick Resume, laying itself out for an orientation or a screen move, Kill All's force-stop,
// which nano-144 thaws first; PLAN.md section 1.4, overlaypause::needFor): the platform lets it run and
// waits (the firmware thaws an appctl freeze and waits for system_server's answer). Once per hold; the
// hold itself stays for the menu's close or the exit's release.
bool NanoMenu::overlayLetGameRun(int timeoutMs) {
    if (!mGameHold.holds(overlaypause::kReasonMenu) || mGameLetRun) return true;
    mGameLetRun = true;
    const bool ok = nanoplat::get().pause->letRun(timeoutMs);
    ALOGI("overlay: let %s run before acting on it%s", mGameHoldPkg.c_str(),
          ok ? "" : " (no reply in time)");
    return ok;
}

void NanoMenu::writeDropInput(bool drop) {
    property_set("sys.gammaos.nano.drop_input", drop ? "1" : "0");
}

// The menu's hold taken again after overlayLetGameRun let the game run for something that did not
// happen (a move the framework refused, review48): the menu's reason leaves and comes back, so the
// platform pauses the game again (the firmware's worker forgets a hold it let run once the reason
// leaves; overlaypause::PauseWorker). nano-144's overlayPauseApp(true). Render thread.
void NanoMenu::overlayGameHoldAgain() {
    if (!mGameHold.holds(overlaypause::kReasonMenu) || !mGameLetRun) return;
    overlayGameHold(overlaypause::kReasonMenu, false);
    mGameLetRun = false;
    overlayGameHold(overlaypause::kReasonMenu, true);
}

// Dual Screen with a game (or app) on the main screen and the second screen able to show Nano's UI:
// the case where the user's menus go touch-only on the second screen (NanoOverlayPause.h
// raiseTreatment). The UI must really be headed for the panel (panelUiRaw: not a pop-up or the
// keyboard alone, which stay on the main screen), or no touch could reach it. The app on the main
// screen is the one under the overlay that is not the second screen's own (a Brave on the panel can
// hold focus while the game runs on the monitor).
bool NanoMenu::dualGameOnMain() const {
    if (!dualGameBehind()) return false;
    // With the monitor as the second screen (the built-in screen is the main screen, swaproles49) the
    // touchscreen is the game's, not the menu's: the menu is touch-only only when a mouse can operate it.
    if (secondIsMonitor()) return monitorMenuPlace() == nanoroles::MenuPlace::SecondTouchOnly;
    // With Touch Input Off Nano drops the touchscreen, so a touch-only menu could not be operated at all:
    // not touch-only then (owner rule R1). Read fresh: the raise is rare, and the setting may not be read yet.
    // The same on a handheld without a touchscreen (the RG ARC-S).
    return touchscreenPresent() && android::base::GetBoolProperty("persist.gammaos.nano.touch_input", true);
}

// Whether the handheld has a touchscreen (the platform's answer, which cannot change: asked once).
bool NanoMenu::touchscreenPresent() const {
    if (mTouchscreenPresent < 0) mTouchscreenPresent = nanoplat::get().input->hasTouchscreen() ? 1 : 0;
    return mTouchscreenPresent == 1;
}

// A game (or app) is on the main screen under the overlay, and the second screen can show Nano's UI
// for it: what dualGameOnMain and secondPadMenu share.
bool NanoMenu::dualGameBehind() const {
    if (!mOverlayMode || mOverlayWallpaper || !mDualPanel) return false;
    if (mSecondaryEglSurfaces.empty() || mSecondaryCreatedSize.empty()) return false;
    // A pop-up alone stays on the main screen with the controller, unless it goes to the second screen
    // (mPromptToSecond: not the main screen's app's own request).
    if (((mPromptStandalone || mPromptRaise) && !mPromptToSecond) || mOskOverApp || mPspClockStandalone)
        return false;
    // The photo picker counts, though it is never mOverlayPausedPkg (NanoFocus.h storageUi).
    return gameOnMonitor() || mRaiseFocus.storageUi ||
           (!mOverlayPausedPkg.empty() && mOverlayPausedPkg != mPanelApp);
}

// The monitor is the second screen and has no mouse: a menu over a game on it with the controller, the game
// running. Never true now: kMenuPlaceWithoutPointer is MainSingle (owner, swaproles-2), so with no mouse the
// menu is the single screen one on the main screen and the game pauses. Kept (unreachable) with its users.
bool NanoMenu::secondPadMenu() const {
    return secondIsMonitor() && monitorMenuPlace() == nanoroles::MenuPlace::SecondPad && dualGameBehind();
}

// Whether a mouse is connected (any input device with a relative X and Y and a left button, gammapad's
// virtual devices aside), looked at
// once a second at most, and only while the monitor is the second screen: nothing per frame otherwise.
// The monitor has no touchscreen, so this decides whether it can be operated at all.
bool NanoMenu::pointerPresent() const {
    const int64_t now = uptimeMillis();
    if (now - mPointerCheckMs < 1000) return mPointerPresent;
    mPointerCheckMs = now;
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    bool found = false;
    for (int fd : mInputFds) {
        if (fd < 0) continue;
        const auto nm = mInputFdNames.find(fd);
        if (nm != mInputFdNames.end() && nm->second == "virtual_gamepad") continue;
        // gammapad's own uinput devices (phys "gammapad-..."): its Thimsy Virtual Mouse is made the first
        // time a browser is in front and stays; nothing moves it while a menu is up, so it is no mouse.
        char phys[64] = {0};
        // thimsy-padd's (phys "thimsy-padd/..."), made for Mouse Mode and the browser on Linux, the same.
        if (ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys) >= 0 &&
            (strncmp(phys, "gammapad-", 9) == 0 || strncmp(phys, "thimsy-padd/", 12) == 0)) continue;
        unsigned long rel[(REL_CNT + kBits - 1) / kBits] = {};
        unsigned long key[(KEY_CNT + kBits - 1) / kBits] = {};
        if (ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel)), rel) < 0 || ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key)), key) < 0)
            continue;
        auto has = [&](const unsigned long* bits, int b) { return ((bits[b / kBits] >> (b % kBits)) & 1UL) != 0; };
        // A pad, remote or gyro device that also has the gamepad buttons is not a mouse, even with relative axes.
        if (has(rel, REL_X) && has(rel, REL_Y) && has(key, BTN_LEFT) && !has(key, BTN_GAMEPAD)) { found = true; break; }
    }
    if (found != mPointerPresent) ALOGI("input: a mouse is %s", found ? "connected" : "gone");
    mPointerPresent = found;
    return found;
}

// The second screen's display id. The built-in panel's is its layer stack; the monitor, as the second
// screen, is the one system_server names (sys.gammaos.display.second).
int NanoMenu::secondDisplayId() const {
    if (secondIsMonitor()) {
        const int d = property_get_int32("sys.gammaos.display.second", -1);
        if (d > 0) return d;
    }
    if (mSecondaryAppliedLayerStacks.empty() || mSecondaryAppliedLayerStacks[0] == ui::INVALID_LAYER_STACK.id)
        return -1;
    return (int)mSecondaryAppliedLayerStacks[0];
}

// Dual Screen: whether pop-up REQ goes to the second screen, for touch, without the controller (owner,
// 2026-12-08). Every pop-up does but one the app on the main screen asked for itself (its package is
// the main screen's foreground app, sys.gammaos.gamepad.fg_pkg, which system_server keeps for the main
// screen in Dual Screen: GammaosInputMode.foregroundDisplay); the system's (adb, Battery Saver) and
// any other app's do. With Touch Input Off, or no touchscreen, nothing could answer it there: the main
// screen then.
bool NanoMenu::promptToSecond(const nanoprompt::Request& req) const {
    if (!mOverlayMode || !mDualPanel) return false;
    // A monitor takes no pop-up: it stays on the main screen, with the controller and the touchscreen.
    if (!nanoroles::promptOnSecond(secondIsMonitor(), true)) return false;
    if (!touchscreenPresent() || !android::base::GetBoolProperty("persist.gammaos.nano.touch_input", true)) return false;
    if (req.appPkg.empty()) return true;
    return req.appPkg != android::base::GetProperty("sys.gammaos.gamepad.fg_pkg", "");
}

// What is up over a game for the one-overlay rule (single53, NanoOverlayGate.h). The menus count only
// while Nano's menu is drawn on the layer (a layer raised for a pop-up or the map alone keeps the last
// raise's menu state, not shown). The Applications grid's own search keyboard is part of Applications.
nanogate::State NanoMenu::overlayGateState() const {
    nanogate::State s;
    s.overGame = mOverlayMode && mOverlayShown && !mOverlayWallpaper;
    s.buttonMap = bmapActive();
    s.prompt = mPromptUp;
    s.keyboard = mOskActive && !mAppGridOskOpen;
    s.menuShown = mPs3Xmb && !mOverlayXmbDeferred;
    s.applications = s.menuShown && mAppsSummoned && applicationsViewOpen();
    s.quickMenu = s.menuShown && quickMenuOpen();
    return s;
}

nanogate::Verdict NanoMenu::overlayGate(nanogate::Chord chord) const {
    const nanogate::State s = overlayGateState();
    const nanogate::Verdict v = nanogate::gate(s, chord);
    if (v == nanogate::Verdict::Swallow) {
        ALOGI("overlay: %s chord ignored: %s is up (one overlay at a time, close it first)",
              nanogate::chordName(chord), nanogate::upName(nanogate::current(s)));
    }
    return v;
}

// A menu the user summoned is up on a layer that was already raised (for a pop-up or the PSP clock): it
// decides the app's input and suspend as a fresh raise for it does (overlayShow).
void NanoMenu::overlayMenuRaised(overlaypause::RaiseKind kind) {
    mRaiseKind = kind;
    const bool secondPad = secondPadMenu();
    mSecondPadRaise = secondPad;
    if (secondPad) mTouchOnlySinceMs = uptimeMillis();   // the pad menu's "UI not there" timeout starts now
    const overlaypause::Treatment treat =
            overlaypause::raiseTreatment(kind, mRaiseFocus.shownKind(), dualGameOnMain(), true, secondPad);
    if (!treat.readPad) {
        if (!mDualTouchOnly) mTouchOnlySinceMs = uptimeMillis();
        mDualTouchOnly = true;
        property_set("sys.gammaos.nano.drop_input", "0");   // the pop-up's raise dropped it: the game has the pad back
        panelTouchSync();
        ALOGI("overlay: Dual Screen over a game: touch-only, the game keeps running and the controller");
        return;
    }
    // A menu that needs the pad (the controller view) over a touch-only one: Nano takes the pad back.
    if (mDualTouchOnly) property_set("sys.gammaos.nano.drop_input", "1");
    mDualTouchOnly = false;
    panelTouchSync();
    // The game's hold (OA-69 Q4, OA-71): by the setting, and never at the wallpaper (raiseHolds).
    if (treat.freeze && overlaypause::raiseHolds(property_get_bool(overlaypause::kSettingKey, overlaypause::kSettingDefault),
                                                 mOverlayWallpaper, kind, mRaiseFocus.kind))
        overlayGameHold(overlaypause::kReasonMenu, true);
}

// Looked at every frame (booleans only). A touch-only menu lasts only while the second screen can show
// it and a game is behind it: the second screen's surfaces gone, the overlay turned into the home (the
// game closed or moved), or the UI still not on the panel a moment after the raise, and Nano takes the
// controller as it does on a single screen (drop_input, the suspend for this raise's kind), so the
// Quick Menu is never left where only a touch that cannot reach it would operate it (owner rule R1).
void NanoMenu::overlayTouchOnlyReconcile() {
    panelTouchSync();   // the panel's touch hold follows the flag and the UI (a no-op when unchanged)
    // A pad menu on the monitor (the game running behind it) ends when the monitor cannot show it any
    // more: the menu is then a single screen one on the main screen and the game pauses.
    if (mSecondPadRaise && mOverlayShown && !mDualTouchOnly) {
        if (nanoroles::secondPadMenuEnds(secondIsMonitor(),
                                         mDualPanel && !mSecondaryEglSurfaces.empty() && !mSecondaryCreatedSize.empty(),
                                         !mOverlayWallpaper, mUiOnPanel,
                                         (long long)(uptimeMillis() - mTouchOnlySinceMs))) {
            mSecondPadRaise = false;
            ALOGI("overlay: the menu on the monitor ends (monitor gone, game gone or UI not there): single screen menu");
            property_set("sys.gammaos.nano.drop_input", "1");
            if (overlaypause::raiseHolds(property_get_bool(overlaypause::kSettingKey, overlaypause::kSettingDefault),
                                         mOverlayWallpaper, mRaiseKind, mRaiseFocus.kind))
                overlayGameHold(overlaypause::kReasonMenu, true);
        }
        return;
    }
    if (!mDualTouchOnly) {
        mSecondWaitSinceMs = 0;
        return;
    }
    if (!mOverlayShown) {   // overlayHide clears it; a raise that never showed
        mDualTouchOnly = false;
        mSecondWaitSinceMs = 0;
        panelTouchSync();
        return;
    }
    // Touch Input turned Off while the menu is up: touch no longer reaches it, so the pad comes back.
    // The monitor takes touch-only only with a mouse, which can be unplugged meanwhile (swaproles49); after a
    // swap the second screen can be the panel of a handheld without a touchscreen.
    const bool surfaceGone = !mDualPanel || mSecondaryEglSurfaces.empty() || mSecondaryCreatedSize.empty();
    const bool inputGone = (secondIsMonitor() ? !pointerPresent() : mTouchInputOff == 1 || !touchscreenPresent());
    const bool panelGone = surfaceGone || inputGone;
    const bool noUiOnPanel = !mUiOnPanel && uptimeMillis() - mTouchOnlySinceMs > 1500;
    if (!mOverlayWallpaper && !panelGone && !noUiOnPanel) {
        if (mSecondWaitSinceMs != 0) ALOGI("overlay: the second screen is back after the swap: still touch-only");
        mSecondWaitSinceMs = 0;
        return;
    }
    // A main screen swap (or Nano's revert) in flight or just answered: the second screen changes (panel and
    // monitor exchange roles) and is missing for a moment, or the UI is not on the new one yet. The menu waits
    // for it while the screens swap (nanoscreen::touchOnlyWaitsForSecond, bounded), instead of taking the controller
    // and pausing the game (review52b). Not for a lost input (Touch Input Off, no mouse for the monitor) or
    // the game gone: those end it at once, as before.
    if (!mOverlayWallpaper && !inputGone) {
        const long nowMs = (long)uptimeMillis();
        // Bounds fixed per call (a revert's swap back can be put off to its mode watch), not the settle wait.
        const bool swapping = nanoscreen::screensSwapping(mainCallSwaps(), nowMs, mScreensSwapDoneMs, mScreensSwapWasRevert);
        if (mSecondWaitSinceMs == 0 && swapping) {
            mSecondWaitSinceMs = nowMs;
            ALOGI("overlay: the screens are swapping: touch-only waits for the second screen (%s)",
                  panelGone ? "second screen gone" : "UI not on the second screen");
        }
        if (nanoscreen::touchOnlyWaitsForSecond(nowMs, (long)mSecondWaitSinceMs, swapping)) return;
    }
    mSecondWaitSinceMs = 0;
    mDualTouchOnly = false;
    mPromptToSecond = false;   // a pop-up up now is answered with the pad on the main screen
    panelTouchSync();
    ALOGI("overlay: touch-only ends (%s): Nano takes the controller",
          mOverlayWallpaper ? "no game behind it" : panelGone ? "second screen gone" : "UI not on the second screen");
    // Not while the game quit from this menu still saves on its Esc: the quit takes the pad once it has gone.
    mEscGate.take();
    // With no mouse any more the menu is the single screen one (swaproles-2): it moves back to the main
    // screen and the game pauses. Only a place that still keeps it on the monitor (SecondPad, not used
    // now) would leave the game running.
    const bool menuOnMonitor = secondIsMonitor() && mUiOnPanel && monitorMenuPlace() != nanoroles::MenuPlace::MainSingle;
    mSecondPadRaise = menuOnMonitor;
    if (menuOnMonitor) mTouchOnlySinceMs = uptimeMillis();
    if (!menuOnMonitor &&
        overlaypause::raiseHolds(property_get_bool(overlaypause::kSettingKey, overlaypause::kSettingDefault),
                                 mOverlayWallpaper, mRaiseKind, mRaiseFocus.kind))
        overlayGameHold(overlaypause::kReasonMenu, true);
}

// A touch-only menu over a game that belongs on the second screen but is off it while the screens swap
// (review52b): uiToPanel(false) put it on the main screen's layer for the moment. Nothing of it shows there
// (the layer's show waits, render), the holds on the second screen's touch and the mouse stay (panelTouchSync),
// Nano reads no mouse for it (the input loop) and the game's hold does not end into it (mainScreenTick), so
// neither a click nor the game's run goes to a menu the user cannot see. As long as the screens swap
// (nanoscreen::screensSwapping), or until overlayTouchOnlyReconcile ends touch-only.
bool NanoMenu::touchOnlySecondPending() const {
    if (!mOverlayMode || !mOverlayShown || !mDualTouchOnly || mOverlayWallpaper || mUiOnPanel) return false;
    if (!nanoscreen::screensSwapping(mainCallSwaps(), (long)uptimeMillis(), mScreensSwapDoneMs, mScreensSwapWasRevert))
        return false;
    return panelUiRaw(nullptr);
}

// What this raise suspended (empty when nothing).
overlaypause::Target NanoMenu::overlaySuspendTarget() const {
    overlaypause::Target t;
    if (!mRaiseSuspended) return t;
    t.pkg = mRaiseFocus.pkg;
    return t;
}

// The raise's suspension ended (resumed, or the app closed): forget it.
void NanoMenu::overlayForgetSuspend() { mRaiseSuspended = false; }

// Before anything the app must run for (its ESC save-and-quit, a save for Quick Resume, laying itself
// out for an orientation or a screen move, PLAN.md section 1.4): resume it and wait for the reply.
bool NanoMenu::overlayEnsureAppRunning(int timeoutMs) {
    if (!mRaiseSuspended) {
        // A resume still waiting out a main screen change (swapResumeLater) leaves the game frozen with
        // nothing of this raise's suspended: it is taken over and made now, for the game that worker
        // would have resumed anyway (as the path below, it does not wait for the hold).
        overlaypause::Target held;
        {
            std::lock_guard<std::mutex> lk(mSwapResumeMutex);
            if (!mSwapResumePending) return true;
            mSwapResumeGen.fetch_add(1);
            mSwapResumePending = false;
            held = mSwapResumeTarget;
            // Queued under the mutex, as the path below (review53): a refreeze in between would see it
            // suspended with nothing pending and mark it held while this resume goes out.
            mSwapFroze = false;
            nanoplat::get().pause->resumeTarget(held.pkg);
        }
        const bool ok = nanoplat::get().pause->letRun(timeoutMs);
        ALOGI("overlay: resumed %s (held for the main screen change) before acting on it%s", held.pkg.c_str(),
              ok ? "" : " (no reply in time)");
        return ok;
    }
    const overlaypause::Target t = overlaySuspendTarget();
    overlayForgetSuspend();
    // It runs now, whatever held it for a main screen change (swapRefreeze trusts the flag only while
    // suspended): the flag cleared and the resume queued under swapRefreeze's mutex (review 52, round 3),
    // so a refreeze lands before (the game is held, then resumed here) or after (it sees it running).
    {
        std::lock_guard<std::mutex> lk(mSwapResumeMutex);
        mSwapFroze = false;
        nanoplat::get().pause->resumeTarget(t.pkg);
    }
    const bool ok = nanoplat::get().pause->letRun(timeoutMs);
    ALOGI("overlay: resumed %s before acting on it%s", t.pkg.c_str(),
          ok ? "" : " (no reply in time)");
    return ok;
}

void NanoMenu::pspClockFreezeApp(bool freeze) {
    // Freeze App Under Clock (persist.gammaos.nano.pspclock.freezeapp). The clock is one reason to
    // hold the game, beside the menu, so its finish under an open Quick Menu leaves the game paused.
    // The platform pauses it through its own lifecycle where the game's profile says so - NOT SIGSTOP
    // or the cgroup freezer, which left apps like RetroArch deadlocked on resume (the OS keeps sending
    // binder to the frozen process, gets errors, and it never recovers): ShaderControl's transparent
    // NanoPauseActivity in front, so the game receives onPause and pauses itself
    // (platform/firmware/GamePause.cpp, overlaypause::clockChoice). nano's overlay is a SurfaceFlinger
    // layer far above the activity, so the clock UI is unaffected and the launcher is never brought
    // up. Async: the platform's worker runs `am`, so the render thread never stalls on it. While the
    // menu's hold has the game (on Android, frozen by appctl: a frozen app cannot run onPause), the
    // clock stands aside, and its release finds nothing of its own to undo (overlaypause::PauseWorker).
    ALOGI("pspclock: %s %s", freeze ? "pause" : "resume", mOverlayPausedPkg.c_str());
    overlayGameHold(overlaypause::kReasonClock, freeze);
}

// The heartbeat nano-rescue watches (NanoRescueShm.h): /dev/nano/overlay_hb, made by init.
void NanoMenu::overlayHeartbeatInit() {
    if (mHb || !mOverlayMode) return;
    mHb = nanorescue::map(nanorescue::kHeartbeatPath, true);
    if (!mHb) {
        ALOGW("overlay: no heartbeat at %s (%s): nano-rescue cannot see a stuck GPU", nanorescue::kHeartbeatPath,
              strerror(errno));
        return;
    }
    nanorescue::writerInit(mHb, (uint32_t)getpid());
    sOverlayHb.store(mHb, std::memory_order_relaxed);
    ALOGI("overlay: heartbeat at %s", nanorescue::kHeartbeatPath);
}

// A display change under way (NanoRescueShm.h markDisplayChange): from any thread, for forMs from now.
void NanoMenu::displaySettle(int64_t forMs) {
    const int64_t until = uptimeMillis() + forMs;
    int64_t cur = mDisplaySettleUntilMs.load(std::memory_order_relaxed);
    while (cur < until && !mDisplaySettleUntilMs.compare_exchange_weak(cur, until, std::memory_order_relaxed)) {
    }
    displaySettleMark();
}

// The mark while a change lasts, from any thread (the dock's look, once a second): the render thread
// may already be waiting on the display (its frame held while a monitor's link trains), and its
// loop top would mark only after that wait, too late for nano-rescue.
void NanoMenu::displaySettleMark() {
    nanorescue::OverlayHeartbeat* hb = sOverlayHb.load(std::memory_order_relaxed);
    if (hb && uptimeMillis() < mDisplaySettleUntilMs.load(std::memory_order_relaxed))
        nanorescue::markDisplayChange(hb, (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC));
}

// The render thread moved to another display or is rebuilding its surface: marked now, before the
// next frame waits on the new display, and for a few seconds after.
void NanoMenu::displayMoved() {
    displaySettle(3000);
    if (mHb) nanorescue::markDisplayChange(mHb, (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC));
}

// At the render loop's top, before each frame: the mark nano-rescue reads while a change lasts.
void NanoMenu::displaySettleTick() {
    if (mHb && uptimeMillis() < mDisplaySettleUntilMs.load(std::memory_order_relaxed))
        nanorescue::markDisplayChange(mHb, (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC));
}

// A utilisation floor for the render thread while the overlay is up (PLAN.md section 3.3): the
// scheduler places it on the big cores at speed instead of waiting for the governor to ramp. 0 drops
// it. sched_setattr keeps the policy and priority (SCHED_FLAG_KEEP_ALL); a kernel without uclamp
// refuses and nothing changes.
void NanoMenu::overlaySetUclampMin(int value) {
    struct {
        uint32_t size, sched_policy;
        uint64_t sched_flags;
        int32_t sched_nice;
        uint32_t sched_priority;
        uint64_t sched_runtime, sched_deadline, sched_period;
        uint32_t sched_util_min, sched_util_max;
    } attr = {};
    attr.size = sizeof(attr);
    attr.sched_flags = 0x08 /* KEEP_POLICY */ | 0x10 /* KEEP_PARAMS */ | 0x20 /* UTIL_CLAMP_MIN */;
    attr.sched_util_min = (uint32_t)(value < 0 ? 0 : value > 1024 ? 1024 : value);
    if (syscall(__NR_sched_setattr, 0, &attr, 0) != 0) {
        static bool sLogged = false;
        if (!sLogged) {
            sLogged = true;
            ALOGW("overlay: uclamp.min not set (%s)", strerror(errno));
        }
    }
}

// Test only (PLAN.md section 5): sys.gammaos.nano.inject_gpu_stall=1 holds the overlay's render
// thread inside its frame's GPU section, before eglSwapBuffers, until it is cleared: a deterministic
// "GPU lock" for checking nano-rescue on a device, whatever a driver does with a hung GPU job.
// Honoured only on a debuggable build or with persist.gammaos.nano.dev=1, and only while the overlay
// is up over an app (at the home its own watchdog would end it after 30 s).
void NanoMenu::overlayInjectGpuStall() {
    if (!mOverlayMode || !mOverlayShown) return;
    if (!property_get_bool("sys.gammaos.nano.inject_gpu_stall", false)) return;
    if (!property_get_bool("ro.debuggable", false) && !property_get_bool("persist.gammaos.nano.dev", false)) return;
    ALOGW("overlay: injected GPU stall (sys.gammaos.nano.inject_gpu_stall=1)");
    while (property_get_bool("sys.gammaos.nano.inject_gpu_stall", false)) usleep(100000);
    ALOGW("overlay: injected GPU stall released");
}

// The CPU Quick Menu (nano-rescue) runs: it can take a summon (PLAN.md section 4).
static bool overlayRescueRunning() {
    char st[PROPERTY_VALUE_MAX] = {};
    property_get("init.svc.nano-rescue", st, "");
    return strcmp(st, "running") == 0;
}

// system_server has published sys.gammaos.gamepad.fg_pkg (it exists): empty then means no app is in
// front, not "not known yet".
static bool overlayFgPublished() {
    return __system_property_find("sys.gammaos.gamepad.fg_pkg") != nullptr;
}

// system_server's word on the package fg_pkg names (sys.gammaos.gamepad.fg_live, NanoFocus.h fgGone):
// its task is not in front, or its process does not run. kill(pid, 0) works from Nano's namespace.
static bool overlayFgGone() {
    return nanofocus::fgGone(__system_property_find("sys.gammaos.gamepad.fg_live") != nullptr,
                             android::base::GetProperty("sys.gammaos.gamepad.fg_live", ""),
                             [](int pid) { return pid > 1 && kill(pid, 0) == 0; });
}

// The process id sys.gammaos.gamepad.fg_live gives for the package fg_pkg names (a pid > 1), else 0
// ("0" no live task, "-1" not known, not published).
static int overlayFgLivePid() {
    const std::string v = android::base::GetProperty("sys.gammaos.gamepad.fg_live", "");
    if (v.empty() || v.size() > 9) return 0;
    for (char c : v)
        if (c < '0' || c > '9') return 0;
    const int pid = atoi(v.c_str());
    return pid > 1 ? pid : 0;
}

// The app with focus is no longer there while the menu is up (it exited, or was killed from outside:
// Settings, the CPU Quick Menu's Close): the focus ends, so the Quick Menu does not offer Close App
// for it, and what this raise suspended is not held for it. Twice a second, only while the overlay is
// up over an app: up to three property reads and a kill(pid, 0), nothing per frame.
void NanoMenu::overlayFocusTick() {
    if (!mOverlayMode || !mOverlayShown || mOverlayWallpaper || !mRaiseFocus.any()) return;
    const int64_t now = uptimeMillis();
    if (now - mRaiseFocusCheckMs < 500) return;
    mRaiseFocusCheckMs = now;
    bool gone = false;
    // While fg_pkg names this app, fg_live says whether it is gone, and its pid is noted once two
    // reads in a row give it (fg_live and fg_pkg are written one after the other, so one read can
    // pair this app with the next app's pid). fg_pkg published and empty: no task is left (the app
    // exited or was force-stopped, which removes its task). Another name (a pop-up, the pause
    // activity, or an app kept running behind it whose task is the top one now that this app's task
    // was removed): gone once system_server says this app has no task left (fg_prev_gone: it
    // finished, its process may stay cached), or once the process noted for this app has ended.
    const std::string fg = android::base::GetProperty("sys.gammaos.gamepad.fg_pkg", "");
    if (fg == mRaiseFocus.pkg) {
        const int pid = overlayFgLivePid();
        if (pid != 0 && pid == mRaiseFocusPidSeen) mRaiseFocusPid = pid;
        mRaiseFocusPidSeen = pid;
        gone = overlayFgGone();
    } else if (fg.empty()) {
        // Where nothing publishes fg_pkg (Linux), the platform's own facts say whether the launch still
        // runs. Not while a switch to another launch is under way: the old game is meant to go then.
        gone = overlayFgPublished() ||
               (!mOverlayLaunchPending && nanoclose::focusGone(mRaiseFocus, closeLiveFacts()));
    } else {
        gone = android::base::GetProperty("sys.gammaos.gamepad.fg_prev_gone", "") == mRaiseFocus.pkg ||
               (mRaiseFocusPid > 1 && kill(mRaiseFocusPid, 0) != 0);
    }
    if (!gone) return;
    ALOGI("overlay: %s is no longer running: no app has focus", mRaiseFocus.pkg.c_str());
    // What this raise suspended is resumed first, while the focus still names it (a resume of an app
    // that is not running counts as done), so the suspend queue and the frozen marker do
    // not keep it.
    overlayPauseApp(false);
    swapForgetTarget();   // nothing left to hold for a main screen change
    mRaiseFocus = nanofocus::Focus();
    mRaiseFocusPid = 0;
    mRaiseFocusPidSeen = 0;
    mCloseConfirm.cancel(nanoconfirm::Cancel::TargetGone);
    if (mPs3DlgActive && mPs3DlgThemeKey == kDlgCloseApp) mPs3DlgActive = false;
    mPs3CatsStale = true;
    quickMenuRebuildKeepCursor();   // the Close row goes, the cursor keeps its row (closerow52)
}

// Whether lowering the overlay now shows an app or game that is still there (NanoFocus.h).
bool NanoMenu::overlayAppToReturnTo() const {
    nanofocus::ReturnInputs in;
    in.asLauncher = mOverlayWallpaper;
    in.appLaunched = property_get_bool("sys.gammaos.nano.app_launched", false);
    in.pspClockStandalone = mPspClockStandalone;
    in.raisePkg = mRaiseFocus.pkg;
    in.fgPkg = android::base::GetProperty("sys.gammaos.gamepad.fg_pkg", "");
    in.fgPublished = overlayFgPublished();
    in.fgGone = overlayFgGone();
    in.leftPkg = android::base::GetProperty("sys.gammaos.nano.left_pkg", "");
    return nanofocus::appToReturnTo(in);
}

// The overlay has just become Nano's home (wallpaper mode) while it stays up: Close Game / Close App,
// Kill All Apps, Quit (also the Home hold and an app moved off the main screen), the Back hold, a resume
// or hide with no app left, a failed launch. At the home no app has focus (one a quit kept running is
// in left_pkg), so the focus ends, a Close dialog still up for it is closed (its Yes would otherwise
// close an app just kept running in the background or moved to the other screen), and the Quick Menu's
// rows are built again without the Close row. Build 51 finding closerow52: after Close App > Yes the
// Quick Menu stayed up over the home with Close App still its first row.
void NanoMenu::overlayBecameHome() {
    mRaiseFocus = nanofocus::Focus();
    mRaiseFocusPid = 0;
    mRaiseFocusPidSeen = 0;
    mCloseConfirm.cancel(nanoconfirm::Cancel::TargetGone);
    if (mPs3DlgActive && mPs3DlgThemeKey == kDlgCloseApp) mPs3DlgActive = false;
    quickMenuRebuildKeepCursor();
    // review X1 (section 7.9): the home with no app left ends the session of an app Nano launched (not
    // one a quit kept running behind the home: left_pkg, set before this call).
    appSessionEndIfNoApp();
}

// Stays up as Nano's home instead of lowering onto nothing (the app behind it is gone).
void NanoMenu::overlayStayAsLauncher(const char* why) {
    // The app is gone (or the home is asked to stay), so GamePause's hold is let go without a menu
    // close's resume, once it has gone (overlaypause::releaseCall: no exit key, not kept running).
    // Never left frozen behind the home: the firmware's abandon(false) still thaws an appctl freeze
    // after the app has gone (a no-op for an app that really exited).
    {
        const overlaypause::Release release =
                overlaypause::releaseCall(overlayGameRelease(), false, false, false);
        if (overlaypause::releaseBlocks(release))
            std::thread([release]() { overlayPauseRelease(release); }).detach();
        else
            overlayPauseRelease(release);
    }
    swapForgetTarget();   // not held for a swap back behind the home (review 52)
    mOverlayPausedPkg.clear();
    unlink(kOverlayFrozenMarker);
    mRaiseFocus = nanofocus::Focus();
    mRaiseFocusPid = 0;
    mRaiseFocusPidSeen = 0;
    if (!mOverlayWallpaper) {
        overlayListsNow("the home");
        mOverlayWallpaper = true;
        overlayApplyPresentMode();
        esdeReturnHome();
    }
    returnPlaceReadProp();   // review50: a search launch's place (the Back hold's way home skips overlayPrepareXmb)
    property_set("sys.gammaos.nano.overlay_wallpaper", "0");
    // show_overlay=1 with app_launched=0 is what keeps the framework from starting another home.
    property_set("sys.gammaos.nano.show_overlay", "1");
    overlayBecameHome();
    ALOGI("overlay: %s: no app behind it, staying as the launcher", why);
}

// Whether the ROM signals of this launch are set (gameOnMonitor's, without its app_launched gate):
// launch_game, launch_rom (a Quick Resume boot), or this launch's game file.
bool NanoMenu::romLaunchActive() const {
    if (!android::base::GetProperty("sys.gammaos.nano.launch_game", "").empty()) return true;
    if (!android::base::GetProperty("sys.gammaos.nano.launch_rom", "").empty()) return true;
    const std::string f = readPathFile(kLaunchGameFile);
    const std::string t = android::base::GetProperty("sys.gammaos.nano.launch_time", "");
    return !t.empty() && f.size() > t.size() && f.compare(0, t.size() + 1, t + "\n") == 0;
}

// Who has focus for this raise (NanoFocus.h, PLAN.md section 2.0): the app really in front
// (sys.gammaos.gamepad.fg_pkg, a shared-memory read: no dumpsys on the render thread), not only an
// app Nano launched. launcherRaise: the overlay rises as Nano's home (an app exited, or nothing runs).
nanofocus::Focus NanoMenu::overlayResolveFocus(bool launcherRaise) {
    nanofocus::FocusInputs in;
    in.fgPkg = android::base::GetProperty("sys.gammaos.gamepad.fg_pkg", "");
    in.nanoShownAsHome = launcherRaise;
    in.coldBootHome = !mOverlayMode;
    in.launchedPkg = android::base::GetProperty("sys.gammaos.nano.launched_pkg", "");
    in.appLaunched = property_get_bool("sys.gammaos.nano.app_launched", false);
    in.leftPkg = android::base::GetProperty("sys.gammaos.nano.left_pkg", "");
    in.fgGone = overlayFgGone();
    in.romLaunch = romLaunchActive();
    if (in.romLaunch) in.romHostPkg = android::base::GetProperty("sys.gammaos.nano.launch_app", "");
    // fg_pkg not published yet (system_server starting): the app Nano launched. Published and empty:
    // no app is in front, whatever app_launched still says.
    in.fgPkg = nanofocus::frontPkg(in.fgPkg, overlayFgPublished(),
                                   property_get_bool("sys.gammaos.nano.app_launched", false),
                                   android::base::GetProperty("sys.gammaos.nano.launch_app", ""));
    // Linux has no fg_pkg, and its launcher clears launch_app at the hand-off: the launch the session runs.
    // Without it the raise had no focus over a game: no Close Game, and the game not paused.
    in.runningPkg = nanoseam::launchwatch::runningPackage();
    return nanofocus::resolve(in);
}

// The clock of the CPU this thread runs on, in MHz; 0 where it cannot be read.
static int overlayCpuMhz(int* cpu) {
    *cpu = sched_getcpu();
    char path[80], buf[24] = {};
    snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", *cpu < 0 ? 0 : *cpu);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    const ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return n > 0 ? atoi(buf) / 1000 : 0;
}

// What of this process is out of RAM (compressed or in a swap file), or what a host scenario says it is.
static long overlaySwappedKb() {
    const int said = property_get_int32("sys.gammaos.nano.raise_swap", -1);
    return said >= 0 ? said : menumemory::kbOf(menumemory::readAll("/proc/self/status"), "VmSwap");
}

void NanoMenu::overlayShow() {
    // The CPU Quick Menu is up, or takes the Quick Menu itself (System Settings > CPU Quick Menu):
    // leave this raise to nano-rescue, and leave the summon it reads alone (PLAN.md section 5). Without
    // nano-rescue running the overlay raises as usual, so the setting can never leave no menu at all.
    if (!mOverlayShown) {
        const bool rescueUp = property_get_bool("sys.gammaos.nano.rescue_active", false);
        const bool forced = property_get_int32("sys.gammaos.nano.qs_summon", 0) == overlayraise::kSummonQuickMenu &&
                            property_get_bool("persist.gammaos.nano.rescue.always", false);
        if ((rescueUp || forced) && overlayRescueRunning()) {
            static int64_t sLogged = 0;
            if (uptimeMillis() - sLogged > 2000) {
                sLogged = uptimeMillis();
                ALOGI("overlay: raise left to the CPU Quick Menu (%s)", rescueUp ? "up" : "setting on");
            }
            return;
        }
    }
    mParkMode.clear();   // the parked loop compares from its next look
    // Raised by the Anbernic button over the app (PhoneWindowManager): 1 opens the Quick Menu, 2 the
    // Applications view (Anbernic + Start), 3 the button map alone (Anbernic + the bottom button). Consumed up front so a raise that does not happen cannot
    // leave it set for the next power-hold.
    const int summon = property_get_int32("sys.gammaos.nano.qs_summon", 0);
    if (summon) property_set("sys.gammaos.nano.qs_summon", "0");
    if (mOverlayShown) return;
    sParkedOverApp.store(false, std::memory_order_relaxed);
    if (mKeep) mKeep->stop = true;
    mRaiseSummonSeq = summon ? nanoseam::menuFeedSummonSeq() : 0;
    overlayReadGoHome();   // it can have come since this poll read it
    mRaiseGoingHome = mGoHomePending;
    const int64_t raiseStartMs = uptimeMillis();
    mAnbernicArmed = mAnbernicHeld = false;   // read again from the devices below, after the drain
    pairHeldReset();
    mPromptSwallowUp.clear();   // the drain below drops the releases a closed pop-up waited for
    mBackHeld = false;
    mKeyReplay.clear();
    navRelease(NavDir::None);   // its release may be among the events dropped while hidden
    if (!nanoseam::overlaylayer::ready()) {
        ALOGW("overlay: show requested but no SF surface control; clearing request");
        property_set("sys.gammaos.nano.show_overlay", "0");
        return;
    }
    // The power-button overlay is taking over the top layer: cancel any in-flight focus-ring pulse and
    // hand ownership of mFlingerSurfaceControl to the overlay (do NOT let the ring hide it underneath).
    mCcRingDisp = -1;
    mTopRingShown = false;
    bannerLayerRelease(false);   // a parked banner's layer (and crop) is the overlay's now (NanoMenuRender.cpp)
    mHudPark.raised();   // and a parked bar's (parity-08): the shown overlay draws its own bar, timed in frames
    // The parked touchscreen reader goes (parity-13): the shown overlay reads the touchscreen through
    // pollInput, and an fd left open would queue a backlog for the next park.
    touchVizParkedClose();
    // Raising the full XMB/overlay ends any KEY_ALL_APPLICATIONS force-visible CC session: dropping back to
    // the app should not silently re-show the CC over it (the override is per-summon, not sticky).
    mCcForceVisible = false;
    followSystemLanguage();   // one property read, unless it changed

    // We deliberately do NOT mlockall() here on raise. The overlay's pages were released
    // by munlockall() while it was parked behind a running app (see threadLoop) so the game
    // could use that ~122MB. Re-locking here called mlockall(MCL_CURRENT), which faulted all
    // ~122MB back from zram SYNCHRONOUSLY on the render thread; over a live app (which must
    // be swapped out to make room) that stalled the render loop past the render watchdog ->
    // SIGABRT -> the overlay crashed and respawned, so it could never be shown or dismissed
    // (the reported "overlay won't dismiss" bug). Instead let the pages demand-fault from
    // zram (fast, lz4) as the overlay renders, spread across frames so the heartbeat keeps
    // ticking. The original mlockall (now only with persist.gammaos.nano.lock_all) guarded glyph faults off the SLOW lz4 EROFS system image; the
    // overlay's pages live in fast zram after parking, so demand-faulting them carries none
    // of that EROFS thrash/OOM risk.

    // The offscreen wave is frozen (rendered once, reused as the glass-icon
    // refraction source). We deliberately do NOT invalidate it on each show: the
    // overlay frees its 21MB of wave keyframes after the first bake (to give a
    // running game that RAM), so forcing a rebuild here would reload them off disk
    // and stall the power-hold raise. Reusing the baked frame keeps the raise
    // instant; the refraction is blurred and scrim-hidden so a slightly stale
    // day/night tint is imperceptible, and a real theme/day-night change still
    // bumps the wave epoch (setThemeColor/setDayNightBlend) to force one rebuild.

    // The FIXED_PERFORMANCE perf hint is owned by overlayApplyPresentMode (it is
    // mode-dependent: scrim only). See the comment there.

    // Who has focus (PLAN.md section 2.0): quit, launch, Close and the pause act on it. It comes
    // from sys.gammaos.gamepad.fg_pkg, which system_server publishes on every task change: no dumpsys
    // pipeline on the render thread (it cost 100-300 ms of every raise). A raise as the launcher (an
    // RWC hint after an app exited, or no summon with nothing launched) has no app behind it.
    {
        char wpHint[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.nano.overlay_wallpaper", wpHint, "0");
        const bool launched = property_get_bool("sys.gammaos.nano.app_launched", false);
        // A pop-up's raise (summon 0 too) is not a launcher raise: with the overlay parked and nothing
        // Nano launched, an app that came up outside Nano's launcher (a USB attach, adb) is in front,
        // and the pop-up goes over that app, not over Nano's home. Unless the cold-boot home runs: it
        // may be the one in front, over an app kept running in the background that fg_pkg still names.
        const bool coldBootHome = android::base::GetProperty("init.svc.gammaos-nano", "") == "running";
        const bool launcherRaise =
                !strcmp(wpHint, "1") || (!launched && summon == 0 && (!mPromptRaise || coldBootHome));
        mRaiseFocus = overlayResolveFocus(launcherRaise);
        // The focused app's process, while fg_pkg names it: only a candidate here, overlayFocusTick takes
        // it once a second read gives the same pid (mRaiseFocusPidSeen), and keeps it up to date.
        mRaiseFocusPid = 0;
        mRaiseFocusPidSeen = (!mRaiseFocus.pkg.empty() &&
                              android::base::GetProperty("sys.gammaos.gamepad.fg_pkg", "") == mRaiseFocus.pkg)
                ? overlayFgLivePid() : 0;
        mRaiseSuspended = false;
        mOverlayPausedPkg = mRaiseFocus.pkg;
        if (mOverlayPausedPkg.empty() && launched) {
            char la[PROPERTY_VALUE_MAX] = {};
            property_get("sys.gammaos.nano.launch_app", la, "");
            if (strchr(la, '.') != nullptr && nanolaunch::isValidPackageName(la)) mOverlayPausedPkg = la;
        }
    }

    // Decide scrim-over-app vs full-wallpaper. A RWC hint (set when the overlay is
    // raised as the launcher after an app exits) forces wallpaper even if dumpsys
    // transiently still reports the dying app; otherwise infer from "no fg app".
    {
        char wp[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.nano.overlay_wallpaper", wp, "0");
        // Wallpaper (launcher) vs scrim-over-app: decide from app_launched (a
        // reliable prop set when a nano app is running), NOT the dumpsys pkg resolve
        // above - that intermittently returns empty for a live game (RetroArch) and
        // wrongly flipped the in-game overlay to the full wave wallpaper. An app is
        // behind us iff app_launched==1 -> scrim; otherwise (launcher) -> wallpaper.
        // The RWC hint still forces wallpaper for the post-exit launcher raise even
        // in the moment before app_launched clears.
        // app_launched is the SOLE signal: scrim over the live app whenever a nano
        // app is launched, full wallpaper only in the launcher (no app). A stale
        // overlay_wallpaper hint must NOT force the wave over a running game (that
        // was the "submenus show the wave" bug). The launcher raise sets
        // app_launched=0 before show, so it correctly gets the wallpaper.
        // Thimsy: or an app that came up outside Nano's launcher has focus (PLAN.md D13), or the photo
        // picker it opened: scrim over it.
        bool appBehind = property_get_bool("sys.gammaos.nano.app_launched", false) ||
                         (mRaiseFocus.shownKind() != nanofocus::FocusKind::None && strcmp(wp, "1") != 0);
        mOverlayWallpaper = !appBehind;
        property_set("sys.gammaos.nano.overlay_wallpaper", "0");   // consume any hint
        if (mOverlayWallpaper) appSessionEndIfNoApp();   // review X1: raised as the launcher: no app left
        ALOGI("overlay: show wallpaper=%d (app_launched=%d wp=%s paused=%s)",
              mOverlayWallpaper ? 1 : 0, appBehind ? 1 : 0, wp, mOverlayPausedPkg.c_str());
    }

    // PSP clock STANDALONE summon: the framework raised us (show_overlay=1) with
    // pspclock_summon=1 to invoke the clock over a running app via the slide, without the
    // user opening the overlay first. Force scrim-over-app (never the wave wallpaper) and
    // open the clock directly - there is no XMB behind it, so the entrance goes straight to
    // the exploding glyphs + disc drop (the blow-away producers no-op on mPspClockStandalone),
    // and nano lowers the overlay again once the clock retracts (drawPspClock teardown).
    if (property_get_bool("sys.gammaos.nano.pspclock_summon", false)) {
        mOverlayWallpaper = false;             // scrim over the live app, not the wave
        mPspClockStandalone = true;
        mPspClockRaisedOverlay = true;
        if (!mPspClockOn) mPspIconSeed += 17;  // fresh per-summon entrance avalanche
        esdeOverlayCloseAll();                 // it would hide the clock
        mPspClockOn = true;
        mPspGlyphBurst = 1.0f;
    }

    // Layer opacity + swap pacing for the chosen mode (shared helper: the
    // quit-to-launcher path flips wallpaper mode WITHOUT a hide+show cycle and
    // must apply the exact same state).
    overlayApplyPresentMode();

    // The map alone over a game needs none of the XMB: it draws on its first frame.
    const bool mapOnly = overlayraise::mapOnly(summon, mOverlayWallpaper);
    // A Nano pop-up over the app (NanoMenuPrompt.cpp): the pop-up alone, the XMB waits.
    const bool promptOnly = mPromptRaise && !mOverlayWallpaper;
    // Bind the hotkey keys in the emulators' settings for the next launch; the running app may write
    // its own back when it exits, so it is left until nano returns from it.
    std::thread([pkg = mOverlayPausedPkg]() { nanohotkeys::provision(pkg); }).detach();
    // What this raise does to the app's input, to the app and to Nano's reading of the pad
    // (overlaypause::raiseTreatment, nano-144 dualfocus48). The default: the app's input is dropped
    // (below), and the game pauses under the raises the user summons (the Quick Menu, the Applications
    // view, the controller view, the power-hold menu), by default (overlaypause::kSettingKey; OA-69 Q4,
    // OA-71, OA-72), never under the keyboard, a pop-up or the PSP clock shown by itself: the app must
    // run under those (overlaypause::raiseHolds). One hold for the whole raise, so the map opened from
    // the menu keeps the one pause. In Dual Screen over a game on the main screen the Quick Menu,
    // Applications and power-hold menus are touch-only on the second screen instead: no drop_input (the
    // game keeps the controller), no hold (the game keeps running), and pollInput ignores the pad
    // (mDualTouchOnly). Asked before the first frame is prepared: the platform pauses on its own thread,
    // so the summon is not slowed, and on Android the frozen app's GPU work leaves the queue.
    // A parked overlay renders nothing, so the panel's surfaces may not be made yet (the first raise
    // after the overlay started behind a game, or after Dual Screen came on while parked): made now,
    // or dualGameOnMain could not see the second screen and the first Quick Menu would take the pad.
    if (mDualPanel && mSecondaryEglSurfaces.empty()) setupSecondaryEglSurfaces();
    {
        const overlaypause::RaiseKind kind =
                promptOnly ? overlaypause::RaiseKind::Prompt
                : mPspClockStandalone ? overlaypause::RaiseKind::Clock
                : mOskOverApp ? overlaypause::RaiseKind::Keyboard
                : overlaypause::raiseKindForSummon(summon);
        const bool secondPad = secondPadMenu();
        mSecondPadRaise = secondPad;
        const overlaypause::Treatment treat =
                overlaypause::raiseTreatment(kind, mRaiseFocus.shownKind(), dualGameOnMain(), !mPromptToSecond, secondPad);
        mRaiseKind = kind;
        mDualTouchOnly = !treat.readPad;
        mTouchOnlySinceMs = raiseStartMs;
        // Isolate the running app's input via the FRAMEWORK drop_input path: while it
        // is set, InputDispatcher drops keys + motion to the app (POWER and BACK are
        // exempt) so the app cannot act on XMB navigation - the same principle as
        // Global Actions taking input for its own menu. nano reads evdev directly for
        // the XMB. No EVIOCGRAB (which fought PhoneWindowManager's power gesture).
        property_set("sys.gammaos.nano.drop_input", treat.dropInput ? "1" : "0");
        // Raised to go home (Linux, where thimsy-padd has already asked the stage to close the game): no
        // hold, or the game could not save before the stage ends it. Android's raise holds as before.
        const bool goingHome = mRaiseGoingHome && !nanoseam::launchwatch::runningPackage().empty();
        if (treat.freeze && !goingHome &&
            overlaypause::raiseHolds(property_get_bool(overlaypause::kSettingKey, overlaypause::kSettingDefault),
                                     mOverlayWallpaper, kind, mRaiseFocus.kind))
            overlayGameHold(overlaypause::kReasonMenu, true);
        if (mDualTouchOnly)
            ALOGI("overlay: Dual Screen over a game: touch-only, the game keeps running and the controller");
        if (secondPad && !treat.freeze)
            ALOGI("overlay: the monitor is the second screen, no mouse: the menu is on it with the controller, "
                  "the game keeps running");
        panelTouchSync();
    }
    if (mHb) {
        nanorescue::setState(mHb, nanorescue::OverlayState::Raising);
        // A raise is under way until its first presented frame (gpuEnd clears this): a healthy one
        // took 1 to 1.6 s on the Cube with its GPU working set dropped, more than the 800 ms a summon
        // may otherwise go without a frame (NanoGpuStall.h's kRaiseCapMs).
        // Not one that finds its first picture drawn before: that one is out within a few frames, and the longer
        // cap would only keep the CPU's menu back when the GPU hangs. With part of this process compressed or
        // swapped out it is not: how long that takes to come back is the card's to say.
        const bool ready = !mapOnly && !promptOnly && mSmallSet && mPs3MenuBuilt && mOverlayGpuParked && mOverlayGpuKept
                && !mOverlayWallpaper && !mLookSeen.empty() && mLookSeen == overlayLook()
                && overlaySwappedKb() < menumemory::Press::kSwapKb;
        nanorescue::setFlag(mHb, nanorescue::kFlagRaising, !ready);
        mHb->summonSeq.fetch_add(1);
    }
    mRaiseStartMs = raiseStartMs;
    mRaiseFirstFrameLogged = false;
    mRaiseReadMs = mRaiseMenuMs = mRaiseWaveMs = mRaiseRowsMs = 0;
    mRaiseFound = "not asked for";   // the button map or a pop-up alone
    mRaiseNotes = RaiseNotes();
    mRaiseNotes.over = false;
    mRaiseNotes.mhz = overlayCpuMhz(&mRaiseNotes.cpu);
    mRaiseNotes.looks = mFolderLooks;
    mRaiseNotes.lookNs = mFolderLookNs;

    // Prioritise this render thread (SCHED_FIFO) so the XMB stays smooth while it
    // GPU-composites over the LIVE app. The service has CAP_SYS_NICE + rtprio 99.
    // Match SurfaceFlinger's RT priority (its main + RenderEngine run at FIFO 2)
    // rather than sit ABOVE it: at FIFO 4 we preempted SF mid-CTM-composite on the
    // A53, pushing its present past the vsync deadline and causing the wave
    // wallpaper's ~50fps vsync-beat. Equal priority round-robins on contention so
    // SF keeps its composite slice, while we stay above all SCHED_OTHER threads.
    {
        struct sched_param sp = {};
        sp.sched_priority = 2;
        if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0)
            ALOGW("overlay: SCHED_FIFO boost failed: %s", strerror(errno));
        // And a utilisation floor, so it runs on the big cores at speed from its first frame
        // instead of waiting for the governor (PLAN.md section 3.3). Dropped on hide.
        overlaySetUclampMin(1024);
    }

    // DEFER the SF show: do NOT t.show() here. render() shows the layer only AFTER
    // it has composited the first faded-out (reveal~0) frame, so the entrance
    // animates IN instead of flashing the full XMB (the stale layer buffer). See
    // mOverlayPendingShow handling after the overlay eglSwapBuffers in render().
    mOverlayPendingShow = true;

    // Drain stale evdev events buffered while the overlay was HIDDEN (nano does
    // not read its input fds while idle, so they accumulate - including the power
    // gesture's own queued events, or a Back the user pressed in the app just
    // before summoning). Without this the very first pollInput flushes an old
    // Back/button press into the XMB and instantly dismisses the overlay ("shows
    // then disappears"). The fds are O_NONBLOCK so this returns at once.
    {
        struct input_event ev;
        for (int fd : mInputFds) {
            if (fd < 0) continue;
            while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {   // discarded
                nanotrig::observe(fd, ev);
                nanoabxy::observeTag(fd, ev);   // which of player 1's pads pressed the chord (bmapOpenOverApp)
            }
            nanoabxy::forget(fd);
        }
        touchResync(-1, true);
        kbdLocksRead();   // Caps Lock and Num Lock as the game left them
    }
    // Raised by Anbernic + Start: the button can still be down, for a following chord.
    mAnbernicHeld = anbernicPhysicallyDown(&mAnbernicFd);

    mAppsSummoned = false;
    mOverlayXmbDeferred = mapOnly || promptOnly;
    if (!mapOnly && !promptOnly) overlayPrepareXmb(summon);

    mOverlayShown = true;
    // Fade + float-in of the XMB chrome. -2 = pending; the first
    // rendered frame begins it and it then advances by clamped per-frame dt, so the
    // one-time lazy work on the first-ever raise cannot skip the animation.
    mOverlayEnterStart = -2.0f;
    mOverlayEnterElapsed = 0.0f;
    mPs3ChromeIconReveal = 0.0f;
    mPs3ChromeLabelReveal = 0.0f;
    mLastFrameNs = 0;
    // Publish nano's orientation immediately so WM clamps the display to landscape
    // (or the chosen nano orientation) the instant the overlay raises, instead of
    // waiting for the next periodic tick - otherwise the overlay flashes truncated
    // over a portrait app.
    orientationTick();
    ALOGI("overlay: shown (translucent live-app + scrim, drop_input=1)");
    // The button map over the app; with nothing to map (an Android game, Settings) the layer goes
    // down again before its first frame shows.
    if (mapOnly) {
        bmapOpenOverApp();
        if (!bmapActive()) overlayResume();
        else ALOGI("overlay: button map ready %lld ms after the raise began", (long long)(uptimeMillis() - raiseStartMs));
    }
}

// Favourites and hidden games the home changed since the last raise (and put off while this process's
// gamelist edits were being written).
void NanoMenu::overlayReloadFlags() {
    mEsdeFlagsReloadDeferred = false;
    {   // starred or un-starred from the home since the last raise: re-order those games' systems
        const auto favs = mXmbFavorites, unfavs = mEsdeUnfavorites;
        loadFavorites();
        std::unordered_set<std::string> changed;
        auto diff = [&](const std::vector<std::string>& a, const std::vector<std::string>& b) {
            for (const auto& p : a) if (std::find(b.begin(), b.end(), p) == b.end()) changed.insert(hiddenKey(p));
        };
        diff(favs, mXmbFavorites); diff(mXmbFavorites, favs);
        diff(unfavs, mEsdeUnfavorites); diff(mEsdeUnfavorites, unfavs);
        for (size_t s = 0; s < mXmbSystems.size() && !changed.empty(); s++)
            for (const auto& r : mXmbSystems[s].roms)
                if (changed.count(hiddenKey(r))) { favoritesResort((int)s, std::string()); break; }
        if (!changed.empty()) mPs3CatsStale = true;   // the Favorites entry comes or goes
    }
    // Games hidden or shown again from the home since the last raise: filter the lists now, and
    // rescan when one came back (the lists no longer hold it).
    {
        const size_t before = mHiddenGames.size();
        if (loadHiddenGames()) {
            refreshListsAfterHide();
            if (mHiddenGames.size() <= before) forceRescanAllSystems();
        }
    }
}

// Before a frame of the raised overlay is drawn: a step of what this raise left for after its picture.
void NanoMenu::overlayBeforeFrame() {
    if (!mOverlayShown) return;
    if (mLateLists.pending() && !mOverlayXmbDeferred) {
        // The Quick Menu with its submenus and the Applications view show none of the games. Everything else
        // does, or can: it gets them first, whichever way it came up.
        const bool needed = mOverlayWallpaper || mGSearchActive || !(quickMenuOpen() || applicationsViewOpen());
        switch (mLateLists.now(true, mRaiseNotes.frames, mOverlayEnterStart >= 0.0f, needed)) {
            case overlayraise::LateLists::Do::All: overlayListsNow("another screen"); break;
            case overlayraise::LateLists::Do::Step: overlayListsStep(false); break;
            case overlayraise::LateLists::Do::Nothing: break;
        }
    }
    // Icons that are still names (the small set was all there was): one worker makes them once the menu stands,
    // so moving about in it does not make them one by one. The next park lets it go.
    if (mIconLater.any() && mSmallSet && mRaiseNotes.frames > 0 && mOverlayEnterStart < 0.0f && !mLateLists.pending()) {
        mIconLater.start(/*workers=*/1);
        iconLaterUpload(2);
    }
    mRaiseNotes.drawFromNs = systemTime(SYSTEM_TIME_MONOTONIC);
}

// After it. What the raise took is logged once, when its first frames are out and its lists are read; from
// then on this is two compares.
void NanoMenu::overlayAfterFrame() {
    RaiseNotes& r = mRaiseNotes;
    if (r.over || !mOverlayShown || !mRaiseFirstFrameLogged || r.drawFromNs == 0) return;
    const int64_t tookNs = systemTime(SYSTEM_TIME_MONOTONIC) - r.drawFromNs;
    const auto ms = [](int64_t ns) { return ns / 1e6; };
    if (r.frames++ == 0) {
        int cpu = -1;
        const int mhz = overlayCpuMhz(&cpu);
        ALOGI("overlay: raise: before the picture: %s; folders looked for: %d systems, %.1f ms; its first frame %.1f ms, "
              "%s; "
              "CPU %d at %d MHz as it began, CPU %d at %d MHz after the frame",
              r.parts.empty() ? "no lists" : r.parts.c_str(), mFolderLooks - r.looks, ms(mFolderLookNs - r.lookNs),
              ms(tookNs), r.drawnBefore ? "drawn before" : "drawn for the first time", r.cpu, r.mhz, cpu, mhz);
        r.looks = mFolderLooks;
        r.lookNs = mFolderLookNs;
        return;
    }
    r.longestNs = std::max(r.longestNs, tookNs);
    static constexpr int kFramesNoted = 12;
    if (r.frames < kFramesNoted || mOverlayEnterStart >= 0.0f || mLateLists.pending()) return;
    r.over = true;
    if (!mOverlayWallpaper && quickMenuOpen()) mLookSeen = overlayLook();   // the next park need not draw it
    ALOGI("overlay: raise: after the picture: lists in %d steps, %.1f ms, longest %.1f ms (%s); folders looked for: %d "
          "systems, %.1f ms; the longest of the next %d frames %.1f ms; all done %lld ms after the raise began",
          r.lateSteps, ms(r.lateNs), ms(r.lateLongestNs), r.lateSteps ? r.lateLongest : "none", mFolderLooks - r.looks,
          ms(mFolderLookNs - r.lookNs), r.frames - 1, ms(r.longestNs), (long long)(uptimeMillis() - mRaiseStartMs));
    overlayMemoryNote("after a raise");
}

// What this process holds of the RAM, for finding out what the menu costs. Walking the pages takes a few
// milliseconds: on a development image only, on a thread of its own, below everything else.
void NanoMenu::overlayMemoryNote(const char* when, bool always) {
    static const bool kDev = property_get_bool("ro.debuggable", false) ||
                             property_get_bool("persist.gammaos.nano.dev", false) ||
                             android::base::GetProperty("ro.thimsy.build.type", "") == "dev";
    if (!kDev && !always) return;
    std::thread([when]() {
        struct sched_param sp = {};
        sched_setscheduler(0, SCHED_OTHER, &sp);   // the raised render thread's class came with it
        setpriority(PRIO_PROCESS, (pid_t)syscall(SYS_gettid), 19);
        FILE* f = fopen("/proc/self/smaps_rollup", "re");
        if (!f) return;
        char line[160];
        long rss = -1, anon = -1, swap = -1, locked = -1;
        while (fgets(line, sizeof(line), f)) {
            sscanf(line, "Rss: %ld", &rss);
            sscanf(line, "Anonymous: %ld", &anon);
            sscanf(line, "Swap: %ld", &swap);
            sscanf(line, "Locked: %ld", &locked);
        }
        fclose(f);
        // The GPU's share is not in these: its driver tells it with each file it has open (Panfrost; Mali not).
        long gpu = -1;
        std::set<unsigned long> clients;
        if (DIR* d = opendir("/proc/self/fdinfo")) {
            while (const struct dirent* e = readdir(d)) {
                if (e->d_name[0] == '.') continue;
                unsigned long client = 0;
                const long kb = menumemory::gpuResidentKb(
                    menumemory::readAll((std::string("/proc/self/fdinfo/") + e->d_name).c_str()), &client);
                if (kb >= 0 && clients.insert(client).second) gpu = (gpu < 0 ? 0 : gpu) + kb;
            }
            closedir(d);
        }
        ALOGI("overlay: memory %s: %ld MB in RAM, %ld MB of it its own, %ld MB swapped out, %ld MB locked, GPU %s", when,
              rss / 1024, anon / 1024, swap / 1024, locked / 1024,
              gpu < 0 ? "not known" : (std::to_string(gpu / 1024) + " MB").c_str());
    }).detach();
}

// The step the raise's late lists are at, in the order overlayPrepareXmb reads them without them (LateLists).
bool NanoMenu::overlayListsPart(bool all) {
    using Step = overlayraise::LateLists::Step;
    switch (mLateLists.step()) {
        case Step::Edits:
            esdeGamelistAdoptWrites();
            esdeGamelistFlush();
            mEsdePlayedOrphansDue = true;
            mLateAt = 0;
            return false;
        case Step::Folders: {
            // What the steps after this one ask for system by system, and all at once when their minute is over
            // (esdeSystemRoots): a few at a time. The drives' folders are read once for all of them.
            if (!esdeStoreMode()) return false;
            static constexpr int64_t kPartMs = 4;
            if (mLateAt == 0) mEsdeRootsLook.reset();
            const int64_t fromMs = uptimeMillis();
            while (mLateAt < (int)mXmbSystems.size()) {
                mEsdeRootsLookMs = uptimeMillis();   // still the same look
                esdeSystemRoots(mLateAt++);
                if (!all && uptimeMillis() - fromMs >= kPartMs) break;
            }
            return mLateAt < (int)mXmbSystems.size();
        }
        case Step::Store:
            esdeStoreTick();
            return false;
        case Step::ThemeSet:
            esdeMissingSetRecheck("home raised");
            return false;
        case Step::Collections: {
            const std::vector<XmbCollection> before = mXmbCollections;
            loadCollections();
            const auto same = [](const XmbCollection& a, const XmbCollection& b) {
                return a.name == b.name && a.roms == b.roms;
            };
            if (before.size() != mXmbCollections.size() ||
                !std::equal(before.begin(), before.end(), mXmbCollections.begin(), same))
                mPs3CatsStale = true;   // the Collections entry comes or goes
            return false;
        }
        case Step::Flags:
            if (esdeGamelistBusy()) mEsdeFlagsReloadDeferred = true;
            else overlayReloadFlags();
            return false;
        case Step::Done: break;
    }
    return false;
}

void NanoMenu::overlayListsStep(bool all) {
    static const char* const kNames[] = {"edits", "folders", "store", "theme set", "collections", "flags", ""};
    const char* const name = kNames[(int)mLateLists.step()];
    const nsecs_t fromNs = systemTime(SYSTEM_TIME_MONOTONIC);
    mLateLists.ran(overlayListsPart(all));
    const int64_t tookNs = systemTime(SYSTEM_TIME_MONOTONIC) - fromNs;
    mRaiseNotes.lateSteps++;
    mRaiseNotes.lateNs += tookNs;
    if (tookNs >= mRaiseNotes.lateLongestNs) {
        mRaiseNotes.lateLongestNs = tookNs;
        mRaiseNotes.lateLongest = name;
    }
    if (!mLateLists.pending()) property_set("sys.gammaos.nano.raise_lists", all ? "at once" : "in steps");
}

void NanoMenu::overlayListsNow(const char* why) {
    if (!mLateLists.pending()) return;
    ALOGI("overlay: the lists of games are read at once: %s", why);
    while (mLateLists.pending()) overlayListsStep(true);
}

OverlayFaults overlayThreadFaults() {
    struct rusage u = {};
    getrusage(RUSAGE_THREAD, &u);
    return {u.ru_majflt, u.ru_minflt};
}

// The XMB side of a raise: the lists the home may have changed since the last one, the GPU working
// set parked behind the app, and where the menu opens (summon as in overlayShow).
void NanoMenu::overlayPrepareXmb(int summon) {
    mOverlayXmbDeferred = false;
    mRaiseFaults = overlayThreadFaults();
    const int64_t readFromMs = uptimeMillis();
    // The lists of games: over an app after the picture, in steps (overlayListsPart; the switch back is a
    // property), as the Quick Menu shows none of them. The home shows them, so it reads them first.
    const bool listsLate = !mOverlayWallpaper && property_get_bool("persist.gammaos.nano.raise.lists_late", true);
    mLateLists = overlayraise::LateLists();
    nsecs_t partFromNs = systemTime(SYSTEM_TIME_MONOTONIC);
    const auto noted = [&](const char* what) {
        const nsecs_t t = systemTime(SYSTEM_TIME_MONOTONIC);
        char one[64];
        snprintf(one, sizeof(one), "%s%s %.1f ms", mRaiseNotes.parts.empty() ? "" : ", ", what, (t - partFromNs) / 1e6);
        mRaiseNotes.parts += one;
        partFromNs = t;
    };
    if (listsLate) {
        mLateLists.arm();
    } else {
        esdeGamelistAdoptWrites();      // what the gamelist writer finished while the layer was parked
        esdeGamelistFlush();            // to the writer; the lists below are read back once it is done
        mEsdePlayedOrphansDue = true;   // the home that handed over to this process may have left plays
        noted("edits");
        esdeStoreTick();
        noted("store");
        esdeMissingSetRecheck("home raised");   // OA-37: an ES-DE theme set missing at its load may be back
        noted("theme set");
    }
    // Re-apply the user's saved Theme Settings (wave colour, day/night, particles)
    // every time the overlay is raised, so the overlay wallpaper matches whatever
    // the user picked in the home XMB's Theme Settings - including changes made
    // AFTER this resident process started (persist props are only read once at
    // startup otherwise, leaving the overlay on the default wave).
    loadPs3ThemeSettings();
    noted("theme settings");

    // Reload Recently Played from disk on every raise. This resident overlay loaded
    // mXmbRecent once at startup; each game launch (this process AND the home DRM
    // nano's first launch) rewrites /data/system/nano_xmb_recent.list, so the
    // in-memory list drifts and the submenu showed a stale top entry / wrong index.
    // Re-reading here makes the list always reflect the most recently launched game.
    loadXmbRecent();
    noted("recently played");
    // In store mode the favourites and hidden games are the gamelists': while this process's own edits
    // wait for them or are being written, the files are older than its lists (they would come back as
    // they were), so they are read once the writer is done (esdeStoreTick).
    if (!listsLate) {
        loadCollections();
        noted("collections");
        if (esdeGamelistBusy()) mEsdeFlagsReloadDeferred = true;
        else overlayReloadFlags();
        noted("flags");
    }

    // Power-button raise over a running app: land on the Quick Menu (the GammaOS
    // legacy global actions) as the default category, mirroring the PS3 in-game XMB
    // opening on its system row. Only in scrim-over-app mode; when re-raised as the
    // post-exit launcher (wallpaper mode) keep the normal home category. Snap with no
    // rail animation and clear any leftover submenu / modal from a prior raise. The
    // Quick Menu is always the first category buildPs3Cats pushes (index 0).
    mRaiseReadMs = uptimeMillis() - readFromMs;
    overlayGpuUnpark();   // ensure the categories + their GPU assets exist before the snap
    // The Quick Menu's rows follow this raise's focus (Close Game / Close App, PLAN.md section 2.1).
    const int64_t rowsFromMs = uptimeMillis();
    quickMenuRefresh();
    mRaiseRowsMs = uptimeMillis() - rowsFromMs;
    int quickIdx = (mPs3QuickCatIdx >= 0) ? mPs3QuickCatIdx : 0;
    if (!mOverlayWallpaper && quickIdx < (int)mPs3Cats.size()) {
        mPs3Stack.clear();
        mEsdeRootMenu = false;
        mPs3DlgActive = false; mPs3BrightSlider = false;
        mMenuState = MENU_MAIN;   // start each scrim raise at a clean top-level menu state;
                                  // a stale MENU_APPS/RECENT here used to block Back-to-dismiss
        mPs3CatIdx  = quickIdx;
        mPs3ItemIdx = quickMenuLandingRow();   // after Close Game / Close App (D11)
        mPs3CatItemSel[mPs3CatIdx] = mPs3ItemIdx;
        mPs3AnimItem = (float)mPs3ItemIdx; mPs3ItemAnimStart = -1.0f; mPs3SubAnimStart = -1.0f;
        mPs3CatAnimActive = false; mPs3CatT = 1.0f; mPs3CatFromOffset = 0.0f;
    }
    if (mOverlayWallpaper) esdeReturnHome();   // raised as the launcher after an app exited
    if (mOverlayWallpaper) returnPlaceReadProp();   // review50: a search launch's place (XMB, Minima), taken here
    if (powerhold::raiseOpensQuickMenu(summon, mRaiseKind == overlaypause::RaiseKind::PowerHold, mOverlayWallpaper,
                                       mRaiseGoingHome) &&
        !quickMenuOpen())
        toggleQuickMenu();
    if (!mOverlayWallpaper) mAppsReturn = QsReturn();   // the menu was reset above
    if (summon == 2 && !mOverlayWallpaper) {
        openApplicationsView();
        mAppsSummoned = applicationsViewOpen();
    }

    // DSi theme, app-EXIT return only (wallpaper/launcher raise, app_launched=0): replay the
    // card-drop entrance cascade like a fresh home (user request), and reflect the Recently
    // Played reorder. A scrim raise OVER a running app (app_launched=1) does neither - the
    // menu just appears over the paused game. loadXmbRecent() above already reloaded the list
    // (the just-played game moved to the front); rebuild any open Recently Played level from it
    // so it shows the new order and lands on that game, and re-arm the intro so the cards drop.
    if (mOverlayWallpaper && mNdsTheme) {
        mNdsIntroStart = 0;   // renderNdsCarousel re-fires the DSi card-drop on the next frame
        bool rebuiltRecent = false;
        for (auto& lvl : mPs3Stack) {
            if (!lvl.items.empty() && lvl.items[0].kind == PS3_RECENT) {
                buildRecentSubmenu(lvl);   // rebuild from the freshly reloaded mXmbRecent
                lvl.sel = 0;               // the just-played game is now the front card
                rebuiltRecent = true;
            }
        }
        if (rebuiltRecent) {
            mNdsCamera = (float)ndsFocusSel();
            mNdsScrubbing = false; mNdsFlingVel = 0.0f; mNdsFastScroll = false;
            mPs3AnimItem = (float)ndsFocusSel(); mPs3ItemAnimStart = -1.0f;
        }
    }
}

// /proc/meminfo's MemAvailable in MB (GPU memory is counted in it: Panfrost's is plain RAM); -1 when it
// cannot be read.
static long overlayFreeRamMb() {
    char buf[1024];
    const int fd = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    const ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    const long kb = n > 0 ? lowmem::memAvailableKb(std::string(buf, (size_t)n)) : -1;
    return kb < 0 ? -1 : kb / 1024;
}

// The same for the menu behind the app, or what a host scenario says it is.
static long overlayRaiseRamMb() {
    const int said = property_get_int32("sys.gammaos.nano.raise_ram", -1);
    return said >= 0 ? said : overlayFreeRamMb();
}

bool NanoMenu::overlayNoWave() const {
    return overlayraise::lookHasNoWave(mMinimaTheme, mEsdeTheme, mEsdeSettingsMinima, mNdsTheme);
}

// The menu built behind the running app, or at an ES-DE home (homeAheadTick), in parts
// (NanoOverlayRaise.h's Ahead says when). What a raise needs comes first: the icons, the wave behind the
// glass, the menu itself. Then the wave's first picture (its shaders' last compile and its textures), over an
// app the Quick Menu's own (overlayRehearse), and the text pre-warm; a raise that comes before them does
// without. Every part only fills a cache or is done once, so parts may run again.
// With the small set (mSmallSet) everything up to the unseen picture is that set: the rows' icons alone, and
// the menu built with the others' names only (NanoIconLater.h), which come after it, one to a part.
bool NanoMenu::overlayAheadPart() {
    bool more = false;   // this phase has another part
    const bool noWave = mOverlayMode ? mSmallSet && overlayNoWave() : !homeMenuWave();   // covered: neither it nor its 21 MB
    switch (mAheadPhase) {
        case 0:
            if (mAheadAt == 0) initGlassIcons();
            else ps3LoadCatIcon(mAheadAt - 1);
            more = mAheadAt < 7;
            break;
        case 1:
            more = ps3MenuIconAhead(mAheadAt, mSmallSet);
            break;
        case 2: {
            lookWaveUpdate();
            if (noWave || !mLookWave) break;
            const bool ready = ps3bg::init(true);
            // Frozen as soon as it is ready, as overlayInitLayer's warm-up: a raise that finds it ready
            // (overlayGpuUnpark) does not freeze it again, and would draw it anew at every frame. The home
            // shows its wave moving.
            if (ready && mOverlayMode) ps3bg::setScrimWaveFreeze(true);
            more = !ready && mAheadAt < 2;
            break;
        }
        case 3:
            mPs3Xmb = true;   // as overlayInitLayer's warm-up
            if (!mOverlayMode && !mPs3MenuBuilt) mHomeMenuUnseen = true;
            if (mSmallSet) mIconsLater = true;
            initPs3Menu(false);
            if (mSmallSet) mIconsLater = false;
            break;
        case 4: {
            if (noWave) break;
            ps3::layoutComputeNative(mWidth, mHeight);
            static const float kIdentity[4] = {1.0f, 0.0f, 0.0f, 1.0f};   // offscreen: nothing is turned
            if (!mOverlayMode && mCurrentEffect == 22) ps3part::init();   // the visible wave's glitter
            if (ps3bg::ready() && (!mOverlayMode || property_get_bool("persist.gammaos.nano.overlay.wave", true)))
                ps3bg::render(mWidth, mHeight, 0.016f, kIdentity, false, /*compositeToScreen=*/false);
            break;
        }
        case kAheadRehearse:
            more = mOverlayMode && overlayRehearse(mAheadAt);
            break;
        case kAheadIcons: {
            if (!mSmallSet) break;
            mIconLater.stop();   // a raise's worker, long at its end: this thread makes them now, one by one
            if (mRestGone) {     // given back since the rows were made: their names again, in a part of its own
                mRestGone = false;
                mIconsLater = true;
                rebuildPs3CatsPreserveSel();
                mIconsLater = false;
                more = true;
                break;
            }
            iconlater::Made made;
            if (mIconLater.any() && mIconLater.next(&made)) iconLaterFill(made);
            more = mIconLater.any();
            break;
        }
        case kAheadText:
            more = ps3MenuWarmText(mAheadAt);
            break;
        default:
            mAheadPhase = -1;
            return false;
    }
    if (more) mAheadAt++;
    else if (mAheadPhase == kAheadRehearse) {
        mAheadPhase = mAheadThen;
        mAheadThen = kAheadIcons;
        mAheadAt = 0;
        return mAheadPhase >= 0;
    } else { mAheadPhase++; mAheadAt = 0; }
    return true;
}

// What the Quick Menu's picture depends on: another one is other text sizes, colours or programs. The ES-DE
// home lends its Quick Menu to Minima while it is open, which is the same look.
std::string NanoMenu::overlayLook() const {
    const bool esde = mEsdeTheme || mEsdeSettingsMinima;
    char b[160];
    snprintf(b, sizeof(b), "%d%d%d%d %d %d %dx%d %.3f %.3f %.0f %.0f %.0f %.0f", mNdsTheme ? 1 : 0, esde ? 1 : 0,
             mMinimaTheme && !esde ? 1 : 0, mPs3Xmb ? 1 : 0, (int)nanoGetLocale(), mPs3ColorIdx, mWidth, mHeight,
             mUserFontScale, mPs3UiScale, sDrmRotMat[0], sDrmRotMat[1], sDrmRotMat[2], sDrmRotMat[3]);
    return b;
}

static bool overlayRehearsalOn() { return property_get_bool("persist.gammaos.nano.raise.rehearse", true); }

// Only a parked overlay with nothing open on it. The DSi look is left out: its Quick Menu is its carousel,
// whose entrance, ring and music start as it is drawn.
bool NanoMenu::overlayMayRehearse() const {
    return overlayRehearsalOn() && mOverlayMode && !mOverlayShown && mPs3MenuBuilt && mPs3Xmb && !mNdsTheme
        && !mUiOnPanel && !mSetupWizardActive && !mOskOverApp && !mPromptUp && mMenuState == MENU_MAIN
        && !ndsInModal() && !ndsPlayerActive() && !mPspClockStandalone && !mPspClockOn && mPspClockReveal <= 0.0f;
}

// Members as they are now, put back at the end of the scope.
template <typename... T>
struct Kept {
    std::tuple<T&...> live;
    std::tuple<T...> was;
    explicit Kept(T&... t) : live(t...), was(t...) {}
    ~Kept() { live = was; }
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;
};

// Part `part` of the Quick Menu's first picture, drawn as a raise over this app would draw it, onto the canvas
// that nothing has shown yet and nothing presents: what that picture needs is compiled, uploaded and rastered
// then. The menu stands as it did before each part ends, so a summon finds nothing of it. true: more is left.
bool NanoMenu::overlayRehearse(int part) {
    const int quickIdx = mPs3QuickCatIdx >= 0 ? mPs3QuickCatIdx : 0;
    if (!overlayMayRehearse() || quickIdx >= (int)mPs3Cats.size()) return false;
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);
    if (!nanoseam::overlaylayer::ready()) return false;   // and its canvas is bound
    refreshUserFontScale();
    followCjkFace();
    const std::string look = overlayLook();
    const bool dirty = mDisplayDirty;
    const float activePad = ps3::gActivePad;
    const bool dialog = mPs3DlgActive;          // not a member that can be copied; the state is MENU_MAIN
    bool more = false;
    {
        const Kept where(mRaiseFocus, mOverlayWallpaper, mPs3Stack, mPs3OptActive, mPs3BrightSlider,
                         mPs3CatIdx, mPs3ItemIdx, mPs3CatItemSel, mEsdeRootMenu, mEsdeTheme,
                         mEsdeSettingsMinima, mMinimaTheme, mNdsAtRoot, mNdsCamera, mNdsScrubbing, mNdsFlingVel);
        const Kept moves(mPs3AnimItem, mPs3ItemAnimStart, mPs3ItemAnimFrom, mPs3SubAnimStart, mPs3SubDir, mPs3SubAnim,
                         mPs3CatAnimActive, mPs3CatT, mPs3CatFromOffset, mMinimaScroll, mMinimaSelAnim,
                         mMinimaPrevDepth, mMinimaTransStart, mMinimaTransDir, mMinimaSfxDepth, mMinimaSfxSel,
                         mListWrapSnap, mMinimaMarquee, mMinimaMarqueeKey, mMinimaMarqueeStart, mMinimaWantsFrame);
        const Kept frame(mFrameDt, mOverlayEnterStart, mOverlayEnterElapsed, mPs3ChromeIconReveal,
                         mPs3ChromeLabelReveal, mPs3ActivePad, mPs3DescLinesTarget, mPs3GlassValid, mPs3GlassBlurT,
                         mPs3ClockSpinSig, mPs3ClockSpinStart, mPs3ClockBarStamp, mClockSecondsShown);
        const Kept text(mTextOutlineMode, mTextOutlineRatio, mTextOutlineWidthMul, mPs3ShadowDir, mPs3ShadowAlpha,
                        mPs3ShadowStrength);
        const Kept hover(mCinfoAlpha, mCinfoDwellStart, mCinfoFocusKey, mFanartFrostTex);

        mOverlayWallpaper = false;
        mRaiseFocus = overlayResolveFocus(false);   // its rows: Close Game, the emulator's menu
        mEsdeRootMenu = false;
        if (part == 0) quickMenuRefresh();          // every raise makes them again
        quickMenuLand(quickIdx);
        mListWrapSnap = true;                       // Minima's list where it comes to rest, not on its way
        mFrameDt = 0.0f;                            // nothing moves on
        mOverlayEnterStart = -1.0f;                 // faded in: what is not to be seen is not drawn
        mPs3ChromeIconReveal = mPs3ChromeLabelReveal = 1.0f;

        // The frame as render() begins it.
        nanoTargetViewport(mWidth, mHeight);
        {
            const GLuint progs[] = {mShaderProgram, mTextProgram, mParticleProgram, mFxProgram, mXmbProgram};
            const GLint locs[] = {mLocRotation, mTextLocRotation, mParticleLocRotation, mFxLocRotation, mXmbLocRotation};
            for (int i = 0; i < 5; i++) {
                if (!progs[i]) continue;
                glUseProgram(progs[i]);
                glUniformMatrix2fv(locs[i], 1, GL_FALSE, sDrmRotMat);
            }
        }
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_BLEND);
        setUiBlend();
        mTouch.beginFrame();
        mGlyphAtlasReset = false;
        glyphAtlasRoom();
        setGlyphAtlasAA(false);
        ps3::layoutComputeNative(mWidth, mHeight);

        mRehearsal.begin(part, [] { return (long long)uptimeMillis(); }, mAhead.sliceMs());
        if (mMinimaTheme) renderMinima();
        else renderPs3Xmb();
        more = mRehearsal.end();

        mTouch.beginFrame();   // its touch zones were nobody's
        setGlyphAtlasAA(false);
    }
    ps3::gActivePad = activePad;
    mPs3DlgActive = dialog;
    if (!dirty) mDisplayDirty = false;
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);   // as a parked layer's canvas is
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_BLEND);
    if (more) return true;
    mLookSeen = look;
    ALOGI("overlay: the Quick Menu's first picture drawn unseen behind the app: %d things in %d parts",
          mRehearsal.drawn(), part + 1);
    property_set("sys.gammaos.nano.raise_ready", "drawn");
    return false;
}

bool NanoMenu::aheadSlice() {
    if (mAheadParts == 0) {
        mAheadFreeMb = overlayFreeRamMb();
        mAheadStartMs = uptimeMillis();
    }
    const int64_t startMs = uptimeMillis();
    int64_t partMs = startMs;
    const bool small = aheadSmall();   // the slice ends with the small set: the rest looks at the free RAM first
    bool left = true;
    do {
        left = overlayAheadPart();
        mAheadParts++;
        const int64_t t = uptimeMillis();
        mAheadLongestMs = std::max(mAheadLongestMs, t - partMs);
        partMs = t;
        // A part of the rehearsal fills a slice of its own.
    } while (left && partMs - startMs < mAhead.sliceMs() && mAheadPhase != mAheadHold && mAheadPhase != kAheadRehearse
             && aheadSmall() == small && aheadLeft());
    // The GPU's share of it (uploads, mipmaps, the glyphs' blits) done before the next slice, so it never
    // queues up in front of the game's frames or of the raise's first one.
    glFinish();
    const int64_t endMs = uptimeMillis();
    mAheadCpuMs += partMs - startMs;
    mAheadGpuMs += endMs - partMs;
    mAhead.ran(startMs, endMs, /*extra=*/mAheadPhase >= kAheadText);
    return left;   // of the whole menu, also where the rest waits for the menu to open
}

// One pass of the parked loop: a slice of the build when one is due, or the built set given back when
// RAM runs short. Once all is built this is a clock read, and a look at the free RAM every 5 s.
void NanoMenu::overlayAheadTick() {
    // render() does not run behind an app: the letters its texts wait for are taken over here, for the unseen
    // picture, a banner and the Control Center.
    const uint32_t fontNews = mFontNews;
    fontsTick();
    const bool letters = mFontNews != fontNews;
    if (letters) {   // a banner on the parked layer is drawn again, with its text
        mBannerDrawnGen = 0;
        mHudPark.redraw();
        mTouchVizPending = true;
    }
    const nanoseam::overlaylayer::AppBehind app = nanoseam::overlaylayer::appBehind();
    if (app == nanoseam::overlaylayer::AppBehind::NotAsked || !mOverlayGpuParked || !mOverlayGpuKept) return;
    overlayMemoryTick(app == nanoseam::overlaylayer::AppBehind::Up);
    if (letters && mAheadPhase == kAheadRehearse) {
        mAheadAt = 0;   // from the start: the parts before left those texts out
    } else if (letters && !mLookSeen.empty() && overlayMayRehearse()) {
        mAheadThen = mAheadPhase;
        mAheadPhase = kAheadRehearse;
        mAheadAt = mAheadParts = 0;
        mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
    }
    const bool small = aheadSmall();
    const auto due = mAhead.next(uptimeMillis(), app == nanoseam::overlaylayer::AppBehind::Up,
                                 aheadLeft(), overlayRaiseRamMb, small, aheadEarly());
    if (due == overlayraise::Ahead::Do::Nothing) {
        // All built that is built here, and the size or the turn has changed behind the app (it set another video mode, a monitor
        // came): the picture once more. Looked at with the free RAM's rhythm.
        const int64_t now = uptimeMillis();
        if (aheadLeft() || now < mLookCheckMs) return;
        mLookCheckMs = now + overlayraise::Ahead::kRamCheckKeptMs;
        if (app == nanoseam::overlaylayer::AppBehind::Up && overlayMayRehearse() &&
            overlayraise::rehearseAgain(mPs3MenuBuilt, true, mLookSeen, overlayLook())) {
            mAheadThen = mAheadPhase;
            mAheadPhase = kAheadRehearse;
            mAheadAt = mAheadParts = 0;
            mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
        }
        return;
    }
    if (due == overlayraise::Ahead::Do::Drop && mSmallSet) {
        ALOGW("overlay: under %ld MB of RAM free behind the app: the menu gives back all but its small set",
              overlayraise::Ahead::kDropMb);
        overlayGpuDropRest();
        return;
    }
    if (due == overlayraise::Ahead::Do::Drop) {
        ALOGW("overlay: under %ld MB of RAM free behind the app: the menu's working set is given back",
              overlayraise::Ahead::kDropMb);
        overlayGpuDrop();
        return;
    }
    // A summon meanwhile gets the build cap, not the 800 ms (NanoGpuStall.h): it is answered after this
    // slice, but a part can wait for the disk.
    // A part of the unseen picture is GL work and no load: a GPU section, so a game that holds the GPU then
    // has the CPU's menu up as fast as over any frame, not after the build cap's 6 s.
    const bool drawing = mAheadPhase == kAheadRehearse;
    nanorescue::BuildScope build(drawing ? nullptr : mHb, overlayNowNs);
    nanorescue::GpuSub unseen(drawing ? mHb : nullptr, overlayNowNs());
    // Below the game's threads while it lasts, where the raise's own priority can be had back after it.
    const pid_t tid = (pid_t)syscall(SYS_gettid);
    errno = 0;
    const int nice = getpriority(PRIO_PROCESS, tid);
    struct rlimit lim = {};
    const bool lower = errno == 0 && (geteuid() == 0 || (getrlimit(RLIMIT_NICE, &lim) == 0 &&
                                                          (lim.rlim_cur == RLIM_INFINITY || (long)lim.rlim_cur >= 20 - nice)));
    if (lower) setpriority(PRIO_PROCESS, tid, 10);
    const bool left = aheadSlice();
    unseen.end(overlayNowNs());
    if (lower && setpriority(PRIO_PROCESS, tid, nice) != 0)
        ALOGW("overlay: render thread priority not restored: %s", strerror(errno));
    if (small && !aheadSmall())
        ALOGI("overlay: the menu's small set built behind the app: %d parts in %lld ms, RAM free %ld MB before, "
              "%ld MB now", mAheadParts, (long long)(uptimeMillis() - mAheadStartMs), mAheadFreeMb, overlayFreeRamMb());
    if (small && app == nanoseam::overlaylayer::AppBehind::Starting && mAheadPhase == kAheadRehearse)
        property_set("sys.gammaos.nano.raise_ready", "parts");   // all but the picture, before the app's own
    if (!left) aheadLogBuilt("behind the app");
    if (!left) overlayMemoryNote("with the menu built behind the app");
}

void NanoMenu::aheadLogBuilt(const char* where) const {
    if (mSmallSet) property_set("sys.gammaos.nano.raise_rest", "built");
    ALOGI("overlay: menu built %s: %d parts in %lld ms (work %lld ms, longest part %lld ms, "
          "waits for the GPU %lld ms), RAM free %ld MB before, %ld MB now",
          where, mAheadParts, (long long)(uptimeMillis() - mAheadStartMs), (long long)mAheadCpuMs,
          (long long)mAheadLongestMs, (long long)mAheadGpuMs, mAheadFreeMb, overlayFreeRamMb());
}

// Only where the overlay is new for each app (Linux). One that stays builds it once, and leaves a small device
// to its loading app.
bool NanoMenu::aheadEarly() const {
    return aheadSmall() && mAheadPhase < kAheadRehearse && nanoseam::overlaylayer::endsWithApp();
}

// The open menu's own loop: the text of its submenus (CU-QUICK-RAISE-8). Behind the running game it took a
// fifth of the GPU for ten seconds and more; here the game is paused. One that runs on under the menu (Dual
// Screen, or the pause switched off) is left alone here too. Only once the raise is over (its picture, its
// lists, the icons, which a worker makes) and nothing moves; the next press comes first. A submenu opened
// before it is done draws its text as it comes.
void NanoMenu::overlayRestTick() {
    if (!mOverlayMode || !mOverlayShown || mOverlayGpuParked || mAheadPhase < kAheadIcons || !mPs3MenuBuilt) return;
    if (!mRaiseNotes.over || mOverlayEnterStart >= 0.0f || mLateLists.pending() || mIconLater.any()) return;
    const bool gameRuns = !mOverlayWallpaper && mRaiseFocus.kind != nanofocus::FocusKind::None
        && (!mGameHold.holds(overlaypause::kReasonMenu) || mGameLetRun);
    if (gameRuns) return;
    if (!mRestOpen) {
        mRestOpen = true;
        mAhead = overlayraise::Ahead(overlayraise::Ahead::kHomePace);   // the next park sets the game's again
        mAhead.opened();
        if (mAheadPhase == kAheadIcons) mAheadPhase = kAheadText;
        mAheadAt = mAheadParts = 0;
        mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
    }
    const int64_t now = uptimeMillis();
    const bool still = now >= std::max<int64_t>(mLastInputMs, mLastPointerMs) + overlayraise::kHomeStillMs
        && mNavHeldDir == NavDir::None && !mTouchDown && !mTouch.flinging() && !mTouch.tracking()
        && !mOverlayLaunchPending && !mOskOverApp && !mPromptUp && !ndsInModal() && !ndsPlayerActive()
        && !(mNdsTheme && mNdsIntroStart > 0 && now - mNdsIntroStart <= 3000);   // the DSi look's entrance
    if (mAhead.next(now, still, /*left=*/true, overlayRaiseRamMb) != overlayraise::Ahead::Do::Part) return;
    // A GPU that hangs here, in an upload or at the end, is told to nano-rescue as one that hangs in render().
    nanorescue::GpuSub shown(mHb, overlayNowNs());
    const bool left = aheadSlice();
    shown.end(overlayNowNs());
    if (!left) aheadLogBuilt("while it was open");
}

// --- what the menu draws from, in RAM ---------------------------------------------------------------
// NanoMenuMemory.h. Every step but the drawing is a thread's own; this one hands them out and takes the answers.

int NanoMenu::overlayLockCapMb() {
    const std::string mem = menumemory::readAll("/proc/meminfo");
    return menumemory::lockCapMb(property_get_int32("persist.gammaos.nano.raise.lock_mb", menumemory::kLockSetMb),
                                 menumemory::kbOf(mem, "MemTotal"), menumemory::kbOf(mem, "SwapTotal"));
}

static void overlayQuietThread() {
    nanoThreadNormalPriority();   // not the render thread's class
    setpriority(PRIO_PROCESS, (pid_t)syscall(SYS_gettid), 19);
}

void NanoMenu::overlayMemoryTick(bool up) {
    sParkedOverApp.store(true, std::memory_order_relaxed);
    // Once a park, when the build rests: what it and the open menu freed goes back, and what is left is logged.
    // Also where the build waits for RAM: the app is short of it then.
    if (mHeapDue && up && (mAhead.refused(aheadSmall()) ||
                           (mPs3MenuBuilt && !mAhead.busy(aheadLeft(), aheadSmall())))) {
        mHeapDue = false;
        std::thread([first = !mRestNoted] {
            nanoThreadNormalPriority();   // not idle priority: the render thread may wait for the heap's lock
            menumemory::giveBackFreed();
            overlayMemoryNote("at rest behind the app", first);
        }).detach();
        mRestNoted = true;
    }
    if (mLockCapMb <= 0) return;
    using Do = menumemory::KeepSteps::Do;
    if (!mKeep) mKeep = std::make_shared<OverlayKeep>();
    switch (const int said = mKeep->answer.exchange(OverlayKeep::kNone)) {
        case OverlayKeep::kNone: break;
        case OverlayKeep::kPrepared: mKeepSteps.prepared(true, false); break;
        case OverlayKeep::kStopped: mKeepSteps.prepared(true, true); break;
        case OverlayKeep::kRefused:
            mKeepSteps.prepared(false, false);
            ALOGW("overlay: the Quick Menu's memory is not kept in RAM: %s", strerror(mKeep->keeper.why()));
            property_set("sys.gammaos.nano.raise_lock", "refused");
            break;
        case OverlayKeep::kFits:
        case OverlayKeep::kOver:
            mKeepSteps.checked(said == OverlayKeep::kFits);
            if (said == OverlayKeep::kFits)
                ALOGI("overlay: the Quick Menu's memory is kept in RAM: %ld MB locked, %d allowed",
                      mKeep->lockedMb.load(), mLockCapMb);
            else
                ALOGW("overlay: the Quick Menu's memory takes more than %d MB: nothing is locked", mLockCapMb);
            property_set("sys.gammaos.nano.raise_lock", said == OverlayKeep::kFits ? "kept" : "over");
            break;
    }
    // Once the build rests, so that its text and icons, which no first picture needs, are paged out with the rest.
    const bool ready = up && mPs3MenuBuilt && !mLookSeen.empty() && !mAhead.busy(aheadLeft(), aheadSmall());
    switch (mKeepSteps.next(ready)) {
        case Do::Nothing: break;
        case Do::Prepare:
            mKeep->stop = false;
            std::thread([keep = mKeep] {
                overlayQuietThread();
                const bool ok = keep->keeper.prepare(keep->stop);
                keep->answer = !ok ? OverlayKeep::kRefused : keep->stop ? OverlayKeep::kStopped : OverlayKeep::kPrepared;
            }).detach();
            break;
        case Do::Draw:
            if (!overlayMayRehearse()) break;
            mAheadThen = mAheadPhase;
            mAheadPhase = kAheadRehearse;
            mAheadAt = mAheadParts = 0;
            mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
            break;
        case Do::Check:
            std::thread([keep = mKeep, cap = mLockCapMb] {
                overlayQuietThread();
                const long mb = keep->keeper.check(cap);
                keep->lockedMb = mb;
                keep->answer = mb >= 0 ? OverlayKeep::kFits : OverlayKeep::kOver;
            }).detach();
            break;
    }
}

// The function button goes down over an app: what the menu draws from and is not in RAM is read in meanwhile,
// by two threads, as the menu opens when the button is let go. Nothing of the menu itself is touched here.
void NanoMenu::overlayPressWatch() {
    static bool sStarted = false;
    const nanoseam::overlaylayer::PressKeys keys = nanoseam::overlaylayer::pressKeys();
    if (sStarted || !keys.down || !property_get_bool("persist.gammaos.nano.raise.press", true)) return;
    sStarted = true;
    std::thread([keys] {
        nanoThreadNormalPriority();
        const auto down = [&] { return property_get_int32(keys.down, 0) == 1; };
        const auto clean = [&] { return keys.clean && property_get_int64(keys.clean, 0) > 0; };
        const prop_info* pi = nullptr;
        uint32_t serial = 0, all = 0;
        bool was = false;
        menumemory::Press press;
        for (;;) {
            if (!pi) pi = __system_property_find(keys.down);
            if (!__system_property_wait(pi, pi ? serial : all, pi ? &serial : &all, nullptr)) {
                usleep(250000);
                continue;
            }
            const bool is = down();
            if (is == was) continue;
            was = is;
            if (!is) continue;
            const long swapKb = overlaySwappedKb();
            if (!press.begin(uptimeMillis(), sParkedOverApp.load(std::memory_order_relaxed), swapKb)) continue;
            const std::vector<menumemory::Range> ranges = menumemory::choose(menumemory::readAll("/proc/self/maps"));
            std::atomic<bool> go{true};
            std::atomic<int> left{2};
            std::thread readers[2];
            for (int i = 0; i < 2; i++)
                readers[i] = std::thread([&, i] {
                    menumemory::touch(ranges, i, 2, [&] { return go.load(std::memory_order_relaxed); });
                    left--;
                });
            const int64_t fromMs = uptimeMillis();
            while (left > 0) {
                was = down();
                if (!press.goOn(was, clean())) go = false;
                usleep(4000);
            }
            for (std::thread& t : readers) t.join();
            ALOGI("overlay: the function button is down: %ld MB of the menu was out of RAM, %s after %lld ms",
                  swapKb / 1024, go ? "read in" : "another hotkey: left", (long long)(uptimeMillis() - fromMs));
            property_set("sys.gammaos.nano.raise_press", go ? "read" : "left");
        }
    }).detach();
}

int64_t NanoMenu::overlayAheadWaitMs(int64_t idleMs) const {
    if (!mOverlayGpuParked || !mOverlayGpuKept) return idleMs;
    return mAhead.waitMs(uptimeMillis(), aheadLeft(), idleMs, aheadSmall(), aheadEarly());
}

// --- the same at an ES-DE home ---------------------------------------------------------------------
// That home draws none of Nano's own menu, so its first Quick Menu built the menu on the press: 1.0 to
// 1.3 s on the RG ARC-D, and again after every game, as the home is a new process then (2026-12-28).
// It is built here meanwhile, once the start is over and whenever the home stands still. The icons'
// pictures and the wave's file are workers' work; GL stays on this thread.

// The page lock (NanoPageLock.h) reads every mapped file in: the build waits until it is through.
std::atomic<bool> gHomePagesLocked{false};

// overlayFreeRamMb, or what a host scenario says it is.
static long homeFreeRamMb() {
    const int said = property_get_int32("sys.gammaos.nano.home_ahead_ram", -1);
    return said >= 0 ? said : overlayFreeRamMb();
}

// The Quick Menu opened here shows the wave (waverules::homeMenuShowsWave). From the settings
// themselves: the members are read with the menu.
bool NanoMenu::homeMenuWave() const {
    const bool chosen = property_get_bool("persist.gammaos.nano.ps3xmb.wave_explicit", false)
                     && property_get_bool("persist.gammaos.nano.ps3xmb.wave", true);
    return waverules::homeMenuShowsWave(chosen, minimaSolidBg(nullptr, nullptr, nullptr));
}

bool NanoMenu::homeAheadLeft() const { return mAheadPhase >= 0 || mIconLater.any(); }

int64_t NanoMenu::homeAheadReadyMs() const {
    return overlayraise::homeReadyMs(mHomeUpMs, std::max<int64_t>(mLastInputMs, mLastPointerMs),
                                     mEsdeTheme ? mEsdeWantsFastFrame : mMinimaWantsFrame);
}

bool NanoMenu::homeAheadMay(int64_t nowMs) {
    return (mEsdeTheme || mEsdeSettingsMinima) && gHomePagesLocked.load(std::memory_order_relaxed)
        && mHomeUpMs != 0 && nowMs >= homeAheadReadyMs()
        && !mSetupWizardActive && !mBootScreenActive
        && mNavHeldDir == NavDir::None && !mTouchDown && !mTouch.flinging() && !mTouch.tracking()
        && !ndsInModal() && !ndsPlayerActive();
}

void NanoMenu::homeAheadBegin() {
    if (mHomeAheadBegun) return;
    mHomeAheadBegun = true;
    mAhead = overlayraise::Ahead(overlayraise::Ahead::kHomePace);
}

void NanoMenu::homeAheadTick() {
    if (mOverlayMode) return;
    if (mWaitForRelease || mLaunchFadeStart != 0 || mLaunchPending || mShowLaunchBusy || mExitRequested) {
        homeAheadLetGo();
        return;
    }
    if (mHomeWasParked) {   // back from an app: what is left, or was given back meanwhile
        mHomeWasParked = false;
        mAhead.parked();
        mHomeAheadDone = false;
    }
    if (mHomeAheadDone) return;
    homeAheadBegin();
    const bool left = homeAheadLeft();
    if (!left && !mHomeMenuUnseen) { mHomeAheadDone = true; return; }
    const int64_t now = uptimeMillis();
    // Built, and not opened yet: only the free RAM is looked at, every 5 s in passes made anyway.
    const auto due = mAhead.next(now, !left || homeAheadMay(now), left, homeFreeRamMb);
    if (due == overlayraise::Ahead::Do::Nothing) return;
    if (due == overlayraise::Ahead::Do::Drop) {
        homeAheadDrop();
        return;
    }
    if (mAheadParts == 0) property_set("sys.gammaos.nano.home_menu", "building");
    const bool wave = homeMenuWave();
    if (wave && mAheadPhase >= 0 && mAheadPhase <= 2 && !ps3bg::ready()) ps3bg::prepareSeq();   // once, or again after a park
    mIconLater.start();   // they may have been let go of
    iconLaterUpload(2);
    mAheadHold = property_get_int32("sys.gammaos.nano.home_ahead_hold", -2);   // a host scenario: no part of this kind yet
    if (mAheadPhase >= 0 && mAheadPhase != mAheadHold && !(mAheadPhase == 2 && wave && ps3bg::preparingSeq())) {
        mIconsLater = true;
        aheadSlice();
        mIconsLater = false;
    } else {
        mAhead.ran(now, uptimeMillis());   // a rest while the workers finish
    }
    if (homeAheadLeft()) return;
    mIconLater.stop();
    homeAheadLog("built");
    property_set("sys.gammaos.nano.home_menu", wave || ps3bg::ready() ? "built with the wave" : "built");
}

// Too little RAM is free: the work stops, and a menu nobody has opened is given back; the next press
// makes it anew. One in use keeps its pictures, and the ones it has not got yet come as they are drawn.
void NanoMenu::homeAheadDrop() {
    mHomeAheadDone = true;
    mIconLater.stop();
    mIconLater.forgetMade();
    ps3bg::dropPreparedSeq();
    const bool unused = (!mPs3MenuBuilt || mHomeMenuUnseen) && mEsdeTheme && mPs3Stack.empty() && !ndsInModal();
    if (unused) {
        menuIconsFree();
        if (mCurrentEffect == 22 && !ps3bg::still()) ps3bg::shutdown();   // another effect's home keeps it for the glass (render)
        mPs3Cats.clear();
        mPs3CatIdx = mPs3QuickCatIdx = mPs3SettingsCatIdx = -1;
        mPs3MenuBuilt = mHomeMenuUnseen = false;
        mAheadPhase = mAheadAt = 0;
    }
    homeAheadLog(unused ? "given back, too little RAM is free" : "stopped, too little RAM is free");
    mAheadParts = 0;   // the next build's log line counts anew
    mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
    property_set("sys.gammaos.nano.home_menu", unused ? "given back" : "stopped");
}

// A game starts, or the home ends: the workers stop after what they are at, and nothing waits for them.
void NanoMenu::homeAheadLetGo() {
    mIconLater.letGo();
    ps3bg::stopPreparingSeq();
}

// A home that waits behind an app (Android): no work there, and a menu nobody opened is the app's RAM
// when that runs short.
void NanoMenu::homeAheadParked() {
    mHomeWasParked = true;
    mIconLater.stop();
    ps3bg::dropPreparedSeq();
    if (mHomeAheadDone || !mHomeAheadBegun || (mPs3MenuBuilt && !mHomeMenuUnseen)) return;
    if (mAhead.next(uptimeMillis(), true, /*left=*/false, homeFreeRamMb) == overlayraise::Ahead::Do::Drop)
        homeAheadDrop();
}

void NanoMenu::homeAheadLog(const char* what) const {
    ALOGI("home: menu ahead: %s: %d parts in %lld ms (work %lld ms, longest part %lld ms, waits for the GPU "
          "%lld ms), %lld ms after the first frame, RAM free %ld MB before, %ld MB now",
          what, mAheadParts, (long long)(mAheadParts ? uptimeMillis() - mAheadStartMs : 0), (long long)mAheadCpuMs,
          (long long)mAheadLongestMs, (long long)mAheadGpuMs, (long long)(uptimeMillis() - mHomeUpMs),
          mAheadFreeMb, overlayFreeRamMb());
}

// How long an idle home may sleep. Once the page lock is through it is up in time for the build; the
// lock itself wakes it (threadLoop).
int64_t NanoMenu::homeAheadWaitMs(int64_t idleMs) const {
    if (mHomeAheadDone || mOverlayMode || !homeAheadLeft()) return idleMs;
    const int64_t now = uptimeMillis(), ready = homeAheadReadyMs();
    if ((mEsdeTheme || mEsdeSettingsMinima) && gHomePagesLocked.load(std::memory_order_relaxed) && now < ready)
        return std::min(idleMs, ready - now);
    return mAhead.waitMs(now, true, idleMs);
}

// The Quick Menu is asked for at the home. pressMs: when the key was let go, by its own stamp; what: that,
// or the power hold.
void NanoMenu::homePressNote(int64_t pressMs, const char* what) {
    if (mOverlayMode) return;
    mHomePress = HomePress();
    mHomePress.pressMs = pressMs;
    mHomePress.readMs = uptimeMillis();
    mHomePress.what = what;
    mHomePress.icons = mIconsNow;
    mHomePress.found = !mPs3MenuBuilt ? (mAheadParts > 0 ? "partly built ahead" : "not built")
                       : mHomeMenuUnseen ? (homeAheadLeft() ? "nearly ready" : "ready") : "in use";
}

// The stamp of the event read last, in uptimeMillis's time.
int64_t NanoMenu::lastEventMs() const {
    struct timespec real = {};
    clock_gettime(CLOCK_REALTIME, &real);
    const int64_t now = uptimeMillis();
    return now - overlayraise::eventAgeMs(mLastEventStampMs, (int64_t)real.tv_sec * 1000 + real.tv_nsec / 1000000, now);
}

// After a frame of the home: how long that press took to show the Quick Menu, and where the time went.
void NanoMenu::homePressLog() {
    const HomePress p = mHomePress;
    mHomePress.pressMs = 0;
    if (mPs3Stack.empty() && !quickMenuOpen()) return;   // something else took the press, or it closed the menu
    ALOGI("home: Quick Menu %lld ms after %s: read after %lld ms, menu %s, set-up %lld ms, %d icons finished for "
          "the picture, wave %s",
          (long long)(uptimeMillis() - p.pressMs), p.what, (long long)(p.readMs - p.pressMs), p.found,
          (long long)p.setupMs, mIconsNow - p.icons, ps3bg::ready() ? "ready" : "not loaded");
    property_set("sys.gammaos.nano.home_menu_found", p.found);
}

// 3 GB of RAM or more: the park keeps the XMB's GPU working set (see overlayGpuPark).
bool NanoMenu::overlayRoomy() {
    static const bool roomy = [] {
        struct sysinfo si = {};
        return sysinfo(&si) == 0 && (unsigned long long)si.totalram * si.mem_unit >= (3ULL << 30);
    }();
    return roomy;
}

// Drop the XMB GPU working set while the overlay is parked behind a foreground app.
// Runs on the render thread with the GL context current. Everything freed here comes
// back on demand: the maps are lazy caches that refill on a miss, the wave keyframes
// reload on the next live wave frame, the blur scratch on the next capture, and the
// category icons (whose handles buildPs3Cats copied into the Ps3Cat entries) are
// reloaded plus the categories rebuilt by overlayGpuUnpark before the next raise.
// Kept alive on purpose: the glyph atlas, the 21 base console icons, the glass shader
// program with its two tiny support textures, the Control Center static cache and the
// wave scene FBOs, so the bottom-panel Control Center keeps rendering identically.
void NanoMenu::overlayGpuPark() {
    if (mOverlayGpuParked) return;
    mOverlayGpuParked = true;
    esdeOverlayCloseAll();   // frees the media viewer's texture
    esdeBackdropFree();      // the ES-DE menu's picture of a home that is another one at the next raise
    esdeBgVideoStop();       // and a theme or game video (and its sound) behind the app
    // A device with room (3 GB or more: the Cube has 8) keeps the XMB's GPU working set and its heap
    // across the park. Dropping them is for the 1 GB RG DS (a launching game starved of memory), but it
    // made every raise rebuild the icons, bevel maps and wave keyframes: 1.1 to 1.6 s from the button to
    // the Quick Menu on the Cube (measured with simpleperf, the render thread).
    // Where the menu is built ahead behind the app (overlayAheadTick; Linux, whose overlay is a new
    // process at every launch), it is the free RAM that decides, not the device's size, and it is looked
    // at again while the app runs. The RG ARC-D (2 GB) rebuilt everything at every raise: 2.25 s.
    // With the small set on (persist.gammaos.nano.raise.small_set; Android too, under 3 GB as well) a park
    // with little RAM free gives back all but that set, and the rest is built again when there is room.
    mAhead = overlayraise::Ahead();   // the game's pace, and everything asked anew
    mRestOpen = false;
    mRestBehind = property_get_bool("persist.gammaos.nano.raise.rest_behind", false);
    mIconLater.letGo();
    const bool ahead = nanoseam::overlaylayer::appBehind() != nanoseam::overlaylayer::AppBehind::NotAsked;
    mSmallSet = ahead && overlaySmallSetOn();
    mLockCapMb = ahead ? overlayLockCapMb() : 0;
    mKeepSteps.parked();
    if (ahead) overlayPressWatch();
    if (ahead) {
        const long freeMb = overlayRaiseRamMb();
        const bool launching = mPs3MenuBuilt && !nanoseam::overlaylayer::endsWithApp()
            && nanoseam::overlaylayer::appBehind() != nanoseam::overlaylayer::AppBehind::Up
            && !property_get_bool("persist.gammaos.nano.raise.keep_at_launch", false);
        const bool keepAll = overlayraise::Ahead::keepAll(overlayRoomy(), freeMb, launching);
        mHeapDue = true;
        if (keepAll || mSmallSet) {
            mOverlayGpuKept = true;
            esdeArtCancelAll();
            if (launching && keepAll) {   // a roomy device: the pictures drawn last are enough for the way back
                const size_t before = mEsdeArtUse.bytes();
                esdeArtDelete(mEsdeArtUse.downTo(esdeart::Use::kBehindAppBytes));
                if (before != mEsdeArtUse.bytes())
                    ALOGI("overlay: the theme's pictures: %zu of %zu MB kept behind the app",
                          mEsdeArtUse.bytes() >> 20, before >> 20);
            }
            if (!keepAll) {
                overlayGpuDropRest();
                // The app that starts needs the RAM now.
                if (overlayraise::Ahead::pageOut(keepAll, freeMb)) overlayPageOutSelf();
                else menumemory::giveBackFreed();
            }
            // Built, but no picture of it in the look it has now (another theme, language or size since).
            if ((mAheadPhase < 0 || mAheadPhase >= kAheadIcons) && overlayRehearsalOn() &&
                overlayraise::rehearseAgain(mPs3MenuBuilt, true, mLookSeen, overlayLook())) {
                mAheadPhase = kAheadRehearse;
                mAheadThen = kAheadIcons;
                mAheadAt = mAheadParts = 0;
                mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
            } else if (mAheadPhase < 0 && mIconLater.any()) {   // icons given back, and not drawn since
                mAheadPhase = kAheadIcons;
                mAheadAt = mAheadParts = 0;
                mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
            }
            glFlush();
            ALOGI("overlay: parked, XMB GPU working set kept (%ld MB of RAM free)%s", freeMb,
                  keepAll ? "" : ": its small set");
            return;
        }
    } else if (overlayRoomy()) {
        mOverlayGpuKept = true;
        esdeArtCancelAll();   // no art decoding behind the game
        glFlush();
        ALOGI("overlay: parked, XMB GPU working set kept (roomy device)");
        return;
    }
    overlayGpuDrop();
}

// Frees the menu's icons and normal maps: the lazy caches, but for what an open level shows (keepSmall: and
// the small set's). The columns' rows hold freed names then, until the raise makes them again.
void NanoMenu::menuIconsFree(bool keepSmall) {
    // The open submenu levels (mPs3Stack) are NOT rebuilt on the raise: their items keep the
    // icon and normal-map handles they were built with, by value. Freeing those left every icon
    // of the open level black after returning from an app, and once GL handed the freed ids to
    // new textures an icon could even show an unrelated image (the XMB background), until the
    // user left and re-entered the level. Keep every texture an open level references (with its
    // cache entry, so the caches stay coherent); it is only the open level's icons.
    std::set<GLuint> live;
    for (const auto* st : {&mPs3Stack, &mAppsReturn.stack, &mQsReturn.stack})   // and the stacks restored later
        for (const auto& lvl : *st)
            for (const auto& it : lvl.items) {
                if (it.iconTex) live.insert(it.iconTex);
                if (it.nmapTex) live.insert(it.nmapTex);
            }
    if (keepSmall) ps3SmallSetTextures(&live);
    auto keep = [&live](GLuint t) { return t == 0 || live.count(t) != 0; };
    auto dropMap = [this, &keep](auto& m) {
        for (auto it = m.begin(); it != m.end();) {
            if (keep(it->second)) { ++it; continue; }
            iconTexDelete(it->second);
            it = m.erase(it);
        }
    };
    dropMap(mPs3NmapByIcon);
    dropMap(mPs3IconTexByIndex);
    dropMap(mPs3BevelByIconIdx);
    dropMap(mGpGlassNmaps);
    for (auto it = mPs3IconRefCache.begin(); it != mPs3IconRefCache.end();) {
        // An entry an open level still draws stays whole (its icon and its normal map).
        if (keep(it->second.first) && keep(it->second.second)) { ++it; continue; }
        // The failure entries alias a base console icon + its bevel (not owned here);
        // the bevel map above already dropped the bevel, the base icon stays.
        if (it->second.first && it->second.first != mIconTextures[16] && !keep(it->second.first))
            iconTexDelete(it->second.first);
        if (it->second.second && !keep(it->second.second))
            iconTexDelete(it->second.second);
        it = mPs3IconRefCache.erase(it);
    }
    dropMap(mPs3AppIcons);
    // The category icons are reloaded by overlayGpuUnpark (ps3LoadCatIcons), which also
    // replaces any handle kept here; remember them so it can repoint the open levels.
    for (int i = 0; i < 7; i++) {
        if (mPs3CatTex[i] && !keep(mPs3CatTex[i])) {
            iconTexDelete(mPs3CatTex[i]);
            mPs3CatTex[i] = 0;
        }
        if (keepSmall) continue;
        mParkedCatTex[i] = mPs3CatTex[i];   // non-zero only when an open level holds it
        mPs3CatNmap[i] = 0;   // owned by mPs3NmapByIcon, handled above
    }
}

// What is not the small set goes back: overlayGpuDrop's list, but for the wave's picture without its keyframes
// (render() shows the frozen one), the glass, and the Quick Menu's icons. The menu stays built.
void NanoMenu::overlayGpuDropRest() {
    overlayGpuFree(/*keepSmall=*/true);
    glFlush();
    mRestGone = mPs3MenuBuilt;
    if (mAheadPhase < 0 || mAheadPhase > kAheadIcons) {   // built again when there is room (after a park)
        mAheadPhase = kAheadIcons;
        mAheadAt = mAheadParts = 0;
        mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
    }
    mAheadThen = kAheadIcons;   // also after a picture being drawn again just now
    property_set("sys.gammaos.nano.raise_rest", "given back");
}

void NanoMenu::overlayGpuDrop() {
    mOverlayGpuKept = false;
    // What was built ahead goes too: from the start again behind a later park, unless the menu itself
    // is built (then the next raise brings the rest back, as on every raise after a drop).
    mAheadPhase = mPs3MenuBuilt ? -1 : 0;
    mAheadThen = kAheadIcons;
    mAheadAt = mAheadParts = 0;   // and the log line's counts
    mAheadCpuMs = mAheadGpuMs = mAheadLongestMs = 0;
    mLookSeen.clear();
    overlayGpuFree(/*keepSmall=*/false);
    glFlush();
    ALOGI("overlay: parked, XMB GPU working set dropped");
    overlayPageOutSelf();
}

// The GPU's share of a drop.
void NanoMenu::overlayGpuFree(bool keepSmall) {
    // The keyframes only once the picture they make is there: it is what the small set's glass shows.
    if (!keepSmall || ps3bg::workTex() != 0) ps3bg::freeWaveSeq();
    if (mOverlayBgTex) { glDeleteTextures(1, &mOverlayBgTex); mOverlayBgTex = 0; }
    freeGlassScratch();
    glassScratchFree();
    scraperFreeBoxart();
    mpClearAlbumArt();
    photoFreeCovers();
    for (const GLuint t : mVidPosters.clear()) glDeleteTextures(1, &t);
    iconGridResetCache();
    menuIconsFree(keepSmall);
    esdeArtCancelAll();
    for (auto& kv : mEsdeTexCache) if (kv.second) glDeleteTextures(1, &kv.second);
    mEsdeTexCache.clear();
    mEsdeArtUse.clear();
    for (auto& kv : mEsdeSvgCache) if (kv.second.tex) glDeleteTextures(1, &kv.second.tex);
    mEsdeSvgCache.clear();
    for (auto& kv : mEsdeAnimCache) for (GLuint t : kv.second.frames) if (t) glDeleteTextures(1, &t);
    mEsdeAnimCache.clear();
    for (int p = 0; p < 2; p++) {
        if (mNdsFxFbo[p]) { glDeleteFramebuffers(1, &mNdsFxFbo[p]); mNdsFxFbo[p] = 0; }
        if (mNdsFxTex[p]) { glDeleteTextures(1, &mNdsFxTex[p]); mNdsFxTex[p] = 0; }
        mNdsFxW[p] = mNdsFxH[p] = 0;
    }
    if (mPs3TzHeaderTex) { glDeleteTextures(1, &mPs3TzHeaderTex); mPs3TzHeaderTex = 0; }
    // DSi theme sprites + the 36 launch ring frames: ensureNdsAssets / ensureNdsRing are
    // one-shot loaders on the render paths, so clearing their guards reloads on demand.
    for (GLuint* t : {&mNdsFrameTex, &mNdsTileTex, &mNdsPhotoTex, &mNdsBattTex})
        if (*t) { glDeleteTextures(1, t); *t = 0; }
    mNdsTexLoaded = false;
    for (int i = 0; i < 36; i++)
        if (mNdsRingTex[i]) { glDeleteTextures(1, &mNdsRingTex[i]); mNdsRingTex[i] = 0; }
    mNdsRingLoaded = false;
    // The wave scene (shaders, gradient/work/half FBOs, geometry): a freshly started
    // overlay behind an app never initialises it either, so the parked Control Center
    // already renders without it in the common case; overlayGpuUnpark re-inits it.
    if (!keepSmall) ps3bg::shutdown();
    // The 21 console icons stay: every built item (the root columns AND any open list
    // level) holds their texture handles by value, so freeing and reloading them here
    // left the open level's system and box art tiles blank until the user re-entered
    // the category (2026-09-26). Not worth the 7 MB.
}

// Rebuild what overlayGpuPark dropped, before the overlay draws again. The XMB
// hierarchy itself (initPs3Menu) is only built here if it never was (the warm-up is
// skipped while an app is in front on a device under 3 GB); otherwise reload the
// category icons and rebuild the categories so the Ps3Cat/Ps3Item handle copies are
// fresh. Everything else refills lazily as it is drawn.
void NanoMenu::overlayGpuUnpark() {
    const int64_t startMs = uptimeMillis();
    mRaiseNotes.drawnBefore = mPs3MenuBuilt && (!mOverlayGpuParked || mOverlayGpuKept) && mLookSeen == overlayLook();
    mRaiseFound = !mPs3MenuBuilt ? (mAheadParts > 0 ? "partly built ahead" : "not built")
                  : !mOverlayGpuParked ? "in use" : mOverlayGpuKept ? "ready" : "its working set dropped";
    if (!mPs3MenuBuilt) {
        // The first raise's menu build: seconds of CPU work, no frame meanwhile (NanoGpuStall.h's
        // build cap applies, not the 800 ms).
        nanorescue::BuildScope build(mHb, overlayNowNs);
        // Where the menu is built ahead, a raise that comes before it is done leaves the text pre-warm
        // to the next park (overlayAheadPart): what this raise draws is made as it is drawn. With the
        // small set the icons too, but for the ones that are there.
        mIconsLater = mSmallSet;
        initPs3Menu(nanoseam::overlaylayer::appBehind() == nanoseam::overlaylayer::AppBehind::NotAsked);
        mIconsLater = false;
    } else if (mOverlayGpuParked && mOverlayGpuKept) {
        // The textures were kept: the icon caches answer, so only the categories are rebuilt, for
        // the Game column's entries the launch may have added (Recently Played, Favorites, Pinned
        // Apps, Collections), by label as below. Icons given back meanwhile (overlayGpuDropRest) come as
        // they are drawn.
        mIconsLater = mSmallSet;
        rebuildPs3CatsPreserveSel();
        mIconsLater = mRestGone = false;
    } else if (mOverlayGpuParked) {
        // The parked GPU working set comes back: texture uploads behind whatever the app queued, the
        // first GL work of a raise over a game that may hold the GPU. A GPU section, so a wedged GPU
        // shows within 750 ms (NanoGpuStall.h).
        // Inside render()'s section (a catch-up), that one keeps watching and stays open.
        nanorescue::GpuSub uploads(mHb, (uint64_t)systemTime(SYSTEM_TIME_MONOTONIC));
        initGlassIcons();
        ps3LoadCatIcons();
        uploads.end((uint64_t)systemTime(SYSTEM_TIME_MONOTONIC));
        // Point the open levels that copied a category icon (Home Categories, the Quick Menu
        // power row) at the reloaded one; their other icons were kept alive by overlayGpuPark.
        for (int i = 0; i < 7; i++) {
            GLuint was = mParkedCatTex[i];
            mParkedCatTex[i] = 0;
            if (!was || was == mPs3CatTex[i]) continue;
            for (auto* st : {&mPs3Stack, &mAppsReturn.stack, &mQsReturn.stack})   // as overlayGpuPark kept them
                for (auto& lvl : *st)
                    for (auto& it : lvl.items)
                        if (it.iconTex == was) it.iconTex = mPs3CatTex[i];
        }
        // Rebuild by LABEL, not by index. The launch that parked us added the game to
        // Recently Played (and may have starred, pinned or collected it), which inserts
        // "Recently Played" / Favorites / Pinned Apps / Collections entries at the front of
        // the Game column; the plain rebuild kept the old item index, so after the first
        // ever game the home came back one tile early (a NDS launch landed on N64).
        rebuildPs3CatsPreserveSel();
    }
    const int64_t menuMs = uptimeMillis();
    // Not where the look covers it: a screen that needs it after all loads it then (render's scrim branch).
    // It is needed on the second screen, where the menu has the wallpaper behind it (render's ovWallpaper), and
    // where the overlay is the home, but for ES-DE's, which covers it.
    const bool noWave = (!mOverlayWallpaper || mEsdeTheme) && !mUiOnPanel && !mDualTouchOnly && overlaySmallSetOn()
        && overlayNoWave();
    lookWaveUpdate();
    if (mOverlayMode && !noWave && mLookWave && !ps3bg::ready()) {
        nanorescue::BuildScope build(mHb, overlayNowNs);
        ps3bg::init();
        ps3bg::setScrimWaveFreeze(true);   // as the boot warm-up does (see overlayInitLayer)
    }
    mRaiseMenuMs = menuMs - startMs;
    mRaiseWaveMs = uptimeMillis() - menuMs;
    if (mOverlayGpuParked && !mOverlayGpuKept) ALOGI("overlay: raised, XMB GPU working set rebuilt");
    mOverlayGpuParked = false;
    mOverlayGpuKept = false;
}

// App launch hand-off: free the kernel's reclaimable dentry/inode caches. The ROM
// library scans (nano's own on every home return, plus the media scanner walking the
// same files through FUSE) leave 100 MB and more of them behind, and on the 1 GB RG
// DS the kernel then evicts and re-reads system_server's and the app's code pages for
// seconds rather than shrink that cache: measured 9 to 12 s to the RetroArch first
// frame with the cache in place, 5 to 7 s with it dropped just before the launch.
// Dropping it costs only the next scan's metadata re-reads. Best effort (root only).
void NanoMenu::nanoDropReclaimableCaches() {
    sync();
    int fd = open("/proc/sys/vm/drop_caches", O_WRONLY | O_CLOEXEC);
    if (fd < 0) { ALOGW("NanoMenu: drop_caches open failed: %s", strerror(errno)); return; }
    if (write(fd, "2", 1) != 1) ALOGW("NanoMenu: drop_caches write failed: %s", strerror(errno));
    close(fd);
    ALOGI("NanoMenu: dropped the reclaimable kernel caches for the app launch");
}

// Parked overlay: push our own anonymous pages to zram NOW (MADV_PAGEOUT over every
// private writable anonymous mapping) instead of leaving them for the kernel to swap
// out one reclaim pass at a time while the launching app is already short of memory.
// Everything faults back on demand (lz4 zram) when the overlay next draws. Best effort.
void NanoMenu::overlayPageOutSelf() {
    menumemory::giveBackFreed();   // to the kernel first
    FILE* f = fopen("/proc/self/maps", "re");
    if (!f) return;
    char line[512];
    size_t total = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long lo = 0, hi = 0; char perms[8] = {0}; unsigned long off = 0; char dev[16] = {0}; unsigned long ino = 0;
        int n = 0;
        if (sscanf(line, "%lx-%lx %7s %lx %15s %lu %n", &lo, &hi, perms, &off, dev, &ino, &n) < 6) continue;
        if (perms[0] != 'r' || perms[1] != 'w' || perms[3] != 'p') continue;   // private writable only
        const char* path = line + n;
        if (ino != 0) continue;                                              // anonymous only (no file backing)
        if (strstr(path, "[stack") || strstr(path, "[vvar]") || strstr(path, "[vdso]")) continue;
        if (hi - lo < 64 * 1024) continue;                                    // skip tiny mappings
        if (madvise((void*)lo, hi - lo, MADV_PAGEOUT) == 0) total += hi - lo;
    }
    fclose(f);
    ALOGI("overlay: paged out %zu MB of own anonymous memory", total >> 20);
}

// An app's keyboard request is answered with a cancel and the keyboard closed: the layer went down
// (a power-hold, a kill), or Back was held and Nano is the launcher now.
void NanoMenu::overlayCancelAppOsk() {
    if (!mOskOverApp) return;
    const std::string id = mOskAppReqId;
    const std::string dir = mOskAppDir;
    if (mOsk.im) { mOsk.im->reset(); mOsk.candidates.clear(); }
    mOsk.miniOpen = false;
    mOskActive = false; mOsk.closing = false; mOsk.anim = 0.0f;
    mOskPasswordMode = false; mOskPlaintext = false;
    mOskPasswordPrompt.clear(); mOskPasswordCallback = nullptr;
    nanoosk::wipe(mOskQuery); mOsk.caret = 0;
    mOskOverApp = false;
    mOskAppReqId.clear();
    property_set("sys.gammaos.nano.osk_gen", "");
    nanoosk::removeText(dir, "nano_osk_live.txt");
    property_set("sys.gammaos.nano.osk_done", ("cancel:" + id).c_str());
}

// Back held 3 s (PhoneWindowManager's sys.gammaos.nano.go_home request): Nano's menu comes to the
// front with nothing open on it. Every pop-up, keyboard (an app's too: it is answered with a cancel),
// dialog, option menu, chooser, Wi-Fi/Bluetooth screen, the button map, the Quick Menu and the
// Applications view close; what this raise froze is thawed; the layer stays up as the launcher.
// Runs once per request, never per frame.
void NanoMenu::overlayGoToLauncher() {
    ALOGI("overlay: go home (%s): closing everything and staying as the launcher", mGoHomeSeq.c_str());
    promptOnOverlayHidden();   // a pop-up on the layer is a deny, sent first
    overlayCancelAppOsk();
    mCloseConfirm.cancel(nanoconfirm::Cancel::OverlayDismissed);
    bmapClose(false, "Back held 3 s");
    if (mOskActive) {
        mOskPasswordCallback = nullptr;
        closeOsk();
        mAppGridOskOpen = false;
    }
    if (mPs3OptActive) closeXmbOpt();
    if (mPs3DlgActive) closePs3Dialog(false);
    cancelFullScreenPickers();
    if (mGSearchActive) gsearchClose();
    if (mMpPlChooserActive) mpPlChooserCancel();
    if (mPvPlChooserActive) pvPlChooserCancel();
    if (mVidPlChooserActive) vidPlChooserCancel();
    if (mMenuState == MENU_WIFI) closeWifiScreen();
    else if (mMenuState == MENU_BT) closeBtScreen();
    esdeOverlayCloseAll();
    mAppsSummoned = false;
    // The ES-DE home's root menu, and what is open in it, too (the other themes keep their place), also when the
    // overlay was the launcher already. An update being checked, downloaded or prepared keeps its dialog.
    const bool esdeHome = (mEsdeTheme || mEsdeSettingsMinima) && !(mPs3DlgActive && otaInProgress());
    if (esdeHome) homeCloseScreens();
    // As the launcher (no app behind it, the app thawed): the Quick Menu and the Applications view
    // then close by going back to the menu they were opened from, not by resuming an app.
    overlayStayAsLauncher("Back held");
    pspClockDrop();   // the slide clock too, or it would cover the menu; the game was let go just above
    if (quickMenuOpen()) toggleQuickMenu();
    if (applicationsViewOpen()) closeApplicationsView();
    if (esdeHome) esdeReturnHome();
    // An overlay that ends with its game (Linux): a new home takes over from this picture (CU-ARCD-19), so it
    // stands where that one will. The DSi and ES-DE homes find their own place.
    if (nanoseam::overlaylayer::endsWithApp() && !mPs3Cats.empty() &&
        !mNdsTheme && !mEsdeTheme) {
        mPs3Stack.clear();
        ps3HomeLanding();
        mPs3AnimItem = (float)mPs3ItemIdx; mPs3ItemAnimStart = -1.0f; mPs3SubAnimStart = -1.0f;
        mPs3CatAnimActive = false; mPs3CatT = 1.0f; mPs3CatFromOffset = 0.0f;
        returnPlaceTick();   // a search launch's place, in the first picture already
    }
    // The Back that is still held (and any other key or direction) acts on nothing.
    mAnbernicArmed = mAnbernicHeld = false;
    pairHeldReset();
    mPromptSwallowUp.clear();
    mBackHeld = false;
    mKeyReplay.clear();
    navRelease(NavDir::None);
    mOverlayLaunchPending = false;     // a launch from the menu is over: Back held ends it
    mOverlayLaunchTarget.clear();
    // Its worker may still be closing the old app with killing=1 (Flycast: up to 6 s): overlayPoll must
    // not take the launcher down for that. Reset there once killing is 0.
    mOverlayCloseKilling = true;
    property_set("sys.gammaos.nano.drop_input", "1");   // Nano owns the input
    mDisplayDirty = true;
}

// Thimsy: Back held 3 s (on Linux also the function button of a device with no Back) asks for Nano's
// menu on top with nothing open on it (go_home, a number PhoneWindowManager or thimsy-padd raises;
// home_ack answers it). Read by serial: a pointer read per tick, no lookup. The first sight only records
// the serial, so a request left over from before this process started closes nothing.
void NanoMenu::overlayReadGoHome() {
    static const prop_info* sGhPi = nullptr;
    static uint32_t sGhSer = 0;
    static bool sGhLooked = false;
    const bool firstLook = !sGhLooked;
    sGhLooked = true;
    if (!sGhPi) sGhPi = __system_property_find("sys.gammaos.nano.go_home");
    if (!sGhPi) return;
    const uint32_t ser = __system_property_serial(sGhPi);
    if (ser == sGhSer) return;
    sGhSer = ser;
    char gh[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.go_home", gh, "");
    if (firstLook || !gh[0]) return;
    mGoHomeSeq = gh;
    mGoHomePending = true;
    mGoHomeCount.fetch_add(1);   // a launch worker still closing the old app starts nothing
    mGoHomeStartMs = uptimeMillis();
    // A launch the menu was waiting on is over: Nano stays up.
    mOverlayLaunchPending = false;
    mOverlayLaunchWatch = false;
    mOverlayLaunchTarget.clear();
    mLaunchQueued = QueuedLaunch();   // and one still waiting for emulator files
}

// The go_home request seen: with the layer up, close everything and answer; without it, the raise
// PhoneWindowManager asked for (show_overlay) comes first and this answers once it is up. A request
// the layer cannot honour within 5 s is dropped (no surface); PhoneWindowManager's fallback acts on
// the missing answer.
void NanoMenu::overlayGoHomeStep() {
    if (mOverlayShown) {
        // KEEPRUN (parity item 19): Back held 3 s over a kept app (padd sent no quit for it) parks it
        // where the platform parks (Linux with Cap::KeepRunning), as the Quick Menu's way home does,
        // and the session's home comes back (Android: the home over the live app). One it cannot park
        // is closed there. The firmware never parks: the launcher below, as before.
        const std::string kept = mOverlayPausedPkg;
        const bool park = !kept.empty() && nanoplat::get().pause->parks() && backgroundHas(kept);
        if (park) {
            ALOGI("overlay: go home (%s): %s is kept running, parked behind the home", mGoHomeSeq.c_str(),
                  kept.c_str());
        } else {
            overlayGoToLauncher();
        }
        // Asked while the layer comes up: answered at the next poll, once its first frame is out, so a GPU
        // that stops on that frame still fails whoever checks the answer. A park draws none.
        if (!park && !mRaiseFirstFrameLogged) mGoHomeAckDue = true;
        else property_set("sys.gammaos.nano.home_ack", mGoHomeSeq.c_str());
        mGoHomePending = false;
        if (park) overlayQuitToHome();
    } else if (uptimeMillis() - mGoHomeStartMs > 5000) {
        ALOGW("overlay: go home %s: the layer did not come up, dropped", mGoHomeSeq.c_str());
        mGoHomePending = false;
    }
}

void NanoMenu::overlayHide() {
    if (!mOverlayShown) return;
    // The overlay-foreground flag goes first (most callers have cleared it already): a raise asked for
    // while this runs sets it again and must stand, not be cleared by this hide's end. The tail
    // orientationTick() below then resolves the app's token, or Nano's when the overlay comes back.
    property_set("sys.gammaos.nano.show_overlay", "0");
    publishScreenHold(false);   // hidden, it holds the screen for nothing (idleSleepTick sets it again)
    promptOnOverlayHidden();   // a pop-up going down with the layer is a deny, sent first
    // Parked, it does not tick: the edits to the writer now, even while a computer writes to the card
    // (held back, they would wait in memory for the next raise).
    esdeGamelistFlush(true);
    // Hidden from outside (a power-hold, a kill) while an app's keyboard was up: answer it now, or
    // the bridge would wait for a fade that never renders and take no more requests.
    overlayCancelAppOsk();
    // Hidden from outside (a power hold): the next raise is the Quick Menu, not the page left open, and
    // the time zone globe's maps are the game's memory.
    cancelFullScreenPickers();
    esdeBgVideoStop();   // no theme or game video (or its sound) over the app
    mAnbernicArmed = mAnbernicHeld = false;
    mAppsSummoned = false;
    bmapClose(false, "the overlay hiding");
    mOverlayXmbDeferred = false;
    pairHeldReset();
    mPromptSwallowUp.clear();   // parked, the overlay reads no releases
    mBackHeld = false;
    mKeyReplay.clear();
    navRelease(NavDir::None);   // its release may be among the events dropped while hidden

    // Drop any input up to NOW before restoring the app's input - notably the BACK
    // press that dismissed the overlay. The overlay reads BACK via evdev and clears
    // drop_input here, so without this the just-pressed BACK could still be sitting
    // in InputDispatcher's queue and get delivered to the app once drop_input=0
    // (the "BACK bleeds into the app after dismiss" bug). The timestamp fence drops
    // any event with eventTime <= now (checked independently of drop_input); newer
    // events still reach the app. Same mechanism the home launch handoff uses.
    // A touch-only menu never dropped the game's input: the fence would drop a press the game was
    // meant to get.
    if (!mDualTouchOnly) {
        int64_t fenceNs = uptimeMillis() * 1000000LL;
        char fb[32];
        snprintf(fb, sizeof(fb), "%lld", (long long)fenceNs);
        property_set("sys.gammaos.nano.drop_fence_ns", fb);
    }
    mDualTouchOnly = false;
    mSecondPadRaise = false;
    panelTouchSync();   // the panel's touches back to its app
    // Restore the app's input (the framework re-dispatches keys+motion to it).
    property_set("sys.gammaos.nano.drop_input", "0");
    // Release FIXED_PERFORMANCE so a launched app gets normal vendor DVFS.
    property_set("sys.gammaos.nano.fixedperf", "0");
    // The game resumes as the overlay goes (a hide from outside also lets the clock's hold go; a quit
    // or a launch over the game has already released it, without a resume).
    overlayGameHold(overlaypause::kReasonMenu | overlaypause::kReasonClock, false);
    mRaiseFocus = nanofocus::Focus();
    mRaiseFocusPid = 0;
    mRaiseFocusPidSeen = 0;
    mCloseConfirm.cancel(nanoconfirm::Cancel::OverlayDismissed);
    if (mHb) {
        nanorescue::setState(mHb, nanorescue::OverlayState::Hidden);
        nanorescue::setFlag(mHb, nanorescue::kFlagBuilding | nanorescue::kFlagRaising | nanorescue::kFlagLauncher,
                            false);
    }
    mOverlayPausedPkg.clear();

    // Drop back to normal scheduling so the resident-hidden overlay does not hold
    // a real-time priority while the app runs unobstructed.
    {
        struct sched_param sp = {};
        sp.sched_priority = 0;
        sched_setscheduler(0, SCHED_OTHER, &sp);
        overlaySetUclampMin(0);
    }

    if (nanoseam::overlaylayer::ready()) {
        mMonitorLayerShown = false;
        // Also hide the secondary (bottom) surface, atomically with the primary, so the DSi
        // in-game overlay's opaque RGBX bottom panel never covers the resumed game's bottom
        // screen. The render-loop toggle also hides it (show_overlay=0), this is the belt.
        std::vector<void*> secondaries;
        secondaries.reserve(mSecondaryWallpaperControls.size());
        for (const auto& sc : mSecondaryWallpaperControls) secondaries.push_back(sc.get());
        nanoseam::overlaylayer::hide(secondaries.data(), secondaries.size());
        mNdsSecondaryShown = false;   // re-show on the next summon
        mTopRingShown = false;        // this hide also covers any focus-ring layer state
        // And any parked banner's or touch dots' (parity-13): their next parked frame shows the layer
        // again (Visibility::Show), never Keep on a layer this hid.
        mBannerLayerShown = false;
        mBannerDrawnGen = 0;
        mTouchVizLayerShown = false;
        mTouchVizBannerGen = 0;
    }
    // The shown overlay's touch dots (parity-13): pollInput stops reading the touchscreen while
    // parked, so a finger still down at the hide would stay a disc over the game for good. Its
    // contacts go; the parked reader reads what is down from the device when it opens. Empty where
    // Nano does not draw them (Android).
    if (!mTouchVizBatches.empty()) {
        const int64_t hideMs = (int64_t)android::uptimeMillis();
        for (auto& kv : mTouchVizBatches) kv.second.reset(mTouchViz, hideMs);
        mTouchVizBatches.clear();
    }
    mOverlayShown = false;
    // Back to the app: a launch still waiting for emulator files must not start over it later.
    mLaunchQueued = QueuedLaunch();
    mOverlayPendingShow = false;   // cancel any deferred show (hidden before 1st frame)
    mOverlayWallpaper = false;     // next in-game summon starts in scrim mode
    // The PSP clock goes with the layer: hidden, it is not drawn, so nothing else would stop its
    // capture of the app and its sensor. The hold above has let the game go.
    pspClockDrop();
    ambianceRest();   // the DSi home's music, for the same reason
    // Hand orientation back to the foreground app (its per-app override or its own
    // request) the instant the overlay is dismissed.
    orientationTick();
    ALOGI("overlay: hidden (drop_input=0)");
}

bool NanoMenu::overlayAtTopLevel() const {
    // Back dismisses the overlay (resumes the running app) when it is at a bare top-level
    // XMB category with no submenu/modal open. The sub-screen states (Settings/WiFi/BT) are
    // already diverted by handleBack() before ps3XmbBack(), and the setup wizard is guarded
    // by mPs3WizActive, so the only menu states that reach here are the top-level category
    // states MAIN / RECENT / APPS - all of which must dismiss on Back (categories are moved
    // through with Left/Right, not Back). Requiring exactly MENU_MAIN was the dismiss bug: a
    // stale/navigated MENU_APPS left Back doing nothing over a live game
    // (overlay-back-diag showed menuState=2 stack=0 atTop=0).
    return mOverlayMode && mPs3Stack.empty() && !mPs3DlgActive &&
           !mPs3WizActive && !mPs3TzActive &&
           (mMenuState == MENU_MAIN || mMenuState == MENU_RECENT || mMenuState == MENU_APPS);
}

void NanoMenu::overlayResume() {
    stopEqPreview();   // never leave the GammaEQ preview clip playing into a resumed app
    // In overlay-home LAUNCHER mode (full wallpaper, no app behind us) there is
    // nothing to return to - the overlay IS the home surface - so Back/Resume at
    // the top level must be a no-op. Dismissing would orphan the screen and the
    // framework would immediately re-raise it, a hide/show flicker loop. Only the
    // in-game overlay (scrim over a running app) dismisses on Back.
    if (mOverlayWallpaper &&
        property_get_bool("persist.gammaos.nano.overlay_home", false)) {
        ALOGI("overlay: resume ignored (launcher mode, nothing to return to)");
        return;
    }
    // The app behind the scrim is gone: it stopped while the menu was up. The framework clears
    // app_launched when it cleans an exited app up and raises this overlay as the launcher, which is
    // already up. Dismissing would leave the screen on the app's last frame with nothing to take
    // input (test 43: a game closed under the Quick Menu, dualswitch-2). Become the launcher, as
    // Quit does (overlayQuitToHome). A PSP clock summon may have no app behind it by design.
    // Thimsy: an app Nano did not launch (D13) never sets app_launched; it is gone only when it is no
    // longer the app in front (fg_pkg). Still there: dismiss as for any app, which resumes it.
    if (mOverlayShown && property_get_bool("persist.gammaos.nano.overlay_home", false) &&
        !overlayAppToReturnTo()) {
        overlayStayAsLauncher("resume");
        return;
    }
    // Back / power at the XMB top level: dismiss the overlay and let the running
    // app take input again.
    property_set("sys.gammaos.nano.show_overlay", "0");
    overlayHide();
    // What closed it (diagnostics, build 52: PPSSPP's sound after a close; its Pause is bound to Back and L2).
    ALOGI("overlay: resume -> dismissed, app resumed (last key %s %d, %lld ms ago%s)",
          overlaypause::closeKeyName(mLastKeyDownCode), mLastKeyDownCode,
          (long long)(uptimeMillis() - mLastKeyDownMs), mLastInputTouch ? ", by touch" : "");
}

// Layer opacity + swap pacing for the current wallpaper/scrim mode.
// In WALLPAPER mode (no app behind us) the overlay fully covers the screen with
// an opaque wave, so mark the SF layer OPAQUE (eLayerOpaque): SurfaceFlinger can
// then occlusion-cull everything beneath and scan out on a hardware plane where
// possible, instead of GPU-compositing a translucent full-screen layer every
// frame. In SCRIM mode the layer MUST stay translucent so the live app shows
// through the 90% scrim. Prop-gated (default on) so it can be A/B'd live.
//
// Swap pacing: WALLPAPER mode uses vsync-blocked swaps (interval 1), exactly
// like the cold-boot home. Measured on the Brick: the home presents 59.8fps
// (SF timestats, 0 dropped) while a free-running interval-0 + wall-clock-sleep
// overlay presented only 51.8fps at the same ~59fps render-loop rate - the
// submission phase drifts across SurfaceFlinger's latch point and ~8 frames/sec
// get replaced in the queue, which the eye reads as constant judder even though
// the loop counter says 60. SCRIM mode keeps interval 0 + the threadLoop top-up
// sleep; blocking on vsync there would contend with the game's own pipeline and
// that mode is verified smooth as-is.
// Must run on the render thread: eglSwapInterval applies to the surface current
// on the calling thread.
void NanoMenu::overlayApplyPresentMode() {
    if (nanoseam::overlaylayer::ready()) {
        bool opaque = mOverlayWallpaper &&
            property_get_bool("persist.gammaos.nano.overlay.opaque_wallpaper", true);
        // Android: the layer's eLayerOpaque flag, and no background blur (OverlayLayerSf.cpp).
        nanoseam::overlaylayer::setOpaque(opaque);
        ALOGI("overlay: layer opaque=%d (wallpaper=%d)",
              opaque ? 1 : 0, mOverlayWallpaper ? 1 : 0);
    }
    if (mDisplay != EGL_NO_DISPLAY)
        eglSwapInterval(mDisplay, mOverlayWallpaper ? 1 : 0);
    // nano-rescue reads it: up as the home, Nano's menus have focus and Resume must not lower it.
    if (mHb) nanorescue::setFlag(mHb, nanorescue::kFlagLauncher, mOverlayWallpaper);

    // Universal perf hint: request IPower FIXED_PERFORMANCE while the overlay
    // is up, in BOTH modes (init turns the prop into `cmd power
    // set-fixed-performance-mode-enabled`). A wallpaper-only-unpinned variant
    // was A/B'd on the Brick and the apparent win did not reproduce across
    // runs (the governor can sag under the steady wave load); the pinned
    // sustained level matches the build that measured 60.1fps presented in the
    // post-game launcher. Released in overlayHide.
    if (property_get_bool("persist.gammaos.nano.perf.fixedperf", true))
        property_set("sys.gammaos.nano.fixedperf", "1");
}

void NanoMenu::overlayQuitToHome(bool keepApp) {
    swapForgetTarget();   // the swap's refreeze disarmed first (review 52): no freeze mid-save
    // A game saves and quits on ESC below, and a kept app goes on running: let it run first (PLAN.md
    // 1.4; Android: the appctl freeze thawed and its answer waited for).
    overlayLetGameRun(1500);
    // Quit the running app. The app is being killed so we must NOT thaw-then-resume
    // it: clear the paused state + marker first so overlayHide's thaw is a no-op.
    std::string pkg = mOverlayPausedPkg;
    mOverlayPausedPkg.clear();
    unlink(kOverlayFrozenMarker);
    const bool isGame = nanolaunchguard::isEscApp(pkg);   // quits and saves on ESC; never kept
    // Per-app "Keep Running in Background": leave the app alive when exiting to the menu so it can
    // resume warm. We still return to the launcher (raise the overlay wallpaper / hide to the DRM
    // home), we just skip the ESC/force-stop below. Explicit Kill All / Kill Background still stop it.
    bool keepAlive = !pkg.empty() && (keepApp || backgroundHas(pkg));
    // A quit, like Close Game, does not resume the game first (OA-69 Q4): its pause is dropped here
    // and let go around the exit below, each exit's call from overlaypause::releaseCall. An app left
    // running gets a plain resume, not resumeKept: nothing is started over it (NanoOverlayPause.h).
    const bool held = overlayGameRelease();
    // KEEPRUN (parity item 19): where the platform parks (Linux with Cap::KeepRunning), the kept app
    // is frozen behind the home by its stage and this overlay ends with the park; the home comes back
    // from the session. Its pause is let go as any kept app's is (a plain resume), so it comes back
    // ungated at its resume. RetroArch is never kept (isGame), as Android's
    // nanoKeepAppAlive. An app that moved screens (keepApp) is not parked. An app the platform could
    // not park is closed below as at any quit: no home there comes up over a live app. The firmware
    // never parks (parks() false): Android's restart over the live app below.
    if (keepAlive && !keepApp && nanoplat::get().pause->parks()) {
        if (!isGame && nanoplat::get().pause->park()) {
            overlayPauseRelease(overlaypause::releaseCall(held, true, false, false));
            ALOGI("overlay: quit -> %s parked behind the home", pkg.c_str());
            overlayHide();
            return;
        }
        ALOGW("overlay: quit -> %s could not be parked: it is closed", pkg.c_str());
        keepAlive = false;
    }

    if (property_get_bool("persist.gammaos.nano.overlay_home", false)) {
        // Overlay-home: quit == return to the overlay launcher. Keep the overlay
        // shown and switch it to the opaque full-wallpaper XMB; clean-exit the app
        // behind it (ESC save-state for RetroArch, force-stop otherwise).
        // app_launched=0 + show_overlay=1 keeps the RWC overlay-launcher
        // short-circuit active so the real launcher never appears.
        overlayListsNow("the home");
        mOverlayWallpaper = true;
        // The mode flips WITHOUT a hide+show cycle, so re-apply the wallpaper
        // presentation state here (opaque layer + vsync-locked swaps). Without
        // this the launcher kept the scrim's translucent layer + free-running
        // swap interval: SF could not occlusion-cull the dead app's layer and
        // the wave juddered (~34fps presented at a 59fps render loop).
        overlayApplyPresentMode();
        property_set("sys.gammaos.nano.app_launched", "0");
        esdeReturnHome();
        returnPlaceReadProp();   // review50: a search launch's place (Close Game's way home skips overlayPrepareXmb)
        // A kept app is named before the home takes over (overlayBecameHome ends the session of an app
        // that is not left running behind it).
        if (keepAlive) property_set("sys.gammaos.nano.left_pkg", pkg.c_str());   // running behind the home: no focus
        else if (!pkg.empty()) appSessionForgetLeft(pkg);   // closed: a kept app resumed without a launch
        overlayBecameHome();
        if (keepAlive) {
            overlayPauseRelease(overlaypause::releaseCall(held, true, false, false), overlayHoldTarget());
            ALOGI("overlay: quit %s -> overlay launcher (kept alive in background)", pkg.c_str());
        } else if (!pkg.empty()) {
            std::string p = pkg;
            const overlaypause::Target heldTarget = overlayHoldTarget();
            const uint32_t launchGen = mLaunchGen.load();
            // The launcher is up already: a game of the same app picked there waits for this close, or it
            // would start in the app that ends, or be ended by the force-stop (GamePause::waitClosed).
            nanoplat::get().pause->closeBegins(p);
            std::thread([this, p, isGame, held, heldTarget, launchGen]() {
                struct CloseEnds {   // on every way out
                    const std::string& pkg;
                    ~CloseEnds() { nanoplat::get().pause->closeEnds(pkg); }
                } closeEnds{p};
                if (isGame) {
                    const std::set<int> pids = overlayGetPids(p.c_str());   // before the ESC, as overlayCloseRunningApp
                    // The pause lets the ESC through first (lifecycle: the game has its focus back;
                    // Linux: the hook's gate opens, though the overlay stays up as the launcher); it
                    // is not resumed as a menu close would, the launcher stays over it.
                    overlayPauseRelease(overlaypause::releaseCall(held, false, true, false));
                    // The ESC RetroArch answers is PhoneWindowManager's (overlay_esc), and the input gate
                    // drops even that one while it is shut: opened for the wait, re-sent early as in
                    // overlayCloseRunningApp, then shut again for the launcher. A launch the user made
                    // from the launcher meanwhile owns the gate and the screen: no more ESC then, only the
                    // wait, as the next RetroArch game starts once this one has saved and gone.
                    mEscGate.open();
                    property_set("sys.gammaos.nano.overlay_esc", "1");
                    for (int i = 0; i < nanolaunchguard::kEscWaitMs / 100 && overlayAnyAlive(pids); i++) {
                        usleep(100000);
                        if ((i == 15 || i == 35) && mLaunchGen.load() == launchGen)
                            property_set("sys.gammaos.nano.overlay_esc", "1");
                    }
                    mEscGate.close(mLaunchGen.load() == launchGen &&
                                   property_get_bool("sys.gammaos.nano.show_overlay", false));
                    if (mLaunchGen.load() != launchGen) return;
                }
                // Force-stop if still alive: either a non-game app, or a game
                // that ignored the injected ESC (observed: RetroArch keeps
                // rendering at ~33fps behind the opaque launcher forever,
                // burning GPU/CPU the cold-boot menu never pays). The ESC
                // grace above still gives RetroArch its clean
                // save-state exit when they do honor it.
                if (!isGame && overlayHasForegroundService(p)) {
                    overlayPauseRelease(overlaypause::releaseCall(held, true, false, false),
                                        heldTarget);   // it keeps working in the background
                    property_set("sys.gammaos.nano.left_pkg", p.c_str());   // running behind the home: no focus
                    ALOGI("overlay: quit %s -> overlay launcher (foreground service running, kept alive)", p.c_str());
                    return;
                }
                // An app closed paused: let through to its stop first (Linux: the gate opens, so it
                // reads the stage's close), and cleared once it has gone, never resumed first. (A
                // game's was let go before its ESC above.)
                const overlaypause::Release release =
                    isGame ? overlaypause::Release::kNone : overlaypause::releaseCall(held, false, false, false);
                if (overlaySignalPackage(p.c_str(), 0) > 0) {
                    overlayPauseStopping(release);
                    nanoseam::apps::forceStop(p);
                    ALOGI("overlay: quit %s ignored ESC, force-stopped", p.c_str());
                }
                overlayPauseRelease(release);
                ALOGI("overlay: quit %s -> overlay launcher", p.c_str());
            }).detach();
        }
        return;   // stay shown as the launcher (drop_input stays 1)
    }

    // Non-overlay-home: force-stop and let the DRM home XMB take the display back. An app running a
    // foreground service (a server, a download, music) is kept alive like a background app.
    if (!keepAlive && !isGame && overlayHasForegroundService(pkg)) {
        keepAlive = true;
        ALOGI("overlay: quit %s with a foreground service running, keeping it alive", pkg.c_str());
    }
    // No exit key on this branch, a game included: let through to its stop first (Linux: the gate
    // opens, so it reads the stage's close and saves), then force-stopped (the stage's close on
    // Linux), cleared once it has gone, off the render thread; kept alive: a plain resume.
    const overlaypause::Release release = overlaypause::releaseCall(held, keepAlive, false, false);
    if (!pkg.empty() && !keepAlive) {
        overlayPauseStopping(release);
        nanoseam::overlaylaunch::quit(pkg);
        ALOGI("overlay: quit -> closed %s, returning to home XMB", pkg.c_str());
    }
    if (overlaypause::releaseBlocks(release))
        std::thread([release]() { overlayPauseRelease(release); }).detach();
    else
        overlayPauseRelease(release, overlayHoldTarget());
    property_set("sys.gammaos.nano.show_overlay", "0");
    if (keepAlive) {
        property_set("sys.gammaos.nano.left_pkg", pkg.c_str());   // running behind the home: no focus
        // The app is left alive, so the framework's app-death-triggered home restart never fires.
        // Trigger the DRM home restart ourselves and clear the launch state (mirroring the
        // RootWindowContainer cleanup) so nano retakes the display over the still-alive app instead
        // of overlayHide simply revealing it again. app_launched=0 stops the restart from relaunching
        // it via the LAUNCHER fallback.
        property_set("sys.gammaos.nano.app_launched", "0");
        commitLaunch(LaunchTuple()
                .app("")
                .intent("")
                .core(""));
        property_set("sys.gammaos.nano.restart", "1");
        ALOGI("overlay: quit -> %s kept alive in background, restarting home XMB", pkg.c_str());
    }
    overlayHide();
}

// ---- Close Game / Close App (PLAN.md section 2) ----------------------------------------------------

// This launch's ROM: launch_game, else launch_rom (a Quick Resume boot), else this launch's game
// file. Empty for an app.
std::string NanoMenu::overlayLaunchedRomPath() const {
    std::string r = android::base::GetProperty("sys.gammaos.nano.launch_game", "");
    if (r.empty()) r = android::base::GetProperty("sys.gammaos.nano.launch_rom", "");
    if (r.empty()) {
        const std::string f = readPathFile(kLaunchGameFile);
        const std::string t = android::base::GetProperty("sys.gammaos.nano.launch_time", "");
        if (!t.empty() && f.size() > t.size() && f.compare(0, t.size() + 1, t + "\n") == 0) r = f.substr(t.size() + 1);
    }
    while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
    return r;
}

// The ROM's name in the game list (its scraped or display name), empty when no list has it.
std::string NanoMenu::overlayGameListName(const std::string& rom) const {
    if (rom.empty()) return std::string();
    for (const auto& sys : mXmbSystems) {
        auto it = std::find(sys.roms.begin(), sys.roms.end(), rom);
        if (it != sys.roms.end()) {
            const size_t i = (size_t)(it - sys.roms.begin());
            return i < sys.displayNames.size() ? sys.displayNames[i] : std::string();
        }
    }
    return std::string();
}

// The Close Game / Close App row (QA_CLOSE_APP). Whether it asks first is the platform's
// (GamePause::closeAsksFirst): both builds ask No / Yes (nano-144, D12; DECISIONS.md OA-80, "Close
// at once"), then close at once with no save.
// The platform's facts on whether the app with focus is still there (LaunchWatch seam),
// copied into the shared rule's shape (NanoCloseLabel.h's focusGone/rowShown).
nanoclose::LiveFacts NanoMenu::closeLiveFacts() const {
    const nanoseam::launchwatch::LiveFacts f = nanoseam::launchwatch::liveFacts(mRaiseFocus.pkg);
    nanoclose::LiveFacts live;
    live.published = f.published;
    live.front = f.front;
    live.frontGone = f.frontGone;
    live.prevGone = f.prevGone;
    return live;
}

void NanoMenu::overlayCloseChosen() {
    if (!quickCloseRowShown()) return;   // only a live app in front is closed
    if (nanoplat::get().pause->closeAsksFirst()) overlayOpenCloseConfirm();
    else overlayCloseFocusedApp();
}

// Close Game / Close App chosen: ask first (D12). The dialog opens on No, so a stray press or A
// pressed twice never closes anything; Yes (theme key kDlgCloseApp) runs overlayCloseFocusedApp.
void NanoMenu::overlayOpenCloseConfirm() {
    if (!mRaiseFocus.any()) return;
    mCloseConfirm.open(mRaiseFocus.pkg);
    const std::string rom = mRaiseFocus.game() ? overlayLaunchedRomPath() : std::string();
    const std::string label = actionAppLabel(mRaiseFocus.pkg);
    const std::string name = nanoclose::displayName(mRaiseFocus, overlayGameListName(rom), rom,
                                                    label == mRaiseFocus.pkg ? std::string() : label);
    mPs3DlgOptions.clear(); mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgKind = 0; mPs3DlgType = 3; mPs3DlgThemeKey = kDlgCloseApp; mPs3DlgBinding = nullptr;
    mPs3DlgIllust = 0; mPs3DlgNotice.clear(); mPs3DlgRomInfo = false; mPs3DlgAppInfo = false;
    mPs3DlgTitle = nanoclose::confirmTitle(mRaiseFocus);
    {
        const std::string shown = nanoclose::translatedName(name, [](const char* k) { return trDyn(k); });
        char body[512];
        snprintf(body, sizeof(body), trDyn(nanoclose::kCloseBody), shown.c_str());
        mPs3DlgBody = body;
    }
    mPs3DlgOptions.push_back("No");  mPs3DlgSwatch.push_back(-1);
    mPs3DlgOptions.push_back("Yes"); mPs3DlgSwatch.push_back(-1);
    mPs3DlgSel = 0; mPs3DlgOrigSel = 0;   // No
    mPs3DlgIconTex = 0; mPs3DlgIconNmap = nmapForIcon(83);
    mPs3DlgIconR = mPs3DlgIconG = mPs3DlgIconB = 1.0f;
    mPs3DlgActive = true; mPs3DlgAnim = 0.0f; mPs3DlgClosing = false; mPs3DlgBlurValid = false;
    mDisplayDirty = true;
    ALOGI("overlay: Close %s? asked for %s", mRaiseFocus.game() ? "Game" : "App", mCloseConfirm.target().c_str());
}

// The dialog's answer (the dialog dispatch, theme key kDlgCloseApp). Only Yes for the app the dialog
// was opened for closes it; it may have gone meanwhile.
void NanoMenu::overlayCloseConfirmAnswered(int sel) {
    if (!mCloseConfirm.isOpen()) return;
    // The dialog's own Left/Right moved the XMB selection; the shared rule decides.
    if (sel == 1) mCloseConfirm.key(nanoconfirm::Key::Right);
    else mCloseConfirm.key(nanoconfirm::Key::Left);
    const nanoconfirm::Result r = mCloseConfirm.key(nanoconfirm::Key::A);
    const std::string target = mCloseConfirm.target();
    if (r != nanoconfirm::Result::Yes) {
        ALOGI("overlay: Close answered No");
        return;
    }
    if (target != mRaiseFocus.pkg || !mRaiseFocus.any() || nanoclose::focusGone(mRaiseFocus, closeLiveFacts())) {
        ALOGI("overlay: Close answered Yes, but %s is no longer there: nothing closed", target.c_str());
        return;
    }
    overlayCloseFocusedApp();
}

// Close Game / Close App: close the app with focus now, as the platform closes it
// (GamePause::closeGame): the firmware terminates it at once while it is still frozen (PLAN.md section
// 2.3, D1: no ESC save, and no Keep Running in Background or foreground-service exemption, since the
// user asked to close this app; a frozen or hung app dies the same); Linux asks the stage for
// `close now`, which kills the game's cgroup at once with no QUIT, Esc or SIGTERM (DECISIONS.md OA-80).
// Its hold is dropped here and let go around the close as for any close without an exit key
// (overlaypause::releaseCall): stopping first (Linux: the gate opens, and the game is sent nothing),
// then the close, then abandon(false), never a resume first. Then the same home transition as
// overlayQuitToHome.
void NanoMenu::overlayCloseFocusedApp() {
    const nanofocus::Focus f = mRaiseFocus;
    if (!f.any()) return;
    const std::string pkg = f.pkg;
    const overlaypause::Release release =
            overlaypause::releaseCall(overlayGameRelease(), false, false, false);
    mOverlayPausedPkg.clear();
    overlayForgetSuspend();
    swapForgetTarget();   // the game is closed: it is not held for, or frozen before, a swap back
    mRaiseFocus = nanofocus::Focus();
    mRaiseFocusPid = 0;
    mRaiseFocusPidSeen = 0;
    if (!pkg.empty()) appSessionForgetLeft(pkg);   // closed: its session ends at the home
    ALOGI("overlay: Close %s -> closing %s", f.game() ? "Game" : "App", pkg.c_str());
    const bool overlayHome = property_get_bool("persist.gammaos.nano.overlay_home", false);
    if (!pkg.empty()) {
        // With the overlay as the home it becomes the launcher here: killing=1 keeps the framework's
        // app-death hook from raising a home over it, as for a launch. Without it, that hook is what
        // brings the DRM home back (overlayQuitToHome's force-stop path), so it is left to fire.
        const bool killing = overlayHome;
        if (killing) {
            property_set("sys.gammaos.nano.killing", "1");
            mOverlayCloseKilling = true;   // overlayPoll keeps the launcher up meanwhile
        }
        const uint32_t launchGen = mLaunchGen.load();
        std::thread([this, pkg, killing, release, launchGen]() {
            overlayPauseStopping(release);
            nanoplat::get().pause->closeGame(pkg);
            overlayPauseRelease(release);   // cleared once it has gone, never resumed first
            // A launch begun meanwhile owns killing now.
            if (killing && mLaunchGen.load() == launchGen) property_set("sys.gammaos.nano.killing", "0");
        }).detach();
    }
    if (overlayHome) {
        overlayListsNow("the home");   // the close has been asked for: it waits for none of them
        mOverlayWallpaper = true;
        overlayApplyPresentMode();
        property_set("sys.gammaos.nano.app_launched", "0");
        esdeReturnHome();
        overlayBecameHome();   // the Quick Menu Close was chosen in loses its Close row
        return;   // stays up as the launcher (drop_input stays 1)
    }
    property_set("sys.gammaos.nano.show_overlay", "0");
    overlayHide();
}

// Single-quote a string for safe interpolation into a /bin/sh command line.
// Handles embedded apostrophes (ROM names like "Marvel's ...") via '\'' splicing.
static std::string overlayShq(const std::string& s) {
    return nanolaunch::shellQuote(s);
}

// True while the package runs a foreground service: an FTP or SMB server (MiXplorer), a
// download, music playback. Such an app is working in the background on purpose, so quitting
// it to the menu leaves it running like a "Keep Running in Background" app instead of
// force-stopping it (which killed MiXplorer's FTP server the moment the user went back home, so
// every connection from the PC was refused). Games keep their save-and-quit path. Takes a few
// hundred milliseconds (dumpsys), so callers use it on quit only.
static bool overlayHasForegroundService(const std::string& pkg) {
    if (pkg.empty()) return false;
    char cmd[320];
    snprintf(cmd, sizeof(cmd), "dumpsys activity services %s 2>/dev/null", overlayShq(pkg).c_str());
    FILE* f = popen(cmd, "r");
    if (!f) return false;
    bool fg = false;
    char line[512];
    while (fgets(line, sizeof(line), f))
        if (strstr(line, "isForeground=true")) fg = true;   // keep reading so dumpsys never sees a broken pipe
    pclose(f);
    return fg;
}

bool NanoMenu::appLeftOpen(const std::string& pkg) {
    if (!nanoplat::get().launcher->runningEmulators().count(pkg)) return false;
    if (nanoplat::get().pause->parks()) return true;   // Linux: a parked launch, or the game in front
    // Android: Keep Running in Background, on the second screen, in front, or at work in the background.
    using keeprule::kBackgroundPkgsKey;   // by its bare name: tools/nano-tree's key census reads it
    return nanoPkgListHas(kBackgroundPkgsKey, pkg)
           || android::base::GetProperty("sys.gammaos.nano.panel_app", "") == pkg
           || (property_get_bool("sys.gammaos.nano.app_launched", false)
               && android::base::GetProperty("sys.gammaos.nano.launch_app", "") == pkg)
           || overlayHasForegroundService(pkg);
}

// Run a shell command and return its trimmed stdout (first use: pm path / settings).
static std::string overlayShellCapture(const char* cmd) {
    std::string out;
    FILE* f = popen(cmd, "r");
    if (!f) return out;
    char b[512];
    size_t n;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) out.append(b, n);
    pclose(f);
    while (!out.empty() &&
           (out.back() == '\n' || out.back() == '\r' || out.back() == ' '))
        out.pop_back();
    return out;
}

// Quick Menu: replicate the GammaOS legacy "Kill Background Apps" / "Kill All
// Apps" global actions. `pm list packages -3` enumerates only third-party
// (non-system) packages, mirroring the legacy action's FLAG_SYSTEM skip;
// force-stopping a package that is not running is a harmless no-op, so the
// observable result (every third-party app stopped) matches the legacy
// ActivityManager.forceStopPackage sweep over running processes. The Kill
// Background variant skips the current foreground package so the running game
// keeps going. Runs on a detached thread because the sweep shells out per
// package and must not stall the render loop.
void NanoMenu::quickKillApps(bool includeForeground, overlaypause::Release release) {
    // Kill Background keeps the app in front, as nano-144 does. While the game is paused through its
    // lifecycle, the app in front is ShaderControl's pause activity (skipped below as gammaos), not the
    // game: then the app under the overlay is the one to keep. On Linux the shell gate refuses both
    // dumpsys and pm, so nothing is listed and nothing is stopped.
    std::string fg;
    if (!includeForeground) {
        bool pauseActivity = false;
        fg = overlayResolveForegroundPkg(&pauseActivity);
        if (fg.empty() && pauseActivity) fg = mOverlayPausedPkg;
    }
    const uint32_t launchGen = mLaunchGen.load();
    std::thread([this, includeForeground, fg, release, launchGen]() {
        overlayPauseStopping(release);   // Kill All: the gated game reads its stop (Linux)
        std::string list = overlayShellCapture("pm list packages -3 2>/dev/null");
        size_t pos = 0;
        int killed = 0;
        while (pos < list.size()) {
            size_t nl = list.find('\n', pos);
            std::string line = list.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = (nl == std::string::npos) ? list.size() : nl + 1;
            const char* pfx = "package:";
            size_t p = line.find(pfx);
            std::string pkg = (p == std::string::npos) ? line : line.substr(p + strlen(pfx));
            while (!pkg.empty() && (pkg.back() == '\r' || pkg.back() == '\n' || pkg.back() == ' '))
                pkg.pop_back();
            if (pkg.empty() || pkg.find('.') == std::string::npos) continue;
            if (pkg.find("gammaos") != std::string::npos) continue;          // never ourselves
            if (!includeForeground && !fg.empty() && pkg == fg) continue;    // keep the running game
            // The sweep takes seconds and the launcher works meanwhile: what the user started since is
            // not one of the apps to stop.
            if (mLaunchGen.load() != launchGen &&
                android::base::GetProperty("sys.gammaos.nano.launch_app", "") == pkg) continue;
            nanoseam::apps::forceStop(pkg);
            killed++;
        }
        ALOGI("nano: quickKillApps(includeForeground=%d) force-stopped %d third-party packages",
              includeForeground, killed);
        // The game was stopped paused: its pause is cleared once it has gone, never resumed first.
        overlayPauseRelease(release);
    }).detach();
}

// Quick Menu -> Kill All Apps (in-game overlay). Hard-stop EVERY third-party app, the
// foreground game included, and drop back to the home launcher. Simply force-stopping
// the running game makes RootWindowContainer relaunch it (its launch state is still
// live -- the user "can still hear the game after Kill All"), so clear the relaunch
// triggers and become the wallpaper launcher FIRST -- exactly as overlayQuitToHome
// does for a clean quit -- then force-stop everything. NOTE: no pending_exit here; in
// overlay-home mode that can spawn a DRM-home nano that fights the SF overlay launcher.
void NanoMenu::overlayKillAll() {
    overlayListsNow("the home");
    mOverlayWallpaper = true;
    overlayApplyPresentMode();   // mode flip without hide+show: opaque + vsync lock
    property_set("sys.gammaos.nano.app_launched", "0");
    commitLaunch(LaunchTuple().app(""));
    property_set("sys.gammaos.nano.return_apps", "0");
    property_set("persist.gammaos.nano.qr_prepared", "0");
    property_set("persist.gammaos.nano.qr_core", "");
    const bool held = overlayGameRelease();
    mOverlayPausedPkg.clear();
    unlink(kOverlayFrozenMarker);
    esdeReturnHome();
    appSessionForgetLeft("");   // every app is closed, a kept one too
    overlayBecameHome();   // chosen in the Quick Menu: its Close row goes with the app
    // Force-stop ALL incl the game; app_launched=0 blocks the relaunch. Its pause is cleared after.
    quickKillApps(true, overlaypause::releaseCall(held, false, false, false));
}

// Close the app the overlay is sitting over before another launch takes the screen. What is done is
// NanoLaunchGuard's decision (host-tested), from what the app is and whether it ever drew a window:
//  - A game that responds (RetroArch) is asked to quit itself through ESC and waited for,
//    so it saves its state; force-stop is the last resort for one that does not exit.
//  - An app that never drew a window (a launch that hung, bad content or a bad core: launchhang) has
//    nothing to save and would swallow the next start (the launch lands in its dead activity record),
//    so it is force-stopped at once, with no ESC wait.
//  - A plain app is force-stopped. A "Keep Running in Background" app or one with a foreground
//    service is left running, never waited for.
// Blocks up to ~10 s, so callers run it off the render thread. The caller has already set killing=1.
// FROM_PROPS: OLD came from the framework's launch_app, not the overlay's record: with no process of it
// there is nothing to close (and no ESC may be sent, it would reach whatever else is in front).
// HELD: the overlay held OLD paused (overlayGameRelease: the hold was abandoned, OA-69 Q4); the pause is
// released around each way out below as linux-next's releaseCall says (NanoOverlayPause.h).
void NanoMenu::overlayCloseRunningApp(const std::string& old, const std::string& next, bool fromProps, bool held) {
    if (old.empty()) {
        overlayPauseRelease(overlaypause::releaseCall(held, false, false, false));
        return;
    }
    namespace guard = nanolaunchguard;
    // Its pids first: dumpsys drops the ProcessRecord seconds before the process exits, so the pids are
    // captured now and kill(pid,0) on them says when it is really gone.
    std::set<int> oldPids = overlayGetPids(old.c_str());
    guard::Input in;
    in.target = next;
    in.old.pkg = old;
    in.old.running = !oldPids.empty() || !fromProps;
    in.old.escApp = guard::isEscApp(old);
    in.old.onPanel = !mPanelApp.empty() && old == mPanelApp;
    // RetroArch is never kept by a foreground service; the list can keep it.
    in.old.keepAlive = backgroundHas(old) || (!in.old.escApp && overlayHasForegroundService(old));
    const nanoseam::launchwatch::Signals watch = nanoseam::launchwatch::current();
    in.old.drew = guard::drewFrom(old, watch.app, watch.drawn, watch.startMs, (int64_t)elapsedRealtime());
    const guard::Decision d = guard::decide(in);
    switch (d.step) {
        case guard::Step::Nothing:
        case guard::Step::Resume:
            ALOGI("overlay: nothing to close for %s (running=%d)", old.c_str(), in.old.running ? 1 : 0);
            // Still running (the same package started warm, or the same session): resumed as a kept app
            // is; gone: the pause's state is cleared.
            overlayPauseRelease(overlaypause::releaseCall(held, in.old.running, false, true));
            return;
        case guard::Step::LeaveRunning:
            // Do NOT force-stop a "Keep Running in Background" app when switching away from it - it must
            // stay alive so re-selecting it later resumes warm. Same for an app running a foreground
            // service (see overlayHasForegroundService). It does not hold the launch up either.
            ALOGI("overlay: %s is kept running, the launch of %s does not wait for it", old.c_str(), next.c_str());
            // Resumed as a menu close resumes it, RetroArch's PAUSE_TOGGLE included, so Nano never leaves
            // it paused in the background, and waited for before the next app starts over it, so the
            // pause activity never lands on top of that app.
            overlayPauseRelease(overlaypause::releaseCall(held, true, false, true));
            return;
        case guard::Step::ForceStopNow: {
            const overlaypause::Release release = overlaypause::releaseCall(held, false, false, true);
            overlayPauseStopping(release);   // let through to its stop (Linux: the gate opens)
            nanoseam::apps::forceStop(old);
            // Until the process is really gone (a force-stop of a hung one takes a moment), so the new
            // start does not race the husk. At most 3 s.
            for (int i = 0; i < 30 && overlayAnyAlive(oldPids); i++) usleep(100000);
            usleep(200000);
            overlayPauseRelease(release);   // cleared once it has gone
            ALOGW("overlay: %s force-stopped before the launch of %s (%s)", old.c_str(), next.c_str(),
                  in.old.drew == guard::Drew::No ? "it never drew a window" : "not a game that saves");
            return;
        }
        case guard::Step::EscThenForceStop:
            break;
    }
    // CLEAN SELF-CLOSE (no force-stop): send ESC (RetroArch saves its state, then quits itself),
    // and WAIT for the captured pids to ACTUALLY die via kill(pid,0). The old game closes itself cleanly
    // (saving state) and the new ROM launches only once it is truly gone. The death lands under
    // killing=1 so the AMS overlay hook ignores it.
    // Restore the game's input, then ask PhoneWindowManager to send ESCAPE (overlay_esc ->
    // triggerVirtualKeypress, the SAME path the back-long-press uses; a shell-injected ESC is ignored by
    // RetroArch). The game must be the focused foreground window for this to land, which it is (the
    // overlay is an SF layer, not a focusable window).
    // Paused under the overlay (OA-69 Q4): the pause lets the ESC through first and returns once the
    // game can take it (lifecycle: back in front; Linux: the hook's gate open); the game is not resumed
    // as a menu close would, the overlay stays up through the hand-off.
    overlayPauseRelease(overlaypause::releaseCall(held, false, true, true));
    mEscGate.open();
    property_set("sys.gammaos.nano.overlay_esc", "1");
    if (!oldPids.empty()) {
        bool alive = true;
        for (int i = 0; i < d.escWaitMs / 100 && alive; i++) {   // up to escWaitMs for save+quit
            usleep(100000);
            // Re-send ESC a couple more times early, in case the first was dropped while focus
            // settled after drop_input cleared.
            if (i == 15 || i == 35) property_set("sys.gammaos.nano.overlay_esc", "1");
            alive = overlayAnyAlive(oldPids);
        }
        if (alive) {
            // Last resort ONLY (it never exited - a hung save): force-stop so the relaunch does not
            // race a stuck instance.
            nanoseam::apps::forceStop(old);
            usleep(400000);
            ALOGW("overlay: %s did not self-exit %d ms after ESC, force-stopped", old.c_str(), d.escWaitMs);
        } else {
            ALOGI("overlay: %s self-exited cleanly (saved state) before launch", old.c_str());
        }
    } else {
        usleep(2500000);   // pids unknown: give the ESC time to save and quit
        ALOGI("overlay: ESC-exited %s (pids unknown, fixed wait)", old.c_str());
    }
    mEscGate.close(false);   // left open: the launch that follows needs it
}

// PKG saves as it ends (nanoseam::overlaylaunch::cleanCloseMs) and may still be at it after Close Game, Back
// or Home, with Nano usable meanwhile. A game started now would land in the app that ends and be stopped with
// it, so the launch waits: for PhoneWindowManager's stop (sys.gammaos.nano.closing), then for a stop of its
// own, which system_server holds until a close under way is done. Runs on the launch worker.
static void overlayWaitCleanClose(const std::string& pkg, int closeMs) {
    for (int i = 0; android::base::GetProperty("sys.gammaos.nano.closing", "") == pkg; i++) {
        if (i * 100 >= closeMs + 2000) {   // its writer died: not waited for again
            property_set("sys.gammaos.nano.closing", "");
            break;
        }
        usleep(100000);
    }
    const std::set<int> pids = overlayGetPids(pkg.c_str());
    if (pids.empty()) return;
    ALOGI("overlay: %s still runs, closed before its launch", pkg.c_str());
    nanoseam::apps::forceStop(pkg);
    for (int i = 0; i < 30 && overlayAnyAlive(pids); i++) usleep(100000);
}

// The signals of a launch that is over with nothing of it running (failed, given up, or ended with the old
// game): the retroarch trigger first, so nothing can start it again, then the app, its game (with their
// files) and the start watch's keys. `killing` and the Quick Resume prime are the caller's.
static void clearLaunchSignals() {
    property_set("service.bootanim.nano_retroarch", "0");
    property_set("sys.gammaos.nano.launch_intent", "");
    commitLaunch(LaunchTuple().romPath(""));   // launch_rom, and the launch_game a launch already set
    property_set("sys.gammaos.nano.launch_core", "");
    property_set("sys.gammaos.nano.app_launched", "0");
    property_set("sys.gammaos.nano.launch_app", "");
    property_set("sys.gammaos.nano.launch_start_ms", "");
    property_set("sys.gammaos.nano.win_drawn_pkg", "");
}

// The record of what runs under the menu (setLaunchRomPath and setLaunchGame's keys), read before another
// launch's is written, so a refused launch can put it back.
namespace {
struct LaunchRecord {
    std::string time, launchRom, system, game, gameCore;
    std::string dpadDefault, dpadGame;   // the running game's D-pad default and key (NanoDpadDefaults.h)
};
LaunchRecord launchRecordNow() {
    LaunchRecord r;
    r.time = android::base::GetProperty("sys.gammaos.nano.launch_time", "");
    r.launchRom = android::base::GetProperty("sys.gammaos.nano.launch_rom", "");
    r.system = android::base::GetProperty("sys.gammaos.nano.launch_system", "");
    r.game = android::base::GetProperty("sys.gammaos.nano.launch_game", "");
    r.gameCore = android::base::GetProperty("sys.gammaos.nano.launch_game_core", "");
    r.dpadDefault = android::base::GetProperty(dpadaxis::kDefaultKey, "");
    r.dpadGame = readPathFile(dpaddefault::kRunningGameFile);
    if (r.game.empty() && !r.time.empty()) {   // a path too long for a property: setLaunchGame's file
        const std::string f = readPathFile(kLaunchGameFile);
        if (f.size() > r.time.size() && f.compare(0, r.time.size() + 1, r.time + "\n") == 0)
            r.game = f.substr(r.time.size() + 1);
        while (!r.game.empty() && (r.game.back() == '\n' || r.game.back() == '\r')) r.game.pop_back();
    }
    return r;
}
void restoreLaunchRecord(const LaunchRecord& r) {
    commitLaunch(LaunchTuple().romPath(r.launchRom));
    android::base::SetProperty("sys.gammaos.nano.launch_time", r.time);   // before the game: its file names it
    commitLaunch(LaunchTuple().game(r.system, r.game, r.gameCore));
    commitLaunch(LaunchTuple().dpadDefault(r.dpadDefault));
    writePathFile(dpaddefault::kRunningGameFile, r.dpadGame);
}
}  // namespace

// A launch Nano started drew no window within its limit (overlayPoll's watch; kStartWatchMs on Android):
// the game or app is stopped, the menu says so, and Nano stays up as the launcher, working. Nothing in it
// can be saved: it never ran. Runs once per failed launch (the watch ends here), on the poll thread: the stop is on a
// thread of its own.
void NanoMenu::overlayLaunchFailed(const std::string& target) {
    const std::string pkg = target;   // a copy: TARGET is mOverlayLaunchTarget, which is cleared below
    ALOGW("overlay: %s drew no window %lld ms after its start: the launch failed, stopping it", pkg.c_str(),
          (long long)(uptimeMillis() - mOverlayLaunchStartedMs.load()));
    const bool game =
            nanolaunchguard::launchIsGame(pkg, overlayLaunchedRomPath());   // a long path is in its file
    mOverlayLaunchWatch = false;
    mOverlayLaunchPending = false;
    mOverlayLaunchTarget.clear();
    // The launch signals first, so stopping the app cannot start it again (the same as the Back hold).
    clearLaunchSignals();
    property_set("persist.gammaos.nano.qr_prepared", "0");
    nanoseam::overlaylaunch::giveUp(pkg);
    overlayStayAsLauncher("launch failed");
    property_set("sys.gammaos.nano.drop_input", "1");   // Nano owns the input
    showXmbMessage(trDyn(game ? "The game did not start" : "The app did not start"),
                   trDyn("It was stopped. You can try again."), 300);
    mDisplayDirty = true;
}

void NanoMenu::overlaySwitchRefused(bool game, bool held, const std::string& old, const std::string& why) {
    // Worker thread: post to the menu thread (overlayPoll consumes it). Nothing was closed and the
    // platform's pause still holds the game (Linux: the stage's reason menu and the hook's gate), but
    // overlayLaunchCommand let go of the menu's hold record and of the app under the overlay: the poll
    // takes both again. The flag is set last, so the poll that sees it sees the rest.
    mSwitchRefusedOld = old;
    mSwitchRefusedWhy = why;
    mSwitchRefusedGame = game;
    mSwitchRefusedHeld = held;
    mSwitchRefused = true;
}

void NanoMenu::overlayLaunchCommand(const std::string& pkg, const std::string& amCmd, bool game,
                                    const std::string& arcadeCore, const std::string& arcadeRom,
                                    const DiscIndexWrite& discIndex, const LaunchKeys& keys) {
    // A BIOS install runs: emulators are being written.
    if (biosWorkerBusy()) { showLaunchBusyToast(); return; }
    // Emulator files move, a card is adopted, or the card they are kept on is still mounting: only
    // what that touches waits (overlayLaunchWaits), so Android Settings, a browser or a plain app
    // starts. Waiting on the look after a game's move, or on the card, the launch is queued and
    // starts by itself (emuMoveWaitTick); the other waits are said, as before.
    if (overlayLaunchWaits(pkg, game)) {
        const bool queue = emuQuietMoveRunning() || !(emuSdAdopting() || emuMoveRunning());
        mLaunchQueued = queue ? QueuedLaunch{pkg, amCmd, game, arcadeCore, arcadeRom, discIndex, keys} : QueuedLaunch();
        ALOGI("overlay: %s waits for emulator files%s", pkg.c_str(), queue ? " (queued)" : "");
        showLaunchBusyToast();
        return;
    }
    mLaunchQueued = QueuedLaunch();
    // The launch goes ahead: what runs from here on, for the button map over it (RetroArch's own
    // content_history.lpl names its core). An app has no game, so the map does not take the old game's
    // system and ROM for it (an emulator opened on its own menu), as the home's launchInstalledApp does.
    const LaunchRecord oldRecord = launchRecordNow();
    if (keys.record == LaunchKeys::Record::App) {
        commitLaunch(LaunchTuple()
                .romPath("")
                .core(""));
    } else if (keys.record == LaunchKeys::Record::Game) {
        // launch_rom and launch_core too: a game the home started over there left its own.
        commitLaunch(LaunchTuple()
                .romPath("")
                .core("")
                .game(keys.system, keys.rom, keys.core));
    }
    // NOTE: no "pkg == mOverlayPausedPkg -> resume" shortcut here. A single
    // emulator package (com.retroarch.aarch64) hosts MANY games, so selecting a
    // different ROM of the running emulator MUST relaunch with the new ROM, not
    // resume the old game. The same-app resume shortcut lives in
    // overlayLaunchPackage (plain apps only); selecting a game always (re)launches.

    // The old app saves and quits on ESC (overlayCloseRunningApp): it must run (PLAN.md 1.4).
    overlayLetGameRun(1500);
    std::string old = mOverlayPausedPkg;
    const bool held = overlayGameRelease();   // abandoned around the old app's exit, never resumed first
    bool oldFromProps = false;
    const bool startsApp = amCmd.find("am start") != std::string::npos;
    if (old.empty()) {
        // The overlay has no record of a running app (the Back hold and Home clear it, an app started
        // outside the overlay never had one), but the framework may still have one running or stuck: a
        // game left saving, or a launch that never drew a window. It must not swallow this launch (the
        // start would land in its activity record), so it is closed like the overlay's own (launchhang).
        const std::string la = android::base::GetProperty("sys.gammaos.nano.launch_app", "");
        const nanoseam::launchwatch::Signals watch = nanoseam::launchwatch::current();
        const nanolaunchguard::Drew drew =
            nanolaunchguard::drewFrom(la, watch.app, watch.drawn, watch.startMs, (int64_t)elapsedRealtime());
        if (nanolaunch::isValidPackageName(la) &&
            nanolaunchguard::useLaunchedApp(la, property_get_bool("sys.gammaos.nano.app_launched", false), pkg,
                                            mPanelApp, startsApp, drew)) {
            old = la;
            oldFromProps = true;
            ALOGI("overlay: no record of a running app, the framework's %s is closed before %s", la.c_str(),
                  pkg.c_str());
        }
    }
    mOverlayPausedPkg.clear();
    unlink(kOverlayFrozenMarker);

    // Hold the overlay up through the transition; overlayPoll() dismisses onto the
    // new app once it resumes (so the user never sees the dying app or a black
    // frame). Armed synchronously before the worker thread starts.
    mOverlayLaunchWatch = false;   // set by the worker when this is a cold start of an app (below)
    mOverlayLaunchStartedMs = 0;   // set by the worker at the start command: until then the old app is closing
    mOverlayLaunchPending = true;
    // review50: a place the home left for an earlier search launch is over once this process launches
    // something else (its own place, if any, is in memory): never applied to this launch's return.
    property_set("sys.gammaos.nano.return_game", "");
    // review50: marks this launch for the Back hold's 4 s repeat (PhoneWindowManager nanoBackHoldEscCheck),
    // which must not take a launch begun after the hold for the hold's own (it would end it).
    property_set("sys.gammaos.nano.launch_begun", std::to_string((long long)elapsedRealtime()).c_str());
    mLaunchHandOffMs = elapsedRealtime();
    mOverlayLaunchTarget = pkg;
    mOverlayLaunchStartMs = uptimeMillis();
    mOverlayLaunchLastCheckMs = 0;

    // Dual screen: launches go to the main screen (display 0: the monitor, or the built-in screen while
    // that is the main screen), whichever display has the controller; an app already on the second
    // screen moves there.
    const bool dualMonitor = mDualPanel;
    const uint32_t goHomeAtStart = mGoHomeCount.load();
    const uint32_t launchGen = mLaunchGen.fetch_add(1) + 1;
    // The Dolphin game this launch starts (its record, written above), for its Wii layouts' step.
    const bool dolphin = pkg == "org.dolphinemu.dolphinemu";
    const std::string dolphinRom = dolphin && game ? overlayLaunchedRomPath() : std::string();
    const std::string dolphinSystem =
        dolphin && game ? android::base::GetProperty("sys.gammaos.nano.launch_system", "") : std::string();

    // Do the (possibly slow) clean exit + launch off the render thread so the XMB
    // keeps animating during the handoff.
    std::thread([this, old, oldFromProps, held, startsApp, pkg, amCmd, game, dualMonitor, arcadeCore, arcadeRom, discIndex,
                 goHomeAtStart, launchGen, dolphin, dolphinRom, dolphinSystem, keys, oldRecord]() {
        // Guard the whole exit+launch transition: RootWindowContainer skips ALL of
        // its startHome handling while killing=1, so force-stopping the old app
        // cannot make it falsely detect the (not-yet-registered) new app as
        // "exited" and tear it down. Same guard the home-mode nanoKillAppAndRestart
        // uses. Cleared only once the new app is actually the resumed activity.
        property_set("sys.gammaos.nano.killing", "1");

        // KEEPRUN (parity item 19): where the platform parks (Linux with Cap::KeepRunning), an app set to
        // keep running is not closed for another app's launch, as Android leaves it running: the start
        // below parks it. The firmware never parks, and overlayCloseRunningApp leaves it running there.
        const bool parkOld = !old.empty() && old != pkg && nanoplat::get().pause->parks() && backgroundHas(old) &&
                             !nanolaunchguard::isEscApp(old);
        if (!parkOld) {
            std::string closeWhy;
            switch (nanoseam::overlaylaunch::closeForSwitch(&closeWhy)) {
                case nanoseam::overlaylaunch::Closed::Shared:
                    overlayCloseRunningApp(old, pkg, oldFromProps, held);
                    break;
                case nanoseam::overlaylaunch::Closed::Gone:
                    overlayPauseRelease(overlaypause::releaseCall(held, false, false, true));
                    break;
                case nanoseam::overlaylaunch::Closed::Refused:
                    ALOGW("overlay: switch to %s refused: %s", pkg.c_str(), closeWhy.c_str());
                    if (mLaunchGen.load() != launchGen) return;   // a newer launch owns the screen and the guard
                    property_set("sys.gammaos.nano.killing", "0");
                    // The old game goes on, with its record; its Quick Resume prime was never touched.
                    if (keys.record != LaunchKeys::Record::None && mLaunchGen.load() == launchGen)
                        restoreLaunchRecord(oldRecord);
                    overlaySwitchRefused(game, held, old);
                    return;
                case nanoseam::overlaylaunch::Closed::Ended:
                    // The prime is the old game's still: the session keeps or drops it by how it closed.
                    if (mLaunchGen.load() == launchGen) {
                        clearLaunchSignals();
                        property_set("sys.gammaos.nano.killing", "0");
                    }
                    return;
            }
        }
        // Close Game and Home held bring the home up before the close is through. A game of the same app
        // picked there meanwhile (the next RetroArch game) starts after it, or the close would end the new game.
        if (startsApp) nanoplat::get().pause->waitClosed(pkg, overlaypause::kCloseBeforeLaunchMs);
        const int cleanCloseMs = startsApp ? nanoseam::overlaylaunch::cleanCloseMs(pkg) : 0;
        if (cleanCloseMs > 0 && !backgroundHas(pkg)) overlayWaitCleanClose(pkg, cleanCloseMs);
        // review50: Back held 3 s while the old app was closing (an ESC save waits up to 10 s) ended this
        // launch (go_home cleared the pending launch and its watch): the new app is not started behind
        // Nano's menu, unwatched and never shown. Checked before the disc settle, so a launch given up moves
        // no save state either.
        if (mGoHomeCount.load() != goHomeAtStart) {
            ALOGI("overlay: launch of %s given up: Back was held while the old app closed", pkg.c_str());
            // The old app died under killing=1, so neither the framework's death hook nor the Back hold
            // (which leaves them to that hook when it plans an ESC) cleared the launch signals: cleared
            // here as a failed launch's are, unless the old app is still running (kept in the background).
            // Only while no newer launch began (review50: the user may have picked another game meanwhile;
            // its worker owns these signals and killing from then on).
            if (mLaunchGen.load() != launchGen) return;
            if (old.empty() || overlayGetPids(old.c_str()).empty()) {
                clearLaunchSignals();
                property_set("persist.gammaos.nano.qr_prepared", "0");   // the old game was left, as at any exit
            }
            property_set("sys.gammaos.nano.killing", "0");
            return;
        }
        // A multi-disc game's disc index file again, now that the game under the overlay is closed:
        // RetroArch saves its own as it closes if a disc changed in that game, over the one
        // overlayLaunchGame wrote, and its auto save state (the resume point) is on the disc it ended on.
        if (!discIndex.path.empty()) {
            const int err = discSettle(discIndex, true);   // its resume point too (discSettle)
            if (err) ALOGW("overlay: cannot write %s (%s)", discIndex.path.c_str(), strerror(err));
        }
        // Thimsy's arcade remap (NanoArcadeRemap.h) now that the game under the overlay is closed:
        // RetroArch writes its remaps when it closes, so the writer stands down while it runs. Run
        // before overlayCloseRunningApp, a switch from one RetroArch game to an arcade game always
        // found RetroArch running. The config lock is waited for up to a second (nanohotkeys::arcadeRemap).
        if (!arcadeCore.empty()) nanohotkeys::arcadeRemap(arcadeCore, arcadeRom);
        // review X1 (sections 7.8, 7.9): gammapad's session for this app before it is started, so its
        // limit and standby slots (Joey64) are in place before it reads its pads; waited for up to 300 ms
        // here, on the worker (nothing waits on the render or input thread), and not at all when no
        // gammapad runs to answer (appSessionAnswered). The same package continues
        // its session (a relaunch keeps the idle slots); another package ends the old one.
        // D-pad Acts As's default, resolved here (a Wii disc's read can block on a share) and published
        // before gammapad's session and the start; a switch of game under one stage reads it too.
        if (!keys.dpadKey.empty()) dpadLaunchGame(keys.dpadKey, keys.rom, keys.system, pkg);
        else if (!keys.dpadApp.empty()) commitLaunch(LaunchTuple().dpadDefault(keys.dpadApp));
        if (startsApp) {
            const int seq = appSessionWrite(pkg);
            if (seq > 0 && appSessionAnswered() && !appSessionWait(seq, nullptr))
                ALOGW("overlay: gammapad did not acknowledge session seq %d in %d ms, launching anyway", seq,
                      (int)nanoslots::kSessionAckMs);
        }
        emuSettingsSyncLaunch(pkg);   // its settings as the card has them
        // Track for the framework: RootWindowContainer raises the overlay launcher
        // when this app exits, and PhoneWindowManager's back-long-press exit fires
        // (both gated on app_launched=1).
        // launchhang: a COLD start of an app is watched. system_server writes win_drawn_pkg=<pkg> when the
        // launched app draws its first window (ActivityRecord.onFirstWindowDrawn, once per activity); it
        // is cleared first, and Back held (ThimsyBackHold) reads it with launch_start_ms. A warm start
        // (a kept app that is still running: its window was drawn long ago) is not watched and counts
        // as drawn. A command that starts nothing (a move between screens) has nothing to draw.
        // Warm when it is a kept app, the app in front, or has a process (three independent signs, so one
        // lookup that misses, e.g. a process named differently from its package, does not make a working
        // app look like a hung start).
        const bool cold = startsApp && !pkg.empty() &&
                          !backgroundHas(pkg) && overlayResolveForegroundPkg() != pkg &&
                          overlayGetPids(pkg.c_str()).empty();
        property_set("sys.gammaos.nano.win_drawn_pkg", cold ? "" : pkg.c_str());
        property_set("sys.gammaos.nano.launch_start_ms", std::to_string((long long)elapsedRealtime()).c_str());
        // Thimsy's Wii Remote layouts (NanoDolphinWii.h) before Dolphin starts (nothing while it runs).
        if (dolphin) nanohotkeys::dolphinWiiBeforeLaunch(dolphinRom, dolphinSystem);
        if (!pkg.empty())
            commitLaunch(LaunchTuple().app(pkg.c_str()));
        property_set("sys.gammaos.nano.app_launched", "1");
        // GammaOS Nano: arm the boot-anim hand-off signal that the DRM-home launch path also sets
        // (NanoMenuInput.cpp launchXmbGame / MENU_RECENT). On minimal_boot, WindowManagerService.
        // performEnableScreen ENABLES framework input dispatch only on its "full" branch, which is
        // gated on service.bootanim.nano_retroarch==1; the preload branch (nano home) leaves dispatch
        // OFF (nano reads evdev directly). This resident-overlay launch path never set nano_retroarch,
        // so a framework app launched through the overlay could stay in the preload branch with input
        // dispatch globally disabled - dead controls. This bit RetroArch launched right after a
        // session that was not a framework activity (it never opened the gate, and
        // the overlay launch that followed did not either). Setting it here makes the overlay launch
        // match the DRM-home launch. Quick-Resume / background preloads use a separate path (not this
        // worker), so they are unaffected and the nano home stays in the preload branch.
        commitLaunch(LaunchTuple().retroarch("1"));
        // Free the kernel's reclaimable caches for the launching app while the launch
        // effect is still playing (this is the worker thread, off the render loop).
        nanoDropReclaimableCaches();
        // GammaOS dual-screen: once the resident overlay home is up (app_launched=1),
        // app/game relaunches funnel through here instead of the framework home path,
        // which has no display target - so without this they default to display 0 (the
        // bottom, where the overlay home + Control Center live) and the TOP panel stays
        // blank. Pin the launch to the top panel like the first launch does. The Control
        // Center path sets its own --display (bottom for a secondary app), which we
        // respect; commands that are not `am start` (rare) are left untouched.
        {
            int primaryPort = property_get_int32("persist.gammaos.nano.primary_display", 0);
            int td = property_get_int32("persist.gammaos.nano.cc.topdisplay", 2);
            std::string finalCmd = amCmd;
            size_t sp = finalCmd.find("am start");
            // Do NOT pin a dual-stack app to the top panel: it must launch on the
            // default display (0), where DualStackController forces the tall 640x960
            // canvas and mirrors it across both panels. Only ordinary apps get pinned
            // to the top. (A caller that already set --display is respected either way.)
            // Only inject --display on multi-screen devices (primary_display > 0, i.e.
            // a secondary port holds the XMB). Single-screen devices have only display 0
            // and would black-screen if directed to a non-existent display 2.
            // Also skip the top-pin for a dual-SCREEN "run on primary" app (e.g. cocoonshell): it
            // must launch on the default display (0/bottom) so its main lands there and it can open
            // its own second activity on the top panel, matching the cold-launch routing.
            if (sp != std::string::npos && finalCmd.find("--display") == std::string::npos
                    && !dualstackHas(pkg) && !primaryScreenHas(pkg) && primaryPort > 0)
                finalCmd.insert(sp + 8, " --display " + std::to_string(td));
            else if (sp != std::string::npos && finalCmd.find("--display") == std::string::npos && dualMonitor)
                finalCmd.insert(sp + 8, " --display 0");
            // review50: once more right before the start (the disc settle, the remap and the lookups above
            // take time): a Back hold meanwhile starts nothing either (the signals were just set: undone).
            if (mGoHomeCount.load() != goHomeAtStart) {
                ALOGI("overlay: launch of %s given up: Back was held before its start", pkg.c_str());
                if (mLaunchGen.load() != launchGen) return;   // a newer launch owns the signals now
                clearLaunchSignals();
                property_set("persist.gammaos.nano.qr_prepared", "0");
                property_set("sys.gammaos.nano.killing", "0");
                return;
            }
            // The old game has gone and this one starts now: its Quick Resume prime takes the place of the
            // old one's. Not at the pick: until here a shutdown, a refusal or a give-up leaves the old
            // game's, which is the state that was saved.
            if (mLaunchGen.load() == launchGen) overlayPrimeResume(keys);
            mOverlayLaunchWatch = cold;   // before the time, so a poll that sees the time sees the watch
            mOverlayLaunchStartedMs = uptimeMillis();
            std::string startWhy;
            if (!nanoseam::overlaylaunch::start(pkg, finalCmd, &startWhy, parkOld)) {
                ALOGW("overlay: launch of %s did not start: %s", pkg.c_str(), startWhy.c_str());
                if (mLaunchGen.load() == launchGen) {
                    clearLaunchSignals();
                    property_set("persist.gammaos.nano.qr_prepared", "0");
                    // A kept app was not parked: it is still under the menu, with its record, and
                    // still the app that runs.
                    if (parkOld) {
                        commitLaunch(LaunchTuple().app(old.c_str()));
                        property_set("sys.gammaos.nano.app_launched", "1");
                    }
                    if (parkOld && keys.record != LaunchKeys::Record::None) restoreLaunchRecord(oldRecord);
                    property_set("sys.gammaos.nano.killing", "0");
                    if (parkOld)   // nothing was parked: it is still held
                        overlaySwitchRefused(game, held, old, nanoseam::programs::troubleText(startWhy));
                }
                return;
            }
        }
        // The kept app is parked (or closing): its pause is let go, as a kept app's is on the way home.
        if (parkOld) overlayPauseRelease(overlaypause::releaseCall(held, true, false, false));
        ALOGI("overlay: launched %s", pkg.c_str());

        // Release the guard only once the new app is the resumed activity (or a
        // timeout), so RootWindowContainer never sees the gap between the old app
        // dying and the new one registering.
        for (int i = 0; i < 40; i++) {
            usleep(100000);
            if (pkg.empty() || nanoseam::overlaylaunch::startedInFront(pkg, overlayResolveForegroundPkg())) break;
        }
        // A newer launch (after a Back hold ended this one) holds the guard for its own transition.
        if (mLaunchGen.load() == launchGen) property_set("sys.gammaos.nano.killing", "0");
    }).detach();
}

// Quick Resume's prime for a launch over a running app, mirroring the home XMB launch (launchXmbGame): the
// boot resume dispatches on qr_core, so a prime left from an earlier game would resume the wrong one. On the
// Brick the resident overlay IS the home after the first game, so every launch after that comes through here.
void NanoMenu::overlayPrimeResume(const LaunchKeys& keys) {
    switch (keys.prime) {
        case LaunchKeys::Prime::Leave: return;
        case LaunchKeys::Prime::Clear:
            // RetroArch with Quick Resume off, a standalone or an app (none has a resume): no older game
            // either.
            property_set("persist.gammaos.nano.qr_prepared", "0");
            property_set("persist.gammaos.nano.qr_core", "");
            return;
        case LaunchKeys::Prime::Set: break;
    }
    setQrRomPath(keys.rom, keys.dpadKey);   // Quick Resume runs what was launched: a chosen disc's own file too
    property_set("persist.gammaos.nano.qr_core", keys.core.c_str());
    property_set("persist.gammaos.nano.qr_prepared", "1");
    property_set("persist.gammaos.nano.qr_game_name", keys.qrName.c_str());
    // Stage the DE cache for the QR preview, as the home's launch does. On a force-SF / overlay-home device
    // (e.g. Unisoc, where nano composites via a SurfaceFlinger layer) without this the DE cache is never
    // warmed and the next Quick Resume has no live preview (cache miss). do_populate resolves the ROM from
    // nano_qr_rom.txt (setQrRomPath above) and the core from qr_core; the edge-trigger reset in
    // nano_cache.sh makes the populate re-fire even if cache_op already held "populate".
    property_set("sys.gammaos.nano.cache_ready", "0");
    property_set("sys.gammaos.nano.cache_op", "populate");
    ALOGI("overlay: primed Quick Resume (qr_core=%s, rom=%s)", keys.core.c_str(), keys.rom.c_str());
}

bool NanoMenu::overlayKeptRunning(const std::string& pkg) {
    return backgroundHas(pkg) && !overlayGetPids(pkg.c_str()).empty();
}

bool NanoMenu::overlayLaunchPackage(const std::string& pkg) {
    if (pkg.empty()) return false;
    // A BIOS install runs: no launch (bringing back the app under the scrim is not one).
    if (biosWorkerBusy() && !(pkg == mOverlayPausedPkg && !mOverlayWallpaper)) { showLaunchBusyToast(); return true; }
    // Selecting the app that is ALREADY running = just resume it (one app per
    // package, unlike emulators). Games never take this path (see overlayLaunchGame).
    LaunchKeys keys;
    if (pkg == mOverlayPausedPkg) {
        // Scrim-over-app: dismiss the scrim to return to the running app.
        if (!mOverlayWallpaper) { overlayResume(); return true; }
        // Launcher mode (the overlay IS the home): overlayResume() is a deliberate no-op, so a
        // "Keep Running in Background" app that was exited to the menu would get stuck here. Its
        // process is still alive, so fall through and am-start its launcher activity - that brings the
        // existing task to the front WARM. Clear mOverlayPausedPkg first so overlayLaunchCommand does
        // NOT force-stop the very process we kept alive (which would cold-restart it).
        mOverlayPausedPkg.clear();
    } else {
        if (programRefused(std::string(), pkg, false)) return true;
        // Another app replaces the game: its record is written as the launch goes ahead, and as it starts
        // the next boot has no game to resume (launchInstalledApp's rule at the home).
        keys.record = LaunchKeys::Record::App;
        keys.prime = LaunchKeys::Prime::Clear;
        keys.dpadApp = dpadAppValue(pkg);   // an emulator opened with no game
        // The game Nano started last, kept running and brought back: its record stays.
        dpaddefault::Running run;
        if (keys.dpadApp == dpadaxis::keepValue(pkg) &&
            dpaddefault::parseRunning(readPathFile(dpaddefault::kRunningGameFile), &run) &&
            dpaddefault::runningBehind(run, pkg))
            keys.record = LaunchKeys::Record::None;
        // Where the platform lists the browsers, a page opened before (overlayLaunchUrl) is not this
        // app's: the browser started from Applications restores its own tabs (CU-BROWSER).
        if (nanoplat::get().emulators->listsBrowsers()) commitLaunch(LaunchTuple().intent(""));
    }
    // Plain app (Applications submenu): start its LAUNCHER activity. Resolve the
    // component and start it with `am start` rather than `monkey` - monkey cannot take
    // a --display flag, which overlayLaunchCommand needs to pin the app to the top panel
    // (otherwise a relaunch from the overlay home lands on the bottom display and the top
    // stays blank). Mirrors the Control Center's resolve-then-am-start idiom.
    // An app with an entry in nanolaunch::plainAppComponent (Flycast) is started by that component.
    const std::string cmd = nanolaunch::plainAppStartCommand(pkg);
    overlayLaunchCommand(pkg, cmd, false, std::string(), std::string(), DiscIndexWrite(), keys);
    return true;
}

// In-game (overlay) URL launch: start the chosen browser directly ON the URL with an
// explicit ACTION_VIEW intent, instead of the plain LAUNCHER start overlayLaunchPackage
// does (which would drop the URL and open the browser on its home page). Works for any
// browser.
bool NanoMenu::overlayLaunchUrl(const std::string& pkg, const std::string& comp,
                                const std::string& url) {
    if (pkg.empty() || url.empty()) return false;
    if (biosWorkerBusy()) { showLaunchBusyToast(); return true; }   // a BIOS install runs
    if (nanoplat::get().emulators->listsBrowsers()) {
        // CU-BROWSER: the URL goes in the intent file, as the home launch writes it, and the
        // launch itself is the overlay's start seam (parity item 4): its worker commits the
        // package, and the Linux launcher reads the page from the file. No am command exists here.
        // The game's ROM and core are not the browser's (as overlayLaunchPackage).
        commitLaunch(LaunchTuple().intent(writeUrlIntent(comp, url) ? "file" : ""));
        LaunchKeys keys;
        keys.record = LaunchKeys::Record::App;
        keys.prime = LaunchKeys::Prime::Clear;
        overlayLaunchCommand(pkg, "", false, std::string(), std::string(), DiscIndexWrite(), keys);
        return true;
    }
    std::string cmd = "am start -a android.intent.action.VIEW -d " + overlayShq(url);
    if (!comp.empty()) cmd += " -n " + overlayShq(comp);
    else               cmd += " " + overlayShq(pkg);
    cmd += " 2>/dev/null";
    overlayLaunchCommand(pkg, cmd);
    return true;
}

// OSK-over-app bridge. An app that needs text entry (e.g. WebView web fields)
// cannot rely on the framework leanback IME here: on this 1GB low-ram device it is
// OOM-killed the instant it cold-starts under a heavy WebView. Instead the app asks
// nano to host its own lightweight OSK over the live app:
//   app  writes the current field text to <filesDir>/nano_osk_in.txt (we read it once and remove it)
//   app  setprop sys.gammaos.nano.osk_dir  <filesDir>   (Linux: always the bridge's own folder)
//   app  setprop sys.gammaos.nano.osk_type text|password
//   app  setprop sys.gammaos.nano.osk_hint <label>  (optional: shown above the field)
//   app  setprop sys.gammaos.nano.osk_req  <id>     (triggers us)
//   app  setprop sys.gammaos.nano.osk_abort <id>    (its field went away: close, answer cancel)
//   we   raise the overlay (drop_input=1) in OSK-only mode, prefilled
//   commit -> write <filesDir>/nano_osk_out.txt, setprop osk_done ok:<id> (cancel:<id> if it can't), dismiss
//   cancel -> setprop osk_done cancel:<id>, dismiss
// Text travels through a file (props cap at 91 bytes; URLs/fields exceed that).
// Live typing: stream the current OSK buffer to the requesting app so the field
// fills as the user types, instead of only on commit. Writes the plain buffer to
// <dir>/nano_osk_live.txt (atomic temp+rename so the reader never sees a partial
// file) and bumps sys.gammaos.nano.osk_gen=<id>:<n>, which the app polls. Only runs
// during an app-hosted OSK session, and never for a masked field: a password goes to the app once, with
// the commit, and not to a file at every key.
void NanoMenu::oskPublishLive() {
    if (!mOskOverApp || mOskAppDir.empty() || !mOskPlaintext) return;
    // On disk before the gen bump.
    if (!nanoosk::writeText(mOskAppDir, "nano_osk_live.txt", mOskQuery)) return;
    char v[80];
    snprintf(v, sizeof v, "%s:%u", mOskAppReqId.c_str(), ++mOskAppGen);
    property_set("sys.gammaos.nano.osk_gen", v);
}

// Runs "ime enable <id>; ime set <id>" off the calling thread and logs the result.
// Android can be a while listing a keyboard on the first boot (setup finished before it knew the
// Nano keyboard), so one it calls unknown is tried again for half a minute.
// One "ime enable; ime set" on the calling thread (Keyboards.h); true when Android knew the keyboard.
static bool selectImeNow(const std::string& id) {
    return nanoseam::keyboards::select(id);
}

static void selectIme(const std::string& id) {
    std::thread([id] {
        for (int attempt = 0; attempt < 15; attempt++) {
            if (attempt) sleep(2);
            if (selectImeNow(id)) return;
        }
    }).detach();
}

// With the Nano keyboard off (persist.gammaos.nano.ime), the build's own keyboard
// (persist.gammaos.default_ime, an input method id); with neither, Android's default.
void NanoMenu::selectDefaultIme() {
    if (property_get_bool("persist.gammaos.nano.ime", true)) { selectNanoIme(); return; }
    char id[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.default_ime", id, "");
    if (id[0]) selectIme(id);
}

void NanoMenu::selectNanoIme() {
    if (!property_get_bool("persist.gammaos.nano.ime", true)) return;
    selectIme(NANO_IME);
}

// The ids of "ime list -s" (one per line) other than Nano's own, the best one: the hint (the keyboard the
// service found, sys.gammaos.nano.ime_other) if it is a plain id and not Nano's, else one named like
// Android's own (LatinIME), else the first. Empty when there is none.
static std::string pickOtherIme(const std::string& listOut, const std::string& hint) {
    auto plain = [](const std::string& id) {
        if (id.empty() || id.size() > 200) return false;
        for (char c : id) if (!isalnum((unsigned char)c) && c != '.' && c != '/' && c != '$' && c != '_') return false;
        return true;
    };
    auto ours = [](const std::string& id) { return id.rfind("com.gammaos.shadercontrol/", 0) == 0; };
    if (plain(hint) && !ours(hint)) return hint;
    std::string first, latin;
    size_t i = 0;
    while (i <= listOut.size()) {
        size_t e = listOut.find('\n', i);
        if (e == std::string::npos) e = listOut.size();
        std::string id = listOut.substr(i, e - i);
        while (!id.empty() && isspace((unsigned char)id.back())) id.pop_back();
        while (!id.empty() && isspace((unsigned char)id.front())) id.erase(id.begin());
        if (plain(id) && !ours(id)) {
            if (first.empty()) first = id;
            std::string low = id;
            for (char& c : low) c = (char)tolower((unsigned char)c);
            if (latin.empty() && low.find("latin") != std::string::npos) latin = id;
        }
        i = e + 1;
    }
    return latin.empty() ? first : latin;
}

// The service could not switch to the other keyboard itself (sys.gammaos.nano.ime_need_switch holds the
// field's package; the service's own attempts failed, found live 2026-12-09: Brave's address bar left
// Nano's keyboard current and nothing visible). Done as root with the same "ime enable; ime set" that
// gives Nano's keyboard back. Once per request, at most three per stay on the second screen's app, only
// while that app is the second screen's and Nano's keyboard is still the current one.
void NanoMenu::imeFallbackTick() {
    char need[PROPERTY_VALUE_MAX] = {};
    if (property_get("sys.gammaos.nano.ime_need_switch", need, "") <= 0 || !need[0]) return;
    property_set("sys.gammaos.nano.ime_need_switch", "");   // taken: the request is answered once
    if (mPanelApp.empty() || (strcmp(need, "1") != 0 && mPanelApp != need)) {
        ALOGI("keyboard: the service asked for a switch for %s, not the second screen's app: left", need);
        return;
    }
    if (mOskOverApp) return;   // Nano's own keyboard is up for a field of the game: not pulled from under it
    if (mImeFallbackTries >= 3) {
        ALOGW("keyboard: %d switches by Nano did not give %s the system keyboard: no more", mImeFallbackTries, need);
        return;
    }
    mImeFallbackTries++;
    char other[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.ime_other", other, "");
    const std::string hint = other;
    const int attempt = mImeFallbackTries;
    ALOGI("keyboard: the service could not switch for %s, switching as root (try %d)", need, attempt);
    std::thread([hint, attempt] {
        const std::string cur = nanoseam::keyboards::currentLine();
        if (cur.find("com.gammaos.shadercontrol") == std::string::npos) {
            ALOGI("keyboard: not Nano's keyboard now (%s): nothing to switch", cur.c_str());
            return;
        }
        const std::string id = pickOtherIme(nanoseam::keyboards::enabledList(), hint);
        if (id.empty()) {
            ALOGW("keyboard: no other keyboard in ime list (try %d)", attempt);
            return;
        }
        // The restore (ime_away 0) may have run while the two lookups above took their time: then the
        // switch must not happen, and if it did slip in, Nano's keyboard is given back again.
        if (!property_get_bool("sys.gammaos.nano.ime_away", false)) {
            ALOGI("keyboard: the second screen's keyboard ended meanwhile: no switch");
            return;
        }
        ALOGI("keyboard: switching to %s (try %d)", id.c_str(), attempt);
        // review50: on this thread, so the check below really runs after the switch (selectIme only starts
        // a thread): a restore that landed meanwhile is then given Nano's keyboard again, after this one.
        selectImeNow(id);
        if (!property_get_bool("sys.gammaos.nano.ime_away", false)) {
            ALOGI("keyboard: ended during the switch: Nano's keyboard again");
            selectDefaultIme();
        }
    }).detach();
}

// NanoImeService handed a field on the second screen to the system's other keyboard (Dual Screen,
// dualfocus48) and set sys.gammaos.nano.ime_away: switching keyboards is global, so Nano's own is
// selected again once that is over. Over means the second screen's app is gone or Dual Screen ended
// (checked twice a second at most, from panelAppTick). Until then a field in a game on the main screen
// gets the system keyboard on that screen instead of Nano's: a known limit, TODO.md device check.
// The raise of Nano's menus does not end it: it would pull the keyboard from under a field being typed.
void NanoMenu::imeAwayTick() {
    const int64_t t = uptimeMillis();
    if (t - mImeAwayCheckMs < 500) return;
    mImeAwayCheckMs = t;
    if (!property_get_bool("sys.gammaos.nano.ime_away", false)) { mImeFallbackTries = 0; return; }
    imeFallbackTick();
    // The second screen's app counts on either arrangement: the panel as the second screen (mDualPanel)
    // or the monitor as it (mMonitorSecond); else the keyboard would flip back while its field is typed in.
    if ((mDualPanel || mMonitorSecond) && !mPanelApp.empty()) return;
    property_set("sys.gammaos.nano.ime_away", "0");
    property_set("sys.gammaos.nano.ime_need_switch", "");
    property_set("sys.gammaos.nano.ime_other", "");
    mImeFallbackTries = 0;
    ALOGI("keyboard: the second screen's keyboard is over, Nano's again");
    selectDefaultIme();
}

void NanoMenu::overlayOskPoll() {
    if (mOskOverApp) {
        char abort[PROPERTY_VALUE_MAX] = {};
        if (mOskActive && !mOsk.closing && property_get("sys.gammaos.nano.osk_abort", abort, "") > 0 &&
            mOskAppReqId == abort) {
            property_set("sys.gammaos.nano.osk_abort", "");
            if (mOsk.miniOpen) oskClosePopup();
            closeOsk();   // answered as a cancel once it has faded out, below
        }
        // A commit clears mOskOverApp inside its callback below; reaching here with
        // it still set once the OSK has fully closed means the user backed out.
        if (!mOskActive && !mOsk.closing) {
            std::string id = mOskAppReqId;
            std::string dir = mOskAppDir;
            mOskOverApp = false;
            mOskAppReqId.clear();
            property_set("sys.gammaos.nano.osk_gen", "");
            nanoosk::removeText(dir, "nano_osk_live.txt");
            ALOGI("osk bridge: %s answered cancel", id.c_str());
            property_set("sys.gammaos.nano.osk_done", ("cancel:" + id).c_str());
            property_set("sys.gammaos.nano.show_overlay", "0");
            overlayHide();
        } else if (mOskQuery != mOskAppLastBuf) {
            mOskAppLastBuf = mOskQuery;   // stream each edit to the app for live typing
            oskPublishLive();
        }
        return;   // one OSK session at a time
    }
    char req[PROPERTY_VALUE_MAX] = {};
    if (property_get("sys.gammaos.nano.osk_req", req, "") <= 0 || !req[0]) return;
    // Never mid app-launch, nor over a menu the user opened (it holds the app's input, and may have
    // its own keyboard up): the request waits until the overlay is down.
    if (mOverlayLaunchPending || mOverlayShown) {
        static std::string sLoggedWait;
        if (sLoggedWait != req) {
            sLoggedWait = req;
            ALOGI("osk bridge: %s waits (%s)", req, mOverlayLaunchPending ? "app launching" : "overlay shown");
        }
        return;
    }
    property_set("sys.gammaos.nano.osk_req", "");   // consume the edge

    char dir[PROPERTY_VALUE_MAX] = {}, type[PROPERTY_VALUE_MAX] = {}, hint[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.osk_dir", dir, "");
    property_get("sys.gammaos.nano.osk_type", type, "text");
    property_get("sys.gammaos.nano.osk_hint", hint, "");
    property_set("sys.gammaos.nano.osk_hint", "");   // a client that sets none gets no stale label

    // A request its client already withdrew is not opened, nor one from Nano Keyboard ("ime-" and
    // its uptime in ms) older than 2.5 s, which it stops waiting for after 3 s. Both are answered.
    {
        char abort[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.nano.osk_abort", abort, "");
        bool drop = strcmp(abort, req) == 0;
        if (!drop && strncmp(req, "ime-", 4) == 0) {
            const long long at = strtoll(req + 4, nullptr, 10);
            const long long now = (long long)uptimeMillis();
            drop = at > 0 && now - at > 2500;
            if (drop) ALOGW("osk bridge: request %s is %lld ms old; not opened", req, now - at);
        }
        if (drop) {
            property_set("sys.gammaos.nano.osk_done", (std::string("cancel:") + req).c_str());
            return;
        }
    }
    if (!dir[0]) { ALOGW("osk bridge: %s has no osk_dir", req); return; }
    mOskAppDir = dir;
    mOskAppReqId = req;

    std::string pre;
    if (!nanoosk::takeText(mOskAppDir, "nano_osk_in.txt", &pre))
        ALOGW("osk bridge: can't read %s/nano_osk_in.txt: %s", mOskAppDir.c_str(), strerror(errno));
    bool masked = (strcmp(type, "password") == 0);
    ALOGI("osk bridge: opening %s (%s, %zu bytes)", req, type, pre.size());

    mOskOverApp = true;
    if (!mOverlayShown) {
        property_set("sys.gammaos.nano.show_overlay", "1");
        overlayShow();
    }
    std::string id = mOskAppReqId;
    std::string outDir = mOskAppDir;
    openOskForPassword(hint, [this, id, outDir](const std::string& val) {
        // Without the file the app would read an older text, or none, as the answer.
        const bool saved = nanoosk::writeText(outDir, "nano_osk_out.txt", val);
        if (!saved) ALOGW("osk bridge: can't write %s/nano_osk_out.txt: %s", outDir.c_str(), strerror(errno));
        ALOGI("osk bridge: %s answered %s", id.c_str(), saved ? "ok" : "cancel");
        mOskOverApp = false;
        mOskAppReqId.clear();
        property_set("sys.gammaos.nano.osk_gen", "");
        nanoosk::removeText(outDir, "nano_osk_live.txt");
        property_set("sys.gammaos.nano.osk_done", ((saved ? "ok:" : "cancel:") + id).c_str());
        property_set("sys.gammaos.nano.show_overlay", "0");
        overlayHide();
    });
    mOskPlaintext = !masked;            // show typed text for normal fields, mask passwords
    mOskQuery = pre;                    // prefill AFTER openOskForPassword (it clears the query)
    mOsk.caret = (int)mOskQuery.size();
    // Live-typing baseline: the prefill equals the field's current value, so seed the
    // change-gate with it (first publish fires on the first real edit) and reset the gen.
    mOskAppGen = 0;
    mOskAppLastBuf = mOskQuery;
    property_set("sys.gammaos.nano.osk_gen", "");
}

void NanoMenu::overlayPoll() {
    promptPoll();   // Nano mode's pop-ups, parked or not (NanoMenuPrompt.cpp)
    // Parity item 5, before the launch/killing early returns below: a shutdown releases a held
    // game even mid-launch. Read once per poll (Linux reads the key only when its serial moves);
    // a power hold taken during a shutdown, a launch or a kill is dropped, not saved to toggle
    // later (overlayAction below, and the early-return branches take and drop it).
    nanoplat::Power& power = *nanoplat::get().power;
    const bool shuttingDown = power.shutdownStarted();
    if (shuttingDown) sayPowerGoes(power.shutdownRestarts());
    if (shuttingDown && mOverlayShown && !mOverlayWallpaper) {
        ALOGI("overlay: shutdown started, letting the game go so it can save");
        overlayPauseRelease(overlaypause::releaseCall(overlayGameRelease(), false, true, false));
        property_set("sys.gammaos.nano.show_overlay", "0");
        overlayHide();
    }
    overlayOskPoll();
    overlayTouchOnlyReconcile();
    if (mGoHomeAckDue) {
        mGoHomeAckDue = false;
        property_set("sys.gammaos.nano.home_ack", mGoHomeSeq.c_str());
    }
    overlayReadGoHome();
    if (mGoHomePending) overlayGoHomeStep();
    if (mSwitchRefused.exchange(false)) {
        mOverlayLaunchPending = false;
        mOverlayLaunchWatch = false;
        mOverlayLaunchTarget.clear();
        // The game is still under the menu, as it was: the app under the overlay again, unless another
        // launch has named one since, and the menu's hold again (the platform is still paused, so
        // nothing is sent; Linux's pause returns early), so the menu's close resumes it.
        if (mOverlayPausedPkg.empty()) mOverlayPausedPkg = mSwitchRefusedOld;
        if (mSwitchRefusedHeld.exchange(false)) overlayGameHold(overlaypause::kReasonMenu, true);
        // "It" is the game still under the menu: not said after a sentence about another program.
        showXmbMessage(trDyn(mSwitchRefusedGame.load() ? "The game did not start" : "The app did not start"),
                       mSwitchRefusedWhy.empty() ? std::string(trDyn("It is still running.")) : mSwitchRefusedWhy, 300);
        mDisplayDirty = true;
    }
    // Deferred dismiss after launching another app from the overlay: hold the
    // overlay layer up (it occludes the dying old app / black) until the new app
    // is the resumed activity, or a safety timeout. Throttle the ActivityManager
    // query so it does not run every frame.
    if (mOverlayLaunchPending) {
        int64_t now = uptimeMillis();
        int64_t el = now - mOverlayLaunchStartMs;
        // The launch worker holds sys.gammaos.nano.killing=1 for the WHOLE
        // exit+launch transition and clears it ONLY after the new app is the resumed
        // activity. Do NOT test foreground while killing=1: when switching to a
        // different ROM of the SAME emulator package (RetroArch A -> RetroArch B),
        // the OLD game is still that package and foreground, so foreground==target
        // would fire instantly and dismiss onto the dying old game before the new
        // one loads (the "switching games does nothing" bug). Wait for killing=0.
        bool switchInProgress = property_get_bool("sys.gammaos.nano.killing", false);
        // Launch abandoned backstop: the worker has finished (killing cleared)
        // but the launched app is not running (app_launched=0). The worker sets
        // app_launched=1 unconditionally before the am-start and only the AMS
        // death hook clears it, so app_launched=0 here means the app crashed/
        // exited during or right after the handoff and the foreground will never
        // become the target. Without this, mOverlayLaunchPending - and the
        // input-drain it triggers in pollInput() - would ride all the way to the
        // 12s ceiling, freezing the overlay home. Release the hold and fall
        // through to normal show/hide reconciliation (show_overlay is still 1, so
        // the overlay stays up as the home). A running app keeps app_launched=1,
        // so this can never dismiss a slow-but-valid launch; the el>1500 guard
        // skips the brief startup window before the worker sets killing/app_launched.
        if (!switchInProgress && el > 1500 &&
            !property_get_bool("sys.gammaos.nano.app_launched", false)) {
            mOverlayLaunchPending = false;
            mOverlayLaunchTarget.clear();
            ALOGI("overlay: launch abandoned (app not running, %lldms) - "
                  "releasing input hold", (long long)el);
            // fall through to show/hide reconciliation below (do NOT return)
        } else {
            bool ready = false;
            // launchhang: a cold start is watched (mOverlayLaunchWatch). The app's activity record is the
            // resumed one from the moment it is created, drawn or not (a hung start sits there for good),
            // so the foreground package alone does not say it is up: it must have drawn its first window
            // (win_drawn_pkg, written by system_server; LaunchWatch.h's drawn). One property read, while watched.
            // The two facts are the platform's (OverlayLaunch.h: Android's keys as before; Linux's stage
            // and session keys, as no package is ever drawn or in front there); the rule stays shared.
            const bool watching = mOverlayLaunchWatch.load();
            bool drawn = !watching;
            if (watching) drawn = nanoseam::overlaylaunch::startedDrawn(mOverlayLaunchTarget);
            if (!switchInProgress && el > 250 && (now - mOverlayLaunchLastCheckMs) > 300) {
                mOverlayLaunchLastCheckMs = now;
                ready = nanolaunchguard::launchReady(
                        watching, drawn,
                        nanoseam::overlaylaunch::startedInFront(mOverlayLaunchTarget, overlayResolveForegroundPkg()));
            }
            // No window 30 s (kStartWatchMs; Linux: at least that, by the program's definition) after the start
            // command: the start hung (bad content or core, a broken state). The app is stopped, the menu says so
            // and works again; nothing waits on it. A Linux port is left running instead: the ceiling below.
            // The times count from the start command (0 until the worker has closed the old app and given it:
            // that can take 10+ s with an ESC wait, and is not the new app's time).
            const int64_t startedAt = mOverlayLaunchStartedMs.load();
            const int64_t sinceStart = startedAt > 0 ? now - startedAt : 0;
            (void)power.takePowerHold();   // parity item 5: a hold during a launch is dropped
            const nanolaunchguard::StartLimit limit = nanoseam::overlaylaunch::startLimit();
            if (startedAt > 0 && nanolaunchguard::startFailed(watching, drawn, switchInProgress, sinceStart, limit)) {
                overlayLaunchFailed(mOverlayLaunchTarget);
                return;
            }
            // Ceiling is generous (12s): a RetroArch clean-exit can take ~3s to
            // save state and die, plus a settle, plus the new app's own resume, plus the
            // worker's post-launch confirm poll. The `ready` check (after killing clears)
            // dismisses the instant the new app is up; the ceiling is only a backstop. A watched start
            // that has not drawn is not dismissed onto nothing by it: startFailed ends it (and the
            // ceiling stays as the backstop at 90 s, should that ever not run). Only one that is left
            // running (undrawnCeilingMs) is dismissed at its limit.
            // Before the start command (startedAt 0) only a long backstop applies: the worker is bounded
            // (the ESC wait 10 s + the stop + the waits), so 45 s ends it if it never gets there.
            const int64_t ceiling = (watching && !drawn) ? nanolaunchguard::undrawnCeilingMs(limit) : 12000;
            if (ready || (startedAt > 0 ? sinceStart > ceiling : el > 45000)) {
                mOverlayLaunchPending = false;
                mOverlayLaunchWatch = false;
                mOverlayLaunchTarget.clear();
                property_set("sys.gammaos.nano.show_overlay", "0");
                overlayHide();
                // sinceStart = start command to this dismiss, the time to measure a heavy core with.
                ALOGI("overlay: launch dismiss (resumed=%d, drawn=%d, %lldms, %lldms after the start command)",
                      ready ? 1 : 0, drawn ? 1 : 0, (long long)el, (long long)sinceStart);
            }
            return;   // keep the overlay shown during the launch transition
        }
    }

    // Relaunch guard: while a launch or close transition holds
    // sys.gammaos.nano.killing=1, a freshly (re)started home or a framework/AMS
    // path can briefly set show_overlay=1; raising the XMB then just flashes it
    // over the transition. Since this is the SOLE consumer that actually shows
    // the overlay, gate it here so NO setter can flash the overlay
    // mid-transition, whoever sets the prop. Not applied to a normal exit
    // (killing is only set on a transition), so the overlay still returns
    // after a real quit.
    {
        char kb[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.nano.killing", kb, "0");
        if (kb[0] == '1' && kb[1] == '\0') {
            // Thimsy: not while the overlay's own Close is killing the app: it stays up as the
            // launcher, as for a launch (the dying, frozen app would show for up to 1.5 s).
            if (mOverlayShown && !mOverlayCloseKilling) overlayHide();
            (void)power.takePowerHold();   // parity item 5: a hold during a kill is dropped
            return;
        }
        mOverlayCloseKilling = false;
    }

    // The power hold and the platform's shutdown (parity plan item 5; Linux only, through
    // nanoplat::Power: the firmware answers false to both, PhoneWindowManager toggles the
    // overlay itself there and prepareShutdown releases the game).
    // Android's toggle (NanoPowerHold.h): not shown, raise as a power hold (show_overlay with no
    // summon code, so overlayShow below lands on the Quick Menu's landing row and holds the game);
    // shown over a game, hide whatever overlay is up and resume it; shown as the home, Quick
    // Menu > Power, as at the home.
    switch (powerhold::overlayAction(power.takePowerHold(), shuttingDown, mOverlayShown, mOverlayWallpaper,
                                     mPromptUp, mPs3Xmb)) {
        case powerhold::OverlayAct::Raise:
            property_set("sys.gammaos.nano.qs_summon", "0");
            property_set("sys.gammaos.nano.show_overlay", "1");
            break;
        case powerhold::OverlayAct::Hide:
            property_set("sys.gammaos.nano.show_overlay", "0");
            break;
        case powerhold::OverlayAct::PowerMenu:
            openQuickPowerMenu();
            break;
        case powerhold::OverlayAct::None:
            break;
    }

    char v[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.show_overlay", v, "0");
    bool want = (v[0] == '1' && v[1] == '\0');
    // Read once: a chord written between two reads would be taken by a later branch than its own, which
    // drops the press that should close a touch-only menu.
    const int summon = want && mOverlayShown ? property_get_int32("sys.gammaos.nano.qs_summon", 0) : 0;
    if (want && !mOverlayShown) {
        overlayShow();   // snaps to the Quick Menu by default in scrim-over-app mode
        // Raised to go home: everything is closed before the first frame, which showed the Quick Menu for a
        // moment. Read again: the request can have come while the menu was prepared.
        overlayReadGoHome();
        if (mOverlayShown && mGoHomePending) overlayGoHomeStep();
    } else if (summon != 0 && mDualTouchOnly && nanoseam::menuFeedPresent()) {
        // Touch-only over a game in Dual Screen, where the platform keeps the function button from Nano (Linux:
        // thimsy-padd): the game has the pad, so the feed is closed and drops the summon's record, and this
        // key is the only word of the chord. Read as the feed's record is (menuSummon): the overlay's own chord
        // closes it, another's opens nothing, a pop-up yields. Android has no feed: Nano reads the button itself.
        property_set("sys.gammaos.nano.qs_summon", "0");
        menuSummon(summon, 0);   // no record, so never the raise's own
    } else if (summon != 0 && mMenuFeedFd >= 0) {
        // Shown with the game's pad silenced: the summon came on the menu feed too, where pollInput
        // reads it as the function button's chord (menuSummon, CU-W40-D3-2). Only the request is dropped.
        property_set("sys.gammaos.nano.qs_summon", "0");
    } else if (summon != 0) {
        // The Anbernic button pressed while the layer was still up (a retract holding it): open
        // the Quick Menu (or, for Anbernic + Start, the Applications view) on it rather than leave
        // the request for the next raise.
        property_set("sys.gammaos.nano.qs_summon", "0");
        // Drop the press itself, still queued on the input fds, so pollInput does not toggle
        // the Quick Menu shut again (overlayShow drains the same way).
        struct input_event ev;
        for (int fd : mInputFds) {
            if (fd < 0) continue;
            while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                ssReleaseTaken(ev);
                nanotrig::observe(fd, ev);
                nanoabxy::observeTag(fd, ev);   // as in overlayShow
            }
            nanoabxy::forget(fd);
        }
        touchResync(-1, true);
        // One overlay at a time over a game (single53): a summon for another overlay while a menu, the map,
        // the keyboard or a pop-up is up opens nothing (a pop-up still yields to the Quick Menu). The summon
        // of the overlay already up goes on as before (its guards open nothing twice).
        if (overlayGate(nanogate::chordForSummon(summon)) == nanogate::Verdict::Swallow) {
            ALOGI("overlay: summon %d on the raised layer: nothing opened (one overlay at a time)", summon);
            // A pop-up's standalone flag stays: answering it still lowers its layer and resumes.
        } else {
            mPromptStandalone = false;   // the menu opens on the layer: it stays up after a pop-up
            // The layer was only up for a standalone PSP clock retract: keep it up for the Quick Menu
            // instead of letting the retract's teardown lower it. A button map with nothing to map
            // leaves the retract to lower it.
            if (summon != 3 && mOverlayXmbDeferred) overlayPrepareXmb(0);
            if (summon == 3) {
                if (!mOverlayWallpaper && !bmapActive()) bmapOpenOverApp();
                if (bmapActive()) mPspClockRaisedOverlay = false;
            } else if (summon == 2) {
                mPspClockRaisedOverlay = false;
                if (!mOverlayWallpaper && !applicationsViewOpen()) {
                    openApplicationsView();
                    mAppsSummoned = applicationsViewOpen();
                }
            } else {
                mPspClockRaisedOverlay = false;
                if (!mOverlayWallpaper && !quickMenuOpen()) toggleQuickMenu();
            }
            // Thimsy: a menu the user summoned on a layer already up for a pop-up, the keyboard or the
            // PSP clock's retract holds the game as a raise for it does (nano-144, PLAN.md section 1.4;
            // OA-69 Q4, OA-71); the hide lets it go. The clock's raise is over here, so it is asked as an
            // ordinary raise. With Freeze App Under Clock the clock's own reason holds already: on
            // Android the menu freezes the app on top of the clock's pause activity, and the clock's
            // close then finishes the activity while the menu keeps the game frozen. In Dual Screen over
            // a game the Quick Menu and Applications are touch-only instead (overlayMenuRaised): the game
            // keeps running and the controller. A swallowed summon (above) opened nothing: no hold.
            const bool menuOpen = summon == 3 ? bmapActive() : summon == 2 ? applicationsViewOpen() : quickMenuOpen();
            if (!mOverlayWallpaper && menuOpen) overlayMenuRaised(overlaypause::raiseKindForSummon(summon));
        }
    } else if (!want && mOverlayShown && !mOverlayLaunchPending &&
               property_get_bool("persist.gammaos.nano.overlay_home", false) && !overlayAppToReturnTo()) {
        // Thimsy: show_overlay cleared (the CPU Quick Menu's Resume, a power hold) while the overlay is
        // Nano's home, or over an app that has gone: lowering it would leave a black screen and the
        // pads with nothing in front (test 47). It stays up as the home.
        overlayStayAsLauncher("hide asked");
    } else if (!want && mOverlayShown) {
        // Do NOT lower the overlay while a standalone clock summon is still retracting:
        // let drawPspClock's teardown clear show_overlay once the clock reaches reveal 0,
        // so the retract (glyphs implode + disc rise) plays fully instead of the layer
        // snapping away mid-animation. (Belt-and-braces: on the normal path the framework
        // leaves show_overlay=1 through the retract, so want stays true and we never reach here.)
        if (!(mPspClockStandalone && mPspClockReveal > 0.0f)) {
            overlayHide();
        }
    }
    // No grab to reconcile: input isolation is the framework drop_input prop,
    // which overlayShow/overlayHide set/clear, and InputDispatcher self-clears a
    // stuck drop_input (plus the 10s BACK emergency) if this process ever dies
    // mid-show. The overlay never owns an evdev grab now.
}

void NanoMenu::overlayLaunchGame() {
    // A BIOS install runs, or a card is adopted or emulator files move: emulators are being written.
    // The look after a game's move is the exception: the game waits for it, queued, with the move's
    // progress on screen (overlayLaunchCommand).
    if (biosWorkerBusy() || ((emuSdAdopting() || emuMoveRunning()) && !emuQuietMoveRunning())) {
        showLaunchBusyToast();
        return;
    }
    // Launch the currently selected XMB game/ROM from the overlay by building the
    // SAME activity intent the home-mode launchXmbGame() hands the framework, but
    // starting it directly with `am start` (no DRM-exit handshake, which must never
    // run in the resident overlay). Standalone emulators get the SAF content:// URI;
    // RetroArch gets the libretro extras (direct FUSE ROM path, no DE-cache shuffle
    // since the system is fully up). overlayLaunchCommand() handles the clean exit
    // of any running game first.
    std::string romPath, romDir, coreSo, launchPkg, launchIntent, launchArgs, romName;
    bool standalone;
    bool fromRecent = false;
    std::string dpadShortname;
    if (mXmbSystemIndex == -1) {                  // Recently Played
        if (mXmbGameIndex < 0 || mXmbGameIndex >= (int)mXmbRecent.size()) return;
        XmbRecentEntry re = mXmbRecent[mXmbGameIndex];
        recentTakeEmulator(re);   // its system's may have changed since it was played
        romPath = re.romPath; romDir = re.romDir; coreSo = re.coreSo;
        launchPkg = re.launchPkg; launchIntent = re.launchIntent; standalone = re.standalone;
        romName = re.displayName; fromRecent = true;
        dpadShortname = re.systemName;
        // The system's extra launch args, while the entry still uses that system's emulator.
        const int si = recentSystemIndex(re);
        if (si >= 0 && mXmbSystems[si].launchIntent == re.launchIntent)
            launchArgs = mXmbSystems[si].launchArgs;
    } else {                                      // per-system ROM list
        if (mXmbSystemIndex < 0 || mXmbSystemIndex >= (int)mXmbSystems.size()) return;
        const XmbSystem& sys = mXmbSystems[mXmbSystemIndex];
        if (mXmbGameIndex < 0 || mXmbGameIndex >= (int)sys.roms.size()) return;
        romPath = sys.roms[mXmbGameIndex]; romDir = sys.romDir; coreSo = sys.coreSo;
        launchPkg = sys.launchPkg; launchIntent = sys.launchIntent; launchArgs = sys.launchArgs;
        standalone = sys.isStandalone();
        dpadShortname = sys.shortname;
        if (mXmbGameIndex < (int)sys.displayNames.size())
            romName = sys.displayNames[mXmbGameIndex];
    }
    if (romPath.empty()) return;
    if (launchSelectedAppShortcut()) return;
    // The game's own emulator (Game Options > Emulator), over its system's or the recorded one.
    bool gameEmu = false;
    { XmbSystem g;
      if (applyGameEmulator(romPath, g)) {
          coreSo = g.coreSo; launchPkg = g.launchPkg; launchIntent = g.launchIntent;
          launchArgs = g.launchArgs;
          standalone = g.isStandalone();
          gameEmu = true;
      } }
    // Same check as the home launcher: a game whose file is gone (deleted, or its card is not
    // mounted) must say so instead of replacing the running app with an emulator that then dies.
    if (!romLaunchExists(romPath)) {
        showRomMissingMsg(romName);
        // Prune the row only when its folder is reachable (genuinely deleted); an offline share/card
        // keeps the row so a briefly-down NAS never wipes valid Recently Played history.
        if (fromRecent && romParentDirReachable(romPath)) recentRemoveAt(mXmbGameIndex);
        return;
    }

    // OA-38: an emulator this platform cannot run starts with its default for this launch only.
    { XmbSystem g;
      const int si = fromRecent ? recentSystemIndex(mXmbRecent[mXmbGameIndex]) : mXmbSystemIndex;
      const bool haveSys = si >= 0 && si < (int)mXmbSystems.size();
      g.id = haveSys ? mXmbSystems[si].id : romDir;
      g.romDir = romDir;
      g.coreSo = coreSo; g.launchIntent = launchIntent;
      if (standalone) g.launchPkg = launchPkg;
      if (!emuCanRun(g) && emuLaunchFallback(g, haveSys ? &mXmbSystems[si] : nullptr, gameEmu) != EmuFallback::None) {
          coreSo = g.coreSo; launchPkg = g.launchPkg; launchIntent = g.launchIntent;
          launchArgs = g.launchArgs;
          standalone = g.isStandalone();
      } }

    // Same emulator guard as the home launcher: if the core .so or standalone app is not on the
    // device, warn instead of replacing the running app with an emulator that immediately dies.
    if (programRefused(standalone ? std::string() : coreSo, standalone ? launchPkg : std::string(), true)) return;
    if (standalone) {
        if (!packageInstalled(launchPkg)) { showEmuMissingMsg(romName, true); return; }
    } else if (coreSo.empty() || !coreSoExists(coreSo)) {   // "" counts as there: no core to check
        showEmuMissingMsg(romName, false); return;
    }

    // A multi-disc game: which disc (NanoDiscs.h), as the home asks. gameFile is what the emulator is
    // handed: the playlist, or the chosen disc's own file.
    int disc = -1;
    const bool raM3u = !standalone && raCoreTakesM3u(coreSo, fromRecent ? recentSystemIndex(mXmbRecent[mXmbGameIndex])
                                                                        : mXmbSystemIndex, gameEmu, romPath);
    if (discGate(romPath, romName, coreSo, raM3u, &disc)) return;
    std::string discFile;
    DiscIndexWrite discIndex;   // written again once the app under the overlay is closed
    if (disc >= 0 && !discLaunchFile(romPath, disc, raM3u, coreSo, &discFile, &discIndex)) return;
    const std::string gameFile = discFile.empty() ? romPath : discFile;
    noteLaunchPlace(fromRecent ? -1 : mXmbSystemIndex, romPath);   // a search hit: the menu returns to its game (item searchret)

    std::string pkg, cmd;
    if (standalone) {
        pkg = launchPkg;
        nanolaunch::LaunchVars lv;
        lv.fileUri = nanolaunch::safContentUri(nanolaunch::diskSpelling(gameFile));
        lv.filePath = nanolaunch::appVisiblePath(gameFile);
        if (!launchFileIdFor(launchIntent, launchArgs, gameFile, romName, lv.fileContent)) { mReturnPlaceRom.clear(); mReturnPlaceSys.clear(); return; }   // refused (item searchret)
        std::string direct;
        std::vector<std::string> toks;
        nanolaunch::LaunchRefusal why = nanolaunch::LaunchRefusal::None;
        if (mupenDirectIntent(pkg, gameFile, lv.fileUri, false, direct)) {
            cmd = "am start " + direct + " 2>/dev/null";
        } else if (nanolaunch::buildLaunchIntent(launchIntent, launchArgs, lv, toks, &why)) {
            // Neither a template nor launch args: the app's own screen, as from the home (plainAppStartCommand).
            // am start without a target starts nothing, after the running game was closed for it.
            cmd = toks.empty() ? nanolaunch::plainAppStartCommand(pkg)
                               : "am start " + nanolaunch::joinShell(toks) + " --grant-read-uri-permission 2>/dev/null";
        } else {
            showUnlaunchableMsg(romName, why);
            mReturnPlaceRom.clear(); mReturnPlaceSys.clear();   // refused: no pending place (item searchret)
            return;
        }
    } else {
        pkg = "com.retroarch.aarch64";
        const std::string rom = nanolaunch::appVisiblePath(gameFile);   // direct FUSE path for RetroArch
        std::string apk = overlayShellCapture("pm path com.retroarch.aarch64 2>/dev/null");
        {   size_t pp = apk.find("package:");
            if (pp != std::string::npos) {
                apk = apk.substr(pp + 8);
                size_t nl = apk.find_first_of("\r\n");
                if (nl != std::string::npos) apk = apk.substr(0, nl);
            } else {
                apk.clear();
            }
        }
        const std::string ime = nanoseam::keyboards::defaultId();   // "" when none (Keyboards.h)
        const std::string dataDir = "/data/user/0/com.retroarch.aarch64";
        const std::string ext = "/storage/emulated/0/Android/data/com.retroarch.aarch64/files";
        cmd = "am start -n com.retroarch.aarch64/com.retroarch.browser.retroactivity.RetroActivityFuture"
              " -a android.intent.action.MAIN -c android.intent.category.LAUNCHER"
              " --activity-clear-task --activity-clear-top"
              " --es ROM " + overlayShq(rom) +
              " --es CONFIGFILE " + overlayShq(retroarchConfigFile()) +
              " --es DATADIR " + overlayShq(dataDir) +
              " --es SDCARD " + overlayShq(std::string("/storage/emulated/0")) +
              " --es EXTERNAL " + overlayShq(ext);
        if (!coreSo.empty())
            cmd += " --es LIBRETRO " + overlayShq("/data/data/com.retroarch.aarch64/cores/" + coreSo);
        if (!apk.empty()) cmd += " --es APK " + overlayShq(apk);
        if (!ime.empty()) cmd += " --es IME " + overlayShq(ime);
        cmd += " 2>/dev/null";
    }
    // Record the launch in Recently Played (mirror the home-mode launchXmbGame),
    // so games launched from the overlay show up in the overlay's Recently Played
    // list the next time it is opened. mXmbSystemIndex/mXmbGameIndex still hold the
    // selected entry. For a re-launch from Recently Played itself, move it to front.
    if (mXmbSystemIndex == -1) {
        if (mXmbGameIndex >= 0 && mXmbGameIndex < (int)mXmbRecent.size()) esdeGamelistPlayed(mXmbRecent[mXmbGameIndex].romPath);
        if (mXmbGameIndex > 0 && mXmbGameIndex < (int)mXmbRecent.size()) {
            XmbRecentEntry moved = mXmbRecent[mXmbGameIndex];
            recentTakeEmulator(moved);   // as the home records it
            mXmbRecent.erase(mXmbRecent.begin() + mXmbGameIndex);
            mXmbRecent.insert(mXmbRecent.begin(), moved);
            saveXmbRecent();
        }
    } else {
        addXmbRecent(mXmbSystemIndex, mXmbGameIndex);
    }
    // A search hit: this process stays, so the menu moves onto the game now (not persisted).
    returnPlaceApply(false);
    // This game's record, and its Quick Resume prime: written as the launch goes ahead (LaunchKeys).
    LaunchKeys keys;
    keys.record = LaunchKeys::Record::Game;
    keys.system = romDir;
    keys.rom = gameFile;
    keys.dpadKey = dpadKeyOf(romDir, dpadShortname, romPath);   // the library entry (the playlist), not the disc
    if (!standalone && !coreSo.empty()) keys.core = "/data/data/com.retroarch.aarch64/cores/" + coreSo;
    // Thimsy's arcade remap (NanoArcadeRemap.h) runs in overlayLaunchCommand's worker, once the app
    // under the overlay is closed and before RetroArch starts.
    const bool arcade = !standalone && !coreSo.empty();
    // Quick Resume here is RetroArch's cores; the standalone apps (PPSSPP, etc.) have none.
    if (!standalone && mQuickResumeEnabled) {
        keys.prime = LaunchKeys::Prime::Set;
        keys.qrName = gameFile;
        size_t ls = keys.qrName.rfind('/');
        if (ls != std::string::npos) keys.qrName = keys.qrName.substr(ls + 1);
        size_t dot = keys.qrName.rfind('.');
        if (dot != std::string::npos) keys.qrName.erase(dot);
    } else {
        keys.prime = LaunchKeys::Prime::Clear;
    }

    ALOGI("overlay: launch game pkg=%s standalone=%d rom=%s",
          pkg.c_str(), standalone ? 1 : 0, romPath.c_str());
    overlayLaunchCommand(pkg, cmd, true, arcade ? coreSo : std::string(), arcade ? romPath : std::string(),
                         discIndex, keys);
}

// ===================== Orientation control =====================
//
// Nano publishes a single foreground-aware orientation token to
// sys.gammaos.nano.force_orientation, which WindowManagerService reads in
// mapOrientationRequest (only while auto-rotation is off, which is nano's
// default). The token is: nano's own Screen Orientation setting when the nano
// menu or its overlay is foreground (default "landscape", so an app like
// Firefox cannot rotate the XMB to portrait), a per-app override when a normal
// app with one is foreground, or "none" (honor the app's own request) otherwise.

static int64_t nanoAppOrientMtime() {
    struct stat st;
    if (stat(orienttoken::kAppOrientFile, &st) != 0) return -1;
    return (int64_t)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}

void NanoMenu::appOrientLoad() {
    mAppOrientLoaded = true;
    mAppOrient.clear();
    mAppOrientStamp = nanoAppOrientMtime();
    int fd = open(orienttoken::kAppOrientFile, O_RDONLY);
    if (fd < 0) return;
    std::string content;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > 0 && st.st_size < 64 * 1024 * 1024) {
        char buf[4096];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0) content.append(buf, (size_t)n);
    }
    close(fd);
    mAppOrient = orienttoken::parseApps(content);
}

void NanoMenu::appOrientSave() {
    njson::Value root = njson::Value::makeObject();
    root.set("version") = njson::Value::makeNumber(1);
    njson::Value apps = njson::Value::makeObject();
    for (const auto& kv : mAppOrient) apps.set(kv.first) = njson::Value::makeString(kv.second);
    root.set("apps") = std::move(apps);
    std::string text = njson::serialize(root, true);

    const char* path = orienttoken::kAppOrientFile;
    const std::string tmpPath = std::string(path) + ".tmp";
    const char* tmp = tmpPath.c_str();
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { ALOGW("nano: cannot write %s (errno %d)", tmp, errno); return; }
    size_t off = 0; bool ok = true;
    while (off < text.size()) {
        ssize_t w = write(fd, text.c_str() + off, text.size() - off);
        if (w <= 0) { ok = false; break; }
        off += (size_t)w;
    }
    fsync(fd); close(fd);
    if (!ok) { unlink(tmp); return; }
    if (rename(tmp, path) != 0) { unlink(tmp); return; }
    (void)chown(path, 0, 0);
    (void)chmod(path, 0644);
    mAppOrientStamp = nanoAppOrientMtime();
}

std::string NanoMenu::appOrientGet(const std::string& pkg) {
    if (pkg.empty()) return std::string();
    // Reload if another nano process (the home menu sets the override, the
    // overlay enforces it) rewrote the file since we last read it.
    if (!mAppOrientLoaded || nanoAppOrientMtime() != mAppOrientStamp) appOrientLoad();
    auto it = mAppOrient.find(pkg);
    return it == mAppOrient.end() ? std::string() : it->second;
}

void NanoMenu::appOrientSet(const std::string& pkg, const std::string& value) {
    if (pkg.empty()) return;
    // As appOrientGet: the other Nano may have saved since, and its choices are kept.
    if (!mAppOrientLoaded || nanoAppOrientMtime() != mAppOrientStamp) appOrientLoad();
    if (value.empty() || value == "default") mAppOrient.erase(pkg);
    else                                     mAppOrient[pkg] = value;
    appOrientSave();
    mLastOrientToken.clear();   // re-publish on the next orientationTick
}

void NanoMenu::overlayUpdateSurfaceSize() {
    if (!mOverlayMode || mDisplayToken == nullptr || mFlingerSurface == nullptr) return;
    ui::DisplayState state;
    if (SurfaceComposerClient::getDisplayState(mDisplayToken, &state) != NO_ERROR) return;
    // Cache the rotation BEFORE the size-unchanged early-return below: touchMapRaw
    // reads mOverlayRotation to follow a forced-portrait rotation over a landscape
    // panel. (A 90<->270 flip keeps the logical size but still rotates the axes.)
    mOverlayRotation = (int)state.orientation;
    // GammaOS hardware rotation key: on a swivel device the physical panel rotation is authoritative.
    // SurfaceFlinger's reported display orientation is NOT reliable here: on a square panel it reads
    // 0 on a clean boot, but after an app has driven the WMS logical rotation to 90 and exited it can
    // report 1 - and composing the rotate prop ON TOP of that double-rotated the overlay (the "works
    // on clean boot, breaks after app launch/exit" bug). So when the rotate feature is enabled we set
    // the overlay rotation SOLELY from sys.gammaos.rotate.state (the same signal
    // PhoneWindowManager/DisplayRotation use), ignoring state.orientation entirely. Both the render
    // matrix and touchMapRaw key off mOverlayRotation, so render and touch stay consistent.
    int renderSelfRot = mOverlayRotation;   // default: match SF orientation (non-rotate devices)
    if (property_get_bool("persist.gammaos.rotate.enabled", false)) {
        // Physical panel rotation from the authoritative rotate state prop.
        int physical = 0;
        if (property_get_int32("sys.gammaos.rotate.state", 0) == 1) {
            const int deg = property_get_int32("persist.gammaos.rotate.degrees", 90);
            physical = (deg == 270) ? 3 : (deg == 180) ? 2 : 1;
        }
        // Touch un-rotation follows the FULL physical rotation: nano reads raw evdev touch in panel
        // coordinates and its content appears at the physical rotation on screen.
        mOverlayRotation = physical;
        // Render self-rotation must COMPENSATE for what SurfaceFlinger already applies. On the nano
        // home (no app) SF keeps the display at orientation 0, so nano self-rotates the full amount.
        // Over a rotated app SF applies its own display transform (state.orientation != 0) to every
        // layer including nano's, so nano must self-rotate only the DIFFERENCE, or it double-rotates
        // and the overlay goes blank/upside-down (the "overlay over the app is blank at 90" bug).
        renderSelfRot = (physical - (int)state.orientation) & 3;
    }
    // Dual screen: the UI on the panel beside the game is upright, whatever the monitor does.
    if (mUiOnPanel) {
        mOverlayRotation = 0;
        renderSelfRot = 0;
    }
    // Turn nano's own rendering to match, compensating for any SurfaceFlinger display transform.
    nanoSetOverlayRenderRotation(renderSelfRot);
    // Instrumentation for the seamless-rotation work: log only on a change so the sequence during a
    // rotate is readable (physical from the rotate prop, SF orientation from getDisplayState, and the
    // resulting self-rotation nano applies). With SF pinned at 0 while the overlay is up this should
    // read sf=0 and renderSelfRot==physical, matching the seamless cold-boot path.
    {
        static int sLastLoggedRot = -100;
        const int packed = (mOverlayRotation << 8) | ((int)state.orientation << 4) | (renderSelfRot & 0xf);
        if (packed != sLastLoggedRot) {
            sLastLoggedRot = packed;
            ALOGI("nano rotate: physical=%d sf_orient=%d renderSelfRot=%d (lw=%d lh=%d)",
                  mOverlayRotation, (int)state.orientation, renderSelfRot,
                  (int)state.layerStackSpaceRect.getWidth(),
                  (int)state.layerStackSpaceRect.getHeight());
        }
    }
    const int lw = (int)state.layerStackSpaceRect.getWidth();
    const int lh = (int)state.layerStackSpaceRect.getHeight();
    if (lw <= 0 || lh <= 0) return;
    resizeMainSurface(lw, lh);
}

// Nano's surface at a new size: on a rotation (overlayUpdateSurfaceSize), or on another display
// (followDisplay0).
bool NanoMenu::resizeFlingerSurface(int lw, int lh) {
    if (mFlingerSurface == nullptr || lw <= 0 || lh <= 0) return false;
    displayMoved();   // the first frame on the new surface may wait on the display: not a stall
    // The display's logical size changed (a rotation, e.g. nano forced portrait, or another display).
    // We must land a producer buffer of the NEW size so SurfaceFlinger composites
    // us over the whole rotated display. setBuffersDimensions alone is not enough:
    // the GLES driver caches the window geometry at eglCreateWindowSurface time and
    // re-asserts it on every dequeue, so it clobbers a bare setBuffersDimensions and
    // keeps handing out landscape (1920x1080) buffers. SF then crops that square and
    // parks it in a corner of the portrait panel (observed on RK3576: source_crop
    // 840,0,1920,1080 -> display_frame 0,840,1080,1920). Recreate the EGL window
    // surface after resizing the ANativeWindow so the driver re-reads the new
    // dimensions and allocates portrait (1080x1920) buffers that fill the display.
    // A native window can host only ONE EGLSurface at a time, so the old surface
    // must be torn down before the new one is created: creating first fails with
    // EGL_BAD_ALLOC (the window is still connected to the old producer). Unbind the
    // context, destroy the old surface, resize the ANativeWindow, then recreate.
    const int prevW = mWidth, prevH = mHeight;
    EGLConfig config = getEglConfig(mDisplay, mOverlayMode);
    eglMakeCurrent(mDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (mSurface != EGL_NO_SURFACE) {
        eglDestroySurface(mDisplay, mSurface);
        mSurface = EGL_NO_SURFACE;
    }
    // Resize the SurfaceControl's BLASTBufferQueue to the new size. This is the
    // consumer (SurfaceFlinger) side: the layer's queue was created at the surface
    // creation size (1920x1080), and SF only latches buffers that match the queue
    // size. Without this, a portrait (1080x1920) buffer is produced but never
    // latched, so SF keeps compositing the last landscape buffer - the menu renders
    // and swaps but the panel is frozen on a stale frame (landscape-native sizes
    // happen to match, so only portrait wedged). updateDefaultBufferSize forwards to
    // BLASTBufferQueue::update so producer and consumer agree on the new geometry.
    if (mFlingerSurfaceControl != nullptr)
        mFlingerSurfaceControl->updateDefaultBufferSize((uint32_t)lw, (uint32_t)lh);
    // Use USER dimensions, not buffer (request) dimensions: eglCreateWindowSurface
    // sizes the surface from NATIVE_WINDOW_DEFAULT_WIDTH/HEIGHT, which reads the
    // user dimensions and otherwise falls back to the SurfaceControl's creation
    // size (1920x1080). setBuffersDimensions only sets the request size, so the
    // driver kept making landscape surfaces. User dimensions also drive dequeue,
    // so the whole pipeline (EGL surface + buffers) matches the portrait display.
    native_window_set_buffers_user_dimensions(mFlingerSurface.get(), lw, lh);
    EGLSurface ns = eglCreateWindowSurface(mDisplay, config, mFlingerSurface.get(), nullptr);
    if (ns == EGL_NO_SURFACE) {
        // Fall back to a surface at the previous size so rendering keeps going.
        ALOGE("nano overlay: eglCreateWindowSurface failed at %dx%d (0x%x); "
              "restoring %dx%d", lw, lh, eglGetError(), prevW, prevH);
        if (mFlingerSurfaceControl != nullptr)
            mFlingerSurfaceControl->updateDefaultBufferSize((uint32_t)prevW, (uint32_t)prevH);
        native_window_set_buffers_user_dimensions(mFlingerSurface.get(), prevW, prevH);
        ns = eglCreateWindowSurface(mDisplay, config, mFlingerSurface.get(), nullptr);
        if (ns == EGL_NO_SURFACE) {
            ALOGE("nano overlay: fallback surface create failed (0x%x)", eglGetError());
            return false;
        }
        eglMakeCurrent(mDisplay, ns, ns, mContext);
        if (mOverlayMode) eglSwapInterval(mDisplay, 0);
        mSurface = ns;
        return false;
    }
    eglMakeCurrent(mDisplay, ns, ns, mContext);
    // Overlay pacing is swap-interval 0 (the threadLoop top-up sleep drives frames),
    // matching the creation path in NanoMenu.cpp.
    if (mOverlayMode) eglSwapInterval(mDisplay, 0);
    mSurface = ns;

    // Trust the actual surface geometry the driver gave us.
    EGLint qw = lw, qh = lh;
    eglQuerySurface(mDisplay, mSurface, EGL_WIDTH, &qw);
    eglQuerySurface(mDisplay, mSurface, EGL_HEIGHT, &qh);
    mDisplaySizeChangedMs.store((long)uptimeMillis());
    ALOGI("nano overlay: display logical size %dx%d -> recreated surface %dx%d (was %dx%d)",
          lw, lh, qw, qh, prevW, prevH);
    mWidth = qw; mHeight = qh;
    mDisplayDirty = true;
    mMonitorFresh = false;   // dual screen: no frame at the new size yet
    return true;
}

// NanoDisplayTarget.h: keep Nano on the display showing layer stack 0. A monitor plugged in becomes
// that display, with the panel off (docked) or beside it (dual screen mode, setDualPanel); unplugged,
// the panel is it again.
// The home re-creates its surface at the display's mode (a monitor's can still change after it
// connects); the overlay follows the display's logical size through overlayUpdateSurfaceSize.
// Also re-applies the layer stack when DisplayManager reassigns it (port 1 can start at layer stack
// 1 and become 2).
void NanoMenu::followDisplay0() {
    if (mDisplayToken == nullptr || mFlingerSurfaceControl == nullptr) return;
    // Shorter than the home's ~480 ms check, so each check sees the display as it is now.
    const int64_t now = uptimeMillis();
    if (now - mDisplayFollowMs < 250) return;
    mDisplayFollowMs = now;
    const std::vector<PhysicalDisplayId> ids = SurfaceComposerClient::getPhysicalDisplayIds();
    const nanodisplay::Choice c = nanodisplay::sfChoose(ids);
    const bool shownBefore = mDisplayShown;
    mDisplayShown = c.target >= 0 && c.shown;
    if (mDisplayShown != shownBefore) displayMoved();   // the screens went off or came back
    if (c.target < 0 || !c.shown) return;   // asleep: no display shows layer stack 0, nothing changed
    const sp<IBinder> token = SurfaceComposerClient::getPhysicalDisplayToken(ids[c.target]);
    ui::DisplayState state;
    if (token == nullptr || SurfaceComposerClient::getDisplayState(token, &state) != NO_ERROR) return;
    // The second screen: the panel beside a monitor, or, with the built-in screen as the main screen,
    // the monitor beside it (swaproles49: the roles are the same, the screens exchanged). Worked out
    // from the displays there are now, at every look (dockwake52: a monitor unplugged while the device
    // slept is still listed after the wake; nanodisplay::Display::ghost). A panel blanked beside the
    // monitor turns dual screen on only once it shows something, but does not turn it off: around sleep
    // the screens blank one after the other (keepDual).
    const nanodock::Screens screens = nanodock::derive(c, mainScreenNow() == "panel", mDualPanel,
                                                   c.blankSecond >= 0 && ids[c.blankSecond].value == mDualPanelId);
    if (screens.monitorGone != mMonitorGoneLogged) {
        mMonitorGoneLogged = screens.monitorGone;
        ALOGI("NanoMenu: a monitor that is no longer connected is still listed; %s",
              screens.monitorGone ? "ignoring it, the built-in screen is the main screen" : "it is gone from the list");
    }
    if (nanodock::secondScreenGone(mDualPanel, screens))
        ALOGI("NanoMenu: the second screen is gone: back to a single screen, the menus on the main screen");
    if (!screens.keepDual) setDualPanel(screens.dual, screens.dual ? ids[screens.secondIndex].value : 0);
    // The panel as the main screen: Nano is on it as on a handheld, with the monitor as the second screen.
    if (screens.monitorSecond != mMonitorSecond) {
        mMonitorSecond = screens.monitorSecond;
        if (mMonitorSecond)
            ALOGI("NanoMenu: the monitor is the second screen%s", screens.secondIsMonitor ? "; Nano draws its second-screen UI there"
                                                                              : " (for now: Nano draws nothing there)");
    }
    if (c.monitor != mTargetMonitor) {
        displayMoved();
        mTargetMonitor = c.monitor;
        // A second panel's layers (wallpaper, Control Center) hide while a monitor is the screen:
        // one of them can be on the layer stack the monitor now shows.
        if (!mSecondaryWallpaperControls.empty()) {
            SurfaceComposerClient::Transaction t;
            for (const auto& sc : mSecondaryWallpaperControls) {
                if (sc == nullptr) continue;
                if (panelsOff()) t.hide(sc);
                else t.show(sc);
            }
            t.apply();
        }
        // A touch across the change: let the panel's contacts go while the monitor is the screen
        // (its events are dropped, the lift included), and read them afresh once it is back.
        if (panelsOff()) {
            std::vector<int> fds;
            for (const auto& [fd, p] : mTouchPanels) fds.push_back(fd);
            for (int fd : fds) touchPanelGone(fd);
        } else {
            touchResync(-1);
        }
    }
    const bool moved = token != mDisplayToken;
    if (moved) {
        ALOGI("NanoMenu: drawing on display %" PRIu64 "%s", ids[c.target].value,
              c.monitor ? " (monitor)" : "");
        mDisplayToken = token;
        displayMoved();
    }
    if (nanodisplay::followStack(mAppliedLayerStack, state.layerStack.id)) {   // never a blanked one
        displayMoved();
        SurfaceComposerClient::Transaction t;
        t.setLayerStack(mFlingerSurfaceControl, state.layerStack);
        t.apply();
        ALOGI("NanoMenu: layerStack changed %u -> %u, reapplied", mAppliedLayerStack, state.layerStack.id);
        mAppliedLayerStack = state.layerStack.id;
    }
    if (mOverlayMode || !(moved || c.monitor)) return;
    ui::DisplayMode mode;
    if (SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR) return;
    const int w = mode.resolution.width, h = mode.resolution.height;
    if (moved && !c.monitor) {   // the panel: Nano sets its projection, as at start
        SurfaceComposerClient::Transaction t;
        t.setDisplayProjection(token, ui::ROTATION_0, Rect(0, 0, w, h), Rect(0, 0, w, h));
        t.apply();
    }
    resizeMainSurface(w, h);
}

// resizeFlingerSurface for the target's own surface, wherever the UI is (uiToPanel).
void NanoMenu::resizeMainSurface(int w, int h) {
    const bool onPanel = mUiOnPanel;
    const int cw = onPanel ? mMonitorUiSize.first : mWidth;
    const int ch = onPanel ? mMonitorUiSize.second : mHeight;
    if (w == cw && h == ch) return;
    if (onPanel) swapUiSurface(false);
    resizeFlingerSurface(w, h);
    if (onPanel) swapUiSurface(true);
}

// Dual screen on or off (followDisplay0, the surface setup). Off, the UI comes back to the target and
// the panel's surfaces go: the panel is switched off, or it is the target itself now.
void NanoMenu::setDualPanel(bool on, uint64_t id) {
    if (on == mDualPanel && (!on || id == mDualPanelId)) return;
    if (mDualPanel) {
        uiToPanel(false);
        releaseSecondarySurfaces();
        // Over a game its layer was hidden for the panel: the menu is back on it.
        if (mOverlayMode && mOverlayShown && !mMonitorLayerShown) mOverlayPendingShow = true;
    }
    displayMoved();   // the panel's surfaces are made or released on the next frame
    mDualPanel = on;
    mDualPanelId = on ? id : 0;
    if (on) mMonitorFresh = false;   // until a frame of the home is drawn on the monitor
    ALOGI("NanoMenu: dual screen %s", on ? "on" : "off");
    panelTouchSync();
    mDisplayDirty = true;
}

// Where the UI draws in dual screen mode (nanodisplay::uiOnPanel). A menu stays on the monitor until
// the monitor's surface holds a frame of the home without one (mMonitorFresh): after a game (its
// layer was hidden for it), a plug-in or a resize there is none to leave there.
bool NanoMenu::panelUiWanted() const {
    bool overGame = false;
    return panelUiRaw(&overGame) && (overGame || mMonitorFresh);
}

// nanodisplay::uiOnPanel for what Nano shows now.
bool NanoMenu::panelUiRaw(bool* overGame) const {
    nanodisplay::UiState s;
    // A Nano pop-up alone over the game stays on the main screen, with the game that holds the
    // controller (Dual Screen; NanoMenuPrompt.cpp).
    // The keyboard alone for the game's own text field stays on the main screen too, drawn over the game
    // it types into (dualfocus48): on the panel it was drawn nowhere, and the game kept waiting for it.
    // A pop-up that is not the main screen's app's own goes to the second screen instead (owner,
    // 2026-12-08; mPromptToSecond), at the home too (s.menu below).
    s.overGame = mOverlayMode && mOverlayShown && !mOverlayWallpaper &&
                 ((!mPromptStandalone && !mPromptRaise) || mPromptToSecond) && !mOskOverApp;
    s.media = mVidActive || mPvActive || mPdfActive || mMpActive || mEsdeViewerActive;
    s.menu = quickMenuOpen() || applicationsViewOpen() || bmapActive() || esdeMenuInContext() ||
             mEsdeMenuClosing || (mPromptUp && mPromptToSecond);
    s.settingsOpen = mEsdeSettingsMinima ||
                     (mPs3SettingsCatIdx >= 0 && mPs3CatIdx == mPs3SettingsCatIdx &&
                      ((mNdsTheme || mMinimaTheme) ? !mNdsAtRoot : !mPs3Stack.empty()));
    // Owner rule 2026-12-10: the controller never has focus on the second screen. Only a UI that
    // ignores the pad (touch-only over a game on the main screen: mDualTouchOnly, decided at the
    // raise by overlaypause::raiseTreatment) goes to the panel; the rest, the home's menus and the
    // controller view, draw on the main screen as on a single screen. The dock notice, which the
    // pad closes, is one of those: it draws on the main screen (ctlfocus-5).
    s.touchOnly = mDualTouchOnly;
    // The monitor as the second screen (swaproles49): outside a game it has no touchscreen to use, so the
    // menus, settings and pop-ups stay on the main screen (the home keeps its touch and controller). Over
    // a game the menu goes to the monitor only with a mouse (touch-only); with no mouse it stays on the
    // main screen as on a single screen (NanoScreenRoles.h kMenuPlaceWithoutPointer = MainSingle).
    if (secondIsMonitor()) {
        s.menu = s.settingsOpen = s.media = false;
        s.overGame = s.overGame && nanoroles::menuOnSecond(monitorMenuPlace());
    }
    const bool onPanel = nanodisplay::uiOnPanel(s);
    if (overGame) *overGame = s.overGame && onPanel;
    return onPanel;
}

// The swap interval for the UI's surface: the home and the overlay acting as it are paced by it,
// the overlay over a game is not (overlayApplyPresentMode).
int NanoMenu::uiSwapInterval() const {
    return (mOverlayMode && !mOverlayWallpaper) ? 0 : 1;
}

// mSurface, mWidth and mHeight to the panel's surface (the first secondary) or back; the panel's own
// size stays in mSecondaryCreatedSize, the monitor's is kept in mMonitorUiSize meanwhile.
void NanoMenu::swapUiSurface(bool on) {
    std::swap(mSurface, mSecondaryEglSurfaces[0]);
    if (on) {
        mMonitorUiSize = {mWidth, mHeight};
        mWidth = mSecondaryCreatedSize[0].first;
        mHeight = mSecondaryCreatedSize[0].second;
    } else {
        mWidth = mMonitorUiSize.first;
        mHeight = mMonitorUiSize.second;
    }
    mUiOnPanel = on;
    // nano-rescue puts the CPU Quick Menu on the same screen (NanoRescueShm.h kFlagUiOnPanel).
    if (mHb) nanorescue::setFlag(mHb, nanorescue::kFlagUiOnPanel, on);
    eglMakeCurrent(mDisplay, mSecondaryEglSurfaces[0], mSecondaryEglSurfaces[0], mContext);
    eglSwapInterval(mDisplay, 0);   // the surface not showing the UI never blocks a frame
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);
    mUiInterval = uiSwapInterval();
    eglSwapInterval(mDisplay, mUiInterval);
}

// Moves the UI onto the panel, or back to the monitor, whose surface keeps its last frame meanwhile.
// The layers follow in dualPanelTick.
void NanoMenu::uiToPanel(bool on) {
    if (on == mUiOnPanel) return;
    if (on && (mSecondaryEglSurfaces.empty() || mSecondaryCreatedSize.empty())) return;
    swapUiSurface(on);
    if (on && mOverlayMode && !mOverlayWallpaper) mMonitorFresh = false;   // hidden beside the game
    if (on && mOverlayMode) {   // upright on the panel from its first frame (overlayUpdateSurfaceSize)
        mOverlayRotation = 0;
        nanoSetOverlayRenderRotation(0);
    }
    // A touch across the move: the panel's contacts go with the UI, and are read afresh on its return.
    if (on) {
        touchResync(-1);
    } else {
        std::vector<int> fds;
        for (const auto& [fd, p] : mTouchPanels) fds.push_back(fd);
        for (int fd : fds) touchPanelGone(fd);
    }
    panelTouchSync();
    mDisplayDirty = true;
    ALOGI("NanoMenu: UI on the %s (%dx%d)", on ? "panel" : "monitor", mWidth, mHeight);
}

// A platform that lights the second screen itself (Linux, CU-DUAL-9) says here what followDisplay0
// reads from DisplayManager on Android: Dual Screen on or off, its second screen, and whether the main
// screen is a monitor; or, on a two-panel device, that the overlay holds the bottom panel for the Control
// Center (CU-DUAL-PANEL-7), which SurfaceFlinger's bottom display is on the RG DS. Android's poll never
// reports a change. Called by render()'s dualPanelTick and by the parked overlay, which renders nothing
// else (NanoMenu.cpp's Control Center branch).
void NanoMenu::secondScreenTick() {
    nanoseam::secondscreen::State second;
    if (!nanoseam::secondscreen::poll(&second)) return;
    if (second.builtInPanel) {
        setDualPanel(false, 0);
        setBuiltInPanelSecond(second.on, second.id);
        return;
    }
    setBuiltInPanelSecond(false, 0);
    mTargetMonitor = second.mainIsMonitor;
    setDualPanel(second.on, second.id);
}

// The bottom panel's surface comes and goes with the overlay's lease of it: made on the Control Center's
// next frame (setupSecondaryEglSurfaces), released here.
void NanoMenu::setBuiltInPanelSecond(bool on, uint64_t id) {
    if (on == mBuiltInPanelSecond && (!on || id == mBuiltInPanelId)) return;
    if (mBuiltInPanelSecond) {
        hideControlCenterLayer();   // frees the dashboard's cache while its surface is still there
        releaseSecondarySurfaces();
    }
    mBuiltInPanelSecond = on;
    mBuiltInPanelId = on ? id : 0;
    ALOGI("NanoMenu: the bottom panel %s", on ? "is the overlay's" : "is gone");
}

// Once a frame, before anything draws: in dual screen mode the panel's surface exists on the panel's
// current layer stack, the UI is where it belongs, and the layers show what they should. A layer
// coming back is shown after the frame drawn into it (mOverlayPendingShow, mPanelRevealPending).
void NanoMenu::dualPanelTick() {
    panelAppTick();
    secondScreenTick();
    if (!mDualPanel) return;
    if (mSecondaryEglSurfaces.empty()) setupSecondaryEglSurfaces();
    uiToPanel(panelUiWanted());
    if (mUiOnPanel && mUiInterval != uiSwapInterval()) {   // the overlay became the home, or stopped being it
        mUiInterval = uiSwapInterval();
        eglSwapInterval(mDisplay, mUiInterval);
    }
    // DisplayManager can give the panel another layer stack after a connect.
    const int64_t now = uptimeMillis();
    if (now - mPanelStackCheckMs >= 500 && !mSecondaryDisplayTokens.empty() &&
        mSecondaryDisplayTokens[0] != nullptr && !mSecondaryWallpaperControls.empty() &&
        !mSecondaryAppliedLayerStacks.empty()) {
        mPanelStackCheckMs = now;
        ui::DisplayState st;
        if (SurfaceComposerClient::getDisplayState(mSecondaryDisplayTokens[0], &st) == NO_ERROR &&
            st.layerStack != ui::INVALID_LAYER_STACK) {   // blanked or not enabled yet
            if (st.layerStack.id != mSecondaryAppliedLayerStacks[0]) {
                SurfaceComposerClient::Transaction t;
                t.setLayerStack(mSecondaryWallpaperControls[0], st.layerStack);
                t.apply();
                ALOGI("NanoMenu: panel layerStack %u -> %u", mSecondaryAppliedLayerStacks[0], st.layerStack.id);
                mSecondaryAppliedLayerStacks[0] = st.layerStack.id;
            }
            // The display's size is not the surface's: the screens exchanged roles and the surface was made
            // while the display still had the other screen's size (dualcrash52). Made again at the size it
            // has now, once that has settled (the same on two looks in a row); no added work otherwise.
            const int shownW = (int)st.layerStackSpaceRect.getWidth();
            const int shownH = (int)st.layerStackSpaceRect.getHeight();
            if (!mSecondaryCreatedSize.empty() &&
                nanodisplay::secondSurfaceStale(mSecondaryCreatedSize[0].first, mSecondaryCreatedSize[0].second, shownW,
                                                shownH, mSecondarySeenSize.first, mSecondarySeenSize.second)) {
                mSecondarySeenSize = {0, 0};
                rebuildSecondarySurfaces(shownW, shownH);
                return;   // made again there, UI back on it; the layers follow on the next frame
            }
            mSecondarySeenSize = {shownW, shownH};
        }
    }
    if (mOverlayMode) {
        // The monitor layer: up with the overlay, but not while the UI is on the panel beside a game.
        if (mOverlayShown && !mOverlayPendingShow && nanoseam::overlaylayer::ready()) {
            const bool want = !(mUiOnPanel && !mOverlayWallpaper);
            if (want && !mMonitorLayerShown) {
                if (!mUiOnPanel) {
                    mOverlayPendingShow = true;   // this frame draws it
                } else {
                    nanoseam::overlaylayer::show();   // it holds a frame of the home (mMonitorFresh)
                    mMonitorLayerShown = true;
                }
            } else if (!want && mMonitorLayerShown) {
                nanoseam::overlaylayer::hide();
                mMonitorLayerShown = false;
            }
        }
        return;   // the overlay's panel layer: render()'s wantShown
    }
    // The home's panel layer: off the panel's own app while the UI is elsewhere.
    const bool hide = !mPanelApp.empty() && !mUiOnPanel;
    if (hide && !mPanelLayerHidden && !mSecondaryWallpaperControls.empty()) {
        SurfaceComposerClient::Transaction t;
        for (const auto& sc : mSecondaryWallpaperControls) if (sc != nullptr) t.hide(sc);
        t.apply();
        mPanelLayerHidden = true;
        mNdsSecondaryShown = false;
        mPanelRevealPending = false;
    } else if (!hide && mPanelLayerHidden) {
        mPanelRevealPending = true;
    }
}

// End of render(), after both passes: the home's panel layer comes back over a fresh frame.
void NanoMenu::dualPanelReveal() {
    if (!mPanelRevealPending) return;
    mPanelRevealPending = false;
    SurfaceComposerClient::Transaction t;
    for (const auto& sc : mSecondaryWallpaperControls) if (sc != nullptr) t.show(sc);
    t.apply();
    mPanelLayerHidden = false;
    mNdsSecondaryShown = true;
}

// Dual screen: start an app (or Android Settings) on the panel, leaving the home or the game on the
// monitor as it is. The app is for touch: the controller stays on the monitor, the main screen.
// False when the app should open the usual way, on the monitor (the screen chosen for it, or the
// default: panelOpenWanted). An app moves between the screens rather than starting again.
bool NanoMenu::panelLaunch(const std::string& pkg, bool settings, bool always) {
    if (!mDualPanel || mSecondaryAppliedLayerStacks.empty() || !nanolaunch::isValidPackageName(pkg)) return false;
    if (mSecondaryAppliedLayerStacks[0] == ui::INVALID_LAYER_STACK.id) return false;   // no display id yet
    // Android Settings (a touch app) never goes to a monitor second screen by itself: Android's mouse
    // pointer stays on display 0 (InputManagerCallback.getPointerDisplayId), the main screen, so nothing
    // could operate it there (review51; Nano's own menus read the mouse themselves and still may).
    if (settings && secondIsMonitor() && !always) return false;
    // A home grabbing the input devices (persist.gammaos.nano.grab_input, the touchscreen too)
    // would keep the touches from the app.
    if (!mOverlayMode && android::base::GetBoolProperty("persist.gammaos.nano.grab_input", false)) return false;
    // The game on the monitor, chosen again: back to it, not moved.
    if (!settings && pkg == mOverlayPausedPkg && gameOnMonitor()) return false;
    if (!settings && !always && !panelOpenWanted(pkg)) {
        if (pkg != mPanelApp) return false;
        panelAppToMonitor();
        return true;
    }
    if (!settings && mOverlayMode && mOverlayShown && !mOverlayWallpaper && pkg == mOverlayPausedPkg &&
        !gameOnMonitor())
        return monitorAppToPanel();
    const int disp = secondDisplayId();   // the panel's layer stack is its id; the monitor's is named by system_server
    if (disp < 0) return false;
    // As overlayLaunchCommand: no emulator starts while its files move or a BIOS install writes them (the
    // app already there only comes back).
    if (const char* held = settings || pkg == mPanelApp ? nullptr : appStartHeld(pkg)) {
        ALOGI("NanoMenu: %s does not start on the panel now: %s", pkg.c_str(), held);
        showXmbMessage(trDyn(held));
        return true;
    }
    // The panel's old app is closed by the launch guard's rule (launchhang): stopped unless it is kept in
    // the background or runs a foreground service, which a different app's start does not stop.
    const std::string oldPanel = (!mPanelApp.empty() && mPanelApp != pkg) ? mPanelApp : std::string();
    char amc[192];
    snprintf(amc, sizeof(amc), "am start --display %d -a android.settings.SETTINGS 2>/dev/null", disp);
    const std::string settingsCmd = settings ? amc : "";
    ALOGI("NanoMenu: %s on the panel (display %d)", pkg.c_str(), disp);
    panelAppAdopt(pkg);
    const auto start = std::make_shared<PanelStart>();
    start->pkg = pkg;
    start->display = disp;
    start->gen = mPanelAppGen.load(std::memory_order_acquire);   // this launch
    if (mPanelStart) mPanelStart->held.store(false);   // replaced: its worker starts nothing, nor asks the menu
    if (settings) mPanelStart.reset(); else mPanelStart = start;
    mScreenStarts.fetch_add(1, std::memory_order_acq_rel);
    // The boot home can leave for a game meanwhile: ~NanoMenu waits for the token, and past that wait nothing
    // here uses the menu (`held` is taken by then: above, or by firePanelStart).
    std::thread([this, running = mWorkerExit.enter(), quit = mWorkerExit.quitAsker(), settingsCmd, oldPanel, pkg,
                 disp, start]() {
        if (!oldPanel.empty()) {
            nanolaunchguard::Input in;
            in.target = pkg;
            in.old.pkg = oldPanel;
            in.old.onPanel = true;
            in.old.keepAlive = backgroundHas(oldPanel) || overlayHasForegroundService(oldPanel);
            if (nanolaunchguard::decide(in).step == nanolaunchguard::Step::ForceStopNow)
                nanoseam::apps::forceStop(oldPanel);
        }
        if (!settingsCmd.empty()) {
            (void)system(settingsCmd.c_str());
        } else if (start->held.load()) {
            // Not when it was closed, or another app chosen, while it was made ready: it would cover that one.
            startAppOnScreen("", pkg, disp, [this, start] {
                return start->held.exchange(false) && panelStartWanted(start->gen);
            });
        }
        if (!quit()) mScreenStarts.fetch_sub(1, std::memory_order_acq_rel);
    }).detach();
    if (mOverlayMode && mOverlayShown && !mOverlayWallpaper) {
        overlayHide();   // back to the game, which keeps running beside the app
    } else {
        if (applicationsViewOpen()) closeApplicationsView();
        if (quickMenuOpen()) toggleQuickMenu();
    }
    return true;
}

// While Nano has the controller with its UI on the monitor, touches on the panel still reach the
// panel's app (InputDispatcher lets them through drop_input).
void NanoMenu::panelTouchSync() {
    int want = -1;
    // A parked overlay is off the panel whatever mUiOnPanel says (it follows only as Nano draws).
    const bool uiOnPanel = mUiOnPanel && (!mOverlayMode || mOverlayShown);
    // The second screen's display id: the panel's layer stack, or the monitor's as system_server names it.
    const int secondDisp = secondDisplayId();
    if (mDualPanel && !mPanelApp.empty() && !uiOnPanel && secondDisp >= 0)
        want = secondDisp;
    if (want != mPanelTouchDisp) {
        mPanelTouchDisp = want;
        property_set("sys.gammaos.nano.touch_display", std::to_string(want).c_str());
    }
    // A touch-only menu or pop-up on the panel over a game (Dual Screen, no drop_input): the panel's
    // touches are Nano's, not the app's under its layer (InputDispatcher, GammaosInputMode.h
    // nanoTouchHoldDrops), and the policy keeps the function button from the game
    // (sys.gammaos.nano.touch_only, PhoneWindowManager). gammaos-nano.rc clears both when Nano stops.
    int hold = -1;
    if (mDualTouchOnly && uiOnPanel && secondDisp >= 0)
        hold = secondDisp;
    // The UI off the second screen for a moment while the screens swap: the holds stay as they were, so the
    // mouse does not go to the game while Nano's menu is away (review52b).
    if (hold < 0 && touchOnlySecondPending()) hold = mPanelTouchHold;
    // Written again when someone else changed it (init clears both when the other Nano stops: the cold
    // boot home exiting while this overlay's first touch-only menu is up).
    if (hold != mPanelTouchHold ||
        (hold >= 0 && property_get_int32("sys.gammaos.nano.touch_hold", -1) != hold)) {
        mPanelTouchHold = hold;
        property_set("sys.gammaos.nano.touch_hold", std::to_string(hold).c_str());
    }
    // The mouse with it, only under a raise the user summoned (overlaypause::raiseTakesMouse): Nano reads
    // the mouse itself there, while Android's pointer is on the game's display, so the dispatcher drops
    // its events (nanoTouchHoldDropsMouse). gammaos-nano.rc clears it with touch_hold when Nano stops.
    const int mouseHold = hold >= 0 && overlaypause::raiseTakesMouse(mRaiseKind) ? 1 : 0;
    if (mouseHold != mPanelMouseHold ||
        (mouseHold && !property_get_bool("sys.gammaos.nano.mouse_hold", false))) {
        mPanelMouseHold = mouseHold;
        property_set("sys.gammaos.nano.mouse_hold", mouseHold ? "1" : "0");
    }
    const int touchOnly = mDualTouchOnly && mOverlayMode && mOverlayShown ? 1 : 0;
    if (touchOnly != mTouchOnlyProp ||
        (touchOnly && !property_get_bool("sys.gammaos.nano.touch_only", false))) {
        mTouchOnlyProp = touchOnly;
        property_set("sys.gammaos.nano.touch_only", touchOnly ? "1" : "0");
    }
}

// A game runs on the monitor: an emulator Nano started.
bool NanoMenu::gameOnMonitor() const {
    if (!mOverlayMode) return false;
    if (!property_get_bool("sys.gammaos.nano.app_launched", false)) return false;
    if (!android::base::GetProperty("sys.gammaos.nano.launch_game", "").empty()) return true;
    // A Quick Resume boot records only launch_rom (an app's launch clears it: setLaunchRomPath).
    if (!android::base::GetProperty("sys.gammaos.nano.launch_rom", "").empty()) return true;
    // The file holds "<launch_time>\n<path>": only this launch's counts.
    const std::string f = readPathFile(kLaunchGameFile);
    const std::string t = android::base::GetProperty("sys.gammaos.nano.launch_time", "");
    return !t.empty() && f.size() > t.size() && f.compare(0, t.size() + 1, t + "\n") == 0;
}

// Dual screen: the screen chosen for the app (persist.gammaos.nano.screen_panel_pkgs and
// screen_monitor_pkgs), else the monitor unless a game runs there.
bool NanoMenu::panelOpenWanted(const std::string& pkg) {
    // The built-in screen as the main screen: the monitor is the second one, so "Open on Monitor" means
    // the second screen and "Open on Built-in Screen" the main one (swaproles49). Not beside a game by
    // itself, mouse or not: Android's mouse pointer stays on display 0, the main screen
    // (InputManagerCallback.getPointerDisplayId), so an Android app on the monitor could not be operated
    // (review51). Only Nano's own menus, which read the mouse themselves, use secondOperableNow().
    if (secondIsMonitor())
        return nanoroles::openOnSecond(screenMonitorHas(pkg), screenPanelHas(pkg), gameOnMonitor(), false);
    return nanoscreen::openOnPanel(screenPanelHas(pkg), screenMonitorHas(pkg), gameOnMonitor());
}

// Open on Monitor / Open on Built-in Screen: remembered for the app, then it opens (or moves) there.
void NanoMenu::openAppOnScreen(const std::string& pkg, bool panel) {
    screenChoiceSet(pkg, panel ? 1 : 2);
    if (panelLaunch(pkg)) return;
    launchInstalledApp(pkg, true);
}

// The panel's app to the monitor, still running: a start on display 0 moves its task there (the
// overlay's launches name the monitor in dual screen mode). The cold-boot home only hands launches
// to the framework, which starts apps as a home, so there it starts again on the monitor.
void NanoMenu::panelAppToMonitor() {
    if (moveAppRequest(true, false)) return;   // the task moves, still running
    panelAppToMonitorRestart();
}

// The same by starting the app again (the boot home; an app in the home task). False: no app there.
bool NanoMenu::panelAppToMonitorRestart() {
    const std::string pkg = mPanelApp;
    if (pkg.empty()) return false;
    ALOGI("NanoMenu: %s from the panel to the monitor", pkg.c_str());
    panelAppForget();
    if (quickMenuOpen()) toggleQuickMenu();
    if (applicationsViewOpen()) closeApplicationsView();
    if (mOverlayMode) {
        overlayLaunchPackage(pkg);
        return true;
    }
    nanoseam::apps::forceStop(pkg);
    launchInstalledApp(pkg, true);
    return true;
}

// The app on the monitor (under the overlay) to the panel, still running: the overlay becomes the
// home there, and a start on the panel moves the app's task. Not a game.
bool NanoMenu::monitorAppToPanel() {
    if (moveAppRequest(false, false)) return true;   // the task moves, still running
    return monitorAppToPanelRestart();
}

bool NanoMenu::monitorAppToPanelRestart() {
    const std::string pkg = mOverlayPausedPkg;
    if (!mOverlayMode || pkg.empty() || gameOnMonitor() || !nanolaunch::isValidPackageName(pkg)) return false;
    if (!mDualPanel || mSecondaryAppliedLayerStacks.empty() ||
        mSecondaryAppliedLayerStacks[0] == ui::INVALID_LAYER_STACK.id)
        return false;   // panelLaunch would refuse it, after the app was sent to the background
    if (const char* held = appStartHeld(pkg)) {   // nor could it start there now
        showXmbMessage(trDyn(held));
        return true;
    }
    ALOGI("NanoMenu: %s from the monitor to the panel", pkg.c_str());
    overlayQuitToHome(true);
    return panelLaunch(pkg, false, true);
}

// The second screen's app is PKG: Nano watches it (panelAppTick) and the Quick Menu has its rows.
void NanoMenu::panelAppAdopt(const std::string& pkg) {
    mPanelApp = pkg;
    property_set("sys.gammaos.nano.panel_app", pkg.c_str());
    mPanelAppGen.fetch_add(1, std::memory_order_acq_rel);
    mPanelAppGoneStreak.store(0, std::memory_order_release);
    mPanelAppWatchMs = uptimeMillis() + 2500;   // the first check after the app is up
    mPs3CatsStale = true;                       // the Quick Menu's panel app rows
}

// The main screen's app is a game (decision D19): one Nano started from a game system
// (gameOnMonitor), or an app Android Games lists. system_server refuses a game by its
// manifest as well (GammaosTaskMove).
bool NanoMenu::mainScreenGame() {
    if (gameOnMonitor()) return true;
    return mOverlayMode && nanolaunch::isValidPackageName(mOverlayPausedPkg) &&
           property_get_bool("sys.gammaos.nano.app_launched", false) &&
           !androidGameFile(mOverlayPausedPkg, nullptr).empty();
}

// Move to Other Screen and Move to Main Screen by system_server's task move (dual_screen_43_plan.md
// 6.1): the app keeps running. TO_MAIN: the second screen's app to the main screen, else the main
// screen's app (under the overlay) to the second screen. SWAP (the Quick Menu's rows, D4): the app
// on the screen it goes to comes back the other way; without it that app closes, as a launch over
// it does. False to start the app again instead (today's path): Nano's boot home, whose launches
// remove the app's old task first; no second screen named yet (with nothing to swap).
bool NanoMenu::moveAppRequest(bool toMain, bool swap) {
    if (!mOverlayMode || !(mDualPanel || mMonitorSecond)) return false;
    if (!nanoplat::get().has(nanoplat::Cap::SecondScreenApps)) return false;   // CU-DUAL-15
    const bool appBehind = !mOverlayWallpaper && !mOverlayPausedPkg.empty();
    const std::string mainApp = appBehind ? mOverlayPausedPkg : std::string();
    const std::string pkg = toMain ? mPanelApp : mainApp;
    if (!nanomove::packageName(pkg)) return false;
    std::string partner = swap ? nanomove::swapPartner(toMain, mainApp, mPanelApp) : std::string();
    if (!nanomove::packageName(partner)) partner.clear();
    // A move still running, or the screens being arranged: a Keep This Main Screen? or Keep This
    // Resolution? trial (plan 6.5: refused until Keep or Revert), or no second screen named yet with
    // an app to swap (the restart would close it).
    const int second = property_get_int32("sys.gammaos.display.second", -1);
    if (mMoveActive || mMainTrialOpen || mMonTrialOpen || (second <= 0 && !partner.empty())) {
        showXmbMessage(trDyn(nanomove::refusalMessage("busy")));
        return true;
    }
    if (second <= 0) return false;
    // A game stays on the main screen (plan 6.2 and 4.3): it neither moves nor swaps, refused with a
    // notice. Choosing the second screen's app from Applications over a game still replaces the
    // game, the usual way.
    if ((!toMain || !partner.empty()) && mainScreenGame()) {
        showXmbMessage(trDyn("Games stay on the main screen"));
        return true;
    }
    if (toMain && partner.empty() && appBehind && mainScreenGame()) return false;
    // The app that ends on the main screen is handed over as a launch (overlayLaunchCommand): one
    // that would wait goes the usual way, which says why.
    const std::string toFront = toMain ? pkg : partner;
    if (!toFront.empty() && (biosWorkerBusy() || overlayLaunchWaits(toFront, false))) {
        if (!swap) return false;
        showLaunchBusyToast();
        return true;
    }
    // At the home (no app of Nano's in front on the main screen), a game kept running under it is
    // not covered by an app coming to the main screen.
    const std::string cmd = nanomove::command(toMain ? second : 0, toMain ? 0 : second, pkg, partner,
                                              toMain && !appBehind);
    if (cmd.empty()) return false;
    overlayLetGameRun(1500);   // a frozen app cannot lay itself out on the other screen (PLAN.md 1.4)
    mMoveActive = true;
    mMoveToMain = toMain;
    mMovePkg = pkg;
    mMovePartner = partner;
    mMoveMainApp = mainApp;     // Nano's records now, to tell at the answer whether they changed
    mMoveSecondApp = mPanelApp;
    {
        std::lock_guard<std::mutex> lk(mMoveMutex);
        mMoveDone = false;
        mMoveOut.clear();
    }
    ALOGI("move app: %s", cmd.c_str());
    std::thread([this, cmd] {
        nanoThreadNormalPriority();
        std::string out;
        bool ok = false;
        if (FILE* p = popen(cmd.c_str(), "r")) {
            char buf[256];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), p)) > 0 && out.size() < 4096) out.append(buf, n);
            const int status = pclose(p);
            ok = status != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
        {
            std::lock_guard<std::mutex> lk(mMoveMutex);
            mMoveOut = out;
            mMoveOk = ok;
            mMoveDone = true;
        }
        FrameFlag::wake();   // moveAppTick takes it on the next frame
    }).detach();
    return true;
}

// system_server's answer. Moved: Nano's records follow the apps (nanomove::handOver). The app now
// on the main screen is handed over as an app the overlay started (no start: it runs already); the
// one now on the second screen is the second screen's app. Refused: the restart path only when it
// closes nothing a swap was to keep (nanomove::restartInstead), else Nano says why.
void NanoMenu::moveAppTick() {
    std::string out;
    bool ok = false;
    {
        std::lock_guard<std::mutex> lk(mMoveMutex);
        if (!mMoveDone) return;
        mMoveDone = false;
        out.swap(mMoveOut);
        ok = mMoveOk;
    }
    mMoveActive = false;
    const nanomove::Reply r = nanomove::parseReply(ok, out);
    const std::string pkg = mMovePkg;
    const bool partnerAsked = !mMovePartner.empty();
    // A launch, a Close or a quit to the home while the move ran: those records stay theirs.
    const std::string mainNow =
        !mOverlayWallpaper && !mOverlayPausedPkg.empty() ? mOverlayPausedPkg : std::string();
    const bool stale = mainNow != mMoveMainApp || mPanelApp != mMoveSecondApp;
    ALOGI("move app: %s %s: %s%s", pkg.c_str(), mMoveToMain ? "to the main screen" : "to the second screen",
          r.moved ? (!r.swapped.empty() ? "moved, swapped" : !r.stayed.empty() ? "moved, the other app stayed" : "moved")
                  : r.reason.c_str(),
          stale ? " (Nano's records changed meanwhile)" : "");
    mPs3CatsStale = true;
    if (!r.moved) {
        if (!stale && nanomove::restartInstead(r.reason, mMoveToMain, partnerAsked) &&
            (mMoveToMain ? panelAppToMonitorRestart() : monitorAppToPanelRestart()))
            return;
        // The app was resumed to move; refused, it is frozen again while the Quick Menu stays over it.
        if (!stale && quickMenuShowing() && !mDualTouchOnly && !mSecondPadRaise) overlayGameHoldAgain();
        showXmbMessage(trDyn(nanomove::refusalMessage(r.reason, partnerAsked)));
        return;
    }
    const nanomove::HandOver h = nanomove::handOver(mMoveToMain, pkg, r, mPanelApp, stale);
    if (!stale && applicationsViewOpen()) closeApplicationsView();
    if (!h.closeSecond.empty()) {
        std::thread([p = h.closeSecond]() { nanoseam::apps::forceStop(p); }).detach();
    }
    if (h.mainHome) overlayQuitToHome(true);   // the app is kept: it moved
    if (h.setSecond) {
        if (h.secondApp.empty()) panelAppForget();
        else panelAppAdopt(h.secondApp);
    }
    if (!h.mainApp.empty()) {
        if (!h.closeOldMain) {
            // The main screen's old app went to the second screen, or stays running under the new one.
            mOverlayPausedPkg.clear();
            unlink(kOverlayFrozenMarker);
        }
        // Not the last game Nano started: gameOnMonitor, the button map and Close must not take that
        // game's record for it (as overlayLaunchPackage does for an app).
        commitLaunch(LaunchTuple().romPath("").core(""));
        overlayLaunchCommand(h.mainApp, nanomove::kNoStart);
        return;
    }
    if (h.mainHome) {
        if (mOverlayMode && mOverlayShown && !mOverlayWallpaper) overlayHide();
        else if (quickMenuOpen()) toggleQuickMenu();
    }
}

// The Switch Screen hotkey. The controller stays on the main screen (display 0) and never has focus
// on the second screen (owner rule 2026-12-10): until Swap Screens comes (dual_screen_43_plan.md
// 4.3) the main screen glows, and Nano's menus say why nothing moved.
void NanoMenu::screenSwap() {
    if (!mDualPanel && !mMonitorSecond) return;   // dual screen, the monitor or the panel as main screen
    if (mFocusNoticeCount == 0) mFocusNoticeCount = (uint32_t)uptimeMillis();   // new in each process
    property_set("sys.gammaos.nano.focus.notice",
                 nanoscreen::noticeValue(++mFocusNoticeCount, nanoscreen::kControllerDisplay).c_str());
    if (!mOverlayMode || mOverlayShown) photoShowBanner(trDyn("Swap Screens comes later"));
}

// The panel's app is gone from it (moved to the monitor, or started there by another route).
void NanoMenu::panelAppForget() {
    mPanelApp.clear();
    mPanelAppGen.fetch_add(1, std::memory_order_acq_rel);
    property_set("sys.gammaos.nano.panel_app", "");
    mPs3CatsStale = true;
}

bool NanoMenu::propEdge(PropEdge& e) {
    if (!e.pi) e.pi = __system_property_find(e.name);
    const uint32_t s = e.pi ? __system_property_serial(e.pi) : 0;
    if (e.inited && s == e.serial) return false;
    const bool fresh = e.inited;
    e.inited = true;
    e.serial = s;
    return fresh;
}

// PhoneWindowManager's Anbernic + Switch Screen (sys.gammaos.nano.screen_swap, the time of the press),
// over an app. Values set before Nano started are old.
void NanoMenu::screenSwapPoll() {
    // A parked overlay beside a home Nano started (persist.gammaos.nano.overlay off) leaves it to it.
    const bool parkedBesideHome = mOverlayMode && !mOverlayShown &&
                                  !property_get_bool("sys.gammaos.nano.app_launched", false);
    const bool swap = propEdge(mScreenSwapEdge);
    if (parkedBesideHome) return;
    if (swap) screenSwap();
}

void NanoMenu::panelAppClose() {
    if (mPanelApp.empty()) return;
    std::thread([p = mPanelApp]() { nanoseam::apps::forceStop(p); }).detach();
    mPanelAppGoneGen.store(mPanelAppGen.load(std::memory_order_acquire), std::memory_order_release);
}

// Second Screen App > Back: a Back press for the panel's app, whose screen has no navigation bar
// (the controller's Back goes to the main screen). The menu closes first, back to the game or the
// home.
void NanoMenu::panelAppBack() {
    if (mPanelApp.empty()) return;
    // The display InputDispatcher lets an injected Back keep (LogicalDisplayMapper writes it: the
    // panel, or the monitor while the panel is the main screen); the panel's layer stack, which is
    // its id, until it does.
    int disp = property_get_int32("sys.gammaos.display.second", -1);
    if (disp < 0) {
        if (mSecondaryAppliedLayerStacks.empty() ||
            mSecondaryAppliedLayerStacks[0] == ui::INVALID_LAYER_STACK.id)
            return;
        disp = (int)mSecondaryAppliedLayerStacks[0];
    }
    const std::string c = nanoscreen::backCommand(disp);
    if (mOverlayMode && mOverlayShown && !mOverlayWallpaper) overlayHide();
    else if (quickMenuOpen()) toggleQuickMenu();
    std::thread([c]() { (void)system(c.c_str()); }).detach();
}

// Once a frame, and while the overlay is parked: adopt the panel's app from the other Nano process,
// notice that it has exited (three checks in a row, as for the Control Center's bottom app), and
// keep Nano's panel layer off it while the UI isn't there. It is the second screen's app: with the
// panel as the main screen (mMonitorSecond) it is on the monitor, and still Nano's.
void NanoMenu::panelAppTick() {
    if (mMoveActive) moveAppTick();
    overlayFocusTick();
    static bool sAdopted = false;
    if (!sAdopted && (mDualPanel || mMonitorSecond)) {
        sAdopted = true;
        char pa[PROPERTY_VALUE_MAX] = {};
        property_get("sys.gammaos.nano.panel_app", pa, "");
        if (nanolaunch::isValidPackageName(pa)) {
            mPanelApp = pa;
            mPanelAppWatchMs = uptimeMillis();
            mPs3CatsStale = true;
        }
    }
    if (mDualPanel || mMonitorSecond) screenSwapPoll();
    imeAwayTick();
    panelTouchSync();
    if (mPanelApp.empty()) return;
    const bool gone = mPanelAppGoneGen.load(std::memory_order_acquire) ==
                      mPanelAppGen.load(std::memory_order_acquire);
    // Neither screen is the second one: out of Dual Screen or unplugged, or a swap under way (it
    // passes through moments with neither). Only the first two end the app. Looked at twice a
    // second (the monitor's connector is read).
    bool leaving = false;
    if (!mDualPanel && !mMonitorSecond) {
        static int64_t sLeaveCheckMs = 0;
        const int64_t t = uptimeMillis();
        if (!gone && t - sLeaveCheckMs < 500) return;
        sLeaveCheckMs = t;
        char mode[PROPERTY_VALUE_MAX] = {};
        property_get("persist.gammaos.display.mode", mode, "docked");
        leaving = strcmp(mode, "dual") != 0 || !nanodisplay::monitorConnected();
        if (!leaving && !gone) return;
    }
    if (leaving || gone) {
        ALOGI("NanoMenu: the panel's app %s has gone", mPanelApp.c_str());
        if (leaving) {
            // Back to docked or unplugged: it closes with the panel (DESTROY_CONTENT does too).
            std::thread([p = mPanelApp]() { nanoseam::apps::forceStop(p); }).detach();
        }
        mPanelApp.clear();
        mPanelAppGen.fetch_add(1, std::memory_order_acq_rel);
        property_set("sys.gammaos.nano.panel_app", "");
        mPs3CatsStale = true;
        if (quickMenuOpen()) quickMenuRefresh();
        mDisplayDirty = true;
        return;
    }
    const int64_t t = uptimeMillis();
    if (mScreenStarts.load(std::memory_order_acquire) > 0) { mPanelAppWatchMs = t + 2500; return; }   // not started yet
    if (t - mPanelAppWatchMs < (mOverlayMode && !mOverlayShown ? 3000 : 1000)) return;   // lighter beside a game
    // InputDispatcher clears drop_input when a window gains focus on the screen keys go to: keep the
    // apps off the controller while Nano has it.
    // Not under a touch-only menu over a game (dualfocus48): the game keeps the controller then. Nor while a
    // game being closed saves on its Esc, which a shut gate would drop (EscGate).
    if ((!mOverlayMode || mOverlayShown) && !mDualTouchOnly &&
        !android::base::GetBoolProperty("sys.gammaos.nano.drop_input", false))
        mEscGate.take();
    bool expected = false;
    if (!mPanelPollBusy.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) return;
    mPanelAppWatchMs = t;
    char ss[PROPERTY_VALUE_MAX] = {};
    property_get("sys.screen.state", ss, "on");
    if (strcmp(ss, "on") != 0) {   // asleep its activities are paused: not seen as resumed
        mPanelPollBusy.store(false, std::memory_order_release);
        return;
    }
    const std::string pkg = mPanelApp;
    const uint32_t gen = mPanelAppGen.load(std::memory_order_acquire);
    NanoMenu* self = this;
    std::thread([self, pkg, gen]() {
        const std::string cmd =
            "D=$(dumpsys activity activities 2>/dev/null); "
            "echo \"$D\" | grep -F " + nanolaunch::shellQuote(":" + pkg + " ") + " | grep -q 'visible=true' && exit 0; "
            "echo \"$D\" | grep -E 'ResumedActivity|topResumedActivity|Resumed:' | grep -qF " +
            nanolaunch::shellQuote(" " + pkg + "/") + " && exit 0; "
            "exit 1";
        const int rc = system(cmd.c_str());
        if (self->mPanelAppGen.load(std::memory_order_acquire) == gen) {
            if (rc == 0) {
                self->mPanelAppGoneStreak.store(0, std::memory_order_release);
            } else if (self->mPanelAppGoneStreak.fetch_add(1, std::memory_order_acq_rel) + 1 >= 3) {
                self->mPanelAppGoneGen.store(gen, std::memory_order_release);   // that launch's app only
            }
        }
        self->mPanelPollBusy.store(false, std::memory_order_release);
    }).detach();
}

void NanoMenu::releaseSecondarySurfaces() {
    mPanelZonesLive = false;   // its touch zones go with its surfaces
    mTouchPanel.cancel();      // and a fling cut short: the next panel's list must not run on by itself
    if (mSecondaryEglSurfaces.empty() && mSecondaryWallpaperControls.empty()) return;
    eglMakeCurrent(mDisplay, mSurface, mSurface, mContext);
    for (EGLSurface es : mSecondaryEglSurfaces) eglDestroySurface(mDisplay, es);
    nanoseam::secondscreen::release();   // Linux: the second screen it lit goes off (CU-DUAL-9)
    mSecondaryEglSurfaces.clear();
    mSecondarySurfaces.clear();
    if (!mSecondaryWallpaperControls.empty()) {
        SurfaceComposerClient::Transaction t;
        for (const auto& sc : mSecondaryWallpaperControls) if (sc != nullptr) t.reparent(sc, nullptr);
        t.apply();
        mSecondaryWallpaperControls.clear();
    }
    mSecondaryDisplayTokens.clear();
    mSecondaryAppliedLayerStacks.clear();
    mSecondaryCreatedSize.clear();
    mSecondaryAppliedLssH.clear();
    mSecondarySeenSize = {0, 0};
    mNdsSecondaryShown = false;
    mPanelLayerHidden = false;
    mPanelRevealPending = false;
}

// The second screen's surface made again at its display's size (w x h): the UI comes back to the target's
// surface while the old one goes, the new surface is made at once, and the UI goes back onto it in the
// same call. Nothing in between (overlayTouchOnlyReconcile, at the top of the next loop) sees the second
// screen without a surface or the UI, so a touch-only Quick Menu stays touch-only and the game under it
// is not paused. Only when the UI did not go back (no surface could be made, or it belongs on the target)
// is the overlay's own layer, hidden for a UI that was on the second screen, shown again (as setDualPanel
// does); the surface's own failure leaves it empty, and dualPanelTick tries again each frame as before.
void NanoMenu::rebuildSecondarySurfaces(int w, int h) {
    ALOGI("NanoMenu: the second screen is %dx%d, its surface was %dx%d: made again", w, h,
          mSecondaryCreatedSize.empty() ? 0 : mSecondaryCreatedSize[0].first,
          mSecondaryCreatedSize.empty() ? 0 : mSecondaryCreatedSize[0].second);
    displayMoved();   // the surface is made again: not a stall
    uiToPanel(false);
    releaseSecondarySurfaces();
    setupSecondaryEglSurfaces();
    uiToPanel(panelUiWanted());
    if (mOverlayMode && mOverlayShown && !mUiOnPanel && !mMonitorLayerShown) mOverlayPendingShow = true;
    mDisplayDirty = true;
}

orienttoken::Inputs NanoMenu::orientInputsNow() {
    const auto prop = [](const char* key) {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get(key, v, "");
        return std::string(v);
    };
    orienttoken::Inputs in;
    in.orientMode = prop("persist.gammaos.nano.orient_mode");
    in.nanoSetting = prop("persist.gammaos.nano.orientation");
    in.launchedPkg = prop("sys.gammaos.nano.launched_pkg");
    in.appLaunched = property_get_bool("sys.gammaos.nano.app_launched", false);
    in.launchApp = prop("sys.gammaos.nano.launch_app");
    return in;
}

void NanoMenu::orientationTick() {
    // One-shot: seed auto-rotation from the persisted Screen Orientation - "auto" ->
    // sensor ON, any fixed orientation -> OFF (nano forces it via mapOrientationRequest,
    // which only engages when accelerometer_rotation is 0). The device may ship with a
    // different value. Home process only, guarded by a persist prop so it runs once and
    // never fights a later change. Detached thread that retries until the write takes
    // (the settings provider may not be ready on the first tick).
    if (!mOverlayMode &&
        !property_get_bool("persist.gammaos.nano.accel_seeded", false)) {
        property_set("persist.gammaos.nano.accel_seeded", "1");
        std::thread([]() {
            nanoThreadNormalPriority();
            char ob[PROPERTY_VALUE_MAX] = {};
            property_get("persist.gammaos.nano.orientation", ob, "landscape");
            const char want = (std::string(ob) == "auto") ? '1' : '0';
            for (int i = 0; i < 20; i++) {
                char cmd[96];
                snprintf(cmd, sizeof(cmd),
                         "settings put system accelerometer_rotation %c 2>/dev/null", want);
                (void)system(cmd);
                char b[32] = {};
                FILE* f = popen("settings get system accelerometer_rotation 2>/dev/null", "r");
                if (f) { if (fgets(b, sizeof(b), f)) {} pclose(f); }
                if (b[0] == want) break;
                usleep(500000);
            }
        }).detach();
    }

    // One-shot: clear a stale user_rotation left by the previous freeze-based control.
    // Mechanism A never writes user_rotation, but a device upgrading from the old build
    // can carry mUserRotation=270, which would leak into any "none"/UNSPECIFIED path (an
    // app that itself requests no orientation would inherit portrait). Reset to 0 once so
    // natural landscape is the baseline. Own guard prop so it runs once even on devices
    // that already seeded accel, and never fights a legitimate later rotation.
    if (!mOverlayMode &&
        !property_get_bool("persist.gammaos.nano.urot_reset", false)) {
        property_set("persist.gammaos.nano.urot_reset", "1");
        std::thread([]() {
            for (int i = 0; i < 20; i++) {
                (void)system("settings put system user_rotation 0 2>/dev/null");
                char b[32] = {};
                FILE* f = popen("settings get system user_rotation 2>/dev/null", "r");
                if (f) { if (fgets(b, sizeof(b), f)) {} pclose(f); }
                if (b[0] == '0') break;
                usleep(500000);
            }
        }).detach();
    }

    // Foreground context. nano is what the user sees when it holds the panel as
    // the DRM-direct home (drm_active) or when the overlay is raised over an app
    // (show_overlay). Otherwise an app owns the SurfaceFlinger display: resolve
    // the top resumed package (empty = nano SF home with no app). app_launched is
    // NOT used here - it is unreliable (stays 0/stale across the overlay handoff).
    const bool overlayShown = property_get_bool("sys.gammaos.nano.show_overlay", false);
    const bool drmActive    = property_get_bool("sys.gammaos.nano.drm_active", false);

    // Global force-orientation mode. When persist.gammaos.nano.orient_mode is a force_*
    // value, EVERY foreground app is forced to that orientation and cannot override it -
    // this sits ABOVE the per-app override and the honor-the-app "none" default. The nano
    // menu / overlay itself keeps following its own Screen Orientation (nanoSetting), an
    // independent axis (forcing the XMB home to portrait is the deferred DRM AHB item).
    // Note: an app that cannot render the forced orientation (e.g. a landscape-locked game
    // asked for portrait) will still black-screen - that is inherent to the app, not this.
    // The shared resolver (NanoOrientToken.h): rules 1-3 as they were, rule 4 now resolving a
    // ROM game's emulator package too, so the Quick Menu's row over a game turns it (parity
    // item 20, Q8). app_launched/launch_app name that game; launched_pkg an app.
    orienttoken::Inputs in = orientInputsNow();
    in.nanoInFront = overlayShown || drmActive;
    const std::string token = orienttoken::resolve(
        in, [this](const std::string& pkg) { return appOrientGet(pkg); });

    if (token != mLastOrientToken) {
        mLastOrientToken = token;
        property_set("sys.gammaos.nano.force_orientation", token.c_str());
        ALOGI("nano: force_orientation=%s (overlay=%d drm_active=%d)",
              token.c_str(), overlayShown ? 1 : 0, drmActive ? 1 : 0);
        // Screen Orientation is the single owner of accelerometer_rotation. Resolve it
        // from the RESOLVED token (not just the nano setting) so a per-app "auto"
        // override - which is applied via appOrientSet and bypasses the settings write
        // path - also enables the sensor, and any fixed/none token disables it so the
        // nano force engages. Only shell out when the bit actually changes ("settings
        // put" forks the settings CLI); token changes are infrequent (fg transitions).
        static int sLastAccel = -1;
        const int wantAccel = (token == "auto") ? 1 : 0;
        if (wantAccel != sLastAccel) {
            sLastAccel = wantAccel;
            std::thread([wantAccel]() {
                nanoThreadNormalPriority();
                char cmd[96];
                snprintf(cmd, sizeof(cmd),
                         "settings put system accelerometer_rotation %d 2>/dev/null", wantAccel);
                (void)system(cmd);
            }).detach();
        }
    }
}

} // namespace android
