# Adversarial review: `linux/src/libthimsy-plane/tests/fake/fake_kms.c` (1,771 lines)

Reviewed at queue base `373eaef6`. The file is byte-identical at current
linux-next `6a4f8450` and on PR #164 (`remove/drastic-runner`, `af0ddc04`),
so every finding applies unchanged to all three. Review only; no fixes.
Static review with production callers (`src/shell/`) and `shell_test.c`
usage traced at the same commit; no code executed.

Deduped against prior PR #160 reports, cited not re-raised: the
`-errno` vs real libdrm `-1`+`errno` convention masking dead
retry/exemption code (`interpose.c` H1); atomic commits accepting
kernel-invalid items — unknown object/property skipped, no
`possible_crtcs`/format/SRC/rect/zpos-range/alpha/blend validation,
`SetPlane` ignoring x/y/src, `SetCrtc` ignoring connectors
(`shell_test.c` #5); eager completion, strict flips off outside BFI,
events dropped past 128 (`shell_test.c` #6); fd identity ignored,
unknown ioctls/caps succeeding, prime import of any fd, AddFB2
offsets/flags/pitch (`shell_test.c` #13); refusal knobs limited to
`fk_refuse_plane` (#16); unlocked log-buffer reads; `fk_handles_open`/
`fk_fbs_live` never called. Below is new or materially extended.

## Architecture verdict

The right shape and, in places, unusually faithful: caps gating
(atomic properties and primary/cursor planes hidden until the caps,
atomic refused to an `X`-named thread as the kernel does), TEST_ONLY
applying nothing and refusing events/out-fences, last-value-wins
atomic dedupe, immutable-zpos and MODE_ID-without-ALLOW_MODESET
refusal, CTM/gamma blob length rules, a real vblank clock with
due-ordered event delivery and handlers run lock-free, lowest-free
id reuse, misuse violations that survive text truncation. It is the
oracle the whole shell suite stands on, which is exactly why its
gaps matter: the recurring classes are (1) state that is process-global
where the kernel's is per-open-file, so retarget/lease behaviour is
tested against a device that never actually changes; (2) whole
property families and failure modes absent, so production branches
keyed on them cannot arise; (3) setup/oracle surfaces that fail
silently — truncated device descriptions, truncated log, zero-valued
sentinels — turning assertions vacuous instead of red.

## High

1. **Revoked lease refuses only flip/SetCrtc/atomic; everything else
   succeeds on the dead file** (`:418-424`, checked only at `:1602`,
   `:1682`, `:1716`). `drmModeSetPlane` (`:1748`),
   `drmModeObjectSetProperty` (`:1369`), `drmWaitVBlank` (`:932`),
   `drmHandleEvent` (`:855`), AddFB/CreateBlob and every getter never
   call `revoked()`. Passing mutations: the menu cursor path keeps
   committing on the revoked fd where the kernel refuses and
   `count_refusal` should demote; the colour legacy fallback
   "applies" CTM/gamma on a dead lease, masking a broken
   atomic-refusal fallback; BFI's vblank thread never sees a failing
   wait, so deleting the `bfi_vbl_failed` clock-fallback handling
   (which `bfi_kms.c` comments explicitly expect revoked waits to
   fail) passes every test. The knob is also single-file: a second
   `fk_revoke_file` un-revokes the first, so in a third-lease phase a
   hook flipping on the first lease succeeds; and the
   flag/dev/ino triple is read/written unlocked (`:408-424`) while
   hook/BFI threads commit.

2. **No per-file state: caps and object validity survive retarget**
   (material extension of `shell_test.c` #13). Client caps are
   process-global (`:121`, `:861-881`); FB/blob/GEM-handle validity
   (`:352`, `:617`, `:120`) is keyed by bare id, not by the fd/lease
   that created them. After `dup3` onto the new lease the fake still
   has atomic+universal caps set and every old FB/blob/handle live.
   Passing mutations: dropping the re-`drmSetClientCap(ATOMIC)` on
   the new lease (real: atomic commits EINVAL, atomic props hidden);
   dropping mode-blob remapping in retarget (the old blob id still
   resolves in `crtc_item_ok`, `:635`); reusing an old GEM handle in
   AddFB2 instead of prime-importing (real: ENOENT); the hook leaking
   atomic/universal caps onto the game's fd, exposing primary/cursor
   planes the kernel would hide. There is no second device and no
   lease object subset — a revoked fd still lists every
   plane/CRTC/connector — and log lines carry no fd/thread, so a
   commit on the wrong card/lease is indistinguishable in the oracle
   (game vs hook is guessed from `ud=`).

## Medium-high

3. **`drmModeGetPropertyBlob` out-of-bounds on large blob id**
   (`:1284`). `(int)(blob_id - BLOB_BASE) < s_nplanes` goes negative
   for `blob_id >= 0x800003e8`, passes, and `&s_planes[blob_id -
   BLOB_BASE]` is dereferenced at `:1290-1298`. Production casts the
   game's `uint64` blob value to `uint32` (`interpose.c:1327`), so a
   bogus/truncated MODE_ID segfaults or OOB-reads the test process
   instead of returning NULL as libdrm does — a fake bug that can
   mask or misattribute a production failure.

4. **`drmHandleEvent` blocking semantics inverted, sleeps to a stale
   snapshot** (`:771-810`, `:855-859`). An empty queue returns 0
   immediately even on a blocking fd (real libdrm blocks in `read`);
   a queued-but-not-due event sleeps until due even on an
   `O_NONBLOCK` fd (real: returns 0, no data). It snapshots the
   earliest due time once (`:775-781`) and sleeps to it, so an event
   queued while sleeping with an earlier due time is delivered late
   where a real `read` wakes on first arrival. Passing mutation:
   removing BFI's `delivered > 0 && !readable(fd)` guard — the real
   game thread blocks or EAGAIN-loops, the fake returns/delivers
   politely. It also manufactures the wakeup itself, so a broken
   `arm_wake_locked` is hard to catch through direct calls.

5. **Log order is not state order; truncation makes negative
   assertions vacuous.** Atomic/flip/SetCrtc/SetPlane log *before*
   taking `s_lock` and applying state (`:1621`, `:1683`,
   `:1718-1723`, `:1759`); addfb/rmfb/createblob log after
   (`:1415`, `:1460`, `:1347`). Concurrent game + hook/BFI commits
   can log A-then-B but apply B-then-A, so sequence assertions read
   a presentation order that never happened. `s_log` is 256 KiB
   (`:147`); once full, `fk_logf` silently drops whole lines
   (`:157`) with no overflow flag, and the atomic item list is
   silently truncated into `text[2048]` (`:1599`, `:1619-1621`).
   The suite leans on negative assertions (`fk_log_count("atomic")
   == 0`, `log_find(...) < 0`, `busy == 0`); a fast game loop fills
   256 KiB inside a long scenario's 30 s alarm, after which a
   forbidden op is dropped and the check passes on a mutation.
   Snapshot reads are likewise non-atomic: `fk_log_lines`/`line`/
   `count`/`index` (`:204-254`) rescan independently, `fk_log_line`
   returns a shared static buffer (`:202`), and `fk_log_clear`
   renumbers outstanding marks while game threads are flipping.

## Medium

6. **Setup knobs fail silently: capacity, unknown id, duplicate
   id.** `fk_add_crtc`/`fk_add_plane`/`fk_add_connector`/
   `fk_add_connector_mode` (`:291`, `:305`, `:506`, `:521`) silently
   drop entries past 4 CRTCs / 16 planes / 4 connectors / 8 modes;
   every id-addressed knob (`fk_refuse_plane:356`,
   `fk_set_plane_fb:364`, `fk_flip_busy:375`,
   `fk_crtc_refresh_mhz:383`, `fk_add_connector_mode:517`,
   `fk_set_connector_connected:541`, `fk_connector_no_modes:549`,
   `fk_crtc_colour:559`) silently no-ops on an unknown id; all
   return `void`, no violation. Duplicate ids are accepted:
   lookups return the first match (`:316-330`), resources list
   both, and a plane id colliding with a CRTC id is dispatched as a
   CRTC property in atomic commits (`:1629-1633`) and never
   applied. A future device with 17 planes, 9 HDMI modes, or a
   typo'd plane id silently tests a different device than
   described. Latent today (current devices are far under the
   caps), which is when it is cheapest to make loud.

7. **Whole property families missing; discovery paths cannot
   arise.** No `rotation` property (not in `kNames:50-52`, no
   `fk_plane` field, never listed, `drmModeGetProperty` NULL), so
   production `PROP_ROTATION` handling (`interpose.c:1700,2061`)
   is untestable end-to-end; an atomic item for it logs `?` and is
   silently ignored, commit succeeding. No plane `IN_FENCE_FD`
   (production treats it as `PROP_FENCE`; BFI must not hold such
   commits) and `OUT_FENCE_PTR` is accepted in commits but never
   enumerated on CRTCs (`:1127-1141`), so the fence scenario must
   hard-code the id and discovery-by-enumeration is untested. No
   `FB_DAMAGE_CLIPS`, connector `CRTC_ID`/`DPMS`/`EDID` — a
   modeset commit missing/wrong on the connector item, the exact
   thing atomic-extras copying must preserve, passes. `IN_FORMATS`
   is always present and its blob always lists both XRGB and ARGB
   (`:1159`, `:1259`, `:1303`) even for a plane taking neither,
   with support only in modifier bits; there is no knob for a
   driver without `IN_FORMATS`, so production's listed-format
   fallback (`menu_kms.c:531-534`) is never the final word.
   Property metadata is thin where it exists: `FB_ID`/`CRTC_ID`
   carry no object-type value, `SRC_*`/`CRTC_*` range props have
   `count_values=0`, `type` is `ENUM|IMMUTABLE` with no enums
   (`:1214-1217`).

8. **Atomic property membership not checked** (extension of
   `shell_test.c` #5; `:1589-1594`, `:1625-1637`). Another plane's
   zpos property id (`P_ZPOS_BASE+other_slot`) is accepted and
   applied to this plane; `alpha`/`pixel blend mode` are accepted
   on planes that don't have them (`d.alpha`/`d.blend` ignored);
   immutable `type`/`IN_FORMATS` sets are silently swallowed;
   `ACTIVE` accepts any value (`crtc_item_ok:644`), and
   `ACTIVE=1`+`MODE_ID=0` or `ACTIVE=0` with live planes are
   accepted. Passing mutations: menu using `game_zpos_prop` from
   the wrong plane's probe; extras duplication dropping the
   connector item or ACTIVE/MODE_ID. Flip/commit flags are
   likewise unvalidated (`:1596`, `:1678`, `:1748`):
   `PAGE_FLIP_ASYNC` is treated as a synchronous next-vblank flip
   including strict-latch EBUSY (which async bypasses or EINVALs
   on unsupported hardware), `PAGE_FLIP_TARGET_*` and garbage bits
   accepted — deleting the ASYNC-stripping in menu/BFI/stacked
   paths produces identical fake timing and events.

9. **`drmModeCloseFB` is `drmModeRmFB`** (`:1469-1472` → `:1444-
   1458`): it disables any plane showing the FB and frees the id
   for immediate reuse. Production relies on the opposite
   (`bfi_kms.c:390-394`: "CloseFB leaves the plane as it is… RmFB
   would turn a plane showing it off"). Swapping the CloseFB/RmFB
   preference, or reusing the id while the plane still shows the
   old FB, passes every scenario; on the kernel the plane blanks
   or the id aliases differently. Multi-plane FBs are likewise
   unrepresentable: `add_fb` stores/validates only
   `handle[0]`/`pitch[0]` (`:1392-1417`), `drmModeGetFB2` returns
   `handles[1..3]=pitches[1..3]=offsets[*]=0` (`:1492-1493`),
   while production branches on exactly those fields
   (`shade_pass.c:531-564` per-plane import, `menu_kms.c:941-945`
   `handles[1]` check) — dropping plane 1 of an NV12/YUV game FB
   passes.

10. **CRTC/connector readback is static or synthesized.**
    `drmModeObjectGetProperties` always reports `MODE_ID=0`,
    `ACTIVE=1`, `CTM=0`, `GAMMA_LUT=0` (`:1127-1141`) regardless of
    commits applied; `drmModeGetCrtc` always `mode_valid=1`,
    `fb_id=x=y=0`, sync/name/flags zeroed, totals/clock fabricated
    from w/h (`:1042-1053`) — even after disable, and inconsistent
    with the same mode from `drmModeGetConnector` (`:524-536`).
    SetCrtc/atomic `MODE_ID` accept zero clock/htotal/vtotal
    (`:623-675`, `:1709-1746`), then GetCrtc reports plausible
    timings back, so Refresh Rate Lock corrupting clock/totals in
    the locked mode is accepted and read back clean where the
    kernel EINVALs or runs the wrong rate. Both paths also reset
    `mhz = vrefresh*1000` (`:673`, `:1740`), discarding a
    fractional panel rate (59960 → 60000), and since sequence is
    `(t-base)/period` at the *current* period (`:733`), a refresh
    change makes sequence numbers jump or go backwards instead of
    continuing — BFI seq/stale logic never meets a continuous
    counter. `drmModeGetConnectorCurrent` differs from the probe
    only in the counter (`:977-1002`); "Current empty, probe
    fills" is unrepresentable, so deleting production's
    probe-fallback (`interpose.c:645-651`) passes. A disconnected
    connector returns `count_modes=0` with a fully populated
    `modes[]` array, masking count-check omissions.

11. **Invalid objects return empty success; invented properties
    exist.** `drmModeObjectGetProperties` returns non-NULL
    `count_props=0` for unknown plane/CRTC ids and for
    connector/encoder/FB object types (`:1114-1146`); libdrm
    returns NULL. Production NULL checks are dead in tests, and
    probing with a stale id after retarget degrades silently to
    "no alpha/zpos/IN_FORMATS" instead of the error path.
    `drmModeGetProperty` returns a zpos property (range 0..0) for
    slot `100+i` even when that plane has `zpos==0` and never
    listed it (`:1201-1228`).

12. **`drmModeCreatePropertyBlob` allocation failure returns
    success with a garbage id** (`:1337-1348`): `malloc` failure
    breaks with `i < MAX_BLOBS`, skips the ENOSPC return, logs and
    returns 0 with `*id` untouched; the caller then notes an
    uninitialised id. `size` is also truncated to `uint32`
    (`:1340`) with no bound. Getter allocation failures similarly
    return partial objects rather than NULL: `drmModeGetResources`
    sets `count_crtcs` before the array calloc (`:968-972`),
    `get_connector` keeps `count_modes>0` with `modes=NULL`
    (`:988-997`), and production dereferences both without NULL
    checks in places.

13. **Dumb buffers and prime export are exact/flag-blind.**
    `DRM_IOCTL_MODE_CREATE_DUMB` computes exact pitch/size with no
    zero-dim, `bpp`, or `uint32` pitch-overflow validation
    (`:817-826`); real drivers align pitch and page-align size, so
    assuming `pitch == width*4` or mmap length `w*h*4` passes.
    `MAP_DUMB` succeeds for handle 0, closed, or non-dumb handles
    with a fabricated offset (`:844-851`); handle exhaustion
    returns -1 without setting `errno` (`:822`).
    `drmPrimeHandleToFD` ignores `flags` (`:901-919`): always
    `MFD_CLOEXEC`, always read/write — dropping `DRM_RDWR` (writable
    dmabuf needed, `menu_kms.c:238`, `shade_pass.c:680`) or
    `DRM_CLOEXEC` (fd leaking into an exec'd game) passes, and
    exported prime fds are counted nowhere, so a leaked export is
    invisible unlike blobs.

14. **`drmWaitVBlank` never fails and invents a 60 Hz CRTC**
    (`:932-958`, `period_of:726-730`). An out-of-range CRTC index
    (or `DRM_VBLANK_SECONDARY` with one CRTC) succeeds at a
    default 60000 mHz instead of EINVAL — passing a CRTC *id*
    instead of index, or a stale index after retarget, still shows
    correct cadence on a 60 Hz panel. Relative sequence 0 and past
    absolute sequence without `NEXTONMISS` wait for the next
    vblank (`:941`) where the kernel replies immediately; reply
    `type` is never set and the EVENT path leaves `tval_*`
    untouched.

15. **Strict latch bypassed by legacy paths; multi-CRTC commits
    latch/event only the first CRTC** (`:755-767`, `:1638-1667`).
    `drmModeSetCrtc`/`SetPlane`/`ObjectSetProperty` never consult
    `latch()`, so under `fk_strict_flips` a menu primary-fallback
    SetCrtc or cursor SetPlane applies instantly over a pending
    flip where the kernel serializes. A commit touching two CRTCs
    (the dual-stack case) latches and queues an event for only the
    first CRTC found; the other CRTC's planes apply with no busy
    check and no event. In `latch()` itself a blocking waiter
    drops the lock, sleeps, and does not recheck: a second commit
    landing meanwhile has its `latch_ns` overwritten by the first
    waiter's earlier `next_vbl`, so a third nonblock commit can
    succeed while the second is still pending, and application
    order can invert against submission order. SetCrtc/SetPlane
    state validation is likewise thin beyond the filed items:
    SetCrtc with `buffer_id != 0, mode == NULL` succeeds keeping
    the old mode, disable with a mode updates the stored mode,
    SetPlane never checks the CRTC exists or is in
    `possible_crtcs` and doesn't store the rect into plane props
    (`:1709-1771`) — a stale `tp_g.crtc_id` after retarget passes.

## Medium-low / low

- **`fk_reset` incomplete and not thread-safe** (`:258-287`):
  violations (`s_nviol`/`s_viol`), GBM live-BO count, EGL
  generation/current context and GL counters survive; fork-per-
  scenario masks it today, a second reset in a scenario inherits
  stale violations and GBM/EGL state. `s_revoked=0` is written
  before `s_lock` (`:259`), log-clear/GL-fill after unlocking
  (`:285-286`); the quiescence requirement is undocumented in
  `fake.h`.
- **Oracle sentinels: unknown ≡ zero.** `fk_plane_fb`/`crtc`/
  `prop`, `fk_crtc_vrefresh`/`gamma` return 0 for unknown
  plane/CRTC/property-name exactly as for genuinely disabled/zero
  (`:447-477`, `:585-606`), so `fk_plane_fb(31)==0` ("disabled")
  passes vacuously if the plane was capacity-dropped or typo'd.
  `fk_fb_size`/`fk_crtc_ctm` returning a boolean is the correct
  pattern. `fk_log_count("cap atomic")` also counts
  `cap atomic refused` (`:235-238`, `:873`, `:878`); current uses
  are `==0` checks, any `==1` success assertion would pass on a
  refusal. `fk_crtc_gamma` with negative `cap` memcpys a huge
  `size_t` (`:592`); `fk_fb_size`/`fk_plane_prop` dereference
  NULL arguments unchecked.
- **Unlocked oracle/knob state** (siblings of the filed log race):
  cap writes unlocked (`:864`, `:876-877`) vs reads under
  `s_lock`; `s_probes` read unlocked (`:557`); `s_driver` read
  unlocked in `drmGetVersion` (`:888`, which also returns
  `date`/`desc` NULL and version 0.0); zpos pointer captured
  under lock, dereferenced after unlock (`:1202-1228`), racing
  reset/add-plane. TSan is unusable on the fake, hiding real
  races in the hook.
- **Unlogged reads; exhaustion masquerades as demotion.** Most
  getters log nothing, so re-probing planes/properties every
  frame is invisible (only connector probes are counted).
  Allocation-failure returns are unlogged (`:822`, `:1346`,
  `:1414`), so log counts count successes only and a retry loop
  is invisible; `MAX_FBS`/`MAX_BLOBS`/`MAX_HANDLES` exhaustion
  then looks like a production demotion rather than a leak.
- **Legacy `drmModeAddFB` format mapping wrong/accepting**
  (`:1420-1424`): everything except 24/32 becomes RGB565,
  including 32/32 (ARGB8888), 30/32, 15/16 and invalid pairs the
  kernel rejects; `drmModeGetFB2` then reports RGB565 where the
  hook's fbtable recorded ARGB. Zero width/height/format accepted
  by `add_fb`. `drmModeObjectSetProperty` accepts only CRTC
  CTM/GAMMA/ACTIVE — legacy-settable plane alpha/zpos/blend
  always EINVAL, ACTIVE records no state (`:1369-1388`).
- **Initial state cannot be described** beyond `crtc_id`/
  `zpos_value` plus `fk_set_plane_fb`, which accepts a
  non-existent fb id and sets no rectangle — an enabled plane
  with 0×0 rects, a state no kernel produces (`:303-314`,
  `:364-372`). No preset CTM/gamma/ACTIVE/MODE_ID, no
  connector→encoder→CRTC linkage (encoders always 0), no CRTC-off
  state, colour only all-of CTM+GAMMA_LUT+GAMMA_LUT_SIZE and
  cannot be unset. Unused knobs/oracles: `fk_set_connector_
  connected`, `fk_events_queued`.

## Refactors, in leverage order

1. Per-file device state: caps, object namespaces and lease
   subsets keyed by fd/open-file, revoked checks on every entry
   point — makes retarget and lease-revocation tests test the
   thing they name (findings 1–2).
2. Loud setup and oracle: violations/abort on capacity overflow,
   unknown/duplicate ids; log overflow flag (and log under
   `s_lock`, in apply order); boolean-returning oracles
   (findings 5–6, medium-low).
3. Property-family completeness: `rotation`, plane
   `IN_FENCE_FD`, enumerated `OUT_FENCE_PTR`, connector
   `CRTC_ID`, optional/absent `IN_FORMATS` with honest format
   list, membership validation in commits (findings 7–8).
4. Readback honesty: CRTC prop values and GetCrtc reflecting
   applied state incl. disabled; mode-timing validation;
   continuous vblank sequence across refresh changes;
   Current-vs-probe connector distinction (finding 10).
5. Fake-bug fixes: blob-id bounds, CreatePropertyBlob failure
   path, CloseFB semantics, multi-plane FB storage, dumb/prime
   validation and flags (findings 3, 9, 12–13).

## Checked and cleared

Caps gating incl. atomic-implies-universal and X-name refusal;
plane-resource universal-planes gating and `drmModeGetPlane`
fb/crtc/possible_crtcs; live plane prop values and alpha/blend/
zpos metadata incl. immutable zpos; atomic-only gating of plane
rect props and MODE_ID/ACTIVE; IN_FORMATS modifier bitmask/AFBC
encoding and blob header offsets; user-blob copy-on-get,
destroy-violation, lowest-free id reuse; CTM/GAMMA_LUT/MODE_ID
blob-length and gamma-size validation; atomic dedupe
last-value-wins, nothing applied on validation failure or EBUSY,
TEST_ONLY applying/latching/queueing nothing and refusing
events/out-fences, OUT_FENCE_PTR written −1 on real commit; dead
FB and `fk_refuse_plane` refusal; PageFlip busy/strict EBUSY
applying nothing, event seq/CRTC and handler version gating
matching libdrm, handlers run lock-free, due-order delivery;
`drmWaitVBlank` relative-1 timing/sequence/tval; SetCrtc viewport
check when enabled, disable clearing plane FB/CRTC, SetPlane
universal-planes gating; revoked flip/SetCrtc/atomic returning
`-ENOENT` and a different file at the same descriptor working
again; connector type/connection/preferred/clock arithmetic and
resource ordering; `drmModeGetFB2` fresh handle/pitch/modifier
flag; RmFB disabling a shown plane and double-remove violation;
GEM-close/prime-export-of-closed-handle violations; all
`drmModeFree*` NULL-safe; violation count surviving text
truncation; most oracles and log append taking their locks;
current device descriptions far below capacity limits and
fork-per-scenario containing reset incompleteness today.

## Gaps

Static review only: no build, device, or crafted-scenario run, no
code executed, dedupe by prior report text. Kernel/libdrm
behaviour cited from the fake's own comments, production callers,
and documented semantics, not re-verified against a running
kernel; exact errno values for the missing failure paths (beyond
the filed `-errno` convention) were not audited exhaustively.
