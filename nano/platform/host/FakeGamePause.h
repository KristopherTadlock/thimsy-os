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

// The host's nanoplat::GamePause (W28-android-pause). There is no game on the host: each call is told
// to the runner as {"ev":"pause","op":"pause"|"resume"|"abandon"|"stopping"|"resume_kept"|
// "recover",...}.
//
// TODO(overlay.md O2/O5): nothing reads these events yet. nano-headless leaves out the --overlay
// instance (main_headless.cpp), so no host scenario can summon the overlay, close it or run Close
// Game. When O2 brings `--overlay` to the host (FakeOverlayLayer), add the scenario: summon, open the
// map from the Quick Menu, close, then Close Game, expecting one pause, then one resume or one
// abandon. The pause's logic is unit-tested meanwhile (test/unit/NanoOverlayPause_test.cpp).
#pragma once

#include <memory>

#include "NanoPlatform.h"

namespace nanohost {

std::unique_ptr<nanoplat::GamePause> createFakeGamePause();

}  // namespace nanohost
