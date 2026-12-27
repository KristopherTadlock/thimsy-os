# Adversarial review: `linux/src/libthimsy-plane/src/shell/menu_kms.c`

Reviewed at queue base `373eaef6` (1,368 lines). Current linux-next
`975da983` is +35/−2 in this file: `tp_menu_bfi_repeat_locked` (BFI's repeat
commit carries the menu plane) and the solo retry gated on
`!tp_bfi_carries_menu_locked()`; it fixes none of the findings below and adds
a sixth copy of the commit plumbing (finding 14). PR #164 (`af0ddc04`)
doesn't touch the file. Review only — no fixes. Deduped against the
interpose, shade_pass, fake_kms, shell_test and DisplayOverlayPlane reviews;
extensions are marked. Static review only, no device run, no code executed.

**Correction to the interpose review:** its H1 claimed `count_refusal`'s
`-EBUSY`/`-EINTR` exemption (`:737-738`) is dead because real libdrm returns
`-1`+`errno`. For the `drmMode*` entry points this file uses
(AtomicCommit, SetPlane, SetCrtc, PageFlip, AddFB2) libdrm's wrapper returns
`-errno`, so the exemption is live here. The direct `drmIoctl`/`drmWaitVBlank`
calls are only tested `!= 0`. The fake's `-EBUSY` is faithful for these.

## Architecture verdict

The core/shell seam is real: `core/menu.c` decides (plans, path pick, gate,
watchdog), this file executes KMS commits and translates socket lines ↔ core
events, all serialized under `tp_g.lock` with the gate on its own lock/cond
and the SDL listener called outside hook locks. The weak seam is lifecycle
state in the shell: `busy` proxies for "on screen", while
`set0_sent`/`probed`/caps/`primary_rect_saved` latch on attempt rather than
kernel/peer acceptance, with no generation or retry owner when teardown,
reconnect, a modeset, or a second CRTC intervenes. Peer trust is uid-only in
a system where the game shares that uid, and the link layer is
fire-and-forget in both directions.

## High

