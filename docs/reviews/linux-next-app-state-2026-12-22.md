# Adversarial review: `installer/app/lib/state/app_state.dart` (1,784 lines)

Reviewed at queue base `373eaef6`. Current linux-next `6a4f8450` changes
only `_runPreseed` (+6/−2): `preseedForce` is now consumed before the
await, so a failed forced retry no longer leaves the box ticked for the
run after — that base behaviour is noted, not re-raised. PR #164
(`af0ddc04`) does not touch the file. Review only; no fixes. Static
review with callers/engine contract/tests traced at the same commit;
an attempted local `flutter test` run of `safety_test.dart` +
`linux_card_test.dart` was killed (SIGTERM, resource contention) with
no result, so no test pass is claimed here. Deduped against prior
PR #160 reports: engine-side flash integrity (`flash.rs`), sdcard
identity/adoption (`sdcard.rs`), catalog trust (`catalog.py`), clean
symlink containment and preseed target identity (initial adversarial
review) are cited where relevant, not re-raised.

## Architecture verdict

One `ChangeNotifier` god-object owns the whole wizard: navigation,
catalog/plans/language, seven run types (build, prepare, unlock,
flash, card, storage, preseed), device watch, driver, space checks and
clean. The confirmation-binding discipline is genuinely strong where
it was designed in — flash confirmation (job/mode/dry), card
check→erase→write (key + serial + image SHA, approval spent by every
run), storage preview→prepare (key + root-id, preview spent),
generation guards on plans/driver/detect/replaced runs. The recurring
defect class is the boundary of that discipline: `busy` covers only
the streaming runs, so one-shot futures (clean, drivers, catalog,
plans, space) run outside the lock, outside shutdown, and without
generation/workspace binding; and identity binding stops at
device/profile/job — the physical flash target, the build inputs, and
the clean listing's workspace are not bound to the approval that
spends them.

## Medium-high

1. **Clean/delete-backups is outside `busy`, unbound to its listing's
   workspace, and untracked by shutdown.** `busy` (`:403-409`)
   excludes `cleanBusy`; `cleanPaths` (`:1481-1508`) checks only
   `cleanBusy`/workspace/paths — no `busy`, `_shutDown`, or step
   guard — and `startBuild`/`install`/`selectDevice`/`goTo` don't
   check `cleanBusy` either. `shutdown` (`:1434-1451`) has no clean
   future to cancel or await, and `stopNeedsConfirmation`
   (`:416-428`) doesn't cover backup deletion. `cleanItems` carry no
   workspace/generation: `setWorkspace` (`:735-745`) doesn't clear
   them, `loadCleanItems` (`:1455-1470`) assigns results
   unconditionally, and `cleanPaths` re-reads `workspace.trim()`
   (`:1493`) after awaiting `_cancelPrepare()`, not the workspace
   the paths were listed from. Scenarios: (a) flash emits
   `not_enough_space` as an error event before its result
   (`:1580-1592`), the space dialog opens while the flash engine is
   still running, and Free-up/Delete-backups deletes
   scratch/downloads/images/backups in the workspace the flash is
   still using (`cleanPaths` cancels only prepare, `:1490`); (b) on
   Done, start Free-up including the current image (`runClean` uses
   `keepCurrentImage: false`, `:1511-1514`), then use the rail —
   enabled, since `canGoTo` checks only `busy` (`:1698`) — to
   Review/Install or Build, racing deletion against the new
   build/flash; a prepare that starts later (build finishing during
   clean) is likewise not stopped; (c) change workspace, rail to
   Done or open Free-up, and run it before the async reload lands
   (`:1726`; `free_up_space.dart:101,110,189` shows the previous
   list while loading) — previous workspace's paths are sent with
   the new `--workspace`; engine containment (prior review) may
   reject some, but the confirmation shown is not bound to what
   executes, and nested/overlapping workspaces can delete items
   never listed for this workspace; (d) close the app
   mid-backup-deletion: no confirmation, `shutdown` returns without
   waiting, the one-shot `clean` engine process is untracked.
   `cleanChoice` (including the image tick) also persists across
   workspaces/visits (`:551-557`), and `cleanBusy` clears in
   `finally` (`:1503`) before the post-clean reload (`:1506`), so a
   second clean can start against the pre-delete list.

