# Adversarial review: `nano/platform/linux/tests/overlay_plane_test.cpp` (1,316 lines, 36 tests)

Reviewed at queue base `373eaef6`. Current linux-next `975da983` changes only this file's
orientation case (+6/−2: `rev_landscape` set/reset around `ol::create`, `turnDeg` 270→90,
new `homeTurnDeg == 180`); `DisplayOverlayPlane.cpp` is byte-identical base→tip. PR #164
(`remove/drastic-runner` `af0ddc04`) does not touch the test or its subjects. Review only, no fixes.

Dedupe: the `DisplayOverlayPlane.cpp` review already filed the production bugs and the test
gaps it saw from that side — FakeGpu cannot fail `begin`/`finish`/`allocTargets`/`importTarget`
or return fence `-1`, `predictSize`'s disconnected-output model, the timeout clamp enshrined,
no protocol conformance harness (hand-copied literals both sides), `FakeHook::next()` skipping
heartbeats, generation crossing on queued jobs, detach state, EAGAIN drops, hello/version
enforcement, shot-fd size, flood/oversize. Cited, not re-counted. Below is new or materially
extended for the test file itself. Run evidence: a local build of just this binary from a base
archive extract was refused by the compat memory guard (MemAvailable ~0.75 GB < 6 GB under VM
contention) and not bypassed, so no local pass is claimed; CI wiring verified by reading
(below). Mutation escapes are by reading, not demonstrated.

Paths: `T=` this file, `P=` `display/DisplayOverlayPlane.cpp`, `OL=` `OverlayLayer.cpp`,
`F=` `display/OverlayRgbFollow.cpp`.

## Verdict

One of the better harnesses in the tree — real `SOCK_SEQPACKET` fake hook, fake Gpu behind the
real seam, exact verb lines, ordering assertions (frame-after-fence, show-after-frame,
hide-drops-unsent), relayout thread identity, seqlock torn-copy stress, pacing bounds — and CI
genuinely builds and runs it under ASan+UBSan (chain verified end to end, below). False
confidence concentrates in what the fakes cannot express: failure, the linear set, `pause off`,
reconnect recovery, peer credentials, thread affinity — and in a harness with no count floor,
so the suite can shrink to nothing green.

## Medium-high

1. **Peer-credential check entirely unexercised.** No test sets `Options::allowUid` (0 hits);
   every `FakeHook` connects as the test's own uid, which is also the default allow value
   (`P:606,773-780`). Mutation: delete the `SO_PEERCRED` uid check wholesale → suite green, any
   local user can drive the overlay socket. A test with `allowUid = getuid()+1` would pin it
   (root-CI caveat: `cred.uid == 0` bypasses, so it must skip/assert differently as root —
   itself currently unconsidered).

2. **The linear set (3–5) and `use` have no socket-level test.** `use 3` and `buffers 3` appear
   once each, parse-only (`T:371,380`); `alloc 3`, `release 3..5`, `frame 3..5` never occur.
   `Buffers::use` is unit-tested (`T:529-538`) but the dispatch (`P:888-891`),
   present-from-linear, and the linear-always-premult rule (`P:1320`) are not. Mutations
   passing green: delete `Kind::Use` handling; render linear buffers in set-0's straight alpha;
   never free linear buffers on release. This is VOP2's actual path, not an edge case.

3. **`pause off` is never sent or asserted anywhere** (0 occurrences). The gate is only ever
   closed (`gate(true)`, `T:927`); seam `destroy()` runs after `hide()` already opened it
   (`T:945-948`). Untested: `gate(false)` (`OL:99-110`), detach's `pause off` while
   gated+connected (`P:1211`), destroy-while-gated (`OL:285`). Mutation: delete all three
   `pause off` sends → game left gated after menu teardown, suite green. Related: accept-replay
   tested only shown+gated together (`T:781-793`); shown-only and gated-only replay
   (`P:791-792`) untested, as is relayout blocked by gated-only (`P:1066` — mutation `!shown_`
   alone passes, since `T:795-826` blocks via shown).

