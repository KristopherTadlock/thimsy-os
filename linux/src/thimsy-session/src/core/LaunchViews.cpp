// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/LaunchViews.h"

#include <algorithm>
#include <map>

#include "core/Accounts.h"

namespace thimsy {
namespace session {
namespace {

bool startsWith(const std::string& s, const std::string& p) { return s.compare(0, p.size(), p) == 0; }

bool isDriveFs(const std::string& fs) {
    return fs == "ext4" || fs == "ext3" || fs == "ext2" || fs == "vfat" || fs == "exfat" ||
           fs == "ntfs";
}

}  // namespace

const char* toString(ViewAccess a) {
    switch (a) {
        case ViewAccess::ReadWrite: return "read-write";
        case ViewAccess::ReadOnly: return "read-only";
        case ViewAccess::Hidden: return "hidden";
    }
    return "?";
}

const std::vector<std::string>& emulatorConfigFolders() {
    static const std::vector<std::string> folders = {
        "/storage/.config/retroarch",   "/storage/.config/ppsspp",      "/storage/.config/scummvm",
        "/storage/.config/flycast",     "/storage/.config/mupen64plus",
        "/storage/.config/yabasanshiro2", "/storage/.config/seedlessds",
    };
    return folders;
}

std::vector<std::string> nanoHomeEnvironment(const std::string& root) {
    return {"HOME=" + root + kStorageDir, "XDG_CACHE_HOME=" + root + kNanoCacheFolder};
}

bool planLaunchViews(const std::string& kind, const std::string& definition, bool userDefinition,
                     LaunchViewPlan* plan) {
    LaunchViewPlan p;
    if (!launchIdentity(kind, &p.uid, &p.gid)) return false;
    const bool app = p.uid == kAppUid;
    auto add = [&p](const std::string& path, ViewAccess access, mode_t makeMode) {
        LaunchView v;
        v.path = path;
        v.access = access;
        v.makeMode = makeMode;
        p.views.push_back(v);
    };
    for (const std::string& dir : emulatorConfigFolders()) add(dir, ViewAccess::ReadWrite, 0755);
    add("/storage/.local", ViewAccess::ReadWrite, 0755);
    // Its own mount as well, so nobody can rename it: a folder that is a mount point stays where it is.
    // Renamed, it would take the browser's folder out from under the cover the next launch puts there.
    add("/storage/.local/share", ViewAccess::ReadWrite, 0755);
    if (!app) add("/storage/.local/share/cog", ViewAccess::Hidden, 0700);   // the browser's sign-ins
    add("/storage/.cache", ViewAccess::ReadWrite, 0755);
    if (!app) add("/storage/.cache/cog", ViewAccess::Hidden, 0700);
    // The compiled shaders and Mesa's cache of Nano's own, which Nano loads, and the shares' spool,
    // which its helpers write.
    add("/storage/.cache/thimsy", ViewAccess::ReadOnly, 0755);
    add("/storage/.cache/thimsy-sharefs", ViewAccess::Hidden, 0700);
    // Programs run from the ports' folder for a port and for PortMaster, for no other launch. The drive it is on
    // lets none run by its own path (CU-PORTS-FOLDERS-3).
    add(kPortsFolder, ViewAccess::ReadWrite, 0755);
    p.views.back().exec = kind == "port" || definition == kPortMasterDefinition ? ViewExec::Yes : ViewExec::No;
    add(kInternalStorage, ViewAccess::ReadWrite, 0755);
    if (userDefinition) p.emulatorId = definition;
    // The image's Pocket Native alone, and that one folder: the drives stay noexec otherwise.
    if (!userDefinition && definition == kPocketNativeDefinition) p.driveExec = kPocketNativeGames;
    *plan = p;
    return true;
}

std::string userEmulatorHome(const std::string& configHome) {
    const std::string parent = std::string(kStorageDir) + "/.config/";
    std::string dir = configHome;
    if (!dir.empty() && dir.back() == '/') dir.pop_back();
    if (!startsWith(dir, parent) || dir == kConfigFolder) return "";
    const std::string name = dir.substr(parent.size());
    if (name.empty() || name[0] == '.' || name.find('/') != std::string::npos) return "";
    const std::vector<std::string>& have = emulatorConfigFolders();
    return std::find(have.begin(), have.end(), dir) == have.end() ? dir : "";
}

LaunchViewPlan planSyncthingViews() {
    LaunchViewPlan p;
    p.uid = kSyncthingUid;
    p.gid = kSyncthingGid;
    p.home = kSyncthingHome;
    p.noexec = true;
    // As a game has them: the browser's sign-ins and every cache out of sight.
    p.views = {{"/storage/.local", ViewAccess::ReadWrite, 0755},
               {"/storage/.local/share", ViewAccess::ReadWrite, 0755},
               {"/storage/.local/share/cog", ViewAccess::Hidden, 0700},
               {"/storage/.cache", ViewAccess::Hidden, 0755},
               {kPortsFolder, ViewAccess::ReadWrite, 0755},
               {kInternalStorage, ViewAccess::ReadWrite, 0755}};
    return p;
}

std::vector<IdLine> viewUidMap(const LaunchViewPlan& plan, unsigned ownerUid) {
    return {IdLine{ownerUid, static_cast<unsigned>(plan.uid)}};
}

std::vector<IdLine> viewGidMap(const LaunchViewPlan& plan, unsigned ownerGid) {
    std::vector<IdLine> lines = {IdLine{ownerGid, static_cast<unsigned>(plan.gid)}};
    if (ownerGid != kLibraryGid) lines.push_back(IdLine{kLibraryGid, kLibraryGid});
    if (ownerGid != kNanoGid) lines.push_back(IdLine{kNanoGid, kNanoGid});
    return lines;
}

std::string idMapText(const std::vector<IdLine>& lines) {
    std::string text;
    for (const IdLine& l : lines) text += std::to_string(l.onDisk) + " " + std::to_string(l.inView) + " 1\n";
    return text;
}

std::vector<LaunchDrive> launchDrives(const std::vector<MountInfo>& mounts, const LaunchViewPlan& plan) {
    const std::string prefix = std::string(kStorageDir) + "/";
    std::map<std::string, const MountInfo*> top;   // by mount point; mountinfo lists the topmost last
    for (const MountInfo& m : mounts) {
        if (!startsWith(m.mountPoint, prefix)) continue;
        const std::string name = m.mountPoint.substr(prefix.size());
        if (name.empty() || name[0] == '.' || name.find('/') != std::string::npos) continue;
        top[m.mountPoint] = &m;
    }
    std::vector<LaunchDrive> out;
    for (const auto& kv : top) {
        const MountInfo& m = *kv.second;
        if (!isDriveFs(m.fsType)) continue;
        const bool shared = std::any_of(plan.views.begin(), plan.views.end(),
                                        [&m](const LaunchView& v) { return v.path == m.mountPoint; });
        if (shared) continue;
        LaunchDrive d;
        d.path = m.mountPoint;
        d.device = m.source;
        d.fs = m.fsType;
        d.readOnly = hasMountOption(m.mountOptions, "ro");
        d.mapped = hasMountOption(m.mountOptions, "idmapped");
        out.push_back(d);
    }
    return out;
}

std::string launchZoneTarget(const std::string& target) {
    const std::string root = kZoneInfo;
    if (!startsWith(target, root) || target.size() == root.size() || target.size() > 255) return kZoneUtc;
    for (char c : target) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '/' ||
                        c == '_' || c == '-' || c == '+';
        if (!ok) return kZoneUtc;   // no '.' either, so no way up and out
    }
    if (target.find("//") != std::string::npos || target.back() == '/') return kZoneUtc;
    return target;
}

}  // namespace session
}  // namespace thimsy
