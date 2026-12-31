// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "swap/SwapStack.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <sstream>

#include "NanoSwapPlan.h"

namespace thimsy {
namespace swap {
namespace {

namespace plan = android::swapplan;

constexpr int64_t kSector = 512;
constexpr int64_t kBusyWaitMs = 2000;   // how long something may still be held after it was let go
const std::string kZram = "/sys/block/zram0/";

// The numbers of one line ("mm_stat").
std::vector<int64_t> numbers(const std::string& text) {
    std::vector<int64_t> out;
    std::istringstream in(text);
    int64_t v = 0;
    while (in >> v) out.push_back(v);
    return out;
}

int64_t fieldOf(const std::string& meminfo, const std::string& name) {
    std::istringstream in(meminfo);
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, name.size() + 1, name + ":") == 0) {
            return strtoll(line.c_str() + name.size() + 1, nullptr, 10) * 1024;
        }
    }
    return -1;
}

std::string trimmed(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ')) s.pop_back();
    return s;
}

// The CPU has the AES instructions: arm64's "Features : ... aes ...", x86's "flags".
bool cpuHasAes(const std::string& cpuinfo) {
    std::istringstream in(cpuinfo);
    std::string line;
    while (std::getline(in, line)) {
        if (line.compare(0, 8, "Features") != 0 && line.compare(0, 5, "flags") != 0) continue;
        std::istringstream words(line);
        std::string w;
        while (words >> w) {
            if (w == "aes") return true;
        }
    }
    return false;
}

struct Cipher {
    const char* name;
    size_t keyBytes;
};
constexpr Cipher kAes = {"aes-xts-plain64", 64};
constexpr Cipher kAdiantum = {"xchacha12,aes-adiantum-plain64", 32};

std::string mb(int64_t bytes) { return std::to_string(bytes / plan::kMiB) + " MB"; }

}  // namespace

bool SwapStack::fail(const std::string& what, int e) {
    why_ = e == 0 ? what : what + ": " + strerror(e);
    return false;
}

std::string SwapStack::result(bool ok) const {
    std::string s = ok ? "ok" : "error";
    s += " state=" + std::string(!now_.on ? "off" : now_.file > 0 ? "card" : "memory");
    s += " backing=" + std::to_string(now_.backing ? 1 : 0);
    s += " size=" + std::to_string(now_.area);
    s += " file=" + std::to_string(now_.file);
    s += " used=" + std::to_string(now_.usedBlocks * plan::kPage);
    s += " stored=" + std::to_string(now_.stored);
    s += " mem=" + std::to_string(now_.mem);
    s += " wrote=" + std::to_string(wrote_);
    const std::string& text = ok ? note_ : why_;
    if (!text.empty()) s += " why=" + text;
    return s;
}

// ---- How things stand ----

void SwapStack::readNote() {
    std::string text;
    now_.peakBlocks = -1;
    if (sys_.readNote(&text) != 0) return;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        if (key == "peak") now_.peakBlocks = strtoll(value.c_str(), nullptr, 10);
        if (key == "drive") now_.drive = value;
        if (key == "gave_back") now_.gaveBack = value == "1";
    }
}

bool SwapStack::writeNote() {
    const int e = sys_.writeNote("drive=" + now_.drive + "\npeak=" + std::to_string(now_.peakBlocks) +
                                 "\ngave_back=" + (now_.gaveBack ? "1" : "0") + "\n");
    return e == 0 || fail("the note in /run", e);
}

int64_t SwapStack::freeMemory() {
    std::string text;
    return sys_.read("/proc/meminfo", &text) == 0 ? fieldOf(text, "MemAvailable") : -1;
}

