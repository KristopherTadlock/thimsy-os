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

// The Linux platform's createPlatform() (docs/linux/IMPLEMENTATION.md B.6, G7-main): what
// main_linux.cpp installs, after its own set-up (the log file, the property store, the control
// keys). Each service is wired in here by the G7 step of its area, from platform/linux/<Area>*.cpp.

#include <string.h>

#include <memory>

#include "NanoPlatform.h"
#include "Launcher.h"  // G7-launch-b
#include "display/Display.h"  // G7-display
#include "AudioPull.h"  // G7-audio
#include "Volumes.h"
#include "Power.h"  // G7-power
#include "actions/SystemActions.h"  // G7-power
#include "InputPolicy.h"  // G7-input
#include "actions/Network.h"  // G7-net
#include "Boot.h"  // W6-boot
#include "Capabilities.h"  // W6-caps
#include "Settings.h"  // W6-caps
#include "SysSeams.h"  // the session's answers, for the radios (W40-D14b)
#include "ControlKeys.h"  // the session's restart-nano, for the Screen Orientation (W40-D4b)
#include "Emulators.h"  // W8-EMU
#include "GamePause.h"  // W28-android-pause
#include "ExternalPads.h"  // W31-external-controllers

std::unique_ptr<nanoplat::Platform> nanoplat::createPlatform(const PlatformArgs& args) {
    std::unique_ptr<Platform> platform(new Platform);
    // The services, one line each (G7 steps).
    platform->display = nanolinux::display::create(nanolinux::display::createKms());  // G7-display
    platform->launcher = nanolinux::launcher::create(platform->display.get());  // G7-launch-b
    platform->audio = nanolinux::makeAudio();
    platform->volumes = nanolinux::makeVolumes();   // /run/thimsy/volumes.json
    platform->power = nanolinux::power::create();  // G7-power
    // The radios' daemons and wpa-action APPLY are root's: the session runs them (OA-27, W40-D14b).
    nanolinux::actions::Options actionOptions;
    actionOptions.ask = nanolinux::sysseams::asker();
    platform->actions = nanolinux::actions::create(actionOptions);  // G7-power
    nanolinux::input::Options inputOptions;
    for (int i = 1; i < args.argc; ++i) inputOptions.overlay |= strcmp(args.argv[i], "--overlay") == 0;
    platform->input = nanolinux::input::create(inputOptions);  // G7-input
    nanolinux::net::Options netOptions;
    netOptions.ask = nanolinux::sysseams::asker();
    platform->net = nanolinux::net::create(netOptions);  // G7-net: wpa_supplicant and bluetoothctl
    platform->boot = nanolinux::boot::create();  // W6-boot: Nano always owns the boot; nothing waits
    platform->caps = nanolinux::caps::create();  // W6-caps: only what Linux implements
    // W6-caps: Nano's preferences; unknown keys fail closed. The Wi-Fi and Bluetooth switches go
    // through the actions above (Platform declares actions before settings, so they outlive it).
    // A new Screen Orientation turn starts Nano again, through the session (ORIENT W40-D4b).
    platform->settings = nanolinux::settings::create(
            platform->actions.get(), []() { nanolinux::controlkeys::sessionRequest("restart-nano"); });
    platform->emulators = nanolinux::makeEmulators();  // W8-EMU: the image's cores; no apps
    {
        // W28-android-pause: the stage's pause and resume; KEEPRUN's park asks Cap::KeepRunning.
        nanolinux::gamepause::Options pauseOptions;
        const nanoplat::Capabilities* caps = platform->caps.get();
        pauseOptions.keepRunning = [caps] { return caps != nullptr && caps->has(nanoplat::Cap::KeepRunning); };
        platform->pause = nanolinux::gamepause::create(std::move(pauseOptions));
    }
    platform->pads = nanolinux::externalpads::create();  // W31-external-controllers: thimsy-padd's pads
    nanolinux::externalpads::useSlotNames();  // the shared slot readers read padd's file (NanoSlots.h)
    return platform;
}
