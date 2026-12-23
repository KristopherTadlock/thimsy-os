// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Router.h"

#include <linux/input.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

#include "NanoBackHold.h"
#include "NanoKeepRule.h"
#include "NanoTwoFingerTap.h"
#include "NanoRumbleRoute.h"
#include "core/PadClass.h"
#include "core/Xform.h"
#include "thimsy/padd_protocol.h"

namespace padd {

namespace pp = thimsy::padd;
namespace pm = android::padmerge;

// The keys padd reads by thimsy/padd_protocol.h's names are the ones Nano's rows and gammapad use
// (nano/NanoPadMerge.h, nano/NanoRumbleRoute.h, nano/NanoKeepRule.h).
static_assert(std::string_view(pp::kMergeKey) == pm::kMergeKey, "Merge Controllers");
static_assert(pm::kMaxPlayers == pp::kMaxPublishedPlayers, "the numbers Nano offers are the ones padd publishes");
static_assert(std::string_view(pp::kVibrationDeviceKey) == android::rumbleroute::kVibrationDeviceKey,
              "the Vibration Device");
static_assert(std::string_view(pp::kKeepRunningPkgsKey) == android::keeprule::kBackgroundPkgsKey,
              "Keep Running in Background");
static_assert(pm::PlayerPlan::kBuiltIn == Players::kBuiltIn, "the built-in pad is player 1");

Router::Router(PadSpec spec, RouterHost* host) : spec_(std::move(spec)), host_(host) {}

void Router::emitPad(std::vector<OutEvent> evs) {
    if (browser_.active()) mouse_.follow(evs);  // Browser Mode's filter keeps the pad from Mouse Mode's
    browser_.filter(&evs, now_);
    mouse_.filter(&evs, now_);
    if (!evs.empty()) host_->padEvents(evs);
    // gammapad's toast; padd writes none, so the session shows it (its Launch module).
    if (browser_.takeCursorToggle()) {
        host_->set(pp::kSessionRequestKey,
                   std::string(pp::kBrowserCursorVerb) + (browser_.cursorMode() ? ":on" : ":off"));
    }
}

bool Router::mouseComboAllowed() const {
    return chords_.config().bindings && !hot_.launch().empty() && !browserInFront_;
}

void Router::updateMouse() {
    // Asked again as the hold ends: Controller Bindings, the game or the browser may have changed under it.
    if (mouse_.takeToggle(now_) && mouseComboAllowed()) {
        mouseWanted_ = !mouseWanted_;
        host_->set(pp::kMouseActiveKey, mouseWanted_ ? "1" : "0");
        host_->route(std::string("Select + R1 held: mouse mode ") + (mouseWanted_ ? "on" : "off"));
    }
    // A launch in front: the stage's pid, else the game's (followGame), as the hotkey router has it.
    const bool on = padReady_ && mouseWanted_ && chords_.config().bindings && !hot_.launch().empty() &&
                    !browser_.active();   // CU-BROWSER: Mouse Mode is off over the browser
    if (on == mouse_.active()) return;
    std::vector<OutEvent> out;
    // The device is shared with Browser Mode (updateBrowser): it stays while either runs.
    if (on && !browser_.active()) host_->mouseDevice(true);
    mouse_.setActive(on, now_, &out);
    if (!on && browser_.active()) {
        // Browser Mode has just taken the pad and centred it: the sticks Mouse Mode gives back are the
        // browser's, and an axis put back here would stay deflected.
        out.erase(std::remove_if(out.begin(), out.end(), [](const OutEvent& e) { return e.dev == Dev::Pad; }),
                  out.end());
    }
    if (!out.empty()) host_->padEvents(out);
    if (!on && !browser_.active()) host_->mouseDevice(false);
    host_->route(on ? "mouse mode on" : "mouse mode off");
}

void Router::updateBrowser() {
    // On while the browser is in front and Controller Bindings is on; steps aside under Nano's
    // overlay/keyboard (the intercept lease). The mouse device is shared with Mouse Mode.
    const bool on = padReady_ && browserInFront_ && chords_.config().bindings && !intercept_ &&
                    !hot_.launch().empty();
    if (on == browser_.active()) return;
    std::vector<OutEvent> out;
    if (on && !mouse_.active()) host_->mouseDevice(true);
    browser_.setActive(on, now_, &out);
    if (!out.empty()) host_->padEvents(out);
    if (!on && !mouse_.active()) host_->mouseDevice(false);
    host_->route(on ? "browser mode on" : "browser mode off");
    if (on) updateMouse();   // Mouse Mode off while Browser Mode runs
}

KeyHook Router::hookFor(int controller) {
    return [this, controller](const std::vector<KeyEdge>& edges) {
        // Mouse Mode's combo (Select + R1 held 2 s) on player 1's pad, before anything takes the keys.
        if (controller == Chords::kBuiltIn) {
            mouse_.comboKeys(edges, mouseComboAllowed(), now_);
        }
        // A button with a Custom Button Action is the action's, press and release (core/ButtonActions.h);
        // the rest go to the Start+Select tracker and the hotkey layer as they came.
        std::vector<KeyEdge> rest;
        std::set<uint16_t> keep = buttons_.keys(controller, edges, now_, &fired_, &rest);
        startSelect_.keys(controller, rest);  // published after the call (runActions)
        const std::set<uint16_t> chordKeep = chords_.keys(controller, rest, now_, &actions_);
        keep.insert(chordKeep.begin(), chordKeep.end());
        return keep;
    };
}

bool Router::storeSwap() { return android::hkcombo::boolValue(host_->get(pp::kSwapKey), false); }

// The device's own pad has L3 and R3 (the Hotkey Combo's rule): its layout without the room for a
// merged pad, which declares them on every device.
bool Router::stickClicks() const { return builtInKeys_.count(BTN_THUMBL) && builtInKeys_.count(BTN_THUMBR); }

const Layout& Router::attachPad(const std::vector<std::optional<SourceCaps>>& caps) {
    const Layout own = computeLayout(spec_, caps);
    builtInKeys_ = own.padKeys;
    merger_.reset(new Merger(spec_, caps, /*mergeRoom=*/true));
    merger_->setFaceTag(faceTagFor(spec_));
    merger_->setKeyHook(hookFor(Chords::kBuiltIn));
    { std::vector<OutEvent> none; merger_->setTriggerChord(triggerChord_, &none); }
    // Mouse Mode reads Thimsy Gamepad's axes; the left stick is the pointer where the device's own pad
    // has no right stick.
    mouse_.configure(merger_->layout(), own.padAbs.count(ABS_RX) > 0);
    browser_.configure(merger_->layout(), own.padAbs.count(ABS_RX) > 0, browserLowMemory_);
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

bool Router::dockWakeTakes(int pad, const SourceEvent& e) {
    const DockWake::Verdict v = dockWake_.event(pad, e.type, e.code, e.value, now_ / HotkeyRouter::kMs);
    if (v == DockWake::Verdict::Wake) {
        host_->route("docked and asleep: a controller's button wakes the device");
        host_->set(pp::kSessionRequestKey, pp::kDockWakeVerb);
    }
    return v != DockWake::Verdict::Pass;
}

void Router::padEvent(const SourceEvent& e, int64_t nowNs) {
    if (!merger_) return;
    now_ = nowNs;
    if (dockWakeTakes(dockPadBuiltIn(e.source), e)) return;
    if (android::rumbleroute::isPadPress(e.type, e.code, e.value)) lastPressed_ = kBuiltInPress;
    std::vector<OutEvent> out;
    merger_->process(e, &out);
    if (!out.empty()) emitPad(out);
    runActions();
}

bool Router::padNeedsSync(int source) const { return merger_ && merger_->needsSync(source); }

void Router::syncSource(int source, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                        int64_t nowNs) {
    if (!merger_) return;
    now_ = nowNs;
    dockWake_.padGone(dockPadBuiltIn(source));  // what is held is told below: its release must come through
    std::vector<OutEvent> out;
    merger_->syncSource(source, keys, abs, &out);
    if (!out.empty()) emitPad(out);
    runActions();
}

void Router::dropSource(int source, int64_t nowNs) {
    if (!merger_) return;
    now_ = nowNs;
    // As stopMerge: the source went, the player did not let go, so no tap and no action comes of it.
    std::vector<OutEvent> out;
    std::set<uint16_t> gone;
    merger_->dropSource(source, &out, &gone);
    builtInKeysGone(gone);
    dockWake_.padGone(dockPadBuiltIn(source));
    if (!out.empty()) emitPad(out);
    runActions();
}

void Router::builtInKeysGone(const std::set<uint16_t>& gone) {
    chords_.keysGone(Chords::kBuiltIn, gone);
    buttons_.keysGone(Chords::kBuiltIn, gone);
    startSelect_.keysGone(Chords::kBuiltIn, gone);
    mouse_.keysGone(gone);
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
    if (dockWakeTakes(id, e)) return;
    std::vector<OutEvent> out;
    if (p.merged) {
        if (android::rumbleroute::isPadPress(e.type, e.code, e.value)) lastPressed_ = id;
        if (merger_ && merger_->hasMerged()) {
            SourceEvent m = e;
            m.source = merger_->mergedSource();
            merger_->process(m, &out);
            if (!out.empty()) emitPad(out);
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
    dockWake_.padGone(id);  // as syncSource
    std::vector<OutEvent> out;
    if (p.merged) {
        if (merger_ && merger_->hasMerged()) {
            merger_->syncSource(merger_->mergedSource(), keys, abs, &out);
            if (!out.empty()) emitPad(out);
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
    dockWake_.padGone(id);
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
    buttons_.setControllerCodes(player, codes);
    p.core.reset(new Mirror(p.caps, faceTagForExternal(p.info), codes));
    p.core->setKeyHook(hookFor(player));
    std::vector<OutEvent> none;  // nothing is held yet: no output
    p.core->setSwap(storeSwap(), &none);
    p.core->setIntercept(intercept_, &none);
    p.core->setXform(xformConfigFrom([this](const std::string& k) { return host_->get(k); }), &none);
    p.core->setTriggerChord(triggerChord_, &none);  // before the adopting sync below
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
    buttons_.controllerGone(player);
    releasePadTaps(/*all=*/true, player);  // a button an action tapped on it, still down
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
    if (!out.empty()) emitPad(out);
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
        builtInKeysGone(gone);
        if (!out.empty()) emitPad(out);
    }
    if (lastPressed_ == id) lastPressed_ = -1;
    host_->mergedChanged(id, false);
}

// ---- Merge Controllers and the External Controllers sub-section ----

void Router::begin(int64_t nowNs) {
    now_ = nowNs;
    lastAssign_ = host_->get(pp::kAssignKey);  // an earlier padd's request: never acted on
    // Mouse mode is off when padd starts (gammapad's main): a switch left on by an earlier padd goes.
    if (mouseWanted(host_->get(pp::kMouseActiveKey))) host_->set(pp::kMouseActiveKey, "0");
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
    // Intercept is the leases' (setIntercept), never the store's: its key is padd's own mirror.
    const bool on = intercept_;
    const bool swap = storeSwap();
    const StoreGet get = [this](const std::string& k) { return host_->get(k); };
    const android::padxform::Config xform = xformConfigFrom(get);
    const bool calibrating = calibratingFrom(get);
    motor_ = motorLevelFrom(get);
    chords_.setConfig(chordConfigFrom([this](const std::string& k) { return host_->get(k); }, spec_.hotkey,
                                      stickClicks(), spec_.back, spec_.backFallback));
    chords_.setGameRunning(!host_->get(pp::kStagePidKey).empty());
    chords_.setMenuShown(on);
    // Mouse Mode's rows and switch. Controller Bindings turning off turns it off (gammapad's
    // setAllowed); the tile can still turn it on, and it then waits for Bindings.
    mouse_.setConfig(mouseConfigFrom(get));
    browser_.setCombo(chords_.config().combo);   // gammapad's hotkeyCombo: its buttons only chord
    browserInFront_ = host_->get(pp::kGameBrowserKey) == "1";
    mouseWanted_ = mouseWanted(host_->get(pp::kMouseActiveKey));
    if (bindings_ && !chords_.config().bindings && mouseWanted_) {
        mouseWanted_ = false;
        host_->set(pp::kMouseActiveKey, "0");
    }
    bindings_ = chords_.config().bindings;
    startSelect_.setEnabled(StartSelect::enabledValue(host_->get(pp::kStartSelectLedKey)));
    // Custom Button Actions: the global rules and the running definition's (CU-W40-D5-2); never the
    // function button.
    buttons_.readRules(get, host_->get(pp::kGameDefinitionKey));
    // A rule is for the button the pad sends its code for: after ABXY Swap and Button Remap.
    buttons_.setSeen(swap, xform.remapButtons);
    {
        std::set<uint16_t> exempt;
        if (chords_.config().hotkey > 0) exempt.insert(static_cast<uint16_t>(chords_.config().hotkey));
        buttons_.setExempt(exempt);
    }
    buttons_.setIntercept(on);
    followGame();
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->setIntercept(on, &out);
        merger_->setSwap(swap, &out);
        merger_->setCalibrating(calibrating, &out);
        merger_->setXform(xform, &out);
        if (!out.empty()) emitPad(out);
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
    {
        std::vector<OutEvent> out;
        mouse_.tick(nowNs, &out);  // the pointer's step (Dev::Mouse only)
        browser_.tick(nowNs, &out);
        if (!out.empty()) host_->padEvents(out);
    }
    checkGoHome();
    chords_.tick(nowNs, &actions_);
    hot_.tick(nowNs, &hotOut_);
    runActions();
}

// Android's NanoTwoFingerTap posts nanoSummonQuickMenu (qs_summon and show_overlay) when nanoOverApp()
// holds; here the summon goes the function button's way, so the leases, the tap's record and the
// keys are the same. nanoOverApp's other tests (the screen awake, the boot over, no drastic-nano
// session, no rescue) have no Linux counterpart: a game in front is the stage's or the session's pid.
bool Router::twoFingerTap(int64_t nowNs) {
    now_ = nowNs;
    const ChordConfig& c = chords_.config();
    const bool menuShown = intercept_ || host_->get(pp::kShowOverlayKey) == "1";
    if (!android::twofinger::summons(c.twoFingerTap, chords_.gameRunning(), menuShown, c.overlay)) return false;
    ChordAction a;
    a.kind = ChordAction::Kind::Summon;
    a.summon = 1;
    a.controller = Chords::kBuiltIn;
    actions_.push_back(a);
    runActions();
    return true;
}

int64_t Router::nextDeadlineNs() const {
    int64_t next = -1;
    for (int64_t at : {chords_.nextDeadlineNs(), hot_.nextDeadlineNs(), buttons_.nextDeadlineNs(), goHomeCheckAt_,
                       mouse_.nextDeadlineNs(), browser_.nextDeadlineNs()}) {
        if (at >= 0 && (next < 0 || at < next)) next = at;
    }
    for (const PadTap& t : padTaps_) {
        if (next < 0 || t.upAt < next) next = t.upAt;
    }
    return next;
}

// ---- Back held 3 s (nano/NanoBackHold.h; ThimsyBackHold.java on Android) ----

void Router::goHome(bool quitSent) {
    namespace backhold = android::backhold;
    backhold::State s;
    s.gameRunning = chords_.gameRunning();
    s.overlay = chords_.config().overlay;
    s.quitSent = quitSent;
    // Keep Running in Background (parity item 19): a kept package goes home without its quit, as
    // Android's nanoBackHoldKeeps, and the overlay parks it (overlayGoHomeStep). Only where the image
    // keeps apps (the session's kKeepRunningKey), for a package on the list (its continuations too)
    // that is not RetroArch or the DS player, and with a Nano menu to park it: without the overlay
    // nothing could, so the quit is what brings Nano back.
    if (s.overlay) {
        const std::string pkg = host_->get(pp::kGamePackageKey);
        const auto get = [this](const std::string& k) { return host_->get(k); };
        s.keepRunning = host_->get(pp::kKeepRunningKey) == "1" && !android::keeprule::neverKept(pkg) &&
                        android::keeprule::listHas(get, pp::kKeepRunningPkgsKey, pkg);
    }
    const backhold::Plan p = backhold::plan(s);
    if (p.raise) {
        // RAISE_NANO: the overlay up and holding the pad, then the request; the overlay closes every
        // pop-up and menu on it and answers in home_ack (NanoMenuOverlay.cpp overlayGoHomeStep).
        for (int c : tapClients_) leases_.insert(c);
        if (!leases_.empty()) setIntercept(true);
        host_->set(pp::kShowOverlayKey, "1");
        goHomeFails_ = 0;
        sendGoHome();
    }
    // ESC and STOP in one: the profile's quit (the emulator's own quit key, then the stage's close).
    if (p.quit) hot_.run("quit", now_, &hotOut_);
}

void Router::sendGoHome() {
    namespace backhold = android::backhold;
    goHomeSeq_ = backhold::nextSeq(goHomeSeq_, host_->get(pp::kHomeAckKey), host_->get(pp::kGoHomeKey));
    host_->set(pp::kGoHomeKey, std::to_string(goHomeSeq_));
    goHomeCheckAt_ = now_ + static_cast<int64_t>(backhold::kCheckMs) * 1000000;
}

void Router::checkGoHome() {
    namespace backhold = android::backhold;
    if (goHomeCheckAt_ < 0 || now_ < goHomeCheckAt_) return;
    goHomeCheckAt_ = -1;
    if (backhold::nanoUp(goHomeSeq_, host_->get(pp::kHomeAckKey))) return;
    switch (backhold::fallbackFor(++goHomeFails_)) {
        case backhold::Fallback::None: break;
        case backhold::Fallback::Reassert:
            host_->route("go-home: no answer from Nano's overlay, asking again");
            host_->set(pp::kShowOverlayKey, "1");
            sendGoHome();
            break;
        case backhold::Fallback::Recover:
            // As the 10 s emergency: the pad back to the game and the overlay reset by the stage.
            host_->route("go-home: still no answer, every intercept lease dropped, overlay-reset");
            leases_.clear();
            setIntercept(false);
            if (!host_->get(pp::kStagePidKey).empty() && !host_->stage("overlay-reset")) {
                host_->route("overlay-reset: the stage did not answer");
            }
            break;
    }
}

// ---- the intercept lease and the tap's requests ----

void Router::setIntercept(bool on) {
    if (on == intercept_) return;
    intercept_ = on;
    buttons_.setIntercept(on);  // a press under way is forgotten; new ones are the menu's
    // A button an action tapped is not the merger's or a mirror's to let go: before the menu takes
    // the pad, so no game keeps it held under the menu.
    if (on) releasePadTaps(/*all=*/true);
    host_->interceptChanged(on);
    // Every held output let go and every axis centred, in one batch per device (Q4's pass rule: held
    // buttons released within one frame); the inputs held now are suppressed until released.
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->setIntercept(on, &out);
        if (!out.empty()) emitPad(out);
    }
    for (auto& p : pads_) {
        if (!p.second.core) continue;
        std::vector<OutEvent> out;
        p.second.core->setIntercept(on, &out);
        if (!out.empty()) host_->mirrorEvents(p.second.player, out);
    }
    chords_.setMenuShown(on);
    propagateTriggerChord();  // the menu ends a trigger chord; its close resumes one begun over the game
    hot_.setHeld(on, asleep_, now_, &hotOut_);
    // The menu took the pad (a summon or a lease request, the Power-hold raise among them): a
    // key_hold key is let go, as Android lets one go whenever the Quick Menu opens (HOTKEYS.md "Held
    // keys never get stuck"). The keys go out with the rest of hotOut_ (flushHotkeys).
    if (on) hot_.menuOpened(now_, &hotOut_);
    host_->set(pp::kInterceptKey, on ? "1" : "0");
}

void Router::tapConnected(int client, int64_t nowNs) {
    now_ = nowNs;
    tapClients_.insert(client);
}

void Router::tapGone(int client, int64_t nowNs) {
    now_ = nowNs;
    tapClients_.erase(client);
    // A client that closes (the overlay crashed, or was killed by the stage's watchdog) gives its
    // lease back at once; the last one turns intercept off in this call.
    if (leases_.erase(client) > 0) setIntercept(!leases_.empty());
    runActions();
}

bool Router::tapRequest(int client, const std::string& text, int64_t nowNs) {
    now_ = nowNs;
    tapClients_.insert(client);
    std::string t = text;
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r' || t.back() == ' ' || t.back() == '\0')) t.pop_back();
    const size_t keyLen = std::strlen(pp::kTapKeyRequest);
    const size_t actionLen = std::strlen(pp::kTapActionRequest);
    bool ok = true;
    if (t == pp::kTapLeaseOn) {
        leases_.insert(client);
        setIntercept(true);
    } else if (t == pp::kTapLeaseOff) {
        leases_.erase(client);
        setIntercept(!leases_.empty());
    } else if (t.size() > keyLen && t.compare(0, keyLen, pp::kTapKeyRequest) == 0) {
        // The overlay's key for the game (overlay.md 5.5): a tap on Thimsy Keys, intercept on or off.
        char* end = nullptr;
        const long code = std::strtol(t.c_str() + keyLen, &end, 10);
        ok = end && *end == 0 && code > 0 && code <= KEY_MAX && hot_.tapKey(static_cast<uint16_t>(code), now_, &hotOut_);
        host_->route(ok ? "tap asked for key " + std::to_string(code) + ", sent on Thimsy Keys"
                        : "key request refused: \"" + t + "\"");
    } else if (t.size() > actionLen && t.compare(0, actionLen, pp::kTapActionRequest) == 0) {
        // The Quick Menu's "<Emulator> Menu" row (parity item 21): the game's own menu action, run
        // once the game can take keys (HotkeyRouter::runAfterThaw). Only "menu": an overlay never
        // runs quit or a save through here.
        const std::string action = t.substr(actionLen);
        ok = action == "menu";
        if (ok) {
            host_->route("tap asked for the game's menu action");
            hot_.runAfterThaw(action, now_, &hotOut_);
        } else {
            host_->route("action request refused: \"" + t + "\"");
        }
    } else {
        ok = false;
    }
    runActions();
    return ok;
}

void Router::followGame() {
    // The launch: the stage's pid, else (no stage) the game's (C-7a); a new value is another app.
    const std::string stagePid = host_->get(pp::kStagePidKey);
    const std::string gamePid = host_->get(pp::kGamePidKey);
    const std::string launch = !stagePid.empty() ? "stage " + stagePid : !gamePid.empty() ? "game " + gamePid : "";
    const std::string definition = launch.empty() ? std::string() : host_->get(pp::kGameDefinitionKey);
    if (launch != hot_.launch()) {
        // Keep Running (parity item 19): a launch that goes away where the image keeps apps may be
        // parked behind the home or another launch; the same launch back (its stage's pid again) was resumed, and the
        // game gets every held key let go, the press that resumed it among them.
        const std::string was = hot_.launch();
        if (!was.empty() && host_->get(pp::kKeepRunningKey) == "1") {
            goneLaunches_.push_back(was);
            if (goneLaunches_.size() > kGoneLaunchesKept) goneLaunches_.erase(goneLaunches_.begin());
        }
        const auto back = std::find(goneLaunches_.begin(), goneLaunches_.end(), launch);
        if (!launch.empty() && back != goneLaunches_.end()) {
            goneLaunches_.erase(back);
            releaseIntoGame();
        }
    }
    bool read = !launch.empty() && launch != hot_.launch();
    if (read) {
        profilesGame_ = gamePid;
    } else if (!launch.empty() && !gamePid.empty() && gamePid != profilesGame_) {
        // Parity item 4: a switch starts a new game under the same stage, whose pid replaces the old
        // one's after a gap with none (Between). Its profiles are read once, when its pid appears; the
        // launch's first game, whose pid follows the stage's, was read with the launch.
        read = !profilesGame_.empty();
        profilesGame_ = gamePid;
    }
    if (read) {
        // The profiles are read once per launch and once per game a switch starts in it, never per
        // frame or per key (a user's edit counts from the next game).
        HotkeyProfiles profiles;
        if (!host_->hotkeyProfiles(host_->get(pp::kSafeModeKey) == "1", &profiles)) profiles = HotkeyProfiles();
        hot_.setProfiles(std::move(profiles));
    }
    hot_.setGame(definition, launch, now_, &hotOut_);
    hot_.setStage(!stagePid.empty());
    asleep_ = host_->get(pp::kPowerStateKey) == "sleeping";
    hot_.setHeld(intercept_, asleep_, now_, &hotOut_);
    // Dock wake: under a game, and at the home unless Nano's own sleep loop reads the buttons
    // itself (core/DockWake.h).
    const bool armed = DockWake::armedFrom(host_->get(pp::kDockIdleKey), !launch.empty(),
                                           host_->get(pp::kNanoScreenOffKey) == "1");
    if (armed != dockWake_.armed()) {
        host_->route(armed ? "docked and asleep: a controller's button will wake the device"
                           : "dock wake off");
        dockWake_.setArmed(armed);
    }
}

void Router::releaseIntoGame() {
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->releaseHeld(&out);
        if (!out.empty()) emitPad(out);
    }
    for (auto& p : pads_) {
        if (!p.second.core) continue;
        std::vector<OutEvent> out;
        p.second.core->releaseHeld(&out);
        if (!out.empty()) host_->mirrorEvents(p.second.player, out);
    }
    host_->route("a parked launch is back: every held key let go into it");
}

void Router::flushHotkeys() {
    std::vector<HotkeyOut> outs;
    outs.swap(hotOut_);
    for (const HotkeyOut& o : outs) {
        switch (o.kind) {
            case HotkeyOut::Kind::Keys:
                // Thimsy Keys (Dev::Keys): the game reads it itself; never the tap, never the menu.
                emitPad(o.keys);
                break;
            case HotkeyOut::Kind::Stage:
                if (host_->stage(o.text)) break;
                if (o.text == "close" || o.text == "close now") {
                    // The stage's pid is set but its socket took nothing: the session still closes
                    // the game (controls.md 6.3).
                    host_->route(o.text + ": the stage did not answer, the session's quit-game instead");
                    host_->set(pp::kSessionRequestKey, "quit-game");
                } else {
                    host_->route(o.text + ": the stage did not answer, not sent");
                }
                break;
            case HotkeyOut::Kind::SessionQuit:
                // No stage (a game the session started itself, C-7a): its quit-game.
                host_->set(pp::kSessionRequestKey, "quit-game");
                break;
            case HotkeyOut::Kind::Note:
                host_->route(o.text);
                break;
        }
    }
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

void Router::propagateTriggerChord() {
    const bool on = chords_.triggerChord();
    if (on == triggerChord_) return;
    triggerChord_ = on;
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->setTriggerChord(on, &out);
        if (!out.empty()) emitPad(out);
    }
    for (auto& p : pads_) {
        if (!p.second.core) continue;
        std::vector<OutEvent> out;
        p.second.core->setTriggerChord(on, &out);
        if (!out.empty()) host_->mirrorEvents(p.second.player, out);
    }
}

void Router::runActions() {
    // The hotkey layer's state changes no key brought (a game started or ended, the menu opened, a
    // pad went): the function button's state and its clean hold among them (Chords::tick). A summon
    // or the emergency below moves the intercept lease, which ends a clean hold in Chords; the loop
    // ticks again so its end (fn_hold "0") goes out in this same pass, not at the next key or timer
    // -- thimsy-rescue must never time a hold a summon already answered. It ends: a tick at one
    // instant spends each deadline once, and the states it publishes only settle.
    for (;;) {
        chords_.tick(now_, &actions_);
        if (actions_.empty()) break;
        std::vector<ChordAction> acts;
        acts.swap(actions_);
        for (const ChordAction& a : acts) {
            const int player = a.controller == Chords::kBuiltIn ? Players::kBuiltIn : a.controller;
            host_->chord(a, player);
            switch (a.kind) {
                case ChordAction::Kind::Summon:
                    // The menu opens: every tap client (the overlay) holds a lease, so intercept is on
                    // before the summon record goes out (overlay.md 4.4, Summon 1). With no client the
                    // game keeps its pad: nothing would give it back. The holds go in setIntercept; with
                    // no client the game still has its keys, and a running sequence goes on.
                    for (int c : tapClients_) leases_.insert(c);
                    if (!leases_.empty()) setIntercept(true);
                    // Android's keys, so the overlay's overlayPoll reads them unchanged (overlay.md 4.2).
                    if (a.summon == 3) host_->set(pp::kButtonMapDeviceKey, padIdentity(player).substr(0, 91));
                    host_->set(pp::kSummonKey, std::to_string(a.summon));
                    host_->set(pp::kShowOverlayKey, "1");
                    host_->summonTap(player, a.summon, ++summonSeq_);
                    break;
                case ChordAction::Kind::Hotkey:
                    // The profile's action for the game that runs (overlay.md 5.2).
                    hot_.run(a.hotkey, now_, &hotOut_);
                    break;
                case ChordAction::Kind::Quit:
                    // The profile's quit: exit (the stage's close, with the session's quit-game as the
                    // fallback without a stage) for most, the emulator's own quit key then exit for some.
                    hot_.run("quit", now_, &hotOut_);
                    break;
                case ChordAction::Kind::Emergency:
                    // The 10 s hold: every lease dropped, so the pad goes back to the game whatever the
                    // menu does, and the stage resets the overlay as its watchdog would (overlay.md 5.3).
                    leases_.clear();
                    setIntercept(false);
                    if (!host_->get(pp::kStagePidKey).empty() && !host_->stage("overlay-reset")) {
                        host_->route("overlay-reset: the stage did not answer");
                    }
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
                        emitPad({OutEvent{Dev::Pad, EV_KEY, code, 1}, OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0},
                                          OutEvent{Dev::Pad, EV_KEY, code, 0}, OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0}});
                    }
                    break;
                case ChordAction::Kind::Function:
                    // The function button's state, for the session's function + Volume (C-9b).
                    host_->set(pp::kFnKey, a.down ? "1" : "0");
                    break;
                case ChordAction::Kind::FunctionHold:
                    // The clean hold's start, for thimsy-rescue's no-summon take-over (PLAN D5,
                    // CU-W40-D13-4): the CLOCK_MONOTONIC ms it began, "0" when it ends.
                    host_->set(pp::kFnHoldKey, a.down ? pp::fnHoldValue(a.holdSinceMs) : "0");
                    break;
                case ChordAction::Kind::Menu:
                    // No Nano menu over this game: the profile's own "menu" action (RetroArch's
                    // MENU_TOGGLE, DraStic's menu key; overlay.md 4.5), run here, not left as a request.
                    hot_.run("menu", now_, &hotOut_);
                    break;
                case ChordAction::Kind::GoHome:
                    goHome(a.quitSent);
                    break;
            }
        }
    }
    propagateTriggerChord();
    runButtonActions();
    flushHotkeys();
    // Start+Select LED: only a change is written, and nothing while the setting is off.
    std::string startSelect;
    if (startSelect_.take(&startSelect)) host_->set(pp::kStartSelectKey, startSelect);
    updateBrowser();
    updateMouse();
    host_->deadline(nextDeadlineNs());
}

