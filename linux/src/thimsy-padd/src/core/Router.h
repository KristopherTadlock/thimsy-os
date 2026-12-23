// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The daemon's hardware-free half (docs/linux/controls.md 4 to 6): what padd does with each pad, each
// key and each setting, with every device and the store behind RouterHost. main.cpp drives it from
// epoll, evdev, uinput, sysfs and its timers; the replay (core/Replay.h) drives the same object from a
// trace, so the goldens cover the wiring the device runs, not a copy of it.
//
// In: the built-in pad's merger made and its sources' events; an external pad grabbed, its events,
// its removal; a settings change (any watched key, Nano's reassignment requests among them); time.
// Out, through the host: Thimsy Gamepad's, each mirror's and the tap's events; which external pads
// get a mirror and which is merged into Thimsy Gamepad; the store writes Nano's overlay, its External
// Controllers sub-section and the session read (summons, the button map's device, the quit request,
// intercept cleared by the emergency hold, the players and the pads); the tap's summon records.
//
// External pads and Merge Controllers (controls.md 4.7 and 4.11; OA-76 Q1, OA-77): the rule gammapad
// follows on Android, nano/NanoPadMerge.h's PlayerPlan, decides each pad's place in every display mode.
// With Merge Controllers on (the default) one external controller is merged into Thimsy Gamepad, so
// the built-in controls and that pad are player 1 together; every other pad has its own mirror with
// its own number, 2 and up. With it off every external pad has its own mirror from 2. Numbers are
// assigned once: a pad takes the lowest free number when it comes (1 too while merge is on and no pad
// is merged) and keeps it until it goes; nobody is promoted or renumbered when another pad goes. The
// player moves a pad in Nano's External Controllers sub-section, which writes a request to
// sys.thimsy.padd.assign (thimsy/padd_protocol.h): padd applies it once by PlayerPlan::assign (a
// number another pad holds is swapped) and publishes every pad's place in sys.thimsy.padd.pads, by a
// handle never given twice while padd runs (handleOf), so a request for a pad that went is no one's.
// A pad changing place with a button held (its mirror to Thimsy Gamepad, or back, or to a new number)
// has it let go where it was and suppressed where it goes until it is released, unseen by the hotkey
// layer: the row pressed on that pad is one press. The merged pad feeds Thimsy Gamepad rather than a
// mirror tagged player 1, because games must see one player-1 pad: RetroArch reserves one device per
// port and an SDL single-player game reads one pad, Thimsy Gamepad never goes away (player 1 keeps
// its identity and mapping files, I13 and Q12), and gammapad merges into its one virtual pad the same
// way. Its buttons reach Thimsy Gamepad by position (core/Merger.h's mergedRoutes) and its face
// buttons carry the external tag; the hotkey layer reads it as the built-in controller, as Android
// reads gammapad's one device. Whether merge is on is read on every settings change:
// persist.gammaos.gamepad.merge_external (padmerge::mergeOn).
//
// Settings are read from the store on applySettings (as Control does on the device): ABXY Swap, the
// pad settings (core/Xform.h: transforms, remaps, combos, blacklist, the user calibration and whether
// Nano's calibration wizard is open), whether a game's stage runs, the hotkey layer's settings
// (chordConfigFrom), PWM Enable and Intensity (motorLevel), Merge Controllers, a new reassignment
// request, and for the hotkey router the running launch (sys.thimsy.stage.pid, else
// sys.thimsy.game.pid), its definition (sys.thimsy.game.definition) and whether the device sleeps
// (sys.thimsy.power.state). Each applies to the merger, to every mirror and to the hotkey layer in
// that order.
//
// Intercept is a lease (overlay.md section 8, guard 3; PADD-ROUTER, Q-5), not a store key: it is on
// while some tap connection holds a lease. A summon gives one to every connected tap client (the
// overlay) before the summon record goes out; a client asks for one ("intercept on") or gives its own
// back ("intercept off") on its connection, and a connection that closes gives its lease back at once.
// The last lease given back turns intercept off in the same call. sys.thimsy.padd.intercept is only a
// mirror padd writes ("1" or "0"); writing it changes nothing, and padd starts with intercept off
// whatever it says (the daemon writes "0" at start). A change of intercept is told to the host first
// (the daemon grabs the keyboards, whose events then go to the tap; rumble is left playing, as on
// nano-144, controls.md P-38), then every held output is let go and every axis
// centred in one batch on each device (Merger and Mirror), then the hotkey layer and the router hear
// it, then the mirror key is written.
//
// The hotkey layer's actions (overlay.md 4.2, 5.2 and 5.3, thimsy/padd_protocol.h): a summon gives the
// leases, writes sys.gammaos.nano.bmap_dev (summon 3: the pad's "vid:pid::name"), qs_summon and
// show_overlay with Android's names so the overlay reads them unchanged, and sends the tap's summon
// record. Whenever intercept turns on (a summon or a lease request) the router's held keys are let
// go. A hotkey (save_state, load_state, fast_forward, rewind), a quit (the 3 s holds, the Quit Game
// Button, the long Back) and the tap with no Nano menu
// over the game (the profile's "menu" action, overlay.md 4.5) go to the hotkey router
// (core/HotkeyRouter.h), whose keys reach the game on Thimsy Keys and whose exit and force_stop go to
// the stage's "close" and "close now" (RouterHost::stage), or, with no stage or no stage socket, to
// the session's quit-game. The emergency hold drops every lease and sends the stage "overlay-reset".
// PADD-CHORDS' actions stay: function + Select flips the global shader's switch
// (RouterHost::toggleShader); a Back let go on its own over a game is sent to the game then, a press
// and release on Thimsy Gamepad; the function button's state is written to sys.thimsy.padd.fn on each
// change, for the session's function + Volume, and its clean hold to sys.thimsy.padd.fn_hold, for
// thimsy-rescue's no-summon take-over (CU-W40-D13-4). Every runActions first moves the hotkey layer to the
// call's time (Chords::tick), so a state change no key brought (a game starting, the menu opening, a
// pad going) goes out with that call. The overlay's key requests ("key <code>" on its connection) are
// taps on Thimsy Keys, whether or not intercept is on (overlay.md 5.5).
//
// Start+Select LED (core/StartSelect.h; DECISIONS.md CU-RGB-LED-12): the key hooks' edges also go to
// the Start+Select tracker, read from persist.gammaos.startselectled on every settings change; after
// each call, while that setting is on, sys.thimsy.padd.startselect is written when its value changes
// ("1" Start and Select held together on one pad, "0" after). A "1" left by an earlier padd is
// cleared when the pad stands.
//
// Mouse Mode (core/MouseMode.h; DECISIONS.md CU-PADD-MOUSE-1 to 6): every batch for Thimsy Gamepad
// goes through it (emitPad). It is on while sys.gammaos.gamepad.mouse_active is on, Controller Bindings
// is on, a launch is in front (the stage's pid, else the game's) and the pad stands; the host makes Thimsy Virtual Mouse when it turns on
// and lets it go when it turns off. Select + R1 held 2 s on player 1's pad toggles the switch (with
// Controller Bindings on and a game in front); Controller Bindings going off, and padd starting with
// it on, write it "0", as gammapad does.
//
// Dock wake (core/DockWake.h; DECISIONS.md CU-W40-D7-4): while the session's sys.thimsy.dock.idle is "1"
// and a launch is in front (or at the home, unless Nano's own sleep loop reads the buttons), each
// pad's event is asked of the dock wake before the merger or a mirror sees it; a button asks the
// session's "wake" (sys.thimsy.session.request), at most once per 2 s, and the game (or Nano's
// menu) does not get it.
//
// sys.thimsy.padd.player.<N> (core/Players.h's playerValue) is written for every published player
// whose value changed: Thimsy Gamepad's once it is ready, each mirror's while it stands;
// sys.thimsy.padd.merged for the merged pad; and sys.thimsy.padd.pads, every pad's handle and player.
//
// Player LEDs and lightbars (controls.md 4.12; OA-76 Q7): whenever an external pad's player changes
// (it came, it was merged or unmerged, it was reassigned, Merge Controllers was turned), the host is
// asked to show the new number on the pad's own LEDs (RouterHost::lights; the daemon writes them with
// nano/NanoPadLights.h, as gammapad is to on Android). The merged pad shows 1, every other its own.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "NanoPadMerge.h"
#include "core/BrowserMode.h"
#include "core/ButtonActions.h"
#include "core/Chords.h"
#include "core/DockWake.h"
#include "core/HotkeyRouter.h"
#include "core/Merger.h"
#include "core/Mirror.h"
#include "core/MouseMode.h"
#include "core/PadSpec.h"
#include "core/Players.h"
#include "core/Rumble.h"
#include "core/StartSelect.h"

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
    // An external pad gets its own player: make its mirror, with this number in its phys
    // (core/PadClass.h's mirrorPhys). *eventNode: the mirror's /dev/input name ("" unknown). False when
    // it could not be made; the router then forgets the pad and asks abandonPad.
    virtual bool createMirror(int id, int player, std::string* eventNode) = 0;
    // Its mirror goes (UI_DEV_DESTROY): the pad left, or it is about to be merged. The pad's node
    // stays as it is (grabbed and hidden) unless it left.
    virtual void destroyMirror(int id, int player) = 0;
    // The pad now feeds Thimsy Gamepad (on), or no longer does (off).
    virtual void mergedChanged(int id, bool on) {
        (void)id;
        (void)on;
    }
    // The pad's state now (EVIOCGKEY, EVIOCGABS), which a new mirror or the merge starts from; false
    // when it cannot be read.
    virtual bool padState(int id, std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* abs) {
        (void)id;
        (void)keys;
        (void)abs;
        return false;
    }
    // A pad whose mirror could not be made, which the router has forgotten: let it go.
    virtual void abandonPad(int id) { (void)id; }
    // The pad's player changed (it came, merged, unmerged or was reassigned): show player on its LEDs
    // (1 while merged). Once per change, after the change's mirrors and merges and before the players
    // are published.
    virtual void lights(int id, int player) {
        (void)id;
        (void)player;
    }
    // What the hotkey layer did, for the log; player: the controller's player number.
    virtual void chord(const ChordAction& a, int player) {
        (void)a;
        (void)player;
    }
    // Intercept turned on or off (a lease given or the last one given back). Called before the
    // devices let go of what they hold.
    virtual void interceptChanged(bool on) { (void)on; }
    // One stage.sock verb for the launch's stage (core/HotkeyRouter.h: "close", "close now",
    // "ra <COMMAND>"; the emergency's "overlay-reset"). False when it could not be sent.
    virtual bool stage(const std::string& verb) {
        (void)verb;
        return false;
    }
    // What the hotkey router did, or why it did nothing, for the log.
    virtual void route(const std::string& what) { (void)what; }
    // The hotkey profiles for a launch that starts (core/HotkeyRouter.h's loadHotkeyProfiles from
    // hotkeyProfileDirs(safeMode)); false: none, so the built-in fallback serves.
    virtual bool hotkeyProfiles(bool safeMode, HotkeyProfiles* out) {
        (void)safeMode;
        (void)out;
        return false;
    }
    // Thimsy Virtual Mouse is made (on: before Mouse Mode's first event goes out) or goes (off: after
    // its buttons are let go). core/MouseMode.h.
    virtual void mouseDevice(bool on) { (void)on; }
    // The hotkey layer's next deadline (-1: none), after every call that may change it.
    virtual void deadline(int64_t atNs) { (void)atNs; }
    // Function + Select: flips the global shader's switch, keeping its type (core/Chords.h's
    // shaderToggled). Here at once, through get and set (the replay); the daemon does it off its
    // loop, since a persist write waits for the disk.
    virtual void toggleShader() {
        set(thimsy::padd::kShaderEnableKey, shaderToggled(get(thimsy::padd::kShaderEnableKey)));
    }
};

