// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/LaunchFiles.h"

#include "core/NanoJail.h"
#include "core/VolumePolicy.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {

std::shared_ptr<PreparedViews> LaunchViewMaker::make(const LaunchViewPlan& plan, const std::string& stageRoot,
                                                     const std::function<void(const std::string&)>& log,
                                                     std::string* err) {
    std::string mounts;
    if (!readFile("/proc/self/mountinfo", &mounts)) {
        *err = "/proc/self/mountinfo cannot be read";
        return nullptr;
    }
    if (!mountSys_) {
        mountSys_ = makeRealMountSys();
        viewNs_.reset(new ViewNamespaces(*mountSys_));
    }
    ViewContext vc{realViewSys(), *mountSys_, *viewNs_, parseMountInfo(mounts), stageRoot, log};
    return prepareLaunchViews(vc, plan, err);
}

bool enterLaunchFiles(const LaunchFiles& files, std::string* err) {
    const bool jail = !files.jailMask.empty() || !files.jailDirs.empty();
    // Nano's eMMC jail (decision I40), as when Nano forked the game: fail closed, as for Nano.
    if (jail && !applyJail(files.jailMask, files.jailDirs, err)) return false;
    if (files.views && !applyLaunchViews(*files.views, jail, err)) {
        *err = "the game's folders could not be prepared: " + *err;
        return false;
    }
    if (files.programs && !applyPrograms(*files.programs, err)) {
        *err = "the program could not be mounted: " + *err;
        return false;
    }
    return true;
}

}  // namespace session
}  // namespace thimsy