bool SwapStack::readStats() {
    std::string text;
    int e = sys_.read(kZram + "mm_stat", &text);
    if (e != 0) return fail("mm_stat", e);
    const std::vector<int64_t> mm = numbers(text);
    now_.stored = mm.size() > 2 ? mm[0] : 0;
    now_.mem = mm.size() > 2 ? mm[2] : 0;
    now_.usedBlocks = now_.wroteBlocks = 0;
    if (!now_.backing) return true;
    e = sys_.read(kZram + "bd_stat", &text);
    if (e != 0) return fail("bd_stat", e);
    const std::vector<int64_t> bd = numbers(text);
    if (bd.size() < 3) return fail("bd_stat reads \"" + trimmed(text) + "\"", 0);
    now_.usedBlocks = bd[0];
    now_.wroteBlocks = bd[2];
    return true;
}

bool SwapStack::look() {
    now_ = Status();
    readNote();
    std::string text;
    if (sys_.read("/proc/swaps", &text) == 0) {
        now_.on = text.find("/dev/zram0 ") != std::string::npos || text.find("/dev/zram0\t") != std::string::npos ||
                  text.find("/dev/block/zram0") != std::string::npos;
    }
    if (sys_.read(kZram + "disksize", &text) == 0) now_.area = strtoll(text.c_str(), nullptr, 10);
    if (sys_.read(kZram + "backing_dev", &text) == 0) now_.backing = trimmed(text) != "none" && !trimmed(text).empty();
    DmInfo room;
    if (sys_.dmInfo(kRoomName, &room) == 0 && !room.table.empty() && room.table[0].type == "linear") {
        now_.file = static_cast<int64_t>(room.table[0].length) * kSector;
        const size_t colon = room.table[0].params.find(':');
        if (colon != std::string::npos) {
            now_.loop = static_cast<unsigned>(strtoul(room.table[0].params.c_str() + colon + 1, nullptr, 10));
        }
    }
    if (now_.area > 0 && !readStats()) return false;
    const int64_t fileBlocks = now_.file / plan::kPage;
    // Without the note, any block of the file may be in use.
    if (now_.peakBlocks < 0 || now_.peakBlocks > fileBlocks) now_.peakBlocks = fileBlocks;
    if (now_.usedBlocks == 0) now_.peakBlocks = 0;
    return true;
}

// The room's live table is the truth: a waiting one goes, and the file is as long as the room says.
bool SwapStack::mend() {
    DmInfo room;
    if (sys_.dmInfo(kRoomName, &room) == 0 && room.loaded) {
        const int e = sys_.dmClear(kRoomName);
        if (e != 0) return fail("the room's waiting table", e);
    }
    if (now_.drive.empty()) return true;
    if (!openDrive()) {
        // The drive is gone. With a file in use nothing can be done about it here.
        note_ = why_;
        why_.clear();
        return true;
    }
    int64_t size = 0;
    const int e = sys_.fileSize(&size);
    if (e == ENOENT) return now_.file == 0 || fail("the swap file is gone while it is in use", 0);
    if (e != 0) return fail("the swap file", e);
    if (now_.file == 0) {
        const int gone = sys_.removeFile();
        return gone == 0 || fail("a swap file that was left", gone);
    }
    if (size > now_.file) {
        int cut = sys_.openFile();
        if (cut == 0) cut = sys_.cut(now_.file);
        if (cut == 0) cut = sys_.loopFit(now_.loop);
        if (cut != 0) return fail("cutting the swap file", cut);
    }
    return true;
}

bool SwapStack::openDrive() {
    if (driveOpen_) return true;
    if (now_.drive.empty()) return fail("no games drive", 0);
    const int e = sys_.openDrive(now_.drive);
    if (e == EMEDIUMTYPE) return fail("the games drive is not exFAT", 0);
    if (e != 0) return fail(now_.drive, e);
    driveOpen_ = true;
    return true;
}

// ---- Making and taking away the area ----

int SwapStack::patient(int (SwapStack::*call)()) {
    const int64_t until = sys_.nowMs() + kBusyWaitMs;
    for (;;) {
        const int e = (this->*call)();
        if (e != EBUSY || sys_.nowMs() >= until) return e;
        sys_.sleepMs(20);
    }
}

