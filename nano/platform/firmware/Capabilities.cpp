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

// The firmware's nanoplat::Capabilities (NanoPlatform.h; docs/linux/ARCHITECTURE-AUDIT.md step 3):
// Android does every one of them today, so each answer is true and gating a menu entry on has()
// changes nothing on Android. The one false answer, ShaderStatusEveryCustomType, describes how
// Android's shaders behave (only the GL chain publishes sys.gammaos.shader.status), so the Custom
// Shader row stays as it was (W26-shaders). Whether a feature applies to the device (a second
// panel, a slide, a fan) is the device's question, asked where it was asked before. The switch has
// no default (CU-REG-NANO), so a capability added to NanoPlatform.h does not compile here until
// Android's answer is written down.

#include <memory>

#include "Capabilities.h"
#include "NanoPlatform.h"

namespace nanofirmware {

namespace {

class FirmwareCapabilities : public nanoplat::Capabilities {
 public:
    bool has(nanoplat::Cap cap) const override {
        using nanoplat::Cap;
        switch (cap) {
        // Only the GL chain publishes sys.gammaos.shader.status (docs/linux/FEATURE-GAPS.md).
        case Cap::ShaderStatusEveryCustomType:
            return false;
        // SurfaceFlinger runs every global shader (GlobalShaders) and the Vulkan, GLSL and SkSL
        // engines run (CustomShaders); Android does all the rest today.
        case Cap::OverlayApps:
        case Cap::DualStack:
        case Cap::SystemSettingsApp:
        case Cap::FactoryReset:
        case Cap::ResetRadios:
        case Cap::RebootRecovery:
        case Cap::RebootSafeMode:
        case Cap::RebootAndroid:
        case Cap::OtaUpdate:
        case Cap::Mtp:
        case Cap::TypecRole:
        case Cap::MediaPlayback:
        case Cap::CpuProfiles:
        case Cap::Dnd:
        case Cap::LocationToggle:
        case Cap::DarkTheme:
        case Cap::ImeSelect:
        case Cap::Notifications:
        case Cap::ArchiveBrowsing:
        case Cap::ManualViewer:
        case Cap::GlobalShaders:
        case Cap::CustomShaders:
            return true;
        // The catch-up's capabilities (CU-REG-NANO): Android has each feature today.
        case Cap::Applications:
        case Cap::Fan:
        case Cap::Leds:
        case Cap::LedFollow:
        case Cap::Accelerometer:
        case Cap::SlideSwitch:
        case Cap::DisplayColour:
        case Cap::DisplayGains:
        case Cap::DcDimming:
        case Cap::MonitorModes:
        case Cap::MirrorMode:
        case Cap::NetworkShares:
        case Cap::NetworkSharesFuse:
        case Cap::Syncthing:
        case Cap::Swap:
        case Cap::SpeakerEq:
        case Cap::AirplaneMode:
        case Cap::WebBrowser:
        case Cap::BrowserTabs:   // Brave and Fulguris both have tabs
        case Cap::ScreenMap:
        case Cap::MouseMode:
        case Cap::CpuQuickMenu:
        case Cap::ChargingSounds:
        case Cap::LockSounds:
        case Cap::MultiVolume:
        case Cap::Bfi:
        case Cap::RefreshLock:
        case Cap::UsbDebugging:
        case Cap::UsbRoleSwitch:
        case Cap::TouchViz:
        case Cap::ExternalDisplay:
        case Cap::StayAwake:
        case Cap::ScreenSaver:
        case Cap::PadTransforms:
        case Cap::PadActions:
        case Cap::DualScreen:
        case Cap::QuickResume:
        case Cap::BluetoothAudio:
        case Cap::KeepRunning:
        case Cap::AppButtonMappings:   // LineageParts' button mapping editor
        case Cap::BatterySaver:        // Android's own battery saver (global low_power)
        case Cap::PadActionActivity:   // gammapad launches the activity
        case Cap::PadActionLaunch:     // gammapad launches the app, runs the command
        case Cap::PerAppPadActions:    // the app in front's rules
        case Cap::SecondScreenApps:    // system_server's task move (NanoMoveApp.h)
        case Cap::ControlCenter:       // the overlay on the second panel's surface
        case Cap::AppOrientation:      // WindowManagerService reads force_orientation
        case Cap::WirelessDebugging:   // Android's adb over Wi-Fi (parity-14)
        case Cap::Wifi:                // every device this firmware is made for has it
        case Cap::Bluetooth:           // and this
        case Cap::EmulatorFilesMove:   // NanoSdMove.cpp's move and the emu_sd setting
            return true;
        case Cap::SwapAutomatic:   // gammaos-swap.sh makes a file of the size chosen
        case Cap::DebugPassword:   // adbd asks per computer and per network; there is no password
        case Cap::Count:
            return false;
        }
        return false;
    }
};

}  // namespace

std::unique_ptr<nanoplat::Capabilities> createCapabilities() {
    return std::unique_ptr<nanoplat::Capabilities>(new FirmwareCapabilities);
}

}  // namespace nanofirmware
