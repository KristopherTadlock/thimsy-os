// GammaOS Nano: the USB mode, kept up in the background. Thimsy always uses File Transfer (MTP); the
// mode setters stay for the other modes the code supports (usbModeProp picks the mode).
//
// Whichever nano process is running (the home, or the resident overlay while an app
// is up) applies it every time a computer is connected and keeps it up while the cable stays in;
// Android resets the gadget on every unplug, so each plug-in applies it again.
//
// The mode applied since the cable went in is kept in sys.gammaos.nano.usb_applied, so the overlay
// that takes over from the home when a game starts does not apply it again (re-enumerating USB under
// a transfer in progress).
//
// File Transfer is applied as a "rejig" (functions none, then mtp). A plain switch to mtp links the
// function but does not reliably start MtpService (measured on the RG DS Plus: the function appeared,
// the service count stayed 0); the none -> mtp toggle re-fires the USB_STATE broadcast that makes
// MtpReceiver start MtpService, and it does so even when the host process was reaped earlier (the
// broadcast re-launches it). The host is the process that runs MtpServer: on the RG Cube the MTP
// app's, android.process.media; on other builds the MediaProvider module (usbguard::pickMtpHost).
// After each rejig the host is pinned at oom_score_adj -1000, which keeps the kernel's OOM killer off
// it while MTP is on (lmkd picks its victims from the adj ActivityManager registered, 100 while the
// MTP host is bound, not from this file: the binding is what keeps lmkd off it), and a watchdog
// re-rejigs if the process or the function disappears anyway.
//
// USB presence is read from /sys/class/power_supply/usb/online (nanoplat::Power::usbOnline and
// supplies, W37-storage: the firmware reads that node, Linux its mainline supplies by type);
// sys.usb.state is empty on this device so it is never used for that. The flag blips (the charger manager typing the charger again,
// a charge step), so a plug change counts only once it holds (NanoUsbGuard.h).
//
// A copy keeps the Cube up: while a computer moves files over MTP, the screen timeout waits, the
// clocks stay up with the screen off and the nano_mtp wakelock holds off suspend (mtpActivityTick).
// A copy to the Cube that stops for good is ended by setting the functions up again, and Nano's card
// scans wait while a computer writes (NanoUsbGuard.h: Stall, Writing).
//
// Docked, the Cube is the USB host and has no gadget: nothing is applied then, nor in a data role
// swap (usbguard::DeviceRole). A dock or monitor plugged in while asleep wakes the Cube, and asleep
// on a dock a controller does (dockTick, enterDrmSleep). A dock that gives no picture or no charge
// because its charger was not in first gets a notice saying so (noticeTick). It stays on the Cube's
// own screen until it is closed or no longer true (dockNoticeTick). With no gadget, adbd's USB side
// waits, so init no longer sets the gadget up again every second (adbUsbTick).
//
// The process that holds the USB-C lock also sizes the kernel's write buffer for the storage being
// written (NanoWriteBuffer.h; writeBufferLoop, on a thread of its own): 32 MB while nothing is
// written, scaled per device while something is, so a computer's copy to a slow card no longer
// holds every other write to it (a game's save, Nano's gamelists) for a minute.

#define LOG_TAG "GammaOSNano"

#include "NanoMenu.h"
#include "NanoDisplayTarget.h"   // the panel for a dock notice (panelForNotice)
#include "NanoI18n.h"    // trDyn() runtime translation of the messages
#include "NanoMenuShaders.h"     // FONT_CHAR_H
#include "NanoPlatform.h"        // nanoplat: Power's charger reads, Display's dock-notice ask
#include "NanoTypec.h"
#include "NanoUsbGuard.h"
#include "NanoWriteBuffer.h"
#include "platform/seams/DeviceInfo.h"   // writeBufferMounts (CU-W40-C1)
#include "platform/seams/WriteBuffer.h"   // setting the cap (CU-W40-D8-6)
#include "platform/seams/UsbTransfer.h"  // who sets the gadget up (CU-W40-D8-2)

#include <binder/IServiceManager.h>
#include <cutils/properties.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <unistd.h>
#include <sys/file.h>
#include <sys/sysmacros.h>
#include <sched.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>
#include <vector>
#include <utils/String16.h>
#include <utils/Log.h>

namespace android {

namespace {

int64_t mtpNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool readSmallFile(const char* path, std::string& out) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[256]; ssize_t n = read(fd, buf, sizeof(buf) - 1); close(fd);
    if (n <= 0) return false;
    buf[n] = 0; out.assign(buf);
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return true;
}

bool writeSmallFile(const char* path, const char* val) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = write(fd, val, strlen(val)); close(fd);
    return n == (ssize_t)strlen(val);
}

// The gadget controller's state is one of states ("configured", "suspended", ...).
bool udcStateIs(std::initializer_list<const char*> states) {
    DIR* d = opendir("/sys/class/udc"); if (!d) return false;
    bool on = false;
    std::string s;
    while (dirent* e = on ? nullptr : readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string p = std::string("/sys/class/udc/") + e->d_name + "/state";
        if (readSmallFile(p.c_str(), s))
            for (const char* st : states) if (s == st) on = true;
    }
    closedir(d);
    return on;
}

// A USB host may be connected. The charger supply's online flag flips with the cable on this device
// (the charger manager sets it for a computer's port; a wall charger sets ac instead). It blips, so
// usbModeTick debounces it (usbguard::Cable).
bool mtpUsbOnline() {
    if (nanoplat::get().power->usbOnline()) return true;
    // Fall back to the gadget controller's own state when the supply node is missing.
    return udcStateIs({"configured"});
}

// The ffs.mtp function is linked into the active gadget configuration. The link's name depends on the
// device's USB init script (AOSP "function0", Unisoc "f1"), so any link pointing at ffs.mtp counts.
bool mtpFunctionLinked() {
    DIR* d = opendir("/config/usb_gadget/g1/configs/b.1"); if (!d) return false;
    bool linked = false;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] == '.') continue;
        std::string p = std::string("/config/usb_gadget/g1/configs/b.1/") + e->d_name;
        char tgt[256]; ssize_t n = readlink(p.c_str(), tgt, sizeof(tgt) - 1);
        if (n > 0) { tgt[n] = 0; if (strstr(tgt, "ffs.mtp")) { linked = true; break; } }
    }
    closedir(d);
    return linked;
}

// The name a process runs under (the first string of /proc/<pid>/cmdline) into buf; false when the
// process is gone or has none (a kernel thread).
bool procName(int pid, char* buf, size_t size) {
    if (pid <= 0 || size < 2) return false;
    char p[64]; snprintf(p, sizeof p, "/proc/%d/cmdline", pid);
    int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) return false;
    ssize_t n = read(fd, buf, size - 1); close(fd);
    if (n <= 0) return false;
    buf[n] = 0;
    return true;
}

// The process has one of the MTP function's data endpoints open (usbguard::isMtpEndpoint). Read-only:
// the links of its open files.
bool mtpHoldsEndpoints(int pid) {
    char dir[64]; snprintf(dir, sizeof dir, "/proc/%d/fd", pid);
    DIR* d = opendir(dir); if (!d) return false;
    bool holds = false;
    char p[96], tgt[256];
    while (dirent* e = holds ? nullptr : readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        const ssize_t n = readlink(p, tgt, sizeof(tgt) - 1);
        if (n <= 0) continue;
        tgt[n] = 0;
        if (usbguard::isMtpEndpoint(tgt)) holds = true;
    }
    closedir(d);
    return holds;
}

// The process that runs MTP's server (usbguard::pickMtpHost), 0 none. byEndpoints: it has the MTP
// function's endpoints open (else it stands in by its name: MtpServer has not opened them yet).
struct MtpHost {
    int pid = 0;
    bool byEndpoints = false;
    std::string name;
};

// One look for the MTP host: the processes with a host's name, and whether each has the endpoints
// open. With scanAll, when none of those has them, every other process's open files are read until
// one has (*scanned then). A scan of /proc's names, and the open files of a few processes; with
// scanAll a few thousand links at most.
MtpHost mtpFindHost(bool scanAll, bool* scanned) {
    *scanned = false;
    MtpHost h;
    DIR* d = opendir("/proc");
    if (!d) return h;
    std::vector<usbguard::HostCandidate> found;
    std::vector<int> others;
    char name[128];
    const int self = getpid();
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        const int pid = atoi(e->d_name);
        if (!procName(pid, name, sizeof name)) continue;
        if (strcmp(name, usbguard::kMtpAppProcess) == 0 || strcmp(name, usbguard::kMediaModuleProcess) == 0) {
            usbguard::HostCandidate c;
            c.pid = pid;
            c.name = name;
            c.endpoints = mtpHoldsEndpoints(pid);
            found.push_back(c);
        } else if (scanAll && pid != self) {
            others.push_back(pid);
        }
    }
    closedir(d);
    bool any = false;
    for (const usbguard::HostCandidate& c : found) any = any || c.endpoints;
    if (scanAll && !any) {
        *scanned = true;
        for (const int pid : others) {
            if (!mtpHoldsEndpoints(pid)) continue;
            usbguard::HostCandidate c;
            c.pid = pid;
            c.endpoints = true;
            if (procName(pid, name, sizeof name)) c.name = name;
            found.push_back(c);
            break;
        }
    }
    h.pid = usbguard::pickMtpHost(found);
    for (const usbguard::HostCandidate& c : found)
        if (c.pid == h.pid) {
            h.byEndpoints = c.endpoints;
            h.name = c.name;
        }
    return h;
}

// The MTP host found by name only, without the full scan (the apply worker and the watchdog).
MtpHost mtpFindHost() {
    bool scanned = false;
    return mtpFindHost(false, &scanned);
}

// The process still runs under the name it had when it was found as the host (not ended, its pid
// not used again by another process).
bool mtpSameHost(int pid, const std::string& name) {
    char now[128];
    return pid > 0 && procName(pid, now, sizeof now) && name == now;
}

// Android's app freezer froze the process (its cgroup's cgroup.freeze is 1). A frozen MTP host
// answers nothing until it is thawed. Read-only, for the log.
bool mtpHostFrozen(int pid) {
    char p[64], buf[512];
    snprintf(p, sizeof p, "/proc/%d/cgroup", pid);
    int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) return false;
    ssize_t n = read(fd, buf, sizeof(buf) - 1); close(fd);
    if (n <= 0) return false;
    buf[n] = 0;
    const std::string path = usbguard::cgroupV2Path(buf);
    std::string v;
    return !path.empty() && readSmallFile(("/sys/fs/cgroup" + path + "/cgroup.freeze").c_str(), v) && v == "1";
}

// A whole small /proc file (a stat line, meminfo) into buf; false when unreadable, and errno then
// says why (the open's or the read's; 0 for an empty file).
bool readProcFile(const char* path, char* buf, size_t size) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    size_t got = 0;
    int err = 0;
    while (got + 1 < size) {
        const ssize_t n = read(fd, buf + got, size - 1 - got);
        if (n < 0) err = errno;
        if (n <= 0) break;
        got += (size_t)n;
    }
    close(fd);
    buf[got] = 0;
    if (got == 0) errno = err;
    return got > 0;
}

