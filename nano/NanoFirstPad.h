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

// Who player 1 is while gammapad makes no players (Controller Enable off): only player 1 has Thimsy's
// hotkeys (the owner, 2026-12-28), the handheld's own controls and, with Merge Controllers on, the first
// external controller. Nano's half of the rule, where it takes a hotkey itself; PhoneWindowManager's is
// ThimsyDeviceKeys.playerOneDevices and FirstPad, which go by Android's controller numbers. Nano reads the
// event nodes, so it goes by the order they came in. The two agree on controllers that connect one after
// another; of several there at power-on Android may number a later node first (EventHub opens them in the
// order the folder lists them). Every controller still moves in the menus (nanoabxy::menuEventAllowed).
#pragma once

#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace android {
namespace nanofirstpad {

// An input device's node, as the rule sees it.
struct Node {
    int fd = -1;
    int order = 0;           // its number (/dev/input/event<N>)
    int player = 0;          // nanoabxy::classifyPlayer: -1 a pad, 0 a node that is no pad
    bool external = false;   // plugged in or on Bluetooth
    unsigned model = 0;      // vendor << 16 | product
    std::string name;
    std::string unit;        // which one of its model: its serial or address, else its port; "" not known
};

// As Android's InputDevice.isExternal, the built-in pad's own ids aside (ThimsyDeviceKeys.builtInPad).
inline bool externalNode(unsigned bus, unsigned vendor, unsigned product) {
    return (bus == BUS_USB || bus == BUS_BLUETOOTH) && !(vendor == 0x484b && product == 0x1101);
}

inline std::string unitOf(const std::string& uniq, const std::string& phys) {
    return !uniq.empty() ? uniq : phys.substr(0, phys.rfind("/input"));   // "<port>/input<interface>"
}

inline Node readNode(int fd, int player) {
    Node n;
    n.fd = fd;
    n.player = player;
    struct stat st = {};
    if (fstat(fd, &st) == 0) n.order = (int)minor(st.st_rdev);
    struct input_id id = {};
    if (ioctl(fd, EVIOCGID, &id) >= 0) {
        n.external = externalNode(id.bustype, id.vendor, id.product);
        n.model = ((unsigned)id.vendor << 16) | id.product;
    }
    char name[128] = {}, phys[128] = {}, uniq[128] = {};
    if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) < 0) name[0] = '\0';
    if (ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys) < 0) phys[0] = '\0';
    if (ioctl(fd, EVIOCGUNIQ(sizeof(uniq) - 1), uniq) < 0) uniq[0] = '\0';
    n.name = name;
    n.unit = unitOf(uniq, phys);
    return n;
}

class FirstPad {
public:
    // The nodes open now, and Merge Controllers. The first controller stays the first while others come and
    // go; when it leaves nobody takes its place until it, or another one, connects (as gammapad's plan).
    void update(std::vector<Node> nodes, bool merge) {
        std::sort(nodes.begin(), nodes.end(), [](const Node& a, const Node& b) { return a.order < b.order; });
        bool builtIn = false;
        std::vector<const Node*> pads;
        for (const Node& n : nodes) {
            if (n.player != -1) continue;
            if (n.external) pads.push_back(&n);
            else builtIn = true;
        }
        const Node* first = nullptr;
        for (const Node* p : pads)
            if (key(*p) == mFirst) first = p;
        for (const Node* p : pads)
            if (!first && !mKnown.count(key(*p))) first = p;
        mFirst = first ? key(*first) : std::string();
        mKnown.clear();
        for (const Node* p : pads) mKnown.insert(key(*p));

        mGuests.clear();
        if (!builtIn) return;   // player 1 can't be told: nobody is locked out
        const auto guestPad = [&](const Node& p) {
            return !(merge && first && (&p == first || samePad(p, *first)));
        };
        for (const Node& n : nodes) {
            if (!n.external) continue;
            if (n.player == -1) {
                if (guestPad(n)) mGuests.insert(n.fd);
            } else if (n.player == 0) {
                // A keyboard is player 1's; a node of a pad's own (its Home button, say) is that pad's.
                bool ofGuest = false, ofFirst = false;
                for (const Node* p : pads) {
                    if (!sameUnit(n, *p)) continue;
                    if (guestPad(*p)) ofGuest = true;
                    else ofFirst = true;
                }
                if (ofGuest && !ofFirst) mGuests.insert(n.fd);
            }
        }
    }

    // Another player's: its buttons are no hotkey and end none of player 1's.
    bool guest(int fd) const { return mGuests.count(fd) != 0; }

private:
    static std::string key(const Node& n) {
        return std::to_string(n.order) + "|" + std::to_string(n.model) + "|" + n.unit + "|" + n.name;
    }
    static bool sameUnit(const Node& a, const Node& b) {
        return a.model != 0 && a.model == b.model && (a.unit.empty() || b.unit.empty() || a.unit == b.unit);
    }
    // Two pad nodes of one controller: the second is named after the first ("<name> <what it is>"). Two of one
    // name are two controllers, on one adapter too.
    static bool samePad(const Node& a, const Node& b) {
        return sameUnit(a, b) && (a.name.rfind(b.name + " ", 0) == 0 || b.name.rfind(a.name + " ", 0) == 0);
    }

    std::string mFirst;             // key() of the first controller, "" while there is none
    std::set<std::string> mKnown;   // of the pads at the last update: a pad not among them has just connected
    std::set<int> mGuests;
};

}  // namespace nanofirstpad
}  // namespace android
