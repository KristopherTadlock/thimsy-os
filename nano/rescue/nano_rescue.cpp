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

// nano-rescue: the CPU Quick Menu (thimsy-os PLAN.md section 4). A small resident process with no
// EGL or GLES at all: it watches the overlay's heartbeat (/dev/nano/overlay_hb), and when a summon
// gets no frame, a GPU call hangs, the overlay is dead or cannot draw, or System Settings > CPU Quick
// Menu is on, it shows the Quick Menu drawn by the CPU on its own SurfaceFlinger layer, freezes the
// app with focus, and closes it on request (through system_server, or directly when that does not
// answer). The logic is NanoRescueCore (host-tested); this file is its device side:
//
//   - Surface: an opaque full-screen RGBX layer above the overlay, drawn with Surface::lock (CPU
//     buffers: gralloc and the composer never need the GPU for it). Frame timestamps tell whether a
//     frame reached the screen (blind mode when SurfaceFlinger is stuck too). Every SurfaceFlinger
//     call runs on AsyncSurface's render thread (NanoRescueAsyncSurface.h), never on the loop that
//     reads the controller and closes the app: a dequeue or post that never returns stops only the
//     picture.
//   - Env: system properties, the heartbeat, /proc.
//   - Input: every evdev device, unswapped to the buttons' prints (NanoAbxy.h), decoded by
//     NanoRescueInput.h; the function button's hold with a ping of system_server.
//   - Actions: thimsy_app_control (NanoAppSuspendClient.h, bounded waits), SIGKILL of the package's
//     own processes (NanoRescueProcs.h) only when a close gets no answer, init's sys.powerctl and
//     ctl.restart.
//   - Text: FreeType from the XMB and system fonts, loaded into locked memory at start-up, with
//     Nano's translations (NanoRescueText.h, shared with thimsy-rescue); the built-in
//     bitmap font when that fails.
//
// It runs SCHED_FIFO with all its memory locked, so a stalled, swapping system cannot starve it.

#define LOG_TAG "nano-rescue"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <condition_variable>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#define _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_
#include <sys/_system_properties.h>

#include <android-base/properties.h>
#include <binder/IPCThreadState.h>
#include <binder/ProcessState.h>
#include <cutils/properties.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <gui/SurfaceControl.h>
#include <ui/DisplayMode.h>
#include <ui/DisplayState.h>
#include <utils/Log.h>

#include "NanoAbxy.h"
#include "NanoAppSuspendClient.h"
#include "NanoDeviceKeys.h"
#include "NanoDisplayTargetSf.h"
#include "NanoFirstPad.h"
#include "NanoOtaRules.h"
#include "NanoPadMerge.h"
#include "NanoRescueAsyncSurface.h"
#include "NanoRescueCore.h"
#include "NanoRescueInput.h"
#include "NanoRescueProcs.h"
#include "NanoRescueShm.h"
#include "NanoRescueText.h"

using namespace android;
using android::base::GetProperty;

namespace {

// The folders of the text's fonts: Nano's own and the system's (NanoRescueText.h FontDirs).
const nanorescuetext::FontDirs kFontDirs = {"/system/etc/nano_xmb/fonts", "/system/fonts"};

int64_t monoMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool propBool(const char* key) { return property_get_bool(key, false); }
void setProp(const char* key, const char* value) {
    if (property_set(key, value) != 0) ALOGW("setprop %s %s failed", key, value);
}

// ---- Surface --------------------------------------------------------------------------------------

// SurfaceFlinger died: the layer and the connection are gone with it and the CPU Quick Menu could never
// show again, so this process ends, as Nano's own does (NanoMenu::binderDied), and init starts it anew.
class ComposerDeath : public IBinder::DeathRecipient {
public:
    void binderDied(const wp<IBinder>&) override {
        ALOGW("SurfaceFlinger died: starting again");
        _exit(1);
    }
};

// The layer's SurfaceFlinger side. Every call here may block when the display is stuck, so only
// AsyncSurface's render thread makes them, the connection and the first layer included.
class SfBackend : public nanorescuecore::SurfaceBackend {
public:
    // The connection to SurfaceFlinger, waited for. The layer is set up at the first look (follow).
    void connect() {
        for (;;) {
            mClient = sp<SurfaceComposerClient>::make();
            if (mClient->initCheck() == NO_ERROR && mClient->linkToComposerDeath(mDeath) == NO_ERROR) return;
            ALOGE("surface: no SurfaceFlinger");
            sleep(2);
        }
    }

    nanorescuecore::Geometry geometry() const { return nanorescuecore::Geometry{mW, mH, mRot}; }

