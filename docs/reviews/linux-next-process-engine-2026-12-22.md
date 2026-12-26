# Adversarial review: `installer/app/lib/engine/process_engine.dart` (413 lines)

Reviewed at queue base `373eaef6`. The file is byte-identical at
base, at current linux-next tip `6ec58779c`, and in the review
worktree (sha256 `dc0a2089…`, empty diff); tip changes to
`engine.dart`/`fake_engine.dart` are storage/preseed doc comments
and a fake `failed` field, nothing this file implements. Review
only, no fixes.

Dedupe: review #408 (`process_engine_test.dart`) already filed the
test-side gaps — argv boundaries invisible to the harness,
`prepare`/`locateEngine`/`detect --watch` unexercised, cancel
escalation and one-shot error branches unpinned, Windows skipped.
The `app_state.dart` review covers `stderrLog` growing unboundedly
and one-shot calls having no timeout or shutdown handle; the
`common.dart` review covers the suppressed local-error message.
None of those are re-raised; findings 3 and 7 below are the
subject-side defects behind two of #408's unpinned contracts,
stated as behaviour, not test gaps.

Evidence: full read against `engine.dart`, `events.dart`
(`JsonLinesDecoder`), `app_state.dart` callers (`_follow`,
`stopDetect`, `shutdown`, the cancel* methods), `main.dart:38`,
`installer/docs/engine-protocol.md`, and the engine's own
child-kill machinery in `tools.rs`/`drivers.rs`. No subject code
was executed: the relay is amber (tiny jobs only) and an
execution-risk notice on a local-clone exec result barred
running/building/testing that copy, so no `flutter analyze`/`test`
this round. Review #408 ran the suite 16/16 at these exact bytes.
One probe of my own Dart snippet (not repo code) verified finding
9's `StreamController.close()` semantics.

## Verdict

The argv half is careful: no shell, every value its own argument,
empty confirm bindings (`--confirm-serial ''`,
`--confirm-root-id ''`) preserved while empty imports/paths are
filtered, malformed UTF-8 on both streams degraded to U+FFFD
instead of killing the run, and a missing binary or a result-less
exit always synthesises an error plus a failed result. The
lifecycle half is where it is weak: the run's end is keyed to
stdout EOF rather than process exit, success is decided before
the exit code is known, and `cancel()` returning does not mean
the engine — let alone its tools — has stopped. For the one
process in the app that erases drives and flashes devices, those
are the wrong three seams to be loose.

## Medium-high

1. **Engine death does not end the run unless the user cancels.**
   The wait is `Future.any([stdoutDone, exitedAfterCancel])`
   (`:341-344`): `proc.exitCode` is only consulted after
   `_cancelRequested` fires. If the engine dies (crash, abort,
   OOM-kill) while a tool or grandchild still holds stdout open,
   no result is synthesised and the stream never closes — the UI
   spins on a dead run until the user happens to press Stop,
   which is the only path that arms the exit watch and the
   500 ms drain. The held-stdout case the drain was built for is
   handled only on cancel, not on death. Reachable on macOS,
   where `tools.rs` has neither Linux's `PR_SET_PDEATHSIG` nor
   Windows' kill-on-close job object, so a crashed engine leaves
   its tool running with the pipe; and on any platform via a
   tool's own child inheriting stdout. The mirror image also
   hangs: stdout EOF with the process still alive (closed its
   output, wedged in cleanup) waits on `proc.exitCode` at `:350`
   with no bound, so `_follow`'s `onDone` — handle clearing,
   prepare chaining — never fires even though a result arrived.

2. **Success is decided without the exit code, and a typed event
   outranks a later failure.** `_one` returns the first event of
   type `T` whenever it is not itself a failed result (`:56`):
   `catalog`/`resolve`/`space` therefore return success if the
   typed line arrives and the engine then sends an `error`, a
   failed `result`, or crashes — the synthetic
   `engine_crashed` + failed result from `_run` are read and
   discarded. The protocol says those three commands print the
   typed line *or* an error, so this needs an engine that fails
   after printing (panic between print and exit is enough) —
   exactly the partial-failure case the synthetic result exists
   for. Symmetrically, once `sawResult` is set the exit code at
   `:350` is never checked: `result ok:true` followed by exit 1
   (or 2) is reported as success for streaming runs and for
   `clean`/`drivers`/`preseed`, and events after the result —
   a second result, a late error — are forwarded verbatim
   (`:321-332`), so `RunState` can be overwritten by a second
   result after `running` already cleared. The `engine.dart`
   contract "always ends with exactly one result" is asserted by
   neither side of this file.

3. **`cancel()` returning does not mean anything has stopped.**
   On the 5 s timeout it fires SIGKILL and returns without
   awaiting `_ended` (`:404-412`), so `cancelFlash`/
   `cancelCard`/`shutdown` proceed — Stop re-enabled, window
   closing, card removable — while the engine is still dying.
   Worse, cancel-before-start only works inside the same 5 s
   window: if `Process.start` itself takes longer (Windows AV
   scan of a fresh binary is the realistic case), `_process` is
   still null when the timeout fires, the SIGKILL is a no-op,
   `cancel()` returns, and the engine then starts anyway,
   killed only by the `_cancelled` check at `:313` if the app
   process is still alive to run it; after window close it runs
   the flash/card-write unsupervised. And the SIGKILL itself
   orphans the tool on macOS (no PDEATHSIG, no job object, and
   SIGKILL bypasses the engine's SIGTERM handler that would
   have killed the tool), plus any tool grandchildren everywhere.
   A related delay: if the app was launched with SIGTERM ignored,
   the engine's handler deliberately stays uninstalled
   (`tools.rs` `install_signal_handlers`), so every cancel burns
   the full 5 s before escalating.

