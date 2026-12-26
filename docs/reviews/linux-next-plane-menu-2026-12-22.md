# Adversarial review: `linux/src/libthimsy-plane/src/core/menu.c`

Reviewed at queue base `373eaef6` (676 lines). Current linux-next
`fe5b0e7a` adds only `tp_menu_stops_bfi` (+6 lines); it touches none of the
findings below, and one finding (rescue-without-frame) is partly visible
through it. Review only — no fixes. Deduped against the menu_test,
menu_kms, shell_test, interpose and hook.h reviews: the event queue's
overflow/partial-drain contract, untested branches (path (b) mechanism,
Z5 want, stale takedown, rescue hand-back), shell lifecycle/peer trust,
and the public-struct/god-object shape are cited there, not re-raised.
Evidence: standalone ASan+UBSan probe of the base extract driving the
state machine through the sequences below; caller contracts read in
`core/menu.h` and `shell/menu_kms.c`/`interpose.c` at base.

**Verdict:** the architecture is the right shape — pure decisions on an
injected clock, shell does every syscall, release rule and gate/put-back
bounds are carefully reasoned. The weaknesses are state reconciliation at
the edges: several transitions record intention (a path picked, a set
asked for, a frame kept) without checking the precondition that makes it
true, and a few terminal states (display gone, modeset, set remake)
clear the plane without settling the answers owed around it.

## Medium-high

1. **Path (d) plans AFBC buffers onto the primary while the linear set
   doesn't exist yet.** `ensure_set` (`:145-158`) asks for the linear set
   (`TP_EV_LINEAR`) and returns, leaving `active_first = 0`; nothing then
   stops `tp_menu_frame` accepting set-0 frames or `tp_menu_plan_solo`
   planning them with `TP_MECH_PRIMARY`. Probe-verified: facts
   `set0_linear=0`, gated, no linear set made → plan `touch=1 mech=PRIMARY
   idx=0`. The comment at `:143` says (d) *needs* linear buffers; the
   state machine nevertheless offers the AFBC frame to the primary in the
   window between asking and the set being made (and forever, if making
   it fails — `linear_asked` also suppresses re-asking until a
   made/dropped/display-gone resets it). Same shape for the Z5
   `want_linear_set` arm of path (a). Either the plan must wait for the
   wanted set, or frames from the wrong set must not become `ready`
   while a switch is outstanding.

2. **A modeset during a pending hide strands `hidden` and resurrects the
   frame as `ready`.** `tp_menu_plan_modeset` keeps the on-screen buffer
   (`keep=1`); in `tp_menu_committed` the `keep` branch (`:563-571`)
   moves it to `ready` and never answers `hide_pending` — the
   `else if (p->idx < 0 && m->hide_pending)` arm is unreachable when
   `keep` is set. Probe-verified: show → hide → modeset commit leaves
   `hide_pending=1, ready=0, plane=-1, busy=1`, no `hidden` event, and
   nothing in `tp_menu_tick`/`plan_solo` ever settles it (plane is -1).
   A later `show` then plans the kept frame immediately — Nano's stale
   pre-hide frame goes back up before any new frame is drawn. `keep`
   should only resurrect when `want_shown`; when a hide is pending the
   modeset takedown *is* the hide completing and should answer it.

3. **`tp_menu_display_gone` leaves the gate held with no put-back
   possible.** It clears buffers/plane/inflight and answers a pending
   hide, but not `lift_wanted`/`pause_on` (`:210-227`). Probe-verified:
   path (d) shown → hide (`lift_wanted=1`, gate held for the put-back) →
   display gone → `pause_on=1, lift_wanted=1, plane=-1, gate=1`. There is
   no longer a primary frame to put back, `plan_solo` has nothing to
   touch, and the only exits are another `hide`/`pause off`/`lost` from
   the overlay or the 2 s watchdog — which never fires while the overlay
   keeps heartbeating, exactly what a healthy overlay waiting on its
   (already answered) `hidden` does. The game stays gated indefinitely.
   Display-gone should complete the lift itself (nothing of Nano's is on
   the primary any more), and likewise clear `putback_fails`. Same shape,
   weaker: `tp_menu_set_dropped` of the primary set while `lift_wanted`.

## Medium

4. **Set remake/drop clears the plane without settling owed answers.**
   `tp_menu_set_made`/`tp_menu_set_dropped`/`tp_menu_rescue_dropped`
   null `ready`/`plane`/`inflight_old` inside the set with no `release`,
   no `hidden`, and `hide_pending` left set (probe-verified for
   `set_made`: `hide_pending=1, plane=-1, busy=1` forever). The header
   contract says replace a set only while none of its buffers is on
   screen, so this is a caller-obligation edge — but the functions
   silently accept the violation and strand the state machine instead of
   settling it the way `display_gone` does. `n` is also unvalidated
   (negative ⇒ whole set absent; the loop bound saves >3), and
   `rescue_made` marks the on-screen rescue buffer `FREE` under
   `plane`, after which `rescue_frame` can make the scanned-out buffer
   `ready` again.