    // The screen that shows now (nanodisplay::rescuePlace): AsyncSurface looks every second while
    // hidden, four times a second while shown, and as the layer shows. A monitor that took
    // the main screen, or a panel switched off, moves the layer, shown at once when the menu is up.
    // In dual screen, the panel beside the monitor while Nano's own UI is up there.
    nanorescuecore::DisplayCheck follow(bool shown) override {
        nanorescuecore::DisplayCheck r;
        const std::vector<PhysicalDisplayId> ids = SurfaceComposerClient::getPhysicalDisplayIds();
        const std::vector<nanodisplay::Display> displays = nanodisplay::sfDisplays(ids);
        const std::string sig = signature(displays);
        r.changed = !mSignature.empty() && sig != mSignature;
        mSignature = sig;
        const nanodisplay::Choice choice = nanodisplay::sfChoose(displays);
        const nanodisplay::LayerPlace place =
                nanodisplay::rescuePlace(displays, choice, mControl != nullptr, mLayerStack, overlayUiOnPanel());
        if (place.keep || place.display < 0 || place.display >= (int)ids.size()) return r;
        const sp<IBinder> token = SurfaceComposerClient::getPhysicalDisplayToken(ids[place.display]);
        ui::DisplayState st;
        ui::DisplayMode mode;
        if (token == nullptr || SurfaceComposerClient::getDisplayState(token, &st) != NO_ERROR ||
            SurfaceComposerClient::getActiveDisplayMode(token, &mode) != NO_ERROR)
            return r;
        int w = 0, h = 0;
        logicalSize(st, mode, &w, &h);
        const int rot = rotation(st.orientation);
        if (mControl != nullptr && place.layerStack == mLayerStack && w == mW && h == mH && rot == mRot) return r;
        if (mControl != nullptr) ALOGI("surface: the display changed: setting the layer up again");
        if (!configure(w, h, rot, place.layerStack, shown)) return r;
        r.moved = true;
        r.g = geometry();
        return r;
    }

    // The whole buffer: the render thread copies the loop's whole frame into it.
    bool lock(nanoraster::Canvas* out) override {
        if (mSurface == nullptr) return false;
        ARect dirty{0, 0, mW, mH};
        mPending = mSurface->getNextFrameNumber();
        ANativeWindow_Buffer buf{};
        if (mSurface->lock(&buf, &dirty) != NO_ERROR) {
            ALOGW("surface: lock failed");
            return false;
        }
        out->px = static_cast<nanoraster::Pixel*>(buf.bits);
        out->w = buf.width;
        out->h = buf.height;
        out->stride = buf.stride;
        out->rot = mRot;
        return true;
    }

    void post() override {
        if (mSurface == nullptr) return;
        mSurface->unlockAndPost();
        mPosted.push_back(mPending);
        if (mPosted.size() > 8) mPosted.erase(mPosted.begin());
    }

    void show(bool on) override {
        if (mControl == nullptr) return;
        SurfaceComposerClient::Transaction t;
        if (on) t.show(mControl);
        else t.hide(mControl);
        t.apply();
    }

    uint64_t presentedFrames() override {
        if (mSurface == nullptr) return mPresented;
        for (auto it = mPosted.begin(); it != mPosted.end();) {
            nsecs_t latch = 0;
            if (mSurface->getFrameTimestamps(*it, nullptr, nullptr, &latch, nullptr, nullptr, nullptr, nullptr,
                                             nullptr, nullptr) == NO_ERROR &&
                latch > 0) {
                mPresented++;
                it = mPosted.erase(it);
            } else {
                ++it;
            }
        }
        return mPresented;
    }

private:
    // The layer is an ordinary one in the layer stack's own (logical) space, upright like an app's:
    // SurfaceFlinger turns the whole output for the panel's mount and the display's rotation. The
    // first version drew the menu turned by that mount as well (and asked for the display's inverse
    // transform), which this composer does not honour: the menu came out turned 90 degrees on the Cube
    // (panel mount ORIENTATION_90). persist.gammaos.nano.rescue.rotate still turns it, for a panel
    // that needs it (PLAN.md section 9).
    int rotation(ui::Rotation) const {
        const int extra = property_get_int32("persist.gammaos.nano.rescue.rotate", 0);
        return nanoraster::canvasRotation(extra, 0);
    }

    // The layer's size: the layer stack's logical size (what apps draw at), else the active mode's.
    static void logicalSize(const ui::DisplayState& st, const ui::DisplayMode& mode, int* w, int* h) {
        *w = st.layerStackSpaceRect.width > 0 ? (int)st.layerStackSpaceRect.width : (int)mode.resolution.width;
        *h = st.layerStackSpaceRect.height > 0 ? (int)st.layerStackSpaceRect.height : (int)mode.resolution.height;
    }

    // The overlay is up with its UI on the panel beside the monitor (its heartbeat, mapped here for
    // this thread, and its pid alive: an overlay that died says nothing).
    bool overlayUiOnPanel() {
        if (mHb == nullptr) {
            const int64_t now = monoMs();
            if (now - mLastMapMs < 1000) return false;
            mLastMapMs = now;
            mHb = nanorescue::map(nanorescue::kHeartbeatPath, false);
            if (mHb == nullptr) return false;
        }
        const nanorescue::Snapshot s = nanorescue::read(*mHb);
        return nanorescue::uiOnPanel(s) && s.pid > 1 && kill((pid_t)s.pid, 0) == 0;
    }

    // The displays as follow() compares them: which there are, which layer stack each shows.
    static std::string signature(const std::vector<nanodisplay::Display>& displays) {
        std::string s;
        for (const nanodisplay::Display& d : displays) {
            s += std::to_string(d.id) + ":" + (d.hasLayerStack ? std::to_string(d.layerStack) : std::string("-")) +
                 (d.ghost ? "g" : d.internal ? "p" : "m") + ";";
        }
        return s;
    }

