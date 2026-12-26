# Adversarial review: `nano/platform/linux/tests/monitormodes_test.cpp` (580 lines)

Queue base `373eaef6`; the test and its subject
`nano/platform/linux/MonitorModes.cpp`/`.h` are byte-identical at
linux-next tip `14b93135`, so all findings stand at tip. Review only —
no fixes, no merges. The shared rules and verb contract
(`NanoMonitorPolicy.cpp`, `NanoMonitorHolder.cpp`) have their own
suites still in the queue and were read only to map what this suite
presents; findings below are about the Linux glue this file owns
(Env, pick/lit/tick/panels/command, EDID/session/store files, props,
`mainCommand`, the SIGTERM marker), not re-filings of the
NanoMenuMonitorMode or display_test reviews.

Evidence: suite built from a base extract (the mk.d source list:
MonitorModes + NanoMonitorPolicy + NanoMonitorHolder, with local
property/log stubs) under ASan/UBSan: **16/16 passed**. Eighteen named
subject mutations probed; **all eighteen stayed green** (named per
finding). Harness read at base: `mk.d/monitor-modes.mk` registers the
binary in `platform.mk`, whose loop parses only the summary line and
totals it — no name pinning or count floor for this suite (the
platform.mk shape already filed for display/launcher, cited not
re-counted).

## Verdict

The centre is exact and well chosen: Auto taking the EDID native size
with the applying marker, a trial splashing again on the render
thread while the worker waits, keep storing and the next Nano holding
it, revert on timeout, a mode that never lights reverted with the
exact error, a crash dropping the mode it was applying, keyless
monitors keeping a mode until unplugged (live move to the panels and
start-on-panels both), Dual Screen refusing under-50 Hz, Main Screen
answers mapped to system_server's text, and two real-child SIGTERM
tests including the second-signal race. Mode-index mapping through
the interlaced/4K filtering is genuinely pinned (picks assert DRM
indexes 0/1/2/5). The weaknesses are identity and failure: one
connector, one mode list, one valid EDID, a fake Env that cannot
fail, and nearly every production string (paths, props, the monitor
key) referenced through the subject's own constants, so the suite
agrees with whatever the subject says they are.

## Medium-high

1. **Monitor identity is presented in one shape, through
   self-oracles.** Every pick is `HDMI-A-1` with the same `modes()`
   list and either the one valid EDID or none. The store/session/
   running files, the EDID/status sysfs paths and the props are all
   addressed via `mm::kStoreFile`, `mm::edidPath(...)` etc., never as
   literals: changing `edidPath` to `card1-…` is green, changing
   `kStoreFile`'s path is green (both probe-verified) — yet those
   strings are contracts with sysfs, the session and the next Nano.
   The monitor key itself is never asserted: replacing
   `monitorKey(facts)` with a constant hex key is green, because no
   test ever presents a second monitor (different model, same model
   on another connector, same connector after a swap) sharing the
   store. The invalid-EDID identity branch is likewise deletable:
   replacing the SHA-256 fallback id with `"none"` is green, since
   no test presents a present-but-unparseable EDID (bad checksum,
   truncated, empty file, no name descriptor, product id 0 — the
   shapes that decide stored-vs-session-only and whether two
   different keyless monitors collide under `connector:none`).
   And the EDID's native size and the KMS preferred flag name the
   same mode in the fixture, so neither is isolated: ignoring
   `preferred` entirely (`atConnect` never set) is green.

2. **A changed monitor/mode list on a live Output is never
   presented.** Deleting the reconnect condition down to
   `if (!connected_)` is green (probe-verified): no test re-picks
   with a reordered/shrunk mode list, a different preferred mode, a
   different EDID/native size under the same modes, or a second
   connector, although `pick`'s change detection (uniqueId, mode
   list equality) is the only thing that tells the Holder a KVM/dock
   swap happened. The `pick` returns -1 contract (no listed mode:
   empty list, all interlaced, all unlisted) is also never
   presented — returning 0 instead is green — so the caller's
   fallback rule has no pin at this seam. `lit()` before any pick,
   after `panels()`, or with `picked_ == -1` is unpresented too.

3. **The fake Env cannot fail, and the real Env is barely
   presented.** `FakeEnv::writeFile` always succeeds, reads are map
   lookups, props always take. So none of the failure semantics are
   pinned: store write failing under a `keep` that still answers
   "kept", session write failing, running-marker write failing (the
   next start then settles as clean), EDID/status read errors
   (status unreadable is treated as unplugged in `panels()` — the
   keyless test relies on a missing status file without naming that
   conflation), or a corrupt/partial store file at start.
   `Env::real()` is exercised only for `writeFile`'s happy path and
   `removeAtTerm`: the atomic tmp+rename, parent creation, mode,
   fsync, fixed `.tmp` name under concurrent writers, symlink
   shapes, `readFile` on a directory/FIFO/huge file, `removeFile`,
   `prop`/`setProp` and `nowMs` are all unpresented, although the
   store/session/running-marker durability story rests on them.

