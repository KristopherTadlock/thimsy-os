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
//   (initShaders' matrix, sDrmGlRotation) turns every frame at present time. The overlay process
//   splashes nothing (the game holds the card), so its startScanout reads the panel's flip keys
//   itself (drmReadFlipProps, as the splash does for the home) when the home last showed on the
//   panel: its canvas over the game is then flipped as the home is (nanoSetCanvasTurn). On a
//   monitor the flips stay off, as at the splash.
// - releaseForChild, before a game's process starts: glFinish (as the parked home does before
//   drmStop, so the GPU is not still drawing into the buffers drmStop frees), waits for the flip in
//   flight, keeps the install matrix and calls drmStop, which frees the ring, drops master and
//   closes the fd, so the child opens card0 and becomes master itself.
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
//   the splash lights the panels instead and Nano says so. A change of output while Nano runs at its
//   home is followed in place (followRoute below; W40-D7c, DECISIONS.md CU-W40-D7-3, replacing
//   CU-DISP-OUT-3's restart): the display is given up and taken back as around a game, the take-back
//   lights the connector the session names now, and the shared NanoMenu takes the new size
//   (monitorOutputTick), as Android moves its home to a monitor in the same process.
// - What Nano shows, published after each splash: sys.thimsy.display.shown (the connector name, or
//   "panel"; cleared as startScanout begins, so an earlier Nano's value is never read as this one's),
//   which the session compares with what it named, and sys.gammaos.display.arranged, the
//   key Android's LogicalDisplayMapper writes and dockArrangeWaiting reads: "docked" on the monitor,
//   "mirror" on the panel while the session is docked and the panel was asked for a dock notice,
//   else "" (no monitor in Nano's arrangement).
// - panelAskedForNotice, askPanelForNotice (the dock notices, W37-screen, D-10): the ask is
//   sys.thimsy.display.panel_notice ("1" or ""), read each time as Android's is, so an ask left by
//   the home is seen, and given back, by the overlay's process or a Nano started again. The session's DisplayRoute names the panel while the ask stands and
//   the monitor again once it is given back; Nano follows in place, as for any output change.
// - The colour and the refresh lock (DISPLAY-2): "The colour" and "The refresh lock" below. The
//   lock is read at startScanout and reacquire and handed to Kms before the splash.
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
// The Screen Orientation row (ORIENT W40-D4b, D-6a; DECISIONS.md CU-W40-D4-2): Nano's home on the
// panel is turned by persist.gammaos.nano.orientation on top of the panel's rotation
// (canvasturn::homeTurnFor: Landscape 0, Landscape (reverse) 180, Portrait 270, Portrait (reverse)
// 90), read with the rotation; a monitor is never turned. Auto (IIO-ACCEL, CU-IIO-ACCEL-1) takes
// the session Accel module's turn (kAccelTurnKey, from the IIO accelerometer; Landscape until it
// publishes one), and the module asks for a new Nano when that turn changes under a shown home.
// Nano lays its home out at readyToRun, so a change of the row takes effect when Nano starts again
// (Settings.cpp asks the session for it). The turn applied is published as kHomeTurnKey.
//
// The calls into NanoMenuDrm.cpp go through Kms, bound in DisplayKms.cpp, so this header and
// Display.cpp build and are tested without the EGL headers and libdrm (Display.cpp needs only the
// kernel's DRM uapi headers, for findConnector).
#pragma once

#include <stdint.h>

#include <memory>
#include <functional>
#include <string>
#include <vector>

#include "AccelKey.h"           // kAccelTurnKey
#include "NanoDisplayColour.h"  // DISPLAY-2: the colour's composition
#include "NanoPlatform.h"
#include "thimsy/padd_protocol.h"  // the session's power-state key

