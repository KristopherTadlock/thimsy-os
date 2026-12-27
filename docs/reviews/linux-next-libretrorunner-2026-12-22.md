# Adversarial review: `nano/LibretroRunner.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (780 lines, header 147). Current
linux-next tip `b7f38abd` changes it +94/−37 (the padmerge56 merge:
8-port `RunnerInput` with device-subclass masking, controller
port-device types and multitap core options from RetroArch's remap
chain); that closes the port-count/subclass input gap and the
missing port-device call below, and nothing else. PR #164
(`af0ddc04`) leaves the file byte-identical, so the findings survive
#164. It is classified `[firmware]` / `[dropped-linux]` in
`nano/build/sources.txt:305-332` ("until plan Phase 5"): Linux gets
a generated stub, so this is firmware-only code in the shared tree.

Deduped against the NanoMenuShaders review (`compileShader`/
`linkProgram` here check no status at all — cited, not re-raised),
the NanoMenu review (Quick Resume caller shape), and the initial
adversarial review. This file is the in-process libretro frontend
for Quick Resume: dlopen a core in Nano's own process, load ROM +
SRAM + save state, run frames into Nano's EGL context behind the
fade, then snapshot state/SRAM back for the RetroArch handoff.

Evidence: full read of the file and header, the sole caller
(`NanoMenu.cpp:3532-3940`), `nano/libretro.h`, sources.txt
classification. Probes: `readFile`/`tryDecompressRzip` extracted
verbatim into an ASan+UBSan harness (directory read, RZIP chunk
shapes), the joypad shift under UBSan, and the frame-buffer size
arithmetic. No build or device run; no host test links this TU and
nothing in `nano/test/` or `tests/` names it.

## Verdict

The happy path is carefully commented and two past bugs are visibly
fixed in place (RZIP container never fed to `retro_unserialize`,
`abandon()` leaking a faulted core instead of re-entering it). The
weaknesses are lifecycle and identity around that path: a failed
restore still reports success and the handoff then overwrites the
original state/SRAM with the fresh boot; the crash guard covers
exactly one frame of a core running in Nano's process; teardown
leaves callable pointers into a dlclosed core; the extracted ROM is
"first directory entry that doesn't look wrong"; and frame geometry
from the core is trusted into unchecked size arithmetic.

## Medium-high

### 1. Failed restore boots fresh, then handoff overwrites the originals

`init()` treats every restore failure as non-fatal and returns true:
SRAM loads only on an exact size match (`:300-310`, silently skipped
otherwise — a `.srm` with an RTC footer or from a core build with a
different SRAM size never loads, and RTC memory is never read at
all), and a failed `retro_unserialize` only logs (`:356-363`). The
caller then plays the preview and, at handoff, unconditionally
snapshots back over the same files (`NanoMenu.cpp:3826-3827`,
results ignored). So a state that failed to restore — wrong core
build, corrupt RZIP, size drift — is replaced by a fresh-boot state,
and an unloaded SRAM by fresh SRAM: the resume point the preview
exists to protect is destroyed by the preview, with no backup and
no signal to the caller that restore failed. `init()` has no
out-parameter distinguishing "restored" from "booted fresh", so the
caller cannot even choose to skip the snapshot.

The snapshot itself is not atomic and races its reader: `writeFile`
(`:145-158`) opens `O_TRUNC` in place, follows symlinks, treats
`EINTR` as failure (leaving a truncated file), ignores `close()`
errors, and never fsyncs. The caller fires `do_launch` *before*
saving (`NanoMenu.cpp:3818`, deliberately, "in parallel"), so
RetroArch can open `.state.auto` while it is truncated or half
written; a power cut in the same window loses it outright. A failed
`saveState` (serialize size 0, write error) leaves the stale state
in place and RetroArch resumes from before the preview instead —
also silent, since the return values are dropped.

### 2. Crash guard covers one frame; teardown leaves dangling entry points

