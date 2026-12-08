// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Router.h"

#include <linux/input.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <utility>

#include "NanoRumbleRoute.h"
#include "core/PadClass.h"
#include "core/Xform.h"
#include "thimsy/padd_protocol.h"

namespace padd {

namespace pp = thimsy::padd;
namespace pm = android::padmerge;

// The keys padd reads by thimsy/padd_protocol.h's names are the ones Nano's rows and gammapad use
// (nano/NanoPadMerge.h, nano/NanoRumbleRoute.h).
static_assert(std::string_view(pp::kMergeKey) == pm::kMergeKey, "Merge Controllers");
static_assert(pm::kMaxPlayers == pp::kMaxPublishedPlayers, "the numbers Nano offers are the ones padd publishes");
static_assert(std::string_view(pp::kVibrationDeviceKey) == android::rumbleroute::kVibrationDeviceKey,
              "the Vibration Device");
static_assert(pm::PlayerPlan::kBuiltIn == Players::kBuiltIn, "the built-in pad is player 1");

Router::Router(PadSpec spec, RouterHost* host) : spec_(std::move(spec)), host_(host) {}

KeyHook Router::hookFor(int controller) {
    return [this, controller](const std::vector<KeyEdge>& edges) {
        startSelect_.keys(controller, edges);  // published after the call (runActions)
        return chords_.keys(controller, edges, now_, &actions_);
    };
}

bool Router::storeSwap() { return android::hkcombo::boolValue(host_->get(pp::kSwapKey), false); }

bool Router::storeIntercept() { return host_->get(pp::kInterceptKey) == "1"; }

// The device's own pad has L3 and R3 (the Hotkey Combo's rule): its layout without the room for a
// merged pad, which declares them on every device.
bool Router::stickClicks() const { return builtInKeys_.count(BTN_THUMBL) && builtInKeys_.count(BTN_THUMBR); }

const Layout& Router::attachPad(const std::vector<std::optional<SourceCaps>>& caps) {
    builtInKeys_ = computeLayout(spec_, caps).padKeys;
    merger_.reset(new Merger(spec_, caps, /*mergeRoom=*/true));
    merger_->setFaceTag(faceTagFor(spec_));
    merger_->setKeyHook(hookFor(Chords::kBuiltIn));
    return merger_->layout();
}

void Router::padReady(const std::string& eventNode, int64_t nowNs) {
    padReady_ = true;
    padEventNode_ = eventNode;
    // A "1" an earlier padd left (it stopped with the chord held) would hide the next press's change.
    if (host_->get(pp::kStartSelectKey) == "1") host_->set(pp::kStartSelectKey, "0");
    applySettings(nowNs);  // the hotkey layer's settings, now that the pad's layout is known
    // A pad Merge Controllers merged while Thimsy Gamepad was not there yet.
    const std::optional<int> m = plan_.merged();
    if (m && merger_ && !merger_->hasMerged()) attachMergedNow(*m);
    publishPlayers();
    runActions();
}

void Router::attachSource(int source, const SourceCaps& caps) {
    if (merger_) merger_->attachSource(source, caps);
}

void Router::padEvent(const SourceEvent& e, int64_t nowNs) {
    if (!merger_) return;
    now_ = nowNs;
    if (android::rumbleroute::isPadPress(e.type, e.code, e.value)) lastPressed_ = kBuiltInPress;
    std::vector<OutEvent> out;
    merger_->process(e, &out);
    if (!out.empty()) host_->padEvents(out);
    runActions();
}

bool Router::padNeedsSync(int source) const { return merger_ && merger_->needsSync(source); }

void Router::syncSource(int source, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                        int64_t nowNs) {
    if (!merger_) return;
    now_ = nowNs;
    std::vector<OutEvent> out;
    merger_->syncSource(source, keys, abs, &out);
    if (!out.empty()) host_->padEvents(out);
    runActions();
}

void Router::dropSource(int source, int64_t nowNs) {
    if (!merger_) return;
    now_ = nowNs;
    std::vector<OutEvent> out;
    merger_->dropSource(source, &out);
    if (!out.empty()) host_->padEvents(out);
    runActions();
}

// ---- external pads ----

void Router::padArrived(int id, const NodeInfo& info, const SourceCaps& caps, int64_t nowNs) {
    if (id < 0 || pads_.count(id)) return;
    now_ = nowNs;
    PadRec& p = pads_[id];
    p.info = info;
    p.caps = caps;
    // Its handle: the next one no connected pad holds (a wrap passes over those still held).
    int h = nextHandle_;
    while (handleIds_.count(h)) h = (h + 1) % kHandleSpan;
    nextHandle_ = (h + 1) % kHandleSpan;
    handles_[id] = h;
    handleIds_[h] = id;
    applyChanges(plan_.arrive(id));
    runActions();
}

void Router::externalEvent(int id, const SourceEvent& e, int64_t nowNs) {
    auto it = pads_.find(id);
    if (it == pads_.end()) return;
    PadRec& p = it->second;
    now_ = nowNs;
    std::vector<OutEvent> out;
    if (p.merged) {
        if (android::rumbleroute::isPadPress(e.type, e.code, e.value)) lastPressed_ = id;
        if (merger_ && merger_->hasMerged()) {
            SourceEvent m = e;
            m.source = merger_->mergedSource();
            merger_->process(m, &out);
            if (!out.empty()) host_->padEvents(out);
        }
    } else if (p.core) {
        p.core->process(e, &out);
        if (!out.empty()) host_->mirrorEvents(p.player, out);
    }
    runActions();
}

bool Router::externalNeedsSync(int id) const {
    auto it = pads_.find(id);
    if (it == pads_.end()) return false;
    if (it->second.merged) return merger_ && merger_->hasMerged() && merger_->needsSync(merger_->mergedSource());
    return it->second.core && it->second.core->needsSync();
}

void Router::syncExternal(int id, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                          int64_t nowNs) {
    auto it = pads_.find(id);
    if (it == pads_.end()) return;
    PadRec& p = it->second;
    now_ = nowNs;
    std::vector<OutEvent> out;
    if (p.merged) {
        if (merger_ && merger_->hasMerged()) {
            merger_->syncSource(merger_->mergedSource(), keys, abs, &out);
            if (!out.empty()) host_->padEvents(out);
        }
    } else if (p.core) {
        p.core->sync(keys, abs, &out);
        if (!out.empty()) host_->mirrorEvents(p.player, out);
    }
    runActions();
}

void Router::padLeft(int id, int64_t nowNs) {
    if (!pads_.count(id)) return;
    now_ = nowNs;
    // Its mirror or its merge ends (what it held let go first); nobody else moves.
    applyChanges(plan_.leave(id));
    forget(id);
    if (lastPressed_ == id) lastPressed_ = -1;
    publishPlayers();
    runActions();
}

void Router::forget(int id) {
    pads_.erase(id);
    auto h = handles_.find(id);
    if (h == handles_.end()) return;
    handleIds_.erase(h->second);
    handles_.erase(h);
}

int Router::handleOf(int id) const {
    auto h = handles_.find(id);
    return h == handles_.end() ? -1 : h->second;
}

bool Router::isMerged(int id) const {
    auto it = pads_.find(id);
    return it != pads_.end() && it->second.merged;
}

const Router::PadRec* Router::mirrorRec(int player) const {
    for (const auto& p : pads_) {
        if (p.second.core && p.second.player == player) return &p.second;
    }
    return nullptr;
}

const Mirror* Router::mirror(int player) const {
    const PadRec* p = mirrorRec(player);
    return p ? p->core.get() : nullptr;
}

void Router::applyChanges(const std::vector<Change>& changes) {
    for (const Change& c : changes) {
        if (!pads_.count(c.id)) continue;  // forgotten (its mirror failed) earlier in this list
        switch (c.kind) {
            case Change::Kind::Mirror: startMirror(c.id, c.player); break;
            case Change::Kind::Unmirror: stopMirror(c.id); break;
            case Change::Kind::Merge: startMerge(c.id); break;
            case Change::Kind::Unmerge: stopMerge(c.id); break;
        }
    }
    showPlayers();
    publishPlayers();
}

void Router::showPlayers() {
    // In id order, so a replay prints the same lines every run. A pad that is leaving is still in
    // pads_ here, but no longer in the plan (player 0): nothing is shown for it.
    for (auto& p : pads_) {
        const int player = plan_.playerOf(p.first);
        if (player <= 0 || player == p.second.lit) continue;
        p.second.lit = player;
        host_->lights(p.first, player);
    }
}

void Router::startMirror(int id, int player) {
    PadRec& p = pads_.at(id);
    std::string eventNode;
    if (!host_->createMirror(id, player, &eventNode)) {
        // Left to games unmirrored by the host; its number goes back (no mirror to take away).
        plan_.leave(id);
        forget(id);
        host_->abandonPad(id);
        return;
    }
    p.player = player;
    p.eventNode = eventNode;
    // Its code family (OA-76 Q10): its swap and tag by position, and the hotkey layer's positions.
    const PadCodes codes = padCodesOf(p.info);
    chords_.setControllerCodes(player, codes);
    p.core.reset(new Mirror(p.caps, faceTagForExternal(p.info), codes));
    p.core->setKeyHook(hookFor(player));
    std::vector<OutEvent> none;  // nothing is held yet: no output
    p.core->setSwap(storeSwap(), &none);
    p.core->setIntercept(storeIntercept(), &none);
    p.core->setXform(xformConfigFrom([this](const std::string& k) { return host_->get(k); }), &none);
    // What the pad holds now: a button held as it came here (from Thimsy Gamepad, an old number, or
    // the row pressed on this pad) is no press on its new mirror (adopt).
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    if (host_->padState(id, &keys, &abs)) {
        std::vector<OutEvent> out;
        p.core->sync(keys, abs, &out, /*adopt=*/true);
        if (!out.empty()) host_->mirrorEvents(player, out);
    }
}

void Router::stopMirror(int id) {
    PadRec& p = pads_.at(id);
    if (!p.core) return;
    const int player = p.player;
    // The hotkey layer forgets the pad first: the releases drop() reports through the key hook are
    // a removal, not the player letting go (a function button held when the pad went is no tap).
    chords_.controllerGone(player);
    std::vector<OutEvent> out;
    p.core->drop(&out);  // the game sees every held button let go before the mirror goes
    if (!out.empty()) host_->mirrorEvents(player, out);
    p.core.reset();
    host_->destroyMirror(id, player);
    p.player = 0;
    p.eventNode.clear();
}

void Router::startMerge(int id) {
    PadRec& p = pads_.at(id);
    p.merged = true;
    host_->mergedChanged(id, true);
    // Before Thimsy Gamepad stands, padReady attaches it.
    if (merger_ && padReady_) attachMergedNow(id);
}

void Router::attachMergedNow(int id) {
    PadRec& p = pads_.at(id);
    std::vector<OutEvent> out;
    if (!merger_->attachMerged(p.caps, faceTagForExternal(p.info), padCodesOf(p.info), &out)) return;
    // A button held as it came here (from its mirror: merge turned on, a reassignment, the row
    // pressed on this pad) is no press on Thimsy Gamepad, nor to the hotkey layer (adopt).
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    if (host_->padState(id, &keys, &abs)) {
        merger_->syncSource(merger_->mergedSource(), keys, abs, &out, /*adopt=*/true);
    }
    if (!out.empty()) host_->padEvents(out);
}

void Router::stopMerge(int id) {
    PadRec& p = pads_.at(id);
    p.merged = false;
    if (merger_ && merger_->hasMerged()) {
        // What it held let go on Thimsy Gamepad, its axes at rest. The hotkey layer forgets the keys
        // only it held rather than hearing them let go: the pad went (or moves to its mirror), the
        // player did not let go (a function button held as it went is no tap), as stopMirror's
        // controllerGone does for a mirror.
        std::vector<OutEvent> out;
        std::set<uint16_t> gone;
        merger_->detachMerged(&out, &gone);
        chords_.keysGone(Chords::kBuiltIn, gone);
        startSelect_.keysGone(Chords::kBuiltIn, gone);
        if (!out.empty()) host_->padEvents(out);
    }
    if (lastPressed_ == id) lastPressed_ = -1;
    host_->mergedChanged(id, false);
}

// ---- Merge Controllers and the External Controllers sub-section ----

void Router::begin(int64_t nowNs) {
    now_ = nowNs;
    lastAssign_ = host_->get(pp::kAssignKey);  // an earlier padd's request: never acted on
    // The handles start at the seconds since boot (mod 1000) times 1000: a padd started again later
    // gives other handles than the one before, so an id Nano still holds from it names no pad.
    nextHandle_ = static_cast<int>((nowNs / 1000000000) % 1000) * 1000;
    applyMerge();
    runActions();
}

void Router::applyMerge() {
    // The one key and its default, in every display mode (nano/NanoPadMerge.h's mergeOn, as Nano's
    // row and gammapad read it; the static_asserts above hold the key to the protocol's).
    const bool on = pm::mergeOn([this](const std::string& k) { return host_->get(k); });
    if (on != plan_.merge()) applyChanges(plan_.setMerge(on));
}

bool Router::assign(int id, int player, int64_t nowNs) {
    now_ = nowNs;
    const bool done = reassign(id, player);
    runActions();
    return done;
}

bool Router::reassign(int id, int player) {
    const std::vector<Change> changes = plan_.assign(id, player);
    if (changes.empty()) return false;
    applyChanges(changes);
    return true;
}

void Router::applyAssign() {
    const std::string v = host_->get(pp::kAssignKey);
    if (v == lastAssign_) return;
    lastAssign_ = v;
    long seq = 0;
    int handle = -1, player = 0;
    if (!pp::parseAssign(v, &seq, &handle, &player)) return;
    // A handle no connected pad holds (its pad went, or an earlier padd listed it): nothing.
    auto it = handleIds_.find(handle);
    if (it != handleIds_.end()) reassign(it->second, player);
}

// ---- rumble ----

Router::RumbleTarget Router::rumbleTarget(const std::function<bool(const std::string&)>& found) const {
    namespace rr = android::rumbleroute;
    std::vector<rr::Pad> pads;
    rr::Pad builtIn;
    builtIn.id = kBuiltInPress;
    builtIn.name = kPadName;
    builtIn.builtIn = true;
    builtIn.hasFF = true;
    pads.push_back(builtIn);
    const std::optional<int> m = plan_.merged();
    if (m) {
        auto it = pads_.find(*m);
        if (it != pads_.end() && it->second.merged) {
            rr::Pad p;
            p.id = *m;
            p.name = it->second.info.name;
            p.hasFF = it->second.caps.ff.count(FF_RUMBLE) > 0;
            pads.push_back(p);
        }
    }
    const std::string device = host_->get(pp::kVibrationDeviceKey);
    const bool direct = !device.empty() && found && found(device);
    const rr::Route r = rr::choose(pads, lastPressed_, device, direct);
    RumbleTarget t;
    switch (r.kind) {
        case rr::Route::kPad:
            t.kind = RumbleTarget::Kind::Merged;
            t.id = r.id;
            break;
        case rr::Route::kDirect:
            t.kind = RumbleTarget::Kind::Direct;
            t.name = device;
            break;
        case rr::Route::kBuiltIn: t.kind = RumbleTarget::Kind::BuiltIn; break;
        case rr::Route::kNone: t.kind = RumbleTarget::Kind::None; break;
    }
    return t;
}

// ---- settings and time ----

void Router::applySettings(int64_t nowNs) {
    now_ = nowNs;
    const bool on = storeIntercept();
    const bool swap = storeSwap();
    const StoreGet get = [this](const std::string& k) { return host_->get(k); };
    const android::padxform::Config xform = xformConfigFrom(get);
    const bool calibrating = calibratingFrom(get);
    motor_ = motorLevelFrom(get);
    chords_.setConfig(chordConfigFrom([this](const std::string& k) { return host_->get(k); }, spec_.hotkey,
                                      stickClicks(), spec_.back, spec_.backFallback));
    chords_.setGameRunning(!host_->get(pp::kStagePidKey).empty());
    chords_.setMenuShown(on);
    startSelect_.setEnabled(StartSelect::enabledValue(host_->get(pp::kStartSelectLedKey)));
    if (on != intercept_) {
        intercept_ = on;
        host_->interceptChanged(on);
    }
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->setIntercept(on, &out);
        merger_->setSwap(swap, &out);
        merger_->setCalibrating(calibrating, &out);
        merger_->setXform(xform, &out);
        if (!out.empty()) host_->padEvents(out);
    }
    for (auto& p : pads_) {
        if (!p.second.core) continue;
        std::vector<OutEvent> out;
        p.second.core->setIntercept(on, &out);
        p.second.core->setSwap(swap, &out);
        p.second.core->setXform(xform, &out);
        if (!out.empty()) host_->mirrorEvents(p.second.player, out);
    }
    // Merge Controllers (its key may have changed), then a reassignment Nano asked for: a new mirror
    // or merge takes the intercept and swap just applied.
    applyMerge();
    applyAssign();
    runActions();
}

