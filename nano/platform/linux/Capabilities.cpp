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

// The Linux nanoplat::Capabilities (Capabilities.h). The switch has no default, so a capability
// added to NanoPlatform.h does not compile here until Linux's answer is written down.

#include "Capabilities.h"

#include <stdlib.h>
#include <unistd.h>

#include <memory>
#include <string>

namespace nanolinux {
namespace caps {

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

namespace {

class LinuxCapabilities : public nanoplat::Capabilities {
 public:
    // Read once: what the image ships does not change while Nano runs.
    const bool shadersShipped = globalShadersShipped();

    bool has(nanoplat::Cap cap) const override {
        using nanoplat::Cap;
        switch (cap) {
        // Android's own apps, services and boot modes: Linux has no counterpart to offer.
        case Cap::OverlayApps:         // no Android apps run beside Nano
        case Cap::SystemSettingsApp:   // Nano's menus are the only settings
        case Cap::RebootRecovery:      // no recovery system
        case Cap::RebootSafeMode:      // no safe mode
        case Cap::RebootAndroid:       // no Android home
        case Cap::Notifications:       // no notification service
        case Cap::ImeSelect:           // Nano's keyboard is the only one
        case Cap::Dnd:
        case Cap::LocationToggle:
        case Cap::DarkTheme:           // Nano's themes carry their own dark variants
            return false;
        // Linux could have these and does not yet; each turns true with its native implementation.
        case Cap::DualStack:           // the second panel is not driven yet
        case Cap::FactoryReset:        // nothing wipes the user's data yet (Android's is a property
                                       // its framework acts on)
        case Cap::ResetRadios:         // the Reset Options row runs Android's cmd wifi and
                                       // bluetooth_manager; Linux's radios are SystemActions'
        case Cap::OtaUpdate:           // off until Thimsy has its own update channel (OA-16)
        case Cap::Mtp:                 // no USB gadget yet
        case Cap::TypecRole:           // Nano's view of /sys/class/typec is masked (step 1)
        case Cap::MediaPlayback:       // the media decode interface has not landed (OA-24)
        case Cap::CpuProfiles:         // the family hooks do not act on fixedperf yet
        case Cap::ArchiveBrowsing:     // NANO_WITH_ARCHIVE is off on Linux until OA-16's libraries
        case Cap::ManualViewer:        // NANO_WITH_PDF likewise
            return false;
        // The global shaders (W26-shaders, OA-70). Hidden rather than store-only until the runner
        // and the hook ship (OA-4 R3/R4).
        case Cap::GlobalShaders:
            return shadersShipped;
        // The runner publishes sys.gammaos.shader.status for every custom type.
        case Cap::ShaderStatusEveryCustomType:
            return true;
        // No custom preset runs until thimsy-shaderc and the session's compile runner ship
        // (global-shaders.md 5.3, phase SH3): nothing publishes sys.thimsy.shader.bundle, so the
        // hook refuses every custom type. Their rows stay hidden until then (OA-4 R3/R4).
        case Cap::CustomShaders:
            return false;
        case Cap::Count:
            return false;
        }
        return false;
    }
};

}  // namespace

std::unique_ptr<nanoplat::Capabilities> create() {
    return std::unique_ptr<nanoplat::Capabilities>(new LinuxCapabilities);
}

}  // namespace caps
}  // namespace nanolinux
