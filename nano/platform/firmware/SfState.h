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

// What NanoMenu holds of SurfaceFlinger's, for the files named Sf*.cpp here. These were members of NanoMenu
// itself; AL-05 put them together so that NanoMenu.h needs none of SurfaceFlinger's headers. Same names, same
// order, so they still go in the same order when Nano ends.
#pragma once

#include <binder/IBinder.h>
#include <gui/Surface.h>
#include <gui/SurfaceComposerClient.h>
#include <gui/SurfaceControl.h>
#include <signal.h>
#include <unistd.h>
#include <utils/Log.h>
#include <utils/RefBase.h>

#include <vector>

#include "NanoMenu.h"

namespace android {

struct SfState {
    sp<SurfaceComposerClient> mSession;
    sp<IBinder> mDisplayToken;
    std::vector<sp<IBinder>> mSecondaryDisplayTokens; // GammaOS: secondary display tokens
    std::vector<sp<SurfaceControl>> mSecondaryWallpaperControls; // GammaOS: wallpaper on secondaries
    std::vector<sp<Surface>> mSecondarySurfaces; // GammaOS: keep refs alive
    sp<SurfaceControl> mFlingerSurfaceControl;
    sp<Surface> mFlingerSurface;

    // Told when SurfaceFlinger dies. NanoMenu was this itself; the connection holds it weakly, as it held
    // NanoMenu, so it is kept here.
    class Death : public IBinder::DeathRecipient {
     public:
        explicit Death(NanoMenu* menu) : mMenu(menu) {}
        void binderDied(const wp<IBinder>&) override {
            ALOGD("SurfaceFlinger died, exiting...");
            kill(getpid(), SIGKILL);
            if (sp<NanoMenu> menu = mMenu.promote()) menu->requestExit();
        }
     private:
        const wp<NanoMenu> mMenu;
    };
    const sp<Death>& death(NanoMenu* menu) {
        if (mDeath == nullptr) mDeath = new Death(menu);
        return mDeath;
    }
    sp<Death> mDeath;
};

}  // namespace android
