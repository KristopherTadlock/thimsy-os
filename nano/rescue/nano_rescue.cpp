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
//     Nano's translations (NanoI18n); the built-in bitmap font when that fails.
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

#include <ft2build.h>
#include FT_FREETYPE_H

#include "NanoAbxy.h"
#include "NanoAppSuspendClient.h"
#include "NanoBidi.h"
#include "NanoDeviceKeys.h"
#include "NanoDisplayTargetSf.h"
#include "NanoI18n.h"
#include "NanoRescueAsyncSurface.h"
#include "NanoRescueCore.h"
#include "NanoRescueInput.h"
#include "NanoRescueProcs.h"
#include "NanoRescueShm.h"

using namespace android;
using android::base::GetProperty;

namespace {

int64_t monoMs() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

bool propBool(const char* key) { return property_get_bool(key, false); }
void setProp(const char* key, const char* value) {
    if (property_set(key, value) != 0) ALOGW("setprop %s %s failed", key, value);
}

// ---- Text -----------------------------------------------------------------------------------------

// FreeType over fonts read into memory at start-up (locked with the rest: nothing is read from disk
// while a game has the system stalled). A code point is drawn from the first face that has it.
class FreeTypeText : public nanoraster::TextRasterizer {
public:
    ~FreeTypeText() override { unload(); }

    // The fonts for the locale's language (lang: "en", "ja", "zh-tw", ...). false: none loaded.
    bool load(const std::string& lang) {
        unload();
        if (FT_Init_FreeType(&mLib) != 0) {
            mLib = nullptr;
            return false;
        }
        addFace("/system/etc/nano_xmb/fonts/ps3-rodin-regular.ttf", 0);
        addFace("/system/fonts/Roboto-Regular.ttf", 0);
        const std::string l = lang.substr(0, 2);
        // NotoSansCJK-Regular.ttc: 0 JP, 1 KR, 2 SC, 3 TC.
        if (l == "ja") addFace("/system/fonts/NotoSansCJK-Regular.ttc", 0);
        else if (l == "ko") addFace("/system/fonts/NotoSansCJK-Regular.ttc", 1);
        else if (lang == "zh-tw") addFace("/system/fonts/NotoSansCJK-Regular.ttc", 3);
        else if (l == "zh") addFace("/system/fonts/NotoSansCJK-Regular.ttc", 2);
        else if (l == "ar") addFace("/system/fonts/NotoNaskhArabic-Regular.ttf", 0);
        else if (l == "he") addFace("/system/fonts/NotoSansHebrew-Regular.ttf", 0);
        else if (l == "th") addFace("/system/fonts/NotoSansThai-Regular.ttf", 0);
        ALOGI("text: %zu font(s) for %s", mFaces.size(), lang.c_str());
        return !mFaces.empty();
    }

    nanoraster::AlphaImage render(const std::string& utf8, int pxHeight) override {
        nanoraster::AlphaImage img;
        if (mFaces.empty() || pxHeight <= 0) return mBitmap.render(utf8, pxHeight);
        const std::u32string cps = nanoraster::decodeUtf8(visual(utf8));
        img.w = std::max(1, advance(cps, pxHeight));
        img.h = pxHeight;
        img.a.assign((size_t)img.w * img.h, 0);
        const int baseline = pxHeight * 12 / 16;
        int pen = 0;
        for (char32_t cp : cps) {
            FT_Face f = faceFor(cp);
            setSize(f, pxHeight);
            if (FT_Load_Char(f, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT) != 0) continue;
            const FT_GlyphSlot g = f->glyph;
            const FT_Bitmap& b = g->bitmap;
            if (b.pixel_mode == FT_PIXEL_MODE_GRAY) {
                for (unsigned y = 0; y < b.rows; y++) {
                    const int py = baseline - g->bitmap_top + (int)y;
                    if (py < 0 || py >= img.h) continue;
                    for (unsigned x = 0; x < b.width; x++) {
                        const int px = pen + g->bitmap_left + (int)x;
                        if (px < 0 || px >= img.w) continue;
                        uint8_t& d = img.a[(size_t)py * img.w + px];
                        const uint8_t s = b.buffer[(int)y * b.pitch + (int)x];
                        if (s > d) d = s;
                    }
                }
            }
            pen += (int)(g->advance.x >> 6);
        }
        return img;
    }

