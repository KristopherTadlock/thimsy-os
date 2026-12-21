// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Custom Button Actions on Linux (docs/linux/controls.md 11.11; FEATURE-GAPS C-4e, C-4f; DECISIONS.md
// CU-W40-D5-1 to -4): the rules Nano's Gamepad Settings > Button Mapping writes, which gammapad carries
// out on Android, read with Nano's own model (nano/NanoPadActions.h) and carried out by padd. Pure:
// key edges and time come in, the steps to take go out; the Router takes them (core/Router.h).
//
// - The rules that act are the global ones, each replaced by the running game's own rule for the
//   same button (NanoPadActions.h's effectiveRules, by sys.thimsy.game.definition: on Linux the "app"
//   of Per-App Actions is the launch's emulator definition, CU-W40-D5-2). They are read again on
//   every settings change.
// - Codes: a rule's button and a gamepad button an action taps are in gammapad's code space, the one
//   Nano's lists and Button Remap use (NanoPadTransform.h's ruleFromStandard of the gamepad.rst
//   position). Each controller's edges come in its own code family (setControllerCodes, as Chords
//   reads them), so a rule names the same button on every pad; a pad tap goes out in the
//   controller's own codes. Keyboard and media keys (below BTN_MISC) are taken as they come.
// - Which button a rule is for: the one the pad sends that code for (seenCode). Nano's editor stores
//   the code it reads from the device (NanoMenuInput.cpp's capture, nanoabxy::ruleCode), and a padd
//   device sends a button after ABXY Swap and Button Remap, while the edges here come before both
//   (core/Merger.h's KeyHook). So an edge is looked up by what it comes out as: the code of the
//   position ABXY Swap gives it (as Chords::seenAs reads the hotkeys), then Button Remap's target for
//   that code (setSeen, from the settings). With both off that is the button's own code. A press keeps
//   the code it was taken as until its release, whatever the settings do meanwhile. A pad tap goes
//   out as the stored code says, past the swap and the remap, so the game gets the button the editor
//   read. Android's side of this is not in the tree (gammapad's rule reader): that it matches the
//   code its virtual pad sends, which is what the editor stores there too, is this file's reading.
// - Every pad's buttons are covered, as gammapad's one merged pad covers every pad on Android: each
//   controller (Chords' numbering: Thimsy Gamepad, or a mirror's player) has its own presses. A button
//   with a rule is kept from the game (withheld), press and release, while the actions act. An L2/R2
//   rule on a pad whose triggers are axes only acts on the device's synthetic key (core/TriggerGate.h),
//   at half travel, and the device holds that trigger axis at rest until it falls below three eighths.
// - Not while the Quick Menu or the button map holds the pad (intercept on): a press then is the
//   menu's. A press under way when the menu opens is forgotten (clear), with nothing fired.
// - The function button (device.json pad.hotkey.button, and BTN_MODE on every pad) is never taken:
//   it is the hotkey layer's, and a rule on it would take the menu away.
// - What a fired action does (plan): a keyboard key is tapped on Thimsy Keys, a gamepad button
//   on the pad it came from; DPAD/Analog Swap turns both transform keys over together, as Nano's tile
//   writes them (a keyboard key is any of the editor's Keys & Media list, kActionKeys, which
//   Thimsy Keys carries: the program in front gets it, and the session acts on the system keys among
//   them, Power, Sleep, Volume and Brightness, as it does on the device's own keys, CU-W40-D5-7);
//   Set Property writes the key when it is one of Android's own gammaos keys
//   (persist.gammaos. or sys.gammaos.), and refuses Thimsy's runtime keys and anything else; Launch
//   App names an emulator definition, which the Router hands to the home Nano (kPadOpenKey) after
//   closing a running game, and Run Shell Command goes to the session's PadShell module, which runs
//   it as an ordinary user under the shell gate's rules (CU-W40-D5-9, -10); Launch Activity is
//   Android's only (Nano hides it: Cap::PadActionActivity) and is only noted.
#pragma once

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "NanoPadActions.h"
#include "NanoPadStandard.h"
#include "core/Merger.h"

