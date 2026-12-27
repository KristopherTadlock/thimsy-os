# Adversarial review: `nano/NanoMonitorPolicy.cpp`

Queue base `373eaef6` (523 lines). At linux-next tip `3f3bc53d` the file,
its header and its unit test are byte-identical to base, so every finding
below stands at tip. Review only — no fixes. Deduped against the
`monitormodes_test.cpp`, `NanoMenuMonitorMode.cpp`,
`NanoDisplayTarget_test.cpp` and `display_route_test.cpp` reviews: the
one-connector/one-EDID fixture, the self-oracled store/EDID paths, the
invalid-EDID identity branch and the menu's trial dialog are cited where
they interact, not re-raised.

Evidence: the unit suite built from a base extract under ASan/UBSan
(in-tree gtest stand-in, the checked-in fixture): **8/8 passed**, including
`MatchesNano144Rules` over the 3,394 generated cases. The edge claims
below were probe-verified against the same extract unless noted.

## Verdict

The shape is right, and the centre is unusually well pinned: one pure
TU in `[core]` holding the whole monitor-mode policy — listed/offered,
Auto's eight steps, trial/stored/Auto precedence, `try` refusals, the
store with its applying/crash-keep markers, EDID facts and the monitor
key, and the `list`/`trial` text — ported line for line from nano-144's
Java and held to it by 3,394 generated cases plus the owner's two real
EDIDs. The weaknesses are at the joins the generated cases do not
reach: a rate tolerance that crosses the Dual Screen floor, a native
crop that makes a common native size unmatchable, an EDID identity
taken from fields that vary between units of one model, and a store
format that silently drops what it does not know. Several of those are
Java parity, codified in the fixture; they are filed where the Linux
caller makes them bite differently, and marked as parity where it does
not.

## Medium-high

### 1. The 0.5 Hz match tolerance crosses the Dual Screen floor

`monitorMode` checks `offered()` on the trial/stored mode as written,
then `find()` returns the nearest listed mode within 0.5 Hz — which
need not itself be offered. Probe-verified: in Dual Screen, a stored
`1920x1080@49.5` (offered, at the `kMinDualHz - 0.5` edge) over modes
`49.1` and `60` is held at the **49.1 Hz** mode, `why=user`, although
`offered(49.1, dual)` is false and `tryRefusal` would refuse it as
"below 50 Hz in Dual Screen". The mirror also holds: a stored 49.4
over a single 49.8 mode is refused and Auto runs, although the mode it
names is offered. The trial path has the same shape one step earlier:
`tryRefusal` passes a want of 49.5, the holder replaces it with the
found 49.1 mode, and `monitorMode` then declines to hold its own trial
because the found mode is not offered — the trial fails verify against
a mode that was never applied. The tolerance exists for DisplayPort
whole-number rates (59.94 reads 60); at the one boundary where the
policy has a floor, it is applied to the wrong side of it. The
generated `held` cases sample stored rates around the floor, but
always against a mode list whose nearest match stays on the same side.

### 2. `nativeSize` crops 1366x768 to a size no mode has

Any native wider than 16:9 is cropped to `height * 16 / 9`, truncating.
For the common 1366x768 panel that is 1365x768 (the fixture and the
unit test both pin it), and the native step then looks for an exact
1365x768 mode, which no monitor lists. Probe-verified: with modes
1366x768@60 and 1920x1080@60 and native 1366x768, Auto returns the
1080p mode (step 1 beats the lower-size step), not the native one —
the exact outcome the native step exists to prevent, on the one size
where the crop is a rounding artefact rather than an ultrawide
correction (3440x1440 to 2560x1440 and 2560x1080 to 1920x1080 land on
real modes). The same one-pixel miss applies to any native whose
16:9 crop truncates (1920x1079 to 1918, and so on), and a short wide
native crops below the listed floor entirely (1920x200 to 355x200),
where the native step silently does nothing. Rounding to nearest, or
accepting the uncropped size when it is within a pixel of 16:9, would
keep the ultrawide behaviour and match the panel.

### 3. The monitor key is built from fields that vary within one model

