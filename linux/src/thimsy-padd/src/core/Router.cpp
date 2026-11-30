// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
#include "core/Router.h"

#include <linux/input.h>

#include <cstdio>
#include <utility>

#include "core/PadClass.h"
#include "thimsy/padd_protocol.h"

namespace padd {

namespace pp = thimsy::padd;

Router::Router(PadSpec spec, RouterHost* host) : spec_(std::move(spec)), host_(host) {}

KeyHook Router::hookFor(int controller) {
    return [this, controller](const std::vector<KeyEdge>& edges) {
        return chords_.keys(controller, edges, now_, &actions_);
    };
}

bool Router::storeSwap() { return android::hkcombo::boolValue(host_->get(pp::kSwapKey), false); }

bool Router::storeIntercept() { return host_->get(pp::kInterceptKey) == "1"; }

bool Router::stickClicks() const {
    if (!merger_) return false;
    const std::set<uint16_t>& k = merger_->layout().padKeys;
    return k.count(BTN_THUMBL) && k.count(BTN_THUMBR);
}

const Layout& Router::attachPad(const std::vector<std::optional<SourceCaps>>& caps) {
    merger_.reset(new Merger(spec_, caps));
    merger_->setFaceTag(faceTagFor(spec_));
    merger_->setKeyHook(hookFor(Chords::kBuiltIn));
    return merger_->layout();
}

void Router::padReady(const std::string& eventNode, int64_t nowNs) {
    padReady_ = true;
    padEventNode_ = eventNode;
    applySettings(nowNs);  // the hotkey layer's settings, now that the pad's layout is known
    publishPlayers();
}

void Router::attachSource(int source, const SourceCaps& caps) {
    if (merger_) merger_->attachSource(source, caps);
}

void Router::padEvent(const SourceEvent& e, int64_t nowNs) {
    if (!merger_) return;
    now_ = nowNs;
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

void Router::addMirror(int player, const NodeInfo& info, const SourceCaps& caps, const std::string& eventNode,
                       int64_t nowNs) {
    now_ = nowNs;
    MirrorRec& m = mirrors_[player];
    m.info = info;
    m.eventNode = eventNode;
    m.core.reset(new Mirror(caps, faceTagForExternal(info)));
    m.core->setKeyHook(hookFor(player));
    std::vector<OutEvent> none;  // nothing is held yet: no output
    m.core->setSwap(storeSwap(), &none);
    m.core->setIntercept(storeIntercept(), &none);
    publishPlayers();
}

void Router::mirrorEvent(int player, const SourceEvent& e, int64_t nowNs) {
    auto it = mirrors_.find(player);
    if (it == mirrors_.end()) return;
    now_ = nowNs;
    std::vector<OutEvent> out;
    it->second.core->process(e, &out);
    if (!out.empty()) host_->mirrorEvents(player, out);
    runActions();
}

bool Router::mirrorNeedsSync(int player) const {
    auto it = mirrors_.find(player);
    return it != mirrors_.end() && it->second.core->needsSync();
}

void Router::syncMirror(int player, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                        int64_t nowNs) {
    auto it = mirrors_.find(player);
    if (it == mirrors_.end()) return;
    now_ = nowNs;
    std::vector<OutEvent> out;
    it->second.core->sync(keys, abs, &out);
    if (!out.empty()) host_->mirrorEvents(player, out);
    runActions();
}

void Router::removeMirror(int player, int64_t nowNs) {
    auto it = mirrors_.find(player);
    if (it == mirrors_.end()) return;
    now_ = nowNs;
    // The hotkey layer forgets the pad first: the releases drop() reports through the key hook are
    // a removal, not the player letting go (a function button held when the pad went is no tap).
    chords_.controllerGone(player);
    std::vector<OutEvent> out;
    it->second.core->drop(&out);  // the game sees every held button let go before the pad goes
    if (!out.empty()) host_->mirrorEvents(player, out);
    mirrors_.erase(it);
    players_.give(player);
    publishPlayers();
    runActions();
}

const Mirror* Router::mirror(int player) const {
    auto it = mirrors_.find(player);
    return it == mirrors_.end() ? nullptr : it->second.core.get();
}

void Router::applySettings(int64_t nowNs) {
    now_ = nowNs;
    const bool on = storeIntercept();
    const bool swap = storeSwap();
    chords_.setConfig(chordConfigFrom([this](const std::string& k) { return host_->get(k); }, spec_.hotkey,
                                      stickClicks()));
    chords_.setGameRunning(!host_->get(pp::kStagePidKey).empty());
    chords_.setMenuShown(on);
    if (on != intercept_) {
        intercept_ = on;
        host_->interceptChanged(on);
    }
    if (merger_) {
        std::vector<OutEvent> out;
        merger_->setIntercept(on, &out);
        merger_->setSwap(swap, &out);
        if (!out.empty()) host_->padEvents(out);
    }
    for (auto& m : mirrors_) {
        std::vector<OutEvent> out;
        m.second.core->setIntercept(on, &out);
        m.second.core->setSwap(swap, &out);
        if (!out.empty()) host_->mirrorEvents(m.first, out);
    }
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
    auto it = mirrors_.find(player);
    if (it == mirrors_.end()) return "";
    const NodeInfo& n = it->second.info;
    std::snprintf(ids, sizeof ids, "%04x:%04x", static_cast<unsigned>(n.vendor & 0xffff),
                  static_cast<unsigned>(n.product & 0xffff));
    return std::string(ids) + "::" + n.name;
}

void Router::runActions() {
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
        }
    }
    host_->deadline(chords_.nextDeadlineNs());
}

void Router::publishPlayers(bool clear) {
    for (int n = 1; n <= kMaxPublishedPlayers; ++n) {
        std::string v;
        if (!clear && n == Players::kBuiltIn && padReady_) {
            v = playerValue(padEventNode_, kVendor, kPadProduct, kPadName);
        }
        auto it = mirrors_.find(n);
        if (!clear && it != mirrors_.end()) {
            const NodeInfo& info = it->second.info;
            v = playerValue(it->second.eventNode, info.vendor, info.product, info.name);
        }
        const std::string key = std::string(kPlayerKeyPrefix) + std::to_string(n);
        if (host_->get(key) != v) host_->set(key, v);
    }
}

}  // namespace padd
