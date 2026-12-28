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

// The Linux display (display/Display.h) over a recording Kms, on a scratch property store, and
// readPanelOrientation (display/PanelOrientation.cpp) over a fake ioctl. The output (DISP-OUT): the
// connector the session names, what Nano publishes, the dock notice's ask, findConnector over a fake
// card's connectors and the output's mode pick. DISPLAY-2: the refresh lock's keys and mode pick, and
// the colour over a fake card's CRTC properties (the capability, what is set at the first present
// and on a change, the plane hook's file, DC Dimming Emulation's floor on a scratch backlight).

#include "display/Display.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <android/log.h>
#include <drm.h>
#include <drm_fourcc.h>
#include <drm_mode.h>

#include <cutils/properties.h>

#include "NanoCanvasTurn.h"
#include "compat_test_util.h"

using namespace nanolinux::display;

namespace {

// Records every call as one word; "rot=<deg>" for setRotationDeg, "turn=<deg>" for a setHomeTurnDeg
// that turns (0, the default, is not a word). The panel's flips read after a splash or a take-back are
// not a word either: `flips` has the last, "<on the panel> <install turn>", and only an overlay's, which
// splashes nothing, is one.
struct Recorder {
    std::vector<std::string> calls;
    bool active = true;
    bool splashFindsDisplay = true;
    int splashesWithout = 0;  // the first splashes that find none (a panel whose driver is late)
    bool takeBackOk = true;
    int takeBackTimeout = -1;
    std::string orientation;
    int homeTurn = -1;  // the last setHomeTurnDeg; -1: none
    std::string flips;  // the last readPanelFlips
    bool splashed = false;
    std::string output;       // the last useOutput
    std::string panelMain;    // what the splash or the take-back lit: the main panel of two, else ""
    bool outputLights = true;  // a named output lights at the splash and the take-back
    // DISPLAY-2: the card's fd (-1: no colour calls at all), the lit CRTCs, the frame hook set.
    int fd = -1;
    int lockHz = -1;  // the last lockRefresh; -1: none
    std::vector<Kms::LitCrtc> crtcs;
    void (*hook)() = nullptr;
    std::vector<std::string> boot;  // the boot picture's calls: a status key, "over"
    void (*stopHook)() = nullptr;    // run by stop() while the card is still Nano's, as drmStop does
    std::function<void()> onSplash;  // what the session does meanwhile
    bool expects = false;     // expectPicture, as the splash found it
    bool expected = false;
    int over = 0;             // planes the splash finds over Nano's picture
    int refuses = 0;          // times pictureOff is refused
    int offs = 0;             // times it was asked

    std::string joined() const {
        std::string s;
        for (const std::string& c : calls) s += (s.empty() ? "" : " ") + c;
        return s;
    }
};

class FakeKms : public Kms {
 public:
    explicit FakeKms(Recorder* r) : r_(r) {}
    void earlySplash(int fd) override {
        r_->calls.push_back("splash(" + std::to_string(fd) + ")");
        r_->active = r_->splashFindsDisplay && r_->splashesWithout-- <= 0;
        r_->splashed = true;
        r_->expected = r_->expects;
        r_->flips.clear();   // the splash reads the keys afresh
        if (r_->onSplash) r_->onSplash();
    }
    void useOutput(const std::string& connector) override {
        if (!connector.empty()) r_->calls.push_back("use(" + connector + ")");
        r_->output = connector;
    }
    bool onOutput() const override {
        r_->calls.push_back("onOutput");
        return r_->active && !r_->output.empty() && r_->outputLights;
    }
    void finishGpu() override { r_->calls.push_back("finish"); }
    bool active() const override { return r_->active; }
    void setRotationDeg(int deg) override { r_->calls.push_back("rot=" + std::to_string(deg)); }
    void setHomeTurnDeg(int deg) override {
        r_->homeTurn = deg;
        if (deg != 0) r_->calls.push_back("turn=" + std::to_string(deg));
    }
    void readPanelFlips(bool onPanel, int installDeg) override {
        r_->flips = std::string(onPanel ? "panel " : "monitor ") + std::to_string(installDeg);
        if (!r_->splashed) r_->calls.push_back(std::string("panelFlips=") + (onPanel ? "1" : "0"));
    }
    std::string panelOrientation() override {
        r_->calls.push_back("orientation");
        return r_->orientation;
    }
    void waitForFlips() override { r_->calls.push_back("flips"); }
    void rememberInstallMatrix() override { r_->calls.push_back("matrix"); }
    void rebuildMatrix() override { r_->calls.push_back("rebuild"); }
    void stop() override {
        if (r_->active && r_->stopHook != nullptr) r_->stopHook();
        r_->calls.push_back("stop");
        r_->active = false;
    }
    bool takeBack(int timeoutMs) override {
        r_->calls.push_back("takeBack");
        r_->takeBackTimeout = timeoutMs;
        r_->splashed = true;
        r_->flips.clear();   // its own splash read them
        if (r_->takeBackOk) r_->active = true;
        return r_->takeBackOk;
    }
    std::string panelMain() const override { return r_->panelMain; }  // not a word: a read
    int fd() const override { return r_->fd; }
    std::vector<LitCrtc> litCrtcs() const override { return r_->active ? r_->crtcs : std::vector<LitCrtc>(); }
    void lockRefresh(uint32_t hz) override {
        r_->lockHz = (int)hz;
        if (hz != 0) r_->calls.push_back("lock(" + std::to_string(hz) + ")");  // none: not a word
    }
    void setFrameHook(void (*hook)()) override { r_->hook = hook; }
    void bootStatus(const char* key) override { r_->boot.push_back(key); }
    void bootPictureOver() override { r_->boot.push_back("over"); }
    void expectPicture(bool left) override { r_->expects = left; }
    bool pictureOver() const override { return r_->over > 0; }
    bool pictureOff() override {
        r_->offs++;
        if (r_->refuses > 0) {
            r_->refuses--;
            return false;
        }
        r_->over = 0;
        return true;
    }
    void setStopHook(void (*hook)()) override { r_->stopHook = hook; }

 private:
    Recorder* r_;
};

bool alwaysSf() { return true; }

int64_t gNowMs = 1000;  // the display's clock (Options::nowMs)
int64_t fakeNowMs() { return gNowMs; }

// The log sink is process-wide and holds references to the test's locals: put back however it ends.
struct LogSinkGuard {
    ~LogSinkGuard() { nanocompat::setLogSink(nullptr); }
};

class DisplayTest : public compat_test::StoreTest {
 protected:
    std::unique_ptr<nanoplat::Display> make() {
        Options o;
        o.fbconRotatePath = fbcon;
        // DISPLAY-2: nothing outside the scratch folder (the colour tests fill these in).
        o.ioctl = ioctlFn;
        o.backlightDir = dir_ / "backlight";
        o.ledBacklightDir = dir_ / "leds-lcd-backlight";
        o.colourFile = dir_ / "colour";
        o.deviceJson = dir_ / "device.json";
        o.splashWaitMs = splashWaitMs;
        o.nowMs = realClock ? nullptr : fakeNowMs;
        o.overlayThread = overlayThread;
        return create(std::unique_ptr<Kms>(new FakeKms(&rec)), o);
    }
    void writeFbcon(const char* text) {
        FILE* f = fopen(fbcon.c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs(text, f);
        fclose(f);
    }
    Recorder rec;
    std::string fbcon = dir_ / "fbcon-rotate";  // absent unless a test writes it
    IoctlFn ioctlFn = nullptr;                  // the colour tests' fake card
    int splashWaitMs = 0;                       // one splash, unless a test waits for a late panel
    bool realClock = false;
    bool overlayThread = false;                 // the overlay's colour thread: the tests tick themselves
};

TEST(LinuxDisplayRotation, Sources) {
    EXPECT_EQ(rotationFromPanelOrientation("Normal"), 0);
    EXPECT_EQ(rotationFromPanelOrientation("Right Side Up"), 90);
    EXPECT_EQ(rotationFromPanelOrientation("Upside Down"), 180);
    EXPECT_EQ(rotationFromPanelOrientation("Left Side Up"), 270);
    EXPECT_EQ(rotationFromPanelOrientation(""), -1);
    EXPECT_EQ(rotationFromPanelOrientation("right side up"), -1);
    EXPECT_EQ(rotationFromFbcon("0\n"), 0);
    EXPECT_EQ(rotationFromFbcon("1\n"), 90);
    EXPECT_EQ(rotationFromFbcon(" 2"), 180);
    EXPECT_EQ(rotationFromFbcon("3"), 270);
    EXPECT_EQ(rotationFromFbcon("4"), -1);
    EXPECT_EQ(rotationFromFbcon(""), -1);
    EXPECT_EQ(rotationFromDegrees("90"), 90);
    EXPECT_EQ(rotationFromDegrees("270\n"), 270);
    EXPECT_EQ(rotationFromDegrees("0"), 0);
    EXPECT_EQ(rotationFromDegrees("45"), -1);
    EXPECT_EQ(rotationFromDegrees(""), -1);
    EXPECT_EQ(rotationFromSfOrientation("ORIENTATION_90"), 90);
    EXPECT_EQ(rotationFromSfOrientation("ORIENTATION_180\n"), 180);
    EXPECT_EQ(rotationFromSfOrientation("ORIENTATION_270"), 270);
    EXPECT_EQ(rotationFromSfOrientation("ORIENTATION_0"), 0);
    EXPECT_EQ(rotationFromSfOrientation("sideways"), 0);  // as drmEarlySplash reads it
}

TEST(LinuxDisplayCreate, NeedsKms) { EXPECT_TRUE(create(nullptr) == nullptr); }

TEST_F(DisplayTest, StartScanoutAlwaysTakesThePanel) {
    std::unique_ptr<nanoplat::Display> d = make();
    rec.orientation = "Normal";
    // The firmware's reasons to leave the panel to SurfaceFlinger don't exist on Linux.
    EXPECT_EQ(d->startScanout(-1, false, alwaysSf), -1);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=0");
}

TEST_F(DisplayTest, StartScanoutPassesTheEarlyFd) {
    std::unique_ptr<nanoplat::Display> d = make();
    rec.orientation = "Normal";
    EXPECT_EQ(d->startScanout(7, false, nullptr), -1);  // drmEarlySplash owns the fd
    EXPECT_EQ(rec.calls.at(0), "splash(7)");
}

TEST_F(DisplayTest, TheOverlayProcessNeverTakesTheCard) {
    // `nano --overlay` (OVERLAY-NANO): the game is DRM master; no splash, no output key written.
    // On a monitor the panel's flips stay off, as at the home's splash.
    std::unique_ptr<nanoplat::Display> d = make();
    property_set("sys.thimsy.display.shown", "HDMI-A-1");
    EXPECT_EQ(d->startScanout(-1, true, nullptr), -1);
    EXPECT_EQ(rec.joined(), "panelFlips=0");
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("sys.thimsy.display.shown", v, "");
    EXPECT_STREQ(v, "HDMI-A-1");   // the home's, left alone
    EXPECT_FALSE(d->releaseForChild());
}

// The overlay reads the panel's flip keys at startScanout, as the splash reads them for the home,
// so its canvas over a game is flipped as the home is. What the home last showed on says panel or
// monitor; unset is the panel, the default output.
TEST_F(DisplayTest, TheOverlayReadsThePanelFlipsOnThePanel) {
    property_set("sys.thimsy.display.shown", "panel");
    make()->startScanout(-1, true, nullptr);
    EXPECT_EQ(rec.joined(), "panelFlips=1");
    rec.calls.clear();
    property_set("sys.thimsy.display.shown", "");
    make()->startScanout(-1, true, nullptr);
    EXPECT_EQ(rec.joined(), "panelFlips=1");
}

TEST_F(DisplayTest, NoDisplayNoRotation) {
    std::unique_ptr<nanoplat::Display> d = make();
    rec.splashFindsDisplay = false;
    EXPECT_EQ(d->startScanout(-1, false, nullptr), -1);
    EXPECT_EQ(rec.joined(), "splash(-1)");
    EXPECT_FALSE(d->releaseForChild());
}

// A cold boot where the panel's driver comes up after Nano: the splash is tried again, on a card opened
// anew, and the panel is lit as at a first splash.
TEST_F(DisplayTest, APanelThatComesUpAfterNanoIsLit) {
    splashWaitMs = 1000;
    rec.splashesWithout = 2;
    rec.orientation = "Right Side Up";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(7, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(7) splash(-1) splash(-1) orientation rot=90");
    EXPECT_TRUE(homeScreen().shown);
}

// The late card has a monitor on it: the session names it while Nano waits.
TEST_F(DisplayTest, AMonitorNamedWhileNanoWaitsIsLit) {
    splashWaitMs = 1000;
    rec.splashesWithout = 1;
    rec.onSplash = [] { property_set("sys.thimsy.display.output", "HDMI-A-1"); };
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) use(HDMI-A-1) splash(-1) onOutput rot=0");
    EXPECT_TRUE(homeScreen().onOutput);
}

// No screen at all: the tries end, and Nano with them (NanoMenu::readyToRun).
TEST_F(DisplayTest, TheWaitForAPanelEnds) {
    splashWaitMs = 200;
    rec.splashFindsDisplay = false;
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) splash(-1) splash(-1)");
    EXPECT_FALSE(homeScreen().shown);
}

TEST_F(DisplayTest, RotationFromThePanelOrientationFirst) {
    writeFbcon("3\n");
    property_set("ro.thimsy.device.panel.rotation", "180");
    rec.orientation = "Right Side Up";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=90");
}

// The RG ARC-D's first start (CU-ARCD-1): every picture of Nano's was mirrored on its panel, which is
// mounted turned, because the scanout's y-flip was left out there. The flips are read for the install
// turn after the splash, again after a take-back, and by the overlay over a game; never on a monitor.
TEST_F(DisplayTest, ATurnedPanelTakesTheScanoutFlip) {
    EXPECT_FALSE(nanolinux::display::turnedPanelFlipsV(0));    // the shared matrix has it at 0
    EXPECT_TRUE(nanolinux::display::turnedPanelFlipsV(90));
    EXPECT_TRUE(nanolinux::display::turnedPanelFlipsV(180));
    EXPECT_TRUE(nanolinux::display::turnedPanelFlipsV(270));
    EXPECT_FALSE(nanolinux::display::turnedPanelFlipsV(360));
    rec.orientation = "Right Side Up";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.flips, "panel 90");
    ASSERT_TRUE(d->releaseForChild());
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.flips, "panel 90");
}

TEST_F(DisplayTest, TheOverlayTakesTheTurnedPanelsFlip) {
    property_set("sys.thimsy.display.shown", "panel");
    property_set("sys.thimsy.display.rotation", "90");   // as the home left it
    make()->startScanout(-1, true, nullptr);
    EXPECT_EQ(rec.flips, "panel 90");
    property_set("sys.thimsy.display.shown", "HDMI-A-1");
    property_set("sys.thimsy.display.rotation", "0");
    make()->startScanout(-1, true, nullptr);
    EXPECT_EQ(rec.flips, "monitor 0");
    property_set("sys.thimsy.display.shown", "");
    property_set("sys.thimsy.display.rotation", "");
}

TEST_F(DisplayTest, RotationFromDeviceJsonWithoutTheProperty) {
    writeFbcon("3\n");
    property_set("ro.thimsy.device.panel.rotation", "90");
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=90");
}

TEST_F(DisplayTest, FbconZeroDoesNotBeatDeviceJson) {
    // A DSI panel with no orientation property: the kernel's fbcon hint reads 0 too.
    writeFbcon("0\n");
    property_set("ro.thimsy.device.panel.rotation", "270");
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=270");
}

TEST_F(DisplayTest, RotationFromFbconLast) {
    writeFbcon("3\n");
    property_set("ro.thimsy.device.panel.rotation", "garbage");
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=270");
}

TEST_F(DisplayTest, DrmSourceNamedExplicitly) {
    property_set("ro.thimsy.device.panel.rotation_source", "drm-panel-orientation");
    property_set("ro.thimsy.device.panel.rotation", "90");
    rec.orientation = "Normal";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=0");
}

TEST_F(DisplayTest, DeviceJsonSourceOverridesDrmNormal) {
    property_set("ro.thimsy.device.panel.rotation_source", "device-json");
    property_set("ro.thimsy.device.panel.rotation", "270");
    writeFbcon("1\n");
    rec.orientation = "Normal";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) rot=270");  // the property is not even read
}

