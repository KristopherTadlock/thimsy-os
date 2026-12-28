# libthimsy-plane

The plane hook that runs inside each game (`docs/linux/overlay.md` 2A, section 10). C11 with no
libstdc++, MIT, built for aarch64 and armhf. It is linked into Thimsy's SDL2, SDL3 and RetroArch's
`drm_ctx`, and given to other games as `LD_PRELOAD=/usr/lib/thimsy/libthimsy-plane.so`.

It has two parts. The **global shader** (OA-70, `docs/linux/global-shaders.md` 3) shows a shaded copy
of each game frame while a shader is on. The **menu plane** (phase O2, `overlay.md` 2A.3 to 2A.6;
written 2026-12-08 by the catch-up package PLANE-MENU, `overlay.md` 11.1) puts the frames of
`nano --overlay` on a spare display plane inside the game's own commits, holds the game under the
pause gate while the Quick Menu or the button map is up, and talks to the overlay over
`/run/thimsy/overlay.sock`. The overlay's side of that socket is OVERLAY-NANO's.

The **display extras** (written 2026-12-08 by the catch-up package PLANE-DISPLAY, `overlay.md` 11.4;
`DECISIONS.md` CU-PLANE-DISPLAY) act at a query or a mode set, never on a frame: with
`THIMSY_OUTPUT` naming a connector (docked) the game sees only that connector; the colour Nano
writes to `/run/thimsy/colour` goes on the game's CRTC as its CTM and GAMMA_LUT at its first mode
set, and again when the file changes; Refresh Rate Lock (`persist.gammaos.refresh.lock` and `.rate`, read once per
launch) sets a game's mode at the locked rate where the connector offers it; a plane another CRTC
shows is never the menu's (the docked ARC's Cluster0 on VP0); and the hook sends the `grid` and
`target` lines.

