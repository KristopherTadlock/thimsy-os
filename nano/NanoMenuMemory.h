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

// The Quick Menu's memory behind a game, once memory can be compressed or swapped out (docs/linux/DECISIONS.md
// CU-QUICK-RAISE-5 and -6; NanoMenuOverlay.cpp's overlayMemoryTick and overlayPressWatch). Two parts:
//
//   Keeper  keeps what the menu's first picture touches in RAM, and only that: the overlay's own memory is
//           paged out, the ranges the menu draws from are locked "on fault" (mlock2: nothing is read in by
//           itself, and what is touched from then on stays), and the picture is drawn once more unseen by the
//           render thread. What was locked is then read, and too much of it is let go again.
//   Press   at the function button's press, which comes some 100 ms before its release opens the menu, asks the
//           kernel for the pages that are still out (touch).
//
// Threads of their own do all of it: a lock on the render thread once made the overlay miss its watchdog
// (overlayShow). mallopt(M_CACHE_COUNT_MAX, 0) and the purge at Nano's start come before any lock and stay: a
// locked page is not cleared by MADV_DONTNEED, and Mali's driver trusts calloc's zeros (NanoMenu.cpp).
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace android {
namespace menumemory {

// ---- which memory ----

enum class Kind { Other, Code, Driver, Font, Heap };

struct Range {
    uintptr_t from = 0, to = 0;
    Kind kind = Kind::Other;
    size_t bytes() const { return to - from; }
};

inline bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

// What a mapping is to the menu. perms, inode and name as /proc/self/maps has them; afterGuard: it follows a
// mapping nobody may touch, as a thread's stack does where stacks have no name (glibc).
//   Code    Nano's own program text
//   Driver  the GL driver's program text
//   Font    a font of the menu's; not CJK's or the emojis', which are 20 MB and 10 MB and seldom drawn
//   Heap    malloc's memory
// Everything else stays as it is: GPU and shared buffers, stacks, libraries' data (relocated, written once), and
// the code of FFmpeg, curl, ICU and the like, which no menu draws with.
//
// constants: with their constants and relocated tables too (the home's lock, lockProgram).
inline Kind kindOf(const std::string& perms, unsigned long inode, const std::string& name, bool afterGuard,
                   bool constants = false) {
    if (perms.size() < 4 || perms[0] != 'r' || perms[3] != 'p') return Kind::Other;   // shared: a buffer
    const std::string base = name.substr(name.rfind('/') + 1);
    if (inode != 0) {
        if (base.compare(0, 4, "Noto") == 0 && (has(base, "CJK") || has(base, "Emoji"))) return Kind::Other;
        for (const char* ext : {".ttf", ".otf", ".ttc"})
            if (base.size() > 4 && base.compare(base.size() - 4, 4, ext) == 0)
                return perms[1] == 'w' ? Kind::Other : Kind::Font;
        if (perms[2] != 'x' && !(constants && perms[1] != 'w')) return Kind::Other;
        if (base == "nano" || base == "thimsy-nano" || base == "gammaos-nano" || base == "nano-headless") return Kind::Code;
        for (const char* lib : {"libgallium", "_dri.so", "libmali", "libGLES", "libEGL", "libglapi", "libgbm",
                                "libIMGegl", "libsrv_um"})   // the last two: PowerVR's, under its thin libGLESv2
            if (has(base, lib)) return Kind::Driver;
        return Kind::Other;
    }
    if (perms[1] != 'w' || perms[2] == 'x') return Kind::Other;
    if (name == "[heap]" || has(name, "scudo:") || has(name, "libc_malloc")) return Kind::Heap;
    return name.empty() && !afterGuard ? Kind::Heap : Kind::Other;   // glibc's: no name at all
}

// The menu's ranges in the text of /proc/self/maps, neighbours of a kind joined.
inline std::vector<Range> choose(const std::string& maps, bool constants = false) {
    std::vector<Range> out;
    uintptr_t guardEnd = 0;
    for (size_t at = 0; at < maps.size();) {
        const size_t eol = maps.find('\n', at);
        const std::string line = maps.substr(at, eol == std::string::npos ? eol : eol - at);
        at = eol == std::string::npos ? maps.size() : eol + 1;
        unsigned long from = 0, to = 0, inode = 0;
        char perms[8] = {};
        int name = 0;
        if (sscanf(line.c_str(), "%lx-%lx %7s %*x %*s %lu %n", &from, &to, perms, &inode, &name) < 4) continue;
        const Kind kind = kindOf(perms, inode, name > 0 && (size_t)name < line.size() ? line.substr((size_t)name) : "",
                                 guardEnd == from, constants);
        if (!strncmp(perms, "---", 3)) guardEnd = to;
        if (kind == Kind::Other) continue;
        if (!out.empty() && out.back().kind == kind && out.back().to == from) out.back().to = to;
        else out.push_back({from, to, kind});
    }
    return out;
}

// "Name:   123 kB" of /proc/self/status, meminfo or smaps_rollup; -1 without it.
inline long kbOf(const std::string& text, const char* name) {
    const std::string key = std::string(name) + ":";
    for (size_t at = 0; (at = text.find(key, at)) != std::string::npos; at += key.size()) {
        if (at != 0 && text[at - 1] != '\n') continue;
        long kb = -1;
        return sscanf(text.c_str() + at + key.size(), "%ld", &kb) == 1 ? kb : -1;
    }
    return -1;
}

// ---- how much ----

// persist.gammaos.nano.raise.lock_mb: 0 off, above it the cap in MB, below it by itself: on where the system
// can put memory away (compressed, or in a swap file), with the cap for the device's RAM.
constexpr int kLockSetMb = 0;          // unset. -1 once compressed memory ships and the device check passed
constexpr int kLockMb = 24;
constexpr int kLockSmallMb = 16;       // on a 1 GB device
constexpr int kLockMostMb = 64;
inline int lockCapMb(int setMb, long memTotalKb, long swapTotalKb) {
    if (setMb >= 0) return setMb > kLockMostMb ? kLockMostMb : setMb;
    if (swapTotalKb <= 0) return 0;
    return memTotalKb > 0 && memTotalKb <= 1536 * 1024 ? kLockSmallMb : kLockMb;
}

// ---- the kernel ----

inline std::string readAll(const char* path) {
    std::string out;
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return out;
    char buf[8192];
    for (ssize_t n; (n = read(fd, buf, sizeof(buf))) > 0;) out.append(buf, (size_t)n);
    close(fd);
    return out;
}

struct Calls {   // the tests replace these. They return 0 or errno
    std::function<std::string()> maps = [] { return readAll("/proc/self/maps"); };
    std::function<long()> lockedKb = [] { return kbOf(readAll("/proc/self/smaps_rollup"), "Locked"); };
    std::function<long()> swapTotalKb = [] { return kbOf(readAll("/proc/meminfo"), "SwapTotal"); };
    std::function<int(uintptr_t, size_t)> lock = [](uintptr_t at, size_t n) {
#if defined(__NR_mlock2)
        constexpr unsigned kOnFault = 1;   // MLOCK_ONFAULT
        return syscall(__NR_mlock2, at, n, kOnFault) == 0 ? 0 : errno;
#else
        (void)at; (void)n;
        return ENOSYS;
#endif
    };
    std::function<int(uintptr_t, size_t)> unlock = [](uintptr_t at, size_t n) {
        return munlock((const void*)at, n) == 0 ? 0 : errno;
    };
    std::function<void()> unlockAll = [] { munlockall(); };
    std::function<int(uintptr_t, size_t)> pageOut = [](uintptr_t at, size_t n) {
        constexpr int kPageOut = 21;       // MADV_PAGEOUT
        return madvise((void*)at, n, kPageOut) == 0 ? 0 : errno;
    };
    std::function<int(uintptr_t, size_t)> ahead = [](uintptr_t at, size_t n) {
        return madvise((void*)at, n, MADV_WILLNEED) == 0 ? 0 : errno;
    };
    std::function<void(int)> rest = [](int ms) { usleep((useconds_t)ms * 1000); };
};

// ---- the start (CU-MENU-MEMORY-1) ----

// Has the files behind the ranges read into the page cache, where the kernel may drop them again: nothing is
// mapped or pinned. A first use then waits for no card. In pieces, as the kernel cuts one call to its
// read-ahead size.
inline void readAhead(const Calls& k, const std::vector<Range>& ranges) {
    constexpr size_t kPiece = 128 * 1024;
    for (const Range& r : ranges) {
        if (r.kind == Kind::Heap) continue;
        for (uintptr_t at = r.from; at < r.to; at += kPiece) k.ahead(at, r.to - at < kPiece ? r.to - at : kPiece);
    }
}

// The home's lock: its program, the GL driver and mapped fonts, each page from its first use on (mlock2), so
// that a frame never waits for one to come back from the card. Not the heap or the stacks: mlockall filled
// them to their full size (8 MB for each thread under glibc), and a locked heap gives nothing back. 0, or
// errno with nothing locked.
inline int lockProgram(const Calls& k = Calls()) {
    std::vector<Range> ranges = choose(k.maps(), /*constants=*/true);
    int why = ENOMEM;
    bool any = false;
    for (const Range& r : ranges) {
        if (r.kind == Kind::Heap) continue;
        const int err = k.lock(r.from, r.bytes());
        if (err == 0) any = true;
        else why = err;               // ENOMEM: a part of it is gone, or the limit is reached; the others may fit
    }
    readAhead(k, ranges);
    return any ? 0 : why;
}

// Freed heap back to the kernel (glibc: compat's bionic.h makes it malloc_trim). Not while the heap is
// locked: nothing can go then.
inline void giveBackFreed() { mallopt(M_PURGE_ALL, 0); }

// What a /proc/self/fdinfo text of a GPU's file says is in RAM, in KB, and whose it is (the same client may
// have several files open); -1 for another file or a driver that does not tell.
inline long gpuResidentKb(const std::string& fdinfo, unsigned long* client) {
    long kb = -1;
    *client = 0;
    for (size_t at = 0; at < fdinfo.size();) {
        const size_t eol = fdinfo.find('\n', at);
        const std::string line = fdinfo.substr(at, eol == std::string::npos ? eol : eol - at);
        at = eol == std::string::npos ? fdinfo.size() : eol + 1;
        unsigned long n = 0;
        char unit[8] = {};
        if (sscanf(line.c_str(), "drm-client-id: %lu", &n) == 1) *client = n;
        else if (sscanf(line.c_str(), "drm-resident-%*[^:]: %lu %7s", &n, unit) >= 1)
            kb = (kb < 0 ? 0 : kb) + (long)(!strcmp(unit, "MiB") ? n * 1024 : !strcmp(unit, "KiB") ? n : n / 1024);
    }
    return kb;
}

// ---- Keeper ----

class Keeper {
 public:
    static constexpr size_t kPieceBytes = 1 << 20;
    static constexpr int kRestMs = 4;         // after each piece: the game has the memory bus too

    explicit Keeper(Calls calls = Calls()) : k_(std::move(calls)) {}

    // Pages the menu's memory out and locks its ranges. stop: the menu is asked for; what is left of it is left,
    // and nothing is locked while the menu draws. False: the kernel refuses (why()), and nothing is locked.
    // Without swap the heap is neither paged out nor locked: it cannot leave the RAM anyway.
    bool prepare(const std::atomic<bool>& stop) {
        k_.unlockAll();                       // a locked page is not paged out
        const bool swap = k_.swapTotalKb() > 0;
        ranges_.clear();
        for (const Range& r : choose(k_.maps()))
            if (r.kind != Kind::Heap || swap) ranges_.push_back(r);
        for (const Range& r : ranges_)
            for (uintptr_t at = r.from; at < r.to && !stop; at += kPieceBytes) {
                const size_t n = r.to - at < kPieceBytes ? r.to - at : kPieceBytes;
                if (k_.pageOut(at, n) == 0) k_.rest(kRestMs);   // refused (an old kernel, a range gone): no rest
            }
        for (const Range& r : ranges_) {
            if (stop) {
                letGo();
                return true;
            }
            const int err = k_.lock(r.from, r.bytes());
            if (err == 0 || err == ENOMEM) {
                // ENOMEM: a part of the range was freed since, or the process may lock no more. The second
                // is the first range's, too.
                if (err == 0) any_ = true;
                continue;
            }
            why_ = err;
            letGo();
            return false;
        }
        if (any_) return true;
        why_ = ENOMEM;
        letGo();                              // a refused range can be locked in part
        return false;
    }

    // After the picture was drawn: what is locked now, in MB, or -1 when it was still over capMb without the
    // driver and the fonts, so that nothing is locked any more.
    long check(int capMb) {
        const long cap = capMb * 1024L;
        long kb = k_.lockedKb();
        for (const Kind kind : {Kind::Driver, Kind::Font}) {
            if (kb <= cap) break;
            for (const Range& r : ranges_)
                if (r.kind == kind) k_.unlock(r.from, r.bytes());
            kb = k_.lockedKb();
        }
        if (kb <= cap) return kb < 0 ? 0 : kb / 1024;
        letGo();
        return -1;
    }

    void letGo() {
        k_.unlockAll();
        any_ = false;
        ranges_.clear();
    }

    int why() const { return why_; }

 private:
    Calls k_;
    std::vector<Range> ranges_;
    bool any_ = false;
    int why_ = 0;
};

// Where the Keeper is, for the render thread (one step at a time, each on a thread of its own):
//   Idle -> Preparing -> Draw (the render thread draws the picture unseen) -> Checking -> Kept, or Off
class KeepSteps {
 public:
    enum class At { Idle, Preparing, Draw, Checking, Kept, Off };
    enum class Do { Nothing, Prepare, Draw, Check };

    // A park. What was locked stays so, and what a raise has touched since came to it: looked at again.
    void parked() {
        raised_ = true;
        if (at_ == At::Kept) at_ = At::Draw;
        drawn_ = at_ == At::Draw;
    }
    // ready: parked, the app settled, the menu's small set built and drawn. The answer is given once.
    Do next(bool ready) {
        if (!ready) return Do::Nothing;
        if (at_ == At::Idle) { at_ = At::Preparing; raised_ = false; return Do::Prepare; }
        if (at_ == At::Draw && !drawn_) { drawn_ = true; return Do::Draw; }
        if (at_ == At::Draw) { at_ = At::Checking; return Do::Check; }
        return Do::Nothing;
    }
    // A thread's answer, taken over by the render thread. A menu asked for meanwhile left the preparing half
    // done: from the start again.
    void prepared(bool ok, bool stopped) {
        if (at_ == At::Preparing) at_ = !ok ? At::Off : stopped ? At::Idle : At::Draw;
        drawn_ = false;
    }
    // ok: it fits. Too much of it with a menu opened since the preparing is what was looked at in that menu
    // (Settings, a long list, the home): once more from the start. Without one the picture itself is too big.
    void checked(bool ok) { if (at_ == At::Checking) at_ = ok ? At::Kept : raised_ ? At::Idle : At::Off; }
    At at() const { return at_; }

 private:
    At at_ = At::Idle;
    bool drawn_ = false;
    bool raised_ = false;   // a menu was up since the preparing began
};

// ---- Press ----

class Press {
 public:
    static constexpr int kEveryMs = 5000;
    static constexpr long kSwapKb = 2048;     // less than this out of RAM is not worth a look

    // The button went down. parked: the menu is closed, over an app. swapKb: what of this process is out of RAM.
    bool begin(long long nowMs, bool parked, long swapKb) {
        clean_ = false;
        if (!parked || swapKb < kSwapKb || (last_ >= 0 && nowMs - last_ < kEveryMs)) return false;
        last_ = nowMs;
        return true;
    }
    // Whether to go on. down: the button is down. clean: it is held on its own. One that was, and is not while
    // it is still down, is the press of another hotkey. One let go is the menu's: on, it is needed now.
    bool goOn(bool down, bool clean) {
        if (clean) clean_ = true;
        return !(down && clean_ && !clean);
    }

 private:
    long long last_ = -1;
    bool clean_ = false;
};

// Reads one byte of every page from `from` to `to` through the kernel, so a range freed meanwhile is an error
// and no crash. False: the kernel has no such call.
inline bool touchPages(uintptr_t from, uintptr_t to, size_t page) {
    constexpr size_t kPages = 64;
    char into[kPages];
    iovec local{into, sizeof(into)};
    while (from < to) {
        iovec pages[kPages];
        size_t n = 0;
        for (; n < kPages && from < to; from += page) pages[n++] = {(void*)from, 1};
        local.iov_len = n;
#if defined(__NR_process_vm_readv)
        if (syscall(__NR_process_vm_readv, getpid(), &local, 1UL, pages, (unsigned long)n, 0UL) < 0 &&
            (errno == ENOSYS || errno == EPERM))
            return false;
#else
        return false;
#endif
    }
    return true;
}

// Thread `of` threads' number `mine`: its share of the ranges, in pieces, for as long as goOn says. The menu's
// own code and the heap first, as choose() has them in the order of their addresses otherwise.
inline void touch(const std::vector<Range>& ranges, int mine, int of, const std::function<bool()>& goOn) {
    const size_t page = (size_t)sysconf(_SC_PAGESIZE);
    const size_t piece = 64 * page;
    int at = 0;
    for (const bool first : {true, false})
        for (const Range& r : ranges) {
            if ((r.kind == Kind::Code || r.kind == Kind::Heap) != first) continue;
            for (uintptr_t p = r.from; p < r.to; p += piece) {
                if (at++ % of != mine) continue;
                if (!goOn()) return;
                if (!touchPages(p, r.to - p < piece ? r.to : p + piece, page)) return;
            }
        }
}

}  // namespace menumemory
}  // namespace android
