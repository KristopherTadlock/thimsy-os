# linux-next adversarial review: `installer/engine/crates/thimsy-engine/src/tests/runlog.rs`

- File: `installer/engine/crates/thimsy-engine/src/tests/runlog.rs`
  (624 lines, 15 tests)
- Reviewed at queue base `373eaef6`; byte-identical at linux-next tip
  `14b93135` (checked 2026-12-23), so all findings stand at tip.
- Also read: `src/runlog.rs` (subject), `cli::Command`, the installer
  workflow (engine tests run on Linux/Windows/macOS, plain and
  `--features test-hooks`).
- Deduped against the `runlog.rs` subject review (PR #160, commit
  `155bbe69b`): its twelve findings are cited where this suite leaves
  them unpinned, not re-filed. This pass is about what the tests
  present and pin.
- Review only — no fixes, no merges.

## Verdict

A strong suite where it looks: a 400-year day-by-day civil-date walk
with anchors, exact folder/detail outcomes per command shape it
presents, prune ordering including same-second suffixes and the
current-log protection, exact thinning counts, a real panic ending a
real log, `/dev/full` warn-once, and an end-to-end build + flash
dry-run log with header, result and footer. It is CI-wired on all
three desktop OSes. The weaknesses are coverage shape: three of the
nine logged command arms are never presented, several production
constants and `start` side effects are asserted only through
hand-copied literals or not at all, and the signal/panic machinery is
tested at its formatter, not its registration. Mutation claims below
are by construction (no cargo on this VM; the suite was not run here).

## Findings

### Medium

