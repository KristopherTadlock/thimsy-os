// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Who may open an external pad's /dev/input node once padd gives it back (docs/linux/controls.md 4.9).
//
// devtmpfs makes every node root:root 0600. The session's node policy then makes it root:input 0640
// (/etc/mdev.d/nano.conf), which is how games, which are not root, read pads (never write: that presses
// the buttons for every reader, ROOT-ORDERS-5). padd is woken by the
// node's creation and hides it at once, so for a pad plugged in later it mostly sees the kernel's own
// rights; and a node padd makes again with mknod sends no uevent, so the policy never runs for it. A
// node seen with the kernel's rights, or not seen at all (an earlier padd had hidden it), is therefore
// given back with the policy's.
#pragma once

#include <sys/types.h>

namespace padd {

// nano.conf's line for input/event<N> (daemon_parts_test holds the two together).
constexpr mode_t kInputNodeMode = 0640;
constexpr const char* kInputNodeGroup = "input";

struct NodeAccess {
    mode_t mode = 0600;
    uid_t uid = 0;
    gid_t gid = 0;
};

// seen: the node's rights before padd hid it. inputGroup: kInputNodeGroup's id, (gid_t)-1 where there
// is no such group (a host run): the node then keeps what was seen.
inline NodeAccess givenBack(const NodeAccess& seen, gid_t inputGroup) {
    const bool kernels = (seen.mode & 0777) == 0600 && seen.uid == 0 && seen.gid == 0;
    if (!kernels || inputGroup == static_cast<gid_t>(-1)) return seen;
    NodeAccess a;
    a.mode = kInputNodeMode;
    a.gid = inputGroup;
    return a;
}

}  // namespace padd
