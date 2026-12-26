# Adversarial review #427: `nano/platform/linux/tests/secondscreen_test.cpp` (407 lines)

Reviewed at queue base `373eaef6` (sha256 `c4ec3edd…`, verified against
the laptop worktree; review branch head `90a688759`, clean). At
linux-next tip `6ec58779c` this test, `display/SecondScreen.h` and
`SecondScreenSeam.cpp` are unchanged; `display/SecondScreen.cpp`
only factors `outputMatrix`'s quarter-turn table into
`NanoCanvasTurn.h` with identical values, so every finding stands at
tip. Review only, no fixes.

Evidence: full read of the test, `display/SecondScreen.{h,cpp}`, the
seam callers in `SecondScreenSeam.cpp` (`poll`/`create`/`present`),
`libthimsy/testing/fake_kms.h`, and `display_test.cpp`'s coverage of
the delegated `pickOutputMode`/`pickRotation`. Standalone build
replicating `platform.mk`'s sources and flags for this target
(`platform.mk` itself refused: its memory guard wants 6 GB
MemAvailable; plain `-O0 -g`, no ASan): **21/21 passed**. The suite
is CI-wired (`tests/run.sh` → `platform.mk check`, registered in
`mk.d/second-screen.mk`). Twenty-five subject mutations in
`SecondScreen.cpp`: **nineteen stayed green**, six went red
(controls: blit order swapped, plan ignoring lit CRTCs,
`overlayChoice` panel-first, lease-fd cap widened, plan monitor flag
inverted, output y-flip dropped).

Dedupe: the `SecondScreenSeam.cpp` review already filed the seam
itself being untested, the lease fd trusted as-found (0–1023, stdio
included), and `poll()` writing `*out` on false; the dual-screen
reviews filed the session module's and patch-text suites' gaps.
None of that is refiled; this is the GPU-free helpers' own suite.

**Verdict:** a strong happy-path suite — exact KMS call vectors, the
EBUSY waiting frame, lease-vs-home lit-CRTC planning, exact refusal
strings, all sixteen blit turn pairs. Its false confidence is in
identity and wiring: the `Want` ids are never shown to distinguish
one connector from another, several delegated rules are tested at
their own suite but not through this file's conversion/forwarding
layer, and the failure arms of `FlipChain`/`plan`/`removeFileFbs`
are mostly unpresented even though the fake (and the io-wrapper
trick the remove tests already use) can present them.

## Medium

1. **`Want` identity is never pinned to the connector, and the
   off-state fields are sampled.** Mutations that stayed green:
   `homeWant`'s id ignoring the connector name (hash of `""` plus
   splashes), `overlayWant`'s id constant `1`, `homeWant` reporting
   `mainIsMonitor` only while on, `overlayWant` accepting any
   non-empty `mainNow` as arranged (only `""`/`"monitor"`/`"panel"`
   are presented), and `panelWant` setting `builtInPanel` whenever
   the panel is named, leased or not. The id is the recreation
   trigger: `poll()` reports changed only on on/id/mainIsMonitor/
   builtInPanel, so a second screen renamed in kind — `DSI-1` →
   `DSI-2`, `HDMI-A-1` → `HDMI-A-2` — with the same splash count
   must change the id or Nano keeps the old surface while `sTarget`
   silently moves. The suite asserts id stability, splash change,
   and panel-vs-dual difference, but never two connectors. The
   off-state fields matter for the same reason: `mainIsMonitor`
   while off is what routes touches (`mTargetMonitor`), and the
   overlay-choice test pins it for `overlayWant` but no test pins
   it for `homeWant` off (not shown, same kind, unnamed).

