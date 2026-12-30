// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Mounts programs from their files on the games drive (linux/docs/programs.md 4.1), in two halves:
//
//   mountPrograms, before the fork: each file on a read-only loop device with direct I/O, a dm-verity device
//   over it with the digest from the system's list, and a detached mount of its EROFS image, which is
//   attached nowhere. From then on the kernel cleans up by itself, also when the session dies: the last
//   mount and descriptor take the device, and that takes the loop device.
//
//   applyPrograms, in the child, in its own mount namespace and still root: the mounts go to /opt/<id>, on a
//   small read-only tmpfs, and an overlay on /usr shows them together with the system.
//
// Each block a program reads is checked by the kernel, so the file may be anybody's to write.
#pragma once

#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/Programs.h"

namespace thimsy {
namespace session {

// The system calls. Each int result is 0 or an errno value.
class ProgramSys {
 public:
    virtual ~ProgramSys() = default;
    // The program's file below the drive, no link followed; EINVAL when it is no regular file.
    virtual int openFile(const std::string& drive, const std::string& path, int* fd, uint64_t* size) = 0;
    // A read-only loop device for it, which goes once nothing uses it: its descriptor and its node.
    virtual int attachLoop(int file, const std::string& name, int* fd, std::string* node) = 0;
    // EBUSY: the name is taken. ENXIO: the kernel has no device mapper, or its module is not loaded.
    virtual int createDevice(const std::string& name) = 0;
    virtual int loadTable(const std::string& name, const DmTarget& table) = 0;   // EINVAL: also no such target
    virtual int resumeDevice(const std::string& name) = 0;
    // The device's own descriptor, and its node.
    virtual int openDevice(const std::string& name, int* fd, std::string* node) = 0;
    // A detached, read-only mount of the EROFS image on the node.
    virtual int mountImage(const std::string& node, int* fd) = 0;
    // The device goes, at once or with its last user.
    virtual int removeDevice(const std::string& name) = 0;
    // The device has met a block that is not the one the list names.
    virtual bool badBlock(const std::string& name) = 0;
    // The kernel's dm-verity module, and with it device mapper's.
    virtual int loadVerity() = 0;
    // Shows the folder `folder` of the mounted image at `at`, read-only, in this namespace and the ones that
    // follow it. stage: a folder of the session's own, for the moment. unbind: it is itself again.
    virtual int bindFolder(int mountFd, const std::string& stage, const std::string& folder,
                           const std::string& at) = 0;
    virtual void unbind(const std::string& at) = 0;
    // The loop device still has the program's file of that name. The kernel gives a free one to anybody.
    virtual bool loopHas(const std::string& node, const std::string& file) = 0;
    virtual void closeFd(int fd) = 0;
    // ---- In the child ----
    virtual int mountTmpfs(const std::string& at, unsigned long flags, const std::string& options) = 0;
    virtual int makeDir(const std::string& at) = 0;
    virtual int attach(int mountFd, const std::string& at) = 0;
    virtual int makeReadOnly(const std::string& at) = 0;
    virtual int overlay(const std::string& lower, const std::string& at) = 0;
};

// modprobe: loads the module of that name, 0 or an errno value.
std::unique_ptr<ProgramSys> makeRealProgramSys(std::function<int(const std::string& module)> modprobe);

// What mountPrograms made; the devices are open for as long as this is there.
class ProgramMounts {
 public:
    struct One {
        std::string id;
        std::string file;     // its name
        std::string device;
        std::string loop;     // its node
        int mount = -1;
        int hold = -1;        // the device's own descriptor
    };
    ProgramMounts(std::shared_ptr<ProgramSys> sys, std::string drive) : sys(std::move(sys)), drive(std::move(drive)) {}
    ~ProgramMounts();
    ProgramMounts(const ProgramMounts&) = delete;
    ProgramMounts& operator=(const ProgramMounts&) = delete;

    // After the fork: the child has the mounts, and they end with it.
    void dropMounts();
    bool has(const std::string& id) const;

    const std::shared_ptr<ProgramSys> sys;
    const std::string drive;
    std::vector<One> all;
};

struct ProgramFailure {
    std::string id;
    std::string why;      // missing, damaged or failed (linux/docs/programs.md 4.4)
    std::string detail;   // for the log
    bool badBlock = false;
};

// nullptr with *failure when a required program could not be mounted, and nothing is left of the others then.
// One that is not required is left out (told to `log`). prefix: the devices' names, with a number from *next
// on; a number is never used twice.
std::shared_ptr<ProgramMounts> mountPrograms(const std::shared_ptr<ProgramSys>& sys, const std::string& drive,
                                             const std::vector<programs::Need>& needs, const std::string& prefix,
                                             unsigned* next, ProgramFailure* failure,
                                             const std::function<void(const std::string&)>& log);

constexpr const char* kDevicePrefix = "thimsy-prog-";

// In the child, as root, in a mount namespace of its own. False with *err: the program must not start.
bool applyPrograms(const ProgramMounts& mounts, std::string* err);

// Devices a session left behind that died while it made them: they go. `prefix` and a number, no others.
void removeLeftDevices(const std::string& prefix);

}  // namespace session
}  // namespace thimsy
