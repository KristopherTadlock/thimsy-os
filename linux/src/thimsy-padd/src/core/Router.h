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
// Out, through the host: Thimsy Gamepad's, each other player's and the tap's events; which players' devices
// stand and which player every external pad is; the store writes Nano's overlay, its External Controllers
// sub-section and the session read (summons, the button map's device, the quit request, intercept cleared by
// the emergency hold, the players and the pads); the slots file; the tap's summon records.
//
// Player slots (controls.md 4.2 to 4.13; DECISIONS.md OA-85; player_slots_plan.md 5, 7 and 19): which player
// each controller is comes from the planner Nano and gammapad use, nano/NanoPadMerge.h's PlayerPlan. The
// built-in controls are always player 1. With Merge Controllers on (the default) the first external
// controller is player 1 too; every other takes the lowest free number and keeps it, nobody is renumbered
// when one comes or goes, the 17th waits (grabbed and silent), and a number set by hand may be shared.
//
// A player is a device: "Thimsy Gamepad" is player 1, "Thimsy Player N" the others, all with one identity
// and one set of buttons and axes (core/Merger.h), whatever pads are behind them, so an emulator is bound to
// each once, by name. Every pad of a player is a member of that player's Merger: a button is down while any
// of them holds it. A controller is what the planner numbers: a pad's nodes with one controller key
// (core/PadSlots.h's placeNode) are one member, and two pads behind one USB receiver are two.
//
//   - A pad changing player, joining or leaving with a button held has it let go where it was and suppressed
//     where it goes until it is released, unseen by the hotkey layer, so no press is stuck and none counts
//     twice. A change of plan is applied as a whole (reconcile): pads let go first, then the devices that are
//     missing are made, the pads join, and only then a device nobody needs goes, so no node vanishes and comes
//     back.
//   - A player's device stays while a game runs (core/PadSlots.h's SlotLifecycle): one whose last pad dropped
//     out is idle until the session ends, and an app that needs its players there from the start (Joey64) has
//     standby devices. The session is Nano's (sys.gammaos.gamepad.session), else the launch in front's
//     package. An app that is parked keeps its players' devices while another is played. The launch gone, the
//     session ends kSessionEndNs later, so a switch of launch or a park does not take a device away and bring
//     it back.
//   - Players 2 to 16 play games only (decideGate): while Nano's menu has the pad, with no launch in front, or
//     over the number of players the app takes (players.txt), their devices are silent, what they held let go.
//     They never reach the tap, the hotkey layer, Back's hold, Mouse Mode, Browser Mode, Custom Button
//     Actions or Start+Select; they get no ABXY Swap and no combos, and never send a key only player 1 may
//     (playerOneOnlyKey). The other pad settings (core/Xform.h) apply to every player.
//
// Nano's External Controllers sub-section (thimsy/padd_protocol.h): assign, identify, vibrate and their
// answers; the slots file and sys.thimsy.padd.slots_gen after every change; sys.thimsy.padd.pads and merged as
// before. The file also carries the numbers over a restart of padd: of the same boot and the same Merge
// setting, every controller found in the first scan (begin's scanning, settled) gets its number and its id
// back, and one that left keeps its remembered number.
//
// Settings are read from the store on applySettings (as Control does on the device): ABXY Swap, the
// pad settings (core/Xform.h: transforms, remaps, combos, blacklist, the user calibration and whether
// Nano's calibration wizard is open), whether a game's stage runs, the hotkey layer's settings
// (chordConfigFrom), PWM Enable and Intensity (motorLevel), Merge Controllers, a new reassignment
// request, and for the hotkey router the running launch (sys.thimsy.stage.pid, else
// sys.thimsy.game.pid), its definition (sys.thimsy.game.definition) and whether the device sleeps
// (sys.thimsy.power.state).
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
// centred in one batch on each device (Merger), then the hotkey layer and the router hear
// it, then the mirror key is written.
//
// The hotkey layer's actions (overlay.md 4.2, 5.2 and 5.3, thimsy/padd_protocol.h): a summon gives the
// leases, writes sys.gammaos.nano.bmap_dev (summon 3: the pad, padIdentity), qs_summon and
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
// it on, write it "0", as gammapad does. Each change over a game or app is said in a banner the session
// writes (for kMouseSaidKey), after the menu it was made in has closed: Nano draws none over its menus.
//
// D-pad Acts As (nano/NanoDpadAxis.h; DECISIONS.md CU-DPAD-AXIS): on a device that lacks a stick the built-in
// d-pad can be one to games. The mode is this Router's: its hotkeys and Nano's row (sys.gammaos.gamepad.dpad_axis)
// choose it, a value the device has not is put right in the store, and with Reset D-pad After Each Game on it goes back to the
// d-pad whenever the launch changes (a start, an end, a park) or the game in it goes (a switch, a
// crash). Off, it is kept over all of them and over a restart. It is in force only over a game or app, not over
// the browser nor in Mouse Mode, which have the d-pad themselves. A choice is said once the menu it was made in
// has closed and the game runs (kDpadAxisSaidKey); a reset is not said. A launch that Keep Running parked has its mode
// back as it is resumed. As an emulator's own menu is opened through padd or by L1 + R1 + Start + Select, a mode in
// which it could not be worked goes back to the d-pad, and that is said (dpadaxis::blocksMenus).
//
// Dock wake (core/DockWake.h; DECISIONS.md CU-W40-D7-4): while the session's sys.thimsy.dock.idle is "1"
// and a launch is in front (or at the home, unless Nano's own sleep loop reads the buttons), each
// pad's event is asked of the dock wake before a merger sees it; a button asks the
// session's "wake" (askSession), at most once per 2 s, and the game (or Nano's
// menu) does not get it.
//
// sys.thimsy.padd.player.<N> (core/Players.h's playerValue) is written for every player whose device came or
// went; sys.thimsy.padd.merged for the merged pad; and sys.thimsy.padd.pads, every pad's id and player.
//
// Player LEDs and lightbars (controls.md 4.12; OA-76 Q7): whenever an external pad's player changes
// (it came, it was reassigned, Merge Controllers was turned), the host is asked to show the new number on
// the pad's own LEDs (RouterHost::lights; the daemon writes them with nano/NanoPadLights.h, as gammapad
// does on Android). A waiting pad's are left as they are.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/BrowserMode.h"
#include "core/ButtonActions.h"
#include "core/Chords.h"
#include "core/DockWake.h"
#include "core/HotkeyRouter.h"
#include "core/Merger.h"
#include "core/MouseMode.h"
#include "core/PadClass.h"
#include "NanoPadMerge.h"
#include "core/PadSlots.h"
#include "core/PadSpec.h"
#include "core/Players.h"
#include "core/PressWatch.h"
#include "core/Rumble.h"
#include "core/StartSelect.h"

