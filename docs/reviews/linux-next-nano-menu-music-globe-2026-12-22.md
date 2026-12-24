# Adversarial review: `nano/NanoMenuMusicGlobe.cpp`

Queue base `373eaef6` (620 lines). Current `linux-next` tip
`14b93135` is byte-identical for this file, its header, and
`NanoMenuMusicGlobeScenes.h`; every finding stands at tip. Review
only; no fixes. Deduped against the `NanoMenuMusicCanyon.cpp` review
(one-shot init latch, FBO-completeness/`ready()` latch, GL state
borrowed-not-restored, no context generation, Android-shaped asset
path in `[core]`, unbounded override PNG — same classes, concrete
instances here, not re-argued), the `NanoMenuMusic.cpp` review
(caller lifecycle, dt clamp), and the `NanoMenuShaders.cpp` review
(reversed-edge `smoothstep` as a class).

Evidence: full read of the TU, header, and scene table; caller sites
in `NanoMenuMusic.cpp`; build lists (`nano/build/sources.txt:92`,
`[core]`; `nano/Android.bp:120`); asset record (`ASSETS.md:108`,
1024x512 NASA maps); numeric probe over all 160 keyframes. No build
or device run; no test in tree links this TU.

## Architecture verdict

The seam shape is right, as with Canyon: a lazy, self-contained
visualizer behind `init/shutdown/ready/reset/render`, bands passed
by value, no audio dependency. The alpha-as-glare bloom source is a
genuinely economical HDR substitute for RGBA8, and the replayed
camera data is clean (probe: eye distance 2.26–6.94, always outside
the unit sphere; fwd/up unit and orthogonal to 1e-5; fovy
8.8–32.7°). `crom()` bounds its indices correctly for clamped `u`.

What is not right is that the module's tuning and asset surfaces are
trusted completely while its failure reporting is not: property
values are parsed with bare `atof` and no finite/range check (one
path is outright UB), an NPOT override map silently samples black,
a documented tuning knob is wired to a uniform the shader never
reads, and missing night/cloud maps degrade to the day map with
`ready() == true`. It is `[core]` code with no platform seam:
`cutils/properties.h`, `<utils/Log.h>`, `/data/system/...` override
ahead of `/system/etc/...`, direct GLES2 + libpng — consistent with
siblings, still Android-shaped shared code.

## Findings (new / materially extended only)

### Medium

1. **NPOT override map is texture-incomplete and samples black**
   (`:293-303,404-406`). `loadEquirect` is always called with
   `GL_REPEAT` for wrap-S, and the NPOT branch only downgrades the
   min filter to `GL_LINEAR` — it never fixes the wrap mode. In
   GLES2 an NPOT texture with `GL_REPEAT` is incomplete and every
   sample returns `(0,0,0,1)`. The shipped 1024x512 maps are POT,
   so this needs the `/data/system/nano_xmb/globe/` override (or a
   future asset swap) at e.g. 1000x500: init succeeds, `ready()`
   is true, and the earth is a black disc with atmosphere. Same
   unchecked-upload shape for dimensions over
   `GL_MAX_TEXTURE_SIZE`: `glTexImage2D` fails, no `glGetError`
   anywhere in the file, black texture, success reported.

2. **Property parsing is unbounded; the force-scene path is UB**
   (`:59-63,482-488`). `propF` returns whatever `atof` makes of the
   value: `"nan"`, `"inf"`, `"1e999"` (inf), and negatives all pass
   into shader uniforms — NaN tunes poison the tonemap/glare clamp,
   a negative `halofall` turns `exp(-limbD*uHaloFall)` into an
   overflowing exponential. Worse, the debug force prop does
   `int fs = (int)f` on an unchecked float: `sys...globe.force=
   99999999999` is float→int overflow, undefined behaviour executed
   every frame in `render()`. Partial parses are accepted too
   (`"2abc"` = 2.0, `"0abc"` = 0.0), and because each re-read
   passes the *current* global as the default, deleting a tune
   prop (or shutdown/re-init) never restores the baked default —
   the tuned value latches for the process lifetime.

