# Adversarial review: `linux/tools/overlay-z/scripts/ovz-sample`

Reviewed at queue base `373eaef6` (481 lines); byte-identical at
`linux-next` tip `3f3bc53d`, so every finding stands at tip. Review
only — no fixes.

Evidence: full read, plus the README/Makefile, `docs/linux/overlay.md`
section 12/12.1 invocations, and `linux/tests/test_devtools.py`'s
sampler tests. Probe-verified against a fake `OVZ_ROOT` under dash
(absent pid/stream/kmsg, SDL counting shapes, fdinfo capacity line,
two same-comm processes, TERM during a timed run, launch markers).
Deduped against the `ovz_core.c` review (kmsg classifier duplication
and banner/pass-rule drift cited, not re-raised) and the
`ovz_game.c`/`ovz_plane.c` reviews.

Verdict: the sampler shape is right — one BusyBox sh program, a banner
with the check and pass rule per mode, `OVZ_ROOT` so the parsers are
host-testable, DRM clients counted once, and ordinary fake-`/proc`
shapes exact in the tests. The weaknesses are identity and absence:
several modes cannot distinguish "measured, and it was fine" from
"the subject was never there", and the timed modes' stop path does
not stop.

## Medium-high

1. **An absent subject is a successful measurement in every mode.**
   `--pid` is never checked for existence or identity (`find_pids`
   `:50-55` trusts it; `--pid` plus `--comm` silently ignores the
   comm). Probe-verified: `maps --pid 999` prints "no SDL, GL or DRM
   library mapped", "one SDL at most: ok" and exits 0; `mem --pid 999
   --once` prints the system lines, no max, "OOM kills: 0", exit 0;
   `engine --pid 999 --once` prints `pids: 999; devfreq: none;
   battery: none` and exits 0. The same collapse covers unreadable
   subjects: a missing/unreadable kmsg file is `matches: 0` exit 0
   (Z5/Z12's pass shape), `audio --once` with no ALSA streams prints
   a blank summary and exits 0, and a process whose fdinfo is
   unreadable (hidepid, wrong owner) contributes no engines and no
   complaint. Mid-run the identity is just the pid number: no
   start-time check, so a game that exits and whose pid is reused is
   sampled as the game, and a game that simply exits leaves the
   busy-% means computed over the intervals it survived, with
   "result: recorded" either way — Z6's shown arm ("the game's
   engine time stops") is indistinguishable from the game dying.

2. **INT/TERM do not stop the timed modes.** `trap 'rm -f "$tmp"'
   EXIT INT TERM` (`:183`, `:258`) removes the temp file and returns;
   the loop continues. Probe-verified: `timeout 2 … engine --secs 1`
   kept printing sample lines after TERM until killed with SIGKILL
   (the appends recreate the removed tmp file). Ctrl-C during the
   600 s Z6 run kills the `sleep`, the handler runs, and sampling
   resumes — the operator's only exits are SIGKILL or waiting out
   the run, and a SIGKILLed run leaves the predictable
   `${TMPDIR:-/tmp}/ovz-sample.$$` behind. That file is also the
   header's "Nothing is written anywhere" (`:24`) being untrue, and
   `: >"$tmp"` follows a pre-planted symlink of that predictable
   name, truncating its target before appending sample lines to it
   (the sampler is run from an SSH shell on dev images, plausibly
   as root).

3. **`engine` counts fdinfo lines that are not engine time, and
   drops the ones it cannot attribute.** The pattern
   `^drm-engine-[a-zA-Z0-9_-]+:` (`:82`) also matches
   `drm-engine-capacity-fragment: 2`, so a capacity is reported as
   an engine with 2 ns (probe-verified) and enters the busy-% table
   as a near-zero engine. Conversely a client whose fdinfo has no
   `drm-client-id` (older kernel, other driver) is skipped whole
   (`client == ""` → `next`), so "no GPU work" and "this driver
   does not publish client ids" print the same empty table. The
   first fd seen for a client wins, although the fds are read
   sequentially and later ones carry newer counters; a client
   shared by fd-passing into a second sampled pid is counted in
   both processes. The busy means are then an unweighted mean of
   per-interval percentages (intervals stretch with collection time
   and sleep overshoot), over only the engines present in both
   samples of each interval, with negative deltas (counter reset,
   pid reuse) and >100 % values averaged in unflagged; the
   denominator is `CLOCK_BOOTTIME` uptime, so a suspend inside the
   run dilutes every percentage. Z6's 1 % current comparison rests
   on means with none of this recorded.

4. **`maps` counts SDL by substring, so it both invents and misses
   the second SDL.** Probe-verified: `libSDL2-2.0.so.0` plus
   `libSDL2_image-2.0.so.0` is "FAIL: more than one SDL" (the
   `grep -c 'libSDL2'` at `:307` matches the satellite library);
   `libSDL2` plus `libSDL3` — two SDLs, the sdl2-compat shape Z7
   exists to catch — is "one SDL at most: ok", because each version
   is counted separately. The pathname is awk's `$6` (`:300`), so a
   library under a path with a space (`/storage/my libs/libSDL2.so`,
   an ordinary PortMaster shape) is invisible and the system SDL
   beside it passes alone; two copies at the same pathname
   (deleted-and-replaced, different mount) collapse under `sort -u`
   to one. "The hook is attached" is any mapped path containing
   `libthimsy-plane` (`:315`), including a port's own bundled or
   renamed copy, not the preloaded hook.

5. **`launch` does not prove the things its banner passes on.**
   `cgroup.freeze`/`cgroup.kill` are the first files of those names
   found at depth 2–4 anywhere under the cgroup root (`:337-338`),
   not in nano's delegated subtree, and neither ownership nor
   writability is checked — some other service's cgroup satisfies
   S5's "delegated to nano". The pid is optional, so the
   RLIMIT_RTPRIO/policy arm silently does not run. The policy parse
   takes stat fields 40/41 by position (`:347`), which a comm with
   a space shifts (probe: a crafted `my game` stat printed the
   rt_priority as the policy). The timing arm pairs the last
   "nano exited" substring with the next "first frame" substring
   from any writer (probe: another process's marker gave "100.0 ms
   (under 200 ms)"), reads the backlog for only one second before
   killing `cat` (`read_kmsg 1`, `:350`), so a long ring buffer can
   be truncated before the markers, and the mode exits 0 with
   `cgroup.kill` missing and the timing over 200 ms alike.

6. **`mem` budgets are keyed by comm, and the verdict is not in the
   exit code.** The max table groups by the comm field (`$4`,
   `:267-271`), so two processes named `nano` — the home and the
   parked overlay S7 budgets separately — report the larger one's
   RSS against the overlay's 60 MB, never their sum and never which
   pid; a comm with a space shifts every field the summary reads.
   `--comm nano,nano` samples each pid twice. "OVER its budget", a
   nonzero OOM-kill delta and a missing `oom_kill` counter (read as
   0) all exit 0; the CMA arm of the pass rule is not measured at
   all, only an instruction to check dmesg (`:273`). A process that
   dies mid-run simply stops contributing lines and its partial max
   stands as the run's.

7. **`kmsg` and `audio` summaries merge identities and hide gaps.**
   The message is lowercased but the pattern is not (`:406-407`), so
   a user pattern with any uppercase letter can never match
   (probe: `kmsg Timeout` over a "Timeout" record is `matches: 0`).
   Sequence numbers are ignored, so ring-buffer wrap or dropped
   records — exactly when display/GPU errors flood — read as fewer
   matches, and `summon` prints offsets from the first match of a
   guessed regex (`:392-394`) with no chord-to-presented pairing
   against its 50/100 ms pass rule. In `audio`, a stream is its
   card/pcm/subdevice path: a stream closed and reopened by another
   owner inside the run merges xruns and max delay across owners,
   a vanished stream keeps its last state in the summary as if
   current, XRUN episodes shorter than the 0.5 s interval are
   invisible, and `avail` is printed but never summarised. Neither
   mode's summary can fail the run.

## Medium

- **Argument and number shapes are unvalidated.** A flag missing its
  value dies with the shell's raw `2: parameter not set` under
  `set -u`; duplicate flags last-win; `--secs abc` makes `mem` loop
  forever (awk compares the elapsed time against the string) and
  `--interval 0` busy-samples; a non-numeric `--pid` is a path
  fragment under `$R/proc/`. `usage` re-reads lines 5–25 of `$0`,
  which fails when the script is found through `PATH` from another
  directory, and `--help` exits 2.
- **Devfreq and battery identity is first-match.** `find_devfreq`
  takes the first `"devfreq"` string anywhere in `device.json` by
  sed (`:103`), else the first node whose name contains
  `gpu`/`mali`/`panfrost` case-sensitively; a `--devfreq` pointing
  nowhere is echoed and sampled as empty values with exit 0. A
  frequency that first appears in `trans_stat` mid-run has its whole
  cumulative time counted into that interval's average. The battery
  is the first `Battery`-type supply, and current is absolutised
  (`:211-212`), so charging current — which swamps the 1 % Z6
  comparison — is indistinguishable from discharge.
- **`find_pids` matches the truncated comm.** `/proc/<pid>/comm` is
  15 visible characters, so `--comm` with a longer name never
  matches and dies as "no process named", with no hint of the
  truncation; empty list elements and duplicate names are accepted
  (finding 6). Only `maps` returns a failure status; every other
  mode's pass/fail is prose for the operator, including `launch`
  over 200 ms and `mem` over budget.
- **Coverage:** `test_devtools.py` presents the ordinary once-only
  shapes (client dedupe, two SDL2 paths, one kmsg fixture, one
  audio stream, one mem budget). The timed loops, TERM/INT, absent
  subjects, capacity lines, SDL2+SDL3/image, space paths, cgroup
  search, and every failure shape above are unpresented; the timed
  modes cannot run against the static fake uptime at all.

## Checked and cleared

- Ordinary client dedupe: two fds of one `drm-client-id` count once,
  a second client adds (test-pinned, `:279-300` of the test).
- `trans_stat` time-weighted average, battery power arithmetic and
  the means parser's label skipping are right for well-formed,
  present inputs; `-1` sentinels are excluded from the means.
- ALSA status field positions (`state`/`owner_pid`/`delay`/`avail`)
  and the summary's field indices agree; a closed stream reports
  as closed.
- kmsg header timestamp conversion (µs) and launch's ms conversion
  are right for ordinary records; a first-frame marker before the
  exit marker is not paired.
- `OVZ_ROOT` prefixes the proc/sys/dev reads the tests exercise.

## Refactors, in leverage order

1. Give every mode a subject check: pid exists with a recorded
   start-time (rechecked per sample), kmsg readable with sequence
   continuity, at least one audio stream, fdinfo engines present —
   and a distinct "not measured" exit, so absence cannot print as
   a pass.
2. Make INT/TERM exit (trap to a cleanup-and-exit), create the temp
   file with `mktemp`, and correct the "nothing is written" claim.
3. Parse fdinfo by exact key: exclude `drm-engine-capacity-*`,
   report clients without ids, and compute busy % from total delta
   over total time with resets/deaths flagged.
4. Count SDL by soname family (core libraries only, SDL2+SDL3 is
   two), parse maps pathnames whole, and identify the hook by its
   installed path.
5. Bind `launch` to nano's cgroup subtree and its writability,
   parse stat past the comm, pair markers by writer, and return
   the verdict in the exit code (likewise `mem`/`audio`/`kmsg`).
6. Key `mem` maxima by pid with comm as a label, sum same-comm
   processes where the budget is per-role, and measure the CMA arm
   or drop it from the banner.

## Gaps

Static review plus fake-root probes under dash, not BusyBox ash on a
device; no Panfrost/Mali fdinfo, devfreq, battery, ALSA or cgroup
hardware run, so which drivers publish capacity lines, client ids,
`load`, and which current sign convention the target batteries use
are from the kernel contracts, not observed. Whether the operator
runs the sampler as root (the symlink-truncation reach) is from the
SSH dev-image workflow in section 12.1, not a captured session. Tip
assessed by blob identity. Extract cleaned up.
