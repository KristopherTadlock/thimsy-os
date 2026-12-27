# Adversarial review: `linux/src/libthimsy-plane/src/shell/interpose.c`

Reviewed at queue base `373eaef6` (2,190 lines). Current `linux-next`
(`54a8247f`) adds 15 lines: a `drmSetClientCap(ATOMIC, 0)` teardown for
Vulkan/SDL window loss. It fixes none of the findings below (and inherits
the fd-identity problems in H3). PR #164 (`remove/drastic-runner`,
`af0ddc04`) does not touch the file. Review only; no fixes.

Deduped against PR #160's adversarial, laptop-pass, file-by-file (D12
god-file/`tp_g` coupling, D17 shell duplication) and `shell_test.c`
reviews (fork-after-start untested, AddFB/CloseFB untested, stack/colour
test gaps). Below is new or materially extended production behaviour.

## Architecture verdict

The interposition seam is the right shape — pure cores (`stack`, `turn`,
`fbtable`) behind a shell TU, pass-through when shader/menu are off,
fallbacks that try to keep the game from seeing hook-caused errors. But
this TU has become the display-policy god-object D12 named: output
filter, dual-stack, turn, colour, refresh lock, shade/menu/BFI dispatch
and re-target retry, all over file-static state (`s_out`, `s_stack`,
`s_colour`, `s_lockmode`, `s_modemap`, prop/plane caches) plus `tp_g`,
with **no device/fd identity anywhere** and decisions latched one-way.
Three recurring classes produce most findings: (1) state keyed by bare
per-device numeric ids, never invalidated on device/mode exit;
(2) state recorded before the kernel accepts it, and permanent
demotion/poisoning on transient or misattributed failure;
(3) error-convention mismatch with real libdrm, masked by the fake.

## High

### H1. Real libdrm returns `-1`+`errno`; hook code expects `-errno`, and `errno` is then clobbered

`drmModePageFlip`/`drmModeSetCrtc`/atomic ioctl go through libdrm's
`drmIoctl`, which returns `-1` with `errno` set. The fake KMS returns
`-EBUSY`/`-EINVAL`, masking this in every test.

- Dual-stack lower-panel retry is dead in production:
  `interpose.c:589` keeps the frame only on `r == -EBUSY`, `:614`
  retries only on `r == -EBUSY`. A real busy flip is `-1/EBUSY`, so the
  lower half misses the frame and, if the game then pauses, the panels
  stay a frame apart — exactly the case the retry exists for.
- Menu refusal accounting's exemption is dead: `menu_kms.c:737-738`
  checks `r == -EINTR`/`r == -EBUSY`. A game flipping non-blockingly
  faster than vblank with the menu up accumulates "refusals" and
  permanently demotes the menu path for the launch.
- `failed_errno()` (`:2152`) handles `r == -1` but reads `errno` after
  post-commit bookkeeping (menu drain, BFI, stack/colour, overlay
  sends) that can change it: a revoked-lease `ENOENT` can become
  `EAGAIN` and suppress re-target; an ordinary `EBUSY` can become
  `ENOENT` and trigger a spurious re-target/teardown. The game also
  receives `-1` with the wrong `errno`.
- Missing-symbol paths return `-ENOSYS` (`:55,105,120,132,141,755,
  1510,1560,1762,2030`) instead of `-1`/`errno = ENOSYS`;
  `eglTerminate`/`eglSwapBuffers` return `EGL_FALSE` (`:205,2093`)
  with no EGL error set.

Fix shape: normalize at the real-function boundary — capture `errno`
immediately, internal `-errno` for hook decisions, restore game-visible
`-1`+`errno` on return; make the fake return `-1`+`errno`.

### H2. Atomic-request tracking is incomplete; missed fences are a memory-safety hazard