3. **libpng `setjmp` longjmps over live C++ vectors**
   (`:270,287-292`). The `setjmp` is armed before `px`/`rows` are
   constructed; a decode error inside `png_read_image` longjmps
   back over their frames, so their destructors never run — the
   `w*h*4` pixel buffer leaks on every failed decode, and
   longjmping over non-trivial automatic objects is UB-adjacent
   in C++ regardless. Combined with the already-filed unbounded
   IHDR dimensions (Canyon finding 4, same loader shape), a
   corrupt override map is an unbounded allocation whose failure
   mode leaks it; cycling the visualizer (shutdown clears the
   init latch) repeats the leak.

4. **The bloom-threshold knob is dead, and missing maps degrade
   silently** (`:166-175,391,407-409`). `BRIGHT_FS` declares
   `uThresh` but never reads it, so the compiler optimises it out,
   `brThresh` is -1, and `persist...globe.bloomthr` plus the
   live-tuning path adjust a value nothing consumes — while the
   ready log line prints it as if live. The comment admits the
   selectivity moved into the alpha glare; the knob, prop, and log
   were left behind. Similarly, if `earth_night.png` or
   `earth_clouds.png` fails to load, the day texture is aliased
   in: night side becomes day-albedo city lights, clouds become
   the red channel, `ready()` true, nothing distinguishes the
   degraded state (shutdown then deletes the same texture name
   up to three times — harmless per spec, but only by accident).

### Medium-low

5. **Reversed-edge `smoothstep` at four sites, including the
   terminator** (`:108,113,153`). `smoothstep(0.62,-0.30,ndl)`,
   both twilight-band edges, and the star falloff all have
   `edge0 >= edge1`, which GLSL ES leaves undefined (class filed
   in the NanoMenuShaders review). Here the entire day/night
   blend rides on it: a driver that does not implement the
   clamp-formula reading gives a wrong or hard terminator with no
   compile error to catch. `1.0 - smoothstep(-0.30,0.62,ndl)` is
   the defined spelling.

6. **Bloom pyramid is asymmetric and double-counts; comments
   misstate the resolutions** (`:318-331,524-575`). The
   quarter-level "downsample" is a horizontal-only blur sampled
   at half-res texel steps into a quarter-res target (vertical
   aliasing passes through), followed by V then H again — H,V,H
   where the half level got H,V. The composite then adds both
   levels at full `uGain`, so bright-pass energy is counted
   twice relative to either level alone. Pass comments call the
   scene "full-res" and the bright pass "half-res"; the scene is
   half and the bright target is quarter. Visual-only, but the
   gain tuning constants are compensating for an undocumented
   energy budget.

7. **Production render path polls properties every frame**
   (`:482-499`). Two `property_get` calls per frame (force, live)
   plus ten more when live tuning is on, in `[core]` code where
   the Linux shim's cost is whatever the compat store charges.
   The force prop is also a shipped debug surface: anything that
   can write `sys.gammaos.nano.globe.force` pins the visualizer
   to a fixed scene/time indefinitely, and `live=1` exposes the
   full tune set (see finding 2 for what unvalidated values do).

8. **Deduped classes, concrete instances.** One-shot `sTried`
   latch with partial-init leaks (programs/textures allocated
   before the failing step are kept until an unconditional
   `shutdown()`; the ready-gated minimize/occlusion paths never
   re-arm it — caller `NanoMenuMusic.cpp:936,1119`); `makeRT`/
   `ensureRTs` never check FBO completeness and latch size on
   failure, keyed on the scene RT alone; `render()` restores only
   FBO binding and viewport, leaving blend on, depth off, its
   program bound, texture units 1/2 bound, `GL_ARRAY_BUFFER`
   unbound, and attribute arrays disabled by bare location; no
   EGL-context generation on any static handle. Header also
   promises `init()` builds the FBOs — they are built lazily in
   the first `render()`.

## Cleared

Scene-table numerics (above); `crom()` index clamping; sun
directions unit length; dt clamp and bass clamp; alpha clamped
above (NaN alpha/dt not guarded — caller-computed, noted in the
NanoMenuMusic review); RTs are NPOT-safe (CLAMP/LINEAR, no depth);
alpha-glare bright-pass design; rotation-matrix identity fallback
for null `rotMat2`; equirect v orientation consistent with upload
order; halo gated to closest-approach-in-front (`b < 0`) so no
glow when the globe is behind the camera.
