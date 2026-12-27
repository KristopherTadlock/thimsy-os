# Adversarial review: `nano/platform/linux/ShellGate.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (970 lines). The file is byte-identical
at current linux-next `b9d9665c` and on PR #164 (`af0ddc04`), so every
finding below stands at tip and survives #164.

Deduped against the main adversarial review and laptop pass (same-uid
property store, `sys.thimsy.session.request`, ShellGate shrink-only as a
phase-4 item — cited there, not re-raised), the Launcher.cpp review
(ShellGate wraps pulled into test TUs) and the NanoControlCenter review
(stale `shellgate_test.cpp` audit line comments). What follows is this
file's own behaviour.

Evidence: static review of the file, `ShellGate.h`, `linker-wraps.txt`,
`shellgate_test.cpp` (797 lines, 28 tests) and the route call sites in
shared nano code, plus a host probe: the base file compiled with stub
`cutils/properties.h` / `log/log.h`, `--wrap` link flags as on device,
recording `Routes` injected. Probe results are marked as such. No
device run.

## Verdict

The refusal side is genuinely careful: exact-shape allow-list with
shell-safe character classes, complex forms (pipes, background,
subshells, substitution) refused, wrappers named but never passed,
exec decision allocation-free, refusal registry in a shared mapping so
forked children are counted. The weaknesses are on the *route* side:
once a string is classified Route, the gate re-implements shell list
semantics itself — and gets them wrong in ways that execute commands
the shell would not, including `reboot`. The lexer has no error
channel, so malformed shell is routed rather than refused.

## Medium-high

### 1. Route lists discard `&&`/`||`: a failed `setprop` still reboots

`splitSimple` (`:445-471`) drops separator tokens; `Decision`/`Command`
have no field for the operator between commands, and `runRoutes`
(`:681-715`) runs every command unconditionally, returning the last
status. The comment at `:682-684` justifies this with "every route but
a failed setprop succeeds, so && and || are not told apart" — which is
exactly the case that matters. Probe-verified: with `setProperty`
failing for the key, `system("setprop fail.me 1 && reboot")` set both
`fail.me` and `sys.powerctl=reboot` and returned status 0. A shell
would not run the reboot, and would return the setprop failure.
Symmetrically, `getprop x || reboot` reboots even though getprop
succeeded, and `setprop ok 1 || reboot` reboots after success. Any
shared-code string of the form `<route> && <route>` /
`<route> || <route>` gets `;` semantics. No current shared call site
chains routes with `&&`/`||` (the two `setprop` sites use `;` or a
single command), so this is latent — but the header (`ShellGate.h`)
promises routes run with "only ; && || or newlines between them",
i.e. it advertises the operators it then ignores.

### 2. Route redirections are accepted, then ignored for output

`redirsHarmless` (`:475-485`) lets a route carry `>/dev/null`,
`>>/dev/null`, `2>/dev/null`, `&>/dev/null`, `2>&1`, but `runRoutes`
never looks at `sc.redirs` (they are not even copied into `Command`).
Probe-verified: `system("getprop known >/dev/null")` printed the value
to stdout, and `popen("getprop known >/dev/null", "r")` returned a
stream containing the value. On Android both produce nothing. A caller
that redirects a getprop away and reads the pipe gets data it
explicitly discarded; a caller that redirects to keep stdout clean
(the usual reason) pollutes it. `2>&1` merging is likewise fictional
for routes (there is no stderr, which is the benign direction).

### 3. Malformed shell is routed, not refused; route arguments are unvalidated

`lexShell` (`:354-431`) has no error return: unterminated quotes run to
end of string, a trailing backslash becomes a literal word character,
and `splitSimple` silently drops empty commands, so leading/trailing/
doubled separators vanish. Probe-verified, all classified Route and
executed: `&& reboot` (set `sys.powerctl=reboot`), `setprop a
"unterminated`, and by construction `reboot ;;`, `; reboot ;`. A real
shell rejects all of these with a syntax error and runs nothing.

Argument validation is similarly absent in `decideSimple`
(`:596-613`) and `runRoutes` (`:692-711`), probe-verified:

- `reboot --help` and `reboot -x` reboot: unknown options are ignored,
  only `-p` is recognised, every other non-dash word is comma-joined
  into the reason (`reboot foo bar` → `sys.powerctl=reboot,foo,bar`).
- `setprop onlykey` sets the key to `""` instead of erroring;
  `setprop a b c d` sets `a=b` and drops `c d` silently. `getprop`
  extra words are dropped the same way.
- `svc power reboot reason extra` drops `extra`.