namespace padd {

// What the router asks of the daemon (or the replay).
class RouterHost {
 public:
    virtual ~RouterHost() = default;
    // Thimsy Gamepad's, Thimsy Keys' and the tap's events (each OutEvent's dev says which).
    virtual void padEvents(const std::vector<OutEvent>& evs) = 0;
    // Another player's events, for its device (Dev::Pad only: players 2 to 16 never reach the tap).
    virtual void playerEvents(int player, const std::vector<OutEvent>& evs) = 0;
    // The config store: a key's value, "" when unset; a write.
    virtual std::string get(const std::string& key) = 0;
    virtual void set(const std::string& key, const std::string& value) = 0;
    // A summon batch on the tap (TapServer::sendSummon).
    virtual void summonTap(int player, int which, int32_t seq) = 0;
    // Player N's (2 to 16) device is made, "Thimsy Player N", with this layout (core/PadClass.h's playerPhys).
    // *eventNode: its /dev/input name ("" unknown). False when it could not be made: its pads keep their
    // number, silent, and the router asks again at the next change of a pad or a setting.
    virtual bool createPlayer(int player, const Layout& layout, std::string* eventNode) = 0;
    // It goes (UI_DEV_DESTROY): everything it held was let go first.
    virtual void destroyPlayer(int player) = 0;
    // External pad `id` now feeds player `player`'s device (0: none, it waits). Called once per change,
    // after what it held on its old player's device was let go: the force feedback a game had it play is the
    // old player's and ends here.
    virtual void padMoved(int id, int player) {
        (void)id;
        (void)player;
    }
    // Whether an external pad's node still answers (EVIOCGVERSION): one that is re-enumerating leaves a dead
    // node for a moment, whose place its new one takes.
    virtual bool padConnected(int id) {
        (void)id;
        return true;
    }
    // Buzz this pad for the sub-section's Vibrate (core/PadSlots.h's kVibrateMagnitude for kVibrateLengthMs).
    // False when it would not.
    virtual bool buzz(int id) {
        (void)id;
        return false;
    }
    // The slots file (thimsy/padd_protocol.h's kSlotsFile) as an earlier padd left it ("" none, or not to be
    // trusted), and a new one written whole; false when it was not.
    virtual std::string savedSlots() { return ""; }
    virtual bool saveSlots(const std::string& text) {
        (void)text;
        return false;
    }
    // This boot's id (/proc/sys/kernel/random/boot_id): a slots file of another boot is not read.
    virtual std::string bootId() { return ""; }
    // players.txt's text (kPlayersFile), read once at begin.
    virtual std::string playersTable() { return ""; }
    // The pad's state now (EVIOCGKEY, EVIOCGABS), which it joins a player's device with; false when it cannot
    // be read.
    virtual bool padState(int id, std::set<uint16_t>* keys, std::map<uint16_t, int32_t>* abs) {
        (void)id;
        (void)keys;
        (void)abs;
        return false;
    }
    // The pad's player changed (it came, was reassigned, Merge Controllers was turned): show player on its
    // LEDs. Once per change, after the pads moved and before the players are published.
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
    // tag, the hotkey layer's key hook and room for external pads (core/Merger.h). Returns its layout, which
    // the pad's uinput setup needs and every other player's device takes.
    const Layout& attachPad(const std::vector<std::optional<SourceCaps>>& caps);
    // The pad's uinput device stands; eventNode: its /dev/input name ("" unknown). Applies the settings, makes
    // the other players' devices and joins the pads that came before it (Thimsy Gamepad is always the first
    // device made), and publishes the players.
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

