# Adversarial review: `linux/src/thimsy-padd/tests/shared_cases_test.cpp`

Review only; no fixes. Reviewed at queue base `373eaef6` (832 lines, 12 tests).
At linux-next tip `b7f38abd7` the file is +383/−351 net (the players half is
rewritten for player slots, `Mirror` → `Merger`, steps floor 400 → 1000,
merge-on floor 7 → 10); the devkeys/drivers halves and their floors are
unchanged, so findings 1–4 and 6–8 stand at tip, and finding 5 stands in
shape. PR #164 (`af0ddc04`) changes one comment line; all findings survive it.

Evidence: full read of the test, its three fixtures
(`nano/test/fixtures/devkeys/cases.json`, `players/cases.json`,
`padcodes/drivers.json`), the Makefile/CMake/CI wiring, and the subject
headers it drives. Built standalone with the Makefile's ASan+UBSan flags
(`MEM_FLOOR_KB=0`, out-of-tree): **12/12 passed**. Eleven fixture mutations
were then run against that binary; ten stayed green (listed under finding 1).
Deduped against the chords_test, router_lease_test, Router, Replay, and
padd-main reviews; where a theme repeats, it is cited, not re-argued.

## Verdict

The right idea, executed unevenly. Driving the shared JSON cases through the
daemon's own `Chords`/`Router`/`Mirror` — rather than only the shared
headers — is exactly the parity evidence OA-72/73 wants, and the players
half asserts exact call vectors, published keys, and LED counts per step.
But the harness trusts the fixtures' shape completely: unknown sections,
unknown fields, unknown `want` words, and deleted cases are absorbed
silently, several sections assert existence where the case means an exact
outcome, and the ComboStep interpreter rewrites the sequence it claims to
replay. The suite proves the cases it presents; it does not prove it
presented them.

## Medium-high

1. **Nothing pins the fixture schema, and the floors let cases vanish.**
   The three loaders (`:64-77`, `:478-491`, `:726-739`) discard the parse
   error and substitute an empty `Value`; only `TheFileLoads`,
   `PlayersThroughTheRouter`, and `EveryDriversButtonsByPosition` assert the
   document loaded, and `TheFileLoads` (`:132-138`) checks six sections for
   non-emptiness — `back_release` is not among them, and no section set is
   asserted exact. Unknown fields are ignored everywhere, and missing or
   mistyped fields fall through `asBool()`/`asInt()` defaults, so a new
   fixture field added for Android (the header's promise is that Android-only
   cases are "counted, not run", `:28-30`) would be silently neither.
   Floors sit well under actuals: chords 20 of 28 (`:412`), combo_step 12 of
   14 run (`:281`), players 400 of 424 steps (`:640`), drivers 10 of 14 rows
   (`:831`), back rule 10 of 11 / layer 8 of 9 (`:460-461`). Probe-verified
   green mutations: delete 8 chords cases; delete 2 run combo_step
   sequences; delete the smallest players case; delete 4 driver rows;
   delete a long-press back case; add a whole new devkeys section plus an
   unknown `overlay` field to a chords case; append `quit` to every
   combo_step `want`; remove one keycode from `combo_other_buttons.has`;
   typo a `Standard` driver family (finding 6); delete L2/R2 codes from
   every driver row. Only exact-count sections (function_hold 2,
   combo_other_buttons 2, hotkey_combo 19, merge_on 7) resist deletion, and
   even there a deleted case replaced by a duplicate of another is invisible:
   most sections carry no case identity to assert uniqueness or coverage by
   name.

