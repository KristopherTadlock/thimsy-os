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

// What the device says about itself (DEVINFO; docs/linux/IMPLEMENTATION.md B.13, architecture audit
// step 7): System Information's lines (NanoMenuSettings.cpp buildSysInfoBody) and the Control
// Center's readouts (NanoControlCenter.cpp pollControlCenterStats).
//
//   firmware  today's properties and sysfs nodes, moved unchanged: ro.build.version.release and
//             .incremental, ro.build.version.security_patch, ro.build.date, ro.serialno (else
//             ro.boot.serialno), /data's free space; the RK3566 GPU's devfreq node
//             /sys/class/devfreq/fde60000.gpu, the thermal zones typed soc-thermal and gpu-thermal,
//             and /sys/class/power_supply/battery.
//   linux     "Thimsy Base <ro.thimsy.build.version>, Linux <ro.thimsy.kernel>", ro.thimsy.build.date,
//             ro.thimsy.serial (thimsy-prop boot, CU-REG-BUILD-11); the data partition (/storage) and
//             the games drive (nanoplat::Volumes::cardRoot); the battery the platform's Power reads (the
//             first power_supply of type Battery that is no controller's) with its voltage and current (now, else avg); the GPU's
//             devfreq node and the thermal zones' types from device.json's gpu block, else found by
//             name once (platform/linux/DeviceInfo.h).
//   host      fixed values (platform/host/DeviceInfo.cpp).
//
// Threads and cost: any thread. Nothing here is called per frame. systemLines and storagePlaces are
// read when System Information opens; readGpu, socTempC, gpuTempC and readBattery from the Control
// Center's poll, which runs them every 500 ms (the GPU) or every second (the rest), as before the seam.
// Each reads a few small sysfs files and never blocks on another process. Linux finds its nodes on the
// first call and keeps them; the firmware keeps its GPU ceiling after the first read, as before.
#pragma once

#include <string>
#include <vector>

namespace nanoseam {
namespace deviceinfo {

// System Information's lines about the system itself. A heading is English: the caller translates it
// (trDyn). An empty value is left out by the caller, except the OS line, which shows "-".
struct SystemLines {
    const char* osHeading = "";   // firmware "Android Version"; Linux "Version"
    std::string osLine;           // firmware "Android 14  (eng.2610)"; Linux "Thimsy Base 0.1.0, Linux 6.6.30"
    std::string securityPatch;    // firmware ro.build.version.security_patch; Linux "" (none)
    std::string buildDate;        // firmware ro.build.date; Linux ro.thimsy.build.date
    std::string serial;           // firmware ro.serialno, else ro.boot.serialno; Linux ro.thimsy.serial
};
SystemLines systemLines();

// A place whose free space System Information reports: an English heading the caller translates, and
// the folder it gives to statvfs.
struct StoragePlace {
    const char* heading = "";
    std::string path;
};
// In the order shown. Firmware: {"System Storage", "/data"}. Linux: {"System Storage", "/storage"}, then
// {"Games", <the games drive>} while one is mounted apart from the data partition.
std::vector<StoragePlace> storagePlaces();

// A mount the MTP write buffer is sized for (NanoMenuMtp.cpp's wbufFindDisks; wbuf-6, CU-W40-C1): its
// folder, whose st_dev names the block device, and whether it is removable storage (a card or a USB
// drive) rather than the device's own. The caller stats each, keeps one per device (the first) and
// leaves out a folder with no block device.
struct BlockMount {
    std::string path;
    bool removable = false;
};

// In order, the device's own storage first. Firmware (moved unchanged): /data, then every folder below
// /mnt/media_rw (public volumes) and /mnt/expand (a card adopted as internal storage), each removable.
// Linux: the data partition (/storage), then every folder below /storage, each removable (the data
// partition's own folders share its device, so the caller drops them; the drives are mounts there,
// platform/linux/Volumes.h). The host: the scenario's working folder. Reads one or two folders' entries;
// called when the write buffer starts and as it watches, never per frame.
std::vector<BlockMount> writeBufferMounts();

// The GPU's clock and load. A field that could not be read is 0 (clocks) or -1 (load): the caller
// keeps what it showed.
struct GpuReading {
    long long curHz = 0;     // devfreq cur_freq
    long long hwMaxHz = 0;   // the highest frequency in available_frequencies, else max_freq
    int loadPct = -1;        // devfreq load (0-100, clamped by the caller)
};
GpuReading readGpu();

// The SoC's and the GPU's temperature in whole degrees Celsius; 0 when the zone is not found or not read.
int socTempC();
int gpuTempC();

// The battery for the Control Center's ring and its watts.
struct BatteryReading {
    int percent = -1;             // -1: not read (the caller keeps what it showed)
    long long microvolts = 0;     // voltage_now (Linux: else voltage_avg); 0 when not read
    long long microamps = 0;      // current_now (Linux: else current_avg), either sign; 0 when not read
    bool statusKnown = false;     // charging below was read
    bool charging = false;        // charging, or full
};
BatteryReading readBattery();

// The device a boot card was made for, when this device must not run it (Linux's board check,
// enforced for the card's family: linux/docs/init.md "S04board", CU-W40-D16-2): its model, as
// "Anbernic RG ARC-D". "" when the card may run here, which is always the case on the firmware and
// the host. Read once by Nano at start, never per frame: a few bytes of one file.
std::string boardStopModel();

// Whether builds before the EQ's five bands played it in AudioFlinger's fast mixer, whose chain was not the
// one Linux copied (NanoEqUpdate.h): the firmware yes, Linux no, the host as the firmware. Asked once, at
// the first start after the update; reads nothing.
bool olderEqInFastMixer();

}  // namespace deviceinfo
}  // namespace nanoseam
