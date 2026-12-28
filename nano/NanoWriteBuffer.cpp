// GammaOS Nano: the kernel's write buffer (its dirty page cache) sized for the storage being written.
//
// Test 48: a computer copying GBs to the nearly full SD card froze Nano. Android leaves the kernel's
// write buffer at 20 % of RAM before writes wait, 10 % before it writes back (vm.dirty_ratio and
// vm.dirty_background_ratio: about 1.2 GB on the Cube). The copy filled that with data for a card
// that wrote 6-12 MB a second, and every other write to the card then waited behind it: a game's
// save waited 18.8 s on average and 75 s at most, and Nano's own gamelist write sat 30 s in open()
// on the render thread until the watchdog ended Nano.
//
// A fixed small buffer is no answer: the owner's measurements on the Cube (2026-12-07) show each
// storage wants its own size. Internal storage (UFS) from RAM, 4 GiB: 245 MB/s with 64 MB, 235 with
// 32, 210 with 24, 182 with 20, 59 with 16, 19 with 8, 16 with 4; a save (4 KiB and fsync) 55-75 ms
// with any of them. The SD card (95 % full, exFAT, dirsync) wants 16 MB or so in its fast mode
// (35-38 MB/s; with 8 MB or less it drops to 4-5 MB/s), but much less once it slows down (12 MB/s
// after a 4 GiB fill), when every MB in the buffer is a save waiting longer. So the buffer scales:
// a controller per storage device watches how busy the device is and what it writes, and the
// buffer follows what the device can take. The prototype run on the card matched the best fixed
// size (27.5 MB/s against 28.0 with 16 MB, saves 254/396 ms against 244/459 ms average/most) and
// after the 4 GiB fill sat at 4-8 MB (saves 793/3861 ms, against 18.8/75 s before).
//
// Owner decisions (OWNER_DECISIONS_45.md, wbuf-1 to wbuf-4):
// - One controller for all writes to any storage, not only MTP copies: an app install, a game's
//   download, a copy in Nano's own file explorer fill the same buffer. Only the start differs:
//   internal storage starts at 32 MB, an SD card (and any other card or drive vold mounts) at 4 MB.
// - Nothing written: 32 MB (vm.dirty_bytes; gammaos-nano.rc sets it at boot, Nano again at its start
//   and when all writing ends), half of it before the kernel writes back.
// - The rule, every 100 ms per device written: busy under 80 % with the buffer over half full means
//   the device waited for data, so 4 MB more; else busy 90 % or more, down at once to half a second
//   of what it writes (over-eager on purpose: a slow card gets a small buffer fast); always 4..64 MB.
//   A card in an internal stall looks idle too (5.4) but waits for nothing: no growth (kStallLooks).
// - Kernel 5.4 has one limit for the whole system. With several devices written at once it follows
//   the slowest (Controller::look).
// What "being written" and "the slowest" mean, the light looks and the thread: wbuf-3 to wbuf-5.
// A kernel with per-device limits (6.2 and up: /sys/class/bdi/<dev>/max_bytes) could give each device
// its own cap instead (wbuf-6, for Thimsy on Linux).

#include "NanoWriteBuffer.h"

#include <algorithm>
#include <cstdlib>

