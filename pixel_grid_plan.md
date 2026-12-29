# Plan: pixel-grid reconstruction for 4:3 Cropped and 8:7 Cropped

Date: 2026-12-04
Base: `nano-144` at `141c033` (Merge branch test44)
Status: implemented in `patches/thimsy/0001-thimsy.patch` and this repo, and verified on the host
(§12.6). Not yet built in AOSP or run on a Cube.

## 1. Summary

Today the global shaders 4:3 Cropped and 8:7 Cropped sample the emulator's game layer with
sharp bilinear (`ThimsySurfaceScaler`). The game layer has usually been scaled already. When
the projection is close to the layer's own size (720 → 800), sharp bilinear falls back to
plain bilinear. The result is bilinear filtering on a picture the emulator already filtered
with bilinear, so the blur adds up.

The new shaders:

1. **Detect the original pixel grid on each axis.** They analyse the game layer's buffer and
   find the native resolution, the scale factor and the phase the emulator scaled from (for
   example 320 × 240 scaled 2.25× to 720 × 540). When the emulator hands SurfaceFlinger a
   small native buffer and lets it do the enlarging, the buffer's own texels are the grid
   (§4).
2. **Reconstruct the native pixels.** On each axis whose grid is known, they rebuild the
   native image from the scaled buffer. They assume bilinear scaling, and they also
   recognise nearest and sharp bilinear scaling.
3. **Rescale with sharp bilinear** from the native image to the projection: 2.5× and 3× in
   the example, which gives 800 × 720. They fall back to plain bilinear on any axis where the
   grid isn't known with confidence. The two axes are decided separately.
4. **Apply the new fixed projection.**
   - 4:3 Cropped: the frame is scaled from 720 × 720 to 800 × 800 and centre-cropped by 10%.
   - 8:7 Cropped: the frame is scaled from 720 × 720 to 800 × 960 and centre-cropped on both
     axes.

The cheap per-pixel work runs on the GPU. A tiny per-frame analysis result is read back
without blocking, so the grid estimate and its stabilisation run on the CPU, on a worker
thread, on about 23 KB of data per frame.

## 2. Decisions taken

| Question | Decision |
|---|---|
| Base | The `nano-144` head, where the current 4:3 and 8:7 Cropped shaders live (`patches/thimsy/0001-thimsy.patch`, `mods/retroarch-shaders/`). |
| What the shader analyses and scales | The launched emulator's **game layer**, picked as today (`gammaSelectSurfaceFilterLayer`), not the whole composed frame. Overlays, touch controls and system UI on other layers don't disturb detection and aren't resampled. |
| Shader names, property values, menus | Unchanged: `4x3-cropped` and `8x7-cropped`, with the existing labels and translations in Nano's Global Shaders, the video player and ShaderControl. Only the behaviour changes. |
| RetroArch presets (`rg_cube_4_3_cropped`, `rg_cube_8_7_cropped`) | They stay. Inside RetroArch the shader receives the core's native frame, so the grid is known exactly. Their maths already produces the new geometry (§3), so only their header comments change. Grid reconstruction applies only to the OS shaders. |

## 3. Output geometry

"Frame" means the game layer's picture as Android would place it on the display: 720 × 720 on
the panel. That picture is scaled about the display centre by per-axis factors `Sx` and `Sy`,
then cropped to the display.

| Shader | Panel scale | Sx | Sy | 4:3 picture (720 × 540) becomes | Visible |
|---|---|---|---|---|---|
| 4:3 Cropped | 720² → 800 × 800 | 10/9 | 10/9 | 800 × 600 | 720 × 600 at y = 60; 40 projected px cut from each side, black rows above and below |
| 8:7 Cropped | 720² → 800 × 960 | 10/9 | 4/3 | 800 × 720 | 720 × 720; 40 px cut left and right, 120 px (all bar) cut top and bottom |

For display pixel centre `p` on an axis with display size `D` and centre `C = D/2`, the frame
position sampled is `q = C + (p − C) / S`. Anything that falls outside the layer's picture is
black, as today.

**Other display sizes** (a monitor showing its own copy of the game layer). The rule is
written so that it gives the panel numbers above and keeps today's projections on other
displays. `A` is the display's largest centred 4:3 area and `m = min(W, H)`:

- 4:3 Cropped: `Sx = Sy = 10/9`. That gives 800 × 600 on the panel and 1600 × 1200 at 1080p,
  the same as today.
- 8:7 Cropped: `Sx = (10/9)·m / A.width` and `Sy = m / A.height`. That gives 800 × 720 on the
  panel (Sx = 10/9, Sy = 4/3) and 1200 × 1080 at 1080p (Sx = 5/6, Sy = 1), the same as today.

This replaces `gammaCropProjection`. The projection no longer looks at the picture's shape:
- no "within 5% of 4:3" test;
- no "largest centred 4:3 rectangle";
- no raw-8:7 special case.

Every picture is scaled the same way, which is what the request specifies. A Dolphin picture
letterboxed inside its 720 × 720 SurfaceView is therefore cropped the same as any other
720 × 720 frame.

Worked example (from the request): a 240p game (320 × 240) is shown at 720 × 540 by the
emulator, so it is scaled 2.25× on both axes. With 8:7 Cropped the native-to-display factor
is 2.25 × 10/9 = **2.5** horizontally and 2.25 × 4/3 = **3** vertically. The active area is
800 × 720, centred in 800 × 960, with 40 px cropped from each side horizontally and 120 px
vertically.

## 4. Model of the input

Everything is done per axis, in the **buffer's texel coordinates** (texel `j` covers
`[j, j+1)` and its centre is `j + ½`). Analysing the buffer rather than the display picture
means that when SurfaceFlinger itself rescales a SurfaceView buffer (for example 1280 × 960
shown at 720 × 540), the grid is found in the buffer, where the emulator made it. The
reconstruction then reads the buffer directly, which also skips SurfaceFlinger's own extra
blur.

### 4.1 What the buffer holds

"The buffer" is the game layer's current graphics buffer: the one image the emulator queued
for this frame through EGL (`eglSwapBuffers`), Vulkan (`vkQueuePresentKHR`) or, rarely, the
CPU (`ANativeWindow_lock`). The emulator renders the game at native resolution into its own
private texture, then a final present pass clears the buffer, sets a viewport, draws the
native texture into it with its scaling filter, optionally draws its own menu or overlay,
and queues the buffer. SurfaceFlinger then places the layer on the display (source crop →
display frame).

For a 4:3 picture shown at 720 × 540 in the middle of the 720 × 720 panel, the emulator can
set things up in four ways:

