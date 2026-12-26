# linux-next adversarial review: `installer/engine/crates/thimsy-engine/src/runlog.rs`

- File: `installer/engine/crates/thimsy-engine/src/runlog.rs` (669 lines)
- Reviewed at queue base `373eaef6`; byte-identical at linux-next tip
  `fe5b0e7a` (checked 2026-12-23), so all findings stand at tip.
- Also read: `src/tests/runlog.rs` (624 lines), the `cli::run` caller,
  `events.rs` (`Reporter`/`LogSink` seam), `tools.rs` signal handler.
- Deduped against the installer tools/catalog/lp and flash reviews
  (tool-output trust, identity binding, success-without-verification
  themes are cited, not re-filed).
- Review only — no fixes, no merges.

## Verdict

The shape is right and unusually careful for a log: `create_new` naming
with same-second suffixes, prune restricted to run-log-shaped names,
progress thinning, a warning (not a failure) when the log can't be made
or written, poison-tolerant locking so a panic can still end the log, a
panic hook that captures location, and an async-signal-safe stop line.
The weaknesses are at the edges the tests don't present: the log folder
is trusted as-found (symlinks, other runs, other people's files), the
log's contents and size are unbounded and unredacted, and several
"the log ends with why" paths can silently not happen or happen to the
wrong descriptor. The suite is strong on names/dates/folders/thinning
but presents one run, one folder shape, and success-only filesystems
except `/dev/full`.

## Findings

### Medium-high

1. **Prune trusts the folder as-found and can delete outside it, or
   another run's live log.** `create` does `create_dir_all` and `start`
   prunes whatever `logs` resolves to: a planted `logs` symlink in a
   workspace/job folder redirects both the log and prune's deletions
   into the target directory, where any file matching
   `YYYYMMDD-HHMMSSZ-*.log` (digits unchecked for validity — month 99
   counts) is removed. The workspace is a user-picked folder, so this
   is the "other programs' files" case the test pins for *names*, but
   not for a redirected folder. Separately, prune protects only
   `current`: two concurrent runs sharing a workspace (or the per-user
   folder) prune each other's still-open logs once the count passes
   `KEEP` — on Unix the live log is unlinked under its writer and the
   run finishes with no log at all; the count also treats a
   clock-skewed future-dated log as newest forever, crowding real logs
   out of the 30.

2. **A dead log is still announced as the run's log.** `start` writes
   the header without checking whether it landed: if the first write
   fails (disk fills between create and header), `write` warns once,
   drops the file, and `start` still prunes and emits
   `Event::LogFile` naming a log that will receive nothing — every
   later line, including `finish`/`panicked`, is a silent no-op. The
   app (and a user following the path for support) is pointed at an
   empty or header-only file with no indication in the log itself.
   Same shape in miniature: a partial `write_all` leaves a torn last
   line and then stops, so the file can end mid-line with the warning
   only in the app.

3. **The stop-signal descriptor is a single global with a close/reuse
   race.** `stop_signal` stores one raw fd. A second `RunLog` in the
   process overwrites the first's registration (the test suite itself
   creates two), and dropping the second clears it while the first is
   still open — that run then gets no stop line. Worse, `note` loads
   the fd and writes without holding anything open: if the owning
   thread concurrently takes/drops the file (`write` failure path or
   `Drop`) and the descriptor number is reused — a tool pipe, a device
   node — the handler writes `Finished: stopped by signal …` into the
   reused descriptor before `_exit`. The comment "a descriptor we keep
   open while it's stored" is exactly what the race violates. The
   handler also writes with no regard for a `write_all` in flight on
   another thread, so the stop line can interleave into the middle of
   a line rather than ending the log.

### Medium

4. **Contents are unbounded and unredacted, with default permissions.**
   Every tool-output line and prompt body is written verbatim, the
   header records the full argv, and `output` records result JSON
   (drive serials, root identity tokens). Nothing caps a single run's
   size — a tool spewing output fills the disk the install is writing
   to, with a flush per line slowing the run it is logging — and
   `KEEP` bounds count, not bytes, so 30 such logs persist. The file
   is created with default umask permissions (typically world-readable
   on Unix) in a workspace the user may share or sync; there is no
   `0600`/ACL tightening and no redaction seam, so anything a tool
   prints (paths, serials, a future credential-bearing prompt) is
   kept for 30 runs.

5. **Coverage of commands is inconsistent in both directions.**
   `Flash { dry_run: true }` is logged — and logging *prunes*, so a
   dry run deletes old logs, a destructive side effect in the mode
   whose contract is to change nothing (the test pins the log's
   existence, not the pruning). `Clean`/`SdcardWrite`/`Storage`
   dry runs are not logged. Conversely `Bl31` with an `out` path
   writes a FIT file and is a streaming command, but `target` returns
   `None` for it: a mutating run with no log. The module doc's list
   (`build`, `clean`, `prepare`, `flash`, `unlock`,
   `drivers --install`) also omits `sdcard-write`, `storage` and
   `preseed`, which are logged.

