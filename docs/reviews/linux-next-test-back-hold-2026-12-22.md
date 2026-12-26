# Adversarial review: `tests/unit/test_back_hold.py`

Date: 2026-12-24. Queue base: `373eaef6` (438 lines, 41 tests).
Current `origin/linux-next` tip when checked: `e3bf46149`; there the
DraStic arms are deleted (step constant, `drastic=` plan field, the
drastic-session and DraStic-ESC cases, one wiring order pin) and
everything else is unchanged, so the findings stand at tip except
where they name the removed DraStic composition. Review only; no
fixes, no merges.

Evidence: read the file, the subject helper extracted from the patch
(`ThimsyBackHold.java`, 198 lines), the fixture
`tests/fixtures/back_hold/BackHoldCheck.java`, the wiring subjects as
`section_post` presents them (`PhoneWindowManager.java`,
`NanoMenuOverlay.cpp`), `nano/NanoBackHold.h`, and the
`new_file`/`section_post`/`block` helpers in
`tests/unit/test_screen_arrangement.py`. The suite ran from a base
extract under JDK 17: **41/41 passed**. One combined run of **13
disjoint subject mutations also passed 41/41** (listed below);
individual shapes were probe-verified through the compiled fixture.
Extract removed after posting.

Dedupe: the chords-test, padd shared-cases and Router reviews already
filed the Linux chord/back-release presentation gaps; those are cited,
not re-raised. New material is this file's own plan composition,
timing/answer values, identity dialects, wiring-pin strength, and
extraction/skip shapes.

## Verdict

The centre is exact where it names things. The plan half compiles the
real `ThimsyBackHold.java` out of the patch and drives it on states:
exact step lists, exact stop/keep/esc answers, the launchhang
boundary at exactly 20 s and a second short of it, drawn/unknown-start
shapes, dual-screen resolution, and the answer/fallback/delay rules at
their named points. The wiring half pins the arming call, the
clear-before-stop and raise-before-ESC textual order, the
request/answer property names on both sides, Nano's close-everything
order, and the shared header's timings against Android's. Weaknesses
are identity, composition and absence at the joins: the wiring pins
are substring-and-first-occurrence order over patch text, several
plan compositions and value domains are never presented, and the
whole plan half can skip silently.

## Findings

### Medium-high: the wiring pins are text presence and first-occurrence order, not execution

`section_post` concatenates a section's `+`/context lines hunk by
hunk, and every wiring assertion is `assertIn` or an `index()` order
comparison over that text. Nothing pins reachability, guards,
arguments, delays, or that the named call is the one that runs; a
string in a comment or dead branch satisfies a pin, and `index()`
finds the first occurrence wherever it sits. The clear-before-stop
and raise-before-ESC "order" is the order of `case` labels in a
switch, which is not execution order — execution order comes from
`for (int step : plan.steps)`, which no pin names. Probe-verified by
mutation, all green in the combined run:

- iterating `plan.steps` in reverse (stop before clear, ESC before
  raise, watch first);
- inverting the `sys.gammaos.minimal_boot` arming gate (the hold arms
  exactly when it should not; the gate itself is never named);
- `nanoBackHoldRaise` returning `top` instead of `top + 1`, so a
  stale `home_ack` answers the new request — the pin is only that
  `home_ack` appears in the block;
- the watch check posted after 600 s instead of `CHECK_MS`;
- Nano answering `home_ack` with `"0"` instead of the request number
  (the pin is order of the two names, not the value).

The same shape covers the rest: `nanoBackHoldCancel();` anywhere in
PhoneWindowManager satisfies "another key cancels", the
`HandlerThread` string anywhere satisfies "its own thread" (not that
the handler is built on it, nor the posted delay), `gim.secondDisplayId`
anywhere in the dialogs block satisfies the second keyboard, and the
recover slice starts at the first `FALLBACK_RECOVER` text. The
overlay close-order list likewise compares first occurrences, each
searched from the start of the block.

### Medium-high: plan composition is sampled one target at a time

The named states are exact, but the compositions between them are
mostly absent, and one is mutation-green: deleting the keep check
from the ESC branch (`isEscApp(t)` alone) passed, because no case
keeps a RetroArch — a kept ESC app is never presented (probe: the
subject keeps it, steps `[2,3,4,7]`; the mutation ESCs it). Also
unpresented: a drastic session with a game also running (probe: the
early return ignores main/panel/launch entirely, steps `[1,3,7]`,
no raise — base only, deleted at tip); three distinct targets
(launch ≠ main ≠ panel) and their stop order; launch-only and
panel-only targets; more than one kept app and keep order; a kept
app on the panel beside an ESC app on main is presented, but the
mirror (ESC on panel, kept on main) is not. The keep predicate is
only ever a one-element set, so predicate identity (which package is
asked about) is pinned only where stop/keep lists name it.

### Medium-high: timing and answer values are pinned at points, not as values