    // A new layer for the screen, its buffers allocated and filled dark before it takes the old one's
    // place in one transaction: a menu that is up never leaves the screen while it moves.
    bool configure(int w, int h, int rot, uint32_t layerStack, bool shown) {
        sp<SurfaceControl> control = mClient->createSurface(String8("GammaOSNanoRescue"), w, h, PIXEL_FORMAT_RGBX_8888,
                                                            ISurfaceComposerClient::eOpaque |
                                                                    ISurfaceComposerClient::eHidden);
        if (control == nullptr || !control->isValid()) {
            ALOGE("surface: createSurface failed");
            return false;
        }
        {
            SurfaceComposerClient::Transaction t;
            // The top: above the overlay (0x7FFFFFF0), every app, the system UI and Nano's own layers.
            t.setLayer(control, 0x7FFFFFFF);
            t.setLayerStack(control, ui::LayerStack::fromValue(layerStack));
            t.hide(control);
            t.apply(true);
        }
        const sp<SurfaceControl> old = mControl;
        mControl = control;
        mSurface = mControl->getSurface();
        mSurface->enableFrameTimestamps(true);
        mPosted.clear();
        mW = w;
        mH = h;
        mRot = rot;
        mLayerStack = layerStack;
        ALOGI("surface: %dx%d, layer stack %u, drawn at %d degrees%s", w, h, mLayerStack, mRot, shown ? ", shown" : "");
        // Every buffer of the queue allocated now (dark).
        for (int i = 0; i < 3; i++) {
            nanoraster::Canvas c;
            if (!lock(&c)) break;
            nanoraster::fill(c, nanoraster::Rect{0, 0, c.lw(), c.lh()}, nanoraster::Theme().background);
            post();
        }
        SurfaceComposerClient::Transaction t;
        if (shown) t.show(mControl);
        if (old != nullptr) t.reparent(old, nullptr);
        t.apply();
        return true;
    }

    const sp<ComposerDeath> mDeath = sp<ComposerDeath>::make();
    sp<SurfaceComposerClient> mClient;
    sp<SurfaceControl> mControl;
    sp<android::Surface> mSurface;
    int mW = 0, mH = 0, mRot = 0;
    uint32_t mLayerStack = 0;
    std::string mSignature;
    nanorescue::OverlayHeartbeat* mHb = nullptr;
    int64_t mLastMapMs = 0;
    uint64_t mPending = 0;
    std::vector<uint64_t> mPosted;
    uint64_t mPresented = 0;
};

// ---- Processes ------------------------------------------------------------------------------------

// What tells one state of a file from the next, taken before the file is read. No file: all zero.
struct FileStamp {
    ino_t ino = 0;
    off_t size = 0;
    int64_t mtimeNs = 0;
    static FileStamp of(const char* path) {
        FileStamp s;
        struct stat st{};
        if (stat(path, &st) == 0) {
            s.ino = st.st_ino;
            s.size = st.st_size;
            s.mtimeNs = (int64_t)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
        }
        return s;
    }
    bool operator==(const FileStamp& o) const { return ino == o.ino && size == o.size && mtimeNs == o.mtimeNs; }
    bool operator!=(const FileStamp& o) const { return !(*this == o); }
};

std::string readWhole(const char* path) {
    std::ifstream in(path);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// /data/system/packages.list (uids, and which are shared), read again when it changes.
class Packages {
public:
    const nanoprocs::PackageList& list() {
        const FileStamp now = FileStamp::of(kPath);
        if (now != mStamp) {
            const std::string text = readWhole(kPath);
            // Not readable: the last list stands, and the next look reads again.
            if (!text.empty()) {
                mList.parse(text);
                mStamp = now;
            }
        }
        return mList;
    }
    int uidOf(const std::string& pkg) { return list().uidOf(pkg); }

private:
    static constexpr const char* kPath = "/data/system/packages.list";
    FileStamp mStamp;
    nanoprocs::PackageList mList;
};

// The pids that are pkg's (NanoRescueProcs.h): every process of its uid, or on a uid other packages
// share, only those named for it. Never a system uid.
std::vector<int> pidsOfPackage(Packages& packages, const std::string& pkg) {
    std::vector<int> out;
    const nanoprocs::PackageList& list = packages.list();
    const int uid = list.uidOf(pkg);
    if (uid < nanoprocs::kFirstApplicationUid) return out;
    const bool shared = list.shared(uid);
    DIR* d = opendir("/proc");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        const int pid = atoi(e->d_name);
        if (pid <= 1 || pid == getpid()) continue;
        struct stat st{};
        const std::string p = std::string("/proc/") + e->d_name;
        if (stat(p.c_str(), &st) != 0 || (int)st.st_uid != uid) continue;
        std::string name;
        if (shared) name = nanoprocs::processName(readWhole((p + "/cmdline").c_str()));
        if (nanoprocs::processOfPackage((int)st.st_uid, name, pkg, uid, shared)) out.push_back(pid);
    }
    closedir(d);
    return out;
}

// ---- Env ------------------------------------------------------------------------------------------

// What the loop tells the ping thread about the function button, and hears back.
struct InputState {
    std::mutex m;
    std::condition_variable longHold;   // functionHeldMs reached kPingFromMs
    int64_t functionHeldMs = 0;
    bool summonDuringHold = false;
    std::atomic<bool> systemStuck{false};
};

class DeviceEnv : public nanorescuecore::Env {
public:
    DeviceEnv(InputState& input, Packages& packages) : mInput(input), mPackages(packages) {}