namespace nanolinux {
namespace display {

// What the Linux display needs of NanoMenuDrm.cpp (NanoMenuDrm.h). Render thread only.
class Kms {
 public:
    virtual ~Kms() = default;
    // drmEarlySplash(fd): master, modeset, splash. It owns fd from here; -1: it opens the card itself.
    virtual void earlySplash(int fd) = 0;
    virtual void finishGpu() = 0;                // glFinish, on Nano's current EGL context
    virtual bool active() const = 0;             // sDrmActive
    virtual void setRotationDeg(int deg) = 0;    // sDrmRotationDeg
    virtual void setHomeTurnDeg(int deg) = 0;    // sDrmHomeTurnDeg: the Screen Orientation row's (W40-D4b)
    // The panel's flip keys (sDrmFlipH/sDrmFlipV): read them (drmReadFlipProps) when the picture is
    // on the panel, clear them on a monitor; and add the y-flip a panel installed turned by installDeg
    // needs (turnedPanelFlipsV). After each splash and take-back, once the rotation is known, and at the
    // overlay's startScanout, which splashes nothing.
    virtual void readPanelFlips(bool onPanel, int installDeg) = 0;
    virtual std::string panelOrientation() = 0;  // the primary connector's, readPanelOrientation()
    virtual void waitForFlips() = 0;             // drmDrainPageFlipEvents
    virtual void rememberInstallMatrix() = 0;    // drmRememberInstallMatrix
    virtual void stop() = 0;                     // drmStop
    virtual bool takeBack(int timeoutMs) = 0;    // drmReacquireForHome(the current EGL display, ...)
    // The connector the menu is on when two or more panels are lit and no output, else ""
    // (panelMainConnector). LinuxDisplay publishes it for the session after each earlySplash and each
    // takeBack: both light the displays anew, so a dock or an undock during a game changes it. A
    // panel that lights late in the boot window (drmRescanDisplays) republishes through
    // publishPanelMainNow below. A Kms that lights no panels answers "".
    virtual std::string panelMain() const { return std::string(); }
    // The output for the next earlySplash and every takeBack after it: a connector name
    // ("HDMI-A-1"), or "" for the panels (sDrmPlatformOutput, sDrmOutputConnector; DISP-OUT).
    virtual void useOutput(const std::string& connector) = 0;
    virtual bool onOutput() const = 0;           // drmOnPlatformOutput(): the named output is lit
    // The GL matrix again (sDrmRotMat, sDrmGlRotation) for what the last take-back lit, from the
    // rotation and the home turn set since: the take-back puts back the matrix of the screen Nano
    // left, which is wrong when it moved between a turned panel and a monitor (W40-D7c).
    virtual void rebuildMatrix() = 0;

