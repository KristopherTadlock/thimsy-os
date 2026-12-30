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

// thimsy-rescue's Linux side of nano-rescue (RESCUE, W40-D13; docs/linux/overlay.md 8.1): the
// Env, Actions and Clock that nano/NanoRescueCore.h declares, so the shared core, menu, raster and
// heartbeat reader run unchanged (OA-73). The Surface is RescueSocket.h's, over the plane hook.
//
//   Env      the summon keys padd mirrors (show_overlay, qs_summon); the game the stage runs as a
//            native game (sys.thimsy.game.pid alive: nanofocus's NativeGame, closed and paused by
//            pid through the stage); /run/thimsy/launch.json's ROM and definition for the Close
//            dialog's name; the screen from sys.thimsy.power.state; the CPU Quick Menu setting
//            (persist.gammaos.nano.rescue.always); the overlay alive from the heartbeat's pid; and
//            the function button's clean hold padd publishes (sys.thimsy.padd.fn_hold, PLAN D5's
//            take-over, CU-W40-D13-4), with the heartbeat's say on whether the overlay could
//            answer a summon at all (Linux's stand-in for Android's system_server ping: a dead
//            overlay, GpuUnavailable, or a GPU section past NanoGpuStall's cap).
//   Actions  suspend and resume: the stage's `pause rescue` and `resume rescue` (a reason of its
//            own: the overlay's exit drops only the overlay's, and the stage drops this one when
//            thimsy-rescue exits); terminate: `close now` (OA-80);
//            killDirect: the session's `quit-game` request; thawDirect: `resume rescue` again; power: the
//            session's `poweroff` and `reboot`; restartOverlay: `overlay-reset`; setDropInput: the
//            intercept lease on thimsy-rescue's own tap connection (a callback, the main's input);
//            setRescueActive: sys.gammaos.nano.rescue_active (the overlay leaves the raise to the
//            CPU menu) and the stage's `rescue-active` (it holds the overlay's respawn); clearSummon:
//            qs_summon=0 and show_overlay=0 (padd writes both as keys that stay set, Router.cpp's
//            Summon, and only the overlay's own hide cleared show_overlay: left at 1 after a menu
//            the overlay never showed, the core read the next tick as a new summon and Resume
//            reopened the menu). Both whatever overlayToo says: Android leaves show_overlay up
//            after a Close for the overlay that rises as Nano's home, and Linux's home is a program
//            of its own, which takes a show_overlay left at 1 for a menu in front of it and draws
//            nothing until its stale-raise rule clears it (NanoMenu.cpp, about 1.5 s); raiseHome:
//            nothing (no overlay home on Linux).
//
// Everything outside the process is behind Options' functions, so the host tests run the whole
// core through these classes with a fake stage, session and property store.
#pragma once

#include <linux/input.h>
#include <stdint.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "NanoGpuStall.h"
#include "NanoRescueCore.h"
#include "NanoRescueInput.h"
#include "NanoRescueShm.h"
#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace rescue {

namespace nrc = android::nanorescuecore;

constexpr const char* kLaunchJson = "/run/thimsy/launch.json";
// The session's and padd's keys, named once in libthimsy's thimsy/padd_protocol.h.
using thimsy::padd::kFnHoldKey;
using thimsy::padd::kGamePidKey;
using thimsy::padd::kPowerStateKey;
using thimsy::padd::kShowOverlayKey;
constexpr const char* kQsSummonKey = thimsy::padd::kSummonKey;
// nano-144's own keys (nano/rescue/nano_rescue.cpp reads the same).
constexpr const char* kForcedKey = "persist.gammaos.nano.rescue.always";
constexpr const char* kRescueActiveKey = "sys.gammaos.nano.rescue_active";

// What thimsy-rescue reads of launch.json for the Close dialog: the ROM and the definition.
struct LaunchFacts {
    std::string rom;
    std::string definition;
};
// launch.json's text to its facts ("" fields when absent or not JSON).
LaunchFacts parseLaunch(const std::string& json);

// The screen is on unless sys.thimsy.power.state is "sleeping" (the session's sleep or doze,
// sleep_plan.rs); an empty or other value ("awake") reads as on.
bool screenOnFrom(const std::string& powerState);