    nanorescuecore::Inputs read() override {
        nanorescuecore::Inputs in;
        in.showOverlay = propBool("sys.gammaos.nano.show_overlay");
        in.qsSummon = property_get_int32("sys.gammaos.nano.qs_summon", 0);
        in.focus.fgPkg = GetProperty("sys.gammaos.gamepad.fg_pkg", "");
        in.focus.coldBootHome = GetProperty("init.svc.gammaos-nano", "") == "running";
        in.focus.launchedPkg = GetProperty("sys.gammaos.nano.launched_pkg", "");
        in.romPath = launchedRom(&in.focus.romLaunch);
        if (in.focus.romLaunch) in.focus.romHostPkg = GetProperty("sys.gammaos.nano.launch_app", "");
        // fg_pkg not published yet: the app Nano launched. Published and empty: no app in front.
        in.fgPublished = __system_property_find("sys.gammaos.gamepad.fg_pkg") != nullptr;
        in.appLaunched = propBool("sys.gammaos.nano.app_launched");
        in.focus.appLaunched = in.appLaunched;
        in.focus.leftPkg = GetProperty("sys.gammaos.nano.left_pkg", "");
        in.focus.fgGone = nanofocus::fgGone(__system_property_find("sys.gammaos.gamepad.fg_live") != nullptr,
                                            GetProperty("sys.gammaos.gamepad.fg_live", ""),
                                            [](int pid) { return pid > 1 && kill(pid, 0) == 0; });
        in.focus.fgPkg = nanofocus::frontPkg(in.focus.fgPkg, in.fgPublished, in.appLaunched,
                                             GetProperty("sys.gammaos.nano.launch_app", ""));
        in.screenOn = !propBool("sys.gammaos.nano.screenoff");
        // Neither over the first-boot setup nor over the system update's own screens: the overlay is
        // not running then on purpose (main.cpp), nor just after them, and would count as dead.
        const bool flasher = nanoota::flasherHasScreen(GetProperty("init.svc.gammaos-ota", ""),
                                                       propBool("sys.gammaos.ota.staged"));
        in.setupActive = mFlasherScreen.overlayAway(flasher, monoMs()) || propBool("sys.gammaos.nano.setup_active");
        in.forced = propBool("persist.gammaos.nano.rescue.always");
        in.overlayAlive = overlayAlive();
        // RootWindowContainer.nanoOverlayHomeActive, once the overlay has run.
        in.overlayHome = (propBool("persist.gammaos.nano.overlay") || propBool("persist.gammaos.nano.overlay_home")) &&
                         propBool("sys.gammaos.nano.overlay_ran");
        {
            std::lock_guard<std::mutex> lk(mInput.m);
            in.functionHeldMs = mInput.functionHeldMs;
            in.summonDuringHold = mInput.summonDuringHold;
        }
        in.systemStuck = mInput.systemStuck.load();
        // With no heartbeat to read (the overlay never ran, or cannot share it), a summon cannot be
        // judged: only the setting, a dead overlay and the hold are acted on.
        if (!heartbeatOk() && !in.forced && in.overlayAlive) in.showOverlay = false;
        return in;
    }

    nanorescue::Snapshot heartbeat() override {
        if (mHb == nullptr) {
            const int64_t now = monoMs();
            if (now - mLastMapMs >= 1000) {
                mLastMapMs = now;
                mHb = nanorescue::map(nanorescue::kHeartbeatPath, false);
                if (mHb) ALOGI("heartbeat mapped");
            }
        }
        return mHb ? nanorescue::read(*mHb) : nanorescue::Snapshot();
    }

    bool targetAlive(const nanofocus::Focus& f, int /*nativePid*/) override {
        const int64_t now = monoMs();
        if (now - mAliveCheckMs < 500 && f.pkg == mAlivePkg) return mAlive;
        mAliveCheckMs = now;
        mAlivePkg = f.pkg;
        mAlive = nanoprocs::countsAsRunning(mPackages.uidOf(f.pkg), !pidsOfPackage(mPackages, f.pkg).empty());
        return mAlive;
    }

    // The heartbeat's writer still runs: init has the overlay service running with that pid (a new
    // overlay process rewrites the heartbeat at start), and the pid is alive.
    bool overlayRunning(const nanorescue::Snapshot& hb) override {
        if (hb.pid <= 1 || GetProperty("init.svc.gammaos-nano-overlay", "") != "running") return false;
        const int svcPid = atoi(GetProperty("init.svc_debug_pid.gammaos-nano-overlay", "0").c_str());
        if (svcPid > 1 && (uint32_t)svcPid != hb.pid) return false;
        return kill((pid_t)hb.pid, 0) == 0;
    }

private:
    bool heartbeatOk() {
        const nanorescue::Snapshot s = heartbeat();
        return s.version == nanorescue::kVersion && s.pid != 0;
    }