4. **The generic-error path reports "ended" while the engine may
   keep running.** The catch-all at `:378-389` (stdout stream
   error, decoder blow-up on pathological JSON, subscription
   cancel failure) synthesises `engine_crashed`, fires one
   SIGTERM, and the `finally` closes the stream and completes
   `_ended` — no wait, no SIGKILL escalation. An engine that
   ignores SIGTERM (finding 3's inherited-ignore case) or is
   wedged keeps flashing/writing after the app has marked the
   run failed, cleared busy, and let the user start another job
   or unplug; a later `cancel()` returns instantly because
   `_ended` already completed. The same catch also mislabels
   the drain: a stdout error arriving during the post-cancel
   500 ms drain (`:346`, where `timeout` propagates errors, not
   just expiry) replaces the `cancelled` outcome with
   `engine_crashed`.

## Medium

5. **Stderr tail is raced away.** After stdout EOF and exit,
   `err.cancel()` at `:351` runs immediately, with no drain of
   the stderr pipe. Lines still in flight — a panic message, the
   last tool output, exactly what `stderrLog`/"Copy details"
   exists for — are discarded nondeterministically. The cancel
   path drains stdout for 500 ms but gives stderr nothing.

6. **Every spawn failure is `engine_missing`.** The
   `ProcessException` arm (`:369-377`) maps permission-denied
   (engine present but not executable, quarantined by AV),
   bad-exe-format/missing DLL, EMFILE, and argument-too-long to
   the same code and localised "missing" message, with only
   `e.message` as detail. Combined with `locateEngine` (`:23-31`)
   doing no existence or version check — `THIMSY_ENGINE` may be a
   relative or bare PATH name, and a stale engine from another
   install is accepted silently until a flag it doesn't know
   turns into a usage-error exit 2, reported as
   `engine_crashed` — the first-run failure mode of the whole
   app is systematically misdiagnosed.

## Low

7. **Stdin is never closed.** `Process.start` (`:310`) leaves the
   child's stdin pipe open for the run's life and nothing writes
   to it. Today's engine never reads stdin and pipes/nulls its
   tools' stdin, so this is latent: the first engine or tool
   prompt that reads stdin hangs until cancel instead of seeing
   EOF. (Flagged as unpinned in #408; here as the defect.)

8. **Free-text values go in as separate `--flag value` pairs
   against an inherited cwd/environment.** The workspace is a
   free-text field; a relative workspace resolves against
   wherever the app was launched from (so `clean`'s deletion
   scope depends on launch cwd, engine guards aside), and a
   hyphen-leading value (`-backup`, a `-x.7z` import) is handed
   to clap as the next token rather than `--flag=value`, where
   it can be parsed as a flag. Override keys containing `=` or
   starting with `-` have the same shape via `--set`. No
   `workingDirectory` or environment is pinned, so `PATH`,
   loader variables and `THIMSY_*` test hooks inherit wholesale.

9. **No-listener and backpressure footguns.** `_out` is a plain
   single-subscription `StreamController` (`:260`) and the
   process starts in the factory (`:281-288`) whether or not
   anyone listens. Probe-verified: `close()` with no listener
   ever attached never completes, so `_ended` never completes
   and every `cancel()` burns the full 5 s; a second `listen`
   after a cancelled first throws. Current callers all listen
   synchronously, so this is API fragility, not a live bug.
   There is also no backpressure or line-length cap anywhere:
   a flooding or never-newline-terminated stdout/stderr line is
   buffered whole in memory (the unbounded `stderrLog` list
   itself is the app_state review's finding, not re-raised).

## Checked / cleared

No shell anywhere (`runInShell` never set), so no argument
injection through paths; empty-string confirm bindings preserved
while null omits the flag, matching the engine's swap-refusal
contract; empty imports/paths/storage roots filtered; malformed
UTF-8 and stray non-JSON stdout lines degrade to `raw` log
events instead of ending the run; cancel-before-start and
held-stdout-after-cancel both handled inside their windows;
one-shot failed results throw with the engine's error and log
path; the engine side kills its tools on Linux (PDEATHSIG),
Windows (kill-on-close job) and Unix SIGTERM (handler), and
`drivers` nulls pkexec's stdin — the orphan gaps in finding 3
are specifically macOS, grandchildren, and SIGKILL.

## Refactors, leverage order

1. Key run end to process exit, not stdout EOF: always race
   `exitCode` against stdout, drain both pipes briefly after
   exit, then synthesise the terminal events. Fixes findings
   1 and 5 together.
2. Gate on a terminal state: stop forwarding after the first
   result, reconcile result `ok` with the exit code, and make
   `_one` require a clean end (typed event, no error, exit 0)
   before returning success.
3. Make `cancel()` mean stopped: await death after SIGKILL,
   cover the start race (don't return before the process exists
   or is provably never starting), and run the same kill ladder
   from the generic-error path instead of fire-and-forget
   SIGTERM.
4. Map `ProcessException` by errno and validate the located
   engine (exists, executable, version handshake via `catalog`)
   before the first real command.
5. Close stdin at spawn, pass values as `--flag=value`,
   absolutise workspace/job/root paths, and pin cwd/environment.

## Gaps

Static review plus the one Dart-semantics probe; no
`flutter analyze`/`test` or subject probes this round (relay
amber, tiny jobs only; execution-risk notice on the local clone
barred running that copy) — #408's 16/16 at identical bytes is
the test evidence. No Windows/macOS execution: the macOS orphan
and Windows start-latency paths are reasoned from `tools.rs`
cfg gates and Dart semantics, not observed. Engine-internal
behaviour (clap hyphen handling, tool grandchildren) is read
from the protocol doc and call sites, not exercised.
