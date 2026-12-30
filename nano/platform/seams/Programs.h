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

// Programs: the emulators, cores and browser that are files on the games drive, which the player may remove and
// get back (linux/docs/programs.md 7, CU-PROGRAMS; Settings > Programs is NanoMenuPrograms.cpp).
//
//   Linux (platform/linux/ProgramsMenu.cpp, over Programs.h): the system's list, what thimsy-session says of the
//     drive, and its requests programs:remove and programs:get. Not listed on an image that has its programs in
//     the system.
//   Android and the host (platform/firmware/Programs.cpp, platform/host/Programs.cpp): never listed. An app is
//     installed or not, and the package manager has it. The host's can be scripted (its own comment).
//
// Every text comes back in the player's language. Unless a comment says otherwise a function may be called from
// any thread, takes no longer than a lock, and reads no file after the first call.
#pragma once

#include <string>
#include <vector>

namespace nanoseam {
namespace programs {

// Whether this system has programs on the games drive: the Settings row is shown, and the rest means something.
bool listed();
// Raised when anything view() or takeResult() says may have changed: one atomic read, for a frame.
unsigned changes();
// Raised when what counts as installed changed: the lists made from it are to be made again. The same.
unsigned installs();

enum class Drive { Unknown, Preparing, NoDrive, None, Ready };   // None: it has not one of the programs
enum class State { Unknown, Installed, Missing, Partly, Other, Damaged };   // Unknown: the drive is not ready
struct Row {
    std::string group, name, version;   // group: what remove() and get() take
    long long bytes = 0;                // on the drive when installed
    State state = State::Unknown;
};
struct View {
    Drive drive = Drive::Unknown;
    std::vector<Row> rows;   // one per group, by name
    int copying = -1;        // the percent while programs are being copied, else -1
    std::string group;       // what is being copied, when this process asked for it ("*": all)
};
View view();

// Why this core (any name Nano gives it) or, with no core, this app cannot start now: the sentence to show, ""
// when it can or when that is not known. Asked before Nano gives up its screen.
std::string refusal(const std::string& coreSo, const std::string& package);
// The sentence for "program:<why>:<id>", the argument of the launch_failed notice and a refused start's reason;
// "" for any other text.
std::string troubleText(const std::string& trouble);
// Why nothing can be removed or got back now (the drive is not ready), or "".
std::string driveProblem(const std::string& name);

// The next two wait for the session, 20 s or twice that: a worker thread. "" when done, else the sentence to show.
std::string remove(const std::string& group);
// Looks for the update file, as System Update does, and has its programs copied: "" once that runs. How it went
// comes with takeResult.
std::string get(const std::string& group);
// The copying has ended since the last call: true once, with its group ("" when another process asked) and, when
// it failed, the sentence to show. An atomic read while there is nothing.
bool takeResult(std::string* group, std::string* error);

// The drive has no programs and this start has not said so yet: the notice, else "". Reads a file while the
// drive has none.
std::string emptyNotice();
void emptyNoticeShown();   // not again until the system is started again

}  // namespace programs
}  // namespace nanoseam
