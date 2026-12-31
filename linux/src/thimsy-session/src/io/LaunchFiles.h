// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The files a launched program finds, from the plan to the child: the Launch module's games and apps, and
// the PortsFolder module's `run-port --prepare`, which must leave files as a port's own start does. One place,
// so that the two cannot come apart (CU-PM-READY-10).
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/LaunchViews.h"
#include "io/Idmap.h"
#include "io/LaunchViews.h"
#include "io/ProgramMounts.h"

namespace thimsy {
namespace session {

// Makes a plan's views before the fork (prepareLaunchViews) with the mounts as they are now. Kept by its
// module: the user namespaces are made once.
class LaunchViewMaker {
 public:
    // stageRoot: kPrivateStageDir, under the session's root. nullptr with *err when the launch must not start.
    std::shared_ptr<PreparedViews> make(const LaunchViewPlan& plan, const std::string& stageRoot,
                                        const std::function<void(const std::string&)>& log, std::string* err);

 private:
    std::unique_ptr<MountSys> mountSys_;       // made at the first launch
    std::unique_ptr<ViewNamespaces> viewNs_;   // uses mountSys_
};

struct LaunchFiles {
    std::vector<std::string> jailMask;   // core/NanoJail.h: applied first, as root; both empty for none
    std::vector<std::string> jailDirs;
    std::shared_ptr<PreparedViews> views;      // null: the session's own files (the stage)
    std::shared_ptr<ProgramMounts> programs;   // its programs from the games drive; null without any
};

// In the child, as root, before it becomes the launch's user: the jail, the views, the programs, in this
// order. False with *err: the program must not start.
bool enterLaunchFiles(const LaunchFiles& files, std::string* err);

}  // namespace session
}  // namespace thimsy
