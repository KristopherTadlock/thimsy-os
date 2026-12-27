# Adversarial review: `nano/NanoMenu.cpp` (6,566 lines)

Reviewed 2026-12-22 at queue base `373eaef6`; current `linux-next`
`9139adde` changes this file +8/−2 (canvas-turn argument, shader preset
watch) and affects no finding. PR #164 (remove/drastic-runner, unmerged)
deletes most of the Drastic QR slice (`:1701-3265`); findings there are
marked, and the rest survive it. Read in full in four ranges,
callers/build wiring/guards checked, deduped against PR #160 (overlay
SF-wait HIGH, detached-lifetime, plain-bool flags, identity-by-title
predicate, property-input trust not re-reported). Review only; no fixes.

## Usage / architecture verdict

This is the process spine: `readyToRunSetup()` display bring-up,
`threadLoop()` (1376–6433, ~5,057 lines — one function) containing
Drastic/libretro Quick Resume, overlay/CC park, frame pacing, idle-skip,
render dispatch, the ~0.5 s housekeeping tick, and exit teardown, plus
`idleWait`/`paceWait`. `[core]` (`nano/build/sources.txt:33`), compiled
into firmware, Linux, and host; exactly one `NanoMenu` per process,
home and resident overlay coordinating through props/files/wakelock by
choreography, not ownership. Platform leakage is the file's defining
trait: dozens of property sites, `/data/system` + `/sdcard` roots,
`system("cmd …")`, SurfaceComposerClient binder calls, lights-HAL work,
FIFO-80/mlock/scudo policy — all in shared code, against a handful of
`Cap::`/`nanoplat::`/`nanoseam::` calls. Linux/host work by emulating
Android (compat props, `/data` aliasing, shell gate, inert stubs), so
failures are silent and every new platform must re-audit firmware
housekeeping to learn what is load-bearing. Seams that exist (Boot QR
readiness, Power brightness, overlay layer) are used well; findings are
where they were bypassed. Three hand-rolled loops (QR, fallback, main)
and 43 function-local statics in the tail alone: state teardown and
tests cannot see. No unit test compiles this file.

## High

**H1. QR preview dlopens a user core and parses ROM/state as root;
only frame 1 is guarded, no watchdog, crash loops forever** (`:3536`,
`:3544`, `:3826`, `:3869`, `:3941`, `:4105`; `LibretroRunner.cpp:185,313,583`).
`runner.init()` dlopens the core and `retro_unserialize`s the cached
state in `gammaos-nano` (root). The sigsetjmp guard covers only the
first `retro_run()`; init, later frames, and save are unguarded, and
the render watchdog arms only at main-loop entry (`:4129`), after QR.
A core hanging/faulting in load/unserialize/frame N freezes or kills
the panel with no recovery, and `qr_prepared` is cleared only on
cancel/invalid prime, so a crash respawns into the same preview — boot
crash-loop, never reaching home (the Drastic path has a chain
loop-breaker; libretro QR has none). Trust boundary: core/ROM/state
that normally run in RetroArch's sandbox execute/parse at root.
Adjacent: `readFile` allocates `st_size` unbounded under `mlockall`.
Linux is safe only because `quickResumePreview()==false`.

## Medium-high

**MH1. CC summon strands `drop_input=1` when CC cannot activate**
(`:4254-4257`, `:4528-4538`). The all-apps key toggles force-visible
and sets `drop_input=1` without checking CC enabled (default off),
`Cap::ControlCenter`, secondary display, or `app_launched`; teardown
clears force-visible but never restores `drop_input`. On a
single-screen/CC-disabled device one press during a game globally
kills foreground input, toggle-off is unreachable, no on-screen cause.

**MH2. Stale-cache core fallback runs the wrong core, then overwrites
state/SRAM** (`:3482-3493`, `:3826-3827`). If the expected cached core
is absent, the first `.so` in readdir order is used with the current
ROM + auto-state, and handoff serializes that wrong core's
state/SRAM over `.state.auto`/`.srm` — the files RetroArch auto-loads
with the correct core. ROM pick is last-non-filtered-entry-wins with
no `S_ISREG`, so extra files silently demote to fallback splash.