int SwapStack::resetZram() { return sys_.write(kZram + "reset", "1"); }
int SwapStack::removeCrypt() {
    const int e = sys_.dmRemove(kCryptName);
    return e == ENXIO ? 0 : e;
}
int SwapStack::removeRoom() {
    const int e = sys_.dmRemove(kRoomName);
    return e == ENXIO ? 0 : e;
}

bool SwapStack::tearDownDevices() {
    int e = patient(&SwapStack::removeCrypt);
    if (e != 0) return fail("removing the encryption", e);
    e = patient(&SwapStack::removeRoom);
    if (e != 0) return fail("removing the room", e);
    return true;
}

bool SwapStack::deleteFile() {
    if (now_.drive.empty() || !openDrive()) return true;
    const int e = sys_.removeFile();
    return e == 0 || e == ENOENT || fail("deleting the swap file", e);
}

bool SwapStack::tearDown() {
    const int e = patient(&SwapStack::resetZram);
    if (e != 0 && e != ENOENT) return fail("resetting zram", e);
    const unsigned loop = now_.loop;
    const bool hadFile = now_.file > 0;
    if (!tearDownDevices()) return false;
    if (hadFile) {
        const int64_t until = sys_.nowMs() + kBusyWaitMs;
        while (sys_.loopBound(loop)) {
            if (sys_.nowMs() >= until) return fail("/dev/loop" + std::to_string(loop) + " still holds the swap file", 0);
            sys_.sleepMs(20);
        }
    }
    now_.on = now_.backing = false;
    now_.area = now_.file = now_.usedBlocks = now_.peakBlocks = now_.stored = now_.mem = 0;
    now_.gaveBack = false;
    return deleteFile() && writeNote();
}

// The two devices under zram, the room all errors. False: no card, and the reason in note_.
bool SwapStack::buildBacking(int64_t area) {
    std::string text;
    if (sys_.read(kZram + "backing_dev", &text) != 0) {
        note_ = "this kernel cannot write compressed memory to a card";
        return false;
    }
    if (sys_.read("/proc/cpuinfo", &text) != 0) text.clear();
    const Cipher cipher = cpuHasAes(text) ? kAes : kAdiantum;
    const uint64_t sectors = static_cast<uint64_t>(area / kSector);
    const std::string key = std::string(kCryptName) + ":pages";
    std::string what = "the room";
    int e = sys_.dmCreate(kRoomName);
    if (e == 0) e = sys_.dmLoad(kRoomName, {{0, sectors, "error", ""}});
    if (e == 0) e = sys_.dmSwitch(kRoomName);
    DmInfo room;
    if (e == 0) e = sys_.dmInfo(kRoomName, &room);
    if (e == 0) {
        what = "the key";
        e = sys_.makeKey(key, cipher.keyBytes);
    }
    if (e == 0) {
        what = std::string("the encryption (") + cipher.name + ")";
        e = sys_.dmCreate(kCryptName);
        // The key's name, never the key: a table can be read back.
        if (e == 0) {
            e = sys_.dmLoad(kCryptName,
                            {{0, sectors, "crypt",
                              std::string(cipher.name) + " :" + std::to_string(cipher.keyBytes) + ":logon:" + key +
                                  " 0 " + std::to_string(room.major) + ":" + std::to_string(room.minor) +
                                  " 0 2 sector_size:4096 iv_large_sectors"}});
        }
        if (e == 0) e = sys_.dmSwitch(kCryptName);
        sys_.dropKey();
    }
    DmInfo crypt;
    if (e == 0) e = sys_.dmInfo(kCryptName, &crypt);
    if (e == 0) {
        what = "zram's backing device";
        e = sys_.write(kZram + "backing_dev", "/dev/dm-" + std::to_string(crypt.minor));
    }
    if (e == 0) {
        what = "zram's write limit";
        e = sys_.write(kZram + "writeback_limit_enable", "1");
        if (e == 0) e = sys_.write(kZram + "writeback_limit", "0");
    }
    if (e == 0) return true;
    note_ = what + ": " + strerror(e);
    return false;
}

