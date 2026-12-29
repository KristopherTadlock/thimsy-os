// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The kernel's side of thimsy-swap (SwapSys.h). Device mapper and the keyring are asked directly: the
// image has neither dmsetup nor keyctl, and the key must not pass through another program's arguments.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/swap.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <set>

#include "core/SwapCover.h"
#include "swap/SwapSys.h"

#ifndef LOOP_CONFIGURE   // Linux 5.8; a build host's headers may be older
#define LOOP_CONFIGURE 0x4C0A
struct loop_config {
    __u32 fd;
    __u32 block_size;
    struct loop_info64 info;
    __u64 reserved[8];
};
#endif
#ifndef __NR_open_tree
#define __NR_open_tree 428
#endif
#ifndef DM_SECURE_DATA_FLAG
#define DM_SECURE_DATA_FLAG (1 << 15)
#endif

namespace thimsy {
namespace swap {
namespace {

constexpr unsigned kOpenTreeClone = 1;             // OPEN_TREE_CLONE
constexpr long kExfatMagic = 0x2011BAB0L;
constexpr int kProcessKeyring = -2;                // KEY_SPEC_PROCESS_KEYRING
constexpr int kKeyctlRevoke = 3;                   // KEYCTL_REVOKE
// linux/msdos_fs.h, which exFAT answers as well.
constexpr unsigned long kGetAttributes = _IOR('r', 0x10, __u32);
constexpr unsigned long kSetAttributes = _IOW('r', 0x11, __u32);
constexpr __u32 kHidden = 2, kSystem = 4;
constexpr const char* kZramDevice = "/dev/zram0";
constexpr const char* kNote = "/run/thimsy-swap/state";

volatile sig_atomic_t g_stopped = 0;
void onSignal(int) { g_stopped = 1; }

int closeWith(int fd, int e) {
    close(fd);
    return e;
}

class RealSwapSys : public SwapSys {
 public:
    RealSwapSys() {
        struct sigaction a;
        memset(&a, 0, sizeof a);
        a.sa_handler = onSignal;   // no SA_RESTART: a swapoff ends with EINTR and the area stays in use
        sigaction(SIGTERM, &a, nullptr);
        sigaction(SIGINT, &a, nullptr);
    }
    ~RealSwapSys() override {
        dropKey();
        loopLetGo();
        for (int fd : {file_, folder_, drive_, dm_}) {
            if (fd >= 0) close(fd);
        }
    }

    int read(const std::string& path, std::string* text) override {
        const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return errno;
        text->clear();
        char buf[4096];
        for (;;) {
            const ssize_t n = ::read(fd, buf, sizeof buf);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) return closeWith(fd, errno);
            if (n == 0) break;
            text->append(buf, static_cast<size_t>(n));
        }
        return closeWith(fd, 0);
    }

    int write(const std::string& path, const std::string& text) override {
        const int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC);
        if (fd < 0) return errno;
        const ssize_t n = ::write(fd, text.data(), text.size());   // one call: a sysfs file takes no parts
        return closeWith(fd, n < 0 ? errno : 0);
    }

    // ---- Device mapper ----

    int dmCreate(const std::string& name) override {
        std::vector<char> b = header(name);
        return control(DM_DEV_CREATE, &b);
    }

    int dmLoad(const std::string& name, const std::vector<DmTarget>& table) override {
        std::vector<char> b = header(name);
        for (const DmTarget& t : table) {
            struct dm_target_spec spec;
            memset(&spec, 0, sizeof spec);
            spec.sector_start = t.start;
            spec.length = t.length;
            strncpy(spec.target_type, t.type.c_str(), sizeof spec.target_type - 1);
            const size_t params = (t.params.size() + 1 + 7) / 8 * 8;
            spec.next = static_cast<__u32>(sizeof spec + params);
            const char* raw = reinterpret_cast<const char*>(&spec);
            b.insert(b.end(), raw, raw + sizeof spec);
            b.insert(b.end(), t.params.begin(), t.params.end());
            b.resize(b.size() + params - t.params.size(), 0);
        }
        head(&b)->target_count = static_cast<__u32>(table.size());
        head(&b)->flags |= DM_SECURE_DATA_FLAG;
        return control(DM_TABLE_LOAD, &b);
    }

