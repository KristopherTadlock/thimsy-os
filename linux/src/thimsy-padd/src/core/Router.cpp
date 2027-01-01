// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Router.h"

#include <linux/input.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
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
namespace ps = android::padslots;
namespace da = android::dpadaxis;
namespace bp = android::browserpad;

// The keys padd reads by thimsy/padd_protocol.h's names are the ones Nano's rows and gammapad use
// (nano/NanoPadMerge.h, nano/NanoRumbleRoute.h, nano/NanoKeepRule.h).
static_assert(std::string_view(pp::kMergeKey) == pm::kMergeKey, "Merge Controllers");
static_assert(pm::kMaxPlayers == pp::kMaxPublishedPlayers && ps::kMaxPlayers == pm::kMaxPlayers,
              "the numbers padd takes are the ones it publishes");
static_assert(std::string_view(pp::kVibrationDeviceKey) == android::rumbleroute::kVibrationDeviceKey,
              "the Vibration Device");
static_assert(std::string_view(pp::kKeepRunningPkgsKey) == android::keeprule::kBackgroundPkgsKey,
              "Keep Running in Background");
static_assert(std::string_view(pp::kDpadAxisKey) == android::dpadaxis::kModeKey &&
              std::string_view(pp::kDpadAxisResetKey) == android::dpadaxis::kResetKey &&
              std::string_view(pp::kDpadAxisKeptKey) == android::dpadaxis::kKeptKey &&
              std::string_view(pp::kDpadAxisSaidKey) == android::dpadaxis::kSaidKey &&
              std::string_view(pp::kDpadAxisDefaultKey) == android::dpadaxis::kDefaultKey, "D-pad Acts As");
static_assert(std::string_view(pp::kBrowserHintShownKey) == android::browserpad::kHintShownKey &&
              std::string_view(pp::kBrowserHintSaidKey) == android::browserpad::kHintSaidKey, "the browser's hint");
static_assert(pm::PlayerPlan::kBuiltIn == Players::kBuiltIn, "the built-in pad is player 1");

namespace {

// A node a player can hold on its own (core/PadSlots.h's isFullPadNode): gamepad buttons, or a joystick's, and
// a stick or a hat.
bool fullPad(const SourceCaps& caps) {
    const auto first = caps.keys.lower_bound(BTN_JOYSTICK);
    std::set<int> axes;
    for (const auto& a : caps.abs) axes.insert(a.first);
    return ps::isFullPadNode(first != caps.keys.end() && *first <= BTN_THUMBR, axes);
}

}  // namespace

Router::Router(PadSpec spec, RouterHost* host) : spec_(std::move(spec)), host_(host) {
    // The built-in controls are player 1 from the start, in both Merge modes, whatever node is found later:
    // device.json names them.
    MemberRec& m = members_[kBuiltInMember];
    m.key = m.baseKey = "builtin";
    m.planned = true;
    pm::Member a;
    a.id = kBuiltInMember;
    a.builtIn = true;
    plan_.arrive(std::move(a));
}

void Router::emitPad(std::vector<OutEvent> evs) {
    if (browser_.active()) mouse_.follow(evs);  // Browser Mode's filter keeps the pad from Mouse Mode's
    browser_.filter(&evs, now_);
    mouse_.filter(&evs, now_);
    if (!evs.empty()) host_->padEvents(evs);
    // gammapad's toast; padd writes none, so the session shows it (its Launch module).
    if (browser_.takeCursorToggle()) {
        askSession(std::string(pp::kBrowserCursorVerb) + (browser_.cursorMode() ? ":on" : ":off"));
    }
}

void Router::askSession(const std::string& verb) {
    host_->set(pp::kPaddRequestKey, pp::paddRequestValue(host_->get(pp::kPaddRequestKey), verb));
}

bool Router::mouseComboAllowed() const {
    // Under Nano's menu or keyboard the buttons are the menu's, as for every other hotkey: the switch would
    // flip unseen, and the game would have lost its sticks and buttons when the menu closed.
    return chords_.config().bindings && !hot_.launch().empty() && !browserInFront_ && !intercept_;
}

void Router::updateMouse() {
    // Asked again as the hold ends: Controller Bindings, the game, the browser or the menu may have changed
    // under it.
    if (mouse_.takeToggle(now_) && mouseComboAllowed()) {
        mouseWanted_ = !mouseWanted_;
        chords_.spendCombo();  // a Select held for it was the switch's: no tap as it is let go
        host_->set(pp::kMouseActiveKey, mouseWanted_ ? "1" : "0");
        host_->route(std::string("Select + R1 held: mouse mode ") + (mouseWanted_ ? "on" : "off"));
    }
    // A launch in front: the stage's pid, else the game's (followGame), as the hotkey router has it.
    const bool on = padReady_ && mouseWanted_ && chords_.config().bindings && !hot_.launch().empty() &&
                    !browser_.active();   // CU-BROWSER: Mouse Mode is off over the browser
    if (on != mouse_.active()) {
        if (merger_) {
            std::vector<OutEvent> changed;
            setPrinted(on, &changed);
            orientDpad(on, &changed);
            if (!changed.empty()) emitPad(changed);
        }
        // A button action's tap ends on the side it began on (tapPad): the other would not know who has it down.
        releasePadTaps(/*all=*/true);
        std::vector<OutEvent> out;
        // The device is shared with Browser Mode (updateBrowser): it stays while either runs.
        if (on && !browser_.active()) host_->mouseDevice(true);
        if (!on && !browser_.active()) settleXform(PadMode::Game);
        mouse_.setActive(on, now_, &out);
        if (!on && browser_.active()) {
            // Browser Mode has just taken the pad and centred it: the sticks Mouse Mode gives back are the
            // browser's, and an axis put back here would stay deflected.
            out.erase(std::remove_if(out.begin(), out.end(), [](const OutEvent& e) { return e.dev == Dev::Pad; }),
                      out.end());
        }
        if (!out.empty()) host_->padEvents(out);
        if (on) modeXform(PadMode::Mouse);
        if (!on && !browser_.active()) host_->mouseDevice(false);
        host_->route(on ? "mouse mode on" : "mouse mode off");
    }
    tellMouse();
}

void Router::followDpadAxis() {
    if (!da::offered(spec_.sticks)) return;
    const std::string stored = host_->get(pp::kDpadAxisKey);
    if (!dpadAxisRead_) {
        dpadAxisRead_ = true;
        const bool reset = da::resets(host_->get(pp::kDpadAxisResetKey));
        const std::string kept = host_->get(pp::kDpadAxisKeptKey);
        dpadAxis_ = da::atStart(stored, reset, kept, spec_.sticks);
        dpadAxisChosen_ = !reset && kept == da::name(dpadAxis_);
    } else {
        da::Mode mode;
        if (da::parse(stored, &mode) && da::allowed(mode, spec_.sticks) && mode != dpadAxis_) {
            dpadAxis_ = mode;
            dpadAxisSay_ = true;
            dpadAxisChosen_ = true;
            host_->route(std::string("d-pad direction: ") + da::name(mode) + " (the menu's)");
            storeDpadAxis(/*choice=*/true);
            return;
        }
    }
    storeDpadAxis();
}

void Router::chooseDpadAxis(da::Mode mode) {
    if (!da::offered(spec_.sticks) || !da::allowed(mode, spec_.sticks)) {
        host_->route(std::string("d-pad direction: this device has no ") + da::name(mode));
        return;
    }
    dpadAxis_ = mode;
    dpadAxisSay_ = true;
    dpadAxisChosen_ = true;
    storeDpadAxis(/*choice=*/true);
    host_->route(std::string("d-pad direction: ") + da::name(mode));
    if (!merger_) return;
    std::vector<OutEvent> out;
    orientDpad(mouse_.active(), &out);
    if (!out.empty()) emitPad(out);
}

void Router::resetDpadAxis() {
    if (!dpadAxisRead_ || !da::offered(spec_.sticks) || !da::resets(host_->get(pp::kDpadAxisResetKey))) return;
    dpadAxisSay_ = false;
    dpadAxisChosen_ = false;
    dpadAxis_ = da::Mode::Dpad;
    storeDpadAxis();
}

void Router::startDpadAxis() {
    if (!dpadAxisRead_ || !da::offered(spec_.sticks)) return;
    const std::string published = host_->get(pp::kDpadAxisDefaultKey);
    const bool reset = da::resets(host_->get(pp::kDpadAxisResetKey));
    da::Default d;
    dpadAxisExplicit_ = da::shownDefault(published, spec_.sticks, &d) && da::isExplicit(d.source);
    const da::Mode mode = da::atLaunch(published, reset, host_->get(pp::kDpadAxisKeptKey), dpadAxis_, spec_.sticks);
    if (reset || mode != dpadAxis_) dpadAxisSay_ = false;   // a default, like a reset, is not said
    dpadAxis_ = mode;
    dpadAxisChosen_ = !reset && host_->get(pp::kDpadAxisKeptKey) == da::name(mode);
    storeDpadAxis();
}

void Router::dpadForMenu() {
    if (hot_.launch().empty() || browserInFront_ || !da::offered(spec_.sticks) || !da::blocksMenus(dpadAxis_)) return;
    host_->route("d-pad direction: the emulator's menu needs the d-pad");
    chooseDpadAxis(da::Mode::Dpad);
}