bool SwapStack::build() {
    std::string text;
    int e = sys_.read("/proc/meminfo", &text);
    const int64_t area = e == 0 ? plan::areaBytes(fieldOf(text, "MemTotal")) : 0;
    if (area <= 0) return fail("the size of the memory", e);
    if (sys_.read(kZram + "disksize", &text) != 0) return fail("this system has no compressed memory (zram)", 0);

    auto algorithm = [this] {
        // Fast rather than small. A kernel without it keeps its own choice.
        sys_.write(kZram + "comp_algorithm", "lz4");
        // A page goes to the card as it is held, so none is unpacked and packed for it (7.0 and later).
        sys_.write(kZram + "compressed_writeback", "1");
    };
    algorithm();
    const bool backing = buildBacking(area);
    if (!backing) {
        // Compressed memory alone, from a clean zram: never a card without the encryption.
        e = patient(&SwapStack::resetZram);
        if (e != 0) return fail("resetting zram", e);
        if (!tearDownDevices()) return false;
        algorithm();
    }
    e = sys_.write(kZram + "disksize", std::to_string(area));
    if (e != 0) return fail("zram's size", e);
    e = sys_.swapHeader(area);
    if (e != 0) return fail("the swap area's header", e);
    e = sys_.swapOn();
    if (e != 0) return fail("swapon", e);
    // Only swapon reads the header. Left there it would go to the card one day and keep the file alive.
    e = sys_.dropHeader();
    if (e != 0 && note_.empty()) note_ = std::string("the header stays in the area: ") + strerror(e);
    // One page at a time: a compressed page is no quicker to fetch with its neighbours.
    sys_.write("/proc/sys/vm/page-cluster", "0");
    now_.on = true;
    now_.backing = backing;
    now_.area = area;
    now_.file = now_.usedBlocks = now_.peakBlocks = 0;
    now_.gaveBack = false;
    return writeNote() && readStats();
}

bool SwapStack::start() {
    if (!look()) return false;
    if (now_.on) return mend();
    // Nothing, or a start that was cut short.
    DmInfo any;
    if (now_.area > 0 || now_.backing || sys_.dmInfo(kCryptName, &any) == 0 || sys_.dmInfo(kRoomName, &any) == 0) {
        if (!tearDown()) return false;
    }
    return build();
}

bool SwapStack::status() { return look(); }

bool SwapStack::place(const std::string& drive) {
    if (!look()) return false;
    if (!now_.on) return fail("the swap area is not in use", 0);
    if (now_.file > 0) {
        if (drive == now_.drive) return mend();
        return fail("the file is on " + now_.drive, 0);
    }
    now_.drive = drive;
    if (!openDrive()) {
        now_.drive.clear();
        return false;
    }
    int e = sys_.makeFolder();
    if (e != 0) return fail(drive + "/" + kFolder, e);
    e = sys_.removeFile();   // one a power cut left
    if (e != 0 && e != ENOENT) return fail("a swap file that was left", e);
    e = sys_.cover(drive);
    if (e != 0) return fail("covering " + drive + "/" + kFolder, e);
    return writeNote();
}

// ---- The file's size ----

bool SwapStack::setRoom(int64_t file, unsigned loop) {
    const uint64_t all = static_cast<uint64_t>(now_.area / kSector), part = static_cast<uint64_t>(file / kSector);
    std::vector<DmTarget> table;
    if (part > 0) table.push_back({0, part, "linear", "7:" + std::to_string(loop) + " 0"});
    if (part < all) table.push_back({part, all - part, "error", ""});
    int e = sys_.dmLoad(kRoomName, table);
    if (e != 0) return fail("the room's table", e);
    // A signal can cut the pause short; the old table then stays in use.
    for (int i = 0; i < 5; ++i) {
        e = sys_.dmSwitch(kRoomName);
        if (e != EINTR) break;
    }
    if (e != 0) {
        sys_.dmClear(kRoomName);
        return fail("changing the room", e);
    }
    now_.file = file;
    now_.loop = loop;
    return true;
}

