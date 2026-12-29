// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Programs that are files on the games drive (linux/docs/programs.md; DECISIONS.md CU-PROGRAMS): the
// system's list of them, which of them a command needs, and what the last look at the drive found. Pure:
// io/ProgramFiles.h looks at the drive, io/ProgramMounts.h mounts, modules/Programs.h decides when.
//
// A system without the list has every program in it, and nothing here applies.
#pragma once

#include <stdint.h>

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "io/DeviceMapper.h"

namespace thimsy {
namespace session {
namespace programs {

constexpr const char* kListFile = "/usr/share/thimsy/programs.json";
constexpr const char* kLookFile = "/run/thimsy/programs.json";
constexpr const char* kProgramsFolder = "Linux/opt";   // on the games drive

struct Program {
    std::string id;
    std::string kind;      // program, core or data
    std::string group;
    std::string name;
    std::string folder;    // under kProgramsFolder
    std::string file;      // <id>-<12 hex>.img
    uint64_t size = 0;
    uint64_t dataBlocks = 0;
    std::string root;      // the hash tree's digest
    std::vector<std::string> provides;
    std::vector<std::string> with;
};
using List = std::vector<Program>;

// False (with *err) for another format or an entry that is not as it has to be: the list as a whole.
bool parseList(std::string_view text, List* out, std::string* err);
const Program* byId(const List& list, const std::string& id);

// Whether this file name is one of the program's, of any version; part: or one half written.
bool isFileOf(const std::string& id, std::string_view name, bool part = false);
// The checked device's table over the loop device `dev`.
DmTarget verityTarget(const Program& p, const std::string& dev);

// ---- What a command needs ----

struct Need {
    const Program* program = nullptr;
    bool required = false;   // the command names it; what comes along with it may be missing
};
// The programs whose `provides` has a word of the command, what comes with them, all cores that are there
// when RetroArch starts without one, and the shared data that is there: a launch does not see what the
// session has mounted below /usr. Empty: the command is in the system.
std::vector<Need> needed(const List& list, const std::vector<std::string>& argv,
                         const std::function<bool(const std::string& id)>& there);

// ---- The last look at the drive ----

enum class DriveState { Preparing, NoDrive, None, Ready };
enum class FileState { Ok, Missing, Other, Damaged };
const char* toString(DriveState s);
const char* toString(FileState s);

struct Look {
    DriveState state = DriveState::NoDrive;
    std::string drive;   // /storage/<id>, "" without one
    std::map<std::string, FileState> programs;   // every listed one, once the drive is there
    bool operator==(const Look& o) const { return state == o.state && drive == o.drive && programs == o.programs; }
};
// None or Ready, by its programs.
DriveState stateOf(const std::map<std::string, FileState>& programs);
// kLookFile's text.
std::string lookJson(const Look& look);

// The boot card's games drive, from volumes.json's text.
struct GamesDrive {
    std::string id;
    std::string path;        // "" while it is not mounted
    bool writable = false;
    bool checking = false;   // it is there, and comes once its check is over
};
GamesDrive gamesDriveOf(std::string_view volumesJson);

// ---- Why a program cannot run ----

constexpr const char* kTrouble = "program:";
// "program:<why>:<id>", in a request's answer and in the notice launch_failed.
std::string trouble(const std::string& why, const std::string& id);
bool isTrouble(const std::string& text);
// Of the first required one that is not there; "" when all are.
std::string troubleOf(const Look& look, const std::vector<Need>& needs);

}  // namespace programs
}  // namespace session
}  // namespace thimsy