| Setup | Buffer | Contents | Black bars come from | Who scaled the native frame | Grid used |
|---|---|---|---|---|---|
| A. Full-screen surface, emulator letterboxes (RetroArch's window, a full-screen SurfaceView such as Dolphin's) | 720 × 720 | Rows 0–89 bar, 90–629 game, 630–719 bar | Inside the buffer (the emulator's clear colour) | The emulator | Detected inside the buffer (span `a = 90`, `L = 540`) |
| B. SurfaceView sized to the picture | 720 × 540 | All game | Outside the layer (the window behind it) | The emulator | Detected; the span is the whole buffer |
| C. Small fixed-size buffer (`setFixedSize`, `ANativeWindow_setBuffersGeometry`) | 320 × 240 | The native pixels | Outside the layer | SurfaceFlinger, when it enlarges the layer | The buffer's texels (`s = 1`), unless a coarser grid is detected inside |
| D. Buffer larger than its place on screen | for example 1440 × 1080 | The game, scaled by the emulator | Either | The emulator, then SurfaceFlinger shrinks it | Detected in the large buffer, where the grid is sharpest |

The setup each emulator uses on Thimsy isn't known from this repo. It is surveyed on the
device (§12.4).

### 4.2 The texel grid of an enlarged layer

On each axis the layer's own enlargement `e` is the ratio of its display-frame size to its
source-crop size, before the crop projection. It comes from the layer geometry RenderEngine
already has (`layerToTexel` and the layer bounds), so no detection is involved.

If `e ≥ 1.05` on an axis, SurfaceFlinger is the scaler on that axis and the buffer's texels
are an exact grid: `n` = the source-crop length, `s = 1`, origin = the crop edge, type
plateau. That axis then has a **texel baseline** (§6.4):

- It applies from the first frame, with no confirmation, because it is a fact of the layer
  geometry, not an estimate.
- A coarser grid detected inside the buffer takes precedence through the normal lock rules.
  An example is 320 × 240 drawn 2× into a 640 × 480 buffer that SurfaceFlinger then
  stretches.
- When a detected lock drops, the axis falls back to the texel baseline, not to bilinear.
- This is what today's `ThimsySurfaceScaler` already does for small buffers, so setup C
  doesn't regress.

Setups A, B and D have `e ≤ 1`, so they have no baseline: an axis without a detected lock
there uses plain bilinear.

### 4.3 The grid model

The emulator is assumed to have drawn `n` native pixels across an **active span** `[a, a+L)`
of the buffer: a viewport with integer edges, possibly with black bars around it. The period
is `s = L/n` texels per native pixel. Native pixel `k` covers `[a + k·s, a + (k+1)·s)` and its
centre is `c_k = a + (k + ½)·s`.

How the emulator scaled shows up in different "events" along the axis:

| Emulator scaling | What the buffer looks like along the axis | Where the events are |
|---|---|---|
| Bilinear | Piecewise linear between the native centres, which are its knots | Second difference `D_j = V_{j−1} − 2V_j + V_{j+1}` is non-zero only at the knots `c_k` |
| Nearest / sharp bilinear ("plateau" type) | Flat plateaus with a step or a one-pixel ramp at each native boundary | First difference `G_j = V_{j+1} − V_j` is concentrated at the boundaries `a + k·s` |

Two exact facts make the design simple:

- **Knot positions can be measured to sub-texel precision.** If a knot lies between texel
  centres `j` and `j+1`, at fraction `τ`, the second differences are `Δ(1−τ)` at `j` and `Δτ`
  at `j+1`. Their centroid is exactly the knot.
- **The native centres are the same for all three scaling methods.** For bilinear the centre
  is the knot. For nearest and sharp bilinear (when `s ≥ 2`) the centre sits in the middle of
  the plateau. So once the grid is known, a native pixel's value is read at `c_k` in every
  case. Only the read itself differs (§7).

Values are analysed in the buffer's encoded values (sRGB-encoded, as emulators interpolate),
with no linearisation, using the sum of `|·|` over R, G and B so that edges that change only
in colour still count.

## 5. Per-frame pipeline

```
 game layer buffer (new frame?) ──► Pass A: profiles (GPU, tiny)
                                       │  async readback, about 23 KB
                                       ▼
                               Estimator worker (CPU)
                               per-axis grid + temporal tracker
                                       │  latest stable grid (1–2 refreshes of latency)
                                       ▼
 buffer ──► Pass B: reconstruct native image (GPU, n_x × n_y pixels)
                                       ▼
            Pass C: the layer draw. Projection + sharp bilinear (locked axis)
                    or plain bilinear (unlocked axis): one hardware fetch per pixel
```

- If the layer has no new buffer since the last frame (same frame number), Passes A and B
  are skipped and their results reused. Only Pass C runs, as part of the normal layer draw.
- A new buffer whose content repeats the previous one (a 30 or 20 fps game presented at
  60 Hz) still runs Passes A and B, because the repeat is only known after readback. The
  estimator treats it as a duplicate (§6.3 step 0).
- If no axis has a detected lock, Pass B is skipped and Pass C samples the buffer directly:
  with plain bilinear, or with sharp bilinear on the texels on an axis with a texel baseline
  (§4.2).
- The result is keyed by layer, not by display. A mirroring monitor that draws the same game
  layer reuses that frame's Pass A/B results and runs only its own Pass C.

## 6. Grid detection

### 6.1 Pass A: profiles (GPU)

One SkSL runtime effect draws into an F16 surface of `max(W, H) × 4` pixels. Rows 0 and 1 hold
the column profile (for the horizontal axis), rows 2 and 3 the row profile (for the vertical
axis).
The fragment for column `j` loops over `R = 96` sample lines spread evenly across the buffer
(a constant loop bound, which SkSL allows). On each line it reads texels `j−1`, `j`, `j+1`
with nearest sampling at texel centres and accumulates:

- `E_j`: the sum of `max(0, |D_j| − 2.5/255)`, the second-difference energy, with a dead zone
  so 8-bit rounding noise isn't counted;
- `F_j`: the sum of `max(0, |G_j| − 1.5/255)`, the first-difference energy at the boundary
  `j + 1`;
- `R_j`, `G_j`, `B_j`: the largest red, green and blue seen on the sample lines, and `W_j`, the
  spread: the largest of the three channels' max − min. They are used to find bars. The
  maximum is used rather than the mean, so a column that is dark except for a little content
  still counts as active. They are per channel, not a brightness, so red beside blue of the
  same brightness isn't uniform.

The first row of each pair holds `(E, F, W, 1)` and the second `(R, G, B, 1)`. Alpha is
always 1, so nothing is clamped by premultiplication. The two energy sums are accumulated in float
and written divided by `R`. The SkSL is generated from `ThimsyPixelGrid`'s `Tuning`, so `R` and
the dead zones are the ones the estimator was tuned with. The fragment for row `i` does
the same along the vertical axis, over 96 sample columns.

Cost: about 2 axes × 720 indices × 96 lines × (3 + 1) fetches ≈ 0.55 M texel fetches per
frame for a 720 × 720 buffer (the second row reads only the centre texel).

### 6.2 Readback

`SkSurface::asyncRescaleAndReadPixels` (supported by Ganesh on both GL and Vulkan) copies the
profile surface into a pooled CPU buffer when the GPU is done. RenderEngine submits every
frame, so the callback arrives within 1–2 frames. The callback hands the buffer, tagged with
its frame number, to the estimator's queue. If the queue already holds an unprocessed frame,
the older one is dropped. Nothing ever waits on the GPU. Skia falls back to a synchronous
`readPixels` when it can't make a GPU transfer buffer, calling back before the readback call
returns: a callback that arrives that way, with a result or a failure, stops grid detection
until SurfaceFlinger restarts (the texel baseline stays), so at most one frame waits. The queue stays one frame deep at
every game frame rate: if the worker falls behind, the dropped frame holds nothing the next
one doesn't also show.

### 6.3 Per-axis estimator (CPU worker)

The estimator is plain C++ with no Android or Skia dependency (`ThimsyPixelGrid`), so it
builds and runs on the host. For one axis and one frame:

0. **Duplicate check.** The axis's profiles are compared with the previous analysed frame's.
   If the in-span mean of `|ΔE| + |ΔF|` is below 2% of the mean energy, and `R`, `G`, `B` and
   `W` are unchanged within 1/255, the frame is a **duplicate** on this axis. Per-axis matters: a
   slow vertical scroll changes the row profile but not the column profile. A tolerance
   rather than exact equality means a fading notification or an on-screen frame counter
   doesn't make every repeated frame look new. A duplicate is still scored (steps 1–8), but
   the tracker counts it only under the decisive-frame rule (§6.4).
1. **Active span.**
   - An index is a **bar** if it is black (`R`, `G` and `B` ≤ 1/255), or uniform (`W ≤ 2/255`)
     with the same colour (each channel within 2/255) as the buffer's outermost index on that
     side, which covers a solid
     coloured bar that runs in from the edge. Every other index is content.
   - The **measured span** `[a, b)` runs from the first to the last content index.
   - Emulator viewports are centred, so dark game content at one edge makes the bar look
     wider on that side only. The **mirrored span** is the measured span widened to be
     symmetric about the buffer centre, using the narrower bar:
     `[min(a, W − b), W − min(a, W − b))`.
   - During acquisition, when the two spans differ, both are scanned (steps 3–7). The lock
     keeps the one whose grid fits. An off-centre viewport (DS screens side by side, a custom
     RetroArch viewport) fails the mirrored scan and uses the measured span.
   - The tracker keeps the union of spans since the last reset (§6.4), so content that is
     dark or sparse at an edge on one frame is covered once it lights up on another.
   - If there are no content indices, the result is "no evidence".
2. **Evidence check.** If the in-span `ΣE + ΣF` is below a floor (per span length), or fewer
   than 8 events stand above the noise, the frame gives **no evidence** for this axis: flat
   colour, a red screen, a fade to black. No evidence never changes the current state.
3. **Candidates.** Every integer `n` with `s = L/n` in `[s_min, s_max] = [1.5, 8]`, which is
   n = 90…480 for L = 720.
4. **Phase-coherent comb.** For each candidate, two complex sums are computed. Each is
   normalised by the attenuation its event shape has at that frequency (`sinc(x) = sin(πx)/(πx)`):
   - Bilinear hypothesis: `Z_E = Σ E_j · exp(−2πi (j + ½ − a)/s)`, with
     `ρ_E = |Z_E| / (ΣE · sinc²(1/s))`. The expected phase is ½ cycle (knots at the centres).
   - Plateau hypothesis: `Z_F = Σ F_j · exp(−2πi (j + 1 − a)/s)`, with
     `ρ_F = |Z_F| / (ΣF · sinc(1/s))`. The expected phase is 0 (steps at the boundaries).

   Events that all sit on the grid give `ρ ≈ 1`. Events off the grid cancel out. The sums run
   only over indices with non-zero energy and use a rotation recurrence (no trigonometry in
   the loop). That is about 0.3 M complex multiply-adds per axis for a full scan.
5. **Choose the coarsest grid that explains the events.** Every refinement of the true grid
   (`s/2`, `s/3`, …) is coherent too, so the candidate kept is the **largest `s`** with
   `ρ ≥ θ_acq` and a phase error of at most 0.12 cycle. This is the frame's *apparent*
   resolution. On a blocky frame it is a multiple of the true period, which is still right
   for scaling. §6.4 turns apparent resolutions into a stable native grid.
6. **Scaling type.** The hypothesis that wins (`ρ_E` with phase ½, or `ρ_F` with phase 0)
   gives the type, *bilinear* or *plateau*, which selects the reconstruction read in §7.
   Bilinear sources give a weak, unconcentrated `F`. Plateau sources give `E` twin peaks at
   the boundaries, so their `E` phase is wrong for the bilinear hypothesis. The two don't get
   confused.
7. **Windowed phase regression.** The span is split into 4 windows and the phase of the
   winning sum is measured in each. A line is fitted through phase against position:
   - the slope corrects `s`, which absorbs a span that is off by about one texel or a
     viewport with fractional edges;
   - the intercept gives the grid origin.

   The candidate is rejected if the fit's RMS residual is above 0.06 cycle. That rejects a
   periodic texture in one part of the screen that isn't a grid across the whole span. The
   origin comes from this measurement, not from the span edge, so an emulator with a
   half-pixel offset still locks. If the origin disagrees with the span edge, the candidate
   is *doubtful* and needs one extra confirmation frame before it locks (§6.4).
8. **Reject grids that are too fine to rebuild.** The finer grids `s/2` and `s/3` are also
   scored, even below `s_min`. If one of them explains clearly more energy than `s` does, the
   picture has detail finer than this grid. Examples: SNES hi-res lines mixed with 256-wide
   lines, or a 640-wide PS1 screen. The frame then reports **unstable** for this axis, so the
   shader never locks to a grid coarser than the content.
9. **Exact-model checks (aliases).** On an 8-bit buffer a grid `s` and its alias `s/(s−1)`
   can be equally coherent: the comb alone can't tell 2.81 sharp bilinear from 1.55 nearest.
   The spectrum is therefore scanned up to the mirrored frequency `1 − f` too, and a candidate
   with `s ≥ 2` is kept only if the exact scaling model fits the profile values, not just
   their timing:
   - bilinear: the energy between knots, after splitting each segment at the predicted knots
     (`splitExcess`), stays at most 0.001 of the total (with a 0.02 noise margin and an
     origin search over ±0.15 texel). True grids measure about 0.0000 on the stress corpus,
     aliases 0.0013 or more;
   - plateau: the steps fit a nearest edge pattern within 0.03 texel (`fitEdges`), or the
     sharp-bilinear step split leaves at most 0.010 excess and 0.10 deficit;
   - bilinear at exactly `s = 2`, where the knots sit at Nyquist and the comb is blind, uses
     the symmetry of texel pairs instead (`pairCoherence`). `s = 4/3` (a PSP picture on 640
     columns) alternates in the same way, so the 2 is refused when the pairs' halves differ, the
     knots beat every four texels, or both a little (`pairAlias`); the exact fit can then find
     4/3. Dark pictures, and detail of half the resolution, look the same at 2 and keep it.

   A grid below `s = 2` needs positive evidence of its own: a nearest edge fit within 0.03
   for plateau, or a failed split of its `s/(s−1)` partner for bilinear. A bilinear grid in
   `(2, 3]` whose origin is more than 0.35 cycle from both span edges is flagged `edgeFar`:
   the bob detector sees it, but it never locks. A nearest grid's origin is the midpoint of
   its feasible range, and grids snap to exactly `L/n` when both span edges agree.

Output for each axis and frame: one of *no evidence*, *unstable*, or a grid
`(n, s, origin, type, ρ, phase, fit RMS)`, plus the duplicate flag from step 0 and the
coherence `ρ_lock` of the currently locked grid, if there is one. Each grid result is also
classed as:

- **decisive:** `ρ ≥ 0.70`, origin within 0.12 cycle of the span edge, and fit RMS
  ≤ 0.03 cycle;
- **doubtful:** `0.60 ≤ ρ < 0.70`, or the origin disagrees with the span edge;
- **normal:** anything else that passed steps 5–8.

### 6.4 Temporal stabilisation (per axis)

Each axis is tracked on its own, so the horizontal axis can be locked while the vertical one
isn't. *Unlocked* means the texel baseline if the axis has one (§4.2), and plain bilinear
otherwise.

**All counts are in distinct frames.** A distinct frame is an analysed frame that isn't a
duplicate on that axis (§6.3 step 0) and gives evidence. No-evidence frames are skipped,
and duplicates are skipped except under the decisive-frame rule below. The rules then mean
the same at 60, 30 and 20 fps: a game frame that the emulator presents 2 or 3 times counts
once, for locking and for dropping. Hold times are in milliseconds, not frames.

```
UNLOCKED ──(same grid on 2 distinct frames; 3 if either is doubtful)──► LOCKED(n, s, origin, type)
LOCKED ──(locked grid bad on 2 of the last 3 distinct frames, no refinement)──► UNLOCKED,
         or straight to LOCKED(new grid) if the same frames already confirmed one
LOCKED ──(a finer grid n·m coherent on 2 distinct frames)──► LOCKED(n·m, …)   (no bilinear gap)
any ──(buffer size or transform change)──► reset, at once (no readback needed)
LOCKED ──(span moved or resized on 2 distinct frames: content > 1 texel outside the lock, or
         at least one native pixel of the lock empty at both ends)──► LOCKED(new grid) if the
         same frames confirmed one, else LOCKED(same grid, bounds on the new span) if it still
         fits the moved picture, else UNLOCKED
```

- **Locking.** Two consecutive distinct frames must report the same `n` and type, with
  origins within 0.12 cycle and `ρ ≥ θ_acq = 0.60`. If either frame is doubtful (§6.3), a
  third agreeing frame is needed. A third frame adds less than it seems: static screens give
  the same measurement every frame, so the real guard against a false lock is the
  single-frame tests of §6.3 (coherence, the 4-window phase fit, the finer-grid check, the
  origin against the span edge). A doubtful static image never gets its third distinct
  frame, so it stays unlocked, which is harmless.
- **Decisive-frame rule.** A duplicate counts as the confirming frame only when the frame it
  repeats is decisive (§6.3). So a static title screen with a clear grid locks once it has
  been seen in 2 buffers, a 30 or 20 fps game with clear evidence locks as fast as a 60 fps
  one, and a weak frame repeated is still a single measurement. The same rule applies to
  dropping: a duplicate counts as the second bad frame only when its frame is decisive
  against the lock (`ρ_lock < 0.20` and a different grid is decisive).
- **The candidate counter runs while locked.** Acquisition counting continues on every
  distinct frame, whether or not the axis is locked. When the locked grid drops and the same
  frames have already confirmed a different grid, the lock moves straight to it. A switch
  between two lockable modes (for example 256 → 320 wide on a Mega Drive) costs 2 distinct
  frames and shows no bilinear frames in between.
- **Holding uses the locked grid, not the frame's apparent grid.** Coherence is measured at
  the locked `n` every frame. Events on a subset of grid points (2 × 2 blocks, large flat
  areas) still give `ρ ≈ 1` at the locked period. So when the apparent scale factor changes
  from frame to frame because the game shows large blocks, the lock stays where it is.
- **Refining.** A locked coarse (apparent) grid loses coherence when finer detail appears. In
  that case the multiples `n·m` (m = 2…4) are tested first. If one is coherent with a
  matching phase on 2 distinct frames, the lock moves to it. A lock only moves to a finer
  grid this way. Coarsening happens only through a drop and a new lock.
- **Dropping and hysteresis.** Holding needs `ρ_lock ≥ θ_hold = 0.45` with a phase error of
  at most 0.15 cycle. A distinct frame that fails is *bad*. The axis unlocks when 2 of the
  last 3 distinct frames are bad. The rule is "2 of 3" rather than "2 in a row" so that
  alternating good and bad frames also drop the lock: bob deinterlacing that starts while
  the axis is locked shifts every other field by ½ cycle and would never give 2 bad frames
  in a row. A single bad frame (a flash, an explosion, a notification) never unlocks, so the
  picture doesn't flicker between soft and sharp. Hysteresis comes from the two thresholds
  (0.60 to lock, 0.45 to hold) and from needing 2 bad frames to drop.
- **Span changes.** A frame whose picture moved or resized is judged on its own span, not the
  union of the old one: the locked grid is measured there, and the candidate counter runs on
  it, so a switch costs 2 distinct frames with no bilinear frames in between. A repeat of such
  a frame is its second frame when the frame was decisive about the new grid, or the locked
  grid still fits it (moving the bounds is geometry, not an estimate).
- **Span history.** The span union resets to the current frame's span when the axis unlocks.
  It also resets when content appears outside the old union (the resolution grew). It then
  converges to the true viewport as dark edges light up. A lock records which span it was
  found on (measured or mirrored, §6.3 step 1).
- **Interlacing (bob) detector.** The tracker keeps the vertical phase of the last 8
  distinct frames. Bob deinterlacing shifts each field by half a field line, so the phase
  alternates by about ½ cycle from one field to the next. Consecutive fields therefore never
  agree, and no lock forms. If the alternation holds for 4 pairs, the vertical axis is
  forced unlocked and the state is reported as `bob`. The force is held for 1 second after
  the alternation stops, so it doesn't flicker on and off.

Time from a change of the game's resolution to the new grid being drawn sharp, including
1–2 refreshes of readback latency. Because of the direct switch, the time the old (wrong)
grid stays on screen after a change that keeps the buffer size is the same. A doubtful grid
adds one distinct frame.

| Game frame rate | Normal (2 distinct frames) | Decisive frame, emulator repeats frames at 60 Hz |
|---|---|---|
| 60 fps | 50–65 ms | n/a (no duplicates) |
| 30 fps | 85–100 ms | 50–65 ms |
| 20 fps | 115–135 ms | 50–65 ms |

An emulator that presents a 30 fps game at 30 Hz sends no duplicates, so it gets the normal
column. Repeated frame numbers already skip Pass A (§5).

Initial thresholds (`θ_acq`, `θ_hold`, the decisive and doubtful limits, the duplicate
tolerance, dead zones, `R`, `s_min`, `s_max`, the bob hold time) are tuning constants in one
header. They are set with the offline harness (§11) before device testing.

## 7. Pass B: native reconstruction (GPU)

When at least one axis has a detected lock, a runtime effect draws an offscreen surface of
`N_x × N_y` pixels. `N` is `n` on a locked axis and `L` (the span copied 1:1) on an unlocked
one or one using its texel baseline. The surface is cached and reallocated only when its size changes. It uses the source
image's colour type and colour space, so no colour conversion happens. Each output pixel
`(k, l)` reconstructs the native value at `(c_k, c_l)`. The reconstruction is separable, with
up to 2 taps per axis, so at most 4 nearest-sampled texel fetches per pixel:

- **Plateau type:** the texel whose centre is nearest to `c_k` (1 tap). This is exact for
  nearest and sharp bilinear.
- **Bilinear type:** exact linear extrapolation along the knot's segment. Let `d = c_k − ½`
  (in texel-index units), `j0 = floor(d)` and `j1 = j0 + 1`.
  - From the right: `N = V[j1] + (V[j1] − V[j1+1])·(j1 − d)`.
  - From the left: `N = V[j0] + (V[j0] − V[j0−1])·(d − j0)`.

  The side with the shorter extrapolation distance is used, which gives the least noise gain.
  Each side is used only if both its taps lie on that segment and inside the span. That
  always holds for one side when `s ≥ 2`, and usually when 1.5 ≤ s < 2. If `d` is within 0.02
  of a texel centre, that texel is read alone. If no side qualifies, the nearest texel is used
  (approximate). The result is clamped to [0, 1].
- **Unlocked axis, or an axis on its texel baseline:** a single tap at texel `a + k`
  (identity).

Example: 320 × 240 rebuilt from a 720 × 720 RetroArch window is 76,800 pixels × ≤ 4 fetches
≈ 0.3 M fetches.

## 8. Pass C: projection and sharp bilinear (the layer draw)

This replaces today's `ThimsySurfaceScaler` shader in the existing call site in
`SkiaRenderEngine::drawLayersInternal`. It still draws `dstRect` on top of black, so the
destination and black handling are unchanged. Per display pixel `p`:

1. `t = displayToTexel(p)`: the projection (§3) composed with the layer's existing
   `layerToTexel`, per axis. A 90° buffer transform swaps the axes. A transform that isn't
   axis-aligned disables the filter, and the layer is drawn normally.
2. If `t` is outside the span on either axis, the buffer is sampled directly with bilinear.
   If the span was misdetected, nothing is cut off.
3. Otherwise, per axis:
   - **Locked:** `u = (t − origin)/s`. `K` is the number of display pixels per native pixel
     (`s / |∂t/∂p|`, which is 2.5 and 3 in the example). Then `c = u − ½`, `i = floor(c)`,
     `f' = clamp((c − i − ½)·K + ½, 0, 1)` and `u' = i + ½ + f'`. This is sharp bilinear: each
     native pixel is held flat, blended with its neighbour only across the one display pixel
     on their shared edge.
   - **Texel baseline (§4.2):** the same formula with `s = 1` and origin = the crop edge, so
     `K = 1/|∂t/∂p|` (2.5 for a 320-wide buffer on the panel with 8:7 Cropped). This is
     today's sharp bilinear for small buffers.
   - **Unlocked:** `u' = t − a` (plain bilinear at buffer resolution, as the request asks
     for when the grid is uncertain).
4. One hardware-bilinear fetch from the Pass B image at `u'`, with the coordinate clamped to
   the texel centres at its edges.

If no axis has a detected lock, Pass B is skipped and the shader samples the buffer itself
(one fetch): plain bilinear on an unlocked axis, the texel-baseline formula on an axis that
has one. A lock change switches the kernel on the next frame. If testing shows
visible popping, an optional 8-frame cross-fade can be added: it blends the direct-bilinear
and reconstructed fetches, costing 2 fetches only while the fade runs. It is listed as a
follow-up, not part of the first version.

## 9. Special cases

| Case | Behaviour |
|---|---|
| Output resolution changes while the game runs (240p → 480i menus, PS1 mode switches) | The old grid fails on 2 of the last 3 distinct frames. If the same frames confirmed a new grid, the lock moves straight to it; otherwise the axis unlocks and relocks after 2 agreeing distinct frames. About 50–65 ms at 60 fps (timings by frame rate in §6.4). A buffer resize resets the axis at once. |
| Games at 30 or 20 fps presented at 60 Hz (each image repeated 2 or 3 times) | Repeats are duplicates (§6.3 step 0) and count only under the decisive-frame rule. One flash or explosion frame shown 3 times doesn't unlock, and a weak frame repeated doesn't lock. |
| Static screens (title, pause, a menu that doesn't move) | A decisive grid locks after 2 buffers. A doubtful one stays unlocked, which is harmless. |
| A single odd frame (flash, explosion, notification) | One bad distinct frame never unlocks (2 of 3 are needed). |
| Interlaced, **bob** | Consecutive fields disagree by ½ cycle, so no lock forms. A lock held when bob starts drops under the 2-of-3 rule. The bob detector then forces vertical unlocked for 1 s after the alternation stops. Horizontal stays locked. |
| Interlaced, **blend** | Two half-offset fields are averaged, giving events at period `s/2` (for example 540/480 = 1.125 < `s_min`). Vertical is unstable, so bilinear. If `s/2 ≥ 1.5` on a large display, it is a real 480-line grid and locks only if coherent. |
| Interlaced, **weave** | Full-height frame. The grid period is 1.125: found by the exact fit of the raw lines (§16) when the frame has sharp rows. Combing is reproduced as it is. |
| Downsampled (1280 × 960 shown at 720 × 720) | `s < 1` gives no candidate, so bilinear on both axes. |
| Small native buffer enlarged by SurfaceFlinger (§4.1 setup C, for example 320 × 240 shown at 720 × 540) | The texel baseline (§4.2) gives sharp bilinear on the texels from the first frame. A coarser grid detected inside the buffer takes over while it is locked. |
| SurfaceView sized to the picture (§4.1 setup B) | The span is the whole buffer. Detection works as for setup A. |
| Dark game content at one edge of the viewport | The mirrored span (§6.3 step 1) restores the centred viewport. The span union covers the rest once the edge lights up. |
| Solid non-black bars (a grey or coloured clear colour) | Uniform indices that match the buffer edge count as bars (§6.3 step 1). |
| Off-centre viewport (DS screens side by side, a custom RetroArch viewport) | The mirrored span fails to lock, and the measured span is used. |
| Higher internal resolution (PS1 at 2×, then fitted to 720 × 540) | No grid with `s ≥ 1.1`, so bilinear. The content really is high resolution. |
| Large flat blocks, or a solid-colour frame | No evidence, so the current lock is held. Blocky frames keep the finer locked grid (§6.4). |
| 1.1 ≤ s < 1.5 (640 → 720, 512 → 720, 480 lines → 540) | Locked only through the exact fit of the raw lines (§16): the grid frequency is above Nyquist, so the comb finds it through its mirror and can't confirm it. Smooth content (3D with nothing sharp) fits any fine grid and stays bilinear. Under 1.1, bilinear. |
| Mixed resolutions in one frame (SNES hi-res lines) | The finer-grid rejection (§6.3 step 8) marks the axis unstable instead of locking it coarse. |
| RetroArch's menu, notifications, bezel overlays in the same window | Off-grid events lower coherence. A full-screen menu unlocks the axes (bilinear, as today). Small notifications may be rebuilt through the grid for their duration. Bezel art that fills the bars makes the whole window the span and usually prevents a lock. |
| Emulator with a half-pixel offset or a fractional viewport | The origin comes from the measured phase (§6.3 step 7), not the span edge. |
| Dithered games that relied on CRT blur | They come out sharp, as with any sharp-pixel scaler. This is by design. |
| Protected or secure buffers, excluded packages | As today: not marked, so drawn normally. |

## 10. Performance budget (720 × 720 panel, Mali-G57)

| Work | Per new frame |
|---|---|
| Pass A | about 0.55 M nearest fetches, written to 2,880 tiny fragments |
| Readback | `max(W, H) × 4` F16 pixels, about 23 KB for 720 × 720, asynchronous, no CPU wait |
| Pass B | ≤ 0.3 M fetches for 320 × 240 (scales with native size, never above the buffer) |
| Pass C | 518 K pixels, 1 fetch each: the same as today's layer draw |
| CPU, while locked | 1 coherence test + 4 refinement tests per axis, tens of µs |
| CPU, while acquiring | a full candidate scan, about 0.3 M complex multiply-adds per axis, about 1 ms on a little core, on a worker thread. About 2 ms when the measured and mirrored spans differ and both are scanned. |
| CPU, duplicate check | one pass over the profiles, a few µs per axis |

Total extra GPU work is about 0.85 M fetches per frame, on top of today's draw. That is
roughly the cost of one and a half extra full-screen passes, but it goes to tiny render
targets, and it is skipped entirely on frames where the game layer hasn't changed. No step
blocks the RenderEngine thread or forces a GPU sync. Nothing changes in which layers are
client composited.

## 11. Code changes

All renderer and compositor changes go into `patches/thimsy/0001-thimsy.patch`. The patch is
edited in the AOSP tree (`scripts/aosp/system.sh` / `sync_patch.py`) and regenerated from
it. That tree (`~/gammaos-src`) is not on this devserver, so the patch was edited in a scratch
checkout of the base files (`~/thimsy-work/gos`) and its sections regenerated from it.

`frameworks/native/libs/renderengine/`:

| File | Change |
|---|---|
| `include/renderengine/ThimsySurfaceFilter.h` | Replace `GammaProjection` / `gammaCropProjection` with `gammaCropScale(crop, displayW, displayH) → {Sx, Sy}` (§3). `ThimsySurfaceFilter` gains `int32_t layerId` (the snapshot sequence) and `uint64_t frameNumber`. Equality stays `crop` + `layerId`, so composition caching behaves as today; new buffers already invalidate it. |
| `skia/filters/ThimsyPixelGrid.h/.cpp` (new) | Pure C++: profile input struct, per-axis estimator (§6.3), temporal tracker (§6.4), tuning constants. No Skia or Android includes. |
| `skia/filters/ThimsySurfaceScaler.h/.cpp` | Rewritten: per-layer state (evicted after 2 s unseen, at most 3 readbacks in flight; the worker runs at `SCHED_OTHER`, normal priority), SkSL effects for Passes A, B and C, cached offscreen surfaces, async readback, estimator worker thread, the per-axis layer enlargement `e` and texel baseline (§4.2) computed from `layerToTexel` and the layer bounds, `make()` returning the same `{shader, dstRect}`. `makeSharp` (the monitor mirror copy) is unchanged. |
| `skia/SkiaRenderEngine.cpp` | A pre-pass before the frame's canvas is cleared calls `beginFrame` and then `prepare` (Passes A and B) for each marked layer, so their offscreen passes don't split the frame's render pass. The existing call site calls `make` (Pass C) with the layer's `layerToTexel`, `positionTransform`, bounds and the display clip. Small helpers (`bufferAlphaType`, `bufferTexMatrix`, `isOpaqueWorkaround`) keep the pre-pass and the layer draw reading the buffer the same way. |
| `Android.bp` | Add `ThimsyPixelGrid.cpp`, plus a host-supported gtest for it. |
| `skia/filters/README.md` | Rewrite the 4:3 Cropped and 8:7 Cropped sections: fixed projection, grid detection, the new properties. |

`frameworks/native/services/surfaceflinger/SurfaceFlinger.cpp`: in
`gammaSelectSurfaceFilterLayer`, drop the `gammaCropProjection` gate, so a picked game layer
is always marked when the layer and display aren't empty. Fill in `layerId` and
`frameNumber`. Layer picking, exclusions and the window-game property stay as they are.

New properties (read when they change, not every frame):

| Property | Values | Purpose |
|---|---|---|
| `persist.gammaos.shader.crop.reconstruct` | `auto` (default) / `off` | `off` = plain bilinear on both axes, a small buffer's texel baseline included, for A/B comparisons |
| `persist.gammaos.shader.crop.debug` | bool | Log every lock change. Also publishes `sys.gammaos.shader.crop.state`, for example `x=320/2.250/bilinear y=unlocked(bob)` or `x=texel y=texel`, or `x=off y=off` while the layer is drawn without the filter's sharpening (reconstruction off, a transform that isn't axis-aligned), written only on a change. |

This repo:

| Path | Change |
|---|---|
| `mods/retroarch-shaders/rg_cube_{4_3,8_7}_cropped.slang` | Header comments only: the RetroArch versions of the new geometry, which sample the core's native frame directly. The maths is unchanged. |
| `README.md` (4:3 Cropped / 8:7 Cropped bullets) | Describe the fixed projection, grid reconstruction and the bilinear fallback, and drop the "4:3 picture" detection text. |
| `tests/unit/test_surfaceflinger_yuv420.py` | Add a `CROP_GRID_BLOBS` entry for the new `SurfaceFlinger.cpp` blob, as earlier builds did. |
| `tests/unit/test_thimsy_pixel_grid.py` (new) | Extracts `ThimsyPixelGrid.*` and its gtest from the patch and builds them with `g++ -Wall -Werror -Wunused` against `tests/fixtures/nano_gtest`, as `test_gammapad.py` does (§12). Builds `gammaCropScale` and the filter's equality (`tests/fixtures/pixel_grid/crop_scale_test.cpp`). Checks the wiring in the patch's sections. With `THIMSY_SKIA_PYTHON`, runs the SkSL on Skia's CPU backend against the C++ reference (`verify_sksl.py`, `dump_reference.cpp`). |

## 12. Testing

1. **Synthetic frame generator** (host, inside the gtest). Native images: random pixel art,
   text, gradients, 2 × 2-block art, solid colours. They are scaled with bilinear, sharp
   bilinear and nearest at s ∈ {1.5, 2, 2.25, 2.8125, 3, 4, 4.5}, with independent axes
   (256 × 224 → 720 × 540 gives s = 2.8125 and 2.411). They are placed in 720 × 720 with bars
   and rounded to 8 bits. The generator also produces:
   - bob, blend and weave sequences;
   - 1280 × 960 → 720 × 720 downsampling;
   - 640 → 720;
   - half-pixel-offset viewports;
   - mid-sequence resolution switches;
   - frames with an overlaid 720p menu;
   - photos and noise, which must never lock;
   - 30 and 20 fps sequences (each image repeated 2 or 3 times, with and without a small
     changing overlay), and static screens;
   - a single flash or explosion frame inside locked gameplay, repeated 1–3 times;
   - small native buffers to be enlarged by the layer (setup C), and coarser grids inside
     them;
   - dark game content at one viewport edge, solid non-black bars, and off-centre
     viewports.
2. **Assertions.**
   - The correct `n`, origin (± 0.1 texel) and type within 2 distinct frames (3 when
     doubtful), at 60, 30 and 20 fps.
   - No lock on content without a grid (false-lock rate 0 across the generated corpus).
   - On a switch between two lockable grids, the new lock within 2 distinct frames with no
     unlocked frame in between; on a switch to an unlockable mode, an unlock within 3
     distinct frames.
   - A single bad game frame never unlocks, however many times it is repeated, unless it is
     decisive against the lock.
   - Duplicates of a weak frame never complete a lock. A static decisive screen locks.
   - Bob never locks vertically, drops an existing vertical lock, and is reported as `bob`.
   - Setup C axes use the texel baseline from the first frame and return to it when a
     detected lock drops.
   - The mirrored span is chosen for centred viewports with a dark edge, and the measured
     span for off-centre ones.
   - Blocky frames keep the finer lock.
   - Reconstructed native pixels within 2/255 of the ground truth for bilinear and plateau
     sources with s ≥ 2.
3. **CPU budget check.** The estimator's acquisition scan time is reported by the test, to
   compare against §10 on the device's little core.
4. **On the device** (RG Cube, test build).
   - Survey: for each emulator Thimsy ships, `adb shell dumpsys SurfaceFlinger` during a game
     records the game layer's buffer size, source crop and display frame, which shows
     whether it uses setup A, B, C or D (§4.1).
   - Shaders: `screencap` of RetroArch (smooth on and off), a SurfaceView emulator, a 480i
     game, a downsampled 3D game. Each is compared against the expected output computed
     offline from the same capture of the unfiltered layer.
   - `sys.gammaos.shader.crop.state` is watched while switching resolutions, in a 60 fps
     game and in a 30 fps one.
   - SurfaceFlinger frame time is checked with Perfetto (RenderEngine `drawLayers` with the
     filter on and off). The goal is no missed vsync at 60 Hz.
5. **Existing suite.** `tests/run.sh quick` must pass, including `test_data_lint` (RetroArch
   shader files) and the pinned SurfaceFlinger blobs.
6. **Done on the host (2026-12-04).**
   - 59 gtests pass (`thimsy_pixel_grid_test`), also under clang `-Wall -Werror -Wunused
     -Wunreachable-code -Wthread-safety`.
   - Stress sweep across scales, scaling types, art and offsets: 1175 correct, 1 miss
     (unlocked), 0 wrong grids, 0 false grids.
   - SkSL parity on Skia's CPU backend (skia-python 144): Pass A within F16 precision, Pass B
     within 2e-5, Pass C within 8e-5 of the C++ reference.
   - `ThimsySurfaceScaler.cpp` is syntax-checked with g++ and clang against the Android 14
     Skia headers (with stand-ins for the Android headers it includes).
   - The patch's 45 renderengine and SurfaceFlinger files apply to the pristine base and match
     the edited tree byte for byte.

## 13. Risks and open points

- **1.1 ≤ s < 1.5 is found through the exact fit (§16)**, tuned on three Cube captures (PS2
  through ARMSX2 at native resolution, PS1 480i through SwanStation, the same at 2x) and synthetic
  frames. The margin on soft rows is thin (a PS2 frame's true 448 rows score 12 on the spacing
  test, the fine grids its soft rows also fit 10): a frame between them stays unlocked.
- **The thresholds need tuning on real captures.** The synthetic tests catch logic errors.
  Real emulators add their own colour processing, overlays and frame pacing.
- **Async readback on this Skia/GPU driver.** If `asyncRescaleAndReadPixels` is slow or not
  supported on one backend, the fallback is a non-blocking GL PBO / Vulkan buffer copy
  polled by fence on the next frame. The design already tolerates 1–3 refreshes of latency.
- **RetroArch bezel overlays** usually prevent a lock (bilinear). Accepted for now.
- **The mirrored span assumes centred viewports.** An off-centre viewport falls back to the
  measured span. The cost is a second scan during acquisition, never a wrong lock, because
  the mirrored span is only kept when its grid fits.
- **The duplicate tolerance needs tuning.** Too tight, and overlays that change slowly make
  repeats count as new frames (locking and dropping get faster than intended). Too loose,
  and very slow scrolling counts as a repeat (locking slows to the next real change).
- **2-frame locking leans on the single-frame tests.** If real captures show false locks
  that a third frame would have caught, the fix is to tighten the decisive and doubtful
  limits, not to add frames for every game.
- **Building and testing the patch needs the AOSP tree and a Cube**, neither of which is on
  this devserver.

## 14. Implementation order

1. `ThimsyPixelGrid` plus the synthetic generator and host tests, with thresholds tuned
   until §12.2 passes.
2. The `gammaCropScale` geometry, and Pass C with plain bilinear plus the texel baseline
   (§4.2). This ships the new projection with the grid detection off, for a first device
   check of the geometry, without regressing small buffers. The setup survey (§12.4) runs
   at this step.
3. Pass A and async readback, with the estimator in log-only mode
   (`sys.gammaos.shader.crop.state`), checked on the device across emulators.
4. Pass B and the locked-axis sharp bilinear in Pass C.
5. SurfaceFlinger marking changes, pinned blobs, README and filter README, RetroArch comments.
6. Perfetto budget check, then optionally the cross-fade.

## 15. Changes after the first device tests (2026-12-06)

**Owner decision (2026-12-06).** "Turn off grid reconstruction by default (only necessary for
shaders that require it)" and "allow users to implement their own global shaders" on the same grid
reconstruction, without recompiling anything. This reverses OA-75 Q3 of the Linux fork's
`docs/linux/DECISIONS.md` ("shaders can only see the finished frame", no pixel-grid detection for
global shaders) for Android. Linux, which only has the design (`slang-global-shaders.md`), needs the
same decision recorded and its design changed to match (OA-72).

