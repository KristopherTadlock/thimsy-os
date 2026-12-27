# Adversarial review: `linux/src/thimsy-session/src/core/LedEffects.cpp`

Date: 2026-12-24. Queue base: `373eaef6` (440 lines). Current
`origin/linux-next` tip when checked: `e3bf46149`; the file is
byte-identical there, so every finding stands at tip. Review only; no
fixes, no merges.

Evidence: read the file and `core/LedEffects.h`, the caller
(`modules/Leds.cpp`), `tests/leds_test.cpp`'s pure-half cases, and the
Follow sampler's brightness path (`nano/NanoRgbFollow.h`,
`nano/GammaRgbProcess.h`). Probe-verified by compiling the base file
with a small driver under ASan/UBSan in
`~/workspace/projects/led-effects-extract/` (numeric parsing, dialect
shapes, mirror fallback, non-finite colour inputs, one-LED Chase,
names/counts mismatch, fade before its start, master×panel
composition); extract removed after posting.

Dedupe: the `leds_test.cpp` review already filed the settings dialect
being presented in one shape (including `control` case-sensitivity and
`intOf`'s `strtod` spellings as unpresented), the invalid-custom →
mirror fallback as unpresented, and sparse effect sampling; the
`modules/Leds.cpp` review filed the parser/schema and sequencing
shapes. Those are cited, not re-raised except where the subject
behaviour itself is the finding. New material is this file's own
layout identity, brightness composition against the sampler, numeric
range handling, and time/identity edges.

## Verdict

The centre is right: a pure, clock-free colour core — settings read
once into a struct with Nano's row defaults, hex/HSV/scale helpers,
zone colours with split fallbacks, a brightness floor that never lifts
a colour above the master level, Follow colours shown as published,
five effects as functions of phase, fades as interpolation, and the
Start+Select flash as a pure timing predicate. The weaknesses are at
the joins: the `Layout`'s two parallel vectors are trusted to agree
(and one reader doesn't check), the brightness composition here is
not the composition the Follow sampler applies (so modes disagree
about what the same settings mean), numeric parsing clamps in-range
values but defaults out-of-range ones, and several identity checks
(supported effects, dialect spellings, mirror vs custom) resolve
silently to a different state than the one named.

## Findings

### Medium-high

1. **`steadyFrame` Follow reads `zoneNames[z]` unchecked when the
   layout's names and counts disagree** (`:293-300`, with
   `Layout::total`/`zoneOf` `:215-230`). `total()` and `zoneOf()`
   walk `zoneCounts`; `hasSides()` and the Follow branch walk
   `zoneNames`. Nothing in the struct or this file requires the two
   vectors to have the same length. A layout with names
   `{"left","right"}` and counts `{1,1,3}` has total 5, `hasSides()`
   true, and LEDs 2–4 map to zone 2, so the Follow branch reads
   `zoneNames[2]` out of bounds (probe: frame of 5 returned, the
   extra LEDs taking the mean colour by accident of whatever string
   object was read). `zoneColour` (`:247`) and `isRightSide`
   (`:76-79`) both bounds-check the same index; this is the one
   reader that doesn't. The module's parser builds the vectors in
   lockstep today, so this is a contract hole rather than a shipped
   crash — but the pure core is the thing other callers/tests build
   layouts for, and `total()`'s own overflow (counts summing past
   `INT_MAX` is signed-overflow UB before `blank()` allocates) is
   the same unvalidated-identity shape. Fix: one vector of
   `{name,count}` zones, or validate equal lengths/total in
   `blank()`/`steadyFrame`, and bounds-check here like the siblings.

