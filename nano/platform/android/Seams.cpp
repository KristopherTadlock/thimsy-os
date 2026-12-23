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

// The Android app's seams (platform/seams), all "not available" for now (AL-02), except the names of the
// storage folders, which are Android's on every Android. Each one leaves this file for a file of its own
// when its pull request brings the real thing (docs/android-launcher/README.md).
#include <string>
#include <vector>

#include "NanoWriteBufferCap.h"
#include "platform/seams/Apps.h"
#include "platform/seams/BtPairing.h"
#include "platform/seams/ButtonMapPaths.h"
#include "platform/seams/Clock.h"
#include "platform/seams/ControlCenter.h"
#include "platform/seams/Debug.h"
#include "platform/seams/DeviceInfo.h"
#include "platform/seams/Dock.h"
#include "platform/seams/EmulatorPaths.h"
#include "platform/seams/FactoryReset.h"
#include "platform/seams/FileOps.h"
#include "platform/seams/GameMenu.h"
#include "platform/seams/HotkeyPaths.h"
#include "platform/seams/Http.h"
#include "platform/seams/Hud.h"
#include "platform/seams/Keyboards.h"
#include "platform/seams/LaunchWatch.h"
#include "platform/seams/MenuFeed.h"
#include "platform/seams/MonitorModes.h"
#include "platform/seams/OverlayLaunch.h"
#include "platform/seams/OverlayLayer.h"
#include "platform/seams/PadOpen.h"
#include "platform/seams/Panels.h"
#include "platform/seams/Pdf.h"
#include "platform/seams/PerfMode.h"
#include "platform/seams/Radios.h"
#include "platform/seams/RgbFollow.h"
#include "platform/seams/SecondScreen.h"
#include "platform/seams/SetupInstall.h"
#include "platform/seams/ShaderCompile.h"
#include "platform/seams/ShareSecrets.h"
#include "platform/seams/StorageNames.h"
#include "platform/seams/StorePaths.h"
#include "platform/seams/SyncthingPaths.h"
#include "platform/seams/TouchViz.h"
#include "platform/seams/Updater.h"
#include "platform/seams/UsbTransfer.h"
#include "platform/seams/WifiConfig.h"
#include "platform/seams/WriteBuffer.h"

