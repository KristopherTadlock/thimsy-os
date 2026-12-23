# Adversarial review: `installer/engine/crates/thimsy-engine/src/tools.rs`

Queue base `373eaef6` (740 lines). Byte-identical at current `linux-next`
`b7f38abd` and on PR #164 (`remove/drastic-runner`, `af0ddc04`), so every
finding stands at tip and survives #164. Review only; no fixes.

Evidence: full read plus the production callers in `flash.rs` (the
`spd_dump` invocation, its approve/on-line callbacks, and fastboot unlock)
and `drivers.rs` (`locate_dir`), `tests/tools.rs`, the Cargo feature
wiring, and `installer/tests/e2e.sh`. The existing tools tests pass locally
at base (19 tests matching `tools`, with `test-hooks`, on Linux), and four
probe tests added only to a scratch copy verified the prompt-count and
descendant-pipe findings below. No Windows or macOS run; those paths are
read against the Win32/POSIX contracts.

Deduped against the installer reviews already on PR #160: `flash.rs`
finding 7 (prompts are not bound to a specific write/erase operation),
finding 2 (flash/unlock is not bound to a specific device), and the
verified-file swap window are cited, not re-raised. `drivers.rs` already
covers the elevated driver package being hashed against itself. What
follows is the tool-location, prompt-protocol, and process-supervision
layer itself.

Verdict: the shape is right — fixed argument templates, flashing tools
never from `PATH`, answers withheld until a prompt, output drained on
both streams, and real care around killing the child with the engine.
The weaknesses are identity and completion: a prompt is any occurrence
of a short substring, success counts answers the engine attempted rather
than answers the tool received, and the run waits for pipes to close
rather than for the child to exit.

## Medium-high

1. **The prompt protocol can report success for confirmations that never
   happened.** `pump` counts every occurrence of `answer_prompt`
   anywhere in stdout (`:427-444`), and production's prompt is just
   `Answer "yes"` (`flash.rs:81`). Prompt text in an ordinary log line
   therefore consumes an answer before the tool asks: a probe that
   echoed the prompt text, then asked for real, got its only `yes`
   early, hit EOF at the real question, printed "not-confirmed", exited
   0 — and `run_exe` returned `Ok`, because `answered` had reached the
   planned count. The same count is incremented before the write is
   attempted (`:643-648`), so a failed `writeln!`/flush still counts as
   answered; a probe whose stdin was already closed also returned
   `Ok`. Finally, prompts beyond the planned answers only close stdin
   (`:633-637`); if the tool ignores EOF and exits 0, that extra,
   unconfirmed operation is not an error — the final check only rejects
   `answered < stdin.len()` (`:679-691`), never prompts seen greater
   than answers planned. For `spd_dump`, where the count of `yes`
   answers is the safety interlock between device checks and writes,
   success needs to mean: exactly the planned prompts, at the tail of
   output where a question is actually being asked, each answer
   successfully written. Today it means the substring occurred enough
   times.

2. **Completion waits for pipe EOF, not for the child, so a descendant
   can hang the run forever — with a stale PID armed.** The main loop
   ends only when the channel disconnects (`:549-557`), which needs
   both pump threads to see EOF. Nothing polls `child.try_wait()` on
   the normal path (only after the engine itself killed the child,
   `:580`). A tool that exits while a grandchild inherits stdout/stderr
   leaves the engine in `recv_timeout` indefinitely: a probe whose
   parent exited immediately but whose background child held the pipe
   for 3 s took the full 3 s, and a silent descendant holding the pipe
   forever hangs forever. There is no overall or inactivity deadline
   in `run`/`run_answering` (the ticking variant that could impose one
   has no production caller), so a hung `spd_dump` after connect, or a
   hung fastboot unlock, also waits forever. Worse, `CHILD_PID` is
   cleared only after the loop and joins (`:653-661`), so during that
   hang the signal handler still holds the exited child's PID; if the
   OS reuses it, SIGTERM/SIGINT/SIGHUP kills an unrelated process
   (`:324-339`). The killed path already knows descendants can hold
   pipes (`:581-598`); the normal path needs the same treatment: poll
   the child, drain briefly after exit, clear the PID at reap.

