// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "modules/Usb.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "io/Proc.h"
#include "thimsy/atomic_file.h"

namespace thimsy {
namespace session {

using namespace usb;

void UsbModule::declare(Declarations& d) {
    d.verb(kVerbPrefix)
        .uevents("extcon")
        .uevents("udc")
        .watch(kFirstFrameKey)
        .watch(kVolumesSerialKey)
        .sleepStep(SleepPhase::PreSuspend, kSleepRank, kStepOff)
        .sleepStep(SleepPhase::PostWake, kWakeRank, kStepOn);
}

bool UsbModule::start(Context& ctx) {
    if (!io_) io_ = makeUsbIo(ctx);
    std::string why;
    bool supported = gadgetFrom(ctx.device(), &gadget_, &why);
    if (supported && !io_->udcExists(gadget_.udc)) {
        why = "no UDC " + gadget_.udc;
        supported = false;
    }
    if (supported) {
        io_->clearLeftover();
        const std::string model = ctx.device()["model"].asString();
        if (!io_->prepare(gadget_, confString(model), serialFor(io_->unitSerial()), &why)) {
            ctx.kmsg("no file transfer: " + why);
            supported = false;
        }
    }
    ctx.store().set(kSupportedKey, supported ? "1" : "0");
    conn_ = Connection(supported);
    if (!supported) {
        ctx.log("no file transfer: " + why);
        ctx.store().set(kStateKey, "");
        ctx.store().set(kResponderKey, "");
        return true;
    }
    readDrives(ctx);
    readCable(ctx);
    // A session that starts again after Nano's first frame does not wait for another.
    if (ctx.store().get(kFirstFrameKey) == "1") conn_.setReady(ctx.now());
    run(ctx);
    return true;
}

void UsbModule::stop(Context& ctx) {
    conn_.stop(ctx.now());
    run(ctx);
}

std::string UsbModule::onRequest(Context& ctx, const Request& r) {
    if (r.arg != kTransferOn) return "error:unknown request usb:" + r.arg;
    if (!conn_.supported()) return "error:unsupported";
    conn_.transferOn(ctx.now());
    run(ctx);
    return "ok";
}

void UsbModule::onUevent(Context& ctx, const Uevent&) {
    if (!conn_.supported()) return;
    readCable(ctx);
    if (conn_.active()) conn_.setUdcState(io_->udcState(gadget_.udc), ctx.now());
    run(ctx);
}

void UsbModule::onKeyChanged(Context& ctx, const std::string& key, const std::string& value) {
    if (!conn_.supported()) return;
    if (key == kFirstFrameKey && value == "1") {
        conn_.setReady(ctx.now());
    } else if (key == kVolumesSerialKey) {
        readDrives(ctx);
    }
    run(ctx);
}

void UsbModule::onTimer(Context& ctx, int) {
    if (!conn_.supported()) return;
    if (gadget_.cable == "udc") readCable(ctx);
    if (conn_.active()) conn_.setUdcState(io_->udcState(gadget_.udc), ctx.now());
    conn_.tick(ctx.now());
    run(ctx);
}

void UsbModule::onSleepStep(Context& ctx, SleepPhase phase, const std::string& id) {
    if (!conn_.supported()) return;
    if (phase == SleepPhase::PreSuspend && id == kStepOff) {
        // The computer sees an unplug, before the sync; umtprd is never frozen while bound.
        conn_.sleep(ctx.now());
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
    std::vector<std::string> unplaced;
    const std::vector<SlotTable::Change> changes = table_.update(mountedDrives(doc), &unplaced);
    for (const std::string& id : unplaced) ctx.log("drive " + id + " is not offered: every slot of its kind is full");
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
    std::array<bool, kSlotCount> filled{};
    for (size_t s = 0; s < kSlotCount; ++s) {
        const SlotFill& f = table_.at(s);
        if (f.empty()) continue;
        std::string err;
        if (io_->bindSlot(s, f, &err)) {
            bound_[s] = f.gen;
            filled[s] = true;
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
    pid_ = io_->startResponder(renderConf(info, filled), [this, c](pid_t pid, int status) {
        c->log("umtprd " + std::to_string(pid) + " exited " + std::to_string(exitCodeOf(status)));
        if (pid == pid_) pid_ = 0;
        conn_.exited(pid, c->now());
        run(*c);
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
    if (!conn_.active() && pid_ <= 0) detachAll();
    if (conn_.configured()) flush(ctx);
    publish(ctx);
    Ms next = conn_.nextDeadline();
    if (conn_.supported() && (conn_.active() || gadget_.cable == "udc")) next = std::min(next, ctx.now() + kPollMs);
    if (next == kNever) {
        ctx.cancelTimer(kTick);
    } else {
        ctx.setTimer(kTick, next);
    }
}

void UsbModule::publish(Context& ctx) {
    if (!conn_.supported()) {
        ctx.store().set(kStateKey, "");
        ctx.store().set(kResponderKey, "");
        return;
    }
    ctx.store().set(kStateKey, conn_.state());
    ctx.store().set(kResponderKey, conn_.responder() > 0 ? std::to_string(conn_.responder()) : "");
}

std::unique_ptr<Module> makeUsbModule() { return std::unique_ptr<Module>(new UsbModule()); }

}  // namespace session
}  // namespace thimsy
