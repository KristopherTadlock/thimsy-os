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

// libfuse 3's high-level API over FsCore. The session opened /dev/fuse and mounted it before it
// wrote "go"; the client serves that descriptor through libfuse's "/dev/fd/N" mount point (libfuse
// 3.3 and later take the descriptor as it is and mount nothing). One thread, until the kernel ends
// the session (the mount was taken down and let go) or SIGTERM, SIGINT or SIGHUP arrives.
#pragma once

#include "FsCore.h"

namespace thimsysharefs {

// 0 when the loop ended normally (taken down, or a signal), else a negative errno.
int runFuse(FsCore& core, int fuseFd);

}  // namespace thimsysharefs
