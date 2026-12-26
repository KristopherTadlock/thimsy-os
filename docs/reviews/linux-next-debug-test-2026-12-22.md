# Adversarial review: `linux/src/thimsy-session/tests/debug_test.cpp`

Queue base `373eaef6` (402 lines, review #439). At current
`linux-next` tip `128b5ee5c` the target and its subject
`src/modules/Debug.cpp`/`Debug.h` are unchanged (no delta
base→tip; only `thimsy-session/CMakeLists.txt` changed, adding
two Nano headers to its existence check and two core sources),
so every finding stands at tip. Review only — no fixes, no
merges.

Deduped against prior PR #160 reviews, in particular
`Debug.cpp`'s own (credential loss while on, one missed wpa
answer, `sshRunning_` reconciliation, hung children, parent
links for hash/trusted/prompt, trusted-list clobber, credential
predicate lockouts, build.props trimming, ask retry loop, and
the untested real wpa socket path), the launch-test review's
broken CMake test path, and the recurring session-Makefile
missing test-count floor. Those are noted where verified, not
re-filed; the findings below are test-side blind spots with
new mechanisms.

Evidence: full read of the target, `Debug.h`/`Debug.cpp`,
`tests/session_sys_fake.h`, the session `Makefile` and
`CMakeLists.txt`, and CI wiring (`host-tests.yml` →
`tests/run.sh cxx` → session `make check`; the Makefile
wildcard `tests/*_test.cpp` picks this file up, ASan/UBSan,
no skips in the file). Built `debug_test` alone from a base
extract (extract removed after): **18/18 passed** sanitized
with leak detection. Ten targeted mutations of `Debug.cpp`,
each rebuilt and re-run: **nine survived** (named per
finding); the tenth — treating every empty Wi-Fi reading as
leaving — was killed, incidentally, by
`SshFollowsTheSwitchesOneActionAtATime`. The CMake path was
also configured with `THIMSY_BUILD_TESTS=ON`: building
`debug_test` still fails at `Launch.cpp:21`
(`NanoLowMem.h: No such file or directory`) because the test
targets' include directories omit `${THIMSY_NANO_DIR}` — the
already-filed launch-test finding, still true at tip; CI
never enables it, so the Makefile is the only live wiring.

## Verdict

A strong happy-path suite: the pure rules are pinned field
for field (prompt JSON shape, reply nonce rule, trusted-list
normalisation, hash pattern), and the module tests drive a
real `ModuleHost` over a temp root and check switch
serialisation, latest-wished-wins, credential refusal, the
password hand-off's argv hygiene, ask/deny/always/allow-once/
cancel, and the dev default. What it does not pin is most of
the failure and boundary surface around that path — and
several of the unpinned boundaries are the security ones
(dev-vs-release, password-file identity, what actually goes
down the password pipe). Nine of ten mutations surviving is
the summary statistic.

## Findings

### Medium

1. **The dev-image gate is tested only as absent-file vs
   exact-`dev`-unset; release and explicit-on are unpinned**
   (`DebugRig` `:37-48`, `DevImagesKeepTheSshDefault`
   `:390-402`). No rig ever writes a release
   `build.props`, so the mutation `devImage_ = true` on any
   readable props line **survived 18/18** — a release image
   misread as dev keeps SSH on the public default password,
   trusted on any LAN, credential rule unenforced, and this
   suite would stay green. Likewise
   `devDefault = devImage_ && w != "0"` **survived**: explicit
   Wireless Debugging `1` on a dev image (documented to still
   ask, `Debug.cpp` evaluate) is never set, nor is USB
   Debugging on a dev image with no credential, nor
   unset→`0`→`1`. Fix: a table over props
   (absent/release/dev/last-line-wins) × switch
   (unset/`0`/`1`, USB and wireless) asserting start,
   `wifi_trusted_now`, asked-or-not, and credential refusal.

