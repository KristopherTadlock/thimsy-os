// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Usb.h"

#include <unistd.h>

#include <algorithm>
#include <utility>
#include <vector>

#include "io/Proc.h"
#include "thimsy/atomic_file.h"
#include "thimsy/boot_marks.h"

namespace thimsy {
namespace session {

using namespace usb;

namespace {

constexpr const char* kPowerStateKey = "sys.thimsy.power.state";                     // the session
constexpr const char* kScreenTimeoutKey = "persist.thimsy.system.screen_off_timeout";   // Nano's setting

bool screenIsOff(Context& ctx) { return ctx.store().get(kPowerStateKey) == "sleeping"; }

// Written only on a change: a write of the same value still wakes every reader of the folder, and a
// connection is looked at once a second.
void putKey(Context& ctx, const char* key, const std::string& value) {
    if (ctx.store().get(key) != value) ctx.store().set(key, value);
}

}  // namespace

void UsbModule::declare(Declarations& d) {
    d.verb(kVerbPrefix)
        .uevents("extcon")
        .uevents("udc")
        .uevents("power_supply")   // only logged (noteUevent): a charger's news with no cable's
        .watch(kFirstFrameKey)
        .watch(bootmarks::kDeferredDoneKey)
        .watch(kVolumesSerialKey)
        .watch(kDebugKey)
        .watch(kPowerStateKey)
        .sleepStep(SleepPhase::PreSuspend, kSleepRank, kStepOff)
        .sleepStep(SleepPhase::PostWake, kWakeRank, kStepOn);
}

bool UsbModule::start(Context& ctx) {
    if (!io_) io_ = makeUsbIo(ctx);
    ensureSupported(ctx, true);
    return true;
}

// The supported decision (Usb.h): made at the start, and made again while the reason it failed
// can change under a running session -- a port in host role at boot, a controller that probes
// later, configfs not ready. device.json's block cannot change, so its absence is final.
// `event`: something happened that can change the answer (the start, a uevent, Nano's first frame,
// the wake, a request), which opens a new window of kSupportedRetries timer looks; the timer's own
// looks do not, so a gadget that never comes costs nothing after the window.
bool UsbModule::ensureSupported(Context& ctx, bool event) {
    if (conn_.supported()) return true;
    if (event) retriesLeft_ = kSupportedRetries;
    std::string why;
    bool supported = gadgetFrom(ctx.device(), &gadget_, &why);
    retryable_ = false;
    if (supported && !io_->udcExists(gadget_.udc)) {
        why = "no UDC " + gadget_.udc;
        supported = false;
        retryable_ = true;
    }
    debug_ = ctx.store().get(kDebugKey) == "1";
    // A connection a session before left whole is taken over; anything less is cleared.
    const pid_t live = supported ? io_->liveConnection(gadget_.udc) : 0;
    if (supported && live <= 0) {
        io_->clearLeftover();
        const std::string model = ctx.device()["model"].asString();
        if (!io_->prepare(gadget_, confString(model), serialFor(io_->unitSerial()), debug_, &why)) {
            if (why != unsupportedWhy_) ctx.kmsg("no file transfer: " + why);
            supported = false;
            retryable_ = true;
        }
    }
    putKey(ctx, kSupportedKey, supported ? "1" : "0");
    conn_ = Connection(supported, gadget_.cable == "udc");
    if (!supported) {
        if (why != unsupportedWhy_) ctx.log("no file transfer: " + why);
        unsupportedWhy_ = why;
        putKey(ctx, kStateKey, "");
        putKey(ctx, kResponderKey, "");
        if (retryable_ && retriesLeft_ > 0) {
            --retriesLeft_;
            ctx.setTimerIn(kTick, kSupportedRetryMs);
        }
        return false;
    }
    if (!unsupportedWhy_.empty()) ctx.log("file transfer is supported now (" + gadget_.udc + ")");
    unsupportedWhy_.clear();
    retryable_ = false;
    if (live > 0) adopt(ctx, live);
    readDrives(ctx);
    readCable(ctx);
    // A session that starts again after Nano's first frame does not wait for another. The deferred
    // services also run when Nano never draws (Supervisor.h), and then the cable is the way in to
    // find out why, so their end counts as well (CU-FIRST-BOOT-17).
    if (ctx.store().get(kFirstFrameKey) == "1" || ctx.store().get(bootmarks::kDeferredDoneKey) == "1")
        conn_.setReady(ctx.now());
    run(ctx);
    return true;
}

void UsbModule::adopt(Context& ctx, pid_t pid) {
    // The slots as the last session kept them; volumes.json is read right after and changes them
    // as for any change (unmount: and detach for a drive that went, bind and mount: for a new one).
    std::array<uint64_t, kSlotCount> have{};
    kept_ = io_->readKept();   // so the first change writes the file again
    for (const KeptSlot& k : parseKept(kept_)) {
        if (k.bound) bound_[k.slot] = table_.seed(k.slot, k.id, k.path, k.readOnly);
        if (k.shown == KeptSlot::Shown::Same) have[k.slot] = bound_[k.slot];
        if (k.shown == KeptSlot::Shown::Stale) have[k.slot] = SlotSync::kStale;
    }
    sync_.adopt(have, bound_);
    conn_.adopt(pid, ctx.now());
    shown_ = true;   // that session's computer may have gone since
    conn_.setUdcState(readUdc(ctx), ctx.now());
    // The debug link of that session too: run() keeps it, or ends it when USB Debugging went off.
    debugLinkUp_ = io_->adoptDebugLink();
    pid_ = pid;
    exitFd_ = io_->watchExit(pid);
    if (exitFd_ >= 0 && !ctx.watchFd(exitFd_, kAdoptedExit)) {
        close(exitFd_);
        exitFd_ = -1;
    }
    if (exitFd_ < 0) ctx.log("cannot watch the adopted umtprd's end");
    ctx.log("adopted umtprd " + std::to_string(pid) + " and its connection");
}

void UsbModule::onFdReady(Context& ctx, int fd, int id) {
    if (id != kAdoptedExit || fd != exitFd_) return;
    const pid_t pid = pid_;
    closeExitFd(ctx);
    responderEnded(ctx, pid, "ended");
}

void UsbModule::closeExitFd(Context& ctx) {
    if (exitFd_ < 0) return;
    ctx.unwatchFd(exitFd_);
    close(exitFd_);
    exitFd_ = -1;
}

void UsbModule::responderEnded(Context& ctx, pid_t pid, const std::string& how) {
    ctx.log("umtprd " + std::to_string(pid) + " " + how);
    if (pid == pid_) pid_ = 0;
    conn_.exited(pid, ctx.now());
    run(ctx);
}

std::string UsbModule::releaseDrive(Context& ctx, const std::string& id) {
    if (!conn_.supported() || pid_ <= 0) return "";
    const size_t slot = table_.slotOf(id);
    if (slot >= kSlotCount || bound_[slot] == 0) return "";
    // The computer is told first (once it has configured the device), then the bind goes with a
    // plain umount, retried while umtprd still has a file of the drive open (mtp_plan.md 4.4).
    const uint64_t gen = bound_[slot];
    bound_[slot] = 0;
    sync_.want(bound_);
    if (conn_.configured()) flush(ctx);
    ReleaseResult r = io_->releaseSlot(slot);
    for (Ms waited = 0; r == ReleaseResult::Busy && waited < kReleaseWindowMs; waited += kReleaseRetryMs) {
        io_->pause(kReleaseRetryMs);
        r = io_->releaseSlot(slot);
    }
    if (r != ReleaseResult::Ok) {
        // Still bound: the computer gets the drive back (mount: after the unmount: in the queue).
        bound_[slot] = gen;
        sync_.want(bound_);
        if (conn_.configured()) flush(ctx);
        run(ctx);
        ctx.log(std::string("eject of ") + id + ": its MTP slot is " + (r == ReleaseResult::Busy ? "busy" : "stuck"));
        return r == ReleaseResult::Busy ? "busy: a computer is copying a file on it" : "its file transfer slot could not be detached";
    }
    // The table lets the drive go now; a failed eject brings it back with the next volumes.json.
    drives_.erase(std::remove_if(drives_.begin(), drives_.end(), [&](const Drive& d) { return d.id == id; }), drives_.end());
    applyDrives(ctx);
    run(ctx);
    return "";
}

void UsbModule::stop(Context& ctx) {
    conn_.stop(ctx.now());
    shown_ = false;   // no child at a shutdown: rcK writes everything
    run(ctx);
}

std::string UsbModule::dozeReason(Context& ctx) {
    if (hold_.holds()) return "a computer is connected over USB";
    // Asked before the key watch has told of a wake too: a sleep from a lit screen never waits.
    if (after_.on() && screenIsOff(ctx) && !ctx.lidClosed()) return "the computer is gone: the screen timeout runs";
    return std::string();
}

bool UsbModule::dozeParksNano(Context&) { return hold_.holds(); }

void UsbModule::updateHold(Context& ctx) {
    const bool held = hold_.holds();
    const bool waiting = after_.on();
    const bool off = screenIsOff(ctx);
    // A screen turned off when the computer had already gone is an explicit sleep: no wait. Asked
    // before the update, so a pull first seen in this look came after the screen.
    if (!off || conn_.configured()) {
        sleptAlone_ = false;
    } else if (!screenWasOff_) {
        sleptAlone_ = hold_.lost();
    }
    screenWasOff_ = off;
    hold_.update(conn_.configured(), isComputer(conn_.cable()), gadget_.cable == "udc", conn_.asleep(), ctx.now());
    // A computer whose hold ended with the screen lit is over with.
    if (!hold_.holds() && !off) hold_.forget();
    if (hold_.holds() || conn_.asleep() || !off || ctx.lidClosed()) {
        after_.cancel();
    } else if (held && hold_.used() && !sleptAlone_) {
        after_.start(hold_.goneSince(ctx.now()), screenTimeoutMs(ctx.store().get(kScreenTimeoutKey)));
    }
    after_.expire(ctx.now());
    // A doze held only for the computer, or for the wait after it, ends.
    if (hold_.holds() != held || after_.on() != waiting) ctx.dozeReasonChanged();
}

std::string UsbModule::onRequest(Context& ctx, const Request& r) {
    if (r.arg != kTransferOn) return "error:unknown request usb:" + r.arg;
    if (!ensureSupported(ctx, true)) return "error:unsupported";
    conn_.transferOn(ctx.now());
    run(ctx);
    return "ok";
}

void UsbModule::onUevent(Context& ctx, const Uevent& ev) {
    // The charger's news never changes what this module does; it is only noted.
    if (ev.subsystem == "power_supply") {
        if (conn_.supported()) noteUevent(ctx, ev);
        return;
    }
    // A udc or extcon uevent is the controller arriving (or its role changing): the moment an
    // unsupported gadget may become supported (Usb.h).
    if (!ensureSupported(ctx, true)) return;
    readCable(ctx);
    noteUevent(ctx, ev);
    if (conn_.active()) conn_.setUdcState(readUdc(ctx), ctx.now());
    run(ctx);
}

// What the kernel shows when it says something about the port, logged when it differs from the last
// time for that source: a cable that is not seen is then either no uevent, or an extcon that reads
// nothing while the charger reads online.
void UsbModule::noteUevent(Context& ctx, const Uevent& ev) {
    std::string source = ev.subsystem;
    std::string line;
    if (source == "power_supply") {
        const std::string name = ev.get("POWER_SUPPLY_NAME", "?");
        source += " " + name;
        line = "online=" + ev.get("POWER_SUPPLY_ONLINE", "-") + ", ";
    }
    if (gadget_.cable == "extcon") {
        std::string extcon = io_->extconState();
        std::replace(extcon.begin(), extcon.end(), '\n', ' ');
        line += "extcon " + extcon + ", ";
    }
    line += std::string("cable ") + toString(conn_.cable()) + ", udc " + io_->udcState(gadget_.udc);
    std::string& last = noted_[source];
    if (line == last) return;
    last = line;
    ctx.log("uevent " + source + ": " + line);
}

std::string UsbModule::readUdc(Context& ctx) {
    const std::string state = io_->udcState(gadget_.udc);
    if (state != udc_) {
        udc_ = state;
        ctx.log("udc " + state);
    }
    return state;
}

void UsbModule::onKeyChanged(Context& ctx, const std::string& key, const std::string& value) {
    if (key == kPowerStateKey) {
        if (conn_.supported()) run(ctx);   // a wake ends the wait after the computer
        return;
    }
    if (key == kDebugKey) {
        const bool on = value == "1";
        if (!conn_.supported()) {
            // Read again by ensureSupported. Not run(): with no connection it has no deadline of its
            // own and would cancel kTick, which is the retry timer now.
            debug_ = on;
            publish(ctx);
            return;
        }
        if (on != debug_) {
            debug_ = on;
            // The gadget's shape changes: a connection that is up ends and a new one starts
            // (unbind, re-prepare, bind), as a responder restart does. A copy in flight is
            // interrupted; Nano's notice says so (fileTransferActive).
            if (conn_.active()) conn_.restart(ctx.now());
        }
        run(ctx);
        return;
    }
    // Nano's first frame is a retry moment; a volumes change is not (it comes often at boot, and
    // the timer and the uevents already cover a controller arriving).
    const bool started = key == kFirstFrameKey || key == bootmarks::kDeferredDoneKey;
    if (!conn_.supported() && !(started && ensureSupported(ctx, true))) return;
    if (started && value == "1") {
        conn_.setReady(ctx.now());
    } else if (key == kVolumesSerialKey) {
        readDrives(ctx);
    }
    run(ctx);
}

void UsbModule::onTimer(Context& ctx, int) {
    if (!ensureSupported(ctx, false)) return;   // the retry timer, while unsupported
    if (gadget_.cable == "udc") readCable(ctx);
    if (conn_.active()) conn_.setUdcState(readUdc(ctx), ctx.now());
    conn_.tick(ctx.now());
    run(ctx);
}

void UsbModule::onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) {
    if (!conn_.supported()) {
        // The wake is another moment the controller may have come up in its device role.
        if (phase == SleepPhase::PostWake && id == kStepOn) ensureSupported(ctx, true);
        return;
    }
    if (phase == SleepPhase::PreSuspend && id == kStepOff) {
        // The computer sees an unplug, before the sync; umtprd is never frozen while bound.
        conn_.sleep(ctx.now());
        shown_ = false;   // that sync writes the drives out
    } else if (phase == SleepPhase::PostWake && id == kStepOn) {
        readCable(ctx);
        conn_.wake(ctx.now());
    }
    run(ctx);
}

void UsbModule::readCable(Context& ctx) {
    Cable c = Cable::None;
    if (gadget_.cable == "udc") {
        c = udcCable(io_->udcState(gadget_.udc));
    } else if (!extconCable(io_->extconState(), &c)) {
        c = Cable::None;
        if (!noExtconLogged_) {
            ctx.log("no USB extcon: a computer is never seen (device.json usb.gadget.cable)");
            noExtconLogged_ = true;
        }
    }
    if (c != conn_.cable()) ctx.log(std::string("cable ") + toString(c));
    conn_.setCable(c, ctx.now());
}

void UsbModule::readDrives(Context& ctx) {
    std::string text;
    json::Value doc;
    if (!readFile(ctx.path(kVolumesJson), &text) || !json::parse(text, &doc)) return;
    drives_ = mountedDrives(doc);
    applyDrives(ctx);
}

void UsbModule::applyDrives(Context& ctx) {
    // A card pulled and put in again before this module looked (the session was busy, or was started
    // again meanwhile) reads the same in volumes.json, but its slot still shows the filesystem of the
    // card that was pulled: what a computer copied there would be lost without an error.
    std::array<bool, kSlotCount> replaced{};
    for (size_t s = 0; s < kSlotCount; ++s) {
        replaced[s] = bound_[s] != 0 && !io_->slotIsCurrent(s, table_.at(s).path);
    }
    std::vector<std::string> unplaced;
    const std::vector<SlotTable::Change> changes = table_.update(drives_, &unplaced, replaced);
    for (const std::string& id : unplaced) ctx.log("drive " + id + " is not offered: every slot of its kind is full");
    for (const SlotTable::Change& c : changes) {
        if (replaced[c.slot] && c.after.id == c.before.id) ctx.log("drive " + c.after.id + " was put in again");
    }
    if (pid_ <= 0) return;   // no connection: the next one binds from the table
    // Emptyings first: the computer is told, then the bind is detached (lazily: the drive may be gone).
    for (const SlotTable::Change& c : changes) {
        if (c.before.empty() || bound_[c.slot] == 0) continue;
        bound_[c.slot] = 0;
        sync_.want(bound_);
        if (conn_.configured()) flush(ctx);
        io_->unbindSlot(c.slot);
    }
    for (const SlotTable::Change& c : changes) {
        if (c.after.empty()) continue;
        std::string err;
        if (!io_->bindSlot(c.slot, c.after, &err)) {
            ctx.log(err);
            continue;
        }
        bound_[c.slot] = c.after.gen;
    }
    sync_.want(bound_);
}

void UsbModule::startResponder(Context& ctx) {
    // The gadget as the plan now says (USB Debugging may have toggled since start).
    std::string why;
    const std::string model = ctx.device()["model"].asString();
    if (!io_->prepare(gadget_, confString(model), serialFor(io_->unitSerial()), debug_, &why))
        ctx.log("gadget prepare: " + why);
    // USB Debugging's restart stops the old responder and starts this one in one go, so the old
    // connection's binds are still there. A second bind over one would leave the first in place when
    // the slot is let go: an ejected card would stay mounted.
    detachAll();
    std::array<bool, kSlotCount> filled{};
    std::array<bool, kSlotCount> readOnly{};
    for (size_t s = 0; s < kSlotCount; ++s) {
        const SlotFill& f = table_.at(s);
        if (f.empty()) continue;
        std::string err;
        if (io_->bindSlot(s, f, &err)) {
            bound_[s] = f.gen;
            filled[s] = true;
            readOnly[s] = f.readOnly;
        } else {
            ctx.log(err);
        }
    }
    sync_.started(bound_);
    ConfInfo info;
    info.product = ctx.store().get(kSystemNameKey);
    info.serial = serialFor(io_->unitSerial());
    info.version = ctx.store().get(kBuildVersionKey);
    Context* c = &ctx;
    pid_ = io_->startResponder(renderConf(info, filled, readOnly), [this, c](pid_t pid, int status) {
        const int code = exitCodeOf(status);
        // What it failed on is only in its own log.
        const std::string why = code > 0 ? io_->responderLastLine() : std::string();
        responderEnded(*c, pid, "exited " + std::to_string(code) + (why.empty() ? "" : ": " + why));
    });
    if (pid_ > 0) ctx.log("umtprd " + std::to_string(pid_) + " started");
    conn_.started(pid_, ctx.now());
}

void UsbModule::detachAll() {
    for (size_t s = 0; s < kSlotCount; ++s) {
        if (bound_[s] == 0) continue;
        io_->unbindSlot(s);
        bound_[s] = 0;
    }
}

// The drives a computer could write to, each in a child of its own: a drive that stopped answering
// does not keep the others waiting.
void UsbModule::writeOutDrives(Context& ctx) {
    for (const Drive& d : drives_) {
        if (d.readOnly || d.dev.empty() || table_.slotOf(d.id) >= kSlotCount) continue;
        const auto running = writing_.find(d.dev);
        if (running != writing_.end()) {
            running->second = true;   // it may have passed what was copied since it started
        } else {
            writeOut(ctx, d.dev);
        }
    }
}

void UsbModule::writeOut(Context& ctx, const std::string& dev) {
    writing_[dev] = false;
    Context* c = &ctx;
    const pid_t pid = io_->writeOut(dev, [this, c, dev](pid_t, int status) {
        const bool again = writing_[dev];
        writing_.erase(dev);
        const int code = exitCodeOf(status);
        if (code != 0) c->log(dev + " was not written out (exit " + std::to_string(code) + ")");
        const bool there = std::any_of(drives_.begin(), drives_.end(), [&](const Drive& d) { return d.dev == dev; });
        if (again && there) writeOut(*c, dev);
    });
    if (pid <= 0) writing_.erase(dev);   // the kernel writes it by itself, later
}

void UsbModule::flush(Context& ctx) {
    // A slot that changed drive takes two rounds (unmount, then mount).
    for (int round = 0; round < 3; ++round) {
        const std::vector<SlotSync::Message> msgs = sync_.pending();
        if (msgs.empty()) return;
        for (const SlotSync::Message& m : msgs) {
            const SendResult r = io_->send(m.text);
            if (r == SendResult::Ok) {
                sync_.sent(m);
                continue;
            }
            if (r == SendResult::Error) ctx.log("could not send " + m.text);
            return;   // the queue is full or gone: the next look tries again
        }
    }
}

void UsbModule::run(Context& ctx) {
    for (int guard = 0; guard < 8; ++guard) {
        const std::vector<Act> acts = conn_.take();
        if (acts.empty()) break;
        for (Act a : acts) {
            switch (a) {
                case Act::StartResponder: startResponder(ctx); break;
                case Act::Bind: conn_.bindDone(io_->bind(gadget_.udc), ctx.now()); break;
                case Act::Unbind: io_->unbind(); break;
                case Act::StopResponder:
                    io_->stopResponder(pid_);
                    pid_ = 0;
                    closeExitFd(ctx);   // an adopted one: its end needs no news
                    break;
                case Act::BumpSerial: {
                    int64_t n = 0;
                    parseInt64(ctx.store().get(kSerialKey), &n);
                    ctx.store().set(kSerialKey, std::to_string(n + 1));
                    break;
                }
            }
        }
    }
    // The debug link follows the configured gadget (parity-14).
    const bool wantLink = debug_ && conn_.configured();
    if (wantLink != debugLinkUp_) {
        debugLinkUp_ = wantLink;
        io_->debugLink(wantLink);
    }
    if (!conn_.active() && pid_ <= 0) detachAll();
    if (conn_.configured()) {
        shown_ = true;
    } else if (shown_) {
        shown_ = false;
        writeOutDrives(ctx);
    }
    if (conn_.configured()) flush(ctx);
    // What a session that restarts needs to take the connection over.
    const std::string kept = pid_ > 0 ? renderKept(table_, bound_, sync_.have()) : "";
    if (kept != kept_) {
        io_->writeKept(kept);
        kept_ = kept;
    }
    publish(ctx);
    updateHold(ctx);
    Ms next = std::min({conn_.nextDeadline(), hold_.deadline(), after_.deadline()});
    if (conn_.supported() && (conn_.active() || gadget_.cable == "udc")) next = std::min(next, ctx.now() + kPollMs);
    if (next == kNever) {
        ctx.cancelTimer(kTick);
    } else {
        ctx.setTimer(kTick, next);
    }
}

void UsbModule::publish(Context& ctx) {
    if (!conn_.supported()) {
        putKey(ctx, kStateKey, "");
        putKey(ctx, kResponderKey, "");
        putKey(ctx, kDebugStateKey, "off");
        return;
    }
    // The responder first: whoever sees the state change then reads the pid that goes with it
    // (Nano's transfer counters; a reader that saw "unplugged" must not find the old pid).
    putKey(ctx, kResponderKey, conn_.responder() > 0 ? std::to_string(conn_.responder()) : "");
    putKey(ctx, kStateKey, conn_.state());
    putKey(ctx, kDebugStateKey, debugState(debug_, conn_.configured()));
}

std::unique_ptr<Module> makeUsbModule() { return std::unique_ptr<Module>(new UsbModule()); }

}  // namespace session
}  // namespace thimsy
