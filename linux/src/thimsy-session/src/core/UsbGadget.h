// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// USB file transfer's decisions (MTP-A, mtp_plan.md stage M4, sections 3.3 and 4.2 to 4.6; W40-D8c;
// DECISIONS.md CU-W40-D8-3): the handheld is the USB device, uMTP-Responder (umtprd) answers the
// computer, and thimsy-session owns the gadget and the responder. Pure: modules/Usb.cpp feeds it the
// cable, the UDC's state, the drives and the responder's life, and does what it says through
// io/UsbIo.h.
//
//   - The cable. On the ARC the device port's PHY reports the cable through extcon: SDP (a
//     computer's port), CDP (a computer's charging port), DCP (a charger) [guess at the line names
//     the RK3566's inno-usb2 PHY uses; M0 reads them]. Only SDP and CDP are a computer. A device
//     whose cable source is "udc" (device.json usb.gadget.cable) reads its UDC's state instead: any
//     state but "not attached" counts as a computer, so it never sees a charger. That state is
//     all a UDC reads until a gadget is bound, so such a device keeps the gadget bound while it
//     waits for a cable (Connection's cableFromUdc).
//   - One fresh umtprd per connection (section 4.2): at plug-in the module renders umtprd.conf from
//     the slots as they are then, starts the responder, and binds the UDC, retried every 100 ms for
//     up to 2 s while the kernel answers EBUSY (umtprd has not written its descriptors yet), then
//     failed:bind. Unplug, a charger, sleep or the session's stop end it: unbind, then SIGTERM. A
//     responder that ends while a computer is connected is started again after a back-off (1 s, 2 s,
//     5 s, 10 s, then every 30 s; back to 1 s after a connection that lasted 60 s).
//   - Always on, as nano-144 (CU-W40-D8-2, PARITY PA-71): there is no switch and no "waiting" or
//     "off" state. Nano's usb:transfer:on (the File Transfer row) keeps a connection that is up and
//     tries a failed one again at once. The connection starts only after Nano's first frame
//     (section 4.2 "When"), so a cable in at boot costs the boot nothing.
//   - Sixteen fixed slots (section 4.4): "Game card" (the boot card's games partition), "SD card",
//     "SD card 2" to "SD card 4" (the slot-2 card's partitions), "USB drive 1" to "USB drive 11"
//     (every other kind). A drive takes the lowest free slot of its kind and keeps it while it stays
//     mounted; one that finds its kind full is not offered (logged) until a slot of its kind empties.
//   - Slot changes reach the running responder as "mount:<name>" and "unmount:<name>" (unquoted),
//     only while the UDC reads "configured" (SlotSync). A slot that changed drive is unmounted and
//     mounted again, so the computer never shows one drive's files under another's handle.
//
// The published state (sys.thimsy.usb.state): unplugged, charger, connecting (a computer is
// connected and the connection is coming up, or is due once Nano has drawn), connected (the UDC is
// configured), failed:<why> (bind, responder, start), until the next try.
#pragma once

#include <sys/types.h>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/Accounts.h"
#include "core/Types.h"
#include "thimsy/json.h"