TEST_F(DisplayTest, DeviceTreeSourceFallsBackToDrm) {
    property_set("ro.thimsy.device.panel.rotation_source", "device-tree");
    rec.orientation = "Upside Down";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=180");
}

TEST_F(DisplayTest, DeviceTreeSourceOverridesDrmNormal) {
    property_set("ro.thimsy.device.panel.rotation_source", "device-tree");
    property_set("ro.thimsy.device.panel.rotation", "270");
    rec.orientation = "Normal";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) rot=270");
}

TEST_F(DisplayTest, FbconSourceFirst) {
    property_set("ro.thimsy.device.panel.rotation_source", "fbcon");
    property_set("ro.thimsy.device.panel.rotation", "270");
    writeFbcon("1\n");
    rec.orientation = "Left Side Up";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) rot=90");
}

TEST_F(DisplayTest, FbconSourceThenDeviceJson) {
    property_set("ro.thimsy.device.panel.rotation_source", "fbcon");
    property_set("ro.thimsy.device.panel.rotation", "270");
    rec.orientation = "Right Side Up";
    make()->startScanout(-1, false, nullptr);  // no fbcon file
    EXPECT_EQ(rec.joined(), "splash(-1) rot=270");
}

TEST_F(DisplayTest, UnknownSourceUsesTheDefaultOrder) {
    property_set("ro.thimsy.device.panel.rotation_source", "drm");
    property_set("ro.thimsy.device.panel.rotation", "90");
    rec.orientation = "Upside Down";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=180");
}

TEST_F(DisplayTest, RotationZeroWithNoSource) {
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=0");
}

TEST_F(DisplayTest, SurfaceFlingerPropertyWins) {
    property_set("ro.surface_flinger.primary_display_orientation", "ORIENTATION_270");
    rec.orientation = "Right Side Up";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1)");  // drmEarlySplash applied it
    ASSERT_TRUE(d->releaseForChild());
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "splash(-1) finish flips matrix stop takeBack");
}

TEST_F(DisplayTest, HandOffOrder) {
    std::unique_ptr<nanoplat::Display> d = make();
    rec.orientation = "Left Side Up";
    d->startScanout(-1, false, nullptr);
    rec.calls.clear();
    ASSERT_TRUE(d->releaseForChild());
    EXPECT_EQ(rec.joined(), "finish flips matrix stop");
    EXPECT_FALSE(d->releaseForChild());  // already released: nothing more is called
    EXPECT_EQ(rec.joined(), "finish flips matrix stop");
    rec.calls.clear();
    ASSERT_TRUE(d->reacquire());
    // The re-splash re-read the orientation property; the chosen rotation is put back, not chosen again.
    EXPECT_EQ(rec.joined(), "takeBack rot=270");
    EXPECT_EQ(rec.takeBackTimeout, 8000);
    rec.calls.clear();
    EXPECT_TRUE(d->reacquire());  // not released: only reports whether the panel is Nano's
    EXPECT_EQ(rec.joined(), "");
}

TEST_F(DisplayTest, ReacquireFailureCanBeRetried) {
    std::unique_ptr<nanoplat::Display> d = make();
    rec.orientation = "Normal";
    d->startScanout(-1, false, nullptr);
    ASSERT_TRUE(d->releaseForChild());
    rec.calls.clear();
    rec.takeBackOk = false;
    EXPECT_FALSE(d->reacquire());
    rec.takeBackOk = true;
    EXPECT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "takeBack takeBack rot=0");
}

TEST_F(DisplayTest, ReleaseNeedsThePanel) {
    std::unique_ptr<nanoplat::Display> d = make();
    rec.active = false;
    EXPECT_FALSE(d->releaseForChild());
    EXPECT_EQ(rec.joined(), "");
    EXPECT_FALSE(d->reacquire());
}

// At a launch, threadLoop's exit path has already stopped the display (drmStop): the release finds
// the panel free and says so without a warning; only a panel Nano never had is a warning.
TEST_F(DisplayTest, APanelTheMenuStoppedIsNotAWarning) {
    std::vector<std::pair<int, std::string>> lines;
    LogSinkGuard guard;
    nanocompat::setLogSink([&](int prio, const char* tag, const char* msg) {
        if (strcmp(tag, "ThimsyDisplay") == 0) lines.emplace_back(prio, msg);
    });
    auto warnings = [&] {
        int n = 0;
        for (const auto& l : lines) n += l.first >= ANDROID_LOG_WARN;
        return n;
    };
    {
        std::unique_ptr<nanoplat::Display> d = make();
        rec.orientation = "Normal";
        d->startScanout(-1, false, nullptr);
        rec.active = false;  // the menu's drmStop
        lines.clear();
        EXPECT_FALSE(d->releaseForChild());
        EXPECT_EQ(warnings(), 0);
        ASSERT_EQ(lines.size(), 1u);
        EXPECT_NE(lines[0].second.find("already free"), std::string::npos) << lines[0].second;
    }
    {
        rec.splashFindsDisplay = false;
        std::unique_ptr<nanoplat::Display> d = make();
        d->startScanout(-1, false, nullptr);
        lines.clear();
        EXPECT_FALSE(d->releaseForChild());
        EXPECT_EQ(warnings(), 1);
    }
}

std::string propOr(const char* key, const char* def = "<unset>") {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, def);
    return v;
}

// DUAL-PANEL (CU-DUAL-PANEL-5): the main panel's name for the session is what is lit now. The
// take-back lights the displays anew, so a dock or an undock during a game changes it (review of
// #81: it was written at the splash alone, and stayed as the boot found it).
TEST_F(DisplayTest, PanelMainFollowsTheTakeBack) {
    property_set(kPanelMainConnectorKey, "DSI-9");  // an earlier Nano's
    rec.panelMain = "DSI-2";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr(kPanelMainConnectorKey, ""), "DSI-2");
    ASSERT_TRUE(d->releaseForChild());
    rec.panelMain = "";  // docked during the game: Nano comes back on the monitor
    rec.takeBackOk = false;
    EXPECT_FALSE(d->reacquire());
    EXPECT_EQ(propOr(kPanelMainConnectorKey, ""), "DSI-2");  // nothing lit yet: left as it was
    rec.takeBackOk = true;
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(propOr(kPanelMainConnectorKey, ""), "");
    ASSERT_TRUE(d->releaseForChild());
    rec.panelMain = "DSI-2";  // undocked during the next one: both panels again
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(propOr(kPanelMainConnectorKey, ""), "DSI-2");
}

// A panel that lights late in the boot window (drmRescanDisplays): the splash wrote panel_main
// for the one panel then up, and the rescan's hook republishes it for the two now lit, instead
// of waiting for the next take-back.
TEST_F(DisplayTest, PanelMainFollowsALatePanel) {
    rec.panelMain = "";   // one panel at the splash
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr(kPanelMainConnectorKey, ""), "");
    rec.panelMain = "DSI-2";   // the second panel lit late
    publishPanelMainNow();
    EXPECT_EQ(propOr(kPanelMainConnectorKey, ""), "DSI-2");
    // With a child in front the card is not Nano's: nothing is republished.
    ASSERT_TRUE(d->releaseForChild());
    rec.panelMain = "";
    publishPanelMainNow();
    EXPECT_EQ(propOr(kPanelMainConnectorKey, ""), "DSI-2");
}

// The overlay process holds no card: the key is the home's.
TEST_F(DisplayTest, PanelMainIsNotTheOverlaysToWrite) {
    property_set(kPanelMainConnectorKey, "DSI-2");
    rec.panelMain = "";
    std::unique_ptr<nanoplat::Display> d = make();
    EXPECT_EQ(d->startScanout(-1, true, nullptr), -1);
    (void)d->reacquire();  // not released: lights nothing, writes nothing
    publishPanelMainNow();
    EXPECT_EQ(propOr(kPanelMainConnectorKey, ""), "DSI-2");
}

// --- What Dual Screen's second screen asks (homeScreen, SecondScreenSeam.cpp) ----------------------

TEST_F(DisplayTest, TheHomesScreenAsTheSecondScreenSeesIt) {
    std::unique_ptr<nanoplat::Display> d = make();
    EXPECT_FALSE(homeScreen().shown);  // nothing started
    d->startScanout(-1, false, nullptr);
    HomeScreen h = homeScreen();
    EXPECT_TRUE(h.shown);
    EXPECT_FALSE(h.onOutput);
    EXPECT_FALSE(h.overlay);
    EXPECT_EQ(h.splashes, 1u);
    ASSERT_TRUE(d->releaseForChild());
    EXPECT_FALSE(homeScreen().shown);  // the child's
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    ASSERT_TRUE(d->reacquire());
    h = homeScreen();
    EXPECT_TRUE(h.shown);
    EXPECT_TRUE(h.onOutput);
    EXPECT_EQ(h.splashes, 2u);  // the take-back turned the second screen off: it is lit again
    d.reset();
    EXPECT_FALSE(homeScreen().shown);
}

// The overlay process says it is one, or the second screen over a game takes the home's path, which
// wants a home that shows: the Quick Menu's and the Control Center's screen then stays dark.
TEST_F(DisplayTest, TheOverlayProcessSaysItIsTheOverlay) {
    std::unique_ptr<nanoplat::Display> d = make();
    EXPECT_FALSE(homeScreen().overlay);
    d->startScanout(-1, true, nullptr);
    const HomeScreen h = homeScreen();
    EXPECT_TRUE(h.overlay);
    EXPECT_FALSE(h.shown);  // the game's
    EXPECT_FALSE(h.onOutput);
    EXPECT_EQ(h.splashes, 0u);
    d.reset();
    EXPECT_FALSE(homeScreen().overlay);
}

// The dock notice's ask (W37-screen, DISP-OUT): kept, read back, and handed to the session through
// sys.thimsy.display.panel_notice; no Kms call (the session names the panel and Nano starts again
// there), and not the firmware's sys.gammaos.display.panel_notice (Android's screen arrangement's).
TEST_F(DisplayTest, PanelAskForANoticeIsKept) {
    std::unique_ptr<nanoplat::Display> d = make();
    EXPECT_FALSE(d->panelAskedForNotice());
    d->askPanelForNotice(true);
    EXPECT_TRUE(d->panelAskedForNotice());
    EXPECT_EQ(propOr("sys.thimsy.display.panel_notice"), "1");
    d->askPanelForNotice(false);
    EXPECT_FALSE(d->panelAskedForNotice());
    EXPECT_EQ(propOr("sys.thimsy.display.panel_notice", ""), "");
    EXPECT_EQ(rec.joined(), "");
    EXPECT_EQ(propOr("sys.gammaos.display.panel_notice"), "<unset>");
}

// The home left with the ask standing (a game started from under the notice): the overlay's process,
// another one, sees it and gives the panel back, as on Android.
TEST_F(DisplayTest, TheOverlayGivesBackThePanelTheHomeAskedFor) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, true, nullptr);
    EXPECT_FALSE(d->panelAskedForNotice());
    property_set("sys.thimsy.display.panel_notice", "1");   // the home's
    EXPECT_TRUE(d->panelAskedForNotice());
    d->askPanelForNotice(false);
    EXPECT_FALSE(d->panelAskedForNotice());
    EXPECT_EQ(propOr("sys.thimsy.display.panel_notice", ""), "");
}

// --- The output (DISP-OUT) -------------------------------------------------------------------------

TEST_F(DisplayTest, NoOutputNamedShowsOnThePanel) {
    std::unique_ptr<nanoplat::Display> d = make();
    rec.orientation = "Right Side Up";
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=90");  // no output asked for, none read
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");
    EXPECT_EQ(propOr("sys.gammaos.display.arranged", ""), "");  // no monitor in the arrangement
}

// ORIENT (W40-D4a): the overlay process turns the Quick Menu by what Nano publishes.
TEST_F(DisplayTest, TheRotationIsPublishedForTheOverlay) {
    rec.orientation = "Right Side Up";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.rotation"), "90");
}

TEST_F(DisplayTest, TheSurfaceFlingerRotationIsPublished) {
    property_set("ro.surface_flinger.primary_display_orientation", "ORIENTATION_270");
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.rotation"), "270");
}

TEST_F(DisplayTest, AnOutputPublishesNoRotation) {
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    property_set("sys.thimsy.display.docked", "1");
    property_set("sys.thimsy.display.rotation", "90");  // an earlier Nano's, on the panel
    rec.orientation = "Right Side Up";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.rotation"), "0");
}

// ORIENT (W40-D4b): the Screen Orientation row turns the home on the panel, after its rotation.
// Auto with no Accel turn published reads as Landscape (IIO-ACCEL's turn is the next test).
TEST_F(DisplayTest, TheScreenOrientationTurnsTheHome) {
    const struct { const char* row; int turn; } rows[] = {
        {"landscape", 0}, {"rev_landscape", 180}, {"portrait", 270}, {"rev_portrait", 90}, {"auto", 0}, {"", 0},
    };
    for (const auto& r : rows) {
        SCOPED_TRACE(r.row);
        property_set("persist.gammaos.nano.orientation", r.row);
        rec.calls.clear();
        rec.orientation = "Right Side Up";
        make()->startScanout(-1, false, nullptr);
        EXPECT_EQ(rec.homeTurn, r.turn);
        EXPECT_EQ(propOr("sys.thimsy.display.home_turn"), std::to_string(r.turn));
        EXPECT_EQ(rec.joined(), r.turn == 0 ? std::string("splash(-1) orientation rot=90")
                                            : "splash(-1) orientation rot=90 turn=" + std::to_string(r.turn));
        // The overlay over a game keeps the panel's own rotation: the game is not turned by the row.
        EXPECT_EQ(propOr("sys.thimsy.display.rotation"), "90");
    }
}

// IIO-ACCEL: Auto takes the session Accel module's turn, and the turn shown is published
// for it (sys.thimsy.display.home_turn); a monitor is never turned, Auto included.
TEST_F(DisplayTest, AutoTurnsTheHomeByTheAccelerometer) {
    property_set("persist.gammaos.nano.orientation", "auto");
    for (const char* accel : {"0", "90", "180", "270", "45", ""}) {
        SCOPED_TRACE(accel);
        property_set("sys.thimsy.accel.turn", accel);
        rec.calls.clear();
        rec.orientation = "Right Side Up";
        make()->startScanout(-1, false, nullptr);
        const int turn = accel[0] ? atoi(accel) : 0;
        const int want = turn == 45 ? 0 : turn;   // not a quarter turn: Landscape
        EXPECT_EQ(rec.homeTurn, want);
        EXPECT_EQ(propOr("sys.thimsy.display.home_turn"), std::to_string(want));
        EXPECT_EQ(propOr("sys.thimsy.display.rotation"), "90");   // the panel's own, for the overlay
    }
    // Docked, Auto does not turn the monitor, and home_turn says so.
    property_set("sys.thimsy.accel.turn", "270");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    property_set("sys.thimsy.display.docked", "1");
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.homeTurn, 0);
    EXPECT_EQ(propOr("sys.thimsy.display.home_turn"), "0");
}

// IIO-ACCEL: a take-back (the monitor re-splash, a route move) reads Auto's turn again and
// publishes it, so the Accel module does not restart Nano for a turn the home already shows;
// NanoMenu takes the size again on that path (monitorOutputTick).
TEST_F(DisplayTest, AutoReadsTheTurnAgainAtATakeBack) {
    property_set("persist.gammaos.nano.orientation", "auto");
    property_set("sys.thimsy.accel.turn", "0");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.home_turn"), "0");
    property_set("sys.thimsy.accel.turn", "270");   // turned while the child held the panel
    ASSERT_TRUE(d->releaseForChild());
    rec.calls.clear();
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.homeTurn, 270);
    EXPECT_EQ(propOr("sys.thimsy.display.home_turn"), "270");
    EXPECT_EQ(rec.joined(), "takeBack rot=0 turn=270 rebuild");  // drawn with the new turn too
}

TEST_F(DisplayTest, TheScreenOrientationKeepsItsTurnAfterAGame) {
    property_set("persist.gammaos.nano.orientation", "portrait");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    rec.calls.clear();
    ASSERT_TRUE(d->releaseForChild());
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "finish flips matrix stop takeBack rot=0 turn=270");
}

