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
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Input device discovery + hotplug, event polling, and the D-pad/face-button
// dispatch table used by the non-XMB menu. XMB-specific input
// (handleLeft/handleRight, OSK handling) lives in NanoMenuXmb.cpp.
//
// Extracted from NanoMenu.cpp — behavior unchanged.

#define LOG_TAG "GammaOSNano"

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <inttypes.h>
#include <cinttypes>
#include <math.h>
#include <string.h>
#include <errno.h>

#include <linux/input.h>
#include <linux/netlink.h>
#include <sys/epoll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>

#include <GLES2/gl2.h>
#include <EGL/egl.h>

#include <android-base/properties.h>
#include <cutils/properties.h>
#include <sys/system_properties.h>   // prop_info, __system_property_find
// Exported by libc but declared only in the internal <sys/_system_properties.h>;
// used to detect the test-nav prop changing via its serial (cheap pointer-deref)
// instead of a full name lookup every pollInput().
extern "C" uint32_t __system_property_serial(const prop_info* __pi);
#include <utils/Log.h>
#include <utils/SystemClock.h>
#include <utils/Timers.h>       // systemTime()

#include "NanoBackHold.h"   // how long Back is held for the way home
#include "NanoBacklight.h"
#include "NanoDeviceKeys.h"
#include "NanoIdlePolicy.h"
#include "platform/seams/TouchViz.h"   // who draws Show Touches / Pointer Location (parity-13)
#include "NanoMenu.h"
#include "NanoHotkeys.h"   // nanohotkeys::arcadeRemap before a RetroArch launch
#include "NanoScreenCal.h"
#include "NanoMenuSettingsTree.h"
#include "NanoMenuDrm.h"
#include "NanoMenuShaders.h"
#include <algorithm>

#include "NanoMenuUtils.h"
#include "NanoLaunchCommit.h"   // commitLaunch: the launch handshake's writes
#include "NanoMediaKeys.h"   // SleepHold: a Bluetooth remote's pause with the screen off
#include "NanoOverlayRaise.h"   // menuSummon: the summons (kSummon*)
#include "NanoPowerHold.h"     // homePowerMenu: the power hold at the home (parity plan item 5)
#include "NanoOskText.h"   // wipe: the typed text may be a password
#include "platform/seams/Hud.h"         // who steps the volume over a game (hudpark::stepsOwnBar)
#include "platform/seams/MenuFeed.h"   // menuFeedPoll: the menu feed (CU-W40-D3-1)
#include "platform/seams/Dock.h"        // heldAwakeForDock: the platform's docked doze (CU-W40-D7-4)
#include "NanoPlatform.h"       // nanoplat::get().input: the devices' grab (G7-input); .power: the screen holds
#include "NanoMenuStrings.h"   // LOCALE_COUNT (DSi language picker touch)
#include "NanoAbxy.h"

#include "NanoPadMerge.h"   // Merge Controllers
#include "NanoSlots.h"   // padmerge56: session/slots_gen (sections 7.8, 15.2)
#include "NanoI18n.h"
#include "NanoTriggerKeys.h"

namespace android {

// ---------------------------------------------------------------------------
// Input device discovery + hotplug
// ---------------------------------------------------------------------------

void NanoMenu::openInputDevices() {
    DIR* dir = opendir("/dev/input");
    if (!dir) { ALOGE("Cannot open /dev/input"); return; }
    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
        if (mOpenedDevices.count(entry->d_name)) continue;
        if (!nanoplat::get().input->wantsDevice(path)) {   // known, never opened; its IN_DELETE forgets it
            mOpenedDevices.insert(entry->d_name);
            continue;
        }
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        nanoabxy::forget(fd);
        nanotrig::forget(fd);
        nanotrig::resync(fd);   // a trigger held as it opens presses nothing when it is let go
        mFdPlayer.erase(fd); mFdStick.erase(fd);
        if (fd >= 0) fdPlayer(fd);   // classify at open: player, for the menu filter
        if (fd >= 0) {
            // The grab (EVIOCGRAB): NanoPlatform.h's InputPolicy, platform/firmware/InputPolicy.cpp.
            nanoplat::get().input->deviceOpened(fd, path, nanoplat::InputPolicy::Opened::AtStart);
            mInputFds.push_back(fd);
            // Not into the helper processes Nano starts: one still running as Nano hands off would keep the grab.
            fcntl(fd, F_SETFD, FD_CLOEXEC);
            mOpenedDevices.insert(entry->d_name);
            // Cache the device name per-fd so the Control Center can route the BOTTOM touch
            // digitizer (RG DS: gt9xx-0 = secondary/bottom panel) distinctly from the top.
            char nm[128] = {0};
            if (ioctl(fd, EVIOCGNAME(sizeof(nm) - 1), nm) >= 0) mInputFdNames[fd] = nm;
        }
    }
    closedir(dir);
    kbdLocksRead();

    // Set up inotify to detect hotplugged and replaced input devices.
    // IN_DELETE is needed because gammapad may destroy+recreate device nodes
    // to seize them; we must detect the deletion, drop our stale fd, and
    // re-open+grab when the replacement IN_CREATE arrives.
    mInotifyFd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (mInotifyFd >= 0) {
        inotify_add_watch(mInotifyFd, "/dev/input", IN_CREATE | IN_DELETE);
        ALOGD("Watching /dev/input for hotplug");
    }
}

void NanoMenu::checkInputHotplug() {
    char buf[512] __attribute__((aligned(__alignof__(struct inotify_event))));
    // With no inotify (openInputDevices could not start it) the sweep below still finds devices.
    ssize_t len = mInotifyFd >= 0 ? read(mInotifyFd, buf, sizeof(buf)) : -1;
    if (len > 0) {
        for (char* ptr = buf; ptr < buf + len; ) {
            auto* ev = reinterpret_cast<struct inotify_event*>(ptr);
            if (ev->len > 0 && strncmp(ev->name, "event", 5) == 0) {
                if (ev->mask & IN_DELETE) {
                    // Device node was removed (gammapad hides+recreates devices).
                    // Close our stale fd and forget it so we re-grab on IN_CREATE.
                    //
                    // BUG fix: only match the fd whose path corresponds to the
                    // deleted device. The previous code OR'd against any
                    // "(deleted)" fd, which closed the wrong fd when multiple
                    // devices were being torn down nearly simultaneously
                    // (gammapad's swap of event12 races with EventHub removing
                    // event10, etc). The result was that nano permanently lost
                    // the Xbox controller because event12's fd got closed by
                    // event10's IN_DELETE event, leaving stale state in
                    // mOpenedDevices that suppressed IN_CREATE re-opening.
                    if (mOpenedDevices.count(ev->name)) {
                        char path[PATH_MAX];
                        snprintf(path, sizeof(path), "/dev/input/%s", ev->name);
                        for (auto it = mInputFds.begin(); it != mInputFds.end(); ++it) {
                            char fdPath[PATH_MAX];
                            char procLink[64];
                            snprintf(procLink, sizeof(procLink), "/proc/self/fd/%d", *it);
                            ssize_t rl = readlink(procLink, fdPath, sizeof(fdPath) - 1);
                            if (rl > 0) {
                                fdPath[rl] = '\0';
                                // Match only by exact device name. The path may
                                // also have " (deleted)" appended once the kernel
                                // marks it removed; tolerate that suffix.
                                char wantPath[PATH_MAX];
                                snprintf(wantPath, sizeof(wantPath), "/dev/input/%s", ev->name);
                                size_t wantLen = strlen(wantPath);
                                if (strncmp(fdPath, wantPath, wantLen) == 0 &&
                                        (fdPath[wantLen] == '\0' ||
                                         fdPath[wantLen] == ' ')) {
                                    inputEventsLost(*it);
                                    nanoplat::get().input->deviceClosing(*it);
                                    mInputFdNames.erase(*it);   // drop the fd->name entry so CC pollers
                                                                // (key / top / bottom digitizer) never match
                                                                // a stale closed fd after a device re-seize
                                    touchPanelGone(*it);   // its fd number may come back
                                    mPollSkipFd.erase(*it);
                                    mFdPlayer.erase(*it); mFdStick.erase(*it);   // its fd number may come back as another player
                                    mAnySlotCache = -1;
                                    close(*it);
                                    mInputFds.erase(it);
                                    break;
                                }
                            }
                        }
                        mOpenedDevices.erase(ev->name);
                        ALOGI("Device removed, dropped stale fd: %s", path);
                    }
                } else if ((ev->mask & IN_CREATE) && !mOpenedDevices.count(ev->name)) {
                    // Small delay for the device node to be fully ready
                    usleep(100000); // 100ms
                    char path[PATH_MAX];
                    snprintf(path, sizeof(path), "/dev/input/%s", ev->name);
                    if (!nanoplat::get().input->wantsDevice(path)) {
                        mOpenedDevices.insert(ev->name);
                        ptr += sizeof(struct inotify_event) + ev->len;
                        continue;
                    }
                    int fd = open(path, O_RDONLY | O_NONBLOCK);
                    nanoabxy::forget(fd);
                    nanotrig::forget(fd);
                    nanotrig::resync(fd);   // as openInputDevices
                    mFdPlayer.erase(fd); mFdStick.erase(fd);
                    if (fd >= 0) fdPlayer(fd);   // classify at open: player, for the menu filter
                    if (fd >= 0) {
                        nanoplat::get().input->deviceOpened(fd, path, nanoplat::InputPolicy::Opened::Hotplugged);
                        mInputFds.push_back(fd);
                        fcntl(fd, F_SETFD, FD_CLOEXEC);   // as openInputDevices
                        mOpenedDevices.insert(ev->name);
                        char nm[128] = {0};   // re-cache the device name so CC pollers keep routing by name
                        if (ioctl(fd, EVIOCGNAME(sizeof(nm) - 1), nm) >= 0) mInputFdNames[fd] = nm;
                        mTouchPanels.erase(fd);   // a new device: its panel is read on its first touch event
                        kbdLocksRead(fd);
                        ALOGI("Hotplugged + grabbed input device: %s", path);
                    }
                }
            }
            ptr += sizeof(struct inotify_event) + ev->len;
        }
    }

    // GammaOS: defensive sweep for missed devices. The inotify handler above
    // can lose track of devices when multiple are torn down/recreated nearly
    // simultaneously (typical with gammapad swaps). Periodically rescan
    // /dev/input and reconcile against mOpenedDevices: open anything missing,
    // and drop any fd that has gone "(deleted)" without a matching IN_DELETE.
    // Ratelimited to once per second to keep cost negligible.
    static int64_t sLastSweepNs = 0;
    int64_t nowNs = systemTime(SYSTEM_TIME_MONOTONIC);
    if (nowNs - sLastSweepNs < 1000000000LL) return;
    sLastSweepNs = nowNs;

    // (1) Drop any of our fds that point to a deleted inode. This handles
    // the case where gammapad recreated a device under the same name without
    // us seeing the IN_DELETE.
    for (auto it = mInputFds.begin(); it != mInputFds.end(); ) {
        char fdPath[PATH_MAX];
        char procLink[64];
        snprintf(procLink, sizeof(procLink), "/proc/self/fd/%d", *it);
        ssize_t rl = readlink(procLink, fdPath, sizeof(fdPath) - 1);
        if (rl > 0) {
            fdPath[rl] = '\0';
            if (strstr(fdPath, "(deleted)")) {
                // Recover the device name from the path so we can also
                // erase it from mOpenedDevices and let the rescan re-open it.
                const char* base = strrchr(fdPath, '/');
                if (base) {
                    base++;
                    char nameOnly[64];
                    size_t i = 0;
                    while (base[i] && base[i] != ' ' && i < sizeof(nameOnly) - 1) {
                        nameOnly[i] = base[i];
                        i++;
                    }
                    nameOnly[i] = '\0';
                    mOpenedDevices.erase(nameOnly);
                    ALOGI("Sweep: dropped stale fd %s", fdPath);
                }
                inputEventsLost(*it);
                nanoplat::get().input->deviceClosing(*it);
                mInputFdNames.erase(*it);   // keep the fd->name map free of stale closed fds (CC pollers)
                touchPanelGone(*it);   // its fd number may come back
                mPollSkipFd.erase(*it);
                mFdPlayer.erase(*it); mFdStick.erase(*it);   // its fd number may come back as another player
                mAnySlotCache = -1;
                close(*it);
                it = mInputFds.erase(it);
                continue;
            }
        }
        ++it;
    }

    // (2) Open any /dev/input/event* that we don't currently have.
    DIR* dir = opendir("/dev/input");
    if (!dir) return;
    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        if (mOpenedDevices.count(entry->d_name)) continue;
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "/dev/input/%s", entry->d_name);
        if (!nanoplat::get().input->wantsDevice(path)) {
            mOpenedDevices.insert(entry->d_name);
            continue;
        }
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        nanoabxy::forget(fd);
        nanotrig::forget(fd);
        nanotrig::resync(fd);   // a trigger held as it opens presses nothing when it is let go
        mFdPlayer.erase(fd); mFdStick.erase(fd);   // a reused fd number is a new player
        if (fd >= 0) fdPlayer(fd);   // classify at open, as the other paths do
        if (fd >= 0) {
            nanoplat::get().input->deviceOpened(fd, path, nanoplat::InputPolicy::Opened::Swept);
            mInputFds.push_back(fd);
            fcntl(fd, F_SETFD, FD_CLOEXEC);   // as openInputDevices
            mOpenedDevices.insert(entry->d_name);
            char nm[128] = {0};   // re-cache the device name so CC pollers keep routing by name
            if (ioctl(fd, EVIOCGNAME(sizeof(nm) - 1), nm) >= 0) mInputFdNames[fd] = nm;
            mTouchPanels.erase(fd);   // a new device: its panel is read on its first touch event
            kbdLocksRead(fd);
            ALOGI("Sweep: opened previously-missed input device %s", path);
        }
    }
    closedir(dir);
}

// ---------------------------------------------------------------------------
// Menu navigation: Back / Select / Up / Down
// (Left/Right live in NanoMenuXmb.cpp because they drive the XMB system axis.)
// ---------------------------------------------------------------------------

void NanoMenu::handleBack() {
    if (esdeOverlayKey(BTN_EAST)) return;   // closes the ES-DE media viewer / game information
    if (mBiosDlgActive) { biosDlgBack(); return; }   // Game Settings BIOS dialog
    // Live controller Test / Calibration screen: back closes it and returns to
    // the Calibrate & Test list (does not pop the menu behind).
    if (mGpTestActive || mGpCalibActive || mCpActive) {
        mGpTestActive = false; mGpCalibActive = false;
        mCpActive = false; mCpBinding = nullptr; mGpSelectDownMs = 0;
        mDisplayDirty = true;
        return;
    }
    // GammaOS Nano: back cancels any queued launch the user armed
    // before the system was ready. Without this, mLaunchPending
    // would still re-fire handleSelect() once isLaunchReady() flips.
    cancelPendingLaunch();
    // Boxart scraper modal: a scrape carries on in the background (Square cancels it), a folder
    // copy or move is cancelled, and a finished summary closes.
    if (mScrapeProgActive) {
        if (mScrapeRunning && mBgScrapeRun.empty()) scraperCancel();
        else { mScrapeProgActive = false; mScrapeBusyNote = false; mDisplayDirty = true; }
        return;
    }
    if (mOskActive) {
        closeOsk();
        return;
    }
    if (mWifiManageActive) { wifiManageClose(); return; }
    if (mMenuState == MENU_WIFI) {
        closeWifiScreen();
        if (mSetupWizardActive) mMenuState = MENU_SETUP_WIZARD;
        return;
    }
    if (mMenuState == MENU_BT) {
        closeBtScreen();
        if (mSetupWizardActive) mMenuState = MENU_SETUP_WIZARD;
        return;
    }
    if (mMenuState == MENU_SETTINGS) { handleSettingsTreeBack(); return; }
    // Mirror handleSelect: route the setup-wizard WiFi/BT step's Back to
    // ps3XmbBack -> wizBack (mPs3Xmb is false during the setup wizard).
    if (mPs3Xmb || mPs3WizActive) {
        // Back out of the last level of a screen opened from the ES-DE menu: the menu again.
        const bool esdeReturn = mEsdeMenuReturn && !mPs3Stack.empty();
        // DSi carousel / Minima list: B walks up one level (pop submenu / leave the category).
        if ((mNdsTheme || mMinimaTheme) && mPs3Xmb && !ndsInModal()) ndsNavBack();
        else if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) esdeMenuBack();
        else if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) {
            // ES-DE Back walks up one level: gamelist -> system view inside esdeBack(), which returns
            // false at the platforms list. Over a running app that closes the overlay and resumes the
            // app, as the other themes' top-level Back does; at the home (the overlay as the launcher
            // is one too) it opens the root menu.
            if (!esdeBack()) {
                if (mOverlayMode && !mOverlayWallpaper) overlayResume();
                else esdeOpenRootMenu(2);
            }
        }
        else if (!ndsInModal() && backToGames()) {}   // the XMB's bar at the home: Game
        else ps3XmbBack();   // native XMB submenu drilled in (mPs3Stack): pop it, e.g. the power-hold Quick Menu
        if (esdeReturn && mPs3Stack.empty()) esdeMenuReopen();
        return;
    }
    if (mXmbMode) {
        if (mSearchActive) {
            mSearchActive = false;
            mOskQuery.clear();
            mSearchResults.clear();
        } else {
            // Exit XMB mode back to text menu
            mXmbMode = false;
            property_set("persist.gammaos.nano.xmb_mode", "0");
            mMenuState = MENU_MAIN;
            mDisplayDirty = true;
        }
        return;
    }
    if (mMenuState == MENU_RECENT) {
        mMenuState = MENU_MAIN;
        mRecentSelectedIndex = 0;
        mMenuScrollTop = 0;
        mDisplayDirty = true;
    } else if (mMenuState == MENU_APPS) {
        mMenuState = MENU_MAIN;
        mAppSelectedIndex = 0;
        mMenuScrollTop = 0;
        mDisplayDirty = true;
    }
}

void NanoMenu::handleSelect() {
    ALOGI("NanoMenu: select (ps3=%d esde=%d esdeMenu=%d stack=%zu xs=%d gamelist=%d clock=%d scrape=%d osk=%d wiz=%d menu=%d)",
          mPs3Xmb, mEsdeTheme, mEsdeMenuActive, mPs3Stack.size(), mEsdeXsActive, mEsdeInGamelist,
          mPspClockOn, mScrapeProgActive, mOskActive, mPs3WizActive, (int)mMenuState);
    if (esdeOverlayKey(BTN_SOUTH)) return;   // closes the ES-DE media viewer / game information
    if (mBiosDlgActive) { biosDlgSelect(); return; }   // Game Settings BIOS dialog
    // Clock is up: block XMB/menu selection (launch/open) behind it - the clock owns the screen.
    if (mPspClockOn || mPspClockReveal > 0.0f) return;
    // Boxart scraper modal: X closes the summary once the scrape has finished.
    if (mScrapeProgActive) {
        if (!mScrapeRunning) { mScrapeProgActive = false; mScrapeBusyNote = false; mDisplayDirty = true; }
        return;
    }
    if (mOskActive) {
        if (!oskButtonLeavesTouch()) oskAPress();
        return;
    }
    if (mWifiManageActive)           { wifiManageActivate();       return; }
    if (mMenuState == MENU_WIFI)     { handleWifiScreenSelect();   return; }
    if (mMenuState == MENU_BT)       { handleBtScreenSelect();     return; }
    if (mMenuState == MENU_SETTINGS) { handleSettingsTreeSelect();  return; }
    // The PS3 net/BT wizard (mPs3WizActive) runs during the setup wizard's WiFi/
    // Bluetooth steps with mPs3Xmb=false (home XMB not up yet). Route its confirm
    // to ps3XmbSelect -> wizConfirm; otherwise it falls through to the legacy text
    // menu below and "selects" item 0 (RetroArch), wrongly launching it.
    if (mPs3Xmb || mPs3WizActive) {
        if (gsearchLaunchWaits() && !ndsInModal()) return;   // the launch that waits is a search result's, not this row's
        // DSi carousel: A enters/drills the focused card (buttons navigate only; launch is touch-only).
        // Minima list: A OPENS the row - enters a category / drills a submenu / LAUNCHES a leaf, matching
        // NextUI's "A OPEN" paradigm (a discrete button press, so stick drift is not a concern here).
        if (mNdsTheme && mPs3Xmb && !ndsInModal()) ndsNavSelect(false);
        else if (mMinimaTheme && mPs3Xmb && !ndsInModal()) ndsNavSelect(true);
        else if (mEsdeTheme && mEsdeMenuActive) esdeMenuSelect();
        else if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) esdeSelect();
        else ps3XmbSelect();   // native XMB submenu drilled in (mPs3Stack): confirm the focused row
        return;
    }
    if (mXmbMode) {
        if (isOnSettingsColumn()) {
            openSettingsTree();
            return;
        }
        launchXmbGame();
        return;
    }
    if (mMenuState == MENU_RECENT) {
        int numEntries = (int)mRecentEntries.size();
        // Last item is "< Back"
        if (mRecentSelectedIndex >= numEntries) {
            handleBack();
            return;
        }
        // GammaOS Nano: gate launches until the system can actually
        // accept them. See NanoMenuSystem.cpp / isLaunchReady().
        if (!isLaunchReady()) {
            ALOGI("NanoMenu: recent launch deferred -- boot not ready");
            showLaunchBusyToast();
            return;
        }
        // Launch the selected game directly into RetroArch
        const auto& entry = mRecentEntries[mRecentSelectedIndex];
        ALOGI("NanoMenu: launching game: %s core: %s",
              entry.romPath.c_str(), entry.corePath.c_str());
        std::string dpadKey;
        commitLaunch(LaunchTuple()
                .romPath(entry.romPath)
                .game("", entry.romPath, entry.corePath));
        nanohotkeys::arcadeRemap(entry.corePath, entry.romPath);   // Thimsy's arcade remap (NanoArcadeRemap.h)
        commitLaunch(LaunchTuple().core(entry.corePath));
        // D-pad Acts As's default: this list has no system, so the library says it, else the game's folder.
        {
            std::string romDir, shortname;
            for (const XmbSystem& s : mXmbSystems) {
                if (std::find(s.roms.begin(), s.roms.end(), entry.romPath) == s.roms.end()) continue;
                romDir = s.romDir;
                shortname = s.shortname;
                break;
            }
            if (romDir.empty()) {
                const std::string dir = entry.romPath.substr(0, entry.romPath.find_last_of('/'));
                romDir = dir.substr(dir.find_last_of('/') + 1);
            }
            dpadKey = dpadKeyOf(romDir, shortname, entry.romPath);
            dpadLaunchGame(dpadKey, entry.romPath, romDir, "com.retroarch.aarch64");
        }
        // Track launched package so NanoMenu can force-stop it on next restart
        {
            char launchApp[PROPERTY_VALUE_MAX] = {};
            property_get("sys.gammaos.nano.launch_app", launchApp, "com.retroarch.aarch64");
            commitLaunch(LaunchTuple().launchedPkg(launchApp));
        }
        // Trigger DE cache populate (ROM first, then delta sync everything)
        property_set("sys.gammaos.nano.cache_ready", "0");
        property_set("sys.gammaos.nano.cache_op", "populate");
        // Prime Quick Resume now — the persist write has time to flush to disk
        // while the game runs. ShutdownThread may update ROM/core from the
        // playlist if the user loaded a different game, but this ensures the
        // flag survives even if the reboot races the persist write.
        if (mQuickResumeEnabled) {
            setQrRomPath(entry.romPath, dpadKey);
            android::base::SetProperty("persist.gammaos.nano.qr_core", entry.corePath);
            property_set("persist.gammaos.nano.qr_prepared", "1");
        }
        // Flag so next nano menu restart returns to Recently Played
        commitLaunch(LaunchTuple().returnRecent("1"));
        armAppLaunchTrigger();
        // Tell InputDispatcher to drop events immediately — prevents a fast
        // double-press A from queuing a second event before the transition.
        commitLaunch(LaunchTuple().dropInput("1"));
        // Set a timestamp fence — InputDispatcher drops any events with
        // eventTime <= this value, covering the race where the A-DOWN was
        // queued before drop_input was set.
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        int64_t fenceNs = (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
        char buf[32];
        snprintf(buf, sizeof(buf), "%" PRId64, fenceNs);
        property_set("sys.gammaos.nano.drop_fence_ns", buf);
        // Don't exit yet — wait for the select key to be released so the
        // key-up event passes through Android's InputReader before RetroArch
        // gets focus. Otherwise the A press leaks to RetroArch as a phantom input.
        mWaitForRelease = true;
        return;
    }

    if (mMenuState == MENU_APPS) {
        int numApps = (int)mAppEntries.size();
        // Last item is "< Back"
        if (mAppSelectedIndex >= numApps) {
            handleBack();
            return;
        }
        // GammaOS Nano: gate -- see MENU_RECENT branch above.
        if (!isLaunchReady()) {
            ALOGI("NanoMenu: app launch deferred -- boot not ready");
            showLaunchBusyToast();
            return;
        }
        // Launch the selected app
        const auto& app = mAppEntries[mAppSelectedIndex];
        ALOGI("NanoMenu: launching app: %s", app.packageName.c_str());
        commitLaunch(LaunchTuple()
                .app(app.packageName)
                // Track launched package so NanoMenu can force-stop it on next restart
                .launchedPkg(app.packageName)
                // Clear any ROM/core properties so RootWindowContainer uses generic launch
                .romPath("")
                .dpadDefault(dpadAppValue(app.packageName))   // an emulator opened with no game
                .core(""));
        // Clear any stale Quick Resume priming: the user is launching a
        // non-RetroArch app, so a leftover qr_prepared=1 from an
        // earlier game would otherwise auto-resume that game on the next
        // nano start instead of returning the user to Applications.
        property_set("persist.gammaos.nano.qr_prepared", "0");
        android::base::SetProperty("persist.gammaos.nano.qr_core", "");
        // Flag so next nano menu restart returns to Applications
        property_set("sys.gammaos.nano.return_apps", "1");
        armAppLaunchTrigger();
        commitLaunch(LaunchTuple().dropInput("1"));
        mWaitForRelease = true;
        return;
    }

    // Main menu - dispatch by index (order matches buildMenu)
    // 0=RetroArch 1=RecentlyPlayed 2=Applications 3=BootAndroid
    // 4=Recovery 5=SafeMode 6=Reboot 7=PowerOff
    ALOGD("Select item %d: %s", mSelectedIndex, mMenuItems[mSelectedIndex].label.c_str());
    if (mSelectedIndex == 0) { // RetroArch
        // GammaOS Nano: gate -- see MENU_RECENT branch above.
        if (!isLaunchReady()) {
            ALOGI("NanoMenu: RetroArch launch deferred -- boot not ready");
            showLaunchBusyToast();
            return;
        }
        armAppLaunchTrigger("com.retroarch.aarch64");
        commitLaunch(LaunchTuple().dropInput("1"));
        mWaitForRelease = true;
    } else if (mSelectedIndex == 1) { // Recently Played
        if (!mStorageReady) return; // greyed out, ignore
        // Load playlist from RetroArch's content_history.lpl (needs CE unlock)
        loadRecentPlaylist();
        mMenuState = MENU_RECENT;
        mRecentSelectedIndex = 0;
        mMenuScrollTop = 0;
        mDisplayDirty = true;
    } else if (mSelectedIndex == 2) { // Applications
        if (!mStorageReady) return; // greyed out, ignore
        loadInstalledApps();
        mMenuState = MENU_APPS;
        mAppSelectedIndex = 0;
        mMenuScrollTop = 0;
        mDisplayDirty = true;
    } else if (mSelectedIndex == 3) { // Boot Android
        // Full Android needs a clean boot.  Dispatch via nano_action so
        // init (which has powerctl_prop access) handles the reboot.
        // Clear QR priming: the user is leaving nano for full Android,
        // not resuming a game.
        property_set("persist.gammaos.nano.qr_prepared", "0");
        android::base::SetProperty("persist.gammaos.nano.qr_core", "");
        property_set("service.bootanim.nano_action", "android");
    } else if (mSelectedIndex == 4) { // Recovery Mode
        property_set("persist.gammaos.nano.qr_prepared", "0");
        android::base::SetProperty("persist.gammaos.nano.qr_core", "");
        property_set("service.bootanim.nano_action", "recovery");
    } else if (mSelectedIndex == 5) { // Safe Mode
        property_set("persist.gammaos.nano.qr_prepared", "0");
        android::base::SetProperty("persist.gammaos.nano.qr_core", "");
        property_set("service.bootanim.nano_action", "safemode");
    } else if (mSelectedIndex == 6) { // Reboot
        prepareShutdown("reboot");
    } else if (mSelectedIndex == 7) { // Power Off
        prepareShutdown("shutdown");
    }
}

void NanoMenu::handleUp() {
    if (biosDlgShown()) { if (!mSetupTransitioning || !mBiosDlgSetup) biosDlgNav(-1); return; }   // BIOS dialog
    if (esdeOverlayNav(NavDir::Up)) return;   // ES-DE media viewer / game information
    if (mScrapeProgActive) return;   // modal swallows navigation
    // GammaOS Nano: navigating cancels any queued launch.
    cancelPendingLaunch();
    if (mSetupWizardActive && mMenuState == MENU_SETUP_WIZARD && !mPs3WizActive) {
        handleSetupUp(); return;
    }
    if (mOskActive) {
        if (!oskButtonLeavesTouch()) oskMoveCursor(NavDir::Up);
        return;
    }
    if (mWifiManageActive)           { wifiManageMove(-1);       return; }
    if (mMenuState == MENU_WIFI)     { handleWifiScreenUp();     return; }
    if (mMenuState == MENU_BT)       { handleBtScreenUp();       return; }
    if (mMenuState == MENU_SETTINGS) { handleSettingsTreeUp();    return; }
    if (mPs3Xmb || mPs3WizActive) {
        // DSi stacked carousel: UP walks up to the parent level (the parent carousel is drawn
        // above the focused one). A modal keeps normal vertical list nav.
        // A settings LIST level moves the selection up a row; a carousel level walks up to the parent.
        if (mNdsTheme && mPs3Xmb && !ndsInModal()) { if (ndsCurLevelIsList()) ndsNavHoriz(-1); else ndsNavBack(/*key=*/false); }
        else if (mMinimaTheme && mPs3Xmb && !ndsInModal()) ndsNavHoriz(-1);   // Minima: flat list, UP moves the selection up a row
        else if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) esdeMenuMove(-1);  // ES-DE menu row up
        else if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) esdeNav(0, -1);       // ES-DE: previous system / game
        else ps3XmbUp();   // native XMB submenu drilled in (mPs3Stack): move selection up
        return;
    }
    if (mXmbMode) {
        if (mSearchActive) {
            if (mSearchSelectedIndex > 0) mSearchSelectedIndex--;
        } else if (isOnSettingsColumn()) {
            if (mSettingsSelectedIndex > 0) mSettingsSelectedIndex--;
            mDisplayDirty = true;
        } else {
            if (mXmbGameIndex > 0) mXmbGameIndex--;
        }
        return;
    }
    if (mMenuState == MENU_RECENT) {
        if (mRecentSelectedIndex > 0) mRecentSelectedIndex--;
    } else if (mMenuState == MENU_APPS) {
        if (mAppSelectedIndex > 0) mAppSelectedIndex--;
    } else {
        if (mSelectedIndex > 0) {
            mSelectedIndex--;
            // Skip greyed-out items when storage isn't ready
            if (!mStorageReady && mSelectedIndex < (int)mMenuItems.size()) {
                const auto& lbl = mMenuItems[mSelectedIndex].label;
                if ((mSelectedIndex == 1 || mSelectedIndex == 2)
                    && mSelectedIndex > 0) {
                    mSelectedIndex--;
                    // Check again for the other greyed item
                    if (!mStorageReady && mSelectedIndex < (int)mMenuItems.size()) {
                        const auto& lbl2 = mMenuItems[mSelectedIndex].label;
                        if ((mSelectedIndex == 1 || mSelectedIndex == 2)
                            && mSelectedIndex > 0) {
                            mSelectedIndex--;
                        }
                    }
                }
            }
        }
    }
}

