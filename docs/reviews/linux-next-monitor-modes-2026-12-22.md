# Adversarial review: `nano/platform/linux/MonitorModes.cpp`

Date: 2026-12-22 · Review #406 · Review only, no fixes
Reviewed at queue base `373eaef6` (432 lines). Blob `3ea3595b`
byte-identical at current linux-next tip `6ec58779c`, so findings stand
at tip. Evidence: full read plus `MonitorModes.h`, the seam
(`platform/seams/MonitorModes.h`, `MonitorModesSeam.cpp`), the caller
(`display/DisplayKms.cpp` pick/lit/panels), `NanoMonitorHolder.h` /
`NanoMonitorPolicy.h`, build wiring (`nano/build/sources.d/monitor-modes.txt`,
`tests/mk.d/monitor-modes.mk`), and host probes compiling this file with
the Holder and Policy under ASan+UBSan (fake Env scenarios, plus
`Env::real()` symlink/FIFO/strace probes). Deduped, cited not re-raised:
the Holder review's kept-mode marker, dual/uhd flip invisibility,
applying-window carry, reconnect-as-removal mechanism, void platform
failures, and lifecycle order; the Policy review's tolerance/native/key/
EDID/store defects; the `monitormodes_test.cpp` review's identity shapes,
unfailable fake Env, prop dialects, and SIGTERM edges; the Display
review's splash latches and card0-only output.

## Verdict

The Linux glue is the right shape: shared Holder/Policy behind the seam,
the platform supplying KMS modes, EDID identity, files, props, and the
re-splash ask, with one lock and a clean lock order into the Holder.
The defects are at the joins this file owns: what a monitor *is* when
its EDID is absent or transiently unreadable, what the files guarantee
across power loss and across processes, and which changes `pick()`
notices. None needs a crafted input; a monitor without an EDID, a
hotplug that enumerates modes before EDID, or a power cut at the wrong
rename is enough.

## Medium

