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

// The app comes to the front and goes away, as its Kotlin side sees it (AppState.cpp; the seam is
// platform/seams/AppState.h). Any thread; none of these waits for Nano.
#pragma once

namespace nanoapp {

void appAway();        // the activity's onPause
void appFront();       // its onResume
void appLowMemory();   // onTrimMemory while it is away

}  // namespace nanoapp