void NanoMenu::handleDown() {
    if (biosDlgShown()) { if (!mSetupTransitioning || !mBiosDlgSetup) biosDlgNav(1); return; }   // BIOS dialog
    if (esdeOverlayNav(NavDir::Down)) return;   // ES-DE media viewer / game information
    if (mScrapeProgActive) return;   // modal swallows navigation
    // GammaOS Nano: navigating cancels any queued launch.
    cancelPendingLaunch();
    if (mSetupWizardActive && mMenuState == MENU_SETUP_WIZARD && !mPs3WizActive) {
        handleSetupDown(); return;
    }
    if (mOskActive) {
        if (!oskButtonLeavesTouch()) oskMoveCursor(NavDir::Down);
        return;
    }
    if (mWifiManageActive)           { wifiManageMove(+1);         return; }
    if (mMenuState == MENU_WIFI)     { handleWifiScreenDown();     return; }
    if (mMenuState == MENU_BT)       { handleBtScreenDown();       return; }
    if (mMenuState == MENU_SETTINGS) { handleSettingsTreeDown();    return; }
    if (mPs3Xmb || mPs3WizActive) {
        // DSi: a settings LIST level moves the selection down a row. Otherwise DOWN enters
        // the focused card: at the categories root it opens the selected category; deeper, a
        // stacked carousel card is drilled ONLY when it opens a submenu (the same ">" chevron
        // rows). A leaf card is NOT confirmed/launched on DOWN (launch is touch-only anyway),
        // so a drifting stick / temperamental d-pad diagonal cannot activate a selection.
        if (mNdsTheme && mPs3Xmb && !ndsInModal()) {
            ndsSettleGlide();   // the card in front, not the one the glide left
            if (ndsCurLevelIsList()) ndsNavHoriz(+1);
            else if (mNdsAtRoot || ps3FocusOpensSubmenu()) ndsNavSelect(false);
        }
        else if (mMinimaTheme && mPs3Xmb && !ndsInModal()) ndsNavHoriz(+1);   // Minima: flat list, DOWN moves the selection down a row
        else if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) esdeMenuMove(+1);  // ES-DE menu row down
        else if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) esdeNav(0, +1);       // ES-DE: next system / game
        else ps3XmbDown();   // native XMB submenu drilled in (mPs3Stack): move selection down
        return;
    }
    if (mXmbMode) {
        if (mSearchActive) {
            int maxIdx = (int)mSearchResults.size() - 1;
            if (mSearchSelectedIndex < maxIdx) mSearchSelectedIndex++;
        } else if (isOnSettingsColumn()) {
            int maxIdx = (int)mSettingsItems.size() - 1;
            if (mSettingsSelectedIndex < maxIdx) mSettingsSelectedIndex++;
            mDisplayDirty = true;
        } else if (mXmbSystemIndex == -1) {
            // Recently Played
            int maxIdx = (int)mXmbRecent.size() - 1;
            if (mXmbGameIndex < maxIdx) mXmbGameIndex++;
        } else {
            int selSys = mXmbSystemIndex;
            if (selSys >= 0 && selSys < (int)mXmbSystems.size()) {
                int maxIdx = (int)mXmbSystems[selSys].roms.size() - 1;
                if (mXmbGameIndex < maxIdx) mXmbGameIndex++;
            }
        }
        return;
    }
    if (mMenuState == MENU_RECENT) {
        int maxIdx = (int)mRecentEntries.size(); // "< Back" is at this index
        if (mRecentSelectedIndex < maxIdx) mRecentSelectedIndex++;
    } else if (mMenuState == MENU_APPS) {
        int maxIdx = (int)mAppEntries.size(); // "< Back" is at this index
        if (mAppSelectedIndex < maxIdx) mAppSelectedIndex++;
    } else {
        int last = (int)mMenuItems.size() - 1;
        if (mSelectedIndex < last) {
            mSelectedIndex++;
            // Skip greyed-out items when storage isn't ready
            if (!mStorageReady && mSelectedIndex < (int)mMenuItems.size()) {
                const auto& lbl = mMenuItems[mSelectedIndex].label;
                if ((mSelectedIndex == 1 || mSelectedIndex == 2)
                    && mSelectedIndex < last) {
                    mSelectedIndex++;
                    // Check again for the other greyed item
                    if (!mStorageReady && mSelectedIndex < (int)mMenuItems.size()) {
                        const auto& lbl2 = mMenuItems[mSelectedIndex].label;
                        if ((mSelectedIndex == 1 || mSelectedIndex == 2)
                            && mSelectedIndex < last) {
                            mSelectedIndex++;
                        }
                    }
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Hold-to-repeat navigation.
//
// Users expect that holding a dpad direction (or pushing a stick past the
// deadzone and keeping it there) will scroll long lists continuously, not
// just move a single step. We model this as an edge-triggered "press"
// that records which direction is held, plus a per-frame tick that fires
// the matching handle* function on an accelerating cadence.
//
// Cadence:
//   - Initial delay before the first repeat fires.
//   - Interval starts slow and shortens with each repeat, floored at a
//     minimum so the scroll stays controllable on very long lists.
//
// navPress() always fires the first handle* call synchronously so a tap
// (press then immediate release) still moves exactly one step.
// ---------------------------------------------------------------------------

// Match the PS3 firmware/web key-repeat (index.html INPUT_* constants): an
// initial delay, then a base interval that accelerates GEOMETRICALLY (divide by
// the accel multiplier each repeat) down to a floor. The geometric ramp gives a
// smooth increase in speed while holding (the linear decrement juddered).
static constexpr int64_t kNavInitialDelayMs    = 300;   // INPUT_INITIAL_DELAY_MS
static constexpr int64_t kNavSlowIntervalMs    = 200;   // INPUT_REPEAT_MS (base)
static constexpr int64_t kNavMinIntervalMs     = 50;    // INPUT_MIN_REPEAT_MS
static constexpr float   kNavAccelMult         = 1.4f;  // INPUT_ACCEL_MULT
// The DSi System Menu holds a FIXED auto-repeat cadence with NO acceleration
// (launcher.js holdNav/update: one step now, navRepeatDelay 15f = 250ms before the
// first repeat, then navRepeatCadence 9f = 150ms per step). Distinct from the PS3
// XMB firmware's accelerating schedule above; used while the DSi carousel is front.
static constexpr int64_t kNdsNavInitialDelayMs = 250;   // navRepeatDelay 15f @60fps
static constexpr int64_t kNdsNavCadenceMs      = 150;   // navRepeatCadence 9f @60fps

void NanoMenu::navPress(NavDir dir) {
    if (dir == NavDir::None) return;
    // The PSP clock owns the screen while it is up (any reveal): do NOT drive the XMB/menu behind
    // it. All nav sources (dpad, HAT, analog stick) route through here, so this one gate blocks the
    // lot. The slide/swivel trigger and Power are handled upstream; the swipe-to-dismiss is touch.
    if (mPspClockOn || mPspClockReveal > 0.0f) return;
    mPs3AutoScrollTarget = -1;   // any manual nav cancels an in-flight auto-scroll
    mLastInputMs = android::uptimeMillis();   // dpad/HAT/stick = user activity
    mLastPressMs = mLastInputMs;
    // Idempotent: if this direction is already the held one, don't re-fire.
    // Guards against duplicate events (e.g. HAT re-reporting same value)
    // from double-stepping the selection.
    if (dir == mNavHeldDir) return;
    mNavRepeatHold = false;
    // Fire the step immediately; a brief tap should always move one slot.
    switch (dir) {
    case NavDir::Up:    handleUp();    break;
    case NavDir::Down:  handleDown();  break;
    case NavDir::Left:  handleLeft();  break;
    case NavDir::Right: handleRight(); break;
    case NavDir::None:  break;
    }
    mNavHeldDir      = dir;
    mNavFd           = mCurrentInputFd;
    mNavHeldStartMs  = android::uptimeMillis();
    mNavLastRepeatMs = mNavHeldStartMs;
    mNavRepeatCount  = 0;
}

void NanoMenu::navRelease(NavDir dir) {
    // dir == None means "whichever direction is currently held" — used
    // by axis handlers that can't tell press-up from press-down on the
    // same axis without extra state.
    if (dir == NavDir::None || dir == mNavHeldDir) {
        mNavRepeatHold   = false;
        mNavHeldDir      = NavDir::None;
        mNavHeldStartMs  = 0;
        mNavLastRepeatMs = 0;
        mNavRepeatCount  = 0;
    }
}

void NanoMenu::tickNavRepeat() {
    if (mNavHeldDir == NavDir::None) return;
    // Suppress auto-repeat while waiting for the launch key to be released
    // (the launch path consumes events specially and shouldn't receive
    // synthetic scroll steps). OSK and WiFi/BT screens all dispatch
    // through the handle* functions, so they benefit from auto-repeat
    // just like the XMB list.
    if (mWaitForRelease || mNavRepeatHold) return;
    // These took the screen while the direction was held, and the first four take its release too: it
    // would go on stepping the menu behind them. (Pop-ups, notices and the button map end it as they open.)
    if (mGpCaptureActive || mGpTestActive || mGpCalibActive || mCpActive || mPspClockOn || mPspClockReveal > 0.0f) {
        navRelease(NavDir::None);
        return;
    }

    const int64_t now = android::uptimeMillis();

    // Firmware/web schedule (index.html processKeyRepeat): the first repeat waits
    // the full initial delay, the SECOND is a full slow step, and only THEN does
    // the geometric acceleration begin -> intervals 300, 200, 143, 102, 73, 52,
    // 50... This deliberate slow start is the "debounce" feel; using count (not
    // count-1) in the exponent skipped the 200ms step and burst to top speed a
    // step early.
    // The DSi TOP-LEVEL categories carousel (mPs3Xmb under the DSi theme, no OSK/media player in
    // front) keeps the DSi's fixed 250ms/150ms cadence, matching launcher.js. Once DRILLED INTO a
    // list - a system's game list, the app list, a settings screen - hold-to-scroll accelerates
    // like the XMB so long lists are fast to page through (user request). OSK and the media players
    // keep the accelerating feel. (Minima always accelerates; it never sets ndsCadence.)
    const bool ndsCadence = mNdsTheme && mPs3Xmb && mNdsAtRoot &&
                            !mOskActive && !mVidActive && !mMpActive && !mPvActive;
    int64_t interval;
    if (ndsCadence) {
        interval = (mNavRepeatCount == 0) ? kNdsNavInitialDelayMs : kNdsNavCadenceMs;
    } else if (mNavRepeatCount == 0) {
        interval = kNavInitialDelayMs;                 // 300ms before the first repeat
    } else {
        interval = (int64_t)((float)kNavSlowIntervalMs /
                             powf(kNavAccelMult, (float)(mNavRepeatCount - 1)));
        if (interval < kNavMinIntervalMs) interval = kNavMinIntervalMs;
    }
    if (now - mNavLastRepeatMs < interval) return;

    switch (mNavHeldDir) {
    case NavDir::Up:    handleUp();    break;
    case NavDir::Down:  handleDown();  break;
    case NavDir::Left:  handleLeft();  break;
    case NavDir::Right: handleRight(); break;
    case NavDir::None:  break;
    }
    mLastInputMs     = now;   // a held direction is ongoing user activity
    mNavLastRepeatMs = now;
    mNavRepeatCount++;
}

// L1/R1 bumper page-skip through a drilled DSi / Minima list or game carousel: jump a page of
// items at once (traditional fast list scrolling). Reuses the theme's own directional nav so the
// scroll / animation / selection state stays consistent, and Minima's per-frame SFX diff collapses
// the burst to a single cursor cue. Vertical for the Minima list and DSi settings lists, horizontal
// for the DSi game / app carousel. dir < 0 = back a page, dir > 0 = forward a page.
void NanoMenu::ndsBumperSkip(int dir) {
    // NextUI's L1/R1 jump to the previous / next initial-letter group on the (alphabetically
    // sorted) game list. Reproduce that on an alpha-sorted list level here; on a list that is not
    // alpha-sorted (settings screens, the recency-ordered Recently Played) fall back to the fixed
    // page skip so the bumper still advances a screenful.
    if (minimaAppGridActive()) { minimaAppGridPage(dir); return; }   // Minima Applications grid: a page of rows
    xmbCancelTouchScroll();   // the press takes over from a fling
    ndsSettleGlide();
    std::vector<Ps3Item>* items = nullptr; int* selPtr = nullptr;
    if (!mPs3Stack.empty())                                          { items = &mPs3Stack.back().items; selPtr = &mPs3Stack.back().sel; }
    else if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size())   { items = &mPs3Cats[mPs3CatIdx].items; selPtr = &mPs3ItemIdx; }
    const int n = items ? (int)items->size() : 0;
    if (items && selPtr && n >= 8) {
        // Group key = the label's first character folded to an upper-case letter; digits and
        // symbols share one leading '#' group (matching NextUI's getIndexChar bucketing).
        auto keyOf = [&](int i) -> char {
            const std::string& s = (*items)[i].label;
            char c = s.empty() ? '#' : s[0];
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
            return (c >= 'A' && c <= 'Z') ? c : '#';
        };
        int ordered = 0;
        for (int i = 1; i < n; i++) if (keyOf(i) >= keyOf(i - 1)) ordered++;
        if (ordered * 100 >= (n - 1) * 80) {   // >=80% non-decreasing -> treat as an alpha-sorted list
            int sel = *selPtr; if (sel < 0) sel = 0; if (sel >= n) sel = n - 1;
            const char cur = keyOf(sel);
            int target = sel;
            if (dir > 0) {                                   // next group: first row past this letter
                int i = sel + 1; while (i < n && keyOf(i) == cur) i++;
                if (i < n) target = i;
            } else {                                         // start of this group, else the previous group
                int gs = sel; while (gs > 0 && keyOf(gs - 1) == cur) gs--;
                if (gs < sel) target = gs;
                else if (gs > 0) { const char pl = keyOf(gs - 1); int j = gs - 1; while (j > 0 && keyOf(j - 1) == pl) j--; target = j; }
                else target = 0;
            }
            if (target != sel) {
                *selPtr = target;
                mListWrapSnap  = true;    // snap the scroll window to the jump instead of gliding through
                mDisplayDirty  = true;    // minimaSfxTick fires the cursor SFX on the sel change next frame
            }
            return;
        }
    }
    const int PAGE = 10;
    bool vertical = mMinimaTheme || ndsCurLevelIsList();
    for (int i = 0; i < PAGE; i++) {
        if (vertical) { if (dir < 0) handleUp();   else handleDown(); }
        else          { if (dir < 0) handleLeft(); else handleRight(); }
    }
}

// Glide the Applications cursor to a freshly installed app "as if the nav button were
// held": step one row toward mPs3AutoScrollTarget on the same accelerating cadence as
// tickNavRepeat, seeding the item ease each step so it scrolls smoothly (not a snap).
void NanoMenu::tickAutoScroll() {
    if (mPs3AutoScrollTarget < 0) return;
    if (!applicationsViewOpen()) { mPs3AutoScrollTarget = -1; return; }
    if (mNavHeldDir != NavDir::None) { mPs3AutoScrollTarget = -1; return; }   // user takes over
    if (mLaunchPending) { mPs3AutoScrollTarget = -1; return; }   // a launch that waits is for the app the highlight is on
    int n = (int)mPs3Stack.back().items.size();
    if (n <= 0) { mPs3AutoScrollTarget = -1; return; }
    if (mPs3AutoScrollTarget > n - 1) mPs3AutoScrollTarget = n - 1;           // list shrank
    int& s = ps3CurSel();
    if (s == mPs3AutoScrollTarget) { mPs3AutoScrollTarget = -1; return; }     // arrived
    const int64_t now = android::uptimeMillis();
    int64_t interval;
    if (mPs3AutoScrollCount == 0) interval = kNavInitialDelayMs;
    else {
        interval = (int64_t)((float)kNavSlowIntervalMs /
                             powf(kNavAccelMult, (float)(mPs3AutoScrollCount - 1)));
        if (interval < kNavMinIntervalMs) interval = kNavMinIntervalMs;
    }
    if (now - mPs3AutoScrollLastMs < interval) return;
    mPs3ItemAnimFrom  = mPs3AnimItem;     // ease from the current animated position...
    mPs3ItemAnimStart = mEffectTime;      // ...to the new sel (same as a real nav step)
    s += (mPs3AutoScrollTarget > s) ? 1 : -1;
    mPs3AutoScrollLastMs = now;
    mPs3AutoScrollCount++;
    mDisplayDirty = true;
}

// ---------------------------------------------------------------------------
// Bluetooth bluesleep LPM wakelock helpers (sleep-time SoC-suspend fix).
//
// On the Allwinner/xradio Brick the vendor bt_chip_warmup.sh leaves
// /proc/bluetooth/sleep/lpm = 1 (LPM enabled) at boot even though Bluetooth is
// never turned on. The xradio_btlpm kernel driver then holds the "bluesleep"
// wakeup_source continuously (confirmed: it is held 100% of every screen-off
// window), which blocks suspend-to-RAM, so the SoC never deep-sleeps and the
// battery drains ~4-5%/hr while "asleep". When BT is powered off the LPM
// machinery is pure waste, so before driving a real suspend we disable LPM
// (releases bluesleep, verified via /sys/kernel/debug/wakeup_sources) and
// restore it on wake. Gated on rfkill (BT off) so we never disturb an active
// BT session, and on a kill-switch property. Everything no-ops if the nodes are
// absent (other devices / no xradio BT), so this is Brick-safe but harmless
// elsewhere.
//
// We must NEVER read() /proc/bluetooth/sleep/lpm. On other devices that expose
// this node (e.g. the Anbernic RG DS / rk3568 with a Broadcom bluesleep driver)
// the proc read handler is broken: bluesleep_read_proc_lpm writes straight into
// the caller's user buffer without copy_to_user, so under PAN the read faults in
// kernel context ("kernel access to user memory outside uaccess routines") and
// panics the box. Pressing power at the XMB home used to hit exactly this. So we
// only ever WRITE the node (0 to release, 1 to restore) and remember what we
// changed with our own latch instead of reading the current value. On those
// devices the node is read-only (0444), so the write fails cleanly and the whole
// feature self-disables there.
// ---------------------------------------------------------------------------
static bool nanoBtPoweredOff() {
    // rfkill0 == "sunxi-bt" (type bluetooth) on the Brick; state 0 == powered off.
    int fd = open("/sys/class/rfkill/rfkill0/state", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;            // cannot tell -> conservative (do nothing)
    char st = 0;
    ssize_t n = read(fd, &st, 1);
    close(fd);
    return n == 1 && st == '0';
}
static bool nanoBtLpmSet(int v) {
    int fd = open("/proc/bluetooth/sleep/lpm", O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char c = v ? '1' : '0';
    ssize_t n = write(fd, &c, 1);
    close(fd);
    return n == 1;
}
// Drive BT LPM for the FRAMEWORK-owned sleep path (overlay / SurfaceFlinger home):
// when an app is foreground the framework, not nano, blanks the panel and drives
// suspend on screen-off, so enterDrmSleep never runs and the held bluesleep wakelock
// would still block suspend-to-RAM. On screen-off with BT powered off, release it;
// restore it (always, if we changed it) on screen-on. Idempotent; `disabled` is the
// caller's per-path latch. Same gating/kill-switch as the enterDrmSleep path.
void nanoBtLpmSuspendGate(bool screenOff, bool& disabled) {
    if (screenOff == disabled) return;   // already in the desired state
    if (screenOff) {
        if (property_get_bool("persist.gammaos.nano.btlpmsleep", true)
            && nanoBtPoweredOff() && nanoBtLpmSet(0)) {
            disabled = true;
            ALOGI("NanoMenu: BT off, screen off -> released bluesleep so the SoC can suspend");
        }
    } else {
        nanoBtLpmSet(1);                  // restore what we disabled
        disabled = false;
        ALOGI("NanoMenu: screen on -> restored BT LPM");
    }
}

// ---------------------------------------------------------------------------
// Event loop: drain every input fd, dispatch to navigation / power / OSK.
// ---------------------------------------------------------------------------

// Defined later in this file; forward-declared so the DRM sleep wait loop can honour
// a slide-open "wake" action.
static bool slideActionHas(const char* list, const char* act);

// The Android Screen Timeout on the menu (NanoIdlePolicy.h says who runs it). Runs on the
// render thread right after pollInput(), which stamps mLastInputMs / mLastPointerMs for every
// kind of input.
//  - Every instance first tells PowerManagerService whether Nano is busy with something the
//    user waits for, or the user scrolls by holding a direction (holdScreen:
//    sys.gammaos.nano.screen_hold, the overlay's own sys.gammaos.nano.overlay.screen_hold), before
//    any early return, so a copy, a scrape or a long scroll keeps the screen on wherever the menu
//    is drawn and the timeout counts again from its end.
//  - The resident overlay stops there: PowerManagerService runs the timeout and its dim, the pad
//    counting as user activity (PhoneWindowManager, and InputDispatcher while drop_input hides it
//    from the app behind). The render loop follows sys.screen.state when it sleeps. (Before test 44
//    PowerManagerService pinned the panel on for the menu and the overlay skipped this timer too,
//    so the Cube's menu never slept.)
//  - A home runs it here, through SurfaceFlinger or DRM: it reads every input device itself and
//    has no window, so the framework sees none of its d-pad (a hat), stick or touch motion (the
//    RG Cube's cold-boot home, review44 round 1). It says so in sys.gammaos.nano.own_timeout, and
//    PowerManagerService pins the panel for it (GammaosNanoScreenPin). It dims before the sleep as
//    the framework does, any input brightens it again, and the sleep is the same as the power
//    button's.
void NanoMenu::idleSleepTick() {
    otaSleepGuardTick();   // the OTA wakelock follows the flow, whatever the early returns below

    nanoidle::MenuState st;
    st.scrapeRunning = mScrapeRunning;   // a scrape or a folder copy: sleeping would stall it
    st.otaInProgress = otaInProgress();  // an update being checked, downloaded or prepared
    st.otaCopying = otaCopying();        // or its package being copied
    st.mtpActive = nanoplat::get().power->fileTransferActive();   // a computer copying (MTP)
    // In-process video, also while a long .avi is read before it starts: a sleep would cancel that.
    st.videoPlaying = mVidActive && ((mVidPlaying && !mVidStopped) || mVidOpenReading);
    // A direction held to scroll, once tickNavRepeat has started stepping it (each step stamps
    // mLastInputMs). The dispatcher reported only its first press: no repeat or new event follows
    // a held key, hat or stick while drop_input hides the pad. A tap is no hold: its press was
    // reported, and holding screen_hold for it set the prop on and off for nothing.
    st.navHeld = mNavHeldDir != NavDir::None && mNavRepeatCount > 0 && !mWaitForRelease && !mNavRepeatHold;
    publishScreenHold(nanoidle::holdScreen(st));
    st.panelApp = !mPanelApp.empty();   // dual screen: an app on the panel (Android's own timeout applies)

    // Show Touches and Pointer Location, where Nano draws them (Linux): a store read once a
    // second, nothing on Android (parity-13).
    touchVizSettingsTick();

    const bool owns = nanoidle::ownsTimeout(mOverlayMode);
    publishOwnTimeout(nanoidle::pinsForOwnTimer(owns, st));
    if (!owns) {
        idleUndim();   // the home went over to SurfaceFlinger while dimmed
        return;
    }
    if (mInDrmSleep.load(std::memory_order_relaxed)) return;
    if (!property_get_bool("sys.boot_completed", false)) return;   // settings + PowerManager not up

    // The settings are read through the settings shell (a popen), never on the
    // render thread: refresh them from a short-lived worker every 15 s so a change
    // made in Settings takes effect within that. Stay Awake While Charging rides
    // along (parity-13): only a home that owns the timer reads it.
    const int64_t nowMs = android::uptimeMillis();
    if ((mIdleSleepTimeoutMs.load() == -2 || nowMs - mIdleSleepReadMs >= 15000)
        && !mIdleSleepReading.exchange(true)) {
        mIdleSleepReadMs = nowMs;
        std::thread([this]() {
            std::string v = readSettingValue(SettingSource::kSystem, "screen_off_timeout", "60000");
            // -1 (nano's Never) and Integer.MAX_VALUE (Android's Never) both disable it.
            mIdleSleepTimeoutMs.store(nanoidle::timeoutFromSetting(atoll(v.c_str())));
            mStayAwakeSetting.store(nanoidle::stayAwakeSettingOn(
                readSettingValue(SettingSource::kGlobal, "stay_on_while_plugged_in", "0")));
            mIdleSleepReading.store(false);
        }).detach();
    }
    const int64_t timeoutMs = mIdleSleepTimeoutMs.load();
    if (timeoutMs <= 0) { idleUndim(); return; }   // unknown yet, or Never

    // Everything PowerManagerService pins, plus the menu states where a sleep would cut
    // something the user is watching or waiting for. While the home is not the thing in
    // focus (a game or app runs, a launch is in flight, the wizard, a video) nothing stamps
    // mLastInputMs, so the timer restarts when focus comes back: without that the home
    // slept the instant a long game session ended (reported 2026-09-22).
    st.launchInFlight = mLaunchFadeStart != 0 || mOverlayLaunchPending || mShowLaunchBusy || mWaitForRelease;
    st.powerPress = mPowerPressTime != 0;
    st.setupWizard = mSetupWizardActive;
    // Stay Awake While Charging (parity-13): outside power at most once a second (a sysfs read).
    if (mStayAwakeSetting.load() && nowMs - mExternalPowerReadMs >= 1000) {
        mExternalPowerReadMs = nowMs;
        mExternalPowerCached = nanoplat::get().power->externalPower();
    }
    st.stayAwakeOnPower = mStayAwakeSetting.load() && mExternalPowerCached;
    st.appLaunched = property_get_bool("sys.gammaos.nano.app_launched", false);
    st.mediaPlaying = property_get_bool("sys.gammaos.nano.media_playing", false);
    // A computer gone from USB (Linux; false on Android): the timeout counts from then.
    static bool sComputerConnected = false;
    const bool computer = nanoplat::get().power->computerConnected();
    st.computerLeft = sComputerConnected && !computer;
    sComputerConnected = computer;
    static bool sIdleSleepUnfocused = false;
    if (nanoidle::pauseTimer(st)) {
        sIdleSleepUnfocused = true;
        idleUndim();
        return;
    }
    if (sIdleSleepUnfocused) {
        sIdleSleepUnfocused = false;
        mLastInputMs = mLastPointerMs = nowMs;   // focus regained: the timeout counts from here
        return;
    }

    const int64_t lastMs = mLastInputMs > mLastPointerMs ? mLastInputMs : mLastPointerMs;
    switch (nanoidle::idlePhase(nowMs, lastMs, timeoutMs)) {
        case nanoidle::Phase::Awake:
            idleUndim();   // any input while dimmed brightens it again (the press acts too, as on Android)
            return;
        case nanoidle::Phase::Dim:
            idleDim();
            return;
        case nanoidle::Phase::Sleep:
            break;
    }

    ALOGI("NanoMenu: no input for %lld ms (screen timeout %lld ms) -> sleeping",
          (long long)(nowMs - lastMs), (long long)timeoutMs);
    // The sleep blanks the panel and its wake restores the user's level.
    mIdleDimmed = false;
    if (sDrmActive) {
        // DRM-direct home: the same path as the power button and the lid. It
        // blanks our panels, drives PowerManager standby, and on wake stamps
        // mLastInputMs so the timer restarts (a false return means it shut down).
        enterDrmSleep();
    } else {
        // A home drawn through SurfaceFlinger, grabbing input or not: the framework owns the
        // display; ask it to sleep (KEYCODE_SLEEP via the nano-dosleep service) and let the
        // render loop follow sys.screen.state as it does for a framework-driven sleep.
        property_set("sys.gammaos.nano.dosleep", "1");
    }
    mLastInputMs = mLastPointerMs = android::uptimeMillis();
}

// The dim before Nano's own sleep (NanoIdlePolicy.h dimLevel): every backlight node and the
// lights HAL, as applyBrightness drives them, without touching the user's saved level.
void NanoMenu::idleDim() {
    if (mIdleDimmed) return;
    mIdleDimmed = true;
    const int level = nanoidle::dimLevel(mBrightness);
    nanobl::nanoBacklightSet(level);
    int halLevel = level * mMaxBrightness / 255;
    if (halLevel < 1) halLevel = 1;
    setBrightnessViaHal(halLevel);
    ALOGI("NanoMenu: screen timeout near -> dimmed to %d (level %d)", level, mBrightness);
}

// A Developer Options row's write applies at once (parity-13), not at the 15 s refresh.
void NanoMenu::noteDeveloperOptionWrite(const std::string& key, const std::string& val) {
    if (key == "stay_on_while_plugged_in")
        mStayAwakeSetting.store(nanoidle::stayAwakeSettingOn(val));
    else if (key == "show_touches")
        mShowTouches.store(val == "1");
    else if (key == "pointer_location")
        mPointerLocation.store(val == "1");
}

// Show Touches and Pointer Location's two settings (parity-13), only where Nano draws them: on
// Linux each is a property store read, so once a second on the render thread costs nothing a
// frame would notice; on Android nanoDraws() is false and nothing is read (each read there is a
// `settings get` process). Called by idleSleepTick (the home, the shown overlay) and by the
// parked overlay's loop, so a row changed in another Nano process (the home, or the Quick Menu
// over the last game) shows within a second. The first call reads at once. When both go off, the
// contacts and the parked reader go too.
void NanoMenu::touchVizSettingsTick() {
    if (!nanoseam::touchviz::nanoDraws()) return;
    const int64_t nowMs = android::uptimeMillis();
    if (mTouchVizSettingsMs == 0 || nowMs - mTouchVizSettingsMs >= 1000) {
        mTouchVizSettingsMs = nowMs > 0 ? nowMs : 1;
        mShowTouches.store(readSettingValue(SettingSource::kSystem, "show_touches", "0") == "1");
        mPointerLocation.store(readSettingValue(SettingSource::kSystem, "pointer_location", "0") == "1");
    }
    const bool active = mShowTouches.load() || mPointerLocation.load();
    if (mTouchVizActive && !active) {
        for (auto& kv : mTouchVizBatches) kv.second.reset(mTouchViz, nowMs);
        mTouchVizBatches.clear();
        touchVizParkedClose();
        mTouchViz.clear();
        requestFrame();   // the last dots go from the home's frame
    }
    mTouchVizActive = active;
}

// A touchscreen's own events at the home and in Nano's menus (pollInput, after its touch routing:
// a panel whose touch Nano ignores feeds nothing), gathered a report at a time (EvdevBatch).
void NanoMenu::touchVizEvent(int fd, int type, int code, int value) {
    if (!nanoseam::touchviz::nanoDraws()) return;
    if (!mShowTouches.load() && !mPointerLocation.load()) return;
    auto it = mTouchVizBatches.find(fd);
    if (it == mTouchVizBatches.end()) {
        it = mTouchVizBatches.emplace(fd, nanotouchviz::EvdevBatch{}).first;
        touchVizSetupBatch(fd, it->second);
        // A finger already down (held as the menu opened) sends no tracking id again: read from the device.
        // The slot and BTN_TOUCH are the menu's own, as of the events before this one.
        const TouchPanel& p = touchPanel(fd);
        if (touchVizReadSlots(fd, p.range, it->second, p.slot, p.btn)) requestFrame();
    }
    const nanotouch::TouchRange& range = touchPanel(fd).range;
    it->second.feed(mTouchViz, type, code, value, android::uptimeMillis(),
                    [this, &range](int rx, int ry, float& x, float& y) { return touchVizMap(range, rx, ry, x, y); });
}

// The report's contacts into the model, at its SYN_REPORT, in panel pixels after the existing
// touch mounting (touchMapRaw), so the dots land under the finger in every rotation. Only a
// touchscreen's report (never a pad's), and only where Nano draws them (the seam).
void NanoMenu::touchVizFeed(int fd) {
    if (!nanoseam::touchviz::nanoDraws()) return;
    if (!mShowTouches.load() && !mPointerLocation.load()) return;
    auto panel = mTouchPanels.find(fd);
    if (panel == mTouchPanels.end() || !panel->second.direct) return;
    auto it = mTouchVizBatches.find(fd);
    if (it == mTouchVizBatches.end()) return;
    const nanotouch::TouchRange& range = panel->second.range;
    if (it->second.feed(mTouchViz, EV_SYN, SYN_REPORT, 0, android::uptimeMillis(),
                        [this, &range](int rx, int ry, float& x, float& y) { return touchVizMap(range, rx, ry, x, y); }))
        requestFrame();
}

// SYN_DROPPED on a touchscreen: pollInput skips its events through the next SYN_REPORT, so the
// batch drops its partial report; touchVizResync reads the device back at that report.
void NanoMenu::touchVizDropped(int fd) {
    auto it = mTouchVizBatches.find(fd);
    if (it == mTouchVizBatches.end()) return;
    it->second.feed(mTouchViz, EV_SYN, SYN_DROPPED, 0, android::uptimeMillis(),
                    [](int, int, float&, float&) { return false; });
}

void NanoMenu::touchVizResync(int fd) {
    auto it = mTouchVizBatches.find(fd);
    if (it == mTouchVizBatches.end()) return;
    // Also when touchResync read it since the drop: the rest of the packet, skipped, may have come after.
    const TouchPanel& p = touchPanel(fd);
    if (touchVizReadSlots(fd, p.range, it->second, p.slot, p.btn)) requestFrame();
}

void NanoMenu::touchVizGone(int fd) {
    auto it = mTouchVizBatches.find(fd);
    if (it == mTouchVizBatches.end()) return;
    if (it->second.reset(mTouchViz, android::uptimeMillis())) requestFrame();
    mTouchVizBatches.erase(it);
}

// A touchscreen's pressure and touch-major ranges and whether it has slots, for its batch.
void NanoMenu::touchVizSetupBatch(int fd, nanotouchviz::EvdevBatch& b) {
    struct input_absinfo a{};
    const int pressureMax = ioctl(fd, EVIOCGABS(ABS_MT_PRESSURE), &a) == 0 && a.maximum > 0 ? a.maximum : 0;
    a = {};
    const int majorMax = ioctl(fd, EVIOCGABS(ABS_MT_TOUCH_MAJOR), &a) == 0 && a.maximum > 0 ? a.maximum : 0;
    b.setRanges(pressureMax, majorMax);
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    unsigned long abs[(ABS_CNT + kBits - 1) / kBits] = {};
    b.setSlotted(ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs)), abs) >= 0 &&
                 ((abs[ABS_MT_SLOT / kBits] >> (ABS_MT_SLOT % kBits)) & 1UL) != 0);
}

// A dot is a finger's: after a mouse click touchMapRaw hands back the cursor until a finger's event
// is routed, and the dots are read before that. The menu's own routing stays as it is.
bool NanoMenu::touchVizMap(const nanotouch::TouchRange& range, int rawX, int rawY, float& x, float& y) {
    const bool fromPointer = mTouchFromPointer;
    mTouchFromPointer = false;
    const bool placed = touchMapRaw(range, rawX, rawY, x, y);
    mTouchFromPointer = fromPointer;
    return placed;
}

// The parked reader's device as it is now (after a drop, or as the reader starts). Only for its own fd,
// read empty: EVIOCGKEY makes the kernel throw away the key events still queued on the fd it is asked on
// (evdev_handle_get_val), which on the menu's would be a BTN_TOUCH pollInput has yet to read.
bool NanoMenu::touchVizReadDevice(int fd, const nanotouch::TouchRange& range, nanotouchviz::EvdevBatch& b) {
    struct input_absinfo a{};
    const int slot = ioctl(fd, EVIOCGABS(ABS_MT_SLOT), &a) == 0 ? a.value : 0;
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    unsigned long keys[(KEY_CNT + kBits - 1) / kBits] = {};
    const bool btn = ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) >= 0 &&
                     ((keys[BTN_TOUCH / kBits] >> (BTN_TOUCH % kBits)) & 1UL) != 0;
    return touchVizReadSlots(fd, range, b, slot, btn);
}

// The device's contacts as it holds them now, as touchResync reads them, with the slot and BTN_TOUCH
// given: a device that can't be read has nothing down. Takes no event from the fd's queue. True when
// the model changed.
bool NanoMenu::touchVizReadSlots(int fd, const nanotouch::TouchRange& range, nanotouchviz::EvdevBatch& b, int slot,
                                 bool btn) {
    constexpr int kSlots = nanotouchviz::kMaxSlots;
    struct { uint32_t code; int32_t v[kSlots]; } mt{};
    int ids[kSlots], xs[kSlots] = {}, ys[kSlots] = {};
    std::fill(ids, ids + kSlots, -1);
    int n = 0;
    mt.code = ABS_MT_TRACKING_ID;
    std::fill(mt.v, mt.v + kSlots, -1);
    if (ioctl(fd, EVIOCGMTSLOTS(sizeof(mt)), &mt) >= 0) {
        std::copy(mt.v, mt.v + kSlots, ids);
        n = kSlots;
        mt.code = ABS_MT_POSITION_X;
        if (ioctl(fd, EVIOCGMTSLOTS(sizeof(mt)), &mt) >= 0) std::copy(mt.v, mt.v + kSlots, xs);
        mt.code = ABS_MT_POSITION_Y;
        if (ioctl(fd, EVIOCGMTSLOTS(sizeof(mt)), &mt) >= 0) std::copy(mt.v, mt.v + kSlots, ys);
    }
    return b.resync(mTouchViz, slot, btn, ids, xs, ys, n, android::uptimeMillis(),
                    [this, &range](int rx, int ry, float& x, float& y) { return touchVizMap(range, rx, ry, x, y); });
}

void NanoMenu::idleUndim() {
    if (!mIdleDimmed) return;
    mIdleDimmed = false;
    applyBrightness();   // the user's level; the Settings mirror skips a level it already has
}

// This instance's screen hold for PowerManagerService (GammaosNanoScreenPin), set only when it
// changes. The home and the resident overlay each have their own, so one never clears the
// other's; init clears a stopped instance's (gammaos-nano.rc) and each clears its own at start.
// The platform sets it (NanoPlatform.h Power::setScreenHold: the firmware's property; Linux has no
// other timer, so nothing).
void NanoMenu::publishScreenHold(bool hold) {
    const int8_t want = hold ? 1 : 0;
    if (mScreenHoldPublished == want) return;
    mScreenHoldPublished = want;
    nanoplat::get().power->setScreenHold(mOverlayMode, hold);
}

// The home's sys.gammaos.nano.own_timeout for PowerManagerService (GammaosNanoScreenPin): 1 while it
// runs the screen timeout itself, so the framework, which sees none of its d-pad, stick or touch
// motion, does not sleep it too. Set only when it changes; the resident overlay never sets it. init
// clears it when the home stops (gammaos-nano.rc) and the home clears it at start. The platform sets
// it (NanoPlatform.h Power::setOwnTimeout: the firmware's property; Linux's home is the only timer,
// so nothing).
void NanoMenu::publishOwnTimeout(bool own) {
    if (mOverlayMode) return;
    const int8_t want = own ? 1 : 0;
    if (mOwnTimeoutPublished == want) return;
    mOwnTimeoutPublished = want;
    nanoplat::get().power->setOwnTimeout(own);
}

bool NanoMenu::enterDrmSleep(bool alreadyAsleep) {
    nanoplat::Power& platformPower = *nanoplat::get().power;
    platformPower.sleepBegins();
    // The render thread is about to block in the wait loop below, so the render
    // heartbeat stops. Tell the watchdog this is intentional: otherwise it aborts
    // the oneshot home process after ~8s, the panel never relights, the power
    // button looks dead, and any background music is torn down (see the watchdog
    // in NanoMenuRender.cpp).
    mInDrmSleep.store(true, std::memory_order_relaxed);
    // A pop-up does not stay up, armed, behind the dark panel: it comes back after the wake.
    promptSetAside("screen off");
    // A video player session does not survive sleep (the decoder is silent and a running
    // codec/worker through standby just wastes power); tear it fully down before parking.
    videoHardFree();
    // The DSi home BGM (menu_ambiance) must NOT keep playing behind the blanked panel
    // (user: suspend properly). Fully close it before parking, not just stop() it:
    // a stop() only pauses the AAudio stream, which keeps AudioFlinger's mixer
    // thread out of standby so it holds the AudioMix wakelock and blocks the suspend
    // below. It reopens on demand; the home restarts the ambiance on wake.
    ambianceRest();
    // If music is actively playing, keep it playing with the screen off: blank the
    // panel but do NOT drive a full system suspend (which would freeze the decoder
    // and AAudio threads), and hold a kernel wakelock so the SoC stays up. The
    // user pressed power expecting the track to keep going, like any music player. A
    // station too: on Android its open stream keeps the device up anyway.
    bool keepAudio = mpLoaded() && mMusicPlayer.isPlaying();
    // Set when we have disabled BT LPM for this suspend so we can restore it on wake.
    bool btLpmDisabled = false;
    const bool btLpmFix = property_get_bool("persist.gammaos.nano.btlpmsleep", true);
    // Release the bluesleep wakelock if (and only if) BT is powered off, so a real
    // suspend is not blocked. Idempotent; restored on wake.
    auto releaseBtLpm = [&]() {
        if (btLpmFix && !btLpmDisabled && nanoBtPoweredOff()
            && nanoBtLpmSet(0)) {
            btLpmDisabled = true;
            ALOGI("NanoMenu: BT off -> disabled BT LPM (released bluesleep) so the SoC can suspend");
        }
    };

    // Blank our DRM-owned panels: clear the slot-0 AHB FBOs (what drmFrameEnd
    // scans out) and turn every backlight off, so the wake-time recommit
    // relights onto black rather than a stale frame.
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    if (sDrmZeroCopy && sAhbRingPrimary[0].glFbo) {
        glBindFramebuffer(GL_FRAMEBUFFER, sAhbRingPrimary[0].glFbo);
        glClear(GL_COLOR_BUFFER_BIT);
        if (sAhbRingSecondary[0].glFbo) {
            glBindFramebuffer(GL_FRAMEBUFFER, sAhbRingSecondary[0].glFbo);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    } else {
        glClear(GL_COLOR_BUFFER_BIT);
    }
    drmFrameEnd(mDisplay, mSurface);
    nanobl::nanoBacklightSet(0);
    setBrightnessViaHal(0);
    libraryWriterFlush();   // the Resume position from above: the battery may run out in the sleep
    // Drop to the powersave governor (lowest clocks) while the screen is off - audio
    // decode + the poll run comfortably there. Restored on wake. Publish the
    // screen-off state so the BT stability monitor reverts to powersave (not the
    // user's perf mode) if A2DP audio stops while the screen is off. Not while a
    // computer copies files over MTP (nanoScreenOffClock).
    property_set("sys.gammaos.nano.screenoff", "1");
    nanoScreenOffClock();

    // Drive the WHOLE device into a real PowerManager suspend (not just a
    // blanked busy-poll): the nano-dosleep init service injects KEYCODE_SLEEP
    // (nano's bootstrap mount namespace cannot run app_process directly) so
    // PowerManager runs its normal goToSleep -> doze -> suspend. Before
    // boot_completed PowerManager is not ready, so fall back to the legacy
    // blank + 60s-then-shutdown.
    // Drive proper Android standby (display off / low power) in BOTH cases once the
    // framework is up. The difference is the wakelock: when music is playing we hold
    // the nano_music kernel wakelock FIRST, which blocks suspend-to-RAM, so
    // PowerManager.goToSleep dozes (display off via the framework) but the SoC stays
    // up and the decode/AAudio threads keep running. Without engaging the framework
    // the lights HAL re-asserts the backlight and the panel never actually turns off.
    bool pmSleep = alreadyAsleep || property_get_bool("sys.boot_completed", false);
    if (keepAudio) {
        int wl = open("/sys/power/wake_lock", O_WRONLY | O_CLOEXEC);
        ssize_t n = (wl >= 0) ? write(wl, "nano_music", 10) : -1;
        if (wl >= 0) close(wl);
        if (n < 0)
            ALOGE("NanoMenu: failed to hold music wake_lock (errno %d) - audio may die on sleep", errno);
        else
            ALOGI("NanoMenu: screen off, music playing -- staying awake, audio continues");
        // Engage framework standby too (wakelock already held -> doze, not suspend).
        if (pmSleep && !alreadyAsleep) property_set("sys.gammaos.nano.dosleep", "1");
    } else if (pmSleep) {
        ALOGI("NanoMenu: services up -> PowerManager system sleep");
        if (!alreadyAsleep) property_set("sys.gammaos.nano.dosleep", "1");
        releaseBtLpm();   // BT off: drop the bluesleep wakelock so suspend-to-RAM works
    }

    bool asleep = true;
    int64_t sleepStart = android::uptimeMillis();
    mediakeys::SleepHold musicHold;   // since when nothing plays
    // Held the moment a wake is detected and released only after the panel is
    // relit, so the SoC cannot re-suspend in the gap between the power-button
    // wake and the framework taking over the display. Without this the device
    // wakes, nothing holds a wakelock, and SystemSuspend re-suspends within ~2s -
    // so the user has to press power several times over ~30s to win the handoff.
    // nano grabs the power key at the home (the framework never sees it), so this
    // bridge is on nano; the in-app path is the framework's and is unaffected.
    bool wokeWakelock = false;
    auto holdWakeWakelock = [&]() {
        if (wokeWakelock) return;
        int wl = open("/sys/power/wake_lock", O_WRONLY | O_CLOEXEC);
        if (wl >= 0) { ssize_t n = write(wl, "nano_wake", 9); (void)n; close(wl); }
        wokeWakelock = true;
    };
    // Slide/hall wake: on devices whose swivel/lid trigger is a KEY (e.g. the RG Rotate's
    // gpio-keys KEY_F12), opening it must also wake here, or nano stays parked in this loop
    // and its DSI command-mode panel is never re-committed - the backlight relights but the
    // display stays blank until a power press. The trigger is the same prop-configured event
    // as the slide handler (key_type/key_code/key_active); "open" is the key leaving its
    // engaged value. Gated on the slide up-action including "wake" so a device that does not
    // want wake-on-open is unaffected. EV_SW SW_LID is already handled below.
    const int slideKeyType   = property_get_int32("persist.gammaos.rotate.key_type", EV_KEY);
    const int slideKeyCode   = property_get_int32("persist.gammaos.rotate.key_code", 88);
    const int slideKeyActive = property_get_int32("persist.gammaos.rotate.key_active", 1);
    bool slideWakeOnOpen = false;
    if (property_get_bool("persist.gammaos.rotate.enabled", false)) {
        char upAct[PROPERTY_VALUE_MAX] = {};
        property_get("persist.gammaos.rotate.up_action", upAct, "");
        slideWakeOnOpen = slideActionHas(upAct, "wake");
    }
    // Wait for the wake source with EPOLLWAKEUP. The framework EventHub reads
    // input exactly this way, which is WHY in-app wake is reliable on the first
    // press: with EPOLLWAKEUP the kernel holds a wakeup source from the instant
    // an input event is queued, through the epoll_wait that returns it, until
    // the next epoll_wait - so the SoC cannot re-suspend before this (frozen)
    // thread is scheduled to read the event. nano EVIOCGRABs the devices and
    // used to wait with a plain poll(), which has NO such guarantee: the power
    // press woke the kernel for ~2s, but if this thread wasn't scheduled in that
    // window the system re-suspended with the event still buffered, so the first
    // press (or two) was lost and the user had to mash power 3+ times. nano runs
    // as root so it has CAP_BLOCK_SUSPEND, the capability EPOLLWAKEUP requires.
    int wakeEpoll = epoll_create1(EPOLL_CLOEXEC);
    auto watchInputs = [&]() {   // every open device; one already watched is refused, which changes nothing
        for (int fd : mInputFds) {
            if (fd < 0) continue;
            struct epoll_event ev = {};
            ev.events = EPOLLIN | EPOLLWAKEUP;
            ev.data.fd = fd;
            epoll_ctl(wakeEpoll, EPOLL_CTL_ADD, fd, &ev);
        }
    };
    if (wakeEpoll >= 0) {
        watchInputs();
        // A controller that connects during the sleep is opened and watched too (below): docked, its
        // button must wake the console.
        if (mInotifyFd >= 0) {
            struct epoll_event ev = {};
            ev.events = EPOLLIN | EPOLLWAKEUP;
            ev.data.fd = mInotifyFd;
            epoll_ctl(wakeEpoll, EPOLL_CTL_ADD, mInotifyFd, &ev);
        }
    } else {
        ALOGE("NanoMenu: epoll_create1 failed (errno %d) - wake may need extra presses", errno);
    }
    // Docks (usbguard::DockWake): a monitor or dock plugged in during the sleep wakes the Cube, so the
    // monitor shows a picture, and while docked a controller's button does (usbguard::dockWakeInput).
    // The kernel's Type-C and DRM uevents (with EPOLLWAKEUP, as the input) say when to look again,
    // and a look every few seconds catches one missed. Docked on outside power, the nano_dock
    // wakelock keeps the SoC up for the controllers (dockTick re-arms it too).
    bool sleepDocked = dockedNow();
    usbguard::DockWake dockWake;
    dockWake.sleep(sleepDocked);
    int64_t dockLookMs = android::uptimeMillis();
    auto armDockAwake = [&]() {
        if (!usbguard::holdDockAwake(sleepDocked, true, externalPowerNow())) return;
        int wl = open("/sys/power/wake_lock", O_WRONLY | O_CLOEXEC);
        if (wl >= 0) { ssize_t n = write(wl, "nano_dock 60000000000", 21); (void)n; close(wl); }
    };
    armDockAwake();
    int ueventFd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
    if (ueventFd >= 0) {
        struct sockaddr_nl nl = {};
        nl.nl_family = AF_NETLINK;
        nl.nl_groups = 1;   // the kernel's own uevents
        if (bind(ueventFd, reinterpret_cast<struct sockaddr*>(&nl), sizeof nl) != 0) { close(ueventFd); ueventFd = -1; }
    }
    if (ueventFd >= 0 && wakeEpoll >= 0) {
        struct epoll_event ev = {};
        ev.events = EPOLLIN | EPOLLWAKEUP;
        ev.data.fd = ueventFd;
        epoll_ctl(wakeEpoll, EPOLL_CTL_ADD, ueventFd, &ev);
    }
    if (alreadyAsleep) {
        struct input_event d;
        for (int dfd : mInputFds) {
            while (read(dfd, &d, sizeof(d)) == sizeof(d)) { ssReleaseTaken(d); nanotrig::observe(dfd, d); }
        }
        navRelease(NavDir::None);   // a direction held at the tap: its release is read, and dropped, here
    }
    int64_t plugLookMs = android::uptimeMillis();
    while (asleep) {
        // Block on the input fds so the CPU can idle / suspend (a busy poll
        // would keep it awake and defeat the suspend). With PowerManager
        // engaged, block indefinitely: the system suspends and this thread
        // freezes here until a wake source fires. Otherwise cap the wait at
        // the remaining 60s budget.
        int timeoutMs = -1;
        if (keepAudio) {
            timeoutMs = 250;   // the remote's buttons, and the next track
        } else if (!pmSleep) {
            int64_t left = 60000 - (android::uptimeMillis() - sleepStart);
            if (left <= 0) {
                ALOGI("NanoMenu: sleep timeout, shutting down");
                if (wakeEpoll >= 0) close(wakeEpoll);
                if (ueventFd >= 0) close(ueventFd);
                prepareShutdown("shutdown");
                mInDrmSleep.store(false, std::memory_order_relaxed);
                return false;
            }
            timeoutMs = (int)left;
        }
        const int lookMs = platformPower.sessionSleeps() ? 300 : 5000;   // sleepEnded, or the dock look
        if (timeoutMs < 0 || timeoutMs > lookMs) timeoutMs = lookMs;   // at least this often
        bool plugEvent = false;   // an input device came or went
        if (wakeEpoll >= 0) {
            struct epoll_event evs[16];
            const int got = epoll_wait(wakeEpoll, evs, 16, timeoutMs);
            for (int i = 0; i < got; i++) plugEvent = plugEvent || evs[i].data.fd == mInotifyFd;
        } else {
            // Fallback if epoll setup failed: the legacy poll() wait (no
            // EPOLLWAKEUP, so the multi-press hazard above can recur).
            struct pollfd pfds[16];
            int nf = 0;
            for (int fd : mInputFds) {
                if (fd >= 0 && nf < 16) { pfds[nf].fd = fd; pfds[nf].events = POLLIN; nf++; }
            }
            poll(pfds, nf, timeoutMs);
        }
        if (plugEvent || android::uptimeMillis() - plugLookMs >= 5000) {
            plugLookMs = android::uptimeMillis();
            checkInputHotplug();
            if (wakeEpoll >= 0) watchInputs();
        }
        struct input_event wake;
        for (int wfd : mInputFds) {
            while (read(wfd, &wake, sizeof(wake)) == sizeof(wake)) {
                ssReleaseTaken(wake);
                nanotrig::observe(wfd, wake);
                // Wake on a power-button press OR the lid opening (SW_LID -> 0).
                if (wake.type == EV_KEY && wake.code == KEY_POWER
                    && wake.value == 1) {
                    asleep = false;
                    // The waking press bypasses the pollInput EV_KEY stamp
                    // (this loop consumes it), so stamp here or the menu could
                    // wake straight into the idle frame rate.
                    mLastInputMs = android::uptimeMillis();
                } else if (wake.type == EV_SW && wake.code == SW_LID
                           && wake.value == 0) {
                    asleep = false;
                    mLastInputMs = android::uptimeMillis();
                } else if (slideWakeOnOpen
                           && wake.type == slideKeyType && wake.code == slideKeyCode
                           && wake.value != 2                    // ignore EV_KEY auto-repeat
                           && wake.value != slideKeyActive) {     // trigger left its engaged value = opened
                    asleep = false;
                    mLastInputMs = android::uptimeMillis();
                } else if (usbguard::dockWakeInput(wake.type, wake.code, wake.value, sleepDocked)) {
                    // Docked: a controller's button or d-pad wakes it, as the power button does.
                    asleep = false;
                    mLastInputMs = android::uptimeMillis();
                    ALOGI("NanoMenu: a button on a docked Cube -> waking");
                } else if (usbguard::dockWakeInput(wake.type, wake.code, wake.value, true)
                           && nanoseam::dock::heldAwakeForDock()) {
                    // The same button while the platform holds the device up for a dock (Linux: the
                    // session's docked doze; platform/seams/Dock.h). The firmware's is always false:
                    // dockedNow() above already covers its docks.
                    asleep = false;
                    mLastInputMs = android::uptimeMillis();
                    ALOGI("NanoMenu: a button while the platform holds a dock -> waking");
                }
            }
        }
        // Linux: the session woke the device for something this loop does not see (a charger).
        if (asleep && platformPower.sleepEnded()) {
            ALOGI("NanoMenu: the session woke the device -> waking");
            asleep = false;
            mLastInputMs = android::uptimeMillis();
        }
        // Docks: looked at on a Type-C or DRM uevent, and every few seconds.
        bool dockEvent = false;
        if (ueventFd >= 0) {
            char ub[2048];
            ssize_t un;
            while ((un = recv(ueventFd, ub, sizeof(ub) - 1, MSG_DONTWAIT)) > 0) {
                ub[un] = 0;   // "action@devpath" comes first
                if (strstr(ub, "typec") || strstr(ub, "drm")) dockEvent = true;
            }
        }
        if (asleep && (dockEvent || android::uptimeMillis() - dockLookMs >= 5000)) {
            dockLookMs = android::uptimeMillis();
            sleepDocked = dockedNow();
            if (dockWake.update(sleepDocked)) {
                ALOGI("NanoMenu: a monitor or dock connected -> waking");
                asleep = false;
                mLastInputMs = android::uptimeMillis();
            } else {
                armDockAwake();
            }
        }
        // Woke: pin the SoC up immediately so it cannot re-suspend before the
        // wake handling below relights the panel and the framework takes over.
        if (!asleep) holdWakeWakelock();
        // Keep the album playing through track changes while the screen is off
        // (audio-only, no GL touched), as musicTick does. The remote's buttons work on; they
        // neither wake the screen nor count as input.
        if (keepAudio) {
            if (mediaKeysTick()) musicHold.button(android::uptimeMillis());
            mpAutoAdvance();
        }
        // No more audio to play: at the end of the queue (repeat off) mpStep issues a
        // Pause, so the player no longer plays (during a track-to-track advance, which calls
        // mpPlayCurrent, it does not for a moment only). When that holds for a couple of
        // seconds, or for a while after the remote's last button (its Pause or Stop: Play must
        // still find the device up), release the music wakelock and hand off to a real low-power
        // system sleep, like normal Android when a playlist finishes.
        if (keepAudio && musicHold.over(android::uptimeMillis(), mMusicPlayer.isPlaying())) {
            int wl = open("/sys/power/wake_unlock", O_WRONLY | O_CLOEXEC);
            if (wl >= 0) { ssize_t n = write(wl, "nano_music", 10); (void)n; close(wl); }
            ALOGI("NanoMenu: music finished -> releasing wakelock, system sleep");
            keepAudio = false;
            pmSleep = alreadyAsleep || property_get_bool("sys.boot_completed", false);
            if (pmSleep) {
                if (!alreadyAsleep) property_set("sys.gammaos.nano.dosleep", "1");
                releaseBtLpm();
            }
            sleepStart = android::uptimeMillis();   // restart the legacy 60s budget if PM is unavailable
        }
    }
    // With no music kept, nothing read the remote's buttons: one pressed in the sleep is not
    // carried out now.
    if (!keepAudio) mediaKeysTick(/*run=*/false);
    // Drop the EPOLLWAKEUP source now that we own the wake (holdWakeWakelock took
    // an explicit nano_wake wakelock above to bridge the relight below).
    if (wakeEpoll >= 0) { close(wakeEpoll); wakeEpoll = -1; }
    if (ueventFd >= 0) { close(ueventFd); ueventFd = -1; }
    // Woke. We always drove framework standby (dosleep) when boot_completed, so wake
    // PowerManager via an injected KEYCODE_WAKEUP (it never saw the wake source, so it
    // will not auto-wake). Release the music wakelock LAST - after dowake - so the SoC
    // cannot suspend in the gap before KEYCODE_WAKEUP is delivered.
    if (pmSleep) {
        property_set("sys.gammaos.nano.dosleep", "0");
        property_set("sys.gammaos.nano.dowake", "1");
        ALOGI("NanoMenu: waking PowerManager (KEYCODE_WAKEUP)");
    }
    if (keepAudio) {
        int wl = open("/sys/power/wake_unlock", O_WRONLY | O_CLOEXEC);
        if (wl >= 0) { ssize_t n = write(wl, "nano_music", 10); (void)n; close(wl); }
    }
    // Restore BT LPM to the boot state we found it in, so BT-enable behaviour is
    // byte-identical to shipping outside of nano's suspend window.
    if (btLpmDisabled) {
        nanoBtLpmSet(1);
        ALOGI("NanoMenu: woke -> restored BT LPM");
    }
    usleep(200000);
    { struct input_event d; for (int dfd : mInputFds) {
        while (read(dfd, &d, sizeof(d)) == sizeof(d)) { ssReleaseTaken(d); nanotrig::observe(dfd, d); } } }
    inputDrained();   // a direction or button held as the sleep began may have been let go in it
    touchResync(-1, true);
    // Kernel resume re-enables the CRTCs with NO planes attached (rockchip
    // vop2 confirmed; every legacy page flip then EBUSYs forever and both
    // panels stay black behind a lit backlight). Re-commit the full modeset
    // + reset the flip bookkeeping BEFORE relighting so the panels come back
    // showing content. pollInput runs on the render thread, which owns all
    // DRM/GL state, so this is race-free. Idempotent and harmless on the
    // legacy pre-boot_completed path that never suspended.
    drmResumeRecommit();
    {
        int sysfs_val = mBrightness * mMaxBrightness / 255;
        if (sysfs_val < 1) sysfs_val = 1;
        nanobl::nanoBacklightSet(mBrightness);
        setBrightnessViaHal(sysfs_val);
    }
    property_set("sys.gammaos.nano.screenoff", "0");
    nanoRestorePerfClock();   // restore the user's performance mode (was powersave while off)
    // Hold nano_wake until the framework actually owns wakefulness. The wake key
    // is injected via `input keyevent 224` -> app_process, which on a low-RAM
    // device (1GB Brick) can take SECONDS to cold-start, deliver KEYCODE_WAKEUP
    // and have PowerManager wake the display. PowerManagerService sets
    // sys.screen.state=on exactly when it turns the display on and holds its
    // display suspend-blocker. Releasing nano_wake after a fixed delay let the
    // SoC re-suspend in that gap (kernel trace: "PM: suspend entry" at the same
    // instant as "woke up", then a press/re-suspend ping-pong on event0), so the
    // user had to mash power. nano_wake (a kernel wakelock) blocks BOTH the
    // framework SystemSuspend AND the vendor forced-suspend handshake, so keep it
    // until sys.screen.state=on, re-injecting the wake key once if it stalls, with
    // a hard cap so a truly stuck framework can't pin the render thread forever.
    // On Linux no framework publishes the key: the wait would be the whole cap, 8 s of a lit, black
    // panel after each sleep of the screen timeout.
    if (pmSleep && wokeWakelock && !platformPower.sessionSleeps()) {
        const int64_t waitStart = android::uptimeMillis();
        const int64_t maxWaitMs = 8000;
        bool reinjected = false;
        char ss[PROP_VALUE_MAX];
        for (;;) {
            property_get("sys.screen.state", ss, "off");
            if (strcmp(ss, "on") == 0) {
                ALOGI("NanoMenu: framework awake (screen on) after %lldms",
                      (long long)(android::uptimeMillis() - waitStart));
                // The composer re-applies baseparameter's BCSH on screen-on; put the stored
                // Screen Calibration back on top so a change not yet mirrored is not lost.
                screencal::applyFromProps();
                break;
            }
            int64_t elapsed = android::uptimeMillis() - waitStart;
            if (elapsed >= maxWaitMs) {
                ALOGW("NanoMenu: PowerManager wake unconfirmed after %lldms, releasing wakelock anyway",
                      (long long)elapsed);
                break;
            }
            if (!reinjected && elapsed >= 2000) {
                // The first KEYCODE_WAKEUP may have been lost to a re-suspend
                // before app_process delivered it; retry the injection once.
                property_set("sys.gammaos.nano.dowake", "1");
                reinjected = true;
                ALOGI("NanoMenu: re-injecting KEYCODE_WAKEUP (screen still off after 2s)");
            }
            usleep(100000);   // 100ms
        }
    }
    // Framework now holds its own display suspend-blocker (or we hit the cap).
    // Drop our bridge.
    if (wokeWakelock) {
        int wl = open("/sys/power/wake_unlock", O_WRONLY | O_CLOEXEC);
        if (wl >= 0) { ssize_t n = write(wl, "nano_wake", 9); (void)n; close(wl); }
        wokeWakelock = false;
    }
    {   // awake: the dock no longer keeps the SoC up (a write of a lock not held changes nothing)
        int wl = open("/sys/power/wake_unlock", O_WRONLY | O_CLOEXEC);
        if (wl >= 0) { ssize_t n = write(wl, "nano_dock", 9); (void)n; close(wl); }
    }
    ALOGI("NanoMenu: woke up");
    mInDrmSleep.store(false, std::memory_order_relaxed);
    mDisplayDirty = true;   // the recommit above left the panels with no frame
    mSettledMs = 0;
    return true;
}

// The touchscreen over a screen that registers its inputs as touch zones (NanoTouch.h): the finger's
// down, moves and up go to the zones the last frame drew.
void NanoMenu::touchZonesFrame() {
    float px, py;
    if (!touchMapRaw(mTouchRawX, mTouchRawY, px, py)) { mTouchWasDown = mTouchDown; return; }
    const bool down = mTouchDown, downEdge = down && !mTouchWasDown, upEdge = !down && mTouchWasDown;
    mTouchWasDown = mTouchDown;
    const int64_t now = android::uptimeMillis();
    float spaceW, spaceH;
    touchSpaceSize(spaceW, spaceH);   // the panel's size for a touch on its own game list beside a monitor
    TouchZones& tz = touchZonesForInput();
    const float unit = std::min(spaceW, spaceH);
    tz.setSlop(std::max(10.0f, unit / 60.0f));   // as touchSlopPx, at that size
    tz.setSwipeMin(unit * 0.08f);
    if (downEdge) {
        tz.down(px, py, now);
        TouchZones::Action act;
        if (tz.takeFired(act)) touchPress(std::move(act));
    } else if (down) {
        tz.move(px, py, now);
    } else if (upEdge) {
        tz.move(px, py, now);
        tz.up(now);
    } else {
        return;
    }
    mLastInputMs = now;
    mDisplayDirty = true;
}

void NanoMenu::touchPressButton(uint16_t code) {
    mKeyReplay.push_back({code, 1, true});
    mKeyReplay.push_back({code, 0, true});
}

void NanoMenu::touchHelpPrompt(const std::string& id, const TouchRect& r) {
    static const std::map<std::string, uint16_t> kButtons = {
        {"a", BTN_SOUTH}, {"b", BTN_EAST}, {"x", BTN_WEST}, {"y", BTN_NORTH},
        {"start", BTN_START}, {"back", BTN_SELECT}, {"select", BTN_SELECT},
        {"l", BTN_TL}, {"r", BTN_TR}, {"lt", BTN_TL2}, {"rt", BTN_TR2}, {"thumbstickclick", BTN_THUMBL},
    };
    // Two buttons in one prompt (the shoulders, the triggers): each half presses its own.
    static const std::map<std::string, std::pair<uint16_t, uint16_t>> kPairs = {
        {"lr", {BTN_TL, BTN_TR}}, {"ltrt", {BTN_TL2, BTN_TR2}},
    };
    auto pr = kPairs.find(id);
    if (pr != kPairs.end()) {
        const float half = r.w * 0.5f;
        touchButtonZone(pr->second.first, {r.x, r.y, half, r.h});
        touchButtonZone(pr->second.second, {r.x + half, r.y, half, r.h});
        return;
    }
    auto it = kButtons.find(id);
    if (it == kButtons.end()) return;   // a direction hint, not a button
    touchButtonZone(it->second, r);
}

// Where it was drawn, and around that up to a fingertip's size (about 6% x 9% of the screen's
// shorter side) as a margin that gives way to any other input under the finger.
void NanoMenu::touchButtonZone(uint16_t code, const TouchRect& r, bool onRelease) {
    const float unit = (float)std::min(mWidth, mHeight);
    auto press = [this, code]() { touchPressButton(code); };
    if (onRelease) {
        mTouch.tapMargin(r.grownTo(unit * 0.06f, unit * 0.09f), press);
        mTouch.tap(r, press);
        return;
    }
    mTouch.pressMargin(r.grownTo(unit * 0.06f, unit * 0.09f), press, r);
    mTouch.press(r, press);
}

// The next event to handle: a held-back key event first, then the device's own (the menu feed's
// from mMenuFeed). A device's own events include the BTN_TL2/BTN_TR2 press and release made from
// its analog trigger when it has no trigger key (NanoTriggerKeys.h: gammapad's virtual pad, a USB
// Xbox pad), right after the axis event and before its SYN_REPORT. They are not replays: the
// chords, Back and the pairs below take them as the pad's. gammapad's Trigger Keys
// (KEY_MACRO1/KEY_MACRO2, PhoneWindowManager's hotkeys only) are skipped.
bool NanoMenu::nextInputEvent(int fd, struct input_event& ev) {
    mKeyReplaying = !mKeyReplay.empty();
    mKeyReplayTouch = mKeyReplaying && mKeyReplay.front().touch;
    mKeyReplayHeld = mKeyReplaying && mKeyReplay.front().held;
    mMenuFeedRuleCode = -1;
    if (!mKeyReplaying && fd >= 0 && fd == mMenuFeedFd) {
        if (mMenuFeed.empty()) return false;
        ev = mMenuFeed.front();
        mMenuFeed.pop_front();
        if (!mMenuFeedRuleCodes.empty()) {
            mMenuFeedRuleCode = mMenuFeedRuleCodes.front();
            mMenuFeedRuleCodes.pop_front();
        }
        return true;
    }
    if (!mKeyReplaying) {
        while (nanotrig::readEvent(fd, &ev))
            if (!nanotrig::isPolicyKey(ev)) return true;
        return false;
    }
    ev = {};
    ev.type = EV_KEY;
    ev.code = mKeyReplay.front().code;
    ev.value = mKeyReplay.front().value;
    mKeyReplay.pop_front();
    return true;
}

void NanoMenu::menuFeedPoll(bool parked) {
    // No feed on this platform (the firmware: its overlay reads the device nodes, and its
    // silenceGamePad does nothing): there is no silence to keep in step and nothing to read, so
    // every input poll is spared the drop_input read and the feed's calls. mMenuFeedFd stays -1.
    if (!nanoseam::menuFeedPresent()) return;
    // Silenced exactly while Nano holds the app's input (drop_input), whichever site set it: the
    // overlay's show and hide, a pop-up's raise, the Control Center, a launch's commit.
    // Parked, the overlay reads no pad (the main loop never reaches pollInput), so it holds none:
    // the silence a hide left is ended here, and the feed's read below, as for any read while not
    // silenced, drops what waits and gives back a summon's lease the menu did not take (a raise
    // left to the CPU Quick Menu, one the relaunch guard held back).
    const bool drop = !parked && android::base::GetBoolProperty("sys.gammaos.nano.drop_input", false);
    if (drop != mGamePadSilenced) {
        nanoplat::get().input->silenceGamePad(drop);
        mGamePadSilenced = drop;
    }
    nanoseam::menuFeedStandby(mOverlayMode);   // the overlay instance stays reachable while parked
    std::vector<struct input_event> evs;
    std::vector<int> ruleCodes;
    nanoseam::readMenuFeed(&evs, &ruleCodes);
    // One stored code for each event (I1); a platform that gave none leaves the capture's old reading.
    ruleCodes.resize(evs.size(), -1);
    const int fd = nanoseam::menuFeedFd();
    if (fd != mMenuFeedFd) {
        // The feed ended or was replaced (padd restarted): what it held is let go, as for a device
        // whose queue was lost.
        if (mMenuFeedFd >= 0) inputEventsLost(mMenuFeedFd);
        mMenuFeed.clear();
        mMenuFeedRuleCodes.clear();
        mMenuFeedFd = fd;
    }
    if (fd >= 0) {
        mMenuFeed.insert(mMenuFeed.end(), evs.begin(), evs.end());
        mMenuFeedRuleCodes.insert(mMenuFeedRuleCodes.end(), ruleCodes.begin(), ruleCodes.end());
    }
}

void NanoMenu::menuSummon(int which, int seq) {
    if (seq != 0 && seq == mRaiseSummonSeq) {
        // The press this raise answered, its record later than the show key (RG ARC-D, 2026-12-28: the
        // Quick Menu closed 40 ms after it opened).
        mRaiseSummonSeq = 0;
        ALOGI("NanoMenu: summon %d on the menu feed is the raise's own", which);
        return;
    }
    ALOGI("NanoMenu: summon %d on the menu feed", which);
    if (which == overlayraise::kSummonQuickMenu) {
        // The function button let go on its own: its press and release, through everything that reads
        // them (a pop-up yields to the Quick Menu, a dialog opened from it closes, the Quick Menu
        // opens or closes).
        mKeyReplay.push_back({KEY_F10, 1});
        mKeyReplay.push_back({KEY_F10, 0});
        return;
    }
    // A chord with the function button: what takes every key before the chords are read (a pop-up,
    // a dock notice, the controller test and calibration, the colour picker) takes it too.
    if (mPromptUp || !mPromptSwallowUp.empty() || dockNoticeShowing() || mGpTestActive || mGpCalibActive
        || mCpActive)
        return;
    mAnbernicArmed = false;
    if (which == overlayraise::kSummonButtonMap) {
        if (bmapActive()) {
            bmapClose();
            return;
        }
        if (mOverlayMode && !mOverlayShown) return;
        bmap::DeviceId dev;
        if (!bmap::parseDeviceId(android::base::GetProperty("sys.gammaos.nano.bmap_dev", ""), &dev))
            dev = bmap::DeviceId();
        bmapOpenForChord(-1, 0, dev, false);
    } else if (which == overlayraise::kSummonApplications) {
        menuChordRun(hkcombo::kApplications, -1);   // Anbernic + Start's own path, its one-overlay gate included
    }
}

// A chord's button was let go, the Anbernic button still held or not: what the chord does.
void NanoMenu::menuChordRun(int hotkey, int fd) {
    if (hotkey == hkcombo::kSwitchScreen) {
        screenSwap();
    } else if (hotkey == hkcombo::kButtonMap) {
        bmapChordRun(fd);
    } else if (hotkey == hkcombo::kShader) {
        const bool on = property_get_bool("persist.gammaos.shader.enable", false);
        // A persist write waits for init's fsync: not on the render thread.
        std::thread([on] { property_set("persist.gammaos.shader.enable", on ? "0" : "1"); }).detach();
        ALOGI("NanoMenu: Anbernic+Select -> display shader %s", on ? "off" : "on");
        mDisplayDirty = true;
    } else if (hotkey == hkcombo::kApplications && mPs3Xmb && !bmapActive() && !mWaitForRelease
               && mLaunchFadeStart == 0 && !(mPspClockOn || mPspClockReveal > 0.0f)) {
        // One overlay at a time over a game (single53): Applications never opens over the Quick Menu (or
        // the keyboard); its own chord still closes it. The home is unchanged.
        const bool overGame = mOverlayMode && mOverlayShown && !mOverlayWallpaper;
        const nanogate::Verdict v = overGame ? overlayGate(nanogate::Chord::Applications)
                                             : nanogate::Verdict::Open;
        if (v == nanogate::Verdict::Swallow) return;   // nothing opens, nothing closes
        if (applicationsViewOpen()) closeApplicationsView();
        else openApplicationsView();
    }
}

// The pairs that open the Quick Menu now: Start + Select always, and the hotkey combo when it is
// another pair (read on each of their buttons' keys). A pair that changed starts over.
void NanoMenu::pairsRefresh() {
    mPairs[0].a = 0;   // hkcombo::kButtons: Start, Select
    mPairs[0].b = 1;
    const hkcombo::Combo c = devkeys::hotkeyCombo();
    const bool other = c.enabled && c != hkcombo::startSelect();
    const int a = other ? c.button[0] : -1, b = other ? c.button[1] : -1;
    if (mPairs[1].a != a || mPairs[1].b != b) {
        mPairs[1] = ButtonPair();
        mPairs[1].a = a;
        mPairs[1].b = b;
    }
}

bool NanoMenu::pairAnyHeld() const {
    for (bool h : mPairHeld) if (h) return true;
    return false;
}

void NanoMenu::pairMarkUsed(int except) {
    for (auto& p : mPairs)
        if (p.a >= 0 && !p.has(except) && (mPairHeld[p.a] || mPairHeld[p.b])) p.used = true;
}

// Start and Select, and the hotkey combo's buttons, are held back until they are let go. Let go on
// its own, the button's press and release are handled then; a pair pressed together opens or closes
// the Quick Menu once both are up; with another key pressed meanwhile, they do nothing. Returns true
// when the event is taken.
bool NanoMenu::pairButtonKey(uint16_t code, int32_t value) {
    const int i = hkcombo::indexOfLinux(code);
    if (i < 0) return false;
    if (value == 2) return true;
    if (value == 1) {
        for (auto& p : mPairs) if (p.has(i) && !mPairHeld[p.partner(i)]) p.chord = p.used = false;
        pairMarkUsed(i);   // a button of another pair is another key for that one
        mPairHeld[i] = true;
        mPairFd[i] = mCurrentInputFd;
        for (auto& p : mPairs) if (p.has(i) && mPairHeld[p.partner(i)]) p.chord = true;
        return true;
    }
    if (!mPairHeld[i]) return true;   // its press was taken elsewhere (an Anbernic chord, or before nano showed)
    mPairHeld[i] = false;
    bool chord = false, used = false;
    for (auto& p : mPairs) {
        if (!p.has(i)) continue;
        used = used || p.used;
        if (!p.chord) continue;
        chord = true;
        if (!mPairHeld[p.a] && !mPairHeld[p.b] && !p.used && !mSetupWizardActive) {
            p.used = true;   // once
            quickMenuButtonReleased();
        }
    }
    if (chord) return true;
    if (!used) {
        mKeyReplay.push_back({code, 1, mKeyReplayTouch});
        mKeyReplay.push_back({code, 0, mKeyReplayTouch});
    }
    return true;
}

// Back is held back until it is let go (devkeys::backRelease): let go on its own it goes back then,
// or, where Back doubles as the function button, a hold of 1 to 3 s opens the Quick Menu; with
// another key pressed meanwhile it does nothing. Pressed while the Anbernic button is held it is a
// chord, and neither acts. Another player's Back (Controller Enable off, fdHotkeys) is no hotkey and no
// part of player 1's hold: it goes back as it is pressed, as their other buttons act. A release goes by
// its press. Nano's own home has no go_home (the overlay's, which drops this Back): there a Back let go after
// the way home's 3 s is marked held, and the home's top level stays. Returns true when the event is taken.
bool NanoMenu::backKey(int32_t value) {
    if (value == 2) return true;
    if (!fdHotkeys(mCurrentInputFd) && !(value == 0 && mBackHeld && mBackFd == mCurrentInputFd)) return false;
    const int64_t now = android::uptimeMillis();
    if (value == 1) {
        mBackHeld = true;
        mBackUsed = mAnbernicArmed;
        mAnbernicArmed = false;
        mBackFd = mCurrentInputFd;
        mBackDownMs = now;
        return true;
    }
    if (!mBackHeld) return true;   // its press was taken elsewhere, or before nano showed
    mBackHeld = false;
    const long heldMs = (long)(now - mBackDownMs);
    switch (devkeys::backRelease(devkeys::current().sharedBack, mBackUsed, heldMs)) {
    case devkeys::BackRelease::Back:
        mKeyReplay.push_back({KEY_BACK, 1, false, heldMs >= backhold::kHoldMs});
        mKeyReplay.push_back({KEY_BACK, 0, false});
        break;
    case devkeys::BackRelease::QuickMenu:
        if (!mSetupWizardActive && property_get_bool("persist.gammaos.nano.mode_quick_settings", true))
            quickMenuButtonReleased();
        break;
    case devkeys::BackRelease::Nothing:
        break;
    }
    return true;
}

// A Start, Select or other combo button release consumed before pairButtonKey (a test screen):
// the press it held back is gone.
void NanoMenu::ssReleaseTaken(const struct input_event& ev) {
    if (ev.type != EV_KEY || ev.value != 0) return;
    const int i = hkcombo::indexOfLinux(ev.code);
    if (i >= 0) mPairHeld[i] = false;
}

// Events from an input device lost (it closed, or the kernel dropped its queue): a release from it
// may never be read. A held Start, Select, Back or Anbernic button from it is dropped, and a button
// still held elsewhere does nothing when let go; a held direction from it stops repeating.
void NanoMenu::inputEventsLost(int fd) {
    mInputGen++;
    mInputResync.erase(fd);
    nanoabxy::forget(fd);
    mPromptSwallowUp.clear();   // a release a closed pop-up waited for may be among those lost
    bmapInputLost(fd);
    if (mLastKeyDownFd == fd) mLastKeyDownFd = -1;   // gone, or soon another device's number
    if (mNavFd == fd) {
        navRelease(NavDir::None);
        mNavFd = -1;
    }
    auto stick = mFdStick.find(fd);
    if (stick != mFdStick.end()) stick->second.pushedX = stick->second.pushedY = false;
    if (mAnbernicFd == fd) mAnbernicHeld = mAnbernicArmed = false;
    mChordWaits.dropDevice(fd);   // the release may be among those lost: nothing runs
    if (mTouchFromPointer && mTouchDown && mPointerFd == fd) {   // a held click whose release may be lost: let go unless still held
        constexpr size_t kBits = 8 * sizeof(unsigned long);
        unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
        if (ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) < 0 || !((keys[BTN_LEFT / kBits] >> (BTN_LEFT % kBits)) & 1UL)) {
            mTouchFromPointer = false; mPointerFd = -1;
            mTouchDown = mTouchWasDown = false;   // no release reaches the handlers: nothing acts
            mTouchPressUsed = false;
            touchGestureAbort();
        }
    }
    for (int i = 0; i < hkcombo::kButtonCount; i++) {
        if (mPairHeld[i] && mPairFd[i] == fd) {
            mPairHeld[i] = false;
            for (auto& p : mPairs) if (p.has(i)) p.used = true;
        }
    }
    if (mBackHeld && mBackFd == fd) mBackHeld = false;
    // A keyboard unplugged with Shift down would leave every letter typed after it a capital.
    if (mKbdShiftHeld) mKbdShiftHeld = keyHeld(KEY_LEFTSHIFT) || keyHeld(KEY_RIGHTSHIFT);
    // A lift lost with the queue must not hold a gesture: the panel is read once its queue is empty.
    if (mTouchPanels.count(fd) && std::find(mTouchResyncFds.begin(), mTouchResyncFds.end(), fd) == mTouchResyncFds.end())
        mTouchResyncFds.push_back(fd);
}

// Every device's queue was read and thrown away (the power press's wait, the sleep), and a release may
// have been in it: a held direction must not go on scrolling, nor a press kept for later act now.
void NanoMenu::inputDrained() {
    for (int fd : mInputFds) inputEventsLost(fd);
    mKeyReplay.clear();
    mTouchPressAct = nullptr;
    mSelectSearchArmed = false;
}

nanotouch::TouchRange NanoMenu::touchRangeOf(int fd) {
    nanotouch::TouchRange r;
    struct input_absinfo a{};
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &a) == 0) { r.minX = a.minimum; r.maxX = a.maximum; }
    a = {};
    if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &a) == 0) { r.minY = a.minimum; r.maxY = a.maximum; }
    return r;
}