class Router {
 public:
    Router(PadSpec spec, RouterHost* host);
    Router(const Router&) = delete;
    Router& operator=(const Router&) = delete;

    const PadSpec& spec() const { return spec_; }

    // ---- Thimsy Gamepad ----

    // Makes the pad's merger from the sources found (caps[i]: source i's, when found), with its face
    // tag, the hotkey layer's key hook and room for a merged pad (core/Merger.h). Returns its layout,
    // which the pad's uinput setup needs.
    const Layout& attachPad(const std::vector<std::optional<SourceCaps>>& caps);
    // The pad's uinput device stands; eventNode: its /dev/input name ("" unknown). Applies the
    // settings, merges the pad Merge Controllers merged before the pad stood, and publishes the players.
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

    // A pad the host has grabbed (id: its handle, 0 or more). Merge Controllers places it: its own
    // player (the host makes its mirror: createMirror; the mirror's core takes the face tag
    // core/PadClass.h's faceTagForExternal gives, its code family (padCodesOf) for its swap, its tag
    // and the hotkey layer, the key hook, ABXY Swap and intercept as the store has them), or merged
    // into Thimsy Gamepad by position. The players are published.
    void padArrived(int id, const NodeInfo& info, const SourceCaps& caps, int64_t nowNs);
    // One of its events, to its mirror or to Thimsy Gamepad.
    void externalEvent(int id, const SourceEvent& e, int64_t nowNs);
    bool externalNeedsSync(int id) const;
    void syncExternal(int id, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                      int64_t nowNs);
    // The pad went away, or its node failed: what it held is let go (on its mirror, or on Thimsy
    // Gamepad), the hotkey layer forgets its mirror's controller, its number is free again (nobody
    // else moves), and the players are published.
    void padLeft(int id, int64_t nowNs);
    // A pad's player: 1 while merged, its own number while mirrored, 0 for an unknown id.
    int playerOf(int id) const { return plan_.playerOf(id); }
    // The pad's handle, its id in sys.thimsy.padd.pads and in Nano's requests: given when it arrives
    // and never given again while this padd runs, so a request for a pad that went (its host id
    // reused by a pad that came after it) or one an earlier padd listed names no pad and changes
    // nothing. -1 for an unknown id.
    int handleOf(int id) const;
    bool isMerged(int id) const;
    std::optional<int> mergedPad() const { return plan_.merged(); }
    const Mirror* mirror(int player) const;
    bool hasMirror(int player) const { return mirror(player) != nullptr; }

