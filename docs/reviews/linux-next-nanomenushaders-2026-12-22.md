# Adversarial review: `nano/NanoMenuShaders.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (856 lines). At current linux-next tip
`b7f38abd7` the file is +38/−75: the DraStic QR fast-path guards are gone
(particle/fx/XMB and icon textures always init) and the install rotation
switch is replaced by `canvasturn::rotationMatrix`. PR #164 (`af0ddc04`)
carries the same DraStic-guard removal in this file. Every finding below
stands at tip and survives #164; none is in the removed guard code.

Deduped, cited not re-raised: the NanoMenuPS3Clock review's medium
"shader/program failure is a facade; `linkProgram` returns the program
object even on link failure, so `== 0` checks never fire" (mirror/lens
programs there). This file is where that helper is defined, and
medium-high 1 is the reach that review did not cover: the core programs
and the Gaussian fallback whose comment promises the `== 0` behaviour.
Also cited: the Display.cpp review (install matrix rebuilt only on
screen change, `initShaders` runs once), the NanoMenu.h review
(uninitialised GL members safe only by call order), the NanoVideo review
(private `compileShader` copy despite the shared header), the
ShadeCompile.h/GlobalShaderModel.h reviews (the separate user-shader
pipeline; nothing here overlaps it beyond the word "shader").

Evidence: full read of the file and `NanoMenuShaders.h`; callers/guards
in `NanoMenu.cpp`, `NanoMenuRender.cpp` (`blurGlassChain`,
`captureGlass`), `NanoMenuEffects.cpp`, `NanoMenuPS3Clock.cpp`,
`NanoMenuPS3Menu.cpp` (`drawIconTexFx`); the five sibling
`compileShader`/`linkProgram` copies (LibretroRunner, MusicCanyon,
MusicGlobe, PS3Bg, PS3Globe); `nano/build/sources.txt` classification;
EGL context creation in `NanoMenu.cpp`. No build or device run; no
compiled test links this TU, and nothing in CI compiles these GLSL
strings (the host harness stubs GL).

## Verdict

The extraction is sensible — shader sources, effect tables, and
`initShaders()` out of NanoMenu.cpp, classified `[core]` and shared by
both platforms — and the shader math itself is mostly careful (Gaussian
weights renormalised to exactly 1.0, SDF AA, sharp-bilinear text). The
weaknesses are at the failure boundary: the shared compile/link helpers
are the least-correct copy in the tree, failure is indistinguishable
from success for every program except one, and two GLSL portability
assumptions (derivatives extension, reversed `smoothstep` edges) are
baked into the default wallpaper and all text rendering with no check
and no fallback.

## Medium-high

1. **Compile/link failure returns a live-looking program; only 1 of 10
   programs checks.** `compileShader` (`:395-407`) logs and returns the
   failed shader; `linkProgram` (`:409-422`) logs and returns the
   unlinked program. Neither ever returns 0 for a compile/link failure
   (only `glCreateProgram` itself failing yields 0). `initShaders`
   stores the result unconditionally for the solid (`:632`), text
   (`:640`), round (`:680`), glass (`:693`), downsample (`:719`),
   Gaussian (`:733`), particle (`:749`), FX (`:757`), and XMB (`:770`)
   programs, then queries locations on the unlinked program (all −1).
   The one exception proves the intended contract: the ES-DE FX block
   (`:657-675`) re-checks `GL_LINK_STATUS`, deletes, and zeroes so the
   caller falls back — with a comment explaining exactly why. Every
   other consumer's guard is therefore dead: `blurGlassChain`'s
   `mGlassDownProgram == 0` early-out and `gaussOk =
   mGlassGaussProgram != 0` (`NanoMenuRender.cpp:4437,4516`), the
   comment at `:729-730` promising "if this ever fails to compile
   (program == 0), blurGlassChain falls back to the box pyramid", the
   PSP clock's `mGlassDownProgram == 0` skip, `mTextProgram == 0`
   checks, and `mSolidBatchActive`'s particle check all test a value
   failure never produces. A driver that rejects any of these shaders
   (see 2 and 3 for two concrete ways) gets: `glUseProgram` on an
   unlinked program (INVALID_OPERATION, previous program stays bound),
   attrib pointers at location −1 (INVALID_VALUE), draws that no-op or
   draw with the wrong program — a blank or garbage home, permanently,
   with one log line at startup and no retry, no fallback, and no
   surface to the user. The sibling copies show this is a choice, not a
   constraint: PS3Bg/PS3Globe `compileShader` delete and return 0 on
   failure. Fix shape: make the shared helpers return 0 on
   compile/link failure (deleting the objects), keep the ES-DE block's
   behaviour as the norm, and audit each consumer's `== 0` path — most
   already exist and are simply unreachable today.

