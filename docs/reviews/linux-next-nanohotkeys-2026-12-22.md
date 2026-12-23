# Adversarial review: `nano/NanoHotkeys.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (857 lines). Current linux-next tip
`b7f38abd7` grows the file to 1,004 lines (padmerge56 multitap passes,
player-slot pad names, multiple launch roots, fail-closed path variables);
PR #164 (`af0ddc04`) leaves it byte-identical to base, so the findings
below survive #164. Where tip already fixes a base finding it is marked
**fixed at tip**; the rest stand at tip as far as the diff shows.

Deduped against the `chords_test.cpp` and `Router.cpp`/`router_lease_test.cpp`
reviews (chord timing, menu-close arming, axis desync, lease transitions —
this file does none of that; it is the provisioning orchestrator behind the
profiles), the `NanoProvisionFile.cpp` review (duplicate keys, XML line
model, changed-meanwhile identity, success-without-usable-file, lock-file
ownership — cited where this file has a sibling, not re-raised), the
`NanoDolphinWii_test.cpp` review (lint/mapping false confidence), and the
main review's same-uid property critical (the launch mark below is a
consequence of that surface, not a re-raise).

Evidence: full read of the file, `NanoHotkeys.h`, `NanoHotkeysRun.cpp`,
`NanoHotkeyCombo.h`, `NanoTriggerPins.h`, HOTKEYS.md's provisioning
section, and the three fixture suites' test names
(`provision_test.cpp`, `first_game_test.cpp`, `ra_combo_test.cpp`).
No build or device run: a local execution-risk check on the checkout
barred compiling or testing its content, so this is static review plus
connector-read text at the exact base/tip blobs.

## Verdict

The seam shape is right — `Host` carries running emulators, RetroArch's
files, profile folders and the Android-steps gate, so the same
orchestrator runs on firmware and Linux and in host tests — and several
guards are genuinely careful (lock held across a run, running set
refreshed before the Android steps, launch rules kept to private files,
move-link targets allow-listed, combo marker kept on failure). The
weaknesses are identity and snapshot discipline: "is it running" is three
different answers depending on the step, the running set goes stale
inside the run it protects, the launch mark holds one app, and the
profile loader trusts size, id and shape completely. It is also a god
file: profile loading, RetroArch combo/MAME/core-options, shader copying,
trigger pins, Dolphin layouts, arcade remap and path relocation, with
Android literals (`/storage/emulated/0`, `/data/data/...`, package names,
properties, `/proc`, `linux/input.h`) throughout the shared core.

## Medium-high

### 1. "RetroArch is running" has three answers; two steps only know one package

`raComboSyncLocked` checks every package the retroarch profile names
(`:140-142`, defaulting to `com.retroarch.aarch64`, `com.retroarch`,
`com.retroarch.ra32`). But `mameProfilesOnce` (`:257`),
`coreOptionsIfUnset` (`:273`) and `arcadeRemapWith` (`:729`) hardcode
`com.retroarch.aarch64` only. With the `com.retroarch` or `ra32` build
running — both are first-class in this same file's fallback list — MAME
profiles, core options and the arcade remap are written under the
running emulator, which writes its options/config back on close and
undoes them; the MAME step is recorded once in the sidecar, so the undo
is permanent. A user profile naming a fourth RetroArch package is
honoured by the combo sync and ignored by the other three. One
`retroarchRunning(skip, profiles)` helper is the fix; the profile list
is already loaded before all three steps except the arcade remap, which
does not load profiles at all.

### 2. The running set is captured once and goes stale inside the run

