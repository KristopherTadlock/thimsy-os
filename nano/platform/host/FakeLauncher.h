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

// The host's nanoplat::Launcher (docs/linux/IMPLEMENTATION.md B.6, D.3): the Linux launcher's
// behaviour with nothing started.
//
// - commit writes the handshake as the firmware and Linux do (the store keeps the keys; the host
//   platform's {"ev":"prop"} events show every write in order).
// - A write of the trigger (do_launch=1, service.bootanim.nano_retroarch=1) in a commit is a launch,
//   as the control keys make it on Linux: the request is read from the store's handshake keys at
//   that write (with the full value commit() wrote to a key wherever the store kept an older one:
//   it refuses a value too long for a property), and a second trigger with the same request within
//   3 s is the same launch.
// - launch() records the request and tells the runner with a {"ev":"launch"} event ("kind" Core or
//   Package, "package", "core", "rom", "system", "intent", "trigger"), which the scenarios'
//   expect_launch reads (tests/e2e/nano_scenario.py). The display is not handed over: Nano exits
//   after a launch, and the runner starts Nano again (child_exit).
// - With the app's features Nano stays open instead (AL-06), and the test says what became of the game:
//   sys.thimsy.host.launch_error is why the next starts fail ("": they do not), and with
//   sys.thimsy.host.game_runs=1 the game still runs whenever Nano looks. A new game takes the place of
//   the one that runs, and resume() is a {"ev":"launch_resume"} event.
// - The "child" ends by itself after a scripted delay (pollChild), or on requestChildQuit (SIGTERM).
//   When pollChild reports its end, launch_app, launch_intent, launch_core and launch_rom are
//   cleared, as Android's framework and the Linux launcher do at a launch's end.
// - runningEmulators: the fake child's emulator while it runs, and after requestChildQuit until
//   pollChild reports its end (a game still closing; a core launch is RetroArch,
//   com.retroarch.aarch64; a package launch its package, "" being RetroArch), as Linux maps the
//   game's executable. retroarchFiles: Linux's layout (FakeLauncherOptions::retroarchConfig, its
//   folder's config/, paths as they are), ready while that folder is there (W37-arcade).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "NanoFeatures.gen.h"
#include "NanoPlatform.h"

namespace nanohost {

struct FakeLauncherOptions {
    bool exitsOnLaunch = !feature::kStaysOpen;   // nanoExitsOnLaunch(): as the platform whose features it has
    int childExitAfterMs = 0;     // pollChild reports the child's end this long after the launch
    int childExitStatus = 0;
    std::string retroarchConfig = "/storage/.config/retroarch/retroarch.cfg";  // as Linux's launcher
};

std::unique_ptr<nanoplat::Launcher> createFakeLauncher(const FakeLauncherOptions& options = FakeLauncherOptions());

// What the most recently made fake launcher has done, for tests.
struct LaunchRecord {
    std::vector<nanoplat::LaunchRequest> requests;   // every launch, in order
    int quits = 0;                                    // requestChildQuit calls with a child running
};
LaunchRecord launchRecord();

}  // namespace nanohost
