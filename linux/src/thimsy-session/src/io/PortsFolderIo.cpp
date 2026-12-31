// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/PortsFolderIo.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/fsuid.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <utility>
#include <vector>

#include "core/Accounts.h"
#include "io/Loop.h"
#include "io/Mounter.h"
#include "io/Proc.h"

namespace thimsy {
namespace session {
namespace portsfolder {
namespace {

// One program, at most; the module ends the whole step sooner (modules/PortsFolder.h).
constexpr int kToolLimitMs = 30 * 60 * 1000;
constexpr unsigned long kFlags = MS_NOSUID | MS_NODEV | MS_NOEXEC | kNoSymFollow;
constexpr int kFolder = O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;

class Fd {
 public:
    explicit Fd(int fd) : fd_(fd) {}
    ~Fd() {
        if (fd_ >= 0) close(fd_);
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    int get() const { return fd_; }
    int take() {
        const int fd = fd_;
        fd_ = -1;
        return fd;
    }
    explicit operator bool() const { return fd_ >= 0; }

 private:
    int fd_;
};

// Files are made as nano while it lives: FAT keeps no owner to give them, and an ext4 drive that is mounted for
// nano (idmapped) has no place for root's.
class AsNano {
 public:
    AsNano() {
        if (geteuid() != 0) return;
        setfsgid(kNanoGid);
        setfsuid(kNanoUid);
    }
    ~AsNano() {
        if (geteuid() != 0) return;
        setfsuid(0);
        setfsgid(0);
    }
};

int openIn(int dir, const char* name, bool make) {
    int fd = openat(dir, name, kFolder);
    if (fd >= 0 || errno != ENOENT || !make) return fd;
    {
        const AsNano nano;
        if (mkdirat(dir, name, 0755) != 0 && errno != EEXIST) return -1;
    }
    return openat(dir, name, kFolder);
}

std::vector<std::string> namesIn(DIR* d) {
    std::vector<std::string> names;
    while (struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    return names;
}

bool scriptsIn(int dir) {
    const int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR* d = fd < 0 ? nullptr : fdopendir(fd);
    if (!d) {
        if (fd >= 0) close(fd);
        return false;
    }
    bool any = false;
    for (const std::string& n : namesIn(d)) {
        any = any || (n.size() > 3 && n[0] != '.' && n.compare(n.size() - 3, 3, ".sh") == 0);
    }
    closedir(d);
    return any;
}

int emptyOpen(int dirFd, dev_t dev) {
    DIR* d = fdopendir(dirFd);
    if (!d) {
        const int e = errno;
        close(dirFd);
        return e;
    }
    int result = 0;
    for (const std::string& n : namesIn(d)) {
        struct stat st;
        if (fstatat(dirfd(d), n.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (st.st_dev != dev) {
                result = EBUSY;
                continue;
            }
            const int sub = openat(dirfd(d), n.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            const int e = sub < 0 ? errno : emptyOpen(sub, dev);
            if (e != 0) result = e;
        }
        if (unlinkat(dirfd(d), n.c_str(), S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0) != 0 && errno != ENOENT) {
            result = errno;
        }
    }
    closedir(d);
    return result;
}

int bindPath(const std::string& from, const std::string& at) {
    if (mount(from.c_str(), at.c_str(), nullptr, MS_BIND, nullptr) != 0) return errno;
    if (mount(nullptr, at.c_str(), nullptr, MS_REMOUNT | MS_BIND | kFlags, nullptr) == 0) return 0;
    const int e = errno;
    detachFolder(at);
    return e;
}

class RealMoveIo : public MoveIo {
 public:
    RealMoveIo(std::function<std::string(const std::string&)> tool, std::function<void(const std::string&)> log,
               std::string toolLog)
        : tool_(std::move(tool)), log_(std::move(log)), toolLog_(std::move(toolLog)) {}

    Kind kind(const std::string& path) override {
        struct stat st;
        if (lstat(path.c_str(), &st) != 0) return errno == ENOENT || errno == ENOTDIR ? Kind::None : Kind::Other;
        return S_ISREG(st.st_mode) ? Kind::File : S_ISDIR(st.st_mode) ? Kind::Folder : Kind::Other;
    }

    bool readHead(const std::string& path, std::string* head, uint64_t* size) override {
        const Fd f(open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        struct stat st;
        if (!f || fstat(f.get(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
        head->assign(2048, '\0');
        if (pread(f.get(), &(*head)[0], head->size(), 0) != static_cast<ssize_t>(head->size())) return false;
        *size = static_cast<uint64_t>(st.st_size);
        return true;
    }

    int run(const std::vector<std::string>& argv) override {
        SpawnSpec s;
        s.argv = argv;
        s.argv[0] = tool_(argv[0]);
        s.logFile = toolLog_;
        s.newSession = false;   // the step's own group: it ends with the step
        return runWait(s, kToolLimitMs);
    }

    int mountImage(const std::string& image) override {
        int e = makeWorkDirs();
        if (e != 0) return e;
        detachFolder(kImageAt);   // left by a step that was ended
        std::string dev, err;
        errno = 0;
        const Fd hold(attachLoop(image, true, &dev, &err));
        if (!hold) {
            e = errno != 0 ? errno : EIO;
            log_(err);
            return e;
        }
        return mount(dev.c_str(), kImageAt, "ext4", kFlags | MS_RDONLY, "") == 0 ? 0 : errno;
    }

    int mountPlain() override {
        const int e = makeWorkDirs();
        return e != 0 ? e : bindUnder(kDataDir, std::string(kPortsDir).substr(strlen(kDataDir) + 1), kDataAt, kPlainAt);
    }

    int unmount(const std::string& at) override { return unbindFolder(at, 3000); }
    bool hasContents(const std::string& path) override { return portsfolder::hasContents(path); }
    int emptyFolder(const std::string& path) override { return portsfolder::emptyFolder(path); }
    int removeFile(const std::string& path) override { return unlink(path.c_str()) == 0 ? 0 : errno; }

    void removeLeftovers() override {
        const std::string prefix = ".ports-moved-";
        if (DIR* d = opendir(kDataDir)) {
            for (const std::string& n : namesIn(d)) {
                const std::string path = std::string(kDataDir) + "/" + n;
                if (n.compare(0, prefix.size(), prefix) == 0 && portsfolder::emptyFolder(path) == 0) rmdir(path.c_str());
            }
            closedir(d);
        }
        unlink("/storage/.config/thimsy/ports-images");
        unlink("/storage/.config/thimsy/ports-image-head");
    }

    void syncAll() override { sync(); }
    void log(const std::string& line) override { log_(line); }

 private:
    const std::function<std::string(const std::string&)> tool_;
    const std::function<void(const std::string&)> log_;
    const std::string toolLog_;
};

}  // namespace

int openPortsFolder(const std::string& path, bool make) {
    const Fd top(open(path.c_str(), kFolder));
    if (!top) return -1;
    const Fd had(openIn(top.get(), "ROMs", false));
    Fd ports(had ? openIn(had.get(), "ports", false) : -1);
    if (!ports && errno != ENOENT) return -1;   // a file or a link in its place: the user's
    if (ports && scriptsIn(ports.get())) return ports.take();
    Fd other(openIn(top.get(), "ports", false));
    if (other && scriptsIn(other.get())) return other.take();
    if (ports) return ports.take();
    if (!make) {
        errno = ENOENT;
        return -1;
    }
    const Fd roms(openIn(top.get(), "ROMs", true));
    return roms ? openIn(roms.get(), "ports", true) : -1;
}

bool hasScripts(const std::string& path) {
    const Fd fd(openPortsFolder(path, false));
    return fd && scriptsIn(fd.get());
}

bool isFolder(int fd, const std::string& folder) {
    struct stat a, b;
    return fstat(fd, &a) == 0 && stat(folder.c_str(), &b) == 0 && a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

int bindFolder(int fd, const std::string& at) { return bindPath("/proc/self/fd/" + std::to_string(fd), at); }

int unbindFolder(const std::string& at, int waitMs) {
    constexpr int kPollMs = 50;
    for (int waited = 0; umount2(at.c_str(), UMOUNT_NOFOLLOW) != 0; waited += kPollMs) {
        const int e = errno;
        if (e == EINVAL || e == ENOENT) return 0;
        if (e != EBUSY || waited >= waitMs) return e;
        usleep(kPollMs * 1000);
    }
    return 0;
}

int detachFolder(const std::string& at) {
    if (umount2(at.c_str(), MNT_DETACH | UMOUNT_NOFOLLOW) == 0 || errno == EINVAL || errno == ENOENT) return 0;
    return errno;
}

int bindUnder(const std::string& dataDir, const std::string& name, const std::string& scratch, const std::string& at) {
    detachFolder(at);
    detachFolder(scratch);
    // A bind that is not recursive leaves what is mounted in dataDir out.
    int e = bindPath(dataDir, scratch);
    if (e != 0) return e;
    e = bindPath(scratch + "/" + name, at);
    detachFolder(scratch);
    return e;
}

bool hasContents(const std::string& path) {
    DIR* d = opendir(path.c_str());
    if (!d) return false;
    const bool any = !namesIn(d).empty();
    closedir(d);
    return any;
}

int emptyFolder(const std::string& path) {
    const int d = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct stat st;
    if (d < 0) return errno;
    if (fstat(d, &st) != 0) {
        const int e = errno;
        close(d);
        return e;
    }
    return emptyOpen(d, st.st_dev);
}

int makeWorkDirs() {
    // /run is root's: nobody else makes a name there. The ports' user passes through, and lists nothing.
    if (mkdir(kWorkDir, 0711) != 0 && errno != EEXIST) return errno;
    if (chmod(kWorkDir, 0711) != 0) return errno;
    for (const char* at : {kImageAt, kPlainAt, kDataAt}) {
        if (mkdir(at, 0700) != 0 && errno != EEXIST) return errno;
    }
    return 0;
}

std::unique_ptr<MoveIo> makeRealMoveIo(std::function<std::string(const std::string&)> tool,
                                       std::function<void(const std::string&)> log, std::string toolLog) {
    return std::unique_ptr<MoveIo>(new RealMoveIo(std::move(tool), std::move(log), std::move(toolLog)));
}

}  // namespace portsfolder
}  // namespace session
}  // namespace thimsy
