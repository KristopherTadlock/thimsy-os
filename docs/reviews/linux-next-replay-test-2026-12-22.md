# Adversarial review: `linux/src/thimsy-padd/tests/replay_test.cpp`

Reviewed at queue base `373eaef6` (404 lines, 15 tests). Current
linux-next tip `128b5ee5c` (verified by relay `ls-remote`, unchanged)
rewrites several scenarios for the players model (`place` for
`merge`/`mirror`, another player's chord is the game's, assign
1–16/0, a 21st trace `players`) and drops the `substr` assertion
below, but the helpers, the required-trace list, the unchecked-error
calls and the substring style are unchanged, so the findings stand
at tip. Review only — no fixes.

Evidence: full read plus `core/Replay.h`, `padd_test_util.h`, the
padd `Makefile`/`CMakeLists.txt`, `tests/run.sh` and
`.github/workflows/host-tests.yml`, and the 20 trace/golden pairs.
The base closure was extracted out-of-tree and built with the
Makefile's own ASan+UBSan flags (`MEM_FLOOR_KB=0`): 15 tests, 0
failed. Mutation probes below were run against that build.
Deduped against the `Replay.cpp` review (capture list, drain order,
label lifecycle, numeric truncation, rumble stand-ins — this file
is where those would be pinned, see finding 6), the
`mouse_mode_test`/`button_actions_test` reviews (their traces are
among the unrequired ones in finding 1), and the `router_lease_test`
review (lease identity).

## Verdict

The golden half is strong: every `.trace` in the directory is
replayed in-process and compared byte-for-byte, `err` must be
empty, `make check` repeats the same goldens through the
`padd-replay` binary, and CI's `cxx` mode runs that check, so the
suite is neither skipped nor count-floored anywhere it matters
less. The weaknesses are the guards around that core: the
required-trace list names only 13 of the 20 traces, so pairs can
vanish silently; four inline replays never check `err`, and the
helper's `FAILED:` prefix lets a failed replay satisfy substring
assertions from its partial output; and the inline scenarios —
the ones no golden covers exactly — assert substrings, so extra,
duplicated or wrong-device lines pass.

## Medium

1. **Seven traces can be deleted, pair and all, and nothing
   fails.** `GoldensMatch` requires 13 named traces (`:58-63`) of
   the 20 present; `button-actions`, `button-actions-launch`,
   `mouse`, `startselect`, `xbox-triggers`, `xform-buttons` and
   `xform-sticks` are not required, and there is no count floor
   here, in the Makefile (wildcard `TRACES`, total counted but
   never floored) or in `tests/run.sh`. Probe-verified: deleting
   the `mouse` and `xform-buttons` trace+golden pairs and adding
   an orphan `orphan.golden` still passes 15/15 — the orphan is
   never enumerated either, since only `.trace` files are listed
   (`:24-34`). The Makefile's binary-golden loop has the same
   wildcard, so it drops the same pairs. At tip the new `players`
   trace is likewise unrequired (13 of 21). The required list is
   the only deletion guard; it should name every trace, or the
   test should assert the exact set / a floor and that every
   `.golden` has a `.trace`.

2. **Four inline replays never check `err`, and a failed replay
   can still pass.** The helper (`:37-43`) encodes failure as
   `"FAILED: " + partial output` and leaves the reason in `err`.
   `MergeIsOnInEveryDisplayModeAndFollowsItsKey` checks `err` for
   its first two replays but not the merge-off and switch-off
   ones (`:252-257`); `LedsFollowThePlayer` checks only the first
   of three (`:309-313`). Probe-verified: appending a trailing
   error line (`99 swap 2`, unknown statement) to the merge-off
   scenario — so `runReplay` fails after printing
   `mirror xbox -> p2` — still passes all 15 tests, because the
   substring assertions match the partial output and nobody reads
   `err`. Any regression that makes those scenarios error late
   (after the asserted line) is green. The helper should assert
   success itself, or return the status for every caller to check.

3. **Inline scenarios assert substrings, so extra output is
   invisible.** 30 `EXPECT_NE(got.find(...))` and 12 absence
   `find`s, no exact-output comparison outside `GoldensMatch`.
   The absence checks are narrow: `SettingsReachTheHotkeyLayer`
   forbids `chord` and pad lines at four timestamps (`:183-187`)
   but not the same buttons leaking to `tap`, `keys` or a mirror,
   nor a store write; `AMirrorsButtonMapSummonNamesItsPad`
   forbids only `30 p2` (`:215`), so the chord also reaching
   `pad`/`tap` twice passes; `InterceptIsALeaseNotTheKey` never
   checks what the close at 40 restores to the pad after the
   asserted `set` line; `TheEmergencyHoldDropsEveryLease` checks
   one lease and the absence of one stage verb. Duplicated
   lines, wrong-device copies and reordered blocks outside the
   asserted substrings all pass. The goldens mitigate this for
   shared paths, but the inline-only behaviour (merge in every
   display mode, assign swap ordering, `leds` with no names, the
   Vibration Device) is exactly what no golden pins exactly.