    // ---- Merge Controllers and the External Controllers sub-section ----

    // Before any pad is placed: Merge Controllers as the store has it, so a pad present at start goes
    // straight to its place; a reassignment request already in the store is an earlier padd's, never
    // acted on; and the handles start from the time (handleOf), so this padd's are not an earlier
    // one's (from 0 when nowNs is 0, as in a replay).
    void begin(int64_t nowNs);
    bool merging() const { return plan_.merge(); }
    // Gives pad `id` (the host's id, not its handle) the number `player` (PlayerPlan::assign: a
    // number another pad holds is swapped), as a request in sys.thimsy.padd.assign asks for the
    // pad's handle; the players are published. False when the rule refuses it (an unknown pad, a
    // number out of range, 1 with merge off, the number it has).
    bool assign(int id, int player, int64_t nowNs);

    // ---- rumble ----

    // Where a game's rumble on Thimsy Gamepad goes (nano/NanoRumbleRoute.h, gammapad's rule): the
    // Vibration Device if it names the merged pad, or another device found by name (found: the host
    // knows it; Direct, with its name); otherwise the pad of player 1 pressed last: the built-in pad
    // means the device's motor, the merged pad its own rumble, or nothing when it has none.
    struct RumbleTarget {
        enum class Kind { BuiltIn, Merged, Direct, None };
        Kind kind = Kind::BuiltIn;
        int id = -1;       // Merged: the pad
        std::string name;  // Direct: the Vibration Device's name
        // The built-in motor's path, which PWM Enable and Intensity act on (core/Rumble.h's
        // motorCommand): the motor itself, or the device the Vibration Device names (gammapad's direct
        // path); not a merged pad's own rumble.
        bool motor() const { return kind == Kind::BuiltIn || kind == Kind::Direct; }
    };
    RumbleTarget rumbleTarget(const std::function<bool(const std::string&)>& found) const;
    // PWM Enable and PWM Intensity as the last applySettings read them.
    const MotorLevel& motorLevel() const { return motor_; }

