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

// nano-rescue's logic (PLAN.md section 4): when the overlay's GPU work is stuck (NanoGpuStall.h), or
// the CPU Quick Menu setting is on, it shows the Quick Menu drawn with the CPU (NanoCpuRaster.h,
// NanoRescueMenu.h) and gets past the stuck app: it freezes the app, and Close (after Yes) kills it,
// through system_server or, when that does not answer, directly.
//
// Everything outside the process is behind the interfaces below, so the same code runs in
// rescue/nano_rescue.cpp (SurfaceFlinger, evdev, binder, properties, FreeType) and in the host
// end-to-end test (NanoRescue_e2e_test.cpp: a fake overlay stuck in a "GPU call").
#pragma once

#include <stdint.h>

#include <functional>
#include <string>
#include <vector>

#include "NanoConfirm.h"
#include "NanoCpuRaster.h"
#include "NanoFocus.h"
#include "NanoGpuStall.h"
#include "NanoRescueMenu.h"
#include "NanoRescueShm.h"

namespace android {
namespace nanorescuecore {

// After a Close, the overlay must come back within this long, or it is restarted.
constexpr int64_t kRecoverMs = 5000;
// And a restarted one this long to be up, before a menu is opened over it again.
constexpr int64_t kRestartMs = 10000;
// After the menu's first frame is posted, it must be presented within this long, or the menu runs
// blind (SurfaceFlinger is stuck too): input still works, with the same fixed layout.
constexpr int64_t kPresentMs = 1000;
// How long after the overlay's process ended the app is suspended again (system_server resumed it for
// the overlay's death by then).
constexpr int64_t kOverlayGoneMs = 500;
// How often tick() wants calling while something is watched, and the rest of the time.
constexpr int64_t kTickMs = 50;
constexpr int64_t kIdleTickMs = 1000;

// When a loop calls tick(). nano-rescue's wakes for every controller event, and a stick moved in a
// game sends hundreds a second: those wakes only read the event, and the system is looked at on time.
class Pace {
public:
    // How long to wait for an event at most.
    int waitMs(int64_t nowMs, bool watching) const {
        const int64_t every = watching ? kTickMs : kIdleTickMs;
        const int64_t left = mLastMs + every - nowMs;
        return (int)(left < 0 ? 0 : left > every ? every : left);
    }
    // Whether to call tick() now. asked: something it reads changed (a property, a key, the hold).
    bool due(int64_t nowMs, bool watching, bool asked) {
        if (!asked && nowMs - mLastMs < (watching ? kTickMs : kIdleTickMs)) return false;
        mLastMs = nowMs;
        return true;
    }

private:
    int64_t mLastMs = -kIdleTickMs;
};

class Clock {
public:
    virtual ~Clock() = default;
    virtual int64_t nowMs() = 0;   // CLOCK_MONOTONIC
};

// The menu's own SurfaceFlinger layer (opaque, full screen, above everything, the overlay included, on
// the screen that shows now). Called from the loop that also reads the controller and watches the
// overlay, so no call may block: the device's is an AsyncSurface (NanoRescueAsyncSurface.h), whose
// SurfaceFlinger calls run on a thread of their own.
class Surface {
public:
    virtual ~Surface() = default;
    // The buffer to paint for the next frame, the whole of it (what is not repainted keeps the last
    // frame's pixels). false: nothing to paint into.
    virtual bool lock(nanoraster::Canvas* out, const std::vector<nanoraster::Rect>& dirtyLogical) = 0;
    virtual void post() = 0;
    virtual void show(bool on) = 0;
    // Frames that reached the screen so far (present fences signalled).
    virtual uint64_t presentedFrames() = 0;
    // The logical size the menu is laid out for (after the panel's rotation).
    virtual void logicalSize(int* lw, int* lh) = 0;
    // How many times the displays were seen to change (a monitor in or out, a screen switched off or
    // on). A change is a display change for the stall detector, and while the menu is up it is laid
    // out and painted again (the layer may be a new one).
    virtual uint64_t displayChanges() = 0;
    // How many times the layer was set up again with no display changing (it followed the overlay's
    // UI to the panel in dual screen, or a rotation): laid out and painted again while the menu is up,
    // but no display change for the stall detector (each dual screen raise and hide moves it).
    virtual uint64_t layerMoves() { return 0; }
};

// What nano-rescue reads from the system each tick.
struct Inputs {
    bool showOverlay = false;   // sys.gammaos.nano.show_overlay
    int qsSummon = 0;           // sys.gammaos.nano.qs_summon
    nanofocus::FocusInputs focus;
    int nativePid = 0;          // the native game process (with focus.nativeSession)
    bool screenOn = true;
    bool setupActive = false;
    bool forced = false;        // persist.gammaos.nano.rescue.always
    bool overlayAlive = true;
    int64_t functionHeldMs = 0;
    bool summonDuringHold = false;
    bool systemStuck = false;
    bool appLaunched = false;   // sys.gammaos.nano.app_launched
    bool fgPublished = false;   // sys.gammaos.gamepad.fg_pkg exists (system_server has published it)
    // Nano's home is the overlay (persist.gammaos.nano.overlay or overlay_home, and the overlay has run):
    // with no app left, the overlay up as the home is what shows.
    bool overlayHome = false;
    std::string gameName, romPath, appLabel;   // for the Close dialog's name
};

class Env {
public:
    virtual ~Env() = default;
    virtual Inputs read() = 0;
    virtual nanorescue::Snapshot heartbeat() = 0;
    // Whether the app the Close dialog is for still runs.
    virtual bool targetAlive(const nanofocus::Focus& f, int nativePid) = 0;
    // Whether the overlay that wrote the heartbeat (its pid) still runs. The heartbeat outlives it: an
    // overlay that ends without a hide (a hand-off, a stop, a crash) leaves its
    // last state there.
    virtual bool overlayRunning(const nanorescue::Snapshot& hb) = 0;
};

// How a call to system_server ended. TimedOut: no answer (stuck, restarting, or the call failed on the
// way), and a suspend may still land later. Refused: an explicit no (the app may not be closed, the
// caller may not ask): final, nothing else is tried. Failed, for a suspend: nothing was frozen (the
// app was busy); it is asked again.
enum class CallResult { Ok, Failed, TimedOut, Refused };

class Actions {
public:
    virtual ~Actions() = default;
    // system_server's thimsy_app_control (bounded waits); a native pid is frozen by cgroup.
    virtual CallResult suspend(const nanofocus::Focus& f, int nativePid) = 0;
    virtual CallResult resume(const nanofocus::Focus& f, int nativePid) = 0;
    virtual CallResult terminate(const nanofocus::Focus& f, int nativePid) = 0;
    // When system_server does not answer a close (never when it refused): SIGKILL the package's own
    // processes (NanoRescueProcs.h: not another package sharing its uid) or the native pid. Whether
    // a process was killed.
    virtual bool killDirect(const nanofocus::Focus& f, int nativePid) = 0;
    // Thaw without system_server: the binder freeze and cgroup.freeze of the package's processes, then
    // its resume sent again until system_server answers, so its freezer state follows.
    virtual void thawDirect(const nanofocus::Focus& f, int nativePid) = 0;
    virtual void power(bool reboot) = 0;          // sys.powerctl through init
    virtual void restartOverlay() = 0;            // ctl.restart gammaos-nano-overlay
    virtual void setDropInput(bool on) = 0;       // sys.gammaos.nano.drop_input
    virtual void setRescueActive(bool on) = 0;    // sys.gammaos.nano.rescue_active
    // qs_summon=0, and show_overlay=0 with overlayToo (not while the overlay is up as Nano's home:
    // that would lower the home onto nothing).
    virtual void clearSummon(bool overlayToo) = 0;
    // qs_summon=0, overlay_wallpaper=1, show_overlay=1: the overlay rises as Nano's home once
    // rescue_active clears (no app left to return to).
    virtual void raiseHome() = 0;
    virtual void log(const std::string& line) = 0;
};

// The menu's text: English keys to the user's language (NanoI18n on the device).
using Translate = std::function<std::string(const char*)>;

// Replaces the first %s (or %1$s) in fmt with arg.
std::string format1(const std::string& fmt, const std::string& arg);

// The lines of a dialog's body: fmt with name in it, wrapped to maxW. When that takes more than
// kDialogBodyLines, the name is shortened with "...", never the sentence: it says that unsaved
// progress is lost. A sentence too long for that by itself (Power Off at 720x720, 24 characters a line)
// gets up to kDialogBodyLinesMost: a dialog of that many fits every screen.
constexpr int kDialogBodyLines = 3;
constexpr int kDialogBodyLinesMost = 5;
std::vector<std::string> dialogBody(nanoraster::TextRasterizer& text, const std::string& fmt,
                                    const std::string& name, int maxW, int pxHeight);

class Core {
public:
    Core(Clock& clock, Surface& surface, Env& env, Actions& actions, nanoraster::TextRasterizer& text,
         Translate tr);