    int dmSwitch(const std::string& name) override {
        std::vector<char> b = header(name);
        head(&b)->flags |= DM_SKIP_LOCKFS_FLAG;   // no file system on it to be frozen
        return control(DM_DEV_SUSPEND, &b);
    }

    int dmClear(const std::string& name) override {
        std::vector<char> b = header(name);
        return control(DM_TABLE_CLEAR, &b);
    }

    int dmRemove(const std::string& name) override {
        std::vector<char> b = header(name);
        return control(DM_DEV_REMOVE, &b);
    }

    int dmInfo(const std::string& name, DmInfo* info) override {
        std::vector<char> b = header(name);
        b.resize(16384, 0);
        head(&b)->flags |= DM_STATUS_TABLE_FLAG;
        const int e = control(DM_TABLE_STATUS, &b);
        if (e != 0) return e;
        const struct dm_ioctl* h = head(&b);
        const dev_t dev = static_cast<dev_t>(h->dev);
        info->major = major(dev);
        info->minor = minor(dev);
        info->loaded = (h->flags & DM_INACTIVE_PRESENT_FLAG) != 0;
        info->table.clear();
        size_t at = h->data_start;
        for (__u32 i = 0; i < h->target_count && at + sizeof(struct dm_target_spec) < b.size(); ++i) {
            struct dm_target_spec spec;
            memcpy(&spec, b.data() + at, sizeof spec);
            DmTarget t;
            t.start = spec.sector_start;
            t.length = spec.length;
            t.type.assign(spec.target_type, strnlen(spec.target_type, sizeof spec.target_type));
            const char* p = b.data() + at + sizeof spec;
            t.params.assign(p, strnlen(p, b.size() - at - sizeof spec));
            info->table.push_back(t);
            at = h->data_start + spec.next;
        }
        return 0;
    }

    // ---- The key ----

    int makeKey(const std::string& description, size_t bytes) override {
        unsigned char key[64];
        if (bytes > sizeof key) return EINVAL;
        size_t have = 0;
        while (have < bytes) {
            const ssize_t n = getrandom(key + have, bytes - have, 0);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) return errno;
            have += static_cast<size_t>(n);
        }
        const long id = syscall(__NR_add_key, "logon", description.c_str(), key, bytes, kProcessKeyring);
        const int e = id < 0 ? errno : 0;
        explicit_bzero(key, sizeof key);
        if (e == 0) key_ = id;
        return e;
    }

    void dropKey() override {
        if (key_ >= 0) syscall(__NR_keyctl, kKeyctlRevoke, key_);
        key_ = -1;
    }

    // ---- The games drive ----