2. **Flash confirmation binds job/mode/dry, not the target device;
   Run again / space Check again restart a real erase with no fresh
   confirmation or connected-device recheck.** `FlashConfirmation`
   is only `{job, mode, dry}` (`:156-161`); `canRunAgain`
   (`:1071-1073`) checks job equality, `!busy` and prepare — not
   `matchedDevice`/`canInstallForReal`, backup/unlock gates, driver
   or export-only. `recheckSpace` (`:792-802`) calls
   `_startConfirmed()` directly and Install's Run again
   (`install_screen.dart:98-104`) has no confirmation dialog.
   Entering Install stops the detect watch and clears `detected`
   (`:1715-1721`), so nothing re-verifies what is plugged in, and
   the engine contract `flash(job, dryRun, mode)`
   (`engine.dart:93-97`) carries no device serial to bind to.
   Scenario: confirm a full erase on phone A, the flash fails
   (space/device-not-found), swap in same-model phone B while
   freeing space, press Check again / Run again — B is full-erased
   under A's confirmation, which named only the model. Repeatable
   indefinitely after a failure, including with gates since revoked
   (finding 7). For connect-first devices the first install
   required a currently detected device (`:1066-1067`); the retry
   does not.

3. **`startBuild`'s space check is not bound to the inputs actually
   built.** `startBuild` captures device/profile/selection (`:840`),
   awaits `checkSpace()`, then re-reads `workspace.trim()`,
   `imports` and `deleteDownloads` (`:867-873`). During the check
   `buildRun.running` is still false, so the Build screen's
   workspace field, image-source radios and delete-downloads
   checkbox stay enabled (only the Start button is disabled by
   `spaceChecking`), and the setters (`:735-751,810-834`) have no
   busy guard. Edit the workspace, toggle delete-downloads or pick
   import files during the check and the build proceeds in the new
   folder/with the new inputs on the old folder's space verdict —
   disk-fill, or downloads deleted without the accounting the check
   was for. `imageSourceReady`/empty-workspace aren't rechecked
   after the awaits either. Compounding, `checkSpace`
   (`:754-783`) has no generation: the `space = info` assignment is
   guarded by workspace/device/profile/`identical(imports, picked)`
   (`:769-774`) but `deleteDownloads` is not in the guard (an older
   slower check overwrites a newer one's `space`), `spaceError = e`
   (`:777`) is unconditional (an error for the old workspace/device
   is shown for the new one), and `spaceChecking = false` in
   `finally` (`:780`) fires for whichever overlapping check
   finishes first, reporting "not checking" while a newer check is
   still in flight. `setDeleteDownloads` also doesn't clear
   `space`, so a stale summary shows until the new check lands.
   (The device/profile-change-during-check case is guarded by
   `_selection` and test-covered; the input-change case is not.)

## Medium

4. **Stale `flashMode = update` survives a profile change into a
   journey that doesn't allow update; `install()` never checks
   `allowedModes`.** `selectProfile` (`:714-719`) resets from
   Build, but `_resetFrom` (`:1733-1760`) clears `journeyId` only
   for device-level resets and never resets or clamps `flashMode`;
   only `selectJourney` re-derives it (`:722-733`). `setFlashMode`
   guards allowed modes (`:1056-1061`), but `install()`
   (`:1090-1093`) records whatever `flashMode` currently is.
   Scenario: returning journey, choose Update on Review, rail back
   to Profile, pick a profile whose returning journey allows only
   full, rebuild, Next through Journey without tapping it — Review's
   radio group value is `update` with no update tile, the
   partitions row and erase warning are computed from the stale
   mode (`review_screen.dart:98-101,165`), the confirmation dialog
   says update (`review_screen.dart:27-38`), and Install flashes
   `--mode update` the journey/plan doesn't offer. `dryRun`
   likewise survives device/profile changes. This path is also
   untestable with the current fake (see test section).

5. **Build inputs can change after a successful build without
   invalidating `buildCurrent`/`job`/confirmation.** `buildCurrent`
   (`:324-327`) binds only device+profile. `setWorkspace`,
   `useDownload`/`setImportFiles` and `setDeleteDownloads` have no
   busy guard and invalidate neither the build, `furthest`,
   `_confirmed` nor `cleanItems`. Scenario: build from the
   downloaded package, go back to Build, pick different import
   files (or change workspace), press Next — enabled via
   `canProceed(build) = buildCurrent` (`:1656`) — Review shows the
   old image path, the confirmation names device/mode only, and the
   old package is flashed, not the files just chosen. A workspace
   change similarly leaves Done/clean operating on a different
   folder than the job being installed/exported (the job path
   itself is absolute, so the flash isn't redirected; the clean
   and space accounting are).

6. **Driver check/install is neither in `busy` nor single-flight,
   and doesn't gate install.** `driverBusy` is excluded from
   `busy`; `install()`/`canInstallForReal` (`:1066-1096`) don't
   check `driverStatus`/`driverBusy`; `checkDriver`
   (`:1009-1042`) sets `driverBusy` but never checks it or `busy`.
   The generation guard drops stale *results*, but the side effect
   isn't cancellable: on Linux Unisoc Review, click Install driver
   (pkexec prompt pending) and Install is still enabled — flash
   starts while `drivers --install` is in flight. `selectDevice`
   resets `driverBusy = false` (`:629`) while the old install
   process continues, so a second install for the new device runs
   concurrently (two pkexec/UAC prompts); leaving/re-entering
   Connect/Review fires a fresh plain `checkDriver()` from
   `startDetect` (`:987`) that supersedes the in-flight install's
   generation and clears `driverBusy` on completion while the
   install still runs.

7. **`loadPlans` error path contradicts its own contract;
   `loadCatalog` has no generation and catalog swaps don't
   invalidate selection state.** On a mid-loop `resolve` throw,
   the partial `loaded` map is still swapped into `plans`
   (`:694-705`), violating the language-reload promise that "plans
   shown stay until the new ones are all in" (`:208-210`) — one
   failing resolve during a language change silently
   empties/shrinks the profile step. `profileId` is only
   `??=`-filled (`:705`), so a profile that became unavailable (or
   vanished from the partial map) stays selected; beyond the
   profile step `buildCurrent`/`job` remain true and install can
   proceed with `plan == null` (`canInstallForReal` then requires
   a matched device, but nothing else rechecks the plan).
   `loadCatalog` (`:600-609`) unconditionally overwrites
   `catalog`/`catalogError` on completion: concurrent loads
   (language reload vs device-screen retry) can land out of order
   — a slow failure after a success sets `catalogError` while a
   good catalog exists, and the device screen shows the error
   instead of the device list whenever `catalogError != null`. A
   catalog swap doesn't invalidate `deviceId`/`linuxProfileId`/
   `exportOnly`/plans, and a concurrent direct `loadCatalog`
   doesn't bump `_plansGen`, so plans resolved against the old
   catalog's profile list can be written after the new catalog
   lands. Plans/catalog loading aren't in `busy`, so
   `selectProfile` from retained old plans during a reload races
   the swap.

8. **Shutdown/dispose incomplete: one-shot engine processes are
   neither stopped nor awaited; notify after dispose.**
   `shutdown()` (`:1434-1451`) cancels streaming handles + detect
   + prepare and awaits preseed, but catalog/resolve/space/
   drivers/clean are one-shot futures with no handle
   (`process_engine.dart:46-76`), so shutdown returns — and window
   close proceeds — while a clean deletion or driver install is
   still in flight. Conversely preseed is awaited but not
   cancellable and one-shots have no timeout anywhere, so a hung
   preseed (stalled mounted root) hangs shutdown/window-close
   indefinitely. `_shutDown` is not checked by `loadCatalog`,
   `loadPlans`, `checkSpace`, `checkDriver`, `loadCleanItems`,
   `cleanPaths`, `setWorkspace` (schedules a fresh debounce timer)
   or `_reloadTranslated`'s first pass (the check at `:222` is
   only in the loop condition, after a full catalog+plans reload),
   so "starts nothing new" (`:1432`) doesn't hold at API level.
   `dispose()` (`:1780-1783`) fires `shutdown()` unawaited and
   immediately calls `super.dispose()`, but `_follow`
   subscriptions are never stored/cancelled and shutdown doesn't
   reset run states (except prepare), so cancel-induced events
   still call `notifyListeners()` (`:1564-1600`) on the disposed
   notifier; same for any one-shot completing after dispose
   (`:608,711,781,1040,1469`; only preseed's finally at `:1427`
   guards). Handles aren't nulled in `shutdown`, so a second call
   re-cancels the same runs and `flashRun.running` etc. stay true
   if a stream never closes.