namespace thimsy {
namespace session {
namespace usb {

// ---- The contract (linux/docs/session.md, "Usb") -----------------------------------------------

constexpr const char kVerbPrefix[] = "usb:";
constexpr const char kTransferOn[] = "transfer:on";   // the request's text after "usb:"
constexpr const char kSupportedKey[] = "sys.thimsy.usb.supported";
constexpr const char kStateKey[] = "sys.thimsy.usb.state";
constexpr const char kResponderKey[] = "sys.thimsy.usb.responder";
// USB Debugging (parity-14): SSH over a CDC NCM link beside MTP. Read
// persist.thimsy.usb.debug ("1" on); publish sys.thimsy.usb.debug
// ("off", "waiting" for a computer, "up" once configured with NCM linked).
constexpr const char kDebugKey[] = "persist.thimsy.usb.debug";
constexpr const char kDebugStateKey[] = "sys.thimsy.usb.debug";
constexpr const char kNcmName[] = "usb0";            // functions/ncm.usb0
constexpr const char kDebugAddress[] = "10.73.0.1/30";   // the device; the computer gets .2
constexpr const char kDebugPeer[] = "10.73.0.2";
constexpr const char kUdhcpdConf[] = "/run/thimsy/usb/udhcpd.conf";
constexpr const char kUdhcpdPid[] = "/run/thimsy/usb/udhcpd.pid";
constexpr unsigned kCompositeProductId = 0x0104;     // Multifunction Composite Gadget, while NCM is linked

constexpr const char kUdhcpdLeases[] = "/run/thimsy/usb/udhcpd.leases";

// What the gadget holds, with debugging off or on (parity-14).
struct GadgetPlan {
    std::vector<std::string> functions;   // configfs function names, in link order
    unsigned productId = 0x0100;   // kProductId (below)
    const char* configuration = "MTP";
    // The device descriptor's class triple: 0/0/0 (each interface says its own) for MTP alone;
    // Misc/IAD (0xEF/0x02/0x01) while composite, which Windows' composite driver needs to bind an
    // interface-association function such as NCM beside MTP.
    unsigned deviceClass = 0x00;
    unsigned deviceSubClass = 0x00;
    unsigned deviceProtocol = 0x00;
};
GadgetPlan gadgetPlan(bool debug);
// sys.thimsy.usb.debug's value.
const char* debugState(bool debug, bool configured);
// BusyBox udhcpd's config: the one computer on the cable, nothing else, on ifname (the NCM
// function's network device, which the kernel names usb%d: functions/ncm.usb0/ifname).
std::string renderUdhcpdConf(const std::string& ifname);
constexpr const char kSerialKey[] = "sys.thimsy.usb.serial";
// Read: Nano's first frame, the drives, the device's name, the release.
constexpr const char kFirstFrameKey[] = "sys.thimsy.nano.first_frame";
constexpr const char kVolumesSerialKey[] = "sys.thimsy.volumes.serial";
constexpr const char kVolumesJson[] = "/run/thimsy/volumes.json";
constexpr const char kSystemNameKey[] = "sys.thimsy.system.name";
constexpr const char kBuildVersionKey[] = "ro.thimsy.build.version";

// ---- Paths ---------------------------------------------------------------------------------------

constexpr const char kConfigfs[] = "/sys/kernel/config";
constexpr const char kGadgetDir[] = "/sys/kernel/config/usb_gadget/thimsy";
constexpr const char kRunDir[] = "/run/thimsy/usb";
constexpr const char kFfsDir[] = "/run/thimsy/usb/ffs";
constexpr const char kFfsName[] = "mtp";              // functions/ffs.mtp; mount -t functionfs mtp
constexpr const char kConfFile[] = "/run/thimsy/usb/umtprd.conf";
constexpr const char kPidFile[] = "/run/thimsy/usb/umtprd.pid";
// What the running responder and the slot binds hold, kept for a session that restarts (renderKept).
constexpr const char kKeptFile[] = "/run/thimsy/usb/slots";
constexpr const char kSlotRoot[] = "/run/thimsy/mtp";
constexpr const char kQueueName[] = "/umtprd";       // umtprd's POSIX message queue
// The queue holds 20 messages (umtprd 1.8.1, src/msgqueue.c; 128 bytes each, well under msgsize_max's
// 8192), and the kernel lets a process that is not root ask for at most msg_max, 10 by default:
// umtprd, as nano, got EINVAL and ended at once.
constexpr const char kQueueMaxSysctl[] = "/proc/sys/fs/mqueue/msg_max";
constexpr long long kQueueMessages = 20;
// Buildroot's umtprd.mk installs it here [guess until the first image; the E2E's tool directory
// stands in for it].
constexpr const char kResponderPath[] = "/usr/sbin/umtprd";
constexpr const char kLogFile[] = "/run/thimsy/log/umtprd.log";
// The responder's user: Nano's, nano, since OA-27's switch (W40-D14c; mtp_plan.md 4.2 "The
// responder's process", in step with Session.cpp's kNanoRunsAsNano and the other modules'
// kRunAsNano). Nano's transfer watch reads /proc/<umtprd>/task/<tid>/io, which the kernel shows
// only to the process's own user (or to one with CAP_SYS_PTRACE): with a root umtprd, a nano Nano
// read nothing, never saw a transfer, and the device could sleep in the middle of a copy. As nano,
// umtprd also creates a PC's files on an ext4 drive as nano, as the plan says.
constexpr bool kRunAsNano = true;
using session::kNanoGid;   // core/Accounts.h
using session::kNanoUid;
// FunctionFS's mount options: "" for a root responder, else "uid=<uid>,gid=<gid>", which gives ep0
// and the endpoint files to the responder's user (0600; mtp_plan.md 3.3 and its reference 21,
// f_fs.c's options).
std::string ffsMountData(bool asNano, uid_t uid, gid_t gid);

// The unit's serial: the published file first, then the device tree's. /run/thimsy is a folder
// Nano's user can make a name in, so the published file counts only as a regular file of the
// session's own user (io/UsbIo.cpp): never a link, a FIFO, or a file nano put there.
constexpr const char kUnitSerialDir[] = "/run/thimsy";
constexpr const char kUnitSerialName[] = "unit-serial";
constexpr size_t kUnitSerialMax = 256;
constexpr const char kDeviceTreeSerial[] = "/proc/device-tree/serial-number";

// The names a computer sees (nano-144 brand-8: the manufacturer is "Thimsy").
constexpr const char kManufacturer[] = "Thimsy";
constexpr const char kFallbackName[] = "Thimsy";
// Linux Foundation's "PTP Gadget", as ROCKNIX (mtp_plan.md 3.3: for the alpha and Phase 0; a
// pid.codes id for v1).
constexpr unsigned kVendorId = 0x1d6b;
constexpr unsigned kProductId = 0x0100;

// ---- Timing --------------------------------------------------------------------------------------

constexpr Ms kBindFirstMs = 100;     // the first bind try, after the responder starts
constexpr Ms kBindRetryMs = 100;
constexpr Ms kBindWindowMs = 2000;   // then failed:bind [guess; M0]
constexpr Ms kReleaseWindowMs = 2000;   // an eject's plain umount of the slot, retried this long [guess; M0]
constexpr Ms kReleaseRetryMs = 100;
constexpr Ms kPollMs = 1000;         // the UDC's state, while a connection is up or coming up
constexpr Ms kSupportedRetryMs = 5000;  // an unsupported gadget is looked at again this often ...
constexpr int kSupportedRetries = 12;     // ... and this many times (a minute) after the start or an event (Usb.h)
constexpr Ms kSteadyMs = 60000;      // a connection this long resets the back-off
// The back-off before the n-th try again (n from 1).
Ms retryDelay(int failures);
// usb.gadget.cable "udc": the wait between a host's leaving and the next responder.
constexpr Ms kUdcRestartMs = 1000;

// ---- The cable -----------------------------------------------------------------------------------

enum class Cable { None, Sdp, Cdp, Dcp };
const char* toString(Cable c);
inline bool isComputer(Cable c) { return c == Cable::Sdp || c == Cable::Cdp; }

// An extcon device's state file ("USB=1\nUSB-HOST=0\nSDP=1\n..."): its USB cable. False when the
// file has no USB device-side line (USB, SDP, CDP or DCP), so it is some other extcon (a jack, the
// host port's). DCP wins over the others (a charger), then CDP, then SDP or USB.
bool extconCable(std::string_view stateText, Cable* out);
// The extcon to read, of every extcon's state file: the first that shows a cable, or else the first
// with a USB device-side line ("" for none). A unit can have two with such a line (the device
// port's PHY and the host port's, which reads USB=0 for ever); the first one alone could be the
// wrong one.
std::string pickExtcon(const std::vector<std::string>& stateTexts);
// A UDC's state file (/sys/class/udc/<udc>/state) as the cable, for usb.gadget.cable "udc".
Cable udcCable(std::string_view udcState);

// ---- device.json's usb.gadget (linux/schema/device.d/usb.schema.json) --------------------------

struct Gadget {
    std::string udc;                     // e.g. "fcc00000.usb"
    std::string cable = "extcon";        // extcon or udc
    std::string maxSpeed = "high-speed";
};
// False (with *why) when there is no block, its udc is missing or not a plain name, or it asks for
// what is not built (a role other than peripheral, an unknown cable source or speed).
bool gadgetFrom(const json::Value& device, Gadget* out, std::string* why);

// ---- Slots ---------------------------------------------------------------------------------------

enum class SlotKind { Game, Sd, Usb };
struct SlotDef {
    const char* dir;    // under kSlotRoot
    const char* name;   // the storage's name on the computer, and in mount: and unmount:
    SlotKind kind;
};
constexpr size_t kSlotCount = 16;   // all uMTP allows (MAX_STORAGE_NB)
const std::array<SlotDef, kSlotCount>& slots();
std::string slotPath(size_t slot);  // kSlotRoot + "/" + dir

// A mounted drive from volumes.json (linux/docs/session.md): only state "mounted" with an id and a
// /storage path. Everything else (checking, ejected, duplicate ...) is never offered.
struct Drive {
    std::string id;
    std::string path;
    std::string kind;     // sd, usb, virtio, other
    bool bootDisk = false;
    // Read-only for Nano: "read_only" (the device), or "ownership" needs_decision, declined or
    // fs_error (an ext4 drive mounted read-only for nano). The computer gets no more than Nano.
    bool readOnly = false;
    std::string dev{};    // its block device, /dev/<name>; "" when volumes.json gives none
};
std::vector<Drive> mountedDrives(const json::Value& volumes);
// The boot card's drive is the game card; another sd drive is an SD card; anything else a USB drive.
SlotKind slotKindFor(const Drive& d);

struct SlotFill {
    std::string id;       // the drive's id; "" for an empty slot
    std::string path;     // its /storage path
    bool readOnly = false;
    uint64_t gen = 0;     // which filling this is (0: empty); a new drive in the slot is a new gen
    bool empty() const { return gen == 0; }
};

// Which drive is in which slot.
class SlotTable {
 public:
    struct Change {
        size_t slot;
        SlotFill before;   // empty when the slot was empty
        SlotFill after;    // empty when the slot empties
    };
    // The drives mounted now: a drive still mounted (same id, path and read-only flag) keeps its
    // slot, one that went empties its slot, a new one takes the lowest free slot of its kind. The
    // changes in slot order, emptyings before fillings; *unplaced gets the ids that found no slot.
    // replaced: the slots whose drive is mounted anew at the same path (a card pulled and put in
    // again unseen, UsbIo::slotIsCurrent): a new filling, though nothing in volumes.json differs.
    std::vector<Change> update(const std::vector<Drive>& drives, std::vector<std::string>* unplaced = nullptr,
                               const std::array<bool, kSlotCount>& replaced = {});
    const SlotFill& at(size_t slot) const { return fill_[slot]; }
    // A session that adopts a live connection puts back what the slot held (renderKept): the
    // filling's new generation.
    uint64_t seed(size_t slot, const std::string& id, const std::string& path, bool readOnly);
    // The slot that holds the drive, or kSlotCount.
    size_t slotOf(const std::string& id) const;
    // Each slot's generation, for SlotSync.
    std::array<uint64_t, kSlotCount> gens() const;