5. **Rescue `show` with no rescue frame leaves the overlay's menu up
   under the CPU menu, with the watchdog asleep.** `tp_menu_rescue_show`
   sets `want_shown=1` and `ready=rescue_ready` (possibly -1); if the
   overlay's buffer is on the plane and no rescue frame has arrived,
   `plan_solo` touches nothing (probe-verified: overlay plane stays,
   `solo touch=0`). The header says rescue "owns the menu" and the
   overlay watchdog sleeps because a stuck overlay is why it's up — but
   if rescue then never frames (crashed after `show`, buffers not made),
   the stuck overlay's frame is what's on screen, gated, with no
   watchdog on either side: rescue has no heartbeat in this core at all.
   Taking the overlay frame down at rescue `show` (or bounding
   frame-less rescue) would close it. (`tp_menu_stops_bfi` at tip at
   least stops BFI in this state.)

6. **Demotion counts cumulative refusals, never reset by success.**
   `tp_menu_refused` increments; no success path in
   `tp_menu_committed` clears `refusals` (probe-verified: refuse, refuse,
   successful touch commit, refuse ⇒ demoted to (c)). Three refusals
   spread over a whole launch — e.g. transient TEST_ONLY failures at
   three different mode sets hours apart, each followed by hours of
   clean (a) — permanently demote the launch. If "refused 3 times" is
   meant as evidence the plane doesn't work, consecutive refusals are
   the signal; as written it's a lifetime budget. `display_gone` also
   doesn't reset `refusals`/`demoted`, so a video reinit inherits the
   demotion even though facts/planes are re-probed.

7. **Plans carry no generation or buffer identity.** `tp_menu_plan` is
   `{touch, mech, idx, put_back, keep, test_first}`; `tp_menu_committed`
   trusts `idx` blindly — no range check (`buf[p->idx]` write), no check
   the buffer is still the ready one, and `test_first` marks
   `tested_gen = config_gen` at commit time, so a config change between
   plan and commit marks the *new* configuration tested by the *old*
   commit. In-tree callers plan and commit under the same lock, so this
   is latent; but the core's own `config_gen` exists precisely to bind
   configurations, and the plan is the one object that crosses the
   shell boundary without it. A stale plan after set drop/remake would
   resurrect a dropped buffer as `HELD` on the plane.

8. **Forced path overrides every safety fact, including demotion and the
   gate.** `tp_menu_pick_path` returns `f->forced` before checking
   demoted/gated/plane existence. Forced (c) under the gate: gate holds
   (`path != NONE`), the quad is never drawn (game gated, no swaps),
   menu invisible, game paused — only the heartbeat watchdog or the
   overlay's own hide recovers. Forced (a) with no plane: commits refuse,
   demotion fires, picker still returns (a). It's a debug switch
   (Z2/Z10), but it is settable via environment in the game's process;
   the failure mode is a wedged launch rather than a degraded menu.

## Medium-low / low

9. `tp_menu_take_events` with negative `cap` computes a negative `n` and
   passes it to `memcpy`/`memmove` as a huge `size_t`; NULL `out` with
   queued events likewise. Caller contract only.
10. `plane_reason` is read with `%s` in `tp_menu_pick_path` without a
    termination guarantee on the 96-byte field; a shell that fills it
    completely makes the picker read past the struct. The reason is also
    used for path (b) even when it describes the menu plane's refusal.
11. The demotion reason string hardcodes "refused 3 times" instead of
    `TP_MENU_REFUSALS_MAX`.
12. `tp_menu_tick` can return a `next_ns` in the past (e.g.
    `hide_pending` quad with `plane < 0`: the settle arm requires
    `plane >= 0`, the deadline arm doesn't), inviting a busy wake loop
    in the shell until some other event settles it.
13. `tp_menu_quad_drawn` accepts any in-range index regardless of path,
    `want_shown`, rescue, or buffer state, and can emit `shown` for a
    buffer that was never `ready`. Shell contract only.
14. Clock regression (non-monotonic `now`) silently disables the solo
    timer and watchdog arms (`now - last < period`); the injected clock
    is assumed monotonic nowhere in the header.

## Checked / cleared

- Release rule: superseded ready released at once, held buffer's frame
  ignored, release only on the replacing commit's completion, blocking
  vs non-blocking answers, inflight settle after 4 periods.
- Hide→show during an inflight show commit: the pending `shown` answer
  is still delivered on completion and `shown_sent` reconciles.
- (d) put-back bound (3 tries / 2 s via `solo_failed`), gate held
  through it, lift only after put-back; frozen re-sent on pause-in-(d),
  path-becomes-(d), and flip-that-beat-the-gate.
- Rescue hand-over basics: overlay frame released at rescue show,
  overlay show/pause remembered and restored at hide, presented without
  release, painted-in-place presented.
- Path picker precedence as written (b > a > gated d > c), forced-path
  parsing (single char only), reason reporting deduped by
  path+reason.

## Refactors, in leverage order

1. Make `ensure_set` a precondition of planning: while the wanted set is
   absent, plans don't touch and frames from the wrong set don't become
   `ready` (or pick a path whose buffers exist).
2. Settle owed answers in every plane-clearing transition
   (`display_gone` completes a pending lift; modeset `keep` only when
   `want_shown`, else answers `hidden`; set remake/drop settle like
   `display_gone`).
3. Bind plans to `config_gen` + buffer state at commit; validate `idx`.
4. Consecutive-refusal demotion, reset on success and on display-gone.
5. Bound frame-less rescue (take overlay frame down at rescue show, or
   a rescue heartbeat in the core).

## Gaps

Static review plus ASan/UBSan probe of the base extract (sequences
above); no device run, no shell_test re-run, tip delta from diff only.
Caller-contract findings (4, 7, 9, 13) are by construction from the
header/shell reading. Dedupe by prior report text.