The hook reconstructs a request only from interposed
`drmModeAtomicAddProperty` calls in a global 24-entry table
(`hook.h:125`, `interpose.c:1780-1796`). `drmModeAtomicAlloc/
Duplicate/Merge/GetCursor/SetCursor` and `drmModePageFlipTarget`/
`drmModeSetPlane` are not interposed at all.

- A duplicated or merged request starts with no/wrong-keyed entries:
  `MODE_ID`, rectangle, rotation and fences are missed unless re-added.
  `SetCursor` rewind leaves stale pairs the scan (`:2040-2069`) still
  acts on.
- The 24 slots are global across all live requests, not per request;
  double-buffered or multi-CRTC requests silently overflow (`:1791`
  drops with no log/fallback).
- `AddProperty` classifies with `tp_g.drm_fd` (`:1767,1776`), which is
  `-1` before the first AddFB/flip/commit and stale after teardown:
  kind is `PROP_UNKNOWN`, nothing is recorded, and a reused request
  that never re-adds those properties stays invisible in those respects.
- Sharpest impact: a missed `IN_FENCE_FD`/`OUT_FENCE_PTR` lets BFI
  hold the commit (`:2076`; `bfi_kms.c` only protects recorded
  fences). The game may close the in-fence fd after return, so the
  held commit waits on a reused fd number; an out-fence pointer can be
  written after the game freed/reused that memory. Other impacts:
  shade/menu/colour/lock bypass, no attach, re-target not remapping.

### H3. No device identity: fb/prop/plane/output/stack state is bare numbers, never invalidated

FB, connector, CRTC, plane and property ids are per-device namespaces;
nothing here keys by device or generation, and little is forgotten on
teardown (`tp_display_forget_locked:1414-1423` clears only
colour/retry).

- `record_fb/forget_fb:29-49` key solely by fb_id (`tp_fb` has no fd).
  A second DRM fd in-process (Mesa/VAAPI probe, card-then-lease) whose
  AddFB id collides replaces the game's record and drops its import;
  its RmFB forgets the game's FB and clears last/shown/stack/BFI
  state. `tp_g.drm_fd` is overwritten by any AddFB/flip/SetCrtc/commit
  (`:68,96,1515,1572,2038`), unlocked at `:68,96` — a plain data race
  against the hook thread, which can then commit/import on a
  just-replaced or reused fd number. Stack retry (`:412,592,613`),
  `s_modemap`, `s_colour`, `last_game_fb/last_shown_fb` are likewise
  bare numbers.
- `prop_kind`/`plane_is_primary:1685-1743` caches are fd-less and
  negatively cache failure: `prop_kind` caches `PROP_OTHER` when
  `drmModeGetProperty` fails (`:1697-1713`), so first sight of the real
  `FB_ID` on a closed/reused/wrong fd poisons it for the launch —
  shade/menu/BFI/rect/re-target recognition silently stops. Same id on
  a second device inherits the first device's classification. The
  16-entry plane cache has no eviction; the 17th plane does ioctls
  under `tp_g.lock` per relevant add/commit.
- Stacked state is never exited: `s_stack.active` is set at `:1581`
  and never cleared; `ready/below_id/crtcs/top_crtc/below_crtc/
  below_lit` survive mode exit and GBM teardown. A stacked game that
  modesets to a single-panel mode keeps relighting/flipping the lower
  panel from a single-height FB (`:549-562,583`), and `shade_for:1442`
  suppresses shader/turn/BFI for the rest of the launch. After
  destroy + reopen on a new lease, `stack_connector:530-540` still
  presents the tall mode and SetCrtc derives `below_crtc` from stale
  `crtcs[]`, potentially lighting a wrong CRTC. `s_out.active/id`
  similarly hides by stale connector id until the next GetResources.

## Medium-high

### M1. GBM/EGL teardown is both over- and under-scoped

