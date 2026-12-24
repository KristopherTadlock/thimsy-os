# Adversarial review: `linux/src/thimsy-session/tests/leds_test.cpp`

Queue base `373eaef6` (696 lines). At current `linux-next`
tip `b7f38abd` the file is unchanged (no delta base→tip), so
every finding stands at tip. Review only — no fixes, no
merges.

Deduped against the comprehensive/laptop-pass reviews (the
same-uid `/run/thimsy/props` trust boundary — the rgb.* keys
and the `leds:` verb inherit it, not re-filed), the
audio-route test review (the copied `FakeServices` harness
shape, including its empty-`tempDir()` failure mode — same
harness, not re-filed), and the recurring PR #160 themes (no
per-suite count floor, one fixture shape, success without
verification). Items below are new instances in this file.

Evidence: full read of the subject, `core/LedEffects.{h,cpp}`,
`modules/Leds.{h,cpp}`, the leds device schema and its test
fixtures, and the session Makefile / `tests/run.sh` wiring,
all at base. Built the suite from a base extract with
ASan/UBSan (minimal link of the same sources, as with the
audio-route suite): **21/21 passed**. Twelve mutation probes
against the subject sources, each rebuilt and re-run:
**11/12 stayed green** (named below; the twelfth, removing
`setPower(true)`, went red through the multicolor fixture).
Two production behaviours were demonstrated with a probe
test appended to a copy of the suite (failed-write staleness
and flash-while-sleeping, findings 1–2). No device, real
sysfs LED class, or UART run.

## Architecture verdict

A strong suite for the pure half and the multicolor path.
Settings are pinned against Nano's row defaults (unset keys,
clamps, the mirror key, effect `"6"` reading as Follow),
brightness master/screen/floor composition is exact, all
five effects are sampled over a cycle, fades and the flash
timing are pinned at their boundaries, device.json refusals
are table-driven, and the module half runs the real
`ModuleHost` over a real `ConfigStore` with a fake sysfs and
a regular file for the UART — timer only while something
moves, screen-off darkening, sleep steps, serial
change-only frames. It runs in CI: the Makefile wildcards
`tests/*_test.cpp` into `make check`, which `tests/run.sh
linux` runs under host-tests.

The gaps are the fixture's two shapes. Every module test is
the same left/right multicolor pair at `max_brightness` 255
or the same 2+2 serial block with no power node, so the
third backend (`rgb-nodes`) is parsed but never driven, the
0–255→`max_brightness` scaling is identity in every fixture,
and serial+power (the shape the real H700 fixtures in
`linux/tests/fixtures/leds/` actually have) is never
composed. Failure is never presented at all: every sysfs
write succeeds and the UART is an append-only regular file,
so the module's write-failure handling — which records a
failed frame as shown — is invisible to the suite. And the
module's start state (screen already sleeping, a follow
colour already published) is never preset, only reached by
change.

## Findings (new / materially extended only)

### Medium

1. **A failed sysfs write is recorded as shown; the frame
   is never retried** (`modules/Leds.cpp:316-337` `output`,
   `:339-362` `writeMulticolor`, `:300-314`
   `sysfsWrite`/`setPower`; subject fixture `:158-190`).
   `sysfsWrite` logs once and returns nothing; `output` sets
   `shown_ = frame` and `written_ = ok`, where `ok` is only
   ever false for the serial backend. For multicolor and
   rgb-nodes a failed `multi_intensity`/`brightness` write
   leaves `written_` true, so the next identical frame hits
   the `frame == shown_` early return and the per-node skip,
   and the LED stays stale until the colour actually changes
   or `leds:refresh` is sent. `setPower` likewise sets
   `powerKnown_`/`powered_` whether or not the write landed,
   so a failed power-on is never re-attempted while frames
   stay lit. Probe-verified: with the left node's
   `multi_intensity` made unwritable, a colour change
   failed, the node was restored containing `STALE`, and
   re-applying the same colour left `STALE` in place. The
   serial path already models this correctly (`written_ =
   ok`, resend whole next change); the sysfs paths don't.
   No test presents a failing node — every fake sysfs write
   succeeds. Fix: propagate write success like the serial
   path (or clear `written_` on any sysfs failure), and add
   a fixture case with an unwritable node that recovers.

2. **`leds:flash` lights the LEDs while the screen is
   sleeping** (`modules/Leds.cpp:140-153` `onRequest`,
   `:259-265` `startFlash`, `:283-298` `render`;
   subject `StartSelectFlash` `:608-638`). The Start+Select
   key path guards on `screenOn_ && !asleep_`
   (`:156-161`), and `apply` cancels a running flash when
   the screen goes off — but the verb path has no screen
   check, `render` outputs the flash frame before the
   screen-off blank is consulted, and `schedule` arms the
   flash tick regardless of `awake`. Probe-verified: after
   `sys.thimsy.power.state=sleeping` (brightness 0, power
   node 0), `leds:flash` answered `ok` and left
   `multi_intensity=255 255 255`, `brightness=255`, power
   node 1. The header's "flashes whatever the RGB settings
   are (even with the LEDs off)" covers the RGB switches;
   nothing documents overriding screen-off/sleep, and the
   key path's guard says the opposite. Whoever can send the
   verb (the already-filed same-uid props boundary) can
   light the sticks in a doze; a legitimate caller racing a
   sleep step gets LEDs on in suspend's doorway. The test
   only flashes while awake. Fix: guard `startFlash` (or
   the verb) on `screenOn_ && !asleep_` like the key path,
   and pin flash-while-sleeping in the suite.

