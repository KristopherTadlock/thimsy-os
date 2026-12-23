/*
 * Copyright (C) 2026 GammaOS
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

// nanoBootSequence() (NanoBootSequence.h): main.cpp's boot steps, moved verbatim, with main.cpp's
// LOG_TAG so the firmware's log is unchanged.

#define LOG_TAG "GammaOSNano"

#include <sys/resource.h>
#include <unistd.h>

#include <cutils/properties.h>
#include <utils/Log.h>

#include "NanoBootSequence.h"
#include "NanoMenu.h"

using namespace android;

// The early DRM master fd: defined by each main (main.cpp grabs it on non-Qualcomm SoCs).
extern int gEarlyDrmFd;

sp<NanoMenu> nanoBootSequence(void (*platformSteps)()) {
    setpriority(PRIO_PROCESS, 0, ANDROID_PRIORITY_DISPLAY);

    ALOGI("GammaOS Nano starting... (earlyDrmFd=%d)", gEarlyDrmFd);

    property_set("sys.gammaos.nano.drm_active", "0");

    if (platformSteps) platformSteps();

    sp<NanoMenu> nano = new NanoMenu();

    // waitForSurfaceFlinger() removed: on the DRM boot path, SF is not
    // needed at all (headless EGL + DRM direct).  On restart (boot_completed=1),
    // readyToRun() creates SurfaceComposerClient which waits internally.

    // Without its thread there is no menu, and main() would wait for ever with the screen held: end the
    // process, as NanoMenu::readyToRun does for a start that fails. Android's home then counts as stopped,
    // which lets the panel go and is what Back held for 10 s looks for before it starts Nano again;
    // thimsy-session starts Linux's again after its back-off.
    const status_t started = nano->run("GammaOSNano", PRIORITY_DISPLAY);
    if (started != NO_ERROR) {
        ALOGE("GammaOS Nano: the menu thread did not start (%d); exiting", (int)started);
        _exit(1);
    }

    return nano;
}
