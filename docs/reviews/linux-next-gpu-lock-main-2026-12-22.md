# Adversarial review: `tools/gpu-lock-test/src/org/thimsy/gpulocktest/Main.java`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (463 lines). Byte-identical at
linux-next tip `3f3bc53d`, so every finding stands at tip.

Evidence: full read of the file plus `GpuRenderer.java`, the README and
manifest, `tests/unit/test_gpu_lock_test.py`, and the Linux port's
recorded differences (`DECISIONS.md` CU-TOOLS-OVZ-5). Compiled clean
with JDK 17 against an API 36 `android.jar` (`-source 11 -target 11`;
the build script asks for API 34). No device run; `GLSurfaceView`,
EGL-config and activity-lifecycle semantics are from the Android
contracts and the code's own comments.

Deduped against PR #160: the `GpuRenderer.java` review filed the
renderer's loop bound, probe abandonment, reset-by-enumeration, hog
tuning, hang watch and the missing CI compile gate, and read this file
only for the seam; the `linux/tools/gpu-lock-test/src/gpu_lock_test.c`
review filed the Linux shell. Cited, not re-raised. This review is the
activity itself: consent, mode state, lifecycle, and what its surface
choice does to the renderer's measurements.

## Architecture verdict

The safety centre is right and unusually deliberate for a test app:
the exported activity never starts an intent-named mode by itself,
Cancel holds the focus, the first pad key in touch mode only moves
focus to Cancel (and its release is swallowed), the extra is removed
so it is asked once, and a recreated activity does not re-ask. The
weaknesses are identity and latching at the joins: the surface format
silently quantizes the renderer's per-draw tag, "blocking" latches
before the blocking thing has happened, re-choosing the current mode
is logged as a start that never happens, and the confirmation panel
is neither modal nor bound to the request it first showed.

## Medium-high

### 1. The chosen EGL config is RGB565, so the stall draw's tag almost never reads back equal

`glView.setEGLConfigChooser(false)` (`:83`) is Android's boolean
chooser: a config as close as possible to a 16-bit RGB frame buffer,
with or without depth — here without. The renderer's identity scheme
is a blue tag of 1–250 written as `tag / 255f` and compared for exact
byte equality on readback. Probe draws land in an RGBA8 offscreen
target and are unaffected, but `stall`'s centre-pixel verdict reads
the default framebuffer: blue survives at 5 bits, so the read-back
byte equals the tag for only about 30 of the 250 tag values (the
multiples-of-8.23 round-trips), however completely the draw wrote.
The log therefore says "not this draw's tag, so it never wrote there"
for roughly seven stall draws in eight that did write — the one
verdict stall exists to give, inverted by a surface choice in this
file that nothing comments on. `setEGLConfigChooser(8, 8, 8, 8, 0, 0)`
keeps the no-depth intent and the tag. (The renderer review's
tag-aliasing finding was about the 250 wrap; this is the surface
underneath it.)

### 2. `blocking` latches before anything blocks, and cannot be taken back

`choose("stall")` sets `blocking = true` and disables the buttons
(`:259-265`) before the GL thread has submitted anything. If the
program failed to build, the renderer returns from `onDrawFrame`
before `stallForever`, `onStallSubmitted` never fires, and the UI
thread never waits — but `blocking` stays true for the life of the
activity: buttons disabled, `choose` and intent modes ignored, status
reading `mode: stall` over an idle clear. The same latch applies
while stall is merely queued behind a running hang or probe draw:
the operator cannot cancel a stall that has not started, and the
status claims it has. `ui-freeze` has the mirror shape: if the
window's first draw never happens, `afterFirstDraw` never runs, the
UI never freezes, and the app is neither frozen nor usable. There is
no timeout, error path, or re-enable in either arm; only Back/Close
escapes a state the log describes as a lock-up.

### 3. Re-choosing the current mode logs a start that never happens

`choose` writes `renderer.requestedMode` and logs `mode <name>`
unconditionally (`:248-249`, `startRendering`). The renderer enters a
mode only when `requestedMode != mode`, so pressing `probe` after a
finished probe — the natural way to run it again — changes nothing:
`probeDone` stays true, the old `probeResult` stays on screen, no new
draws are submitted, and the log records a fresh `mode probe`.
Re-pressing `hog` likewise never re-tunes. The operator's evidence
(log plus status) says a run started; the GPU is idle-clearing. A
restart needs a token the renderer can see change (an epoch beside
`requestedMode`), or `choose` must refuse/report "already in probe"
instead of logging a start.

