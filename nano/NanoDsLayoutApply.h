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

// The DS and 3DS screen profiles (NanoDsLayout.h) on the device. The places (the displays, the apps'
// versions and folders, how files are written) are the platform's: nanoseam::dsLayoutPlaces
// (platform/seams/EmulatorPaths.h; on the firmware SurfaceFlinger's displays, WatermelonDS's and
// SeedlessDS's versionCode, Azahar's user folder, the files as root writes them; on Linux SeedlessDS
// alone, parity-17). Called just
// before WatermelonDS, SeedlessDS or Azahar starts, after NanoEmuSync's copy from the card
// (NanoMenu::emuSettingsSyncLaunch), so the next sync takes Nano's result to the card rather than an
// old card copy undoing it.
#pragma once

#include <string>

namespace android {
namespace nanodsl {

// Writes the chosen screen profile into the app's settings when pkg is one of the three apps (the
// game it starts: sys.gammaos.nano.launch_game). withGame false: the app is opened by itself beside a
// game (NanoMenu::startAppOnScreen), whose launch_game is that other game's, so the system's choice is
// written and nothing is read or recorded for a game. Under the RetroArch config lock (provisioning's),
// waited for at most nanohotkeys::kLaunchLockWaitMs; never while the app has a process. Logs "ds layouts: N ms".
// The app's hotkey rules have run by then (nanohotkeys::provisionBeforeLaunch); when this step changes the
// moves of SeedlessDS's screens, on which its L3 and R3 depend (seedlessMoved), they run once more.
void beforeLaunch(const std::string& pkg, bool withGame = true);

}  // namespace nanodsl
}  // namespace android
