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

// NanoMenu behind a game it started (feature::kStaysOpen): the Android app stays open where the firmware's
// and Linux's Nano ends, and is the same home again when the user comes back (AL-06,
// docs/android-launcher/06-stay-open.md). The Android app builds this, and the headless host when it has
// the app's features. NanoMenu::afterLaunch() (NanoMenuInput.cpp) leads here.
#define LOG_TAG "GammaOSNano"

#include <GLES2/gl2.h>
#include <android-base/properties.h>
#include <cutils/properties.h>
#include <linux/input.h>
#include <log/log.h>
#include <malloc.h>
#include <unistd.h>
#include <utils/SystemClock.h>

#include <string>

#include "NanoAbxy.h"
#include "NanoI18n.h"
#include "NanoLaunchCommit.h"
#include "NanoMenu.h"
#include "NanoMenuStrings.h"
#include "NanoPlatform.h"
#include "NanoRescueShm.h"
#include "NanoTriggerKeys.h"
#include "platform/seams/AppState.h"
#include "platform/seams/Window.h"

namespace android {

void NanoMenu::gameRunningBegin() {
    nanoseam::appstate::expectAway();
    mGameRunning = true;
}

// The game did not start: the menu is still there and says why.
void NanoMenu::launchFailed(const std::string& message) {
    ALOGW("NanoMenu: a launch failed: %s", message.c_str());
    resetForReturn();
    property_set("sys.gammaos.nano.nds_return", "");   // the menu never left its place
    showXmbMessage(message.empty() ? std::string(trDyn("The game did not start")) : message, "", 0);
}

// The GL objects are most of what Nano holds. The library stays: it is small beside them, and reading it
// again would hold up the return.
void NanoMenu::gameRunningFreeMemory() {
    if (mWindowRows) return;
    mWindowRows = windowGlDrop();   // made again on the return, in a new context (windowContext)
    glFinish();
    mallopt(M_PURGE, 0);
    ALOGI("NanoMenu: the pictures were given back while a game runs");
}

// The main loop while a game Nano started is in front. Everything stands still but this wait.
void NanoMenu::gameRunningWait() {
    using nanoseam::appstate::Event;
    const int64_t startMs = (int64_t)uptimeMillis();
    ALOGI("NanoMenu: a game was started, waiting behind it");
    // The game the cursor is on: Recently Played has another order afterwards.
    const std::string rom = focusedRomPath();
    const std::string locale = android::base::GetProperty("persist.sys.locale", "en-US");

    // Sound and pictures, as enterDrmSleep() stops them.
    videoHardFree();
    if (mWpVideoTop) wpVideoStop();
    esdeBgVideoStop();
    esdeArtCancelAll();
    if (mAmbiancePlaying) { mAmbiancePlayer.stop(); mAmbiancePlaying = false; }
    if (!mAmbianceOpening) mAmbiancePlayer.release();
    if (!mMpQueue.empty() && mMusicPlayer.isPlaying()) mpAudioCmd(MpAudioCmd::Stop);
    // Edits for the ES-DE folder are written now: the system may end the app while the game runs.
    esdeGamelistFlush(true);
    publishScreenHold(false);
    publishOwnTimeout(false);
    promptPark();
    property_set("sys.gammaos.nano.menu_active", "0");
    nanoseam::window::releaseSurface();
    mSurface = nanoseam::window::surface();
    if (!overlayRoomy()) gameRunningFreeMemory();

    Event event;
    do {
        if (exitPending()) return;
        mRenderHeartbeat.fetch_add(1, std::memory_order_relaxed);   // waiting is no hang
        if (mHb) nanorescue::progress(mHb);
        event = nanoseam::appstate::wait(1000);
        if (event == Event::LowMemory) gameRunningFreeMemory();
    } while (event != Event::Front && event != Event::NeverLeft);

    const int64_t backMs = (int64_t)uptimeMillis();
    mGameRunning = false;
    // A new context where the objects were given back; else the one there is, if it is still good.
    windowRestore((int)(mWindowRows ? nanoseam::window::Event::ContextLost : nanoseam::window::Event::SurfaceLost));
    if (exitPending()) return;
    while (nanoplat::get().launcher->pollChild()) {}   // a game that has ended is no longer there to go back to
    resetForReturn();
    gameRunningRefresh(rom, locale);
    if (event == Event::NeverLeft) showXmbMessage(trDyn("The game did not start"), "", 0);
    ALOGI("NanoMenu: back after %lld ms, %lld ms to get ready", (long long)(backMs - startMs),
          (long long)((int64_t)uptimeMillis() - backMs));
}

// Everything a fresh start would have set back. What a launch leaves behind and is not found here shows in
// tests/e2e/test_nano_stays.py, which launches and returns a hundred times.
void NanoMenu::resetForReturn() {
    // Input: what was pressed in the game or for the launch must not act on the menu.
    for (int fd : mInputFds) {
        struct input_event ev[32];
        ssize_t n;
        while ((n = read(fd, ev, sizeof(ev))) > 0)
            for (ssize_t i = 0; i < n / (ssize_t)sizeof(ev[0]); i++) nanotrig::observe(fd, ev[i]);
        nanoabxy::forget(fd);
    }
    mMenuFeed.clear();
    mMenuFeedRuleCodes.clear();
    touchResync(-1, true);
    pairHeldReset();
    navRelease(NavDir::None);
    mBackHeld = false;
    mAnbernicArmed = mAnbernicHeld = false;
    // The launch.
    mWaitForRelease = false;
    mLaunchFadeStart = 0;
    mLaunchTriggerDeferred = false;
    mLaunchHandOffMs = 0;   // the settings syncs and moves that waited for the hand-off may start
    cancelPendingLaunch();
    mLaunchSearchRom.clear();
    commitLaunch(LaunchTuple().app("com.retroarch.aarch64").returnRecent("0"));   // as buildMenu() at a start
    for (const char* key : {"return_apps", "app_launched", "drop_input"})
        property_set((std::string("sys.gammaos.nano.") + key).c_str(), "0");
    appSessionEndIfNoApp();   // the controllers' session of the game, as the home ends it at a start
    // The return places are for a new process; this one never lost its own.
    for (const char* key : {"xmb_return_sys", "xmb_return_game", "return_game", "esde_return"})
        property_set((std::string("sys.gammaos.nano.") + key).c_str(), "");
    // What was open over the menu.
    mPs3DlgActive = mPs3OptActive = mPs3DlgClosing = mPs3OptClosing = false;
    mPs3SubAnimStart = -1.0f; mPs3SubAnim = 0.0f; mPs3SubDir = 0;
    mPs3ItemAnimStart = -1.0f;
    // Screen Timeout counts from here, and the first frame is drawn.
    mLastInputMs = mLastPointerMs = (int64_t)uptimeMillis();
    mSettledMs = 0;
    mDisplayDirty = true;
    property_set("sys.gammaos.nano.menu_active", "1");
}

// What can have changed while the game ran. The battery, the network and the list of installed apps are
// followed by the main loop, which sees the difference on its next round.
void NanoMenu::gameRunningRefresh(const std::string& rom, const std::string& locale) {
    if (android::base::GetProperty("persist.sys.locale", "en-US") != locale) nanoInitLocaleFromSystem();
    loadXmbRecent();   // the launch moved the game to the front, in the file only
    if (mPs3MenuBuilt) {
        rebuildPs3CatsPreserveSel();
        quickMenuRebuildKeepCursor();
        for (Ps3Level& level : mPs3Stack) {
            if (level.items.empty() || level.items[0].kind != PS3_RECENT) continue;
            buildRecentSubmenu(level);
            for (size_t i = 0; i < level.items.size(); i++)
                if (mXmbRecent[i].romPath == rom) level.sel = (int)i;
        }
        mPs3AnimItem = (float)ps3CurSel();
        ndsRestoreReturnPath();   // the DSi menu comes back to its card as after a fresh start
        mNdsIntroStart = 0;
        esdeReturnHome();
    }
    // Games copied or deleted meanwhile, and a card put in or pulled.
    if (mXmbBootCompleted && !mXmbSystems.empty() && !mSetupWizardActive) forceRescanAllSystems();
}

// The Quick Menu's Resume row.
void NanoMenu::resumeGame() {
    std::string error;
    const bool ok = nanoplat::get().launcher->resume(&error);
    afterLaunch(ok ? LaunchResult::Started : LaunchResult::Failed, error);
}

}  // namespace android
