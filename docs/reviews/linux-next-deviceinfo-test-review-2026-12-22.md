# Adversarial review: `nano/platform/linux/tests/deviceinfo_test.cpp`

Queue base `373eaef6` (391 lines, review #451). At `linux-next`
tip `ee99a5853` the target, `DeviceInfo.cpp` and `DeviceInfo.h`
are byte-identical to base (empty diff, verified on the laptop
worktree). Review only — no fixes, no merges.

Deduped against prior PR #160 reviews, in particular
`DeviceInfo.cpp`'s own (found-once/first-match latching, blocking
reads and loose number parsing, thermal-zone identity rebuilt
from the number, write-buffer/storage identity by name and
`st_dev`, gpu-block confinement, battery two-snapshot/status
inference, board-stop value looseness, unvalidated system
lines), NanoControlCenter/NanoMenuMtp/NanoMenuSettings/
NanoMenuOta (caller-side handling) and Power's territory
(supply choice internals). Those are noted where this suite
fails to pin them, not re-filed; the findings below are
test-side blind spots with new mechanisms.

Evidence: full read of the target, `DeviceInfo.h`/`.cpp`, the
seam header `platform/seams/DeviceInfo.h`, Power's
`readBattery`, `compat_test_util.h` (StoreTest/ScratchDir),
`mk.d/deviceinfo.mk`, `platform.mk` and CI wiring
(`tests/run.sh` → platform.mk `check`, ASan/UBSan; the
registries test checks every `*_test.cpp` is registered once).
Built `deviceinfo_test` alone from a base extract (removed
after; the VM memory guard's floor had to be lowered for the
single-target `-j1` build, leak detection off under ptrace):
**20/20 passed** sanitized. 23 targeted mutations of the
subject (one in Power.cpp), each rebuilt and re-run:
**20 survived** (named per finding); three controls were
killed — load clamp removed, `..` check removed, board-stop
file mode check removed.

## Verdict

A well-built fake-sysfs suite: the gpu block's fields and
refusals, block-named and by-name node discovery, the RK3566
load shape, battery voltage/current, the OS line's four
shapes, storage places, write-buffer ordering and an
unusually thorough board-stop mode/link/FIFO/folder matrix
are all pinned with exact values. But it tests the split
helpers and never the seam Nano actually calls, its one
security-critical owner check is not isolated, and most
priority orders are exercised with only one candidate
present, so the wrong candidate winning is invisible.
20 of 23 mutations surviving is the summary.

## Findings

### Medium

1. **The seam layer Nano calls is never called** (whole file;
   subject `DeviceInfo.cpp:400-447`). Every test drives the
   `nanolinux::deviceinfo` helpers with an explicit root;
   `nanoseam::deviceinfo::{readGpu,socTempC,gpuTempC,
   readBattery,systemLines,storagePlaces,writeBufferMounts,
   boardStopModel}`, the found-once `deviceNodes()` cache,
   `THIMSY_DEVICE_JSON`, the default
   `/usr/share/thimsy/device.json`, the `/storage` literals
   and the `Volumes::cardRoot()` wiring have no case (the
   mk fragment notes only `storagePlaces()` is uncalled).
   Mutations that **survived 20/20**: `socTempC()` returning
   the GPU zone, `writeBufferMounts("/data")`, renaming the
   env var, changing the default device.json path. A
   re-find-nodes-every-poll or stale-cache regression, and
   the board-stop default root/owner, are likewise
   unobservable. Fix: seam-level cases with the env var and
   a scratch root seam, or literal pins for the paths/env
   name plus a soc≠gpu seam read.

