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

// The Linux display (Display.h): the hand-off, the rotation contract and the output over Kms.

#define LOG_TAG "ThimsyDisplay"

#include "Display.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <functional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <drm.h>
#include <drm_fourcc.h>
#include <drm_mode.h>
#include <log/log.h>
#include <nanocompat/nanocompat.h>  // addPropertyObserver: the colour's keys (DISPLAY-2)
#include <thimsy/atomic_file.h>
#include <thimsy/json.h>
#include <thimsy/kms.h>  // connectorTypeName, connectorName

#include "NanoCanvasTurn.h"     // canvasturn::homeTurnFor (ORIENT W40-D4b)
#include "NanoDisplayColour.h"  // DISPLAY-2
#include "NanoDisplayTarget.h"  // nanodisplay::kArrangedProp
#include "NanoDockState.h"      // the ghost-on-wake rule (SYNC54 slice 6)
#include "NanoFrameFlag.h"      // FrameFlag::wake: a new output named (followRoute)
#include "platform/seams/Dock.h"   // the session's DRM facts for that rule
#include "platform/seams/Hud.h"    // the session's brightness step

namespace nanolinux {
namespace display {

namespace {

std::string trimmed(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\n' || s[b] == '\r')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\n' || s[e - 1] == '\r')) e--;
    return s.substr(b, e - b);
}

// A small sysfs file's text; false when it can't be read.
bool readSmallFile(const std::string& path, std::string* out) {
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[64];
    ssize_t n;
    do {
        n = ::read(fd, buf, sizeof(buf));
    } while (n < 0 && errno == EINTR);
    ::close(fd);
    if (n < 0) return false;
    out->assign(buf, (size_t)n);
    return true;
}

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

// Writes a key only when its value changes (each write wakes the store's observers).
void setProp(const char* key, const std::string& value) {
    if (prop(key) != value) property_set(key, value.c_str());
}

// Again when a signal cut it short, as libdrm's drmIoctl.
int sysIoctl(int fd, unsigned long request, void* arg) {
    int r;
    do {
        r = ::ioctl(fd, request, arg);
    } while (r == -1 && (errno == EINTR || errno == EAGAIN));
    return r;
}

// --- DISPLAY-2's helpers: the backlight nodes, as NanoBacklight.h drives them ---------------------

// A small file's whole number; `def` when it can't be read or holds none.
int readIntFile(const std::string& path, int def) {
    std::string text;
    if (!readSmallFile(path, &text)) return def;
    const int v = android::nanocolour::parseInt(text, -1);
    return v >= 0 ? v : def;
}

bool writeIntFile(const std::string& path, int value) {
    int fd = ::open(path.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[32];
    const int len = snprintf(buf, sizeof(buf), "%d", value);
    ssize_t n;
    do {
        n = ::write(fd, buf, (size_t)len);
    } while (n < 0 && errno == EINTR);
    ::close(fd);
    return n == len;
}

struct BacklightNode {
    std::string dir;  // holds brightness and max_brightness
    int max = 255;
};

// Every backlight class node under `dir` (by name), then the LED-class panel backlight, as
// NanoBacklight.h's nanoBacklightNodes finds them (a node without a readable maximum takes 255).
std::vector<BacklightNode> findBacklights(const std::string& dir, const std::string& ledDir) {
    std::vector<std::string> names;
    if (DIR* d = opendir(dir.c_str())) {
        while (struct dirent* e = readdir(d)) {
            if (e->d_name[0] != '.') names.push_back(e->d_name);
        }
        closedir(d);
    }
    std::sort(names.begin(), names.end());
    std::vector<BacklightNode> nodes;
    for (const std::string& n : names) {
        BacklightNode b;
        b.dir = dir + "/" + n;
        const int max = readIntFile(b.dir + "/max_brightness", 255);
        b.max = max > 0 ? max : 255;
        nodes.push_back(b);
    }
    if (::access((ledDir + "/brightness").c_str(), W_OK) == 0) {
        BacklightNode b;
        b.dir = ledDir;
        const int max = readIntFile(b.dir + "/max_brightness", 255);
        b.max = max > 0 ? max : 255;
        nodes.push_back(b);
    }
    return nodes;
}

// Between two tries of the first splash (Options::splashWaitMs).
constexpr int kSplashStepMs = 100;

// The colour's keys (Display.h): a write of any of them is a change to apply.
const char* const kColourKeys[] = {
    kNightKey, kNightTemperatureKey, kCalRKey, kCalGKey, kCalBKey, kSaturationKey, kReadingKey, kDcDimmingKey,
};

// setHookLinked (Display.h).
std::atomic<bool (*)()> sHookLinked{nullptr};

class LinuxDisplay;
// The display whose colour the frame hook applies (one per process; the frame hook is a plain
// function pointer).
std::atomic<LinuxDisplay*> sColourDisplay{nullptr};
// The process's started display (one per process): the home's, which splashed and whose output
// followRoute moves, or the overlay's, which holds no card and answers homeScreen() alone.
std::atomic<LinuxDisplay*> sProcessDisplay{nullptr};

class LinuxDisplay : public nanoplat::Display {
 public:
    LinuxDisplay(std::unique_ptr<Kms> kms, Options options) : kms_(std::move(kms)), options_(std::move(options)) {
        ioctl_ = options_.ioctl != nullptr ? options_.ioctl : sysIoctl;
        // The colour's keys (DISPLAY-2): any thread's write only raises the flag the frame hook
        // checks; the keys themselves are read when it applies.
        for (const char* key : kColourKeys) {
            observers_.push_back(nanocompat::addPropertyObserver(
                key, [this](std::string_view, std::string_view) { colourAsked(); }));
        }
        observers_.push_back(nanocompat::addPropertyObserver(
            kBacklightKey, [this](std::string_view, std::string_view value) {
                if (value.empty()) return;  // cleared at the start: not a level
                backlightChanged_.store(true);
                colourAsked();
            }));
        // The session's own step (function + Volume, over a game): it has set the backlight, and Nano's
        // level key only follows once the keys rest. The count is written after the level.
        observers_.push_back(nanocompat::addPropertyObserver(
            nanoseam::hud::kBrightnessStepKey, [this](std::string_view, std::string_view value) {
                if (value.empty()) return;
                hudStepped_.store(true);
                colourAsked();
            }));
        // The live retarget (followRoute): a new output named, or the wake a move waits for.
        observers_.push_back(nanocompat::addPropertyObserver(kOutputKey, [this](std::string_view, std::string_view) {
            if (asleep_.load()) leftAsleep_.store(true);
            routePending_.store(true);
            android::FrameFlag::wake();
        }));
        // namedOutput() reads the connectors' facts too (a ghost): a monitor that comes back while the
        // session still names it changes this key alone.
        observers_.push_back(nanocompat::addPropertyObserver(kConnectedKey, [this](std::string_view, std::string_view) {
            routePending_.store(true);
            android::FrameFlag::wake();
        }));
        observers_.push_back(nanocompat::addPropertyObserver(
            kPowerStateKey, [this](std::string_view, std::string_view value) {
                asleep_.store(value == "sleeping");
                if (value != "sleeping" && routePending_.load()) android::FrameFlag::wake();
                kickOverlay();  // the colour thread stops for the sleep and goes on after it
            }));
        // Nano stops its display (drmStop, on the render thread) after a single frame: a Quick Resume
        // whose game is ready draws one and goes. That frame was the menu's word for this boot, so the
        // boot screen is over: else it would come back when the game ends, as a start that failed.
        observers_.push_back(nanocompat::addPropertyObserver(
            kDrmActiveKey, [this](std::string_view, std::string_view value) {
                if (value == "0" && presents_ == 1) menuShown();
            }));
    }

    ~LinuxDisplay() override {
        for (int id : observers_) nanocompat::removePropertyObserver(id);
        if (overlayThread_.joinable()) {
            {
                std::lock_guard<std::mutex> lock(overlayMu_);
                overlayStop_ = true;
            }
            overlayCv_.notify_one();
            overlayThread_.join();
        }
        LinuxDisplay* self = this;
        if (sColourDisplay.compare_exchange_strong(self, nullptr)) {
            kms_->setFrameHook(nullptr);
            kms_->setStopHook(nullptr);
        }
        self = this;
        sProcessDisplay.compare_exchange_strong(self, nullptr);
    }

    LinuxDisplay(const LinuxDisplay&) = delete;
    LinuxDisplay& operator=(const LinuxDisplay&) = delete;

    // sDrmPlatformFrameHook (NanoMenuDrm.h): one atomic load while nothing changed.
    static void frameHook() {
        LinuxDisplay* d = sColourDisplay.load();
        if (d != nullptr) d->colourTick();
    }

    // The frame hook until the first frame is on the screen, at the start (kMenuShownKey) and where a
    // launch's picture lies over Nano's (kLeftPictureKey): then frameHook, so the count costs nothing
    // afterwards.
    static void firstFramesHook() {
        LinuxDisplay* d = sColourDisplay.load();
        if (d == nullptr) return;
        if (d->firstMenu_ && ++d->presents_ == 2) d->menuShown();
        if (d->covered_ >= 0) d->uncover(++d->covered_);
        if (!d->firstMenu_ && d->covered_ < 0) d->kms_->setFrameHook(&LinuxDisplay::frameHook);
        d->colourTick();
    }

    // The present'th since the splash: at the second one the first has landed, so the launcher's picture over
    // it goes. The home draws only when something changes: the frames this needs are asked for.
    void uncover(int present) {
        if (present >= 2 && kms_->pictureOff()) {
            covered_ = -1;
            ALOGI("the home is on the screen: the picture over it is off");
            return;
        }
        if (present == 2) ALOGW("the picture over the home stays: a plane refuses to go off (%s)", strerror(errno));
        if (present < kUncoverFrames) android::FrameFlag::wake();
    }

    bool drawsBootScreen() override { return true; }
    void bootStatus(const char* key) override {
        if (!overlay_ && !released_ && kms_->active()) kms_->bootStatus(key);
    }

    // drmStop's start (Kms::setStopHook).
    static void stopHook() {
        LinuxDisplay* d = sColourDisplay.load();
        if (d == nullptr) return;
        if (d->covered_ >= 0 && d->kms_->pictureOff()) d->covered_ = -1;   // gone again after a single frame
        d->undimForTheNext();
    }

    int startScanout(int earlyDrmFd, bool overlayMode, bool (*)()) override {
        // `nano --overlay` (OVERLAY-NANO, CU-OVERLAY-NANO-2): the game is DRM master and the overlay
        // never opens the card (overlay.md 2A.6); its menu reaches the screen through the plane hook.
        // No splash, no output keys: those are the home's. The panel's flip keys are read here, as
        // the splash reads them for the home, so the canvas over the game is flipped as the home
        // is; what the home last showed on (kShownKey, left standing for the launch) says whether
        // that is the panel -- unset is the panel, the default output -- or a monitor, which is
        // never flipped.
        if (overlayMode) {
            if (earlyDrmFd >= 0) ::close(earlyDrmFd);
            const std::string shown = trimmed(prop(kShownKey));
            kms_->readPanelFlips(shown.empty() || shown == kPanelOutput, atoi(prop(kRotationKey).c_str()));
            ALOGI("startScanout: the overlay process leaves the card to the game");
            overlay_ = true;
            sProcessDisplay.store(this);  // homeScreen(): the second screen is drawn on the lease
            startOverlayColour();
            return -1;
        }
        // No SurfaceFlinger: the home's screen is always Nano's.
        // What an earlier Nano showed is no longer shown: the session waits for this one's.
        setProp(kShownKey, "");
        setProp(kHomeTurnKey, "");   // and the turn it showed with (the Accel module reads it)
        // An earlier Nano's backlight level is not this one's: NanoMenu sets its own after the
        // splash, and the first apply reads it from the backlight (DISPLAY-2).
        setProp(kBacklightKey, "");
        // The refresh lock for the splash's modes (S-25b), read once per splash.
        kms_->lockRefresh(lockedRefreshHz(prop(kRefreshLockKey), prop(kRefreshRateKey)));
        // The output the session names (Display.h); a change while Nano runs is followed in place
        // (followRoute).
        routePending_.store(false);
        output_ = namedOutput();
        if (!output_.empty()) ALOGI("output: the session names %s", output_.c_str());
        kms_->useOutput(output_);
        const bool left = prop(kLeftPictureKey) == "1";
        if (left) setProp(kLeftPictureKey, "");
        kms_->expectPicture(left);
        kms_->earlySplash(earlyDrmFd);  // owns earlyDrmFd from here (main_linux.cpp's is -1)
        if (!kms_->active()) waitForADisplay();
        publishPanelMain();
        if (!kms_->active()) {
            ALOGE("startScanout: drmEarlySplash found no display");
            return -1;
        }
        kms_->expectPicture(false);   // a display lit later, or again, has none
        scannedOut_ = true;
        sProcessDisplay.store(this);
        followOutput();
        colourAfterSplash();
        return -1;
    }

    bool releaseForChild() override {
        if (overlay_) {
            // The overlay process never held the card, so there is nothing to give the child.
            ALOGI("releaseForChild: the overlay process holds no panel");
            return false;
        }
        if (released_) {
            ALOGW("releaseForChild: the panel is already released");
            return false;
        }
        if (!kms_->active()) {
            // The usual case at a launch: threadLoop's exit path ran drmStop, so the panel is
            // already free and there is nothing to release or take back.
            if (scannedOut_)
                ALOGI("releaseForChild: the panel is already free (Nano's menu stopped the display)");
            else
                ALOGW("releaseForChild: the panel is not Nano's (no display was found at start)");
            return false;
        }
        kms_->finishGpu();  // before drmStop frees the ring the GPU may still be drawing into
        kms_->waitForFlips();
        kms_->rememberInstallMatrix();
        kms_->bootPictureOver();  // its buffers go
        kms_->stop();
        released_ = true;
        ALOGI("released the panel for a child");
        return true;
    }

    bool reacquire() override {
        if (!released_) return kms_->active();
        // The refresh lock for the take-back's modeset (S-25b): read again, the child may have run
        // for a long time.
        kms_->lockRefresh(lockedRefreshHz(prop(kRefreshLockKey), prop(kRefreshRateKey)));
        // The output the session names now: the one Nano left, or another named meanwhile (a dock
        // during a game, or the live retarget, followRoute).
        routePending_.store(false);
        leftAsleep_.store(false);
        const std::string before = shownNow();
        const int turnBefore = homeTurn_;
        const std::string named = namedOutput();
        if (named != output_) {
            ALOGI("output: the session names %s now", named.empty() ? kPanelOutput : named.c_str());
            output_ = named;
            outputRetried_ = false;
            kms_->useOutput(output_);
        }
        if (!kms_->takeBack(options_.reacquireTimeoutMs)) {
            ALOGE("reacquire: could not take the panel back within %d ms", options_.reacquireTimeoutMs);
            return false;  // still released: the caller may try again
        }
        released_ = false;
        publishPanelMain();  // the take-back lit the displays anew: docked or undocked during the child
        followOutput();  // the output named, or the panels when it could not be lit
        // Moved between a (turned) panel and a monitor, or the home's turn changed meanwhile (Auto):
        // the matrix the take-back put back is the other screen's, or the old turn's.
        if (shownNow() != before || homeTurn_ != turnBefore) kms_->rebuildMatrix();
        colourAfterSplash();  // the child may have set the CRTC's colour properties
        ALOGI("took the screen back");
        return true;
    }

    // The main panel of two, for the session's split at a game's launch (CU-DUAL-PANEL-5): "" on one
    // panel or on an output. Written after the splash and after every take-back; the first write
    // also clears what an earlier Nano left.
    void publishPanelMain() { setProp(kPanelMainConnectorKey, kms_->panelMain()); }

    // publishPanelMainNow (Display.h): a late panel lit by the boot window's rescan. Its CRTC's colour
    // properties are read now, so it gets the colour at the next present.
    void publishPanelMainIfHome() {
        if (overlay_ || released_ || !scannedOut_ || !kms_->active()) return;
        publishPanelMain();
        colourAfterSplash();
    }

    // The dock notice's ask (Display.h): kPanelNoticeKey, which the session's DisplayRoute reads too
    // (it names the panel while the ask stands, and Nano follows, followRoute).
    bool panelAskedForNotice() override { return prop(kPanelNoticeKey) == "1"; }

    // homeScreen (Display.h).
    HomeScreen homeScreen() const {
        HomeScreen h;
        h.shown = !overlay_ && !released_ && scannedOut_ && kms_->active();
        h.onOutput = onOutput_;
        h.splashes = splashes_;
        h.overlay = overlay_;
        return h;
    }

    // followRoute (Display.h).
    bool routePending() const {
        return !overlay_ && (routePending_.load() || retryDue()) && prop(kPowerStateKey) != "sleeping";
    }
    bool followRoute() {
        const bool asked = routePending_.load();
        if (!asked && !retryDue()) return false;
        if (overlay_ || released_ || !kms_->active()) {
            routePending_.store(false);  // the take-back or the next start reads the output itself
            retryAtMs_ = 0;
            return false;
        }
        if (prop(kPowerStateKey) == "sleeping") return false;  // kept for the wake
        routePending_.store(false);
        const std::string named = namedOutput();
        // Named again (or back) before the move: nothing to do, unless it is a monitor that did not light,
        // or one that went and came back while the device slept: it can be another (the device moved to the
        // TV's dock), which the mode of the one before may leave black.
        const bool replugged = leftAsleep_.exchange(false);
        if (named == output_ && (named.empty() || (onOutput_ && !replugged))) return false;
        outputRetried_ = !asked;  // the one try the clock gives; what the session writes gives a new one
        retryAtMs_ = 0;
        ALOGI("output: moving from %s to %s", shownNow().c_str(), named.empty() ? kPanelOutput : named.c_str());
        if (!releaseForChild()) return false;
        for (int i = 0; i < 3; i++) {
            if (reacquire()) return true;
        }
        ALOGE("output: the screen could not be taken back after the move");
        return true;  // the size may have changed all the same
    }

    // colourSettling (Display.h).
    bool colourSettling() const {
        return !overlay_ && way_ == Way::Table && !released_ && kms_->active() &&
               (dueAt_ != 0 || colourPending_.load());
    }

    // overlayColourTick (Display.h): the overlay's colour, looked at from its own thread.
    int overlayTick() {
        if (!overlay_) return -1;
        // Asleep the backlight is the session's, which turned it off: everything waits for the wake.
        if (prop(kPowerStateKey) == "sleeping") {
            slept_ = true;
            return -1;
        }
        const int64_t now = nowMs();
        if (slept_) {  // the game and its hook stood still too: what waited for them waits again
            slept_ = false;
            if (raiseAt_ != 0) raiseAt_ = now + kHookTableMs;
            if (dueAt_ != 0) {
                dueAt_ = now + kTableRestMs;
                linkUntil_ = now + kOverlayWaitMs;
            }
        }
        if (colourPending_.exchange(false)) {
            if (takeLevel()) {
                // Whoever changed the level has just written the backlight itself.
                raised_ = false;
                raiseAt_ = 0;
                if (level_ <= 0) {  // the screen goes dark: the picture waits for the light
                    dueAt_ = 0;
                    return -1;
                }
                if (tableDim_ < 1.0) {
                    if (sameLevel(level_, tableLevel_)) raiseAt_ = now;  // the picture is dimmed for it already
                    else applyFile(false, now);
                }
            }
            dueAt_ = now + kTableRestMs;
            linkUntil_ = now + kOverlayWaitMs;
        }
        if (dueAt_ != 0 && now >= dueAt_) {
            dueAt_ = 0;
            applyFile(true, now);
        }
        if (raiseAt_ != 0 && now >= raiseAt_) {
            raiseAt_ = 0;
            if (tableDim_ < 1.0) raiseBacklight();
        }
        if (lookAt_ != 0 && now >= lookAt_) {
            lookAt_ = now < looksUntil_ ? now + kOverlayLookMs : 0;
            if (raised_ && belowFloor()) raiseBacklight();
        }
        int64_t next = 0;
        for (int64_t at : {dueAt_, raiseAt_, lookAt_}) {
            if (at != 0 && (next == 0 || at < next)) next = at;
        }
        return next == 0 ? -1 : (int)(next > now ? next - now : 0);
    }

    void askPanelForNotice(bool want) override {
        if (want == panelAskedForNotice()) return;
        setProp(kPanelNoticeKey, want ? "1" : "");
        ALOGI("dock notice: %s the built-in screen", want ? "asking for" : "giving back");
    }

 private:
    // The first splash lit nothing: on a cold boot the panel's driver can come up after Nano (no card
    // yet, or one with no screen), or the card's last master is still going. Tried again until a screen
    // lights or the time is up; Nano then ends, and the session starts it again.
    void waitForADisplay() {
        if (options_.splashWaitMs <= 0) return;
        ALOGW("startScanout: no display yet; trying for %d ms", options_.splashWaitMs);
        for (int left = options_.splashWaitMs / kSplashStepMs; left > 0 && !kms_->active(); left--) {
            usleep(kSplashStepMs * 1000);
            routePending_.store(false);
            const std::string named = namedOutput();  // the session names a late card's monitor meanwhile
            if (named != output_) {
                output_ = named;
                kms_->useOutput(output_);
            }
            kms_->earlySplash(-1);
        }
    }

    // A monitor that did not light is due its second try (followOutput). No clock is read otherwise.
    bool retryDue() const { return retryAtMs_ != 0 && nowMs() >= retryAtMs_; }
    int64_t nowMs() const { return options_.nowMs != nullptr ? options_.nowMs() : android::FrameFlag::monotonicMs(); }

    // The rotation contract (Display.h). Once per process: the sources don't change while it runs.
    void chooseRotation() {
        if (chosen_) return;
        chosen_ = true;
        const std::string sf = prop(kSfOrientationKey);
        if (!sf.empty()) {
            rotation_ = -1;  // drmEarlySplash applied it, and applies it again on every re-splash
            ALOGI("rotation: %s=%s (drmEarlySplash applied it)", kSfOrientationKey, sf.c_str());
            return;
        }
        const char* source = "no source";
        const int deg = pickRotation(
                prop(kRotationSourceKey), [this] { return kms_->panelOrientation(); },
                [this] {
                    std::string text;
                    return readSmallFile(options_.fbconRotatePath, &text) ? text : std::string();
                },
                [] { return prop(kDeviceRotationKey); }, &source);
        rotation_ = deg;
        ALOGI("rotation: %d degrees (from %s)", deg, source);
    }

    // The output the session names: a connector name, or "" for the panels (also "panel" and
    // unset). A named monitor whose connector the DRM facts say is gone (the dock removed
    // while asleep) is a ghost: the panel, until the session names a real output
    // (NanoDockState.h's shared rule; the session supplies the facts, Dock seam).
    static std::string namedOutput() {
        const std::string named = trimmed(prop(kOutputKey));
        if (named == kPanelOutput || named.empty()) return std::string();
        const nanoseam::dock::Facts f = nanoseam::dock::facts();
        const android::nanodock::WakeFacts wake{f.known, f.monitorNamed, f.monitorConnected};
        if (f.monitor == named && android::nanodock::ghostMonitor(wake)) {
            ALOGI("output: %s is named but not connected (a ghost): the panel", named.c_str());
            return std::string();
        }
        return named;
    }

    // What Nano shows now, as it publishes it.
    std::string shownNow() const { return onOutput_ ? output_ : std::string(kPanelOutput); }

    // After a splash or a take-back: which output is lit, its rotation, and what Nano publishes.
    void followOutput() {
        splashes_++;
        onOutput_ = !output_.empty() && kms_->onOutput();
        if (!output_.empty() && !onOutput_)
            ALOGW("output: %s could not be lit; Nano shows on the panel", output_.c_str());
        // Tried once more: a mode set or a monitor's first answer can fail once. Not more, as each try
        // blanks the panel for a moment.
        const bool retry = !output_.empty() && !onOutput_ && !outputRetried_;
        retryAtMs_ = retry ? nowMs() + options_.outputRetryMs : 0;
        if (!onOutput_) chooseRotation();  // the panel's; a monitor is never turned
        applyRotation();
        publish();
    }

    void applyRotation() {
        if (onOutput_) {
            kms_->setRotationDeg(0);
        } else if (rotation_ >= 0) {
            kms_->setRotationDeg(rotation_);
        }
        // The flips for that install: read again, since the splash has just read them without it.
        kms_->readPanelFlips(!onOutput_, installDeg());
        // The Screen Orientation row's turn of the home (Display.h): the panel's only. Auto
        // takes the Accel module's turn (IIO-ACCEL); until it publishes one, Landscape.
        const std::string row = prop(kHomeOrientationKey);
        int turn = 0;
        if (!onOutput_ && row == "auto") {
            const std::string accel = prop(kAccelTurnKey);
            turn = accel == "90" ? 90 : accel == "180" ? 180 : accel == "270" ? 270 : 0;
        } else if (!onOutput_) {
            turn = android::canvasturn::homeTurnFor(row);
        }
        homeTurn_ = turn;
        kms_->setHomeTurnDeg(turn);
        if (turn != homeTurnLogged_) {
            homeTurnLogged_ = turn;
            ALOGI("rotation: the home turned %d degrees more (Screen Orientation)", turn);
        }
    }

    // The turn of what is lit: applyRotation's (or drmEarlySplash's own from the SurfaceFlinger
    // property), and none on a monitor.
    int installDeg() const {
        if (onOutput_) return 0;
        const int deg = rotation_ >= 0 ? rotation_ : rotationFromSfOrientation(prop(kSfOrientationKey));
        return deg < 0 ? 0 : deg;
    }

    // What Nano shows (Display.h): the session compares it with what it named; arranged is the key
    // dockArrangeWaiting reads (nanodisplay::arrangedAsAsked).
    void publish() {
        setProp(kShownKey, onOutput_ ? output_ : std::string(kPanelOutput));
        setProp(kRotationKey, std::to_string(installDeg()));
        setProp(kHomeTurnKey, std::to_string(homeTurn_));
        std::string arranged;
        if (onOutput_) {
            arranged = "docked";
        } else if (panelAskedForNotice() && prop(kDockedKey) == "1") {
            arranged = "mirror";  // Android arranges a docked notice as mirror mode (kPanelNoticeProp)
        }
        setProp(android::nanodisplay::kArrangedProp, arranged);
        ALOGI("output: showing on %s (arranged \"%s\")", onOutput_ ? output_.c_str() : kPanelOutput,
              arranged.c_str());
    }

    // --- The colour (Display.h, DISPLAY-2) ----------------------------------------------------------

    // After a splash or a take-back: the lit CRTCs' colour properties, the capability, the frame
    // hook, and the colour at the first present (after NanoMenu has set its backlight level).
    void colourAfterSplash() {
        props_.clear();
        applied_.clear();  // a child or an earlier Nano may have set anything since
        const int fd = kms_->fd();
        for (const Kms::LitCrtc& c : kms_->litCrtcs()) {
            const CrtcProps p = fd >= 0 ? readCrtcProps(fd, c.crtcId, ioctl_) : CrtcProps();
            props_[c.crtcId] = p;
            ALOGI("colour: CRTC %u has %s%s%s", c.crtcId, p.ctmProp ? "a CTM" : "no CTM",
                  p.gammaProp ? ", a gamma LUT of " : "", p.gammaProp ? std::to_string(p.lutSize).c_str() : "");
        }
        chooseWay();
        publishColourCaps();
        LinuxDisplay* none = nullptr;
        if (sColourDisplay.compare_exchange_strong(none, this) || none == this) {
            // Not again after a game: the key stands for the whole boot.
            firstMenu_ = presents_ < 2 && prop(kMenuShownKey) != "1";
            covered_ = kms_->pictureOver() ? 0 : -1;
            kms_->setFrameHook(firstMenu_ || covered_ >= 0 ? &LinuxDisplay::firstFramesHook
                                                           : &LinuxDisplay::frameHook);
            kms_->setStopHook(&LinuxDisplay::stopHook);
        }
        colourPending_.store(true);
    }

    // The end of the boot screen (kMenuShownKey, Display.h), once.
    void menuShown() {
        presents_ = 2;
        firstMenu_ = false;
        property_set(kMenuShownKey, "1");
        kms_->bootPictureOver();
        ALOGI("the menu's first frame is on the screen");
    }

    // How the gains (Night Light, the calibration, the DC dim) reach the screen Nano shows on.
    enum class Way {
        None,    // not at all: the rows are hidden, and what an earlier client left is cleared
        Matrix,  // it has a CTM (CU-DISPLAY-2-2): set at once
        Table,   // a gamma table alone that device.json lets Nano use: tableTick
    };

    void chooseWay() {
        way_ = Way::None;
        refused_ = noFloor_ = othersCleared_ = false;
        firstApply_ = true;
        dueAt_ = 0;
        const std::vector<Kms::LitCrtc> crtcs = kms_->litCrtcs();
        if (crtcs.empty()) return;
        auto it = props_.find(crtcs[0].crtcId);
        if (it == props_.end()) return;
        if (it->second.ctmProp != 0) {
            way_ = Way::Matrix;
        } else if (it->second.gammaProp != 0 && readGammaTable(deviceJson())) {
            way_ = Way::Table;
            if (it->second.gammaBlob == 0) applied_[crtcs[0].crtcId].lut = kIdentity;
        }
    }

    // Cap::DisplayColour, Cap::DisplayGains and Cap::DcDimming.
    void publishColourCaps() {
        const bool gains = way_ == Way::Matrix || (way_ == Way::Table && !refused_);
        setProp(kColourCapKey, way_ == Way::Matrix ? "1" : "0");
        setProp(kGainsCapKey, gains ? "1" : "0");
        setProp(kDimmingCapKey, gains && !onOutput_ ? "1" : "0");
    }

    // The card goes to a program that may run without the plane hook (safe mode, a static program), and
    // only the hook can change what stays on the CRTC: over a dimmed picture no brightness would be right.
    // So the DC dim goes first, the backlight before it; the rest of the colour stays. The overlay
    // process dims again once the game's hook is linked.
    void undimForTheNext() {
        if (released_ || !(raised_ || tableDim_ < 1.0)) return;
        if (way_ == Way::Table) {
            if (takeLevel()) raised_ = false;  // set just before the launch: the backlight shows it already
            applyTable(false);
        } else {
            applyColour(false);
        }
    }

    // A colour key or the level changed (any thread).
    void colourAsked() {
        colourPending_.store(true);
        kickOverlay();
    }

    // Wakes the overlay's colour thread, where there is one (any thread).
    void kickOverlay() {
        if (!overlayRuns_.load()) return;
        {
            std::lock_guard<std::mutex> lock(overlayMu_);
            overlayKick_ = true;
        }
        overlayCv_.notify_one();
    }

    // The frame hook's work: nothing unless a key changed, a splash asked for it or a change rests.
    void colourTick() {
        if (dueAt_ == 0 && !colourPending_.load()) return;
        if (released_ || !kms_->active()) {  // colourAfterSplash asks again
            colourPending_.store(false);
            dueAt_ = 0;
            return;
        }
        if (way_ == Way::Table) {
            tableTick();
        } else if (colourPending_.exchange(false)) {
            applyColour();
        }
    }

    // --- A gamma table alone (Display.h: every change of it can be seen) ---

    void tableTick() {
        const int64_t now = nowMs();
        if (!colourPending_.exchange(false)) {
            if (now < dueAt_) return;
            dueAt_ = 0;
            applyTable(true);
            return;
        }
        const bool moved = takeLevel();
        if (moved) raised_ = false;  // NanoBacklight.h has just written the level itself
        if (firstApply_) {  // the first present after a splash: nobody holds a slider
            firstApply_ = false;
            dueAt_ = 0;
            applyTable(true);
            return;
        }
        if (moved) {
            if (level_ <= 0) {  // the screen goes dark: the table waits for the light
                dueAt_ = 0;
                return;
            }
            if (tableDim_ < 1.0) {
                // Still dimmed for the old level. The same level again (after a sleep, or set twice):
                // the floor at once. Another: the picture undimmed over the level itself until it rests.
                if (sameLevel(level_, tableLevel_)) raiseBacklight();
                else applyTable(false);
            }
        }
        dueAt_ = now + kTableRestMs;
    }

    // Sets the table and the backlight for the rows and the level now; `dimming` false leaves the DC
    // dim out while the level still moves.
    void applyTable(bool dimming) {
        using namespace android::nanocolour;
        const int fd = kms_->fd();
        const std::vector<Kms::LitCrtc> crtcs = kms_->litCrtcs();
        if (fd < 0 || crtcs.empty()) return;
        const uint32_t crtc = crtcs[0].crtcId;
        auto it = props_.find(crtc);
        if (it == props_.end() || it->second.gammaProp == 0) return;
        if (!othersCleared_) {
            othersCleared_ = true;
            clearOtherTables(fd, crtc);
        }
        Settings s;  // refused: the rows are hidden, so nothing is applied
        if (!refused_) s = settingsFrom(prop(kNightKey), prop(kNightTemperatureKey), prop(kCalRKey), prop(kCalGKey),
                                        prop(kCalBKey), "", "");
        const DcDim d = wantDim(dimming && !refused_ && !onOutput_ && parseOn(prop(kDcDimmingKey)));
        s.dim = d.factor;
        const Plan plan = planFor(s, it->second.colour());
        const std::string sig = signature(plan.lutGains, plan.lutIdentity);
        Applied& last = applied_[crtc];
        // What a game's hook or an earlier Nano left may be right already.
        if (last.lut.empty() && tableHolds(fd, it->second, plan, ioctl_)) last.lut = sig;
        if (last.lut != sig) {
            holdLevel();  // before the dimming table goes, or the picture would flash
            if (changeTable(fd, crtc, it->second, plan, last.lut != kIdentity)) {
                last.lut = sig;
            } else {
                last = Applied();
                ALOGW("colour: CRTC %u refused the gamma table", crtc);
                if (!refused_) {
                    refused_ = true;
                    publishColourCaps();
                    applyTable(false);
                    return;
                }
            }
        }
        if (s.dim < 1.0) {
            if (!raised_ && !raiseBacklight()) {  // no backlight at the floor: no dimming on top of the level
                noFloor_ = true;
                applyTable(false);
                return;
            }
        } else {
            holdLevel();
        }
        tableDim_ = s.dim;
        tableLevel_ = level_;
        writeColourFile(colourFileText(s));
    }

    // Two commits from one table to another: the property set returns once the screen shows it, so the
    // table is off before the new one is written into it.
    bool changeTable(int fd, uint32_t crtc, const CrtcProps& props, const android::nanocolour::Plan& plan,
                     bool clearFirst) {
        if (clearFirst && !plan.lutIdentity) {
            android::nanocolour::Plan off;
            off.touchLut = true;
            if (!writeCrtcColour(fd, crtc, props, off, ioctl_)) return false;
        }
        return writeCrtcColour(fd, crtc, props, plan, ioctl_);
    }

    // One table serves every CRTC of the card: one left on the screen Nano came from (a dock) would keep
    // it, or come back with that screen.
    void clearOtherTables(int fd, uint32_t main) {
        for (uint32_t id : cardCrtcs(fd, ioctl_)) {
            if (id == main) continue;
            const CrtcProps p = readCrtcProps(fd, id, ioctl_);
            if (p.ctmProp != 0 || p.gammaBlob == 0) continue;
            android::nanocolour::Plan off;
            off.touchLut = true;
            if (!writeCrtcColour(fd, id, p, off, ioctl_)) ALOGW("colour: CRTC %u keeps its gamma table", id);
        }
    }

    // --- Over a game (the overlay process) ---

    void startOverlayColour() {
        thimsy::readFile(options_.colourFile, &colourFileText_);
        const size_t at = colourFileText_.find("\ndim ");
        tableDim_ = at == std::string::npos ? 1.0 : strtod(colourFileText_.c_str() + at + 5, nullptr);
        level_ = parseLevel(prop(kBacklightKey));
        if (level_ < 0) {  // the home ended before it set one: Nano's own record, not the raised backlight
            const int v = android::nanocolour::parseInt(prop("persist.gammaos.nano.brightness"), -1);
            if (v >= 1 && v <= 255) level_ = v / 255.0;
        }
        tableLevel_ = level_;
        raised_ = tableDim_ < 1.0;  // left by an overlay that ended during the game; the home leaves no dim
        const int64_t now = nowMs();
        // Once in any case: a change made just before the launch may not have rested at the home.
        dueAt_ = now + kTableRestMs;
        linkUntil_ = looksUntil_ = now + kOverlayWaitMs;
        lookAt_ = raised_ || android::nanocolour::parseOn(prop(kDcDimmingKey)) ? now + kOverlayLookMs : 0;
        if (!options_.overlayThread) return;
        overlayRuns_.store(true);
        overlayThread_ = std::thread([this] { overlayLoop(); });
    }

    void overlayLoop() {
        setpriority(PRIO_PROCESS, 0, 0);  // not the menu's own priority: it only waits and writes a file
        std::unique_lock<std::mutex> lock(overlayMu_);
        while (!overlayStop_) {
            overlayKick_ = false;
            lock.unlock();
            const int wait = overlayTick();
            lock.lock();
            auto woken = [this] { return overlayStop_ || overlayKick_; };
            if (wait < 0) overlayCv_.wait(lock, woken);
            else overlayCv_.wait_for(lock, std::chrono::milliseconds(wait), woken);
        }
    }

    // The file for the rows and the level now, which the game's hook follows, then (from overlayTick)
    // the backlight's rise to the floor.
    void applyFile(bool dimming, int64_t now) {
        using namespace android::nanocolour;
        const bool gains = prop(kGainsCapKey) == "1", matrix = prop(kColourCapKey) == "1";
        const std::string shown = trimmed(prop(kShownKey));
        const bool panel = shown.empty() || shown == kPanelOutput;
        Settings s = settingsFrom(gains ? prop(kNightKey) : "", prop(kNightTemperatureKey), gains ? prop(kCalRKey) : "",
                                  gains ? prop(kCalGKey) : "", gains ? prop(kCalBKey) : "",
                                  matrix ? prop(kSaturationKey) : "", matrix ? prop(kReadingKey) : "");
        s.dim = wantDim(dimming && gains && panel && parseOn(prop(kDcDimmingKey))).factor;
        std::string text = colourFileText(s);
        if (s.dim < 1.0 && text != colourFileText_ && !hookLinked()) {
            if (now < linkUntil_) {  // the game is still starting
                dueAt_ = now + kOverlayLookMs;
                return;
            }
            s.dim = 1.0;  // nothing would dim the picture: the level itself
            text = colourFileText(s);
        }
        if (text != colourFileText_) {
            holdLevel();
            if (!writeColourFile(text)) return;
            if (s.dim < 1.0) raiseAt_ = now + kHookTableMs;
        } else if (s.dim < 1.0) {
            if (!raised_ && raiseAt_ == 0) raiseAt_ = now;
        } else {
            holdLevel();
        }
        tableDim_ = s.dim;
        tableLevel_ = level_;
    }

    static bool hookLinked() {
        bool (*linked)() = sHookLinked.load();
        return linked == nullptr || linked();
    }

    // Whether the backlight shows less than the floor it is held at; not while it is off.
    bool belowFloor() {
        if (!knowLevel() || nodes_.empty()) return false;
        const int now = readIntFile(nodes_[0].dir + "/brightness", -1);
        return now > 0 && now < (int)(pwmFloor() * nodes_[0].max + 0.5);
    }

    // `dimming` false leaves the DC dim out.
    void applyColour(bool dimming = true) {
        using namespace android::nanocolour;
        const int fd = kms_->fd();
        const std::vector<Kms::LitCrtc> crtcs = kms_->litCrtcs();
        if (fd < 0 || crtcs.empty()) return;
        const bool on = way_ == Way::Matrix;
        Settings s;  // the identity: where the rows are hidden nothing is applied, leftovers cleared
        if (on) {
            s = settingsFrom(prop(kNightKey), prop(kNightTemperatureKey), prop(kCalRKey), prop(kCalGKey),
                             prop(kCalBKey), prop(kSaturationKey), prop(kReadingKey));
        }
        // DC Dimming Emulation: the panel's backlight, so not while Nano shows on a monitor. A backlight
        // still held at the floor goes back to its level: with the monitor as Dual Screen's main screen
        // the panel stays lit, and nothing dims its picture.
        double dim = 1.0;
        if (!onOutput_) {
            dim = dcDimming(on && dimming && parseOn(prop(kDcDimmingKey)));
        } else if (raised_) {
            dcDimming(false);
        }
        for (const Kms::LitCrtc& c : crtcs) {
            auto it = props_.find(c.crtcId);
            if (it == props_.end() || (it->second.ctmProp == 0 && it->second.gammaProp == 0)) continue;
            Settings cs = s;
            cs.dim = c.panel ? dim : 1.0;
            const Plan plan = planFor(cs, it->second.colour());
            // Each part only when it differs from what this Nano last set there.
            Plan todo = plan;
            const std::string ctmSig = plan.touchCtm ? signature(plan.ctm, plan.ctmIdentity) : "";
            const std::string lutSig = plan.touchLut ? signature(plan.lutGains, plan.lutIdentity) : "";
            Applied& last = applied_[c.crtcId];
            if (todo.touchCtm && last.ctm == ctmSig) todo.touchCtm = false;
            if (todo.touchLut && last.lut == lutSig) todo.touchLut = false;
            if (!todo.touchCtm && !todo.touchLut) continue;
            if (writeCrtcColour(fd, c.crtcId, it->second, todo, ioctl_)) {
                if (todo.touchCtm) last.ctm = ctmSig;
                if (todo.touchLut) last.lut = lutSig;
            } else {
                last = Applied();  // unknown now: set both again next time
                ALOGW("colour: CRTC %u refused its colour properties", c.crtcId);
            }
        }
        // What a game's CRTC needs (the plane hook): it shows where Nano showed.
        s.dim = dim;
        writeColourFile(colourFileText(s));
    }

    // DC Dimming Emulation (S-25h): the level asked for (the backlight key, else what the backlight
    // showed at the first apply), held at the PWM floor while `on`, and the picture's dim for it.
    double dcDimming(bool on) {
        using namespace android::nanocolour;
        takeLevel();
        if (!knowLevel()) return 1.0;
        DcDim d;
        d.backlight = level_;
        if (on) d = dcDim(level_, pwmFloor());
        if (d.backlight > level_) {
            // Every time: NanoBacklight.h has just written the level itself when it changed. No
            // backlight at the floor: the picture is not dimmed on top of the low level.
            if (!writeBacklight(d.backlight)) return 1.0;
            raised_ = true;
        } else if (raised_) {
            writeBacklight(level_);  // the level asked for, as NanoBacklight.h would have set it
            raised_ = false;
        }
        return d.factor;
    }

    // The level asked for, when one was since the last call (the session's step, then Nano's own key).
    bool takeLevel() {
        bool moved = false;
        if (hudStepped_.exchange(false)) {
            const int v = android::nanocolour::parseInt(prop(nanoseam::hud::kBrightnessKey), -1);
            if (v >= 1 && v <= 255) {
                level_ = v / 255.0;
                moved = true;
            }
        }
        if (backlightChanged_.exchange(false)) {
            const double v = parseLevel(prop(kBacklightKey));
            if (v >= 0) {
                level_ = v;
                moved = true;
            }
        }
        return moved;
    }

    // The backlight nodes, looked for again at the next change while there is none, and the level: what
    // the backlight shows when nobody asked for one yet (NanoMenu set it itself before the first
    // present; nothing raised it). False when it is not known.
    bool knowLevel() {
        if (nodes_.empty()) nodes_ = findBacklights(options_.backlightDir, options_.ledBacklightDir);
        if (level_ >= 0) return true;
        if (nodes_.empty()) return false;
        const int now = readIntFile(nodes_[0].dir + "/brightness", -1);
        if (now < 0) return false;
        level_ = (double)now / (double)nodes_[0].max;
        return true;
    }

    // The DC dim for the level now while `on`; none without a backlight to hold at the floor.
    android::nanocolour::DcDim wantDim(bool on) {
        android::nanocolour::DcDim d;
        if (on && !noFloor_ && knowLevel() && !nodes_.empty()) d = android::nanocolour::dcDim(level_, pwmFloor());
        return d;
    }

    // The two roundings of one level: the key's and the session's, or what the backlight shows.
    static bool sameLevel(double a, double b) { return a - b < 0.003 && b - a < 0.003; }

    bool raiseBacklight() {
        raised_ = writeBacklight(pwmFloor());
        return raised_;
    }

    // The backlight back at the level asked for, when it is held at the floor.
    void holdLevel() {
        if (raised_) writeBacklight(level_);
        raised_ = false;
    }

    // "<level>/<max>" (kBacklightKey) as a fraction; -1 when it is not one.
    static double parseLevel(const std::string& text) {
        const size_t slash = text.find('/');
        if (slash == std::string::npos) return -1;
        const int level = android::nanocolour::parseInt(text.substr(0, slash), -1);
        const int max = android::nanocolour::parseInt(text.substr(slash + 1), -1);
        if (level < 0 || max <= 0) return -1;
        return level > max ? 1.0 : (double)level / (double)max;
    }

    // Every backlight node at `fraction` of its own maximum (above 0 never under 1, as
    // nanoBacklightSet). Whether any took it.
    bool writeBacklight(double fraction) {
        bool set = false;
        for (const BacklightNode& n : nodes_) {
            int v = (int)(fraction * n.max + 0.5);
            if (fraction > 0 && v < 1) v = 1;
            if (v > n.max) v = n.max;
            if (writeIntFile(n.dir + "/brightness", v)) {
                set = true;
            } else {
                ALOGW("colour: could not set %s/brightness", n.dir.c_str());
            }
        }
        return set;
    }

    std::string deviceJson() const {
        if (!options_.deviceJson.empty()) return options_.deviceJson;
        const char* env = getenv("THIMSY_DEVICE_JSON");
        return env != nullptr && *env != '\0' ? env : "/usr/share/thimsy/device.json";
    }

    double pwmFloor() {
        if (floor_ < -1.5) {
            floor_ = readPwmFloor(deviceJson());
            if (floor_ < 0) {
                floor_ = kPwmFloorGuess;
                ALOGI("colour: device.json gives no panels.pwm_floor; DC dimming keeps %.2f", floor_);
            }
        }
        return floor_;
    }

    // Whether the file holds `text` now.
    bool writeColourFile(const std::string& text) {
        if (options_.colourFile.empty()) return false;
        if (text == colourFileText_) return true;
        thimsy::AtomicWriteOptions o;
        o.mode = 0644;
        o.durable = false;  // /run is tmpfs
        std::string err;
        if (thimsy::writeFileAtomic(options_.colourFile, text, o, &err)) {
            colourFileText_ = text;
            return true;
        }
        ALOGW("colour: could not write %s: %s", options_.colourFile.c_str(), err.c_str());
        return false;
    }

    static constexpr const char* kIdentity = "identity";  // a cleared part's signature

    static std::string signature(const android::nanocolour::Matrix3& m, bool identity) {
        if (identity) return kIdentity;
        uint64_t v[9];
        android::nanocolour::toCtm(m, v);
        std::string out;
        char buf[24];
        for (uint64_t x : v) {
            snprintf(buf, sizeof(buf), "%llx,", (unsigned long long)x);
            out += buf;
        }
        return out;
    }

    static std::string signature(const android::nanocolour::Gains& g, bool identity) {
        if (identity) return kIdentity;
        char buf[96];
        snprintf(buf, sizeof(buf), "%.6f,%.6f,%.6f", g.r, g.g, g.b);
        return buf;
    }

    struct Applied {
        std::string ctm, lut;  // the signatures this Nano set; "" unknown
    };

    std::unique_ptr<Kms> kms_;
    const Options options_;
    IoctlFn ioctl_ = nullptr;
    std::vector<int> observers_;
    std::atomic<bool> colourPending_{false};     // a colour key changed, or a splash asked
    std::atomic<bool> backlightChanged_{false};  // Power wrote a new level (kBacklightKey)
    std::map<uint32_t, CrtcProps> props_;        // the lit CRTCs', read after each splash
    std::map<uint32_t, Applied> applied_;
    std::vector<BacklightNode> nodes_;
    double level_ = -1;       // the backlight level asked for, a fraction; -1 not known yet
    bool raised_ = false;     // the backlight is held at the floor
    double floor_ = -2;       // the PWM floor; -2 not read yet
    std::string colourFileText_;  // what the colour file holds
    std::atomic<bool> hudStepped_{false};  // the session stepped the brightness (Hud.h's count)
    Way way_ = Way::None;
    bool refused_ = false;        // Way::Table: the kernel would not take the table, until the next splash
    bool noFloor_ = false;        // the backlight would not go to the floor, until the next splash
    bool othersCleared_ = false;  // the other CRTCs' tables, since the last splash
    bool firstApply_ = true;      // nothing applied since the last splash
    // By nowMs(), 0 for never. The render thread's at the home, the colour thread's in the overlay.
    int64_t dueAt_ = 0;           // a change has rested then
    int64_t raiseAt_ = 0;         // the overlay: the hook has set the dimming table by then
    int64_t linkUntil_ = 0;       // the overlay: how long a change waits for the game's hook
    int64_t lookAt_ = 0, looksUntil_ = 0;  // the overlay: the looks at the backlight after its start
    bool slept_ = false;          // the overlay: the device slept since the last tick awake
    double tableDim_ = 1.0;       // the DC dim in the table on the screen (or the file), and its level
    double tableLevel_ = -1;
    std::thread overlayThread_;
    std::atomic<bool> overlayRuns_{false};
    std::mutex overlayMu_;        // the two flags below, for the wait
    std::condition_variable overlayCv_;
    bool overlayStop_ = false, overlayKick_ = false;
    bool released_ = false;
    static constexpr int kUncoverFrames = 30;   // frames asked for while a plane refuses to go off
    std::atomic<int> presents_{0};  // until the second one (firstFramesHook)
    std::atomic<bool> firstMenu_{false};   // presents_ is counted: no Nano of this boot has shown its menu
    int covered_ = -1;         // the presents since the splash under a launch's picture; -1 with none
    bool overlay_ = false;     // startScanout ran in overlay mode: the game holds the card
    bool scannedOut_ = false;  // startScanout found a display (so an inactive one was stopped since)
    bool chosen_ = false;
    int rotation_ = -1;  // degrees, or -1: leave what drmEarlySplash set
    int homeTurnLogged_ = 0;
    int homeTurn_ = 0;   // applyRotation's turn, published as kHomeTurnKey
    std::atomic<bool> routePending_{false};  // another output named since the last splash (followRoute)
    std::atomic<bool> asleep_{false};        // kPowerStateKey reads "sleeping"
    std::atomic<bool> leftAsleep_{false};    // the output changed while asleep_, not followed yet
    std::string output_;       // the connector the session named at start; "" for the panels
    bool onOutput_ = false;    // that connector is lit (else the panels are)
    // Render thread only: when a monitor that did not light is tried again (0: not), and that it was.
    int64_t retryAtMs_ = 0;
    bool outputRetried_ = false;
    uint64_t splashes_ = 0;    // splashes and take-backs that lit a screen (homeScreen, Dual Screen)
};

}  // namespace

void publishPanelMainNow() {
    LinuxDisplay* d = sProcessDisplay.load();
    if (d != nullptr) d->publishPanelMainIfHome();
}

int rotationFromPanelOrientation(const std::string& enumName) {
    // The kernel's names (drm_connector.c), from the device tree's rotation by
    // of_drm_get_panel_orientation: 0 Normal, 90 Right Side Up, 180 Upside Down, 270 Left Side Up.
    if (enumName == "Normal") return 0;
    if (enumName == "Right Side Up") return 90;
    if (enumName == "Upside Down") return 180;
    if (enumName == "Left Side Up") return 270;
    return -1;
}

int rotationFromFbcon(const std::string& text) {
    // FB_ROTATE_UR, _CW, _UD, _CCW. The DRM fbdev helper turns the console against the panel's
    // orientation: Right Side Up (90) gives CW, Left Side Up (270) gives CCW.
    const std::string t = trimmed(text);
    if (t == "0") return 0;
    if (t == "1") return 90;
    if (t == "2") return 180;
    if (t == "3") return 270;
    return -1;
}

int rotationFromSfOrientation(const std::string& text) {
    // drmEarlySplash's reading (NanoMenuDrm.cpp): any other value is 0 there.
    const std::string t = trimmed(text);
    if (t == "ORIENTATION_90") return 90;
    if (t == "ORIENTATION_180") return 180;
    if (t == "ORIENTATION_270") return 270;
    return 0;
}

int pickRotation(const std::string& wanted, const std::function<std::string()>& panelOrientation,
                 const std::function<std::string()>& fbcon, const std::function<std::string()>& deviceRotation,
                 const char** source) {
    enum Source { kDrm, kFbcon, kDeviceJson };
    Source order[3] = {kDrm, kDeviceJson, kFbcon};
    if (wanted == "device-json" || wanted == "device-tree") {
        order[0] = kDeviceJson;
        order[1] = kDrm;
        order[2] = kFbcon;
    } else if (wanted == "fbcon") {
        order[0] = kFbcon;
        order[1] = kDeviceJson;
        order[2] = kDrm;
    } else if (!wanted.empty() && wanted != "drm-panel-orientation") {
        ALOGW("rotation: unknown %s=%s; using the DRM property first", kRotationSourceKey, wanted.c_str());
    }
    for (int i = 0; i < 3; i++) {
        int deg = -1;
        const char* from = "";
        switch (order[i]) {
            case kDrm:
                from = "the DRM panel orientation";
                deg = rotationFromPanelOrientation(panelOrientation());
                break;
            case kFbcon: {
                from = "fbcon";
                const std::string text = fbcon();
                if (!text.empty()) deg = rotationFromFbcon(text);
                break;
            }
            case kDeviceJson:
                from = "device.json";
                deg = rotationFromDegrees(deviceRotation());
                break;
        }
        if (deg >= 0) {
            if (source) *source = from;
            return deg;
        }
    }
    if (source) *source = "no source";
    return 0;
}

int rotationFromDegrees(const std::string& text) {
    const std::string t = trimmed(text);
    if (t == "0") return 0;
    if (t == "90") return 90;
    if (t == "180") return 180;
    if (t == "270") return 270;
    return -1;
}

// The names are libthimsy's (thimsy/kms.h), which the session's DualScreen module uses too.
const char* connectorTypeName(uint32_t type) { return thimsy::kms::connectorTypeName(type); }

std::string connectorName(uint32_t type, uint32_t typeId) { return thimsy::kms::connectorName(type, typeId); }

uint32_t findConnector(int drmFd, const std::string& name, IoctlFn ioctlFn) {
    if (drmFd < 0 || name.empty() || ioctlFn == nullptr) return 0;
    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0 || res.count_connectors == 0) return 0;
    const uint32_t count = res.count_connectors;
    std::vector<uint32_t> ids(count);
    struct drm_mode_card_res res2;
    memset(&res2, 0, sizeof(res2));
    res2.count_connectors = count;
    res2.connector_id_ptr = (uint64_t)(uintptr_t)ids.data();
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETRESOURCES, &res2) != 0 || res2.count_connectors > count) return 0;
    for (uint32_t i = 0; i < res2.count_connectors; i++) {
        // One mode asked for: the kernel reads the connector as it is, without probing it.
        struct drm_mode_modeinfo mode;
        struct drm_mode_get_connector conn;
        memset(&conn, 0, sizeof(conn));
        conn.connector_id = ids[i];
        conn.count_modes = 1;
        conn.modes_ptr = (uint64_t)(uintptr_t)&mode;
        if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0) continue;
        if (connectorName(conn.connector_type, conn.connector_type_id) == name) return ids[i];
    }
    return 0;
}

