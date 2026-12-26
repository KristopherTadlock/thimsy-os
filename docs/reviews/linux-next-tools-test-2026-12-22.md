# Adversarial review: `installer/engine/crates/thimsy-engine/src/tests/tools.rs`

Queue base `373eaef6` (575 lines, 18 tests; 13 `#[cfg(unix)]`, 5
portable). The test and its subject `tools.rs` are byte-identical at
linux-next tip `3f3bc53d` (`util.rs` gained 42 lines elsewhere); all
findings stand at tip. Review only; no fixes.

Evidence: full read of the test, `tools.rs`, the `util.rs` hash/base64
helpers it also covers, the production callers (`flash.rs`
`run_answering`/`run`, `drivers.rs` `locate_dir`), and
`.github/workflows/installer.yml` (engine tests on Ubuntu, Windows and
macOS, with and without `test-hooks`). Ran from a base extract
(`installer/engine` + `installer/catalog`): **18/18 passed** both with
and without `--features test-hooks`. A combined run of 18 disjoint
subject mutations also passed **18/18**: `adb` added to `FROM_PATH`;
`locate` `is_file`→`exists`; `locate_dir` `is_dir`→`exists`; the
engine-folder entry dropped from `search_dirs`; `display` no longer
quoting arguments containing a quote; `MAX_PENDING` 64 KiB→1 KiB;
prompt `count` capped at 1; the prompt also recognised on stderr;
up-front stdin truncated to the first line; the empty-stdin
prompt-mode close removed; parent-gone kill restricted to prompt
mode; tick cadence 200 ms→1000 ms; the 50 ms cross-stream drain
before answering removed; reporter forwarding only stderr lines;
failure message taking the first stderr line instead of the last;
the never-asked check weakened to `answered == 0`; hash progress
reported as `(0, 0)`; base64 `+`/`/` swapped in the alphabet.

Deduped against the `tools.rs` subject review already on PR #160: its
findings (prompt substring counting, pipe-EOF completion, refused
answer not killing, tool identity by name, 50 ms ordering heuristic,
unbounded output, per-platform process-tree holes, parent-gone keyed
to answers, unvalidated `Invocation`) are cited where this suite
fails to pin them, not re-raised as subject defects.

## Verdict

The centre is genuinely strong: real child processes, answers provably
withheld until asked (the fixture checks for an early write), stdin
closed when answers run out or are refused, a prompt split across
writes and a prompt followed by a newline both answered, 100k lines
of non-UTF8 output drained with an exact count, a fatal line killing
the tool with its last partial line still logged, a tool that never
asks failing on exit 0 with the exact message, parent-gone before
vs after the first answer, and ticks waiting for quiet. The
weaknesses are identity and dialect: where tools are found is asserted
only as set membership, the prompt protocol is presented in one
well-behaved shape per surface, every process test is Unix-only, and
several guards the subject code carries (cross-stream drain,
stdout-only prompts, multi-prompt writes) can be deleted or inverted
green.

## Medium-high

### 1. Tool location — the safety story — is asserted only as membership

`flashing_tools_never_come_from_path` and the `THIMSY_TOOLS_DIR` test
check `search_dirs(...).contains(...)`, never order, and `locate`
itself is called once, for a missing tool, asserting only the error
code. Mutation-verified green together: dropping the engine-folder
entry from `search_dirs` entirely, `locate` accepting any existing
path (`exists` for `is_file`, so a directory named `spd_dump`
shadows the real one), `locate_dir` likewise, and adding `adb` to
`FROM_PATH`. Never presented at all: precedence (test-hooks folder
first, `tools/` before `../tools/` before the engine folder, PATH
last), first-match shadowing by a non-executable or symlinked
candidate, the `.exe` suffix on Windows, `locate_dir` in any shape
(it has no test anywhere in the suite, though `drivers.rs` installs
an admin driver package from it), and the missing-tool message/hint.
The subject review filed identity-by-name as a defect; this suite
does not even pin the name-resolution contract that exists.

