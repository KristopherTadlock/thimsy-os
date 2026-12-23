# Adversarial review: `linux/src/libthimsy-plane/tests/menu_test.c`

Reviewed at queue base `373eaef6` (1,075 lines, 25 test functions, 252 checks).
Current linux-next `5567085d` adds `test_what_stops_bfi` (+41 lines, with the
`tp_menu_stops_bfi` subject change); it touches none of the findings below.
PR #164 (`af0ddc04`) doesn't touch the file or its subjects. Review only — no
fixes. Deduped against the menu_kms, shell_test, fake_kms, interpose and
DisplayOverlayPlane reviews: shell lifecycle/peer-trust/drain behaviour,
rescue's missing watchdog and `buffers`-vs-`alloc` validation are cited there,
not re-raised. Evidence: standalone ASan+UBSan build of the base extract,
252/252 passed; 20 single mutations of the subjects rebuilt and run, 19 stayed
green (listed below); parser/writer edges probe-verified.

**Verdict:** one of the better core suites in the tree — exact ordered event
sequences for the release rule, gate, solo timer, (d) put-back bound, watchdog
and rescue-over-overlay, exact golden strings for most protocol lines, and it
genuinely runs in CI (`tests/run.sh cxx` → libthimsy-plane `check`, ASan+UBSan,
`-Werror`). False confidence concentrates in state-machine branches the
fixture never drives, the event queue's own contract, and wire constants the
test reads from the subject instead of pinning.

## Medium-high

1. **Whole state-machine branches are never driven; deleting them is green**
   (mutation-verified, 252/252 each):
   - Path (b) as a mechanism: the picker and `tp_menu_pick_path` return (b)
     (`:362-371,495-498`), but no scenario ever runs the state machine on it.
     `mech_of(TP_MP_B)` → `TP_MECH_PLANE` and removing (b)'s immediate-due
     term in `tp_menu_plan_solo` (`core/menu.c:516`) both pass. `shell_test`
     covers (b) end to end, so this is a core-suite hole, not a system one —
     but the core is where the due/mech rules live.
   - The Z5 linear-set want (`core/menu.c:146`, `facts.want_linear_set`):
     `facts_plane()` never sets it (`:468-479`); deleting the branch passes.
     The (d) linear ask is tested (`:829-848`), the (a)-on-primary one is not,
     and neither is switching back to set 0 (`use:0`) when the path leaves (d).
   - The stale-mechanism takedown (`core/menu.c:490,509-514`): no scenario
     changes path under a menu already on screen (demotion is tested only
     before show, `:605-619`), so `stale()` returning 0 passes.
   - Rescue hide restoring the overlay's show (`core/menu.c:445,453`): the
     overlay asks show+hide under the rescue (`:937-940`) or pause only
     (`:986-996`), never show-and-still-wanting at rescue hide. Forcing
     `want_shown = 0` in `tp_menu_rescue_hide` passes — the overlay menu
     silently not coming back after the CPU menu is exactly the W40-D13b
     hand-back this file exists to pin.
   - Smaller same-class: re-show while the plane is still up answering
     `shown` at once (`core/menu.c:324-327`), `display_gone` answering a
     pending hide (`core/menu.c:221-224`), and modeset on a quad being a
     no-touch (`core/menu.c:533`) are each deletable green.

2. **The event queue's contract is untested, and the harness masks it.**
   `events()` (`:525-549`) always drains with cap `TP_MENU_EV_MAX`, so
   `tp_menu_take_events` ignoring `cap` entirely passes (mutation-verified) —
   a partial drain, the one call shape that could overrun a caller's buffer,
   is never made. The overflow drop in `ev()` (`core/menu.c:77`, silently
   discarding past 32) is likewise unexercised: raising the guard passes, and
   no scenario queues without draining, so which events a non-draining shell
   loses (a `release`? the `gate:0`?) is unpinned. The renderer also drops
   `idx` for `path` and `linear` events (`:542-545`), so a wrong path value
   or set index in those events is invisible wherever `m.path`/`active_first`
   isn't separately asserted. And `start()` plus several mid-scenario calls
   drain and discard (`:551-557,709,730,753,770,789,824,888,919,1040`), so
   extra events at those points pass unnoticed. Finally there is no
   check-count floor anywhere: deleting a test function from `main`
   (`:1047-1075`) or shrinking the suite is green in CI, which only sees the
   exit code.

