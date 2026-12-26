# Adversarial review: `nano/NanoMenuDrm.h` (424 lines, 2026-12-22)

Single-file review #411 from the line-count queue, real issues only, deduped
against PR #160's earlier reports — in particular `NanoMenuDrm.cpp` (flip
thread, capped ioctls, PRIME/AFBC partial setup, stale caches, turned-panel
resolve call sites, canvas-matrix stale state), `Display.cpp`,
`DisplayOverlayPlane.h` and `NanoMenuOverlay.cpp`; none of those findings is
repeated below. Reviewed at queue base `373eaef6` with its implementation
(`NanoMenuDrm.cpp`, `NanoMenuDrmBuffers.h`, host fake `DrmHost.cpp`) and
callers (`NanoMenu.cpp`, `NanoMenuRender.cpp`, `NanoMenuInput.cpp`, firmware
and Linux `Display` seams). Tip `6ec58779c` deletes the DraStic-only surface
from this header (AFBC/Cluster plane fields, `sDrmFrameSync`,
`sDrmLowLatency`, `sDrmAfbc*`, pacer/probe/fence-ready declarations; 424 →
~385 lines) and changes `nanoSetCanvasTurn`'s signature; findings that only
concern the deleted surface are marked as such, the rest apply unchanged at
the tip. Review only, no fixes.

## Verdict

The header is the contract for the shared KMS display layer, and as a
contract it under-specifies almost everything that matters: 55 `extern`
mutable globals (47 at the tip), raw hook pointers, POD structs with
sentinel conventions, and two inline present functions — with ownership,
thread, lifetime and valid-range rules living in comments, in the `.cpp`,
or nowhere. The platform-hook seam itself is well documented and is the
right shape. The one functional bug is in the inline present pair: it
renders into the ring cursor's slot but flips slot 0.

## Medium-high

### `drmFrameBegin`/`drmFrameEnd` render into the cursor slot, flip slot 0
`:234-247,346-381`; `NanoMenuDrm.cpp:1688-1691,3076-3078`;
`NanoMenuRender.cpp:8052,8084`; `NanoMenu.cpp:2029,3864,4039,6335`

