# Adversarial review: `linux/src/thimsy-stage/tests/e2e/test_e2e.py`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (661 lines, 27 tests). The real
`thimsy-stage` binary runs against a fake session on the launch
channel, a fake game (this file with `--game`), fake overlay/rescue
shell scripts, and a fake cgroup tree of plain files; the test plays
the kernel for `cgroup.kill`. Wired into CI: `make e2e` (ASan/UBSan
binary) ← stage `make check` ← `tests/run.sh cxx` ← host-tests.yml.
Current linux-next tip (`fe5b0e7a`) changes the file +169/−7
(close-grace/CPU-menu tests: clean close-now save-wait, per-launch
grace from launch.json, CPU-menu power/close-game); the harness and
the gaps below are untouched by that delta, so the findings stand at
tip. Deduped against the `Stage.cpp`, `StageCore.cpp` and
`stage_core_test.cpp` reviews — the subject findings there (park
composition, uid-only stage.sock, unbounded drains, bare-pid
signalling, act-failure log-only) are cited where this suite was the
place they could have been caught, not re-raised as subject bugs.

Evidence: full read of the file, the stage Makefile and
`tests/run.sh` wiring. Built the stage from a base extract with
ASan/UBSan on this VM (the Makefile's 6 GB guard was not bypassed;
same sources/flags, manual link) and ran the suite: **26 passed,
1 skipped** (the read-only-freeze test skips as root) in 16 s.
Three mutation probes, all stayed green (below). No device, real
cgroup, DRM lease or uevent run.

## Verdict

This is the right E2E shape and much of it is exact: spawn fd names
asserted per kind, `hello 1` byte-exact, ladder timing floored,
CONTENTLESS-without-newline reproduced faithfully, Between/next
driven through the real channel with the same overlay kept. The
blind spots are whole surfaces the harness never presents — park,
the lease verb, unplug, game stderr/game.log, peer identity — and a
fake cgroup/kernel that always cooperates, so the failure arms the
shell reviews flagged are exactly the ones with no E2E witness.

## Medium-high

1. **Keep Running (park/unpark) has no E2E at all.** No test sends
   `park` on stage.sock or `unpark` on the channel (grep: zero
   occurrences); `--sock-fd` is never passed. Mutation-verified:
   renaming the `park` verb in `Protocol.cpp` so it is refused
   leaves all 27 tests green. Park is the composition the
   StageCore review found most broken (park flag beside the phase,
   close-keep/next/unpark composing wrongly, park not stopping
   serving) and the shell review's `--sock-fd` park hole — none of
   it can regress here because none of it runs here. The `lease`
   verb (game asks stage.sock for the display-lease fd) is likewise
   never sent; only the overlay's inherited fd 9 is checked.

2. **The fake kernel always cooperates, so cgroup failure arms are
   unwitnessed.** `kill_game_as_the_kernel()` kills the game and
   writes `populated 0` unconditionally; no test leaves
   `populated 1` (unkillable game), makes `cgroup.kill` unwritable,
   feeds malformed/partial `cgroup.events`, or mismatches
   `cgroup.procs` against the spawned pid. Freeze is a plain file
   that accepts every write except in the one chmod test (which
   skips as root, i.e. in this VM and any root CI): frozen readback
   disagreeing with the write, and freeze succeeding while the
   game is not in the cgroup, are unpresented. The stage's
   checkCgroup-after-spawned/exited and kill-fallback paths
   (Stage.cpp review, cleared list) therefore have no E2E that
   would notice their removal in the failure direction.

3. **Game stderr and game.log are never exercised.** The fake game
   writes nothing to stderr in any mode, and no test reads
   `log_dir/game.log`. Mutation-verified: pointing the stage's
   game.log open at `/dev/null` leaves all 27 green. The unbounded
   `onGameErr` drain and append-forever game.log (Stage.cpp
   finding 3 — a spewing emulator starving the ladder thread) sit
   behind a pipe this suite never fills; a stderr flood, a partial
   final line, and log-dir unwritable are all unpresented shapes.

## Medium

- **Peer identity is one shape: the test itself.** Every verb is
  sent from the test process (same uid as the stage, no
  SO_PEERCRED variation, no second connection held open, no
  connection flood, no silent peer). The uid-only authorisation,
  16-connection cap with no idle timeout, and parked-stage serving
  findings (Stage.cpp 1–2) cannot be witnessed; `freeze` refused
  on stage.sock pins verb routing, not peer class. Tip's
  launch-uid lease-only split is likewise untestable here as
  written — the harness would need a second uid or a peer stub.
- **Unplug/external output never presented.** Every stage runs
  `--no-uevents --output DSI-1 --display kms`; `write_launch`'s
  `display` parameter is only ever the default. The
  switch-to-external-without-uevent-socket finding (Stage.cpp 6)
  and the unplug ladder/watchdog compositions (StageCore 5) have
  no E2E; a panel→HDMI switch is exactly the `next` shape the
  suite does drive, minus the output change.
- **RetroArch answers are instant and well-formed.** The fake game
  answers every `GET_STATUS` immediately, in one write, with the
  expected dialect (plus the one CONTENTLESS case). Unpresented:
  no answer (toggle timeout), a partial line completed later, a
  forged/lookalike `GET_STATUS` line on stdout, `PLAYING` glued to
  game output, RA exiting mid-pause, and `ra` commands while
  paused/ending. The bare-prefix contentless/status matching and
  partial-`writeRa` findings (Stage.cpp mediums) live in exactly
  those shapes.