// The room last: the file, then the loop device, then the table, so nothing is ever sent past an end.
bool SwapStack::grow(int64_t file) {
    if (!openDrive()) return false;
    const int64_t was = now_.file;
    unsigned loop = now_.loop;
    int e = 0;
    std::string what;
    if (was == 0) {
        std::string who;
        if (!sys_.covered(&who)) return fail("the folder can be reached: " + who, 0);
        what = "the swap file";
        e = sys_.makeFile();
    } else {
        what = "opening the swap file";
        e = sys_.openFile();
    }
    if (e == 0) {
        what = "room for " + mb(file) + " on the games drive";
        e = sys_.reserve(file);
    }
    if (e == 0) {
        what = "the loop device";
        e = was == 0 ? sys_.loopAttach(&loop) : sys_.loopFit(loop);
    }
    // exFAT may cut a file back to what was written when another user of it closes it.
    int64_t size = 0;
    if (e == 0) e = sys_.fileSize(&size);
    if (e == 0 && size < file) e = EIO;
    bool ok = e == 0 || fail(what, e);
    if (ok) ok = setRoom(file, loop);
    sys_.loopLetGo();
    if (ok) return true;
    if (was == 0) {
        sys_.removeFile();
    } else if (sys_.cut(was) == 0) {
        sys_.loopFit(loop);
    }
    return false;
}

// The room first: from then on nothing goes past the new end, and the file can be cut.
bool SwapStack::shrink(int64_t file) {
    if (file >= now_.file) return true;
    const unsigned loop = now_.loop;
    if (!openDrive() || !setRoom(file, loop)) return false;
    if (file == 0) {
        const int64_t until = sys_.nowMs() + kBusyWaitMs;
        while (sys_.loopBound(loop)) {
            if (sys_.nowMs() >= until) return fail("/dev/loop" + std::to_string(loop) + " still holds the swap file", 0);
            sys_.sleepMs(20);
        }
        const int e = sys_.removeFile();
        return e == 0 || e == ENOENT || fail("deleting the swap file", e);
    }
    int e = sys_.openFile();
    if (e == 0) e = sys_.cut(file);
    if (e == 0) e = sys_.loopFit(loop);
    return e == 0 || fail("cutting the swap file", e);
}

bool SwapStack::trim(bool driveShort) {
    if (!look() || !mend()) return false;
    if (now_.file == 0) return true;
    const int64_t file = plan::trimmedBytes(now_.usedBlocks, now_.peakBlocks, now_.file);
    if (driveShort && file < now_.file) now_.gaveBack = true;
    if (!shrink(file)) return false;
    now_.peakBlocks = std::min(now_.peakBlocks, now_.file / plan::kPage);
    return writeNote();
}

// ---- Old pages to the card ----

// Room for `blocks` more. False with an empty why(): the drive has no more to give.
bool SwapStack::makeRoomFor(int64_t blocks) {
    if (plan::stepFits(now_.usedBlocks, blocks, now_.file, now_.area)) return true;
    Space s;
    if (!openDrive()) return false;
    const int e = sys_.space(&s);
    if (e != 0) return fail("the free space", e);
    const int64_t next = plan::nextFileBytes(now_.file, now_.area, s.free, s.total, now_.gaveBack);
    why_.clear();
    if (next <= now_.file || !plan::stepFits(now_.usedBlocks, blocks, next, now_.area)) return false;
    if (!grow(next)) return false;
    now_.gaveBack = false;
    return true;
}

SwapStack::Step SwapStack::writeStep(const std::string& what, int64_t blocks, int64_t* wrote) {
    *wrote = 0;
    const int64_t before = now_.wroteBlocks;
    // Noted before a block can be taken.
    now_.peakBlocks = plan::peakAfter(now_.peakBlocks, now_.usedBlocks, blocks, now_.file);
    if (!writeNote()) return Step::Failed;
    int e = sys_.write(kZram + "writeback_limit", std::to_string(blocks));
    if (e != 0) {
        fail("the write limit", e);
        return Step::Failed;
    }
    // EIO is also what it says when the limit ended the step, so the count tells what happened.
    const int said = sys_.write(kZram + "writeback", what);
    sys_.write(kZram + "writeback_limit", "0");
    if (!readStats()) return Step::Failed;
    *wrote = now_.wroteBlocks - before;
    wrote_ += *wrote * plan::kPage;
    if (*wrote > 0) return Step::Wrote;
    if (said == 0) return Step::Nothing;
    fail("writing to the card", said);
    return said == EINVAL ? Step::Unknown : Step::Failed;
}

