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

// What Linux's system seams share (SEAM-SYS; nano/platform/seams/PerfMode.h, FactoryReset.h,
// Radios.h, Clock.h; docs/linux/IMPLEMENTATION.md B.10): their keys, their thimsy-session verbs, the
// request-and-answer helper (the one copy: the launcher's "next" waits with it too, CU-SEAM-SYS-15),
// and the parts a test replaces.
#pragma once

#include <functional>
#include <string>

#include "NanoPlatform.h"
#include "actions/Run.h"
#include "platform/seams/PerfMode.h"

namespace nanolinux {
namespace sysseams {

// Airplane mode (Radios.cpp): the setting (settings.d/sys.inc keeps global airplane_mode_on here;
// NET-WIFI's D30net will read it at boot, TODO.md SEAM-SYS; today the Wi-Fi switch, which the seam
// sets to 0, is what keeps Wi-Fi off after a reboot), and what was on when it was turned on: "1" or
// "0" while airplane mode holds the radios off, unset otherwise.
constexpr const char kAirplaneKey[] = "persist.thimsy.airplane";
constexpr const char kAirplaneWifiKey[] = "persist.thimsy.airplane.wifi";
constexpr const char kAirplaneBluetoothKey[] = "persist.thimsy.airplane.bluetooth";
// The radios' switches, as actions/SystemActions.cpp keeps them, and device.json's Bluetooth (as
// Settings.cpp and Network.cpp read it).
constexpr const char kWifiSwitchKey[] = "persist.thimsy.wifi.enabled";
constexpr const char kBluetoothSwitchKey[] = "persist.thimsy.bluetooth.enabled";
constexpr const char kDeviceBluetoothKey[] = "ro.thimsy.device.bluetooth";
// Network time (Clock.cpp; settings.d/sys.inc keeps global auto_time here): SESSION-SYS's Clock
// module starts and stops D40time on it; unset is on.
constexpr const char kNtpKey[] = "persist.thimsy.time.ntp";
// The session's request and answer keys (linux/docs/session.md).
constexpr const char kRequestKey[] = "sys.thimsy.session.request";
constexpr const char kDoneKey[] = "sys.thimsy.session.done";

// The verbs (linux/docs/session.md; SESSION-SYS's Perf, FactoryReset and Clock modules).
std::string perfVerb(nanoseam::perf::Mode mode);       // "perf:stock", "perf:max", "perf:powersave"
constexpr const char kFactoryResetVerb[] = "factory-reset";
std::string setTimeVerb(long long epochMs);            // "set-time:<epochMs>"
constexpr const char kSyncTimeVerb[] = "sync-time";
// USB file transfer (UsbTransfer.cpp; mtp_plan.md 4.2): have it up; idempotent, never cuts a connection.
constexpr const char kUsbTransferOnVerb[] = "usb:transfer:on";
// The session's USB state and its umtprd's pid (linux/docs/session.md, USB file transfer).
constexpr const char kUsbStateKey[] = "sys.thimsy.usb.state";
constexpr const char kUsbResponderKey[] = "sys.thimsy.usb.responder";

// What a test replaces. Each empty or null member is the real one.
struct Hooks {
    // The platform's system actions (the radios and the time zone); nullptr: nanoplat::get().actions.
    nanoplat::SystemActions* actions = nullptr;
    // Sends a session request; empty: controlkeys::sessionRequest, the one sequence every request of
    // Nano's shares. With a replacement, requestAndWait cannot see the answer and returns Unanswered.
    std::function<void(const std::string& verb)> sessionRequest;
    // Sleeps (resetRadios' 500 ms, the answer's polls); empty: nanosleep.
    std::function<void(int ms)> sleepMs;
};
void setHooksForTest(Hooks hooks);
Hooks hooks();

// The parts below are used by the four seams' files.

enum class Answer { Ok, Error, Unanswered };

// Sends `verb` as a session request and waits up to `timeoutMs` for the session's answer to it in
// sys.thimsy.session.done ("<seq>:ok" or "<seq>:error:<why>"). Every answer written while it waits
// is seen through a store observer, so another request's answer written just after this one's does
// not hide it. Unanswered when the answer did not
// come in time, or when the request's sequence number could not be seen (another request of Nano's
// was written in between, or the hooks replace the request). Blocks: a worker thread only.
// With `error`, an Error answer's text after "error:" goes there.
Answer requestAndWait(const std::string& verb, int timeoutMs, std::string* error = nullptr);

// requestAndWait as the actions' SessionAsk (actions/Run.h): the radios and wpa-action APPLY go
// through the session (OA-27; the session's Radios module).
actions::SessionAsk asker();

// Sends `verb` as a session request (the hooks' or controlkeys::sessionRequest). Does not block.
void request(const std::string& verb);

// The system actions the hooks give, else the installed platform's (nanoplat::get(), which aborts
// before main_linux installs it; no menu runs before that).
nanoplat::SystemActions* actions();

// Sleeps `ms` (the hooks' or nanosleep).
void sleepMs(int ms);

}  // namespace sysseams
}  // namespace nanolinux