void Router::storeDpadAxis(bool choice) {
    const std::string mode = da::name(dpadAxis_);
    if (host_->get(pp::kDpadAxisKey) != mode) host_->set(pp::kDpadAxisKey, mode);
    const std::string was = host_->get(pp::kDpadAxisKeptKey);
    const bool reset = da::resets(host_->get(pp::kDpadAxisResetKey));
    // The reset just turned off: the mode the player chose is the one kept from now.
    if (dpadAxisReset_ && !reset && dpadAxisChosen_) choice = true;
    dpadAxisReset_ = reset;
    const std::string kept = da::keptAfter(reset, choice, dpadAxis_, was, spec_.sticks);
    if (was != kept) host_->set(pp::kDpadAxisKeptKey, kept);
}

void Router::orientDpad(bool mouseMode, std::vector<OutEvent>* out) {
    const bool on = da::offered(spec_.sticks) && !hot_.launch().empty() && !browserInFront_ && !mouseMode;
    chords_.setDpadAxis(on);
    if (merger_) merger_->setDpadAxis(on ? dpadAxis_ : da::Mode::Dpad, out);
}

void Router::tellDpadAxis() {
    if (!dpadAxisSay_ || intercept_) return;
    // Under the loading screen the session shows no notice yet: it waits for the game's pid.
    if (!hot_.launch().empty() && host_->get(pp::kGamePidKey).empty()) return;
    dpadAxisSay_ = false;
    if (hot_.launch().empty()) return;  // at the home the row itself shows it
    const long n = std::strtol(host_->get(pp::kDpadAxisSaidKey).c_str(), nullptr, 10);
    host_->set(pp::kDpadAxisSaidKey, da::said(n < 0 || n >= 1000000 ? 1 : n + 1, dpadAxis_));
}

void Router::tellMouse() {
    // The session hears a changed value only, so a change without a word empties the key: the next is heard.
    const auto tell = [this](bool on, const char* said) {
        if (mouseTold_ == on) return;
        mouseTold_ = on;
        host_->set(pp::kMouseSaidKey, said);
    };
    if (hot_.launch().empty()) {
        tell(false, "");   // the game went, and Mouse Mode with it: nothing to say at the home
        return;
    }
    if (!chords_.config().bindings) tell(mouse_.active(), "");   // the Controller Bindings row says it
    if (intercept_ || browserInFront_) return;
    tell(mouse_.active(), mouse_.active() ? "on" : "off");
}

void Router::updateBrowser() {
    // On while the browser is in front and Controller Bindings is on; steps aside under Nano's
    // overlay/keyboard (the intercept lease). The mouse device is shared with Mouse Mode.
    const bool on = padReady_ && browserInFront_ && chords_.config().bindings && !intercept_ &&
                    !hot_.launch().empty();
    if (on == browser_.active()) return;
    std::vector<OutEvent> out;
    if (on && !mouse_.active()) host_->mouseDevice(true);
    if (on && mouse_.active()) settleXform(PadMode::Browser);   // Mouse Mode hands over (below)
    if (!on && !mouse_.active()) modeXform(PadMode::Game);
    browser_.setActive(on, now_, &out);
    // It reads the pad now, or a game does: a combo button held across that is no tap for either.
    chords_.setBrowser(on);
    chords_.spendCombo();
    if (!out.empty()) host_->padEvents(out);
    if (on) modeXform(PadMode::Browser);
    if (!on && !mouse_.active()) host_->mouseDevice(false);
    host_->route(on ? "browser mode on" : "browser mode off");
    if (on) updateMouse();   // Mouse Mode off while Browser Mode runs
}

void Router::usedInBrowser(bool external, const std::vector<OutEvent>& evs) {
    if (!browser_.active() || !browser_.use(external, evs)) return;
    // The hint, at the first use: before it the browser may still be starting. The session shows it over a
    // running game or app only, which has its pid, and writes that it was shown; until then each browser asks.
    if (browserHintDone_ || browser_.padLayout() == bp::Layout::Two || host_->get(pp::kGamePidKey).empty()) return;
    browserHintDone_ = true;
    if (host_->get(pp::kBrowserHintShownKey) == "1") return;
    host_->set(pp::kBrowserHintSaidKey, bp::name(browser_.padLayout()));
}

Router::PadMode Router::padMode() const {
    return browser_.active() ? PadMode::Browser : mouse_.active() ? PadMode::Mouse : PadMode::Game;
}

android::padxform::Config Router::builtInXform(PadMode mode) const {
    android::padxform::Config c = builtInXform_;
    switch (mode) {
        case PadMode::Game:
            break;
        case PadMode::Browser:
            if (!ownLeftStick_ || browserLayout_ != bp::Layout::Two) c.dpadToAnalog = false;
            // The left stick is the pointer there.
            if (bp::leftStickPoints(browserLayout_)) c.analogToDpad = false;
            break;
        case PadMode::Mouse:
            // The four that gammapad's InputTransformer leaves out while its Mouse Mode runs.
            c.sensitivity = 0;
            c.analogToDpad = false;
            c.dpadToAnalog = false;
            c.axisButtons.clear();
            break;
    }
    return c;
}

void Router::modeXform(PadMode mode) {
    if (!merger_) return;
    std::vector<OutEvent> out;
    merger_->setXform(builtInXform(mode), &out);
    if (!out.empty()) emitPad(out);
}

void Router::settleXform(PadMode mode) {
    if (!merger_) return;
    std::vector<OutEvent> out;
    merger_->setXform(builtInXform(mode), &out);
    browser_.filter(&out, now_);  // off here: it only follows
    mouse_.follow(out);
    out.erase(std::remove_if(out.begin(), out.end(), [](const OutEvent& e) { return e.dev == Dev::Pad; }), out.end());
    if (!out.empty()) host_->padEvents(out);  // the menu's tap
}

KeyHook Router::builtInHook() {
    return [this](const std::vector<KeyEdge>& edges) {
        // Mouse Mode's combo (Select + R1 held 2 s), before anything takes the keys.
        mouse_.comboKeys(edges, mouseComboAllowed(), now_);
        // The d-pad's directions (a device that lacks a stick) are the hotkey layer's alone.
        std::vector<KeyEdge> buttons, dpad;
        for (const KeyEdge& e : edges) (da::isBtnDpad(e.code) ? dpad : buttons).push_back(e);
        // A button with a Custom Button Action is the action's, press and release (core/ButtonActions.h);
        // the rest go to the Start+Select tracker and the hotkey layer as they came.
        std::vector<KeyEdge> rest;
        std::set<uint16_t> keep = buttons_.keys(Chords::kBuiltIn, buttons, now_, &fired_, &rest);
        startSelect_.keys(Chords::kBuiltIn, rest);  // published after the call (runActions)
        rest.insert(rest.end(), dpad.begin(), dpad.end());
        const std::set<uint16_t> chordKeep = chords_.keys(Chords::kBuiltIn, rest, now_, &actions_);
        keep.insert(chordKeep.begin(), chordKeep.end());
        const std::set<uint16_t> given = chords_.takeGiven(Chords::kBuiltIn);
        if (!given.empty()) merger_->giveBack(given);
        const std::set<uint16_t> letGo = chords_.takeLetGo(Chords::kBuiltIn);
        if (!letGo.empty()) merger_->letGo(letGo);
        return keep;
    };
}

bool Router::storeSwap() { return android::hkcombo::boolValue(host_->get(pp::kSwapKey), false); }

// The device's own pad has L3 and R3 (the Hotkey Combo's rule): its layout without the room for a
// external pads, which declares them on every device.
bool Router::stickClicks() const { return builtInKeys_.count(BTN_THUMBL) && builtInKeys_.count(BTN_THUMBR); }

const Layout& Router::attachPad(const std::vector<std::optional<SourceCaps>>& caps) {
    const Layout own = computeLayout(spec_, caps);
    builtInKeys_ = own.padKeys;
    builtInCaps_ = caps;
    builtInCaps_.resize(spec_.sources.size());
    builtInPress_.clear();
    for (size_t i = 0; i < spec_.sources.size(); ++i) {
        builtInPress_.push_back(PressWatch::builtIn(spec_, static_cast<int>(i), builtInCaps_[i]));
    }
    merger_.reset(new Merger(spec_, caps, /*mergeRoom=*/true));
    merger_->setFaceTag(faceTagFor(spec_));
    merger_->setKeyHook(builtInHook());
    merger_->setDpadKeys(da::offered(spec_.sticks));
    chords_.setDpadKeys(da::offered(spec_.sticks));
    { std::vector<OutEvent> none; merger_->setTriggerChord(triggerChord_, &none); }
    // device.json says which sticks the device has: every layout declares ABS_X and ABS_Y. Browser Mode's layout
    // is by them (CU-BROWSER-PADS); a lone stick without a name is the one it is mapped to. In Mouse Mode the
    // left one always points.
    ownLeftStick_ = std::any_of(spec_.axes.begin(), spec_.axes.end(),
                                [](const AxisMap& a) { return a.to == ABS_X; });
    mouse_.configure(merger_->layout(), spec_.back);
    browserLayout_ = bp::layoutOf(spec_.sticks);
    if (browserLayout_ == bp::Layout::Two && ownLeftStick_ && !own.padAbs.count(ABS_RX)) browserLayout_ = bp::Layout::Left;
    browser_.configure(merger_->layout(), browserLayout_, browserLowMemory_);
    return merger_->layout();
}

