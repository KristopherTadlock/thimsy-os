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

// The Linux platform's nanoplat::Display (docs/linux/IMPLEMENTATION.md B.6, G7-display; plan 5.3),
// on NanoMenuDrm.cpp's KMS code with the GBM back end (DrmBuffersGbm.cpp):
//
// - startScanout: Linux has no SurfaceFlinger and no composer that needs master, so the panel is
//   always Nano's: drmEarlySplash takes master, modesets and shows the splash. Then the rotation
//   contract: one rotation for the panel, written to sDrmRotationDeg, so the shared code's GL path
//   (initShaders' matrix, sDrmGlRotation) turns every frame at present time.
// - releaseForChild, before a game's process starts: glFinish (as the parked home does before
//   drmStop, so the GPU is not still drawing into the buffers drmStop frees), waits for the flip in
//   flight, turns Nano's overlay (Cluster) planes off, keeps the install matrix and calls drmStop,
//   which frees the ring, drops master and closes the fd, so the child opens card0 and becomes
//   master itself.
// - reacquire, after the child has exited: drmReacquireForHome reopens card0 and takes master
//   (retrying while the child's file is still being closed), runs drmEarlySplash's full modeset,
//   rebuilds the ring on the same EGL context and puts the matrix back; then the rotation again,
//   since the re-splash re-read it.
// - The output (DISP-OUT, Docked; linux/docs/session.md "Docked output"): thimsy-session's
//   DisplayRoute module names Nano's output in sys.thimsy.display.output, a DRM connector name such
//   as "HDMI-A-1", or "panel" (also when unset) for the built-in panel(s). startScanout reads it
//   once: a named connector is looked up on the card (findConnector) and handed to NanoMenuDrm.cpp
//   (sDrmOutputConnector), whose splash then modesets it alone at its mode (pickOutputMode, the
//   platform's pick) and turns every other CRTC off, the panel's included. A monitor is never turned
//   (rotation 0, no panel flips), and Nano lays its home out at the monitor's size, since readyToRun
//   takes its size from the lit display. When the connector cannot be lit (gone, no mode, refused),
//   the splash lights the panels instead and Nano says so. A change of output while Nano runs is
//   the session's: it starts Nano again (restart-nano), and the new Nano re-splashes on the named
//   connector; the size and layout are fixed at readyToRun, so a live retarget in the same process
//   would draw the home at the old size (DECISIONS.md CU-DISP-OUT-3).
// - What Nano shows, published after each splash: sys.thimsy.display.shown (the connector name, or
//   "panel"; cleared as startScanout begins, so an earlier Nano's value is never read as this one's),
//   which the session compares with what it named, and sys.gammaos.display.arranged, the
//   key Android's LogicalDisplayMapper writes and dockArrangeWaiting reads: "docked" on the monitor,
//   "mirror" on the panel while the session is docked and the panel was asked for a dock notice,
//   else "" (no monitor in Nano's arrangement).
// - panelAskedForNotice, askPanelForNotice (the dock notices, W37-screen, D-10): the ask is kept in
//   the process and in sys.thimsy.display.panel_notice ("1" or ""), so a Nano started again reads
//   an ask an earlier one left. The session's DisplayRoute names the panel while the ask stands and
//   the monitor again once it is given back; Nano follows by a restart, as for any output change.
//
// The rotation contract (plan 5.3). device.json's panel.rotation_source
// (ro.thimsy.device.panel.rotation_source, flattened by thimsy-prop with panel.rotation) says
// which source to trust, and sets the order:
//   "device-json", "device-tree": device.json's panel.rotation (ro.thimsy.device.panel.rotation),
//                                 then the DRM property, then fbcon;
//   "fbcon":                      fbcon's rotation, then device.json, then the DRM property;
//   "drm-panel-orientation", unset or unknown: the primary connector's DRM "panel orientation"
//                                 property, then device.json, then fbcon.
// fbcon comes after device.json there because the kernel derives fbcon's rotation from the same
// panel orientation: with no property it reads 0, which is no answer. Degrees are in device.json's
// convention, the device tree's `rotation`. When the store has
// ro.surface_flinger.primary_display_orientation, drmEarlySplash has applied it and it wins.
//
// The calls into NanoMenuDrm.cpp go through Kms, bound in DisplayKms.cpp, so this header and
// Display.cpp build and are tested without the EGL headers and libdrm (Display.cpp needs only the
// kernel's DRM uapi headers, for findConnector).
#pragma once

#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

#include "NanoPlatform.h"

