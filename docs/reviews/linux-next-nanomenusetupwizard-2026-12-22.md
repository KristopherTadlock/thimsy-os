# Adversarial review: `nano/NanoMenuSetupWizard.cpp`

Queue base `373eaef6` (1,697 lines). Byte-identical at current
`linux-next` `6a4f8450` and on PR #164 (`af0ddc04`,
remove/drastic-runner); every finding stands at tip. Review only; no
fixes.

Dedupe: the unauthenticated-props critical (any game/port/browser
writing `sys.thimsy.session.request` and friends) is already filed;
the setup SD-move auto-on defaults and card-copy-wins behaviour are
in the `NanoSdMove.cpp` review; the OSK session-lifecycle findings
(cancel keyed on masking, no closing guard) are in the `NanoOsk.cpp`
review and not re-raised for the Wi-Fi password field here. This file
is the wizard state machine itself: lifecycle, step graph, the
installing step's log thread, time-zone auto-detect, and rendering.

Method: read the TU end to end plus the wizard state in
`NanoMenu.h`, the `SetupInstall` seam and its firmware
implementation, `NanoSetupTzLookup.h`, the boot-time caller in
`NanoMenu.cpp`, and the input dispatch in `NanoMenuInput.cpp`. No
repo code executed.

## Architecture verdict

`[core]` in `nano/build/sources.txt`, and the seam work is real:
installing/provisioning behind `nanoseam::setupinstall`, clock and
time zone behind `nanoplat` actions, IME behind `keyboards`, the
globe/language/net-wizard/SD/BIOS pages shared with the XMB. What
remains in the shared TU is Android-shaped in places (property
names, `sys.boot_completed`, the legacy Wi-Fi page) and, more
importantly, the wizard's own state has no lifecycle: `startSetupWizard`
resets the step and language but not the script, time-zone-detect,
date-time, SD or net-wizard state; `finishSetupWizard` is not
guarded or idempotent; and the two moments that must be atomic with
the outside world — "installing finished" and "device provisioned"
— are both one-way latches with no failure path. Recurring class,
same as neighbouring TUs: success is recorded before (or without)
the work it claims, and no state has a deadline.

## Medium-high

### 1. The installing step has no failure or timeout surface

`setupLogTailThreadFunc()` (`:537-560`) polls
`nanoseam::setupinstall::done()` forever; the seam's own header
admits "The wizard polls this with no cap of its own"
(`platform/seams/SetupInstall.h:63-65`). On Android `done()` is
`persist.gammaos.setupwizard_done == "1"`; the companion
`setupwizard_exit_code` is reset by `reset()` and then read by
nobody in the tree. So both failure shapes are invisible:

- setup.sh dies, is killed, or never writes `_done` (init service
  fails to start, storage wedge): the wizard sits on "Configuring"
  indefinitely. Back is refused (`:835-837`), Start/A only act once
  `mSetupScriptDone` (`:949-951`, `:787-790`), the display is
  forced on (`:143`) and the SoC is pinned at Max (`:161-162`) —
  a permanent, hot, lit soft-lock whose only exit is a power cycle
  into the same wizard.
- setup.sh fails but still writes `_done=1` with a nonzero exit
  code: the title flips to Done (`:1526-1527`), the page
  auto-advances after 10 s (`:1106-1114`), and the device is
  provisioned as a success. The log tail is the only place the
  failure ever appeared, colourised by substring (`:1558-1563`).

Linux masks the first shape rather than fixing it: its seam gives
up 300 s after deferred-start and reports that as `done()`, so the
wizard cannot distinguish "finished", "gave up" and "failed" on
either platform. Fix: the seam returns a result (running / ok /
failed+code / gave-up), the wizard caps the wait itself, and the
page gets a failure state with retry/continue-anyway instead of
auto-advancing.

### 2. `setup_done` is marked before provisioning happens