bool SwapStack::writeOld(const WriteOrder& order) {
    if (!look()) return false;
    if (!now_.on || !now_.backing) return fail("there is nothing to write to a card with", 0);
    if (!mend()) return false;
    if (now_.drive.empty()) return fail("no games drive", 0);

    const int64_t began = sys_.nowMs();
    size_t age = 0;             // the next of kAges to mark
    bool marked = false;        // pages of an age are marked and not all written yet
    bool byAge = true;          // the kernel knows ages at all
    bool windows = true;        // it takes a range of pages (6.16 and later)
    int64_t window = 0;         // the next page to look at, for any age
    int64_t sinceWrote = 0;     // pages looked at since one was written
    for (;;) {
        const int64_t avail = freeMemory();
        if (avail < 0) return fail("the free memory", 0);
        const int level = std::max(1, plan::levelOf(avail, now_.area));
        if (plan::enough(avail, now_.area)) return true;
        if (sys_.stopped()) return true;
        if (sys_.nowMs() - began >= order.maxMs) return true;
        if (!plan::worthWriting(level, now_.mem, now_.area)) {
            note_ = "little is held compressed";
            return true;
        }
        const int64_t left = (level >= 3 ? order.urgent : order.budget) - wrote_;
        const int64_t blocks = std::min(plan::kStepPages, left / plan::kPage);
        if (blocks <= 0) {
            note_ = "enough was written for this hour";
            return true;
        }
        Space space;
        if (!openDrive()) return false;
        int e = sys_.space(&space);
        if (e != 0) return fail("the free space", e);
        if (plan::driveShort(space.free, space.total)) {
            note_ = "the games drive is nearly full";
            return true;
        }

        // Which pages: those of the oldest age that has any left, then, when it is pressing, any.
        std::string what;
        if (!marked && age < plan::agesFor(level) && byAge) {
            const int64_t asked = age < order.ages.size() ? order.ages[age] : 0;
            if (asked <= 0) {
                ++age;
                continue;
            }
            e = sys_.write(kZram + "idle", std::to_string(asked));
            if (e == EINVAL) {
                byAge = false;   // a kernel that keeps no times
                continue;
            }
            if (e != 0) return fail("marking old pages", e);
            marked = true;
        }
        if (!marked && !byAge && age == 0) {
            // Mark them all; whatever is used meanwhile loses its mark.
            e = sys_.write(kZram + "idle", "all");
            if (e != 0) return fail("marking pages", e);
            sys_.sleepMs(level >= 3 ? 3000 : level == 2 ? 10000 : 30000);
            marked = true;
        }
        if (marked) {
            what = "idle";
        } else if (level >= 3 && windows && sinceWrote < now_.area / plan::kPage) {
            const int64_t pages = now_.area / plan::kPage;
            if (window >= pages) window = 0;
            what = "page_indexes=" + std::to_string(window) + "-" +
                   std::to_string(std::min(window + plan::kWindowPages, pages) - 1);
        } else {
            note_ = "no page is old enough";
            return true;
        }

        // The file does not grow for nothing: with a limit of 0 the kernel says EIO when there is a page to
        // write, and nothing when there is none.
        const bool fits = plan::stepFits(now_.usedBlocks, blocks, now_.file, now_.area);
        const int asked = fits ? EIO : sys_.write(kZram + "writeback", what);
        if (asked == EINVAL && !marked) {
            windows = false;   // before 6.16
            continue;
        }
        const bool some = asked != 0;
        if (some && !makeRoomFor(blocks)) {
            if (!why_.empty()) return false;
            note_ = "the games drive has no more to give";
            return true;
        }
        const int64_t t = sys_.nowMs();
        int64_t wrote = 0;
        const Step step = some ? writeStep(what, blocks, &wrote) : Step::Nothing;
        if (step == Step::Unknown && !marked) {
            why_.clear();
            windows = false;
            continue;
        }
        if (step == Step::Failed || step == Step::Unknown) return false;
        if (marked) {
            if (wrote < blocks) {   // all of this age
                marked = false;
                ++age;
            }
        } else if (wrote < blocks) {
            window += plan::kWindowPages;
            sinceWrote = wrote > 0 ? 0 : sinceWrote + plan::kWindowPages;
        }
        if (step == Step::Wrote) {
            // In small parts, so a signal is not kept waiting.
            int64_t rest = plan::pauseMs(level, sys_.nowMs() - t);
            while (rest > 0 && !sys_.stopped()) {
                sys_.sleepMs(std::min<int64_t>(rest, 200));
                rest -= 200;
            }
        }
    }
}

