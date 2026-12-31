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

// SetupInstall: the first-boot setup wizard's "Configuring Thimsy..." step and the provisioning
// marks around it (parity-01, docs/linux/design/parity-01-first-boot-setup.md). The shared wizard
// (NanoMenuSetupWizard.cpp) waits for ready(), calls start(), tails logPath() and polls result();
// finishSetupWizard() and the boot_completed handler call markProvisioned() and
// markProvisionedEarly().
//
// Each platform:
//   Android (platform/firmware/SetupInstall.cpp): GammaOS's setup.sh contract, moved unchanged:
//     the persist.gammaos.setupwizard_* keys (the 0-to-1 edge on _run starts the setup.sh init
//     service, which writes _done at its end, and _exit_code when it failed), readiness as
//     sys.boot_completed plus primary storage served, setup.sh's log, and the settings/locksettings
//     provisioning commands.
//   Linux (platform/linux/SetupInstall.cpp): the first-boot work is root's deferred boot work
//     (D60firstboot: the games drive, the pack-ins, the index), which runs at boot whether or
//     not the wizard is up. ready() is rcD having begun it (deferred-start), start() only notes
//     the time, result() is Done once the boot's first drive scan has happened (the signal the drive
//     list waits for: the session's deferred-done key, not rcD's breadcrumb) and D61ports has PortMaster
//     ready or has given that up, and GaveUp from 300 s after deferred-start (or after start() when rcD
//     never began or D61ports does not end) on, the provisioning marks
//     do nothing (there is no Android provisioning to mark), and the log is D60firstboot's
//     user-facing step lines.
//   The host (platform/host/SetupInstall.cpp): ready and done at once, the log at
//     /run/thimsy/boot/setup.log in the jail (or $NANO_HOST_SETUP_LOG), every call recorded
//     (FakeSys.h), so a scenario can drive the whole wizard.
//
// Threads: reset() and markProvisionedEarly() on the render thread, ready()/start()/result() on
// the wizard's log thread, markProvisioned() on a worker thread. None blocks except
// markProvisioned() on Android (its commands run in order, as they did in the wizard).
#pragma once

#include <string>

namespace nanoseam {
namespace setupinstall {

// Clears any previous run's state before the wizard's installing step (Android: setupwizard_done,
// _exit_code and _run to 0; Linux: forgets an earlier start(); the host only records the call).
void reset();

// The platform's first-boot work may be started (Android: boot completed and primary storage
// served, so setup.sh's /sdcard writes land on the real mount; Linux: rcD has begun the deferred
// boot work). The wizard waits for this, bounded by its shared 120 s cap, then starts anyway.
bool ready();

// Starts the install step (Android: the setupwizard_run 0-to-1 edge that fires setup.sh;
// Linux: nothing, D60firstboot already did the work as root).
void start();

// How the install step stands. The wizard asks until it is Done or Failed; what it shows is
// NanoSetupRules.h's page().
enum class Result : int {
    Running,   // not started, or not ended yet
    Done,      // ended well (Android: setupwizard_done is 1; Linux: the first drive scan has happened, D61ports has ended)
    Failed,    // ended with an error (Android: setupwizard_exit_code is not 0); reset() and start()
               // run it again. Never on Linux, whose work is the boot's own
    GaveUp,    // no end within the platform's limit; it may still turn Done (Linux only)
};
// Android's two keys are written one after the other: ask once more a moment after the first Done.
Result result();

// The step log the installing page tails from its start, one user-facing line per step; ""
// when there is none to tail.
std::string logPath();

// Whether the games are scanned as soon as result() is Done, under the wizard's remaining pages
// (CU-SETUP-WORK-1), and not only when the wizard has ended (Linux: yes, the copying is over by
// then; Android: no, which is short of memory during setup; the host: yes).
bool scanGamesAhead();

// Marks the device provisioned at the wizard's finish (Android: the settings and locksettings
// commands, in their old order; Linux: nothing, setup_done is Nano's own mark). May block:
// worker thread only. False when the device is not marked, so the wizard's next start does it again.
bool markProvisioned();

// The early provisioning mark while the wizard is still up (Android: device_provisioned=1 in
// the background at boot_completed, so framework services initialize; Linux: nothing). The
// shared dp_wizard marker beside it stays in the wizard's code on both builds.
void markProvisionedEarly();

}  // namespace setupinstall
}  // namespace nanoseam
