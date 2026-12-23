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

// The Android app's platform (AL-02). For now every part answers "not available": this pull request only
// makes the shared code build and link. Later ones replace the parts one by one
// (docs/android-launcher/README.md); a part an app can never have goes away with the feature table (AL-03).
#include <memory>
#include <string>

#include <log/log.h>
#include <nanocompat/nanocompat.h>

#include "NanoExtPads.h"
#include "NanoPlatform.h"

// The firmware's main opens the display before Nano starts (NanoBootSequence.h); the app never does.
int gEarlyDrmFd = -1;

namespace {

class NoLauncher : public nanoplat::Launcher {
 public:
    bool nanoExitsOnLaunch() const override { return false; }
    void commit(const android::LaunchTuple&) override {}
    bool launch(const nanoplat::LaunchRequest&, std::string* error) override {
        if (error) *error = "Starting games is not available yet.";
        return false;
    }
    bool childRunning() const override { return false; }
    std::optional<nanoplat::ChildExit> pollChild() override { return std::nullopt; }
    void requestChildQuit() override {}
    std::string takeStartError() override { return "Starting games is not available yet."; }
    bool resume(std::string*) override { return false; }
    std::set<std::string> runningEmulators() const override { return {}; }
    nanoplat::RetroArchFiles retroarchFiles() const override {
        nanoplat::RetroArchFiles files;
        files.ready = false;   // nothing is written
        return files;
    }
};

class NoAudio : public nanoplat::Audio {
 public:
    std::unique_ptr<nanoplat::AudioStream> open(const nanoplat::AudioFormat&, Fill, OnDisconnect) override {
        return nullptr;
    }
};

class NoVolumes : public nanoplat::Volumes {
 public:
    std::string cardRoot() override { return std::string(); }
    bool isSlot(const std::string&) override { return false; }
    bool present(const std::string&) override { return false; }
    bool absent(const std::string&) override { return false; }   // not known to be gone either
    std::vector<std::string> writableFolders(const std::string&, const std::string&) override { return {}; }
    std::string rawRoot(const std::string&) override { return std::string(); }
    bool rawMounted(const std::string&) override { return false; }
    bool slotVolumePresent() override { return false; }
    bool directMountOk(const std::string&) override { return false; }
};

class NoPower : public nanoplat::Power {
 public:
    void readBattery(int&, bool&) override {}   // a value no source gives is left as it was
    bool setBrightnessViaHal(int) override { return false; }
    void mirrorBrightness(int) override {}
    int savedBrightness() override { return -1; }
    void powerAction(const char*) override {}
    Supplies supplies() override { return {}; }
    bool usbOnline() override { return false; }
    bool externalPower() override { return false; }
    void setScreenHold(bool, bool) override {}
    void setOwnTimeout(bool) override {}
    bool fileTransferActive() override { return false; }
};

class NoSystemActions : public nanoplat::SystemActions {
 public:
    void setWifiEnabled(bool) override {}
    void forgetWifiNetwork(int) override {}
    void setBluetoothEnabled(bool) override {}
    void connectBluetooth(const std::string&) override {}
    void setTimeFormat(bool) override {}
    void setTimeZone(const std::string&) override {}
};

class NoNetwork : public nanoplat::Network {
 public:
    void autoEnableWifi() override {}
    void pollState(WifiLevel& wifiLevel, int& wifiBars, std::string& wifiSsid, BtLevel& btLevel,
                   int& btConnected) override {
        wifiLevel = kWifiLevel_Unknown;
        wifiBars = 0;
        wifiSsid.clear();
        btLevel = kBtLevel_Unknown;
        btConnected = 0;
    }
    WifiRadio wifiListRadio() override { return {}; }
    WifiLists wifiLists() override { return {}; }
    void startWifiScan() override {}
    bool connectSavedWifi(int) override { return false; }
    bool joinWifi(const std::string&, int, const std::string&, bool) override { return false; }
    JoinCheck checkWifiJoin(const std::string&) override { return JoinCheck::Pending; }
    nanowifi::NetBlock wifiNetState(const std::string&) override { return {}; }
    bool forgetFailedJoin(int, const std::function<bool()>&) override { return false; }
    std::string wifiConnectedSsidNow() override { return std::string(); }
    bool wifiRefusesKey(int, const std::string&) override { return false; }
    bool wifiRadioEnabled() override { return false; }
    WifiAddresses wifiAddresses(bool) override { return {}; }
    WifiMacAndIp wifiMacAndIp() override { return {}; }
    WifiLink wifiLink() override { return {}; }
    BtList btListState() override { return {}; }
    std::vector<nanoplat::BtDevEntry> discoverBt() override { return {}; }
    bool pairBt(const std::string&) override { return false; }
    bool unpairBt(const std::string&) override { return false; }
    bool btRadioOn() override { return false; }
    std::vector<nanoplat::BtDevEntry> bondedBt() override { return {}; }
    void setBtRadio(bool) override {}
    std::vector<nanoplat::BtDevEntry> btWizScan() override { return {}; }
    bool btWizPair(const std::string&, const std::string&) override { return false; }
    void btConfirmInbound(const std::string&, int) override {}
    bool btWizConnect(const std::string&) override { return false; }
    bool btWizDisconnect(const std::string&) override { return false; }
    bool btWizUnpair(const std::string&) override { return false; }
};

class NoInput : public nanoplat::InputPolicy {
 public:
    void deviceOpened(int, const char*, Opened) override {}
    void deviceClosing(int) override {}
    void silenceGamePad(bool) override {}
    nanotouch::DigitizerMount digitizerMount() override { return {}; }
};

// An app does not start the device: there is no boot screen to share and nothing to wait for.
class NoBoot : public nanoplat::Boot {
 public:
    bool nanoOwnsBootScreen() override { return true; }
    void handOverBootScreen(int, bool) override {}
    void awaitSavedSettings(SettingsReader) override {}
    bool savedSettingsLoaded() override { return true; }
    bool soundSystemReady() override { return false; }
    bool quickResumePreview() override { return false; }
    bool quickResumeAllowed() override { return false; }
    bool quickResumeReady(const std::string&) override { return false; }
    void quickResumeStarting() override {}
};

class NoCapabilities : public nanoplat::Capabilities {
 public:
    bool has(nanoplat::Cap) const override { return false; }
};

class NoSettings : public nanoplat::Settings {
 public:
    bool supports(nanoplat::SettingSource, const std::string&) const override { return false; }
    std::string read(nanoplat::SettingSource, const std::string&, const std::string& def) override { return def; }
    bool write(nanoplat::SettingSource, const std::string&, const std::string&) override { return false; }
};

class NoEmulators : public nanoplat::Emulators {
 public:
    bool coreInstalled(const std::string&) override { return false; }
    bool appInstalled(const std::string&) override { return false; }
    bool catalogAppReady(const std::string&, bool) override { return false; }
    bool choicesReady() override { return false; }
    std::vector<nanoplat::SystemEmulator> imageDefaults() override { return {}; }
    bool shippedLabelPicks() override { return false; }
    std::vector<nanoplat::CoreOptions> coreOptions() override { return {}; }
    // An empty list, not nullopt: nullopt has shared code run the firmware's own package commands.
    std::optional<std::vector<nanoplat::PadActionApp>> padActionApps() override {
        return std::vector<nanoplat::PadActionApp>();
    }
    std::optional<std::vector<nanoplat::ListedApp>> applications() override {
        return std::vector<nanoplat::ListedApp>();
    }
    std::vector<nanoplat::PlatformSystem> platformSystems() override { return {}; }
};

class NoGamePause : public nanoplat::GamePause {
 public:
    void pause(const std::string&, unsigned) override {}
    void resume() override {}
    void resumeTarget(const std::string&) override {}
    bool held(const std::string&) override { return false; }
    void abandon(bool) override {}
    void stopping() override {}
    void resumeKept() override {}
    bool letRun(int) override { return true; }     // no game is ever held here
    bool waitSent(int) override { return true; }   // and no request waits
    bool closeAsksFirst() const override { return true; }
    void closeGame(const std::string&) override {}
    void recover() override {}
};

class NoExternalPads : public nanoplat::ExternalPads {
 public:
    bool available() override { return false; }
    std::vector<nanoplat::ExternalPad> list() override { return {}; }
    bool read(std::vector<nanoplat::ExternalPad>* out) override {
        out->clear();
        return false;
    }
    bool assign(int, int) override { return false; }
    bool vibrate(int) override { return false; }
    int lastVibrateSeq() const override { return -1; }
    bool identify(bool) override { return false; }
    const char* pressedKey() const override { return ""; }
    const char* vibratedKey() const override { return ""; }
    bool needsControllerEnable() const override { return false; }
};

// The app's private folder, "--state-dir=<folder>". There is no default: the store's own default names
// Linux's folders.
std::string stateDir(const nanoplat::PlatformArgs& args) {
    static const std::string kFlag = "--state-dir=";
    for (int i = 1; i < args.argc && args.argv; ++i) {
        const std::string a = args.argv[i] ? args.argv[i] : "";
        if (a.compare(0, kFlag.size(), kFlag) == 0) return a.substr(kFlag.size());
    }
    return std::string();
}

}  // namespace