The gate's own stated principle (header, and `:82-85` for
restorecon/chcon) is that reporting success for something that did not
happen is a lie worth refusing over; routes currently report success
for argument shapes the real tools would reject — including a
`--help` that powers the device off.

### 4. Refusals log the full command string; shapes are unsanitised

`noteRefused` (`:306-309`) logs `what`, the caller's original command
verbatim, once per shape. Refused commands are exactly the ones
carrying credentials and tokens (the allow-list comment itself lists
curl fetches; a refused `curl -H 'Authorization: Bearer …'` puts the
token in Nano's log). The shape is no safer: `shapeInto` (`:154-161`)
copies the command word raw, and route shapes embed the setprop/getprop
key raw (`:602`, `:604`), so a quoted word or key containing a newline
or terminal escapes is written to the log as-is — log forging from any
string shared code builds out of untrusted parts (a locale, a zone, a
file name). Logging the shape only, with non-printables escaped, loses
nothing the audit needs; `test_shell_sites.py` already inventories
call sites statically.

### 5. Registry lock failure modes lose shapes silently

The spin lock (`:213-231`) breaks only when `kill(holder, 0)` returns
`ESRCH`. It never breaks when the holder pid has been reused by a live
process, when the reused pid belongs to another uid (`EPERM`), or when
the holder is another thread of the same process (`holder == self`
excludes the check) — including the fork case the comment relies on:
a child forked while a parent thread holds the lock spins the full
2,000,000 iterations if the parent is slow to release, then
`countRefusal` (`:242`) counts the total but records no shape, so the
refusal is never logged and `refusedShapes()` never shows it. That
spin happens in the exec-refusal path, i.e. in a forked child under
`runArgv`'s timeout; the comment at `:174-175` acknowledges SIGKILL
there, and a killed child loses the shape the same way.

Two more silent degradations in the same mechanism:
`flushPending` (`:276-288`) and `refusedShapes` (`:800-807`) call
`push_back` while holding the lock with no RAII guard — a `bad_alloc`
leaves the lock held by a live pid forever, after which every
`countRefusal` spins and gives up and no shape is ever recorded again.
And if the initial `mmap` fails, `makeRegistry` (`:194-201`) falls
back to `gLocalRegistry` with no log line: forked children's refusals
then count into their own copies and the owner never sees them, which
is precisely the failure the shared mapping exists to prevent, now
indistinguishable from "no refusals".

## Medium

- **Exec coverage is three symbols.** Only `execv`/`execvp`/`execve`
  are wrapped (`linker-wraps.txt`); `execl*`, `execvpe`, `fexecve`,
  `posix_spawn*` and anything in a shared library bypass the gate
  entirely (the wraps file itself notes shared libraries are left
  alone). No shared nano code calls the unwrapped forms at base
  (grep-verified), so today this is a ratchet gap, not a hole: the
  first future `posix_spawn` in shared code — or in a statically
  linked archive — runs ungated with no test failing. The header's
  "every call Nano's shared files make to those functions" is accurate
  only for the six listed.
- **Recorder read is a data race in the exec path.** `__wrap_execv`
  and siblings read `gRecorder` directly (`:925`, `:933`, `:940`)
  while `setRecorder` assigns it under `gMu`; the header says "not
  thread-safe to change while commands run", but the realistic hazard
  is fork: a child forked while another thread is inside `setRecorder`
  can observe a torn `std::function` and call it. The host gate
  (`ShellGateHost.cpp`) already solved this shape with immutable
  published rule sets; the Linux gate did not adopt it. Tests-only in
  practice, but the comment at `:926` ("never on the device") is the
  only thing keeping it that way.
- **Synthetic popen streams: mode unvalidated, lifecycle by pointer.**
  `syntheticStream` (`:717-733`) treats any mode not starting with `w`
  as read: probe-verified, `popen("am x", "x")` returned a readable
  stream instead of failing `EINVAL`. `w+` gets a write-only
  `/dev/null`. Streams are tracked in `gSynthetic` by `FILE*` address;
  a caller that `fclose`s instead of `pclose` (or leaks) leaves a
  stale entry, and if a later real `popen` stream reuses that address,
  `__wrap_pclose` will `fclose` it and return the stale synthetic
  status instead of waiting — a zombie child and a wrong exit code.
  `tmpfile()` output is written with unchecked `fwrite` (truncation on
  a full `/tmp` is silent) and the fd is not obviously `O_CLOEXEC`,
  so it can leak into platform-exec'd children. `resetForTests`
  (`:814-830`) does not clear `gSynthetic`.
- **Route words are literal where the shell would expand.**
  `setprop x $HOME`, `setprop x *.txt`, `setprop x ~` set the literal
  strings; only `$(` and backticks are refused as complex. On Android
  the same shared code gets expansion. This is the mirror image of
  finding 3: the gate neither expands nor refuses, so a value silently
  differs between platforms instead of the call site being forced
  behind the platform seam (the OA-4 goal).
- **`noteRouted` runs before the route does** (`:690`), and
  `routedShapes()` therefore lists routes that then failed;
  `routeSet`/`routeGet` re-copy `gRoutes` per command (`:321-340`),
  so a `setRoutes` mid-list gives one shell string two different
  property stores. Both are audit-fidelity issues in the mechanism
  whose whole job is audit fidelity.
- **Empty and assignment-only strings refuse with 127**
  (`:633-644`): `system("")`, `system("# comment")` and
  `system("FOO=bar")` return 127 where a shell returns 0. Refusing is
  defensible; returning "command not found" for a no-op makes callers
  that check status take error paths on Android-valid input. The
  shape table also truncates at 96 bytes (`shapeInto`, `ExecPlan`),
  so distinct long command words collide into one shape, logged once;
  `total` is an `unsigned` that wraps.
- **Static-init order.** `gRegistry` is initialised at `:203` in this
  TU; a `system()` call from another TU's static initializer that runs
  first sees `gRegistry == nullptr`, counts into `gLocalRegistry`
  (owner 0, so nothing logs), and `makeRegistry` then `memset`s the
  real registry — those refusals vanish. `gMu`/`gRoutes`/`gRecorder`
  have the same exposure. Nothing at base calls the gate that early;
  nothing prevents it either.

## Cleared

- Allow-list matching is exact and the `{zone}`/`{digits}` classes
  accept no shell metacharacter, so passing the caller's original
  string to `sh` (`:865`) cannot smuggle expansion through the one
  entry; unknown classes match nothing (`matchWord`, `:115-124`).
  `date` is still resolved through the inherited `PATH` — noted, not
  raised: Nano's environment is not game-controlled at base.
- Complex forms are refused before routes/passes are considered, and
  route+pass mixtures refuse (`:663-671`); wrappers (`env`, `timeout`,
  `nice`, `busybox`, …) are walked only to name the refusal and never
  pass (`commandIndex`, `:492-558`).
- `classifyExec` allocates nothing and takes no lock, as the header
  promises; with no `kViaExec` allow entries every exec refuses with
  `ENOENT`, and the shape is recorded for the owner to log rather
  than logged from a child whose stderr is `/dev/null`.
- Dead-holder lock breaking, once-per-shape logging, the 128-slot
  table with a single overflow line, and `flushPending` on the next
  gate call all work as documented in the tested paths
  (`shellgate_test.cpp` covers child counting/logging, full table,
  dead lock holder).
- Route tool recognition is exact (`setprop`/`getprop`/`reboot`/`svc`
  bare or under `/system/bin/`/`/system/xbin/` only, `:563-569`), and
  a wrapper or assignment before the tool prevents routing.

## Refactors, in leverage order

1. Store the operator and redirections in `Command`; either honour
   `&&`/`||` short-circuit and output redirection in `runRoutes`, or
   refuse route lists that use them. Refusing is smaller and matches
   OA-4's direction (routes are migration debt, not a shell).
2. Give `lexShell` an error channel (unterminated quote, dangling
   backslash, empty command between operators) and refuse on error;
   validate route arity/options exactly (`reboot` `-p`/reason only,
   `setprop` exactly two words, `svc` exactly the documented shape).
3. Log shapes only, escaped; drop the verbatim command from
   `noteRefused`.
4. RAII for the registry lock, no allocation under it (copy shapes to
   a fixed buffer), log the `mmap`-fallback degradation, and record
   holder start-time alongside pid so reuse is detectable.
5. Ratchet the exec surface: wrap or grep-ban `execl*`/`execvpe`/
   `fexecve`/`posix_spawn*` in shared code, in `test_shell_sites.py`
   alongside the allow-list audit.
6. Validate popen mode, `O_CLOEXEC` synthetic streams, check
   `fwrite`; clear `gSynthetic` in `resetForTests`.

## Gaps

Static review plus host probe only; no device run, no build of the
full Nano link (so `--wrap` coverage of statically linked archives is
from `linker-wraps.txt`, not a link map). Whether `ALOGW` sanitises
newlines on device was not verified; finding 4 stands on the verbatim
command regardless. Android tool argument behaviour (`setprop` arity,
`reboot --help`) is from the tools' documented usage, not a device.
