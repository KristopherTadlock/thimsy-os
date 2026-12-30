// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The programs on the games drive as an update sees them (linux/docs/programs.md, 1 and 6): the list a
// system has of them, their files below Linux/opt, copying one there, and deleting what no system in use
// names. A system without the list has its programs in itself, and nothing here is done for it.
#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <vector>

#include "Card.h"
#include "Disk.h"

namespace thimsy {
namespace update {

constexpr const char* kProgramsFolder = "Linux/opt";
constexpr const char* kProgramList = "/usr/share/thimsy/programs.json";
constexpr size_t kMaxProgramList = 1u << 20;

struct Program {
    std::string id, group, folder, file, sha;
    uint64_t size = 0;
    std::string path() const { return folder + "/" + file; }   // below Linux/opt
};

struct ProgramList {
    std::vector<Program> programs;
    const Program* find(const std::string& id) const;
    std::set<std::string> folders() const;
};

// The list's text. False with *err for a list of another format, or one with an entry whose file could be
// anywhere but in its own folder.
bool parseProgramList(const std::string& text, ProgramList* out, std::string* err);
// One or two parts of [a-z0-9_-].
bool isProgramFolder(const std::string& s);
// <id>-<12 hex digits>.img, or that with .part behind it.
bool isProgramFile(const std::string& name);

// The size of the file under the program's name on the drive. False when none is there.
bool programSize(const std::string& games, const Program& p, uint64_t* size);
inline bool programThere(const std::string& games, const Program& p) {
    uint64_t size = 0;
    return programSize(games, p, &size) && size == p.size;
}

// The same, and every byte is the list's: a launch may have found a bad block in a file of the right size.
bool programWhole(const std::string& games, const Program& p);

// Puts the program's file, at `at` in from, into its place: beside it as <file>.part, flushed, read back,
// and only then under its name. The folder is not flushed. False with *err, whose first word is the reason
// (damaged, io, readback); nothing of it is left then.
bool copyProgram(const std::string& games, const Program& p, const Disk& from, uint64_t at, const Moved& writing,
                 const Moved& reading, std::string* err);

// Deletes, in these folders of Linux/opt and in those of the lists, the program files that none of the lists
// names, and flushes. Without a list nothing is deleted. What cannot be deleted stays: the next settle tries again.
void cleanPrograms(const std::string& games, const std::vector<const ProgramList*>& inUse, std::set<std::string> folders);

}  // namespace update
}  // namespace thimsy