    // The overlay should be running (Nano's DRM home has handed over to it) and is not.
    bool overlayAlive() {
        if (GetProperty("init.svc.gammaos-nano", "") == "running") return true;   // the DRM home has the screen
        if (!propBool("persist.gammaos.nano.overlay")) return true;
        if (!propBool("sys.gammaos.nano.overlay_ran") && !propBool("sys.gammaos.nano.app_launched")) return true;
        if (GetProperty("init.svc.gammaos-nano-overlay", "") != "running") return false;
        const int pid = atoi(GetProperty("init.svc_debug_pid.gammaos-nano-overlay", "0").c_str());
        return pid > 1 && kill(pid, 0) == 0;
    }

    // This launch's ROM (the overlay's overlayLaunchedRomPath). A path too long for a property is in a
    // file, read when it or the launch changes and not at every look, 20 times a second at the home.
    std::string launchedRom(bool* romLaunch) {
        std::string r = GetProperty("sys.gammaos.nano.launch_game", "");
        if (r.empty()) r = GetProperty("sys.gammaos.nano.launch_rom", "");
        if (r.empty()) {
            constexpr const char* kFile = "/data/system/nano_launch_game.txt";
            const std::string t = GetProperty("sys.gammaos.nano.launch_time", "");
            const FileStamp now = FileStamp::of(kFile);
            if (t != mLaunchTime || now != mLaunchStamp) {
                mLaunchTime = t;
                mLaunchStamp = now;
                mLaunchRom.clear();
                const std::string f = t.empty() ? std::string() : readWhole(kFile);
                if (f.size() > t.size() && f.compare(0, t.size() + 1, t + "\n") == 0) mLaunchRom = f.substr(t.size() + 1);
            }
            r = mLaunchRom;
        }
        while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
        *romLaunch = !r.empty();
        return r;
    }

    InputState& mInput;
    Packages& mPackages;
    nanoota::FlasherScreen mFlasherScreen;
    nanorescue::OverlayHeartbeat* mHb = nullptr;
    int64_t mLastMapMs = -1000000;
    int64_t mAliveCheckMs = -1000000;
    std::string mAlivePkg;
    bool mAlive = true;
    std::string mLaunchTime, mLaunchRom;   // launchedRom's file, as last read
    FileStamp mLaunchStamp;
};

// ---- Actions --------------------------------------------------------------------------------------

// The service's status for a suspend, resume or close, as the core sees it.
nanorescuecore::CallResult result(uint32_t code, int status) {
    using nanorescuecore::CallResult;
    switch (code) {
        case nanoappctl::kSuspend:
            if (status == nanoappctl::kOk || status == nanoappctl::kPartial) return CallResult::Ok;
            // No answer: the suspend may still land (the core sends Resume all the same).
            if (status == nanoappctl::kTimedOut || status == nanoappctl::kTransport) return CallResult::TimedOut;
            // kNotFrozen (the app's binder busy every try) froze nothing: a failure, the app runs and the
            // core asks again. Any other answer is a no that asking again does not change.
            return status == nanoappctl::kNotFrozen ? CallResult::Failed : CallResult::Refused;
        case nanoappctl::kResume:
            if (status == nanoappctl::kOk || status == nanoappctl::kNotRunning || status == nanoappctl::kSuperseded)
                return CallResult::Ok;
            return status == nanoappctl::kTimedOut || status == nanoappctl::kTransport || status == nanoappctl::kNoService
                           ? CallResult::TimedOut
                           : CallResult::Failed;
        default:   // kTerminate
            if (status == nanoappctl::kOk || status == nanoappctl::kNotRunning) return CallResult::Ok;
            // Only no answer lets the core kill another way; an explicit no (refused, denied, a later
            // request won) is final.
            return nanoappctl::closeFallbackAllowed(status) ? CallResult::TimedOut : CallResult::Refused;
    }
}

// The native pid the interface carries is the Linux stage's game's; on Android every game is a package.
class DeviceActions : public nanorescuecore::Actions {
public:
    explicit DeviceActions(Packages& packages) : mPackages(packages) {}

    nanorescuecore::CallResult suspend(const nanofocus::Focus& f, int /*nativePid*/) override {
        const int st = nanoappctl::call(nanoappctl::kSuspend, f.pkg, 300);
        ALOGI("suspend %s: %s", f.pkg.c_str(), nanoappctl::statusName(st));
        return result(nanoappctl::kSuspend, st);
    }

    nanorescuecore::CallResult resume(const nanofocus::Focus& f, int /*nativePid*/) override {
        const int st = nanoappctl::call(nanoappctl::kResume, f.pkg, 1000);
        ALOGI("resume %s: %s", f.pkg.c_str(), nanoappctl::statusName(st));
        return result(nanoappctl::kResume, st);
    }

    nanorescuecore::CallResult terminate(const nanofocus::Focus& f, int /*nativePid*/) override {
        const int st = nanoappctl::call(nanoappctl::kTerminate, f.pkg, nanoappctl::closeTimeoutMs(f.pkg, 1000));
        ALOGI("terminate %s: %s", f.pkg.c_str(), nanoappctl::statusName(st));
        return result(nanoappctl::kTerminate, st);
    }

