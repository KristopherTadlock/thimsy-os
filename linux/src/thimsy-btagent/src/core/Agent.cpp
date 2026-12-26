// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The pairing agent's decisions (Agent.h).
#include "core/Agent.h"

#include <strings.h>

#include <algorithm>
#include <utility>

#include "core/Protocol.h"

namespace thimsy {
namespace btagent {

namespace {

// pair_result's reason when the agent ends before the pairing does.
constexpr const char* kStopped = "Stopped";

// The keys the agent watches, in the order a change is handled.
const char* const kWatched[] = {keys::kPairCmd, keys::kPairReply, keys::kInboundOpen, keys::kInboundReply,
                                keys::kResume, keys::kPowerState};

}  // namespace

std::string deviceToPair(const std::vector<DeviceInfo>& devices, const std::string& mac) {
    std::string paired;
    for (const DeviceInfo& d : devices) {
        if (!d.known || strcasecmp(d.mac.c_str(), mac.c_str()) != 0) continue;
        if (!d.paired) return d.path;
        if (paired.empty()) paired = d.path;
    }
    return paired;
}

Ms nextRetryMs(Ms last) {
    return last <= 0 ? kRetryFirstMs : std::min(last * 2, kRetryMaxMs);
}

Agent::Agent(Bus& bus, Keys& keys, std::function<Ms()> now, std::function<void(const std::string&)> log)
    : bus_(bus), keys_(keys), now_(std::move(now)), log_(std::move(log)) {}

void Agent::log(const std::string& msg) {
    if (log_) log_(msg);
}

void Agent::setKey(const char* key, const std::string& value) {
    keys_.set(key, value);
    seen_[key] = value;
}

void Agent::start() {
    for (const char* k : kWatched) seen_[k] = keys_.get(k);
    // A question or an answer a previous agent left behind belongs to no pairing now.
    if (!keys_.get(keys::kPairRequest).empty()) setKey(keys::kPairRequest, "");
    if (!seen_[keys::kPairReply].empty()) setKey(keys::kPairReply, "");
    if (!keys_.get(keys::kInbound).empty()) setKey(keys::kInbound, "");
    if (!seen_[keys::kInboundReply].empty()) setKey(keys::kInboundReply, "");
    clearPasskey();
    uint64_t seq = 0;
    std::string state;
    if (splitSeq(keys_.get(keys::kPairResult), &seq, &state) && state == "pairing")
        setKey(keys::kPairResult, std::to_string(seq) + " error:" + kStopped);
    // Not the default agent until BlueZ says so (a previous agent may have died with it set).
    if (!keys_.get(keys::kReady).empty()) setKey(keys::kReady, "");
}

void Agent::setRegistered(bool registered) {
    if (registered == registered_) return;
    registered_ = registered;
    setKey(keys::kReady, registered ? "1" : "");
    log(registered ? "the default agent" : "no longer the default agent");
}

bool Agent::ours(const std::string& path) const {
    return pairing_.active && !path.empty() && path == pairing_.path;
}

bool Agent::accepted(const std::string& path) const {
    return !accepted_.path.empty() && path == accepted_.path;
}

void Agent::publishPasskey(int variant, const std::string& key) {
    setKey(keys::kPasskey, key);
    setKey(keys::kPkVariant, std::to_string(variant));
}

void Agent::clearPasskey() {
    if (!keys_.get(keys::kPasskey).empty()) setKey(keys::kPasskey, "");
    if (!keys_.get(keys::kPkVariant).empty()) setKey(keys::kPkVariant, "");
}

void Agent::clearCode(const std::string& key) {
    if (!key.empty() && keys_.get(keys::kPasskey) == key) clearPasskey();
}

void Agent::dropAccepted() {
    clearCode(accepted_.key);
    accepted_ = Accepted();
}

void Agent::clearPending() {
    if (pending_.active && !pending_.inbound) setKey(keys::kPairRequest, "");
    // Nano clears sys.gammaos.bt.inbound once it has read it; a request it never read goes.
    if (pending_.active && pending_.inbound && keys_.get(keys::kInbound) == pending_.published)
        setKey(keys::kInbound, "");
    if (pending_.active && pending_.inbound) clearCode(pending_.key);
    pending_ = Pending();
}

void Agent::refusePending(const std::string& why, bool canceled) {
    if (!pending_.active) return;
    if (pending_.call != 0) {
        bus_.reject(pending_.call, why, canceled);
    } else {
        bus_.cancelPairing(pending_.path);   // a display: no call to refuse, so end the pairing
    }
    log("refused " + pending_.mac + ": " + why);
    clearPending();
}

// Back was pressed before this question of Nano's own pairing came: it is refused, in every mode.
bool Agent::refusedByBack(uint64_t call) {
    if (!pairing_.declined && keys_.get(keys::kPairReply) != "cancel") return false;
    bus_.reject(call, "the user cancelled", true);
    setKey(keys::kPairReply, "");
    pairing_.declined = true;
    return true;
}

// A question about Nano's own pairing, for the wizard.
void Agent::ask(uint64_t call, const std::string& path, Kind kind, int variant, const std::string& key) {
    if (pending_.active && pending_.inbound) {
        // The wizard was closed on this pairing and opened again on Receive, which shows the other device.
        bus_.reject(call, "busy with another request");
        log("refused " + macOfPath(path) + ": busy with another request");
        return;
    }
    refusePending("another question came", false);
    pending_ = Pending();
    pending_.active = true;
    pending_.call = call;
    pending_.kind = kind;
    pending_.path = path;
    pending_.mac = macOfPath(path);
    pending_.variant = variant;
    pending_.key = key;
    pending_.askSeq = ++askSeq_;
    pending_.deadline = now_() + kAskTimeoutMs;
    setKey(keys::kPairRequest, formatPairRequest(pending_.askSeq, variant, key));
    log("asked about " + pending_.mac + " (variant " + std::to_string(variant) + ")");
}

// Another device asks to pair.
void Agent::inbound(uint64_t call, const std::string& path, Kind kind, int variant, const std::string& key) {
    const std::string mac = macOfPath(path);
    auto refuse = [&](const std::string& why) {
        if (call != 0) bus_.reject(call, why);
        else bus_.cancelPairing(path);
        log("refused " + mac + ": " + why);
    };
    if (pending_.active) {
        if (kind == Kind::Display && pending_.inbound && pending_.path == path) {
            publishPasskey(variant, key);   // the same request's code, now shown
            pending_.key = key;
            return;
        }
        refuse("busy with another request");
        return;
    }
    if (keys_.get(keys::kInboundOpen) != "1") {
        refuse("not receiving registration requests");
        return;
    }
    const DeviceInfo info = bus_.device(path);
    std::string name = info.name.empty() ? mac : info.name;
    pending_ = Pending();
    pending_.active = true;
    pending_.call = call;
    pending_.kind = kind;
    pending_.path = path;
    pending_.mac = mac;
    pending_.inbound = true;
    pending_.variant = variant;
    pending_.key = key;
    pending_.deadline = now_() + kAskTimeoutMs;
    pending_.published = formatInbound(mac, name, variant, key);
    if (kind == Kind::Display) publishPasskey(variant, key);
    setKey(keys::kInbound, pending_.published);
    log("registration request from " + mac + " (variant " + std::to_string(variant) + ")");
}

void Agent::requestPinCode(uint64_t call, const std::string& path) {
    if (!ours(path)) {
        inbound(call, path, Kind::PinCode, variant::kPin, "");
        return;
    }
    if (refusedByBack(call)) return;
    if (pairing_.mode == "ask") {
        ask(call, path, Kind::PinCode, variant::kPin, "");
    } else {
        bus_.replyPin(call, pairing_.mode == "pin" ? pairing_.pin : kAutoPin);
    }
}

void Agent::requestPasskey(uint64_t call, const std::string& path) {
    if (!ours(path)) {
        inbound(call, path, Kind::Passkey, variant::kPasskey, "");
        return;
    }
    if (refusedByBack(call)) return;
    if (pairing_.mode == "ask") {
        ask(call, path, Kind::Passkey, variant::kPasskey, "");
        return;
    }
    uint32_t pk = 0;
    if (pairing_.mode == "pin" && parsePasskey(pairing_.pin, &pk)) {
        bus_.replyPasskey(call, pk);
    } else {
        bus_.reject(call, "no pass key to give");
        log("refused " + pairing_.mac + ": the device wants a pass key and none was given");
    }
}

void Agent::requestConfirmation(uint64_t call, const std::string& path, uint32_t passkey) {
    const std::string key = passkeyText(passkey);
    if (!ours(path)) {
        inbound(call, path, Kind::Confirm, variant::kConfirm, key);
        return;
    }
    if (refusedByBack(call)) return;
    if (pairing_.mode == "ask") {
        ask(call, path, Kind::Confirm, variant::kConfirm, key);
    } else {
        bus_.replyOk(call);   // gammaos-net's pair without --ask confirms
    }
}

void Agent::requestAuthorization(uint64_t call, const std::string& path) {
    if (ours(path)) {
        if (!refusedByBack(call)) bus_.replyOk(call);
        return;
    }
    inbound(call, path, Kind::Consent, variant::kConsent, "");
}

void Agent::authorizeService(uint64_t call, const std::string& path, const std::string& uuid) {
    bool allow = ours(path) && !pairing_.declined;
    if (!allow && bus_.device(path).paired) {
        allow = true;
        if (accepted(path)) dropAccepted();   // its pairing is through: from now on Paired decides
    }
    if (!allow) allow = accepted(path);
    if (allow) {
        bus_.replyOk(call);
    } else {
        bus_.reject(call, "not a registered device");
        log("refused service " + uuid + " of " + macOfPath(path) + ": not a registered device");
    }
}

void Agent::displayPasskey(const std::string& path, uint32_t passkey) {
    const std::string key = passkeyText(passkey);
    if (ours(path)) {
        if (!pairing_.declined) publishPasskey(variant::kDisplayPasskey, key);
        return;
    }
    if (accepted(path)) {
        // BlueZ shows the code again for each key typed on the device: the registration goes on.
        publishPasskey(variant::kDisplayPasskey, key);
        accepted_.key = key;
        accepted_.until = now_() + kAskTimeoutMs;
        return;
    }
    inbound(0, path, Kind::Display, variant::kDisplayPasskey, key);
}

bool Agent::displayPinCode(const std::string& path, const std::string& pin) {
    if (ours(path)) {
        if (pairing_.declined) return false;
        publishPasskey(variant::kDisplayPin, pin);
        return true;
    }
    if (pending_.active || keys_.get(keys::kInboundOpen) != "1") {
        log("refused " + macOfPath(path) + ": " + (pending_.active ? "busy with another request"
                                                                    : "not receiving registration requests"));
        return false;
    }
    inbound(0, path, Kind::Display, variant::kDisplayPin, pin);
    return true;
}

void Agent::cancel() {
    if (!pending_.active) return;
    log("BlueZ withdrew the request of " + pending_.mac);
    // The request is gone: nothing to answer. The wizard sees its key go and goes back to waiting.
    clearPending();
}

void Agent::released() {
    if (pending_.active) clearPending();
    dropAccepted();
    setRegistered(false);
}

void Agent::stop() {
    if (pairing_.active) pairDone(pairing_.path, false, kStopped);
    released();
}

void Agent::keysChanged() {
    for (const char* k : kWatched) {
        const std::string v = keys_.get(k);
        auto it = seen_.find(k);
        if (it != seen_.end() && it->second == v) continue;
        seen_[k] = v;
        const std::string key = k;
        if (key == keys::kPairCmd) onPairCmd(v);
        else if (key == keys::kPairReply) onPairReply(v);
        else if (key == keys::kInboundOpen) onInboundOpen(v);
        else if (key == keys::kInboundReply) onInboundReply(v);
        else if (key == keys::kResume) onResume(v);
        else if (key == keys::kPowerState) onPowerState(v);
    }
}

void Agent::onPairCmd(const std::string& value) {
    if (value.empty()) return;
    PairCmd cmd;
    if (!parsePairCmd(value, &cmd)) {
        log("ignored a malformed pair command");
        return;
    }
    auto result = [&](const std::string& r) {
        setKey(keys::kPairResult, std::to_string(cmd.seq) + " " + r);
    };
    if (pairing_.active) {
        result("error:busy");
        return;
    }
    std::vector<DeviceInfo> devices;
    if (!bus_.listDevices(&devices)) {
        result("error:no answer");
        log("pair " + cmd.mac + ": BlueZ does not answer");
        return;
    }
    const std::string path = deviceToPair(devices, cmd.mac);
    if (path.empty()) {
        result("error:unknown device");
        log("pair " + cmd.mac + ": BlueZ does not know the device");
        return;
    }
    pairing_ = Pairing();
    pairing_.active = true;
    pairing_.seq = cmd.seq;
    pairing_.mac = cmd.mac;
    pairing_.path = path;
    pairing_.mode = cmd.mode;
    pairing_.pin = cmd.pin;
    clearPasskey();
    if (seen_[keys::kPairReply] == "cancel") setKey(keys::kPairReply, "");   // an old Back
    log("pairing " + cmd.mac + " (" + cmd.mode + ")");
    result("pairing");   // Nano knows the agent took it (else the registration fails)
    bus_.pair(path, cmd.mode == "ask" ? kPairAskTimeoutMs : kPairTimeoutMs);
}

void Agent::onPairReply(const std::string& value) {
    if (value.empty()) return;
    PairReply r;
    if (!parsePairReply(value, &r)) {
        setKey(keys::kPairReply, "");
        return;
    }
    if (r.plainCancel) {
        if (!pairing_.active && !(pending_.active && !pending_.inbound)) return;   // ask() reads it later
        if (pairing_.active) {
            pairing_.declined = true;
            bus_.cancelPairing(pairing_.path);
        }
        if (pending_.active && !pending_.inbound) refusePending("the user cancelled", true);
        setKey(keys::kPairReply, "");
        log("pairing cancelled");
        return;
    }
    if (!pending_.active || pending_.inbound || r.seq != pending_.askSeq) {
        setKey(keys::kPairReply, "");   // an answer to a question that has gone
        return;
    }
    const uint64_t call = pending_.call;
    const Kind kind = pending_.kind;
    uint32_t pk = 0;
    if (r.verb == "cancel") {
        pairing_.declined = true;
        bus_.reject(call, "the user declined");
    } else if (r.verb == "confirm" && (kind == Kind::Confirm || kind == Kind::Consent)) {
        bus_.replyOk(call);
    } else if (r.verb == "pin" && kind == Kind::PinCode && validPin(r.pin)) {
        bus_.replyPin(call, r.pin);
    } else if (r.verb == "pin" && kind == Kind::Passkey && parsePasskey(r.pin, &pk)) {
        bus_.replyPasskey(call, pk);
    } else {
        pairing_.declined = true;
        bus_.reject(call, "an answer that does not fit the question");
    }
    log("answered " + pending_.mac + ": " + r.verb);
    clearPending();
    setKey(keys::kPairReply, "");
}

void Agent::onInboundOpen(const std::string& value) {
    if (value == "1") {
        dropAccepted();   // Receive again: the last registration is over, and that device is asked about anew
        return;
    }
    // The wizard left Receive Registration Request. Its Yes leaves it too, just before the accept
    // (btWizStopReceive, then btConfirmInbound on a worker thread), so a request still waiting is
    // refused only if no answer comes within kLeaveGraceMs (tick).
    if (pending_.active && pending_.inbound) {
        const Ms by = now_() + kLeaveGraceMs;
        if (by < pending_.deadline) pending_.deadline = by;
    }
}

void Agent::onInboundReply(const std::string& value) {
    if (value.empty()) return;
    std::string mac;
    bool accept = false;
    const bool ok = parseInboundReply(value, &mac, &accept);
    setKey(keys::kInboundReply, "");
    if (!ok || !pending_.active || !pending_.inbound || pending_.mac != mac) {
        log("an inbound answer for no request: " + value);
        return;
    }
    if (!accept) {
        refusePending("the user declined", false);
        return;
    }
    const uint64_t call = pending_.call;
    const std::string path = pending_.path;
    switch (pending_.kind) {
        case Kind::PinCode:
            bus_.replyPin(call, kAutoPin);   // as Android's confirm accept 0000
            break;
        case Kind::Passkey:
            // The registration screen has no field for the code the device shows (nor on Android).
            bus_.reject(call, "no pass key to give");
            log("refused " + mac + ": the device wants a pass key typed in");
            clearPending();
            return;
        case Kind::Confirm:
        case Kind::Consent:
            bus_.replyOk(call);
            break;
        case Kind::Display:
            break;   // nothing to answer: the pairing goes on
    }
    accepted_.path = path;
    accepted_.key = pending_.kind == Kind::Display ? pending_.key : "";
    accepted_.until = now_() + kAskTimeoutMs;
    bus_.setTrusted(path);   // a device the user registered reconnects without asking
    log("accepted " + mac);
    pending_ = Pending();    // Nano read sys.gammaos.bt.inbound already; the pass key stays shown
}

void Agent::onResume(const std::string& value) {
    if (value.empty()) return;
    // No power.state check here: BtSleep writes the key during the wake (rank 450), while the
    // session still says "sleeping" (it writes "awake" last, at 900). A new sleep stops a reconnect
    // through onPowerState.
    if (resuming_) endResume("a new wake");
    resuming_ = true;
    powering_ = true;
    resumeDeadline_ = now_() + kResumeMaxMs;
    powerTries_ = 0;
    log("wake: powering the controller on");
    bus_.powerOn(kPowerTimeoutMs);
}

void Agent::onPowerState(const std::string& value) {
    if (value != "sleeping") return;
    // Asleep again before the reconnect was through: what was connected before is still what counts.
    if (resuming_) endResume("the device sleeps again");
    else rememberSound();
}

// The session writes "sleeping" as its first step, well before BtSleep powers the controller off.
void Agent::rememberSound() {
    soundAtSleep_.clear();
    std::vector<DeviceInfo> devices;
    if (!bus_.listDevices(&devices)) return;
    for (const DeviceInfo& d : devices) {
        if (d.connected && d.paired && d.trusted && d.audio) {
            soundAtSleep_ = d.mac;   // not its path: the controller may come back under another name
            return;
        }
    }
}

void Agent::poweredDone(bool ok) {
    if (stalePowers_ > 0) {   // an earlier wake's answer says nothing about this one
        --stalePowers_;
        return;
    }
    if (!resuming_ || !powering_) return;
    powering_ = false;
    std::vector<DeviceInfo> devices;
    if (!ok || !bus_.listDevices(&devices)) {
        if (++powerTries_ >= kPowerTries) endResume("the controller did not power on");
        else powerAgainAt_ = now_() + kPowerRetryMs;
        return;
    }
    reconnect_.clear();
    std::string sound;
    for (const DeviceInfo& d : devices) {
        if (!d.known || !d.paired || !d.trusted || d.connected) continue;
        if (d.input && (int)reconnect_.size() < kMaxReconnect) reconnect_.push_back(d.path);
        if (!d.input && d.mac == soundAtSleep_) sound = d.path;
    }
    if (!sound.empty()) reconnect_.push_back(sound);   // after the pads: it may be switched off
    soundWaits_ = !sound.empty();
    nextConnect();
}

void Agent::nextConnect() {
    connecting_.clear();
    if (!resuming_) return;
    if (reconnect_.empty()) {
        endResume("");
        return;
    }
    // The headphones, last in the queue, keep time for their own try: many pads may be switched off, and
    // those not tried still come back when they are switched on.
    if (soundWaits_ && reconnect_.size() > 1 && resumeDeadline_ - now_() < 2 * kConnectTimeoutMs) {
        log("wake: no time for " + std::to_string(reconnect_.size() - 1) + " more, the headphones are next");
        reconnect_.erase(reconnect_.begin(), reconnect_.end() - 1);
    }
    connecting_ = reconnect_.front();
    reconnect_.pop_front();
    bus_.connect(connecting_, kConnectTimeoutMs);
}

void Agent::connectDone(const std::string& path, bool ok) {
    const auto stale = staleConnects_.find(path);
    if (stale != staleConnects_.end()) {   // an earlier wake's
        if (--stale->second == 0) staleConnects_.erase(stale);
        return;
    }
    if (!resuming_ || path != connecting_) return;
    log(std::string("wake: ") + (ok ? "connected " : "could not connect ") + macOfPath(path));
    nextConnect();
}

void Agent::endResume(const std::string& why) {
    if (!why.empty()) log("wake: stopped (" + why + ")");
    // An answer still due belongs to this wake, not to the next one.
    if (powering_) ++stalePowers_;
    if (!connecting_.empty()) ++staleConnects_[connecting_];
    resuming_ = false;
    powering_ = false;
    powerAgainAt_ = -1;
    reconnect_.clear();
    connecting_.clear();
}

void Agent::pairDone(const std::string& path, bool ok, const std::string& error) {
    if (!pairing_.active || path != pairing_.path) return;
    // Already paired is what was asked for.
    const bool paired = ok || error == "org.bluez.Error.AlreadyExists";
    const std::string result = paired ? "ok" : "error:" + shortError(error);
    if (pending_.active && !pending_.inbound) clearPending();
    clearPasskey();
    setKey(keys::kPairResult, std::to_string(pairing_.seq) + " " + result);
    log("pair " + pairing_.mac + ": " + result);
    pairing_ = Pairing();
}

void Agent::tick() {
    const Ms now = now_();
    if (pending_.active && now >= pending_.deadline) {
        if (!pending_.inbound) pairing_.declined = true;   // as Android: no retry after a timeout
        refusePending("no answer in time", false);
    }
    if (!accepted_.path.empty() && now >= accepted_.until) dropAccepted();
    if (resuming_ && now >= resumeDeadline_) endResume("it took too long");
    if (powerAgainAt_ >= 0 && now >= powerAgainAt_) {
        powerAgainAt_ = -1;
        powering_ = true;
        bus_.powerOn(kPowerTimeoutMs);
    }
}

Ms Agent::nextDeadline() const {
    Ms next = -1;
    if (pending_.active) next = pending_.deadline;
    if (!accepted_.path.empty() && (next < 0 || accepted_.until < next)) next = accepted_.until;
    if (resuming_ && (next < 0 || resumeDeadline_ < next)) next = resumeDeadline_;
    if (powerAgainAt_ >= 0 && (next < 0 || powerAgainAt_ < next)) next = powerAgainAt_;
    return next;
}

}  // namespace btagent
}  // namespace thimsy
