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

// The Linux platform's createPlatform() (docs/linux/IMPLEMENTATION.md B.6, G7-main): what
// main_linux.cpp installs, after its own set-up (the log file, the property store, the control
// keys). Each service is wired in here by the G7 step of its area, from platform/linux/<Area>*.cpp.

#include <stdlib.h>
#include <unistd.h>

#include <memory>
#include <string>

#include "NanoPlatform.h"
#include "Launcher.h"  // G7-launch-b
#include "display/Display.h"  // G7-display
#include "AudioPull.h"  // G7-audio
#include "Volumes.h"
#include "Power.h"  // G7-power
#include "actions/SystemActions.h"  // G7-power
#include "InputPolicy.h"  // G7-input
#include "actions/Network.h"  // G7-net

namespace {

// What the image ships for the global shaders (docs/linux/global-shaders.md 5.1, 12): the plane hook
// that runs them inside games, and the built-in bundles it runs. THIMSY_PLANE_LIB and
// THIMSY_SHADERS_DIR point elsewhere for tests, as the hook itself reads THIMSY_SHADERS_DIR.
bool globalShadersShipped() {
    const char* lib = getenv("THIMSY_PLANE_LIB");
    const char* dir = getenv("THIMSY_SHADERS_DIR");
    const std::string hook = lib && *lib ? lib : "/usr/lib/thimsy/libthimsy-plane.so";
    const std::string builtin = std::string(dir && *dir ? dir : "/usr/share/thimsy/shaders/builtin") +
                                "/crt-simple/manifest";
    return access(hook.c_str(), R_OK) == 0 && access(builtin.c_str(), R_OK) == 0;
}

struct LinuxPlatform : nanoplat::Platform {
    // Read once: what the image ships does not change while Nano runs.
    const bool shadersShipped = globalShadersShipped();

    bool has(nanoplat::Cap cap) const override {
        switch (cap) {
            // Hidden rather than store-only until the runner and the hook ship (OA-4 R3/R4).
            case nanoplat::Cap::GlobalShaders: return shadersShipped;
            // The runner publishes sys.gammaos.shader.status for every custom type.
            case nanoplat::Cap::ShaderStatusEveryCustomType: return true;
            // No custom preset runs until thimsy-shaderc and the session's compile runner ship
            // (global-shaders.md 5.3, phase SH3): nothing publishes sys.thimsy.shader.bundle, so
            // the hook refuses every custom type. Their rows stay hidden until then (OA-4 R3/R4).
            case nanoplat::Cap::CustomShaders: return false;
        }
        return false;
    }
};

}  // namespace

std::unique_ptr<nanoplat::Platform> nanoplat::createPlatform(const PlatformArgs& /*args*/) {
    std::unique_ptr<Platform> platform(new LinuxPlatform);
    // The services, one line each (G7 steps).
    platform->display = nanolinux::display::create(nanolinux::display::createKms());  // G7-display
    platform->launcher = nanolinux::launcher::create(platform->display.get());  // G7-launch-b
    platform->audio = nanolinux::makeAudio();
    platform->volumes = nanolinux::makeVolumes();   // /run/thimsy/volumes.json
    platform->power = nanolinux::power::create();  // G7-power
    platform->actions = nanolinux::actions::create();  // G7-power
    platform->input = nanolinux::input::create();  // G7-input
    platform->net = nanolinux::net::create();  // G7-net: wpa_supplicant and bluetoothctl
    return platform;
}