`monitorKey` hashes PnP, product id, model year and the name
descriptor, truncated to 64 bits. The header says the key is "the same
for every monitor of one model", and the serial is rightly left out —
but the name and year are unit/firmware facts, not model facts.
Probe-verified on the owner's EDID: the same monitor with the model
year byte set (week `0xff`, year 2025) keys differently from the same
EDID without it, and a name descriptor with leading spaces keys
differently from the trimmed name (only trailing spaces are trimmed;
non-printable bytes become `?`, so two names differing only there
collide instead). A firmware update that changes the name string, or
two production runs where one reports a model year and the other a
manufacture week, silently orphan the stored mode, the applying
marker and the `nonative` flag under the old key — and the orphaned
entries are never pruned, so the store grows a dead row per identity
the monitor has ever presented. Product id 0 is accepted as an
identity (the owner's TV), so every product-0 monitor of one maker
with one name shares a key and a stored mode. The 64-bit truncation
and the newline-joined fields are safe on the EDID path (letters,
decimal, sanitised name) but not in the public function: probe-verified
`("A\nB","C")` and `("A","B\nC")` produce the same key, and either
field alone produces a key although the header says "" without a PnP
id *and* a product id (the fixture pins that parity; the Linux caller
only reaches it with both).

### 4. `parseEdid` accepts any version and any extension, and rejects on the first timing

Only the header, the base-block checksum and three maker letters are
checked. Probe-verified: version bytes 9.9, an extension count of 5
with only 128 bytes present, and 256 bytes whose extension block is
all zeros all parse, with the key and native size taken from the base
block alone. That is the documented scope ("what the base block
gives"), but nothing distinguishes a base block whose preferred timing
lives in a CTA extension, and the native size is whatever the first
detailed timing says even when blanking is zero or the pixel clock is
the maximum encodable (probe: 2560x1440 at a claimed 162.69 Hz, and
65.51 Hz with zero blanking — `hz` is unused by the Linux caller, but
the width/height from the same timing are the native size Auto trusts,
with no plausibility check against the listed bounds). In the other
direction, a first detailed timing with zero active size returns
false for the whole EDID even when a later descriptor holds a valid
timing (probe-verified), although the loop already looks past display
descriptors for exactly the broken-rule case; on Linux that monitor
falls to the keyless session-only path, losing its stored mode at
every unplug, where reading the next timing would have kept it. The
model year is likewise taken unchecked: week `0xff` with year byte
255 is model year 2245, and it goes into the key (finding 3).

### 5. The store drops what it does not know, and nothing bounds it

`Store::parse` skips unknown lines, lines with extra fields, and
duplicate keys last-wins, and `format()` writes only what survived —
so the first save by this build erases any line a newer build wrote
(a new marker kind, a version line, a mode line with a fourth field),
with no version field in the format to refuse on. The holder saves on
settle, keep, auto, forget and mark-applying, so merely starting Nano
after a downgrade rewrites the store in the older dialect. There is
also no bound anywhere: the Linux store file lives under `/storage`
(user-writable, same uid as games), `readStore` reads it whole, and
`parse` word-splits every line into maps/sets — a planted multi-MB
store is parsed in full on the first `pick`, and `format()` re-emits
it on the next save. `isKey` allows 1–64 hex digits although generated
keys are 16, so short planted keys (`00ff`, as in the fixture) are
first-class rows. In the other direction `format()` validates
nothing: a hand-built store whose key contains a space or newline
formats to lines that re-parse as different rows (probe-verified: a
mode under `aa bb\napplying cc` round-trips to no mode and no marker),
and a mode with hz 0 formats to `1920x1080@0`, which `parse` then
refuses. Production keys are generated hex, so this is the public
struct's contract, not a live path — but the parse side is live, and
it is the only reader of a file another build may have written.

## Medium

### 6. Auto's fallback holds a mode the policy elsewhere refuses

With nothing offered, `autoMode` returns `atConnect`, else the first
mode — unoffered or not — and `monitorMode` reports it as `why=auto`,
`listText` prints it as held/auto, and the prop publishes it.
Probe-verified: Dual Screen with only a 30 Hz mode holds it, and a
lone 5120x2880 mode is held although `listed` excludes it and
`tryRefusal` refuses it as wider than 3840. On Linux the mode list is
pre-filtered by `listed`, so the wide case cannot arrive, but the
Dual Screen case can: a monitor whose every mode is under 49.5 Hz is
held at a slow mode in the arrangement whose floor exists because the
monitor paces the panel, with nothing in the answer saying the floor
was given up. This is Java parity (the fixture pins it); the Linux
difference is that the session, not system_server, then has to pace
against it.

### 7. `listed` bounds width only

`listed` refuses width over 3840 and anything under 640x480, but
height is unbounded: probe-verified 640x10000 and 2560x4320 are
listed and offered without UHD, while 3840x480 needs the UHD build.
The UHD gate is really about composing a 3840-wide layer, but a
2560x4320 mode is more pixels than 3840x2160 and passes on a build
that cannot compose 4K. `tryRefusal` has the same shape (no height
cap, and no hz range: a want at hz 0 or 10000 in non-Dual is refused
only by not matching a listed mode). KMS mode lists make this mostly
theoretical on Linux — the caller pre-filters with the same function,
so a tall mode a monitor actually reports is listed, offered, held
and published like any other.

### 8. Rate text is locale- and dialect-dependent

`parseFloat` is `strtof` and `text` is `snprintf("%.2f")`, so both
follow `LC_NUMERIC`: under a comma-decimal locale `text` writes
`59,94` and `parse` refuses `59.94`, where the Java original is
locale-invariant and the store/prop/list formats are shared with the
firmware. Nano runs in the C locale today, so this is a latent
shared-core hazard, not a live one. Within the C locale the dialect
is wider than the format: probe-verified `1920x1080@0x1p6` parses as
64 Hz and `6e1` as 60 (the fixture pins the latter), while `60f`,
which Java's `Float.parseFloat` accepts, is refused. `text` quantises
to 0.01 Hz with the whole-number shortcut inside 0.005, so 59.999
prints `@60` and 59.995 prints `@59.99` (pinned); a mode read back
from its own text can therefore differ from the mode by up to
0.01 Hz, inside the match tolerance but visible in the store: a kept
59.999 Hz mode is stored, published and re-read as 60.

### 9. Non-finite and huge rates are undefined behaviour, not refusals

`roundHalfUp` casts `floor(v + 0.5f)` to `int64_t` unchecked, and
`nearest`/`text`/`autoRank` all reach it. A NaN or infinite hz — or
merely a huge one, where `fabs(hz - nominal) * 100` overflows the
cast before the `min` clamp — is float-to-int overflow, undefined
behaviour in a pure policy TU. `of`/`parse` refuse non-finite rates,
and KMS rates are finite, so the live inputs are safe; the exposure
is the public surface (`Mode` is a plain struct, `autoRank` takes a
bare float, and the Linux caller's `exactHz` divides a pixel clock by
totals with only zero checks). The same unchecked-cast shape is in
`nativeSize` (`height * 16` overflows for a hand-built height over
134M; EDID heights are at most 8190) and in `Applying::update` /
`listText` / `trialText` (`activeSince + kApplyingMs`,
`leftMs + 999` at the int64 edge).

### 10. Marker bookkeeping has no expiry and forgets asymmetrically

`noNative` is permanent: `dropIfApplying` adds it, nothing ever
removes it, and the holder's forget verb clears modes and applying
markers but not `noNative` or `crashKept`, so "Forget Monitor
Resolutions" leaves the native-step skip in force for that monitor
forever, across firmware updates that might fix the mode that
crashed. `crashKept` counts are pruned at the next `settle` unless
the marker reappeared (probe-verified: framework crash, then a start
where the monitor does not connect, and the count is gone), so
`kCrashKeeps` is really "consecutive starts at which this monitor
connected and re-marked", not starts in a row as the header says.
`unplugged` drops the marker but keeps the count, so a replug that
re-marks inherits it. On Linux the framework-crash arm is dead
(the holder always settles with `frameworkCrash=false`), so
`crashkeep` rows only ever arrive from a store another build wrote —
and are then pruned or dropped by the display-crash arm. `Applying`
itself is a bare timer: `update(true, -1)` returns 20001 and leaves
`activeSince` at the -1 sentinel, a backwards clock returns a wait
longer than `kApplyingMs` (probe: 120000), and nothing ties the
timer to the key or mode it was armed for — that identity is the
holder's to keep, and the struct does not state it.

## Medium-low

- `listText` interpolates `monitor`, `why` and `key` unescaped and
  prints `held`/`auto`/`revert` even when they are the zero mode
  (`held 0x0@0 user`, probe-verified), and `active` on width alone.
  The holder's values are connector-derived and internal, so this is
  the formatter's contract: a monitor name or why containing a newline
  forges list lines for `parseList`, and a no-mode monitor's list is
  indistinguishable from a real 0x0 mode except by the reader's own
  checks.
- `find` breaks nearest-rate ties by list order, and `autoMode` /
  `listOrder` break exact ties the same way, so two modes of one size
  at 59.51 and 60.49 (both 0.49 from a stored 60) resolve to whichever
  KMS listed first; mode identity is size+rate only, so duplicate
  size/rate modes differing in flags the policy does not model are
  indistinguishable and the first wins everywhere.
- `autoRank` caps each dimension at 16383 before computing size, so
  modes beyond that conflate; within step 6 the encoding interleaves
  by size before rate (a nearer higher size at 50 Hz outranks a
  farther one at 60), where the header's step description reads as
  rate first. Both are fixture-pinned Java behaviour.
- `sha256` copies the whole input to pad it; the Linux caller hashes
  the whole EDID file for the keyless identity, so a large planted
  EDID is copied twice. The digest itself is correct on the known
  vectors including the million-'a' case.
- `Store::parse` accepts `crashkeep` counts up to 999999 and mode
  sizes up to 16384x16384, then `settle` treats any count at or over
  `kCrashKeeps` as exhausted; a planted count therefore forces the
  drop arm on the next framework crash. Duplicate `mode`/`crashkeep`
  lines are last-wins with no record that the file disagreed with
  itself.

## Cleared

- Auto's eight steps, the native step's rate floor and nearest-60
  choice, trial/stored/Auto precedence, `tryRefusal`'s order and
  messages, and `listOrder` are exact against 3,394 generated Java
  cases; the rank encoding cannot overflow int64 for in-range modes
  (distance and rate terms stay inside their steps).
- `of`/`parse` leave `out` untouched on failure, refuse out-of-range
  sizes and rates, and reject trailing garbage, a second `@`, and
  NaN/Infinity spellings.
- `parseEdid` leaves `out` untouched on failure, checks the header,
  base checksum and maker letters, reads the name descriptor wherever
  it sits among the four, and handles the interlaced preferred timing
  (height doubled, rate halved).
- `settle`'s three arms, `dropIfApplying` and `unplugged` match the
  fixture, including crash-keep exhaustion at `kCrashKeeps` and the
  clean-end clear; `format` output is sorted and stable.
- The TU is pure (no I/O, no globals, no platform headers) and shared
  as `[core]`; the Java twin is the documented design, with the
  generated fixture as the tie between them.

## Refactors, in leverage order

1. Apply the Dual Screen floor to the found mode, not the written
   one: in `monitorMode`, require the `find` result to be offered
   (and in `tryRefusal`, refuse when the nearest match is not), so a
   held/trial mode is always one `list` would show.
2. Make the native crop matchable: round to nearest, or skip the
   crop when the native size is within a pixel of 16:9, so 1366x768
   keeps its native step; add the fixture cases for the sizes that
   change.
3. Decide what the key identifies: drop model year and name (or
   normalise the name's leading space and `?` substitution) so one
   model keys one way, and prune store rows for keys that have not
   been seen — or state plainly that identity is per
   name/year/product and the orphans are kept.
4. Version the store format and preserve unknown lines (or refuse a
   store with lines this build does not know) before the first save
   rewrites it; bound the store size and key length to what
   generation produces.
5. Harden the edges the fixture does not reach: EDID version/extension
   sanity and a next-timing fallback, a height bound in `listed`, and
   finite/range guards before the float-to-int casts in
   `roundHalfUp`/`nearest`/`text`.

## Gaps

Static review plus probes and the unit suite from a base extract; no
device, KMS, SurfaceFlinger or system_server run, and the Java
originals were assessed through the generated fixture and the header's
account of them, not read directly. Whether monitors in the field
report 49.x Hz modes near the Dual floor, 1366x768 natives with a
1080p mode listed, or name/year variants within one model is by
construction from the code and the owner's two EDIDs, not a corpus.
Tip assessed by diff (byte-identical), suite not re-run at tip.
Extract cleaned up.
