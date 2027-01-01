// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The Usb module: USB file transfer on Linux (MTP-A; mtp_plan.md stage M4; W40-D8c; linux/docs/
// session.md "Usb"; DECISIONS.md CU-W40-D8-3). The handheld is the USB device and uMTP-Responder
// (umtprd) answers the computer; the session owns the gadget and the responder, since Nano may not
// write configfs (OA-27). core/UsbGadget.h has the rules, io/UsbIo.h the system calls.
//
//   - Supported (sys.thimsy.usb.supported=1, which shows Nano's File Transfer row through
//     Cap::Mtp) when device.json has a usable usb.gadget block, its UDC exists and the gadget,
//     FunctionFS and the slots' folder could be made. A block device.json does not give is final;
//     a UDC that is not there yet (the port in host role at boot, a controller probing late) or a
//     gadget that could not be made yet is looked at again on a udc/extcon uevent, on Nano's
//     first frame, on the wake and on Nano's usb:transfer:on, and every kSupportedRetryMs for
//     kSupportedRetries looks after the start and after each of those (CU-GROUP-W40-2), so File
//     Transfer appears when the hardware does, without a session restart. Until then 0, with the
//     reason in the log (once per reason), and nothing else happens.
//   - Always on, as nano-144 (CU-W40-D8-2): after Nano's first frame (sys.thimsy.nano.first_frame,
//     latched), a computer on the cable (an extcon uevent, or the UDC's state for cable "udc") gets
//     a connection: the slots' drives bound, umtprd.conf rendered, umtprd started, the UDC bound
//     (core/UsbGadget.h). Unplug, a charger, sleep (a step before the sync) or the session's stop
//     end it: unbind, SIGTERM, the binds detached, sys.thimsy.usb.serial bumped.
//   - What a computer copied is written out when it goes: once the UDC no longer reads "configured"
//     (cable out, the gadget unbound, umtprd's end, the computer off or asleep with the cable in),
//     each writable drive in a slot gets a child that writes it out (UsbIo::writeOut), so a card
//     pulled soon after holds the last files. The session never waits for it. One child a drive at a
//     time; a computer that goes again meanwhile has the drive written once more after it. Not at a
//     sleep (its own sync comes right after) nor at the session's stop (rcK writes everything).
//   - Nano's request usb:transfer:on (the File Transfer row): "ok", keeping a connection that is up
//     and trying a failed one again now; "error:unsupported" where the gadget is not.
//   - The drives: at each sys.thimsy.volumes.serial the module reads volumes.json and moves the slot
//     table (core/UsbGadget.h SlotTable). While a connection runs, a drive that went is unmounted on
//     the computer ("unmount:<slot name>", once the UDC is configured) and its bind detached; a new
//     one is bound and mounted ("mount:<slot name>"). A message the queue refuses (EAGAIN) is sent
//     again at the next look at the UDC (every second while a connection runs).
//   - A computer connected keeps the device from suspending (core/UsbGadget.h HostHold; mtp_plan.md
//     4.6), as Android does: a sleep (Power, the screen timeout, the lid) turns the screen off and
//     dozes, Nano parked (sys.thimsy.power.held), the connection up. The computer gone, the screen
//     still off, the device waits out the Screen Timeout from then (usb::AfterHold; Never: it stays
//     up) and then suspends; a wake ends the wait, a computer back holds again, a closed lid (an
//     explicit sleep) suspends at once. No wait either when no computer ever configured the device
//     (a port in a PC that is off or asleep), or when the screen went off after the computer had
//     (an explicit sleep): those suspend when the hold ends. No polling of its own: the uevents and the looks a
//     connection already has, and one timer for the hold's and the wait's ends.
//   - Publishes sys.thimsy.usb.state, sys.thimsy.usb.responder (umtprd's pid while it runs for a
//     connection; Nano's transfer watch, OA-81, reads its byte count) and sys.thimsy.usb.serial.
//
// Nothing per frame: a timer only while a connection is up or coming up (the UDC's state, once a
// second), during a bind's retries and a back-off, always once a second for cable "udc", or for the
// first minute of looks for a gadget that is not there yet (kSupportedRetries).
#pragma once

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/Module.h"
#include "core/UsbGadget.h"
#include "io/UsbIo.h"