## Medium-low / low

9. **Backup/unlock gate revocation doesn't pull back `furthest` or
   invalidate confirmation.** `setBackedUp`/`setUnlockConfirmed`
   (`:923-931`) just flip booleans; `canGoTo` (`:1698-1703`)
   checks only `!busy`, `furthest`, skipped; `install()` checks
   job + `canInstallForReal` only; `startUnlock()` (`:933-938`)
   checks busy/shutdown/deviceId only — no route, journey or
   backup attestation, and the automated-unlock button has no
   confirmation dialog despite the screen text stating unlocking
   erases the device. Reach Review, rail back to Backup and untick
   "backed up" (and/or Unlock), rail straight to Review, Install
   full-erases. Journey change retains `backedUp` (`:722-732`)
   while resetting unlock confirmation.

10. **`exportAnyway()`/`continueExportOnly()` have no busy guard.**
    `_follow` sets `hostError` on the error event (`:1574-1579`),
    before the result clears `running`, so the needs-Windows
    dialog can be answered mid-run; `exportAnyway` (`:667-676`)
    then `_advanceTo(done)` + `loadCleanItems()` while the flash
    is still running, and Done's Free-up can delete the
    image/backups under the finishing run (compounds finding 1).
    Neither path invalidates `_confirmed`.

