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

// The firmware's SetupInstall (platform/seams/SetupInstall.h; parity-01): the setup wizard's
// Android contract as NanoMenuSetupWizard.cpp and NanoMenu.cpp ran it before the seam, moved
// here unchanged: setup.sh's trigger keys, its log, and the provisioning commands.

#define LOG_TAG "NanoSetupInstall"

#include "platform/seams/SetupInstall.h"

#include <stdlib.h>
#include <string.h>

#include <string>

#include <cutils/properties.h>
#include <utils/Log.h>

#include "NanoMenuUtils.h"   // isPrimaryStorageReady

namespace nanoseam {
namespace setupinstall {

void reset() {
    property_set("persist.gammaos.setupwizard_done", "0");
    property_set("persist.gammaos.setupwizard_exit_code", "0");
    property_set("persist.gammaos.setupwizard_run", "0");
}

bool ready() {
    char bd[PROPERTY_VALUE_MAX] = {};
    property_get("sys.boot_completed", bd, "0");
    return strcmp(bd, "1") == 0 && android::isPrimaryStorageReady();
}

void start() {
    // The 0-to-1 edge matches the init trigger that starts setup.sh.
    property_set("persist.gammaos.setupwizard_run", "0");
    property_set("persist.gammaos.setupwizard_run", "1");
}

Result result() {
    char done[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.setupwizard_done", done, "0");
    if (strcmp(done, "1") != 0) return Result::Running;
    char code[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.setupwizard_exit_code", code, "0");
    return strcmp(code, "0") == 0 ? Result::Done : Result::Failed;
}

std::string logPath() {
    return "/data/data/org.lineageos.setupwizard/files/gammaos_setup.log";
}

// A 1 GB device has no memory to spare until its setup is over: the scan waits for the wizard's end.
bool scanGamesAhead() { return false; }

bool markProvisioned() {
    // Order matters: DEVICE_PROVISIONED first (triggers AMS's watchDeviceProvisioning()
    // ContentObserver, which mirrors it to persist.sys.device_provisioned), then
    // USER_SETUP_COMPLETE (unblocks permission grants and storage), synchronously so the
    // framework processes each change before the next one lands.
    const bool provisioned = system("settings put global device_provisioned 1 2>/dev/null") == 0;
    const bool complete = system("settings put secure user_setup_complete 1 2>/dev/null") == 0;
    (void)system("settings put secure tv_user_setup_complete 1 2>/dev/null");
    // Show the OSK even when a controller is misdetected as a hardware keyboard. (The IME
    // reset and re-select stay in the wizard after this returns: they are the Keyboards
    // seam's, and selectDefaultIme runs on a thread of its own, so the lock clear below
    // was never strictly ordered against the re-select.)
    (void)system("settings put secure show_ime_with_hard_keyboard 1 2>/dev/null");
    // Disable lockscreen (no swipe to unlock).
    (void)system("locksettings clear --old \"\" 2>/dev/null");
    return provisioned && complete;
}

void markProvisionedEarly() {
    (void)system("settings put global device_provisioned 1 2>/dev/null &");
    ALOGI("setup wizard - set device_provisioned=1 at boot_completed");
}

}  // namespace setupinstall
}  // namespace nanoseam