`drmFrameBegin()` binds `drmBindNextFbo()`, which binds
`sAhbTarget` = `sAhbRingPrimary[sRingRenderIdx]`. `drmFrameEnd()` resolves
turned targets at `sRingRenderIdx`, then calls `drmFlipAll()`, which is
`drmFlipRingSlot(0)` unconditionally. The pair therefore only presents what
was drawn when the cursor happens to be 0. The header asserts "when ring
mode is disabled `sRingRenderIdx` stays 0", but nothing resets the cursor
when the home's XMB ring (`NanoMenuRender.cpp:8084` advances it every frame)
hands over to a splash loop that uses this pair — the libretro quick-resume
preview, the loading/exit splashes, the dual-panel QR splash (which also
binds `sAhbTargetSecondary`, i.e. the cursor's secondary slot, and flips
slot 0's). After any home ring use the cursor is arbitrary in 0–4 and
`drmFrameEnd` never advances it, so the splash redraws the same unseen slot
every frame while slot 0's stale home frame stays on both panels for the
whole splash. The drastic QR loop avoided this only by binding
`sAhbRingPrimary[renderIdx]` directly instead of using the pair. Fix shape:
the pair takes/returns the slot (bind, resolve and flip the same index), or
`drmFrameBegin` pins the cursor to 0 and says so.

## Medium

- **Active-but-not-zero-copy frames are silently dropped by the same pair**
  (`:346-381`). With `sDrmActive && !sDrmZeroCopy` — splash lit the panels
  but `drmSetupZeroCopy` failed or has not run — `drmFrameBegin` binds
  nothing (the caller draws into whatever FBO was last bound) and
  `drmFrameEnd` is an explicit no-op ("would need width/height. Skip.").
  Neither returns a status, so splash/loading callers loop at full rate
  presenting nothing, with the dumb-buffer splash frame frozen on screen
  and no log. The dumb-buffer present path exists (`drmPushFrame`,
  `drmFlipRingSlot`'s blit branch is gated on zero-copy too); the inline
  pair should route to it or report failure so callers can fall back to
  `eglSwapBuffers`/exit. Survives at the tip unchanged.
- **No ownership/thread/lifetime contract for the 55 externs**
  (`:145-293`). `sDrmDisplays` is a publicly mutable `std::vector`:
  `drmTryAddDisplay` `push_back` (rescan, main loop) can reallocate under
  any `DrmDisplay&`/pointer a caller holds (e.g. `FakeDisplayDrm.cpp:66`
  returns `&sDrmDisplays[idx]`), and `sDrmPrimaryIdx` defaults to 0, which
  is not a valid index when the vector is empty — some callers check
  (`NanoMenu.cpp:492`), `drmTakeSize` (`:476`) relies on its callers
  having checked. `sVsyncEnabled` is a tri-state (-1 = unread) that the
  header never mentions; three call sites each open-code the lazy prop
  read. `sCrtcIds`/`sCrtcPending`/`sCrtcTrackCount` are writable by anyone,
  and `drmCrtcSlot` loops to `sCrtcTrackCount` unclamped, so a stray write
  past `kMaxCrtcTrack` is an out-of-bounds read/write in the tracker.
  Which thread may write `sDrmFlipH/V`, the hooks, or the ring cursors is
  stated for two hooks and nothing else. This is the header-side root of
  several `.cpp` findings already filed; the fix is a session object or,
  short of that, accessor functions plus stated rules.
- **`drmEarlySplash(existingFd)` ownership is unstated** (`:311`). The
  implementation takes ownership in all paths — it closes the fd on probe
  failure, on no-displays, and eventually in `drmReleaseEarly`/`drmStop`;
  the host fake closes it immediately. Current callers happen to
  relinquish correctly (firmware `Display.cpp:70-71` sets its copy to -1;
  Linux `DisplayKms.cpp:161` drops it), but a caller reading only the
  header could reasonably keep and later close/reuse the number — a
  double-close of a possibly reused fd. One line in the header ("takes
  ownership, also on failure") closes it. Same shape, smaller:
  `drmCreateDumbBuffer`/`drmAllocAhbTarget` leave `*out` untouched on
  failure and neither header says so (the buffers header does, for the
  latter); `drmBuildInstallMatrix`'s `degrees = -1` sentinel and
  non-quarter-turn behaviour are only in the `.cpp`.

## Medium-low / low

- **POD structs rely on every construction site remembering `= {}`**
  (`:47-109`). Only the plane/Cluster fields of `DrmDisplay` have default
  member initialisers; `DrmBuffer`, the rest of `DrmDisplay`, and
  `AhbRenderTarget` default-initialise to garbage. All in-tree
  constructions do value-initialise (both ring arrays, `DrmDisplay d = {}`
  in splash and host, `SecondScreenSeam` slots), so this is latent — but
  the sentinels are exactly the fields a future site would trust:
  `dmaFd`'s sentinel is -1 while a value-initialised struct gives 0, a
  valid fd (stdin); `ahb == nullptr` and `drmFbId == 0` are the
  slot-exists tests. Probe below confirms the garbage. Default member
  initialisers (`dmaFd = -1`, pointers/`fbId`/`mapped` zero) make the
  safe thing the default. `DrmBuffer`'s zero-copy fields
  (`dmaFd`/`eglImage`/`glTexture`/`glFbo`) are in fact dead: written once
  to sentinel values in `drmCreateDumbBuffer`, read nowhere — the header
  comment advertises a path that does not exist.
- **Host fake does not define the whole header surface**
  (`:254-293` vs `platform/host/DrmHost.cpp`). `sDrmPlatformOutput`,
  `sDrmOutputConnector` and all seven hook pointers have no definition in
  the host implementation (still true at the tip), so any host-linked TU
  that references one fails to link, while the same TU links on firmware
  and Linux. Nothing host-linked references them today, which is why it
  has not bitten; it is a drift trap the next platform-seam user will hit
  as a link error far from its cause. Defining them (false/0/nullptr) in
  `DrmHost.cpp` is three lines.
- **Header comments contradict the implementation** (base only; the
  surface is deleted at the tip). `sDrmFrameSync` is documented "off by
  default" and as delaying the *primary* flip (`:177-184`), while the ring
  comment says it delays the *secondary* (`:131-140`) and both
  implementations initialise it `true`. `drmSetPacerLocked`'s trailing
  comment (`:323`) splices in `drmDeferDrainActive`'s description,
  leaving neither contract readable. Anyone tuning dual-panel sync from
  the header would change the wrong thing in the wrong direction.
- **Include/namespace surface** (`:20-39,42`). Every includer — including
  Linux and host TUs — gets EGL, GLES2, libdrm and
  `android/hardware_buffer.h`, and everything lands in `namespace
  android` with generic names (`getEglConfig`, which `NanoMenuOverlay.cpp`
  forward-declares by hand rather than including this header — a second
  copy of the signature to drift). `size_t` is used without `<cstddef>`
  (arrives transitively today). `GAMMAOS_NANO_HAVE_NEON` is defined
  unconditionally from `__aarch64__`, so a TU compiled
  `-mgeneral-regs-only`/no-SIMD that includes the header and uses the
  macro would enable intrinsics the flags forbid; only
  `NanoMenuDrm.cpp` consumes it today. `drmAllocAhbTarget` is declared in
  both this header and `NanoMenuDrmBuffers.h` (acknowledged there, but
  two declarations to keep in sync).

## Checked and cleared

Index-taking entry points bounds-check in the implementation
(`drmFlipRingSlot`, `drmResolveTurnedTargets`, `drmSlotFenceReady` — the
last deleted at the tip); the unchecked index is the macro/cursor pair
above, not the functions. Hook return values that index arrays are
bounds-checked at the call sites (mode picks, per the `.cpp` review;
mount-turn hook results are validated to 0/180 before use). The unguarded
`PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC` typedef is a same-type
redeclaration where `eglext.h` already provides it, which C++ permits.
`static constexpr` ring depth/track cap have internal linkage but are
only used as array sizes and comparisons. `AHB_RING_DEPTH = 5` sizing
arithmetic in the comment is consistent with the present-lag the render
loops use.

## Probes

Stub-header compile on this machine (no system EGL/drm headers): the
header compiles standalone and double-included under
`g++ -std=c++17 -Wall -Wextra -Werror` with minimal EGL/GLES2/drm/AHB
stubs. A runtime probe default-initialising the structs confirms only
the plane/Cluster fields are initialised — `DrmDisplay`'s
`crtcId`/`connId`/`activeBuffer`/`buffers[0].dmaFd`/`mapped` and
`AhbRenderTarget`'s `ahb`/`drmFbId`/`scanFbo`/`w` are garbage
(`-Wuninitialized` fires), while `planeId == 0` and
`clConfigured == false`. Declaration/definition parity was scripted
across header, `NanoMenuDrm.cpp` and `DrmHost.cpp`: all 41 functions
defined in both; the 9 missing host variables above are the only gaps.

## Gaps

No device or host run of the real code; the cursor/slot mismatch is from
code reading (cursor assignments enumerated tree-wide: only the two ring
loops and `drmStop` write it, none on splash entry). Whether the
home→splash transition in the shipped flow always passes through
`drmStop` (which resets the cursor) on some paths was not traced through
every launch route — the libretro QR and loading splashes run in-process
after home rendering on the paths read. Dedupe by report text.