void Router::padReady(const std::string& eventNode, int64_t nowNs) {
    padReady_ = true;
    padEventNode_ = eventNode;
    // A "1" an earlier padd left (it stopped with the chord held) would hide the next press's change.
    if (host_->get(pp::kStartSelectKey) == "1") host_->set(pp::kStartSelectKey, "0");
    applySettings(nowNs);  // the hotkey layer's settings, now that the pad's layout is known
    reconcile();  // the other players' devices, and the pads that came before this one stood
    runActions();
}

void Router::attachSource(int source, const SourceCaps& caps) {
    if (!merger_ || source < 0 || source >= static_cast<int>(builtInCaps_.size())) return;
    merger_->attachSource(source, caps);
    builtInCaps_[source] = caps;
    builtInPress_[source] = PressWatch::builtIn(spec_, source, builtInCaps_[source]);
}

bool Router::dockWakeTakes(int pad, const SourceEvent& e) {
    const DockWake::Verdict v = dockWake_.event(pad, e.type, e.code, e.value, now_ / HotkeyRouter::kMs);
    if (v == DockWake::Verdict::Wake) {
        host_->route("docked and asleep: a controller's button wakes the device");
        askSession(pp::kDockWakeVerb);
    }
    if (v != DockWake::Verdict::Pass) return true;
    // A press while the screen is off and a game is frozen (a sleep without a suspend, a doze) would
    // wait in the game's queue and reach it at the wake. Releases and sticks go on: the state is right
    // when the game runs again.
    return asleep_ && chords_.gameRunning() && e.type == EV_KEY && e.value == 1;
}