// A device sending touch events: whether it is a touchscreen (direct, or at least not a pointer or
// button pad, which some touchscreen drivers leave unmarked), whether it has slots, and its range.
NanoMenu::TouchPanel& NanoMenu::touchPanel(int fd) {
    auto it = mTouchPanels.find(fd);
    if (it != mTouchPanels.end()) return it->second;
    TouchPanel& p = mTouchPanels[fd];
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    unsigned long props[(INPUT_PROP_CNT + kBits - 1) / kBits] = {};
    if (ioctl(fd, EVIOCGPROP(sizeof(props)), props) >= 0) {
        auto has = [&](int b) { return ((props[b / kBits] >> (b % kBits)) & 1UL) != 0; };
        p.direct = has(INPUT_PROP_DIRECT) || !(has(INPUT_PROP_POINTER) || has(INPUT_PROP_BUTTONPAD));
    }
    unsigned long abs[(ABS_CNT + kBits - 1) / kBits] = {};
    if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs)), abs) >= 0)
        p.mt = ((abs[ABS_MT_SLOT / kBits] >> (ABS_MT_SLOT % kBits)) & 1UL) != 0;
    struct input_absinfo a{};
    if (p.mt && ioctl(fd, EVIOCGABS(ABS_MT_SLOT), &a) >= 0) p.slot = a.value;   // the device keeps its selector
    p.range = touchRangeOf(fd);
    return p;
}

