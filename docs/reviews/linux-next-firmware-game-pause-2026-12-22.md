# Adversarial review: `nano/platform/firmware/GamePause.cpp` (677 lines)

Reviewed at queue base `373eaef6`. At current linux-next tip `fe5b0e7a`
the file is 646 lines: the drastic-nano native-session paths are gone
(pid targets, `writeNativeMarker`, native freeze/close) and clean-close
apps are terminated by `closeGame` itself after the worker. Every
finding below stands at tip unless noted; the native bare-pid SIGKILL
is gone with that removal and is not filed. Review only, no fixes.

Dedupe: the `NanoOverlayPause.h` and `NanoOverlayPause_test.cpp`
reviews already raised the worker/queue identity gaps (driver-only
layer identity, single-slot `toggled_`/`stopped_`/record assumption,
undo failures discarded by `leave()`, `letRun` returning ticket-done
only, fallback on superseded/dead), and the `NanoMenuOverlay.cpp`
review raised the frozen marker in the shell-writable
`/data/local/tmp` trusted as root (symlink truncation, arbitrary
thaw path). Those are cited where they overlap, not re-raised. This
file is the Drivers half those reviews could not see: binder/`am`/UDP/
`/proc`/`kill`/marker I/O and the worker thread itself.

## Architecture verdict

The seam is right: shared queue/worker/choice rules in
`NanoOverlayPause.h`, this file only the platform effects, one worker
thread so a pause can never land after its resume, records written
before the engage they describe, `madeNs` ordering into
system_server, held-state published under the mutex for `held()`.
The recurring weakness is that the effects are *fired*, not
*confirmed*: shell commands with no deadline on the only worker,
`am`/UDP/`kill` results either unchecked or taken as proof the state
changed, and marker writes whose failure nobody reads. Identity is
likewise thinner than the queue's: a package name (the pid argument
is discarded for packages), a bare pid set for sigstop, and a UDP
port for RetroArch.

## Medium-high

1. **Unbounded shell work on the sole worker wedges every pause,
   resume and close.** `firstLine()` (`:156-166`) is `popen` +
   drain-to-EOF + `pclose` with no timeout; `startPauseActivity`
   (`:168-173`) and the force-stop in `close()` are bare `system()`.
   A hung `dumpsys`, `am`, or shell (system_server wedged — exactly
   when appctl is also failing) blocks the worker forever: the queue
   stops, `postAndWait` callers time out and proceed on the
   assumption the request is merely slow, and nothing ever recovers
   short of process death. The stated bounds are illusory where they
   matter: `waitInFront`'s `kFrontWaitMs` deadline (`:555-567`) is
   only checked *after* `firstLine` returns, and
   `pauseActivityRunning()` drains a full `dumpsys activity
   activities` through `grep -c` on the recovery path. The appctl
   binder call is bounded (`kAppCtlCallMs`); its shell siblings are
   not.

2. **Engage/undo success is asserted, not observed, for three of
   five drivers.** Lifecycle engage is `am start` exit status only
   (`:168-173`, `:495-499`): nothing verifies NanoPauseActivity
   actually came to front (contrast `waitInFront`, which exists for
   the undo direction), so a start that exits 0 without fronting —
   activity disabled, user locked, task refusal — reports `kOk`,
   the fallback never runs, and the game runs under the menu.
   `undo()` (`:521-544`) is worse: lifecycle ignores
   `startPauseActivity(true)`'s result, retroarch_cmd ignores both
   the status probe outcome and the send, sigstop ignores every
   `kill` result — all return `kOk`, after which `forget()` deletes
   the respawn record. A failed finish therefore strands the pause
   activity in front of the game with no record and no retry (the
   60 s watchdog is the only rescue, and the re-arm keeps extending
   it while the worker believes the hold stands). RetroArch engage
   has the same shape one level down: `toggled_ = retroArchSend(...)`
   (`:509`) records that a UDP datagram left the socket, not that
   RetroArch toggled; a lost datagram leaves the game playing while
   Nano believes it paused, and the undo toggle then *pauses* it on
   menu close if the status probe reads PAUSED for another reason.

## Medium

3. **Marker writes can fail silently, and the frozen marker has two
   owners and no merge.** `writeFile` (`:206-214`) ignores short
   writes, never fsyncs, and returns void; every caller proceeds
   regardless — lifecycle/retroarch engage without a respawn record
   (`record()` `:646-652`), sigstop signals pids whose marker write
   failed (`:516-519`), so an overlay crash in either case leaves
   the game paused/stopped with nothing to recover from, defeating
   the record-before-engage design. The frozen marker is also
   overwritten wholesale by sigstop engage and unlinked wholesale by
   its undo, clobbering any pids `NanoMenuOverlay.cpp` recorded in
   the same file meanwhile (and vice versa); `forget(kSigStop)`
   (`:615-617`) clears `stopped_` but, unlike every other driver,
   does not unlink the marker, so a forget-without-undo leaves stale
   pids for the start-up pass to SIGCONT after possible reuse. The
   paused marker is the unfiled sibling of the frozen-marker
   finding: same predictable path in `/data/local/tmp`, `O_TRUNC`
   without `O_NOFOLLOW` on write and follow-on-read in
   `recoverRecord`, so a planted symlink truncates its target as
   root and a planted record makes recovery finish an activity or
   toggle RetroArch.

