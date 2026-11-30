// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The daemon's hardware-free half (docs/linux/controls.md 4 to 6): what padd does with each pad, each
// key and each setting, with every device and the store behind RouterHost. main.cpp drives it from
// epoll, evdev, uinput, sysfs and its timers; the replay (core/Replay.h) drives the same object from a
// trace, so the goldens cover the wiring the device runs, not a copy of it.
//
// In: the built-in pad's merger made and its sources' events; an external pad mirrored, its events,
// its removal; a settings change (any watched key); time. Out, through the host: Thimsy Gamepad's,
// each mirror's and the tap's events; the store writes Nano's overlay and the session read (summons,
// the button map's device, the quit request, intercept cleared by the emergency hold, the players);
// the tap's summon records.
//
// Settings are read from the store on applySettings (as Control does on the device): intercept
// (sys.thimsy.padd.intercept is "1"), ABXY Swap, whether a game's stage runs, and the hotkey layer's
// settings (chordConfigFrom). Each applies to the merger, to every mirror and to the hotkey layer in
// that order; a change of intercept is told to the host first (the daemon stops every pad's rumble
// while the menu is shown, controls.md P-38).
//
// The hotkey layer's actions become store writes, with Android's keys so the overlay reads them
// unchanged (overlay.md 4.2, thimsy/padd_protocol.h): a summon writes sys.gammaos.nano.bmap_dev
// (summon 3: the pad's "vid:pid::name"), qs_summon and show_overlay, and sends the tap's summon
// record; a quit writes sys.thimsy.session.request=quit-game (until the stage's own close exists,
// controls.md 6.3); the emergency hold clears intercept (overlay.md 5.3). A hotkey is kept from the
// game and only reported (the router of overlay.md 5.2 is not built yet).
//
// sys.thimsy.padd.player.<N> (core/Players.h's playerValue) is written for every published player
// whose value changed: Thimsy Gamepad's once it is ready, each mirror's while it stands.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/Chords.h"
#include "core/Merger.h"
#include "core/Mirror.h"
#include "core/PadSpec.h"
#include "core/Players.h"

namespace padd {

// What the router asks of the daemon (or the replay).
class RouterHost {
 public:
    virtual ~RouterHost() = default;
    // Thimsy Gamepad's, Thimsy Keys' and the tap's events (each OutEvent's dev says which).
    virtual void padEvents(const std::vector<OutEvent>& evs) = 0;
    // A mirror's events: Dev::Pad for the mirror, Dev::Tap for the tap (from that player).
    virtual void mirrorEvents(int player, const std::vector<OutEvent>& evs) = 0;
    // The config store: a key's value, "" when unset; a write.
    virtual std::string get(const std::string& key) = 0;
    virtual void set(const std::string& key, const std::string& value) = 0;
    // A summon batch on the tap (TapServer::sendSummon).
    virtual void summonTap(int player, int which, int32_t seq) = 0;
    // What the hotkey layer did, for the log; player: the controller's player number.
    virtual void chord(const ChordAction& a, int player) {
        (void)a;
        (void)player;
    }
    // Intercept turned on or off.
    virtual void interceptChanged(bool on) { (void)on; }
    // The hotkey layer's next deadline (-1: none), after every call that may change it.
    virtual void deadline(int64_t atNs) { (void)atNs; }
};

class Router {
 public:
    Router(PadSpec spec, RouterHost* host);
    Router(const Router&) = delete;
    Router& operator=(const Router&) = delete;

    const PadSpec& spec() const { return spec_; }

    // ---- Thimsy Gamepad ----

    // Makes the pad's merger from the sources found (caps[i]: source i's, when found), with its face
    // tag and the hotkey layer's key hook. Returns its layout, which the pad's uinput setup needs.
    const Layout& attachPad(const std::vector<std::optional<SourceCaps>>& caps);
    // The pad's uinput device stands; eventNode: its /dev/input name ("" unknown). Applies the
    // settings and publishes the players.
    void padReady(const std::string& eventNode, int64_t nowNs);
    const Merger* merger() const { return merger_.get(); }
    // A source found after the pad was made (hotplug).
    void attachSource(int source, const SourceCaps& caps);
    void padEvent(const SourceEvent& e, int64_t nowNs);
    bool padNeedsSync(int source) const;
    void syncSource(int source, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                    int64_t nowNs);
    void dropSource(int source, int64_t nowNs);

    // ---- external pads ----

    // The lowest free player number, for a pad about to be mirrored (its mirror's phys needs it).
    int reservePlayer() { return players_.take(); }
    // A reserved number whose mirror could not be made.
    void releasePlayer(int player) { players_.give(player); }
    // The mirror's uinput device stands (eventNode: its /dev/input name, "" unknown): its core is
    // made (core/PadClass.h's faceTagForExternal, the key hook, ABXY Swap and intercept as the store
    // has them) and the players are published.
    void addMirror(int player, const NodeInfo& info, const SourceCaps& caps, const std::string& eventNode,
                   int64_t nowNs);
    void mirrorEvent(int player, const SourceEvent& e, int64_t nowNs);
    bool mirrorNeedsSync(int player) const;
    void syncMirror(int player, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                    int64_t nowNs);
    // The pad went away, or its node failed: what it held is let go on its mirror, the hotkey layer
    // forgets it, its number is free again and the players are published.
    void removeMirror(int player, int64_t nowNs);
    const Mirror* mirror(int player) const;
    bool hasMirror(int player) const { return mirrors_.count(player) > 0; }

    // ---- settings and time ----

    // Reads every setting from the store and applies it (any watched key changed).
    void applySettings(int64_t nowNs);
    // Moves time on: a hold that reached its time acts.
    void tick(int64_t nowNs);
    int64_t nextDeadlineNs() const { return chords_.nextDeadlineNs(); }
    bool intercept() const { return intercept_; }
    // Clears every published player key (padd stopping).
    void clearPlayers() { publishPlayers(true); }
    // Android's bmap_dev form of a player's pad: "vid:pid::name" (no descriptor on Linux); "" when
    // no pad has that number.
    std::string padIdentity(int player) const;

 private:
    struct MirrorRec {
        NodeInfo info;
        std::unique_ptr<Mirror> core;
        std::string eventNode;
    };

    KeyHook hookFor(int controller);
    bool storeSwap();
    bool storeIntercept();
    bool stickClicks() const;
    void runActions();
    void publishPlayers(bool clear = false);

    PadSpec spec_;
    RouterHost* host_;
    std::unique_ptr<Merger> merger_;
    bool padReady_ = false;
    std::string padEventNode_;
    std::map<int, MirrorRec> mirrors_;  // player -> its mirror
    Players players_;
    Chords chords_;
    std::vector<ChordAction> actions_;
    int64_t now_ = 0;  // the time of the call in progress, for the key hooks
    int32_t summonSeq_ = 0;
    bool intercept_ = false;
};

}  // namespace padd
