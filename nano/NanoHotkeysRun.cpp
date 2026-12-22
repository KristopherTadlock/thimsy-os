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

// provision, arcadeRemap and raComboSync (NanoHotkeys.h) with the platform's part of their Host: the
// emulators that run and RetroArch's files (nanoplat::Launcher::runningEmulators and retroarchFiles,
// W37-arcade), and the core options the image sets (nanoplat::Emulators::coreOptions, W40-D2d). NanoHotkeys.cpp is built into the unit tests, which have no platform and may not name
// nanoplat (docs/linux/IMPLEMENTATION.md B.6), so it takes them as a parameter; this file is built
// only into Nano's own binaries, which install the platform before any of these runs. On the
// firmware the values are the ones NanoHotkeys.cpp read itself before (the /proc scan, Android's
// RetroArch paths), so Android behaves as it did.

#include "NanoHotkeys.h"

#include <tuple>

#include "NanoPlatform.h"
#include "platform/seams/HotkeyPaths.h"

namespace android {
namespace nanohotkeys {
namespace {

Host platformHost() {
    Host h = nanoHost();
    h.profileDirs = nanoseam::hotkeyProfileDirs();
    h.androidSteps = nanoseam::hotkeyAndroidEmulatorFiles();
    h.launchRoots = nanoseam::hotkeyLaunchRoots();
    h.launchRunning = [] { return nanoseam::hotkeyRunningEmulators(); };
    std::tie(h.shaderImage, h.shaderFolder) = nanoseam::hotkeyShaderCopy();   // owner54-6
    h.running = [] { return nanoplat::get().launcher->runningEmulators(); };
    h.files = [] {
        const nanoplat::RetroArchFiles p = nanoplat::get().launcher->retroarchFiles();
        RaFiles f;
        f.ready = p.ready;
        f.defaultCfg = p.defaultConfig;
        f.defaultCfgDir = p.defaultConfigDir;
        f.launchCfg = p.launchConfig;
        f.raw = p.raw;
        return f;
    };
    h.coreOptions = [] {
        std::vector<nanora::CoreOptions> out;
        for (const nanoplat::CoreOptions& c : nanoplat::get().emulators->coreOptions())
            out.push_back({c.library, c.options});
        return out;
    };
    return h;
}

}  // namespace

std::vector<Profile> loadProfiles() { return loadProfilesFrom(nanoseam::hotkeyProfileDirs()); }

void provision(const std::string& skipPkg) { provisionWith(platformHost(), skipPkg); }

void arcadeRemap(const std::string& corePath, const std::string& romPath) {
    arcadeRemapWith(platformHost(), corePath, romPath);
}

void raComboSync() { raComboSyncWith(platformHost()); }

void provisionBeforeLaunch(const std::string& pkg, bool kept) { provisionBeforeLaunchWith(platformHost(), pkg, kept); }

void dolphinWiiBeforeLaunch(const std::string& romPath, const std::string& systemId) {
    dolphinWiiBeforeLaunchWith(platformHost(), romPath, systemId);
}

}  // namespace nanohotkeys
}  // namespace android