// A pid property's value to a pid: a positive decimal number, else 0.
int pidFrom(const std::string& value);

// How long the function button's clean hold (kFnHoldKey's value, the CLOCK_MONOTONIC ms it began)
// has run at nowMs; -1 when no hold is published, its start is in the future (a value an earlier
// boot left), or it is older than thimsy::padd::kFnHoldFreshMs (a dead padd's: the recovery hold
// ends every clean hold at 10 s).
int64_t functionHeldMsFrom(const std::string& value, int64_t nowMs);

// Whether the overlay could not answer a summon now, NanoGpuStall's systemStuck on Linux (PLAN
// D5: Android pings system_server; here the heartbeat says it): a heartbeat whose writer died,
// GpuUnavailable, or one GPU section older than NanoGpuStall's cap (the display-change cap while
// a display change overlaps it, as the detector's stall verdict allows). No heartbeat yet is not
// stuck here: LinuxEnv gives the first one kFirstHeartbeatMs. A healthy overlay answers the hold
// itself (the Quick Menu on release, the hold to quit at 3 s), so the hold alone never opens the
// CPU menu.
bool systemStuckFrom(const android::nanorescue::Snapshot& hb, bool hbOk, bool overlayAlive, int64_t nowMs);

// How long a launch's overlay may take to its first heartbeat, counted from this program's start (the
// stage starts the two together, with no heartbeat left from an earlier game). Until then a summon is the
// overlay's to answer once it is up. After it, an overlay that ended before its heartbeat or hangs in its
// EGL start is a dead one: nobody else would answer the summon. As long as a first menu build may take.
constexpr int64_t kFirstHeartbeatMs = android::nanostall::kBuildCapMs;

struct Options {
    // A property's value ("" when unset): default property_get.
    std::function<std::string(const std::string&)> prop;
    // Sets a property: default property_set.
    std::function<void(const std::string&, const std::string&)> setProp;
    // A file's text, false when it cannot be read: default a whole read.
    std::function<bool(const std::string&, std::string*)> readFile;
    // Whether a process runs: default kill(pid, 0) == 0 (EPERM counts as running).
    std::function<bool(int)> alive;
    // One stage verb (stage.sock): default gamepause::sendStageVerb on the stage's socket.
    std::function<bool(const std::string&)> stageVerb;
    // One session request: default controlkeys::sessionRequest. true when written.
    std::function<bool(const std::string&)> sessionRequest;
    // padd's intercept lease on thimsy-rescue's tap connection (the main's input): on, off.
    std::function<void(bool)> dropInput;
    // CLOCK_MONOTONIC ms (the hold key's clock): default MonoClock's.
    std::function<int64_t()> nowMs;
    // The heartbeat's file: default nanorescue::kHeartbeatPath (/dev/nano, a link to /run/thimsy/nano).
    std::string heartbeatPath;
    std::string launchJson = kLaunchJson;
    // Log lines: default ALOGI.
    std::function<void(const std::string&)> log;
};

// Fills every Options function left empty with its default.
Options withDefaults(Options o);

class LinuxEnv : public nrc::Env {
public:
    explicit LinuxEnv(const Options& options) : mOpt(options) {}
    nrc::Inputs read() override;
    android::nanorescue::Snapshot heartbeat() override;
    bool targetAlive(const android::nanofocus::Focus& f, int nativePid) override;
    bool overlayRunning(const android::nanorescue::Snapshot& hb) override;

private:
    const Options& mOpt;
    android::nanorescue::OverlayHeartbeat* mHb = nullptr;
    int64_t mFirstReadMs = -1;   // the first read(), for kFirstHeartbeatMs
    // Whether a summon came while the published hold ran (NanoRescueInput.h's HoldWatch, as
    // Android's main feeds it from evdev).
    android::nanorescueinput::HoldWatch mHoldWatch;
};