What changed, in `patches/thimsy/0001-thimsy.patch`:

- **Reconstruction is off by default** for 4:3 and 8:7 Cropped
  (`persist.gammaos.shader.crop.reconstruct`: `off` by default, `on`; `auto` reads as on). Off, no
  Pass A, readback or worker runs: plain bilinear. Nano's Global Shaders has a Sharpen Pixels row
  for the two shaders.
- **Custom presets on the game's native pixels.** A custom preset's target (OA-74's order: Nano's
  Apply To in `persist.gammaos.shader.custom.target`, the preset's `thimsy_target` key, a
  `#pragma thimsy_target`, else `surface`) picks the composition post-process or the game layer.
  On the game layer the grid is always found; Pass B rebuilds every axis (native pixels where
  locked, texels elsewhere), turned upright, and the type's chain runs on it (`applyNative`) into
  a surface the picture's display size, which Pass C draws in the picture's place
  (`ThimsyPixelGrid` `planNative`, `ThimsySurfaceScaler` `runCustom`, filter README). Shape
  (`persist.gammaos.shader.custom.crop`) adds the 4:3 or 8:7 crop. Nano shows Resolution Scale
  and Scanline Density only for Whole Screen, from `sys.gammaos.shader.custom.target_now`. The
  menu's choice is one property cleared when a preset is chosen, not OA-74's per-preset override
  file.
