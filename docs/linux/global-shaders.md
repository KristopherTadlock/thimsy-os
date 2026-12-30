# Global shaders on Linux

Date: 2026-11-30. Status: **design, with its first code written (step W26, section 18).** Nothing has been built or run; builds are paused (OA-36), and the C, C++ and GLSL are written, not compiled, until they resume. Claims not checked against code or a source are marked *(guess)*. Line numbers are for the `linux` branch at `ef952c3`; `P:` is a line of `patches/thimsy/0001-thimsy.patch`, `PS3:` a line of `nano/NanoMenuPS3Menu.cpp`.

**The requirement.** The owner, recorded as OA-70 (`DECISIONS.md`:1440-1443): "The global shaders should be implemented in V1 and it should support all the existing global shaders and all of the features of global shaders in linux." OA-70 also says, on rotation: "No present a landscape orientation to apps for now." So games are not shown a pretend landscape screen: each game keeps drawing in the panel's orientation in its own final pass (`overlay.md` 3.3). Two of OA-69's answers bound the design:

- **Q12:** no compositor in the frame path, and no GPU work per game frame unless a feature the user turned on needs it. The shader runs in the game's own process when it shows a frame, through the overlay hook `libthimsy-plane` (`overlay.md` 2A), and costs GPU time only while a shader is on.
- **Q14 and the owner's controller rule:** the controls behave identically on Android and Linux, the function + Select shader toggle included.

**What this document covers.** Every Android global shader and every feature around them, over every game Linux runs (RetroArch and its cores, SeedlessDS, PPSSPP, flycast, ScummVM, PortMaster ports) and on Nano's home: where the pass runs, how it learns the picture's geometry and the panel's rotation, the shader ports to GLSL ES, the settings shared with Android, the Nano rows, the toggle chord in padd, the Quick Menu over a game, Blur Fill, the overlay plane, cost, checks and failures.

---

## 0. The sources (SH0, settled)

The fork holds Thimsy's changes on top of GammaOS (`patches/thimsy/0001-thimsy.patch`), not GammaOS's base renderengine. SH0 found the base files in GammaOS's public monorepo, `TheGammaSqueeze/GammaOSNextDistribution-14`, at commit `0bc531e2d64698316f28cedc8992ffa0e44f1a76`, the base the patch is built on (the blob ids match the patch's index lines, and every `Gamma*` file is unchanged at the develop head `f7162da445c64fbf1feefaf5b9bb0ec3bd62aaf0`): https://github.com/TheGammaSqueeze/GammaOSNextDistribution-14/tree/0bc531e2d64698316f28cedc8992ffa0e44f1a76/frameworks/native/libs/renderengine/skia/filters. They were read over HTTP; nothing was copied into the fork but the four ports.

- **The built-ins' bodies:** `GammaCrtSimple.cpp`, `GammaLcd3x.cpp`, `GammaLcdShader.cpp` and `GammaBlurFill.cpp`, each one SkSL runtime effect plus its CPU set-up. `linux/src/thimsy-shaders/builtin/` now holds them as exact GLSL ES ports (5.2), each header naming its file, URL and commit.
- **The dispatch:** `SkiaRenderEngine.cpp`'s `drawLayersInternal` post-process (base lines 1210-1380): the type aliases, `defaultScanAngleDeg`, `test_overlay` and the fallback blit (6.1).
- **The custom engines:** `GammaCustomShader.cpp` (SkSL), `GammaGLSLShaderChain.cpp` and `GammaVulkanShaderChain.cpp`, read for `res_scale`, the scanline density, the pass limit, the parameter files and the status (5.3).
- **The filters README** lines 1-127. Its `lcd-shader.*` and `blur-fill.*` key prefixes are stale documentation: the filters read `lcd.*` and `blurfill.*`, which is what Nano writes (5.2).
- **Licence.** The `Gamma*` files carry no header of their own; they sit in AOSP's `frameworks/native`, Apache License 2.0, so the four ported bundles are Apache-2.0 with the source's URL and commit (question Q7 asks whether to keep them so or ask GammaOS for MIT). GammaLcd3x is adapted from RetroArch's `lcd3x` (Gigaherz, public domain), so the GPL worry this section once had is gone.

The rules every reader of the shader keys follows are no longer written per program: `nano/shade/GlobalShaderModel.h` and `GlobalShaderParams.inc` hold them once, Nano compiles them on both platforms and `libthimsy-shade` compiles the same header (6).

---

## 1. The design in one page

```
 the game (user game or app, ROOT-ORDERS-1; DRM master, D4)         renders its frame, already rotated to the panel, into its own buffer
   │ eglSwapBuffers, then drmModePageFlip(fb_game)
   ▼
 libthimsy-plane (inside the game)
   shader off: passes the flip through untouched (overlay.md 2A.2)
   shader on:  1. fb_game's dma-buf as a texture (EGLImage, cached per framebuffer)
               2. the hook's own GLES context runs the shader bundle (libthimsy-shade):
                  game texture -> [passes, in the picture's logical orientation] -> scanout buffer k of 3
               3. the flip goes out with fb_k instead of fb_game (same flags, same user_data)
               4. Nano's menu, when shown, rides above it on its own plane, unshaded (overlay.md 2A.4)
   reads the shader keys itself from the store files (no dependency on Nano), inotify on its thread

 thimsy-session ── on a custom preset: runs thimsy-shaderc as nano ──> a bundle in the cache, sys.thimsy.shader.bundle
 thimsy-padd    ── function + Select (while a game runs) ──> flips persist.gammaos.shader.enable
 Nano (home)    ── the same runner at its own page flip; its own function + Select, unchanged
 nano --overlay ── Quick Menu > Global Shaders over a game; writes the keys; shows the hook's status
```

- **One runner, three hosts.** `libthimsy-shade` (new, C11) runs a shader bundle. The hook links it for games, Nano's Linux display back end links it for the home, and Thimsy's SDL links it only for the case in 3.4.
- **The game's frame is never copied.** The game renders into its buffer as always; the shader pass reads that buffer once and writes a scanout buffer the hook owns; the display scans out the hook's buffer. The GPU work is the shader pass alone (section 10).
- **Only while on.** With the shader off (or the type Off) the hook is the pass-through of `overlay.md` 2A.2, with the same cost: a function call and a flag check. Its context and buffers are created at the first enable and freed 10 s after the last disable.
- **Same keys, same values.** Every `persist.gammaos.shader.*` key Nano writes on Android means the same on Linux, and the custom-preset file contract in `GammaShader/` is the same (section 6).

## 2. Android's features and the Linux answer for each

| Android feature | Android | Linux v1 | Section |
|---|---|---|---|
| Master switch `persist.gammaos.shader.enable` | SurfaceFlinger reads it every frame | the hook (games) and Nano (home) read it, applied on the next frame | 6 |
| Type `persist.gammaos.shader.type`; unset means `crt-simple` (P:184386) | 9 types in Nano's list (PS3:11530-11541) plus `custom` | the same 10 values and aliases; unset means `crt-simple` | 5, 6 |
| Composition types: CRT Simple, LCD3x, LCD, Blur Fill, Custom (Vulkan, GLSL, SkSL) | post-process the whole composed frame of each output | post-process the game's whole frame, in its logical orientation; on the home, Nano's whole frame | 3, 4 |
| Surface types: 4:3 Cropped, 8:7 Cropped | filter only the launched emulator's game layer (P:187462-187560) | filter the game's whole frame with the same projection function (`gammaCropProjection`, P:184444-184476), ported unchanged | 4.4 |
| Built-in parameters (22 sliders, Blur Fill's orientation, three `half_res` switches, `shader.fast`, `lcd.scan_phase`) | read by each filter per frame, each with its own parse and clamp | read by the runner by the same rules (`gs_param_parse`, the shared model), applied live; Nano shows the same values | 5.2, 6 |
| Custom presets: `.slangp` (Vulkan, SkSL engines), `.glslp` (GL chain) | SurfaceFlinger parses and compiles in place | `thimsy-shaderc` turns a preset into a bundle; the runner runs it in GLSL ES | 5.3 |
| Resolution Scale, Scanline Density | custom engines | the same keys and values | 5.3 |
| Parameter file contract (`.shader_param_meta`, `.shader_params`) | SurfaceFlinger writes the meta and reads the values | `thimsy-shaderc` writes the meta; the hook reads the values (inotify) | 5.3, 6 |
| `sys.gammaos.shader.status` | published by the GL chain only (PS3:10600-10620) | published for every custom type, with the same four values; a listed divergence (`FEATURE-GAPS.md` Q-15, question Q8) | 6, 11 |
| `sys.gammaos.renderengine.active` | `vk` or `gl` | always `gl` while a shader is on | 6 |
| `4x3.exclude`, `4x3.window.<package>` | per-package opt-out and window mode | the same keys, matched against `sys.thimsy.game.package`, the running game's Android package name, which the session writes from `launch.json` before the game starts (`sys.gammaos.nano.launch_app`, Android's key, is cleared at Linux's hand-off, so a game never sees it) | 4.4 |
| `persist.gammaos.shader.debug` | dumps SkSL | dumps each compiled pass's GLSL beside the bundle | 6 |
| Function + Select toggle, everywhere | PhoneWindowManager over apps, Nano in its menus | padd while a game runs (also while the menu is shown), Nano on the home | 8 |
| Quick Menu > Global Shaders | submenu with types, browser, options, parameters, reset | the same, on the home and over a game | 7, 9 |
| Toolbox > CRT Shader, Settings tree categories | rows writing the keys | the same rows | 7 |
| Video player's Global Shaders button | NanoMenuVideo.cpp:4242 | follows the video player (media apps are later, A75) | 7 |
| Control Centre Shader tile, SystemUI tile, ShaderControl app | dual-screen tile; Android apps | not on Linux (dual-screen and Android apps are out); Nano's rows cover them | 7 |
| Mirror replay, BFI's black frame, RGB pre-FX sampling, protected content | SurfaceFlinger details | mirror replay and protected content: not applicable (no mirroring, D-2; no protected content on Linux). BFI: the plane hook runs the shader once per shown content frame, and a black refresh is a black buffer in the shaded copy's place (Mode layer) or the CRTC's CTM or GAMMA_LUT (ctm, gamma) (parity item 15, PA-241). Pre-FX Sampling: the hook samples the game's frame before the shader, or what is shown (CU-W40-D12b-1, PA-226) | 14 |
| Nano's menus shaded | composition shades everything, the Quick Menu included | the home is shaded; **the Quick Menu and button map over a game are not** (they sit on their own plane) | 3.5, 15 Q1 |

## 3. Where the pass runs

### 3.1 The shader pass in the game's flip (path S1, the default)

At each frame the game shows while a shader is on, the hook does the following inside the game's own call (`drmModePageFlip`, `drmModeSetCrtc` with a framebuffer, or the `FB_ID` of the game's plane in its own `drmModeAtomicCommit`):