3. **A refused answer does not stop the tool.** When `approve` fails,
   stdin is closed and the error is stored, but the child is not killed
   (`:638-642`), unlike a fatal output line or tick (`:570-574`,
   `:604-610`). The comment assumes the tool "gives up without doing
   the operation" (`:132-135`), which is a property of the current
   `spd_dump`, not of this layer: a tool that treats EOF as proceed, or
   simply hangs, keeps running — potentially writing — while the
   engine waits for output that may never come, ignoring every later
   prompt (`:615-618`). This is the wrong-device/wrong-base refusal
   path, the one place the engine has decided the operation must not
   happen; it should kill like the other stop paths, or at minimum
   bound the wait. The same applies when answers run out (finding 1):
   EOF is a request, not a stop.

4. **Tool identity is a name in a searched folder; nothing verifies the
   binary the safety story depends on.** `locate` returns the first
   regular file with the right name (`:29-36`): no hash, signature,
   version, or even executable-bit check, and symlinks are followed.
   The header says flashing tools never come from `PATH` because "the
   engine relies on how its own `spd_dump` asks before every write"
   (`:14-17`), but any same-named file in `tools/`, `../tools/`, or
   the engine's own folder (`:72-77`) is trusted to ask — and it runs
   in the flash folder, able to fabricate the partition list and
   backups that `approve(0)` checks before the first `yes`. A
   non-executable regular file also shadows a valid copy later in the
   search order, turning a recoverable layout into a spawn failure.
   `fastboot` is weaker still: `PATH` entries are used as given
   (`:79-83`), and empty or relative entries (including `.`) resolve
   against the engine's working directory — for unlock, `cwd` is `.`
   (`flash.rs:1775`) — so a `fastboot` planted in the folder the
   installer was launched from can be the one that runs. The name
   itself is unsanitised (`locate("../x")` walks out of the search
   folders); production callers pass constants, so that part is
   latent, but the public API invites it.

## Medium

- **Cross-stream ordering before an answer is a 50 ms quiet heuristic,
  not synchronisation.** On a prompt, the handler drains whatever
  arrives within 50 ms windows and answers once the tool is quiet
  (`:619-632`). A fatal stderr line printed before the prompt but
  delivered later than that — pipe scheduling under load is enough —
  is handled after the answer is written, so `approve` and the write
  can proceed before `on_line` gets to veto. Conversely, a tool (or
  descendant) emitting a line every <50 ms starves the prompt handler
  indefinitely, accumulating an unbounded queue. The design needs the
  tool's own sequencing (e.g. prompt only after flushing both streams,
  with a marker) rather than a timing guess.

- **Output handling is unbounded.** The channel is unbounded, the
  prompt-drain queue is unbounded, every stderr line is retained in
  `err_lines` for the whole run (`:538`, `:611-613`), and every line
  is forwarded to the reporter. A buggy or hostile tool flooding
  output grows memory and the run log without limit; the only cap is
  the 64 KiB partial-line buffer, and even that can split a prompt
  across the flush boundary so it is never recognised (`:436-444`),
  or deliver one logical line to `on_line` as several fragments.
  Keeping only the last few stderr lines (all the error path uses,
  `:665-671`) and bounding the channel would close most of this.

- **Process-tree lifetime differs by platform, and each platform has a
  hole.** Only the direct child is ever killed (`child.kill()`).
  Windows puts it in a kill-on-close job, but if job creation or
  assignment fails the run proceeds with a warning (`:288-296`) — and
  the warning's "until it next asks for a confirmation" is wrong for
  fastboot and after the last answer. Windows `resume` also succeeds
  if any one thread resumed (`:256-275`), even if the main thread
  could not be opened. Linux uses `PR_SET_PDEATHSIG`, which fires on
  death of the parent *thread*, so a worker thread exiting mid-flash
  kills the tool while the engine lives. macOS has neither mechanism:
  SIGKILLing the engine orphans the tool, and `watch_parent` cannot
  help if the engine was already reparented before it started
  (`first <= 1` returns, `:375-378`). The global `CHILD_PID` also
  assumes one tool at a time; concurrent runs overwrite each other,
  and there is a spawn-to-`set_child_pid` window (`:507-511`) where a
  stop signal sees 0 or a previous run's PID.

