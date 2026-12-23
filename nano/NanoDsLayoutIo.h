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

// The DS screen layout step's files (NanoDsLayout.h's Io), the same on every platform that has them: a
// read takes a regular file of at most 16 MiB and follows no link in its place; writes go through
// NanoRaConfig.h's raEditFile, raReplaceFile and raMakeDirLike (no link followed, a temporary renamed
// over, owner and mode kept, a new file or folder its parent's owner). What differs is the platform's:
// the firmware adds its relabel step.

#pragma once

#include <string>

#include "NanoDsLayout.h"

namespace android {
namespace nanodsl {

bool readFile(const std::string& path, std::string* out);

// Every path under `root` ("" on a device). relabel is left unset.
Io fileIo(const std::string& root = std::string());

}  // namespace nanodsl
}  // namespace android
