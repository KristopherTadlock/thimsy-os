# Adversarial review: `linux/src/thimsy-eq/tests/eq_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (468 lines, 15 tests). The test file is
byte-identical at linux-next tip `3f3bc53d`; the subjects differ there
only in comments (`EqChain.cpp`/`.h`, `EqGate.h`, `EqProps.h`) and in
`nano/GammaEqDsp.h`'s deleted gate/reload helpers (stage bodies and
loaders unchanged), so every finding stands at tip.

Deduped against PR #160: the `gen_golden.py` review already filed the
one-rate/one-input vectors, fresh-state-only cases, keys neither side
reads, and the model's narrower `atof` dialect; the `GammaEqDsp.h`
review filed unvalidated parameters/poisoned state, the stride-2
`channels` contract, and stale state on enable transitions. Those are
cited, not re-raised. `tests/test_golden.py` (same `make check`) pins
the golden file byte-for-byte against the model and ties `kEqKeys` to
`GammaEqDsp.h`/settings rows, so file-drift and key-list findings are
not claimed here either.

Evidence: the file and its subjects (`EqProps`, `EqGate`, `EqChain`,
`EqWatch`, `compat/cutils/properties.h`) read in full at base, tip
diffed. Built from a base extract with the gtest stand-in (plain g++,
`-ffp-contract=off`, no sanitizers): **15/15 passed**. A combined run
of **nine disjoint subject mutations also passed 15/15**, and a
doctored golden file (below) passed all five Chain tests.

## Verdict

The centre is exact: Android's bool/int32 dialects pinned value by
value, the gate's rule and its snapshot facts, the whole chain against
the independent Python model in uneven pieces, a same-keys reload
proving filter state survives, full-scale clamping, and the store
watch followed through a real second `ConfigStore` on the same files
(persist write, run-key write, removal, unrelated key, old snapshot
unchanged). Weaknesses are identity and composition at the joins: the
golden loader accepts a file that is not the nine named cases, the
gate's truth table and fact parsing are sampled where a wrong wiring
still agrees, reload is only ever the same keys at the same rate, and
the watch's process-wide entry point and its non-blocking read are
never exercised.

## Medium-high

### 1. The golden loader pins a count, not the cases; its parser accepts spellings the format doesn't have

`MatchesTheGoldenVectors` asserts `cases.size() >= 9` and rate 48000,
never the case names. Probe: replacing `value-parsing` with a second
copy of `gains-only` (still nine cases) passes all five Chain tests —
the one case covering value parsing can be lost to a duplicate and
nothing here notices (`test_golden.py`'s byte comparison catches a
hand-edited file, but a duplicated case in `gen_golden.CASES` renders
a file both sides agree on). The loader itself is permissive in ways
that silently change meaning: an unknown line is ignored, a `prop`
line with no value is dropped (`continue`, `:128`) rather than an
error, a duplicate `prop` key is last-wins in the map, a second
`input`/`output` block appends to the first, `rate`/`frames` are
overwritten by later lines, and hex tokens are bare `strtoul(...,16)`
cast through `uint16_t` — `b25bzz` parses as `0xb25b`, `zzzz` as 0,
`10000` truncates to 0, `-1` wraps. All four doctored shapes above
(duplicate case, valueless prop, partial hex, bogus line) passed
together. A truncated final block is caught only when the length
check happens to disagree.

### 2. Gate wiring sampled where a wrong rule agrees

`AndroidsRule` walks ~8 of the 32 fact combinations. Mutation-green:
`force` additionally requiring `speakerRouted` (force on HDMI/A2DP
with headphones is never presented), and by the same shape
`!speakerOnly` requiring routing. `FactsFromTheSnapshot` presents
only well-formed values plus absence: mutation-green are enable wired
as "present and not `0`" (a garbage `enable=banana` would turn the EQ
on instead of defaulting off) and headphones as "present and not `0`"
(`headphones=false`/`off`/`2` would read as plugged in; only `"1"`
and `"0"` are presented). The defaults row pins absent-key defaults,
but present-but-unparseable — the restored/hand-edited store shape —
is pinned nowhere for any of the three switches, and `builtinCard`
is only ever 1 with `openCard` 0/1 (a device whose built-in card is
0, or an open card of -1, is unpresented).

### 3. Reload is only ever the same keys at the same rate; pieces never reach their own tail

