# Adversarial review: `nano/test/unit/NanoPrompt_test.cpp` (606 lines)

Queue base `373eaef6`; at linux-next tip `14b93135` the file gained
one test (+18 lines, the launch-failed notice's `shownAtStart`) and
the subject header a helper (+11); `NanoPrompt.cpp` is unchanged, so
all findings stand at tip. Review only — no fixes.

Dedupe: the `NanoPrompt.cpp` review already raised the subject
behaviours this suite is measured against (pre-arming checkbox tick
by key, Allow after expiry, public `answer()`, banner identity by
text, fail-open `audio_warning`, blank/invisible identity, lenient
`readyPid`, footer width unchecked by `fits`); the
`NanoMenuPrompt.cpp` and `test_thimsy_prompt.py` reviews raised the
caller and cross-language halves. Those are cited, not re-raised —
this pass is what the suite pins, codifies, or never presents.

Evidence: full read of the suite, subject header, and the
`test_nano_units.py` harness wiring; suite built from a base extract
(with `NanoJson.cpp`/`NanoTextWrap.cpp`, ASan/UBSan) and run:
**28/28 passed**. Fourteen named mutation probes against the subject:
**9 stayed green** (named below).

## Verdict

A strong consent-core suite in its centre: arming, the fresh
press-and-release Allow rule, focus starting on Deny unticked, deny
replies carrying no nonce, exact reply/ready strings, banner gap and
newest-pending-wins, and layout containment at four screen sizes are
all presented for real, and several constants are pinned exactly
(600 ms arming at 1599/1600, 2 s banner gap, expiry at timeout + 2 s,
`secondsLeft` rounding). The weaknesses are that two subject defects
are asserted as intended behaviour, the harness floor covers only
part of the suite, and the parser/dialog/layout edges are presented
in one dialect each — most of the mutation probes that stayed green
are whole behaviours, not boundary nudges.

## Medium-high

1. **Two subject defects are codified as expected behaviour, so
   fixing them turns the suite red.** `TheBoxTogglesAndCountsOnlyWithAllow`
   shows the dialog at t=1000 (arming at 1600) and ticks "Always
   allow" with a Confirm press at t=1200, asserting `checked` — the
   pre-arming key tick the `NanoPrompt.cpp` review filed as
   medium-high, enshrined here as the toggle's happy path; the touch
   half of the same suite correctly waits until after arming, so the
   asymmetry is visible in the file and asserted anyway.
   `OneBannerAtATime` likewise asserts that a second banner with the
   same text and a new generation is dropped, without ever presenting
   the consequence the subject review filed (`hide(2)` then misses,
   the earlier banner stays up) — text-identity is pinned, its cost
   is not. A suite that asserts the bug is worse than one that misses
   it: the fix now needs a test change that reads as a behaviour
   change.

2. **The harness pins 21 of 28 tests and has no count floor.**
   `test_nano_units.py::test_prompt` asserts `[ OK ]` lines for 21
   named cases; the other seven — `ParsesTheRequestProperty`,
   `ReadsAValidRequest`, `FocusStartsOnDenyUnticked`,
   `NothingBeforeTheFirstFrame`, `MovingAwayDropsAPendingAllow`,
   `TheBoxTogglesAndCountsOnlyWithAllow`,
   `ReadsBatterySaverAndBrightness` — can be deleted outright and CI
   stays green, including the focus-starts-on-Deny and
   nothing-before-the-first-frame cases at the heart of the consent
   rule. There is no `N tests, 0 failed` assertion (a sibling test in
   the same harness has one), so the suite can also shrink by
   accident — a merge dropping a `TEST` block — without a signal.

## Medium

3. **Whole parser behaviours are deletable green.** Mutation probes:
   removing the `timeout_ms` bounds (1 s–600 s) entirely stays green
   — every fixture uses 30000/60000, no boundary or out-of-range
   value is ever presented; forcing `audioWarning` always true stays
   green — only the `"1"` spelling is presented, never `"0"`, absent,
   or the fail-open spellings (`"true"`, numeric 1) the subject
   review filed. The same one-dialect shape elsewhere: no missing
   field at any level, no duplicate JSON keys, no fractional
   `timeout_ms`, `display` never varied, `requester` always null,
   unknown fields never presented, nonce wrong length (only wrong
   case), checkbox with a wrong `id`, and no checkbox presented to
   battery_saver/brightness (only usb_permission's refusal is
   pinned). Identity text is presented cleaned of controls/bidi/
   overlong/surrogate forms, but never blank-or-invisible: no
   spaces-only label, no zero-width/tag/soft-hyphen characters, no
   `validPackage` shapes beyond `.x` and `a/b` (`a..b.`, `123`, `_`
   all pass the subject and are never presented). `readyPid` is
   round-tripped and given `""`, never the garbage shapes
   (`"123|garbage|more|handoff"`) it accepts.

4. **Dialog composition is one dialog, one answer, no reuse.**
   Probes: making `open()` keep a previous `answered=true` stays
   green — no test reopens a used dialog and checks the reset of
   answered/allowed/pressMs/adjust (only `barDrag` reset is
   presented, via a copy). Never presented: `answer()` called
   directly, a Confirm release with code −1 and no press (the
   subject's sentinel hole), press-and-release after expiry,
   Cancel/Deny on release or repeat, navigation past the ends
   (Left from Deny, Right from Allow, Down from Deny), touch Deny or
   Checkbox sliding off target, touch before the first frame, and
   brightness repeats from a key held before the dialog showed. The
   press rule's centre is exact; its perimeter is asserted nowhere.

5. **BannerSlot's other half is unpresented.** Probe: breaking
   `hide()` of the pending banner stays green — only hide of the
   showing banner and a stale generation are presented. Also never
   presented: a notice and a toast with the same resolved text
   colliding, re-offer with a longer duration, offer after the
   showing banner's expiry without an intervening `tick`, zero or
   negative duration, and `tick` exactly at `untilMs` for the
   pending promotion (the gap boundary is exact, the expiry
   boundary is sampled at +500 ms).

6. **Layout is measured with one synthetic dialect and asserted for
   containment, not content.** `measure` is uniform per code point —
   no wide/narrow glyphs, combining marks, RTL, or newline in any
   text; footers are always short ("60 s left"), so the subject's
   unchecked-footer-width hole is never presented even though the
   containment loop would catch it if it were. Probe: omitting the
   footer line entirely stays green — line count, order, and text
   are asserted only for values (`...`), the check label's line
   count, and the too-much-text title count; deleting the title or
   rows from the fits case is likewise invisible. Degenerate inputs
   never presented: empty texts, zero/negative screen, bar at
   0/1/out of range, many rows. `checkRow` and `buttonEm` are never
   asserted.

7. **Constants split into pinned and self-oracle.** Arming, banner
   gap, expiry grace, and `secondsLeft` rounding are pinned to
   literals and their mutations go red. But `kMaxText` (64→16 green:
   the ssid assertion compares against the constant itself, and the
   literal-64 `cleanText` case passes its own cap), `kMaxToast`
   (200→20 green), `kMinScale` (0.6→0.3 green), and `kBannerLines`
   are read back from the header, so changing the shipped values
   changes the expectation with them. The 91-character reply bound
   is `EXPECT_LE` at one large-but-not-extreme combination; the
   truncation the subject review filed at extreme id/seq/uptime
   values is never presented.

## Cleared

- Allow by key and touch: press before arming, release-only,
  repeats, moving focus away, and another key's release all answer
  nothing; fresh press-and-release after arming answers, with
  `pressMs` pinned.
- Focus starts on Deny, box unticked whatever the request says,
  checkbox refused for usb_permission, options/default exactly
  deny/allow and deny, uppercase nonce refused, bad
  version/id/type/fingerprint/BSSID refused with the right
  `ParseResult`.
- Replies byte-exact for shown/busy/allow/deny; deny carries no
  nonce and `always=0` even when ticked; ready line byte-exact.
- `nanoCmdline` suffix shapes: exact path, with args, near-miss
  suffix, as an argument, bare name, empty.
- Battery Saver schedule levels bounded (5/80/leading-zero/junk/
  empty/numeric refused); brightness bar levels at ends/middle/steps
  and hit slop exact; brightness steps before arming, repeats step,
  release doesn't.
- Banner property grammar, toast/notice parsing, duration bounds,
  notice key charset, one-at-a-time with exact 2 s gap and
  newest-pending-wins.
- Layout containment (panel, lines, buttons, box) at 640×480,
  720×720, 1920×1080, 480×640; untrusted values cut before shrinking;
  too-much-text shrinks to minimum scale and reports not-fits.
- CI-wired: built and run by `test_nano_units.py` in the quick
  suite, no AOSP tree or device needed, no skip path in the suite
  itself.

## Gaps

Built and run from a base extract with the in-tree gtest stand-in,
not through `tests/run.sh` or CI; the harness name list was read at
base, and whether CI's g++ is present was not verified (the harness
skips without one). Fourteen named mutations, not exhaustive.
Caller behaviour (poll cadence, touch aggregation, which panel) is
the `NanoMenuPrompt.cpp` review's ground, not re-presented here.
Layout widths use the suite's own synthetic measure; no device font
or panel was involved.