// MTP's threads in the host process (usbguard::isMtpThread, or the platform responder's
// usbguard::isResponderThread; the threads of the other work there are skipped after their name),
// with their counts from /proc/<pid>/task/<tid>/io, and whether one of them waits on storage
// (state D: a write the card has not taken yet, a FUSE request). False when the task list is
// unreadable. *refused (when asked for): the kernel refused the counts of one of them
// (usbguard::countsRefused), which is not a thread that ended meanwhile: what it moved is unknown.
bool mtpThreads(int pid, std::vector<usbguard::ThreadIo>& out, bool* waiting,
                bool (*counts)(const char*) = usbguard::isMtpThread, bool* refused = nullptr) {
    out.clear();
    *waiting = false;
    if (refused) *refused = false;
    char p[96];
    snprintf(p, sizeof p, "/proc/%d/task", pid);
    DIR* d = opendir(p);
    if (!d) return false;
    char buf[1024];
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(p, sizeof p, "/proc/%d/task/%s/comm", pid, e->d_name);
        if (!readProcFile(p, buf, sizeof buf)) continue;
        buf[strcspn(buf, "\n")] = 0;
        if (!counts(buf)) continue;
        usbguard::ThreadIo t;
        t.tid = atoi(e->d_name);
        t.comm = buf;
        snprintf(p, sizeof p, "/proc/%d/task/%s/io", pid, e->d_name);
        if (!readProcFile(p, buf, sizeof buf)) {   // ended meanwhile, or refused
            if (refused && usbguard::countsRefused(errno)) *refused = true;
            continue;
        }
        const char* r = strstr(buf, "rchar: ");
        const char* w = strstr(buf, "wchar: ");
        if (!r || !w) continue;
        t.rchar = strtoll(r + 7, nullptr, 10);
        t.wchar = strtoll(w + 7, nullptr, 10);
        out.push_back(t);
        snprintf(p, sizeof p, "/proc/%d/task/%s/stat", pid, e->d_name);
        if (readProcFile(p, buf, sizeof buf) && usbguard::statState(buf) == 'D') *waiting = true;
    }
    closedir(d);
    return true;
}

// The MTP host still taking data to storage (usbguard::storagePending): an MTP thread waits on it
// (mtpThreads), the kernel still has a lot to write back, or the device the copy goes to is busy
// (NanoMenu::mtpStorageBusy). A slow card looks like that, a stuck transfer does not.
bool mtpStoragePending(bool threadWaiting, bool storageBusy, bool devsKnown) {
    if (threadWaiting || storageBusy) return true;
    if (devsKnown) return false;   // the backlog is the whole system's (usbguard::storagePending)
    char mem[4096];
    const int64_t kb = readProcFile("/proc/meminfo", mem, sizeof mem) ? usbguard::meminfoPendingKb(mem) : -1;
    return usbguard::storagePending(threadWaiting, kb, storageBusy, devsKnown);
}

// A storage device the write buffer is sized for: its number (st_dev), where it is mounted, its
// kind, its name below /sys/dev/block, its stat file (and its disk's, for a partition) and its
// inflight file.
struct WbufDisk {
    uint64_t dev = 0;
    writebuf::Kind kind = writebuf::Kind::Removable;
    std::string where, name, stat, parentStat, inflight;
};

// The storage devices: the device's own storage, then every card or drive, as the platform lists their
// mounts (DeviceInfo.h writeBufferMounts; Android: /data, then every volume vold mounts below
// /mnt/media_rw or /mnt/expand), on any device: nothing names mmcblk1 or sda. Each by the st_dev
// of its mount's root, so a dm device behind /data (metadata encryption) is measured as itself (its
// stat has io_ticks) and a card as its partition. A mount with no block device (FUSE, tmpfs: major
// 0, such as a mount point vold made but has not mounted yet) is left out. Only stat() of mount roots
// and sysfs reads: nothing here waits on a busy card.
std::vector<WbufDisk> wbufFindDisks() {
    std::vector<WbufDisk> out;
    auto add = [&out](const std::string& where, writebuf::Kind kind) {
        struct stat st;
        if (stat(where.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || major(st.st_dev) == 0) return;
        for (const WbufDisk& d : out)
            if (d.dev == (uint64_t)st.st_dev) return;
        char sys[64];
        snprintf(sys, sizeof sys, "/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
        WbufDisk d;
        d.dev = st.st_dev;
        d.kind = kind;
        d.where = where;
        d.stat = std::string(sys) + "/stat";
        if (access(d.stat.c_str(), R_OK) != 0) return;
        // Reads and writes in flight apart (the stat file's field 9 sums them): only writes keep a
        // device counted as written (writebuf::Device::written). The partition's own, kept by 5.4.
        d.inflight = std::string(sys) + "/inflight";
        char link[256];
        const ssize_t n = readlink(sys, link, sizeof link - 1);
        if (n > 0) {
            link[n] = 0;
            const char* base = strrchr(link, '/');
            d.name = base ? base + 1 : link;
        } else {
            d.name = sys + strlen("/sys/dev/block/");
        }
        // A partition (mmcblk1p1, sda1): its disk is the folder above, read only if the partition's
        // own io_ticks never move (writebuf::Device::parentWanted).
        if (access((std::string(sys) + "/partition").c_str(), F_OK) == 0) d.parentStat = std::string(sys) + "/../stat";
        out.push_back(d);
    };
    for (const nanoseam::deviceinfo::BlockMount& m : nanoseam::deviceinfo::writeBufferMounts())
        add(m.path, m.removable ? writebuf::Kind::Removable : writebuf::Kind::Internal);
    return out;
}

// "dm-5 (/data), mmcblk1p1 (/mnt/media_rw/1234-ABCD)", for the log.
std::string wbufNames(const std::vector<WbufDisk>& disks) {
    std::string s;
    for (const WbufDisk& d : disks) s += (s.empty() ? "" : ", ") + d.name + " (" + d.where + ")";
    return s.empty() ? std::string("no storage device") : s;
}

bool wbufReadStat(const std::string& path, writebuf::DiskStat& out) {
    char buf[256];
    return readProcFile(path.c_str(), buf, sizeof buf) && writebuf::parseDiskStat(buf, out);
}

// Writes in flight (writebuf::parseInflight); left at -1 when the file cannot be read, and then only
// the write rate counts.
void wbufReadInflight(const std::string& path, writebuf::DiskStat& out) {
    char buf[64];
    if (!path.empty() && readProcFile(path.c_str(), buf, sizeof buf)) writebuf::parseInflight(buf, out);
}

// The write buffer's cap: vm.dirty_bytes, and half of it before the kernel writes back, set by the
// platform (platform/seams/WriteBuffer.h: Android writes both itself, in NanoWriteBufferCap.h's order;
// Linux asks the session, which runs as root).
bool wbufSetCap(int64_t cap, int64_t was) { return nanoseam::writebuffer::setCap(cap, was); }

// The storage files the MTP host has open for writing (the file a computer sends goes there), looked
// at below FUSE only (usbguard::storageLookPath): a stat of a FUSE file could wait on a stuck FUSE
// daemon. The MTP app's process (android.process.media) has FUSE at /storage, so a /storage/... link
// is looked at by its path below FUSE (/data/media/<user>/..., /mnt/media_rw/<volume>/...), the same
// file the MediaProvider module's /storage names. A link that is below FUSE already is looked at
// through the fd link, which walks no path. Read-only, from /proc: the fd links, their flags, and
// the files' sizes and times. *unread: one of them, or the list, could not be looked at
// (usbguard::lookFailed), so a file that is not listed may still be open.
std::vector<usbguard::OpenFile> mtpHostWriteFiles(int pid, bool* unread) {
    std::vector<usbguard::OpenFile> out;
    *unread = false;
    char dir[64];
    snprintf(dir, sizeof dir, "/proc/%d/fd", pid);
    DIR* d = opendir(dir);
    if (!d) {
        *unread = usbguard::lookFailed(errno);
        return out;
    }
    struct timespec wall = {};
    clock_gettime(CLOCK_REALTIME, &wall);
    const int64_t nowMs = (int64_t)wall.tv_sec * 1000 + wall.tv_nsec / 1000000;
    char p[96], tgt[4096], info[512];   // tgt: a long name in Japanese alone can take 765 bytes
    std::string lower;
    while (dirent* e = readdir(d)) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        const ssize_t n = readlink(p, tgt, sizeof(tgt) - 1);
        if (n < 0 && usbguard::lookFailed(errno)) *unread = true;
        if (n <= 0 || n >= (ssize_t)sizeof(tgt) - 1) continue;   // none, or cut short
        tgt[n] = 0;
        if (!usbguard::storageLookPath(tgt, lower)) continue;
        char ip[96];
        snprintf(ip, sizeof ip, "/proc/%d/fdinfo/%s", pid, e->d_name);
        if (!readProcFile(ip, info, sizeof info)) {
            if (usbguard::lookFailed(errno)) *unread = true;
            continue;
        }
        const char* fl = strstr(info, "flags:");
        if (!fl || (strtol(fl + 6, nullptr, 8) & O_ACCMODE) == O_RDONLY) continue;
        struct stat st;
        if (stat(lower.empty() ? p : lower.c_str(), &st) != 0) {
            if (usbguard::lookFailed(errno)) *unread = true;
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        usbguard::OpenFile f;
        f.key = ((uint64_t)st.st_dev << 40) ^ (uint64_t)st.st_ino;
        f.dev = st.st_dev;
        f.size = st.st_size;
        const int64_t mtimeMs = (int64_t)st.st_mtim.tv_sec * 1000 + st.st_mtim.tv_nsec / 1000000;
        f.ageMs = nowMs > mtimeMs ? nowMs - mtimeMs : 0;
        out.push_back(f);
    }
    closedir(d);
    return out;
}

// Pin (or restore) the MTP host's OOM priority. -1000 is OOM_SCORE_ADJ_MIN: the kernel's OOM killer
// will not reap it. lmkd will not either while ActivityManager keeps it bound (adj 100): lmkd uses the
// adj ActivityManager registered with it (LMK_PROCPRIO), not this file. ActivityManager writes the
// file again only when its computed adj changes (OomAdjuster: curAdj != setAdj), so the -1000
// normally stays while the binding holds. NanoMenu::mtpPinHost keeps the value it had before.
constexpr int kPinnedAdj = -1000;
constexpr int kPersistentAdj = -700;   // what the framework gives a persistent process
void mtpSetHostAdj(int pid, int adj) {
    if (pid <= 0) return;
    char p[64], v[16];
    snprintf(p, sizeof p, "/proc/%d/oom_score_adj", pid);
    snprintf(v, sizeof v, "%d", adj);
    writeSmallFile(p, v);
}

// The process's OOM priority now; false when unreadable.
bool mtpHostAdj(int pid, int* adj) {
    if (pid <= 0) return false;
    char p[64];
    snprintf(p, sizeof p, "/proc/%d/oom_score_adj", pid);
    std::string v;
    if (!readSmallFile(p, v) || v.empty()) return false;
    char* end = nullptr;
    const long a = strtol(v.c_str(), &end, 10);
    if (!end || *end) return false;
    *adj = (int)a;
    return true;
}

// File Transfer whenever a computer is connected. Thimsy has no USB Settings row, so a mode stored by
// an older build (persist.gammaos.nano.usb_mode) is not kept.
std::string usbModeProp() {
    return "mtp";
}

std::string usbAppliedProp() {
    char v[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.usb_applied", v, "");
    return v;
}

// The gadget controller is registered. dwc3 takes it away while the port is the USB host (docked),
// and writing its name to the gadget then fails ("No such device"). No udc class at all (another
// kind of controller): taken as there.
bool udcPresent() {
    DIR* d = opendir("/sys/class/udc");
    if (!d) return true;
    bool any = false;
    while (dirent* e = any ? nullptr : readdir(d))
        if (e->d_name[0] != '.') any = true;
    closedir(d);
    return any;
}

// A USB-C port that negotiates (USB PD) has a partner and is the USB host: docked, a hub, or a dock
// swapping the data role. The PMIC's port (no PD) is not asked: only the PD one swaps roles.
bool typecHostPartner() {
    bool host = false;
    std::string s;
    if (DIR* d = opendir(typec::kClass)) {
        while (dirent* e = host ? nullptr : readdir(d)) {
            const std::string n = e->d_name;
            if (n.compare(0, 4, "port") != 0 || n.find('-') != std::string::npos) continue;
            const std::string base = std::string(typec::kClass) + "/" + n;
            if (!readSmallFile((base + "/usb_power_delivery_revision").c_str(), s) || atof(s.c_str()) <= 0.0) continue;
            if (access((base + "-partner").c_str(), F_OK) != 0) continue;
            if (readSmallFile((base + "/data_role").c_str(), s) && typec::current(s) == "host") host = true;
        }
        closedir(d);
    }
    return host;
}

}  // namespace

std::string NanoMenu::usbMode() const { return usbModeProp(); }

// USB Settings: store the mode (usbModeTick applies it at once when a computer is connected).
void NanoMenu::setUsbMode(const std::string& mode) {
    const std::string m = mode.empty() ? std::string("none") : mode;
    // Where the platform owns the gadget (Linux: thimsy-session), File Transfer is asked of it; it
    // keeps a connection that is up (platform/seams/UsbTransfer.h).
    if (!nanoseam::usbtransfer::nanoSetsGadget() && m == "mtp") nanoseam::usbtransfer::ensureOn();
    property_set("persist.gammaos.nano.usb_mode", m.c_str());
    // Asked for while it counts as set up, but no process has MTP's endpoints open: the computer sees
    // nothing, so it is set up again. Never under a transfer.
    if (nanoseam::usbtransfer::nanoSetsGadget() && m == "mtp" && usbAppliedProp() == m && mUsbOnline &&
        !mUsbApplying && !property_get_bool("sys.gammaos.nano.mtp_active", false)) {
        bool scanned = false;
        if (!mtpFindHost(true, &scanned).byEndpoints) property_set("sys.gammaos.nano.usb_applied", "");
    }
    mUsbLastApplyMs = 0;   // apply it now, not after a failed attempt's back-off
    mUsbApplyFails = 0;
    if (m == "mtp")
        showXmbMessage(trDyn("USB: File Transfer (MTP)"), trDyn("A connected computer sees the storage"), 240);
    else if (m == "ptp")
        showXmbMessage(trDyn("USB: Photo Transfer (PTP)"), trDyn("A connected computer sees the photos"), 240);
    else if (m == "rndis")
        showXmbMessage(trDyn("USB: USB Ethernet (RNDIS)"), trDyn("Shares the network with a connected computer"), 240);
    else
        showXmbMessage(trDyn("USB: Charging Only"), trDyn("File transfer is switched off"), 240);
    mDisplayDirty = true;
}

// Apply a mode on a detached worker; never two at once.
void NanoMenu::usbApplyAsync(const std::string& mode) {
    if (mUsbApplying.exchange(true)) return;
    ALOGI("usb: applying %s", mode.c_str());
    const int plugGen = mUsbPlugGen;
    std::thread([this, running = mWorkerExit.enter(), mode, plugGen] {
        nanoThreadNormalPriority();   // the commands inherit it
        // A command that hangs would hold every later one up: it is ended after 30 s.
        auto usb = [](const std::string& what) {
            return system(("timeout -s KILL 30 gammaos-net usb " + what + " 2>/dev/null").c_str()) == 0;
        };
        bool ok = true;
        int hostPid = 0;
        if (mode == "mtp") {
            ok = false;
            // Not once the port turns USB host (a dock swapping roles): there is no gadget to set up.
            for (int attempt = 0; attempt < 3 && !ok && !mWorkerExit.quitting() &&
                                  mUsbOnline && mUsbRoleOk && usbModeProp() == mode; attempt++) {
                // Drop the transfer function first so the switch back to mtp is a real state change
                // (a switch that only adds mtp on top of the same state does not start MtpService).
                usb("none");
                if (!mWorkerExit.pauseMs(1500)) return;   // Nano ends; the next one sets it up
                usb("mtp");
                // The gadget re-enumerates and MtpReceiver launches MtpService; give it up to ~10 s,
                // polling for both the linked function and a live host process (mtpFindHost).
                for (int i = 0; i < 40 && mUsbOnline && mUsbRoleOk; i++) {
                    if (!mWorkerExit.pauseMs(250)) return;
                    const int pid = mtpFindHost().pid;
                    if (pid > 0 && mtpFunctionLinked()) {
                        hostPid = pid; ok = true; break;
                    }
                }
                if (!ok) ALOGW("usb: mtp attempt %d did not bring MTP up", attempt + 1);
            }
        } else if (mUsbRoleOk) {
            ok = usb(mode);
        } else {
            ok = false;
        }
        if (!ok && mWorkerExit.quitting()) return;
        // The host pinned while MTP is up; one pinned before and no longer the host is handed back.
        mtpPinHost(hostPid);
        // Only a mode that took, and only for the connection it was applied on: an unplug while this
        // ran reset the gadget again.
        if (ok && plugGen == mUsbPlugGen) property_set("sys.gammaos.nano.usb_applied", mode.c_str());
        // A plug that changed meanwhile starts over; a port that turned host is no failure of the setup.
        if (ok || plugGen != mUsbPlugGen) mUsbApplyFails = 0;
        else if (mUsbRoleOk) mUsbApplyFails++;
        mUsbLastApplyMs = mtpNowMs();
        mUsbApplying = false;
        ALOGI("usb: %s %s", mode.c_str(), ok ? "applied" : "could not be applied");
    }).detach();
}

// Pin the MTP host at -1000 (pid 0: no host). A host pinned before that is no longer the host gets
// back the priority it had before the pin, but only while it is still at -1000 (a restarted host is
// already the framework's to manage). The apply worker and the watchdog call it, never at once (the
// watchdog waits while a mode is applied).
void NanoMenu::mtpPinHost(int pid) {
    const int prev = mMtpMediaPid.load();
    int adj = 0;
    if (prev > 0 && prev != pid && mtpHostAdj(prev, &adj) && adj == kPinnedAdj)
        mtpSetHostAdj(prev, mMtpMediaAdj.load());
    if (pid > 0) {
        // The value before the pin; not known when it is pinned already (a Nano that ended pinned it).
        if (pid != prev) mMtpMediaAdj = mtpHostAdj(pid, &adj) && adj != kPinnedAdj ? adj : kPersistentAdj;
        mtpSetHostAdj(pid, kPinnedAdj);
    }
    mMtpMediaPid = pid;
}

// The USB-C port's power role for a monitor (NanoTypec.cpp), checked twice a second by whichever
// Nano process holds the lock, so the home and the overlay never both write the port. The state is
// in sys.gammaos.nano.typec, so the process that takes the lock over carries on with it.
namespace {

std::vector<typec::PortInfo> typecPorts() {
    std::vector<typec::PortInfo> out;
    DIR* d = opendir(typec::kClass);
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        const std::string n = e->d_name;
        if (n.compare(0, 4, "port") != 0 || n.find('-') != std::string::npos) continue;   // not a partner or cable
        typec::PortInfo p;
        p.name = n;
        const std::string base = std::string(typec::kClass) + "/" + n;
        struct stat st;
        p.typeWritable = stat((base + "/port_type").c_str(), &st) == 0 && (st.st_mode & S_IWUSR);
        readSmallFile((base + "/usb_power_delivery_revision").c_str(), p.pdRevision);
        out.push_back(p);
    }
    closedir(d);
    return out;
}

// A directory's entries whose names start with prefix.
std::vector<std::string> dirEntries(const std::string& dir, const std::string& prefix) {
    std::vector<std::string> out;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d))
            if (strncmp(e->d_name, prefix.c_str(), prefix.size()) == 0) out.push_back(e->d_name);
        closedir(d);
    }
    return out;
}