1. **Peer trust is "same uid or root," and the game is the same uid —
   overlay/rescue impersonation against the hook.** `seqpacket.c:33` accepts
   any server running as the game's uid; game, overlay and rescue all run as
   `nano` (uid 1000), socket paths are fixed and handed to the game in its
   environment, and `/run/thimsy` is `root:nano 1775`, so nano can replace
   names it owns. The game (or a lingering nano-uid port/browser) can unlink
   the real socket and bind its own before the hook's retry connect or after
   an overlay loss; `tp_menu_on_connect_locked` (`:1026`) then hands it the
   set-0 buffers as RW prime fds, later the frozen-frame fd (`:933`), and
   obeys `show`/`hide`/`pause`/`turn`/`rotation`/`buffers` with no hello,
   version, token or pid check. The practical attack is orphaning the real
   overlay so Quick Menu/Close Game never reaches the hook. Hook-side mirror
   of DisplayOverlayPlane's fake-hook finding; a token can't fix it (the hook
   is in-process, its secrets are the game's) — the fix is bind-side: a
   directory the game can traverse/connect through but not write, or a
   pre-bound listen fd, plus expected-pid checks where the checker is
   outside the game.

2. **Teardown/reattach can deadlock the gate and permanently lose a shown
   menu** (`:1144-1153,1344-1366`; `core/menu.c:210-225`).
   `tp_menu_display_gone()` retains `want_shown`/`pause_on`, but reattach
   resend requires `!tp_menu_busy(M)`, and `tp_menu_thread_locked()` returns
   before the heartbeat tick while `!attached`. Paused+shown, GBM destroyed,
   overlay wedges while still connected: the gate stays closed, the game
   blocks in `tp_menu_gate_wait()` before it can reattach, and the 2 s
   watchdog never runs because detached — silent-connected is exactly the
   case guard 2 exists for. Shown but not paused: the game reattaches, but
   `want_shown` makes it busy, so no `pre_probe()`/`send_set0()`; Nano's
   frames are ignored with no release and the menu never returns until a
   hide/show cycle.

3. **Buffer-set issuance is recorded before acceptance and has no retry**
   (`:273-288,696-711,1026-1040,1303-1313`). `send_set0()` sets
   `set0_sent = 1` even if `make_dumb_set()` fails or the `alloc` send is
   dropped; conversely a connect before mode/CRTC is known no-ops with
   `set0_sent = 0`, and later summon only sends on `set0_outgrown()` (which
   requires `set0_sent`) while `tp_menu_after_modeset_locked()` returns when
   not sent. Either way Nano has no buffers, show/pause proceeds, and
   heartbeat keeps the watchdog from rescuing it. Same class: Nano import
   failure (`:300-327`) never re-asks `alloc`; linear-set make failure
   (`:996-998`) waits for an unrelated repick; rescue hello/alloc failure
   leaves the link up with no retry. Separately, `on_connect` calls
   `send_set0()` with no on-screen check: a respawned overlay reconnecting
   while the previous menu is still up frees the scanning buffer via
   `free_buf`/`RmFB` under core state that still says shown.

4. **Solo-commit failure is unbounded except for (d) put-back, and refusal
   accounting has holes in both directions** (`:732-740,805-928,1144-1178`).
   Only put-back has the 3-tries/2 s terminal rule. Primary show failure
   retries every 100 ms forever with the gate held; plane/cursor take-down
   failure retries forever, `hidden` is never answered, overlay reconnect
   stays blocked by `tp_menu_live()`, and rescue buffers are never freed.
   `primary_commit` failures and `add_plane` construction failures never
   call `count_refusal`, so a path that always EINVALs never demotes.
   Concrete trigger: demotion from (b) to (d) — `ensure_atomic()` (`:816`)
   sets the cap and clears `probed`, so `atomic_ready()` is false, there is
   no kept SetCrtc, and summon won't reprobe while want/pause/plane is set:
   permanent 10 Hz retry. In the other direction, a TEST_ONLY/real failure
   caused by the *game's own* request in the atomic/page-flip paths counts
   as a menu refusal, and `refusals`/`demoted` never reset on success,
   reconnect or `display_gone`, so three transient refusals anywhere in the
   launch demote permanently. Where SetCrtc fallback succeeds after atomic
   failure — including transient EBUSY, and every frame on the
   cursor-demoted route while `probed` is cleared — each menu update is a
   full modeset resetting all other planes.

5. **The menu is added to any atomic commit on the fd, regardless of CRTC
   or content** (`:1241-1283`). `tp_menu_atomic_locked` checks only fd and
   `atomic_ready()` (contrast page-flip's `crtc_id` check at `:1215`); the
   interpose caller likewise never establishes which CRTC the request
   touches. A second-CRTC commit with `PAGE_FLIP_EVENT` now touches the menu
   CRTC too, queueing two flip events with the same `user_data` — the game
   can double-release a buffer. A non-flip commit (cursor move, plane
   disable) drives `tp_menu_committed(..., game=1)`, keying `last_game_ns`
   and inflight-old-buffer release to a non-frame commit, so the old menu
   buffer can be released to Nano while still scanning out. If the game's
   request sets properties on the picked menu plane or its own zpos,
   `add_plane` silently overwrites them (last-added wins). Extension of
   interpose H3's no-device-identity finding to this file's menu paths: a
   flip on a second CRTC/fd likewise becomes the new identity while
   pick/props/caps/`probed` stay latched from the old device.

6. **Cursor path (b) defers core bookkeeping a vblank, and the deferred
   plan goes stale** (`:900-910,1156,1181-1205`). `solo()` commits via
   `drmModeSetPlane`, sets `vblank_pending`, and returns without
   `tp_menu_committed`; core still thinks the buffer is merely `ready`. A
   `frame`/`hide` in that window releases the buffer currently scanning out
   on the cursor plane — Nano redraws into it. A modeset in the window:
   before-modeset commits `keep` (or doesn't touch, `plane == -1`),
   after-modeset may drop/free the pending set, then the vblank thread
   commits the stale plan anyway (only an fd equality check, no
   generation) — core resurrects `plane = idx` for a disabled/freed buffer,
   sends `shown`, marks it HELD, and Nano never gets it released. Teardown
   clears `vblank_pending`; modeset/drop-set do not.

## Medium-high

7. **Unbounded read loops starve the hook thread.** `tp_overlay_read` /
   `tp_rescue_read` loop until EAGAIN and run before
   `tp_menu_thread_locked`, BFI, reshade and sample work. A flooding peer —
   buggy overlay spinning heartbeats, or finding 1's impersonator — keeps
   the queue non-empty forever: solo commits, the watchdog tick, rescue
   reads and gate-notify never run, while each `pause` toggle takes
   `tp_g.lock` and logs against the game's render thread. The overlay side
   of this protocol already has a 64-message guard; the hook side has none
   and no coalescing.

8. **Probe results and cap refusals latch for the launch**
   (`:639-712,1303-1314`). `probe()` sets `probed = 1` even if plane
   resources fail, return zero/truncated planes, the CRTC is still unknown
   or inferred wrong, or caps are refused; `after_modeset` resizes buffers
   but never re-probes planes/primary/`crtc_index`; `ensure_atomic` never
   retries once `caps_atomic == 0`. First summon before the game's first
   flip can pick "none" and stick the menu on path (c)/(d) — or `none`, so
   pause doesn't hold and set 0 is never sent — for the whole launch.
   Dock/undock: `menu_plane`/`primary`/`game_plane`/props still describe
   the old CRTC while `add_plane` writes the new `tp_g.crtc_id`, so commits
   EINVAL and demote, or flip conversion writes the old primary. Probing
   also irreversibly mutates the game's KMS client state: universal-planes
   and atomic caps are set on the game's fd and teardown cannot unset them,
   so for the rest of the launch the game enumerates planes/properties it
   never asked for and can see (and pick) the menu plane — probably an
   accepted cost of sharing the fd, but undocumented.

9. **Drain is fire-and-forget, but state latches as if delivered**
   (`:968-1006`). `release`/`shown`/`hidden`/`use`/`presented` drops on
   EAGAIN are logged and forgotten while core has already marked buffers
   FREE / `shown_sent`; a peer that heartbeats but stops reading fills the
   seqpacket queue, releases are lost, and the buffer cycle freezes while
   the watchdog stays satisfied. `s_last_path` is updated before the send
   (`:985-990`), so a dropped `path` line is not re-sent on that connection
   (kept-line replay only covers reconnect). Hook→overlay mirror of
   DisplayOverlayPlane's EAGAIN finding; shell_test already notes EAGAIN is
   untested — the latch-before-delivery is the production defect.

## Medium

10. **Inherited plane state is never normalized, and the game plane's zpos
    is mutated and never restored** (`:445-511,743-774,785-856`).
    `read_props` never reads `rotation` and no commit resets it: a menu or
    primary plane left rotated by a previous compositor/game shows the menu
    rotated/clipped or EINVALs into demotion. Blend is set only when a
    "Pre-multiplied" enum exists; otherwise the previous blend mode stands
    while Nano is told premultiplied. `add_plane` sets the game plane's
    zpos to its minimum on every touch, but takedown restores only
    `FB_ID`/`CRTC_ID` — the game plane stays at minimum zpos after the menu,
    potentially under overlays it used to cover; a game re-raising its own
    zpos per commit can climb back over the menu. `primary_rect_saved` is
    saved before acceptance and cleared only on atomic put-back success —
    not SetCrtc put-back or the `fb == 0` early return — so a later
    takeover can restore a rect from a previous session/mode; if saving
    fails, put-back leaves the menu's full-mode rect on the game's fb.

11. **`after_modeset` early-returns when set 0 was never sent**
    (`:1303-1314`). Rescue-only operation skips mode re-read,
    `rescue_check_mode`, rect invalidation and `new_config` after a game
    modeset: a rescue menu up across the modeset is re-put with the old
    mode rect and old-size buffers and no TEST_ONLY, scaled/clipped or
    EINVAL-demoted, instead of hanging up for a fresh hello.

12. **`take_nano_buffers` validates almost nothing against the `alloc` it
    answers** (`:290-328`; parser `core/menu_proto.c:116-121`). Guard is
    only `set0_nano && first == 0 && nfds == n && not on screen`; format,
    modifier, dimensions, pitch and alpha are never matched against the
    request, `n` may be 1–2, and with no alloc-pending state each stray
    `buffers` drops and re-imports the set under `tp_g.lock`. A wrong-size
    set the kernel accepts is scaled by `add_plane`; a kernel-accepted
    modifier the plane's IN_FORMATS doesn't offer surfaces later as commit
    refusals and demotion. Trusted peer, so this is version-skew robustness
    — but the request already carries everything needed to check.

13. **Rescue has no heartbeat and no watchdog.** The rescue protocol is
    `alloc`/`frame`/`show`/`hide` only and the tick watchdog explicitly
    excludes rescue, while `tp_menu_rescue_show` sets `pause_on = 1`. The
    CPU menu — the fallback for when things hang — cannot distinguish "user
    reading" from "rescue wedged with socket open"; escape is socket close,
    stage SIGTERM, or padd's emergency. Deliberate stay-up behaviour makes
    this a design gap, but the asymmetry with the overlay's 2 s watchdog is
    the missing piece.

14. **Commit plumbing is duplicated six ways and drifting; policy leaks
    into the shell.** Alloc → add → TEST_ONLY → commit → count-refusal →
    note-on-plane → drain is re-implemented in `plane_commit` (`:860`),
    `primary_commit` (`:805`), page-flip (`:1210`), atomic (`:1241`),
    reshade (`:1318`, no TEST_ONLY, no refusal counting) — and a sixth copy
    at tip in `tp_menu_bfi_repeat_locked`, with `committed(..., game=0)`
    differing from page-flip's `game=1`. The 8-property rect is written out
    in `add_plane`, `primary_commit`, `save_primary_rect` (ids array twice)
    and shade's rect adder; `make_dumb_set`/`make_rescue_set` are
    near-clones. Decisions belonging in the pure core sit here: the
    legacy-overlay-only second plane picker in `pre_probe` (`:584-619`,
    duplicating `core/menu_plane.c`), the `sun4i-drm` alpha quirk (`:559`),
    guessed facts in `set_facts` (`:621`), refusal-attribution policy in
    `count_refusal`.

## Medium-low / low

15. **Probe and import edge cases.** Unreadable `IN_FORMATS` falls back to
    "linear" (`:500-506,531-535`): an AFBC-only plane is picked as linear,
    dumb buffers EINVAL at TEST_ONLY and demote instead of Nano allocating
    AFBC (production side of fake_kms's always-present IN_FORMATS).
    `read_planes` silently truncates at `PROBE_MAX 32` — menu/game plane
    beyond the cut reads as "no plane". `pre_probe`'s
    `1u << MK->crtc_index` (`:595`) is unguarded for `crtc_index >= 32`
    (the core pick guards it; this fallback doesn't) — UB shift. `link_up`
    reads `PR_GET_NAME` on the connect thread, but the kernel's X-name
    atomic-cap check applies to the thread that later calls
    `drmSetClientCap`; a mismatch makes `x_name` predict the wrong answer,
    latched at connect. `ensure_opaque` aliases any non-ARGB linear format
    as opaque (channel-swapped if Nano ever sends ABGR) and falls back to
    plain AddFB2 for a non-linear modifier without
    AddFB2WithModifiers, presenting AFBC as linear (`:211-234`).
    `send_frozen` checks only `handles[1]`: a single-handle NV12 game fb or
    3-plane fb is handed to Nano as one plane (`:941-945`).

## Tests

Only `shell_test` links this TU (`menu_test` is core-only); CI runs it via
`tests/run.sh cxx`, but the skip guard is green (missing headers → skipped,
exit 0) and run.sh never verifies the scenario line appeared (shell_test
review). Menu coverage of happy paths is real (path a/b/d, gate_solo incl.
watchdog timing, demotion, x_name, modeset, afbc import, gate_listener,
rescue scenarios, reinit, retarget). Never or weakly exercised for this
file: BFI×menu shown at base (tip adds `bfi_banner`), `take_nano_buffers`
guards/invalid sets, overlay reconnect + second `on_connect`,
malformed/extra-fd packets, EAGAIN drop, flooding peer, hung rescue,
geometry/alpha assertions against the fake (`CRTC_W=1` passes), and no test
sends a line the hook didn't ask for.

## Checked / cleared

- Lock discipline: entry points under recursive `tp_g.lock` except atomic
  `tp_menu_live()`, gate wait/notify/listener and rotation; lock order
  `tp_g.lock → s_gate_lock`; listener outside locks, removal waits for an
  in-flight callback, gate waiters recheck after broadcast. Z6 holds:
  nothing runs per-frame while hidden.
- Error conventions (see correction above); TEST_ONLY construction strips
  event/nonblock/async in all paths; a game's `OUT_FENCE_PTR` in the
  duplicated request is overwritten by the real/fallback commit before the
  game regains control; `IN_FENCE_FD` is validated, not consumed, by
  TEST_ONLY; ASYNC stripping is consistent; legacy flip → NONBLOCK atomic
  preserves semantics and event/`user_data`.
- Geometry casts (`(uint64_t)w << 16`); full rect in `add_plane`; takedown
  targets `on_plane`/`on_props` after a re-pick; `note_on_plane` only after
  commit success.
- Buffer lifetime basics: `free_buf` order and gen bump, rescue on-screen
  guard, `take_nano_buffers` on-screen guard, `send_frozen` deduped
  GEM-close of GETFB2 handles, fd closing on every message path, parser
  bounds, seqpacket truncation/excess-fd and other-uid refusal.
- Put-back bound, solo retry scheduling, deferred drop of nano/rescue sets
  until off screen, teardown clearing probed/caps/planes/vblank/set0/mode,
  path (b) never setting the atomic cap, rescue alloc-once and mode-change
  hang-up, `s_live` refreshed on every drain.

## Refactors, in leverage order

1. One atomic-commit builder/executor for menu/interpose/BFI/shade (rect,
   TEST_ONLY, refusal counting, note-on-plane, drain) — kills finding 14's
   drift and gives findings 4/5/10 one place to be right.
2. Link hardening as one change: budgeted reads, send-status with
   retry-or-disconnect for state verbs, latch-on-success for
   `set0_sent`/`s_last_path`, rescue heartbeat verb, socket
   bind-directory/pid binding (findings 1, 3, 7, 9, 13).
3. Generation-tagged lifecycle: buffer-set issuance, `vblank_plan`, probe
   and caps keyed to (fd, CRTC, connection) with re-probe on identity
   change; bounded solo failure for every mech, not just put-back
   (findings 2, 4, 6, 8).
4. Validate `buffers` against the alloc with an alloc-pending flag in core
   (finding 12); move picker/alpha/refusal policy to core where
   `menu_test` reaches it.
5. Test oracle: EAGAIN/refusal knobs in fake_kms, geometry/completion
   assertions, reconnect/fork/flood/hung-rescue scenarios, run.sh verifying
   the scenario count so check-shell can't silently skip.

## Gaps

Static review only: no device run, no code executed, no crafted-peer or
multi-CRTC PoC; dedupe by prior report text. Kernel/libdrm behaviour
(error conventions, TEST_ONLY fence handling) by source reading, not
measured on hardware.
