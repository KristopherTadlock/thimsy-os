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

// Apps: stopping an emulator or app, letting it read shared storage, and starting one in place of
// another, for the shared code that used Android's `am`, `appops` and `monkey` (C1, OA-4 follow-up;
// CU-W40-C1; the Control Center's launches, CU-W40-C1-4).
//
// Each platform:
//   Android (platform/firmware/Apps.cpp): the commands the shared code ran before, moved unchanged:
//     `am force-stop <package>` through the shell (the overlay's and the menus' stops), the same
//     without a shell and with a time limit (NanoSdMove's stops), `appops set --uid <package>
//     MANAGE_EXTERNAL_STORAGE allow` (Move to microSD and the PS3 folder's grants), and the
//     Control Center's compound stop-then-start commands (NanoControlCenter.cpp's
//     ccLaunchBottomApp: a dual-stack app full-screen through `monkey`, an app on one panel's
//     display through `cmd package resolve-activity` and `am start --display`).
//   Linux (platform/linux/Apps.cpp): no Android packages, so nothing to stop or grant. A launched game
//     runs only after Nano exits (Launcher::nanoExitsOnLaunch, REV4-1), and the session, not Nano,
//     owns it then (Close App is GamePause's); every program can read the drives. Each call returns at
//     once as having worked.
//   The host (platform/host/Apps.cpp): records each call (FakeSys.h's record), so a scenario can check
//     which stops and grants the shared code asked for.
//
//   Images' apps (owner54-7, CU-SYNC56-5): Android brings an app the image carries in a newer build of
//     the same version (Thimsy's YabaSanshiro 2 builds keep their versionCode) to the image's build at the
//     home, with `pm install -r` (NanoMenuAppRefresh.cpp, firmware only; its logic, NanoAppRefresh.cpp,
//     is host-tested). Linux updates every program with the A/B image, so nothing is refreshed there.
//
// Threads: any. forceStop and forceStopWithin block until the stop has run (Android: until `am`
// returns, within timeoutMs for the second); allowAllFilesAccess blocks until `appops` returns; the
// launches block until their command has run. Never call them from the render loop: the callers
// run them on their own threads or on a user's action.
#pragma once

#include <string>