`gbm_create_device:160-166` reuses a slot on fd match, silently
evicting the previous device pointer: create A, ring allocated via A,
create B on same fd, destroy A — no slot matches, no teardown, ring BOs
belong to destroyed A. Conversely destroying any recorded device
(`:182-192`), including a library probe device that never hosted the
ring, tears down BFI/menu/shade/prop caches/display mid-game. Devices
beyond `TP_GBM_MAX` (4) are untracked. `eglTerminate:206-215` tears
down shade (clearing fbtable, `drm_fd`, kept SetCrtc) before and
regardless of the real result: an EGL-only reinit keeping KMS loses all
FB records (retarget then has nothing to recreate), a failing terminate
still destroys hook state, and only the first swapped display is ever
recorded (`:2098`), so a second display is ignored and a secondary
first swap pins `tp_g.dpy` wrong. `eglSwapBuffers:2091-2111` likewise
runs S2/menu-quad on any surface/display, drains the game's
`glGetError` queue, and can leave a hook EGL error pending after a
successful swap.

### M2. RmFB/CloseFB forget irreversibly before the real call succeeds

`drmModeRmFB:134-136` / `drmModeCloseFB:143-145` drop the retarget id
map and `forget_fb` (import, last/shown, stack retry, BFI frame)
before forwarding. If the real call fails (wrong fd, stale id, revoked
lease) the FB still exists but is forgotten; after a retarget the
game's synthetic id no longer maps, so its next flip/RmFB is read as a
real kernel id — wrong or nonexistent FB. The id-reuse rationale is
real but the trade-off should be explicit, and the map drop is
unrecoverable either way.

### M3. Stack/output decisions are poisoned permanently by one bad or wrong-fd read

`stack_found_locked:437` never revalidates once `below_id` is set;
`count_crtcs != 2:451-454` and mode mismatch `:505-510` set `want=0`
forever. `drmSetClientCap(ATOMIC)` first called on a probe fd runs
`stack_resolve_locked:628-653` there, finds no stack, and `:671-675`
permanently disables stacking for the real lease (also leaving
`s_out.absent=1`). The lower panel is read unprobed
(`GetConnectorCurrent:497-498`): an empty mode list fails
`preferred_mode` and disables stacking with a misleading log,
contradicting the stated "a no-modes read decides nothing" rule
(`:526-529`), honoured for the top connector only. Filter/stack also
treat `DRM_MODE_UNKNOWN` as connected (`:355,443,533`): a stale status
for an unplugged TV hides the working panel and the game, probing the
only listed connector, finds it disconnected with no fallback.
Stacked-mode recognition is dimensions-only (`:543-545`, used
`:1577-1584`): a same-size mode at another refresh, on another
CRTC/connector/fd, is replaced with `top_mode` and drives the lower
CRTC; `below_crtc` is derived even if `crtc_id` is neither lease CRTC.

### M4. Frame/mode state recorded before kernel acceptance; disable does not clear it

Legacy flip sets `drm_fd/crtc_id/last_game_fb` before the flip
(`:1515-1517`), including failures and BFI-held frames later dropped.
SetCrtc stores kept connectors/mode/frame period before the call
(`:1604-1615`); only the locked-refused sub-case rolls back, so a
failed modeset leaves `have_setcrtc` describing a mode never lit, and
a later successful set of that mode computes `mode_changed == 0`
(`:1602-1603`) — shade/menu mode-change handling never runs for the
real transition. Atomic scan records rotation/rectangle and
`last_game_fb`/attach before hold/commit success (`:2060-2083`): a
refused commit teaches a rectangle the plane does not hold. Disable
clears nothing: SetCrtc `buffer_id == 0` leaves kept mode/last fbs;
atomic `FB_ID == 0` is ignored (`:2056`), and with the menu live an
atomic disable can have the menu plane added back (`:1953-1975`).
Afterwards a settings change can repeat the kept SetCrtc/solo-commit
the last frame, resurrecting a CRTC the game disabled.

### M5. Fallback retries misattribute transient/hook failures and permanently demote

