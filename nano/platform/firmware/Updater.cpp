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

// The firmware Updater (platform/seams/Updater.h; CU-UPDATER): System Update's Android half, moved
// out of NanoMenuOta.cpp. The storage-media folders and *.zip, NanoOtaCheck.cpp's unpack
// into kOtaPackageDir and its online check and download, the gammaos-ota hand-off (its properties
// in the same order, sys.gammaos.ota.prestage last, which init's rule turns into the flasher's
// start), the flasher's staging progress and its end (NanoOtaRules.h), and the nano_ota wakelock.

#define LOG_TAG "GammaOSNano"

#include "platform/seams/Updater.h"

#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <cutils/properties.h>

#include "NanoOtaRules.h"

namespace nanoseam {

namespace {

nanoota::FlasherWatch sFlasher;   // render thread only

int64_t monotonicMs() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

}  // namespace

UpdateSource updateSource() {
    UpdateSource s;
    s.dirs = {"/sdcard", "/sdcard/Download", "/data/gammaos_ota"};
    s.suffix = ".zip";
    return s;
}

const char* updateNotFoundText() {
    return "No update packages were found.\n"
           "Copy a Thimsy update .zip to the root of your storage and try again.";
}

const char* updatePackageDir() { return nano::kOtaPackageDir; }

nano::OtaUnpackStatus updatePrepare(const std::string& file, const std::function<bool()>& cancelled,
                                    const std::function<void(int)>& progress) {
    return nano::otaUnpackPackage(file, cancelled, progress);
}

void updateDropPrepared() { nano::otaRemovePackage(); }

void updateDropStale() { nano::otaDropStalePackage(); }

bool updateCheckOnline(nano::OtaUpdateInfo& info) { return nano::otaCheckForUpdate(info); }

bool updateDownload(const nano::OtaUpdateInfo& info, const std::function<void(int, const char*)>& progress) {
    return nano::otaDownloadAndStage(info, progress);
}

const char* updateDownloadedPackage() { return "/data/gammaos_ota/package"; }

void updateStage(const char* theme, const char* package, bool /*withoutWayBack*/) {
    property_set("sys.gammaos.ota.theme", theme);
    property_set("sys.gammaos.ota.package", package ? package : "");
    property_set("sys.gammaos.ota.autoinstall", "1");
    property_set("sys.gammaos.ota.stageprog", "0");
    property_set("sys.gammaos.ota.staged", "");
    sync();
    // Set the trigger LAST (after the theme/package/autoinstall props above are set): an init rule
    // (on property:sys.gammaos.ota.prestage=1) starts gammaos-ota while nano is still alive. The
    // flasher stages without touching the display and waits for nano to release DRM before drawing.
    sFlasher.start(monotonicMs());
    property_set("sys.gammaos.ota.prestage", "1");
}

UpdateStageState updateStageState(int* percent, std::string* error) {
    // The flasher is staging in the background; it signals when it is ready to take the panel.
    if (property_get_bool("sys.gammaos.ota.staged", false)) return UpdateStageState::Ready;
    int pct = property_get_int32("sys.gammaos.ota.stageprog", 0);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    if (percent) *percent = pct;
    // A flasher that ended before it was ready has changed nothing: it writes only once Nano has given
    // it the panel. Without this the "Preparing" screen, which has no buttons and keeps the device
    // awake, would stay for good.
    char svc[PROPERTY_VALUE_MAX] = {};
    property_get("init.svc.gammaos-ota", svc, "");
    if (sFlasher.gone(strcmp(svc, "running") == 0, pct, monotonicMs())) {
        if (error) {
            *error = sFlasher.seen() ? "The updater stopped unexpectedly." : "The system did not start the update.";
        }
        return UpdateStageState::Failed;
    }
    return UpdateStageState::Running;
}

// From here the flasher stops the framework and draws its own screens: Nano releases DRM and exits.
bool updateFinish() { return true; }

bool updateHoldAwake(bool hold) {
    const char* node = hold ? "/sys/power/wake_lock" : "/sys/power/wake_unlock";
    int wl = open(node, O_WRONLY | O_CLOEXEC);
    ssize_t n = (wl >= 0) ? write(wl, "nano_ota", 8) : -1;
    if (wl >= 0) close(wl);
    return n >= 0;
}

UpdateResult updateResult(std::string* /*version*/) { return UpdateResult::None; }   // the flasher says it

void updateResultShown() {}

}  // namespace nanoseam
