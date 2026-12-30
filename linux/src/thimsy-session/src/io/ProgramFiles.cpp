// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "io/ProgramFiles.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <initializer_list>
#include <set>

#include "io/Idmap.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {
namespace programs {
namespace {

constexpr int kFolderFlags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
constexpr const char* kReadme = "README.txt";
constexpr const char* kReadmePart = "README.txt.part";

// The folder at `path` below the drive, or -1 with errno.
int openBelow(const std::string& drive, const std::string& path) {
    int at = open(drive.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    size_t pos = 0;
    while (at >= 0 && pos < path.size()) {
        size_t slash = path.find('/', pos);
        if (slash == std::string::npos) slash = path.size();
        const int next = openat(at, path.substr(pos, slash - pos).c_str(), kFolderFlags);
        const int e = errno;
        close(at);
        errno = e;
        at = next;
        pos = slash + 1;
    }
    return at;
}

int openFolderOf(const std::string& drive, const Program& p) {
    return openBelow(drive, std::string(kProgramsFolder) + "/" + p.folder);
}

std::vector<std::string> namesIn(int folder) {
    std::vector<std::string> out;
    const int again = openat(folder, ".", kFolderFlags);   // closedir closes it
    DIR* d = again < 0 ? nullptr : fdopendir(again);
    if (!d) {
        if (again >= 0) close(again);
        return out;
    }
    while (const struct dirent* e = readdir(d)) out.push_back(e->d_name);
    closedir(d);
    return out;
}

FileMark markFrom(const struct stat& st) {
    FileMark m;
    m.size = static_cast<uint64_t>(st.st_size);
    m.sec = st.st_mtim.tv_sec;
    m.nsec = st.st_mtim.tv_nsec;
    return m;
}

// Makes the folder and opens it. What is on a file system with owners is nano's, as all of the drive.
int makeFolderIn(int parent, const char* name, int* fd) {
    const bool made = mkdirat(parent, name, 0755) == 0;
    if (!made && errno != EEXIST) return errno;
    *fd = openat(parent, name, kFolderFlags);
    if (*fd < 0) return errno;
    if (made && fchown(*fd, kNanoId, kNanoId) != 0 && errno != EPERM) return errno;   // EPERM: exFAT has none
    return 0;
}

int makeFileIn(int parent, const char* name, const std::string& text, int extra) {
    const int fd = openat(parent, name, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC | extra, 0644);
    if (fd < 0) return errno;
    int e = 0;
    size_t at = 0;
    while (e == 0 && at < text.size()) {
        const ssize_t n = write(fd, text.data() + at, text.size() - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) e = n < 0 ? errno : EIO;
        if (n > 0) at += static_cast<size_t>(n);
    }
    if (e == 0 && fchown(fd, kNanoId, kNanoId) != 0 && errno != EPERM) e = errno;
    if (e == 0 && fsync(fd) != 0) e = errno;
    close(fd);
    return e;
}

}  // namespace

std::map<std::string, FileState> lookAt(const std::string& drive, const List& list, Marks* damaged) {
    std::map<std::string, FileState> out;
    std::map<std::string, std::vector<std::string>> names;   // by folder
    std::set<std::string> marked;
    for (const Program& p : list) {
        const int folder = openFolderOf(drive, p);
        FileState state = FileState::Missing;
        struct stat st;
        if (folder >= 0 && fstatat(folder, p.file.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode)) {
            const auto mark = damaged->find(p.file);
            const bool bad = mark != damaged->end() && mark->second == markFrom(st);
            if (bad) marked.insert(p.file);
            state = bad || static_cast<uint64_t>(st.st_size) != p.size ? FileState::Damaged : FileState::Ok;
        } else if (folder >= 0) {
            const auto in = names.find(p.folder);
            for (const std::string& n : in != names.end() ? in->second : (names[p.folder] = namesIn(folder))) {
                if (isFileOf(p.id, n)) state = FileState::Other;
            }
        }
        if (folder >= 0) close(folder);
        out[p.id] = state;
    }
    for (auto it = damaged->begin(); it != damaged->end();) {
        it = marked.count(it->first) ? std::next(it) : damaged->erase(it);
    }
    return out;
}

bool markOf(const std::string& drive, const Program& p, FileMark* mark) {
    const int folder = openFolderOf(drive, p);
    if (folder < 0) return false;
    struct stat st;
    const bool there = fstatat(folder, p.file.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0;
    close(folder);
    if (there) *mark = markFrom(st);
    return there;
}

int removeGroup(const std::string& drive, const List& list, const std::string& group) {
    int first = 0;
    auto note = [&first](int e) {
        if (first == 0) first = e;
    };
    for (const Program& p : list) {
        if (p.group != group) continue;
        const int folder = openFolderOf(drive, p);
        if (folder < 0) {
            if (errno != ENOENT) note(errno);
            continue;
        }
        bool gone = false;
        for (const std::string& n : namesIn(folder)) {
            if (!isFileOf(p.id, n, /*part=*/true)) continue;
            if (unlinkat(folder, n.c_str(), 0) == 0) {
                gone = true;
            } else if (errno != ENOENT) {
                note(errno);
            }
        }
        if (gone && fsync(folder) != 0) note(errno);
        close(folder);
    }
    return first;
}

bool treeIsThere(const std::string& drive) {
    struct stat st;
    return lstat((drive + "/Linux/" + kReadme).c_str(), &st) == 0;
}

int makeTree(const std::string& drive, const std::string& readme) {
    std::string text;
    if (!readFile(readme, &text)) return ENOENT;
    const int top = open(drive.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (top < 0) return errno;
    int linuxFolder = -1;
    int e = makeFolderIn(top, "Linux", &linuxFolder);
    close(top);
    if (e != 0) {
        if (linuxFolder >= 0) close(linuxFolder);
        return e;
    }
    struct Place {
        const char* folder;
        const char* below;   // nullptr for none
        bool noMedia;
    };
    for (const Place& p : {Place{"opt", nullptr, true}, Place{"usr", "local", true}, Place{"home", "player", false},
                           Place{"etc", nullptr, true}, Place{"var", "update", true}}) {
        int folder = -1, below = -1;
        if (e == 0) e = makeFolderIn(linuxFolder, p.folder, &folder);
        if (e == 0 && p.below) e = makeFolderIn(folder, p.below, &below);
        if (e == 0 && p.noMedia) {
            e = makeFileIn(folder, ".nomedia", "", O_EXCL);
            if (e == EEXIST) e = 0;
        }
        if (below >= 0) close(below);
        if (folder >= 0) close(folder);
    }
    if (e == 0) e = makeFileIn(linuxFolder, kReadmePart, text, O_TRUNC);
    if (e == 0 && renameat(linuxFolder, kReadmePart, linuxFolder, kReadme) != 0) e = errno;
    if (e == 0) fsync(linuxFolder);
    close(linuxFolder);
    return e;
}

}  // namespace programs
}  // namespace session
}  // namespace thimsy
