// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Programs module: the emulators, cores, browser and PortMaster that are files on the games drive
// (linux/docs/programs.md 4; DECISIONS.md CU-PROGRAMS). It does nothing on a system without the list
// /usr/share/thimsy/programs.json, which has its programs in it.
//
//   - Once the menu has shown it looks which programs are there, by name and size alone, and writes
//     /run/thimsy/programs.json for Nano. It looks again when the drives change, when the first start has
//     prepared the drive, after a request of its own, after an update was kept or put back, and after a launch
//     that found something wrong. No timer runs but while the first start is at work beyond the usual time.
//   - For a launch it says what is wrong with the programs the command needs (programTrouble), and mounts them
//     (mountPrograms, io/ProgramMounts.h). A block that is not the one the list names is a read error for the
//     program; the module sees that once the launch is over (programsDone).
//   - RetroArch's shaders are mounted for Nano too, over the system's empty folder, while the drive is there.
//   - `programs:look`, `programs:remove:<group>` and `programs:get:<group>` or `:*` (thimsy-update programs).
//   - Safely Remove: refused while a launch has a program of the drive mounted; else the shaders go first.
//   - It makes the folder tree Linux/ on a games drive that has none.
#pragma once

#include <memory>

#include "core/Module.h"
#include "core/Programs.h"

namespace thimsy {
namespace session {

class ProgramSys;

namespace programs {

constexpr const char* kVerb = "programs";
constexpr const char* kKeyRev = "sys.thimsy.programs.rev";       // raised after each change of kLookFile
constexpr const char* kKeyState = "sys.thimsy.programs.state";   // thimsy-update's, while it copies
constexpr const char* kSourceFile = "/run/thimsy/update/programs-source";
constexpr const char* kReadmeFile = "/usr/share/thimsy/linux-folder/README.txt";
constexpr const char* kFirstBootLock = "/run/thimsy/boot/firstboot.lock";   // D60firstboot's
constexpr const char* kShaders = "retroarch-shaders";
constexpr const char* kShaderFolder = "/usr/share/retroarch/shaders";
constexpr const char* kInUse = "A program on this card is running. Close it and try again.";

constexpr Ms kFirstBootPollMs = 5000;
constexpr Ms kLookAgainMs = 3000;     // after a drive was let go that stays after all
constexpr int kReleaseWaitMs = 2000;  // the kernel frees the loop devices a moment after their last user

}  // namespace programs

std::unique_ptr<Module> makeProgramsModule();
// For tests: with these system calls, which also run on fake hardware.
std::unique_ptr<Module> makeProgramsModuleWith(std::unique_ptr<ProgramSys> sys);

}  // namespace session
}  // namespace thimsy
