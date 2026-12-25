# Plan: frame-anchored pixel grids (known resolutions, durable aspect ratios)

Date: 2026-12-08
Status: design only. Nothing implemented, built or tested.
Builds on: `pixel_grid_plan.md` (§6 detection, §6.4 tracker) and the build 49 fixes from testing build 48 on the
Cube (wide spans, pause-icon islands, sharp-bilinear grids, PSP 1x), which are verified on the host but not yet in the
repo.

**An emulator that runs Thimsy's own shader says its frame itself**, in the ring that shader draws round
its picture, and no table or detection is needed there: pixel_grid_plan.md section 19 (built 2026-12-24).
What follows is for every other game.

## 1. Why

Today each axis's grid is estimated from the picture alone: a continuous search for the spacing, then the origin. The
spacing has to be right to about 0.05% (a 512-wide picture drifts a whole native pixel at 0.2%), so the margins are
tight. Every awkward case has grown its own rule: fraction hints, doubled 2D art, islands, wider spans and soft
aliases (§15 of the main plan: "a prior for common native sizes would be needed").

The owner's direction (2026-12-07/08):

- Don't infer the picture from its borders; work from the surface (the layer's buffer).
- Aspect ratios can be arbitrary and can change in a game (4:3, then an anamorphic 16:9 option), but they are durable:
  a game spends long stretches in one aspect.
- Keep a list of known resolutions, so accuracy is easier to determine.
- The axis fitting must account for crop overscan.

## 2. What the captures show

On the Cube, emulators (ARMSX2 and PPSSPP in the dumps) hand SurfaceFlinger a full-screen 720 × 720 buffer and draw the
game inside it. So the surface doesn't give the frame directly. But every lock in the build 48 captures sits in one
layout: **the emulator's frame is centred in the buffer and fills it along one axis.**

| Capture | x: 720 ÷ n | y: frame ÷ n | y origin, measured | Frame-centred prediction |
|---|---|---|---|---|
| Aladdin (SNES) | 720 ÷ 256 = 2.8125 | 540 ÷ 224 = 2.4107 | 90.000 | 90 |
| DBZ (PS2) | 720 ÷ 512 = 1.4062 | 540 ÷ 448 = 1.2054 | 90 | 90 |
| Tekken 3 (PS1) | 720 ÷ 368 = 1.9565 | 540 ÷ 480 = 1.125 | 112.495 | 90 + 20 blank lines × 1.125 = 112.5 |
| Crash (PS1) | 720 ÷ 512 = 1.4062 | 540 ÷ 240 = 2.25 | 116.995 | 90 + 12 blank lines × 2.25 = 117 |
| SotN (PS1, 2x) | 720 ÷ 512 = 1.4062 | 540 ÷ 480 = 1.125 | 133.872 | 90 + 39 × 1.125 = 133.875 |
| PSP at 1x | 720 ÷ 480 = 1.5 | 408 ÷ 272 = 1.5 | 156.000 | (720 − 408) / 2 = 156 |
| Lynx | 720 ÷ 160 = 4.5 | 459 ÷ 102 = 4.5 | 131.000 | (720 − 459) / 2 = 130.5, rounded to 131 |

Every x origin is 0.

- **Overscan:** in Tekken 3, Crash and SotN the game's own blank lines sit inside the frame. The grid still runs
  from the frame's edge.
- **Rounding:** Lynx shows emulators round the frame's position to whole screen pixels.

## 3. Model

### 3.1 The frame

The **frame** is the rectangle the emulator scales its output into, black overscan included. It is described in the
analysed region's texels (`layerRegion`), on each axis, by its extent E and its start F:

- **Centred:** F = round((R − E) / 2) ± 1, where R is the region's size on that axis. The ± 1 covers the emulator's
  rounding (Lynx).
- **Filled axis:** an emulator that fits its picture to the screen fills one axis: E = R and F = 0. Which axis isn't
  known in advance; both are tried. "Stretch" fills both.
- **Free axis:** the other axis. Its E follows from the aspect ratio, which may be arbitrary.
- **Integer scaling:** E = k × n for a whole number k, centred. This includes overscale (E > R, F < 0): the frame is
  still centred, only cut by the screen.
- **Anything else** (a custom viewport off-centre, a picture moved by an overlay) matches no frame and uses today's
  search (§5.4).

### 3.2 A frame hypothesis fixes the grid

For a native count n on an axis with frame (F, E):

