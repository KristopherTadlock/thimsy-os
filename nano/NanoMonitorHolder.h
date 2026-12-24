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

// Holds a monitor's output mode where Nano holds it (MONITOR-MODES; docs/linux/DECISIONS.md
// CU-W40-D7-2): what nano-144's DisplayManagerService does in system_server for `cmd display
// gammaos-monitor-mode` (gammaosListMonitorModes, gammaosTryMonitorMode, gammaosKeepMonitorMode,
// gammaosRevertMonitorMode, gammaosAutoMonitorMode, gammaosForgetMonitorModes), for a monitor's
// connect and removal (gammaosMonitorConnectedLocked, gammaosDisplayDeviceRemovedLocked), its
// applying markers (gammaosMarkApplyingLocked, gammaosUpdateApplyingLocked,
// gammaosSettleApplyingLocked) and sys.gammaos.display.monitor_mode (gammaosPublishMonitorModeLocked),
// on the rules of NanoMonitorPolicy.h. Its answers are the command's, line for line, so Nano's
// Output Resolution (NanoMenuMonitorMode.cpp, NanoMonitorMode.h) reads them as it reads Android's.
// One answer is this file's own: keep, auto and forget say "error" when the store cannot be written
// (a full card), where system_server, which outlives a game, goes on with what it has in memory.
// And one pick: Auto runs a 1366 x 768 panel at its own size (monpolicy::roundedNativeMode), which list
// gives as its native size.
//
// The firmware's framework keeps doing all of this itself; the firmware compiles this file and never
// makes a Holder. Linux makes one in the home Nano (platform/linux/MonitorModes.cpp), which sets the
// mode the Holder holds (heldIndex) at each splash and, when the Holder asks (the Platform's apply),
// splashes again at once.
//
// One monitor at a time (the one Nano shows). Threads: command() on a worker thread (try waits for
// the mode, up to VERIFY_MS and a half second); the rest on the render thread. One lock inside; the
// Platform's calls are made under it and must not call back.
#pragma once

#include <stdint.h>

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "NanoMonitorPolicy.h"

namespace android {
namespace monhold {

using monpolicy::Mode;

// A monitor as the platform reads it at a connect.
struct Monitor {
    std::string uniqueId;       // the same while this monitor stays plugged in (Linux: the connector
                                // and the EDID's key or bytes); another monitor, another id
    std::string key;            // monpolicy::monitorKey of its EDID; "" without a maker and product
    std::vector<Mode> modes;    // its modes (the platform drops those listed() refuses, but the one
                                // set at connect), in the platform's order
    int atConnect = -1;         // the index of the mode it ran at when it connected, -1 unknown
    int nativeWidth = 0;        // the EDID's preferred mode, when the EDID is this monitor's; 0 unknown
    int nativeHeight = 0;
};

// What the Holder needs of where it runs.
class Platform {
 public:
    virtual ~Platform() = default;
    virtual int64_t nowMs() = 0;                       // a monotonic clock
    virtual std::string readStore() = 0;               // the stored modes' text, "" for none
    // On disk once it returns true (atomic); false: not written, the text before still stands.
    virtual bool writeStore(const std::string& text) = 0;
    // sys.gammaos.display.monitor_mode's new value ("WxH@HZ;why", "" with no monitor).
    virtual void publish(const std::string& value) = 0;
    // The mode the monitor is held at changed (heldIndex): set it. Asynchronous; the platform says
    // what the monitor runs at afterwards through activeChanged.
    virtual void apply() = 0;
    virtual bool uhd() = 0;      // whether this build lists 3840-wide modes (ro.gammaos.display.uhd)
    virtual bool dual() = 0;     // whether the monitor is in Dual Screen now
};

class Holder {
 public:
    explicit Holder(Platform* platform);

    // Once, before any connect: the applying markers the run before left
    // (DisplayManagerService.gammaosSettleApplyingLocked). cleanEnd: it ended cleanly (Linux: the
    // home Nano exited, or was asked to, not a crash).
    void start(bool cleanEnd);
    // A monitor connected (gammaosMonitorConnectedLocked); one connected before is removed first.
    void connected(const Monitor& monitor);
    void removed();
    // The mode the monitor runs at now, an index into its modes (-1: none of them, or unknown).
    void activeChanged(int index);
    // Every frame or so: a trial's verify and end, an applying marker's time. Cheap: it compares a
    // few times unless one is due.
    void tick();

    // The index of the mode the monitor is held at, -1 with no monitor (or no modes).
    int heldIndex();
    // sys.gammaos.display.monitor_mode's value now.
    std::string propValue();
    // `gammaos-monitor-mode ARGS` (list, try W H HZ, keep, revert, auto, forget): what the shell
    // command prints ("Error: ..." on a failure) and its exit status (0 or 1) in *status.
    std::string command(const std::string& args, int* status);

    // Whether tick() has a time to watch (a trial, an applying marker's check).
    bool timersPending();
    // The modes kept until unplugged (keep on a monitor without a key), by uniqueId: Linux keeps them
    // across its Nano's restarts (a monitor stays plugged in while Nano exits for a game), where
    // nano-144's system_server keeps them in memory. setSessionModes before the first connect.
    std::map<std::string, Mode> sessionModes();
    void setSessionModes(const std::map<std::string, Mode>& modes);

 private:
    struct Trial {
        Mode mode;
        int64_t endsMs = 0;
        int64_t verifyMs = 0;
        int generation = 0;
    };

    const Mode* storedLocked();
    monpolicy::Choice choiceLocked(const Mode* trial, const Mode* stored);
    const Mode* heldModeLocked(const monpolicy::Choice& c);
    std::string heldTextLocked();
    bool isActiveLocked(const Mode& m);
    void applyChoiceLocked();
    void publishLocked();
    void markApplyingLocked();
    void updateApplyingLocked();
    void heldChangedLocked();
    bool saveLocked();
    void removedLocked();
    void endTrialLocked(const std::string& why);
    std::string listLocked();
    std::string tryMode(const Mode& want);
    std::string keepLocked();
    std::string revertLocked();
    std::string autoLocked();
    std::string forgetLocked();

    Platform* platform_;
    std::mutex mu_;
    std::condition_variable changed_;
    monpolicy::Store store_;
    bool started_ = false;
    bool connected_ = false;
    Monitor monitor_;
    int active_ = -1;
    std::map<std::string, Mode> sessionModes_;   // by uniqueId: kept until unplugged (no key)
    bool trialOn_ = false;
    Trial trial_;
    int trialGeneration_ = 0;
    std::string trialFailure_;
    std::string prop_;
    bool propSet_ = false;
    std::unique_ptr<monpolicy::Applying> applying_;
    int64_t applyingDueMs_ = -1;
    std::string held_;   // heldTextLocked at the last connect or change asked for
};

}  // namespace monhold
}  // namespace android
