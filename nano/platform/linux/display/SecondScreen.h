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

// Dual Screen's second screen at the Linux home (DUAL-1b2; DECISIONS.md CU-DUAL-9 to CU-DUAL-11): the
// parts of platform/linux/SecondScreenSeam.cpp that need no GPU, unit-tested in
// platform/linux/tests/secondscreen_test.cpp.
//
// The home holds the card (Nano is its master, display/Display.h). While thimsy-session arranges Dual
// Screen it names the main screen as the output (sys.thimsy.display.output), which Nano's splash
// lights as before, and the second one in kSecondKey. The seam lights that second connector itself,
// on a CRTC the splash left off (the splash turns every other CRTC off, so each splash lights it
// again), at its own mode, and flips its own three buffers there. Nano's Dual Screen pass draws into
// them through the seam's surface, as nano-144 draws into SurfaceFlinger's layer on the second
// display.
//
// - plan(): the connector's CRTC (the first it can use that is not lit), its mode (a monitor's
//   pickOutputMode, up to 1920x1080, else its own; a panel's preferred mode) and its turn
//   (a monitor is never turned; a panel by the rotation contract, its own DRM panel orientation
//   first, as Display.h's chooseRotation for the main panel).
// - Nano's home draws each frame with one matrix (sDrmRotMat: the main screen's turn and the y-flip a
//   scanout buffer needs), and the Dual Screen pass draws the second screen with it too. The seam
//   gives the pass a canvas the matrix fits (canvasSize) and copies it to the second screen's buffer
//   turned by blitMatrix; when the two screens need the same matrix the pass draws into the buffer
//   itself (direct).
// - FlipChain: the three buffers. The first frame is a modeset (SETCRTC); later ones are flips with no
//   event (the home reads its own flips' events from the same descriptor, drmDrainPageFlipEvents). A
//   flip refused with EBUSY means the last one is still queued: the frame waits, and the next present's
//   frame takes its place, so the home never waits on the second screen. When no present follows (the
//   Control Center's black frame as it leaves, a closed menu's last one), settle() sends it.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

#include <thimsy/kms.h>