- the spacing is s = E / n, exact;
- the grid starts at the frame's start: origin = F.

The fit doesn't search for the spacing or the origin. It only confirms the grid on the picture's detail, and picks
the scaler model (nearest, bilinear, sharp bilinear with its ramp). That is cheaper than today's screens, which spend
most of their time on the origin search, and it is immune to borders. The frame's black overscan and a dark scene's
black edges are simply parts of the grid with no detail.

### 3.3 Crop overscan

A crop changes what the emulator outputs, so it changes n, not the method:

| Setting | Frame | Native count n (NES, height) |
|---|---|---|
| Crop off, game blanks its top and bottom 8 lines | the whole 240-line output, black lines included | 240 |
| Crop on (8 lines each side) | the cropped 224-line output | 224 |

- **Handling:** both are table entries (§4), and both give exact grids under §3.2.
- **Crop off:** the blank lines are just rows with no detail. The grid's origin is the frame's start, not the
  first visible line.
- **Crop on:** the frame is the cropped output, so the visible picture's first line is the frame's first line.
- **Arbitrary crops** (an emulator with per-side overscan settings): n can be any value a few steps below a known
  mode. The table keeps each mode's standard crops, and the fit also tries n − 1 … n − 32 on the filled axis. There
  the spacing is still exact (E / n), and only the counts near the rough estimate are tried (§5.2).
- **Asymmetric crops:** these keep the frame centred, because the emulator centres what it outputs. Only the native
  count changes.

## 4. The known-resolution table

- **What it holds:** one sorted list of native counts per axis kind. Widths and heights are merged, because
  rotated games swap them. Each entry carries:
  - the count;
  - its partner counts (the other axis's values it pairs with);
  - its kind (hardware mode, interlaced or hi-res, crop-overscan, emulator crop, border, internal scale, arcade);
  - how common it is.
- **Source:** `tools/pixel_grid/native_resolutions.csv`, compiled by a research thread (2026-12-08).
  - It holds console and handheld modes, the emulators' crop and border options, and internal-scale multiples.
  - Arcade: MAME 0.289's game list is tallied (`tools/pixel_grid/mame0289_screens.csv`, `mame_tally.py`, commit
    025b4c4e).
- **In the code:** a generated header (`ThimsyNativeSizes.h`) of `uint16_t` counts: the CSV and the MAME values give
  561 distinct counts, about 1.1 KB before partner lists; the 336 of 720 or less are what a 720-pixel panel needs.
- **Lookup cost:** a sorted search over a few hundred entries takes about 9 comparisons. That is about a thousandth
  of one candidate fit, so the table's size doesn't matter for speed.
- **No hashing:** values are found by nearness (the entries within a window of the rough estimate), not by exact
  keys.

## 5. Per-axis acquisition

### 5.1 Order of candidates

When an axis isn't locked, a frame's candidates come in this order. The first one that's confirmed wins.

1. **Remembered layouts** (§6) for this app. They're tried on the first frame, all of them: usually 1 to 3 entries.
2. **Filled-axis table candidates:**
   - The frame is E = R, F = 0.
   - The table entries come from within the rough window of §5.2.
   - Each entry is tried as nearest, bilinear and sharp bilinear.
3. **Free-axis candidates from common aspects:**
   - Each aspect gives the frame on the free axis: 4:3, square pixels for each table pair, each system's own aspect
     (PSP 480:272, GB 10:9, GBA 3:2), 16:9, and 3:4 and 9:16 for vertical games.
   - The frame size is E = R_filled / A (or × A), centred.
   - Then the table entries in the window are tried.
4. **Integer scales:**
   - E = k × n, centred, for k = 1 … 8.
   - The candidates are only the table entries whose k × n fits the window.
5. **Measured:** today's estimator (coarse and fine stages, build 49 fixes) runs on the picture. Then the centring
   check (§5.3) runs.

### 5.2 The rough window

The coarse stage's spectrum (build 47's scan, already computed when the axis is unlocked) gives a rough spacing to
about 1 to 2%. On a frame of extent E, that rough spacing gives n ≈ E / s.

- **Which entries are tried:** only table entries within ± max(3, 2%) of that estimate. That is usually 2 to 6 of
  them.
- **Fine grids:** under 1.5 texels per pixel, the coarse spectrum is weak. The window widens to the table entries with
  s in [1.05, 1.5], about 30 on a 720 frame, and these are spread over frames (§7).

### 5.3 Centring check for measured grids

