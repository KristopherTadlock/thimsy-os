# Adversarial review: `nano/platform/linux/media/YuvCopy.cpp` (426 lines)

Reviewed at queue base `373eaef6`. The file and `YuvCopy.h` are
byte-identical at current linux-next tip `6ec58779c` (empty diff), so
every finding stands at tip. Review only, no fixes.

Scope read: the subject and header, `YuvLayout.{h,cpp}` (the upload
plan and matrix it drives), its only caller `GlConsumerLinux.cpp`,
`MediaSink.cpp` (`memoryFrame`), `PrimeImport.cpp`, the build wiring
(`nano/build/sources.d/media-core.txt`,
`nano/platform/linux/tests/mk.d/media.mk`) and
`docs/linux/video-decode.md`.

Dedupe: the `media_test.cpp` review covers the FFmpeg-7 gate that
keeps the back-end suite out of CI; the `ndk_media_ffmpeg.cpp` review
covers the decoder back end; the `NanoVideo.cpp` review covers the
duplicate core YUV conversion and the OES gate. None covers this
file's GL/EGL lifecycle, which is where the findings below sit. The
upload-plan and matrix arithmetic is `YuvLayout.cpp`'s own queue
entry and is not re-raised here beyond how this file consumes it.

Verification: extracted the subject, header, `YuvLayout.{h,cpp}`,
`PrimeFrame.h`, `GlConsumerLinux.cpp` and `MediaSink.cpp` via the
relay (checkout verified identical to base for `media/`). Compiled
`YuvCopy.cpp` + `YuvLayout.cpp` on this VM against the NDK 27
EGL/GLES2 headers with stub FFmpeg/`log` headers, `-Wall -Wextra`,
ASan/UBSan, linked against a fake GL/EGL that records calls and
injects failures: clean compile, no warnings, probe exit 0. Probe
results are cited per finding (A–I). No real GL context, GPU or
device was available, so shader execution, EGLImage aliasing on
Panfrost/Mali and the orientation claim remain unverified (finding
9). Extracts cleaned up after landing.

## Verdict

The core design is sound: the four layouts map to the right texture
formats and shader variants (program index
`(planes == 2 ? 0 : 2) + nearest` is consistent because
`nearest` ⇔ 16-bit in the plan), the byte packing in `word()` and
the `.ra`/`.rg`/`.ba` swizzles match the `YuvLayout.h` formats,
`uScale` sampling lands on exact texel centres for the luma plane,
and `SavedState` restores the main state `draw()` touches. The risk
is all in the lifecycle and failure paths around that core: a remade
target can be invisible to the caller, oversize frames poison the
plane cache, every permanent failure retries and logs at frame
rate, cropped software frames are drawn uncropped, and none of it
has ever run against a real GL implementation.

## Medium

1. **A remade target can keep the same `EGLImageKHR` handle, and the
   caller then never rebinds.** `ensureTarget` destroys the old
   image and creates a new one on a size change (`:265-295`); the
   header promises "a new one after the texture was remade (rebind
   it then)" (`YuvCopy.h:68-69`), but `image()` returns only the
   opaque handle, and the caller rebinds only when the handle value
   changes (`GlConsumerLinux.cpp:248-258`). EGL handles are
   pointers; a driver that frees the old image object and allocates
   the new one from the same slot returns the identical value, the
   comparison sees "unchanged", and NanoVideo's external texture
   keeps sampling the orphaned old-size image — frozen or
   wrong-sized video for the rest of the stream. Reachable on any
   mid-stream resolution change (adaptive rendition switch, a
   second video at a different size on the same consumer). Probe B:
   with the fake driver recycling the handle, a 64×64 → 32×32 draw
   destroys and recreates the image yet `image()` is unchanged.
   Fix direction: a generation counter (or `draw()` reporting
   "remade") that the caller compares instead of the handle, or
   unconditional rebind after a successful draw.

