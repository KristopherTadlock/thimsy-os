# Adversarial review: `nano/platform/linux/tests/gamepause_test.cpp`

Queue base `373eaef6` (564 lines, 16 tests). At current
`linux-next` tip `3f3bc53d` the pid parameter is gone from the
pause API and two `requestStageVerb` tests were added (a
>100-byte answer read whole, a full backlog waited out within
the timeout); the subject changed with them. Findings below are
at base; those two new tests close only the direct-request
presentation gap noted in finding 5, the rest stand at tip in
substance. Review only; no fixes.

Evidence: full read of the file at base, its subject
(`nano/platform/linux/GamePause.cpp`/`.h`), `platform.mk`'s
harness and `tests/run.sh` wiring. Suite built from a base
extract with direct g++ (ASan/UBSan; `platform.mk`'s 6 GB
memory guard refuses on this VM) and run: **16/16 passed**. A
combined run of **11 disjoint subject mutations also passed
16/16**: `stagePath` ignoring `$THIMSY_STAGE_SOCK`, park's
reply-trim deleted and its `"ok"` check widened to a prefix,
`closeGame` never clearing the hold, `held()` ignoring the
pid, `turnLive` dropping the `sdl_program` check and ignoring
a failing verb sender, a re-pause rewriting the held identity,
`waitSent` returning false, `recover()` clearing the hold, and
`kParkAnswerMs` 600 → 60.

Deduped against PR #160: the firmware `GamePause.cpp`,
`NanoOverlayPause.h`/`_test` and overlay-plane reviews (the
shared hold logic and the Android side). What follows is this
suite's own presentation gaps against the Linux subject.