### 1. Monitor identity collapses to `connector:none`, and EDID availability flaps it
`pick()` (`:258-270`) sets `id = "none"` whenever the EDID file is
unreadable or empty, so `uniqueId` is `HDMI-A-1:none` for *every*
EDID-less monitor on that connector — against the Holder contract that
another monitor has another id (`NanoMonitorHolder.h:55-56`). The
session file keys kept-until-unplugged modes by that id, and `panels()`
can only check the connector still reads `connected`, so swapping one
EDID-less monitor for another while a game runs (Nano exits at every
launch; the session file in `/run` survives) hands the new monitor the
old one's kept mode. Probe: session preload `HDMI-A-1:none
1280x720@60`, pick, clean exit, then a different mode list on the same
connector with no EDID picks the 720p mode as `held … user`. The
converse also bites: identity is recomputed from EDID *availability*
on every pick, so a transient empty/unreadable EDID (hotplug
enumeration, sysfs not ready at first splash) flips
`connector:key` ↔ `connector:none` ↔ `connector:<sha-prefix>`, and
each flip is a reconnect — which the Holder review (finding 4) showed
erases the session mode, ends a trial as "unplugged", and resets the
applying marker. Probe: keyless kept 720p, EDID appears on the next
pick, the following `list` command's `saveSessionLocked()` deletes the
session file, and when the EDID disappears again the kept mode is gone
(Auto at 1080p). A present-but-unparseable EDID at least gets a 64-bit
SHA-256 prefix (`:268`); an absent one gets no identity at all. Fix
shape: treat "EDID not yet readable" as unknown rather than a
different monitor (keep the last identity for the connector until
status says disconnected), and do not persist session modes under a
bare `none` id across Nano restarts — or key them additionally by the
mode list so a swap at least has to match.

### 2. `writeFile` is not durable, and its fixed `.tmp` follows symlinks
`RealEnv::writeFile` (`:108-131`) writes `path + ".tmp"`, fsyncs the
file, and renames — but never fsyncs the parent directory (strace
probe: `fsync` on the tmp fd, then `rename`, nothing after), and
`makeParent`'s mkdirs are not fsynced either. The Holder's contract
is "on disk once it returns (atomic)" (`NanoMonitorHolder.h:71`), and
two of the three files exist precisely for power loss: the running
marker (`:237`, header: "a crash, or the device's power") and the
store with its applying markers. A power cut after the rename can
lose the rename itself, so the next start settles as clean and keeps
the mode the marker was guarding, or reverts the store to its previous
contents. The tmp name is also fixed and opened
`O_CREAT|O_TRUNC` without `O_NOFOLLOW`: probe with
`store.tmp` pre-planted as a symlink to a victim file — `writeFile`
truncates and overwrites the victim with the store text, then renames
the symlink over `store`, leaving `store` itself a symlink to the
victim. Reachability is bounded by who can write
`/storage/.config/thimsy/display/` and `/run/thimsy/` (Nano's user;
`/run/thimsy` is root:nano 1775), so this is same-user integrity, not
privilege escalation — but a game or app running as Nano's user can
corrupt another config file through it, and two writers of the same
path share one tmp and can rename each other's partial contents.
Fix shape: `O_NOFOLLOW|O_EXCL` tmp with a unique suffix (or
`mkstemp` in the parent), fsync the parent directory after rename
(and after `removeFile` where the removal must stick).

### 3. No process owns the marker, the prop, or the session file
Correctness rests on exactly one home Nano ever running, and nothing
enforces or checks it: the running marker carries no pid/owner
(`:235-239`), `cleanExit()` unlinks it unconditionally (`:407`), an
unstarted `Output::panels()` clears the published prop and prunes the
session file (`:369-388`), and every `command()` rewrites the session
file from its in-memory map (`:335-337`, `:410-420`). Probe with two
`Output`s on one Env: the second pick while the first is alive reads
the marker as a crashed predecessor (unclean settle: Auto drops the
native step, 1440p → 1080p), the first's `cleanExit()` then removes
the second's marker, and a third start settles clean. Separately, an
unstarted second `Output::panels()` (no status file) clears
`sys.gammaos.display.monitor_mode` and deletes the session file under
the live holder; the live holder's next `list` resurrects the session
file from memory but never republishes the prop (publish dedupe,
Holder review finding 5), so the menu row and the held mode disagree
until an unrelated change. Today the supervisor's one-home guarantee
and "the overlay never splashes" (header) keep this latent; a wedged
Nano restarted without the old one fully reaped, or an overlay path
that reaches `DisplayKms::earlySplash`, crosses it. Fix shape: put
the pid (and start time) in the running marker and only settle/unlink
for a dead owner; gate the not-started `panels()` cleanup on the
marker being absent or dead-owned.

## Medium-low

### 4. `pick()` change detection omits preferred and native size
Reconnect is decided by `uniqueId` plus the listed mode list only
(`:271-279`); `atConnect` (the KMS preferred flag, `:254`) and
`nativeWidth/Height` (EDID preferred timing, `:265-266`) are rebuilt
into `m` every pick and then discarded when the list matches. Probe:
same key, same modes, EDID native changed 2560x1440 → 1920x1080 and
the preferred flag moved — `list` still reports `native 2560x1440`
and Auto still holds 1440p. In the field this needs the EDID or
preferred flag to change under a stable key and mode list (KVM EDID
emulation, monitor firmware, a same-model swap whose key fields
collide — Policy review finding 3), so it is narrower than finding
1, but the comparison should cover the whole `Monitor` it hands the
Holder, not two of its fields. (The dual/uhd half of this is the
Holder review's finding 2, deduped.)

### 5. `readFile` is unbounded and blocks on a FIFO, on the render thread
`RealEnv::readFile` (`:97-107`) appends until EOF with no size cap and
`fopen`s without `O_NONBLOCK` or a regular-file check. The sysfs
EDID/status reads are kernel-bounded, but the store, session, and
running files live in Nano-writable directories: a huge planted or
corrupt store/session file is read whole into memory in `pick()` /
`panels()` / `saveSessionLocked()` (the Policy review filed the
store parse as unbounded; this is the read in front of it), and a
FIFO planted at either path blocks the render thread's first pick
indefinitely (probe: `readFile` on a FIFO did not return within
2 s). Fix shape: open `O_RDONLY|O_NONBLOCK|O_CLOEXEC`, `fstat` and
require a regular file for the on-disk paths, cap each read at a
per-file bound (EDID a few KiB, store/session tens of KiB).

### 6. `tick()` forces a re-splash whenever the output is not lit
The only suppression is "already lit at the held mode" (`:349-350`);
if Nano is on the panels (`lit_ == false`) any Holder apply — `auto`,
`forget`, `revert`, a trial timer — makes `tick()` return true, and
the seam (`MonitorModesSeam.cpp:48-59`) releases and re-acquires the
display. Probe: pick, lit, `panels()` with the connector still
connected, `auto` command, `tick()` returns true. When the route is
genuinely the panels (Docked off) that is a pointless blank-and-
resplash of the panels and a trial that cannot verify; when the
splash merely failed to light the output it is a retry. `Output`
cannot tell the two apart — it has no route/lit-target input beyond
the bool — so the decision is made blind. Fix shape: pass the route
(or "output is the target") into `lit()`/`tick()`, and only re-splash
for an apply when the output is the current target; otherwise leave
`applyAsked` pending for the next output splash.

## Low

- **Connector string is trusted into paths and the session format.**
  `edidPath`/`statusPath` (`:52-54`) interpolate the connector
  unsanitized (`../../etc` yields `/sys/class/drm/card0-../../etc/edid`),
  `panels()` recovers the connector as the text before the first `:`
  (`:366`), and `formatSession` silently drops ids containing
  whitespace (`:59`). Today's connector comes from the session route
  and is matched against the KMS connector list before `pick()` runs
  (`DisplayKms.cpp:109`), so this is a latent contract, not a live
  hole; `card0` is likewise hard-coded consistently with
  `DisplayKms` opening `/dev/dri/card0` only.
- **SIGTERM is the only orderly end.** `removeAtTerm` (`:133-148`)
  leaves the marker if SIGTERM already has a handler or is ignored,
  and a handler installed later silently replaces `onTerm`; SIGINT/
  SIGHUP/SIGKILL all read as crashes at the next start. The session's
  ladder is SIGTERM-first, so this is mostly the wedged-Nano case
  (where unclean is arguably right), but the ignored/handler case
  logs once and then drops applying modes on every orderly stop.
- **`mainCommand` prefix and error passthrough** (`:303`, `:307`):
  any args starting `try panel` answer `trial panel 15` on session
  Ok, and session error text is forwarded verbatim (a newline in it
  forges answer lines). Filed as unpresented shapes in the
  `monitormodes_test` review (finding 5); the session validates args
  before Ok today.
- **EDID is re-read and re-parsed on every pick** (`:261-268`),
  including a SHA-256 of the whole EDID for keyless monitors, even
  when nothing changed. Splash-frequency only; noted for the
  identity caching fix in finding 1.
- **`command()`/`mainCommand()` dereference `out` unchecked**
  (`:303-337`); the seam always passes one. `exactHz` extremes
  (0 Hz, 4.3×10¹² Hz from a max clock over 1×1 totals, probe) are
  the Policy review's finding 9, deduped — kernel modeinfo is sane.

## Checked / cleared

Mode filtering and index mapping: interlaced/doublescan and unlisted
sizes are dropped, `drmIndex_` maps Holder indexes back to connector
indexes correctly even when unlisted modes shift between picks, and
`atConnect` is the first *listed* preferred mode. Locking: `pick`/
`lit`/`panels` take `mu_` then the Holder's lock; `command`/`tick`
call the Holder without `mu_` and only then take it for
`saveSessionLocked`/`heldIndex`, and Holder platform callbacks
(`apply` atomic, props, files) never take `mu_` — no inversion, and
the trial wait does not hold `mu_`. `writeFile` handles partial
writes and `EINTR`, fsyncs before rename, unlinks the tmp on failure;
`onTerm` is async-signal-safe, unlinks before restoring the default
action, and a second SIGTERM is harmless (the test suite's race case).
`uhd()` matches Android's `getBoolean` spellings; `dual()` requires
both the mode prop and the session's cap. Session text: strict
two-token lines, junk rejected, duplicates last-wins, whitespace ids
never written. `HolderPlatform`/`Holder` destruction order is correct
(holder before platform), the leaked singleton plus `atexit`
`cleanExit` is deliberate, and `tick()`'s same-mode suppression avoids
blanking the monitor for a no-op apply. Build wiring: Linux-only TU
plus seam in `sources.d/monitor-modes.txt`, firmware/host twins behind
the same seam, test binary links exactly this file with the shared
Holder/Policy.

## Refactors, in leverage order

1. **Give identity a lifecycle**: cache the connector's identity,
   distinguish EDID-unknown from EDID-absent, and stop persisting
   `none` session modes across restarts (finding 1); compare the
   whole `Monitor` for reconnect (finding 4).
2. **Make the files honest**: unique `O_NOFOLLOW` tmp, parent-dir
   fsync after rename/remove, bounded regular-file reads
   (findings 2, 5).
3. **Own the marker**: pid-bearing running marker, dead-owner checks
   before settle/cleanup/unlink (finding 3).
4. **Route-aware apply**: `tick()` re-splashes only when the output
   is the target (finding 6).

## Gaps

Static review plus host probes; no device run, no KMS/sysfs on real
hardware, so EDID-availability timing at hotplug (finding 1) and
rename durability on the device's `/storage` filesystem (finding 2)
are by construction and probe, not observed on device. Whether the
supervisor can ever overlap two home Nanos (finding 3) was not
established from the session code. The existing suite was not re-run
(the `monitormodes_test` review built it 16/16 at the same base; this
file is byte-identical at tip). Sibling files `MonitorModes.h`,
`MonitorModesSeam.cpp`, and the firmware/host twins are separate
queue entries.
