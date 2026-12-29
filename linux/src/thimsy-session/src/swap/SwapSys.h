// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// What thimsy-swap asks of the system, one call each, so that tests/swap_stack_test.cpp can stand in for
// the kernel and stop the program after any of them. RealSwapSys.cpp is the real one. An int result is
// 0 or an errno value, unless said otherwise.
#pragma once

#include <stdint.h>

#include <memory>
#include <string>
#include <vector>

namespace thimsy {
namespace swap {

// One line of a device-mapper table, in sectors of 512 bytes.
struct DmTarget {
    uint64_t start = 0;
    uint64_t length = 0;
    std::string type;
    std::string params;
    bool operator==(const DmTarget& o) const {
        return start == o.start && length == o.length && type == o.type && params == o.params;
    }
};

struct DmInfo {
    unsigned major = 0;
    unsigned minor = 0;
    std::vector<DmTarget> table;   // the live one
    bool loaded = false;           // another waits to take its place
};

struct Space {
    int64_t total = 0;
    int64_t free = 0;
};

class SwapSys {
 public:
    virtual ~SwapSys() = default;

    // ---- /proc and /sys files ----
    virtual int read(const std::string& path, std::string* text) = 0;
    virtual int write(const std::string& path, const std::string& text) = 0;

    // ---- Device mapper ----
    virtual int dmCreate(const std::string& name) = 0;
    virtual int dmLoad(const std::string& name, const std::vector<DmTarget>& table) = 0;
    // Takes the waiting table into use: the device pauses, changes and goes on inside this one call.
    virtual int dmSwitch(const std::string& name) = 0;
    virtual int dmClear(const std::string& name) = 0;   // drops the waiting table
    virtual int dmRemove(const std::string& name) = 0;
    virtual int dmInfo(const std::string& name, DmInfo* info) = 0;   // ENXIO: there is none

    // ---- The key ----
    // Random bytes into a "logon" key of this process, which goes with the process.
    virtual int makeKey(const std::string& description, size_t bytes) = 0;
    virtual void dropKey() = 0;

    // ---- The games drive ----
    // Everything below is on the drive itself, past the cover. EMEDIUMTYPE: not exFAT.
    virtual int openDrive(const std::string& path) = 0;
    virtual int space(Space* s) = 0;
    virtual int makeFolder() = 0;            // also hides it; something else under the name goes
    virtual int removeFolder() = 0;          // ENOTEMPTY: there is more in it
    virtual int makeFile() = 0;              // empty, hidden; EEXIST: there is one
    virtual int openFile() = 0;
    virtual int reserve(int64_t bytes) = 0;  // the file is at least so large, its room taken, on the card
    virtual int cut(int64_t bytes) = 0;      // on the card as well
    virtual int fileSize(int64_t* bytes) = 0;   // ENOENT: there is none
    virtual int removeFile() = 0;
    // The empty folder over it, for the main system.
    virtual int cover(const std::string& drive) = 0;
    virtual int uncover(const std::string& drive) = 0;   // 0 as well when there is none
    // Whether nothing but this program can reach the folder; else who can.
    virtual bool covered(std::string* who) = 0;

    // ---- The loop device ----
    // On the open file; it goes by itself once nothing holds it.
    virtual int loopAttach(unsigned* minor) = 0;
    virtual int loopFit(unsigned minor) = 0;   // takes the file's size
    virtual void loopLetGo() = 0;              // this program's own hold
    virtual bool loopBound(unsigned minor) = 0;

    // ---- The swap area ----
    virtual int swapHeader(int64_t bytes) = 0;
    virtual int swapOn() = 0;
    virtual int swapOff() = 0;
    virtual int dropHeader() = 0;   // the header's page is free again

    // ---- This program's note, which outlives it (root's folder in /run) ----
    virtual int readNote(std::string* text) = 0;
    virtual int writeNote(const std::string& text) = 0;

    virtual int64_t nowMs() = 0;
    virtual void sleepMs(int64_t ms) = 0;
    virtual bool stopped() = 0;   // a signal asked it to end
};

std::unique_ptr<SwapSys> makeRealSwapSys();

constexpr const char* kFolder = ".thimsy-swap";
constexpr const char* kFile = "pages";
constexpr const char* kRunDir = "/run/thimsy-swap";

}  // namespace swap
}  // namespace thimsy
