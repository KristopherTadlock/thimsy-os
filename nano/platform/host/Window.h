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

// The host's window (Window.cpp), as the control channel moves it.
#pragma once

#include <string>

namespace nanohost {

// Gives Nano its first window, at the pretend display's size.
void hostWindowStart();
// The control lines "window lost", "window back W H", "window count", "context lost" (op "context_lost") and
// "app away", "app front", "app low_memory" (op "app_away" and so on; platform/android/AppState.h). "lost" returns
// once Nano has let the window go, as Android's callback does. false for what it does not know.
bool hostWindowControl(const std::string& op, int width, int height);

}  // namespace nanohost
