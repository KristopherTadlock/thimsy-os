# Adversarial review: `nano/NanoOverlayPause.h` (1,172 lines)

Reviewed at queue base `373eaef6`. The file is byte-identical at current
linux-next `5567085d`, so every finding stands at tip. PR #164
(`remove/drastic-runner`, `af0ddc04`) touches it comment-only
(drastic-nano → "native session" wording, +4/−4). Review only, no fixes.

Dedupe: the `NanoOverlayPause_test.cpp` review already raised, against
this header, the queued-close-of-another-game eating a resume/letRun
(`closeWaits()` never compares targets), `leave()` discarding undo
failures, driver-only layer identity (`shared()` ignores target, the
clock layer never migrates), close leaving non-menu-appctl layers
behind, and the untested `sentOutcome`/`status::*` surface. Those are
cited below where they overlap, not re-raised. The unauthenticated
same-uid session/property critical from the main review is likewise
cited, not re-raised.

Run evidence: host probe program including the shipped header at base
(ASan+UBSan, clean) verifying findings 1, 2, 3, 5 and 6 below.

## Architecture verdict

The shared half earns its place: `Hold`, raise gating/treatment,
`releaseCall` and the driver-choice rules are pure, platform-free, and
the one copy both builds use — exactly the shared-core/platform-seam
shape. But roughly the back two-thirds (`:329-1172`: Android drivers, respawn
record, appctl status table,
`PauseQueue`, `Drivers`, `PauseWorker`, respawn record) is Android-only
machinery living in a `[core]` header that `NanoMenu.h` includes, so
every Linux TU that includes the menu parses the firmware worker too.
That is compile-time cost and, worse, an invitation to call Android
concepts from shared code; the split the file's own header comment
describes ("Android's driver logic … is here too") is a convenience,
not a seam. Inside the worker, the recurring weakness is that
identity and failure are both half-modelled: layers are keyed by
driver rather than target (already raised), requests other than
pause/close/resume carry no target at all, `Sent` cannot distinguish
"refused, try the fallback" from "superseded/dead, do not", and
several paths drop state on an undo whose result nobody read.

## Medium-high

1. **A `waitSent` behind a scheduled retry is stepped over and
   settles early.** `nextDueMs` (`:708-722`) returns 0 when a recover
   or another game's resume/close sits behind a not-yet-due retry,
   but `take()` (`:748-750`) then steps over the retry and takes
   whatever is next — including a `kWait` queued *before* that
   resume/close. Probe-verified: retry(g, due in 10 s), wait,
   resume(other) → `nextDueMs(0)==0`, `take()` returns the wait.
   That breaks the queue's own contract (`:677-680`: "A waitSent
   behind it still waits for it: its ticket settles only when the
   retry is carried out, given up or cancelled"), so a caller
   waiting for "everything before this has been sent" proceeds while
   the suspend retry — and the resume behind the wait — are still
   queued. The two functions duplicate the runnable predicate and
   have already diverged; `take()` also dereferences `mQueue[at]`
   with `at == size()` if called when only a not-due retry waits
   (production guards it under the same mutex, but the contract is
   one caller mistake from UB).

2. **A raise over another app drops the earlier hold even when its
   undo fails, and forgets its record.** `hold()` (`:1035-1037`)
   calls `undoLayer(mMenu, …)`, ignores the `Sent`, then `drop()` —
   which also calls `forget(driver)`, deleting the respawn record /
   frozen marker. Probe-verified: menu holds A via appctl, undo
   returns `kFailed`, pause(B) → A is forgotten (`heldTarget(A)`
   false, `forget` called) and B is taken. A stays frozen with
   nothing left that will ever thaw it and no record for a respawned
   overlay to recover from — the same failure class the test review
   raised for `leave()`, on the migration path it marked cleared
   (success path only). The comment's "(its resume is retried once)"
   is the single attempt, not a retry.