 private:
    std::array<SlotFill, kSlotCount> fill_;
    uint64_t nextGen_ = 1;
};

// What the running responder has in each slot against what the session wants (section 4.2).
class SlotSync {
 public:
    struct Message {
        size_t slot;
        std::string text;   // "mount:SD card" or "unmount:SD card"
        uint64_t then;      // the slot's state in the responder once it is handled
    };
    // A new responder starts with the slots as wanted (its config was rendered from them).
    void started(const std::array<uint64_t, kSlotCount>& want) { have_ = want_ = want; }
    void want(const std::array<uint64_t, kSlotCount>& want) { want_ = want; }
    // An adopted responder: what it has, as kept (kStale for a drive it still shows that is no
    // longer bound: an unmount first).
    void adopt(const std::array<uint64_t, kSlotCount>& have, const std::array<uint64_t, kSlotCount>& want) {
        have_ = have;
        want_ = want;
    }
    const std::array<uint64_t, kSlotCount>& have() const { return have_; }
    static constexpr uint64_t kStale = ~uint64_t(0);
    // The next message for each slot that differs: an unmount first when the slot had another
    // drive, else a mount. Send them in order; after each one sent, sent(m). Ask again after: a slot
    // that changed drive needs two rounds.
    std::vector<Message> pending() const;
    void sent(const Message& m) { have_[m.slot] = m.then; }
    bool inStep() const { return have_ == want_; }