    // ---- the intercept lease and the tap's requests (overlay.md 4.2, section 8 guard 3) ----

    // A tap client connected (client: the host's handle for its connection). It holds no lease yet.
    void tapConnected(int client, int64_t nowNs);
    // Its connection closed: its lease, if it held one, is given back at once.
    void tapGone(int client, int64_t nowNs);
    // One request on a client's connection: thimsy/padd_protocol.h's kTapLeaseOn, kTapLeaseOff,
    // kTapKeyRequest followed by a key code (a tap on Thimsy Keys; core/HotkeyRouter.h's routerKeys),
    // or kTapActionRequest followed by "menu" (the game's profile menu action, run once the game can
    // take keys: HotkeyRouter::runAfterThaw). A trailing newline is ignored. False for anything else,
    // a key Thimsy Keys lacks, or another action's name.
    bool tapRequest(int client, const std::string& text, int64_t nowNs);
    bool leased(int client) const { return leases_.count(client) > 0; }
    size_t leases() const { return leases_.size(); }
    const HotkeyRouter& hotkeys() const { return hot_; }

    // ---- settings and time ----

    // ---- the touchscreen (core/TouchTap.h) ----

    // A two-finger tap ended on the touchscreen: over a game, with the menu not shown and able to
    // reach the game, and persist.gammaos.nano.two_finger_quickmenu on, the Quick Menu opens as the
    // function button opens it (a summon 1 from the built-in controller). True when it did.
    bool twoFingerTap(int64_t nowNs);
    // The switch as the last applySettings read it: the host watches the touchscreens only while on.
    bool twoFingerTapOn() const { return chords_.config().twoFingerTap; }

