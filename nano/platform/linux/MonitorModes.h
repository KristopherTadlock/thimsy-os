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

// Linux's monitor modes (MONITOR-MODES; docs/linux/DECISIONS.md CU-W40-D7-2): on nano-144,
// system_server holds a monitor's output mode; Linux has none, so the home Nano holds it, with the
// shared NanoMonitorHolder (nano-144's verbs and markers) on the shared NanoMonitorPolicy (its rules).
// This file is what is Linux's own:
// - the monitor: the output connector's modes as KMS lists them (the exact rate from the pixel
//   clock), its EDID from sysfs (the key a model's mode is kept under, its native size);
// - the pick: Nano's splash and every re-splash on the output ask pick(), which answers the mode the
//   Holder holds (DisplayKms.cpp's sDrmOutputModePick);
// - lit(): what the splash lit (the output, or the panels when it could not), which is the mode the
//   monitor runs at (the Holder's activeChanged), or the monitor gone;
// - apply: the Holder asked for another mode; the render thread splashes again (renderTick; the
//   seam), so the pick runs again;
// - the store: the stored modes and markers in the user's config (they last), the keyless monitors'
//   modes in /run (they last until the device restarts, as a monitor stays plugged in across games:
//   Nano exits at every launch), and a running marker for the Holder's start: present at start means
//   the Nano before it ended without its exit path (a crash, or the device's power), which the
//   Holder's settle takes as an unclean end.
// The overlay process never splashes, and a home that starts on the panels lights no monitor: neither
// starts the Holder, and commands answer "no monitor". Forget alone works there too, on the files (home
// and overlay never run at once): it is the way back from a kept mode that shows no picture, chosen
// with the monitor unplugged.
//
// Threads: pick, lit and renderTick on the render thread; command on Nano's worker thread (try waits
// for the render thread's re-splash). One lock inside; the Holder has its own.
#pragma once

#include <stdint.h>

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "NanoMonitorHolder.h"
#include "platform/linux/actions/Run.h"

namespace nanolinux {
namespace monitormodes {

// One mode of the connector's list (drm_mode_modeinfo's fields the pick needs).
struct DrmMode {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t vrefresh = 0;   // whole Hz
    uint32_t clockKhz = 0;   // the pixel clock
    uint32_t htotal = 0;
    uint32_t vtotal = 0;
    bool preferred = false;
    bool interlaced = false;   // interlaced or doublescan: never listed
};

// The rate a mode runs at: clock / (htotal * vtotal), else its vrefresh.
float exactHz(const DrmMode& m);

// Where the module reads and writes (the files, the clock, the property, the re-splash); the
// device's in Env::real(), a test's own otherwise.
class Env {
 public:
    virtual ~Env() = default;
    virtual int64_t nowMs() = 0;
    // A file's bytes; false when it can't be read.
    virtual bool readFile(const std::string& path, std::string* out) = 0;
    // Written whole (a temporary file renamed over it), its folder made, and on the disk once this
    // returns; false on a failure.
    virtual bool writeFile(const std::string& path, const std::string& text) = 0;
    virtual void removeFile(const std::string& path) = 0;
    virtual void setProp(const char* key, const std::string& value) = 0;
    virtual std::string prop(const char* key) = 0;
    // The orderly stop: thimsy-session ends Nano with SIGTERM, and the signal's default action runs
    // no exit path. From now on a SIGTERM removes `path` first and then ends the process as before
    // (the default action, so the session reads the same end). The device's does nothing when
    // SIGTERM already has a handler (the overlay's own). A test's own Env need not take it.
    virtual void removeAtTerm(const std::string& path) { (void)path; }
    static Env* real();
};

// The files (Env paths).
constexpr const char kStoreFile[] = "/storage/.config/thimsy/display/monitor-modes";
constexpr const char kRunningFile[] = "/storage/.config/thimsy/display/nano-running";
constexpr const char kSessionFile[] = "/run/thimsy/monitor-session-modes";
// The connector's EDID: /sys/class/drm/card0-<connector>/edid.
std::string edidPath(const std::string& connector);
// Its status file ("connected" while a monitor is plugged in).
std::string statusPath(const std::string& connector);
constexpr const char kMonitorModeProp[] = "sys.gammaos.display.monitor_mode";
constexpr const char kUhdProp[] = "ro.gammaos.display.uhd";
// Dual Screen, as the session arranges it (thimsy-session core/DualScreen.h): the setting names it
// (nano-144's GammaosScreenArrangement.MODE_PROP, "dual") and display leases work (Cap::DualScreen).
constexpr const char kDisplayModeProp[] = "persist.gammaos.display.mode";
constexpr const char kDualCapProp[] = "sys.thimsy.display.dual";

// The keyless monitors' modes as kSessionFile keeps them: "UNIQUEID WxH@HZ" lines.
std::string formatSession(const std::map<std::string, android::monpolicy::Mode>& modes);
std::map<std::string, android::monpolicy::Mode> parseSession(const std::string& text);

// Main Screen in Dual Screen (DUAL-2, CU-DUAL-14): nano-144's `cmd display gammaos-main ARGS`,
// which system_server answers, asked of thimsy-session's DualScreen module as "dual-main:ARGS".
// `out` is what Android's command prints, for NanoMenuMonitorMode.cpp's parsing: "trial panel 15"
// for a trial of the built-in screen (NanoScreenChoice.h mainTrialSeconds), "ok" otherwise, and
// "Error: <why>" when refused (mainRefusalMessage: "game", "trial", "busy"). True for an "ok" answer.
constexpr const char kMainVerb[] = "dual-main:";
constexpr int kMainTrialSeconds = 15;   // the session's (core/DualScreen.h kMainTrialSeconds)
constexpr int kMainWaitMs = 3000;
bool mainCommand(const std::string& args, const nanolinux::actions::SessionAsk& ask, std::string* out);

class Output {
 public:
    explicit Output(Env* env);
    ~Output();

