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

// The firmware's radios (platform/seams/Radios.h): the commands the Settings tree's Reset Wi-Fi &
// Bluetooth ran (NanoMenuSettingsTree.cpp) and the Quick Menu's Airplane Mode toggle ran
// (NanoMenuPS3Menu.cpp), as they were. gammaos-nano runs as root, so `cmd` reaches the services.

#include <unistd.h>

#include <cstdlib>

#include "platform/seams/Radios.h"

namespace nanoseam {
namespace radios {

namespace {

void run(const char* cmd) {
    int rc = system(cmd);
    (void)rc;
}

}  // namespace

void resetRadios() {
    run("cmd wifi set-wifi-enabled disabled 2>/dev/null");
    run("cmd bluetooth_manager disable 2>/dev/null");
    usleep(500000);
    run("cmd wifi set-wifi-enabled enabled 2>/dev/null");
    run("cmd bluetooth_manager enable 2>/dev/null");
}

void setAirplaneMode(bool on) {
    run(on ? "cmd connectivity airplane-mode enable 2>/dev/null"
           : "cmd connectivity airplane-mode disable 2>/dev/null");
}

}  // namespace radios
}  // namespace nanoseam
