# Adversarial review: `linux/tests/test_session_sys.py`

Queue base `373eaef6` (536 lines, 25 tests). At current
`linux-next` tip `3f3bc53d` the rk3566 hook, D05family,
D15swap, D40time and the fan schema are byte-identical,
so those findings stand at tip. S00base and this suite
changed there (+95 lines in the suite): the tip now
requires the session's `erase-2` order, drops a stale
order instead of erasing, keeps erasing past a stuck
name, and clears immutable mount points — findings 2
and 3 below are the base shapes those changes address,
kept because the queue reviews the base. Review only;
no fixes.

Evidence: full read of the suite, the hook, D05family,
D15swap, D40time, S00base's `factory_reset`, the fan
schema and `devicejson.check`. Ran the suite from a
base extract: **25/25 passed**. A combined run of
**12 disjoint subject mutations also passed 25/25**
(below), and nine fan-block shapes were presented to
`devicejson.check` directly. Deduped against the
`test_rcs.py` review (fake-root/tool semantics, hook
sourcing, first-globbed family hook) and the S00base
review; not re-raised except where this suite's own
shapes add to them.

Verdict: the centre is exact — profile governor/limit
end states, the deferred profile the session
published, factory reset's kept/erased sets and tree
remade, swap sizing to the room with exact tool argv
and published keys, planted-link/folder/FIFO/hard-link
swap names made again as root's own, bounded sync and
no second ntpd, fan refusals. The weaknesses are
identity and failure: which devices, which flag
content, which pid, and what happens when a step
fails are mostly unpresented, and several constants
and argv are asserted as subsets.

## Medium-high

1. **D40time's `stop` is never presented, and it kills
   by pid alone.** The suite covers sync and start,
   never stop. `stop` reads the pidfile and `kill`s
   that pid with none of the `comm` check `start`'s
   `ntpd_running` does, then removes the pidfile even
   if the kill failed — a pidfile left by a crashed
   ntpd whose pid was reused kills an unrelated
   process, and the session's Set-via-Internet toggle
   is exactly the caller. The pidfile's own contents
   are never asserted either: mutation-verified green,
   `start` writing its own pid (`$$`) instead of the
   ntpd child's (`$!`), so a later stop would kill the
   script's shell. Start's argv is likewise only
   counted: the peer list is asserted as "`-p` is
   present" in sync and not at all in start, and
   mutation-verified green, `THIMSY_NTP_SERVERS`
   replaced by `example.invalid` and the default sync
   bound 20 s cut to 2 s (the bound test sets
   `THIMSY_NTP_SYNC_S=1` and allows 15 s).

2. **At base, the factory-reset flag is existence, not
   an order.** The suite writes only `"1\n"` and the
   no-flag case; S00base erases everything but
   `thimsy/`, `lost+found` and the flag for any
   `.factory-reset` that exists — empty, a folder, a
   link, or a stale flag an earlier image or another
   writer left — with no content check tying it to the
   session's FactoryReset module. The volatile-storage
   guard and the mounted-drive pattern are likewise
   one shape each: mutation-verified green together,
   deleting the `STORAGE_VOLATILE` check and narrowing
   the mount match to `" /storage/9"*` (the one
   presented drive is `9602-C755`), so a drive mounted
   at `/storage/<anything else>` would be erased
   through. Flag-removed-last is also unobservable
   here: only the end state is asserted, so removing
   the flag before the erase (a power cut then never
   repeats it) is green by construction. Tip fixes
   the order/stale shapes; the volatile and
   mount-name shapes are not in the tip diff.

3. **At base, one name that will not erase stops the
   whole reset, unpresented.** `factory_reset`
   returns on the first `rm -rf` failure with the flag
   kept, so every later name — settings included,
   depending on glob order — survives, and the next
   boot retries the same first failure. The suite
   presents no erase failure at all. (Tip: keeps
   going, reports what stayed, drops the order.)

4. **D15swap's failure paths are never made to fail.**
   The fake fallocate/mkswap/swapon/swapoff/df always
   succeed. Mutation-verified green together:
   ignoring fallocate failure and ignoring mkswap
   failure — the script then chmods, writes the size
   file, swapons whatever is there and publishes
   `on`. Swapoff failure (on resize, on off, at stop),
   kept-file swapon failure and its remake path, df
   failure/garbage, missing tools, and publish
   failure (keys left stale, exit 0) are all
   unpresented. The reserve rule is also only half
   pinned: the room case's partition is 256 MiB,
   where a quarter and the 64 MiB floor are the same
   number, and the fits case grants under either —
   mutation-verified green, deleting the
   quarter-of-partition reserve, so a large partition
   would keep only 64 MiB free. `THIMSY_SWAP_RESERVE_MIB`
   is never varied.