4. **No reconnect ever recovers to a presented frame.** The replacement test ends with
   `EXPECT_FALSE(p->present())` (`T:791-793`); follow reconnect asserts only the `sample` line
   (`T:1250-1255`); clean disconnect→reconnect with buffers+present never happens. Mutation:
   `loseLocked` permanently poisons `bufs_`/gen so a new hook's buffers are never presentable
   → green. Also untested: loss with shot pending (`P:761`), loss with fence held/frame queued
   (old frame must not reach new hook, `P:998`), loss while relayout pending, half-close with
   pending data, garbage-then-valid on one connection (unknown verb / wrong fd count at socket
   level is parse-unit only, `T:422-441`; mutation: disconnect on unknown verb instead of
   ignoring, `P:841-843`, passes).

5. **FakeGpu cannot detect wrong layout, wrong fd, or wrong alloc answer.** `importTarget`
   logs only `idx wxh` (`T:123-126`) — format/modifier/pitch/offset unrecorded, fd checked only
   for liveness; `importFrozen` ignores `Layout` (`T:145-150`), frozen test uses offset 0 and
   parse never asserts `m.offset` (`T:398-401`). `allocTargets` echoes request format,
   `mods.at(0)`, `pitch = w*4`, `offset = 0` (`T:128-144`), and the exact-line assertion
   (`T:743`) enshrines those trivial values. Mutations passing green: swap pitch/offset or drop
   modifier in Job construction (`P:876-882,935-941`); pass `fds[0]` for every target; echo the
   *requested* modifier/format/pitch instead of the GPU-returned `Layout` (`P:1270`) — real GBM
   may pick a later modifier or padded pitch and the hook would import garbage; truncate alloc
   `mods` to the first (`P:880` — socket alloc test sends exactly one mod, `T:738`).
   Alloc-answer fds are only counted (`T:744`), never identity-checked: the same fd three
   times passes. Shot sink likewise closes the fd unchecked (`T:1273-1277`), stand-in is a
   pipe, not a memfd.

6. **`FakeHook::next()` conflates timeout, EOF, and error; surplus fds are inexpressible.**
   `next()` returns `""` for poll timeout, poll error, `recvmsg` EOF and error alike
   (`T:253-257`). "First connection is closed" (`T:791`) passes identically if it is still open
   but silent (heartbeats skipped). Same conflation in fence/hide/no-follow absence checks
   (`T:633,648,1262`). Separately, `sendFds`' cmsg buffer is sized for 3 fds but
   `msg_controllen`/`memcpy` scale with `fds.size()` (`T:213-228`): `send(line, 4)` would
   stack-overflow the test itself, so surplus-fd/`MSG_CTRUNC` rejection (`P:837-842`) cannot be
   expressed; symmetrically `next()`'s 3-fd receive buffer ignores `MSG_TRUNC|MSG_CTRUNC` and
   its 256-byte buf truncates silently, so production sending 4 fds or an overlong line reads
   as a clean 3-fd/short line.

7. **Thread affinity and concurrency are masked by the fakes.** All render-thread calls run on
   the test thread; `FakeGpu`/`GpuLog` are mutex-guarded (`T:89-170`) unlike the real Gpu
   (render-thread-only) and record no thread id. Mutations passing green: import/alloc on the
   link thread; `sendVerb`/`requestShot`/`setOpaque` dropping `mu_`; detach during a held fence
   wait (detach only called with no fence outstanding, `T:847,877,948`); deleting every
   `freeCv_.notify_all()` (`P:766,891,895,1252,1280`) — `present()`'s 34 ms `wait_for` re-takes
   anyway (`P:1314-1318`) and `AReleaseGivesABufferBack` polls `present()` via `eventually`
   (`T:669`) rather than blocking in it. Relayout thread *is* asserted (`T:811,851`) — the
   exception that shows the pattern is available. No TSan anywhere (below).

## Medium

