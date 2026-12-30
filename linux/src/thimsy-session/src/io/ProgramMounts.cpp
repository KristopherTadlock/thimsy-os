// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/ProgramMounts.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "io/LaunchViews.h"
#include "io/Loop.h"

// The new mount API (Linux 5.2); a host's headers may be older. The numbers every architecture shares from
// 424 on, as in io/Idmap.cpp.
#ifndef __NR_move_mount
#define __NR_move_mount 429
#endif
#ifndef __NR_fsopen
#define __NR_fsopen 430
#endif
#ifndef __NR_fsconfig
#define __NR_fsconfig 431
#endif
#ifndef __NR_fsmount
#define __NR_fsmount 432
#endif

namespace thimsy {
namespace session {
namespace {

// <linux/mount.h>, under names of their own (io/Idmap.cpp says why).
constexpr unsigned kFsopenCloexec = 1;
constexpr unsigned kFsconfigSetFlag = 0, kFsconfigSetString = 1, kFsconfigCmdCreate = 6;
constexpr unsigned kFsmountCloexec = 1;
constexpr unsigned kAttrRdonly = 1, kAttrNosuid = 2, kAttrNodev = 4;
constexpr unsigned kMoveFromEmptyPath = 0x4;

constexpr const char* kOpt = "/opt";
constexpr const char* kUsr = "/usr";
constexpr unsigned kNumberTries = 256;

int closeWith(int fd, int e) {
    close(fd);
    return e;
}

class RealProgramSys : public ProgramSys {
 public:
    explicit RealProgramSys(std::function<int(const std::string&)> modprobe) : modprobe_(std::move(modprobe)) {}

