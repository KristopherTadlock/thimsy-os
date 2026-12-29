// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// USB file transfer's system side (core/UsbGadget.h has the decisions; mtp_plan.md 3.3 and 4.2):
// the configfs gadget, FunctionFS, the UDC, the slots' bind mounts, umtprd and its message queue.
//
//   - prepare: configfs mounted at /sys/kernel/config when it is not, then the gadget
//     usb_gadget/thimsy (ids 1d6b:0100, bcdUSB 0x0200, max_speed from device.json, strings
//     manufacturer "Thimsy", product the device's model, serialnumber the hashed unit serial;
//     configs/c.1 with MaxPower 500, bmAttributes 0xC0 and configuration "MTP"; functions/ffs.mtp
//     linked into c.1), FunctionFS ("mtp") mounted at /run/thimsy/usb/ffs, and the slots' folder
//     /run/thimsy/mtp: a 64 KiB tmpfs with the sixteen slot folders, remounted read-only (an empty
//     slot refuses every write, EROFS) and made shared, so the binds made in it later reach the
//     responder's namespace (a slave, as Nano's). Nothing is bound to the UDC here.
//   - bind and unbind write the gadget's UDC file: the UDC's name, or "" (an empty write unbinds).
//     The kernel answers EBUSY while umtprd has not written its descriptors yet.
//   - The slots: a slot's drive is mounted from its /storage path onto the slot's folder as well
//     (io/LaunchViews.h bindFollowing; slotMountFlags, read-only for a read-only drive) and detached lazily (MNT_DETACH: the drive may
//     already be gone). Binds exist only while a connection does (CU-W40-D8-3).
//   - The responder: umtprd.conf written, any old /umtprd queue removed (mq_unlink: a queue left by
//     a crashed responder would replay its messages, and one made by root before the responder
//     could refuse it), then umtprd started in its own process group, in the eMMC jail Nano gets
//     (Context::launchJail: the eMMC masked, /sys/class/typec and /sys/kernel/config hidden), with
//     its output in /run/thimsy/log/umtprd.log and its pid in /run/thimsy/usb/umtprd.pid. It runs as
//     nano (1000:1000, no other group, no_new_privs: core/UsbGadget.h kRunAsNano), as Nano does
//     since OA-27's switch, and FunctionFS is mounted for that user (ffsMountData). stop sends SIGTERM to its group (umtprd sets
//     no handler: it ends at once).
//   - send opens the queue write-only and non-blocking, never O_CREAT (a queue made by the session
//     would be root's), and sends the text and its NUL, as `umtprd -cmd:` does.
//   - A session that restarts: liveConnection finds a connection a session before left whole (the
//     gadget's UDC file names the UDC and the pid file a live umtprd), which the module adopts
//     (watchExit: a pidfd for its end; readKept: what its slots held, /run/thimsy/usb/slots, kept
//     with writeKept after each change). Anything less is a leftover: clearLeftover unbinds the
//     UDC, sends SIGTERM to a live umtprd the pid file names, detaches the slots and removes the
//     kept file (W40-D8d, mtp_plan.md 4.2).
//   - writeOut: a child the session does not wait for writes out what the kernel still holds of a
//     drive's files (writeOutDrive). It opens the drive's block device, never a folder of the drive,
//     so an eject's plain umount does not find the drive busy; an umount meanwhile waits only for
//     what it would write itself, and returns when all of it is written.
//   - An eject: releaseSlot unmounts the slot's bind with a plain umount (no MNT_DETACH), so it
//     fails with EBUSY while the responder has a file of the drive open; the module retries it
//     with pause between tries.
//
// On fake hardware (--fake-hw) configfs, FunctionFS and the tmpfs are folders under the root, the
// binds and the queue's messages are lines in <root>/run/fake-hw/usb.log, mq_unlink is skipped, the
// responder is the tool directory's umtprd (no jail), and the UDC file is a plain file. A slot's
// release is busy while <root>/run/fake-hw/usb-busy exists, and pause does not sleep. A write-out is a
// line too, and its child ends at once.
#pragma once

#include <sys/types.h>

#include <memory>
#include <string>

#include "core/Module.h"
#include "core/UsbGadget.h"