    // Reads the system, watches the overlay, opens the menu when it must. Call every kTickMs while
    // wantsTick(), and whenever a watched property changes.
    void tick();
    bool wantsTick() const;

    // One controller key, while the menu is up (ignored otherwise).
    void key(nanoconfirm::Key k);

    bool shown() const { return mShown; }
    // When the menu last opened (the clock's ms): a key that happened before it (an event read late)
    // is not for it.
    int64_t openedAtMs() const { return mOpenedMs; }
    bool blind() const { return mBlind; }
    const nanorescuemenu::Menu& menu() const { return mMenu; }
    const nanoraster::Layout& layout() const { return mLayout; }
    const nanoraster::DialogLayout& dialogLayout() const { return mDialog; }
    nanostall::Verdict reason() const { return mMenu.context().reason; }
    // A Close sent, or Resume pressed over a home that crashed, and the overlay not back yet.
    bool watchingRecovery() const { return mRecoverUntilMs != 0; }

private:
    void open(nanostall::Verdict why, const Inputs& in);
    void suspendApp();
    void followOverlay(int64_t now, const Inputs& in, const nanorescue::Snapshot& hb);
    void followDisplays(int64_t now, const Inputs& in, const nanorescue::Snapshot& hb);
    void close(bool resumeApp);
    void doClose();
    bool upAsHome(const Inputs& in, const nanorescue::Snapshot& hb);
    bool appToReturnTo(const Inputs& in) const;
    void layoutAndTexts();
    void paint(bool full, int prevSel);
    void paintDialog();
    std::string t(const char* key) const { return mTr ? mTr(key) : std::string(key); }

