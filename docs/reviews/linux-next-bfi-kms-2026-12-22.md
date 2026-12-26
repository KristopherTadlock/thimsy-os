# Adversarial review: `linux/src/libthimsy-plane/src/shell/bfi_kms.c`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,159 lines). Current linux-next
`5567085d` changes it +13/−7 (`dab459b7`: `menu_up_locked` becomes
`tp_menu_stops_bfi`, so a banner/volume bar no longer stops BFI, and
`repeat_locked` can carry the menu plane); none of the findings below is
fixed by that delta, and the menu/restore interaction in Medium 1 is
unchanged in substance. PR #164 (`af0ddc04`) does not touch the file, so
findings survive it. Evidence: static review against `core/bfi.{c,h}`,
`shell/hook.{c,h}`, `shell/interpose.c`, `shell/menu_kms.c`,
`shell/retarget.c`, `shell/shade_pass.c` and the parity-15 design doc,
plus a coverage build of `shell_test` at base in `/tmp` running the 10
BFI scenarios and `retarget_bfi` (all passed; `bfi_kms.c` 549/704 lines,
78.0%, 52.9% of branches). No device run; the VM memory guard was not
bypassed for a full local build.
Deduped, cited not re-raised: interpose `-1`+errno vs `-errno` and its
`drmHandleEvent` BFI edges (errno clobber, poll-then-read race, handler
version masking, cookie leak on the fast path); menu impersonation /
teardown deadlock / commit-plumbing duplication; shade-pass context
latch and copy-failure latch; shell_test fork-after-hook / dead
grid_worker / shade S2 / dlsym gaps; fake_kms revoked-lease, per-file
state, blob OOB, inverted `drmHandleEvent`, log truncation.

## Verdict

The split is right in outline — cadence decisions in pure `core/bfi.c`,
this file as the KMS shell, held frames shown from copies, fences
excluded, strict-flip EBUSY discipline genuinely tested. The weakness
is that almost everything else that decides correctness lives here as
global state with no core model: the event queue and its due times,
colour-black restoration, CRTC/plane/property caches, fd identity, and
teardown. Those state machines have single-path restoration, latched
failures, and identities that are not part of the state — and the test
suite's 22% uncovered lines contain whole advertised behaviours
(gamma, stale/real events, CTM restore, vblank failure), so the happy
path is much better verified than the file.

## Medium-high

### 1. The clock fallback can never deliver a synthetic event, and one transient wait failure latches it for the launch
`tp_bfi_wait_vblank_unlocked` (`:954-970`) returns −1 on any
`drmWaitVBlank` failure and `tp_bfi_thread_locked` latches
`bfi_vbl_failed` (`:977-980`) until teardown — including a one-off
`EINTR`. In that mode the thread ticks by the clock (`:991-994`), but
nothing advances the event clock: `note_vblank_locked` is only called
with `vbl_ns > 0` (`:976`), so `bfi_vbl_ns`/`bfi_vbl_count` freeze.
Synthetic events are due only when `bfi_vbl_ns > after_ns`
(`deliver_due`, `:1093`), and `after_ns` is the hold time (`:841`), so
no synthetic event queued after the failure is ever delivered;
`stale_events_locked` (`:279-293`) likewise never fires because
`bfi_vbl_count` never moves, so the fallback-to-own-events escape
never engages either. `arm_wake_locked` uses the same failing wait, so
the game's fd never turns readable. A game that paces on
`drmHandleEvent` stalls while BFI keeps showing frames by the clock.
The fake's `drmWaitVBlank` never fails (`fake_kms.c:932-958`), so this
whole mode is untested (see Tests).

### 2. Colour black has one restoration path, and several ordinary transitions strand it
Black in ctm/gamma mode is restored only by the colour merge in
`commit_pending_locked` (`:683-698`), a stall `repeat_locked`
(`:732-733`), or `restore_locked` on flush (`:620`). Each gap leaves
the panel at the Black Floor with `bfi_black_on` either stuck set
(suppressing further black decisions, `:750`) or wrongly cleared
(suppressing restoration):