    // A pad the host has grabbed (id: the host's own number for the node, 0 or more). It joins the controller
    // it is a node of, or is a new one, and the plan places it. Before settled (begin's scanning) it only
    // waits for the rest of the first scan.
    void padArrived(int id, const NodeInfo& info, const SourceCaps& caps, int64_t nowNs);
    // One of its events, to its player's device; nothing while it waits.
    void externalEvent(int id, const SourceEvent& e, int64_t nowNs);
    bool externalNeedsSync(int id) const;
    void syncExternal(int id, const std::set<uint16_t>& keys, const std::map<uint16_t, int32_t>& abs,
                      int64_t nowNs);
    // The pad went away, or its node failed: what it held is let go on its player's device; with the
    // controller's last node its number is free and remembered (nobody else moves; a waiting controller takes
    // it), and the players are published.
    void padLeft(int id, int64_t nowNs);
    // A pad's player: 1 to 16, 0 while it waits and for an unknown id.
    int playerOf(int id) const;
    // The controller's id in the slots file, sys.thimsy.padd.pads and Nano's commands; -1 for an unknown id.
    // Given when it arrives and never to another while this padd runs, so a command for one that went names
    // nobody. The built-in controls are kBuiltInMember.
    int handleOf(int id) const;
    static constexpr int kBuiltInMember = 1;
    std::optional<int> mergedPad() const;
    // Player N's (2 to 16) device; null when it does not stand.
    const Merger* player(int n) const { return n >= 2 && n <= kMaxPlayers ? players_[n].core.get() : nullptr; }
    // Whether players past the first may play now, and how many the app takes (core/PadSlots.h).
    const android::padslots::GateDecision& gate() const { return gate_; }
    // Whether a player's device stands: for the session, or (idle) for a parked app that has it open.
    android::padslots::SlotLife life(int player) const;
    const std::string& session() const { return lifecycle_.session(); }

