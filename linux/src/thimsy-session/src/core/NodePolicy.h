// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The device-node policy (OA-27; nonroot_nano_plan.md 4.2, phase L1). The image runs no udev and
// no mdev daemon: devtmpfs makes every node root:root 0600, which only root can open. A Nano that
// runs as user nano (uid 1000, in groups video, render, input and audio) needs the DRM, render,
// input, sound and V4L2 nodes in those groups, and a port's game (OA-45) /dev/uinput in group
// uinput. So the session reads busybox mdev.conf lines from /etc/mdev.d/*.conf:
//
//   <regex> <user>:<group> <octal mode>
//
// and sets each matching node's owner and mode once before Nano starts and again on each add
// uevent of a subsystem in nodeSubsystems(). As in mdev, a regex with a '/' is matched against the
// node's path under /dev ("dri/card0"), one without against its last component ("card0"); the
// whole name must match, and the first matching line, in file-name order, wins. Only the three
// fields are read: a line with mdev's other forms (@maj,min, $ENV=, a leading '-', or a command or
// '>'/'=' after the mode) is skipped with a note, as is an unknown user or group.
//
// Only character devices are ever touched. Block devices stay root-only (the eMMC's guard by
// permission, beside NanoJail's mount namespace), and links are not followed. The walk covers /dev
// and one level of its subdirectories (dri/, input/, snd/), never a mount below it (pts/, shm/).
//
// Nano still runs as root until L3 (Session.cpp kNanoRunsAsNano): until then the groups change
// nothing for it, since root opens any node.
#pragma once

#include <sys/stat.h>
#include <sys/types.h>

#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include "core/Accounts.h"

namespace thimsy {
namespace session {

constexpr const char* kNodeRulesDir = "/etc/mdev.d";

struct NodeRule {
    std::string pattern;   // as written
    std::regex re;
    bool wholePath = false;   // the pattern has a '/'
    std::string user;
    std::string group;
    mode_t mode = 0;
    std::string where;   // "<file>:<line>", for the log
};

// One file's lines. `source` names the file in the notes.
std::vector<NodeRule> parseNodeRules(std::string_view text, const std::string& source,
                                     std::vector<std::string>* notes);

// Every <dir>/*.conf, in name order. A missing directory gives no rules.
std::vector<NodeRule> loadNodeRules(const std::string& dir, std::vector<std::string>* notes);

// What to set on one node: its path under /dev, owner, group and mode.
struct NodeAction {
    std::string name;
    uid_t uid = 0;
    gid_t gid = 0;
    mode_t mode = 0;
    bool operator==(const NodeAction& o) const {
        return name == o.name && uid == o.uid && gid == o.gid && mode == o.mode;
    }
};

// The first rule that matches `name` (a path under /dev, "dri/card0"), resolved against the
// accounts. None when no rule matches; none with *why when the matching rule's user or group is
// unknown.
std::optional<NodeAction> planNode(const std::vector<NodeRule>& rules, const std::string& name,
                                   const Accounts& accounts, std::string* why);

// The subsystems whose add uevents the policy looks at (the session's uevent filter adds them).
const std::vector<std::string>& nodeSubsystems();

// The system calls applyNode makes, replaceable by tests (-1 and errno on failure).
struct NodeOps {
    int (*lstatPath)(const char* path, struct stat* st);
    int (*lchownPath)(const char* path, uid_t uid, gid_t gid);
    int (*chmodPath)(const char* path, mode_t mode);
};
const NodeOps& realNodeOps();

// WrongType: not a character device (applyNode), a regular file (applyFile) or a directory
// (applyDir); left alone.
enum class NodeResult { Set, Unchanged, NotThere, WrongType, Failed };

// Sets <devDir>/<action.name>'s owner and mode when it is a character device and they differ.
// *err on Failed.
NodeResult applyNode(const std::string& devDir, const NodeAction& action, std::string* err,
                     const NodeOps& ops = realNodeOps());

// The same for a regular file, without the character-device check: sysfs attributes (the
// backlight's brightness, group nano 0664). Links are not followed.
NodeResult applyFile(const std::string& path, uid_t uid, gid_t gid, mode_t mode, std::string* err,
                     const NodeOps& ops = realNodeOps());

// The same for a directory (/run/thimsy, root:nano 1775; the store's run dir, root:nano 2770).
NodeResult applyDir(const std::string& path, uid_t uid, gid_t gid, mode_t mode, std::string* err,
                    const NodeOps& ops = realNodeOps());

// The names under devDir the walk looks at: its entries and those of its subdirectories, one level
// down, paths relative to devDir ("dri/card0"), sorted. Links and the mounts below /dev are left
// out (pts, shm, mqueue, hugepages).
std::vector<std::string> listDevNodes(const std::string& devDir);

}  // namespace session
}  // namespace thimsy