TEST_F(DisplayTest, AMonitorIsNotTurnedByTheScreenOrientation) {
    property_set("persist.gammaos.nano.orientation", "portrait");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    property_set("sys.thimsy.display.docked", "1");
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.homeTurn, 0);
    EXPECT_EQ(rec.joined(), "use(HDMI-A-1) splash(-1) onOutput rot=0");
}

// An earlier Nano's value is cleared before the splash, so the session never takes it for this one's.
TEST_F(DisplayTest, AnEarlierNanosShownIsCleared) {
    property_set("sys.thimsy.display.shown", "HDMI-A-1");
    rec.splashFindsDisplay = false;
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.shown", ""), "");
}

TEST_F(DisplayTest, PanelNamedIsThePanels) {
    property_set("sys.thimsy.display.output", "panel");
    rec.orientation = "Normal";
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=0");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");
}

TEST_F(DisplayTest, NamedOutputIsShownUnturned) {
    property_set("sys.thimsy.display.output", " HDMI-A-1\n");  // trimmed
    property_set("sys.thimsy.display.docked", "1");
    property_set("ro.thimsy.device.panel.rotation", "90");
    rec.orientation = "Right Side Up";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    // The panel's rotation is not even looked for: a monitor is never turned.
    EXPECT_EQ(rec.joined(), "use(HDMI-A-1) splash(-1) onOutput rot=0");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "HDMI-A-1");
    EXPECT_EQ(propOr("sys.gammaos.display.arranged"), "docked");
    // The hand-off and the take-back keep the output and its rotation.
    rec.calls.clear();
    ASSERT_TRUE(d->releaseForChild());
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "finish flips matrix stop takeBack onOutput rot=0");
    EXPECT_EQ(rec.output, "HDMI-A-1");
}

TEST_F(DisplayTest, AnOutputThatDoesNotLightFallsBackToThePanel) {
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    property_set("sys.thimsy.display.docked", "1");
    rec.outputLights = false;
    rec.orientation = "Left Side Up";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "use(HDMI-A-1) splash(-1) onOutput orientation rot=270");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");  // the session sees it did not light
    EXPECT_EQ(propOr("sys.gammaos.display.arranged", ""), "");
}

TEST_F(DisplayTest, AnOutputLostAtTheTakeBackTurnsToThePanel) {
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    rec.orientation = "Upside Down";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    ASSERT_TRUE(d->releaseForChild());
    rec.calls.clear();
    rec.outputLights = false;  // unplugged while the child ran: the re-splash lit the panels
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "takeBack onOutput orientation rot=180 rebuild");  // the panel's matrix again
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");
    EXPECT_EQ(propOr("sys.gammaos.display.arranged", ""), "");
}

// A Nano started again on the panel for a dock notice: it reads the ask an earlier Nano left, and the
// arrangement is the one Android's docked notice has (mirror), so dockArrangeWaiting does not wait.
TEST_F(DisplayTest, OnThePanelForADockNotice) {
    property_set("sys.thimsy.display.panel_notice", "1");
    property_set("sys.thimsy.display.docked", "1");
    property_set("sys.thimsy.display.output", "panel");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_TRUE(d->panelAskedForNotice());
    EXPECT_EQ(propOr("sys.gammaos.display.arranged"), "mirror");
    // Given back: the key clears and the session names the monitor again; this Nano's arrangement
    // stays until the next one lights the monitor (a launch waits for it meanwhile, as on Android).
    d->askPanelForNotice(false);
    EXPECT_EQ(propOr("sys.thimsy.display.panel_notice", ""), "");
    EXPECT_EQ(propOr("sys.gammaos.display.arranged"), "mirror");
}

// --- The live retarget (W40-D7c, CU-W40-D7-3) ------------------------------------------------------

TEST_F(DisplayTest, ANewOutputIsFollowedInPlace) {
    property_set("ro.thimsy.device.panel.rotation", "90");
    property_set("ro.thimsy.device.panel.rotation_source", "device-json");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_FALSE(followRoute());  // nothing named since
    EXPECT_FALSE(routePending());
    // Docked: the session names the monitor. Nano gives the panel up and takes the monitor, unturned,
    // with the matrix built again for it.
    rec.calls.clear();
    property_set("sys.thimsy.display.docked", "1");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    EXPECT_TRUE(routePending());
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(rec.joined(), "finish flips matrix stop use(HDMI-A-1) takeBack onOutput rot=0 rebuild");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "HDMI-A-1");
    EXPECT_EQ(propOr("sys.gammaos.display.arranged"), "docked");
    EXPECT_FALSE(routePending());
    EXPECT_FALSE(followRoute());
    // Unplugged: the panel again, at its rotation.
    rec.calls.clear();
    property_set("sys.thimsy.display.docked", "0");
    property_set("sys.thimsy.display.output", "panel");
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(rec.joined(), "finish flips matrix stop takeBack rot=90 rebuild");
    EXPECT_EQ(rec.output, "");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");
    EXPECT_EQ(propOr("sys.gammaos.display.arranged", ""), "");
}

TEST_F(DisplayTest, TheSameOutputNamedAgainMovesNothing) {
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    rec.calls.clear();
    property_set("sys.thimsy.display.output", "panel");
    property_set("sys.thimsy.display.output", "HDMI-A-1");  // back before a frame ran
    EXPECT_FALSE(followRoute());
    EXPECT_EQ(rec.joined(), "");
}

TEST_F(DisplayTest, AMoveWaitsForTheWake) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    property_set("sys.thimsy.power.state", "sleeping");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    EXPECT_FALSE(routePending());  // no frames kept coming while asleep
    EXPECT_FALSE(followRoute());
    property_set("sys.thimsy.power.state", "awake");
    EXPECT_TRUE(routePending());
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "HDMI-A-1");
}

// Asleep, the handheld goes from the desk's dock to the TV's: the same connector's name is back before a
// frame runs. The monitor is lit again, so its own mode is picked, and only this once.
TEST_F(DisplayTest, AMonitorSwappedWhileAsleepIsLitAgain) {
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    rec.calls.clear();
    property_set("sys.thimsy.power.state", "sleeping");
    property_set("sys.thimsy.display.output", "panel");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    EXPECT_FALSE(followRoute());
    EXPECT_EQ(rec.joined(), "");
    property_set("sys.thimsy.power.state", "awake");
    EXPECT_TRUE(routePending());
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(rec.joined(), "finish flips matrix stop takeBack onOutput rot=0");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "HDMI-A-1");
    // A sleep with the monitor left alone blanks nothing.
    rec.calls.clear();
    property_set("sys.thimsy.power.state", "sleeping");
    property_set("sys.thimsy.power.state", "awake");
    EXPECT_FALSE(followRoute());
    EXPECT_EQ(rec.joined(), "");
}

TEST_F(DisplayTest, ADockDuringAGameIsLitAtTheTakeBack) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    ASSERT_TRUE(d->releaseForChild());
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    EXPECT_FALSE(followRoute());  // the child holds the card
    rec.calls.clear();
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "use(HDMI-A-1) takeBack onOutput rot=0 rebuild");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "HDMI-A-1");
    EXPECT_FALSE(followRoute());
}

// A monitor that does not light is tried once more, 2 s later, with no frames kept coming until then.
TEST_F(DisplayTest, AMonitorThatDoesNotLightIsTriedOnceMore) {
    rec.orientation = "Right Side Up";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    rec.outputLights = false;
    property_set("sys.thimsy.display.connected", "HDMI-A-1");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");
    rec.calls.clear();
    gNowMs += 1999;
    EXPECT_FALSE(routePending());
    EXPECT_FALSE(followRoute());
    EXPECT_EQ(rec.joined(), "");
    gNowMs += 1;
    EXPECT_TRUE(routePending());
    EXPECT_TRUE(followRoute());
    EXPECT_NE(rec.joined().find(" stop takeBack onOutput rot=90"), std::string::npos) << rec.joined();
    // Still dark: left alone, however long.
    rec.calls.clear();
    gNowMs += 3600000;
    EXPECT_FALSE(routePending());
    EXPECT_FALSE(followRoute());
    EXPECT_EQ(rec.joined(), "");
    // Until the session has news of the connectors: a new try, and it lights.
    rec.outputLights = true;
    property_set("sys.thimsy.display.connected", "HDMI-A-1,DP-1");
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "HDMI-A-1");
    gNowMs += 3600000;
    EXPECT_FALSE(routePending());
}

// The same at the splash (docked when Nano starts); asleep, the try waits for the wake.
TEST_F(DisplayTest, AMonitorDarkAtTheSplashIsLitByTheSecondTry) {
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    rec.outputLights = false;
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");
    rec.outputLights = true;
    gNowMs += 2000;
    property_set("sys.thimsy.power.state", "sleeping");
    EXPECT_FALSE(routePending());
    EXPECT_FALSE(followRoute());
    property_set("sys.thimsy.power.state", "awake");
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "HDMI-A-1");
}

// The screen given up for a move and not taken back: the caller is told, and that nothing shows
// (MonitorModesSeam.cpp then ends the process, for the session to start Nano again).
TEST_F(DisplayTest, AMoveWhoseTakeBackFailsShowsNothing) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    rec.calls.clear();
    rec.takeBackOk = false;
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(rec.joined(), "finish flips matrix stop use(HDMI-A-1) takeBack takeBack takeBack");
    EXPECT_FALSE(homeScreen().shown);
}

// --- A monitor named but not connected: a ghost (NanoDockState.h, SYNC54 slice 6) -------------------

TEST_F(DisplayTest, AGhostMonitorIsNotLitUntilItIsBack) {
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    property_set("sys.thimsy.display.connected", "-");
    rec.orientation = "Upside Down";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "splash(-1) orientation rot=180");  // the panel
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");
    // Connected again before the session named the panel: the output's own key never changes.
    rec.calls.clear();
    property_set("sys.thimsy.display.connected", "HDMI-A-1");
    EXPECT_TRUE(routePending());
    EXPECT_TRUE(followRoute());
    EXPECT_EQ(rec.joined(), "finish flips matrix stop use(HDMI-A-1) takeBack onOutput rot=0 rebuild");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "HDMI-A-1");
}

TEST_F(DisplayTest, AMonitorUnpluggedDuringAGameIsNotLitAtTheTakeBack) {
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    property_set("sys.thimsy.display.connected", "DP-1,HDMI-A-1");
    rec.orientation = "Upside Down";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "use(HDMI-A-1) splash(-1) onOutput rot=0");  // connected: no ghost
    ASSERT_TRUE(d->releaseForChild());
    property_set("sys.thimsy.display.connected", "DP-1");  // the output's name is held for the game
    rec.calls.clear();
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "takeBack orientation rot=180 rebuild");
    EXPECT_EQ(rec.output, "");
    EXPECT_EQ(propOr("sys.thimsy.display.shown"), "panel");
    // The session names the panel now: Nano is there already.
    rec.calls.clear();
    property_set("sys.thimsy.display.output", "panel");
    EXPECT_FALSE(followRoute());
    EXPECT_EQ(rec.joined(), "");
}

TEST_F(DisplayTest, TheOverlayProcessNeverMoves) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, true, nullptr);
    rec.calls.clear();   // the panel flips it read; the move below makes no call
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    EXPECT_FALSE(routePending());  // no frames kept coming for it
    EXPECT_FALSE(followRoute());
    EXPECT_EQ(rec.joined(), "");
}

TEST_F(DisplayTest, AnAskWithoutDockingArrangesNothing) {
    property_set("sys.thimsy.display.panel_notice", "1");
    make()->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.gammaos.display.arranged", ""), "");
}

TEST(LinuxDisplayOutput, ConnectorNames) {
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_HDMIA, 1), "HDMI-A-1");
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_HDMIB, 2), "HDMI-B-2");
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_DSI, 1), "DSI-1");
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_DisplayPort, 1), "DP-1");
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_eDP, 1), "eDP-1");
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_DPI, 1), "DPI-1");
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_9PinDIN, 1), "DIN-1");
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_VIRTUAL, 1), "Virtual-1");
    EXPECT_EQ(connectorName(DRM_MODE_CONNECTOR_Unknown, 3), "Unknown-3");
    EXPECT_STREQ(connectorTypeName(999), "Unknown");
}

TEST(LinuxDisplayOutput, ModePick) {
    auto mode = [](uint32_t w, uint32_t h, uint32_t hz, bool preferred = false, bool interlaced = false) {
        OutputMode m;
        m.width = w;
        m.height = h;
        m.refreshHz = hz;
        m.preferred = preferred;
        m.interlaced = interlaced;
        return m;
    };
    // A 1080p TV: its preferred mode, wherever the list has it.
    EXPECT_EQ(pickOutputMode({mode(1280, 720, 60), mode(1920, 1080, 60, true), mode(1920, 1080, 50)}), 1);
    // A 4K TV: the largest that fits 1920x1080, at 60 Hz before 50 Hz and before 120 Hz.
    EXPECT_EQ(pickOutputMode({mode(3840, 2160, 60, true), mode(1920, 1080, 50), mode(1920, 1080, 120),
                              mode(1920, 1080, 60), mode(1280, 720, 60)}),
              3);
    // Interlaced modes never: 1080i is skipped for 720p.
    EXPECT_EQ(pickOutputMode({mode(3840, 2160, 30, true), mode(1920, 1080, 60, false, true), mode(1280, 720, 60)}),
              2);
    // Above 60 Hz only: the lowest refresh.
    EXPECT_EQ(pickOutputMode({mode(2560, 1440, 144, true), mode(1920, 1080, 144), mode(1920, 1080, 120)}), 2);
    // An interlaced preferred mode is not taken either.
    EXPECT_EQ(pickOutputMode({mode(1920, 1080, 60, true, true), mode(720, 480, 60)}), 1);
    // A small monitor: its preferred mode, even below the cap.
    EXPECT_EQ(pickOutputMode({mode(1024, 768, 60), mode(800, 600, 60, true)}), 1);
    // Nothing fits: -1, so the splash takes the preferred mode.
    EXPECT_EQ(pickOutputMode({mode(3840, 2160, 60, true), mode(2560, 1440, 60)}), -1);
    EXPECT_EQ(pickOutputMode({}), -1);
}

// --- readPanelOrientation over a fake connector ---------------------------------------------------

struct FakeProp {
    uint32_t id;
    const char* name;
    uint32_t flags;
    uint64_t value;
    std::vector<std::pair<uint64_t, const char*>> enums;
};

struct FakeDrm {
    uint32_t connector = 42;
    std::vector<FakeProp> props;
    bool failGetProperties = false;
    int calls = 0;
};
FakeDrm* gDrm = nullptr;

int fakeIoctl(int fd, unsigned long request, void* arg) {
    gDrm->calls++;
    if (fd != 9) return -1;
    if (request == DRM_IOCTL_MODE_OBJ_GETPROPERTIES) {
        auto* op = static_cast<drm_mode_obj_get_properties*>(arg);
        if (gDrm->failGetProperties || op->obj_id != gDrm->connector || op->obj_type != DRM_MODE_OBJECT_CONNECTOR)
            return -1;
        const uint32_t n = (uint32_t)gDrm->props.size();
        if (op->count_props >= n && op->props_ptr && op->prop_values_ptr) {
            auto* ids = reinterpret_cast<uint32_t*>((uintptr_t)op->props_ptr);
            auto* values = reinterpret_cast<uint64_t*>((uintptr_t)op->prop_values_ptr);
            for (uint32_t i = 0; i < n; i++) {
                ids[i] = gDrm->props[i].id;
                values[i] = gDrm->props[i].value;
            }
        }
        op->count_props = n;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_GETPROPERTY) {
        auto* gp = static_cast<drm_mode_get_property*>(arg);
        for (const FakeProp& p : gDrm->props) {
            if (p.id != gp->prop_id) continue;
            snprintf(gp->name, sizeof(gp->name), "%s", p.name);
            gp->flags = p.flags;
            const uint32_t n = (uint32_t)p.enums.size();
            if (gp->count_enum_blobs >= n && gp->enum_blob_ptr) {
                auto* out = reinterpret_cast<drm_mode_property_enum*>((uintptr_t)gp->enum_blob_ptr);
                for (uint32_t e = 0; e < n; e++) {
                    out[e].value = p.enums[e].first;
                    snprintf(out[e].name, sizeof(out[e].name), "%s", p.enums[e].second);
                }
            }
            gp->count_enum_blobs = n;
            gp->count_values = n;
            return 0;
        }
        return -1;
    }
    return -1;
}

