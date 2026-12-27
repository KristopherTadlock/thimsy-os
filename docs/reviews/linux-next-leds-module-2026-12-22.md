# Adversarial review: `linux/src/thimsy-session/src/modules/Leds.cpp`

Queue base `373eaef6` (629 lines). At current `linux-next`
tip `14b93135d` the file is unchanged (no delta base→tip), so
every finding stands at tip. Review only — no fixes, no
merges.

Deduped against the `leds_test.cpp` review, which already
filed the two headline subject behaviours found through the
suite (a failed sysfs write recorded as shown and never
retried, `leds:flash` lighting the LEDs while the screen is
sleeping) plus the unpresented rgb-nodes/scaling/serial+power
compositions; and against the comprehensive/laptop-pass
reviews (the same-uid `/run/thimsy/props` trust boundary the
rgb.* keys and the `leds:` verb inherit). Items below are
new subject-level findings in this file.

Evidence: full read of the subject, `modules/Leds.h`,
`core/LedEffects.h` (keys, layout, fade/flash contracts),
`linux/schema/device.d/leds.schema.json`, and the H700
serial+power fixtures, all at base/tip (identical). Static
review only: an execution-risk notice on the local checkout
limited this pass to plain-text reading; nothing was built
or run, and no device, real sysfs LED class, or UART was
observed. Behavioural claims are by construction from the
named code paths.

## Architecture verdict

The shape is right and unusually disciplined for a hardware
module. The pure half (`core/LedEffects`) owns what each LED
shows; this file owns declarations, the timer, and three
backends (multicolor, rgb-nodes, serial) behind one
`output(frame)` seam with change-only writes. Every key
`readSettings` reads is watched, the effect cycle restarts
only on mode/effect/speed change, fades start from the
currently shown frame, the timer is armed only while
something moves, sleep steps darken before suspend and
rewrite on wake, and the serial path models a failed frame
correctly (`written_ = ok`, resent whole on the next
change). The device.json parser refuses the shapes it knows
(plain-LED list, pending, unknown backend, bad zone names,
duplicate zone names, `all` with a sibling, out-of-range
serial count/baud/checksum).

The weaknesses are at the seams the parser and the power
sequencing don't model: the parser enforces far less than
the schema it sits under, the serial+power composition (the
real H700 shape) sequences a GPIO against a UART byte stream
as if both were instantaneous, and nothing in the module
ever retries, re-reads, or re-asserts — a transient failure
at start is a permanent state until a key happens to change.

## Findings (new / materially extended only)

### Medium-high