3. **Wire constants are self-oracles where the other end has its own copy.**
   `hello` is checked against `TP_PROTO_VERSION` itself (`:86-87`): bumping
   the version to 2 passes here while `DisplayOverlayPlane.cpp`'s peer (and
   `overlay_plane_test.cpp`'s literal `hello 1 …`) still speaks 1. Same for
   the samples magic — init/read share `TP_SAMPLE_MAGIC`, so changing it
   passes, while `OverlayRgbFollow.h` hardcodes `0x504d5354`. And two
   spelling functions are never called at all: `tp_menu_path_name` and
   `tp_alpha_name`'s `opaque` arm (mutating `"b"`→`"a"` or
   `"opaque"`→`"premult"` passes), though both spellings go on the wire
   (`path` line, `buffers`/`alloc` alpha) and `opaque` is path (d)'s form.
   `tp_menu_set_dropped` is likewise never called (no-op passes); only
   `tp_menu_use`'s internal use via `ensure_set` is covered, not its direct
   contract (invalid/same `first`).

## Medium

4. **Plane picker: competition and asymmetry untested** (`:318-465`).
   Every scenario has at most one real candidate (RK3326's cursor-vs-overlay
   score is the exception). Deleting the linear-before-AFBC score
   (`core/menu_plane.c:137`) and the zpos tie-break (`:147`) both pass.
   Untested: two overlays (score/z/equal-first-wins), primary-vs-overlay,
   multiple `game_uses` planes (highest zpos wins, `:107-111`), a game plane
   with no primary, immutable zpos *above* the game (pick with no
   `set_zpos`), the equal-zpos boundary (`z <= bottom_z`, `:141`), menu-has-
   zpos/game-hasn't and the reverse (`:142-145`), blend present but
   premult not offered, `has_alpha` with `alpha_max == 0`, and the `reason`
   strings (only ever printed in failure messages, never asserted — yet the
   reason is the user-visible `path` line). `test_in_formats` (`:440-465`)
   uses one well-formed blob: modifier `offset` windows are never exercised
   (ignoring `m.offset` passes, mutation-verified), nor >64-format blobs,
   the `TP_PLANE_MODS` cap, duplicate/non-AFBC modifiers, NULL/short blobs,
   truncated modifiers, or the documented "plane info unchanged on failure".

5. **Path picker precedence is sampled, not crossed** (`:481-507`).
   Cursor+menu both present (b wins), demoted-with-cursor, forced overriding
   demotion/gate, cursor-without-universal but menu present (falls to (a),
   not (c)), and `primary_ok == 0` gated are all untested; most `why`
   strings are unasserted. `tp_menu_forced_path` is checked for `c`/empty/
   `ab`/NULL only — `a`/`b`/`d`/uppercase are not.

6. **Protocol grammar and writer edges are thin** (`:39-145,268-286`).
   Probe-verified acceptances the suite never pins either way: hex indices
   (`frame 0x2`), leading/multiple spaces, `hello 999 0` (any version, pid
   0), `buffers` with pitch 1 for 640-wide or 4 GiB−1 dimensions, `path a`
   with no reason. Untested refusals: 9 modifiers, `,,`/leading comma,
   shot w/h/stride upper bounds (`:156`), `shown`/`hidden` parsing at all.
   Writers: return lengths are never asserted, truncation at small `cap`
   is never tried (snprintf semantics: return > cap, which a caller sending
   `len` bytes would over-read), `tp_proto_alloc` with 9 modifiers silently
   writes 8 and with 0 writes an unparseable line, `tp_proto_verb`
   truncation/NULL/empty. Several lines are round-trip-only (`use`,
   `release`, `hello`, `frozen`), so writer+parser drifting together is
   green; the exact-string lines (buffers/alloc/path/grid/target/shot/
   sample/rescue) are the good pattern and should extend to those.

