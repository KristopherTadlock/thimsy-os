/*
 * Copyright (C) 2026 GammaOS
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
 */

// GammaOS "System Update" (OTA) front-end for the PS3 XMB and Nintendo DSi themes.
//
// nano owns the online update check + download and draws it with the EXISTING themed
// dialog chrome (renderPs3Dialog for XMB, renderNdsDialog for DSi) by opening a dynamic
// dialog and reconfiguring it in place (the same pattern the uninstall / clear-data flows
// use). When the user confirms, nano hands off to the gammaos-ota native flasher, which
// stops the framework and writes the partitions and draws its OWN themed flashing screens
// (it reads sys.gammaos.ota.theme, set here).
//
// Handoff / display ownership: nano renders the home directly on the DRM/KMS panel (DRM
// master), while gammaos-ota renders a SurfaceFlinger EGL surface. The two cannot own the
// panel at once, so nano must exit (releasing DRM master via process teardown) before the
// flasher's surface is visible. The handoff therefore sets the OTA props +
// sys.gammaos.nano.start_ota=1 then _exit(0); an init rule in gammaos-nano.rc starts
// gammaos-ota once init.svc.gammaos-nano=stopped (the same handshake the app-launch overlay
// uses), guaranteeing DRM is released first. We do NOT use the app-launch path
// (launch_app / mExitRequested), which shows a "Loading..." screen and blocks up to 10s
// waiting for sys.gammaos.nano.app_launched (never set for a native service).
//
// Threading: the check/download run on a detached worker; the render loop and input run on
// the same NanoMenu thread (otaFlowTick from render(), otaDialogAccept from ps3XmbSelect).
// All worker<->UI state is guarded by mOtaMutex, and a generation counter (mOtaGen, bumped
// under the lock on every spawn/cancel) ensures a stale worker from a cancelled-then-
// re-entered flow publishes nothing (mOtaProgress is advisory only).
//
// The platform's half (where the files are, the unpack, the hand-off above, the wakelock) is the
// Updater seam (platform/seams/Updater.h; CU-UPDATER): Android's is the code described here,
// moved unchanged into platform/firmware/Updater.cpp; Linux's installs an A/B update file through
// thimsy-session and thimsy-update and restarts the device itself (updateFinish false).

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoOtaCheck.h"
#include "NanoOtaRules.h"
#include "platform/seams/Updater.h"
#include "platform/seams/DeviceInfo.h"
#include "NanoJson.h"
#include "NanoMenuDrm.h"
#include "NanoI18n.h"

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <unistd.h>
#include <utils/SystemClock.h>
#include <fcntl.h>
#include <cerrno>
#include <dirent.h>
#include <sys/stat.h>
#include <algorithm>

#include <cutils/properties.h>
#include <utils/Log.h>

