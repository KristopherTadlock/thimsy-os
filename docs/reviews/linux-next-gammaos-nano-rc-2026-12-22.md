# Adversarial review: `nano/gammaos-nano.rc`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (501 lines, 16 services, 30 actions).
At current linux-next tip `3f3bc53d` the file is 494 lines: the
DraStic `park_restart` trigger and its half of the dosleep comment are
gone, nothing else changed, so the findings stand at tip unless noted.
PR #164 does not touch the file.

Deduped against PR #160: the `NanoScrapeQueue`/`NanoScrapeWorker`
reviews (scrape token/queue semantics — cited, not re-raised), the
`nano-rescue` and `test_nano_rescue` reviews (rescue behaviour and its
rc pins), the `NanoAndroid.bp` review (service binaries and their
installation), and the prompt review's permissive-SELinux note for
`sys.gammaos.prompt.*`. This file is the init wiring itself: service
privilege, trigger identity, and what is (and is not) cleaned up when
a Nano stops.

Evidence: file read in full at base, tip diffed; consumers and
neighbours read (`nano/Android.bp` `init_rc`/`required`,
`patches/thimsy/0015-system-core.patch` property contexts and
`set_prop` rules, `nano/platform/firmware/Updater.cpp` prestage
writer, the rc-pinning tests `test_dual_focus.py`,
`test_screen_timeout.py`, `test_nano_rescue.py`, `linux/tests/
test_rcs.py`). Static review only: relay resources were red (image
build running), so nothing was built, booted, or run on a device;
init semantics below are Android init's documented behaviour
(property triggers fire on change, a non-`oneshot` service is
restarted by init when it exits, `start` on a running service is a
no-op, a failed command in an action is logged and the action
continues).

## Verdict

The centre is right and unusually well explained: every service and
trigger carries the device story that forced it, the DRM-home XOR
overlay handoff is gated on the home actually being stopped, the
stopped-cleanup triggers clear the holds a dead Nano would otherwise
leave up, the scrape service is deprioritised and killable, and
`Android.bp`'s `required` list installs every binary and script the
rc names. The weaknesses are at the edges the comments don't reach:
two latching triggers that can never fire twice in a boot, a respawn
trigger that makes the overlay unstoppable and ungated, privilege
granted in bulk to both Nano instances and to every helper script,
identity by enumeration index (`rfkill0`, `event0`–`event9`), and
cleanup that covers the holds someone remembered while `fixedperf`
and `sys.usb.adb.disabled` are left to whoever set them last.

## Medium-high

### 1. `prestage` and `fixedperf` latch: no reset, so no second fire in a boot

Property triggers fire on change. `dosleep`/`dowake`/`park_restart`
reset their prop inside the trigger (`:410-424`) precisely so the
next request is a fresh edge. Two triggers don't:

- `sys.gammaos.ota.prestage=1` (`:136-137`) starts `gammaos-ota` and
  nothing in the tree ever sets `prestage` back (the only writer,
  `Updater.cpp:75`, sets `1`; it clears `staged`, not `prestage`).
  If the flasher fails to stage, is cancelled, or Nano returns to
  the home and the user retries the update in the same boot, setting
  `prestage=1` again is not a change, init does not re-fire, and the
  themed update silently never starts until reboot. The same latch
  means a `gammaos-ota` that died while staging leaves Nano waiting
  on a `staged` that will never come, with no rc-side recovery.
- `sys.gammaos.nano.fixedperf` (`:381-385`) has the mirror shape on
  cleanup: neither stopped trigger (`:269-290`) clears it, so a Nano
  that dies (or is stopped) with `fixedperf=1` leaves
  `set-fixed-performance-mode-enabled true` applied — the SoC pinned
  at fixed performance, with the thermal and battery cost, until
  some later Nano happens to set `0` or the device reboots. The
  stopped triggers carefully clear `screen_hold`, `own_timeout`,
  `adb_usb_pause`, touch/mouse holds and the write buffer; fixedperf
  is the one platform state with no owner after death.

### 2. The overlay respawn trigger defeats stopping it, and is ungated

