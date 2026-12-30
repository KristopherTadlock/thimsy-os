// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The programs' files on the games drive (linux/docs/programs.md 1.1, 4.3 and 4.6): what is there, by name
// and size alone, taking a group away, and the folder tree the user sees. Folders are opened part by part
// from the drive without following a link: the drive is the user's, and a computer can write it.
#pragma once

#include <stdint.h>
#include <time.h>

#include <map>
#include <string>
#include <vector>

#include "core/Programs.h"

namespace thimsy {
namespace session {
namespace programs {

// A program's file as a launch found it damaged: that holds until the file is another one.
struct FileMark {
    uint64_t size = 0;
    int64_t sec = 0;
    int64_t nsec = 0;
    bool operator==(const FileMark& o) const { return size == o.size && sec == o.sec && nsec == o.nsec; }
};
using Marks = std::map<std::string, FileMark>;   // by the file's name

// Each listed program's file on the drive at `drive`. Marks of files that have changed or gone are dropped.
std::map<std::string, FileState> lookAt(const std::string& drive, const List& list, Marks* damaged);
bool markOf(const std::string& drive, const Program& p, FileMark* mark);

// Deletes the group's files, those of other versions and half written ones too. 0, or the first error.
int removeGroup(const std::string& drive, const List& list, const std::string& group);

// The folders of `Linux/`, the .nomedia files and last README.txt, a copy of `readme`: what is missing of
// them. Nothing is replaced. 0, or the first error, and then no README, so it is done again.
int makeTree(const std::string& drive, const std::string& readme);
bool treeIsThere(const std::string& drive);

}  // namespace programs
}  // namespace session
}  // namespace thimsy