- **Steps a little wider than one texel** (Sonic 2 on Genesis Plus GX, rows ramping over 1.08 to
  1.12 texels) pass the steps check: it also tries ramps up to 0.08 texel wider each side, and
  accepts a widened one only with a deficit of 0.02 at most.
- **Review fixes**: the bob detector's history is trimmed on both axes (it grew for the whole
  session on the horizontal one); a buffer turned a quarter has its bob detector on texel x; a
  layer's state is forgotten only after 2 s and 120 compositions without it (a game paused behind
  a still menu kept losing its locks); GPU objects are made again on another context (a protected
  composition); the debug state is read and published under one lock.
- **Vulkan chain**: a chain is made for the exact source and output of a game's native pixels and
  made again, without compiling its passes again, when either changes; the old chain is destroyed
  before the new one is made, as it shared the preset's LUT textures (they were destroyed under the
  new chain on a preset reload). **GL chain**: its targets are reallocated on a size change,
  without compiling its programs again.

**Known, not changed**: a slightly soft bilinear picture (knots spread over 3 or 4 texels) locks
the alias of its grid, `s / (s - 1)` (224 rows found as 317). The ramp-width search can't be
applied to knots; a prior for common native sizes would be needed.

**Not yet done**: an AOSP build and a test on the Cube. Nothing was compiled for Android; the
host tests (`ThimsyPixelGrid_test.cpp`, `tests/fixtures/pixel_grid/crop_scale_test.cpp`) pass.