7. **Commit-reporting combinations are narrow.** `game_commit()` is always
   accepted, non-blocking (`:559-562`); the only refused commits go through
   `tp_menu_solo_failed`. A refused game commit still stamps
   `last_game_ns` (`core/menu.c:542`, before the `ok` check) — moving the
   stamp after the check passes, so whether a refused flip delays the solo
   timer is unpinned. Blocking+game (the flip-that-beat-the-gate `frozen`,
   `core/menu.c:545`), `p == NULL` outside path (c), and a touch plan for a
   buffer no longer ready are untested. `tp_menu_set_made` is only ever
   called `(0,3)` and `(3,3)`: partial sets (n=1/2), invalid `first`, and
   remaking a set while its buffer is on screen/ready/inflight (silently
   clears `plane` with no `hidden`/`release`, `core/menu.c:232-234`) are
   unexercised. `frame_period_ns` is never varied from the 60 Hz default,
   so solo/settle/watchdog arithmetic at other refresh rates — and the
   `last_game_ns == 0` sentinel colliding with a commit at t=0, which
   several scenarios use as their epoch — is unpinned. `tp_menu_tick`'s
   `next_ns` is asserted in three states only; combined deadlines
   (inflight + watchdog + quad-hide) and the (d) solo-wait branch are not.

8. **The samples tear test is probabilistic in both directions**
   (`:232-266`). `whole > reads/2` is a timing assertion about a writer
   thread doing byte-at-a-time atomic stores against 256 KiB copies under
   ASan — on a loaded CI runner it can flake red with no defect. In the
   other direction the torn check samples every 61st byte plus the last, so
   a narrow mixed band can pass unseen; and the suite builds without TSan,
   so the formal race (plain `memcpy` read vs atomic byte stores, plain
   header fields) is never checked by a tool. A deterministic
   overtake-the-copy test (writer steps seq between copy halves) would pin
   the seqlock rule without either risk. `tp_sample_read` edges also
   missing: header n out of range, `out == NULL`, `n == NULL`, oversized
   map, init with invalid n.

## Checked / cleared

- Release rule end to end: superseded frame released at once, held buffer
  ignored, release only after the replacing commit completes, blocking vs
  non-blocking answers (`:556-603,621-659`).
- (d) put-back bound both ways (3 tries, 2 s, after loss), gate held through
  it, event order `release hidden path gate:0` (`:661-740`).
- Watchdog timing/reset, loss lifting the gate, no show/watchdog without an
  overlay (`:742-778`); demotion at exactly 3 and never back up (`:605-619`).
- Rescue over overlay: waiting frame returned, watchdog asleep, overlay
  frames/hide answered, presented without release, loss leaving it up
  (`:907-964`); rescue path (d) put-back (`:1001-1027`); painted-in-place
  presented (`:1029-1045`).
- Docked ARC plane pick and busy-elsewhere both ways (`:407-438`); exact
  golden strings for buffers/alloc/path/grid/target/shot/sample and the
  rescue lines; sample slot alternation and seq-wrap skipping 0
  (`:147-230`).
- Wiring: `make check` builds it with ASan+UBSan and `-Werror`, and
  `tests/run.sh cxx` (CI host-tests) runs `check` — this suite is not one of
  the skip-green ones (that was check-shell, raised in the shell_test review).

## Refactors, in leverage order

1. Drive the missing branches in this suite: path (b) state machine,
   `want_linear_set` and set switch-back, stale-mechanism takedown, rescue
   hide restoring a wanted overlay menu, re-show-while-up. Each is a few
   lines with the existing fixture and kills a verified-green mutation.
2. Pin the event-queue contract: partial drain, overflow policy (or assert
   the shell-drains invariant by construction), `idx` in the renderer for
   every kind, no discarded drains, and a check-count floor in `main`/CI.
3. Golden-pin wire constants against the peer's literals (version 1, magic
   `0x504d5354`, path/alpha spellings incl. `opaque`), and exact-string the
   remaining round-trip-only lines; assert writer return lengths and
   truncation behaviour.
4. Picker competition matrix (scores, z tie-break, asymmetric/immutable
   zpos, multiple game planes) and IN_FORMATS offset/cap/failure cases;
   assert `reason` strings.
5. Deterministic seqlock overtake test replacing the timing assertion;
   TSan build of this binary in CI if the race model is to be tool-checked.

## Gaps

Static review plus local sanitized run, mutations and probes at base; no
device run, no shell_test re-run, tip delta from diff only. Dedupe by prior
report text.