`provisionWith` snapshots `skip` at `:536`, refreshes it only before the
Android steps (`runningNow`, `:556-564`), and the profile loop
(`:565-578`) then uses that same set for every profile. The RA steps
(`:541-545`) and shader copy run before even that refresh, on the
initial snapshot. A run is not short: shader copying, trigger pins,
Dolphin layouts and every profile's rules all happen under the lock, and
an emulator launched externally (not through Nano, so no launch mark),
or launched through Nano more than `kLaunchMarkMs` (10 s) before its
profile's turn, or whose mark was overwritten (finding 3), is edited
while starting or running — exactly what the skip exists to prevent,
with the emulator's exit write undoing or racing the edit. The comment
at `:554-555` says the set is "looked at again before the steps that
write into emulators' own files", but the profile rules are such a step
and get no re-look. `provisionForLaunch` does this right (running read
under the lock, `:620-621`); the background run should re-check per
profile, or at least before the profile loop and each RA step.

### 3. The launch mark holds one app, is never cleared, and its write is unchecked

The mark is a single property (`kLaunchMarkProp`, `:610`). Two launches
in quick succession — a game and then an app from the overlay, or a
relaunch — overwrite it, and the first app loses its 10-second
protection while it is still starting; a background run that began
before either launch then edits it (finding 2's path). The mark is also
set before the kept/busy/no-private-rules outcomes are known
(`:610-613`) and never cleared, so a launch that fails, is kept, or
finds the lock busy still blocks the background run for that app for
10 s with no retry scheduled when the mark expires — the rules simply
wait for the next foregrounding. `property_set`'s result is ignored, so
a failed mark is silent. And because the mark is a plain property, any
same-uid process can set it for an emulator package and suppress its
provisioning in 10-second renewals (the main review's property surface;
the consequence here is new). A per-package mark with a generation, or
a small set in the sidecar, plus clearing on the outcomes that do not
launch, closes most of this.

### 4. Locking: unbounded waits, and a dropped run is lost, not queued

`provisionWith` (`:532`) and `raComboSyncWith` (`:743`) block in
`flock(LOCK_EX)` with no deadline; only the launch paths poll
(`lockWithin`, non-blocking tries at `:683`/`:699`). Whatever thread
calls `raComboSync` on a settings change stalls for a whole background
run — shader copy included — and a hung holder stalls it forever. The
`sWaiting` gate (`:529-533`) drops a third concurrent `provisionWith`
call outright: no dirty flag, no re-run. A call that arrived because an
emulator just closed or a setting just changed, dropped while one run
executes and one waits, is never replayed; the state it was meant to
apply waits for an unrelated trigger. The lock file itself is opened
`O_NOFOLLOW` on the last component only, mode 0600, and failure to open
or lock returns silently in both entry points (`:534`, `:742-743`) — a
lock file pre-created by another uid disables provisioning with no log
line (the `NanoProvisionFile` review noted the same shape for
`provisionFileLocked`; this is the caller it assumed).

### 5. The profile loader bounds nothing and validates no identity

`loadProfilesFrom` (`:478-511`) reads every `.json` in the profile
folders through `readFile` (`:46-55`), which appends until EOF with no
size cap, no count cap, and `ferror` never checked — a truncated read
is indistinguishable from a complete one. The override folder is
user-populated by design (HOTKEYS.md: copy a profile to
`/data/system/gammaos/hotkeys/`), so one oversized or still-copying file
is read whole into the root home process at every foregrounding and
every button-map open. Identity is equally loose: `id` comes from the
JSON, not the filename, so an empty-string id collides every such
profile into one, a duplicate id inside one folder resolves by sorted
filename with no log, `packages` is iterated as `pk->arr` without an
array check, and the final sort is by name only with `std::sort`, so
equal names provision in unspecified order — rule order across profiles
is load-bearing where two profiles name one file. A corrupt override
silently falls back to the built-in it was meant to replace, which is
the opposite of what a user testing a profile expects, and nothing logs
that the override was skipped beyond "bad profile".

### 6. Path variables: first occurrence only, unknown ones left literal (fixed at tip)

Base `expandPath` (`:83-96`) replaces only the first `${sdcard}` and
first `${azahar}`, and leaves any other `${...}` untouched, so a rule
naming `${sdcard}` twice, or a typo'd variable, provisions a literal
`${...}` path — relative, so wherever the process's cwd points — instead
of waiting. The launch-root gate has the mirror problem:
`provisionProfileRules` and `hasRulesUnder` test the *unexpanded* rule
string by raw prefix (`:418`, `:440`), so a rule that expands under the
launch root is skipped at launch, and one spelled with the root prefix
plus `..` passes the gate and is refused later inside `provisionFile`,
silently. **Fixed at tip** for the expansion half:
`expandProvisionPath` substitutes every occurrence and fails closed on
unknown variables via `knownPathVars`. The unexpanded-prefix gate
remains, now over a list of roots.

## Medium

- **Combo sync reads the first duplicate; RetroArch reads the last.**
  `raComboSyncLocked` stops at the first `input_menu_toggle_gamepad_combo`
  line (`:163-171`) and rewrites that one. A config with a duplicate key
  later in the file — RetroArch's own writer does not produce one, a
  hand edit or a merged card copy can — keeps the effective value
  unmoved while the marker records the move as done, and the restore
  path has the same shape. Sibling of the `NanoProvisionFile` duplicate
  finding, in the one writer that does not go through it. The marker
  `property_set` at `:191` is also unchecked: a failed marker write
  leaves Nano's `7` looking like the user's value forever.
- **Shader copy: unbounded total, partial copies are permanent.**
  `shadersInPlace` (`:202-244`) caps each file at 1 MiB by `lstat`, then
  reads it through the unbounded, error-blind `readFile` — a file that
  grows or is swapped after the `lstat` is read whole, a FIFO swapped in
  blocks the run (and the lock) on `fopen`, and a short read from an
  I/O error is written as the shader. Because an existing destination is
  always skipped (`:230`), a truncated copy, a zero-byte file, or a
  directory/symlink planted at the destination name blocks that shader
  forever with no log. Entry count and total bytes are unbounded, all
  under the provisioning lock that launches wait 500 ms for.
- **Snapshot inconsistency inside one run.** `hotkeysOn` is read at
  `:549`, after the combo sync already read it independently (`:150`);
  `ProvisionState` is read at `:550` and again inside `provisionState`
  for the stick-click combo. Toggling Universal Hotkeys or the combo
  mid-run can therefore move RetroArch's menu combo one way and bind
  the L3/R3 screen keys the other, in the same run, with the sidecar
  recording the result. One settings snapshot at lock acquisition is
  the fix.
- **`runningPackages` identity is argv[0].** `:116-129` trusts the first
  cmdline argument, truncated at `:`. Any same-uid process can name
  itself `com.retroarch.aarch64` and suppress provisioning, and an
  emulator whose process name differs (a `:service` suffix is handled,
  a renamed main process is not) is edited while running. The platform
  `Host::running` list is the better source and is already unioned in
  for launches (`:644-651`); the background run's refresh uses the
  `/proc` scan alone on Android (`:557`), discarding `skipPkg`'s
  platform knowledge for anything launched since.
- **Trigger-pin pad probe is first-match and one-shot.**
  `virtualPadAnalogOnly` (`:316-330`) returns on the first gammapad
  node in event0–63 order; a stale or second node, or an `EVIOCGBIT`
  failure (`read=false` → not analog-only, safe but silent), decides
  for the run. The pins step records itself once in the sidecar, so a
  transient wrong answer in the analog-only direction moves pins that
  should not move, permanently; in the other direction it merely
  retries next run. Re-probing after the step, or requiring the node
  to still be the same device, would narrow the window.
- **Arcade remap table choice by `access(R_OK)`.** `:716-721` picks the
  first arcade dir where the table is readable — a directory of that
  name is readable, and readability races the open inside
  `beforeLaunch`. Core identity is `find("_libretro")` anywhere in the
  basename (`:692-694`), so a core file named `x_libretro_y_libretro.so`
  truncates at the first marker. Both are profile-adjacent robustness,
  not attacker surface.
- **Duplicate Dolphin roots run twice.** `dolphinWiiLocked` (`:381-387`)
  pushes both Config bases even when both links resolve to the same
  card folder; `dolwii::run` then processes one root twice in a launch,
  with the second pass reading the first's writes and the sidecar
  recording both. Harmless if `run` is idempotent, unproven here, and
  it doubles the launch-path cost the timing log at `:402` watches.
- **Architecture.** The `Host` seam is real but partial: profile
  folders, lock, sidecar and RA files come through it, while
  `movedFolders`, `relocatedFile`, `expandPath`, trigger/Dolphin path
  literals and package names are compiled into the shared file and run
  on Linux too (`movedFolders()` at `:553` reads Android emulator
  settings on every platform; only the trigger/Dolphin *steps* are
  gated by `androidSteps`). A Linux rule spelled under
  `/storage/emulated/0/PSP` would be relocated by Android's memory-stick
  setting. The step functions (combo, MAME, core options, shaders,
  pins, Dolphin, arcade) each re-derive running/paths/lock policy
  instead of sharing one step context — finding 1 is that drift made
  visible.

## Cleared

- Lock held across each whole run, launch paths poll with a deadline
  instead of hanging the launch, and the arcade/Dolphin launch steps
  skip rather than wait at base (tip waits boundedly).
- Launch-time provisioning is kept to private files by root prefix,
  excludes the `*` fallback and empty package, and reads the running
  set under the lock.
- Move-link following is allow-listed (`isCardEmulatorFolder` rejects
  `.`/`..`/empty components and non-card targets, hop-capped at 4), and
  the file itself is never followed — `provisionFile` refuses links.
- Combo marker logic keeps the marker while a moved value may remain
  (unreadable file, failed restore), and user values other than the
  shipped/moved pair are never written.
- `readSettingsFile` goes through the capped, no-link provisioning
  reader; Azahar's folder comes from that bounded read.
- Shaders copy only where missing, folders before presets, depth-capped,
  and never overwrite a user's copy.
- The fixture suites cover the happy paths they name: profile rules,
  first-game private-file provisioning, launch mark coverage, combo
  move/restore and core-options ifUnset. None of them presents a second
  RetroArch package running, a launch during a background run, two
  launches inside one mark window, a duplicate combo key, or an
  oversized profile.

## Refactors, in leverage order

1. One step context per run: settings snapshot, profile list, and a
   running-set provider re-queried before each step (and per profile),
   with one `retroarchRunning` over the profile's packages used by
   combo, MAME, core options and arcade alike.
2. Launch marks as a per-package set with generation and expiry, set
   only when a launch will actually proceed, cleared on failure, and
   checked for write success.
3. Bounded, validating profile loader: size/count caps, id from
   filename or validated against it, packages shape-checked, duplicate
   ids logged, stable order; `readFile` reports read errors and takes
   a cap, shared by profiles, shaders and `/proc`.
4. Lock discipline: deadline on every acquisition, dirty-flag replay
   for dropped `provisionWith` calls, and a log line when the lock
   cannot be opened.
5. Split the god file by step (profiles, RA steps, shaders, pins,
   Dolphin, arcade, relocation) behind the existing `Host` seam, with
   Android path/package literals moving to the firmware side of it.

## Gaps

No build, test run or device run (execution-risk check on the checkout;
connector-read text only). Caller threads for `raComboSync` and
`provision` were read from HOTKEYS.md and the header, not traced to
every call site, so the stall in finding 4 is stated as API shape, not
a measured UI hang. Tip delta was read as a diff; the multitap passes
and player-slot changes at tip were not reviewed here. Whether
`dolwii::run` is idempotent over a duplicated root, and `njson`'s
behaviour on deeply nested profile JSON, are unverified.