- **Parent-gone semantics are keyed to answers, which misfits both
  callers.** The app going away kills the tool only while
  `answered == 0` (`:558-562`). For fastboot unlock there are no
  answers, so the app closing mid-unlock kills fastboot — arguably
  the dangerous direction. For `spd_dump`, after the first `yes` the
  engine deliberately continues through every remaining write, erase,
  and reset with nobody watching; that is a stated choice (`:139-141`),
  but it means the per-operation confirmations after the first are
  confirmations by a process whose user has left, and `approve(n>0)`
  currently checks nothing. If that is the intent, the report/log
  should say the run finished unattended.

- **Invocation data is not validated or safely displayed.** Stdin
  entries containing newlines write extra answers the count never
  sees; an empty `answer_prompt` silently disables answering;
  `display()` quotes only arguments containing spaces (`:105-117`), so
  quotes, newlines, and control characters in partition names or paths
  produce a log/dry-run command line that does not represent what ran
  and can forge log lines. The child also inherits the engine's full
  environment (`:493-499` only adds test vars), and on Windows the
  tool's DLL search can reach the working directory — the flash
  folder, whose contents come from the firmware package.

- **Test coverage pins the happy protocol, not the failure shapes.**
  `tests/tools.rs` is good on prompt split/newline, non-UTF8 drain,
  fatal-line kill, tick, and parent-gone before/after — but almost
  everything is `#[cfg(unix)]`, so the Windows suspended/job/resume
  code and macOS paths have no direct tests. Nothing covers extra
  prompts, failed answer writes, prompt text in logs, descendants
  holding pipes, approve-refusal hangs, search-order shadowing,
  relative/empty `PATH` entries, or output flooding. The four probes
  for finding 1 and 2 were each a few lines; they belong in the suite.

## Checked and cleared

- Flashing tools and the driver folder never come from `PATH` or
  `THIMSY_TOOLS_DIR`; the driver exclusion holds even in test-hook
  builds, and both are pinned by tests (`:14-22`, `:63-85`).
- Answers are genuinely withheld until a prompt-shaped output arrives,
  stdin closes when answers run out, and a tool that never asks fails
  even on exit 0 (`:524-526`, `:633-648`, `:679-691`) — the count
  semantics in finding 1 are the gap, not the mechanism.
- Both streams are drained lossily to EOF, so non-UTF8 output cannot
  block or SIGPIPE the tool; a killed tool's last partial line is
  still logged with a bounded drain (`:410-449`, `:580-599`).
- Fatal `on_line`/tick errors kill the child and return the original
  error; the Linux parent-death race between fork and `prctl` is
  handled (`:186-196`), and Windows creates the child suspended so it
  joins the job before running (`:500-510`, `:282-303`).
- Signal handlers preserve an inherited ignore disposition and use
  only async-signal-safe calls in the handler (`:324-364`).

## Refactors, in leverage order

1. Make the prompt protocol exact: match the full prompt at the output
   tail, count prompts seen vs answers delivered, fail on extra
   prompts and on any answer write error, and validate `Invocation`
   (non-empty prompt, single-line stdin entries) at construction.
2. Supervise the child, not the pipes: poll exit in the main loop,
   drain with a deadline after exit, clear `CHILD_PID` at reap, kill
   the process tree on every stop path including approve refusal, and
   give `run` a deadline the caller sets.
3. Give tools identity: a typed tool enum instead of names, a bundled
   manifest with hashes verified before spawn, executable checks that
   skip (not shadow) bad candidates, and absolute, non-relative `PATH`
   resolution for fastboot — or bundle fastboot too.
4. Bound output: bounded channel, ring buffer for stderr tail, capped
   reporter forwarding, and prompt recognition that survives the
   partial-line flush.
5. Extract the platform process guard (job object / pdeathsig / signal
   handler / parent watch) behind one seam with per-platform tests,
   instead of cfg branches interleaved with the shared loop.

## Gaps

No Windows or macOS execution; job-object, resume, and orphan behaviour
are from the Win32/POSIX contracts and the code. No real `spd_dump` or
device run, so prompt timing and EOF behaviour of the shipped tool are
taken from `flash.rs` comments and the fake tool in `installer/tests`.
The existing test run was Linux-only with `test-hooks`; release-feature
behaviour is read from the cfg wiring, not executed.
