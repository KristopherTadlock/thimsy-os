# Adversarial review: `linux/src/libthimsy-plane/tests/shell_test.c` (3,248 lines)

Reviewed 2026-12-22 at queue base `373eaef6`. The file — and the whole
`linux/src/libthimsy-plane/` tree — is byte-identical at current linux-next
`8fabee35` and on PR #164's `remove/drastic-runner` (`af0ddc04`), so every
finding applies unchanged to all three. Review only; no fixes. Deduped against
PR #160's prior reports: the generic "plane skips" silent-skip instance was
already recorded in the branch review and is not re-reported as new, though
its concrete `check-shell` form is noted under Medium.

## Architecture verdict

The right shape, unusually thorough: the real hook (all 16 `src/shell/*.c`,
9,492 lines, plus core, shade and PixelGrid) built as a shared library with
`-fvisibility=hidden`, loaded ahead of fake libdrm/GBM/EGL/GLES so its
`RTLD_NEXT` lookups find the fakes exactly as a game's find the real
libraries. 60 scenarios, each forked into its own process, ~377 CHECKs,
exact log-line/fb-id/CTM-value/blob-count assertions, a real `overlay.sock`,
`no_violations()` misuse checks, `alarm(30)` per child, signal death counted
as failure. Sibling suites cover the pure halves (proto parsers incl.
negatives, plane picker, menu state machine, OSK bridge) — an appropriate
split. It is wired into CI (`tests/run.sh cxx` → `check-shell`, headers
installed by the workflow).

The weaknesses are at the seams, in three classes: (1) whole production
regions that are linked but never execute — fork handling, the grid worker,
shade path S2, `dlsym` interposition; (2) fakes that accept work the kernel
or GL would reject, so geometry, completion timing and pixel content are
asserted weakly or not at all; (3) harness green paths — silent skip,
unknown scenario name, inherited environment — that can report success
without testing what the reader thinks was tested.

## High