    // ---- Merge Controllers and the External Controllers sub-section ----

    // Before any pad is placed: Merge Controllers as the store has it; players.txt; the slots file of an
    // earlier padd in this boot; an assign, vibrate or session command already in the store is an earlier
    // one's, never acted on, but identify's state and a runner's session stand. The ids start from the time
    // (from 2 when nowNs is 0, as in a replay) and above the file's. scanning: the first scan follows, and
    // its pads are placed together by settled, so what the file knew gets its number back first and the rest
    // come in boot order.
    void begin(int64_t nowNs, bool scanning = false);
    void settled(int64_t nowNs);
    // Pads that turn up together (one scan's) are placed together too: gather, their padArrived, settled.
    void gather() { settling_ = true; }
    // Whether begin found this boot's slots file: padd was here before, and no pad is still on its way.
    bool restoring() const { return restoredBoot_; }
    bool merging() const { return plan_.merge(); }
    // Gives pad `id` (the host's number, not its handle) the player `player`, 0 for Automatic, as a request in
    // sys.thimsy.padd.assign does for the handle; the players are published. False when nothing changed.
    bool assign(int id, int player, int64_t nowNs);
    bool identifying() const { return identifyActive_; }

    // ---- rumble ----

    // Where a game's rumble on Thimsy Gamepad goes (nano/NanoRumbleRoute.h, gammapad's rule): the
    // Vibration Device if it names one of player 1's pads, or another device found by name (found: the host
    // knows it; Direct, with its name); otherwise the pad of player 1 pressed last: the built-in pad
    // means the device's motor, an external one its own rumble, or nothing when it has none.
    struct RumbleTarget {
        enum class Kind { BuiltIn, Pad, Direct, None };
        Kind kind = Kind::BuiltIn;
        int id = -1;       // Pad: the external pad
        std::string name;  // Direct: the Vibration Device's name
        // The built-in motor's path, which PWM Enable and Intensity act on (core/Rumble.h's
        // motorCommand): the motor itself, or the device the Vibration Device names (gammapad's direct
        // path); not an external pad's own rumble.
        bool motor() const { return kind == Kind::BuiltIn || kind == Kind::Direct; }
    };
    RumbleTarget rumbleTarget(const std::function<bool(const std::string&)>& found) const;
    // Where a game's rumble on another player's device goes: every one of that player's pads with a motor,
    // never the handheld's own.
    std::vector<int> rumblePads(int player) const;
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
    // Android's bmap_dev form of player 1's device: "vid:pid:<pad>:name". A padd device has no descriptor; in
    // its place stands which of player 1's pads pressed, in the slots file's words: "ext" (an external one) or
    // "builtin" (bmap::takePaddTag reads it).
    static std::string padIdentity(bool external);