    Clock& mClock;
    Surface& mSurface;
    Env& mEnv;
    Actions& mActions;
    nanoraster::TextRasterizer& mText;
    Translate mTr;

    nanostall::Detector mDetector;
    nanorescuemenu::Menu mMenu;
    bool mShown = false;
    bool mBlind = false;
    bool mLastShow = false;
    int mNativePid = 0;
    bool mSuspended = false;   // the app may be frozen (a suspend took, or had no answer)
    int mSuspendTry = 0;            // suspends that froze nothing since the menu opened
    int64_t mSuspendAgainMs = 0;    // when to ask again (0: not)
    uint32_t mOverlayPid = 0;       // the overlay's process while the menu is up (0: none runs)
    bool mOverHome = false;    // opened while the overlay was up as Nano's home
    nanofocus::Focus mGone;    // the app the menu was for, found not running (at the open, or since)
    int64_t mPostedMs = 0;
    int64_t mOpenedMs = 0;
    uint64_t mPresentedAtPost = 0;
    int64_t mRecoverUntilMs = 0;
    uint64_t mRecoverFrame = 0, mRecoverProgress = 0;
    uint32_t mRecoverPid = 0;
    bool mRestartSent = false;   // the overlay was restarted (by init too), its new process is waited for
    bool mLetComeBack = false;   // the overlay is not judged until it is back or the user summons
    // Display changes (NanoGpuStall.h): the newest mark, the surface's count seen, the screen's state.
    int64_t mDisplayChangeMs = 0;
    uint64_t mDisplayChangesSeen = 0;
    uint64_t mLayerMovesSeen = 0;
    bool mScreenKnown = false, mLastScreenOn = true;

    nanoraster::Layout mLayout;
    nanoraster::MenuTexts mTexts;
    nanoraster::DialogLayout mDialog;
    nanoraster::DialogTexts mDialogTexts;
};

}  // namespace nanorescuecore
}  // namespace android
