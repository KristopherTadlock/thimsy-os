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

// The host's overlay layer (platform/seams/OverlayLayer.h; FakeOverlayLayer.cpp). There is no
// compositor on the host: the layer's state is the seam's Book, and each call is told to the runner as
// {"ev":"overlay","op":"create"|"show"|"hide"|"crop"|"opaque"|"frame"|"gate"|"destroy",...} with
// "applied": whether the Book had something to tell a compositor. A show is marked "stale": true when
// no frame was presented since create or the last hide (the deferred-show rule). A crop carries
// "crop": [left,top,right,bottom], or "none" when it lifts the crop, and is followed by the show or
// hide it asked for. Of the frames, only the first after create or a hide is an event, so a shown menu
// does not write a line per frame; and destroy is an event only when there was a layer (every Nano's
// teardown calls it). present() swaps the caller's surface as render() did before (the GL stub's
// eglSwapBuffers). These rules are tested in test/host/headless/tests/fake_overlaylayer_test.cpp.
//
// TODO(OVERLAY-NANO): no scenario reads these events yet. nano-headless leaves out the --overlay instance
// (main_headless.cpp), so no host scenario can raise the overlay. When OVERLAY-NANO brings `--overlay`
// to the host, add the scenario overlay.md section 11 names for O2: a debug summon gives one create
// (at start), one first frame, then one show with "stale": false; Back gives one hide; the game
// pause's events (FakeGamePause) pair with them.
#pragma once

#include "platform/seams/OverlayLayer.h"

namespace nanohost {

// Whether the fake can make a layer (OverlayLayer.h available()). true by default, as on Android.
void setOverlayLayerAvailable(bool available);

// The fake layer's state now (a copy).
nanoseam::overlaylayer::Book overlayLayerBook();

// Back to the initial state (tests only): no layer, available. Records nothing.
void resetOverlayLayerForTest();

}  // namespace nanohost
