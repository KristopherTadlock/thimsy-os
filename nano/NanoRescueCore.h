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
// After the menu's first frame is posted, it must be presented within this long, or the menu runs
// blind (SurfaceFlinger is stuck too): input still works, with the same fixed layout.
constexpr int64_t kPresentMs = 1000;
// How often tick() wants calling while something is watched.
constexpr int64_t kTickMs = 50;

class Clock {
public:
    virtual ~Clock() = default;
    virtual int64_t nowMs() = 0;   // CLOCK_MONOTONIC
};

// The menu's own SurfaceFlinger layer (opaque, full screen, above the overlay). Called from the loop
// that also reads the controller and watches the overlay, so no call may block: the device's is an
// AsyncSurface (NanoRescueAsyncSurface.h), whose SurfaceFlinger calls run on a thread of their own.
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
};

// What nano-rescue reads from the system each tick.
struct Inputs {
    bool showOverlay = false;   // sys.gammaos.nano.show_overlay
    int qsSummon = 0;           // sys.gammaos.nano.qs_summon
    nanofocus::FocusInputs focus;
    int nativePid = 0;          // the drastic-nano process (with focus.drasticSession)
    bool screenOn = true;
    bool setupActive = false;
    bool forced = false;        // persist.gammaos.nano.rescue.always
    bool overlayAlive = true;
    int64_t functionHeldMs = 0;
    bool summonDuringHold = false;
    bool systemStuck = false;
    std::string gameName, romPath, appLabel;   // for the Close dialog's name
};

class Env {
public:
    virtual ~Env() = default;
    virtual Inputs read() = 0;
    virtual nanorescue::Snapshot heartbeat() = 0;
    // Whether the app the Close dialog is for still runs.
    virtual bool targetAlive(const nanofocus::Focus& f, int nativePid) = 0;
};

// How a call to system_server ended. TimedOut: no answer (stuck, restarting, or the call failed on the
// way), and a suspend may still land later. Refused: an explicit no (the app may not be closed, the
// caller may not ask): final, nothing else is tried.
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
    virtual void clearSummon() = 0;               // show_overlay=0, qs_summon=0
    virtual void log(const std::string& line) = 0;
};

// The menu's text: English keys to the user's language (NanoI18n on the device).
using Translate = std::function<std::string(const char*)>;

// Replaces the first %s (or %1$s) in fmt with arg.
std::string format1(const std::string& fmt, const std::string& arg);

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
    // A Close sent and the overlay not back yet.
    bool watchingRecovery() const { return mRecoverUntilMs != 0; }

private:
    void open(nanostall::Verdict why, const Inputs& in);
    void close(bool resumeApp);
    void doClose();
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
    int64_t mPostedMs = 0;
    int64_t mOpenedMs = 0;
    uint64_t mPresentedAtPost = 0;
    int64_t mRecoverUntilMs = 0;
    uint64_t mRecoverFrame = 0, mRecoverProgress = 0;
    uint32_t mRecoverPid = 0;

    nanoraster::Layout mLayout;
    nanoraster::MenuTexts mTexts;
    nanoraster::DialogLayout mDialog;
    nanoraster::DialogTexts mDialogTexts;
};

}  // namespace nanorescuecore
}  // namespace android