 private:
    std::array<uint64_t, kSlotCount> have_{};
    std::array<uint64_t, kSlotCount> want_{};
};

// ---- What a session that restarts finds ------------------------------------------------------------

// One line per slot that is bound or that the responder still shows:
//   <slot> TAB <bound 0|1> TAB <responder none|same|stale> TAB <ro 0|1> TAB <id> TAB <path>
// "same": the responder shows the bound drive; "stale": it shows a drive that is no longer bound.
struct KeptSlot {
    size_t slot = 0;
    bool bound = false;
    enum class Shown { None, Same, Stale } shown = Shown::None;
    bool readOnly = false;
    std::string id;
    std::string path;
};
std::string renderKept(const SlotTable& table, const std::array<uint64_t, kSlotCount>& bound,
                       const std::array<uint64_t, kSlotCount>& have);
// Lines that do not parse, or name a path outside /storage, are left out.
std::vector<KeptSlot> parseKept(const std::string& text);

// ---- umtprd.conf ---------------------------------------------------------------------------------

struct ConfInfo {
    std::string product;   // the name the computer shows: the system name, else "Thimsy"
    std::string serial;    // serialFor's; "" leaves the line out
    std::string version;   // the release
};
// uMTP's config: loop_on_disconnect 0 (one responder per connection), the sixteen slots in order
// ("rw,removable", with ",notmounted" for an empty one and "ro,removable" for a filled one whose
// drive is read-only), the strings, FunctionFS endpoints under kFfsDir. sync_when_close is left out
// (0: nano-144 mtpjam-4, no fsync per file). The config is read once, when the responder starts: a
// slot filled or changed during the connection keeps the access of its line until the next one,
// and the slot's own bind (UsbIo::bindSlot) is what refuses a write meanwhile.
std::string renderConf(const ConfInfo& info, const std::array<bool, kSlotCount>& filled,
                       const std::array<bool, kSlotCount>& readOnly = {});
// A string fit for a quoted uMTP value: no '"' (it toggles quoting), no '#' (it ends the line even
// inside quotes, mtp_cfg.c is_end_line), no control character; cut to 126 bytes at a whole UTF-8
// character. "" stays "".
std::string confString(std::string_view s);

// The gadget's serial number: a hash of the unit's serial (FNV-1a's steps, 64 bits, 16 upper-case hex
// digits), so a computer keeps one identity per unit without the chip's serial going to it. ""
// for "" (no serial: the gadget has none).
std::string serialFor(std::string_view unitSerial);

// ---- The connection ------------------------------------------------------------------------------

enum class Act { StartResponder, Bind, Unbind, StopResponder, BumpSerial };
enum class BindResult { Ok, Busy, Error };
// A slot's plain unmount at an eject: Busy while the responder has a file of the drive open.
enum class ReleaseResult { Ok, Busy, Error };

// A computer holds the device up (mtp_plan.md 4.6): the screen may go off, the device does not
// suspend and the connection stays, as Android's (its USB controller holds a wakeup source). Held
// while the UDC is configured; for kHostGoneHoldMs while a computer is still on the cable but not
// configured (coming up after a plug-in or a wake, a bus reset, the responder starting again, USB
// Debugging toggled), after which a computer that is off or asleep, or a charger that reads as a
// port, holds nothing; and for kUnplugHoldMs after the cable goes, so the charger's own uevent is
// heard (PlugWake) before the device suspends. A charger that reads as one never holds.
constexpr Ms kHostGoneHoldMs = 10000;
constexpr Ms kUnplugHoldMs = 2000;

class HostHold {
 public:
    // computer: the cable reads a computer. udcCable: the cable is the UDC's state, which also reads
    // "gone" while nothing is bound, so it gets the longer time. asleep: the sleep step has ended the
    // connection.
    void update(bool configured, bool computer, bool udcCable, bool asleep, Ms now);
    bool holds() const { return holds_; }
    // The UDC has read "configured" since the last sleep or forget(): a computer really was there,
    // not only a port that never answered.
    bool used() const { return used_; }
    void forget() { used_ = false; }
    // A computer that was there, or on the cable, has gone and none has come since.
    bool lost() const { return lostAt_ != kNever; }
    // When update has something to do without an event, or kNever.
    Ms deadline() const { return until_; }
    // Once the hold has ended: when the computer went. With the cable pulled that is the pull; with a
    // computer still on the cable (off, asleep, the responder down) it is `now`, the hold's end.
    Ms goneSince(Ms now) const { return !computer_ && lostAt_ != kNever ? lostAt_ : now; }