- A frame that passes through while BFI is active — target flip,
  `drmModeSetCrtc`, atomic modeset (`interpose.c:1520-1525,1647-1648,
  2076-2084`) — clears `bfi_black_on` only for layer mode
  (`tp_bfi_passed_locked`, `:919-931`); the passed frame and following
  refreshes show under the black CTM/gamma. A modeset also zeroes
  `bfi_crtc` (`:920`) with no replacement supplied, so a thread tick
  before the next held flip commits black/repeat/restore against CRTC
  0 or the previous plane/FB_ID property (`:550-555`), counting
  avoidable misses toward disabling BFI.
- If the game switches atomic→legacy while CTM black is on, the legacy
  content commit (`:675`) carries no colour merge and `black_on` stays
  set; `black_locked` early-returns and, while the game keeps
  flipping, the stall repeat never comes — permanently dark.
- If the merge allocation / `tp_colour_add_locked` /
  `drmModeAtomicMerge` fails (`:686-691`), the frame commits without
  colour, success is reported, no miss is counted, and the same stuck
  state follows.
- A live mode switch ctm/gamma→layer while an owed real event forces a
  black re-commit (`:748-758`) overwrites `bfi_black_mode` with layer
  while the CTM/gamma is still scaled; the next content commit clears
  `black_on` without restoring colour (`:695-696`) — nothing ever
  restores it.
- `restore_locked` giving up after its tries (`:627-637`) and
  `tp_bfi_teardown_locked` (`:1029-1051`, which drops the black
  blob/fb and clears `black_on` without restoring colour or the layer
  frame) both forget the obligation. Teardown is reachable on the same
  CRTC/lease via `gbm_device_destroy` (`interpose.c:185`), so a video
  reinit during a CTM black refresh leaves every later frame dark
  until a colour-file change or modeset.

### 3. A held atomic request pins no ids: blobs and non-primary framebuffers can be destroyed under it
`tp_bfi_hold_atomic_locked` duplicates the request (`:888-901`) and
tells the game the commit succeeded. The duplicate holds raw ids. The
fence hazard is handled (fence commits disable BFI, `:879-887`), but
property blobs are not: there is no `drmModeDestroyPropertyBlob`
interposer, so a game that destroys a CTM/MODE_ID/other blob after its
commit returns — legal once a real commit has taken the kernel's
reference — leaves BFI to commit a stale id at the next content
refresh: `EINVAL` and a dropped frame, or, if the id was reused, a
different blob than the game asked for. The same applies to
framebuffers in the request other than the primary: `forget_fb`
clears last-game/last-shown and calls `tp_bfi_fb_removed_locked`
(`interpose.c:39-48`), but that only drops the pending frame when the
removed id equals `pending.fb_id` (`:934-937`); an overlay/cursor fb
removed after the hold is committed stale later (`:683-693`).

### 4. Dropped frames get their synthetic event immediately, defeating pacing
The core returns the dropped frame's event time
(`tp_bfi_flip(..., dropped_id, dropped_event_ns)`, `core/bfi.h:80-84`,
`core/bfi.c:106-121`); the shell passes `NULL` for both (`:812-816,
826-835`). A replaced frame's event is queued with `after_ns = -1`
(`drop_pending_locked`, `:650-658`), which `deliver_due` treats as due
whenever `bfi_vbl_ns > -1` — including before any vblank. Two flips
inside one refresh therefore hand the first frame's event back at CPU
rate; an event-driven game flips again immediately, repeatedly
replacing the held frame. The shown-frame copy protects scanout, but
the pacing/buffer-reuse contract in the header (`:20-24`) and design
doc is not what the code does, and the test game (which never polls
and has no upper bound on flips) cannot see it.

### 5. CRTC, plane→CRTC and colour-property caches latch failures and stale identities
- `plane_crtc_locked` (`:140-153`) caches one plane→CRTC mapping until
  teardown, including the fallback to `tp_g.crtc_id` when
  `drmModeGetPlane` fails or the plane is not yet on a CRTC
  (`crtc_id == 0` before the enabling commit). Moving the plane to
  another output, or a transient first read, makes BFI wait on, black,
  and colour-restore the wrong CRTC for the launch.