    int openFile(const std::string& drive, const std::string& path, int* fd, uint64_t* size) override {
        int at = open(drive.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
        size_t pos = 0;
        while (at >= 0) {
            const size_t slash = path.find('/', pos);
            const bool last = slash == std::string::npos;
            const std::string part = path.substr(pos, last ? slash : slash - pos);
            const int next = openat(at, part.c_str(),
                                    (last ? O_RDONLY | O_NONBLOCK : O_PATH | O_DIRECTORY) | O_NOFOLLOW | O_CLOEXEC);
            const int e = errno;
            close(at);
            errno = e;
            at = next;
            if (last) break;
            pos = slash + 1;
        }
        if (at < 0) return errno;
        struct stat st;
        if (fstat(at, &st) != 0) return closeWith(at, errno);
        if (!S_ISREG(st.st_mode)) return closeWith(at, EINVAL);
        *fd = at;
        *size = static_cast<uint64_t>(st.st_size);
        return 0;
    }

    int attachLoop(int file, const std::string& name, int* fd, std::string* node) override {
        *fd = session::attachLoop(file, name, /*readOnly=*/true, /*directIo=*/true, node, nullptr);
        return *fd >= 0 ? 0 : errno != 0 ? errno : EIO;
    }

    int createDevice(const std::string& name) override { return dm_.create(name, /*readOnly=*/true); }
    int loadTable(const std::string& name, const DmTarget& table) override {
        return dm_.load(name, {table}, /*readOnly=*/true);
    }
    int resumeDevice(const std::string& name) override { return dm_.resume(name); }

    int openDevice(const std::string& name, int* fd, std::string* node) override {
        DmInfo info;
        const int e = dm_.table(name, &info);
        if (e != 0) return e;
        *node = "/dev/dm-" + std::to_string(info.minor);
        *fd = open(node->c_str(), O_RDONLY | O_CLOEXEC);
        return *fd >= 0 ? 0 : errno;
    }

    int mountImage(const std::string& node, int* fd) override {
        const int fs = static_cast<int>(syscall(__NR_fsopen, "erofs", kFsopenCloexec));
        if (fs < 0) return errno;
        if (syscall(__NR_fsconfig, fs, kFsconfigSetString, "source", node.c_str(), 0) != 0 ||
            syscall(__NR_fsconfig, fs, kFsconfigSetFlag, "ro", nullptr, 0) != 0 ||
            syscall(__NR_fsconfig, fs, kFsconfigCmdCreate, nullptr, nullptr, 0) != 0) {
            return closeWith(fs, errno);
        }
        *fd = static_cast<int>(
            syscall(__NR_fsmount, fs, kFsmountCloexec, kAttrRdonly | kAttrNosuid | kAttrNodev));
        return closeWith(fs, *fd < 0 ? errno : 0);
    }

    int removeDevice(const std::string& name) override { return dm_.remove(name, /*deferred=*/true); }

    bool badBlock(const std::string& name) override {
        DmInfo info;
        return dm_.status(name, &info) == 0 && !info.table.empty() && info.table[0].params.compare(0, 1, "C") == 0;
    }

    int bindFolder(int mountFd, const std::string& stage, const std::string& folder, const std::string& at) override {
        if (mkdir(stage.c_str(), 0700) != 0 && errno != EEXIST) return errno;
        int e = attach(mountFd, stage);
        if (e != 0) return e;
        e = bindFollowing(realViewSys(), stage + folder, at, MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC);
        umount2(stage.c_str(), MNT_DETACH | UMOUNT_NOFOLLOW);
        rmdir(stage.c_str());
        return e;
    }
    void unbind(const std::string& at) override {
        // One of an earlier session's may be below it.
        for (int i = 0; i < 4 && umount2(at.c_str(), MNT_DETACH | UMOUNT_NOFOLLOW) == 0; ++i) {
        }
    }
    int loadVerity() override { return modprobe_ ? modprobe_("dm_verity") : ENOENT; }
    bool loopHas(const std::string& node, const std::string& file) override {
        return loopFile("/sys/block", node).find("/" + file) != std::string::npos;
    }
    void closeFd(int fd) override { close(fd); }

    int mountTmpfs(const std::string& at, unsigned long flags, const std::string& options) override {
        return mount("tmpfs", at.c_str(), "tmpfs", flags, options.c_str()) == 0 ? 0 : errno;
    }
    int makeDir(const std::string& at) override { return mkdir(at.c_str(), 0755) == 0 ? 0 : errno; }
    int attach(int mountFd, const std::string& at) override {
        return syscall(__NR_move_mount, mountFd, "", AT_FDCWD, at.c_str(), kMoveFromEmptyPath) == 0 ? 0 : errno;
    }
    int makeReadOnly(const std::string& at) override {
        const unsigned long flags = MS_REMOUNT | MS_BIND | MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC;
        return mount(nullptr, at.c_str(), nullptr, flags, nullptr) == 0 ? 0 : errno;
    }
    int overlay(const std::string& lower, const std::string& at) override {
        const std::string options = "lowerdir=" + lower;
        const unsigned long flags = MS_RDONLY | MS_NOSUID | MS_NODEV;
        return mount("programs", at.c_str(), "overlay", flags, options.c_str()) == 0 ? 0 : errno;
    }

 private:
    std::function<int(const std::string&)> modprobe_;
    DeviceMapper dm_;
};

// One program's descriptors until they are the mounts' (or closed again).
struct Making {
    explicit Making(ProgramSys& sys) : sys(sys) {}
    ~Making() {
        for (int fd : {file, one.mount, one.hold}) {
            if (fd >= 0) sys.closeFd(fd);
        }
        if (created) sys.removeDevice(one.device);
        if (loop >= 0) sys.closeFd(loop);
    }
    ProgramSys& sys;
    ProgramMounts::One one;
    int file = -1;
    int loop = -1;
    bool created = false;
};

bool mountOne(ProgramSys& sys, const std::string& drive, const programs::Program& p, const std::string& prefix,
              unsigned* next, ProgramMounts* out, ProgramFailure* failure) {
    Making m(sys);
    failure->id = p.id;
    failure->badBlock = false;
    auto fail = [&](const char* why, const std::string& step, int e) {
        failure->why = why;
        failure->detail = step + ": " + strerror(e);
        return false;
    };
    m.one.id = p.id;
    m.one.file = p.file;
    uint64_t size = 0;
    const std::string path = std::string(programs::kProgramsFolder) + "/" + p.folder + "/" + p.file;
    int e = sys.openFile(drive, path, &m.file, &size);
    if (e != 0) return fail(e == ENOENT ? "missing" : e == EIO || e == EINVAL ? "damaged" : "failed", path, e);
    if (size != p.size) {
        failure->why = "damaged";
        failure->detail = path + " has " + std::to_string(size) + " bytes, not " + std::to_string(p.size);
        return false;
    }
    e = sys.attachLoop(m.file, path, &m.loop, &m.one.loop);
    if (e != 0) return fail("failed", "a loop device", e);
    // A session that died may have left one of a name behind until its games have gone.
    e = EBUSY;
    for (unsigned i = 0; i < kNumberTries && e == EBUSY; ++i) {
        m.one.device = prefix + std::to_string((*next)++);
        e = sys.createDevice(m.one.device);
        // No device mapper yet: before D15swap has loaded it. dm-verity's module brings it along.
        if (e == ENXIO && sys.loadVerity() == 0) e = sys.createDevice(m.one.device);
    }
    if (e != 0) return fail("failed", "a mapped device", e);
    m.created = true;
    const DmTarget table = programs::verityTarget(p, m.one.loop);
    e = sys.loadTable(m.one.device, table);
    if (e == EINVAL && sys.loadVerity() == 0) e = sys.loadTable(m.one.device, table);
    if (e != 0) return fail("failed", "dm-verity", e);
    e = sys.resumeDevice(m.one.device);
    if (e != 0) return fail("failed", m.one.device + " could not be started", e);
    std::string node;
    e = sys.openDevice(m.one.device, &m.one.hold, &node);
    if (e != 0) return fail("failed", m.one.device + " could not be opened", e);
    e = sys.mountImage(node, &m.one.mount);
    if (e != 0) {
        failure->badBlock = sys.badBlock(m.one.device);
        return fail(failure->badBlock ? "damaged" : "failed", "mounting " + p.file, e);
    }
    e = sys.removeDevice(m.one.device);
    if (e != 0) return fail("failed", m.one.device + " does not go by itself", e);
    m.created = false;
    out->all.push_back(m.one);
    m.one.mount = m.one.hold = -1;
    return true;
}

}  // namespace

std::unique_ptr<ProgramSys> makeRealProgramSys(std::function<int(const std::string& module)> modprobe) {
    return std::unique_ptr<ProgramSys>(new RealProgramSys(std::move(modprobe)));
}

ProgramMounts::~ProgramMounts() {
    dropMounts();
    for (const One& o : all) {
        if (o.hold >= 0) sys->closeFd(o.hold);
    }
}

void ProgramMounts::dropMounts() {
    for (One& o : all) {
        if (o.mount >= 0) sys->closeFd(o.mount);
        o.mount = -1;
    }
}

bool ProgramMounts::has(const std::string& id) const {
    for (const One& o : all) {
        if (o.id == id) return true;
    }
    return false;
}

std::shared_ptr<ProgramMounts> mountPrograms(const std::shared_ptr<ProgramSys>& sys, const std::string& drive,
                                             const std::vector<programs::Need>& needs, const std::string& prefix,
                                             unsigned* next, ProgramFailure* failure,
                                             const std::function<void(const std::string&)>& log) {
    auto out = std::make_shared<ProgramMounts>(sys, drive);
    for (const programs::Need& n : needs) {
        if (mountOne(*sys, drive, *n.program, prefix, next, out.get(), failure)) continue;
        if (n.required) return nullptr;
        log(failure->id + " is left out: " + failure->detail);
    }
    return out;
}

bool applyPrograms(const ProgramMounts& m, std::string* err) {
    if (m.all.empty()) return true;
    auto step = [err](int e, const std::string& what) {
        if (e != 0) *err = what + ": " + strerror(e);
        return e == 0;
    };
    ProgramSys& sys = *m.sys;
    if (!step(sys.mountTmpfs(kOpt, MS_NOSUID | MS_NODEV | MS_NOEXEC, "size=64k,mode=0755"), kOpt)) return false;
    std::string lower;
    for (const ProgramMounts::One& o : m.all) {
        const std::string at = std::string(kOpt) + "/" + o.id;
        if (!step(sys.makeDir(at), at) || !step(sys.attach(o.mount, at), at)) return false;
        lower += at + kUsr + ":";
    }
    return step(sys.makeReadOnly(kOpt), std::string(kOpt) + " read-only") &&
           step(sys.overlay(lower + kUsr, kUsr), "the programs on " + std::string(kUsr));
}

void removeLeftDevices(const std::string& prefix) {
    DeviceMapper dm;
    std::vector<std::string> names;
    if (dm.list(&names) != 0) return;
    for (const std::string& n : names) {
        if (n.size() > prefix.size() && n.compare(0, prefix.size(), prefix) == 0 &&
            n.find_first_not_of("0123456789", prefix.size()) == std::string::npos) {
            dm.remove(n, /*deferred=*/true);
        }
    }
}

}  // namespace session
}  // namespace thimsy