namespace padd {

// One step a fired action asks for.
struct ActionStep {
    enum class Kind {
        KeyTap,  // a press and release of `code` on Thimsy Keys
        PadTap,  // a press and release of gamepad button `code` (gammapad space: deviceCode turns it
                 // into the controller's codes) on the controller's own pad
        Set,     // the store: `key` = `value`
        OpenApp, // Launch App: emulator definition `value`, started by the home Nano with no game,
                 // after a running game has closed (CU-W40-D5-9)
        Shell,   // Run Shell Command: `value`, run by the session as an ordinary user under the
                 // shell gate's rules (CU-W40-D5-10)
        Note,    // nothing done; `value` says why (the log)
    };
    Kind kind = Kind::Note;
    int controller = 0;
    uint16_t code = 0;
    std::string key;
    std::string value;
    bool operator==(const ActionStep& o) const {
        return kind == o.kind && controller == o.controller && code == o.code && key == o.key && value == o.value;
    }
};

class ButtonActions {
 public:
    using Fired = android::padactions::Presses::Fired;
    using Getter = android::padactions::Getter;

    // The rules from the store for the definition in front ("" none); every controller's presses keep
    // what they started with.
    void setRules(std::map<int, android::padactions::Rule> rules);
    void readRules(const Getter& get, const std::string& definition);
    const std::map<int, android::padactions::Rule>& rules() const { return rules_; }

    // A controller's code family (Thimsy Gamepad: gamepad.rst, the default); a mirror's before its
    // first keys.
    void setControllerCodes(int controller, android::bmap::PadCodes codes) { codes_[controller] = codes; }
    android::bmap::PadCodes codesOf(int controller) const;
    // An edge's code in gammapad's space, and a gammapad-space gamepad button in the controller's codes.
    uint16_t ruleCode(int controller, uint16_t code) const;
    uint16_t deviceCode(int controller, uint16_t rule) const;
    // What the pads do to a button on its way out: ABXY Swap, and Button Remap's rules (gammapad's
    // space, NanoPadTransform.h's Config::remapButtons). Presses under way keep the code they have.
    void setSeen(bool swap, std::map<int, int> remap) {
        swap_ = swap;
        remap_ = std::move(remap);
    }
    // The code, in gammapad's space, the controller's device sends for an edge's button pressed alone:
    // the code a rule for it is stored under.
    int seenCode(int controller, uint16_t code) const;

    // The buttons no rule may take (the function button), in the controller's own codes.
    void setExempt(std::set<uint16_t> codes) { exempt_ = std::move(codes); }
    // Intercept: a new press is the menu's; presses under way are forgotten.
    void setIntercept(bool on);

    // One batch of a controller's key edges (core/Merger.h's KeyHook). Adds the actions that fire to
    // *fired and returns the codes among the presses to withhold. *rest gets the edges no rule took
    // (for the hotkey layer).
    std::set<uint16_t> keys(int controller, const std::vector<KeyEdge>& edges, int64_t nowNs,
                            std::vector<std::pair<int, Fired>>* fired, std::vector<KeyEdge>* rest);
    // Long presses that came due.
    void tick(int64_t nowNs, std::vector<std::pair<int, Fired>>* fired);
    int64_t nextDeadlineNs() const;
    // A controller went (or its keys went without releases): its presses are forgotten.
    // Some of a controller's keys went without releases (the merged pad left Thimsy Gamepad): their
    // presses are forgotten, nothing fired. Codes in the controller's own codes.
    void keysGone(int controller, const std::set<uint16_t>& codes);
    void controllerGone(int controller) {
        presses_.erase(controller);
        taken_.erase(controller);
        codes_.erase(controller);
    }

    // The steps an action fired on a controller takes. get reads the store (for the swap's state).
    static std::vector<ActionStep> plan(int controller, const std::string& spec, const Getter& get);
    // Whether Set Property may write key on Linux.
    static bool propAllowed(const std::string& key);
    // The keys Nano's editor offers for a Key action (NanoPadActions.h's kActionKeys: keyboard keys, most
    // below BTN_MISC, Voice Command and Assistant above the buttons), which Thimsy Keys carries
    // (CU-W40-D5-7).
    static const std::set<uint16_t>& actionKeys();
    // What a Key action may tap on Thimsy Keys: the router's keys and the action keys.
    static const std::set<uint16_t>& tapKeys();

 private:
    std::map<int, android::padactions::Rule> rules_;
    std::map<int, android::padactions::Presses> presses_;  // by controller
    // By controller: each button taken and still down (the controller's own code), and the code its
    // press was taken as (seenCode then), which its release is too.
    std::map<int, std::map<uint16_t, int>> taken_;
    bool swap_ = false;
    std::map<int, int> remap_;
    std::map<int, android::bmap::PadCodes> codes_;
    std::set<uint16_t> exempt_;
    bool intercept_ = false;
};

}  // namespace padd
