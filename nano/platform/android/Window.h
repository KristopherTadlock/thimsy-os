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

// The app's window, as its Kotlin side sees it (Window.cpp; the seam is platform/seams/Window.h). Called
// on the app's main thread, from the callbacks of the SurfaceView Nano is shown in.
#pragma once

struct ANativeWindow;

namespace nanoapp {

// surfaceCreated and surfaceChanged. Nano holds a reference of its own.
void windowReady(ANativeWindow* window, int width, int height);
// surfaceDestroyed. Returns once Nano no longer draws on the window, or after three seconds.
void windowGone();

}  // namespace nanoapp
