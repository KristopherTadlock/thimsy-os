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

// The firmware's Apps (platform/seams/Apps.h; CU-W40-C1): the commands the shared code ran before the
// seam, moved here as one form each. forceStop is the overlay's and the menus' `am force-stop`
// through the shell (NanoMenuOverlay.cpp, NanoMenuPS3Folder.cpp, NanoControlCenter.cpp,
// NanoSdMove.cpp's ES-DE stop); forceStopWithin is NanoSdMove's stop without a shell (runArgv,
// NanoSdMove.cpp); allowAllFilesAccess is the `appops` grant of Move to microSD and the PS3 folder;
// launchReplacing and launchOnDisplay are the Control Center's compound stop-then-start commands
// (ccLaunchBottomApp), moved unchanged (CU-W40-C1-4).
// Two things are not as nano-144 wrote them at every site: the overlay's and the Control Center's
// stops sent only standard error to /dev/null and now send standard output there too (as the
// PS3 folder's and NanoSdMove's stops always did; `am force-stop` prints nothing on success), and
// the sites that named a fixed package now pass it through shellQuote like the rest.

#include "platform/seams/Apps.h"

#include <stdio.h>
#include <stdlib.h>

#include <string>
#include <thread>

#include "NanoAppRefresh.h"   // owner54-7: refreshImageApps, waitWhileAppRefreshes (CU-SYNC56-5)
#include "NanoLaunch.h"   // shellQuote, plainAppActCommand
#include "NanoSdMove.h"   // runArgv
#include "NanoThreadPriority.h"

namespace nanoseam {
namespace apps {

void forceStop(const std::string& package) {
    (void)system(("am force-stop " + nanolaunch::shellQuote(package) + " >/dev/null 2>&1").c_str());
}

int forceStopWithin(const std::string& package, int timeoutMs) {
    return android::runArgv({"/system/bin/am", "force-stop", package}, nullptr, timeoutMs);
}

void allowAllFilesAccess(const std::string& package) {
    (void)system(("appops set --uid " + nanolaunch::shellQuote(package) +
                  " MANAGE_EXTERNAL_STORAGE allow >/dev/null 2>&1").c_str());
}

void launchReplacing(const std::string& stopPackage, const std::string& package) {
    std::string c;
    if (!stopPackage.empty() && stopPackage != package)
        c += "am force-stop " + nanolaunch::shellQuote(stopPackage) + " 2>/dev/null; ";
    c += "monkey -p " + nanolaunch::shellQuote(package) +
         " -c android.intent.category.LAUNCHER 1 2>/dev/null";
    (void)system(c.c_str());
}

void launchOnDisplay(const std::string& stopPackage, const std::string& package, int display) {
    std::string c;
    if (!stopPackage.empty() && stopPackage != package)
        c += "am force-stop " + nanolaunch::shellQuote(stopPackage) + " 2>/dev/null; ";
    // nano-144 (flycastapp52-1): an app with a plainAppComponent entry (Flycast) starts by that
    // component; the rest resolve as before (plainAppActCommand).
    c += nanolaunch::plainAppActCommand(package);
    char amc[160];
    snprintf(amc, sizeof(amc),
             "case \"$ACT\" in */*) am start --display %d -n \"$ACT\" 2>/dev/null;; esac", display);
    c += amc;
    (void)system(c.c_str());
}

bool appPresent(const std::string& package) {
    // One dumpsys, two greps; exit 0 == still present, non-zero == gone this poll.
    const std::string cmd =
        "D=$(dumpsys activity activities 2>/dev/null); "
        "echo \"$D\" | grep -F " + nanolaunch::shellQuote(":" + package + " ") +
        " | grep -q 'visible=true' && exit 0; "
        "echo \"$D\" | grep -E 'ResumedActivity|topResumedActivity|Resumed:' | grep -qF " +
        nanolaunch::shellQuote(" " + package + "/") + " && exit 0; "
        "exit 1";
    return system(cmd.c_str()) == 0;
}

const char* plainAppIntentFile() { return "/data/system/nano_launch_intent.txt"; }

void refreshImageApps() { android::nanoapprefresh::appRefreshFollow(); }

void waitWhileAppRefreshes(const std::string& package) { android::nanoapprefresh::waitWhileInstalling(package); }

void syncAndroidGames() {
    std::thread([] {
        // Started from the render thread (SCHED_FIFO): not the policy for `am` (an app_process).
        android::nanoThreadNormalPriority();
        (void)system("am broadcast -a org.thimsy.androidgames.SYNC "
                     "-n org.thimsy.androidgames/.SyncReceiver >/dev/null 2>&1");
    }).detach();
}

}  // namespace apps
}  // namespace nanoseam