2. **Skip logic can swallow cases without a trace.** A `home` flag skips a
   function_release case (`:143-146`; 7 of 14 already), any `held` step or
   non-fresh step skips a whole combo_step sequence (`:213-220`; 3 of 17),
   and a long plain-Back hold skips the layer half of back_release
   (`:440-443`; 2 of 11). The guards are `androidOnly >= 1` and
   `longPress >= 1` — they prove the skip path exists, not that the skipped
   set is the intended one. Marking more cases `home`, or adding one `held`
   step to a sequence Android later extends, shrinks padd's presented set
   while every floor still passes (finding 1's deletions are the same hole
   from the other side). FunctionHold's home cases are not even counted
   (`:173`). The skipped sequences are also the repeat/missing-key-up shapes
   the daemon can still meet from a flaky pad; "padd hears every edge"
   (`:29-30`) is an assumption the suite encodes rather than tests — the
   chords_test review's repeat/spurious-edge point applies here with the
   fixture's own cases as the unpresented evidence.

3. **ComboStep interprets the case instead of replaying it, and checks a
   subset of `want`.** Before each step the harness synthesises releases for
   every held non-combo key (`:246-257`), presses `BTN_WEST` for
   `other_held` regardless of the combo, clears the resulting actions
   (`:258`), calls `chords.setConfig(cfg)` even when nothing changed
   (`:238` — `setConfig` itself can drop a combo hold and end a function
   hold, `Chords.cpp:60-75`, so the harness perturbs the state machine it is
   measuring, in a way the daemon, which reconfigures on settings changes,
   does not), and rewrites `cfg.load` to whatever key the fixture flags as a
   hotkey (`:224-226`). What is then asserted is narrow: `armed`, hotkey
   presence, the pressed key's keep bit on down-steps only, and the deadline
   only when `want` mentions start/stop_hold (`:262-273`). Other actions in
   `out` — an extra quit, summon, or back — are never looked at; unknown
   `want` words are ignored (probe: `quit` appended to every step stayed
   green); on the 33 of 54 steps whose `want` is empty the deadline is
   unchecked, so a stale hold deadline can persist unnoticed; keep bits for
   keys other than the step's own are unchecked. The one `other_held` step
   and one `can_arm` step in the fixture are the entire presented evidence
   for those two gates, each through this rewriting lens.

4. **Existence assertions where the case means an exact outcome.**
   FunctionRelease, FunctionHold, and the BackRelease layer reduce the whole
   action vector to `has(...)` (`:162`, `:182`, `:455-457`): a tap that both
   summons and quits, or a Back release that emits Back *and* quick_menu
   (masked by the if/else precedence at `:455-456`), passes. The drivers'
   Home tap is the same shape (`:793`). Chords (`:401-410`) shows the suite
   knows the exact-vector form; these four sections do not use it, and they
   are the sections whose Android counterparts decide between exactly the
   outcomes being conflated. Function/FunctionHold actions are filtered out
   of Chords and cleared in drivers (`:405`, `:797`) — cited from the
   chords_test review, but here it also means the shared cases never pin
   padd's own output against Android's silence.