    bool killDirect(const nanofocus::Focus& f, int /*nativePid*/) override {
        const std::vector<int> pids = pidsOfPackage(mPackages, f.pkg);
        size_t killed = 0;
        for (int pid : pids) killed += kill(pid, SIGKILL) == 0;   // a frozen cgroup still takes SIGKILL
        ALOGW("killed %zu of %zu process(es) of %s (uid %d) directly", killed, pids.size(), f.pkg.c_str(),
              mPackages.uidOf(f.pkg));
        return killed > 0;
    }

    // system_server's thaw done here, in its order: the binder freeze, then the cgroup. Then the
    // resume, made now, goes to system_server until it answers, so its freezer state (the frozen flag
    // and stickiness OomAdjuster honours) follows; a suspend made later wins over it.
    void thawDirect(const nanofocus::Focus& f, int /*nativePid*/) override {
        const int64_t at = nanoappctl::requestClockNs();
        const std::vector<int> pids = pidsOfPackage(mPackages, f.pkg);
        for (int pid : pids) {
            nanoappctl::unfreezeBinder(pid);
            nanoappctl::thawProcess(pid);
        }
        ALOGW("thawed %zu process(es) of %s directly", pids.size(), f.pkg.c_str());
        nanoappctl::resumeWhenAnswering(f.pkg, at);
    }

    void power(bool reboot) override {
        // Flycast writes the end of a save only as it ends (ThimsyCleanClose), and init kills it.
        for (const char* pkg : nanoappctl::kCleanClosePackages) {
            if (pidsOfPackage(mPackages, pkg).empty()) continue;
            setProp("sys.gammaos.nano.shutting_down", "1");
            setProp("sys.gammaos.nano.killing", "1");
            const int st = nanoappctl::call(nanoappctl::kTerminate, pkg, nanoappctl::closeTimeoutMs(pkg, 1000));
            ALOGI("closed %s before the power action: %s", pkg, nanoappctl::statusName(st));
        }
        // As nano-powerwatch: the display crash guard must not take it for a crash.
        setProp("sys.gammaos.power_hold", "1");
        setProp("sys.powerctl", reboot ? "reboot" : "shutdown");
    }

    void restartOverlay() override { setProp("ctl.restart", "gammaos-nano-overlay"); }
    void setDropInput(bool on) override {
        setProp("sys.gammaos.nano.drop_input", on ? "1" : "0");
        // Input given back to the app: a touch-only menu's holds go too (a wedged overlay left them).
        if (!on) {
            setProp("sys.gammaos.nano.touch_hold", "-1");
            setProp("sys.gammaos.nano.touch_only", "0");
        }
    }
    void setRescueActive(bool on) override { setProp("sys.gammaos.nano.rescue_active", on ? "1" : "0"); }
    void clearSummon(bool overlayToo) override {
        setProp("sys.gammaos.nano.qs_summon", "0");
        if (overlayToo) setProp("sys.gammaos.nano.show_overlay", "0");
    }
    // As RootWindowContainer.nanoRaiseOverlay: the wallpaper hint, then the raise. The overlay leaves
    // it pending while rescue_active is set and takes it once it clears.
    void raiseHome() override {
        setProp("sys.gammaos.nano.qs_summon", "0");
        setProp("sys.gammaos.nano.overlay_wallpaper", "1");
        setProp("sys.gammaos.nano.show_overlay", "1");
    }
    void log(const std::string& line) override { ALOGI("%s", line.c_str()); }

private:
    Packages& mPackages;
};

class MonoClock : public nanorescuecore::Clock {
public:
    int64_t nowMs() override { return monoMs(); }
};

// ---- Input ----------------------------------------------------------------------------------------

class Devices {
public:
    Devices(int epfd, nanorescueinput::Decoder& decoder) : mEp(epfd), mDecoder(decoder) {}

    void openAll() {
        DIR* d = opendir("/dev/input");
        if (!d) return;
        while (dirent* e = readdir(d)) {
            if (strncmp(e->d_name, "event", 5) == 0) open1(e->d_name);
        }
        closedir(d);
    }

    void watchHotplug() {
        mInotify = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
        if (mInotify < 0) return;
        inotify_add_watch(mInotify, "/dev/input", IN_CREATE | IN_DELETE);
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = mInotify;
        epoll_ctl(mEp, EPOLL_CTL_ADD, mInotify, &ev);
    }

    bool isInotify(int fd) const { return fd == mInotify; }

    // padmerge56 (player_slots_plan.md section 8.2): the CPU Quick Menu is player 1's.
    // Slots 2..16 are read and discarded; raw gamepad nodes too while a slot device exists.
    // With no slot device (Controller Enable off) every controller drives it (Q18); the function
    // button, and its hold that opens it, are player 1's then too (settleGuests).
    bool menuAllowed(int fd) {
        auto it = mPlayer.find(fd);
        const int player = it == mPlayer.end() ? nanoabxy::playerOfFd(fd) : it->second;
        if (it == mPlayer.end()) mPlayer[fd] = player;
        bool anySlot = false;   // only a raw pad's verdict depends on it
        if (player == -1)
            for (const auto& kv : mPlayer)
                if (kv.second >= 1) { anySlot = true; break; }
        return nanoabxy::menuEventAllowed(player, anySlot);
    }