## 16. Grids under 1.5 texels per pixel (2026-12-06)

The first device tests on build 47 showed PS2 (ARMSX2 at native resolution: 512 wide, 448 lines,
on 720 x 540, 1.406 x 1.205) and GameCube (640 wide, 1.125) never locking, and a PS1 480i game
(SwanStation, 368 x 480) locking only horizontally. The owner asked for the grids under 1.5 texels
per pixel (the follow-up of §13).

**Why the profiles can't do it.** Under 2 texels per pixel a bilinear knot's two texels overlap the
next knot's, and under 1.5 every texel holds parts of two events: no texel is empty for the true
grid, so the split check (§6.3) has nothing to test, and coherence normalised for isolated events
reads over 1. The comb still finds the frequency, through its mirror `1 - f` (a period of 3.46
texels for 1.406, 9 for 1.125); weaker mirror peaks (5% of the energy, against 15%) are taken too,
as fine candidates only.

**The exact fit.** Pass A can also copy 8 raw lines per axis (rows 4 to 19 of its readback),
when the tracker asks for them (below). A candidate is fitted to their channel average exactly:
least squares of the native values (a tridiagonal system for bilinear, cell means for nearest), its
origin searched over a period then refined by a parabola (nearest: the middle of the range its steps
allow, `fitEdges`, as its range can be 1/32 texel), its spacing and origin measured from the
origins that fit best in up to 4 windows across the span (their drift is the spacing's error), and
the worst quarter of the lines left out (overlays). It is taken with a residual under 1/255
per degree of freedom, half a pixel off fitting 10 times worse, and a spacing a pixel off over the
span 11 times worse. The last two refuse smooth content, which fits any fine grid. Real captures:
PS2 512 columns and 448 rows (498 over its 600-line span) lock, the 448 rows at 0.20/255, 14 and 12
(the fine grids its soft rows also fit 10 at most); PS1 480 lines lock; the PS1 at 2x and the soft
fits of smooth rows are refused.

Rules around it. The coarse stage is build 47's estimator, unchanged, from 1.5 texels per pixel up;
the fine grids are tried only on a frame where it found no grid: the grids it points to (a finer
grid through a coarse grid's events, or the grid a coarse one is the alias of when the coarse one
has energy where it predicts none), and, when it had no coarse candidate at all, the 3 strongest
mirror peaks. The coarsest the fit takes (in either model, as a bilinear frame's steps are coherent
too) is the grid. A coarse grid that fails only on its deficit (a soft frame, not an alias) is never
swapped for its fine alias (a soft 160-wide picture's 1.29 alias fits trivially, its one-texel
cells). Each candidate is screened first on 2 lines over 96 texels (of three windows across the
span, the one where the lines have the most detail): its residual within 3/255 and half a pixel
off 3 times worse, which smooth content fails; 2 full fits run a frame at most. A held fine lock is
checked on its own origin on 4 lines (smooth frames hold it, detail it can't explain drops it, a
decisive misfit is against it); a frame that fits it only half a pixel off (bob's other field, or a
coarse picture whose pixels line up with every other one: 240 lines after a 480-line lock) doesn't
hold it, but gives the bob detector its phase. Refinement to a finer grid under 1.5 needs the fit
too.

**Cost.** The owner's rule: no performance given up, and it must suit an H700 (4 Cortex-A53, Mali
G31 MP2). The fine grids are tried on 3 frames, then one in 8, then, after 10 tries that found
none, one in 32; only a frame that has the raw lines tries, and Pass A draws and reads them only
when the tracker asks (`wantsLines`: a fine lock, or a try due), so a coarse game reads its 4 rows
as before. The spectrum is computed once per event kind as before, its mirror band read only when
the coarse stage fails. Per frame on a desktop host, both axes (240-frame sequences): a coarse
320 x 224 lock 0.11 ms (build 47 0.11 to 0.16); smooth 3D 4.0 (4.1 to 4.5); a 2x PS2 picture 0.86
(0.94); a 512 x 448 or 640 x 480 game 0.3 once locked (build 47 spent 1.0 to 1.4 failing to find
it). A fine acquisition takes about 4 ms per axis, once. The first version of this section cost 77
ms a frame on smooth 3D and 67 ms on one PS2 axis: full fits on every frame, two more spectrum
scans and a 56-fit hold check.