std::string connectorNameById(int drmFd, uint32_t id, IoctlFn ioctlFn) {
    if (drmFd < 0 || id == 0 || ioctlFn == nullptr) return "";
    struct drm_mode_modeinfo mode;
    struct drm_mode_get_connector conn;
    memset(&conn, 0, sizeof(conn));
    conn.connector_id = id;
    conn.count_modes = 1;   // as findConnector: no probe
    conn.modes_ptr = (uint64_t)(uintptr_t)&mode;
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) != 0) return "";
    return connectorName(conn.connector_type, conn.connector_type_id);
}

bool leavePicture(int drmFd, uint32_t crtcId, IoctlFn ioctlFn) {
    if (drmFd < 0 || crtcId == 0 || ioctlFn == nullptr) return false;
    struct drm_mode_crtc crtc;
    memset(&crtc, 0, sizeof(crtc));
    crtc.crtc_id = crtcId;
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETCRTC, &crtc) != 0 || crtc.fb_id == 0) return false;
    // struct drm_mode_closefb and its ioctl, which libdrm has from 2.4.117.
    struct { uint32_t fb_id, pad; } close = {crtc.fb_id, 0};
    return ioctlFn(drmFd, DRM_IOWR(0xD0, close), &close) == 0;
}

std::vector<LeftPlane> planesOver(int drmFd, uint32_t crtcId, IoctlFn ioctlFn) {
    std::vector<LeftPlane> over;
    if (drmFd < 0 || crtcId == 0 || ioctlFn == nullptr) return over;
    struct drm_mode_crtc crtc;
    memset(&crtc, 0, sizeof(crtc));
    crtc.crtc_id = crtcId;
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETCRTC, &crtc) != 0) return over;
    struct drm_mode_get_plane_res res;
    memset(&res, 0, sizeof(res));
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETPLANERESOURCES, &res) != 0 || res.count_planes == 0) return over;
    std::vector<uint32_t> ids(res.count_planes);
    res.plane_id_ptr = (uint64_t)(uintptr_t)ids.data();
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETPLANERESOURCES, &res) != 0) return over;
    ids.resize(std::min<size_t>(ids.size(), res.count_planes));
    for (uint32_t id : ids) {
        struct drm_mode_get_plane p;
        memset(&p, 0, sizeof(p));
        p.plane_id = id;
        if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETPLANE, &p) != 0) continue;
        if (p.crtc_id != crtcId || p.fb_id == 0 || p.fb_id == crtc.fb_id) continue;
        LeftPlane l;
        l.planeId = id;
        l.fbId = p.fb_id;
        over.push_back(l);
    }
    return over;
}

