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
//     this verb. The module runs "thimsy-update apply <path>", which checks the file, saves a copy
//     of the running system on the games drive and writes the new boot image into the spare half of
//     its pair; the start system does the rest at the next start. With sys.thimsy.update.nobackup=1
//     (Nano's question "Install without a way back?" was answered with yes; read and cleared here)
//     it runs "apply --without-backup <path>". thimsy-update writes sys.thimsy.update.state and
//     sys.thimsy.update.progress as it goes; one apply at a time. While
//     it runs, and until the restart that follows (kRestartWaitMs at most), a sleep becomes a doze
//     (the screen goes off, the card keeps being written).
//   - The menu's first frame on the screen (sys.thimsy.nano.menu_shown=1, which Nano's display raises
//     once its first flip has landed), once per session: on a boot that is no trial "thimsy-update
//     settle" ends an update that is over (its files on the games drive, the spare boot entry) and says
//     how it went in sys.thimsy.update.result.
//     The drives are checked and mounted at about that time, so the games drive may not be there yet:
//     thimsy-update then exits with kFilesLeft, and "settle" runs once more at each change of the drives
//     until the files are gone. A boot with no update behind it runs it once, whatever the drives do.
//   - On a trial boot (thimsy.slot=next on the command line, which boot.cmd adds) "thimsy-update
//     commit" makes the new system the card's, but not at the menu: drivers and services start after
//     it (rcD), and one that brings the system down there must leave a trial that falls back. The
//     commit comes once the menu has shown, rcD and the late drivers have finished (their marks in
//     /run/thimsy/boot) and kQuietMs more have passed; or at a power-off or reboot after both, which
//     waits for it. Without the menu, or without those marks, a trial is never committed. Not
//     sys.thimsy.nano.first_frame, which only says that Nano has lit the screen: a system whose menu
//     never comes would have been kept. The commit runs while the system is in use, so a sleep asked
//     for meanwhile becomes a doze too: a card whose slots are being changed is not suspended.
//   - A Nano that crashes on a trial boot (sys.thimsy.nano.crashes, which the session counts: a fatal
//     signal with no game running) starts the wait again, and from then on a switch-off keeps nothing
//     by itself. The third crash restarts the device, which uses up one of the trial's tries: a new
//     version whose menu cannot stay goes back to the old one without the player doing anything. A
//     menu that ends for a game, or that the session ends, has not crashed.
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
constexpr const char* kNoBackupKey = "sys.thimsy.update.nobackup";
constexpr const char* kNanoCrashesKey = "sys.thimsy.nano.crashes";   // the session's, since the boot
constexpr int kCrashesMost = 3;   // on a trial boot
constexpr const char* kVolumesKey = "sys.thimsy.volumes.serial";   // the session's: the list of drives changed
constexpr int kFilesLeft = 3;   // the exit status of a settle or commit that did not find the games drive
// How long the system runs on after the last of them before a trial is kept, how often their marks are
// looked for until then (on a trial boot only), and how long a shutdown waits for a commit.
constexpr Ms kQuietMs = 10000;
constexpr Ms kMarksPollMs = 1000;
constexpr Ms kCommitWaitMs = 10000;
constexpr Ms kRestartWaitMs = 60000;   // for the restart Nano asks for once the state is "ready"
constexpr const char* kTool = "/usr/libexec/thimsy/thimsy-update";
constexpr const char* kLog = "/run/thimsy/log/update.log";
// The suffix of an update file (tools/mkupdate.py, Nano's Linux Updater's scan).
constexpr const char* kSuffix = ".update.tar";

// A path Nano may hand over: absolute, under /storage/ (the data partition's emulated/0 or a
// drive), no "." or ".." component, ending in kSuffix.
bool acceptablePath(const std::string& path);

// The first line of a file in Nano's own folder that names an update file (kPreparedSource, and the
// Programs module's), "" when it cannot be read; *why says so for the log.
std::string sourceNamedIn(Context& ctx, const char* file, std::string* why);

// "thimsy.slot=next" is a word of the kernel command line.
bool trialBoot(const std::string& cmdline);

}  // namespace update

std::unique_ptr<Module> makeUpdateModule();

}  // namespace session
}  // namespace thimsy