`ReloadingTheSameKeysKeepsTheFilters` reloads the first case's exact
props at 48000 mid-stream. Never presented: reload with changed
parameters (coefficient-bearing keys — the actual slider path),
reload at a changed rate (`updateCoef(rate)` on reload), a stage
toggled off→on or on→off across a reload (the PEQ's reset-on-enable
and the other stages' keep-state, filed in the `GammaEqDsp.h`
review, have no vector here), or `process` before any `load`.
`runChunked`'s size list `{1,7,255,256,257,300,512,31,1000}` sums
past the 1024-frame input: the actual pieces are 1, 7, 255, 256, 257,
248 — the 300/512/31/1000 period shapes the list advertises never
occur, and no zero-frame `process` is presented. `NothingOnIsInactive`
asserts `active()` only, never that an inactive chain leaves samples
untouched; `peq2=1` without `peq` (stage 2 alone) and gain keys with
garbage/NaN values are unpresented shapes for `active()`.

### 4. The watch's production entry points are the untested ones

`EqWatch::acquire()` — the process-wide singleton every PCM actually
uses, with `defaultRoots()` — is never called; mutation-green:
removing its cache so each caller gets a fresh watch (a thread and
store per stream). `tryLatest`'s reason to exist, returning false
under contention so the audio thread never waits, is unpresented;
mutation-green: making it block like `latest()`. The one watch test
pushes only `kWritten` events for exactly the right directory/name:
removal/move event kinds, a persist file replaced wholesale, a
same-value rewrite (does the generation bump?), several keys changing
in one write, the card key changing or being removed (`routeCard`
recomputed), and a store that opens but whose watcher cannot start
(the documented keep-first-snapshot path) are all unpresented.
`NoStoreMeansAnEmptySnapshot` covers only empty roots. The negative
assertion (unrelated key, 200 ms sleep, generation unchanged) is
timing-shaped: under load a wrongly-triggered rebuild landing after
the sleep passes.

### 5. Property/card dialects: the boundary and empty shapes are missing

Mutation-green in one combined run: `Snapshot::find` returning empty
values instead of nullptr (an explicitly empty value in a snapshot —
`property_get` then returns `""` instead of the default, and the
gate's `find` consumers see a value; no test ever puts `""` in a
snapshot), `parseCardIndex`'s three-digit cap removed (`"9999"` is a
card; also unpresented: `""` directly, `"01"`, `"1 "`, `"+1"`), and
`androidInt32` rejecting both int32 endpoints (`2147483647` and
`-2147483648` themselves are never presented, nor `+12` or a
trailing-space value). `ValuesAreCutAtAndroidsLength` cuts a stored
value but never an over-long default, and bool/int truncation at
`PROPERTY_VALUE_MAX-1` is unpresented. `PropScope` is only ever nested
on one thread: the thread-local contract (a scope on the audio
thread not leaking to another) and out-of-order scope destruction
are unpresented.

## Medium

- Rounding is pinned only through the golden tolerance: mutation
  `lrintf` → `floorf(v+0.5f)` (ties away from zero instead of to
  even, and a different negative-tie rule) passes, because
  `kToleranceLsb=1` with `off <= size/100` absorbs it. `ClampsAtFullScale`
  presents preamp only; postgain clamping, exact .5 ties, and
  negative-gain shapes are unpresented.
- No name/count floor: deleting a whole test is green at 14 (the
  stand-in's summary is the only count, and nothing in `make check`
  or CTest pins it). The golden cases likewise have a count floor
  but no identity (finding 1).
- `snapOf` in the test re-derives `routeCard` by hand, mirroring
  `EqWatch::rebuild`; the watch test checks `routeCard==1` once, so
  the mirror is tied at exactly one value.
- `TempDir` failure is asserted (`ASSERT_FALSE(dir.path.empty())`) —
  good — but `TMPDIR` shapes (relative, trailing slash) and
  `removeTree` against a symlink planted in the tree are unpresented;
  the watch test's writer and reader share one process, so
  cross-process visibility is by `ConfigStore`'s contract, not shown.

## Cleared

Bool/int32 dialect tables exact including overflow and octal/hex;
scope nesting restores the outer snapshot; gate defaults and the
live-vs-launch card rule; chain sample-exact within the stated
tolerance in pieces and whole; same-keys reload is sample-identical;
watch snapshot immutability and removal propagation; empty-store
snapshot is empty and gates off.

## Gaps

Base extract only, plain g++ without ASan/UBSan (the Makefile's
`check` is sanitized; not reproduced here), no ALSA/plugin/device run
(`extplug_test` is a separate queue file), mutation evidence one
combined run of nine plus the doctored-golden probe, not each
isolated; tip assessed by diff, suite not re-run at tip. Extract
cleaned up.