bool planesOff(int drmFd, std::vector<LeftPlane>* planes, IoctlFn ioctlFn) {
    int failed = 0;
    planes->erase(std::remove_if(planes->begin(), planes->end(),
                                 [&](const LeftPlane& l) {
                                     struct drm_mode_get_plane p;
                                     memset(&p, 0, sizeof(p));
                                     p.plane_id = l.planeId;
                                     if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETPLANE, &p) != 0 || p.fb_id != l.fbId) return true;
                                     struct drm_mode_set_plane off;
                                     memset(&off, 0, sizeof(off));
                                     off.plane_id = l.planeId;   // no framebuffer: off
                                     if (ioctlFn(drmFd, DRM_IOCTL_MODE_SETPLANE, &off) == 0) return true;
                                     failed = errno != 0 ? errno : EIO;
                                     return false;
                                 }),
                  planes->end());
    errno = failed;
    return planes->empty();
}

bool copyPicture(int drmFd, uint32_t crtcId, void* to, uint32_t w, uint32_t h, uint32_t pitch, IoctlFn ioctlFn) {
    if (drmFd < 0 || crtcId == 0 || to == nullptr || pitch < w * 4 || ioctlFn == nullptr) return false;
    struct drm_mode_crtc crtc;
    memset(&crtc, 0, sizeof(crtc));
    crtc.crtc_id = crtcId;
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETCRTC, &crtc) != 0 || crtc.fb_id == 0) return false;
    struct drm_mode_fb_cmd2 fb;
    memset(&fb, 0, sizeof(fb));
    fb.fb_id = crtc.fb_id;
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETFB2, &fb) != 0 || fb.handles[0] == 0) return false;   // not the master
    bool copied = false;
    if (crtc.x == 0 && crtc.y == 0 && fb.width == w && fb.height == h && fb.pitches[0] >= w * 4 &&
        (fb.pixel_format == DRM_FORMAT_XRGB8888 || fb.pixel_format == DRM_FORMAT_ARGB8888) &&
        (!(fb.flags & DRM_MODE_FB_MODIFIERS) || fb.modifier[0] == DRM_FORMAT_MOD_LINEAR)) {
        struct drm_mode_map_dumb map;
        memset(&map, 0, sizeof(map));
        map.handle = fb.handles[0];
        const size_t size = fb.offsets[0] + (size_t)fb.pitches[0] * h;
        void* from = ioctlFn(drmFd, DRM_IOCTL_MODE_MAP_DUMB, &map) == 0
                             ? mmap(nullptr, size, PROT_READ, MAP_SHARED, drmFd, (off_t)map.offset)
                             : MAP_FAILED;
        if (from != MAP_FAILED) {
            const uint8_t* s = (const uint8_t*)from + fb.offsets[0];
            for (uint32_t y = 0; y < h; y++) memcpy((uint8_t*)to + (size_t)y * pitch, s + (size_t)y * fb.pitches[0], w * 4u);
            munmap(from, size);
            copied = true;
        }
    }
    struct drm_gem_close gem;
    memset(&gem, 0, sizeof(gem));
    gem.handle = fb.handles[0];
    ioctlFn(drmFd, DRM_IOCTL_GEM_CLOSE, &gem);
    return copied;
}