 private:
    static constexpr int kMaxPlayers = android::padslots::kMaxPlayers;
    // How long after its launch went a session of an app Nano did not announce ends: long enough for the
    // session's park, resume and switch, which take the launch's keys away for a moment.
    static constexpr int64_t kSessionEndNs = 5000 * 1000000LL;
    // One external node.
    struct PadRec {
        NodeInfo info;
        SourceCaps caps;
        int member = 0;    // the controller it belongs to
        int player = -1;   // the player it feeds; 0 while it waits, -1 before it was placed
        int source = -1;   // its place in that player's Merger; -1 when it is in none (the device is not there)
        PressWatch press;
        bool heard = false;  // it has reported a key or an axis (attachPadTo)
        int lit = 0;         // the player its LEDs were last asked to show (0: none yet)
    };
    // One controller: a member of the plan, with its nodes.
    struct MemberRec {
        std::string key, baseKey;  // core/PadSlots.h's placeNode
        bool planned = false;
        std::set<int> nodes;       // pads_ ids
        int64_t vibratedMs = 0;    // its last Vibrate
    };
    // Another player's device.
    struct PlayerRec {
        std::unique_ptr<Merger> core;
        std::string eventNode;
        bool failed = false;  // it could not be made (logged once)
    };
    // lastPressed_ for the built-in pad (an external pad's id is 0 or more).
    static constexpr int kBuiltInPress = -2;

    KeyHook builtInHook();
    // Thimsy Gamepad's events, through Mouse Mode (core/MouseMode.h), to the host.
    void emitPad(std::vector<OutEvent> evs);
    // Select + R1 may toggle Mouse Mode: Controller Bindings on, a game in front that is not the browser.
    bool mouseComboAllowed() const;
    // Mouse Mode follows its switch, Controller Bindings, the game and the pad; the combo's toggle.
    void updateMouse();
    // facesByPrint for the launch in front (core/PadClass.h), given to the merger.
    void setPrinted(bool mouseMode, std::vector<OutEvent>* out) {
        merger_->setPrinted(!hot_.launch().empty() && facesByPrint(spec_, gameKind_, mouseMode),
                            mouseMode || !xyCrossed(gameDefinition_), out);
    }
    // ---- D-pad Acts As ----
    // The store's mode and the reset (applySettings), after followGame, which resets.
    void followDpadAxis();
    // The player's choice. A mode the device has not does nothing.
    void chooseDpadAxis(android::dpadaxis::Mode mode);
    void resetDpadAxis();       // a game or app ended
    void startDpadAxis();       // one starts: its published default, else as a reset
    // The emulator's own menu is about to open: a mode it can't be worked in ends, and that is said.
    void dpadForMenu();
    // The store as the mode is: the mode in use, and the kept one with the reset off (dpadaxis::keptAfter).
    // choice: the player's, by a hotkey, the row or a menu that needs the d-pad.
    void storeDpadAxis(bool choice = false);
    // The mode in force now, to the merger and the hotkey layer.
    void orientDpad(bool mouseMode, std::vector<OutEvent>* out);
    void tellDpadAxis();