1. **Serial+power sequencing treats the UART as
   instantaneous: the dark frame can be powered off before
   it is transmitted, and the first lit frame can be sent
   to an MCU that has not booted** (`output` `:344-361`,
   `setPower` `:337-342`, `writeSerial` `:425-450`). For a
   lit frame, `output` writes the power node's brightness,
   then immediately writes the frame to the UART; for a
   dark frame it writes the frame, then immediately cuts
   power. `::write` on the non-blocking tty returns when
   the bytes are queued, not transmitted — a 16-LED frame
   at the fixtures' 115200 baud is ~48 bytes, ~4 ms on the
   wire — and there is no `tcdrain`/`tcflush` anywhere in
   the session. So on the H700 shape (serial + `power:
   /sys/class/leds/rgb:kbd_backlight`, the only real
   fixtures in tree) turning the LEDs off can cut the MCU's
   supply while the dark frame is still in the tty buffer:
   the controller never receives it, and whether the sticks
   go dark depends on what the unpowered MCU's outputs do.
   The mirror image on turn-on: the frame is written in the
   same instant the supply is raised, with no boot delay
   and no resend — `written_` is set true on a successful
   queueing, so a steady colour lost to a booting MCU stays
   lost until the colour changes or `leds:refresh` is sent.
   The same gap applies to the pre-suspend darkening
   (`onSleepStep` `:186-203`, whose comment assumes "one
   UART frame: well under a second"): an `EAGAIN`-dropped
   or still-queued dark frame is never drained or retried
   before the suspend, so the sticks can stay lit through
   it. Fix: `tcdrain` (bounded) before cutting power and
   before the sleep step returns, and either a power-on
   settle delay or a scheduled resend of the first frame
   after power-on.

### Medium

2. **The parser enforces far less than
   `leds.schema.json`, and the session never re-validates**
   (`parseLedDevice` `:505-598`, `isSysPath`/`isDevPath`
   `:31-39`, `bytesOf` `:41-50`). The schema restricts nodes
   and power to `^/sys/class/leds/[^/]+$`, zones to 64 LEDs
   with unique node paths, header/trailer to 16 bytes, and
   forbids unknown fields (`additionalProperties: false`).
   The runtime parser accepts any `/sys/…` path without a
   `..` substring (so `/sys/` itself, a trailing-slash
   directory, or another subsystem's node with a
   `brightness` attribute — the root session then writes
   `brightness`/`multi_intensity` under it), any `/dev/…`
   path (opened `O_WRONLY` following symlinks, no
   `O_NOFOLLOW`), unbounded multicolor/rgb-nodes zone sizes
   (only the serial count is capped at 64), unbounded
   header/trailer byte lists, duplicate node paths across
   zones, `power` naming one of the LED nodes themselves
   (power and colour writes then fight over one
   `brightness`), and unknown/misspelt fields silently
   (`"powr"`, `"colour_order"` read as absent — the module
   runs with defaults instead of refusing). device.json is
   schema-validated at import/build time, but the session
   reads `/usr/share/thimsy/device.json` as-is, so a
   hand-edited or importer-bugged block is driven as
   written rather than refused with the parser's otherwise
   careful `why`. The duplicate/power-alias shapes were
   noted as unpresented in the leds_test review; the
   subject accepts them. Fix: enforce the schema's class-
   node pattern, caps, uniqueness, and field set in
   `parseLedDevice`, or validate the block against the
   schema at load.

3. **Nothing retries: a transient failure at start is
   permanent until a key changes** (`start` `:108-128`,
   `schedule` `:312-324`, `apply` `:268-292`,
   `readHardware` `:221-248`). If the serial device does
   not exist yet when the module starts (driver probe
   ordering), the first lit frame fails to open,
   `written_` is correctly false — but `schedule` arms the
   timer only for animation/fade/flash, so a steady colour
   is never resent when the device appears seconds later;
   the LEDs stay dark until a settings key changes or
   `leds:refresh` arrives. The sysfs side is the same
   shape one level down: `max_brightness` and `multi_index`
   are read once in `start` ("device facts"), so a node
   that appears late, or a driver that rebinds, leaves the
   module writing the fallback max (255) and the
   `color_order` fallback forever — `leds:refresh` rereads
   settings only, never the hardware facts, so even the
   recovery verb cannot heal it. `start` also returns true
   however the first output went, and `markEffects`
   publishes the effects as supported regardless, so
   nothing upstream can tell a driving module from a dark
   one. (The failed-sysfs-write-recorded-as-shown half is
   already filed; this is the missing retry/re-read around
   it.) Fix: a bounded retry tick while `!written_` or the
   serial fd is closed with a lit frame pending, and
   re-read hardware facts on `leds:refresh`.

4. **A partial serial frame desynchronises the stream with
   no resync** (`writeSerial` `:425-450`). On `EAGAIN` the
   rest of the frame is dropped and the comment promises
   "the next change sends a whole one" — but the bytes
   already written stay in the stream, so for a
   fixed-length protocol with an empty header (exactly the
   fixture shape: `header: []`, `checksum: "none"`,
   `trailer: []`) every subsequent frame is shifted by the
   truncated prefix and the MCU parses colour bytes as
   frame starts indefinitely; there is no `tcflush` on the
   error path, on close/reopen, or before the resent frame,
   and a hard error closes the fd without draining what
   was queued. Whether the real H700 protocol has a sync
   header is a Phase 0 unknown (TODO.md RGB-LED), which is
   precisely when the transport should not assume one.
   Fix: flush the tty on a dropped/failed frame (and on
   reopen) so the resent frame starts a clean stream, or
   require a sync header in the schema for serial blocks.

### Medium-low / low

- **Termios setup failures are silent and partial**
  (`openSerial` `:400-423`): if `tcgetattr` fails on a tty
  the module writes frames with whatever line discipline
  is already set and logs nothing; `cfsetispeed`/
  `cfsetospeed` return values are ignored, so an
  unsupported rate is indistinguishable from success.
  `failed_` also never clears: `writeError` logs each
  `what` once for the life of the module, so a device that
  fails, recovers, and fails again is silent the second
  time.
- **Power-state reading fails open** (`start` `:108-128`,
  `onKeyChanged` `:157-179`): any value other than exactly
  `"sleeping"` — unset, empty, a future state name — reads
  as screen-on and lights the LEDs. The key's contract is
  `"sleeping"`/`"awake"` today; the module has no
  unknown-state arm.
- **External changes are never re-asserted**
  (`writeMulticolor` `:363-385`, `writeRgbNodes`
  `:387-398`): brightness is written only on the
  dark→lit edge and per-channel values only when the
  frame changes, so another writer (a kernel trigger, the
  vendor daemon in a dual-boot path, a debug shell)
  zeroing a node's brightness leaves the sticks dark
  under a module that believes they are lit, until the
  colour changes or `leds:refresh`. Change-only writing is
  the right default; the gap is that nothing periodic or
  on-wake re-asserts the lit state (wake does, via
  `written_ = false` — a plain screen-on after doze does
  not go through the sleep steps).
- **`multi_index` is trusted as-read** (`readHardware`
  `:221-248`, `parseMultiIndex` `:489-503`): a node whose
  `multi_index` lists only some colours (or only `white`,
  parsed to `-1` and written as 0) gets intensities for
  exactly those channels and brightness at max — a wrong
  colour or a lit-but-black node, with no length/colour
  sanity check against the three channels the frame
  carries. Real kernel nodes are well-formed; the fallback
  exists for a missing file but not a malformed one.
- **Parser type edges** (`parseLedDevice` `:505-598`):
  `baud` is cast from `int64_t` to `int` before the
  `baudConstant` check, so a value congruent to a valid
  rate mod 2^32 is accepted as that rate; `header`/
  `trailer`/`power`/`color_order` given as JSON null read
  as absent (the schema rejects null); `checksum_from`
  without a checksum is accepted and ignored. All are
  schema-invalid inputs the runtime drives anyway —
  instances of finding 2, listed for the fix.
- **Effect phase jumps across a doze** (`apply`/`render`
  `:268-310`): `effectStart_` is not rebased when the
  screen goes off and back on outside the sleep steps, so
  an effect resumes at the phase for the elapsed
  `CLOCK_MONOTONIC` time rather than where it froze.
  Suspend itself is excluded by the monotonic clock; a
  long screen-off doze is not. Cosmetic, but the fade path
  beside it does restart from the shown frame.

## Cleared

- Declaration completeness: every key `readSettings` reads
  (enable, control, effect, speed, brightness, min-led,
  scale, split, colour-split, primary/custom, left/right,
  fade/fade-fps, follow-fps, start-select-led, panel
  brightness) plus follow, start-select, and power-state
  is watched; the module's own `effect<N>.supported` writes
  are not watched back (the `.supported` guard in
  `onKeyChanged` is belt-and-braces).
- Effect-cycle discipline: the cycle restarts only when
  mode/effect/speed change (`effectKey`), other settings
  changes keep phase; fades start from the last shown
  frame and are skipped for animated modes and on wake.
- Timer discipline: armed only while flashing, animating,
  or fading, at `kTickMs`/`fadeStepMs`, cancelled at rest
  and on screen-off/sleep/stop.
- Change-only output with the serial failure arm modelled
  correctly (`written_ = ok`, whole frame resent next
  change); multicolor intensities written before brightness
  so a node turns on showing the new colour; `onto()`
  rounding and the `max_brightness` cap (2^20) keep the
  arithmetic in range.
- Parser refusals that do exist: plain-LED list, pending
  block, unknown backend, zone name/count/duplicate/`all`
  rules, serial baud/checksum/`checksum_from` bounds,
  `color_order` permutation check, byte-list range check.
- Sleep/wake composition: pre-suspend darkens and cancels,
  post-wake forces a full rewrite (`written_ = false`) and
  does not depend on hearing a power-state change that
  will not come; `stop()` darkens and closes the UART.
- `encodeSerialFrame` checksum coverage (`checksum_from`
  clamped into the header) and channel-order fallback;
  `channelOrder`/`parseMultiIndex` token handling.

## Refactors, in leverage order

1. Sequence serial power honestly: bounded `tcdrain`
   before power-off and before the pre-suspend step
   returns; a settle delay or scheduled resend after
   power-on so the first frame survives MCU boot.
2. Make `parseLedDevice` enforce the schema it sits under
   (class-node pattern, 64-LED caps, unique nodes, power
   not aliasing a node, 16-byte header/trailer, no unknown
   fields), refusing with `why` instead of driving a
   malformed block.
3. Add the missing retry: a bounded tick while a lit frame
   is unwritten or the serial device is unopened, and
   re-read `max_brightness`/`multi_index` on
   `leds:refresh`.
4. Flush the tty on a dropped/failed serial frame and on
   reopen so a resent frame starts a clean stream; log
   termios failures and clear `failed_` on success.

## Gaps

- Static review only (execution-risk notice on the local
  checkout): nothing built or run; the leds_test suite's
  21/21 sanitized pass and its probe results are the prior
  review's evidence, not re-run here.
- No device run: whether the H700 MCU actually loses the
  dark frame on power-cut, its boot time after the supply
  GPIO rises, and whether its protocol has a sync header
  are Phase 0 unknowns — findings 1 and 4 are stated for
  the fixture shape (serial+power, empty header, no
  checksum) the tree currently carries.
- Kernel LED-class behaviour (brightness above
  `max_brightness`, `multi_intensity` scaling, trigger
  interaction) as the headers describe, not observed.
- Nano's side (RGB rows, follow sampler, effect chooser)
  read only through `LedEffects.h`/`Leds.h` contracts.
