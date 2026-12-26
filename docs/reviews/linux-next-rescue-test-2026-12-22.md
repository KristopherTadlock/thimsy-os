# Adversarial review: `nano/platform/linux/tests/rescue_test.cpp` (976 lines, 29 tests)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6`. At current linux-next `b9d9665c`
the test and `RescueLinux.cpp` differ only by the
`drasticSession`→`nativeSession` rename; `RescueSocket.cpp` also
moves the peer check to `thimsy_is_hook_peer(cred.uid, geteuid())`
and the socket chmod 0660→0666 (ROOT-ORDERS-1). PR #164 touches the
file +3/−3, the same rename. Every finding stands at tip and
survives #164; the peer-check finding is stronger at tip, since
acceptance now depends on a uid policy the suite never presents a
second uid to.

Run evidence: standalone ASan+UBSan build of the base closure
(test + `RescueLinux.cpp` + `RescueSocket.cpp` + `GamePause.cpp` +
`ControlKeys.cpp` + `NanoRescueCore.cpp` + `NanoCpuRaster.cpp` +
`NanoJson.cpp`, repo gtest stand-in, property/log defaults stubbed
at link because the suite never calls them — finding 3):
**29/29 passed**, sanitizers clean, ~1.1 s. Twenty subject
mutations rebuilt and run, **all stayed green** (listed below).
CI traced: `tests/run.sh` → `platform.mk check`, sanitized, output
checked only for a `^[0-9]+ tests, [0-9]+ failed$` line and exit
code — no per-binary count floor, no name pins, `GTEST_FILTER`
inherited unscrubbed (verified: filtering to one suite prints
`5 tests, 0 failed` and exits 0).

Dedupe: the `NanoRescue_e2e_test.cpp` review (native pid invisible
to its fakes, Restart-Yes never taken, OverlayDead/GpuUnavailable
never through Core, action ordering, result-code matrix, recovery
arms, `showsText` self-oracle, count floor partial) and the main
adversarial review are cited, not re-raised. This file is the Linux
side those findings point at: readers, `LinuxEnv`/`LinuxActions`
over fakes, the shared Core over them, and `SockBackend` against a
fake hook. Subjects read alongside: `RescueLinux.h/.cpp` (206/223),
`RescueSocket.h/.cpp` (118/347), `rescue_main.cpp` (129, not
linked by `mk.d/rescue.mk`), `platform.mk`.

## Verdict

A well-aimed suite: exact stage/session verb sequences, a real
heartbeat file mapped twice, hold timing at both boundaries,
summon-during-hold latching, the tap-lease forget, and a real
SEQPACKET socket with memfd buffers including the short-buffer
SIGBUS refusal and its unmap cleanup. False confidence is in what
the fakes make unrepresentable — a second uid, a failing session,
the production defaults, a hook that misbehaves after hello — and
in wire/identity checks that are deletable because the one shape
presented is the well-formed one.

## Medium-high

1. **The socket's trust boundary is never presented a stranger.**
   `accept()` refuses a peer whose uid is neither rescue's nor
   root (`RescueSocket.cpp:184` at base; `thimsy_is_hook_peer` at
   tip) and the constructor chmods the socket 0660 (0666 at tip,
   so the peer check is now the only gate). Every `FakeHook`
   connects as the test process itself. Mutation-verified: deleting
   the uid check passes 29/29, and chmod 0660→0777 passes 29/29.
   A regression here lets any local process that can reach
   `/run/thimsy/rescue.sock` become "the game's hook": supply the
   buffers the CPU menu paints into, receive `show`/`frame`, and
   displace the real hook (newest connection wins). The stale-
   socket unlink is likewise unasserted in both directions: a
   second `SockBackend` on a live path unlinks and steals it, and
   the destructor's unlink is deletable green (mutation-verified),
   as are the too-long-path `ok()==false` and bind-failure arms.
2. **Failure results are asserted for exactly one verb.**
   `stageUp=false` is presented only to `terminate` (TimedOut) and
   `setRescueActive` (prop still set). Mutation-verified green:
   `suspend` ignoring the stage result and returning `Ok` (the
   menu would open believing the game is paused — the
   pause-before-show ordering the GPU-stuck test pins by sequence
   is then a lie), and `killDirect` ignoring `sessionRequest`'s
   result and returning true (Core told the direct kill landed
   when the session never took `quit-game`; the fake's
   `sessionRequest` cannot return false at all, `Fakes:81-84`).
   `resume` stage-down, `thawDirect`/`restartOverlay`/`power`
   with a dead stage/session, and `setDropInput`'s callback
   (the tap lease itself) failing are never presented.
