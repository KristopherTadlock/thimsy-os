// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The power supplies (core/Supply.h) from a fake /sys/class/power_supply under a temporary root.
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "core/Supply.h"
#include "gtest/gtest.h"

using namespace thimsy::charge;

namespace {

void removeTree(const std::string& path) {
    struct stat st;
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        if (DIR* d = opendir(path.c_str())) {
            while (struct dirent* e = readdir(d)) {
                if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
                removeTree(path + "/" + e->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

void makeDirs(const std::string& path) {
    std::string cur;
    size_t i = 0;
    while (i <= path.size()) {
        const size_t j = path.find('/', i);
        cur = path.substr(0, j == std::string::npos ? path.size() : j);
        if (!cur.empty()) mkdir(cur.c_str(), 0755);
        if (j == std::string::npos) break;
        i = j + 1;
    }
}

class Root {
 public:
    Root() {
        const char* t = getenv("TMPDIR");
        std::string tmpl = std::string(t && *t ? t : "/tmp") + "/thimsy-charge-test-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        if (mkdtemp(buf.data())) path = buf.data();
    }
    ~Root() {
        if (!path.empty()) removeTree(path);
    }
    void supply(const std::string& name, const std::string& type, const std::map<std::string, std::string>& attrs) {
        const std::string dir = path + "/sys/class/power_supply/" + name;
        makeDirs(dir);
        std::ofstream(dir + "/type") << type << "\n";
        for (const auto& kv : attrs) std::ofstream(dir + "/" + kv.first) << kv.second << "\n";
    }
    std::string path;
};

}  // namespace

TEST(Supply, TheBatteryAndTheCharger) {
    Root r;
    ASSERT_FALSE(r.path.empty());
    r.supply("battery", "Battery", {{"capacity", "57"}, {"status", "Charging"}, {"present", "1"}});
    r.supply("ac", "Mains", {{"online", "1"}});
    const Reading s = readSupply(r.path);
    EXPECT_TRUE(s.batteryFound);
    EXPECT_EQ(s.percent, 57);
    EXPECT_EQ(s.status, "Charging");
    EXPECT_TRUE(s.online);
    EXPECT_TRUE(s.known());
}

TEST(Supply, NoBatteryYetIsUnknownButThePowerIsSeen) {
    Root r;
    r.supply("usb", "USB", {{"online", "2"}});   // a PD source on some drivers
    const Reading s = readSupply(r.path);
    EXPECT_FALSE(s.batteryFound);
    EXPECT_FALSE(s.known());
    EXPECT_TRUE(s.online);
    // Nothing at all: no power_supply folder.
    Root empty;
    const Reading e = readSupply(empty.path);
    EXPECT_FALSE(e.batteryFound);
    EXPECT_FALSE(e.online);
}

TEST(Supply, ThePadsBatteryAndAnAbsentOneAreNotTheConsoles) {
    Root r;
    r.supply("a-pad", "Battery", {{"capacity", "90"}, {"scope", "Device"}, {"status", "Charging"}});
    r.supply("b-empty", "Battery", {{"present", "0"}, {"capacity", "0"}});
    r.supply("c-battery", "Battery", {{"capacity", "12"}, {"status", "Discharging"}});
    r.supply("usb", "USB", {{"online", "0"}});
    const Reading s = readSupply(r.path);
    EXPECT_EQ(s.percent, 12);
    EXPECT_EQ(s.status, "Discharging");
    EXPECT_FALSE(s.online);
}

// RK817's driver tells of the pulled cable before it reads the battery's new status, and of nothing after:
// the 10 s to the power-off count from here, not from the next 30 s read.
TEST(Supply, APulledChargerIsOutWhateverTheBatteryStillSays) {
    for (const char* status : {"Charging", "Full"}) {
        Root r;
        r.supply("battery", "Battery", {{"capacity", "60"}, {"status", status}});
        r.supply("rk817-charger", "USB", {{"online", "0"}});
        EXPECT_FALSE(readSupply(r.path).online) << status;
        r.supply("usb2", "USB", {{"online", "1"}});   // another one is in
        EXPECT_TRUE(readSupply(r.path).online) << status;
    }
    // A charger whose online cannot be read says nothing: the battery's word counts.
    Root r;
    r.supply("battery", "Battery", {{"capacity", "60"}, {"status", "Charging"}});
    r.supply("ac", "Mains", {});
    EXPECT_TRUE(readSupply(r.path).online);
}

TEST(Supply, TheLevelFromChargeOrEnergyWhenNoCapacity) {
    Root r;
    r.supply("battery", "Battery", {{"charge_now", "1500000"}, {"charge_full", "3000000"}, {"status", "Full"}});
    Reading s = readSupply(r.path);
    EXPECT_EQ(s.percent, 50);
    EXPECT_TRUE(s.online);   // Full: on outside power
    Root r2;
    r2.supply("BAT0", "Battery", {{"energy_now", "9"}, {"energy_full", "10"}});
    s = readSupply(r2.path);
    EXPECT_EQ(s.percent, 90);
    Root r3;
    r3.supply("battery", "Battery", {{"capacity", "130"}});
    EXPECT_EQ(readSupply(r3.path).percent, 100);
    Root r4;
    r4.supply("battery", "Battery", {{"capacity", "x"}});
    EXPECT_EQ(readSupply(r4.path).percent, -1);
    EXPECT_FALSE(readSupply(r4.path).known());
}
