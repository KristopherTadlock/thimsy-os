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

// Linux's Dock (platform/seams/Dock.h; docs/linux/DECISIONS.md CU-W40-D7-4): the session's DockWake
// module holds the device up (a doze, not a suspend) while it is docked on outside power and asleep,
// and says so in sys.thimsy.dock.idle. Its name is libthimsy's thimsy/padd_protocol.h kDockIdleKey.
//
// facts(): the session supplies the DRM facts only (SYNC54 slice 6): it names the output
// (sys.thimsy.display.output) and the second screen (sys.thimsy.display.second, with
// sys.gammaos.display.main_now saying which is the main screen), and publishes the listed
// outputs whose connector reads connected (sys.thimsy.display.connected, "-" for none).
// Whether a named monitor is a ghost is NanoDockState.h's shared rule, judged by Nano.

#include "platform/seams/Dock.h"

#include <string.h>

#include <cutils/properties.h>

#include "thimsy/padd_protocol.h"

namespace nanoseam {
namespace dock {

bool heldAwakeForDock() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(thimsy::padd::kDockIdleKey, v, "0");
    return strcmp(v, "1") == 0;
}

namespace {

std::string prop(const char* key) {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get(key, v, "");
    const std::string s = v;
    const size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

bool isConnector(const std::string& s) { return !s.empty() && s != "panel"; }

}  // namespace

Facts facts() {
    Facts f;
    const std::string output = prop("sys.thimsy.display.output");
    const std::string second = prop("sys.thimsy.display.second");
    // The monitor named: the output while docked or the monitor is the main screen, else the
    // second screen while the panel is the main screen (Dual Screen's swapped roles).
    if (isConnector(output)) {
        f.monitor = output;
    } else if (prop("sys.gammaos.display.main_now") == "panel" && isConnector(second)) {
        f.monitor = second;
    }
    f.monitorNamed = !f.monitor.empty();
    const std::string connected = prop("sys.thimsy.display.connected");
    f.known = !connected.empty();
    if (f.known && f.monitorNamed) {
        size_t at = 0;
        while (at <= connected.size()) {
            const size_t comma = connected.find(',', at);
            const std::string name =
                    connected.substr(at, comma == std::string::npos ? comma : comma - at);
            if (name == f.monitor) f.monitorConnected = true;
            if (comma == std::string::npos) break;
            at = comma + 1;
        }
    }
    return f;
}

}  // namespace dock
}  // namespace nanoseam
