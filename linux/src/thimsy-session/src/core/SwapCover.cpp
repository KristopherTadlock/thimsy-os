// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/SwapCover.h"

#include <sstream>
#include <vector>

#include "thimsy/json.h"

namespace thimsy {
namespace session {

std::string swapDriveOf(const std::string& volumesJson) {
    json::Value doc;
    if (!json::parse(volumesJson, &doc)) return "";
    for (const json::Value& v : doc["volumes"].elements()) {
        if (v["state"].asString() != "mounted" || !v["boot_disk"].asBool(false) || v["read_only"].asBool(false)) continue;
        if (v["fs"].asString() != "exfat") continue;
        const std::string path = v["path"].asString();
        if (!path.empty() && path[0] == '/') return path;
    }
    return "";
}

namespace {

struct Mount {
    std::string id, parent, device, root, at;
};

}  // namespace

std::string uncoveredMount(const std::string& mountinfo, const std::string& device) {
    std::vector<Mount> all;
    std::istringstream in(mountinfo);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        Mount m;
        if (words >> m.id >> m.parent >> m.device >> m.root >> m.at) all.push_back(m);
    }
    const std::string folder = std::string("/") + kSwapFolder;
    for (const Mount& m : all) {
        if (m.device != device) continue;
        if (m.root.compare(0, folder.size(), folder) == 0 &&
            (m.root.size() == folder.size() || m.root[folder.size()] == '/')) {
            return m.at;   // the folder itself is mounted somewhere
        }
        if (m.root != "/") continue;   // a folder of the drive beside it
        const std::string where = (m.at == "/" ? std::string() : m.at) + folder;
        bool covered = false;
        for (const Mount& c : all) covered = covered || (c.parent == m.id && c.at == where && c.device != device);
        if (!covered) return m.at;
    }
    return "";
}

}  // namespace session
}  // namespace thimsy