6. **Log-before-app ordering can stall or reorder the event stream.**
   `LogSink::emit` writes and flushes to disk *before* forwarding to
   the app, holding the state mutex across the write: a slow folder
   (network workspace, nearly-full disk) delays every event and blocks
   the tool-output thread feeding it, so the log can throttle the run
   it observes. Progress thinning takes the lock, releases it, then
   `line` re-takes it to write, so two threads' progress decisions and
   writes can interleave out of order; the same applies to log-vs-app
   ordering across threads. There is no bound on how long a single
   write may block.

7. **Panic attribution is thread-local and can go stale.**
   `LAST_PANIC` is set by the hook on the panicking thread but read by
   `panic_text` on the catching thread, and only cleared when read.
   A panic caught and handled on the main thread leaves its text
   behind; the *next* panic whose payload reaches `panic_text` without
   the hook having run on that thread (e.g. `resume_unwind` from a
   worker, or a payload constructed manually) is logged with the
   earlier panic's message and location. Conversely a worker-thread
   panic that ends the run via the main thread logs only the payload
   text, losing the location the hook captured. The hook is also
   installed only after the header is written, and only when a log
   was created, so its presence depends on the command.

8. **Name/detail edges can make the log uncreatable or unprunable.**
   `detail` (device/profile/job name) is sanitised per character but
   never truncated: a long job-folder name pushes the file name past
   filesystem limits and `create` fails outright (warning only, no
   fallback name), so exactly the oddly-named job gets no log. A
   pre-1970 or far-future clock yields a stamp `is_run_log` rejects
   (year wider than 4 digits) or that sorts as oldest/newest forever,
   so those logs are never pruned or are pruned first regardless of
   age. Same-second ordering in prune is by name length, so a
   longer-named older log outranks a shorter-named newer one from the
   same second. `create` also gives up after 999 same-second names,
   and prune runs only after creation, so a folder already holding
   thousands of logs is not thinned before the collision loop.

9. **`user_log_dir` trusts relative environment paths except on
   Linux.** `XDG_STATE_HOME` is filtered to absolute, but
   `LOCALAPPDATA` (Windows) and `HOME` (macOS/Linux fallback) are
   used as-is: a relative value makes the log folder cwd-dependent —
   logs land wherever the engine was launched from, and prune then
   deletes pattern-matching files there. `target`'s `existing` check
   and `job_logs`' `jobs`-folder test are lexical/`is_dir` only, so a
   symlinked job or workspace silently relocates the log (see 1).

### Low-medium

10. **Header/line injection is only partly contained.** Continuation
    lines are indented, but the header's `Command:` line quotes argv
    only for whitespace/quotes: an argument containing a newline stays
    a literal newline inside the quotes, forging header lines, and
    backslashes are not escaped, so the recorded command is not
    reliably re-parseable. Tool output is written raw, including ANSI
    escapes and carriage returns, so viewing a log in a terminal can
    be spoofed by tool output. `quote` also lossy-converts non-UTF-8
    args without marking it.

11. **Thinner can be defeated by its own inputs.** A label that
    changes per event (embedded counts/paths) keeps every progress
    event; once `done >= total`, *every* subsequent progress event is
    kept, so a tool repeating its final progress floods the log the
    thinner exists to bound. `done > total` prints >100% without
    remark. The 5 s interval is from the last *kept* event, which the
    test pins, but there is no per-run progress cap.

12. **Durability is flush, not sync.** Each line is `write_all` +
    `flush` (a no-op for `File`), with no `sync_data`: the log
    survives the process being killed, as documented, but not power
    loss or an OS crash — the tail, including the failure being
    investigated, can be missing after exactly the kind of interruption
    (machine dies mid-flash) the log is for. The doc's "written line
    by line, so a run that failed or was killed can still be looked
    into" overstates this by one failure mode.

## Cleared

- `civil_from_days`/`utc_stamps`: correct, and the test walks 400
  years day by day.
- `create_new` collision handling: same-second runs get `-2`, `-3`, …
  without clobbering; detail sanitisation prevents path escape via
  `../` in a device/job name (pinned by test).
- A log that can't be created never fails the run (pinned), and a
  failed write warns exactly once then stops (pinned via `/dev/full`).
- Poison-tolerant state lock: a panic while writing doesn't wedge
  later lines or the panic footer.
- Prune leaves non-run-log names alone and never removes `current`
  (pinned, including the clock-skewed-current case).
- Progress thinning basics (label change, 5 s, completion) are pinned
  with exact counts.

## Gaps / evidence limits

- Static review only: no cargo/rustc on this VM, so the suite was not
  built or run here; behaviour claims are by construction from the
  named code paths. CI wiring for the engine tests was not re-verified
  in this pass.
- Windows behaviour (TerminateProcess, ACLs, `LOCALAPPDATA`, remove of
  an open log) and macOS paths are read, not observed.
- Whether any current tool actually prints secrets or unbounded output
  into log events was checked only at the `tools.rs` forwarding seam,
  not per tool.