## Medium-low

4. **`Errors` checks only the error string.** All 17 cases
   (`:89-126`) ignore the helper's return value, so a
   `runReplay` that set `err` but returned success — breaking
   the `Replay.h` contract the daemon-side caller relies on —
   passes; partial output before the error is never asserted,
   although the header promises what was printed stays printed.
   The unreadable-device case is a substring match, so a wrong
   line number or a different failure naming the file passes.

5. **One missing golden masks the rest of the in-process loop.**
   `ASSERT_TRUE` on trace/golden reads (`:67-68`) aborts
   `GoldensMatch` at the first unreadable pair; probe-verified
   with `action-menu.golden` removed and `xform-sticks.golden`
   corrupted — only "no golden" is reported. The Makefile's
   binary loop still checks every trace, so `make check` as a
   whole does not mask, but a developer running just this binary
   (or the CMake/CTest path) sees one failure per run.
   `traces()` also conflates an unopenable directory with an
   empty one (`:26`), so a wrong `THIMSY_PADD_TRACES` reports 13
   missing traces rather than the bad path, and a directory or
   symlink named `x.trace` is enumerated as a trace.

6. **The `Replay.cpp` review's findings have no pins here.**
   `Errors` covers 17 malformed-trace cases, but none of the
   accepted-silently classes that review probe-verified:
   duplicate labels, overflowing/truncating numbers
   (`tap 4294967296` → client 0), `virtual=1 virtual=0`
   stickiness, a capture-listed non-gamepad, rumble/chord drain
   order, replug after `gone`. Nor do the inline tests cover
   `sync` (one golden line), `ff stop/erase/gain`, or a
   `profiles` error. Fixing any of those in `Replay.cpp` would
   land with no test here turning red first, and regressing them
   after a fix would stay green.

7. **Small dead weight.** The helper's `dir` parameter (`:37`)
   is never passed by any caller. `kXbox`/`kMergeOff`/
   `kEightBitDo` sit outside the anonymous namespace (`:218-237`)
   unlike `kArc`/`kOverlay`. `EXPECT_EQ(got.substr(got.find(
   "50 assign")), ...)` (`:292`) throws `std::out_of_range` when
   the line is missing — probe-verified the stand-in catches it
   and fails the one test, but the `got` dump is lost; tip
   removes this assertion. `EXPECT_LT(find("10 assign pad"),
   find("unmerge"))` (`:276`) is vacuous if `unmerge` is absent,
   saved only by the substring checks after it.

## Cleared

Exact byte-for-byte golden comparison with `err` checked and
`SCOPED_TRACE` naming the trace; sorted enumeration; the 13
required traces do fail if deleted or if the traces directory is
wrong; a trace without a golden fails; the same goldens run
again through the ASan `padd-replay` binary in `make check`,
which CI's `cxx` mode runs (`host-tests.yml` → `tests/run.sh
cxx` → padd `check`), with the test wildcard-globbed in both the
Makefile and CMake (CMake's `THIMSY_BUILD_TESTS` is off by
default, so the Makefile is the real path, and it sets
`THIMSY_PADD_TRACES` absolutely); device JSON is the shared
`linux/board/...` file, not a copy; LF endings are pinned by
`.gitattributes`; base build and run verified here, 15/15.

## Refactors, in leverage order

1. Require every trace by name (or assert the exact set plus a
   floor) and check `.golden`↔`.trace` pairing both ways.
2. Make the `replay()` helper assert success/`err` itself, with
   an explicit opt-out for `Errors`, which should also assert
   the return value and partial output.
3. Compare inline scenarios exactly (full expected output), or
   at least assert line counts and the absence of the other
   devices (`pad`/`keys`/`tap`/`p<N>`) at the asserted times.
4. `EXPECT_TRUE` with `continue` in the golden loop instead of
   `ASSERT_TRUE`; report an unopenable traces directory as such.
5. Add `Errors`/inline pins for the `Replay.cpp` review's
   accepted-silently classes as they are fixed.

## Gaps

No device run; the daemon host was read via the prior reviews,
not executed. Tip assessed by diff (`replay_test.cpp` rewritten
in the players change, 21 traces), not by rebuilding at tip. The full padd `make check`
(all suites, binary goldens, device `--check`) was not run —
only this test binary and the probes above. Whether any current
golden is stale relative to hand-derived expectations cannot be
told from the test, since `make golden` regenerates them from
the code under test.