    // Reads every setting from the store and applies it (any watched key changed).
    void applySettings(int64_t nowNs);
    // Moves time on: a hold that reached its time acts, a tap's key is let go, a sequence goes on.
    void tick(int64_t nowNs);
    int64_t nextDeadlineNs() const;
    bool intercept() const { return intercept_; }
    const MouseMode& mouse() const { return mouse_; }
    const BrowserMode& browser() const { return browser_; }
    // The daemon reads the low-memory rule once at start (CU-BROWSER).
    void setBrowserLowMemory(bool low) { browserLowMemory_ = low; browser_.setLowMemory(low); }
    // Clears every published player key (padd stopping).
    void clearPlayers() { publishPlayers(true); }
    // Android's bmap_dev form of a player's pad: "vid:pid::name" (no descriptor on Linux); "" when
    // no pad has that number.
    std::string padIdentity(int player) const;

 private:
    using Change = android::padmerge::PlayerPlan::Change;
    struct PadRec {
        NodeInfo info;
        SourceCaps caps;
        int player = 0;       // its own number while mirrored
        bool merged = false;  // fed into Thimsy Gamepad
        std::unique_ptr<Mirror> core;
        std::string eventNode;
        int lit = 0;  // the player its LEDs were last asked to show (0: none yet)
    };
    // lastPressed_ for the built-in pad (an external pad's id is 0 or more).
    static constexpr int kBuiltInPress = -2;

