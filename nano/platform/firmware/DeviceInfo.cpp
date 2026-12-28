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

// The firmware DeviceInfo (platform/seams/DeviceInfo.h; CU-DEVINFO): the properties
// NanoMenuSettings.cpp's buildSysInfoBody read and the sysfs nodes NanoControlCenter.cpp's poll read
// before the seam, moved here with the same paths, defaults and rules (ccReadGpu, ccThermal,
// ccReadBattery).

#include "platform/seams/DeviceInfo.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

#include <string>
#include <vector>

#include <cutils/properties.h>

namespace nanoseam {
namespace deviceinfo {
namespace {

std::string prop(const char* key) {
    char buf[PROPERTY_VALUE_MAX] = {};
    property_get(key, buf, "");
    return std::string(buf);
}

int readIntFile(const char* path, int def) {
    FILE* f = fopen(path, "r");
    if (!f) return def;
    int v = def;
    if (fscanf(f, "%d", &v) != 1) v = def;
    fclose(f);
    return v;
}

long long readLLFile(const char* path, long long def) {
    FILE* f = fopen(path, "r");
    if (!f) return def;
    long long v = def;
    if (fscanf(f, "%lld", &v) != 1) v = def;
    fclose(f);
    return v;
}

// The thermal zone typed wantType, in whole degrees; 0 when none (the Control Center's ccThermal).
int thermalC(const char* wantType) {
    for (int z = 0; z < 12; z++) {
        char tp[96], vp[96];
        snprintf(tp, sizeof(tp), "/sys/class/thermal/thermal_zone%d/type", z);
        FILE* f = fopen(tp, "r");
        if (!f) continue;
        char type[64] = {};
        if (fgets(type, sizeof(type), f)) { char* nl = strchr(type, '\n'); if (nl) *nl = 0; }
        fclose(f);
        if (strcmp(type, wantType) == 0) {
            snprintf(vp, sizeof(vp), "/sys/class/thermal/thermal_zone%d/temp", z);
            return readIntFile(vp, 0) / 1000;
        }
    }
    return 0;
}

}  // namespace

SystemLines systemLines() {
    SystemLines s;
    s.osHeading = "Android Version";
    const std::string rel = prop("ro.build.version.release");
    const std::string inc = prop("ro.build.version.incremental");
    s.osLine = "Android " + (rel.empty() ? std::string("-") : rel);
    if (!inc.empty()) s.osLine += "  (" + inc + ")";
    s.securityPatch = prop("ro.build.version.security_patch");
    s.buildDate = prop("ro.build.date");
    s.serial = prop("ro.serialno");
    if (s.serial.empty()) s.serial = prop("ro.boot.serialno");
    return s;
}

// The userdata (/data) partition is the meaningful free space.
std::vector<StoragePlace> storagePlaces() {
    StoragePlace data;
    data.heading = "System Storage";
    data.path = "/data";
    return {data};
}

// NanoMenuMtp.cpp's wbufFindDisks before the seam (CU-W40-C1).
std::vector<BlockMount> writeBufferMounts() {
    std::vector<BlockMount> out;
    out.push_back({"/data", false});
    for (const char* root : {"/mnt/media_rw", "/mnt/expand"}) {
        DIR* dir = opendir(root);
        if (!dir) continue;
        while (dirent* e = readdir(dir)) {
            if (e->d_name[0] == '.') continue;
            out.push_back({std::string(root) + "/" + e->d_name, true});
        }
        closedir(dir);
    }
    return out;
}

GpuReading readGpu() {
    GpuReading g;
    g.curHz = readLLFile("/sys/class/devfreq/fde60000.gpu/cur_freq", 0);
    // The gauge is clock against the HARDWARE ceiling (the highest OPP), not max_freq: that is
    // the governor cap the performance mode sets (400 MHz under Stock on the Plus), so a GPU
    // pinned at its cap would read as a full ring in Stock and a half ring in Max. The OPP table
    // is fixed, so read it once.
    static long long sHwMax = 0;
    if (sHwMax <= 0) {
        if (FILE* f = fopen("/sys/class/devfreq/fde60000.gpu/available_frequencies", "r")) {
            long long v;
            while (fscanf(f, "%lld", &v) == 1) if (v > sHwMax) sHwMax = v;
            fclose(f);
        }
        if (sHwMax <= 0) sHwMax = readLLFile("/sys/class/devfreq/fde60000.gpu/max_freq", 900000000);
    }
    g.hwMaxHz = sHwMax;
    FILE* f = fopen("/sys/class/devfreq/fde60000.gpu/load", "r");
    if (f) {
        int pct = 0;
        if (fscanf(f, "%d", &pct) == 1) g.loadPct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
        fclose(f);
    }
    return g;
}

int socTempC() {
    return thermalC("soc-thermal");
}

int gpuTempC() {
    return thermalC("gpu-thermal");
}

BatteryReading readBattery() {
    BatteryReading b;
    b.percent = readIntFile("/sys/class/power_supply/battery/capacity", -1);
    b.microvolts = readLLFile("/sys/class/power_supply/battery/voltage_now", 0);
    b.microamps = readLLFile("/sys/class/power_supply/battery/current_now", 0);
    FILE* f = fopen("/sys/class/power_supply/battery/status", "r");
    if (f) {
        char s[32] = {};
        if (fgets(s, sizeof(s), f)) {
            b.statusKnown = true;
            b.charging = (strncmp(s, "Charging", 8) == 0 || strncmp(s, "Full", 4) == 0);
        }
        fclose(f);
    }
    return b;
}

// Android's own boot loader and system are the device's: nothing to stop (CU-W40-D16-2).
std::string boardStopModel() {
    return std::string();
}

bool olderEqInFastMixer() {
    return true;
}

}  // namespace deviceinfo
}  // namespace nanoseam