8. **No count floor, no skip floor — deleting tests is green.** CI chain verified: push/PR to
   linux-next → `host-tests.yml` (installs `libegl-dev`/`libpng-dev`, both hard requirements)
   → `tests/run.sh cxx` → `platform.mk` wildcard-includes `mk.d/*.mk` → `overlay.mk:11`
   registers the test (sources `overlay.mk:12-16` plus `Screenshot.cpp` appended cross-fragment
   by `mk.d/screenshot.mk:10`; alphabetical include order is load-bearing — a fragment sorting
   before `overlay.mk` appending to `PLAT_SRCS_overlay_plane_test` would be wiped by its `:=`).
   Every TU `-O0 -fsanitize=address,undefined -fno-sanitize-recover=undefined -Werror`, run
   with leak detection, `timeout 300`, serial. Registry bijection file↔registration is checked
   (`tools/nano-tree/tests/test_registries.py`). But the run loop sums totals and checks only
   exit code + summary-line presence (`platform.mk:147-159`); skipped is never parsed, `failed`
   never checked independently, and the gtest stand-in counts skipped in the total and exits 0
   — `0 tests, 0 failed` exits 0. Green: delete any subset of the 36; add `GTEST_SKIP()` to
   all; empty the file keeping the include; delete file + registration together (bijection
   still holds). Deleting/renaming one side only does fail. The registry guards existence, not
   contents. `GTEST_FILTER` is honored by the stand-in and never cleared by run line, `run.sh`,
   or workflow — an inherited value silently filters to a subset/zero and still passes.
   Registry parses text, make executes semantics: wrapping registration in `ifeq` keeps the
   registry happy while make never registers it; `PLAT_TESTS ::=`, `!=`, `$(eval …)`, a fragment
   redefining `COMPAT_ASAN_FLAGS`/`COMPAT_TEST_RUN` (sanitizers/timeout silently off) or the
   `check-platform-linux` recipe all pass registry + CI. (Generic to the harness; this target
   is as exposed as any.) `OverlayPlaneEgl.cpp`, excluded from the test, is compile+link gated
   only via the CMake program — never executed in CI.

9. **Prefix/atoi frame assertions accept malformed lines.** Six sites check only
   `compare(0,6,"frame ")` (`T:618,635,652,664,745,923`), index via `atoi` (`T:619,665`):
   `frame 1junk`, `frame 01`, missing newline all pass; only the reused-buffer frame is exact
   (`T:669`). `GpuLog::count` is prefix-based (`T:103-110`): `count("begin 640x480")` matches
   `begin 640x4800`, `count("end")` matches anything starting "end". Import indices never
   asserted — importing 0,0,0 satisfies `count("import ") == 3` (`T:338,917`); `dropTarget`
   logged (`T:127`) but never asserted; `bindCanvas` is an unlogged no-op (`T:122`); no exact
   call sequence ever checked, so drop-before-import ordering (`P:1238,1258`) and `ready()`'s
   `bindCanvas` (`OL:190`) can be deleted green. `fencesDropped` counted (`T:165`), never
   read: fence leak/double-drop invisible; `waitFence` ignores the fence pointer, so
   use-after-drop is undetectable. Fence `nullptr` path (`P:1330-1337`) untested — fake always
   returns non-null (`T:159`); `holdFences` is global, not per-fence, so
   head-stuck-vs-later-fence ordering can't be expressed.

10. **Heartbeat rate/flood and stage-failure handling unpinned.** Stage heartbeat asserted
    `>= 2` within 2 s (`T:698`): a 10 ms period (50× flood) passes; hook-side heartbeats are
    skipped by default everywhere else, so hook flood is invisible except while stuck.
    `heartbeat off` asserted by presence only (`T:704,954`) — sending it every link-loop
    iteration passes; sending it when never beating untested. Fixture `stageSend` always returns
    true, ignores `logFailure` (`T:313-316`): the `stageFailLogged_` latch (`P:1085-1093`) can
    be deleted/inverted green. `setKey` never injected, so `storeWrite`'s write-only-on-change
    dedupe (`P:560-565`) is untested.

11. **Production `Options` defaults/wiring bypassed by the fixture.** Every plane test injects
    sockPath, stagePath, timeout, stageSend, relayout (`T:308-324`); `$THIMSY_OVERLAY_SOCK`,
    launch.json timeout, default stageSend/setKey/nowMs, default SIGTERM relayout (`P:585-606`)
    never run. Seam factory ignores its `eglDisplay`/`eglContext` args (`T:899`): null/wrong
    handles from `OL:178-179` pass. `enableOverlayProcess` twice, `start()` twice,
    start-after-stop, stop-before-start, direct `stop()` (0 occurrences), start failure
    (too-long path, regular file at sock path — mutation: unlink anything, not just sockets,
    `P:635-642`, passes; socket mode 0600 never stat-asserted) all untested.

