// Whether a monitor is connected: an HDMI or DisplayPort connector under /sys/class/drm that reports
// "connected". Header only and plain C++ with POSIX directory reads, so Nano decides it the same way
// on both builds (NanoDisplayTargetSf.h's monitorConnected; OA-72, OA-73). Merging no longer reads
// it: Merge Controllers applies in every display mode (OA-77 F2, NanoPadMerge.h).
#pragma once

#include <dirent.h>

#include <cstdio>
#include <string>
#include <string_view>

namespace android {
namespace nanomonitor {

// A DRM connector directory a monitor plugs into: "card0-HDMI-A-1", "card1-DP-1". The panel's own
// connectors (DSI, eDP, LVDS) and the cards themselves are not.
inline bool isMonitorConnector(std::string_view name) {
    return name.find("-HDMI-") != std::string_view::npos || name.find("-DP-") != std::string_view::npos;
}

// A connector's status file's text: "connected" (with or without its newline) means a monitor;
// "disconnected" and "unknown" do not.
inline bool connectorConnected(std::string_view status) {
    return status.compare(0, 9, "connected") == 0;
}

// Reads drmDir (normally /sys/class/drm): true when any monitor connector there is connected. False
// when the directory cannot be read. Reading a status file reports the kernel's last answer; it does
// not probe the connector.
inline bool monitorConnectedIn(const std::string& drmDir) {
    DIR* d = opendir(drmDir.c_str());
    if (!d) return false;
    bool found = false;
    while (struct dirent* e = readdir(d)) {
        const std::string name = e->d_name;
        if (!isMonitorConnector(name)) continue;
        char status[16] = {0};
        if (FILE* f = fopen((drmDir + "/" + name + "/status").c_str(), "r")) {
            if (fgets(status, sizeof(status), f) == nullptr) status[0] = 0;
            fclose(f);
        }
        if (connectorConnected(status)) {
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

inline bool monitorConnected() { return monitorConnectedIn("/sys/class/drm"); }

}  // namespace nanomonitor
}  // namespace android