1. **The game's buffer as a texture.** The hook records each framebuffer the game creates (`drmModeAddFB`, `drmModeAddFB2`, `drmModeAddFB2WithModifiers`: id, GEM handles, format, modifier, pitches) and forgets it at `drmModeRmFB` or `drmModeCloseFB`, because the kernel reuses framebuffer ids. At the first use it exports the handle (`drmPrimeHandleToFD`) and imports it into its own context (`EGL_EXT_image_dma_buf_import`, with the modifier where `EGL_EXT_image_dma_buf_import_modifiers` is present). A framebuffer created before the hook saw it is looked up once with `DRM_IOCTL_MODE_GETFB2`, which returns handles to the DRM master, which the game is *(guess: check SH1)*. Games cycle two or three buffers, so the cache stays small.
2. **The hook's own context.** A GLES 3 context (GLES 2 where that is all the driver offers) on the game's `EGLDisplay`, which the hook learns from the `dpy` of the game's `eglSwapBuffers`. It is surfaceless (`EGL_KHR_surfaceless_context`) and shares nothing with the game's context. Before drawing, the hook saves the current context and surfaces (`eglGetCurrentContext`, `eglGetCurrentSurface(EGL_DRAW)` and `(EGL_READ)`), makes its own current, and restores them before returning. **No game GL state is touched,** and the shader's GLSL version does not depend on the version of the game's context.
3. **The passes.** The bundle runs (section 5): the game's texture in, intermediate targets in the picture's logical orientation (section 4), the last pass into scanout buffer *k*.
4. **The scanout buffers.** Three, at the game's mode size, in the format and modifier of the game's own framebuffer, so the plane the game uses always accepts them (AFBC on the ARC's Cluster0 included). They are allocated on the game's own GBM device, which the hook records at the game's `gbm_create_device` (a record-only interposer; no second Mesa screen is loaded). When the game destroys that device (`gbm_device_destroy`) or terminates its EGL display (`eglTerminate`), both also record-only, the hook frees the ring, its imports and its contexts first, while the device still exists, and rebuilds at the next flip. Where no GBM device was seen and the layout is linear, they are dumb buffers on the game's fd (CMA on H700 and S922X), as `overlay.md` 2A.3 does for the menu. The hook adds each with the real `drmModeAddFB2WithModifiers` and imports it as a render target (`glEGLImageTargetRenderbufferStorageOES`). Buffer *k* is reused three flips later, which is safe because SDL's KMSDRM back end and RetroArch's `drm_ctx` wait for the previous flip's event before the next flip *(guess for every game; SH1 checks it, and the hook can wait on a fence instead)*.
5. **Fencing.** The hook ends with `glFlush`. The game's draw and the shader pass are ordered by the dma-buf's implicit fences (Panfrost and Freedreno take the implicit dependencies of the buffers a job uses), and the KMS drivers wait for the scanout buffer's fence before showing it. **No CPU wait is added** *(guess: SH1 checks there is no tearing and no stale frame)*.
6. **The flip goes out with fb\_k**, the same flags and the same `user_data`, so the game gets the event it expects. The menu plane, when shown, is added exactly as in `overlay.md` 2A.4 (a): the converted atomic commit now carries fb\_k on the primary.
7. **If the substituted call fails** (a refusal the game's own buffer would not get), the hook issues the game's original call unchanged at once, so the game never sees the failure, and demotes this launch to path S2 (3.3), or to no shader. The reason is reported (section 11).

**What it costs.** The game's GPU work is unchanged. The shader pass reads the game's buffer once and writes fb\_k once, which is the least any post-process can do; the display then scans out fb\_k instead of the game's buffer, so scanout bandwidth is unchanged. On the CPU: two `eglMakeCurrent` calls and a few draw calls per frame *(guess: 0.1 to 0.3 ms on an A35; SH4 measures)*. Latency: the flip waits for the shader pass, so a frame whose game work plus shader work misses the vblank shows one refresh later. That is the frame-rate cost section 10 bounds.

**Compiling never blocks the game.** The hook compiles and links a bundle's programs on its own thread, in a second context shared with its per-frame context, and switches to the new chain at the first flip after it is linked. Until then the previous shader (or none) stays. A built-in compiles in milliseconds; a large custom preset can take seconds on a G31 *(guess)*. Mesa's on-disk shader cache is pointed at the device's storage (`MESA_SHADER_CACHE_DIR` in the game's environment) so a preset compiles once per device *(guess: Panfrost's disk cache on the shipped Mesa; SH5)*.

### 3.2 What was rejected

| Option | Verdict | Why |
|---|---|---|
| **Substitution at the flip (3.1)** | **Chosen** | No copy of the game's frame, no compositor, no work while off. Works for every game the hook reaches, on every family, whatever its GL context version |
| A compositor (the O7 Stage, or gamescope) | Rejected | OA-69 Q12: no compositor in the frame path |
| The game's own shader pipeline (RetroArch's `video_shader`, PPSSPP's post-shaders) | Not in v1 | It runs on the game's viewport at the core's size, not on the whole screen, so scanline size, curvature and vignette would follow the viewport, and the black bars and RetroArch's menu would not be shaded. Results differ from Android's unless the aspect ratio is Full, and only RetroArch has a general chain. It would save nothing: 3.1 already costs one pass. It stays possible later for a type and configuration whose output is proven identical (golden frames, SH3) |
| Drawing the shader into the game's back buffer at `eglSwapBuffers` (MangoHud's or ReShade's method) | **Fallback only** (path S2, 3.3) | It needs a copy of the back buffer first (the pass cannot read and write framebuffer 0 at once), runs in the game's context (its GLSL version, its state to save and restore), and costs one extra full-frame read and write |
| Redirecting the game's framebuffer 0 into an FBO by interposing GL | Rejected | It needs `glBindFramebuffer`, `glGetIntegerv`, `glReadPixels`, `glInvalidateFramebuffer` and more interposed, plus the EGL config's depth, stencil and MSAA rebuilt; fragile for unknown games, and no cheaper than 3.1 |
| A hook-owned GBM device or render-node context | Rejected | A second Mesa screen in every game (`overlay.md` 2A.3 rejects it for the same reason) |

### 3.3 Path S2: the pass at the game's swap (the fallback)

Used when S1 cannot run for a game: its framebuffer cannot be imported (no export, a modifier EGL refuses), no buffer the plane accepts can be allocated, or the substituted commit is refused.

- At the game's `eglSwapBuffers`, in the game's own context: copy framebuffer 0 into the hook's texture (`glBlitFramebuffer`, which also resolves MSAA), run the bundle with its last pass into framebuffer 0, restore every piece of GL state touched (as MangoHud does), then the real swap. The flip then passes through.
- The bundle must compile in the game's context's version: the built-ins carry GLSL ES 1.00 variants; a custom bundle that needs ES 3.00 in a GLES 2 game fails with `compile_fail` (section 11).
- Cost: one extra full-frame copy compared with S1.
- With the menu on path (c) (`overlay.md` 2A.4), the menu quad is drawn after the shader pass, so it stays unshaded.
- The pixel grid's passes (4:3 and 8:7 Cropped, Sharpen Pixels, a custom preset on Just Games) run here too, on the copy, in the game's context, with the same readback that never waits and the same worker (`DECISIONS.md` CU-GRID-1; `slang-global-shaders.md` 7.3.2). In a GLES 2 game only the grid's Pass C runs: the crops draw as Sharpen Pixels off (or its texel baseline), and nothing is detected (CU-GRID-2). Open: the shared detector `nano/shade/PixelGrid.c` lags nano-144's builds 49 and 50 (snap-back after toasts, lock re-checks, wide spans, nearest held at 2.5x; `slang-global-shaders.md` Q16).

### 3.4 Thimsy's SDL, for raw-GL windows it rotates on a plane

`overlay.md` 3.3 has Thimsy's SDL rotate raw-GL apps with a rotating plane where one is free (the ARC's Cluster0, Snapdragon pipes), or with its own rotated blit (copy (i)). Both already go through 3.1 unchanged: the hook sees SDL's flips or atomic commits, and allocates its buffers with SDL's format and modifier (AFBC for Cluster0). Only the rotation input differs (4.2). One fusion is worth taking: **under copy (i)**, SDL already draws the app's landscape FBO into its portrait surface each frame. With a shader on, SDL runs the shader as that blit (it links `libthimsy-shade` and asks the hook, through an exported `thimsy_plane_shade_owned()`, to leave its flips alone). The rotation blit and the shader pass become one pass, so copy (i) plus a shader costs what the shader alone costs. This is an optimisation, not a separate design; 3.1 is correct without it.

### 3.5 The overlay plane: the menu stays unshaded

- **Paths (a) and (b)** (`overlay.md` 2A.4): the menu plane sits above the primary, which now carries fb\_k. The display controller blends the unshaded menu over the shaded game.
- **Path (c)** (the menu drawn into the game's last pass): with a shader on, the menu quad is drawn into fb\_k after the shader's last pass (S1), or into framebuffer 0 after it (S2). Either way, unshaded.
- **Path (d)** (Nano's opaque frame replaces the paused game): the hook hands Nano the last **shaded** frame (fb\_k) as the frozen picture, so the picture under the scrim is what was on screen.
- **The pause gate** (`overlay.md` 2A.5) blocks the game before its swap, so no flip comes and no shader pass runs; the last shaded frame stays on the primary.
- **Live changes while paused.** Changing the type or a parameter in the Quick Menu while the game is gated (or has not flipped for 2 frame periods) must show at once, as it does on Android. The hook's thread re-runs the bundle on the game's last framebuffer (it still exists: the game owns it) into a free fb\_k, and puts it on the primary with a solo commit, the same blocking, event-free commit `overlay.md` 2A.4 uses for the menu. On path (d) it sends Nano the newly shaded frame instead. Re-shades are rate-limited to the menu's cap (30 Hz, 20 Hz on Mali-G31). The commit mutex of `overlay.md` 2A.4 also serialises the hook's context between the game's thread and its own.
- **Android shades its Quick Menu** (the composition post-process covers Nano's overlay layer). On Linux the menu is never shaded: a listed divergence (section 14, question Q1). It also keeps every menu readable under a shader that makes the picture unreadable, which is why the toggle exists.

### 3.6 Nano's home

On Android, Nano's menus are shaded too (HOTKEYS.md:27: "everywhere: Nano's menus, apps and games"). On Linux Nano draws straight to KMS (D4), so it applies the runner itself: `nano/platform/linux/display/DrmBuffersGbm.cpp` (Linux-only, B.8's contract) runs the same substitution at its own page flip, with Nano's rotation (`sDrmRotationDeg`) and its own store. No Android file changes. Nano's existing function + Select chord (`NanoMenuInput.cpp`:3135-3147) already flips the key, so the toggle works on the home with no new code. Question Q3 confirms the home is shaded.

## 4. Geometry: the picture, the panel and the rotation

### 4.1 Logical space, and the built-ins' panel space

The runner works in **logical space**: the picture as the user sees it, `W_l x H_l` (640x480 on the ARC-D, whose panel is 480x640), with logical row 0 at the top of the picture. The game's buffer is in panel orientation. The runner maps between them:

- the vertex stage draws one triangle over the target and passes `vLogical`, the logical pixel position, through a 2x3 affine;
- intermediate targets are in logical orientation;
- the source is sampled through `uOriginalFromLogical`, an affine from logical pixels to the game texture's coordinates, which carries the rotation, the flip between KMS's top-left origin and GL's bottom-left one, and the source size.

**The GammaOS built-ins compute in panel space, as Android's filters do** (SH0). Android runs them on the composed frame in the framebuffer's own orientation, with Skia's `p` the framebuffer pixel; only CRT Simple turns, by `defaultScanAngleDeg` (90 when the display is turned a quarter, else 0), so its scanlines stay horizontal to the user. LCD3x's grid, LCD's rows and stripes and Blur Fill's bands follow the panel. The ports keep that exactly: their vertex stage turns `vLogical` into `vPanel` through `uLogicalToPanel`, they sample the game through `uOriginalFromPanel`, and CRT Simple reads `uScanAngleDeg` (the shader's rotation 90 or 270 gives 90). Blur Fill's blur buffer is a logical-orientation intermediate, which the composite samples through `uLogicalFromPanel`; the blur is the same along both axes, so the result does not depend on the buffer's orientation. 4:3 and 8:7 Cropped work in logical space, as their Android kernel works on the game layer's own axes.

**Custom chains** cannot be rewritten to call `uLogicalToSource`, because RetroArch shaders sample `Source` with offsets of their own. So:

- on a landscape panel (rotation 0, most devices), pass 0 reads the game's texture directly;
- on a portrait panel, the runner inserts one derotation pass that copies the game's texture into a logical-orientation `Original` (folded into the Resolution Scale downscale when one is set, so it is free then);
- the last pass draws straight into the rotated fb\_k by rotating its vertex positions while `vTexCoord` stays logical. A last pass whose fragment code reads `gl_FragCoord` would see panel coordinates, so `thimsy-shaderc` detects that and makes the runner render it into a logical target followed by one rotated copy instead.

### 4.2 Where the rotation comes from

- **The panel's rotation** `R_panel` (0, 90, 180 or 270): every rotation in this document and in `shade_core.h` is the **clockwise** turn from the picture to the panel buffer. The session's value is not: `THIMSY_PANEL_ROTATION`, which the session puts in the game's environment, is its `--rotation <deg>` (`overlay.md` 4.4), the degrees it provisions into RetroArch's `video_rotation` (value / 90), and `video_rotation` turns the picture **counter-clockwise**. The hook converts in one place, `tp_panel_rotation`: `R_panel = (360 - THIMSY_PANEL_ROTATION) mod 360`. The anchor is the ARC-D: its device tree has `rotation = <90>`, which the panel-common binding defines as counter-clockwise, so the panel is mounted turned 90 degrees counter-clockwise and its native right edge is the top of the picture. The panel buffer is then the picture turned 90 degrees clockwise (`R_panel` 90), and the session passes 270 (`video_rotation = 3`) *(Z3 confirms on the device)*. `libthimsy-plane/tests/fixtures/panel_rotation.txt` holds this and the OGA-class case, read by the C and the Python tests. With the wrong sign the picture would still come back the right way up, but the shader's logical frame would be turned 180 degrees: LCD's subpixel order would reverse and every asymmetric effect would flip. On HDMI it is 0.
- **The plane's rotation** `R_plane`: 0 for legacy flips; for an atomic game, the `rotation` property it sets on its plane (Thimsy's SDL on the ARC's Cluster0, `overlay.md` 3.3).
- **The shader's rotation** is `R_panel - R_plane`. A game whose plane rotates hands the hook a buffer that is already logical, so the shader runs unrotated there.
- RetroArch's own `video_rotation`, composed with a core's rotation for vertical arcade games, is part of the game's picture. The shader shades the screen as the user sees it, as SurfaceFlinger does on Android.

### 4.3 The content rectangle and letterbox

- **Composition types never need it.** Android's post-process shades the whole composed frame, black bars included: scanline size is in display pixels, and curvature bends the whole screen. On Linux the pass shades the game's whole logical frame, so a letterboxed game looks as it does on Android.
- **4:3 and 8:7 Cropped** take the largest centred 4:3 area of the picture (4.4). On Android the picture is the game layer's buffer; for RetroArch, which draws into its window, that is the whole window (`4x3.window` is on by default for RetroArch, P:187446-187449). Every Linux game draws its picture into its whole frame, so the Linux picture is the game's whole logical frame: Android's window case, for every game.
- **Blur Fill** detects nothing either: it fills fixed bands along the screen's edges where the pixels are dark (4.5).
- **No detection runs for the composition types,** and no game reports its viewport to the hook. 4:3 and 8:7 Cropped with Sharpen Pixels on, and a custom preset on Just Games, find the emulator's pixel grid (OA-78, `slang-global-shaders.md` 7.3.2).

### 4.4 4:3 Cropped and 8:7 Cropped

- *Since nano-144 and CU-GRID (2026-12-08, written, uncompiled):* Android scales the frame about the display's centre by `gammaCropScale`'s factors (10/9 on both axes for 4:3 Cropped; for 8:7 Cropped, (10/9) m / A.width across and m / A.height down, m the display's shorter side and A its largest centred 4:3 area) and crops it to the display. The hook does the same on every path through the pixel grid's Pass C (`pg_crop_scale`, held to Android's own function by `make check-crop`): plain bilinear with Sharpen Pixels off, the default; the grid's sharp resampling with it on (OA-78). The bundles `4x3-cropped` and `8x7-cropped` are only the fallback where that pass cannot be built, and draw plain bilinear at the old projection's sizes (CU-GRID-3). The points below are the design before nano-144, kept for the record.
- `gammaCropProjection` (P:184444-184476) is ported to C unchanged, with Android's own cases as its tests: a picture within 5% of 4:3 is used whole; for 8:7 also one within 5% of 8:7; otherwise its largest centred 4:3 rectangle.
- The picture is `W_l x H_l`, and the "display" passed to it is the logical output size.
- The kernel was the same sharp bilinear (P:185139-185214): each source texel held flat and blended with its neighbour only across the display pixel on their shared edge; plain bilinear when the picture shrinks. Black fills the output around the projection. Retired by CU-GRID-3: Android's off is plain bilinear.
- **The projection size was the open point (question Q2), settled by nano-144's `gammaCropScale`, which is its output rule.** Android's function has fixed sizes: 800x600 (8:7: 800x720) below 1080 rows, 1600x1200 (1200x1080) from 1080 rows. Those suit the RG Cube's 720x720 panel and a 1080p TV, which on Linux are the RG CubeXX (H700, 720x720) and HDMI. On a 640x480 panel the same constants zoom the picture 1.25 times and cut 80 columns and 60 rows from each side. RetroArch's copies of these presets size the projection from the output instead (README.md:470-474: "10/9 of the output's largest 4:3 area"), which gives exactly Android's sizes on both Android outputs. The recommendation is that rule on every output, on both platforms.
- **`4x3.exclude`** (a comma-separated package list): the hook leaves the game alone when `sys.thimsy.game.package` is listed, as SurfaceFlinger does with its launched app (P:187452-187459). **`4x3.window.<package>`** set to false also leaves that package's game alone, because on Linux every game is in Android's window case (4.3).
- RetroArch's own menu, drawn in the same frame, is projected with the game, as on Android (the filters README, P:185095-185097).

### 4.5 Blur Fill

What `GammaBlurFill.cpp` does (SH0), ported exactly as four passes:

1. **The blur buffer.** The whole frame is resampled bilinearly into a buffer of `round(w * blurfill.res_scale)` by `round(h * res_scale)` (at least 1).
2. **The blur.** Android draws that through `SkImageFilters::Blur` with sigma `blurfill.sigma * blurfill.blur_scale`, in the buffer's pixels, edges clamped. Linux runs the same Gaussian as two 1-D passes reaching 3 sigma, with up to 32 bilinear taps a side; past 64 texels the taps spread over the 3 sigma. Skia reaches its Gaussian by its own internal rescaling, which is Skia's and not copied.
3. **The composite.** In fixed bands `blurfill.edge_px` wide along the screen's edges, each side's mask is 1 out to `blurfill.feather_px` (held to 0..edge_px) and falls to 0 at `edge_px` by a smoothstep. Orientation: `auto` takes the stronger of the left/right and top/bottom bands per pixel; `vertical` (also `pillar`, `v`) only left and right; `horizontal` (also `letterbox`, `h`) only top and bottom. Only dark pixels are filled: `1 - smoothstep(luma_threshold, luma_threshold + 0.05, luma)` with Rec. 709 weights. The pixel is mixed with the blur buffer sampled at its position clamped inward along the band's axis to `[edge_px, size - 1 - edge_px]`, by `mask * dark * blurfill.strength`.
4. Bright pixels and everything outside the bands are untouched; there is no rectangle and no hold, and `bp_grace_frames` has nothing to do with it (6.1).

So on a 4:3 panel a letterboxed GBA game's black bars, which lie within 160 pixels of the edge, are filled with the blurred picture's edge; on a 16:9 TV the 240-pixel pillars of a 4:3 game are filled only within `edge_px` of the screen's edge, as on Android. Android still labels it experimental (P:190357-190372); so does Linux.

### 4.6 HDMI

Docked on a TV (OA-69 Q10), the game renders at the TV's mode with rotation 0, and the shader runs at that size: the `>= 1080` sizes for the crops, scanline sizes in TV pixels, as Android shades a docked TV (every output runs `drawLayers`). Mirroring is out of scope (D-2), so Android's mirror replay does not apply.

## 5. The shaders in GLSL ES

### 5.1 The runner: `libthimsy-shade`

- **Language and licence:** C11 (it is linked into the hook, which must not bring in libstdc++, `overlay.md` 10), MIT. Built for aarch64 and armhf. It includes the shared model `nano/shade/GlobalShaderModel.h` (C11 that also compiles as C++, Apache-2.0 OR MIT), which holds the types, the parameters and their parse rules, the option lists, the parameter files and the status values for Nano and the runner alike.
- **What it runs:** a **bundle**, never a preset. A bundle is a directory, published by an atomic rename, holding:
  - `manifest`: one line per item. `pass <n>` with its scale type and factors, filter, wrap, mipmap, float or sRGB target, alias and frame-count modulus; `param <id> <key or file> <default> <min> <max> <step>`; `lut <name> <file> <w> <h> <filter> <wrap> <mipmap>`; `history <depth>`; `feedback <pass>`; `needs <es100|es300|es310>`; `fragcoord-last` (4.1);
  - each pass's vertex and fragment source, in a GLSL ES 1.00 variant, a GLSL ES 3.00 variant, or both;
  - each LUT as raw RGBA8, already decoded, so the runner needs no image decoder.
- **Its core is pure C with an injected clock**, tested on the host: the manifest reader, the pass graph and target sizes for every scale type, the history ring, frame-count moduli, parameter clamping, the logical-space affines for all four rotations, `gammaCropProjection` with Android's cases, the store reader (6.2) and the status machine (11).
- **Its GL shell:** contexts, EGLImage import, targets, uniforms and the compile thread. *Since SHADE-CHAIN (2026-12-08, written, uncompiled): the runner itself is the shared `nano/shade/gl/ShadeGlRunner.c` (Apache-2.0 OR MIT), driven by the shared planner `nano/shade/ShadeChainPlan.h`, and runs bundle formats 1 and 2 (`slang-global-shaders.md` 5.6, 7.1); `src/gl/runner.c` is Linux's adapter and compiles it in. The manifest is read by the shared `nano/shade/ShadeBundle.h` (DECISIONS.md CU-SHADE-CHAIN).*
- **The built-in shaders are bundles too,** shipped as data in a `thimsy-shaders` package (`/usr/share/thimsy/shaders/builtin/<type>/`), each with its own licence header. They are not compiled into the hook. That keeps the shader bodies' licences separate from the MIT runner (the four GammaOS ports are Apache-2.0, section 0), and lets a built-in be fixed without rebuilding the hook. A built-in manifest names its type (`builtin <type>`) and the runner binds that type's parameters from the shared model, so no bundle lists them.
- **The GLSL versions.** Panfrost offers GLES 3.1 on Bifrost (G31, G52) and later on Valhall (G610) *(guess: the shipped Mesa's version; SH checks record it)*, and Freedreno offers GLES 3.2 on Adreno. The hook's own context is GLES 3 wherever the driver has it, so every bundle may use ES 3.00 there. The built-ins are written in GLSL ES 1.00 as well, for path S2 in a GLES 2 game's context and for any GLES 2-only driver.

### 5.2 The built-in types

Ranges, steps and defaults of the sliders are the shared model's (`nano/shade/GlobalShaderParams.inc`), which mirror ShaderControl and which Nano's Parameters menu shows. How a stored value is read is the filter's own, also in the model (`gs_param_parse`): unset or empty gives the default (`GetProperty`'s default); text with no number gives 0 for CRT Simple, LCD3x and LCD, whose filters use `atof`, and the default for Blur Fill, whose filter checks `strtof`'s end; then the filter's clamp, which is not always the slider's (`scan_px` only from below, `curv` not at all, LCD3x's values from 1 up, LCD's `gap_px` to 0.45). Booleans are `GetBoolProperty`'s (`1`, `y`, `yes`, `on`, `true`). Nano shows the value the screen renders.

| Type (aliases) | Keys (`persist.gammaos.shader.` + key: default) | Pass structure (exact ports of the GammaOS filter, SH0) |
|---|---|---|
| `crt-simple` (the default) | `crt-simple.scan_px` 4, `.scan_strength` 0.40, `.curv` 0.03, `.vignette` 0.01, `.edge_soft_px` 4, `.blur_intensity` 0; `.half_res` false (Settings tree only); `shader.fast` false (no menu) | One pass in panel pixels: a hard-step scanline every `scan_px` (`mix(1 - strength, 1, step(0.5, fract(coord / scan_px)))`, the coordinate turned by `defaultScanAngleDeg`); the source sampled through an aspect-corrected barrel warp (`k = 1 + curv * r2`); a 9-tap blur of radius `blur_intensity * 3 * max(1, min(w, h) / 480)`; vignette `1 - vignette * smoothstep(0.6, 1, r2)`; an edge fade over `edge_soft_px` on the warped point. `shader.fast` drops curvature, vignette, edge and blur. Nearest sampling |
| `lcd3x` | `lcd3x.brighten_scanlines` 4, `.brighten_lcd` 4, `.grid_px_x` 4, `.grid_px_y` 4; `.half_res` false | One pass in panel pixels: `y = (bs + sin(2 pi p.y / grid_y)) / (bs + 1)`, columns `(bl + (cos, -cos, cos)(2 pi p.x / grid_x)) / (bl + 1)` (GammaOS's phases, not upstream lcd3x's thirds). Nearest |
| `lcd-shader` (`lcd_shader`, `lcdshader`) | `lcd.response_time` 0, `.scan_strength` 0.20, `.subpixel_strength` 0.40, `.gap_strength` 0.10, `.gap_px` 0.05; `.scan_phase` 0 (no menu); `.half_res` false | One pass in panel pixels: every other panel row darkened by `scan_strength` (`scan_phase` picks which), one panel column each for R, G and B with the others at `1 - subpixel_strength`, and the gap term, which is always 1 at a pixel centre. Android's "previous frame" is the current one (`apply()` stores the frame before it reads it), so `response_time` and `lcd.reset_history` change nothing on Android, and the port copies that (question Q6). Nearest |
| `blur-fill` (`blurfill`, `blur_fill`) | `blurfill.sigma` 12, `.blur_scale` 1, `.edge_px` 160, `.feather_px` 40, `.strength` 1, `.res_scale` 0.5, `.luma_threshold` 0.06, `.orientation` auto | The four passes of 4.5. Bilinear |
| `4x3-cropped`, `8x7-cropped` | none | The fallback only (CU-GRID-3): one pass, plain bilinear at the runner's projection (4.4); the hook draws the crops through the pixel grid's Pass C at `gammaCropScale` |

`half_res` (all three) snapshots the frame to `(w/2, h/2)` with nearest sampling and samples it nearest with a local matrix of 2, so the effect runs at full resolution over a pixel-doubled source; the ports reproduce the sampling without the copy. `lcd` alone is not an alias: SurfaceFlinger's dispatch sends it to CRT Simple, which draws nothing for a type other than `crt-simple`, so the plain picture shows; the same holds for any unknown type, and Nano now shows such a type unstarred with nothing to configure.

**Settled in SH0.** The key prefixes are `lcd.*` and `blurfill.*` (what Nano writes); the README's are stale, and there is no Android bug. `shader.bp_grace_frames` is not a shader parameter (6.1).

### 5.3 The custom engines

| Type | Android engine | Linux |
|---|---|---|
| `custom-gl` (Custom (GLSL)) | GLES `.glslp`: up to 8 passes, no sRGB, no history, no feedback | `.glslp` through `thimsy-shaderc`, with no pass limit and every feature below |
| `custom-vk` (Custom (Vulkan)) | Vulkan `.slangp`: history, feedback, LUTs, float and sRGB targets | `.slangp` compiled to SPIR-V and translated to GLSL ES 3.00 or 3.10. PanVK runs on Bifrost only for a program that opts in (DECISIONS.md CU-GPU-LINUX-4), so Vulkan is not used on any family, Turnip's Snapdragons included, for one code path |
| `custom` (the SkSL engine; not in Nano's list, offered by ShaderControl) | `.slangp` translated to SkSL; history and feedback faked | the same path as `custom-vk`: Linux has no Skia, and real history beats a faked one |

**`thimsy-shaderc`** (new, C++17, Apache-2.0 OR MIT; links glslang and SPIRV-Cross, as RetroArch's slang support does). *Written 2026-12-08, uncompiled (CU-SHADERC): shared code in `nano/shaderc/`, licensed Apache-2.0 OR MIT, writing bundle format 2 (`slang-global-shaders.md` 4 and 5); the session's runner is SHADER-CUSTOM's:*

- **Input:** the preset path in `persist.gammaos.shader.custom.preset`, `.glslp` or `.slangp`, with its `#include`s, `#reference`s, textures and parameter overrides, read in place.
- **`.glslp`:** RetroArch's GLSL format. Each `.glsl` holds both stages behind `#if defined(VERTEX)` and `#if defined(FRAGMENT)`. shaderc emits each stage with its define and a `#version 100` or `#version 300 es` header, chosen by the version the source asks for, plus precision statements: what RetroArch's own GLES driver does.
- **`.slangp`:** glslang compiles each pass to SPIR-V; reflection maps the uniform block and push constants (`MVP`, `OutputSize`, `SourceSize`, `OriginalSize`, `FinalViewportSize`, `FrameCount`, `FrameDirection`, `Rotation`, the parameters, the alias sizes) to plain uniforms; SPIRV-Cross writes GLSL ES with the blocks flattened and the samplers named for the manifest's bindings, as RetroArch's GL core driver does.
- **The preset features, all of them** (TODO.md:37): per-pass `scale_type` (`source`, `viewport`, `absolute`) and scale, `filter_linear`, `wrap_mode`, `mipmap_input`, `float_framebuffer` (RGBA16F where `EXT_color_buffer_half_float` or `EXT_color_buffer_float` allows it, else RGBA8 with a warning in the status reason), `srgb_framebuffer` (`GL_SRGB8_ALPHA8`, ES 3), `alias`, `frame_count_mod`, LUTs (PNG decoded by shaderc), `OriginalHistory#`, `PassOutput#`, `PassFeedback#` and `#pragma parameter`. `viewport` means the logical output (Android: the display's output surface). `FrameDirection` is always 1 and `Rotation` 0, since the chain runs in logical space.
- **`custom.res_scale`** (the GL chain's `parseResScale`, `gs_res_scale_parse` in the shared model): `3/4`, `1/2`, `1/3`, `1/4`, `1/5`, `1/6`, `1/8` and their decimals; `full` and anything else are 1. `auto` (or unset) applies only to a low-resolution preset, whose type and path, lower-cased, contain one of `crt`, `scanline`, `aperture`, `lottes`, `geom`, `easymode`, `royale`, `ntsc`, `slotmask`, `dotmask`, `trinitron`, `hyllian`, `zfast`, `phosphor`, `handheld`, `lcd`, `dot-matrix`, `gameboy`, `dmg`, `gba`, `gbc`: the base height is `min(384, round(H * f))` with `f` 0.5 up to 480 lines, 0.25 from 1080, linear between; every other preset stays at full resolution. The SkSL engine defaults to `full` and accepts only 3/4, 1/2, 1/4 and 1/3; the Vulkan chain ignores the key. Linux follows the GL chain's rule for every custom type, with the Vulkan chain's `cyclon` and `consumer` in the list (`scp_original_plan` in `nano/shade/ShadeChainPlan.h`, applied by the shared runner). Whole Screen only. The passes keep the sizes the whole picture gives them. A picked value costs one draw of the smaller picture per frame. `auto` never adds one: on an upright panel the preset samples the game's frame itself and is only told the smaller size; where a copy is made anyway (a turned panel, a scaled plane, history) the copy is smaller and cheaper than the full one.
- **`custom.scanline_density`** (`computeEffectHeight`, `gs_effect_height`): for a low-resolution preset the chain is told a source height of `round(out_h / period)`, the period 4.5 for `fine`, 8 for `coarse`, 6 otherwise, held to 64..384, and a width in proportion; `off` tells the real size. The GL chain uses the logical view height, the Vulkan chain the destination height (and adds `cyclon` and `consumer` to its low-resolution list). Linux uses the logical view height. It is a number the shader is given, so it costs nothing.
- **The pass limit:** the GL chain refuses more than 8 passes (`passes:<n>/8`); the Vulkan and SkSL engines have none. Linux refuses by its memory budget instead (`passes:<n>`, 10.1), a listed divergence.
- **The parameter contract, unchanged.** shaderc writes `GammaShader/.shader_param_meta` (lines of `id|desc|initial|min|max|step`) **first**, from the `#pragma parameter` lines found while preprocessing and before any compile, so Nano's 4 s meta poll after a preset is picked (PS3:12099-12115) sees it in time. The hook reads `GammaShader/.shader_params` (`id=value`, written by Nano by atomic rename) through inotify on the directory, so Android's 1 s uncertainty window (P:184959-184985) is not needed. Values apply live, as uniforms.
- **The cache.** Bundles go in the device's own storage, `/storage/.cache/thimsy/shaders/<hash>/`, keyed by the preset's path and the size and modification time of every file it pulls in; the eight most recently used are kept *(guess at the path and count)*. shaderc rebuilds when any of those changes.
- **Who runs it.** `thimsy-session`, the one process up both on the home and during games, watches `persist.gammaos.shader.enable`, `.type` and `.custom.preset`. When a custom type is on and no fresh bundle exists, it runs shaderc as user `nano` in its own cgroup, with a memory limit (glslang can take tens of MB; 1 GB devices, `overlay.md` 7.4). It then publishes `sys.thimsy.shader.bundle` (the bundle's path) or the failure (11). The session never parses a shader itself. The folder `/data/media/0/GammaShader` is Nano's path on both platforms; on Linux it resolves through the path links (`tools/nano-tree/path-roots.json`).
- **If the preset's folder was Android's** (`/data/data/com.retroarch.aarch64/shaders`, `/data/media/0/RetroArch/config`; PS3:11552-11557), the same paths resolve on Linux through the path links, so a value copied from Android works where the same files exist. What the RetroArch root holds on Linux depends on Q-19 (question 38: no shader pack is packaged yet); question Q4.

## 6. Settings and keys shared with Android

### 6.1 Every key

| Key | Values (as on Android) | Linux reader | Note |
|---|---|---|---|
| `persist.gammaos.shader.enable` | `0` / `1` | the hook, Nano (home) | flipped by function + Select (8) |
| `persist.gammaos.shader.type` | the 10 types and the aliases (section 2); unset means `crt-simple` | the hook, Nano | |
| `persist.gammaos.shader.<built-in>.*` (22 sliders, `lcd.scan_phase`, `blurfill.orientation`, three `half_res`) | the shared model's rows | the runner | each read as its filter reads it (5.2) |
| `persist.gammaos.shader.fast` | `0` / `1` | the runner | CRT Simple without curvature, vignette, edge and blur |
| `persist.gammaos.shader.bp_grace_frames` | a frame count, default 6 | nobody | SurfaceFlinger's GPU backpressure window after the shader is turned off (`SurfaceFlinger.cpp` about 2775-2894); no meaning without SurfaceFlinger. Linux's settings dispatcher leaves it out of the shader keys, so the Settings tree's BP Grace Frames row is hidden there (CU-REG-NANO; `FEATURE-GAPS.md` Q-15) |
| `persist.gammaos.shader.test_overlay` | `0` / `1` | the runner | Android's debug overlay: while a shader is on, the picture times 50% grey (128/255) instead of the shader. Ported in SHADE-CHAIN (written, uncompiled; CU-SHADE-CHAIN-7). Android's code multiplies the destination surface's earlier contents; Linux multiplies the game's picture (PARITY.md PA-180) |
| `persist.gammaos.shader.lcd.reset_history` | `0` / `1` | not read | empties LCD's previous-frame store, which changes nothing (5.2) |
| `persist.gammaos.shader.orient` | `auto`, `0`, `90`, `180`, `270`, `flipv`, `fliph`, `transpose`, `antitranspose` | thimsy-shaderc (SH3) | the GL chain's override of the display orientation for custom presets |
| `persist.gammaos.shader.custom.preset` | a path, or the path of a file that holds it | session (shaderc) | A property holds 91 bytes. A longer path is the one line of `GammaShader/.params/<name>.path`, and the value names that file (`gs_preset_value_is_file`, `presetValueFor` and `presetPathOf`; owner decision 2026-12-23). Values stored before are paths and are read as before. On Android Nano stores such a value only where SurfaceFlinger says that it reads it (`sys.gammaos.shader.preset_files`) |
| `persist.gammaos.shader.custom.res_scale`, `.scanline_density` | as 5.3 | the hook and the runner | Whole Screen only |
| `persist.gammaos.shader.crop.reconstruct` | `off` (default) / `on` (`auto` is read as `on`) | the hook (`gs_reconstruct_parse`) | Sharpen Pixels under 4:3 and 8:7 Cropped (nano-144, OA-78: off by default). Class M, ini `device.*.shader.crop.reconstruct` (W34-2); its options are `gs_reconstruct_options` in the shared model. On, the hook finds the pixel grid with the shared detector `nano/shade/PixelGrid.h` and resamples as Android does (`slang-global-shaders.md` 7.3.2; W37-shade). Off, no detection runs and the hook draws the crop with plain bilinear at `gammaCropScale`'s size, as Android (Pass C alone; W37-shade-2), on paths S1 and S2 and under GLES 2 (CU-GRID-1 to CU-GRID-3). Under GLES 2 On draws the texel baseline: nothing is detected there (CU-GRID-2). Grids from 1.1 texels per pixel lock as on Android (nano-144 3ba12d96, PIXGRID-15). Not yet as on Android since builds 49 and 50 (open: `slang-global-shaders.md` Q16) |
| `persist.gammaos.shader.custom.target` | `""` (the preset's own choice, default), `surface`, `composition` | shaderc and the hook (`gs_custom_target_parse`) | Apply To for a custom preset (nano-144, `slang-global-shaders.md` 3.6). Class M, ini `device.*.shader.custom.target` (W34-2); options `gs_custom_target_options`. The hook runs a preset on Just Games on the game's native pixels (W37-shade); Preset's Choice reads as Just Games until bundles carry the preset's own target (W37-shade-1). No custom preset runs on Linux before `thimsy-shaderc` (SH3) |
| `persist.gammaos.shader.custom.crop` | `none` (default), `4x3`, `8x7` | the hook (`gs_custom_crop_parse`) | Shape for a custom preset on the game's own pixels (nano-144): Android's `gammaCropScale` crop. Class M, ini `device.*.shader.custom.crop` (W34-2); options `gs_custom_crop_options`. Applied to the native view (W37-shade) |
| `persist.gammaos.shader.crop.debug` | `0` / `1` | the hook | logs each lock change of the pixel grid to the game's stderr (`pg_format_state`). Android also publishes it in `sys.gammaos.shader.crop.state`; on Linux the hook sends it on overlay.sock as a `grid` line at each lock change (PLANE-DISPLAY, written, uncompiled, CU-PLANE-DISPLAY-6), and `nano --overlay` publishes it from that line (written, uncompiled, CU-OVERLAY-NANO-7; W37-shade-6) |
| `persist.gammaos.shader.crop.border` | `on` (default) / `off` | the hook (`gs_border_parse`) | whether the pixel grid is read from the border ring an emulator's Thimsy shader draws (`slang-global-shaders.md` 7.3.2; CU-BORDER59-5 to -8). It matters only where a grid is looked for: Sharpen Pixels on, or a custom preset on Just Games. Off, the grid is always detected in the picture. Class D; no menu row, as on Android |
| `persist.gammaos.shader.4x3.exclude`, `4x3.window.<package>` | as 4.4 | the hook | matched against `sys.thimsy.game.package` |
| `sys.gammaos.nano.app_launched` | `0` / `1` | the hook | 4:3 and 8:7 Cropped act only while it is 1, as Android's `thimsySurfaceFilterTarget` requires. The Linux launcher sets it at a launch and the session clears it when the game ends, so inside a game it is 1 |
| `persist.gammaos.shader.debug` | `0` / `1` | the runner | dumps each pass's final GLSL as `/tmp/thimsy-shader-debug/pass<N>.<vert or frag>.glsl`, not beside the bundle: the built-in bundles are on the read-only image. Linux only; Android logs instead |
| `sys.gammaos.shader.status` | `ok`, `passes:N`, `parse_fail`, `compile_fail` | Nano's Custom Shader row | written by the overlay from the hook's report during a game, by Nano on the home, by the session for shaderc's failures |
| `sys.gammaos.renderengine.active` | `gl` | Nano | Android also has `vk`; Linux always runs GLES. Written by the overlay's status mirror with `sys.gammaos.shader.status` (SH4; written, uncompiled, CU-OVERLAY-NANO-7): `gl` once the hook reports a shader state during a game; unset on the home |
| `sys.thimsy.shader.bundle` (new, Linux only) | a bundle path | the hook, Nano | written by the session |
| `sys.thimsy.shader.reason` (new, Linux only) | free text | logs, Game Settings | why a shader is not running (11) |
| `GammaShader/.shader_param_meta`, `.shader_params` | as Android | Nano, the hook | 5.3 |

No key gets a Linux-only name or value. The legacy Settings tree's default for `shader.type` (`""`, `NanoMenuSettingsTree.cpp`:379-380) against SurfaceFlinger's `crt-simple` is kept as it is on Android: an empty type means `crt-simple` to the runner too.

### 6.2 How the hook reads them

**The hook reads the store's files itself,** so the shader keeps working, and the toggle keeps turning it off, if `nano --overlay` has crashed or is not running (`overlay.md` 8). The store's formats are fixed by `IMPLEMENTATION.md` B.3:

- `persist.*` keys come from `/storage/.config/thimsy/persist.props`: sorted `key=value` lines with `\n` and `\\` escapes, replaced by rename. A game may not open that file or the run folder below: the session copies the keys the runner reads to `/run/thimsy/game` and points the game there (ROOT-ORDERS-3).
- `sys.*` keys come from `/run/thimsy/props/<key>`, one file per key.
- A small C reader in the runner's core parses only these: keys starting `persist.gammaos.shader.`, `sys.thimsy.shader.`, `sys.thimsy.game.package` and `sys.gammaos.nano.app_launched`. **It never keeps any other line**: `persist.props` also holds the user's scraper account (B.3, "Secrets").
- inotify on the two directories and on `GammaShader/`, on the hook's own thread, picks up changes. Only events naming a file the runner reads (`persist.props`, the three `sys.*` keys of `ts_store_sys_keys`, `.shader_params`) re-read the store; other `sys.*` writes and the store's temp files are ignored, and the thread sleeps with no timeout while nothing is due. A change applies at the next game flip, or at once by a re-shade while the game is gated (3.5).
- A host test has libthimsy write a store and the C reader read it back, so the two cannot drift: `libthimsy/tests/shade_store_test.cpp` (escapes, the 91-byte limit, empty values, the scraper account never kept, the `sys.*` keys through `store_io` with `THIMSY_RUN_DIR`). The host scenarios `global_shaders.jsonl` and `global_shaders_linux.jsonl` drive Nano's menu and check what the runner reads (`expect_shader`, through `thimsy-shade-settings`).

The hook writes no key. It reports `shader <status> <reason>` to the overlay on `overlay.sock` (a new message in `overlay.md` 2A.3), and the overlay writes `sys.gammaos.shader.status` and `sys.thimsy.shader.reason`.

### 6.3 `tools/nano-tree/prefs.json`

Its shader rows are class A ("android-only... may make it portable to Linux later", :465-497). With OA-70 they apply on Linux, and their type errors get fixed in the same step: `crt-simple.blur_intensity`, `.edge_soft_px`, `.scan_px` and `lcd.response_time` are typed `int` but are fractional. The recommended classes (`portable_settings_plan.md` 1): **M** (portable per model) for `enable`, `type` and the built-in parameters, since a good scanline size depends on the screen; **D** (device) for `custom.preset`, `4x3.window.*` and `debug`. Step W26 made these edits: the rows are M with `device.*.shader.*` ini names, `custom.preset`, `4x3.exclude`, `4x3.window.*` and `debug` are D (the last three as manual rows, since the readers build those keys from parts), and the four fractional keys are `float`; the `portable_settings_plan.md` row follows.

## 7. The Nano rows on Linux

| Row | Android | Linux v1 |
|---|---|---|
| Quick Menu > Global Shaders (PS3:1901), hidden when the `gammashader` QS tile is hidden (`persist.gammaos.qs.blacklist`) | submenu: the types (active starred), Custom Shader browser, Resolution Scale, Scanline Density, Parameters, Reset to Defaults (PS3:11800-11878) | **the same rows, on the home and over a game.** No row changes: each writes the same keys, and the runner picks them up |
| The disclaimer before a custom type (PS3:11883-11914) | accept to apply | the same. Its text still says "hold Select first, then press Power", the removed chord. It should say function + Select on both platforms (an Android text fix in every i18n file, flagged for `nano-144`). "The shader engine marked with a star" refers to ShaderControl; on Linux there is one engine |
| Custom Shader row status (PS3:10600-10620) | "Incompatible (...)" for `custom-gl` only, because only the GL chain publishes | on Linux the status is authoritative for every custom type, so the row shows it for all three, gated by `Cap::ShaderStatusEveryCustomType`. A behaviour difference with a real limit (Android's Vulkan chain and SkSL engine do not publish the status, and the fork does not edit the renderengine), listed in `FEATURE-GAPS.md` Q-15; question Q8 recommends parity by having those two engines publish it on `nano-144` |
| The preset browser's roots (PS3:11552-11557) | `GammaShader`, RetroArch's shaders, RetroArch's config | the same three paths through the path links; what they hold depends on question Q4 |
| Toolbox > CRT Shader (`NanoMenuPS3Data.h`:410, binding PS3:9953) | On/Off of `enable` | the same, behind `Cap::GlobalShaders` |
| Settings tree categories (`NanoMenuSettingsTree.cpp`:375-451) | free-text rows | the same, behind `Cap::GlobalShaders`; Custom Preset and Custom Res Scale also behind `Cap::CustomShaders` |
| Video player's Global Shaders button (`NanoMenuVideo.cpp`:4242-4622) | apply a type while a video plays | with the video player, which is later (A75, row M-3); the home's shading (3.6) covers Nano's video playback once it exists |
| Control Centre Shader tile (`NanoControlCenter.cpp`:410-428, 1654-1658) | dual-screen bottom screen | not applicable (single-screen targets, Q-7, D-7) |
| SystemUI QS tile, ShaderControl app | Android | not applicable; the Quick Menu's rows cover them |

Each platform answers the Caps in its own implementation (OA-4), as every `Cap` of W6-caps: `Platform::has()` asks the platform's `nanoplat::Capabilities`. The firmware's (`platform/firmware/Capabilities.cpp`) gives Android's answers (true, but `ShaderStatusEveryCustomType` false), Linux's (`platform/linux/Capabilities.cpp`) its own, and the host's (`platform/host/FakeCapabilities.cpp`) the firmware's unless the host config's `caps` answers otherwise, by the Caps' enumerator names (a scenario can boot with Linux's shader answers, `"caps": "linux"`). On Linux the settings dispatcher supports the shader keys (`persist.gammaos.shader.*`) under the same condition as `Cap::GlobalShaders` (`platform/linux/Settings.cpp`), so the Settings tree's rows and Toolbox > CRT Shader, bound to those keys, show with it.

**`Cap::GlobalShaders`** (new): false on Linux until the runner and the hook ship, so the rows stay hidden rather than store-only (OA-4 R3/R4); then true in the home and the overlay processes. Android is always true. It gates the Quick Menu row, Toolbox > CRT Shader and the Settings tree's five shader categories alike.

**`Cap::CustomShaders`** (new): whether the custom engines run. False on Linux until `thimsy-shaderc` and the session's compile runner ship (SH3): until then nothing publishes `sys.thimsy.shader.bundle` and the hook refuses every custom type, so Custom (Vulkan), Custom (GLSL) and their rows (the browser, Resolution Scale, Scanline Density, Parameters) and the tree's Custom Preset and Custom Res Scale rows are hidden. Android is always true. The video player's own shader list (`NanoMenuVideo.cpp`:4263) is not gated: the video player is later on Linux (A75).

## 8. The toggle chord

The Android behaviour (HOTKEYS.md:27, 66, 87, 206, 387): function + Select flips `persist.gammaos.shader.enable` and keeps the type (CRT Simple if none was ever chosen), everywhere. It acts on the press, is not a Start + Select chord, works even with the function button given back to apps, and becomes Back + Select on devices whose function key is Back.

| Where | Who | Behaviour |
|---|---|---|
| **A game runs, menu hidden** | padd's hotkey layer (`overlay.md` 5.2) | On Select's press while the function button is physically held, padd flips the key on a worker thread (a `persist` write waits for an fsync; Nano and PhoneWindowManager also keep it off their input threads, `NanoMenuInput.cpp`:3143-3145, P:181301-181306). Select is withheld from the game, like every chord button. The function button's tap no longer opens the Quick Menu on that release |
| **A game runs, menu shown** | padd | The same. This is the one chord padd acts on while intercept is on (`overlay.md` 5.3 otherwise passes "hotkey + any button" to the overlay as a plain press), because Android's Nano also toggles over its own menu, and an unreadable shader must be escapable from anywhere. Select's press is not passed to the overlay |
| **Home** | Nano, `NanoMenuInput.cpp`:3135-3147 | unchanged; padd withholds nothing on the home |
| **Devices without a function button** | padd's `fallback: back` profile | Back + Select, as on Android (HOTKEYS.md:383-387). With Start + Select as the hotkey combo (such a device's default only without stick clicks) Select is held already, so it has no shader chord, as on Android *(guess: HOTKEYS.md does not say so outright)* |
| **The function button given back to the game** (if Linux gets that Toolbox setting) | padd | Select still toggles, as on Android (HOTKEYS.md:66) |

A game the hook cannot reach (`overlay.md` 4.5) still has its key flipped, but nothing shows (section 14). `docs/linux/controls.md` row P-22 says the same: "Toggles the global shader, as on Android".

## 9. The Quick Menu over a game

- **The row** is shown over a game (`overlay.md` 9.1, revised with this document) whenever `Cap::GlobalShaders` is true and the tile is not blacklisted.
- **The game is paused under the Quick Menu** (OA-69 Q4), so every choice in the submenu is applied by the hook's re-shade of the last frame (3.5), at once and live as a slider moves, at the menu's cap. The user sees the new shader behind the scrim, as on Android.
- **The browser** lists files over a game as on the home. Picking a preset starts shaderc in the session (5.3); the meta file appears within about 100 ms and the Parameters rows fill as on Android. The compiled chain takes over when it is linked (3.1).
- **The menu itself stays unshaded** (3.5).
- **Closing the menu** lifts the gate, and the game's next flip is shaded with the current settings.

## 10. Cost

### 10.1 Targets

Measured as `overlay.md` 12 measures GPU cost: Panfrost's per-process engine time from `/proc/<pid>/fdinfo` (the hook's context is in the game's process, so the shader's share is the difference against the same game with the shader off), the GPU devfreq load and the current drawn. All figures are targets for the defaults *(guesses until SH4)*:

| Family (GPU) | Output | Built-in composition types (CRT, LCD, LCD3x) | Blur Fill (bars present) | 4:3 / 8:7 Cropped |
|---|---|---|---|---|
| RK3326 (Mali-G31 MP2) | 480x320, 640x480, 854x480 | 2.0 ms | 3.0 ms | 1.0 ms |
| H700 (Mali-G31 MP2) | 640x480, 720x480, 720x720 | 2.0 ms | 3.0 ms | 1.0 ms |
| RK3566 (Mali-G52 2EE MP2): ARC, RGxx3 | 640x480 | 1.0 ms | 1.5 ms | 0.5 ms |
| RK3566 docked | 1920x1080 | 4.0 ms | 6.0 ms | 1.5 ms |
| S922X (Mali-G52 MP6) | 854x480 | 1.0 ms | 1.5 ms | 0.5 ms |
| RK3588, RK3576 (later) | panel; 1080p | 1.0 ms; 2.5 ms | 1.5 ms; 4.0 ms | 0.5 ms; 1.0 ms |
| Snapdragon (Adreno 650 and later; later) | 1080x1920 | 1.5 ms | 2.0 ms | 0.5 ms |

- **Frame rate:** a game that holds full speed with the shader off holds it with each built-in on at its defaults, except where the game already keeps the GPU above about 85 % busy (N64 and PSP on RK3326 and H700). Those are measured and listed, not hidden.
- **CPU:** under 0.3 ms per frame for the hook's context switches and draw calls on an A35.
- **Memory:** three scanout buffers (3 x 1.2 MB at 640x480 ARGB; CMA on H700 and S922X, beside the menu's buffers, `overlay.md` 7.4), plus each chain's targets: Blur Fill about 1 MB at 640x480; a custom chain its own sum, capped by a per-device budget (32 MB on 1 GB devices *(guess)*), above which the chain is refused with `passes:N`.
- **Off:** zero, as `overlay.md` 7.1's hidden-hook targets require (SH4 repeats Z6's check with the shader off).
- **Custom presets** have no target. Their cost is measured on the list in SH5 and published as a compatibility list, as the README does for the SkSL chain (TODO.md:44). Resolution Scale is the user's control.
- **Performance Mode** is not coupled to shaders on Android, and is not on Linux.

### 10.2 What makes it cheap

- No copy of the game's frame (3.1); scanout bandwidth unchanged.
- No readback and no CPU wait (Thimsy already removed Android's, P:184714-184720, P:184813-184911; the Linux runner never adds one).
- Blur Fill scissored to the bars (4.5); the cropped types are one cheap pass.
- On portrait panels, built-ins need no derotation pass (4.1); copy (i) fuses with the shader in Thimsy's SDL (3.4).
- Nothing is allocated, compiled or woken while the shader is off.

## 11. Failure handling

The rule: **a shader that cannot run falls back to no shader, the game never sees an error it would not have got, and the user can see why.**

| Failure | What happens | Reported |
|---|---|---|
| shaderc cannot parse the preset (a missing file, a bad line) | no bundle; the game runs unshaded | `parse_fail`; Nano's row shows "Incompatible (invalid preset)" |
| A pass does not compile or link (in shaderc's glslang step, or in the driver) | the previous chain stays if one was running, else none | `compile_fail`; "Incompatible (unsupported)"; the driver's log in `sys.thimsy.shader.reason` and the launch log |
| The chain's targets exceed the device's budget | refused | `passes:N` ("Incompatible (too many passes)") |
| A float or sRGB target the driver lacks | that pass falls back to RGBA8 | `ok`, with the reason noted |
| S1 cannot import the game's buffer, or no buffer the plane accepts can be allocated | S2 for this launch | `sys.thimsy.shader.reason` |
| The substituted commit is refused | the game's original call goes out at once; S2 for this launch | as above |
| S2 also fails (a GLES 2 game and an ES 3 bundle, GL errors) | no shader for this launch | `compile_fail` or the reason |
| The game is one the hook cannot reach (`overlay.md` 4.5) | no shader; the key still flips | the miss record (`persist.thimsy.overlay.miss.<key>`) also names the shader |
| A heavy preset hangs or faults the GPU, and the driver resets it | the game's own context may be lost too, and the game may exit; the session brings the home back (`overlay.md` 8) | the shader stays as set. The disclaimer is the user's warning, as on Android. The function + Select toggle, which needs no shader to work, turns it off. Recording the preset as suspect after two such exits in a row is question Q5 |
| `nano --overlay` crashes | the shader is unaffected (the hook reads the store itself, 6.2); status updates wait for the respawned overlay | — |
| The session's shaderc run is killed (memory limit) | no new bundle; the previous chain or none | `compile_fail`, reason `out of memory` |
| Toggle while compiling | enable 0 wins at once; compiling continues in the background for the cache | — |

## 12. Components and phases

| Component | Change |
|---|---|
| **`libthimsy-shade`** (new, `linux/src/libthimsy-shade/`, C11, MIT) | 5.1: core (manifest, pass graph, history, parameters, rotation affines, crop projection, store reader, status) and GL shell. Host tests on the core; GL tests on the host's llvmpipe (EGL surfaceless) against golden frames *(guess: the host's Mesa)* |
| **`thimsy-shaders`** (new data package) | the six built-in bundles, each with its licence header; written line for line from the base code after SH0 |
| **`thimsy-shaderc`** (new, `nano/shaderc/` since CU-SHADERC, C++17, Apache-2.0 OR MIT; glslang and SPIRV-Cross) | 5.3. Host tests: golden bundles for a fixture set of `.glslp` and `.slangp` presets (scale types, aliases, history, feedback, LUTs, parameters, includes), the meta file written before any compile, the cache key |
| **`libthimsy-plane`** | path S1 (3.1) at `drmModePageFlip`, `drmModeSetCrtc` and atomic `FB_ID`; record-only interposers `gbm_create_device`, `gbm_device_destroy`, `eglTerminate`, `drmModeAddFB`, `drmModeAddFB2`, `drmModeAddFB2WithModifiers`, `drmModeRmFB`, `drmModeCloseFB` (the two destroys free everything the hook made on that device or display before the real call, since RetroArch tears both down when it reinitialises video); path S2 at `eglSwapBuffers`; path (c)'s menu quad after the shader; path (d)'s shaded frozen frame; the re-shade while gated; the `shader` report on `overlay.sock`; `thimsy_plane_shade_owned()` for Thimsy's SDL. The hook core's fake-KMS tests gain: shader off is byte-identical pass-through; shader on swaps the framebuffer id only, with the same flags and `user_data`; a refused substitution re-issues the original call; a framebuffer id reused after `RmFB` is never served from the cache |
| **Thimsy's SDL2 and SDL3** | copy (i) fused with the shader (3.4). *SDL-PATCH (written, uncompiled, CU-SDL-PATCH-6): SDL looks up the hook's `thimsy_plane_shade_blit` and, when it is there, hands the shading over with `thimsy_plane_shade_owned(1)`; the hook's side waits for the runner to take a picture-oriented source (SHADE-CHAIN's `runner.c`), so until then copy (i) with a shader costs the blit plus S1 at SDL's flip. Q-15-sdlcopy is partly written: blocked on SHADE-CHAIN* |
| **`thimsy-session`** | runs shaderc as `nano` with a memory limit; publishes `sys.thimsy.shader.bundle` and shaderc's failures; `THIMSY_PANEL_ROTATION` and `MESA_SHADER_CACHE_DIR` in the game's environment. *SHADER-PKG (written, uncompiled): the `ShaderPreload` module puts the hook of the game's ABI in `LD_PRELOAD` (none for a linked hook, `hook: none` or safe mode) and passes `THIMSY_PANEL_ROTATION` from the launch (Launch's `gameInfoOf` passes it in `GameInfo::extra`, wave-2 merge) (DECISIONS.md CU-SHADER-PKG-3 to 5); `MESA_SHADER_CACHE_DIR` waits for SH3* |
| **`thimsy-padd`** | function + Select (and Back + Select) in the hotkey layer, while hidden and while shown (8) |
| **Nano** | `Cap::GlobalShaders`; the home's substitution in `DrmBuffersGbm.cpp` (3.6); the overlay writes the hook's status; the Custom Shader row's status for every custom type behind the Cap; the disclaimer text (both platforms, flagged for `nano-144`) |
| **Buildroot** | glslang and SPIRV-Cross recipes (*(guess: Buildroot has glslang; SPIRV-Cross may need a new recipe)*), `thimsy-shaders`, the shader packs question Q4 decides. *SHADER-PKG (written, uncompiled): `libthimsy-plane` (`/usr/lib/thimsy/libthimsy-plane.so`; an armhf copy in `/usr/lib32/thimsy/` as an option that waits for a 32-bit userland), `libthimsy-shade` (staging) and `thimsy-shaders` (`/usr/share/thimsy/shaders/builtin`), every tier through `features/shaders.fragment` (CU-SHADER-PKG-1, 7)* |
| **`tools/nano-tree/prefs.json`, `props.txt`** | 6.3 |

| Phase | Work | Depends on | Done when |
|---|---|---|---|
| **SH0** | read the base renderengine shader files (done: GammaOSNextDistribution-14 over HTTP, section 0, no WSL needed); settle the key prefixes, `bp_grace_frames`, `half_res`, Blur Fill's rules, res\_scale's `auto` and the density heights (done: 5.2, 5.3, 6.1); capture reference frames on the RG Cube for each built-in on a test pattern (not done) | — | the open points in 0, 5.2 and 5.3 are answered in this document (done); the reference frames exist |
| **SH1** | `libthimsy-shade` core and GL shell; the six built-in bundles; `gammaCropProjection` ported | SH0 for the bodies | core tests pass; llvmpipe golden frames match the reference maths for all four rotations |
| **SH2** | the hook's S1 and S2, the re-shade, the overlay interplay | `overlay.md` O2 | fake-KMS tests pass; on `vkms`, a shaded test game's writeback frame matches its golden, with the menu plane unshaded above it |
| **SH3** | `thimsy-shaderc`; the session's runner | SH1; the hook reading the preset's own target from SL1's `<target>:<key>` (`slang-global-shaders.md` 4.11), before any custom preset runs (W37-shade-1; an order, not a code guard, OA-82 Q3; *that reader is written, SHADE-CHAIN, CU-SHADE-CHAIN-9*) | golden bundles pass; a slang and a glslp preset run on llvmpipe |
| **SH4** | padd's chord (with O3); Nano's Cap, home shading, status and texts; prefs.json | SH2, O3 | the chord tests in padd's replay goldens; the home scenario with a shader on |
| **SH5** | the device checks (13) on the ARC, then each family with O6 | SH1 to SH4 | section 13's passes |

These fold into `IMPLEMENTATION.md`'s Stage 5 after O2. The v1 bar is SH0 to SH5 on the ARC; the other families follow their overlay waves (O6).

## 13. Device checks

On the ARC-D first, then an H700 device (the RG CubeXX, whose 720x720 panel matches the RG Cube's, for side-by-side parity), an RK3326 device and the other families with O6. No check touches the eMMC.

| Check | What | Pass |
|---|---|---|
| **SH-1** substitution | A KMS test game drawing a frame counter, with the hook and CRT Simple: framebuffer import through the `AddFB` record and through `GETFB2`; buffers on the game's GBM device (and the ARC's Cluster0 AFBC case through Thimsy's SDL); 60 fps for 10 minutes | no tearing, no stale or repeated frame, no `EBUSY`; the game's events intact; implicit fencing confirmed (no CPU wait in a trace) |
| **SH-2** rotation | The ARC-D, the RG28XX, an OGA-class device, and the ARC docked: each built-in on a test pattern; a custom preset with `gl_FragCoord` in its last pass | scanlines horizontal to the user, LCD stripes and crop on the picture's axes, curvature centred; the `gl_FragCoord` preset correct |
| **SH-3** parity with Android | The RG CubeXX against the RG Cube (720x720 both): each built-in at its defaults and at its extremes, the cropped types on RetroArch, SeedlessDS and PPSSPP, Blur Fill on a GBA game | photos match the reference frames from SH0 within the panels' differences; the crop sizes identical |
| **SH-4** cost | Each built-in at its defaults over RetroArch (a GLES core), PPSSPP and SeedlessDS, 10 minutes each, against the shader off; Z6's hidden check repeated with the shader off | 10.1's targets; full speed kept where 10.1 says; shader off identical to no hook |
| **SH-5** custom presets | A list: `zfast-crt`, `crt-easymode`, `crt-geom`, `lcd-grid-v2`, a history preset (motion blur), a feedback preset, a LUT preset, an sRGB and a float preset, and `crt-royale` (expected to be refused or too slow on G31), each as `.glslp` and `.slangp` where both exist; compile time on the device, cold and from the cache | each runs or fails with the right status; the compatibility list with costs |
| **SH-6** the toggle | function + Select over each O4 emulator with the menu hidden and shown, on the home, Back + Select on a Back-fallback device; Select never reaches the game | the picture changes within 2 frames of the press, plus the store's notification time (under 50 ms) |
| **SH-7** the menu over a shader | Paths (a) to (d) with CRT Simple on | the menu unshaded on every path; path (d)'s frozen frame shaded |
| **SH-8** live change while paused | Quick Menu over a paused game: switch types, move a slider | the change shows behind the scrim at the menu's rate; the gate holds |
| **SH-9** fallbacks | A game forced to S2 (import disabled), a GLES 2 game with an ES 3 bundle, a broken preset, `nano --overlay` killed with a shader on | S2 correct; `compile_fail` and no shader; `parse_fail`; the shader keeps running and toggling without the overlay |
| **SH-10** memory | On a 1 GB H700 device: Blur Fill and a six-pass preset during PPSSPP, with the menu shown | no CMA allocation failure, no OOM kill; shaderc's peak within its limit |
| **SH-11** the home | Nano's home with each built-in, on the ARC-D and on RK3326 | correct and rotated; Nano's frame time within its budget on G31 |

## 14. Divergences from Android

| # | Divergence | Why, and what closes it |
|---|---|---|
| 1 | The Quick Menu and button map over a game are not shaded (Android shades them) | they sit on their own plane (3.5); question Q1 |
| 2 | Games the hook cannot reach get no shader, though the key still flips | no hook, no pass (`overlay.md` 4.5); listed per game |
| 3 | Frame counters and LCD's previous frame advance once per game frame, not per composition | Android composes when a layer changes, which for a game alone is the same rate; they differ only while another Android layer animates |
| 4 | Custom (Vulkan) and Custom (SkSL) run as GLSL ES; history and feedback are real where the SkSL engine fakes them; `.glslp` presets get history, feedback and sRGB, which Android's GL chain lacks | Mesa's PanVK refuses Bifrost without an opt-in that only Joey64 on RK3566 sets (CU-GPU-LINUX-4), so the shader engine does not use Vulkan, and there is no Skia on Linux. A preset that relies on these features can look correct on Linux and wrong on Android |
| 5 | The first frames after a type or preset change may be unshaded, or still show the old shader, while the new chain compiles | compiling never blocks the game (3.1) |
| 6 | ~~The cropped types' projection on panels other than 720x720, if question Q2 picks the output-relative rule~~ None since nano-144's `gammaCropScale`, which the hook draws on every path (CU-GRID-3); only the fallback bundles keep the old sizes | settled (Q2) |
| 7 | No mirror replay or protected-content bypass | the features they serve are not on Linux (mirroring: D-2) |
| 8 | The video player's button and the Control Centre tile | the video player is later; the Control Centre is dual-screen only |
| 9 | The Custom Shader row flags a failed preset for every custom type on Linux, for `custom-gl` only on Android | only Android's GL chain publishes `sys.gammaos.shader.status`; question Q8 |
| 10 | A custom chain is refused by the device's memory budget, not by Android's GL chain limit of 8 passes | the budget is the real limit on 1 GB devices (10.1) |
| 11 | `bp_grace_frames` means nothing. *(`shader.test_overlay` is ported since SHADE-CHAIN: a multiply of the picture, CU-SHADE-CHAIN-7.)* | SurfaceFlinger's backpressure window |

Everything else in section 2 is meant to match Android exactly. The four GammaOS built-ins are exact ports (5.2), including what does nothing on Android (LCD's response time, its gap term), so Linux renders what the RG Cube renders; question Q6 asks whether to fix LCD's response time on both.

## 15. Questions for the owner, with recommendations

1. **Q1. The Quick Menu over a shaded game.** Android shades the menu with the game; on Linux the menu is on its own plane and stays sharp. Shading it too would mean running the shader over Nano's buffers as well, at the menu's rate.
   - *Recommended: leave the menu unshaded on Linux* (readable under any shader; no extra cost). TODO.md:42 already wants menus sharp on Android too.
2. **Q2. The size of 4:3 Cropped and 8:7 Cropped on other panels.** *Settled by nano-144: `gammaCropScale` is the output rule below, and the hook draws it on every path (CU-GRID).* Android's fixed 800x600 (800x720) makes a 640x480 panel zoom 1.25 times and lose 80 columns and 60 rows at each side.
   - *Recommended: on both platforms, size the projection from the output, as RetroArch's copies do:* 10/9 of the output's largest 4:3 area for 4:3 Cropped, and the output's shorter side tall and 10/9 of it wide for 8:7 Cropped. That is exactly Android's sizes on the RG Cube and at 1080p, and a 1.11 zoom everywhere.
3. **Q3. Nano's home shaded.** Android shades Nano's menus, and HOTKEYS.md says the toggle works there.
   - *Recommended: yes, as on Android* (3.6). The cost is the shader pass per Nano frame, only while on.
4. **Q4. Shader packs for the custom engines.** The browser's RetroArch roots are empty on Linux until Q-19 (question 38) ships a pack.
   - *Recommended: ship RetroArch's `glsl-shaders` and `slang-shaders` in the image's data, under the paths the browser already uses, and decide Q-19 the same way* (RetroArch's own shader menu needs them too). Their size is measured against `firmware-sizes.md` first *(guess: tens of MB)*.
5. **Q5. A preset that crashes the game.** Android has no guard.
   - *Recommended: none in v1, as on Android* (the toggle and the disclaimer suffice). Later: after two abnormal exits in a row with the same custom preset, turn the shader off and say why.
6. **Q6. LCD's response time.** On Android `GammaLcdShader::apply` stores the current frame as its "previous" frame before it reads it, so the ghosting slider changes nothing; the Linux port copies that (OA-72).
   - *Recommended: fix both:* keep the previous frame on both platforms (Android: store after drawing; Linux: `history 1` and `OriginalHistory1`, as W26 first wrote it), so the slider does what its name says. Until then both match.
7. **Q7. The built-in bundles' licence.** The GammaOS filters carry no header and sit in Apache-2.0 AOSP code, so the four ports are Apache-2.0 with their source URL and commit.
   - *Recommended: keep Apache-2.0* (it is compatible with the MIT runner, which loads them as data), and ask GammaOS only if an MIT release is wanted.
8. **Q8. The Custom Shader row's status on Android.** Only the GL chain publishes `sys.gammaos.shader.status`.
   - *Recommended: parity:* have the Vulkan chain and the SkSL engine publish it too (renderengine changes on `nano-144`), then delete `Cap::ShaderStatusEveryCustomType`. Until then it is `FEATURE-GAPS.md` Q-15's listed difference.

## 16. Decisions to record

This document does not edit `DECISIONS.md`. For the owner or the orchestrator:

1. **OA-70's global shaders run through the overlay hook:** substitution at the game's flip (3.1), the swap-time pass as the fallback (3.3), the menu unshaded on its plane (3.5), the home shaded by Nano's own back end (3.6).
2. **`overlay.md` amended:** the hook substitutes a shaded copy of the game's frame while a global shader is on (it still never rotates one), adds record-only interposers (`gbm_create_device`, the `AddFB` and `RmFB` family), reads the shader keys from the store's files, reports `shader` status on `overlay.sock`, and padd acts on function + Select while the menu is shown. Divergence 4 of its 5.1 changes from "Hotkey + Select does nothing" to "the menu is not shaded".
3. **I12:** `libthimsy-shade` is C11 (linked into the hook); `thimsy-shaderc` is C++17.
4. **Shader bodies ship as data** with their own licences, outside the MIT runner.
5. **One GLES engine for every type,** Custom (Vulkan) and Custom (SkSL) included, on every family.
6. **Same keys and values as Android;** prefs.json's shader rows become M and D (6.3).
7. **FEATURE-GAPS Q-15 is In v1** (OA-70), and C-9 is In v1 for the shader chord.

## 17. Sources

- `docs/linux/DECISIONS.md` (OA-69 1430-1438, OA-70 1440-1443), `docs/linux/overlay.md` (2A, 3.3, 4.5, 5.1-5.3, 7, 8, 9.1, 10, 12), `docs/linux/IMPLEMENTATION.md` (B.3, B.8, F.3a, G), `docs/linux/FEATURE-GAPS.md` (Q-15, Q-19, C-9)
- `patches/thimsy/0001-thimsy.patch`: 184370-184476 (`ThimsySurfaceFilter.h`: the modes, `gammaSurfaceCrop`, `gammaCropProjection`), 184491-184528 (the scratch and post-pass), 184600-184667 (the post-process's edges, `sys.gammaos.renderengine.active`), 184682-184743 (frame counters, `gPrevImage`), 184784-184787 (scanline density), 184813-185029 (the Vulkan chain's fences and readback), 185054-185057 (`defaultScanAngleDeg`), 185071-185111 (the filters README), 185139-185214 (the sharp bilinear kernel), 186872-187560 (client composition and the game layer's choice), 181301-181306 and 181748-181768 (PhoneWindowManager's toggle), 189844-190372 (ShaderControl)
- `nano/NanoMenuPS3Menu.cpp`: 1901, 2705-2709, 9953, 10598-10632, 11495-11564, 11593-11721, 11800-11914, 11994-12115, 12412-12468
- `nano/NanoMenuInput.cpp` (3135-3147), `nano/NanoMenuPS3Data.h` (410), `nano/NanoMenuSettingsTree.cpp` (375-451), `nano/NanoMenuVideo.cpp` (4242-4622), `nano/NanoControlCenter.cpp` (410-428, 1654-1658), `nano/NanoMenuDrm.cpp` (1057-1063, `sDrmRotationDeg`)
- `nano/platform/linux/Launcher.cpp` (85-96, 395-411), `tools/nano-tree/path-roots.json`, `tools/nano-tree/prefs.json` (465-497), `tools/nano-tree/props.txt` (514-545), `tools/nano-tree/nanotree/prefs.py` (94-96), `portable_settings_plan.md` (37-41, 166)
- `HOTKEYS.md` (25-29, 64-66, 86-87, 204-206, 383-389, 447-450), `README.md` (445-500), `TODO.md` (29-48), `global_shader_extension_plan.md`
- `docs/linux/controls.md` (P-22, P-23)
- RetroArch's shader preset formats (`.glslp`, `.slangp`) and its slang pipeline (glslang to SPIR-V, SPIRV-Cross to GLSL), MangoHud's and ReShade's swap-time drawing, as prior art

## 18. What step W26 wrote

Written, not compiled (OA-36). Each part follows the sections above; the rest stays in the phases of section 12.

| Part | Where | State |
|---|---|---|
| `libthimsy-shade` (5.1) | `linux/src/libthimsy-shade/` | The core: the store reader (shader keys only, 6.2), the settings with Android's defaults, aliases and clamping, the logical-space affines for the four rotations (4.1), `gammaCropProjection` and the sharp bilinear kernel's inputs ported (4.4, with the output rule of question Q2 behind a switch), the manifest, the pass graph with per-axis scale types and `@param` factors, the parameter file, the status values. The GL shell: one source compiled as GLSL ES 1.00, 3.00 or 3.10, uniforms set by name (Thimsy's and RetroArch's), history, feedback, LUTs, float and sRGB targets with fallback, the derotation and rotated copies, the budget refusal (`passes:N`) |
| The built-in bundles (5.2) | `linux/src/thimsy-shaders/builtin/` | All six types, all exact: 4:3 and 8:7 Cropped from Thimsy's Android code; CRT Simple, LCD3x, LCD and Blur Fill from GammaOS's base filters (SH0, section 0), in panel pixels as Android runs them, with `half_res` and `shader.fast`. Their manifests bind their parameters from the shared model (`builtin <type>`) |
| `libthimsy-plane` (3.1, 3.3, 3.5, 6.2) | `linux/src/libthimsy-plane/` | The library's skeleton (C11, no libstdc++) with the shader part: the interposers and record-only interposers of `overlay.md` 2A.2, `dlsym`, path S1 for legacy flips, set-CRTC and atomic `FB_ID` (a duplicated request with the scanout buffer appended), path S2 with the game's GL state saved and restored, the compile thread, the store watch, the re-shade while the game is not flipping (until O2's atomic solo commit, by repeating the game's own mode set *(guess, SH-8)*), the 10 s free, and the `shader` line on `overlay.sock`. The menu plane and the pause gate are O2's |
| Nano | `nano/shade/GlobalShaderModel.h` and `GlobalShaderParams.inc` (the shared model); `NanoPlatform.h` (`Cap::GlobalShaders`, `Cap::ShaderStatusEveryCustomType`, `Cap::CustomShaders`), each platform's own answers (`platform/firmware/Capabilities.cpp`, `platform/linux/Capabilities.cpp`, `platform/host/FakeCapabilities.cpp`), the Linux settings dispatcher's shader keys (`platform/linux/Settings.cpp`), `NanoMenuPS3Menu.cpp`, `NanoMenuVideo.cpp`, `NanoMenuSettingsTree.cpp` | Nano's shader tables, parsing and parameter files come from the shared model, so its menu shows what SurfaceFlinger and the runner render. The Quick Menu's Global Shaders row, Toolbox > CRT Shader and the Settings tree's shader categories are offered on Linux once the image ships the hook and the built-in bundles; the custom types and their rows stay hidden until SH3; the Custom Shader row shows the status for every custom type on Linux |
| Settings (6.3) | `tools/nano-tree/prefs.json` | The shader rows are class M (D for `custom.preset`, `4x3.exclude`, `4x3.window.*` and `debug`); the four fractional keys typed `int` are `float` |
| Tests | `linux/tests/test_global_shaders.py`; `tests/core_test.c` in both libraries; `libthimsy-shade/tests/runner_test.c`, `android_crop_test.cpp` (`gammaCropScale` against `crop_scale_cases.txt`, CU-GRID-4), `grid_gl_test.c` (the pixel grid's passes against `dump_reference.cpp`, CU-GRID-5), `pixel_grid_parity.cpp` and `grid_bench.cpp` (`make bench-grid`, CU-GRID-6), `grid_gl_test.c`'s bench mode (`make bench-grid-gl`, the GPU passes, CU-GRID-6); `libthimsy/tests/shade_store_test.cpp`; `host_platform_test.cpp`; the host scenarios `global_shaders.jsonl` and `global_shaders_linux.jsonl`; `linuxplatform_test.cpp` | The Python suite runs today: the crop and rotation fixtures against a reference written from Android's rules, the bundles against the shared model, the GLSL rules, the wiring. Once builds resume: the shared parse rules and the builtin binding (core_test), every built-in compiled at ES 1.00 and 3.00, the four composition built-ins run at all four rotations (the marker in the right corner), CRT Simple's scanlines along the panel's rows at 0 and its columns at 90 (`uScanAngleDeg`), the crops, Blur Fill and the budget on llvmpipe (runner_test), Android's own `gammaCropScale` and the shared `pg_crop_scale` against `crop_scale_cases.txt` (android_crop_test), the pixel grid's passes against `dump_reference.cpp` on llvmpipe (grid_gl_test), libthimsy's store read back by the C reader (shade_store_test), and Nano's menu to the runner (the scenarios) |

Not written in W26: `thimsy-shaderc` and the session's runner (SH3), padd's function + Select chord (*written since, uncompiled: PADD-CHORDS, DECISIONS.md CU-PADD-CHORDS-3*), the home's shading in `DrmBuffersGbm.cpp` and the overlay's status mirror (SH4, with O2's `nano --overlay`), the disclaimer text fix and the Buildroot packages (written since by SHADER-PKG, 2026-12-08: the three packages and the session's hook preload, DECISIONS.md CU-SHADER-PKG). SH0's reading of the base code is done (section 0); its reference frames on the RG Cube are not.

**So OA-70 is partly delivered on this branch, not done.** What is missing against the owner's words ("all the existing global shaders and all of the features"):

- **The built-ins match Android's code, not yet its screen.** All six are exact ports (SH0), but nothing has compiled or run them (OA-36): the llvmpipe tests and SH0's reference frames on the RG Cube are still to come. (`test_overlay` is ported since SHADE-CHAIN, written, uncompiled.)
- **No custom preset runs** until SH3 (shaderc, written uncompiled since CU-SHADERC; the session's runner, `.shader_param_meta`). `Cap::CustomShaders` keeps their rows hidden until then.
- **Controls and the home differ from Android** (OA-69 Q14): function + Select (and Back + Select) does nothing to the shader during a game, and Select reaches the game, until padd's hotkey layer has the chord (O3, SH4), the menu-shown case included (*written since in PADD-CHORDS, uncompiled*); Nano's home is not shaded until `DrmBuffersGbm.cpp` substitutes its frame; and `sys.gammaos.shader.status`, `sys.thimsy.shader.reason` and `sys.gammaos.renderengine.active` are not written until the overlay handles the hook's `shader` line (*written since in OVERLAY-NANO, uncompiled: CU-OVERLAY-NANO-7*).

Fixed after the OA-73 review (same branch): the model written several times is one shared header (`nano/shade/GlobalShaderModel.h`) that Nano and the runner compile, so the slider parse, the enable spelling, the aliases, the status, the option lists and the parameter files cannot drift; each platform answers its own Caps and the host takes them from its config; the GL tests, the store round trip, the Android crop test and the menu-to-runner scenarios above were added; the Python suite dropped its source-text checks.

Fixed after the first review (same branch): Blur Fill's rect pass named a variable `active`, which GLSL ES 3.00 reserves, so Blur Fill failed to compile on every device (the Python suite now refuses every reserved word); custom chains came out upside down on path S2 at rotation 0; a scaled last pass drew at the viewport's size; the hook kept objects of a GBM device and an EGL display the game had destroyed (`gbm_device_destroy` and `eglTerminate` are now record-only interposers that free them first); the re-shade did a modeset while off; S2 left a game's pixel unpack buffer and rasterizer discard in effect and copied into formats ES 2 and a multisampled ES 3 window refuse; `THIMSY_PANEL_ROTATION`'s direction is pinned (4.2). Still open from that review: a GLSL validator on the host. The fake-KMS test of the video reinit is written (PLANE-MENU, 2026-12-08, uncompiled): `make check-shell`'s `reinit` scenario runs the hook over the fake libdrm, GBM, EGL and GLES of `linux/src/libthimsy-plane/tests/fake/`, which report a buffer object left alive at `gbm_device_destroy` and any EGL context or image of a terminated display used after `eglTerminate`. Also left from W26 and done by O2's hook side: the re-shade while the game is paused is an atomic solo commit of the primary where the atomic cap is set (the game's own mode set repeated only otherwise), and under path (d) the re-shaded frame becomes Nano's frozen picture (`overlay.md` 11.1) (none may be installed here; `test_compile_every_pass` runs wherever `glslangValidator` is on the path).
