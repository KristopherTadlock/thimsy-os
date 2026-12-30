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

// The host's nanoplat::Power and nanoplat::SystemActions (docs/linux/IMPLEMENTATION.md B.6, D.3,
// G7-power): fakes that record what Nano asked and change nothing.
//
// FakePower: readBattery reports the battery set with setFakeBattery (none by default, so Nano's
// values stay unknown, as with no health source); setBrightnessViaHal returns false (no HAL);
// savedBrightness returns -1 (nothing recorded: Nano boots on persist.gammaos.nano.brightness).
// Each mirrorBrightness and powerAction is also a {"ev":"power"} event: "op" is "mirror" (with
// "level") or "action" (with "action"), so a scenario can assert that a menu's Power Off asked for
// "shutdown". The charger reads (supplies, usbOnline, externalPower; W37-storage) report the chargers
// set with setFakeSupplies (none by default) and the battery's charge; outside power is a charger
// online or a charging battery. They are counted, not sent as events (the USB-C and dock looks ask
// once a second). The screen timeout's calls (W37-screen) are recorded too: each setScreenHold as
// "home 1", "overlay 0" and so on, each setOwnTimeout as "1" or "0", and each is a {"ev":"power"}
// event, "op" "screen_hold" (with "overlay" and "hold") or "own_timeout" (with "own").
// fileTransferActive reports what setFakeFileTransfer set (false by default).
// takePowerHold, shutdownStarted and shutdownRestarts read the session's keys (sys.thimsy.key.power_long,
// sys.thimsy.shutdown_started and sys.thimsy.shutdown_restart) through Linux's own watches (platform/linux/SessionKeyWatch.h), so a
// scenario drives them with set_prop; the first takePowerHold call only records the count, each
// later change is reported once, and a key is read only when its serial moves.
// setFakePowerHoldCount and setFakeShutdownStarted write those keys for the unit tests.
//
// FakeActions: each call is one line of actionsRecord() and one {"ev":"action","call":...} event:
// "wifi on", "wifi off", "forget <id>", "bt on", "bt off", "bt connect <mac>", "time 12h",
// "time 24h", "zone <id>".
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "NanoPlatform.h"

namespace nanohost {

struct PowerRecord {
    int batteryReads = 0;
    int halCalls = 0, halLevel = -1;     // setBrightnessViaHal: calls and the last level
    int mirrors = 0, mirrorLevel = -1;   // mirrorBrightness: calls and the last level
    int savedReads = 0;
    int supplyReads = 0;                 // supplies, usbOnline and externalPower: calls
    std::vector<std::string> actions;    // powerAction's actions, in order
    std::vector<std::string> screenHolds;  // setScreenHold: "home 1", "overlay 0", ..., in order
    std::vector<std::string> ownTimeouts;  // setOwnTimeout: "1" or "0", in order
    int transferReads = 0;               // fileTransferActive calls
    int powerHolds = 0;                  // takePowerHold calls that reported a hold
};

// The battery the fake power reports from now on; percent < 0: none.
void setFakeBattery(int percent, bool charging);

// The chargers the fake power reports from now on: a computer's port, a wall charger.
void setFakeSupplies(bool usbOnline, bool acOnline);

// What fileTransferActive reports from now on (a computer using USB file transfer).
void setFakeFileTransfer(bool active);

// The session's power-hold count as the fake sees it (sys.thimsy.key.power_long on Linux).
void setFakePowerHoldCount(long count);

// What shutdownStarted reports from now on (the session's 7 s shutdown under way).
void setFakeShutdownStarted(bool started);

std::unique_ptr<nanoplat::Power> createFakePower();
std::unique_ptr<nanoplat::SystemActions> createFakeActions();

// What the most recently made fake has recorded (empty before one is made).
PowerRecord powerRecord();
std::vector<std::string> actionsRecord();

}  // namespace nanohost
