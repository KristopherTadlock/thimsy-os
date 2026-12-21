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

// NanoDisplayTarget's displays, from SurfaceFlinger: shared by gammaos-nano and drastic-nano.
#pragma once

#include <cutils/properties.h>
#include <dirent.h>
#include <gui/SurfaceComposerClient.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ui/DisplayState.h>
#include <ui/StaticDisplayInfo.h>

#include <string>
#include <vector>

#include "NanoDisplayTarget.h"
#include "NanoMonitor.h"

namespace android {
namespace nanodisplay {

// A DisplayPort or HDMI connector reports a monitor connected (NanoMonitor.h).
inline bool monitorConnected() { return nanomonitor::monitorConnected(); }

// A device with two panels: Nano draws on a chosen port, or the dual-stack screens are on.
inline bool twoPanels() {
    return property_get_int32("persist.gammaos.nano.primary_display", 0) > 0 ||
           property_get_bool("persist.gammaos.dualstack.enabled", false);
}

// SurfaceFlinger calls every display but the first external when the composer doesn't say, a second
// panel included: which are monitors is isMonitor's rule.
inline std::vector<Display> sfDisplays(const std::vector<PhysicalDisplayId>& ids) {
    std::vector<Display> out;
    const bool connected = monitorConnected();
    const bool dual = twoPanels();
    char ghostProp[PROPERTY_VALUE_MAX] = {};
    property_get(kDockGhostProp, ghostProp, "");
    for (const PhysicalDisplayId& id : ids) {
        Display d;
        d.id = id.value;
        d.port = static_cast<int>(id.getPort());
        ui::StaticDisplayInfo info;
        const bool known = SurfaceComposerClient::getStaticDisplayInfo(id.value, &info) == NO_ERROR;
        const bool external = known && info.connectionType != ui::DisplayConnectionType::Internal;
        const bool hasInfo = known && info.deviceProductInfo.has_value();
        // A monitor unplugged while the device slept is listed until SurfaceFlinger hears of it after
        // the wake: its connector already reads disconnected (isGhostMonitor).
        // One system_server removed (its dock went while the Cube slept) still reads connected: it is
        // named in kDockGhostProp (review 52).
        d.ghost = isGhostMonitor(external, connected, hasInfo, dual) || (external && ghostNamed(ghostProp, id.value));
        d.internal = !(known && isMonitor(external, connected, hasInfo, dual)) && !d.ghost;
        if (const sp<IBinder> token = SurfaceComposerClient::getPhysicalDisplayToken(id)) {
            ui::DisplayState state;
            if (SurfaceComposerClient::getDisplayState(token, &state) == NO_ERROR) {
                d.hasLayerStack = true;
                d.layerStack = state.layerStack.id;
            }
        }
        out.push_back(d);
    }
    return out;
}

// A monitor is in use: SurfaceFlinger lists one (as the screen, beside the panel, or mirroring it),
// not merely a connector reading connected.
inline bool monitorListed() {
    for (const Display& d : sfDisplays(SurfaceComposerClient::getPhysicalDisplayIds()))
        if (!d.internal && !d.ghost) return true;
    return false;
}

// choose() with the properties, for displays already gathered (sfDisplays).
inline Choice sfChoose(const std::vector<Display>& displays) {
    char port[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.nano.primary_display", port, "0");
    char mode[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.display.mode", mode, "docked");
    return choose(displays, atoi(port), strcmp(mode, "dual") == 0);
}

inline Choice sfChoose(const std::vector<PhysicalDisplayId>& ids) { return sfChoose(sfDisplays(ids)); }

}  // namespace nanodisplay
}  // namespace android
