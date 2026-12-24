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

// The Linux DeviceInfo (DeviceInfo.cpp; CU-DEVINFO) over a fake sysfs tree and a scratch device.json:
// device.json's gpu block, the GPU's and the zones' nodes found by the block or by name, the readings,
// the battery through Power's supply choice, System Information's lines and the storage places.

#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <vector>

#include <cutils/properties.h>

#include "DeviceInfo.h"
#include "compat_test_util.h"

using nanolinux::deviceinfo::GpuBlock;
using nanolinux::deviceinfo::Nodes;
using nanoseam::deviceinfo::BlockMount;
using nanoseam::deviceinfo::BatteryReading;
using nanoseam::deviceinfo::GpuReading;
using nanoseam::deviceinfo::StoragePlace;
using nanoseam::deviceinfo::SystemLines;

namespace {

void mkdirs(const std::string& path) {
    for (size_t i = 1; i <= path.size(); i++) {
        if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0755);
    }
}

void put(const std::string& path, const std::string& text) {
    mkdirs(path.substr(0, path.rfind('/')));
    FILE* f = fopen(path.c_str(), "w");
    ASSERT_TRUE(f != nullptr) << path;
    fputs(text.c_str(), f);
    fclose(f);
}

class DeviceInfoTest : public compat_test::StoreTest {
 protected:
    std::string root() { return dir_ / "root"; }
    std::string devfreq(const std::string& name) { return dir_ / ("root/sys/class/devfreq/" + name); }
    std::string zone(int n) { return dir_ / ("root/sys/class/thermal/thermal_zone" + std::to_string(n)); }
    std::string supply(const std::string& name) { return dir_ / ("root/sys/class/power_supply/" + name); }
    std::string deviceJson() { return dir_ / "device.json"; }

    // A zone of `type` at `milli` millidegrees.
    void addZone(int n, const std::string& type, const std::string& milli) {
        put(zone(n) + "/type", type + "\n");
        put(zone(n) + "/temp", milli + "\n");
    }

    // The RK3566 GPU as Rockchip's BSP kernel shows it: a load attribute "<load>@<Hz>Hz".
    void addRk3566Gpu() {
        put(devfreq("fde60000.gpu/cur_freq"), "400000000\n");
        put(devfreq("fde60000.gpu/available_frequencies"), "200000000 300000000 400000000 600000000 800000000\n");
        put(devfreq("fde60000.gpu/max_freq"), "400000000\n");   // the governor's cap, not the ceiling
        put(devfreq("fde60000.gpu/load"), "45@400000000Hz\n");
    }

    Nodes nodesFor(const std::string& json) {
        put(deviceJson(), json);
        GpuBlock block;
        nanolinux::deviceinfo::readGpuBlock(deviceJson(), &block);
        return nanolinux::deviceinfo::findNodes(root(), block);
    }
};

}  // namespace

TEST_F(DeviceInfoTest, GpuBlockFieldsAreRead) {
    put(deviceJson(), R"({"id": "x", "gpu": {"devfreq": "/sys/class/devfreq/fde60000.gpu",
        "load": "/sys/kernel/debug/mali0/load", "thermal_zone": "gpu-thermal",
        "soc_thermal_zone": "cpu-thermal"}})");
    GpuBlock b;
    ASSERT_TRUE(nanolinux::deviceinfo::readGpuBlock(deviceJson(), &b));
    EXPECT_EQ(b.devfreq, "/sys/class/devfreq/fde60000.gpu");
    EXPECT_EQ(b.load, "/sys/kernel/debug/mali0/load");
    EXPECT_EQ(b.thermalZone, "gpu-thermal");
    EXPECT_EQ(b.socThermalZone, "cpu-thermal");
}