// The single-finger path and the gestures follow one panel: the one whose finger landed first while
// no gesture was live. When that panel is all up the gesture ends; a panel still down then is ignored
// until it lifts (the gesture never moves to it), and the next panel to land owns the next gesture.
// One finger on each screen of a dual-screen device is not two, and a resting thumb on one screen
// leaves the other's taps alive once its own gesture ended.
void NanoMenu::touchPanelsMirror() {
    auto isDown = [](const TouchPanel& p) { return p.btn || p.contacts() > 0; };
    for (auto& kv : mTouchPanels) if (!isDown(kv.second)) kv.second.ignored = false;
    auto it = mTouchPanels.find(mTouchPanelFd);
    if (it != mTouchPanels.end() && !isDown(it->second)) {
        for (auto& kv : mTouchPanels) if (kv.first != mTouchPanelFd && isDown(kv.second)) kv.second.ignored = true;
        it = mTouchPanels.end();
        mTouchPanelFd = -1;
    }
    if (it == mTouchPanels.end()) {
        for (auto k = mTouchPanels.begin(); k != mTouchPanels.end(); ++k)
            if (k->second.direct && !k->second.ignored && isDown(k->second)) { it = k; mTouchPanelFd = k->first; break; }
    }
    if (it == mTouchPanels.end()) {
        std::fill(mTouchId, mTouchId + kTouchSlots, -1);
        if (!mTouchFromPointer) mTouchDown = false;
        return;
    }
    const TouchPanel& p = it->second;
    mTouchRange = p.range;   // kept when the finger lifts: the release is placed with it too
    const bool landing = touchContacts() == 0;   // none was down at the last look
    std::copy(p.id, p.id + kTouchSlots, mTouchId);
    std::copy(p.sx, p.sx + kTouchSlots, mTouchSX);
    std::copy(p.sy, p.sy + kTouchSlots, mTouchSY);
    if (!mTouchFromPointer) {
        // The primary finger: the lowest slot down as it lands (slot 0; a slotless panel's only one).
        if (!p.mt) mTouchLead = 0;
        else if (landing)
            for (int i = kTouchSlots - 1; i >= 0; i--) if (p.id[i] >= 0) mTouchLead = i;
        // Two thumbs on the keyboard: the one followed lifted, so its key is let go though the other is
        // still down (touchLeadNext follows that one next). No handler sees any other two-finger gesture.
        const bool leadLifted = mTouchGestureOsk && p.mt && p.id[mTouchLead] < 0 && p.contacts() > 0;
        mTouchDown = isDown(p) && !leadLifted;
        mTouchRawX = p.sx[mTouchLead]; mTouchRawY = p.sy[mTouchLead];
    }
}

bool NanoMenu::touchLeadNext() {
    auto it = mTouchPanels.find(mTouchPanelFd);
    if (!mTouchGestureOsk || mTouchFromPointer || it == mTouchPanels.end() || !it->second.mt) return false;
    const TouchPanel& p = it->second;
    if (p.id[mTouchLead] >= 0) return false;   // still down
    for (int i = 0; i < kTouchSlots; i++) {
        if (p.id[i] < 0) continue;
        mTouchLead = i;
        mTouchDown = true;
        mTouchRawX = p.sx[i]; mTouchRawY = p.sy[i];
        return true;
    }
    return false;
}

// What is down after a resync or a removal: when it changed, the gesture under way is let go without
// acting, and fingers still down are ignored until all are up.
void NanoMenu::touchAfterChange(bool changed) {
    touchPanelsMirror();
    if (changed) touchGestureAbort();
    if (touchContacts() == 0 && !(mTouchDown && !mTouchFromPointer)) {
        mTouchMulti = false; mTouchGestureLive = false; mTouchGestureOsk = false; mTouchPressUsed = false;
        mPvPinchActive = false;
    } else if (changed) {
        mTouchMulti = true; mTouchMultiMoved = true; mTouchMultiMax = 0;
        mTouchMultiMs = android::uptimeMillis();
        std::fill(mTouchMultiId, mTouchMultiId + kTouchSlots, -1);
        mTouchGestureLive = true; mPvPinchActive = false;
    }
    if (changed) mTouchWasDown = mTouchDown;
}

// Reads a touchscreen's contacts, slot, positions and BTN_TOUCH from the device: after its events
// were drained unread, dropped (SYN_DROPPED), or by the watchdog. A device that is gone or can't be
// read has nothing down. Only the given panel is read (fd -1: all): at the report that ends a drop,
// else once it was read to EAGAIN. Unchanged and not discarded, nothing is touched (a resting finger
// under the watchdog).
void NanoMenu::touchResync(int onlyFd, bool discarded) {
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    bool changed = false;
    for (auto& kv : mTouchPanels) {
        const int fd = kv.first;
        TouchPanel& p = kv.second;
        if (!p.direct || (onlyFd >= 0 && fd != onlyFd)) continue;
        const TouchPanel was = p;
        bool ok = mTouchInputOff != 1;
        if (ok && p.mt) {
            struct { uint32_t code; int32_t v[kTouchSlots]; } mt;
            mt.code = ABS_MT_TRACKING_ID;
            std::fill(mt.v, mt.v + kTouchSlots, -1);
            ok = ioctl(fd, EVIOCGMTSLOTS(sizeof(mt)), &mt) >= 0;
            if (ok) {
                std::copy(mt.v, mt.v + kTouchSlots, p.id);
                mt.code = ABS_MT_POSITION_X;
                if (ioctl(fd, EVIOCGMTSLOTS(sizeof(mt)), &mt) >= 0) std::copy(mt.v, mt.v + kTouchSlots, p.sx);
                mt.code = ABS_MT_POSITION_Y;
                if (ioctl(fd, EVIOCGMTSLOTS(sizeof(mt)), &mt) >= 0) std::copy(mt.v, mt.v + kTouchSlots, p.sy);
                struct input_absinfo a{};
                if (ioctl(fd, EVIOCGABS(ABS_MT_SLOT), &a) >= 0) p.slot = a.value;
            }
        }
        unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
        ok = ok && ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) >= 0;
        p.btn = ok && ((keys[BTN_TOUCH / kBits] >> (BTN_TOUCH % kBits)) & 1UL) != 0;
        if (!ok || !p.mt) std::fill(p.id, p.id + kTouchSlots, -1);
        // A slotted panel's tracking ids show whether a contact changed in what was dropped; a
        // slotless panel cannot tell, so a contact it had is let go.
        const bool hadAny = was.btn || was.contacts() > 0;
        if (p.btn != was.btn || !std::equal(p.id, p.id + kTouchSlots, was.id) || (discarded && hadAny && !p.mt))
            changed = true;
        // The touch dots (parity-13) had the same events: a lift among the drained ones would leave its dot.
        auto viz = mTouchVizBatches.find(fd);
        if (viz != mTouchVizBatches.end() &&
            (mTouchInputOff == 1 ? viz->second.reset(mTouchViz, android::uptimeMillis())
                                 : touchVizReadSlots(fd, p.range, viz->second, p.slot, p.btn)))
            requestFrame();
    }
    touchAfterChange(changed);
    mTouchLastEvMs = android::uptimeMillis();
}

// A removed device: its panel is forgotten (its fd number may come back), with no ioctl on any other.
void NanoMenu::touchPanelGone(int fd) {
    touchVizGone(fd);   // Show Touches / Pointer Location's contacts on it (parity-13)
    mTouchResyncFds.erase(std::remove(mTouchResyncFds.begin(), mTouchResyncFds.end(), fd), mTouchResyncFds.end());
    auto it = mTouchPanels.find(fd);
    if (it == mTouchPanels.end()) return;
    const bool hadAny = it->second.direct && (it->second.btn || it->second.contacts() > 0);
    mTouchPanels.erase(it);
    touchAfterChange(hadAny);
}

// The DSi bottom bar's Back (-1) and OK (+1) legends under a touch (DS units), as wide as their
// drawn labels (renderNdsSubmenu's bar: Back at x8, OK ending at x248, 11 px text); 0 for neither.
// flash: a hit lights the legend up.
int NanoMenu::ndsBarHit(float dsX, float dsY, bool flash) {
    if (dsY < 170.0f || dsY > 192.0f) return 0;
    const float fs = 11.0f / (float)FONT_CHAR_H;
    const float backR = 16.0f + measureText(trDyn("Back"), fs), okL = 240.0f - measureText(trDyn("OK"), fs);
    const int hit = dsX <= backR ? -1 : dsX >= okL ? 1 : 0;
    if (hit && flash) {
        if (hit < 0) ndsPressFlash(0.0f, 171.0f, backR, 21.0f);
        else         ndsPressFlash(okL, 171.0f, 256.0f - okL, 21.0f);
    }
    return hit;
}

// A DSi bottom-panel button pressed: it lights up briefly (DS units), drawn by drawNdsPressFlash.
void NanoMenu::ndsPressFlash(float x, float y, float w, float h) {
    mNdsFlashR = TouchRect{x, y, w, h};
    mNdsFlashMs = (int64_t)android::uptimeMillis();
    mDisplayDirty = true;
}

// A launch a touch pressed waits for the finger to lift before handing off, so the app or game never
// gets a finger already down (read from the devices: the hand-off paths stop reading events). At
// most 3 s past the launch effect; a launch from a key or a click never waits.
bool NanoMenu::launchHeldByFinger() {
    launchStartNote();
    if (!mLaunchByTouch || mLaunchFadeStart == 0
        || (int64_t)uptimeMillis() - mLaunchFadeStart > launchFadeHoldMs() + 3000) return false;
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    for (const auto& kv : mTouchPanels) {
        if (!kv.second.direct) continue;
        unsigned long keys[(KEY_MAX + kBits) / kBits] = {};
        if (ioctl(kv.first, EVIOCGKEY(sizeof(keys)), keys) >= 0
            && ((keys[BTN_TOUCH / kBits] >> (BTN_TOUCH % kBits)) & 1UL)) return true;
    }
    return false;
}

// Both multi-finger taps act only on Nano's own settled screens: no launch under way, no PSP clock,
// Control Center, BIOS dialog, manual, setup or keyboard.
bool NanoMenu::multiTapAllowed() {
    return !mWaitForRelease && mLaunchFadeStart == 0 && !(mOverlayMode && mOverlayLaunchPending)
           && !(mPspClockOn || mPspClockReveal > 0.0f) && !controlCenterActive() && !mBiosDlgActive
           && !mPdfActive && !mSetupWizardActive && !mOskActive && !mTouchGestureOsk;
}

// A second finger makes the gesture a multi-finger one until every finger is up: the press so far is
// dropped (touchGestureAbort) and no touch handler sees the rest of it. A gesture that began with the
// keyboard up is left alone, for typing with two thumbs. Let go without moving, within half a second,
// two fingers open or close the Quick Menu, as the Anbernic button does, and three the Applications
// view; four or more do nothing.
bool NanoMenu::multiTouchFrame() {
    if (mTouchInputOff == 1) {   // its lifts are dropped
        for (auto& kv : mTouchPanels) { std::fill(kv.second.id, kv.second.id + kTouchSlots, -1); kv.second.btn = false; }
        if (!mTouchFromPointer) mTouchDown = false;
    }
    touchPanelsMirror();
    const int n = touchContacts();
    const bool fingers = n > 0 || (mTouchDown && !mTouchFromPointer);
    const int64_t now = android::uptimeMillis();
    const bool held = fingers || (mTouchDown && mTouchFromPointer);   // a held mouse click too
    if (!mTouchMulti) {
        if (mTouchPressUsed && !held) {
            touchPressTick(true);   // let go inside the wait: the press acts now
            mTouchGestureLive = false; mTouchGestureOsk = false;
            mTouchPressUsed = false; mTouchWasDown = false;   // a pressed button's release does nothing
            return true;
        }
        if (!fingers) {
            mTouchGestureLive = false; mTouchGestureOsk = false;
            return mTouchPressUsed;   // a held click on a button: nothing more until it lets go
        }
        if (!mTouchGestureLive) { mTouchGestureLive = true; mTouchGestureOsk = mOskActive; mTouchPressUsed = false; }
        // A button pressed as the first finger landed: the rest of the gesture does nothing, other
        // fingers included once it has acted. A second finger before that drops it (touchGestureAbort).
        if (mTouchPressUsed && (!mTouchPressAct || n < 2 || mTouchGestureOsk)) return true;
        if (n < 2 || mTouchGestureOsk) return false;
        mTouchPressUsed = false;
        mTouchMulti = true; mTouchMultiMoved = false; mTouchMultiMax = 0; mTouchMultiMs = now;
        std::fill(mTouchMultiId, mTouchMultiId + kTouchSlots, -1);
        touchGestureAbort();
    }
    mTouchMultiMax = std::max(mTouchMultiMax, n);
    const int rx = std::max(1, mTouchRange.maxX - mTouchRange.minX), ry = std::max(1, mTouchRange.maxY - mTouchRange.minY);
    for (int i = 0; i < kTouchSlots; i++) {
        if (mTouchId[i] < 0) continue;
        if (mTouchMultiId[i] != mTouchId[i]) {   // a finger new to the gesture: where it starts
            mTouchMultiId[i] = mTouchId[i]; mTouchMultiX[i] = mTouchSX[i]; mTouchMultiY[i] = mTouchSY[i];
        } else if (std::abs(mTouchSX[i] - mTouchMultiX[i]) * 25 > rx
                   || std::abs(mTouchSY[i] - mTouchMultiY[i]) * 25 > ry) {
            mTouchMultiMoved = true;   // a pinch or a drag
        }
    }
    if (fingers) return true;
    mTouchMulti = false; mTouchGestureLive = false; mTouchGestureOsk = false;
    mTouchWasDown = false;   // the handlers see no release
    mPvPinchActive = false; mPvDragActive = false; mPvPanning = false;
    if (!mTouchMultiMoved && now - mTouchMultiMs < 500 && multiTapAllowed()) {
        if (mTouchMultiMax == 2) quickMenuButtonReleased();
        else if (mTouchMultiMax == 3) threeFingerTap();
    }
    return true;
}

// A second finger landed: what the first finger pressed, grabbed or dragged is let go without acting.
void NanoMenu::touchGestureAbort() {
    mTouch.cancel();
    mTouchPanel.cancel();
    mTouchPressAct = nullptr;
    // The DSi carousel and lists (the dual-screen bottom panel): a carousel or scrollbar pill the finger
    // moved goes back; the deferred presses (back, arrows, track jumps) are dropped.
    if (mNdsDragMode == 1 || mNdsDragMode == 2) mNdsCamera = mNdsDragDownCam;
    mNdsDragMode = 0; mNdsThumbHeld = false; mNdsScrubbing = false; mNdsFlingVel = 0.0f;
    mNdsListThumb = false; mNdsListScrub = false; mNdsListFlingVel = 0.0f;
    mNdsTouchMoved = true;
    mPvDragActive = false; mPvPanning = false;
    mPdfTouchDrag = false;
    mPspSwipeDragging = false; mPspSwipeRawPx = 0.0f;
    mDisplayDirty = true;
}

// A press button under a landing finger (a touch zone's, or a DSi hit-tester's): lit at once, it acts
// kTouchPressDeferMs later, or as the finger lifts if that is sooner. The rest of the gesture does nothing.
void NanoMenu::touchPress(std::function<void()> act) {
    mTouchPressUsed = true; mTouchWasDown = mTouchDown;
    mTouchPressAct = std::move(act);
    mTouchPressScreen = touchPressScreen();
    mTouchPressDueMs = (int64_t)android::uptimeMillis() + kTouchPressDeferMs;
    mDisplayDirty = true;
}

void NanoMenu::touchPressTick(bool lifted) {
    if (!mTouchPressAct || (!lifted && (int64_t)android::uptimeMillis() < mTouchPressDueMs)) return;
    std::function<void()> act = std::move(mTouchPressAct);
    mTouchPressAct = nullptr;
    if (touchPressScreen() != mTouchPressScreen) return;   // a dialog or wizard screen opened or closed meanwhile
    act();
    mDisplayDirty = true;
}

// A dialog by its title and choices (its body may update while it shows), a wizard by its screen.
std::string NanoMenu::touchPressScreen() const {
    std::string s;
    if (mPs3DlgActive && !mPs3DlgClosing) {
        s = "d" + mPs3DlgTitle;
        for (const auto& o : mPs3DlgOptions) s += '\n' + o;
    }
    if (mPs3WizActive) s += "\tw" + std::to_string(mPs3WizId);
    return s;
}

// Which input started the launch under way: mLastInputTouch, set by a finger's or click's landing
// and cleared by a controller press, still holds it when this runs after the launching event. A key
// launch drops the gesture of a finger resting on the screen.
void NanoMenu::launchStartNote() {
    const bool launching = mWaitForRelease || mLaunchFadeStart != 0;
    if (launching && !mLaunchNoted) {
        mLaunchByTouch = mLastInputTouch;
        if (!mLaunchByTouch && (mTouchDown || touchContacts() > 0)) touchGestureAbort();
    }
    mLaunchNoted = launching;
}

// Three fingers tapped: the Applications view opens or closes, as with Anbernic + Start. Only on
// Nano's own home, never over a running app.
void NanoMenu::threeFingerTap() {
    if (!mPs3Xmb || !multiTapAllowed()) return;
    if (mOverlayMode && (!mOverlayShown || quickAppBehind())) return;
    if (applicationsViewOpen()) closeApplicationsView();
    else openApplicationsView();
}

// The Anbernic button, or Start + Select, let go: open or close the Quick Menu. A chooser opened
// from the Quick Menu is cancelled so it still closes it.
void NanoMenu::quickMenuButtonReleased() {
    if (!mPs3Xmb || (mOverlayMode && !mOverlayShown)) return;
    // One overlay at a time over a game (single53): with Applications (raised by its own chord) or the
    // keyboard up, the Quick Menu does not replace it; close that first. The button map takes the
    // button itself (bmapKey), and a pop-up yields in promptKey.
    if (overlayGate(nanogate::Chord::QuickMenu) == nanogate::Verdict::Swallow) return;
    if (quickMenuOpen() && (mPs3DlgActive || mPs3OptActive)) {
        if (mPs3OptActive) closeXmbOpt();
        if (mPs3DlgActive) closePs3Dialog(false);
        if (mPs3DlgActive || mPs3OptActive) return;   // a dialog that must stay up
    }
    if (ndsInModal()) return;
    if (!quickMenuOpen()) homePressNote(lastEventMs(), "the key's release");
    toggleQuickMenu();
}

// The HOME function key held on its own for the hold (devkeys::functionHold): Home.
void NanoMenu::functionHomeTick() {
    // A pop-up is up: the HOME function key's hold never closes the app behind it (its release
    // still opens the Quick Menu, which the pop-up yields to; NanoMenuPrompt.cpp promptKey).
    if (mPromptUp) mAnbernicHomeDownMs = 0;
    if (!mAnbernicArmed || mAnbernicHomeDownMs == 0
        || android::uptimeMillis() - mAnbernicHomeDownMs < devkeys::current().functionHoldMs()) return;
    mAnbernicArmed = false;
    mAnbernicHomeDownMs = 0;
    if (!anbernicPhysicallyDown()) return;   // its release was read elsewhere
    functionHomeHeld();
}

// On the way home: the players close (music plays on, minimised), and what leaving the open levels with Back
// frees goes. The caller empties the menu stack.
void NanoMenu::homeCloseScreens() {
    if (mVidActive) closeVideoPlayer();
    if (mMpActive) { if (mpIsOpening()) closeMusicPlayer(); else minimizeMusicPlayer(); }
    if (mPvActive) closePhotoViewer();
    if (mPhotoMultiActive) photoMultiClose();
    if (mPdfActive) pdfClose();
    if (mBiosDlgActive) biosDialogClose();
    if (mWifiManageActive) wifiManageClose();
    for (const auto* st : gameStacks())
        for (const auto& lvl : *st) {
            if (lvl.screenKind == PHOTO_GRID) closePhotoGrid();
            else if (lvl.screenKind == GS_ICONGRID) closeIconGridPicker();
        }
    if (mEqGammaEqDepth >= 0) { stopEqPreview(); freeEqPcm(); mEqGammaEqDepth = -1; }
    mNotifs.clear();
}

// Home, from the HOME function key's hold. Over a running app the app closes to the home, as Close
// Current App does. In Nano's own menus every level, dialog, keyboard and player closes (music plays
// on, minimised) and the home shows its top: the ES-DE home, the DSi or Minima root, or on the XMB
// the first row of the category the home starts on (Startup Menu, else Game).
void NanoMenu::functionHomeHeld() {
    ALOGI("NanoMenu: Home button held -> home");
    bmapClose(false, "Home held");
    if (mOverlayMode && mOverlayShown && !mOverlayWallpaper && quickAppBehind()) {
        overlayQuitToHome();
        return;
    }
    // A dialog is cancelled as Back cancels it, not just hidden: a slider or colour goes back to its saved
    // value, a question gets its No. Twice, as an update package's confirm goes back to its list first.
    // An update being downloaded or prepared keeps its dialog, and Home does nothing, as Back does.
    for (int i = 0; i < 2 && mPs3DlgActive; i++) closePs3Dialog(false);
    if (mPs3DlgActive && otaInProgress()) return;
    cancelFullScreenPickers();
    homeCloseScreens();
    if (mEsdeTheme || mEsdeSettingsMinima) {
        esdeReturnHome();
        return;
    }
    if (mOskActive) {
        mOskActive = false; mOsk.closing = false; mOsk.anim = 0.0f;
        mOskPasswordMode = false; mOskPlaintext = false;
        mOskPasswordPrompt.clear(); mOskPasswordCallback = nullptr; nanoosk::wipe(mOskQuery);
    }
    mPs3DlgActive = mPs3OptActive = mPs3DlgClosing = mPs3OptClosing = false;
    mPs3WizActive = mPs3BrightSlider = false;
    if (mGSearchActive) gsearchClose();
    if (mMenuState == MENU_WIFI) closeWifiScreen();
    else if (mMenuState == MENU_BT) closeBtScreen();
    mMenuState = MENU_MAIN;
    mPs3Stack.clear();
    mQsReturn = QsReturn();
    mAppsReturn = QsReturn(); mAppsSummoned = false;
    int home = -1;
    char bootTo[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.boot_to", bootTo, "");
    const std::string want = strncmp(bootTo, "cat:", 4) == 0 ? std::string(bootTo + 4) : std::string("Game");
    for (size_t i = 0; i < mPs3Cats.size() && home < 0; i++)
        if (mPs3Cats[i].name == want) home = (int)i;
    for (size_t i = 0; i < mPs3Cats.size() && home < 0; i++)
        if (mPs3Cats[i].name == "Game") home = (int)i;
    if (home >= 0) {
        mPs3CatIdx = home;
        mPs3ItemIdx = 0;
        if (home < (int)mPs3CatItemSel.size()) mPs3CatItemSel[home] = 0;
    }
    mPs3AnimItem = (float)mPs3ItemIdx; mPs3ItemAnimStart = -1.0f; mPs3SubAnimStart = -1.0f;
    mPs3CatAnimActive = false; mPs3CatT = 1.0f; mPs3CatFromOffset = 0.0f;
    mNdsAtRoot = true;
    mNdsCamera = (float)mPs3CatIdx; mNdsScrubbing = false; mNdsFlingVel = 0.0f;
    mDisplayDirty = true;
}

bool NanoMenu::keyHeld(int code) {
    const int nlongs = (KEY_MAX + 1 + 8 * (int)sizeof(long) - 1) / (8 * (int)sizeof(long));
    unsigned long bits[nlongs];
    for (int fd : mInputFds) {
        if (fd < 0) continue;
        if (!fdMenuAllowed(fd)) continue;   // player 1's keys only (section 8.2): the A a player 2 holds is not the launch's
        memset(bits, 0, sizeof(bits));
        if (ioctl(fd, EVIOCGKEY(sizeof(bits)), bits) < 0) continue;
        if (bits[code / (8 * sizeof(long))] & (1UL << (code % (8 * sizeof(long)))))
            return true;
    }
    return false;
}

// DSi carousel touch (bottom panel). Maps the raw digitizer through the shared
// touchMapRaw (same path as oskTouchFrame/xmbTouchFrame, correct on DRM + SF) into
// carousel DS coords, then dispatches a tap (a side tile selects it, the centre tile
// launches, the L/R buttons step, the scrollbar jumps) or a horizontal drag that scrolls
// the carousel. Mirrors the web launcher.js touch model.
// DSi carousel touch, a 1:1 port of the web app's menuTouch* (main.js): the carousel
// follows the finger continuously (camera = downCam - dx/65), a release fling coasts
// with 0.85/frame ease-out then snaps, the scrollbar pill tracks the finger absolutely
// (camera = (x-33)/5), the L/R arrows step, a blank-track press jumps, and a tap on the
// centred tile launches while a tap on a side tile selects it. The camera physics + snap
// live in renderNdsCarousel; this only sets the owner state (scrub / fling / thumb).

// Map the current raw touch into DS 256x192 coordinates using the SAME device rect the DSi
// carousel/list/side-panel is rendered into (ndsCarouselRect): the bottom band in the stacked
// single-panel layout, the whole panel otherwise. This keeps every DSi touch handler aligned
// with what is drawn (fixes taps landing in the wrong row / on the top screen when stacked).
// Returns whether touchMapRaw resolved; dsX/dsY fall back to the last down position when not.
bool NanoMenu::ndsMapTouchDs(float& dsX, float& dsY) {
    float px, py; bool mapped = touchMapRaw(mTouchRawX, mTouchRawY, px, py);
    float crx, cry, crw, crh; ndsCarouselRect(crx, cry, crw, crh);
    float scale = crh / 192.0f;
    if (256.0f * scale > crw + 0.5f) scale = crw / 256.0f;   // width-limited: don't overflow
    if (scale < 1e-3f) { dsX = mNdsTouchDownX; dsY = mNdsTouchDownY; return false; }
    const float offY = cry + (crh - 192.0f * scale) * 0.5f;
    const float cx   = crx + crw * 0.5f;                     // 256-wide DS chrome centred in the rect
    dsX = mapped ? 128.0f + (px - cx) / scale : mNdsTouchDownX;
    dsY = mapped ? (py - offY) / scale : mNdsTouchDownY;
    return mapped;
}

void NanoMenu::ndsTouchFrame() {
    if (!mOverlayMode && mLaunchFadeStart > 0) { mTouchWasDown = mTouchDown; return; }  // frozen during launch
    float dsX, dsY; const bool mapped = ndsMapTouchDs(dsX, dsY);   // maps into the DSi carousel rect (bottom band when stacked)

    // Focused carousel level (stacked nav): categories at the root, else the category/submenu.
    int nItems = ndsFocusCount();
    const float camMax = (nItems > 0) ? (float)(nItems - 1) : 0.0f;
    auto scrub = [&](float cam){                       // launcher.scrub: finger owns the camera
        if (cam < 0.0f) cam = 0.0f; if (cam > camMax) cam = camMax;
        mNdsCamera = cam; mNdsScrubbing = true; mNdsFastScroll = false; mDisplayDirty = true;
    };
    auto selStep = [this](int off){                     // nav step + slide (the arrows; may run later)
        const int cur = ndsFocusSel(), last = std::max(0, ndsFocusCount() - 1);
        const int ni = std::max(0, std::min(last, cur + off));
        if (ni != cur) { ndsCommitSelect(ni); mDisplayDirty = true; }
    };
    auto pixelToSlot = [&](float x)->int{               // launcher.pixelToSlot (tap -> slot)
        float off = x - 128.0f, a = fabsf(off);
        float d = (a <= 65.0f) ? a / 65.0f : 1.0f + (a - 65.0f) / 58.0f;
        int s = (int)lroundf(mNdsCamera + (off < 0.0f ? -1.0f : 1.0f) * d);
        if (s < 0) s = 0; if (s > (int)camMax) s = (int)camMax; return s;
    };

    bool down = mTouchDown;
    bool downEdge = down && !mTouchWasDown;
    bool upEdge   = !down && mTouchWasDown;

    if (downEdge && mapped) {
        // A touch that stops a glide only stops it: it taps no card.
        const bool stopsGlide = mNdsFlingVel != 0.0f || mNdsFastScroll;
        mNdsTouchMoved = stopsGlide; mNdsTouchDownX = dsX; mNdsTouchDownY = dsY;
        mNdsDragDownCam = mNdsCamera; mNdsDragLastCam = mNdsCamera;
        mNdsScrubbing = false; mNdsFlingVel = 0.0f; mNdsFastScroll = false;   // any prior glide stops on a fresh touch
        // ---- back button (top-left) ---- only inside a category/submenu (never at the DSi
        // root): a visible, tappable way to escape a level. The back button and the L/R arrows
        // are presses (touchPress), and the rest of the gesture does nothing; the blank track acts
        // on release.
        // A touch that stops a glide presses nothing either.
        if (!stopsGlide && !mNdsAtRoot && dsX >= 0.0f && dsX <= 24.0f && dsY >= 0.0f && dsY <= 26.0f) {   // half-size back button (touch-generous)
            ndsPressFlash(0.0f, 0.0f, 24.0f, 26.0f);
            mNdsDragMode = 0;
            touchPress([this]() { ndsNavBack(); });
            return;
        } else if (dsY >= 170.0f && dsY <= 192.0f) {        // ---- scrollbar band ----
            if (stopsGlide && (dsX <= 18.0f || dsX >= 237.0f)) {
                mNdsDragMode = 0;                           // stopped the glide: nothing more
            } else if (dsX <= 18.0f || dsX >= 237.0f) {     // L / R arrow
                ndsPressFlash(dsX <= 18.0f ? 0.0f : 237.0f, 170.0f, 19.0f, 22.0f);
                mNdsDragMode = 0;
                touchPress([selStep, off = dsX <= 18.0f ? -1 : +1]() { selStep(off); });
                return;
            } else {
                const float pillStep = ndsPillStep(nItems);
                float thumbLeft = 19.0f + pillStep * mNdsCamera;
                if (thumbLeft < 19.0f) thumbLeft = 19.0f; if (thumbLeft > 208.0f) thumbLeft = 208.0f;
                if (dsX >= thumbLeft && dsX < thumbLeft + 29.0f) {        // grab the pill
                    mNdsDragMode = 2; mNdsThumbHeld = true; scrub((dsX - 33.0f) / pillStep);
                } else {                                                 // blank track -> fast glide to slot
                    mNdsDragMode = 5;
                }
            }
        } else if (dsY >= 78.0f && dsY <= 165.0f) {         // ---- carousel drag band ----
            mNdsDragMode = 1;
        } else {
            mNdsDragMode = 0;
        }
    } else if (down && mapped && mNdsDragMode != 0) {       // ---- move ----
        if (mNdsDragMode == 1) {                            // carousel band: decide browse vs hierarchy swipe
            float dx = dsX - mNdsTouchDownX, dy = dsY - mNdsTouchDownY;
            // A predominantly VERTICAL drag is a hierarchy swipe (drill down / back up), a touch
            // way to walk the stacked-carousel nav (user request); a horizontal drag is the
            // normal finger-follow carousel browse. Commit on the first significant travel.
            if (!mNdsTouchMoved && fabsf(dy) > 14.0f && fabsf(dy) > fabsf(dx) * 1.3f) {
                mNdsDragMode = 6;                           // vertical hierarchy swipe
            } else {                                        // horizontal carousel finger-follow (65px/slot)
                if (fabsf(dx) > kNdsTouchSlopDs) mNdsTouchMoved = true;
                float prev = mNdsCamera;
                scrub(mNdsDragDownCam - dx / 65.0f);
                mNdsFlingVel = mNdsCamera - prev;           // per-move velocity (used at release)
                mNdsDragLastCam = mNdsCamera;
                mNdsTouchMoveMs = (int64_t)uptimeMillis();
            }
        } else if (mNdsDragMode == 6) {                     // vertical hierarchy swipe (fires once per gesture)
            float dy = mNdsTouchDownY - dsY;                // + = swiped UP
            if (!mNdsTouchMoved) {                          // mNdsTouchMoved doubles as the one-shot latch here
                if (dy > 40.0f)       { mNdsTouchMoved = true; ndsNavSelect(false); }   // swipe up -> drill into the item
                else if (dy < -40.0f) { mNdsTouchMoved = true; ndsNavBack(); }          // swipe down -> back up a level
            }
        } else if (mNdsDragMode == 2) {                     // thumb absolute follow
            scrub((dsX - 33.0f) / ndsPillStep(nItems));
        } else if (mNdsDragMode == 5) {                     // blank track: a drag is no jump
            if (fabsf(dsX - mNdsTouchDownX) > kNdsTouchSlopDs || fabsf(dsY - mNdsTouchDownY) > kNdsTouchSlopDs)
                mNdsTouchMoved = true;
        }
    } else if (upEdge) {                                    // ---- release ----
        int mode = mNdsDragMode; mNdsDragMode = 0;
        if (mode == 1) {
            if (mNdsTouchMoved) {                            // fling then snap (launcher.flingScrub)
                // Held still for 80 ms before the lift: no fling.
                float vel = (int64_t)uptimeMillis() - mNdsTouchMoveMs > 80 ? 0.0f : mNdsFlingVel;
                mNdsScrubbing = false;
                if (fabsf(vel) > 0.03f) mNdsFlingVel = vel;
                else { int s = (int)lroundf(mNdsCamera); mNdsCamera = (float)s; mNdsFlingVel = 0.0f; ndsCommitSelect(s); }
            } else {                                         // a TAP
                mNdsScrubbing = false; mNdsFlingVel = 0.0f;
                int slot = pixelToSlot(mNdsTouchDownX);
                if (slot == ndsFocusSel() && mNdsTouchDownY >= 84.0f && mNdsTouchDownY <= 150.0f) {
                    ndsNavSelect();                          // centred card -> enter category / drill / launch
                    // A touch tap has no physical select-key release, so the wait-for-release
                    // handler in pollInput never stamps the launch fade and the menu hangs
                    // holding DRM master with no way back. If the select launched an app, the
                    // finger is already up, so stamp the fade here (drills/enters set no wait).
                    if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0)
                        mLaunchFadeStart = uptimeMillis();
                } else {
                    ndsCommitSelect(slot);                   // side card -> select + slide to it
                }
            }
        } else if (mode == 2) {                              // thumb release -> snap
            mNdsThumbHeld = false; mNdsScrubbing = false; mNdsFlingVel = 0.0f;
            int s = (int)lroundf(mNdsCamera); mNdsCamera = (float)s; ndsCommitSelect(s);
        } else if (mode == 5 && !mNdsTouchMoved) {           // blank track (not a touch that stopped a glide)
            int slot = (int)lroundf((mNdsTouchDownX - 33.0f) / ndsPillStep(nItems));
            if (slot < 0) slot = 0; if (slot > (int)camMax) slot = (int)camMax;
            // launcher.scrollTo: the pill glides to the pressed slot with the DS's FAST
            // momentum (ease-out ~40%/frame), NOT the slow nav slide. Only when it moves.
            if (slot != ndsFocusSel() || fabsf(mNdsCamera - (float)slot) > 0.001f) {
                ndsCommitSelect(slot); mNdsFastScroll = true;
            }
        }
    }
    mTouchWasDown = mTouchDown;
}

