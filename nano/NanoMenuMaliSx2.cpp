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

// The MaliSX2 driver an earlier build put in Dolphin, ARMSX2 and hakuX moved to the image's release
// (NanoMaliSx2Upgrade.h), at the home: when the home starts (the boot home) and each time the overlay
// home is back at the home after a game (NanoMenu.cpp, beside hakuxFoldersFollow). The overlay
// process starts as the first game launches (app_launched=1): then it does nothing until the home is
// back, and a run stops writing as soon as a game starts (Env::stop), so it never writes while a game
// starts or runs (at most the one file it is writing is finished, under a second). The boot home
// exits at the first game launch: a copy it was making is left as a temp file the next run removes.
// One run at a time, in a thread of its own: it reads a few small files, and only when there is
// something to move reads and writes about 13 MB, once (never anything per frame). Once a run finds
// nothing left to move, or moves it all, it does not run again in this process; an app that was
// running, a game that started, or a write that failed, is tried again the next time the home is
// back (at most kMaxFailures failed runs a process).

#define LOG_TAG "NanoMenu"

#include <sys/stat.h>
#include <unistd.h>

#include <mutex>
#include <string>
#include <thread>

#include <cutils/properties.h>
#include <utils/Log.h>

#include "NanoHakuxSetup.h"
#include "NanoMaliSx2Upgrade.h"
#include "NanoMenu.h"
#include "NanoMenuUtils.h"
#include "NanoSdMove.h"

namespace android {
namespace malisx2up {

namespace {

constexpr int kMaxFailures = 3;
std::mutex sLock;
bool sBusy = false;      // guarded by sLock
bool sSettled = false;   // guarded by sLock: nothing left to move
int sFailures = 0;       // guarded by sLock

// Internal storage served (the hakuX list and GPU Drivers are on it): a cold boot starts the home first.
// A game is starting or running: app_launched is set as Nano hands off to it and cleared back at the home.
bool gameStarting() { return property_get_bool("sys.gammaos.nano.app_launched", false); }

bool storageReady() {
    for (int i = 0; i < 120; i++) {
        if (gameStarting()) return false;
        if (property_get_bool("sys.boot_completed", false) && isPrimaryStorageReady()) return true;
        sleep(1);
    }
    ALOGW("malisx2: storage not ready after 120 s; tried again at the next home start");
    return false;
}

}  // namespace

void maliSx2UpgradeFollow() {
    {
        std::lock_guard<std::mutex> lk(sLock);
        if (sBusy || sSettled || sFailures >= kMaxFailures) return;
        if (gameStarting()) return;   // the overlay's start at a game launch: left until the home is back
        sBusy = true;
    }
    std::thread([]() {
        nanoThreadNormalPriority();
        Outcome outcome = Outcome::kWaiting;
        if (storageReady()) {
            Env env;
            env.running = [](const std::string& pkg) { return nanohakux::packageRunning(pkg); };
            env.run = [](const std::vector<std::string>& args, std::string* out, int timeoutMs) {
                return runArgv(args, out, timeoutMs);
            };
            env.stop = gameStarting;
            outcome = upgrade(env).outcome;
        }
        std::lock_guard<std::mutex> lk(sLock);
        sBusy = false;
        if (outcome == Outcome::kNothing || outcome == Outcome::kDone) sSettled = true;
        if (outcome == Outcome::kFailed) sFailures++;
    }).detach();
}

}  // namespace malisx2up
}  // namespace android