- **Overlay/rescue failure is one crash, once.** Restart after
  SIGKILL is pinned for both, but crash-loop give-up
  (`overlay.path=none`), backoff timing, exit-0 vs signal,
  exec-failure (missing/non-executable overlay), and reset during
  starting/backoff (`overlay-reset` is never sent) are
  unpresented — the StageCore finding-2/4 shapes. The overlay and
  rescue stand-ins also never speak: no heartbeat from the
  overlay itself (the test sends it), no `path` from the hook
  process, so the real peer flows are simulated by the test, not
  by the children.
- **Channel robustness is happy-path plus one spawn-failed.** No
  channel close mid-run, garbage/oversized packet, duplicate
  `spawned`, `exited` with a wrong pid, `spawned` for a pid
  already dead, or fds beyond the named set. Session-message
  identity findings (Stage.cpp medium) are unwitnessed. `recv()`
  also caps at 512 bytes/4 fds and `verb()` at one 512-byte
  packet, so a reply that grows past that truncates silently in
  the harness rather than failing.
- **`start_ms` magnitude is unpinned.** The launch-guard test
  asserts only `0 < start_ms <= boot_ms`. Mutation-verified:
  writing CLOCK_BOOTTIME **seconds** instead of milliseconds
  stays green — Nano's guard would read a start ~1000× too old.
  A lower bound (within the test's own lifetime) pins it.
- **"Overlay first" is not actually ordered.** The start test
  waits for the overlay pid, then calls `spawn()`, which reads
  the already-buffered `hello`/`spawn` packets; a stage that sent
  `spawn` before starting the overlay passes. Ordering needs the
  channel read interleaved with the overlay-pid wait (or a
  timestamp), not sequential waits on buffered packets.
- **No count floor, and unset binary is a green run.** Directly
  run without `THIMSY_STAGE_BIN`, all 27 skip and unittest exits
  0 (probe-verified). The Makefile sets the variable, so CI is
  safe today, but nothing in the suite or `run.sh` parses a test
  count: deleting tests, or a future wiring change dropping the
  env var, stays green. Same shape as the count-floor findings
  in sibling suites, this file's instance.
- **Status assertions are substring-only.** `state=`, `reasons=`,
  `toggled=`, `heartbeat=`, `rescue=` are `assertIn` fragments;
  fields can be dropped, duplicated or reordered green, and
  `reasons=none` would also match a hypothetical
  `reasons=none,rescue`. Exact-status pinning exists in the core
  tests; the shell's rendering of it is only sampled.
- **Harness cleanup can mask and leak.** `close()` kills
  overlay/rescue by pid read from files (pid-reuse race; a leaked
  child that never wrote its pid is never killed and holds the
  tmp dir), kills only the game's main pid (its process group,
  `start_new_session=True`, survives), and `Stage.__init__`
  failure after `Popen` orphans the stage because `start()`
  appends to `self.stages` only after construction. A failing
  test can therefore leave `sleep 1000` children and a stage
  behind for the next test/CI job. `tearDown` close() raising
  (tmp cleanup over still-open files) would also mask the real
  failure.
- **Timing constants are one-sided.** Ladder ≥5.5 s with a 10 s
  kill wait, watchdog reset within 4 s, overlay restart within
  3 s, and a fixed `sleep(1.6)` for "not restarted yet" — the
  last is a flake source under CI load in the false-failure
  direction, while a watchdog/restart that became much *faster*
  than designed (busy respawn) passes everywhere. No upper-bound
  assertion on respawn/watchdog periods except the waits
  themselves.

## Cleared

Exact spawn fd-name sets per kind and `hello 1`; ladder shape
(two SIGTERMs, ≥5.5 s, then cgroup.kill) and close-now sending no
signal; CONTENTLESS no-newline handling end to end including the
next answer not gluing; session `close` reporting
`closed graceful` vs `close now` reporting nothing; freeze/thaw
reason visibility in status and the unanswered-thaw-failure
regression (where not root); lease fd 9 inheritance across overlay
restart and its absence without a lease; rescue lifecycle keys
(`rescue_active`, `init.svc.nano-rescue`) including death with
menu up; Between/next keeping the same overlay, drawn-key
hand-over, `next` refused while running with RA pipes intact, and
Between close exiting 4; drawn/start/display key clearing on exit;
CI wiring through `tests/run.sh cxx` with the ASan binary.

## Refactors, leverage order

1. Add the park/unpark E2E (including `--sock-fd` and a held-open
   connection across park) and the `lease` verb — the largest
   unwitnessed surface, and where the subject reviews found the
   most composition bugs.
2. Make the fake kernel adversarial: populated-stays-1,
   kill/freeze write failures without needing non-root (directory
   in place of the file, or a FUSE-free trick), malformed events,
   procs/pid mismatch.
3. Give the fake game a stderr mode (flood, partial line) and
   assert game.log; give RA a silent/forged/partial answer mode.
4. Pin `start_ms` from below, exact status strings, overlay-first
   ordering, and a test-count floor / fail-if-BIN-unset under
   `make e2e`.
5. Harness hygiene: register the stage for teardown before
   `Popen` can orphan it, kill process groups, and reap by pidfd
   where possible.

## Gaps

Suite run from a base extract with a manually linked ASan binary,
not `make check` (6 GB guard refused on this VM, not bypassed) and
not in CI; the root-skip means the thaw-failure test did not run
here. Three named mutations only, not an exhaustive pass. Tip
delta (+169/−7) read as a diff summary, not re-run. No real
cgroup/DRM/uevent/device behaviour; peer-uid claims are by harness
construction.
