// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// Replays a trace through the core and prints what padd would emit. Used by tools/padd-replay and the
// golden tests (tests/traces/*.trace and *.golden). The pads, the hotkey layer and the store writes
// are the daemon's own Router (core/Router.h); the replay stands in for the hardware and the store
// (a map), so a golden covers the wiring the device runs. Rumble is core/Rumble.h's.
//
// Trace format, one statement per line; '#' starts a comment line; "double quotes" group words:
//
//   device PATH                         device.json, relative to the trace's directory
//   node LABEL name="..." [phys="..."] [uniq="..."] [bus=N] [vendor=N] [product=N] [version=N]
//             [driver=NAME] [virtual=1] [path=...] [late=1]
//                                       a node as EVIOCGNAME and friends report it; driver=: the
//                                       kernel driver sysfs names for it (xpad, playstation,
//                                       microsoft...), which with its ids gives its code family
//                                       (core/PadClass.h's padCodesOf); virtual=1: its
//                                       sysfs device is uinput's; path=: its real sysfs path, which
//                                       decides that (isUinputPath: /devices/virtual/input/ is
//                                       uinput, /devices/virtual/misc/uhid/ a Bluetooth LE pad);
//                                       late=1: not there at start, it comes with a plug line
//   set KEY=VALUE                       a store value before the daemon starts (Merge Controllers
//                                       off: set persist.gammaos.gamepad.merge_external=0)
//   profiles DIR                        the hotkey profiles' folder (relative to the trace's
//                                       directory), read at each launch as the daemon reads its two
//                                       folders; none: the router's built-in fallback profile
//   caps LABEL keys CODE...             its EV_KEY codes
//   caps LABEL abs CODE MIN MAX [FUZZ FLAT]
//   caps LABEL ff FF_RUMBLE
//   caps LABEL props N...               its INPUT_PROP_* bits, by number
//   leds LABEL [NAME...]                the LED class names in the leds/ directory the daemon finds
//                                       above the node (as the kernel names them; none: an empty list)
//   <ms> LABEL TYPE CODE VALUE          an event from a node (names or numbers)
//   <ms> intercept 1|0                  tap client 0 asks for an intercept lease, or gives its own
//                                       back ("intercept on", "intercept off" on its connection)
//   <ms> tap N connect|close            tap client N connects, or its connection closes (its lease
//                                       goes with it)
//   <ms> tap N WORDS...                 a request on client N's connection ("key 60", "intercept on")
//   <ms> swap 1|0                       ABXY Swap (persist.gammaos.gamepad.abxy_swap) in the store
//   <ms> game 1|0                       a game's stage runs (sys.thimsy.stage.pid set or cleared)
//   <ms> set KEY=VALUE                  any store key (persist.gammaos.hotkeys.*, ...); VALUE may be empty
//                                       Each of these four applies every setting again, as a store
//                                       change wakes the daemon.
//   <ms> sync LABEL [CODE...] [ABS_CODE=VALUE...]   the node's whole state (after SYN_DROPPED)
//   <ms> gone LABEL                     the node went away (unplugged, or its read failed)
//   <ms> plug LABEL                     a late node comes (hot-plug): an external pad is placed
//   <ms> assign LABEL N                 Nano's External Controllers sub-section gives the external pad
//                                       player N: the request in sys.thimsy.padd.assign, as Nano
//                                       writes it (thimsy/padd_protocol.h), and the settings applied
//   <ms> ff upload ID STRONG WEAK LENGTH_MS [DELAY_MS]
//   <ms> ff play ID COUNT | ff stop ID | ff erase ID | ff gain GAIN
//
// Header statements come before the first timed one. Then each node is matched against the
// pad's sources (pickSource); a LABEL with no node line that equals a source id is that source.
// A node that is no source is classified (core/PadClass.h): an external pad is placed by the
// router once Thimsy Gamepad stands (in node order): its mirror with the lowest free player number,
// or merged into Thimsy Gamepad (Merge Controllers); anything else is ignored. Output lines:
//
//   [<ms>] setup ...                    the virtual devices padd would create (pad, keys, p<N>)
//   [<ms>] bind LABEL -> SOURCE | [<ms>] ignore LABEL: why  (with <ms> when first seen in an event)
//   [<ms>] mirror LABEL -> p<N>         an external pad gets its mirror, with that player number
//   [<ms>] merge LABEL -> p1            an external pad is merged into Thimsy Gamepad (player 1)
//   <ms> unmerge LABEL                  it no longer is (gone, reassigned, the switch off)
//   <ms> pad|keys|tap TYPE CODE VALUE   events on the virtual devices or the intercept tap
//   <ms> p<N>|p<N>-tap TYPE CODE VALUE  events on a mirror, or on the tap from it
//   <ms> unmirror LABEL (p<N>)          a pad's mirror goes (the pad went away, or it is merged)
//   [<ms>] led LABEL -> p<N>: LED/FILE="VALUE"; ... | none
//                                       the pad's LEDs asked to show its player (its number changed),
//                                       the writes nano/NanoPadLights.h gives for its leds line; only
//                                       for a node with a leds line
//   <ms> abandon LABEL                  a pad whose mirror could not be made is let go
//   <ms> chord summon S|hotkey NAME|quit|emergency|shader|back|menu player N
//                                       what the hotkey layer did (the function button's state
//                                       shows as its set line alone)
//   [<ms>] set KEY="VALUE"              a store write: the summon keys Nano's overlay reads, the
//                                       quit request, intercept cleared, sys.thimsy.padd.player.<N>
//                                       (no event node in a replay: "-"); a write to a watched key
//                                       applies the settings again once the statement is done
//   <ms> tap summon S player N seq Q    the tap's summon record
//   <ms> stage VERB                     a stage.sock verb (close, close now, ra CMD, overlay-reset);
//                                       taken while sys.thimsy.stage.pid is set
//   <ms> route WHAT                     what the hotkey router did, or why it did nothing
//   <ms> tap N WORDS...                 the trace's tap statement, echoed
//   <ms> vib TARGET on strong=S weak=W for=MS | <ms> vib TARGET off
//                                       TARGET: the rumble source's id (the built-in motor; "-"
//                                       without one), merged:LABEL, direct:NAME or none
//   <ms> intercept on|off | <ms> swap on|off | <ms> game on|off | <ms> assign LABEL -> p<N>
//                                       (intercept's mirror key, sys.thimsy.padd.intercept, shows as
//                                       its set line when the leases change it)
// The replay prints Thimsy Keys' setup only for device.json's KEY_* buttons; the daemon's Thimsy Keys
// also declares every key the router can send (io/UinputSink.h's thimsyKeysSetup), which io_test
// checks, so the goldens stay short.
#pragma once

#include <iosfwd>
#include <string>

namespace padd {

// deviceOverride, when not empty, replaces the trace's device line. Returns false with
// *err ("line N: why") on a malformed trace; what was printed up to then stays printed.
bool runReplay(std::istream& trace, const std::string& traceDir, std::ostream& out, std::string* err,
               const std::string& deviceOverride = "");

}  // namespace padd