class PanelOrientationTest : public ::testing::Test {
 protected:
    void SetUp() override {
        gDrm = &drm;
        drm.props.push_back({1, "EDID", DRM_MODE_PROP_BLOB, 0, {}});
        drm.props.push_back({2, "DPMS", DRM_MODE_PROP_ENUM, 0, {{0, "On"}, {3, "Off"}}});
    }
    void TearDown() override { gDrm = nullptr; }
    void addOrientation(uint64_t value) {
        drm.props.push_back({7, "panel orientation", DRM_MODE_PROP_ENUM | DRM_MODE_PROP_IMMUTABLE, value,
                             {{0, "Normal"}, {1, "Upside Down"}, {2, "Left Side Up"}, {3, "Right Side Up"}}});
    }
    FakeDrm drm;
};

TEST_F(PanelOrientationTest, ReadsTheEnumName) {
    addOrientation(3);
    EXPECT_EQ(readPanelOrientation(9, 42, fakeIoctl), std::string("Right Side Up"));
    drm.props.back().value = 0;
    EXPECT_EQ(readPanelOrientation(9, 42, fakeIoctl), std::string("Normal"));
}

TEST_F(PanelOrientationTest, NoProperty) { EXPECT_EQ(readPanelOrientation(9, 42, fakeIoctl), std::string()); }

TEST_F(PanelOrientationTest, Failures) {
    addOrientation(2);
    EXPECT_EQ(readPanelOrientation(-1, 42, fakeIoctl), std::string());
    EXPECT_EQ(readPanelOrientation(9, 0, fakeIoctl), std::string());
    EXPECT_EQ(readPanelOrientation(9, 42, nullptr), std::string());
    EXPECT_EQ(readPanelOrientation(9, 41, fakeIoctl), std::string());  // another connector
    drm.failGetProperties = true;
    EXPECT_EQ(readPanelOrientation(9, 42, fakeIoctl), std::string());
}

TEST_F(PanelOrientationTest, UnknownValue) {
    addOrientation(9);
    EXPECT_EQ(readPanelOrientation(9, 42, fakeIoctl), std::string());
}

// --- findConnector over a fake card ----------------------------------------------------------------

struct FakeConnector {
    uint32_t id, type, typeId;
};

struct FakeCard {
    std::vector<FakeConnector> connectors;
    bool failResources = false;
    bool growBetweenCalls = false;  // a connector appears between the count and the list
    int getConnectorCalls = 0;
    bool probed = false;            // a GETCONNECTOR asked for no mode (the kernel would probe)
};
FakeCard* gCard = nullptr;

int fakeCardIoctl(int fd, unsigned long request, void* arg) {
    if (fd != 9) return -1;
    if (request == DRM_IOCTL_MODE_GETRESOURCES) {
        if (gCard->failResources) return -1;
        auto* res = static_cast<drm_mode_card_res*>(arg);
        uint32_t n = (uint32_t)gCard->connectors.size();
        if (res->connector_id_ptr && gCard->growBetweenCalls) n++;
        if (res->count_connectors >= n && res->connector_id_ptr) {
            auto* ids = reinterpret_cast<uint32_t*>((uintptr_t)res->connector_id_ptr);
            for (uint32_t i = 0; i < (uint32_t)gCard->connectors.size(); i++) ids[i] = gCard->connectors[i].id;
        }
        res->count_connectors = n;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_GETCONNECTOR) {
        auto* c = static_cast<drm_mode_get_connector*>(arg);
        gCard->getConnectorCalls++;
        if (c->count_modes == 0) gCard->probed = true;
        for (const FakeConnector& f : gCard->connectors) {
            if (f.id != c->connector_id) continue;
            c->connector_type = f.type;
            c->connector_type_id = f.typeId;
            return 0;
        }
        return -1;
    }
    return -1;
}

class FindConnectorTest : public ::testing::Test {
 protected:
    void SetUp() override {
        gCard = &card;
        // The ARCs' card0 (guess until Phase 0): the DSI panel, then HDMI.
        card.connectors = {{55, DRM_MODE_CONNECTOR_DSI, 1}, {70, DRM_MODE_CONNECTOR_HDMIA, 1}};
    }
    void TearDown() override { gCard = nullptr; }
    FakeCard card;
};

TEST_F(FindConnectorTest, ByTheKernelsName) {
    EXPECT_EQ(findConnector(9, "HDMI-A-1", fakeCardIoctl), 70u);
    EXPECT_EQ(findConnector(9, "DSI-1", fakeCardIoctl), 55u);
    EXPECT_FALSE(card.probed);  // never an EDID read for a name
}

// "Starting..." outlives Nano (CU-ARCD-JOEY64-3): the framebuffer on the CRTC, and no other, stops being
// the file's. Without one there, or on a kernel without CLOSEFB, nothing is left.
namespace leavepicture {
uint32_t gShown = 0, gClosed = 0;
bool gKernelHasIt = true;
int card(int fd, unsigned long request, void* arg) {
    if (fd != 9) return -1;
    if (request == DRM_IOCTL_MODE_GETCRTC) {
        auto* c = static_cast<drm_mode_crtc*>(arg);
        if (c->crtc_id != 85) return -1;
        c->fb_id = gShown;
        return 0;
    }
    if (request == _IOWR(DRM_IOCTL_BASE, 0xD0, uint64_t) && gKernelHasIt) {   // DRM_IOCTL_MODE_CLOSEFB
        gClosed = static_cast<uint32_t*>(arg)[0];
        return static_cast<uint32_t*>(arg)[1] == 0 ? 0 : -1;   // its padding must be zero
    }
    return -1;
}
}  // namespace leavepicture

TEST(LeavePicture, OnlyWhatTheScreenShowsStays) {
    using namespace leavepicture;
    gShown = 101;
    EXPECT_TRUE(leavePicture(9, 85, card));
    EXPECT_EQ(gClosed, 101u);
    gClosed = 0;
    EXPECT_FALSE(leavePicture(9, 86, card));   // another CRTC
    EXPECT_FALSE(leavePicture(-1, 85, card));
    gShown = 0;
    EXPECT_FALSE(leavePicture(9, 85, card));   // a dark screen
    gShown = 101;
    gKernelHasIt = false;
    EXPECT_FALSE(leavePicture(9, 85, card));
    EXPECT_EQ(gClosed, 0u);
}

// Home from a game (CU-ARCD-19): the launcher's last picture is on the CRTC's own plane, or on one over it.
namespace leftpicture {
constexpr uint32_t kW = 8, kH = 4;
struct Plane {
    uint32_t id, crtc, fb;
};
std::vector<Plane> gPlanes;
std::vector<uint32_t> gOff;      // the planes turned off, in order
drm_mode_fb_cmd2 gFb;            // the framebuffer on the CRTC
int gFb2Errno = 0;
int gRefusePlane = 0;
int gClosedHandles = 0;
int gCard = -1;                  // a memory file: what the dumb map reads

int card(int fd, unsigned long request, void* arg) {
    if (fd != gCard) return -1;
    if (request == DRM_IOCTL_MODE_GETCRTC) {
        auto* c = static_cast<drm_mode_crtc*>(arg);
        if (c->crtc_id != 85) return -1;
        c->fb_id = 101;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_GETPLANERESOURCES) {
        auto* r = static_cast<drm_mode_get_plane_res*>(arg);
        auto* ids = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(r->plane_id_ptr));
        for (size_t i = 0; ids != nullptr && i < gPlanes.size() && i < r->count_planes; i++) ids[i] = gPlanes[i].id;
        r->count_planes = gPlanes.size();
        return 0;
    }
    if (request == DRM_IOCTL_MODE_GETPLANE) {
        auto* p = static_cast<drm_mode_get_plane*>(arg);
        for (const Plane& it : gPlanes) {
            if (it.id != p->plane_id) continue;
            p->crtc_id = it.crtc;
            p->fb_id = it.fb;
            return 0;
        }
        return -1;
    }
    if (request == DRM_IOCTL_MODE_SETPLANE) {
        auto* p = static_cast<drm_mode_set_plane*>(arg);
        if (p->fb_id != 0) return -1;
        if (gRefusePlane == static_cast<int>(p->plane_id)) {
            errno = EBUSY;
            return -1;
        }
        gOff.push_back(p->plane_id);
        for (Plane& it : gPlanes)
            if (it.id == p->plane_id) it.crtc = it.fb = 0;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_GETFB2) {
        auto* f = static_cast<drm_mode_fb_cmd2*>(arg);
        if (gFb2Errno != 0 || f->fb_id != 101) return -1;
        *f = gFb;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_MAP_DUMB) {
        static_cast<drm_mode_map_dumb*>(arg)->offset = 0;
        return 0;
    }
    if (request == DRM_IOCTL_GEM_CLOSE) {
        gClosedHandles++;
        return 0;
    }
    return -1;
}

class LeftPictureTest : public ::testing::Test {
 protected:
    static constexpr uint32_t kPitch = kW * 4 + 32;   // not the buffer's own
    void SetUp() override {
        gPlanes = {{54, 85, 101}, {60, 85, 202}, {61, 0, 0}, {62, 99, 203}};
        gOff.clear();
        gFb2Errno = gRefusePlane = gClosedHandles = 0;
        gFb = {};
        gFb.fb_id = 101;
        gFb.width = kW;
        gFb.height = kH;
        gFb.pixel_format = DRM_FORMAT_XRGB8888;
        gFb.handles[0] = 7;
        gFb.pitches[0] = kPitch;
        gCard = memfd_create("card", 0);
        ASSERT_TRUE(gCard >= 0);
        for (uint32_t y = 0; y < kH; y++)
            for (uint32_t x = 0; x < kPitch / 4; x++) {
                const uint32_t px = 0xff000000u | (y << 8) | x;
                ASSERT_EQ(write(gCard, &px, sizeof(px)), (ssize_t)sizeof(px));
            }
    }
    void TearDown() override {
        close(gCard);
        gCard = -1;
    }
    bool copy() { return copyPicture(gCard, 85, to, kW, kH, kW * 4, card); }
    bool untouched() const {
        for (uint32_t px : to)
            if (px != 0) return false;
        return true;
    }
    uint32_t to[kW * kH] = {};
};

TEST_F(LeftPictureTest, TheCrtcsPictureIsCopiedRowByRow) {
    ASSERT_TRUE(copy());
    for (uint32_t y = 0; y < kH; y++)
        for (uint32_t x = 0; x < kW; x++) EXPECT_EQ(to[y * kW + x], 0xff000000u | (y << 8) | x);
    EXPECT_EQ(gClosedHandles, 1);
    gFb.pixel_format = DRM_FORMAT_ARGB8888;
    gFb.flags = DRM_MODE_FB_MODIFIERS;
    gFb.modifier[0] = DRM_FORMAT_MOD_LINEAR;
    EXPECT_TRUE(copy());
}

TEST_F(LeftPictureTest, NoOtherPictureIs) {
    gFb.flags = DRM_MODE_FB_MODIFIERS;
    gFb.modifier[0] = DRM_FORMAT_MOD_ARM_AFBC(AFBC_FORMAT_MOD_BLOCK_SIZE_16x16);
    EXPECT_FALSE(copy());
    gFb.flags = 0;
    gFb.pixel_format = DRM_FORMAT_NV12;
    EXPECT_FALSE(copy());
    gFb.pixel_format = DRM_FORMAT_XRGB8888;
    gFb.width = kW - 1;                       // a program's own mode
    EXPECT_FALSE(copy());
    EXPECT_EQ(gClosedHandles, 3);             // none is kept
    gFb.width = kW;
    gFb.handles[0] = 0;                       // not the master: the kernel gives no handle
    EXPECT_FALSE(copy());
    gFb2Errno = EINVAL;
    EXPECT_FALSE(copy());
    EXPECT_TRUE(untouched());
}

TEST_F(LeftPictureTest, OnlyPlanesOverTheCrtcsOwnGoOff) {
    std::vector<LeftPlane> over = planesOver(gCard, 85, card);
    ASSERT_EQ(over.size(), 1u);
    EXPECT_EQ(over[0].planeId, 60u);
    EXPECT_TRUE(planesOff(gCard, &over, card));
    EXPECT_EQ(gOff, std::vector<uint32_t>{60});
    EXPECT_TRUE(over.empty());
}

TEST_F(LeftPictureTest, APlaneThatShowsSomethingElseByThenIsLeft) {
    std::vector<LeftPlane> over = planesOver(gCard, 85, card);
    gPlanes[1].fb = 204;
    EXPECT_TRUE(planesOff(gCard, &over, card));
    EXPECT_TRUE(gOff.empty());
}

TEST_F(LeftPictureTest, ARefusedPlaneStaysOnTheList) {
    std::vector<LeftPlane> over = planesOver(gCard, 85, card);
    gRefusePlane = 60;
    EXPECT_FALSE(planesOff(gCard, &over, card));
    EXPECT_EQ(over.size(), 1u);
    gRefusePlane = 0;
    EXPECT_TRUE(planesOff(gCard, &over, card));
}
}  // namespace leftpicture

// DUAL-PANEL-b (CU-DUAL-PANEL-5): the main panel's connector, named for the session only when Nano
// lit two panels and no output.
TEST_F(FindConnectorTest, TheMainPanelOfTwo) {
    card.connectors = {{55, DRM_MODE_CONNECTOR_DSI, 1}, {56, DRM_MODE_CONNECTOR_DSI, 2}};
    EXPECT_EQ(connectorNameById(9, 56, fakeCardIoctl), "DSI-2");
    EXPECT_EQ(connectorNameById(9, 99, fakeCardIoctl), "");
    EXPECT_FALSE(card.probed);
    EXPECT_EQ(panelMainConnector(9, 56, 2, 0, fakeCardIoctl), "DSI-2");
    EXPECT_EQ(panelMainConnector(9, 56, 1, 0, fakeCardIoctl), "");    // one panel: nothing to split
    EXPECT_EQ(panelMainConnector(9, 56, 2, 56, fakeCardIoctl), "");   // on the output: not the panels
    // An output was named and could not be lit: both panels are lit in its place, and split as ever.
    EXPECT_EQ(panelMainConnector(9, 56, 2, 70, fakeCardIoctl), "DSI-2");
}

TEST_F(FindConnectorTest, NoSuchConnector) {
    EXPECT_EQ(findConnector(9, "HDMI-A-2", fakeCardIoctl), 0u);
    EXPECT_EQ(findConnector(9, "DP-1", fakeCardIoctl), 0u);
    EXPECT_EQ(findConnector(9, "hdmi-a-1", fakeCardIoctl), 0u);
}

TEST_F(FindConnectorTest, Failures) {
    EXPECT_EQ(findConnector(-1, "HDMI-A-1", fakeCardIoctl), 0u);
    EXPECT_EQ(findConnector(9, "", fakeCardIoctl), 0u);
    EXPECT_EQ(findConnector(9, "HDMI-A-1", nullptr), 0u);
    EXPECT_EQ(findConnector(8, "HDMI-A-1", fakeCardIoctl), 0u);  // another fd
    card.failResources = true;
    EXPECT_EQ(findConnector(9, "HDMI-A-1", fakeCardIoctl), 0u);
    card.failResources = false;
    card.growBetweenCalls = true;  // the list no longer fits: not read
    EXPECT_EQ(findConnector(9, "HDMI-A-1", fakeCardIoctl), 0u);
    card.growBetweenCalls = false;
    card.connectors.clear();
    EXPECT_EQ(findConnector(9, "HDMI-A-1", fakeCardIoctl), 0u);
}

TEST_F(PanelOrientationTest, NotAnEnum) {
    drm.props.push_back({7, "panel orientation", DRM_MODE_PROP_RANGE, 3, {}});
    EXPECT_EQ(readPanelOrientation(9, 42, fakeIoctl), std::string());
}


// --- The refresh lock (DISPLAY-2, S-25b) -----------------------------------------------------------

TEST(LinuxDisplayRefreshLock, TheKeys) {
    EXPECT_EQ(lockedRefreshHz("1", "60"), 60u);
    EXPECT_EQ(lockedRefreshHz("true", "120"), 120u);
    EXPECT_EQ(lockedRefreshHz("0", "60"), 0u);   // not locked
    EXPECT_EQ(lockedRefreshHz("", "60"), 0u);
    EXPECT_EQ(lockedRefreshHz("1", "0"), 0u);    // Automatic: the panel's own mode
    EXPECT_EQ(lockedRefreshHz("1", ""), 0u);
    EXPECT_EQ(lockedRefreshHz("1", "60Hz"), 0u);
    EXPECT_EQ(lockedRefreshHz("1", "-60"), 0u);
}

