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

// The host's fake capabilities (FakeCapabilities.h).

#include "FakeCapabilities.h"

#include <memory>
#include <string_view>

namespace nanohost {

namespace {

constexpr int kCapCount = static_cast<int>(nanoplat::Cap::Count);

class FakeCapabilities : public nanoplat::Capabilities {
 public:
    explicit FakeCapabilities(const CapAnswers& answers) {
        // The firmware's answers (platform/firmware/Capabilities.cpp).
        for (bool& a : answers_) a = true;
        answers_[static_cast<int>(nanoplat::Cap::ShaderStatusEveryCustomType)] = false;
        answers_[static_cast<int>(nanoplat::Cap::SwapAutomatic)] = false;
        answers_[static_cast<int>(nanoplat::Cap::DebugPassword)] = false;
        for (const auto& a : answers) {
            const int i = static_cast<int>(a.first);
            if (i >= 0 && i < kCapCount) answers_[i] = a.second;
        }
    }

    bool has(nanoplat::Cap cap) const override {
        const int i = static_cast<int>(cap);
        return i >= 0 && i < kCapCount && answers_[i];
    }

 private:
    bool answers_[kCapCount];
};

}  // namespace

std::unique_ptr<nanoplat::Capabilities> createFakeCapabilities(const CapAnswers& answers) {
    return std::unique_ptr<nanoplat::Capabilities>(new FakeCapabilities(answers));
}

const char* capName(nanoplat::Cap cap) {
    using nanoplat::Cap;
    switch (cap) {
    case Cap::OverlayApps: return "OverlayApps";
    case Cap::DualStack: return "DualStack";
    case Cap::SystemSettingsApp: return "SystemSettingsApp";
    case Cap::FactoryReset: return "FactoryReset";
    case Cap::ResetRadios: return "ResetRadios";
    case Cap::RebootRecovery: return "RebootRecovery";
    case Cap::RebootSafeMode: return "RebootSafeMode";
    case Cap::RebootAndroid: return "RebootAndroid";
    case Cap::OtaUpdate: return "OtaUpdate";
    case Cap::Mtp: return "Mtp";
    case Cap::TypecRole: return "TypecRole";
    case Cap::MediaPlayback: return "MediaPlayback";
    case Cap::CpuProfiles: return "CpuProfiles";
    case Cap::Dnd: return "Dnd";
    case Cap::LocationToggle: return "LocationToggle";
    case Cap::DarkTheme: return "DarkTheme";
    case Cap::ImeSelect: return "ImeSelect";
    case Cap::Notifications: return "Notifications";
    case Cap::ArchiveBrowsing: return "ArchiveBrowsing";
    case Cap::ManualViewer: return "ManualViewer";
    case Cap::GlobalShaders: return "GlobalShaders";
    case Cap::ShaderStatusEveryCustomType: return "ShaderStatusEveryCustomType";
    case Cap::CustomShaders: return "CustomShaders";
    case Cap::Applications: return "Applications";
    case Cap::Fan: return "Fan";
    case Cap::Leds: return "Leds";
    case Cap::LedFollow: return "LedFollow";
    case Cap::Accelerometer: return "Accelerometer";
    case Cap::SlideSwitch: return "SlideSwitch";
    case Cap::DisplayColour: return "DisplayColour";
    case Cap::DisplayGains: return "DisplayGains";
    case Cap::DcDimming: return "DcDimming";
    case Cap::MonitorModes: return "MonitorModes";
    case Cap::MirrorMode: return "MirrorMode";
    case Cap::NetworkShares: return "NetworkShares";
    case Cap::NetworkSharesFuse: return "NetworkSharesFuse";
    case Cap::Syncthing: return "Syncthing";
    case Cap::Swap: return "Swap";
    case Cap::SwapAutomatic: return "SwapAutomatic";
    case Cap::SpeakerEq: return "SpeakerEq";
    case Cap::AirplaneMode: return "AirplaneMode";
    case Cap::WebBrowser: return "WebBrowser";
    case Cap::BrowserTabs: return "BrowserTabs";
    case Cap::ScreenMap: return "ScreenMap";
    case Cap::MouseMode: return "MouseMode";
    case Cap::CpuQuickMenu: return "CpuQuickMenu";
    case Cap::ChargingSounds: return "ChargingSounds";
    case Cap::LockSounds: return "LockSounds";
    case Cap::MultiVolume: return "MultiVolume";
    case Cap::Bfi: return "Bfi";
    case Cap::RefreshLock: return "RefreshLock";
    case Cap::UsbDebugging: return "UsbDebugging";
    case Cap::UsbRoleSwitch: return "UsbRoleSwitch";
    case Cap::TouchViz: return "TouchViz";
    case Cap::ExternalDisplay: return "ExternalDisplay";
    case Cap::StayAwake: return "StayAwake";
    case Cap::ScreenSaver: return "ScreenSaver";
    case Cap::PadTransforms: return "PadTransforms";
    case Cap::PadActions: return "PadActions";
    case Cap::DualScreen: return "DualScreen";
    case Cap::QuickResume: return "QuickResume";
    case Cap::BluetoothAudio: return "BluetoothAudio";
    case Cap::KeepRunning: return "KeepRunning";
    case Cap::AppButtonMappings: return "AppButtonMappings";
    case Cap::BatterySaver: return "BatterySaver";
    case Cap::PadActionActivity: return "PadActionActivity";
    case Cap::PadActionLaunch: return "PadActionLaunch";
    case Cap::PerAppPadActions: return "PerAppPadActions";
    case Cap::SecondScreenApps: return "SecondScreenApps";
    case Cap::ControlCenter: return "ControlCenter";
    case Cap::AppOrientation: return "AppOrientation";
    case Cap::WirelessDebugging: return "WirelessDebugging";
    case Cap::Wifi: return "Wifi";
    case Cap::Bluetooth: return "Bluetooth";
    case Cap::EmulatorFilesMove: return "EmulatorFilesMove";
    case Cap::DebugPassword: return "DebugPassword";
    case Cap::Count: return "";
    }
    return "";
}

bool capFromName(std::string_view name, nanoplat::Cap* cap) {
    for (int i = 0; i < kCapCount; ++i) {
        const nanoplat::Cap c = static_cast<nanoplat::Cap>(i);
        if (name == capName(c)) {
            if (cap) *cap = c;
            return true;
        }
    }
    return false;
}

}  // namespace nanohost
