/*
 * Copyright (C) 2026 The Thimsy OS Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The Linux nanoplat::InputPolicy (docs/linux/IMPLEMENTATION.md B.6, G7-input). The built-in pad is
// thimsy-padd's uinput pad, which Nano reads with its own evdev code like any device. Nano never
// grabs it: a grab held by Nano, which keeps running while a game does, would starve the game, and
// padd already keeps the pad's source nodes from everyone else. So deviceOpened and deviceClosing
// do nothing.
//
// silenceGamePad is padd's intercept, a lease held on a tap connection (padd's core/Router.h; overlay.md
// section 8, guard 3; DECISIONS.md CU-PADD-ROUTER-8, CU-W40-D3-1):
//   on:  connects to padd's tap (SOCK_SEQPACKET, /run/thimsy/padd-tap.sock) and sends "intercept on"
//        (kTapLeaseOn, one packet). padd then releases every held button and centres every axis on
//        every player's device, forwards nothing to them, grabs the keyboards, and sends player 1's
//        and the keyboards' events to the tap instead (players 2 to 16 drive no menu): one packet per batch of 8-byte
//        {type, code, value} records ending in SYN_REPORT. When the tap can't be reached, nothing is
//        silenced: a game that keeps the pad is better than a menu that gets no input. The lease is
//        then asked again at each read of the menu feed while the silence is still wanted
//        (readStandby), so a padd that was restarting at that moment gives the menu its pad once
//        it is back (stack review round 2, I3).
//   off: sends "intercept off" (kTapLeaseOff), then closes the connection, or keeps it as the
//        standby connection (standby()). A closed connection gives its lease back at once too, so a
//        Nano that dies while silenced gives the pad back.
// sys.thimsy.padd.intercept is only padd's mirror of its state: Nano never writes it.
// While silenced, the menu's input from player 1's pads arrives only on the tap (docs/linux/controls.md
// 4.8): readTap() (the menu feed, nanoseam::readMenuFeed) turns its packets into struct input_event records, as
// Nano's evdev loop reads them, and pollInput reads them after the device nodes. Each packet starts
// with a pad record (type kTapPadRecord, code the player number: 1 is the built-in pad, 0 a grabbed
// keyboard, padd's kTapKeyboardPlayer; value the pad's code family, nano/NanoPadStandard.h's
// PadCodes), which readTap consumes:
// a pad's face buttons are read by their print, and its top and left buttons at their positions,
// through nano/NanoAbxy.h with that pad's own state and family (setCodes, unswapTagged), as Nano's
// evdev loop reads each device; a keyboard's keys are passed as read, with no pad state. A summon
// record (type kTapSummonRecord, overlay.md 4.2: padd's hotkey layer, which keeps the function
// button from the menu, saw a summon chord while the menu was shown) is passed through as an event of
// that type (nanoseam::kMenuSummonEvent, seams/MenuFeed.h) for pollInput's summon handler.
// While Nano stands still the connection fills up (under 300 packets: one to three seconds of a stick
// moving) and padd drops what does not fit. It says so with SYN_DROPPED, as the kernel does for a device
// node, and pollInput lets go what the feed held (inputEventsLost): a release may be among it.
//
// digitizerMount (W40-C10) reads the device keys thimsy-prop writes from device.json's touch block
// (kTouchKey and the three below) and turns them into the mounting with nanotouch::mountFromDevice:
// the block's swap_xy / invert_x / invert_y when any is written, else a turn back by the panel's
// rotation.
#pragma once

#include <linux/input.h>
#include <stdint.h>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "NanoPlatform.h"
#include "thimsy/padd_protocol.h"

namespace nanolinux {
namespace input {

// padd's intercept key, tap socket and tap records beyond input events: the header thimsy-padd
// compiles too (libthimsy's thimsy/padd_protocol.h).
using thimsy::padd::kDefaultTapPath;
using thimsy::padd::kInterceptKey;
using thimsy::padd::kTapActionRequest;
using thimsy::padd::kTapPadRecord;
using thimsy::padd::kTapLeaseOff;
using thimsy::padd::kTapLeaseOn;
using thimsy::padd::kTapSummonRecord;

// The device keys (docs/linux/IMPLEMENTATION.md B.9, "Device keys").
constexpr const char kTouchKey[] = "ro.thimsy.device.touch";
constexpr const char kTouchSwapKey[] = "ro.thimsy.device.touch.swap_xy";
constexpr const char kTouchInvertXKey[] = "ro.thimsy.device.touch.invert_x";
constexpr const char kTouchInvertYKey[] = "ro.thimsy.device.touch.invert_y";

struct Options {
    std::string tapPath = kDefaultTapPath;
    bool overlay = false;              // `nano --overlay`, which runs beside a game
    std::string sysDir = "/sys";
};

class LinuxInputPolicy : public nanoplat::InputPolicy {
 public:
    explicit LinuxInputPolicy(Options options);
    ~LinuxInputPolicy() override;  // gives the pad back if it is still silenced
    LinuxInputPolicy(const LinuxInputPolicy&) = delete;
    LinuxInputPolicy& operator=(const LinuxInputPolicy&) = delete;

    // The overlay leaves padd's gamepads alone (phys "thimsy-padd/p<N>"): the game may write to their
    // nodes, for its force feedback, and a write there reads as a press (ROOT-ORDERS-5). Nothing is
    // lost: while the menu is up every pad comes on the tap, and while it is not the overlay acts on
    // none. The home, which runs beside no game that is not frozen, reads them as before.
    bool wantsDevice(const char* path) override;
    void deviceOpened(int, const char*, Opened) override {}
    void deviceClosing(int) override {}
    void silenceGamePad(bool on) override;
    // device.json's touch block through thimsy-prop's device keys (nanotouch::mountFromDevice).
    nanotouch::DigitizerMount digitizerMount() override;
    // The same block's touch.present: kTouchKey is written only where it is true.
    bool hasTouchscreen() override;
    // One line in the log for this Nano's first touch, none after it.
    bool wantsTouchPress() const override { return !touchLogged_; }
    void touchPressed(int rawX, int rawY, float x, float y) override;

    // Whether silenceGamePad(true) took effect (then, or at a later read's try) and
    // silenceGamePad(false) has not been called since.
    bool silenced() const;
    // The tap's socket while silenced, or the standby connection; -1 when neither, and after padd
    // closed it.
    int tapFd() const;
    // Appends the events of every packet waiting on the tap, stamped with the time they were read,
    // and returns how many it appended; never blocks. A record cut short at a packet's end is
    // dropped. Pad records are consumed: players, when given, gets each appended event's player
    // (0 for a keyboard's packet, or one without a pad record: its keys are passed as read). When
    // padd closes the tap (it exited), the socket is closed and the next call tries to reconnect and
    // asks for the lease again, so a restarted padd's tap is picked up while still silenced.
    // ruleCodes, when given, gets each appended event's code as Nano's editors store a captured button
    // (nanoabxy::ruleCode's code space, round 2's I1, DECISIONS.md CU-REVIEW-45): a pad's key as padd
    // sent it, after ABXY Swap and Button Remap and before it is read by its print, at its position by
    // the pad's family and in gammapad's numbering, which is what padd looks a rule up by
    // (ButtonActions::seenCode) and what a capture at the home stores from Thimsy Gamepad itself; a
    // keyboard's key, and any event that is not a key, as read.
    size_t readTap(std::vector<struct input_event>* out, std::vector<int>* players = nullptr,
                   std::vector<int>* ruleCodes = nullptr);

    // Asks padd to run the game's profile action `action` ("action <name>", kTapActionRequest; padd
    // accepts only "menu"), for the Quick Menu's "<Emulator> Menu" row (seams/GameMenu.h, parity item
    // 21). While silenced the lease is given back first ("intercept off") and the request follows on
    // the same connection, so padd runs the action only once the menu has let the pad go; the
    // connection is then closed, or kept as the standby one. Not silenced: on the standby connection,
    // else on a new one that is closed at once (padd reads a closed connection's requests before its
    // end). False (nothing asked) when padd's tap can't be reached or the request could not be sent;
    // a lease held then stays held. Never blocks.
    bool requestGameAction(const char* actionName);

    // The standby connection (nanoseam::menuFeedStandby, CU-W40-D3-1): on, the tap is kept connected
    // with no lease while the pad is the game's (tried again at most once a second while padd is not
    // there), so padd's summon gives this Nano the lease at the chord itself (overlay.md 4.4); off,
    // it is closed. silenceGamePad(false) keeps the lease's connection as the standby one.
    void standby(bool on);
    // While not silenced: reads and drops what waits on the standby connection; a summon's record
    // among it is a lease padd gave that this Nano has not taken, which is given back at the next
    // read that brings no new summon, unless the pad is silenced before it (stack review round 2,
    // I4: the parked overlay reads the show key before this read, so one more pass lets it see a
    // summon that landed between the two).
    // While a silence is wanted that silenceGamePad(true) could not get, it asks for the lease again
    // instead (and gives nothing back). Returns 0 (no events). Never blocks.
    size_t readStandby();

 private:
    static constexpr int64_t kStandbyRetryMs = 1000;
    bool drainLocked();  // reads and drops every waiting packet; true when a summon record was among them
    int connectTap() const;  // a connected, non-blocking socket, or -1 (errno set)
    int leaseTap() const;    // connectTap, then "intercept on" sent on it; -1 (errno set) if either fails
    // The lease taken on the standby connection (drained first) or a new one; false (errno set) when
    // padd's tap can't be reached. Sets silenced_ and tap_.
    bool takeLeaseLocked();
    void closeTapLocked();

    const Options options_;
    bool touchLogged_ = false;  // the render thread's
    mutable std::mutex mu_;
    bool silenced_ = false;  // guarded by mu_
    bool wanted_ = false;    // guarded by mu_; silenceGamePad's last word, taken or not
    bool standby_ = false;   // guarded by mu_
    int64_t lastStandbyTryMs_ = 0;  // guarded by mu_
    // A summon's lease seen on the standby connection while not silenced, held for one more read
    // (readStandby); cleared when the lease is taken, given back or the connection closes.
    bool summonLeasePending_ = false;  // guarded by mu_
    int tap_ = -1;           // guarded by mu_
};

// Made by create; the newest one made is active() until it is destroyed (the platform's own, which
// LinuxPlatform makes; the seams in MenuFeed.cpp reach it there).
std::unique_ptr<LinuxInputPolicy> create(Options options = Options());
LinuxInputPolicy* active();

}  // namespace input
}  // namespace nanolinux