    int measure(const std::string& utf8, int pxHeight) override {
        if (mFaces.empty() || pxHeight <= 0) return mBitmap.measure(utf8, pxHeight);
        return advance(nanoraster::decodeUtf8(visual(utf8)), pxHeight);
    }

private:
    struct Face {
        std::vector<uint8_t> data;
        FT_Face face = nullptr;
        int size = 0;
    };

    void addFace(const char* path, int index) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return;
        auto f = std::make_unique<Face>();
        f->data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (f->data.empty() ||
            FT_New_Memory_Face(mLib, f->data.data(), (FT_Long)f->data.size(), index, &f->face) != 0) {
            ALOGW("text: cannot load %s", path);
            return;
        }
        mFaces.push_back(std::move(f));
    }

    void unload() {
        for (auto& f : mFaces) FT_Done_Face(f->face);
        mFaces.clear();
        if (mLib) FT_Done_FreeType(mLib);
        mLib = nullptr;
    }

    static std::string visual(const std::string& s) {
        return nanoTextHasRtl(s.c_str()) ? nanoBidiVisual(s) : s;
    }

    FT_Face faceFor(char32_t cp) {
        for (auto& f : mFaces)
            if (FT_Get_Char_Index(f->face, cp) != 0) return f->face;
        return mFaces.front()->face;
    }

    void setSize(FT_Face face, int pxHeight) {
        for (auto& f : mFaces) {
            if (f->face != face) continue;
            if (f->size != pxHeight) {
                FT_Set_Pixel_Sizes(face, 0, std::max(1, pxHeight * 13 / 16));
                f->size = pxHeight;
            }
            return;
        }
    }

    int advance(const std::u32string& cps, int pxHeight) {
        int w = 0;
        for (char32_t cp : cps) {
            FT_Face f = faceFor(cp);
            setSize(f, pxHeight);
            if (FT_Load_Char(f, cp, FT_LOAD_DEFAULT | FT_LOAD_TARGET_LIGHT) == 0) w += (int)(f->glyph->advance.x >> 6);
        }
        return w;
    }

    FT_Library mLib = nullptr;
    std::vector<std::unique_ptr<Face>> mFaces;
    nanoraster::BitmapText mBitmap;
};

// Either FreeType or the bitmap font, swapped on a locale change.
class Text : public nanoraster::TextRasterizer {
public:
    void load(const std::string& lang) { mFt = mFreeType.load(lang); }
    nanoraster::AlphaImage render(const std::string& s, int px) override {
        return mFt ? mFreeType.render(s, px) : mBitmap.render(s, px);
    }
    int measure(const std::string& s, int px) override {
        return mFt ? mFreeType.measure(s, px) : mBitmap.measure(s, px);
    }
    // The bitmap font has Latin-1 only: English strings with it.
    bool translatable() const { return mFt; }

private:
    FreeTypeText mFreeType;
    nanoraster::BitmapText mBitmap;
    bool mFt = false;
};

// persist.sys.locale to Nano's translation file code (nanoInitLocaleFromSystem's rule).
std::string localeCode() {
    const std::string loc = GetProperty("persist.sys.locale", "en-US");
    std::string lang = loc.substr(0, loc.find('-'));
    for (char& c : lang) c = (char)tolower((unsigned char)c);
    if (lang == "iw") lang = "he";
    if (lang == "no") lang = "nb";
    if (lang == "zh") {
        const bool tw = loc.find("TW") != std::string::npos || loc.find("HK") != std::string::npos ||
                        loc.find("Hant") != std::string::npos;
        return tw ? "zh-tw" : "zh-cn";
    }
    return lang.empty() ? "en" : lang;
}

// ---- Surface --------------------------------------------------------------------------------------