    // DISPLAY-2: the colour ("The colour" below), the refresh lock and the frame hook.
    struct LitCrtc {
        uint32_t crtcId = 0;
        bool panel = true;  // a built-in panel, not the platform's output (a monitor)
    };
    virtual int fd() const = 0;                         // sDrmFd: Nano's master fd, or -1
    virtual std::vector<LitCrtc> litCrtcs() const = 0;  // sDrmDisplays' CRTCs, the primary first
    // S-25b: the refresh the next splash and every take-back lock the panels and the output to, in
    // Hz (sDrmPanelModePick and the output's pick); 0: no lock, the modes as before.
    virtual void lockRefresh(uint32_t hz) = 0;
    virtual void setFrameHook(void (*hook)()) = 0;      // sDrmPlatformFrameHook; nullptr: none
    // The boot screen's picture in the first buffers (BootPicture.h): its status line, and its end.
    virtual void bootStatus(const char*) {}
    virtual void bootPictureOver() {}
    // The picture a launch left (kLeftPictureKey): whether the next splash is to go on from it. Otherwise
    // the splash turns off whatever planes lie over Nano's.
    virtual void expectPicture(bool) {}
    virtual bool pictureOver() const { return false; }   // planes found at the splash still lie over Nano's
    virtual bool pictureOff() { return true; }           // turns them off; false when one was refused
    // Called at drmStop's start with the card still Nano's (sDrmPlatformStopHook, beside the second
    // screen's own); nullptr: none.
    virtual void setStopHook(void (*hook)()) = 0;
};

// NanoMenuDrm.h's KMS code (DisplayKms.cpp).
std::unique_ptr<Kms> createKms();

// Republishes kPanelMainConnectorKey from what the home display has lit now, and gives the colour to
// what it lit: the sDrmDisplaysChangedHook DisplayKms.cpp sets, called when drmRescanDisplays lights a
// late panel.
// Nothing when no home display holds the card (the overlay process, a child in front).
void publishPanelMainNow();

// The ioctl the DRM reads and writes below go through (::ioctl in production; a fake in the tests).
using IoctlFn = int (*)(int fd, unsigned long request, void* arg);

struct Options {
    std::string fbconRotatePath = "/sys/class/graphics/fbcon/rotate";
    int reacquireTimeoutMs = 8000;  // the home's panel reacquire bound
    // A first splash that lights nothing is tried again for about this long, ten times a second (a panel
    // whose driver comes up after Nano on a cold boot), as long as drmRescanDisplays looks for a second one.
    int splashWaitMs = 5000;
    // A named monitor that did not light is tried once more after this (followRoute), by this clock
    // (nullptr: the monotonic one; the tests' own).
    int outputRetryMs = 2000;
    int64_t (*nowMs)() = nullptr;
    // DISPLAY-2 (the colour and DC Dimming Emulation): the CRTC property calls (nullptr: ::ioctl),
    // the backlight nodes as NanoBacklight.h finds them, the file the plane hook reads, and
    // device.json ("": THIMSY_DEVICE_JSON, else /usr/share/thimsy/device.json).
    IoctlFn ioctl = nullptr;
    std::string backlightDir = "/sys/class/backlight";
    std::string ledBacklightDir = "/sys/class/leds/lcd-backlight";
    std::string colourFile = "/run/thimsy/colour";
    std::string deviceJson;
    bool overlayThread = true;  // the overlay's colour thread; false: the tests call overlayColourTick()
};

std::unique_ptr<nanoplat::Display> create(std::unique_ptr<Kms> kms, const Options& options = Options());

// The live retarget (W40-D7c, MONITOR-MODES; DECISIONS.md CU-W40-D7-3). Render thread, each frame
// the home draws (the MonitorModes seam's renderTick). When the session has named another output
// (sys.thimsy.display.output) since this display last lit one, or the one it names came or went
// (sys.thimsy.display.connected; a named monitor that is not connected is a ghost: the panel), or a
// named monitor that did not light is due its second try (Options::outputRetryMs), and the home's
// display is up (or the same output went and came back while the device slept: perhaps another
// monitor): gives the display up and takes it back on the output named now, then true, for the
// caller to take the new size. Nothing while the device sleeps (sys.thimsy.power.state "sleeping": the move waits for
// the wake), in the overlay process, while a child holds the card (the take-back reads the output
// itself) or when the display is not up. A key's change only raises a flag and wakes the render loop;
// with none, this costs one atomic load and a comparison. Also true when the display was given up and
// three tries did not take it back: homeScreen().shown is false then, and nothing here tries again.
bool followRoute();
// Whether followRoute has a move waiting, or a try that is due (the render loop keeps a frame coming for it).
bool routePending();
// Whether a colour change waits for its rest at the home (kTableRestMs): the render loop keeps a frame
// coming for it too, since a present is what sets it.
bool colourSettling();
// The overlay process: whether a game's plane hook is linked now (main_linux.cpp sets the question).
// Without one nothing would dim the picture, so the backlight is not raised to the floor. None: yes.
void setHookLinked(bool (*linked)());
// One look of the overlay's colour thread, for the tests (Options::overlayThread false): the
// milliseconds until the next one, or -1 until something changes.
int overlayColourTick();
// The home's screen, for Dual Screen's second screen (DUAL-1b2; platform/linux/SecondScreenSeam.cpp),
// on the render thread: whether the home shows (it splashed and holds the card: not the overlay
// process, not released for a child), whether on the named output (a monitor) rather than the panel,
// and how many times it was lit, which changes with every splash and take-back (each turns the other
// CRTCs off, so the second screen is lit again after it).
struct HomeScreen {
    bool shown = false;
    bool onOutput = false;
    uint64_t splashes = 0;
    bool overlay = false;   // this is the overlay process (`nano --overlay`): the game holds the card,
                            // and the second screen is drawn on the overlay's lease (true from its
                            // startScanout on)
};
HomeScreen homeScreen();
using thimsy::padd::kPowerStateKey;  // the session's: "sleeping", "awake"

// The rotation contract's sources, as degrees (0, 90, 180, 270) in device.json's convention, or -1
// when the text names no rotation. *(guess, checked on the ARC in G10: Nano's sDrmRotationDeg, from
// SurfaceFlinger's ORIENTATION_<n> on Android, turns the same way as the device tree's rotation)*
constexpr const char kSfOrientationKey[] = "ro.surface_flinger.primary_display_orientation";
constexpr const char kDeviceRotationKey[] = "ro.thimsy.device.panel.rotation";
constexpr const char kRotationSourceKey[] = "ro.thimsy.device.panel.rotation_source";
int rotationFromPanelOrientation(const std::string& enumName);  // the kernel's names, e.g. "Right Side Up"
int rotationFromFbcon(const std::string& text);                  // /sys/class/graphics/fbcon/rotate: 0 to 3
int rotationFromDegrees(const std::string& text);                // "0", "90", "180" or "270"
// "ORIENTATION_90" ..., as drmEarlySplash reads it: 0, never -1, for any other text.
int rotationFromSfOrientation(const std::string& text);
// The contract's pick: the first source, in the order device.json's rotation_source names (`wanted`,
// that key's text), that names a rotation, each source's text read only when its turn comes ("" for
// none). *source names the one used ("no source", and 0, when none does). Display's own panel
// (chooseRotation) and Dual Screen's second panel (SecondScreen.h's panelTurn).
int pickRotation(const std::string& wanted, const std::function<std::string()>& panelOrientation,
                 const std::function<std::string()>& fbcon, const std::function<std::string()>& deviceRotation,
                 const char** source);

// PanelOrientation.cpp: the name of the value of DRM connector `connectorId`'s "panel orientation"
// property, read on `drmFd` through `ioctlFn` (::ioctl in production); "" when the connector has
// none or a call fails.
std::string readPanelOrientation(int drmFd, uint32_t connectorId, IoctlFn ioctlFn);

// --- The output (DISP-OUT) ------------------------------------------------------------------------

// The keys (linux/docs/session.md, "Docked output").
constexpr const char kOutputKey[] = "sys.thimsy.display.output";             // the session: what to show on
constexpr const char kDockedKey[] = "sys.thimsy.display.docked";             // the session: "1" while docked
// The session: the listed outputs whose connector reads connected, "-" for none (platform/seams/Dock.h).
constexpr const char kConnectedKey[] = "sys.thimsy.display.connected";
// The session's DualScreen module (nano-144's key): the main screen while the screens are arranged as
// Dual Screen, kMainMonitor or kMainPanel; "" otherwise. Never docked then: with the monitor as the
// main screen kOutputKey names its connector while kDockedKey stays "0" (session core/display_route.rs).
constexpr const char kMainNowKey[] = "sys.gammaos.display.main_now";
constexpr const char kMainMonitor[] = "monitor";
constexpr const char kMainPanel[] = "panel";
// The kept Main Screen choice (the session's DualScreen module): kMainPanel only once a trial was
// kept, so kMainNowKey reading kMainPanel while this does not is a trial still open -- and a
// launch then is not kept, so the session leases the game the monitor (modules/dual_screen.rs).
constexpr const char kMainKeptKey[] = "persist.gammaos.display.main";
// Dual Screen's second screen's connector while the screens are arranged, "" otherwise: during a
// trial it names the monitor the game will be leased.
constexpr const char kSecondKey[] = "sys.thimsy.display.second";
constexpr const char kShownKey[] = "sys.thimsy.display.shown";               // Nano: what it shows on
// Whether the panel's frame needs a y-flip on top of its install turn: at 90, 180 and 270. At 0 the
// shared matrix has it (canvasturn::installMatrix), elsewhere it has the turn alone (CU-ARCD-1).
inline bool turnedPanelFlipsV(int installDeg) {
    const int d = ((installDeg % 360) + 360) % 360;
    return d == 90 || d == 180 || d == 270;
}

// Nano: the turn in degrees its picture takes on what it shows on, the panel's rotation (0 on an
// output). The overlay process draws the Quick Menu turned by it into the hook's buffers, which are
// at the game's mode, the panel's own (OverlayLayer.cpp, ORIENT, W40-D4a).
constexpr const char kRotationKey[] = "sys.thimsy.display.rotation";
// The home's Screen Orientation row, Nano's own preference (Settings.cpp; W40-D4b).
constexpr const char kHomeOrientationKey[] = "persist.gammaos.nano.orientation";
// The session's Accel module's Auto turn is AccelKey.h's kAccelTurnKey. (Its sys.thimsy.accel.present,
// with the device flag, is Cap::Accelerometer's runtime key in Capabilities.cpp.)
// Nano: the Screen Orientation turn its home shows with, in degrees (0 on an output), written
// after each splash and cleared as its scanout begins, as kShownKey is. The Accel module
// compares Auto's turn with it.
constexpr const char kHomeTurnKey[] = "sys.thimsy.display.home_turn";
constexpr const char kPanelNoticeKey[] = "sys.thimsy.display.panel_notice";  // Nano: "1" while it asks
constexpr const char kPanelOutput[] = "panel";                               // the built-in panel(s)

// Nano: "1" from the moment the first frame of its menu (or of whatever it shows first, such as the
// board message or the setup) has reached the screen, for the rest of the boot. Raised once, at the
// second present: a present waits for the flip before it, so the first one has landed by then
// (NanoMenuDrm.cpp drmFlipRingSlot); or as Nano stops its display after one present (kDrmActiveKey "0":
// a Quick Resume may draw a single frame before its game). thimsy-splash ends at it (linux/docs/init.md,
// "The boot screen"), and the session's Update keeps a trial system and its Perf ends the start's full
// CPU clock at it. Not
// sys.thimsy.nano.first_frame, which is the splash's modeset and starts the deferred services.
constexpr const char kMenuShownKey[] = "sys.thimsy.nano.menu_shown";
constexpr const char kDrmActiveKey[] = "sys.gammaos.nano.drm_active";  // NanoMenuDrm.cpp: "0" as it stops

// The kernel's name of a connector type (drm_connector.c's drm_connector_enum_list): "HDMI-A",
// "DSI", "DP" ...; "Unknown" for a type it does not list.
const char* connectorTypeName(uint32_t type);
// A connector's name as sysfs and the session name it: "<type name>-<type id>", e.g. "HDMI-A-1".
std::string connectorName(uint32_t type, uint32_t typeId);
// The id of the connector called `name` on `drmFd`, read through `ioctlFn` without probing it (no
// EDID read); 0 when there is none or a call fails.
uint32_t findConnector(int drmFd, const std::string& name, IoctlFn ioctlFn);
// The name of connector `id` on `drmFd`, read the same way; "" when there is none or the call fails.
std::string connectorNameById(int drmFd, uint32_t id, IoctlFn ioctlFn);
// Leaves what crtcId shows on the screen for when `drmFd` closes: the framebuffer is no longer the
// file's (DRM_IOCTL_MODE_CLOSEFB, Linux 6.8), so the close does not take it off, and the next program's
// first mode set or flip replaces it. False when the CRTC shows nothing or the kernel has no CLOSEFB; the
// screen then goes dark at the close, as before. The kernel also puts its console there once no file of the card is
// open, so the session holds one through a launch (thimsy-session's Launch module).
bool leavePicture(int drmFd, uint32_t crtcId, IoctlFn ioctlFn);

// Home from a game (CU-ARCD-19). The game's plane hook gave the launcher's last picture up (`keep on`), so
// it is still on the screen when Nano comes: on a plane over Nano's own, or, where a plane turned the game,
// on the CRTC's primary plane, which Nano's first mode set replaces. The session writes the key as a launch
// ends; Nano takes it back as its scanout begins, so one that comes after a crash clears the screen instead.
constexpr const char kLeftPictureKey[] = "sys.thimsy.launch.picture";
struct LeftPlane {
    uint32_t planeId = 0;
    uint32_t fbId = 0;
};
// The planes that show something on crtcId besides its own framebuffer.
std::vector<LeftPlane> planesOver(int drmFd, uint32_t crtcId, IoctlFn ioctlFn);
// Turns off those that still show what they did; the ones done leave the list. False when one was refused.
bool planesOff(int drmFd, std::vector<LeftPlane>* planes, IoctlFn ioctlFn);
// Copies what crtcId shows into a w x h XRGB8888 buffer, before the mode set that puts the buffer there. Only
// a linear 32-bit picture of that size; false for any other, with the buffer as it was. The caller is the
// card's master.
bool copyPicture(int drmFd, uint32_t crtcId, void* to, uint32_t w, uint32_t h, uint32_t pitch, IoctlFn ioctlFn);

// The main panel of a two-panel device, for the session (DUAL-PANEL-b, CU-DUAL-PANEL-5): the
// connector Nano lit its menu on when it lit two or more panels and not the output, else "". The
// session's DualScreen module leases that panel to a game and the other to the overlay. outputConnectorId:
// the output named for the splash (0: none); one that could not be lit left the panels lit in its place.
constexpr const char kPanelMainConnectorKey[] = "sys.thimsy.display.panel_main";
std::string panelMainConnector(int drmFd, uint32_t menuConnectorId, size_t panelsLit, uint32_t outputConnectorId,
                               IoctlFn ioctlFn);

// One mode of a connector's list, as the output's pick needs it.
struct OutputMode {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t refreshHz = 0;   // drm_mode_modeinfo.vrefresh
    bool preferred = false;   // DRM_MODE_TYPE_PREFERRED
    bool interlaced = false;  // DRM_MODE_FLAG_INTERLACE or DBLSCAN
};

// The largest mode pickOutputMode takes: a 4K TV's preferred mode would quadruple the fill of every
// frame, which neither the H700 nor the RK3566 has to spare (owner rule: no performance regressions).
// DECISIONS.md CU-DISP-OUT-4.
constexpr uint32_t kMaxOutputWidth = 1920;
constexpr uint32_t kMaxOutputHeight = 1080;

// A monitor's mode from its list, where no held mode decides (MonitorModes.h, CU-W40-D7-2): the main
// output's when none was held, and Dual Screen's second screen's. The preferred mode when it fits
// kMaxOutputWidth x kMaxOutputHeight; else, of the progressive modes that fit, the one with the most
// pixels, then the highest refresh up to 60 Hz, then the lowest above it. -1 when none fits: every
// caller then takes the monitor's preferred mode, so that it still shows a picture.
int pickOutputMode(const std::vector<OutputMode>& modes);

// --- The refresh lock (DISPLAY-2, S-25b) ----------------------------------------------------------

// Thimsy Toolbox > Refresh Rate Lock and Refresh Rate, as Android's SurfaceFlinger reads them:
// persist.gammaos.refresh.lock 1 (or true) locks, persist.gammaos.refresh.rate the rate (0 is
// Automatic: the panel's own mode, pickPanelMode).
constexpr const char kRefreshLockKey[] = "persist.gammaos.refresh.lock";
constexpr const char kRefreshRateKey[] = "persist.gammaos.refresh.rate";

// The locked rate in Hz from the two keys' text, or 0 for none.
uint32_t lockedRefreshHz(const std::string& lock, const std::string& rate);

// Of `modes`, the progressive one of `width` x `height` at `hz` (its vrefresh): the preferred one if
// it is one of them, else the first listed. -1 when there is none (the mode stays as it was).
int pickLockedMode(const std::vector<OutputMode>& modes, uint32_t width, uint32_t height, uint32_t hz);

// A built-in panel's mode: the locked one, else the panel's own of that size (the preferred one, else the
// first listed, as the kernel's console picks). Never what the CRTC was left at: a game's rate, or an
// earlier lock's, would stay. -1 when the panel lists none of that size.
int pickPanelMode(const std::vector<OutputMode>& modes, uint32_t width, uint32_t height, uint32_t hz);

// --- The colour (DISPLAY-2: D-3, S-2/nightlight, S-1/kms-colour, S-25h) ---------------------------
//
// Night Light, LiveDisplay's Colour Calibration, Saturation and Reading Mode and DC Dimming
// Emulation, composed by NanoDisplayColour.h as Android composes them, set on the CRTCs Nano lights
// as their CTM and GAMMA_LUT properties (linux/docs/display-colour.md). Applied at the first present
// after each splash and take-back, and at the first present after a change: the keys' observers only
// raise a flag, and the frame hook (sDrmPlatformFrameHook) checks it, so nothing is read per frame.
// Docked on a monitor the colour applies there too, without the DC dim (the panel is dark). After
// each apply the parts are written to /run/thimsy/colour (Options::colourFile) for the plane hook
// (PLANE-DISPLAY), which sets them on a game's CRTC at its first modeset: data, so the MIT hook takes
// nothing of Nano's (I5).
//
// Saturation and Reading Mode mix the channels, so their rows show only where the CRTC Nano shows on
// has a CTM (Cap::DisplayColour, kColourCapKey; DECISIONS.md CU-DISPLAY-2-2). Night Light, the
// calibration and DC Dimming Emulation are a gain per channel, which a gamma table can hold too: their
// rows also show where the CRTC has a gamma table alone and device.json's panels.gamma_table says it
// may be used (Cap::DisplayGains, kGainsCapKey; the RG ARCs), DC Dimming Emulation's only on the built-in
// panel (Cap::DcDimming, kDimmingCapKey). Elsewhere Nano still clears what an
// earlier client left in the CRTC's CTM and GAMMA_LUT, and applies nothing.
//
// A gamma table alone (the RK3566) cannot be rewritten while it is on without the picture showing it, and
// one table serves all the CRTCs. So there a change waits until the rows have rested for kTableRestMs, a
// new table replaces an old one in two steps (off, then the new one: one frame without it), a table that
// is already right is left alone, and the other CRTCs' tables are cleared first. With DC Dimming
// Emulation the backlight only goes up to the floor once the table that dims the picture is on the
// screen, and down to the level before that table goes: a change can show a darker frame, never a brighter
// one. Before Nano gives the card away the DC dim goes (the backlight to the level, then the picture
// undimmed), as the next program may have no hook to follow a brightness change with; Night Light and the
// rest stay on the CRTC. Linux 7.3.5's rockchip_drm_vop2.c is read frame by frame in linux/docs/display-colour.md.
//
// Over a game the overlay process keeps the file (and the DC dim's backlight) up to date from a thread
// of its own that sleeps until a row or the brightness changes; the plane hook puts it on the screen. While
// the device sleeps that thread touches nothing: the session has turned the backlight off.

// The rows' keys. Night Light is Android's secure night_display_*; Linux keeps it in these two
// properties (settings.d/colour.inc). The others are kept under their own names.
constexpr const char kNightKey[] = "persist.thimsy.night_display.activated";
constexpr const char kNightTemperatureKey[] = "persist.thimsy.night_display.temperature";
constexpr const char kCalRKey[] = "persist.gammaos.nano.display.cal_r";
constexpr const char kCalGKey[] = "persist.gammaos.nano.display.cal_g";
constexpr const char kCalBKey[] = "persist.gammaos.nano.display.cal_b";
constexpr const char kSaturationKey[] = "persist.gammaos.nano.display.saturation";
constexpr const char kReadingKey[] = "persist.gammaos.nano.display.reading";
constexpr const char kDcDimmingKey[] = "persist.gammaos.dcdimmingemulation";
// Nano's Power (Power.cpp) writes the backlight level it was asked for, "<level>/<max>" in the
// range NanoMenu passes setBrightnessViaHal, each time it changes; "0/<max>" is off.
constexpr const char kBacklightKey[] = "sys.thimsy.display.backlight";
// Cap::DisplayColour's runtime key: "1" while the CRTC Nano shows on has a CTM, else "0".
constexpr const char kColourCapKey[] = "sys.thimsy.display.colour";
// Cap::DisplayGains' runtime key: "1" while that CRTC has a CTM or a gamma table that may be used, else
// "0"; also "0" from the moment the kernel refuses the table (another CRTC holds it) to the next splash.
constexpr const char kGainsCapKey[] = "sys.thimsy.display.gains";
// Cap::DcDimming's runtime key: "1" while kGainsCapKey is and Nano shows on the built-in panel, else "0": a
// monitor has no backlight of ours to hold at the floor.
constexpr const char kDimmingCapKey[] = "sys.thimsy.display.dcdimming";

// A gamma table alone: how long the rows and the brightness rest before a change is set.
constexpr int kTableRestMs = 300;
// Over a game: from the file's write to the backlight's rise to the floor, for the hook to have set the
// table. *(guess: a file event, two commits of a frame each and some room; an RG ARC tells)*
constexpr int kHookTableMs = 100;
// Over a game: how long a change that needs the hook waits for it to be linked, and how long after the
// overlay's start the backlight is looked at (NanoMenu's own start sets the level, below the floor).
constexpr int kOverlayWaitMs = 15000;
constexpr int kOverlayLookMs = 500;

// The PWM floor used when device.json's panels block gives none, as a fraction of the backlight's
// maximum. *(guess: a level under about a fifth is where PWM backlights of this class flicker at
// their lowest duty; Phase 0 measures each panel, TODO.md DISPLAY-2)*
constexpr double kPwmFloorGuess = 0.20;

// device.json's panels.pwm_floor (a fraction, above 0 and at most 1) at `path`; -1 when the file,
// the block or the field is missing or out of range.
double readPwmFloor(const std::string& path);

// device.json's panels.gamma_table at `path`: whether a gamma table without a CTM may carry the gains.
// False when the file, the block or the field is missing: a device says so once it is known.
bool readGammaTable(const std::string& path);

// --- Two built-in panels (DUAL-PANEL, CU-DUAL-PANEL-1) -----------------------------------------------
// device.json's panels.main and panels.mount_rotation, flattened by thimsy-prop: which panel takes
// the menus and which one is mounted turned, by the display controller's video port (the CRTC's
// index), as nano-144's persist.gammaos.nano.primary_display and persist.gsf.rot.<port> name them on
// Android. drmEarlySplash and drmSetupZeroCopy ask them through NanoMenuDrm's panel hooks, which
// DisplayKms.cpp sets.
constexpr const char kPanelMainKey[] = "ro.thimsy.device.panels.main";
constexpr const char kPanelMountRotationPrefix[] = "ro.thimsy.device.panels.mount_rotation.";
// The main panel's video port from kPanelMainKey's text: 0 to 3; -1 when unset or not a port.
int panelMainPort(const std::string& text);
// The mount turn from a kPanelMountRotationPrefix key's text: 180, else 0 (nano-144's DRM path draws
// a half turn only).
int panelMountTurn(const std::string& text);
// The hooks, reading the keys from the store.
int panelMainPortHook();
int panelMountTurnHook(int port);

// A CRTC's colour properties (their ids; 0 when it has none) and its gamma LUT's size.
struct CrtcProps {
    uint32_t ctmProp = 0;
    uint32_t gammaProp = 0;
    uint32_t lutSize = 0;  // GAMMA_LUT_SIZE's value
    uint32_t gammaBlob = 0;  // GAMMA_LUT's value when it was read: the table on the CRTC, 0 for none
    android::nanocolour::CrtcColour colour() const {
        android::nanocolour::CrtcColour c;
        c.hasCtm = ctmProp != 0;
        c.lutSize = gammaProp != 0 ? lutSize : 0;
        return c;
    }
};

// CRTC `crtcId`'s CTM, GAMMA_LUT and GAMMA_LUT_SIZE on `drmFd`, read through `ioctlFn`.
CrtcProps readCrtcProps(int drmFd, uint32_t crtcId, IoctlFn ioctlFn);

// The CRTCs of the card, lit or not; empty when they cannot be read.
std::vector<uint32_t> cardCrtcs(int drmFd, IoctlFn ioctlFn);

// Whether the table `props` found on the CRTC is already `plan`'s, entry by entry (one step of 65535
// apart counts as the same: the hook works from the file's rounded numbers).
bool tableHolds(int drmFd, const CrtcProps& props, const android::nanocolour::Plan& plan, IoctlFn ioctlFn);

// Sets `plan` on CRTC `crtcId`: each part it touches as a new property blob (CTM, GAMMA_LUT) or
// blob 0 for the identity; the blob is destroyed once set (the CRTC's state keeps it). False when
// a call fails (what was set before it stays).
bool writeCrtcColour(int drmFd, uint32_t crtcId, const CrtcProps& props, const android::nanocolour::Plan& plan,
                     IoctlFn ioctlFn);

// /run/thimsy/colour's text for the plane hook (linux/docs/display-colour.md): the format line, then the
// cross-channel matrix, the per-channel gains and the DC dim, apart, so the hook splits them over its
// CRTC's CTM and LUT as Nano does.
std::string colourFileText(const android::nanocolour::Settings& s);

}  // namespace display
}  // namespace nanolinux
