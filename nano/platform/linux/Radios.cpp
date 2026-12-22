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

// Linux's radios (platform/seams/Radios.h), through the platform's SystemActions: each switch is
// written at once and its script runs on the actions' own worker, in the order asked
// (actions/SystemActions.h). A switch is turned only when it is not already there: D30net start is
// not idempotent (a second wpa_supplicant fails on the control socket).

#define LOG_TAG "ThimsyRadios"

#include "platform/seams/Radios.h"

#include <string.h>

#include <mutex>
#include <string>

#include <cutils/properties.h>
#include <log/log.h>

#include "SysSeams.h"

namespace nanoseam {
namespace radios {

namespace {

using namespace nanolinux::sysseams;

// One radio change at a time: the reset and airplane mode read the switches, then turn them.
std::mutex gMu;

std::string getProp(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    return v;
}

bool switchOn(const char* key) {
    return getProp(key) == "1";
}

// device.json's "bluetooth" (thimsy-prop boot), as the settings dispatcher reads it.
bool deviceHasBluetooth() {
    return getProp(kDeviceBluetoothKey) == "true";
}

}  // namespace

void resetRadios() {
    std::lock_guard<std::mutex> lock(gMu);
    nanoplat::SystemActions* a = actions();
    if (a == nullptr) return;
    const bool bt = deviceHasBluetooth();
    if (switchOn(kWifiSwitchKey)) a->setWifiEnabled(false);
    if (bt && switchOn(kBluetoothSwitchKey)) a->setBluetoothEnabled(false);
    sleepMs(500);
    a->setWifiEnabled(true);
    if (bt) a->setBluetoothEnabled(true);
    ALOGI("radios reset (Wi-Fi%s)", bt ? " and Bluetooth" : "");
}

void setAirplaneMode(bool on) {
    std::lock_guard<std::mutex> lock(gMu);
    nanoplat::SystemActions* a = actions();
    const bool bt = deviceHasBluetooth();
    if (on) {
        if (property_set(kAirplaneKey, "1") != 0) ALOGE("could not write %s", kAirplaneKey);
        // Already on (the remembered states are set): keep what was on before it, change nothing.
        if (!getProp(kAirplaneWifiKey).empty()) return;
        const bool wifiOn = switchOn(kWifiSwitchKey);
        const bool btOn = bt && switchOn(kBluetoothSwitchKey);
        // The radios first, as the boot scripts do: the remembered states say "done", here and at the
        // next boot, so an end between the two must not leave them set with the radios still on.
        if (a != nullptr) {
            if (wifiOn) a->setWifiEnabled(false);
            if (btOn) a->setBluetoothEnabled(false);
        }
        property_set(kAirplaneWifiKey, wifiOn ? "1" : "0");
        property_set(kAirplaneBluetoothKey, btOn ? "1" : "0");
        ALOGI("airplane mode on (Wi-Fi was %s, Bluetooth %s)", wifiOn ? "on" : "off", btOn ? "on" : "off");
        return;
    }
    if (property_set(kAirplaneKey, "0") != 0) ALOGE("could not write %s", kAirplaneKey);
    const std::string wifiWas = getProp(kAirplaneWifiKey);
    const std::string btWas = getProp(kAirplaneBluetoothKey);
    if (wifiWas.empty() && btWas.empty()) return;   // not on: nothing to give back
    // Cleared first, so a second call gives nothing back twice.
    property_set(kAirplaneWifiKey, "");
    property_set(kAirplaneBluetoothKey, "");
    if (a != nullptr) {
        if (wifiWas == "1" && !switchOn(kWifiSwitchKey)) a->setWifiEnabled(true);
        if (btWas == "1" && bt && !switchOn(kBluetoothSwitchKey)) a->setBluetoothEnabled(true);
    }
    ALOGI("airplane mode off");
}

}  // namespace radios
}  // namespace nanoseam