12. **OverlayLayer seam coverage is one happy path.** Never called: `setCrop` (both
    visibilities), seam `setOpaque`, `create` twice, `create` when unavailable (only
    `available()==false`, `T:886`), no-layer `present` (the `eglSwapBuffers` stub at `T:74`
    always returns TRUE, ignores args), show/hide/gate idempotence, gate after destroy. Create
    size precedence (`OL:172-176`: buffers > carried > predicted) tested only buffers-present;
    swapping carried/predicted passes. Turn computation (`OL:187-199`) tested at one point
    (rotation 270 at base; tip adds the orientation row): ignoring accelerometer turn or
    on-monitor suppression passes. Factory-null/attach-failure Book rollback (`OL:180-184`)
    untested. GamePause integration is turnLive-only (config mode, rotation 0, `T:931-943`).

13. **Shot edges beyond the spine.** Untested: wrong-id answer, duplicate answer, late answer
    after timeout then after a new request, `shot fail` variants `no-context`/`memfd`, shot
    with 0/2 fds (pending cleared *before* the fd check, `P:955-959` — either behaviour
    passes), shot queued behind a held fence, requestShot after disconnect, id wrap. The
    timeout test advances the injected clock but must send `shown` to wake the link thread
    (`T:1308-1310`), masking whether the shot deadline alone wakes poll (`P:1048-1056`).

14. **Follow: self-oracle colour, untested transitions and levels.** Expected hex computed
    with the same `colourOf`+`toHex` production uses (`T:1025-1038` vs `F:160`): a
    shared-pipeline colour mutation passes this file. `screenLevel` always 1.0 (`T:1048`),
    `rampHere` always false, pacing `fade` always false. Request changes while on (n/fps change
    → new `sample` line, `F:107-127`) untested — only on→off→on-with-prefx (`T:1203-1236`);
    `sampleLine` lower clamps (n<8, fps 0/>60) untested, only n=300 (`T:1092-1093`).
    `unsent()` retry (`F:149`) never exercised. Replacement map / different-n second map,
    socket-level wrong-magic map untested (only wrong-size, `T:1244-1249`). Pacing test bounds
    reads but not waits: `tick` returning `waitMs=0` forever (busy loop in production) still
    reads at rate and passes. Torn-copy test samples every 61st byte — a torn region under 61
    bytes at the boundary passes — and `whole > reads/2` is scheduling-dependent (~1 GiB of
    copying under ASan at `nice 19`).

15. **Parse/mirror/Buffers matrix gaps.** `renderForm`: B+straight and None+anything untested
    (`T:455-463`) — mutation B→Premult passes (B checked only with premult input); socket-level
    form for paths b/c/none never presented. Parse: `shown extra`, use 0/1/6, release 0/5
    valid, alloc mods 8 vs 9 / leading comma, base-0 quirks (`010`, `+1`), CRLF, tabs,
    255-vs-256 boundary, interior NUL — none. `mirrorsFor`: grid value never asserted
    (`T:488-492`, key only); non-mirror kinds checked only for `hidden` (`T:494-495`) — extra
    writes for hello/buffers pass. `keyValue` UTF-8 boundary truncation (`P:284-292`) untested.
    `Buffers`: `made(first, n<3)` partial sets (mutation leaving third buffer Free passes; all
    tests make 3), invalid-first/idx, `anyFreeInActiveSet`, release-of-Pending untested.
    `predictSize`: only DSI panel prefix tested (`T:562`) — deleting eDP/LVDS/DPI/SPI from
    `isPanelConnector` (`P:440-444`) passes.