std::string panelMainConnector(int drmFd, uint32_t menuConnectorId, size_t panelsLit, uint32_t outputConnectorId,
                               IoctlFn ioctlFn) {
    if (panelsLit < 2 || menuConnectorId == outputConnectorId) return "";
    return connectorNameById(drmFd, menuConnectorId, ioctlFn);
}

int pickOutputMode(const std::vector<OutputMode>& modes) {
    auto fits = [](const OutputMode& m) {
        return !m.interlaced && m.width > 0 && m.height > 0 && m.width <= kMaxOutputWidth &&
               m.height <= kMaxOutputHeight;
    };
    for (size_t i = 0; i < modes.size(); i++) {
        if (modes[i].preferred && fits(modes[i])) return (int)i;
    }
    // Refresh rank: up to 60 Hz the higher the better, above it the lower the better.
    auto refreshBetter = [](uint32_t a, uint32_t b) {
        const bool aOk = a <= 60, bOk = b <= 60;
        if (aOk != bOk) return aOk;
        return aOk ? a > b : a < b;
    };
    int best = -1;
    for (size_t i = 0; i < modes.size(); i++) {
        const OutputMode& m = modes[i];
        if (!fits(m)) continue;
        if (best < 0) {
            best = (int)i;
            continue;
        }
        const OutputMode& b = modes[(size_t)best];
        const uint64_t pixels = (uint64_t)m.width * m.height, bestPixels = (uint64_t)b.width * b.height;
        if (pixels > bestPixels || (pixels == bestPixels && refreshBetter(m.refreshHz, b.refreshHz)))
            best = (int)i;
    }
    return best;
}