- `read_crtc_locked` (`:107-134`) caches by CRTC id only: a failed
  `GetCrtc`/`GetResources`, `mode_valid == 0`, or a same-CRTC mode
  change that does not pass through `tp_bfi_passed_locked(1)` leaves
  `bfi_crtc_index = -1` (vblank waits encode CRTC 0, `:247-250`),
  mode size 0, and the default 60 Hz period, never re-read.
- `read_colour_props_locked` (`:297-320`) marks the CRTC read before
  fetching; a NULL properties reply latches "no CTM/GAMMA" and a
  permanent logged-once layer fallback for that CRTC. The
  mode-fallback log latch (`bfi_logged_mode_fallback`) is likewise
  never reset per CRTC or teardown.
- `bfi_kind`/`bfi_plane`/`bfi_fb_prop` update only on a successful
  hold (`:852-855,900-901`); a passed flip that switches kind or a
  modeset that changes the primary plane leaves black/repeat/restore
  using the previous kind/plane until the next held flip.

## Medium

1. **Menu path (d) and BFI layer restore overwrite each other.** The
   hook thread ticks BFI before the menu under one lock hold
   (`hook.c:336-341,392-398`). If BFI is stopping for the menu and its
   layer restore is refused, `black_on` stays set (`:601-638`); the
   menu's blocking primary commit then puts Nano's frame on the
   primary (`menu_kms.c:804-846`), and the next BFI tick's
   `restore_locked` puts `last_shown_fb`/`last_game_fb` back over it
   (`:611-618`) while the menu core believes its buffer is up. The
   inverse also exists: a menu put-back on hide does not clear
   `bfi_black_on`, so the next black decision is suppressed by the
   early return (`:750`) and a bright refresh shows where black was
   intended. (At tip the repeat path carries the menu plane; restore
   still does not arbitrate.)
2. **Teardown leaves stale active state; `eglTerminate` leaves more.**
   `tp_bfi_teardown_locked` does not clear `bfi_active`, and
   `tp_bfi_thread_locked` returns before `refresh_locked` once
   `bfi_started` is false (`:972-975`), so the stale flag persists
   until the next hold. The hook's re-shade path trusts it
   (`hook.c:369-382`): after a retarget, a settings change while the
   game is paused copies the frame, suppresses the commit, and marks
   the generation shown — silently swallowed, no retry. The same
   one-iteration version occurs when black misses disable BFI
   (`:755-757` does not clear `bfi_active`). Separately,
   `eglTerminate` tears down only the shader (`interpose.c:203-215`);
   shade teardown frees the rings and clears `drm_fd`/`last_game_fb`
   but not `last_shown_fb` or BFI pending/plane/CRTC, so
   restore/repeat/send-owed (`:611-618,726-772`) and black sizing
   (`:447-455`) can name a removed, possibly reused, ring fb, and a
   later `AddFB` restoring `drm_fd` can reactivate BFI on a new device
   with old pending/black state before any frame is presented there.
3. **Atomic commits without a nonzero primary FB_ID bypass BFI.**
   The interposer holds/reports only when the scan found a primary
   `FB_ID` or a modeset (`interpose.c:2055-2084`); disabling the
   primary (`FB_ID = 0`), overlay/cursor-only, or CRTC-state commits
   go straight to the kernel behind/over BFI's held frame and black,
   can draw `EBUSY`, be overwritten by the older held request's stale
   plane properties, or turn the plane off only for
   repeat/restore/send-owed to turn a frame back on. `drmModeSetCrtc`
   with `buffer_id == 0` likewise never reaches
   `tp_bfi_passed_locked` (`interpose.c:1616-1648`), so BFI never
   learns the CRTC went off.
4. **Fd identity is not part of BFI state.** Held frames/events
   remember the game fd and pending commits use it (`:666-693`), but
   black/repeat/restore/send-owed, wake-arming, real-event selection
   (`take_real_event_locked(tp_g.drm_fd)`, `:601-610,726-765`) and the
   colour plan (`interpose.c:1115-1141`) use `tp_g.drm_fd`, and the
   black fb/blob caches are not keyed by fd (`:447-459,503-509`).
   `drmModeAddFB/AddFB2` write `tp_g.drm_fd` without `tp_g.lock`
   (`interpose.c:67-69,95-97`), racing the BFI thread and letting an
   AddFB on another fd redirect commits, vblank waits and colour
   blobs; coincident CRTC/plane ids on a new file reuse old-file
   black ids. If the fds diverge, real events queued for the game fd
   are never taken by the black/repeat/restore paths and the game can
   stall on an event it is owed.
