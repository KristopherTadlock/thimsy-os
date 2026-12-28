// The kernel's write buffer sized for the storage being written (NanoWriteBuffer.cpp has why).
#pragma once

#include <cstdint>
#include <vector>

#include "NanoWriteBufferCap.h"   // kMiB, kIdleCap, kMinCap, kMaxCap: shared with thimsy-session

namespace android {
namespace writebuf {

constexpr int64_t kSectorBytes = 512;            // the stat file counts 512-byte sectors on every device

constexpr int64_t kStep = 4 * kMiB;              // a grow, and what a shrink rounds up to
constexpr int64_t kInternalStart = 32 * kMiB;    // the disk behind /data (UFS, eMMC)
constexpr int64_t kRemovableStart = 4 * kMiB;    // an SD card, a USB drive, any other vold volume

constexpr int kGrowUtilPct = 80;      // busy less than this with the buffer over half full: it waited for data
constexpr int kShrinkUtilPct = 90;    // busy at least this: down to kShrinkMs of what it writes
constexpr int64_t kShrinkMs = 500;
// Looks in a row with writes at the device and none completed that make a stall: no growth. One such look
// is not enough: a slow card writing large requests has one now and then, and grows as at any other.
constexpr int kStallLooks = 2;

constexpr int64_t kLookMs = 100;          // looks while something is written
constexpr int64_t kLightLookMs = 1000;    // looks otherwise
constexpr int64_t kMaxGapMs = 2000;       // two looks further apart measure nothing (a suspend, a stall)

constexpr int64_t kWrittenRate = 4 * kMiB;   // writing this many bytes a second (averaged): being written
constexpr int kWrittenUtilPct = 50;          // or kKeepRate while this busy (averaged; a card crawling)
constexpr int64_t kKeepRate = 1 * kMiB;      // once written, it stays written down to this rate
constexpr int64_t kWrittenHoldMs = 1500;     // being written this long after the last look that said so
constexpr int64_t kIdleBackMs = 3000;        // nothing written this long: 32 MB and light looks again

constexpr int64_t kWakeBytes = 1 * kMiB;        // a light look: a device wrote this much since the last one
constexpr int64_t kWakeDirtyBytes = 4 * kMiB;   // or the buffer grew this much since the last one

constexpr int kBusyUtilPct = 50;          // storage this busy, for the MTP stall watch
constexpr int64_t kBusyInFlightMs = 500;  // or requests in flight at every look for this long
constexpr int64_t kBusyHoldMs = 2000;     // busy this long after the look that saw it

// The device behind /data, or a card or drive vold mounts (its scaling starts at kRemovableStart).
enum class Kind { Internal, Removable };

int64_t startCap(Kind kind);
int64_t roundUpStep(int64_t bytes);   // up to a multiple of kStep
int64_t clampCap(int64_t bytes);      // into kMinCap..kMaxCap

// What a block device's stat file (/sys/dev/block/<maj:min>/stat) says. -1 where it says nothing.
struct DiskStat {
    int64_t sectorsWritten = -1;   // field 7
    int64_t inFlight = -1;         // field 9: requests at the device now (reads and writes)
    int64_t ioTicksMs = -1;        // field 10: ms the device had requests in flight (reads and writes)
    int64_t writesInFlight = -1;   // its inflight file's second number: writes at the device now
};
bool parseDiskStat(const char* text, DiskStat& out);
// /sys/dev/block/<maj:min>/inflight ("reads writes"): sets out.writesInFlight (-1 when unreadable).
bool parseInflight(const char* text, DiskStat& out);

// One storage device's controller. Each look measures how busy the device is (io_ticks over the
// time between looks), what it writes (sectors written, averaged 0.7 old and 0.3 new) and, when
// steered, moves the cap it wants:
//   busy under kGrowUtilPct with Dirty+Writeback over half the cap: kStep more (it waited for data),
//   unless it is in a stall (kStallLooks);
//   else busy kShrinkUtilPct or more: down to kShrinkMs of its rate at once (never up), rounded up
//   to kStep; always kMinCap..kMaxCap.
class Device {
public:
    explicit Device(Kind kind = Kind::Removable);
    // One look: its stat (fromParent: io_ticks and in_flight are the whole disk's, parentWanted),
    // Dirty+Writeback in bytes (-1 unread), and whether the cap moves (a fast look). Returns the bytes
    // written since the look before (0 at the first look, or after a gap).
    int64_t look(const DiskStat& s, bool fromParent, int64_t dirtyBytes, bool steer, int64_t nowMs);
    // Being written (kWrittenRate, kKeepRate, writes in flight, kWrittenHoldMs). By what it writes,
    // never by io_ticks or in_flight alone: both count reads too, and a device read hard (a game
    // loading, dexopt, a scan of the card) while it writes a few KB is not being written.
    bool written(int64_t nowMs) const;
    bool busy(int64_t nowMs) const;      // the stall watch's storage busy (kBusyUtilPct, kBusyInFlightMs)
    int64_t busyMs() const { return busyMs_; }
    int64_t wroteMs() const { return wroteMs_; }
    int64_t cap() const { return cap_; }
    int64_t rate() const { return rate_; }   // bytes a second, averaged
    int utilPct() const { return util_; }    // at the last look
    Kind kind() const { return kind_; }
    // A partition whose own io_ticks never moved while it wrote: its disk's are read instead.
    bool parentWanted() const { return parentTicks_; }
    bool started() const { return started_; }
    void start() { started_ = true; }
    void restart();   // not written for a while: the next write starts from startCap again

private:
    Kind kind_;
    int64_t cap_;
    DiskStat last_;
    bool have_ = false, fromParent_ = false, parentTicks_ = false, started_ = false;
    int silent_ = 0;   // looks in a row that wrote with the io_ticks still
    int emptyLooks_ = 0;   // looks in a row with writes at the device and none completed
    int util_ = 0, utilAvg_ = 0;
    int64_t lastMs_ = 0, rate_ = 0, wroteMs_ = 0, busyMs_ = 0, inFlightMs_ = 0;
};

// A device at one look: its id (st_dev), kind and stat; parent: its disk's stat when it is a
// partition and parentWanted (sectorsWritten -1 when not read).
struct DeviceLook {
    uint64_t dev = 0;
    Kind kind = Kind::Removable;
    DiskStat stat;
    DiskStat parent;
};

// What a look asks of the caller.
struct Step {
    int64_t nextMs = kLightLookMs;    // until the next look
    int64_t cap = -1;                 // write vm.dirty_bytes = cap and vm.dirty_background_bytes = cap / 2 (-1: nothing)
    std::vector<uint64_t> started;    // devices that started being written (logged)
    bool ended = false;               // all writing ended: back to kIdleCap (logged, with the range used)
    int64_t usedMin = 0, usedMax = 0; // the caps written since scaling started
    uint64_t slowest = 0;             // the device the cap follows (0: none written)
};

// The stall watch's view of a device: busy at busyMs (0 never).
struct BusyMark {
    uint64_t dev = 0;
    int64_t busyMs = 0;
};
// Whether the storage a copy goes to is busy: one of devs (the devices of the files being received)
// busy in the last kBusyHoldMs; with no file known, any storage device.
bool storageBusy(const std::vector<BusyMark>& marks, const std::vector<uint64_t>& devs, int64_t nowMs);

// The one write buffer of the whole system (kernel 5.4 has one limit, no per-device one), from
// every storage device's controller. Looks once a second (kLightLookMs) while nothing is written;
// every kLookMs while something is, back to light looks and kIdleCap after kIdleBackMs with nothing
// written. With several devices being written, the cap follows the slowest: the smallest cap their
// controllers want (ties: the lower write rate).
class Controller {
public:
    // One look: every storage device and Dirty+Writeback (bytes, -1 unread). The first look asks
    // for kIdleCap whatever is set (a Nano that died mid-write may have left another cap).
    Step look(const std::vector<DeviceLook>& devices, int64_t dirtyBytes, int64_t nowMs);
    void writeFailed() { applied_ = -1; }   // the sysctls were not written: again at the next look
    bool fast() const { return fast_; }
    int64_t applied() const { return applied_; }
    bool parentWanted(uint64_t dev) const;
    std::vector<BusyMark> busyMarks() const;
    const Device* device(uint64_t dev) const;

private:
    struct Entry {
        uint64_t dev;
        Device d;
    };
    Entry* find(uint64_t dev);
    std::vector<Entry> devices_;
    bool fast_ = false, session_ = false;
    int64_t applied_ = -1, lastDirty_ = -1, activeMs_ = 0, usedMin_ = 0, usedMax_ = 0;
};

}  // namespace writebuf
}  // namespace android