2. **No size cap, and a failed plane upload poisons the cache.**
   Frame width/height and linesizes come from the stream; nothing
   checks `GL_MAX_TEXTURE_SIZE` or any allocation bound before
   `glTexImage2D` for the RGBA target (`:274`) or the planes
   (`:348-356`). A frame wider than the GPU's limit (8K snaps on a
   4096/8192-limit Mali, or a crafted huge-dimension file) makes
   the plane `glTexImage2D` fail — but `upload()` records
   `planeW_/planeH_/planeFormat_` unconditionally, so every later
   frame takes the `glTexSubImage2D` path into a texture that was
   never allocated, and the target allocation is re-attempted at
   full size every frame. `draw()` returns false, the caller keeps
   the stale frame, and decoding plus upload attempts continue at
   frame rate. Probe D (8192-wide plane failing): first draw
   `ok=0`, second draw uses 2 sub-image uploads, both log. The
   padded-row case is worse than the visible size suggests:
   `texWidth` is `linesize / bytesPerTexel`, so a frame can exceed
   the limit through padding alone. Fix direction: check the plan
   against `GL_MAX_TEXTURE_SIZE` (and a sane pixel cap) once,
   only cache plane dimensions after a checked-successful
   `glTexImage2D`, and latch the refusal per size.

3. **Permanent failures retry — and log — every frame.**
   `failOnce` guards only its own line. A shader that does not
   compile is recompiled on every `draw()` (`ensureProgram` leaves
   `p.id == 0`, `:297-338`), and `compileShader` logs
   unconditionally: probe E, 3 draws → 6 shader compiles, 7 log
   lines. An `eglCreateImageKHR` failure rebuilds the target
   texture and FBO and logs on every frame (probe H: 3 draws → 3
   create attempts, 3 texture generations, 4 log lines). An
   unplannable frame logs on every frame (`:363-367`, probe G: 3
   draws → 3 lines), as does a draw GL error (`:411-415`, probe
   D). On a handheld playing a stream the copy path cannot handle,
   that is shader compilation and/or log I/O at frame rate for the
   whole video. The opposite latch exists too: `ensureFunctions`
   caches failure forever (`:244-253`), including the transient
   case where the constructor captured `EGL_NO_DISPLAY` because no
   display was current yet (`:229`) — that `YuvCopy` can never
   recover even once a display exists. Fix direction: negative
   caching with the failure class (per program index, per target
   size, per format/size for unplannable), and re-checking
   functions when the display was absent.

4. **Cropped software frames are drawn uncropped.** `draw()` uses
   `f->width`, `f->height` and `f->data[]` as-is and never looks at
   the `crop_*` fields. The rest of the back end treats crop as
   live: `memoryFrame` applies cropping to hardware frames copied
   to memory (`MediaSink.cpp:118-119`) and the prime path rejects
   left/top crop outright (`HwDecodeFfmpeg.cpp:178`). But a
   software-decoded frame already in a copy format is cloned
   unchanged (`MediaSink.cpp:123-125`) and reaches `draw()` with
   its crop intact, so the discarded border is drawn, the picture
   is shifted by `crop_left`/`crop_top`, and the target is sized
   to the uncropped frame. Probe C: a frame with
   `crop_left=16, crop_top=8` uploads from the base data pointer
   and reports success. Fix direction: apply cropping before the
   queue (as the hardware-copy path does) or honour it in `draw()`.

## Low

5. **`EGL_IMAGE_PRESERVED_KHR` is omitted.** The image is created
   with only `EGL_GL_TEXTURE_LEVEL_KHR` (`:285`), so preservation
   defaults to `EGL_FALSE`: per `EGL_KHR_image_base`, the pixel
   data is then undefined after `eglCreateImageKHR` and after the
   client resource (the caller's
   `glEGLImageTargetTexture2DOES` bind) is created from it. The
   sequence here — create image, render the frame into the target,
   caller binds the external texture — puts the bind after the
   render, so the first frame after creation and after every size
   change is the undefined one on a spec-conforming driver. Mesa/
   Panfrost in practice preserves, and other sites in this tree set
   the attribute explicitly (`NanoMenuDrmBuffers.cpp:112`,
   `NanoMenuPS3Clock.cpp:793`). Probe A confirms the attribute is
   absent from the create call. The device check in
   `docs/linux/TEST-PLAN.md:351` only verifies the extension
   exists, so this would not be caught as written.