// DSi settings-list submenu touch (matches renderNdsSubmenu's layout): tap a glossy row
// to select + enter it, tap the "Back" hint at the bottom-left to pop the level. Vertical
// list scrolling is by the D-pad (the list already follows the selection); this keeps the
// touch surface honest to the visible rows.
void NanoMenu::ndsSubmenuTouch() {
    if (!mOverlayMode && mLaunchFadeStart > 0) { mTouchWasDown = mTouchDown; return; }  // frozen during launch
    // Resolve the current list level generically (a submenu OR the drilled category, e.g. the Quick
    // Menu) exactly as renderNdsSubmenu + ndsCurLevelIsList; the selection index lives in stack.sel
    // for a submenu, mPs3ItemIdx for a category.
    std::vector<Ps3Item>* itemsP = nullptr; int* selPtr = nullptr;
    if (!mPs3Stack.empty()) { itemsP = &mPs3Stack.back().items; selPtr = &mPs3Stack.back().sel; }
    else if (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) { itemsP = &mPs3Cats[mPs3CatIdx].items; selPtr = &mPs3ItemIdx; }
    if (!itemsP) { mTouchWasDown = mTouchDown; return; }
    std::vector<Ps3Item>& lvlItems = *itemsP;
    float dsX, dsY; const bool mapped = ndsMapTouchDs(dsX, dsY);   // maps into the DSi carousel rect (bottom band when stacked)

    int n = (int)lvlItems.size();
    bool down = mTouchDown, downEdge = down && !mTouchWasDown, upEdge = !down && mTouchWasDown;
    // Match renderNdsSubmenu's layout: a fitting list is centred (_btnY), a long list scrolls.
    const float listTop = 30.0f, listBot = 168.0f, bh = 24.0f;
    const int fitRows = (int)((listBot - listTop) / 32.0f);
    const bool scrolling = n > fitRows;
    const float pitch = scrolling ? 32.0f : (n >= 4 ? 32.0f : 40.0f);
    const float top0 = scrolling ? listTop : roundf(94.0f - (float)(n - 1) * pitch * 0.5f - 12.0f);
    const float scroll = scrolling ? mNdsSubScroll : 0.0f;

    // Scrollbar geometry (mirrors drawNdsListScrollbar): column DS x233..251, up arrow y26..43, down
    // arrow y151..168, glossy thumb in the groove y43..151. thumbFrac/scrollFrac as the renderer draws.
    const float sbx = 233.0f, sbw = 19.0f, aH = 17.0f;
    const float grooveTop = 26.0f + aH, grooveBot = 168.0f - aH, grooveH = grooveBot - grooveTop;
    const float maxScroll = (float)(n - fitRows);
    auto thumbHof = [&]() { float f = (float)fitRows / (float)n; float h = fmaxf(12.0f, grooveH * f); return h > grooveH ? grooveH : h; };
    // Keep the highlighted row = the row at the vertical centre of the visible band, so the D-pad
    // ease-to-selection (render mode c) does NOT snap the scroll back after a scrollbar interaction.
    auto syncSel = [&]() { int c = (int)lroundf(mNdsSubScroll + (float)(fitRows / 2)); if (c < 0) c = 0; if (c > n - 1) c = n - 1; if (selPtr) *selPtr = c; };

    if (downEdge && mapped) {
        // A touch that stops a coasting list only stops it: it taps no row.
        mNdsTouchMoved = mNdsListFlingVel != 0.0f;
        mNdsTouchDownX = dsX; mNdsTouchDownY = dsY; mNdsSubDownSel = *selPtr;
        mNdsListScrubDown = mNdsSubScroll; mNdsListFlingVel = 0.0f; mNdsListScrub = false; mNdsListThumb = false;
        mNdsDragMode = 0;
        // The scrollbar arrows and the Back / OK bars are presses (touchPress), and the rest of the
        // gesture does nothing. The thumb grabs; the blank groove jumps on release.
        // A touch that stops a coasting list presses nothing either.
        const bool canPress = !mNdsTouchMoved;
        const bool upArrow = canPress && scrolling && dsX >= sbx && dsX < sbx + sbw && dsY >= 26.0f && dsY < 26.0f + aH;
        const bool dnArrow = canPress && scrolling && dsX >= sbx && dsX < sbx + sbw && dsY >= grooveBot && dsY < 168.0f;
        if (upArrow || dnArrow) {
            ndsPressFlash(sbx, upArrow ? 26.0f : grooveBot, sbw, aH);
            // The level is looked up again when it acts: the selection pointer may not outlive the wait.
            touchPress([this, upArrow, maxScroll, fitRows, n]() {
                int* sel = !mPs3Stack.empty() ? &mPs3Stack.back().sel
                         : (mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()) ? &mPs3ItemIdx : nullptr;
                if (!sel) return;
                mNdsSubScroll = upArrow ? fmaxf(0.0f, mNdsSubScroll - 1.0f) : fminf(maxScroll, mNdsSubScroll + 1.0f);
                *sel = std::max(0, std::min(n - 1, (int)lroundf(mNdsSubScroll + (float)(fitRows / 2))));   // syncSel
                mDisplayDirty = true;
            });
            return;
        }
        // The Y Remove / Restore prompt in the bar's centre, as renderNdsSubmenu draws it (DS units).
        if (const char* ya = canPress && dsY >= 170.0f && dsY <= 192.0f ? menuYAction() : nullptr) {
            const float halfW = (10.0f + 3.0f + measureText(trDyn(ya), 11.0f / (float)FONT_CHAR_H)) * 0.5f + 4.0f;
            if (ndsBarHit(dsX, dsY, false) == 0 && fabsf(dsX - 128.0f) <= halfW) {
                ndsPressFlash(128.0f - halfW, 171.0f, halfW * 2.0f, 21.0f);
                touchPress([this]() { if (menuYAction()) touchPressButton(BTN_WEST); });
                return;
            }
        }
        if (canPress && ndsBarHit(dsX, dsY, true) != 0) {
            touchPress([this, bar = ndsBarHit(dsX, dsY, false)]() {
                if (bar < 0) ndsNavBack();                  // "Back" bar -> pop the level / return to the root
                else {
                    ndsNavSelect(true);                     // "OK" bar -> activate the current selection
                    if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0) mLaunchFadeStart = uptimeMillis();
                }
            });
            return;
        }
        if (scrolling && dsX >= sbx && dsX < sbx + sbw) {
            if (dsY >= grooveTop && dsY < grooveBot) {                         // groove
                float thumbH = thumbHof();
                float scrollFrac = maxScroll > 0.0f ? mNdsSubScroll / maxScroll : 0.0f;
                float thumbY = grooveTop + (grooveH - thumbH) * scrollFrac;
                if (dsY >= thumbY && dsY < thumbY + thumbH) mNdsListThumb = true;      // grab the thumb 1:1
                else mNdsDragMode = 10;                                               // blank groove
            }
        }
    } else if (down && mapped) {
        float prevScroll = mNdsSubScroll;
        if (fabsf(dsY - mNdsTouchDownY) > kNdsTouchSlopDs || fabsf(dsX - mNdsTouchDownX) > kNdsTouchSlopDs) mNdsTouchMoved = true;
        if (mNdsListThumb && scrolling && n > 0) {
            // Scrollbar thumb drag: the thumb centre tracks the finger 1:1 (no fling on release).
            float thumbH = thumbHof();
            float f = (grooveH - thumbH) > 0.0f ? (dsY - grooveTop - thumbH * 0.5f) / (grooveH - thumbH) : 0.0f;
            if (f < 0.0f) f = 0.0f; if (f > 1.0f) f = 1.0f;
            mNdsSubScroll = f * maxScroll; syncSel(); mDisplayDirty = true;
        } else if (mNdsTouchMoved && scrolling && n > 0 &&
                   (mNdsListScrub || (mNdsTouchDownX >= 34.0f && mNdsTouchDownX <= 220.0f))) {
            // Content pixel-scroll (web scrub): the list follows the finger 1:1; velocity feeds the fling.
            mNdsListScrub = true;
            mNdsSubScroll = mNdsListScrubDown + (mNdsTouchDownY - dsY) / pitch;
            if (mNdsSubScroll < 0.0f) mNdsSubScroll = 0.0f;
            if (mNdsSubScroll > maxScroll) mNdsSubScroll = maxScroll;
            mNdsListFlingVel = mNdsSubScroll - prevScroll;   // rows/frame
            if (mNdsSubScroll != prevScroll) mNdsTouchMoveMs = (int64_t)uptimeMillis();
            mDisplayDirty = true;
        }
    } else if (upEdge && mNdsDragMode == 10) {              // blank groove: jump the thumb centre under the finger
        mNdsDragMode = 0;
        if (scrolling && !mNdsTouchMoved) {
            float thumbH = thumbHof();
            float f = (grooveH - thumbH) > 0.0f ? (mNdsTouchDownY - grooveTop - thumbH * 0.5f) / (grooveH - thumbH) : 0.0f;
            if (f < 0.0f) f = 0.0f; if (f > 1.0f) f = 1.0f;
            mNdsSubScroll = f * maxScroll;
            syncSel(); mDisplayDirty = true;
        }
    } else if (upEdge && (mNdsListThumb || (mNdsTouchMoved && mNdsListScrub))) {
        // Release a scrollbar/content drag: the thumb stops dead, a content drag coasts on its fling.
        if (mNdsListThumb || (int64_t)uptimeMillis() - mNdsTouchMoveMs > 80) mNdsListFlingVel = 0.0f;   // held still: no coast
        mNdsListThumb = false; mNdsListScrub = false;
    } else if (upEdge && !mNdsTouchMoved) {                 // a TAP
        if (mNdsTouchDownY >= listTop && mNdsTouchDownY <= listBot &&
            mNdsTouchDownX >= 34.0f && mNdsTouchDownX <= 220.0f && n > 0) {
            int i = (int)floorf((mNdsTouchDownY - top0) / pitch + scroll);
            float rowY = top0 + ((float)i - scroll) * pitch;             // reject taps in the gap
            if (i >= 0 && i < n && mNdsTouchDownY >= rowY && mNdsTouchDownY <= rowY + bh) {
                *selPtr = i; mDisplayDirty = true;
                ndsNavSelect(true);                        // activate the tapped row (root/category/stack aware)
                if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0)
                    mLaunchFadeStart = uptimeMillis();      // touch launch: drive the fade (see ndsTouchFrame)
            }
        }
    }
    mTouchWasDown = mTouchDown;
}

// DSi picker list touch (Time Zone / System Language), matching renderNdsPickerList's layout
// (bx17 bw222, listTop30 listBot168, pitch26). Tap a row to pick it and confirm (DSi "touch
// confirms" model); drag to scroll a long list; tap the "Back" hint to cancel or "OK" to confirm
// the current selection. The picker index (mTzSelected / mLangSelected) is what the renderer and
// the XMB apply path (closeTimezoneGlobe / closeLanguagePicker) both read.
void NanoMenu::ndsPickerTouch() {
    if (!mOverlayMode && mLaunchFadeStart > 0) { mTouchWasDown = mTouchDown; return; }  // frozen during launch
    const bool isLang = mPs3LangActive;
    int* selPtr = nullptr; int n = 0;
    if (mPs3TzActive)        { selPtr = &mTzSelected;   n = (int)mTzEntries.size(); }
    else if (mPs3LangActive) { selPtr = &mLangSelected; n = LOCALE_COUNT; }
    if (!selPtr || n <= 0) { mTouchWasDown = mTouchDown; return; }

    float dsX, dsY; const bool mapped = ndsMapTouchDs(dsX, dsY);   // maps into the DSi carousel rect (bottom band when stacked)

    bool down = mTouchDown, downEdge = down && !mTouchWasDown, upEdge = !down && mTouchWasDown;
    const float listTop = 30.0f, listBot = 168.0f, bh = 24.0f, pitch = 26.0f;
    const int fitRows = (int)((listBot - listTop) / pitch);
    const bool scrolling = n > fitRows;
    const float top0 = scrolling ? listTop : roundf(94.0f - (float)(n - 1) * pitch * 0.5f - 12.0f);
    const float scroll = scrolling ? mNdsSubScroll : 0.0f;

    if (downEdge && mapped) {
        mNdsTouchMoved = false; mNdsTouchDownX = dsX; mNdsTouchDownY = dsY; mNdsSubDownSel = *selPtr;
        if (const int bar = ndsBarHit(dsX, dsY, true)) {   // the Back / OK bar is a press
            touchPress([this, bar]() {
                if (mPs3LangActive) closeLanguagePicker(bar > 0);
                else if (mPs3TzActive) closeTimezoneGlobe(bar > 0);
            });
            return;
        }
    } else if (down && mapped) {
        if (fabsf(dsY - mNdsTouchDownY) > kNdsTouchSlopDs || fabsf(dsX - mNdsTouchDownX) > kNdsTouchSlopDs) mNdsTouchMoved = true;
        if (mNdsTouchMoved && scrolling) {
            int d = (int)lroundf((mNdsTouchDownY - dsY) / pitch);
            int ns = mNdsSubDownSel + d; if (ns < 0) ns = 0; if (ns > n - 1) ns = n - 1;
            if (ns != *selPtr) { *selPtr = ns; mDisplayDirty = true; }   // language: live preview follows in the dispatch
        }
    } else if (upEdge && !mNdsTouchMoved) {                              // a TAP
        if (mNdsTouchDownY >= listTop && mNdsTouchDownY <= listBot &&
            mNdsTouchDownX >= 17.0f && mNdsTouchDownX <= 227.0f) {
            int i = (int)floorf((mNdsTouchDownY - top0) / pitch + scroll);
            float rowY = top0 + ((float)i - scroll) * pitch;            // reject taps in the gap
            if (i >= 0 && i < n && mNdsTouchDownY >= rowY && mNdsTouchDownY <= rowY + bh) {
                *selPtr = i;
                if (isLang) closeLanguagePicker(true); else closeTimezoneGlobe(true);   // pick + apply + close
            }
        }
    }
    mTouchWasDown = mTouchDown;
}

// DSi settings-options SIDE PANEL touch (matches renderNdsSidePanel): tap a glossy row to
// select + activate it, drag to scroll a long list, tap the "Back" hint to dismiss, or drag
// the slider track. Rebuilds the same visible-row -> real-index map the renderer uses so the
// tapped row drives the correct mPs3OptSel / mPs3OptSubSel / mPs3DlgSel.
void NanoMenu::ndsSidePanelTouch() {
    if (!mOverlayMode && mLaunchFadeStart > 0) { mTouchWasDown = mTouchDown; return; }  // frozen during launch
    float dsX, dsY; const bool mapped = ndsMapTouchDs(dsX, dsY);   // maps into the DSi carousel rect (bottom band when stacked)

    // Rebuild the visible-row -> real-index map exactly as renderNdsSidePanel does.
    const bool optSrc = (mPs3OptActive || mPs3OptClosing);
    bool subOpen = false, slider = false;
    std::vector<int> realIdx; int n = 0, curSel = 0;
    if (optSrc) {
        subOpen = mPs3OptSubOpen && mPs3OptSel >= 0 && mPs3OptSel < (int)mPs3OptSubRows.size()
                  && !mPs3OptSubRows[mPs3OptSel].empty();
        if (subOpen) {
            n = (int)mPs3OptSubRows[mPs3OptSel].size();
            for (int j = 0; j < n; j++) realIdx.push_back(j);
            curSel = mPs3OptSubSel;
        } else {
            int m = (int)mPs3OptLabels.size();
            for (int i = 0; i < m; i++) {
                if (i < (int)mPs3OptSep.size() && mPs3OptSep[i]) continue;
                if (i == mPs3OptSel) curSel = (int)realIdx.size();
                realIdx.push_back(i);
            }
            n = (int)realIdx.size();
        }
    } else {
        slider = mPs3DlgSlider && mPs3DlgOptions.empty();
        n = (int)mPs3DlgOptions.size();
        for (int i = 0; i < n; i++) realIdx.push_back(i);
        curSel = mPs3DlgSel;
    }

    bool down = mTouchDown, downEdge = down && !mTouchWasDown, upEdge = !down && mTouchWasDown;

    if (slider) {                                          // drag the value track (DS x 40..216, y ~108..136)
        // A touch that starts on the track drags it (and keeps dragging if the finger drifts off
        // it vertically); a tap on the bottom bar is Back (left) or OK (right), as in the lists.
        if (downEdge && mapped) {
            mNdsTouchDownX = dsX; mNdsTouchDownY = dsY; mNdsTouchMoved = false;
            if (const int bar = ndsBarHit(dsX, dsY, true)) {   // the Back / OK bar is a press
                touchPress([this, bar]() {
                    if (bar < 0) ps3XmbBack();
                    else ps3XmbSelect();                // commit the value, like the D-pad confirm
                });
                return;
            }
        }
        const bool onTrack = mNdsTouchDownY >= 104.0f && mNdsTouchDownY <= 140.0f;
        if (down && mapped && onTrack) {
            float t = (dsX - 40.0f) / (216.0f - 40.0f); if (t < 0.0f) t = 0.0f; if (t > 1.0f) t = 1.0f;
            float v = mPs3DlgSldMin + t * (mPs3DlgSldMax - mPs3DlgSldMin);
            float steps = roundf((v - mPs3DlgSldMin) / mPs3DlgSldStep);
            v = mPs3DlgSldMin + steps * mPs3DlgSldStep;
            if (v < mPs3DlgSldMin) v = mPs3DlgSldMin; if (v > mPs3DlgSldMax) v = mPs3DlgSldMax;
            if (v != mPs3DlgSldVal) {
                mPs3DlgSldVal = v; mDisplayDirty = true;
                screenCalSliderPreview();
                if (mShaderParamEdit >= 0 && mShaderParamEdit < (int)mShaderParams.size()) {
                    mShaderParams[mShaderParamEdit].cur = v; shaderApplyParamLive(mShaderParamEdit);
                }
            }
        }
        mTouchWasDown = mTouchDown; return;
    }

    // list layout mirrors renderNdsSidePanel.
    const float listTop = 30.0f, listBot = 168.0f, bh = 24.0f, bx = 34.0f, bw = 186.0f;
    const int fitRows = (int)((listBot - listTop) / 32.0f);
    const bool scrolling = n > fitRows;
    const float pitch = scrolling ? 32.0f : (n >= 4 ? 32.0f : 40.0f);
    const float top0 = scrolling ? listTop : roundf(94.0f - (float)(n - 1) * pitch * 0.5f - 12.0f);
    const float scroll = scrolling ? mNdsSubScroll : 0.0f;

    if (downEdge && mapped) {
        mNdsTouchMoved = false; mNdsTouchDownX = dsX; mNdsTouchDownY = dsY; mNdsSubDownSel = curSel;
        if (const int bar = ndsBarHit(dsX, dsY, true)) {   // the Back / OK bar is a press
            touchPress([this, bar, optSrc]() {
                if (bar < 0) ps3XmbBack();                  // "Back" bar -> dismiss / back out a submenu
                else {
                    // "OK" bar -> confirm/apply the current selection (matches the D-pad confirm).
                    if (optSrc) xmbOptEnter(); else ps3XmbSelect();
                    if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0) mLaunchFadeStart = uptimeMillis();
                }
            });
            return;
        }
    } else if (down && mapped) {
        if (fabsf(dsY - mNdsTouchDownY) > kNdsTouchSlopDs || fabsf(dsX - mNdsTouchDownX) > kNdsTouchSlopDs) mNdsTouchMoved = true;
        if (mNdsTouchMoved && scrolling && n > 0) {         // vertical drag steps the selection (drives the scroll)
            int d = (int)lroundf((mNdsTouchDownY - dsY) / pitch);
            int ns = mNdsSubDownSel + d; if (ns < 0) ns = 0; if (ns > n - 1) ns = n - 1;
            if (optSrc && !subOpen) { if (ns < (int)realIdx.size()) mPs3OptSel = realIdx[ns]; }
            else if (optSrc && subOpen) mPs3OptSubSel = ns;
            else mPs3DlgSel = ns;
            mDisplayDirty = true;
        }
    } else if (upEdge) {
        if (!mNdsTouchMoved && mNdsTouchDownY >= listTop && mNdsTouchDownY <= listBot &&
                   mNdsTouchDownX >= bx && mNdsTouchDownX <= bx + bw && n > 0) {
            // A row's whole pitch (half the gap above and below its button) picks it, as on the
            // single panel (renderNdsSidePanel).
            const float gap = (pitch - bh) * 0.5f;
            int i = (int)floorf((mNdsTouchDownY + gap - top0) / pitch + scroll);
            if (i >= 0 && i < n) {
                if (optSrc && !subOpen) { mPs3OptSel = realIdx[i]; xmbOptEnter(); }
                else if (optSrc && subOpen) { mPs3OptSubSel = i; xmbOptEnter(); }
                else { mPs3DlgSel = i; ps3XmbSelect(); }   // confirm/apply the chosen option
                if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0)
                    mLaunchFadeStart = uptimeMillis();      // a row could launch: drive the fade (see ndsTouchFrame)
                mDisplayDirty = true;
            }
        }
    }
    mTouchWasDown = mTouchDown;
}

// DSi message-box DIALOG touch (matches renderNdsDialog): tap a button (left = option 0,
// right = option 1, or the single OK), or tap the scrim outside the panel to cancel. Mirrors
// the XMB dialog tap model (set mPs3DlgSel, then ps3XmbSelect applies it).
void NanoMenu::ndsDialogTouch() {
    if (!mOverlayMode && mLaunchFadeStart > 0) { mTouchWasDown = mTouchDown; return; }  // frozen during launch
    float dsX, dsY; const bool mapped = ndsMapTouchDs(dsX, dsY);   // maps into the DSi carousel rect (bottom band when stacked)

    bool down = mTouchDown, downEdge = down && !mTouchWasDown, upEdge = !down && mTouchWasDown;
    const bool gi = ndsGameInfoActive(), paged = ndsDlgInfoPaged();
    const int nOpt = (int)mPs3DlgOptions.size();
    const float by = 18.0f;                                 // panel top (settled); buttons at by+118 h32
    const float btnY = by + 118.0f, btnH = 32.0f;
    if (downEdge && mapped) {
        mNdsTouchDownX = dsX; mNdsTouchDownY = dsY; mNdsTouchMoved = false;
        // The buttons, the L/R pager pills and the game page's Back chevron are presses (touchPress),
        // and the rest of the gesture does nothing.
        auto pressed = [&](std::function<void()> act) {
            ndsPressFlash(dsX - 12.0f, dsY - 10.0f, 24.0f, 20.0f);   // around the finger on the pressed control
            touchPress(std::move(act));
        };
        auto choose = [this](int i) {
            return [this, i]() { if (mPs3DlgActive && !mPs3DlgClosing) { mPs3DlgSel = i; ps3XmbSelect(); } };
        };
        if (gi || paged) {
            // pill hit regions differ: game page pills sit in the screen corners (x14/x242, y181),
            // the dialog pager flanks the OK button (x30/x226, y150).
            const float lx = gi ? 14.0f : 30.0f, rx = gi ? 242.0f : 226.0f, ppy = gi ? 181.0f : 150.0f;
            if (dsY >= ppy - 9.0f && dsY <= ppy + 14.0f) {
                if (fabsf(dsX - lx) <= 15.0f) { pressed([this]() { ndsInfoPage(-1); }); return; }
                if (fabsf(dsX - rx) <= 15.0f) { pressed([this]() { ndsInfoPage(+1); }); return; }
            }
            if (gi && dsX >= 0.0f && dsX <= 24.0f && dsY >= 0.0f && dsY <= 26.0f) { pressed([this]() { ps3XmbBack(); }); return; }
        }
        if (!gi && dsY >= btnY && dsY <= btnY + btnH) {
            if (nOpt >= 3) {
                for (int i = 0; i < 3; i++)
                    if (dsX >= kNdsDlg3BtnX[i] && dsX <= kNdsDlg3BtnX[i] + kNdsDlg3BtnW) { pressed(choose(i)); return; }
            } else if (nOpt >= 2) {
                if (dsX >= 37.0f && dsX <= 126.0f)       { pressed(choose(0)); return; }
                if (dsX >= 134.0f && dsX <= 223.0f)      { pressed(choose(1)); return; }
            } else if (!otaInProgress() && dsX >= 84.0f && dsX <= 172.0f) {   // the single OK (renderNdsDialog)
                pressed(choose(0)); return;
            }
        }
    } else if (down && mapped) {
        if (fabsf(dsY - mNdsTouchDownY) > kNdsTouchSlopDs || fabsf(dsX - mNdsTouchDownX) > kNdsTouchSlopDs) mNdsTouchMoved = true;
    } else if (upEdge) {
        // Game Information page / paginated info dialog: swipe-to-page; other taps on the game page
        // do nothing.
        if (gi || paged) {
            if (mNdsTouchMoved) {                            // horizontal swipe turns the page
                float dxTot = dsX - mNdsTouchDownX;
                if (fabsf(dxTot) > 30.0f && fabsf(dxTot) > fabsf(dsY - mNdsTouchDownY))
                    ndsInfoPage(dxTot < 0 ? +1 : -1);        // swipe left = next
                mTouchWasDown = mTouchDown; return;
            }
            if (gi) { mTouchWasDown = mTouchDown; return; }
            // paged dialog: fall through to the standard OK / scrim tap handling below
        }
        if (!mNdsTouchMoved) {
            bool inPanel = (mNdsTouchDownX >= 16.0f && mNdsTouchDownX <= 240.0f &&
                            mNdsTouchDownY >= by && mNdsTouchDownY <= by + 156.0f);
            bool onButtons = (mNdsTouchDownY >= btnY && mNdsTouchDownY <= btnY + btnH);
            if (onButtons && nOpt >= 2) {
                // between the buttons: nothing
            } else if (inPanel && nOpt <= 1) {
                if (nOpt == 1) mPs3DlgSel = 0;
                ps3XmbSelect();                             // single-button / message dialog: any panel tap = OK
            } else if (!inPanel) {
                ps3XmbBack();                               // tap the scrim outside the panel = cancel
            }
        }
    }
    mTouchWasDown = mTouchDown;
}

// True if a comma-separated slide-action list (persist.gammaos.rotate.down_action/up_action)
// contains the given action. down_action/up_action are now multi-action lists (e.g. "rotate,clock"),
// so nano scans the list for the actions it owns (rotate/natural drive sys.gammaos.rotate.state, and
// "clock" opens the PSP clock); the framework owns screenoff/wake/launch on its own key path.
static bool slideActionHas(const char* list, const char* act) {
    if (!list || !*list || !act) return false;
    const size_t alen = strlen(act);
    for (const char* p = list; *p; ) {
        while (*p == ' ' || *p == ',') ++p;
        const char* s = p;
        while (*p && *p != ',') ++p;
        const char* e = p;
        while (e > s && e[-1] == ' ') --e;
        if ((size_t)(e - s) == alen && strncmp(s, act, alen) == 0) return true;
    }
    return false;
}

// See NanoMenu.h. Read after a device is opened and as the overlay is raised (its keys went to the game until
// then); in between the locks follow the events. EVIOCGLED also drops the lamps' own queued events, which
// its answer includes.
void NanoMenu::kbdLocksRead(int openedFd) {
    constexpr size_t kBits = 8 * sizeof(unsigned long);
    struct Lamps { bool caps = false, num = false, capsLit = false, numLit = false; };
    auto lampsOf = [this](int fd) {
        Lamps l;
        if (fd < 0 || fdPlayer(fd) != 0) return l;
        unsigned long has[(LED_CNT + kBits - 1) / kBits] = {}, lit[(LED_CNT + kBits - 1) / kBits] = {};
        auto bit = [](const unsigned long* bits, int b) { return ((bits[b / kBits] >> (b % kBits)) & 1UL) != 0; };
        if (ioctl(fd, EVIOCGBIT(EV_LED, sizeof(has)), has) < 0) return l;
        if (!bit(has, LED_CAPSL) && !bit(has, LED_NUML)) return l;
        if (ioctl(fd, EVIOCGLED(sizeof(lit)), lit) < 0) return l;
        l.caps = bit(has, LED_CAPSL);
        l.num = bit(has, LED_NUML);
        l.capsLit = bit(lit, LED_CAPSL);
        l.numLit = bit(lit, LED_NUML);
        return l;
    };
    if (openedFd >= 0) {
        const Lamps l = lampsOf(openedFd);
        if (!l.caps && !l.num) return;
    }
    Lamps all;
    for (int fd : mInputFds) {
        const Lamps l = lampsOf(fd);
        all.num = all.num || l.num;
        all.capsLit = all.capsLit || l.capsLit;
        all.numLit = all.numLit || l.numLit;
    }
    mKbdLocks.fromLamps(all.capsLit, all.num, all.numLit);
}

void NanoMenu::armAppLaunchTrigger(const std::string& syncPkg) {
    mLaunchHandOffMs = elapsedRealtime();
    const std::string pkg = !syncPkg.empty() ? syncPkg : android::base::GetProperty("sys.gammaos.nano.launch_app", "");
    if (!mOverlayMode) emuSettingsSyncLaunch(pkg);
    // review X1 (sections 7.8, 7.9): gammapad's session for this app before the app is started, so its
    // limit and standby slots are in place before it reads its pads. A home that is composited
    // by SurfaceFlinger starts the app after its launch effect (hundreds of ms away: the write is long
    // answered by then); the DRM home starts it from here, after gammapad's answer (appSessionAckThenFire).
    // An unset launch_app is the framework's default launch, RetroArch (the recent list reads it so too).
    const int seq = appSessionWrite(pkg.empty() ? std::string("com.retroarch.aarch64") : pkg);
    if (!mOverlayMode && !sDrmActive) { mLaunchTriggerDeferred = true; return; }
    if (seq > 0) {
        mLaunchTriggerHeld.store(true);
        appSessionAckThenFire(seq);
        return;
    }
    commitLaunch(LaunchTuple().retroarch("1"));
}