 private:
    bool holds_ = false;
    bool configured_ = false;
    bool used_ = false;
    bool computer_ = false;
    Ms until_ = kNever;
    Ms lostAt_ = kNever;   // the UDC left "configured", or the computer left the cable
};

// Screen Timeout (persist.thimsy.system.screen_off_timeout, ms) as Nano reads it
// (nanoidle::timeoutFromSetting): 60 s when unset, kNever for Never (not a positive time, or
// Android's Integer.MAX_VALUE).
Ms screenTimeoutMs(const std::string& setting);

// The hold ended behind a dark screen: the device stays up for the screen timeout, counted from the
// computer's going, and only then suspends. Nano, which times the home's sleep, is parked then.
class AfterHold {
 public:
    void start(Ms from, Ms timeout) {
        on_ = true;
        until_ = timeout == kNever ? kNever : from + timeout;
    }
    void cancel() {
        on_ = false;
        until_ = kNever;
    }
    void expire(Ms now) {
        if (on_ && now >= until_) cancel();
    }
    bool on() const { return on_; }
    // When it ends, kNever while off or with Never.
    Ms deadline() const { return until_; }

 private:
    bool on_ = false;
    Ms until_ = kNever;
};

class Connection {
 public:
    // supported: device.json has a usable gadget block and its UDC exists. Unsupported, nothing
    // ever starts.
    // cableFromUdc: the cable is the UDC's state (usb.gadget.cable "udc"). A UDC reads "not
    // attached" for as long as no gadget is bound to it, so such a device cannot wait for a cable
    // before it binds: once Nano has drawn, the responder runs and the gadget stays bound, awake,
    // and the state reads "unplugged" until the UDC shows a host. When a host that was seen goes,
    // the connection ends as at any unplug and the next one starts kUdcRestartMs later (the old
    // responder is only signalled, and must have closed ep0 first). A responder that ends is
    // started again after the back-off, cable or not.
    explicit Connection(bool supported = false, bool cableFromUdc = false)
        : supported_(supported), cableFromUdc_(cableFromUdc) {}