1. **Fork-after-hook-start is explicitly untested.** The header says so
   (`shell_test.c:9`: "the parent never calls into it, so no fork handler is
   armed"; the runner forks at `:3223`, before hook start). `hook.c:408`
   `atfork_child` and every `tp_g.forked` guard (interpose ×~20,
   `menu_kms.c:68,1012`, `retarget.c:64-186`, `sample.c:120`, `shot.c:35`,
   `grid_worker.c:181`) never run. A game that forks after its first flip —
   daemonizing, crash handler, helper spawn — hits dead threads, inherited
   overlay/rescue fds, possibly-locked mutexes and a gate that can never
   lift, none of it observed. Passing mutations: drop any `forked` check
   (child gets the filtered/stacked/turned view, atomic cap refused), or
   ignore fd identity (`s_colour.fd`, `s_modemap.fd`, `s_stack.retry_fd`)
   so colour/mode-swap/retry apply on a different device or after fd reuse.

2. **`grid_worker.c` (225 lines) is dead code under test.** Detector entry
   requires `ts_grid_detects()` (`shade_pass.c:948` returns before
   `tp_grid_input_begin` at `:973`); the fake GL advertises no extensions
   (`tests/fake/fake_gl.c:244`) so detects is always false, and no scenario
   selects a crop type. The worker thread, generation reset,
   trylock/seen-locks, the `grid` kept-line publish (`grid_worker.c:110-119`)
   and the 3.3 MB allocation-failure path have zero coverage — including its
   fork interaction (finding 1).

3. **Shade path S2 never runs** (`shade_pass.c:1934-2168`, ~400 lines incl.
   `tp_shade_s2_free_locked`). Demotion to S2 needs EGL/GL/import failure
   (`shade_pass.c:161-199,1052-1124`); fake EGL always succeeds and fake GL
   never errors (`glGetError` ≡ `GL_NO_ERROR`, compile/link ≡ true).
   `owned_by_sdl=1` is likewise never set in shell. S2 is the fallback for
   exactly the GPUs most likely to misbehave.

4. **`dlsym` interposition and `thimsy_plane_ready` never called**
   (`real.c:204`, `:124`; zero references in any test). The SDL_LoadObject
   route — handle vs `RTLD_NEXT`/`RTLD_DEFAULT`, probe-for-missing-symbol,
   `THIMSY_HOOK=none`, missing required symbol → ready=0, and the
   DT_NEEDED-behind-libc resolution fallback (`real.c:48-65`, the
   safe-mode/Nano-fork configuration) — is entirely unverified. The test
   load order (hook before fakes) structurally cannot reach the fallback.

## Medium-high

5. **Fake KMS accepts kernel-invalid commits; menu geometry never asserted.**
   `tests/fake/fake_kms.c:1625-1640`: atomic validation checks only cap,
   TEST_ONLY+EVENT, live FB, refuse flag, immutable zpos. Unknown
   object/property IDs are silently skipped; no check of `possible_crtcs`,
   FB format/modifier vs plane IN_FORMATS, SRC-within-FB, CRTC rect vs
   mode, mutable zpos range, alpha range, blend enum, or property existence
   on that plane. `path_a` (`shell_test.c:595-603`) and `afbc` (`:805-808`)
   assert only FB_ID/CRTC_ID/zpos/blend substrings — never SRC/CRTC rect or
   alpha. Passing mutations: menu plane committed with `CRTC_W=1` or
   `SRC_W=0` (invisible menu), wrong alpha property ID, zpos=99 — green
   here, `EINVAL`/invisible on hardware. Same shape in legacy paths:
   `drmModeSetPlane` ignores `crtc_x/y`, `src_x/y`, flags, possible_crtcs
   (`fake_kms.c:1745-1768`), so `path_b` passes with the cursor plane offset
   to (100,100); `drmModeSetCrtc` ignores connectors/count/x
   (`:1710-1743`), so `modeset` passes with a bogus connector list.

6. **Completion/event semantics unmodeled; eager `shown`/`release`/`hidden`
   pass.** Fake flip/atomic apply plane state instantly, not at vblank
   (`fake_kms.c:1641-1675,1690-1707`); `fk_strict_flips` is off outside the
   BFI scenarios, so a 125 fps game loop on a 60 Hz CRTC never gets
   `EBUSY`; queued flip events are silently dropped oldest-first past 128
   (`:739-747`) and most scenarios never call `drmHandleEvent`. The game
   loop counts attempts, not successes (`shell_test.c:511-520`: flip return
   discarded, `frames++` unconditional), and `game_start` discards every
   return including `drmModeSetCrtc` (`:476-504`) — the fake flip succeeds
   even with no mode set. Passing mutations: hook sends
   `shown`/`hidden`/`release` on commit submission instead of completion;
   hook swallows/duplicates flip events or corrupts `user_data`; every flip
   returns `EBUSY` after `pause off`.

7. **Turn/shot/sample geometry and direction essentially unasserted.**
   `scenario_follow` checks only the first pixel of a uniform fill
   (`:1757`); `scenario_shot` only the first pixel (`:1807-1810`);
   `shot_scaled`/`shot_turned` check size, fd count, and that *a*
   `gl-draw`/`gl-read` occurred (`:1849-1852`, `:2103-2112`) — the fake logs
   bare `gl-draw` with no transform/rect (`fake_gl.c:123`). Turn scenarios
   assert only hook-buffer size/count/distinctness (`:1889-1903`, `:1960`,
   `:2014`). Passing mutations: swap 90↔270 in the shell wiring, flip shot
   rows, draw the scaled shot unscaled at origin ignoring the plane
   rectangle/black bars, transpose the sample grid. Core turn math is
   covered in `core_test.c`; the shell wiring feeding it angles/rects is
   not. Pixel content is fake-covered throughout: `glReadPixels` fills a
   constant (`fake_gl.c:275-292`), so orientation, channel order, rect
   placement, prefx-vs-shown fb choice, menu-quad blending and shade output
   correctness are all undetectable here.

## Medium

8. **CI green does not guarantee `shell_test` ran.** `Makefile:152-158`: if
   `pkg-config --exists libdrm gbm egl glesv2` fails, `check-shell` echoes
   "the shell test is skipped" and exits 0; `tests/run.sh:240` records
   failure only on non-zero exit and, unlike scenarios mode, never verifies
   the binary was built or the "60 scenarios" line appeared. (The branch
   review recorded this class generically; this is its concrete instance.)
   Today the workflow installs the headers, so it does run; an apt rename
   or partial install turns the suite into a no-op under "every suite
   passed". Related: `make check` (`Makefile:110-113`) runs only
   core/menu/osk — a green local `make check` says nothing about the hook.

9. **Unknown scenario name is a false pass.** `shell_test.c:3221,3246-3247`:
   filtering is `strcmp(argv[1], name) != 0 → continue`, extra args ignored,
   no validation anything matched. `shell_test bfi_legcy` runs zero
   scenarios, prints `0 scenarios, 0 failed`, exits 0 — exactly the
   manual re-run-one-flaky-scenario mode. A scenario recording zero CHECKs
   likewise passes (`_exit(s_failed ? 1 : 0)`, `:3239`).

10. **Inherited `THIMSY_*` environment not scrubbed.** `main` sets only
    `THIMSY_RUN_DIR`, `THIMSY_PERSIST_FILE`, `THIMSY_COLOUR_FILE`
    (`:3226-3235`). `THIMSY_OVERLAY_SOCK`, `THIMSY_RESCUE_SOCK`,
    `THIMSY_OUTPUT(_BELOW)`, `THIMSY_MENU_PATH`, `THIMSY_TURN_COPY`,
    `THIMSY_PANEL_ROTATION`, `THIMSY_DRM_LEASE_FD`, `THIMSY_STAGE_SOCK`,
    `THIMSY_OSK_DIR` etc. leak in from the invoking shell:
    `THIMSY_MENU_PATH=c` makes `x_name` pass even if the X-name picker is
    deleted; a staged-game `THIMSY_OVERLAY_SOCK` silently gives
    `rescue_modeset` (premise "no overlay at all", `:2300`) a real overlay.
    CI's clean env masks this.

11. **GL/EGL/GBM fakes are success-only; quad content and GL state restore
    unobservable.** `fake_gl.c` is all no-ops: compile/link always succeed,
    framebuffer always complete, `glDrawArrays` logs bare `gl-draw`.
    `demotion`/`x_name` assert only `fk_log_count("gl-draw") > 0` (`:677`),
    so path (c) drawing the wrong texture/size/alpha, or clobbering the
    game's GL state (README: "every GL state it touches put back"), passes;
    deleting the state-restore code passes. `reinit`'s "shaded" check is
    any flip whose FB isn't the game's two (`:812-820`). Fixed answers mask
    size bugs: `eglQuerySurface` and `GL_VIEWPORT` always 640×480
    (`fake_egl.c:159-168`, `fake_gl.c:191-195`), including in the 480×854
    `path_d`. No llvmpipe test covers the hook's quad/state integration.

12. **`ov_expect` is prefix-match-and-discard.** `shell_test.c:250-275`
    discards arbitrary lines until one *starts with* the prefix: extra,
    duplicate, out-of-order or malformed-trailing-field lines (`shownXYZ`,
    `hello 1 garbage`) pass. `ov_recv` (`:214-247`) doesn't check
    `MSG_TRUNC` and silently drops/leaks fds beyond 4. Received fds are
    only counted, never `fstat`/`mmap`-checked — a 4 KiB or wrong-content
    fd for menu buffers or `frozen` passes (the fake's prime export is
    itself always a 4096-byte memfd, `fake_kms.c:916-925`). `s_skipped` is
    never cleared between expects.

13. **fd identity ignored; unknown ioctls/caps succeed.** Game fd is the
    literal unopened `10` (`:459,482` — may collide with a real socket/memfd
    the hook opens); every fake KMS entry ignores `fd` (caps process-global,
    `fake_kms.c:862-886`), `drmPrimeFDToHandle` imports any fd ≥ 0 including
    sockets at any size (`:928-937` — `afbc` imports 4096-byte memfds as
    640×480 AFBC buffers), `drmIoctl` returns 0 for unknown requests
    (`:855`), `drmSetClientCap` returns 0 for unknown capabilities, AddFB2
    ignores offsets/flags/pitch-vs-size (`:1428-1442`). Passing mutation:
    hook commits/caps/imports on a closed or wrong-device fd, or issues a
    mistyped ioctl.

14. **Follow Screen: `prefx`, `fps`, resize fd unverified.**
    `scenario_follow` toggles prefx with no shader/turn active, so
    `last_game_fb == last_shown_fb` and the fill is uniform (`:1739,1759`);
    never bounds the sample rate (`:1761`); on resize checks only the
    `samples 24` prefix and fd count, never maps the new fd or checks
    size/seals/seq (`:1771-1772`). Passing mutations in `sample.c:80-134`:
    ignore `prefx`, ignore `fps`, resend the old 16×16 fd. Overlay
    disconnect/reconnect (`tp_sample_on_lost_locked`, `sample.c:107`) and
    sampling with no frame untested.

15. **Colour gaps.** Only a mismatched `output` line is tested (`:1463`); no
    docked `output HDMI-A-1` with `THIMSY_OUTPUT=HDMI-A-1` case — mutation
    `game_output_locked()` (`interpose.c:335`) always returning `"panel"`
    passes and docked colour silently never applies. Despite the
    "cross-channel matrix" comment (`:1427`) the matrix is diagonal
    (`:1431`); the sign-magnitude path in `to_s3132` (`interpose.c:893`) is
    never exercised — dropping the sign bit passes. `colour_atomic` never
    has the game set its own CTM/GAMMA_LUT, so "colour first, game's items
    after, game wins" (`interpose.c:1355-1360`) is untested. Only diagonal
    CTM entries and red-ramp + last green/blue LUT entries checked
    (`:1441-1447`). Parser robustness (short `matrix`, clamp at
    `interpose.c:1004`, malformed numbers) untested beyond missing
    header/unknown line. Stack-colour uses CTM-alone on both CRTCs
    (`:2149-2150`), so per-CRTC plan difference (`interpose.c:1085-1093`)
    is untested.

16. **Refusal/fallback error paths have no fake knob and no test.** Legacy
    locked-mode refusal fallback (`interpose.c:1532`), atomic modeset
    extras refusal fallback (`:1978-1985`), `lock_refused_locked` not
    retrying, legacy `colour_plan_set` refusal hash/retry (`:1055,1079,1156`)
    are never driven — the fake offers only `fk_refuse_plane`, used once for
    a non-modeset commit (`:1582`). Passing mutations: delete either
    fallback (game sees an error it would not have got), mark colour
    applied despite refused setprops.

17. **`docked_busy` never shows the menu; `buffers` guard untested.**
    `scenario_docked_busy` sends only `pause on` (`:1686-1689`), never
    `frame`/`show`. Mutation: steal Cluster0 at show/frame time rather than
    at pause — passes, defeating the header's "never taken" claim (`:73`).
    `take_nano_buffers`' guard (`menu_kms.c:290-298`: unasked, wrong
    `first`, fd-count mismatch, old set on screen) and any match of
    `m->w/h/pitch/format/modifier` against the `alloc` request are untested;
    deleting the guard passes. Invalid/partial Nano buffer sets generally
    (prime-import failure, AddFB failure at buffer *i*, partial cleanup)
    untested, and the fakes would accept a bogus set anyway (finding 13).