5. **Players: exact assertions around a host that cannot fail and pads that
   cannot differ.** `PlanHost::createMirror` always succeeds with a
   deterministic node name (`:507-511`), so the mirror-creation-failure path
   (Router review finding 4: non-atomic, loses a player) is unpresentable
   here; `padEvents`/`mirrorEvents`/`summonTap` discard everything
   (`:499-506`), so merged-input routing is asserted nowhere in this file.
   Every pad is identical — same caps `{BTN_SOUTH, BTN_EAST}`, vendor
   `0x1234`, product = id, name `Pad <id>`, `BUS_USB` (`:520-531`, `:557-558`)
   — so identity collisions (same vendor/product/name, a Bluetooth pad, a
   pad claiming the built-in's identity) never occur; time is always 0, so
   handle generation is exercised at one instant; display mode is set before
   `begin` and never changed mid-case (`:548-553`), though the row it models
   is a live setting. The initial `begin`/`attachPad`/`padReady` calls are
   cleared unasserted before the first step (`:563`), so a wrong initial
   merge/mirror state that the first step happens to correct is invisible.
   `arcSpec()` failure is `EXPECT`, not `ASSERT` (`:536`): a missing or
   broken device JSON degrades every players test to a default spec and a
   spray of secondary failures instead of one clear one, and only the ARC-D
   spec is ever presented. Expected wire values are built with the subject's
   own `assignValue`/`playerValue` (`:576`, `:607`, `:635`), so a format
   change that Nano's parser does not share is self-consistent here — the
   parity claim rests on Nano's tests reading the same header, not on this
   file. AHandleIsNeverReused pins exact handles 0/1/2/5000 but never the
   same-instant restart collision the Router review flagged, nor handle
   growth over a long uptime.

6. **Drivers: the family oracle defaults to Standard, and positions can be
   absent.** The expected family is a ternary whose else-branch is
   `PadCodes::Standard` (`:771-773`): any typo'd or newly added family string
   in the fixture is asserted as Standard (probe: `Standrd` stayed green).
   Vendor/product go through unchecked `strtol` (`:765-766`) — empty or
   non-hex becomes 0 and the classification is then tested against a node
   that is not the row's. Start and Select codes are skipped in the hotkey
   layer (`:782`), so no row's Start/Select code is ever verified by
   position — the two buttons the combo and function+Start depend on; L2/R2
   exist in only 6 of 14 rows and can be deleted from all of them green
   (probe). Duplicate codes within a row (two positions, one code) are not
   checked, codes not present in `keys` are not checked, and the mirror half
   presents only a fresh press of each face button under swap — no release,
   no held-at-toggle, no axes or triggers, tag always `kTagXbox` (`:812`)
   whatever the family. `kl`/`sdl`/`source` provenance fields are ignored,
   so a row can drift from its cited source unnoticed.

7. **ComboOtherButtons trusts the fixture's lists as the universe.** `has`
   (14 keycodes) and `lacks` (2) are presented as given (`:338-351`); nothing
   asserts the lists are complete, disjoint, or cover the pad-button set —
   deleting a `has` entry stayed green (probe). The only buttons probed
   beyond the lists are C and Z (`:354-356`). `armsWith` presents one fixed
   order — other button first, then combo buttons 0 and 1 (`:313-324`) — so
   other-button-pressed-after-arming, release-and-rearm, and a `lacks` button
   held on the *same* pad (only another pad is presented, `:349`) are
   unexercised; `combo.linuxCode(0/1)` assumes every combo has exactly two
   buttons. The keycode→evdev translation runs through the subject's own
   `kStandardButtons` table (`:290-305`), as does `codeOf` through
   `standardEvdevOf` (`:119`): a consistent swap inside that table is
   invisible here, which is precisely the Android-parity break this file
   exists to catch. The drivers fixture's raw evdev codes are the independent
   oracle; the devkeys sections have none.

8. **Chords and HotkeyCombo map a hand-copied field subset.** Chords
   translates nine named fields to store keys and forces
   `kOverlayPathKey = "a"` (`:368-387`): a fixture case that adds a field —
   an overlay-off case, a new flag — runs in the wrong world or with the
   field dropped, silently (probe: unknown field green). `fastforward` and
   `rewind` are mapped (`:377-378`) but no fixture case uses them, so those
   two store keys are unpresented here. Every chords case is the built-in
   pad, game/menu from two booleans with only one no-game case in 28.
   HotkeyComboFromTheStore asserts only `combo.value()` and `window()`
   (`:202-203`) from `chordConfigFrom`; the rest of the config the same call
   produces is unpinned in this file, and `stick_clicks` defaults to true if
   the field disappears (`:200`).

## Medium

- **Loader ergonomics hide the failure they report.** Parse errors are
  discarded (`err` unused in all three loaders), the static-once load means
  a corrected fixture path mid-process is never re-read, and the fallback
  path is `tracesDir() + "/../../../../../nano/test/fixtures"` (`:60-63`) —
  five `..`s of silent coupling to the tree layout. A malformed fixture
  surfaces as floor failures in sections that never assert the load.
- **Case identity in failures is thin.** Several sections trace only input
  booleans (`:150-151`, `:173`, `:433-434`); with duplicate-shaped cases a
  failure does not say which case, and SCOPED_TRACE is absent entirely in
  HotkeyCombo's value assertions beyond the name.
- **TheMergeKey samples the assign-replay space once.** A pre-existing
  request at seq 1 is ignored (`:659-674`), but replaying the same request
  after it was applied, seq 0/negative/huge, and an assign for a player
  beyond the published cap are unpresented; merge values are the fixture's
  seven, all through `begin` only — a merge value that changes while pads
  are placed is the players cases' `merge` step, which only ever writes
  `"1"`/`"0"` (`:571`).
- **Timing is single-instant.** FunctionHold ticks exactly at
  `kFunctionHoldMs` once (`:180`); boundaries come only from fixture `held`
  values, and `kMs = Chords::kMs` (`:50`) is the self-oracle the chords_test
  review already flagged. No section presents two edges in one `keys()`
  batch (chords_test finding 1), so batch parity with the daemon's real
  input path is unproven by the shared cases too.
- **Count guard is internal only.** If a whole `TEST` is deleted, the
  Makefile total drops with no floor (chords_test finding 12, cited); this
  file's internal floors are the only guard and finding 1 shows their slack.

## Checked / cleared

- The suite runs in CI: `tests/run.sh cxx` invokes the padd Makefile
  `check`, which wildcards `tests/*_test.cpp` and sets
  `THIMSY_NANO_FIXTURES`; CMake/CTest sets the same environment. Not a
  skip-in-CI suite.
- Players per-step assertions are genuinely exact: call vector, player of
  every listed pad, LED state and changed-only light count, published
  player keys including absence for unmirrored slots, the pads key in
  player order, merged pad and merged key (`:582-638`).
- Chords asserts the exact ordered action vector per case (`:410`), and
  BackRelease runs the shared rule itself over all 11 cases before the
  layer (`:436`).
- ComboOtherButtons' baseline (nothing held arms) and other-pad `lacks`
  presentation are the right controls; unknown key names in chords/combo
  steps fail loudly via `ASSERT_GE(code, 0)` (`:396`, `:341`).
- AHandleIsNeverReused presents the stale-handle request and proves it moves
  nobody, then proves the new handle works (`:699-712`) — the right shape.
- Display-mode invariance is presented across all four modes for every
  players case, not sampled (`:548`).

## Refactors, in leverage order

1. **Validate the fixtures as a schema, once:** exact section set per file,
   exact field set per case shape, known `want` vocabulary, unique case
   names/ids, and exact run/skip counts asserted against the fixture's own
   totals (run + skipped = total, skipped set named). This one change
   closes finding 1 and most of 2.
2. **Exact action vectors everywhere** (the Chords form) for
   FunctionRelease/FunctionHold/BackRelease/Home-tap, including padd's own
   Function/FunctionHold output where Android expects silence.
3. **ComboStep: assert the whole step** — full action vector, deadline on
   every step, keep set exact — and stop reconfiguring/releasing on the
   case's behalf; where the case abstraction needs state the pads don't
   have, say so in the fixture instead of synthesising it.
4. **A failing PlanHost variant** (createMirror refuses, event node absent)
   and non-identical pads (caps, vendor/product/name, bus) in the players
   harness; assert the initial begin/attach calls; `ASSERT` the spec load.
5. **Drivers: exact family match** (unknown family fails), checked hex
   parsing, required position set per row, duplicate-code and
   codes⊆keys checks, Start/Select presented through their chords.
6. **Independent translation oracle for devkeys:** pin the keycode↔evdev
   and position↔evdev maps against a table in the fixture (or the drivers
   rows) instead of the subject's standard table.

## Gaps

No device or daemon run; the Android side of the parity claim (Java/Nano
host tests consuming the same fixtures) was checked for existence, not
executed. Subject behaviour was read, not mutated — the probes mutated
fixtures against the unmodified binary, which is the false-confidence
direction this file is exposed to, but deletable subject behaviours were
not enumerated. Tip behaviour was assessed by diff, not by building tip.