TEST(LinuxDisplayRefreshLock, ModePick) {
    auto mode = [](uint32_t w, uint32_t h, uint32_t hz, bool preferred = false, bool interlaced = false) {
        OutputMode m;
        m.width = w;
        m.height = h;
        m.refreshHz = hz;
        m.preferred = preferred;
        m.interlaced = interlaced;
        return m;
    };
    // A panel listing 60 Hz (preferred) and 50 Hz at its size.
    const std::vector<OutputMode> panel = {mode(640, 480, 60, true), mode(640, 480, 50)};
    EXPECT_EQ(pickLockedMode(panel, 640, 480, 50), 1);
    EXPECT_EQ(pickLockedMode(panel, 640, 480, 60), 0);
    EXPECT_EQ(pickLockedMode(panel, 640, 480, 90), -1);  // not listed: the mode stays
    EXPECT_EQ(pickLockedMode(panel, 640, 480, 0), -1);
    EXPECT_EQ(pickLockedMode(panel, 480, 640, 60), -1);  // never another size
    // A monitor: the preferred one of the matches, never an interlaced one.
    const std::vector<OutputMode> tv = {mode(1920, 1080, 60, false, true), mode(1920, 1080, 60),
                                        mode(1280, 720, 60), mode(1920, 1080, 60, true), mode(1920, 1080, 50)};
    EXPECT_EQ(pickLockedMode(tv, 1920, 1080, 60), 3);
    EXPECT_EQ(pickLockedMode(tv, 1920, 1080, 50), 4);
    EXPECT_EQ(pickLockedMode(tv, 1280, 720, 60), 2);
}

// The panel's own mode wherever no lock picks one: the pick never sees the rate a game left on the CRTC.
TEST(LinuxDisplayRefreshLock, ThePanelsOwnMode) {
    auto mode = [](uint32_t w, uint32_t h, uint32_t hz, bool preferred = false, bool interlaced = false) {
        OutputMode m;
        m.width = w;
        m.height = h;
        m.refreshHz = hz;
        m.preferred = preferred;
        m.interlaced = interlaced;
        return m;
    };
    const std::vector<OutputMode> panel = {mode(640, 480, 120), mode(640, 480, 100), mode(640, 480, 60, true)};
    EXPECT_EQ(pickPanelMode(panel, 640, 480, 0), 2);
    EXPECT_EQ(pickPanelMode(panel, 640, 480, 120), 0);   // the lock first
    EXPECT_EQ(pickPanelMode(panel, 640, 480, 90), 2);    // a rate it does not list
    EXPECT_EQ(pickPanelMode(panel, 480, 640, 0), -1);    // never another size
    // None marked: the first of the size, which is what the kernel's console takes.
    const std::vector<OutputMode> unmarked = {mode(640, 480, 60, false, true), mode(720, 480, 60, true),
                                              mode(640, 480, 120), mode(640, 480, 60)};
    EXPECT_EQ(pickPanelMode(unmarked, 640, 480, 0), 2);
    EXPECT_EQ(pickPanelMode(unmarked, 640, 480, 60), 3);
    EXPECT_EQ(pickPanelMode({}, 640, 480, 0), -1);
}

TEST_F(DisplayTest, TheLockGoesToEverySplash) {
    property_set("persist.gammaos.refresh.lock", "1");
    property_set("persist.gammaos.refresh.rate", "50");
    rec.orientation = "Normal";
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(rec.joined(), "lock(50) splash(-1) orientation rot=0");
    ASSERT_TRUE(d->releaseForChild());
    property_set("persist.gammaos.refresh.lock", "0");  // turned off while the game ran
    rec.calls.clear();
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "takeBack rot=0");  // no lock for the take-back
    EXPECT_EQ(rec.lockHz, 0);                   // and the splash's taken off
    ASSERT_TRUE(d->releaseForChild());
    property_set("persist.gammaos.refresh.lock", "1");  // on again, at another rate
    property_set("persist.gammaos.refresh.rate", "60");
    rec.calls.clear();
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(rec.joined(), "lock(60) takeBack rot=0");
}

// --- The colour over a fake card (DISPLAY-2) -------------------------------------------------------

struct FakeCrtcProp {
    uint32_t id;
    const char* name;
    uint32_t flags;
    uint64_t value;
};

struct FakeColourCard {
    std::map<uint32_t, std::vector<FakeCrtcProp>> crtcs;  // CRTC id -> its properties
    uint32_t nextBlob = 500;
    std::map<uint32_t, std::vector<uint8_t>> blobs;       // the blobs alive
    std::map<uint32_t, uint64_t> values;                  // property id -> what was set
    std::map<uint32_t, std::vector<uint8_t>> setData;     // property id -> the data of the blob set
    std::vector<std::string> sets;                        // "<crtc>:<prop>=<blob or 0>" in order
    int destroyed = 0;
    bool refuseSet = false;
    uint32_t refuseProp = 0;                              // this property alone is refused; 0: none
    std::function<void()> onSet;                          // just before a set that is taken
};
FakeColourCard* gColour = nullptr;

// The card the fake ioctl answers for, for as long as this lives (a failed ASSERT leaves the test early).
struct ColourCardInUse {
    explicit ColourCardInUse(FakeColourCard* card) { gColour = card; }
    ~ColourCardInUse() { gColour = nullptr; }
};

int fakeColourIoctl(int fd, unsigned long request, void* arg) {
    if (fd != 9 || gColour == nullptr) return -1;
    if (request == DRM_IOCTL_MODE_OBJ_GETPROPERTIES) {
        auto* op = static_cast<drm_mode_obj_get_properties*>(arg);
        auto it = gColour->crtcs.find(op->obj_id);
        if (it == gColour->crtcs.end() || op->obj_type != DRM_MODE_OBJECT_CRTC) return -1;
        const uint32_t n = (uint32_t)it->second.size();
        if (op->count_props >= n && op->props_ptr && op->prop_values_ptr) {
            auto* ids = reinterpret_cast<uint32_t*>((uintptr_t)op->props_ptr);
            auto* vals = reinterpret_cast<uint64_t*>((uintptr_t)op->prop_values_ptr);
            for (uint32_t i = 0; i < n; i++) {
                ids[i] = it->second[i].id;
                auto set = gColour->values.find(ids[i]);
                vals[i] = set != gColour->values.end() ? set->second : it->second[i].value;
            }
        }
        op->count_props = n;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_GETPROPERTY) {
        auto* gp = static_cast<drm_mode_get_property*>(arg);
        for (const auto& c : gColour->crtcs) {
            for (const FakeCrtcProp& p : c.second) {
                if (p.id != gp->prop_id) continue;
                snprintf(gp->name, sizeof(gp->name), "%s", p.name);
                gp->flags = p.flags;
                return 0;
            }
        }
        return -1;
    }
    if (request == DRM_IOCTL_MODE_GETRESOURCES) {
        auto* res = static_cast<drm_mode_card_res*>(arg);
        const uint32_t n = (uint32_t)gColour->crtcs.size();
        if (res->count_crtcs >= n && res->crtc_id_ptr) {
            auto* ids = reinterpret_cast<uint32_t*>((uintptr_t)res->crtc_id_ptr);
            for (const auto& c : gColour->crtcs) *ids++ = c.first;
        }
        res->count_crtcs = n;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_GETPROPBLOB) {  // the blob a property holds, destroyed by its maker or not
        auto* gb = static_cast<drm_mode_get_blob*>(arg);
        for (const auto& v : gColour->values) {
            if (gb->blob_id == 0 || v.second != gb->blob_id) continue;
            const std::vector<uint8_t>& data = gColour->setData[v.first];
            if (gb->length == data.size()) memcpy(reinterpret_cast<void*>((uintptr_t)gb->data), data.data(), data.size());
            gb->length = (uint32_t)data.size();
            return 0;
        }
        return -1;
    }
    if (request == DRM_IOCTL_MODE_CREATEPROPBLOB) {
        auto* cb = static_cast<drm_mode_create_blob*>(arg);
        const uint8_t* data = reinterpret_cast<const uint8_t*>((uintptr_t)cb->data);
        cb->blob_id = gColour->nextBlob++;
        gColour->blobs[cb->blob_id] = std::vector<uint8_t>(data, data + cb->length);
        return 0;
    }
    if (request == DRM_IOCTL_MODE_DESTROYPROPBLOB) {
        auto* db = static_cast<drm_mode_destroy_blob*>(arg);
        if (gColour->blobs.erase(db->blob_id) == 0) return -1;
        gColour->destroyed++;
        return 0;
    }
    if (request == DRM_IOCTL_MODE_OBJ_SETPROPERTY) {
        auto* sp = static_cast<drm_mode_obj_set_property*>(arg);
        if (gColour->refuseSet || sp->prop_id == gColour->refuseProp || sp->obj_type != DRM_MODE_OBJECT_CRTC)
            return -1;
        if (gColour->onSet) gColour->onSet();
        if (sp->value != 0) {
            auto b = gColour->blobs.find((uint32_t)sp->value);
            if (b == gColour->blobs.end()) return -1;  // the kernel refuses an unknown blob
            gColour->setData[sp->prop_id] = b->second;
        } else {
            gColour->setData.erase(sp->prop_id);
        }
        gColour->values[sp->prop_id] = sp->value;
        gColour->sets.push_back(std::to_string(sp->obj_id) + ":" + std::to_string(sp->prop_id) + "=" +
                                (sp->value ? "blob" : "0"));
        return 0;
    }
    return -1;
}

// CRTC 31: a CTM (101), a GAMMA_LUT (102) of 256 entries (103). CRTC 32: a gamma LUT alone (202,
// 1024 entries). CRTC 33: neither.
void addCrtcs(FakeColourCard* card) {
    card->crtcs[31] = {{100, "ACTIVE", DRM_MODE_PROP_RANGE, 1},
                       {101, "CTM", DRM_MODE_PROP_BLOB, 0},
                       {102, "GAMMA_LUT", DRM_MODE_PROP_BLOB, 0},
                       {103, "GAMMA_LUT_SIZE", DRM_MODE_PROP_RANGE | DRM_MODE_PROP_IMMUTABLE, 256}};
    card->crtcs[32] = {{202, "GAMMA_LUT", DRM_MODE_PROP_BLOB, 0},
                       {203, "GAMMA_LUT_SIZE", DRM_MODE_PROP_RANGE | DRM_MODE_PROP_IMMUTABLE, 1024}};
    card->crtcs[33] = {{300, "ACTIVE", DRM_MODE_PROP_RANGE, 1}};
}

// The nine S31.32 values of a CTM blob.
std::vector<double> ctmValues(const std::vector<uint8_t>& blob) {
    std::vector<double> out;
    if (blob.size() != sizeof(drm_color_ctm)) return out;
    drm_color_ctm ctm;
    memcpy(&ctm, blob.data(), sizeof(ctm));
    for (int i = 0; i < 9; i++) out.push_back(android::nanocolour::fromS3132(ctm.matrix[i]));
    return out;
}

std::vector<drm_color_lut> lutEntries(const std::vector<uint8_t>& blob) {
    std::vector<drm_color_lut> out(blob.size() / sizeof(drm_color_lut));
    if (!out.empty()) memcpy(out.data(), blob.data(), out.size() * sizeof(drm_color_lut));
    return out;
}

TEST(LinuxDisplayColour, ReadsTheCrtcsProperties) {
    FakeColourCard card;
    addCrtcs(&card);
    ColourCardInUse use(&card);
    CrtcProps p = readCrtcProps(9, 31, fakeColourIoctl);
    EXPECT_EQ(p.ctmProp, 101u);
    EXPECT_EQ(p.gammaProp, 102u);
    EXPECT_EQ(p.lutSize, 256u);
    EXPECT_TRUE(p.colour().hasCtm);
    EXPECT_EQ(p.colour().lutSize, 256u);
    p = readCrtcProps(9, 32, fakeColourIoctl);
    EXPECT_EQ(p.ctmProp, 0u);
    EXPECT_EQ(p.gammaProp, 202u);
    EXPECT_EQ(p.lutSize, 1024u);
    p = readCrtcProps(9, 33, fakeColourIoctl);
    EXPECT_EQ(p.ctmProp, 0u);
    EXPECT_EQ(p.gammaProp, 0u);
    // Failures read as nothing.
    EXPECT_EQ(readCrtcProps(-1, 31, fakeColourIoctl).ctmProp, 0u);
    EXPECT_EQ(readCrtcProps(9, 0, fakeColourIoctl).ctmProp, 0u);
    EXPECT_EQ(readCrtcProps(9, 31, nullptr).ctmProp, 0u);
    EXPECT_EQ(readCrtcProps(9, 99, fakeColourIoctl).ctmProp, 0u);
    // A gamma LUT of one entry is no ramp.
    card.crtcs[32][1].value = 1;
    EXPECT_EQ(readCrtcProps(9, 32, fakeColourIoctl).gammaProp, 0u);
}

TEST(LinuxDisplayColour, WritesBlobsAndClears) {
    using namespace android::nanocolour;
    FakeColourCard card;
    addCrtcs(&card);
    ColourCardInUse use(&card);
    const CrtcProps p = readCrtcProps(9, 31, fakeColourIoctl);
    Settings s;
    s.nightLight = true;
    s.saturation = 50;
    ASSERT_TRUE(writeCrtcColour(9, 31, p, planFor(s, p.colour()), fakeColourIoctl));
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=blob", "31:102=blob"}));
    EXPECT_EQ(card.destroyed, 2);      // each blob let go once set
    EXPECT_TRUE(card.blobs.empty());
    const std::vector<double> ctm = ctmValues(card.setData[101]);
    ASSERT_EQ(ctm.size(), 9u);
    EXPECT_NEAR(ctm[0], 0.6155, 1e-6);  // the saturation alone: the gains are in the LUT
    EXPECT_NEAR(ctm[1], 0.3575, 1e-6);
    EXPECT_NEAR(ctm[8], 0.536, 1e-6);
    const std::vector<drm_color_lut> lut = lutEntries(card.setData[102]);
    ASSERT_EQ(lut.size(), 256u);
    EXPECT_EQ(lut[255].red, 65535);
    EXPECT_EQ(lut[255].green, (uint16_t)lround(0.748795235 * 65535));
    EXPECT_EQ(lut[0].blue, 0);
    // Back to the defaults: both cleared (blob 0), no new blob.
    card.sets.clear();
    ASSERT_TRUE(writeCrtcColour(9, 31, p, planFor(Settings(), p.colour()), fakeColourIoctl));
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=0", "31:102=0"}));
    EXPECT_EQ(card.nextBlob, 502u);
    // A refusal is reported.
    card.refuseSet = true;
    EXPECT_FALSE(writeCrtcColour(9, 31, p, planFor(s, p.colour()), fakeColourIoctl));
    EXPECT_TRUE(card.blobs.empty());  // the blobs made are still let go
}

TEST(LinuxDisplayColour, TheFileForThePlaneHook) {
    android::nanocolour::Settings s;
    EXPECT_EQ(colourFileText(s),
              "thimsy-colour 1\n"
              "matrix 1.000000000 0.000000000 0.000000000 0.000000000 1.000000000 0.000000000 0.000000000 "
              "0.000000000 1.000000000\n"
              "gains 1.000000000 1.000000000 1.000000000\n"
              "dim 1.000000000\n");
    s.nightLight = true;
    s.calR = 50;
    s.dim = 0.5;
    const std::string text = colourFileText(s);
    // The dim apart from the gains, so the hook can follow a later dim of its own.
    EXPECT_NE(text.find("\ngains 0.500000000 0.748795235 0.509417025\n"), std::string::npos) << text;
    EXPECT_NE(text.find("\ndim 0.500000000\n"), std::string::npos) << text;
}