    // Tells the decoder whose controllers are not player 1's (NanoFirstPad.h), again once a device came or
    // went or Merge Controllers was switched. Asked before a key.
    void settleGuests() {
        const int merge = padmerge::mergeOn([](const std::string& key) { return GetProperty(key, ""); }) ? 1 : 0;
        if (mSettledMerge == merge) return;
        mSettledMerge = merge;
        bool anySlot = false;
        for (const auto& kv : mPlayer) anySlot = anySlot || kv.second >= 1;
        if (!anySlot) {
            std::vector<nanofirstpad::Node> nodes;
            for (const auto& kv : mPlayer) nodes.push_back(nanofirstpad::readNode(kv.first, kv.second));
            mFirstPad.update(std::move(nodes), merge != 0);
        }
        for (const auto& kv : mPlayer) mDecoder.setGuest(kv.first, !anySlot && mFirstPad.guest(kv.first));
    }

    void hotplug() {
        alignas(inotify_event) char buf[4096];
        for (;;) {
            const ssize_t n = ::read(mInotify, buf, sizeof(buf));
            if (n <= 0) break;
            for (ssize_t off = 0; off < n;) {
                const inotify_event* e = reinterpret_cast<const inotify_event*>(buf + off);
                if (e->len && strncmp(e->name, "event", 5) == 0) {
                    if (e->mask & IN_CREATE) open1(e->name);
                    if (e->mask & IN_DELETE) close1(e->name);
                }
                off += (ssize_t)sizeof(inotify_event) + e->len;
            }
        }
    }

    void closeFd(int fd) {
        for (auto it = mByName.begin(); it != mByName.end(); ++it) {
            if (it->second == fd) {
                close1(it->first);
                return;
            }
        }
    }

private:
    void open1(const std::string& name) {
        if (mByName.count(name)) return;
        const std::string path = "/dev/input/" + name;
        const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) return;
        nanoabxy::forget(fd);
        mDecoder.forget(fd);
        mPlayer.erase(fd);
        mPlayer[fd] = nanoabxy::playerOfFd(fd);   // classify at open (player 1 filter)
        mSettledMerge = -1;
        // Event times on the monotonic clock, comparable with when the menu opened.
        int clk = CLOCK_MONOTONIC;
        ioctl(fd, EVIOCSCLOCKID, &clk);
        const bool stick = nanoabxy::isStickFd(fd);
        for (int axis : {ABS_X, ABS_Y}) {
            // A touch panel's or a motion sensor's: an empty range, which moves nothing.
            if (!stick) {
                mDecoder.setRange(fd, axis, {0, 0});
                continue;
            }
            input_absinfo ai{};
            if (ioctl(fd, EVIOCGABS(axis), &ai) == 0 && ai.maximum > ai.minimum)
                mDecoder.setRange(fd, axis, {ai.minimum, ai.maximum});
        }
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = fd;
        epoll_ctl(mEp, EPOLL_CTL_ADD, fd, &ev);
        mByName[name] = fd;
    }

    void close1(const std::string& name) {
        auto it = mByName.find(name);
        if (it == mByName.end()) return;
        epoll_ctl(mEp, EPOLL_CTL_DEL, it->second, nullptr);
        mDecoder.forget(it->second);
        nanoabxy::forget(it->second);
        mPlayer.erase(it->second);
        mSettledMerge = -1;
        close(it->second);
        mByName.erase(it);
    }

    int mEp;
    nanorescueinput::Decoder& mDecoder;
    int mInotify = -1;
    std::map<std::string, int> mByName;
    std::map<int, int> mPlayer;   // fd -> player (nanoabxy::playerOfFd), at open
    nanofirstpad::FirstPad mFirstPad;
    int mSettledMerge = -1;       // Merge Controllers at the last settleGuests; -1: to be done again
};

// Wakes the loop when a watched property changes (show_overlay, qs_summon, the setting, locale): the
// property wait cannot join epoll, so a thread waits on the global serial and writes an eventfd.
void propertyWatcher(int efd) {
    uint32_t serial = __system_property_area_serial();
    for (;;) {
        uint32_t next = 0;
        if (!__system_property_wait(nullptr, serial, &next, nullptr)) {
            usleep(200000);
            continue;
        }
        serial = next;
        const uint64_t one = 1;
        if (write(efd, &one, sizeof(one)) < 0) {}
    }
}

// While the function button is held past a second: is system_server answering? (D5: a 2 s hold opens
// the menu only when it is not.) Asleep the rest of the time. The decoder is the loop's alone: this
// thread knows the hold from what the loop writes in InputState.
constexpr int64_t kPingFromMs = 1000;
void pingWatcher(InputState* st) {
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(st->m);
            if (st->functionHeldMs < kPingFromMs) {
                st->systemStuck.store(false);
                st->longHold.wait(lk, [st] { return st->functionHeldMs >= kPingFromMs; });
            }
        }
        const int status = nanoappctl::call(nanoappctl::kPing, "", 500);
        // No service at all (Android mode, system_server restarting) is not a hang.
        st->systemStuck.store(status == nanoappctl::kTimedOut);
        usleep(250000);
    }
}

