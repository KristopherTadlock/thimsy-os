# Linux: first-boot setup finishes
> Implemented on this branch (fc040d60 and the review fixes after it); device checks pending. Part of the Linux parity plan of 2026-12-20 (plan item 1 of 20).

## Problem

On Android, a fresh install (or a factory reset) runs Nano's setup wizard: Welcome, Language, Wi-Fi, Date and Time or the time zone globe, then "Configuring Thimsy..." while GammaOS's `setup.sh` runs, then the microSD and BIOS steps when a card is in, then "You're all set!". On Linux the wizard starts and can never get past "Configuring Thimsy...". The user sees "Waiting for system boot to complete..." for 120 s, then "Starting system configuration..." forever. A is ignored on that page, so the device never reaches the home. The same happens after Restore Default Settings, because the reset erases the settings that say setup is done.

Evidence on linux-next 6355ac24 (re-checked in code):

- `nano/NanoMenu.cpp:1509-1544`: the wizard starts whenever `persist.gammaos.nano.setup_done` is not `1`, unless `persist.sys.device_provisioned` is `1` and `persist.gammaos.nano.dp_wizard` is not. Nothing on Linux writes `setup_done` before the wizard or `device_provisioned` at all (grep over `linux/`, `libthimsy/`, `nano/platform/linux/`). That part is correct: the wizard should run on a fresh install.
- `nano/NanoMenuSetupWizard.cpp` `advanceSetupStep()` (line 610): every route goes Date and Time or Time Zone, then `SETUP_INSTALLING`. The only way out of that step is `mSetupScriptDone` (lines 799-801 for A, 961-962 for Start, 1118-1126 for the 10 s auto-advance).
- `setupLogTailThreadFunc()` (line 513): first waits up to 120 s for `sys.boot_completed == 1` and `isPrimaryStorageReady()`, then writes the `persist.gammaos.setupwizard_run` 0-to-1 edge (lines 544-545), then loops until `persist.gammaos.setupwizard_done == "1"` (line 552). On Android that edge starts the `setup.sh` init service, which writes `setupwizard_done` at its end. On Linux no init service, session module or control key listens, and nothing writes `setupwizard_done`.
- `isPrimaryStorageReady()` (`nano/NanoMenuUtils.h:235-254`) needs `sys.gammaos.nano.ext_storage_ready == 1` (written by Android's SystemServer) and a directory `/storage/emulated/0/Android`. Neither exists on Linux, so the wait always runs its full 120 s.
- `nano/platform/linux/ControlKeys.cpp:99-101` includes `controlkeys.d/setup.inc` under `__has_include`; the file does not exist (`ls nano/platform/linux/controlkeys.d`: dock-wake, ota, overlay, sys). `tools/nano-tree/include-census.json:3181` lists it as optional. No open PR adds it.
- `finishSetupWizard()` (line 187) runs `settings put global device_provisioned 1`, `settings put secure user_setup_complete 1`, `tv_user_setup_complete`, `show_ime_with_hard_keyboard` and `locksettings clear` (lines 203-215), and `NanoMenu.cpp:4716` runs `settings put global device_provisioned 1 &` at `sys.boot_completed`. Linux's ShellGate refuses all of them (`nano/platform/linux/tests/shellgate_test.cpp:655` lists the last). They are harmless but are Android provisioning with no Linux meaning.
- Factory reset: `S00base` `factory_reset()` (lines 304-328) erases `/storage/.config`, which holds `persist.props` (`libthimsy/include/thimsy/config.h`: `/storage/.config/thimsy/persist.props`). So `setup_done` is gone and the wizard runs again, as on Android, and hits the same wall.

What Android's `setup.sh` does, and what Linux needs of it. The base script is not in the tree; the nano-144 mods add these steps (`wt-android` `mods/*.sh`, `add_setup_steps` in `scripts/modlib.sh:75`):

| Android step (mod) | Linux equivalent today |
|---|---|
| Install and grant apps, dexopt, IME, default browser (15, 16, 37, 40, 45, 47) | Not applicable: no Android apps. |
| Unpack the ROM pack and set `sys.gammaos.nano.scrape_reload` (30-bundled-roms) | `D60firstboot` copies the pack-ins to the games drive and sets the same key (DECISIONS CU-W40-D9b-1). |
| Copy `/system/etc/gammaos/nano_systems.json` to `/data/system/` on a fresh setup (50-nano) | Nano seeds it itself at first start (`seedSystemsConfig`); shipping the file is plan item 2. |
| MTP as the default USB mode (25-usb-mtp) | thimsy-session's Usb module serves MTP by default (OA-60, MTP Q1). |
| Add Beneath a Steel Sky to `scummvm.ini` (46-scummvm-game) | Nano adds the section once the games drive has the game, and once only (DECISIONS CU-SCUMMVM-SKY-1). |

(Since CU-PM-READY-14 it waits for `D61ports` too.) So the only Linux first-boot work that the wizard should wait for is the deferred boot work (the games drive, the pack-ins and the scrape reload), which is root's and already runs in `D60firstboot`. rcD leaves `/run/thimsy/boot/deferred-done` when every deferred script has ended (`linux/docs/init.md:101-109`), and Linux's Volumes seam already reads that marker (`nano/platform/linux/Volumes.cpp:100`).

## Goal

A fresh Linux install, and a Linux device after Restore Default Settings, runs the setup wizard to "You're all set!" and lands on the home, with no 120 s stall and no Android provisioning commands, while Android's wizard behaves exactly as today.

## Scope

- A new seam for the wizard's install step, `nano/platform/seams/SetupInstall.h`, with firmware, Linux and host implementations.
- `NanoMenuSetupWizard.cpp` and the one line in `NanoMenu.cpp` call the seam instead of Android keys and commands.
- `controlkeys.d/setup.inc` and its `tools/nano-tree/control-keys.d/setup.json` twin.
- A short user-facing setup log written by `D60firstboot`, which the "Configuring Thimsy..." page tails as Android's page tails `setup.sh`'s log.
- A guard that the image never seeds `setup_done`.
- Host tests and a headless scenario for the whole wizard.

## Not in scope

- Shipping the full systems list (plan item 2).
- ScummVM's pack-in entry in `scummvm.ini`: not first boot's work. It names the drive, and a kept drive or a new settings partition needs it as well, so Nano does it at the home (DECISIONS CU-SCUMMVM-SKY-1).
- Pre-seeding Wi-Fi, language or time zone from the installer. PR #117 writes only `ro.thimsy.install.{device,installer,profile}` and says no decision collects the rest (FEATURE-GAPS Y-4, A65). The wizard still asks.
- D12's preselected package profile in the wizard (waits for A77's audit, FEATURE-GAPS Y-4).
- The installer's own first-start work (#115 to #118, #120).