11. **Linux approvals aren't cross-invalidated by intervening
    destructive jobs on the same screen.** Each job spends only
    its own approval (card `:1235-1238`, storage `:1337-1338`,
    preseed force one-shot at tip), but `startStorage`/
    `runPreseed` don't clear a passed card check + erase tick,
    `_startCard` doesn't clear a storage preview, and card/storage
    runs don't clear a ticked `preseedForce`. Preview storage,
    write the boot card (repartitions the same card), and Prepare
    storage is still enabled on the stale preview — root-id
    binding catches it only when an identity was reported. Check
    card + tick erase, run storage/preseed, Write is still armed.
    Relatedly `setPreseedForce(true)` is accepted by state before
    any refusal (`:1382-1387`; only the UI hides it), and
    `setPreseedForce` clears `preseedResult` without pulling back
    `furthest`, so Done can stay reachable after the sole done job
    is cleared.

12. **Prepare is keyed only by job, not mode; a delayed build
    stream-close can start prepare during a real flash.**
    `preparingCurrent` (`:394`) compares only job;
    `selectJourney`/`setFlashMode` are allowed while prepare runs
    (not `busy`), so prepare can complete for `update` and Review
    then shows "image ready" for `full` — misleading claim + lost
    head start, the flash re-prepares itself. Sharper: prepare
    starts from the build's `_follow` `onDone` (`:878-882`, stream
    close) while `busy` unlocks at the `ResultEvent` (`:92`); if
    the engine emits the result but stdout stays open, the user
    can start a real flash (`imagePreparing` still false) and the
    later stream-close launches `prepare` concurrently with the
    flash on the same job. `_startPrepare` also overwrites
    `_prepareHandle` without cancelling an existing different-job
    prepare (`:888-907`) — mostly unreachable given
    `_resetFrom`/`startBuild` cancel first.

