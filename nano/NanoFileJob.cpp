/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "GammaOSNano"

#include "NanoFileJob.h"
#include "NanoAppFiles.h"
#include "NanoI18n.h"
#include "NanoSharedFiles.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <log/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>

#include "NanoScraper.h"   // isVolumeRoot

namespace android {
namespace nanofilejob {

namespace {

// The calling thread's copy buffer, made the first time it copies and kept until it ends. Never a
// thread_local array: that is part of every thread's block, copying or not (384 KB in each of Nano's,
// locked in memory by the home), and glibc then refuses a thread with a small stack (NanoPageLock.h).
constexpr size_t kCopyBuffer = 256 * 1024;
char* copyBuffer() {
    static thread_local std::unique_ptr<char[]> buf;
    if (!buf) buf.reset(new char[kCopyBuffer]);
    return buf.get();
}

std::string dirOf(const std::string& p) {
    const size_t sl = p.find_last_of('/');
    return sl == std::string::npos || sl == 0 ? std::string("/") : p.substr(0, sl);
}
std::string nameOf(const std::string& p) { return p.substr(p.find_last_of('/') + 1); }
std::string join(const std::string& dir, const std::string& rel) { return rel.empty() ? dir : dir + "/" + rel; }

bool under(const std::string& a, const std::string& b) {   // a is inside b
    return a.size() > b.size() && a.compare(0, b.size(), b) == 0 && a[b.size()] == '/';
}

// Each missing folder of dir, made (never a volume's own folder: with the card out that would put a
// folder where it mounts); the ones made go to *made.
void makeDirs(const std::string& dir, std::vector<std::string>* made) {
    for (size_t i = 1; i <= dir.size(); i++) {
        if ((i != dir.size() && dir[i] != '/') || nanoscraper::isVolumeRoot(dir.substr(0, i))) continue;
        if (::mkdir(dir.substr(0, i).c_str(), 0775) == 0 && made) made->push_back(dir.substr(0, i));
    }
}

// A regular file, opened without following a link anywhere on its path (O_NONBLOCK while opening,
// so a FIFO swapped in never blocks).
int openSource(const std::string& path) {
    const int fd = openNoFollow(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); errno = EINVAL; return -1; }
    const int fl = fcntl(fd, F_GETFL);
    if (fl != -1) fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
    return fd;
}

// Two destinations that may be one file on a card that ignores case (FAT, exFAT) share this.
std::string sameFileKey(std::string p) {
    for (auto& ch : p) ch = (unsigned char)ch >= 0x80 ? '\x80' : (char)tolower((unsigned char)ch);
    return p;
}

// The same bytes (a move tried before copied it already). false too once *stop is set.
bool sameContent(int in, const std::string& b, const std::atomic<bool>* stop) {
    struct stat sa, sb;
    if (fstat(in, &sa) != 0 || stat(b.c_str(), &sb) != 0 || sa.st_size != sb.st_size) return false;
    const int fb = open(b.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fb < 0) return false;
    constexpr size_t kPart = 64 * 1024;
    char* const ba = copyBuffer();
    char* const bb = ba + kPart;
    static_assert(2 * kPart <= kCopyBuffer, "both parts fit");
    bool same = true;
    for (off_t off = 0; same;) {
        if (stop && stop->load(std::memory_order_relaxed)) { same = false; break; }
        const ssize_t ra = pread(in, ba, kPart, off), rb = pread(fb, bb, kPart, off);
        if (ra != rb || ra < 0) { same = false; break; }
        if (ra == 0) break;
        same = memcmp(ba, bb, (size_t)ra) == 0;
        off += ra;
    }
    close(fb);
    return same;
}

// The empty folders under a folder (and it), removed: entered and removed by descriptor, never
// through a link.
bool pruneAt(int dfd, const char* name) {
    const int fd = openat(dfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    DIR* d = fdopendir(fd);
    if (!d) { close(fd); return false; }
    bool empty = true;
    while (dirent* e = readdir(d)) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        struct stat st;
        if (fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode) && pruneAt(fd, e->d_name)) continue;
        empty = false;
    }
    closedir(d);
    return empty && unlinkat(dfd, name, AT_REMOVEDIR) == 0;
}

bool stopped(const CopyIo* io) {   // with errno
    if (!io || !io->stop || !io->stop->load(std::memory_order_relaxed)) return false;
    errno = ECANCELED;
    return true;
}

void alive(const CopyIo* io) { if (io && io->alive) io->alive(); }

// The bytes of a file, or of the files in a folder; what cannot be read counts nothing. A linked folder on
// a network share shows as the folder it points to: one that is a folder above it is not gone into again.
struct FolderAbove { dev_t dev; ino_t ino; const FolderAbove* up; };
uint64_t treeBytes(int dfd, const char* name, const CopyIo* io, const FolderAbove* up = nullptr) {
    struct stat st;
    if (stopped(io) || fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) return 0;
    if (S_ISREG(st.st_mode)) return (uint64_t)st.st_size;
    if (!S_ISDIR(st.st_mode)) return 0;
    for (const FolderAbove* a = up; a; a = a->up)
        if (a->dev == st.st_dev && a->ino == st.st_ino) return 0;
    const FolderAbove here{st.st_dev, st.st_ino, up};
    const int fd = openat(dfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    DIR* d = fd >= 0 ? fdopendir(fd) : nullptr;
    if (!d) { if (fd >= 0) close(fd); return 0; }
    uint64_t bytes = 0;
    while (dirent* e = readdir(d))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) bytes += treeBytes(fd, e->d_name, io, &here);
    closedir(d);
    return bytes;
}

bool removeTreeAt(int dfd, const char* name, const CopyIo* io = nullptr) {
    struct stat st;
    if (stopped(io) || fstatat(dfd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) return false;
    if (S_ISDIR(st.st_mode)) {
        // The folder itself first: a link on a network share shows as the folder it points to, and this
        // takes only the link. Gone into, it would lose everything it points to, on the server.
        if (unlinkat(dfd, name, AT_REMOVEDIR) == 0) { alive(io); return true; }
        if (errno != ENOTEMPTY && errno != EEXIST) return false;
        const int fd = openat(dfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0) return false;
        DIR* d = fdopendir(fd);
        if (!d) { close(fd); return false; }
        bool ok = true;
        std::vector<std::string> names;
        while (dirent* e = readdir(d))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name);
        for (const auto& n : names) if (!removeTreeAt(fd, n.c_str(), io)) ok = false;
        closedir(d);
        return !stopped(io) && unlinkat(dfd, name, AT_REMOVEDIR) == 0 && ok;
    }
    if (unlinkat(dfd, name, 0) != 0) return false;
    alive(io);
    if (io && io->copied && S_ISREG(st.st_mode)) io->copied->fetch_add((uint64_t)st.st_size, std::memory_order_relaxed);
    return true;
}

// A move's original folder set aside as <folder>.nanomove (where the job then empties it) and a link
// to its copy in its place, owned like its parent; *path becomes the folder set aside.
bool linkFolder(std::string* path, const std::string& linkTo, const Hooks& h) {
    const std::string src = *path;
    std::string aside = src + ".nanomove";
    struct stat st, pst;
    for (int n = 2; lstat(aside.c_str(), &st) == 0; n++) aside = src + ".nanomove." + std::to_string(n);   // an earlier one's
    const bool had = lstat(src.c_str(), &st) == 0;
    if ((had && !S_ISDIR(st.st_mode)) || stat(dirOf(src).c_str(), &pst) != 0) {
        ALOGW("ps3menu: move: %s is not a folder to link", src.c_str());
        return false;
    }
    makeDirs(linkTo, nullptr);
    if (stat(linkTo.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {   // the card went
        ALOGW("ps3menu: move: %s is not there to link to", linkTo.c_str());
        return false;
    }
    if (had && rename(src.c_str(), aside.c_str()) != 0) {
        ALOGW("ps3menu: move: %s could not be set aside: %s", src.c_str(), strerror(errno));
        return false;
    }
    if (symlink(linkTo.c_str(), src.c_str()) != 0) {
        ALOGW("ps3menu: move: link %s -> %s failed: %s", src.c_str(), linkTo.c_str(), strerror(errno));
        if (had && rename(aside.c_str(), src.c_str()) != 0)
            ALOGW("ps3menu: move: %s could not be put back from %s: %s", src.c_str(), aside.c_str(), strerror(errno));
        return false;
    }
    if (lchown(src.c_str(), pst.st_uid, pst.st_gid) != 0) ALOGW("ps3menu: move: chown %s failed", src.c_str());
    if (h.restorecon) h.restorecon(src);
    if (had) *path = aside;
    return true;
}

// What treeCopyRec copied: its relative path, and a file's modification time when its copy began.
// was: a folder that was there before.
struct TreeCopied { std::string rel; bool folder = false; int64_t mtime = 0; bool was = false; };

struct TreeJob {
    const CopyIo* io = nullptr;
    bool whole = false;   // everything or nothing (a move): it ends at the first thing that does not copy
    bool ended = false;   // it ends here, and what was copied is taken back (copyWhole)
    std::vector<TreeCopied> copied;   // in the order made
    // Something did not copy (errno). A copy goes on with the rest, unless that would fail too.
    bool failed() {
        ended = ended || whole || errno == ECANCELED || errno == ENOSPC || errno == EDQUOT;
        return false;
    }
};

bool treeCopyRec(const std::string& src, const std::string& dst, const std::string& rel, TreeJob* job) {
    const std::string from = join(src, rel), to = join(dst, rel);
    struct stat st;
    if (stopped(job->io) || lstat(from.c_str(), &st) != 0) return job->failed();
    if (S_ISDIR(st.st_mode)) {
        const bool made = mkdir(to.c_str(), st.st_mode & 07777) == 0;
        if (!made) {
            struct stat tst;   // a folder there already is used, never a link to one (or a file)
            if (errno != EEXIST || lstat(to.c_str(), &tst) != 0 || !S_ISDIR(tst.st_mode)) return job->failed();
        }
        job->copied.push_back({rel, true, 0, !made});
        alive(job->io);
        const int fd = open(from.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        DIR* d = fd >= 0 ? fdopendir(fd) : nullptr;
        if (!d) { const bool ok = job->failed(); if (fd >= 0) close(fd); return ok; }
        std::vector<std::string> names;
        bool ok = true;
        for (;;) {
            errno = 0;
            dirent* e = readdir(d);
            if (!e) { if (errno != 0) ok = job->failed(); break; }   // a card pulled out part way is not the end of the list
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names.push_back(e->d_name);
        }
        closedir(d);
        for (size_t i = 0; !job->ended && i < names.size(); i++)
            if (!treeCopyRec(src, dst, rel.empty() ? names[i] : rel + "/" + names[i], job)) ok = false;
        return ok;
    }
    if (S_ISLNK(st.st_mode)) {
        // Copied as a link (cp -P): followed, a Move would delete the link after copying nothing.
        char buf[4096];
        const ssize_t n = readlink(from.c_str(), buf, sizeof(buf) - 1);
        if (n < 0) return job->failed();
        buf[n] = '\0';
        if (symlink(buf, to.c_str()) != 0) return job->failed();
        job->copied.push_back({rel, false, (int64_t)st.st_mtime});
        alive(job->io);
        return true;
    }
    if (S_ISREG(st.st_mode)) {
        if (!copyFile(from, to, COPY_EXCL_DIRECT, job->io)) return job->failed();
        job->copied.push_back({rel, false, (int64_t)st.st_mtime});
        alive(job->io);
        return true;
    }
    return true;   // a socket, FIFO or device: left out (and so never deleted by a Move)
}

// The oldest time a move gives its copies (2020): that of a move whose clock was never set.
constexpr int64_t kOldestStamp = 1577836800;

// A move's marker on its card (Mark).
class CardMark {
public:
    // The markers on the card: this device's, of a move that was cut short, and other devices'.
    void read(const Mark& m) {
        if (m.root.empty() || m.name.empty() || m.id.empty()) return;
        struct stat st;
        mCard = sdCanon(m.root);
        mDir = stat(mCard.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? mCard : m.root;
        const std::string prefix = m.name + "-", own = prefix + m.id;
        mPath = join(mDir, own);
        DIR* d = opendir(mDir.c_str());
        if (!d) return;
        while (dirent* e = readdir(d)) {
            if (strncmp(e->d_name, prefix.c_str(), prefix.size()) != 0
                || fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
                continue;
            mTaken.insert((int64_t)st.st_mtime);
            mEarlier = true;
            if (own == e->d_name) load((int64_t)st.st_mtime);
            else ALOGI("ps3menu: move: a move from another device to this card was cut short (%s)", e->d_name);
        }
        closedir(d);
    }
    bool earlier() const { return mEarlier; }
    bool earlierHere() const { return !mWas.empty(); }   // this device's, and it names folders
    bool on() const { return mStamp != 0; }              // the job's own is on the card
    bool onCard(const std::string& dst) const { return !mPath.empty() && under(dst, mCard); }
    // A copy of this device's move that was cut short, which nothing has written since. *began: when that
    // move began (about), by this device's clock. *pointing: it was cut while the program was pointed there
    // (settle): a whole copy, and the program may use it.
    bool cut(const std::string& dst, const struct stat& st, int64_t* began, bool* pointing) const {
        if (!S_ISREG(st.st_mode)) return false;
        for (const auto& e : mWas) {
            if (e.time != (int64_t)st.st_mtime || !covers(e.rel, dst)) continue;
            *began = e.began;
            *pointing = e.pointing;
            return true;
        }
        return false;
    }
    void taken(int64_t mtime) { if (!mPath.empty()) mTaken.insert(mtime); }   // the time of a file on the card
    // On the card, flushed, before anything is copied to these places (in sdCanon's spelling); those
    // that are not on it are left out. 0, or the errno when it could not be written.
    int begin(const std::vector<std::string>& dsts, const CopyIo* io) {
        if (mPath.empty()) return 0;
        std::set<std::string> rels;
        for (const auto& d : dsts)
            if (under(d, mCard) && d.find('\n') == std::string::npos) rels.insert(d.substr(mCard.size() + 1));
        if (rels.empty()) return 0;   // everything goes back to internal storage
        auto inside = [&](const std::string& r) {   // one of the others holds it (a cover's own place, in ES-DE's folder)
            for (size_t sl = r.rfind('/'); sl != std::string::npos && sl > 0; sl = r.rfind('/', sl - 1))
                if (rels.count(r.substr(0, sl))) return true;
            return false;
        };
        // A minute ago, so nothing written from now on gets it, and even: a FAT card counts in twos.
        int64_t t = std::max<int64_t>((int64_t)time(nullptr) - 60, kOldestStamp) & ~(int64_t)1;
        for (const auto& e : mWas) mTaken.insert(e.time);
        while (mTaken.count(t)) t -= 2;
        for (const auto& r : rels) if (!inside(r)) mNew.push_back({t, r, t});
        std::vector<Entry> all = mWas;
        all.insert(all.end(), mNew.begin(), mNew.end());
        errno = 0;
        int err = write(all, t) ? 0 : errno ? errno : EIO;
        if (err == 0 && (err = syncDir(mDir, io)) != 0 && mWas.empty()) unlink(mPath.c_str());
        if (err != 0) mNew.clear();
        else mStamp = t;
        return err;
    }
    // The time of the copies that go here; 0: not on the card, or no marker.
    int64_t stampFor(const std::string& dst) const { return mStamp && under(dst, mCard) ? mStamp : 0; }
    // Before a program is pointed at its copies, which are flushed: the marker says so of these places, so
    // that only an original written since wins there if this is where the move ends (the program may or may
    // not use the card then). It leaves out the places whose program is pointed there for good (pointed()):
    // a program's new files (after it was installed again, say) must not one day take the place of saves
    // nobody has written since. The marker itself stays until end(), so what clashes after a power cut
    // before that is still kept (Result::earlierCut). false: the card did not take it, and the program must
    // not be pointed there.
    bool settle(const std::function<bool(const std::string& dst)>& which, const CopyIo* io) {
        bool any = false;
        std::vector<Entry> rest;
        for (auto* list : {&mWas, &mNew})
            for (auto& e : *list) {
                if (!e.settled && which(join(mCard, e.rel))) e.settled = any = true;
                if (!e.done) rest.push_back(e);
            }
        if (!any) return true;
        if (!mStamp) return false;   // begin() could not change an earlier marker, which names one of them
        if (write(rest, mStamp) && syncDir(mDir, io) == 0) return true;
        ALOGW("ps3menu: move: the marker %s could not be changed: %s", mPath.c_str(), strerror(errno));
        return false;
    }
    // The program of these places uses them, and its settings that say so are on their drive: the next write
    // of the marker leaves them out.
    void pointed(const std::function<bool(const std::string& dst)>& which) {
        for (auto* list : {&mWas, &mNew})
            for (auto& e : *list) e.done = e.done || (e.settled && which(join(mCard, e.rel)));
    }
    // The marker goes, or keeps only the places that may still hold a copy that is not to win: those
    // gone() does not name. fresh: named by this job, else by the one before it. settled: settle() took it.
    void end(const std::function<bool(const std::string& dst, bool fresh, bool settled)>& gone, const CopyIo* io) {
        if (!mStamp) return;
        std::vector<Entry> rest;
        for (const auto& e : mWas)
            if (!gone(join(mCard, e.rel), false, e.settled)) rest.push_back(e);
        for (const auto& e : mNew)
            if (!gone(join(mCard, e.rel), true, e.settled)) rest.push_back(e);
        for (auto& e : rest) e.settled = false;   // one that stays: its program was not pointed there
        const bool ok = rest.empty() ? unlink(mPath.c_str()) == 0 || errno == ENOENT : write(rest, mStamp);
        if (!ok) ALOGW("ps3menu: move: the marker %s could not be changed: %s", mPath.c_str(), strerror(errno));
        syncDir(mDir, io);
        mStamp = 0;
    }
    // This job took its copies back: the marker is again what it was before. A card that does not take
    // the deletions keeps it, as its files may come back.
    void undo(const CopyIo* io) {
        if (mStamp && syncDir(mDir, io) == 0) end([](const std::string&, bool fresh, bool) { return fresh; }, io);
    }

private:
    // time: its copies' as the card shows it now. began: the same by this device's clock (load()).
    // pointing: as the marker had it. settled and done: this job's settle() and pointed().
    struct Entry { int64_t time; std::string rel; int64_t began; bool pointing = false, settled = false, done = false; };

    bool covers(const std::string& rel, const std::string& dst) const {
        const std::string dir = join(mCard, rel);
        return dst == dir || under(dst, dir);
    }
    // "time <seconds>": the marker's own modification time, then "to <seconds> <folder>" lines, or
    // "pointing <seconds> <folder>" (settle). A FAT card keeps local time, so after a change of time zone
    // all its files' times read shifted alike: the marker's own says by how much. Any other difference,
    // and its times say nothing.
    void load(int64_t mtime) {
        std::string text;
        const int fd = nanoshared::openRead(mPath);   // (Linux: the card's own mount is reached through a link)
        if (fd < 0) return;
        char buf[4096];
        for (ssize_t n; text.size() < (1u << 20) && (n = ::read(fd, buf, sizeof(buf))) > 0;) text.append(buf, (size_t)n);
        close(fd);
        int64_t shift = 0;
        bool known = false;
        for (size_t pos = 0; pos < text.size();) {
            const size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) break;   // a line without its end is not whole
            const std::string line = text.substr(pos, eol - pos);
            pos = eol + 1;
            char* end = nullptr;
            if (line.compare(0, 5, "time ") == 0) {
                shift = mtime - (int64_t)strtoll(line.c_str() + 5, &end, 10);
                known = shift % 900 == 0 && shift >= -26 * 3600 && shift <= 26 * 3600;
            } else if (const bool pointing = line.compare(0, 9, "pointing ") == 0; known && (pointing || line.compare(0, 3, "to ") == 0)) {
                const int64_t t = (int64_t)strtoll(line.c_str() + (pointing ? 9 : 3), &end, 10);
                if (end && *end == ' ' && end[1]) mWas.push_back({t + shift, end + 1, t, pointing});
            }
        }
        ALOGI("ps3menu: move: an earlier move to this card was cut short (%zu folders)", mWas.size());
    }
    bool write(const std::vector<Entry>& entries, int64_t t) const {
        std::string text = "Thimsy OS is moving files here. It removes this file when all of them are copied.\ntime "
                           + std::to_string(t) + "\n";
        for (const auto& e : entries)
            text += (e.pointing || e.settled ? "pointing " : "to ") + std::to_string(e.time) + " " + e.rel + "\n";
        nanoshared::NewFile f(mPath, 0664);
        if (!f.ok() || !f.write(text)) return false;
        struct timespec ts[2] = {};
        ts[0].tv_nsec = UTIME_OMIT;
        ts[1].tv_sec = (time_t)t;
        if (futimens(f.fd(), ts) != 0) ALOGW("ps3menu: move: %s keeps its own time: %s", mPath.c_str(), strerror(errno));
        return f.commit(true, true);
    }

    std::string mCard, mDir, mPath;   // the card in sdCanon's spelling, the folder the marker is in, the marker
    bool mEarlier = false;
    std::vector<Entry> mWas, mNew;    // what this device's leftover marker names, and this job's places
    std::set<int64_t> mTaken;         // times of files on the card, which the job's own must not be
    int64_t mStamp = 0;               // not 0: the marker is on the card
};

}  // namespace

std::function<bool(const std::string&)> cutCopies(const Mark& m) {
    auto mark = std::make_shared<CardMark>();
    mark->read(m);
    return [mark](const std::string& path) {
        struct stat st;
        int64_t began = 0;
        bool pointing = false;
        return lstat(path.c_str(), &st) == 0 && mark->cut(sdCanon(path), st, &began, &pointing) && !pointing;
    };
}

bool cutShort(const Mark& m) {
    CardMark mark;
    mark.read(m);
    return mark.earlierHere();
}

bool isTempName(const char* name) {   // copyFd's
    const size_t n = strlen(name), k = sizeof(".nanocopy") - 1;
    return n > k && strcmp(name + n - k, ".nanocopy") == 0;
}

// The temporary file of dst's copy, beside it: <name>.nanocopy, or a hash of a name too long for that.
static std::string tempFor(const std::string& dst) {
    const std::string name = nameOf(dst);
    if (name.size() + sizeof(".nanocopy") - 1 <= NAME_MAX) return dst + ".nanocopy";
    uint64_t hash = 14695981039346656037ull;   // FNV-1a
    for (const char ch : name) hash = (hash ^ (unsigned char)ch) * 1099511628211ull;
    char buf[40];
    snprintf(buf, sizeof(buf), "%016llx.nanocopy", (unsigned long long)hash);
    return join(dirOf(dst), buf);
}

std::string sizeText(uint64_t bytes) {
    char buf[32];
    const double b = (double)bytes;
    if (b >= 1024.0 * 1024.0 * 1024.0) snprintf(buf, sizeof(buf), "%.2f GB", b / (1024.0 * 1024.0 * 1024.0));
    else if (b >= 1024.0 * 1024.0) snprintf(buf, sizeof(buf), "%.1f MB", b / (1024.0 * 1024.0));
    else snprintf(buf, sizeof(buf), "%.0f KB", b / 1024.0);
    return buf;
}

int openNoFollow(const std::string& path, int flags) {
    if (path.empty() || path[0] != '/') { errno = EINVAL; return -1; }
    if (path == "/") return open("/", flags | O_CLOEXEC);
    int fd = open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -1;
    size_t a = 1;
    for (;;) {
        size_t b = path.find('/', a);
        const bool last = b == std::string::npos || path.find_first_not_of('/', b) == std::string::npos;
        if (b == std::string::npos) b = path.size();
        const std::string part = path.substr(a, b - a);
        if (part == "." || part == "..") { close(fd); errno = EINVAL; return -1; }
        if (!part.empty()) {
            const int next = last ? openat(fd, part.c_str(), flags | O_NOFOLLOW | O_CLOEXEC)
                                  : openat(fd, part.c_str(), O_PATH | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            const int err = errno;
            close(fd);
            if (next < 0) { errno = err; return -1; }
            fd = next;
        }
        if (last) return fd;
        a = b + 1;
    }
}

bool unlinkNoFollow(const std::string& path, int flags) {
    const int pfd = openNoFollow(dirOf(path), O_PATH | O_DIRECTORY);
    if (pfd < 0) return false;
    const bool ok = unlinkat(pfd, nameOf(path).c_str(), flags) == 0;
    const int err = errno;
    close(pfd);
    errno = err;
    return ok;
}

// renameNoReplace, each name in an open folder.
static int renameNoReplaceAt(int fromDir, const char* from, int toDir, const char* to, bool* unsupported) {
    if (!unsupported || !*unsupported) {
        int r = -1;
        errno = ENOSYS;
#ifdef __NR_renameat2
        r = (int)syscall(__NR_renameat2, fromDir, from, toDir, to, 1 /* RENAME_NOREPLACE */);
#endif
        if (r == 0) return 0;
        if (errno != EINVAL && errno != ENOSYS) return errno;
        if (unsupported) *unsupported = true;
    }
    struct stat st;   // a filesystem without it: check, then rename
    if (fstatat(toDir, to, &st, AT_SYMLINK_NOFOLLOW) == 0) return EEXIST;
    return renameat(fromDir, from, toDir, to) == 0 ? 0 : errno;
}

int renameNoReplace(const std::string& from, const std::string& to, bool* unsupported) {
    return renameNoReplaceAt(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), unsupported);
}

int syncDir(const std::string& path, const CopyIo* io) {
    struct stat st;
    const std::string dir = stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? path : dirOf(path);
    const int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return errno ? errno : EIO;
    errno = 0;
    const int r = io && io->syncfs ? io->syncfs(fd) : syncfs(fd);
    const int err = r != 0 ? (errno ? errno : EIO) : 0;
    close(fd);
    return err;
}

std::string realParent(const std::string& p) {
    std::string q = p;
    while (q.size() > 1 && q.back() == '/') q.pop_back();
    char buf[PATH_MAX];
    const std::string dir = dirOf(q);
    if (!realpath(dir.c_str(), buf)) return q;
    const std::string r = buf;
    return (r == "/" ? std::string() : r) + "/" + nameOf(q);
}

bool copyFd(int in, const std::string& dst, int flags, const CopyIo* io) {
    const int mode = flags & 0xff;
    struct stat sst;
    if (fstat(in, &sst) != 0) return false;
    const std::string target = mode == COPY_EXCL_DIRECT ? dst : tempFor(dst);
    const int oflags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, perm = mode == COPY_EXCL_DIRECT ? 0644 : 0664;
    if (!nanoshared::mayWriteIn(nanoshared::folderOf(target))) return false;   // a link into Nano's own places
    int out = open(target.c_str(), oflags, perm);
    if (out < 0 && errno == EEXIST && mode != COPY_EXCL_DIRECT) {   // an earlier copy's, cut short
        unlink(target.c_str());
        out = open(target.c_str(), oflags, perm);
    }
    if (out < 0) return false;
    char* const buf = copyBuffer();
    bool ok = true;
    int err = 0;
    uint64_t total = 0;
    for (off_t off = 0; ok;) {
        if (io && io->stop && io->stop->load(std::memory_order_relaxed)) { ok = false; err = ECANCELED; break; }
        const ssize_t rd = pread(in, buf, kCopyBuffer, off);
        if (rd < 0 && errno == EINTR) continue;
        if (rd < 0) { ok = false; err = errno; break; }
        if (rd == 0) break;
        for (ssize_t w = 0; w < rd;) {
            const ssize_t wr = io && io->write ? io->write(out, buf + w, (size_t)(rd - w)) : write(out, buf + w, (size_t)(rd - w));
            if (wr < 0 && errno == EINTR) continue;
            if (wr <= 0) { ok = false; err = wr < 0 ? errno : EIO; break; }
            w += wr;
        }
        off += rd;
        total += (uint64_t)rd;
        if (io && io->copied) io->copied->fetch_add((uint64_t)rd, std::memory_order_relaxed);
        alive(io);
    }
    if (ok && io && io->stamp) {   // before the flush below, which takes it along
        struct timespec ts[2] = {};
        ts[0].tv_nsec = UTIME_OMIT;
        ts[1].tv_sec = (time_t)io->stamp;
        if (futimens(out, ts) != 0) ALOGW("ps3menu: copy: %s keeps its own time: %s", dst.c_str(), strerror(errno));
    }
    // A full card or a write error often shows only when the data is flushed. Each file flushed alone
    // would flush a card's cache once per file: the caller flushes the whole filesystem once instead
    // (syncDir) before anything is deleted. A big file is flushed here, so a failure names it.
    const bool flush = (flags & COPY_FSYNC) || total > (256ull << 20);
    if (ok && flush && (io && io->fsync ? io->fsync(out) : fsync(out)) != 0) { ok = false; err = errno ? errno : EIO; }
    struct stat ost;
    if (ok && (fstat(out, &ost) != 0 || (uint64_t)ost.st_size != total || total != (uint64_t)sst.st_size)) {
        ALOGW("ps3menu: copy: %s is %llu bytes of %llu", dst.c_str(), (unsigned long long)total, (unsigned long long)sst.st_size);
        ok = false;
        err = EIO;
    }
    if (ok && mode == COPY_EXCL_DIRECT && fchmod(out, sst.st_mode & 0777) != 0) ALOGW("ps3menu: copy: chmod %s failed", dst.c_str());
    if (close(out) != 0 && ok) { ok = false; err = errno ? errno : EIO; }
    if (ok && mode != COPY_EXCL_DIRECT) {
        const int r = mode == COPY_REPLACE ? (rename(target.c_str(), dst.c_str()) == 0 ? 0 : errno)
                                           : renameNoReplace(target, dst, io ? &io->noReplaceUnsupported : nullptr);
        if (r != 0) { ok = false; err = r; }
    }
    if (!ok) {
        unlink(target.c_str());
        errno = err;
    }
    return ok;
}

bool copyFile(const std::string& src, const std::string& dst, int flags, const CopyIo* io) {
    const int in = open(src.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (in < 0) return false;
    struct stat st;
    if (fstat(in, &st) != 0 || !S_ISREG(st.st_mode)) { close(in); errno = EINVAL; return false; }
    const bool ok = copyFd(in, dst, flags, io);
    const int err = errno;
    close(in);
    errno = err;
    return ok;
}

// The explorer's copy, on its drive: true when all of it is there. What one that ended early made is taken away
// (not a folder that was there, or one something else put a file in meanwhile).
static bool copyWhole(const std::string& src, const std::string& dst, TreeJob* job) {
    const CopyIo* const io = job->io;
    if (!nanoshared::mayWriteIn(dirOf(dst))) return false;   // a link into Nano's own places (copyFd asks for files only)
    if (io && io->total) io->total->store(treeBytes(AT_FDCWD, src.c_str(), io), std::memory_order_relaxed);
    const bool ok = treeCopyRec(src, dst, std::string(), job);
    // Not one file of it: there is nothing to leave.
    if (!ok && std::all_of(job->copied.begin(), job->copied.end(), [](const TreeCopied& c) { return c.folder; })) job->ended = true;
    // On its drive before it is called done: a card that refuses the data often says so only now, and the
    // original goes next, by a move or by the user. By its folder: dst itself may be a link to another drive.
    if (const int err = job->ended ? 0 : syncDir(dirOf(dst), io)) {
        ALOGW("fe: copy: flushing %s failed: %s", dst.c_str(), strerror(err));
        job->ended = true;
    }
    if (!job->ended && !stopped(io)) {
        if (!ok && io && io->kept) io->kept->store(true, std::memory_order_release);
        errno = 0;
        return ok;
    }
    const std::string made = realParent(dst);
    for (auto it = job->copied.rbegin(); it != job->copied.rend(); ++it) {
        if (it->was) continue;
        if (unlinkNoFollow(join(made, it->rel), it->folder ? AT_REMOVEDIR : 0)) alive(io);
        else ALOGW("fe: copy: %s could not be taken away: %s", join(made, it->rel).c_str(), strerror(errno));
    }
    errno = 0;
    stopped(io);
    return false;
}

bool treeCopy(const std::string& src, const std::string& dst, const CopyIo* io) {
    TreeJob job;
    job.io = io;
    return copyWhole(src, dst, &job);
}

// A move within a drive: 0 when it is done and flushed. EXDEV: it has to be copied. Any other errno: a copy
// would not do better (EEXIST: the name is taken; EINVAL: into itself; the flush failed), or it is not
// known that nothing was moved.
static int moveByRename(const std::string& from, const std::string& to, const CopyIo* io) {
    const int src = openNoFollow(dirOf(from), O_PATH | O_DIRECTORY);
    if (src < 0) return errno;
    const int dst = nanoshared::openFolder(dirOf(to));   // as for a copy: no link into Nano's own places
    if (dst < 0) { const int err = errno; close(src); return err; }
    const std::string name = nameOf(from), as = nameOf(to);
    struct stat a, b;
    int err;
    // A folder of another group (/data/local/tmp, internal storage) gives what is made in it its group, and on
    // Android its label, which the apps need to read it. A rename would keep the old ones.
    if (fstat(src, &a) != 0 || fstat(dst, &b) != 0 || a.st_gid != b.st_gid) err = EXDEV;
    else if (io && io->rename) err = io->rename(from, to);
    else err = renameNoReplaceAt(src, name.c_str(), dst, as.c_str(), nullptr);
    // A drive that cannot do it. A server says so in many ways: one that cannot rename between two of its
    // disks only "refuses" (EACCES, EPERM, EIO). Copied then, once it is seen that nothing was moved.
    if (err != 0 && err != EXDEV && err != EEXIST && err != EINVAL
        && fstatat(src, name.c_str(), &a, AT_SYMLINK_NOFOLLOW) == 0
        && fstatat(dst, as.c_str(), &b, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT) {
        ALOGI("fe: move: %s cannot be renamed there (%s): copied", from.c_str(), strerror(err));
        err = EXDEV;
    }
    if (err == 0 && (err = syncDir(dirOf(to), io)) != 0) {
        ALOGW("fe: move: flushing %s failed: %s", to.c_str(), strerror(err));
        if (err == EXDEV) err = EIO;
        if (const int back = renameNoReplaceAt(dst, as.c_str(), src, name.c_str(), nullptr))
            ALOGW("fe: move: %s could not be put back: %s", from.c_str(), strerror(back));
    }
    close(src);
    close(dst);
    return err;
}

bool treeMove(const std::string& src, const std::string& dst, const CopyIo* io) {
    if (stopped(io)) return false;
    const std::string real = realParent(src);
    if (const int err = moveByRename(real, dst, io); err != EXDEV) {
        if (err != 0) ALOGW("fe: move: %s to %s: %s", real.c_str(), dst.c_str(), strerror(err));
        errno = err;
        return err == 0;
    }
    TreeJob job;
    job.io = io;
    job.whole = true;
    if (!copyWhole(real, dst, &job)) return false;   // else on the drive, before any source goes
    if (io && io->kept) io->kept->store(true, std::memory_order_release);
    bool ok = true;
    for (auto it = job.copied.rbegin(); it != job.copied.rend(); ++it) {
        // A file goes only while its copy is there, whole (the card pulled out meanwhile?), and it is still
        // what was copied: one a program wrote again since has its newest contents only here (2 seconds
        // are a FAT card's own rounding, as in run()).
        struct stat from, to;
        if (!it->folder
            && (lstat(join(real, it->rel).c_str(), &from) != 0 || lstat(join(dst, it->rel).c_str(), &to) != 0
                || (from.st_mode & S_IFMT) != (to.st_mode & S_IFMT) || (S_ISREG(from.st_mode) && from.st_size != to.st_size)
                || (int64_t)from.st_mtime > it->mtime + 2 || (int64_t)from.st_mtime < it->mtime - 2)) {
            ALOGW("fe: move: the copy of %s is not there, or it changed since; it is kept", join(real, it->rel).c_str());
            ok = false;
            continue;
        }
        if (unlinkNoFollow(join(real, it->rel), it->folder ? AT_REMOVEDIR : 0)) { alive(io); continue; }
        // A folder still holding what was left out (a FIFO, say) stays with it.
        if (it->folder && (errno == ENOTEMPTY || errno == EEXIST)) continue;
        ALOGW("fe: move: %s could not be removed: %s", join(real, it->rel).c_str(), strerror(errno));
        ok = false;
    }
    return ok;
}

bool treeRemoveAt(int dfd, const char* name) { return removeTreeAt(dfd, name); }

bool treeRemove(const std::string& p, const CopyIo* io) {
    const std::string real = realParent(p);
    const int pfd = openNoFollow(dirOf(real), O_PATH | O_DIRECTORY);
    if (pfd < 0) return false;
    if (io && io->total) io->total->store(treeBytes(pfd, nameOf(real).c_str(), io), std::memory_order_relaxed);
    const bool ok = removeTreeAt(pfd, nameOf(real).c_str(), io);
    close(pfd);
    if (!ok) stopped(io);   // its errno
    return ok;
}

Result run(std::vector<Pair> pairs, const Hooks& h) {
    Result res;
    Counters& c = res.counters;
    auto cancelled = [&]() { return h.cancelled && h.cancelled(); };
    auto report = [&]() { if (h.progress) h.progress(c); };
    auto rawPath = [&](const std::string& p) { return h.rawPath ? h.rawPath(p) : p; };
    const CopyIo* io = &h.io;
    io->noReplaceUnsupported = false;

    // An earlier try's leftovers go first (Pair::removeFirst), so the room check counts without them.
    // What is still there afterwards (stuck) stops its pair: the files left in it would be taken for
    // new copies, and the program pointed at old and new ones mixed.
    std::set<std::string> stuck;
    for (const auto& pr : pairs) {
        for (const auto& r : pr.removeFirst) {
            const int pfd = openNoFollow(dirOf(r), O_PATH | O_DIRECTORY);
            struct stat st;
            bool gone = (pfd >= 0 ? fstatat(pfd, nameOf(r).c_str(), &st, AT_SYMLINK_NOFOLLOW) : lstat(r.c_str(), &st)) != 0
                        && errno == ENOENT;
            if (!gone && pfd >= 0) {
                gone = removeTreeAt(pfd, nameOf(r).c_str());
                if (gone) ALOGI("ps3menu: move: an earlier try's %s removed", r.c_str());
            }
            if (!gone) {
                ALOGW("ps3menu: move: an earlier try's %s could not be removed", r.c_str());
                stuck.insert(r);
            }
            if (pfd >= 0) close(pfd);
        }
    }

    // Every regular file (relative path) first, so the modal can show a total. A folder or file that
    // is there but cannot be read (a card pulled mid-copy), a required source that is missing, or a
    // link (a move takes nothing through one) counts as a failure, so the setting is not switched
    // to an incomplete copy; an optional source that does not exist (an unused default folder) is
    // simply skipped. Each source is walked by descriptor from its real folder, links never followed.
    // result: 0 copied, 1 already there (a different file), 2 failed, 3 merged, 4 already there (the same)
    // -1: not started. mtime: the original's when it was copied.
    // rewritten: relocate changed the copy (Hooks::rewrites), which was whole before.
    // keptCut: it replaced a copy of a move that was cut short, which is in the backup (Result::keptCut).
    struct Item { size_t pair; std::string rel; int result = -1; int err = 0; bool created = false; uint64_t size = 0; int64_t mtime = 0; bool rewritten = false, keptCut = false; };
    std::vector<Item> items;
    std::vector<std::pair<size_t, std::string>> emptyDirs;   // recreated at the destination
    std::vector<std::pair<size_t, std::string>> junk;        // a move's leftover temporary files
    std::vector<std::string> srcReal(pairs.size());
    int unreadable = 0, missingRequired = 0;
    std::vector<int> pairBad(pairs.size());   // each pair's part of unreadable and missingRequired
    std::vector<int> pairMissing(pairs.size());   // and of missingRequired alone
    auto bad = [&](size_t pi) { unreadable++; pairBad[pi]++; };
    // A file left out by its extension (an emulator's games). top: it is in the pair's folder itself.
    auto skipExt = [&](size_t pi, const char* name, bool top) {
        const char* dot = strrchr(name, '.');
        if (!dot || dot == name) return false;
        auto in = [dot](const std::vector<std::string>& exts) {
            for (const auto& x : exts)
                if (strcasecmp(dot + 1, x.c_str()) == 0) return true;
            return false;
        };
        return in(pairs[pi].skipExts) || (top && in(pairs[pi].skipTopExts));
    };
    std::function<void(size_t, int, const std::string&)> walk = [&](size_t pi, int fd, const std::string& rel) {
        const int dfd = dup(fd);
        DIR* d = dfd >= 0 ? fdopendir(dfd) : nullptr;
        if (!d) { if (dfd >= 0) close(dfd); bad(pi); return; }
        bool any = false;
        for (;;) {
            errno = 0;
            dirent* e = readdir(d);
            if (!e) { if (errno != 0) bad(pi); break; }
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            const std::string r = rel.empty() ? std::string(e->d_name) : rel + "/" + e->d_name;
            struct stat st;
            const bool there = fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0;
            // An interrupted copy's temporary file: copied, it would be the temporary file of its own
            // name's copy, which removes it. A move deletes it with the originals.
            if (there && S_ISREG(st.st_mode) && isTempName(e->d_name)) {
                if (pairs[pi].move) junk.emplace_back(pi, r);
                continue;
            }
            any = true;
            if (!there) { if (errno != ENOENT) bad(pi); continue; }
            const auto& skip = pairs[pi].skipDirs;
            if (S_ISDIR(st.st_mode)) {
                if (std::find(skip.begin(), skip.end(), r) != skip.end()) continue;
                const int child = openat(fd, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                if (child < 0) { if (errno != ENOENT) bad(pi); continue; }
                walk(pi, child, r);
                close(child);
            } else if (S_ISREG(st.st_mode)) {
                if (!skipExt(pi, e->d_name, rel.empty())) items.push_back({pi, r, -1, 0, false, (uint64_t)st.st_size});
            } else if (S_ISLNK(st.st_mode) && pairs[pi].move) {
                bad(pi);   // would be lost: nothing moves
            }
        }
        closedir(d);
        if (!any) emptyDirs.emplace_back(pi, rel);
    };
    auto collect = [&]() {
        items.clear();
        emptyDirs.clear();
        junk.clear();
        unreadable = 0; missingRequired = 0;
        std::fill(pairBad.begin(), pairBad.end(), 0);
        std::fill(pairMissing.begin(), pairMissing.end(), 0);
        for (size_t i = 0; i < pairs.size(); i++) {
            const Pair& pr = pairs[i];
            srcReal[i].clear();
            if (pr.src == pr.dst) continue;
            if (std::any_of(pr.removeFirst.begin(), pr.removeFirst.end(), [&](const std::string& r) { return stuck.count(r) > 0; })) {
                bad(i);
                continue;
            }
            struct stat st;
            if (lstat(pr.src.c_str(), &st) != 0) {
                if (errno != ENOENT) bad(i);
                else if (pr.required) { missingRequired++; pairBad[i]++; pairMissing[i]++; }
                continue;
            }
            std::string real = realParent(pr.src);
            if (lstat(real.c_str(), &st) != 0) { bad(i); continue; }
            if (S_ISLNK(st.st_mode)) {
                char buf[PATH_MAX];
                // A move's source that is a link: what it points at is not the program's to give away.
                if (pr.move || !realpath(real.c_str(), buf) || stat(buf, &st) != 0) {
                    ALOGW("ps3menu: copy: %s is a link; not %s", pr.src.c_str(), pr.move ? "moved" : "copied");
                    bad(i);
                    continue;
                }
                real = buf;
            }
            if (!pr.srcRoot.empty() && !under(sdCanon(real), pr.srcRoot)) {
                ALOGW("ps3menu: move: %s is not inside %s", real.c_str(), pr.srcRoot.c_str());
                bad(i);
                continue;
            }
            srcReal[i] = real;
            if (S_ISDIR(st.st_mode)) {
                const int fd = openNoFollow(real, O_RDONLY | O_DIRECTORY);
                if (fd < 0) { bad(i); continue; }
                walk(i, fd, std::string());
                close(fd);
            } else if (S_ISREG(st.st_mode)) {
                if (!skipExt(i, nameOf(real).c_str(), false))   // a single file
                    items.push_back({i, std::string(), -1, 0, false, (uint64_t)st.st_size});
            }
        }
    };
    collect();
    std::vector<std::string> canonDst(pairs.size());
    for (size_t i = 0; i < pairs.size(); i++) canonDst[i] = sdCanon(pairs[i].dst);

    // groupsApart: the groups left as they were, before anything is copied. Their pairs leave the
    // job (whatever they would have copied is not counted or copied).
    std::vector<int> failedGroups;
    auto dropGroups = [&](const std::vector<GroupProblem>& gone) {
        if (gone.empty()) return;
        auto isGone = [&](int g) {
            return std::any_of(gone.begin(), gone.end(), [&](const GroupProblem& p) { return p.group == g; });
        };
        std::vector<Pair> keep;
        for (auto& p : pairs) if (!isGone(p.group)) keep.push_back(std::move(p));
        pairs = std::move(keep);
        for (const auto& p : gone) {
            ALOGW("ps3menu: move: group %d left as it is (%d)", p.group, p.why);
            failedGroups.push_back(p.group);
            res.problems.push_back(p);
        }
        srcReal.assign(pairs.size(), std::string());
        pairBad.assign(pairs.size(), 0);
        pairMissing.assign(pairs.size(), 0);
        collect();
        canonDst.assign(pairs.size(), std::string());
        for (size_t i = 0; i < pairs.size(); i++) canonDst[i] = sdCanon(pairs[i].dst);
    };
    // The groups with a source that cannot be read, or a required one that is missing (only that:
    // kGroupMissing).
    auto unreadableGroups = [&]() {
        std::vector<GroupProblem> gone;
        for (size_t i = 0; i < pairs.size(); i++) {
            if (!pairBad[i]) continue;
            const int g = pairs[i].group;
            const int why = pairMissing[i] == pairBad[i] ? kGroupMissing : kGroupUnreadable;
            auto it = std::find_if(gone.begin(), gone.end(), [&](const GroupProblem& p) { return p.group == g; });
            if (it == gone.end()) gone.push_back({g, why});
            else if (why == kGroupUnreadable) it->why = why;
        }
        return gone;
    };
    if (h.groupsApart) dropGroups(unreadableGroups());
    CardMark mark;
    mark.read(h.mark);
    res.earlierCut = mark.earlier();

    // Whether what is at dst is a copy of a move that was cut short, which the original goes over. *keep: the
    // original was written since: a save played on, or a new file of a program that was installed again
    // meanwhile. It wins, but only this copy may have what was there before, so it goes to the backup first.
    // (Emulators only: ES-DE's folder stays when it is installed again, and what is staged for its move is
    // always new.) By the time its inode changed too: a file put back from somewhere keeps an old date. With
    // a clock that was not right then or is not now, no time tells, and the copy is kept.
    // Cut while the program was pointed at the card, the copy is whole: only an original written since wins.
    auto cutCopy = [&](const Pair& pr, const std::string& dst, const struct stat& there, const struct stat& original, bool* keep) {
        int64_t began = 0;
        bool pointing = false;
        if (!mark.cut(dst, there, &began, &pointing)) return false;
        const bool since = (int64_t)std::max(original.st_mtime, original.st_ctime) > began
                           || began <= kOldestStamp || (int64_t)time(nullptr) < began;
        *keep = since && h.groupsApart && !pr.backup.empty();
        return !pointing || *keep;
    };
    // What becomes of a file that is at the destination, before anything is copied (copyOne decides the same).
    struct Existing { bool newer = false, hollow = false, cut = false, keepCut = false, stays = false; };
    auto existing = [&](const Pair& pr, const std::string& dst, const struct stat& there, const struct stat& original) {
        Existing e;
        e.newer = !pr.move && pr.replaceOlder && original.st_mtime > there.st_mtime;
        e.hollow = S_ISREG(there.st_mode) && there.st_size == 0 && original.st_size > 0;
        e.cut = cutCopy(pr, dst, there, original, &e.keepCut);
        e.stays = !pr.overwrite && !e.newer && !e.hollow && !e.cut;
        return e;
    };

    // Room for what will be copied, on each destination drive, before anything is closed or copied:
    // every file the job writes (not the ones it leaves because one is there or it is left out),
    // rounded up to the drive's cluster, a cluster per new folder, and 8 MB to spare. groupsApart:
    // each group in the job's order, while there is room for it; one there is no room for is left
    // as it is (dropGroups), and the next one may still fit.
    {
        struct Drive { std::string path; uint64_t avail = 0, cluster = 4096; bool known = false; };
        // An overwrite needs only what it adds, but its copy sits beside the old file until the rename:
        // beside holds the biggest of those, as many as are copied at once. copies: a file of the job
        // lands on the drive (else only what goes to a backup folder does, and no room is kept to spare).
        struct Need {
            uint64_t want = 0, spare = 0;
            std::vector<uint64_t> beside;
            bool copies = false;
            uint64_t peak() const {
                uint64_t sum = 0;
                for (const uint64_t b : beside) sum += b;
                return sum;
            }
        };
        const size_t atOnce = (size_t)(h.copyThreads > 0 ? h.copyThreads : kCopyThreads);
        auto addBeside = [&](Need* to, uint64_t bytes) {
            to->beside.insert(std::upper_bound(to->beside.begin(), to->beside.end(), bytes, std::greater<uint64_t>()), bytes);
            if (to->beside.size() > atOnce) to->beside.pop_back();
        };
        std::map<dev_t, Drive> drives;
        std::map<dev_t, Need> total;   // what the groups kept need
        std::set<std::string> newDirs, counted;
        // A folder: its drive, nearest existing folder, and the missing folders up to it.
        struct Place { dev_t dev = 0; std::string parent; std::vector<std::string> made; };
        std::map<std::string, Place> parentOf;
        auto drive = [&](dev_t dev, const std::string& path) -> Drive& {
            Drive& d = drives[dev];
            if (d.path.empty()) {
                d.path = path;
                struct statvfs vfs;
                if ((h.statvfs ? h.statvfs(path.c_str(), &vfs) : ::statvfs(path.c_str(), &vfs)) == 0) {
                    d.known = true;
                    if (vfs.f_bsize) d.cluster = (uint64_t)vfs.f_bsize;
                    d.avail = (uint64_t)vfs.f_bavail * (uint64_t)vfs.f_frsize;
                }
            }
            return d;
        };
        auto placeOf = [&](const std::string& dirPath) -> const Place& {
            auto pit = parentOf.find(dirPath);
            if (pit != parentOf.end()) return pit->second;
            Place pl;
            std::string dir = dirPath;
            struct stat dirSt{};
            while (dir.size() > 1 && stat(dir.c_str(), &dirSt) != 0) {
                pl.made.push_back(dir);
                dir = dirOf(dir);
            }
            pl.dev = dirSt.st_dev;
            pl.parent = dir;
            return parentOf.emplace(dirPath, std::move(pl)).first->second;
        };
        // Each part of the job: the whole job, or each group in order (groupsApart).
        std::vector<int> parts;
        std::map<int, std::vector<size_t>> partItems, partDirs;
        auto partOf = [&](size_t pi) { return h.groupsApart ? pairs[pi].group : 0; };
        for (size_t i = 0; i < pairs.size(); i++)
            if (std::find(parts.begin(), parts.end(), partOf(i)) == parts.end()) parts.push_back(partOf(i));
        for (size_t i = 0; i < items.size(); i++) partItems[partOf(items[i].pair)].push_back(i);
        for (size_t i = 0; i < emptyDirs.size(); i++) partDirs[partOf(emptyDirs[i].first)].push_back(i);
        std::string problem;
        std::vector<GroupProblem> noRoom;
        size_t seen = 0;
        for (int part : parts) {
            std::map<dev_t, Need> need;
            std::set<std::string> dirs, files;   // this part's new folders, and the files it writes
            // The drive a new folder lands on, its missing parents counted a cluster each.
            auto place = [&](const std::string& dirPath, bool copies) -> const Place& {
                const Place& pl = placeOf(dirPath);
                if (pl.parent.size() > 1) {
                    const Drive& d = drive(pl.dev, pl.parent);
                    Need& n = need[pl.dev];
                    n.copies = n.copies || copies;
                    for (const auto& m : pl.made)
                        if (!newDirs.count(m) && dirs.insert(m).second) n.want += d.cluster;
                }
                return pl;
            };
            // A file copied to a backup folder (one on the drive it is on already is only renamed: from).
            auto toBackup = [&](const Pair& pr, const std::string& rel, off_t bytes, const dev_t* from) {
                const std::string dir = dirOf(rawPath(join(pr.backup, rel)));
                const Place& to = placeOf(dir);
                if (to.parent.size() <= 1 || (from && to.dev == *from)) return;
                place(dir, false);
                const Drive& d = drive(to.dev, to.parent);
                if (d.known) need[to.dev].want += ((uint64_t)bytes + d.cluster - 1) / d.cluster * d.cluster;
            };
            for (size_t ii : partItems[part]) {
                if ((++seen & 255) == 0 && cancelled()) break;
                const Item& it = items[ii];
                const Pair& pr = pairs[it.pair];
                if (!pr.merged.empty() && std::find(pr.merged.begin(), pr.merged.end(), it.rel) != pr.merged.end()) continue;
                const std::string src = join(srcReal[it.pair], it.rel);
                const std::string dst = join(canonDst[it.pair], it.rel);
                if (counted.count(dst) || files.count(dst)) continue;   // another pair of the job writes it already
                struct stat sst, dstSt;
                if (lstat(src.c_str(), &sst) != 0) continue;
                const bool exists = lstat(dst.c_str(), &dstSt) == 0;
                if (exists) mark.taken((int64_t)dstSt.st_mtime);
                const Existing old = exists ? existing(pr, dst, dstSt, sst) : Existing();
                if (old.stays) {
                    // It stays. A move's original that is not the same file goes to the backup.
                    struct stat raw;
                    if (pr.move && !pr.backup.empty() && sst.st_size != dstSt.st_size && stat(dirOf(rawPath(src)).c_str(), &raw) == 0)
                        toBackup(pr, it.rel, sst.st_size, &raw.st_dev);
                    continue;
                }
                files.insert(dst);
                if (old.cut ? old.keepCut : old.newer && pr.saveReplaced && !pr.backup.empty() && S_ISREG(dstSt.st_mode))
                    toBackup(pr, it.rel, dstSt.st_size, nullptr);
                const Place& pl = place(dirOf(dst), true);
                if (pl.parent.size() <= 1) continue;
                const Drive& d = drive(pl.dev, pl.parent);
                if (!d.known) continue;
                Need& n = need[pl.dev];
                n.spare = std::max(n.spare, pr.spare);
                const uint64_t size = ((uint64_t)sst.st_size + d.cluster - 1) / d.cluster * d.cluster;
                if (exists && S_ISREG(dstSt.st_mode)) {
                    const uint64_t had = ((uint64_t)dstSt.st_size + d.cluster - 1) / d.cluster * d.cluster;
                    if (size > had) n.want += size - had;
                    addBeside(&n, std::min(size, had));
                } else {
                    n.want += size;
                }
            }
            for (size_t di : partDirs[part]) place(join(canonDst[emptyDirs[di].first], emptyDirs[di].second), true);
            // With what the parts kept so far need on each drive.
            GroupProblem lack;
            for (const auto& kv : need) {
                const Drive& d = drives[kv.first];
                if (!d.known) continue;
                const Need& t = total[kv.first];
                const uint64_t margin = !t.copies && !kv.second.copies ? 0
                                        : std::max<uint64_t>(8ull * 1024 * 1024, std::max(t.spare, kv.second.spare));
                Need both = t;
                for (const uint64_t b : kv.second.beside) addBeside(&both, b);
                const uint64_t want = margin + t.want + kv.second.want + both.peak();
                if (want > d.avail) {
                    // What it needs, and what the parts kept so far leave of the drive.
                    // (No room for the backups alone is not the card's lack of it.)
                    const uint64_t kept = margin + t.want + t.peak();
                    lack = {part, kv.second.copies ? kGroupNoRoom : kGroupCopyFailed, h.groupsApart ? kv.second.want + kv.second.peak() : want,
                            h.groupsApart ? d.avail - std::min(d.avail, kept) : d.avail};
                    if (h.groupsApart)
                        ALOGI("ps3menu: copy: group %d: %s needs %llu bytes, %llu free", part, d.path.c_str(),
                              (unsigned long long)want, (unsigned long long)d.avail);
                    break;
                }
            }
            if (lack.why && h.groupsApart) {
                noRoom.push_back(lack);
                continue;
            }
            if (lack.why) {
                char buf[256];
                snprintf(buf, sizeof(buf), trDyn("Not enough space: %s needed, %s free. Nothing was copied."),
                         sizeText(lack.need).c_str(), sizeText(lack.avail).c_str());
                problem = buf;
            }
            for (const auto& kv : need) {
                Need& t = total[kv.first];
                t.want += kv.second.want;
                for (const uint64_t b : kv.second.beside) addBeside(&t, b);
                t.spare = std::max(t.spare, kv.second.spare);
                t.copies = t.copies || kv.second.copies;
            }
            newDirs.insert(dirs.begin(), dirs.end());
            counted.insert(files.begin(), files.end());
        }
        for (const auto& kv : total) {
            const Drive& d = drives[kv.first];
            if (!d.known) continue;
            ALOGI("ps3menu: copy: %s needs %llu bytes, %llu free", d.path.c_str(),
                  (unsigned long long)(8ull * 1024 * 1024 + kv.second.want + kv.second.peak()), (unsigned long long)d.avail);
        }
        if (!cancelled()) dropGroups(noRoom);
        const bool noneLeft = h.groupsApart && pairs.empty() && !failedGroups.empty();
        if (!problem.empty() || cancelled() || noneLeft) {   // nothing stopped or copied yet
            c.total = (int)items.size();
            if (!problem.empty()) {
                c.fail++;
                c.error = problem;
            }
            if (noneLeft) {
                c.fail += (int)failedGroups.size();
                c.error = trDyn("Some files could not be copied.");
                res.allGroupsOut = true;
            }
            res.failedGroups = failedGroups;
            report();
            return res;
        }
    }

    // The programs whose files move are closed first (they write their settings when they close).
    if (h.stopPrograms && h.stopPrograms()) {
        collect();
        if (h.groupsApart) dropGroups(unreadableGroups());
    }
    c.total = (int)items.size();
    c.bytesTotal = 0;
    for (const auto& it : items) c.bytesTotal += it.size;
    if (missingRequired > 0) {
        c.fail += missingRequired;
        c.error = trDyn("The current folder is missing. Is the SD card in?");
    } else if (unreadable > 0) {
        c.fail += unreadable;
        c.error = trDyn("Some folders could not be read.");
    }
    report();
    auto isMerged = [&](const Item& it) {
        const Pair& pr = pairs[it.pair];
        return !pr.merged.empty() && std::find(pr.merged.begin(), pr.merged.end(), it.rel) != pr.merged.end();
    };
    // Whether a file will be written to the marker's card.
    auto writesToCard = [&]() {
        return std::any_of(items.begin(), items.end(), [&](const Item& it) {
            const std::string dst = join(canonDst[it.pair], it.rel);
            struct stat sst, dstSt;
            if (isMerged(it) || !mark.onCard(dst) || lstat(join(srcReal[it.pair], it.rel).c_str(), &sst) != 0) return false;
            return lstat(dst.c_str(), &dstSt) != 0 || !existing(pairs[it.pair], dst, dstSt, sst).stays;
        });
    };
    // The marker, before the first copy (Mark). Without it a power cut could leave torn files that the
    // next try would keep, so nothing is copied then.
    // (Also without a file to copy, when an earlier marker is there: settle() has to be able to change it.)
    // A card without room for even that, whose own files all stay: no copy needs the marker, and the
    // programs are pointed at the card as they are.
    int noMark = 0;
    if ((!items.empty() || mark.earlierHere()) && !cancelled()) noMark = mark.begin(canonDst, io);
    if (noMark == ENOSPC && !writesToCard()) {
        ALOGI("ps3menu: move: no room for the marker on the card, and nothing to copy there");
        noMark = 0;
    }
    if (noMark != 0) {
        ALOGW("ps3menu: move: no marker could be written to the card (%s); nothing was copied", strerror(noMark));
        c.fail++;
        c.error = trDyn("Some files could not be copied.");
        res.failedGroups = failedGroups;
        report();
        return res;
    }
    const std::string errorBefore = c.error;   // groupsApart: a group's failed copies are its problem below
    std::vector<std::string> madeDirs;   // folders this job made, for a move given back
    bool stopped = false;
    // Each folder made once, under a lock, so madeDirs keeps every folder after its parent.
    std::mutex dirMu;
    std::set<std::string> dirsReady;
    auto ensureDirs = [&](const std::string& dir) {
        std::lock_guard<std::mutex> lk(dirMu);
        if (dirsReady.count(dir)) return;
        makeDirs(dir, &madeDirs);
        struct stat st;
        if (stat(dir.c_str(), &st) == 0) dirsReady.insert(dir);
    };
    // One file, on a copy thread: sets its result, err, created and mtime. mine: the file that is there
    // is this job's (another of its files went there, or the user's choice will). taken: another file the
    // user chose to put there (overwrite) already did.
    auto copyOne = [&](Item& it, const CopyIo* wio, const std::function<bool()>& mine, bool taken) {
        if (isMerged(it)) { it.result = 3; return; }   // its data is in another file of the job
        const Pair& pr = pairs[it.pair];
        const std::string src = join(srcReal[it.pair], it.rel);
        const std::string dst = join(pr.dst, it.rel);
        errno = 0;
        struct stat st{}, sst{};
        int result;
        const int in = openSource(src);
        int err = in < 0 ? errno : 0;
        const bool exists = lstat(dst.c_str(), &st) == 0;
        const bool checkAge = exists && pr.replaceOlder && S_ISREG(st.st_mode);
        const bool readable = in >= 0 && fstat(in, &sst) == 0;
        if (readable) it.mtime = (int64_t)sst.st_mtime;
        // An empty file in the place of one that is not: what a power cut can leave of an earlier copy.
        // Kept as the card's own, it would win over the only whole one.
        bool hollow = readable && exists && S_ISREG(st.st_mode) && st.st_size == 0 && sst.st_size > 0;
        // A copy of a move that was cut short, untouched since: it may be torn, so the original goes over it.
        bool keepCut = false;
        bool cut = readable && exists && cutCopy(pr, join(canonDst[it.pair], it.rel), st, sst, &keepCut);
        if ((hollow || cut) && mine()) hollow = cut = false;
        const int fsyncEach = pr.flush ? COPY_FSYNC : 0;
        // What this file replaces, kept in the backup first; false (and err): it could not be. An earlier
        // backup is never overwritten: the file goes beside it under the next free name (a.sav,
        // a.sav.nanosave1, ...), so a second merge cannot lose what the first kept.
        auto keepReplaced = [&]() {
            const std::string bak0 = join(pr.backup, it.rel);
            ensureDirs(dirOf(bak0));
            std::string bak;
            for (int k = 0; k < 100 && bak.empty(); k++) {
                const std::string cand = k == 0 ? bak0 : bak0 + ".nanosave" + std::to_string(k);
                struct stat bst;
                if (lstat(cand.c_str(), &bst) != 0) bak = cand;
            }
            if (bak.empty()) {
                err = EEXIST;   // no free name: the card file stays as it is
                return false;
            }
            const int old = open(dst.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
            const bool kept = old >= 0 && copyFd(old, bak, COPY_NEW | COPY_FSYNC, wio);
            if (!kept) err = errno == ENOSPC ? EIO : errno;   // (the backup's drive is full, not the destination)
            if (old >= 0) close(old);
            return kept;
        };
        if (!readable) {
            result = 2;
        } else if (exists && pr.move && !hollow) {
            // The very same file reached another way is never "moved" (that deletes it).
            struct stat b;
            const bool one = stat(rawPath(dst).c_str(), &b) == 0 && sst.st_dev == b.st_dev && sst.st_ino == b.st_ino;
            if (one) result = 2;
            else if (pr.overwrite && !taken) { result = copyFd(in, dst, COPY_REPLACE | fsyncEach, wio) ? 0 : 2; err = errno; }
            else if (S_ISREG(st.st_mode) && sameContent(in, dst, wio->stop)) result = 4;
            else if (wio->stop && wio->stop->load()) { result = 2; err = ECANCELED; }
            else if (cut && keepCut && !keepReplaced()) result = 2;
            else if (cut) {
                result = copyFd(in, dst, COPY_REPLACE | fsyncEach, wio) ? 0 : 2;
                err = errno;
                it.created = result == 0;
                it.keptCut = it.created && keepCut;
            }
            else result = 1;
        } else if (exists && !hollow && !cut && !pr.overwrite && !(checkAge && sst.st_mtime > st.st_mtime)) {
            result = 1;
        } else {
            ensureDirs(dirOf(dst));
            // A file this replaces is kept first (saveReplaced, keepCut); else it stays as it is.
            const bool keep = cut ? !hollow && keepCut : checkAge && pr.saveReplaced && !pr.backup.empty();
            if (keep && !keepReplaced()) {
                result = 2;
            } else if (copyFd(in, dst, (exists ? COPY_REPLACE : COPY_NEW) | fsyncEach, wio)) {
                result = 0;
                it.created = !exists || hollow || cut;
                it.keptCut = cut && keep;
            } else {
                err = errno;
                result = !exists && err == EEXIST ? 1 : 2;   // one appeared meanwhile: kept
            }
        }
        if (in >= 0) close(in);
        if (result == 2 && err == ECANCELED) result = -1;   // stopped part way by the cancel: no failure
        it.result = result;
        it.err = err;
    };
    // The bytes done: what the copy threads wrote (their io's copied), and the files not copied
    // (already there, merged or failed) whole once they are counted. Never past bytesTotal.
    std::atomic<uint64_t> copiedBytes{0};
    uint64_t passedBytes = 0;
    auto bytesNow = [&]() {
        return std::min<uint64_t>(c.bytesTotal, copiedBytes.load(std::memory_order_relaxed) + passedBytes);
    };
    // Counted on this thread in the job's order, whatever order the copies end in, so the counts and
    // the error are the same at any thread count. true: the destination is full (the copy stops).
    auto count = [&](const Item& it) {
        const bool full = it.result == 2 && it.err == ENOSPC;
        c.done++;
        if (it.result == 0 || it.result == 4) c.hits++;
        else if (it.result == 1) c.skip++;
        else if (it.result == 2) { c.fail++; if (c.error.empty()) c.error = trDyn("Some files could not be copied."); }
        if (full) c.error = trDyn("The destination is full. The copy stopped.");
        if (it.result != 0) passedBytes += it.size;
        c.bytesDone = bytesNow();
        report();
        return full;
    };

    // Copies with one file's destination (by two pairs, or two names a card sees as one) run one
    // after the other: never two writers on one .nanocopy.
    const size_t n = items.size();
    std::vector<size_t> after(n, SIZE_MAX), before(n, SIZE_MAX);   // the ones it may share its destination with
    {
        std::unordered_map<std::string, size_t> last;
        for (size_t i = 0; i < n; i++) {
            if (isMerged(items[i])) continue;
            auto ins = last.emplace(sameFileKey(join(canonDst[items[i].pair], items[i].rel)), i);
            if (!ins.second) {
                after[i] = ins.first->second;
                before[ins.first->second] = i;
                ins.first->second = i;
            }
        }
    }
    auto itemDst = [&](const Item& it) { return join(canonDst[it.pair], it.rel); };
    // One file under both paths (a card sees two names that differ only in case as one).
    auto oneFile = [&](const std::string& a, const std::string& b) {
        struct stat sa, sb;
        return a == b || (lstat(rawPath(a).c_str(), &sa) == 0 && lstat(rawPath(b).c_str(), &sb) == 0
                          && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino);
    };
    const int threads = (int)std::max<size_t>(1, std::min<size_t>(n, h.copyThreads > 0 ? h.copyThreads : kCopyThreads));
    // Each thread's io: the same functions, its own noReplaceUnsupported.
    std::vector<CopyIo> ios(threads);
    std::atomic<bool> giveUp{false};   // cancelled: the files being copied stop part way
    for (auto& w : ios) {
        if (h.io.write) w.write = [&h](int fd, const void* b, size_t len) { return h.io.write(fd, b, len); };
        if (h.io.fsync) w.fsync = [&h](int fd) { return h.io.fsync(fd); };
        if (h.io.syncfs) w.syncfs = [&h](int fd) { return h.io.syncfs(fd); };
        w.copied = &copiedBytes;
        w.stop = &giveUp;
    }
    std::atomic<size_t> next{0};
    std::atomic<bool> halt{false};   // cancelled or a full destination: no new file is started
    std::mutex mu;
    std::condition_variable cv;
    std::vector<char> finished(n, 0);   // under mu
    // groupsApart: a drive that filled up stops only the files that go there (an emulator brought back
    // to internal storage does not wait for room on the card).
    std::set<dev_t> fullDrives;         // under mu
    std::atomic<bool> anyFull{false};
    auto driveOf = [&](const Item& it) {
        struct stat st{};
        for (std::string dir = dirOf(itemDst(it)); stat(dir.c_str(), &st) != 0 && dir.size() > 1;) dir = dirOf(dir);
        return st.st_dev;
    };
    auto driveFull = [&](const Item& it) {
        if (!anyFull.load()) return false;
        const dev_t dev = driveOf(it);
        std::lock_guard<std::mutex> lk(mu);
        return fullDrives.count(dev) > 0;
    };
    // Files are taken in order, and every one taken is finished: those done are always the first ones.
    auto worker = [&](CopyIo* wio) {
        while (!halt.load()) {
            const size_t i = next.fetch_add(1);
            if (i >= n) return;
            if (after[i] != SIZE_MAX) {
                std::unique_lock<std::mutex> lk(mu);
                cv.wait(lk, [&]() { return finished[after[i]] != 0; });
            }
            bool taken = false;
            if (pairs[items[i].pair].overwrite)
                for (size_t j = after[i]; j != SIZE_MAX && !taken; j = after[j])
                    taken = items[j].result == 0 && pairs[items[j].pair].overwrite && oneFile(itemDst(items[j]), itemDst(items[i]));
            // Whole as soon as it has its name, one with flush is none of those that may be torn.
            wio->stamp = pairs[items[i].pair].flush ? 0 : mark.stampFor(itemDst(items[i]));
            // Looked at only when it matters: sameFileKey also puts files together that are not one (all
            // Japanese names of one length).
            auto mine = [&]() {
                for (size_t j = after[i]; j != SIZE_MAX; j = after[j])
                    if ((items[j].result == 0 || items[j].result == 4 || pairs[items[j].pair].overwrite)
                        && oneFile(itemDst(items[j]), itemDst(items[i])))
                        return true;
                for (size_t j = before[i]; j != SIZE_MAX; j = before[j])
                    if (pairs[items[j].pair].overwrite && oneFile(itemDst(items[j]), itemDst(items[i]))) return true;
                return false;
            };
            if (!driveFull(items[i])) copyOne(items[i], wio, mine, taken);
            if (items[i].result == 2 && items[i].err == ENOSPC) {
                if (h.groupsApart) {
                    const dev_t dev = driveOf(items[i]);
                    std::lock_guard<std::mutex> lk(mu);
                    fullDrives.insert(dev);
                    anyFull = true;
                } else {
                    halt = true;
                }
            }
            {
                std::lock_guard<std::mutex> lk(mu);
                finished[i] = 1;
            }
            cv.notify_all();
        }
    };
    size_t counted = 0;
    if (n > 0 && cancelled()) stopped = true;
    if (n > 0 && !stopped) {
        std::vector<std::thread> pool;
        for (int t = 0; t < threads; t++) pool.emplace_back(worker, &ios[t]);
        std::string shown;
        for (;;) {
            size_t ready;
            {
                std::unique_lock<std::mutex> lk(mu);
                // Woken by the next file in order finishing, or now and then to look at cancel.
                cv.wait_for(lk, std::chrono::milliseconds(100), [&]() { return finished[counted] != 0; });
                for (ready = counted; ready < n && finished[ready]; ready++) {}
            }
            for (; counted < ready && !stopped; counted++) stopped = count(items[counted]) && !h.groupsApart;
            if (stopped || counted == n) break;
            if (cancelled()) { stopped = true; giveUp = true; break; }
            // A big file's bytes as it copies (looked at about every 100 ms).
            if (const uint64_t b = bytesNow(); b != c.bytesDone) { c.bytesDone = b; report(); }
            const Item& cur = items[counted];   // the file being copied that the count waits on
            if (!isMerged(cur)) {
                const std::string name = cur.rel.empty() ? nameOf(join(srcReal[cur.pair], cur.rel)) : cur.rel;
                if (name != shown) { shown = name; c.status = name; report(); }
            }
        }
        halt = true;
        for (auto& t : pool) t.join();
        // Cancelled: the files that were being copied stopped part way, or finished and count. Past a full
        // destination nothing does, as when one file was copied at a time (their copies still go back with a move).
        const bool full = !h.groupsApart && counted > 0 && items[counted - 1].result == 2 && items[counted - 1].err == ENOSPC;
        for (; !full && counted < n && finished[counted]; counted++)
            if (items[counted].err != ECANCELED && count(items[counted]) && !h.groupsApart) break;
        for (const auto& w : ios)
            if (w.noReplaceUnsupported) io->noReplaceUnsupported = true;
    }
    // groupsApart: a group with a file that did not copy (or was not copied: the destination filled
    // up) is left as it is; the others go on.
    std::set<int> copyFailed;
    auto groupOut = [&](int g) {
        return copyFailed.count(g) > 0 || std::find(failedGroups.begin(), failedGroups.end(), g) != failedGroups.end();
    };
    // Of those, the ones that failed only because the destination filled up (a file that hit ENOSPC,
    // or one never started after the copy halted on it): kGroupCardFull, so the summary says the card is full.
    std::set<int> otherFailure;
    const bool filledUp = std::any_of(items.begin(), items.end(), [](const Item& it) { return it.result == 2 && it.err == ENOSPC; });
    if (h.groupsApart && !cancelled())
        for (const auto& it : items)
            if (it.result != 0 && it.result != 1 && it.result != 3 && it.result != 4) {
                copyFailed.insert(pairs[it.pair].group);
                const bool fullOnly = filledUp && (it.result == -1 || (it.result == 2 && it.err == ENOSPC));
                if (!fullOnly) otherFailure.insert(pairs[it.pair].group);
            }
    // Empty folders too: a program may count on one being there.
    for (const auto& ed : emptyDirs) {
        if (h.groupsApart ? cancelled() || groupOut(pairs[ed.first].group) : stopped || cancelled()) {
            if (h.groupsApart) continue;
            break;
        }
        const std::string dst = join(pairs[ed.first].dst, ed.second);
        struct stat st;
        makeDirs(dst, &madeDirs);
        if (stat(dst.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
            c.fail++;
            if (c.error.empty()) c.error = trDyn("Some files could not be copied.");
            if (h.groupsApart) {
                copyFailed.insert(pairs[ed.first].group);
                otherFailure.insert(pairs[ed.first].group);
            }
            report();
        }
    }
    for (int g : copyFailed) {
        const bool full = !otherFailure.count(g);
        ALOGW("ps3menu: move: group %d did not copy%s; left as it is", g, full ? " (the destination filled up)" : "");
        failedGroups.push_back(g);
        res.problems.push_back({g, full ? kGroupCardFull : kGroupCopyFailed});
    }
    if (!copyFailed.empty()) c.error = errorBefore;
    // groupsApart: clean while any group copied (the others are left as they were below).
    const bool anyGroupLeft = std::any_of(pairs.begin(), pairs.end(), [&](const Pair& p) { return !groupOut(p.group); });
    bool clean = !cancelled() && (h.groupsApart ? anyGroupLeft : c.fail == 0);
    if (h.groupsApart && !cancelled() && !anyGroupLeft) res.allGroupsOut = true;
    // (a pair only to be pointed at, relocate, goes through the same steps; its originals stay: skipped())
    const bool anyMove = std::any_of(pairs.begin(), pairs.end(), [](const Pair& p) { return p.move || p.relocate; });
    if (clean) {
        // Everything copied on its drive before any original goes, or a setting is switched to the
        // copy: one flush per destination drive, and a write error it reports fails the job (the
        // originals all stay). groupsApart: it fails the groups on that drive.
        std::vector<char> holds(pairs.size(), 0);   // pairs with a file at the destination
        for (const auto& it : items)
            if (it.result == 0 || it.result == 1 || it.result == 4) holds[it.pair] = 1;
        std::map<dev_t, int> flushed;   // each drive's errno
        for (size_t i = 0; i < pairs.size(); i++) {
            const Pair& pr = pairs[i];
            if (h.groupsApart && groupOut(pr.group)) continue;
            struct stat st;
            const std::string d = stat(pr.dst.c_str(), &st) == 0 && S_ISDIR(st.st_mode) ? pr.dst : dirOf(pr.dst);
            int err = 0;
            if (stat(d.c_str(), &st) != 0) {
                if (!holds[i]) continue;
                err = errno ? errno : ENOENT;   // gone since the copy: the card was pulled out
            } else {
                const auto drive = flushed.emplace(st.st_dev, 0);
                // By the drive's own mount: Android's shared storage (/storage) is a FUSE mount, whose
                // syncfs reaches no card.
                const std::string raw = rawPath(d);
                if (drive.second) drive.first->second = syncDir(access(raw.c_str(), F_OK) == 0 ? raw : d, io);
                err = drive.first->second;
            }
            if (err == 0) continue;
            ALOGW("ps3menu: move: flushing %s failed: %s", d.c_str(), strerror(err));
            if (h.groupsApart) {
                failedGroups.push_back(pr.group);
                res.problems.push_back({pr.group, kGroupCopyFailed});
                continue;
            }
            c.fail++;
            if (c.error.empty()) c.error = trDyn("Some files could not be copied.");
            report();
            clean = false;
            break;
        }
        if (h.groupsApart && std::all_of(pairs.begin(), pairs.end(), [&](const Pair& p) { return groupOut(p.group); })) {
            clean = false;
            res.allGroupsOut = true;
        }
        if (cancelled()) clean = false;   // asked for during the flush, which can take long
    }
    // The marker's places a group's files went to (or every group's: they are pointed at the card at once).
    auto placesOf = [&](int g) {
        return [&, g](const std::string& dst) {
            for (size_t i = 0; i < pairs.size(); i++)
                if ((!h.groupsApart || pairs[i].group == g)
                    && (canonDst[i] == dst || under(dst, canonDst[i]) || under(canonDst[i], dst)))
                    return true;
            return false;
        };
    };
    if (clean && anyMove && !h.groupsApart && !mark.settle(placesOf(0), io)) {
        c.fail++;
        if (c.error.empty()) c.error = trDyn("Some files could not be copied.");
        report();
        clean = false;
    }
    // A move: point each group's program at the copy, then take the originals away (the ones of a
    // group whose program could not be pointed at it stay where they were). Once that starts the
    // job can no longer be cancelled.
    std::vector<Conflict> conflicts;
    bool backupFailed = false, dstMissing = false;
    bool notTaken = false;   // an original that clashed and has no backup folder to go to: where it was
    // A file that should have gone and is still there: counted, and named when there is nothing worse to say.
    std::string leftOver;
    auto stays = [&](const std::string& path) {
        if (errno == ENOENT) return;
        ALOGW("ps3menu: move: %s could not be removed: %s", path.c_str(), strerror(errno));
        if (leftOver.empty()) leftOver = path;
    };
    auto takeBack = [&](const Item& it) {
        const std::string path = join(pairs[it.pair].dst, it.rel);
        if (it.created && unlink(path.c_str()) != 0) stays(path);
    };
    if (anyMove && !clean) {
        // Cancelled or failed: the card gets back what it had (the files and folders this job made there).
        // (Reported as it goes: the cancelled page tells a card that is slow from one that is gone.)
        for (const auto& it : items) {
            takeBack(it);
            if (it.created) report();
        }
        for (auto d = madeDirs.rbegin(); d != madeDirs.rend(); ++d) rmdir(d->c_str());
        if (leftOver.empty()) mark.undo(io);   // else a copy is still there, and the originals are the whole ones
    }
    if (clean && anyMove) {
        res.committed = true;
        if (h.committed) h.committed();
        auto flushAll = [&]() { if (h.syncAll) h.syncAll(); else sync(); };   // settings and links that just changed
        std::set<int> groups;
        for (const auto& p : pairs) if (p.group >= 0) groups.insert(p.group);
        auto relink = [&](size_t i) {   // a source renamed: its real path again
            srcReal[i] = realParent(pairs[i].src);
        };
        for (int g : groups) {
            if (groupOut(g)) continue;   // groupsApart: left as it is
            c.status = trDyn("Updating settings...");
            report();
            // The folders its links go to are looked at before anything of the program changes: a card
            // that has gone since the copy leaves the program as it was.
            bool ok = true;
            for (const auto& p : pairs) {
                if (p.group != g || p.linkTo.empty()) continue;
                struct stat st;
                makeDirs(p.linkTo, nullptr);
                ok = ok && stat(p.linkTo.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
            }
            ok = ok && (!h.groupsApart || mark.settle(placesOf(g), io));
            if (!ok || (h.relocate && !h.relocate(g))) {
                failedGroups.push_back(g);
                res.problems.push_back({g, kGroupNotSet});
                continue;
            }
            for (auto& it : items)
                if (h.rewrites && pairs[it.pair].group == g) it.rewritten = h.rewrites(g, join(pairs[it.pair].dst, it.rel));
            // A folder its program has no setting for: set aside (emptied below like any original) and
            // replaced by a link to its copy. Any of the group's links failing puts them all back.
            std::vector<std::pair<size_t, std::string>> linked;   // pair, its original's own path
            for (size_t i = 0; i < pairs.size() && ok; i++) {
                if (pairs[i].group != g || pairs[i].linkTo.empty()) continue;
                const std::string src = pairs[i].src;
                ok = linkFolder(&pairs[i].src, pairs[i].linkTo, h);
                if (ok) { linked.emplace_back(i, src); relink(i); }
            }
            if (!ok) {
                for (const auto& l : linked) {
                    unlink(l.second.c_str());
                    if (pairs[l.first].src != l.second && rename(pairs[l.first].src.c_str(), l.second.c_str()) != 0)
                        ALOGW("ps3menu: move: %s could not be put back from %s: %s", l.second.c_str(), pairs[l.first].src.c_str(),
                              strerror(errno));
                    pairs[l.first].src = l.second;
                    relink(l.first);
                }
                failedGroups.push_back(g);
                res.problems.push_back({g, kGroupNotSet});
            } else if (h.groupsApart && mark.on()) {
                flushAll();   // it uses the card for good before the marker stops naming its folder
                mark.pointed(placesOf(g));
            }
        }
        auto failed = [&](int group) { return std::find(failedGroups.begin(), failedGroups.end(), group) != failedGroups.end(); };
        // groupsApart: no program could be pointed at its files, so nothing moved.
        if (h.groupsApart && std::all_of(pairs.begin(), pairs.end(), [&](const Pair& p) { return failed(p.group); })) {
            res.committed = false;
            res.allGroupsOut = true;
        }
        // A group left where it was: what this job put on the card for it goes, or a later move
        // would keep it over newer originals.
        for (const auto& it : items)
            if (failed(pairs[it.pair].group)) takeBack(it);
        if (h.groupsApart) {   // and the folders it made for it, once empty (never a folder a group kept uses)
            auto inGroups = [&](const std::string& d, bool out) {
                return std::any_of(pairs.begin(), pairs.end(), [&](const Pair& p) {
                    return failed(p.group) == out && (d == p.dst || under(d, p.dst) || under(p.dst, d));
                });
            };
            for (auto d = madeDirs.rbegin(); d != madeDirs.rend(); ++d)
                if (inGroups(*d, true) && !inGroups(*d, false)) rmdir(d->c_str());
        }
        c.status = trDyn("Removing moved files...");
        report();
        flushAll();   // (the copies were flushed above)
        // The programs' settings are on their drives too, so the marker goes. What it names of a group left
        // as it was stays while a copy may still be there. (Still there because the card failed just now:
        // the marker cannot be changed either then, and says what settle() wrote.)
        mark.end([&](const std::string& dst, bool fresh, bool settled) {
            bool covered = settled;
            for (size_t i = 0; i < pairs.size(); i++) {
                const std::string& d = canonDst[i];
                const bool here = d == dst || under(dst, d);
                if (failed(pairs[i].group) && (here || under(d, dst))) return fresh && leftOver.empty();
                covered = covered || here;
            }
            return covered;
        }, io);
        auto skipped = [&](const Pair& pr) { return !pr.move || failed(pr.group); };
        std::unordered_map<std::string, std::vector<std::string>> written;   // what this job put on the card, by sameFileKey
        for (const auto& it : items)
            if (it.result == 0) written[sameFileKey(itemDst(it))].push_back(itemDst(it));
        auto ofThisJob = [&](const std::string& dst) {
            const auto w = written.find(sameFileKey(dst));
            return w != written.end()
                   && std::any_of(w->second.begin(), w->second.end(), [&](const std::string& p) { return oneFile(p, dst); });
        };
        std::vector<std::pair<std::string, std::string>> copiedAway;   // originals copied to a backup on another drive, and where
        // The clashing originals to the backup first: if one cannot go there, nothing is deleted.
        for (const auto& it : items) {
            const Pair& pr = pairs[it.pair];
            if (skipped(pr) || it.result != 1 || srcReal[it.pair].empty()) continue;
            if (pr.backup.empty()) { notTaken = true; continue; }
            const std::string src = join(srcReal[it.pair], it.rel);
            const std::string dst = join(pr.dst, it.rel);
            struct stat bst;
            if (lstat(dst.c_str(), &bst) != 0) { dstMissing = true; continue; }   // what it clashed with has gone: it stays
            std::string bak = join(pr.backup, it.rel);
            makeDirs(dirOf(bak), nullptr);
            if (lstat(bak.c_str(), &bst) == 0) {   // one there already (this job's, or an earlier one's): both kept
                const size_t sl = bak.find_last_of('/'), dot = bak.find_last_of('.');
                const bool hasExt = dot != std::string::npos && dot > sl + 1;
                const std::string stem = hasExt ? bak.substr(0, dot) : bak, ext = hasExt ? bak.substr(dot) : "";
                for (int n = 2; lstat(bak.c_str(), &bst) == 0; n++) bak = stem + " (" + std::to_string(n) + ")" + ext;
            }
            bool moved = false;
            const int pfd = openNoFollow(dirOf(src), O_PATH | O_DIRECTORY);
            if (pfd >= 0) {
                const std::string name = nameOf(src);
                moved = renameat(pfd, name.c_str(), AT_FDCWD, bak.c_str()) == 0;
                if (!moved) {   // another drive: copied, and the original removed below
                    const int in = openat(pfd, name.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
                    struct stat ist;
                    moved = in >= 0 && fstat(in, &ist) == 0 && S_ISREG(ist.st_mode) && copyFd(in, bak, COPY_NEW | COPY_FSYNC, io);
                    if (in >= 0) close(in);
                    if (moved) copiedAway.emplace_back(src, bak);
                }
                close(pfd);
            }
            if (moved) {
                struct stat dst2;
                const int64_t dsize = lstat(dst.c_str(), &dst2) == 0 && S_ISREG(dst2.st_mode) ? (int64_t)dst2.st_size : -1;
                conflicts.push_back({bak, dst, ofThisJob(itemDst(it)), dsize});
            } else {
                ALOGW("ps3menu: move: %s could not go to the backup folder", src.c_str());
                backupFailed = true;
                break;
            }
        }
        // The ones copied to another drive go once it has the copies' names too, not only their contents.
        if (!backupFailed) {
            std::set<dev_t> flushed;
            for (const auto& a : copiedAway) {
                struct stat st;
                const std::string dir = dirOf(a.second);
                if (stat(dir.c_str(), &st) == 0 && flushed.count(st.st_dev)) continue;
                if (const int err = syncDir(dir, io)) {
                    ALOGW("ps3menu: move: flushing %s failed: %s", dir.c_str(), strerror(err));
                    backupFailed = true;
                    break;
                }
                flushed.insert(st.st_dev);
            }
        }
        if (!backupFailed) {
            for (const auto& a : copiedAway)
                if (!unlinkNoFollow(a.first, 0)) stays(a.first);
            for (const auto& it : items) {
                const Pair& pr = pairs[it.pair];
                if (skipped(pr) || (it.result != 0 && it.result != 4) || srcReal[it.pair].empty()) continue;
                const std::string src = join(srcReal[it.pair], it.rel);
                // Its copy must still be on the card, whole (pulled out meanwhile?), and a file: a link's
                // size is its target's name's length. And it must be what was copied, not written again
                // since (Syncthing, a computer): 2 seconds are a FAT card's own rounding.
                struct stat st, sst;
                if (lstat(join(pr.dst, it.rel).c_str(), &st) != 0 || lstat(src.c_str(), &sst) != 0
                    || !S_ISREG(st.st_mode)
                    || (S_ISREG(sst.st_mode) && (it.rewritten ? st.st_size == 0 && sst.st_size > 0 : st.st_size != sst.st_size))
                    || (int64_t)sst.st_mtime > it.mtime + 2 || (int64_t)sst.st_mtime < it.mtime - 2) {
                    dstMissing = true;
                    continue;
                }
                if (!unlinkNoFollow(src, 0)) stays(src);
            }
            // Merged originals last: once the file holding their data has gone to the card or the backup.
            for (const auto& it : items) {
                const Pair& pr = pairs[it.pair];
                if (skipped(pr) || it.result != 3 || srcReal[it.pair].empty()) continue;
                bool waiting = false;
                for (const auto& m : pr.mergedInto) waiting = waiting || access((m + "/" + it.rel).c_str(), F_OK) == 0;
                if (waiting) { dstMissing = true; continue; }
                const std::string src = join(srcReal[it.pair], it.rel);
                if (!unlinkNoFollow(src, 0)) stays(src);
            }
            for (const auto& j : junk) {
                if (skipped(pairs[j.first]) || srcReal[j.first].empty()) continue;
                const std::string src = join(srcReal[j.first], j.second);
                if (!unlinkNoFollow(src, 0)) stays(src);
            }
        }
        // The folders left empty, the moved folder itself included. A folder linked without one
        // before is the link now: never followed into the card. (None when nothing was deleted.)
        for (size_t i = 0; !backupFailed && i < pairs.size(); i++) {
            const Pair& pr = pairs[i];
            struct stat st;
            if (!pr.move || failed(pr.group) || srcReal[i].empty() || lstat(srcReal[i].c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
                continue;
            const int pfd = openNoFollow(dirOf(srcReal[i]), O_PATH | O_DIRECTORY);
            if (pfd < 0) continue;
            pruneAt(pfd, nameOf(srcReal[i]).c_str());
            close(pfd);
        }
    }
    if (!failedGroups.empty()) {
        c.fail += (int)failedGroups.size();
        // groupsApart: problems says which, and why.
        if (c.error.empty() && !h.groupsApart) c.error = trDyn("Some programs could not be set to use the microSD card.");
    }
    if (backupFailed || dstMissing || notTaken) {
        c.fail++;
        if (c.error.empty())
            c.error = backupFailed ? trDyn("Some files could not be put in the backup folder. Nothing was deleted.")
                      : dstMissing ? trDyn("Some copies are missing from the microSD card. Their originals were kept.")
                                   : trDyn("Some files could not be copied.");
    }
    if (!leftOver.empty()) {
        c.fail++;
        if (c.error.empty()) {
            char msg[700];
            snprintf(msg, sizeof(msg), trDyn("%s could not be deleted (the folder may be read-only)."), nameOf(leftOver).c_str());
            c.error = msg;
        }
    }
    report();
    res.conflicts = std::move(conflicts);
    res.failedGroups = std::move(failedGroups);
    res.incomplete = backupFailed || dstMissing || notTaken;
    res.keptCut = (size_t)std::count_if(items.begin(), items.end(), [](const Item& it) { return it.keptCut; });
    return res;
}

}  // namespace nanofilejob
}  // namespace android