void Router::padEvent(const SourceEvent& e, int64_t nowNs) {
    if (!merger_ || ps::outputEcho(e.type)) return;
    now_ = nowNs;
    if (dockWakeTakes(dockPadBuiltIn(e.source), e)) return;
    if (identifyActive_ && e.source >= 0 && e.source < static_cast<int>(builtInPress_.size())) {
        reportPress(kBuiltInMember, &builtInPress_[e.source], e);
    }
    if (android::rumbleroute::isPadPress(e.type, e.code, e.value)) lastPressed_ = kBuiltInPress;
    std::vector<OutEvent> out;
    merger_->process(e, &out);
    usedInBrowser(/*external=*/false, out);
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
    // As detachPad: the source went, the player did not let go, so no tap and no action comes of it.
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

int Router::newHandle() {
    // The next one no connected controller holds (a wrap passes over those still held, and the built-in one).
    int h = nextHandle_;
    while (h <= kBuiltInMember || members_.count(h)) h = h + 1 < kHandleSpan ? h + 1 : kBuiltInMember + 1;
    nextHandle_ = h + 1 < kHandleSpan ? h + 1 : kBuiltInMember + 1;
    return h;
}

int Router::placeMember(const PadRec& p) {
    const NodeInfo& n = p.info;
    const uint16_t vid = static_cast<uint16_t>(n.vendor), pid = static_cast<uint16_t>(n.product);
    const std::string base = ps::controllerKey(n.uniq, vid, pid, n.name, n.phys);
    std::vector<ps::MemberNodes> sameKey;
    for (const auto& [handle, m] : members_) {
        if (handle == kBuiltInMember || m.baseKey != base) continue;
        ps::MemberNodes nodes;
        nodes.id = handle;
        nodes.key = m.key;
        for (int nid : m.nodes) {
            const PadRec& q = pads_.at(nid);
            if (ps::samePath(q.info.phys, n.phys)) nodes.samePath = true;
            if (!fullPad(q.caps)) continue;
            nodes.fullPad = true;
            // One uniq on two buses is one pad, on its cable and on Bluetooth.
            if ((n.uniq.empty() || q.info.bus == n.bus) && host_->padConnected(nid)) nodes.livePad = true;
        }
        sameKey.push_back(std::move(nodes));
    }
    const bool full = fullPad(p.caps);
    // A key-only node of the handheld itself (Devices to Capture names one): the built-in controls' own.
    if (!full && sameKey.empty() && n.bus != BUS_USB && n.bus != BUS_BLUETOOTH) return kBuiltInMember;
    // A Bluetooth uniq is the pad's own address; a USB one is whatever serial its maker put in, which two
    // pads may share.
    const bool byUniq = !n.uniq.empty();
    const bool ownPlayer = full && (!byUniq || n.bus == BUS_USB);
    const ps::NodePlace place = ps::placeNode(sameKey, base, n.usbInterface, ownPlayer, byUniq);
    int handle = place.id;
    if (handle == 0) {
        // After a restart of padd the controller keeps the id the slots file had for it.
        if (restoredValid_) {
            handle = ps::restoredMemberId(restored_.pads, place.key, n.uniq, vid, pid, n.name,
                                          [this](int h) { return h <= kBuiltInMember || members_.count(h) > 0; });
        }
        if (handle == 0) handle = newHandle();
        members_[handle].baseKey = base;
    }
    MemberRec& m = members_.at(handle);
    if (!m.planned) m.key = place.key;  // the planner takes the key when it numbers the controller
    return handle;
}

void Router::padArrived(int id, const NodeInfo& info, const SourceCaps& caps, int64_t nowNs) {
    if (id < 0 || pads_.count(id)) return;
    now_ = nowNs;
    PadRec rec;
    rec.info = info;
    rec.caps = caps;
    rec.press = PressWatch::external(caps, padCodesOf(info));
    rec.member = placeMember(rec);
    members_.at(rec.member).nodes.insert(id);
    const bool planned = members_.at(rec.member).planned;
    pads_.emplace(id, std::move(rec));
    if (settling_) return;
    if (planned) {
        reconcile();  // another node of a controller that has its player
    } else {
        planPending();
    }
    runActions();
}

void Router::settled(int64_t nowNs) {
    now_ = nowNs;
    if (!settling_) return;
    settling_ = false;
    planPending();
    runActions();
}

void Router::planPending() {
    if (settling_) return;
    std::vector<pm::Member> arrivals;
    std::set<int> back;
    for (auto& [handle, m] : members_) {
        if (m.planned || m.nodes.empty()) continue;
        m.planned = true;
        const NodeInfo& n = pads_.at(*m.nodes.begin()).info;
        pm::Member a;
        a.id = handle;
        a.key = m.key;
        a.arrivedMs = nowMs();
        a.bus = n.bus == BUS_USB ? pm::kBusUsb : n.bus == BUS_BLUETOOTH ? pm::kBusBluetooth : pm::kBusOther;
        a.phys = n.phys;
        a.uniq = n.uniq;
        const ps::SlotPadLine* line = nullptr;
        for (const ps::SlotPadLine& l : restored_.pads) {
            if (restoredValid_ && !l.builtIn && l.memberId == handle) line = &l;
        }
        if (!line) {
            arrivals.push_back(std::move(a));
            continue;
        }
        a.player = line->player;
        a.manual = line->manual;
        plan_.restore(std::move(a));
        back.insert(handle);
    }
    if (restoredValid_) {
        // One that was there and is not now left while no padd ran: its number is remembered, as leave() does.
        for (const ps::SlotPadLine& l : restored_.pads) {
            if (!l.builtIn && l.player > 0 && !back.count(l.memberId)) plan_.remember(l.key, l.player, l.manual);
        }
    }
    plan_.arriveBoot(std::move(arrivals));
    plan_.promoteWaiting();
    restoredValid_ = false;
    restored_ = ps::SlotsFile{};
    reconcile();
}

void Router::externalEvent(int id, const SourceEvent& e, int64_t nowNs) {
    auto it = pads_.find(id);
    if (it == pads_.end()) return;
    // A vibration or light command padd or a game wrote to the pad comes back here as its event (evdev gives
    // it to every reader): it is no report, so nothing below hears it, and the pad stays unheard.
    if (ps::outputEcho(e.type)) return;
    PadRec& p = it->second;
    if (e.type != EV_SYN) p.heard = true;
    now_ = nowNs;
    if (dockWakeTakes(id, e)) return;
    if (identifyActive_) reportPress(p.member, &p.press, e);
    if (p.source < 0) return;  // it waits for a number, or its device could not be made
    std::vector<OutEvent> out;
    SourceEvent m = e;
    m.source = p.source;
    if (p.player != Players::kBuiltIn) {
        // Another player's: its device only. Nothing else of padd's hears it, so nothing else runs.
        players_[p.player].core->process(m, &out);
        if (!out.empty()) host_->playerEvents(p.player, out);
        return;
    }
    if (android::rumbleroute::isPadPress(e.type, e.code, e.value)) lastPressed_ = id;
    merger_->process(m, &out);
    usedInBrowser(/*external=*/true, out);
    if (!out.empty()) emitPad(out);
    runActions();
}

bool Router::externalNeedsSync(int id) const {
    auto it = pads_.find(id);
    if (it == pads_.end() || it->second.source < 0) return false;
    const PadRec& p = it->second;
    const Merger* core = p.player == Players::kBuiltIn ? merger_.get() : players_[p.player].core.get();
    return core->needsSync(p.source);
}

void Router::syncExternal(int id, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                          int64_t nowNs) {
    auto it = pads_.find(id);
    if (it == pads_.end() || it->second.source < 0) return;
    const PadRec& p = it->second;
    now_ = nowNs;
    dockWake_.padGone(id);  // as syncSource
    std::vector<OutEvent> out;
    if (p.player != Players::kBuiltIn) {
        players_[p.player].core->syncSource(p.source, keys, abs, &out);
        if (!out.empty()) host_->playerEvents(p.player, out);
        return;
    }
    merger_->syncSource(p.source, keys, abs, &out);
    if (!out.empty()) emitPad(out);
    runActions();
}

void Router::padLeft(int id, int64_t nowNs) {
    auto it = pads_.find(id);
    if (it == pads_.end()) return;
    now_ = nowNs;
    // What it held is let go first; nobody else moves, unless a controller waits for the number.
    detachPad(id, it->second);
    const int handle = it->second.member;
    pads_.erase(it);
    dockWake_.padGone(id);
    MemberRec& m = members_.at(handle);
    m.nodes.erase(id);
    if (m.nodes.empty() && handle != kBuiltInMember) {
        const bool planned = m.planned;
        members_.erase(handle);
        if (planned) plan_.leave(handle);
    }
    if (!settling_) reconcile();
    runActions();
}

int Router::playerOf(int id) const {
    auto it = pads_.find(id);
    return it == pads_.end() ? 0 : plan_.playerOf(it->second.member);
}

int Router::handleOf(int id) const {
    auto it = pads_.find(id);
    return it == pads_.end() ? -1 : it->second.member;
}

std::optional<int> Router::mergedPad() const {
    const std::optional<int> m = plan_.merged();
    if (!m) return std::nullopt;
    auto it = members_.find(*m);
    if (it == members_.end() || it->second.nodes.empty()) return std::nullopt;
    return *it->second.nodes.begin();
}

// ---- the players' devices ----

void Router::detachPad(int id, PadRec& p) {
    if (p.source >= 0) {
        std::vector<OutEvent> out;
        if (p.player == Players::kBuiltIn) {
            // What only it held let go on Thimsy Gamepad, its axes at rest. The hotkey layer forgets those
            // keys rather than hearing them let go: the pad went (or moves to another player), the player did
            // not let go (a function button held as it went is no tap).
            std::set<uint16_t> gone;
            merger_->detachMember(p.source, &out, &gone);
            builtInKeysGone(gone);
            if (!out.empty()) emitPad(out);
        } else {
            Merger& core = *players_[p.player].core;
            core.detachMember(p.source, &out);
            if (!out.empty()) host_->playerEvents(p.player, out);
        }
        p.source = -1;
        if (p.player == Players::kBuiltIn) refreshPadSticks();
    }
    if (lastPressed_ == id) lastPressed_ = -1;
}

void Router::attachPadTo(int id, PadRec& p, int player) {
    Merger* core = player == Players::kBuiltIn ? (padReady_ ? merger_.get() : nullptr) : players_[player].core.get();
    if (!core) return;  // the device is not there yet, or could not be made
    p.source = core->attachMember(p.caps, faceTagForExternal(p.info), padCodesOf(p.info));
    if (p.source < 0) return;
    if (player == Players::kBuiltIn) refreshPadSticks();
    // A button held as it came here (from another player, or the row pressed on this pad) is no press on this
    // device, nor to the hotkey layer (adopt).
    std::set<uint16_t> keys;
    std::map<uint16_t, int32_t> abs;
    if (!host_->padState(id, &keys, &abs)) return;
    if (!p.heard) {
        // The kernel's value of an axis nothing was reported on yet is 0: the middle of a signed one, but the
        // far end of a HID pad's stick, 0 to 255. Such a pad may first report when it is touched, and a game
        // would read a stick pushed up and left until then. It rests instead.
        for (auto a = abs.begin(); a != abs.end();) {
            auto range = p.caps.abs.find(a->first);
            const bool unread = a->second == 0 && range != p.caps.abs.end() && range->second.min >= 0;
            a = unread ? abs.erase(a) : std::next(a);
        }
    }
    std::vector<OutEvent> out;
    core->syncSource(p.source, keys, abs, &out, /*adopt=*/true);
    if (out.empty()) return;
    if (player == Players::kBuiltIn) emitPad(out);
    else host_->playerEvents(player, out);
}

void Router::refreshPadSticks() {
    // By controller, not by node: a pair of Joy-Cons has one stick click on each. A node that is no whole pad
    // (motion, a touchpad) says nothing by itself.
    std::map<int, std::pair<bool, std::set<uint16_t>>> members;
    for (const auto& [id, p] : pads_) {
        if (p.player != Players::kBuiltIn || p.source < 0 || p.member == kBuiltInMember) continue;
        auto& m = members[p.member];
        m.first |= fullPad(p.caps);
        for (const auto& b : mergedRoutes(p.caps, merger_->layout(), p.source, padCodesOf(p.info)).buttons) {
            m.second.insert(b.second.code);
        }
    }
    chords_.setPadWithoutSticks(std::any_of(members.begin(), members.end(), [](const auto& m) {
        const std::set<uint16_t>& keys = m.second.second;
        return m.second.first && !(keys.count(BTN_THUMBL) && keys.count(BTN_THUMBR));
    }));
    browser_.setCombo(chords_.config().combo, chords_.startSelectToo());
}

void Router::applyTo(int player, Merger* core, std::vector<OutEvent>* out) {
    core->setXform(xform_, out);
    core->setGated(gate_.menuContext || player > gate_.appLimit, out);
}

bool Router::makePlayer(int player) {
    PlayerRec& r = players_[player];
    std::unique_ptr<Merger> core(new Merger(merger_->layout()));
    core->setFaceTag(faceTagForExternal(NodeInfo{}));
    std::set<uint16_t> blocked;
    for (uint16_t k : core->layout().padKeys) {
        if (ps::playerOneOnlyKey(k)) blocked.insert(k);
    }
    core->setBlockedKeys(blocked);
    std::vector<OutEvent> none;  // nothing is held yet: no output
    applyTo(player, core.get(), &none);
    std::string node;
    if (!host_->createPlayer(player, core->layout(), &node)) {
        if (!r.failed) host_->route("player " + std::to_string(player) + "'s device could not be made: its pads are silent");
        r.failed = true;
        return false;
    }
    r.core = std::move(core);
    r.eventNode = node;
    r.failed = false;
    return true;
}

void Router::reconcile() {
    // What moves lets go first, on the device it leaves.
    std::vector<int> moved;
    for (auto& [id, p] : pads_) {
        if (!members_.at(p.member).planned) continue;
        const int want = plan_.playerOf(p.member);
        if (want == p.player) continue;
        detachPad(id, p);
        p.player = want;
        moved.push_back(id);
    }
    for (int n = 2; n <= kMaxPlayers; ++n) {
        if (!plan_.membersOf(n).empty()) lifecycle_.join(n);
        else if (lifecycle_.life(n) == ps::SlotLife::Live) lifecycle_.part(n, 0);
    }
    std::set<int> stand;  // the players whose device is there
    for (int n = 2; n <= kMaxPlayers; ++n) {
        if (life(n) != ps::SlotLife::Gone) stand.insert(n);
    }
    // Then the devices that are missing, in player order after Thimsy Gamepad, and the pads join.
    if (padReady_) {
        for (int n = 2; n <= kMaxPlayers; ++n) {
            if (stand.count(n) && !players_[n].core) makePlayer(n);
        }
    }
    updateGate();
    for (int id : moved) host_->padMoved(id, pads_.at(id).player);
    for (auto& [id, p] : pads_) {
        if (p.player > 0 && p.source < 0) attachPadTo(id, p, p.player);
    }
    // And last the devices nobody needs any more.
    for (int n = 2; n <= kMaxPlayers; ++n) {
        if (stand.count(n)) continue;
        PlayerRec& r = players_[n];
        r.failed = false;
        if (!r.core) continue;
        host_->destroyPlayer(n);
        r.core.reset();
        r.eventNode.clear();
    }
    showPlayers();
    publishPlayers();
    publishSlots();
}

void Router::showPlayers() {
    for (const auto& [handle, m] : members_) {
        const int player = plan_.playerOf(handle);
        if (handle == kBuiltInMember || player <= 0) continue;
        // Node by node: one that joins a controller with its number (its cable, or its new node as it
        // re-enumerates) shows whatever the kernel's driver lit it with.
        for (int id : m.nodes) {
            int& lit = pads_.at(id).lit;
            if (lit == player) continue;
            lit = player;
            host_->lights(id, player);
        }
    }
}

void Router::updateGate() {
    const bool launch = !hot_.launch().empty();
    ps::GateInputs in;
    if (launch) in.fgPkg = frontPackage();
    in.session = lifecycle_.session();
    in.appFocus = launch;
    // The browser is an app only player 1 navigates, as Android's is in players.txt.
    in.overlayTakesPad = intercept_ || browserInFront_;
    gate_ = ps::decideGate(table_, in);
    identifyActive_ = identifyOn_ && (intercept_ || !launch);
    for (int n = 2; n <= kMaxPlayers; ++n) {
        if (!players_[n].core) continue;
        std::vector<OutEvent> out;
        applyTo(n, players_[n].core.get(), &out);
        if (!out.empty()) host_->playerEvents(n, out);
    }
}

// ---- the session ----

std::string Router::frontPackage() {
    // The session writes the package before the stage starts, so an app's standby devices are there before
    // it looks.
    std::string pkg = host_->get(pp::kGamePackageKey);
    if (!pkg.empty()) return pkg;
    // A launch with no package goes by its definition's id, but only once a pid says it runs. The session
    // writes one key at a time (the definition, then the package, then the pids) and clears the pids first
    // (Launch.cpp's setGameKeys and clearKeys): before the pid the package may still come, and with the pids
    // gone since followGame read them the package has just been taken away. Neither is another app.
    if (hot_.launch().empty()) return "";
    if (host_->get(pp::kStagePidKey).empty() && host_->get(pp::kGamePidKey).empty()) return "";
    pkg = host_->get(pp::kGameDefinitionKey);
    return pkg.empty() ? "launch" : pkg;  // one neither key names (a game with no definition)
}

ps::SlotLife Router::life(int player) const {
    const ps::SlotLife own = lifecycle_.life(player);
    if (own != ps::SlotLife::Gone) return own;
    for (const auto& k : kept_) {
        if (k.second.life.exists(player)) return ps::SlotLife::Idle;
    }
    return ps::SlotLife::Gone;
}

bool Router::parked(const std::string& pkg) {
    // "<n>:<package>,...": the launches the session keeps behind the home.
    const std::string v = host_->get(pp::kLaunchParkedKey);
    for (size_t at = 0; at < v.size();) {
        size_t end = v.find(',', at);
        if (end == std::string::npos) end = v.size();
        const size_t colon = v.find(':', at);
        if (colon != std::string::npos && colon < end && v.compare(colon + 1, end - colon - 1, pkg) == 0) return true;
        at = end + 1;
    }
    return false;
}

void Router::followSession() {
    const std::string pkg = frontPackage();
    const std::string& session = lifecycle_.session();
    const bool app = !pkg.empty() && !browserInFront_ && !ps::limitFor(table_, pkg).menu;
    // Only an app that comes to the front starts its session (gammapad's slotTick): one still there when Nano
    // announces the next does not take it back.
    const bool came = app && pkg != frontApp_;
    frontApp_ = app ? pkg : "";
    followKept(pkg);
    if (app) {
        sessionEndAt_ = -1;
        // A runner of Nano's own is never replaced here.
        if (pkg != session && session.compare(0, 7, "runner:") != 0 && (came || session.empty())) {
            startSession(pkg, /*fromLaunch=*/true);
        }
        return;
    }
    if (session.empty() || !sessionFromLaunch_ || parked(session)) sessionEndAt_ = -1;
    else if (sessionEndAt_ < 0) sessionEndAt_ = now_ + kSessionEndNs;
}

void Router::startSession(const std::string& pkg, bool fromLaunch) {
    if (pkg == lifecycle_.session()) return;
    // An app that is parked, or still in front while Nano announces the next, has its players' devices open:
    // they stay for it, whatever is played meanwhile.
    const std::string was = lifecycle_.session();
    if (!was.empty() && (was == frontPackage() || parked(was))) kept_[was].life = lifecycle_;
    const auto back = kept_.find(pkg);
    if (back != kept_.end()) {
        lifecycle_ = back->second.life;
        kept_.erase(back);
    }
    sessionFromLaunch_ = fromLaunch;
    sessionEndAt_ = -1;
    lifecycle_.startSession(pkg, ps::limitFor(table_, pkg).standby);
    reconcile();
}

void Router::followKept(const std::string& front) {
    bool gone = false;
    for (auto k = kept_.begin(); k != kept_.end();) {
        Kept& s = k->second;
        const bool stays = k->first == front || parked(k->first);
        if (stays) s.endAt = -1;
        else if (s.endAt < 0) s.endAt = now_ + kSessionEndNs;
        // With another app in front it was closed. With none it may be on its way back: the session takes it
        // off the parked list before it writes its keys.
        if (stays || (front.empty() && now_ < s.endAt)) {
            ++k;
            continue;
        }
        k = kept_.erase(k);
        gone = true;
    }
    if (gone) reconcile();
}

void Router::endSession() {
    sessionEndAt_ = -1;
    sessionFromLaunch_ = false;
    lifecycle_.endSession();
    reconcile();
}

// ---- Merge Controllers and the External Controllers sub-section ----

void Router::begin(int64_t nowNs, bool scanning) {
    now_ = nowNs;
    settling_ = scanning;
    // Mouse mode is off when padd starts (gammapad's main): a switch left on by an earlier padd goes.
    if (mouseWanted(host_->get(pp::kMouseActiveKey))) host_->set(pp::kMouseActiveKey, "0");
    // What that padd said must not hide this one's first word.
    if (!host_->get(pp::kMouseSaidKey).empty()) host_->set(pp::kMouseSaidKey, "");
    const std::string players = host_->playersTable();
    for (size_t at = 0; at < players.size();) {
        size_t end = players.find('\n', at);
        if (end == std::string::npos) end = players.size();
        const std::string line = players.substr(at, end - at);
        at = end + 1;
        std::string pkg;
        ps::PlayerLimit row;
        const size_t first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos || line[first] == '#') continue;
        if (ps::parsePlayersLine(line, pkg, row)) table_[pkg] = row;
        else host_->route("players.txt: not a row: \"" + line + "\"");
    }
    // The ids start at the seconds since boot (mod 1000) times 1000, and above the slots file's, so an id Nano
    // still holds from an earlier padd names no other controller.
    nextHandle_ = std::max(kBuiltInMember + 1, static_cast<int>((nowNs / 1000000000) % 1000) * 1000);
    const bool merge = pm::mergeOn([this](const std::string& k) { return host_->get(k); });
    bootId_ = host_->bootId();
    slotsGen_ = std::strtoll(host_->get(pp::kSlotsGenKey).c_str(), nullptr, 10);
    ps::SlotsFile saved;
    if (!bootId_.empty() && ps::parseSlotsFile(host_->savedSlots(), saved) && saved.bootId == bootId_) {
        restoredBoot_ = true;
        sessionSeq_ = saved.sessionSeq;
        for (const ps::SlotSeenLine& l : saved.seen) plan_.remember(l.key, l.player, l.manual);
        for (const ps::SlotPadLine& l : saved.pads) {
            if (l.memberId >= nextHandle_ && l.memberId + 1 < kHandleSpan) nextHandle_ = l.memberId + 1;
        }
        // The numbers are the file's only for the Merge setting they were made with.
        restoredValid_ = saved.merge == merge;
        if (restoredValid_) restored_ = std::move(saved);
    }
    // A command already in the store was an earlier padd's to answer; identify is a state.
    assignSeq_.initFrom(host_->get(pp::kAssignKey));
    vibrateSeq_.initFrom(host_->get(pp::kVibrateKey));
    const std::string identify = host_->get(pp::kIdentifyKey);
    identifySeq_.initFrom(identify);
    if (!ps::parseIdentify(identify, &identifyOn_)) identifyOn_ = false;
    plan_.setMerge(merge);  // no external pad is in the plan yet: it moves nobody
    // Nano writes its runner's session once, at the runner's start: one that runs now goes on, or its players
    // past the first would be silent to its end.
    const std::string session = host_->get(pp::kSessionKey);
    sessionSeqs_.initFrom(session);
    int64_t seq = 0;
    std::string pkg;
    if (ps::parseSession(session, &seq, &pkg) && pkg.compare(0, 7, "runner:") == 0) {
        sessionSeq_ = std::max(sessionSeq_, seq);
        startSession(pkg, /*fromLaunch=*/false);
    }
    runActions();
}

