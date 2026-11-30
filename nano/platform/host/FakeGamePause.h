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

// The host's nanoplat::GamePause (W28-android-pause). There is no game on the host: each call is
// recorded and told to the runner as {"ev":"pause","op":"pause"|"resume"|"abandon"|"resume_kept"|"recover",...},
// so a scenario can check when the overlay pauses and resumes the game.
#pragma once

#include <memory>
#include <string>

#include "NanoPlatform.h"

namespace nanohost {

// What the fake game pause has been asked, for tests.
struct GamePauseRecord {
    int pauses = 0, resumes = 0, abandons = 0, keptResumes = 0, recovers = 0;
    std::string package;   // the last pause's
    bool lastExitKey = false;
};

std::unique_ptr<nanoplat::GamePause> createFakeGamePause();

// The record of the most recently made fake game pause (zeros before one is made).
GamePauseRecord gamePauseRecord();

}  // namespace nanohost