void Router::emitTo(int controller, const std::vector<OutEvent>& evs) {
    if (controller == Chords::kBuiltIn) {
        emitPad(evs);
    } else {
        host_->mirrorEvents(controller, evs);
    }
}

bool Router::playerHolds(int controller, uint16_t code) const {
    if (controller == Chords::kBuiltIn) return merger_ && merger_->shown(EV_KEY, code) == 1;
    const PadRec* p = mirrorRec(controller);
    return p && p->core && p->core->shown(EV_KEY, code) == 1;
}

void Router::tapUp(int controller, uint16_t code) {
    // The device has one state per key: a release here would let go for the game a button the
    // player is holding, and the merger, which has it down, would never press it again.
    if (playerHolds(controller, code)) return;
    emitTo(controller, {OutEvent{Dev::Pad, EV_KEY, code, 0}, OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0}});
}

void Router::padTap(int controller, uint16_t code) {
    // The same button tapped again before its release: let go first, so the game sees a second press.
    for (auto it = padTaps_.begin(); it != padTaps_.end();) {
        if (it->controller != controller || it->code != code) {
            ++it;
            continue;
        }
        tapUp(controller, code);
        it = padTaps_.erase(it);
    }
    emitTo(controller, {OutEvent{Dev::Pad, EV_KEY, code, 1}, OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0}});
    padTaps_.push_back(PadTap{controller, code, now_ + HotkeyRouter::kTapNs});
}

