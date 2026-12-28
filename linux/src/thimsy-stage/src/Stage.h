// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// thimsy-stage's shell: one epoll loop over the launch channel, stage.sock and its connections,
// signals (signalfd), the game's pidfd, its cgroup.events (inotify), RetroArch's reply and log
// pipes and, for a launch on an external output, the kernel's drm uevents. Every event goes to the
// core (core/StageCore.h), which answers with actions this file carries out. With nothing pending
// the loop sleeps in epoll_wait with no timeout: no timer and no per-frame work.
#pragma once

#include <string>

namespace thimsy {
namespace stage {

struct Options {
    std::string display = "kms";        // --display: kms (v1); wayland is O7's and refused
    std::string def;                    // --def: the definition id (launch.json's wins when both)
    std::string output;                 // --output: the connector the game runs on
    int rotation = 0;                   // --rotation: logged; the game rotates itself (3.3)
    int channelFd = 3;                  // --channel-fd: the launch channel
    std::string cgroupDir;              // --cgroup: the game's cgroup ("" = from /proc/self/cgroup)
    std::string launchFile = "/run/thimsy/launch.json";
    std::string overlayCmd = "/usr/bin/thimsy-nano --overlay";   // --overlay; "none" = no overlay
    std::string rescueCmd = "/usr/bin/thimsy-rescue";           // --rescue; "none" = no CPU Quick Menu
    std::string sockPath;               // --sock ("" = $THIMSY_STAGE_SOCK, else /run/thimsy/stage.sock)
    int sockFd = -1;                    // --sock-fd: a listening socket the session bound for us
    int leaseFd = -1;                   // --lease-fd: the second screen's DRM lease (DUAL-1), which
                                        // the overlay inherits as libthimsy's kms::kLeaseFdNumber
    std::string overlaySock = "/run/thimsy/overlay.sock";
    // --overlay-hb: the overlay's heartbeat for thimsy-rescue (NanoRescueShm.h's /dev/nano/overlay_hb; the
    // session links /dev/nano to this folder, which is Nano's user's, as the stage is).
    std::string overlayHb = "/run/thimsy/nano/overlay_hb";
    std::string sysfsRoot = "/sys";     // --sysfs
    std::string logDir = "/run/thimsy/log/nano";
    bool uevents = true;                // --no-uevents: no unplug watch (tests)
    bool verbose = false;
};

constexpr const char* kDefaultStageSock = "/run/thimsy/stage.sock";
constexpr const char* kStageSockEnv = "THIMSY_STAGE_SOCK";
constexpr const char* kOverlaySockEnv = "THIMSY_OVERLAY_SOCK";

// Runs one launch; returns the stage's exit status (StageCore.h's kExit*, or 2 for a usage or
// set-up error).
int runStage(const Options& options);

}  // namespace stage
}  // namespace thimsy