3. **`withDefaults` and `MonoClock` are linked but never run.**
   `Fakes::options()` (`:55-90`) fills every `Options` function,
   so the production defaults — `property_get/set`, whole-file
   read, `kill(pid,0)` with EPERM-as-alive and `pid > 1`, the
   stage socket path, `sessionRequest` hard-returning true,
   heartbeat path default — execute zero lines here.
   Mutation-verified: making the default `sessionRequest` return
   false passes 29/29. `rescue_main.cpp` is also not linked
   (`mk.d/rescue.mk` says so): the loop that pumps the socket,
   leases the tap from `silenced()`, and feeds `wantsTick()` is
   modelled by hand in two tests (`feed` lambdas) rather than
   driven, so main-loop wiring drift is invisible. The
   `Options` lifetime contract (`LinuxEnv`/`LinuxActions` hold
   `const Options&`) is likewise only honoured by the fixtures'
   declaration order, never stated or stressed.
4. **Wire parsers are presented one well-formed shape each.**
   `TheHooksMessagesParse` (`:723-737`) checks hello/buffers/
   presented happy paths plus three refusals. Mutation-verified
   green, each deleting a production check: hello rotation
   validation (45/999 accepted by `parseHello`; only
   `geometryOf`'s masking is asserted, and rotation 180 is never
   presented anywhere — dropping 180 from `geometryOf` also
   passes), buffers `stride >= w*4`, presented index limit
   (`presented 99` counts as a presented frame, inflating
   `presentedFrames()` that Core's recovery watch trusts).
   Unpresented: trailing garbage/extra fields, double spaces,
   tabs, CRLF (the `trimmed` arm), `helloo …` prefix collisions,
   zero/oversize dimensions at the 16384/65536 caps, stride not
   a multiple of 4 (canvas stride is `stride/4`, truncating),
   `frameMessage(1)`/negative. The hook is in-process and
   same-uid, but it is the game's process — a wedged or hostile
   game is exactly the rescue menu's threat model.
5. **Buffers are accepted on the message's say-so beyond size.**
   The short-buffer and refused-second-buffer tests are real, but
   the geometry match is deletable: removing
   `b.w == mGeometry.w && b.h == mGeometry.h` from `handle()`
   passes 29/29 (mutation-verified), so buffers for a different
   mode than the hello — stale alloc answer after a mode change,
   or a second hook's buffers on the first's geometry — are
   painted into at the hello's rotation with the buffers' w/h.
   Also unpresented: buffers before any hello, unsolicited
   buffers replacing good ones mid-menu, wrong fd count (0/1/3,
   and whether the extra fds are closed — fd leaks are asserted
   nowhere; `mappingsOf` counts mappings, not descriptors),
   unknown message carrying fds, a second hello changing
   geometry while buffers are mapped (old buffers kept, canvas
   rot from new geometry), alloc never answered (`lock()`'s
   250 ms wait and `mAllocSent` latching so the next lock does
   not re-ask), `post()` without `lock()`, double `lock()`
   (locked index overwritten, first buffer's sync-end never
   sent), and `send()` EAGAIN-vs-error (mutation-verified:
   dropping the connection on EAGAIN passes; a full socket
   buffer would evict a healthy hook).

## Medium

- **Env identity checks are sampled, several deletable.**
  Mutation-verified green: `targetAlive` kind check removed (a
  non-NativeGame focus with a live pid reports alive),
  `overlayRunning` `pid > 1` removed, heartbeat `hbOk` version
  check removed (a stale-format heartbeat from an older overlay
  is trusted), `gameName` set from definition even when a ROM is
  present (the live-game test never asserts `gameName`),
  heartbeat mapped with create=true (the reader creates the file
  it only reads; the no-heartbeat test cannot tell). Unpresented:
  game pid 1, launch.json unreadable/malformed-while-game-live
  (rom/definition both empty, name falls back to what?), rom
  present but definition absent, non-string JSON fields,
  `qsSummon` garbage/`"01"`, `showOverlay`/`forced` values other
  than `"1"`/`"0"`, heartbeat file appearing after first read
  (the null-mapping retry), heartbeat replaced under a live
  mapping, `setupActive` (never set — the e2e review's
  eligibility gap, unclosed here), screen-off summon through
  Core, summon codes 0/2/unknown through the Linux Env.
- **`systemStuckFrom`'s display-change window is unpinned.**
  The reader test sets `displayChangeNs == gpuOpStartNs` (inside
  any window) and past both caps; mutation-verified: replacing
  `markMs + kDisplayChangeWindowMs >= startMs` with `markMs != 0`
  passes 29/29, so a display change long before the GPU section
  granting the longer cap forever — delaying the take-over —
  is invisible. Also unpresented: `gpuOpStartNs` in the future
  (negative age), display change after section start, state
  values other than Hidden/GpuUnavailable/Shown, and the
  GpuUnavailable/dead-overlay verdicts through Core on Linux
  (only HoldNoSummon and the GPU-stuck open are driven; dedupe
  e2e finding 3 for the shared half).
- **Hold-watch boundary at exactly-now.** `functionHeldMsFrom`
  is pinned at 0/10000/10001 ms, but in `LinuxEnv::read` a hold
  published at `now` (held == 0) feeding
  `mHoldWatch.update(held >= 0, …)` is never presented:
  mutation-verified, `held > 0` passes 29/29, so a summon in the
  same millisecond the hold is first seen would not latch as
  summon-during-hold. `parseFnHold` shapes (leading zeros,
  19 digits, `+`) reach the reader only as `"garbage"`.
- **`follow()`'s changed/moved distinction is half-asserted.**
  Mutation-verified: `c.changed = true` unconditionally in the
  branch passes 29/29 — a geometry-only change on the same
  connection (mode switch, rotation change) reporting
  `changed` (new hook) vs only `moved` is never presented, and
  `follow(true)` vs `follow(false)` (the `shown` argument is
  ignored by the implementation) is not pinned either way.
  `geometry()` accessor and `connected()` after a refused peer
  are unasserted.
- **Fake fidelity and timing.** `FakeHook::hear()` returns `""`
  for timeout, close, and error alike, so
  `EXPECT_EQ(first.hear(200), "")` (`:883`) passes if the first
  connection was merely silent — the "first connection was
  closed" claim is unproven. `usleep(20000)` + `pump(100)`
  sequences and `pump(500); pump(100)` pairs make several tests
  sleep-and-hope rather than wait-on-condition; under load the
  presented-frames count (`:854-856`) is the flaky shape.
  `tempDir()` leaks every directory, falls back to shared
  `/tmp` on failure (heartbeat/socket path collisions across
  parallel runs), and `mappingsOf` substring-matches
  `/proc/self/maps` (a path containing the name counts).
  `FakeSurface` lock always succeeds with stride == width and
  `presentedFrames() == posts` (same shape as the e2e review's
  fake-fidelity finding; here it also means Core-over-Linux
  never sees a refused lock, which is `SockBackend`'s normal
  no-hook answer).
- **Core-over-Linux coverage is the open/resume spine only.**
  Close-game (terminate → stage `close now`), Restart/power
  through `LinuxActions`, overlay-dead open, recovery watch
  restarting the overlay (`overlay-reset` after 5 s), and a
  second summon after a Close are never driven end to end on
  the Linux side; the verb-level tests cover the strings, not
  Core's sequencing of them. `core.reason()` is asserted only
  for HoldNoSummon, not the GPU-stuck open. Translator is
  `nullptr` throughout (dedupe e2e).
- **Reader edges.** `pidFrom`: leading zeros, `" 5"`, `"+5"`,
  9-digit `999999999` (accepted, far past pid_max) unpresented.
  `parseLaunch`: duplicate keys, nested objects, huge input,
  `rom` non-string. `screenOnFrom`: only `"sleeping"`/`"awake"`/
  `""` — case/whitespace variants of the session's value would
  read as screen-on. `frameMessage` only index 0.

## Checked / cleared

- Exact verb sequences for pause/resume/close/thaw/restart,
  power both ways, rescue-active prop+stage pairing including
  stage-down, clearSummon both arms.
- Hold timing boundaries in the reader (fresh/stale/future),
  summon-during-hold latch and release, dead-overlay hold
  take-over at exactly 2000 ms with the opening release refused
  through both decoder shapes, healthy-overlay hold opening
  nothing.
- Tap-lease forget: Function and hat held across a close do not
  carry into the next menu.
- Real socket: hello→geometry, alloc→memfd buffers painted and
  verified in the hook's mapping, frame alternation 0/1,
  show/hide, presented counting, hook replacement shown at
  once, hook-away leaves nothing to paint, short buffer refused
  with no mapping left, refused second buffer unmaps the first
  and good buffers afterwards are taken.
- No `GTEST_SKIP`, no disabled tests; CI runs it sanitized via
  `platform.mk` (count-floor/filter gap above).

## Refactors, leverage order

1. Present a stranger: a second-uid peer (or factor the uid
   predicate and unit-test it, including tip's
   `thimsy_is_hook_peer` table) and assert socket mode; assert
   stale-socket steal and destructor unlink explicitly.
2. Make the fakes able to fail: `sessionRequest` return value,
   stage-down for suspend/resume, and drive Close/Restart/
   recovery through Core on Linux; assert `killDirect` false
   propagation.
3. Exercise `withDefaults` against a scratch property store /
   real files / own pid, and link `rescue_main`'s loop pieces
   (or extract the loop body) so pump/lease/tick wiring is
   driven, not modelled.
4. Wire-parser table: every refusal arm (rotation, stride,
   presented limit, trailing garbage, caps, CRLF) plus
   geometry-mismatched/unsolicited/wrong-fd-count buffers with
   fd-count assertions (`/proc/self/fd`), alloc timeout, and
   double-lock/post-without-lock.
5. Count floor or name pins for the binary in `platform.mk`,
   scrub `GTEST_FILTER`; replace `hear()==""` and sleeps with
   wait-on-condition helpers that distinguish close from
   timeout.

## Gaps

Static review plus local ASan/UBSan run and twenty mutations; no
device run, no second uid available in this VM (peer refusal by
inspection + mutation), dmabuf sync ioctls unexercised (memfd
buffers, as the subject comment notes), `platform.mk` guard not
bypassed (standalone closure build instead; property/log defaults
stubbed at link). Dedupe by prior report text.