5. **The perf fixture is one policy, one GPU, and a
   DMC whose governor is never read.** `state()` reads
   CPU governor/max, GPU governor/max and DMC max —
   not DMC governor, although `rk3566_governors`
   writes the GPU governor (`simple_ondemand` /
   `performance`) to every devfreq device, DMC
   included, whose fixture governor is `dmc_ondemand`.
   Mutation-verified green together: governors
   narrowed to `policy0` only, devfreq governors
   narrowed to the GPU only, and `fixedperf-off`
   leaving the GPU at `performance` (only the CPU
   governor is asserted after it). A second cpufreq
   policy, a second devfreq device, and whether the
   DMC should get the GPU's governor at all are
   unpresented. The actions line is a subset check:
   mutation-verified green, `sound-defaults`,
   `sleep-pre` and `sleep-post` deleted from it and a
   bogus action added — Nano/session read that line
   to decide what exists. `boot`, `sound-defaults`
   and the sleep actions themselves are never run
   here.

## Medium

6. **Profile pick/list dialects are one shape.**
   Frequency lists are single-line, sorted, exact-OPP;
   unpresented: unsorted/duplicate/garbage tokens, a
   cap under the lowest OPP (the cap itself is
   written for the kernel to round), an empty or
   multi-line list (`read` takes the first line only),
   a garbage `cpuinfo_max_freq`, read-only/refusing
   governor and limit files (the header's skip
   promise), and limit-before-governor order (only end
   state is read). Deferred is presented for
   powersave/max/fixedperf-on/bogus/absent, not
   perf-stock, fixedperf-off, an empty file, trailing
   space/CRLF, or a multi-word value — all of which
   fall to everyday governors with the previous limits
   left in place, and the bogus/absent cases assert
   no limit at all.

7. **Swap identity inputs are complete and
   well-formed.** The request is presented as
   512/0256/0/unset/non-number; not as 63 (refused as
   "not enough space"), a non-multiple of 64 that
   fits (granted unrounded), over a million (read as
   off), negative/signed/spaced, or a duplicate
   persist key. The kept file is trusted by its size
   file alone: a truncated/corrupt swapfile whose
   `.mb` matches is chmodded and swaponed (the remake
   path on swapon failure is finding 4). An active
   swap at the old config-folder place, `stop` when
   nothing is active or swapoff fails (keys are left
   as they were, unasserted), lock contention, a
   second `/storage` mount line (the last wins in
   `storage_type`), and a non-ext4 data partition
   reported as "not mounted" are unpresented. The
   planted-name coverage is the strong part; the
   kept file's mode reset to 0600 is not asserted.

8. **Time's other dialects.** Sync exit 3 (no ntpd),
   the failure log line, a TERM-ignoring ntpd (the
   bound kills once and then `wait`s unbounded), a
   garbage/fractional `THIMSY_NTP_SYNC_S` (the `-ge`
   test errors every second and the bound never
   fires), persist values other than `0`, sync while
   Set via Internet is off, a stale pidfile whose
   process is gone (presented only as a live
   `python3`), an ntpd that exits at once (the start
   fixture's fake does exactly that and is logged
   "started" with a pidfile naming a dead pid), and
   two concurrent starts racing the pidfile check are
   unpresented.

9. **The fan schema accepts shapes its own
   descriptions forbid, and refusals are
   truthiness-only.** Probe-verified accepted by
   `devicejson.check`: `{}`, `{"curves": {}}`,
   `min` 200 with `max` 100, `manual_enable` equal to
   `auto_enable`, a curve `[[70, 150], [40, 20]]`
   (percent over 100 — both point items share the
   0–150 temperature range — and temperatures not
   rising), `hwmon: "../../etc"` with `pwm: "../x"`,
   `pwm: "pwm1/../../etc/passwd"`, a `thermal_zone`
   given as a path, and an absolute `pwm` beside a
   named `hwmon`. Some are documented as the
   session's to leave out; none is presented here
   either way, so a schema tightening or loosening is
   invisible. `test_what_it_refuses` asserts only
   that some error exists, so a refusal for the wrong
   field is green. `test_no_shipped_device_has_one_yet`
   globs `board/*/devices/*.json` with no count
   floor: a moved devices folder makes it vacuous.

10. **Skip shape.** Every class but the fan block is
    `@needs_sh`, factory reset and two swap tests
    also `@needs_links`: with no POSIX shell the
    suite is 3 fan tests and green, with no count
    floor anywhere. CI discovery
    (`linux/tests/run.sh`) runs the file, but nothing
    pins that these 25 ran.

## Gaps

Base extract run under dash, not BusyBox ash or CI;
no device, cpufreq/devfreq, RTC, ntpd, swap or fan
hardware — governor refusal, kernel rounding of
limits, and ntpd's TERM behaviour are from the
scripts' own handling. Mutation evidence is one
combined run of 12 disjoint mutations, not each
isolated. Tip assessed from the diff of this file
and S00base, not re-run at tip.