1. **`where_each_command_logs` presents six of the nine logged arms.**
   `SdcardWrite` (and its dry run), `Storage` (and its dry run) and
   `Preseed` never appear, so deleting any of those `target` arms —
   a card write or storage preparation silently losing its log —
   stays green. `Bl31` (unlogged, subject review finding 5) and
   `Detect { watch: true }` are likewise unpresented. The structural
   half: `target` matches with a wildcard `_ => return None`, so a
   future `Command` variant defaults to unlogged and nothing in this
   suite (a hand-maintained list, despite the test's name) forces a
   decision for it.

2. **`KEEP` and prune-on-start are unpinned.** `old_logs_are_pruned`
   calls `prune(dir, 30, …)` with a literal, so changing the
   production `KEEP: usize = 30` to 5 or 300 changes what every run
   deletes with the suite green. And no `cli::run` test seeds old
   logs, so deleting the `prune(...)` call in `start` entirely —
   logs growing without bound — also stays green; the flash dry-run
   test pins that a log is written, not subject finding 5's
   destructive prune side effect of that dry run.

3. **`start`'s failure branches are half presented.** The
   can't-create warning is pinned (`logs` is a file), but the
   `t.dir == None` branch ("there is no folder for logs") is never
   presented — `clean_in_a_missing_workspace_makes_no_folder` sets
   `USER_DIR` to a real folder, and no test makes `default_user_dir`
   return `None`. The header-write failure of subject finding 2 (dead
   log still announced via `Event::LogFile`, finish/panicked silent
   no-ops) is likewise unpresented: `a_failed_write_warns_once`
   injects `/dev/full` through `from_file`, bypassing `start`,
   `header` and the announcement entirely.

4. **The stop-signal machinery is tested only at its formatter.**
   `a_stop_signal_line_needs_no_allocation` pins `line(15)`/`line(1)`
   text; `register`/`forget`/`note`, an actual signal, and deleting
   `install_signal_handlers()` from `start` are all unpresented and
   green. `log_lines_have_times_and_thinned_progress` even builds the
   exact shape of subject finding 3 — two live `RunLog`s in one
   process, the second overwriting the first's fd registration — and
   asserts only that their paths differ; neither is dropped or
   finished, so the registration clobber and drop-clears-while-open
   behaviour sit inside a passing test, unobserved.

5. **Event rendering is presented in one dialect per variant — and
   two variants not at all.** `Prompt` (title/id/body) and
   `Error` with a hint never reach a log in this suite, nor does a
   `LogFile` event; changing or dropping those formats stays green.
   Multi-line text is checked only by the flash log's generic
   every-line-prefixed-or-indented shape, so the indent width, empty
   text, and trailing-newline handling of `line` are unpinned.
   Progress: `done > total` (>100%, subject finding 11), repeated
   final progress (kept every time), and percent formatting beyond
   the single `100.0%` are unpresented; `progress_is_thinned` pins
   `done == total` only, so `>=` weakened to `==` stays green.

6. **Prune/is_run_log input shapes are narrower than the folder they
   clean.** The "other programs' files" set is four names; unpresented:
   invalid-date stamps (`20261340-999999Z-x.log`, accepted and
   deletable — subject finding 1), a directory or symlink with a
   run-log name (skipped by `is_file`, so it also never counts toward
   the 30), non-UTF-8 names (skipped by `into_string`), `keep == 0`,
   and a `current` given as a relative or differently-spelled path
   (`prune` compares paths lexically, so protection depends on the
   caller spelling it the same way). Removal failure (read-only file,
   vanished entry) is never presented; errors are ignored by design
   and unobserved.

7. **Per-user folder and file-name edges stop at the happy shapes.**
   `per_user_folders` pins relative `XDG_STATE_HOME` rejection but not
   the relative `LOCALAPPDATA`/`HOME` acceptance of subject finding 9,
   empty `LOCALAPPDATA`/`HOME` (filtered by `var`, unpinned), or an
   unknown OS string falling into the Linux branch. `file_names` pins
   `../a b` sanitisation but not empty detail (`Some("")` yields a
   trailing `-`), non-ASCII detail (each char becomes `_`), a detail
   long enough to make creation fail (subject finding 8), or that
   `command` is interpolated unsanitised.

### Low-medium

8. **Header assertions are substrings, not values.** The flash log
   check accepts `Started:   20` (any year this century), bare
   `Catalog:   ` / `Host:      ` / `Command:   ` labels with any
   value, and never checks `Engine:`/`Language:` at all — so a wrong
   catalog description, host, language or argv quoting (subject
   finding 10's newline-in-argv) stays green. The build log is
   checked only for a `"type":"result"` substring: no header, no
   `Finished:` footer, no `ok:true` binding to that result. Event
   order inside the log (stage → … → error → output → finished) is
   nowhere asserted as a sequence.

9. **Panic attribution is presented once, on the happy thread.**
   `a_panic_ends_the_log` panics on the catching thread with the hook
   freshly installed by that same run. A worker-thread panic, a
   previously caught panic leaving stale `LAST_PANIC` text, and a
   non-string payload ("unknown panic") — subject finding 7 — are
   unpresented. The hook itself is process-global and installed
   `Once`, so this test's result also depends on no earlier test in
   the process having installed a different hook state; nothing pins
   that isolation.

10. **Small unpinned constants and shapes.** `utc_stamps` is checked
    at one instant (no midnight, leap-day or year boundary; the
    civil walk covers dates, not the time-of-day split).
    `a_stop_signal_line…` never presents signal 0, a negative signal
    (`unsigned_abs` prints it positive) or a two-digit-plus signal.
    `clean_in_a_missing_workspace_makes_no_folder` restores `USER_DIR`
    by hand after `run`, not panic-safely — a panic or failed assert
    inside leaves the override set for that test thread (contained by
    the harness's thread-per-test, but the pattern is one reuse away
    from cross-test pollution). No test-count floor: deleting any
    single test above stays green, as in most of the queue.

## Cleared

- Civil dates: anchors plus a full 400-year successor walk; a shifted
  or leap-wrong implementation goes red.
- Folder selection for the presented commands is exact (workspace vs
  per-user vs in-job, relative job made absolute, missing workspace
  makes no folder — asserted on the filesystem, not just the return).
- Prune ordering, same-second suffix order (`-9` before `-10`),
  current-log protection even when it sorts first, missing folder is
  not an error, non-run-log names untouched.
- Thinning: label change, 5 s boundary (4.9 s dropped, 5.0 s kept),
  completion, label return — exact keep/drop sequence.
- A log that can't be made never fails the run and sends no
  `log_file`; unlogged `Catalog` sends exactly one line; a failed
  write warns exactly once while both info events still reach the app.
- The panic footer is asserted as the log's last two lines with
  message and source file, not by substring search.
- CI wiring is real: `cargo test --workspace --locked` (and the
  test-hooks variant) on Linux, Windows and macOS in
  `.github/workflows/installer.yml`; the `#[cfg(unix)]` /
  `#[cfg(target_os = "linux")]` tests each run on at least one matrix
  leg.

## Gaps / evidence limits

- Static review only: no cargo/rustc on this VM, so the suite was not
  built or run here and mutation claims are by construction from the
  named code paths, not executed probes.
- Windows/macOS behaviour (which tests compile out, path spelling in
  prune's `current` comparison) read from `cfg`s and the workflow,
  not observed.
- Whether the app keys on `log_file` presence, `KEEP`'s value, or
  header fields was not checked app-side; findings are about what
  this suite pins, not about current app behaviour.