6. **`SavedState` depends on state it neither saves nor sets, and
   `draw()` eats the caller's GL errors.** The colour write mask
   and dither are never queried or forced (probe A:
   `colorMaskCalls=0`, mask never queried), so a caller drawing
   with `glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE)` — a
   pattern `NanoMenuRender.cpp` uses in narrow sections today
   (`:6604` and siblings, restored immediately, so currently
   latent) — would get a target whose RGB never updates, with
   `draw()` reporting success. Separately, `draw()` drains the
   GL error queue before starting (`:374-376`, probe F: a queued
   caller error is gone after the call), so Nano's own drawing
   errors in the same frame become invisible to any later
   `glGetError` check; and it pops only one error at the end
   (`:410`), so a draw that generates two errors leaks the second
   to the caller to misattribute. `PrimeImport::bind` has the same
   drain; this file is where the per-frame one lives.

7. **Null plane data and context lifetime are assumed, not
   checked.** `planUpload` validates linesizes and size, but
   `draw()` passes `f->data[p]` unchecked (`:384-387`): probe I, a
   frame with null plane pointers draws "successfully" (a null
   `glTexImage2D` allocates an empty texture; the sub-image path
   errors instead), presenting a black/green frame as a good one.
   Reachability needs a malformed frame from the decoder or
   conversion path, so this is defence-in-depth. Likewise the
   destructor deletes GL objects and destroys the EGLImage in
   whatever context/display is current then (`:231-237`), and
   `dpy_` is captured once at construction; the header's contract
   (render thread, Nano's context current) is the only guard, in a
   tree that does switch EGL surfaces/contexts for the secondary
   display (`NanoMenuRender.cpp` around `:6604-6612`).

8. **Colour facts the shader ignores.** `spaceOf` maps
   `AVCOL_SPC_BT2020_CL` to the same matrix as NCL (`:140-141`),
   which is wrong for constant-luminance content; `color_trc` and
   primaries are never read, so PQ/HLG HDR (the P010 path's most
   likely 10-bit source) is matrix-converted with no transfer or
   gamut conversion and will look washed out, and chroma siting is
   ignored where the prime path passes siting hints to EGL. The
   import path shares most of this, so it is a copy-path parity
   note rather than a regression. Portability: on a GPU without
   fragment `highp`, `word()`'s `65280.0` arithmetic and the
   `vUv` interpolation run at `mediump` (`:71-75`), quantising
   coordinates to roughly two pixels at 1920 wide; the target Mali
   parts have fragment `highp`, so this only bites elsewhere.

9. **Nothing has ever run this file.** It is in no host test:
   `mk.d/media.mk` explicitly excludes `YuvCopy.cpp` and
   `GlConsumerLinux.cpp` ("need EGL and GLES, so they are not built
   here"), `yuvlayout_test` covers only the plan/matrix, and the
   G10 `-fsyntax-only` pass that is supposed to cover it is an
   unchecked `docs/linux/TEST-PLAN.md:348` item under OA-36
   ("written, not compiled yet", `:17`). This review's stub compile
   shows the file is syntactically sound against NDK EGL/GLES2
   headers with no `-Wall -Wextra` warnings, but shader compile/
   link on Panfrost, EGLImage aliasing visibility between the FBO
   render and the external-texture sample, the orientation claim
   (`YuvCopy.h:26-28`), and findings 1 and 5 all need the device
   check that has not happened yet.