TEST(LinuxDisplayColour, PwmFloorFromDeviceJson) {
    compat_test::ScratchDir dir;
    const std::string path = dir / "device.json";
    EXPECT_EQ(readPwmFloor(path), -1);  // no file
    auto write = [&](const char* text) {
        FILE* f = fopen(path.c_str(), "w");
        ASSERT_TRUE(f != nullptr);
        fputs(text, f);
        fclose(f);
    };
    write("{\"panels\": {\"count\": 1, \"pwm_floor\": 0.3}}");
    EXPECT_DOUBLE_EQ(readPwmFloor(path), 0.3);
    write("{\"panels\": {\"count\": 1}}");
    EXPECT_EQ(readPwmFloor(path), -1);
    write("{\"panels\": {\"pwm_floor\": 1.5}}");
    EXPECT_EQ(readPwmFloor(path), -1);
    write("{\"panels\": {\"pwm_floor\": 0}}");
    EXPECT_EQ(readPwmFloor(path), -1);
    write("not json");
    EXPECT_EQ(readPwmFloor(path), -1);
}

class ColourDisplayTest : public DisplayTest {
 protected:
    void SetUp() override {
        DisplayTest::SetUp();
        addCrtcs(&card);
        gColour = &card;
        ioctlFn = fakeColourIoctl;
        rec.fd = 9;
        rec.orientation = "Normal";
        rec.crtcs = {{31, true}};
    }
    void TearDown() override { gColour = nullptr; }
    // A backlight node with `max`, showing `now`.
    void backlight(int max, int now) {
        const std::string node = dir_ / "backlight";
        mkdir(node.c_str(), 0755);
        mkdir((node + "/panel").c_str(), 0755);
        put(node + "/panel/max_brightness", std::to_string(max) + "\n");
        put(node + "/panel/brightness", std::to_string(now) + "\n");
    }
    std::string brightness() { return trim(compat_test::readFile(dir_ / "backlight/panel/brightness")); }
    static std::string trim(std::string s) {
        while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
        return s;
    }
    void put(const std::string& path, const std::string& text) {
        FILE* f = fopen(path.c_str(), "w");
        ASSERT_TRUE(f != nullptr) << path;
        fputs(text.c_str(), f);
        fclose(f);
    }
    // One present: the frame hook, as drmFlipRingSlot calls it.
    void present() {
        ASSERT_TRUE(rec.hook != nullptr);
        rec.hook();
    }
    FakeColourCard card;
};

// The menu's first frame on the screen (kMenuShownKey): the second present, which waited for the first
// one's flip; once, and the hook afterwards is the colour's alone.
TEST_F(ColourDisplayTest, TheMenuShownKeyComesWithTheFirstLandedFlip) {
    std::unique_ptr<nanoplat::Display> d = make();
    EXPECT_TRUE(d->drawsBootScreen());
    d->startScanout(-1, false, nullptr);
    d->bootStatus("theme");
    EXPECT_EQ(rec.boot, std::vector<std::string>{"theme"});
    void (*first)() = rec.hook;
    present();                                // the first frame goes out: not on the screen yet
    EXPECT_EQ(propOr(kMenuShownKey), "<unset>");
    EXPECT_TRUE(rec.hook == first);
    present();
    EXPECT_EQ(propOr(kMenuShownKey), "1");
    EXPECT_EQ(rec.boot, (std::vector<std::string>{"theme", "over"}));
    void (*later)() = rec.hook;
    EXPECT_TRUE(later != nullptr && later != first);
    property_set(kMenuShownKey, "0");
    present();
    EXPECT_EQ(propOr(kMenuShownKey), "0");    // never written again
    // A take-back in this process (the test switch's in-place launch) does not count again.
    EXPECT_TRUE(d->releaseForChild());
    EXPECT_TRUE(d->reacquire());
    EXPECT_TRUE(rec.hook == later);
}

// A Quick Resume draws one frame and leaves for its game (NanoMenu.cpp's splash loop): the display's
// stop ends the boot screen then, or the logo and later "could not start" came back after the game.
TEST_F(ColourDisplayTest, ASingleFrameBeforeAGameEndsTheBootScreenToo) {
    std::unique_ptr<nanoplat::Display> d = make();
    property_set("sys.gammaos.nano.drm_active", "0");   // the process's first steps, before any frame
    d->startScanout(-1, false, nullptr);
    property_set("sys.gammaos.nano.drm_active", "1");
    EXPECT_EQ(propOr(kMenuShownKey), "<unset>");
    present();
    EXPECT_EQ(propOr(kMenuShownKey), "<unset>");
    property_set("sys.gammaos.nano.drm_active", "0");   // drmStop
    EXPECT_EQ(propOr(kMenuShownKey), "1");
    EXPECT_EQ(rec.boot, std::vector<std::string>{"over"});
    property_set(kMenuShownKey, "0");
    property_set("sys.gammaos.nano.drm_active", "1");
    property_set("sys.gammaos.nano.drm_active", "0");
    EXPECT_EQ(propOr(kMenuShownKey), "0");              // once
}

// Nano gives the display up before it drew anything (EGL failed): the start is not over.
TEST_F(ColourDisplayTest, NoFrameNoMenu) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    property_set("sys.gammaos.nano.drm_active", "1");
    property_set("sys.gammaos.nano.drm_active", "0");
    EXPECT_EQ(propOr(kMenuShownKey), "<unset>");
}

TEST_F(ColourDisplayTest, ANanoBackFromAGameDoesNotCountAgain) {
    property_set(kMenuShownKey, "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    present();
    EXPECT_TRUE(rec.boot.empty());
}

// Home from a game (CU-ARCD-19): the launcher's last picture stays over Nano's until Nano's first frame
// is on the screen, which the second present tells.
TEST_F(ColourDisplayTest, TheLaunchsPictureGoesWithTheFirstLandedFlip) {
    property_set(kMenuShownKey, "1");
    property_set(kLeftPictureKey, "1");
    rec.over = 1;
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_TRUE(rec.expected);
    EXPECT_FALSE(rec.expects);                // a panel lit later has none
    EXPECT_EQ(propOr(kLeftPictureKey), "<unset>");   // for this Nano only
    void (*first)() = rec.hook;
    present();
    EXPECT_EQ(rec.offs, 0);
    present();
    EXPECT_EQ(rec.offs, 1);
    EXPECT_EQ(rec.over, 0);
    EXPECT_TRUE(rec.hook != first);           // the colour's alone again: no cost afterwards
    present();
    EXPECT_EQ(rec.offs, 1);
    EXPECT_TRUE(rec.boot.empty());            // not the boot's first menu
}

TEST_F(ColourDisplayTest, WithoutOneNothingIsCounted) {
    property_set(kMenuShownKey, "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_FALSE(rec.expected);
    void (*later)() = rec.hook;
    present();
    present();
    EXPECT_TRUE(rec.hook == later);
    EXPECT_EQ(rec.offs, 0);
}

TEST_F(ColourDisplayTest, ARefusedPlaneIsTriedAgain) {
    property_set(kMenuShownKey, "1");
    property_set(kLeftPictureKey, "1");
    rec.over = 1;
    rec.refuses = 2;
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    for (int i = 0; i < 3; i++) present();
    EXPECT_EQ(rec.over, 1);
    present();
    EXPECT_EQ(rec.over, 0);
    EXPECT_EQ(rec.offs, 3);
}

// Quick Resume draws one frame and leaves: the plane would lie over the next game.
TEST_F(ColourDisplayTest, ASingleFrameTakesTheLaunchsPictureOffToo) {
    property_set(kMenuShownKey, "1");
    property_set(kLeftPictureKey, "1");
    rec.over = 1;
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_TRUE(d->releaseForChild());
    EXPECT_EQ(rec.over, 0);
    EXPECT_EQ(rec.offs, 1);
}

TEST_F(ColourDisplayTest, TheBootPictureEndsBeforeItsBuffersGo) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->bootStatus("menu");                    // no display yet: nothing to paint
    rec.active = false;
    d->bootStatus("menu");
    rec.boot.clear();
    rec.active = true;
    d->startScanout(-1, false, nullptr);
    EXPECT_TRUE(d->releaseForChild());
    EXPECT_EQ(rec.boot, std::vector<std::string>{"over"});
    d->bootStatus("theme");
    EXPECT_EQ(rec.boot, std::vector<std::string>{"over"});
    EXPECT_EQ(propOr(kMenuShownKey), "<unset>");
}

TEST_F(ColourDisplayTest, TheOverlayProcessPaintsNoBootStatus) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, true, nullptr);
    d->bootStatus("theme");
    EXPECT_TRUE(rec.boot.empty());
}

TEST_F(ColourDisplayTest, TheCapabilityFollowsTheCrtc) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.colour"), "1");  // CRTC 31 has a CTM
    EXPECT_TRUE(rec.hook != nullptr);
    d.reset();
    EXPECT_TRUE(rec.hook == nullptr);  // the hooks go with the display
    EXPECT_TRUE(rec.stopHook == nullptr);
    rec.crtcs = {{32, true}};          // a gamma LUT alone
    d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.colour"), "0");
}

TEST_F(ColourDisplayTest, AppliedAtTheFirstPresentAndOnChange) {
    property_set("persist.gammaos.nano.display.saturation", "50");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_TRUE(card.sets.empty());  // nothing before a present
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=blob", "31:102=0"}));
    EXPECT_NEAR(ctmValues(card.setData[101]).at(0), 0.6155, 1e-6);
    // A present with nothing changed sets nothing.
    card.sets.clear();
    present();
    EXPECT_TRUE(card.sets.empty());
    // Night Light on: only the LUT changes (the CTM keeps the saturation).
    property_set("persist.thimsy.night_display.activated", "1");
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:102=blob"}));
    const std::vector<drm_color_lut> lut = lutEntries(card.setData[102]);
    ASSERT_EQ(lut.size(), 256u);
    EXPECT_EQ(lut[255].blue, (uint16_t)lround(0.509417025 * 65535));
    // The file for the plane hook.
    const std::string file = compat_test::readFile(dir_ / "colour");
    EXPECT_EQ(file.rfind("thimsy-colour 1\nmatrix 0.615500000 ", 0), 0u) << file;
    EXPECT_NE(file.find("\ngains 1.000000000 0.748795235 0.509417025\n"), std::string::npos) << file;
    // Back to the defaults: both cleared.
    card.sets.clear();
    property_set("persist.thimsy.night_display.activated", "0");
    property_set("persist.gammaos.nano.display.saturation", "100");
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=0", "31:102=0"}));
}

// Where the CRTC has no CTM the rows are hidden, so stored values are not applied; what an earlier
// client left in its gamma LUT is cleared.
TEST_F(ColourDisplayTest, NoCtmClearsAndAppliesNothing) {
    rec.crtcs = {{32, true}};
    property_set("persist.thimsy.night_display.activated", "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"32:202=0"}));
}

TEST_F(ColourDisplayTest, NothingWhileReleased) {
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    card.sets.clear();
    ASSERT_TRUE(d->releaseForChild());
    property_set("persist.gammaos.nano.display.reading", "1");
    present();  // the child's: never touched
    EXPECT_TRUE(card.sets.empty());
    ASSERT_TRUE(d->reacquire());
    present();  // after the take-back everything is set again, the change included
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=blob", "31:102=0"}));
    EXPECT_NEAR(ctmValues(card.setData[101]).at(0), 0.2126, 1e-6);
}

TEST_F(ColourDisplayTest, DcDimmingHoldsTheFloor) {
    backlight(1000, 100);  // NanoMenu set 10 % before the first present
    put(dir_ / "device.json", "{\"panels\": {\"count\": 1, \"pwm_floor\": 0.25}}");
    property_set("persist.gammaos.dcdimmingemulation", "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_EQ(brightness(), "250");  // held at the floor
    // ... and the rest of the dimming in the LUT: (0.1 / 0.25)^(1 / 2.2) on every channel.
    std::vector<drm_color_lut> lut = lutEntries(card.setData[102]);
    ASSERT_EQ(lut.size(), 256u);
    EXPECT_EQ(lut[255].red, (uint16_t)lround(0.659353290 * 65535));
    EXPECT_NE(compat_test::readFile(dir_ / "colour").find("\ndim 0.659353291\n"), std::string::npos);
    // The brightness goes above the floor: NanoBacklight.h writes it, Power publishes it.
    put(dir_ / "backlight/panel/brightness", "502\n");
    property_set("sys.thimsy.display.backlight", "128/255");
    present();
    EXPECT_EQ(brightness(), "502");  // the level asked for (128 / 255 of 1000)
    EXPECT_EQ(card.values[102], 0u);  // no dim
    // Down again below the floor.
    put(dir_ / "backlight/panel/brightness", "39\n");
    property_set("sys.thimsy.display.backlight", "10/255");
    present();
    EXPECT_EQ(brightness(), "250");
    lut = lutEntries(card.setData[102]);
    ASSERT_EQ(lut.size(), 256u);
    EXPECT_EQ(lut[255].green, (uint16_t)lround(pow((10.0 / 255.0) / 0.25, 1.0 / 2.2) * 65535));
    // DC dimming off: the level asked for, no dim.
    property_set("persist.gammaos.dcdimmingemulation", "0");
    present();
    EXPECT_EQ(brightness(), "39");
    EXPECT_EQ(card.values[102], 0u);
}

TEST_F(ColourDisplayTest, DcDimmingWithoutAFloorUsesTheGuess) {
    backlight(255, 10);
    property_set("persist.gammaos.dcdimmingemulation", "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_EQ(brightness(), "51");  // a fifth of 255
}

// No backlight to hold at the floor: the picture is not dimmed on top of the low level. One that turns
// up later is found at the next change.
TEST_F(ColourDisplayTest, DcDimmingWithoutABacklightLeavesThePicture) {
    put(dir_ / "device.json", "{\"panels\": {\"pwm_floor\": 0.25}}");
    property_set("persist.gammaos.dcdimmingemulation", "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    property_set("sys.thimsy.display.backlight", "10/255");
    present();
    EXPECT_EQ(card.values[102], 0u);
    EXPECT_NE(compat_test::readFile(dir_ / "colour").find("\ndim 1.000000000\n"), std::string::npos);
    backlight(1000, 35);
    property_set("sys.thimsy.display.backlight", "9/255");
    present();
    EXPECT_EQ(brightness(), "250");
    EXPECT_NE(card.values[102], 0u);
}

// The next program may have no plane hook, and then nothing could change the dim on the CRTC while the
// player turns the brightness up: Nano leaves the level itself and an undimmed picture.
TEST_F(ColourDisplayTest, TheDcDimGoesBeforeTheCardDoes) {
    backlight(1000, 100);
    put(dir_ / "device.json", "{\"panels\": {\"pwm_floor\": 0.25}}");
    property_set("persist.gammaos.dcdimmingemulation", "1");
    property_set("persist.gammaos.nano.display.saturation", "50");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_EQ(brightness(), "250");
    std::vector<std::string> levels;
    card.onSet = [&] { levels.push_back(brightness()); };
    card.sets.clear();
    ASSERT_TRUE(d->releaseForChild());
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:102=0"}));  // the saturation stays on the CTM
    EXPECT_EQ(levels, (std::vector<std::string>{"100"}));
    EXPECT_EQ(brightness(), "100");
    EXPECT_NE(compat_test::readFile(dir_ / "colour").find("\ndim 1.000000000\n"), std::string::npos);
    ASSERT_TRUE(d->reacquire());
    present();
    EXPECT_EQ(brightness(), "250");
    card.onSet = nullptr;
}

// Two built-in panels: each CRTC gets what its own properties take, the DC dim included.
TEST_F(ColourDisplayTest, TwoPanelsEachByItsOwnProperties) {
    backlight(1000, 100);
    put(dir_ / "device.json", "{\"panels\": {\"count\": 2, \"pwm_floor\": 0.25}}");
    property_set("persist.gammaos.dcdimmingemulation", "1");
    property_set("persist.gammaos.nano.display.saturation", "50");
    rec.crtcs = {{31, true}, {32, true}};
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.colour"), "1");
    present();
    // CRTC 32 has no CTM: the dim alone, through its longer LUT.
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=blob", "31:102=blob", "32:202=blob"}));
    const uint16_t dimmed = (uint16_t)lround(0.659353290 * 65535);  // as DcDimmingHoldsTheFloor
    std::vector<drm_color_lut> lut = lutEntries(card.setData[102]);
    ASSERT_EQ(lut.size(), 256u);
    EXPECT_EQ(lut[255].red, dimmed);
    lut = lutEntries(card.setData[202]);
    ASSERT_EQ(lut.size(), 1024u);
    EXPECT_EQ(lut[1023].red, dimmed);
}

// The rows are offered by the screen Nano shows on. Hidden there, the other panel is left plain too.
TEST_F(ColourDisplayTest, TheMainPanelDecidesTheCapability) {
    property_set("persist.gammaos.nano.display.saturation", "50");
    rec.crtcs = {{32, true}, {31, true}};
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    EXPECT_EQ(propOr("sys.thimsy.display.colour"), "0");
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"32:202=0", "31:101=0", "31:102=0"}));
}

// One panel's LUT refused: the other panel has its colour, and the next change sets both of the
// refused one's parts again, since what it holds is not known.
TEST_F(ColourDisplayTest, ARefusedPanelIsSetWholeAtTheNextChange) {
    property_set("persist.gammaos.nano.display.saturation", "50");
    property_set("persist.thimsy.night_display.activated", "1");
    rec.crtcs = {{31, true}, {32, true}};
    card.refuseProp = 102;
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=blob", "32:202=blob"}));
    EXPECT_TRUE(card.blobs.empty());
    card.sets.clear();
    card.refuseProp = 0;
    property_set("persist.thimsy.night_display.temperature", "3500");
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=blob", "31:102=blob", "32:202=blob"}));
}

// A panel the boot window's rescan lights after the splash gets the colour as well.
TEST_F(ColourDisplayTest, ALatePanelGetsTheColour) {
    property_set("persist.thimsy.night_display.activated", "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=0", "31:102=blob"}));
    card.sets.clear();
    rec.crtcs = {{31, true}, {32, true}};
    publishPanelMainNow();
    present();
    EXPECT_EQ(card.sets, (std::vector<std::string>{"31:101=0", "31:102=blob", "32:202=blob"}));
}