void raisePriority() {
    sched_param sp{};
    sp.sched_priority = 4;   // above the overlay's render thread (2), its input thread and ours (3)
    if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) ALOGW("SCHED_FIFO: %s", strerror(errno));
}

}  // namespace

int main() {
    signal(SIGPIPE, SIG_IGN);
    ALOGI("starting");
    ProcessState::self()->setThreadPoolMaxThreadCount(2);
    ProcessState::self()->startThreadPool();

    nanorescuetext::Text text;
    const std::string lang = nanorescuetext::loadLocale(
            text, GetProperty("persist.sys.locale", "en-US"), kFontDirs);
    ALOGI("text: %zu font(s) for %s", text.faceCount(), lang.c_str());

    SfBackend backend;
    // The render thread runs SCHED_FIFO too, just below the loop: a busy system must not starve the
    // picture, and the loop's input still comes first. It connects to SurfaceFlinger itself, so one that
    // is stuck or restarting as this process starts never keeps the loop from the controller.
    nanorescuecore::AsyncSurface surface(backend, nanorescuecore::Geometry(), [&backend] {
        sched_param sp{};
        sp.sched_priority = 3;
        if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) ALOGW("render thread SCHED_FIFO: %s", strerror(errno));
        backend.connect();
    });

    InputState inputState;
    Packages packages;
    DeviceEnv env(inputState, packages);
    DeviceActions actions(packages);
    MonoClock clock;
    nanorescuecore::Core core(clock, surface, env, actions, text,
                              [&text](const char* key) { return text.translate(key); });

    const int ep = epoll_create1(EPOLL_CLOEXEC);
    const int propFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    {
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = propFd;
        epoll_ctl(ep, EPOLL_CTL_ADD, propFd, &ev);
    }
    nanorescueinput::Decoder decoder([](int c) { return devkeys::isFunctionCode(c); },
                                     [](int c) { return devkeys::current().isBack(c); },
                                     devkeys::current().sharedBack);
    nanorescueinput::HoldWatch holdWatch;
    Devices devices(ep, decoder);
    devices.watchHotplug();   // first: a pad that comes while the others are opened is seen
    devices.openAll();

    std::thread(propertyWatcher, propFd).detach();
    std::thread(pingWatcher, &inputState).detach();

    raisePriority();
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) ALOGW("mlockall: %s", strerror(errno));
    ALOGI("ready");

    std::string lastLocale = GetProperty("persist.sys.locale", "");
    nanorescuecore::Pace pace;
    epoll_event evs[16];
    for (;;) {
        const bool wasHeld = decoder.functionHeld();
        const int n = epoll_wait(ep, evs, 16, pace.waitMs(monoMs(), core.wantsTick() || wasHeld));
        const int64_t now = monoMs();
        bool look = false;   // a property was written, a key went to the menu, or the hold began or ended
        for (int i = 0; i < n; i++) {
            const int fd = evs[i].data.fd;
            if (fd == propFd) {
                uint64_t v;
                if (::read(propFd, &v, sizeof(v)) < 0) {}
                look = true;
                continue;
            }
            if (devices.isInotify(fd)) {
                devices.hotplug();
                continue;
            }
            input_event ie[32];
            const ssize_t r = ::read(fd, ie, sizeof(ie));
            if (r < 0 && errno == ENODEV) {
                devices.closeFd(fd);
                continue;
            }
            if (!devices.menuAllowed(fd)) continue;   // player 2..16 / raw pad: read and discarded
            for (ssize_t k = 0; k < r / (ssize_t)sizeof(input_event); k++) {
                input_event e = ie[k];
                nanoabxy::unswap(fd, e);
                if (e.type == EV_KEY) devices.settleGuests();
                // Not an event from before the menu opened, nor the release of the press (or hold)
                // that opened it (nanorescueinput::menuKey, forMenu).
                const int64_t evMs = (int64_t)e.input_event_sec * 1000 + e.input_event_usec / 1000;
                const std::optional<nanoconfirm::Key> key = nanorescueinput::menuKey(
                        decoder, fd, e.type, e.code, e.value, now, evMs, core.shown(), core.openedAtMs());
                if (key) {
                    core.key(*key);
                    look = true;
                }
            }
        }
        const bool held = decoder.functionHeld();
        look = look || held != wasHeld;
        if (!pace.due(now, core.wantsTick() || held, look)) continue;
        // The hold, for the no-summon take-over.
        holdWatch.update(held, propBool("sys.gammaos.nano.show_overlay"));
        {
            std::lock_guard<std::mutex> lk(inputState.m);
            inputState.functionHeldMs = decoder.functionHeldMs(now);
            inputState.summonDuringHold = holdWatch.summonDuringHold();
            if (inputState.functionHeldMs >= kPingFromMs) inputState.longHold.notify_one();
        }
        core.tick();
        if (!core.shown()) {
            // A language change: its translations and fonts, while nothing is on screen.
            const std::string loc = GetProperty("persist.sys.locale", "");
            if (loc != lastLocale) {
                lastLocale = loc;
                const std::string lang = nanorescuetext::loadLocale(text, loc, kFontDirs);
                ALOGI("text: %zu font(s) for %s", text.faceCount(), lang.c_str());
            }
        }
    }
    return 0;
}
