// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: MIT

#define LOG_TAG "ThimsyCardFiles"

#include "CardFiles.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <map>
#include <memory>
#include <utility>

#include <log/log.h>

#include "NanoJson.h"
#include "NanoPrompt.h"

namespace nanolinux {
namespace cardfiles {

namespace njson = android::njson;

const char kFolderVar[] = "THIMSY_CARD_FILES";
const char kStagingName[] = ".thimsy-move";
const char kOlderName[] = "older-saves";
const char kAsideSuffix[] = ".thimsy-moved";
const char kGoneSuffix[] = ".thimsy-gone";

namespace {

constexpr int kMaxDepth = 32;
constexpr size_t kBuffer = 256u << 10;
constexpr long long kDay = 24 * 60 * 60;
constexpr long long kFirstLocalTime = 1767225600;   // 2026-01-01: before the first image, so a clock not set yet
constexpr long long kFirstCardTime = 315619200;     // 1980-01-02: FAT's own zero is the day before
constexpr unsigned long long kRoomLeft = 16ull << 20;

class Fd {
 public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    Fd(Fd&& other) noexcept : fd_(other.fd_) { other.fd_ = -1; }
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) {
            reset();
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }
    ~Fd() { reset(); }
    int get() const { return fd_; }
    bool ok() const { return fd_ >= 0; }
    void reset() {
        if (fd_ >= 0) close(fd_);
        fd_ = -1;
    }

 private:
    int fd_;
};

std::string dirPart(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string namePart(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string join(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    return b.empty() ? a : a + "/" + b;
}

std::vector<std::string> partsOf(const std::string& path) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < path.size()) {
        size_t end = path.find('/', pos);
        if (end == std::string::npos) end = path.size();
        if (end > pos) out.push_back(path.substr(pos, end - pos));
        pos = end + 1;
    }
    return out;
}

bool nameMatches(const std::string& pattern, const std::string& name) {
    const size_t star = pattern.find('*');
    if (star == std::string::npos) return pattern == name;
    const std::string head = pattern.substr(0, star), tail = pattern.substr(star + 1);
    return name.size() >= head.size() + tail.size() && name.compare(0, head.size(), head) == 0 &&
           name.compare(name.size() - tail.size(), tail.size(), tail) == 0;
}

// How many bytes the character at s[i] has, 0 when it is none: exFAT keeps names as UTF-16 and refuses the rest.
size_t utf8Length(const std::string& s, size_t i) {
    const auto at = [&s](size_t k) { return k < s.size() ? (unsigned char)s[k] : 0u; };
    const unsigned a = at(i), b = at(i + 1);
    if (a < 0x80) return 1;
    const size_t n = a >= 0xC2 && a <= 0xDF ? 2 : a >= 0xE0 && a <= 0xEF ? 3 : a >= 0xF0 && a <= 0xF4 ? 4 : 0;
    for (size_t k = 1; k < n; k++)
        if ((at(i + k) & 0xC0) != 0x80) return 0;
    // Longer than needed, half of a UTF-16 pair, or past the last character.
    if ((a == 0xE0 && b < 0xA0) || (a == 0xED && b > 0x9F) || (a == 0xF0 && b < 0x90) || (a == 0xF4 && b > 0x8F)) return 0;
    return n;
}

// One file or folder of a save, `rel` under the item's folder.
struct Node {
    std::string rel;
    bool dir = false;
    struct stat st = {};
};

// What is moved, kept or put aside as one: a file, or a folder with all in it.
struct Unit {
    std::string rel;
    bool dir = false;
    std::vector<Node> nodes;   // a folder before what is in it
    long long newest = 0;
};

enum class Failure { None, Full, Other };

class Mover {
 public:
    Mover(const Emulator& emulator, const Options& options, std::string cardPath, long long now)
        : e_(emulator), o_(options), cardPath_(std::move(cardPath)), now_(now) {}

    bool twoCopies() const { return twoCopies_; }
    Failure failure() const { return failure_; }
    const std::string& folder() const { return folder_; }