void Router::applyMerge() {
    // The one key and its default, in every display mode (nano/NanoPadMerge.h's mergeOn, as Nano's
    // row and gammapad read it; the static_asserts above hold the key to the protocol's).
    const bool on = pm::mergeOn([this](const std::string& k) { return host_->get(k); });
    if (on == plan_.merge()) return;
    plan_.setMerge(on);
    reconcile();
}

bool Router::assign(int id, int player, int64_t nowNs) {
    now_ = nowNs;
    const int handle = handleOf(id);
    const bool done = !plan_.assign(handle, player).empty();
    reconcile();  // the number may only have become one set by hand: the slots file says so
    runActions();
    return done;
}

void Router::applyCommands() {
    int64_t seq = 0;
    int member = 0, player = 0;
    const std::string assign = host_->get(pp::kAssignKey);
    if (ps::parseAssign(assign, &member, &player) && assignSeq_.accept(assign, &seq)) {
        // The built-in controls and an id no connected controller has: the plan changes nothing.
        plan_.assign(member, player);
        reconcile();
    }
    bool on = false;
    const std::string identify = host_->get(pp::kIdentifyKey);
    if (ps::parseIdentify(identify, &on) && identifySeq_.accept(identify, &seq)) {
        identifyOn_ = on;
        for (PressWatch& w : builtInPress_) w.reset();
        for (auto& p : pads_) p.second.press.reset();
        updateGate();
    }
    const std::string vibrate = host_->get(pp::kVibrateKey);
    if (ps::parseVibrate(vibrate, &member) && vibrateSeq_.accept(vibrate, &seq)) applyVibrate(member, seq);
    std::string pkg;
    const std::string session = host_->get(pp::kSessionKey);
    if (ps::parseSession(session, &sessionSeq_, &pkg) && sessionSeqs_.accept(session, &seq)) {
        if (!pkg.empty()) {
            startSession(pkg, /*fromLaunch=*/false);
        } else if (!lifecycle_.session().empty()) {
            // Nano's end of it. An app that is still in front, or parked behind the home, keeps its players'
            // devices: the launch ends that session (followSession).
            if (lifecycle_.session() == frontPackage() || parked(lifecycle_.session())) sessionFromLaunch_ = true;
            else endSession();
        }
        publishSlots();  // the answer: the file with this seq, even when no player changed
    }
}

