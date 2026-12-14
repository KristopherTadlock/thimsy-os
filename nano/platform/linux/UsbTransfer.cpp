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

// Linux's UsbTransfer (platform/seams/UsbTransfer.h; mtp_plan.md 4.1 and 4.2; docs/linux/DECISIONS.md
// CU-W40-D8-2): thimsy-session builds the configfs gadget on device.json's usb.gadget UDC and runs
// umtprd for each connection, so Nano applies nothing. The Settings row asks the session's
// usb:transfer:on, which is idempotent: a connection already up is kept, one that failed is tried
// again now. Cap::Mtp, which shows the row, is the session's sys.thimsy.usb.supported
// (Capabilities.cpp). The transfer watch measures the session's umtprd (responderPid; OA-81,
// mtp_plan.md 4.6) while the session says a computer is connected, so a pid left in the key after
// the computer went is not measured.

#define LOG_TAG "ThimsyUsbTransfer"

#include "platform/seams/UsbTransfer.h"

#include <stdlib.h>
#include <string.h>

#include <cutils/properties.h>
#include <log/log.h>

#include "SysSeams.h"

namespace nanoseam {
namespace usbtransfer {

bool nanoSetsGadget() { return false; }

void ensureOn() {
    ALOGI("file transfer: asking the session to have it up");
    nanolinux::sysseams::request(nanolinux::sysseams::kUsbTransferOnVerb);
}

int responderPid() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(nanolinux::sysseams::kUsbStateKey, v, "");
    if (strcmp(v, "connected") != 0) return 0;
    property_get(nanolinux::sysseams::kUsbResponderKey, v, "");
    char* end = nullptr;
    const long pid = strtol(v, &end, 10);
    return (end != v && *end == 0 && pid > 0 && pid < (1L << 22)) ? (int)pid : 0;
}

}  // namespace usbtransfer
}  // namespace nanoseam