`gammaos-nano-overlay` is not `oneshot`, so init already restarts it
when it crashes (the file says so itself at `:282`). The
`init.svc.gammaos-nano-overlay=stopped` trigger (`:145-149`) therefore
only adds one case: an intentional stop. While
`persist.gammaos.nano.overlay=1` and `overlay_ran=1` — the normal
state for the whole session — `stop gammaos-nano-overlay` (debugging,
a settings toggle that stops rather than flips the persist prop, a
shutdown sequence stopping services) is immediately undone by the
trigger, which also forces `overlay_wallpaper=1` and
`show_overlay=1`, raising the home over whatever the stop was for.
Unlike the start trigger (`:121`) it has no `minimal_boot` gate, so
it also fires in a boot where nano mode never engaged if the two
props survive from an earlier state. And it bypasses init's own
restart backoff: a crash loop that init would eventually give up on
(`stopped`) is restarted by the trigger with no delay or count.

`nano-rescue` (`:327-342`) has the softer version: started once on
`boot_completed && minimal_boot && overlay=1`, never stopped by any
trigger, so turning the overlay off (or leaving nano mode) mid-boot
leaves the rescue resident, root, `KILL`-capable and watching a
heartbeat that will never come; only a reboot or manual stop ends it.

### 3. Privilege is granted in bulk, to both instances and every helper

- Home and overlay both run `user root` with
  `SYS_ADMIN SYS_PTRACE SYS_CHROOT DAC_OVERRIDE DAC_READ_SEARCH CHOWN
  FOWNER SYS_RESOURCE IPC_LOCK BLOCK_SUSPEND SYS_NICE`, eleven
  supplementary groups including `everybody`, `external_storage`,
  `sdcard_rw` and `inet`, `ioprio rt 0`, `rlimit rtprio 99`,
  `rlimit memlock` 512 MiB and `task_profiles MaxPerformance`
  (`:43-54`, `:72-80`). The header justifies each cap for the home
  (nsenter, cache migration, wakelock); the overlay's comment claims
  "same caps/groups/domain as the home service" (`:71`) but the list
  differs (`KILL` added) and no line says which of the home's caps
  the resident overlay actually needs — it does not do the
  bootstrap-namespace `nsenter` trick or the cache migration, yet
  holds `SYS_ADMIN`+`SYS_PTRACE`+`SYS_CHROOT` for the whole session,
  beside every game. Two instances × 512 MiB memlock plus rescue's
  128 MiB is also a standing locked-memory allowance of over 1 GiB
  on the 1–2 GB devices this targets.
- Every helper script and one-liner runs `seclabel u:r:su:s0` as root
  (`nano-ce-unlock`, `nano-pmdown`, `joypad_uevent_fixup`,
  `nano-typec-guard`, `thimsy-dexopt`, both `fixedperf` services,
  both sleep/wake `sh -c` services, both `seedrng` services):
  nine services in the permissive domain, including ones whose whole
  job is `cmd power …` or injecting one keyevent. A bug or a
  writable-path surprise in any of the five shell scripts is
  unconfined root, and the rc gives no hint which of them were tried
  in a narrower domain first.
- `nano-powerwatch` (`:483-488`) is root + `SYS_BOOT` + `input`,
  started `on late-init` in every boot mode that reaches late-init
  (not gated on `minimal_boot`), with no `disabled`, no `oneshot`
  and no class: init restarts it if it dies, and nothing in the rc
  can turn it off for a normal-Android boot.
- The scrape service is the honourable exception (deprioritised,
  `oom_score_adjust 800`) but still root with `DAC_OVERRIDE` +
  `DAC_READ_SEARCH` and the storage groups (`:434-443`) for a
  network-facing parser of remote metadata.

### 4. Identity by enumeration index: `rfkill0` and `event0`–`event9`

- The Bluetooth rfkill fix (`:169-173`) hard-codes
  `/sys/class/rfkill/rfkill0/state`. rfkill indices are assigned in
  probe order: on hardware where Wi-Fi (or anything else) registers
  first, this chowns and `chmod 0664`s the wrong radio's state node
  — giving the `bluetooth` group write access to it — while the BT
  node keeps the ownership the comment says breaks the HAL. Nothing
  checks the node's `name`/`type` before or after. The trigger also
  fires exactly once, on the `minimal_boot=1` edge: if the node
  still does not exist then (the very race the comment describes,
  one step later), `chown`/`chmod` fail, init logs and continues,
  and there is no retry trigger.
- The input uevent re-emit (`:210-231`) writes `add` to
  `event0`–`event9` twice (apexd `activated` and `ready`). A joypad
  that enumerates as `event10` or later — plausible on the docked /
  BT-controller setups this project supports — is never re-emitted,
  and the ten writes re-add every other input device (touchscreen,
  keys, sensors-as-input) whether or not its uevent was dropped,
  with ueventd recreating nodes under whoever has them open. The
  comment's own history (the fixup service below exists because a
  single write raced registration) shows the index list is a guess
  about one device's enumeration, written as a constant.