2. **Board-stop owner checks are not isolated**
   (`BoardStopIsTakenOnlyFromItsOwnersOwnFile` `:332-391`).
   The only wrong-owner case passes `me + 1`, which mismatches
   *both* the folder and the file, so deleting the file-owner
   check **survived** and deleting the folder-owner check
   **survived** — either half of the CU-REVIEW-47/P8 guard
   can be removed with CI green. (Mode, link, FIFO, folder
   mode and folder-link cases *are* isolated, and the mode
   mutation was killed.) Also absent: an intermediate
   component (`/run/thimsy` itself) as a symlink to a passing
   tree (the subject review's residual), the boot folder as
   a regular file, whitespace-only/tab/leading-space/
   embedded-NUL models, a model of exactly 127/128 bytes,
   and folder modes 0700/0500. The default-owner assertion
   is skipped entirely when the suite runs as root
   (`if (me != 0)`, `:345`), which is how this VM runs it.
   Fix: chown-free isolation via two owners is impossible
   unprivileged, so at minimum a folder/file owner split
   using a second uid for one side where the harness allows,
   plus the intermediate-link and value-shape cases.

3. **Discovery priorities are tested with one candidate**
   (`:123-191`). Each ordering rule gets a single qualifying
   node, so "wrong one wins" survives:
   - `.gpu` vs a `mali`/`gpu`-containing node both present:
     dropping the `.gpu`-first pass **survived**. Multiple
     `.gpu` nodes (first-by-name), a `.gpu` node with no
     readable `cur_freq` shadowing a working `mali` node
     (the subject review's finding 1), a devfreq *file*
     (not directory), and uppercase `GPU`/`MALI` are absent.
   - Zone type variants: deleting `gpu_thermal`,
     `gpu0-thermal`, `gpu0_thermal` **survived**, as did
     deleting `soc_thermal`/`cpu_thermal`/`cpu0-*`; only
     `gpu-thermal`/`soc-thermal`/`cpu-thermal` ever occur.
     Two zones of the same type (first by number): sorting
     zones descending **survived**. A zone with no `type`
     file, junk-suffixed `thermal_zone1x`, leading-zero
     `thermal_zone007` (subject finding 3) and a selected
     zone whose `temp` is missing are absent; type files
     never carry trailing spaces (dropping the space trim
     **survived**).
   - Block overrides: ignoring the block's
     `soc_thermal_zone` **survived** (the named type is also
     the by-name winner); preferring the devfreq `load`
     over the block's load file **survived** (the block-load
     case's devfreq node has no `load`); a block load file
     that is missing, shadowing a working devfreq `load`,
     is never set up.
   - `hwMaxHz`: `available_frequencies` is ascending, so
     taking the *last* value instead of the maximum
     **survived**; unsorted lists, a malformed token
     truncating the scan, all-zero/negative lists falling
     back to `max_freq`, and garbage/negative `max_freq`
     are absent.
   Fix: two-candidate cases for each priority, one case per
   zone-type spelling, unsorted frequencies.

### Medium-low / low

4. **The gpu-block contract's weak half is pinned, its
   guards untested** (`:89-121`). `GpuBlockRefuses…` asserts
   `readGpuBlock` returns *true* when every field was
   refused — enshrining the subject review's "block read ≠
   block usable" conflation — while the rig's `nodesFor`
   ignores the return value entirely, so false-vs-empty is
   unobservable downstream. Raising the 1 MiB cap to 1 GiB
   **survived** (no oversize, at-cap, directory or FIFO
   device.json); accepting `/sysfoo` (prefix without the
   slash) **survived**; wrong-typed fields (number/object/
   array/null for `devfreq`/`thermal_zone`), duplicate keys,
   empty-string fields, `/sys` itself, `/sys//…`, `/sys/./…`
   and a trailing `..` component are absent, and the
   leftover-clearing case checks only `devfreq`, not the
   other three fields. Fix: cap and wrong-type cases, and
   decide the all-refused return deliberately rather than
   pinning it by accident.

5. **Reading, battery, system-line and storage edges**
   (`:193-300`).
   - `readGpu`/`readTempC`: dropping the `cur_freq > 0`
     gate **survived** (cur is never 0/negative/garbage/
     deleted-after-found); load garbage/empty/missing after
     a node was found, load exactly 0/100 from the devfreq
     file, negative temps, sub-degree truncation
     (999 → 0), missing temp file (only `""`) and
     `NothingThere`'s unasserted `loadFile`/`gpuTemp`/
     `socTemp` defaults are absent.
   - Battery: status `Full` (the seam's "charging, or
     full") — deleting it from Power **survived**;
     `Unknown`/`Not charging` statuses, no-status with the
     charger *offline*, two batteries, `present=0`, and
     voltage/current garbage or one-of-two are absent. The
     no-status case asserts `statusKnown == true`,
     enshrining the subject review's inference-as-read
     finding; `NoBattery` leaves `charging`/microvolts/
     microamps unasserted.
   - System lines: all-properties-empty is never read, and
     falling back to Android's `ro.serialno` when
     `ro.thimsy.serial` is absent **survived** (both are set
     in the one case); `ro.boot.serialno` is never set.
   - Storage: missing data dir with a present games drive
     (subject finding 5), a games *file*/symlink on another
     filesystem, and `writeBufferMounts` over files/
     symlinks/dotfiles (filtering to directories only
     **survived** — every entry is a folder) are absent; the
     missing-storage case does not assert `m[0].path`. The
     `/proc`-as-games-drive stand-in couples the case to
     the scratch dir not being on procfs and `/proc`
     existing, unstated.
   Fix: the named one-line cases; assert full default
   structs.

6. **Rig soft spots.** `put()` (`:42-48`) asserts `fopen`
   but not `fputs`/`fclose`, and `mkdirs` ignores every
   `mkdir` result, so a half-written fixture fails as a
   subject assertion elsewhere. `nodesFor` reuses the same
   tree across calls within a test, so fixture carry-over
   is load-bearing in two cases. The suite assumes symlink/
   FIFO/chmod support, a non-procfs `TMPDIR`, and (for the
   default-owner case) a non-root uid, none stated. No
   count floor exists for this suite (recurring theme,
   noted not re-filed): the registries test stops the file
   being dropped, but deleting a TEST shrinks CI green via
   platform.mk's summed total.

## Cleared

- Gpu block: all four fields read distinctly, non-`/sys/`
  and `..` and relative paths refused (both mutations
  killed), missing/bad-JSON/non-object/no-block all false
  with the block cleared.
- Discovery/readings: block devfreq/thermal zones honoured,
  missing block devfreq and missing named zone fall back to
  by-name, soc-before-cpu list order, `max_freq` fallback
  when no `available_frequencies`, no-load reads −1, load
  clamped both ends (mutation killed), Rockchip
  `45@…Hz` shape, millidegree truncation at 45.5/51.0.
- Battery: Power's supply chosen over Mains, voltage/current
  from that supply (negative current kept), Charging vs
  Discharging, no-status-plus-online-charger, no-battery
  −1/`statusKnown` false.
- OS line all four empty/non-empty shapes; system lines
  from the `ro.thimsy.*` properties with `securityPatch`
  empty; storage places same-filesystem/missing/equal
  omitted and other-filesystem included with headings;
  write-buffer data-first, name order, dot entries skipped,
  missing folder leaves the data partition.
- Board stop: model read, CRLF/trailing-space trim, second
  line ignored, 300-byte truncation to 127 pinned, empty/
  missing refused, group/other-writable file and folder
  modes refused (mode mutation killed), read-only file
  accepted, file and folder symlinks not followed,
  directory and FIFO refused without waiting, old
  `/run/thimsy/board-stop` place ignored.
- Wiring: registered once in `mk.d/deviceinfo.mk`, built
  and run sanitized in CI via `tests/run.sh`; no skips in
  the file; the three killed mutations above.

## Gaps

- No device run: real devfreq/thermal/power_supply shapes,
  driver probe timing and S04board's actual file are
  assessed from the code, headers and subject review, not
  observed on a unit. The seam cases proposed in finding 1
  would still be host-side.
- Mutations were 23 hand-picked ones, not a mutation-tool
  sweep; one further mutation (missing-data storage) could
  not be built cleanly and is claimed from reading only.
  Leak detection could not run in this VM, and the build
  needed the memory-guard floor lowered for a single
  `-j1` target.
- Whether a second uid is available to isolate the
  board-stop owner checks in CI, and whether the suite
  ever runs as root there, were not established.