2. **What goes down the password pipe, and the exact spawn
   specs, are never observed** (`ssh()` `:53-59`,
   `SetsThePasswordNanoLeftInItsFolder` `:243-272`).
   Replacing the piped line with `"wrong\n"` **survived**;
   pointing D50ssh at `/tmp/D50ssh` **survived** (`ssh()`
   matches any argv[0] *containing* `D50ssh` with exactly
   two arguments; the password tool is a substring `find`
   too, so a `-evil` suffix passes). The fake records the
   `SpawnSpec` but never runs `preExec`, and the test checks
   only that `preExec` is non-empty — stdin content, `env`
   beyond secret-absence, `logFile`, and `newSession` are
   all unasserted, and by the time the test could call
   `preExec` the subject has closed the pipe read end it
   captured. The busy-refusal case also never checks the
   second password file's fate (left for retry or taken),
   and no case retries it after the first tool ends. Fix:
   have the fake capture stdin (run `preExec` against a
   pipe in the test, or record the fd's contents), assert
   argv[0] exactly for both tools, and pin the busy file's
   survival plus a successful retry.

3. **Password-file identity checks are mostly unexercised**
   (`SetPasswordTakesOnlyNanosOwnFile` `:274-292`). Deleting
   the owner-uid and `st_nlink == 1` conditions from
   `takePasswordFile` **survived**. The suite covers bad
   nonce (uppercase only), missing, 300-byte, symlink, and
   empty — but not a hard link, a FIFO (the `O_NONBLOCK`
   that prevents a hang), a directory under the name, an
   other-uid file, exactly-256 vs 257 bytes, a symlinked
   Nano folder, or a traversal-shaped nonce at module level.
   The fake writes as the test's euid, so the Nano-uid
   branch — the only one that runs on device — is never the
   accepting branch. This is the boundary that decides
   whose file becomes root's password; it deserves the
   matrix. Fix: hard-link/FIFO/dir/exact-size cases (all
   constructible in the temp root), and chown-or-skip for
   the uid branch with the skip counted.

4. **A question is never superseded, and prompt lifecycle
   edges are unpinned** (`UntrustedNetworkIsAskedOnce…`
   `:302-320`, `AllowOnce…` `:349-361`,
   `AQuestionThatNoLongerMattersIsCancelled` `:363-386`).
   The mutation "ask only when nothing is asked"
   (`askedBssid_.empty()` instead of `!= now.second`)
   **survived**: no case moves to a second untrusted network
   while a question is open (old question cancelled, new
   one shown), or onto a trusted network while asked, or
   answers deny with `always=1`, or replays an allow after
   allowing, or sends a malformed reply at module level
   (pure-only), or lets the 120 s prompt timeout lapse with
   no reply and checks re-ask/turn-off. The request file's
   fate after deny/allow/cancel and its mode are unchecked
   (only the trusted file's 0600 is). The rig's constant
   nonce and fixed clock (every rig's first prompt id is the
   same) also mask nonce/id rotation across questions and
   across a session restart, where a stale deny — which
   needs no nonce — for a colliding id.seq would turn
   Wireless Debugging off. Fix: supersede/trusted-while-
   asked cases, a per-question nonce in the rig, and a
   restart case with a stale reply in the store.

5. **`stop()` is never asserted; emptying it survived**
   (whole file; `Rig` destruction is the only stop). The
   mutation deleting `stop()`'s body — cancel the question,
   close wpa, cancel the timer, publish
   `wifi_trusted_now=0` so ssh-gate fails closed while the
   session is down — passed 18/18, because every assertion
   runs before the rig destructs. Session restart is
   likewise untested: each rig gets a fresh temp root, so
   persisted switches/trusted list/credential across a
   restart, and the first-evaluate-always-acts rule with a
   switch already on, are unpinned. Fix: an explicit
   host-stop case asserting the cancel, the `0`, no D50ssh
   stop spawn (SSH outlives the session by design), and no
   further polls; a second host over the same root/store.

6. **Poll cadence is unpinned** (`NoPollWhileWireless…`
   `:294-300`, advances at `:312`, `:318`, `:338`, `:358`,
   `:380`). `setTimerIn(kTimerWifi, 1)` **survived**: the
   fake's `tick()` runs each due timer once per `advance()`
   however far past due, so advancing exactly
   `kWifiPollMs` cannot distinguish 1 ms from 5 s polling
   (a 5000× wakeup/battery regression on device), and
   `NoPoll…` checks `nextDeadline()` at one instant without
   advancing time. No case polls twice while allowed and
   then leaves, either. Fix: assert `nextDeadline()` equals
   now+`kWifiPollMs` after each tick, advance in sub-period
   steps, and advance past several periods while allowed
   before leaving.

### Medium-low / low

7. **The keys link guard is tested at one of its three
   components** (`AKeysFileThroughALinkIsNoCredential`
   `:233-241`). Only `.ssh` is symlinked; narrowing the
   subject's lstat loop to just `.ssh` **survived**, so a
   linked `home` or `home/root` — the components a swap
   would actually replace — is unpinned, as are a symlinked
   `authorized_keys` itself and an oversized keys/hash file
   (the read caps). (Parent links for hash/trusted/prompt
   are the subject review's finding 5, not re-filed.) Fix:
   parametrise the link over all three components plus the
   file itself.

8. **Failure paths: spawn failure, stop failure, signal
   death** (whole file). The fake's `failSpawn` is never
   set, so D50ssh/password-tool spawn failure (latches,
   answers, the already-taken password file) is untested;
   every `finish()` is an exit code, and stops always exit
   0, so a failing stop and signal death (`exitCodeOf`
   −1) are unpinned; the start-failure case never finishes
   its retry. Trusted-write and ask-write failures are the
   subject review's findings 6/8 — this suite pins neither
   the current silent behaviour nor a fixed one. Fix:
   `failSpawn` cases for both tools, a stop exiting 1, and
   finishing the retried start both ways.

9. **Rig and oracle soft spots.** `DebugRig` ignores
   `svc.write` results for the hash/build.props (`:45-46`,
   and several tests likewise), so a setup write failure
   surfaces as a confusing behavioural failure — or, if
   `mkdtemp` failed and the root were empty, writes aimed
   at real `/storage/...` paths. `shown()`-adjacent code
   does `id.substr(id.size() - 2)` (`:308`) and `stoll`
   without a size assert, so a missing question crashes the
   program instead of failing one test. The module-level
   request-file check (`:310`) compares against
   `debug::promptRequestJson` itself — sound only because
   the pure test pins that function's shape. Pure-rule
   samples miss: a garbage/options-prefixed authorized_keys
   line, CRLF/whitespace around the default hash, `-`/`_`
   in a hash, `trustedAdd` accepting any non-empty string
   as a BSSID (pinned as-is at `:108`), duplicate/CRLF wpa
   STATUS lines, and a password line of only spaces/CR.
   No count floor exists for this suite (recurring theme,
   noted not re-filed): deleting a TEST, or the file,
   shrinks CI green via the Makefile wildcard.

## Cleared

- Pure rules: credential rule (default hash, comment-only
  keys, non-hash), `validHash` matching D50ssh's pattern
  including the `$6$x$` quirk, trusted-list case/comma/
  idempotence and >91-byte retention, prompt JSON exact
  shape with quote/control escaping, reply parsing (nonce
  required to allow, deny without, id/seq/field malformed
  matrix), nonce shape, password-line CR/NUL/empty, wpa
  STATUS gated on `COMPLETED`.
- Module: first-evaluate stop, one D50ssh action at a time
  with latest-wished-wins, start-failure latch until a
  switch changes (60 s advance, no retry), credential
  refusal resetting the switch and recovering via a keys
  file, password argv/env secret hygiene, busy refusal,
  tool-failure answer, no poll while wireless is off,
  ask-once, deny turns off, wrong-nonce reply ignored,
  Always trusts (file mode 0600) and leaving turns off,
  allow-once is per-network, cancel on off/leave with a
  late reply changing nothing, dev unset-switch default.
- Wiring: Makefile wildcard + ASan/UBSan in CI via
  `tests/run.sh cxx`; no skips in the file; the empty-Wi-Fi
  mutation was killed (finding list above). The broken
  CMake test path and missing count floor are already
  filed elsewhere and verified still true, not re-filed.

## Gaps

- No device, real wpa_supplicant, dropbear, D50ssh, or
  NanoPrompt run; the wpa socket path remains hook-replaced
  (subject review's gap), and Nano's side of the prompt and
  password hand-off is represented only by the documented
  shapes pinned here.
- Mutations were ten hand-picked ones, not a mutation-tool
  sweep; the CMake failure was reproduced at base (the
  tip delta does not touch the test include directories,
  verified by diff, not by rebuilding at tip).
- The uid branch of the password-file check and real
  persist-file watch delivery (the rig calls
  `persistChanged()` manually, inconsistently after the
  module's own persist writes) were read, not executed.
