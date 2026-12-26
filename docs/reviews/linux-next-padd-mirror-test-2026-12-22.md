# Adversarial review: `linux/src/thimsy-padd/tests/mirror_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (514 lines, 21 tests). At current
linux-next tip `3f3bc53d` the file and its subject are **gone**:
`ede1f1c15` ("padd: Thimsy Player N devices and the shared player plan
(OA-85)") deletes `Mirror.cpp`/`Mirror.h` and this test, replacing the
per-pad mirror with fixed player devices (`PadSlots.h`,
`tests/player_slots_test.cpp`, 50 tests; ABXY Swap becomes player 1's
only). So the findings below are base findings; they matter at tip only
where the same output contract survives in `Merger` (intercept,
`releaseHeld`, swap, trigger chord, sync/drop), whose composition
shapes this file was the only unit-level witness for. Nothing here
asks for the mirror back.

Deduped against PR #160: the Merger review already filed
Merger/Mirror duplicating the output contract and drifting; the Router
review filed mirror-creation failure, stop-mirror tap release and
intercept ordering at Router level; the chords-test review filed
batch edge ordering. Cited, not re-raised.

Evidence: test and subject read in full at base; `Mirror.h`, Router
call sites (`startMirror`/`stopMirror`/`syncExternal`/`releaseHeld`),
`xform_stage_test.cpp` (the mirror's `setXform` witness), Makefile/
CMakeLists test discovery. Suite built from a base extract
(Mirror/TriggerGate/Xform/Calibrate/InputCodes/PadClass/PadSpec/Merger
+ json/atomic_file, `-O0`, no sanitizers): **21/21 passed**. A probe
program drove the unpresented shapes below. A combined run of eight
disjoint subject mutations also passed 21/21: `releaseHeld` emptied;
the same-state guards in `setIntercept`/`setSwap`/`setTriggerChord`
removed; `drop` no longer clearing `suppressed_`/`adopted_`; `sync`
clearing `abs_` before applying (the opposite of the shipped
stale-axis behaviour); hat `restValue` returning 0 unclamped;
`shown()` always reading the live stream.

## Verdict

The centre is exact: every assertion is a whole output batch, in
order, with tags — pass-through in the pad's own codes, swap by
position in three code families, intercept release/centre and
suppression at both switches, adoption as no-press, the synthetic
trigger key and its hysteresis, kept/chord-held axes at rest, the
function-button-plus-trigger report in both its real- and
synthetic-key forms. Weaknesses are composition and identity: whole
entry points and state combinations the Router actually drives are
never presented, the two pad fixtures are hand-written caps tied to
no driver, and the harness can only speak in whole SYN_REPORT
batches, so the batching contract itself is assumed.

## Medium-high

### 1. `releaseHeld` and the state-combination surface are unpresented; eight mutations stay green

No test calls `releaseHeld` (Router calls it for every mirror on a
parked game coming back, `Router.cpp:807`), and no other test file
calls it on a Mirror either. Probe: it releases and centres in one
batch, suppresses the held button until release and re-press, axes
return at once — none of that is pinned; emptying the function is
green. The same holds for combinations the Router composes at
`startMirror` (swap + intercept + xform + chord set before the
adopting sync, `:324-334`) and in service: drop while intercepting
(probe: releases on the tap only, live already neutral, intercept
off afterwards silent), drop with swap on or a withheld real key
(hook hears the release, `withheld` clears), sync while intercepting
(probe: the synced key appears on the tap, then is suppressed for
the game at intercept-off), intercept toggled with a withheld
function button and a pulled trigger, swap turned **on** while a
face button is held (probe: release on the old code, press on the
swapped code, one batch — only swap-off-while-held is tested), and
same-state calls to `setIntercept`/`setSwap`/`setTriggerChord`.
Removing all three same-state guards, and `drop`'s clearing of
`suppressed_`/`adopted_`, is green in the combined run. At tip these
compositions live in `Merger`; this file's silence is how they stay
unwitnessed there too.

### 2. The fixtures are hand-written caps; no pad shape but three is ever presented

`ds4()` and `xpadCaps()` are invented `SourceCaps`, tied to neither
hid-playstation/xpad evdev caps, `EvdevSource`'s cap reading, nor
any SDL/RetroArch mapping the header says must keep fitting
(`Mirror.h:11-14`). Shapes never presented: a pad missing one of a
swap pair (probe: swap silently does nothing for that pair, the
button passes tagged — a one-face-button pad's Swap row would lie),
keys-only / axes-only / empty caps, `ABS_GAS`/`ABS_BRAKE` as the
primary trigger axes with no `ABS_RX` (probe: synthetic key fires;
only the secondary-beside-`ABS_Z` form is tested), `ABS_Z`/`ABS_RZ`
as a right stick with no `ABS_RX` under a trigger chord (probe:
passes through, correctly not a trigger — unpinned), a trigger
range with non-zero minimum or inverted/zero span for
`scaleTrigger`/`restValue`, and hat ranges not containing 0
(`restValue` clamps; returning 0 unclamped is green). The legacy
Xbox fixture likewise asserts the family the test itself passes in;
that `padCodesOf` assigns it to 045e:02e0 is padclass_test's, not
tied here.

### 3. `sync` is presented in one shape; its stale-axis and trigger semantics are unpinned

Both sync tests give a partial axis map against a mirror that has
seen no other axes. Probe: `sync` does not clear `abs_`, so an axis
absent from the map keeps its last value indefinitely (sync X=99
after X=10,Y=20 leaves Y shown at 20) — and clearing `abs_` first,
the opposite semantics, is green. Whether partial maps are legal is
exactly what a resync contract should pin: Router's `padState` is
expected to give whole state, but nothing here fails if a host gives
less. Also unpresented: a non-adopt sync crossing the synthetic
trigger threshold (edge to the hook?), sync removing a withheld or
suppressed key, sync with unknown axis codes (unknown keys are
presented once, `BTN_C`), and sync after `drop`. `shown()`'s tap
branch is likewise never read (always-live is green), so the one
accessor tests use to check intercept state cannot itself be
trusted there.

## Medium

### 4. The harness speaks only in whole batches, so batching is assumed

`feed()` always appends `SYN_REPORT`. Never presented: events with
no SYN (probe: nothing out, flushed by the next SYN), press+release
and release+press inside one report (probe: net nothing / one
press — the hotkey layer never hears either edge, which is a real
behaviour for a fast tap in one packet), pending events discarded
by `SYN_DROPPED` (probe: a queued press vanishes, `needsSync` only
after the following SYN_REPORT), a second `SYN_DROPPED`, other SYN
codes, and non-key/abs types beyond one `MSC_SCAN` (`EV_REL`,
`EV_FF`, `EV_LED` all drop by the same `pending_` filter).
`fmt()` also erases type (code name + value only) and maps any
non-Pad/Keys dev to "tap", so a wrong-type or wrong-device event
with a familiar code name would format identically.

### 5. Values outside the declared caps pass through unexamined

Only autorepeat (2) and absent codes are presented as rejected.
Probe: key value 3 and -1 are ignored (not held), but axis values
far outside the declared range are emitted as-is (ABS_X 9999,
ABS_Y -9999 on a 0..255 pad) and recorded in `abs_`, so intercept/
drop centring and `shown()` then work from an impossible value.
Kernel evdev should never send these; a `sync` map from a buggy
host can. No test states whether clamping or pass-through is the
contract.

### 6. Hook identity is one dialect

The hook is only ever replaced before any press, returns only codes
that are down in the batch, and is never cleared. Probe: clearing
it while a key is withheld leaves `withheld` set until that key's
release (which then clears it with no hook), and a keep set naming
codes not in the batch is ignored for those codes. Router installs
one hook per mirror for its life, so this is contract surface
rather than a live path — but `setKeyHook` is public and the
withheld-until-release behaviour is the kind of thing a future
re-hook would silently inherit.

### 7. No count floor

The Makefile/CMake glob discovers `*_test.cpp`, and the check total
has no floor: deleting a test from this file (or the file, as tip
in fact did) reduces the count silently. Generic to padd's harness
and already the shape of earlier test reviews; noted here because
this file's 21 exact-batch tests are precisely the kind whose
absence nothing would announce.

## Cleared

Exact batch/order/tag assertions throughout; swap-off-while-held and
both function+trigger report forms pinned to the event; synthetic
key never emitted to the game and `shown(BTN_TR2)` is `INT32_MIN`;
trigger hysteresis boundaries (127/200/96/95, and 511/512/384 on
0..1023) exact; adopted keys unseen by the hook in both directions;
`xform_stage_test.cpp` covers the mirror's `setXform` (remap by
position, invert, button-axes), so its absence here is not a gap;
test discovery is by glob in both build files, no hand list to rot.

## Gaps

Built and run from a base extract at `-O0` without sanitizers and
without the rest of padd (io/Router/replay not linked); no device,
uinput or game run, so whether SDL/RetroArch mappings really fit
the mirrored caps is by the header's argument, not observed.
Mutation evidence is one combined run of eight, not each isolated.
Tip assessed by diff and the `player_slots_test.cpp` test list, not
by running the tip suite; whether the composition gaps in finding 1
are covered there under Merger was not exhaustively checked.
Extract cleaned up.
