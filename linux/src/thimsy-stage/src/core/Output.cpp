// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Output.h"

namespace thimsy {
namespace stage {

bool isExternalConnector(const std::string& name) {
    // The kernel's connector type names (drm_connector.c, drm_connector_enum_list) that a user plugs
    // a monitor or TV into, each followed by "-<n>" in the connector's name.
    static const char* const kExternal[] = {"HDMI-A-", "HDMI-B-", "DP-", "DVI-I-", "DVI-D-", "DVI-A-",
                                            "VGA-", "Composite-", "SVIDEO-", "Component-", "DIN-",
                                            "TV-", "USB-"};
    for (const char* prefix : kExternal) {
        const std::string p(prefix);
        if (name.size() > p.size() && name.compare(0, p.size(), p) == 0) return true;
    }
    return false;
}

}  // namespace stage
}  // namespace thimsy