Retry success is treated as proof the hook version was invalid: shaded
flip/SetCrtc/commit refused `EBUSY`, fallback succeeds after vblank,
shader demoted (`:1491-1492,1624-1625,1884-1885`); host-side
`ENOMEM`/rect-add failures that never reached the kernel demote too
(`:1865-1886`). Locked mode refused transiently disables Refresh Rate
Lock for that mode (`:1534-1548`, atomic `:1981-1993`). Menu commits
carry the game's whole request, so game-caused `EINVAL` counts toward
menu demotion. Colour is marked tried before outcome
(`atomic_extras_make_locked`); an extras failure from shade/menu/game
items means no colour retry at the next modeset. Persistent
non-demoting failures double per-frame work (two vblank waits for one
blocking commit; up to four SetCrtc attempts `:1621-1629`).
`frame_refused_locked:1462-1465` demotes both shade and turn on one
refusal with no isolation retry; BFI copy refusal also sets
`turn_failed`. Only attributable kernel refusals should demote — never
`EBUSY`/`ENOMEM`/hook construction failure.

### M6. Atomic-extras state machine: allocation failure poisons the mode map

`mode_blob_for_locked` records `s_modemap.game_blob → our_blob` before
the commit (`:1321-1359`). If `atomic_extras_make_locked` then fails
alloc/duplicate/merge/add (`:1379`), `x->req=NULL`, `has_mode=0`, the
game's request commits at the game's rate, but
`atomic_extras_done_locked:1398-1409` clears the map only when
`has_mode && !committed && modeset && game_ok` — the mapping survives.
The next non-`ALLOW_MODESET` commit repeating `MODE_ID` gets the
locked blob swapped in, the kernel refuses it as a mode change, and
the caller deliberately does not fall back: every such flip fails
until the game modesets again. Second form: a combined
colour+locked-mode commit refused for the colour's sake is attributed
to the locked mode (`:1405-1408`) — lock permanently off for that
mode, colour never retried. `s_modemap` also stores no CRTC, so blob-id
reuse, fd reuse, an intervening legacy modeset, or the same blob on
another CRTC substitutes a stale locked mode (`:1306-1311,1914`).

## Medium

- **Locked-mode pick is connector-blind; cache keyed only by wanted
  mode** (`:1256-1293`). No CRTC is passed; atomic path takes the first
  connector listing `want` exactly — panel and TV both list identical
  1080p60 CEA timings, so the panel's 50 Hz timing can be chosen for a
  docked game. Cache key is `memcmp(want)` only: first attempt with TV
  asleep/unprobed caches `changed=0`, docking later never locks for
  that mode; a panel pick is reused on the TV. `same_timing` omits
  `hskew/vscan`; `same_shape` ignores aspect/stereo; integer `vrefresh`
  conflates 59.94/60.00.
- **Colour plan has no completeness** (`:975-1038,1072-1094,
  1115-1142,1146-1162`). `set_ctm || set_gamma` with no complete flag:
  one half failing is cached as applied (atomic hash, BFI valid plan)
  and never retried until the file text changes; gains lost entirely
  if gamma fails (not folded into CTM). `tp_colour_changed_locked`
  forgets the BFI plan then early-returns on removed/invalid/
  wrong-output claiming "what is on the CRTC stays" — under BFI
  ctm/gamma the next content refresh identity-clears it. The early
  return also skips stack-below, leaving the lower panel stale.
- **Recorded GEM handles are borrowed** (`record_fb2:76-98`,
  `own_handles=0`). Closing a handle after AddFB is legal; the recorded
  number then fails to export (shader demotes) or, reused, imports the
  wrong buffer into shade/retarget. Own a prime-fd dup or GETFB2
  refresh at import.
