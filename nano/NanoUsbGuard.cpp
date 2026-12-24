// GammaOS Nano: the USB link to a computer, kept steady under a file transfer.
//
// Copies to the Cube over File Transfer (MTP) failed partway through. Three things in Nano could
// end one, and these helpers stop each:
//
// - The Cube went to sleep. Nobody touches the Cube during a long copy, so the screen timeout fired,
//   the CPU dropped to the powersave governor and PowerManager suspended the SoC. Activity says when
//   a computer is moving files, from MTP's own threads' byte counts (MtpCount: the same process
//   runs other work, whose traffic must not count). While it is, the screen timeout
//   waits, the clocks stay up and Nano holds a wakelock (NanoMenuMtp.cpp). It ends 20 s after the
//   last transfer, so a cable left in can still sleep.
// - Nano reset the gadget. A single sample of the charger's online flag at 0 read as an unplug, and
//   the next sample at 1 set File Transfer up again ("none", then "mtp"), which drops the computer.
//   Cable debounces the flag: an unplug must last 2 s with no computer on the link (or 10 s in any
//   case), a plug-in 1 s. Watchdog wants two checks in a row before it sets MTP up again, and never
//   does it for a missing link while files are moving.
// - The USB-C monitor fix (NanoTypec.cpp) is guarded on its own side.
//
// Only a copy to the Cube is watched for a stall. Linux's session owns its gadget: there Nano uses
// only MtpCount, Activity and Writing, on the session's responder (NanoMenu::mtpResponderLook).
//
// Build 43 found more on the Cube (new_bugs_2026-11-29.md, device evidence 2 and 4):
//
// - A copy to the card stopped halfway, with the link still up, and never went on. The MTP host's
//   MtpServer thread waited for the computer, the file stayed open at the same size, and the Cube
//   was gone from the computer until a replug. Setting the functions again ("none", then "mtp")
//   brought it back. Stall finds that state from /proc only, and Nano then sets them again once.
// - Nano's ROM scan read the card every 30 s during the copy. Writing says when a computer writes,
//   and the scans wait.
// - Docked, the Cube is the USB host and has no gadget. Nano set MTP up anyway, which failed and
//   kept adbd and the USB helper busy. DeviceRole lets it set functions only on a steady device port.
// - Asleep, the Cube stayed dark when a monitor or dock was plugged in. docked, DockWake and
//   dockWakeInput wake it for a connection, and for a controller while docked; under an app,
//   dockPadWake lets gammapad wake it on a controller's button.
//
// Test 43 found that adbd still opened its USB function every second while docked, and init set
// the whole gadget up again each time (build 44, item usbhostloop). AdbUsbPause makes adbd's USB side
// wait while the port has no gadget; adb over the network runs on.
//
// Test 43 found that all of this watched the wrong process (build 44, item mtpproc). It looked for
// MTP in the MediaProvider module, but on the Cube MTP runs in android.process.media (the MTP app's
// process), so a copy never kept the Cube awake. pickMtpHost finds the process that has the MTP
// function's endpoints open, and storageLookPath keeps the stall's file checks below FUSE, which
// that process's /storage is not.

#include "NanoUsbGuard.h"