13. **Error swallowing / unhandled async errors in one-shots.**
    `checkDriver` catches only `EngineException`; a non-engine
    throw (e.g. the `ResultEvent.str` cast, `events.dart:130`, if
    the engine sends a non-string `status`) propagates to
    unawaited callers (`startDetect` `:987`, DriverNotice button)
    as an unhandled async error, leaving `driverStatus == null`
    and no `driverError`. `loadCleanItems`/`cleanPaths` likewise
    catch only `EngineException` (`:1465,1497`): a non-engine
    throw skips the reload, and if the post-clean
    `loadCleanItems(keepResult: true)` throws, `cleanPaths`
    throws despite the deletion having succeeded.
    `cleanError ??= e.event` (`:1467`) hides a dry-run failure
    behind a previous clean error. The same cast means a
    non-string `image_sha256` throws in the card `onDone` instead
    of taking the designed `check_no_hash` path (`:1263-1278`).
    `setLanguage` (`:189-193`) drops the `save` future:
    persistence failure is an unhandled async error, the choice
    silently doesn't stick, and rapid changes issue overlapping
    saves with no ordering guarantee. A failed language reload on
    Build/Review silently keeps old-language catalog/plans
    (errors surface only on device/profile steps), and if plans
    are empty and not loading, reload skips plans entirely
    (`:221`), leaving the old-language `planError`.

14. **Unbounded run log + notify-per-event.** `RunState.log`
    (`:46,79-89`) appends every stage/log/error line with no cap,
    retained until the next reset; `_follow` notifies per event
    (`:1593`), the root `Consumer` rebuilds `MaterialApp`, and
    RunView re-joins the whole log per rebuild once Details is
    expanded — O(n²) over a verbose build/flash plus unbounded
    memory. `diagnostics()` (`:1527-1545`) copies the full log
    and `engine.stderrLog`, which `ProcessEngine` also grows
    unboundedly for the session. Progress events alone still
    notify per chunk.

15. **Low tail.** `recheckSpace` clears `spaceProblem` first; if
    the flash is still running when the dialog is answered
    (error-before-result), `canRunAgain` is false and
    `goTo(review)` is busy-blocked — Check again silently does
    nothing and the problem is gone (`:792-805`); its `else`
    branch treats any non-flash problem, including a stale/null
    one, as "start the build", and `_follow` labels any non-flash
    `not_enough_space` (e.g. unlock) a build problem
    (`:1584-1588`), so the dialog's Check again would start a
    build from the unlock step. `_follow` has no `onError`
    (`:1564`): a stream error would be unhandled and leave
    `running == true` with the wizard locked; events after a
    `ResultEvent` are still applied (second result overwrites,
    prompt/error can appear after success) — both excluded by the
    documented "ends with result" contract (`engine.dart:25-26`),
    contract-latent only. `useEffectiveLocale` (`:197-202`)
    schedules no reload if `catalog == null`, so a locale change
    during the first catalog load leaves catalog text in the old
    language; driver detail/error text is never re-fetched on
    language change. Approval keys are newline-joined strings
    (`_cardKey` `:472-473`, `_storageKey` `:519-520`): paths
    containing newlines can shift fields between tuples with the
    same key — for storage, the optional folders have no identity
    binding, so a preview could approve different
    packins/roms/bios folders than shown (exotic paths; the card
    key is backstopped by serial/SHA/size). `setImportFiles`
    sorts lexicographically (`:828-834`), so unpadded numbered
    parts order `part10` before `part2`, contrary to the field's
    comment; duplicate/mixed files aren't validated here (engine
    refuses). One-shot engine calls have no timeout: a hung
    catalog/plans/space/driver/clean leaves its spinner/`*Busy`
    flag set indefinitely, and retry spawns a second process.