void Router::tick(int64_t nowNs) {
    now_ = nowNs;
    chords_.tick(nowNs, &actions_);
    runActions();
}

std::string Router::padIdentity(int player) const {
    char ids[24];
    if (player == Players::kBuiltIn) {
        std::snprintf(ids, sizeof ids, "%04x:%04x", static_cast<unsigned>(kVendor), static_cast<unsigned>(kPadProduct));
        return std::string(ids) + "::" + kPadName;
    }
    const PadRec* p = mirrorRec(player);
    if (!p) return "";
    const NodeInfo& n = p->info;
    std::snprintf(ids, sizeof ids, "%04x:%04x", static_cast<unsigned>(n.vendor & 0xffff),
                  static_cast<unsigned>(n.product & 0xffff));
    return std::string(ids) + "::" + n.name;
}

void Router::runActions() {
    // The hotkey layer's state changes no key brought (a game started or ended, the menu opened, a
    // pad went): the function button's state among them (Chords::tick).
    chords_.tick(now_, &actions_);
    std::vector<ChordAction> acts;
    acts.swap(actions_);
    for (const ChordAction& a : acts) {
        const int player = a.controller == Chords::kBuiltIn ? Players::kBuiltIn : a.controller;
        host_->chord(a, player);
        switch (a.kind) {
            case ChordAction::Kind::Summon:
                // Android's keys, so the overlay's overlayPoll reads them unchanged (overlay.md 4.2).
                if (a.summon == 3) host_->set(pp::kButtonMapDeviceKey, padIdentity(player).substr(0, 91));
                host_->set(pp::kSummonKey, std::to_string(a.summon));
                host_->set(pp::kShowOverlayKey, "1");
                host_->summonTap(player, a.summon, ++summonSeq_);
                break;
            case ChordAction::Kind::Hotkey:
                // The router of overlay.md 5.2 is not built yet: the chord is kept from the game and
                // reported (the host's chord()).
                break;
            case ChordAction::Kind::Quit:
                // Until the stage's close exists, the session's quit-game (controls.md 6.3).
                host_->set(pp::kSessionRequestKey, "quit-game");
                break;
            case ChordAction::Kind::Emergency:
                // The 10 s hold: the pad goes back to the game whatever the menu does (overlay.md 5.3).
                host_->set(pp::kInterceptKey, "");
                break;
            case ChordAction::Kind::Shader:
                // Function + Select: the global shader's switch, off the input thread on the device
                // (RouterHost::toggleShader).
                host_->toggleShader();
                break;
            case ChordAction::Kind::Back:
                // Back let go on its own over a game (it acts on release): its press and release now,
                // on Thimsy Gamepad, which carries the built-in pad's Back (core/PadSpec.h).
                if (a.key >= 0) {
                    const uint16_t code = static_cast<uint16_t>(a.key);
                    host_->padEvents({OutEvent{Dev::Pad, EV_KEY, code, 1}, OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0},
                                      OutEvent{Dev::Pad, EV_KEY, code, 0}, OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0}});
                }
                break;
            case ChordAction::Kind::Function:
                // The function button's state, for the session's function + Volume (C-9b).
                host_->set(pp::kFnKey, a.down ? "1" : "0");
                break;
            case ChordAction::Kind::Menu: {
                // No Nano menu over this game: the request for its own menu (overlay.md 4.5), one past
                // the last request's number.
                const std::string last = host_->get(pp::kActionKey);
                long seq = 0;
                const size_t colon = last.find(':');
                if (colon != std::string::npos) seq = std::strtol(last.substr(0, colon).c_str(), nullptr, 10);
                host_->set(pp::kActionKey, std::to_string(seq + 1) + ":menu");
                break;
            }
        }
    }
    // Start+Select LED: only a change is written, and nothing while the setting is off.
    std::string startSelect;
    if (startSelect_.take(&startSelect)) host_->set(pp::kStartSelectKey, startSelect);
    host_->deadline(chords_.nextDeadlineNs());
}