    // The card's folder, made when missing, and rid of what a move that was cut left there.
    bool openCard() {
        folder_ = cardPath_ + "/emulator_config/" + e_.folder;
        Fd card(open(cardPath_.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (!card.ok()) return failed("open", cardPath_);
        folderFd_ = openDir(card.get(), "emulator_config/" + e_.folder, true);
        if (!folderFd_.ok()) return failed("open", folder_);
        struct statfs fs;
        // EXFAT_SUPER_MAGIC, MSDOS_SUPER_MAGIC
        fat_ = o_.fatNames >= 0 ? o_.fatNames != 0
                                : fstatfs(folderFd_.get(), &fs) == 0 && (fs.f_type == 0x2011BAB0L || fs.f_type == 0x4d44L);
        struct stat st;
        if (fstatat(folderFd_.get(), kStagingName, &st, AT_SYMLINK_NOFOLLOW) == 0 && !dropStaging())
            return failed("clear", folder_ + "/" + kStagingName);
        return true;
    }

    // The item's files are on the card and its link stands. later: a program that is told its folder uses one
    // place for all of them, so what may be deleted waits there until every item is on the card.
    bool settleItem(const Item& item, bool later) {
        const std::string target = join(folder_, item.card);
        if (!item.link) {
            Fd local = openPath(item.local, false);
            // Gone, or behind a link: the folder above it is on the card already.
            if (!local.ok()) return errno == ENOENT || errno == ENOTDIR || errno == ELOOP || failed("open", item.local);
            if (!later) return moveOut(item, local.get());
            std::vector<Node> done;
            if (!merge(item, local.get(), &done)) return false;
            if (!done.empty()) later_.emplace_back(std::move(local), std::move(done));
            return true;
        }
        Fd parent = openPath(dirPart(item.local), true);
        if (!parent.ok()) return errno == ELOOP || errno == ENOTDIR ? usersOwn(item.local) : failed("open", item.local);
        const std::string name = namePart(item.local);
        struct stat st;
        const bool there = fstatat(parent.get(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0;
        if (there && S_ISLNK(st.st_mode)) {
            const std::string now = readLink(parent.get(), name);
            if (now != target && !ourLink(now, item)) return usersOwn(item.local);
            if (!makeTarget(item)) return false;
            if (now != target && !putLink(parent.get(), name, target)) return false;
            finishAside(item, parent.get(), name);   // failed: tried again at the next start, with the link in use
            return true;
        }
        if (there && !S_ISDIR(st.st_mode)) return usersOwn(item.local);
        // A first link to a card with no room left would only make saves fail. One to saves that are there, with
        // none here, is made all the same: without it the emulator would start as if there were none.
        if ((anyFile(parent.get(), name, 0) || !anyFile(folderFd_.get(), item.card, 0)) && !roomFor(0, 0)) return false;
        if (!makeTarget(item)) return false;
        if (!finishAside(item, parent.get(), name)) return false;
        if (!there) return putLink(parent.get(), name, target);
        Fd local(openat(parent.get(), name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
        if (!local.ok()) return failed("open", item.local);
        std::vector<Node> done;
        if (!merge(item, local.get(), &done)) return false;
        const std::string aside = freeName(parent.get(), name + kAsideSuffix);
        if (hit("rename-local") || renameat(parent.get(), name.c_str(), parent.get(), aside.c_str()) != 0)
            return failed("rename", item.local);
        if (!putLink(parent.get(), name, target)) {
            // Back as it was: the emulator goes on with it.
            if (renameat(parent.get(), aside.c_str(), parent.get(), name.c_str()) != 0)
                ALOGW("card files: %s stays at %s until the next start", item.local.c_str(), aside.c_str());
            return false;
        }
        erase(parent.get(), name, aside, local.get(), done);
        return true;
    }

    void removeLater() {
        for (const auto& l : later_) removeMoved(l.first.get(), l.second);
        later_.clear();
    }

    bool dropStaging() {
        if (!folderFd_.ok()) return true;
        return removeAll(folderFd_.get(), kStagingName, 0);
    }

    // No card: a real folder on /storage where our link points to a card that is not there.
    void settleWithout(const Item& item) {
        if (!item.link) return;
        Fd parent = openPath(dirPart(item.local), false);
        if (!parent.ok()) return;
        const std::string name = namePart(item.local), aside = name + kAsideSuffix;
        struct stat st;
        if (fstatat(parent.get(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) {
            if (!S_ISLNK(st.st_mode) || !ourLink(readLink(parent.get(), name), item)) return;
            if (hit("unlink-link") || unlinkat(parent.get(), name.c_str(), 0) != 0) {
                failed("unlink", item.local);
                return;
            }
        }
        // A move that was cut before its old files were deleted: they are the newest this device has.
        if (hit("aside-back")) return;
        if (renameat(parent.get(), aside.c_str(), parent.get(), name.c_str()) != 0 && errno == ENOENT)
            mkdirat(parent.get(), name.c_str(), 0755);
        flushDir(parent.get());
    }

 private:
    // ---- small steps ----

    bool hit(const char* what) const {
        if (!o_.before) return false;
        const int e = o_.before(what);
        if (e == 0) return false;
        errno = e;
        return true;
    }

    void flushDir(int dir) const {
        if (o_.flush) fsync(dir);
    }

    bool failed(const char* what, const std::string& path) {
        const int e = errno;
        const bool full = e == ENOSPC || e == EDQUOT;
        if (failure_ == Failure::None) failure_ = full ? Failure::Full : Failure::Other;
        ALOGW("card files: %s: %s %s: %s; its files stay on the device", e_.id.c_str(), what, path.c_str(), strerror(e));
        return false;
    }

    bool usersOwn(const std::string& path) const {
        ALOGI("card files: %s: %s is not Nano's to change", e_.id.c_str(), path.c_str());
        return true;
    }

    // One folder at a time, never through a link.
    Fd openDir(int base, const std::string& rel, bool make) const {
        Fd at(openat(base, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        for (const std::string& part : partsOf(rel)) {
            if (!at.ok()) return at;
            Fd next(openat(at.get(), part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
            if (!next.ok() && errno == ENOENT && make) {
                if (hit("mkdir") || (mkdirat(at.get(), part.c_str(), 0775) != 0 && errno != EEXIST)) return Fd();
                next = Fd(openat(at.get(), part.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
            }
            at = std::move(next);
        }
        return at;
    }

    // A folder of the data partition. storageDir itself is the system's; below it no link is followed.
    Fd openPath(const std::string& path, bool make) const {
        const std::string base = o_.storageDir + "/";
        if (path.compare(0, base.size(), base) != 0) {
            errno = EINVAL;
            return Fd();
        }
        Fd storage(open(o_.storageDir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        return storage.ok() ? openDir(storage.get(), path.substr(base.size()), make) : Fd();
    }

    // A path as the card takes it.
    std::string onCard(const std::string& rel) const {
        if (!fat_) return rel;
        std::string out;
        for (const std::string& part : partsOf(rel)) out = join(out, cardName(part));
        return out;
    }

    static std::string readLink(int dir, const std::string& name) {
        char buf[PATH_MAX];
        const ssize_t n = readlinkat(dir, name.c_str(), buf, sizeof buf);
        return n > 0 && (size_t)n < sizeof buf ? std::string(buf, (size_t)n) : std::string();
    }

    // <storage>/<any id>/emulator_config/<folder>/<rel>: made here, for this card or another.
    bool ourLink(const std::string& target, const Item& item) const {
        const std::string head = o_.storageDir + "/", tail = "/" + join("emulator_config/" + e_.folder, item.card);
        if (target.size() <= head.size() + tail.size() || target.compare(0, head.size(), head) != 0 ||
            target.compare(target.size() - tail.size(), tail.size(), tail) != 0)
            return false;
        const std::string id = target.substr(head.size(), target.size() - head.size() - tail.size());
        return id.find('/') == std::string::npos && id != "." && id != "..";
    }

    bool makeTarget(const Item& item) {
        struct stat st;
        if (!item.card.empty() && fstatat(folderFd_.get(), item.card.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0 &&
            S_ISDIR(st.st_mode))
            return true;
        return openDir(folderFd_.get(), item.card, true).ok() || failed("make", join(folder_, item.card));
    }

    // Under another name and renamed, so there is always a link or a folder where one was.
    bool putLink(int parent, const std::string& name, const std::string& target) {
        const std::string tmp = name + ".thimsy-link";
        unlinkat(parent, tmp.c_str(), 0);
        if (hit("symlink") || symlinkat(target.c_str(), parent, tmp.c_str()) != 0) return failed("link", name);
        if (hit("rename-link") || renameat(parent, tmp.c_str(), parent, name.c_str()) != 0) {
            const int e = errno;
            unlinkat(parent, tmp.c_str(), 0);
            errno = e;
            return failed("link", name);
        }
        flushDir(parent);
        ALOGI("card files: %s: %s is on %s", e_.id.c_str(), name.c_str(), target.c_str());
        return true;
    }

    // Whether there is a file in the folder. One that cannot be read counts as none.
    bool anyFile(int base, const std::string& rel, int depth) const {
        Fd dir = openDir(base, rel, false);
        std::vector<std::string> names;
        if (!dir.ok() || depth > kMaxDepth || !namesIn(dir.get(), &names)) return false;
        for (const std::string& name : names) {
            struct stat st;
            if (fstatat(dir.get(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) continue;
            if (S_ISREG(st.st_mode) || (S_ISDIR(st.st_mode) && anyFile(dir.get(), name, depth + 1))) return true;
        }
        return false;
    }

    std::string freeName(int parent, const std::string& name) const {
        std::string free = name;
        struct stat st;
        for (int n = 2; fstatat(parent, free.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0; n++) free = name + std::to_string(n);
        return free;
    }

    // Deletes the folder `aside` (open as dir), under another name first: a save half deleted when the power
    // goes is then never taken for a whole one. It stays while anything is in it that is not in `done`.
    void erase(int parent, const std::string& name, const std::string& aside, int dir, const std::vector<Node>& done) {
        const std::string gone = freeName(parent, name + kGoneSuffix);
        if (hit("rename-aside") || renameat(parent, aside.c_str(), parent, gone.c_str()) != 0) return;
        flushDir(parent);
        removeMoved(dir, done);
        if (!hit("remove-aside")) unlinkat(parent, gone.c_str(), AT_REMOVEDIR);
    }

    // A move that was cut after the link stood: its old files are compared with the card's again, then deleted.
    bool finishAside(const Item& item, int parent, const std::string& name) {
        for (const char* suffix : {kGoneSuffix, kAsideSuffix}) {
            const std::string aside = name + suffix;
            Fd dir(openat(parent, aside.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
            if (!dir.ok()) continue;
            std::vector<Node> done;
            const bool gone = suffix == kGoneSuffix;
            if (!merge(item, dir.get(), &done, gone)) return false;
            if (!gone) {
                erase(parent, name, aside, dir.get(), done);
                continue;
            }
            if (!done.empty()) removeMoved(dir.get(), done);
            // Fails, and stays, with a link or the like in it.
            if (!hit("remove-aside")) unlinkat(parent, aside.c_str(), AT_REMOVEDIR);
        }
        return true;
    }

    bool moveOut(const Item& item, int src) {
        std::vector<Node> done;
        if (!merge(item, src, &done)) return false;
        removeMoved(src, done);
        return true;
    }

    // ---- what /storage has ----

    bool list(int dir, const std::string& rel, int depth, std::vector<Node>* out) {
        if (depth > kMaxDepth) {
            errno = ELOOP;
            return failed("read", rel);
        }
        Fd at = openDir(dir, rel, false);
        if (!at.ok()) return failed("read", rel);
        std::vector<std::string> names;
        if (!namesIn(at.get(), &names)) return failed("read", rel);
        for (const std::string& name : names) {
            Node n;
            n.rel = join(rel, name);
            if (fstatat(at.get(), name.c_str(), &n.st, AT_SYMLINK_NOFOLLOW) != 0) return failed("read", n.rel);
            n.dir = S_ISDIR(n.st.st_mode);
            if (!n.dir && !S_ISREG(n.st.st_mode)) {
                ALOGW("card files: %s: %s is no plain file and stays on the device", e_.id.c_str(), n.rel.c_str());
                continue;
            }
            out->push_back(n);
            if (n.dir && !list(dir, n.rel, depth + 1, out)) return false;
        }
        return true;
    }

    static bool namesIn(int dir, std::vector<std::string>* names) {
        const int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        DIR* d = fd < 0 ? nullptr : fdopendir(fd);
        if (d == nullptr) {
            if (fd >= 0) close(fd);
            return false;
        }
        errno = 0;
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name != "." && name != "..") names->push_back(name);
            errno = 0;
        }
        const int err = errno;
        closedir(d);
        errno = err;
        std::sort(names->begin(), names->end());
        return err == 0;
    }

    bool unitsOf(const Item& item, int src, std::vector<Unit>* units, std::vector<Node>* folders) {
        std::vector<Node> nodes;
        if (item.pattern.empty()) {
            if (!list(src, "", 0, &nodes)) return false;
        } else {
            std::vector<std::string> names;
            if (!namesIn(src, &names)) return failed("read", item.local);
            for (const std::string& name : names) {
                Node n;
                n.rel = name;
                if (nameMatches(item.pattern, name) && fstatat(src, name.c_str(), &n.st, AT_SYMLINK_NOFOLLOW) == 0 &&
                    S_ISREG(n.st.st_mode))
                    nodes.push_back(n);
            }
        }
        for (const Node& n : nodes) {
            const bool top = n.rel.find('/') == std::string::npos;
            if (item.whole && !top) {
                // Nodes come in the order they were walked, so the save this is part of is the last one.
                Unit& u = units->back();
                u.nodes.push_back(n);
                if (!n.dir) u.newest = std::max(u.newest, (long long)n.st.st_mtime);
                continue;
            }
            if (n.dir && !item.whole) {
                folders->push_back(n);
                continue;
            }
            Unit u;
            u.rel = n.rel;
            u.dir = n.dir;
            u.nodes.push_back(n);
            u.newest = n.dir ? 0 : (long long)n.st.st_mtime;
            units->push_back(u);
        }
        return true;
    }

    // ---- what the card has ----

    enum class There { No, Same, Other };

    // cardRel: the unit's place under the card's folder. *newest: the newest file there. part: what the unit
    // still has is all that is looked at (some of it may be deleted).
    There compare(int src, const Unit& unit, const std::string& cardRel, long long* newest, bool part = false) {
        *newest = 0;
        Fd parent = openDir(folderFd_.get(), dirPart(cardRel), false);
        struct stat st;
        if (!parent.ok() || fstatat(parent.get(), namePart(cardRel).c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0)
            return There::No;
        if (!unit.dir) {
            *newest = (long long)st.st_mtime;
            if (!S_ISREG(st.st_mode) || st.st_size != unit.nodes[0].st.st_size) return There::Other;
            return sameBytes(src, unit.rel, folderFd_.get(), cardRel) ? There::Same : There::Other;
        }
        if (!S_ISDIR(st.st_mode)) return There::Other;
        // A folder with no file in it is no save (hakuX's states/, emptied by the item before its own): whatever
        // the card has under that name stays, and there is no second copy to keep or to tell of.
        if (std::all_of(unit.nodes.begin(), unit.nodes.end(), [](const Node& n) { return n.dir; })) return There::Same;
        std::vector<Node> have;
        const Failure before = failure_;
        if (!list(folderFd_.get(), cardRel, 1, &have)) {
            failure_ = before;   // unreadable is only different: it stays, put aside
            return There::Other;
        }
        std::map<std::string, const Node*> byName;
        for (const Node& n : have) {
            byName[n.rel] = &n;
            if (!n.dir) *newest = std::max(*newest, (long long)n.st.st_mtime);
        }
        if (!part && have.size() != unit.nodes.size() - 1) return There::Other;
        for (size_t i = 1; i < unit.nodes.size(); i++) {
            const Node& n = unit.nodes[i];
            const std::string at = cardRel + "/" + onCard(n.rel.substr(unit.rel.size() + 1));
            const auto found = byName.find(at);
            if (found == byName.end() || found->second->dir != n.dir) return There::Other;
            if (!n.dir && (found->second->st.st_size != n.st.st_size || !sameBytes(src, n.rel, folderFd_.get(), at)))
                return There::Other;
        }
        return There::Same;
    }

    Fd openFile(int base, const std::string& rel) const {
        Fd dir = openDir(base, dirPart(rel), false);
        if (!dir.ok()) return Fd();
        // O_NONBLOCK: a fifo planted here must not hold the launch.
        Fd f(openat(dir.get(), namePart(rel).c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC));
        struct stat st;
        if (f.ok() && (fstat(f.get(), &st) != 0 || !S_ISREG(st.st_mode))) return Fd();
        return f;
    }

    static ssize_t readSome(int fd, char* buf) {
        for (;;) {
            const ssize_t n = read(fd, buf, kBuffer);
            if (n >= 0 || errno != EINTR) return n;
        }
    }

    static bool readBlock(int fd, char* buf, size_t* got) {
        *got = 0;
        while (*got < kBuffer) {
            const ssize_t n = read(fd, buf + *got, kBuffer - *got);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) return false;
            if (n == 0) break;
            *got += (size_t)n;
        }
        return true;
    }

    bool sameBytes(int baseA, const std::string& relA, int baseB, const std::string& relB) {
        Fd a = openFile(baseA, relA), b = openFile(baseB, relB);
        if (!a.ok() || !b.ok()) return false;
        std::unique_ptr<char[]> x(new char[kBuffer]), y(new char[kBuffer]);
        for (;;) {
            size_t m = 0, n = 0;
            if (!readBlock(a.get(), x.get(), &m) || !readBlock(b.get(), y.get(), &n) || m != n ||
                memcmp(x.get(), y.get(), m) != 0)
                return false;
            if (m < kBuffer) return true;
        }
    }

    // ---- the move ----

    bool roomFor(unsigned long long bytes, size_t files) {
        struct statvfs fs;
        if (fstatvfs(folderFd_.get(), &fs) != 0) return failed("look at", folder_);
        const unsigned long long block = fs.f_frsize ? fs.f_frsize : 4096;
        const unsigned long long need = bytes + files * block + kRoomLeft;
        if (!hit("room") && (unsigned long long)fs.f_bavail * block >= need) return true;
        errno = ENOSPC;
        return failed("move to", folder_);
    }

    // Copies src/rel to dstDir/name. Not on the card yet: flushStaged.
    bool copyFile(int src, const Node& n, int dstDir, const std::string& name) {
        Fd in = openFile(src, n.rel);
        if (!in.ok()) return failed("read", n.rel);
        if (hit("create")) return failed("write", n.rel);
        Fd out(openat(dstDir, name.c_str(), O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0664));
        if (!out.ok()) return failed("write", n.rel);
        std::unique_ptr<char[]> buf(new char[kBuffer]);
        for (;;) {
            const ssize_t got = readSome(in.get(), buf.get());
            if (got < 0) return failed("read", n.rel);
            if (got == 0) break;
            if (hit("write")) return failed("write", n.rel);
            for (ssize_t at = 0; at < got;) {
                const ssize_t put = write(out.get(), buf.get() + at, (size_t)(got - at));
                if (put < 0 && errno == EINTR) continue;
                if (put <= 0) return failed("write", n.rel);
                at += put;
            }
        }
        const struct timespec times[2] = {n.st.st_mtim, n.st.st_mtim};
        futimens(out.get(), times);   // which of two saves is newer is told by it
        return true;
    }

    // A file in the staging folder and the one it is a copy of.
    struct Staged {
        std::string from;
        std::string at;
    };

    bool stage(int src, const Unit& unit, int staging, const std::string& name, std::vector<Staged>* staged) {
        for (const Node& n : unit.nodes) {
            std::string at = join(name, onCard(n.rel.substr(std::min(n.rel.size(), unit.rel.size() + 1))));
            // Names in one save that the card takes for the same: folders become one, a file gets a number.
            if (n.dir) {
                if (hit("mkdir") || (mkdirat(staging, at.c_str(), 0775) != 0 && (errno != EEXIST || at == name)))
                    return failed("make", n.rel);
                continue;
            }
            Fd dir = openDir(staging, dirPart(at), false);
            if (!dir.ok()) return failed("open", at);
            struct stat st;
            const std::string wanted = at;
            for (int k = 2; fstatat(dir.get(), namePart(at).c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0; k++)
                at = wanted + " (" + std::to_string(k) + ")";
            if (!copyFile(src, n, dir.get(), namePart(at))) return false;
            staged->push_back({n.rel, at});
        }
        return true;
    }

    // All copies go to the card with one flush (one for each of a texture pack's thousands of files would take
    // minutes), and then each is read back from it.
    bool flushStaged(int src, int staging, const std::vector<Staged>& staged) {
        if (hit("flush") || (o_.flush && syncfs(staging) != 0)) return failed("flush", kStagingName);
        for (const Staged& s : staged) {
            Fd back = openFile(staging, s.at);
            if (!back.ok()) return failed("read back", s.from);
            posix_fadvise(back.get(), 0, 0, POSIX_FADV_DONTNEED);   // from the card, not from memory
            if (hit("compare") || !sameBytes(src, s.from, staging, s.at)) {
                errno = EIO;
                return failed("compare", s.from);
            }
        }
        return true;
    }

    // from (a path under fromDir) to `to` under the card's folder, whose folders are made. Never over a file.
    bool place(int fromDir, const std::string& from, const std::string& to) {
        Fd source = openDir(fromDir, dirPart(from), false), dir = openDir(folderFd_.get(), dirPart(to), true);
        if (!source.ok() || !dir.ok()) return failed("open the folder of", to);
        struct stat st;
        if (fstatat(dir.get(), namePart(to).c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0) {
            errno = EEXIST;
            return failed("rename to", to);
        }
        if (hit("rename") || renameat(source.get(), namePart(from).c_str(), dir.get(), namePart(to).c_str()) != 0)
            return failed("rename to", to);
        return true;
    }

    // A free name under older-saves/<date>/, "" when the same save is there already.
    std::string olderPlace(int src, const Unit& unit, const std::string& cardRel) {
        const std::string base = join(join(kOlderName, date()), cardRel);
        std::string at = base;
        for (int n = 2;; n++) {
            long long ignored = 0;
            const There there = compare(src, unit, at, &ignored);
            if (there == There::No) return at;
            if (there == There::Same) return std::string();
            at = base + " (" + std::to_string(n) + ")";
        }
    }

    // A free name for what the card has at cardRel now.
    std::string olderPlaceForCards(const std::string& cardRel) const {
        const std::string base = join(join(kOlderName, date()), cardRel);
        std::string at = base;
        struct stat st;
        for (int n = 2; fstatat(folderFd_.get(), at.c_str(), &st, AT_SYMLINK_NOFOLLOW) == 0; n++)
            at = base + " (" + std::to_string(n) + ")";
        return at;
    }

    std::string date() const {
        if (now_ < kFirstLocalTime) return "no-date";
        const time_t t = (time_t)now_;
        struct tm tm = {};
        char buf[16] = {};
        if (localtime_r(&t, &tm) == nullptr || strftime(buf, sizeof buf, "%Y-%m-%d", &tm) == 0) return "no-date";
        return buf;
    }

    // Every save under src is on the card, whole and flushed. *done: what may be deleted from src.
    bool merge(const Item& item, int src, std::vector<Node>* done, bool part = false) {
        std::vector<Unit> units;
        std::vector<Node> folders;
        if (!unitsOf(item, src, &units, &folders)) return false;
        struct Copy {
            size_t unit;
            There there;
            long long cardTime;
        };
        std::vector<Copy> copies;
        unsigned long long bytes = 0;
        size_t files = 0;
        for (size_t i = 0; i < units.size(); i++) {
            Copy c{i, There::No, 0};
            c.there = compare(src, units[i], join(item.card, onCard(units[i].rel)), &c.cardTime, part);
            if (c.there == There::Same) continue;
            for (const Node& n : units[i].nodes) {
                if (!n.dir) bytes += (unsigned long long)n.st.st_size;
                files++;
            }
            copies.push_back(c);
        }
        for (const Node& f : folders)
            if (!openDir(folderFd_.get(), join(item.card, onCard(f.rel)), true).ok())
                return failed("make", f.rel);
        if (!copies.empty() && !copyAll(item, src, units, copies, bytes, files, part)) return false;
        if (!units.empty()) {
            if (hit("flush-card") || (o_.flush && syncfs(folderFd_.get()) != 0)) return failed("flush", folder_);
        }
        for (const Unit& u : units) done->insert(done->end(), u.nodes.begin(), u.nodes.end());
        done->insert(done->end(), folders.begin(), folders.end());
        if (!copies.empty())
            ALOGI("card files: %s: %zu saves of %s copied to %s", e_.id.c_str(), copies.size(), item.local.c_str(),
                  folder_.c_str());
        return true;
    }

    // left: src is what a cut deletion left (kGoneSuffix). All of it was on a card, and a save may have lost files
    // since, so nothing of it becomes the one in use: this may be another card, or its save was deleted there.
    template <class Copies>
    bool copyAll(const Item& item, int src, const std::vector<Unit>& units, const Copies& copies,
                 unsigned long long bytes, size_t files, bool left) {
        if (!roomFor(bytes, files)) return false;
        if (hit("mkdir-staging") || (mkdirat(folderFd_.get(), kStagingName, 0775) != 0 && errno != EEXIST))
            return failed("make", kStagingName);
        Fd staging = openDir(folderFd_.get(), kStagingName, false);
        if (!staging.ok()) return failed("open", kStagingName);
        bool ok = true;
        std::vector<Staged> copied;
        for (size_t i = 0; ok && i < copies.size(); i++)
            ok = stage(src, units[copies[i].unit], staging.get(), std::to_string(i), &copied);
        ok = ok && flushStaged(src, staging.get(), copied);
        for (size_t i = 0; ok && i < copies.size(); i++) {
            const Unit& u = units[copies[i].unit];
            const std::string at = join(item.card, onCard(u.rel)), staged = std::to_string(i);
            // Looked at again: two names that differ only in case are one on exFAT.
            long long cardTime = 0;
            const There there = compare(src, u, at, &cardTime, left);
            if (there == There::Same) continue;
            if (there == There::No && !left) {
                ok = place(staging.get(), staged, at);
                continue;
            }
            if (!left && localIsNewer(u.newest, cardTime, now_)) {
                twoCopies_ = true;
                ok = place(folderFd_.get(), at, olderPlaceForCards(at)) && place(staging.get(), staged, at);
            } else {
                const std::string older = olderPlace(src, u, at);
                twoCopies_ = twoCopies_ || !older.empty();
                ok = older.empty() || place(staging.get(), staged, older);
            }
        }
        staging.reset();
        const int e = errno;
        dropStaging();
        errno = e;
        return ok;
    }

    // Only what was found on the card and has not changed since; a folder only when it is empty.
    void removeMoved(int src, const std::vector<Node>& done) {
        for (const Node& n : done) {
            if (n.dir) continue;
            Fd dir = openDir(src, dirPart(n.rel), false);
            struct stat st;
            if (!dir.ok() || fstatat(dir.get(), namePart(n.rel).c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0 ||
                st.st_ino != n.st.st_ino || st.st_size != n.st.st_size || st.st_mtim.tv_sec != n.st.st_mtim.tv_sec ||
                st.st_mtim.tv_nsec != n.st.st_mtim.tv_nsec || hit("remove"))
                continue;
            unlinkat(dir.get(), namePart(n.rel).c_str(), 0);
        }
        std::vector<std::string> folders;
        for (const Node& n : done)
            if (n.dir) folders.push_back(n.rel);
        std::sort(folders.begin(), folders.end(), [](const std::string& a, const std::string& b) {
            return a.size() != b.size() ? a.size() > b.size() : a < b;   // what is inside has the longer path
        });
        for (const std::string& f : folders) {
            Fd dir = openDir(src, dirPart(f), false);
            if (dir.ok()) unlinkat(dir.get(), namePart(f).c_str(), AT_REMOVEDIR);
        }
        flushDir(src);
    }

    // The staging folder only: copies whose saves are still whole where they came from.
    bool removeAll(int dir, const std::string& name, int depth) {
        struct stat st;
        if (fstatat(dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT;
        if (!S_ISDIR(st.st_mode)) return unlinkat(dir, name.c_str(), 0) == 0;
        if (depth > kMaxDepth) return false;
        {
            Fd at(openat(dir, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
            std::vector<std::string> names;
            if (!at.ok() || !namesIn(at.get(), &names)) return false;
            for (const std::string& n : names)
                if (!removeAll(at.get(), n, depth + 1)) return false;
        }
        return unlinkat(dir, name.c_str(), AT_REMOVEDIR) == 0;
    }

    const Emulator& e_;
    const Options& o_;
    const std::string cardPath_;
    const long long now_;
    std::string folder_;
    Fd folderFd_;
    bool fat_ = false;
    std::vector<std::pair<Fd, std::vector<Node>>> later_;
    bool twoCopies_ = false;
    Failure failure_ = Failure::None;
};

// ---- The record: {"version": 1, "emulators": {"<id>": {"card": "/storage/<id>", "told": "<notice>"}}} ----

struct Entry {
    std::string card;
    std::string told;
};

njson::Value readRecord(const std::string& path) {
    njson::Value v;
    std::string text;
    if (FILE* f = fopen(path.c_str(), "re")) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0 && text.size() < (64u << 10)) text.append(buf, n);
        fclose(f);
    }
    if (text.empty() || !njson::parse(text, &v) || !v.isObject()) v = njson::Value::makeObject();
    return v;
}

Entry entryIn(const njson::Value& record, const std::string& id) {
    Entry e;
    const njson::Value* all = record.find("emulators");
    const njson::Value* one = all && all->isObject() ? all->find(id) : nullptr;
    if (one && one->isObject()) {
        e.card = one->getString("card");
        e.told = one->getString("told");
    }
    return e;
}

// Lost in a power cut it is only written again: the user may be told once more.
void writeEntry(const std::string& path, njson::Value record, const std::string& id, const Entry& e) {
    njson::Value one = njson::Value::makeObject();
    one.set("card") = njson::Value::makeString(e.card);
    one.set("told") = njson::Value::makeString(e.told);
    const njson::Value* have = record.find("emulators");
    njson::Value all = have && have->isObject() ? *have : njson::Value::makeObject();
    all.set(id) = one;
    record.set("version") = njson::Value::makeNumber(1);
    record.set("emulators") = all;
    const std::string text = njson::serialize(record, true) + "\n", tmp = path + ".tmp";
    unlink(tmp.c_str());
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
    const bool ok = fd >= 0 && write(fd, text.data(), text.size()) == (ssize_t)text.size() && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0)
        ALOGW("card files: %s: %s", path.c_str(), strerror(errno));
}

void sleepFor(const Options& o, int ms) {
    if (o.sleep) {
        o.sleep(ms);
        return;
    }
    const struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&t, nullptr);
}

nanoplat::Volumes::EmulatorCard cardOf(const Options& o) {
    return o.card ? o.card() : nanoplat::Volumes::EmulatorCard();
}

bool isUnder(const std::string& path, const std::string& folder) {
    return path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 && path[folder.size()] == '/';
}

}  // namespace

bool localIsNewer(long long localTime, long long cardTime, long long now) {
    if (localTime < kFirstLocalTime || localTime > now + kDay) return false;
    if (cardTime < kFirstCardTime || cardTime > now + kDay) return false;
    return localTime > cardTime + 2;
}

std::string cardName(const std::string& name) {
    std::string out;
    for (size_t i = 0; i < name.size();) {
        const size_t n = utf8Length(name, i);
        const bool refused = n == 0 || (unsigned char)name[i] < 0x20 || strchr("\\/:*?\"<>|", name[i]) != nullptr;
        out += refused ? "_" : name.substr(i, n);
        i += std::max<size_t>(n, 1);
    }
    // The kernel leaves these out: "a." would be "a", and a name of dots alone nothing.
    for (size_t i = out.size(); i > 0 && out[i - 1] == '.'; i--) out[i - 1] = '_';
    return out;
}

std::string settle(const Emulator& emulator, const Options& options) {
    if (emulator.folder.empty()) return std::string();
    nanoplat::Volumes::EmulatorCard card = cardOf(options);
    // Joey64 has its folder from its own first start (first-run.sh): it is only told where.
    if (emulator.items.empty()) return card.path.empty() ? std::string() : card.path + "/emulator_config/" + emulator.folder;

    const njson::Value record = readRecord(options.recordFile);
    const Entry was = entryIn(record, emulator.id);
    // The saves are on a card that the boot has not got to yet, though another may be in: without this wait a game
    // would start with none, or with the other card's.
    if (!was.card.empty())
        for (int waited = 0; card.path != was.card && card.onItsWay && waited < options.cardWaitMs; waited += 100) {
            sleepFor(options, 100);
            card = cardOf(options);
        }

    const long long now = options.now ? options.now() : (long long)time(nullptr);
    Mover mover(emulator, options, card.path, now);
    Entry next = was;
    std::string folder;
    if (card.path.empty()) {
        for (const Item& item : emulator.items) mover.settleWithout(item);
        if (!was.card.empty() || card.readOnly) next.told = android::nanoprompt::kFilesOnDeviceKey;
    } else {
        std::vector<std::string> stuck;
        const bool told = std::none_of(emulator.items.begin(), emulator.items.end(), [](const Item& i) { return i.link; });
        if (!mover.openCard()) {
            for (const Item& item : emulator.items) mover.settleWithout(item);
        } else {
            for (const Item& item : emulator.items) {
                // A folder whose own part could not be moved out first stays as it is (Flycast's old data/).
                const bool holds = std::any_of(stuck.begin(), stuck.end(),
                                               [&](const std::string& s) { return isUnder(s, item.local); });
                if (!holds && mover.settleItem(item, told)) {
                    if (item.link) next.card = card.path;   // also when another folder stays: this one is there
                    continue;
                }
                stuck.push_back(item.local);
                mover.settleWithout(item);   // a link to a card that is not there would keep it from saving
            }
            if (stuck.empty()) mover.removeLater();
        }
        if (mover.failure() == Failure::None && stuck.empty()) {
            folder = mover.folder();
            next.card = card.path;
            next.told.clear();
        } else {
            next.told = mover.failure() == Failure::Full ? android::nanoprompt::kFilesCardFullKey : android::nanoprompt::kFilesOnDeviceKey;
        }
    }
    if (next.told != was.told && !next.told.empty() && options.notice) options.notice(next.told, emulator.name);
    if (mover.twoCopies() && options.notice) options.notice(android::nanoprompt::kFilesTwoCopiesKey, emulator.name);
    if (next.card != was.card || next.told != was.told) writeEntry(options.recordFile, record, emulator.id, next);
    return folder;
}

std::string current(const Emulator& emulator, const Options& options) {
    if (emulator.folder.empty()) return std::string();
    const nanoplat::Volumes::EmulatorCard card = cardOf(options);
    if (card.path.empty()) return std::string();
    if (!emulator.items.empty()) {
        const Entry was = entryIn(readRecord(options.recordFile), emulator.id);
        if (was.card != card.path || !was.told.empty()) return std::string();
    }
    return card.path + "/emulator_config/" + emulator.folder;
}

}  // namespace cardfiles
}  // namespace nanolinux
