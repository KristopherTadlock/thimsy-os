# Adversarial review: `nano/platform/firmware/Http.cpp`

Date: 2026-12-22 · Review #486 · Review only, no fixes
Reviewed at queue base `373eaef6` (366 lines, blob `4aa6d74`).
The file is unchanged at the current linux-next tip
`0d1b6b608` (same blob). Findings are the base file's and
stand at tip. No existing report or commit for this file on
the review branch and no Review #486 comment on PR #160
(absence-checked; review head was `0bfb62e1`, the Review
#485 commit, worktree clean).

Evidence: full read of the file, the seam header
(`nano/platform/seams/Http.h`), the Linux/host transport
(`platform/linux/HttpCurl.h`), the sibling firmware spawner
(`platform/firmware/FileOps.cpp`), and the callers
(`NanoHls`, `NanoIcyDemux`, `NanoMediaFetch.h`,
`NanoSetupTzLookup.h`, the ES-DE theme download). Verified
on an exact-base extract under `~/workspace/projects/`
(the file and seam header verbatim, stub `<log/log.h>`,
and only the two program paths repointed at fake
curl/gammaos-net scripts): a probe harness confirmed the
behaviours quoted below (stale-file cap/progress/bytes,
old-file deletion on a failed system-network download,
ignored `timeoutSec` for `systemNetwork`, EOF and
grandchild hangs, cancel hanging on a SIGTERM-ignoring
child, `headOnly` ignoring its cap, userinfo in the log
line, `SIGCHLD` ignored turning exit 7 into `Ok`, diag-log
open failure leaking stderr, fd inheritance, cap
overshoot on disk, a throwing sink leaving the child
running, and exact-cap/cap+1 semantics). Real host curl
8.5 against a local server confirmed the `.curlrc`,
environment-proxy, FTP-redirect and `-o -` behaviours.
The extract was cleaned up afterwards.

Deduped against PR #160: the http-test review already
filed `requestAllowed` not validating header/User-Agent
CRLF and the Linux diagnostics line leaking URL userinfo;
the media-fetch review filed the seam's missing
effective-URL and callers discarding transfer status, and
the Icy review filed `probe` discarding status. None is
re-filed here (finding 8 is the firmware sibling of the
userinfo leak, in logcat). The findings below are this
file's own process management, file watching and
seam-divergence handling. The documented Android
divergences — an error page counting as `Ok` with
`httpCode` 0 and no response headers outside `headOnly`,
curl `-o` writing `path` itself — are the seam's stated
contract and are not findings in themselves.

## Verdict

The shape is right: the seam is the right seam, the
firmware side preserves the pre-seam commands and argument
order, there is no shell (argv goes to `execv`, the URL is
last and scheme-gated), the shared rules in `Http.h` are
checked before anything is spawned, cap/cancel are polled
while a body streams, and an early stop SIGTERMs the child
instead of leaving an idle radio curl waiting for its next
write, as `pclose` did.

The weaknesses are that this is a process manager that
does not manage the process: completion is keyed to pipe
EOF rather than child death, stopping is one SIGTERM with
no deadline or escalation, and the child inherits the
whole process state — environment, config file, fds,
stdin, signal dispositions, scheduling priority — so what
a fetch does depends on state the seam claims to have
pinned. `watchFile` judges whatever file is at `path`,
including one that was there before the download started.
And none of it is tested: the Linux transport is shared
with the host fake and covered by `http_test.cpp`, while
this file's hardcoded `/system/bin/curl` and Android log
header keep the riskiest code in the seam — fork, pipes,
kill, file watching — outside every test, already diverged
from `HttpCurl.h` in progress, cap and diagnostics
semantics.

## Medium

1. **Cancel, cap and EOF do not guarantee a return.**
   `finish` (`:150-162`) sends one SIGTERM when stopping
   early and then blocks in `waitpid` with no deadline
   and no SIGKILL escalation; when not stopping early it
   does not signal at all. Probed: a child that traps
   SIGTERM and a cancel at 0.3 s left `get` still hung
   when the harness was killed at 4 s. Completion is
   keyed to the pipe, not the child: `pump` and the curl
   arm of `watchFile` never `waitpid(WNOHANG)`, so probed,
   a child that printed its body, closed stdout and slept
   3 s held `get` for the full 3 s with the body already
   complete, and a download whose curl exited at once but
   whose background grandchild held stdout open took 3 s
   to report a finished 4-byte file. `timeoutSec` does not
   bound any of this: it is only curl's `--max-time`, so
   it says nothing once curl has exited or closed stdout,
   and nothing at all for `gammaos-net` (finding 4). A
   wedged helper, a SIGTERM-ignoring child (finding 2), or
   a grandchild holding the pipe therefore parks the
   worker thread forever, and any destructor joining that
   thread with it. The sibling `FileOps.cpp` already has
   the missing pattern (deadline, then SIGKILL, then
   reap); give `finish` the same, check child death
   alongside pipe EOF, and bound the whole call by the
   request timeout where one is set.

2. **The child inherits the process state the seam claims
   to pin.** `spawn` (`:110-141`) does no environment
   scrubbing, no fd closing beyond the pipe, no stdin
   redirect, no signal reset and no priority reset, and
   `curlArgv` passes neither `-q` nor `--proto`/
   `--proto-redir`. Verified with real curl and the argv
   this file builds: a `$HOME/.curlrc` is read (a
   `user-agent` in it replaced the default; the same file
   can carry proxy/output/insecure options), an
   `http_proxy` in the environment is honoured — the seam
   header says Android curl "uses none" — and a redirect
   to `ftp://` is attempted (connect failure) where the
   Linux transport restricts redirects to http/https and
   refuses it as a protocol error; a `file://` redirect
   is refused by curl's defaults. Probed with the fake
   program: an unrelated open fd (a `0600` file) and the
   parent's stdin were both present in the child, and
   with `SIGCHLD` ignored in the parent — a disposition
   exec preserves and `waitpid` then fails `ECHILD` —
   a child exiting 7 was reported `Ok`, transport code 0,
   because `finish` reads the zero-initialised status.
   An ignored SIGTERM likewise feeds finding 1, and a
   real-time-priority caller hands that priority to curl,
   the exact hazard `FileOps.cpp` resets scheduling for.
   There is also no process group, so the SIGTERM reaches
   only the direct child; a helper's children survive a
   cancel and keep writing. Pin the fetch: `-q` first,
   `--proto =http,https --proto-redir =http,https`, a
   scrubbed environment (at least the proxy variables),
   stdin from `/dev/null`, `close_range` past stderr,
   default dispositions for SIGTERM/SIGPIPE/SIGCHLD, the
   `FileOps` priority reset, and a new process group
   killed as a group. (Whether Nano's Android environment
   today sets a proxy or a readable `$HOME/.curlrc` was
   not established; the finding is that the seam does not
   control it, where Linux explicitly does.)

3. **`watchFile` judges the file that was already there,
   and the cap is soft.** Progress, cap and byte count
   all come from `stat` on `path`/`path.part` with no
   record of what was there at the start (`:232-282`).
   Probed: a pre-existing 5,000-byte `path` under a
   1,000-byte cap reported progress `5000/-1`, returned
   `CapReached` after 0.1 s and deleted `path`, although
   the download itself would have written 5 bytes; a
   failed download (exit 7) over a pre-existing 123-byte
   file reported progress `123/123` and `bytes=123`; and
   a failed `systemNetwork` download over a pre-existing
   file larger than the cap returned `CapReached` and
   deleted the old file, where the seam promises the old
   `path` stays — the end-of-watch cap check unlinks
   `path` unconditionally, including the just-renamed or
   never-touched system-network file. The cap is also
   only as tight as the 100 ms poll: probed, a 10 MB
   write under a 1 MB cap was fully on disk before the
   first look stopped it, where the Linux transport
   stops in the write callback at the cap. `fetchList`
   unlinks its destination first and removes it on any
   non-`Ok`, which mitigates the list caller; the seam's
   `download` contract and the theme path have no such
   guard. Snapshot (or refuse) a pre-existing `path`/
   `.part`, report progress/bytes from the transfer, not
   the directory entry, keep the old-file promise on
   every cap path, and state the cap as the soft bound
   it is — or enforce it in the stream, not by `stat`.

## Medium-low

4. **`systemNetwork` silently drops request fields.**
   The helper is spawned with only URL and path
   (`:341`), so `timeoutSec`, headers, user agent, range,
   redirect and Icy settings are ignored without a
   `BadRequest`; probed, `timeoutSec=1` with a 2 s helper
   returned `Ok` at 2.01 s. The seam default
   `timeoutSec=30` therefore means nothing on exactly the
   path a caller picks for the system's network, and
   `get`/`stream` likewise ignore `systemNetwork`
   silently. The one current caller sets `timeoutSec=0`
   explicitly, so nothing today is misled; the next
   caller will be. Either enforce a deadline in
   `watchFile` (finding 1's machinery) or refuse the
   combinations the helper cannot honour.

5. **`headOnly` ignores the cap `get` requires.**
   `get` refuses `maxBytes < 0`, then passes `-1` to
   `pump` for `headOnly` (`:296-297`), accumulating the
   whole header text unbounded before parsing it.
   Probed: 122,912 bytes / 2,000 headers accepted under
   `maxBytes=10`, reported `bytes=0`. A redirect chain of
   large header blocks is bounded only by curl's own
   header limits and the 50-redirect default. No
   production caller uses `headOnly` today (the clock
   still runs its own `curl -sI` popen), so this is
   latent seam surface; bound the header text by the cap
   the caller already had to supply.

6. **A throwing callback or allocation leaks the child.**
   `Child` has no destructor and `pump`/`watchFile` have
   no cleanup path: probed, a chunk sink that threw left
   the child still running with the pipe fd open and
   nobody to reap it — for a radio stream, a curl writing
   to a pipe nobody reads, then a zombie for the life of
   Nano. A throwing cancel/progress callback and a
   `bad_alloc` from the body string (cap-sized, up to the
   caller's 64 MB list cap in the download case) take the
   same path. RAII on `Child` (kill and reap unless
   finished) closes all of them at once.

7. **Spawn and diagnostics failures are silent or leak.**
   If the diag log cannot be opened (missing directory,
   permission), the child keeps Nano's stderr — probed,
   the child's stderr marker reached the parent's stderr
   instead of `/dev/null` — and nothing records the
   failure; `dup2` results are unchecked throughout. An
   exec failure is `_exit(127)`, reported as `Network`
   with transport code 127, indistinguishable from curl
   itself exiting 127, with the reason written nowhere
   (stderr is the diag file or `/dev/null`, and `-s`
   keeps curl quiet on real failures too, so the diag
   log is emptiest exactly when it is wanted). Fork and
   pipe failures return the default `Network`/-1. The
   diag log itself is append-only with no size bound,
   created `0644`, following symlinks; the theme helper's
   stdout and stderr both land there. Fall back to
   `/dev/null` when the diag open fails, check the
   `dup2`s, and report exec failure through an errno
   pipe so a missing `/system/bin/curl` is diagnosable.

8. **`urlHost` logs URL userinfo to logcat.** The
   authority is copied whole (`:206-211`), so probed,
   `http://user:secretpw@example.com/x?token=…` logged
   `http://user:secretpw@example.com` on failure — the
   firmware sibling of the Linux diagnostics leak already
   filed, here in the system log rather than a file the
   user chose. Strip userinfo in the shared rule, once,
   for both transports. (Minor, same lines: `get` and
   `download` log cancellations, `stream` does not.)

## Low

9. **`download` to path `"-"` reports success and writes
   nothing.** `curl -o -` writes to stdout (verified with
   real curl), which `watchFile` drains and discards;
   probed shape: `Ok`, `bytes=0`, no file. Linux writes a
   file literally named `-`. Reject `"-"` (and audit the
   same for a directory path, whose `stat` size is
   reported as bytes) or pass `--` style protection the
   option argument does not provide for this value.

10. **The header table is stale.** It says the setup
    wizard's lookup "still runs curl through popen" and
    lists it among sites that "have not moved onto the
    seam", but `NanoSetupTzLookup.h` now calls
    `http::get` with exactly that request shape, and the
    `headOnly` clock shape has no seam caller at all.
    The table is the file's stated reason for existing;
    keep it true.

11. **Shared-core shape.** Beyond the verdict's test
    point: this file, `HttpCurl.h` and `FileOps.cpp` are
    three copies of spawn/wait/kill with three different
    subsets of the fixes (priority reset and SIGKILL
    deadline in `FileOps`, exact cap and header capture
    in `HttpCurl`, neither here), and `pump`/`watchFile`
    re-implement `perform`'s cap/cancel/progress/status
    logic with the divergences in findings 3–5. Extract
    one firmware spawn helper shared with `FileOps`, make
    the program paths injectable so `curlArgv`, `pump`
    and `watchFile` run host-side against fake programs
    (the extract for this review is most of that harness),
    and let `http_test.cpp`'s contract cases run against
    both transports.

## Checked / cleared

- No shell anywhere: argv to `execv`, URL last and
  scheme-gated by `urlAllowed`, header/user-agent values
  consumed as option arguments even when they start with
  `-` (probed argv); no shell or option injection through
  playlist URLs. Header/User-Agent CRLF validation is the
  http-test review's `requestAllowed` finding, not
  re-filed.
- `pump` cap semantics match the Linux transport:
  exact-cap body is `Ok`, cap+1 is `CapReached` with
  exactly cap bytes delivered (probed); a sink returning
  false is `Cancelled`; cancel is polled every 100 ms
  while idle, inside the seam's 250 ms promise.
- `parseHeaders` keeps the last answer's headers and
  code across redirects and maps `>= 400` to
  `HttpError` for `headOnly`.
- The fork child makes only async-signal-safe calls and
  the argv is built before the fork; the pipe is
  `O_CLOEXEC`, so the read end does not leak into the
  child.
- `fetchList` unlinks its destination before downloading
  and removes it on any non-`Ok`, and the theme caller
  sets `timeoutSec=0` and a diag log explicitly — the
  current callers are not the ones findings 3 and 4 bite.

## Refactors, in leverage order

1. One firmware spawn/wait helper shared with `FileOps`:
   scrubbed environment and fds, stdin `/dev/null`,
   signal/priority reset, process group, deadline with
   SIGTERM-then-SIGKILL, child-death checked beside pipe
   EOF, RAII reaping (findings 1, 2, 6, 11).
2. Pin the curl invocation: `-q`, `--proto`/
   `--proto-redir` http/https, so a fetch is the request
   the seam describes regardless of inherited state
   (finding 2).
3. `watchFile` accounting from the transfer, not the
   directory entry: pre-existing file snapshot/refusal,
   honest progress/bytes, old-file promise kept on every
   cap path, soft cap stated or enforced in-stream
   (finding 3).
4. Refuse or honour the fields `systemNetwork` cannot
   carry, bound `headOnly` by its cap, reject `"-"` as a
   download path (findings 4, 5, 9).
5. Diag-log fallback and exec-errno reporting, userinfo
   stripped in one shared place, header table corrected
   (findings 7, 8, 10); fake-program host tests for both
   transports (finding 11).

## Gaps

The fake programs stand in for `/system/bin/curl` and
`gammaos-net`: the Android curl's version and option
support, Nano's actual environment/`$HOME` on device,
whether the helper spawns children or how it renames its
part file, and SELinux context of the child were not run
on hardware. The `.curlrc`/proxy/FTP-redirect/`-o -`
behaviours are host curl 8.5's; Android's curl is the same
program family but its build options were not checked.
Caller thread priorities (finding 2) are stated from the
`FileOps` comment and the seam's worker-thread contract,
not measured. No Android build of the file was run; the
extract compiled the exact-base file against stubs with
`-Wall -Wextra` clean.