namespace nanoseam {

namespace storage {
const Names& names() { return androidNames(); }
}  // namespace storage

namespace apps {
void forceStop(const std::string&) {}
int forceStopWithin(const std::string&, int) { return -1; }
void allowAllFilesAccess(const std::string&) {}
void launchReplacing(const std::string&, const std::string&) {}
void launchOnDisplay(const std::string&, const std::string&, int) {}
bool appPresent(const std::string&) { return false; }
const char* plainAppIntentFile() { return ""; }
void refreshImageApps() {}
void waitWhileAppRefreshes(const std::string&) {}
}  // namespace apps

namespace btpair {
bool setDiscoverable(int) { return false; }
bool confirmInbound(const std::string&, int, bool) { return false; }
bool pairWithPin(const std::string&, const std::string&) { return false; }
}  // namespace btpair

void buttonMapPaths(android::bmap::ReaderPaths*) {}
bool axisTriggerHotkeys() { return false; }

namespace sysclock {
void setTimeManually(long long) {}
bool setFromInternet() { return false; }
void setTimeZoneManually(const std::string&) {}
void setAutoTimeZone(const std::string&) {}
void setTimeZone(const std::string&) {}
}  // namespace sysclock

namespace controlcenter {
bool readVolume(Volume*) { return false; }
void setVolume(int) {}
bool readPanelVolumes(int, int, int*, int*) { return false; }
void setPanelVolumes(int, int) {}
std::string backlightName(bool) { return std::string(); }
std::string touchName(bool) { return std::string(); }
bool canScreenshot() { return false; }
void screenshot() {}
}  // namespace controlcenter

namespace debug {
bool passwordSet() { return false; }
bool setPassword(const std::string&) { return false; }
const char* helpText(const char*) { return nullptr; }
void setPasswordSetForTest(bool) {}
}  // namespace debug

namespace deviceinfo {
SystemLines systemLines() { return {}; }
std::vector<StoragePlace> storagePlaces() { return {}; }
std::vector<BlockMount> writeBufferMounts() { return {}; }
GpuReading readGpu() { return {}; }
int socTempC() { return -1; }
int gpuTempC() { return -1; }
BatteryReading readBattery() { return {}; }
std::string boardStopModel() { return std::string(); }
}  // namespace deviceinfo

namespace dock {
bool heldAwakeForDock() { return false; }
Facts facts() { return {}; }
}  // namespace dock

bool scummvmListsGames(const std::string&) { return false; }
std::string scummvmIniPath(const std::string&) { return std::string(); }
bool scummvmGone(const std::string&) { return false; }
bool drasticFolderRows() { return false; }
std::string drasticDataDir() { return std::string(); }
std::string drasticCheatsDir() { return std::string(); }
const char kDrasticDataFolderDesc[] = "";
const char kDrasticCheatsFolderDesc[] = "";
std::string seedlessDataDir() { return std::string(); }
void dsLayoutPlaces(const std::string&, android::nanodsl::Places*) {}
std::string contentExtensions(const std::string&, const std::string&) { return std::string(); }
void biosLayout(android::nanobios::Layout*) {}
std::string biosManifestDir() { return std::string(); }
bool romSeedInstalled(const std::string&) { return false; }
bool romSeedWriterOnPlatform(const std::string&) { return false; }
std::string romSeedSettingsFile(const std::string&) { return std::string(); }
bool romSeedPlainFolders(const std::string&) { return false; }
std::string romSeedVersionNoteFile(const std::string&) { return std::string(); }
bool romSeedReady() { return false; }
bool romFoldersReady() { return false; }
std::string retroarchDefaultSaveDir() { return std::string(); }
std::string retroarchDefaultStateDir() { return std::string(); }

namespace factoryreset {
void request() {}
bool restoreDefaultsErases() { return false; }
}  // namespace factoryreset

namespace fileops {
bool makeDirs(const std::string&, const Options&) { return false; }
bool removeTree(const std::string&, const Options&) { return false; }
bool moveTo(const std::string&, const std::string&, const Options&) { return false; }
bool fixOwnership(const std::string&, Owner, bool, const Options&) { return false; }
}  // namespace fileops

bool gameMenuActionPresent() { return false; }
bool runGameMenuAction() { return false; }

std::vector<std::string> hotkeyProfileDirs() { return {}; }
bool hotkeyAndroidEmulatorFiles() { return false; }
std::vector<std::string> hotkeyLaunchRoots() { return {}; }
std::set<std::string> hotkeyRunningEmulators() { return {}; }
std::pair<std::string, std::string> hotkeyShaderCopy() { return {}; }

namespace http {
Response get(const Request&, std::string*, int64_t, const CancelFn&) { return {}; }
Response stream(const Request&, const ChunkFn&, int64_t, const CancelFn&) { return {}; }
Response download(const Request&, const std::string&, const ProgressFn&, const CancelFn&, int64_t) { return {}; }
}  // namespace http

namespace hud {
bool present() { return false; }
bool take(Step*) { return false; }
}  // namespace hud

namespace keyboards {
bool select(const std::string&) { return false; }
std::string currentLine() { return std::string(); }
std::string enabledList() { return std::string(); }
void reset() {}
std::string defaultId() { return std::string(); }
}  // namespace keyboards

namespace launchwatch {
Signals current() { return {}; }
LiveFacts liveFacts(const std::string&, int) { return {}; }
std::string drawn() { return std::string(); }
}  // namespace launchwatch

bool menuFeedPresent() { return false; }
void menuFeedStandby(bool) {}
int menuFeedFd() { return -1; }
size_t readMenuFeed(std::vector<struct input_event>*, std::vector<int>*) { return 0; }

namespace monitormodes {
bool displayCommand(const char*, const std::string&, std::string* out) {
    if (out) *out = "Error: not available\n";
    return false;
}
bool renderTick() { return false; }
bool busy() { return false; }
}  // namespace monitormodes

namespace overlaylaunch {
Closed closeForSwitch(std::string* why) {
    if (why) *why = "not available";
    return Closed::Refused;
}
bool start(const std::string&, const std::string&, std::string* why, bool) {
    if (why) *why = "not available";
    return false;
}
void giveUp(const std::string&) {}
bool startedDrawn(const std::string&) { return false; }
bool startedInFront(const std::string&, const std::string&) { return false; }
}  // namespace overlaylaunch

namespace overlaylayer {
bool available() { return false; }
bool create(const Spec&, Created* out) {
    if (out) *out = Created();
    return false;
}
bool ready() { return false; }
void show() {}
void hide(void* const*, size_t) {}
void setCrop(int, int, int, int, Visibility) {}
void setOpaque(bool) {}
bool present(void*, void*) { return false; }
Gate gamePauseGate() { return {}; }
void destroy() {}
}  // namespace overlaylayer

namespace padopen {
bool pending() { return false; }
std::optional<std::string> take() { return std::nullopt; }
}  // namespace padopen

namespace panels {
int builtIn() { return -1; }
}  // namespace panels

PdfDoc* pdfDocOpen(const std::string&, int* pageCount, PdfErr* err) {
    if (pageCount) *pageCount = 0;
    if (err) *err = PdfErr::Unsupported;
    return nullptr;
}
bool pdfDocRender(PdfDoc*, int, int, int, int, int*, int*, std::vector<uint8_t>*) { return false; }
void pdfDocClose(PdfDoc*) {}

namespace perf {
void applyMode(Mode) {}
void applyModeAndWait(Mode) {}
}  // namespace perf

namespace radios {
void resetRadios() {}
void setAirplaneMode(bool) {}
}  // namespace radios

namespace rgbfollow {
nanorgbfollow::GateDefaults gateDefaults() {
    nanorgbfollow::GateDefaults d;
    d.leds = false;
    return d;
}
bool screenOn() { return true; }
float screenLevel() { return 1.0f; }
bool rampHere() { return false; }
void publish(const std::string&) {}
}  // namespace rgbfollow

namespace secondscreen {
bool available() { return false; }
bool poll(State*) { return false; }
bool create(void*, void*, void*, Created* out) {
    if (out) *out = Created();
    return false;
}
bool owns(void*) { return false; }
void bind(void*) {}
bool present(void*, void*) { return false; }
void release() {}
}  // namespace secondscreen

// The firmware's first-boot work. An app has none, so it is ready and done at once.
namespace setupinstall {
void reset() {}
bool ready() { return true; }
void start() {}
bool done() { return true; }
std::string logPath() { return std::string(); }
void markProvisioned() {}
void markProvisionedEarly() {}
}  // namespace setupinstall

namespace shadercompile {
thimsy::shade::ShadeIo* io() { return nullptr; }   // no compile is ever started
thimsy::shade::ShadeConfig config() { return {}; }
bool claim() { return false; }
std::string rootPath(Root) { return std::string(); }
}  // namespace shadercompile

namespace sharesecrets {
std::string encode(const std::string&) { return std::string(); }
std::string decode(const std::string&) { return std::string(); }
std::string errorKey(int) { return std::string(); }
std::string mountRoot() { return std::string(); }
}  // namespace sharesecrets

bool hasDefaultStore() { return false; }
std::string defaultStoreDir() { return std::string(); }
std::vector<std::string> cardAliases(const std::string&) { return {}; }
std::string canonicalStorePath(const std::string& path, const std::string&) { return path; }

namespace syncthingpaths {
bool installed() { return false; }
std::string configXml() { return std::string(); }
std::string defaultFolderRoot() { return std::string(); }
std::string factoryDeviceName() { return std::string(); }
std::string canonicalFolderPath(const std::string& path) { return path; }
bool isSupportedFolderPath(const std::string&) { return false; }
bool isRemovableFolderPath(const std::string&) { return false; }
void prepareFolderDir(const std::string&) {}
std::string serviceProblem() { return "Syncthing is not available."; }
}  // namespace syncthingpaths

namespace touchviz {
bool nanoDraws() { return false; }
void setNanoDrawsForTest(bool) {}
}  // namespace touchviz

UpdateSource updateSource() { return {}; }
const char* updateNotFoundText() { return "No update files were found."; }
const char* updatePackageDir() { return ""; }
nano::OtaUnpackStatus updatePrepare(const std::string&, const std::function<bool()>&, const std::function<void(int)>&) {
    return {};
}
void updateDropPrepared() {}
void updateDropStale() {}
bool updateCheckOnline(nano::OtaUpdateInfo&) { return false; }
bool updateDownload(const nano::OtaUpdateInfo&, const std::function<void(int, const char*)>&) { return false; }
const char* updateDownloadedPackage() { return ""; }
void updateStage(const char*, const char*) {}
UpdateStageState updateStageState(int* percent, std::string* error) {
    if (percent) *percent = 0;
    if (error) *error = "not available";
    return UpdateStageState::Failed;
}
bool updateFinish() { return false; }
bool updateHoldAwake(bool) { return false; }
UpdateResult updateResult(std::string*) { return UpdateResult::None; }
void updateResultShown() {}

namespace usbtransfer {
bool nanoSetsGadget() { return false; }
void ensureOn() {}
int responderPid() { return 0; }
}  // namespace usbtransfer

namespace wificonfig {
bool joinWifiWithConfig(const std::string&, int, const std::string&, const IpConfig&) { return false; }
}  // namespace wificonfig

// Android looks after its own write buffer: nothing is set, and asking again would not help.
namespace writebuffer {
bool setCap(int64_t, int64_t) { return true; }
int64_t currentCap() { return android::writebuf::kIdleCap; }
}  // namespace writebuffer

}  // namespace nanoseam