A measured grid (5.5) on a centred frame must have its origin consistent with the frame: either on its edge, or a
whole number of blank lines inside it.

- **Passing grid:** it gets the medium margin (§5.4).
- **Failing grid:** it keeps today's strict margins. It may be a custom viewport.

The measured grid's spacing then defines the layout's frame for the free axis:

- the extent is E = n × s for the smallest n whose frame contains the visible content;
- that frame is stored (§6) for exact re-locking.

### 5.4 Margins by evidence

| Evidence | Acceptance |
|---|---|
| A remembered layout, confirmed by the hold test | Locks on 1 good frame |
| Both axes from the table and a known pair (e.g. 512 × 448), frame-anchored | Loosest: residual and contrast limits relaxed (values tuned on the captures); 2 frames |
| One axis from the table, frame-anchored | Medium; 2 frames |
| Measured, centring check passes | Today's rules with a medium contrast limit |
| Measured, off-centre or not in the table | Today's strict rules; 3 frames (doubtful) |

The grid's precision is the same at every level. Only how readily a candidate is accepted changes.

## 6. Durable layouts (aspect changes)

A **layout** is the frame on both axes, plus each axis's native count, scaler model and lock.

- **Kept per app:** keyed by the app's identity (package of the game layer, passed into `ThimsySurfaceFilter` by
  `gammaSelectSurfaceFilterLayer`) and the region size. Up to 4 layouts, most recently used first.
- **Lifetime:** kept in SurfaceFlinger's memory until reboot, so it survives the app restarting. Nothing is written
  to disk.
- **Holding:** while a layout holds, each frame runs only the existing hold test on each locked axis. The cost is
  unchanged.
- **A change:** the hold test fails decisively on an axis for 2 distinct frames, for example the player picks
  anamorphic 16:9. Then:
  1. that axis alone re-acquires; the other keeps its lock while its own hold test passes;
  2. it tries the remembered layouts whose other axis matches the current lock;
  3. then §5.1's order.
  - Switching back to 4:3 finds the stored layout on the first try.
- **New layout:** a full measurement (5.5) runs only when a layout is new.
  - It costs a few ms once, on the worker thread.
  - Its result is stored, so the same aspect locks straight away next time.
- **Anamorphic 16:9 on the 720 × 720 panel:** the frame is 720 × 405.
  - x keeps its count and spacing (640 → 1.125), so x never unlocks.
  - y has 448 lines in 405 pixels, under one screen pixel per line. It has no recoverable grid and correctly
    stays unlocked.

## 7. Cost

| State | Work per new frame (worker thread) | Compared with build 48 |
|---|---|---|
| Locked (most of the time) | The existing hold tests | Same |
| Acquiring, remembered layout | 1 to 3 exact fits, no origin search | Lower |
| Acquiring, table | ≤ 8 candidate checks per axis per frame. Measured on the PC: ~15 µs nearest, ~63 µs bilinear, ~80 µs sharp, plus ~30 µs to prepare the lines. Spread over frames when more are due. | Lower than today's continuous search |
| Measured (new layout) | Today's estimator, once per new layout | Same, but rarer |
| Nothing fits (smooth 3D) | Today: the full estimator on every frame, about 3.6 ms on the PC | See §9: the back-off is the owner's decision |

- **No added per-frame cost** in any state: the table and the layouts replace work, they don't add it.
- **Measuring:** the benchmark (`bench.sh`, build 48 against new, alternating, pinned to one core) must show no case
  slower than build 48, before any device build.

## 8. Code changes

- **`ThimsyPixelGrid.h/.cpp`:**
  - `Frame` (start, extent per axis) and `Layout`;
  - frame hypotheses in the tracker's acquisition (§5.1);
  - the rough window (§5.2) and the centring check (§5.3);
  - margins by evidence (§5.4);
  - the per-app layout memory (§6);
  - `formatState` shows the frame and the layout's source, e.g. `y=448/1.205/sharp frame=90+540 (table)`.
- **`ThimsyNativeSizes.h`:** generated from the CSV by `tools/pixel_grid/gen_native_sizes.py`.
- **`ThimsySurfaceFilter`:** an app key for the game layer. `gammaSelectSurfaceFilterLayer` already knows the layer.
- **`ThimsySurfaceScaler.cpp`:** passes the app key to the tracker. Pass A, B and C are unchanged.
- **Linux parity:** the Linux fork only has the design for global shaders (`slang-global-shaders.md`). It gets the same
  frame model and table when it implements pixel grids (OA-72).

