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
// The `--overlay` scenarios read them (test/host/scenarios/overlay_*.jsonl).
//
// Keep Running: unset, sys.thimsy.host.game_pause_park answers as the firmware does (parks() false).
// "ok" or "fail" makes this a platform that keeps an app only by parking it (Linux): parks() is true and
// park() froze the app, or could not.
#pragma once

#include <memory>

#include "NanoPlatform.h"

namespace nanohost {

std::unique_ptr<nanoplat::GamePause> createFakeGamePause();

}  // namespace nanohost
