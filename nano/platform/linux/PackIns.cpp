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

// Linux's PackIns (platform/seams/PackIns.h): the work of PackInsFiles.h on this device's games drive,
// ScummVM and emulator definitions.

#include "platform/seams/PackIns.h"

#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <functional>
#include <string>

#include "NanoPlatform.h"
#include "NanoRaConfig.h"
#include "NanoScummvmList.h"
#include "PackInsFiles.h"
#include "Volumes.h"
#include "platform/seams/EmulatorPaths.h"

namespace nanoseam {
namespace packins {

namespace {

const char kScummvm[] = "org.scummvm.scummvm";

nanolinux::packins::Options optionsFor(const std::string& storeDir) {
    nanolinux::packins::Options o;
    // The library on the boot card's games drive, which is where the first start would have put the games. A
    // store the user moved to another card is that card's own.
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    const std::string drive = volumes ? nanolinux::bootGamesDrive(*volumes) : std::string();
    if (drive.empty() || storeDir != drive + "/ES-DE") return o;
    o.drive = drive;
    o.lockPath = android::nanora::kRaConfigLock;
    if (scummvmListsGames(kScummvm) && !scummvmGone(kScummvm)) {
        o.scummvmIni = scummvmIniPath(kScummvm);
        o.scummvmList = android::nanoscummvm::mirrorDir(kScummvm);
        o.marker = std::string(android::nanoscummvm::kMirrorRoot) + "/pack-in-sky";
    }
    return o;
}

}  // namespace

bool any() { return true; }

Work bring(const std::string& storeDir, const std::function<bool()>& stop) {
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 15);
    nanolinux::packins::Options o = optionsFor(storeDir);
    if (o.drive.empty()) return Work();
    o.stop = stop;
    Work work = nanolinux::packins::bringGames(o);
    // Its settings are ScummVM's while it runs, parked behind the home too: a later start adds the game then.
    nanoplat::Launcher* launcher = nanoplat::get().launcher.get();
    if (!(stop && stop()) && !(launcher && launcher->runningEmulators().count(kScummvm)))
        work.rescan = nanolinux::packins::listSky(o) || work.rescan;
    return work;
}

void rowsListed(const std::string& storeDir) {
    const nanolinux::packins::Options o = optionsFor(storeDir);
    if (!o.drive.empty()) nanolinux::packins::rowsListed(o);
}

}  // namespace packins
}  // namespace nanoseam