    // The splash's pick on `connector` from its modes: the index of the mode the Holder holds, or
    // -1 when it holds none (no listed mode: the caller's own rule picks). The first pick starts the
    // Holder (the running marker). Render thread.
    int pick(const std::string& connector, const std::vector<DrmMode>& modes);
    // The splash is done: it lit the output (at the mode pick answered) or not.
    void lit(bool onOutput);
    // Nano's worker: `cmd display VERB ARGS` as Android's shell command answers it; true for exit 0.
    bool command(const std::string& verb, const std::string& args, std::string* out);
    // The render thread, each frame the home draws: the Holder's timers; true when it wants the
    // output splashed again at the mode it now holds (lit() then says what that did). Never while Nano is
    // on the panels with no output named (panels()).
    bool tick();
    // Whether tick() has anything to do soon (a trial, a marker's time, a re-splash asked for), so
    // the render loop keeps running frames.
    bool busy();
    // Nano's splash or take-back lit the panels (no output named). The monitor Nano showed on is
    // removed when its connector no longer reads connected (unplugged: its trial ends and a mode kept
    // until unplugged goes, as nano-144's removed display); still plugged in (the panel asked for a
    // dock notice, Docked turned off), it stays known, showing nothing of Nano's. At Nano's start,
    // the modes kept until unplugged go for every connector that no longer reads connected.
    void panels();
    // The process ends by its exit path (main_linux.cpp, once the menu thread has ended): the running
    // marker goes.
    void cleanExit();

 private:
    class HolderPlatform;
    void saveSessionLocked();
    bool forgetStoredLocked(std::string* out);   // `forget` before any pick

    Env* env_;
    std::mutex mu_;
    std::unique_ptr<HolderPlatform> platform_;
    std::unique_ptr<android::monhold::Holder> holder_;
    bool started_ = false;
    std::string uniqueId_;
    std::vector<int> drmIndex_;   // the Holder's mode i is the connector's mode drmIndex_[i]
    std::vector<android::monpolicy::Mode> lastModes_;   // the modes of the last connect
    int picked_ = -1;             // the Holder's index the last pick answered
    bool lit_ = false;            // the last splash lit the output at picked_
    bool connected_ = false;
    bool onPanels_ = false;       // the last splash was panels(): no output named
};

// The home Nano's Output (Env::real()). Its exit path calls cleanExit() itself: the process ends with
// _exit (nanocompat::endProcess), which runs no atexit handler.
Output& output();

}  // namespace monitormodes
}  // namespace nanolinux
