# Adversarial review: `linux/tools/overlay-z/src/ovz_game.c`

Queue base `373eaef6` (961 lines). Byte-identical at current `linux-next`
`b9d9665c` and on PR #164 (`remove/drastic-runner`), so every finding stands
at tip and survives #164. Review only; no fixes.

Evidence: full read of the file plus `ovz_core.h`, `kms.h`, `egl_gbm.h`, the
relevant `ovz_core.c`/`kms.c` bodies, the Makefile/README, `overlay.md`
section 12.1's invocations and `linux/tests/test_devtools.py`. The file
compiles clean on this host with the Makefile's flags
(`-std=c11 -Wall -Wextra -Werror -Wshadow`, libdrm/gbm/egl/glesv2 cflags)
and under `-fanalyzer`. No KMS/EGL/input device run. No prior single-file
review covers overlay-z, so nothing to dedupe against; the main review's
"CI never builds the image" point is not re-raised.

Verdict: the shape is right — pure statistics/report/comparison in
`ovz_core`, KMS in `kms.c`, GLES in `egl_gbm.c`, this file as the program
shell, and the injected menu modelled on the hook (converted flips, ASYNC
dropped while shown, solo commits after 2 silent periods, triple-buffered
menu). The weaknesses are in the shell's own state and verdicts: libdrm
errors are decoded from the wrong place, flip events are not matched to the
flip they complete, and several paths produce a recorded/PASS run in which
the thing being checked never happened.

## High

1. **libdrm failures are decoded from `errno`, but libdrm returns
   `-errno`.** `drmModePageFlip`, `drmModeAtomicCommit`,
   `drmModeSetPlane` and `drmModeSetCrtc` return the ioctl result
   (`-EBUSY`, `-EINVAL`, …); the in-tree hook code checks exactly that
   (`interpose.c`: `r == -EBUSY`). This file checks `errno` everywhere
   instead: `count_error` (`:372-380`), the ASYNC-refused fallbacks
   (`:398`, `:436`), the set-plane thread (`:348`), `menu_solo` (`:502`),
   the modeset take-down (`:525`), the modeset failure message
   (`:557-560`) and the first-flip-after-freeze verdict (`:941-944`).
   `errno` at those points is whatever an earlier library call left in it.
   Consequences: on a driver without async flips the EINVAL fallback
   normally never fires, so `--vsync off` fails every flip for the whole
   run instead of flipping with vsync; EBUSY is counted as a generic error
   (and vice versa if stale `errno` happens to be EBUSY), so Z2's EBUSY
   count and Z8's headline "accepted or EBUSY" answer are unreliable; the
   modeset failure message can name the wrong error. The same stale-`errno`
   pattern reaches `setup_menu`/`setup_buffers` (`:726`, `:745`), where
   `ovz_dumb_create` collapses `-errno` returns into `-1`.

2. **Flip events are not matched to the pending flip, and `wait_idle`
   abandons state the kernel still holds.** `on_flip` (`:151-184`) accepts
   any `user_data` that points into `bufs[]` — it never checks it is
   `pending`, and ignores the CRTC. `wait_idle` (`:225-233`) gives up
   after 1 s, counts an error and clears `pending`, but leaves `shown`,
   `menu_pending` and the kernel's queued flip untouched. If that event
   then arrives after a newer flip was submitted, `on_flip` treats the old
   buffer as newly shown, clears the newer flip's `pending`, and advances
   `menu_on` from a `menu_pending` that belongs to the newer commit. From
   there `next_cpu_buf` (`:235-241`) can hand back the buffer still queued
   for scanout to be drawn into, the GL path can release the buffer
   actually being scanned out (`:170-174`, including after a modeset put
   it up), and `menu_next` (`:294-318`) can redraw a menu buffer the plane
   is showing — breaking the header's "a buffer is reused only after the
   commit that replaced it completed" (`:15-16`). A signal during
   `wait_idle` reaches the same state faster: `g_stop` ends the wait with
   a flip in flight, and `summarise`/`ovz_kms_restore` run against it
   (`:953-957`).

## Medium-high