3. **The `rgb-nodes` backend is never driven, and
   `max_brightness` scaling is identity in every fixture**
   (`modules/Leds.cpp:364-378` `writeRgbNodes`, `:72-75`
   `onto`, `:216-243` `readHardware`; subject `:380-382`,
   `:158-190`). The backend is parsed (one node, size
   asserted) and then never started: mutation-verified,
   gutting `writeRgbNodes` to a no-op leaves 21/21 green —
   per-channel paths, per-channel `max_brightness`, and the
   per-channel change-skip are all unpresented. Separately,
   every fixture node has `max_brightness` 255 (the power
   node's 1 only exercises `setPower`'s on-value), so
   `onto()` can be replaced by the identity and stay green
   (mutation-verified): a node with max 100, or differing
   per-channel maxima, or a missing/invalid `max_brightness`
   falling back to 255, would regress silently. Same for
   `multi_index`: the fixture is always `green red blue`;
   deleting the missing-`multi_index` fallback to
   `color_order` stays green (mutation-verified), and a
   `white` channel (`-1`, pinned only in `parseMultiIndex`)
   is never written by the module. Fix: one rgb-nodes
   module test with unequal maxima, one multicolor node at
   max ≠ 255 with no `multi_index`.

4. **Start state is never preset: sleeping screen and a
   published follow colour at start are deletable**
   (`modules/Leds.cpp:122-138` `start`; subject
   `start()` `:158-177` presets settings keys only).
   Mutation-verified: forcing `screenOn_ = true` in
   `start` stays green — a session that starts (or restarts)
   while `sys.thimsy.power.state` is already `"sleeping"`
   would light the LEDs and keep them lit until the next
   power-state change, the exact state the sleep steps exist
   to prevent. Likewise discarding the stored follow colour
   at start stays green (dark until the sampler's next
   sample; brief at 6 fps, but the read is unpinned), and
   `startSelect_` initialisation is unpresented (chord
   already held at start). Fix: preset the three runtime
   keys in one start test each.

### Medium-low / low

- **Serial composition gaps** (subject `SerialFramesOnAChangeOnly`
  `:663-696`; `modules/Leds.cpp:380-431`). The serial
  fixture has no `power` node, but the real H700 fixtures
  (`linux/tests/fixtures/leds/*.json`) are serial+power with
  8 LEDs per zone: power-on-before-frame /
  power-off-after-dark ordering, and a frame at real zone
  sizes, are never composed. The UART is a regular file, so
  open failure, partial write / `EAGAIN` drop-and-resend,
  close-and-reopen on a hard error (mutation-verified:
  removing the `::close(fd_)` stays green), and termios/baud
  setup are all unpresented — the resend-whole-frame logic
  the header promises has no test that can fail it.
- **Deletable module behaviours** (each mutation-verified
  green): `stop()` darkening the LEDs (no test asserts
  anything after `host->stop()`); `leds:refresh` rewriting
  every LED (the verb is called mid-flash and only its
  `"ok"` is asserted — removing `written_ = false` stays
  green, so refresh-after-external-change, the recovery
  path for finding 1, is unpinned); Follow Screen's fade
  (`apply(ctx, true)` → `false` on the follow key stays
  green — the follow module test presets fade off, so
  CU-RGB-LED-6's sample-period fade is pinned only as the
  pure `fadeLengthMs` number); effect-cycle restart
  discipline (restarting the effect on *every* key change
  stays green — no test changes colour/speed mid-effect and
  checks phase continuity or restart).
- **`effect<N>.supported` only ever asserted as `"1"`**
  (`modules/Leds.cpp:246-255`; subject `:451`). A device
  where effects 3/4 are unsupported (one LED) never runs
  through the module, so writing `"1"` unconditionally
  stays green (mutation-verified) and Nano's chooser would
  offer Chase/Wave on a one-LED device; the
  write-only-when-different guard is likewise unobserved.
  The pure `effectsSupported` bits are pinned; their
  publication is not.
- **Settings dialect is one shape** (`core/LedEffects.cpp:34-61`,
  `:165-203`; subject `:240-285`). `effect: "off"`
  (`Mode::Off`, `lit()` false) is never presented, nor
  `"follow"` spelled out, `"02"`, `" 2 "`, or case variants
  of `control: "off"` (trimmed but case-sensitive) and the
  booleans. `intOf` is `strtod`: `"255.0"`, `"1e2"`,
  `"0x10"`, `"+5"` parse as numbers and `"5junk"`/`"nan"`
  read as the default — none presented, so the numeric
  contract Nano's sliders rely on is pinned only at
  clamp-high/clamp-low. An invalid custom colour falling
  back to a valid mirror (vs the empty-custom case pinned)
  is likewise unpresented.