TEST_F(DeviceInfoTest, GpuBlockRefusesPathsOutsideSysAndDotDot) {
    put(deviceJson(), R"({"gpu": {"devfreq": "/proc/devfreq", "load": "/sys/class/../../etc/passwd"}})");
    GpuBlock b;
    ASSERT_TRUE(nanolinux::deviceinfo::readGpuBlock(deviceJson(), &b));
    EXPECT_EQ(b.devfreq, "");
    EXPECT_EQ(b.load, "");
    put(deviceJson(), R"({"gpu": {"devfreq": "fde60000.gpu"}})");
    ASSERT_TRUE(nanolinux::deviceinfo::readGpuBlock(deviceJson(), &b));
    EXPECT_EQ(b.devfreq, "");
}

TEST_F(DeviceInfoTest, NoFileNoJsonOrNoBlockGivesAnEmptyBlock) {
    GpuBlock b;
    b.devfreq = "left over";
    EXPECT_FALSE(nanolinux::deviceinfo::readGpuBlock(dir_ / "missing.json", &b));
    EXPECT_EQ(b.devfreq, "");
    put(deviceJson(), "{ not json");
    EXPECT_FALSE(nanolinux::deviceinfo::readGpuBlock(deviceJson(), &b));
    put(deviceJson(), R"({"id": "x", "gpu": "fde60000"})");
    EXPECT_FALSE(nanolinux::deviceinfo::readGpuBlock(deviceJson(), &b));
    put(deviceJson(), R"({"id": "x"})");
    EXPECT_FALSE(nanolinux::deviceinfo::readGpuBlock(deviceJson(), &b));
}

TEST_F(DeviceInfoTest, TheBlocksNodesAreRead) {
    addRk3566Gpu();
    addZone(0, "soc-thermal", "45500");
    addZone(1, "gpu-thermal", "51000");
    const Nodes n = nodesFor(R"({"gpu": {"devfreq": "/sys/class/devfreq/fde60000.gpu",
        "thermal_zone": "gpu-thermal", "soc_thermal_zone": "soc-thermal"}})");
    EXPECT_EQ(n.devfreqDir, devfreq("fde60000.gpu"));
    EXPECT_EQ(n.hwMaxHz, 800000000LL);   // the highest OPP, not max_freq
    EXPECT_EQ(n.loadFile, devfreq("fde60000.gpu/load"));
    EXPECT_EQ(n.socTemp, zone(0) + "/temp");
    EXPECT_EQ(n.gpuTemp, zone(1) + "/temp");
    const GpuReading g = nanolinux::deviceinfo::readGpu(n);
    EXPECT_EQ(g.curHz, 400000000LL);
    EXPECT_EQ(g.hwMaxHz, 800000000LL);
    EXPECT_EQ(g.loadPct, 45);
    EXPECT_EQ(nanolinux::deviceinfo::readTempC(n.socTemp), 45);
    EXPECT_EQ(nanolinux::deviceinfo::readTempC(n.gpuTemp), 51);
}

TEST_F(DeviceInfoTest, NodesAreFoundByNameWithoutABlock) {
    // H700-like: devfreq for the memory and the GPU, zones out of order, cpu-thermal for the SoC.
    put(devfreq("dmc/cur_freq"), "792000000\n");
    put(devfreq("1800000.gpu/cur_freq"), "432000000\n");
    put(devfreq("1800000.gpu/max_freq"), "648000000\n");
    addZone(10, "gpu-thermal", "48000");
    addZone(2, "cpu-thermal", "52000");
    addZone(1, "ddr-thermal", "40000");
    const Nodes n = nodesFor(R"({"id": "x"})");
    EXPECT_EQ(n.devfreqDir, devfreq("1800000.gpu"));
    EXPECT_EQ(n.hwMaxHz, 648000000LL);   // no available_frequencies: max_freq
    EXPECT_EQ(n.loadFile, "");           // mainline devfreq: no load attribute
    EXPECT_EQ(n.socTemp, zone(2) + "/temp");
    EXPECT_EQ(n.gpuTemp, zone(10) + "/temp");
    const GpuReading g = nanolinux::deviceinfo::readGpu(n);
    EXPECT_EQ(g.curHz, 432000000LL);
    EXPECT_EQ(g.loadPct, -1);   // not read: the gauge keeps what it showed
}