3. **The verdict is not bound to the run, and PASS is reachable with the
   check never happening.** `summarise` is `void` and `main` returns 0
   (`:753-833`, `:956-960`): a baseline FAIL, a missing/unparseable
   baseline and a failed `--save` all exit 0. `--check` accepts any id in
   the table for any option set (`:639-645`), stores the user's spelling,
   and the S2/Z2 choice is an exact `strcmp(opt.check, "S2")` (`:827`) —
   so `--check s2`, which `ovz_check_find` accepts case-insensitively,
   is compared with Z2's rules and saved as `check=s2`. The saved summary
   records no configuration (legacy/atomic, cpu/gl, vsync, inject,
   modeset, connector/mode/period, duration), the baseline's `check=`
   line is ignored by `ovz_summary_parse`, and missed vblanks are compared
   as absolute counts, so a shorter or differently-shaped run can pass
   against an unrelated baseline. `--save X --baseline X` truncates and
   rewrites X before reading it (`:799-822`), comparing the run with
   itself. A baseline over 4095 bytes is silently truncated, and any file
   with one recognised field parses (`ovz_summary_parse` returns the field
   count; only `< 0` is rejected). Worst, nothing requires frames: if
   `draw_frame` fails every time (GL present failure, `:263`, `:924-928`),
   if `--modeset-every` presents every frame by modeset (`:929-933`), if
   the atomic cap or a menu property is missing and injection disables
   itself (`:412-432`, `:471-490`), if the set-plane thread cannot be
   created (`:886-888`), or if an atomic request allocation/AddProperty
   fails uncounted (`:411`, `:418-421`), the run records zero
   errors/EBUSY/foreign/missed and zero spread — which `ovz_compare_z2`
   passes against any baseline. The summary does not even disclose that
   injection was disabled, since `opt.inject_ms` is zeroed (`:780`).

4. **S2's flash transaction goes stale on any non-flip presentation.**
   `draw_frame` consumes `flash_next` and pins `flash_buf`/`flash_key_us`
   at draw time (`:279-282`). If that flip then fails (`:940-951`), or the
   white frame is presented by a modeset (`:929-933`), no event ever
   completes the transaction: later presses are ignored because
   `flash_key_us` is still set (`:217`), and when the same buffer slot is
   eventually flipped with ordinary content, `on_flip` records that
   event as the key-to-flash latency (`:165-169`). Input set-up failures
   are similarly absorbed: `open_input` returns `void`, so a wrong
   `--input` path runs the whole check with no keys and S6 prints no
   held-key verdict; a failed `EVIOCSCLOCKID` disables flash but leaves
   the check as S2 (`:675-698`); a failed `EVIOCGKEY` reports "keys held
   at start: 0". Keys pressed during a freeze are not pumped until it
   ends (`:914-918`), so a combined freeze+flash run measures the freeze
   as latency.

5. **An explicit `--menu-plane` and inherited plane state are not
   validated.** Auto-selection checks overlay type, CRTC and linear
   ARGB8888 (`kms.c:192-207`); an explicit id is checked only for
   FB_ID/CRTC_ID properties (`:700-713`). It may be the primary plane
   itself — the converted commit then adds the game's FB_ID and then
   overwrites the same object's FB_ID/rectangles/blend with the menu
   (`:418-425`) — a cursor plane, a plane that cannot reach this CRTC, or
   one without linear ARGB8888. Stacking is best-effort: if the menu
   plane's zpos range tops out at or below the primary's, or zpos is
   immutable below it, `menu_zpos` is clamped/left and the menu commits
   successfully underneath the game (`:714-723`). `ovz_atomic_plane`
   never sets alpha or rotation and silently leaves blend when the enum
   is absent (`kms.c:448-456`), so a plane left at alpha 0, rotated, or
   in Coverage blend by a previous owner shows nothing or the wrong
   picture while every commit succeeds. A commit-time EINVAL from any of
   this does not disable injection (only a missing property does,
   `:425-432`), so every converted flip fails and the game never presents
   again, where the missing-property path flips alone.

