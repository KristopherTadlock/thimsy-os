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
// - panelAskedForNotice, askPanelForNotice (the dock notices, W37-screen): the ask is kept and
//   read back; nothing else changes. Nano's KMS display drives only the built-in panel today (no
//   monitor output until Linux docking is designed; docs/linux/FEATURE-GAPS.md), so the panel
//   already shows the notice. Once Nano drives a monitor, an ask lights the panel's connector
//   beside it, and giving it back turns that off again.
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
// Display.cpp build and are tested without the EGL and libdrm headers.
#pragma once

#include <stdint.h>

#include <memory>
#include <string>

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

}  // namespace display
}  // namespace nanolinux