## Test false confidence

CI genuinely runs the suite: `.github/workflows/installer.yml`
App job on ubuntu/windows/macos runs `flutter analyze` +
`flutter test` (whole suite) on pushes/PRs touching `installer/**`.
Caveats: the App job `needs: [engine, tools-unix, tools-windows]`,
so an engine/tools failure skips the Flutter tests entirely (a red
run may contain zero app-test signal); no coverage threshold or
test-count guard, so deleting a safety test passes silently; the
race tests use real-timer polling with in-tree comments admitting
fixed waits were too short on slow CI.

- **Profile switching is untestable with the fake, and untested.**
  `FakeEngine.resolve` makes only `medium` available
  (`fake_engine.dart:443`), so `selectProfile`'s success path,
  `_resetFrom(build)` on profile change, `buildCurrent`
  profile-mismatch and finding 4 have zero coverage; multiple
  available profiles never occur, and `loadPlans`' default rule
  (catalog-available *and* plan-available) is never distinguished.
- **Card-write stop/close confirmation has zero coverage.**
  `stopNeedsConfirmation`'s card arm and the `confirmStopCard`
  path are never exercised — all stop/close tests are flash/build
  (`safety_test.dart:544-734`); flash `backup`/`reboot` writing
  stages are likewise unpinned (only check/prepare/wait/flash).
- **Empty-identity binding is fake-masked.** When check/preview
  report no serial/root-id the app must pass `''` (bind to none),
  not `null` (unbound) (`:1240,1345`); tests assert only the swap
  warning and never complete the write/prepare, and the fake
  treats `null` as unbound-and-succeeds, so passing `null` would
  still pass. Swap-refusal tests prove AppState forwards the
  strings and the *fake* refuses; no AppState+ProcessEngine
  integration test exists (argv for `''` is verified only with
  hand-passed values).
- **Busy-lock matrix mostly unpinned.** Only build and unlock
  locks are tested; flash/card/storage/preseed locking,
  setters-while-running, double-tap re-entrancy, and direct
  state-guard calls bypassing disabled UI (`writeCard` unchecked,
  `setCardEraseConfirmed(true)` before a check) are untested —
  tests assert buttons are disabled, not that state refuses.
  Findings 1, 3, 5, 6, 8, 11 sit in this periphery.
- **`loadPlans`/`loadCatalog`/language-reload error paths** are
  unproducible by the fake (`resolve` never throws, `planError`
  never asserted), per finding 7.

## Checked / cleared

- Flash dry/mode/journey/build binding: mode/dry/journey changes
  invalidate `_confirmed` + flash result and pull `furthest` back
  (`:1048-1061,722-732,1132-1136`); a new build invalidates before
  starting (`:857`); device/profile resets clear confirmation,
  backup/unlock and `furthest` (`:1733-1760`); Run again / Check
  again repeat the confirmed dry/mode/job exactly — a dry run
  can't become real via retry, and dry success can't proceed past
  Install (`:1671`); real install waits for prepare and
  (connect-first) a currently detected device; detect watch
  restarts on Connect/Review so Review doesn't use a stale
  snapshot; `switchToFullInstall` starts nothing and forces fresh
  Review confirmation.
- Card check→write: key binds device/image/drive/exact byte size;
  any input change drops check + erase tick; erase tick only after
  a passed check; every run spends the approval; write repeats
  the checked serial (empty = bind-to-none) and refuses to run
  without the checked image SHA; no-serial/reader-serial swap
  warning shown next to the tick. Storage preview→prepare: key
  binds all four folders, input change drops preview + report,
  real run only repeats a passed preview, spends it, repeats
  root-id; no-root-id warning shown. Preseed root/profile/device
  changes clear force + result + error; force checkbox only
  offered after a refusal; one-shot force consumption fixed at
  tip.