6. **The set-plane thread shares state without synchronisation and is not
   coordinated with modesets.** `plane_shown` is `volatile int`, read by
   the main thread in `on_flip`, `flip` and the per-second print while
   the thread writes it; `menu_ebusy` is read in the print while the
   thread increments it (`:99-105`, `:332-368`, `:895-899`) — data races
   in C11 terms, whatever the hardware does. `menu_lock` covers only the
   pick inside `menu_next`; `menu_drawn`/`menu_last_draw` are read and
   written outside it (`:294-318`), safe only because exactly one caller
   exists per mode. The thread samples `menu_wanted` once per
   `1/menu_hz` sleep (`:365`), so `--menu-hz` below the inject rate
   aliases or misses shown/hidden phases entirely while the summary
   claims toggling every `--inject-menu` ms; nothing validates the
   combination. `modeset` deliberately does not take the plane down in
   set-plane mode (`:513`), so the thread keeps calling
   `drmModeSetPlane` concurrently with the main thread's
   `drmModeSetCrtc`/atomic modeset, and `--atomic` game flips can race
   legacy set-plane on the same fd — combinations `parse` allows without
   comment (`:573-673`).

7. **Markers and frame accounting exclude the modeset presentation.**
   `start_ms` is taken after KMS open, buffer and menu allocation and
   input open (`:854-874`), and the "first frame" kmsg marker fires on
   the first flip *event* (`:161-164`) — but the first frame was already
   presented by the initial `modeset(first)` (`:876-882`), so S5's
   launch-to-first-frame measure excludes set-up and one whole frame, and
   never fires at all if flips fail. Modeset-presented frames never
   increment `frames` (`:160`, `:510-569`), so fps and the frame count
   understate presentation, to zero in the modeset-every-frame case
   above. The freeze bookkeeping has the same shape: a freeze scheduled
   after `--secs` never runs yet Z8 still summarises "not run" with exit
   0; a freeze that starts runs its full `--freeze-for` past `--secs`
   (`:903-922`); and if the first post-freeze presentation is a modeset,
   `after_freeze_pending` stays set and labels a later flip as "the first
   flip after the freeze" (`:929-944`).

## Medium

