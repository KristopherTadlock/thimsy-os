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

// The host's nanoplat::ExternalPads (W31-external-controllers). There are no external controllers on
// the host: the list is empty, and each request is told to the runner as
// {"ev":"pads","op":"assign","id":N,"player":N} (or "vibrate" with the id, or "identify" with "on"). The
// rule itself is unit-tested (test/unit/NanoPadMerge_test.cpp), the screen's rows and lights too
// (test/unit/NanoExtPads_test.cpp), and padd's side by its own tests.
#pragma once

#include <memory>

#include "NanoPlatform.h"

namespace nanohost {

std::unique_ptr<nanoplat::ExternalPads> createFakeExternalPads();

}  // namespace nanohost