namespace thimsy {
namespace session {

class UsbModule : public Module {
 public:
    UsbModule() = default;
    explicit UsbModule(std::unique_ptr<usb::UsbIo> io) : io_(std::move(io)) {}

    static constexpr int kSleepRank = sleeprank::kSync - 50;   // after the radios, before the sync
    static constexpr int kWakeRank = sleeprank::kWakeWifi + 60;
    static constexpr const char* kStepOff = "end-connection";
    static constexpr const char* kStepOn = "read-cable";

    const char* name() const override { return "Usb"; }
    void declare(Declarations& d) override;
    bool start(Context& ctx) override;
    void stop(Context& ctx) override;
    std::string onRequest(Context& ctx, const Request& r) override;
    void onUevent(Context& ctx, const Uevent& ev) override;
    void onKeyChanged(Context& ctx, const std::string& key, const std::string& value) override;
    void onTimer(Context& ctx, int id) override;
    void onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) override;
    void onFdReady(Context& ctx, int fd, int id) override;
    std::string releaseDrive(Context& ctx, const std::string& id) override;
    std::string dozeReason(Context& ctx) override;
    bool dozeParksNano(Context& ctx) override;

    // For the tests.
    const usb::Connection& connection() const { return conn_; }
    const usb::SlotTable& slotTable() const { return table_; }

 private:
    static constexpr int kTick = 1;
    static constexpr int kAdoptedExit = 1;   // watchFd id: the adopted umtprd's pidfd

    // The supported decision (above): true when the gadget is usable now. Called at the start and
    // again while it is not, for the reasons that can change under a running session. `event` is
    // false only for the retry timer's own look, which does not open a new window of looks.
    bool ensureSupported(Context& ctx, bool event);
    void readCable(Context& ctx);
    void noteUevent(Context& ctx, const Uevent& ev);   // logs only
    std::string readUdc(Context& ctx);                  // the UDC's state, logged when it changed
    void readDrives(Context& ctx);
    void applyDrives(Context& ctx);
    void adopt(Context& ctx, pid_t pid);
    void responderEnded(Context& ctx, pid_t pid, const std::string& how);
    void closeExitFd(Context& ctx);
    void run(Context& ctx);
    void startResponder(Context& ctx);
    void detachAll();
    void writeOutDrives(Context& ctx);
    void writeOut(Context& ctx, const std::string& dev);
    void flush(Context& ctx);
    void publish(Context& ctx);
    void updateHold(Context& ctx);

    std::unique_ptr<usb::UsbIo> io_;
    usb::Gadget gadget_;
    usb::Connection conn_;
    usb::HostHold hold_;
    usb::AfterHold after_;
    bool screenWasOff_ = false;   // at the last updateHold
    bool sleptAlone_ = false;     // the screen went off after the computer had: no AfterHold
    usb::SlotTable table_;
    usb::SlotSync sync_;
    std::array<uint64_t, usb::kSlotCount> bound_{};   // the filling bound on each slot's folder (0: none)
    pid_t pid_ = 0;                                    // the responder this module started (or adopted) last
    std::vector<usb::Drive> drives_;                   // volumes.json's mounted drives, as last read
    bool shown_ = false;                               // a computer has the drives, not written out since
    std::map<std::string, bool> writing_;              // devices being written out; true: once more after
    int exitFd_ = -1;                                  // the adopted responder's pidfd
    std::string kept_;                                 // what writeKept wrote last
    bool debug_ = false;                               // USB Debugging (persist.thimsy.usb.debug)
    bool debugLinkUp_ = false;                         // usb0 + udhcpd are up
    bool noExtconLogged_ = false;
    std::map<std::string, std::string> noted_;   // noteUevent's last line, by source
    std::string udc_;                            // readUdc's last state
    bool retryable_ = false;      // unsupported for a reason that can change (no UDC yet, prepare)
    int retriesLeft_ = 0;         // the timer's looks left in this window (kSupportedRetries)
    std::string unsupportedWhy_;  // the last reason logged, so a retry does not repeat it
};

std::unique_ptr<Module> makeUsbModule();

}  // namespace session
}  // namespace thimsy