## Proposed fix

### 1. The seam: `nano/platform/seams/SetupInstall.h`

Free functions in `nanoseam::setupinstall`, per `nano/platform/seams/README.md`:

| Function | Thread, blocking | Firmware (Android, code moved unchanged) | Linux | Host |
|---|---|---|---|---|
| `void reset()` | render, no | writes `setupwizard_done=0`, `setupwizard_exit_code=0`, `setupwizard_run=0` (today's `startSetupScript` lines 497-499) | forgets an earlier `start()` | records |
| `bool ready()` | log thread, no | `sys.boot_completed == 1 && isPrimaryStorageReady()` | rcD has begun the deferred boot work (`/run/thimsy/boot/deferred-start` with its stamp, or `deferred-done`), or the folder is missing (no init of Thimsy's) | true at once |
| `void start()` | log thread, no | the `setupwizard_run` 0-to-1 edge | notes the time (D60firstboot does the work as root, wizard or no wizard) | records |
| `Result result()` (`bool done()` at first) | log thread, no | `Done` when `setupwizard_done == "1"`, `Failed` when `setupwizard_exit_code` is not `0` then | `Done` when, after `start()`, the boot's first drive scan has happened (`BootMarks.h`'s `firstScanDoneIn`: the session's `sys.thimsy.boot.deferred_done` is `1`; rcD's `deferred-done` alone is not enough since CU-SESSION-ROWS-1), the signal the drive list waits for; `GaveUp` until then from `kDeferredGiveUpSec` (300 s) after `deferred-start` while rcD has not finished, or after `start()` when rcD never began or finished without the session saying so | `Done` at once |
| `std::string logPath()` | any, no | `/data/data/org.lineageos.setupwizard/files/gammaos_setup.log` (`kSetupLogPath`, line 135) | `/run/thimsy/boot/setup.log` (section 1b) | a temp file the test writes |
| `bool markProvisioned()` | worker, may block | the five `settings` and `locksettings` commands of `finishSetupWizard`, in order | nothing | records |
| `void markProvisionedEarly()` | render, no | `settings put global device_provisioned 1 &` (NanoMenu.cpp:4716) | nothing | records |

Linux follows Android's split: a short readiness gate, bounded by the wizard's shared 120 s cap, then a wait for the work's end with no cap of the wizard's own. The Linux `ready()` and `result()` read the breadcrumbs with the same helpers as Volumes (`readDeferredMarks`, `firstScanDoneIn` and `kDeferredGiveUpSec`, moved into a small shared Linux header, `nano/platform/linux/BootMarks.h`, rather than copied), so the page ends when the drive list has the games drive and the microSD step that follows sees it. The breadcrumb folder, the clock and the session key are constructor options (`SetupInstallOptions`), so tests drive them.

### 1b. The setup log on Linux (same as Android)

Android's page tails `setup.sh`'s log (`setupLogTailThreadFunc`, lines 549-596: every new line of `kSetupLogPath` becomes a line on the page). Those lines are `setup.sh`'s `step` lines, for example the systems step nano-144 adds, `step "Setting up the Nano game systems."` (`wt-android` `mods/50-nano.sh:235`). Linux shows the same kind of page:

- `D60firstboot` (`linux/board/common/rootfs-overlay/etc/init.d/deferred/D60firstboot`) gets a `setup_step "<text>"` helper that appends one line to `/run/thimsy/boot/setup.log` (made 0644, root's; `/run` is tmpfs, so each boot starts empty). Its technical log, `/run/thimsy/log/firstboot.log` (line 66), is unchanged.
- The steps, in the order the script runs them: "Preparing the games drive." (before mkfs, line 576), "Copying the pack-in games." (line 445), "Listing the pack-in games." (the index, line 559), "The games drive is ready." (the retype, line 611). A boot with nothing to do (entry 6 already basic data, line 653, as after a factory reset) writes only the last line. When the kernel does not take the new partition (CU-FIRST-BOOT-5), the last line is "The games drive will be ready after a restart." instead.
- The shared tail reads from the start of the file, so lines written before the page opened still show, as on Android.
- English only, as Android's `setup.sh` lines are.

### 2. Shared code changes (android-surface commit)

- `startSetupScript()`: `nanoseam::setupinstall::reset()` replaces the three `property_set` lines.
- `setupLogTailThreadFunc()`: the wait loop calls `ready()`; the 120 s cap stays shared and bounds only that wait, as on Android. The trigger calls `start()`. The poll calls `result()` until it is `Done` or `Failed` (Linux's says `GaveUp` from 300 s after `deferred-start`). What the page shows and takes is `NanoSetupRules.h`: only `Done` goes on by itself; `Failed` has A Continue and B Try Again; `GaveUp`, or no log line for 10 minutes, has A Continue and a line that it takes longer than expected. `kSetupLogPath` becomes `logPath()`; an empty path skips the tail reads.
- `finishSetupWizard()`: the worker thread calls `markProvisioned()` and keeps `nanoseam::keyboards::reset()` and `selectDefaultIme()` (already seams; Linux's do nothing). `setup_done=1`, the performance mode restore, `dp_wizard=0` and everything after stay as they are. `setup_provision` is `1` from before `setup_done` until the worker has made the marks; a start that finds it `1` makes them again.
- `NanoMenu.cpp:4716`: `markProvisionedEarly()` replaces the `system()` call; the `dp_wizard=1` write stays shared (it is Nano's own state and keeps the interrupted-wizard rule working on both builds).
- `advanceSetupStep()` is unchanged: with a card in, `SETUP_INSTALLING` goes to `SETUP_SDCARD`, then `SETUP_SDMOVE` when a move was turned on, then `SETUP_BIOS` (lines 617-620), on both builds. On Linux `sdCardRoot()` (`NanoSdMove.cpp:525`) is the boot card's games drive, so the step shows on every ARC. It opens with "Keep ES-DE on microSD" already On, because `D60firstboot` put `ES-DE/` there and the step turns it On for a card with that folder (lines 741-745), and `esdeSdWant(card)` (`NanoSdMove.cpp:1129`) then names the folder CU-ESDE-STORE-2 already uses. "Emulator files" moves `emulator_config` through the Linux store seams (`nano/platform/linux/StorePathsCard.h`), the same path Settings' Move Emulator Files takes.
- Patch regeneration (the Nano patch under `patches/thimsy/`, a series with a `series` manifest on linux-next since #114; `tools/nano-tree/block.sha256`), `nano/build/sources.d/setup-install.txt` (`[linux]`, `[host]`), `include-census.json`, `props.txt` (the `setupwizard_*` keys leave shared code), and the lowered `linux-ratchets.json` `spawners[system]` count (six `system()` sites leave shared code on Linux: the wizard's five settings/locksettings commands and NanoMenu's early `device_provisioned`).

### 3. Keys: who writes what on Linux

| Key | Writer on Linux | Notes |
|---|---|---|
| `persist.gammaos.nano.setup_done` | Nano, `finishSetupWizard()` | Stored in `persist.props` (Nano's file, 0600). Erased by factory reset (S00base). Never seeded: `persist-defaults.props` must not contain it, or the wizard would never run. |
| `persist.gammaos.nano.dp_wizard` | Nano | Shared interrupted-wizard marker, kept. |
| `persist.gammaos.nano.setup_provision` | Nano | `1` while a finished setup's provisioning marks are still to be made; back to `0` at once on Linux, which has none. |
| `persist.gammaos.nano.setup_prev_perf`, `persist.gammaos.performance_mode` | Nano | Already routed to the session's `perf:<mode>` by `controlkeys.d/sys.inc`. |
| `persist.gammaos.setupwizard_run`, `_done`, `_exit_code` | nobody | Android's `setup.sh` contract, now only in `platform/firmware/SetupInstall.cpp`. |
| `persist.sys.device_provisioned` | nobody | Android framework mirror; Linux's boot check simply falls through to the wizard when `setup_done` is unset. |
| `ro.thimsy.install.*` | the installer (#117) via `install.json`, sealed by `thimsy-prop boot` | Read-only; the installer cannot write `persist.*`, so it cannot skip the wizard. |

ControlKeys enforces nothing new: the store keeps every write and handlers only observe (`ControlKeys.h`). `controlkeys.d/setup.inc` gets one row, `{"persist.gammaos.setupwizard_run", "1", Action::Refuse, "", ""}`, so a stray write (an old build, a script) is logged once as Android-only rather than passing silently. The matching row goes in `tools/nano-tree/control-keys.d/setup.json`, which `test_control_keys.py` and `test_registries.py` require.

### 4. Data flow on a fresh Linux boot

rcS, then Nano starts (no `setup_done`), wizard Welcome to Time Zone while rcD runs the deferred scripts and `D60firstboot` writes its step lines. At `SETUP_INSTALLING` the log thread sees that rcD has begun (`deferred-start`, usually long there), calls `start()`, shows the step lines from `setup.log` as D60firstboot writes them, sees `Done` once the session has reaped rcD and read the games drive's uevent (`sys.thimsy.boot.deferred_done`), shows "Configuration Complete", and auto-advances after 10 s or on A. With the games drive mounted (`Volumes::cardRoot()` is the boot card's games drive on Linux), it goes to the microSD step, the moves if one was turned on, the BIOS step, then Finish, which writes `setup_done=1`. After a factory reset the games drive is kept, `D60firstboot` finds entry 6 already basic data and exits at once, so `deferred-done` comes quickly.

## Dependencies

- Plan item 2 (Ship the full systems list): independent; together they make the first home complete.
- Plan item 3 (light profile emulators): would bring ScummVM, after which the Beneath a Steel Sky step was a real gap (FEATURE-GAPS E-25), closed on 2026-12-29 (DECISIONS CU-SCUMMVM-SKY-1).
- Open PRs: none overlap. SYNC54 (#110 to #113) does not touch `NanoMenuSetupWizard.cpp` or `NanoMenuUtils.h` (checked against `wt-sync54`); it touches `NanoMenu.cpp`, so whichever merges second rebases the one-line change at 4716. #117's preseed is read-only and stays as it is.

## Risks

- A deferred script that never ends (a hung `D40time` or `D60firstboot`; not `D62fwcheck`, whose sums run in the background, CU-SETUP-WORK-3) holds the page until 300 s after `deferred-start`, Volumes' give-up, then the page says that it takes longer than expected and takes A Continue; logged once. Android's `result()` has no give-up (setup.sh always writes `setupwizard_done`; the page's own 10 minutes without a log line cover one that is killed); Linux needs one because rcD can be killed or hang, and an rcD that never begins is given up 300 s after `start()`.
- The page waits for the session's `sys.thimsy.boot.deferred_done`, which a session started again sets too when it finds rcD's `deferred-done` of this boot (CU-SESSION-ROWS-1). If no session ever sets it, the give-up ends the wait; no risk of waiting forever.
- The microSD step on Linux offers moves onto the drive the device already boots from. "Keep ES-DE on microSD" is a no-op there (the folder is already the store); "Emulator files" is a real move through the Linux store seams and is the one path in this wizard not yet run on a device. Device check 3 covers it.
- `setup.log` is written by root and read by Nano; if `D60firstboot` cannot write it (a full `/run`), the page shows only "Starting system configuration..." and "Configuration Complete", as Android's does with no log.
- The android-surface commit needs the usual patch regeneration and an Android build check; behaviour there must not change (the firmware file is the old code moved).

## Testing

### Host

- New `nano/platform/linux/tests/setup_install_test.cpp` (in `platform.mk` through `tests/mk.d/setup-install.mk`, run by `tests/run.sh cxx`): `ready()` false with an empty breadcrumb folder and true once `deferred-start` is written; ready and done at once without the folder; `done()` false before `start()`, false after it while only `deferred-start` is there (past the 120 s cap too), true once the session key is `1` (`deferred-done` alone is not enough: it is written before the session has read D60firstboot's uevent, CU-SESSION-ROWS), true 300 s after `deferred-start`, and 300 s after `start()` when rcD never began or the session never sets the key; `reset()` forgets `start()`; `logPath()` is `/run/thimsy/boot/setup.log` under the test's root; no call writes any `persist.gammaos.setupwizard_*` key or runs a command (the shell gate's `refusalCount()` unchanged).
- `controlkeys_test.cpp`: a write of `persist.gammaos.setupwizard_run=1` is refused and logged once, and the store keeps the value.
- `shellgate_test.cpp`: `kSharedExecs` drops the `settings put global device_provisioned 1 &` line and the finish commands, since shared code no longer sends them on Linux.
- New headless scenario `nano/test/host/scenarios/first_boot_setup.jsonl` (played by `tests/e2e/test_nano_headless.py`, slow mode): boot with an empty store, press through Welcome, Language, Wi-Fi (off), Time Zone, wait for "Configuration Complete" with the scenario's two log lines shown above it, continue through the microSD step with both switches off, then BIOS and Finish; `expect_persist` `persist.gammaos.nano.setup_done == 1`; `expect_no_shell` `["settings ", "locksettings"]`; the home presents frames afterwards.
- `linux/tests/test_theme.py` (or `test_packages.py`): `mods/nano-theme.props` and the installed `persist-defaults.props` contain no `persist.gammaos.nano.setup_done`.
- `linux/tests/test_rcs.py` (the D60firstboot class): a first boot writes the four step lines to `setup.log` in order, mode 0644; a boot with entry 6 already basic data writes only "The games drive is ready."; a mount failure still writes the last line.
- `tools/nano-tree/tests` (`tests/run.sh nano`): control-keys and registry checks pass with the new fragment.

### Device (RG ARC-D / ARC-S)

1. Write a fresh card, boot. The wizard runs; at "Configuring Thimsy..." the page lists the `D60firstboot` steps and shows "Configuration Complete" within a few seconds of the deferred work ending, not after 120 s.
2. Continue: the microSD step shows with "Keep ES-DE on microSD" On; leave "Emulator files" off, go through the BIOS step to "You're all set!"; the home appears with the pack-in games listed.
3. On a second fresh card, turn "Emulator files" On at the microSD step: the move runs and finishes with no error, and `emulator_config/` is on the games drive afterwards.
4. Reboot: no wizard.
5. Settings > Restore Default Settings, confirm. After the restart the wizard runs again, the page shows "The games drive is ready.", and it finishes; the games drive and its games are still there.
6. Pull power during the Wi-Fi step on a fresh card; on the next boot the wizard starts again (interrupted-wizard rule).
7. After setup, as root: `grep -hE 'refused.*(settings|setupwizard)' /run/thimsy/log/nano/nano.log*` prints nothing, and the files are there (`nano.log.1` is the ring's older half): no refused `settings` or `locksettings` command and no refused `persist.gammaos.setupwizard_*` key during setup.

## Acceptance criteria

- [ ] `nano/platform/seams/SetupInstall.h` exists with firmware, Linux and host implementations, and the firmware file is the old code moved unchanged.
- [ ] `NanoMenuSetupWizard.cpp` and `NanoMenu.cpp` no longer read or write `persist.gammaos.setupwizard_*` or call `settings`/`locksettings` directly.
- [ ] `controlkeys.d/setup.inc` and `control-keys.d/setup.json` exist with the refuse row.
- [ ] `D60firstboot` writes the step lines to `/run/thimsy/boot/setup.log`, and `advanceSetupStep()` is unchanged.
- [ ] The new unit test, the updated controlkeys and shellgate tests, and the headless scenario pass in CI (`tests/run.sh cxx`, `nano`, `slow` where nano-headless builds).
- [ ] `persist-defaults.props` carries no `setup_done`, checked by a test.
- [ ] Patch, census and ratchet files regenerated; the Android build check is green.
- [ ] Device checks 1 to 7 pass on an ARC-D or ARC-S.

## Success criteria

- A user who writes a fresh Linux card reaches the home through the same wizard pages as on Android, with no wait longer than the deferred boot work.
- After Restore Default Settings, the device goes through the wizard once and reaches the home with the games drive intact.

## Settled (owner, 2026-12-20)

The owner's rule: where Android has a defined behaviour, Linux matches it.

1. The microSD step and its moves show on Linux, as on Android. Android goes from "Configuring Thimsy..." to the microSD step whenever a card is in, and to the moves when one was turned on (`nano/NanoMenuSetupWizard.cpp:617-618`, shared code). The Linux-only skip this doc first proposed (`offersStorageMoves()`) is dropped, so the seam has no such answer and `advanceSetupStep()` is not changed.
2. The "Configuring Thimsy..." page shows the setup steps as log lines, as Android's shows `setup.sh`'s `step` lines (`setupLogTailThreadFunc`, lines 549-596; for example `mods/50-nano.sh:235` on nano-144). On Linux `D60firstboot` writes them to `/run/thimsy/boot/setup.log` (section 1b).

None open.