### 4. Switching to `ui-freeze` from a GPU mode keeps the GPU work it is meant to exclude

The `ui-freeze` arm sets `requestedMode = IDLE` and
`RENDERMODE_WHEN_DIRTY` but never calls `requestRender`, so the GL
thread does not enter IDLE until some later surface event — which,
once the UI thread sleeps, never comes. Worse, the in-flight work is
not drained: chosen during `hang`, `probe` or a tuned `hog`, the
current draw (and hog's queued draws) keep holding the GPU while the
UI thread freezes 300 ms later. The baseline "unresponsive app, no
GPU work" is then neither: the CPU menu test measures a GPU lock
plus a UI freeze, and the status frame explaining it is queued
behind the very draws it describes (`afterDrawn` waits for the
window's first-ever draw, `:308-314`, not for this status to be
presented; 300 ms is less than one hog frame, let alone a full
queue). The same presentation gap applies to `stall`: its status
frame competes with the stall draw itself. Either refuse
`ui-freeze` from a GPU mode, or wait for the renderer to report IDLE
and a presented frame before freezing.

### 5. Context-loss forcing runs on the UI thread without the pause contract

`onContextLost` posts a UI-thread runnable that, a second later,
calls `glView.onPause()` / `onResume()` (`:355-369`). Unlike
`onPause`, it never sets `renderer.pausing = true`, so a probe draw
is not abandoned and `glView.onPause()` waits for the GL thread
between frames — in `hang`, that wait is the wedged swap, and the UI
thread blocks indefinitely: a mode whose point is "UI alive, GPU
stuck" silently becomes a UI freeze because a context was lost. The
runnable also checks neither paused nor destroyed state: if the
operator backgrounds the app inside the second, it resumes the
`GLSurfaceView` in a paused activity and continuous hang/hog
rendering continues off-screen; `renderer.resumes` is incremented for
a resume the activity never had, which is the counter the renderer
uses to classify the next context. Multiple queued runnables whose
forcing creates no context each repeat the pause/resume cycle.

### 6. The confirmation is not bound to the request it first showed

Three shapes, one theme — consent identity:

- The panel is not modal. While it asks about an intent's mode, the
  five mode buttons stay visible and enabled, and choosing one by
  touch or D-pad (`choose` directly) leaves the panel up: the
  operator can start `hog`, and minutes later press Start on the
  still-open panel and switch to the intent's `stall`. The number
  keys do hide the panel (`:388-389`); the buttons do not — the two
  local paths disagree about what choosing means for a pending ask.
- A second intent replaces `pendingMode` and the panel text in place
  (`askFromIntent`, `:199-208`). The mode named when the operator
  read the panel and reached for Start is not necessarily the mode
  Start starts; focus is reset to Cancel, which covers the pad path,
  but a touch tap already in flight lands on the same button with a
  new meaning.
- The ask never expires and carries no age or sender. An intent sent
  hours earlier still presents as a live question when the activity
  is next foregrounded, and `FLAG_KEEP_SCREEN_ON` (`:72`) holds the
  screen awake behind it indefinitely.

## Medium

### 7. An unknown intent mode is logged and retained at attacker-chosen length

`askFromIntent` logs the raw extra before validating it (`:193`) and
the unknown arm stores it whole in `note` (`:242`), which
`showStatus` rebuilds and `setText`s every 250 ms. Any app that can
start the exported activity can supply a near-binder-limit string
with newlines: it lands in logcat verbatim (forging `GpuLockTest`
lines the device checks are read from) and makes every status refresh
lay out a megabyte of text. Validation (exact match against `MODES`,
length cap) belongs before the log line, and the note should name the
rejection, not quote the input.

### 8. Recreation loses the mode, the ask, and the intent — silently

Nothing is saved in `onSaveInstanceState`, and `onCreate` skips the
intent whenever `state != null` (`:171-173`). The manifest's
`configChanges` covers rotation/density/uiMode but not `fontScale`,
`locale`, `layoutDirection` or `colorMode`: changing font size
mid-`hog` recreates the activity with a fresh renderer in IDLE, the
mode simply stops, the status reads `mode: none`, and the intent
that started the test is never re-asked. A pending confirmation
vanishes the same way. For a tool whose runs are timed against
rescue behaviour, a silent return to idle is a false "the app
recovered" data point; either save/restore mode and pending ask, or
log and show that the test ended by recreation.

### 9. Status is three clocks and two mode variables, read torn

`showStatus` prints this file's `mode` (set at choose time) beside
the renderer's `mode`/`iterations`/`probeResult` (set when the GL
thread next enters), so during any transition — or forever, per
findings 2–4 — the headline and the details describe different runs,
with nothing marking the requested mode as not yet taken. The
volatile counters are read field by field, so `pendingDraws` and
`oldestPendingNanos` can come from different frames (`pending: 0`
with an oldest age, or the reverse). `N` and the probe line key off
the renderer's mode while the note keys off this file's. A single
snapshot object published by the renderer, plus "requested vs
running" in the headline, would make the status line evidence rather
than a collage. `String.format` also follows the default locale, so
the decimal separator in the status (and, in the renderer, the log)
varies with device locale.