`finishSetupWizard()` (`:198-225`) spawns a detached thread for
`markProvisioned()` (DEVICE_PROVISIONED, USER_SETUP_COMPLETE,
tv_user_setup_complete, show-ime, lock clear), the IME reset and
`selectDefaultIme()`, then synchronously — on the input thread,
before that thread has necessarily run — sets
`persist.gammaos.nano.setup_done=1` and clears
`persist.gammaos.nano.dp_wizard`. The boot check
(`NanoMenu.cpp:1573-1592`) trusts `setup_done=1` unconditionally,
and trusts `device_provisioned` once `dp_wizard` is clear. A power
loss, battery pull or nano kill in the window between the flag
writes and the detached thread finishing (the thread forks five
framework commands; under first-boot load that is seconds, and the
user has just been told setup is finished and may power off) leaves
a device that will never re-run the wizard and never got
USER_SETUP_COMPLETE or an IME — permission grants/storage stay
blocked and normal Android boots with no keyboard, with no
self-healing path short of clearing the props by hand. The comment
at `:182-197` argues ordering inside the thread; the flag that
makes the whole thing unrepeatable is outside it. There is also no
completion or failure tracking: `markProvisioned()`'s `system()`
results are discarded in the seam, and the wizard never learns
whether any of it worked. Fix: write `setup_done`/`dp_wizard` from
the worker after `markProvisioned()` returns (or make the boot
check re-verify USER_SETUP_COMPLETE), and surface a failure.

### 3. Time zone and clock are applied before the user confirms, and the found zone is terminal

Entering the date-time or time-zone step starts
`tzAutoDetectAsync()` (`:364-393`), whose worker sets the system
clock from the internet (`:376`) and looks the zone up from the
connection's IP — ipapi.co, then plain-HTTP ip-api.com
(`NanoSetupTzLookup.h`) — with no notice on the Wi-Fi step that
joining a network discloses the device's IP to two third parties.
`setupDateTimeTick()` then *applies* the found zone and its clock
formats on arrival at the page (`:657-662`), before the "Is this
right?" the page asks (`:1454-1456`); Back does not un-apply it.
Once found, `mTzAutoState == 2` is terminal (`:366`): go back,
join a different network (different country, VPN, travel router),
come forward again and the stale zone is re-presented and
re-applied; `mSetupDtApplied` is likewise never reset, including
by `startSetupWizard()`. The HTTP fallback means an on-path
attacker on the just-joined network (the classic first-boot
hotel/café case) can feed any syntactically valid zone id and have
it applied, with its date/time formats, automatically; the charset
validation in `tzlookup::zoneIdOk` bounds the blast radius to a
wrong zone, which is still the thing the page exists to confirm.
Fix: apply on confirm, re-look-up when the network changes (or at
least when re-entering from Wi-Fi), drop or pin the HTTP fallback.

## Medium

### 4. Shipped `setup_step_jump` debug hook creates soft-locks and a provision bypass