    void tellMouse();   // its banner, when what the user last heard no longer holds
    // Browser Mode follows the browser in front, Controller Bindings and the intercept lease;
    // Mouse Mode is off while it runs (CU-BROWSER).
    void updateBrowser();
    // One of player 1's pads made evs, before Browser Mode gets them: its layout follows the pad in hand
    // (BrowserMode::use), and the first use of one for a device that lacks a stick asks for the hint.
    void usedInBrowser(bool external, const std::vector<OutEvent>& evs);
    // Who has player 1's pad: the game, Browser Mode or Mouse Mode.
    enum class PadMode { Game, Browser, Mouse };
    PadMode padMode() const;
    // Player 1's pad settings. In Browser Mode on a device that lacks a stick (the RG ARC has none) D-Pad to
    // Analog waits, as the d-pad has work of its own there, and Analog to D-Pad where the left stick is the pointer.
    // In Mouse Mode Global
    // Sensitivity, Analog to D-Pad, D-Pad to Analog and Axis to Button wait on every device, as on Android: it
    // has speeds of its own, and wants the sticks and the d-pad as they are.
    android::padxform::Config builtInXform(PadMode mode) const;
    // The same given to the merger as a mode turns on or off. Called while the mode is active, which takes
    // what changes, so a d-pad held across it is the mode's d-pad and the game's stick.
    void modeXform(PadMode mode);
    // The same as Mouse Mode turns off, just before it does: what the settings change is noted as held, by both
    // modes, and presses nothing. A stick that Axis to Button makes a button again would click, or go Back.
    void settleXform(PadMode mode);
    // Thimsy Gamepad's keys that left with their device (a built-in source, the merged pad): every reader of
    // the built-in controller's keys forgets them, as none was let go.
    void builtInKeysGone(const std::set<uint16_t>& gone);
    bool storeSwap();
    bool stickClicks() const;
    void runActions();
    // The trigger chord (core/Chords.h's triggerChord) to player 1's Merger, on a
    // change only. Called after the batch that changed it has been emitted (runActions,
    // setIntercept), never from inside a device's flush: the hook runs there, and a device
    // flushed again from inside it would show a key the hook is about to withhold. A trigger
    // pulled in the same batch as the function button reaches the hook as a chord press
    // (Chords takes function presses first) and is kept, and a device holds a trigger axis at
    // rest while the hook keeps its L2/R2 key (Merger::gateApply), and the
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
    // The game's pid as it is now. One that went or changed was another game's, under the same stage too (a
    // switch): its quit's "exit" to come and its waiting keys go with it.
    void followGamePid(const std::string& gamePid, bool sameLaunch);
    // A hotkey's action in the game's profile. For a quit the router first hears whether the game is closing,
    // or gone with a switch's next one still to come.
    void runHotkey(const std::string& action);
    // Keep Running (parity item 19): a parked launch is back (its stage's pid again): every device
    // lets go of what it holds into the game, as after a sleep's thaw (Merger::releaseHeld).
    void releaseIntoGame();
    // The router's output to the host: keys on Thimsy Keys, stage verbs (quit-game when no stage
    // takes a close), the session's quit-game, notes.
    void flushHotkeys();
    // Asks the session for a verb, behind what it has not read yet (kPaddRequestKey).
    void askSession(const std::string& verb);
    // The button actions that fired (and came due), carried out: taps, store writes, notes.
    void runButtonActions();
    // A button action's tap of a gamepad button (ActionStep::Kind::PadTap) on Thimsy
    // Gamepad: down at once, up HotkeyRouter::kTapNs later, as a key's tap on Thimsy Keys is. A press
    // and its release in one batch is one a game that reads the pad's state once a frame never sees.
    // releasePadTaps lets go the taps that came due (all: every one, before the menu takes the pad or
    // Mouse Mode turns on or off).
    // A tap's release (tapUp) is not sent while the player holds that button themselves
    // (the merger shows it down): the device has one state per
    // key, so the release would let the held button go for the game. The button then goes up when
    // the player lets go.
    // In Mouse Mode a tap goes past it to the game, as gammapad's executeAction writes it (tapPad): the
    // player asked for that button, so it is no click, and nothing of theirs is held in the game.
    void tapPad(uint16_t code, int32_t value);
    void tapUp(uint16_t code);
    void padTap(uint16_t code);
    void releasePadTaps(bool all);
    // The short press of a hotkey combo button let go on its own (ChordAction::Kind::Tap), timed by
    // hkcombo::nextTap. Through the Merger, not tapPad: it is the player's own button, so
    // Button Remap, Mouse Mode and Browser Mode have it as they have the button itself.
    void comboTap(uint16_t code);
    // What is due of those presses. drop: lets go of the one down and forgets the rest (a menu, sleep).
    void runComboTaps(bool drop);
    // Whether an external controller of player 1's lacks L3 or R3 (Chords::setPadWithoutSticks): asked as one
    // joins or leaves.
    void refreshPadSticks();
    // A Launch App action (CU-W40-D5-9).
    void openApp(const std::string& definition);
    void publishPlayers(bool clear = false);
    // Asks the host to light every pad whose player is not the one its LEDs show.
    void showPlayers();
    void applyMerge();

    // ---- player slots ----