2. **The brightness composition here is not the sampler's, so Solid/
   effects and Follow Screen disagree under the same settings**
   (`applyBrightness` `:257-270`, Follow passthrough `:293-305`,
   header `:28-30`). The header's justification for showing Follow
   colours as published is that the sampler "already boosted and
   dimmed" them. But the sampler's scale-with-brightness path
   (`GammaRgbProcess.h` `postBrightness`) applies the panel level
   and the floor and never the master `led_brightness`, while
   `applyBrightness` here multiplies master × panel. Probe: master
   128, panel 128, white → Solid `#404040` (quarter level); the same
   settings in Follow publish at panel-only dimming (`#808080`
   before boost/floor), twice as bright. The unset-key defaults
   also split: this file reads `scale_with_brightness` unset as on
   (Nano's row default), the sampler reads it unset as off
   (`NanoRgbFollow.h` `readParams`), so with the key unset Solid
   follows the panel and Follow does not. The floor differs too:
   here it is capped by the master ceiling; the sampler's floor can
   lift above it, and its low-panel override forces `1,1,1` where
   this file floors at `minLed`. None of this is visible from either
   file alone; the join is where "the master level" stops being
   master. Fix: one composition — either the sampler publishes
   undimmed and this file applies brightness to Follow too, or the
   sampler applies master×panel with the same defaults/floor and
   this file documents that contract by name.

3. **Out-of-range numbers default instead of clamping, and the
   numeric dialect is `strtod`'s, not the sliders'** (`intOf`
   `:34-43`). The header promises "out-of-range numbers are clamped,
   unreadable ones read as the default", but `errno` from `strtod`
   makes the largest inputs unreadable: probe-verified
   `effect_speed="1e999"` and `"-1e999"` both read as the default 10
   (not 255/0), and `"1e-999"` (underflow) also defaults instead of
   reading 0. Meanwhile `"0x10"` reads 16 (hex float), `"10.5"`
   rounds to 11 despite the comment's "read up to [the decimal
   point]", and parsing is locale-dependent (`strtod` in a
   comma-decimal locale rejects `"10.5"` whole). The leds_test
   review filed these spellings as unpresented; the subject point
   is that clamp-vs-default flips exactly at the extremes a
   hand-edited or imported value is most likely to overshoot, so
   `led_brightness="999999999999999999999"` (clamps 255) and
   `"1e999"` (defaults 255 — same here) diverge where the default
   is not the clamp end: speed, fade fps, panel brightness. Fix:
   parse as a bounded decimal (optional sign, digits, optional
   fraction truncated as the comment says), clamp by magnitude
   before conversion, reject hex/scientific spellings the rows
   never write.

4. **A persisted effect the device cannot show still runs**
   (`readSettings` `:178-181`, `animated` `:208-210`,
   `effectsSupported` `:238-244`). `effectsSupported` withholds
   Chase (4) and Rainbow Wave (3) below two LEDs, and the module
   publishes that so Nano's chooser won't offer them — but nothing
   on the read side consults it. Probe: one-LED layout,
   `effect="4"` → `animated()` true and `effectFrame` lights the
   single LED solid (Chase with nowhere to chase); `"3"` runs a
   one-LED rainbow. A value persisted on a multi-LED device (or
   imported/hand-set) therefore runs an effect the same file says
   the device cannot show, with a timer armed for a static frame.
   Fix: `animated`/`effectFrame` take the layout's supported bits,
   or `readSettings` is given the layout and folds unsupported
   effects to the chooser's fallback.

### Medium