// --- The refresh lock (DISPLAY-2, S-25b) ----------------------------------------------------------

uint32_t lockedRefreshHz(const std::string& lock, const std::string& rate) {
    if (!android::nanocolour::parseOn(lock)) return 0;
    const int hz = android::nanocolour::parseInt(rate, 0);
    return hz > 0 && hz <= 1000 ? (uint32_t)hz : 0;
}

int pickLockedMode(const std::vector<OutputMode>& modes, uint32_t width, uint32_t height, uint32_t hz) {
    if (hz == 0) return -1;
    int first = -1;
    for (size_t i = 0; i < modes.size(); i++) {
        const OutputMode& m = modes[i];
        if (m.interlaced || m.width != width || m.height != height || m.refreshHz != hz) continue;
        if (m.preferred) return (int)i;
        if (first < 0) first = (int)i;
    }
    return first;
}

int pickPanelMode(const std::vector<OutputMode>& modes, uint32_t width, uint32_t height, uint32_t hz) {
    const int locked = pickLockedMode(modes, width, height, hz);
    if (locked >= 0) return locked;
    int first = -1;
    for (size_t i = 0; i < modes.size(); i++) {
        const OutputMode& m = modes[i];
        if (m.interlaced || m.width != width || m.height != height) continue;
        if (m.preferred) return (int)i;
        if (first < 0) first = (int)i;
    }
    return first;
}

