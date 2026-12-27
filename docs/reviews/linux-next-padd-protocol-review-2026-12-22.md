# Adversarial review: `libthimsy/include/thimsy/padd_protocol.h`

Queue base `373eaef6` (384 lines, review #459). At linux-next tip
`37b9da6ac` the file is 431 lines (+71/−24: 16 published players,
the slots file, identify/vibrate/pressed/session/parked keys,
`parseAssign` bounds, browser-cursor verb); at review head
`60d64a582` it is byte-identical to base (sha256 `20e8c528…`).
Findings say where tip fixes, narrows or strands them. Review
only — no fixes, no merges.

Evidence: read the file in full at base and tip; its fragments
(`padd_settings.d/{xform,chords,router,mouse,actions,leds}.inc`,
`display.inc` absent, `fragments.inc`); both sides' callers
(padd `Router.cpp` assign/publish, `io/Control.cpp` watch
registration, `core/Replay.cpp`'s own `watched()`, Nano
`ExternalPads.cpp` list/assign, `Launcher.h/.cpp` player/SDL
paths, `InputPolicy.h` tap names, `Settings.cpp` `isPaddSetting`,
`PadOpenKey.h`, `RescueLinux.cpp` fn-hold); tests
(`protocol_tables_test.cpp` 6 tests run green from the extract
under a gtest shim, `externalpads_test.cpp`,
`button_actions_test.cpp` parser cases, chords/router-lease
table pins); tip counterparts (`core/PadSlots.h` `parseAssign`/
`SeqTracker`, `nano/NanoExtPads.h` `nextSeq`/`format*`).
Host probes compiled the base and tip headers with the real
fragments (39 settings, 19 watched at base) under
ASan/UBSan and exercised every "probe" claim below.

Deduped against prior PR #160 reviews, cited not re-raised:
`parsePadOpen`'s 19-digit signed overflow (button-actions test
review #1; unchanged at tip), the fragment/test-model gaps
(test-controls-linux #1/#5/#6: orphan/deleted fragment,
regex dialect, floors), watched-table-math vs subscription
(test-controls-linux medium; `Control.cpp` does walk the
table), handle reuse across restart and publish truncation
(Router #10 and cleared list), `keep_running` unwatched
(Router #13), tap-socket trust and intercept semantics
(padd-main, InputPolicy), `kValueMax` redeclared as
`kKeyValueMax` (DisplayOverlayPlane.h #7), store-`set`
failures ignored (padd-main). What follows is this header
itself: its parsers, its fragment mechanism, and whether it
is still the one contract both sides compile.

## Verdict

The centre is right: one header, named keys, a settings table
and a watched table with compile-time distinct/heard checks,
and padd's own publications (`pads`, `merged`, `player.<N>`,
`ready`, `fn_hold`, `open`) deliberately unwatched so padd
does not wake on itself there. The weaknesses are at the
edges the compiler cannot check. The value parsers truncate
out-of-range numbers into other pads' ids instead of
rejecting them; the seq contract is a comment neither side
enforced at base; the fragment mechanism silently shrinks
the contract when the include path is wrong, with the
static_asserts passing on the smaller table; and by tip the
production formats have moved to `NanoExtPads.h`/`PadSlots.h`
while this header keeps dead, divergent copies of them.

## Medium-high

### 1. The parsers alias out-of-range numbers to real pads (probe-verified)

`parsePads` (`:106-124`) and base `parseAssign` (`:131-145`)
parse with `strtol` into `long`, check only sign (assign:
id only), then cast to `int`. On the 64-bit target:

- `parsePads("4294967299:1")` → `[{3,1}]`;
  `parsePads("3:4294967297")` → `[{3,1}]`;
  `parsePads("99999999999999999999:1")` → `[{-1,1}]`
  (`strtol` saturates, `errno` never read). A malformed pair
  is documented as skipped; these are not skipped, they are
  rewritten as a different pad/player. Nano's `list()` then
  shows that row with player 1's merged name, and picking it
  sends `assign` for id 3 — a pad the value never named.
- Base `parseAssign("1 4294967299 2")` → id 3, and
  `parseAssign("1 3 4294967297")` → player 1: Router's
  `applyAssign` looks the handle up and reassigns the real
  pad 3 to player 1. Player `-1` and `999` are likewise
  accepted at base and handed to `PlayerPlan::assign`.
  Tip fixes exactly this half (`i > 0x7fffffff`,
  `0 <= player <= kMaxPublishedPlayers`), which confirms
  the shape; `parsePads` is unchanged at tip.
- Neither parser bounds the player by the published cap or
  rejects duplicates: `parsePads("3:1 3:2 4:1")` returns all
  three, `3:999` returns player 999 (Nano lists it nameless,
  past `kMaxPublishedPlayers`). `+3:01` and `-0:1` parse as
  `3:1`/`0:1`; a tab separator (`"3:1\t4:2"`) drops both
  pairs, where a double space drops neither. The dialect is
  whatever `strtol` accepts, not the `"<id>:<player>"` the
  comment states.
- The builders are the mirror image: `padsValue` emits
  unsorted, duplicated and negative places verbatim
  (probe: `5:2 3:1 3:1 -1:0`), relying on Router's sort and
  `player > 0 && handle >= 0` filter; its `kValueMax` break
  silently drops the tail (documented, and Router's
  lowest-player-first order makes the drop the highest
  players). `assignValue(-1,-2,-3)` happily builds the
  request `parseAssign` then accepts at base.

Reachability needs a store writer other than padd/Nano (both
write well-formed values today), so this is a contract
parser failing at its stated job — reject what is not a
request/list — rather than a live misassignment. But the
assign key is exactly the key another process is invited to
write, and the failure mode is acting on the wrong pad, not
ignoring the value.

### 2. The seq contract was unenforced at base, and the header still does not enforce it (probe-verified)

The comment promises padd "acts on each new value once (a
new seq: Nano writes the last seq it finds there plus one)".
At base nothing checks the seq: Router dedupes by whole
string (`v == lastAssign_`), so `A` then `B` then `A` again
acts on `A` twice despite its old seq, and `parseAssign`
accepts a negative seq (`"-5 3 2"`) and a saturating one
(`"99999999999999999999 3 2"` → `LONG_MAX`). Nano's side
compounds it: `ExternalPads::assign` does `seq + 1` on
whatever `parseAssign` returned, which is signed-overflow
UB for a left-behind `LONG_MAX` seq and counts upward from
a negative one. Leading whitespace and `+` signs are also
accepted (`" 1  3  2"`, `"+1 +3 +2"`), so two spellings of
one request are two values to Router's string dedupe.

Tip's production code fixes this outside the header:
`PadSlots.h`'s `SeqTracker::parseSeq` is digit-only and
overflow-checked, `NanoExtPads.h`'s `nextSeq` caps at
10^9 and restarts at 1. The header's `parseAssign` still
saturates the seq and accepts signs/whitespace at tip, and
its only remaining caller there is `externalpads_test.cpp`
— a divergent second implementation of the same format,
kept green by a test, that a future caller would reasonably
pick as the contract.

## Medium

### 3. The fragment mechanism silently shrinks the contract (probe-verified)

`fragments.inc` takes each package fragment in by
`__has_include("thimsy/padd_settings.d/<name>.inc")` — found
through the include path, not relative to this header
(the header's own include of `fragments.inc` is relative).
Probe: including the base header by direct path without
`libthimsy/include` on `-I` compiles clean with
**16 settings and 6 watched keys instead of 39 and 19**,
`isPaddSetting("persist.gammaos.gamepad.invert_left")`
false, and every static_assert passing — the asserts check
the table that was built, not the table that should exist.
That is indistinguishable from `display.inc`'s legitimate
absence, which is the design's intent for an absent
package; the flaw is that a misconfigured TU, a renamed
fragment and an absent package are the same event, and two
TUs in one binary built either way hold different
definitions of the inline `kPaddSettings`/`isPaddSetting`
— an ODR violation the linker resolves by picking one.
Every in-tree includer spells it `thimsy/padd_protocol.h`
(40 sites at base), so today the `-I` is present wherever
the header is reached; nothing in the header defends the
next includer (a host test, a stub, a relative include),
and the test-controls review already showed the Python
model cannot tell a deleted fragment from an absent one.

The asserts also validate less than the fragment contract
states. Probe with added fragment lines, all compiling:
a watch of `"sys."` (every `sys.*` change wakes padd),
`""` and `"."` watches (`isWatched("")` and
`isWatched(".x")` true; `Control` registers an observer
for `""` with the store), a non-dot watch
`"persist.gammaos.gamepad"` that hears only itself where
a prefix was plainly meant, a setting whose key is the
prefix `"persist.gammaos.gamepad."` itself, and a named
key aliasing `kInterceptKey`'s value under a second name
(distinctness is checked only inside the two tables, not
across the 87 named constants — today there are no
duplicate names or values, probe-checked, but nothing
keeps it so). A fragment is build-time trusted code, so
this is a footgun for the next package, not an attack;
the header's own comment ("a prefix ending in '.'") is
the contract these lines break silently.

### 4. By tip this is no longer the one contract, and its header comment already was not

The top comment lists padd's includers as five headers and
Nano's as four files. At base the header is also included
by padd's `ButtonActions.cpp`, `MouseMode.cpp`, `Replay`,
`Rumble.cpp`, `TouchTap.cpp`, `Xform`, the session's
`Doze`/`PadShell`, and Nano's `ButtonMapPaths`, `Dock`,
`LaunchWatch`, `OverlayLaunch`, `PadOpenKey`, `Display`,
`RescueLinux` — and tip adds the stage, session `Launch`,
`input_devices.h` and more, with the comment unchanged.
That matters beyond tidiness: the audiences now include
the session and stage, whose keys (`kSessionRequestKey`,
verbs, dock wake) live here and in fragments, while the
comment still frames it as padd↔Nano.

Tip completes the drift for the External Controllers
formats. Production assign/vibrate/identify are built by
`nano/NanoExtPads.h` (`formatAssign`/`formatVibrate`/
`formatIdentify`, shared with Android) and parsed by
padd's `core/PadSlots.h` (`parseAssign` over
`splitSpaces`, a different dialect: multiple spaces
collapse, member id may be negative, seq handled
separately by `SeqTracker`). This header's
`parsePads`/`nameOfPlayerValue` have no caller at tip,
`parseAssign`/`vibrateValue`/`identifyValue` are
test-only, and `padsValue` alone still publishes from
Router. Three implementations of `"<seq> <id> <player>"`
now exist with three acceptance sets; the one in the file
named `padd_protocol.h` is the one production does not
use. The player-value format is the same shape at base:
the builder (`playerValue`) lives in Router, only the
name extractor is here, and it validates nothing —
`nameOfPlayerValue("garbage also-garbage Real Name")`
returns `"Real Name"`, `"a b "` returns `""`
indistinguishable from no name, and a name past the
91-byte store limit is the store's problem, not the
format's.

### 5. Watched prefixes wake padd for its own writes and for keys it does not read

The exact-key choices are careful (finding: cleared
below), but the four base prefixes are broad:
`persist.gammaos.gamepad.`, `persist.gammaos.hotkeys.`,
`sys.gammaos.bindings.`, `sys.thimsy.stage.`. Any key
under them wakes the loop and re-runs settings
application, including keys no fragment declares and
padd's own writes under them — a Set Property button
action writing a `persist.gammaos.gamepad.*` key, and
the exact-watched `kInterceptKey`/`kMouseActiveKey`,
which padd itself sets (intercept on/off, mouse switch
at start and on bindings-off), each self-waking once.
That is a wasted `applySettings` pass, not a loop (the
second pass writes nothing new), but it is the opposite
of the care taken to keep `sys.thimsy.padd.*`
publications unwatched, and `allHeard` gives no help:
it proves every setting is heard, nothing proves a
watched prefix hears only what padd reads, and
non-setting keys padd reads at event time
(`kKeepRunningKey`, `kSafeModeKey`, …) are watched or
not by fragment comment alone. `isWatched` is also a
second implementation of the subscription semantics:
`Control` registers each table entry with the store's
observer (whose prefix interpretation is the store's),
`Replay` carries its own copy of the matching loop, and
`detail::heardThrough` is a third — the protocol-tables
test pins `heardThrough` against `isWatched` for
settings only, not `Replay`'s copy or the store's.

## Medium-low

- **Builders do not validate what parsers reject.**
  `padOpenValue(-5, "a b\nc")` builds a value
  `parsePadOpen` refuses (probe); Router is saved by
  `ButtonActions` checking `isDefinitionId` before the
  definition reaches it, a precondition the header does
  not state. `isDefinitionId` itself accepts trailing
  `.`/`-`/`_` (`"a.."`, `"a.-"`), so ids that are not
  plausible definition names pass the one gate both
  sides share. `fnHoldValue` maps any negative start to
  `"1"` (documented for monotonic 0, silent for a bug
  upstream), and `parseFnHold` accepts leading zeros
  (`"0001"`), so the published form is not canonical.
- **Tap record contract is comment-only.** `kTapPadRecord`
  /`kTapSummonRecord` are named, but the summon codes
  (1/2/3), the pad-record code being a player number and
  its value being `PadCodes` are prose; `kTapKeyboardPlayer`
  lives in `Control.h`, not here. Nothing stops a future
  record type colliding with a real `EV_*` type or with
  each other beyond the two literals chosen well today
  (both above `EV_MAX`, distinct).
- **Composed constants are not tied together.**
  `kSdlMappingPath` restates `kInputDir + "/" +
  kSdlMappingFile` as a literal (the Python suite checks
  the equality; the compiler does not), `Launcher`
  composes its own path from `options_.inputDir`, and
  tip adds `kRetroarchAutoconfigDir` beside
  `kRetroarchAutoconfigFile` with the same hand-composed
  relationship. `kMaxPublishedPlayers` (8→16 at tip) is
  likewise restated in the assign comment, the
  players-file comment and `PadSlots.h`'s `kMaxPlayers`.
- **Macro hygiene.** The header `#define`s
  `THIMSY_PADD_KEY/SETTING/WATCH` without checking a
  prior definition and `#undef`s them after; an includer
  (or a fragment) that had its own use for those names
  loses it silently, and a fragment containing anything
  but the three line forms is read three times in three
  macro contexts — the README states the rule, nothing
  enforces it.

## Checked / cleared

- Table shape at base: 39 settings (16 base, sorted by
  strcmp as documented, then fragments), 19 watched, 87
  named constants with no duplicate name or value;
  `allDistinct`/`allHeard` hold, and dropping a watched
  prefix a setting needs fails the build (io-test
  mutation, cited).
- Own-publication silence: `isWatched` is false for
  `kPadsKey`, `kMergedKey`, `kReadyKey`,
  `sys.thimsy.padd.player.1`, `kFnHoldKey`, `kPadOpenKey`
  (probe), and at tip for the pressed/vibrated/slots-gen
  answers; prefix matching respects the dot boundary
  (`sys.thimsy.stage` and `sys.thimsy.stageX` unwatched,
  `sys.thimsy.stage.pid` watched).
- `parseFnHold` caps at 18 digits and refuses `"0"`,
  negatives, spaces and trailing junk; `fnHoldValue(0)`
  publishes `"1"`, never the no-hold value
  (protocol-tables test, green in probe).
- `isPaddSetting` is exact-match and order-independent;
  the settings table's order genuinely means nothing to
  its two lookups.
- Tip's `parseAssign` bounds and watched additions
  (identify/vibrate/session/parked) are the right shape;
  the findings above are what they leave behind, not the
  additions themselves.

## Refactors, in leverage order

1. One strict integer parser for the value formats
   (digit-only, overflow-checked, range-checked against
   `kMaxPublishedPlayers`), shared by `parsePads` and
   `parseAssign`; reject duplicates and over-cap players
   in `parsePads` instead of returning them; make the
   builders assert/validate the same ranges. Delete the
   header copies production no longer uses at tip, or
   make `PadSlots.h`/`NanoExtPads.h` call them — one
   implementation of each format, in the shared header
   or the shared Nano header, not both.
2. Enforce the seq in the contract: a `SeqTracker`-style
   accept in the header (or move tip's there), and
   `nextSeq` beside `assignValue` with the cap, so
   Nano's increment and padd's acceptance are one rule.
3. Make fragment absence loud where it is not a package
   choice: include fragments relative to the header
   (`padd_settings.d/<name>.inc`) so the include path
   cannot shrink the table, and static_assert the
   fragment-derived counts or a per-fragment marker
   constant for every fragment that must exist, leaving
   `__has_include` only for genuinely optional ones
   (`display.inc`).
4. Validate fragment lines at compile time: watch
   entries are non-empty, contain no trailing-dot-less
   prefix intent (exact key or `.`-terminated prefix of
   at least two components), settings are not prefixes,
   and named-key values are distinct across all
   constants, not only within tables.
5. Narrow the watched prefixes to the declared keys
   (the fragments already name them), or document and
   test the self-wake passes; delete `Replay`'s copy of
   the matching loop in favour of `isWatched`.
6. State the real audience and includers in the top
   comment, tie composed paths with a constexpr
   composition or static_assert, and name the summon
   codes beside the tap records.

## Gaps

Static review plus host probes of the header, fragments
and the protocol-tables test (gtest shim, not the real
suite); no padd/Nano/session run, no store-observer
semantics check in libthimsy's watcher (whether a
prefix observer matches `isWatched` exactly is assessed
from `Control.cpp`'s registration, not observed), and
tip callers were read at the format seams
(`PadSlots.h`, `NanoExtPads.h`, Router/ExternalPads
greps) rather than in full. Dedupe by prior report text.
