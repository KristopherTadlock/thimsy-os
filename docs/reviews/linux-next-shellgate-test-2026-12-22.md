# Adversarial review: `nano/platform/linux/tests/shellgate_test.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (797 lines, 28 tests). Test and subject
(`ShellGate.cpp`) are byte-identical at current linux-next `b7f38abd` and on
PR #164 (`af0ddc04`), so every finding below stands at tip and survives #164.

Deduped against the `ShellGate.cpp` review (route `&&`/`||` semantics,
ignored redirections, malformed shell routed, route arity, verbatim refusal
logging, registry lock failure modes, synthetic popen lifecycle — cited
below as unpinned, not re-raised) and the Launcher review. What follows is
this suite's own false confidence.

Evidence: full read of the test, `ShellGate.cpp`/`.h`, `linker-wraps.txt`,
`platform.mk`, `tests/run.sh`, the host-tests workflow and
`test_shell_sites.py`. Standalone ASan+UBSan build of the base closure
(test + `ShellGate.cpp` + compat `log.cpp`, with a property stub in place of
libthimsy's ConfigStore, `--wrap` flags as on device): **28/28 passed**.
Seventeen subject mutations: the two controls went red, **the other fifteen
stayed green**. Probes for unpresented shapes are marked as such. No device
run; the full `platform.mk` build was not run.

## Verdict

Where it looks, it is exact: the allow-list site list, shape strings,
refused/routed shape order, refusal counts, child counting and parent
logging, the full 128-slot table, the dead lock holder, and an audited
command list decided as reviewed. It runs in CI (`tests/run.sh cxx` →
`platform.mk` check, in the host-tests workflow), with the real `--wrap`
link, so its own `system()`/`popen()`/`exec*()` calls go through the gate.
The false confidence is at the boundaries the suite samples once or never:
the audited list is hand-copied, the allow-list classes' charset and length
limits are unpinned, the recorder is presented only refusals, and none of
the subject review's findings is pinned — one of them (verbatim logging)
is actively enshrined.

## Medium-high

### 1. The audited list is hand-copied and only its shape set is pinned

`kSharedShellCommands`/`kSharedRoutes`/`kSharedExecs` (`:637-733`, 47 shell
strings, 3 routes, 6 execs) are representative strings maintained by hand,
with file:line comments. Nothing derives them from, or checks them against,
the shared code: `test_shell_sites.py` pins spawner counts/ceilings and the
allow-list entries, not command strings or shapes. So a new shared-code
shell command that is not added here stays green everywhere, and a listed
string can drift from the call it represents (arguments, spelling, even
existence — the `monkey -p` entry is commented `ControlCenter:1121`, but at
base `monkey` appears only in `nano/platform/firmware/Apps.cpp`, the Apps
seam and tests). Within the list, only the *set* of shapes is asserted
(`:735-797`): deleting any entry whose shape another entry also produces
stays green, and no count is pinned. The list is the only place these
decisions are recorded, and it can silently stop describing the tree.

### 2. Allow-list class boundaries are unpinned

A Pass hands the caller's original string to `sh`, so `{zone}`/`{digits}`
charset and length limits are the security boundary. The suite samples
expansion (`$`, backtick, `*`, `{}`) but never a boundary: probe-verified
refusals `TZ=UTC date -d @ +%z`, `@-1`, `TZ=~/x …` and a 20-digit epoch are
all unpresented, as are the 48/49-char zone and 19/20-digit edges.
Mutations that stayed green: zone length 48→4800, digits length 19→99,
removing the `..` check (dead anyway — `.` is outside the charset),
admitting `~`/`?` into zones, admitting `-` into digits. A widening of
either class — the one change that turns the single allow entry into shell
injection — fails nothing here.

### 3. The recorder is presented only refusals

`RecorderRunsNothing` (`:432-449`) gives the recorder a refused `system()`
and a refused `popen()`. Probe: the recorder also intercepts Pass (the
allow-listed `date` does not run, status is the recorder's) and Route
(`setprop` is not set) — and a mutation making `__wrap_system` consult the
recorder only on Refuse stayed green. The exec recorder
(`recordExec`: joined argv, `_exit` with the status) is never presented at
all, `Request::kind`/`decision` are never asserted, and `seen[1]` is never
checked. The header's promise — when set, `system()`, `popen()` and
`exec*()` run nothing — is pinned for two of three entry points and one of
three verdicts; other suites rely on this mode to prove nothing ran.

### 4. None of the subject review's findings is pinned; one is enshrined

Probe-verified current behaviours with no test presenting them:
`setprop fail.key 1 && reboot` reboots and returns 0; `popen("getprop x
>/dev/null")` returns the value; `&& reboot` and `setprop a "unterminated`
route and execute; `setprop onlykey` and `reboot --help` route;
`popen("am start x", "x")` returns a readable stream with status 127;
`setprop x $HOME` sets the literal. Fixing any of these would fail
nothing; regressing them further would also fail nothing. Worse, the
verbatim-command log line is asserted as correct (`log.count("sync:
sync")`, `"am start: am start x"`, `:554`, `:573`), so the credential-leak
fix the subject review recommends must first break this suite — the test
pins the leak's shape.

### 5. Wrapper/lexer naming branches are deletable green

Shape naming is the audit output, and whole branches of it can be removed
without a failure. Mutations that stayed green: `busybox` dropped from the
wrapper list, `env -u` unhandled, `timeout -f`/`-p` unhandled, comment
lexing removed, newline treated as complex, `sh -c` recursion depth 4→1,
digits banned from subcommands. Unpresented shapes (probe-verified):
`command am start x`, `env -i …`, `timeout abc am start x` (non-numeric
duration still names `am start`), `bash -c 'am start x'`, nested
`sh -c 'sh -c "am start x"'` naming `sh -c: sh -c: am start`, `# comment`
as `(empty)`, route lists separated by a real newline. Refusal itself does
not depend on this walk (`commandIndex` names only; Pass/Route key off
`w[0]`), so the consequence is audit fidelity — a misnamed shape is a wrong
audit record, and the once-per-shape log then suppresses the right one.

### 6. Route spelling, arity and set order are unpinned

Removing `/system/xbin/` from `routeTool` stayed green (only
`/system/bin/` spellings are presented). Probe: `/system/bin/foo/setprop a
1` routes — the prefix check plus `baseName` accepts any subdirectory,
contradicting the subject review's "exact" cleared note; no test presents
it either way. Arity is sampled, not pinned: `reboot recovery`,
`svc power reboot reason extra`, extra `setprop`/`getprop` words are
unpresented. The fixture records every set in `sets` (`:54`, `:66`) and
never asserts it, so set count, order and duplicates are unpinned — only
final property values are checked. Multi-route status order is likewise
unpresented (probe: `setprop fail.key 1; setprop ok 2` returns 0, reversed
returns 1; the last-status rule has no test).

## Medium

- **Redirection list exact in neither direction.** Only `2>/dev/null`,
  `2>&1`, `>/dev/null` and writing redirections are presented. Probe:
  `1>>/dev/null`, `2>&2` and `< /dev/null` are refused; `&>/dev/null`,
  `>>/dev/null`, `1>/dev/null` are allowed — none presented. A mutation
  letting `2>&` take any target stayed green.
- **Popen lifecycle sampled once.** Route in `"w"` mode (probe: the route
  runs, status 0), Pass in `"w"` mode, `pclose` on a real stream after a
  synthetic one, `fclose` instead of `pclose` (stale `gSynthetic` entry,
  address reuse), and `resetForTests` not clearing `gSynthetic` are all
  unpresented. `system(nullptr)` is asserted only `!= 0`.
- **Exec edges unpresented.** `classifyExec` with null argv, null `argv[0]`,
  empty path (shape unasserted), `argv[0]` differing from path, and shape
  truncation at 96 bytes. With no `kViaExec` allow entry, `runExecPlan`'s
  Pass branch is unreachable through the public API and untested;
  `platformExecve` failure is unpresented.
- **Registry failure modes beyond the dead holder.** Live-holder spin and
  give-up, holder == self, pid reuse, `mmap` fallback to the local
  registry, and allocation under the lock are unpresented (the first would
  need the 2,000,000-iteration bound made testable). The full-table test
  asserts size, count and log lines, but not which 128 shapes were kept
  beyond `tool127`'s log line.
- **Harness and environment.** `inChild` does not retry `waitpid` on
  `EINTR`, and a function that returns exits 99, conflated with a real 99.
  `LogCapture::count` is substring matching (mitigated where `lines.size()`
  is asserted exactly). `SystemRunsTheAllowListedShape` depends on the
  host's `date` and zoneinfo via inherited `PATH` and presents only
  `TZ=UTC … @0`; busybox `date` semantics on device, a zone with DST, and
  a missing zone file are unpresented. No test-count floor: deleting a
  whole `TEST_F` stays green in CI.

## Cleared

- Runs in CI with the real `--wrap` link; the suite's own calls go through
  the gate, as Nano's do.
- Exactness where it looks: allow-list site list, shape strings across
  ~90 classify cases, refused/routed order, counts, child refusals counted
  and logged once per shape by the parent, full-table behaviour, dead lock
  holder broken, carriage-return-as-word-character, quoted words not
  commands, timeout option forms, route basics including failed `setprop`
  status and `getprop` default (both mutation controls went red).
- The audited list's shape sets for shell, routes and execs are asserted
  exactly, and the one Pass is asserted in the same test.

## Refactors, in leverage order

1. Derive the audited list from the tree (or pin per-entry counts and
   verify each representative string still occurs at its call site), so a
   new or changed shared command fails here, not nowhere.
2. Pin the class boundaries as a table: charset accept/reject per
   metacharacter, 48/49 zone, 19/20 digits, empty rest.
3. Present the recorder with Pass, Route and exec; assert `kind`,
   `decision` and both commands.
4. Characterise or fix the subject findings, and stop asserting the
   verbatim log line.
5. Exhaustive wrapper/naming table (busybox, command, env forms, bash,
   nested `sh -c`, comments, newline lists); pin route spellings
   (`/system/xbin/`, subdirectory), arity, `sets` order and multi-route
   status.
6. Redirection table in both directions; popen lifecycle cases; a
   test-count floor.

## Gaps

Standalone closure build with a property stub, not the full `platform.mk`
build (compat + libthimsy) and not a device run; host `date` stood in for
busybox `date`. Mutations were subject-only; the audited list's drift was
spot-checked (`monkey`), not audited entry by entry. Tip and PR #164 were
assessed by blob identity, not rebuilt.
