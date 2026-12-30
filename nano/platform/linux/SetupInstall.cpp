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

// See SetupInstall.h. Nothing here writes a persist.gammaos.setupwizard_* key or runs a
// command: those are Android's setup.sh contract, and ControlKeys refuses a stray
// setupwizard_run=1 so it is logged rather than passing silently (controlkeys.d/setup.inc).

#define LOG_TAG "ThimsySetupInstall"

#include "SetupInstall.h"

#include <utility>

#include <cutils/properties.h>
#include <log/log.h>

#include "BootMarks.h"
#include "platform/seams/SetupInstall.h"

namespace nanolinux {

SetupInstall::SetupInstall(SetupInstallOptions options) : opt_(std::move(options)) {
    if (!opt_.uptime) opt_.uptime = bootSeconds;
    if (!opt_.sessionDeferredDone) {
        const std::string key = opt_.deferredDoneKey;
        opt_.sessionDeferredDone = [key] {
            char v[PROPERTY_VALUE_MAX] = {};
            property_get(key.c_str(), v, "0");
            return v[0] == '1' && v[1] == '\0';
        };
    }
}

bool SetupInstall::ready() const {
    const DeferredMarks m = readDeferredMarks(opt_.bootDir, opt_.uptime(), opt_.sessionDeferredDone());
    return !m.folder || m.done || m.sessionDone || m.startedAt >= 0;
}

void SetupInstall::start() {
    startedAt_.store(opt_.uptime());
    gaveUp_.store(false);
    started_.store(true);
}

nanoseam::setupinstall::Result SetupInstall::result() const {
    using nanoseam::setupinstall::Result;
    if (!started_.load()) return Result::Running;
    const DeferredMarks m = readDeferredMarks(opt_.bootDir, opt_.uptime(), opt_.sessionDeferredDone());
    // The signal the drive list waits for (BootMarks.h's firstScanDoneIn): the session's key, not
    // rcD's breadcrumb alone, so the microSD step that follows sees the drives D60firstboot made.
    // Then D61ports' work, which begins after it: PortMaster is ready before the home shows. How that
    // went does not matter here, a port's own start does what is missing (CU-PM-READY-14).
    if (!m.folder || (m.sessionDone && m.portsDone)) return Result::Done;
    // rcD started more than kDeferredGiveUpSec ago (killed, or hung in a script), or never began,
    // or ended without the session saying so, or D61ports has not ended, within kDeferredGiveUpSec of
    // start(): the wizard says so and lets the user go on rather than waiting for the boot. It stays so
    // until the end: rcD's own end, with D61ports still at work, does not take the way on back.
    const bool stale = !m.sessionDone && firstScanDoneIn(m);
    const bool late = (m.sessionDone || m.startedAt < 0) && m.now - startedAt_.load() > kDeferredGiveUpSec;
    if (!stale && !late && !gaveUp_.load()) return Result::Running;
    if (!gaveUp_.exchange(true)) {
        if (m.sessionDone) {
            ALOGW("setup: PortMaster is not ready %.0f s after the installing step started; the user "
                  "may go on", m.now - startedAt_.load());
        } else if (m.done) {
            ALOGW("setup: the deferred boot work ended but the session has not said so %.0f s "
                  "after the installing step started; the user may go on", m.now - startedAt_.load());
        } else if (stale) {
            ALOGW("setup: the deferred boot work started %.0f s ago and has not finished; the "
                  "user may go on", m.now - m.startedAt);
        } else {
            ALOGW("setup: the deferred boot work has not begun %.0f s after the installing step "
                  "started; the user may go on", m.now - startedAt_.load());
        }
    }
    return Result::GaveUp;
}

}  // namespace nanolinux

namespace nanoseam {
namespace setupinstall {

namespace {
nanolinux::SetupInstall& install() {
    static nanolinux::SetupInstall one;
    return one;
}
}  // namespace

void reset() { install().reset(); }
bool ready() { return install().ready(); }
void start() { install().start(); }
Result result() { return install().result(); }
std::string logPath() { return install().logPath(); }
bool scanGamesAhead() { return true; }
bool markProvisioned() { return true; }
void markProvisionedEarly() {}

}  // namespace setupinstall
}  // namespace nanoseam