    // Nano has drawn its first frame: connections may start (latched).
    void setReady(Ms now);
    void setCable(Cable c, Ms now);
    // The UDC's state file, read while a connection is up.
    void setUdcState(const std::string& state, Ms now);
    // After Act::StartResponder: the responder's pid, or started(-1) when it could not start.
    void started(pid_t pid, Ms now);
    // A responder ended (any pid; one this connection no longer runs is ignored).
    void exited(pid_t pid, Ms now);
    // After Act::Bind.
    void bindDone(BindResult r, Ms now);
    // The device sleeps (the connection ends first) and wakes (setCable with a fresh read first).
    void sleep(Ms now);
    void wake(Ms now);
    // Nano's usb:transfer:on: a failed connection is tried again now; anything else is kept.
    void transferOn(Ms now);
    // The gadget's shape changed (USB Debugging toggled, parity-14): a connection that is up
    // ends and a new one starts, as a responder restart does.
    void restart(Ms now);
    // The session stops: the connection ends.
    void stop(Ms now);
    // A session that restarts found the UDC bound to the gadget and its umtprd alive: the
    // connection is up as it was (the UDC's state follows with setUdcState, the cable with
    // setCable). Nano's first frame is taken as drawn: the connection could not exist otherwise.
    void adopt(pid_t pid, Ms now);
    // Runs what is due at now (a bind try, a retry).
    void tick(Ms now);

    // What to do, in order, since the last call.
    std::vector<Act> take();

    bool supported() const { return supported_; }
    std::string state() const;
    // The responder this connection runs (0 for none).
    pid_t responder() const { return responder_; }
    bool configured() const { return phase_ == Phase::Up && configured_; }
    // A connection is up or coming up (the module polls the UDC's state then).
    bool active() const { return phase_ == Phase::Starting || phase_ == Phase::Binding || phase_ == Phase::Up; }
    Cable cable() const { return cable_; }
    // The sleep step has run and the wake's has not.
    bool asleep() const { return asleep_; }
    // The next time tick has something to do, or kNever.
    Ms nextDeadline() const;

 private:
    enum class Phase { Down, Starting, Binding, Up, Backoff };
    void evaluate(Ms now);
    void end(bool disconnect);
    void fail(const char* why, Ms now);

    bool supported_ = false;
    bool cableFromUdc_ = false;
    bool hostSeen_ = false;     // cableFromUdc_: this connection has shown a host
    Ms startAt_ = 0;            // cableFromUdc_: no new responder before this
    bool ready_ = false;
    bool asleep_ = false;
    Cable cable_ = Cable::None;
    Phase phase_ = Phase::Down;
    bool configured_ = false;
    bool bound_ = false;
    pid_t responder_ = 0;
    Ms bindAt_ = kNever;
    Ms bindUntil_ = kNever;
    Ms retryAt_ = kNever;
    Ms upSince_ = 0;
    int failures_ = 0;
    std::string why_;
    std::vector<Act> acts_;
};

}  // namespace usb
}  // namespace session
}  // namespace thimsy