// --- Two built-in panels (DUAL-PANEL) ---------------------------------------------------------------

int panelMainPort(const std::string& text) {
    return text.size() == 1 && text[0] >= '0' && text[0] <= '3' ? text[0] - '0' : -1;
}

int panelMountTurn(const std::string& text) { return text == "180" ? 180 : 0; }

int panelMainPortHook() { return panelMainPort(prop(kPanelMainKey)); }

int panelMountTurnHook(int port) {
    if (port < 0 || port > 3) return 0;
    return panelMountTurn(prop((std::string(kPanelMountRotationPrefix) + std::to_string(port)).c_str()));
}

// --- The colour (DISPLAY-2) -------------------------------------------------------------------------

double readPwmFloor(const std::string& path) {
    std::string text;
    if (!thimsy::readFile(path, &text) || text.size() > (1u << 20)) return -1;
    thimsy::json::Value doc;
    if (!thimsy::json::parse(text, &doc)) return -1;
    const thimsy::json::Value& v = doc["panels"]["pwm_floor"];
    if (!v.isNumber()) return -1;
    const double f = v.asDouble(-1);
    return f > 0 && f <= 1 ? f : -1;
}

bool readGammaTable(const std::string& path) {
    std::string text;
    if (!thimsy::readFile(path, &text) || text.size() > (1u << 20)) return false;
    thimsy::json::Value doc;
    if (!thimsy::json::parse(text, &doc)) return false;
    return doc["panels"]["gamma_table"].asBool(false);
}

