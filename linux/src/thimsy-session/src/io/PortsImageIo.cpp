// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/PortsImageIo.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "core/Accounts.h"
#include "core/VolumePolicy.h"
#include "io/Loop.h"
#include "io/Proc.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace portsimage {
namespace {

// One program, at most; the module ends the whole job sooner (modules/PortsImage.h).
constexpr int kToolLimitMs = 30 * 60 * 1000;
constexpr size_t kBlock = 4096;

class Fd {
 public:
    explicit Fd(int fd) : fd_(fd) {}
    ~Fd() {
        if (fd_ >= 0) close(fd_);
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    int get() const { return fd_; }
    explicit operator bool() const { return fd_ >= 0; }

 private:
    int fd_;
};

std::string parentOf(const std::string& path) {
    const size_t slash = path.rfind('/');
    return slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
}

bool writeAt(int fd, const char* data, size_t len, off_t at) {
    while (len > 0) {
        const ssize_t n = pwrite(fd, data, len, at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (n == 0) errno = EIO;
            return false;
        }
        data += n;
        len -= static_cast<size_t>(n);
        at += n;
    }
    return true;
}

bool isZero(const char* p, size_t n) { return n == 0 || (p[0] == 0 && memcmp(p, p + 1, n - 1) == 0); }

// Empties the open folder; no link is followed and no other file system entered.
int emptyFolder(int dirFd, dev_t dev) {
    DIR* d = fdopendir(dirFd);
    if (!d) {
        const int e = errno;
        close(dirFd);
        return e;
    }
    std::vector<std::string> names;
    while (struct dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n != "." && n != "..") names.push_back(n);
    }
    int result = 0;
    for (const std::string& n : names) {
        struct stat st;
        if (fstatat(dirfd(d), n.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (st.st_dev != dev) {
                result = EBUSY;
                continue;
            }
            const int sub = openat(dirfd(d), n.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            const int e = sub < 0 ? errno : emptyFolder(sub, dev);
            if (e != 0) result = e;
        }
        if (unlinkat(dirfd(d), n.c_str(), S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0) != 0 && errno != ENOENT) {
            result = errno;
        }
    }
    closedir(d);
    return result;
}

// The loop device that has the file, open (so it stays) with its node in *dev, or -1.
int loopOf(const std::string& file, std::string* dev) {
    DIR* d = opendir("/sys/block");
    if (!d) return -1;
    int found = -1;
    while (struct dirent* e = found < 0 ? readdir(d) : nullptr) {
        const std::string node = std::string("/dev/") + e->d_name;
        if (loopFile("/sys/block", node) != file) continue;
        const int fd = open(node.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        if (loopFile("/sys/block", node) == file) {   // it may have been freed before the open
            *dev = node;
            found = fd;
        } else {
            close(fd);
        }
    }
    closedir(d);
    return found;
}

class RealPortsIo : public PortsIo {
 public:
    RealPortsIo(std::function<std::string(const std::string&)> tool, std::function<void(const std::string&)> log,
                std::string toolLog)
        : tool_(std::move(tool)), log_(std::move(log)), toolLog_(std::move(toolLog)) {}

    Kind kind(const std::string& path) override {
        struct stat st;
        if (lstat(path.c_str(), &st) != 0) return errno == ENOENT || errno == ENOTDIR ? Kind::None : Kind::Other;
        return S_ISREG(st.st_mode) ? Kind::File : S_ISDIR(st.st_mode) ? Kind::Folder : Kind::Other;
    }

    bool freeBytes(const std::string& path, uint64_t* free) override {
        struct statvfs st;
        if (statvfs(path.c_str(), &st) != 0) return false;
        *free = static_cast<uint64_t>(st.f_bavail) * st.f_frsize;
        return true;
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

    int writeSuper(const std::string& path, const std::string& head) override {
        if (head.size() < 2048) return EINVAL;
        const Fd f(open(path.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!f || !writeAt(f.get(), head.data() + 1024, 1024, 1024)) return errno;
        return fsync(f.get()) == 0 ? 0 : errno;
    }

    int makeFolder(const std::string& path, bool nanos) override {
        if (mkdir(path.c_str(), nanos ? 0755 : 0700) != 0) {
            if (errno != EEXIST) return errno;
            struct stat st;
            if (lstat(path.c_str(), &st) != 0) return errno;
            if (!S_ISDIR(st.st_mode)) return ENOTDIR;
            // Root's own: nobody else made it, and nobody else sees into it.
            if (!nanos && (st.st_uid != geteuid() || (st.st_mode & 077) != 0)) return EPERM;
            return 0;
        }
        // FAT and exFAT keep no owners: theirs show as nano's already.
        if (nanos && lchown(path.c_str(), kNanoUid, kNanoGid) != 0 && errno != EPERM) return errno;
        return 0;
    }

    int allocate(const std::string& path, uint64_t size) override {
        const Fd f(open(path.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (!f) return errno;
        struct stat st;
        if (fstat(f.get(), &st) != 0) return errno;
        if (!S_ISREG(st.st_mode)) return EINVAL;
        const off_t want = static_cast<off_t>(size);
        // fallocate(2) itself: posix_fallocate would write every block where the file system has none.
        while (fallocate(f.get(), 0, 0, want) != 0) {
            if (errno == EINTR) continue;
            if (errno != EOPNOTSUPP) return errno;
            if (st.st_size < want && ftruncate(f.get(), want) != 0) return errno;
            break;
        }
        return fsync(f.get()) == 0 ? 0 : errno;
    }

    int makeSparse(const std::string& path, uint64_t size) override {
        unlink(path.c_str());
        const Fd f(open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
        if (!f) return errno;
        return ftruncate(f.get(), static_cast<off_t>(size)) == 0 ? 0 : errno;
    }

    int writeBlocks(const std::string& from, const std::string& to) override {
        const Fd in(open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!in) return errno;
        const Fd out(open(to.c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC));
        if (!out) return errno;
        std::vector<char> buf(64 * kBlock);
        for (off_t at = lseek(in.get(), 0, SEEK_DATA); at >= 0;) {
            const off_t end = lseek(in.get(), at, SEEK_HOLE);
            if (end < 0) return errno;
            for (; at < end;) {
                const size_t want = static_cast<size_t>(std::min<off_t>(end - at, static_cast<off_t>(buf.size())));
                const ssize_t n = pread(in.get(), buf.data(), want, at);
                if (n < 0 && errno == EINTR) continue;
                if (n <= 0) return n < 0 ? errno : EIO;
                for (size_t i = 0; i < static_cast<size_t>(n); i += kBlock) {
                    const size_t len = std::min(kBlock, static_cast<size_t>(n) - i);
                    if (isZero(&buf[i], len)) continue;
                    if (!writeAt(out.get(), &buf[i], len, at + static_cast<off_t>(i))) return errno;
                }
                at += n;
            }
            at = lseek(in.get(), at, SEEK_DATA);
        }
        if (errno != ENXIO) return errno;   // ENXIO: no more data
        return fsync(out.get()) == 0 ? 0 : errno;
    }

    int run(const std::vector<std::string>& argv) override {
        SpawnSpec s;
        s.argv = argv;
        s.argv[0] = tool_(argv[0]);
        s.logFile = toolLog_;
        s.newSession = false;   // the job's own group: it ends with the job
        return runWait(s, kToolLimitMs);
    }

    int mountImage(const std::string& image, const std::string& at) override {
        std::string dev, err;
        // Two loop devices of one file would be two file systems that write over each other.
        int loop = loopOf(image, &dev);
        if (loop < 0) loop = attachLoop(image, false, &dev, &err);
        if (loop < 0) {
            const int e = errno != 0 ? errno : EIO;
            log_(err);
            return e;
        }
        const Fd hold(loop);
        const unsigned long flags = MS_NOSUID | MS_NODEV | MS_NOATIME;
        if (::mount(dev.c_str(), at.c_str(), "ext4", flags, mountData(true).c_str()) == 0) return 0;
        if (errno == EINVAL && ::mount(dev.c_str(), at.c_str(), "ext4", flags, mountData(false).c_str()) == 0) return 0;
        return errno;
    }

    bool inUse(const std::string& image) override {
        std::string dev;
        const Fd loop(loopOf(image, &dev));
        return static_cast<bool>(loop);
    }

    int unmount(const std::string& at) override { return unmountImage(at, 3000); }

    int giveToNano(const std::string& path) override {
        const Fd d(open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        struct stat st;
        if (!d || fstat(d.get(), &st) != 0) return errno;
        if ((st.st_uid != kNanoUid || st.st_gid != kNanoGid) && fchown(d.get(), kNanoUid, kNanoGid) != 0) return errno;
        if ((st.st_mode & 0777) != 0755 && fchmod(d.get(), 0755) != 0) return errno;
        return 0;
    }

    int rename(const std::string& from, const std::string& to) override {
        return ::rename(from.c_str(), to.c_str()) == 0 ? 0 : errno;
    }

    int removeFile(const std::string& path) override { return unlink(path.c_str()) == 0 ? 0 : errno; }

    int removeFolder(const std::string& path) override {
        const int d = open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        struct stat st;
        if (d < 0) return errno;
        if (fstat(d, &st) != 0) {
            const int e = errno;
            close(d);
            return e;
        }
        const int e = emptyFolder(d, st.st_dev);
        if (e != 0) return e;
        return rmdir(path.c_str()) == 0 ? 0 : errno;
    }

    bool hasContents(const std::string& path) override {
        DIR* d = opendir(path.c_str());
        if (!d) return false;
        bool any = false;
        while (struct dirent* e = readdir(d)) {
            any = any || (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0);
        }
        closedir(d);
        return any;
    }

    // BusyBox's and coreutils' cp alike: links as links, owners, modes and times kept.
    int copyContents(const std::string& from, const std::string& to) override {
        return run({"cp", "-a", from + "/.", to + "/"}) == 0 ? 0 : EIO;
    }

    int syncAt(const std::string& path) override {
        const Fd f(open(path.c_str(), O_RDONLY | O_CLOEXEC));
        if (!f) return errno;
        return syncfs(f.get()) == 0 ? 0 : errno;
    }

    std::string readText(const std::string& path) override {
        if (kind(path) != Kind::File) return "";
        std::string text;
        return readFile(path, &text) ? text : "";
    }

    int writeText(const std::string& path, const std::string& text) override {
        if (!makeDirs(parentOf(path))) return errno != 0 ? errno : EIO;
        errno = 0;
        if (writeFileAtomic(path, text)) return 0;
        return errno != 0 ? errno : EIO;
    }

    void log(const std::string& line) override { log_(line); }

 private:
    const std::function<std::string(const std::string&)> tool_;
    const std::function<void(const std::string&)> log_;
    const std::string toolLog_;
};

std::string deviceAt(const std::string& at) {
    std::string text, dev;
    if (!readFile("/proc/self/mountinfo", &text)) return "";
    for (const MountInfo& m : parseMountInfo(text)) {
        if (m.mountPoint == at) dev = m.source;
    }
    return dev;
}

}  // namespace

std::unique_ptr<PortsIo> makeRealPortsIo(std::function<std::string(const std::string&)> tool,
                                         std::function<void(const std::string&)> log, std::string toolLog) {
    return std::unique_ptr<PortsIo>(new RealPortsIo(std::move(tool), std::move(log), std::move(toolLog)));
}

int unmountImage(const std::string& at, int waitMs) {
    constexpr int kPollMs = 50;
    const std::string dev = deviceAt(at);
    int waited = 0;
    while (umount2(at.c_str(), UMOUNT_NOFOLLOW) != 0) {
        const int e = errno;
        if (e == EINVAL || e == ENOENT) return 0;
        if (e != EBUSY || waited >= waitMs) return e;
        usleep(kPollMs * 1000);
        waited += kPollMs;
    }
    for (waited = 0; waited < waitMs && !loopFile("/sys/block", dev).empty(); waited += kPollMs) usleep(kPollMs * 1000);
    return 0;
}

int detachImage(const std::string& at) {
    if (umount2(at.c_str(), MNT_DETACH | UMOUNT_NOFOLLOW) == 0 || errno == EINVAL || errno == ENOENT) return 0;
    return errno;
}

}  // namespace portsimage
}  // namespace session
}  // namespace thimsy