The core is arbitrary native code dlopened into Nano's process
(`:185`). Only the first `retro_run()` is guarded
(`trySafeFirstFrame`, `:583-604`), and only against SIGSEGV/SIGABRT:
`retro_init`, `retro_load_game`, `retro_unserialize` (fed a state
file), every subsequent `runFrame`, and `retro_serialize` at
handoff all run unguarded, so a core that faults on frame 2 — or in
unserialize — takes Nano and the panel with it, the exact failure
the guard's comment says it prevents. The guard itself longjmps out
of a faulted core into a process whose heap/locks may be mid-update
(SIGABRT from a core's own `abort()` included), installs
process-wide handlers with no thread check (a fault on any thread
during the window longjmps the UI thread's stack), and
`abandon()` then deletes GL objects on the assumption the context
survived.

Lifecycle after teardown is worse. `shutdown()` dlcloses the core
but nulls none of the function pointers (`:377-394`), and
`abandon()` nulls only unload/deinit (`:404-418`). `saveState`,
`saveSRAM`, and `trySafeFirstFrame` check only the pointers, not
`mInitialized` (`:583`, `:623`, `:632`), so calling any of them
after `shutdown()` jumps into unmapped code, and after `abandon()`
re-enters the faulted core the leak was meant to quarantine.
`sInstance` also still points at the runner after `abandon()`, so a
leaked core thread calling back writes input/GL state through it;
constructing a second runner steals `sInstance` (`:163-165`) and
the first runner's callbacks silently route to it. Failure paths in
`init()` call `shutdown()` before the core was ever loaded — and in
the missing-symbols path before `retro_init` — so
`retro_unload_game`/`retro_deinit` run on a core in a state the API
doesn't define (`:211-215`, `:268-281`). Only three symbols are
required (`:211`), but the six setters are called unconditionally
(`:218-223`): a core missing `retro_set_environment` is a null call,
not the clean refusal the check implies. `init()` twice leaks the
first handle and overwrites the pointers; `sysInfo.library_name`/
`library_version` are logged with `%s` unchecked for null
(`:232-234`).

### 3. Extracted-ROM identity is "first entry that doesn't look wrong"

For a fullpath core handed a `.zip`, the extracted ROM is the first
`readdir` entry whose name contains none of `.zip`/`.srm`/`.state`/
`.sav`/`.png` as substrings (`:241-264`): no match against the zip's
basename, no regular-file check, no extension or size check,
case-sensitive (`.ZIP` passes the filter and can be chosen as the
"extracted" file), and substring exclusion both over- and
under-shoots (a ROM named `x.png.gb` is skipped; a `.txt`, `.cfg`,
partial download, subdirectory, or a different game's ROM is
accepted). `readdir` order is filesystem order, so which game boots
in the preview — and whose state file then gets snapshotted over at
handoff (finding 1) — can change between boots. The caller went to
some trouble to verify the cached ROM's identity
(`NanoMenu.cpp:3393-3471`); this function discards it. If nothing
matches, the zip path itself is passed to a core that declared it
needs a real file.

Underneath, `readFile` (`:80-91`) is one unchecked `read()` into a
`st_size` allocation: short reads zero-pad silently (probe: a
directory "reads" as 1040 zero bytes, `size > 0`, so a directory
ROM/state passes the empty check and is handed to the core), a file
that grows between `fstat` and `read` truncates, and there is no
size cap on ROM or raw state — a multi-GB file in the cache is a
multi-GB allocation in Nano at boot. The RZIP path caps decompressed
size at 64 MiB (`:114`); the raw path and `retro_serialize_size()`'s
`adj` allocation (`:346`) have no equivalent.

### 4. Frame geometry and pixel format are trusted unchecked

`uploadFrame` (`:440-476`) does 32-bit unsigned arithmetic on
core-supplied dimensions: `width * height * bpp` for the staging
buffer wraps (probe: 65536×65536×4 computes 0), `pitch == width *
bpp` can alias, and `pitch < width * bpp` makes the row copy read
past the last row. There is no dimension cap and no pitch floor.
The libretro hardware-frame sentinel (`RETRO_HW_FRAME_BUFFER_VALID`,
`(void*)-1`) is not recognised — a core that renders to its own FBO
and passes the sentinel gets `memcpy`/`glTexImage2D` from address
-1; the environment handler returns false for HW-render requests,
but nothing stops a core from using the sentinel anyway, and
`SET_GEOMETRY`/`SET_SYSTEM_AV_INFO` are unhandled (the header even
defines `SET_GEOMETRY`), so a core that changes resolution or
aspect mid-game keeps the initial `mAspectRatio` forever — which is
also unvalidated: a NaN aspect ratio passes the `<= 0.01f` check
(`:289`) and propagates NaN into the quad (`:493-501`).

Pixel format is accepted verbatim (`:690-696`): any value returns
true and unknown values fall through to the RGB565 upload path, so
a core told its format was accepted renders garbage. The 0RGB1555
path — the default if a core never sets a format
(`LibretroRunner.h:135`) — uploads as `GL_UNSIGNED_SHORT_5_5_5_1`,
whose bit order (R in the high bits, alpha in bit 0) does not match
libretro's 0RGB1555 (zero in bit 15, blue in the low bits): red and
blue swap and shift, and alpha comes from blue's LSB. XRGB8888 is
handled by the shader swizzle; 1555 has no equivalent correction.

### 5. Environment answers diverge from the RetroArch it hands off to

The preview's job is to be the same session RetroArch continues,
but the environment is a fixed script: system/save directories are
hardcoded `/data/system/nano_cache[/rom]` (`:697-706`) regardless of
where the ROM/state actually came from, so BIOS lookup and any
core-side save writes go to a place the caller never named. Core
options are four hardcoded keys (`:713-741`) with values never
checked against the core's `SET_VARIABLES` declarations (a build
that doesn't offer `angrylion` gets it anyway), and every other
option takes the core default rather than the user's RetroArch
config — option-dependent serialize layouts then differ between
preview and RetroArch, compounding finding 1. Tip serves multitap
options from the game's options file; the general case stands.
`GET_AUDIO_VIDEO_ENABLE` claims audio+video enabled (`:759-761`)
while audio is dropped (`:540-549`), and `avInfo.timing.fps` is
logged and discarded: `runFrame` runs once per display vsync
whatever the core's rate, so a 50 Hz core plays 20% fast behind the
fade and its state advances accordingly. `rawCmd` is computed and
unused (`:688`); known commands arriving with the experimental bit
fall to `default`. Input at base is 2 ports, exact device-type match
only (a core asking with a subclass type, e.g. 257, reads all-zero
buttons), and `onInputState` shifts `mButtons[port]` by an unchecked
`id` (`:671`): probe-verified, `id >= 32` is shift UB under UBSan
and `id` 16-31 returns the sign bit of the int16 bitfield — button
15 pressed makes every id ≥ 15 read pressed. Tip's `RunnerInput`
fixes ports/subclass; the shift is inside it now and not re-checked
here.

## Medium

- **RZIP parser is lax where it matters.** Chunk inflated sizes are
  never checked against the header chunk size except in total,
  the version byte `data[6]` is unchecked, and trailing garbage is
  ignored — probe: a "version 9" container whose chunks inflate
  2+4+2 against a declared chunk size of 4, plus a trailing byte,
  decompresses "successfully" to misaligned state that is then fed
  to `retro_unserialize`. The pad/truncate retry (`:344-354`) runs
  a second unserialize on a core the first attempt may have
  half-mutated, with a zero-padded/truncated buffer whose only
  credential is size.
- **GL state and context identity.** `renderFrame` changes viewport,
  program, active texture and attrib arrays and restores none of
  them; `shutdown()`/`abandon()` delete texture/program names in
  whatever context is current, so after a context loss they can
  delete another owner's objects. `initVideoGL` runs inside
  `init()` with no current-context check, and `mInitialized` is set
  true even if program creation failed (link status unchecked —
  NanoMenuShaders review).
- **Callbacks assume the UI thread.** A core calling video/input
  callbacks from its own thread uploads GL off-thread and races
  `mButtons`; nothing documents or enforces the threading contract.
  `onLog` passes a possibly-null `fmt` to `vsnprintf` (`:767-772`).
- **Architecture.** The pure parts — RZIP parsing, input state,
  environment option policy, state/SRAM file handling — are static
  functions inside a firmware-only TU that includes `utils/Log.h`,
  GLES2 and hardcoded Android paths, so none of it is host-testable
  and Linux stubs the whole runner. That is the Phase 5 shape
  `sources.txt` already anticipates; until then the most
  state-destructive code in Quick Resume has zero tests.

## Cleared

RZIP decompressed-size cap and total-length check; a failed RZIP
decompress is never handed to the core; SRAM exact-size gate (the
gate is right, the silent skip + overwrite is finding 1); the
`abandon()` leak itself; input setters' bounds checks; analog-button
fallback to digital full-scale; duplicate-frame (`data == NULL`)
redraws the last texture; `writeFile`'s partial-write loop;
`saveState` refusing size 0; audio batch reporting frames consumed
for a null driver.

## Refactors, in leverage order

1. Make restore outcome explicit (`init` reports restored/fresh per
   state and SRAM) and never snapshot over a file that failed to
   load; write snapshots atomically (temp + rename + fsync) before
   firing the launch, and check the results.
2. Lifecycle state machine: required-symbol set includes the
   setters, teardown nulls every pointer and `sInstance`, every
   public entry checks state, unload/deinit only after load/init.
3. Run the core out of process (Phase 5) — or, until then, guard
   every core entry point, not just frame 1, with a watchdog.
4. Identity-verified extracted ROM (basename/extension/regular
   file, caller-supplied), and a bounded exact-read `readFile`
   (loop to EOF, cap, reject non-regular).
5. Validate frame dimensions/pitch/format, handle the HW sentinel
   and geometry/av-info environment commands, fix or drop 1555.
6. Extract RZIP/input/environment policy into a shared,
   host-tested core; directories and core options come from the
   caller's RetroArch config, not literals.

## Gaps

No build or device run; core behaviour (which cores set 1555, use
the HW sentinel, or fault after frame 1) is from the libretro API
contract, not observed cores. Tip assessed by diff; whether
`RunnerInput::state` bounds the joypad shift was not verified.
RetroArch's tolerance for raw (uncompressed) `.state.auto` written
over an RZIP-era file was not checked against RetroArch source.