### 2. The prompt protocol's guards are deletable green; its failure shapes are absent

Four mutations in the combined run each remove a distinct guard:
recognising the prompt on stderr too (only stdout is ever presented
asking), capping prompt `count` at 1 (two prompts in one write are
never presented), removing the 50 ms drain that lets a fatal stderr
line printed before the prompt veto the answer (no fixture races a
fatal line against a prompt — `breaks` prints it, then sleeps 30 s),
and weakening the never-asked check to `answered == 0` (asking for
1 of 2 confirmations then exiting 0 is never presented; only 0 of 2
is). Removing the empty-stdin close in prompt mode is also green: a
tool that asks when no answers were planned is never presented.
Beyond mutations, the subject review's probe-verified failure shapes
remain unpresented here, so fixing or regressing them is invisible:
prompt text in an ordinary log line consuming an answer, an extra
prompt after the planned answers with the tool ignoring EOF and
exiting 0, a failed answer write counting as answered, an
approve-refusal where the tool ignores EOF and hangs, a descendant
holding the pipes after the tool exits, and a prompt split by the
64 KiB partial-line flush (`MAX_PENDING` 64 KiB→1 KiB is green, so
long-line fragmentation into `on_line` is unpinned in both
directions).

### 3. Every process test is Unix-only; the Windows supervision code has no tests anywhere

13 of 18 tests are `#[cfg(unix)]` with `sh`/`bash` fixtures. CI does
run the engine tests on Windows, but only the 5 portable tests
execute there — none of them spawns a process. So the Windows-only
subject code (suspended creation, kill-on-close job assignment and
its warning path, thread resume, `CREATE_NO_WINDOW`) and the
platform guards generally (`install_signal_handlers`, `watch_parent`,
Linux `PR_SET_PDEATHSIG`, `CHILD_PID` set/clear) are presented by no
test on any platform; the subject review noted this, and it is still
the state at tip. The one platform where the installer most needs
the kill-with-engine guarantee is the one where a regression in it
cannot turn CI red.

### 4. Parent-gone, tick and up-front stdin are each presented in one dialect

Parent-gone is presented only in prompt mode with answers planned.
The fastboot shape — no prompt, stdin empty, so `answered == 0` for
the whole run and parent-gone kills mid-unlock; or stdin non-empty,
written up front, so it never kills — is unpresented, and restricting
the kill to prompt mode is mutation-green. Tick cadence is unpinned
(200 ms→1000 ms green; the assertions are `ticks == 3` and elapsed
< 10 s), and tick interaction with prompts/answers is unpresented.
Up-front stdin is presented one line at a time: truncating it to the
first line is green, so multi-line order and a tool that exits
without reading (broken pipe) are unpinned. Also unpresented:
spawn failure (nonexistent exe) error shape, argument fidelity
(empty/space-bearing args actually reaching the child — only
`display` sees a space), cwd/env inheritance, an empty
`answer_prompt`, and a stdin answer containing a newline.

## Medium

- **Output, reporter and error dialect.** Forwarding only stderr
  lines to the reporter is green (the sink assertion checks one
  stderr `Log` event; the `Running …` line and stdout forwarding are
  unasserted), line order across streams is sorted away or
  contains-checked, whether the prompt text itself is delivered to
  `on_line` is unasserted, and the failure message taking the first
  stderr line instead of the last non-empty one is green
  (stdout-only failure and death-by-signal status shapes are
  unpresented). CRLF trimming is unpresented.
