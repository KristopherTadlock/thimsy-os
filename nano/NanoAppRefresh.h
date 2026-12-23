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

// owner54-7 (owner 2026-12-18: "use the newest yabasanshiro build"): an app the image carries in a newer build
// of the same version brought to the image's build at the home. Thimsy's own YabaSanshiro 2 builds keep its
// versionCode (372, so each installs over the last with its data), so Android never takes one as newer, and an
// Update does not run setup's install step: an updated Cube kept the build it had. Here the installed APK is
// compared with the image's (apps.list's source, byte for byte) and, when they differ and the app is not
// running, `pm install -r` replaces it in place (the same key: its data kept). An app installed with another
// key, or in a newer version, is left as it is, for good. Pure: the device's calls come through Env.

#pragma once

#include <functional>
#include <string>
#include <vector>
#include "platform/seams/Folders.h"

namespace android {
namespace nanoapprefresh {

// The packages refreshed: Thimsy-built apps whose builds keep their versionCode.
const std::vector<std::string>& apps();

// apps.list's source for pkg (lines "name|package|source|condition|hook", '#' comments); "" when not listed.
std::string imageApk(const std::string& appsList, const std::string& pkg);
// The base APK in `pm path <pkg>`'s answer ("package:/data/app/.../base.apk", one line per split); "" for none.
std::string baseApk(const std::string& pmPathOut);

enum class Outcome {
    kNothing,   // every app is the image's build, not installed, or left for good
    kDone,      // at least one was brought to the image's build, nothing left to do
    kWaiting,   // an app was running, or a game started: tried again at the next home
    kFailed,    // an install failed for another reason: tried again (a few times)
};

struct Env {
    std::function<bool(const std::string& path, std::string* out)> readFile;   // apps.list
    std::function<bool(const std::string& path)> exists;
    // argv run without a shell: its exit status, its output in *out.
    std::function<int(const std::vector<std::string>& argv, std::string* out, int timeoutMs)> run;
    std::function<bool(const std::string& a, const std::string& b)> sameBytes;
    std::function<bool(const std::string& pkg)> running;
    std::function<bool()> stop;   // a game is starting: nothing more is installed
    // Told the package being installed, then "" (installingNow; optional).
    std::function<void(const std::string& pkg)> installing;
};

struct Report {
    Outcome outcome = Outcome::kNothing;
    std::vector<std::string> notes;   // one line per app acted on or left
};

inline const char* const kAppsList = NANO_ASSET("gammaos/apps.list");

Report refresh(const Env& env, const std::string& appsListPath = kAppsList);

// At the home (NanoMenuAppRefresh.cpp): once per process when there is nothing left, as maliSx2UpgradeFollow.
void appRefreshFollow();
// A launch of pkg waits here while this process installs it (pm freezes the package; a launch meanwhile would
// fail): returns at once otherwise, and after at most maxMs (it runs on the UI thread: an in-place install takes
// seconds; a pm that hangs must not hold the home). Every launch path calls it (emuSettingsSyncLaunch).
void waitWhileInstalling(const std::string& pkg, int maxMs = 60000);

}  // namespace nanoapprefresh
}  // namespace android