    KeyHook hookFor(int controller);
    // Thimsy Gamepad's events, through Mouse Mode (core/MouseMode.h), to the host.
    void emitPad(std::vector<OutEvent> evs);
    // Select + R1 may toggle Mouse Mode: Controller Bindings on, a game in front that is not the browser.
    bool mouseComboAllowed() const;
    // Mouse Mode follows its switch, Controller Bindings, the game and the pad; the combo's toggle.
    void updateMouse();
    // Browser Mode follows the browser in front, Controller Bindings and the intercept lease;
    // Mouse Mode is off while it runs (CU-BROWSER).
    void updateBrowser();
    // Thimsy Gamepad's keys that left with their device (a built-in source, the merged pad): every reader of
    // the built-in controller's keys forgets them, as none was let go.
    void builtInKeysGone(const std::set<uint16_t>& gone);
    bool storeSwap();
    bool stickClicks() const;
    void runActions();
    // The trigger chord (core/Chords.h's triggerChord) to the Merger and every Mirror, on a
    // change only. Called after the batch that changed it has been emitted (runActions,
    // setIntercept), never from inside a device's flush: the hook runs there, and a device
    // flushed again from inside it would show a key the hook is about to withhold. A trigger
    // pulled in the same batch as the function button reaches the hook as a chord press
    // (Chords takes function presses first) and is kept, and a device holds a trigger axis at
    // rest while the hook keeps its L2/R2 key (Mirror::desired, Merger::gateApply), and the
    // chord, once on, claims that trigger (TriggerGate::claim, in setTriggerChord). So the game
    // never reads that pull, as on Android, where xpad reports the buttons before the axes in
    // each packet and gammapad gates each event in order, the chord already on at the axis.
    void propagateTriggerChord();
    // Back held 3 s: backhold::plan's steps (the overlay up, go_home sent, the game quit), and the
    // watch on its answer: kCheckMs later, unanswered, the request once more, then the recovery.
    void goHome(bool quitSent);
    void sendGoHome();
    void checkGoHome();
    // Intercept on or off (the leases decide): the host first, then every device lets go in one
    // batch, the hotkey layer and the router hear it, then the mirror key.
    void setIntercept(bool on);
    // The hotkey router follows the launch, its definition, the stage and sleep (applySettings).
    void followGame();
    // Keep Running (parity item 19): a parked launch is back (its stage's pid again): every device
    // lets go of what it holds into the game, as after a sleep's thaw (Merger::releaseHeld).
    void releaseIntoGame();
    // The router's output to the host: keys on Thimsy Keys, stage verbs (quit-game when no stage
    // takes a close), the session's quit-game, notes.
    void flushHotkeys();
    // The button actions that fired (and came due), carried out: taps, store writes, notes.
    void runButtonActions();
    // A button action's tap of a gamepad button (ActionStep::Kind::PadTap) on the controller's own
    // pad: down at once, up HotkeyRouter::kTapNs later, as a key's tap on Thimsy Keys is. A press
    // and its release in one batch is one a game that reads the pad's state once a frame never sees.
    // releasePadTaps lets go the taps that came due (all: every one; controller: only that one's):
    // every one before the menu takes the pad, a mirror's before it goes.
    // A tap's release (tapUp) is not sent while the player holds that button themselves
    // (playerHolds: the controller's merger or mirror shows it down): the device has one state per
    // key, so the release would let the held button go for the game. The button then goes up when
    // the player lets go.
    void emitTo(int controller, const std::vector<OutEvent>& evs);
    bool playerHolds(int controller, uint16_t code) const;
    void tapUp(int controller, uint16_t code);
    void padTap(int controller, uint16_t code);
    void releasePadTaps(bool all, int controller = -1);
    // A Launch App action (CU-W40-D5-9).
    void openApp(const std::string& definition);
    void publishPlayers(bool clear = false);
    // Asks the host to light every pad whose player is not the one its LEDs show.
    void showPlayers();
    void applyMerge();
    // A new request in sys.thimsy.padd.assign (thimsy/padd_protocol.h's parseAssign), acted on once;
    // its id is a handle, and one no connected pad has changes nothing.
    void applyAssign();
    // The pad is gone from pads_ and its handle with it (never given again).
    void forget(int id);
    // PlayerPlan::assign's changes applied; false when the rule refused.
    bool reassign(int id, int player);
    void applyChanges(const std::vector<Change>& changes);
    void startMirror(int id, int player);
    void stopMirror(int id);
    void startMerge(int id);
    void attachMergedNow(int id);
    void stopMerge(int id);
    const PadRec* mirrorRec(int player) const;