// One of dir's prefix* entries has a DisplayPort alternate mode (svid ff01); with displayOnly, one
// that can show a picture (its mode VDO says UFP_D: bit 0 of the port capability), not only send one.
bool hasDpAltMode(const std::string& dir, const std::string& prefix, bool displayOnly) {
    std::string s;
    for (const auto& n : dirEntries(dir, prefix)) {
        if (!readSmallFile((dir + "/" + n + "/svid").c_str(), s) || s != "ff01") continue;
        if (!displayOnly) return true;
        if (readSmallFile((dir + "/" + n + "/vdo").c_str(), s) && (strtoul(s.c_str(), nullptr, 16) & 1)) return true;
    }
    return false;
}

// A DisplayPort connector has a monitor (its hot-plug line is up).
bool dpConnected() {
    std::string s;
    for (const auto& n : dirEntries("/sys/class/drm", "card"))
        if (n.find("-DP-") != std::string::npos &&
            readSmallFile(("/sys/class/drm/" + n + "/status").c_str(), s) && s == "connected")
            return true;
    return false;
}

// One of dir's prefix* entries is a DisplayPort alternate mode that is entered and set up for
// DisplayPort (typec::dpModeConfigured).
bool dpConfigured(const std::string& dir, const std::string& prefix) {
    std::string s, active, conf;
    for (const auto& n : dirEntries(dir, prefix)) {
        const std::string mode = dir + "/" + n;
        if (!readSmallFile((mode + "/svid").c_str(), s) || s != "ff01") continue;
        if (!readSmallFile((mode + "/active").c_str(), active)) continue;
        if (!readSmallFile((mode + "/displayport/configuration").c_str(), conf)) conf.clear();
        if (typec::dpModeConfigured(active, conf)) return true;
    }
    return false;
}

// A USB hub is enumerated on a host controller (a dock's): a device (not a root hub "usbN", not an
// interface "1-1:1.0") whose class is 09.
bool usbHubPresent() {
    bool hub = false;
    std::string s;
    if (DIR* d = opendir("/sys/bus/usb/devices")) {
        while (dirent* e = hub ? nullptr : readdir(d)) {
            const std::string n = e->d_name;
            if (n[0] == '.' || n.compare(0, 3, "usb") == 0 || n.find(':') != std::string::npos) continue;
            if (readSmallFile(("/sys/bus/usb/devices/" + n + "/bDeviceClass").c_str(), s) && s == "09") hub = true;
        }
        closedir(d);
    }
    return hub;
}

// The power-role swap is on: the PD port's own device tree node (its parent device's) has the flag
// the dock device tree's stage 1c adds (build.sh PR_SWAP=1). Read-only; an installer that writes a
// dtbo without it turns Nano's part off with it.
bool swapEnabled(const std::string& port) {
    return access((port + "/device/of_node/" + typec::kSwapFlag).c_str(), F_OK) == 0;
}

// An adb connection over the network (adbd's TCP port, 5555 unless set): a role change restarts
// adbd and would end it.
bool adbOverNetwork() {
    char p[PROPERTY_VALUE_MAX] = {};
    property_get("service.adb.tcp.port", p, "0");
    const int port = atoi(p) > 0 ? atoi(p) : 5555;
    for (const char* table : {"/proc/net/tcp", "/proc/net/tcp6"}) {
        const int fd = open(table, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        std::string text;
        char buf[4096];
        ssize_t n;
        while ((n = read(fd, buf, sizeof buf)) > 0 && text.size() < (1u << 20)) text.append(buf, n);
        close(fd);
        if (typec::adbConnected(text, port)) return true;
    }
    return false;
}

}  // namespace

