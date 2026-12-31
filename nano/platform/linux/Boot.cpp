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

// The Linux nanoplat::Boot (Boot.h).

#define LOG_TAG "ThimsyBoot"

#include "Boot.h"

#include <memory>
#include <string>

#include <cutils/properties.h>
#include <log/log.h>

#include "Launcher.h"                  // kLaunchResumeKey
#include "NanoAutoState.h"             // resumeAllowed
#include "NanoPlatform.h"
#include "lazy/LazyLib.h"
#include "platform/seams/StorePaths.h"  // volumeIdOf

namespace nanolinux {
namespace boot {

namespace {

class LinuxBoot : public nanoplat::Boot {
 public:
    bool nanoOwnsBootScreen() override { return true; }

    void handOverBootScreen(int earlyDrmFd, bool overlayMode) override {
        ALOGE("handOverBootScreen(fd %d, overlay %d): Linux has no boot screen but Nano's; Nano keeps "
              "the display",
              earlyDrmFd, overlayMode ? 1 : 0);
    }

    // main_linux.cpp opens the settings store synchronously before any thread starts, so by the
    // time anything asks, nothing more will load: waiting cannot help, and true means "every
    // saved setting there will be is in" (only defaults when nanocompat::init failed, which
    // main_linux.cpp has already logged).
    void awaitSavedSettings(SettingsReader) override {}
    bool savedSettingsLoaded() override { return true; }
    bool locksPagesBeforeMenu() override { return false; }
    void loadBeforeLateLock() override { lazy::loadAll(); }   // what is missing is in the log
    void readAheadForLater() override { lazy::readAheadAll("/usr/lib"); }
    bool soundSystemReady() override { return true; }

    // Quick Resume (parity-07): no in-process preview on Linux; a prime resumes only when the
    // session recorded a saved power off (persist.thimsy.qr.closed), and the handoff waits for
    // boot and the ROM's drive, through the platform's Volumes (the session's drive list).
    bool quickResumePreview() override { return false; }
    bool quickResumeAllowed() override {
        char v[PROPERTY_VALUE_MAX] = {};
        property_get("persist.thimsy.qr.closed", v, "");
        return android::nanoautostate::resumeAllowed(v);
    }
    bool quickResumeReady(const std::string& rom) override {
        if (!property_get_bool("sys.boot_completed", false)) return false;
        // Internal storage (and any path not on a removable volume) is there from the start.
        const std::string id = nanoseam::storepaths::volumeIdOf(rom, "/storage", nullptr);
        if (id.empty()) return true;
        nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
        return volumes != nullptr && volumes->present(id);
    }
    bool quickResumeStaysArmed() override { return true; }
    // One-shot: the Launcher reads and clears it, so only the launch about to start auto-loads.
    void quickResumeStarting() override { property_set(launcher::kLaunchResumeKey, "1"); }
};

}  // namespace

std::unique_ptr<nanoplat::Boot> create() {
    return std::unique_ptr<nanoplat::Boot>(new LinuxBoot);
}

}  // namespace boot
}  // namespace nanolinux