### 10. Key handling edges

- `swallowUp` is one slot with no generation: if the swallowed
  release is delivered to another window (focus change, pause), the
  stale code eats the next genuine release of that key — including a
  later A press's click.
- A/Enter/DPAD_CENTER are intercepted for every focused button and
  clicked on release, so focus moving between press and release
  (an intent arriving does exactly that) clicks the newly focused
  button, not the one pressed on. The pad-confirm path is protected
  by the focus reset to Cancel; the general shape is not.
- Back finishes the activity even with a confirmation open, rather
  than cancelling the ask — and in `hang` that finish runs
  `onPause`, which blocks on the GL thread (documented there, but the
  operator's "just back out" becomes another wedge shape).
- The refresh chain reposts only after `showStatus` returns; one
  exception in it stops status updates for the life of the activity
  with no log.

### 11. Smaller shapes

- The panel has no scroll and fixed text sizes: warning + status +
  button row + confirmation can exceed a short landscape window,
  putting Start/Cancel off-screen for touch. The Cube's square panel
  fits; the tool is also run on other units.
- Status refresh `setText` at 4 Hz makes HWUI redraw the panel
  throughout `hog`, competing for the GPU whose draw time is being
  tuned and reported; the measurement includes its own display.
- `WARNING` tells the operator to use the function button and Close
  App; run without Nano's overlay (a stock unit), neither exists and
  the text names no fallback (Back, `am force-stop`).
- `onContextLost`'s runnable is never removed on destroy; the
  `isFinishing` check does not cover a destroyed-but-not-finishing
  activity.
- The Python test pins this file by substring (`pendingMode = m;`,
  one `choose(m);` in the ask path): the button-bypasses-panel,
  panel-replacement and RGB565 shapes above are all invisible to it.

## Cleared

- Intent modes never auto-start; Cancel focus, touch-mode first-key
  handling and release swallowing, `removeExtra`, unknown modes
  reported not started, and no re-ask after recreation are all as
  documented. The Linux port's lack of a confirm step is a recorded
  decision (CU-TOOLS-OVZ-5), not a gap here.
- `blocking` does stop re-entry once a blocking mode is chosen, and
  the stall UI wait is genuinely unbounded with interrupts swallowed,
  as specified.
- Volatile counter publication from the GL thread, refresh removal in
  `onPause`, keep-screen-on during a run, `singleTask` delivery of a
  second intent to `onNewIntent`, and number-key/pad/touch selection
  all match the README.
- Compiles clean (above); no file, network or shell input reaches the
  activity beyond the intent extra.

## Refactors, in leverage order

1. Request an RGBA8888 config so the tag the renderer writes is the
   tag it can read back.
2. One mode state machine: requested vs running vs pending-ask vs
   blocking, with a restart epoch, `blocking` latched only when the
   block is entered, and an error/timeout path that re-enables the
   buttons.
3. Make the confirmation modal and single-shot: any local choice
   dismisses it, a replacement intent re-asks from Cancel with the
   change logged, and the ask expires.
4. `ui-freeze` only from idle (or after the renderer reports IDLE and
   the status frame is presented); context-loss forcing off the UI
   thread, honouring `pausing` and lifecycle state.
5. Save/restore mode and pending ask across recreation, or end the
   test loudly when recreation happens.

## Gaps

Static review plus a compile check; no device run, so the RGB565
tag loss, `GLSurfaceView.onPause` blocking in hang/probe, background
resume from the context-loss runnable, and recreation shapes are
assessed from the Android contracts and the renderer's code, not
observed on a Cube. Whether the shipped units' EGL offers an ES 3
RGB565 config at all (and what the chooser falls back to if not) was
not checked against a driver. Tip assessed by diff (empty).
