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

// The programs that are files on the games drive (linux/docs/programs.md, CU-PROGRAMS): the system's list and
// what the session last said of the drive. The rule everything here that asks "is this emulator installed"
// goes by: a program of the list counts as installed, but for one that is missing from a drive that is ready.
// So a drive that is late, away or empty changes nobody's chosen emulator, defaults or playlists. A path that
// no program provides is looked for in the file system, and so is every path on a system without a list.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "NanoEmuDefs.h"

namespace nanolinux {
namespace programs {

constexpr const char* kListFile = "/usr/share/thimsy/programs.json";
constexpr const char* kLookFile = "/run/thimsy/programs.json";       // the session's
constexpr const char* kRevKey = "sys.thimsy.programs.rev";           // raised after each write of it

struct Program {
    std::string id, group, name, version;
    long long size = 0;
    std::vector<std::string> provides;   // the paths a launch names: a program, or a core's .so
};

// The list's text. False with *why, and no program, for a list of another format or a broken one: it is refused
// as a whole. Keys it does not know are passed over.
bool parseList(const std::string& text, std::vector<Program>* out, std::string* why);

// What the session says of the boot card's games drive. Unknown: nothing yet.
enum class Drive { Unknown, Preparing, NoDrive, None, Ready };
enum class Condition { Ok, Missing, Other, Damaged };
struct Look {
    Drive drive = Drive::Unknown;
    std::map<std::string, Condition> programs;   // by id; only while Ready
};
// kLookFile's text; Unknown for a file of another format or a broken one.
Look parseLook(const std::string& text);

struct Snapshot {
    std::vector<Program> list;
    Look look;

    const Program* byId(const std::string& id) const;
    const Program* providing(const std::string& path) const;   // nullptr: no program does
    Condition conditionOf(const Program& p) const;             // Ok while the drive is not Ready
    bool counts(const Program& p) const { return conditionOf(p) != Condition::Missing; }
    // Why a command cannot start with the programs as last seen, for the first of its words that a program
    // provides: "missing", "other", "damaged", "nodrive" or "preparing", and the program's id. False: it can,
    // or nothing is known yet.
    bool refuses(const std::vector<std::string>& words, std::string* why, std::string* id) const;
};

// The list and the last look. Any thread; the files are read at the first call and the look again when kRevKey
// changes (on the store's watcher thread), never by the caller.
std::shared_ptr<const Snapshot> current();
// Called when a look changed what counts as installed, on the watcher thread, before Nano's screen is woken.
// One handler; empty: none.
void setChangeHandler(std::function<void()> handler);
// How often the look was read again, and how often that changed what counts as installed (0: never). Atomic reads.
unsigned changes();
unsigned installs();

// emudefs::installed, asked here first: the definition's program under `root` (tests), or in the list.
bool installed(const android::nanoemudefs::Definition& def, const std::string& root = std::string());
// A core's file, given by its path on the image: a program of the list, else a non-empty regular file under root.
bool coreThere(const std::string& path, const std::string& root = std::string());

// Tests: other files, read at once ("" for none), instead of the image's.
void useFilesForTest(const std::string& list, const std::string& look);

}  // namespace programs
}  // namespace nanolinux