- `_follow` generation drops replaced/abandoned runs' events;
  build/prepare/flash/unlock `onDone` handle-identity guards
  prevent stale handle clearing and stale prepare starts after
  selection change; card/storage approval in `onDone` is safe in
  practice (input change/selection resets the run, key must still
  match).
- `busy` correctly locks selection/navigation/journey/mode and
  card/storage/preseed inputs during build/flash/unlock/card/
  storage/preseed; select during prepare cancels it via
  `_resetFrom` and awaits the cancel; `startBuild`'s `_selection`
  guard stops builds after device/profile change during the space
  check (test-covered).
- Detect handle-identity guard, `stopDetect` clears snapshot +
  error, engine crash yields error-then-close with idempotent
  `ended()`, restart after self-ended watch works; driver/plans
  generation guards drop stale *state* writes (side effects are
  finding 6).
- Language reload queue serializes passes so the last language
  wins; a superseded `loadPlans` doesn't leave `plansLoading`
  stuck. Prepare failure suppression (no dialog, install proceeds
  and reports) and dry-run flash concurrent with prepare are
  intentional and test-covered.
- Wizard: `next` requires `canProceed` + `!busy` and skips
  skipped steps; `back`/`goTo` respect skipped + `furthest` +
  busy; export-only requires `buildVerified` and skips
  journey/flash steps; Linux devices skip build/flash steps and
  Done requires a real (non-dry) job; `_linuxJobInvalidated`
  pulls Done back when the sole done job is invalidated.
  `freeableItems` never includes backups and protects the current
  selection's image in the space-dialog path; `deleteBackups`
  filters to listed backup paths; backup dialog defaults none
  chosen.

## Refactors, in leverage order

1. **One operation lock**: fold `cleanBusy`/`driverBusy` (and
   space/plans/catalog one-shots) into `busy` or a shared
   single-flight gate; track one-shot futures so `shutdown`
   awaits/cancels them and `_shutDown` guards every starter.
   Kills 1, 6, 8 and most of 10.
2. **Bind approvals to what they spend**: flash confirmation
   carries the detected device identity (or Run again re-runs
   detect + requires matched device + fresh confirmation for a
   real erase); build identity includes workspace/imports/source;
   clean listing carries its workspace + generation and
   `cleanPaths` executes against that workspace. Kills 1–3, 5.
3. **Selection-derived state invalidation in one place**:
   `_resetFrom` also clamps `flashMode` to `allowedModes`, resets
   `dryRun`, clears space/host/clean state; catalog/plans swaps
   are generation-guarded, all-or-nothing, and revalidate
   `deviceId`/`profileId`/`linuxProfileId`. Kills 4, 7.
4. **Gate rechecks at the destructive entry points**:
   `install()`/`startUnlock()` recheck mode-allowed, backup,
   unlock, driver, export-only; gate revocation pulls `furthest`
   back like journey/mode changes do. Kills 4, 9.
5. **Cross-invalidate Linux approvals** on any intervening
   card/storage/preseed run; `setPreseedForce` only after a
   refusal and pulls `furthest` back when it clears a done
   result. Kills 11.
6. **FakeEngine variety + state-guard tests**: multiple available
   profiles, throwing resolve, empty-identity write/prepare
   completion, card stop/close, busy matrix via direct state
   calls; drop the App job's `needs` gate or split it so app
   tests always run. Kills the test-section gaps.
7. **Bound the log** (ring buffer), coalesce progress notifies,
   `onError` in `_follow`, timeouts on one-shots. Kills 13–15
   tail.

## Gaps

Static review only: no device run, no engine run, dedupe by report
text. The attempted `flutter test` run of the safety + linux-card
suites was killed under resource contention with no result, so test
claims rest on reading the tests and CI wiring, not execution.
Engine-side refusal behaviour (flash device matching, clean
containment, storage root-id) is taken from the engine contract,
fake and prior reviews, not re-verified here. Whether
`ChangeNotifierProvider.value` makes `AppState.dispose`
unreachable in the shipped app is read from `main.dart` wiring,
not runtime-verified.
