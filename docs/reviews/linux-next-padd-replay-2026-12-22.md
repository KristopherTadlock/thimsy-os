# Adversarial review: `linux/src/thimsy-padd/src/core/Replay.cpp`

Reviewed at queue base `373eaef6` (860 lines). Current linux-next
`b7f38abd` changes it +116/−98 (the mirror host seam renamed to
`createPlayer`/`playerEvents`/`padMoved`, a `buzz` verb, `Mappings.h`
in place of `Mirror.h`, an `iface=` node key); the findings below were
checked against that delta and none is fixed by it (`classifyNode(in,
{})`, the two drains in sequence, and `parseInt` are unchanged at tip).
PR #164 (`af0ddc04`, DraStic removal) does not touch the file. Review
only — no fixes.

Evidence: full read plus `Replay.h`, the daemon host in `main.cpp`,
`Router.h`/`PadClass.h`/`Rumble.h`, `replay_test.cpp` (15 tests) and
the 31 trace goldens. The base closure was built out-of-tree with
ASan+UBSan (`MEM_FLOOR_KB=0`, the Makefile's own flags) and probe
traces were run through the sanitized `padd-replay`; every
probe-verified claim below came from that. Deduped against the
`Router.cpp` review (Browser/Mouse axis desync, combo after pad gone,
mirror-move atomicity, handle generation), the `router_lease_test`
review (multi-client lease identity, fake host discarding mirrors) and
the padd `main.cpp` review (dangling `rumbleLast_`, mouse-device
creation failure invisible to Router); this file is the other host, so
the findings are where the replay's stand-ins diverge from the daemon
host's, plus what the trace parser accepts.

## Verdict

The architecture is the right one and mostly honoured: the replay
drives the daemon's own `Router`, `Rumble` and chord layer, the store
is a map with the watched-key settle loop, assign goes through the
protocol's own `assignValue`, and 31 goldens pin the wiring. The
weaknesses are fidelity holes in the stand-ins — a classification
input the daemon passes and the replay doesn't, two deadline queues
drained in the wrong order, a label lifecycle that cannot express
replug — and a parser that accepts numbers it then truncates. A
golden can be green over behaviour the daemon does not have, and
several daemon behaviours cannot be written as a trace at all.

## Medium-high

1. **Devices to Capture is never passed to classification, and
   changing it never rescans.** `classify` calls
   `classifyNode(in, {})` (`:495`); the daemon passes
   `parseDeviceList(devicesToCapture_)` (`main.cpp:550-562`), read
   from `persist.gammaos.gamepad.devices` at start and re-read on
   every control change, rescanning so a newly named pad is taken at
   once (`main.cpp:935-939`). A trace can `set` that key — header or
   timed — and it does nothing. Probe-verified: a node named in the
   capture list with `BTN_SOUTH` but no stick is
   `ignore … not a gamepad (no stick or hat)` in the replay; the
   daemon takes it as an external pad (`PadClass.cpp:100-106`, the
   listed branch skips the gamepad-shape test). So the one
   classification rule that exists for pads the shape test rejects
   has no golden coverage, and a regression in it would pass.

2. **The two deadline queues drain in sequence, not in time order.**
   Each timed line runs `drainRumble(ms)` to completion, then
   `drainChords(ms)` (`:283-284`); `finish` does the same at
   `INT64_MAX / kMs` (`:831-837`). Probe-verified: an effect ending
   at 4000 ms and a function-hold quit deadline at 3100 ms print as
   `4000 vib … off` *before* `3100 chord quit` — the golden's own
   timestamps go backwards. It is not only ordering: the chord tick
   at 3100 (quit, stage verb, settings writes, motor level) is
   applied after rumble commands the daemon would have issued under
   the pre-quit state, and at `finish` every rumble expiry is
   printed before any chord deadline, however early. The daemon has
   one loop with both timers; the replay needs one merged deadline
   queue, which the two `nextDeadlineNs` accessors already allow.

3. **Label identity and lifecycle cannot express replug, and several
   statements poison a label permanently.** Labels are the only
   identity and are never checked for uniqueness: two `node pad`
   lines classify twice, the second `mirrors_[label] = …` (`:505`)
   overwrites the first record and its id, and `start` then calls
   `padArrived` twice with the *second* record (probe-verified: one
   mirror, `pads="0:2"`, the first id never arrived and never left).
   A bound source that goes (`gone`, `:744-753`) can never come
   back: the next event hits `sourceOf`, the label is declared, so
   it prints `ignore … matches no source` and inserts the label
   into `ignored_` (`:535-551`), after which every later event is
   silently dropped (probe-verified) — the daemon rescans and
   rebinds. A `late=1` node that is actually a source is never
   offered to `pickSource` on `plug` (`:653-670` classifies only),
   so a late built-in source is mirrored or ignored, never bound.
   `sync` or `gone` for a late node before its `plug` falls into
   `sourceOf`, poisons `ignored_`, and the later `plug` is then an
   error ("came already", probe-verified both ways) — while an
   *event* for the same node is a clean error (`:820-823`). An
   ignored node can never be replugged either. Unplug/replug of
   anything but a late external pad is unwritable, which is exactly
   the transition class the chords-unplug golden exists for.

4. **Numbers are parsed without range checks and then truncated by
   casts.** `parseInt` (`:57-64`) never checks `errno`, so an
   overflowing literal saturates to `LLONG_MAX` and is accepted;
   base 0 also makes `010` octal (8 ms). The saturated time then
   overflows in `ms * kMs` — probe-verified UBSan signed overflow
   at `:689`. Every consumer casts unchecked: `tap 4294967296`
   truncates to client **0**, the overlay, and its
   `intercept on` takes the lease (probe-verified; the lease
   review's bare-int identity, reachable here by arithmetic).
   `ff upload 0 65537 0 -1` plays `strong=0x0001 for=4294967295`
   (probe-verified); `ff gain 65536` is gain 0. `assign pad -1` and
   `assign pad 4294967298` are accepted and echoed, the latter
   cast to player 2 in the protocol value. Node
   bus/vendor/product/version, caps abs ranges, sync abs values and
   event values truncate the same way (`static_cast<int>` /
   `int32_t` / `uint16_t` / `uint32_t` throughout `header` and
   `timed`). A trace author who fat-fingers a value gets a different
   scenario, silently, instead of an error — the opposite of the
   `Errors` test's intent.

5. **Rumble target and on-state are modelled from the header, not
   from what is open.** `printVib`'s `found` (`:572-598`) searches
   every declared node by name, including late, gone and ignored
   ones, and matches duplicate names indiscriminately; the daemon
   searches the open source and the live mirror slots
   (`main.cpp:904-912`). Probe-verified: after `gone` on the
   `pwm-vibrator` node, a PWM-intensity `set` still prints
   `vib pwm-vibrator on …` via the resend path, because the node is
   still in `nodes_` and `vibOn_` was never cleared. The same
   staleness runs the other way: when the route moves (assign,
   merge, unmerge, mirror destroyed) the daemon stops the old
   device and erases its effects (`main.cpp:913-915, 686-688,
   702-704`); the replay prints no off for the old target and keeps
   `vibOn_` set, so a later level change can "resend" to a motor
   that was erased. Mirror FF setup is also unexpressible:
   `caps ff` takes only `FF_RUMBLE`, `ffEffectsMax` is never set
   from a trace, so every mirror golden prints `effects=16`
   (`:531`) whatever the pad reports to `EVIOCGEFFECTS`.

## Medium

- **Initial state cannot be expressed, and start order differs.**
  The daemon applies settings, syncs each source's held state, then
  `padReady` (`main.cpp:840-846`); an external pad's held keys/axes
  are read at arrival (`padState`). The replay starts every pad at
  rest: `padReady`, then `padArrived` for each external, then
  settle (`:475-482`), and the earliest `sync` is a timed line
  after all of that (and, per finding 3, a sync before `plug`
  poisons the label). A button held at boot or at plug-in — the
  intercept/swap release-batch cases — can only be approximated by
  press events after placement, which is a different Router path.
- **Failure stand-ins always succeed.** `createMirror` fails only
  for an unknown label (`:203-210`), so `abandonPad` is unreachable
  in a replay and the mirror-creation-failure path (grab released,
  pad left to games) has no golden. `stage` answers from whether
  `sys.thimsy.stage.pid` is non-empty (`:106-109`), not from a
  socket that can refuse or answer; `mouseDevice` and `route` are
  print-only. `hotkeyProfiles` ignores `safeMode` and reads one
  folder where the daemon reads user+shipped or shipped-only
  (stated in the header, `:112-119`), and reprints load warnings on
  every launch into the golden.
- **`sync` is whole-state for keys but merge for axes.** Keys are
  replaced; abs entries are merged into the record (`:731-735`),
  and the router is handed only the axes the line named.
  Probe-verified: `ABS_X=30000`, then a bare `sync pad`, then
  `assign pad 3` replays `p3 EV_ABS ABS_X 30000` from the stale
  record — the "whole state" the header promises (`Replay.h:44`)
  never centred it. Mirror event state also accepts keys/axes
  outside the node's caps and ignores value 2 for state purposes
  (`:812-817`), so `padState` can report a state the kernel never
  would.
- **Header parser stickiness and collisions.** `virtual=1
  virtual=0` and `late=1 late=0` stay set (the `=0` arm does
  nothing, `:340-345`; probe-verified: the pad is still ignored as
  virtual and still late). Repeated `device`/`profiles`/`leds`/`set`
  lines silently last-win. Labels are unvalidated: a numeric label
  is unreachable (parsed as a time), and labels colliding with
  timed verbs (`ff`, `sync`, `tap`, `gone`…) are shadowed by arity.
  An unterminated quote is silently accepted by `tokenize`
  (`:36-55`); `caps … abs` with 7 tokens falls through to
  "unknown statement"; `caps`/`leds` for a label no node declares
  are accepted and mostly inert; `set =v` stores under the empty
  key. `assign` for a pad that has gone is an error, although the
  code's own comment describes Nano writing the request with handle
  −1 "once it went" (`:638-642`) — that trace cannot be written.
- **Silent caps.** `settle` stops after 16 apply-settings rounds
  with `dirty_` still set and no diagnostic (`:266-271`); both
  drains stop after 10,000 deadlines the same way (`:606, 616`),
  including at `finish`, so a trace can end mid-schedule and still
  exit 0. Output-stream failure is never checked anywhere, so a
  truncated golden still returns success; `err` is dereferenced
  unconditionally by `line`/`finish` although `runReplay` treats
  it as optional when wrapping.
- **Setup printing is a subset, partly by design.** Thimsy Keys
  prints only device.json buttons (stated in `Replay.h:97-100`),
  but pad abs prints min/max without fuzz/flat, mirror setup omits
  rel/sw/uniq, and identity fields print unmasked (`hex()` of a
  vendor over `0xffff` expands past four digits where the daemon
  masks, `main.cpp:663-664`). Caps-by-source-id never marks the
  source taken (`:466-472`), so `gone` on such a label first
  prints a bind and then drops it, and the next event rebinds.
  `plug` and `sourceOf` report a fixed "matches no source" reason
  even when the real reason was a taken source or a mismatch the
  header path would have printed.

## Cleared

The same `Router`, `Rumble`, chord and hotkey code as the daemon;
watched-key settle after timed lines and at start; monotonic-time
and unknown-statement errors with line numbers; quoted names and
comments; assign through the protocol value with a sequence; the
intercept lease taken as client 0; `padState` feeding mirror moves
and merges; ff return codes printed; `needs-sync` surfaced after
events; function-button state shown through its store writes alone;
31 goldens plus 15 unit tests, including an `Errors` suite. The
synthesised `ev` set in `classify` is equivalent to the daemon's
for the two bits `classifyNode` actually checks.

## Refactors, in leverage order

1. Pass the capture list (and rescan on its change) exactly as
   `applyControl` does; add a golden with a listed non-gamepad.
2. One merged deadline queue for rumble and chords, in `line` and
   `finish`.
3. A label registry with a lifecycle (declared → bound/external/
   ignored → gone → repluggable), duplicate-label rejection, and
   `plug` offered to `pickSource` before classification; `sync`/
   `gone` before plug as errors, not poison.
4. Checked numeric parsing: `errno`, decimal only, and a range per
   field (time, client, player, ff fields, ids, event values).
5. Rumble `found` over open nodes only, off-lines on route moves
   and mirror teardown, `vibOn_` cleared with them, and a
   `caps ff` form for `ffEffectsMax`.
6. Failure injection statements (`mirror-fail`, stage answer,
   mouse fail) and an initial-state header form, so the abandon
   and held-at-arrival paths get goldens; print setup from the
   same `DeviceSetup` structs the daemon builds.

## Gaps

No device run; the daemon host was read, not executed, so
divergences are against `main.cpp` as written. Tip delta assessed
by diff, not by re-running probes at tip. Whether any current
golden actually relies on the drain ordering or the stale-axis sync
was not audited trace by trace.