5. **Colour restore erases colour BFI never replaced; a colour change
   brightens black.** Black replaces one property (`:572-590`), but
   `tp_colour_add_locked`'s restore plan sets both CTM and GAMMA_LUT,
   identity/0 for whichever the colour file does not set
   (`interpose.c:1096-1141`) — including when there is no colour file
   or it is unreadable/for another output, where the colour code's own
   rule is "leave the CRTC alone" (`interpose.c:983-995`). CTM mode
   can thus erase a game-set GAMMA_LUT and vice versa, and games that
   set colour once at modeset do not restore it. Separately,
   `tp_colour_changed_locked` applies new colour immediately with
   blocking property sets under `tp_g.lock` before the BFI tick
   (`interpose.c:1146-1161`, `hook.c:288-295,334-341`): during a
   CTM/gamma black refresh that brightens the black frame, and the
   tick may not re-commit black because `black_on` is still set
   (`:750`).
6. **Black layer buffer: dropped before its replacement exists, fill
   failure is success.** `ensure_black_fb_locked` drops the old fb
   before creating the new one (`:447-482`); on create/AddFB2 failure
   the black buffer is gone, and on the `RmFB` fallback path
   (`drop_black_fb_locked`, `:388-404`) dropping the fb that is on
   screen turns the plane off while `black_on` may still be set.
   `fill_black_locked` failure only logs (`:408-445`): with an alpha
   format the unfilled dumb buffer is transparent, so the "black"
   refresh shows the content through it, `ensure` still returns
   success, and no miss is counted. An unknown frame format
   (`format_bpp == 0`, `:344-358`) silently becomes XRGB8888, which a
   legacy flip may refuse as a format change — counted as black
   misses toward disabling BFI rather than diagnosed.
7. **Refusal accounting punishes the wrong failures; restore blocks
   under the lock.** `black_locked` counts any `commit_black_locked`
   failure as a miss (`:748-758`), including re-committing an
   already-on-screen black solely to carry an owed real event: three
   transient `EBUSY`s inside a second disable BFI for the launch even
   though black was showing. Conversely repeat/send-owed failures are
   neither logged nor counted; the owed event is put back until its
   five tries expire and it is dropped (`:229-237`). `restore_locked`'s
   colour retry is a blocking atomic commit under `tp_g.lock`
   (`:620`), so a pending commit on a CRTC that is not completing
   (panel off, DPMS) stalls every flip thread behind the lock; and
   the vblank wait itself (`:954-970`) has no timeout while the same
   hook thread also owes settings, menu watchdog, overlay/rescue
   reads, shader compile, re-shade, sampling and stack retries
   (`hook.c:306-398`) — work before the wait makes the thread miss
   vblanks (doubled black/content intervals while synthetic events
   keep the game running), and a wait that never returns starves all
   of it.

## Medium-low / low

- Synthetic events left queued when BFI stops keep the thread ticking
  every vblank indefinitely: stale conversion runs only on the active
  path (`:989-990`), so if the game stops calling `drmHandleEvent`
  after BFI turns off or the menu comes up, the events never become
  real or expire and wake events are re-armed each tick (`:981-987`).
  A full 32-event queue drops a dropped frame's event with only a log
  (`:195,653-658`).
- Flush/passed paths do not always report the held frame's fate to the
  core (`flush_locked` `:777-788` neither `tp_bfi_shown` nor
  `tp_bfi_drop_pending`; inactive `tp_bfi_passed_locked` `:919-926`
  drops the shell frame only). Menu/enable restarts usually mask it,
  but a transient inactive period (fd gone and back) can leave
  `core.pending_id` naming a frame the shell no longer holds, and
  `tp_bfi_vblank` then decides CONTENT for it while
  `show_pending_locked` no-ops — suppressing black/repeat until the
  next flip. `adopt_held_locked` (`:810-818`) only repairs the case
  where a shell pending frame still exists.