    // Which member a node belongs to (gammapad's registerMemberNode): the built-in controls for a key-only
    // node of the handheld, a member with its controller key, or a new one.
    int placeMember(const PadRec& p);
    int newHandle();
    // Numbers every member not planned yet, together: those the slots file knew first, then the rest in boot
    // order (gammapad's planPendingMembers). Ends in reconcile.
    void planPending();
    // Makes the devices and the pads' places what the plan says, in the order that loses nothing (above),
    // then the LEDs, the players and the slots file.
    void reconcile();
    void detachPad(int id, PadRec& p);
    void attachPadTo(int id, PadRec& p, int player);
    bool makePlayer(int player);
    // The settings one player's device is made with and follows.
    void applyTo(int player, Merger* core, std::vector<OutEvent>* out);
    // Nano's commands in the store, each acted on once.
    void applyCommands();
    void applyVibrate(int member, int64_t seq);
    // The session follows the launch in front (above).
    void followSession();
    // The launch in front: its package, else (once it runs) its definition's id; "" with none.
    std::string frontPackage();
    // Lets go of the sessions kept for apps that are no longer parked. front: frontPackage().
    void followKept(const std::string& front);
    // Whether the session keeps this package behind the home.
    bool parked(const std::string& pkg);
    void startSession(const std::string& pkg, bool fromLaunch);
    void endSession();
    // decideGate for the launch, the session and the menu, and every other player's device with it.
    void updateGate();
    // One of a controller's events while identify is on.
    void reportPress(int member, PressWatch* watch, const SourceEvent& e);
    void publishSlots();
    int64_t nowMs() const { return now_ / 1000000; }