**Dual-Stack Display's stacked view** (DUAL-PANEL-c2, `DECISIONS.md` CU-DUAL-PANEL-9): with
`THIMSY_OUTPUT_BELOW` naming the panel under `THIMSY_OUTPUT`'s (the session's one lease of both,
CU-DUAL-PANEL-8), the game sees the top connector alone with one mode, the two panels stacked
(`src/core/stack.*`: the width of both, the heights added, the clock scaled so the refresh rate is
the panels'). Its mode set of that mode becomes the top panel's own mode on its CRTC and a mode set
of the lease's other CRTC at the frame's lower half (`y` = the top panel's height); each flip also
flips the other CRTC, with no event. A lower-CRTC flip the kernel refuses as busy (its last flip
still pending) is a frame that panel skips while the game goes on flipping; once the game has not
flipped for 2 frame periods (held at the gate, or stalled) the hook's thread sends that frame
again, so the two halves do not stay a frame apart, unless the game has removed the framebuffer or
set a mode since. A stacked game is refused the atomic cap, so it stays on the
legacy calls the view is made of, and gets no shader buffer. The cap is refused only once the
panels are known to stack: a game that asks for it before it has read the device has the hook
make those reads first, and keeps the cap when the panels do not stack. The colour file's colour goes on both
CRTCs, each by its own properties: the lower one's when it is first lit and when the file changes.
Panels of two widths, a lease of other than two CRTCs or the turned copy (at a quarter turn or at
180 degrees) leave the game the top panel alone. The game's touch is not remapped: each panel's
digitizer reaches it as its own evdev device with its own range.

| Part | Files | What |
|---|---|---|
| Core: the stacked view | `src/core/stack.*` | `THIMSY_OUTPUT_BELOW` read, the stacked mode from the two panels' modes, its name, the lower half's line (CU-DUAL-PANEL-9) |
| Core (pure, host-tested) | `src/core/fbtable.*`, `src/core/shadestate.*` | the game's framebuffers by id (ids are reused, so a stale import is never served); the shader path per launch (S1, S2, none), when a flip is shaded, the re-shade while the game is paused, the 10 s free, the `shader` line for overlay.sock |
| Core: the menu | `src/core/menu.*`, `src/core/menu_plane.*`, `src/core/menu_proto.*` | the path picker (a: a plane over the game; b: RK3326's cursor plane; c: a quad in the game's last pass; d: Nano's frame on the primary, then the game's put back) with its demotion counter (3 refusals of the menu plane); the menu plane picked from the planes' own data; the release bookkeeping, `shown` and `hidden`, the gate, the solo-commit timer, (d)'s put-back time limit and the heartbeat watchdog on an injected clock; the CPU Quick Menu's two buffers as two more slots, its hand-over with the overlay's menu; every overlay.sock and rescue.sock line |
| Core: Black Frame Insertion's cadence | `src/core/bfi.*` | parity item 15 (`docs/linux/design/parity-15-bfi.md`): the three keys parsed; per vblank, content (the held frame), black (always one after content, until the next frame is due) or the last frame again for a stalled game; dropped frames; 3 refused black refreshes in a second turn it off for the launch; on an injected clock |
| Black Frame Insertion's KMS side | `src/shell/bfi_kms.c` | while it runs, each game flip held and shown by the hook's thread at a content refresh through the interposers' own frame paths (the shader and the turned copy apply to shown frames only), always from a copy in the hook's own buffer, since the game reuses its buffer once its event comes (the turn's copy at 0 degrees where no shader or turn makes one); a commit that sets `IN_FENCE_FD` or `OUT_FENCE_PTR` is never held (BFI off for that launch); a black dumb buffer on the primary (Mode layer) or the CRTC's CTM or GAMMA_LUT at the Black Floor (ctm, gamma: an atomic game's; the colour file's back with the next frame); the thread waits for each vblank and commits right after it; a held flip's event queued for the vblank it would have shown at and given by the interposed `drmHandleEvent`, the game's fd woken by a vblank event with the hook's cookie; a game that never calls `drmHandleEvent` keeps its own events (the shown rate); a menu that pauses the game stops it, an overlay on its own plane over the running game does not (its changes ride on the frames BFI shows); off, one atomic load per flip and no thread wake |
| Real functions | `src/shell/real.c` | `RTLD_NEXT` lookups, and `dlsym` itself so libraries loaded with `dlopen` reach the hook |
| Interposers | `src/shell/interpose.c` | the display extras: `drmModeGetResources`, `drmModeGetConnector` and `drmModeGetConnectorCurrent` (the output filter, and the stacked mode on the top connector), `drmSetClientCap` (the atomic cap refused to a stacked game), the colour and Refresh Rate Lock at `drmModeSetCrtc` and at an atomic modeset commit (its `MODE_ID` too); `drmModePageFlip`, `drmModeSetCrtc`, `drmModeAtomicCommit` (with `drmModeAtomicAddProperty` and `drmModeAtomicFree` to find the primary plane's `FB_ID`), `eglSwapBuffers`, `drmHandleEvent` (Black Frame Insertion's events); record-only `gbm_create_device`, `gbm_device_destroy`, `eglTerminate`, `eglDestroyContext`, `drmModeAddFB`, `drmModeAddFB2`, `drmModeAddFB2WithModifiers`, `drmModeRmFB`, `drmModeCloseFB`. The gate waits at the top of the swap and the flips |
| The shader pass | `src/shell/shade_pass.c` | the hook's surfaceless GLES context on the game's display, framebuffer import by dma-buf, three scanout buffers on the game's GBM device (or dumb buffers), path S1 at the flip, path S2 at the swap with the game's GL state saved and restored |
| The menu's KMS side | `src/shell/menu_kms.c` | dumb buffers and `ADDFB2`, VOP2's linear set, Nano's AFBC buffers imported, the universal-planes and atomic caps set at the first summon, the legacy flip turned into an atomic commit while the menu changes, the menu added to an atomic game's commit, blocking event-free solo commits, `drmModeSetPlane` and a vblank for (b), the primary taken over and put back for (d), the frozen frame, the mode set, the core's events as lines |
| Path (c) | `src/shell/menu_quad.c` | one blended quad of the menu buffer in the game's context at its swap (after S2), or, while the flip shows a buffer of the hook's own (S1's, the turned copy's), in that one after the last pass, with every GL state it touches put back |
| The hook's thread | `src/shell/hook.c` | inotify on the store and on the colour file (applied again on a change), the `target` line, compiles in a shared context, the re-shade while paused (an atomic solo commit where the cap is set), freeing; the overlay's connect (once a second while it is absent), its lines, the watchdog and the solo commits |
| Follow Screen's samples | `src/shell/sample.c`, `src/shell/shade_pass.c` (`tp_shade_sample_locked`) | while the overlay asks: the game's last frame (or the shown copy) drawn into an n x n target with nearest texels in the hook's frame context and read back into the shared samples, paced at the asked rate; the context is not freed while it samples (W40-D12b) |
| The pixel grid's worker | `src/shell/grid_worker.c` | a second thread at normal priority that runs the shared decisions (`nano/shade/BorderGrid.h`: the reader of an emulator's border ring, and the tracker) on the lines and profiles paths S1 and S2 read back, and hands back the locks and what to read next; the flip never waits for it (CU-BORDER59-7) |
| overlay.sock | `src/shell/overlay_link.c` | the client: connects from the hook's thread, sends and receives lines with their dma-buf fds, and re-sends the last `shader`, `grid`, `target` and `path` lines after every connect |
| rescue.sock | `src/shell/rescue_link.c` | the CPU Quick Menu's client (`thimsy-rescue`, `docs/linux/overlay.md` 8.1): connects from the hook's thread when `THIMSY_RESCUE_SOCK` is set, once the game has attached; hangs up at a new mode so the rescue asks for new buffers |
| Dual Screen's lease | `src/core/lease.*`, `src/shell/lease.c` | DUAL-1 (`docs/linux/DECISIONS.md` CU-DUAL-4): with `THIMSY_DRM_LEASE_FD` naming the game's inherited DRM lease, `open()`, `open64()`, `openat()`, `openat64()`, `__open_2` and `__open64_2` give a copy of the lease for `/dev/dri/card0` (not with `O_PATH`; `O_CLOEXEC` kept), so the game's own KMS code is master of its own screen; every other path is the real function after one compare. Only a preloaded hook comes before libc; Thimsy's SDL and RetroArch, which link it, call `thimsy_plane_open_card` (DUAL-1b1, CU-DUAL-8) |
| Keep Running's re-target | `src/core/retarget.*`, `src/shell/retarget.c` | parity item 19 (`docs/linux/DECISIONS.md` KEEPRUN-3): a kept game's lease is revoked while it is parked; at its first flip, mode set or commit that fails as a revoked lease's call does (`EACCES`, `ENOENT`, `EINVAL`, `EPERM`) with `THIMSY_DRM_LEASE_FD` and `THIMSY_STAGE_SOCK` set, the hook asks stage.sock for `lease`, exports the framebuffers it recorded while the old file holds them, puts the new lease at the old descriptor's number (`dup3`), imports them there and makes the framebuffers and the game's mode blobs again, lights the screen once with the game's last mode, and makes the call again; the game's old ids are mapped from then on, through a second park and resume too, and a number the new lease gives out while the game still holds it reaches the game as one of the hook's own (one branch while none is). The bars, the colour and Black Frame Insertion start afresh on the new lease; BFI, which answers a held flip itself, lets the first flip after each start through, so a lost lease is found. A program that opens the card afresh after the resume (its video started again, or a new process of the launch) never gets as far as a failing call, since a revoked lease lists no screen: the open itself asks for the new lease then, puts it at `THIMSY_DRM_LEASE_FD`'s number and, where the stage named the screen, tells it `lease shown` (`tp_retarget_reopen`). Open: resumed on another screen, such a program still turns its picture by the launch's `THIMSY_PANEL_ROTATION`, so it is turned wrong where the two screens' rotations differ. The new lease may be of another screen (a TV unplugged or plugged in while the game was parked): the kernel then gets that screen's CRTC, connector and preferred mode for the game's own, and each frame goes out as the turned copy does, fitted into that mode and turned for it (one GPU pass a frame, only there); an atomic game's commits become flips and mode sets, and a program whose turn the hook owns (Vulkan) goes by that copy too, never by a plane, with the hook's own GL. The hook tells the stage `lease shown`, or `lease refused` when it cannot copy the frame (no GL at all) or the screen takes no mode, and the stage closes the game with its save. Buffers never put in a framebuffer before the park keep their old handles (device check 2) |
| The links' transport | `src/shell/seqpacket.c` | both clients' connect (the server's uid checked), send and receive, never blocking |

**Hidden costs nothing new.** With the shader off, the menu hidden and Black Frame Insertion off,
every interposer is a pass-through: a call, four flag checks (the shader, the gate, the menu's live
flag, BFI; atomic loads) and the real function; `drmHandleEvent` checks BFI and its event queue. The hook's thread sleeps in `poll()` with no timeout while the overlay is
connected and the menu hidden, with a shader on too once the screen shows its settings; after
the shader went off it wakes once a second until its buffers are freed, 10 s later (a game the hook turns
goes on using them, so there it is once a second until the game ends).

## overlay.sock

`SOCK_SEQPACKET`; one message is one line, at most 256 bytes; dma-bufs travel as `SCM_RIGHTS`. The
one definition is `src/core/menu_proto.h`; both ends follow it.

| Direction | Line | Meaning |
|---|---|---|
| hook → overlay | `hello 1 <pid>` | at connect |
| hook → overlay | `buffers <first> <n> <format> <modifier> <w> <h> <pitch> <alpha>` + n fds | the hook's linear dumb buffers; `<first>` 0 (the menu plane's set) or 3 (VOP2's linear set) |
| hook → overlay | `alloc <first> <n> <format> <w> <h> <alpha> <mod>[,<mod>...]` | VOP2's Cluster0: Nano allocates the set with one of these AFBC modifiers |
| overlay → hook | `buffers <first> <n> <format> <modifier> <w> <h> <pitch> <alpha>` + n fds | Nano's answer to `alloc` |
| hook → overlay | `use <first>` | the set Nano draws into from now |
| overlay → hook | `frame <idx>` | buffer idx holds a finished frame (its fence has signalled) |
| hook → overlay | `release <idx>` | the commit that replaced idx has completed |
| overlay → hook | `show`, `hide` | the menu up or down |
| hook → overlay | `shown`, `hidden` | the commit that put it up or took it down has completed |
| overlay → hook | `pause on`, `pause off` | the gate |
| overlay → hook | `heartbeat` | every 500 ms while shown or while `pause on` holds; any line counts |
| hook → overlay | `path <a\|b\|c\|d\|none> <reason>` | how the menu reaches the screen; Nano renders (a), (b) in the buffers' alpha, (c) premultiplied, (d) opaque |
| hook → overlay | `frozen <format> <modifier> <w> <h> <pitch> <offset>` + 1 fd | path (d)'s paused frame (shaded when a shader is on) |
| hook → overlay | `shader <status> <reason>` | the global shader's state: `sys.gammaos.shader.status`, `sys.thimsy.shader.reason` |
| hook → overlay | `grid <state>` | the pixel grid's locks (`pg_format_state`'s text, then ` border=held`, `border=detail` or `border=same-size` while an emulator's border ring is known) while `crop.debug` is on: `sys.gammaos.shader.crop.state`. Sent by the grid's worker at each lock change (PLANE-DISPLAY) |
| hook → overlay | `target <surface\|composition>` | a custom preset's resolved target: `sys.gammaos.shader.custom.target_now`. Sent by the hook's thread while a custom type is chosen, when it changes (PLANE-DISPLAY; the menu's Apply To, else surface until the hook reads a bundle's own target) |
| overlay → hook | `turn <delta>` | A program that took its turn only at its launch: the hook's copy turns its frames by `delta` more (0, 90, 180 or 270, counter-clockwise as `THIMSY_PANEL_ROTATION`), fitted into the panel with black bars; 0 turns the copy off (ORIENT-APP-3) |
| overlay → hook | `rotation <deg>` | The same change for a program that turns itself: the new launch rotation, not a difference, and no copy. Thimsy's SDL reads it before its next swap; for RetroArch it turns the hook's shader with the game (ORIENT-APP-3) |
| overlay → hook | `sample <n> <fps> <prefx>`, `sample off` | Follow Screen over the game (W40-D12b): sample the game's frame (prefx 1) or what the panel shows (0) into n x n pixels, fps times a second; or stop. Sent at connect and on a change while Follow Screen is on |
| overlay → hook | `shot <n>` | the Control Center Screenshot tile (parity-09): one picture of what the game's panel shows, upright |
| hook → overlay | `shot <n> <w> <h> <stride>` + 1 fd, or `shot <n> fail <why>` | the shot: a sealed memfd of RGBA8888 rows; why is `no-frame`, `no-context` or `memfd` |
| hook → overlay | `samples <n>` + 1 fd | the shared samples: a sealed memfd (`tp_sample_bytes`), two slots under a seqlock the overlay reads with `tp_sample_read`; sent once a connection, and again for a new n |

## rescue.sock

The CPU Quick Menu's link (W40-D13). The same transport; the hook is the client again and
`thimsy-rescue` serves it (`nano/platform/linux/rescue/RescueSocket.h` is its side). The lines are in
`src/core/menu_proto.h` too.

| Direction | Line | Meaning |
|---|---|---|
| hook → rescue | `hello <w> <h> <rot>` | at connect: the buffers' size (the game's mode) and the turn from the picture to the panel |
| rescue → hook | `alloc` | make the two buffers |
| hook → rescue | `buffers <w> <h> <stride>` + 2 fds | two linear XBGR8888 dumb buffers |
| rescue → hook | `frame <idx>` | buffer idx (0 or 1) is painted |
| hook → rescue | `presented <idx>` | the commit that showed it returned |
| rescue → hook | `show`, `hide` | the CPU menu over the game, under the gate, or the game again |

`THIMSY_MENU_PATH=a|b|c|d` forces a path (device checks Z2 and Z10). `THIMSY_PLANE_DEBUG=1` logs
to the game's stderr. `THIMSY_OUTPUT=<connector>` (docked, from the launcher) is the only
connector the game sees; `THIMSY_OUTPUT_BELOW=<connector>` (a Dual-Stack Display game on two
panels, from the session) stacks that panel under it; `THIMSY_COLOUR_FILE` moves the colour file (the tests).

## The colour file

`/run/thimsy/colour`, written by Nano's Linux Display (DISPLAY-2), replaced by rename; text, in
DISPLAY-2's format (`linux/docs/display-colour.md`; `DECISIONS.md` CU-DISPLAY-2-7 and
CU-PLANE-DISPLAY-2):

```
thimsy-colour 1
matrix m00 m01 m02 m10 m11 m12 m20 m21 m22   the cross-channel part (Saturation, Reading Mode)
gains r g b                                  calibration and Night Light, without the dim, 0 to 1
dim f                                        DC dimming; 1 when off, or docked
output panel                                 optional (DISPLAY-2 does not write it): the output it
                                             was made for; elsewhere it is not applied
```

All numbers are decimals, read without the C library's locale. The hook composes them as Nano does
for its own CRTC: with a CTM and a GAMMA_LUT, CTM = `matrix` and the GAMMA_LUT = `gains * dim` as a
ramp per channel of the CRTC's `GAMMA_LUT_SIZE` entries; with a CTM alone, CTM = diag(`gains * dim`)
x `matrix`; with a GAMMA_LUT alone, the GAMMA_LUT = `gains * dim`. A part that is the identity is
cleared. A line the file leaves out is the identity (`matrix`) or 1 (`gains`, `dim`).

## Nano's keyboard

`thimsy_plane_osk_open(type)` (or `thimsy_plane_osk_open_text(type, text)`, which opens the
keyboard on the field's text, as Android's apps prefill it: Cog's fields and address prompt),
`thimsy_plane_osk_poll(text, cap)` and `thimsy_plane_osk_close()`
(`thimsy/plane.h`) ask Nano's overlay for its keyboard over nano-144's keyboard bridge, unchanged
(`nano/NanoMenuOverlay.cpp`, "osk bridge"; `DECISIONS.md` CU-KEYBOARD): the field's file in the
bridge folder (`THIMSY_OSK_DIR`, default `/run/thimsy/osk`, `nano:library` 2770), then
`sys.gammaos.nano.osk_type` (`text` or `password`) and `osk_req` as files there, each written as the
store writes a key (ROOT-ORDERS-4). One request is out at a time: a second open answers 0 until the
first has ended, and only the caller told 1 polls. The texts are removed when the request ends,
however it ends, as they may be a password. Poll answers shown, commit (with the text, cut at a
whole UTF-8 character), cancel, or none. Ids are
`ime-<CLOCK_MONOTONIC ms>`, so Nano drops one a game left behind; the client gives up when Nano has
not taken it in 3 s. A keyboard Nano has up has no time limit; if the overlay goes away meanwhile
(the hook's `overlay.sock` closes: it exited, or the stage killed it to start it again) the next
poll answers cancel, since the overlay started in its place knows nothing of the request. Thimsy's
SDL2 and SDL3 are the clients (`SDL_kmsdrm_thimsy_osk.c`). `core/osk.c` is pure; `shell/osk.c` uses
libc only.

## Tests

- `make check` (no libdrm or GL needed, AddressSanitizer and UBSan): `tests/core_test.c` (the
  framebuffer table, the shader's decisions) and `tests/menu_test.c` (the lines, the plane picker
  against each family's planes, the menu's state machine on an injected clock) and `tests/osk_test.c`
  (the keyboard's requests, and the calls against a temporary store and folder playing Nano).
- `make check-shell` (the libdrm, GBM, EGL and GLES headers only, UBSan): `tests/shell_test.c` runs
  the hook as a shared library over the fakes in `tests/fake/` (libdrm, GBM, EGL and GLES that log
  every call and report misuse), with the test as the game and as the overlay on a real socket:
  hidden pass-through byte for byte, the converted flip, the gate and solo commits, the watchdog,
  the demotion, a process name starting with X, path (b), (d)'s put-back, the mode set, Cluster0's
  AFBC set, the video reinit with a shader on, and Thimsy's SDL's gate listener (told once per
  change, by the hook's thread with its lock released; SDL-PATCH); SHADE-CHAIN's plane rectangle and
  the no-float status; and PLANE-DISPLAY's scenarios: the output filter
  (and an unplugged or unnamed output), the colour on a legacy and an atomic game (DISPLAY-2's
  file, a CTM with a GAMMA_LUT and a CTM alone, a change during the game), Refresh Rate Lock
  (taken, not offered, off; an atomic game's later, `TEST_ONLY` and refused commits), the docked menu plane (and
  Cluster0 busy on the other CRTC), and the `target` line. The fake KMS has connectors, the CRTCs'
  colour and mode properties, and property blobs for them.

Builds are paused (OA-36): the C is written, not compiled.

## Device gates

Before O2 goes past its host tests (`overlay.md` 12): **Z0** (the plane dump), **Z1** (the
two-plane commit and each family's alpha form), **Z2** (the legacy flip turned atomic), **Z5** (a
game on Cluster0 with the menu on Esmart0), **Z8** (the gate and the solo commits over a paused
game, RK3326's win2) and **Z9** (summon latency). PLANE-DISPLAY adds Z0's docked dump and the
display checks in `TODO.md` ("Catch-up PLANE-DISPLAY").