// On a thread of its own, at normal priority: the render loop parks (DRM sleep) and
// runs at real-time priority, neither of which suits sysfs polling and starting a service. Started early
// in readyToRun, before the startup's card reads (a computer's copy can hold them for minutes, and a
// restarted Nano must take the MTP watch and its wakelock over at once); the render loop's call is
// for a start that skipped it.
void NanoMenu::typecStart() {
    if (mTypecThreadStarted) return;
    mTypecThreadStarted = true;
    std::thread([this, running = mWorkerExit.enter()] {
        sched_param sp = {};
        pthread_setschedparam(pthread_self(), SCHED_OTHER, &sp);
        setpriority(PRIO_PROCESS, gettid(), 10);
        for (;;) {
            typecTick();
            mtpActivityTick();
            dockTick();
            adbUsbTick();
            if (!mWorkerExit.pauseMs(500)) return;   // ~NanoMenu: the ticks use its members
        }
    }).detach();
}

void NanoMenu::typecTick() {
    const int64_t now = mtpNowMs();
    if (!mTypecBootDone) {   // not while the boot is still bringing USB up
        char bc[PROPERTY_VALUE_MAX] = {};
        property_get("sys.boot_completed", bc, "0");
        if (bc[0] != '1') return;
        mTypecBootDone = true;
        mTypecBootMs = now;
    }
    if (mTypecLockFd < 0) {
        if (mTypecLockTryMs != 0 && now - mTypecLockTryMs < 5000) return;
        mTypecLockTryMs = now;
        const int fd = open("/data/system/nano_typec.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd < 0) {
            if (!mTypecLockTold)
                ALOGW("typec: /data/system/nano_typec.lock: %s; USB is not watched until it opens", strerror(errno));
            mTypecLockTold = true;
            return;
        }
        if (flock(fd, LOCK_EX | LOCK_NB) != 0) { close(fd); return; }
        mTypecLockFd = fd;   // held until the process exits
        writeBufferStart();  // the lock holder sizes the write buffer, as it owns the MTP watch
    }
    // A device with no port that negotiates: looked for every 5 s, not twice a second.
    if (mTypecPort.empty() && mTypecPortMs != 0 && now - mTypecPortMs < 5000) return;
    if (mTypecPort.empty() || now - mTypecPortMs > 60000) {   // looked for again now and then (a late driver)
        const std::vector<typec::PortInfo> ports = typecPorts();
        mTypecPort = typec::pdPort(ports);
        mTypecPortMs = now;
        mTypecOthers.clear();
        for (const auto& p : ports) mTypecOthers.push_back(p.name);
        if (mTypecPort.empty()) return;   // no port that negotiates and can be set
        // DisplayPort over USB-C: the port has the alternate mode, or the Unisoc driver for it is in.
        mTypecDp = hasDpAltMode(std::string(typec::kClass) + "/" + mTypecPort, mTypecPort + ".", false) ||
                   access("/sys/module/sprd_typec_displayport", F_OK) == 0;
        property_set("sys.gammaos.nano.typec_port", (std::string(typec::kClass) + "/" + mTypecPort).c_str());
        const bool swap = swapEnabled(std::string(typec::kClass) + "/" + mTypecPort);
        if (swap != mSwapOn) ALOGI("prswap: the power-role swap is %s (%s)", swap ? "on" : "off", mTypecPort.c_str());
        mSwapOn = swap;
    }
    const std::string port = std::string(typec::kClass) + "/" + mTypecPort, partner = port + "-partner";
    typec::View v;
    std::string s;
    if (!readSmallFile((port + "/port_type").c_str(), s)) { mTypecPort.clear(); mTypecPortMs = 0; return; }
    v.portType = typec::current(s);
    if (readSmallFile((port + "/power_role").c_str(), s)) v.powerRole = typec::current(s);
    if (readSmallFile((port + "/data_role").c_str(), s)) v.dataRole = typec::current(s);
    v.partner = access(partner.c_str(), F_OK) == 0;
    if (v.partner && readSmallFile((partner + "/supports_usb_power_delivery").c_str(), s)) v.pd = s;
    for (const auto& n : mTypecOthers)
        if (access((std::string(typec::kClass) + "/" + n + "-partner").c_str(), F_OK) == 0) v.plugged = true;
    v.dpCapable = mTypecDp;
    // A DP connector counts only if it came up during the try (not a stale one from before).
    if (v.partner) v.displayPort = hasDpAltMode(partner, mTypecPort + "-partner.", true) || (dpConnected() && !mTypecDpAtFlip);
    v.host = udcStateIs({"configured", "addressed", "default", "suspended"});
    if (v.partner && mTypecPartnerMs == 0) mTypecPartnerMs = now;
    if (!v.partner) mTypecPartnerMs = 0;
    // A computer gets time to enumerate the Cube, and a USB-A port is known by its current and type.
    v.partnerForMs = mTypecPartnerMs == 0 ? 0 : now - mTypecPartnerMs;
    if (v.partner && readSmallFile((port + "/power_operation_mode").c_str(), s)) v.opMode = s;
    // The chargers through the platform (nanoplat::Power::supplies; W37-storage).
    const nanoplat::Power::Supplies supply = nanoplat::get().power->supplies();
    v.usbOnline = supply.usbOnline;
    // MTP being set up takes the gadget down for seconds, and until it is first set up for this cable
    // there is no gadget at all (a computer then looks absent): wait for it, from the cable typed a
    // computer's port until a few seconds after the mode is applied, but not past 15 s from the
    // plug-in (it is set up with a charger or a monitor too; typec::usbHold). Properties and atomics
    // only: usbModeTick runs on the render thread.
    const int64_t lastApply = mUsbLastApplyMs;
    v.hold = typec::usbHold(mUsbApplying, lastApply != 0 ? now - lastApply : -1,
                            v.usbOnline && usbModeProp() != usbAppliedProp(), v.partnerForMs);
    if (supply.capacityKnown) {
        v.batteryLow = supply.capacity < 10;
        v.batteryFull = supply.capacity >= typec::kFullPercent;
    }
    v.acOnline = supply.acOnline;
    // Asleep: Nano blanked the screen (its own sleep, or Android's under the overlay), or Android did.
    // Android lighting the panel for a plug-in does not wake Nano, so Nano's flag counts first.
    char off[PROPERTY_VALUE_MAX] = {}, screen[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.screenoff", off, "0");
    property_get("sys.screen.state", screen, "on");
    v.asleep = off[0] == '1' || strcmp(screen, "off") == 0;
    if (v.plugged) mTypecUnpluggedMs = 0;
    else if (mTypecUnpluggedMs == 0) mTypecUnpluggedMs = now;
    char st[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.typec", st, "");
    const typec::Step r = typec::step(v, st, now, mTypecUnpluggedMs);
    if (r.write && strcmp(r.write, "dual") != 0) {
        // First the state, a wakelock that lapses on its own (the try must run awake) and the guard
        // (nano-typec-guard.sh): a crash or a stall after the write still ends in dual role.
        property_set("sys.gammaos.nano.typec", r.state.c_str());
        writeSmallFile("/sys/power/wake_lock", "nano_typec 40000000000");
        property_set("ctl.restart", "nano-typec-guard");   // a fresh one follows this try from now
        if (!strcmp(r.write, "source")) mTypecDpAtFlip = dpConnected();
        if (!writeSmallFile((port + "/port_type").c_str(), r.write)) ALOGW("typec: port_type %s not written", r.write);
    } else if (r.write) {
        if (!writeSmallFile((port + "/port_type").c_str(), r.write)) {
            ALOGW("typec: port_type dual not written; trying again");
            return;
        }
        writeSmallFile("/sys/power/wake_unlock", "nano_typec");
    }
    if (r.log) ALOGI("typec: %s (%s)", r.log, mTypecPort.c_str());
    if (r.state != st) property_set("sys.gammaos.nano.typec", r.state.c_str());
    if (mSwapOn) swapTick(v, r.state, now);
    noticeTick(v, r.state, now);
}

// The power-role swap for a dock with its own charger (NanoTypec.cpp, swapStep), only with the dock
// device tree's stage 1c. The state is in sys.gammaos.nano.prswap, so another Nano process carries on
// with it, and a restart clears it.
void NanoMenu::swapTick(const typec::View& v, const std::string& typecState, int64_t now) {
    const std::string port = std::string(typec::kClass) + "/" + mTypecPort, partner = port + "-partner";
    typec::SwapView w;
    w.enabled = true;
    w.plugged = v.plugged;
    w.partner = v.partner;
    w.powerRole = v.powerRole;
    w.dataRole = v.dataRole;
    w.portType = v.portType;
    w.opMode = v.opMode;
    w.pd = v.pd;
    w.host = v.host;
    w.asleep = v.asleep;
    w.typecState = typecState;
    w.upForMs = now - mTypecBootMs;
    std::string s;
    if (v.partner && readSmallFile((partner + "/identity/id_header").c_str(), s)) w.productType = typec::productType(s);
    const bool contract = v.partner && v.powerRole == "source" && v.pd == "yes" && v.opMode == "usb_power_delivery";
    if (!contract) mSwapContractMs = 0;
    else if (mSwapContractMs == 0) mSwapContractMs = now;
    w.contractForMs = mSwapContractMs == 0 ? 0 : now - mSwapContractMs;
    char st[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.prswap", st, "");
    // Read only when it could decide an ask: /proc/net is larger than the sysfs files.
    if (!st[0] && contract) w.adb = adbOverNetwork();
    const typec::SwapStep r = typec::swapStep(w, st, now, mTypecUnpluggedMs);
    if (r.state != st) property_set("sys.gammaos.nano.prswap", r.state.c_str());   // first the state
    if (r.log) ALOGI("prswap: %s (%s)", r.log, mTypecPort.c_str());
    if (!r.ask) return;
    // The write blocks until the swap ends (up to about 5 s in tcpm), so on a thread of its own, awake:
    // the wakelock lapses on its own. Its answer only goes to the log; the roles tell swapStep the rest.
    writeSmallFile("/sys/power/wake_lock", "nano_prswap 30000000000");
    const std::string file = port + "/power_role";
    std::thread([file] {
        int err = 0;
        const int fd = open(file.c_str(), O_WRONLY | O_CLOEXEC);
        if (fd < 0) {
            err = errno;
        } else {
            if (write(fd, "sink", 4) != 4) err = errno;
            close(fd);
        }
        if (err) ALOGW("prswap: power_role sink: %s", strerror(err));
        else ALOGI("prswap: power_role sink written");
    }).detach();
}

// The dock notices (NanoTypec.cpp, noticeStep): why a dock gives no picture, in plain words. Read-only:
// the typec class, the DRM connectors and the USB devices. The state is in sys.gammaos.nano.docknotice,
// so each notice shows once per plug-in even when another Nano process takes over; the render thread
// shows it (usbModeTick).
void NanoMenu::noticeTick(const typec::View& v, const std::string& typecState, int64_t now) {
    const std::string partner = std::string(typec::kClass) + "/" + mTypecPort + "-partner";
    typec::NoticeView w;
    w.plugged = v.plugged;
    w.partner = v.partner;
    w.powerRole = v.powerRole;
    w.opMode = v.opMode;
    w.pd = v.pd;
    w.asleep = v.asleep;
    w.typecState = typecState;
    char sw[PROPERTY_VALUE_MAX] = {}, st[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.prswap", sw, "");
    w.swapState = sw;
    const bool source = v.partner && v.powerRole == "source";
    std::string s;
    if (source && readSmallFile((partner + "/identity/id_header").c_str(), s)) w.productType = typec::productType(s);
    if (source) w.dpConfigured = dpConfigured(partner, mTypecPort + "-partner.");
    char up[PROPERTY_VALUE_MAX] = {};
    property_get(typec::kNoticeUpProp, up, "");
    const int shown = atoi(up);
    if (w.dpConfigured || shown == typec::kNoticeCharger) w.hotPlug = dpConnected();
    const bool noPicture = w.dpConfigured && !w.hotPlug;
    if (!noPicture) mNoticeDpMs = 0;
    else if (mNoticeDpMs == 0) mNoticeDpMs = now;
    w.dpForMs = mNoticeDpMs == 0 ? 0 : now - mNoticeDpMs;
    // The USB devices only when they could decide the notice.
    if (noPicture && w.dpForMs >= typec::kNoticeHpdMs) w.usbHub = usbHubPresent();
    const bool noContract = source && !(v.pd == "yes" && v.opMode == "usb_power_delivery");
    if (!noContract) mNoticeContractMs = 0;
    else if (mNoticeContractMs == 0) mNoticeContractMs = now;
    w.noContractForMs = mNoticeContractMs == 0 ? 0 : now - mNoticeContractMs;
    property_get("sys.gammaos.nano.docknotice", st, "");
    const typec::NoticeStep r = typec::noticeStep(w, st, now, mTypecUnpluggedMs);
    if (r.state != st) property_set("sys.gammaos.nano.docknotice", r.state.c_str());
    if (r.log) ALOGI("docknotice: %s (%s)", r.log, mTypecPort.c_str());
    // The notice to show stays on screen (typec::kNoticeUpProp) until it is closed at the home, or until
    // it is no longer true: the dock out, the dock powering the Cube, or the picture up.
    if (r.notice) {
        property_set(typec::kNoticeUpProp, std::to_string(r.notice).c_str());
    } else if (shown && !typec::noticeHolds(shown, w, now, mTypecUnpluggedMs)) {
        property_set(typec::kNoticeUpProp, "");
        ALOGI("docknotice: the notice is no longer true; it goes (%s)", mTypecPort.c_str());
    }
}

namespace {
constexpr int64_t kDockNoticeArmMs = 600;   // a close needs a press or a tap this long after it shows

// The screen is off: Nano blanked it (its own sleep, or Android's under the overlay), or Android did.
bool dockNoticeScreenOff() {
    char off[PROPERTY_VALUE_MAX] = {}, screen[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.screenoff", off, "0");
    property_get("sys.screen.state", screen, "on");
    return off[0] == '1' || strcmp(screen, "off") == 0;
}
}  // namespace

// The dock notice on screen (typec::kNoticeUpProp, set by the USB-C thread's noticeTick), on the render
// thread at 4 Hz. Drawn by renderDockNotice while Nano's home is in front; it waits behind a game or an
// app. Docked with the home on a monitor the panel is off, so Nano asks system_server for it
// (nanodisplay::panelForNotice): the screens are then arranged as in mirror mode, the panel is Nano's
// target and shows the notice, and the monitor shows it too if it can. The ask is read back from its
// property, so the home and the overlay acting as it give the same answer and never undo each other;
// one left over from a Nano that stopped is cleared here too. The platform keeps and carries out the
// ask (NanoPlatform.h Display::panelAskedForNotice and askPanelForNotice: the firmware's property;
// Linux's is kept in sys.thimsy.display.panel_notice, and thimsy-session starts Nano again on the panel
// while it stands, CU-DISP-OUT-8).
void NanoMenu::dockNoticeTick() {
    char up[PROPERTY_VALUE_MAX] = {}, mode[PROPERTY_VALUE_MAX] = {};
    property_get(typec::kNoticeUpProp, up, "");
    const int n = atoi(up);
    const int notice = n == typec::kNoticeCharger || n == typec::kNoticeReplug ? n : 0;
    const bool home = dockNoticeHome();
    // With the screen off the notice is not seen: its next frame after the wake counts as its first
    // (renderDockNotice stamps it), so the press that wakes the Cube, or one just after, never
    // closes it unseen. The screen timeout and Power both leave it up (it holds no screen).
    if (mDockNoticeShownMs != 0 && dockNoticeScreenOff()) mDockNoticeShownMs = 0;
    if (notice != mDockNoticeUp || home != mDockNoticeAtHome) {
        if (notice != mDockNoticeUp || !home) mDockNoticeShownMs = 0;   // a close needs a press after it shows
        if (notice && home && (notice != mDockNoticeUp || !mDockNoticeAtHome)) {
            ALOGI("docknotice: shown at the home (%d)", notice);
            // A direction held as it comes up stops, as for a pop-up (promptOpen): the notice takes the
            // stick's return to centre, so the menu behind would scroll on and, held, the direction
            // would keep the screen on (idleSleepTick's navHeld, screen_hold) until the next push.
            navRelease(NavDir::None);
        }
        mDockNoticeUp = notice;
        mDockNoticeAtHome = home;
        mDisplayDirty = true;
    }
    property_get("persist.gammaos.display.mode", mode, "docked");
    nanoplat::Display& disp = *nanoplat::get().display;   // keeps the ask (NanoPlatform.h)
    const bool docked = strcmp(mode, "dual") != 0 && strcmp(mode, "mirror") != 0;
    const bool isAsked = disp.panelAskedForNotice();
    const bool want = nanodisplay::panelForNotice(notice != 0, home, docked, panelsOff(), isAsked);
    if (want != isAsked) {
        disp.askPanelForNotice(want);
        ALOGI("docknotice: %s the Cube's screen for the notice", want ? "asking for" : "giving back");
    }
}

// Nano's home is in front: no game or app (app_launched), no launch waiting (the home's
// re-fire, or a launch the overlay queued), not the first-run setup or the boot screen. The overlay
// only while it is raised as the home. A launch waiting gives the panel back at once, and the launch
// then waits for the screens to be arranged again (dockArrangeWaiting).
bool NanoMenu::dockNoticeHome() const {
    if (property_get_bool("sys.gammaos.nano.app_launched", false)) return false;
    if (mLaunchPending || !mLaunchQueued.pkg.empty()
        || mSetupWizardActive || mBootScreenActive)
        return false;
    return !mOverlayMode || (mOverlayShown && mOverlayWallpaper);
}

// The notice, centred over the home, in the launch message's box, with how to close it under it.
void NanoMenu::renderDockNotice() {
    if (!mDockNoticeUp || !mDockNoticeAtHome || mRenderingPanel != 0) return;
    const bool charger = mDockNoticeUp == typec::kNoticeCharger;
    const char* line1 = charger ? trDyn("The dock needs its own charger") : trDyn("Plug the dock in again");
    const char* line2 = charger ? trDyn("Plug the charger into the dock first, then the dock into the device")
                                : trDyn("Unplug the dock, then plug it in again with the charger in the dock");
    const std::string hint = themeButtonText(trDyn("Press Cross or Circle to close"));
    if (mDockNoticeShownMs == 0) mDockNoticeShownMs = mtpNowMs();
    float sf = fminf((float)mWidth / 1080.0f, (float)mHeight / 720.0f);
    if (sf < 0.5f) sf = 0.5f;
    const float scale1 = 2.5f * sf, scale2 = 1.5f * sf;
    const float w1 = measureText(line1, scale1), w2 = measureText(line2, scale2);
    const float w3 = measureText(hint.c_str(), scale2);
    const float pad = 24.0f * sf, gap = 16.0f * sf;
    const float bgW = fmaxf(w1, fmaxf(w2, w3)) + pad * 2;
    const float bgH = FONT_CHAR_H * scale1 + gap + FONT_CHAR_H * scale2 + gap * 1.5f + FONT_CHAR_H * scale2 + pad * 2;
    const float bgX = (mWidth - bgW) / 2.0f, bgY = (mHeight - bgH) / 2.0f;
    setUiBlend();
    drawQuad(0.0f, 0.0f, (float)mWidth, (float)mHeight, 0.0f, 0.0f, 0.0f, 0.45f);   // the home behind, dimmed
    drawQuad(bgX, bgY, bgW, bgH, 0.0f, 0.0f, 0.0f, 0.9f);
    float y = bgY + pad;
    drawText(line1, (mWidth - w1) / 2.0f, y, scale1, 1.0f, 0.85f, 0.3f, 1.0f);
    y += FONT_CHAR_H * scale1 + gap;
    drawText(line2, (mWidth - w2) / 2.0f, y, scale2, 0.9f, 0.9f, 0.9f, 1.0f);
    y += FONT_CHAR_H * scale2 + gap * 1.5f;
    drawText(hint.c_str(), (mWidth - w3) / 2.0f, y, scale2, 0.65f, 0.65f, 0.65f, 1.0f);
}

// While the notice is up it takes the keys, power and volume aside, and the releases of the presses it
// took. Cross or Circle (or Back) closes it once it is armed (dockNoticeArmed): drawn with the screen on
// at least kDockNoticeArmMs before, so a press already on its way when it came up, or one read while
// the screen is off or still waking (the wake press itself), does not close it unseen.
bool NanoMenu::dockNoticeArmed() {
    if (mDockNoticeShownMs == 0) return false;
    if (dockNoticeScreenOff()) {
        mDockNoticeShownMs = 0;   // seen again only from the first frame after the wake
        return false;
    }
    return mtpNowMs() - mDockNoticeShownMs >= kDockNoticeArmMs;
}

bool NanoMenu::dockNoticeKey(int type, int code, int value) {
    if (!dockNoticeShowing()) {
        // Pressed again: the release before went unseen, and this one's belongs to whoever takes the press.
        if (type == EV_KEY && value == 1) mDockNoticeSwallowUp.erase(code);
        if (type == EV_KEY && value == 0 && mDockNoticeSwallowUp.erase(code)) return true;
        if (type == EV_KEY && value == 2 && mDockNoticeSwallowUp.count(code)) return true;
        return false;
    }
    if (type == EV_KEY) {
        if (code == KEY_POWER || code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN) return false;
        if (value == 0) return mDockNoticeSwallowUp.erase(code) > 0;   // a release passes unless its press was taken
        if (value != 1 || mKeyReplaying) return true;
        mDockNoticeSwallowUp.insert(code);
        const bool close = code == BTN_SOUTH || code == BTN_EAST || code == KEY_ENTER || code == KEY_KPENTER ||
                           code == KEY_BACK || code == KEY_ESC;
        if (close && dockNoticeArmed()) closeDockNotice();
        return true;
    }
    // The d-pad and the sticks do nothing behind it; a d-pad release passes (a direction held from before).
    if (type == EV_ABS) return !((code == ABS_HAT0X || code == ABS_HAT0Y) && value == 0);
    return false;
}

// A tap closes it: the finger down once it is armed (dockNoticeArmed), then lifted. No touch reaches
// the home behind it, armed or not.
void NanoMenu::dockNoticeTouchFrame() {
    const bool downEdge = mTouchDown && !mTouchWasDown, upEdge = !mTouchDown && mTouchWasDown;
    mTouchWasDown = mTouchDown;
    if (downEdge) mDockNoticeTapArmed = dockNoticeArmed();
    else if (upEdge && mDockNoticeTapArmed) closeDockNotice();
}

// Closed at the home: it does not come back for this plug-in (sys.gammaos.nano.docknotice keeps that it
// was shown), and the panel goes back to how the mode has it.
void NanoMenu::closeDockNotice() {
    ALOGI("docknotice: closed (%d)", mDockNoticeUp);
    property_set(typec::kNoticeUpProp, "");
    mDockNoticeTapArmed = false;
    mDisplayDirty = true;
    dockNoticeTick();
}

// A launch waits while system_server arranges the screens again: after a notice closes, or a launch
// gave the panel back (dockNoticeHome), LogicalDisplayMapper's mode watch applies kPanelNoticeProp up
// to a second later, and a game started in between would open on display 0 while it is still the
// Cube's 720x720 panel, then change size and density as display 0 becomes the monitor (review44
// round 1). A mode switch is waited for the same way. At most nanodisplay::kArrangeWaitMs each time;
// nothing to wait for with no monitor (sys.gammaos.display.arranged empty). On Linux, Nano's own
// display writes it after each splash (docked on the monitor, mirror on the panel while docked and
// asked), so a launch that gave the panel back waits there too, until Nano is started again on the
// monitor or the wait runs out (CU-DISP-OUT-8, -11).
bool NanoMenu::dockArrangeWaiting() const {
    char mode[PROPERTY_VALUE_MAX] = {}, arranged[PROPERTY_VALUE_MAX] = {};
    property_get("persist.gammaos.display.mode", mode, "docked");
    const bool asked = nanoplat::get().display->panelAskedForNotice();
    property_get(nanodisplay::kArrangedProp, arranged, "");
    if (nanodisplay::arrangedAsAsked(mode, asked, arranged)) {
        mArrangeWaitSinceMs = 0;
        return false;
    }
    const int64_t now = mtpNowMs();
    if (mArrangeWaitSinceMs == 0) {
        mArrangeWaitSinceMs = now;
        ALOGI("docknotice: a launch waits for the screens (mode %s, panel %s, arranged %s)", mode,
              asked ? "asked" : "not asked", arranged);
        return true;
    }
    if (now - mArrangeWaitSinceMs < nanodisplay::kArrangeWaitMs) return true;
    if (mArrangeWaitSinceMs > 0) {
        ALOGW("docknotice: the screens were not arranged in %lld ms; launches go on",
              (long long)nanodisplay::kArrangeWaitMs);
        mArrangeWaitSinceMs = -1;   // given up until they agree again
    }
    return false;
}

// Called from the main loop every iteration (wall-clock paced, as the home idles at 10 fps and the
// resident overlay parks behind apps): cable edges at 4 Hz, a failed apply retried after 5 s and then
// less and less (usbguard::applyRetryMs), and for MTP the host watchdog every 3 s.
void NanoMenu::usbModeTick() {
    const int64_t now = mtpNowMs();
    if (now - mUsbLastPollMs < 250) return;
    mUsbLastPollMs = now;
    // The dock notice on screen (noticeTick sets it), and the panel for it.
    dockNoticeTick();
    // Where the platform sets the gadget up (Linux: thimsy-session's gadget and umtprd, mtp_plan.md
    // 4.2), nothing below runs: no gammaos-net, no MtpService wait, no /proc search for its host, so
    // a gadget bound there is never mistaken for Android's (platform/seams/UsbTransfer.h).
    if (!nanoseam::usbtransfer::nanoSetsGadget()) return;
    // During boot the mode is applied (in the background, usbApplyAsync) once system_server's USB
    // service is up: before that the helper, a Java process, only failed and retried, taking CPU
    // from the boot. Looked for only with a cable in.
    if (!mUsbBootDone) {
        char bc[PROPERTY_VALUE_MAX] = {};
        property_get("sys.boot_completed", bc, "0");
        if (bc[0] != '1'
            && !(mtpUsbOnline() && defaultServiceManager()->checkService(String16("usb")) != nullptr))
            return;
        mUsbBootDone = true;
    }
    const bool raw = mtpUsbOnline();
    // The gadget is set up only on a port that has been a USB device for a while (usbguard::
    // DeviceRole): never docked, where the Cube is the host and has no gadget, nor in a role swap.
    // Sampled even while a mode is applied, so the worker stops when the port turns host.
    const bool udc = udcPresent(), host = typecHostPartner();
    const bool roleOk = mUsbRole.update(udc, host, now);
    mUsbRoleOk = roleOk;
    if ((host || !udc) != mUsbNoGadget) {
        mUsbNoGadget = host || !udc;
        if (mUsbNoGadget) ALOGI("usb: the USB-C port is %s; File Transfer waits", host ? "a USB host (docked)" : "without a gadget");
    }
    // Applying a mode switches the gadget off and on, which can briefly read as an unplug: cable
    // edges wait until it is done (a real unplug is still there to see then).
    if (mUsbApplying && mUsbSeen) return;
    if (!mUsbSeen) {
        mUsbSeen = true;   // this process's first look: the cable was already there, or not
        mUsbCable.reset(raw, now);
        mUsbOnline = raw;
    } else {
        // A plug change counts once it holds, and an unplug only with no computer left on the link:
        // a blip of the flag must not reset the gadget under a transfer.
        const bool on = mUsbCable.update(raw, !raw && udcStateIs({"configured", "suspended"}), now);
        if (on != mUsbOnline) {
            ALOGI("usb: cable %s", on ? "in" : "out");
            mUsbOnline = on;
            mUsbPlugGen++;
            mUsbLastApplyMs = 0;
            mUsbApplyFails = 0;
            mUsbWatch.reset();
            mUsbRole.plugged();   // a dock attaches as a device and swaps a moment later
            property_set("sys.gammaos.nano.usb_applied", "");   // the gadget is reset on every plug change
        }
    }
    // Nothing is applied while an edge may be coming: it would reset the gadget for a cable that
    // is going, or under a transfer that a blip did not end.
    if (!mUsbOnline || mUsbApplying || mUsbCable.settling()) return;
    if (!roleOk) return;
    if (mUsbRole.takeBackFromHost()) {
        // The port was the host (or had no gadget) and is a device again: its functions went with it.
        ALOGI("usb: the USB-C port is a USB device again");
        property_set("sys.gammaos.nano.usb_applied", "");
        mUsbLastApplyMs = 0;
        mUsbApplyFails = 0;
        mUsbWatch.reset();
    }
    const std::string mode = usbModeProp();
    if (mode != usbAppliedProp()) {
        if (mUsbLastApplyMs == 0 || now - mUsbLastApplyMs > usbguard::applyRetryMs(mUsbApplyFails)) {
            mUsbWatch.reset();
            usbApplyAsync(mode);
        }
        return;
    }
    // Watchdog: the host process or the function has gone (reaped under memory pressure, or the
    // gadget reset) -> force it back. Rate limited so a host that keeps failing does not thrash the
    // gadget. Android restarts the persistent host on its own within about a second, and the link is
    // briefly missing while Android sets its own functions again: the gadget is forced only when the
    // next check sees the same, and never for the link while files are moving (usbguard::Watchdog).
    if (mode != "mtp" || now - mUsbLastWatchMs < 3000 || now - mUsbLastApplyMs <= 6000) return;
    mUsbLastWatchMs = now;
    // The host by its endpoints, or by its name until MtpServer opens them (mtpFindHost). The
    // MediaProvider module stands in when nothing else does, as before build 44. The one known is kept
    // while it is the same process (usbguard::watchSearchDue), as a search goes through all of /proc; a
    // mode applied since the last search may have moved MTP to another one.
    const int64_t sinceSearch = mUsbSearchMs <= mUsbLastApplyMs ? -1 : now - mUsbSearchMs;
    if (usbguard::watchSearchDue(mtpSameHost(mUsbWatchPid, mUsbWatchName), mUsbWatchByEndpoints, sinceSearch)) {
        const MtpHost mtpHost = mtpFindHost();
        mUsbSearchMs = now;
        mUsbWatchPid = mtpHost.pid;
        mUsbWatchName = mtpHost.name;
        mUsbWatchByEndpoints = mtpHost.byEndpoints;
    }
    const int pid = mUsbWatchPid;
    const bool moving = property_get_bool("sys.gammaos.nano.mtp_active", false);
    switch (mUsbWatch.check(pid > 0, pid > 0 && mtpFunctionLinked(), moving)) {
    case usbguard::Watch::Apply:
        ALOGI("usb: mtp %s on two checks; setting it up again", pid > 0 ? "function unlinked" : "host missing");
        usbApplyAsync(mode);
        break;
    case usbguard::Watch::Wait:
        break;
    case usbguard::Watch::Ok:
        if (pid != mMtpMediaPid) {
            // The system restarted the host, or MtpServer now runs in another process: pin that one.
            mtpPinHost(pid);
            ALOGI("usb: mtp host is pid %d (%s, %s), pinned", pid, mUsbWatchName.c_str(),
                  mUsbWatchByEndpoints ? "its MTP endpoints open" : "by its name");
        }
        break;
    }
}

// MTP in use (usbguard::Activity): a computer moving files counts as activity. The screen stays on
// (idleSleepTick reads mtp_active into screen_hold), the clocks stay up with the screen off
// (nanoScreenOffClock) and the nano_mtp wakelock holds off suspend, re-armed every look so it lapses
// on its own 60 s after a crash. Looked at once a second on the USB-C thread by the process that holds
// its lock, so one process owns the wakelock and the render loop parking does not stop it. The same
// looks find a transfer that stopped for good (usbguard::Stall) and say when a computer writes to
// storage (sys.gammaos.nano.mtp_writing, usbguard::Writing).
void NanoMenu::mtpActivityTick() {
    if (mTypecLockFd < 0) return;
    const int64_t now = mtpNowMs();
    if (now - mMtpLookMs < 1000) return;
    mMtpLookMs = now;
    if (!nanoseam::usbtransfer::nanoSetsGadget()) {   // the platform runs the responder (Linux)
        mtpResponderLook(now);
        return;
    }
    const bool up = udcStateIs({"configured"}) && mtpFunctionLinked();
    if (up) mMtpLookUpMs = now;
    // The host is kept while the link is down for a moment, so a link back at the next look is
    // measured at once; once it has been gone longer, its threads are not read (usbguard::readMtpThreads).
    if (!usbguard::readMtpThreads(up, mMtpLookUpMs, now)) mMtpLookPid = 0;
    // The host (usbguard::HostSearch): kept while it is the same process; one found only by its name
    // is looked for again every 5 s, so the measure moves to the process that opens the endpoints.
    if (mMtpLookPid > 0 && !mtpSameHost(mMtpLookPid, mMtpLookName)) {
        ALOGI("usb: mtp host pid %d ended", mMtpLookPid);
        mMtpLookPid = 0;
    }
    if (up && mMtpHostSearch.due(mMtpLookPid > 0, mMtpLookByEndpoints, now)) {
        const bool scanAll = mMtpHostSearch.scanDue(now);
        bool scanned = false;
        const MtpHost host = mtpFindHost(scanAll, &scanned);
        mMtpHostSearch.looked(scanned, now);
        if (host.pid != mMtpLookPid || host.byEndpoints != mMtpLookByEndpoints) {
            if (host.pid > 0)
                ALOGI("usb: mtp host is pid %d (%s, %s)%s", host.pid, host.name.c_str(),
                      host.byEndpoints ? "its MTP endpoints open" : "by its name",
                      mtpHostFrozen(host.pid) ? ", frozen by Android" : "");
        }
        mMtpLookPid = host.pid;
        mMtpLookName = host.name;
        mMtpLookByEndpoints = host.byEndpoints;
    }
    if (mMtpLookPid <= 0) mMtpLookByEndpoints = false;
    const int pid = mMtpLookPid;
    // MTP's own threads only (usbguard::MtpCount): the same process runs other work (the Downloads
    // provider, or the FUSE daemon that serves every app's storage), and that traffic is no transfer.
    std::vector<usbguard::ThreadIo> threads;
    bool threadWaiting = false;
    const bool threadsRead = pid > 0 && mtpThreads(pid, threads, &threadWaiting);
    mMtpCount.update(pid, threadsRead, threads);
    const int64_t moved = mMtpCount.moved();
    const bool active = mMtpActivity.update(up, pid, moved, now);
    // A transfer to the Cube that stopped and never ends (usbguard::Stall): the functions set up
    // again, as a replug would, so the computer sees the Cube again. Only /proc is read, and the
    // host's open files only while a transfer has stopped.
    usbguard::StallLook look;
    look.up = up && pid > 0;
    look.bytes = moved;
    // Known from usbModeTick, which does not run yet while a Nano restarted mid-copy still reads its lists
    // from the card (NanoMenu::readyToRun): a reset due before that waits for it.
    look.canReset = mUsbOnline && mUsbRoleOk && !mUsbApplying;
    if (look.up && mMtpStall.needsDetail(moved)) {
        look.detail = true;
        look.files = mtpHostWriteFiles(pid, &look.filesUnread);
        look.pendingIo = mtpStoragePending(threadWaiting, mtpStorageBusy(look.files, now),
                                           !mMtpStall.copyDevs(look.files).empty());
    }
    if (mMtpStall.update(look, now)) {
        // Whether Android's app freezer froze the host says why it stopped (only for the log).
        const char* frozen = mtpHostFrozen(pid) ? "frozen by Android" : "not frozen";
        ALOGW("usb: mtp transfer stuck (no progress for %lld s, the computer quiet, host pid %d %s); setting File Transfer up again",
              (long long)(usbguard::kStallMs / 1000), pid, frozen);
        usbApplyAsync(usbModeProp());
    } else if (mMtpStall.takeStopNotice()) {
        // Not on every watch: a copy the card throttles starts one at each pause (Stall::takeStopNotice).
        ALOGI("usb: mtp transfer stopped with a file half received (no progress for %lld s, the card idle, host pid %d); watching it",
              (long long)(usbguard::kStallNoticeMs / 1000), pid);
    } else if (mMtpStall.takeBusyNotice()) {
        // Neither told as stopped nor reset while the card is busy, but still kept awake: say why.
        ALOGI("usb: mtp transfer quiet with a file half received (no progress for %lld s, the card still busy, host pid %d); watching it",
              (long long)(usbguard::kStallBusyNoticeMs / 1000), pid);
    }
    // Awake while files move and while a stopped transfer is watched, through to its reset
    // (usbguard::mtpInUse).
    const bool inUse = usbguard::mtpInUse(active, mMtpStall.watching());
    if (inUse) writeSmallFile("/sys/power/wake_lock", "nano_mtp 60000000000");
    // A computer writing to storage: Nano's card scans wait (mtpWritingNow).
    const bool writing = mMtpWriting.update(up, pid, mMtpCount.written(), mMtpStall.watching(), now);
    mtpShowUse(inUse, writing);
}

// The transfer watch where the platform runs the MTP responder itself (Linux's umtprd, which
// thimsy-session starts; nanoseam::usbtransfer::responderPid; OA-81, mtp_plan.md 4.6): the same
// rule and keys as Android's, on the responder's data thread (usbguard::isResponderThread). Up is
// the session's connected state, the host is the session's responder, so nothing is searched for
// in /proc. No wakelock (Linux's idle sleep is Nano's own timer, which reads mtp_active through
// nanoplat::Power) and no stuck-transfer reset (Linux's session starts a fresh responder when one
// ends; a responder that stops moving data without ending is not reset).
//
// Counts the kernel refuses (the responder under another user than Nano, or not dumpable) are not
// "no files moving": the responder then counts as in use while it is connected
// (usbguard::responderInUse), so the idle sleep waits rather than cut a copy off, and the log says
// so once per responder. mtp_writing stays what was measured (nothing): holding every card scan
// for as long as a computer is plugged in would be the larger harm there.
void NanoMenu::mtpResponderLook(int64_t now) {
    const int pid = nanoseam::usbtransfer::responderPid();
    const bool up = pid > 0;
    std::vector<usbguard::ThreadIo> threads;
    bool waiting = false, refused = false;
    const bool read = up && mtpThreads(pid, threads, &waiting, usbguard::isResponderThread, &refused);
    if (pid != mMtpLookPid) {
        if (pid > 0) ALOGI("usb: mtp responder is pid %d (the session's)", pid);
        mMtpLookPid = pid;
    }
    static int sRefusedPid = 0;   // the USB-C thread's alone, as the look is
    if (refused && pid != sRefusedPid) {
        ALOGW("usb: mtp responder pid %d: the kernel refuses its counts, so whether files move is "
              "unknown: staying awake while it is connected", pid);
        sRefusedPid = pid;
    }
    mResponderCount.update(pid, read && !refused, threads);
    const bool active = mMtpActivity.update(up, pid, mResponderCount.moved(), now);
    const bool writing = mMtpWriting.update(up, pid, mResponderCount.written(), false, now);
    mtpShowUse(usbguard::mtpInUse(usbguard::responderInUse(up, refused, active), false), writing);
}

// What the transfer watch found, in Android's keys: sys.gammaos.nano.mtp_writing (a computer writing
// to storage: card scans wait) and sys.gammaos.nano.mtp_active (files moving: the idle sleep waits);
// when that changes, Android's wakelock is let go and the screen-off clocks follow.
void NanoMenu::mtpShowUse(bool inUse, bool writing) {
    if (mMtpWritingShown < 0 || writing != (mMtpWritingShown == 1)) {
        if (mMtpWritingShown >= 0 || writing)
            ALOGI("usb: mtp %s", writing ? "writing to storage: card scans wait" : "writes done: card scans may run");
        mMtpWritingShown = writing ? 1 : 0;
        property_set("sys.gammaos.nano.mtp_writing", writing ? "1" : "0");
    }
    // The first look always says it: a process that died holding it may have left "1".
    if (mMtpActiveShown >= 0 && inUse == (mMtpActiveShown == 1)) return;
    const bool first = mMtpActiveShown < 0;
    mMtpActiveShown = inUse ? 1 : 0;
    property_set("sys.gammaos.nano.mtp_active", inUse ? "1" : "0");
    // Linux's watch takes no wakelock, so there the write finds no such lock and changes nothing.
    if (!inUse) writeSmallFile("/sys/power/wake_unlock", "nano_mtp");
    if (first && !inUse) return;   // nothing was held
    ALOGI("usb: mtp %s", inUse ? "transfer: staying awake" : "idle: sleep allowed again");
    // The screen is off: the clocks follow (the user's mode while files move, powersave after).
    char off[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.screenoff", off, "0");
    if (off[0] == '1') nanoScreenOffClock();
}

// What the write buffer thread (nano-wbuf) shares with the USB-C thread: each storage device's last busy
// look. nano-wbuf is detached and loops for the life of the process, so it is still running while exit()
// runs the static destructors on another thread (__cxa_finalize); a mutex that is a NanoMenu member or a
// static object is destroyed under it and the thread's next lock aborts ("pthread_mutex_lock called on a
// destroyed mutex", the build 51 tombstone). So this is made once on the heap and never freed: the thread
// holds no lock of any other lifetime, and no lock is added to a path that had none.
namespace {
struct WbufShared {
    std::mutex lock;                             // guards busy
    std::vector<writebuf::BusyMark> busy;
};
WbufShared& wbufShared() {
    static WbufShared* const shared = new WbufShared;   // leaked on purpose
    return *shared;
}
}  // namespace

// The storage a stopped copy goes to is busy (writebuf::storageBusy, from the write buffer's looks):
// the devices of the files the stall watches, or of those it would watch (usbguard::Stall::copyDevs),
// else any storage device. The last only with no file known: a create in flight has no file open
// yet, and then storage busy only keeps the watch armed for the next file; with no watched file
// nothing is reset either way.
bool NanoMenu::mtpStorageBusy(const std::vector<usbguard::OpenFile>& files, int64_t nowMs) {
    const std::vector<uint64_t> devs = mMtpStall.copyDevs(files);
    WbufShared& shared = wbufShared();
    std::lock_guard<std::mutex> g(shared.lock);
    return writebuf::storageBusy(shared.busy, devs, nowMs);
}

// The kernel's write buffer (NanoWriteBuffer.h): started once by the process that takes the USB-C
// lock, so one process writes the sysctls, and the other Nano process takes over when that one dies.
//
// On a thread of its own rather than the USB-C loop: while something is written it looks every
// 100 ms, and the USB-C loop's ticks (typecTick's port reads, mtpActivityTick's reads of the MTP
// host's threads and open files, a role swap's waits) are paced at 500 ms and up to once a second
// and may take a while; run five times as often they would cost more, and one slow tick would hold
// a slow card's buffer up meanwhile. It costs nothing on the render thread. While nothing is written
// it looks once a second: /proc/meminfo and each storage device's stat file (a few small reads).
void NanoMenu::writeBufferStart() {
    if (mWbufStarted) return;
    mWbufStarted = true;
    std::thread([this, running = mWorkerExit.enter()] { writeBufferLoop(); }).detach();
}

void NanoMenu::writeBufferLoop() {
    pthread_setname_np(pthread_self(), "nano-wbuf");
    WbufShared& shared = wbufShared();   // never destroyed: this thread outlives the process's static teardown
    // Normal priority (the USB-C thread it comes from runs at nice 10): a look that comes late lets
    // a slow card's buffer stay too big under a copy. A look is a few small reads; it sleeps between.
    setpriority(PRIO_PROCESS, gettid(), 0);
    writebuf::Controller ctl;
    // A card inserted, ejected or pulled, a USB drive: /proc/self/mountinfo polls with POLLPRI when
    // the mount table changes, and the devices are looked for again then (and when one's stat file
    // cannot be read, at most every 5 s). Opened before the first search: it tells of changes since
    // it was opened, so a card mounted during the search is found at the first look.
    const int mounts = open("/proc/self/mountinfo", O_RDONLY | O_CLOEXEC);
    std::vector<WbufDisk> disks = wbufFindDisks();
    ALOGI("write buffer: %lld MB while nothing is written; scaled for %s", (long long)(writebuf::kIdleCap / writebuf::kMiB),
          wbufNames(disks).c_str());
    bool failTold = false;
    int64_t written = -1, debugMs = 0, scanMs = mtpNowMs();
    std::vector<writebuf::DeviceLook> looks;
    for (;;) {
        const int64_t now = mtpNowMs();
        bool rescan = false, unread = false;
        if (mounts >= 0) {
            pollfd p = {mounts, POLLPRI, 0};
            rescan = poll(&p, 1, 0) > 0 && (p.revents & (POLLPRI | POLLERR)) != 0;
        }
        looks.clear();
        for (const WbufDisk& d : disks) {
            writebuf::DeviceLook l;
            l.dev = d.dev;
            l.kind = d.kind;
            if (!wbufReadStat(d.stat, l.stat)) {   // gone (a card pulled): left out of this look
                unread = true;
                continue;
            }
            wbufReadInflight(d.inflight, l.stat);
            if (!d.parentStat.empty() && ctl.parentWanted(d.dev)) wbufReadStat(d.parentStat, l.parent);
            looks.push_back(l);
        }
        if (rescan || (unread && now - scanMs >= 5000)) {
            scanMs = now;
            std::vector<WbufDisk> found = wbufFindDisks();
            bool same = found.size() == disks.size();
            for (size_t i = 0; same && i < found.size(); i++) same = found[i].dev == disks[i].dev;
            if (!same) ALOGI("write buffer: storage now %s", wbufNames(found).c_str());
            disks.swap(found);   // looked at from the next look on
        }
        char mem[4096];
        const int64_t kb = readProcFile("/proc/meminfo", mem, sizeof mem) ? usbguard::meminfoPendingKb(mem) : -1;
        const writebuf::Step step = ctl.look(looks, kb >= 0 ? kb * 1024 : -1, now);
        for (uint64_t dev : step.started) {
            const writebuf::Device* d = ctl.device(dev);
            for (const WbufDisk& w : disks) {
                if (w.dev != dev || !d) continue;
                // Once per device and copy (or install, or download): no line per step.
                ALOGI("write buffer: %s (%s) is being written: scaling it from %lld MB (%s storage)", w.name.c_str(),
                      w.where.c_str(), (long long)(d->cap() / writebuf::kMiB),
                      d->kind() == writebuf::Kind::Internal ? "internal" : "removable");
            }
        }
        if (step.cap >= 0) {
            if (wbufSetCap(step.cap, written)) {
                written = step.cap;
            } else {
                ctl.writeFailed();   // tried again at the next look
                if (!failTold)
                    ALOGW("write buffer: cannot write %s or %s (%lld MB); the kernel's buffer stays as it is",
                          writebuf::kDirtyBytes, writebuf::kDirtyBackgroundBytes,
                          (long long)(step.cap / writebuf::kMiB));
                failTold = true;
            }
        } else if (written >= 0) {
            // Set by someone else since (init's write of the idle cap when the other Nano process
            // stops, gammaos-nano.rc): written again at the next look. Nothing else writes it.
            const int64_t cur = nanoseam::writebuffer::currentCap();
            if (cur >= 0 && cur != written) {
                ctl.writeFailed();
                written = -1;
            }
        }
        if (step.ended)
            ALOGI("write buffer: all writing ended, back to %lld MB (it used %lld-%lld MB)",
                  (long long)(writebuf::kIdleCap / writebuf::kMiB), (long long)(step.usedMin / writebuf::kMiB),
                  (long long)(step.usedMax / writebuf::kMiB));
        if (ctl.fast() && step.slowest != 0 && now - debugMs >= 10000) {   // at most every 10 s
            debugMs = now;
            const writebuf::Device* d = ctl.device(step.slowest);
            for (const WbufDisk& w : disks)
                if (w.dev == step.slowest && d)
                    ALOGD("write buffer: %lld MB, following %s (%lld MB/s, %d%% busy)",
                          (long long)(ctl.applied() / writebuf::kMiB), w.name.c_str(),
                          (long long)(d->rate() / writebuf::kMiB), d->utilPct());
        }
        {
            std::lock_guard<std::mutex> g(shared.lock);
            shared.busy = ctl.busyMarks();
        }
        const int64_t wait = now + step.nextMs - mtpNowMs();
        if (wait > 0 ? !mWorkerExit.pauseMs(wait) : mWorkerExit.quitting()) break;   // ~NanoMenu
    }
    if (mounts >= 0) close(mounts);
}

// A computer writes to storage over MTP (or did in the last 30 s): Nano's card scans wait.
bool NanoMenu::mtpWritingNow() const {
    return property_get_bool("sys.gammaos.nano.mtp_writing", false);
}

// A monitor or dock on the USB-C port (usbguard::docked): a DisplayPort connector up, a partner with
// a DisplayPort alternate mode that shows a picture, or a PD partner that made the Cube the USB host.
bool NanoMenu::dockedNow(bool* dpLink, bool* dpAltMode) const {
    bool altMode = false;
    for (const auto& n : dirEntries(typec::kClass, "port")) {
        if (n.find('-') != std::string::npos) continue;
        const std::string partner = std::string(typec::kClass) + "/" + n + "-partner";
        if (access(partner.c_str(), F_OK) == 0 && hasDpAltMode(partner, n + "-partner.", true)) altMode = true;
    }
    const bool link = dpConnected();
    if (dpLink) *dpLink = link;
    if (dpAltMode) *dpAltMode = altMode;
    return usbguard::docked(link, altMode, typecHostPartner());
}

// Outside power: a charger or a dock's (the battery charging, full, or held at a charge limit). The
// supplies are the platform's (nanoplat::Power::externalPower; W37-storage).
bool NanoMenu::externalPowerNow() const {
    return nanoplat::get().power->externalPower();
}

// Docked and asleep (usbguard::holdDockAwake): the nano_dock wakelock keeps the SoC up on the dock's
// power, so a controller on the dock or the built-in pad wakes the Cube. Re-armed every look, so it
// lapses 60 s after a crash. In the home's own sleep loop (enterDrmSleep) Nano reads the buttons
// itself. Anywhere else (asleep under an app) Android does not wake on a gamepad button, so Nano arms
// gammapad's wake (usbguard::dockPadWake, sys.gammaos.nano.dockwake): gammapad, which reads every
// pad, asks for sys.gammaos.nano.dowake on a button. A monitor or dock connected while Nano has the
// screen off wakes it (usbguard::DockWake): the home's own sleep loop sees it itself (enterDrmSleep);
// otherwise Android is woken, as the power button would.
// Once a second on the USB-C thread, by the process that holds its lock.
void NanoMenu::dockTick() {
    if (mTypecLockFd < 0) return;
    const int64_t now = mtpNowMs();
    if (now - mDockLookMs < 1000) return;
    mDockLookMs = now;
    bool dpLink = false, dpAltMode = false;
    const bool isDocked = dockedNow(&dpLink, &dpAltMode);
    // system_server's word on a monitor whose dock went while the Cube slept (dockghost52): the alternate
    // mode flag, not the DRM connector, which reads connected after such an unplug.
    {
        struct timespec bt;
        clock_gettime(CLOCK_BOOTTIME, &bt);
        // With the alternate mode, whether a monitor is on it (the connector; DpAltFlag::look decides when
        // that counts): system_server adds a monitor it removed back only for one (review 52), not for
        // the dock alone. Read at every look, so a disconnected reading while the dock is away is seen.
        const bool connected = dpConnected();
        if (!mDockSeen) {   // this process's first look: what the Nano before it knew
            char before[PROPERTY_VALUE_MAX] = {};
            property_get(usbguard::kDpAltProp, before, "");
            mDpAlt.carryOn(before);
        }
        const std::string alt = mDpAlt.look(dpAltMode, (int64_t)bt.tv_sec * 1000 + bt.tv_nsec / 1000000, connected);
        if (!alt.empty() && property_set(usbguard::kDpAltProp, alt.c_str()) != 0) {
            mDpAlt.notSet();   // said again at the next look
        } else if (!alt.empty()) {
            ALOGI("dock: DisplayPort alternate mode %s%s (%s=%s)", dpAltMode ? "present" : "gone",
                  alt[0] == '2' ? ", a monitor on it" : "", usbguard::kDpAltProp, alt.c_str());
        }
    }
    // The screens move in the seconds after a dock or monitor connects or leaves: nano-rescue is told
    // the display is changing meanwhile (usbguard::DockSettle).
    if (mDockSettle.look(isDocked, dpLink, dpAltMode)) {
        ALOGI("dock: the dock or monitor changed (docked %d, DisplayPort link %d, alternate mode %d)", isDocked,
              dpLink, dpAltMode);
        displaySettle(usbguard::kDockSettleMs);
    } else {
        displaySettleMark();   // again at each look while the change lasts
    }
    char off[PROPERTY_VALUE_MAX] = {}, screen[PROPERTY_VALUE_MAX] = {};
    property_get("sys.gammaos.nano.screenoff", off, "0");
    property_get("sys.screen.state", screen, "on");
    const bool nanoAsleep = off[0] == '1';
    const bool asleep = nanoAsleep || strcmp(screen, "off") == 0;
    if (usbguard::holdDockAwake(isDocked, asleep, externalPowerNow())) {
        writeSmallFile("/sys/power/wake_lock", "nano_dock 60000000000");
        if (!mDockHeld) ALOGI("dock: asleep on a dock; staying up so a controller can wake the Cube");
        mDockHeld = true;
    } else if (mDockHeld) {
        writeSmallFile("/sys/power/wake_unlock", "nano_dock");
        mDockHeld = false;
    }
    // The first look clears a flag a Nano that ended left behind.
    const bool padWake = usbguard::dockPadWake(mDockHeld, mInDrmSleep.load(std::memory_order_relaxed));
    if (mDockPadWake != (padWake ? 1 : 0)) {
        mDockPadWake = padWake ? 1 : 0;
        property_set("sys.gammaos.nano.dockwake", padWake ? "1" : "0");
        if (padWake) ALOGI("dock: asleep outside Nano's sleep loop; gammapad wakes the Cube on a button");
    }
    if (!mDockSeen) {   // the first look: what is there now was there before
        mDockSeen = true;
        mDockWake.sleep(isDocked);
        return;
    }
    if (mDockWake.update(isDocked) && nanoAsleep && !mInDrmSleep.load(std::memory_order_relaxed)) {
        ALOGI("dock: a monitor or dock connected while asleep; waking");
        property_set("sys.gammaos.nano.dowake", "1");
    }
}

// adbd's USB side waits while the USB-C port has no gadget (usbguard::AdbUsbPause). Docked, adbd
// opened its USB function every second, and init set the whole gadget up again each time.
// gammaos-nano.rc copies sys.gammaos.nano.adb_usb_pause to sys.usb.adb.disabled, which adbd reads.
// adb over the network runs on. The USB mode is left as it is: usbModeTick sets File Transfer up
// again when the port is a device. Twice a second on the USB-C thread, by the process that holds its
// lock, so one process says it. Its first look always says it: a Nano that ended may have left "1".
void NanoMenu::adbUsbTick() {
    if (mTypecLockFd < 0) return;
    const int64_t now = mtpNowMs();
    const bool noGadget = typecHostPartner() || !udcPresent();
    const bool first = mAdbUsbShown < 0;
    if (first) mAdbUsbPause.reset(noGadget, now);
    const bool paused = first ? mAdbUsbPause.paused() : mAdbUsbPause.update(noGadget, now);
    if (!first && paused == (mAdbUsbShown == 1)) {
        // The other Nano's stop clears the property (gammaos-nano.rc): this holder says it again.
        if (!paused || property_get_bool("sys.gammaos.nano.adb_usb_pause", false)) return;
        property_set("sys.gammaos.nano.adb_usb_pause", "1");
        ALOGI("usb: adbd's USB side waits again (a Nano that stopped cleared it)");
        return;
    }
    mAdbUsbShown = paused ? 1 : 0;
    property_set("sys.gammaos.nano.adb_usb_pause", paused ? "1" : "0");
    if (first && !paused) return;
    ALOGI("usb: %s", paused ? "the USB-C port has no gadget; adbd's USB side waits (adb over the network runs on)"
                            : "the USB-C port can be a USB device again; adbd's USB side goes on");
}

} // namespace android