class LinuxActions : public nrc::Actions {
public:
    explicit LinuxActions(const Options& options) : mOpt(options) {}
    nrc::CallResult suspend(const android::nanofocus::Focus& f, int nativePid) override;
    nrc::CallResult resume(const android::nanofocus::Focus& f, int nativePid) override;
    nrc::CallResult terminate(const android::nanofocus::Focus& f, int nativePid) override;
    bool killDirect(const android::nanofocus::Focus& f, int nativePid) override;
    void thawDirect(const android::nanofocus::Focus& f, int nativePid) override;
    void power(bool reboot) override;
    void restartOverlay() override;
    void setDropInput(bool on) override;
    void setRescueActive(bool on) override;
    void clearSummon(bool overlayToo) override;
    void raiseHome() override {}
    void log(const std::string& line) override;

private:
    nrc::CallResult verb(const char* v);
    const Options& mOpt;
};

class MonoClock : public nrc::Clock {
public:
    int64_t nowMs() override;
};

// padd's tap to the menu's keys, as the main loop reads it: one device (fd 0) through the shared
// decoder and menuKey (NanoRescueInput.h), read only while the intercept lease is held. Android's
// nano_rescue reads evdev all the time, so its decoder follows every press and release; this one
// sees nothing between leases, and a button or stick direction held when a lease ended (Function
// held while A or B closed the menu) would stay down in it: the next menu's fresh Function press
// would keep that old start, and its release, dated before the open, would be refused as the
// opening hold's. So each lease starts from a forgotten device, as Android's decoder would be after
// the release it saw.
//
// The function button's own key never comes: padd keeps it from every menu and sends a tap of it as a
// Quick Menu summon record (padd's core/Chords.h, "Menu shown"). That record is Key::Function here, so
// the button that opens the menu closes it, as on Android. The release of the press that opened the
// menu sends none (padd counts a button held while the menu opens as used), nor does that of a second
// press this menu opened under, with the pad already a stuck overlay's (Chords::anotherMenuShown).
class TapKeys {
public:
    TapKeys(std::function<bool(int)> isFunction, std::function<bool(int)> isBack)
        : mDecoder(std::move(isFunction), std::move(isBack)) {}

    // Whether the lease is held now (LinuxInputPolicy::silenced()), before the tap is read.
    void leased(bool on) {
        if (on && !mLeased) mDecoder.forget(0);
        mLeased = on;
    }
    // One tap event read at nowMs, stamped evMs: the key for the menu, if any.
    std::optional<android::nanoconfirm::Key> key(int type, int code, int value, int64_t nowMs, int64_t evMs,
                                                 bool shown, int64_t openedMs) {
        if (type == thimsy::padd::kTapSummonRecord) {
            if (code != android::nanostall::kSummonQuickMenu || !shown || evMs < openedMs) return std::nullopt;
            return android::nanoconfirm::Key::Function;
        }
        return android::nanorescueinput::menuKey(mDecoder, 0, type, code, value, nowMs, evMs, shown, openedMs);
    }

private:
    android::nanorescueinput::Decoder mDecoder;
    bool mLeased = false;
};

// One pass of the loop over padd's tap, read at nowMs: the waiting events to the menu. Tap is
// LinuxInputPolicy (InputPolicy.h), a template so that this header needs none of it; events is the
// loop's own buffer. The menu asks for the pad once, as it opens. When padd was away at that moment
// (the session restarts one that died) the lease was not taken, and readStandby asks again while the
// menu wants it: without that the menu stayed up with no controls while the game kept the pad. With
// no menu up readStandby does nothing here, since this program keeps no standby connection.
template <class Tap>
void readMenuKeys(Tap& input, TapKeys& keys, nrc::Core& core, int64_t nowMs, std::vector<struct input_event>* events) {
    events->clear();
    const bool leased = input.silenced();
    keys.leased(leased);   // a new lease starts from a forgotten tap (TapKeys)
    if (leased) input.readTap(events);
    else input.readStandby();
    for (const struct input_event& e : *events) {
        // Not an event from before the menu opened, nor the release of the press that opened it.
        const int64_t evMs = (int64_t)e.input_event_sec * 1000 + e.input_event_usec / 1000;
        const auto key = keys.key(e.type, e.code, e.value, nowMs, evMs, core.shown(), core.openedAtMs());
        if (key) core.key(*key);
    }
}

}  // namespace rescue
}  // namespace nanolinux
