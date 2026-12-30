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

// The Linux platform's nanoplat::Power (docs/linux/IMPLEMENTATION.md B.6, G7-power):
//
// - readBattery: /sys/class/power_supply. The first supply (by name) of type "Battery" that is not
//   a controller's own (scope "Device"), is present and gives a charge: `capacity`, else
//   charge_now/charge_full, else energy_now/energy_full, clamped to 0-100. Charging when its
//   `status` is "Charging" or "Full"; with no status, or from 95 % up whatever the status (a full
//   battery the charger rests), when a supply of another type (Mains, USB, ...) is online. Nothing
//   found: the values stay as they were, as the firmware's do when no health source answers.
// - setBrightnessViaHal: false. Linux has no lights HAL; NanoBacklight.h, which Nano calls first,
//   already drove every /sys/class/backlight node.
// - mirrorBrightness: nothing. The level's record is persist.gammaos.nano.brightness, which
//   syncBrightnessToAndroid wrote just before (Android keeps a second copy in Settings.System).
// - savedBrightness: that record, persist.gammaos.nano.brightness, when it is a level (1-255), else
//   -1; so on Linux the brightness Nano boots with is the one it last set, as on Android.
// - powerAction: a thimsy-session request (linux/docs/session.md): "reboot" -> reboot, "shutdown"
//   -> poweroff, "safemode" -> reboot:safe (the session's one-boot safe mode, SESSION-SYS), through
//   controlkeys::sessionRequest, the sequence every request of Nano's shares. "recovery" and
//   "android" have no Linux meaning: logged and ignored. powerActionClosesGame: true; the session's
//   orderly shutdown closes the game by the stage's ladder, with its save, so Nano sends no exit key.
// - supplies, usbOnline, externalPower (NanoMenuMtp.cpp's charger reads, W37-storage): the mainline
//   supplies by type, not the firmware's fixed usb, ac and battery nodes. A supply of type "Mains"
//   that is online is a wall charger. One of type "USB" (or an old kernel's "USB_*" types) that is
//   online is a computer's port when its usb_type picks SDP, CDP or ACA, or picks nothing (a cable
//   that may be a computer), and a wall charger when it picks DCP, a Type-C or PD charger, or
//   Apple's. RK817's driver (the RK3566 handhelds) cannot tell and always picks DCP, so a computer's
//   port reads as a wall charger there. Nothing on Linux acts on it: the session looks for
//   the computer at the USB controller or extcon, and Nano's USB-C watch needs a Type-C port, which
//   those kernels have none of.
//   The capacity is readBattery's. Outside power: the battery's status is "Charging", "Full" or "Not
//   charging", or any supply that is not a battery is online.
// - setScreenHold, setOwnTimeout: nothing (W37-screen). They tell Android's PowerManagerService
//   about Nano's own screen timeout; on Linux Nano's home is the only timer and reads the same holds
//   itself (idleSleepTick's MenuState), and over a game the screen never times out (DECISIONS.md
//   W37-screen-1), so there is no one to tell.
// - takePowerHold: thimsy-session owns the power key and bumps sys.thimsy.key.power_long at
//   PhoneWindowManager's 0.5 s long press (parity plan item 5); each new count is reported once,
//   and the first call only records the count it finds, so a hold from before this Nano started
//   opens nothing. shutdownStarted: the session's sys.thimsy.shutdown_started is "1" (its 7 s
//   hold, before it closes the game), so the overlay can let the game go to save. shutdownRestarts:
//   its sys.thimsy.shutdown_restart is "1", for the notice's words. The first two are asked
//   every menu frame and read their key only when its serial moves (SessionKeyWatch.h, shared with
//   the host's fake).
// - fileTransferActive: Nano's sys.gammaos.nano.mtp_active is "1" (kTransferActiveKey: files
//   moving, as on Android) while the session's sys.thimsy.usb.state is "connected" (kUsbStateKey;
//   mtp_plan.md 4.2). Nano's
//   idle sleep is held off only while files move, as on Android (mtp_plan.md 4.6, DECISIONS.md
//   OA-81, which replaces OA-60 Q7's hold for the whole connection). False while nothing writes them.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "NanoPlatform.h"

namespace nanolinux {
namespace power {

struct BatteryReading {
    bool found = false;
    int percent = -1;
    bool charging = false;
    std::string supply;  // the power_supply entry read ("battery", "BAT0", ...)
};

// The battery under `root` + /sys/class/power_supply ("" on the device; a fake tree in tests).
BatteryReading readBattery(const std::string& root);

// What an online charger supply is: a computer's port, a wall charger, or neither (a battery, or a
// type Nano does not know, such as "Wireless").
enum class ChargerKind { None, Computer, Wall };

// `type` is the supply's type attribute, `usbType` its usb_type attribute ("" when it has none), as
// read: the kernel marks the chosen value in brackets ("Unknown [SDP] DCP CDP").
ChargerKind chargerKind(const std::string& type, const std::string& usbType);

struct SupplyReading {
    nanoplat::Power::Supplies supplies;
    bool externalPower = false;
};

// The chargers and the battery under `root` + /sys/class/power_supply.
SupplyReading readSupplies(const std::string& root);

// The thimsy-session verb for prepareShutdown's `action`, or "" when Linux has none.
std::string sessionVerbFor(const std::string& action);

// persist.gammaos.nano.brightness's text as a level: 1-255, else -1.
int parseLevel(const std::string& text);

// The session's USB state key (mtp_plan.md 4.2) and Nano's own transfer key, the same one Android
// uses (sys.gammaos.nano.mtp_active: files moving, set by Nano's transfer watch from umtprd's byte
// count with the shared usbguard::Activity, mtp_plan.md M3), and whether they hold the screen on: a
// computer is connected (the state reads "connected", the UDC configured) and files are moving (the
// transfer key reads "1"). A connected computer with nothing moving holds nothing, as on Android
// (OA-81).
extern const char kUsbStateKey[];
extern const char kTransferActiveKey[];
bool transferHoldsScreen(const std::string& usbState, const std::string& transfer);

struct Options {
    std::string root;  // prefix for /sys ("" on the device)
    // Writes one thimsy-session request; empty: controlkeys::sessionRequest.
    std::function<void(const std::string& verb)> sessionRequest;
};

std::unique_ptr<nanoplat::Power> create(Options options = Options());

}  // namespace power
}  // namespace nanolinux