    PadSpec spec_;
    RouterHost* host_;
    std::unique_ptr<Merger> merger_;
    std::set<uint16_t> builtInKeys_;  // the keys of the device's own pad (no merge room)
    bool padReady_ = false;
    std::string padEventNode_;
    std::map<int, PadRec> pads_;  // id -> an external pad
    android::padmerge::PlayerPlan plan_;
    std::string lastAssign_;  // sys.thimsy.padd.assign's value last read
    // Handles (handleOf): id -> handle and handle -> id, for the connected pads. The next one counts
    // up from begin's start and wraps at kHandleSpan, skipping any still held, so the pads key stays
    // short (8 pads of "999999:8" fit thimsy/padd_protocol.h's kValueMax).
    static constexpr int kHandleSpan = 1000000;
    std::map<int, int> handles_;
    std::map<int, int> handleIds_;
    int nextHandle_ = 0;
    int lastPressed_ = -1;  // player 1's pad pressed last (rumble): kBuiltInPress, a pad id, -1 none
    Chords chords_;
    bool triggerChord_ = false;  // the last triggerChord() told to the devices
    StartSelect startSelect_;  // Start+Select LED's chord (CU-RGB-LED-12)
    DockWake dockWake_;        // a button wakes a docked, sleeping device (CU-W40-D7-4)
    MouseMode mouse_;          // the pad as a pointer (PADD-MOUSE)
    BrowserMode browser_;      // the pad drives the browser (CU-BROWSER)
    bool browserInFront_ = false;  // sys.thimsy.game.browser as last read
    bool browserLowMemory_ = false;  // MemTotal at/below the cutoff: no tab outputs
    bool mouseWanted_ = false; // sys.gammaos.gamepad.mouse_active as last read or written
    bool bindings_ = true;     // Controller Bindings as last read (its turning off writes the switch "0")
    // Asks dockWake_ about one event: true when the event goes no further. pad: dockPad's key.
    bool dockWakeTakes(int pad, const SourceEvent& e);
    static int dockPadBuiltIn(int source) { return -1 - source; }
    std::vector<ChordAction> actions_;
    // Custom Button Actions (core/ButtonActions.h; CU-W40-D5-1) and what fired in the call in progress,
    // by controller.
    ButtonActions buttons_;
    std::vector<std::pair<int, ButtonActions::Fired>> fired_;
    int64_t now_ = 0;  // the time of the call in progress, for the key hooks
    int32_t summonSeq_ = 0;
    bool intercept_ = false;
    MotorLevel motor_;
    // The tap's clients, and those holding an intercept lease (overlay.md section 8, guard 3).
    std::set<int> tapClients_;
    std::set<int> leases_;
    // The hotkey router (overlay.md 5.2) and what it gave in the call in progress.
    HotkeyRouter hot_;
    std::vector<HotkeyOut> hotOut_;
    bool asleep_ = false;  // sys.thimsy.power.state is "sleeping"
    // The game pid the hotkey profiles were last read for under this launch ("" before its game has a
    // pid): a switch (parity item 4) starts a new game under the same stage, read once when its pid appears.
    std::string profilesGame_;
    // Keep Running: the launches that went away while the image keeps apps (maybe parked), newest
    // last, at most kGoneLaunchesKept; one that comes back was resumed.
    static constexpr size_t kGoneLaunchesKept = 16;
    std::vector<std::string> goneLaunches_;
    // Back held 3 s: the last go_home number sent, when its answer is checked (-1: none due), and how
    // many checks found none.
    long long goHomeSeq_ = 0;
    int64_t goHomeCheckAt_ = -1;
    int goHomeFails_ = 0;
    // The gamepad buttons button actions hold down, and when each is let go (padTap).
    struct PadTap {
        int controller;
        uint16_t code;
        int64_t upAt;
    };
    std::vector<PadTap> padTaps_;
};

}  // namespace padd