TEST_F(DeviceInfoTest, ADevfreqNamingTheGpuIsTakenWhenNoneEndsInDotGpu) {
    put(devfreq("dmc/cur_freq"), "1\n");
    put(devfreq("mali0/cur_freq"), "2\n");
    EXPECT_EQ(nodesFor("{}").devfreqDir, devfreq("mali0"));
}

TEST_F(DeviceInfoTest, SocZonesAreTriedInTheListsOrder) {
    addZone(0, "cpu-thermal", "60000");
    addZone(3, "soc-thermal", "50000");   // soc-thermal comes first in kSocZoneTypes
    EXPECT_EQ(nodesFor("{}").socTemp, zone(3) + "/temp");
}

TEST_F(DeviceInfoTest, ABlockZoneTypeWinsAndAMissingOneFallsBack) {
    addZone(0, "gpu-thermal", "40000");
    addZone(1, "ve-thermal", "41000");
    EXPECT_EQ(nodesFor(R"({"gpu": {"thermal_zone": "ve-thermal"}})").gpuTemp, zone(1) + "/temp");
    EXPECT_EQ(nodesFor(R"({"gpu": {"thermal_zone": "no-such-thermal"}})").gpuTemp, zone(0) + "/temp");
}

TEST_F(DeviceInfoTest, ABlockDevfreqThatIsNotThereFallsBackToTheName) {
    put(devfreq("fde60000.gpu/cur_freq"), "300000000\n");
    const Nodes n = nodesFor(R"({"gpu": {"devfreq": "/sys/class/devfreq/ff9a0000.gpu"}})");
    EXPECT_EQ(n.devfreqDir, devfreq("fde60000.gpu"));
}

TEST_F(DeviceInfoTest, TheBlocksLoadFileIsReadAndClamped) {
    put(devfreq("fde60000.gpu/cur_freq"), "300000000\n");
    put(root() + "/sys/kernel/gpu/gpu_busy", "130\n");
    const Nodes n = nodesFor(R"({"gpu": {"load": "/sys/kernel/gpu/gpu_busy"}})");
    EXPECT_EQ(n.loadFile, root() + "/sys/kernel/gpu/gpu_busy");
    EXPECT_EQ(nanolinux::deviceinfo::readGpu(n).loadPct, 100);
    put(root() + "/sys/kernel/gpu/gpu_busy", "-4\n");
    EXPECT_EQ(nanolinux::deviceinfo::readGpu(n).loadPct, 0);
}

TEST_F(DeviceInfoTest, NothingThereReadsAsNotRead) {
    const Nodes n = nodesFor("{}");
    EXPECT_EQ(n.devfreqDir, "");
    EXPECT_EQ(n.hwMaxHz, 0LL);
    const GpuReading g = nanolinux::deviceinfo::readGpu(n);
    EXPECT_EQ(g.curHz, 0LL);
    EXPECT_EQ(g.hwMaxHz, 0LL);
    EXPECT_EQ(g.loadPct, -1);
    EXPECT_EQ(nanolinux::deviceinfo::readTempC(n.socTemp), 0);
    EXPECT_EQ(nanolinux::deviceinfo::readTempC(n.gpuTemp), 0);
    EXPECT_EQ(nanolinux::deviceinfo::readTempC(""), 0);
}

TEST_F(DeviceInfoTest, TheBatteryIsPowersSupplyWithItsVoltageAndCurrent) {
    put(supply("ac/type"), "Mains\n");
    put(supply("ac/online"), "0\n");
    put(supply("rk817-battery/type"), "Battery\n");
    put(supply("rk817-battery/capacity"), "76\n");
    put(supply("rk817-battery/status"), "Charging\n");
    put(supply("rk817-battery/voltage_now"), "3912000\n");
    put(supply("rk817-battery/current_now"), "-512000\n");
    BatteryReading b = nanolinux::deviceinfo::readBattery(root());
    EXPECT_EQ(b.percent, 76);
    EXPECT_TRUE(b.statusKnown);
    EXPECT_TRUE(b.charging);
    EXPECT_EQ(b.microvolts, 3912000LL);
    EXPECT_EQ(b.microamps, -512000LL);
    put(supply("rk817-battery/status"), "Discharging\n");
    EXPECT_FALSE(nanolinux::deviceinfo::readBattery(root()).charging);
}