// Every row of the colour is followed while Nano runs.
TEST_F(ColourDisplayTest, EveryRowIsFollowed) {
    property_set("persist.thimsy.night_display.activated", "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    const struct { const char* key; const char* value; const char* set; } rows[] = {
        {"persist.thimsy.night_display.temperature", "3500", "31:102=blob"},
        {"persist.gammaos.nano.display.cal_r", "90", "31:102=blob"},
        {"persist.gammaos.nano.display.cal_g", "80", "31:102=blob"},
        {"persist.gammaos.nano.display.cal_b", "70", "31:102=blob"},
        {"persist.gammaos.nano.display.saturation", "50", "31:101=blob"},
        {"persist.gammaos.nano.display.reading", "1", "31:101=blob"},
    };
    for (const auto& r : rows) {
        SCOPED_TRACE(r.key);
        card.sets.clear();
        property_set(r.key, r.value);
        present();
        EXPECT_EQ(card.sets, (std::vector<std::string>{r.set}));
    }
}

// The backlight held at the floor, then the monitor becomes the main screen: in Dual Screen the panel
// stays lit beside it, so it goes back to the level asked for, and is held again on the way back.
TEST_F(ColourDisplayTest, AMoveToTheMonitorLetsTheFloorGo) {
    backlight(1000, 100);
    put(dir_ / "device.json", "{\"panels\": {\"pwm_floor\": 0.25}}");
    property_set("persist.gammaos.dcdimmingemulation", "1");
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_EQ(brightness(), "250");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    rec.crtcs = {{31, false}};
    ASSERT_TRUE(followRoute());
    present();
    EXPECT_EQ(brightness(), "100");
    EXPECT_NE(compat_test::readFile(dir_ / "colour").find("\ndim 1.000000000\n"), std::string::npos);
    property_set("sys.thimsy.display.output", "panel");
    rec.crtcs = {{31, true}};
    ASSERT_TRUE(followRoute());
    present();
    EXPECT_EQ(brightness(), "250");
}

// Docked on a monitor, the colour shows there but the panel's backlight is not touched.
TEST_F(ColourDisplayTest, DockedNoDcDim) {
    backlight(1000, 100);
    put(dir_ / "device.json", "{\"panels\": {\"pwm_floor\": 0.25}}");
    property_set("persist.gammaos.dcdimmingemulation", "1");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    property_set("persist.thimsy.night_display.activated", "1");
    rec.crtcs = {{31, false}};
    std::unique_ptr<nanoplat::Display> d = make();
    d->startScanout(-1, false, nullptr);
    present();
    EXPECT_EQ(brightness(), "100");
    const std::vector<drm_color_lut> lut = lutEntries(card.setData[102]);
    ASSERT_EQ(lut.size(), 256u);
    EXPECT_EQ(lut[255].red, 65535);  // Night Light's red is untouched, and no dim
    EXPECT_EQ(propOr("sys.thimsy.display.gains"), "1");
    EXPECT_EQ(propOr("sys.thimsy.display.dcdimming"), "0");  // so no row that would do nothing
    EXPECT_NE(compat_test::readFile(dir_ / "colour").find("\ndim 1.000000000\n"), std::string::npos);
}

// --- A gamma table alone (the RG ARCs: Cap::DisplayGains) ---

TEST(LinuxDisplayColour, TheGammaTableSwitchInDeviceJson) {
    compat_test::ScratchDir dir;
    const std::string path = dir / "device.json";
    EXPECT_FALSE(readGammaTable(path));  // no file
    const struct { const char* text; bool on; } files[] = {
        {"{\"panels\": {\"gamma_table\": true}}", true},
        {"{\"panels\": {\"gamma_table\": false}}", false},
        {"{\"panels\": {\"count\": 1}}", false},
        {"{}", false},
        {"not json", false},
    };
    for (const auto& f : files) {
        FILE* out = fopen(path.c_str(), "w");
        ASSERT_TRUE(out != nullptr);
        fputs(f.text, out);
        fclose(out);
        EXPECT_EQ(readGammaTable(path), f.on) << f.text;
    }
}

class GammaTableTest : public ColourDisplayTest {
 protected:
    using Sets = std::vector<std::string>;
    void SetUp() override {
        ColourDisplayTest::SetUp();
        rec.crtcs = {{32, true}};
        put(dir_ / "device.json", "{\"panels\": {\"gamma_table\": true, \"pwm_floor\": 0.25}}");
        card.onSet = [this] { atSet.push_back(brightness()); };
    }
    void TearDown() override {
        setHookLinked(nullptr);
        ColourDisplayTest::TearDown();
    }
    std::unique_ptr<nanoplat::Display> home() {
        std::unique_ptr<nanoplat::Display> d = make();
        d->startScanout(-1, false, nullptr);
        return d;
    }
    // A present `ms` later; what it set, with the backlight at each set in atSet.
    Sets after(int ms) {
        gNowMs += ms;
        card.sets.clear();
        atSet.clear();
        present();
        return card.sets;
    }
    // NanoBacklight.h's write, then Power's key.
    void level(int v) {
        put(dir_ / "backlight/panel/brightness", std::to_string(v) + "\n");
        property_set("sys.thimsy.display.backlight", (std::to_string(v) + "/255").c_str());
    }
    uint16_t lastGreen() {
        const std::vector<drm_color_lut> lut = lutEntries(card.setData[202]);
        return lut.size() == 1024 ? lut[1023].green : 0;
    }
    std::string file() { return compat_test::readFile(dir_ / "colour"); }
    Sets atSet;
};

TEST_F(GammaTableTest, TheCapabilitiesFollowTheCrtcAndTheDeviceFile) {
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(propOr("sys.thimsy.display.gains"), "1");
    EXPECT_EQ(propOr("sys.thimsy.display.colour"), "0");  // no CTM: no Saturation, no Reading Mode
    d.reset();
    put(dir_ / "device.json", "{\"panels\": {\"gamma_table\": false}}");
    d = home();
    EXPECT_EQ(propOr("sys.thimsy.display.gains"), "0");  // switched off for a device whose screen blinks
    d.reset();
    rec.crtcs = {{31, true}};  // a CTM needs no switch
    d = home();
    EXPECT_EQ(propOr("sys.thimsy.display.gains"), "1");
    EXPECT_EQ(propOr("sys.thimsy.display.colour"), "1");
    d.reset();
    rec.crtcs = {{33, true}};  // neither
    d = home();
    EXPECT_EQ(propOr("sys.thimsy.display.gains"), "0");
}

// DC Dimming Emulation holds the panel's backlight: its row goes while Nano shows on a monitor.
TEST_F(GammaTableTest, TheDcDimmingRowIsTheBuiltInPanels) {
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(propOr("sys.thimsy.display.dcdimming"), "1");
    property_set("sys.thimsy.display.output", "HDMI-A-1");
    rec.crtcs = {{32, false}};
    ASSERT_TRUE(followRoute());
    EXPECT_EQ(propOr("sys.thimsy.display.gains"), "1");  // Night Light works on the monitor
    EXPECT_EQ(propOr("sys.thimsy.display.dcdimming"), "0");
    property_set("sys.thimsy.display.output", "panel");
    rec.crtcs = {{32, true}};
    ASSERT_TRUE(followRoute());
    EXPECT_EQ(propOr("sys.thimsy.display.dcdimming"), "1");
    d.reset();
    put(dir_ / "device.json", "{\"panels\": {\"gamma_table\": false}}");
    d = home();
    EXPECT_EQ(propOr("sys.thimsy.display.dcdimming"), "0");
}

TEST_F(GammaTableTest, OneTableOnceTheRowsRest) {
    property_set("persist.thimsy.night_display.activated", "1");
    property_set("persist.gammaos.nano.display.saturation", "50");  // kept from another device: not applied
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(after(0), (Sets{"32:202=blob"}));  // at the first present, with no table to take off
    EXPECT_EQ(lastGreen(), (uint16_t)lround(0.748795235 * 65535));
    EXPECT_EQ(file().rfind("thimsy-colour 1\nmatrix 1.000000000 0.000000000 ", 0), 0u) << file();
    EXPECT_FALSE(colourSettling());
    // A held slider: nothing until it has rested, then the old table off and the new one on, once.
    for (const char* k : {"3000", "3050", "3100"}) {
        property_set("persist.thimsy.night_display.temperature", k);
        EXPECT_TRUE(colourSettling());  // the home keeps drawing until it is set
        EXPECT_EQ(after(200), Sets()) << k;
    }
    EXPECT_EQ(after(299), Sets());
    EXPECT_EQ(after(1), (Sets{"32:202=0", "32:202=blob"}));
    EXPECT_FALSE(colourSettling());
    EXPECT_EQ(after(1000), Sets());
    // Moved and put back: the table is right, so it is left alone.
    property_set("persist.thimsy.night_display.temperature", "3500");
    EXPECT_EQ(after(100), Sets());
    property_set("persist.thimsy.night_display.temperature", "3100");
    EXPECT_EQ(after(100), Sets());
    EXPECT_EQ(after(300), Sets());
    // Off: one clear.
    property_set("persist.thimsy.night_display.activated", "0");
    EXPECT_EQ(after(0), Sets());
    EXPECT_EQ(after(300), (Sets{"32:202=0"}));
}

// After a game the CRTC still holds the table: nothing to set, unless the game left another.
TEST_F(GammaTableTest, ATableThatIsRightIsLeftAlone) {
    property_set("persist.thimsy.night_display.activated", "1");
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(after(0), (Sets{"32:202=blob"}));
    ASSERT_TRUE(d->releaseForChild());
    // The hook's own rounding: one step off.
    std::vector<uint8_t>& data = card.setData[202];
    drm_color_lut e;
    memcpy(&e, data.data() + 500 * sizeof(e), sizeof(e));
    e.blue = (uint16_t)(e.blue + 1);
    memcpy(data.data() + 500 * sizeof(e), &e, sizeof(e));
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(after(0), Sets());
    ASSERT_TRUE(d->releaseForChild());
    e.blue = (uint16_t)(e.blue + 1);
    memcpy(data.data() + 500 * sizeof(e), &e, sizeof(e));
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(after(0), (Sets{"32:202=0", "32:202=blob"}));
}

// One table serves every CRTC: one left on the panel would keep the monitor from it.
TEST_F(GammaTableTest, TheOtherCrtcsTableGoesFirst) {
    card.crtcs[34] = {{402, "GAMMA_LUT", DRM_MODE_PROP_BLOB, 77},
                      {403, "GAMMA_LUT_SIZE", DRM_MODE_PROP_RANGE | DRM_MODE_PROP_IMMUTABLE, 1024}};
    property_set("persist.thimsy.night_display.activated", "1");
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(after(0), (Sets{"34:402=0", "32:202=blob"}));
}

// Refused (another CRTC holds it): the rows go and nothing is applied, until the next splash asks again.
TEST_F(GammaTableTest, ARefusedTableHidesTheRows) {
    backlight(255, 25);
    property_set("persist.thimsy.night_display.activated", "1");
    property_set("persist.gammaos.dcdimmingemulation", "1");
    card.refuseProp = 202;
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(after(0), Sets());
    EXPECT_EQ(propOr("sys.thimsy.display.gains"), "0");
    EXPECT_EQ(propOr("sys.thimsy.display.dcdimming"), "0");
    EXPECT_EQ(brightness(), "25");  // not held at the floor with nothing to dim the picture
    EXPECT_NE(file().find("\ngains 1.000000000 1.000000000 1.000000000\ndim 1.000000000\n"), std::string::npos) << file();
    card.refuseProp = 0;
    ASSERT_TRUE(d->releaseForChild());
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(propOr("sys.thimsy.display.gains"), "1");
    EXPECT_EQ(after(0), (Sets{"32:202=blob"}));
    EXPECT_EQ(brightness(), "64");
}

// The dimming table and the raised backlight are never apart the bright way round: every set finds the
// backlight at the level, and the floor (64 of 255) comes after the last one.
TEST_F(GammaTableTest, DcDimmingNeverFlashesBright) {
    backlight(255, 25);
    property_set("persist.gammaos.dcdimmingemulation", "1");
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(after(0), (Sets{"32:202=blob"}));
    EXPECT_EQ(atSet, (Sets{"25"}));
    EXPECT_EQ(brightness(), "64");
    EXPECT_EQ(lastGreen(), (uint16_t)lround(pow((25.0 / 255.0) / 0.25, 1.0 / 2.2) * 65535));
    // Another level below the floor: undimmed at once, dimmed again once it rests.
    level(38);
    EXPECT_EQ(after(0), (Sets{"32:202=0"}));
    EXPECT_EQ(atSet, (Sets{"38"}));
    EXPECT_EQ(brightness(), "38");
    level(39);
    EXPECT_EQ(after(200), Sets());
    EXPECT_EQ(after(300), (Sets{"32:202=blob"}));
    EXPECT_EQ(atSet, (Sets{"39"}));
    EXPECT_EQ(brightness(), "64");
    EXPECT_EQ(lastGreen(), (uint16_t)lround(pow((39.0 / 255.0) / 0.25, 1.0 / 2.2) * 65535));
    // Night Light meanwhile: the backlight goes down before the old table goes.
    property_set("persist.thimsy.night_display.activated", "1");
    EXPECT_EQ(after(0), Sets());
    EXPECT_EQ(after(300), (Sets{"32:202=0", "32:202=blob"}));
    EXPECT_EQ(atSet, (Sets{"39", "39"}));
    EXPECT_EQ(brightness(), "64");
    property_set("persist.thimsy.night_display.activated", "0");
    after(0);
    after(300);
    // The same level set again: held at the floor at once, the table left alone.
    level(39);
    EXPECT_EQ(after(0), Sets());
    EXPECT_EQ(brightness(), "64");
    // Above the floor: the dim goes, and the backlight stays where it was set.
    level(128);
    EXPECT_EQ(after(0), (Sets{"32:202=0"}));
    EXPECT_EQ(after(300), Sets());
    EXPECT_EQ(brightness(), "128");
}

// The screen goes dark for a sleep and comes back at its level: no table is set for either.
TEST_F(GammaTableTest, ASleepLeavesTheTable) {
    backlight(255, 25);
    property_set("persist.gammaos.dcdimmingemulation", "1");
    std::unique_ptr<nanoplat::Display> d = home();
    after(0);
    level(0);
    EXPECT_EQ(after(0), Sets());
    EXPECT_EQ(after(1000), Sets());
    EXPECT_EQ(brightness(), "0");
    level(25);
    EXPECT_EQ(after(0), Sets());
    EXPECT_EQ(brightness(), "64");
    EXPECT_EQ(after(300), Sets());
}