`delay 1` is asserted only `> 3000`: mutating the Java shared-back
delay to `HOLD_MS + 1` passed, even though the shared header's
formula is substring-pinned to `kHoldMs + kSharedBackDelayMs` — the
two sides can disagree by 1499 ms with every test green.
`ESC_GRACE_MS` 4000→40 and `ESC_WINDOW_MS` 400→4 both passed (no pin
names either value; the grace is how long a save gets before the
repeat check). `CHECK_MS` is tied Java↔header but its value is
pinned nowhere, so changing both sides together is green.
`fallback` is presented at 0–3 only: mutating `<= 0` to `== 0` in
both Java and the header passed, so a negative count recovers
instead of doing nothing. `nanoUp` at seq 0 is unpresented and the
two implementations already diverge there (probe: Java
`up 0 0` → `true`; the header's pinned line requires `seqOf > 0`).
Ack spellings beyond plain digits/`x`/`-` — surrounding spaces
(Java trims), `+6`, overflow — are unpresented, as are negative and
huge request numbers.

### Medium-high: package identity is substring and exact-string, presented in one dialect

`isEscApp` is a lowercase substring test, presented with
`com.retroarch.aarch64`, `com.dsi.DraStic` and PPSSPP only; probe:
`com.example.notretroarchx` is an ESC app, and any package merely
containing `retroarch`/`drastic` gets the save-and-quit path instead
of a stop. `isNever` is presented for `-`, `garbled`, `android`,
systemui, PPSSPP and settings; the other two never packages
(launcher3, shadercontrol) appear only as main-screen tops, and
case variants, empty string (the fixture's `-` is null; `""` is
never presented, though PhoneWindowManager passes `""` for an unset
launch app), trailing spaces and prefix lookalikes
(`com.android.systemui.evil`, probe: not never) are absent.
`escCheckStillCurrent` is string equality presented at equal,
different and `-` shapes; whitespace (probe: `" 5000"` equals
`"5000"` after trim) and leading-zero (`"05000"` ≠ `"5000"`, a
same-launch check read as a newer launch) shapes are unpresented.
Launchhang identity is exact-string throughout: drawn/launch case
variants, a start time in the future, and `appLaunched` with an
empty launch app are absent.

### Medium-high: absence is success, and the subjects are first-section extractions

With no JDK found, `setUp` skips all 21 plan tests — over half the
file, including every behavioural case — and the wiring/shared
halves still pass; there is no count or name floor anywhere, so
deleting tests is green by construction. The subjects themselves
are extracted by first match: `new_file` returns the first patch
section that creates `ThimsyBackHold.java` and ignores any later
section modifying it, and `section_post` likewise stops at the
first section for PhoneWindowManager/NanoMenuOverlay — a second
section in the series would ship unreviewed by these pins (today
each has exactly one section; nothing pins that). The overlay half
reads the patch's Nano block, not `nano/NanoMenuOverlay.cpp`, the
source the block is generated from, so source/patch drift is
invisible here. `shipped_text` for the timing keys can return
`None`, which surfaces as a bare `assertIn` type error rather than
a named failure.

### Medium: the shared-header pins are substrings with the same holes

`test_steps_keep_android_s_numbers` asserts `"kRaiseNano = 4"` as a
substring: mutating the header to `kRaiseNano = 44` passed. Only
three of the seven steps are tied (the Linux subset — reasonable,
but the other four numbers are pinned only by the plan tests' hand
copy). The answer/fallback/guarantee rules are exact-line
substrings, so the lines around them are free: the header's
`fallbackFor` `<= 0` guard and `nextSeq`'s `top + 1` both mutated
green (`nextSeq` returning `top` reissues a stale number on Linux;
`seqOf` and the Linux `plan` are not exercised by this file at
all). The property-name pin proves both names appear in the
protocol header and the overlay, not which side writes which.
`Chords.cpp` is pinned by an include line, one call spelling, and
the absence of one `backRelease(` spelling.

### Medium: fixture and harness shapes

The fixture's `launched`/`drastic` accept anything but `"1"` as
false, `keep` is a `HashSet` (order-free, duplicates collapse), and
`plan()` in the test parses stdout into a dict where a duplicated
field would silently last-win; extra stdout would break parsing
rather than fail as a named diff. `setUpClass` writes the helper
under the system temp dir and only cleans up via `tearDownClass`;
a javac failure raises with output but leaves the tree. The step
numbers at the top of the file are a hand copy of the Java
constants — they pin the plan output, but a consistent renumbering
in Java plus PhoneWindowManager would fail here for the wrong
reason while the shared-header test ties only its three.

### Medium-low: brittle exact strings beside the loose pins

Several pins are exact source spellings (the long-press
`postDelayed` line break, the cancel-then-go-home comment text, the
ESC-sent comment), so a formatting or comment edit breaks the suite
with no behaviour change, while the behavioural mutations above
pass. The request/answer name test also repeats its first loop
redundantly (`pm + overlay`, then each side separately).

## Cleared

The plan answers at every presented state, including the launchhang
boundary and the dual-screen/keep compositions that are presented;
the clear/raise/ESC/stop/watch step order as the plan emits it; the
answer-reaches-request rule at 4/5/6; fallback 0/1/2/3; the
close-everything order as written; and the Java↔header timing
equality for the three named constants.

## Gaps

No Android/device run: PhoneWindowManager and overlay behaviour is
assessed from the patch text the pins read, not executed; whether
CI always has a JDK (making the 21-test skip unreachable there) was
not verified against the workflow image. Mutation evidence is one
combined run of 13, not isolated runs. Tip assessed by diff.