    PadSpec spec_;
    RouterHost* host_;
    std::unique_ptr<Merger> merger_;
    std::set<uint16_t> builtInKeys_;  // the keys of the device's own pad (no merge room)
    bool padReady_ = false;
    std::string padEventNode_;
    std::vector<std::optional<SourceCaps>> builtInCaps_;
    std::vector<PressWatch> builtInPress_;  // by source
    std::map<int, PadRec> pads_;            // id -> an external pad
    std::map<int, MemberRec> members_;      // handle -> a controller, the built-in one among them
    PlayerRec players_[android::padslots::kMaxPlayers + 1];  // 2 to 16
    android::padmerge::PlayerPlan plan_;
    android::padslots::SlotLifecycle lifecycle_;
    android::padslots::PlayersTable table_;
    android::padslots::GateDecision gate_;
    android::padxform::Config xform_;  // players 2 to 16's: no combos, no user calibration
    android::padxform::Config builtInXform_;  // player 1's, as the settings have it (builtInXform())
    bool ownLeftStick_ = true;         // the device's own pad has a left stick (device.json)
    bool settling_ = false;            // the first scan: pads wait for settled
    android::padslots::SlotsFile restored_;  // the earlier padd's, until the first plan
    bool restoredValid_ = false;
    bool restoredBoot_ = false;
    std::string bootId_;
    std::string slotsText_;  // the slots file as last written
    int64_t slotsGen_ = 0;
    android::padslots::SeqTracker assignSeq_, vibrateSeq_, identifySeq_, sessionSeqs_;
    int64_t sessionSeq_ = 0;        // Nano's last session command, the slots file's answer to it
    bool sessionFromLaunch_ = false;
    int64_t sessionEndAt_ = -1;     // when the session of a launch that went ends
    std::string frontApp_;          // the app in front as followSession last saw it
    // The sessions of apps behind the one that is played (parked, or about to be): what each has open.
    struct Kept {
        android::padslots::SlotLifecycle life;
        int64_t endAt = -1;  // when it ends, once its app is neither parked nor in front
    };
    std::map<std::string, Kept> kept_;
    bool identifyOn_ = false;       // Nano's command
    bool identifyActive_ = false;   // and Nano has the pad
    android::padslots::PressReporter pressReports_;
    // Handles count up from begin's start and wrap at kHandleSpan, skipping any still held, so the pads key
    // stays short.
    static constexpr int kHandleSpan = 1000000;
    int nextHandle_ = kBuiltInMember + 1;
    int lastPressed_ = -1;  // player 1's pad pressed last (rumble, bmap_dev): kBuiltInPress, a pad id, -1 none
    Chords chords_;
    bool triggerChord_ = false;  // the last triggerChord() told to the devices
    StartSelect startSelect_;  // Start+Select LED's chord (CU-RGB-LED-12)
    DockWake dockWake_;        // a button wakes a docked, sleeping device (CU-W40-D7-4)
    MouseMode mouse_;          // the pad as a pointer (PADD-MOUSE)
    BrowserMode browser_;      // the pad drives the browser (CU-BROWSER)
    android::browserpad::Layout browserLayout_ = android::browserpad::Layout::Two;  // the device's own pad's
    bool browserHintDone_ = false;  // the hint was asked for in this browser, or had been shown before
    bool browserInFront_ = false;  // sys.thimsy.game.browser as last read
    std::string gameKind_;         // sys.thimsy.game.kind as last read
    std::string gameDefinition_;   // sys.thimsy.game.definition as last read
    bool browserLowMemory_ = false;  // MemTotal at/below the cutoff: no tab outputs
    bool mouseWanted_ = false; // sys.gammaos.gamepad.mouse_active as last read or written
    android::dpadaxis::Mode dpadAxis_ = android::dpadaxis::Mode::Dpad;  // D-pad Acts As as chosen
    bool dpadAxisRead_ = false;  // the store's mode was taken as this padd started
    bool dpadAxisSay_ = false;   // a choice the player has not been told of
    bool dpadAxisExplicit_ = false;   // the launch in front started with a game or platform setting
    bool dpadAxisChosen_ = false;     // the mode is the player's choice, not a default or a reset
    bool dpadAxisReset_ = true;       // Reset D-pad After Each Game as the mode was last stored
    bool mouseTold_ = false;   // Mouse Mode as the session's banner last said it (tellMouse)
    bool bindings_ = true;     // Controller Bindings as last read (its turning off writes the switch "0")
    // Asks dockWake_ about one event: true when the event goes no further, as a press while the device
    // sleeps over a game does. pad: dockPad's key.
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
    // sys.thimsy.power.state is "sleeping" and no wake has let the game run yet (kGameWokenKey).
    bool asleep_ = false;
    // The game pid the hotkey profiles were last read for under this launch ("" before its game has a
    // pid): a switch (parity item 4) starts a new game under the same stage, read once when its pid appears.
    std::string profilesGame_;
    // The game pid last seen (followGamePid), "" between a switch's two games.
    std::string hotGame_;
    // Keep Running: the launches that went away while the image keeps apps (maybe parked), newest
    // last, at most kGoneLaunchesKept; one that comes back was resumed.
    static constexpr size_t kGoneLaunchesKept = 16;
    struct GoneLaunch {
        std::string launch;
        android::dpadaxis::Mode dpadAxis;   // D-pad Acts As as it was left there
        bool dpadExplicit;                  // and whether it started with the player's setting
        bool dpadChosen;                    // and whether that mode was a choice of theirs
    };
    std::vector<GoneLaunch> goneLaunches_;
    // Back held 3 s: the last go_home number sent, when its answer is checked (-1: none due), and how
    // many checks found none.
    long long goHomeSeq_ = 0;
    int64_t goHomeCheckAt_ = -1;
    int goHomeFails_ = 0;
    // The gamepad buttons button actions hold down, and when each is let go (padTap).
    struct PadTap {
        uint16_t code;
        int64_t upAt;
    };
    std::vector<PadTap> padTaps_;
    // comboTap's, in the order they came, and each button's last one.
    struct ComboTap {
        uint16_t code = 0;
        bool down = false;
        android::hkcombo::Tap tap;  // ms of the router's clock
    };
    std::vector<ComboTap> comboTaps_;
    std::map<uint16_t, android::hkcombo::Tap> lastComboTap_;
};

}  // namespace padd