### 5. Trigger authority is one property type for everything

All `sys.gammaos.*` and `persist.gammaos.*` props share
`persist_gammaos_prop` (0015 patch, property_contexts), and the
setters include `bootanim` (Nano), `system_app`, `platform_app`,
bluetooth and, on userdebug/eng, `shell`. So any system app — not
just Nano — can set `sys.gammaos.nano.dosleep=1` (sleep the device),
`park_restart=1` (restart the home; base only, gone at tip),
`fixedperf`, `scrape_run` (start the root scraper),
`adb_usb_pause` (disable adbd's USB side) or flip
`persist.gammaos.nano.overlay`. The rc triggers check no other
condition: `dosleep`, `fixedperf`, `scrape_run`, `adb_usb_pause` and
`ota.prestage` have no `minimal_boot` gate, so they fire in a normal
Android boot too, where the comments say several of them "never
fire". (`sys.gammaos.ota.*` at least has its own type,
`gammaosota_prop`; the prompt props got exact-match types and
neverallows in the same patch, which shows the finer split is
available when someone asks for it.) On the RG Cube's permissive
SELinux this is wider still, but that half is already filed; the
enforcing-build half — one type, many setters, ungated triggers —
is this file's.

## Medium

- **`adb_usb_pause` clobbers a shared prop.** `:499-501` maps the
  pause directly onto `sys.usb.adb.disabled` with no reference
  counting or save/restore: `adb_usb_pause=0` (including from either
  stopped trigger) re-enables adbd's USB side even if the user or
  another component disabled it, and `=1` disables it under a
  session that wanted it. Two Nano instances plus init all write the
  same two props; the comment's "the holder re-asserts within a
  tick" covers the pause, not the disabled state it drives.
- **Bluetooth profile props are set once, never restored, and may be
  too late.** `:159-167` sets eight `bluetooth.profile.*.enabled`
  props on the `minimal_boot` edge. They are read at BT-stack init;
  if the stack already started (BT on before `minimal_boot`, or a
  stack restart that re-reads only some), nothing here restarts it
  or re-applies. And within the boot there is no path back: leaving
  nano mode without rebooting keeps PBAP/MAP/SAP/OPP/PAN/HID-device/
  ASHA disabled in what is now normal Android, contradicting the
  comment's "NORMAL Android keeps every profile" for any boot that
  was ever in nano mode.
- **Defaulting the overlay on trusts prop-load ordering.** The
  empty-match defaults (`:96-108`) write persist props if unset at
  the `minimal_boot` edge. The comment asserts persisted props load
  before `minimal_boot` is set; if that ordering ever inverts (a
  slower /data, `minimal_boot` raised earlier), an explicit user
  `overlay=0` not yet loaded reads as unset and is overwritten with
  `1` in `/data/property` — the user's choice destroyed, not just
  ignored for one boot. Nothing in the rc can check; the ordering
  claim is the whole guard.
- **`scrape_run=*` fires on any value, including clearing it.**
  `:446-447`: setting the token to empty or `0` starts the scraper
  (which then finds no queue — filed on the worker side), and a
  token set while a scrape is already running is a no-op `start`,
  so the rc offers no queueing; correctness rests entirely on the
  home's token discipline.
- **Boot-mode coverage of the seed.** `nano-seedrng-load` runs only
  for `ro.bootmode=normal` and `unknown` (`:458-462`). Any other
  mode that still reaches early-init and starts BoringSSL consumers
  (factory, recovery-adjacent, vendor modes) gets the two-second
  block the comment exists to remove; and `exec_start` blocks
  early-init on the load, so a slow or corrupt seed file stalls the
  whole boot at its first action with no timeout in the rc.
- **Unconditional boot_completed work.** `:256-259` starts
  `nano-seedrng-save`, `joypad_uevent_fixup` and `thimsy-dexopt` in
  every boot, nano mode or not; dexopt in particular is a
  storage-and-CPU-heavy one-shot the rc fires even for a user who
  booted normal Android to avoid exactly that. `joypad_uevent_fixup`
  is started from three triggers (`apexd ready`, home `running`,
  `boot_completed`); as a `oneshot`, overlapping starts collapse to
  one run, so the "retry" the comments describe is really "whichever
  trigger fires first after the previous run exited".