    int openDrive(const std::string& path) override {
        const int at = open(path.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (at < 0) return errno;
        // A copy of the drive's mount without what is mounted on it: the cover stays on for all others.
        const long tree = syscall(__NR_open_tree, at, "", kOpenTreeClone | AT_EMPTY_PATH | O_CLOEXEC);
        const int e = tree < 0 ? errno : 0;
        close(at);
        if (e != 0) return e;
        struct statfs s;
        if (fstatfs(static_cast<int>(tree), &s) != 0) return closeWith(static_cast<int>(tree), errno);
        if (static_cast<long>(s.f_type) != kExfatMagic) return closeWith(static_cast<int>(tree), EMEDIUMTYPE);
        drive_ = static_cast<int>(tree);
        struct stat st;
        if (fstat(drive_, &st) != 0) return errno;
        device_ = st.st_dev;
        return 0;
    }

    int space(Space* s) override {
        struct statvfs v;
        if (fstatvfs(drive_, &v) != 0) return errno;
        s->total = static_cast<int64_t>(v.f_blocks) * static_cast<int64_t>(v.f_frsize);
        s->free = static_cast<int64_t>(v.f_bavail) * static_cast<int64_t>(v.f_frsize);
        return 0;
    }

    int makeFolder() override {
        struct stat st;
        if (fstatat(drive_, kFolder, &st, AT_SYMLINK_NOFOLLOW) == 0 && !S_ISDIR(st.st_mode)) {
            if (unlinkat(drive_, kFolder, 0) != 0) return errno;
        }
        if (mkdirat(drive_, kFolder, 0700) != 0 && errno != EEXIST) return errno;
        const int e = folder();
        if (e != 0) return e;
        hide(folder_);
        return 0;
    }

    int removeFolder() override {
        if (folder_ >= 0) close(folder_);
        folder_ = -1;
        return unlinkat(drive_, kFolder, AT_REMOVEDIR) == 0 ? 0 : errno;
    }

    int makeFile() override {
        const int e = folder();
        if (e != 0) return e;
        shut();
        file_ = openat(folder_, kFile, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (file_ < 0) return errno;
        hide(file_);
        return 0;
    }

    int openFile() override {
        if (file_ >= 0) return 0;
        const int e = folder();
        if (e != 0) return e;
        file_ = openat(folder_, kFile, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
        return file_ < 0 ? errno : 0;
    }

    // exFAT writes which clusters are taken and how long the file is at different times. After a power
    // cut between the two the clusters belong to no file, and fsck.exfat does not see it: the user would
    // have lost that space. So every change of size is written through before anything else happens.
    int reserve(int64_t bytes) override {
        struct stat st;
        if (fstat(file_, &st) != 0) return errno;
        if (st.st_size >= bytes) return 0;
        if (fallocate(file_, 0, 0, bytes) == 0) return fsync(file_) == 0 ? 0 : errno;
        // Without fallocate exFAT takes the room as the file is made longer: it has no holes.
        if (errno != EOPNOTSUPP && errno != ENOSYS) return errno;
        return cut(bytes);
    }

    int cut(int64_t bytes) override { return ftruncate(file_, bytes) == 0 && fsync(file_) == 0 ? 0 : errno; }

    int fileSize(int64_t* bytes) override {
        const int e = folder();
        if (e != 0) return e;
        struct stat st;
        if (fstatat(folder_, kFile, &st, AT_SYMLINK_NOFOLLOW) != 0) return errno;
        if (!S_ISREG(st.st_mode)) return ENOENT;
        *bytes = st.st_size;
        return 0;
    }

    int removeFile() override {
        shut();
        const int e = folder();
        if (e != 0) return e == ENOENT ? 0 : e;
        // Its room first (see reserve). What cannot be cut is deleted all the same.
        if (openFile() == 0) cut(0);
        shut();
        return unlinkat(folder_, kFile, 0) == 0 || errno == ENOENT ? 0 : errno;
    }

    int cover(const std::string& drive) override {
        std::string info;
        const int e = read("/proc/self/mountinfo", &info);
        if (e != 0) return e;
        if (session::uncoveredMount(info, deviceText()).empty()) return 0;
        const int at = open(session::swapFolderOf(drive).c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (at < 0) return errno;
        const std::string path = "/proc/self/fd/" + std::to_string(at);
        const int r = mount("tmpfs", path.c_str(), "tmpfs", session::kSwapCoverFlags, session::kSwapCoverOptions);
        return closeWith(at, r == 0 ? 0 : errno);
    }

    int uncover(const std::string& drive) override {
        const std::string at = session::swapFolderOf(drive);
        // EINVAL: nothing is mounted there; ENOENT: no folder.
        if (umount2(at.c_str(), UMOUNT_NOFOLLOW) == 0 || errno == EINVAL || errno == ENOENT) return 0;
        return umount2(at.c_str(), UMOUNT_NOFOLLOW | MNT_DETACH) == 0 ? 0 : errno;
    }

    bool covered(std::string* who) override {
        const std::string device = deviceText();
        struct stat st;
        const bool have = folder() == 0 && fstat(folder_, &st) == 0;
        DIR* d = opendir("/proc");
        if (!d) {
            *who = std::string("/proc: ") + strerror(errno);
            return false;
        }
        std::set<std::string> seen;
        bool ok = true;
        while (ok) {
            const struct dirent* n = readdir(d);
            if (!n) break;
            const int pid = atoi(n->d_name);
            if (pid <= 0 || pid == getpid()) continue;
            const std::string base = std::string("/proc/") + n->d_name;
            char ns[64];
            const ssize_t len = readlink((base + "/ns/mnt").c_str(), ns, sizeof ns);
            if (len <= 0) continue;   // it ended, or a kernel thread
            if (seen.insert(std::string(ns, static_cast<size_t>(len))).second) {
                std::string info;
                if (read(base + "/mountinfo", &info) == 0) {
                    const std::string at = session::uncoveredMount(info, device);
                    if (!at.empty()) {
                        *who = "process " + std::to_string(pid) + " has " + at + " without its cover";
                        ok = false;
                    }
                }
            }
            if (ok && have && holds(base, st)) {
                *who = "process " + std::to_string(pid) + " holds it open";
                ok = false;
            }
        }
        closedir(d);
        return ok;
    }

    // ---- The loop device ----

    int loopAttach(unsigned* minorOut) override {
        const int ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
        if (ctl < 0) return errno;
        int e = EBUSY;
        // Another program may take the free device between the two calls.
        for (int attempt = 0; attempt < 8 && e == EBUSY; ++attempt) {
            const int n = ioctl(ctl, LOOP_CTL_GET_FREE);
            if (n < 0) {
                e = errno;
                break;
            }
            const int fd = open(("/dev/loop" + std::to_string(n)).c_str(), O_RDWR | O_CLOEXEC);
            if (fd < 0) {
                e = errno;
                break;
            }
            e = configure(fd);
            if (e == 0) {
                loop_ = fd;   // held until the room holds it, or it would go again at once
                *minorOut = static_cast<unsigned>(n);
            } else {
                close(fd);
            }
        }
        return closeWith(ctl, e);
    }

    int loopFit(unsigned n) override {
        const int fd = open(("/dev/loop" + std::to_string(n)).c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) return errno;
        const int e = ioctl(fd, LOOP_SET_CAPACITY, 0) == 0 ? 0 : errno;
        return closeWith(fd, e);
    }

    void loopLetGo() override {
        if (loop_ >= 0) close(loop_);
        loop_ = -1;
    }

    bool loopBound(unsigned n) override {
        const int fd = open(("/dev/loop" + std::to_string(n)).c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return false;
        struct loop_info64 info;
        const bool bound = ioctl(fd, LOOP_GET_STATUS64, &info) == 0;   // ENXIO: free
        close(fd);
        return bound;
    }

    // ---- The swap area ----

    int swapHeader(int64_t bytes) override {
        const long page = sysconf(_SC_PAGESIZE);
        std::vector<char> b(static_cast<size_t>(page), 0);
        const __u32 version = 1, last = static_cast<__u32>(bytes / page - 1);
        memcpy(b.data() + 1024, &version, sizeof version);   // struct swap_header_v1: after the boot bits
        memcpy(b.data() + 1028, &last, sizeof last);
        memcpy(b.data() + page - 10, "SWAPSPACE2", 10);
        const int fd = open(kZramDevice, O_WRONLY | O_CLOEXEC);
        if (fd < 0) return errno;
        const ssize_t n = pwrite(fd, b.data(), b.size(), 0);
        const int e = n < 0 ? errno : n != page ? EIO : fsync(fd) != 0 ? errno : 0;
        return closeWith(fd, e);
    }
    int swapOn() override { return swapon(kZramDevice, 0) == 0 ? 0 : errno; }
    int swapOff() override { return swapoff(kZramDevice) == 0 ? 0 : errno; }
    int dropHeader() override {
        const int fd = open(kZramDevice, O_WRONLY | O_CLOEXEC);
        if (fd < 0) return errno;
        __u64 range[2] = {0, static_cast<__u64>(sysconf(_SC_PAGESIZE))};
        const int e = ioctl(fd, BLKDISCARD, range) == 0 ? 0 : errno;
        return closeWith(fd, e);
    }

    // ---- The note ----

    int readNote(std::string* text) override { return read(kNote, text); }
    int writeNote(const std::string& text) override {
        const std::string next = std::string(kNote) + ".new";
        const int fd = open(next.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd < 0) return errno;
        const ssize_t n = ::write(fd, text.data(), text.size());
        const int e = n < 0 ? errno : static_cast<size_t>(n) != text.size() ? ENOSPC : 0;
        close(fd);
        if (e != 0) return e;
        return rename(next.c_str(), kNote) == 0 ? 0 : errno;
    }

    int64_t nowMs() override {
        struct timespec t;
        clock_gettime(CLOCK_MONOTONIC, &t);
        return static_cast<int64_t>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
    }
    void sleepMs(int64_t ms) override {
        struct timespec t;
        t.tv_sec = static_cast<time_t>(ms / 1000);
        t.tv_nsec = static_cast<long>(ms % 1000) * 1000000;
        nanosleep(&t, nullptr);   // a signal ends it
    }
    bool stopped() override { return g_stopped != 0; }

 private:
    static struct dm_ioctl* head(std::vector<char>* b) { return reinterpret_cast<struct dm_ioctl*>(b->data()); }

    static std::vector<char> header(const std::string& name) {
        std::vector<char> b(sizeof(struct dm_ioctl), 0);
        struct dm_ioctl* h = head(&b);
        h->version[0] = DM_VERSION_MAJOR;   // the oldest interface: nothing newer is needed
        h->data_start = sizeof(struct dm_ioctl);
        strncpy(h->name, name.c_str(), sizeof h->name - 1);
        return b;
    }

    int control(unsigned long request, std::vector<char>* b) {
        if (dm_ < 0) dm_ = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
        if (dm_ < 0) return ENXIO;   // no device mapper, so no device either
        head(b)->data_size = static_cast<__u32>(b->size());
        return ioctl(dm_, request, b->data()) == 0 ? 0 : errno;
    }

    int configure(int fd) {
        struct loop_config cfg;
        memset(&cfg, 0, sizeof cfg);
        cfg.fd = static_cast<__u32>(file_);
        cfg.block_size = 4096;
        cfg.info.lo_flags = LO_FLAGS_AUTOCLEAR | LO_FLAGS_DIRECT_IO;
        strncpy(reinterpret_cast<char*>(cfg.info.lo_file_name), "thimsy-swap", LO_NAME_SIZE - 1);
        if (ioctl(fd, LOOP_CONFIGURE, &cfg) != 0) return errno;
        struct loop_info64 now;
        if (ioctl(fd, LOOP_GET_STATUS64, &now) != 0) return errno;
        // Through the page cache each page would be held twice, and writing would need the memory that is short.
        if (!(now.lo_flags & LO_FLAGS_DIRECT_IO)) {
            ioctl(fd, LOOP_CLR_FD, 0);
            return EOPNOTSUPP;
        }
        return 0;
    }

    int folder() {
        if (folder_ >= 0) return 0;
        folder_ = openat(drive_, kFolder, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        return folder_ < 0 ? errno : 0;
    }
    void shut() {
        if (file_ >= 0) close(file_);
        file_ = -1;
    }
    // For Windows, and for anything that honours it here: the name begins with a dot as well.
    static void hide(int fd) {
        __u32 a = 0;
        if (ioctl(fd, kGetAttributes, &a) != 0 || (a & (kHidden | kSystem)) == (kHidden | kSystem)) return;
        a |= kHidden | kSystem;
        ioctl(fd, kSetAttributes, &a);
    }

    std::string deviceText() const { return std::to_string(major(device_)) + ":" + std::to_string(minor(device_)); }

    // The process has the folder, or something in it, as its working folder, its root or an open file.
    static bool holds(const std::string& base, const struct stat& folder) {
        auto here = [&](const std::string& link) {
            char to[4096];
            const ssize_t n = readlink(link.c_str(), to, sizeof to - 1);
            if (n <= 0) return false;
            to[n] = 0;
            if (!strcasestr(to, kFolder)) return false;   // exFAT finds it in any case
            struct stat st;
            return stat(link.c_str(), &st) == 0 && st.st_dev == folder.st_dev;   // the cover is another file system
        };
        if (here(base + "/cwd") || here(base + "/root")) return true;
        DIR* d = opendir((base + "/fd").c_str());
        if (!d) return false;
        bool found = false;
        while (!found) {
            const struct dirent* n = readdir(d);
            if (!n) break;
            if (n->d_name[0] != '.') found = here(base + "/fd/" + n->d_name);
        }
        closedir(d);
        return found;
    }

    int dm_ = -1;
    int drive_ = -1;
    int folder_ = -1;
    int file_ = -1;
    int loop_ = -1;
    long key_ = -1;
    dev_t device_ = 0;
};

}  // namespace

std::unique_ptr<SwapSys> makeRealSwapSys() { return std::unique_ptr<SwapSys>(new RealSwapSys()); }

}  // namespace swap
}  // namespace thimsy