5. **Dialect spellings resolve to a different state than named,
   silently** (`boolOf` `:46-55`, `readSettings` `:165-181`).
   Probe: `rgb.enable="off"` reads enabled (only `"0"`/`"false"`
   turn it off; `"off"` is the *control* key's dialect), 
   `gammargb.control="OFF"` reads not-off (trimmed but
   case-sensitive, unlike `boolOf`), and `rgb.effect="NONE"` reads
   Follow — the unknown-value fallback — so a case variant of Solid
   becomes Follow Screen. `effect="02"` likewise becomes Follow.
   The leds_test review noted the case shapes as unpresented; as
   subject behaviour, three keys in one settings block accept three
   different boolean/effect dialects, and every miss lands on a
   lit, animated state rather than refusing. Fix: one normalisation
   (trim + case-fold) for all enum/boolean keys, `"off"`/`"on"`
   accepted where the sibling key uses them.

6. **A malformed custom colour resurrects the mirror, contrary to
   the documented contract** (`:190-196`, header `:21-22`). The
   header says the mirror `rgb_hex` is "read when the first is
   unset"; the code reads it whenever the custom value fails to
   parse, including present-but-garbage. Probe:
   `rgb_hex_custom="garbage"`, `rgb_hex="#112233"` → primary
   `#112233`. On Android the mirror is also the Follow sampler's
   output key, so an imported/corrupted custom value can resurrect
   a stale sampled colour as the Solid colour instead of the
   documented white default. (Filed as unpresented in the
   leds_test review; the contract divergence is the subject
   finding.) The same shape in miniature: invalid left/right
   colours fall back to primary with no signal, so a typo'd Left
   Colour silently shows the primary on both sides. Fix: mirror
   only when custom is empty; malformed-but-present reads as the
   default (or is surfaced), matching the header.

7. **`Fade` is active before it starts, and effect time wraps
   before zero** (`Fade::active` in the header, `Fade::at`
   `:395-408`, `phaseOf` `:68-73`). `active(now)` is
   `now < start_ + length_`, true for any `now` before the start;
   probe: a fade starting at 1000 is `active(0)` and `at(0)`
   returns the from-frame. A caller arming its timer from
   `active()` (the module does) wakes for a fade that hasn't begun,
   and a clock step backwards holds the from-frame indefinitely
   rather than snapping to target. Symmetrically, `effectFrame`
   with negative `t` wraps phase into the cycle (a start time in
   the future shows a mid-cycle frame), while `flashOn` treats
   negative as dark — two time contracts in one file. `start_ +
   length_` also overflows signed `Ms` for a start near `kNever`.
   Fix: `active` requires `start_ <= now`, `at` before start
   returns target (or from, but consistently with `flashOn`), and
   clamp negative effect time to 0.

8. **Non-finite colour inputs produce colours, not black**
   (`hsv` `:128-152`, `scaled` `:154-161`, `clampByte` `:62-66`).
   Probe: `hsv(NaN,1,1)` and `hsv(inf,1,1)` both return pure red
   (`fmod` NaN falls through every hue branch to the last, and
   `clampByte(NaN)` is 0 only for the NaN channel);
   `scaled(c, inf)` saturates every non-zero channel to 255. The
   header promises hue "any value; wrapped" and scale factor
   "0-1" — neither holds at the non-finite edge, and the failure
   mode is a lit LED rather than a dark one. Internal callers pass
   finite values today; this is the pure core's contract for the
   next caller. Fix: reject non-finite hue/factor to black at the
   top of `hsv`/`scaled`.

9. **Settings are read as 18 independent gets, so one
   `readSettings` can mix generations** (`:164-203`). Each key is
   fetched separately from a live store; a writer updating effect +
   colour + brightness together (Nano's colour row writes custom,
   mirror, `led_brightness` and `scale_with_brightness` in
   sequence) can be observed mid-sequence, producing one frame
   from a combination nobody set. The module re-reads on every
   watched-key change, so the mixed frame is transient — but it is
   also the frame a fade then starts from. This is the recurring
   snapshot-identity theme; noted here because the pure core's
   `Getter` seam makes a consistent snapshot impossible to even
   express. Fix: snapshot getter (one store read, many keys) at
   the module seam.

### Medium-low

10. **`parseHex` dereferences `out` without a null check, and the
    trim set is a subset of whitespace** (`:24-30`, `:105-119`).
    A valid colour with `out == nullptr` crashes instead of
    returning false; the header's "*out untouched otherwise"
    invites exactly that probe shape. `trim` strips space/tab/CR/LF
    only, so a value padded with vertical tab/form feed (or a
    non-breaking space from a hand edit) fails hex and boolean
    parsing whole. Eight-digit `#RRGGBBAA` and three-digit
    shorthand are rejected into the mirror/default fallback of
    finding 6 rather than being read or refused distinctly.

11. **Fade/fps settings promise rates the tick cannot deliver**
    (`fadeStepMs` `:383-386`, `fadeLengthMs` `:388-392`).
    `fade.fps` is clamped 10–240 but the step is floored at the
    40 ms tick, so every value above 25 is the same 25 Hz fade;
    Follow fades last one sample period, which at `rgb.fps=60` is
    16 ms — shorter than one tick, so the fade completes before it
    is ever sampled and the colour snaps. The settings rows offer
    both ranges without the file noting where they saturate.

12. **Breathe defeats the floor; Blink aliases at high speed**
    (`:341-348`, `:364-373`). Breathe scales the
    brightness-applied colour by the cycle level, so the
    `min_led_brightness` floor the user set is crossed every cycle
    down to black — arguably the effect, but it means the floor is
    a Solid/Rainbow guarantee only, undocumented. Blink at speed
    255 has a 59 ms on-window sampled by a 40 ms tick, so
    consecutive cycles show uneven on/off counts. Chase/Wave ignore
    split zones (Wave's hue is by global index, so unequal zones
    split the circle unevenly; Rainbow is the only split-aware
    effect).

## Cleared

- `effectSupportedKey` bounds and literal keys (inventory-visible)
  are exact; `toHex`/`parseHex` round-trip for `#RRGGBB` either
  case; `parseFollow` refuses empty, three-colour and half-broken
  pairs whole rather than showing one side; the mean colour rounds
  half up consistently.
- `applyBrightness`'s floor never exceeds the master ceiling and
  black stays black; master 0 is dark regardless of floor.
- `zoneColour`/`isRightSide` bounds-check zone indices (the
  contrast that makes finding 1 a finding); duplicate zone names
  resolve by name consistently in solid/follow/rainbow.
- Effect phase wraps correctly for large positive `t`; Chase's
  index is clamped inside the frame; Wave's seam is one step.
- `flashOn` boundaries (120/100/120) are exact and negative-safe.

## Gaps

Probe-compiled base extract only; no device, sysfs LED class, serial
MCU or real sampler run, so finding 2's brightness divergence is
from the two compositions as written, not measured on hardware, and
whether Nano's rows can actually persist the dialect/out-of-range
shapes in findings 3/5/6 is assessed from the writers in tree, not
a corpus of imported settings. Layout mismatch (finding 1) is by
construction — the shipped parser builds names/counts in lockstep.
Tip assessed by diff (empty); suite not re-run at tip.