// The RK3566 handhelds' battery as Linux 7.3.5's rk817_charger shows it: averages only, so the Control
// Center's watts stood at 0.0.
TEST_F(DeviceInfoTest, ABatteryWithOnlyAveragesGivesThem) {
    put(supply("battery/type"), "Battery\n");
    put(supply("battery/present"), "1\n");
    put(supply("battery/capacity"), "76\n");
    put(supply("battery/status"), "Discharging\n");
    put(supply("battery/voltage_avg"), "3801000\n");
    put(supply("battery/current_avg"), "-640000\n");
    BatteryReading b = nanolinux::deviceinfo::readBattery(root());
    EXPECT_EQ(b.microvolts, 3801000LL);
    EXPECT_EQ(b.microamps, -640000LL);
    // A driver with both: the present values.
    put(supply("battery/voltage_now"), "3790000\n");
    put(supply("battery/current_now"), "-655000\n");
    b = nanolinux::deviceinfo::readBattery(root());
    EXPECT_EQ(b.microvolts, 3790000LL);
    EXPECT_EQ(b.microamps, -655000LL);
}

// The zones of the RK3566's own device tree (Linux 7.3.5, rk356x-base.dtsi): there is no soc-thermal.
TEST_F(DeviceInfoTest, TheRk3566sZonesAreFoundWithoutABlock) {
    addZone(0, "cpu-thermal", "47222");
    addZone(1, "gpu-thermal", "46111");
    const Nodes n = nodesFor(R"({"id": "anbernic-rg-arc-d"})");
    EXPECT_EQ(nanolinux::deviceinfo::readTempC(n.socTemp), 47);
    EXPECT_EQ(nanolinux::deviceinfo::readTempC(n.gpuTemp), 46);
}

TEST_F(DeviceInfoTest, ABatteryWithoutStatusChargesWhenAChargerIsOnline) {
    put(supply("usb/type"), "USB\n");
    put(supply("usb/online"), "1\n");
    put(supply("BAT0/type"), "Battery\n");
    put(supply("BAT0/capacity"), "50\n");
    const BatteryReading b = nanolinux::deviceinfo::readBattery(root());
    EXPECT_TRUE(b.statusKnown);
    EXPECT_TRUE(b.charging);
    EXPECT_EQ(b.microvolts, 0LL);   // no voltage_now
    EXPECT_EQ(b.microamps, 0LL);
}

TEST_F(DeviceInfoTest, NoBatteryReadsAsNotRead) {
    put(supply("usb/type"), "USB\n");
    const BatteryReading b = nanolinux::deviceinfo::readBattery(root());
    EXPECT_EQ(b.percent, -1);
    EXPECT_FALSE(b.statusKnown);
}

TEST_F(DeviceInfoTest, TheOsLineLeavesOutWhatIsNotKnown) {
    EXPECT_EQ(nanolinux::deviceinfo::osLine("0.1.0", "6.6.30"), "Thimsy Base 0.1.0, Linux 6.6.30");
    EXPECT_EQ(nanolinux::deviceinfo::osLine("", "6.6.30"), "Thimsy Base, Linux 6.6.30");
    EXPECT_EQ(nanolinux::deviceinfo::osLine("0.1.0", ""), "Thimsy Base 0.1.0");
    EXPECT_EQ(nanolinux::deviceinfo::osLine("", ""), "Thimsy Base");
}