std::unique_ptr<nanoplat::Platform> nanoplat::createPlatform(const PlatformArgs& args) {
    const std::string dir = stateDir(args);
    if (dir.empty() || dir[0] != '/') {
        ALOG(LOG_ERROR, "NanoAndroid", "no --state-dir=<folder>");
        return nullptr;
    }
    nanocompat::InitOptions store;
    store.persistFile = dir + "/persist.props";
    store.runDir = dir + "/run-props";
    store.watch = true;
    std::string err;
    if (!nanocompat::init(store, &err)) {
        ALOG(LOG_ERROR, "NanoAndroid", "settings: %s", err.c_str());
        return nullptr;
    }
    auto platform = std::make_unique<Platform>();
    platform->launcher = std::make_unique<NoLauncher>();
    platform->audio = std::make_unique<NoAudio>();
    platform->volumes = std::make_unique<NoVolumes>();
    platform->power = std::make_unique<NoPower>();
    platform->actions = std::make_unique<NoSystemActions>();
    platform->input = std::make_unique<NoInput>();
    platform->net = std::make_unique<NoNetwork>();
    platform->boot = std::make_unique<NoBoot>();
    platform->caps = std::make_unique<NoCapabilities>();
    platform->settings = std::make_unique<NoSettings>();
    platform->emulators = std::make_unique<NoEmulators>();
    platform->pause = std::make_unique<NoGamePause>();
    platform->pads = std::make_unique<NoExternalPads>();
    return platform;
}