std::vector<uint32_t> cardCrtcs(int drmFd, IoctlFn ioctlFn) {
    std::vector<uint32_t> ids;
    if (drmFd < 0 || ioctlFn == nullptr) return ids;
    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0 || res.count_crtcs == 0) return ids;
    const uint32_t count = res.count_crtcs;
    ids.resize(count);
    memset(&res, 0, sizeof(res));
    res.count_crtcs = count;
    res.crtc_id_ptr = (uint64_t)(uintptr_t)ids.data();
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETRESOURCES, &res) != 0 || res.count_crtcs != count) ids.clear();
    return ids;
}

bool tableHolds(int drmFd, const CrtcProps& props, const android::nanocolour::Plan& plan, IoctlFn ioctlFn) {
    if (props.gammaBlob == 0 || plan.lutIdentity) return props.gammaBlob == 0 && plan.lutIdentity;
    if (drmFd < 0 || ioctlFn == nullptr) return false;
    const std::vector<android::nanocolour::LutEntry> want = android::nanocolour::gainLut(props.lutSize, plan.lutGains);
    std::vector<struct drm_color_lut> now(want.size());
    struct drm_mode_get_blob gb;
    memset(&gb, 0, sizeof(gb));
    gb.blob_id = props.gammaBlob;
    gb.length = (uint32_t)(now.size() * sizeof(now[0]));
    const uint32_t length = gb.length;
    gb.data = (uint64_t)(uintptr_t)now.data();
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETPROPBLOB, &gb) != 0 || gb.length != length || length == 0) return false;
    for (size_t i = 0; i < want.size(); i++) {
        if (abs((int)want[i].red - (int)now[i].red) > 1 || abs((int)want[i].green - (int)now[i].green) > 1 ||
            abs((int)want[i].blue - (int)now[i].blue) > 1)
            return false;
    }
    return true;
}