**Pass B.** Under 2 texels per pixel a knot's segments often hold one texel centre each, so the
two-tap extrapolation has nothing to extrapolate from (it falls back to the nearest texel). Every
grid build 47 locked keeps its Pass B exactly (one pass, at most two taps per axis). When an axis
is bilinear under 1.5, both axes' taps come from tables instead, in one pass: each native pixel from
the fewest contiguous texels whose weights rebuild it exactly from a frame scaled from the grid
(`exactTaps`: 3 from 1.25 texels per pixel, 4 at 1.2, 5 at 1.125, 6 at 1.1; of the windows that
can, the one whose weights' sizes add up least, which bounds what 8-bit rounding becomes), the same
count along the axis (a uniform, so neighbouring pixels never take different branches). A PS2
frame's 512 x 448 reads 3 x 4 texels a pixel plus 4 table texels. Each axis's table is an `n x 2`
RGBA F16 image built on the CPU when the lock changes (`axisTaps`, `packTaps`; the first texel
split as 64 * hi + lo, as half precision is exact to 2048 only; Skia's GPU backends have no F32
texture; an interior pixel's taps are solved once per position of its centre in its texel, so a
table takes 0.1 to 0.3 ms on a desktop host), and the result is divided by the stored weights'
sums. On synthetic 8-bit frames every grid is rebuilt within 3/255, and within 4/255 under 1.2 on
both axes (the exact taps add up to 3.3 per axis there). The first version of this section used
13 least-squares taps in two passes with an F16 intermediate image, for every grid.

**Device findings on build 47 noted for later** (not changed here): a lock churns on fades
(Sonic 2, WonderSwan Color: 84 changes in 20 s), each unlocked frame drawn plain bilinear; a coarse
picture keeps a finer lock made on an earlier screen (Atari Lynx locked 320 x 262 at 2.25 for its
160 x 102 at 4.5), which feeds a custom preset twice the native size; WonderSwan locked 448 at
1.607 for its first seconds.

**Not yet done**: an AOSP build, the SkSL check (`verify_sksl.py`, needs skia-python) and a test
on the Cube. Nothing was compiled for Android; the host tests pass (`ThimsyPixelGrid_test.cpp`,
84 tests, and `dump_reference.cpp` builds and writes all five cases: build 47's Pass B for the
coarse ones, the tables for a fine one and a fine-by-coarse one).

## 17. Fixes after testing build 48 on the Cube (2026-12-07)

Found playing Tekken 3, Crash, Symphony of the Night, Dragon Ball Z Budokai 3 and PPSSPP on the Cube
(captures kept with the work). Host-tested only: 89 tests pass, and no AOSP build or Cube run yet.

- **Wide spans** (Tekken 3): the union of spans seen since the last reset only grew, so one wide frame
  kept the fine stage from locking. The fine stage now uses the frame's own content span (`findSpan`), with
  `mainBlock` trimming detached islands (an ARMSX2 pause icon: at most 1/8 of the rest and 16 black rows
  apart). A coarse grid on a union wider than the frame on both sides is placed again on the measured span.
- **Sharp bilinear** (`GridType::Sharp`, `Grid::ramp`, `Grid::smooth`): emulators set to sharp bilinear
  (RetroArch sharp-bilinear-simple and sharp-shimmerless, PCSX2/ARMSX2 Bilinear (Sharp), PPSSPP
  UpscaleSharpBilinear) integer-prescale and then ramp between texels: sharp-shimmerless over one screen
  pixel (linear), PPSSPP over one (a centred smoothstep), PCSX2 over s/M with M the smallest integer
  prescale covering the window (only M = 2, 360 lines and up on the Cube, is modelled: 224/240-line output
  prescales by 3 or 4 and does not lock its true grid), RetroArch's sharp-bilinear-simple over s/floor(s)
  (plain bilinear under 2 texels per pixel; review 49). Three ramp variants are screened, but only when the plateau and bilinear screens leave more than 0.4/255
  unexplained (smooth content never reaches them). Pass B uses mode 1 when `s - ramp >= 1`, else the exact
  tap tables. `sameAxis` compares the model. The state string prints `n/s/sharp(ramp[,smooth])`.
- **2x-upscaled 2D** (Symphony of the Night at 2x): the grid at twice the native spacing is checked against
  the fine one, so the lock keeps the low apparent resolution. Fractions of a failed coarse peak (s/m) are
  kept as hints only when the coarse grid fits at least 12 times worse, and only as bilinear.
- **Candidate rule**: a frame with fine candidates but no exact evidence doesn't reset a lines-only
  candidate unless the lines decisively contradict it.
- **Cost** (host, no added cost over build 48): smooth 3D content 3.62 ms against 3.62 ms (8 alternating
  runs pinned to one core); coarse, fine-lock and 2x PS2 frames the same; the sharp 512x448 acquisition
  frame 7.5 ms (build 48 never locks it).

**Composition fold** (also build 49): a custom preset's last output is evaluated in the composition
(`ThimsySurfaceScaler` Pass C) instead of drawn into an output surface and copied, for the SkSL (`custom`)
and GL (`custom-gl`) chains: `NativeShader::fold`, `GammaCustomShader::applyNativeFolded`,
`GammaGLSLShaderChain::applyNativeFolded` and `outputSerial` (a folded GL output is good only while the
chain's textures are the ones it sampled). `persist.gammaos.shader.custom.fold=off` keeps the copy path;
Vulkan presets keep it. Design and reasoning: `pixel_grid_frame_plan.md` §11. Not compiled: the first
build must confirm `SkShader::makeWithWorkingColorSpace` in this Skia.

**Next (designed, not started)**: `pixel_grid_frame_plan.md`: frame-anchored grids from a table of
known native sizes (`tools/pixel_grid/native_resolutions.csv`), durable aspect ratios.

## 18. On-screen notifications and the grid recording (2026-12-09)

Testing build 49 on the Cube (a two-hour run of random RetroArch games): RetroArch's toasts ("Auto-loading
save state ... succeeded") were the main cause of wrong counts; with notifications off 9 of 10 games locked
true. Owner rule: a toast may move the grid while it's up, but it must come back when the toast closes; on the
Cube (1:1) toasts are in the black bars, on most other screens they're over the picture.

- **Toast in a bar** (`AxisTracker::withoutOverlay`): a small detached island at one end of the content
  (`mainBlock`) that pulls it off the frame's centre is left out of the span. Pictures are centred, so a
  detached part of a centred picture (a HUD under a black gap) stays; while locked, so does an island inside
  the lock.
- **Snap-back** (`Tuning::snapBackNs`): content at least a native pixel inside the lock (or inside the span
  it was locked on) at one end only is a move after a second, as dark scenery at one edge may come back; at
  once (the usual 2 frames) when the content is centred and the lock isn't. Before, only both ends shrunk
  was a move, so a lock a toast widened stayed wide for good (the span union only grows).
- **Re-check of suspect locks** (`Tuning::verifyFrames`, `AxisTracker::verifyLock`): a toast's text can lock
  a finer grid (SNES 464/1.552 for 256/2.812, GBA 480/1.5, WonderSwan 496/1.452), which every later frame
  also fits: coherence rates a finer grid higher, so the lock's own check never drops it. A lock made while
  the other axis had none, or with a toast up, is suspect; when a toast in a bar comes or goes, or the other
  axis's lock changes, it is checked again on up to 6 frames (ending on the first that finds the lock's own
  grid), and a coarser grid a fresh estimate finds decisively on 2 of them replaces it. Only coarser: a
  correct fine lock on blocky frames stays (`BlockyFramesKeepTheFinerLock`).
- **Nearest at 2.5** (`AxisTracker::evaluateLock`): 256 wide on a 640-wide screen (SNES, NES, Mega Drive
  H32 on a 4:3 device) lost its horizontal lock on every third frame, with or without a toast (119 drops in
  360 frames on build 49): nearest steps every 2 and 3 texels round every other boundary half a texel the same
  way, so the measured phase moves by up to 0.5 / s cycles (0.2) with the content, past the hold check's
  0.15. A plateau lock now holds to max(0.15, 0.55 / s) (0.22 at 2.5); a grid a texel off is still dropped
  (0.4 at 2.5, 0.33 at 3). Other scales measured stay under 0.011. Test: `NearestAtTwoAndAHalfHoldsTheLock`.
- **Results** (host, 14 synthetic cases: the Cube's bars, a full-screen picture, a 640x480 screen; toast
  after the lock and from the first frame): build 49 left 7 and 9 locks wrong; now none, back within 4
  frames. The capture
  table and the crop sweep are identical to build 49; cost the same as build 49 on every bench content type.
  Tests: `ToastInTheBarLeavesTheLockAlone`, `ToastOverThePictureSnapsBack`, `LockMadeOnAToastIsReplaced`,
  `ToastOverAFullScreenPictureIsReplaced`, `DarkEdgeKeepsTheLock` (the first four fail on build 49).

**Grid recording** (`ThimsyGridRecord.h`, `sys.gammaos.shader.crop.record`, userdebug): every frame the
worker analyses (Pass A's readback as received, time, generation, orientation) and the locks it published,
to `/data/misc/wmtrace/thimsy_grid_*.tgr`; `tools/pixel_grid/grid_pull.sh` pulls them and
`tools/pixel_grid/grid_replay.cpp` replays them through any copy of the grid code, so a fix can be judged on
the frames the Cube really saw. With the border ring (section 19) both kinds of readback go through one
`LayerGrids`, in the order the worker had them. Not compiled for Android yet.

## 19. The border ring (2026-12-24)

Thimsy's shader for the emulators (`thimsy-border`, format 5) draws its frame's size, its viewport's size
and the position in it into the outermost pixels of its picture: near-black codes (1 to 4, 0, 1), in tiles
of 53 pixels, each with a checksum. SurfaceFlinger now reads that ring and takes the grid from it. The frame
and the viewport are read, not guessed, so nothing drifts, a dark scene or a toast can't move them, and Pass A,
the estimator and the tracker stop. One thing the ring doesn't say is measured: whether the frame only repeats
a smaller picture ("Multiples", below). Without a ring everything is as in build 58. The ring's format is not
changed. Since 2026-12-28 the shader is in the repository (`mods/shaders`) and the default in the emulators that
take one (docs/linux/DECISIONS.md CU-BORDER-DEFAULT). `persist.gammaos.shader.crop.border` turns it `off` (default on; it matters only with Sharpen
Pixels on or a custom preset on the game).

**Parts**

| File | What |
|---|---|
| `ThimsyGridBorder.{h,c}` | The reader. Plain C11 that also builds as C++17, no heap, threads, GPU or clock: the Linux build is to carry the same two files. It says which lines it wants, decodes them, and holds the border |
| `ThimsyBorderGrid.{h,cpp}` | From the border to the two axes' locks, who gives the grid (ring or tracker), and what a composition does (`planFrame`). Plain C++, all of it run by the host tests |
| `ThimsySurfaceScaler` | Only draws the line pass, reads it back and passes it on |
| `ThimsyGridRecord.h` | Recordings hold the line readbacks too (`BRD1`); `grid_replay --border` replays them |

**The line pass** copies whole rows and columns of the buffer into a `max(w, h) x 32` RGBA8 surface, one
draw per run of lines, read back asynchronously like Pass A's. The buffer is read raw and rounded to bytes in
the shader: the ring is exact values.

**States** (`sys.gammaos.shader.crop.state` ends in the word in brackets)

| Ring | Grid | Runs on a new frame |
|---|---|---|
| none | the tracker's | Pass A as before; a probe of 6 lines on the first 5 frames, every 8th until frame 64, then every 32nd |
| held (`border=held`) | the ring's, or that of the smaller picture inside the frame (an emulator's 2x), measured from the buffer | 4 lines, 6 with a multiple, 24 on the frames that measure one: the first ones, then about 3 in 29, all of them for up to a second while one is being confirmed. No Pass A |
| held, the frame larger than its viewport (`border=held`, `720/1.000/plateau`) | the screen's own pixels | 4 lines. No Pass A, and for 4:3 and 8:7 Cropped no Pass B |
| held, a fine grid (`border=detail`: 512x448, 640x480 on 720x540) | the tracker says when an axis locks, the ring to what, once the ring has been read on that frame or later | Pass A, and 4 lines every 8th frame |
| held, frame and viewport the same size (`border=same-size`) | the tracker's: the ring says nothing about it | Pass A, and 4 lines every 8th frame |

A readable tile anywhere keeps the border: on-screen controls, toasts and menus over the rest of the ring
change nothing. When none was seen for three frames in a row the tracker starts over; a ring that comes back
is recalled within 8 frames and the readback, or within 32 when it was gone for more than 512 frames: the search
then costs what it does without a ring. A game that draws a menu once and stands still is looked at again on
compositions without a new frame, so the old grid doesn't stay on it. Every 8th check reads all four sides, so
an old ring left in bars that weren't cleared doesn't keep the old grid.

**Multiples.** An emulator's 2x or 3x internal resolution of a 2D game is drawn on the game's own pixels. A
wrong answer here loses detail, so the smaller picture has to give every buffer pixel of every scan line
under the shader's own sharp bilinear, within 16 of 765. Ten lines a direction are read each time, on other rows and
columns each time, until together they lie 6 frame pixels apart (8 measurements for 480 rows, 11 for 640 columns);
only then is it taken. While it is held one row and one column are checked on every frame, on a sequence that
covers the picture, and 12 frame pixels that don't fit end it, on one line or several. So pictures that are mostly but not
wholly made of larger pixels (C64 and Atari 2600 sprites, a Sierra text window, SNES high-resolution text) keep
the frame's own grid. What an emulator draws over the picture on the *screen's* pixels, a message or an FPS counter,
is told from the frame's own detail, as the frame couldn't have drawn it either, and changes nothing. That needs
at least 1.1 screen pixels per frame pixel. Under it (640x480 on a 640x480 screen) a message ends the multiple, and
the tracker is given its grid to hold (`border=same-size` meanwhile), so the picture stays on it; the ring has it
again 15 to 40 frames after the message closes. The tracker loses it when it drops an axis by the picture, or when
two measurements find the multiple on hardly any of their lines (`tgb_multiple_gone`). It gets it as a plateau grid:
as a sharp one it would be held to an exact fit, which a message fails. A multiple that keeps ending takes twice as long to come back
each time, up to 64 measurements.

**The ring's own pixels are not the picture's.** The tracker doesn't see them either: while a border is known they
are replaced in its profiles by the lines beside them. Pass B's taps stop one texel inside it. From about 1.67
texels per native pixel (most consoles on the Cube) the picture's outermost native pixels still come out
exact. Under it the ring covers too much of them: at 1.5 (PSP) the outermost pixel is the nearest texel's
colour, at 1.1 to 1.4 it and up to three beside it are approximate. On hard-edged test art that is visible in
the numbers (a channel off by up to 255 in the outermost pixel, 60 in the next); on smooth pictures it is
under 12. A tap set whose weights would add up to more than 6 takes the nearest texel instead of noise.

**One reading was closed off while wiring it up.** The first long fuzz run of the reader had held 7 wrong
borders: pictures with copies of a ring line beside the ring and the rest of it hidden were read as a mirrored
picture on the line's other side, almost wholly off the buffer. A border that shows less than a quarter of its
viewport either way is now refused (`shows_enough`). The generator that made those 7 frames is back in the
fuzz test, all 7 now give no border, and 240,000 more frames give no wrong one. A picture zoomed
so far that under a quarter of its width or height shows gets the tracker.

**Cost** (720x720, the PC; test 58's worker on the same frames, Pass A's unpacking included)

| Picture | Worker, build 58 | Now | Read back, build 58 | Now |
|---|---|---|---|---|
| SNES 256x224, ring | 530 to 600 us a frame | 11 to 12 | 115,200 bytes a frame | 17,440 |
| 640x480 holding 320x240, ring | 540 to 740 | 36 to 45 | 115,200 | 17,280 |
| 3D 1280x960, ring | 8,400 to 9,800 | 6 to 8 | 30,123 | 11,520 |
| PS2 512x448, ring (`detail`) | 500 to 530 | the same, and about 6 | 115,200 | 118,453 |
| no ring | 460 to 540 | the same, and under 1 | 115,200 | 115,707 |

Measuring a multiple takes 0.1 to 0.8 ms on the PC's worker on the frame that does it (0.8 when there is one, on
some 10 frames at the start and one in 29 at most without one held).