2. **All text/icons depend on an unchecked GLES2 extension.**
   `TEXT_FRAGMENT_SHADER` opens with `#extension
   GL_OES_standard_derivatives : enable` (`:298`) and uses `fwidth`
   (`:322,334`). The NanoMenu EGL context is explicitly client
   version 2 (`NanoMenu.cpp:682,810`), where derivatives are an
   extension, not core; nothing anywhere queries
   `GL_EXTENSIONS` for it (the string occurs once in the tree, here).
   With `: enable`, an unsupported extension is a compile error, not a
   warning — and per finding 1 that error is swallowed into a
   nonzero-but-unlinked `mTextProgram`, taking down glyphs, icons,
   photos, and every `mTextProgram` blit while the rest of the home
   renders. The derivative use is an optimisation (sharp-bilinear
   upscale, glyph edge re-sharpening) with a plain-bilinear behaviour
   already present at `uSharp == 0`/`uSharpUp == 0`, but there is no
   second shader variant to fall back to, so a device without the
   extension loses text entirely instead of losing crispness. Mali and
   Mesa both expose it today; the point is the failure mode is total
   and silent on any stack that doesn't.

3. **Reversed-edge `smoothstep` is undefined behaviour in GLSL ES, and
   the default wallpaper depends on it.** The spec leaves results
   undefined when `edge0 >= edge1`. Eight call sites rely on the
   reversed form: FX Matrix (`:148`), Aurora (`:177-178`), Ripple
   (`:184`), Spiral (`:200`), and all three XMB ribbon bands
   (`:252,255,258`) — effect 21, and the fallback under the default
   XMB Wave wallpaper. Most drivers evaluate the clamp formula and
   produce the intended inverted ramp, which is why this works on the
   target; a driver that saturates or optimises on the spec's
   assumption renders ribbons/effects wrong (full-strength or absent
   bands) with no compile error to catch. `1.0 - smoothstep(0.0, w, x)`
   is the defined spelling and costs nothing.

## Medium

4. **The shared helper is the divergent copy; five private copies
   remain.** `NanoMenuShaders.h` exports `compileShader`/`linkProgram`
   as the shared seam, yet LibretroRunner (no status check at all),
   MusicCanyon, MusicGlobe, PS3Bg, and PS3Globe each define static
   copies with different failure semantics (PS3Bg/Globe return 0,
   Canyon/Globe log-only, Libretro silent), plus NanoVideo's copy
   (cited). Fixing finding 1 in the shared helper fixes none of those
   call sites, and a reader cannot tell from a call site which
   contract `linkProgram` has — the PS3Clock review's dead `== 0`
   checks were written against the PS3Bg contract while calling this
   file's. One helper, one contract, delete the copies.

5. **`initShaders` is neither idempotent nor context-loss aware, and
   does more than shaders.** It overwrites ten program handles and
   `mGlassTex` (`:706`) without deleting prior objects, so a second
   call (context recreation, park/teardown re-init) leaks the first
   set and orphans the glass texture; it also runs `initFonts()` and
   `initIconTextures()` and resets `mStartupPreload` (`:846-853`), so
   the name understates the blast radius for anyone adding a re-init
   path. Today it is called once from `readyToRun`; the leak is latent
   until the first context-loss recovery is written against it.
   Relatedly, `sDrmGlRotation` is only ever set true (`:796,830,841`)
   and the matrix only composed forward — re-running after a turn/flip
   change would compose on top of the previous matrix rather than
   rebuilding from identity (the Display review's stale-matrix finding
   is the live instance; this is why a naive re-call can't fix it).

6. **Shader-source drift is untestable as shipped.** No test compiles
   any of these ten programs: the host harness stubs GL, and there is
   no `glslangValidator`-style CI step over the string literals, so a
   typo'd uniform name, a varying mismatch between the paired
   vertex/fragment sources, or an ES 3.00-ism is discovered on device
   as finding 1's blank home. The location queries (`:633-788`, 65 of
   them) silently yield −1 for a renamed uniform, and most callers
   pass −1 to `glUniform*` (ignored) or `glVertexAttribPointer`
   (error) without checking — so even a *successful* link with a
   drifted name degrades silently. A host-side compile of each pair
   (the sources are plain string constants) plus an assertion that
   every queried location is ≥ 0 would close this without hardware.

