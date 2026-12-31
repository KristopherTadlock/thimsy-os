// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/DriveCovers.h"

#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

#include <set>
#include <utility>

#include "core/PortsFolder.h"
#include "io/Proc.h"

namespace thimsy {
namespace session {
namespace {

constexpr const char* kSystemFolder = "Linux";
constexpr unsigned long kCoverFlags = MS_NOSUID | MS_NODEV | MS_NOEXEC;
constexpr const char* kCoverOptions = "size=4k,nr_inodes=4,mode=0555";
// Where the empty file is made. In a launch /opt may have its programs: their overlay has them already, and
// this mount is over them for the moment only.
constexpr const char* kScratch = "/opt";
constexpr const char* kScratchFile = "/opt/empty";
constexpr int kWaitMs = 1000;

std::string fdPath(int fd) { return "/proc/self/fd/" + std::to_string(fd); }

int coverFolder(int at) {
    const std::string path = fdPath(at);
    return mount("tmpfs", path.c_str(), "tmpfs", kCoverFlags | MS_RDONLY, kCoverOptions) == 0 ? 0 : errno;
}

int coverFile(int at) {
    if (mount("tmpfs", kScratch, "tmpfs", kCoverFlags, kCoverOptions) != 0) return errno;
    int e = 0;
    const int made = open(kScratchFile, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0444);
    if (made < 0) e = errno;
    if (made >= 0) close(made);
    const std::string path = fdPath(at);
    // Both read-only: the bind for who opens it, and the file has no name any more once /opt is itself again.
    if (e == 0 && mount(kScratchFile, path.c_str(), nullptr, MS_BIND, nullptr) != 0) e = errno;
    umount2(kScratch, MNT_DETACH | UMOUNT_NOFOLLOW);
    return e;
}

// The image file's cover read-only. By its path: the descriptor names the file below it.
int coverReadOnly(const std::string& path) {
    const unsigned long flags = MS_REMOUNT | MS_BIND | MS_RDONLY | kCoverFlags;
    return mount(nullptr, path.c_str(), nullptr, flags, nullptr) == 0 ? 0 : errno;
}

}  // namespace

int coverDrive(const std::string& drive) {
    const int top = open(drive.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (top < 0) return 0;   // it has gone
    int e = 0;
    const int folder = openat(top, kSystemFolder, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (folder >= 0) {
        e = coverFolder(folder);
        close(folder);
    }
    const int dir = openat(top, portsfolder::kImageDir, O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    close(top);
    if (dir < 0) return e;
    const std::string image = std::string(portsfolder::kImageName);
    const int file = openat(dir, image.substr(image.rfind('/') + 1).c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC);
    close(dir);
    if (file < 0) return e;
    struct stat st;
    int second = 0;
    if (fstat(file, &st) == 0 && S_ISREG(st.st_mode)) {
        second = coverFile(file);
        if (second == 0) second = coverReadOnly(drive + "/" + image);
    }
    close(file);
    return e != 0 ? e : second;
}

void uncoverDrive(const std::string& drive) {
    for (const char* name : {kSystemFolder, portsfolder::kImageName}) {
        // EINVAL: nothing is mounted there.
        umount2((drive + "/" + name).c_str(), MNT_DETACH | UMOUNT_NOFOLLOW);
    }
}

void coverDriveOf(const std::vector<pid_t>& pids, const std::string& drive, bool on) {
    if (pids.empty()) return;
    const pid_t child = fork();
    if (child < 0) return;
    if (child == 0) {
        std::set<std::pair<dev_t, ino_t>> seen;
        std::vector<int> spaces;
        struct stat st;
        if (stat("/proc/self/ns/mnt", &st) == 0) seen.insert({st.st_dev, st.st_ino});
        for (pid_t p : pids) {
            const int fd = open(("/proc/" + std::to_string(p) + "/ns/mnt").c_str(), O_RDONLY | O_CLOEXEC);
            if (fd >= 0 && fstat(fd, &st) == 0 && seen.insert({st.st_dev, st.st_ino}).second) spaces.push_back(fd);
        }
        for (int fd : spaces) {
            if (setns(fd, CLONE_NEWNS) != 0) continue;
            uncoverDrive(drive);
            if (on) coverDrive(drive);
        }
        _exit(0);
    }
    int st = 0;
    if (!waitChild(child, kWaitMs, &st)) kill(child, SIGKILL);   // a drive that answers nothing: reaped later
}

}  // namespace session
}  // namespace thimsy