`renderSetupWizard()` polls `sys.gammaos.nano.setup_step_jump`
every frame (`:1026-1039`, no build gate) and assigns
`mSetupStep` directly, running none of the step-entry actions in
`updateSetupTransition()` (`:694-748`). Jump targets are therefore
broken states: INSTALLING with `mSetupScriptPending=false` and
`mSetupScriptDone=false` can never advance, go back, or start the
script (finding 1's soft-lock, on demand); WIFI without
`startNetWizard()`, TIMEZONE without a rebuilt list or globe fade,
SDCARD without the card probe, BIOS without `biosDialogOpen()`;
and FINISH, where one A press runs `finishSetupWizard()` and marks
an uninstalled device provisioned. Who can write the prop is the
already-filed props-trust class; the new part is that a release
build carries an ungated step teleport whose reachable states
include two terminal ones. Gate it to debug builds, or route it
through `setupGoTo()` so entry actions run.

### 5. Install log is unbounded, and the tail is lossy

`mSetupLogLines` only ever grows (`:550-552`, `:577-579`): no cap,
no rotation, on a 1 GB device, for a script whose verbosity the
wizard does not control; a chatty or looping setup.sh (or a log
path that is a large pre-existing file — `pos` starts at 0 and the
whole file is ingested) grows the root UI's memory without bound.
The tail itself reopens the file every 250 ms (`:562-584`), splits
a line the writer has only half-written into two log lines and
advances `pos` past the first half, treats a same-size-or-larger
replacement file as a continuation, and in the done branch
(`:542-555`) `fseek`s to a `pos` that may be past EOF after
truncation and silently reads nothing. The render cache
(`:1545-1585`) is keyed only on line count and width: same count
with different content, or a visible-row change at the same width
(panel switch, rotation), keeps stale wrapped rows. Cap the lines
(ring), tail by fd with partial-line holdback, key the cache on
what it actually depends on.

### 6. Up/Down act during transitions; Select/Back/Start do not

`handleSetupSelect/Back/Start` all return while
`mSetupTransitioning` (`:763`, `:811`, `:912`);
`handleSetupUp/Down` (`:849-909`) do not, and the dispatch
(`NanoMenuInput.cpp:569`, `:635`) does not gate them either.
During the ~13-frame fade-out the old step is still current, so a
Down pressed just after A on the language step moves
`mLangSelected` after `handleSetupLanguageSelect()` already
applied the previous row — the list the user returns to no longer
shows the applied language; same shape for the time-zone cursor
after apply, the date-time row, and the SD toggles' row. The
date-time/SD pages additionally guard A with `setupPageSettled()`
for exactly this "second press meant for the page before" class
(`:778-794`); Up/Down were missed. One guard at the top of both
handlers.

## Medium-low

- **No lifecycle reset.** `startSetupWizard()` (`:136-179`) resets
  step/language/greeting but not `mSetupScriptDone/Running`,
  `mSetupDtApplied`, `mTzAuto*`, `mSetupSd*`, `mSetupMovePhase` or
  `mSetupNetWizSeen`; `finishSetupWizard()` has no re-entry guard
  and forces `mXmbMode` + `persist.gammaos.nano.xmb_mode=1`
  (`:233-234`) over whatever home the user had chosen before an
  interrupted/re-run wizard, and does `loadInstalledApps()` +
  `forceRescanAllSystems()` on the input thread (`:246-248`).
  `startSetupScript()` assigns `mSetupLogThread` (`:491`) without
  joining a previous finished-but-joinable thread — reachable via
  finding 4's jump back into INSTALLING, where it is
  `std::terminate`. `stopSetupLogThread()` joins on the input
  thread in `finishSetupWizard()` (`:228`); bounded by the 250 ms
  polls today, but only because the seam calls happen not to block.
- **Perf-mode marker can restore a stale choice.** The
  `setup_prev_perf` marker (`:153-165`, `:213-221`) is restored
  verbatim at finish; if the wizard was interrupted, the user
  changed performance mode in Settings, and setup later completes,
  finish overwrites the newer choice with the pre-interruption
  one. An unset mode is also materialised as an explicit "stock".
  (`nanoApplyPerfClock` parses the value, so garbage in the marker
  is not a script-injection path — checked.)
- **`tzStandardOffset()` shells out on the UI thread.**
  `buildTimezoneList()` runs at wizard start (`:177`) and on every
  time-zone entry (`:713`), and for a saved zone not in the table
  (or an `Etc/GMT` zone) calls `tzStandardOffset()`, which
  `popen`s `TZ=<id> date -d @... +%z` twice (`:308-315`) — two
  fork+shell+exec on the render/input thread, no timeout. The id
  charset is validated (`:304-306`), so this is latency, not
  injection; the zone database could be read directly, or the
  lookup kept on the auto-detect worker that already calls it
  (`:386`).
- **Legacy Wi-Fi page is Android-shaped dead weight in `[core]`.**
  `renderSetupWifiStep()` (`:1341-1385`) reads
  `sys.boot_completed` every frame and draws the old
  `MENU_WIFI` screen; the real step is the net wizard
  (`:1059-1069`). If `startNetWizard()` ever fails to activate, the
  user lands on this page with no list drawn (`mMenuState` is
  `MENU_SETUP_WIZARD`, so `renderWifiScreen()` is skipped) and only
  Start-skip/Back as exits — on Linux the "Loading driver..."
  spinner would also never clear if the prop is never set. The
  date-time page's strings are likewise hardcoded English
  (`:1421`, `:1454-1456`, `:1467-1469`) on the first screen after
  the language choice, where neighbouring pages use `tr()`.
- **Transition timing is frame-counted.** Alpha/slide advance by
  fixed per-frame steps (`:683-688`, `:1073-1082`) although
  `mFrameDt` exists; at 30 Hz every transition takes twice as
  long, at 120 Hz half, and input stays gated on
  `mSetupTransitioning` for however long frames take to arrive.
  `savedAlpha`/`savedSlide` (`:1130-1131`) are dead. Progress dots
  count all 10 steps (`:973-994`) although date-time/time-zone are
  alternatives and the SD/BIOS steps are conditional, so the dots
  jump and never fill evenly.

## Low

- Time-zone table labels are standard offsets, so DST-observing
  rows misstate the current offset half the year (Santiago,
  Auckland, Adelaide…); `Africa/Casablanca` is labelled GMT+00
  although Morocco is permanently +01 outside Ramadan; fractional
  zones (Chatham +12:45, Lord Howe +10:30, Marquesas −09:30) have
  no row and rely on the auto-detect insert (`tzRowFor`, which
  also fails to adjust `mTzAutoSel`/`mTzSelOnOpen` when inserting
  before them, `:357-358`). The applied id is correct in all
  cases; only the label/globe placement is off.
- `mGreetingIndex = rand() % 14` (`:174`) over a 21-entry greeting
  table (`:1182-1225`); the cycle in `renderSetupWelcome` uses all
  21. `renderSetupLanguage()` applies the preview locale as a
  render side effect every frame (`:1693`) — cached in `i18nLoad`,
  so cheap, but Back to Welcome leaves the previewed locale live
  with nothing recording that it was never committed.
- `renderSetupDateTime()` reads `persist.sys.timezone` and
  `localtime_r` every frame (`:1440-1464`) and does not check
  `localtime_r`'s return; a bogus internet-set clock can leave
  `lt` uninitialised. Format indices from props are clamped for
  the labels (`:1468-1469`) but not for the date rendering
  (`:1444-1446`) or the cycle arithmetic (`:674-675`).
- `advanceSetupStep()` performs the `esdeSdWant()` side effects
  (`:610-613`) before the transition runs; the SD/BIOS card checks
  (`:605-608`) are sampled at advance time, so a card removed
  during the fade still enters SDMOVE with toggles on. (The move
  itself is the `NanoSdMove.cpp` review's territory.)

## Checked and cleared

- `tzStandardOffset`/`tzlookup` id validation: charset + length
  checked before the id reaches a shell command, a property, or
  `setTimeZone`; no injection found.
- Auto-detect worker publication: `mTzAutoId`/`mTzAutoOffMin` are
  written before the release-store of state 2 and read after an
  acquire-load (`:386-391`, `:397`, `:654`); the CAS prevents
  duplicate workers. The detached thread capturing `this` is safe
  only because NanoMenu outlives the process — true today, worth
  a comment.
- Step graph: Wi-Fi on/off routing, date-time ↔ globe return
  (`mSetupTzFromDt`), SD/BIOS conditional entry, and Back blocking
  from INSTALLING onward are consistent between
  `advanceSetupStep`/`goBackSetupStep` and the handlers; A/Start
  parity per page matches the footer hints.
- Readiness gate before starting the install step (120 s bounded,
  then degraded start, `:512-535`) and the deferred start until
  the enter transition settles (`:1089-1100`) do what their
  comments claim.
- Perf-mode save/restore across a nano restart mid-wizard, and
  display-forced-on for the wizard's duration, are correctly
  paired in the normal path (the stale-marker case is above).

## Refactors, in leverage order

1. Give the installing step a result type and a wizard-side cap:
   seam returns running/ok/failed(code)/gave-up; failure page with
   retry and continue-anyway; no auto-advance on failure.
2. Make provisioning completion the thing that writes
   `setup_done`/`dp_wizard`, on the worker, with failure surfaced;
   boot check re-verifies rather than trusting the flag alone.
3. Apply zone/clock/formats on confirm, not on arrival; re-look-up
   on network change; disclose the IP lookup on the Wi-Fi step;
   HTTPS-only fallback.
4. One `resetWizardState()` used by start (and a finish guard), so
   script/tz/dt/SD/net state cannot leak between runs; join or
   detach the log thread explicitly before reassigning it.
5. Cap and ring the install log; tail by fd holding partial lines.
6. Gate `setup_step_jump` to debug builds or route through
   `setupGoTo()`; add the transitioning guard to Up/Down.
7. Move `tzStandardOffset` off the UI thread (read the tz database
   or cache per id); route the date-time strings through `tr()`;
   delete or seam the legacy Wi-Fi page.

## Gaps

Static review only: no device/host run, no code executed, no
crafted-prop or interrupted-boot PoC; setup.sh itself is not in
this tree, so whether it writes `_done` on failure (finding 1's
second shape) is inferred from the exit-code prop's existence, not
observed. Dedupe by prior report text.
