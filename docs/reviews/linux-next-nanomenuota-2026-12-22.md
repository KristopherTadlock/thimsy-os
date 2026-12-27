# Adversarial review: `nano/NanoMenuOta.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (868 lines). The file is byte-identical
at current linux-next tip `b7f38abd7` and on PR #164 (`af0ddc04`), so every
finding stands at tip and survives #164.

Deduped against the laptop pass / Session.cpp review critical — any
same-uid game can apply an unsigned update via the unauthenticated
`sys.thimsy.session.request` `update:` verb — and the known unsigned
package itself (`:495-496`: no signing infrastructure yet, the flasher
checks images against the package's own manifest). Neither is re-raised;
Medium-high 4 is the narrower confirm-vs-install identity gap inside the
user-driven flow. The result notice being recorded as shown when the
dialog opens is a known TODO (CU-REVIEW-23), cited not re-raised.

Evidence: full read of the file, `platform/seams/Updater.h`, the Linux and
firmware Updater implementations, the call sites in
`NanoMenuRender.cpp`/`NanoMenuPS3Menu.cpp`/`NanoMenuInput.cpp`, the
`~NanoMenu` teardown list, and `tests/unit/test_ota_notices.py` (the only
test that touches this TU, and it reads the source as text — nothing here
is compiled or run by a test). No build or device run.

## Verdict

The shared-flow shape is right: one dialog state machine, platform detail
behind the Updater seam, generation-guarded worker publication, Cancel as
the default on both confirms, and the wrong-device notice retries its
power-off. The weaknesses are in the joins the generation counter does
not cover: the prepared-package folder has a second, unguarded owner
(the stale peek worker), the progress stages have no deadline or retry
while they refuse sleep/power/lid, detached workers outlive the object
they capture, and on Linux what the user confirms is a manifest read
from a path, not the bytes that will be installed.

## Medium-high

### 1. A stale peek worker can delete a newer flow's prepared package

`otaDropUnpackedAsync` (`:145-151`) is careful: it captures `sUnpackSeq`
and drops only if no newer unpack has started. The peek worker's own
cleanup is not: at `:545`, `if (!publish || !ok) updateDropPrepared();`
runs unconditionally, under `sUnpackMu`, with no sequence check. Queue
two peeks behind a long unpack — select A, cancel the copy, re-enter and
select B, cancel again, re-enter and select C — and `std::mutex` gives
no fairness guarantee about which waiter acquires next. If C's worker
wins, it prepares C, publishes, and the confirm dialog goes up; then B's
stale worker acquires, increments `sUnpackSeq` (`:513`, which also
invalidates any pending guarded drop), finds itself stale, publishes
nothing — and deletes C's prepared package. The user is looking at a
confirm for a package that no longer exists; Install then hands the
flasher an empty folder (Android) or a missing `source` (Linux). The
same unconditional drop fires for a worker that was stale before it ever
started (`:520`), i.e. one that prepared nothing and owns nothing.

### 2. Preparing/Restarting have no deadline and no retry, while refusing sleep, power and lid

`otaInProgress()` (`:213-217`) covers CHECKING, DOWNLOADING, PREPARING,
RESTARTING and BOARD_STOP, and those stages refuse the idle sleep, the
power short press and the lid, hold the wakelock and keep the screen on
(`:237-282`), with no buttons and accepts swallowed (`:842-847`). But
nothing bounds them. On Android `updateStageState` can never return
Failed (firmware Updater: staged prop or Running forever), so a flasher
that dies or never stages leaves "Preparing update... X%" up
indefinitely. On Linux the queued timeout exists, but a state stuck at
`writing`/`verifying` (session or thimsy-update wedged) is Running
forever. RESTARTING asks for the reboot exactly once (`:766`); if
`prepareShutdown` does not carry it out, the stage has no tick case at
all (`otaFlowTick` handles BOARD_STOP, CHECKING, DOWNLOADING, BROWSE,
BROWSE_PEEK, PREPARING — not RESTARTING) and the no-button dialog is the
last thing that happens. `boardStopTick` already solved this shape for
itself (retry every 15 s, `:349-353`); the update stages did not get
the same treatment. Escape is a power hold, mid-"do not turn off the
power".

### 3. Detached workers capture `this`; the destructor never stops or invalidates them

All four workers (scan `:471`, peek `:511`, check `:596`, download
`:811`) are detached lambdas capturing `this`, publishing into members
under `mOtaMutex` and storing progress into `mOtaProgress`. `~NanoMenu`
stops or detaches a long list of workers (Wi-Fi, net test, BT, art,
video, scraper, …) but never bumps `mOtaGen`, cancels, or waits for an
OTA worker. NanoMenu is destroyed on every app hand-off and on shutdown;
a power-hold shutdown during Checking/Downloading/Copying therefore
races the worker's publish against member destruction — locking a mutex
and writing strings in a dying object. The seam gives the check and
download no cancellation callback at all (`Updater.h:77-78`), so even
the flow-level cancel (`otaEndFlow`, B) only suppresses publication: the
download runs to completion and stages its package anyway, and repeated
enter/cancel of the browser accumulates scan threads doing readdir/stat
over removable media, each still capturing `this`. The peek's `stale`
callback is the one real cancellation path, and Linux's prepare only
checks it on entry.

### 4. On Linux the confirm is not bound to the bytes that get installed

The shared comment promises the opposite (`:493-496`: "What is confirmed
is the copy, and the copy is what gets flashed"), and Android keeps that
promise by unpacking into the private package dir. Linux's prepare
copies nothing: it reads the manifest and writes `manifest.json` plus a
`source` file naming the original path (Updater.cpp `prepare`), and
staging passes that path to the session. Between the confirm screen and
Install — or while the request sits queued — replacing the file at that
path (another copy finishing, a drive swapped and remounted at the same
mount point, any same-uid writer) changes what gets installed without
changing what was confirmed; thimsy-update re-checks device/family and
hashes against the *new* file's own manifest, so a different version
for the same device installs cleanly. The version and partition list on
the confirm screen are also package-controlled text rendered unsanitised
(`:562-564`, from `peekOtaManifest`): a manifest `version` or partition
`name` containing newlines can forge extra lines on the one screen that
is the user's only gate, and `otaFmt`'s 512-byte buffer truncates a long
version silently.

## Medium

- **Browser identity is name+size.** `scanOtaZips` dedupes on
  `name|size` across all source dirs (`:405-406`), so two different
  packages with the same name and byte size in `/sdcard` and
  `/sdcard/Download` (or two drives) collapse to whichever the scan hit
  first — the other is unselectable and nothing says so. The suffix
  match is case-sensitive (`.ZIP` / `.UPDATE.TAR` invisible), `stat`
  follows symlinks so a link in a scanned folder lists a file anywhere
  on the system, there is no cap on entries or label length, filenames
  with newlines/control characters go into dialog labels verbatim, and
  equal mtimes order arbitrarily (`std::sort` on mtime only, `:415`).
- **`peekOtaManifest` validates almost nothing.** A manifest with a
  version and no partitions at all confirms fine (`:439-454`); duplicate
  partition names, empty types and zero/absent sizes are displayed as
  given; a read error mid-file is indistinguishable from EOF (no
  `ferror` check, `:430-434`), so a manifest that parses before the
  error is accepted; and a manifest over the 64 KiB cap is truncated
  and then parsed anyway, failing as "invalid package" rather than
  "too large". The size cast itself is guarded (`:446`), and the read
  is capped — those parts are right.
- **Sleep-guard failures latch.** `otaSleepGuardTick` records the wanted
  state even when the hold fails (`:258-260`, deliberate, to avoid
  per-frame retries), but the same latching applies to a failed
  *release*: `mOtaWakeLockHeld = false` while the named `nano_ota`
  wakelock is still held, and nothing retries until the next flow or
  the startup clear — suspend is blocked indefinitely. The
  `ota_busy` property has the same shape: `property_set`'s result is
  ignored and `sBusyShown` is updated regardless (`:242-248`), so one
  failed set leaves the power key unguarded (or guarded) for the whole
  stage.
- **Stale progress and stale error.** Progress callbacks store into
  `mOtaProgress` with no generation check (`:521-524`, `:813`), so a
  cancelled copy/download that is still running overwrites the next
  flow's percentage (the header comment calls progress "advisory only",
  but the user is watching it to decide whether it is stuck). The
  download path never clears `mOtaError` before starting, and on
  failure only sets it if empty (`:816`), so a warning left by the
  check is shown as the download's failure reason.
- **Seam results are fire-and-forget.** `updateStage` returns void and
  both implementations ignore `property_set` failures, so
  `otaStartFlash` cannot tell "staging started" from "nothing was
  queued" — on Linux the queued timeout eventually reports it, on
  Android it is Medium-high 2. `otaEndFlow` from OTA_ERROR also drops
  the prepared package (`:371-373`) even when the error came from
  Preparing failing, i.e. after the flasher/session may still be
  finishing with that folder; the comment's "once the flasher has it
  it is the flasher's to delete" is not what the stage check does.
- **Architecture:** the seam exists and is used, but the shared file is
  still Android-shaped — `cutils/properties.h`, `utils/Log.h`,
  `utils/SystemClock.h`, direct `property_set` for `ota_busy`/`dowake`,
  the `android` namespace — with Linux impersonating the property
  store, and two Linux-only notices (result, board-stop) modelled as
  stages of the update flow (`OTA_BOARD_STOP` is not an update state;
  it borrows the flow's input/sleep refusals). It works, but the next
  platform inherits the impersonation, and the board-stop power-off
  depends on update-flow invariants (dialog active, stage value) that
  an OTA refactor could break silently.
- **No compiled test reaches this file.** `test_ota_notices.py` asserts
  source-text shapes for the two notices; the state machine, worker
  publication, scan dedupe and manifest peek have no test at any level,
  and the host Updater fake stages instantly, so even a host run would
  not exercise Preparing/Failed/Restarting.

## Cleared

- Worker publication is generation-guarded under the mutex on every
  path; a superseded scan/check/download/peek publishes nothing.
- Both confirms default to Cancel; the copying dialog's only button is
  Cancel and B/lid/power cancel the copy and remove the partial.
- Android's prepare copies into the private package dir before the
  confirm, and the flasher is handed that copy, never the original.
- The manifest read is size-capped and the partition-size cast is
  range-guarded; `humanSize` cannot overflow its buffer.
- The wrong-device notice retries its power-off every 15 s and keeps
  its trigger; the result notice waits for boot screen, wizard, dialog,
  Quick Menu and modal states, and a waiting result does not consume
  its poll budget.
- The wakelock and `ota_busy` are cleared at startup, so a crash
  mid-update does not leak them past the next Nano start; the handoff
  drops the wakelock before `_exit` so it does not outlive the process.
- Unpack/drop serialisation through `sUnpackMu` plus the sequence
  guard is correct for the guarded drop path itself.

## Refactors, in leverage order

1. One owner for the prepared folder: give the peek worker the same
   sequence guard as `otaDropUnpackedAsync` (drop only if its own
   unpack is still the latest), and do not increment `sUnpackSeq` for a
   worker that never started preparing.
2. Deadlines and retries for the progress stages: a Preparing timeout
   (no progress / no staged signal) that lands on the error dialog, a
   RESTARTING retry like `boardStopTick`'s, and a Failed return from
   the firmware `updateStageState` when the flasher service dies.
3. Worker lifetime: bump `mOtaGen` and signal cancellation in
   `~NanoMenu` (or hold the shared state in a `shared_ptr` the workers
   capture instead of `this`), and give `updateCheckOnline`/
   `updateDownload` the same cancelled callback `updatePrepare` has.
4. Bind the Linux confirm to the file: record size+mtime (or a hash of
   the manifest) in `source` at prepare and re-check at stage, or copy
   the manifest-verified identity into the queued request; sanitise
   version/partition text (single line, length-capped) before it
   reaches the confirm body.
5. Browser identity by canonical path (dedupe only true duplicates),
   case-insensitive suffix, entry cap, and label sanitisation; require
   at least one partition in `peekOtaManifest` and distinguish read
   error / oversize from invalid.
6. Retry sleep-guard transitions on failure (bounded, not per-frame),
   generation-check progress stores, clear `mOtaError` when the
   download starts, and make `updateStage` report whether staging was
   actually queued.

## Gaps

No build or device run: flasher staging behaviour, property-set failure
modes, mutex waiter ordering and shutdown-during-download are from the
code, not measured. Online update is off on both builds
(`kOnlineOtaEnabled = false`), so the check/download findings are
latent until it is enabled. `NanoOtaCheck.cpp` and the thimsy-update
apply path are separate queue entries and were read only for the seam
contract.