7. **Effect tables are three hand-synced lists with a mutable global
   index.** `kEffectNames` is sized `NUM_EFFECTS + 1` (`:428`, from
   `NanoMenu.h:139`) but the initializer count is unchecked — adding
   an effect ID without a name leaves a null entry that
   `kEffectNames[mCurrentEffect]` consumers (`NanoMenuState.cpp:211`,
   unguarded) pass to `trDyn`; adding a name without bumping
   `NUM_EFFECTS` is a compile error only by luck of the array size.
   `kActiveEffects` (`:438-457`) is a third list whose IDs must stay
   within the names table, and `sActiveEffectIdx` (`:462`) is a plain
   mutable global written by input handlers and read by the picker,
   with bounds re-checked at some call sites
   (`NanoMenuPS3Menu.cpp:12161`) and trusted at others (`:13307`).
   One table of {id, name, active} with a static_assert on count
   removes the sync class.

8. **Fragment-space orientation is handled per-shader, inconsistently.**
   FX and XMB take `uCoordSwap`/`uXFlip`/`uYFlip` and rebuild `fc`
   (`:116-120,233-237`), but inside FX the Scanlines effect reads raw
   `gl_FragCoord.y` (`:136`, a removed effect, so latent) and the XMB
   sparkle grid reads raw `gl_FragCoord.xy` (`:270`) while the ribbons
   use flipped `fc` — under a flipped/rotated panel the sparkle cells
   mirror against the ribbons they decorate. Visual only; noted
   because the flip convention lives in comments in two shaders
   instead of one shared prologue string.

## Low

9. Info logs are truncated at 512 bytes (`:402,417`) with no shader
   name attached — "Shader compile error: ..." doesn't say which of
   the ten programs, on the one path where that is the only evidence.
   `glCreateShader` returning 0 (context lost/OOM) is passed straight
   to `glShaderSource`/`glAttachShader` (`:396-412`).

10. Ten programs compile synchronously and sequentially at startup
    (the removed fast-path comment priced particle/fx/XMB alone at
    ~500-700 ms on Mali G52); no program-binary cache
    (`GL_OES_get_program_binary` / `glProgramBinary` on ES3) and no
    lazy compile for effects the user may never select. Startup cost
    only.

11. `[core]` classification vs contents: the file includes
    `<utils/Log.h>` and `NanoMenuDrm.h` and reads/writes the `sDrm*`
    globals directly (`:795-844`) — platform display state manipulated
    from shared code through globals rather than the display seam,
    the same shape as the NanoMenuSystem review's Android-shaped
    shared code. It compiles on Linux via the compat stubs; the
    coupling is the finding, not a break.

## Cleared

- Gaussian weights/offsets (`:609-624`): renormalised to exactly 1.0,
  linear-sampling offsets consistent with the stated kernel.
- Rotation install matrix cases (`:802-815`) match
  `canvasturn::rotationMatrix`; degree inputs are validated at every
  setter (orientation string, host config `% 90`), so the missing
  default case is unreachable; tip replaces the switch with the
  shared helper.
- Effect name/active tables are currently consistent: 23 names for
  IDs 0..22, active IDs all in range, removed effects (10,12-15)
  still implemented in the FX shader but unreachable from the picker.
- ES-DE FX program failure handling (`:657-675`) is correct and is
  the model finding 1 asks to generalise.
- SDF rounded-rect/ring/glass alpha math (`:478-559`), downsample
  kernel (`:574-589`), sharp-bilinear warp (`:313-325`) — no
  division-by-zero reachable from current callers (`uSharpUp` is set
  as a pair or zeroed; `uResolution` from live dimensions).
- Shader objects are deleted after link at every site; no
  use-after-delete (GL refcounts attached shaders).

## Refactors, in leverage order

1. One `compileProgram(vs, fs, name)` in the shared header returning
   0 on any failure, deleting objects, logging the program name;
   delete the five private copies; audit `== 0` consumers (most
   guards already exist).
2. Host CI step compiling all ten shader pairs (glslangValidator or
   the stub harness with a real compiler) + location ≥ 0 assertions.
3. Derivatives-free text shader variant selected by extension query;
   defined-spelling `smoothstep` throughout.
4. Single effect table {id, name, active} with static_asserts;
   `sActiveEffectIdx` behind an accessor that clamps.
5. Split `initShaders` into program creation (idempotent, deletes
   prior handles, rebuilds the rotation matrix from identity) vs
   font/icon init; rename accordingly.
6. Shared fragment prologue for the flip/coord-swap convention.

## Gaps

No build or device run; driver behaviour for findings 2-3 is from the
GLSL ES specification and the EGL context version in tree, not from a
failing device. Whether any shipping panel's driver lacks
`GL_OES_standard_derivatives` or mishandles reversed `smoothstep` was
not tested. Tip delta read as a diff, not re-reviewed line by line.