- **The tests leak process state.** `tools_dir_variable_...` calls
  `std::env::set_var("THIMSY_TOOLS_DIR", ...)` and never unsets it —
  process-wide, in a parallel test binary (edition 2021, so no
  compiler warning), where every later `locate`/`search_dirs` in
  other modules silently gains the extra folder in test-hooks
  builds. `runs_a_tool_...` sets the thread-local `TOOLS_DIR` and
  never resets it (the `build.rs`/`samples.rs` tests do reset
  theirs), so a later test scheduled on the same harness thread
  inherits a deleted tempdir as its tools folder. An empty or
  relative `THIMSY_TOOLS_DIR` value is unpresented.
- **Hash/base64 coverage parked here is sampled.** Progress reported
  as `(0, 0)` and a base64 alphabet with `+`/`/` swapped are both
  green: progress values are never asserted, and the three base64
  cases (`a`, `ab`, `abc`) never produce `+` or `/` (empty input
  also unpresented). The range cases are good (crossing the 8 MiB
  chunk, overlap, past-end refusal) but zero-length ranges, a range
  ending exactly at EOF, offset+length overflow, and an empty file
  are unpresented; whole/range hashes are checked against
  `sha256_hex`, never against a known-answer vector.
- **`display` is one case.** Quoting only spaces is pinned; an
  argument containing a quote (mutation-green above), tab, newline,
  empty string, or a tool name with a space are unpresented — the
  subject review filed the display contract itself; the suite pins
  neither the current behaviour nor a safer one.

## Checked and cleared

- Flashing tools and the driver folder never come from PATH, and the
  driver never from `THIMSY_TOOLS_DIR`, in both feature builds; the
  env-var test asserts the `cfg!(feature = "test-hooks")` branch
  either way, and CI runs both.
- Answers are withheld until asked (early-write detection in the
  fixture), approve indices are exact (`[0, 1]`), refusal returns the
  caller's error code with nothing answered, and stdin closes on
  run-out so the third question fails unconfirmed.
- Prompt split across writes (0.3 s gap) and prompt-plus-newline in
  one write are both answered; non-UTF8 output is drained lossily
  with exact line count and replacement characters, both streams.
- A fatal line kills the tool (elapsed asserted against a 30 s
  sleep), the killed tool's last newline-less line is still logged,
  a never-asking tool fails on exit 0 with the exact
  "without asking to confirm 2 of its 2 operations" message, and
  ticks never fire between queued lines.
- Hash ranges crossing the read chunk and overlapping ranges match
  independent slice hashes; a past-end range is refused.

## Tests worth adding, in leverage order

1. Location contract: precedence order of `search_dirs`, `locate`
   first-match/shadowing/exe-suffix, `locate_dir` present/absent,
   missing-tool message and hint.
2. Prompt failure shapes from the subject review (log-line prompt,
   extra prompt exiting 0, failed answer write, refusal-ignoring
   tool, descendant holding pipes, 64 KiB-split prompt), plus
   stderr-prompt, two-prompts-one-write, fatal-line-races-prompt,
   partial asks (1 of 2), and empty-stdin prompt mode.
3. A Windows process test (spawn, prompt answer, kill-with-engine
   job) so the Windows CI leg exercises supervision at all; signal
   handler / `watch_parent` / pdeathsig cases on Unix.
4. Parent-gone in the fastboot shape, tick cadence bounds, multi-line
   up-front stdin and broken pipe, spawn failure, arg/cwd/env
   fidelity.
5. Reporter contents (Running line, stdout forwarding), error
   last-line selection, CRLF, long-line fragmentation; unset
   `THIMSY_TOOLS_DIR` and reset `TOOLS_DIR` in the tests that set
   them; base64 `+`/`/`/empty and hash progress/known-answer cases.

## Gaps

Run on Linux only here; Windows/macOS behaviour is from the cfg
wiring and CI matrix, not execution. Mutation evidence is one
combined run of 18 disjoint mutations, not each isolated. No real
`spd_dump`/fastboot run; prompt dialect is the fixture's model of
`flash.rs`'s `SPD_PROMPT`. Timing assertions (1 s early-read window,
0.3 s split, elapsed bounds) were not stress-run under load.