- One global pending frame/kind/CRTC/plane for the process: flips on
  two CRTCs (or two fds) replace each other, black runs on the last
  CRTC only, and the other output's frame/event accounting is the
  single queue's. Dual-stack is excluded by design; two independent
  outputs are not distinguished from it.
- Live Mode/Black Floor changes are not reapplied to a black refresh
  already on screen (`black_on` early return, `:750`); they wait for
  the next black commit. Settings publication does not wake the
  thread (`:74-85`), relying on same-thread load in the hook loop and
  on the next flip when turning on.
- Teardown does not reset `bfi_handle_seen`, `bfi_fallback_hold`, the
  log latches, `bfi_black_mode`, restore tries, or the vblank
  clock/count, so a same-process device reinit inherits the previous
  game's event behaviour and suppressed diagnostics.

## Tests

Coverage at base (10 BFI scenarios + `retarget_bfi`, all passing):
549/704 lines, 52.9% branches. What executes well: legacy layer at
59.96 Hz, atomic layer at 120 Hz, atomic CTM happy path, bypass,
enable toggle, 8× stop/start, rescue-link-not-menu, OUT_FENCE
exclusion, retarget first-flip pass; strict-flip EBUSY checking
genuinely guards commit-vs-pending in those paths. CI wiring is real
(`tests/run.sh:239-240`, `host-tests.yml:49,79`); `core_test.c` covers
only cadence/parse, and the shell is UBSan-only.

False confidence, with verified escapes where noted:

- **Real events and stale conversion never execute.** The only games
  are prompt `drmHandleEvent` readers and `bfi_bypass` (never calls
  it, so frames keep their own events from the start). The designed
  middle case — calls once, then stops/raw-reads for ≥30 vblanks — has
  no scenario. `take_real_event_locked` success, all of
  `put_back_event_locked`, `send_owed_locked`, owed branches in
  commit/black/repeat/restore, stale conversion, and
  `drop_pending_locked`'s own-event requeue are uncovered: deleting
  `stale_events_locked`, `send_owed_locked` or `put_back_event_locked`
  passes all 11 scenarios.
- **Gamma, mode fallback and CTM values untested.** No scenario sets
  `mode=gamma` (fake supports it); every `effective_mode_locked`
  fallback branch is dead; CTM content is never asserted (floor 0 in
  `bfi_ctm`, only final `m[0]==m[4]` checked) — making `s3132` always
  return 0 passes `bfi_ctm` and `bfi_stops_atomic`. No live mode/floor
  change, so blob/fb recreate paths are dead.
- **CTM/gamma restore and repeat never execute.** `colour_back_locked`
  is 0%; the CTM scenario's final-colour check passes via flush merging
  colour into a still-flipping frame, not via restore. A stalled game
  or menu/off during CTM black — the case restore exists for — has no
  scenario; `colour_back_locked` as a no-op returning 0 passes.
- **Menu-up, stacked, modeset, second CRTC, vblank failure untested.**
  Only rescue-link-not-menu is exercised; `menu_up_locked` returning
  only `tp_g.menu.rescue` passes. Thread-started/`drm_fd<0`/stacked
  branches, modeset during BFI, CRTC index >0 (`crtc_bits` always
  encodes 0), adopt-held-on-resume, and the clock fallback (fake wait
  never fails) are all dead.
- **`drmHandleEvent` semantics untested.** The test game never polls,
  loops with `usleep` retries and ignores the return value; the wake
  cookie is checked only as a log count. Wrong cookie pointer and
  immediate synthetic delivery both pass `bfi_legacy` (verified);
  `readable()` and the delivered-don't-block branch are 0%; only
  version 2 with `page_flip_handler` is ever used; seq/sec/usec/CRTC
  and ordering are unasserted (bitmap only).
- **No fault injection.** Strict flips assert `busy==0` and the fake's
  fault knobs are unused by BFI scenarios: content refused twice,
  black-miss disable wiring, flush/restore refusals, dumb
  create/map/AddFB2 failure, blob failure, arm-wake refusal and
  atomic alloc/add failure are all dead.