// The session for an app Nano launches (review X1, sections 7.8, 7.9): "<seq>;<package>" to gammapad, once,
// before the start. Not for what gammapad never starts one for or gates elsewhere (launchSessionTarget:
// a menu app), nor while a runner holds the property (its end writes the hand-off
// app's). A property write: no wait here. Returns the seq written, 0 when none.
int NanoMenu::appSessionWrite(const std::string& pkg) {
    if (mRunnerSessionActive) return 0;
    const std::string target = nanoslots::launchSessionTarget(
            pkg, nanoslots::readTextFile(nanoslots::names().playersFile, 64u << 10));
    if (target.empty()) return 0;
    char cur[PROPERTY_VALUE_MAX] = {};
    property_get(nanoslots::kSessionProp, cur, "");
    const std::string value = nanoslots::nextSessionValue(cur, target);
    if (property_set(nanoslots::kSessionProp, value.c_str()) != 0) {
        ALOGW("app session: cannot write %s", value.c_str());
        return 0;
    }
    // The app is launched again: it is no longer the one left running behind the home. left_pkg is
    // never cleared elsewhere, and a stale one would keep this session alive after the game is closed.
    char left[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.left_pkg", left, "");
    if (target == left) property_set("sys.gammaos.nano.left_pkg", "");
    return nanoslots::sessionSeqOf(value);
}

// The DRM home's app start, after gammapad has applied the session (its slots file's `session` line
// reaching SEQ) or 300 ms at most (section 7.8: then it launches anyway and says so). On a worker: the
// render and input threads never wait. With no gammapad to answer (appSessionAnswered) nothing is
// waited for. fireHeldLaunchTrigger runs once, from here or from the exit path, whichever comes
// first, so the start cannot be lost to the process ending.
void NanoMenu::appSessionAckThenFire(int seq) {
    if (seq <= 0 || !appSessionAnswered()) {
        fireHeldLaunchTrigger();
        return;
    }
    std::thread([this, seq]() {
        if (!appSessionWait(seq, &mLaunchTriggerHeld) && mLaunchTriggerHeld.load())
            ALOGW("app session: gammapad did not acknowledge seq %d in %d ms, launching anyway", seq,
                  (int)nanoslots::kSessionAckMs);
        fireHeldLaunchTrigger();
    }).detach();
}

// Whether a session write will be answered: not when slots_gen was never published (Controller Enable
// Off since the boot), nor when Controller Enable is Off now. Two property reads per launch.
bool NanoMenu::appSessionAnswered() {
    const nanoslots::Names& n = nanoslots::names();
    return nanoslots::sessionAnswerExpected(__system_property_find(n.slotsGen) != nullptr,
                                            n.enableKey ? android::base::GetProperty(n.enableKey, "") : "1");
}

bool NanoMenu::appSessionWait(int seq, const std::atomic<bool>* whileTrue) {
    const int64_t deadline = (int64_t)android::uptimeMillis() + nanoslots::kSessionAckMs;
    while ((!whileTrue || whileTrue->load()) && (int64_t)android::uptimeMillis() < deadline) {
        if (nanoslots::slotsAckedSession(nanoslots::readTextFile(nanoslots::names().slotsFile), seq)) return true;
        usleep(5000);
    }
    return false;
}

void NanoMenu::fireHeldLaunchTrigger() {
    if (mLaunchTriggerHeld.exchange(false)) commitLaunch(LaunchTuple().retroarch("1"));
}

// Nano is the home with no app left (the DRM home starting, the overlay becoming the launcher): the
// session of an app it launched ends ("<seq>;"), as the design's "home or Nano in front with no game
// suspended" (section 7.9). gammapad ends only what it started from fg_pkg itself; a session Nano
// wrote it does not end. Not while an app is launched (app_launched), nor for an app a quit left
// running behind the home (left_pkg): a game suspended there keeps its session and its idle slots, and
// a relaunch of the same package continues it.
void NanoMenu::appSessionEndIfNoApp() {
    if (mRunnerSessionActive) return;
    char cur[PROPERTY_VALUE_MAX] = {};
    property_get(nanoslots::kSessionProp, cur, "");
    if (cur[0] == '\0') return;
    char left[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.left_pkg", left, "");
    if (!nanoslots::appSessionEndWanted(cur, property_get_bool("sys.gammaos.nano.app_launched", false), left)) return;
    property_set(nanoslots::kSessionProp, nanoslots::nextSessionValue(cur, "").c_str());
}

// An app about to be closed is not one left running behind the home: cleared before the home takes
// over (appSessionEndIfNoApp keeps the session of the app left_pkg names). "" forgets whichever it is.
void NanoMenu::appSessionForgetLeft(const std::string& pkg) {
    char left[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.left_pkg", left, "");
    if (left[0] != '\0' && (pkg.empty() || pkg == left)) property_set("sys.gammaos.nano.left_pkg", "");
}

// padmerge56: the player an input fd is (NanoMenu.h mFdPlayer), classified once.
int NanoMenu::fdPlayer(int fd) {
    auto it = mFdPlayer.find(fd);
    if (it != mFdPlayer.end()) return it->second;
    const int player = nanoabxy::playerOfFd(fd);
    mFdPlayer[fd] = player;
    mInputGen++;
    if (player >= 1) mAnySlotCache = 1;
    return player;
}

// NR-5 (and NM-9): a device's stick axis ranges, read once per fd (EVIOCGABS), so the runner scales a
// stick from what the axis really reports: the built-in pad's 0..255 and a slot device's -32768..32767
// alike (nanoslots::stickEvent). Dropped with mFdPlayer when the fd closes or is reopened.
nanoslots::StickRanges& NanoMenu::stickRangesOf(int fd) {
    nanoslots::StickRanges& r = mFdStick[fd];
    if (r.read) return r;
    r.read = true;
    if (fd == mMenuFeedFd) {   // padd's tap, no device to ask: Thimsy Gamepad's own scale (Calibrate.h)
        r.x = r.y = {-32768, 32767};
        return r;
    }
    r.stick = nanoabxy::isStickFd(fd);
    auto range = [fd](int code, nanoslots::AbsRange* out) {
        struct input_absinfo info = {};
        if (ioctl(fd, EVIOCGABS(code), &info) == 0 && info.maximum > info.minimum) {
            out->min = info.minimum;
            out->max = info.maximum;
        }
    };
    range(ABS_X, &r.x);
    range(ABS_Y, &r.y);
    range(ABS_Z, &r.z);
    range(ABS_RX, &r.rx);
    range(ABS_RY, &r.ry);
    range(ABS_RZ, &r.rz);
    return r;
}

bool NanoMenu::anySlotFd() {
    if (mAnySlotCache >= 0) return mAnySlotCache != 0;
    bool any = false;
    for (int fd : mInputFds)
        if (fdPlayer(fd) >= 1) { any = true; break; }
    mAnySlotCache = any ? 1 : 0;
    return any;
}

bool NanoMenu::fdMenuAllowed(int fd) {
    return nanoabxy::menuEventAllowed(fdPlayer(fd), anySlotFd());
}

bool NanoMenu::fdHotkeys(int fd) {
    if (!fdMenuAllowed(fd)) return false;
    if (anySlotFd()) return true;
    const int merge = padmerge::mergeOn([](const std::string& key) { return android::base::GetProperty(key, ""); }) ? 1 : 0;
    if (mFirstPadMerge != merge || mFirstPadGen != mInputGen) {
        std::vector<nanofirstpad::Node> nodes;
        for (int f : mInputFds) nodes.push_back(nanofirstpad::readNode(f, fdPlayer(f)));
        mFirstPad.update(std::move(nodes), merge != 0);
        mFirstPadMerge = merge;
        mFirstPadGen = mInputGen;
    }
    return !mFirstPad.guest(fd);
}


// padmerge56 (section 7.8): the runner session. Nothing here blocks the render thread: the
// property is written once, and gammapad's acknowledgement (its slots file's session line
// reaching our seq) is looked for only when slots_gen moves, for 300 ms at most (a log line
// if it never comes: Controller Enable off, gammapad down; nanoslots::SessionAck). Nothing
// depends on the answer; gammapad applies the session whenever it reads it, and the runner's
// own setup (core load) takes longer than that.
void NanoMenu::runnerSessionStart(const char* runner) {
    if (mRunnerSessionActive) return;
    mRunnerSessionActive = true;
    mRunnerTarget = runner;
    propEdge(mSlotsGenEdge);   // seed: later slots_gen moves are gammapad's answers
    char cur[PROPERTY_VALUE_MAX] = {};
    property_get(nanoslots::kSessionProp, cur, "");
    const std::string value = nanoslots::nextSessionValue(cur, runner);
    const int64_t now = (int64_t)android::uptimeMillis();
    mRunnerAck.start(nanoslots::sessionSeqOf(value), now);
    mRunnerRetry.begin(nanoslots::sessionSeqOf(value), now);   // NR-1: written again if gammapad missed it
    property_set(nanoslots::kSessionProp, value.c_str());
}

// HANDOFFPKG: the runner hands its game to this app (Quick Resume's RetroArch): "<seq>;<package>"
// replaces the runner's session in the one write (gammapad ends the old one and starts the new), so the
// preview keeps its limit to the last frame and the app has a Nano session from its first (NR-4). Empty:
// "<seq>;", nothing in front is a game.
void NanoMenu::runnerSessionEnd(const std::string& handoffPkg) {
    if (!mRunnerSessionActive) return;
    mRunnerSessionActive = false;
    mRunnerAck.cancel();
    mRunnerRetry.end();
    char cur[PROPERTY_VALUE_MAX] = {};
    property_get(nanoslots::kSessionProp, cur, "");
    const std::string target = handoffPkg.empty() ? std::string()
            : nanoslots::launchSessionTarget(handoffPkg, nanoslots::readTextFile(nanoslots::names().playersFile, 64u << 10));
    property_set(nanoslots::kSessionProp, nanoslots::nextSessionValue(cur, target).c_str());
}

// NR-1: gammapad that started after the write (Quick Resume starts at T+3.5 s, gammapad later on some
// boots) or restarted during the preview treats the value it finds as an earlier run's and never acts
// on it: the runner would sit in menu context, players 2..8 gated. Once the answer window is over, a
// slots file that shows gammapad running with a `session` line behind ours gets the session written
// again with the next seq, at most 3 times. Event driven: the file is read when slots_gen moved, and
// once when the window ends (a gammapad that came up inside the window moves nothing after it).
void NanoMenu::runnerSessionCheck(bool slotsMoved) {
    if (!mRunnerSessionActive || !mRunnerRetry.active()) return;
    int64_t now = 0;
    bool read = slotsMoved;
    if (mRunnerRetry.needsDeadlineCheck()) {
        now = (int64_t)android::uptimeMillis();
        if (mRunnerRetry.deadlineDue(now)) read = true;
    }
    if (!read) return;
    if (now == 0) now = (int64_t)android::uptimeMillis();
    const nanoslots::Slots slots = nanoslots::parseSlots(nanoslots::readTextFile(nanoslots::names().slotsFile));
    if (!mRunnerRetry.rewrite(slots.ok, slots.sessionSeq, now)) return;
    char cur[PROPERTY_VALUE_MAX] = {};
    property_get(nanoslots::kSessionProp, cur, "");
    const std::string value = nanoslots::nextSessionValue(cur, mRunnerTarget);
    ALOGW("runner session: gammapad is at seq %d, not %d: written again as %s", slots.sessionSeq,
          mRunnerRetry.seq(), value.c_str());
    mRunnerAck.start(nanoslots::sessionSeqOf(value), now);
    mRunnerRetry.wrote(nanoslots::sessionSeqOf(value), now);
    property_set(nanoslots::kSessionProp, value.c_str());
}

// Called once per runner frame: a serial compare while nothing moved (no property read, no
// allocation, no file). slots_gen moving means slot fds came or went (rescan the devices) and,
// while the session's answer is pending, may be that answer (read the slots file, once).
void NanoMenu::qrSlotsRescan() {
    // Until the property exists (Controller Enable off) look for it every 30th call only.
    if (!mSlotsGenEdge.pi && (mSlotsGenRetry++ % 30) != 0) return;
    const bool moved = propEdge(mSlotsGenEdge);
    if (mRunnerAck.pending()) {
        int slotsSeq = -1;
        if (moved) {
            const nanoslots::Slots slots = nanoslots::parseSlots(
                    nanoslots::readTextFile(nanoslots::names().slotsFile));
            if (slots.ok) slotsSeq = slots.sessionSeq;
        }
        const int seq = mRunnerAck.seq();
        if (mRunnerAck.step(slotsSeq, (int64_t)android::uptimeMillis()) ==
            nanoslots::SessionAck::Result::TimedOut)
            ALOGW("runner session: gammapad did not acknowledge seq %d in %d ms", seq,
                  (int)nanoslots::kSessionAckMs);
    }
    runnerSessionCheck(moved);   // NR-1: written again when gammapad missed it
    if (moved) checkInputHotplug();   // slot fds that came or went during the session
}

// The grabbing home's power hold: the Power menu opens at 1.5 s, and a hold to 7 s shuts down, as
// PhoneWindowManager does where it sees the key (nano-powerwatch backs both up).
// The Anbernic button (the device's function button, or Back where it doubles as one: devkeys) is
// down, read from the devices; *fdOut gets the one it is down on.
bool NanoMenu::anbernicPhysicallyDown(int* fdOut) {
    const std::vector<int> codes = devkeys::current().modifierCodes();
    for (int fd : mInputFds) {
        // Player 1's button only: another player's press of the same code is not the Anbernic
        // button (section 8.2).
        if (!fdHotkeys(fd)) continue;
        unsigned char state[KEY_MAX / 8 + 1] = {};
        if (ioctl(fd, EVIOCGKEY(sizeof(state)), state) < 0) continue;
        for (int code : codes) {
            if (state[code / 8] & (1 << (code % 8))) { if (fdOut) *fdOut = fd; return true; }
        }
    }
    return false;
}

// Player 1's Back is down (fdHotkeys): the Quick Resume splash asks before a hold counts, since the
// release may be among lost events.
bool NanoMenu::backPhysicallyDown() {
    for (int fd : mInputFds) {
        if (!fdHotkeys(fd)) continue;
        unsigned char state[KEY_MAX / 8 + 1] = {};
        if (ioctl(fd, EVIOCGKEY(sizeof(state)), state) < 0) continue;
        for (int code = 0; code <= KEY_MAX; code++)
            if ((state[code / 8] & (1 << (code % 8))) && (code == KEY_BACK || devkeys::current().isBack(code))) return true;
    }
    return false;
}

void NanoMenu::powerHoldTick() {
    if (mPowerHoldMs == 0 || android::uptimeMillis() - mPowerHoldMs < 7000) return;
    mPowerHoldMs = 0;
    bool down = false;
    for (int fd : mInputFds) {
        unsigned char state[KEY_MAX / 8 + 1] = {};
        if (ioctl(fd, EVIOCGKEY(sizeof(state)), state) >= 0 && (state[KEY_POWER / 8] & (1 << (KEY_POWER % 8))))
            down = true;
    }
    if (!down) return;   // its release was read elsewhere
    ALOGI("NanoMenu: power held 7 s -> shut down");
    // Not a clean end for the display service's crash guard (init.rc, CLEAN_END_FILE): a hold is
    // how a stuck console or a monitor with no picture is left.
    property_set("sys.gammaos.power_hold", "1");
    prepareShutdown("shutdown");
}

void NanoMenu::pollInput() {
    // Asleep without a suspend (Linux; NanoPlatform.h heldDark): the home stops in its sleep loop, so
    // a button or a touch in a bag starts nothing, and nothing is drawn behind the dark screen. The
    // overlay, over a frozen game, drops its input below.
    const bool heldDark = nanoplat::get().power->heldDark();
    if (heldDark && !mOverlayMode && sDrmActive && !mInDrmSleep.load(std::memory_order_relaxed)) {
        ALOGI("NanoMenu: the session sleeps without a suspend -> waiting in the sleep loop");
        enterDrmSleep(/*alreadyAsleep=*/true);
        return;
    }
    menuFeedPoll();
    if (!mOverlayMode) promptPoll();   // Nano mode's pop-ups; the overlay polls in overlayPoll
    // An end that did not start here (Linux: the 7 s Power hold, an empty battery, a factory reset's
    // restart).
    if (!mOverlayMode && nanoplat::get().power->shutdownStarted())
        sayPowerGoes(nanoplat::get().power->shutdownRestarts());
    powerHoldTick();
    functionHomeTick();
    // Overlay launch transition: while a launch is pending (the overlay is held up
    // until the new app resumes), FREEZE the XMB - drain and ignore all input so the
    // user cannot keep navigating the menu while the app is starting (which looked
    // like the launch had not registered). The overlay dismisses onto the app once
    // it is ready (overlayPoll). Draining keeps stale presses from flushing later.
    // The boot screen covers a home that is already live: nothing may drive it unseen.
    // The power button still works there, on a home that handles it itself (it grabs the input): its
    // press ends the boot screen and is handled as usual, its release left queued for that.
    if ((mOverlayMode && (mOverlayLaunchPending || heldDark)) || mBootScreenActive) {
        const bool bootPower = mBootScreenActive && !mOverlayMode
                               && android::base::GetBoolProperty("persist.gammaos.nano.grab_input", false);
        bool powerPressed = false;
        struct input_event dev;
        for (int fd : mInputFds) {
            if (fd < 0) continue;
            while (read(fd, &dev, sizeof(dev)) == (ssize_t)sizeof(dev)) {
                ssReleaseTaken(dev);
                nanotrig::observe(fd, dev);
                if (bootPower && dev.type == EV_KEY && dev.code == KEY_POWER && dev.value == 1) {
                    powerPressed = true;
                    break;
                }
            }
        }
        property_set("sys.gammaos.nano.nav", "");   // swallow scripted nav too
        mMenuFeed.clear();
        mMenuFeedRuleCodes.clear();
        touchResync(-1, true);
        if (powerPressed) {
            ALOGI("bootscreen: power pressed, closing it");
            bootScreenClose();
            mKeyReplay.push_back({KEY_POWER, 1});
        }
        return;
    }
    // Home (non-overlay) launch fade-out: once the launching select has been
    // released (mLaunchFadeStart stamped in the wait-for-release handler below),
    // hold the hand-off to the app until the XMB has faded to black (render() draws
    // the ramp), then exit. Makes launching a game/app a smooth fade, not a cut.
    // The DSi theme plays a longer launch effect (tile lift + sparkle ring + a 44f white
    // wash) before handing off, so it holds the exit until the wash has fully covered the
    // screen (~47 frames); every other theme keeps the quick 260ms fade.
    urlLaunchTick();
    if (mLaunchFadeStart > 0 && !mUrlLaunchPending &&
        (int64_t)uptimeMillis() - mLaunchFadeStart >= launchFadeHoldMs() && !launchHeldByFinger()) {
        // DSi theme: persist the carousel nav path so the fresh return process comes back to
        // the exact launched card (once, right before we hand off).
        returnPlaceApply(true);   // a search hit: the menu first moves onto the launched game (item searchret)
        if (mNdsTheme && mPs3Xmb) ndsSaveReturnPath();
        if (mEsdeTheme || mEsdeSettingsMinima) esdeSaveReturnPath();   // the same for the ES-DE home's system and game
        // SF-composited home: the app start was deferred so its window could not cover the
        // effect (armAppLaunchTrigger); fire it now that the effect has completed.
        if (mLaunchTriggerDeferred) {
            mLaunchTriggerDeferred = false;
            commitLaunch(LaunchTuple().retroarch("1"));
        }
        fireHeldLaunchTrigger();   // review X1: a start still waiting for gammapad's answer goes now
        mExitRequested = true;
    }
    // A finished Wi-Fi connect attempt's outcome (a message, and for a refused key the re-prompt
    // below) is taken here, on the input thread. One atomic read a frame when nothing is new.
    wifiAttemptApply();
    returnPlaceTick();   // item searchret: one empty-string test a frame when nothing is pending
    // Deferred wrong-password re-prompt: wifiAttemptApply arms mWifiRepromptPending when a
    // just-tried key was rejected. Consume it here on the input thread so opening the password
    // OSK is main-thread-safe, and only while the user is still on the Wi-Fi screen with nothing
    // else in front.
    if (mWifiRepromptPending.load(std::memory_order_relaxed)
        && mMenuState == MENU_WIFI && !mOskActive && !mWifiManageActive) {
        mWifiRepromptPending.store(false, std::memory_order_relaxed);
        mWifiPendingSsid     = mWifiRepromptSsid;
        mWifiPendingSecurity = mWifiRepromptSecurity;
        char promptBuf[192];
        snprintf(promptBuf, sizeof(promptBuf), trDyn("Re-enter Wi-Fi password \"%s\""), mWifiRepromptSsid.c_str());
        std::string prompt = promptBuf;
        openOskForPassword(prompt, [this](const std::string& pw) {
            if (pw.empty()) return;
            addAndConnectWifi(mWifiPendingSsid, mWifiPendingSecurity, pw, true);
        });
        mOskPlaintext = true;   // show the key in the clear so a stray char is visible
    }
    // The power hold at the home (parity plan item 5): where the platform's power owner reports
    // it through takePowerHold (Linux's session, at PhoneWindowManager's 0.5 s; the firmware
    // never does, PhoneWindowManager sends the "powermenu" nav hook below instead), open Quick
    // Menu > Power, as that hook does. Not in overlay mode (overlayPoll toggles the Quick Menu
    // over a game, and opens this menu when the overlay is the home), not over a pop-up (dropped,
    // as scripted nav is), and not where the menu is not on screen (the setup wizard and the
    // boot screens have mPs3Xmb false). The button map at the home is replaced, as on Android.
    // The overlay's hold is overlayPoll's to take, so it is not taken here in overlay mode
    // (NanoPowerHold.h; Linux reads the count only when its key's serial moves).
    if (!mOverlayMode &&
        powerhold::homePowerMenu(nanoplat::get().power->takePowerHold(), mOverlayMode, mPromptUp, mPs3Xmb))
        openQuickPowerMenu();
    // Test navigation hook: `setprop sys.gammaos.nano.nav <action>` injects one
    // nav action (left/right/up/down/enter/back) then clears the prop. The
    // device analog of the web app's simulateInput, used for scripted on-device
    // 1:1 verification. No effect when the prop is empty (one cheap read/frame).
    {
        // The hook is empty for the entire life of a normal session. Reading the
        // property's serial (a cheap pointer-deref) and only doing the full read +
        // dispatch when it advances keeps this at ~one integer compare per frame
        // instead of a full name lookup. The serial bumps on every set (including
        // the self-clear below), so a real injection is never missed. We recapture
        // the serial after any dispatch+clear so the bookkeeping does not chase our
        // own write. The prop is created lazily on first set, so retry find while null.
        static const prop_info* sNavPi = nullptr;
        static uint32_t sNavSerial = 0;
        if (!sNavPi) sNavPi = __system_property_find("sys.gammaos.nano.nav");
        if (sNavPi && __system_property_serial(sNavPi) != sNavSerial) {
        char navbuf[PROPERTY_VALUE_MAX];
        // A Nano pop-up is answered by real presses only: scripted nav is dropped while one is up.
        if (mPromptUp) property_set("sys.gammaos.nano.nav", "");
        if (property_get("sys.gammaos.nano.nav", navbuf, "") > 0 && navbuf[0]) {
            mLastInputMs = android::uptimeMillis();   // scripted nav = activity
            if      (!strcmp(navbuf, "left"))  handleLeft();
            else if (!strcmp(navbuf, "right")) handleRight();
            else if (!strcmp(navbuf, "up"))    handleUp();
            else if (!strcmp(navbuf, "down"))  handleDown();
            // ES-DE options menu toggle (the Start button), scriptable for 1:1 verification.
            else if (!strcmp(navbuf, "menu")) {
                if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) esdeMenuClose();
                else if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) esdeMenuOpen();
            }
            else if (!strcmp(navbuf, "enter")) {
                handleSelect();
                // A scripted select has no key release, so stamp the launch effect here (as the
                // touch-tap path does) or a scripted launch never fades and never hands off.
                if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0)
                    mLaunchFadeStart = uptimeMillis();
            }
            else if (!strcmp(navbuf, "back"))  handleBack();
            // Turn File Transfer on (test hook: it is the same call the USB rows make).
            else if (!strcmp(navbuf, "mtp"))   setUsbMode("mtp");
            // Quick Menu > System Settings, the same call its row makes (test hook for the hand-off path).
            else if (!strcmp(navbuf, "settings")) launchAndroidSettings();
            // System Update > Update via Internet, the same call the chooser makes. With online updates
            // off (nano::kOnlineOtaEnabled) that opens the Storage Media flow, as every entry does.
            else if (!strcmp(navbuf, "ota_internet")) { if (!mOtaFlowActive) startOtaFlow(true); }
            // OSK scripting for 1:1 verification: `type:<text>` inserts each ASCII
            // character at the caret, `submit` commits the on-screen keyboard.
            else if (!strncmp(navbuf, "type:", 5)) {
                if (mOskActive) for (const char* p = navbuf + 5; *p; ++p) oskType(*p);
            }
            else if (!strcmp(navbuf, "submit")) { if (mOskActive) oskConfirm(); }
            // Now-Playing scripting for 1:1 verification: `tri` toggles the
            // control panel (physical Triangle/BTN_NORTH), `sq` cycles the
            // visualizer (physical Square/BTN_WEST). No effect off Now-Playing.
            else if (!strcmp(navbuf, "tri")) {
                if (mVidActive) { if (!mVidOpenInProgress.load(std::memory_order_relaxed) && !mVidGoToOpen && !mVidSceneOpen && !mVidResumeAsk) vidPanelToggle(); }
                else if (mMpActive) { if (mMpCpOpen) closeMpOpt(); else openMpOpt(); }
                else if (mPvActive) { if (mPvPanel) closePvPanel(); else openPvPanel(); }
                else if (mPs3Xmb) { if (mPs3OptActive) closeXmbOpt(); else openXmbOpt(); }
            }
            // Power submenu shortcut: PhoneWindowManager sets this on a power-HOLD when the
            // overlay / wallpaper home is visible (nano does not own the power key there), to open
            // the Quick Menu Power submenu - the grabbing DRM home calls openQuickPowerMenu()
            // directly from its own power path. Only meaningful when the menu is on screen.
            else if (!strcmp(navbuf, "powermenu")) {
                // PhoneWindowManager only fires this when the overlay/wallpaper home is on screen
                // with no foreground app, so the menu is guaranteed visible here.
                if (mPs3Xmb) openQuickPowerMenu();
            }
            else if (!strcmp(navbuf, "sq")) {
                if (mMpActive && !mOskActive) mpCycleVis();
                else if (mPs3Xmb && !mOskActive && !mPvActive && !mPs3OptActive && !mPs3DlgActive
                         && ps3TopScreenKind() == PHOTO_GRID) photoSortCycleY();   // Y: cycle Sort By on the grid
                else if (!mPvActive && mPs3Xmb && !mOskActive && mPs3Stack.empty()
                         && !mPs3OptActive && !mPs3DlgActive && mPhotoLoaded
                         && mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                         && mPs3Cats[mPs3CatIdx].name == "Photo") photoSortCycleY();  // Y: cycle Sort By on the column
                else if (mPs3Xmb && !mOskActive && mPs3Stack.empty() && !mPs3OptActive && !mPs3DlgActive
                         && !mVideoTest && mVideoLoaded && !mVideos.empty()
                         && mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                         && mPs3Cats[mPs3CatIdx].name == "Video") videoSortCycleY();   // Y: cycle Sort By on the Video column
                else if (mPs3Xmb && !mOskActive && mPs3Stack.empty() && !mMpActive && !mPs3OptActive && !mPs3DlgActive
                         && mMusicLoaded && !mMusicTracks.empty()
                         && mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                         && mPs3Cats[mPs3CatIdx].name == "Music") musicSortCycleY();    // Y: cycle Sort By on the Music column
                else if (mPs3Xmb && !mOskActive && mPs3Stack.empty() && !mPs3OptActive && !mPs3DlgActive
                         && mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                         && mPs3Cats[mPs3CatIdx].name == "Game") gameSortCycleY();       // Y: cycle the system tile order on the Game column
            }
            // Game Systems list scripting: l1/r1 reorder the selected system,
            // x toggles its enabled state (the physical L1/R1/X buttons do the
            // same; the nav hook only injects dpad/A/B so these widen it).
            else if (!strcmp(navbuf, "l1") || !strcmp(navbuf, "r1") || !strcmp(navbuf, "x")) {
                // The media viewer, Game Information and a manual take l1/r1 first, as they do the buttons.
                if (strcmp(navbuf, "x") && esdeOverlayKey(!strcmp(navbuf, "l1") ? BTN_TL : BTN_TR)) {
                    // theirs
                } else if (mPs3Xmb && ps3TopScreenKind() == GS_LIST && !mPs3Stack.empty()) {
                    auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                    if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_GS_SYSTEM_ROW) {
                        if (!strcmp(navbuf, "l1"))      gsReorderSystem(its[sel].a, -1);
                        else if (!strcmp(navbuf, "r1")) gsReorderSystem(its[sel].a, +1);
                        else                            gsToggleSystem(its[sel].a);
                    } else if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_GS_ESDE_ROW
                               && !strcmp(navbuf, "x")) {
                        gsToggleEsdePlatform(its[sel].a);
                    }
                }
                // Home Categories editor: same interaction as the Game Systems list
                // (l1/r1 reorder the selected category, x toggles Shown/Hidden).
                else if (mPs3Xmb && ps3TopScreenKind() == CAT_ORDER && !mPs3Stack.empty()) {
                    auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                    if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_CATORDER_ROW) {
                        if (!strcmp(navbuf, "l1"))      catOrderReorder(its[sel].a, -1);
                        else if (!strcmp(navbuf, "r1")) catOrderReorder(its[sel].a, +1);
                        else                            catOrderToggle(its[sel].a);
                    }
                }
                // Per-item show/hide editor: x toggles the focused item Shown/Hidden. No reorder
                // (static rows keep their source order), so l1/r1 are inert here.
                else if (mPs3Xmb && ps3TopScreenKind() == ITEM_HIDE && !mPs3Stack.empty()) {
                    auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                    if (!strcmp(navbuf, "x") && sel >= 0 && sel < (int)its.size()
                        && its[sel].kind == PS3_ITEMHIDE_ROW)
                        itemHideToggle(its[sel].payloadStr);
                }
                // ES-DE home: l1/r1 page its game list, as the buttons do (not the hidden XMB's column).
                else if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) {
                    if (!mEsdeMenuActive && !mEsdeMenuClosing && strcmp(navbuf, "x")) esdePage(!strcmp(navbuf, "l1") ? -1 : +1);
                }
                // DSi / Minima drilled game/media list: l1/r1 fast page-skip (bumper scrolling),
                // mirroring the physical L1/R1. x has no effect here.
                else if ((mNdsTheme || mMinimaTheme) && mPs3Xmb && !mNdsAtRoot
                         && !mPs3OptActive && !mPs3DlgActive && !mGSearchActive) {
                    if (!strcmp(navbuf, "l1"))      ndsBumperSkip(-1);
                    else if (!strcmp(navbuf, "r1")) ndsBumperSkip(+1);
                }
                // Pure PS3 XMB: l1/r1 nav-hook page-skip the focused column/submenu.
                else if (mPs3Xmb && ps3TopScreenKind() == 0 && !mPs3OptActive && !mPs3DlgActive && !mGSearchActive) {
                    if (!strcmp(navbuf, "l1"))      ps3XmbBumperSkip(-1);
                    else if (!strcmp(navbuf, "r1")) ps3XmbBumperSkip(+1);
                }
            }
            // Setup-wizard scripting for 1:1 verification: jump straight into the WiFi Internet
            // Connection wizard / the Manage Bluetooth wizard (bypasses deep menu navigation so the
            // DSi wizard reskin can be captured + tuned headlessly).
            else if (!strcmp(navbuf, "wizard")) { if (!mPs3WizActive) startNetWizard(); }
            else if (!strcmp(navbuf, "btwiz"))  { if (!mPs3WizActive) startBtWizard(0); }
            // Global search scripting: "search" opens the query keyboard (physical
            // Select); "search:<query>" runs the search directly (bypasses the OSK so
            // the categorized results overlay can be verified headlessly).
            else if (!strcmp(navbuf, "search")) { if (mPs3Xmb) gsearchOpen(); }
            else if (!strncmp(navbuf, "search:", 7)) { if (mPs3Xmb) { gsearchBuild(std::string(navbuf + 7)); mGSearchOnBar = mGSearchHome || mGSearchResults.empty(); } }
            // Video playback scripting: "vidplay:<substr>" opens the first library video whose
            // path contains <substr> directly in the player (bypasses column navigation so the
            // .ts/demuxer A/V path can be verified headlessly without resume-position drift).
            else if (!strncmp(navbuf, "vidplay:", 8)) {
                if (mPs3Xmb) {
                    videoEnsureLoaded();
                    std::string sub(navbuf + 8);
                    int found = -1;
                    for (size_t i = 0; i < mVideos.size(); i++)
                        if (mVideos[i].file.find(sub) != std::string::npos) { found = (int)i; break; }
                    if (found >= 0) {
                        std::vector<Ps3Item> one(1);
                        one[0].kind = PS3_VIDEO_FILE; one[0].a = found;
                        openVideoPlayer(one, 0);
                    }
                }
            }
            // Video Scene Search scripting: "vidscene" opens the chapter grid directly (bypasses the
            // control-panel grid nav), "vidchap:<n>" seeks to chapter n (0-based) so per-chapter preview
            // thumbnails can be populated + captured headlessly for 1:1 verification.
            else if (!strcmp(navbuf, "vidscene")) {
                if (mVidActive && !mVidSceneOpen && !mVidGoToOpen && !mVidOpenInProgress.load(std::memory_order_relaxed)) {
                    if (mVidCpOpen) vidPanelClose();
                    vidSceneOpen();
                }
            }
            else if (!strncmp(navbuf, "vidchap:", 8)) {
                if (mVidActive && !mVidOpenInProgress.load(std::memory_order_relaxed))
                    vidJumpToChapter(atoi(navbuf + 8));
            }
            // Live-stream scripting: "streamopen:<url>" opens an arbitrary IPTV/HLS URL directly
            // in the player (bypasses the channel-list navigation) so the live A/V pacing path
            // can be verified headlessly against a known live .ts/HLS stream.
            else if (!strncmp(navbuf, "streamopen:", 11)) {
                if (mPs3Xmb) {
                    videoEnsureLoaded();
                    std::vector<VidStreamRef> one(1);
                    one[0].url = std::string(navbuf + 11);
                    one[0].name = "Test Stream";
                    openIptvStream(one, 0);
                }
            }
            property_set("sys.gammaos.nano.nav", "");
        }
        // Recapture the serial AFTER the (possible) self-clear so the next frame is
        // a single integer compare and we do not re-fire on our own write.
        sNavSerial = __system_property_serial(sNavPi);
        }
    }
    // A Bluetooth headphone's or car's button, and what it is told of the player (NanoMenuMedia.cpp).
    if (mediaKeysTick()) mLastInputMs = mMediaKeyMs = android::uptimeMillis();   // AVRCP press counts as activity

    // Live controller Test / Calibration screens: keep redrawing so the analog
    // sticks/triggers animate, and exit on a ~1s Select hold (checked each frame
    // so it fires even when nothing else is moving).
    if (mGpTestActive || mGpCalibActive) {
        mDisplayDirty = true;
        if (mGpSelectDownMs && (long)android::uptimeMillis() - mGpSelectDownMs > 1000) {
            mGpTestActive = false; mGpCalibActive = false; mGpSelectDownMs = 0;
        } else if (mGpCalibActive) {
            gpCalibTick();
            // Slider steps also accept HAT0X (or the left stick) as left/right,
            // edge-latched so one flick = one step.
            if (mGpCalStep == 4 || mGpCalStep == 5) {
                float navX = gpAxisNorm(ABS_HAT0X);
                if (fabsf(navX) < 0.3f) navX = gpAxisNorm(ABS_X);
                if (fabsf(navX) < 0.4f) mGpCalNavLatch = 0;
                else if (mGpCalNavLatch == 0) { gpCalibNext(navX < 0 ? -1 : 1); mGpCalNavLatch = 1; }
            }
        }
    }

    // Colour picker: keep redrawing (live cursor), move the cursor from held input, and exit
    // (cancel) on a ~1s SELECT hold - the same hold-to-exit as the Test/Calibration screens.
    if (mCpActive) {
        mDisplayDirty = true;
        if (mGpSelectDownMs && (long)android::uptimeMillis() - mGpSelectDownMs > 1000) {
            mCpActive = false; mCpBinding = nullptr; mGpSelectDownMs = 0;
        } else {
            colorPickerTick();
        }
    }

    struct input_event ev;
    // The menu feed is one more device, read last. Only while it is open is the list copied to add
    // it; otherwise (always on the firmware) the devices are walked in place, as before the feed.
    std::vector<int> fdsWithFeed;
    if (mMenuFeedFd >= 0) {
        fdsWithFeed = mInputFds;
        fdsWithFeed.push_back(mMenuFeedFd);
    }
    const std::vector<int>& inputFds = mMenuFeedFd >= 0 ? fdsWithFeed : mInputFds;
    // stickRangesOf(stickFd), looked up at a device's first stick event of the pass, as menuFd below. It stays
    // good for the walk: only a sleep closes devices, and that ends the walk.
    nanoslots::StickRanges* stick = nullptr;
    int stickFd = -1;
    for (int fd : inputFds) {
        // fdMenuAllowed(fd) for this fd, looked up when its first event of the pass arrives: a device's
        // player does not change inside a pass, and the lookup (a std::map find) must not run per event
        // (touch and stick bursts), nor on a pass with no event (NM-6). -1 = not asked yet.
        int menuFd = -1;
        while (nextInputEvent(fd, ev)) {
            // padmerge56: menus and Thimsy's chords are player 1's (section 8.2). Slots 2..16
            // are dropped here, and raw gamepad nodes while a slot device is open; with no
            // slot (Controller Enable off) every controller drives the menus (Q18), but the
            // function button and the chords below are player 1's then too (fdHotkeys). Replayed
            // keys are player 1's own, put back by Nano itself.
            if (!mKeyReplaying) {
                if (menuFd < 0) menuFd = fdMenuAllowed(fd) ? 1 : 0;
                if (!menuFd) continue;
            }
            launchStartNote();   // before this event can change mLastInputTouch
            mCurrentInputFd = fd;   // which device this event came from (Control Center touch routing)
            if (!mKeyReplaying)     // a replayed key goes by the event that made it
                mLastEventStampMs = (int64_t)ev.input_event_sec * 1000 + ev.input_event_usec / 1000;
            if (!mKeyReplaying && fd == mMenuFeedFd && ev.type == nanoseam::kMenuSummonEvent) {
                menuSummon(ev.code, ev.value);
                continue;
            }
            // The kernel dropped this device's queue: the rest of the packet is incomplete, so it is
            // skipped through the next SYN_REPORT, as Android's InputReader does.
            if (!mKeyReplaying) {
                if (ev.type == EV_SYN && ev.code == SYN_DROPPED) {
                    inputEventsLost(fd);
                    mInputResync.insert(fd);
                    touchVizDropped(fd);   // the touch dots' partial report goes too (parity-13)
                    continue;
                }
                if (mInputResync.count(fd)) {
                    if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
                        mInputResync.erase(fd);
                        // A trigger let go in what the kernel dropped is not still held (nor pressed
                        // again on its next move): its state read from the device (NanoTriggerKeys.h).
                        nanotrig::resync(fd);
                        // The panel is read now, as Android's InputReader does: the packets after this
                        // one build on its slot and contacts.
                        auto rs = std::find(mTouchResyncFds.begin(), mTouchResyncFds.end(), fd);
                        if (rs != mTouchResyncFds.end()) { mTouchResyncFds.erase(rs); touchResync(fd, true); }
                        touchVizResync(fd);   // and the touch dots' (parity-13)
                    }
                    continue;
                }
            }
            // A physical keyboard's Caps Lock and Num Lock, whatever takes the key below.
            if (!mKeyReplaying && (ev.type == EV_LED || (ev.type == EV_KEY && nanokbd::isLockKey(ev.code))) && fdPlayer(fd) == 0)
                mKbdLocks.event(ev.type, ev.code, ev.value);
            // Any button edge counts as user activity for the idle frame-rate
            // timer. EV_KEY only fires on real state changes, so this cannot
            // be kept alive by analog-stick noise (sticks go through navPress
            // which is edge-triggered past the deadzone).
            if (ev.type == EV_KEY) mLastInputMs = android::uptimeMillis();
            if (!mKeyReplaying && ev.value != 0 && ((ev.type == EV_KEY && ev.value == 1)
                    || (ev.type == EV_ABS && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y))))
                mLastPressMs = android::uptimeMillis();
            // The key a close is logged with (an event, not a frame: two stores per press).
            if (!mKeyReplaying && ev.type == EV_KEY && ev.value == 1) {
                mLastKeyDownCode = ev.code;
                mLastKeyDownMs = mLastPressMs;
                // The pad pressed last (not a touch, a mouse, a keyboard, Power or Volume): the Button Map
                // opened from a menu row is drawn for it (wiibmap53).
                if (ev.code >= BTN_MISC && overlaypause::isPadEvent(ev.type, ev.code)) mLastKeyDownFd = fd;
            }
            // The Anbernic button's own state, for Anbernic + Volume (brightness). Its release can be
            // missed (inputEventsLost, the overlay raise and hide clear it).
            if (ev.type == EV_KEY && devkeys::isModifierCode(ev.code) && ev.value != 2
                && (mKeyReplaying || (ev.value == 0 && mAnbernicFd == fd) || fdHotkeys(fd))) {
                mAnbernicHeld = (ev.value != 0);
                mAnbernicFd = fd;
            }
            // GammaOS hardware rotation key: while the overlay/home owns input (over a running app
            // the framework drops it via drop_input, so PhoneWindowManager never sees the swivel
            // switch), handle the rotate key here too. Setting sys.gammaos.rotate.state drives BOTH
            // nano's own overlay render (overlayUpdateSurfaceSize reads it) and the app underneath
            // (DisplayRotation forces the angle from the same prop via its poll). Ignore key-repeat.
            // GammaOS PSP slide clock: when persist.gammaos.nano.pspclock is set, the
            // same swivel key (KEY_F12) drives the full-screen PSP clock instead of the
            // display rotation - down = open, up = close (momentary, like closing a PSP
            // Go). Handled before the rotate branch so the clock gate takes precedence.
            // Gate: respond to the slide with the clock when the pspclock overlay toggle is
            // on (it can run alongside a rotate action, so it is its own toggle) OR the
            // slide's own down-action is "clock" (the clock is the chosen slide behaviour,
            // e.g. a plain button with no panel rotation). Computed only for the slide key.
            // The physical slide/swivel/fold trigger is NOT the same event on every device, so it
            // is fully prop-configurable (event type + code + active value):
            //   persist.gammaos.rotate.key_type   evdev EV_* type: 1 = EV_KEY (default), 5 = EV_SW
            //   persist.gammaos.rotate.key_code   evdev code:      88 = KEY_F12 (default), 1 = SW_TABLET_MODE
            //   persist.gammaos.rotate.key_active ev.value meaning "engaged": 1 (default; set 0 for
            //                                     an inverted switch)
            // Most devices report the swivel as KEY_F12 (EV_KEY); some (e.g. the TrimUI) report a
            // switch, EV_SW SW_TABLET_MODE. The defaults match the KEY_F12 devices exactly.
            // slideVal: 1 = engaged (rotated / clock open), 0 = released. EV_KEY auto-repeat
            // (value 2) is not a state change and is ignored; an EV_SW switch has no repeat.
            // Asked for a key or a switch only: sticks and touch report hundreds of times a second.
            bool slideTrigger = false; int slideVal = 0;
            if ((ev.type == EV_KEY && ev.value != 2) || ev.type == EV_SW) {
                const int trigType = property_get_int32("persist.gammaos.rotate.key_type", EV_KEY);
                const int trigCode = property_get_int32("persist.gammaos.rotate.key_code", 88);
                const int trigActive = property_get_int32("persist.gammaos.rotate.key_active", 1);
                if (ev.type == trigType && ev.code == trigCode) {
                    slideTrigger = true;
                    slideVal = (ev.value == trigActive) ? 1 : 0;
                }
            }
            // Device filter: when persist.gammaos.rotate.dev_name names a specific
            // input device, only honour the slide from the fd whose EVIOCGNAME matches.
            // This lets a device with several event nodes reporting the same code/type
            // (e.g. a shared gpio-keys) pin the swivel to the intended one. Empty =
            // any device. Cheap: only queried on the frames the trigger actually fired.
            if (slideTrigger) {
                char devName[PROPERTY_VALUE_MAX] = {};
                property_get("persist.gammaos.rotate.dev_name", devName, "");
                if (devName[0]) {
                    char nm[256] = {0};
                    if (ioctl(fd, EVIOCGNAME(sizeof(nm) - 1), nm) < 0 || strcmp(nm, devName) != 0)
                        slideTrigger = false;
                }
            }
            bool pspClockSlide = false;
            if (slideTrigger) {
                pspClockSlide = property_get_bool("persist.gammaos.nano.pspclock", false);
                if (!pspClockSlide && property_get_bool("persist.gammaos.rotate.enabled", false)) {
                    char da[PROPERTY_VALUE_MAX] = {};
                    property_get("persist.gammaos.rotate.down_action", da, "rotate");
                    pspClockSlide = slideActionHas(da, "clock");
                }
            }
            if (pspClockSlide) {
                // Re-roll the entrance-avalanche seed on each fresh open (false->true)
                // so the burst/icon stream differs per swivel, like the web's per-run
                // hashIconRnd. Only on the down transition, not key-repeat/close.
                if (slideVal == 1 && !mPspClockOn) mPspIconSeed += 17;
                if (slideVal == 1) esdeOverlayCloseAll();   // it would hide the clock
                mPspClockOn = (slideVal == 1);
                // DSi/Minima have no XMB category rail or wave that legitimately sits behind the
                // clock, so the slide clock is ALWAYS a standalone overlay there. This evdev
                // handler runs for the home / wallpaper mode (nano is the live surface, not parked
                // behind an app); without tagging standalone, renderPs3Xmb would run the full XMB
                // entrance (the category icons fade in and the wave composites) to show the clock -
                // i.e. it "switches to the XMB menu" instead of dropping the clock cleanly over the
                // dimmed home wallpaper. Tag standalone on open so the XMB chrome is suppressed;
                // drawPspClock's teardown clears it at reveal 0. The over-app summon already tags
                // standalone via overlayShow, and pure XMB (both theme flags false) keeps its own
                // chrome/wave as the real home behind the clock.
                if (slideVal == 1 && (mNdsTheme || mMinimaTheme)) mPspClockStandalone = true;
                // Ambient-glyph brighten/speed surge just after a toggle (web
                // index.html:16476 sets this on togglePspClock). 1.0 on open, 0.6 on close.
                mPspGlyphBurst = mPspClockOn ? 1.0f : 0.6f;
                // If hardware rotation is ALSO enabled, the swivel must STILL rotate:
                // nano is the only latch-free writer of sys.gammaos.rotate.state while an
                // app/overlay is up (the framework drops F12 in InputDispatcher when the
                // app has focus, so the framework writer stops and rotation gets stuck -
                // user bug #7). Drive the prop here before swallowing so a device with
                // BOTH the PSP clock and the rotate feature keeps rotating in every mode.
                if (property_get_bool("persist.gammaos.rotate.enabled", false)) {
                    char act[PROPERTY_VALUE_MAX] = {};
                    property_get(slideVal ? "persist.gammaos.rotate.down_action"
                                          : "persist.gammaos.rotate.up_action",
                                 act, slideVal ? "rotate" : "natural");
                    if (slideActionHas(act, "rotate"))       property_set("sys.gammaos.rotate.state", "1");
                    else if (slideActionHas(act, "natural")) property_set("sys.gammaos.rotate.state", "0");
                }
                continue;   // swallow so the switch never navigates the menu
            }
            if (slideTrigger
                && property_get_bool("persist.gammaos.rotate.enabled", false)) {
                char act[PROPERTY_VALUE_MAX] = {};
                property_get(slideVal ? "persist.gammaos.rotate.down_action"
                                      : "persist.gammaos.rotate.up_action",
                             act, slideVal ? "rotate" : "natural");
                if (!strcmp(act, "rotate"))       property_set("sys.gammaos.rotate.state", "1");
                else if (!strcmp(act, "natural")) property_set("sys.gammaos.rotate.state", "0");
                // screenoff/wake/launch/none are framework-side; nano only drives rotation here.
                continue;   // swallow so the switch never navigates the menu
            }
            // The touchscreen's own events pass the captures below: their hints take touch.
            const bool touchEv = (ev.type == EV_KEY && ev.code == BTN_TOUCH) ||
                                 (ev.type == EV_ABS && ev.code >= ABS_MT_SLOT && ev.code <= ABS_MT_TOOL_Y);
            // A controller button or d-pad press: the keyboard it opens is the controller one.
            if (!mKeyReplayTouch && ((ev.type == EV_KEY && ev.value == 1 && ev.code >= BTN_MISC
                 && !(ev.code >= BTN_MOUSE && ev.code < BTN_JOYSTICK) && !(ev.code >= BTN_DIGI && ev.code < BTN_WHEEL))
                || (ev.type == EV_ABS && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y) && ev.value != 0)))
                mLastInputTouch = false;
            // Any key press but a touch or a click: a touch press still waiting would act on what the
            // key changed.
            if (!mKeyReplayTouch && ev.type == EV_KEY && ev.value == 1 && ev.code != BTN_TOUCH
                && !(ev.code >= BTN_MOUSE && ev.code < BTN_JOYSTICK) && !(ev.code >= BTN_DIGI && ev.code < BTN_WHEEL))
                mTouchPressAct = nullptr;
            // Test / Calibration screen: mirror every raw button/axis into the
            // live-state maps for the visualisation and swallow it so it does not
            // navigate the menu behind. gpScreenHandleKey drives the hold-to-exit.
            // Custom button-action capture: latch the first press to bind a
            // mapping. Same raw-evdev interception as the Test/Calib screens.
            if (mGpCaptureActive && !mPromptUp && !touchEv &&
                (ev.type == EV_KEY || ev.type == EV_ABS)) {
                ssReleaseTaken(ev);
                gpCaptureEvent(fd, ev.type, ev.code, ev.value);
                // Stored in gammapad's code space (nanoabxy::ruleCode: the virtual pad's own code on
                // Android, unchanged; a thimsy-padd device's turned into it). The menu feed's keys were
                // read by their print already (readTap), so a key from it is stored by the code the feed
                // gave beside it, the key as padd sent it (round 2's I1): what a capture at the home
                // reads from Thimsy Gamepad, and what padd looks the rule up by.
                if (ev.type == EV_KEY) {
                    int rule;
                    if (fd != mMenuFeedFd) rule = nanoabxy::ruleCode(fd, ev.code);
                    else if (mMenuFeedRuleCode >= 0) rule = mMenuFeedRuleCode;
                    else rule = nanoabxy::ruleFromStandard(ev.code);   // a replayed key
                    gpCaptureHandleKey(rule, ev.value);
                }
                continue;
            }
            // The feed's buttons were read by each pad's print already (LinuxInputPolicy::readTap).
            if (!mKeyReplaying && fd != mMenuFeedFd) nanoabxy::unswap(fd, ev);   // the capture above records the raw code
            // A chord's button let go: the chord acts now, below what takes every key (a pop-up that came up
            // meanwhile takes this release and nothing runs). Pressed again, an old wait is over.
            int chordLetGo = hkcombo::kNoHotkey;
            if (!mKeyReplaying && ev.type == EV_KEY && !mChordWaits.empty()) {
                if (ev.value == 0) chordLetGo = mChordWaits.letGo(fd, ev.code);
                else if (ev.value == 1) mChordWaits.drop(fd, ev.code);
            }
            // Controller Enable off: another player's function button opens and closes nothing (fdHotkeys).
            // The test screens show it like any button.
            if (!mKeyReplaying && ev.type == EV_KEY
                && (ev.code == KEY_F10 || ev.code == BTN_MODE || devkeys::isFunctionCode(ev.code))
                && !mGpTestActive && !mGpCalibActive && !fdHotkeys(fd)) continue;
            // A Nano pop-up takes every key while it is up, power and volume aside, and the releases of
            // the presses it took (NanoMenuPrompt.cpp). The device's function and Back buttons read as
            // KEY_F10 and KEY_BACK, as below.
            // Not the pad under a touch-only pop-up on the second screen (Dual Screen over a game): the game
            // has the pad, and the pad gate below drops it for Nano.
            // A press with the Anbernic button held is a chord and still the pop-up's to swallow; another
            // player's then is still the game's (fdHotkeys).
            if (!touchEv && (mPromptUp || !mPromptSwallowUp.empty()) &&
                !(mDualTouchOnly && !mKeyReplayTouch && overlaypause::isPadEvent(ev.type, ev.code)
                  && !(mAnbernicHeld && fdHotkeys(fd)))) {
                int pc = ev.code;
                if (ev.type == EV_KEY && pc != KEY_F10 && devkeys::isFunctionCode(pc)) pc = KEY_F10;
                else if (ev.type == EV_KEY && pc != KEY_BACK && devkeys::current().isBack(pc)) pc = KEY_BACK;
                if (promptKey(ev.type, pc, ev.value)) continue;
            }
            // A dock notice at the home takes every key while it shows, power and volume aside, and the
            // releases of the presses it took (NanoMenuMtp.cpp): Cross, Circle or Back closes it.
            if (!touchEv && (dockNoticeShowing() || !mDockNoticeSwallowUp.empty())) {
                int dc = ev.code;
                if (ev.type == EV_KEY && dc != KEY_BACK && devkeys::current().isBack(dc)) dc = KEY_BACK;
                if (dockNoticeKey(ev.type, dc, ev.value)) continue;
            }
            if ((mGpTestActive || mGpCalibActive) && !touchEv &&
                (ev.type == EV_KEY || ev.type == EV_ABS)) {
                ssReleaseTaken(ev);
                gpCaptureEvent(fd, ev.type, ev.code, ev.value);
                if (ev.type == EV_KEY) gpScreenHandleKey(ev.code, ev.value);
                continue;
            }
            // Colour picker: mirror raw button/axis into the live-state maps (colorPickerTick
            // reads them for smooth hue/brightness movement) and consume the event so it does
            // not navigate the menu behind. Press edges (confirm/cancel/sat) go to handleKey.
            if (mCpActive && !touchEv && (ev.type == EV_KEY || ev.type == EV_ABS)) {
                ssReleaseTaken(ev);
                gpCaptureEvent(fd, ev.type, ev.code, ev.value);
                if (ev.type == EV_KEY) colorPickerHandleKey(ev.code, ev.value);
                continue;
            }
            // From here on the device's function button reads as KEY_F10 and its Back button as
            // KEY_BACK, whatever codes they send (the pickers above record the raw code).
            const bool homeFnKey = ev.type == EV_KEY && devkeys::isHomeFunctionCode(ev.code);
            if (ev.type == EV_KEY && ev.code != KEY_F10 && devkeys::isFunctionCode(ev.code)) ev.code = KEY_F10;
            else if (ev.type == EV_KEY && ev.code != KEY_BACK && devkeys::current().isBack(ev.code)) ev.code = KEY_BACK;
            if (chordLetGo != hkcombo::kNoHotkey) {
                menuChordRun(chordLetGo, fd);
                continue;
            }
            // The button map takes every key while it is up, power and volume aside (NanoMenuButtonMap.cpp).
            if (mBmap && bmapKey(fd, ev.type, ev.code, ev.value)) continue;
            if (!mKeyReplaying) {
                if (ev.type == EV_KEY && ev.code == KEY_BACK) {
                    if (backKey(ev.value)) continue;
                } else if (mBackHeld && ev.value != 0
                           && ((ev.type == EV_KEY && ev.value == 1)
                               || (ev.type == EV_ABS && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y)))
                           && (mBackFd == fd || fdHotkeys(fd))) {
                    mBackUsed = true;
                }
            }
            const int pairIdx = ev.type == EV_KEY ? hkcombo::indexOfLinux(ev.code) : -1;
            // Another player's button (Controller Enable off, fdHotkeys) makes no chord and ends none of
            // player 1's: it goes on as a plain key of the menu. Asked for a button only while it matters.
            const bool chordKey = mKeyReplaying || !(mAnbernicHeld || mAnbernicArmed || pairIdx >= 0 || pairAnyHeld())
                || !(ev.type == EV_KEY || (ev.type == EV_ABS && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y)))
                || fdHotkeys(fd);
            // Anbernic + the Switch Screen Button (the top button) in dual screen mode (screenSwap);
            // over an app PhoneWindowManager reads it (screenSwapPoll).
            if (chordKey && !mKeyReplaying && mAnbernicHeld && ev.type == EV_KEY && ev.value == 1 && (!mOverlayMode || mOverlayShown)
                && anbernicPhysicallyDown() && screenChordKey(fd, ev.code)) {
                mAnbernicArmed = false;
                mChordWaits.add({ev.code, fd, hkcombo::kSwitchScreen, -1});
                continue;
            }
            // Anbernic + the Button Map Button (the bottom button) opens the button map.
            if (chordKey && !mKeyReplaying && mAnbernicHeld && ev.type == EV_KEY && ev.value == 1 && anbernicPhysicallyDown()
                && bmapChordKey(fd, ev.code, ev.value)) {
                mAnbernicArmed = false;
                continue;
            }
            // Anbernic + Select turns the display shader on or off (the selected shader is kept), and
            // Anbernic + Start opens or closes the Applications view, each as Select or Start is let go
            // (menuChordRun). The Quick Menu does not open on the Anbernic button's release.
            if (chordKey && !mKeyReplaying && mAnbernicHeld && ev.type == EV_KEY && ev.value != 0
                && (ev.code == BTN_SELECT || ev.code == BTN_START)
                && anbernicPhysicallyDown()) {
                mAnbernicArmed = false;
                if (ev.value == 1)
                    mChordWaits.add({ev.code, fd, ev.code == BTN_SELECT ? hkcombo::kShader : hkcombo::kApplications, -1});
                continue;
            }
            // A button pressed while the Anbernic button is held makes it a chord: the Quick Menu does
            // not open on its release, and the chord's button does nothing here. A Volume key still
            // goes on, as Anbernic + Volume (brightness).
            if (chordKey && mAnbernicArmed && ev.value != 0 && ev.type == EV_KEY
                && (ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN)) {
                mAnbernicArmed = false;
            } else if (chordKey && mAnbernicArmed && ev.value != 0
                && ((ev.type == EV_KEY && ev.code != KEY_F10 && ev.code != BTN_MODE && ev.code != BTN_TOUCH
                     && ev.code != KEY_POWER)
                    || (ev.type == EV_ABS && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y)))) {
                mAnbernicArmed = false;
                continue;
            }
            // Start + Select (or the hotkey combo) + the Button Map Button opens it too, in the menus
            // only (bmapChordKey). Not with a Button Map Button that is one of the pair's own.
            if (pairIdx >= 0 && !mKeyReplaying) pairsRefresh();
            if (chordKey && !mKeyReplaying && ev.type == EV_KEY && ev.value == 1) {
                bool pairDown = false;
                for (const auto& p : mPairs)
                    pairDown = pairDown || (p.a >= 0 && !p.has(pairIdx) && mPairHeld[p.a] && mPairHeld[p.b]);
                if (pairDown && bmapChordKey(fd, ev.code, ev.value)) {
                    pairMarkUsed(pairIdx);
                    continue;
                }
            }
            // Not under a touch-only menu (Dual Screen over a game): Start, Select and the hotkey combo are
            // the game's there, which has them (no drop_input); taken here they would also close Nano's menu.
            if (!mKeyReplaying && !mDualTouchOnly) {
                if (pairIdx >= 0 && (chordKey ? pairLive(pairIdx) || mPairHeld[pairIdx]
                                              : mPairHeld[pairIdx] && mPairFd[pairIdx] == fd)) {
                    if (pairButtonKey(ev.code, ev.value)) continue;
                } else if (chordKey && pairAnyHeld() && ev.value != 0
                           && ((ev.type == EV_KEY && ev.value == 1)
                               || (ev.type == EV_ABS && (ev.code == ABS_HAT0X || ev.code == ABS_HAT0Y)))) {
                    pairMarkUsed(-1);
                }
            }
            // A touch-only menu over a game in Dual Screen (dualfocus48, D1): the pad belongs to the game,
            // which has it (no drop_input), so Nano does not act on it for the menu. Past the chords above, so
            // the Anbernic and Home function button and its chords, Back, Power and Volume, the touchscreen
            // and a mouse still work: the Quick Menu stays reachable by the button and by touch (R1); Start +
            // Select are the game's here (review 49: the pair handling above is skipped). Keys
            // Nano's own touch zones replay (mKeyReplayTouch) are not the pad; a pad press held back for a chord and
            // replayed is.
            if (mDualTouchOnly && !mKeyReplayTouch && !touchEv && overlaypause::isPadEvent(ev.type, ev.code))
                continue;
            // Touchscreen -> OSK. Read straight from the shared evdev stream:
            // BTN_TOUCH gates finger down/up, ABS_MT_POSITION_X/Y carry the
            // position (digitizer range read lazily via EVIOCGABS), and
            // SYN_REPORT flushes one frame to the OSK hit-test. Only acts while
            // the OSK is up, so the touchscreen stays ignored elsewhere as before.
            if (touchEv) {
                // The vendor joypad driver's "virtual_gamepad" is a touchscreen of its own (it turns
                // buttons into screen taps for games); only real touchscreens drive Nano's touch state.
                auto tn = mInputFdNames.find(fd);
                if (tn != mInputFdNames.end() && tn->second == "virtual_gamepad") continue;
                if (mTouchInputOff < 0)
                    mTouchInputOff = android::base::GetBoolProperty("persist.gammaos.nano.touch_input", true) ? 0 : 1;
                if (mTouchInputOff) continue;   // Touch Input off: drop the touchscreen (a mouse still clicks)
                // With a monitor as the main screen the touchscreen is the panel's. Nano takes its touch
                // when the UI is on it, or when Nano's own pass draws touch zones on it (the ES-DE game
                // list beside the monitor's system view). Otherwise the panel is off, or its own app
                // takes the touch itself (sys.gammaos.nano.touch_display). mainscr: this used to drop
                // every touch whenever the UI was not on the panel, the game list included.
                if (touchRouteNow() == nanodisplay::TouchRoute::kIgnore) {
                    if (!mPanelApp.empty() && ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 1)
                        mLastInputMs = android::uptimeMillis();
                    // Once a second at most: the panel draws Nano's own screen but its touch is dropped.
                    const int64_t nowMs = android::uptimeMillis();
                    if (ev.type == EV_KEY && ev.code == BTN_TOUCH && ev.value == 1 && mPanelApp.empty() &&
                        mDualPanel && nowMs - mTouchIgnoreLogMs >= 1000) {
                        mTouchIgnoreLogMs = nowMs;
                        ALOGI("touch: ignored on the panel (monitor main, UI not on the panel, zones live=%d)",
                              mPanelZonesLive ? 1 : 0);
                    }
                    mTouchRouted = false;   // its contacts are read afresh when touch is taken again
                    continue;
                }
                if (!mTouchRouted) {   // touch was ignored until now: a contact down meanwhile is read from the device
                    mTouchRouted = true;
                    touchResync(-1);
                }
                if (!touchPanel(fd).direct) continue;   // a pad's touchpad
                touchVizEvent(fd, ev.type, ev.code, ev.value);   // Show Touches / Pointer Location (parity-13)
                mTouchLastEvMs = mLastInputMs = android::uptimeMillis();   // a drag keeps the full frame rate
            }
            if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                // mTouchDown follows the gesture's panel (touchPanelsMirror, at the SYN_REPORT).
                TouchPanel& p = touchPanel(fd);
                p.btn = (ev.value != 0);
                if (!p.btn && !p.mt) std::fill(p.id, p.id + kTouchSlots, -1);   // a slotless panel: all up
                if (ev.value) mLastInputTouch = true;
                mTouchFromPointer = false;   // a real finger now owns the touch, not the mouse
                continue;
            }
            // Multi-touch slot select (Type-B). The first kTouchSlots slots are tracked (the pinch and
            // the multi-finger taps); the primary (slot 0) drives the single-finger path.
            if (ev.type == EV_ABS && ev.code == ABS_MT_SLOT) {
                touchPanel(fd).slot = ev.value;
                continue;
            }
            if (ev.type == EV_ABS && ev.code == ABS_MT_TRACKING_ID) {
                TouchPanel& p = touchPanel(fd);
                if (p.mt && p.slot >= 0 && p.slot < kTouchSlots) p.id[p.slot] = ev.value;   // slotless: BTN_TOUCH only
                mTouchFromPointer = false;   // a real digitizer contact now owns the touch
                continue;
            }
            if (ev.type == EV_ABS && ev.code == ABS_MT_POSITION_X) {
                TouchPanel& p = touchPanel(fd);
                if (p.slot >= 0 && p.slot < kTouchSlots) p.sx[p.slot] = ev.value;   // slot 0: the primary finger (mirrored)
                mTouchFromPointer = false;                    // a real finger now owns the touch
                continue;
            }
            if (ev.type == EV_ABS && ev.code == ABS_MT_POSITION_Y) {
                TouchPanel& p = touchPanel(fd);
                if (p.slot >= 0 && p.slot < kTouchSlots) p.sy[p.slot] = ev.value;
                continue;
            }
            // Mouse pointer: accumulate relative motion into a logical-pixel cursor, route the
            // wheel to list scrolling, and turn clicks into taps through the existing touch
            // hit-test. nano already opens+grabs any plugged-in mouse, so these events already
            // arrive here; without this they fall through unhandled. Standard relative mice use
            // EV_REL (an absolute pointer's ABS_X/Y do nothing: it is no stick, nanoabxy::isStickFd).
            // A touch-only pop-up, toast or clock that came by itself over a game (Dual Screen): the mouse
            // stays the game's (sys.gammaos.nano.mouse_hold 0, panelTouchSync), so Nano does not read it
            // too; a click would otherwise answer the pop-up and click the game (review51).
            // Nor while a touch-only menu is off the second screen over a swap (review52b): nothing of it shows.
            if (mOverlayMode && mDualTouchOnly && (!overlaypause::raiseTakesMouse(mRaiseKind) || touchOnlySecondPending()) &&
                (ev.type == EV_REL ||
                 (ev.type == EV_KEY && (ev.code == BTN_LEFT || ev.code == BTN_RIGHT || ev.code == BTN_MIDDLE))))
                continue;
            if (ev.type == EV_REL) {
                if (ev.code == REL_X || ev.code == REL_Y) {
                    if (ev.code == REL_X) mCursorX += (float)ev.value;
                    else                  mCursorY += (float)ev.value;
                    if (mCursorX < 0) mCursorX = 0; else if (mCursorX > mWidth)  mCursorX = mWidth;
                    if (mCursorY < 0) mCursorY = 0; else if (mCursorY > mHeight) mCursorY = mHeight;
                    mCursorVisible = true;
                    mLastPointerMs = mLastInputMs = android::uptimeMillis();
                    continue;
                }
                if (ev.code == REL_WHEEL && ev.value != 0) {
                    // One list step per detent, driven directly so a concurrently held d-pad
                    // direction's auto-repeat is not disturbed. Respect the PSP-clock input block.
                    // The touch keyboard has nothing to scroll (a step would swap in the controller one).
                    if (!(mPspClockOn || mPspClockReveal > 0.0f) && !(mOskActive && mOsk.touch) && !dockNoticeShowing()) {
                        if (ev.value > 0) handleUp(); else handleDown();
                    }
                    mCursorVisible = true;
                    mLastPointerMs = mLastInputMs = android::uptimeMillis();
                    continue;
                }
                continue;   // ignore other relative axes (REL_HWHEEL etc.)
            }
            // Mouse buttons: left = a tap at the cursor (routed via touchMapRaw's pointer
            // override on the next SYN_REPORT, so every per-screen tap hit-tester works), right
            // = back, middle = the option menu. Caught before the gamepad/nav switches so the
            // 0x110-0x112 codes are never misread as gamepad buttons.
            if (ev.type == EV_KEY &&
                (ev.code == BTN_LEFT || ev.code == BTN_RIGHT || ev.code == BTN_MIDDLE)) {
                mCursorVisible = true;
                mLastPointerMs = android::uptimeMillis();
                if (ev.code == BTN_LEFT) {
                    if (ev.value) mLastInputTouch = true;
                    // The setup wizard is button-driven (no touch handler), so a click there must
                    // not fall through to the hidden XMB home behind it.
                    if (!mSetupWizardActive) {
                        mTouchFromPointer = true;       // touchMapRaw hands back (mCursorX,mCursorY)
                        mTouchDown = (ev.value != 0);   // the following SYN_REPORT flushes the tap
                        mPointerFd = fd;
                    }
                } else if (ev.value == 1) {
                    if (ev.code == BTN_RIGHT) {
                        // Not to a menu under the slide clock, as the Back key below.
                        if (mSetupWizardActive) handleSetupBack();
                        else if (mPspClockRaisedOverlay || !(mPspClockOn || mPspClockReveal > 0.0f)) handleBack();
                    } else if (mPs3Xmb && !mOskActive && !mSetupWizardActive && !mBiosDlgActive
                               && !mEsdeViewerActive && !mEsdeInfoActive && !bmapActive()
                               && !(mPspClockOn || mPspClockReveal > 0.0f)) {
                        openXmbOpt();   // middle = options
                    }
                }
                continue;
            }
            if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
                // The raw-touch panel corrections (swap/flipX/flipY) are shared by the
                // OSK and the XMB touch navigation, so read them once regardless of
                // which is up - otherwise XMB touch before the OSK is ever opened would
                // run with uncorrected axes on DRM-rotated/flipped panels.
                touchTuneLoad();
                // Dual-screen SetupWizard: the bottom panel (the only touch digitizer on the RG DS) is
                // fully released and drawn black while setup runs; the entire wizard - net wizard, OSK/IME,
                // pickers - renders on the PRIMARY panel and is button/D-pad driven. Swallow all touch here
                // so a blind tap on the blank bottom panel cannot fire a phantom key/row press into that
                // now-hidden UI. Single-screen setup is unaffected (hasSecondaryDisplay()==false, its
                // on-panel OSK keeps touch).
                if (mSetupWizardActive && hasSecondaryDisplay()) {
                    continue;
                }
                // A gesture a second finger joined goes to no handler (the photo viewer's pinch aside).
                // A fresh press drops a deferred DSi press left from an earlier gesture (once the panel
                // state for this report is in mTouchDown).
                touchPanelsMirror();
                touchVizFeed(fd);   // Show Touches / Pointer Location: the report (parity-13)
                if (mTouchDown && !mTouchWasDown && !mTouchFromPointer) {
                    nanoplat::InputPolicy* const policy = nanoplat::get().input.get();
                    float atX = 0.0f, atY = 0.0f;
                    if (policy->wantsTouchPress() && touchMapRaw(mTouchRawX, mTouchRawY, atX, atY))
                        policy->touchPressed(mTouchRawX, mTouchRawY, atX, atY);
                }
                if (mTouchDown && !mTouchWasDown) mNdsDragMode = 0;
                if (mPromptUp) promptTouchFrame();   // a Nano pop-up takes the touch
                else if (dockNoticeShowing()) dockNoticeTouchFrame();   // so does a dock notice: a tap closes it
                else if (multiTouchFrame()) {
                    // The photo viewer's pinch, where its branch below would get the touch.
                    const bool pvTop = mPvActive && !controlCenterActive() && !(mPspClockOn || mPspClockReveal > 0.0f)
                                       && !mOskActive && !mBiosDlgActive && !mPdfActive
                                       && !((mEsdeViewerActive || mEsdeInfoActive) && !mVidActive);
                    if (mTouchMulti && pvTop && mTouchDown && (touchContacts() >= 2 || mPvPinchActive)) pvTouchGesture();
                }
                // A launch under way: no touch handler acts (a finger resting through a key launch, or
                // the lift after a touch launch).
                else if (!mOverlayMode && (mWaitForRelease || mLaunchFadeStart != 0))
                                     mTouchWasDown = mTouchDown;
                // Bottom-screen Control Center (over a single-screen app): the CC owns touch on the
                // BOTTOM digitizer (tiles / sliders / wake-from-sleep). ccTouchFrame self-gates on the
                // bottom device fd, so top-panel touches fall through (harmless; the app is isolated).
                // The button map: drag, fling and swipe move it, a tap outside it closes it.
                // Not while its edit mode's keyboard is up (wiibmap53): the keyboard takes the touch below.
                else if (bmapActive() && !bmapEditKeyboardOpen()) bmapTouchFrame();
                else if (controlCenterActive())
                                     ccTouchFrame();
                // PSP clock up: its zones (a full-screen block + swipe up to dismiss) take the touch so the
                // XMB/menu behind cannot be driven (input block, #2); the clock follows the dragging finger.
                else if (mPspClockOn || mPspClockReveal > 0.0f)
                                     { pspClockTouchDrag(); touchZonesFrame(); }
                // The keyboard on the secondary (bottom) panel keeps its own hit-test; on the primary its
                // keys are zones.
                else if (mOskActive) {
                    if (mOskOnSecondary) oskTouchFrame(); else touchZonesFrame();
                    // The first of two thumbs lifted: the other, still down, presses its key now.
                    if (mOskActive && !mOsk.closing && touchLeadNext()) {
                        if (mOskOnSecondary) oskTouchFrame(); else touchZonesFrame();
                    }
                }
                // The Game Settings BIOS dialog: its zones (on the RG DS it is on the top panel, button-driven).
                else if (mBiosDlgActive) { if (!hasSecondaryDisplay()) touchZonesFrame(); }
                else if (mPdfActive) { pdfTouchPan(); touchZonesFrame(); }   // a game's manual: drag pans, the rest are zones
                else if ((mEsdeViewerActive || mEsdeInfoActive) && !mVidActive)   // ES-DE media viewer / information
                                     touchZonesFrame();
                else if (mPvActive)  { if (!pvTouchGesture()) touchZonesFrame(); }   // photo viewer: pinch / pan / drag, then zones
                else if (mVidActive) touchZonesFrame();   // video player
                else if (mMpActive)  touchZonesFrame();   // music Now Playing
                // Standalone Wi-Fi screen (Settings > Network): its list and manage dialog register
                // touch zones. Must sit before the DSi carousel branches (ndsInModal does not cover MENU_WIFI).
                else if (mMenuState == MENU_WIFI && !mSetupWizardActive && !mPs3WizActive)
                                     touchZonesFrame();
                // DSi theme: its screens register touch zones on the primary panel. On a dual-screen
                // device (RG DS) they draw on the bottom panel, a secondary display, whose touch stays
                // on the DSi hit-testers.
                // DSi theme WiFi/Bluetooth setup wizard. Gated on mPs3WizActive (NOT mPs3Xmb) so it
                // also works in the first-run setup flow.
                else if (mNdsTheme && mPs3WizActive)
                                     { if (hasSecondaryDisplay()) ndsWizTouch(); else touchZonesFrame(); }
                // Minima theme WiFi/Bluetooth setup wizard: its painter registers touch zones. Must precede
                // the generic Minima branches below (the OSK touch branch runs earlier, for WK_TEXT).
                else if (mMinimaTheme && mPs3WizActive)
                                     touchZonesFrame();
                // DSi theme global search results (query OSK closed).
                else if (mNdsTheme && mPs3Xmb && mGSearchActive)
                                     { if (hasSecondaryDisplay()) gsearchTouch(); else touchZonesFrame(); }
                // DSi theme modals: the Triangle option menu + list/slider choosers are the DSi
                // settings-options list; confirm dialogs are the DSi message box.
                else if (mNdsTheme && mPs3Xmb && mPs3OptActive)
                                     { if (hasSecondaryDisplay()) ndsSidePanelTouch(); else touchZonesFrame(); }
                else if (mNdsTheme && mPs3Xmb && mPs3DlgActive)
                                     { if (!hasSecondaryDisplay()) touchZonesFrame();
                                       else if (ndsDlgIsSidePanel()) ndsSidePanelTouch(); else ndsDialogTouch(); }
                else if (mNdsTheme && mPs3Xmb && (mPs3TzActive || mPs3LangActive))   // Time Zone / System Language picker
                                     { if (hasSecondaryDisplay()) ndsPickerTouch(); else touchZonesFrame(); }
                else if (mNdsTheme && mPs3Xmb && !ndsInModal())
                                     { if (!hasSecondaryDisplay()) touchZonesFrame();
                                       else if (ndsCurLevelIsList()) ndsSubmenuTouch();   // settings screens: DSi list
                                       else                          ndsTouchFrame(); }   // app/game levels: stacked carousel
                // Minima theme (mMinimaTheme, also mPs3Xmb=true / mNdsTheme=false): the option menu,
                // dialog / info page and home list painters register touch zones.
                else if (mMinimaTheme && mPs3Xmb && mPs3OptActive)
                                     touchZonesFrame();
                else if (mMinimaTheme && mPs3Xmb && mPs3DlgActive)
                                     touchZonesFrame();
                else if (mMinimaTheme && mPs3Xmb && !ndsInModal())
                                     touchZonesFrame();
                // ES-DE home (system and game views, its menu): no Nano menu, dialog or option panel over it.
                else if (mEsdeTheme && mPs3Xmb && mPs3Stack.empty() && !mPs3OptClosing
                         && (!ndsInModal() || ((mEsdeMenuActive || mEsdeMenuClosing) && !mPs3OptActive && !mPs3DlgActive
                                               && !mOskActive && !mGSearchActive && !mPs3WizActive && !mPs3TzActive
                                               && !mPs3LangActive && !mPs3BrightSlider && !mScrapeProgActive))
                         && !mWaitForRelease && mLaunchFadeStart == 0 && !(mOverlayMode && mOverlayLaunchPending))
                                     touchZonesFrame();
                else                 touchZonesFrame();   // XMB home, option panel, dialogs, pickers, other modals
                // GammaOS touch-launch handoff safety net. A launch triggered by a touch tap sets
                // mWaitForRelease, but a touch has no physical select-key release, so the key-release
                // handler below never stamps the launch fade - and the non-overlay home instance
                // (mOverlayMode=false) then hangs ON TOP of the launched game, double-rotated and
                // unresponsive (the "cold-boot touch-launch: nano stays foreground" bug). The finger
                // is already up after a tap, so stamp the fade here for EVERY touch-launch path. Some
                // per-handler sites already do this (the DSi carousel, dialogs); this is the catch-all
                // for the rest (the PS3 XMB direct tap, the option-menu Start). The overlay instance
                // hands off differently (overlayLaunchGame, no fade-then-exit), so it is exempt.
                // Not while the key that launched is still down: this is then the SYN_REPORT of its own
                // press, and the hand-off waits for its release (below), or the game starts with A pressed.
                // Either face button, as the confirm button may be swapped; a release seen here (Enter on
                // the number pad, a swapped button) starts it too.
                if (mWaitForRelease && !mOverlayMode && mLaunchFadeStart == 0
                    && !keyHeld(BTN_SOUTH) && !keyHeld(BTN_EAST) && !keyHeld(KEY_ENTER) && !keyHeld(KEY_KPENTER))
                    mLaunchFadeStart = uptimeMillis();
                continue;
            }
            // Wait-for-release: after a launch is triggered, keep running
            // until the select key is released. This ensures Android's
            // InputReader sees the full press-release cycle before RetroArch
            // gets focus, preventing phantom A-button presses.
            if (mWaitForRelease) {
                if (ev.type == EV_KEY && ev.value == 0
                    && (ev.code == KEY_ENTER || ev.code == BTN_SOUTH)) {
                    // Don't hand off immediately: start the launch fade-out
                    // (render() fades the XMB to black). The exit fires once the
                    // fade completes (the mLaunchFadeStart check at the top of
                    // pollInput), so the game/app launch fades out instead of a cut.
                    if (mLaunchFadeStart == 0) {
                        ALOGD("NanoMenu: select released, fading out then launching");
                        mLaunchFadeStart = uptimeMillis();
                    }
                }
                continue; // discard all other events while waiting
            }
            // The Game Settings BIOS dialog takes every key: its own (biosDlgKey), the d-pad (on to
            // navPress, for repeat), and nothing else reaches the menu behind. Power, volume, the
            // Anbernic button and the touchscreen go on as usual.
            if (mBiosDlgActive && ev.type == EV_KEY && ev.code != KEY_POWER && ev.code != KEY_VOLUMEUP
                && ev.code != KEY_VOLUMEDOWN && ev.code != KEY_F10 && ev.code != BTN_MODE && ev.code != BTN_TOUCH
                && ev.code != KEY_UP && ev.code != KEY_DOWN && ev.code != KEY_LEFT && ev.code != KEY_RIGHT) {
                if (ev.value == 1) biosDlgKey(ev.code);
                continue;
            }
            // The PSP clock covers the menu, so no press reaches what is behind it (navPress and
            // handleSelect refuse theirs too): Back popped a level, L1 and R1 paged, Select searched,
            // all unseen. The function button, Power and Volume go on, and Back where it lowers the
            // overlay the clock itself raised over a game.
            if ((mPspClockOn || mPspClockReveal > 0.0f) && ev.type == EV_KEY && ev.value == 1
                && ev.code != KEY_POWER && ev.code != KEY_VOLUMEUP && ev.code != KEY_VOLUMEDOWN
                && ev.code != KEY_F10 && ev.code != BTN_MODE
                && !(mPspClockRaisedOverlay && (ev.code == KEY_BACK || ev.code == BTN_EAST || ev.code == KEY_ESC)))
                continue;
            // Track SELECT button state; in XMB mode, press refreshes game lists
            if (ev.type == EV_KEY && ev.code == BTN_SELECT) {
                if (ev.value == 1) {
                    // Select again cancels the search it opened: its keyboard, or its results.
                    if (mOskActive && !mOskOverApp && mOskPasswordPrompt == "Search") {
                        const bool popup = mOsk.miniOpen;   // closeOsk closes only the accent popup
                        closeOsk();
                        if (!popup) mOskPasswordCallback = nullptr;
                        ps3Sfx(PS3_SFX_BACK);
                    }
                    else if (mOskActive) {}   // the keyboard's language button cycles its language
                    else if (mGSearchActive && !mPs3DlgActive && !mPs3OptActive) {
                        gsearchClose();
                        ps3Sfx(PS3_SFX_BACK);
                        mDisplayDirty = true;
                    }
                    // Photo viewer: SELECT toggles the EXIF/Information overlay (the
                    // "Display" control), matching the real PS3 photo viewer - which is
                    // why the viewer panel shows the SELECT pill only on that control.
                    else if (mPvActive && !mPvWpMode && !mPvTrimMode
                             && !mPs3DlgActive && !mPvPlChooserActive) {
                        mPvInfo = !mPvInfo; mPvPanel = false;
                    }
                    // Video player: SELECT toggles the Display OSD bar (web vidToggleInfo:
                    // osd=!osd, panel=false), so it also dismisses the control panel.
                    else if (mVidActive) {
                        if (!mVidOpenInProgress.load(std::memory_order_relaxed)) {   // ignore while opening
                            mVidOsd = !mVidOsd;
                            if (mVidCpOpen) vidPanelClose();
                        }
                    }
                    // PS3 XMB: SELECT invokes the global search on RELEASE (tap), not on
                    // press. Arm the tap here; the release edge fires it.
                    else if (mPs3Xmb && !mMpActive && !mPs3OptActive && !mPs3DlgActive
                             && !mPs3WizActive && !mPs3TzActive && !mPs3LangActive && !mBiosDlgActive) {
                        mSelectSearchArmed = true;
                    }
                    else if (mXmbMode) forceRescanAllSystems();
                }
                // SELECT tap-to-search: fire on the real release edge.
                if (ev.value == 0) {
                    if (mSelectSearchArmed
                        && mPs3Xmb && !mOskActive && !mMpActive && !mPs3OptActive
                        && !mPs3DlgActive && !mPs3WizActive && !mPs3TzActive && !mPs3LangActive && !mBiosDlgActive) {
                        // ES-DE gamelist: the focused game's options (Search Games is one of them), and
                        // Select again closes them, back to the game list.
                        if (!mPs3Stack.empty() && isGameOptionsLevel(mPs3Stack.front())
                            && (mEsdeTheme || mEsdeSettingsMinima)) {
                            mPs3Stack.clear();
                            ps3Sfx(PS3_SFX_BACK);
                            mDisplayDirty = true;
                        } else if (mEsdeTheme && mPs3Stack.empty() && mEsdeInGamelist && kioskMode()) {
                            // Kiosk Mode: no Game Options from a game list.
                        } else if (!(mEsdeTheme && mPs3Stack.empty() && !mEsdeMenuActive && esdeOpenGameOptions())) {
                            gsearchOpen();
                        }
                    }
                    mSelectSearchArmed = false;
                }
            }
            if (ev.type == EV_KEY && ev.code == BTN_START) {
                // Photo viewer: during a running slideshow, START toggles play/pause.
                if (ev.value == 1 && mPvActive && mPvSlideshow && !mPvWpMode
                    && !mPvTrimMode && !mPs3DlgActive && !mPvPlChooserActive) {
                    mPvPaused = !mPvPaused;
                    if (!mPvPaused) mPvSlideNext = mEffectTime * 1000.0f + mPvSlideMs;
                }
                // Video player: START toggles play/pause (web START shortcut).
                else if (ev.value == 1 && mVidActive) vidMediaButton("playpause");
                mStartHeld = (ev.value != 0);
            }
            // Power button handling
            if (ev.type == EV_KEY && ev.code == KEY_POWER) {
                if (ev.value == 0) mPowerHoldMs = 0;
                // PhoneWindowManager owns the power button unless nano grabs input.
                //
                // Overlay XMB: PWM detects nano mode and TOGGLES the overlay (show/hide)
                // on a power-hold, so nano must not act on power there.
                //
                // The same applies to any home that does NOT grab input exclusively
                // (persist.gammaos.nano.grab_input): PWM handles the whole gesture and
                // PowerManager drives sleep and the backlight. If nano also acted on the
                // open, ungrabbed power fd both would run: PWM would wake the panel and
                // nano would immediately blank it again through enterDrmSleep, which is
                // exactly the "backlight comes up for a second then shuts off, press
                // twice to wake" behaviour. Only the input-grabbing DRM-direct home,
                // where the framework never sees the key, drives sleep itself.
                if (mOverlayMode ||
                    !android::base::GetBoolProperty("persist.gammaos.nano.grab_input", false)) {
                    continue;
                }
                if (ev.value == 1) {
                    // On a device without a DRM-direct path the framework owns display
                    // power: if the screen is already off, a power press is a WAKE
                    // (PowerManager turns the panel back on), not a request to sleep.
                    // Consume it so nano does not re-enter enterDrmSleep and sleep again;
                    // the render loop resumes when sys.screen.state flips back on.
                    if (!sDrmActive) {
                        char ss[PROPERTY_VALUE_MAX] = {};
                        property_get("sys.screen.state", ss, "on");
                        if (!strcmp(ss, "off")) { mPowerPressTime = 0; continue; }
                    }
                    mPowerPressTime = android::uptimeMillis();
                    // Poll for a long press in a tight loop. The home menu is visible on a
                    // grabbing DRM home here (we are past the overlay / non-grab bail above), so a
                    // hold opens the Quick Menu Power submenu rather than shutting down outright.
                    bool powerHold = false;
                    for (int poll = 0; poll < 40; poll++) { // 40 * 50ms = 2s
                        usleep(50000);
                        // Check if key was released
                        struct input_event pe;
                        bool released = false;
                        for (int pfd : mInputFds) {
                            nanoabxy::forget(pfd);
                            while (read(pfd, &pe, sizeof(pe)) == sizeof(pe)) {
                                ssReleaseTaken(pe);
                                nanotrig::observe(pfd, pe);
                                if (pe.type == EV_KEY && pe.code == KEY_POWER
                                    && pe.value == 0) {
                                    released = true;
                                }
                            }
                        }
                        touchResync(-1, true);
                        if (released) break;
                        if (android::uptimeMillis() - mPowerPressTime > 1500) {
                            // 1.5s hold while the menu is visible -> open the Quick Menu Power
                            // submenu (Restart / Power Off / Recovery / ...) so the user chooses,
                            // rather than an instant shutdown.
                            ALOGI("NanoMenu: power hold 1.5s -> Quick Menu Power submenu");
                            powerHold = true;
                            break;
                        }
                    }
                    inputDrained();
                    if (powerHold) {
                        mPowerHoldMs = mPowerPressTime;   // still held at 7 s: shut down (powerHoldTick)
                        mPowerPressTime = 0;
                        openQuickPowerMenu();
                        continue;
                    }
                    // Key was released before 1.5s — short press = sleep.
                    mPowerPressTime = 0;
                    // Not while an update is being downloaded or prepared: a sleep would stall the
                    // download, and parking the render thread would stall the handoff to the flasher.
                    // A hold still opens the power menu, so the user can deliberately restart.
                    if (otaInProgress()) {
                        ALOGI("NanoMenu: power short press ignored, system update in progress");
                        continue;
                    }
                    otaCancelCopy();   // an update package being copied can be picked again later
                    ALOGI("NanoMenu: power short press, sleeping");
                    enterDrmSleep();
                    return;   // the sleep read every queue and may have opened or closed devices: this walk is over
                }
                continue;
            }
            // Lid (hall-effect) switch, DRM-direct home only. Closing the lid
            // blanks + recommits our own DRM panel around the suspend (opening
            // wakes, handled inside enterDrmSleep's wait loop). The FRAMEWORK
            // still drives the actual system sleep on the lid (its goToSleep ->
            // sys.screen.state=off -> force_sleep -> sleep.sh -> echo mem); the
            // two cooperate. In SF mode (no DRM master) the framework owns the
            // whole lid flow, so we do nothing. Overlay mode also defers to it.
            if (ev.type == EV_SW && ev.code == SW_LID
                && sDrmActive && !mOverlayMode) {
                if (ev.value != 0 && otaInProgress()) {
                    // The update keeps running with the lid shut (the nano_ota wakelock keeps the
                    // SoC up); it will be on screen when the lid opens.
                    ALOGI("NanoMenu: lid closed, not sleeping: system update in progress");
                } else if (ev.value != 0) {   // lid closed
                    otaCancelCopy();
                    ALOGI("NanoMenu: lid closed, sleeping");
                    enterDrmSleep();
                    return;   // as above
                }
                continue;
            }
            // Directional key release clears hold-to-repeat state so the
            // auto-scroll tick stops. Only directional keys matter here;
            // other keys don't participate in the repeat scheduler.
            if (ev.type == EV_KEY && ev.value == 0) {
                switch (ev.code) {
                // The number pad's arrows too, whatever Num Lock is by now (keypadArrow made the press).
                case KEY_UP:    case KEY_KP8: navRelease(NavDir::Up);    break;
                case KEY_DOWN:  case KEY_KP2: navRelease(NavDir::Down);  break;
                case KEY_LEFT:  case KEY_KP4: navRelease(NavDir::Left);  break;
                case KEY_RIGHT: case KEY_KP6: navRelease(NavDir::Right); break;
                case BTN_SOUTH: if (mOskActive) oskARelease(); break;
                case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT:   // the other one may still be down
                    mKbdShiftHeld = keyHeld(KEY_LEFTSHIFT) || keyHeld(KEY_RIGHTSHIFT); break;
                case KEY_F10: case BTN_MODE:
                    if (!mAnbernicArmed) break;
                    mAnbernicArmed = false;
                    if (mAnbernicHomeDownMs != 0) {
                        const long held = (long)(android::uptimeMillis() - mAnbernicHomeDownMs);
                        mAnbernicHomeDownMs = 0;
                        // Past the hold, Home still runs if functionHomeTick has not got to it yet.
                        if (devkeys::functionRelease(true, false, false, held, devkeys::current().functionHoldMs())
                            == devkeys::FunctionRelease::Nothing) {
                            functionHomeHeld();
                            break;
                        }
                    }
                    quickMenuButtonReleased();
                    break;
                default: break;
                }
            }
            if (ev.type == EV_KEY && (ev.value == 1 || ev.value == 2)) {
                // Volume keys: Anbernic + VOL = brightness, VOL alone = volume. mAnbernicHeld follows
                // the button's own events, and is cleared wherever its release can be missed
                // (inputEventsLost, the overlay raise and hide), so plain volume stays volume.
                if (ev.code == KEY_VOLUMEUP || ev.code == KEY_VOLUMEDOWN) {
                    if (mAnbernicHeld && fdHotkeys(fd) && anbernicPhysicallyDown()) {   // a release can have been drained
                        adjustBrightness(ev.code == KEY_VOLUMEUP ? 1 : -1);
                    } else if (hudpark::keyStepsBar(ev.value, nanoseam::hud::present()) &&
                               !hudpark::stepsOwnBar(mOverlayMode, mOverlayShown, nanoseam::hud::present())) {
                        // Over a game on Linux the session's step sets the bar (hudShownTick), not the key.
                        adjustVolume(ev.code == KEY_VOLUMEUP ? 1 : -1);
                    }
                    continue;
                }
                // Physical-keyboard shift state (drives OSK uppercase/symbols below).
                if (ev.code == KEY_LEFTSHIFT || ev.code == KEY_RIGHTSHIFT) {
                    mKbdShiftHeld = true; continue;
                }
                // Physical-keyboard text entry into the on-screen keyboard: type printable
                // characters and Backspace directly (press + autorepeat), so a plugged-in USB
                // keyboard can enter search queries, Wi-Fi passwords and folder names. Non-
                // printable keys (arrows, Enter, Esc) fall through to the normal OSK nav below.
                if (mOskActive) {
                    if (ev.code == KEY_BACKSPACE) { oskBackspace(); continue; }
                    if (ev.code == KEY_TAB) continue;   // Tab = options elsewhere; no-op in the OSK
                    const int cp = nanokbd::codepoint(ev.code, mKbdShiftHeld, mKbdLocks);
                    if (cp) { oskInsertCp((uint32_t)cp); continue; }
                    // The number pad's arrows with Num Lock off. Under a touch-only menu the arrows are the
                    // game's (the pad gate above), so these are nobody's there.
                    const int arrow = mDualTouchOnly ? 0 : nanokbd::keypadArrow(ev.code, mKbdLocks);
                    if (arrow) ev.code = (uint16_t)arrow;
                }
                if (ev.value == 1) {
                    // Setup wizard intercepts all input when active.
                    // WiFi/BT sub-screens during setup still use the
                    // normal OSK + WiFi/BT handlers since the setup
                    // wizard routes A/B through them. Only the top-level
                    // Start button and step navigation is different.
                    if (mSetupWizardActive && !mOskActive
                        && mMenuState != MENU_WIFI && mMenuState != MENU_BT) {
                        // The network step runs the PS3 net wizard; route its
                        // buttons to the wiz* handlers (Select/Back already chain
                        // through ps3XmbSelect/Back -> wizConfirm/wizBack; Up/Down/
                        // Left/Right via navPress; X = re-scan the AP list).
                        // The BIOS step's dialog takes its buttons (not while the page slides).
                        const bool dpad = ev.code == KEY_UP || ev.code == KEY_DOWN || ev.code == KEY_LEFT || ev.code == KEY_RIGHT;
                        if (biosDlgShown() && !dpad && (mSetupTransitioning || biosDlgKey(ev.code))) continue;
                        if (mPs3WizActive) {
                            switch (ev.code) {
                            case BTN_SOUTH: case KEY_ENTER: handleSelect(); break;
                            case BTN_EAST:  case KEY_BACK:  handleBack();   break;
                            case KEY_UP:    navPress(NavDir::Up);    break;
                            case KEY_DOWN:  navPress(NavDir::Down);  break;
                            case KEY_LEFT:  navPress(NavDir::Left);  break;
                            case KEY_RIGHT: navPress(NavDir::Right); break;
                            case BTN_NORTH: wizRescan(); break;
                            // Start skips the wifi / bluetooth step entirely.
                            case BTN_START: handleSetupStart(); break;
                            default: break;
                            }
                            continue;
                        }
                        switch (ev.code) {
                        case KEY_UP:    navPress(NavDir::Up);   break;
                        case KEY_DOWN:  navPress(NavDir::Down); break;
                        case BTN_SOUTH: case KEY_ENTER:
                            handleSetupSelect(); break;
                        case BTN_EAST: case KEY_BACK:
                            handleSetupBack(); break;
                        case KEY_LEFT:  navPress(NavDir::Left);  break;
                        case KEY_RIGHT: navPress(NavDir::Right); break;
                        case BTN_START:
                            handleSetupStart(); break;
                        default: break;
                        }
                        continue;
                    }
                    // The ES-DE media viewer and game information take every key while up.
                    if (esdeOverlayKey(ev.code)) continue;
                    // A player opened over a screen of the ES-DE menu (by the search): Back is its own, and
                    // Start leaves the screens behind it alone.
                    const bool playerUp = mVidActive || mMpActive || mPvActive;
                    // Only handle menu nav on initial press, not repeat.
                    // For directional keys we route through navPress() so the
                    // hold-to-repeat tick can drive continuous scrolling while
                    // the key stays down; the release is handled separately
                    // (ev.value == 0 branch below).
                    switch (ev.code) {
                    case KEY_UP:
                        navPress(NavDir::Up); break;
                    case KEY_DOWN:
                        navPress(NavDir::Down); break;
                    case BTN_SOUTH:
                        handleSelect(); break;
                    case KEY_ENTER:
                    case KEY_KPENTER:
                        if (mOskActive) oskConfirm();
                        else handleSelect();
                        break;
                    case BTN_START:
                        // Gamepad Start: confirm the OSK query / password.
                        // The OSK help text advertises "Start:Submit" and
                        // "Start:Search" so this must also trigger submit
                        // on devices that don't map the physical Start
                        // button to KEY_ENTER.
                        if (mOskActive) oskConfirm();
                        else if (mSetupWizardActive) handleSetupStart();
                        // Kiosk Mode: Start opens and closes Applications instead of the ES-DE menu.
                        else if (kioskMode() && (mEsdeTheme || mEsdeSettingsMinima) && mPs3Xmb
                                 && (kioskAppsOpen() || (!ndsInModal() && mPs3Stack.empty()))) {
                            if (kioskAppsOpen()) closeApplicationsView();
                            else openApplicationsView();
                        }
                        // Start closes the Applications view, as Anbernic + Start does.
                        else if (mPs3Xmb && applicationsViewOpen() && !ndsInModal()
                                 && !(mPspClockOn || mPspClockReveal > 0.0f)) closeApplicationsView();
                        // ES-DE home: Start toggles the ES-DE options menu, and leaves a screen opened from it
                        // and the root menu.
                        else if (mEsdeRootMenu && !ndsInModal() && !playerUp) esdeMenuExitAll();
                        else if (mEsdeMenuReturn && !mPs3Stack.empty() && !playerUp) esdeMenuExitAll();
                        else if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) esdeMenuClose();
                        else if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) esdeMenuOpen();
                        break;
                    case KEY_HOMEPAGE:
                        // Home leaves the ES-DE menu, the screens opened from it and the root menu, for the game list.
                        if (!mSetupWizardActive && (mEsdeRootMenu || esdeMenuInContext())) esdeMenuExitAll();
                        break;
                    case KEY_BACK:
                        if (!mSetupWizardActive && !playerUp && esdeMenuInContext()) { esdeMenuExitAll(); break; }
                        [[fallthrough]];
                    case BTN_EAST: case KEY_ESC:
                        if (mSetupWizardActive) handleSetupBack();
                        else handleBack();
                        break;
                    case KEY_LEFT:
                        navPress(NavDir::Left); break;
                    case KEY_RIGHT:
                        navPress(NavDir::Right); break;
                    case BTN_WEST: // Y button (Nintendo layout: BTN_WEST = Y); PS3 Square in music
                        if (mScrapeProgActive) {   // Square cancels a scrape
                            if (mScrapeRunning && !mBgScrapeRun.empty()) scraperCancel();
                            break;
                        }
                        if (mOskActive) { oskPaste(); break; }   // Y while typing: paste from the system clipboard
                        if (mMpActive && !mOskActive) { mpCycleVis(); break; }   // Square: cycle the visualizer
                        if (mPvActive && !mOskActive) {   // Square in the viewer: 2D/3D switch
                            if (!mPvWpMode && !mPvTrimMode && !mPvPlChooserActive) pvShow3D();
                            break;
                        }
                        // ES-DE home: the left button is ES-DE's X (VIEW MEDIA). It must not reach the
                        // hidden XMB column below.
                        if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) break;
                        if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) { esdeOpenGameInfo(); break; }   // VIEW MEDIA
                        // Photo album grid: Y cycles the Sort By order (+ banner). Group
                        // Content lives in the Triangle option menu (a submenu).
                        if (mPs3Xmb && !mOskActive && !mPs3OptActive && !mPs3DlgActive
                            && ps3TopScreenKind() == PHOTO_GRID) { photoSortCycleY(); break; }
                        // Photo column root: Y cycles the Sort By order (+ banner). Group
                        // Content moved to the Triangle option menu (user: sort folders with Y).
                        if (mPs3Xmb && !mOskActive && mPs3Stack.empty() && !mPs3OptActive && !mPs3DlgActive
                            && mPhotoLoaded && mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                            && mPs3Cats[mPs3CatIdx].name == "Photo") { photoSortCycleY(); break; }
                        // Video column root: Y cycles the Sort By order (Title / Date / Length).
                        if (mPs3Xmb && !mOskActive && mPs3Stack.empty() && !mPs3OptActive && !mPs3DlgActive
                            && !mVideoTest && mVideoLoaded && !mVideos.empty()
                            && mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                            && mPs3Cats[mPs3CatIdx].name == "Video") { videoSortCycleY(); break; }
                        // Music column root: Y cycles the album Sort By order (Title / Date / Tracks).
                        if (mPs3Xmb && !mOskActive && mPs3Stack.empty() && !mMpActive && !mPs3OptActive && !mPs3DlgActive
                            && mMusicLoaded && !mMusicTracks.empty()
                            && mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                            && mPs3Cats[mPs3CatIdx].name == "Music") { musicSortCycleY(); break; }
                        // Game column root: Y cycles the system tile order (Default / A-Z / Most Games / Manufacturer).
                        if (mPs3Xmb && !mOskActive && mPs3Stack.empty() && !mPs3OptActive && !mPs3DlgActive
                            && mPs3CatIdx >= 0 && mPs3CatIdx < (int)mPs3Cats.size()
                            && mPs3Cats[mPs3CatIdx].name == "Game") { gameSortCycleY(); break; }
                        if (mMenuState == MENU_WIFI) { handleWifiScreenY(); break; }
                        if (mMenuState == MENU_BT)   { handleBtScreenY();   break; }
                        // The Settings tree's External Controllers: Y is Vibrate (player 1 only: a
                        // player 2..16 press never gets here, pollInput's fdMenuAllowed). Press only.
                        if (mMenuState == MENU_SETTINGS) { settingsExtPadVibrate(); break; }
                        // Icon grid picker: Y opens the name-filter OSK.
                        if (mPs3Xmb && ps3TopScreenKind() == GS_ICONGRID) {
                            openOskForPassword("Filter Icons", [this](const std::string& v) {
                                mIconGridFilter = v;   // strcasestr makes the match case-insensitive
                                applyIconGridFilter();
                            });
                            mOskPasswordMode = false; mOskPlaintext = true;
                            mOskQuery = mIconGridFilter; mOsk.caret = (int)mOskQuery.size();
                            break;
                        }
                        // Emulator picker: Y opens the search (as its Search All Emulators row does).
                        if (mPs3Xmb && ps3TopScreenKind() == GS_EMUPICK) { emuPickerSearch(); break; }
                        // External Controllers: Y is Vibrate (player 1 only; players 2..16
                        // never reach menu input, phase 4). Press only: this handler runs
                        // on value 1, never autorepeat (player_slots_plan.md 10.4).
                        if (mPs3Xmb && !ndsInModal() &&
                            (ps3TopScreenKind() == EXT_PADS || ps3TopScreenKind() == EXT_PAD_PICK)) {
                            extPadVibrate(); break;
                        }
                        // Game Systems list: Y removes a custom system (built-ins only disable).
                        if (mPs3Xmb && !ndsInModal() && ps3TopScreenKind() == GS_LIST) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_GS_SYSTEM_ROW) {
                                int si = its[sel].a;
                                if (si >= 0 && si < (int)mXmbSystems.size() && !mXmbSystems[si].builtin)
                                    gsOpenRemoveConfirm(si);
                            }
                            break;
                        }
                        // Scan-folders screen: Y removes the selected folder. A user scan source asks
                        // to confirm (destructive); a built-in default folder toggles off/on inline.
                        if (mPs3Xmb && !ndsInModal() && ps3TopScreenKind() == GS_FOLDER) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size()) {
                                if (its[sel].kind == PS3_GS_SCANSRC)
                                    gsOpenRemoveScanSourceConfirm(its[sel].a);
                                else if (its[sel].kind == PS3_GS_DEFFOLDER)
                                    gsDisableDefaultFolder(its[sel].payloadStr);
                                else if (its[sel].kind == PS3_GS_DEFFOLDER_OFF)
                                    gsEnableDefaultFolder(its[sel].payloadStr);
                            }
                            break;
                        }
                        // Music folders screen: Y removes the selected music folder.
                        if (mPs3Xmb && !ndsInModal() && ps3TopScreenKind() == MUSIC_FOLDER) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_MUSIC_FOLDER_ROW)
                                musicRemoveFolder(its[sel].a);
                            break;
                        }
                        // Photo folders screen: Y removes the selected photo folder.
                        if (mPs3Xmb && !ndsInModal() && ps3TopScreenKind() == PHOTO_FOLDER) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_PHOTO_FOLDER_ROW)
                                photoRemoveFolder(its[sel].a);
                            break;
                        }
                        // Video folders screen: Y removes the selected video folder.
                        if (mPs3Xmb && !ndsInModal() && ps3TopScreenKind() == VIDEO_FOLDER) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_VIDEO_FOLDER_ROW)
                                videoRemoveFolder(its[sel].a);
                            break;
                        }
                        // Y on a focused app (ANY theme, at the home, no modal / player): pin/unpin
                        // it to the Game-home Pinned Apps list, mirroring the game Favourites toggle.
                        // Guarded to PS3_APP rows only, so Y still opens a game's Info below.
                        if (mPs3Xmb && !mOskActive && !mPs3OptActive && !mPs3DlgActive && !mPs3WizActive
                            && !mPs3TzActive && !mMpActive && !mPvActive && !mVidActive) {
                            std::vector<Ps3Item>& fi = ps3CurItems();
                            int fs = ps3CurSel();
                            if (fs >= 0 && fs < (int)fi.size() && fi[fs].kind == PS3_APP
                                && !fi[fs].payloadStr.empty()) { toggleAppPinFocused(); break; }
                        }
                        // Y on a focused game with scraped art (ANY theme, at the home, no modal / player):
                        // open its Information page directly, without the Triangle option menu. Returns
                        // false (falls through) when the focus has no scraped art.
                        if (mPs3Xmb && !mOskActive && !mPs3OptActive && !mPs3DlgActive && !mPs3WizActive
                            && !mPs3TzActive && !mMpActive && !mPvActive && !mVidActive
                            && openInfoForFocusedItem()) break;
                        // Y-to-search was removed (it never worked): the PS3 XMB now
                        // uses Select for a categorical global search (gsearchOpen).
                        // Home PS3 XMB: Y (Square) is otherwise unused - the wallpaper
                        // changer moved to Settings > Theme Settings > Wallpaper, and
                        // per-item options live on Triangle/X.
                        if (tryOpenSearchEngineChooser()) break;   // Square/X on Internet Search: pick the engine
                        break;
                    case BTN_NORTH: // X button (Nintendo layout: BTN_NORTH = X); PS3 Triangle in music
                    case KEY_TAB:   // physical keyboard: Tab = Triangle / options menu
                        if (mOskActive) { oskBackspace(); break; }
                        if (mVidActive) { if (mVidOpenInProgress.load(std::memory_order_relaxed) || mVidGoToOpen || mVidSceneOpen || mVidResumeAsk) break; vidPanelToggle(); break; }   // Triangle: video control panel
                        if (mMpActive) { if (mMpCpOpen) closeMpOpt(); else openMpOpt(); break; }   // Triangle: control panel
                        if (mPvActive) { if (mPvPanel) closePvPanel(); else openPvPanel(); break; }   // Triangle: photo control panel
                        if (mPs3WizActive) { wizRescan(); break; }   // X: re-scan on the AP list
                        if (mMenuState == MENU_WIFI) { handleWifiScreenX(); break; }
                        if (mMenuState == MENU_BT)   { handleBtScreenX();   break; }
                        // Icon grid picker: X opens the file browser to import your own PNG icon.
                        if (mPs3Xmb && ps3TopScreenKind() == GS_ICONGRID) { gsOpenIconFilePicker(); break; }
                        // Game Systems list: X toggles the selected system's enabled state.
                        if (mPs3Xmb && ps3TopScreenKind() == GS_LIST) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_GS_SYSTEM_ROW)
                                gsToggleSystem(its[sel].a);
                            else if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_GS_ESDE_ROW)
                                gsToggleEsdePlatform(its[sel].a);
                            break;
                        }
                        // Home Categories editor: X toggles the selected category Shown/Hidden.
                        if (mPs3Xmb && ps3TopScreenKind() == CAT_ORDER) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_CATORDER_ROW)
                                catOrderToggle(its[sel].a);
                            break;
                        }
                        // Per-item show/hide editor: X toggles the selected item Shown/Hidden.
                        if (mPs3Xmb && ps3TopScreenKind() == ITEM_HIDE) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_ITEMHIDE_ROW)
                                itemHideToggle(its[sel].payloadStr);
                            break;
                        }
                        // ES-DE home: the top button is ES-DE's Y (FAVORITES). It must not open the
                        // hidden XMB column's option menu below.
                        if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) break;
                        if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) { esdeToggleFavorite(); break; }
                        // Triangle on the focused Internet Search item picks the engine
                        // (before the generic option menu).
                        if (tryOpenSearchEngineChooser()) break;
                        // X acts as PS3 Triangle on the home XMB: open the per-item
                        // option menu (Start / Play / Information). The wallpaper
                        // changer it used to cycle moved to Settings > Theme Settings >
                        // Wallpaper. openXmbOpt() self-guards (no-op over a live overlay
                        // app or while another modal owns input).
                        if (mPs3Xmb) { if (mPs3OptActive) closeXmbOpt(); else openXmbOpt(); }
                        break;
                    case BTN_TL: case KEY_L:
                        if (dlgTurnsPages()) { ndsInfoPage(-1); break; }  // previous info page
                        if (mOskActive) {
                            oskToggleShift();
                            break;
                        }
                        if (mMpActive) { mpPrev(); break; }   // L1: previous track in Now Playing
                        if (mPvActive) { pvStep(-1); break; }   // L1: previous photo in the viewer
                        // ES-DE home: L1 is a page up in a game list.
                        if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) break;
                        if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) { esdePage(-1); break; }
                        // Game Systems list: L1 moves the selected system up.
                        if (mPs3Xmb && ps3TopScreenKind() == GS_LIST) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_GS_SYSTEM_ROW)
                                gsReorderSystem(its[sel].a, -1);
                            break;
                        }
                        // Home Categories editor: L1 moves the selected category up.
                        if (mPs3Xmb && ps3TopScreenKind() == CAT_ORDER) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_CATORDER_ROW)
                                catOrderReorder(its[sel].a, -1);
                            break;
                        }
                        // DSi / Minima: L1 fast-skips a page back through a drilled game / media list.
                        if ((mNdsTheme || mMinimaTheme) && mPs3Xmb && !mNdsAtRoot
                            && !mPs3OptActive && !mPs3DlgActive && !mGSearchActive) {
                            ndsBumperSkip(-1); break;
                        }
                        // Pure PS3 XMB: L1 fast page-skips up through the focused item list.
                        if (mPs3Xmb && ps3TopScreenKind() == 0 && !mPs3OptActive && !mPs3DlgActive
                            && !mGSearchActive && !mMpActive && !mPvActive && !mVidActive) { ps3XmbBumperSkip(-1); break; }
                        // The rest is the old text menus' own: on the themes only a dialog, an option menu or
                        // a player reaches it, and it changed the saved menu mode behind that.
                        if (mPs3Xmb) break;
                        // Shut any open Settings sub-screen before leaving XMB
                        // so its scan thread exits instead of churning in bg.
                        if (mMenuState == MENU_WIFI) closeWifiScreen();
                        else if (mMenuState == MENU_BT) closeBtScreen();
                        mXmbMode = !mXmbMode;
                        property_set("persist.gammaos.nano.xmb_mode",
                                     mXmbMode ? "1" : "0");
                        if (!mXmbMode) {
                            mMenuState = MENU_MAIN;
                            mSearchActive = false;
                            mOskActive = false;
                        }
                        mDisplayDirty = true;
                        ALOGD("XMB Mode: %s", mXmbMode ? "ON" : "OFF");
                        break;
                    case BTN_TR: case KEY_R:
                        if (dlgTurnsPages()) { ndsInfoPage(+1); break; }  // next info page
                        if (mOskActive) {
                            oskToggleSym();   // R1 toggles ABC <-> SYM inside the OSK
                            break;
                        }
                        if (mMpActive) { mpNext(); break; }   // R1: next track in Now Playing
                        if (mPvActive) { pvStep(+1); break; }   // R1: next photo in the viewer
                        // ES-DE home: R1 is a page down in a game list.
                        if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) break;
                        if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) { esdePage(+1); break; }
                        // Game Systems list: R1 moves the selected system down.
                        if (mPs3Xmb && ps3TopScreenKind() == GS_LIST) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_GS_SYSTEM_ROW)
                                gsReorderSystem(its[sel].a, +1);
                            break;
                        }
                        // Home Categories editor: R1 moves the selected category down.
                        if (mPs3Xmb && ps3TopScreenKind() == CAT_ORDER) {
                            auto& its = mPs3Stack.back().items; int sel = mPs3Stack.back().sel;
                            if (sel >= 0 && sel < (int)its.size() && its[sel].kind == PS3_CATORDER_ROW)
                                catOrderReorder(its[sel].a, +1);
                            break;
                        }
                        // DSi / Minima: R1 fast-skips a page forward through a drilled game / media list.
                        if ((mNdsTheme || mMinimaTheme) && mPs3Xmb && !mNdsAtRoot
                            && !mPs3OptActive && !mPs3DlgActive && !mGSearchActive) {
                            ndsBumperSkip(+1); break;
                        }
                        // Pure PS3 XMB: R1 fast page-skips down through the focused item list.
                        if (mPs3Xmb && ps3TopScreenKind() == 0 && !mPs3OptActive && !mPs3DlgActive
                            && !mGSearchActive && !mMpActive && !mPvActive && !mVidActive) { ps3XmbBumperSkip(+1); break; }
                        if (mPs3Xmb) break;   // as L1: it turned Quick Resume on or off behind a dialog or a video
                        // Quick Resume's R1 toggle, only where the platform has it
                        // (Cap::QuickResume, as its rows); elsewhere R1 does nothing here.
                        if (menurows::quickResumeSwitchShown(mRowCaps)) {
                            mQuickResumeEnabled = !mQuickResumeEnabled;
                            property_set("persist.gammaos.nano.quick_resume",
                                         mQuickResumeEnabled ? "1" : "0");
                            mDisplayDirty = true;
                            ALOGD("Quick Resume: %s", mQuickResumeEnabled ? "ON" : "OFF");
                        }
                        break;
                    case BTN_TL2:
                        if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) break;
                        if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) { esdeJumpToEdge(-1); break; }   // ES-DE: first game
                        if ((mNdsTheme || mMinimaTheme) && mPs3Xmb && !mNdsAtRoot && !mPs3OptActive && !mPs3DlgActive && !mGSearchActive) { ndsBumperSkip(-1); break; }
                        if (mPs3Xmb && ps3TopScreenKind() == 0 && !mPs3OptActive && !mPs3DlgActive && !mGSearchActive && !mMpActive && !mPvActive && !mVidActive) ps3XmbBumperSkip(-1);
                        break;
                    case BTN_TR2:
                        if (mEsdeTheme && (mEsdeMenuActive || mEsdeMenuClosing)) break;
                        if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) { esdeJumpToEdge(+1); break; }   // ES-DE: last game
                        if ((mNdsTheme || mMinimaTheme) && mPs3Xmb && !mNdsAtRoot && !mPs3OptActive && !mPs3DlgActive && !mGSearchActive) { ndsBumperSkip(+1); break; }
                        if (mPs3Xmb && ps3TopScreenKind() == 0 && !mPs3OptActive && !mPs3DlgActive && !mGSearchActive && !mMpActive && !mPvActive && !mVidActive) ps3XmbBumperSkip(+1);
                        break;
                    case KEY_F10: case BTN_MODE:
                        // The Anbernic button (F10 on the RG Cube's pad, the mode button on others),
                        // acted on at its release. Over a running game PhoneWindowManager raises the
                        // overlay for it; nano reads it only while it is on screen. Android's HOME
                        // key as the button can't be given back to apps, and its hold goes Home.
                        mAnbernicArmed = mPs3Xmb && !(mOverlayMode && !mOverlayShown)
                            && devkeys::functionToSystem(homeFnKey,
                                   property_get_bool("persist.gammaos.nano.mode_quick_settings", true));
                        mAnbernicHomeDownMs = mAnbernicArmed && homeFnKey ? android::uptimeMillis() : 0;
                        break;
                    case BTN_THUMBL: case BTN_THUMBR:
                        if (mEsdeTheme && mPs3Xmb && !ndsInModal() && mPs3Stack.empty()) esdeRandomGame();   // ES-DE: random game
                        break;
                    default: break;
                    }
                }
            }
            if (ev.type == EV_ABS) {
                if (ev.code == ABS_HAT0X) {
                    // HAT axes only emit a release as value==0. We don't
                    // know from just the axis whether Left or Right was
                    // held, so pass NavDir::None to release whichever is
                    // currently active.
                    if (ev.value < 0)      navPress(NavDir::Left);
                    else if (ev.value > 0) navPress(NavDir::Right);
                    else                   navRelease(NavDir::None);
                } else if (ev.code == ABS_HAT0Y) {
                    if (ev.value < 0)      navPress(NavDir::Up);
                    else if (ev.value > 0) navPress(NavDir::Down);
                    else                   navRelease(NavDir::None);
                } else if (ev.code == ABS_X || ev.code == ABS_Y) {
                    // The left stick, on its own axis's range and only from a device that has one.
                    if (!stick || stickFd != fd) {
                        stick = &stickRangesOf(fd);
                        stickFd = fd;
                    }
                    nanoslots::StickTarget at;
                    if (nanoslots::stickEvent(*stick, ev.code, ev.value, &at)) {
                        const bool x = ev.code == ABS_X;
                        switch (nanoslots::menuStickStep(at.value, x ? &stick->pushedX : &stick->pushedY)) {
                        case nanoslots::StickStep::Minus: navPress(x ? NavDir::Left : NavDir::Up); break;
                        case nanoslots::StickStep::Plus:  navPress(x ? NavDir::Right : NavDir::Down); break;
                        case nanoslots::StickStep::LetGo: navRelease(NavDir::None); break;
                        case nanoslots::StickStep::None:  break;
                        }
                    }
                }
            }
        }
        // Its queue is empty now: a panel whose events were dropped is read from the device.
        auto rs = std::find(mTouchResyncFds.begin(), mTouchResyncFds.end(), fd);
        if (rs != mTouchResyncFds.end()) { mTouchResyncFds.erase(rs); touchResync(fd, true); }
    }
    // Watchdog: a contact on any panel or a multi-finger gesture with no touch event for 5 s is checked
    // against the device (every queue was just read empty), so a lift lost elsewhere cannot leave touch
    // dead, nor an ignored panel ignored.
    bool anyPanelDown = false;
    for (const auto& kv : mTouchPanels) anyPanelDown = anyPanelDown || kv.second.btn || kv.second.contacts() > 0;
    if ((mTouchMulti || anyPanelDown || (mTouchDown && !mTouchFromPointer))
        && (int64_t)uptimeMillis() - mTouchLastEvMs > 5000)
        touchResync();
    touchPressTick(false);
    launchStartNote();
    // Fire accelerating repeats while a direction remains held. Must run
    // every frame, not only when events arrive, because held axes stop
    // emitting events once settled.
    tickNavRepeat();
    tickAutoScroll();   // glide the Applications cursor to a freshly installed app
}

} // namespace android