18. **Overlay fd hygiene on malformed/extra-fd packets untested; seqpacket
    adversarial surface untested.** Every overlay line sent is well-formed
    with exactly the expected fds. The close-on-parse-failure path
    (`overlay_link.c:168-175`), fd-dropping `shot`/`sample` branches
    (`:178-185`), `tp_seq_recv` excess-fd closing and SO_PEERCRED refusal
    (`seqpacket.c:33,104-111,120`), line truncation (`:50`), full-queue
    EAGAIN drop (`:68`), and garbage-as-heartbeat extending the watchdog
    (`overlay_link.c:172-174`) are never driven. Passing mutation: remove
    the `close(fds[i])` loops — fd leak in the game per junk packet,
    invisible here. Parser negatives exist in `menu_test`; the shell side
    effects do not.

19. **Overlay reconnect never happens.** Loss is tested (`rescue_a:2248`,
    `osk_overlay_gone:2699`) but no scenario accepts a second connection, so
    kept-line replay (`overlay_link.c:132-133`: shader/grid/target/path),
    second `tp_menu_on_connect_locked`, sample `told` reset, and
    respawned-overlay buffer re-issue are unobserved. `target`/`no_float`
    lifecycle likewise happy-path only (`:1692-1702`, `:1139`): stale target
    after switching to a non-custom type, duplicate suppression, and
    never-clearing `no_float_buffers` all pass. Rescue reconnect is covered
    only via modeset hang-up, not peer death.

