// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Folders and files under /run/thimsy that the session (root) shares with Nano's user (OA-27;
// W40-D14c). /run/thimsy is root:nano 1775: nano can make a name there, and it can rename or
// replace a folder it owns (the sticky bit only protects what root owns). So root never gives a
// name there to chown, chmod or a plain open: a link nano left in its place would be followed with
// root's rights, and a FIFO would hold the session's loop. Every call here opens the name itself
// without following a link (O_NOFOLLOW) and then works on the descriptor.
#pragma once

#include <sys/types.h>

#include <string>

namespace thimsy {
namespace session {

// A folder that belongs to uid:gid with this mode (Nano's heartbeat folder, the shader compiler's
// job folder). Makes the last part of path when it is missing (its parents must be there), opens it
// as a folder without following a link, and sets the owner and the mode on the descriptor. false
// with *err when the name is a link or not a folder, or a call fails; nothing is changed then.
bool ownDir(const std::string& path, uid_t uid, gid_t gid, mode_t mode, std::string* err);

// A folder only the session may change (the Syncthing module's and the USB module's run folders):
// owned by this process's user, not writable by its group or by others, and not a link. With make,
// its last part is made first (0755) when missing. false with *err otherwise. Once true, a name
// inside is the session's to open by path: nano can neither write in the folder nor, under
// /run/thimsy's sticky bit, replace it.
bool trustedDir(const std::string& path, bool make, std::string* err);

// Reads the regular file `name` in the folder `dir` into *text: neither the folder nor the file may
// be a link, a FIFO or a device there is refused without waiting on it (O_NONBLOCK), and a file over
// max bytes is refused. false with *err.
bool readRegularIn(const std::string& dir, const std::string& name, size_t max, std::string* text,
                   std::string* err);

// A regular file `name`, owned by uid:gid with this mode, in a folder only its owner may write
// (the session's own, or uid's own as Nano's log folder log/nano is nano's 0700; on the
// descriptor): made when missing, never a link, never a file with a second name (a hard link).
// A planted name (link, FIFO, folder, hard link, another owner's file renamed in) is dropped
// and the file remade once, so the log is repaired rather than left unmade; what a hard link
// or a rename named keeps its owner and mode. Ownership changes only on a file this call
// created or one already uid's.
// For the log files Nano's programs append to in /run/thimsy/log/nano, where Nano's ring can
// rename; root opens them there only without following a link (io/Proc.cpp). S00base makes
// only the folder: a shell chown by name there could hand a planted hard link's file to nano.
bool giveFileIn(const std::string& dir, const std::string& name, uid_t uid, gid_t gid, mode_t mode,
                std::string* err);

}  // namespace session
}  // namespace thimsy
