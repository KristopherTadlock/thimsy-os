# Adversarial review: `linux/src/thimsy-padd/tests/router_lease_test.cpp`

Queue base `373eaef6` (861 lines, 35 tests in 5 suites). At current
linux-next tip `b7f38abd7` the file is +25/−4: the mirror host seam is
renamed (`playerEvents`/`createPlayer`) and one test is added
(`AFunctionHoldFromUnderTheMenuLeavesTheGameItsButtons`, the chords
menu-close-under-held-function case). None of the findings below is
fixed by that delta. PR #164 (`af0ddc04`, DraStic removal) does not
touch the file. Review only; no fixes.

Evidence: standalone ASan+UBSan build of the base closure via the
padd Makefile (`MEM_FLOOR_KB=0`, out-of-tree objects), **35/35
passed**. Ten subject mutations rebuilt and run: nine stayed green
(each named below), one was caught. Deduped against the `Router.cpp`
review (Browser/Mouse axis desync, combo after pad gone, mirror-move
atomicity, queued actions after intercept, per-app rules ungated,
sync bypassing dock wake, handle generation) and the `chords_test.cpp`
review (multi-edge batches, menu-close chord at base, no count floor
in the padd Makefile — cited, not re-raised).

## Verdict

Strong where it looks: lease-before-summon ordering with exact call
sequence, last-holder close with an exact call vector, held buttons
released in one batch with one SYN, emergency ordering, thaw timing
pinned at −1 ms and at the deadline in both action tests, Back-hold
ack/reassert/recover sequence, keep-running package table with
prefix/continuation/RetroArch cases, button-tap release leaving a
player-held button down in four arrangements. The false confidence
is in client identity (every summon/raise test has exactly one tap
client), in what the fake host throws away (mirrors, axes), and in
state machines exercised exactly once (go-home recovery, resume
identity, request parsers).

## Medium-high

1. **Multi-client lease identity is never presented.** A summon, a
   Back-hold raise and (through the summon path) a two-finger tap
   lease *every* connected tap client (`Router.cpp:617`, `:896`),
   but every such test connects exactly one client (`:155`, `:470`,
   `:555`). Mutating both loops to lease only the first connected
   client passes 35/35. The untested shape is the dangerous one:
   overlay plus a second tap client connected, summon, overlay
   closes — the bystander still holds a lease, intercept stays on,
   and the pad belongs to a menu that no longer exists. Related
   identity edges never presented: duplicate `lease on` from one
   holder, `lease off` from a non-holder while another holds,
   `tapGone` for a never-connected id, and a client id reused after
   `tapGone` (identity is a bare `int`, no generation).
   `tapRequest` also inserts the caller into `tapClients_`
   (`Router.cpp:705-708`) whether or not it ever connected and
   whether or not the request is refused; deleting that insert
   passes 35/35, so a refused `frobnicate` from an unknown id
   silently enrolling it for the next summon's lease-all is
   unpinned either way.

2. **The fake host discards mirrors, and the fixture has no axes.**
   `mirrorEvents` is an empty override and `createMirror` always
   fails (`:47-56`); the ARC fixture declares keys only (`:90-95`).
   So `setIntercept`'s per-mirror release batch and axis centring
   (`Router.cpp:669-681`, the Q4 "every axis centred" half of the
   pass rule) are never asserted — `HeldButtonsAreLetGoInOneBatch`
   covers two merger keys. The same hole covers
   `releaseIntoGame`'s mirror releases on a keep-running resume
   and a button-action tap on an external/mirrored controller
   (`releasePadTaps` is only ever driven for the built-in pad).
   An external pad holding a stick deflected as the menu opens is
   exactly the stuck-input class this file exists to prevent, and
   it cannot be expressed in this fixture.

3. **`setIntercept` side effects are deletable green.** Deleting
   `buttons_.setIntercept(on)` (a button-action press under way is
   forgotten when the menu takes the pad) passes 35/35; deleting
   `propagateTriggerChord()` (menu shown/hidden ends or resumes a
   trigger chord) passes 35/35. No test starts a long button
   action or a trigger chord across a lease transition. By
   contrast `hot_.setHeld(...)` is genuinely pinned — deleting it
   fails 2 tests — which shows the suite can hold this line where
   it tries.

