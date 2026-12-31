// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The device's side of core/PortsFolder.h: the ports' folder of a drive at /storage/ports, and root's steps of
// the move. No link is followed anywhere on a drive: a game can write there.
#pragma once

#include <functional>
#include <memory>
#include <string>

#include "core/PortsFolder.h"

namespace thimsy {
namespace session {
namespace portsfolder {

// The ports' folder of the drive at `path`: ROMs/ports, or ports on a card of another system that has scripts
// there and none in ROMs/ports. O_PATH, for bindFolder and fstat; -1 with errno. make: ROMs/ports is made when it is
// missing, as nano.
int openPortsFolder(const std::string& path, bool make);
// Whether a port's script is in it.
bool hasScripts(const std::string& path);
// The folder at `folder` is the one that is open. A folder that was deleted and made again is another.
bool isFolder(int fd, const std::string& folder);
// Mounts the open folder at `at`; no program runs from there, no set-user-id bit counts and no link is followed.
int bindFolder(int fd, const std::string& at);
// umount2 with EBUSY tried again until waitMs have passed. A folder where nothing is mounted is 0.
int unbindFolder(const std::string& at, int waitMs);
// Gone at once, whoever has files open.
int detachFolder(const std::string& at);
// The folder with files under what is mounted over it: dataDir's `name` appears at `at`, by way of `scratch`.
int bindUnder(const std::string& dataDir, const std::string& name, const std::string& scratch, const std::string& at);
bool hasContents(const std::string& path);
int emptyFolder(const std::string& path);
// kWorkDir with the folders in it.
int makeWorkDirs();

// tool: a program's path (Services::tool). log gets what the steps say, toolLog what the programs print.
std::unique_ptr<MoveIo> makeRealMoveIo(std::function<std::string(const std::string&)> tool,
                                       std::function<void(const std::string&)> log, std::string toolLog);

}  // namespace portsfolder
}  // namespace session
}  // namespace thimsy