## Medium

4. **UHD and Dual Screen prop dialects are one spelling each.**
   `uhd()` is never true in any test: making it always false is
   green, so the 4K-listed path and the `"1"/"y"/"yes"/"on"/"true"`
   spellings (and near-misses) are unpresented. Dual Screen presents
   `"dual"` + cap `"1"` and `"dual"` + no cap; weakening the cap
   check to any non-empty value is green, as are cap spellings, the
   exactly-50 Hz boundary, a stored/trial mode under 50 Hz already
   held when Dual Screen turns on, and toggling dual mid-trial.

5. **Command and Main Screen edges are one dialect each.** Through
   the glue only `list`/`try`/`keep` run: `auto`/`forget`/`revert`,
   try of an unlisted/interlaced/4K-without-uhd mode, malformed try
   args, keep with no trial, and a second try during a trial are
   unpresented (the Holder suite covers verbs, not this dispatch +
   `saveSessionLocked` composition). An unknown verb is never
   presented — deleting the verb check so it falls into the Holder
   is green; `gammaos-main` is presented only before any splash,
   with its output unchecked. In `mainCommand`, only `try panel…`
   and `keep` successes run: widening the prefix match to any
   `"try…"` (so `try monitor` would answer "trial panel 15") is
   green, error text is passed through unexamined (a session error
   containing a newline would forge extra answer lines), and the
   wait is asserted against `mm::kMainWaitMs` itself — changing
   3000 to 30 is green. Session text likewise: `formatSession`'s
   skip of empty/space/tab/newline ids is deletable green;
   `parseSession` duplicates (last wins), CRLF, and junk-line
   preservation/removal in the start-on-panels rewrite are
   unpresented, as is another connector's session entry surviving
   a command's `saveSessionLocked`.

6. **Timing and lifecycle constants are self-oracles, boundaries
   unpresented.** The applying/trial/verify advances use
   `kApplyingMs`/`kTrialMs`/`kVerifyMs` themselves (only the trial's
   "15" and verify's "within 3 s" are literal), and always jump the
   full interval: one millisecond before each deadline, a clock
   that goes backwards, and `busy()` during a trial are
   unpresented. Dropping `applyAsked` from `busy()` is green, so
   the render loop's keep-drawing signal for a pending re-splash is
   unpinned. `cleanExit()` always removing the marker is green:
   a Nano that starts on the panels (`panels()` before any pick)
   and exits cleanly, with a crashed predecessor's running marker
   still present, is never presented — nor is `cleanExit()` twice,
   or pick-after-cleanExit on the same Output.

7. **Trial composition and threading shapes are single-actor.**
   The fake render thread always picks the held mode and lights it;
   `lit(true)` for a splash that lit a different mode than the
   Holder now holds (identity is a bool plus `picked_` from the
   last pick), `lit(false)` then `lit(true)` inside the verify
   window, `panels()`/`list`/`keep` racing a waiting `try`, and
   keep arriving after expiry are unpresented. The helpers also
   busy-wait with no timeout (`tryWithResplash`, the never-lights
   loops): a regression where `tick()` never asks hangs the suite
   instead of failing it. No TSan run covers the worker/render
   thread pair (platform.mk is ASan/UBSan only).

8. **SIGTERM marker edges beyond the two presented shapes.**
   Deleting the `SA_SIGINFO` check in `removeAtTerm` is green: a
   pre-existing siginfo handler, `SIG_IGN`, a second `removeAtTerm`
   with a different (or ≥256-byte) path — first path wins, silently
   — a handler installed by the app after `removeAtTerm`, and a
   blocked SIGTERM mask are all unpresented. The presented race
   test is good; these are the shapes around it.

## Medium-low

- `exactHz`: dropping the `frame == 0` guard is green (the
  no-timing case has clock 0 too); clock present with one total
  zero, and a vrefresh that disagrees with the clock outside the
  59.94 case, are unpresented.
- List/store assertions are substring finds, not whole-text: extra
  or duplicated lines, the monitor/key/stored/revert/trial lines,
  and store line composition (mode+applying+nonative together, key
  spelling, ordering) could drift green. (List text formatting
  itself is the policy suite's.)
- Status-file dialect: only `"connected\n"`/`"disconnected\n"`/
  missing; weakening the prefix check to `"conn"` is green, and
  `"unknown"`, capitalised, or no-newline contents are unpresented.
- The EDID fixture is one 128-byte base block; extension blocks
  (256-byte sysfs reads), a native size absent from the KMS list,
  and an ultrawide native are unpresented at this seam (parseEdid
  itself is the policy suite's).

## Gaps

Built/run from a base extract with direct g++ and local property/log
stubs, not through `platform.mk`/CI; no device, KMS connector, sysfs
EDID, thimsy-session, or seam (`MonitorModesSeam.cpp`) run. Policy/
Holder suites not re-run; their coverage taken from their presence
in the queue. Eighteen named mutations, not exhaustive. Extract
cleaned up.