**MH3. Drastic QR ignores the Quick Resume off switch** (`:602`,
`:1600`, `:1747`; deleted by #164). Prime+smoke only; toggle doesn't
clear `qr_prepared`; APK route resumes every boot despite off.

**MH4. Drastic splash hands off unconditionally on timeout, no
cancel** (`:1848`, `:2068-2099`; #164). Gate never satisfied → loop
expires → launches with unreadable ROM, the failure the gate exists to
prevent; no `exitPending`/BACK check; 2400 frames ≈ 80 s, not ~40 s.

## Medium

- **QR state snapshot races launch, in-place `O_TRUNC`, unchecked**
  (`:3818`, `:3826-3827`): `doLaunch` precedes save by design, no
  completion signal, no temp+rename/fsync, returns ignored — torn/
  empty `.state.auto`, power loss destroys previous good state.
- **QR launch handshake incomplete** (`:3558`, `:3816`, `:3953`,
  `:4097`): long ROM path prop-only (92-char silent failure the
  `romPath()` file exists to avoid), `launch_app` never set so
  RetroArch settings sync is skipped every QR boot. `commitLaunch`
  gathers writes but doesn't own tuple completeness.
- **Partial-init failure strands a zombie** (`:506-513`, `:623`,
  `:718`, `:1119-1142`): setup failure exits only if typec started;
  QR fast-path skips typec, so EGL/DRM failure leaves a process
  holding DRM master/input grabs, init never restarts, watchdog not
  yet armed. Dark panel, force-reboot only.
- **SF surface creation unchecked** (`:1172-1226`): null control
  deref; null EGL config → `EGL_NO_SURFACE`, unchecked make-current,
  uninitialized `w/h`, `NO_ERROR` — renders into nothing, heartbeat
  bumps, watchdog never fires. `resizeFlingerSurface()` does it right.
  Dead `initSurfaceFlingerPath()` (`:256-339`, no caller) is a second
  copy with the same bugs — delete it.
- **Non-launch exits run launch teardown** (`:6238`, `:6285-6359`):
  bootanim-exit/binder-death/host-quit still grab all pads, clear
  `menu_active`, wait up to 10 s for an app that isn't coming.
  Headless main works around it; Linux/Android mains don't.
- **Periodic rescan keyed to `mXmbSystems[0]`** (`:5948`, `:5994`,
  `:6113-6116`): disabled first system disables rescan forever;
  guard-rejected first system rescans continuously while storage is
  distressed.
- **Drastic preview: no watchdog/timeout, input leaks to Android,
  progress rewound** (`:1519`, `:2369`, `:2549`, `:3042`; #164):
  ungrabbed evdev doesn't stop InputReader; playable preview never
  autosaves, handoff force-loads slot 9 over it; indefinite session
  exit persists nothing.

## Medium-low

- `SCHED_FIFO 80` + nice −20 for every instance (`:1426-1441`):
  parked overlay and SF home preempt SurfaceFlinger, contradicting
  the overlay's own FIFO-2 policy; Linux log claims success unchecked.
- Startup brightness HAL thread duplicates/diverges from Power seam
  (`:946-1029`): first panel only, HIDL `getService()` blocks past
  the 5 s cap, applies stale startup value over user changes;
  `mMaxBrightness==0` → black.
- Linux overlay consumes `xmb_return_*` the respawning home needs
  (`:1686-1727`, legacy XMB mode only).
- Storage-gate timeout counts paused time; fallback splash has no
  cancel/exit check (`:3758-3775`, `:4016-4076`).
- Boot-brightness confirmation forks `settings get` every 2 s forever
  (`:5665-5693`), detached `this` capture, no cap/backoff.
- Screen-off state: two diverged static-flag branches, no teardown
  ownership, named wakelock can block suspend or be stolen by a
  respawning process (`:5230-5360`).
- `direct_test` prop loads unbounded WAV synchronously on render
  thread (`:5570-5578`; privileged setter is the mitigant).
- BG-scan publish ordering can clobber a respawn → concurrent scans
  (`:5941-6042`); merge sets scan-done on incomplete data.
- ROM-cache writer detached, non-atomic `O_TRUNC`, concurrent
  writers splice (`:6057-6070`); tmp+rename pattern exists nearby.
- Apps refresh overwrites any level titled "Applications"
  (`:5773`, extends NanoMenu.h identity finding to destructive
  action); serial consumed before load succeeds, no retry.
- Drastic slice tail (#164): SYN_DROPPED/disconnect input desync, no
  touch in preview, chain guard misses APK route, intent restore
  truncates/stale-file launch, max clocks not restored on `_exit`,
  smoke mode unexitable, unthrottled logging.

## Low

QR input mapping bypasses shared stack (axis range assumptions,
touchscreen as stick, hotplug stuck buttons); rotate-disable leaves
stale self-rotation; cancel leaves stale launch record; `paceWait`
busy-spins on hotplug; `mDisplayDirty` clobber in merge;
secondary-display reassert overrides intentional state every tick;
saturation `system()` in [core], failure never retried; tuning props
read once into statics; return game index unclamped.

## Refactors, in leverage order

1. QR preview in a sandboxed helper process (or at minimum watchdog +
   loop-breaker + guard every core call); never dlopen user code as
   root in the home.
2. `ExitReason` + teardown plan; screen-off controller owning
   wakelock/clocks/BT with teardown release.
3. One preview/park loop primitive (heartbeat, cancel, input seam,
   pacing) instead of three hand-rolled loops; `commitLaunch` owns
   handshake completeness.
4. Priority by presentation mode; startup failure ⇒ exit,
   unconditional; delete dead SF path.
5. Extract 0.5 s tick into named housekeeping ticks with platform
   seams; scan model with attempt-time/generation/tmp+rename writer.
6. If #164 lands, delete Drastic QR rather than refactor it; libretro
   QR entry is the model to keep.

## Checked and cleared

Overlay QR guards, zip-ROM mismatch, `app_drawn` timeout, CC
reconciliation while active, parked prop-wait, occlusion guard,
firmware prop contexts denying appdomain set, `drmTakeSize` bounds,
parked wake fd, per-instance startup clears, home/overlay XOR races,
triple-buffer/fence discipline, hotplug outside fd iteration,
idleWait/FrameFlag ordering, pacing/idle math clamps, serial-cached
prop reads, teardown ordering, saturation int validation (no shell
injection), scan acceptance guards.

## Gaps

No device/host run, no code executed; conclusions from code at
`373eaef6` plus caller/compat/seam cross-checks. Prop-setter trust
and secondary-display intent stated as conditionals.