namespace nanolinux {
namespace secondscreen {

// The session's name of the second screen while Dual Screen is arranged (a connector name such as
// "HDMI-A-1" or "DSI-1"; "" otherwise). linux/docs/session.md, "Dual Screen".
constexpr const char kSecondKey[] = "sys.thimsy.display.second";

// A 2x2 matrix stored as Nano's sDrmRotMat is (column-major: m[0] m[1] the first column).
struct Mat {
    float m[4] = {1.0f, 0.0f, 0.0f, 1.0f};
};

// The matrix Nano's home draws a screen turned by turnDeg (0, 90, 180, 270) with: initShaders' quarter
// turn, then the y-flip a buffer flipped to the screen needs (drmSetupZeroCopy's PRIME flip).
Mat outputMatrix(int turnDeg);
// a * b, and a's transpose (its inverse: every matrix here is a turn, a flip or both).
Mat multiply(const Mat& a, const Mat& b);
Mat transpose(const Mat& a);
bool isIdentity(const Mat& a);
// Whether the matrix swaps the axes (a quarter turn).
bool swapsAxes(const Mat& a);
// What the copy to the second screen's buffer samples the canvas with: the canvas point under the
// buffer's point q is blitMatrix * q (both in clip space). Identity when the two matrices are one.
Mat blitMatrix(const Mat& draw, const Mat& out);

// The size Nano lays a screen of mode width x height turned by turnDeg out at (a quarter turn swaps it).
void logicalSize(uint32_t width, uint32_t height, int turnDeg, int* w, int* h);
// The canvas the pass draws a screen of logicalW x logicalH into with the matrix `draw`: the logical
// size, swapped when the matrix swaps the axes (as the home's own buffer is its native size).
void canvasSize(int logicalW, int logicalH, const Mat& draw, int* w, int* h);

// Whether a connector of this name is a monitor's (HDMI, DP, DVI, VGA ...) rather than a built-in
// panel's (DSI, eDP, LVDS, DPI, SPI).
bool isMonitor(const std::string& connector);

// The mode a second screen gets: a monitor's by pickOutputMode (Display.h); a panel's, and that of a
// monitor with none up to 1920x1080, the preferred one (else the first). -1 when the list is empty.
int pickMode(const std::vector<thimsy::kms::Mode>& modes, bool monitor);

// Where and how the second screen is lit.
struct Plan {
    std::string connector;
    uint32_t connectorId = 0;
    uint32_t crtcId = 0;
    thimsy::kms::Mode mode;
    bool monitor = false;
    int turnDeg = 0;
};

// The rotation of a panel second screen, from the contract's sources in rotation_source's order
// (Display.h): rotationSource is that key's text, panelOrientation the connector's DRM property,
// fbcon the text of fbcon's rotate file ("" when none) and deviceRotation device.json's degrees. 0
// when none names one.
int panelTurn(const std::string& rotationSource, const std::string& panelOrientation, const std::string& fbcon,
              const std::string& deviceRotation);

// Reads the card on fd and plans the connector: false with *why when it is not on the card, not
// connected, has no CRTC left or no mode. The turn is the caller's (panelTurn) and left 0.
// A monitor's modes are read from it now (an EDID read), as it may have come since the splash.
// lease: fd is a lease of the second screen's objects (the overlay's), so every CRTC it lists is the
// caller's own, lit or not: an overlay the stage started again finds the CRTC still lit by the one
// before it (the stage holds the lease open), and lights it again. On the whole card (the home) a
// lit CRTC is the main screen's and is left alone.
bool plan(int fd, const thimsy::kms::IoctlFn& io, const std::string& connector, Plan* out, std::string* why,
          bool lease = false);

// What poll() says (the seam's State): whether Dual Screen's second screen is lit here, an id that
// changes when it must be made again, and whether the main screen is a monitor.
struct Want {
    bool on = false;
    uint64_t id = 0;
    bool mainIsMonitor = false;
    bool builtInPanel = false;   // the device's other panel (panelWant), not Dual Screen's second screen
};

// The home (CU-DUAL-11): the second screen the session names, while the home is shown and on the
// other kind of screen (onOutput: the home is on the listed output, a monitor); made again after
// each splash.
Want homeWant(const std::string& second, bool shown, bool onOutput, unsigned splashes);

// The overlay process (CU-DUAL-12): the second screen while it holds that screen's lease and the
// session has arranged Dual Screen (mainNow, sys.gammaos.display.main_now: "monitor" or "panel").
Want overlayWant(const std::string& second, bool leased, const std::string& mainNow);

// The overlay process on a two-panel device (DUAL-PANEL-b3, CU-DUAL-PANEL-7): the bottom panel the
// session names (sys.thimsy.display.panel_second) while the overlay holds its lease, for the Control
// Center; never the main screen a monitor.
Want panelWant(const std::string& panelSecond, bool leased);

// The overlay process's choice between the two (poll(), SecondScreenSeam.cpp): Dual Screen's second
// screen while it is wanted (`dual`, overlayWant's answer); else the bottom panel while that is
// (`panel`, panelWant's); else nothing is lit and Dual Screen's answer stands, which still says
// whether the main screen is the monitor. A one-panel device docked in Dual Screen whose game got no
// leases is that last case: the overlay draws on the monitor, and the built-in screen's touches are
// not that menu's (NanoMenu's mTargetMonitor).
Want overlayChoice(const Want& dual, const Want& panel);

// The lease descriptor thimsy-stage names (kms::kLeaseFdEnv): -1 when the text is not a number
// between 0 and 1023.
int parseLeaseFd(const char* text);

// Round 2's D1 (docs/linux/DECISIONS.md CU-REVIEW-46): removes, with RMFB, every framebuffer fd's
// open file still holds (GETRESOURCES lists the calling file's own framebuffers only). The overlay
// calls it on its Dual Screen lease before its first second screen: the lease's file outlives an
// overlay that crashed, and that overlay's buffers stay with it until RMFB, as the lease is
// thimsy-stage's until the launch ends. The number removed (0 when there were none); -1 with *err
// when the list cannot be read, and with *err the first RMFB refused (the rest are still tried).
int removeFileFbs(int fd, const thimsy::kms::IoctlFn& io, std::string* err);

// The framebuffer Nano's main frames were drawing into when a pass on the second screen began, bound
// again once that pass is out. The overlay's main frames go into its plane layer's canvas, which stays
// bound from one frame to the next: with 0 left in its place, the first menu frame back on the main
// screen after the second screen went away was drawn nowhere, and an older one shown.
class MainTarget {
 public:
    // A pass begins with `bound` bound; `own`: one of the second screen's own (bound twice for one pass).
    void left(uint32_t bound, bool own) {
        if (!own) fbo_ = bound;
    }
    // The pass is out: what to bind again, 0 when none was noted.
    uint32_t back() {
        const uint32_t fbo = fbo_;
        fbo_ = 0;
        return fbo;
    }

 private:
    uint32_t fbo_ = 0;
};

// The three buffers of a lit second screen (above).
class FlipChain {
 public:
    static constexpr int kSlots = 3;
    // How long a refused frame waits for a newer one before settle() sends it: longer than any gap
    // between the frames of a menu in motion, whose next frame a flip sent before it would only delay.
    static constexpr int64_t kSettleMs = 100;

    FlipChain(int fd, thimsy::kms::IoctlFn io, const Plan& plan, const uint32_t (&fbIds)[kSlots]);

    // The buffer to draw the next frame into: the frame waiting for its flip if one is, else one
    // neither on the screen nor queued.
    int target() const;
    // Shows target()'s frame: the modeset for the first, else a flip (EBUSY: it waits for the next
    // present). false with *err when the modeset or a flip is refused for another reason.
    bool present(std::string* err);
    // Once a loop turn, outside a pass: sends the frame that waits once kSettleMs went by with no
    // present since it was first seen here. Nothing is asked of the kernel otherwise. false with *err
    // as present()'s.
    bool settle(int64_t nowMs, std::string* err);
    // The CRTC turned off (the frame on it is never shown again).
    void off();
    bool lit() const { return lit_; }
    int shown() const { return shown_; }
    int queued() const { return queued_; }
    int waiting() const { return waiting_; }

 private:
    int fd_;
    thimsy::kms::IoctlFn io_;
    Plan plan_;
    uint32_t fbs_[kSlots];
    bool lit_ = false;
    int shown_ = -1;    // on the screen
    int queued_ = -1;   // flipped, not yet known to be on the screen
    int waiting_ = -1;  // drawn, its flip refused (EBUSY): goes out at the next present or settle
    int64_t waitSeenMs_ = -1;   // when settle() first saw it wait; -1: not yet
};

}  // namespace secondscreen
}  // namespace nanolinux