CrtcProps readCrtcProps(int drmFd, uint32_t crtcId, IoctlFn ioctlFn) {
    CrtcProps out;
    if (drmFd < 0 || crtcId == 0 || ioctlFn == nullptr) return out;
    struct drm_mode_obj_get_properties op;
    memset(&op, 0, sizeof(op));
    op.obj_id = crtcId;
    op.obj_type = DRM_MODE_OBJECT_CRTC;
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) != 0 || op.count_props == 0) return out;
    const uint32_t count = op.count_props;
    std::vector<uint32_t> ids(count);
    std::vector<uint64_t> values(count);
    op.props_ptr = (uint64_t)(uintptr_t)ids.data();
    op.prop_values_ptr = (uint64_t)(uintptr_t)values.data();
    if (ioctlFn(drmFd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) != 0 || op.count_props > count) return out;
    uint32_t lutSize = 0;
    for (uint32_t i = 0; i < op.count_props; i++) {
        struct drm_mode_get_property gp;
        memset(&gp, 0, sizeof(gp));
        gp.prop_id = ids[i];
        if (ioctlFn(drmFd, DRM_IOCTL_MODE_GETPROPERTY, &gp) != 0) continue;
        gp.name[DRM_PROP_NAME_LEN - 1] = '\0';
        if (strcmp(gp.name, "CTM") == 0 && (gp.flags & DRM_MODE_PROP_BLOB)) {
            out.ctmProp = ids[i];
        } else if (strcmp(gp.name, "GAMMA_LUT") == 0 && (gp.flags & DRM_MODE_PROP_BLOB)) {
            out.gammaProp = ids[i];
            out.gammaBlob = (uint32_t)values[i];
        } else if (strcmp(gp.name, "GAMMA_LUT_SIZE") == 0) {
            lutSize = values[i] <= 0xffffffffULL ? (uint32_t)values[i] : 0;
        }
    }
    // A table of under two entries is no ramp.
    if (out.gammaProp != 0 && lutSize >= 2) {
        out.lutSize = lutSize;
    } else {
        out.gammaProp = 0;
        out.gammaBlob = 0;
    }
    return out;
}

bool writeCrtcColour(int drmFd, uint32_t crtcId, const CrtcProps& props, const android::nanocolour::Plan& plan,
                     IoctlFn ioctlFn) {
    if (drmFd < 0 || crtcId == 0 || ioctlFn == nullptr) return false;
    auto setProperty = [&](uint32_t propId, uint64_t value) {
        struct drm_mode_obj_set_property sp;
        memset(&sp, 0, sizeof(sp));
        sp.value = value;
        sp.prop_id = propId;
        sp.obj_id = crtcId;
        sp.obj_type = DRM_MODE_OBJECT_CRTC;
        return ioctlFn(drmFd, DRM_IOCTL_MODE_OBJ_SETPROPERTY, &sp) == 0;
    };
    // A new blob, set, then let go of (the CRTC's state holds its own reference).
    auto setBlob = [&](uint32_t propId, const void* data, size_t length) {
        struct drm_mode_create_blob cb;
        memset(&cb, 0, sizeof(cb));
        cb.data = (uint64_t)(uintptr_t)data;
        cb.length = (uint32_t)length;
        if (ioctlFn(drmFd, DRM_IOCTL_MODE_CREATEPROPBLOB, &cb) != 0) return false;
        const bool ok = setProperty(propId, cb.blob_id);
        struct drm_mode_destroy_blob db;
        memset(&db, 0, sizeof(db));
        db.blob_id = cb.blob_id;
        ioctlFn(drmFd, DRM_IOCTL_MODE_DESTROYPROPBLOB, &db);
        return ok;
    };
    bool ok = true;
    if (plan.touchCtm && props.ctmProp != 0) {
        if (plan.ctmIdentity) {
            ok = setProperty(props.ctmProp, 0) && ok;
        } else {
            uint64_t v[9];
            android::nanocolour::toCtm(plan.ctm, v);
            struct drm_color_ctm ctm;
            for (int i = 0; i < 9; i++) ctm.matrix[i] = v[i];
            ok = setBlob(props.ctmProp, &ctm, sizeof(ctm)) && ok;
        }
    }
    if (plan.touchLut && props.gammaProp != 0) {
        if (plan.lutIdentity) {
            ok = setProperty(props.gammaProp, 0) && ok;
        } else {
            static_assert(sizeof(android::nanocolour::LutEntry) == sizeof(struct drm_color_lut),
                          "LutEntry is drm_color_lut's layout");
            const std::vector<android::nanocolour::LutEntry> ramp = android::nanocolour::gainLut(props.lutSize, plan.lutGains);
            std::vector<struct drm_color_lut> lut(ramp.size());
            for (size_t i = 0; i < ramp.size(); i++) {
                lut[i].red = ramp[i].red;
                lut[i].green = ramp[i].green;
                lut[i].blue = ramp[i].blue;
                lut[i].reserved = 0;
            }
            ok = !lut.empty() && setBlob(props.gammaProp, lut.data(), lut.size() * sizeof(lut[0])) && ok;
        }
    }
    return ok;
}

std::string colourFileText(const android::nanocolour::Settings& s) {
    using namespace android::nanocolour;
    Settings undimmed = s;
    undimmed.dim = 1.0;
    const Matrix3 cross = crossMatrix(s);
    const Gains gains = channelGains(undimmed);
    std::string out = "thimsy-colour 1\nmatrix";
    char buf[64];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            snprintf(buf, sizeof(buf), " %.9f", cross.m[r][c]);
            out += buf;
        }
    snprintf(buf, sizeof(buf), "\ngains %.9f %.9f %.9f\n", gains.r, gains.g, gains.b);
    out += buf;
    snprintf(buf, sizeof(buf), "dim %.9f\n", clamp01(s.dim));
    out += buf;
    return out;
}

bool followRoute() {
    LinuxDisplay* d = sProcessDisplay.load();
    return d != nullptr && d->followRoute();
}

bool routePending() {
    LinuxDisplay* d = sProcessDisplay.load();
    return d != nullptr && d->routePending();
}

bool colourSettling() {
    LinuxDisplay* d = sProcessDisplay.load();
    return d != nullptr && d->colourSettling();
}

void setHookLinked(bool (*linked)()) { sHookLinked.store(linked); }

int overlayColourTick() {
    LinuxDisplay* d = sProcessDisplay.load();
    return d != nullptr ? d->overlayTick() : -1;
}

HomeScreen homeScreen() {
    LinuxDisplay* d = sProcessDisplay.load();
    return d != nullptr ? d->homeScreen() : HomeScreen();
}

std::unique_ptr<nanoplat::Display> create(std::unique_ptr<Kms> kms, const Options& options) {
    if (!kms) return nullptr;
    return std::unique_ptr<nanoplat::Display>(new LinuxDisplay(std::move(kms), options));
}

}  // namespace display
}  // namespace nanolinux