- **Effect sampling is sparse at the edges** (subject
  `EachEffectOverACycle` `:322-360`). Rainbow Wave's
  direction is unpinned (reversing the spread stays green,
  mutation-verified — only LEDs 0 and 2 of 4 are asserted,
  and both are direction-symmetric); Breathe/Chase/Blink
  with split colours, effects under screen-scaling/floor
  (the effect settings all preset scale off), negative `t`
  / exact period wrap, and Blink's duty boundaries are
  unpresented. Chase's full stepping order and Rainbow's
  split offset are pinned exactly — the table just stops
  there.
- **device.json refusal table stops early** (subject
  `:388-411`; `modules/Leds.cpp:477-576`). Unpresented:
  three zones, empty `zones`, a lone `left` zone (accepted;
  split then silently does nothing), zones in right,left
  order (frame order follows the block; follow sides are by
  name — never composed), duplicate node paths across
  zones, `power` equal to an LED node, serial
  `checksum`/`checksum_from` malformations, count 65,
  wrong-typed `power`/`color_order`/`baud`. The authored
  blocks are correct today; the parser contract for a
  hand-edited or importer-generated one is pinned for
  twelve shapes only.
- **No count floor** (recurring theme, noted not re-filed):
  the Makefile sums `N tests, M failed` across suites with
  no per-suite minimum, so deleting a whole scenario from
  this file stays green in CI.

## Cleared

- Settings defaults and clamps as Nano's rows read them:
  unset keys, speed/brightness/fade-fps clamping, panel
  brightness floor of 1, mirror-key fallback, unknown
  effect reading as Follow, enable/control off spellings
  presented.
- Brightness composition: master, screen scaling, min-led
  floor with hue kept and never above the master, black
  staying black.
- Layout/effects-offered bits for two-sided, one-LED, and
  empty layouts; split-colour fallback per side; Follow
  parsing (one colour, two colours with mean, malformed
  shapes) and its not-dimmed-again contract.
- All five effects over a cycle at sampled points, speed→
  period endpoints, fade interpolation/endpoints/no-op
  cases, flash timing boundaries including negative `t`.
- Serial frame encoding: header/trailer, channel orders,
  sum8/xor8/none checksums with `checksum_from`, and
  change-only sending with one all-dark frame on disable.
- Module wiring: declarations route (persist and runtime
  keys reach the module), timer armed only while an effect
  runs / a fade plays / a flash plays and cancelled at
  rest, screen-off darkening and relight, sleep steps
  darkening and rewriting every LED on wake, Start+Select
  edge (not level) triggering, verb error shape.
- The suite passes sanitized (ASan/UBSan, leak detection)
  21/21 from a base extract and is wired into CI through
  the wildcard + `tests/run.sh linux`.

## Refactors, in leverage order

1. Present failure: an unwritable sysfs node that recovers
   (finding 1) and a serial device that fails to open /
   short-writes, asserting the frame is resent whole on the
   next change. Propagate sysfs write success into
   `written_`/`powerKnown_` the way the serial path already
   does.
2. Guard the flash verb on screen state like the key path,
   and pin flash-while-sleeping plus preset start state
   (sleeping, follow colour published, chord held).
3. Drive the third backend and non-255 hardware: one
   rgb-nodes module test with unequal per-channel maxima,
   one multicolor node at max ≠ 255 without `multi_index`,
   and the serial fixture with its power node at 8+8.
4. Pin the deletable arms: `stop()` darkening,
   `leds:refresh` rewriting after an external change,
   Follow fade at module level, effect phase across
   colour/speed changes, unsupported-effect `"0"`
   publication on a one-LED device.
5. Complete the dialect tables: `effect: "off"`, numeric
   spellings `strtod` accepts/refuses, invalid-custom →
   mirror fallback, and the remaining device.json refusal
   shapes (zone count/order, checksum fields, count cap).

## Gaps

- Built from a base extract with a minimal link; the full
  session `make check` (all suites + E2E) was not run here,
  though CI wiring was verified by reading.
- Mutation probes covered twelve named arms; no exhaustive
  mutation pass. Findings 1–2 are probe-demonstrated
  behaviours, not just deletable code.
- No device run: real multicolor `multi_index` contents,
  `max_brightness` values, the H700 MCU's UART protocol
  (still Phase 0 placeholders in the fixtures), and kernel
  scaling of `multi_intensity` by `brightness` are as the
  headers describe, not observed.
- Nano's side of the contract (the RGB rows writing these
  keys, the follow sampler, the effect chooser reading
  `.supported`) was read only through the headers and
  comments, not reviewed here.
