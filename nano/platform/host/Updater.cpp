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

// The host's fake Updater (platform/seams/Updater.h; CU-UPDATER). Headless scenarios get the shared
// System Update flow with no device under it: the browser scans $NANO_HOST_UPDATE_DIR when it is
// set (nothing otherwise), prepare writes a one-line manifest.json into a folder under the temp
// directory, staging is ready at once, and the platform restarts the device itself (updateFinish
// false), so a scenario sees the Linux path's "Restarting" step and Nano's power-off request. The
// online calls fail as on both devices.

#include "platform/seams/Updater.h"

#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>

namespace nanoseam {

namespace {

std::string packageDir() {
    const char* t = getenv("TMPDIR");
    return std::string(t && *t ? t : "/tmp") + "/nano-host-update";
}

}  // namespace

UpdateSource updateSource() {
    UpdateSource s;
    if (const char* d = getenv("NANO_HOST_UPDATE_DIR")) {
        if (*d) s.dirs.push_back(d);
    }
    s.suffix = ".update.tar";
    return s;
}

const char* updateNotFoundText() { return "No update files were found."; }

const char* updatePackageDir() {
    static const std::string dir = packageDir();
    return dir.c_str();
}

nano::OtaUnpackStatus updatePrepare(const std::string& file, const std::function<bool()>& cancelled,
                                    const std::function<void(int)>& progress) {
    nano::OtaUnpackStatus st;
    if (cancelled && cancelled()) {
        st.result = nano::OtaUnpackResult::Cancelled;
        return st;
    }
    const std::string dir = updatePackageDir();
    mkdir(dir.c_str(), 0700);
    FILE* f = fopen((dir + "/manifest.json").c_str(), "we");
    if (!f) {
        st.result = nano::OtaUnpackResult::Failed;
        return st;
    }
    fprintf(f, "{\"version\": \"host\", \"partitions\": [{\"name\": \"root\", \"type\": \"system\", \"size\": 1}]}\n");
    fclose(f);
    (void)file;
    if (progress) progress(100);
    st.result = nano::OtaUnpackResult::Ok;
    return st;
}

void updateDropPrepared() { unlink((std::string(updatePackageDir()) + "/manifest.json").c_str()); }

void updateDropStale() { updateDropPrepared(); }

bool updateCheckOnline(nano::OtaUpdateInfo& info) {
    info.available = false;
    info.error = "Online updates are off.";
    return false;
}

bool updateDownload(const nano::OtaUpdateInfo&, const std::function<void(int, const char*)>&) { return false; }

const char* updateDownloadedPackage() { return updatePackageDir(); }

void updateStage(const char*, const char*, bool) {}

UpdateStageState updateStageState(int* percent, std::string*) {
    if (percent) *percent = 100;
    return UpdateStageState::Ready;
}

bool updateFinish() { return false; }

bool updateHoldAwake(bool) { return true; }

UpdateResult updateResult(std::string*) { return UpdateResult::None; }

void updateResultShown() {}

}  // namespace nanoseam