void Router::applyVibrate(int member, int64_t seq) {
    // Only while the sub-section is open and Nano has the pad: a stray request buzzes nothing.
    if (!identifyActive_) return;
    auto it = members_.find(member);
    const bool known = it != members_.end();
    std::vector<int> motors;
    if (known) {
        for (int id : it->second.nodes) {
            if (pads_.at(id).caps.ff.count(FF_RUMBLE)) motors.push_back(id);
        }
    }
    std::string answer = ps::vibrateDecision(known, !motors.empty(), known ? it->second.vibratedMs : 0, nowMs());
    if (answer == "ok") {
        it->second.vibratedMs = nowMs();
        bool played = false;
        for (int id : motors) played = host_->buzz(id) || played;
        if (!played) answer = "fail";
    }
    host_->set(pp::kVibratedKey, std::to_string(seq) + " " + answer);
}

void Router::reportPress(int member, PressWatch* watch, const SourceEvent& e) {
    if (!watch->event(e.type, e.code, e.value)) return;
    const std::string report = pressReports_.report(member, nowMs());
    if (!report.empty()) host_->set(pp::kPressedKey, report);
}

void Router::publishSlots() {
    if (!padReady_ || settling_) return;
    ps::SlotsFile f;
    f.bootId = bootId_;
    f.sessionSeq = sessionSeq_;
    f.merge = plan_.merge();
    for (int n = 1; n <= kMaxPlayers; ++n) {
        if (life(n) != ps::SlotLife::Gone) f.slots[n] = life(n);
    }
    for (const auto& [handle, m] : members_) {
        ps::SlotPadLine line;
        line.memberId = handle;
        line.player = plan_.playerOf(handle);
        if (handle == kBuiltInMember) {
            line.builtIn = true;
            line.vid = kVendor;
            line.pid = kPadProduct;
            line.version = kVersion;
            line.name = kPadName;
            f.pads.push_back(std::move(line));
            continue;
        }
        if (!m.planned || m.nodes.empty()) continue;
        // Its name and ids are the pad node's, not a key-only node's that came first.
        const PadRec* pad = &pads_.at(*m.nodes.begin());
        for (int id : m.nodes) {
            const PadRec& p = pads_.at(id);
            if (!fullPad(pad->caps) && fullPad(p.caps)) pad = &p;
            if (p.caps.ff.count(FF_RUMBLE)) line.rumble = true;
        }
        line.manual = plan_.manualOf(handle);
        line.waiting = line.player == 0;
        line.vid = static_cast<uint16_t>(pad->info.vendor);
        line.pid = static_cast<uint16_t>(pad->info.product);
        line.version = static_cast<uint16_t>(pad->info.version);
        line.uniq = pad->info.uniq;
        line.name = pad->info.name;
        line.key = m.key;
        f.pads.push_back(std::move(line));
    }
    for (const auto& [key, r] : plan_.remembered()) {
        ps::SlotSeenLine line;
        line.player = r.player;
        line.manual = r.manual;
        line.key = key;
        f.seen.push_back(std::move(line));
    }
    std::string text = ps::formatSlotsFile(f);
    if (text == slotsText_ || !host_->saveSlots(text)) return;  // not written: tried again at the next change
    slotsText_ = std::move(text);
    host_->set(pp::kSlotsGenKey, std::to_string(++slotsGen_));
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
    for (const auto& [id, rec] : pads_) {
        if (rec.player != Players::kBuiltIn) continue;
        rr::Pad p;
        p.id = id;
        p.name = rec.info.name;
        p.hasFF = rec.caps.ff.count(FF_RUMBLE) > 0;
        pads.push_back(p);
    }
    const std::string device = host_->get(pp::kVibrationDeviceKey);
    const bool direct = !device.empty() && found && found(device);
    const rr::Route r = rr::choose(pads, lastPressed_, device, direct);
    RumbleTarget t;
    switch (r.kind) {
        case rr::Route::kPad:
            t.kind = RumbleTarget::Kind::Pad;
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

std::vector<int> Router::rumblePads(int player) const {
    std::vector<int> out;
    for (const auto& [id, p] : pads_) {
        if (p.player == player && p.source >= 0 && p.caps.ff.count(FF_RUMBLE)) out.push_back(id);
    }
    return out;
}

// ---- settings and time ----

void Router::applySettings(int64_t nowNs) {
    now_ = nowNs;
    // Intercept is the leases' (setIntercept), never the store's: its key is padd's own mirror.
    const bool on = intercept_;
    const bool swap = storeSwap();
    const StoreGet get = [this](const std::string& k) { return host_->get(k); };
    const android::padxform::Config xform = xformConfigFrom(get);
    builtInXform_ = xform;
    // The other players': no combos, whose buttons are player 1's, and no calibration of the handheld's sticks.
    xform_ = xform;
    xform_.combos.clear();
    xform_.userCal.clear();
    const bool calibrating = calibratingFrom(get);
    motor_ = motorLevelFrom(get);
    chords_.setConfig(chordConfigFrom([this](const std::string& k) { return host_->get(k); }, spec_.hotkey,
                                      stickClicks(), spec_.back, spec_.backFallback));
    chords_.setGame(host_->get(pp::kStagePidKey));
    chords_.setMenuShown(on);
    // Mouse Mode's rows and switch. Controller Bindings turning off turns it off (gammapad's
    // setAllowed); the tile can still turn it on, and it then waits for Bindings.
    mouse_.setConfig(mouseConfigFrom(get));
    browser_.setCombo(chords_.config().combo, chords_.startSelectToo());   // gammapad's hotkeyCombo: its buttons only chord
    browserInFront_ = host_->get(pp::kGameBrowserKey) == "1";
    gameKind_ = host_->get(pp::kGameKindKey);
    gameDefinition_ = host_->get(pp::kGameDefinitionKey);
    mouseWanted_ = mouseWanted(host_->get(pp::kMouseActiveKey));
    if (bindings_ && !chords_.config().bindings && mouseWanted_) {
        mouseWanted_ = false;
        host_->set(pp::kMouseActiveKey, "0");
    }
    bindings_ = chords_.config().bindings;
    startSelect_.setEnabled(StartSelect::enabledValue(host_->get(pp::kStartSelectLedKey)));
    // Custom Button Actions: the global rules and the running definition's (CU-W40-D5-2); never the
    // function button.
    buttons_.readRules(get, gameDefinition_);
    // A rule is for the button the pad sends its code for: after ABXY Swap and Button Remap.
    buttons_.setSeen(swap, xform.remapButtons);
    {
        std::set<uint16_t> exempt;
        if (chords_.config().hotkey > 0) exempt.insert(static_cast<uint16_t>(chords_.config().hotkey));
        buttons_.setExempt(exempt);
    }
    buttons_.setIntercept(on);
    followGame();
    followDpadAxis();
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->setIntercept(on, &out);
        orientDpad(mouse_.active(), &out);
        setPrinted(mouse_.active(), &out);
        merger_->setSwap(swap, &out);
        merger_->setCalibrating(calibrating, &out);
        merger_->setXform(builtInXform(padMode()), &out);
        if (!out.empty()) emitPad(out);
    }
    // Merge Controllers (its key may have changed), then what Nano asked for, then the session of the launch in
    // front; and every other player's device follows the settings and the launch.
    applyMerge();
    applyCommands();
    followSession();
    updateGate();
    for (int n = 2; n <= kMaxPlayers; ++n) {
        if (!players_[n].failed) continue;
        reconcile();  // a device that could not be made is asked for again
        break;
    }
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
    if (sessionEndAt_ >= 0 && now_ >= sessionEndAt_) endSession();
    for (const auto& k : kept_) {
        if (k.second.endAt < 0 || now_ < k.second.endAt) continue;
        followKept(frontPackage());
        break;
    }
    chords_.tick(nowNs, &actions_);
    if (hot_.thenDue(nowNs)) {
        // A quit's exit is due. The session takes the old game's pid away before the stage says it is done
        // closing: the pid read last, a switch's old game is seen as closing or gone, though the loop may
        // not have come to the change yet.
        hot_.setClosing(host_->get(pp::kGameClosingKey) == "1");
        followGamePid(host_->get(pp::kGamePidKey), true);
    }
    hot_.tick(nowNs, &hotOut_);
    runActions();
}

// Android's NanoTwoFingerTap posts nanoSummonQuickMenu (qs_summon and show_overlay) when nanoOverApp()
// holds; here the summon goes the function button's way, so the leases, the tap's record and the
// keys are the same. nanoOverApp's other tests (the screen awake, the boot over, no native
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
                       mouse_.nextDeadlineNs(), browser_.nextDeadlineNs(), sessionEndAt_}) {
        if (at >= 0 && (next < 0 || at < next)) next = at;
    }
    for (const PadTap& t : padTaps_) {
        if (next < 0 || t.upAt < next) next = t.upAt;
    }
    for (const ComboTap& t : comboTaps_) {
        const int64_t at = (t.down ? t.tap.upAt : t.tap.downAt) * HotkeyRouter::kMs;
        if (next < 0 || at < next) next = at;
    }
    for (const auto& k : kept_) {
        if (k.second.endAt >= 0 && (next < 0 || k.second.endAt < next)) next = k.second.endAt;
    }
    return next;
}

