// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// System Update (linux/docs/update.md; DECISIONS.md CU-UPDATER): the session's side of
// thimsy-update.
//
//   - Verb "update:<path>", and "update" alone, which takes the path from sys.gammaos.ota.package
//     (or, when that is empty because the path is longer than a key holds, from the first line of
//     /run/thimsy/update/source, which Nano's Linux Updater writes when it prepares the file):
//     Nano's System Update writes that key and sys.gammaos.ota.prestage=1, the key Android's init
//     starts its flasher on; Nano's Linux control-key row (controlkeys.d/ota.inc) turns that into
//     this verb. The module runs "thimsy-update apply <path>", which writes
//     sys.thimsy.update.state and sys.thimsy.update.progress as it goes; one apply at a time. While
//     it runs, a sleep becomes a doze (the screen goes off, the card keeps being written).
//   - The menu's first frame on the screen (sys.thimsy.nano.menu_shown=1, which Nano's display raises
//     once its first flip has landed), once per session: on a boot that is no trial "thimsy-update
//     settle" clears a trial that failed and says so in sys.thimsy.update.result.
//   - On a trial boot (thimsy.slot=next on the command line, which boot.cmd adds) "thimsy-update
//     commit" makes the new system the card's, but not at the menu: drivers and services start after
//     it (rcD), and one that brings the system down there must leave a trial that falls back. The
//     commit comes once the menu has shown, rcD and the late drivers have finished (their marks in
//     /run/thimsy/boot) and kQuietMs more have passed; or at a power-off or reboot after both, which
//     waits for it. Without the menu, or without those marks, a trial is never committed. Not
//     sys.thimsy.nano.first_frame, which only says that Nano has lit the screen: a system whose menu
//     never comes would have been kept.
//
// A child that dies without writing its state (a crash, a signal) leaves "failed:crashed", so
// Nano's progress screen never waits for ever.
#pragma once

#include <cstddef>
#include <memory>
#include <string>

#include "core/Module.h"

namespace thimsy {
namespace session {

namespace update {

constexpr const char* kVerb = "update";
constexpr const char* kPackageKey = "sys.gammaos.ota.package";
constexpr const char* kPreparedSource = "/run/thimsy/update/source";
constexpr size_t kPreparedSourceMax = 8192;   // a path, and a line Nano keeps for itself; a longer file is refused
constexpr const char* kStateKey = "sys.thimsy.update.state";
constexpr const char* kProgressKey = "sys.thimsy.update.progress";
constexpr const char* kMenuShownKey = "sys.thimsy.nano.menu_shown";
// How long the system runs on after the last of them before a trial is kept, how often their marks are
// looked for until then (on a trial boot only), and how long a shutdown waits for a commit.
constexpr Ms kQuietMs = 10000;
constexpr Ms kMarksPollMs = 1000;
constexpr Ms kCommitWaitMs = 10000;
// S03modules' marks (init/lib.sh, thimsy_mark): drivers are left to load after the menu, and they have.
constexpr const char* kLateModules = "/run/thimsy/boot/late-modules";
constexpr const char* kLateModulesDone = "/run/thimsy/boot/late-modules-done";
constexpr const char* kTool = "/usr/libexec/thimsy/thimsy-update";
constexpr const char* kLog = "/run/thimsy/log/update.log";
// The suffix of an update file (tools/mkupdate.py, Nano's Linux Updater's scan).
constexpr const char* kSuffix = ".update.tar";

// A path Nano may hand over: absolute, under /storage/ (the data partition's emulated/0 or a
// drive), no "." or ".." component, ending in kSuffix.
bool acceptablePath(const std::string& path);

// "thimsy.slot=next" is a word of the kernel command line.
bool trialBoot(const std::string& cmdline);

}  // namespace update

std::unique_ptr<Module> makeUpdateModule();

}  // namespace session
}  // namespace thimsy