void Router::releasePadTaps(bool all, int controller) {
    for (auto it = padTaps_.begin(); it != padTaps_.end();) {
        if ((controller >= 0 && it->controller != controller) || (!all && it->upAt > now_)) {
            ++it;
            continue;
        }
        tapUp(it->controller, it->code);
        it = padTaps_.erase(it);
    }
}

void Router::runButtonActions() {
    releasePadTaps(/*all=*/false);  // the taps that came due
    buttons_.tick(now_, &fired_);
    std::vector<std::pair<int, ButtonActions::Fired>> fired;
    fired.swap(fired_);
    const ButtonActions::Getter get = [this](const std::string& k) { return host_->get(k); };
    for (const auto& [controller, f] : fired) {
        host_->route("button action " + std::to_string(f.code) + (f.longPress ? " long: " : " short: ") + f.spec);
        for (const ActionStep& s : ButtonActions::plan(controller, f.spec, get)) {
            switch (s.kind) {
                case ActionStep::Kind::KeyTap:
                    // A key on Thimsy Keys, as the hotkey router taps its keys: the router's and the
                    // editor's Keys & Media list (CU-W40-D5-7). The session reads the system keys there.
                    if (!hot_.tapKey(s.code, now_, &hotOut_, ButtonActions::tapKeys())) {
                        host_->route("button action: key " + std::to_string(s.code) +
                                     " is not on Thimsy Keys (CU-W40-D5-7)");
                    }
                    break;
                case ActionStep::Kind::PadTap:
                    padTap(controller, buttons_.deviceCode(controller, s.code));
                    break;
                case ActionStep::Kind::Set:
                    host_->set(s.key, s.value);
                    break;
                case ActionStep::Kind::OpenApp:
                    openApp(s.value);
                    break;
                case ActionStep::Kind::Shell:
                    // The session runs it as an ordinary user under the shell gate (CU-W40-D5-10).
                    host_->set(pp::kPadShellKey, s.value);
                    host_->set(pp::kSessionRequestKey, pp::kPadShellVerb);
                    break;
                case ActionStep::Kind::Note:
                    host_->route("button action: " + s.value);
                    break;
            }
        }
    }
}

void Router::openApp(const std::string& definition) {
    // The home Nano starts it (kPadOpenKey, CU-W40-D5-9): Nano builds every launch. Over a game,
    // the game closes first, through the stage's ladder so it can save, as Quit Game's hotkey does;
    // Nano comes back when it has gone and takes the request then.
    host_->set(pp::kPadOpenKey, pp::padOpenValue(now_ / HotkeyRouter::kMs, definition));
    const bool stage = !host_->get(pp::kStagePidKey).empty();
    const bool game = !host_->get(pp::kGamePidKey).empty();
    if (stage) {
        HotkeyOut o;
        o.kind = HotkeyOut::Kind::Stage;
        o.text = "close";
        hotOut_.push_back(o);
    } else if (game) {
        HotkeyOut o;
        o.kind = HotkeyOut::Kind::SessionQuit;
        hotOut_.push_back(o);
    }
    host_->route("button action: launch app " + definition + (stage || game ? " after the game closes" : ""));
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