// ---- Back held 3 s, or a lone function button 2 s (nano/NanoBackHold.h; ThimsyBackHold.java on Android) ----

void Router::goHome(bool quitSent) {
    namespace backhold = android::backhold;
    backhold::State s;
    s.gameRunning = chords_.gameRunning();
    s.overlay = chords_.config().overlay;
    s.quitSent = quitSent;
    // Keep Running in Background (parity item 19): a kept package goes home without its quit, as
    // Android's nanoBackHoldKeeps, and the overlay parks it (overlayGoHomeStep). Only where the image
    // keeps apps (the session's kKeepRunningKey), for a package on the list (its continuations too)
    // that is not RetroArch, and with a Nano menu to park it: without the overlay
    // nothing could, so the quit is what brings Nano back.
    if (s.overlay) {
        const std::string pkg = host_->get(pp::kGamePackageKey);
        const auto get = [this](const std::string& k) { return host_->get(k); };
        s.keepRunning = host_->get(pp::kKeepRunningKey) == "1" && !android::keeprule::neverKept(pkg) &&
                        android::keeprule::listHas(get, pp::kKeepRunningPkgsKey, pkg);
    }
    const backhold::Plan p = backhold::plan(s);
    if (p.raise && !s.gameRunning) {
        // Intercept left on after the game and its overlay ended: Nano's home is in front already. A raise
        // would show a menu nobody draws; the pad goes back to the home.
        host_->route("go-home: no game is running, Nano's home is in front");
        leases_.clear();
        setIntercept(false);
    } else if (p.raise) {
        // RAISE_NANO: the overlay up and holding the pad, then the request; the overlay closes every
        // pop-up and menu on it and answers in home_ack (NanoMenuOverlay.cpp overlayGoHomeStep).
        for (int c : tapClients_) leases_.insert(c);
        if (!leases_.empty()) setIntercept(true);
        // The request before the raise: a raise that finds it does not hold the game, which has to run
        // to save as it closes (NanoMenuOverlay.cpp overlayShow).
        goHomeFails_ = 0;
        sendGoHome();
        host_->set(pp::kShowOverlayKey, "1");
    }
    // ESC and STOP in one: the profile's quit (the emulator's own quit key, then the stage's close).
    if (p.quit) runHotkey("quit");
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
    if (!chords_.gameRunning()) {
        // The game ended, and its overlay with it, before the answer: Nano's home is what comes up. Asking
        // again would raise a menu nobody draws.
        host_->route("go-home: the game has ended, Nano's home is in front");
        leases_.clear();
        setIntercept(false);
        return;
    }
    switch (backhold::fallbackFor(++goHomeFails_)) {
        case backhold::Fallback::None: break;
        case backhold::Fallback::Reassert:
            host_->route("go-home: no answer from Nano's overlay, asking again");
            sendGoHome();
            host_->set(pp::kShowOverlayKey, "1");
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
    // A button an action tapped is not the merger's to let go: before the menu takes
    // the pad, so no game keeps it held under the menu.
    if (on) releasePadTaps(/*all=*/true);
    if (on) runComboTaps(/*drop=*/true);
    host_->interceptChanged(on);
    // Every held output let go and every axis centred, in one batch per device (Q4's pass rule: held
    // buttons released within one frame); the inputs held now are suppressed until released.
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->setIntercept(on, &out);
        if (!out.empty()) emitPad(out);
    }
    updateGate();  // the other players: the menu is player 1's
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
        // A menu that takes the pad under another's lease: the CPU Quick Menu, when the overlay the summon
        // gave a lease to is stuck. Intercept does not change, so Chords hears of it here.
        if (leases_.insert(client).second && intercept_) chords_.anotherMenuShown();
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
            dpadForMenu();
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

void Router::runHotkey(const std::string& action) {
    if (action == "quit") {
        // Between a switch's two games the stage has cleared the key, and nothing is there to read the
        // emulator's own quit key either. A launch whose first game is still to come is not that.
        const bool between = !profilesGame_.empty() && host_->get(pp::kGamePidKey).empty() &&
                             hot_.launch() == "stage " + host_->get(pp::kStagePidKey);
        hot_.setClosing(between || host_->get(pp::kGameClosingKey) == "1");
    }
    hot_.run(action, now_, &hotOut_);
}

void Router::followGamePid(const std::string& gamePid, bool sameLaunch) {
    // The first pid of a launch, or of one that came back, takes nothing away: there was none before it.
    if (!hotGame_.empty() && gamePid != hotGame_) {
        hot_.gameGone(&hotOut_);
        if (sameLaunch) resetDpadAxis();   // another launch: followGame did, or gave a resumed one its mode back
    }
    hotGame_ = gamePid;
}

void Router::followGame() {
    // The launch: the stage's pid, else (no stage) the game's (C-7a); a new value is another app.
    const std::string stagePid = host_->get(pp::kStagePidKey);
    const std::string gamePid = host_->get(pp::kGamePidKey);
    const std::string launch = !stagePid.empty() ? "stage " + stagePid : !gamePid.empty() ? "game " + gamePid : "";
    const std::string definition = launch.empty() ? std::string() : host_->get(pp::kGameDefinitionKey);
    if (launch != hot_.launch()) {
        const da::Mode left = dpadAxis_;
        const bool leftExplicit = dpadAxisExplicit_;
        const bool leftChosen = dpadAxisChosen_;
        if (launch.empty()) resetDpadAxis();
        else startDpadAxis();
        browser_.opened();
        browserHintDone_ = false;
        // The session hears a changed value only: the next browser's hint has to be one.
        if (!host_->get(pp::kBrowserHintSaidKey).empty()) host_->set(pp::kBrowserHintSaidKey, "");
        // Keep Running (parity item 19): a launch that goes away where the image keeps apps may be
        // parked behind the home or another launch; the same launch back (its stage's pid again) was resumed, and the
        // game gets every held key let go, the press that resumed it among them.
        const std::string was = hot_.launch();
        if (!was.empty() && host_->get(pp::kKeepRunningKey) == "1") {
            goneLaunches_.push_back({was, left, leftExplicit, leftChosen});
            if (goneLaunches_.size() > kGoneLaunchesKept) goneLaunches_.erase(goneLaunches_.begin());
        }
        const auto back = std::find_if(goneLaunches_.begin(), goneLaunches_.end(),
                                       [&launch](const GoneLaunch& g) { return g.launch == launch; });
        if (!launch.empty() && back != goneLaunches_.end()) {
            // Going home and back is no end and no start of it: its d-pad is as it was.
            if (dpadAxisRead_ && da::offered(spec_.sticks)) {
                // Reset on, or a mode the player set for it: as it was left. Else the kept choice, and where a
                // default could have replaced it, again as it was left.
                const bool reset = da::resets(host_->get(pp::kDpadAxisResetKey));
                da::Mode kept = da::Mode::Dpad;
                const std::string stored = host_->get(pp::kDpadAxisKeptKey);
                const bool haveKept = !stored.empty() && da::parse(stored, &kept) && da::allowed(kept, spec_.sticks);
                if (reset || back->dpadExplicit) dpadAxis_ = back->dpadAxis;
                else if (haveKept) dpadAxis_ = kept;
                else if (da::defaultsShown(spec_.sticks)) dpadAxis_ = back->dpadAxis;
                dpadAxisExplicit_ = back->dpadExplicit;
                dpadAxisChosen_ = haveKept && !reset && !back->dpadExplicit ? true : back->dpadChosen;
                storeDpadAxis();
            }
            goneLaunches_.erase(back);
            releaseIntoGame();
        }
    }
    bool switched = false;
    bool read = !launch.empty() && launch != hot_.launch();
    if (read) {
        profilesGame_ = gamePid;
    } else if (!launch.empty() && !gamePid.empty() && gamePid != profilesGame_) {
        // Parity item 4: a switch starts a new game under the same stage, whose pid replaces the old
        // one's after a gap with none (Between). Its profiles are read once, when its pid appears; the
        // launch's first game, whose pid follows the stage's, was read with the launch.
        read = switched = !profilesGame_.empty();
        profilesGame_ = gamePid;
    }
    if (read) {
        // The profiles are read once per launch and once per game a switch starts in it, never per
        // frame or per key (a user's edit counts from the next game).
        HotkeyProfiles profiles;
        if (!host_->hotkeyProfiles(host_->get(pp::kSafeModeKey) == "1", &profiles)) profiles = HotkeyProfiles();
        hot_.setProfiles(std::move(profiles));
    }
    followGamePid(gamePid, launch == hot_.launch());
    // A switch of game under one stage is a start: Nano published its default before the old game was closed.
    if (switched) startDpadAxis();
    hot_.setGame(definition, launch, now_, &hotOut_);
    chords_.setOwnMenu(hot_.opensMenu(), hot_.menuButton());
    hot_.setStage(!stagePid.empty());
    const bool wasAsleep = asleep_;
    asleep_ = host_->get(pp::kPowerStateKey) == "sleeping" && host_->get(pp::kGameWokenKey) != "1";
    if (asleep_ && !wasAsleep) {
        // Nothing stays pressed in the sleeping game, and a combo button let go meanwhile is no tap for it.
        chords_.spendCombo();
        runComboTaps(/*drop=*/true);
    }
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
    for (int n = 2; n <= kMaxPlayers; ++n) {
        if (!players_[n].core) continue;
        std::vector<OutEvent> out;
        players_[n].core->releaseHeld(&out);
        if (!out.empty()) host_->playerEvents(n, out);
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
                    askSession("quit-game");
                } else {
                    host_->route(o.text + ": the stage did not answer, not sent");
                }
                break;
            case HotkeyOut::Kind::SessionQuit:
                // No stage (a game the session started itself, C-7a): its quit-game.
                askSession("quit-game");
                break;
            case HotkeyOut::Kind::Note:
                host_->route(o.text);
                break;
        }
    }
}