The test pictures are a cycle of five, which keeps the tracker asking for the raw lines; a game it holds
steadily reads 23,040 bytes a frame, still more than a held ring. **What is added over build 58**: without a
ring one pass of 6 lines (4,320 texel reads, 0.8 % of a Pass A) on one frame in 32, and 10 lines on one in 32
after a ring was lost; with a ring the tracker has
to work beside (`detail`, `same-size`), 4 lines on one frame in 8 and 24 on about one in 29. Zero without a
ring isn't possible, as something has to look for it. Not measured on a Cube or an H700.

**One held picture may cost more than in build 58**: a soft PSP 3D scene (480x272 on 720x408). Build 58's tracker mostly
doesn't lock it, and then draws no Pass B; the ring always gives its grid. The limit on fine grids counts Pass B's
texel reads, which are no more than Pass A's were, but not its drawn pixels and written bytes. It wasn't changed:
a limit that did would leave every PSP game to the tracker. TODO.md, step 9, measures it.

**Tested on the host**: `ThimsyBorderGrid_test.cpp` draws frames as the shader does (11 systems' sizes, turned,
mirrored, past the screen's edges, internal multiples, 1080p, 10-bit and half-float buffers), copies the lines
as the SkSL does, and compares the rebuilt picture with the one it started from: within one step of 255 in every
pixel, the outermost included, down to 1.67 texels a pixel (2 at 384 wide; a native pixel the screen's edge
cuts can be its neighbour's colour). Also overlays, a ring that goes and comes back, new frame
sizes and aspects, late and lost readbacks, and that without a ring the tracker's locks are build 58's frame by
frame. The five recordings from the Cube (22,437 frames) replay to the same locks as build 58's code.

**Not tested**: the SkSL was not compiled (no Skia here), `ThimsySurfaceScaler.cpp` was only checked against
stand-in declarations of Skia's API, and nothing ran on a device. TODO.md has the steps.

**For the owner to decide**

1. **Dolphin gives no grid from the ring while its own Output Resampling is on** (`OutputResampling = 5`, as set
   on the Cubes): it scales before the shader, so the ring says 720x553 in 720x553. The default resampling
   together with the border shader would give it. Not changed.
2. **The probe** for games without a ring, above, is a small added cost.
3. **Fine grids** wait for the tracker to lock. Always locking to the ring would be steadier, and would cost up
   to 8.9 million texel reads a frame in Pass B.