4. **Target identity is a package name, a pid set, and a port —
   none bound to the instance that was paused.** `target()`
   (`:351-356`) discards `pid` whenever a package is present, so a
   queued close/resume that outlives its `postAndWait` timeout
   (finding 1 makes this reachable) acts on whatever instance of
   the package is current when the worker reaches it — including a
   relaunch the user started after Close Game timed out; `madeNs`
   orders appctl requests against each other, not against launches.
   Sigstop's `stopped_` is bare pids from a `/proc` cmdline scan
   (`:128-153`): pid reuse between scan and `kill(SIGSTOP)`, or
   before the undo `SIGCONT`, signals an unrelated process;
   processes the game spawns after the scan, and helpers whose
   cmdline is not `<pkg>[:name]`, are never stopped, so the "paused"
   game can keep running through its children. RetroArch is
   whoever answers UDP 55355: engage never checks the answering
   process is the target package (or RetroArch at all), so a
   profile naming retroarch_cmd for one game toggles a different
   RetroArch instance/content that happens to be playing, and the
   status-to-toggle race (user pauses between `GET_STATUS` and
   `PAUSE_TOGGLE`) inverts the intended state in both directions.

5. **Recovery deletes its evidence before acting, and its probe
   matches mentions, not state.** `recoverRecord()` (`:628-644`)
   unlinks the paused marker before parsing and before
   `startPauseActivity(true)`/`retroArchSend`, whose results it
   ignores: one failed finish and the record that would retry it is
   gone. `pauseActivityRunning()` counts any `NanoPauseActivity`
   substring in the whole `dumpsys activity activities` dump —
   task history and finished records included — so recovery can
   "finish" an activity that is not running (starting it with the
   finish extra, fronting it briefly) or, with the count inflated
   by history, take the finish branch on a stale record.

6. **`/proc` scan edges read as "gone" / "not running".**
   `pidsOf` reads 255 bytes of cmdline (`:141-150`): a package name
   longer than that can never match, so sigstop engage fails (and
   falls back) and `waitGone` returns instantly for such packages;
   an unreadable `/proc` likewise yields the empty set, which
   `waitGone` (`:569-577`) treats as "processes ended" and sigstop
   engage as `kFailed`. `waitGone` also polls the full scan every
   50 ms for up to 3 s on the worker, compounding finding 1's
   head-of-line blocking for every queued request behind an abandon.

## Medium-low / low

- **Worker start is a latch set before the thread exists.**
  `post()` (`:370-379`) sets `started_ = true` then constructs
  `std::thread`; if construction throws, the exception propagates
  to the caller (render thread) and the queue is wedged with
  `started_` true forever. The detached thread also captures `this`
  on the stated never-destroyed platform contract — true today,
  enforced nowhere in the type.
- **Re-arm can front the pause activity after the user let go.**
  The 30 s re-arm (`:394-401`) unlocks and calls
  `startPauseActivity(false)`; a resume posted during that `am`
  call queues behind it, so the activity is re-fronted and only
  then finished — a visible flash of the pause activity over the
  game the user just returned to, longer the slower `am` is.
- **`choiceFor` re-reads and re-parses all hotkey profiles on
  every pause** (`:110-122`, `:478`), on the worker, with no cache
  or mtime check; profile I/O latency lands directly in pause
  latency, and a profile edit mid-hold changes the driver the
  *next* layer engages while the current hold's undo still uses
  the old one (the worker stores the driver per layer, so this is
  consistent, but the choice is re-derived rather than pinned to
  the launch).
- **`readFile`'s cap is soft** (`:217-227`): the loop appends
  512-byte chunks while under 4096, overshooting by up to 511
  bytes; harmless for the record parser, but the comment's "first
  4 KB at most" is not what the code does. `firstLine` similarly
  keeps only the first 511 bytes of a line and trims spaces but
  not tabs.

## Checked and cleared

- Request ordering and the retry-scheduling loop step (resume
  cancelling a scheduled retry rather than waiting behind it),
  `publishHeld` snapshot discipline for `held()`, `madeNs` capture
  at post time, record-before-engage ordering when the write
  succeeds, RetroArch status gating (`raToggleAtPause`/
  `raToggleAtResume` — the race in finding 4 is between probe and
  toggle, not in the gate), `shellQuote` on the force-stop package,
  constant shell commands elsewhere (no package interpolation into
  `am`/`dumpsys`), re-arm at half the watchdog period, close
  fallback only on no-answer (`closeFallbackAllowed`), and the
  appctl status mapping via the shared `sentOutcome`.

## Refactors, in leverage order

1. One bounded shell runner (fork/exec with deadline and kill)
   replacing `popen`/`system`, used by `am`, `dumpsys` and
   force-stop, so every driver call has the bound appctl already
   has.
2. Verify-after-act for lifecycle (front check on engage, gone
   check on undo) and return real `Sent` from every `undo` arm;
   only `forget()` the record on observed success.
3. Marker writes that report failure (and fsync), one owner/merge
   rule for the frozen marker, `O_NOFOLLOW` + root-only directory
   for both markers (with the NanoMenuOverlay finding).
4. Bind targets to instances: keep the pid (or a start-time) with
   the package, pidfd/start-time checks before sigstop signals,
   and a RetroArch identity check (or accept and document
   port-as-identity in the profile contract).

## Gaps

Static review only: plain-text reading of the file at base and tip
via the GitHub connector (an execution-risk notice on the fetched
tree barred building/running it here), plus the interface contract
in `NanoPlatform.h` and the prior overlay-pause reports for dedupe.
No firmware/AOSP build, no device run; `am` exit-status behaviour,
`dumpsys` output shape, `/data/local/tmp` writability and
system_server wedge behaviour are as documented/observed in prior
reviews, not re-measured. Whether any shipped profile selects
sigstop or retroarch_cmd (reachability of findings 2/4) was taken
from the header review's statement that shipped fallbacks are
`none`, not re-audited here.
