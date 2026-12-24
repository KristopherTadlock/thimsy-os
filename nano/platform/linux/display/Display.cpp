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
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cutils/properties.h>
#include <drm.h>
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

namespace nanolinux {
namespace display {

namespace {

const char kSfOrientationKey[] = "ro.surface_flinger.primary_display_orientation";
const char kDeviceRotationKey[] = "ro.thimsy.device.panel.rotation";
const char kRotationSourceKey[] = "ro.thimsy.device.panel.rotation_source";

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

int sysIoctl(int fd, unsigned long request, void* arg) { return ::ioctl(fd, request, arg); }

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
                key, [this](std::string_view, std::string_view) { colourPending_.store(true); }));
        }
        observers_.push_back(nanocompat::addPropertyObserver(
            kBacklightKey, [this](std::string_view, std::string_view value) {
                if (value.empty()) return;  // cleared at the start: not a level
                backlightChanged_.store(true);
                colourPending_.store(true);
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
            }));
    }

    ~LinuxDisplay() override {
        for (int id : observers_) nanocompat::removePropertyObserver(id);
        LinuxDisplay* self = this;
        if (sColourDisplay.compare_exchange_strong(self, nullptr)) kms_->setFrameHook(nullptr);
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
            kms_->readPanelFlips(shown.empty() || shown == kPanelOutput);
            ALOGI("startScanout: the overlay process leaves the card to the game");
            overlay_ = true;
            sProcessDisplay.store(this);  // homeScreen(): the second screen is drawn on the lease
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
        kms_->earlySplash(earlyDrmFd);  // owns earlyDrmFd from here (main_linux.cpp's is -1)
        if (!kms_->active()) waitForADisplay();
        publishPanelMain();
        if (!kms_->active()) {
            ALOGE("startScanout: drmEarlySplash found no display");
            return -1;
        }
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

    // What Nano shows (Display.h): the session compares it with what it named; arranged is the key
    // dockArrangeWaiting reads (nanodisplay::arrangedAsAsked).
    void publish() {
        setProp(kShownKey, onOutput_ ? output_ : std::string(kPanelOutput));
        // The turn applyRotation gave (drmEarlySplash's own from the SurfaceFlinger property).
        int deg = 0;
        if (!onOutput_) deg = rotation_ >= 0 ? rotation_ : rotationFromSfOrientation(prop(kSfOrientationKey));
        setProp(kRotationKey, std::to_string(deg < 0 ? 0 : deg));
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
        setProp(kColourCapKey, offered() ? "1" : "0");
        LinuxDisplay* none = nullptr;
        if (sColourDisplay.compare_exchange_strong(none, this) || none == this) {
            kms_->setFrameHook(&LinuxDisplay::frameHook);
        }
        colourPending_.store(true);
    }

    // Cap::DisplayColour: the CRTC Nano shows on (the primary) has a CTM (CU-DISPLAY-2-2).
    bool offered() const {
        const std::vector<Kms::LitCrtc> crtcs = kms_->litCrtcs();
        if (crtcs.empty()) return false;
        auto it = props_.find(crtcs[0].crtcId);
        return it != props_.end() && it->second.ctmProp != 0;
    }

    // The frame hook's work: nothing unless a key changed or a splash asked for it.
    void colourTick() {
        if (!colourPending_.exchange(false)) return;
        if (released_ || !kms_->active()) return;  // colourAfterSplash asks again
        applyColour();
    }

    void applyColour() {
        using namespace android::nanocolour;
        const int fd = kms_->fd();
        const std::vector<Kms::LitCrtc> crtcs = kms_->litCrtcs();
        if (fd < 0 || crtcs.empty()) return;
        const bool on = offered();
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
            dim = dcDimming(on && parseOn(prop(kDcDimmingKey)));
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
        // Looked for again at the next change while there is none.
        if (nodes_.empty()) nodes_ = findBacklights(options_.backlightDir, options_.ledBacklightDir);
        if (backlightChanged_.exchange(false)) {
            const double v = parseLevel(prop(kBacklightKey));
            if (v >= 0) level_ = v;
        }
        if (level_ < 0) {
            // NanoMenu set the backlight itself before the first present; nothing raised it yet.
            if (nodes_.empty()) return 1.0;
            const int now = readIntFile(nodes_[0].dir + "/brightness", -1);
            if (now < 0) return 1.0;
            level_ = (double)now / (double)nodes_[0].max;
        }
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

    double pwmFloor() {
        if (floor_ < -1.5) {
            std::string path = options_.deviceJson;
            if (path.empty()) {
                const char* env = getenv("THIMSY_DEVICE_JSON");
                path = env != nullptr && *env != '\0' ? env : "/usr/share/thimsy/device.json";
            }
            floor_ = readPwmFloor(path);
            if (floor_ < 0) {
                floor_ = kPwmFloorGuess;
                ALOGI("colour: device.json gives no panels.pwm_floor; DC dimming keeps %.2f", floor_);
            }
        }
        return floor_;
    }

    void writeColourFile(const std::string& text) {
        if (options_.colourFile.empty() || text == colourFileText_) return;
        thimsy::AtomicWriteOptions o;
        o.mode = 0644;
        o.durable = false;  // /run is tmpfs
        std::string err;
        if (thimsy::writeFileAtomic(options_.colourFile, text, o, &err)) {
            colourFileText_ = text;
        } else {
            ALOGW("colour: could not write %s: %s", options_.colourFile.c_str(), err.c_str());
        }
    }

    static std::string signature(const android::nanocolour::Matrix3& m, bool identity) {
        if (identity) return "identity";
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
        if (identity) return "identity";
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
    bool released_ = false;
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
        } else if (strcmp(gp.name, "GAMMA_LUT_SIZE") == 0) {
            lutSize = values[i] <= 0xffffffffULL ? (uint32_t)values[i] : 0;
        }
    }
    // A table of under two entries is no ramp.
    if (out.gammaProp != 0 && lutSize >= 2) {
        out.lutSize = lutSize;
    } else {
        out.gammaProp = 0;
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