16. **Timing shape and shared state.** Absence windows of 100–300 ms
    (`T:633,648,791,804,816,841,1223,1229,1248,1262`) false-pass under load (a verb delayed
    400 ms reads as "never") rather than flaking red; the red surface is positive waits
    (`next()` 2000 ms, `eventually` 3000 ms at 1 ms poll, heartbeat `>=2` in 2000 ms,
    `sample off` in 2500 ms against a 1 s look) at `nice 19`, `-O0` ASan.
    `NoHeartbeatWhileAFenceIsStuck` is 3.4 s of pure sleep (`T:714-717`). Side-effecting
    `eventually` predicates hide missing wakeups: `eventually([&]{ return p->present(); })`
    (`T:669`) and `eventually` calling `p->pump()` (`T:758-762`). `ASSERT_` in the void helper
    `connectWithBuffers` (`T:331-338`) returns from the helper only; the body continues into
    `present()`/`next()`. `started()` uses `EXPECT_TRUE(p->start())` (`T:325`), so a failed
    start runs the body against a dead plane. Seam test installs a global platform
    (`T:894-898`) and never uninstalls — its GamePause points into a deleted ScratchDir; the
    stand-in regroups by suite, so file-end `PlaneTest`s execute after it.
    `THIMSY_LAUNCH_JSON` set/unset only on the success path (`T:935,951`).
    `TheSharedRequestFromTheKeys` leaves rainbow-effect persist keys in the global store
    (`T:1060-1081`); correctness depends on every later property-reading test re-initing.
    `ANewLaunchClearsTheLastLaunchsPath` assumes `getppid() != 1` (`T:855`). No shuffle/repeat
    in the stand-in, so order dependence is never probed. Sanitizer coverage is one point:
    ASan+UBSan+LSan, `-O0`, GCC x86_64 only, for an aarch64 target — no TSan despite
    link/render/test threads and the global fence waiter.

## Checked / cleared

- CI builds **and runs** the binary (chain in finding 8); `-k` doesn't mask a compile failure;
  guard refusal (MemAvailable < 6 GB / loadavg) and missing summary line both fail the suite;
  crash/timeout/ASan abort surface as nonzero exit. No skip/disable/conditional path in the
  file; `DISABLED_` would not disable anything in the stand-in. EGL/PNG absence is a compile
  error and CI installs both. Fresh runner, no cache, serial execution, unique `mkdtemp`
  scratch per fixture, fresh property store per `StoreTest`.
- Frame-after-fence and show-after-frame ordering (`T:626-637`), hide-drops-unsent with buffer
  recovery (`T:639-654`), release rule incl. epoch invalidation at unit level (`T:503-527`),
  relayout only-when-idle + not-on-render-thread + carried size (`T:795-852`), launch-key
  clearing (`T:854-869`), miss-then-late-hook (`T:722-732`), follow ask/map/publish/off/re-ask
  and wrong-size map refusal (`T:1203-1255`), seqlock torn-copy stress (`T:1130-1163`), pacing
  rate bounds (`T:1165-1201`), shot one-at-a-time/fail/timeout spine (`T:1269-1316`), exact
  alloc-answer line + fd count, exact verb lines for show/hide/pause-on/turn/sample.
  `TearDown` stopping a leaked process plane (`T:306`) is good hygiene. Tip's orientation reset
  before assertions is the right order.

## Refactors, leverage order

1. **Count/skip floor + environment hygiene in the harness**: per-binary expected count (or a
   checked-in count the registry verifies), skipped == 0, `failed == 0` from the summary not
   just exit code; `env -u GTEST_FILTER` on the run line; registry rejects make
   conditionals/`::=`/`!=`/`$(eval` in fragments and bans redefining `COMPAT_*` run/flags.
2. **Failure- and identity-capable fakes** (extends the prior review's item): FakeGpu records
   full `Layout` + fd identity per target, can fail each call and return fence `-1`/`nullptr`,
   records thread ids and exact call sequence; FakeHook distinguishes timeout/EOF/error,
   can send/receive >3 fds and overlong lines, counts heartbeats instead of skipping them.
3. **The missing socket-level cases**: linear set + `use` end to end, `pause off` (gate,
   detach, destroy-while-gated), reconnect-to-presented-frame, loss variants, garbage-then-valid,
   peer-uid refusal, shown-only/gated-only replay and relayout block.
4. **Exact assertions**: full frame lines, exact Gpu call sequence incl. drop/bindCanvas/fence
   drops, heartbeat rate bounds both ways, stage-failure latch, `setKey` dedupe.
5. **Deterministic timing**: replace absence sleeps with negative checks bounded by a stated
   multiple of the period; drop or widen the seqlock `whole > reads/2` bound; helper
   `ASSERT`s return bool and assert in the caller. TSan job for this binary if the toolchain
   allows.

Gaps: static review only (local build refused by the memory guard, not bypassed); no device or
real-hook run; mutation escapes by reading; dedupe by prior report text; branch-protection
required-check status is not in the tree and was not verified.