TEST_F(DeviceInfoTest, SystemLinesComeFromTheImagesProperties) {
    ASSERT_EQ(property_set("ro.thimsy.build.version", "0.1.0-alpha1"), 0);   // 20-build-props.sh
    ASSERT_EQ(property_set("ro.thimsy.build.date", "2026-12-07T12:00:00Z"), 0);
    ASSERT_EQ(property_set("ro.thimsy.kernel", "6.6.30-thimsy"), 0);          // thimsy-prop boot
    ASSERT_EQ(property_set("ro.thimsy.serial", "a1b2c3d4e5f60708"), 0);
    ASSERT_EQ(property_set("ro.serialno", "android-only"), 0);   // Android's names are not read
    const SystemLines s = nanolinux::deviceinfo::systemLines();
    EXPECT_STREQ(s.osHeading, "Version");
    EXPECT_EQ(s.osLine, "Thimsy Base 0.1.0-alpha1, Linux 6.6.30-thimsy");
    EXPECT_EQ(s.buildDate, "2026-12-07T12:00:00Z");
    EXPECT_EQ(s.serial, "a1b2c3d4e5f60708");
    EXPECT_EQ(s.securityPatch, "");
}

TEST_F(DeviceInfoTest, StoragePlacesAreTheDataPartitionAndAMountedGamesDrive) {
    const std::string data = dir_ / "storage";
    mkdirs(data + "/9602-C755");
    std::vector<StoragePlace> p = nanolinux::deviceinfo::storagePlaces(data, "");
    ASSERT_EQ(p.size(), 1u);
    EXPECT_STREQ(p[0].heading, "System Storage");
    EXPECT_EQ(p[0].path, data);
    // A drive that is out leaves its folder on the data partition: the same filesystem, left out.
    EXPECT_EQ(nanolinux::deviceinfo::storagePlaces(data, data + "/9602-C755").size(), 1u);
    EXPECT_EQ(nanolinux::deviceinfo::storagePlaces(data, data).size(), 1u);
    EXPECT_EQ(nanolinux::deviceinfo::storagePlaces(data, dir_ / "missing").size(), 1u);
    // A mount of its own (procfs stands in for the drive: another filesystem than the scratch folder).
    p = nanolinux::deviceinfo::storagePlaces(data, "/proc");
    ASSERT_EQ(p.size(), 2u);
    EXPECT_STREQ(p[1].heading, "Games");
    EXPECT_EQ(p[1].path, "/proc");
}

// The MTP write buffer's mounts (CU-W40-C1): the data partition first, then each folder of it by name,
// removable; dot entries are not looked at, and a missing folder leaves the data partition alone.
TEST_F(DeviceInfoTest, WriteBufferMountsAreTheDataPartitionThenItsFolders) {
    const std::string data = dir_ / "storage";
    mkdirs(data + "/9602-C755");
    mkdirs(data + "/.config");
    mkdirs(data + "/1A2B-3C4D");
    std::vector<BlockMount> m = nanolinux::deviceinfo::writeBufferMounts(data);
    ASSERT_EQ(m.size(), 3u);
    EXPECT_EQ(m[0].path, data);
    EXPECT_FALSE(m[0].removable);
    EXPECT_EQ(m[1].path, data + "/1A2B-3C4D");
    EXPECT_TRUE(m[1].removable);
    EXPECT_EQ(m[2].path, data + "/9602-C755");
    EXPECT_TRUE(m[2].removable);
    m = nanolinux::deviceinfo::writeBufferMounts(dir_ / "missing");
    ASSERT_EQ(m.size(), 1u);
    EXPECT_FALSE(m[0].removable);
}

// The board check's stop (CU-W40-D16-2): S04board's board-stop file names the card's model; none, or
// an empty one, lets the card run. The file's owner is the test's own user here, as root is
// S04board's on the device (the next test).
TEST_F(DeviceInfoTest, BoardStopIsTheModelS04boardWrote) {
    const uid_t me = geteuid();
    const std::string stop = root() + "/run/thimsy/boot/board-stop";
    // As S04board writes it: root's umask there leaves 0644, whatever this test's is, in S00base's
    // folder, 0755.
    const auto write = [&](const std::string& text) {
        put(stop, text);
        ASSERT_EQ(chmod(stop.c_str(), 0644), 0);
        ASSERT_EQ(chmod((root() + "/run/thimsy/boot").c_str(), 0755), 0);
    };
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "");
    write("Anbernic RG ARC-D\n");
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "Anbernic RG ARC-D");
    write("Anbernic RG ARC-D  \r\nsecond line\n");
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "Anbernic RG ARC-D");
    write(std::string(300, 'm'));
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), std::string(127, 'm'));
    write("");
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "");
}