namespace nanolinux {
namespace display {

// What the Linux display needs of NanoMenuDrm.cpp (NanoMenuDrm.h). Render thread only.
class Kms {
 public:
    virtual ~Kms() = default;
    virtual void earlySplash(int fd) = 0;        // drmEarlySplash(fd): master, modeset, splash
    virtual void finishGpu() = 0;                // glFinish, on Nano's current EGL context
    virtual bool active() const = 0;             // sDrmActive
    virtual void setRotationDeg(int deg) = 0;    // sDrmRotationDeg
    virtual std::string panelOrientation() = 0;  // the primary connector's, readPanelOrientation()
    virtual void waitForFlips() = 0;             // drmDrainPageFlipEvents
    virtual int disableOverlayPlanes() = 0;      // the Cluster planes Nano set up, off; how many
    virtual void rememberInstallMatrix() = 0;    // drmRememberInstallMatrix
    virtual void stop() = 0;                     // drmStop
    virtual bool takeBack(int timeoutMs) = 0;    // drmReacquireForHome(the current EGL display, ...)
    // The output for the next earlySplash and every takeBack after it: a connector name
    // ("HDMI-A-1"), or "" for the panels (sDrmPlatformOutput, sDrmOutputConnector; DISP-OUT).
    virtual void useOutput(const std::string& connector) = 0;
    virtual bool onOutput() const = 0;           // drmOnPlatformOutput(): the named output is lit
};

// NanoMenuDrm.h's KMS code (DisplayKms.cpp).
std::unique_ptr<Kms> createKms();

struct Options {
    std::string fbconRotatePath = "/sys/class/graphics/fbcon/rotate";
    int reacquireTimeoutMs = 8000;  // as the parked home's drmReacquireForHome (NanoMenuDrasticPark.cpp)
};

std::unique_ptr<nanoplat::Display> create(std::unique_ptr<Kms> kms, const Options& options = Options());

// The rotation contract's sources, as degrees (0, 90, 180, 270) in device.json's convention, or -1
// when the text names no rotation. *(guess, checked on the ARC in G10: Nano's sDrmRotationDeg, from
// SurfaceFlinger's ORIENTATION_<n> on Android, turns the same way as the device tree's rotation)*
int rotationFromPanelOrientation(const std::string& enumName);  // the kernel's names, e.g. "Right Side Up"
int rotationFromFbcon(const std::string& text);                  // /sys/class/graphics/fbcon/rotate: 0 to 3
int rotationFromDegrees(const std::string& text);                // "0", "90", "180" or "270"

// PanelOrientation.cpp: the name of the value of DRM connector `connectorId`'s "panel orientation"
// property, read on `drmFd` through `ioctlFn` (::ioctl in production); "" when the connector has
// none or a call fails.
using IoctlFn = int (*)(int fd, unsigned long request, void* arg);
std::string readPanelOrientation(int drmFd, uint32_t connectorId, IoctlFn ioctlFn);

// --- The output (DISP-OUT) ------------------------------------------------------------------------

// The keys (linux/docs/session.md, "Docked output").
constexpr const char kOutputKey[] = "sys.thimsy.display.output";             // the session: what to show on
constexpr const char kDockedKey[] = "sys.thimsy.display.docked";             // the session: "1" while docked
constexpr const char kShownKey[] = "sys.thimsy.display.shown";               // Nano: what it shows on
constexpr const char kPanelNoticeKey[] = "sys.thimsy.display.panel_notice";  // Nano: "1" while it asks
constexpr const char kPanelOutput[] = "panel";                               // the built-in panel(s)

// The kernel's name of a connector type (drm_connector.c's drm_connector_enum_list): "HDMI-A",
// "DSI", "DP" ...; "Unknown" for a type it does not list.
const char* connectorTypeName(uint32_t type);
// A connector's name as sysfs and the session name it: "<type name>-<type id>", e.g. "HDMI-A-1".
std::string connectorName(uint32_t type, uint32_t typeId);
// The id of the connector called `name` on `drmFd`, read through `ioctlFn` without probing it (no
// EDID read); 0 when there is none or a call fails.
uint32_t findConnector(int drmFd, const std::string& name, IoctlFn ioctlFn);

// One mode of a connector's list, as the output's pick needs it.
struct OutputMode {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t refreshHz = 0;   // drm_mode_modeinfo.vrefresh
    bool preferred = false;   // DRM_MODE_TYPE_PREFERRED
    bool interlaced = false;  // DRM_MODE_FLAG_INTERLACE or DBLSCAN
};

// The largest output Nano draws its home at until MONITOR-MODES' Auto rule picks the mode: a 4K TV's
// preferred mode would quadruple the fill of every frame, which neither the H700 nor the RK3566 has
// to spare (owner rule: no performance regressions). DECISIONS.md CU-DISP-OUT-4.
constexpr uint32_t kMaxOutputWidth = 1920;
constexpr uint32_t kMaxOutputHeight = 1080;

// The output's mode from its list (sDrmOutputModePick): the preferred mode when it fits
// kMaxOutputWidth x kMaxOutputHeight; else, of the progressive modes that fit, the one with the most
// pixels, then the highest refresh up to 60 Hz, then the lowest above it. -1 when none fits (the
// splash then takes the preferred mode). MONITOR-MODES replaces this with the held mode and Auto.
int pickOutputMode(const std::vector<OutputMode>& modes);

}  // namespace display
}  // namespace nanolinux