namespace thimsy {
namespace session {
namespace usb {

constexpr const char kFakeLog[] = "/run/fake-hw/usb.log";
constexpr const char kFakeBusy[] = "/run/fake-hw/usb-busy";

enum class SendResult { Ok, Again, Error };

// The mount(2) flags of a slot's bind. The bind's remount replaces every flag it took from the drive's
// own mount but the atime ones, so these say again what VolumePolicy's mountOptions gives a drive:
// nosuid, nodev, noexec and nosymfollow (a link on an ext4 card leads umtprd nowhere, ROOT-ORDERS-2).
unsigned long slotMountFlags(bool readOnly);

// Whether the folder bind is on the same filesystem as the folder source (their device number), which it
// was bound from. True when source cannot be looked at: there is nothing better to bind then.
bool bindIsOf(const std::string& bind, const std::string& source);

// Writes out what the filesystem on the block device dev (/dev/<name>) still holds in memory, and what
// the drive holds in its own cache. Waits for it: a slow card can take a minute. False (with *err)
// when dev is no block device or the kernel says it failed (the drive was pulled).
bool writeOutDrive(const std::string& dev, std::string* err);

class UsbIo {
 public:
    virtual ~UsbIo() = default;

    // Whether /sys/class/udc/<udc> exists.
    virtual bool udcExists(const std::string& udc) = 0;
    // The gadget, FunctionFS and the slots' folder (above). Idempotent. False with *err.
    // debug (parity-14): also link ncm.usb0 beside ffs.mtp, with the composite product id
    // and the "MTP + Debug" configuration; without it, the link is removed again.
    virtual bool prepare(const Gadget& g, const std::string& model, const std::string& serial,
                         bool debug, std::string* err) = 0;
    // The debug link (parity-14): the NCM function's network device (its configfs ifname, usb0
    // when unreadable) up at kDebugAddress with BusyBox udhcpd serving the one computer, or down
    // again. Idempotent. Each ip call is waited on for at most a second.
    virtual void debugLink(bool /*up*/) {}
    // With an adopted connection: takes over the debug link a session before left up (its udhcpd, by
    // the pid file), so it is not started twice and debugLink(false) ends it. Whether there was one.
    virtual bool adoptDebugLink() { return false; }
    // /sys/class/udc/<udc>/state ("" when unreadable).
    virtual std::string udcState(const std::string& udc) = 0;
    // The text of the extcon state file that has a USB device-side line (extconCable), "" if none.
    virtual std::string extconState() = 0;
    // The unit's serial (kUnitSerialName in kUnitSerialDir, else kDeviceTreeSerial), "" if none.
    virtual std::string unitSerial() = 0;

    virtual BindResult bind(const std::string& udc) = 0;
    virtual void unbind() = 0;

    virtual bool bindSlot(size_t slot, const SlotFill& fill, std::string* err) = 0;
    virtual void unbindSlot(size_t slot) = 0;
    // Whether the slot's bind still shows the drive mounted at path (/storage/<id>). False when the
    // card was pulled and put in again: the bind keeps the old filesystem, whose device is gone, and
    // the card's new mount has another device number while it does.
    virtual bool slotIsCurrent(size_t slot, const std::string& path) = 0;
    // An eject's plain unmount of the slot (above); Ok when nothing is mounted there.
    virtual ReleaseResult releaseSlot(size_t slot) = 0;
    virtual void pause(Ms ms) = 0;
    // Starts writeOutDrive(dev) in a child (above); onExit runs on the session's loop when it is
    // reaped, exit 0 for true. Its pid, or -1.
    virtual pid_t writeOut(const std::string& dev, Services::ExitFn onExit) = 0;

    // Writes conf, removes the old queue, starts umtprd; onExit runs on the session's loop when it
    // is reaped. Its pid, or -1. The kernel's limit on a queue's length is raised for it first
    // (kQueueMaxSysctl).
    virtual pid_t startResponder(const std::string& conf, Services::ExitFn onExit) = 0;
    virtual void stopResponder(pid_t pid) = 0;
    // The last line of the responder's log, "" when there is none: why it ended by itself.
    virtual std::string responderLastLine() { return std::string(); }
    virtual SendResult send(const std::string& text) = 0;

    // At start: a connection a session before left whole, its umtprd's pid (0: none).
    virtual pid_t liveConnection(const std::string& udc) = 0;
    // A descriptor that becomes readable when pid ends (a pidfd), or -1.
    virtual int watchExit(pid_t pid) = 0;
    virtual std::string readKept() = 0;
    // "" removes the file.
    virtual void writeKept(const std::string& text) = 0;
    // At start: what a session before left (above).
    virtual void clearLeftover() = 0;
};

std::unique_ptr<UsbIo> makeUsbIo(Context& ctx);

}  // namespace usb
}  // namespace session
}  // namespace thimsy
