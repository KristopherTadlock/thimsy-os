/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// PrivatePlaces: the folders no link in a shared folder may lead Nano's writes and reads into, for
// NanoSharedFiles.h (docs/linux/DECISIONS.md ROOT-ORDERS-8). The rule is shared; the names are the
// platform's.
//
//   Linux: the settings store, and the run folder with root's orders and every service's socket. /data
//     is a link into the settings store (10-android-links.sh), so a path under it says itself that it
//     goes there; but /data/media is a name of internal shared storage, which every game writes.
//   Android: has neither folder (its sandboxes and SELinux do this work), so nothing is ever refused.
//   The host: Linux's, on paths its tests do not have either.
//
// One list for all three, in the header, and no file per platform (as StorageNames.h's list): the names
// mean nothing where they do not exist, and a program that forgot to link its platform's file, or to
// set the list at its start, would have had no protection and no error.
//
// Threads: any. Nothing here reads or blocks.
#pragma once

#include <string>
#include <vector>

namespace nanoseam {
namespace privateplaces {

inline std::vector<std::string> roots() { return {"/run", "/storage/.config/thimsy"}; }

// Nano's own tree, whose name leads into the settings store, and the shared folder inside it.
inline const char* ownTree() { return "/data"; }
inline const char* sharedInOwnTree() { return "/data/media"; }

}  // namespace privateplaces
}  // namespace nanoseam