// ---- Bringing everything back ----

bool SwapStack::swapOff() {
    // It is the one to go when the memory does not suffice; the kernel then keeps the area in use.
    sys_.write("/proc/self/oom_score_adj", "1000");
    const int e = sys_.swapOff();
    sys_.write("/proc/self/oom_score_adj", "-1000");
    if (e != 0 && e != EINVAL) return fail("swapoff", e);   // EINVAL: not in use
    now_.on = false;
    return true;
}

bool SwapStack::fold() {
    if (!look() || !mend()) return false;
    if (now_.on && !swapOff()) return false;
    return tearDown() && build();
}

bool SwapStack::release() {
    if (!look() || !mend()) return false;
    if (now_.file > 0) {
        if (now_.usedBlocks == 0) {
            if (!shrink(0)) return false;
            now_.peakBlocks = 0;
        } else if (!swapOff() || !tearDown() || !build()) {
            return false;
        }
    }
    if (now_.drive.empty()) return true;
    int e = sys_.uncover(now_.drive);
    if (e != 0) return fail("taking off the cover", e);
    if (openDrive()) {
        e = sys_.removeFolder();
        if (e != 0 && e != ENOENT && e != ENOTEMPTY && e != EEXIST) note_ = std::string("the folder stays: ") + strerror(e);
    }
    now_.drive.clear();
    driveOpen_ = false;
    return writeNote();
}

// From the room's live table, never from the note: errors alone, and no other table waiting (it would hold
// the loop device). No room at all counts only when zram says that it has nothing behind it. Whatever cannot
// be read, or reads otherwise, is a no.
bool SwapStack::onlyInMemory() {
    if (now_.file > 0 || now_.usedBlocks > 0) return false;
    DmInfo room;
    const int e = sys_.dmInfo(kRoomName, &room);
    if (e == ENXIO) {
        std::string text;
        return sys_.read(kZram + "backing_dev", &text) == 0 && trimmed(text) == "none";
    }
    if (e != 0 || room.loaded || room.table.empty()) return false;
    return std::all_of(room.table.begin(), room.table.end(), [](const DmTarget& t) { return t.type == "error"; });
}

bool SwapStack::off() {
    if (!look()) return false;
    if (onlyInMemory()) {
        // swapoff, zram's reset and the two devices took 0.3 to 0.4 s of each shutdown (CU-SHUTDOWN-10), for
        // memory that the reset empties.
        if (!deleteFile()) return false;   // one that was left
    } else {
        if (now_.on && !swapOff()) return false;
        if (!tearDown()) return false;
    }
    if (now_.drive.empty()) return true;
    int e = sys_.uncover(now_.drive);
    if (e != 0) return fail("taking off the cover", e);
    if (openDrive()) {
        e = sys_.removeFolder();
        if (e != 0 && e != ENOENT && e != ENOTEMPTY && e != EEXIST) return fail("deleting the folder", e);
    }
    now_.drive.clear();
    return writeNote();
}

}  // namespace swap
}  // namespace thimsy
