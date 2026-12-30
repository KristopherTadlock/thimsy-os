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

// Included by a program's main file: its memory comes in the kernel's own pages, not in huge ones
// (docs/linux/DECISIONS.md CU-MENU-MEMORY-2). glibc 2.44 asks for 2 MB pages for its heaps on arm64, and one
// used letter of a thread's heap then holds 2 MB. A constructor, as the first heap is made before main().
// What the program starts inherits it; games are started by thimsy-session, not by these programs.
#pragma once

#include <stdlib.h>
#include <sys/prctl.h>

#ifndef PR_SET_THP_DISABLE
#define PR_SET_THP_DISABLE 41
#endif

namespace nanolinux {
namespace smallpages {

inline bool set(bool on) { return prctl(PR_SET_THP_DISABLE, on ? 1 : 0, 0, 0, 0) == 0; }

// Not where Nano starts the games itself (the test switch THIMSY_LAUNCH_FORK).
__attribute__((constructor(101), used)) static void atStart() {
    if (getenv("THIMSY_LAUNCH_FORK") == nullptr) set(true);
}

}  // namespace smallpages
}  // namespace nanolinux