namespace android {
namespace writebuf {

int64_t startCap(Kind kind) {
    return kind == Kind::Internal ? kInternalStart : kRemovableStart;
}

int64_t roundUpStep(int64_t bytes) {
    return bytes <= 0 ? 0 : (bytes + kStep - 1) / kStep * kStep;
}

int64_t clampCap(int64_t bytes) {
    return std::min(kMaxCap, std::max(kMinCap, bytes));
}

bool parseDiskStat(const char* text, DiskStat& out) {
    out = DiskStat();
    if (!text) return false;
    int64_t f[11] = {};
    int n = 0;
    const char* p = text;
    while (n < 11) {
        char* end = nullptr;
        const long long v = strtoll(p, &end, 10);
        if (end == p) break;
        f[n++] = v;
        p = end;
    }
    if (n < 10) return false;   // io_ticks is field 10; every kernel since 2.6 has 11 or more
    out.sectorsWritten = f[6];
    out.inFlight = f[8];
    out.ioTicksMs = f[9];
    return true;
}

bool parseInflight(const char* text, DiskStat& out) {
    out.writesInFlight = -1;
    if (!text) return false;
    char* end = nullptr;
    strtoll(text, &end, 10);   // reads
    if (end == text) return false;
    const char* p = end;
    const long long w = strtoll(p, &end, 10);
    if (end == p || w < 0) return false;
    out.writesInFlight = w;
    return true;
}

Device::Device(Kind kind) : kind_(kind), cap_(startCap(kind)) {}

bool Device::written(int64_t nowMs) const {
    return wroteMs_ != 0 && nowMs >= wroteMs_ && nowMs - wroteMs_ < kWrittenHoldMs;
}

bool Device::busy(int64_t nowMs) const {
    return busyMs_ != 0 && nowMs >= busyMs_ && nowMs - busyMs_ < kBusyHoldMs;
}

void Device::restart() {
    cap_ = startCap(kind_);
    started_ = false;
}

int64_t Device::look(const DiskStat& s, bool fromParent, int64_t dirtyBytes, bool steer, int64_t nowMs) {
    if (s.sectorsWritten < 0) {   // unreadable: measured again from the next look that reads it
        have_ = false;
        return 0;
    }
    const int64_t dt = nowMs - lastMs_;
    // The first look, looks far apart (a suspend, a thread that did not run) or a clock that went
    // back: nothing is known about the time between, and what was measured before is stale.
    const bool gap = !have_ || dt <= 0 || dt > kMaxGapMs;
    // A count that went back (another device under the same number) or io_ticks from another file:
    // measured from this look on.
    const bool fresh = gap || fromParent != fromParent_ || s.sectorsWritten < last_.sectorsWritten;
    if (gap) rate_ = util_ = utilAvg_ = 0;
    if (fresh) emptyLooks_ = 0;
    const bool was = written(nowMs);
    int64_t bytes = 0;
    if (!fresh) {
        bytes = (s.sectorsWritten - last_.sectorsWritten) * kSectorBytes;
        const int64_t ticks = s.ioTicksMs >= 0 && last_.ioTicksMs >= 0 && s.ioTicksMs >= last_.ioTicksMs
                                      ? s.ioTicksMs - last_.ioTicksMs
                                      : 0;
        util_ = (int)std::min<int64_t>(100, ticks * 100 / dt);
        utilAvg_ = (7 * utilAvg_ + 3 * util_) / 10;
        rate_ = (7 * rate_ + 3 * (bytes * 1000 / dt)) / 10;
        emptyLooks_ = bytes == 0 && s.writesInFlight > 0 ? emptyLooks_ + 1 : 0;
        // A partition whose own io_ticks stay still while it writes (a kernel that counts them on the
        // whole disk only): its disk's are read from now on (the caller reads its parent's stat).
        if (!fromParent) {
            if (bytes >= kWakeBytes && ticks == 0) {
                if (++silent_ >= 3) parentTicks_ = true;
            } else if (ticks > 0) {
                silent_ = 0;
            }
        }
        // Being written: writing kWrittenRate, or kKeepRate while busy (a card crawling at 1-2 MB/s
        // is as written as a fast one). A save or a database's few KB a second is neither, so they
        // never hold the cap down. Once written, less keeps it so: kKeepRate (a card the small start
        // starves writes 4-5 MB/s and waits for data half the time, and must not drop out, or the cap
        // would jump to 32 MB and back), or writes still at the device (a card in an internal stall
        // completes nothing for seconds).
        // Always a write rate, never busy or in_flight alone: io_ticks and in_flight count reads too.
        // Internal storage read hard (a game loading, dexopt) while Android writes a few KB a second,
        // or the card read for a game or a scan right after a copy, counted as written that way: the
        // read storage then steered the cap (up to 64 MB under a card copy) and all writing never
        // ended while the reads went on. Writes in flight come from the inflight file, which counts
        // them apart from reads.
        const bool writing = bytes > 0 && (rate_ >= kWrittenRate ||
                                           (rate_ >= kKeepRate && (was || utilAvg_ >= kWrittenUtilPct)));
        if (writing || (was && s.writesInFlight > 0)) wroteMs_ = nowMs;
    }
    // Busy for the stall watch: io_ticks over half the time, or requests in flight at every look for
    // half a second (a card in a long internal stall completes nothing, and 5.4 counts no io_ticks
    // for it). A database's short writes now and then are neither.
    if (s.inFlight > 0) {
        if (inFlightMs_ == 0 || gap) inFlightMs_ = nowMs;
    } else {
        inFlightMs_ = 0;
    }
    if ((!fresh && util_ >= kBusyUtilPct) || (inFlightMs_ != 0 && nowMs - inFlightMs_ >= kBusyInFlightMs))
        busyMs_ = nowMs;
    if (!fresh && steer && written(nowMs)) {
        if (util_ < kGrowUtilPct && dirtyBytes >= 0 && dirtyBytes * 2 > cap_) {
            // The device waited for data while the buffer was over half full. Not so with writes at it
            // and none completed for kStallLooks: a stall, which would take the cap to 64 MB in 1.5 s.
            if (emptyLooks_ < kStallLooks) cap_ += kStep;
        } else if (util_ >= kShrinkUtilPct) {
            cap_ = std::min(cap_, roundUpStep(rate_ * kShrinkMs / 1000));   // half a second of it, never up
        }
        cap_ = clampCap(cap_);
    }
    last_ = s;
    lastMs_ = nowMs;
    have_ = true;
    fromParent_ = fromParent;
    return bytes;
}

bool storageBusy(const std::vector<BusyMark>& marks, const std::vector<uint64_t>& devs, int64_t nowMs) {
    for (const BusyMark& m : marks) {
        if (m.busyMs == 0 || nowMs < m.busyMs || nowMs - m.busyMs >= kBusyHoldMs) continue;
        if (devs.empty() || std::find(devs.begin(), devs.end(), m.dev) != devs.end()) return true;
    }
    return false;
}

Controller::Entry* Controller::find(uint64_t dev) {
    for (Entry& e : devices_)
        if (e.dev == dev) return &e;
    return nullptr;
}

const Device* Controller::device(uint64_t dev) const {
    for (const Entry& e : devices_)
        if (e.dev == dev) return &e.d;
    return nullptr;
}

bool Controller::parentWanted(uint64_t dev) const {
    const Device* d = device(dev);
    return d && d->parentWanted();
}

std::vector<BusyMark> Controller::busyMarks() const {
    std::vector<BusyMark> out;
    for (const Entry& e : devices_) out.push_back(BusyMark{e.dev, e.d.busyMs()});
    return out;
}

Step Controller::look(const std::vector<DeviceLook>& looks, int64_t dirtyBytes, int64_t nowMs) {
    Step st;
    // A device no longer listed (a card removed or unmounted) is forgotten; one listed again later
    // starts over.
    devices_.erase(std::remove_if(devices_.begin(), devices_.end(),
                                  [&](const Entry& e) {
                                      return std::none_of(looks.begin(), looks.end(),
                                                          [&](const DeviceLook& l) { return l.dev == e.dev; });
                                  }),
                   devices_.end());
    int64_t most = 0;
    for (const DeviceLook& l : looks) {
        Entry* e = find(l.dev);
        if (!e) {
            devices_.push_back(Entry{l.dev, Device(l.kind)});
            e = &devices_.back();
        }
        DiskStat s = l.stat;
        const bool fromParent = e->d.parentWanted() && l.parent.ioTicksMs >= 0;
        if (fromParent) {
            s.ioTicksMs = l.parent.ioTicksMs;
            s.inFlight = l.parent.inFlight;
        }
        most = std::max(most, e->d.look(s, fromParent, dirtyBytes, fast_, nowMs));
    }
    // The buffer filling (a writer ahead of the kernel's writeback) also wakes the looks. Its growth,
    // not its level: data left dirty for the kernel's 30 s expiry would otherwise wake them and let
    // them drop back every few seconds.
    const bool grew = dirtyBytes >= 0 && lastDirty_ >= 0 && dirtyBytes - lastDirty_ >= kWakeDirtyBytes;
    lastDirty_ = dirtyBytes;
    bool written = false;
    for (const Entry& e : devices_)
        if (e.d.written(nowMs)) written = true;
    if (!fast_ && (written || most >= kWakeBytes || grew)) {
        fast_ = true;
        activeMs_ = nowMs;
    }
    if (fast_) {
        if (written || grew) activeMs_ = nowMs;
        if (nowMs - activeMs_ >= kIdleBackMs || nowMs < activeMs_) {
            // All writing ended: back to light looks and kIdleCap; each device starts over next time.
            fast_ = false;
            st.ended = session_;
            st.usedMin = usedMin_;
            st.usedMax = usedMax_;
            session_ = false;
            for (Entry& e : devices_) e.d.restart();
        }
    }
    int64_t want = kIdleCap;
    if (fast_) {
        // The slowest device being written: the smallest cap its controller wants (the owner's
        // "in practice the smallest desired cap"), ties to the lower write rate. Each controller
        // sizes the buffer to what its device takes, so the slower device wants the smaller one: a
        // card at 12 MB/s 8 MB, UFS 32 to 64. A write that just started has its start cap at once
        // (a card's 4 MB is the smallest there is). Not the lowest write rate: the buffer is shared,
        // so a fast device next to a slow one gets little of it, writes little and would look the
        // slowest, and the cap would swing between the two every look (the host test's UFS and card
        // did that). Nor bytes per second of io_ticks: reads fill io_ticks too, so storage read hard
        // while it writes a little looked slowest of all. When unsure, the smaller cap is the safe
        // side: a copy goes slower, but a save never waits behind a big buffer.
        // A device whose writing ended starts from its start cap next time (a card may be in another
        // state by then).
        const Entry* slow = nullptr;
        for (Entry& e : devices_) {
            if (!e.d.written(nowMs)) {
                if (e.d.started() && nowMs - e.d.wroteMs() >= kIdleBackMs) e.d.restart();
                continue;
            }
            if (!e.d.started()) {
                e.d.start();
                st.started.push_back(e.dev);
                if (!session_) {
                    session_ = true;
                    usedMin_ = kMaxCap;
                    usedMax_ = kMinCap;
                }
            }
            if (!slow || e.d.cap() < slow->d.cap() ||
                (e.d.cap() == slow->d.cap() && e.d.rate() < slow->d.rate()))
                slow = &e;
        }
        if (slow) {
            want = slow->d.cap();
            st.slowest = slow->dev;
            usedMin_ = std::min(usedMin_, want);
            usedMax_ = std::max(usedMax_, want);
        }
    }
    if (want != applied_) {   // the sysctls are written only when the cap changes
        st.cap = want;
        applied_ = want;
    }
    st.nextMs = fast_ ? kLookMs : kLightLookMs;
    return st;
}

}  // namespace writebuf
}  // namespace android