8. **Async classification and interval accounting use event-time state.**
   `on_flip` decides whether a flip was async from `opt.vsync` and
   `plane_shown` at event time (`:159`), not at submission; in set-plane
   mode the thread can toggle `plane_shown` between submit and event, so
   sequence gaps from an async flip can be counted as missed vblanks (or
   a vsync flip's gaps excused). `wait_idle` serialises every flip, so
   `--vsync off` never queues more than one flip and measures
   event-delivery pacing as much as async presentation. Intervals are
   not broken after flip errors or `wait_idle` timeouts (only modeset
   and freeze call `ovz_flips_break`), so a refused flip's gap is counted
   again as missed/late on top of the error. A mode with no clock gives
   `period_ms == 0`, which disables missed/late judgement and makes the
   freeze solo threshold immediate, with no warning (`:858`, `:916`).

9. **Set-up/teardown partial failures leave the display as found only on
   the happy path.** After `ovz_kms_open` succeeds, the primary-plane,
   buffer, menu and first-draw failures return 1 without
   `ovz_kms_restore`/`ovz_kms_close` (`:861-880`); `ovz_plane_props_load`
   for the primary is unchecked beyond `fb_id` (`:860`). The menu plane
   is never explicitly taken down before restore/close, the input fd and
   dumb buffers are left to process exit, and restore itself is skipped
   silently when the saved fb's owner is gone (`kms.c:365-372`) — fine
   for a dev tool under `ovz-run`, but the operator is not told the panel
   was left showing the test picture.

10. **Option validation is per-field, not per-combination.** `strtod`
    accepts `inf`, so `--secs inf`/`--freeze-for inf` run until signalled
    and `--inject-menu inf` never toggles; a tiny positive
    `--inject-menu` makes `(now - start_ms) / opt.inject_ms` overflow
    the `uint64_t` cast in `menu_wanted` (`:288-291`), which is UB.
    Duplicated options silently last-win; `--inject-with`, `--menu-plane`
    and `--menu-hz` without `--inject-menu`, and `--freeze-after`
    without `--freeze-for`, are inert; `--menu-plane 0` means auto. The
    inferred check id has no GL case, so the documented Z10 invocation
    (`ovz-game --draw gl`) banners and saves as Z2 (`:661-671`).

11. **Poll/event errors are invisible.** `pump` ignores `POLLERR`/`POLLHUP`
    on both fds and the return of `drmHandleEvent` (`:201-205`); a dead
    input device or a DRM fd error presents as timeouts and counted
    errors with no diagnosis, and the main loop can spin through
    draw/flip-fail/`pump(5)` for the whole run. Input reads that return
    an error are indistinguishable from no keys.

12. **The hook stand-in is a second implementation, and this TU is
    effectively untested.** Converted flips, solo commits, set-plane,
    modeset take-down and the summary/verdict logic are ~700 lines of
    global state in this file, reimplementing behaviour that
    `libthimsy-plane` also implements, with no shared scheduler/state
    core — so Z2/Z8 validate the model, and divergence between model and
    hook is exactly what they cannot see. `make check` builds only
    `ovz_core`'s tests; `test_devtools.py` pins two substrings of this
    file (the atomic modeset call, `menu_solo(` in the freeze). The
    programs build only in a dev image or by hand (Makefile/README), so
    none of the state transitions above are exercised anywhere; that it
    compiles clean here is host evidence only.

## Cleared

- The pure-core seam: statistics, summary format, Z2/S2 comparisons,
  check table and pictures live in `ovz_core` with host tests; this file
  does not duplicate them.
- Normal-path menu buffer rotation: with events arriving, a menu buffer
  is not redrawn while it is `menu_on` or `menu_pending`, and the
  take-down is a converted flip or a blocking solo commit, matching the
  hook model in the header.
- Half-built atomic requests are never committed: missing menu property
  or refused atomic cap frees the request and flips the game alone
  (the verdict hole in finding 3 is that this is not reported as a
  failed check, not the fallback itself).
- ASYNC is dropped on converted flips and counted (`async_dropped`);
  solo commits are blocking with no event, so they cannot manufacture
  foreign flip events.
- The atomic modeset sets the primary's whole state, not just FB_ID,
  and the menu is taken down around it in atomic-inject mode.
- Input timestamps are moved onto `CLOCK_MONOTONIC` when the device
  allows it, held keys are listed when `EVIOCGKEY` works, and the
  banner prints the check and pass rule before anything runs.
- Signal handling is a `sig_atomic_t` flag; the set-plane thread is
  joined before the summary in the normal path.

## Refactors, in leverage order

1. Decode libdrm results once: `rc < 0 ? -rc : 0` into a local error
   value threaded through `count_error`, the fallbacks, the thread,
   solo, modeset and the freeze verdict; never read `errno` after a
   libdrm call.
2. Make flip completion a state machine: record the submitted buffer,
   menu index and async flag with the pending flip; match events to it
   (buffer + CRTC); on timeout, drain or quarantine the in-flight flip
   and invalidate `shown`/`menu_on` rather than clearing `pending` and
   continuing as if synchronised.
3. Bind the verdict to the run: canonicalise the check id at parse,
   record the full configuration and duration in the summary, require
   the baseline's check/config to match (or say why not), reject
   save==baseline and partial/truncated baselines, require a minimum
   frame/interval count and that injection actually happened, and exit
   non-zero on FAIL/no-baseline/save failure.
4. Treat the flash as a transaction completed only by its own flip
   event; cancel it on flip failure/modeset, and fail set-up when
   `--input` cannot be opened or clocked for S2/S6.
5. Validate an explicit menu plane like the auto-pick (type, CRTC,
   format/modifier, not the primary), reset alpha/rotation/blend
   explicitly, warn or fail when zpos cannot put it above the primary,
   and disable injection (with a failed verdict) on commit EINVAL as on
   missing properties.
6. Give the set-plane thread atomic state (or fold it into the main
   loop's scheduler), validate `menu_hz` against the inject period, and
   take the plane down around modesets in both inject modes.
7. Mark and count modeset presentations as frames, move the start
   marker to process start, and make freeze/modeset/flash bookkeeping
   label the presentation that actually happened.
8. Extract the menu/flip scheduler into `ovz_core` (or share the hook's)
   with host tests for the transitions above, and compile the three
   programs in CI where the headers exist, even if they only run on a
   device.

## Gaps

No device run: KMS flip/commit error returns, plane behaviour, EGL/GBM
buffer recycling and input timing are from the code, the in-tree hook's
`-EBUSY` convention and libdrm's documented return style, not from
hardware. Whether closing the master fd reliably blanks the menu plane
on the target drivers was not tested. The GL path was compiled, not run.
