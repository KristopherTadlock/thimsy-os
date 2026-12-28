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

// The host's DeviceInfo (platform/seams/DeviceInfo.h; CU-DEVINFO): fixed answers, so a headless
// scenario's System Information page and Control Center are the same on every machine. The host has
// no GPU node, thermal zone or battery of its own: those read as "not read", and the Control Center
// keeps its defaults. Storage is the scenario's working folder.

#include "platform/seams/DeviceInfo.h"

#include <string>
#include <vector>

namespace nanoseam {
namespace deviceinfo {

SystemLines systemLines() {
    SystemLines s;
    s.osHeading = "Version";
    s.osLine = "Thimsy Base host";
    s.buildDate = "2026-01-01T00:00:00Z";
    s.serial = "HOST0000";
    return s;
}

std::vector<StoragePlace> storagePlaces() {
    StoragePlace here;
    here.heading = "System Storage";
    here.path = ".";
    return {here};
}

std::vector<BlockMount> writeBufferMounts() {
    BlockMount here;
    here.path = ".";
    return {here};
}

GpuReading readGpu() {
    return GpuReading();
}

int socTempC() {
    return 0;
}

int gpuTempC() {
    return 0;
}

BatteryReading readBattery() {
    return BatteryReading();
}

std::string boardStopModel() {
    return std::string();
}

bool olderEqInFastMixer() {
    return true;
}

}  // namespace deviceinfo
}  // namespace nanoseam