void Router::publishPlayers(bool clear) {
    for (int n = 1; n <= kMaxPublishedPlayers; ++n) {
        std::string v;
        if (!clear && n == Players::kBuiltIn && padReady_) {
            v = playerValue(padEventNode_, kVendor, kPadProduct, kPadName);
        }
        const PadRec* p = clear ? nullptr : mirrorRec(n);
        if (p) v = playerValue(p->eventNode, p->info.vendor, p->info.product, p->info.name);
        const std::string key = std::string(kPlayerKeyPrefix) + std::to_string(n);
        if (host_->get(key) != v) host_->set(key, v);
    }
    // The pad merged into player 1 (no node of its own: "-").
    std::string merged;
    const std::optional<int> m = plan_.merged();
    if (!clear && m && pads_.count(*m)) {
        const NodeInfo& n = pads_.at(*m).info;
        merged = playerValue("", n.vendor, n.product, n.name);
    }
    if (host_->get(pp::kMergedKey) != merged) host_->set(pp::kMergedKey, merged);
    // Every pad's handle and player, lowest player first, for Nano's External Controllers sub-section.
    std::vector<pp::PadPlace> places;
    if (!clear) {
        for (const auto& p : pads_) {
            const int player = plan_.playerOf(p.first);
            const int handle = handleOf(p.first);
            if (player > 0 && handle >= 0) places.push_back({handle, player});
        }
        std::stable_sort(places.begin(), places.end(),
                         [](const pp::PadPlace& a, const pp::PadPlace& b) { return a.player < b.player; });
    }
    const std::string pads = pp::padsValue(places);
    if (host_->get(pp::kPadsKey) != pads) host_->set(pp::kPadsKey, pads);
}

}  // namespace padd
