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

// The drive is the boot card's games drive, which is where the first start would have put the games; "" while
// it is not in.
nanolinux::packins::Options options() {
    nanolinux::packins::Options o;
    nanoplat::Volumes* volumes = nanoplat::get().volumes.get();
    if (volumes) o.drive = nanolinux::bootGamesDrive(*volumes);
    if (o.drive.empty()) return o;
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
    nanolinux::packins::Options o = options();
    o.stop = stop;
    return nanolinux::packins::bring(o, storeDir, [] {   // parked behind the home it runs too
        nanoplat::Launcher* launcher = nanoplat::get().launcher.get();
        return launcher && launcher->runningEmulators().count(kScummvm) != 0;
    });
}

void rowsListed(const std::string& storeDir) {
    const nanolinux::packins::Options o = options();
    if (!o.drive.empty() && storeDir == o.drive + "/ES-DE") nanolinux::packins::rowsListed(o);
}

}  // namespace packins
}  // namespace nanoseam