- **Lower-panel error state lies** (`:552-562,580-621`). Turning below
  off clears `below_lit` even if SetCrtc fails (old FB keeps scanning
  out, game may RmFB it); failed relight clears it while the old mode
  still scans, gating flips off and freezing the lower half.
  `stack_flip_below_locked` strips `EVENT|ASYNC` but keeps
  `PAGE_FLIP_TARGET_*` with `user_data=NULL`; the non-EBUSY refusal is
  not retried. Retry never rechecks `active/below_lit`.
- **Hidden/stacked/turned views are cosmetic** (`:378-383,732-747`).
  Hidden connector keeps props/EDID/mm/subpixel; non-interposed
  `drmModeConnectorSetProperty` (DPMS) still reaches it. Stacked top
  CRTC reads back unstacked mode, below CRTC its real mode/FB/offset —
  save/restore sees and can restore the hidden half. Turned view swaps
  mode/size/mm but not CRTC `x/y` or subpixel. Mode-blob heuristic
  (`:756-764`) treats any `sizeof(drmModeModeInfo)` blob as a mode:
  same-size vendor/HDR blobs are byte-swapped under a turned view and
  evict real modes from retarget's 4-slot ring.
- **`TEST_ONLY` answers diverge from the real commit** (`:1900-1928`).
  `TEST_ONLY|ALLOW_MODESET` passes through untouched, validating the
  game's mode while the real commit substitutes locked mode +
  colour/shade/menu. Test success can become real failure and vice
  versa.
- **Atomic re-target retry mutates the game's request, not idempotent**
  (`:2174-2189`). Re-added FB/MODE entries record new-lease ids in the
  game's request; a second re-target maps game-id→second-new but the
  request holds first-new, so the retry commits stale ids. Only
  FB/MODE remap — game CTM/GAMMA/other blobs still name old-lease blobs.
  Re-adding loses rect/rotation/fence scan state (fence hazard again).
  `tp_retarget_fb/blob` read id maps without `tp_g.lock` while
  re-target rebuilds them under it: torn from/to pairs on another
  thread. Re-add failures ignored.
- **Fork/locking expectations violated** (`:1766-1816,2131-2145`).
  Public API and AddProperty/Free — pure userspace in libdrm — take
  `tp_g.lock`, may ioctl, and don't check `forked`: fork before start
  starts hook machinery in the child; fork while another thread holds
  the lock deadlocks. `atfork_child` only sets a flag; fork during
  `pthread_once` start/resolve is unhandled, and RmFB/AddFB call
  `tp_hook_start()` unconditionally. `drmModeAtomicFree` silently
  leaks if the real symbol is missing.
- **`drmHandleEvent` BFI edges** (`:2116-2127`, `bfi_kms.c:1068-1159`):
  errno clobbered by handlers after a real `-1`; poll-then-read race
  can hang a blocking call despite synthetic delivery; synthetic
  events counted delivered even when the context version/handler can't
  receive them; `bfi_handle_seen` set by any fd/context; copied
  context capped at hook's `DRM_EVENT_CONTEXT_VERSION`; fast-path race
  can deliver the wake-up cookie with the hook's internal `user_data`.
- **Single-CRTC/single-plane scan** (`:2040-2069`): one plane/FB/MODE/
  rect/rotation, overwritten in slot order; multi-CRTC commits shade
  an arbitrary one, `tp_g.crtc_id` never updated from atomic objects,
  `rect_on_plane` global not per-plane, legacy flips have no rect
  restore after an atomic shaded frame. Connector count >8 leaves
  kept mode/period stale. BFI atomic hold accepts unknown flag bits
  and reports success for a commit the kernel would reject.
- **Duplicate-property last-wins reliance is broader than flagged**
  (`:1860-1863` SH-1): colour-first/game-wins, locked MODE_ID last,
  rect append, menu append, BFI colour merge and re-target re-add all
  depend on undocumented libdrm duplicate ordering. Needs device/libdrm
  verification or a construction that doesn't depend on it.

## Low