namespace android {

// The update check's message, translated: its fixed sentences by key, the two that carry a number
// through their format.
static std::string otaErrorShown(const std::string& e) {
    int n = 0;
    char buf[256];
    if (sscanf(e.c_str(), "The update server could not be reached (network error %d).", &n) == 1) {
        snprintf(buf, sizeof(buf), trDyn("The update server could not be reached (network error %d)."), n);
        return buf;
    }
    if (sscanf(e.c_str(), "The update server returned an error (HTTP %d).", &n) == 1) {
        snprintf(buf, sizeof(buf), trDyn("The update server returned an error (HTTP %d). Try again later."), n);
        return buf;
    }
    return trDyn(e.c_str());
}

namespace {

// mOtaStage values.
enum {
    OTA_CHECKING = 0,   // querying the server (info dialog, no buttons)
    OTA_UPTODATE,       // result: already current (info dialog, OK)
    OTA_AVAIL,          // result: an update exists (confirm dialog, Cancel/Install)
    OTA_ERROR,          // result: check/download failed (info dialog, OK)
    OTA_DOWNLOADING,    // downloading the package (info dialog, live %)
    OTA_BROWSE,         // storage media: pick a package (chooser dialog of *.zip)
    OTA_BROWSE_PEEK,    // reading the selected package's manifest (info dialog)
    OTA_BROWSE_CONFIRM, // confirm install of the selected package (Cancel/Install)
    OTA_PREPARING,      // flasher is pre-staging in the background; nano shows "Preparing... %"
    OTA_ASK,            // the platform asks before it goes on (updateStageState's Ask: Cancel/Install)
    OTA_RESTARTING,     // the platform installs at the next boot: nano restarts the device (Linux)
    OTA_BOARD_STOP,     // the card is for another device: nano says so and powers off (boardStopTick)
};

constexpr int64_t kBoardStopShowMs = 10000;   // how long "This card is for ..." stays up before the power-off
constexpr int64_t kBoardStopRetryMs = 15000;  // a power-off the platform did not carry out is asked for again
constexpr int64_t kRestartRetryMs = 15000;    // and so is the restart into an installed update
int64_t sRestartAskedMs = 0;                  // render thread only: when that restart was last asked for

std::string humanSize(uint64_t bytes) {
    char buf[32];
    double b = static_cast<double>(bytes);
    if (b >= 1024.0 * 1024.0 * 1024.0)
        snprintf(buf, sizeof(buf), "%.2f GB", b / (1024.0 * 1024.0 * 1024.0));
    else if (b >= 1024.0 * 1024.0)
        snprintf(buf, sizeof(buf), "%.1f MB", b / (1024.0 * 1024.0));
    else if (b >= 1024.0)
        snprintf(buf, sizeof(buf), "%.0f KB", b / 1024.0);
    else
        snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    return buf;
}

std::string otaDownloadingBody(int pct) {
    char b[256];
    snprintf(b, sizeof(b), trDyn("Downloading update...  %d%%\nDo not turn off the power."), pct);
    return b;
}

std::string otaCopyingBody(int pct) {
    char b[256];
    snprintf(b, sizeof(b), trDyn("Copying the update package...  %d%%"), pct);
    return b;
}

// Package unpacks and removals of kOtaPackageDir run one at a time, off the render thread.
std::mutex sUnpackMu;
std::atomic<uint64_t> sUnpackSeq{0};   // bumped as each unpack starts to use the folder (under sUnpackMu)

// Remove the unpacked package once no unpack is running, unless a newer one has started since
// this was asked for (that one owns the folder now).
void otaDropUnpackedAsync() {
    const uint64_t seq = sUnpackSeq.load();
    std::thread([seq]() {
        std::lock_guard<std::mutex> lk(sUnpackMu);
        if (sUnpackSeq.load() == seq) nanoseam::updateDropPrepared();
    }).detach();
}

std::string otaPreparingBody(int pct) {
    char b[256];
    snprintf(b, sizeof(b), trDyn("Preparing update...  %d%%\nDo not turn off the power."), pct);
    return b;
}

// fmt has one %s.
std::string otaFmt(const char* fmt, const std::string& a) {
    char b[512];
    snprintf(b, sizeof(b), fmt, a.c_str());
    return b;
}

} // namespace

// Open / reconfigure the shared PS3 dialog (mPs3Dlg*) as a plain dynamic dialog so it
// renders through the existing themed chrome. type: 0 = info (single OK), 3 = confirm
// (Cancel/Install). An in-place reconfigure (dialog already up) keeps the open animation.
void NanoMenu::otaSetDialog(const char* title, const std::string& body,
                            const std::vector<std::string>& opts, int type, int defSel) {
    const bool wasActive = mPs3DlgActive;
    mPs3DlgOptions.clear();
    mPs3DlgSwatch.clear();
    mPs3DlgSlider = false; mPs3DlgKind = 0;
    mPs3DlgType = type;
    mPs3DlgThemeKey = 0;
    mPs3DlgBinding = nullptr;
    mPs3DlgTitle = title;
    mPs3DlgBody = body;
    for (const std::string& o : opts) {
        mPs3DlgOptions.push_back(o);
        mPs3DlgSwatch.push_back(-1);
    }
    mPs3DlgSel = defSel;
    mPs3DlgOrigSel = defSel;
    mPs3DlgActive = true;
    mPs3DlgBlurValid = false;
    if (!wasActive) mPs3DlgAnim = 0.0f;   // fresh open animates; in-place reconfigure stays up
    mDisplayDirty = true;
}

// True while the storage-media package browser (the *.zip chooser list) is on screen. The DSi
// theme uses this to render it as the vertical glossy LIST (renderNdsSidePanel) instead of a modal
// with horizontal buttons, which mangles a single long "systest.zip (1.67 GB)" label.
bool NanoMenu::otaInBrowse() const {
    return mOtaFlowActive && mOtaStage == OTA_BROWSE;
}

// True on a non-interactive OTA PROGRESS screen (auto-advancing: querying the server,
// downloading the package, reading the selected package, or pre-staging/preparing). These
// screens must NOT draw a confirm/OK button (DSi) or an "OK" footer hint (XMB) - there is
// nothing for the user to act on and a stray press is already swallowed by otaDialogAccept.
// The RESULT/info dialogs (OTA_UPTODATE / OTA_ERROR) and the confirm dialogs (OTA_AVAIL /
// OTA_BROWSE_CONFIRM) are NOT in this set and keep their buttons; likewise non-OTA 0-option
// info dialogs (System Information, network status, App/ROM Info) are unaffected since the
// OTA flow is not active for them.
bool NanoMenu::otaInBrowseConfirm() const {
    return mOtaFlowActive && mOtaStage == OTA_BROWSE_CONFIRM;
}

bool NanoMenu::otaInProgress() const {
    return mOtaFlowActive &&
           (mOtaStage == OTA_CHECKING || mOtaStage == OTA_DOWNLOADING || mOtaStage == OTA_PREPARING ||
            mOtaStage == OTA_RESTARTING || mOtaStage == OTA_BOARD_STOP);
}

// The copy of a storage-media package can take minutes, so unlike the steps above it can be
// cancelled (its dialog's Cancel, B), and a power press or the lid cancels it and sleeps.
bool NanoMenu::otaCopying() const {
    return mOtaFlowActive && mOtaStage == OTA_BROWSE_PEEK;
}

void NanoMenu::otaCancelCopy() {
    if (!otaCopying()) return;
    ALOGI("NanoMenu: update package copy cancelled");
    otaEndFlow();   // the worker sees the new generation, stops and removes the partial copy
}

// Keep the device awake while an update is being checked, downloaded, read or prepared. The menu
// side (idle timeout, power short press, lid) already refuses to sleep on these screens; the kernel
// wakelock also covers a sleep the framework starts on its own (the lid on a SurfaceFlinger home, a
// power press nano does not grab), so a suspend can never stall a download or the flasher's
// staging. A named wakelock outlives the process, so it is dropped at the handoff and at startup.
// Runs every menu frame from idleSleepTick, before any of its early returns.
void NanoMenu::otaSleepGuardTick() {
    // The package copy holds the wakelock (a suspend the framework starts would stall it) but not
    // the screen: a power press or the lid cancels it instead (otaCancelCopy).
    const bool busy = otaInProgress();
    static bool sBusyShown = false;
    if (busy != sBusyShown) {
        sBusyShown = busy;
        // The screen stays on too: PhoneWindowManager ignores a short power press while this is set
        // (on this home the framework owns the power key unless nano grabs input). Left set through
        // the handoff to the flasher, which stops the framework; nano clears it at startup.
        property_set("sys.gammaos.nano.ota_busy", busy ? "1" : "0");
    }
    const bool want = busy || otaCopying();
    if (want == mOtaWakeLockHeld) return;
    const bool held = nanoseam::updateHoldAwake(want);   // Android: the nano_ota wakelock
    if (!held && want) {
        ALOGE("NanoMenu: could not hold the nano_ota wakelock (errno %d)", errno);
    } else {
        ALOGI("NanoMenu: OTA %s - %s the nano_ota wakelock",
              want ? "in progress" : "idle", want ? "holding" : "released");
    }
    // Remember the wanted state even on a failed hold so this does not retry every frame; the
    // menu-side sleep guards still apply.
    mOtaWakeLockHeld = want;
}

// Called from the parked screen-off loop. The screen must not go off while an update is being
// checked, downloaded, read or prepared: the power press is refused (PhoneWindowManager, the
// ota_busy property), and this is the backstop for anything else that turns it off (the lid,
// a power press before the flag was seen). It also keeps the flow moving: the parked loop never
// runs the steps that hand over to the flasher. Asks init to wake the screen (KEYCODE_WAKEUP),
// at most every 2 s; the loop resumes when sys.screen.state flips back on.
void NanoMenu::otaScreenOffTick() {
    if (otaCopying()) {   // the framework turned the screen off: stop the copy and let it sleep
        otaCancelCopy();
        otaSleepGuardTick();
        return;
    }
    if (!otaInProgress()) return;
    static int64_t sLastWakeMs = 0;
    const int64_t now = android::uptimeMillis();
    if (now - sLastWakeMs < 2000) return;
    sLastWakeMs = now;
    ALOGI("NanoMenu: screen went off during a system update - waking it");
    property_set("sys.gammaos.nano.dowake", "1");
}

// After a restart into an update, one notice of how it went (W40-D15d, CU-W40-D15-4): Linux's
// thimsy-session writes the result at Nano's first frame, so this looks every 3 s for the first
// 5 minutes of this process, and shows it as System Update's result dialog once the home has
// nothing else up. The platform remembers it was shown, so a return from a game does not show it
// again. Android's seam says None: its flasher's own screens said how it went.
void NanoMenu::otaResultNoticeTick() {
    constexpr int kOtaResultPolls = 100;
    if (mOtaResultDone) return;
    const int64_t now = android::uptimeMillis();
    if (mOtaResultPollMs != 0 && now - mOtaResultPollMs < 3000) return;
    mOtaResultPollMs = now;
    std::string version;
    const nanoseam::UpdateResult r = nanoseam::updateResult(&version);
    if (r == nanoseam::UpdateResult::None) {
        if (++mOtaResultPolls >= kOtaResultPolls) mOtaResultDone = true;
        return;
    }
    // Wait for the home: not over the boot screen, the setup wizard, a dialog, the Quick Menu, a
    // pop-up of its own, or anything else that owns the buttons (ndsInModal, on every theme: an option
    // chooser, the keyboard, a player, the search, a wizard). The dialog would open under or over it
    // and its OK would go to the other. The result stays unread (not counted as a poll) until then.
    if (mBootScreenActive || mSetupWizardActive || mOverlayMode || mPromptStandalone || mPs3DlgActive ||
        quickMenuOpen() || ndsInModal())
        return;
    char body[512];
    if (r == nanoseam::UpdateResult::Installed) {
        if (!version.empty())
            snprintf(body, sizeof(body), trDyn("Thimsy %s is installed."), version.c_str());
        else
            snprintf(body, sizeof(body), "%s", trDyn("The system update is installed."));
    } else if (r == nanoseam::UpdateResult::NotInstalled && !version.empty()) {
        snprintf(body, sizeof(body), "%s",
                 trDyn("The update was not installed because its files were changed. Nothing else was changed."));
    } else if (!version.empty()) {
        snprintf(body, sizeof(body), trDyn("The update to Thimsy %s did not start. Your old version is back."),
                 version.c_str());
    } else {
        snprintf(body, sizeof(body), "%s", trDyn("The update could not start. The system was not changed."));
    }
    ALOGI("NanoMenu: update result after the restart: %s", body);
    mOtaFlowActive = true;
    mOtaStage = OTA_UPTODATE;   // a result dialog: OK ends the flow
    otaSetDialog("System Update", body, std::vector<std::string>{"OK"}, 0, 0);
    nanoseam::updateResultShown();
    mOtaResultDone = true;
}

// A boot card on a device it was not made for (W40-D16b, CU-W40-D16-2). Linux's S04board found the
// device does not match the card and the card's family enforces the board check (a Linux card boots
// only on a perfect device match, owner 2026-11-29), so nothing may start: Quick Resume was skipped
// (threadLoop), and once the boot screen is gone this dialog takes the screen with no buttons, as
// the update's Restarting dialog does (otaInProgress: B, the power short press, the lid and the idle
// sleep are refused; a power hold still opens the power menu). It counts down kBoardStopShowMs, then
// powers off through the menu's own path. The platform's power-off returns at once (NanoPlatform.h
// powerAction; Linux asks thimsy-session), so a request that was not carried out is asked for again
// every kBoardStopRetryMs: the notice has no buttons and must not be the last thing that happens.
// The session ignores a second request while its shutdown runs. The seam says "" on Android and the
// host, so this never shows there.
void NanoMenu::boardStopTick() {
    if (mBoardStopModel.empty() || mOverlayMode) return;
    const int64_t now = android::uptimeMillis();
    if (mBoardStopOffAtMs == 0) {
        if (mBootScreenActive) return;   // over the home, never under the boot screen
        if (mPs3DlgActive) closePs3Dialog(false);
        mBoardStopOffAtMs = now + kBoardStopShowMs;
        ALOGW("NanoMenu: this card is for %s, not this device: powering off", mBoardStopModel.c_str());
        mOtaFlowActive = true;
        mOtaStage = OTA_BOARD_STOP;
    } else if (now >= mBoardStopOffAtMs) {
        mBoardStopOffAtMs = now + kBoardStopRetryMs;   // still here then: ask again
        prepareShutdown("shutdown");
        return;
    }
    const int secs = (int)((mBoardStopOffAtMs - now + 999) / 1000);
    char body[512];
    snprintf(body, sizeof(body), trDyn("This card is for %s and can't start on this device.\nPowering off in %d s."),
             mBoardStopModel.c_str(), secs);
    if (!mPs3DlgActive || mPs3DlgBody != body)
        otaSetDialog("Wrong Device", body, std::vector<std::string>(), /*info*/0, 0);
}

// End the flow and dismiss the dialog. Bumps mOtaGen so any in-flight worker abandons.
void NanoMenu::otaEndFlow() {
    {
        std::lock_guard<std::mutex> lk(mOtaMutex);
        ++mOtaGen;
        mOtaWorkerDone = false;
    }
    // A package unpacked from storage media is not kept once the flow is left without
    // installing it. Once the flasher has it (Preparing) it is the flasher's to delete.
    if (mOtaStage == OTA_BROWSE || mOtaStage == OTA_BROWSE_PEEK || mOtaStage == OTA_BROWSE_CONFIRM ||
        mOtaStage == OTA_ASK || mOtaStage == OTA_ERROR)
        otaDropUnpackedAsync();
    mOtaFlowActive = false;
    mPs3DlgActive = false;
    mPs3DlgBlurValid = false;
    mDisplayDirty = true;
}

// ---- Storage-media file browser (nano owns the panel; hands off only at Install) ----------

// Scan the usual drop locations for GammaOS update *.zip packages. Worker-thread safe: fills
// only `out` (no member access besides the file-local humanSize). Newest first, so a just-copied
// package is at the top; what is listed is NanoOtaRules.h's.
void NanoMenu::scanOtaZips(std::vector<OtaFileEntry>& out) const {
    out.clear();
    std::vector<nanoota::UpdateFile> found;
    // The platform's folders and file ending (Android: *.zip in /sdcard, /sdcard/Download and
    // /data/gammaos_ota; Linux: *.update.tar on the card and drives).
    const nanoseam::UpdateSource src = nanoseam::updateSource();
    for (const std::string& d : src.dirs) {
        DIR* dir = opendir(d.c_str());
        if (!dir) continue;
        struct dirent* e;
        while ((e = readdir(dir)) != nullptr) {
            nanoota::UpdateFile f;
            f.name = e->d_name;
            if (!nanoota::offered(f.name, src.suffix)) continue;
            f.path = d + "/" + f.name;
            struct stat st;
            if (stat(f.path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            f.size = (uint64_t)st.st_size;
            f.mtime = (int64_t)st.st_mtime;
            found.push_back(std::move(f));
        }
        closedir(dir);
    }
    for (const nanoota::UpdateFile& f : nanoota::listed(std::move(found))) {
        std::string label = f.name;
        if (f.size > 0) label += "  (" + humanSize(f.size) + ")";
        out.push_back(OtaFileEntry{ f.path, label, f.size });
    }
}

// Read manifest.json of an unpacked package (pkgDir) and pull out the version + a partition
// summary for the confirm screen. Worker-thread safe. False if there is no version.
bool NanoMenu::peekOtaManifest(const std::string& pkgDir, std::string& ver,
                               std::string& parts) const {
    ver.clear(); parts.clear();
    FILE* fp = fopen((pkgDir + "/manifest.json").c_str(), "re");
    if (!fp) return false;
    std::string json;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        json.append(buf, n);
        if (json.size() > 65536) break;   // manifests are tiny; cap the read
    }
    fclose(fp);
    njson::Value root;
    if (!njson::parse(json, &root) || !root.isObject()) return false;
    ver = root.getString("version");
    if (ver.empty()) return false;
    const njson::Value* pv = root.find("partitions");
    if (pv && pv->isArray()) {
        for (const njson::Value& p : pv->arr) {
            std::string nm = p.getString("name");
            std::string ty = p.getString("type");
            const njson::Value* sz = p.find("size");
            const double d = (sz && sz->isNumber()) ? sz->asNumber() : 0.0;
            const uint64_t bytes = (d > 0.0 && d < 1.8e19) ? (uint64_t)d : 0;
            if (nm.empty()) continue;
            if (!parts.empty()) parts += "\n";
            parts += nm;
            if (!ty.empty()) parts += " (" + ty + ")";
            if (bytes > 0) parts += "  " + humanSize(bytes);
        }
    }
    return true;
}

// Storage-media entry: scan off-thread, show a "scanning" dialog; otaFlowTick shows the list.
void NanoMenu::otaBrowseInit() {
    mOtaFlowActive = true;
    mOtaStage = OTA_BROWSE;
    mOtaSelectedZip.clear();
    mOtaBrowseFiles.clear();
    uint32_t myGen;
    {
        std::lock_guard<std::mutex> lk(mOtaMutex);
        myGen = ++mOtaGen;
        mOtaWorkerDone = false;
    }
    otaSetDialog("System Update", "Looking for update packages on storage media...",
                 std::vector<std::string>(), /*info*/0, 0);
    std::thread([this, running = mWorkerExit.enter(), myGen]() {
        std::vector<OtaFileEntry> files;
        scanOtaZips(files);
        if (mWorkerExit.quitting()) return;   // ~NanoMenu
        std::lock_guard<std::mutex> lk(mOtaMutex);
        if (myGen != mOtaGen) return;   // superseded / cancelled: publish nothing
        mOtaBrowseFiles = std::move(files);
        mOtaWorkerOk = true;
        mOtaWorkerDone = true;
        FrameFlag::wake();   // otaFlowTick shows it on the next frame
    }).detach();
}

// (Re)show the discovered packages as a themed chooser dialog (reuses the scrolling list chrome).
void NanoMenu::otaBrowseShowList() {
    if (mOtaStage == OTA_BROWSE_CONFIRM) otaDropUnpackedAsync();   // Cancel or B on the confirm
    mOtaStage = OTA_BROWSE;
    std::vector<std::string> opts;
    opts.reserve(mOtaBrowseFiles.size());
    for (const OtaFileEntry& f : mOtaBrowseFiles) opts.push_back(f.label);
    otaSetDialog("System Update", "Select an update package.", opts, /*chooser*/1, 0);
}

// A on a package in the list: copy it into the private package folder off-thread and read its
// manifest there, then otaFlowTick shows the confirm. What is confirmed is the copy, and the copy
// is what gets flashed. (The package carries no signature yet: that needs a signing key
// infrastructure Thimsy does not have; the flasher checks each image against manifest.json.)
void NanoMenu::otaBrowseSelect() {
    mOtaStage = OTA_BROWSE_PEEK;
    mOtaProgress.store(0);
    std::string zip = mOtaSelectedZip;
    uint32_t myGen;
    {
        std::lock_guard<std::mutex> lk(mOtaMutex);
        myGen = ++mOtaGen;
        mOtaWorkerDone = false;
        mOtaPeekVersion.clear();
        mOtaPeekParts.clear();
        mOtaError.clear();
    }
    otaSetDialog("System Update", otaCopyingBody(0), std::vector<std::string>{"Cancel"}, /*info*/0, 0);
    std::thread([this, running = mWorkerExit.enter(), myGen, zip]() {
        std::lock_guard<std::mutex> ul(sUnpackMu);
        auto stale = [this, myGen]() {
            if (mWorkerExit.quitting()) return true;   // ~NanoMenu: the copy stops
            std::lock_guard<std::mutex> lk(mOtaMutex);
            return myGen != mOtaGen;
        };
        // Cancelled while it waited for another package's copy to stop. The folder may already hold the
        // package chosen after this one (the waiting workers take their turn in any order), with its
        // confirm on screen: leave it alone.
        if (stale()) return;
        sUnpackSeq.fetch_add(1);
        mOtaProgress.store(0);   // a copy that was still stopping may have written its own
        std::string ver, parts, err;
        const nano::OtaUnpackStatus st = nanoseam::updatePrepare(zip, stale, [this](int p) {
            mOtaProgress.store(p);
            FrameFlag::wakeThrottled();
        });
        if (st.result == nano::OtaUnpackResult::NoSpace) {
            char b[256];
            snprintf(b, sizeof(b), trDyn("Not enough space to verify the update: %s needed, %s free."),
                     humanSize(st.needBytes).c_str(), humanSize(st.freeBytes).c_str());
            err = b;
        } else if (st.result == nano::OtaUnpackResult::Invalid && !st.error.empty()) {
            err = trDyn(st.error.c_str());   // Linux: a whole file, but for another device
        }
        const bool ok = st.result == nano::OtaUnpackResult::Ok &&
                        peekOtaManifest(nanoseam::updatePackageDir(), ver, parts);
        bool publish;
        {
            std::lock_guard<std::mutex> lk(mOtaMutex);
            publish = myGen == mOtaGen;
            if (publish) {
                mOtaPeekVersion = ver;
                mOtaPeekParts = parts;
                mOtaError = err;
                mOtaWorkerOk = ok;
                mOtaWorkerDone = true;
            }
        }
        if (!publish || !ok) nanoseam::updateDropPrepared();
        if (publish) FrameFlag::wake();   // otaFlowTick shows it on the next frame
    }).detach();
}

// Show the themed Install/Cancel confirm with the peeked version + partitions.
void NanoMenu::otaBrowseConfirm() {
    mOtaStage = OTA_BROWSE_CONFIRM;
    std::string ver, parts;
    {
        std::lock_guard<std::mutex> lk(mOtaMutex);
        ver = mOtaPeekVersion;
        parts = mOtaPeekParts;
    }
    // Keep the confirm body short: the DSi message box only fits ~4 lines before it marquee-scrolls
    // (which crowds the title). The "do not turn off the power" warning lives on the flasher's own
    // FLASHING screen, so it is not repeated here.
    std::string body = otaFmt(trDyn("Version %s"), ver) + "\n";
    if (!parts.empty()) body += parts + "\n";
    body += trDyn("Install now? The system will restart.");
    otaSetDialog("System Update", body,
                 std::vector<std::string>{"Cancel", "Install"}, /*confirm*/3, 0);
}

// Entry from the "System Update" method chooser (option 0 = Internet, 1 = Storage Media). With
// online updates off (nano::kOnlineOtaEnabled) the chooser is skipped and every entry is Storage
// Media.
void NanoMenu::startOtaFlow(bool internet) {
    if (!internet || !nano::kOnlineOtaEnabled) {
        // Update via Storage Media: browse + confirm ENTIRELY inside nano (nano keeps the
        // DRM panel); we hand off to the flasher only when the user commits to Install. Drop
        // any stale package so a later handoff can't auto-flash the wrong thing.
        otaDropUnpackedAsync();
        otaBrowseInit();
        return;
    }

    // Update via Internet: query the server off-thread and show a themed "checking" dialog.
    mOtaFlowActive = true;
    mOtaStage = OTA_CHECKING;
    mOtaProgress.store(0);
    uint32_t myGen;
    {
        std::lock_guard<std::mutex> lk(mOtaMutex);
        myGen = ++mOtaGen;
        mOtaWorkerDone = false;
        mOtaError.clear();
    }
    otaSetDialog("System Update", "Checking for the latest system software...",
                 std::vector<std::string>(), /*info*/0, 0);

    std::thread([this, running = mWorkerExit.enter(), myGen]() {
        nano::OtaUpdateInfo info;
        bool ok = nanoseam::updateCheckOnline(info);
        if (mWorkerExit.quitting()) return;   // ~NanoMenu
        std::lock_guard<std::mutex> lk(mOtaMutex);
        if (myGen != mOtaGen) return;   // superseded or cancelled: publish nothing
        mOtaAvail = info.available;
        mOtaVersion = info.version;
        mOtaUrl = info.url;
        mOtaFilename = info.filename;
        mOtaSize = info.size;
        mOtaCurrentVer = info.currentVersion;
        mOtaError = otaErrorShown(info.error);
        mOtaWorkerOk = ok;
        mOtaWorkerDone = true;
        FrameFlag::wake();   // otaFlowTick shows it on the next frame
    }).detach();
}

// Per-frame pump: consume worker completion and keep the download percentage live.
// Called from render() while mOtaFlowActive. Same thread as ps3XmbSelect/otaDialogAccept.
void NanoMenu::otaFlowTick() {
    if (!mOtaFlowActive) return;
    // The user dismissed the dialog (B / Back closed it) -> end the flow (invalidates workers).
    if (!mPs3DlgActive) {
        otaEndFlow();
        return;
    }

    if (mOtaStage == OTA_BOARD_STOP) {
        boardStopTick();
        return;
    }

    if (mOtaStage == OTA_RESTARTING) {
        // Still here: the restart was not carried out (Linux's session was itself starting again, say).
        // This screen has no buttons, so it is asked for again, as boardStopTick's power-off is. The
        // session ignores a second request while its shutdown runs.
        const int64_t now = android::uptimeMillis();
        if (now - sRestartAskedMs >= kRestartRetryMs) {
            sRestartAskedMs = now;
            ALOGW("NanoMenu: the restart into the update did not happen: asking again");
            prepareShutdown("reboot");
        }
        return;
    }

    if (mOtaStage == OTA_CHECKING) {
        bool done = false, ok = false, avail = false;
        std::string ver, cur, err;
        uint64_t sz = 0;
        {
            std::lock_guard<std::mutex> lk(mOtaMutex);
            if (mOtaWorkerDone) {
                done = true;
                mOtaWorkerDone = false;
                ok = mOtaWorkerOk;
                avail = mOtaAvail;
                ver = mOtaVersion;
                cur = mOtaCurrentVer;
                err = mOtaError;
                sz = mOtaSize;
            }
        }
        if (!done) return;
        if (!ok) {
            mOtaStage = OTA_ERROR;
            std::string b = trDyn("Could not check for updates.");
            if (!err.empty()) b += "\n" + err;
            otaSetDialog("System Update", b, std::vector<std::string>{"OK"}, 0, 0);
        } else if (!avail) {
            mOtaStage = OTA_UPTODATE;
            std::string b = trDyn("The system software is up to date.");
            if (!cur.empty()) b += "\n" + otaFmt(trDyn("Version %s."), cur);
            otaSetDialog("System Update", b, std::vector<std::string>{"OK"}, 0, 0);
        } else {
            mOtaStage = OTA_AVAIL;
            std::string v = ver;
            if (sz > 0) v += " (" + humanSize(sz) + ")";
            std::string b = otaFmt(trDyn("System software version %s is available."), v);
            b += "\n";
            b += trDyn("Install now? The system will restart.");
            b += "\n";
            b += trDyn("Do not turn off the power during the update.");
            otaSetDialog("System Update", b,
                         std::vector<std::string>{"Cancel", "Install"}, /*confirm*/3, 0);
        }
        return;
    }

    if (mOtaStage == OTA_DOWNLOADING) {
        const int pct = mOtaProgress.load();
        mPs3DlgBody = otaDownloadingBody(pct);
        mDisplayDirty = true;
        bool done = false, ok = false;
        std::string err;
        {
            std::lock_guard<std::mutex> lk(mOtaMutex);
            if (mOtaWorkerDone) {
                done = true;
                mOtaWorkerDone = false;
                ok = mOtaWorkerOk;
                err = mOtaError;
            }
        }
        if (!done) return;
        if (ok) {
            otaStartFlash(nanoseam::updateDownloadedPackage());   // pre-stage + "Preparing" screen
        } else {
            mOtaStage = OTA_ERROR;
            std::string b = trDyn("Download failed.");
            if (!err.empty()) b += "\n" + err;
            otaSetDialog("System Update", b, std::vector<std::string>{"OK"}, 0, 0);
        }
        return;
    }

    if (mOtaStage == OTA_BROWSE) {
        // Waiting on the storage-scan worker; the file list is already up (or "scanning...").
        bool done = false, ok = false;
        {
            std::lock_guard<std::mutex> lk(mOtaMutex);
            if (mOtaWorkerDone) { done = true; mOtaWorkerDone = false; ok = mOtaWorkerOk; }
        }
        if (!done) return;
        if (!ok || mOtaBrowseFiles.empty()) {
            mOtaStage = OTA_ERROR;
            otaSetDialog("System Update", nanoseam::updateNotFoundText(),   // names the platform's files
                         std::vector<std::string>{"OK"}, 0, 0);
        } else {
            otaBrowseShowList();   // publish the discovered *.zip list as the chooser dialog
        }
        return;
    }

    if (mOtaStage == OTA_BROWSE_PEEK) {
        bool done = false, ok = false;
        std::string err;
        {
            std::lock_guard<std::mutex> lk(mOtaMutex);
            if (mOtaWorkerDone) {
                done = true; mOtaWorkerDone = false; ok = mOtaWorkerOk;
                err = mOtaError;
            }
        }
        if (!done) {
            const std::string body = otaCopyingBody(mOtaProgress.load());
            if (body != mPs3DlgBody) { mPs3DlgBody = body; mDisplayDirty = true; }
            return;
        }
        if (ok) {
            otaBrowseConfirm();
        } else {
            mOtaStage = OTA_ERROR;
            otaSetDialog("System Update",
                         !err.empty() ? err
                                      : std::string("Could not read the update package.\nThe file may be incomplete or invalid."),
                         std::vector<std::string>{"OK"}, 0, 0);
        }
        return;
    }

    if (mOtaStage == OTA_PREPARING) {
        // The flasher is staging in the background; keep the panel on "Preparing... X%" (real
        // progress) until it signals it is ready to take the panel, then release DRM + exit.
        // (Linux: thimsy-update checks the file and saves the running system; then Nano restarts the
        // device and the start system installs the update.)
        int pct = 0;
        std::string err;
        const nanoseam::UpdateStageState st = nanoseam::updateStageState(&pct, &err);
        if (st == nanoseam::UpdateStageState::Failed) {
            ALOGW("NanoMenu: the system update failed: %s", err.c_str());
            mOtaStage = OTA_ERROR;
            std::string b = trDyn("The update could not be installed. The system was not changed.");
            if (!err.empty()) b += "\n" + std::string(trDyn(err.c_str()));
            otaSetDialog("System Update", b, std::vector<std::string>{"OK"}, 0, 0);
            return;
        }
        if (st == nanoseam::UpdateStageState::Ask) {
            mOtaStage = OTA_ASK;
            otaSetDialog("System Update", trDyn(err.c_str()), std::vector<std::string>{"Cancel", "Install"},
                         /*confirm*/3, 0);
            return;
        }
        if (st == nanoseam::UpdateStageState::Ready) {
            if (!nanoseam::updateFinish()) {
                ALOGI("NanoMenu: system update ready - restarting into it");
                mOtaStage = OTA_RESTARTING;
                otaSetDialog("System Update", trDyn("Restarting to finish the update...\nDo not turn off the power."),
                             std::vector<std::string>(), /*info*/0, 0);
                sRestartAskedMs = android::uptimeMillis();
                prepareShutdown("reboot");   // the menu's own Restart path: games save, then the reboot
                return;
            }
            ALOGI("NanoMenu: OTA staged - releasing DRM + exiting to hand the panel to the flasher");
            libraryWriterFlush();
            drmStop();   // clean DROP_MASTER on the render thread (app-launch handoff pattern)
            // From here the flasher stops the framework, so nothing can suspend the device; drop the
            // named wakelock so it does not outlive this process.
            if (mOtaWakeLockHeld) {
                nanoseam::updateHoldAwake(false);
                mOtaWakeLockHeld = false;
            }
            _exit(0);
        }
        mPs3DlgBody = otaPreparingBody(pct);
        mDisplayDirty = true;
        return;
    }
}

// Called from ps3XmbSelect() when mOtaFlowActive. Returns true if the accept was consumed.
bool NanoMenu::otaDialogAccept() {
    if (!mOtaFlowActive) return false;
    switch (mOtaStage) {
        case OTA_UPTODATE:
        case OTA_ERROR:
            otaEndFlow();
            return true;
        case OTA_AVAIL:
            if (mPs3DlgSel == 1) {   // "Install"
                mOtaStage = OTA_DOWNLOADING;
                mOtaProgress.store(0);
                uint32_t myGen;
                nano::OtaUpdateInfo info;
                {
                    std::lock_guard<std::mutex> lk(mOtaMutex);
                    myGen = ++mOtaGen;
                    mOtaWorkerDone = false;
                    mOtaError.clear();   // the check's own is not the download's
                    info.available = true;
                    info.version = mOtaVersion;
                    info.url = mOtaUrl;
                    info.filename = mOtaFilename;
                    info.size = mOtaSize;
                }
                otaSetDialog("System Update", otaDownloadingBody(0),
                             std::vector<std::string>(), /*info*/0, 0);
                std::thread([this, running = mWorkerExit.enter(), myGen, info]() {
                    bool ok = nanoseam::updateDownload(info,
                        [this](int p, const char* /*phase*/) { mOtaProgress.store(p); });
                    if (mWorkerExit.quitting()) return;   // ~NanoMenu
                    std::lock_guard<std::mutex> lk(mOtaMutex);
                    if (myGen != mOtaGen) return;   // superseded or cancelled
                    if (!ok && mOtaError.empty()) mOtaError = trDyn("Download failed");
                    mOtaWorkerOk = ok;
                    mOtaWorkerDone = true;
                    FrameFlag::wake();   // otaFlowTick shows it on the next frame
                }).detach();
            } else {   // "Cancel"
                otaEndFlow();
            }
            return true;
        case OTA_BROWSE:
            // A on a file in the list: peek that package's manifest (mPs3DlgSel = file index). The scan's
            // dialog has no options: A there picks nothing, though the worker may just have filled the list.
            if (mPs3DlgSel >= 0 && mPs3DlgSel < (int)mPs3DlgOptions.size() &&
                mPs3DlgSel < (int)mOtaBrowseFiles.size()) {
                mOtaSelectedZip = mOtaBrowseFiles[mPs3DlgSel].path;
                otaBrowseSelect();
            }
            return true;
        case OTA_BROWSE_CONFIRM:
            if (mPs3DlgSel == 1) {   // "Install": hand the private copy (never the original) to the flasher
                otaStartFlash(nanoseam::updatePackageDir());   // pre-stage + "Preparing" screen
            } else {                 // "Cancel": go back to the package list
                otaBrowseShowList();
            }
            return true;
        case OTA_ASK:
            if (mPs3DlgSel == 1) {
                otaStartFlash(nanoseam::updatePackageDir(), /*withoutWayBack*/true);
            } else {
                otaEndFlow();
            }
            return true;
        case OTA_BROWSE_PEEK:        // the copying dialog's only button is Cancel
            otaCancelCopy();
            return true;
        case OTA_CHECKING:
        case OTA_DOWNLOADING:
        default:
            // A worker is running; swallow the accept (there is nothing to confirm).
            return true;
    }
}

// Point of commit: start the gammaos-ota flasher NOW (while nano stays up on a "Preparing update"
// screen) so it can pre-stage itself to tmpfs in the background. nano keeps drawing real staging
// progress (sys.gammaos.ota.stageprog) so the panel is NEVER black. When the flasher signals it is
// staged + ready to take the panel (sys.gammaos.ota.staged=1), the OTA_PREPARING tick releases DRM
// (drmStop, mirroring the app-launch handoff) and exits, and the flasher takes over with its own
// progress - no black gap, no surfaceflinger restart. The properties and their order are the
// firmware Updater's (platform/firmware/Updater.cpp, updateStage); Linux hands the file to
// thimsy-session instead (platform/linux/Updater.cpp).
void NanoMenu::otaStartFlash(const char* pkg, bool withoutWayBack) {
    const char* theme = mNdsTheme ? "dsi" : (mPs3Xmb ? "ps3" : "");
    mOtaStage = OTA_PREPARING;
    otaSetDialog("System Update", otaPreparingBody(0),
                 std::vector<std::string>(), /*info*/0, 0);
    nanoseam::updateStage(theme, pkg, withoutWayBack);
    ALOGI("NanoMenu: OTA prepare (theme='%s' pkg='%s') - flasher pre-staging in background",
          theme, pkg ? pkg : "");
}

} // namespace android