## 9. Open decisions for the owner

1. **Back-off for content with no grid.** With durable layouts, a 3D game that fits nothing could be searched rarely
   (as the fine stage already is: 3 tries, then 1 in 8, then 1 in 32). Earlier the owner said "not now" to throttling
   this; it is listed here only because the layout design makes it a natural part of it.
2. ~~MAME's game list download~~: done (MAME 0.289 tallied, `tools/pixel_grid/mame0289_screens.csv`, commit 025b4c4e).
   The committed `mame_tally.py` prints per-machine `w,h,rotated,games`; the CSV (`w,h,screens`, sizes as shown,
   rotated ones swapped) came from a later step that is not committed (review 49).

## 10. Testing

- **Host unit tests (synthetic):** each layout:
  - 4:3, 8:7, square pixels, PSP, Lynx, 16:9 anamorphic and a custom aspect;
  - integer scale and overscale; off-centre viewport (falls back);
  - crop overscan on and off, and an asymmetric crop;
  - a 4:3 → 16:9 → 4:3 switch, which must re-lock from memory within 2 frames.
- **Crop sweep** (owner, 2026-12-08: fit with the standard crop, 8 px per side or 16 per axis, and still
  reconstruct a larger user crop):
  - Native counts cropped by C = 0, 8, 16, 32 and 64 lines on each axis, frame extent kept, for NES, SNES, PS1 and PS2
    sizes with nearest, bilinear and sharp scaling.
  - **Inside the standard crop (C up to 16):** the table-guided search must lock the exact count within a few frames.
  - **Beyond it (C of 32 and 64):** the measured fit must lock the right count, or leave the axis unlocked. It must
    never lock a wrong one. The frame check (extent ÷ spacing a whole number) must accept the true count and reject
    its neighbours.
  - **Baseline, today's measured fit (2026-12-08, host):** on clean synthetic pixel art, every one of the 60 cases
    (6 sizes × both axes × C = 0, 8, 16, 32, 64) locks the exact count in 2 or 3 frames, with no wrong count and no
    miss. The table-guided search has to match that and be no slower. Real captures, dark scenes and noise are
    harder than this, so it proves the method, not the margins.
  - The same sweep on a recorded capture with the emulator's crop switched, once one exists. The baseline test is
    `tools/pixel_grid/crop_tail_baseline.cpp`, to be moved into `ThimsyPixelGrid_test.cpp` as `CropSweep`.
- **Capture table:** every lock in §2 and the build 49 capture table must be kept, with frame-anchored origins
  matching the measured ones within 0.01 texel.
- **Benchmarks:** as in §7, plus the acquisition frames per case.
- **On the Cube:** lock logs per game with `persist.gammaos.shader.crop.debug`, an aspect switch in a PS2 game, and NES
  with crop overscan on and off.

## 11. The native pixels as a shader input (owner's goal, 2026-12-08)

The goal is multi-pass global shaders, such as CRT shaders, that take the game's native pixels as their source, scale
them accurately and add effects, with no added display latency.

- **Latency rules** (both hold today, and must stay):
  1. No composition ever waits for the readback or the worker. A new lock applies from the frames after it's found.
  2. Every pass runs in the composition of the game frame it shades. No previously shaded frame is shown.
  - The only way latency can creep in is a composition whose GPU work no longer fits before vsync. So cost is
    latency here.
- **The GPU composition stays.** A CRT mask must land on exact display pixels. The display controller can't run a
  shader, and its scaling would blur the mask, so handing the final scale to it is not an option for shaded paths.
  The full-screen write is the shader's own last pass, so it isn't waste. Every other pass should work at native
  size.