// Review round 2, P8: /run/thimsy is root:nano 1775, so a process of Nano's user can put a
// board-stop there on a boot whose check passed, and the next Nano showed "Wrong Device" and powered
// off. Only S04board's own file is taken: a regular file its user (root on the device, the default)
// owns and no one else may write, with no link followed, in its user's folder /run/thimsy/boot that
// no one else may write (CU-REVIEW-47: a file of root's that nano could rename in was taken).
TEST_F(DeviceInfoTest, BoardStopIsTakenOnlyFromItsOwnersOwnFile) {
    const uid_t me = geteuid();
    const std::string boot = root() + "/run/thimsy/boot";
    const std::string stop = boot + "/board-stop";
    put(stop, "Anbernic RG ARC-D\n");
    ASSERT_EQ(chmod(stop.c_str(), 0644), 0);
    ASSERT_EQ(chmod(boot.c_str(), 0755), 0);
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "Anbernic RG ARC-D");
    // Another user's file (here: the file is this user's, and the owner asked for is another), which
    // is what a file made by Nano's user is to the device's check for root.
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me + 1), "");
    if (me != 0) {
        EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root()), "");   // the device's default: root
    }
    // The owner's file, but one its group or anyone may write: root's keys in /run/thimsy/props are
    // such files, and Nano's user can write one and move it here.
    for (mode_t mode : {0664, 0646, 0666}) {
        ASSERT_EQ(chmod(stop.c_str(), mode), 0);
        EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "") << mode;
    }
    ASSERT_EQ(chmod(stop.c_str(), 0444), 0);   // S04board's file read-only is still its file
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "Anbernic RG ARC-D");
    // A link to a file that would pass is not followed.
    const std::string real = root() + "/run/thimsy/elsewhere";
    ASSERT_EQ(rename(stop.c_str(), real.c_str()), 0);
    ASSERT_EQ(symlink(real.c_str(), stop.c_str()), 0);
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "");
    ASSERT_EQ(unlink(stop.c_str()), 0);
    // Neither a folder nor a FIFO is a stop, and a FIFO with no writer is not waited on.
    ASSERT_EQ(mkdir(stop.c_str(), 0755), 0);
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "");
    ASSERT_EQ(rmdir(stop.c_str()), 0);
    ASSERT_EQ(mkfifo(stop.c_str(), 0644), 0);
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "");
    ASSERT_EQ(unlink(stop.c_str()), 0);
    // The owner's file in a folder others may write to, where it may have been moved in: not taken.
    put(stop, "Anbernic RG ARC-D\n");
    ASSERT_EQ(chmod(stop.c_str(), 0644), 0);
    for (mode_t mode : {0775, 0757, 01777}) {
        ASSERT_EQ(chmod(boot.c_str(), mode), 0);
        EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "") << mode;
    }
    ASSERT_EQ(chmod(boot.c_str(), 0755), 0);
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "Anbernic RG ARC-D");
    // The folder is not followed through a link, even to a folder that would pass.
    const std::string bootReal = root() + "/run/thimsy/boot-real";
    ASSERT_EQ(rename(boot.c_str(), bootReal.c_str()), 0);
    ASSERT_EQ(symlink(bootReal.c_str(), boot.c_str()), 0);
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "");
    ASSERT_EQ(unlink(boot.c_str()), 0);
    // The old place, /run/thimsy/board-stop, is not read at all.
    const std::string old = root() + "/run/thimsy/board-stop";
    ASSERT_EQ(rename((bootReal + "/board-stop").c_str(), old.c_str()), 0);
    ASSERT_EQ(rename(bootReal.c_str(), boot.c_str()), 0);
    EXPECT_EQ(nanolinux::deviceinfo::boardStopModel(root(), me), "");
}
