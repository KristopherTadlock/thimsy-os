/*
 * Copyright (C) 2026 GammaOS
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

// The firmware's nanoplat::Launcher (NanoPlatform.h; docs/linux/IMPLEMENTATION.md B.6): the launch
// handshake's writes, moved verbatim from commitLaunch() in NanoLaunchCommit.cpp. The class sits in
// namespace android, as the moved lines did, and the file has NanoLaunchCommit.cpp's LOG_TAG
// "GammaOSNano" (NanoMenu.cpp's) for NanoMenuUtils.h's inline helpers; commit itself logs nothing.
// Android's framework starts the activity from the handshake as Nano exits, so this launcher never
// starts a child: launch() refuses, and there is never a child to poll or to quit.
// runningEmulators is NanoHotkeys.cpp's runningPackages, moved verbatim with the readFile it used
// (W37-arcade); retroarchFiles holds the RetroArch paths NanoHotkeys.cpp read itself (provision,
// arcadeRemap, raComboSync), the same values, read at the same point (under the config lock).

#define LOG_TAG "GammaOSNano"

#include <dirent.h>
#include <stdio.h>

#include <memory>
#include <optional>
#include <set>
#include <string>

#include <cutils/properties.h>

#include "Launcher.h"
#include "NanoLaunchCommit.h"
#include "NanoMenuUtils.h"   // setLaunchRomPath, setLaunchGame
#include "NanoPlatform.h"
#include "NanoRaConfig.h"    // RetroArch's paths (retroarchFiles)

namespace android {
namespace {

// Nano's own files (/proc).
bool readFile(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return false;
    out->clear();
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out->append(buf, n);
    fclose(f);
    return true;
}

// The packages with a running process (an emulator still open, or still closing).
std::set<std::string> runningPackages() {
    std::set<std::string> out;
    DIR* d = opendir("/proc");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        std::string cmd;
        if (!readFile(std::string("/proc/") + e->d_name + "/cmdline", &cmd) || cmd.empty()) continue;
        cmd = cmd.c_str();                        // the first argument: the process name
        out.insert(cmd.substr(0, cmd.find(':')));  // "com.app:service" belongs to com.app
    }
    closedir(d);
    return out;
}

class FirmwareLauncher : public nanoplat::Launcher {
 public:
    bool nanoExitsOnLaunch() const override { return true; }

    void commit(const LaunchTuple& tuple) override {
        for (const LaunchTuple::Write& w : tuple.writes) {
            switch (w.key) {
                case LaunchKey::RomPath:
                    setLaunchRomPath(w.value);
                    break;
                case LaunchKey::Game:
                    setLaunchGame(w.value, w.rom, w.core);
                    break;
                default:
                    property_set(launchKeyProperty(w.key), w.value.c_str());
                    break;
            }
        }
    }

    bool launch(const nanoplat::LaunchRequest& /*request*/, std::string* error) override {
        if (error) *error = "the firmware launches through the handshake";
        return false;
    }
    bool childRunning() const override { return false; }
    std::optional<nanoplat::ChildExit> pollChild() override { return std::nullopt; }
    void requestChildQuit() override {}

    std::set<std::string> runningEmulators() const override { return runningPackages(); }

    nanoplat::RetroArchFiles retroarchFiles() const override {
        nanoplat::RetroArchFiles f;
        f.defaultConfig = std::string(nanora::kRaDefCfgDir) + "/retroarch.cfg";
        f.defaultConfigDir = std::string(nanora::kRaDefSd) + "/config";
        char raDir[PROPERTY_VALUE_MAX] = {};
        property_get(nanora::kRaDirProp, raDir, "");
        f.launchConfig = nanora::raLaunchConfigNow(raDir, nullptr);
        f.raw = [](const std::string& p) { return nanora::raRawPath(p); };
        return f;
    }
};

}  // namespace
}  // namespace android

namespace nanofirmware {

std::unique_ptr<nanoplat::Launcher> createLauncher() {
    return std::unique_ptr<nanoplat::Launcher>(new android::FirmwareLauncher);
}

}  // namespace nanofirmware