- **Contract for presets** (custom presets already run on Pass B's upright native image, §15 of the main plan):
  - `Source` and `Original` are the native image: native pixels on a locked axis, the buffer's texels on an unlocked
    one.
  - `OriginalSize` and `SourceSize` are its size; `OutputSize` and `FinalViewportSize` are the picture's display size;
    `FrameCount` as in RetroArch.
  - Thimsy additions: per axis, locked or not, the spacing, the start, the scaler model, and the frame (§3.1).
  - RetroArch CRT shaders expect exactly this: the core's native frame as `Source`.
- **Extra copies to remove** (checked in the code, 2026-12-08).
  - **Backend:** the Cube's RenderEngine is GL (`debug.renderengine.backend=skiaglthreaded`).
    - `custom-vk` can't run there: its `applyNative` returns false on the GL backend.
    - Only `custom` (SkSL) and `custom-gl` (the GLSL chain) run native presets.
  - **`custom` (SkSL, `GammaCustomShader`):** one extra copy.
    - Each pass is a Skia runtime effect transpiled from the slang source, and `gl_FragCoord` becomes the effect's
      local coordinate.
    - The last pass draws into `customSurface`, and Pass C's `kCustomSkSL` then samples that image through its
      `preset` child, at output-pixel coordinates.
    - **Fix:** make `preset` the last pass's own `SkShader` (its `src` child being the previous pass's image) instead
      of the image of its output. Pass C then evaluates the last pass per display pixel in the composition. That
      removes `customSurface`, its render pass and one picture-sized write and read.
    - A single-pass preset then runs entirely in the composition, with no intermediate surface.
    - LayerState keeps the built shader instead of the image, so a composition without a new game frame reuses it.
  - **`custom-gl` (`GammaGLSLShaderChain`):** two extra copies. The chain renders into its own GL textures; its last
    texture is copied into `dst` (`customSurface`), and Pass C copies that again.
    - **Step 1:** Pass C samples the chain's last texture directly (`wrapOutput`), with no copy into `dst`.
      - This is safe on one GL context: the next game frame's chain run is issued after this composition's draw.
      - It removes one copy.
    - **Step 2:** if the last pass transpiles to SkSL (`transpileToSkSL`), run it as the composition's `preset`
      child, as for `custom`, on the chain's earlier output. That removes the other copy. Otherwise keep step 1.
    - **Not done:** drawing the chain's last pass straight into the client target with raw GL. On the Mali tiler it
      splits the composition's render pass. Every layer drawn before it is written out and read back, which costs
      about the copy it would save.
  - **Exceptions:** a preset that reads its own last output on the next frame (pass feedback) still needs that
    output as a texture, so it keeps a copy.
  - **What the last pass costs instead:** it runs on every composition, including ones without a new game frame (a
    menu animating over a paused game). Today those reuse the copied image.
  - **Latency:** none of this adds any. The chain still runs in `prepare`, before the composition's render pass, and
    the last pass runs inside it.
  - **Device support:**
    - **Requirement:** running the last pass in the composition is a plain Skia feature (one runtime effect as
      another's child). It works on RenderEngine's GL and Vulkan backends and on any GLES 3.0 GPU. Every GammaOS
      chipset in `device_profiles_plan.md` qualifies: Mali Bifrost and Valhall, Adreno 6xx and 7xx, all GLES 3.2.
    - **Per-device differences:** driver bugs with the larger combined program, and the GPU time a heavy last pass
      adds to the composition on small GPUs (G52 MP2, Adreno 610).
  - **Fallbacks** stay in the same composition, on the same thread. Shading on another thread would show a frame
    late, or ahead of its game frame.
    1. The last pass folded into the composition: the default.
    2. **The copy path (today's code), kept, not removed.** It's used for:
       - a preset whose last pass won't fold (it doesn't transpile, or it uses feedback);
       - a GPU family the device profile marks as bad with the combined program;
       - a debug property that forces it.
    3. A chain that can't run on this RenderEngine backend (`custom-gl` on a Vulkan RenderEngine, `custom-vk` on GL)
       falls back to the SkSL transpile of the same preset, if it transpiles.
    4. Otherwise, the layer is drawn without the preset, as today.
  - **Linux:** there's no SurfaceFlinger. The Linux compositor's design (`slang-global-shaders.md`) needs the same
    check on its own.
  - **4:3 and 8:7 Cropped with Sharpen Pixels** already work this way: Pass B writes the small native image and Pass
    C samples it in the composition.
- **A stable source size.**
  - When an axis unlocks, `Source` changes from native pixels to buffer texels, and a CRT shader's scanline count jumps.
  - Durable layouts (§6) keep the source stable. An axis that loses its lock for a moment should keep its layout's
    grid for a short hold (e.g. 1 s, like the bob hold) before falling back to texels.
  - Lock churn (Crash's y axis in build 48) must be fixed for this goal, not only for Sharpen Pixels.

## 12. Order

1. The table (research thread), then generating the header.
2. Frame model and filled-axis candidates, with host tests and captures.
3. Free-axis aspects, integer scales, the centring check.
4. Layout memory and aspect-change handling.
5. Benchmarks against build 48, then the repo patch, AOSP build and the Cube, each with the owner's go-ahead.