#include <errno.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace android {
namespace usbguard {

void Cable::reset(bool on, int64_t nowMs) {
    on_ = on;
    pending_ = false;
    pendingMs_ = 0;
    lastMs_ = nowMs;
}

bool Cable::update(bool raw, bool hostLink, int64_t nowMs) {
    // Samples far apart (the tick was not run: a mode being applied, a parked loop) or a clock that
    // went back: what was seen before says nothing about the time between.
    const bool gap = lastMs_ != 0 && (nowMs - lastMs_ > kGapMs || nowMs < lastMs_);
    lastMs_ = nowMs;
    if (raw == on_) {
        pending_ = false;
        return on_;
    }
    if (!pending_ || gap) {
        pending_ = true;
        pendingMs_ = aloneMs_ = nowMs;
    }
    // The computer counts as gone once the link has been without it for kUnplugMs too: one look that
    // finds the link down (the computer setting it up again) while the flag is down is no unplug.
    if (hostLink) aloneMs_ = nowMs;
    const int64_t held = nowMs - pendingMs_;
    const bool edge = raw ? held >= kPlugMs : nowMs - aloneMs_ >= kUnplugMs || held >= kUnplugMaxMs;
    if (edge) {
        on_ = raw;
        pending_ = false;
    }
    return on_;
}

Watch Watchdog::check(bool hostAlive, bool linked, bool active) {
    if (!hostAlive) {
        unlinked_ = 0;
        if (++missing_ < kMissChecks) return Watch::Wait;
        missing_ = 0;
        return Watch::Apply;
    }
    missing_ = 0;
    if (!linked && !active) {
        if (++unlinked_ < kMissChecks) return Watch::Wait;
        unlinked_ = 0;
        return Watch::Apply;
    }
    unlinked_ = 0;
    return Watch::Ok;
}

bool isMtpEndpoint(const char* link) {
    if (!link) return false;
    if (strcmp(link, "/dev/mtp_usb") == 0) return true;
    static const char kFfs[] = "/dev/usb-ffs/mtp/ep";
    const size_t n = sizeof(kFfs) - 1;
    if (strncmp(link, kFfs, n) != 0) return false;
    const char* num = link + n;
    if (*num < '0' || *num > '9') return false;
    char* end = nullptr;
    const long ep = strtol(num, &end, 10);
    return end && *end == 0 && ep >= 1;   // ep0 is the control endpoint, which system_server holds too
}

int pickMtpHost(const std::vector<HostCandidate>& candidates) {
    int best = 0, bestRank = 0;
    for (const HostCandidate& c : candidates) {
        if (c.pid <= 0) continue;
        const int named = c.name == kMtpAppProcess ? 2 : c.name == kMediaModuleProcess ? 1 : 0;
        const int rank = (c.endpoints ? 4 : 0) + named;   // a process of no known name counts only with the endpoints
        if (rank > bestRank) {
            best = c.pid;
            bestRank = rank;
        }
    }
    return best;
}

bool watchSearchDue(bool same, bool byEndpoints, int64_t sinceSearchMs) {
    return !same || sinceSearchMs < 0 || sinceSearchMs >= (byEndpoints ? kHostScanMs : kHostFindMs);
}

int64_t applyRetryMs(int fails) {
    int64_t ms = 5000;
    for (int i = 1; i < fails && ms < 300000; i++) ms *= 2;
    return ms < 300000 ? ms : 300000;
}

bool HostSearch::due(bool known, bool byEndpoints, int64_t nowMs) const {
    if (known && byEndpoints) return false;
    return findMs_ == 0 || nowMs < findMs_ || nowMs - findMs_ >= kHostFindMs;
}

bool HostSearch::scanDue(int64_t nowMs) const {
    return scanMs_ == 0 || nowMs < scanMs_ || nowMs - scanMs_ >= kHostScanMs;
}

void HostSearch::looked(bool scanned, int64_t nowMs) {
    findMs_ = nowMs;
    if (scanned) scanMs_ = nowMs;
}

bool isMtpThread(const char* comm) {
    return comm && (strcmp(comm, "MtpServer") == 0 || strcmp(comm, "AsyncIO work") == 0 ||
                    strcmp(comm, "MtpUsbRd") == 0);
}

bool isResponderThread(const char* comm) {
    return comm && strcmp(comm, "io_thread") == 0;
}

bool countsRefused(int err) { return err == EACCES || err == EPERM; }

void MtpCount::update(int pid, bool read, const std::vector<ThreadIo>& threads) {
    std::vector<Known> mtp;
    for (const ThreadIo& t : threads)
        if (counts_(t.comm.c_str()) && t.rchar >= 0 && t.wchar >= 0) mtp.push_back(Known{t, 0});
    if (pid <= 0 || !read) {   // nothing to measure: unknown until a look reads the threads again
        pid_ = 0;
        last_.clear();
        moved_ = written_ = -1;
        return;
    }
    if (pid != pid_) {   // a new host (or the first look): measured from this look on
        pid_ = pid;
        last_ = mtp;
        moved_ = written_ = 0;
        return;
    }
    for (const Known& m : mtp) {
        const ThreadIo& t = m.io;
        const ThreadIo* before = nullptr;
        for (const Known& l : last_)
            if (l.io.tid == t.tid) before = &l.io;
        // A thread new since the last look started after it, and so did an id used again (counts
        // lower than before): all of their counts.
        const bool same = before && t.rchar >= before->rchar && t.wchar >= before->wchar;
        const int64_t r = same ? t.rchar - before->rchar : t.rchar;
        const int64_t w = same ? t.wchar - before->wchar : t.wchar;
        moved_ += r + w;
        written_ += w;
    }
    const size_t seen = mtp.size();
    for (const Known& l : last_) {
        bool here = false;
        for (size_t i = 0; i < seen; i++) here = here || mtp[i].io.tid == l.io.tid;
        if (!here && l.missed < kThreadKeepLooks) mtp.push_back(Known{l.io, l.missed + 1});
    }
    last_.swap(mtp);
}

bool Activity::update(bool up, int pid, int64_t bytes, int64_t nowMs) {
    if (pid <= 0 || bytes < 0 || pid != pid_) {
        // No host to measure, or a new one (the old one died, and its transfer with it): measured
        // from this look on.
        pid_ = pid > 0 && bytes >= 0 ? pid : 0;
        bytes_ = bytes;
        lastMs_ = nowMs;
        active_ = false;
        return active_;
    }
    const int64_t dt = nowMs - lastMs_;
    const int64_t moved = bytes - bytes_;
    bytes_ = bytes;
    lastMs_ = nowMs;
    if (!up) {
        // Unplugged, or the link is down: no transfer goes on. The count is kept, so a link back at
        // the next look is measured over the whole time.
        active_ = false;
        return active_;
    }
    if (dt > 0 && dt <= kActiveMaxGapMs && moved * 1000 >= kActiveBytesPerSec * dt) {
        movedMs_ = nowMs;
        active_ = true;
    } else if (active_ && (nowMs - movedMs_ >= kActiveHoldMs || nowMs < movedMs_)) {
        active_ = false;
    }
    return active_;
}

bool lookFailed(int err) {
    return err == EMFILE || err == ENFILE || err == ENOMEM;
}

bool Stall::needsDetail(int64_t bytes) const {
    return armed_ && bytes_ >= 0 && bytes >= bytes_ && bytes - bytes_ < kStallQuietBytes;
}

std::vector<uint64_t> Stall::copyDevs(const std::vector<OpenFile>& files) const {
    std::vector<uint64_t> out;
    auto add = [&out](uint64_t dev) {
        if (dev != 0 && std::find(out.begin(), out.end(), dev) == out.end()) out.push_back(dev);
    };
    if (!watch_.empty()) {
        for (const OpenFile& w : watch_) add(w.dev);
    } else {
        for (const OpenFile& f : files)
            if (f.ageMs <= kStallFreshMs) add(f.dev);
    }
    return out;
}

void Stall::unwatch() {
    quietMs_ = grewMs_ = 0;
    watch_.clear();
    told_ = notice_ = busyTold_ = busyNotice_ = false;
}

void Stall::disarm() {
    armed_ = false;
    unwatch();
}

bool Stall::update(const StallLook& look, int64_t nowMs) {
    const int64_t dt = nowMs - lastMs_;
    const bool gap = lastMs_ == 0 || dt <= 0 || dt > kActiveMaxGapMs;
    const int64_t moved = bytes_ >= 0 && look.bytes >= 0 ? look.bytes - bytes_ : -1;
    bytes_ = look.bytes;
    lastMs_ = nowMs;
    if (!look.up || moved < 0 || gap) {
        // No computer on the link, no host to measure, or a new host (the old one's transfer died
        // with it): nothing to reset. Looks far apart (a stalled thread) say nothing about the time
        // between: the transfer may have ended, and a file written now be another program's.
        disarm();
        return false;
    }
    if (moved * 1000 >= kActiveBytesPerSec * dt) {   // files are moving
        armed_ = true;
        unwatch();
        return false;
    }
    if (!armed_) return false;
    if (moved >= kStallQuietBytes || !look.detail) {   // slow, but still moving
        unwatch();
        return false;
    }
    if (quietMs_ == 0) {
        // The flow just stopped. What was being received was written in the last few seconds.
        for (const OpenFile& f : look.files)
            if (f.ageMs <= kStallFreshMs) watch_.push_back(f);
        if (watch_.empty()) {
            // The card busy and no file open: a create in flight (exFAT with dirsync, MtpServer in D
            // for seconds between two files), or the last file just closed with its data still to be
            // written back. The file this transfer opens next is what a stall would hold, so stay
            // armed and look again once the card has settled. Disarming here left the next file's
            // jam unwatched (test 44: 52 of 1500 files to the card, then no reset).
            // The same when the files could not be looked at.
            if (look.pendingIo || look.filesUnread) return false;
            // Nothing half received and the card idle: the transfer ended, or it was a read.
            disarm();
            return false;
        }
        quietMs_ = grewMs_ = nowMs;
        quietBytes_ = look.bytes;
        return false;
    }
    bool grew = look.bytes - quietBytes_ >= kStallQuietBytes;   // a slow computer still sends
    bool unsure = false;
    std::vector<OpenFile> still;   // open now
    for (const OpenFile& w : watch_) {
        const OpenFile* now = nullptr;
        for (const OpenFile& f : look.files)
            if (f.key == w.key) now = &f;
        if (now) {
            if (now->size != w.size) grew = true;   // any byte is progress
            still.push_back(*now);
        } else if (look.filesUnread) {
            unsure = true;   // closed, or only not looked at
            still.push_back(w);
        } else {
            grew = true;   // closed: received whole, cancelled, or another program's
        }
    }
    for (const OpenFile& f : look.files) {
        if (f.ageMs > kStallFreshMs) continue;
        bool known = false;
        for (const OpenFile& o : still) known = known || o.key == f.key;
        if (known) continue;
        still.push_back(f);   // opened since: the transfer's next file, or another program's
        grew = true;
    }
    watch_.swap(still);
    if (watch_.empty()) {
        // The last one closed: the transfer ended (or the computer cancelled it), unless the card is
        // busy, as above: the next file's create may be waiting for it.
        if (look.pendingIo) unwatch();
        else disarm();
        return false;
    }
    if (grew) grewMs_ = nowMs;
    // A thread still waiting on the card, or the kernel still writing back: the card is slow, not stuck.
    if (look.pendingIo || unsure || grew) {
        quietMs_ = nowMs;
        quietBytes_ = look.bytes;
        // Only the card busy, the file not a byte bigger for a minute: told once, as the stop is
        // not (a hung card, or another writer keeping the writeback up, holds the watch for good).
        if (look.pendingIo && !grew && !busyTold_ && nowMs - grewMs_ >= kStallBusyNoticeMs)
            busyTold_ = busyNotice_ = true;
        return false;
    }
    // Told once per watch: a flicker of the card's writeback inside a real stop starts the count
    // again, but is no new stop.
    if (!told_ && nowMs - quietMs_ >= kStallNoticeMs) told_ = notice_ = true;
    if (nowMs - quietMs_ < kStallMs) return false;
    // Stuck. Reset not long ago, or the caller cannot do it at this look: the watch goes on and the reset
    // waits, as nothing else ends this stop (files do not move again by themselves, so it would never be
    // armed again). Any progress meanwhile starts the count again, and a copy that ends ends the watch.
    const bool again = resetMs_ != 0 && nowMs >= resetMs_ && nowMs - resetMs_ < kStallRetryMs;
    if (again || !look.canReset) return false;
    disarm();
    resetMs_ = nowMs;
    return true;
}

bool Writing::update(bool up, int pid, int64_t writeBytes, bool receiving, int64_t nowMs) {
    if (pid <= 0 || writeBytes < 0 || pid != pid_) {
        pid_ = pid > 0 && writeBytes >= 0 ? pid : 0;
        bytes_ = writeBytes;
        lastMs_ = nowMs;
        writing_ = false;
        return writing_;
    }
    const int64_t dt = nowMs - lastMs_;
    const int64_t moved = writeBytes - bytes_;
    bytes_ = writeBytes;
    lastMs_ = nowMs;
    if (!up) {   // unplugged, or the link is down: the scans may run
        writing_ = false;
        return writing_;
    }
    if (dt > 0 && dt <= kActiveMaxGapMs && moved * 1000 >= kActiveBytesPerSec * dt) {
        wroteMs_ = nowMs;
        writing_ = true;
    } else if (writing_ && receiving) {
        wroteMs_ = nowMs;   // a file half received, waiting for the rest
    } else if (writing_ && (nowMs - wroteMs_ >= kWriteHoldMs || nowMs < wroteMs_)) {
        writing_ = false;
    }
    return writing_;
}

char statState(const char* stat) {
    // "tid (comm) S ...": the name may hold spaces and brackets, so the state follows the last ')'.
    const char* p = stat ? strrchr(stat, ')') : nullptr;
    if (!p) return 0;
    for (p++; *p == ' '; p++) {}
    return *p >= 'A' && *p <= 'Z' ? *p : 0;
}

int64_t meminfoPendingKb(const char* meminfo) {
    int64_t total = 0;
    int found = 0;
    for (const char* key : {"Dirty:", "Writeback:"}) {
        const size_t n = strlen(key);
        for (const char* at = meminfo; at && *at; at = strchr(at, '\n')) {
            if (*at == '\n') at++;
            if (strncmp(at, key, n) == 0) {
                total += strtoll(at + n, nullptr, 10);
                found++;
                break;
            }
        }
    }
    return found ? total : -1;
}

bool isStoragePath(const char* path) {
    for (const char* prefix : {"/storage/", "/mnt/media_rw/", "/data/media/", "/mnt/pass_through/"})
        if (strncmp(path, prefix, strlen(prefix)) == 0) return true;
    return false;
}

bool storageLookPath(const char* link, std::string& lower) {
    lower.clear();
    if (!link || !isStoragePath(link)) return false;
    static const char kStorage[] = "/storage/";
    const size_t n = sizeof(kStorage) - 1;
    if (strncmp(link, kStorage, n) != 0) return true;   // below FUSE already: the fd link itself
    const char* volume = link + n;
    const char* slash = strchr(volume, '/');
    if (!slash || slash == volume || !slash[1]) return false;
    const std::string name(volume, slash - volume);
    const char* rest = slash + 1;
    if (name == "emulated") {   // /storage/emulated/<user>/<file>
        const char* userEnd = strchr(rest, '/');
        if (!userEnd || userEnd == rest || !userEnd[1]) return false;
        for (const char* c = rest; c < userEnd; c++)
            if (*c < '0' || *c > '9') return false;
        lower = std::string("/data/media/") + rest;
        return true;
    }
    if (name == "self" || name == "." || name == "..") return false;
    lower = "/mnt/media_rw/" + name + "/" + rest;
    return true;
}

std::string cgroupV2Path(const char* cgroupFile) {
    for (const char* at = cgroupFile; at && *at;) {
        const char* end = strchr(at, '\n');
        const size_t len = end ? (size_t)(end - at) : strlen(at);
        if (len > 3 && strncmp(at, "0::/", 4) == 0) return std::string(at + 3, len - 3);
        if (!end) break;
        at = end + 1;
    }
    return std::string();
}

bool DeviceRole::update(bool udc, bool host, int64_t nowMs) {
    const bool gap = seen_ && (nowMs - lastMs_ > kGapMs || nowMs < lastMs_);
    seen_ = true;
    lastMs_ = nowMs;
    if (host || !udc) {
        wasHost_ = true;
        ready_ = false;
        counting_ = false;
        return ready_;
    }
    if (!ready_) {
        // Samples far apart (the tick was not run) say nothing about the time between.
        if (!counting_ || gap) {
            counting_ = true;
            deviceMs_ = nowMs;
        }
        ready_ = nowMs - deviceMs_ >= kDeviceSteadyMs;
    }
    return ready_;
}

bool DeviceRole::takeBackFromHost() {
    if (!ready_ || !wasHost_) return false;
    wasHost_ = false;
    return true;
}

void AdbUsbPause::reset(bool noGadget, int64_t nowMs) {
    paused_ = noGadget;
    counting_ = false;
    sinceMs_ = nowMs;
}

bool AdbUsbPause::update(bool noGadget, int64_t nowMs) {
    if (!noGadget) {
        paused_ = counting_ = false;
        return false;
    }
    if (paused_) return true;
    // The first look without a gadget starts the count (and so does a clock that went back).
    if (!counting_ || nowMs < sinceMs_) {
        counting_ = true;
        sinceMs_ = nowMs;
        return false;
    }
    paused_ = nowMs - sinceMs_ >= kAdbPauseMs;
    return paused_;
}

bool dockWakeInput(int type, int code, int value, bool isDocked) {
    constexpr int kEvKey = 0x01, kEvAbs = 0x03;               // linux/input-event-codes.h
    constexpr int kBtnDigi = 0x140, kBtnDigiLast = 0x14f;     // BTN_DIGI .. BTN_TOOL_QUADTAP: touch and pens
    constexpr int kAbsHat0X = 0x10, kAbsHat3Y = 0x17;
    if (!isDocked) return false;
    if (type == kEvKey) return value == 1 && (code < kBtnDigi || code > kBtnDigiLast);   // a press, not a repeat
    if (type == kEvAbs) return code >= kAbsHat0X && code <= kAbsHat3Y && value != 0;
    return false;
}

}  // namespace usbguard
}  // namespace android