Verdict: a strong centre — a real `SOCK_SEQPACKET` stand-in
stage and a gate recorded into the same ordered event list, so
verb text *and* gate/stage ordering are exact for pause,
resume, abandon, stopping, close-at-once, keep-running and
let-run; a busy stage's dropped pause and dropped resume
(including the gate re-closing for the retry) are presented
for real; park's capability gate and the live turn's four
dispatch kinds are exact where presented. The weaknesses are
identity and failure shapes the fixture never takes: one game,
one gate that always succeeds, one panel rotation, and
several entry points (`stagePath`, `waitSent`, `recover` while
held, `closeGame`'s hold-clearing) never presented at all.

## Medium-high

1. **The held identity is presented for one game only, and
   re-pausing another game is never presented.** Every
   multi-pause case re-pauses the same package (the map, the
   clock's reason joining). `pause("ppsspp", …)` while
   `retroarch` is held — the subject returns early and keeps
   the first identity, so a later `resumeTarget("ppsspp")`
   must do nothing and `held("retroarch")` must stay true — is
   absent; mutation-verified, rewriting `package_`/`pid_` on
   the early return stays green, which is exactly the
   wrong-game-thawed failure `resumeTarget` exists to prevent.
   Likewise `held()` is asserted only positively for the exact
   pair: `held()` ignoring the pid is green (the wrong-pid
   case is presented to `resumeTarget`, not to `held`), and
   `held` before any pause / after abandon is unpresented.
   The reason bits are local copies (`kMenu`/`kClock` spelled
   in the test, `NanoOverlayPause.h` not included) and the
   subject ignores `reasons` entirely, so a renumbering of the
   shared constants, a pause with `reasons == 0`, or the
   reason set shrinking (`kMenu|kClock` → `kMenu`) are all
   invisible here.

2. **`closeGame`'s hold-clearing is never observable in the
   suite.** Both close tests call `stopping()` first, which
   already clears `paused_`, then `abandon(false)`; the
   `EXPECT_FALSE(p->paused())` would hold even if `closeGame`
   cleared nothing — mutation-verified green. The shapes that
   distinguish it are absent: `closeGame` on the held game
   with no prior `stopping()` (hold cleared, no gate verb —
   or is that the intended contract?), `closeGame` naming a
   different package or a different pid while a game is held
   (the `close now` is sent but the hold must survive), the
   `pid <= 0` wildcard arm, and a dropped `close now` (busy
   or absent stage) leaving the hold for a retry, as the
   dropped-resume test pins for resume. Close-at-once is the
   destructive verb; its failure and identity semantics are
   the least presented in the file.

3. **The gate never fails, is never removed, and is never
   swapped mid-hold.** `Wire::gate()` and both ad-hoc gates
   always return true. A gate returning false on `pause on`
   (hook connection dead: the stage holds the game, the gate
   never closed — `paused()` still true), on `pause off`
   during resume/abandon, `setGate(nullptr)` after a gate was
   set, pausing with no gate at all and resuming after one is
   set (the O5 connect-late shape in the other order), and
   replacing the gate while held (the new gate gets
   `pause off`, the old never does) are all unpresented. The
   subject logs and carries on in each case; nothing pins
   that the hold bookkeeping stays paired when it does.

4. **Park's timeout is not presented; the "no answer" case is
   an EOF, and the constant is a self-oracle.** The empty
   answer makes `AnsweringStage` close the connection, so
   `requestStageVerb` returns on end-of-stream in
   milliseconds (observed ~40 ms in the extract run), not
   after `kParkAnswerMs`. A stage that accepts and then says
   nothing — the actual freeze-hung shape — is never
   presented, and the only timing assertion is
   `< kParkAnswerMs + 900`, so shrinking the constant to 60
   is green (mutation-verified) and growing it is bounded
   only by itself. Reply dialects are one spelling each:
   `"ok"` exact and `"error frozen"`; `"ok\n"` (the trim the
   subject does) and a prefix widening (`"okay"`) are both
   green mutations, and `"OK"`/`" ok"` refusals, park while a
   pause is outstanding, and `keepRunning` changing between
   `parks()` and `park()` are unpresented.

## Medium

5. **Whole entry points and path resolution are unpresented.**
   `stagePath()` precedence (configured > `$THIMSY_STAGE_SOCK`
   > `/run/thimsy/stage.sock`, empty env) is never called —
   every test sets `Options::stagePath`, and ignoring the env
   var is a green mutation, so the production default path
   the overlay actually uses is asserted nowhere.
   `waitSent` is never called (returning false is green);
   `recover()` is called only when nothing is held (clearing
   the hold is green); `letRun` is presented once at 1500 ms
   (0/negative unpresented); `sendStageVerb` directly
   (nullptr verb, empty path, `logFailure=false` — the
   heartbeat's shape) and, at base, `requestStageVerb`
   directly are absent (tip adds two request tests). The
   too-long path is presented at 200 chars for `pause` only;
   the `sun_path` boundary (107/108) and the same refusal
   through `park`/`closeGame`/`turnLive` are not.

6. **The live turn is presented at one panel rotation and
   one launch shape per kind.** Panel rotation is only ever
   90; launch `rotation` only 90 (0 for the monitor);
   `rotation_mode:"sdl"` always with `sdl_program:"1"`, so
   dropping the `sdl_program` check is green — an SDL-mode
   launch of a non-SDL program would get `rotation` instead
   of the hook's `turn` delta. Failure shapes are absent:
   missing/corrupt/non-object `launch.json`, a failing verb
   sender (ignoring its false is green), RetroArch with the
   stage send failing (must return false and not tell the
   hook) or with no sender (returns true, hook not told),
   unknown tokens, garbage panel/accel values. After the
   first case only `lines.back()` is checked and
   `wire.events()` is never re-read, so an extra stage verb
   sent by the SDL/config arms would stay green. The test
   also leaks its environment on failure paths:
   `THIMSY_LAUNCH_JSON` is unset only at the end, so an
   `ASSERT` in `writeLaunch` leaves it set for later tests in
   the process.

7. **No count floor in the harness.** `platform.mk`'s
   `check-platform-linux` sums the per-binary counts and
   fails only on a missing summary line or a failing binary;
   deleting any of these 16 tests — or `gamepause_test` from
   `PLAT_TESTS` entirely — lowers the total silently and
   stays green in `tests/run.sh`. The race test is honest
   about its limits (it passes against the racy version, by
   its own comment) but nothing pins that the other 15 still
   exist.

8. **Fixture edges.** `Stage::verbs()` reads into a 64-byte
   buffer (a longer verb would truncate silently — the
   subject's longest is `ra THIMSY_ROTATION n`, so this is
   latent), and its accept loop blocks in `recv` on a
   connection that never sends, which the dropped-resume
   test works around by hand rather than the fixture
   bounding it. `AnsweringStage` serves exactly one
   connection, so a second request in one case cannot be
   presented. The busy-stage pause bound (`< 1000 ms`) is
   loose enough to pass a subject that waits most of a
   second on the render thread, and after the fillers close
   the dropped pause is never retried to success (the resume
   retry is presented; the pause retry is not).

## Gaps

Built and run from a base extract with direct g++ and the
compat property/log stubs, not through `platform.mk`/`tests/run.sh`/CI
(the 6 GB memory guard refuses on this VM); no device, stage,
hook or overlay run — gate/stage behaviour assessed from the
subject and the fixture. Mutation evidence is one combined
run of 11 disjoint mutations, not each isolated. Tip assessed
by diff; the suite was not re-run at tip.
