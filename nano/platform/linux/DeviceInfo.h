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

// The Linux DeviceInfo (platform/seams/DeviceInfo.h; CU-DEVINFO), split so the tests run it over a
// fake sysfs tree and a scratch device.json:
//
// - System Information: the OS line "Thimsy Base <ro.thimsy.build.version>, Linux <ro.thimsy.kernel>"
//   under the heading "Version"; ro.thimsy.build.date; ro.thimsy.serial; no security patch line. The
//   data partition (/storage) and the games drive (nanoplat::Volumes::cardRoot, the library's default
//   drive, decision I44) when it is a mount of its own.
// - The GPU: device.json's gpu block (linux/schema/device.d/gpu.schema.json) names the devfreq node,
//   the GPU's and the SoC's thermal zone types and, where the devfreq node has no load attribute, a
//   file to read the load from. A field the block leaves out is found by name: the first devfreq
//   device (by name) whose name ends in ".gpu" or contains "gpu" or "mali"; the first zone (by number)
//   whose type is one of kGpuZoneTypes, or kSocZoneTypes, in the lists' order. Found once, at the
//   first call, and kept: the nodes do not change while Nano runs.
// - The battery: the supply Power's readBattery reads (the console's own, never a pad's), with
//   its voltage_now and current_now, else voltage_avg and current_avg (RK817's driver has only those).
//
// Device facts not yet checked on a unit (TODO(Phase 0), TODO.md "Catch-up DEVINFO"): whether each
// family's kernel gives its GPU devfreq node a `load` attribute (Rockchip's BSP kernels add one,
// mainline devfreq has none, so a mainline kernel shows the clock and no load unless the gpu block's
// `load` names a file), and the thermal zone types each family's device tree uses (RK3566, read in
// Linux 7.3.5's rk356x-base.dtsi: cpu-thermal and gpu-thermal; H700: the same two; SM8550, sm8550.dtsi:
// cpu0-thermal is found, but its GPU has eight zones, gpuss-0-thermal to gpuss-7-thermal, so its
// device.json must name one in gpu.thermal_zone or the GPU reads 0 degrees).
#pragma once

#include <stddef.h>
#include <sys/types.h>

#include <string>
#include <vector>

#include "platform/seams/DeviceInfo.h"

namespace nanolinux {
namespace deviceinfo {

// The gpu-thermal zone types tried, in order, when the gpu block names none.
extern const char* const kGpuZoneTypes[];
extern const size_t kGpuZoneTypeCount;
// The SoC zone types tried, in order, when the gpu block names none.
extern const char* const kSocZoneTypes[];
extern const size_t kSocZoneTypeCount;

// device.json's gpu block. Each field is "" when the block leaves it out or gives a value this
// reader refuses (a path not under /sys/, or one with a ".." component).
struct GpuBlock {
    std::string devfreq;         // the GPU's devfreq node ("/sys/class/devfreq/fde60000.gpu")
    std::string thermalZone;     // the GPU's thermal zone type ("gpu-thermal")
    std::string socThermalZone;  // the SoC's thermal zone type ("soc-thermal")
    std::string load;            // a file whose first number is the GPU's load in percent
};

// Reads the gpu block of the device.json at `path`. False, with an empty block, when the file is
// missing or not JSON, or has no gpu object.
bool readGpuBlock(const std::string& path, GpuBlock* out);

// The files the Control Center's readouts come from, found once. Paths include the root; "" when
// not found.
struct Nodes {
    std::string devfreqDir;   // the GPU's devfreq node
    std::string loadFile;     // the block's load file, else devfreqDir/load when it exists
    long long hwMaxHz = 0;    // the highest of available_frequencies, else max_freq; 0 when neither
    std::string gpuTemp;      // thermal_zoneN/temp of the GPU's zone
    std::string socTemp;      // thermal_zoneN/temp of the SoC's zone
};

// `root` is put before every /sys path ("" on the device; a fake tree in tests).
Nodes findNodes(const std::string& root, const GpuBlock& block);

// The clock and load from `nodes` (GpuReading's "not read" values where a file is missing).
nanoseam::deviceinfo::GpuReading readGpu(const Nodes& nodes);

// A thermal zone's temp file, millidegrees, as whole degrees; 0 when `tempFile` is "" or unreadable.
int readTempC(const std::string& tempFile);

// The battery under `root` + /sys/class/power_supply, as Power's readBattery picks it.
nanoseam::deviceinfo::BatteryReading readBattery(const std::string& root);

// "Thimsy Base <buildVersion>, Linux <kernel>"; a part that is "" is left out ("Thimsy Base" alone
// when both are).
std::string osLine(const std::string& buildVersion, const std::string& kernel);

// System Information's lines from ro.thimsy.build.version, ro.thimsy.kernel, ro.thimsy.build.date
// and ro.thimsy.serial.
nanoseam::deviceinfo::SystemLines systemLines();

// {"System Storage", dataDir}, then {"Games", gamesRoot} when gamesRoot is not "" and is a mount of
// its own (its st_dev differs from dataDir's; a drive that is out leaves only its empty folder on
// the data partition).
std::vector<nanoseam::deviceinfo::StoragePlace> storagePlaces(const std::string& dataDir,
                                                              const std::string& gamesRoot);

// The write buffer's mounts (CU-W40-C1): {storageDir, not removable}, then every entry of storageDir
// not starting with '.', by name, each removable. The data partition's own folders share its device
// and the caller keeps one mount per device, so only the drives mounted there count.
std::vector<nanoseam::deviceinfo::BlockMount> writeBufferMounts(const std::string& storageDir);

// The board check's stop (CU-W40-D16-2): S04board writes `root`/run/thimsy/boot/board-stop, the
// card's model on one line, when its family enforces the check and this device does not match. The
// model without its newline, at most 127 bytes; "" when the file is missing or empty.
//
// Only S04board's own file counts (review round 2, P8; CU-REVIEW-47): a process of Nano's user must
// not be able to put a board-stop there on a boot that has none, or the next Nano would show "Wrong
// Device" and power off. The folder is S00base's /run/thimsy/boot, taken only when it is a folder
// (not a link) that `owner` owns and that neither its group nor others may write, so Nano's user can
// neither make the name nor move a file of root's in (root's keys in /run/thimsy/props, which
// nano's group may rename, once could be moved to /run/thimsy/board-stop). The file is taken only
// when it is a regular file (no link is followed, and a FIFO is not waited on) that `owner` owns
// and that neither its group nor others may write. `owner` is root on the device; a test, which is
// not root, passes its own user. "" for anything else.
std::string boardStopModel(const std::string& root, uid_t owner = 0);

}  // namespace deviceinfo
}  // namespace nanolinux