- **Shutdown actions are device assumptions.** `on shutdown`
  (`:491-497`) stops `wificond` and `gpsd` by name (absent on other
  hardware — logged, harmless, but also unguarded if a future device
  names something else `gpsd`), then `exec`s the seed save, blocking
  shutdown on it. Combined with finding 2, a shutdown that stops the
  overlay can also restart it.
- **`/dev/nano` is world-traversable.** `mkdir /dev/nano 0755 root
  graphics` (`:323-324`): every app can traverse the rescue
  heartbeat directory; whatever protection exists is per-file modes
  inside, set by the writers, not by this rc.
- **Duplicate trigger blocks, stale comments.** Two
  `on property:sys.gammaos.minimal_boot=1` actions, two
  `apexd.status=ready`, two `boot_completed` actions — init runs
  them all in parse order, but the file reads as if each trigger
  were unique, and reordering blocks silently reorders side effects
  (BT profile props vs rfkill/ce-unlock/pmdown). The rfkill comment
  (`:57-65`) sits above the overlay service, ~100 lines from its
  trigger; the overlay comment still says "gated on
  sys.boot_completed" (`:70`) although the start trigger is the
  app-launch handoff; "same caps" (`:71`) is not true (`KILL`).
- **No rc-level test.** The pins that exist are substring checks in
  feature tests (`test_screen_timeout.py` stopped lines,
  `test_dual_focus.py` service blocks, `test_nano_rescue.py` rescue
  lines, `test_rcs.py` dirty-bytes lines). Nothing parses the rc as
  init does, so a typo'd option, a trigger on a misspelled prop, a
  service naming a binary `Android.bp` doesn't install, or a
  duplicate service name is caught only at boot on a device — init
  logs and continues past most of them. (`check_charger_rc.py`
  shows the project already writes such parsers for other rc files.)

## Cleared

- DRM-home XOR overlay: the four-condition start trigger
  (`app_launched && home stopped && overlay=1 && minimal_boot`)
  really does wait for the home to release DRM master, and the
  default-on empty-match trick does not override an explicit persist
  value as long as the load ordering holds.
- Stopped-cleanup coverage for screen/touch/mouse holds,
  `own_timeout`, `adb_usb_pause` and the write buffer, including the
  `restarting` variant for a crashed overlay.
- Every binary/script named by a service is in `Android.bp`'s
  `required` list (or is a platform binary: `cmd`, `sh`), and the rc
  itself is installed via `init_rc`.
- Scrape service deprioritisation (`priority 10`, `ioprio be 7`,
  `ServiceCapacityLow LowIoPriority`, `oom_score_adjust 800`) and
  the dirty-bytes values matching `NanoWriteBufferCap.h`'s idle cap
  (pinned by `test_rcs.py`).
- `dosleep`/`dowake` self-resetting triggers; `park_restart`
  likewise (base only).

## Refactors, in leverage order

1. Reset `prestage` in its trigger (or have the flasher clear it on
   every exit path) and clear `fixedperf` in both stopped triggers;
   audit every `sys.gammaos.*` trigger for "fires twice" and
   "owner died" the way `dosleep` already does.
2. Gate the overlay respawn on `minimal_boot` and on an explicit
   "should be running" prop the stop path can clear, or drop the
   trigger and rely on init's restart plus a watchdog; give
   `nano-rescue` a stop trigger when overlay/minimal_boot goes away.
3. Split the overlay's caps/groups from the home's by what it
   actually calls, and move the nine `su`-domain helpers into
   narrower domains (or document per-service why `su` is required).
4. Identify rfkill and input devices by name/type (a tiny helper
   script, as `nano-pmdown.sh` already globs) instead of index, with
   a retry trigger if the node is absent at `minimal_boot`.
5. Give the sleep/perf/scrape/adb triggers their own property types
   (as `ota` and `prompt` already have) and/or `minimal_boot` gates,
   so "never fires in normal Android" is enforced, not commented.
6. One `check_nano_rc.py` in the style of `check_charger_rc.py`:
   parse services/triggers, every binary installed, every trigger
   prop spelled as its writers spell it, no duplicate service names,
   resets present for edge triggers.

## Gaps

Static review only (see Evidence); no device boot, so init's exact
restart/backoff timing, whether property triggers are processed
during shutdown, rfkill/input enumeration on the supported devices,
and BT-stack prop read timing are assessed from documented init
behaviour and the file's own comments, not observed. The five helper
scripts and `nano-seedrng`/`nano-powerwatch` binaries are separate
queue files and were not reviewed here; findings about them are
about their rc wiring only. Tip assessed by diff, not re-run.