- `read_small_file:247-278` rejects exactly-`max` files, no
  `O_NONBLOCK`/regular-file check — a FIFO at the colour/persist path
  blocks the caller holding `tp_g.lock` indefinitely; over-limit
  persist buffer freed unwiped. Persist wipe `memset+free:1204` is
  elidable at `-O2` (needs `explicit_bzero`); lock honoured only for
  `"1"` vs Nano's `"true"`; `strtol` accepts `"50abc"`.
- `tp_colour_path:954-963` caches a `getenv()` pointer for process
  lifetime; game `setenv/clearenv` invalidates it (hook thread keeps a
  basename pointer into it too). Copy to owned storage.
- Legacy AddFB format table misses 8/8 (C8) and 24/24 (RGB888):
  nothing recorded, hook not started, `drm_fd` unset (`:66-70`).
  Flip-time lookup recovers shading; frozen/retarget before first flip
  have no record.
- Success paths clobber `errno` (hook start, filter probes, teardown).

## Checked and cleared

Connector-type table vs `DRM_MODE_CONNECTOR_*`; filter/stack array
ownership (counts cleared, libdrm arrays retained); core
`tp_stack_mode` overflow/clock checks; retry wake-up has no
lost-wakeup race; atomic-cap refusal sets `EOPNOTSUPP`; GBM/EGL
teardown ordering; blob creation copies caller data; `parse_dec`
bounds/locale-independence, `to_s3132` sign-magnitude clamp,
`ramp_entry` bounds, gamma size gate, CTM/LUT composition and
identity-clearing vs `display-colour.md`; plan/modemap/BFI blob
lifetimes (state flaws aside, no leaks); lock-rate bounds;
`TEST_ONLY` not shaded/menu/BFI/gate-blocked; `user_data` preserved,
only the successful attempt queues an event, ASYNC stripped under
menu/BFI; `drmModeAtomicFree(NULL)`; recursive lock covering libdrm's
internal free; AddProperty return index and duplicate-pair update;
property names; normal commit path doesn't mutate the game's request;
recorded fences disable BFI hold; wrappers retry at most once,
excluding forked/`TEST_ONLY`; gate waits outside `tp_g.lock`.

## Refactors, in leverage order

1. Error-normalization layer around every real libdrm call (H1);
   fake returns `-1`+`errno`.
2. Per-device state object keyed by (fd, device identity/generation)
   owning `s_out`, `s_stack`, fb records, GBM slots, prop/plane
   caches; explicit stack/output state machine with exit/invalidate;
   decisions retryable until first successful modeset on the lease fd
   with both panels probed (H3, M3).
3. Shadow atomic-request tracking keyed by request + device,
   interposing Alloc/Duplicate/Merge/Cursor/Free — or stop
   reconstructing from AddProperty; never silently drop entries
   (overflow/unknown kind disables BFI hold and logs) (H2).
4. Transactional frame state: apply scan/SetCrtc state only on kernel
   success; clear on disable; per-CRTC/plane rect/rotation (M4).
5. Attributable fallbacks only; pending-vs-applied modemap/colour
   state; attribute combined-commit refusal before `lock_refused`
   (M5, M6).
6. Own FB references at record time (prime-fd dup), recording fd in
   `tp_fb`; centralise view translation across query APIs; identify
   mode blobs by MODE_ID use, not size.
7. Re-target idempotence: game-visible ids separate from
   request-internal ids, remap all blob types or fail cleanly,
   preserve fence/rect scan state, lock/RCU the id maps.
8. Failure-injection tests: extras alloc failure, colour-only refusal,
   wrong-connector lock pick, dock-after-cache, partial blob failure,
   BFI invalid file, shade+turn refusal, leaving stacked mode,
   duplicate/merged/fence requests, second-fd id collision.

## Gaps

No device/host run, no code executed, no crafted-request PoC; libdrm
`-1`+`errno` and duplicate-ordering behaviour taken from libdrm
semantics, not verified against the shipped build (SH-1); dedupe by
report text.