2. **Delegated rules are covered at their own suite, not through
   this file's wiring.** Green mutations: panel `pickMode` always
   returning the first mode (the preferred panel mode is first in
   every fixture, so "preferred, else first" is never
   distinguished), the monitor conversion dropping `interlaced`,
   and dropping `refreshHz` (`display_test.cpp` pins
   `pickOutputMode` on `OutputMode` values directly, including
   interlaced and refresh ranking; nothing pins that `pickMode`
   copies those fields across), and `panelTurn` ignoring its
   `fbcon` argument entirely (every call passes `""`; `display_test`
   covers `Display`'s own `pickRotation` call, not `panelTurn`'s
   forwarding — and the seam passes a real `readFbcon()`).
   Unpresented beside them: a monitor whose modes none fit
   (`pickMode` −1, `plan`'s "lists no mode that fits"), and
   `panelTurn`'s other orientations and invalid device rotations.

3. **`isMonitor`'s panel list is half presented.** Only `DSI-`,
   `eDP-`, `LVDS-` are asserted non-monitors; deleting `DPI-` and
   `SPI-` from the list stayed green, as did dropping the dash
   from every prefix (`"DSIX-1"`, bare `"eDP"`). A DPI/SPI panel
   read as a monitor inverts `homeWant`'s other-kind check, gets
   the monitor Auto mode rule in `plan`, and is never turned (the
   seam calls `panelTurn` only for non-monitors). `DVI`/`VGA` and
   the empty name are likewise unpresented.

## Medium-low

4. **`FlipChain`'s failure and lifecycle arms are unpresented.**
   Green mutations: a non-EBUSY flip error swallowed (present
   reports success and queues the slot), `off()` keeping
   shown/queued/waiting, and a failed modeset still recording
   `shown_`. No test presents a flip refused for a reason other
   than EBUSY (the fake refuses an unknown fb with `EINVAL`),
   present-after-`off`, `off` while unlit or twice, or a modeset
   retry after failure. The seam recreates the chain per `create`
   and ignores `present`'s result (already filed in the seam
   review), which bounds the blast radius today; the header's
   contract ("false with *err when … a flip is refused for another
   reason") is nevertheless pinned nowhere.

5. **Size/turn sampling stops at 90°.** `logicalSize` at 270 not
   swapping stayed green, as did `swapsAxes` true only for the
   90° matrix: `Sizes` presents 90 and 0, `OutputMatrices` checks
   `swapsAxes` at 90/180, and `canvasSize` only with 90/0 matrices
   — while `panelTurn`'s own test returns 270, the turn a real
   panel then feeds to `logicalSize`/`outputMatrix`/`canvasSize`.
   The blit transpose is likewise indistinguishable here: every
   `outputMatrix` value is a symmetric reflection, so dropping
   `transpose(out)` stayed green (swapping the multiply order went
   red, the control). That is unreachable-domain equivalence for
   today's callers (draw and out both come from that family), but
   `multiply`/`transpose` as the header's general API are pinned
   only through it.

6. **`plan` and `removeFileFbs` error arms beyond the presented
   ones.** No test fails `readCard`, `crtcLit`, or `readModes`
   through `plan` (the io-wrapper the remove tests use can), checks
   `*out` untouched on refusal, or presents a connector whose only
   usable CRTC is lit while another is free (both fixture encoders
   allow both CRTCs, so `possible_crtcs` never binds). For
   `removeFileFbs`: ignoring framebuffer-list growth between the
   two `GETRESOURCES` calls stayed green, reporting the last RMFB
   error instead of the first stayed green (only one refusal is
   presented), and the second `GETRESOURCES` failing, the
   kept-changing retry limit, and `*err` on success are
   unpresented.

## Low

- `parseLeaseFd` accepts leading whitespace and a `+` sign
  (`strtol`); unpresented and unpinned either way. The stage sets
  the variable, so this is dialect, not exposure — the fd-range
  trust itself is the seam review's finding.
- Existence over exactness in the small: `plan`'s connector name,
  `turnDeg` left 0, and the monitor mode's height/refresh are
  unasserted (the panel mode's height is pinned indirectly by the
  `setcrtc … 480x640` call string); `probes == 0` is asserted for
  one plan only; `builtInPanel == false` is asserted for
  `overlayWant` but not `homeWant`.
- No test-count floor: `platform.mk check` requires each binary's
  summary line, so deleting a test from this file is green in CI
  as long as the rest pass.

## Cleared

Exact `kmsCalls` vectors for the flip sequence, the restarted
overlay's modeset, and framebuffer removal (including the refused
middle one: count, error, and the survivor asserted); the waiting
frame redrawn in its own buffer and never drawing into shown or
queued slots; lease planning over a lit CRTC vs the home leaving
it, with the plan-ignores-lit control red in six tests; refusal
strings exact for not-on-card, disconnected, and no-mode; all
sixteen blit pairs with identity exactly on the diagonal; output
matrices exact at 0/90/180/270/−90; `overlayChoice` precedence
with the panel-first control red; lease-fd boundaries at
0/1023/1024 and overflow text; the suite runs in CI, sanitized
in tree.

## Gaps

No device or real-card run; the seam's GPU side is out of scope
(deduped above). Verification was the standalone plain build, not
`platform.mk`'s ASan build (memory guard) and not the laptop
(relay red, tiny jobs only — used for hash/head verification and
posting). Mutations were subject-side in `SecondScreen.cpp` only;
fixture mutations and `Display.cpp`/`kms.cpp` internals were read
only where this suite's wiring touches them. Tip assessed by diff
(the `NanoCanvasTurn.h` factoring), not a tip rebuild.