4. **Go-home recovery is a single pass through the state machine.**
   Deleting the `goHomeFails_ = 0` reset on raise
   (`Router.cpp:620`) passes 35/35: a second Back-hold after a
   recovered first one, recovering on its first missed ack instead
   of reasserting, is untested. Deleting the stage-pid guard on
   the recover path's `overlay-reset` (`Router.cpp:650`) also
   passes: `BackDev` always has a stage that answers, so recover
   with no stage, or a stage that does not answer, is never
   presented (the quit path's stage-down fallback is tested at
   `:290`; the reset path's is not). Ack identity is exact-match
   only: a stale ack below the sequence, an ack ahead of it, a
   pre-existing `go_home` above both, and a second Back-hold while
   a check is already pending are all unpresented. A raise with
   *no* tap client connected — leases empty, intercept stays off,
   but `show_overlay` and `go_home` still written — is likewise
   absent; the no-client case is tested for summon (`:173`) but
   not for Back-hold.

5. **Tap request parsers are sampled, not bounded.** Deleting the
   `code <= KEY_MAX` bound (`Router.cpp:722`) passes 35/35; the
   refusal set is `key 304`, `key 1x`, `key `, `frobnicate`
   (`:237-240`). Never presented: `key 0`, a negative, an
   overflowing number (`strtol` saturation into the allowed-set
   check), `key +59`, leading whitespace, a key request from a
   client holding no lease, and a second key request while the
   first tap is still down. The action request is similar: no
   test for `action menu` with no profile or no menu action in
   the profile (the fallback), a duplicate `action menu` before
   the thaw, re-leasing before the thaw fires, the requesting
   client still holding its own lease (only *another* client's
   lease is tested, `:276`), or an emergency/quit landing inside
   the thaw window.

## Medium

- **Resume identity is one launch deep.** Shrinking
  `kGoneLaunchesKept` from 16 to 1 passes 35/35. A→B→A with another
  launch intervening, a stage pid reused by a genuinely new launch
  (false resume releasing held keys into it), `keep_running`
  toggled while parked, and resume with axes deflected, a mirror
  pad held, or a `key_hold` key down are all unpresented; only L1
  on the built-in pad is checked (`:664`). In the package table,
  `neverKept` is exercised only via RetroArch — the DS-player
  branch, a continuation gap (`_2` present, `_1` absent), and
  whitespace/case variants in the list are absent (`:499-518`).
- **Two-finger tap's intercept term is deletable.** Removing
  `intercept_ ||` from `menuShown` (`Router.cpp:571`) passes
  35/35: the shown-menu cases all also have `show_overlay=1` in
  the store (`:562-574`). A lease held with `show_overlay` still
  `0` (lease-first raise) would double-summon. Also absent: a
  two-finger tap with no tap client, and one under a *dirty*
  function hold (chord already used), where the clean-hold test
  (`:543`) does not apply.
- **Emergency boundaries.** The 10 s emergency is ticked once at
  exactly 10 s (`:215`): no −1 ms check, no release-just-before,
  no emergency with no stage or a stage that does not answer, no
  re-lease/summon after an emergency (clients stay connected), and
  no interplay with a pending go-home check. Its deadline is
  never asserted through `nextDeadlineNs` (the go-home, key-tap
  and pad-tap deadlines are).
- **Suppression after lease-off is unasserted.** Held buttons are
  released on lease-on, but no test keeps a button physically
  held through lease-off and checks the game does not see a fresh
  press, nor releases under the menu and checks nothing is
  replayed. That is the other half of the Q4 pass rule quoted at
  `:195`.
- **Profile-read identity edges.** Direct game switch with no
  empty-pid gap, launch ending entirely (stage and game pids
  cleared — are hotkeys cleared?), a profile load that fails and
  whether it retries on the next settings change, and safe-mode
  flipping between launches are unpresented (`:307`, `:830` pin
  the happy counting only).
- **Button actions beyond the tap.** A long action across a lease
  transition, an action firing while intercept is on, two
  different tapped buttons overlapping, and invalid rule data
  (count/code out of range) are absent; the tap-release cases
  themselves are thorough (`:733-807`).
- **Fixture failure masks itself.** `arcSpec()` and `BackDev` use
  `EXPECT_TRUE` on spec load (`:74`, `:448`), then index
  `caps[buttons]` / `caps[keys]` with a possibly −1 source index:
  a broken device JSON turns a clean failure into UB in the
  fixture. `ASSERT` belongs there.
- **Existence assertions dominate.** `called()`/`at()` see only
  the first occurrence (`:67-72`); duplicate `intercept on/off`,
  duplicate `stage close`, or an extra summon are free in most
  tests. Only two tests assert an exact call vector (`:189`,
  `:472`). The count/skip-floor gap in the padd Makefile is the
  chords review's finding, cited not re-raised.
- **Self-oracles, mostly harmless.** Requests are built from the
  `pp::kTap*` constants, but the wire strings themselves are
  pinned literally in `protocol_tables_test.cpp:75-76`, so this
  is cleared. `HotkeyRouter::kTapNs` is used in one deadline
  expectation (`:715`) but the 100 ms tick that follows pins the
  value in practice.

## Checked / cleared

- Lease-before-summon ordering, mirror key written after
  `interceptChanged` and before the summon record (`:155`).
- Intercept key is a mirror only; a stale `1` at start changes
  nothing (`:145`).
- Last-holder close exact sequence; non-holder close is a no-op
  (`:180`).
- Emergency drops all leases before `overlay-reset`, never quits
  (`:205`).
- `hot_.setHeld` on intercept transitions (mutation caught, 2
  failures); a lease request lets a held `key_hold` go (`:340`);
  a no-client summon does not stall a running sequence (`:356`).
- Thaw timing at −1 ms / at deadline, both under no lease and
  under another client's lease (`:246`, `:276`).
- Quit routing: stage, stage-down fallback to session, no-stage
  session (`:283-305`).
- Back-hold raise ordering, sequence above a stale ack, reassert
  then recover, kept-app table including prefix and continuation
  cases (`:460-538`).
- Keep-running resume releases the held key and suppresses its
  later release; new launch / keeps-none release nothing
  (`:664-691`).
- Button-tap timing, re-tap let-go-first, player-held button
  surviving tap release in four arrangements, menu taking the
  pad releasing a tapped button before `intercept on`
  (`:710-807`).
- Profiles read once per launch and once per game switch
  (`:307`, `:830`).

## Refactors, in leverage order

1. Give `LeaseHost` a mirror/external pad and record
   `mirrorEvents`; add axes to the ARC fixture caps. Assert the
   mirror release batch and axis centring on lease-on and on
   resume.
2. A two-client summon/raise test: bystander lease keeps
   intercept on after the overlay closes — pin whichever
   behaviour is intended, and the unknown/refused-client
   enrolment in `tapClients_`.
3. Drive a long button action and a trigger chord across a lease
   transition so `buttons_.setIntercept` and
   `propagateTriggerChord` are pinned.
4. Second go-home cycle after recovery, recover with stage
   absent/down, stale/ahead ack, raise with no tap client.
5. Parser bounds table for `key`/`action` requests (0, negative,
   overflow, sign, whitespace, non-holder, duplicate, re-lease
   during thaw).
6. Resume identity: A→B→A, pid reuse, cap eviction; DS-player
   `neverKept` case.
7. `ASSERT` in fixture spec loads; exact call vectors where
   duplicates would matter.

## Gaps

No device run; daemon-side tap socket behaviour (who may connect,
client id allocation/reuse) is outside this file and was not
reviewed here. Tip delta read as a diff, not re-run. Mutations
were run against this suite only — some deletable behaviours may
be pinned by sibling suites (`hotkey_router_test`, `io_test`,
replay goldens), which were checked for the wire-string pin but
not mutation-tested.