3. **`mPending` goes stale when a reason change doesn't reach
   `take()`.** `hold()` keeps the pending ask for a same-target
   attempt-carrying pause (`:1026`), but only `take()`/
   `retryOutcome()` clear it. Probe-verified: clock holds g
   (lifecycle), menu suspend returns `kRetry` (pending = g), then
   the reasons change to clock-only — the queue cancels the retry
   entry and inherits the attempt count, `hold()` finds the clock
   already held, takes nothing, and `pending()` still names g with
   no retry scheduled anywhere. `heldTarget(g)` and `remembers()`
   stay true on a phantom ask, which feeds `needsSuspend`'s
   client-effective gate and `take()`'s pair-skip suppression until
   some later resume/abandon/letRun happens to clear it. A
   reasons→0 pause with an inherited attempt has the same shape
   after both layers let go.

4. **`sentOutcome` conflates "refused" with "superseded/dead", and
   `take()` falls back on both.** A suspend answered `kSuperseded`
   (a later request for the package already won in system_server,
   `:545-548`) or `kNotRunning` maps to `kFailed` (`:597-600`), and
   `take()` (`:1066-1072`) unconditionally engages the fallback
   driver. The fallback drivers carry no `madeNs` ordering, so a
   suspend superseded by a resume is followed by a lifecycle/sigstop
   pause of a game the user already let go; a suspend of a dead app
   fronts the pause activity over whatever came next (or toggles
   whoever now answers RetroArch's port). Shipped profiles all say
   `"fallback": "none"`, so this is latent until a profile uses the
   documented fallback — at which point the failure mode is the
   opposite of the supersede protection `madeNs` exists for. `Sent`
   needs a "do not fall back" outcome distinct from `kFailed`.

## Medium

5. **`letRun` only thaws appctl; a sigstop-held game cannot do its
   part.** `needFor` (`:235-249`) says LaunchOther, Power,
   Orientation and MoveScreen need `LetRun`, but the worker
   (`:934-950`) returns nothing unless the menu driver is appctl,
   on the stated grounds that "the other drivers' pauses leave it
   able to". SIGSTOP does not: probe-verified, menu holds via
   sigstop, `kLetRun` → `kNothing`, no undo, still held. The
   exit-key exits are rescued later by `abandonUndo`'s
   `kBeforeExitKey`, but Orientation/MoveScreen have no abandon
   after them, and a Quick Resume save is asked of a stopped
   process. The clock layer is likewise invisible to `letRun`: a
   lifecycle clock hold stays in front through the action. (No
   shipped profile selects sigstop; the driver is profile-author
   opt-in, which is also where finding 6 bites.)

6. **Driver-choice validation contradicts its own rules.**
   `clockChoice` (`:411-417`) promises the clock "never a freeze"
   and maps appctl→lifecycle, but a profile naming `sigstop` (or
   `sigstop` as fallback) passes through unchanged — probe-verified
   `clockChoice({sigstop, appctl})` → `{sigstop, lifecycle}` — so
   Freeze App Under Clock SIGSTOPs the game, the exact thing the
   comment says nano-144 does not do. In the other direction,
   `choiceFrom` (`:400-406`) maps an *unknown* driver string to
   appctl, the strongest freeze, so a typo'd profile
   (`"lifecyle"`) silently freezes instead of failing safe to
   `none` or being rejected; an unknown fallback maps to `none`,
   so the asymmetry is not even consistent.

7. **The `Drivers` contract is under-specified where the worker
   trusts it most.** `engage`/`undo` return `Sent` (`:853-854`) but
   nothing states what `kOk` promises for a no-op engage
   (RetroArch already paused, driver `none`, shared engagement),
   and `forget(driver)` plus the firmware's single-slot state
   (one respawn record file, one `toggled_`, one `stopped_` set)
   assume one engagement per driver globally — an assumption the
   two-layer worker only maintains while both layers name the same
   target (the identity gap already raised). The respawn record
   itself (`:485-540`) carries no pid, timestamp or boot identity
   and the package is optional: `recoverAction` finishes the pause
   activity or toggles RetroArch back on the strength of the record
   plus a probe, so a record left by a crash between undo and
   `forget`, with RetroArch since paused by the user, toggles it
   back to playing at the next overlay start.

## Medium-low / low

- **Queue growth and scan cost are unbounded.** `post()` has no cap
  or coalescing, and `cancelRetriesFor`, `closeWaits`, `nextDueMs`
  and `retryTarget` are linear scans (the last three on the
  worker's wake path), so a burst of posts while the worker sits in
  a bounded-but-seconds-long driver call makes every later post and
  wake O(n). Posts are user-driven today; nothing in the type
  enforces that.
- **`raiseKindForSummon` defaults unknown codes to the most
  invasive kind.** Any summon code other than 1/2/3 (`:110-118`) is
  PowerHold: holds the game, drops input, takes the mouse. A future
  summon kind added on the producer side freezes games until this
  switch learns it; the safe default for an unrecognised code is
  the non-holding treatment.
- **`isPadEvent` misses joystick-style buttons.** `BTN_TRIGGER`…
  `BTN_BASE6` (`0x120-0x12f`) and the gear buttons are not pad
  events (`:199-211`), so a pad reporting those codes is treated as
  Nano's own input under a touch-only dual-screen raise — the menu
  acts on presses the game also receives, since its input is not
  dropped there. ABS axes 0–5 from a non-pad absolute device are
  conversely counted as pad.
- **Outcome merging drops the second layer's result.** Resume,
  abandon and `hold()` execute both layers but return only the
  menu outcome when it is non-`kNothing` (`:913-932`, `:1052`);
  today that is log-only, but a clock-layer `retry` outcome would
  be silently unscheduled if a clock driver ever returned `kRetry`
  (only appctl does, and `clockChoice` maps it away — the contract
  doesn't say so).

## Checked and cleared

- `Hold` add/remove/close transitions, `raiseHolds`/`raiseTreatment`
  gating, `releaseCall`/`releaseBlocks`/`releaseStopsFirst`
  matrices, pair-skip of a pause+resume while nothing is held,
  retry cancellation by resume/abandon/letRun/close/new pause,
  attempt inheritance bounding retries across reason changes,
  shared-driver single engagement for one target, targeted resume
  leaving the other game held, record parse refusals — all as
  pinned by the unit suite and re-read here; the test review's
  cleared list stands.
- `choiceForPackage` first-exact-wins / last-`*`-wins and prefix
  matching via `NanoPackageMatch.h` match their documented rule
  (precedence cells untested — already raised).
- The header is genuinely pure: no property reads, no platform
  calls, standard library plus Nano's pure headers only, so the
  host suite runs the shipped code.

## Refactors, in leverage order

1. One runnable predicate shared by `nextDueMs` and `take()`, with
   the wait barrier explicit: a `kWait` is never stepped over, and
   `take()` cannot be called into the not-due-retry-only state.
   Combine with the already-raised target-aware `closeWaits()`.
2. One undo-failure policy for every path that drops a layer
   (migration, `leave`, `letRun`, `letGo`): retain the layer and
   its record until the undo is known to have landed, or record
   the debt somewhere a later request retries.
3. Make `mPending` part of the layer it belongs to and clear it on
   any `hold()` that does not schedule a retry, so `heldTarget` /
   `remembers` can never report a phantom ask.
4. Split `Sent::kFailed` into refused (fall back) vs
   superseded/dead (do not), and map `kSuperseded`/`kNotRunning`
   suspends to the latter.
5. `letRun` per driver (sigstop and the clock layer included), and
   enforce `clockChoice`'s never-freeze rule for every driver;
   reject unknown driver names instead of defaulting to appctl.
6. Split the header: shared hold/raise/release rules stay `[core]`;
   the Android queue/worker/record move behind the firmware seam,
   with per-engagement driver state instead of single slots.

## Gaps

Static review plus host probes of the header model; no device run,
no firmware/AOSP build, no thread-level test of `GamePause.cpp`
(whose `kOk`-on-no-op driver answers are cited as contract
evidence, not reviewed as a subject). Tip delta taken from the
local `origin/linux-next` ref (`5567085d`). Dedupe by prior report
text.