namespace nanoseam {
namespace apps {

// Stops `package` (an Android package name; the caller has checked its shape). Android: `am
// force-stop '<package>' >/dev/null 2>&1` through system(), as the overlay and the menus ran it
// (`am force-stop` writes nothing to its output, so the overlay's 2>/dev/null was the same). Linux:
// nothing. The host: records "forceStop <package>".
void forceStop(const std::string& package);

// The same without a shell, killed after timeoutMs (> 0): `/system/bin/am force-stop <package>` run
// as NanoSdMove's runArgv runs a program. The exit status; -1 when it could not run or was killed.
// Linux: 0. The host: records "forceStopWithin <package>" and returns 0.
int forceStopWithin(const std::string& package, int timeoutMs);

// Lets `package` read and write all of shared storage, as if the user had allowed All files access.
// Android: `appops set --uid <package> MANAGE_EXTERNAL_STORAGE allow >/dev/null 2>&1`. Linux:
// nothing (no permission is needed). The host: records "allowAllFilesAccess <package>".
void allowAllFilesAccess(const std::string& package);

// This and launchOnDisplay are called by NanoMenu::startAppOnScreen, which first does what every launch does
// (tests/unit/test_hotkeys_first_game.py): a caller of its own would start an app without its hotkeys, its
// card settings and its screen layout. The one other is firePanelStart, for an app startAppOnScreen was
// still making ready when the home left.
//
// Starts `package`'s launcher activity on the default display, stopping `stopPackage` first when
// it is another package ("" stops nothing): the Control Center's dual-stack launch, which replaces
// whatever app was on top. Android: one shell command, `am force-stop '<stopPackage>' 2>/dev/null;
// monkey -p '<package>' -c android.intent.category.LAUNCHER 1 2>/dev/null` (the stop left out when
// there is nothing to stop), as ccLaunchBottomApp ran it. Linux: nothing (no Android packages; the
// shell gate refused the compound command before, so nothing launched there either). The host:
// records "launchReplacing <stopPackage> <package>".
void launchReplacing(const std::string& stopPackage, const std::string& package);

// Starts `package`'s launcher activity on display `display`, stopping `stopPackage` first when it
// is another package ("" stops nothing): the Control Center's launch of an app on one panel (the
// bottom panel's, or the top one's when a dual-stack app is replaced). Android: one shell command,
// `am force-stop '<stopPackage>' 2>/dev/null; ACT=$(cmd package resolve-activity --brief -a
// android.intent.action.MAIN -c android.intent.category.LAUNCHER '<package>' 2>/dev/null | tail
// -1); case "$ACT" in */*) am start --display <display> -n "$ACT" 2>/dev/null;; esac`, as
// ccLaunchBottomApp ran it. Linux: nothing, as launchReplacing. The host: records
// "launchOnDisplay <stopPackage> <package> <display>".
void launchOnDisplay(const std::string& stopPackage, const std::string& package, int display);

// Whether `package` is still present as an app the user can see: a visible standard task carrying
// it as its affinity, or a resumed activity of it (the Control Center's bottom-app exit poll,
// ccPollBottomAppExit, which debounces three absent answers). Android: one shell command over
// `dumpsys activity activities`, as the poll ran it. Linux: false (no Android app was launched;
// the shell gate refused the poll's command before, which read as gone the same way). The host:
// records "appPresent <package>" and answers true, as if the launched app were still there.
bool appPresent(const std::string& package);

// The file a plain-app launch's intent is written to for the framework to read
// (NanoLaunch.h plainAppIntentTabbed; NanoMenu::launchInstalledApp; SYNC54 slice 2):
// Android "/data/system/nano_launch_intent.txt", as the shared code named it before.
// Linux "" (no framework intent file: a definition launch starts the program itself).
// The host: Android's. Any thread; reads nothing.
const char* plainAppIntentFile();

// At the home's start and back at the home after a game (NanoMenu.cpp): the image's apps brought to the
// image's build (owner54-7). Android: nanoapprefresh::appRefreshFollow() (NanoMenuAppRefresh.cpp), which
// runs once per process when there is nothing left and returns at once (its work is on its own thread).
// Linux: nothing (no package installer; the A/B image updates every program). The host: records
// "refreshImageApps". UI thread; never blocks.
void refreshImageApps();

// Before every launch of `package` (NanoMenu::emuSettingsSyncLaunch): waits while this process installs
// that package's image build (pm freezes it; a launch meanwhile would fail). Android:
// nanoapprefresh::waitWhileInstalling(package), at most 60 s, returning at once when nothing is being
// installed. Linux: returns at once. The host: records "waitWhileAppRefreshes <package>". The home's UI
// thread, or a launch's worker.
void waitWhileAppRefreshes(const std::string& package);

// The folder the Android Games helper (tools/android-games) keeps the app icons of the installed games
// in, "<game file's name>.png" each, shown for a game without a picture (NanoMenu::androidGameIcon).
// Android: the helper's own files on internal storage, by the path root reads without the app storage
// layer (as NanoEmuSync.cpp's appPath). Linux "": no helper, no Android games. The host: Android's. Any
// thread; reads nothing.
const char* androidGamesIconDir();

// Whether Android says for certain that `package` has no launcher activity to start: an app disabled in
// Android's Settings, or one on a card that is out, is still in the package list. Asked before a running
// game is closed for it. Android: `cmd package resolve-activity`, killed after 2 s; no answer or an error
// is false, so the launch goes on as without the question. Linux: false. The host: records
// "nothingToOpen <package>" and answers false. Blocks for the answer (a user's pick, never per frame).
bool nothingToOpen(const std::string& package);

}  // namespace apps
}  // namespace nanoseam