20. **Retarget only via legacy flip.** Atomic-first retarget
    (`interpose.c:2169-2190`), SetCrtc-first (`:2161`), mode-blob remap
    (`retarget.c:294-299`), `tp_retarget_give_blob`, stage failure modes
    (timeout, wrong answer, answer without fd, extra fds;
    `retarget.c:111-141`), prime/AddFB failure mid-set with partial
    `made < n` (`:226-284`), and shared-handle/multi-plane/modifier fbs
    are unexercised. Fake revoke fails only flip/SetCrtc/commit with ENOENT;
    other revoked-lease errors and non-lease fd failures triggering spurious
    retarget untested.

21. **Game-called `drmModeAddFB` / `AddFB2WithModifiers` / `CloseFB` never
    called** (`interpose.c:51,114,139`). An AFBC/modifier game framebuffer's
    `record_fb`, shade import and retarget re-creation rest on hook-internal
    real-call uses only. `CloseFB` is the optional libdrm symbol whose
    absence `real.c:75` anticipates — neither presence nor absence tested.

22. **BFI × menu/modeset/teardown missing.** No scenario shows the menu
    while BFI runs (`bfi_kms.c:96` `menu_up_locked`; `bfi_rescue_link` is
    connected-but-hidden), modesets or loses the display mid-BFI, or
    exercises `tp_bfi_teardown_locked` except via retarget. Event-context
    variants: only version=2 + `page_flip_handler` (`:2757`); v1,
    `page_flip_handler2` (v3, `bfi_kms.c:1072-1079`), own `vblank_handler`
    pass-through (`:1065`), NULL ctx (`:1119`) untested. Black-buffer
    alloc/map failure and non-EBUSY commit refusal have no injection point.

