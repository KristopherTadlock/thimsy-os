// The USB link to a computer kept steady under a file transfer, and a dock (NanoUsbGuard.cpp has why).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace android {
namespace usbguard {

constexpr int64_t kPlugMs = 1000;        // the cable flag up this long is a plug-in
constexpr int64_t kUnplugMs = 2000;      // down this long, with no computer on the link, is an unplug
constexpr int64_t kUnplugMaxMs = 10000;  // down this long is an unplug, whatever the link says
constexpr int64_t kGapMs = 1500;         // samples further apart than this start the count again

// The cable flag (power_supply usb online), debounced. A blip of it (the charger manager typing the
// charger again, a charge step) is not a plug change, so it never resets the gadget under a copy.
class Cable {
public:
    void reset(bool on, int64_t nowMs);   // the first look: the state as it is
    // One sample of the flag, and whether a computer is on the link (the gadget configured or
    // suspended; only asked while the flag is down). Returns the debounced state.
    bool update(bool raw, bool hostLink, int64_t nowMs);
    bool on() const { return on_; }
    bool settling() const { return pending_; }   // a sample disagrees with the state: an edge may come

private:
    bool on_ = false;
    bool pending_ = false;
    int64_t pendingMs_ = 0, lastMs_ = 0;
    int64_t aloneMs_ = 0;   // down with no computer on the link since then
};

constexpr int kMissChecks = 2;   // watchdog checks in a row that see MTP gone before it is set up again

// The MTP watchdog's checks, a few seconds apart. One check that misses the host process or the
// function link is not enough: Android restarts the host within a second, and the link is briefly
// missing while Android sets its own USB functions again.
enum class Watch { Ok, Wait, Apply };
class Watchdog {
public:
    // hostAlive: an MTP host process runs (pickMtpHost found one); linked: the MTP function is in
    // the gadget's configuration; active: files are moving (Activity), which proves MTP works.
    Watch check(bool hostAlive, bool linked, bool active);
    void reset() { missing_ = unlinked_ = 0; }

private:
    int missing_ = 0, unlinked_ = 0;
};

// The process that runs MTP's server (the MTP host). On the RG Cube (Android 14) it is the MTP app,
// com.android.mtp, which runs in android.process.media with the Downloads provider. Older builds and
// other devices ran it in the MediaProvider module. The host is the process that has the MTP
// function's data endpoints open (isMtpEndpoint); before MtpServer opens them, the process names
// below stand in, android.process.media first.
constexpr const char* kMtpAppProcess = "android.process.media";
constexpr const char* kMediaModuleProcess = "com.android.providers.media.module";

// A link of a process's open file (/proc/<pid>/fd/*) is one of the MTP function's data endpoints:
// FunctionFS's bulk and interrupt endpoints (/dev/usb-ffs/mtp/ep1 and up), or the kernel MTP
// function's device (/dev/mtp_usb). Not ep0: system_server keeps FunctionFS's control endpoint open
// itself (it writes the descriptors) and hands MtpServer a copy.
bool isMtpEndpoint(const char* link);

// A process that may host MTP: its pid, its name (the first string of /proc/<pid>/cmdline) and
// whether it has the MTP function's endpoints open.
struct HostCandidate {
    int pid = 0;
    std::string name;
    bool endpoints = false;
};

// The MTP host among the candidates: the process with the endpoints open (a named one first), else
// android.process.media, else the MediaProvider module. 0 when none of them.
int pickMtpHost(const std::vector<HostCandidate>& candidates);

constexpr int64_t kHostFindMs = 5000;    // the MTP host is looked for at most this often
constexpr int64_t kHostScanMs = 30000;   // every process's open files are read at most this often

// Whether the watchdog, which looks every 3 s on the render thread, searches /proc for the MTP host.
// same: the host it knows is still that process. It is kept then, and searched for again now and
// then, sooner while it is known only by its name; a host that ended is searched for at once, and so
// is one after a mode was applied (sinceSearchMs below 0).
bool watchSearchDue(bool same, bool byEndpoints, int64_t sinceSearchMs);

// The pause before File Transfer is set up again after so many failures in a row: 5 s, doubled each
// time up to 5 minutes, as every try takes the USB link down.
int64_t applyRetryMs(int fails);

// When mtpActivityTick looks for the MTP host. A host found by its endpoints is kept while it is
// the same process. One found only by its name (MtpServer has not opened the endpoints yet) is
// kept too, but looked for again every kHostFindMs, so the measure moves to the process that opens
// them. A look reads the named processes' open files; every process's only when none of those has
// the endpoints, and at most every kHostScanMs.
class HostSearch {
public:
    // known: a host is kept (the same process as found); byEndpoints: it was found by its endpoints.
    bool due(bool known, bool byEndpoints, int64_t nowMs) const;
    bool scanDue(int64_t nowMs) const;              // that look may read every process's open files
    void looked(bool scanned, int64_t nowMs);       // a look was made (scanned: every process's)
    void reset() { findMs_ = scanMs_ = 0; }

private:
    int64_t findMs_ = 0, scanMs_ = 0;
};

// The MTP host's process also runs other work: the Downloads provider in android.process.media,
// the FUSE daemon (every app's reads and writes of shared storage) in the MediaProvider module. So
// the process's own byte counts are not MTP's. MTP's data moves on two threads there: MtpServer
// (MtpServer.java's thread, and the event threads it starts, which keep its name) and the
// "AsyncIO work" thread it starts for each file (PosixAsyncIO.cpp), which reads and writes the file.
// The compat handle reads the USB bulk-out endpoint on its own "MtpUsbRd" thread (MtpUsbReadAhead.h,
// ahead of the file writes), which counts too; "MtpEp0" (the control endpoint) does not. The USB side
// of the AIO handle goes through kernel AIO, which no count shows. Only these threads count.
bool isMtpThread(const char* comm);

// A platform that runs its own MTP responder (Linux's umtprd, which thimsy-session starts;
// mtp_plan.md 4.6, OA-81): umtprd 1.8.1 moves all of a transfer's data on its "io_thread"
// (usb_gadget.c starts it, umtprd.c names it), which reads and writes both the USB endpoints and
// the files, as MtpUsbRd and the AsyncIO worker do together on Android. Its main thread answers
// ep0, "msgqueue_thread" takes the session's mount: and unmount: messages and "inotify_thread"
// watches the folders: a few bytes, no data.
bool isResponderThread(const char* comm);

// One look at a thread of the MTP host: its id, name (/proc/<pid>/task/<tid>/comm) and counts
// (rchar and wchar of its io file).
struct ThreadIo {
    int tid = 0;
    std::string comm;
    int64_t rchar = 0, wchar = 0;
};

constexpr int kThreadKeepLooks = 10;   // a thread's last counts are kept this many looks without it

// MTP's own byte counts, from its threads (isMtpThread, or the platform responder's
// isResponderThread; others are left out). A thread's counts go with it (the AsyncIO worker ends
// with each file), so each look adds what each thread moved since the look before, and the totals
// only grow. A new host, or a look that could not read the threads, starts them again.
// A look can miss a thread that still runs (its io file could not be read, or another thread ended
// while the kernel listed them), so a thread's last counts are kept for kThreadKeepLooks: back
// again, it adds what it moved meanwhile, not all it ever moved, which would look like a transfer.
class MtpCount {
public:
    // counts: which threads are MTP's.
    explicit MtpCount(bool (*counts)(const char*) = isMtpThread) : counts_(counts) {}
    // pid: the MTP host (0 not found); read: its threads were read; threads: what they showed.
    void update(int pid, bool read, const std::vector<ThreadIo>& threads);
    int64_t moved() const { return moved_; }       // reads and writes (rchar + wchar), -1 unknown
    int64_t written() const { return written_; }   // writes (wchar), -1 unknown

private:
    bool (*counts_)(const char*);
    struct Known {
        ThreadIo io;
        int missed = 0;   // looks since it was last seen
    };
    int pid_ = 0;
    std::vector<Known> last_;
    int64_t moved_ = -1, written_ = -1;
};

constexpr int64_t kActiveBytesPerSec = 256 * 1024;   // the MTP host moving this much: a transfer
constexpr int64_t kActiveHoldMs = 20000;             // in use this long after the last transfer
constexpr int64_t kActiveMaxGapMs = 10000;           // looks further apart than this measure nothing

// MTP in use: a computer is moving files. Looked at about once a second with MTP's byte count
// (MtpCount::moved: the AsyncIO worker writes what the computer sends to a file, and reads what it
// fetches from one).
class Activity {
public:
    // up: File Transfer is up with a computer (the gadget configured, the MTP function linked);
    // pid: the MTP host process (0 not found); bytes: MTP's count (-1 unreadable).
    // Returns whether MTP is in use.
    bool update(bool up, int pid, int64_t bytes, int64_t nowMs);
    bool active() const { return active_; }

private:
    int pid_ = 0;
    int64_t bytes_ = -1, lastMs_ = 0, movedMs_ = 0;
    bool active_ = false;
};

// The CPU governor for a screen that is off: powersave, unless MTP is in use (a copy slows to a
// crawl at the lowest clocks, and the computer gives up on it).
inline const char* screenOffClock(bool mtpActive, const char* userMode) {
    return mtpActive ? userMode : "powersave";
}

constexpr int64_t kStallMs = 25000;                // a file received with no progress this long, the computer quiet: stuck
constexpr int64_t kStallNoticeMs = 5000;           // a watched file with no progress this long: the transfer stopped (said once)
constexpr int64_t kStallBusyNoticeMs = 60000;      // a watched file the same size this long, the card still busy (said once)
constexpr int64_t kStallQuietBytes = 64 * 1024;    // the host moving less than this in a look is quiet (a computer's polls)
constexpr int64_t kStallFreshMs = 15000;           // a file being received was written this recently when the flow stopped
constexpr int64_t kStallRetryMs = 120000;          // at most one reset in this long
constexpr int64_t kPendingKb = 4096;               // the kernel still writing back this much: the card is busy

// A regular file on storage that the MTP host has open for writing. key: its device and inode.
struct OpenFile {
    uint64_t key = 0;
    int64_t size = 0;
    int64_t ageMs = 0;   // since it was last written
    uint64_t dev = 0;    // the storage it is on (st_dev), for storagePending
};

// A look at one of the host's files that failed with this errno says nothing about the file: it was
// not closed or deleted (ENOENT), Nano or the kernel had no descriptor or memory left for the look. A
// refusal is not among them: it never passes, and would hold the watch for good.
bool lookFailed(int err);

// One look (about once a second) for the stuck-transfer watchdog.
struct StallLook {
    bool up = false;               // File Transfer up with a computer, the host found
    int64_t bytes = -1;            // MTP's count (MtpCount::moved, -1 unreadable)
    bool detail = false;           // pendingIo and files were read (Stall::needsDetail asked for them)
    bool pendingIo = false;        // the storage still takes the copy (storagePending)
    std::vector<OpenFile> files;   // the storage files the host has open for writing (the other work's
                                   // in its process too: only the ones written lately are watched)
    bool filesUnread = false;      // some of them could not be looked at (lookFailed): one that is not
                                   // in files may still be open
    bool canReset = true;          // the caller can set the USB functions up again at this look
};

// A transfer to the Cube that stopped and never ends. On the RG Cube the MTP host sometimes stops
// halfway through a file: its MtpServer thread waits for the computer, the computer waits for the
// Cube, and the file stays open at the same size. The computer then shows the copy failed and the
// Cube gone until a replug. Setting the USB functions again (none, then MTP) starts a new MtpServer.
//
// Stuck means all of these, for kStallMs: a transfer moved files, then the host went quiet; a file
// that was being written when it stopped is still open and keeps its size; no host thread waits on
// storage and the kernel has little left to write (a slow card that is still taking the data is
// progress). A quiet host with no file open while the card is busy (a create waiting behind its
// writeback) is no ended transfer: the watchdog stays armed for the next file. Any byte of progress
// starts the count again. Then one reset, and none until files move
// again. A copy stuck again within kStallRetryMs of a reset, or while the functions cannot be set up
// (StallLook::canReset), stays watched and is reset once that is over, if it is still stuck then.
//
// Several files may be watched, as the host's process does other work too and nothing says which file
// is MTP's. One that closes is no longer watched, and the others still are; one opened meanwhile is
// watched as well (a slow copy of small files is a new file at each look). Both count as progress, and
// so do kStallQuietBytes that came in since the last progress, however slowly: the host writes the
// file in pieces of 2 or 3 MiB, so a slow computer's file keeps its size for longer than kStallMs.
// The transfer ended when none is left. Where a look cannot tell, nothing is reset: a file that could
// not be looked at (StallLook::filesUnread) starts the count again, and after looks far apart files
// must move again first.
//
// The watch starts on the first quiet look, before anything says the transfer stopped: a copy the
// card throttles parks the host's threads for a second or more between bursts, and each park is a
// watch (it keeps the Cube awake, which is wanted). So the stop is told (takeStopNotice) only after
// kStallNoticeMs with no progress at all, and once per watch: test 48 logged "stopped" 6+ times a
// minute through a slow copy that never stopped. A stop the card's writeback (or another writer's:
// pendingIo is system-wide) keeps busy is neither told nor reset, yet the watch keeps the Cube
// awake; so a file that stays the same size for kStallBusyNoticeMs is told too, once per watch
// (takeBusyNotice), and the log says why the Cube stays awake.
class Stall {
public:
    // This look needs pendingIo and files: a transfer moved and the host is quiet now.
    bool needsDetail(int64_t bytes) const;
    // Returns true when the USB functions should be set up again now.
    bool update(const StallLook& look, int64_t nowMs);
    bool armed() const { return armed_; }
    bool watching() const { return !watch_.empty(); }   // a file is being received, and stopped
    // Once per watch: the watched file made no progress for kStallNoticeMs (the computer quiet, the
    // file the same size, the card idle). For the log; the reset is update()'s.
    bool takeStopNotice() { const bool n = notice_; notice_ = false; return n; }
    // Once per watch: the watched file kept its size for kStallBusyNoticeMs, but the card stayed
    // busy all along (pendingIo), so it is not counted as stopped. For the log.
    bool takeBusyNotice() { const bool n = busyNotice_; busyNotice_ = false; return n; }
    // The storage devices the stopped copy goes to, for storagePending's storage busy: the watched
    // files' while a stop is watched, however long ago they were last written; else the devices of
    // the files written in the last kStallFreshMs (what a new watch takes). Empty: no file known.
    // Not the files' age alone: a file that really stopped is older than kStallFreshMs 15 s into the
    // stop, and then any storage device counted, so another app's writes to internal storage could
    // hold off the reset of a stuck copy to the card for as long as they went on.
    std::vector<uint64_t> copyDevs(const std::vector<OpenFile>& files) const;

private:
    void unwatch();
    void disarm();
    bool armed_ = false;
    bool told_ = false, notice_ = false;   // this watch's stop was told; a notice not taken yet
    bool busyTold_ = false, busyNotice_ = false;   // the same for the card still busy
    int64_t bytes_ = -1, lastMs_ = 0, quietMs_ = 0, grewMs_ = 0, resetMs_ = 0;   // grewMs_: a watched file last grew
    int64_t quietBytes_ = 0;        // MTP's count at quietMs_
    std::vector<OpenFile> watch_;   // the files being received since the flow stopped
};

// The storage still taking a copy (StallLook::pendingIo): an MTP thread waits on it (state D), the
// kernel still has kPendingKb or more to write back, or the device the copy goes to is busy
// (storageBusy: io_ticks over half the time, or requests in flight for half a second, at the write
// buffer's last looks; NanoWriteBuffer.h). The last is for the scaled write buffer: with the cap at
// 4 MB for a slow card, the backlog is under kPendingKb while the card still works through what it
// took, and MTP's thread is seen in D only at some looks. Without it a slow copy could be told as
// stopped, and reset, while the card was still writing it. DEVS_KNOWN: the copy's own devices are
// known (Stall::copyDevs not empty), and storageBusy is theirs: the backlog, which is the whole
// system's, then does not count, or another app's writes to internal storage (an update, dex2oat,
// with the buffer scaled up to 32-64 MB for it) would hold off the reset of a stuck copy to the card
// for as long as they went on. A card still writing its own backlog is busy itself.
inline bool storagePending(bool threadWaiting, int64_t pendingKb, bool storageBusy, bool devsKnown = false) {
    return threadWaiting || storageBusy || (!devsKnown && pendingKb >= kPendingKb);
}

// MTP in use, for the nano_mtp wakelock, sys.gammaos.nano.mtp_active (the screen timeout) and the
// clocks: files moving (Activity), or a transfer that stopped with a file half received, watched for
// a stall (Stall::watching). Activity lapses kActiveHoldMs after the flow stops, before kStallMs:
// without the watch the Cube could suspend before the stuck transfer is reset, and after a suspend
// the watchdog starts over and never resets it.
inline bool mtpInUse(bool active, bool stallWatching) {
    return active || stallWatching;
}

// A read of a thread's counts (/proc/<pid>/task/<tid>/io) that failed with this errno was refused,
// not a thread that ended meanwhile (ENOENT, ESRCH): the kernel gives the counts only to a reader
// that may trace the process (the same user and a dumpable process, or CAP_SYS_PTRACE).
bool countsRefused(int err);

// The platform's responder (mtpResponderLook) in use. Counts the kernel refuses say nothing: not
// that files move and not that none do, and "idle" would let the idle sleep cut a copy off. So a
// connected responder whose counts are refused is taken as in use, until the computer is gone.
inline bool responderInUse(bool up, bool refused, bool active) {
    return active || (up && refused);
}

constexpr int64_t kLinkGraceMs = 10000;   // MTP's threads are still read this long after the link went

// Whether mtpActivityTick reads the MTP host's threads (/proc/<pid>/task/*) this look: while File
// Transfer is up with a computer, and for kLinkGraceMs after (a link that is back at once is measured
// over the whole time). Not once the link has been gone longer: about 60 files a second for nothing,
// on battery too. lastUpMs: the last look that saw the link up (0 never).
inline bool readMtpThreads(bool up, int64_t lastUpMs, int64_t nowMs) {
    return up || (lastUpMs > 0 && nowMs >= lastUpMs && nowMs - lastUpMs < kLinkGraceMs);
}

constexpr int64_t kWriteHoldMs = 30000;   // card scans wait this long after MTP's last write

// MTP writing to storage: a computer copies files to the Cube. Nano's card scans wait meanwhile (they
// read the same card) and for kWriteHoldMs after. Measured on MTP's writes (MtpCount::written), so a
// copy from the Cube to the computer, and an app's own storage writes, do not count. A stalled
// receive (Stall::watching) still counts.
class Writing {
public:
    bool update(bool up, int pid, int64_t writeBytes, bool receiving, int64_t nowMs);
    bool writing() const { return writing_; }

private:
    int pid_ = 0;
    int64_t bytes_ = -1, lastMs_ = 0, wroteMs_ = 0;
    bool writing_ = false;
};

// Parsers for the watchdog's /proc reads. The state letter of a /proc/<pid>/task/<tid>/stat line
// (0 when garbled); what /proc/meminfo says is still to be written to storage (Dirty + Writeback,
// in kB, -1 when not there); and whether a path is on storage that MTP writes (the card, or the
// internal shared storage). The path is a link of the MTP host's open files, as its own mount
// namespace names them, so /storage/emulated/0 and /storage/<card> count. The FUSE mount by its
// other names (/mnt/user, /mnt/androidwritable) never does.
char statState(const char* stat);
int64_t meminfoPendingKb(const char* meminfo);
bool isStoragePath(const char* path);

// Where Nano looks at a storage file the MTP host has open (link: its fd link). In the MTP app's
// process (android.process.media) /storage is the FUSE mount, and a stat through FUSE could wait on a
// stuck FUSE daemon for good. So a /storage path is looked at below FUSE, by its path there:
// /storage/emulated/<user>/... in /data/media/<user>/..., /storage/<volume>/... in
// /mnt/media_rw/<volume>/... (the same file in the MediaProvider module, whose /storage is already
// below FUSE). A path that is below FUSE already (/mnt/media_rw, /data/media, /mnt/pass_through)
// is looked at through the fd link itself: lower is set empty. False when the link is not a file
// on storage (isStoragePath) or a /storage path names no file below a volume.
bool storageLookPath(const char* link, std::string& lower);

// The cgroup v2 path of a process, from its /proc/<pid>/cgroup ("0::/uid_10029/pid_2172"); empty
// when there is none. Its cgroup.freeze says whether Android's app freezer froze the process.
std::string cgroupV2Path(const char* cgroupFile);

constexpr int64_t kDeviceSteadyMs = 3000;   // the port a USB device this long: File Transfer may be set up

// Whether Nano may set the USB gadget's functions. Not while the Cube is the USB host (docked, a
// USB-C hub or dongle): there is no gadget then, and setting functions fails ("write UDC: No such
// device"), makes adbd retry every second and spins the USB helper. Not during a data role swap
// either: a dock attaches as a device, then swaps. Only once the port has been a device, with the
// gadget controller there, for kDeviceSteadyMs.
class DeviceRole {
public:
    // udc: the gadget controller is registered; host: a USB-C port with a partner is the USB host.
    bool update(bool udc, bool host, int64_t nowMs);
    bool ready() const { return ready_; }
    // A plug-in: the count starts again (a dock swaps roles a moment after it attaches as a device).
    void plugged() { ready_ = counting_ = false; }
    // True once after the port was a host (or had no gadget) and is a device again: the functions
    // are set up again.
    bool takeBackFromHost();

private:
    bool ready_ = false, wasHost_ = false, counting_ = false, seen_ = false;
    int64_t deviceMs_ = 0, lastMs_ = 0;
};

constexpr int64_t kAdbPauseMs = 2000;   // the port without a gadget this long: adbd's USB side waits

// adbd's USB side while the port has no gadget (the Cube the USB host: docked, a hub or an OTG
// adapter). adbd opens its USB function and waits a second for the gadget to bind it. With no gadget
// that never happens, so adbd opens it again. Each open sets sys.usb.ffs.ready, and init then sets the
// whole gadget up again (the vendor's init.<board>.usb.rc). That ran every second for as long as the
// Cube was docked. AOSP's sys.usb.adb.disabled makes adbd wait at its next open until it is 0 again;
// adb over the network runs on. Setting the functions to none would stop adbd instead
// (init.usb.configfs.rc), and adb over Wi-Fi with it.
// It waits once the port has had no gadget for kAdbPauseMs (a dock attaches as a device and swaps
// roles a moment later). It goes on at once when the port is a device with its gadget again, so a
// computer finds adb as before.
class AdbUsbPause {
public:
    // The first look: waiting at once when there is no gadget (it was not just plugged in).
    void reset(bool noGadget, int64_t nowMs);
    // noGadget: a USB-C port with a partner is the USB host, or the gadget controller is gone.
    // Returns whether adbd's USB side waits.
    bool update(bool noGadget, int64_t nowMs);
    bool paused() const { return paused_; }

private:
    bool paused_ = false, counting_ = false;
    int64_t sinceMs_ = 0;
};

// A monitor or dock on the USB-C port (a DisplayPort connector up, a partner with a DisplayPort
// alternate mode, or a partner that made the Cube the USB host).
inline bool docked(bool dpConnected, bool dpAltMode, bool hostPartner) {
    return dpConnected || dpAltMode || hostPartner;
}

// Nano asleep (the screen off) while docked: the SoC stays up on outside power, so a controller on
// the dock can wake it. On battery alone it sleeps as before.
inline bool holdDockAwake(bool isDocked, bool asleep, bool powered) {
    return isDocked && asleep && powered;
}

// Whether gammapad wakes the Cube on a pad's button (sys.gammaos.nano.dockwake): Nano holds the
// nano_dock wakelock (holdDockAwake) and this process is not in its home's own sleep loop, which
// reads the buttons itself. Under an app Android does not wake on a gamepad button.
inline bool dockPadWake(bool dockHeld, bool inOwnSleep) {
    return dockHeld && !inOwnSleep;
}

// A monitor or dock connected while asleep wakes the Cube. sleep() at the start of the sleep, then
// update() at each look; true once for each connection.
class DockWake {
public:
    void sleep(bool isDocked) { docked_ = isDocked; }
    bool update(bool isDocked) {
        const bool wake = isDocked && !docked_;
        docked_ = isDocked;
        return wake;
    }

private:
    bool docked_ = false;
};

// A monitor or dock connecting or leaving moves the screens seconds later: the dock's USB comes up,
// the DisplayPort alternate mode is entered, the link trains (the panel's frames wait meanwhile: 1.5 s
// in test 47), SurfaceFlinger adds the monitor and layer stack 0 moves to it. look() at each dock look
// says whether any of the three changed; the overlay then tells nano-rescue for kDockSettleMs that the
// display is changing (NanoRescueShm.h markDisplayChange), so the wait is not taken for a stall. The
// first look is no change.
constexpr int64_t kDockSettleMs = 15000;

class DockSettle {
public:
    bool look(bool isDocked, bool dpLink, bool dpAltMode) {
        const int s = (isDocked ? 1 : 0) | (dpLink ? 2 : 0) | (dpAltMode ? 4 : 0);
        const bool change = state_ >= 0 && s != state_;
        state_ = s;
        return change;
    }

private:
    int state_ = -1;
};

// Whether the USB-C partner has the DisplayPort alternate mode, for system_server (dockghost52, owner
// build 51 finding). The vendor composer sends no hotplug-out for a dock unplugged while the Cube
// sleeps, so the platform keeps the monitor; this flag, which reads 0 at once on the unplug while the DRM
// connector's status still reads "connected" (its driver is suspended), is how LocalDisplayAdapter
// learns the monitor is gone (GammaosDockGhost.java has the rules and the debounce). Published only
// when it changes, as "2@ms", "1@ms" or "0@ms" (2: the alternate mode with a DisplayPort connector
// reading connected, a monitor on it; 1: the alternate mode alone, a dock with no monitor; system_server
// adds a gone monitor back only on 2, review 52): ms is when it took the value, on the boot clock (which runs
// while the SoC sleeps; the steady clock does not). A Nano's first look always publishes it, so a stale
// value from a Nano that ended is replaced; what that Nano knew of a lost monitor is taken over from the
// value (carryOn). Not published as "unknown" ever: no value, no action.
constexpr const char* kDpAltProp = "sys.gammaos.dock.dpalt";

inline std::string dpAltValue(bool altMode, int64_t sinceBootMs, bool monitor = false) {
    return std::string(!altMode ? "0@" : monitor ? "2@" : "1@") + std::to_string(sinceBootMs);
}

class DpAltFlag {
public:
    // Before the first look: what kDpAltProp says, from the Nano before this one ("" when none was: a
    // boot). After "0" or "1" that Nano counted no monitor, so a connector that reads connected may be the
    // cached status of the one that went (look), and is not believed until it has read disconnected.
    // Without it, a game's start or a restart of Nano after the dock came back alone said "2", and the
    // gone monitor was added again.
    void carryOn(const char* before) {
        if (before && (before[0] == '0' || before[0] == '1') && before[1] == '@') lost_ = true;
    }
    // The value to publish at this look (BOOT_MS: now, on the boot clock), or "" when it is already
    // what was published.
    // CONNECTED: a DisplayPort connector reads connected. It counts as a monitor (2) only with the
    // alternate mode, and after a loss of the alternate mode only once the connector has read disconnected
    // since: its status is cached, and after a dock unplugged while the Cube slept it reads connected for
    // minutes (dockghost52-1), so a dock plugged back in alone would look like one with a monitor and bring
    // the gone monitor back (review 52).
    std::string look(bool altMode, int64_t bootMs, bool connected = false) {
        if (!altMode && state_ != 0) {   // the alternate mode lost, or not there at the first look
            lost_ = true;
            offSeen_ = false;
        }
        if (!connected) offSeen_ = true;
        const bool monitor = altMode && connected && (!lost_ || offSeen_);
        if (monitor) lost_ = false;
        const int s = !altMode ? 0 : monitor ? 2 : 1;
        if (state_ != s) {
            state_ = s;
            sinceMs_ = bootMs;
            said_ = false;
        }
        if (said_) return std::string();
        said_ = true;
        return dpAltValue(altMode, sinceMs_, monitor);
    }
    // The value look() gave could not be set: the next look gives it again, with the time it had.
    void notSet() { said_ = false; }

private:
    int state_ = -1;
    int64_t sinceMs_ = 0;    // when it took that state (the boot clock)
    bool said_ = false;      // look() gave it to be published
    bool lost_ = false;      // the alternate mode went away and no monitor was counted since
    bool offSeen_ = false;   // the connector read disconnected since then
};

// An input event that wakes a docked Cube: a key or button press (not a touch or a pen), or a d-pad
// hat pushed. Sticks never do (they drift). Undocked, only the power button and the lid wake it.
bool dockWakeInput(int type, int code, int value, bool isDocked);

}  // namespace usbguard
}  // namespace android