- **Hold variants and black-layer variety missing.** Only legacy
  EVENT and atomic EVENT|NONBLOCK FB_ID+CRTC_ID shapes are held;
  target/ASYNC/TEST_ONLY/ALLOW_MODESET/blocking-atomic
  (`tp_bfi_wait_after_hold` 0%)/IN_FENCE_FD/no-CRTC_ID/queue-overflow/
  fb-removed guards can each be deleted green. Black layer is one
  format/size (640×480 XRGB8888), first pixel only, exact fake pitch;
  565/alpha/unknown formats, larger-than-mode, scaled rect, and any
  combination with shader/turn/rect are unexercised, and content
  identity is not checked (any non-black fb counts as content, so a
  stale copy every refresh passes).
- **Fake divergences masking this file** (beyond deduped items):
  `drmWaitVBlank` ignores fd/revocation, never errors, silently waits
  at 60 Hz for an unknown CRTC index; `drmHandleEvent` always returns
  0 immediately and drops oldest events at 128, masking wake flooding;
  atomic commit silently ignores unknown objects/properties, applies
  state immediately rather than at latch, and returns 0 for an event
  flag with no CRTC; `drmIoctl` returns success for unknown requests
  and accepts any dumb size/bpp with exact pitch; CloseFB/RmFB are
  identical in the fake, contradicting the distinction
  `drop_black_fb_locked` relies on.
- Timing assertions are loose (≥40 refreshes/≥60 flips in 1.5 s at
  59.96 Hz; events may be flips−1), teardown event conversion is
  uncovered, and no scenario asserts handle/fb/blob leak counts after
  teardown or off.

## Checked / cleared

- Cadence core boundary: content/black/repeat decisions, miss counter
  and settings parse are pure and core-tested; shell reports shown
  frames back (`tp_bfi_shown`) and retries a refused content commit
  once before dropping with its event still owed.
- Fence-bearing atomic commits disable BFI for the launch rather than
  holding a commit whose fence semantics would change (`:879-887`);
  target flips, TEST_ONLY and ALLOW_MODESET are not held.
- Held content is shown from a copy (`bfi_copy` around the interposer
  frame paths, `:666-702`), so synthetic-event buffer reuse does not
  tear the shown frame; event handlers run with the lock free
  (`deliver_due`, `:1081-1107`).
- Lock ordering: `settings_lock` is taken under `tp_g.lock` in
  refresh/tick and alone in publish; no inverse ordering found. Menu
  predicate itself (rescue link alone is not a menu) is as designed.
- Bounds: event queue capacity checked, real-event give-up after five
  tries, gamma size capped at 4096 before allocation, `s3132` clamps
  NaN/negative/over-1 floors, black fb grows only.
- Black blob/fb caches keyed by mode+floor (fb also size+format);
  colour plan kept until the colour file changes rather than rebuilt
  per refresh.

## Refactors, in leverage order

1. One event clock domain in the core: dropped-frame due times from
   `tp_bfi_flip`, synthetic delivery and stale conversion driven by
   the same clock the thread ticks on (vblank or fallback), so clock
   mode delivers and expires events instead of freezing them.
2. Explicit black/colour obligation state instead of `bfi_black_on`:
   what was replaced (layer fb vs CTM vs gamma, on which CRTC/fd),
   restored on content, pass-through, kind/mode switch, flush,
   teardown and give-up-retry — with the menu as a co-owner of the
   primary plane arbitrated in one place.
3. Pin or refuse held-request ids: interpose blob/fb destruction for
   every id in a held request, or disable BFI for commits carrying
   blobs/other-plane fbs as it already does for fences.
4. Cache invalidation: plane→CRTC, CRTC mode/index and colour props
   keyed by fd+CRTC with failure retry, re-read on modeset/passed
   kind or plane changes; fd identity carried in BFI state and in the
   black fb/blob caches.
5. Fault-injecting fake coverage for the dead behaviours: gamma and
   fallback values, stale/real events, CTM restore/repeat, menu/stack/
   modeset/second-CRTC, vblank failure, and refusal paths — with
   content identity and event timing asserted, not just alternation.

## Gaps

Static review plus the coverage run above; no device, no real
driver/vblank behaviour (CRTC-off wait and blocking-commit completion
are reasoned, not measured), no multi-output hardware, dedupe by prior
report text. Tip delta read as a diff, not re-reviewed as a whole.
