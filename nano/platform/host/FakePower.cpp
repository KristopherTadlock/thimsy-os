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

// The host's fake power (FakePower.h).

#include "FakePower.h"

#include <memory>
#include <mutex>
#include <string>

#include <cutils/properties.h>

#include "HostControl.h"
#include "platform/linux/SessionKeyWatch.h"

namespace nanohost {

namespace {

std::mutex gMu;
PowerRecord gRecord;          // guarded by gMu
int gBatteryPercent = -1;     // guarded by gMu
bool gBatteryCharging = false;
bool gUsbOnline = false;      // guarded by gMu
bool gAcOnline = false;
bool gFileTransfer = false;   // guarded by gMu
const char kPowerLongKey[] = "sys.thimsy.key.power_long";
const char kShutdownStartedKey[] = "sys.thimsy.shutdown_started";
const char kShutdownRestartKey[] = "sys.thimsy.shutdown_restart";

class FakePower : public nanoplat::Power {
 public:
    FakePower() {
        std::lock_guard<std::mutex> lock(gMu);
        gRecord = PowerRecord();
    }

    void readBattery(int& percent, bool& charging) override {
        std::lock_guard<std::mutex> lock(gMu);
        gRecord.batteryReads++;
        if (gBatteryPercent < 0) return;
        percent = gBatteryPercent;
        charging = gBatteryCharging;
    }

    bool setBrightnessViaHal(int level) override {
        std::lock_guard<std::mutex> lock(gMu);
        gRecord.halCalls++;
        gRecord.halLevel = level;
        return false;
    }

    void mirrorBrightness(int level) override {
        {
            std::lock_guard<std::mutex> lock(gMu);
            gRecord.mirrors++;
            gRecord.mirrorLevel = level;
        }
        event("power", "\"op\":\"mirror\",\"level\":" + std::to_string(level));
    }

    int savedBrightness() override {
        std::lock_guard<std::mutex> lock(gMu);
        gRecord.savedReads++;
        return -1;
    }

    void powerAction(const char* action) override {
        const std::string a = action ? action : "";
        {
            std::lock_guard<std::mutex> lock(gMu);
            gRecord.actions.push_back(a);
        }
        event("power", "\"op\":\"action\",\"action\":" + jsonQuote(a));
    }

    Supplies supplies() override {
        std::lock_guard<std::mutex> lock(gMu);
        gRecord.supplyReads++;
        Supplies s;
        s.usbOnline = gUsbOnline;
        s.acOnline = gAcOnline;
        s.capacityKnown = gBatteryPercent >= 0;
        s.capacity = gBatteryPercent >= 0 ? gBatteryPercent : 0;
        return s;
    }

    bool usbOnline() override {
        std::lock_guard<std::mutex> lock(gMu);
        gRecord.supplyReads++;
        return gUsbOnline;
    }

    bool externalPower() override {
        std::lock_guard<std::mutex> lock(gMu);
        gRecord.supplyReads++;
        return gUsbOnline || gAcOnline || (gBatteryPercent >= 0 && gBatteryCharging);
    }

    void setScreenHold(bool overlay, bool hold) override {
        {
            std::lock_guard<std::mutex> lock(gMu);
            gRecord.screenHolds.push_back(std::string(overlay ? "overlay " : "home ") + (hold ? "1" : "0"));
        }
        event("power", std::string("\"op\":\"screen_hold\",\"overlay\":") + (overlay ? "true" : "false") +
                           ",\"hold\":" + (hold ? "true" : "false"));
    }

    void setOwnTimeout(bool own) override {
        {
            std::lock_guard<std::mutex> lock(gMu);
            gRecord.ownTimeouts.push_back(own ? "1" : "0");
        }
        event("power", std::string("\"op\":\"own_timeout\",\"own\":") + (own ? "true" : "false"));
    }

    bool fileTransferActive() override {
        std::lock_guard<std::mutex> lock(gMu);
        gRecord.transferReads++;
        return gFileTransfer;
    }

    // Linux's watches over the session's keys (SessionKeyWatch.h): the first call only records the
    // count, each later change is one hold, and each key is read only when its serial moves.
    bool takePowerHold() override {
        if (!powerHold_.take()) return false;
        std::lock_guard<std::mutex> lock(gMu);
        gRecord.powerHolds++;
        return true;
    }

    bool shutdownStarted() override { return shutdownStarted_.on(); }
    bool shutdownRestarts() override { return shutdownRestart_.on(); }

 private:
    nanolinux::sessionkeys::CountWatch powerHold_{kPowerLongKey};
    nanolinux::sessionkeys::FlagWatch shutdownStarted_{kShutdownStartedKey};
    nanolinux::sessionkeys::FlagWatch shutdownRestart_{kShutdownRestartKey};
};

}  // namespace

void setFakeBattery(int percent, bool charging) {
    std::lock_guard<std::mutex> lock(gMu);
    gBatteryPercent = percent < 0 ? -1 : (percent > 100 ? 100 : percent);
    gBatteryCharging = charging;
}

void setFakeSupplies(bool usbOnline, bool acOnline) {
    std::lock_guard<std::mutex> lock(gMu);
    gUsbOnline = usbOnline;
    gAcOnline = acOnline;
}

void setFakeFileTransfer(bool active) {
    std::lock_guard<std::mutex> lock(gMu);
    gFileTransfer = active;
}

void setFakePowerHoldCount(long count) { property_set(kPowerLongKey, std::to_string(count).c_str()); }

void setFakeShutdownStarted(bool started) { property_set(kShutdownStartedKey, started ? "1" : "0"); }

std::unique_ptr<nanoplat::Power> createFakePower() {
    return std::unique_ptr<nanoplat::Power>(new FakePower);
}

PowerRecord powerRecord() {
    std::lock_guard<std::mutex> lock(gMu);
    return gRecord;
}

}  // namespace nanohost
