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

#include "NanoDisplayTarget.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace android {
namespace nanodisplay {

Choice choose(const std::vector<Display>& displays, int primaryPort, bool dualMode) {
    Choice c;
    if (displays.empty()) return c;
    int display0 = -1, atPort = -1, firstLive = -1;
    for (size_t i = 0; i < displays.size(); i++) {
        const Display& d = displays[i];
        if (d.ghost) {   // a monitor that is gone: never the target, never a second screen
            c.ghost = true;
            continue;
        }
        if (firstLive < 0) firstLive = (int)i;
        // A panel showing layer stack 0 is display 0, even beside a monitor mirroring it.
        if (d.hasLayerStack && d.layerStack == 0 &&
            (display0 < 0 || (d.internal && !displays[display0].internal)))
            display0 = (int)i;
        if (atPort < 0 && primaryPort > 0 && d.port == primaryPort && d.internal) atPort = (int)i;
    }
    // The gone monitor was display 0 and SurfaceFlinger has not yet heard of it: the panel that shows
    // something (not blanked) is what the owner sees, so Nano draws there, on its layer stack.
    if (display0 < 0 && c.ghost) {
        for (size_t i = 0; i < displays.size(); i++) {
            const Display& d = displays[i];
            if (d.ghost || !d.internal || !d.hasLayerStack || d.layerStack == kBlankLayerStack) continue;
            if (display0 < 0 || (int)i == atPort) display0 = (int)i;
        }
    }
    c.shown = display0 >= 0;
    if (display0 >= 0 && !displays[display0].internal) {
        c.target = display0;
        c.monitor = true;
        if (!dualMode) return c;
        // Only once DisplayManager has switched the panel on beside the monitor: until then it is
        // blanked (docked), and the mode property alone says nothing about the screens. The screens
        // also blank one after the other around sleep: blankSecond lets dual screen stay on then.
        for (size_t i = 0; i < displays.size(); i++) {
            const Display& d = displays[i];
            if (d.internal && !d.ghost && (atPort < 0 || (int)i == atPort)) {
                if (d.hasLayerStack && d.layerStack != kBlankLayerStack) c.second = (int)i;
                else c.blankSecond = (int)i;
                break;
            }
        }
        return c;
    }
    if (firstLive < 0) {   // only gone monitors are listed: nothing to draw on
        c.target = 0;
        return c;
    }
    c.target = atPort >= 0 ? atPort : (display0 >= 0 ? display0 : firstLive);
    c.monitor = !displays[c.target].internal;
    if (c.monitor) return c;
    if (dualMode) {
        for (size_t i = 0; i < displays.size(); i++) {
            const Display& d = displays[i];
            if (!d.internal && !d.ghost && d.hasLayerStack && d.layerStack != 0 && d.layerStack != kBlankLayerStack) {
                c.secondMonitor = (int)i;
                break;
            }
        }
    }
    for (size_t i = 0; i < displays.size(); i++)
        if ((int)i != c.target && displays[i].internal) { c.second = (int)i; break; }
    return c;
}

SecondScreen secondScreen(const Choice& c, bool panelIsMain) {
    SecondScreen s;
    if (c.monitor) {
        s.index = c.second;
    } else if (panelIsMain && c.second < 0 && c.secondMonitor >= 0) {
        s.index = c.secondMonitor;
        s.monitor = true;
    }
    return s;
}

LayerPlace rescuePlace(const std::vector<Display>& displays, const Choice& c, bool placed, uint32_t placedStack,
                       bool uiOnPanel) {
    LayerPlace p;
    const bool onScreen = placed && placedStack != kBlankLayerStack;
    if (c.target < 0 || c.target >= (int)displays.size()) {
        p.keep = onScreen;
        return p;
    }
    // Dual screen with the monitor as the main screen: the panel beside it, while Nano's UI is there
    // and the panel shows (choose() gives it as the second only then).
    if (uiOnPanel && c.monitor && c.second >= 0 && c.second < (int)displays.size()) {
        const Display& s = displays[c.second];
        if (s.hasLayerStack && s.layerStack != kBlankLayerStack) {
            p.display = c.second;
            p.layerStack = s.layerStack;
            return p;
        }
    }
    // The built-in screen as the main screen: the monitor beside it takes Nano's UI over a game.
    if (uiOnPanel && !c.monitor && c.second < 0 && c.secondMonitor >= 0 && c.secondMonitor < (int)displays.size()) {
        const Display& s = displays[c.secondMonitor];
        if (s.hasLayerStack && s.layerStack != kBlankLayerStack) {
            p.display = c.secondMonitor;
            p.layerStack = s.layerStack;
            return p;
        }
    }
    const Display& t = displays[c.target];
    if (t.hasLayerStack && t.layerStack != kBlankLayerStack) {
        p.display = c.target;
        p.layerStack = t.layerStack;
        return p;
    }
    if (onScreen) {
        p.keep = true;
        return p;
    }
    p.display = c.target;
    p.layerStack = 0;
    return p;
}

bool followStack(uint32_t applied, uint32_t shown) {
    return shown != applied && shown != kBlankLayerStack;
}

bool secondSurfaceStale(int createdW, int createdH, int shownW, int shownH, int seenW, int seenH) {
    if (createdW <= 0 || createdH <= 0 || shownW <= 0 || shownH <= 0) return false;
    if (shownW == createdW && shownH == createdH) return false;
    return shownW == seenW && shownH == seenH;
}

bool isMonitor(bool external, bool connectorConnected, bool hasProductInfo, bool twoPanels) {
    return external && connectorConnected && (hasProductInfo || !twoPanels);
}

bool isGhostMonitor(bool external, bool connectorConnected, bool hasProductInfo, bool twoPanels) {
    return external && !isMonitor(external, connectorConnected, hasProductInfo, twoPanels) &&
           (!twoPanels || hasProductInfo);
}

bool ghostNamed(const char* prop, uint64_t id) {
    if (prop == nullptr || prop[0] < '0' || prop[0] > '9') return false;
    char* end = nullptr;
    errno = 0;
    const unsigned long long v = strtoull(prop, &end, 10);
    return errno == 0 && end != nullptr && *end == '\0' && v == id;
}

bool uiOnPanel(const UiState& s) {
    if (!s.touchOnly) return false;   // the pad never drives a UI on the second screen
    if (s.overGame) return true;
    if (s.media) return false;
    return s.menu || s.settingsOpen;
}

TouchRoute touchRoute(bool targetMonitor, bool uiOnPanel, bool panelZonesLive, bool secondIsMonitor) {
    if (!targetMonitor && secondIsMonitor && uiOnPanel) return TouchRoute::kIgnore;   // the UI is on the monitor
    if (!targetMonitor || uiOnPanel) return TouchRoute::kPrimary;   // the screen the UI is on
    return panelZonesLive ? TouchRoute::kPanel : TouchRoute::kIgnore;
}

bool panelForNotice(bool noticeUp, bool homeInFront, bool dockedMode, bool panelsOff, bool asked) {
    return noticeUp && homeInFront && dockedMode && (panelsOff || asked);
}

bool arrangedAsAsked(const char* mode, bool panelAsked, const char* arranged) {
    if (arranged == nullptr || arranged[0] == '\0') return true;   // no monitor
    const char* want = "docked";
    if (mode != nullptr && strcmp(mode, "dual") == 0) want = "dual";
    else if (mode != nullptr && strcmp(mode, "mirror") == 0) want = "mirror";
    else if (panelAsked) want = "mirror";
    return strcmp(arranged, want) == 0;
}

}  // namespace nanodisplay
}  // namespace android