23. **Lease fortified/64-bit entries untested** (`lease.c:98` openat64,
    `:113` `__open_2`, `:121` `__open64_2`) — precisely the entries a
    `_FORTIFY_SOURCE` game calls. Also O_TMPFILE mode-arg (`:48`), lease
    fd = 0/closed-between-check, card open with `O_PATH` at shell level.

## Medium-low / low

- **Cumulative log searches, loose timing.** `demotion` counts
  `test`/`gl-draw` over the whole log from process start (`:675-677`);
  `path_b`'s disable check searches from line 0 (`:716`); `gate_solo`
  watchdog bounds accept roughly (1.5 s, 2.5 s) for a specified 2 s
  (`:648-660`); `hidden` asserts exact log equality at one instant after a
  single flip (`:571-577`) and exercises no other interposer while hidden.
  `gate_listener`'s lock-free probe is vacuous if
  `thimsy_plane_shade_owned(0)` stops taking `tp_g.lock`, silently skips if
  `pthread_create` fails, and a detached probe from a previous call can
  satisfy the next (`:873-891`).
- **Stack residuals.** ASYNC stripping, lower x-offset, lower SetCrtc
  refusal, non-EBUSY refusal not retried, retry exhaustion at
  `TP_STACK_RETRY_TRIES=5` (test max busy count 2), and stacked/turned mode
  timing fields beyond vdisplay/vtotal/vrefresh/name (clock, vsync, type)
  unchecked (`interpose.c:512-519,557-589,706-718`).