// A launch: the dim leaves the table and the backlight goes to the level first; Night Light stays.
TEST_F(GammaTableTest, TheDcDimGoesBeforeTheCardDoes) {
    backlight(255, 25);
    property_set("persist.gammaos.dcdimmingemulation", "1");
    property_set("persist.thimsy.night_display.activated", "1");
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(after(0), (Sets{"32:202=blob"}));
    EXPECT_EQ(brightness(), "64");
    card.sets.clear();
    atSet.clear();
    ASSERT_TRUE(d->releaseForChild());
    EXPECT_EQ(card.sets, (Sets{"32:202=0", "32:202=blob"}));
    EXPECT_EQ(atSet, (Sets{"25", "25"}));
    EXPECT_EQ(brightness(), "25");
    EXPECT_EQ(lastGreen(), (uint16_t)lround(0.748795235 * 65535));
    EXPECT_NE(file().find("\ngains 1.000000000 0.748795235 0.509417025\ndim 1.000000000\n"), std::string::npos) << file();
    // Back at the home it is dimmed again, never brighter on the way.
    ASSERT_TRUE(d->reacquire());
    EXPECT_EQ(after(0), (Sets{"32:202=0", "32:202=blob"}));
    EXPECT_EQ(atSet, (Sets{"25", "25"}));
    EXPECT_EQ(brightness(), "64");
    // A level set just before the launch, not presented yet: it stays as it was set.
    level(38);
    card.sets.clear();
    atSet.clear();
    ASSERT_TRUE(d->releaseForChild());
    EXPECT_EQ(atSet, (Sets{"38", "38"}));
    EXPECT_EQ(brightness(), "38");
}

// Above the floor nothing is dimmed, so a launch sets nothing.
TEST_F(GammaTableTest, NoDcDimNothingToTakeOff) {
    backlight(255, 128);
    property_set("persist.gammaos.dcdimmingemulation", "1");
    property_set("persist.thimsy.night_display.activated", "1");
    std::unique_ptr<nanoplat::Display> d = home();
    EXPECT_EQ(after(0), (Sets{"32:202=blob"}));
    card.sets.clear();
    ASSERT_TRUE(d->releaseForChild());
    EXPECT_EQ(card.sets, Sets());
    EXPECT_EQ(brightness(), "128");
}

// No backlight takes the floor: no dimming on top of the low level.
TEST_F(GammaTableTest, NoBacklightNoDcDim) {
    property_set("persist.gammaos.dcdimmingemulation", "1");
    std::unique_ptr<nanoplat::Display> d = home();
    property_set("sys.thimsy.display.backlight", "10/255");
    EXPECT_EQ(after(0), Sets());
    EXPECT_NE(file().find("\ndim 1.000000000\n"), std::string::npos);
}

// --- Over a game: the overlay process keeps the file for the hook ---

class OverlayColourTest : public GammaTableTest {
 protected:
    // At a launch with DC dimming on: the level `shown` of 255 on the backlight, the picture undimmed.
    void leftByTheHome(int shown = 25) {
        backlight(255, shown);
        property_set("persist.gammaos.dcdimmingemulation", "1");
        property_set("sys.thimsy.display.backlight", "25/255");
        property_set("sys.thimsy.display.gains", "1");
        property_set("sys.thimsy.display.colour", "0");
        property_set("sys.thimsy.display.shown", "panel");
        put(dir_ / "colour", colourFileText(android::nanocolour::Settings()));
    }
    // An overlay that ended during the game: the same level held at the floor (64), its dim in the file.
    void leftByAnOverlay() {
        leftByTheHome(64);
        android::nanocolour::Settings s;
        s.dim = pow((25.0 / 255.0) / 0.25, 1.0 / 2.2);
        put(dir_ / "colour", colourFileText(s));
    }
    std::unique_ptr<nanoplat::Display> overlay() {
        std::unique_ptr<nanoplat::Display> d = make();
        d->startScanout(-1, true, nullptr);
        return d;
    }
    int tick(int ms) {
        gNowMs += ms;
        return overlayColourTick();
    }
    // The session's step: the backlight, the level, then the count.
    void step(int v, int n) {
        put(dir_ / "backlight/panel/brightness", std::to_string(v) + "\n");
        property_set("sys.thimsy.hud.brightness", std::to_string(v).c_str());
        property_set("sys.thimsy.hud.brightness.n", std::to_string(n).c_str());
    }
    bool dimIs(double level) {
        android::nanocolour::Settings s;
        s.dim = level > 0 ? pow(level / 0.25, 1.0 / 2.2) : 1.0;
        return file() == colourFileText(s);
    }
};

TEST_F(OverlayColourTest, NightLightDuringTheGame) {
    property_set("sys.thimsy.display.gains", "1");
    property_set("sys.thimsy.display.colour", "0");
    std::unique_ptr<nanoplat::Display> d = overlay();
    tick(300);
    property_set("persist.thimsy.night_display.activated", "1");
    property_set("persist.gammaos.nano.display.saturation", "50");  // this CRTC has no CTM
    EXPECT_EQ(tick(0), 300);
    EXPECT_NE(file().find("\ngains 1.000000000 1.000000000 1.000000000\n"), std::string::npos) << file();
    EXPECT_EQ(tick(300), -1);  // set, and nothing to wake for
    EXPECT_NE(file().find("\ngains 1.000000000 0.748795235 0.509417025\n"), std::string::npos) << file();
    EXPECT_NE(file().find("\nmatrix 1.000000000 0.000000000 "), std::string::npos) << file();
    // With a CTM the matrix goes with it.
    property_set("sys.thimsy.display.colour", "1");
    property_set("persist.thimsy.night_display.temperature", "2850");
    tick(0);
    tick(300);
    EXPECT_NE(file().find("\nmatrix 0.615500000 "), std::string::npos) << file();
}

// The hook linked: the picture is dimmed, then the backlight goes up. The overlay's own start, which sets
// the plain level, does not end that.
TEST_F(OverlayColourTest, AGameWithTheHookIsDimmedAgain) {
    leftByTheHome();
    std::unique_ptr<nanoplat::Display> d = overlay();
    EXPECT_EQ(tick(0), 300);
    EXPECT_TRUE(dimIs(0)) << file();
    EXPECT_EQ(tick(300), 100);
    EXPECT_TRUE(dimIs(25.0 / 255.0)) << file();
    EXPECT_EQ(brightness(), "25");
    tick(99);
    EXPECT_EQ(brightness(), "25");
    EXPECT_EQ(tick(1), 100);  // the first look, 500 ms after the start
    EXPECT_EQ(brightness(), "64");
    put(dir_ / "backlight/panel/brightness", "25\n");
    tick(100);
    EXPECT_EQ(brightness(), "64");
}

TEST_F(OverlayColourTest, TheSessionsBrightnessStepKeepsTheFloor) {
    leftByAnOverlay();
    std::unique_ptr<nanoplat::Display> d = overlay();
    tick(300);
    EXPECT_TRUE(dimIs(25.0 / 255.0)) << file();  // right already
    EXPECT_EQ(brightness(), "64");
    // Two steps up: undimmed at once over the level the session set, then dimmed, then the floor.
    step(38, 1);
    EXPECT_EQ(tick(0), 200);  // the next look at the backlight after the start
    EXPECT_TRUE(dimIs(0)) << file();
    step(51, 2);
    tick(100);
    tick(300);
    EXPECT_TRUE(dimIs(51.0 / 255.0)) << file();
    EXPECT_EQ(brightness(), "51");
    tick(99);
    EXPECT_EQ(brightness(), "51");  // the hook may not have set the table yet
    tick(1);
    EXPECT_EQ(brightness(), "64");
    // Nano's own key once the keys rest: the same level, held at the floor again at once.
    put(dir_ / "backlight/panel/brightness", "51\n");
    property_set("sys.thimsy.display.backlight", "51/255");
    tick(0);
    EXPECT_EQ(brightness(), "64");
    EXPECT_TRUE(dimIs(51.0 / 255.0)) << file();
}

// The overlay's own start sets the backlight to the level, below the floor the picture is dimmed for.
TEST_F(OverlayColourTest, TheFloorIsPutBackAfterTheOverlaysStart) {
    leftByAnOverlay();
    std::unique_ptr<nanoplat::Display> d = overlay();
    tick(300);
    put(dir_ / "backlight/panel/brightness", "25\n");
    tick(200);
    EXPECT_EQ(brightness(), "64");
    put(dir_ / "backlight/panel/brightness", "0\n");  // the screen is off: left
    tick(500);
    EXPECT_EQ(brightness(), "0");
    gNowMs += 20000;
    overlayColourTick();
    EXPECT_EQ(overlayColourTick(), -1);  // the looks end
}

// Power pressed while a change waits: the session has turned the backlight off, and nothing lights it. The
// change comes after the wake, with the hook's time counted anew.
TEST_F(OverlayColourTest, ASleepKeepsTheScreenDark) {
    leftByAnOverlay();
    std::unique_ptr<nanoplat::Display> d = overlay();
    tick(300);
    tick(20000);  // the looks at the backlight are over
    auto asleep = [&] {
        property_set("sys.thimsy.power.state", "sleeping");
        put(dir_ / "backlight/panel/brightness", "0\n");
    };
    auto awake = [&](int v) {  // as the session: the backlight as it was, then the state
        put(dir_ / "backlight/panel/brightness", std::to_string(v) + "\n");
        property_set("sys.thimsy.power.state", "awake");
    };
    // A row that rests: its table would take the backlight down to the level first.
    property_set("persist.thimsy.night_display.activated", "1");
    EXPECT_EQ(tick(0), 300);
    const std::string before = file();
    asleep();
    EXPECT_EQ(tick(400), -1);
    EXPECT_EQ(brightness(), "0");
    EXPECT_EQ(file(), before);
    awake(64);
    EXPECT_EQ(tick(5000), 300);
    EXPECT_EQ(file(), before);
    EXPECT_EQ(tick(300), 100);
    EXPECT_NE(file(), before);
    EXPECT_EQ(brightness(), "25");
    // The rise to the floor that waits for the hook, which the sleep stopped with the game.
    asleep();
    EXPECT_EQ(tick(1000), -1);
    EXPECT_EQ(brightness(), "0");
    awake(25);
    EXPECT_EQ(tick(0), 100);
    EXPECT_EQ(brightness(), "25");
    EXPECT_EQ(tick(100), -1);
    EXPECT_EQ(brightness(), "64");
    // A row changed while asleep is taken up at the wake.
    asleep();
    property_set("persist.thimsy.night_display.activated", "0");
    EXPECT_EQ(tick(1000), -1);
    EXPECT_EQ(brightness(), "0");
    awake(64);
    EXPECT_EQ(tick(0), 300);
    tick(300);
    EXPECT_TRUE(dimIs(25.0 / 255.0)) << file();
}

// No hook in the game: nothing would dim the picture, so the backlight is the level itself.
TEST_F(OverlayColourTest, NoHookNoFloor) {
    leftByTheHome();
    setHookLinked([] { return false; });
    std::unique_ptr<nanoplat::Display> d = overlay();
    tick(300);
    EXPECT_TRUE(dimIs(0)) << file();
    EXPECT_EQ(brightness(), "25");
    step(38, 1);
    tick(0);
    tick(300);
    EXPECT_TRUE(dimIs(0)) << file();
    for (int i = 0; i < 40; i++) tick(500);
    EXPECT_TRUE(dimIs(0)) << file();
    EXPECT_EQ(brightness(), "38");
    // One that links in time gets the change.
    step(39, 2);
    tick(0);
    tick(300);
    setHookLinked([] { return true; });
    tick(500);
    EXPECT_TRUE(dimIs(39.0 / 255.0)) << file();
    tick(100);
    EXPECT_EQ(brightness(), "64");
}

// The thread itself: it sleeps, a key wakes it, and the display's end stops it.
TEST_F(OverlayColourTest, TheThreadFollowsTheKeys) {
    realClock = overlayThread = true;
    property_set("sys.thimsy.display.gains", "1");
    std::unique_ptr<nanoplat::Display> d = overlay();
    property_set("persist.thimsy.night_display.activated", "1");
    EXPECT_TRUE(compat_test::eventually(
        [&] { return file().find("\ngains 1.000000000 0.748795235 0.509417025\n") != std::string::npos; }))
        << file();
    // Asleep it waits for the wake, which wakes it as well.
    property_set("sys.thimsy.power.state", "sleeping");
    property_set("persist.thimsy.night_display.activated", "0");
    property_set("sys.thimsy.power.state", "awake");
    EXPECT_TRUE(compat_test::eventually(
        [&] { return file().find("\ngains 1.000000000 1.000000000 1.000000000\n") != std::string::npos; }))
        << file();
    d.reset();
}

}  // namespace

// DUAL-PANEL (CU-DUAL-PANEL-1): device.json's main panel and turned mount, by video port, as the
// splash's panel hooks read them.
class LinuxDisplayPanels : public compat_test::StoreTest {};

TEST_F(LinuxDisplayPanels, MainPortAndMountTurn) {
    using namespace nanolinux::display;
    EXPECT_EQ(panelMainPort(""), -1);
    EXPECT_EQ(panelMainPort("1"), 1);
    EXPECT_EQ(panelMainPort("4"), -1);
    EXPECT_EQ(panelMainPort("12"), -1);
    EXPECT_EQ(panelMountTurn("180"), 180);
    EXPECT_EQ(panelMountTurn("90"), 0);   // the DRM path draws a half turn only
    EXPECT_EQ(panelMountTurn(""), 0);
    property_set("ro.thimsy.device.panels.main", "1");
    property_set("ro.thimsy.device.panels.mount_rotation.1", "180");
    EXPECT_EQ(panelMainPortHook(), 1);
    EXPECT_EQ(panelMountTurnHook(1), 180);
    EXPECT_EQ(panelMountTurnHook(0), 0);
    EXPECT_EQ(panelMountTurnHook(9), 0);
}

// The port the splash half-turns (drmSetupZeroCopy's choice, canvasturn::mountTurnedPort): the lowest
// port device.json names a mount turn for; port 1, the firmware's, with no hook or no port named.
TEST_F(LinuxDisplayPanels, TheTurnedPortIsTheLowestNamed) {
    using android::canvasturn::mountTurnedPort;
    using nanolinux::display::panelMountTurnHook;
    int named = -1;
    EXPECT_EQ(mountTurnedPort(nullptr, &named), 1);   // the firmware: no hook, persist.gsf.rot.1's port
    EXPECT_EQ(named, 0);
    EXPECT_EQ(mountTurnedPort(panelMountTurnHook, &named), 1);   // device.json names none
    EXPECT_EQ(named, 0);
    // Rules alone: one port, the bottom panel's port, and a hook that gives no turn for a quarter.
    EXPECT_EQ(mountTurnedPort([](int port) { return port == 1 ? 180 : 0; }, &named), 1);
    EXPECT_EQ(named, 1);
    EXPECT_EQ(mountTurnedPort([](int port) { return port == 0 ? 180 : 0; }, &named), 0);
    EXPECT_EQ(named, 1);
    EXPECT_EQ(mountTurnedPort([](int port) { return port == 2 ? 180 : 0; }), 2);   // the count is optional
    EXPECT_EQ(mountTurnedPort([](int port) { return port == 0 || port == 3 ? 180 : 0; }, &named), 0);
    EXPECT_EQ(named, 2);   // several: the lowest is drawn, and all are counted for the log
    // Through device.json's keys, as the splash asks (ports 0 to 3 only).
    property_set("ro.thimsy.device.panels.mount_rotation.3", "180");
    EXPECT_EQ(mountTurnedPort(panelMountTurnHook, &named), 3);
    EXPECT_EQ(named, 1);
    property_set("ro.thimsy.device.panels.mount_rotation.2", "90");   // no half turn: not named
    EXPECT_EQ(mountTurnedPort(panelMountTurnHook, &named), 3);
    EXPECT_EQ(named, 1);
    property_set("ro.thimsy.device.panels.mount_rotation.1", "180");
    EXPECT_EQ(mountTurnedPort(panelMountTurnHook, &named), 1);
    EXPECT_EQ(named, 2);
    property_set("ro.thimsy.device.panels.mount_rotation.0", "180");
    EXPECT_EQ(mountTurnedPort(panelMountTurnHook, &named), 0);
    EXPECT_EQ(named, 3);
}
