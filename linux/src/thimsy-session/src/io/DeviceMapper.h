// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Device mapper, asked directly (the image has no dmsetup): the swap file's encryption (swap/SwapSys.h) and
// the programs' checked files (io/ProgramMounts.h). An int result is 0 or an errno value; ENXIO when there
// is no such device, or no device mapper.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

struct dm_ioctl;

namespace thimsy {
namespace session {

// One line of a table, in sectors of 512 bytes.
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
    std::vector<DmTarget> table;   // the live one; from status(), params are the target's status line
    bool loaded = false;           // another waits to take its place
};

class DeviceMapper {
 public:
    DeviceMapper() = default;
    ~DeviceMapper();
    DeviceMapper(const DeviceMapper&) = delete;
    DeviceMapper& operator=(const DeviceMapper&) = delete;

    int create(const std::string& name, bool readOnly = false);
    // secret: the kernel wipes its copy of the table (a key's name is in it).
    int load(const std::string& name, const std::vector<DmTarget>& table, bool readOnly = false, bool secret = false);
    // Takes the waiting table into use: the device pauses, changes and goes on inside this one call. No file
    // system on it is frozen for that.
    int resume(const std::string& name);
    int clear(const std::string& name);   // drops the waiting table
    // deferred: the device goes with whoever has it open last, and this succeeds.
    int remove(const std::string& name, bool deferred = false);
    int table(const std::string& name, DmInfo* info);
    int status(const std::string& name, DmInfo* info);
    int list(std::vector<std::string>* names);

 private:
    static struct dm_ioctl* head(std::vector<char>* b);
    static std::vector<char> header(const std::string& name);
    int control(unsigned long request, std::vector<char>* b);
    int ask(const std::string& name, uint32_t flags, DmInfo* info);

    int fd_ = -1;
};

}  // namespace session
}  // namespace thimsy