- **Tautology:** `scenario_output_filter` asserts `encoder_id == 0`
  (`:1161`) but the fake never sets it (calloc'd, `fake_kms.c:997`) and
  `count_encoders` isn't asserted — deleting `c->count_encoders = 0`
  (`interpose.c:382`) passes; a real game would see the hidden panel's
  encoders.
- **Leaks/teardown unasserted.** `fk_handles_open()`/`fk_fbs_live()` exist
  but are never called; `fk_blobs_live()` only in colour scenarios.
  Per-show/hide GEM/FB/EGL leaks pass. Several scenarios end shown/paused
  (`demotion`, `x_name`, `afbc`, `modeset`) and `_exit` with hook threads
  live, so hide/teardown hangs/crashes on those paths are unexercised.
- **`lease_open` host assumptions.** Asserts opening `/dev/dri/card0` fails
  `ENOENT` (`:2412-2415`) — on a host with a real card it succeeds (and the
  fd leaks, overwritten at `:2420`) or fails `EACCES`, spurious failure.
  Hard-codes fd `987` as not-open without verifying (`:2445`).
- **Setup failures fprintf-only.** `mkdir`/`setenv` (`:3227-3234`),
  `pthread_create` (joins on possibly-uninitialised `pthread_t`),
  `sock_listen` (`:197-198`), `write_file`/`write_settings`, memfd creation
  (`:2808-2812`, falls back to fake fd 10) never increment `s_failed`.
  Mostly caught downstream; not always — if the persist write fails,
  `bfi_off` (`:2893`) still passes because BFI defaults off.
- **Wall-clock strictness/flake surface.** BFI/rescue/retarget assert on
  fixed sleeps with no poll-until (strict alternation and `busy == 0` over
  1.5 s, `:2935-2937` etc.), running at `nice -n 19` against a 120 s whole-
  binary timeout with `retarget`/`retarget_bfi` last in the table — a
  contended runner truncates the tail's coverage from that run's evidence.
  Negative assertions on fixed sleeps (colour wrong-output, follow-off,
  stack-busy) can false-pass under load.
- **Build/sanitizer divergence (disclosed, residual).** `-O0` + UBSan only
  (`Makefile:119`) vs production `-O2`; no ASan (documented dlsym reason),
  no TSan — heap overflows/UAF/races in the most privileged in-game code can
  pass while core code gets ASan. Direct-linked rather than `LD_PRELOAD`ed
  or SDL-linked, so preload/linked load-order paths are partially
  exercised. `fk_log()`/`fk_violation_text()` return unlocked buffers read
  while threads append (`fake_kms.c:190-192`).
- **Env switches never set:** `THIMSY_MENU_PATH` forced path,
  `THIMSY_GPU=G31`, `THIMSY_HOOK=none`, `THIMSY_PLANE_DEBUG`; malformed
  settings/colour beyond no-header/wrong-output, inotify queue overflow
  (`hook.c:185-199`) untested. `shot` failure whys `memfd`/`no-context`
  (`shot.c:46-63`) and sample send-failure retry (`sample.c:94-104`)
  untested. OSK pre-planted symlink attacks (`osk.c:111,158`, no
  `O_NOFOLLOW`) untested — typed-text confidentiality rests on it.
- **Housekeeping:** temp dirs under `/tmp/tp-shell-XXXXXX` never removed;
  header scenario list (`:13-113`) omits 14 registered scenarios
  (`output_none`, `refresh_off`, `follow`, `shot*`, `turn_shaded`,
  `turn_landscape`, five `rescue_*`, `lease_open`), understating coverage.

## Refactors, in leverage order

1. Fork-after-start scenario (game forks post-flip; assert child bypass,
   gate behaviour, fd closure) — covers finding 1 and half of 2.
2. Fake failure knobs: GL/EGL error injection (reaches S2), extension
   advertisement + crop preset (reaches grid_worker), commit/SetCrtc/
   setprop refusal knobs (finding 16), kernel-strict atomic validation
   (finding 5) behind a flag.
3. Harness green-path fixes: unknown scenario/zero checks fail; scrub
   `THIMSY_*` in `main`; `run.sh` verifies `shell_test` ran (scenario count
   line) or `check-shell` fails when headers are missing in CI mode.
4. Content assertions: non-uniform fill + rect/transform logging in fake GL
   (findings 7, 11, 14); exact-line `ov_expect` variant + fd payload checks
   (finding 12).
5. Adversarial socket scenarios: garbage/extra-fd packets, overlay
   reconnect with kept-line replay, peercred/truncation (findings 18, 19).

## Checked and cleared

Registration completeness: exactly 60 `scenario_*` definitions and 60
`kScenarios[]` entries, no duplicates or dead scenarios. Real production
code linked with hidden visibility, hook before fakes, hand-written protocol
strings (no self-oracle). Fork-per-scenario isolation, `alarm(30)`, signal
death as failure, CHECK accumulation, `no_violations()` in every scenario.
CI wiring as configured today (workflow installs headers, runs
`tests/run.sh cxx`); memory-floor/guard refusal is loud, not a skip.
Adequately covered: menu paths a/b/c/d incl. TEST_ONLY demotion, gate +
watchdog + listener lock/thread properties, modeset-while-shown, AFBC
docked/busy (pause-time), output filter/gone/none, dual-stack incl.
caps-first/mismatch/busy-retry/turned/colour, colour CTM/gamma/dim/atomic
happy paths, refresh lock/missing/off, turn launch/live/port/landscape/
shaded plumbing, rescue a/d/modeset/overlay-modeset, BFI cadence matrix,
lease open semantics, retarget happy path ×2 + BFI variant, sample/shot
plumbing + seals, OSK bridge lifecycle. Fake KMS correctly models caps
gating, X-name atomic refusal, immutable zpos, TEST_ONLY+EVENT refusal,
FB-id reuse, refuse-plane demotion, CRTC colour/mode blob rules.

## Gaps in this review

No code executed (read-only review); findings are mutation arguments from
the text, not demonstrated by running mutated builds. No device run.
Dedupe by prior report text.
</content>
</atem:invoke>
</atem:function_calls>