std::string Router::padIdentity(bool external) {
    char ids[24];
    std::snprintf(ids, sizeof ids, "%04x:%04x", static_cast<unsigned>(kVendor), static_cast<unsigned>(kPadProduct));
    return std::string(ids) + (external ? ":ext:" : ":builtin:") + kPadName;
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
            const int player = Players::kBuiltIn;  // the only one the hotkey layer hears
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
                    if (a.summon == 3) host_->set(pp::kButtonMapDeviceKey, padIdentity(lastPressed_ >= 0).substr(0, 91));
                    host_->set(pp::kSummonSeqKey, std::to_string(++summonSeq_));
                    host_->set(pp::kSummonKey, std::to_string(a.summon));
                    host_->set(pp::kShowOverlayKey, "1");
                    host_->summonTap(player, a.summon, summonSeq_);
                    break;
                case ChordAction::Kind::Hotkey:
                    if (a.hotkey == "menu") dpadForMenu();
                    // The profile's action for the game that runs (overlay.md 5.2).
                    runHotkey(a.hotkey);
                    break;
                case ChordAction::Kind::Quit:
                    // The profile's quit: exit (the stage's close, with the session's quit-game as the
                    // fallback without a stage) for most, the emulator's own quit key then exit for some.
                    runHotkey("quit");
                    break;
                case ChordAction::Kind::Emergency:
                    // The 10 s hold: every lease dropped, so the pad goes back to the game whatever the
                    // menu does, and the stage resets the overlay as its watchdog would (overlay.md 5.3).
                    // The summon goes too, before the reset: the keys stay set, and the overlay started
                    // again would raise the menu on them at once and take the pad and the game back.
                    leases_.clear();
                    setIntercept(false);
                    host_->set(pp::kSummonKey, "0");
                    host_->set(pp::kShowOverlayKey, "0");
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
                case ChordAction::Kind::Tap:
                    if (a.key >= 0) comboTap(static_cast<uint16_t>(a.key));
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
                    // MENU_TOGGLE, a standalone's menu key; overlay.md 4.5), run here, not left as a request.
                    dpadForMenu();
                    hot_.run("menu", now_, &hotOut_);
                    break;
                case ChordAction::Kind::DpadAxis:
                    chooseDpadAxis(static_cast<da::Mode>(a.key));
                    break;
                case ChordAction::Kind::GoHome:
                    goHome(a.quitSent);
                    break;
            }
        }
    }
    if (chords_.takeMenuButtons() && hot_.hasMenu()) dpadForMenu();
    propagateTriggerChord();
    runButtonActions();
    flushHotkeys();
    // Start+Select LED: only a change is written, and nothing while the setting is off.
    std::string startSelect;
    if (startSelect_.take(&startSelect)) host_->set(pp::kStartSelectKey, startSelect);
    updateBrowser();
    updateMouse();
    tellDpadAxis();
    host_->deadline(nextDeadlineNs());
}

void Router::tapPad(uint16_t code, int32_t value) {
    const std::vector<OutEvent> evs = {OutEvent{Dev::Pad, EV_KEY, code, value},
                                       OutEvent{Dev::Pad, EV_SYN, SYN_REPORT, 0}};
    if (mouse_.active()) host_->padEvents(evs);
    else emitPad(evs);
}

void Router::tapUp(uint16_t code) {
    // The device has one state per key: a release here would let go for the game a button the
    // player is holding, and the merger, which has it down, would never press it again. In Mouse Mode
    // the game has none of the player's buttons, only the tap's.
    if (!mouse_.active() && merger_ && merger_->shown(EV_KEY, code) == 1) return;
    tapPad(code, 0);
}

void Router::padTap(uint16_t code) {
    // The same button tapped again before its release: let go first, so the game sees a second press.
    for (auto it = padTaps_.begin(); it != padTaps_.end();) {
        if (it->code != code) {
            ++it;
            continue;
        }
        tapUp(code);
        it = padTaps_.erase(it);
    }
    tapPad(code, 1);
    padTaps_.push_back(PadTap{code, now_ + HotkeyRouter::kTapNs});
}

void Router::comboTap(uint16_t code) {
    if (!merger_) return;
    const auto last = lastComboTap_.find(code);
    const long now = static_cast<long>(now_ / HotkeyRouter::kMs);
    ComboTap t;
    t.code = code;
    t.tap = android::hkcombo::nextTap(last == lastComboTap_.end() ? nullptr : &last->second, now);
    // The one before it may end sooner now.
    for (auto it = comboTaps_.rbegin(); it != comboTaps_.rend(); ++it) {
        if (it->code != code) continue;
        it->tap = last->second;
        break;
    }
    comboTaps_.push_back(t);
    lastComboTap_[code] = t.tap;
    runComboTaps(/*drop=*/false);
}

void Router::runComboTaps(bool drop) {
    namespace hkcombo = android::hkcombo;
    const long now = static_cast<long>(now_ / HotkeyRouter::kMs);
    std::set<uint16_t> busy;  // the buttons with a tap earlier in the list
    for (auto it = comboTaps_.begin(); it != comboTaps_.end();) {
        std::vector<OutEvent> out;
        if (it->down ? drop || it->tap.upAt <= now : drop) {
            if (it->down && merger_) merger_->setTapped(it->code, false, &out);  // nothing where a menu let it go
            const uint16_t code = it->code;
            it = comboTaps_.erase(it);
            // This may run late: the game still has the button up long enough before the next one.
            const auto next = std::find_if(it, comboTaps_.end(), [code](const ComboTap& t) { return t.code == code; });
            if (next != comboTaps_.end() && next->tap.downAt < now + hkcombo::kTapMinMs) {
                next->tap.downAt = now + hkcombo::kTapMinMs;
                next->tap.upAt = std::max(next->tap.upAt, next->tap.downAt + hkcombo::kTapMinMs);
            }
        } else {
            if (merger_ && !it->down && it->tap.downAt <= now && !busy.count(it->code)) {
                merger_->setTapped(it->code, true, &out);
                it->down = true;
                it->tap.upAt = std::max(it->tap.upAt, now + hkcombo::kTapMinMs);
            }
            busy.insert(it->code);
            ++it;
        }
        if (!out.empty()) emitPad(out);
    }
}

void Router::releasePadTaps(bool all) {
    for (auto it = padTaps_.begin(); it != padTaps_.end();) {
        if (!all && it->upAt > now_) {
            ++it;
            continue;
        }
        tapUp(it->code);
        it = padTaps_.erase(it);
    }
}

void Router::runButtonActions() {
    releasePadTaps(/*all=*/false);  // the taps that came due
    runComboTaps(/*drop=*/false);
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
                    padTap(buttons_.deviceCode(controller, s.code));
                    break;
                case ActionStep::Kind::Set:
                    host_->set(s.key, s.value);
                    break;
                case ActionStep::Kind::OpenApp:
                    openApp(s.value);
                    break;
                case ActionStep::Kind::Shell:
                    // The session runs it as an ordinary user under the shell gate (CU-W40-D5-10).
                    host_->set(pp::padShellKey(pp::nextPaddRequest(host_->get(pp::kPaddRequestKey))), s.value);
                    askSession(pp::kPadShellVerb);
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
        if (!clear && n == Players::kBuiltIn && padReady_) v = playerValue(padEventNode_, kVendor, kPadProduct, kPadName);
        if (!clear && n > 1 && players_[n].core) {
            v = playerValue(players_[n].eventNode, kVendor, kPadProduct, ps::slotName(n));
        }
        const std::string key = std::string(kPlayerKeyPrefix) + std::to_string(n);
        if (host_->get(key) != v) host_->set(key, v);
    }
    // The pad merged into player 1 (no node of its own: "-").
    std::string merged;
    const std::optional<int> m = clear ? std::nullopt : mergedPad();
    if (m) {
        const NodeInfo& n = pads_.at(*m).info;
        merged = playerValue("", n.vendor, n.product, n.name);
    }
    if (host_->get(pp::kMergedKey) != merged) host_->set(pp::kMergedKey, merged);
    // Every external controller's id and player, lowest player first; the whole list is the slots file.
    std::vector<pp::PadPlace> places;
    if (!clear) {
        for (const auto& [handle, rec] : members_) {
            const int player = plan_.playerOf(handle);
            if (handle != kBuiltInMember && rec.planned && player > 0) places.push_back({handle, player});
        }
        std::stable_sort(places.begin(), places.end(),
                         [](const pp::PadPlace& a, const pp::PadPlace& b) { return a.player < b.player; });
    }
    const std::string pads = pp::padsValue(places);
    if (host_->get(pp::kPadsKey) != pads) host_->set(pp::kPadsKey, pads);
}

}  // namespace padd
