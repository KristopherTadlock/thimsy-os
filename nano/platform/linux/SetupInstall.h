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

// Linux's SetupInstall (platform/seams/SetupInstall.h; parity-01). The first-boot work is root's
// deferred boot work (rcD running D60firstboot: the games drive, the pack-ins, the index), which
// runs at boot whether or not the wizard is up, so Linux has nothing to start. It follows
// Android's split all the same: a short readiness gate, then a wait for the work's end with no cap
// but a give-up.
//   ready(): rcD has begun the deferred work (deferred-start, or already deferred-done), or no
//     init of Thimsy's will (no breadcrumbs folder). The wizard's shared 120 s cap bounds this.
//   result(): Done when, after start(), the boot's first drive scan has happened (BootMarks.h's
//     firstScanDoneIn: the session's deferred-done key; rcD's breadcrumb alone does not count), the
//     signal the drive list waits for, so the microSD step that follows sees the card, and D61ports
//     has ended after it, well or not (its ports-done; CU-PM-READY-14). GaveUp from kDeferredGiveUpSec
//     after deferred-start, or after start() when rcD never began or D61ports does not end, until then.
// The class takes its folder, clock and session key as options so tests drive them; the seam's
// free functions use one with the image's.
#pragma once

#include <atomic>
#include <functional>
#include <string>

#include <thimsy/boot_marks.h>

#include "platform/seams/SetupInstall.h"

namespace nanolinux {

struct SetupInstallOptions {
    // rcD's breadcrumbs and D60firstboot's step log (setup.log) beside them.
    std::string bootDir = thimsy::bootmarks::kDir;
    // The seconds since boot the breadcrumbs are stamped with: by default BootMarks.h's
    // bootSeconds (CLOCK_BOOTTIME). Tests replace it.
    std::function<double()> uptime;
    // The session's deferred-done key (DeferredMarks' sessionDone), read through the property
    // store by default ("1" is done). Tests replace it.
    std::string deferredDoneKey = thimsy::bootmarks::kDeferredDoneKey;
    std::function<bool()> sessionDeferredDone;
};

class SetupInstall {
 public:
    explicit SetupInstall(SetupInstallOptions options = SetupInstallOptions());

    // rcD has begun the deferred work, or no init of Thimsy's writes the breadcrumbs.
    bool ready() const;
    // Nothing to start (D60firstboot does the work as root, wizard or no wizard): notes the
    // time, from which result() gives up when rcD never begins.
    void start();
    // Forgets an earlier start(), so a second installing step waits again.
    void reset() { started_.store(false); }
    // Whether the deferred work and D61ports' have ended since start(), or is given up on (see above).
    nanoseam::setupinstall::Result result() const;
    // D60firstboot's and D61ports' user-facing step lines, beside the breadcrumbs.
    std::string logPath() const { return opt_.bootDir + "/setup.log"; }

 private:
    SetupInstallOptions opt_;
    std::atomic<bool> started_{false};
    std::atomic<double> startedAt_{0};    // uptime() at start()
    mutable std::atomic<bool> gaveUp_{false};   // since start(); logged once
};

}  // namespace nanolinux