// The layer's SurfaceFlinger side. Every call here may block when the display is stuck, so only
// AsyncSurface's render thread makes them (init, before the loop starts, aside).
class SfBackend : public nanorescuecore::SurfaceBackend {
public:
    bool init() {
        mClient = sp<SurfaceComposerClient>::make();
        if (mClient->initCheck() != NO_ERROR) {
            ALOGE("surface: no SurfaceFlinger");
            return false;
        }
        follow(false);
        return mControl != nullptr;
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
                 (d.internal ? "p" : "m") + ";";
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

// /data/system/packages.list (uids, and which are shared), read again when it changes.
class Packages {
public:
    const nanoprocs::PackageList& list() {
        struct stat st{};
        if (stat("/data/system/packages.list", &st) == 0 && st.st_mtime != mMtime) {
            mMtime = st.st_mtime;
            std::ifstream in("/data/system/packages.list");
            mList.parse(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
        }
        return mList;
    }
    int uidOf(const std::string& pkg) { return list().uidOf(pkg); }

private:
    time_t mMtime = 0;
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
        if (shared) {
            std::ifstream in(p + "/cmdline");
            name = nanoprocs::processName(
                    std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
        }
        if (nanoprocs::processOfPackage((int)st.st_uid, name, pkg, uid, shared)) out.push_back(pid);
    }
    closedir(d);
    return out;
}

// ---- Env ------------------------------------------------------------------------------------------

struct InputState {
    std::mutex m;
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
        in.focus.drasticSession = propBool("sys.gammaos.drastic_nano.session");
        in.focus.coldBootHome = GetProperty("init.svc.gammaos-nano", "") == "running";
        in.focus.launchedPkg = GetProperty("sys.gammaos.nano.launched_pkg", "");
        in.romPath = launchedRom(&in.focus.romLaunch);
        if (in.focus.romLaunch) in.focus.romHostPkg = GetProperty("sys.gammaos.nano.launch_app", "");
        // fg_pkg not published yet: the app Nano launched. Published and empty: no app in front.
        in.fgPublished = __system_property_find("sys.gammaos.gamepad.fg_pkg") != nullptr;
        in.appLaunched = propBool("sys.gammaos.nano.app_launched");
        in.focus.fgPkg = nanofocus::frontPkg(in.focus.fgPkg, in.fgPublished, in.appLaunched,
                                             GetProperty("sys.gammaos.nano.launch_app", ""));
        if (in.focus.drasticSession) {
            in.nativePid = atoi(GetProperty("init.svc_debug_pid.drastic-nano", "0").c_str());
            if (in.nativePid <= 1 || kill(in.nativePid, 0) != 0) in.nativePid = 0;
            if (in.romPath.empty()) in.romPath = GetProperty("sys.gammaos.nano.drastic_launch_rom", "");
        }
        in.screenOn = !propBool("sys.gammaos.nano.screenoff");
        in.setupActive = propBool("sys.gammaos.nano.setup_active");
        in.forced = propBool("persist.gammaos.nano.rescue.always");
        in.overlayAlive = overlayAlive();
        // RootWindowContainer.nanoOverlayHomeActive, once the overlay has run (the DRM hand-off to
        // drastic-nano clears overlay_ran).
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

    bool targetAlive(const nanofocus::Focus& f, int nativePid) override {
        const int64_t now = monoMs();
        if (now - mAliveCheckMs < 500 && f.pkg == mAlivePkg) return mAlive;
        mAliveCheckMs = now;
        mAlivePkg = f.pkg;
        if (f.kind == nanofocus::FocusKind::NativeGame) {
            mAlive = nativePid > 1 && kill(nativePid, 0) == 0;
        } else {
            const int uid = mPackages.uidOf(f.pkg);
            // An unknown package (a list not readable): taken as running, so the menu keeps its row.
            mAlive = uid < 0 || !pidsOfPackage(mPackages, f.pkg).empty();
        }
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

    // This launch's ROM (the overlay's overlayLaunchedRomPath, without the DS player's).
    static std::string launchedRom(bool* romLaunch) {
        std::string r = GetProperty("sys.gammaos.nano.launch_game", "");
        if (r.empty()) r = GetProperty("sys.gammaos.nano.launch_rom", "");
        if (r.empty()) {
            std::ifstream in("/data/system/nano_launch_game.txt");
            std::string f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const std::string t = GetProperty("sys.gammaos.nano.launch_time", "");
            if (!t.empty() && f.size() > t.size() && f.compare(0, t.size() + 1, t + "\n") == 0) r = f.substr(t.size() + 1);
        }
        while (!r.empty() && (r.back() == '\n' || r.back() == '\r')) r.pop_back();
        *romLaunch = !r.empty();
        return r;
    }

    InputState& mInput;
    Packages& mPackages;
    nanorescue::OverlayHeartbeat* mHb = nullptr;
    int64_t mLastMapMs = -1000000;
    int64_t mAliveCheckMs = -1000000;
    std::string mAlivePkg;
    bool mAlive = true;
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
            return CallResult::Failed;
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

class DeviceActions : public nanorescuecore::Actions {
public:
    explicit DeviceActions(Packages& packages) : mPackages(packages) {}

    nanorescuecore::CallResult suspend(const nanofocus::Focus& f, int nativePid) override {
        if (f.kind == nanofocus::FocusKind::NativeGame)
            return nanoappctl::freezeNative(nativePid, true) ? nanorescuecore::CallResult::Ok
                                                             : nanorescuecore::CallResult::Failed;
        const int st = nanoappctl::call(nanoappctl::kSuspend, f.pkg, 300);
        ALOGI("suspend %s: %s", f.pkg.c_str(), nanoappctl::statusName(st));
        return result(nanoappctl::kSuspend, st);
    }

    nanorescuecore::CallResult resume(const nanofocus::Focus& f, int nativePid) override {
        if (f.kind == nanofocus::FocusKind::NativeGame)
            return nanoappctl::freezeNative(nativePid, false) ? nanorescuecore::CallResult::Ok
                                                              : nanorescuecore::CallResult::Failed;
        const int st = nanoappctl::call(nanoappctl::kResume, f.pkg, 1000);
        ALOGI("resume %s: %s", f.pkg.c_str(), nanoappctl::statusName(st));
        return result(nanoappctl::kResume, st);
    }

    nanorescuecore::CallResult terminate(const nanofocus::Focus& f, int nativePid) override {
        if (f.kind == nanofocus::FocusKind::NativeGame) {
            if (nativePid <= 1) return nanorescuecore::CallResult::Failed;
            nanoappctl::freezeNative(nativePid, false);
            return kill(nativePid, SIGKILL) == 0 ? nanorescuecore::CallResult::Ok : nanorescuecore::CallResult::Failed;
        }
        const int st = nanoappctl::call(nanoappctl::kTerminate, f.pkg, 1000);
        ALOGI("terminate %s: %s", f.pkg.c_str(), nanoappctl::statusName(st));
        return result(nanoappctl::kTerminate, st);
    }

    bool killDirect(const nanofocus::Focus& f, int nativePid) override {
        if (f.kind == nanofocus::FocusKind::NativeGame) {
            return nativePid > 1 && kill(nativePid, SIGKILL) == 0;
        }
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
    void thawDirect(const nanofocus::Focus& f, int nativePid) override {
        if (f.kind == nanofocus::FocusKind::NativeGame) {
            nanoappctl::freezeNative(nativePid, false);
            return;
        }
        const int64_t at = nanoappctl::requestClockNs();
        const std::vector<int> pids = pidsOfPackage(mPackages, f.pkg);
        for (int pid : pids) {
            nanoappctl::unfreezeBinder(pid);
            nanoappctl::freezeNative(pid, false);
        }
        ALOGW("thawed %zu process(es) of %s directly", pids.size(), f.pkg.c_str());
        nanoappctl::resumeWhenAnswering(f.pkg, at);
    }

    void power(bool reboot) override {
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
        // Event times on the monotonic clock, comparable with when the menu opened.
        int clk = CLOCK_MONOTONIC;
        ioctl(fd, EVIOCSCLOCKID, &clk);
        for (int axis : {ABS_X, ABS_Y}) {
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
        close(it->second);
        mByName.erase(it);
    }

    int mEp;
    nanorescueinput::Decoder& mDecoder;
    int mInotify = -1;
    std::map<std::string, int> mByName;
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
// the menu only when it is not.)
void pingWatcher(InputState* st, nanorescueinput::Decoder* decoder, std::mutex* decoderLock) {
    for (;;) {
        int64_t held;
        {
            std::lock_guard<std::mutex> lk(*decoderLock);
            held = decoder->functionHeldMs(monoMs());
        }
        if (held < 1000) {
            st->systemStuck.store(false);
            usleep(100000);
            continue;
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

    std::string lang = localeCode();
    i18nLoad(lang.c_str());
    Text text;
    text.load(lang);

    SfBackend backend;
    while (!backend.init()) sleep(2);
    // The render thread runs SCHED_FIFO too, just below the loop: a busy system must not starve the
    // picture, and the loop's input still comes first.
    nanorescuecore::AsyncSurface surface(backend, backend.geometry(), [] {
        sched_param sp{};
        sp.sched_priority = 3;
        if (sched_setscheduler(0, SCHED_FIFO, &sp) != 0) ALOGW("render thread SCHED_FIFO: %s", strerror(errno));
    });

    InputState inputState;
    Packages packages;
    DeviceEnv env(inputState, packages);
    DeviceActions actions(packages);
    MonoClock clock;
    nanorescuecore::Core core(clock, surface, env, actions, text, [&text](const char* key) {
        return text.translatable() ? std::string(trDyn(key)) : std::string(key);
    });

    const int ep = epoll_create1(EPOLL_CLOEXEC);
    const int propFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    {
        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = propFd;
        epoll_ctl(ep, EPOLL_CTL_ADD, propFd, &ev);
    }
    std::mutex decoderLock;
    nanorescueinput::Decoder decoder([](int c) { return devkeys::isFunctionCode(c); },
                                     [](int c) { return devkeys::current().isBack(c); });
    nanorescueinput::HoldWatch holdWatch;
    Devices devices(ep, decoder);
    devices.openAll();
    devices.watchHotplug();

    std::thread(propertyWatcher, propFd).detach();
    std::thread(pingWatcher, &inputState, &decoder, &decoderLock).detach();

    raisePriority();
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0) ALOGW("mlockall: %s", strerror(errno));
    ALOGI("ready");

    std::string lastLocale = GetProperty("persist.sys.locale", "");
    epoll_event evs[16];
    for (;;) {
        bool held;
        {
            std::lock_guard<std::mutex> lk(decoderLock);
            held = decoder.functionHeld();
        }
        const int timeout = (core.wantsTick() || held) ? (int)nanorescuecore::kTickMs : 1000;
        const int n = epoll_wait(ep, evs, 16, timeout);
        const int64_t now = monoMs();
        for (int i = 0; i < n; i++) {
            const int fd = evs[i].data.fd;
            if (fd == propFd) {
                uint64_t v;
                if (::read(propFd, &v, sizeof(v)) < 0) {}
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
            for (ssize_t k = 0; k < r / (ssize_t)sizeof(input_event); k++) {
                input_event e = ie[k];
                nanoabxy::unswap(fd, e);
                std::optional<nanoconfirm::Key> key;
                int64_t pressMs = -1;
                {
                    std::lock_guard<std::mutex> lk(decoderLock);
                    key = decoder.feed(fd, e.type, e.code, e.value, now);
                    if (key && *key == nanoconfirm::Key::Function) pressMs = decoder.releasedPressMs();
                }
                // Not an event from before the menu opened, nor the release of the press (or hold)
                // that opened it (nanorescueinput::forMenu).
                const int64_t evMs = (int64_t)e.input_event_sec * 1000 + e.input_event_usec / 1000;
                if (key && core.shown() && nanorescueinput::forMenu(*key, evMs, pressMs, core.openedAtMs()))
                    core.key(*key);
            }
        }
        // The hold, for the no-summon take-over.
        {
            std::lock_guard<std::mutex> lk(decoderLock);
            const bool h = decoder.functionHeld();
            holdWatch.update(h, propBool("sys.gammaos.nano.show_overlay"));
            std::lock_guard<std::mutex> lk2(inputState.m);
            inputState.functionHeldMs = decoder.functionHeldMs(now);
            inputState.summonDuringHold = holdWatch.summonDuringHold();
        }
        core.tick();
        if (!core.shown()) {
            // A language change: its translations and fonts, while nothing is on screen.
            const std::string loc = GetProperty("persist.sys.locale", "");
            if (loc != lastLocale) {
                lastLocale = loc;
                lang = localeCode();
                i18nLoad(lang.c_str());
                text.load(lang);
            }
        }
    }
    return 0;
}
