# The Quick Menu and the button map over a running game on Linux

Date: 2026-11-30, revised the same day after a review (eleven findings: the fallback cache, ports and `uinput`, the per-family fallback, padd's intercept, the hotkey while the menu is shown, keys sent while the menu has focus, the game's run state, the plane table, cleanup and priority, missing Android rows, and recovery gaps). **Revised again on 2026-11-30 for the owner's answer on Q12** (OA-69: "no extra GPU load on every frame"): the per-game compositor leaves the per-frame path, and Nano's menu reaches the screen on a spare display plane inside the game's own page flip (section 2A). The plane table was rewritten from the kernel source, and the owner's other OA-69 answers are reflected where they touch this design. **Revised once more on 2026-11-30 after a review of that revision:** the hook stays pure pass-through while hidden (the rotated blit and the Cluster0 rotation move into Thimsy's SDL, 3.3), the Snapdragon portrait panels and their SDE rotator are added, the RK3588 and RK3576 rows and the H700 panel and alpha facts are corrected, the muOS precedent is stated exactly, the RetroArch widget gap and the buffer gaps are closed, and every known divergence from Android is listed in 5.1. **Revised on 2026-11-30 for OA-71** ("The button overlay should pause the game too"): the button map now pauses the game, as the Quick Menu does, so the paths, costs, targets and checks under the map are the Quick Menu's. **Revised on 2026-11-30 for OA-72** ("Linux and android should have the same behavior"): the pause's shared half (when the game is held, Close Game, the setting) is written in Nano for both builds, and Android's mechanism is described beside Linux's (2A.5, 2A.8). Status: **design** for Linux; **phase O2's hook side is written** (2026-12-08, catch-up package PLANE-MENU, uncompiled; section 11.1), **and so is its Nano side, `nano --overlay`** (2026-12-08, OVERLAY-NANO, uncompiled; section 11.2). Nothing in it has been built or run; builds are paused (OA-36). This is the design that OA-68 names. Claims not checked against code or a source are marked *(guess)*. Line numbers are for the `linux` branch at `c083bbf`. Kernel facts are from mainline 7.4-rc5.

**The requirement.** The owner, 2026-11-30: "Work on the overlay. This is a core feature. Quick menu and button overlay have to work on linux when a game is running." This builds on:

- OA-66 A75: Linux v1 has the Nano Quick Menu over a game.
- OA-67: the light package. That is the RetroArch cores, DraStic (a closed standalone binary), PPSSPP standalone, flycast, ScummVM and PortMaster ports.
- OA-68: the Quick Menu and the button map must work over every game Linux runs, standalones and DraStic included. OA-68 reopens D4 and `linux_handheld_plan.md` 5.3 where they cannot deliver that.
- OA-69 (the owner's answers to section 14): Q12 reopened, "research a display path that adds no GPU work per frame"; Q14, the controls must behave identically on Android and Linux; Q4, the game pauses while the Quick Menu is open.
- OA-70: every Android global shader is in Linux v1, run by this hook inside the game while a shader is on (section 2A.7; the design is [`global-shaders.md`](global-shaders.md)); games are not shown a pretend landscape screen, so the rotation contract in 3.3 stays.
- OA-71: the button map pauses the game too. Both overlays over a running game pause it while shown, on Android and on Linux. This replaces OA-69 Q4's "the button map does not pause".
- OA-72: one behaviour on both builds. Android pauses the game under the Quick Menu and the button map now, in Nano (uncompiled until the next build window); the decision logic is shared (2A.8).

**How the design was chosen.** Two complete designs were written from the same facts. Three judges scored them, each through a different lens:

| Judge's lens | Thimsy Stage (per-game compositor) | Lessor Nano (DRM leases) |
|---|---|---|
| Coverage and robustness | **8** | 5.5 |
| Performance, latency and battery on G31 devices | 4.5 | **8** |
| Android parity, reuse, risk and effort | **7.5** | 5.5 |

Two of the three judges chose the Stage, and the first version of this document took it as its base. **That table is kept as history.** The owner then rejected any design that adds GPU work on every game frame (OA-69 Q12), naming the ARC-D's portrait panel, which the Stage would rotate with a GPU composite when direct scanout missed. Research showed a third design that beats both on that lens: the compositor leaves the per-frame path. The game keeps D4's hand-off and flips its own frames, already rotated in the final pass it does anyway, and a small hook inside the game adds Nano's menu buffer to the game's own commit on a spare display plane (section 2A). muOS ships plane injection on H700 today, but only into games that already commit atomically; it has no precedent for the legacy-flip conversion at the core of path (a), and check Z2 is the gate for it (2A.4).

What stays from the Stage design: the session's launch path and per-launch cgroup, the supervisor (`thimsy-stage`, no longer a compositor in v1), `stage.sock`, the close ladder, the RetroArch stdin pipe, the run-state reasons, padd's hotkey layer and intercept lease, the separate `nano --overlay` process, and the four recovery guards. The compositor itself is kept only as the O7 fallback for apps that cannot run on KMS.

---

## 1. The design in one page

```
 boot ──> thimsy-session (root) ──> Nano (home, bare KMS/GBM, DRM master)       unchanged: D4, REV4-1
              │      ^ launch request, then Nano exits
              │
              ├── per launch: cgroup thimsy/launch-<n>/{stage,game}
              ├──> thimsy-stage  (user nano; a supervisor: never opens the card in kms mode)
              │       ├── child: nano --overlay (parked): EGL on the render node; no KMS, no Wayland
              │       │          serves /run/thimsy/overlay.sock: menu buffers as dmabufs; show, hide, frame, release, pause, heartbeat
              │       └── /run/thimsy/stage.sock  (close, pause, resume, RetroArch commands, heartbeat, status)
              └──> the game  (user nano; DRM master as in D4; + uinput for ports only, OA-45), forked at the stage's request
                      renders already rotated to the panel, in its own final pass; flips its own frames
                      libthimsy-plane inside it (linked into Thimsy's SDL2, SDL3 and RetroArch; LD_PRELOAD for others):
                        menu hidden: every flip passes through untouched
                        menu shown:  Nano's buffer rides the game's flip on a spare plane

 thimsy-padd ── Thimsy Gamepad (uinput) ──> game (evdev)
      │  hotkey chord layer (ported from PhoneWindowManager)
      ├── summon record on the tap (type 0xF5, code 1/2/3) ──> nano --overlay  (wake < 1 ms)
      ├── intercept on at the summon, held as a lease by the tap connection: held buttons released, game's pad silent
      └── hotkey actions ──> stage.sock (RetroArch commands) or keys on "Thimsy Keys"
```

- **Home screen: unchanged.** Nano runs on bare KMS/GBM as DRM master with no compositor, so D4 and the 3 s boot target stay. Nano exits on every launch (REV4-1).
- **A launch goes through the session.** Nano writes a launch request and exits. The session, which is root, starts the stage once Nano has gone, and later forks the game at the stage's request, with the `uinput` group only for ports (OA-45). Every launch gets its own cgroup (section 4.4).
- **Game: DRM master in `kms` mode, as in D4's hand-off.**
  - Its own GBM buffer goes on the CRTC's primary plane through its own page flip. Nothing copies it.
  - On portrait panels every game renders already rotated, inside the final pass it already does (section 3.3). So a portrait panel costs nothing for those games. The exceptions are listed exactly in 3.3: apps that draw raw GL with no rotation option of their own (copy (i), or a rotating plane where one is free), and flycast standalone's `rend.Rotate90` if it adds a pass (v). None of them is in the hook.
  - With the menu hidden there is no compositor, no extra commit and no extra wake-up per game frame, on every family.
- **Supervisor: `thimsy-stage`.** It keeps every job that is not about pixels: supervising the game, its run state, `stage.sock`, the close ladder and the RetroArch pipe. It starts `nano --overlay`. In v1 it is not a compositor and never opens the card. The name is kept so the session, the keys and the sockets do not change.
- **The menu: `nano --overlay`**, a second process, as on Android. It draws the Quick Menu and the button map into three scanout-capable buffers it shares with the game's hook. **The plane hook** (`libthimsy-plane`) inside the game puts the current menu buffer on a spare plane in the game's next commit, or commits it alone while the game is not flipping (section 2A).
- **The Android pieces map one to one:**

  | Android | Linux |
  |---|---|
  | SurfaceFlinger layer `0x7FFFFFF0` | a spare KMS plane added to the game's own commit (enabled is shown, disabled is hidden) |
  | InputDispatcher `drop_input` | padd intercept, with padd also grabbing keyboards during intercept |
  | PhoneWindowManager's chord detector | padd's hotkey layer |
  | `ThimsyHotkeyController` | padd's hotkey router |
  | `dumpsys`, `am force-stop`, `am start` | the stage's control socket and the session |
  | crash-respawn rc rule | the stage respawns the overlay |
  | the overlay's `SCHED_FIFO` 2 with `CAP_SYS_NICE` (`NanoMenuOverlay.cpp`:543-555) | `SCHED_FIFO` 2 through `RLIMIT_RTPRIO`, which the session grants the stage and the stage passes to the overlay only |

- **When the hook cannot reach a game** (a static binary, an fbdev app, a bundled libdrm the hook does not see), the game still runs as in D4 today, with no Nano menu. The hotkey tap then opens the emulator's own menu (D4 option A), and the hold-quit and the hotkey actions still work. This is recorded per game (section 4.5), and it is one of the divergences from Android listed in 5.1. Apps that run only under Wayland or X11 wait for O7's Stage.

## 2. Why this design

1. **No extra GPU pass per game frame, on every family.** While the menu is hidden, the game's frames reach the screen exactly as they do with no overlay at all: its own buffer, its own flip, rotated in its own final pass. While the menu is shown, the display controller blends Nano's plane, and the GPU only draws the menu, at most 60 Hz over the paused game (7.3). The exceptions are listed exactly in section 3.3.
2. **The same frame path as D4, muOS and Knulli.** RetroArch's KMS context and SDL's KMSDRM back end are what Thimsy already planned for v1. No Wayland builds are needed in v1. Ports already target KMS SDL2 on muOS and Knulli, so coverage is better than under Wayland.
3. **Android's process model is kept.** A second Nano process sits over the game, with the same properties, the same `overlayPoll`, `overlayShow` and `overlayHide`, the same `mapOnly` fast path and the same scrim.
   - A crashed overlay is restarted while the game plays on, as Android's rc does.
   - The home stays a bare KMS client, and REV4-1 is not reversed. A resident home Nano is exactly what REV4-1 removed to fix the watchdog and freed-NanoMenu bugs.
4. **Only the game's process commits.** The hook serialises its own menu-only commits with the game's flips inside the process, so there are no cross-process page-flip races. Nano never commits.
5. **Closing is graceful for every SDL program.** SDL turns `SIGTERM` into `SDL_QUIT`. RetroArch gets `QUIT` on a pipe. The pause under the Quick Menu and the button map (OA-69 Q4, OA-71) is a gate inside the hook, so the menu keeps animating over a paused game (section 2A.5).
6. **One rotation contract for every game.** Plan 5.3's rotation contract (item 3: the game rotates in its final pass) now applies to every game, not only to `display: kms` ones.

**What it gives up.**

- **The game is DRM master again,** as in D4 today. A game stuck in the kernel (a GPU hang) holds the panel until it dies, or until OA-17's forced reboot. The Stage design guaranteed otherwise. DRM leases would restore that guarantee at a cost (question Q15).
- **The hook runs inside the game.** A bug in it crashes the game. It is kept small and fail-safe (2A.6).
- **Games the hook cannot reach** have no Nano menu in v1 (4.5).

**What it costs, and how this design bounds it.**

| Cost | Bound |
|---|---|
| GPU work per game frame, menu hidden | **Zero from the overlay on every family.** The hook adds no composite and no copy; rotation happens in the game's existing final pass. Rotation costs that remain on portrait panels are not the overlay's and are listed in 3.3: (i) the rotated blit in Thimsy's SDL for raw-GL apps where no rotating plane is free, and (v) flycast standalone's `rend.Rotate90` if it adds a pass. Gate: check Z6 |
| Commits and wake-ups per game frame, menu hidden | None extra. The hook passes the game's flip through: one function call and a flag check. Gate: current drawn within 1 % of bare `kms` (Z6) |
| Latency | None added: the same process and the same flip (check S2) |
| Menu shown | The display controller blends the menu plane. The game is paused under both the Quick Menu (OA-69 Q4) and the button map (OA-71), so it renders nothing then. Nano renders on change, capped at 60 Hz over the paused game (7.3). S922X, and any family whose driver refuses the plane, cost only Nano's frames while the menu is shown, because Nano's frame replaces the paused game's on the primary (2A.4 d). Only a game recorded as running with the gate off (2A.5, Z8) keeps running under the menu: it costs its own frames, Nano is capped at 30 Hz (20 Hz on Mali-G31), with vsync off it is vsynced while the menu shows (2A.4 a), and on S922X or a refused plane its menu is drawn into its last pass (2A.4 c) |
| Memory on 1 GB devices | Three menu buffers (CMA on H700), and no compositor context. Budgets in section 7.4 |

## 2A. The display path: no extra GPU pass per game frame (the answer to Q12)

### 2A.1 The contract

- **Game frames.** The game's own GBM buffer goes on the CRTC's primary plane through its own flip, as today. Nothing copies, composites or re-commits it.
- **Rotation.** The game renders already rotated to the panel, inside its final pass (3.3). A display plane rotates a game only where that is free and proven.
- **The menu.** It sits on a spare plane, and the display controller blends it. Nano draws it with the GPU only while it is shown, at the menu's cap.

### 2A.2 The plane hook (`libthimsy-plane`)

- **What it is.** A C11 library (section 10). It is linked into Thimsy's builds of SDL2 KMSDRM, SDL3 KMSDRM and RetroArch's `drm_ctx`. Other dynamically linked games (ports with a bundled SDL) get it as an `LD_PRELOAD` .so, built for aarch64 and armhf. A preloaded copy stands down when it finds a linked copy already in the process.
- **What it interposes.** `drmModeSetCrtc` (to learn the CRTC, the connector and the mode), `drmModePageFlip`, `drmModeAtomicCommit` and `eglSwapBuffers`. It also interposes `dlsym`, so libraries that SDL loads with `SDL_LoadObject` are reached too, as MangoHud does. For the global shaders (2A.7) it also records, without changing them, `gbm_create_device`, `drmModeAddFB`, `drmModeAddFB2`, `drmModeAddFB2WithModifiers`, `drmModeRmFB` and `drmModeCloseFB`. *PLANE-DISPLAY (written, uncompiled, `DECISIONS.md` CU-PLANE-DISPLAY):* it also interposes `drmModeGetResources`, `drmModeGetConnector` and `drmModeGetConnectorCurrent`, which hide every connector but `THIMSY_OUTPUT`'s while the device is docked (D-2c), and at a game's mode set it adds the display colour and Refresh Rate Lock's mode (below).
- **Hidden.** It passes every call through untouched. The cost is a function call and a flag check. The hook never redirects, rotates or copies a game frame, and it never changes the mode or the buffers a game allocates. Rotation for raw-GL windows lives in Thimsy's SDL, which owns the window's surface and mode (3.3), not in the hook. So the interposer list above is the whole list. **The one exception is a global shader the user turned on** (OA-70): the hook then shows a shaded copy of each game frame in place of the frame itself (2A.7). It still never rotates one, and with the shader off it is exactly this pass-through. **Two more exceptions, at a mode set only** (PLANE-DISPLAY, CU-PLANE-DISPLAY-3 and -4): the game's CRTC gets the colour Nano's Linux Display wrote to `/run/thimsy/colour` (Night Light, calibration, saturation, reading mode, DC dimming), as a CTM and a GAMMA_LUT, at its first mode set, and again when the file changes during the game; and with Refresh Rate Lock on, a mode set at another rate takes the connector's mode of the same size at the locked rate, where the connector lists one. Android applies both to every app; on Linux only the game's process may commit on its CRTC, so the hook is where they reach a game. A refused commit falls back to the game's own call. Neither costs anything per frame.
- **Start.** At the game's first `drmModeSetCrtc` and flip (or its first atomic commit, for a game that commits atomically) it records the fd, the CRTC and the mode. On each flip it notes the game's framebuffer id, which path (d) needs to put the game's last frame back (2A.4). It then connects to `THIMSY_OVERLAY_SOCK` (retrying every 1 s while the overlay is absent, off the game's thread) and sets up the menu buffers (2A.3). None of this touches a game frame.

### 2A.3 The menu buffers and the overlay protocol

**Three panel-sized buffers.** The side that can allocate a scanout-capable buffer allocates them:

- **Linear planes** (RK3326, H700, Snapdragon, the overlay Esmart windows on RK3588 and RK3576, and S922X for paths (c) and (d)): the hook creates dumb buffers on the game's KMS fd (`DRM_IOCTL_MODE_CREATE_DUMB`, which needs no master) plus `ADDFB2`.
  - Dumb buffers are scanout-capable by definition and come from CMA on H700 and on S922X (the meson driver allocates through the GEM DMA helpers). They are exactly what Mesa's kmsro already hands Panfrost to render into. On S922X they are never put on a plane by path (c), only sampled as a texture; path (d) puts them on OSD1.
  - They belong to the game's fd, so the kernel removes them, and disables the plane, when the game dies.
  - A GBM device opened by the hook would load a second Mesa screen into every game, so it is not used.
- **VOP2's Cluster0** (the ARC and the RGxx3 boards, where it is the only overlay plane, 4.3): it is AFBC-only. Nano allocates the buffers with Panfrost on the render node, ARGB8888 with a modifier from Cluster0's `format_modifiers_afbc` list, and passes them to the hook. The hook imports them with `drmPrimeFDToHandle` and `ADDFB2` with that modifier. The VOP2 sits behind an IOMMU (`vop_mmu` is enabled in `rk3566-anbernic-rgxx3.dtsi`), so a Panfrost buffer need not be contiguous *(guess: Panfrost on the G52 allocates and renders an AFBC layout the VOP2 accepts; check Z1 finds the exact modifier)*.
- **VOP2's linear set** (the ARC and the RGxx3 boards, a second set of three). The menu moves to the linear primary, Esmart0, in two cases: path (d), where Nano's opaque frame replaces the game's on the primary, and a game that Thimsy's SDL has put on Cluster0 with a rotation (3.3, check Z5), where the menu sits on Esmart0 above it. Esmart0 does not take Cluster0's AFBC layout, so the hook creates three linear dumb buffers for it, as on the linear planes above, and Nano renders into whichever set the hook names. The linear set is made only when one of the two cases first arises, so most launches never allocate it.

**The socket.** `/run/thimsy/overlay.sock`, `SOCK_SEQPACKET`, served by `nano --overlay`, with the peer's credentials checked against uid `nano`. Buffers travel as dmabufs (`SCM_RIGHTS`). Nano imports each one with EGL on the render node as an `EGLImage` render target.

| Direction | Message | Meaning |
|---|---|---|
| hook → overlay | `buffers <first> <n> <format> <modifier> <w> <h> <pitch> <alpha>` (+ n fds) | The menu's buffers (a set starting at index 0 or 3), and the alpha form this plane blends with |
| overlay → hook | `buffers <first> <n> <format> <modifier> <w> <h> <pitch> <alpha>` (+ n fds) | The same, the other way, on VOP2's Cluster0 (the answer to `alloc`) |
| overlay → hook | `frame <idx>` | Buffer `idx` holds a finished frame. Sent only after Nano's GPU fence for it has signalled, so the game's commit never waits on Nano's GPU, and no in-fence is ever passed to the kernel |
| hook → overlay | `release <idx>` | The commit that replaced buffer `idx` on the plane has completed, so Nano may draw into it again |
| overlay → hook | `show`, `hide` | Enable or disable the plane |
| hook → overlay | `shown`, `hidden` | The commit that enabled or disabled the plane has completed |
| overlay → hook | `pause on`, `pause off` | The pause gate, under the Quick Menu and the button map alike (2A.5) |
| overlay → hook | `heartbeat` | Every 500 ms while shown or while `pause on` holds; any line counts as one (section 8, guard 2) |
| hook → overlay | `path <a\|b\|c\|d\|none> <reason>` | Which way the menu reaches the screen (2A.4); the overlay mirrors it in `sys.thimsy.overlay.path` |
| hook → overlay | `shader <status> <reason>` | The global shader's state (2A.7); the overlay mirrors it in `sys.gammaos.shader.status` and `sys.thimsy.shader.reason` (`global-shaders.md` 6) |
| hook → overlay | `hello <version> <pid>` | Sent at connect (written in O2, CU-PLANE-MENU-1) |
| hook → overlay | `alloc <first> <n> <format> <w> <h> <alpha> <modifiers>` | On VOP2's Cluster0: Nano allocates the set with one of these AFBC modifiers and answers with `buffers` (CU-PLANE-MENU-1) |
| hook → overlay | `use <first>` | The set Nano draws into from now: 0 (indices 0 to 2) or VOP2's linear set 3 (indices 3 to 5) (CU-PLANE-MENU-1) |
| hook → overlay | `frozen <format> <modifier> <w> <h> <pitch> <offset>` (+ 1 fd) | Path (d)'s paused frame, shaded when a shader is on; sent at the pause and again after a re-shade (2A.4 d, 2A.7) |
| hook → overlay | `grid <state>` | The pixel grid's locks in `pg_format_state`'s text, while `crop.debug` is on; the overlay mirrors it in `sys.gammaos.shader.crop.state` (format defined in O2; the grid's worker sends it at each lock change: PLANE-DISPLAY, written, uncompiled) |
| hook → overlay | `target <surface\|composition>` | A custom preset's resolved target; the overlay mirrors it in `sys.gammaos.shader.custom.target_now` (format defined in O2; the hook's thread sends it while a custom type is chosen, when it changes: PLANE-DISPLAY, written, uncompiled, CU-PLANE-DISPLAY-6) |

**As written in O2** (`linux/src/libthimsy-plane/src/core/menu_proto.h` is the one definition both ends follow, and the table above matches it): the form Nano renders in follows the `path` line ((a) and (b) the buffers' alpha, (c) premultiplied, (d) opaque); the overlay sends `heartbeat` while the menu is shown or `pause on` holds, and any line counts as one; the hook re-sends its last `shader`, `grid`, `target` and `path` lines after every connect; unknown verbs are ignored by both ends.

**As written in O2, Nano's side** (OVERLAY-NANO, `nano/platform/linux/display/DisplayOverlayPlane.cpp`; `DECISIONS.md` CU-OVERLAY-NANO): `nano --overlay` serves the socket from its start, before the game exists. It reimplements these lines from this table (I5: no source is shared with the MIT hook), and `overlay_plane_test` reads the lines the hook writes. Nano draws each overlay frame into a canvas of its own; one quad copies it into a free menu buffer, turned for scanout and in the form the `path` line asks for, and `frame` goes out only after that quad's fence (CU-OVERLAY-NANO-1, -5). `show`, `hide`, `pause on` and `pause off` go out in order with the frames, and a `hide` drops the frames not yet sent. A new connection replaces the old and is told the gate and the menu again (CU-OVERLAY-NANO-11).

**When a buffer is released.** After the flip event of the game commit that replaced it. *As written in O2 (CU-PLANE-MENU-3):* the hook does not see that event (it reaches the game's own `drmHandleEvent`), so it takes the next commit the kernel accepts on the CRTC as the proof, since the kernel refuses a non-blocking commit while the one before it is in flight; a commit the game never follows is taken as complete 4 frame periods later. For the hook's own menu-only commits (which are blocking), when that commit returns. On RK3326's cursor path (2A.4 b), one vblank after the update, through a blocking `drmWaitVBlank` with no event on the hook's thread.

**The alpha form, per family.** The hook tells Nano which form the plane blends, and Nano renders in it:

- **Premultiplied** on RK3326's VOP. Its blend is fixed (`SRC_COLOR_M0(ALPHA_SRC_PRE_MUL)`, `rockchip_drm_vop.c`:1049-1060).
- **Straight (coverage)** on H700. The sun8i planes have no `pixel blend mode` property. The blend equation itself (`SUN8I_MIXER_BLEND_MODE_DEF` 0x03010301, Fs = 1 and Fd = 1 - As) is premultiplied-over; H700 blends straight alpha only because the mixer never writes its `BLEND_PREMULTIPLY` register, which therefore stays at its reset value 0 and marks every input as not premultiplied, so the mixer multiplies by alpha itself. Check Z1 must still confirm the form on the device.
- **Either** on VOP2 and on Snapdragon's DPU, which honour `pixel blend mode`. The hook sets `Pre-multiplied` there, and Nano renders premultiplied.

The wrong form gives halos around the menu's edges, so check Z1 records the form on each family.

Nano renders nothing while the menu is hidden: it stays parked, as before.

### 2A.4 Getting the menu on the screen

**(a) Injected into the game's flip (VOP2, H700, Snapdragon, RK3588, RK3576).**

- **Shown.** The hook turns the game's legacy `drmModePageFlip` into an atomic commit: `DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT` with the same `user_data`. It carries the primary plane's new `FB_ID` and the menu plane: `FB_ID`, `CRTC_ID`, the source and CRTC rectangles, an explicit `zpos` on every family, and plane alpha and blend mode where the plane has them. The game's `drmHandleEvent` gets the same event it would have got from its own flip.
- **No shipped precedent for the conversion.** muOS's stage hook injects its plane only into games that already call `drmModeAtomicCommit`. The first legacy `drmModePageFlip` it sees sets `k_legacy_seen` and demotes it to drawing the overlay into the game's framebuffer on every frame (its `PATH_FBO0`, this document's path (c); `stage_render_kms.c`:2919, 3045, 3207-3218). SDL2's KMSDRM and RetroArch's `drm_ctx`, the main targets here, flip legacy. So the conversion is new work, and **check Z2 is its gate on every family**: where Z2 fails, that family uses (c) or (d) while the menu is shown (section 12).
- **A game that commits atomically itself** gets the menu plane's properties appended to its request, and the request's cursor is restored afterwards. On the ARC, a game that Thimsy's SDL has put on Cluster0 with a rotation (3.3, Z5) commits atomically; its menu goes on the linear primary Esmart0 (2A.3's linear set), with an explicit `zpos` above Cluster0.
- **`DRM_MODE_PAGE_FLIP_ASYNC`.** RetroArch and SDL ask for it when vsync is off (`gfx/drivers_context/drm_ctx.c`:618-624; SDL2 `kmsdrmopengles.c`:177). An async atomic commit cannot carry another plane, so the flag is dropped while the menu is shown. **So a game with vsync off is vsynced while the menu shows, and its fps can change** (for example a game running above the panel's rate drops to it, and one that tears below it may pace differently). This is a behaviour change, listed in 5.1's divergences and excepted in 7.1's fps target. Under either overlay it does not matter, because the game is paused (2A.5); it matters only for a game recorded as running with the gate off (Z8). *(Guess: Android shows every app through SurfaceFlinger at vsync, so the picture then matches Android's; S2 and Z2 measure it.)*
- **Under the pause, the game does not flip.** Both overlays pause the game (OA-71), so while the menu is shown the hook's solo commits (below) carry the menu over the game's last frame. The conversion above is needed only for a game running with the gate off (Z8), and Z2 stays its gate.
- **The atomic cap** (`DRM_CLIENT_CAP_ATOMIC`) is set lazily, at the first show, so the game's start-up never sees it. Setting it also turns on universal planes and aspect-ratio modes on that fd (`drm_ioctl.c`:348-353), so a mode list the game reads later can carry aspect bits *(guess: harmless to SDL and RetroArch, which pick modes at start-up)*. The kernel refuses the cap to any process whose name starts with `X` (`drm_ioctl.c`:342); those games go straight to (c).
- **Every new configuration is tested first** with `DRM_MODE_ATOMIC_TEST_ONLY`. After 3 refusals the hook demotes to (c) for this launch and reports the reason. *As written in O2 (CU-PLANE-MENU-16):* a refusal is a `TEST_ONLY` that fails, or a real commit putting the menu up that fails with an error other than `EBUSY` or `EINTR` (path (b)'s `drmModeSetPlane` too, which has no `TEST_ONLY`); a take-down never counts. If a real commit still fails, the hook issues the game's original call unchanged, so the game never sees an error it would not have got.
- **Hide.** The next flip carries the plane disabled (`FB_ID` 0, `CRTC_ID` 0). After that, flips pass through again.
- **When the game is not flipping** for 2 frame periods (a loading screen, a stall in user space, or the pause gate under either overlay), the hook's own thread commits the menu plane alone.
  - It is a **blocking commit with no event**, so the game never receives an event it did not ask for. SDL2 treats `user_data` as its own `waiting_for_flip` pointer, so a stray event would corrupt it.
  - A mutex serialises it with the game's flips inside the process. A game flip that arrives during a solo commit waits for it: at most one frame, and only when the game had stopped flipping.
- **A mode set while shown.** If the game calls `drmModeSetCrtc` while the menu is shown, the hook disables the plane in a commit first and re-enables it at the new size. Nano gets new `buffers` if the size changed.

**(b) RK3326's cursor plane (px30 `vopb`).**

- The menu lives on **win2**, the CRTC's cursor plane: full panel size (win2 has no scaler), premultiplied. win1 stays spare.
- **The universal-planes cap.** Without `DRM_CLIENT_CAP_UNIVERSAL_PLANES`, `drmModeGetPlaneResources` lists only overlay planes, so the cursor plane win2 can be neither found nor addressed by `drmModeSetPlane`. Path (b) does not set the atomic cap, so the hook sets the universal-planes cap itself, lazily at the first show, as it sets the atomic cap for (a). muOS sets it the same way (`stage_render_kms.c`:2074, 2586). After that the game's fd lists the primary and cursor planes too *(guess: harmless to SDL and RetroArch, which enumerate planes, if at all, at start-up)*.
- The hook's thread updates it with legacy `drmModeSetPlane` on the game's fd. That goes through the legacy-cursor path (`drm_atomic_helper_update_plane` sets `legacy_cursor_update` for the CRTC's cursor plane, `drm_atomic_helper.c`:3441-3442):
  - An async update when win2 already shows a buffer and its last update has completed (`vop_plane_atomic_async_check`, `rockchip_drm_vop.c`:1089-1093; `drm_atomic_helper_async_check`, `drm_atomic_helper.c`:2168-2174).
  - Otherwise, such as at the first enable, a commit that does not wait for vblank: its flip is marked done at once.
- The game's flips are never touched. So RK3326 needs no flip conversion at all, and a legacy cursor commit never makes the game's next non-blocking flip fail with `EBUSY`.
- Whether win2 accepts a full-panel ARGB buffer is check Z8. If it does not, RK3326 uses (a) with the menu on win1.

**(c) Drawn into the game's last pass** (only for a game running with the gate off, 2A.5: the fallback when (a) is refused, and S922X). A paused game does not swap, so on those families every paused game, under either overlay, uses (d).

- At the game's `eglSwapBuffers`, the hook binds framebuffer 0 and draws one blended quad of the current menu buffer, imported as a texture in the game's own context. It restores the GL state it touched (as MangoHud does) and swaps.
- Cost: one quad per game frame, only while the menu is shown.

**(d) Replace** (the fallback while the game is paused, so under both the Quick Menu and the button map: S922X, and any family where (a) is refused).

- While the pause gate holds the game (2A.5), the hook puts Nano's opaque frame on the primary plane itself, through solo commits.
- Nano draws the paused game's last frame under its scrim. The hook passes that frame's dmabuf to Nano once, at the pause. This is the one case where the overlay reads the game's picture.
- **The buffers are linear:** dumb buffers in CMA on S922X; on VOP2 the linear set (2A.3), because the primary Esmart0 does not take Cluster0's AFBC buffers.
- **Hide puts the game's frame back.** The menu replaced the primary, so "the next flip carries the plane disabled" does not apply. At `hide`, while the gate still holds, the hook's thread makes one blocking solo commit that puts the game's last framebuffer (the id it noted at the game's last flip, 2A.2) back on the primary. It answers `hidden` when that commit returns, and only then lifts the gate, so the game's next flip finds its own buffer on the plane. *As written in O2 (CU-PLANE-MENU-16):* a put-back that keeps failing (the commit refused 3 times in a row, or for 2 s) counts as done, so the gate lifts anyway and the game's next flip covers Nano's frame; a framebuffer the game removed is never put back.
- Cost: Nano's GPU at the menu's rate, while it is shown only. There is no cost per game frame, because the game is paused.

### 2A.5 The pause with a hook inside the game

- OA-69 Q4 and OA-71: the game pauses while either overlay is shown, the Quick Menu or the button map, on Android and on Linux. OA-71 replaces OA-69 Q4's "the button map does not pause". Everything below applies to both overlays in the same way.
- **When, on both builds** (2A.8): one hold per raise the user summons over a running game (the Quick Menu, Applications, the button map, the power-hold menu; never the keyboard, a pop-up or the PSP clock shown by itself), so the map opened from the Quick Menu keeps the one pause; the setting `persist.gammaos.nano.overlay.pause` (default on, `prefs.json`'s row, the same key on both builds) turns it off. This section is **how** on Linux; Android's how is in 2A.8.
- **The cgroup freezer is not used for this.** It would freeze the hook's thread too, and the menu could not update. Reason `sleep` still freezes the cgroup, because the panel is off then.
- **The pause is a gate in the hook.** At `pause on`, the game's render thread blocks in its next `eglSwapBuffers`, before the real swap, or in its next flip where the game reaches the hook only there. It stays blocked until `pause off`. The last frame stays on the primary plane, and the hook's thread commits the menu alone (2A.4).
- **RetroArch.** The overlay first asks the stage to pause, and the stage sends `PAUSE_TOGGLE` (after `GET_STATUS`, section 6), so RetroArch stops its audio cleanly. The gate then stops RetroArch's paused loop, which otherwise redraws the cached frame on every iteration (`runloop.c`:7307-7324 calls `video_driver_cached_frame()`). At close the gate opens first, then `PAUSE_TOGGLE` restores the old state.
- **SDL games** get the gate alone. Their audio thread keeps running and plays what the emulator has buffered, which drains to silence *(guess for DraStic and PPSSPP; check Z8)*. Whether their sound comes back after a long hold is check Z11.
- **The gate is always lifted before the game is sent anything** (a RetroArch command, a key or `SIGTERM`), because a gated game would not read it. The hook also lifts it on `hide`, when the overlay socket closes, and when the heartbeat stops.
- Whether the gate deadlocks a game whose audio thread waits on its render thread is check Z8. A game that does is recorded and runs with the gate off (the menu then rides its flips under (a), or is drawn into its last pass under (c) where (a) is refused). **Such a game is not paused under either overlay.** RetroArch still pauses through `PAUSE_TOGGLE`, but an SDL game has no other pause mechanism: the cgroup freezer is ruled out above, and there is no pause command to send it. So a gate-off SDL game keeps running under the Quick Menu and the button map, against OA-69 Q4 and OA-71. This is a divergence from Android, listed in 5.1, and each such title is flagged in Game Settings beside the miss record (4.5).

### 2A.6 Safety rules for the hook

- **Who commits.** Only the game's thread (its flips, converted or not) and the hook's thread (menu-only commits), serialised in the process. `thimsy-stage` and `nano --overlay` never open the card's primary node.
- **Never stall the game.** No unsignalled fence is ever attached, and a buffer is published only after Nano's fence has signalled.
- **Fail-safe.** If the overlay socket closes, or the heartbeat stops for 2 s while the menu is shown, the hook disables the plane (on the next flip, or by a solo commit), lifts the gate and returns to pure pass-through.
- **Small.** The hook keeps no state that a game frame depends on. Its core (the path picker, the demotion counter, the release bookkeeping, the gate and the solo-commit timer) is plain C with an injected clock, tested on the host (section 11). The exception is the global shader's own state, which exists only while a shader is on: a chain's history and feedback, and the pixel grid's locks, worker and buffers while a surface preset or Sharpen Pixels is on (2A.7).

### 2A.7 Global shaders (OA-70)

The design is [`global-shaders.md`](global-shaders.md). In short, as it touches this hook:

- **Only while a shader is on.** With `persist.gammaos.shader.enable` off (or the type Off) the hook is the pass-through of 2A.2, at the same cost, and allocates nothing for shaders.
- **Substitution at the game's flip** (its path S1). At the game's flip, set-CRTC or atomic `FB_ID`, the hook imports the game's framebuffer as a texture, runs the shader bundle (`libthimsy-shade`) in its own surfaceless GLES context on the game's `EGLDisplay`, writes one of three scanout buffers that it allocates on the game's own GBM device with the game buffer's format and modifier, and sends the game's call with that buffer's framebuffer id: the same flags, the same `user_data` and the same event. The game's frame is not copied, and no game GL state is touched. A refused substitution re-issues the game's original call at once.
- **The fallback** (its path S2): at `eglSwapBuffers`, in the game's context, a copy of framebuffer 0, then the shader into it.
- **The picture's orientation.** The shader computes in the picture's logical orientation (panel rotation minus any plane rotation), so scanlines follow the game's picture on portrait panels. The game still renders in panel orientation (3.3), and the hook still never rotates a frame.
- **The menu stays unshaded** on every path: above the shaded primary on (a) and (b); drawn after the shader's last pass on (c); and on (d), Nano gets the last shaded frame as its frozen picture.
- **While the pause gate holds,** a settings change re-runs the shader on the game's last frame from the hook's thread and shows it with a solo commit, so the Quick Menu's shader rows act live.
- **The hook reads the shader keys from the store's files itself** (`global-shaders.md` 6.2), so a shader keeps running, and keeps toggling, while `nano --overlay` is down. It writes no key: it reports `shader <status> <reason>` on this socket (2A.3).
- **The pixel grid** (`slang-global-shaders.md` 7.3.2; written 2026-12-07, W37-shade, uncompiled). For 4:3 and 8:7 Cropped with Sharpen Pixels on, and for a custom preset on Just Games, path S1 profiles each new game frame (Pass A) and reads the profile back through a pixel pack buffer and a fence it never waits on. A second thread of the hook, at normal priority, runs the shared tracker (`nano/shade/PixelGrid.h`) on it and hands the locks back; the flip only ever trylocks. The tracker starts over when the frame's size, the rotation or the mode changes. While the pause gate holds, the re-shade runs no Pass A: it uses the locks the tracker holds, so a preset switched to Just Games during the pause runs on the emulator's own pixels until play resumes.

### 2A.8 The pause on Android, and the code both builds share (OA-72)

Written 2026-11-30 in Nano (W28-android-pause), reconciled with nano-144's overlay suspend on 2026-12-06 (W35-1, `DECISIONS.md` W34-1 and W35), uncompiled until the next build window (OA-36).

- **Shared, when:** `nano/NanoOverlayPause.h`, pure and unit-tested (`test/unit/NanoOverlayPause_test.cpp`). `overlaypause::Hold` keeps a set of reasons on the overlay's render thread: `kReasonMenu` (a raise the user summons over a running app or game: the Quick Menu, Applications, the button map, the power-hold menu; added in `overlayShow` before the first frame is prepared, where nano-144 suspended, and by `overlayPoll` when the Anbernic button opens the Quick Menu, Applications or the map on a layer already up for a pop-up, the keyboard or the standalone PSP clock's retract; removed in `overlayHide`) and `kReasonClock` (the PSP clock's Freeze App Under Clock). The game is paused while the set is not empty, so the clock's close under the menu opened on its layer leaves it paused. `raiseHolds` gives the rule, nano-144's (W35-2): the setting on, a raise of a kind that holds (`raiseKindHolds`: never the keyboard, a pop-up, a toast, the Control Center or the clock alone, since the app must run under them), over an app or game in focus (`NanoFocus.h`), not the launcher's wallpaper. A map raised alone with nothing to map goes down at once, and its hold with it. The menu's reason pauses this raise's focus (its package, or the drastic-nano session by pid); the clock's pauses the app under the overlay. Each change of the set while held is told to the platform (`Op::kChange`).
- **Shared, Close Game:** `Hold::close()` drops every reason and returns `kAbandon`, never `kResume`. Close Game / Close App, Kill All, a launch from the overlay over the game, the drastic hand-off and a power-off call it (`overlayGameRelease`) and then ask the platform to *abandon* the pause: the game is not handed its run back as a menu close does. It is let through only as far as its exit key needs (5.5), or, closed without a key, let through to the stop (`GamePause::stopping`, which `overlaypause::releaseStopsFirst` calls for before the force-stop (the stage's `close` on Linux) or `closeGame` (the stage's `close now` on Linux)) and cleared after the game has gone. Close Game / Close App itself (`overlayCloseChosen`) asks No / Yes first (`GamePause::closeAsksFirst`: yes on both builds, OA-80), then runs `stopping`, `GamePause::closeGame` (the firmware: thimsy_app_control's terminate while frozen; Linux: the stage's `close now`) and `abandon(false)` off the render thread. Both builds ask first and close at once with no save (`DECISIONS.md` OA-80). Before an action the game must run for while the menu holds it (its Esc save before a launch over it, a quit or any power-off, a Quick Resume save, an orientation, a screen move; and Kill All, which nano-144 thaws before its force-stop; `overlaypause::needFor`), shared code calls `GamePause::letRun` once per hold (`overlayLetGameRun`, where nano-144 called `overlayEnsureAppRunning`). The app under the overlay is never ShaderControl's pause activity: the foreground resolve treats `com.gammaos.shadercontrol/.NanoPauseActivity` as no app (`overlaypause::isPauseActivity`), so a raise while a close's resume is still finishing it falls back to the launch's package. An app kept running (Keep Running in Background, a foreground service, moved to the panel) gets an ordinary resume instead; under a launch from the overlay that is `resumeKept`, which blocks until the pause is undone (RetroArch's `PAUSE_TOGGLE` sent back; the app thawed, or the pause activity gone and the app in front) before the next app starts. Which call each exit makes is one shared, table-tested rule, `overlaypause::releaseCall(held, keptRunning, exitKey, nextAppStarts)`, which every exit uses (`NanoMenu::overlayPauseRelease` carries it out); the microSD move's RetroArch stop calls it from its worker thread, outside the render thread's hold, reading whether RetroArch is held at that moment (`mGameHeldRetroArch`, set with the hold), not when the job started, and again on every tick of its wait for RetroArch to quit, so an overlay raised over RetroArch while it quits is let through again rather than ending in the force-stop without its save.
- **The seam, how:** `nanoplat::GamePause` (`NanoPlatform.h`): `pause(package, pid, reasons)`, `resume()`, `abandon(exitKey)`, `stopping()`, `resumeKept()`, `letRun(timeoutMs)`, `closeAsksFirst()`, `closeGame(package, pid)`, `recover()`.
  - **Linux** (`nano/platform/linux/GamePause.cpp`): it drives both halves of the pause, so the gate follows the pause and not the overlay layer's show and hide. `pause` sends the stage's `pause` on `stage.sock` and then `pause on` to the hook; `resume` (and `resumeKept`) sends `pause off` and then the stage's `resume`; the stage adds and removes reason `menu` (section 6). The stage's verbs go on a non-blocking socket, so a busy stage drops the request rather than stall the render thread, and the gate is closed only once the stage took the `pause`. The hook's verbs go through a `Gate` the overlay layer's plane-hook implementation gives (`setGate`, its overlay.sock connection; section 10, O2 and O5). `abandon(true)`, before the exit key, and `stopping`, before a stop without one (the stage's `close`, which sends `QUIT` or `SIGTERM` and then waits), send `pause off` and no `resume`, and return once it is sent: the game reads its exit key, `QUIT` or `SIGTERM`, RetroArch gets no `PAUSE_TOGGLE` back, and the stage's `close` later drops reason `menu` with the game. `abandon(false)` after such a stop finds the gate already open and sends nothing. This holds where shared code lets go with the overlay still up (5.5, and the overlay-home Kill All). Android's `stopping` does nothing: its force-stop is a hard kill. `recover` sends nothing (guard 2). One pause for any set of reasons: a `pause` while one is outstanding sends nothing. `letRun` sends nothing and returns at once: the gate holds the game only until an exit lifts it, which is always before the game is sent anything. `closeAsksFirst` is true (9.1, OA-80), and `closeGame` sends the stage's `close now` after `stopping` has lifted the gate: the stage writes `cgroup.kill` at once, with no `QUIT`, exit key or SIGTERM, so the game does not save. The game is sent nothing in the moment between the two. Neither the stage, the hook nor the overlay layer exists yet, so today the stage's verbs find no socket and the gate's have no connection; both are logged.
  - **Android** (`nano/platform/firmware/GamePause.cpp`): one worker thread carries every call out in order and runs the driver the game's hotkey profile names, `"pause": {"driver", "fallback"}` (HOTKEYS.md "The game pauses under the overlay"). The menu's reason and the clock's are held apart, because they pause differently:
    - `appctl` (the default, and the shipped profiles' choice; nano-144's suspend, W34-1): system_server's `thimsy_app_control` freezes the app as Android's cached-app freezer does (binder first, so calls into it fail fast rather than block, then the cgroup v2 freezer), and pauses its playing audio players just before the freeze and starts them after the thaw (2b25591a). The drastic-nano session, which has no package, is frozen by its cgroup (else SIGSTOP), written first in the frozen marker that the overlay's start-up pass and its SIGTERM handler thaw. Every request carries when the overlay made it, and the service carries out only the latest per package, so a late suspend never refreezes the app after its resume. A suspend with no answer counts as held (its resume still goes out); a resume that failed or had no answer leaves it held, and the next hide tries again. `letRun` thaws it and waits (at most 1.5 s) for the answer. `closeGame` terminates it while still frozen and force-stops only when the service gave no answer; the drastic-nano session is thawed and SIGKILLed.
    - `lifecycle`: ShaderControl's transparent `NanoPauseActivity` (`singleInstance`, its own task) is started in front of the game, which gets `onPause` and loses focus and pauses itself, audio included, while its process stays responsive to binder. It is the PSP clock's pause: Freeze App Under Clock never freezes (`overlaypause::clockChoice` turns `appctl` into `lifecycle`), and it stands aside while the menu's hold has the game, since a frozen app cannot run `onPause`. The menu summoned on the clock's layer freezes the app on top of it, and the clock's close then finishes the activity. The activity's 60 s watchdog is re-armed every 30 s while it holds. Undone by `--ez finish true`.
    - `retroarch_cmd` (a profile choice since W35-1; RetroArch's shipped profile names `appctl`): `GET_STATUS` on UDP 127.0.0.1:55355, `PAUSE_TOGGLE` only on `PLAYING`, toggled back only if Nano toggled it and it is still `PAUSED`, the Linux rule (section 6). RetroArch's port is off as Thimsy ships it (`network_cmd_enable` listens on every interface, HOTKEYS.md), so with this choice RetroArch falls back to the profile's fallback.
    - `sigstop` (opt-in) and `none` (an app that misbehaves).
    - `abandon` (`abandonUndo`): `appctl` thaws the app before the exit key, or after the game has gone; `lifecycle` finishes the activity and waits for the game to be in front before the exit key (a key reaches only the focused window), or finishes it after the game has gone; `retroarch_cmd` sends nothing (RetroArch quits while paused). A kept-running game (`resumeKept`) is undone as a menu close undoes it, every driver. What `lifecycle`, `retroarch_cmd` and `sigstop` hold is recorded in `/data/local/tmp/.nano_overlay_paused` first, and a respawned overlay undoes it (`recover`); `appctl` needs no record (system_server resumes what a dead overlay suspended; the native session is in the frozen marker).
    - The part of this that needs no device is shared and host-tested in `NanoOverlayPause.h` (OA-73), nano-144's request queue folded in (W35-1): the worker's queue (`PauseQueue`: a close goes ahead of what waits, so a frozen game is closed frozen; a pause with its resume behind it skips both; the tickets the blocking calls wait on), its state (`PauseWorker`: the menu's and the clock's holds, the driver, then its fallback; a pause with no answer counted as held; a menu hold thawed by `letRun` not frozen again until a new raise; what `abandon` undoes and in which order; when the 30 s re-arm runs), the profile lookup (`choiceForPackage`, with the button map's package rule, `NanoPackageMatch.h`; `clockChoice`) and the record (`formatRecord`, `parseRecord`, `recoverAction`). The firmware file keeps the binder calls (`NanoAppSuspendClient`, [firmware] since W35-1; nano-rescue links it too), `am`, the UDP socket, `/proc`, `kill` and file I/O.
  - **Host:** emits `{"ev":"pause",...}` for each call. No scenario reads it yet: nano-headless has no `--overlay` instance until O2, when a scenario (summon, the map from the Quick Menu, close, Close Game) checks one pause and one resume or abandon.
- **Android and Linux compared.** Linux freezes the frame in the hook and keeps RetroArch's own pause; Android freezes the app (`appctl`), which keeps its own pause too, since nothing takes its focus, and its audio is paused and restarted around the freeze. Under the PSP clock alone, Android pauses through the game's lifecycle, so a pause the player made in RetroArch is lost there. Both: one pause per raise the user summons, the map from the menu keeps it, Close Game never resumes first, the same setting. Close Game asks No / Yes and closes at once with no save on both builds (9.1, OA-80).

## 3. What was rejected, and why

### 3.1 The alternatives

| Option | Verdict | Why |
|---|---|---|
| **The plane hook in the game's own commit (2A)** | **Chosen for v1** | No extra pass, commit or wake-up per game frame. The game keeps D4's frame path. muOS injects a plane into the commits of games that already commit atomically on H700 today (it demotes legacy-flipping games to drawing into their framebuffer, so the legacy-flip conversion has no shipped precedent: Z2 gates it), and gamescope and Kodi's Direct-To-Plane put several buffers on planes in one commit. The costs: the game is DRM master, the hook runs inside the game, and games it cannot reach have no Nano menu (2) |
| Thimsy Stage: a per-game wlroots compositor (judged 8, 4.5, 7.5; this document's first base) | **O7 only**, as the fallback for apps that run only under Wayland or X11 | Even with direct scanout it adds a compositor wake-up and a process hop on every game frame. It needs Wayland builds of RetroArch and SDL with buffer-transform patches; neither sets `set_buffer_transform` today. `wlr_scene` in wlroots 0.20.2 scans out directly only when its render list has one entry, and it has no output layers, so it composites every game frame while the menu is shown. The ARC-D's rotated scanout needs a wlroots patch: wlroots never writes the plane `rotation` property, and on the ARC the rotating window (Cluster0) is not the primary |
| (A) Hand-off plus each emulator's own menu (D4's v1) | **Rejected as the v1 menu.** Kept only for games the hook cannot reach (4.5) | It is not Nano's Quick Menu or button map. A75 and OA-68 require Nano's |
| (B) An in-process libretro host (`nano --run`) | **Rejected for v1** | It covers libretro cores only, not DraStic, PPSSPP, ScummVM or ports. `LibretroRunner` has no `SET_HW_RENDER`, so GL cores (flycast, mupen64plus_next) would need a real host. On the ARC it needs AFBC on Cluster0, which the GBM back end cannot allocate today |
| (C) Lessor Nano: DRM leases plus Nano's own plane (judged 5.5, 8, 5.5) | **The alternative** if the owner values "the game is never DRM master" above the simpler path (question Q15) | It needs the same library patches as the hook (the game must adopt a lease fd), plus an `LD_PRELOAD` shim, and reaches nothing more. The lessor's plane commits contend with the game's flips on the shared CRTC, so the game drops frames with `EBUSY` (RK3326's cursor path, 2A.4 b, is the exception). It reverses REV4-1 for a resident Nano. No handheld project ships it |
| Sway or cage as shipped | **Rejected.** Sway is only the O7 spike vehicle | cage has no layer-shell. Sway composites on the GPU whenever two surfaces show, has no way to privilege one client, and pulls in foot, bemenu and Xwayland |
| Weston kiosk-shell (plan 5.3's `display: kiosk`, Q29) | **Superseded by O7's Stage** | No `wlr-layer-shell`, so there is no way to stack Nano over the game |
| gamescope (E) | **Rejected on Mali** | Needs Vulkan, which PanVK refuses on Bifrost. Re-evaluated for Qualcomm and Turnip in wave 3, as before |
| A compositor before the home screen | **Rejected** | It costs boot time (D4, decision 5) |
| A resident home Nano that composites the game (snapshot or GETFB2) | **Rejected** | The game has to be paused, it reverses REV4-1, and it relies on guesses about GEM handle access |

### 3.2 What was taken from the Lessor design

- **Summon delivery.** padd's tap carries a summon record, and padd turns intercept on itself at the summon, so there is no window in which the game sees the next press.
- **Nano's menu on a display plane.** The Lessor's plane table and plane-picker rules now carry the menu in v1 (4.3). The plane commits move into the game's own process (the hook), which removes the cross-process contention.
- **External pads.** *(Revised by OA-69 Q14.)* Every external pad goes through padd on its own uinput device, its mirror, grabbed all the time, so the chords, ABXY Swap and intercept apply to it as to the built-in pad (`controls.md` section 4).
- The fallback is detected, not hand-flagged (section 4.5).
- Present on change; Quick Menu assets kept warm; the map raise that skips the XMB.
- The `nanoplat::OverlayLayer` seam. The SurfaceFlinger implementation wraps today's calls; the Linux one is the plane-hook layer (section 10); a layer-shell one comes with O7's Stage.
- A memory budget for 1 GB devices, with compressed or file swap as an owner experiment (OA-69 Q5).
- One C++ port of `ThimsyHotkeyController`'s drivers, with fake-clock tests.

### 3.3 Rotation, and the copies that remain (Q12, answered)

**The rotation contract: every family, every mode.** The game renders already rotated to the panel, inside its final pass:

- **RetroArch:** `video_rotation`. `gl2_set_rotation` rotates the final quad's MVP (`gl2.c`:4213-4221), and a core's own rotation (vertical arcade games) composes into the same matrix. Never `screen_orientation`: its display-server hook is NULL on KMS.
  - **Only the game's quad turns.** `video_rotation` rotates `gl->mvp` alone. `gfx_display` (RetroArch's own menu, its widgets and its OSD notifications) and the input overlays draw with `gl->mvp_no_rot`, which is the default MVP (`gl2.c`:725). On a portrait panel they draw sideways: "State saved", the fast-forward and load widgets, and RetroArch's menu.
  - **So on portrait panels provisioning turns them off** in the per-device append config: `menu_enable_widgets = "false"`, `video_font_enable = "false"` (the OSD messages) and `input_overlay_enable = "false"`. Nano's Quick Menu replaces RetroArch's menu while the hook is attached. Where the hook misses a RetroArch launch (4.5), the tap opens RetroArch's own menu, which is then sideways on a portrait panel; 5.1 lists it. Check Z3 looks at each of these on the ARC-D *(guess: no other RetroArch drawing path uses `mvp_no_rot`; Z3 looks for one)*.
- **PPSSPP:** `InternalScreenRotation`, applied in its presentation pass (`PresentationCommon.cpp`:846-855). On portrait panels `SkipBufferEffects` must be off, because PPSSPP ignores the rotation when it is on (`Config.cpp`:813-814).
- **ScummVM:** `rotation_mode`, applied at the final draw (`windowed.h`:131-170), which also covers its GMM.
- **flycast:** as a RetroArch core it rides RetroArch's pass. Standalone, `rend.Rotate90` (`option.cpp`:87); whether that adds a pass is (v) below, and if its ImGui UI does not rotate, the standalone is treated as a raw-GL app (below).
- **Apps that draw with `SDL_Renderer`:** a Thimsy SDL2 and SDL3 KMSDRM patch rotates the renderer's projection, and with it the viewport, clip and read-pixels rectangles.
- **Apps that draw raw GL to an SDL window** (gl4es ports, DraStic if it draws raw GL (Z4), flycast standalone if its UI does not rotate). The same Thimsy SDL patch owns their rotation, because SDL owns the window's surface and the mode. It reports a landscape window to the app, then uses, in this order:
  1. **A rotating plane, where one is free and proven.** On the ARC, Cluster0: SDL allocates its `gbm_surface` landscape with Cluster0's AFBC modifiers and commits atomically on Cluster0 with `ROTATE_90` or `ROTATE_270` (check Z5). vop2 refuses 90 and 270 on an AFBC buffer whose pitch is not a multiple of 64 pixels (`rockchip_drm_vop2.c`:1160-1166); the ARC's landscape width, 640, is 10 x 64. The menu then sits on the linear primary Esmart0 above it (2A.3, 2A.4 a). On Snapdragon, a pipe whose `TEST_ONLY` commit accepts `ROTATE_90` for the window's buffer: inline rotation, or ROCKNIX's SDE rotator (below). No GPU pass.
  2. **Otherwise copy (i):** SDL renders the app into a landscape FBO and blits it rotated into its portrait `gbm_surface` at `SDL_GL_SwapWindow`.

  The plane hook takes no part in either. It sees SDL's legacy flips or atomic commits like any other game's (2A.2).
- **A port that bundles its own SDL2** is given Thimsy's instead: its launch preloads Thimsy's `libSDL2-2.0.so.0` beside the hook through `LD_PRELOAD`. SDL2's ABI is stable across 2.x, and the dynamic linker binds a preloaded object ahead of the port's `RPATH` or `LD_LIBRARY_PATH` copy, so the port's SDL calls reach Thimsy's SDL and its rotation. *(Guess: a port that `dlopen`s its bundled copy by a path still loads a second SDL, because glibc matches a path by its file, not its soname; and a port built against an SDL2 newer than Thimsy's can need symbols Thimsy's lacks.)* Check Z7 records each port. A port whose SDL cannot be replaced (those two cases, or a static SDL) is not rotated on a portrait panel in v1: it is flagged in Game Settings, and whether such ports are offered on portrait devices at all is Q16.
- **Nano itself** already rotates on the bare-KMS home.

For every game with a rotation option of its own, this costs nothing: the rotation is a matrix in a pass the game does anyway. Android's Vulkan pre-rotation guidance and Knulli's rotated RetroArch on the RG28XX are the precedent.

**Where a display plane rotates.** Only for raw-GL windows, through Thimsy's SDL, as above: the ARC's Cluster0 with AFBC (Z5), and Snapdragon pipes that pass `TEST_ONLY` with `ROTATE_90`. Nothing else rotates by default, no compositor ever does, and the plane hook never does.

**Snapdragon's SDE rotator.** The Retroid Pocket 5 and Mini have natively portrait panels, and ROCKNIX carries kernel patches for exactly this case on SM8250 and SM6115: `0200-media-qcom-add-sde-rotator-m2m-driver`, `0201-drm-msm-dpu-sde-rotator-helper` and `0202-drm-msm-dpu-whole-output-plane-rotation`, with `sm8250-sde-rotator.dtsi`. With them, planes without inline rotation offer 90 and 270: a 32-bit RGB framebuffer is rotated whole by the SDE rotator into one of three scratch buffers, which the pipe scans out, and the rotate job's fence becomes the plane's fence. That is a hardware copy, not a GPU pass. It still moves the whole frame through memory, and the fence can hold the flip until the rotate starts or ends *(guess: S2 measures any latency)*. Thimsy's SDL uses it through the same `TEST_ONLY` rule, in preference to copy (i).

**The panel cannot do it either.** No target panel rotates by 90 degrees in its own controller. The ARC's ST7701, the OGA-class `kd35t133` and the Odroid Go Ultra's `kd50t048a` run in DSI video mode. The H700 panels (the RG35XX family, the RG28XX, RG34XX, RG40XX and the CubeXX) are SPI-initialised parallel RGB (DPI) panels, which Batocera ships as `panel-mipi-dpi-spi` `.panel` firmware (`anbernic,rg28xx-panel.panel` and others). A panel fed a continuous pixel stream scans it in its own order: the ST7701's MADCTL and 0xC7, for example, only mirror. The Snapdragon panels are not checked *(guess: none of their drivers offers a 90-degree scan; Z0 records it)*. The DRM `panel orientation` property is only advisory.

**The portrait families:**

- the ARC-D and the ARC-S: the same 480x640 ST7701 panel (`rotation = <90>` in the shared `rk3566-anbernic-rg-arc.dtsi`);
- the RG28XX (H700, 480x640, an SPI-initialised RGB panel);
- OGA-class RK3326 devices (the OGA, OGS and RGB10's `kd35t133` 320x480, rotation 270);
- the Odroid Go Ultra (S922X): `elida,kd50t048a`, 480x854. Mainline has the panel driver but no DT node;
- the Retroid Pocket 5 and the Retroid Pocket Mini (SM8250; later): natively portrait panels, 1080x1920 on the Pocket 5.

**Exactly where a copy remains** (none of them is the overlay's; the hidden hook adds nothing to any of them):

| | Where | What it costs |
|---|---|---|
| (i) | A portrait panel, an app that draws raw GL to its window with no rotation option of its own, and no free rotating plane. Families: RK3326 portrait, the RG28XX, the Odroid Go Ultra, Snapdragon portrait panels without the SDE rotator, the ARC only if Z5 fails, and RK3576 if a portrait device appears. Apps: gl4es ports, ports drawing raw GL through Thimsy's SDL (their own SDL replaced), DraStic if it draws raw GL (Z4), and flycast standalone if its UI does not rotate (Z3) | One rotated blit per game frame inside Thimsy's SDL, in the game's process. It adds no latency, because it is the same process and the same flip. On a G31 at 480x640: about 0.2 to 0.5 ms of GPU and 2.4 MB of memory traffic per frame (about 150 MB/s at 60 fps). On a Snapdragon portrait panel at 1080x1920: about 8.3 MB read and 8.3 MB written per frame, about 1 GB/s at 60 fps, on a far faster GPU *(guesses; Z6 measures them)* |
| (ii) | S922X while the menu is shown: OSD1 is its only RGB plane | (d) under either overlay: Nano's frames only, because the game is paused. (c), one blended quad per game frame, only for a game running with the gate off (2A.5). Zero while hidden |
| (iii) | Any family whose driver refuses the injected plane, or where Z2's legacy-flip conversion fails | The same as (ii), only while the menu is shown |
| (iv) | PPSSPP on portrait panels | `SkipBufferEffects` must stay off, so PPSSPP keeps its normal present pass. That is no extra pass compared with PPSSPP's default, only compared with a landscape device tuned with `SkipBufferEffects=true` |
| (v) | flycast standalone with `rend.Rotate90`, on every portrait family | Possibly one offscreen pass per game frame *(unverified; Z3 and Z6 measure it)* |
| (vi) | O7's Stage-fallback apps | One composite per game frame while the menu is shown, until the Stage drives `wlr_output_layer` with `WLR_DRM_FORCE_LIBLIFTOFF` |
| (vii) | Snapdragon portrait panels with ROCKNIX's SDE rotator, for the apps in (i) | A hardware copy per game frame on the SDE rotator, not the GPU: the same memory traffic as (i) on that panel, about 16.6 MB per frame *(guess; Z6 measures it)* |

**Q12 is answered.** For every game that rotates in its own last pass, the hidden overlay costs nothing on any family, so no family is held back on that account. The per-frame costs left on portrait panels are rotation costs, not the overlay's: (i), (v) and (vii). Z6 measures each, and they go to the owner together as question Q16.

---

## 4. Processes and objects

### 4.1 Who runs what

| Process | User and groups | Lifetime | Owns |
|---|---|---|---|
| `thimsy-session` | root | boot | supervises Nano and the stage; **starts every launch: the stage, the launch cgroup and the game (new)**; power, volume, lid; sleep; `quit-game` |
| `thimsy-padd` | root | boot | source nodes (grabbed), Thimsy Gamepad and Thimsy Keys (uinput), the tap socket, **the hotkey layer and router, intercept as a lease (new)** |
| Nano (home) | `nano` (OA-27) | home screen only | DRM master on the home; writes the launch request and exits (REV4-1) |
| **`thimsy-stage`** (new) | `nano`, never `uinput`; `RLIMIT_RTPRIO` 2 | one per launch | **a supervisor in v1; never opens the card in `kms` mode.** The overlay's parent; the game's supervisor through a pidfd and its cgroup; the game's run state; `/run/thimsy/stage.sock`. (O7: the Wayland compositor for apps that need one) |
| the game | `nano`; plus `uinput` only when the definition is a port (OA-45); `RLIMIT_RTPRIO` 0 | its own session and process group, in `launch-<n>/game` | DRM master, as in D4; its own frames and flips; reads Thimsy Gamepad and keyboards through evdev |
| **`libthimsy-plane`** (new; inside the game process) | the game's | the game's | the menu buffers' framebuffers on the game's fd; the menu plane; the pause gate; the thread for menu-only commits |
| **`nano --overlay`** (revived on Linux) | `nano`, never `uinput`; `RLIMIT_RTPRIO` 2 | started by the stage, respawned on a crash | EGL on the render node only (no KMS, no Wayland); `/run/thimsy/overlay.sock`; a tap client |

**Why the session forks the game.** OA-45 lets only port processes have `/dev/uinput`, because gptokeyb opens it. A process running as `nano` cannot add a supplementary group, and it cannot drop one either (`setgroups` needs `CAP_SETGID` both ways). So the group cannot come from the stage: the stage would have to hold it, and then the overlay it starts would inherit it. Passing an already-opened uinput fd does not help either: gptokeyb opens `/dev/uinput` by path, and re-opening a passed fd through `/proc/self/fd` checks permissions again. So the session, which is root, forks the game with exactly the groups its definition allows. The stage asks for the fork and supervises the result. Neither the stage nor the overlay ever holds `uinput`.

### 4.2 Keys, sockets and files

| Name | Writer | Reader | Meaning |
|---|---|---|---|
| `sys.thimsy.session.request` `<seq>:launch` (new verb) | home Nano | session | Start the launch described in `/run/thimsy/launch.json` (definition id, argv, environment, output, rotation, ROM), once Nano has exited |
| `sys.thimsy.stage.pid` (new) | session | session, padd | The stage runs; the session's notion of "a game runs" follows it |
| `sys.thimsy.game.pid` | session (today: Launcher) | session, padd, overlay | The game's process-group leader |
| `sys.thimsy.stage.display` (new) | stage | overlay, padd | `kms` (v1, the default) or `wayland` (O7's Stage), the mode this launch runs in |
| `sys.thimsy.overlay.path` (new) | overlay | padd, Game Settings, logs | `a`, `b`, `c`, `d` or `none`, with a reason: how the menu reaches the screen in this launch (2A.4). padd sends a summon only when it is not `none` (4.5). *Written, uncompiled (CU-OVERLAY-NANO-7, -8): the hook's `path` line, cut to 91 bytes; `none no hook within <n> s` at launch.json's `first_frame_timeout_s`; cleared by a launch's first overlay; the stage writes `none` when it gives the overlay up* |
| `sys.thimsy.overlay.launch` (new) | overlay | overlay | The stage whose launch `sys.thimsy.overlay.path` belongs to (its pid): a different one clears the path and `sys.thimsy.overlay.layout` at the overlay's start (CU-OVERLAY-NANO-8) |
| `sys.thimsy.overlay.layout` (new) | overlay | overlay | `<w>x<h>`: the hook's size, written just before a relayout ends the overlay; the next overlay of the same launch lays out at it when the hook's `buffers` have not come yet (CU-OVERLAY-NANO-4) |
| `sys.thimsy.overlay.process` (new) | Nano (`main_linux`) | Nano (`Cap::OverlayApps`) | `1` in `nano --overlay`, `0` in the home (CU-OVERLAY-NANO-9) |
| `persist.thimsy.overlay.miss.<key>` (new) | overlay | Launcher, Game Settings | One game the hook did not reach: a port's launch script, or a definition plus ROM. The value records the reason and the date (4.5). Informational only; there is no switch (OA-69 Q9) |
| `sys.thimsy.padd.intercept` | padd only (a mirror for visibility) | anyone | **Changed:** padd's in-memory state, held as a lease by tap connections (section 8, guard 3). Writing it no longer turns intercept on: a tap client asks on its connection. *Written, uncompiled (PADD-ROUTER, DECISIONS.md CU-PADD-ROUTER-8): padd writes "1" or "0", and "0" at start and exit* |
| `sys.gammaos.nano.qs_summon`, `show_overlay`, `bmap_dev` | padd (mirrored for visibility) | overlay | Android's names, kept so `overlayPoll` reads them unchanged |
| `sys.thimsy.key.power_long` | session | overlay | A long power press during a game opens Quick Menu > Power |
| `/run/thimsy/padd-tap.sock` | padd | overlay | Every client gets every batch while intercept is on (`Control.h`:7-10); now also summon records, the `intercept on/off` requests of a client, keyboard events during intercept, and the overlay's `key <code>` requests (5.5). *Written, uncompiled (PADD-ROUTER): a client's requests are one ASCII packet each (`intercept on`, `intercept off`, `key <code>`; libthimsy's `padd_settings.d/router.inc`); a keyboard's batch is led by a pad record for player 0* |
| `/run/thimsy/stage.sock` (new) | overlay, padd | stage | `SOCK_SEQPACKET`; peer credentials checked against uid `nano` or root. Verbs: `close` (the ladder, section 8), `close now` (Close Game / Close App: `cgroup.kill` at once, no save; OA-80), `pause [menu\|clock]`, `resume [menu\|clock]`, `ra <COMMAND>`, `heartbeat`, `heartbeat off` (the menu hidden: the stage's watch stops), `overlay-reset` (padd's 10 s hold), `path <a\|b\|c\|d\|none> [why]` (the hook's path, which the overlay passes on), `status`. Every verb is answered with one packet (`ok`, `error <why>` or the status line), sent without waiting. *Written 2026-12-08 (CU-STAGE-CORE), uncompiled: `linux/src/thimsy-stage/README.md`* |
| `/run/thimsy/overlay.sock` (new) | overlay (server) | the hook in the game | The menu buffers and the show, hide, frame, release, pause and heartbeat messages (2A.3) |
| `/run/thimsy/colour` (new, PLANE-DISPLAY) | Nano's Linux Display (DISPLAY-2) | the hook in the game | The display colour as text: `thimsy-colour 1`, `matrix` (nine decimals), `gains` (three) and `dim` (one); an optional `output` the hook still honours. The hook composes them into the game's CRTC's CTM and GAMMA_LUT as Nano does for its own, at its first mode set and again when the file changes (2A.2; `linux/docs/display-colour.md` and `DECISIONS.md` CU-PLANE-DISPLAY-2 are the format) |
| `/run/thimsy/rescue.sock` (new, after O5) | `thimsy-rescue` (server) | the hook in the game | The CPU Quick Menu (8.1): the hook's two dumb buffers, `rescue show`, `rescue hide`, `frame`, `presented` and the gate |
| `/run/thimsy/nano/overlay_hb` (new, after O5; `/dev/nano` links to `/run/thimsy/nano`) | overlay | `thimsy-rescue` | The overlay's heartbeat, `NanoRescueShm.h`'s layout (8.1) |
| the launch channel (new) | session and stage | each other | A socketpair the session gives the stage as fd 3. The stage sends `spawn` (with its RetroArch stdin pipe and the game's stderr pipe as `SCM_RIGHTS`); the session answers with the game's pid and a pidfd, and later with its wait status. The session sends `freeze sleep` and `thaw sleep`. *The packets (CU-STAGE-CORE-2, written 2026-12-08): stage to session `hello 1`, `spawn [stdin] [stdout] stderr` with one fd per name (RetroArch also gets a reply pipe on its stdout, because it answers stdin commands there), `frozen sleep` / `thawed sleep` (or `freeze-failed sleep <why>` / `thaw-failed sleep <why>`); session to stage `spawned <pid>` with the pidfd, `spawn-failed <why>`, `exited <pid> code <n>` or `exited <pid> signal <n>`, `freeze sleep`, `thaw sleep`, `close`, `close now`. SESSION-LAUNCH writes the session's half to this table (`linux/src/thimsy-stage/README.md`)* |

**The game's environment** adds `SDL_VIDEODRIVER=kmsdrm`, `SDL_JOYSTICK_HIDAPI=0`, `THIMSY_OVERLAY_SOCK=/run/thimsy/overlay.sock`, `THIMSY_OUTPUT=<connector>` while docked (LAUNCH-NANO; the hook then shows the game only that connector, PLANE-DISPLAY) and, only for games not built by Thimsy, `LD_PRELOAD=/usr/lib/thimsy/libthimsy-plane.so` (the armhf copy for 32-bit ports). A port whose definition says `sdl: preload` also gets Thimsy's `libSDL2-2.0.so.0` in `LD_PRELOAD`, ahead of its bundled copy (3.3). *SHADER-PKG (written, uncompiled): thimsy-session's `ShaderPreload` module adds the hook, `/usr/lib/thimsy/libthimsy-plane.so` or the armhf copy `/usr/lib32/thimsy/libthimsy-plane.so` by the launch's ABI, only when that file is installed; never for a linked hook, a definition's `hook: none` or while `sys.thimsy.safe_mode` is `1`; and never through `/etc/ld.so.preload`. It also passes the launch's rotation as `THIMSY_PANEL_ROTATION` (Launch's `gameInfoOf` passes it in `GameInfo::extra`, wave-2 merge) (DECISIONS.md CU-SHADER-PKG-2 to 5).* *SDL-PATCH (written, uncompiled): for a definition's `hook: none` and in safe mode it also sets `THIMSY_HOOK=none`, so a program that links the hook (Thimsy's SDL) leaves it unused (the hook's `thimsy_plane_ready()` is then 0; DECISIONS.md CU-SDL-PATCH-13).*

**The summon record.** A `TapRecord` (`Control.h`:55-61) with `type = 0xF5` (above `EV_MAX`, so it is never a real event), `code` 1 (Quick Menu), 2 (hotkey + Start: Applications, OA-69 Q2) or 3 (button map), and `value` a sequence number. It is sent alone in a batch ending with `SYN_REPORT`, right after the intercept switch's own batch. `LinuxInputPolicy::readTap` passes type `0xF5` to the overlay's summon handler instead of `pollInput`.

**Wayland privilege** (the pre-connected `WAYLAND_SOCKET`, the global filter that keeps `zwlr_layer_shell_v1` for the overlay alone) moves to O7 with the Stage.

### 4.3 KMS objects per chip family

Only the game's process commits: its own flips, and the hook's menu-only commits (2A.6). The facts below are from mainline 7.4-rc5 (`rockchip_drm_vop2.c`, `rockchip_vop2_reg.c`, `rockchip_drm_vop.c`, `rockchip_vop_reg.c`, `sun8i_mixer.c`, `sun8i_ui_layer.c`, `sun8i_vi_layer.c`, `meson_plane.c`, `meson_overlay.c`, the DPU catalog, and the device trees). Thimsy's device kernels may carry patches beyond mainline (ROCKNIX's), so each row is checked again on the device by check Z0's plane dump.

| Family | CRTC, connector, game plane | Menu plane and path (2A.4) | Rotation | Notes |
|---|---|---|---|---|
| **RK3566 ARC-D and ARC-S** (VOP2; the same portrait 480x640 panel); **RGxx3** boards (landscape) | VP1, DSI-1. Primary: **Esmart0** in mainline, **Smart0** with ROCKNIX's window-reorder patch. Linear, scales 1/8 to 8 | **Cluster0**, the DSI CRTC's only other plane: AFBC only (ARGB8888 allowed), shared with the HDMI CRTC. Buffers from Nano (2A.3). Path (a). When Thimsy's SDL puts a raw-GL game on Cluster0 (Z5), or on path (d), the menu goes on Esmart0 instead, from the linear set (2A.3) | Game: last pass. Cluster0 can rotate 90/270 with AFBC and a 64-pixel-aligned pitch; Thimsy's SDL uses it for raw-GL windows (3.3, Z5). Esmart and Smart windows only reflect in Y | The ARC's DT includes `rk3566-anbernic-rgxx3.dtsi`, which enables HDMI on VP0 (`:229-238`, `:714-718`). Primaries are handed out in window order, Smart0 first, and a primary may serve only its own CRTC (`vop2_create_crtcs`, `rockchip_drm_vop2.c`:2549-2587), so VP0 takes Smart0 and VP1 takes Esmart0. Smart1, Esmart1 and Cluster1 are mirror windows on the 3566 and never become planes. So the DSI CRTC has exactly two planes |
| ARC or RGxx3 docked on HDMI | VP0, HDMI-A-1, Smart0 (mainline) | Cluster0, free for VP0 while the panel's CRTC is off. Path (a). *Written, uncompiled (PLANE-DISPLAY, CU-PLANE-DISPLAY-5):* the picker takes the game's CRTC's planes, so a game on VP0 gets Cluster0 and a set at the TV's size; a plane another CRTC shows is never taken, so with VP1 lit VP0's menu uses (c) or (d) instead. The game finds VP0 through `THIMSY_OUTPUT`'s filter (2A.2) | none (a landscape TV) | Mirroring is out of scope (D-2), so Cluster0 is never needed on both CRTCs. Z0's docked dump checks this row |
| RK3588 (later) | a **Cluster**: in mainline Cluster0 to Cluster3 are the `PRIMARY` planes and every Esmart is `OVERLAY` (`rockchip_vop2_reg.c`, `rk3588_vop_win_data`). A linear buffer is accepted on a Cluster here, because the AFBC-only rule applies only to `VOP_VERSION_RK3568` | an **overlay Esmart** (linear dumb buffers), explicit `zpos`. Every Esmart can reach every video port. Path (a) | last pass, or Cluster AFBC 90/270 (for raw-GL windows, through Thimsy's SDL) | Never linear plus rotation on a Cluster: mainline accepts it but writes the rotation bits only for AFBC |
| RK3576 (later) | a **Cluster**: Cluster0 and Cluster1 are the `PRIMARY` planes, each for VP0 or VP1; every Esmart is `OVERLAY` (`rk3576_vop_win_data`) | an **overlay Esmart**, chosen per video port: Esmart0 and Esmart2 reach only VP0 and VP2, Esmart1 and Esmart3 only VP1 and VP2. So the hook picks a free Esmart whose `possible_crtcs` includes the game's CRTC. Path (a) | last pass only: in mainline its Clusters offer only `REFLECT_X`/`Y` | Cluster AFBC blocks are 32x8 |
| **RK3326** (px30 `vopb`; `vopl` is never used), landscape and OGA/RGB10-class portrait | DSI, **win0** (primary, the only window with a scaler) | **win2**, the CRTC's cursor plane: full panel size, premultiplied. Path (b). win1 (a linear "lite" RGB window, no scaler) is the backup on path (a) | none at all: no `rotation` property, not even 180, and no mirror. Last pass only | No `zpos` or plane-alpha properties: the order is fixed, win0 < win1 < win2 (`rockchip_vop_reg.c`:357-364). Premultiplied alpha only. No AFBC. Mainline `px30.dtsi` has no RGA node, so there is no 2D rotator |
| **H700** (DE33 mixer0; the display DT is out of tree and needs ROCKNIX-style patches), landscape and RG28XX portrait | the mixer's CRTC, the panel, **UI0** (primary; every channel scales) | **UI1**: linear ARGB, **straight alpha**, `zpos` above UI0, plane alpha 0xFF. Path (a). UI2 and VI0 stay spare | none: UI and VI layers have no rotation property, and mainline `sun8i-rotate` matches only the A83T. Last pass | Scanout buffers must be CMA, because there is no IOMMU. Mixer0 has `vi_num` 1 and `ui_num` 3; default `zpos` VI0 0, UI0 1, UI1 2, UI2 3. This corrects the first version's "premultiplied": the inputs blend as straight alpha because the mixer never sets its premultiply register (2A.3; Z1 confirms). The panels are SPI-initialised parallel RGB panels (3.3) |
| **S922X** (Meson G12B; the Odroid Go Ultra is portrait, 480x854) | **OSD1**, the only RGB plane: `zpos` immutable at 1, must fill the CRTC, upscales up to 5x, cannot downscale, no rotation or alpha (`meson_plane.c`:95-98, 566) | none: VD1 is YUV-only and sits below OSD1 (`meson_overlay.c`:184-187, 811-814, 859). Path (d) under either overlay; (c) only for a game running with the gate off | last pass | Nano renders at the panel's size, because OSD1 cannot downscale |
| **Snapdragon** (SM8250, SM8550, SM8650; later). The Retroid Pocket 5 and Mini (SM8250) are portrait (3.3) | one DMA or VIG pipe (SSPP) | another pipe, explicit `zpos` (0 to 255), premultiplied. Path (a) | last pass. `ROTATE_90` only where a `TEST_ONLY` commit accepts it, and only for raw-GL windows through Thimsy's SDL: in mainline that is SC7280's VIG0 with NV12 UBWC only; ROCKNIX patches add UBWC inline rotation on SM8550 and later, and, on SM8250 and SM6115, 90 and 270 on any pipe through the SDE rotator (patches 0200 to 0202): a hardware copy of the whole frame, not a GPU pass (3.3 vii) | msm has several primaries at equal `zpos` (ROCKNIX's libliftoff `zpos` fix), so the hook always sets `zpos` |

**Rules for every family:**

- **Always set `zpos` explicitly** where the plane has it. VOP2's defaults differ between kernels: mainline gives Esmart0 3 and Cluster0 4 (the menu above), while ROCKNIX's reorder puts Cluster0 at 2 and Smart0 at 4 (the menu below).
- **Never set a CRTC background colour together with plane alpha on VOP2.** vop2 rejects that combination ("Alpha-blending with background color is unsupported", `rockchip_drm_vop2.c`:1169-1172). The CRTC `background_color` property is newer than v6.12, so a device kernel may not have it at all.
- **The plane is disabled while the menu is hidden.** Keeping a transparent plane enabled would cost scanout bandwidth on every frame. gamescope keeps an empty plane enabled to shorten the first show; this design disables it and measures the first show (Z9).

**The ARC's third plane, if it is ever needed.** Dropping the VP0 HDMI endpoint in Thimsy's ARC device tree would make Smart0 the DSI primary and free Esmart0 for a linear menu. That costs HDMI output, which is in v1 (OA-69 Q10), so it is not chosen.

### 4.4 Lifecycle

**Before the launch** (W37-arcade). Nano's launch site runs the shared writers to an emulator's settings before it commits the launch, as on Android. For an arcade core that is Thimsy's per-game arcade remap (`nanohotkeys::arcadeRemap`, `arcade_controls_plan.md` 6). The writers find RetroArch's files through `nanoplat::Launcher::retroarchFiles`: the config every launch passes, `/storage/.config/retroarch/retroarch.cfg`, its `config/` folder, and "~/" as the game's HOME. They stand down while `Launcher::runningEmulators` names RetroArch, which on Linux is the game that `sys.thimsy.game.pid` names, by its executable. The session and the stage run no writer of their own (`DECISIONS.md` W37-arcade-2). In the overlay, the launch worker runs the remap after the game under it has closed, and `provision` at each raise leaves RetroArch's files alone while the stage's game is RetroArch.

**Launch**

1. Home Nano's `LinuxLauncher` builds the argv from the emulator definition's `launch.linux` block (plan 6.4): the rotation keys for this device's panel (6), the hook mode (`linked`, `preload` or `none`) and the display mode (`kms`; `wayland` only for O7 definitions).
2. It writes `/run/thimsy/launch.json` and the session request `<seq>:launch`, then exits (REV4-1). It no longer forks the game itself (this amends B.7: `leaveQueued()` sends the request instead of `releaseForChild`, fork and exec).
3. The session waits for Nano's process to end, so the card is closed and master is free. Then it:
   - validates the request: the definition exists, and it is a port only if its kind says so (OA-45);
   - creates `/sys/fs/cgroup/thimsy/launch-<n>/` with `stage/` and `game/` below it, delegated to `nano` (the `cgroup.procs`, `cgroup.kill`, `cgroup.freeze` and `cgroup.events` files of `game/` are chowned to it);
   - starts `thimsy-stage --display kms --def <id> --output <connector> --rotation <deg>` as `nano`, without `uinput`, with `RLIMIT_RTPRIO` 2, in `launch-<n>/stage`, with the launch channel as fd 3, and writes `sys.thimsy.stage.pid`.
4. The stage:
   - opens no card in `kms` mode;
   - forks `nano --overlay` with `RLIMIT_RTPRIO` 2. The overlay starts parked: no XMB is built, it creates `/run/thimsy/overlay.sock`, and it waits in `poll()` on the tap, `stage.sock`, the overlay socket and the store watch;
   - sends `spawn` on the launch channel, with the RetroArch stdin pipe's read end (RetroArch only) and the write end of a pipe for the game's stderr;
   - the session forks the game into `launch-<n>/game`, in its own session and process group (`setsid`), as `nano` with `uinput` added only for a port, `RLIMIT_RTPRIO` 0, and the definition's environment plus the variables in 4.2. It writes `sys.thimsy.game.pid` and returns the pid and a pidfd;
   - the stage writes `sys.thimsy.stage.display` and keeps the stderr pipe (copied to the launch log).
5. The game opens the card as its first opener and becomes master, as in D4. At its first mode set and flip, the hook records the fd and the CRTC, connects to the overlay socket and exchanges the menu buffers (2A.3). The overlay writes `sys.thimsy.overlay.path`.

**Run**

- With the menu hidden, the hook passes every flip through. Only the game wakes for its frames: the parked overlay sleeps in `poll()`, and the stage waits on the pidfd, `cgroup.events` and its sockets with no timers.

**Summon**

1. padd sees the chord, turns intercept on (held outputs released, axes centred, in one batch), writes the mirror keys and sends the summon record.
2. The overlay wakes in under 1 ms, confirms the intercept lease on its tap connection, and runs `overlayShow`, which raises it to `SCHED_FIFO` 2 as on Android.
3. For the Quick Menu and the button map alike (OA-71), the shared hold asks `nanoplat::GamePause` to pause (2A.8), which sends `pause` on `stage.sock` (the stage adds reason `menu`, section 6) and then `pause on` to the hook (2A.5). It does not wait for either before it renders *(guess: so the map's 50 ms target still holds; Z9 measures it)*.
4. It renders its first frame. Once that frame's fence has signalled it sends `frame <idx>` and `show`.
5. The hook enables the plane in the game's next flip, or by its own thread if the game is gated or has not flipped for 2 frame periods. It answers `shown`.

**Close the menu**

1. The overlay sends `hide`. The hook disables the plane in the next commit (the game's, or its own) and answers `hidden`.
2. For either overlay, the hold's resume makes `GamePause` send `pause off` to the hook and then `resume` on `stage.sock`; the stage removes reason `menu` (RetroArch gets its `PAUSE_TOGGLE` back).
3. The overlay releases the intercept lease (`silenceGamePad(false)`) and drops back to `SCHED_OTHER`. Merger suppresses any input held at the switch until it is released (`Merger.h`:10-15). This replaces Android's `drop_fence_ns`.
4. Flips pass through again.

**Game exit**

1. The game's cgroup empties (`cgroup.events` `populated 0`), or its main pid exits and the stage writes `cgroup.kill`. That kills every descendant, including any that called `setsid` or `setpgid` and left the process group.
2. The game's fd closes with it, so the kernel removes its framebuffers (the menu buffers' included) and master is free.
3. The stage tells the overlay to quit (`SIGTERM`, then `SIGKILL` after 1 s) and exits 0. The session sees it end, removes the launch cgroup and restarts home Nano, as it does today when a game ends (`linux/docs/session.md`:103-104).

### 4.5 When the hook does not reach a game

**How it is detected.** No hook connects to the overlay socket within `first_frame_timeout_s` (default 10 s, set per definition) of the launch while the game is still running, or the hook connects and reports `path none`. Typical reasons: a static binary, an fbdev app, a bundled libdrm or EGL resolved through `dlsym(handle)` in a way the hook misses, Vulkan on `VK_KHR_display`, or a name starting with `X` (2A.4).

**What happens.** The game keeps running: nothing is killed or relaunched. The overlay sets `sys.thimsy.overlay.path=none`, so padd's hotkey tap sends the profile's `menu` action (the emulator's own menu) instead of summon 1. The hold-quit and the hotkey actions work as usual.

**A demotion is not a miss.** A hook that connected but whose plane was refused uses path (c) or (d), and the game still gets Nano's menu.

**What is recorded.** `persist.thimsy.overlay.miss.<key>`, keyed per port (its launch script) or per definition plus ROM, with the reason and the date. Game Settings shows "Nano menu: not available (reason)". There is no switch (OA-69 Q9). The next launch tries again, since trying costs nothing.

**Apps that run only under Wayland or X11** (Dolphin, Qt front ends, `westonpack` ports; later) are given `display: wayland` in their definitions and wait for O7's Stage.

---

## 5. The input path

### 5.1 Normal play

- The built-in pad goes from the source nodes through padd (grabbed and merged) to Thimsy Gamepad, which the game reads through evdev: SDL's joystick layer, RetroArch's `udev` joypad driver.
- **External pads (OA-69 Q14, which supersedes Q7).** The controls must behave identically on Android and Linux. So external pads go through padd too (`controls.md` 4): padd grabs each one, hides its node and re-emits it on its own uinput device, its mirror, with the pad's name, ids, keys, axis ranges and force feedback, and ABXY Swap, the hotkeys and the menu's input blocking apply to every pad, by position (owner's test 37). padd applies ABXY Swap live to Thimsy Gamepad and to every mirror (`controls.md` 5.3), emulators included, and each face button carries gammapad's source tag, so Nano reads every pad by its print (`controls.md` 5.4). `SDL_JOYSTICK_HIDAPI=0` stays, so no game reads `hidraw` behind padd. Motion-sensor and touchpad nodes are left alone. The parity spec is `docs/linux/controls.md` (OA-69); this document's chord tables (5.2, 5.3) are the summon part of it.
- **Keyboards** (including keys padd emits on Thimsy Keys) and **touch** are read by the game itself through evdev, as in D4 today.
- **The hotkey button never reaches the game while a stage runs.** padd withholds `pad.hotkey.button` (BTN_MODE on the ARC, A83) from Thimsy Gamepad, and `BTN_MODE` from every mirror (an external pad's guide button is a function button too, as on Android), while `sys.thimsy.stage.pid` is set, as Android's PhoneWindowManager never passes the Anbernic key to an app. On the home, MODE reaches Nano as today. A button used in a chord is withheld too, from whichever pad pressed it; a chord can span pads (`controls.md` 6).
- **Every known divergence from Android** (OA-69 Q14 asks for none). Each goes in the controls parity matrix in `controls.md`, and each that depends on the title is flagged in Game Settings:

  | # | Divergence | Where | Why, and what closes it |
  |---|---|---|---|
  | 1 | The hotkey tap opens the emulator's own menu, not Nano's | games the hook cannot reach (4.5) | No Nano menu without the hook. Z7 lists them; each title is flagged |
  | 2 | The game keeps running under the Quick Menu and the button map | SDL games recorded as deadlocking under the pause gate (2A.5) | The gate is their only pause. Z8 finds them; each title is flagged |
  | 3 | A game with vsync off is vsynced while the menu is shown, so its fps can change | path (a), only for the games in row 2 (both overlays pause every other game) | An async atomic commit cannot carry the menu plane (2A.4 a). Z2 measures it |
  | 4 | The Quick Menu and the button map are not shaded by a global shader (Android: the composition shader shades them too). Replaces "Hotkey + Select does nothing": OA-70 puts the global shaders and their toggle in v1 | every game, while a shader is on | The menu sits on its own plane, above the shaded game (2A.7; `global-shaders.md` 3.5, its question Q1) |
  | 5 | ~~Hotkey + Volume does nothing yet (Android: brightness)~~ | every game | Closed: brightness is in v1 under OA-69 Q14 (5.2; FEATURE-GAPS C-9) |
  | 6 | A long Back press closes the game only on a device that declares a Back key (Android: on every device) | over a game | *Overridden by PADD-CHORDS (2026-12-08; DECISIONS.md CU-PADD-CHORDS-6):* a device whose device.json names `pad.hotkey.back` gets Android's Back rules (a tap is Back on release, held 500 ms it closes the game). On the others Back is East, a game button, and the 3 s hotkey hold does the job (9.1, Q-4). No v1 device has a Back key |
  | 7 | Touch reaches the game under the menu | touch devices only, and only the games in row 2 | The overlay reads touch without grabbing it (5.4); every other game is paused under both overlays. A v1 limit |
  | 8 | RetroArch's own menu, reached only when the hook misses RetroArch, draws sideways on a portrait panel | portrait panels | `video_rotation` does not turn `gfx_display` (3.3). Not a controls row, but listed so the matrix is complete |

  Everything else in 5.2 to 5.6 is meant to match Android exactly, and S6 checks the matrix row by row.

### 5.2 The chord table while the menu is hidden (padd's hotkey layer)

The layer is ported from the PhoneWindowManager behaviour in `patches/thimsy/0001-thimsy.patch`:181808-181924, with the same timings. "Hotkey" means the device's `pad.hotkey.button`. On a device without one, Start + Select stands in, as on Android.

| Gesture (a game runs, the menu is hidden) | Android | Linux | v1 |
|---|---|---|---|
| Hotkey tapped alone (released under 3 s, not used in a chord) | Quick Menu (`qs_summon=1`) | summon 1. When the hook has not reached the game (4.5), the profile's `menu` action (RetroArch `MENU_TOGGLE`, DraStic's menu key, ScummVM's GMM). *Written (PADD-CHORDS, uncompiled): while `sys.thimsy.overlay.path` is unset or `none`, padd writes `<seq>:menu` to `sys.thimsy.padd.action` for the router or the session to run, and hotkey + Start and the button map open nothing (CU-PADD-CHORDS-8)* | yes |
| Hotkey + Button Map Button (`persist.gammaos.hotkeys.buttonmap`, default South, matched by position through ABXY Swap) | button map alone (`qs_summon=3`, `bmap_dev`) | summon 3, with `bmap_dev` naming the pad that pressed it | yes |
| Hotkey held 3 s alone | quit (hold-quit) | Close Current App through the stage (section 8's ladder). Replaces the session's MODE + Start combo (OA-69 Q3) | yes |
| Hotkey + R1 / L1 | save / load state | router: the profile's `save_state` / `load_state` | yes |
| Hotkey + R2 / L2 | fast forward / rewind | router: held keys on Thimsy Keys, so a hold works | yes |
| Hotkey + Start | Applications (`qs_summon=2`) | summon 2: Applications over the game (OA-69 Q2) | as OA-69 Q2 |
| Hotkey + Select | global shader toggle | the same: padd flips `persist.gammaos.shader.enable` on Select's press (on a worker thread), keeping the type; Select is withheld from the game. Back + Select on `fallback: back` devices (`global-shaders.md` 8). *Written, uncompiled (PADD-CHORDS, CU-PADD-CHORDS-3)* | yes (OA-70) |
| Hotkey + Volume | brightness | padd publishes the hotkey's state, and the session reads it with the volume keys (C-9). *padd's half written, uncompiled (PADD-CHORDS, CU-PADD-CHORDS-4): `sys.thimsy.padd.fn`, and `sys.thimsy.padd.fn_used` from the session counts as a chord; the session's half is SESSION-POWER* | yes (OA-69 Q14: controls identical; C-9) |
| Power held (session's long-press time) | Quick Menu > Power | `sys.thimsy.key.power_long`, then the overlay's `openQuickPowerMenu`. OA-17's 7 s, 12 s and 60 s rules are unchanged | yes |

A hold timer is cancelled at every summon, so a hold that began before the menu opened (possible only through the Power press) never quits a game once the menu is shown.

**The router.** One C++ port of `ThimsyHotkeyController`'s drivers (patch :182424-182717):

- `key` (a tap on Thimsy Keys, held 100 ms), `key_hold` and `key_toggle`;
- `retroarch_cmd` (sent to the stage, which writes it to RetroArch's stdin);
- `exit` (the stage's `close`), `force_stop` (the session's `quit-game`) and `none`;
- the `then` fallback after `timeout_ms`.

The router runs only while the menu is hidden, when the game is the only reader of Thimsy Keys. Profiles are the same JSON files (`HOTKEYS.md`), with Linux targets. Provisioning writes the matching binds into each emulator's config at launch (NanoHotkeys, with Linux paths).

*Written, uncompiled (PADD-ROUTER, 2026-12-08; DECISIONS.md CU-PADD-ROUTER-1 to 7; `controls.md` 11.10):* `linux/src/thimsy-padd/src/core/HotkeyRouter.h`. The profile is the running definition's (`sys.thimsy.game.definition` is its `id`), from `/storage/.config/thimsy/hotkeys` then `/usr/share/thimsy/hotkeys`, read once per launch; an action's `"linux"` object is its Linux target. `force_stop` is the stage's `close now`, not the session's `quit-game` as the list above had it (the stage owns the game's cgroup); without a stage `exit` and `force_stop` are the session's `quit-game`. `key_sequence` is in too, and the hold-quit, the Quit Game Button and the long Back run the profile's quit. The menu action of 4.5 is run by the router directly. The Linux profiles themselves are PROVISION's.

### 5.3 The chord table while the menu is shown (intercept on)

| Gesture (the menu is shown) | Linux | v1 |
|---|---|---|
| Hotkey tapped (released under 3 s) | padd sends summon 1 on the tap. The overlay treats summon 1 while shown as "close": it resumes the game from any depth | yes |
| Hotkey held 3 s | nothing. Hold-quit is off while the menu is shown, so a hold never kills a game from behind a hung menu | yes |
| Hotkey held 10 s | **the emergency.** padd's own timer, never the overlay: padd drops every intercept lease, sends `overlay-reset` on `stage.sock` and logs it. The stage then does what its heartbeat watchdog does (section 8, guard 2). The game keeps running | yes |
| Hotkey + any button | nothing; the button goes to the overlay on the tap as a normal press. Router chords are off while shown. **Except Select:** padd toggles the global shader, as while hidden, and does not pass Select's press to the overlay, because Android's Nano also toggles over its own menu (`global-shaders.md` 8) | yes |
| Power held | as while hidden (Quick Menu > Power; OA-17) | yes |

So a user with a hung menu has one safe action, a 10 s hold, which never closes the game. The hotkey's press and release never reach the overlay as navigation; only the tap's summon record does.

### 5.4 While the menu is open

- The pad is silent to the game. padd sends its batches on the tap, and the overlay's `pollInput` reads them (G7-input's open gap). External pads go through padd (5.1), so they are silenced the same way *(`controls.md` 4.8)*: each external pad's mirror does what Merger does, releasing every held button and centring every axis on the mirror in one batch on intercept, then sending the pad's events only to the tap, each batch led by a pad record naming the player. The original node stays grabbed all the time, so no release has to be written into it, and the guide press that opens the menu never reaches the game.
- **Keyboards:** padd grabs keyboard nodes during intercept (new) and passes their events on the tap, so a key typed in the menu never reaches the game. The overlay never opens Thimsy Keys.
- **Touch** is read by the overlay itself. It is not grabbed, but the game is paused under both overlays (OA-71), so it does not act on it. Only a game running with the gate off (5.1, divergence 2) sees it too: a v1 limit that matters only on touch devices (the ARC and most H700 and RK3326 devices have none). *(Guess: a paused game reads nothing while gated, but touches queued in its evdev buffer may reach it after resume; S6 checks.)*
- The overlay drains its fds at show (`NanoMenuOverlay.cpp`:569-577), so the summon press does not act in the menu. Merger already suppresses inputs held across the switch.
- **Navigation is confined to the Quick Menu.** On Android the Quick Menu is a category of the XMB: `overlayPrepareXmb` snaps `mPs3CatIdx` to it (`NanoMenuOverlay.cpp`:653-673). Over a game on Linux the full XMB is out of v1 (9.1), so left and right must not leave the Quick Menu category. That is new Nano code (section 10).

### 5.5 Keys sent to the game from the menu

A menu row that ends by sending a key to the game (the provisioned exit key in Close Current App; Save and Load rows later, OA-69 Q1):

1. The pause gate is lifted first, so the game can read the key: the overlay drops its hold (`overlayGameRelease`) and calls `GamePause::abandon(true)` (`overlaypause::releaseCall`, 2A.8), which sends `pause off` to the hook and no `resume`, so RetroArch gets no `PAUSE_TOGGLE` back and quits paused through `QUIT`. Android's `abandon(true)` does the same with its driver: the pause activity goes so the Esc reaches the game, and nothing else is undone. The overlay stays up while the game is asked to quit on the paths that send a key with the overlay up (a launch over the game, the overlay-home quit, the microSD move's RetroArch stop; a power-off hides first, `prepareShutdown`), so this call is the mechanism; the hook's own lift at `hide` (2A.6) is a safety net. Close Current App (`overlayQuitToHome`) has two branches:
   - **Overlay home** (`persist.gammaos.nano.overlay_home`): a game gets `abandon(true)`, then its Esc (`qr_send_esc`, the ladder on Linux), and the overlay stays up as the launcher; it is not closed. A plain app gets `stopping`, the force-stop (the stage's `close` on Linux) if it is still alive, then `abandon(false)`.
   - **Nano's DRM home:** no key is sent, a game included: `stopping` (Linux: `pause off`), then the force-stop (the stage's `close` on Linux, so the game reads its `QUIT` or `SIGTERM` with the gate open), then `abandon(false)` off the render thread, then the hide (`overlayHide`). An app kept running gets a plain `resume` instead.
2. The overlay sends `key <code>` on its tap connection, and padd emits it on Thimsy Keys: press, a 100 ms hold, release. When it is sent depends on whether the menu closes:
   - **A row that closes the menu** (Save and Load later): once the hook has answered `hidden` and the intercept lease is released.
   - **A path that keeps the overlay up** (item 1's list): as soon as `abandon(true)` has returned, without waiting for `hidden`, which does not come while the overlay is up. The gate is open by then (`pause off` is sent), and intercept does not stand in the way: padd grabs the source pads and keyboards during intercept, not Thimsy Keys, its own output, and emits an overlay's `key` request there whether or not intercept is on.
3. The game reads Thimsy Keys itself. The overlay never reads it, so the key cannot act as menu navigation.

For a row that closes the menu, if the hook does not answer `hidden` within 500 ms, the overlay drops the key and logs it. A path that keeps the overlay up waits for no answer, so it never drops its key on this account. When the hook has not reached the game, there is no overlay over it, and padd's router sends the key on Thimsy Keys directly. Check: O5's Close Current App over DraStic.

### 5.6 After close

- Back at the top level, or the hotkey tap at any depth, resumes (`overlayResume`).
- The overlay releases its intercept lease. Held inputs stay suppressed until they are released.
- The plane is disabled and the pause gate lifted (4.4).
- **Q4's pass rule applies:** held buttons released within one frame, and one built-in pad visible over 20 launches.

---

## 6. Each emulator in the light package

| Emulator | Frame path and rotation | Close (graceful step) | Save / Load (router) | Own menu (hook not attached) | Button map reader | Risks to check |
|---|---|---|---|---|---|---|
| **RetroArch 1.22.2 and its cores** (fceumm, snes9x, sameboy, mgba, genesis_plus_gx, picodrive, pcsx_rearmed, mupen64plus_next, libretro-flycast, mame2003_plus, FBNeo, ...) | The KMS `drm_ctx` with EGL on GBM, as today; no Wayland build in v1. The hook is linked into `drm_ctx` and wraps its `drmModePageFlip` (`drm_ctx.c`:622, 634). Rotation: `video_rotation` provisioned per device, composed with the core's own rotation in the final MVP; never `screen_orientation`. On portrait panels its widgets, OSD messages and input overlays are provisioned off, because they draw with the unrotated MVP (3.3). Cost: zero per game frame, hidden or shown (the game is paused while either overlay is shown; S922X costs only Nano's frames then) | `QUIT` on stdin (`stdin_cmd_enable=true`), wait 3 s. `SIGTERM` is graceful too | `SAVE_STATE` / `LOAD_STATE` on stdin; fast forward and rewind as held keyboard binds | `MENU_TOGGLE` | RetroArch reader at `/storage/.config/retroarch/retroarch.cfg`, plus remaps and overrides under it | `HAVE_STDIN_CMD` in this build *(to check)*; if absent, network commands bound to loopback by a patch (`HOTKEYS.md`:107). Whether `GET_STATUS` answers on the stdin interface *(to check)*. *RA-PATCH (written, uncompiled): `HAVE_STDIN_CMD` has no configure option at 1.22.2 and is on wherever libc has `fcntl`; the recipe fails the build without it, and `command.c` answers a stdin command on stdout (CU-RA-PATCH-4). The hook is linked by a link-order patch, `video_rotation` survives a core's own rotation, and `THIMSY_OUTPUT` picks the connector (CU-RA-PATCH-1 to 3)*. `PAUSE_TOGGLE` plus the gate (2A.5). With vsync off, `ASYNC` is dropped while the menu shows, which matters only if Z8 puts RetroArch's gate off. `--appendconfig` (plan 6.4) |
| **DraStic** (closed SDL2 binary, aarch64) | Thimsy's SDL2 KMSDRM, with the hook inside, if it links the system libSDL2 (through `LD_LIBRARY_PATH` if it bundles its own; otherwise the preloaded hook). Rotation depends on how it draws (Z4): through `SDL_Renderer`, SDL's projection rotation is free; raw GL gets a rotating plane through Thimsy's SDL where one is free (Cluster0 on the ARC, Z5), otherwise copy (i) in Thimsy's SDL. Both need DraStic on Thimsy's SDL, not a bundled one. Its own `screen_orientation` changes the DS layout, not the whole frame *(guess)*. Landscape devices: zero | its exit key, provisioned in `drastic.cfg`, sent as in 5.5, then `SIGTERM` (SDL2 turns it into `SDL_QUIT`) | keys provisioned in `drastic.cfg`'s controls, emitted on Thimsy Keys | its menu key | **new** Linux reader for `drastic.cfg` (the Android one reads shared_prefs XML) | Whether it links the system SDL2 (Z4, Z7). Its behaviour on `SDL_QUIT` and `SIGTERM` (save data flushed?). Its audio under the gate and after a thaw (Z8, S8). Not packaged yet |
| **PPSSPP 1.20.4** (PPSSPPSDL, GLES) | Thimsy's SDL2 KMSDRM plus the hook. Rotation: `InternalScreenRotation`, provisioned, with `SkipBufferEffects` off on portrait panels (3.3 iv). Its own UI is not rotated; it shows only on error screens, because Nano's menu replaces its pause menu | `SIGTERM`, which becomes `SDL_QUIT` (PPSSPP saves its settings) | keys in `controls.ini`, as DraStic's | Esc, the pause menu | PPSSPP reader moved to the Linux memstick path from the definition | Thimsy's SDL2 replaces Buildroot's (SDL-PATCH, 11.3; written, uncompiled). Audio under the gate and after a thaw (Z8, S8) |
| **flycast** (light: the libretro core; a standalone only if packaged) | Core: as RetroArch. Standalone: Thimsy's SDL2 KMSDRM plus `rend.Rotate90`. Whether that adds an offscreen pass (3.3 v), and whether it rotates its ImGui UI, are open (Z3, Z6); if the UI does not rotate, the standalone is a raw-GL app on portrait panels (a rotating plane where free, otherwise copy (i) in Thimsy's SDL). Either way it is a per-frame cost on portrait panels, counted in Q16 | as its host | as its host | as its host | RetroArch's reader, or Flycast's (Linux path) | a GL core in `drm_ctx` (Z6) |
| **ScummVM 2026.3.0** (SDL2, OpenGL graphics manager) | Thimsy's SDL2 KMSDRM plus the hook. `rotation_mode` provisioned, applied at the final draw, which covers its GMM. Cost: zero | `SIGTERM` (provision `confirm_exit=false`) | no Save / Load rows (engine-dependent); the GMM key | the GMM key (Ctrl+F5) | ScummVM reader for `scummvm.ini` keymaps (Linux path) | none beyond SDL2 KMSDRM |
| **PortMaster ports** | (a) System SDL2 with `SDL_Renderer`: projection rotation plus the hook; zero cost. (b) System SDL2 drawing raw GL or gl4es: on portrait panels a rotating plane where one is free, otherwise copy (i), both inside Thimsy's SDL. (c) A bundled SDL2: replaced by Thimsy's SDL2 through `LD_PRELOAD`, beside the preloaded hook (3.3), and then treated as (a) or (b). The hook never rotates or copies. A port whose SDL cannot be replaced still gets the hook (through its `dlsym` interposer) and Nano's menu, but is not rotated on portrait panels in v1 (flagged; Q16). (d) Static binaries, fbdev apps, a bundled libdrm the hook cannot see, X11-only or Wayland-only ports: no Nano menu in v1 (4.5), listed per port by Z7. The session forks the port with the `uinput` group (OA-45), so `gptokeyb` can open `/dev/uinput`; it keeps turning the pad into keys and sees nothing while intercept is on | `SIGTERM`, then the ladder (`cgroup.kill` catches helpers that left the group) | none, unless the port's `.gptk` maps one | none | **new** `.gptk` reader | 32-bit ports need armhf Mesa, SDL and the armhf hook. Audio under the gate and after a thaw (Z8, S8) |

Rules shared by all:

- **The game pauses under a raise the user summons over it,** one rule on both builds (W35-2, `overlaypause::raiseHolds`): the Quick Menu (OA-69 Q4), Applications, the button map (OA-71) and the power-hold menu. The keyboard, a pop-up, a toast, the Control Center and the PSP clock alone never pause it. The PSP clock pauses it only with Freeze App Under Clock, as its own reason.
- **The stage is the only owner of the game's run state.** It keeps a set of reasons to stop the game:
  - `menu` (any raise above, and the PSP clock's Freeze App Under Clock): the hook's gate (2A.5), plus `PAUSE_TOGGLE` for RetroArch. Never the cgroup freezer, which would freeze the hook's thread too.
  - `sleep` (asked by the session on the launch channel): the game's cgroup is frozen (`cgroup.freeze`). It is thawed when `sleep` is removed.
  - Waking from sleep with either overlay open leaves the gate in place until the menu closes.
  - If the stage does not answer `freeze sleep` within 500 ms, the session freezes the cgroup itself and, on wake, treats the stage as hung (section 8, guard 4).
- **For RetroArch** the stage first reads RetroArch's state (`GET_STATUS`). It sends `PAUSE_TOGGLE` only if RetroArch is not already paused, and at close toggles back only if it paused it. Android's `retroarch_cmd` driver applies the same rule from the same copy: `nano/NanoRetroArchCmd.h` (`parseRaStatus`, `raToggleAtPause`, `raToggleAtResume`), MIT and standard C++ only so the stage includes it by path and stays single-licence; it sits in `nano/` because the AOSP tree that builds the Android driver has no `libthimsy` (2A.8).
- **On Android** (W35-1, 2A.8) the menus freeze the app (`appctl`, nano-144's suspend through system_server), RetroArch too. The PSP clock's Freeze App Under Clock never freezes: it pauses the app through its lifecycle (`lifecycle`, ShaderControl's pause activity). A hotkey profile may name another driver (`retroarch_cmd`, `lifecycle`, `sigstop`, `none`).

---

## 7. Frame cost and latency

### 7.1 Targets (each measured in Phase 0 or in the phase named)

| Measure | Target | Check |
|---|---|---|
| GPU work per game frame, menu hidden, against bare `kms` without the hook | none: the game's GPU engine time and the GPU devfreq load are identical (with the global shader off; with one on, the shader pass alone, `global-shaders.md` 10) | Z6, SH-4 |
| Current drawn, menu hidden, 10 minutes of the same game, against bare `kms` | within 1 % | Z6 |
| Added input-to-photon latency, hidden and shown | none: the same process and the same flip; median under 1 ms against bare `kms` | S2 |
| The game while either overlay is shown | paused: no game frames and no game GPU work, S922X included; after close it runs at its rate from before the summon. A game running with the gate off (5.1, divergence 2) is measured and reported instead, including its fps with vsync off (divergence 3) | Z2, Z6, Z8, Z10 |
| Rotation costs on portrait panels (3.3's (i), (v) and (vii)) | measured (GPU or rotator time per frame, current drawn) and reported to the owner (Q16) | Z6 |
| Summon to first visible frame, button map (no XMB), including the plane's first enable and the pause | under 50 ms | Z9 |
| Summon to first visible frame, Quick Menu, warm | under 100 ms | Z9 |
| Summon to first visible frame, Quick Menu, first open within 10 s of a launch | under 250 ms | O3 |
| Menu frame time on G31, over a CPU-heavy game just paused, and over one running with the gate off (Z8) if any | 95th percentile under 50 ms at the cap from 7.3 (60 Hz over the paused game, 20 Hz over a game with the gate off); no frame over 100 ms | O6 (RK3326: N64 or PSP) |
| Close to game input restored | the same batch; the picture within one frame | O3 |
| Launch: extra time to the game's first frame from the session's hand-off and the stage | under 200 ms *(guess: no compositor starts; the overlay starts beside the game)* | S5 |
| Return to the home after a game | the stage's exit under 200 ms, then Nano's cold start as today | O1 |

### 7.2 Why the hidden overlay costs nothing

- **The game's frame path is untouched.** The hook's pass-through is a function call and a flag check. No buffer is copied, no commit is added, and no other process wakes.
- **No plane is enabled while hidden** (4.3), so the display controller fetches nothing extra.
- **Nothing else wakes.** The parked overlay sleeps in `poll()`. The stage has no timers while the menu is hidden. The heartbeat (section 8) runs only while the menu is shown.

### 7.3 While the menu is shown

- **On paths (a) and (b)** the display controller blends the menu plane, and the GPU does no work for the game's frames.
- **The overlay renders only when its picture changes.** That is capped at 60 Hz over a paused game, which is every game under either overlay (OA-71), and at 30 Hz (20 Hz on Mali-G31) over a game running with the gate off (Z8).
- **S922X and refused planes** cost only Nano's frames under either overlay, because the game is paused and Nano's frame replaces it (path d). Path (c), one blended quad per game frame, is used only for a game running with the gate off.
- **The overlay runs at `SCHED_FIFO` 2** while shown, as on Android, so a CPU-heavy game on RK3326's four A35 cores does not starve it. It drops back to `SCHED_OTHER` at hide.
- **The scrim wave is baked once and frozen** (`setScrimWaveFreeze`). The normal-map and animated passes are skipped while over a game.
- **The map-only raise never builds the XMB** (`mapOnly`, `NanoMenuOverlay.cpp`:532, 602-606).

### 7.4 Memory (1 GB devices: ARC-S, H700, RK3326)

| Part | Budget | Note |
|---|---|---|
| `thimsy-stage` | 5 MB RSS *(guess)* | A supervisor with no GPU context in v1 |
| `nano --overlay`, parked | 60 MB RSS | It starts parked and never loads the XMB until asked. Quick Menu icons, fonts and the map's art are kept (a few MB); everything else is paged out as on Android (`overlayGpuPark`, `overlayPageOutSelf`). The gamelist caches are dropped while parked if RSS is over budget |
| The menu buffers | 3 x 1.2 MB at 640x480 ARGB; on the ARC another 3 x 1.2 MB for the linear set, only when path (d) or a game on Cluster0 needs it (2A.3) | CMA on H700 and S922X: the CMA pool must fit them beside the game's buffers (S7) |
| The hook, in each game | under 1 MB *(guess)* | |

Swap on 1 GB devices is the owner's experiment (OA-69 Q5): a 1 GB swap file against compressed swap in memory, measured in S7. Without swap, `MADV_PAGEOUT` reclaims file-backed pages only.

---

## 8. Failure modes and recovery

**The rule: the menu is never stuck on screen, and the game's input is never stranded.** Four independent guards ensure it:

1. **The overlay itself.** Back at the top level, or the hotkey tap at any depth, resumes (`overlayResume`).
2. **The heartbeat, watched twice.** While the menu is shown, the overlay sends `heartbeat` every 500 ms on `overlay.sock` (to the hook) and on `stage.sock`. Both watchdogs use `CLOCK_MONOTONIC`, which does not advance in suspend, and the stage's is reset when the session sends `thaw sleep`, so a wake with the menu open never fires it.
   - The hook, after 2 s without a heartbeat or when the socket closes: disables the plane (on the next flip, or by a solo commit), lifts the gate and returns to pass-through. On path (d) the gate lifts after the put-back, and a put-back refused 3 times or for 2 s counts as done (CU-PLANE-MENU-16), so a lost overlay never holds the game.
   - The stage, after 2 s: removes reason `menu` from the run state (RetroArch gets its `PAUSE_TOGGLE` back), kills the overlay, which closes its tap connection and so drops its intercept lease (guard 3), and respawns it parked. The stage's watch is armed by the first `heartbeat` and stopped by `heartbeat off`, which the overlay sends when the menu hides (CU-STAGE-CORE-5; written 2026-12-08, uncompiled).
3. **padd.** *Written, uncompiled (PADD-ROUTER, 2026-12-08; DECISIONS.md CU-PADD-ROUTER-8, -10).* Before it padd re-applied a stale `sys.thimsy.padd.intercept=1` at start-up, and nothing cleared intercept when a client disconnected. The behaviour now:
   - intercept is a lease held by a tap client's connection, not a store key. padd turns it on at a summon on behalf of the connected overlay, and it stays on only while some tap connection holds it;
   - when the last holding connection closes, intercept goes off, in the same batch;
   - at start-up padd starts with intercept off and writes the mirror key `0`, whatever the store says. A live tap client asks again on its connection if it still needs it;
   - holding the hotkey for 10 s while intercept is on drops every lease and sends `overlay-reset` to the stage (5.3).
4. **The session.** If the stage dies, the session writes `cgroup.kill` on the launch's game cgroup, removes the cgroup and restarts the home once the game's fd has closed and master is free.

| Failure | What happens | Recovery |
|---|---|---|
| **Game hangs in user space** (no frames, ignores input) | The hook's thread still runs, so the menu shows over the last frame through solo commits | Close Game / Close App (`GamePause::closeGame`, the stage's `close now`) kills it at once, with no save (OA-80). The 3 s hold while the menu is hidden runs the ladder (below) |
| **Game ignores the graceful close** | — | The ladder (every close but Close Game's `close now`, which starts at its last step, `cgroup.kill`, with no grace): the gate lifted, then `QUIT` on stdin or `SIGTERM` (plus a provisioned exit key, 5.5) → wait 3 s → the session's `quit-game` (thaw, `SIGTERM` to the group, then `cgroup.kill` 3 s later). On Android this is `overlayCloseRunningApp`'s 10 s with re-sends |
| **Game wedges the GPU** (a job the driver must stop; Android's GPU Lock Test `hang`) | The overlay's GL calls wait behind the game's stuck job, so no menu frame comes | Not built: the CPU Quick Menu of 8.1 (`thimsy-rescue`), drawn without the GPU through the hook. Until then the driver's job timeout and reset *(guess, Z12)*, then the menu or the 3 s hold |
| **Game is unkillable** (uninterruptible sleep, a GPU hang) | `cgroup.kill` does not empty the cgroup; the game still holds master and the panel | After 10 s the stage gives up and exits. The session cannot show the home until the game's fd closes, so the recovery is OA-17's forced reboot (the long power hold). This is D4's case today, and the trade-off this design accepts (section 2, question Q15). The leftover processes and the cgroup are logged |
| **Game crashes** | The cgroup empties; its fd closes, which removes the menu's framebuffers and frees master | The stage exits and the home comes back, as today |
| **Game spawns helpers** (gptokeyb, scripts, daemons) | They stay in the game's cgroup, even after `setsid` or `setpgid` | `cgroup.kill` ends them with the game |
| **Overlay crashes while hidden** | The game is unaffected; the hook's socket closes and it keeps passing flips through | Respawned parked after 1 s, 2 s, 4 s; the hook reconnects. After 5 crashes in a minute, not respawned, and `sys.thimsy.overlay.path` becomes `none`, so the hotkey tap opens the emulator's own menu |
| **Overlay crashes while shown** | The overlay socket and its tap connection close | The hook disables the plane and lifts the gate; padd drops the lease at once (guard 3); the stage removes reason `menu`. Then the overlay is respawned as above |
| **Overlay hangs while shown** | No heartbeat | Guard 2, within 2 s; or the user's 10 s hotkey hold (5.3), which never closes the game |
| **The plane is refused, or the hook fails** | A `TEST_ONLY` refusal, or an unexpected error (not `EBUSY` or `EINTR`) from a commit putting the menu up | The game's original call is issued unchanged. After 3 refusals the hook demotes to (c) or (d) and reports it; the reason is logged |
| **padd crashes while intercept is on** | The game gets no pad input; the overlay's tap connection closes | The session restarts padd, which starts with intercept off (guard 3; written, uncompiled, PADD-ROUTER). The overlay sees its tap close, hides itself within 1 s and reconnects parked |
| **Stage crashes** | The game keeps its display, because it is master | Guard 4. Unsaved game data is lost, so RetroArch's SRAM autosave interval is provisioned (10 s) |
| **The hook never attaches** | — | Section 4.5: the game keeps running with the emulator's own menu; the miss is recorded |
| **Sleep with the menu open** | The session asks the stage to add reason `sleep`; the stage freezes the game's cgroup (the gate, if set, stays); the overlay idles while the panel is off | On wake the session sends `thaw sleep`. The menu is still open, the gate still holds the pause, the heartbeat watchdogs restart from zero, and the hook re-commits the menu plane by a solo commit. A frozen client is silent under dmix (REV4-5), but takes an ALSA xrun on thaw, so S8 checks DraStic, PPSSPP and the ports recover their audio |
| **A game changes its size or mode** | — | The hook disables the plane around the game's `drmModeSetCrtc` and re-enables it at the new size (2A.4) |
| **HDMI is unplugged during a docked game** | The game owns the display | The stage runs the ladder after 2 s without a connected output, and the home comes back on the panel |
| **HDMI is plugged in during a game** | — | v1: the game keeps its output. The next launch picks the right connector, as Nano does |

**Open: Nano's launch guard has no Linux signals (nano-144 launchhang48, W39-SYNC035B).** The shared guard (`nano/NanoLaunchGuard.h`) closes an old app by whether it ever drew a window (launchhang-1) and gives up a start that drew nothing in 30 s with "The game did not start" (launchhang-3). On Linux nothing writes `win_drawn_pkg`, yet `overlayLaunchCommand` sets `launch_start_ms` and `commitLaunch` sets `launch_app`. So once the overlay's launch path is wired on Linux, `drewFrom` returns No for any game launched from the overlay more than 20 s ago, and `decide` force-stops it with no ESC (no save); and `overlayGetPids` looks processes up by Android package name, so every launch counts as cold and `startFailed` gives up every start after 30 s. Today the overlay launch still runs `am start`, so this is latent. Requirement, before LAUNCH wires the overlay launch (O1): give `win_drawn_pkg` a Linux writer (the stage's first-frame or ready report, launchhang-7), with the old instance's process group in place of `am force-stop`, or make `drewFrom` return Unknown on Linux.

### 8.1 The CPU Quick Menu: when the game wedges the GPU (design only, W37-docs)

Android has `nano-rescue` (nano-144, `PLAN.md` sections 4 to 6): a small process with no EGL or GLES that watches the overlay's heartbeat, and when a Quick Menu summon gets no frame, or one GPU section of the overlay runs too long, draws a simple Quick Menu with the CPU on its own SurfaceFlinger layer (Close Game or Close App, Resume, Restart, Power Off). System Settings > CPU Quick Menu (`persist.gammaos.nano.rescue.always`) sends every summon to it, and the GPU Lock Test app hogs, hangs or stalls the GPU to check it. On Linux none of this exists yet. Section 8's guards cover a hang in user space and a dead or hung overlay, but not a GPU the game wedged: the overlay draws with the same GPU, so its next GL call waits behind the game's stuck job, no menu buffer is ready, and the hook has nothing to show. This section is the Linux design, decided by Claude for owner audit (`DECISIONS.md` W37-docs-7). The owner confirmed it (OA-82 Q4): the CPU menu may draw on the screen layer the running game holds. Nothing of it is built.

**What is reused, unchanged (OA-73).** `NanoRescueCore` (the loop, the verdicts it acts on, the latch, the recover timer, the blind mode), `NanoGpuStall.h` (when to take over), `NanoRescueMenu.h` (the rows, the No / Yes confirm of `NanoConfirm.h`, Close's label from `NanoCloseLabel.h`), `NanoCpuRaster` (the drawing, with the FreeType text of PLAN D10), `NanoRescueShm.h` (the heartbeat's layout and its reader), `NanoRescueInput.h` and the host end-to-end test `NanoRescue_e2e_test.cpp`. Linux supplies only the interfaces `NanoRescueCore.h` declares: `Clock`, `Env`, `Actions` and `Surface`.

**Who runs it.** A new small process, `thimsy-rescue`, started and watched by `thimsy-stage` beside `nano --overlay` for every launch, like the overlay (respawned with the same back-off). It links no EGL, GLES or GBM. A separate process, not a thread of the stage, padd or the overlay, for PLAN D4's reason: a thread stuck in the GPU driver can hold locks of its own process, and the stage must never block. Its sources are the shared files above plus `nano/platform/linux/rescue/` (its `main` and the four Linux interfaces), with its own CMake target.

**The heartbeat.** The overlay already writes it, from shared code (`gpuBegin`, `gpuEnd`, the state and flags). On Linux it lives on tmpfs at `/run/thimsy/nano/overlay_hb`: the session makes `/dev/nano` a link to `/run/thimsy/nano` (a `path-roots.json` row, `disposition: link`, as for `/data/system`), so `NanoRescueShm.h` keeps its path and neither process needs a Linux change to find it. `thimsy-rescue` maps it read-only and runs `nanostall` on each 50 ms tick, as on Android.

**How it reaches the screen.** Not through a DRM lease of its own. A lease needs a CRTC and a connector as well as a plane (the kernel refuses a lease without them), and the game, which is DRM master, drives that CRTC. Only the game's DRM fd can put a buffer on the game's CRTC, so the CPU menu goes through the plane hook, on the hook's own thread, which makes only KMS calls and never touches EGL or GL (allowed by the owner, OA-82 Q4; it does not answer Q15):

- `thimsy-rescue` serves `/run/thimsy/rescue.sock` (`SOCK_SEQPACKET`, peer credentials checked as for `stage.sock`). The hook connects to it at attach, beside its `overlay.sock` connection.
- At the first `rescue show`, the hook allocates two linear dumb buffers (XRGB8888, the menu plane's size; on VOP2 from 2A.3's linear set; CMA on H700 and S922X) on the game's KMS fd, adds them with `ADDFB2`, and passes their dmabufs to `thimsy-rescue` (`SCM_RIGHTS`). `thimsy-rescue` maps them and paints with `NanoCpuRaster`, bracketing each frame with `DMA_BUF_IOCTL_SYNC`, then sends `frame <idx>`. The hook answers `presented <idx>` when the commit returns, which is `Surface::presentedFrames`.
- The hook shows the frame with the solo commit it already has (2A.4: blocking, no event, serialised with the game's flips): on the menu plane on path (a), on win2 on path (b), and by replacement on the primary on paths (c) and (d), since (c) draws with GL. A rescue frame replaces the overlay's menu buffer while the rescue is shown. At `rescue hide`, path (d)'s put-back of the game's last framebuffer runs as usual.
- The commit can wait behind the game's last flip if that flip's fence waits on the stuck GPU job. Panfrost and Lima end a stuck job after their job timeout and reset the GPU *(guess: about 500 ms; check Z12)*, so the menu then updates slowly, not never. If no frame is presented within `kPresentMs` (1 s), `NanoRescueCore` runs blind, as on Android: input still works, with the same fixed layout.
- Where the hook never attached (4.5), there is no Nano menu over that game at all, so there is no CPU menu either. The 3 s hold-quit and the 10 s emergency still work.

**The interfaces on Linux.**

| `NanoRescueCore.h` | Android (`rescue/nano_rescue.cpp`) | Linux (`thimsy-rescue`) |
|---|---|---|
| `Env::read`: the summon | `sys.gammaos.nano.show_overlay`, `qs_summon` | the same keys, which padd mirrors (4.2); `thimsy-rescue` is also a tap client and sees the summon records |
| `Env::read`: what has focus, the Close dialog's name | `NanoFocus` from `fg_pkg` and Nano's launch keys | the stage's game (`sys.thimsy.game.pid`) and `/run/thimsy/launch.json`'s definition and ROM, through the same `nanofocus` rules |
| `Env::read`: screen on, setup, forced, overlay alive | `sys.screen.state`, the setup flag, `persist.gammaos.nano.rescue.always`, `init.svc_debug_pid.gammaos-nano-overlay` | `sys.thimsy.power.state`; setup never runs over a game; the same `rescue.always` key; the overlay's pid from the heartbeat, checked with `kill(pid, 0)` |
| `Env::read`: the function-button hold (PLAN D5) | evdev, with system_server's binder ping | not used: padd itself turns the hotkey into summons, and no system_server sits between. A menu that is stuck too is padd's 10 s emergency (5.3) |
| `Actions::suspend`, `resume` | `thimsy_app_control` | the Linux `GamePause` (2A.8): the stage's `pause` and `resume`, and the gate through `rescue.sock` |
| `Actions::terminate` | `thimsy_app_control` terminate | the stage's `close now` (OA-80): `cgroup.kill` at once, no save, as Close Game in the GPU menu |
| `Actions::killDirect` | SIGKILL of the package's processes | when the stage does not answer: the session's `quit-game` request (its own ladder, ending in `cgroup.kill`) |
| `Actions::thawDirect` | the binder and cgroup thaw | nothing to thaw (the menu's pause never uses the freezer, 2A.5); the stage's `resume` again |
| `Actions::power` | `sys.powerctl` | the session's `poweroff` and `reboot` requests |
| `Actions::restartOverlay` | `ctl.restart gammaos-nano-overlay` | the stage's `overlay-reset` |
| `Actions::setDropInput` | `sys.gammaos.nano.drop_input` | the intercept lease on `thimsy-rescue`'s own tap connection (section 8, guard 3) |
| `Actions::setRescueActive` | `sys.gammaos.nano.rescue_active` | the same key: the overlay leaves the raise to the CPU menu (`NanoMenuOverlay.cpp`, shared), and the stage holds the overlay's respawn while it is `1` |
| `Actions::clearSummon` | clears `show_overlay` and `qs_summon` | nothing: padd's summons are records, not held keys |
| `Surface` | its own SurfaceFlinger layer (`NanoRescueAsyncSurface.h`) | `rescue.sock` and the hook's two dumb buffers, on a thread of its own so no call blocks the loop |

**Closing and the guards.**

- Close Game or Close App, after Yes, is the stage's `close now` (OA-80), the same as the GPU menu's. Restart and Power Off are the session's requests; for the game they run their own exits (section 8's ladder). Resume hides the CPU menu, drops the lease and resumes the game.
- Section 8's guard 2 still runs: a stuck overlay stops its heartbeat, the hook lifts the gate and disables the overlay's buffer, and the stage kills the overlay. While `rescue_active` is `1` the stage does not respawn it; `NanoRescueCore` asks for that after a close (`kRecoverMs`).
- If `rescue.sock` closes or `thimsy-rescue` dies, the hook takes the CPU menu down (as for the overlay), padd drops its lease, and the stage respawns it.
- The 10 s hotkey hold (5.3) drops every lease, the CPU menu's too, and sends `overlay-reset`. It never closes the game.
- A game stuck in the kernel is still section 8's "unkillable" row: `close now` cannot empty its cgroup, and the forced power hold is the way out.

**System Settings > CPU Quick Menu.** On Linux the row is hidden today: its key is not in the settings dispatcher's table (W6-caps), so it is unsupported and the settings tree and the XMB leave it out (`settings_test` pins it). It stays class A in `prefs.json` until `thimsy-rescue` is built; then the key joins Linux's table, the row shows on both builds, and the class changes with it.

**GPU Lock Test on Linux.** A small test program, not in release images: `linux/tools/gpu-lock-test/` (*written, uncompiled, TOOLS-OVZ, 2026-12-08*; `DECISIONS.md` CU-TOOLS-OVZ-5 and -6). C11 with GLES 3 through Thimsy's SDL2 KMSDRM, so the hook attaches as it does to a game. Its context is the Android tool's, lost on a GPU reset; SDL2 cannot ask for that, so the program makes it through EGL on SDL's surface (CU-TOOLS-OVZ-7). On a driver without `EGL_EXT_create_context_robustness` it logs `no reset notification` and cannot see a reset (`PARITY.md` section 3). It has the Android tool's five modes (nano-144 `tools/gpu-lock-test`, with f50cadc9's probe), with the same numbers:

- `hog`: a full-screen draw whose loop is tuned (doubled, timed with `glFinish`) until one draw takes about 300 ms, then submitted back to back so the queue stays full.
- `hang`: every frame a draw of 2^31 - 1 steps that only the driver can stop, again after each reset (a lost context is made again). A fence follows each draw; about every second the log says how soon the last draw was seen finished (within milliseconds means its job was ended early, by the driver or a fault), how many are pending and how old the oldest is.
- `stall`: one such draw, then the drawing thread waits on its fence with no timeout and reads no events, so the program never answers. If the wait ever returns it logs whether the draw wrote the centre pixel and starts again.
- `ui-freeze`: the program sleeps for ever, with no GPU work.
- `probe`: offscreen 64x64 draws whose loop bound doubles from 1024 to 2^31 - 1, each waited on and read back. A draw that writes fewer of its pixels, or a context reset, was cut short: the probe stops and says at what length and time. A complete draw that is only quicker than the smaller draws predict is noted, not taken as a stop. A draw still running after 30 s is reported as a real lock, and waited on.

Every draw writes its own tag (1 to 250) in blue, so a pixel an earlier draw left is never counted as this draw's. A second thread prints the status every second (the mode, frames, the last draw's time, N, contexts and losses, the age of the oldest pending draw, the time since the last frame began, the probe's result), so a stuck draw still reports. A mode is picked by `--mode`, by the keys 1 to 5, or on the picker's five columns with left, right and South. Android asks Start or Cancel when another app sends a mode; the Linux tool does not, since only dev images carry it and only someone at a shell starts it (a recorded difference, `PARITY.md` section 3). Until the launch path (O1) can start it as a game, it runs through `ovz-run` (12.1). Check Z12 uses it.

**When.** After O5, with O6 (section 11), behind check Z12. Linux's GPU drivers stop a stuck job by themselves, so a wedge is shorter there than with Android's vendor driver; Z12 says how much shorter, and whether the CPU menu is still needed on each family. FEATURE-GAPS Q-22.

---

## 9. The Quick Menu and the button map over a game

### 9.1 The Quick Menu (`buildQuickMenuItems`, `NanoMenuPS3Menu.cpp`:1877-1914)

| Android row or behaviour | Over a game on Linux | v1 | Gap row |
|---|---|---|---|
| Kiosk Mode | follows S-8 (its target, Applications, is n/a) | as S-8 | S-8 |
| Power: Restart, Power Off | the session's `reboot` / `poweroff`; the game is closed first (ladder) | **yes** | Q-2 |
| Power: Recovery, Safe Mode, Boot Android | hidden by Cap | — | Y rows |
| Resume Audio Player | follows the music player | later | Q-11, M-2 |
| **Close Game / Close App** (the first row while an app or game has focus; nano-144's, `nanoclose::label`) | As nano-144, on both builds (`DECISIONS.md` OA-80, the owner: "Close at once"): `overlayCloseChosen` asks No / Yes first, opening on No (`GamePause::closeAsksFirst` true; the shared `NanoConfirm.h` and `NanoCloseLabel.h`, `nanoclose::confirmTitle`). On Yes, Linux runs `stopping` (the gate opens; the game is sent nothing), `GamePause::closeGame` (the stage's `close now`: `cgroup.kill` at once, no `QUIT`, Esc or SIGTERM, so no save; no Keep Running exemption) and `abandon(false)`. Android terminates the app while frozen | **yes** | Q-4 |
| The 3 s hotkey hold, and Close Current App by a long Back press | The 3 s hold quits as Quit does (`overlayQuitToHome`: the Esc for a game, then the ladder on Linux; no confirm on either build), not through Close Game's row. On Android a long Back closes the app, and Back held 3 s always ends in Nano's menu (backhold48: pop-ups and dialogs closed, the launched app stopped unless kept, Nano as the launcher). Linux mirrors that 3 s stage on Back-key devices (backhold-7): padd runs it from `nano/NanoBackHold.h` (W40-C4, CU-W40-C4-2). Over a game on Linux, Back (East) belongs to the game, so a long Back is not read; the 3 s hotkey hold does the same job. *On a device that declares a Back key (device.json `pad.hotkey.back`), a long Back closes the game as on Android (PADD-CHORDS, CU-PADD-CHORDS-6)* | the hotkey hold; long Back on Back-key devices written (PADD-CHORDS) | Q-4 |
| Dual-screen rows | hidden (single-screen targets) | — | Q-7, D-7 |
| Global Shaders | the same submenu as on Android; with the game paused, each change is shown at once behind the scrim (2A.7; `global-shaders.md` 9). Hidden by `Cap::GlobalShaders` until the runner ships | **yes** (OA-70) | Q-15 |
| Notifications | hidden by Cap | — | Q-16 |
| Wi-Fi, Bluetooth | the system actions, as on the home | **yes** | N-3, N-4 |
| Display > Brightness | the session's `brightness` verb | **yes** | D-1 |
| Display > Screen Orientation (per app) | hidden (the rotation contract) | — | D-6 |
| Display > External Display | hidden over a game in v1 | — | D-2 |
| Device > Performance Mode | the family's `fixedperf` and governor hooks | as S-4 | S-4 |
| Device > Fan, RGB, EQ, Deep Sleep | as their rows | as rows | S-5, S-6, S-30 |
| Device > Quick Resume | later | later | Q-10 |
| Device > version rows | yes | **yes** | — |
| Controller > ABXY Swap, DPAD/Analog Swap, sensitivity, invert | padd applies ABXY Swap live to every pad, the built-in one and each external pad's mirror, so the game feels it at once (OA-69 Q14, `controls.md` 5.3). The transforms follow C-2 | ABXY Swap in v1 (C-1); the transforms as C-2 | C-1, C-2 |
| **Save State, Load State** (new on Linux) | later (OA-69 Q1); the hotkeys stay. When added, a key-driven one closes the menu first (5.5) | later | Q-12 |
| **Button Map** (opens the map from the Quick Menu, as `bmapChordKey` does) | yes | **yes** | Q-9 |
| The PSP clock's standalone summon over an app (`pspclock_summon`, `NanoMenuOverlay.cpp`:510-525) | The clock drawn over the running game without opening the menu first. It needs a summon code and a padd or session trigger; none is designed | later | Q-1 |
| The ES-DE home's in-game scrim (`esdeInGameScrim`) | With the ES-DE home, the overlay over a game skips screen-covering theme backgrounds, as on Android | **yes**, with the ES-DE home (A78 item 8) | Q-1 |

Behaviour kept from Android:

- The scrim is `RGBA(0,0,0,dim)` with `persist.gammaos.nano.overlay.dim`, default 0.90, over the game. The overlay never reads the game's buffer, except on path (d) (2A.4).
- The Quick Menu category is snapped to with a clean stack.
- Back at the top level, or the hotkey tap, resumes.
- `fixedperf` is on while shown (the `hook:fixedperf-on` control key already routes it).

New over a game on Linux: navigation is confined to the Quick Menu category (5.4), because the rest of the XMB is not offered.

Not over a game in v1:

- The full XMB and game switching (Android's "launch another game from the overlay"). These come in O6 or later; Applications over a game follows OA-69 Q2.
- The Control Center (Q-7), which is dual-screen only.
- A performance overlay (Q-17).

### 9.2 The button map

- **Summon 3** opens the map alone. `overlayShow` (`mapOnly`) skips the XMB and calls `bmapOpenOverApp` (`NanoMenuButtonMap.cpp`:273-300).
- **The context** comes from the launch keys and the definition, not from `dumpsys`:
  - the definition id;
  - `launch_core`, `launch_rom`, `launch_system` and `launch_game`;
  - `sys.thimsy.game.pid`.
- **The device** comes from `bmap_dev`, written by padd.
- **What it shows**, as on Android: the emulator's reader, then Thimsy's chord rows from the hotkey profiles (`bmap::chordRows`), then the pad model with ABXY Swap and the remap.
- **It pauses the game, as the Quick Menu does** (OA-71, which replaces OA-69 Q4's "the button map does not pause"). Summon 3 sends `pause` on `stage.sock` and `pause on` to the hook (4.4, 2A.5), and closing the map lifts both. So under the map, as under the Quick Menu, the hook commits the menu alone over the game's last frame (2A.4 a), updates win2 (b), or puts Nano's frame on the primary (d). Opened from the Quick Menu's Button Map row, the game is already paused and stays paused.
- **On Android it pauses too** (OA-71, OA-72): written 2026-11-30, uncompiled. The raise's one hold (2A.8) covers the map alone and the map opened from the Quick Menu; `bmap::kPausesGame` is true. The device checks are in `TODO.md`.
- **Readers in v1:** RetroArch, PPSSPP, DraStic (new: `drastic.cfg`), ScummVM and PortMaster (new: `.gptk`), all on Linux paths. Flycast's reader comes if the standalone is packaged. Written, uncompiled (CU-BMAP, 2026-12-08): the readers take their places from the `ButtonMapPaths` seam (`nano/platform/seams/ButtonMapPaths.h`; Linux's in `nano/platform/linux/ButtonMapPaths.cpp`). RetroArch's udev binds are button numbers of the pad it reads, turned into codes through Thimsy Gamepad's keys; PPSSPP, ScummVM and gptokeyb read SDL's game controller, by position. The standalones' files are the Linux layout's until EMU-DEFS' definitions give them (DECISIONS.md CU-BMAP-4).
- **Any other emulator** gets "No reader for X" plus the chord rows and the pad, as on Android.
- **Its parts carry over:** the reader core (`NanoButtonMap`, `Nav`, `Art`) is plain C++ already. The reader paths are behind the `ButtonMapPaths` seam (CU-BMAP; FEATURE-GAPS Q-9).

---

## 10. What changes, per component

| Component | Change |
|---|---|
| **`libthimsy-plane`** (new, `linux/src/libthimsy-plane/`, MIT) | The plane hook (2A). Written in **C11**, an I12 exception: it is loaded into arbitrary games, including C programs and ports with their own runtimes, so it must not bring in libstdc++. Built for aarch64 and armhf. A pure core (`core/`: the per-family path picker and its `TEST_ONLY` demotion counter, the release bookkeeping, the pause gate's state, the solo-commit timer and the heartbeat watchdog, on an injected clock) and a thin shell (the interposers for libdrm, EGL and `dlsym` listed in 2A.2, and no others; the lazy atomic and universal-planes caps; dumb-buffer allocation and `ADDFB2`, including VOP2's linear set; building the atomic request; path (d)'s put-back of the game's last framebuffer; the `overlay.sock` client; the GL quad for path (c)). It never rotates, redirects or copies a game frame. About 1.5k to 2.5k lines *(guess)*. **Global shaders (OA-70):** while a shader is on, the substitution at the flip and the swap-time fallback, linking `libthimsy-shade`, with the record-only interposers of 2A.2 (2A.7; `global-shaders.md` 12) |
| **`thimsy-stage`** (new, `linux/src/thimsy-stage/`, MIT) | **A supervisor in v1**, written in C++17 like the session and padd (I12; with no wlroots in v1 there is no reason for C). A pure core (the close ladder, respawn back-off, the heartbeat watchdog on an injected monotonic clock, the run-state reasons, the miss record's keys (4.5); clock and I/O injected) and a thin shell: the launch channel, a pidfd and the game's cgroup (`cgroup.events`, `cgroup.freeze`, `cgroup.kill`), `stage.sock`, the RetroArch stdin pipe, starting and respawning the overlay, and the connector watch for the HDMI unplug. About 1k lines *(guess)*. O7 adds the Wayland compositor mode (C11, for wlroots' headers). **Written 2026-12-08 (catch-up STAGE-CORE, `DECISIONS.md` CU-STAGE-CORE-1 to 11), uncompiled (OA-36):** the cores, the shell, the Buildroot package with the marker `/usr/share/thimsy/features/stage`, core and io tests and a shell E2E with a fake session, game and cgroup tree (`linux/src/thimsy-stage/README.md`). Writing the miss record, the first-frame timeout and the power path's close are STAGE-2's; `thimsy-rescue`'s slot is RESCUE's |
| **Buildroot** | SDL2 and SDL3 with KMSDRM and two Thimsy patches: the hook linked in, and the rotation contract (plan 5.3 item 3): the `SDL_Renderer` projection with its viewport, clip and read-pixels rectangles; for raw-GL windows on portrait panels, a landscape window reported to the app, then a rotating plane where one passes `TEST_ONLY` (the ARC's Cluster0 with an AFBC `gbm_surface` and atomic commits, Z5; Snapdragon pipes, inline or SDE rotator), otherwise the rotated blit (3.3). Thimsy's `libSDL2-2.0.so.0` is also what a port with a bundled SDL2 is given through `LD_PRELOAD`, for both ABIs. RetroArch's `drm_ctx` with the hook linked, and its portrait-panel provisioning (widgets, OSD messages and input overlays off, 3.3). The `libthimsy-plane` package for both ABIs. The DraStic package (OA-67) and its `drastic.cfg` provisioning. *SDL2 and SDL3 with their patches: written, uncompiled (SDL-PATCH, 11.3; `thimsy-sdl2`, `thimsy-sdl3`, `features/sdl.fragment`); RetroArch's is RA-PATCH's.* The kernel fragments: cgroup v2 with the freezer (`cgroup.kill` needs 5.14 or later) *(to check in each family's fragment)*. No wlroots, seatd or libinput in v1 |
| **Nano** | The `nanoplat::OverlayLayer` seam (`available`, `create`, `show`, `hide`, `setOpaque`, `present`). The firmware implementation wraps today's SurfaceFlinger calls on the overlay's layer (now `nano/platform/firmware/OverlayLayerSf.cpp`, CU-OVERLAY-SEAM: the layer's creation, the show and hide transactions, the deferred show, the swap, and the focus ring's and parked banner's show, crop and hide), with no Android behaviour change. *Written 2026-12-08, uncompiled (OVERLAY-SEAM, `DECISIONS.md` CU-OVERLAY-SEAM-1 to 10): `nano/platform/seams/OverlayLayer.h` (`nanoseam::overlaylayer`, with `ready`, `setCrop`, `destroy` and `gamePauseGate`, the `Gate` the plane-hook layer hands to `LinuxGamePause::setGate`), `platform/firmware/OverlayLayerSf.cpp`, Linux's `platform/linux/OverlayLayer.cpp` (not available until OVERLAY-NANO), the host's `FakeOverlayLayer` and the shared rules' unit test (`test/unit/OverlayLayer_test.cpp`).* *Written 2026-12-08, uncompiled (OVERLAY-NANO, section 11.2).* The Linux `PlaneHookLayer` lives in `nano/platform/linux/display/DisplayOverlayPlane.cpp`: EGL on the render node, the hook's dmabufs (or, on VOP2, its own AFBC buffers) imported as `EGLImage` render targets, a fence per frame waited on before `frame <idx>`, the alpha form from `buffers`, the release bookkeeping, and path (d)'s frozen frame. `main_linux.cpp` accepts `--overlay` when `THIMSY_STAGE_SOCK` and `THIMSY_OVERLAY_SOCK` are set (revises G9-17). `Cap::OverlayApps` is true in the overlay process. `ControlKeys` accepts `qs_summon` and `show_overlay` there. `readTap` feeds `pollInput` and summon records; summon 1 while shown closes the menu. `InputPolicy::silenceGamePad` takes and releases the intercept lease on the tap connection instead of writing `sys.thimsy.padd.intercept`. **Navigation confined to the Quick Menu category over a game** (new: `overlayPrepareXmb` and the category moves). `NanoMenuOverlay.cpp`'s shell calls go behind the seam: the foreground app comes from the launch keys, force-stop becomes the stage's `close` (Close Game's already is: `GamePause::closeGame`, W35-1), the pause under every raise the user summons (the Quick Menu, Applications, the button map, the power-hold menu) becomes the stage's `pause` plus the hook's gate (the hold and `nanoplat::GamePause` are written, 2A.8; the overlay layer gives `GamePause` its `Gate` to the hook), `overlay_esc` and `qr_send_esc` become the ladder, key-driven rows close the menu and send the key through padd (5.5), and `fixedperf` is the existing hook. The `SCHED_FIFO` 2 boost works through `RLIMIT_RTPRIO`. The readers get Linux paths (written, uncompiled: CU-BMAP's `ButtonMapPaths` seam). NanoHotkeys provisioning gets Linux targets. The launcher's `leaveQueued()` writes `launch.json` and the `launch` request instead of forking |
| **`thimsy-padd`** | The hotkey layer and router (5.2), with hold-quit and router chords off while the menu is shown and the hotkey tap sent as summon 1 (5.3), or as the emulator's menu action when `sys.thimsy.overlay.path` is `none` (4.5). Summon records. MODE withheld while a stage runs. External pads mirrored through padd, grabbed all the time (OA-69 Q14; `docs/linux/controls.md` 4). Keyboards grabbed during intercept and passed on the tap; the overlay's `key <code>` requests emitted on Thimsy Keys (5.5). The 10 s emergency on padd's own timer. **Intercept as a lease held by tap connections** (new, section 8 guard 3): cleared when the last holder disconnects; start-up begins with intercept off and ignores a stale `sys.thimsy.padd.intercept=1` (replacing `main.cpp`:226's re-apply); the key becomes a mirror. This revises G3a-13 ("padd does not act on the hotkey") |
| **`thimsy-session`** | *Written, uncompiled (CU-SESSION-LAUNCH, 2026-12-08; `linux/docs/session.md` "Launches"): all of this row but `power_long` over the overlay; the MODE + Start removal and the power-off through the stage's `close` are STAGE-2's (W40-D1, CU-W40-D1-1 to 3); the stage and the game run as root until OA-27's switch; the sleep keeps the game group's SIGSTOP and SIGCONT beside the stage's freeze and thaw (CU-SESSION-LAUNCH-7); the stage and the game get Nano's eMMC jail (CU-SESSION-LAUNCH-14).* **Starts every launch** (amends OA-45's start path and B.7; recorded by OA-69): the `launch` verb; waits for Nano's exit; creates and delegates the launch cgroup; starts the stage as `nano` without `uinput` with `RLIMIT_RTPRIO` 2 and the launch channel; forks the game at the stage's `spawn`, with `uinput` only for a port (OA-45), `RLIMIT_RTPRIO` 0, its own session and process group; reports its wait status; writes `sys.thimsy.stage.pid` and `sys.thimsy.game.pid`; kills and removes the cgroup when the stage ends. Sleep asks the stage for `freeze sleep` / `thaw sleep` instead of sending `SIGSTOP` / `SIGCONT` itself (it freezes the cgroup itself only if the stage does not answer). The MODE + Start quit combo leaves `KeyMachine` (it moves to padd's hold-quit; OA-69 Q3). `power_long` is sent while the overlay runs. `linux/docs/session.md` gets these rows |
| **Emulator definitions** (`user_emulators_plan.md`, plan 6.4) | `launch.linux` gets `display: kms \| wayland` (default `kms`; `wayland` means O7's Stage; replaces plan 5.3's `kms \| kiosk`), `hook: linked \| preload \| none`, `sdl: system \| preload` (whether a port's bundled SDL2 is replaced by Thimsy's, 3.3), the rotation keys per emulator (`video_rotation` with the portrait-panel widget keys; `InternalScreenRotation` with `SkipBufferEffects` off on portrait panels; `rotation_mode`; `rend.Rotate90`), `first_frame_timeout_s`, `close` (the graceful step), the hotkey profile id, and the `port` kind that the session reads for OA-45 |
| **Launcher** | `argvFor` reads the definition, this device's panel rotation and the miss record (4.5). `startAndLeave` writes the launch request; the session, not the launcher, writes `sys.thimsy.stage.pid` |

---

## 11. Build phases and tests

The v1 bar is phases O0 to O5 on the ARC. O6 comes with each later family's wave; O7 comes after v1.

| Phase | Work | Unit tests (host, no GPU) | Host integration | Device exit check |
|---|---|---|---|---|
| **O0** Phase 0 checks (section 12) and this document | the test programs of 12.1 (*written, uncompiled, TOOLS-OVZ*) | their cores' `make check` (`core_test.c` in `linux/tools/overlay-z` and `linux/tools/gpu-lock-test`); `linux/tests/test_devtools.py` | — | the gates in section 12 |
| **O1** the session's launch path and the stage as a supervisor | the session's `launch` verb, launch cgroup, game fork with groups and limits, launch channel. The stage: `stage.sock`, the close ladder (lifting the gate first), `close now` (Close Game: `cgroup.kill` at once, OA-80), the RetroArch stdin pipe, the run-state reasons, starting and respawning the overlay, the session watching the stage, the HDMI-unplug ladder | stage core with a fake clock: ladder timings; `close now` goes straight to `cgroup.kill` with no `QUIT`, key or SIGTERM; respawn back-off; the run-state reasons (`menu` never touches the freezer; `menu` plus `sleep`; a wake with the Quick Menu open keeps the gate); the heartbeat watchdog does not fire across a sleep (monotonic clock, reset on `thaw sleep`); the miss record keyed per port, or per definition plus ROM. Session: a port gets `uinput`, nothing else does; the stage never does | real fork, exec and cgroups with `sleep` stand-ins *(needs cgroup v2 on the test host)*; a stand-in game whose helper calls `setsid` and is still killed by `cgroup.kill`; the session's fake-hardware E2E with a launch request and a stage pid | 50 launches and returns on the ARC through the stage with RetroArch and PPSSPP; no leaked fds or cgroups. *The stage's half and its unit tests are written (2026-12-08, CU-STAGE-CORE), uncompiled; its E2E uses a fake cgroup tree of plain files, so the real-cgroup run (a `setsid` helper killed by `cgroup.kill`) is still the session's host integration step* |
| **O2** the plane hook and Nano's presenter | `libthimsy-plane`; the `OverlayLayer` seam (Android implementation first, no behaviour change); `DisplayOverlayPlane`; `main_linux --overlay`; Cap and ControlKeys; parked start; Quick Menu confinement | Hook core against a fake KMS that records every call: hidden pass-through is byte-identical to no hook; shown turns a legacy flip into one atomic commit with the same `user_data` and no `ASYNC`; 3 `TEST_ONLY` refusals demote to (c); after 2 silent frame periods the hook thread commits alone, blocking and with no event; a game flip during a solo commit waits on the mutex; `release` only after the replacing commit completed; the gate lifts on `hide`, on socket loss and on heartbeat loss; a process name starting with `X` goes to (c); a mode set while shown disables and re-enables the plane; path (b) sets the universal-planes cap, not the atomic cap, at its first show; path (d)'s hide puts the game's last framebuffer back on the primary before it answers `hidden` and before the gate lifts; an atomic game on Cluster0 gets its menu on Esmart0 from the linear set. `FakeOverlayLayer` records show, hide and present; `overlayShow` and `overlayHide` take and release the intercept lease, drain, switch `SCHED_FIFO`, and run the `fixedperf` hook; left and right over a game never leave the Quick Menu category | the hook in a test game on the host's `vkms` with overlay planes and a writeback connector, and `nano --overlay` on llvmpipe rendering into the hook's dumb buffers *(guess: llvmpipe imports them through `EGL_EXT_image_dma_buf_import`)*: a debug summon shows the plane within 3 game frames; the writeback frame matches the golden scrim and Quick Menu; hide restores pass-through | the Quick Menu and the map over RetroArch on the ARC, from a debug summon, on Cluster0 |
| **O3** input and summoning | padd's hotkey layer, summon records, router, external pads through padd (OA-69 Q14), keyboards grabbed during intercept, the overlay's `key` requests, intercept as a lease; session changes; Nano reads the tap | padd chord machine with a fake clock. Hidden: a tap under 3 s gives summon 1, or the emulator's menu action when the path is `none`; a tap after a chord gives nothing; a 3 s hold gives quit; hotkey + South by position under ABXY Swap gives summon 3 with `bmap_dev`; hotkey + R1 routes `save_state`; MODE is withheld only while a stage runs; the summon record follows the intercept batch; a hold that began before a Power summon is cancelled. Shown: a tap sends summon 1 (closes the menu); a 3 s hold does not quit; a 10 s hold resets (drops every lease, `overlay-reset`); chords do not route. Intercept lease: the last holder's disconnect clears it in the same batch; start-up with a stale `sys.thimsy.padd.intercept=1` starts with intercept off. Router: each driver, plus the `then` fallback. Q4: held buttons released in the same batch | `padd-replay` goldens with summon records; a tap client sees summon then batches; the full chain on `vkms`: replayed chord, then the plane shown, then close, then input back; a killed tap client releases the game's pad | Android's summon matrix on the ARC (tap, map, hold-quit, Power long, emergency); Q4 over 20 launches; an external pad (S6). *padd's half written, uncompiled (PADD-ROUTER, 2026-12-08: the router, the lease, the keyboards, the key requests; `controls.md` 11.10); Nano reading the tap and asking for its lease is OVERLAY-QM's* |
| **O4** the light package on KMS with the hook | RetroArch's `drm_ctx` with the hook, and `retroarch.cfg` provisioning (`video_rotation`, `stdin_cmd_enable`, binds, SRAM autosave, `--appendconfig`); SDL2 and SDL3 KMSDRM with their patches; DraStic packaged; PPSSPP (`InternalScreenRotation`, `SkipBufferEffects` off on portrait panels), ScummVM (`rotation_mode`), ports with gptokeyb, `uinput` and the preloaded hook; definitions' `display`, `hook` and `port` kind; hotkey provisioning | provisioning writers against fixture configs (golden files), including each emulator's rotation keys per panel | — | the Quick Menu and the map over RetroArch (a GLES core and a GL core: flycast, mupen64plus_next), DraStic, PPSSPP, ScummVM and three PortMaster ports, each with working controls and the correct orientation on the ARC-D; one hook miss recorded with its reason |
| **O5** Quick Menu actions and the map on Linux | Close Current App, the pause under both overlays (OA-69 Q4, OA-71), Linux readers, the miss row in Game Settings | readers parse Linux fixtures (`retroarch.cfg`, `controls.ini`, `drastic.cfg`, `scummvm.ini`, `.gptk`); row visibility by Cap and profile; summon 1 and summon 3 both add reason `menu` and send `pause on`, and the map opened from the Quick Menu keeps the one pause; RetroArch already paused stays paused after the menu closes (`GET_STATUS` before `PAUSE_TOGGLE`) | on `vkms`: Close Current App lifts the gate and drives the ladder against a fake game; Close Game asks No / Yes and, on Yes, the fake game is killed with no `QUIT` or SIGTERM; a key row closes the menu and the key reaches the test game only after `hidden` | every row in 9.1 behaves as specified over each O4 emulator; the game is paused under the Quick Menu and under the map, the map opened from the Quick Menu included; Close Current App's exit key reaches DraStic, not the menu; 1 GB memory budget on an ARC-S (7.4) |
| **O6** H700 and RK3326, then S922X | per-family paths: (a) on UI1 with straight alpha on H700, (b) on win2 on RK3326, (d) on S922X ((c) only for a game running with the gate off); last-pass rotation on each portrait panel; the 20 Hz cap on G31 over a game running with the gate off (60 Hz over a paused one, 7.3) | — | — | the O4 matrix on one H700 and one RK3326 device, and on one portrait device of each where available; Z0 to Z3, Z6 and Z8 per family; menu frame time on RK3326 (7.1). With O6 too: the CPU Quick Menu (`thimsy-rescue`, 8.1) behind check Z12 |
| **O7** later | the Stage, for apps that run only under Wayland or X11 (Xwayland), with `wlr_output_layer` and libliftoff so it does not composite while the menu is shown (old checks S0 and S1); leases if the owner chooses them (Q15); an RGA-backed rotator for copy (i) where the SoC has one; a volume and brightness HUD over a game; the PSP clock's standalone summon; HDMI mirroring | — | — | — |

The host integration tests need `vkms`, Mesa and libdrm on the build host. Until the WSL distro has them (G10), these steps are "written, not compiled", as IMPLEMENTATION section G describes.

### 11.1 What phase O2's hook side wrote (PLANE-MENU, 2026-12-08)

Written, uncompiled (OA-36); `DECISIONS.md` CU-PLANE-MENU-1 to 16 record the choices.

| Part | Where | What |
|---|---|---|
| The protocol | `linux/src/libthimsy-plane/src/core/menu_proto.*` | Every `overlay.sock` line of 2A.3, parsed and written; the `grid` and `target` formats PLANE-DISPLAY sends and OVERLAY-NANO mirrors |
| The plane picker | `src/core/menu_plane.*` | The menu plane from the planes' own data (possible CRTCs, `IN_FORMATS`, `zpos`, `pixel blend mode`, `alpha`), not a table per chip (CU-PLANE-MENU-2): (a) on an overlay above the game, linear before AFBC; (b) on the cursor plane of a CRTC with no `zpos` (RK3326); the linear primary for a game on Cluster0 (Z5); the alpha form 2A.3 gives |
| The core | `src/core/menu.*` | The path picker and its demotion counter (3 refusals of the menu plane), the release bookkeeping, `shown` and `hidden`, the gate, the solo-commit timer (2 silent frame periods), (d)'s put-back before the gate lifts (counted done after 3 refusals or 2 s), the mode set, path (c), the heartbeat watchdog (2 s), on an injected clock |
| KMS | `src/shell/menu_kms.c` | Dumb buffers and `ADDFB2` (and the XRGB8888 framebuffer on the same memory for (d)), VOP2's linear set made when first needed, Nano's AFBC buffers imported, the caps set lazily at the first summon, the legacy flip turned into an atomic commit while the menu changes, the menu added to an atomic game's commit, the blocking event-free solo commits, `drmModeSetPlane` and one vblank for (b), the primary taken over and put back for (d), the frozen frame, the mode set, the gate |
| Path (c) | `src/shell/menu_quad.c` | One blended quad in the game's context at its swap, every GL state it touches put back; under S1 drawn into the shader's scanout buffer after the shader, so the menu stays unshaded |
| The link | `src/shell/overlay_link.c`, `src/shell/hook.c` | The hook's thread connects once the game has attached, retrying once a second, checks the server's uid, reads the lines with their fds, and runs the watchdog and the solo commits; hidden and connected it sleeps in `poll()` |
| The interposers | `src/shell/interpose.c` | The gate at the top of the swap and the flips; the menu's commits while it is up; ASYNC dropped while it is up; the re-shade under the pause by an atomic solo commit |
| Tests | `tests/menu_test.c` (`make check`); `tests/fake/` and `tests/shell_test.c` (`make check-shell`) | The core's cases of the O2 row in section 11, and (d)'s put-back that keeps failing; the hook itself against fake libdrm, GBM, EGL and GLES: hidden pass-through byte for byte, the converted flip, the gate and solo commits, the watchdog, the demotion, a name starting with X, path (b)'s caps, (d)'s put-back order, the mode set, Cluster0's AFBC set, the video reinit with a shader on, and the gate listener for Thimsy's SDL (SDL-PATCH) |

**Not written here:** `nano --overlay`'s side (OVERLAY-NANO), the stage (STAGE-CORE), padd's summon (O3), the docked plane and the `grid` and `target` senders (PLANE-DISPLAY, since written: 11.4), the hook linked into SDL and RetroArch (SDL-PATCH, RA-PATCH; *RetroArch's written, uncompiled, CU-RA-PATCH-1*), and the host integration test on `vkms`.

**The device gates for the hook** (section 12): **Z0** (the plane dump: the picker's rules against each family's real planes), **Z1** (the two-plane commit and each family's alpha form; H700's straight alpha is a default until then), **Z2** (the legacy flip turned atomic, and the release rule), **Z5** (a game on Cluster0 with the menu on Esmart0), **Z8** (the gate, the solo commits, RK3326's win2, the watchdog, (d)'s put-back) and **Z9** (summon latency, which now includes the first summon's plane probe).

### 11.2 What phase O2's Nano side wrote (OVERLAY-NANO, 2026-12-08)

Written, uncompiled (OA-36); `DECISIONS.md` CU-OVERLAY-NANO-1 to 15 record the choices.

| Part | Where | What |
|---|---|---|
| The start | `nano/platform/linux/main_linux.cpp` | `--overlay` only with `THIMSY_STAGE_SOCK` and `THIMSY_OVERLAY_SOCK` set (revises G9-17); the log on `/run/thimsy/log/overlay.log`; `sys.thimsy.overlay.process=1`; EGL's default display on the surfaceless platform; the plane started before any thread; the realtime limit logged; NanoMenu in overlay mode, as main.cpp's overlay branch makes it, with the shared park (CU-OVERLAY-NANO-12) |
| No card | `display/EglWraps.cpp`, `display/Display.cpp`, `nano/NanoMenu.cpp` | `eglGetDisplay(EGL_DEFAULT_DISPLAY)` is Mesa's surfaceless display and a config gets `EGL_PBUFFER_BIT`; `startScanout` returns at once in overlay mode; readyToRun makes a layer with its own targets before the SurfaceFlinger wait (android-surface; CU-OVERLAY-NANO-2) |
| The plane | `display/DisplayOverlayPlane.{h,cpp}` | overlay.sock's server and its lines; the buffers' release rule; the canvas, `present()`, the fence, `frame` in order with `show` and `hide`; the heartbeat and `heartbeat off`; the miss; the mirrors of `path`, `shader`, `grid` and `target`; the layout size and the relayout (CU-OVERLAY-NANO-3 to -8, -11) |
| The GPU | `display/OverlayPlaneEgl.cpp` | the canvas; the hook's dma-bufs and Nano's own AFBC set (GBM on the render node) as EGL images with framebuffers; the finish quad (turned for scanout; premultiplied, straight, or opaque over the frozen frame); `EGL_KHR_fence_sync` (CU-OVERLAY-NANO-1, -15) |
| The layer | `OverlayLayer.cpp` | the seam on the plane: `available()` only in the overlay process; `create()` at the hook's size or the predicted one, with no window; show, hide, crop's visibility, the gate, opacity, present and destroy as lines; the gate handed to `LinuxGamePause` |
| Keys and capability | `controlkeys.d/overlay.inc`, `Capabilities.cpp` | `qs_summon` and `show_overlay` accepted; `Cap::OverlayApps` from `sys.thimsy.overlay.process` (CU-OVERLAY-NANO-9, -10) |
| Tests | `nano/platform/linux/tests/overlay_plane_test.cpp` (`tests/mk.d/overlay.mk`) | the hook's lines read and Nano's written in its format; the form per path; the mirrors; the release rule; the predicted size and the timeout; the plane against a fake hook on a real socket with a fake Gpu (frames after the fence, `show` after the frame, `hide` dropping frames, `release`, `alloc`, path (d)'s form, the heartbeat and its stop on a stuck fence, the miss, a reconnect, the relayout, the stale path); the seam in the overlay process |

**Not written here:** the Quick Menu's behaviour over a game (OVERLAY-QM: the confinement, the input hold, the tap's summon records, pop-ups over a game, the host scenario), padd's summon (PADD-ROUTER), the `grid` and `target` senders and the docked menu plane (PLANE-DISPLAY), the overlay's render rotation on portrait panels (ORIENT), and the host integration test on `vkms`.

**The device checks for Nano's side** (section 12): **Z1** (Nano's EGL on the render node drawing into the hook's dumb buffers and into its own AFBC set, the form per family, the picture the right way up), **S7** (the parked overlay's RSS under 60 MB on a 1 GB ARC-S), **Z9** (summon to first frame, with the plane's `shown` latency in the log). TODO.md "Catch-up OVERLAY-NANO" lists them with the rest.

### 11.3 What SDL-PATCH wrote (2026-12-08)

Written, uncompiled (OA-36); `DECISIONS.md` CU-SDL-PATCH-1 to 14 record the choices. Thimsy's SDL is the part of 3.3's rotation contract and 2A.2's "linked" hook that lives in SDL.

| Part | Where | What |
|---|---|---|
| The series | `linux/gpl/patches/sdl2/2.32.10/`, `linux/gpl/patches/sdl3/3.4.22/` (zlib) | 0001 adds Thimsy's KMSDRM module; 0002 routes `SDL_LoadFunction` to the hook; 0003 the KMSDRM changes; 0004 the GLES2 renderer's turn; SDL3's 0005 lists the open playback devices. Every change is under `SDL_THIMSY` |
| The pure core | `src/video/kmsdrm/SDL_kmsdrm_thimsy_core.*` (the same file in both series) | the panel rotation from `THIMSY_PANEL_ROTATION`, the picture's size, rectangles and the projection turned to the panel, the read-back turned back, copy (i)'s texture coordinates, the kernel's connector names, the rotating plane's ranking and the AFBC width rule |
| Copy (i) | `SDL_kmsdrm_thimsy_blit.*` (same in both) | a GLES 2 context of SDL's own; the app's landscape front buffer imported by dma-buf and drawn turned, nearest, into the scanout surface; the hook's fused shader blit when it offers one |
| The rotating plane | `SDL_kmsdrm_thimsy_plane.*` (same in both) | the planes read for the CRTC (type, rotation bits, zpos, `IN_FORMATS`), TEST_ONLY and a blocking modeset at the first frame, non-blocking flips with SDL's own event after, the plane off before SDL restores the console |
| The glue | `SDL_kmsdrm_thimsy.*` (the same below its "Common" line) | the window's mode (none, renderer, plane, copy), its surfaces, its swap (copy (i)'s blit context released when the window leaves copy (i)), `THIMSY_OUTPUT`, the hook's entry points, the audio under the gate |
| The hook's side | `libthimsy-plane`: `include/thimsy/plane.h`, `src/shell/real.c`, `menu_kms.c` | `thimsy_plane_ready()` (SDL uses the hook only at 1: every real function found, by handle when the hook is only linked, and no `THIMSY_HOOK=none`); `thimsy_plane_gate_listener`, told by the hook's thread after it releases `tp_g.lock` (`make check-shell`'s `gate_listener`) |
| The recipes | `linux/package/thimsy-sdl2/`, `thimsy-sdl3/`, `configs/fragments/features/sdl.fragment` | KMSDRM loaded dynamically, OpenGL ES only, the hook linked; libSDL2 the patched SDL 2.32 or sdl2-compat on Thimsy's SDL3 (a Kconfig choice); armhf copies as options |

**The environment it reads:** `THIMSY_PANEL_ROTATION` and `THIMSY_OUTPUT` (the session's), `THIMSY_SDL_ROTATE=0` (no turn, for checks), `THIMSY_SDL_PLANE=0` (never the rotating plane: copy (i), for Z5 and Z6), `THIMSY_SDL_GATE_AUDIO=1` (Z11's fix).

**Not written here:** the fused copy (i) and shader pass (it needs the runner to take a picture-oriented source and the hook's `thimsy_plane_shade_blit`, both blocked on SHADE-CHAIN, which owns `runner.c` and `shade_pass.c`; until then copy (i) with a shader costs two passes, and Q-15-sdlcopy is partly written, CU-SDL-PATCH-6), the 32-bit userland the armhf copies need, and a hook that takes the game's frame from SDL's rotating plane when it is not the CRTC's primary (TODO.md "SDL-PATCH").

**Its device gates** (section 12): **Z3** (an `SDL_Renderer` test app through the projection turn, landscape window on a portrait panel), **Z4** (DraStic's render path decides renderer or raw GL), **Z5** (Cluster0 through Thimsy's SDL; a refusal falls back to copy (i)), **Z6** (copy (i)'s cost, `THIMSY_SDL_PLANE=0` forces it), **Z7** (Thimsy's preloaded `libSDL2-2.0.so.0` in place of each port's bundled copy; also which libSDL2 implementation stays), **Z11** (sound after a long hold; on a failure, `THIMSY_SDL_GATE_AUDIO=1` for that emulator).

### 11.4 What PLANE-DISPLAY wrote (2026-12-08)

Written, uncompiled (OA-36); `DECISIONS.md` CU-PLANE-DISPLAY-1 to 7 record the choices. All of it acts at a query or a mode set, never on a frame.

| Part | Where | What |
|---|---|---|
| The game's output (D-2c) | `src/shell/interpose.c` (`drmModeGetResources`, `drmModeGetConnector`, `drmModeGetConnectorCurrent`; in dlsym's table) | With `THIMSY_OUTPUT` naming a connector, only it is listed and the others read disconnected with no modes; the CRTCs and encoders are untouched; an unplugged output hides nothing; the connectors are read without a probe |
| The colour (D-3, S-1/kms-colour) | `src/shell/interpose.c`, `src/shell/hook.c` | `/run/thimsy/colour`'s matrix, gains and dim as a CTM and a GAMMA_LUT ramp of `GAMMA_LUT_SIZE` entries in an atomic game's first modeset commit, or as property sets after a legacy game's first SetCrtc; the hook's thread watches the file and applies a change again |
| Refresh Rate Lock (S-25b) | `src/shell/interpose.c` | The keys read once per launch; the connector's mode of the game's size at the locked rate, for SetCrtc and for an atomic game's `MODE_ID` (swapped again in later commits that repeat the game's blob, `TEST_ONLY` ones too); a refused modeset falls back to the game's own mode; a refused later commit keeps the swap and returns its own error |
| The docked menu plane (Q-1-docked) | `src/core/menu_plane.*`, `src/shell/menu_kms.c` | A plane another CRTC shows is never the menu's: Cluster0 serves VP0 while VP1 is off (4.3) |
| `grid` and `target` (GRID-PUBLISH) | `src/shell/grid_worker.c`, `src/shell/hook.c`, `src/shell/overlay_link.c` | `grid` at each lock change while `crop.debug` is on, `target` when a custom preset's resolved target changes; both kept and sent again at every connect |
| Tests | `tests/shell_test.c` over `tests/fake/` (connectors, the CRTCs' colour and mode properties, blobs); `tests/menu_test.c` | The output filter (named, unplugged, unnamed), the colour on a legacy and an atomic game (DISPLAY-2's file; a CTM with a GAMMA_LUT, a CTM alone) and a change during the game, Refresh Rate Lock's `MODE_ID` swap in later, `TEST_ONLY` and refused commits, Refresh Rate Lock (taken, not offered, off), the docked plane and Cluster0 busy on the other CRTC, the `target` line; the docked picker |

**Its device checks:** Z0's docked dump (section 12), and the display checks in `TODO.md` ("Catch-up PLANE-DISPLAY": the filter with SDL and RetroArch on a TV, the colour on VOP2's CRTCs, the locked rate on a TV).

## 12. Phase 0 device checks

These run on the ARC-D first, then on one H700 device and one RK3326 device, landscape and portrait where available, on Thimsy's own build once builds resume. **Z0 to Z3 can run earlier** with small test programs (a KMS test game, a menu-plane client), before any emulator is packaged. No check touches the eMMC.

**How the GPU cost is measured:** Panfrost's per-process GPU engine time from `/proc/<pid>/fdinfo` (the `drm-engine-*` lines), the GPU devfreq load and `trans_stat`, and the current drawn.

| Check | What | Pass |
|---|---|---|
| **Z0** the plane dump (replaces S9) | `modetest -p`, plus the connector and CRTC lists, on each device. Record each plane's type, possible CRTCs, `IN_FORMATS` and modifiers, rotation mask, and `zpos` range or immutable value. Record the panel orientation property | Table 4.3 matches; any difference is fixed there before O2's shell is written for that family. Expected: on the ARC-D and ARC-S, both VP0 and VP1 are live and the DSI CRTC has two planes, its primary (Esmart0 in mainline, Smart0 with the reorder patch) and the AFBC-only Cluster0; the ARC-S panel is portrait, like the ARC-D's; RK3326 has no rotation property; H700 has UI0, UI1, UI2 and VI0; on S922X, OSD1 is at `zpos` 1 and VD1 is YUV-only; the Odroid Go Ultra panel is portrait; on the Retroid Pocket 5 and Mini (later), the panel is portrait, and whether the kernel offers `ROTATE_90` on RGB pipes (ROCKNIX's SDE rotator) is recorded. **Docked (PLANE-DISPLAY):** on the ARC-D with a TV on HDMI and a game launched docked, the same dump while the game runs: HDMI-A-1 on VP0 and the DSI CRTC off; VP0's primary (Smart0 in mainline); Cluster0's possible CRTCs including VP0, its `CRTC_ID` 0 before the first summon and VP0's after it, and its `zpos` range against VP0's primary; each CRTC's `CTM`, `GAMMA_LUT` and `GAMMA_LUT_SIZE` (VP0's and VP1's); the TV's mode list with its rates |
| **Z1** a static two-plane commit | One atomic commit puts a game-like XRGB buffer on the primary and an ARGB menu above it, at an explicit `zpos`: Cluster0 with an AFBC buffer that Nano rendered through Panfrost (plus a variant with `ROTATE_90`) on the ARC; win2, then win1, on RK3326; UI1 on H700. Once with premultiplied alpha and once with straight alpha. On the ARC also the linear set: a dumb-buffer menu on Esmart0 above a game on Cluster0. Also: Nano's EGL on the render node renders into dumb buffers made on the KMS fd (CMA on H700 and S922X) | Correct stacking and blending, with the alpha form recorded per family; the exact AFBC modifier recorded; no underflow in `dmesg` |
| **Z2** a plane injected into a legacy flip (the gate for path (a): no shipped handheld project converts legacy flips, 2A.4) | Thimsy's SDL2 KMSDRM and RetroArch's `drm_ctx`, each with the hook, run a 60 fps test animation. A debug summon toggles the menu every 500 ms; the menu animates at 20/30 Hz. Also with vsync off, and with a mode set while shown | No `EBUSY` and no dropped game flips; frame-time variance the same as without the hook; page-flip events reach the game, and the game never receives an event of the hook's; `ASYNC` dropped while shown, and the vsync-off game's fps while shown recorded (5.1, divergence 3; the test game runs with the gate off, the case where the conversion is used, 2A.4 a); buffers released only after replacement; the menu shows within 1 game frame of a ready buffer |
| **Z3** rotation in the game's last pass | On the ARC-D, the RG28XX and an OGA-class device: RetroArch with `video_rotation`, PPSSPP with `InternalScreenRotation` (`SkipBufferEffects` off), ScummVM with `rotation_mode`, flycast standalone with `rend.Rotate90` if packaged, and an `SDL_Renderer` test app through the SDL projection patch. For RetroArch, also a save state, fast forward and a core's message with the portrait provisioning (widgets, OSD messages and input overlays off), and the same without it, to find every sideways drawing path (3.3) | A correct picture; fps and GPU engine time within noise of the same content on a landscape panel; nothing drawn sideways with the provisioning; flycast's extra pass, and whether its UI rotates, recorded |
| **Z4** DraStic's render path | `LD_DEBUG=bindings` or `ltrace` on DraStic: does it draw through `SDL_Renderer` or raw GLES, and does it link the system libSDL2? | The path is recorded; it decides whether DraStic needs Z5 or copy (i) on portrait panels |
| **Z5** Cluster0 rotation on the ARC-D, through Thimsy's SDL (replaces S3b) | A raw-GL test app on Thimsy's SDL2: SDL allocates a 640x480 AFBC `gbm_surface` with `gbm_surface_create_with_modifiers` and Cluster0's modifiers, reports a landscape window, and commits atomically on Cluster0 with `ROTATE_270` and `ROTATE_90`; the pitch is a multiple of 64 pixels (vop2 refuses it otherwise). The hook, seeing an atomic game, puts the menu on the primary Esmart0 from the linear set, with an explicit `zpos` above Cluster0; the primary is disabled while the menu is hidden (legal in vop2, untested) | A correct picture; no VOP2 underflow or `POST_BUF_EMPTY` errors; frame timing the same as on the primary; the hook passes SDL's atomic commits through untouched while hidden. If it fails, raw-GL apps on the ARC use copy (i) |
| **Z6** proof that the hidden overlay adds no GPU work (replaces S3a, S3c and S4) | 10 minutes each of RetroArch with a GLES core, PPSSPP and DraStic, three ways: bare `kms` without the hook, the hook with the menu hidden, and the hook with the button map shown. On a portrait panel, also a raw-GL test app with copy (i), flycast standalone with `rend.Rotate90` if packaged, and on a Snapdragon portrait device the SDE rotator | **Hidden:** the game's GPU engine time and the devfreq load are identical to bare `kms`, and the current drawn is within 1 %. **Shown:** the game is paused, so its engine time stops; only `nano --overlay`'s engine time grows (S922X included). **Rotation costs (3.3's (i), (v) and (vii)):** GPU or rotator time per frame and current drawn, reported to the owner (Q16) |
| **Z7** hook and SDL coverage | The preloaded hook on DraStic and on at least five PortMaster ports, mixing system SDL2, bundled SDL2 and gl4es, aarch64 and armhf. For each bundled SDL2, whether Thimsy's preloaded `libSDL2-2.0.so.0` replaces it (no second SDL in `/proc/<pid>/maps`, no missing symbol) | The hook attaches and the menu shows. Ports whose SDL cannot be replaced are listed (they are not rotated on portrait panels, Q16); ports the hook cannot reach are listed with their reason; ports that run only under Wayland or X11 are recorded for O7 |
| **Z8** the menu over a game that stops flipping, and the pause gate | The Quick Menu and the button map over RetroArch (`PAUSE_TOGGLE` plus the gate), DraStic and PPSSPP (the gate), a loading screen, and a test game that sleeps in user space. On RK3326, the menu on win2 by legacy `drmModeSetPlane` while the game flips at 60 fps | The menu animates; the gated games stay silent and do not deadlock; their first flip after resume succeeds with no `EBUSY`; on RK3326 win2 takes a full-panel ARGB buffer with no `EBUSY` and no game stalls (otherwise RK3326 uses (a) on win1); the heartbeat watchdog disables the plane and lifts the gate when the overlay is killed. Any game that deadlocks under the gate is recorded and flagged, because it then runs unpaused under both overlays (5.1, divergence 2); on path (d), hide puts the game's last frame back before the gate lifts |
| **Z9** summon latency | The time from the chord to the first visible menu frame, including the plane's first enable | Under 50 ms for the button map, under 100 ms for the Quick Menu when warm (7.1) |
| **Z10** S922X | The Quick Menu and the button map by replacement (d) over a paused game, and the menu drawn into the last pass (c) of a test game run with the gate off, on an S922X device, with its panel orientation recorded | The menu is correct; the GPU cost while shown is measured and reported |
| **Z11** audio after a long gate hold on a game that is not RetroArch (the Linux counterpart of Android's `NanoAppSuspendPolicyAudioCheck`; Z8 covers only the silence) | DraStic, PPSSPP and two PortMaster ports (SDL2 on ALSA through `dmix`), each playing sound: hold the Quick Menu open 10 s, 2 min and 10 min, then resume; also the button map 2 min; also a hold with a sleep in it. Record the ALSA state the game's PCM reports while held (`/proc/asound/card*/pcm*p/sub*/status`) and any underrun the game logs | Sound is back within 1 s of the resume at every length; no lasting silence, crackle loop or growing delay (A/V sync within a frame of its value before the hold, by a test clip); the overlay's menu sounds play during the hold. A game that fails is recorded, and the fix is the hook's gate pausing the game's SDL audio device too (`SDL_PauseAudioDevice` from Thimsy's SDL patch, as Android pauses and restarts the app's players around its freeze, 2b25591a), never the cgroup freezer |
| **Z12** a game that wedges the GPU (8.1) | The Linux GPU Lock Test (8.1) in `hog`, `hang` and `stall` mode on the ARC, one H700 device and one RK3326 device, with the Quick Menu summoned during each; the driver's job timeout read from the kernel log | Recorded per family: whether the overlay's menu still comes and how late, the driver's timeout and reset, whether the hook's solo commit waits behind the stuck flip, and whether the game survives the reset. With `thimsy-rescue` built: the CPU menu shows within 1 s of the stall verdict and Close ends the game with `close now` |
| **S2** latency and pacing (kept) | Presentation timestamps plus an input-to-photon rig (an LED driven by a GPIO key press, filmed at 240 fps), the hook against bare `kms`, for RetroArch and PPSSPP | No extra frame; median under 1 ms; no new stutter. Expected to show nothing, because the game flips itself |
| **S5** the launch path (kept, smaller) | cgroup v2 with the freezer and `cgroup.kill`, delegated to `nano`; `RLIMIT_RTPRIO` 2 letting the overlay take `SCHED_FIFO` 2; the time from Nano's exit to the game's first frame | Runs non-root; under 200 ms |
| **S6** input (kept) | Q4 (held buttons released within one frame, 20 launches); the summon chord timing; external pads through padd (OA-69 Q14), each mirror at the summon (`controls.md` check C-10), with SDL HIDAPI on and off; the controls parity matrix against Android (`docs/linux/controls.md`), including 5.1's divergence list | Q4 passes; an external pad's held button is released in the game; every row of the parity matrix matches Android, or is a listed divergence |
| **S7** memory (kept) | RSS of the stage and the parked overlay on a 1 GB ARC-S, with PPSSPP and flycast running; the menu buffers in CMA on H700; with and without swap (OA-69 Q5) | Within 7.4's budgets; no OOM kill; no CMA allocation failure |
| **S8** sleep, pause and HDMI (kept) | Sleep and wake with the menu open and closed; DraStic, PPSSPP and two ports recover their audio after the gate and after a thaw; a docked launch on HDMI with the menu on Cluster0; HDMI unplugged during a docked game | The menu and the game return; the game stays paused while either overlay is open; audio recovers; the overlay shows on the TV; an unplug returns home cleanly |

S0 and S1 (coverage and layer-shell under a compositor) move to O7 with the Stage. S3a, S3c and S4 are replaced by Z6, S3b by Z5, and S9 by Z0.

**Gates.**

- Z0, Z1, Z2 and Z6's hidden part must pass on the ARC before O2 goes past its host tests.
- Z3 must pass on every portrait family.
- If Z5 fails, raw-GL apps on the ARC use copy (i), at the cost Z6 measures.
- Z2 is the gate for the legacy-flip conversion, which has no shipped precedent (2A.4 a). Since both overlays pause the game (OA-71), the conversion is used only for a game running with the gate off. If Z2 fails on a family, that family uses path (d) under the pause and (c) for such a game while the menu is shown; the hidden path stays zero.
- If Z8's win2 test fails on RK3326, it uses path (a) on win1.
- A failed gate never ships a family with the emulator's own menu instead of Nano's.

### 12.1 The test programs (dev images only)

*Written, uncompiled (TOOLS-OVZ, 2026-12-08; `DECISIONS.md` CU-TOOLS-OVZ-1 to -7).* The programs live in `linux/tools/overlay-z/` and `linux/tools/gpu-lock-test/` (MIT, C11, no Nano code) and are packaged by `linux/package/thimsy-devtools`, which only dev images carry (`configs/fragments/features/devtools.fragment`, `# tiers: dev`). Each prints the check it serves and its pass rule first, then what it measured, and a `result:` line where a program can judge (the picture itself is always the operator's).

- `ovz-game`: the KMS test game. Legacy flips (`--legacy`) or atomic commits (`--atomic`), vsync on or off, drawn by the CPU into dumb buffers or by GLES on GBM (`--draw gl`, SDL's shape). It counts flip events, missed vblanks, EBUSY, errors and events it never asked for, and the flip interval's mean, spread and 95th percentile. `--inject-menu MS` does in-process what the hook will do (2A.4 path (a)): every MS milliseconds the menu plane is shown or hidden, and while shown each legacy flip becomes one atomic commit with the menu on the menu plane, the same `user_data` and no `ASYNC`; the menu is redrawn at `--menu-hz` (30, or 20 for Mali-G31) into three buffers, each reused only after the commit that replaced it completed. `--inject-with setplane` puts it up by `drmModeSetPlane` from a second thread instead. `--freeze-after`/`--freeze-for` stop flipping (a game that sleeps in user space); `--modeset-every` sets the mode while the menu is up (the plane taken down around it, as the hook does); `--input` reads a pad or keyboard node on the DRM clock, lists the keys held at the start and, with `--flash`, shows a white frame on each press and times it to that frame's flip event. `--save FILE` keeps the run; `--baseline FILE` compares (Z2's and S2's tolerances are guesses until two bare runs give the noise, CU-TOOLS-OVZ-4). It writes `ovz-game: start` and `ovz-game: first frame` to the kernel log for S5.
- `ovz-plane`: `dump` lists every plane, connector and CRTC (`--json` too); `commit` makes Z1's static commit: a game-like picture on the game plane (linear, or AFBC rendered by Panfrost) and a menu above it (linear by the CPU, AFBC by the GPU, or a dumb buffer on the KMS fd drawn by EGL on the render node), premultiplied, straight or both, at an explicit `zpos`, optionally rotated; TEST_ONLY first, then the commit, then the kernel log is watched for display errors while the picture is held. The menu's white alpha ramp lies over a black strip of the game's picture, above an opaque grey reference ramp: blended the right way, the two rows look the same; premultiplied colour taken as straight looks darker, the other way brighter.
- `ovz-sdl`: an SDL2 test card (`--renderer` through `SDL_Renderer`, `--gl` raw GLES); it prints the window size it was given, which libSDL2 it runs, and its fps.
- `ovz-sample`: BusyBox sh samplers: `engine` (each process's GPU engine time from `/proc/<pid>/fdinfo`, one count per DRM client; the devfreq clock from `cur_freq` and `trans_stat`, and `load` where the kernel has it; the battery's current and power), `mem`, `maps`, `launch`, `audio` and `kmsg` (`display`, `gpu`, `summon` or a pattern).
- `ovz-run PROGRAM ...`: runs a KMS program from an SSH shell with the display free: it pauses `thimsy-session` (SIGSTOP), stops Nano, runs the program and lets the session go on afterwards, also on Ctrl-C (the session then starts the home again; a guess until a device shows it, CU-TOOLS-OVZ-3). It refuses while a game runs. While the session is paused, Power and sleep do nothing.
- `gpu-lock-test`: 8.1's GPU Lock Test.

| Check | Invocation | What the program reports |
|---|---|---|
| Z0 | `ovz-plane dump` (and `--json`), beside `modetest -p` (dev images have libdrm's tests) | every plane's type, possible CRTCs, formats with their modifiers, rotation values, `zpos` (range or immutable), blend modes and alpha; each connector's panel orientation and preferred mode; each CRTC's mode |
| Z1 | `ovz-run ovz-plane commit --alpha both`, with `--menu-buffer linear`, `afbc` or `render-node`, and `--rotate 90` for the Cluster0 variant; the ARC's linear set: `--game-plane <Cluster0> --game-buffer afbc --menu-plane primary` | TEST_ONLY's answer, the commit, display errors in the kernel log during `--hold`, the menu's modifier and blend property; the two ramps are the operator's to compare |
| Z2 | `ovz-run ovz-game --legacy --save /tmp/bare.txt`, then `ovz-run ovz-game --legacy --inject-menu 500 --baseline /tmp/bare.txt`; again with `--vsync off` and with `--modeset-every 5`. With the hook (O2): `ovz-game --legacy` without `--inject-menu`, summoned the hook's way | EBUSY, errors, missed vblanks, foreign events, the interval's spread and 95th percentile, `ASYNC` dropped while shown, fps with vsync off; PASS or FAIL against the baseline |
| Z3 | `ovz-sdl --renderer`, then each emulator, with `ovz-sample engine --comm NAME` | the window size the game was given (landscape on a portrait panel), fps, GPU engine time |
| Z4 | `ovz-sample maps --comm drastic`, and DraStic under `LD_DEBUG=bindings` | the SDL and GL libraries DraStic maps |
| Z5 | `ovz-sdl --gl` (on Thimsy's SDL with the AFBC `gbm_surface`), with `ovz-sample kmsg display` | fps; underflow and `POST_BUF_EMPTY` records with their times |
| Z6 | `ovz-sample engine --comm NAME --secs 600`, three runs: bare, menu hidden, menu shown | each process's GPU engine busy %, the GPU clock (and load where there is one), current and power, and their means |
| Z7 | `ovz-sample maps --comm NAME` for each port | one SDL or FAIL, and whether the hook is attached |
| Z8 | `ovz-run ovz-game --legacy --freeze-after 10 --freeze-for 20 --inject-menu 500`; on RK3326 with `--inject-with setplane --menu-plane <win2>` | the first flip after the freeze (accepted or EBUSY), the menu commits made alone during the freeze, the set-plane thread's EBUSY and errors, the game's missed vblanks. During the freeze the atomic stand-in does what the hook's thread will: after 2 silent frame periods it commits the menu plane alone (blocking, no event) at `--menu-hz`, showing, redrawing and hiding it, so the menu animates and the first flip after the freeze follows solo commits |
| Z9 | `ovz-game` as the game, with `ovz-sample kmsg summon` | the times between the summon and presented markers (the hook's and padd's markers come with O2 and O3) |
| Z10 | `ovz-run ovz-game --draw gl` on the S922X device, with `ovz-sample engine --comm ovz-game` | the game's and the overlay's GPU time while shown |
| Z11 | `ovz-sample audio --secs SECS` across each hold and resume | each playback stream's state, delay and xruns |
| Z12 | `ovz-run gpu-lock-test --mode hog` (then `hang`, `stall`, `probe`), with `ovz-sample kmsg gpu` | the GPU Lock Test's status every second and the probe's verdict; the driver's job timeouts and resets with their times |
| S2 | `ovz-run ovz-game --input /dev/input/eventN --flash --save /tmp/bare.txt`, then with the hook `--baseline /tmp/bare.txt`, beside the LED rig | the key-to-flip median per run, missed vblanks, spread; PASS or FAIL |
| S5 | `ovz-sample launch --pid <the overlay's pid>` after a launch | cgroup v2, `cgroup.freeze` and `cgroup.kill`, the realtime limit and policy, Nano's exit to the game's first frame from the kernel log markers |
| S6 | `ovz-run ovz-game --input /dev/input/eventN` at each of 20 launches | the keys held at the start (Q4: none), each key event's time |
| S7 | `ovz-sample mem --comm thimsy-stage,nano` | RSS and swap per process against 7.4's budgets, CMA free, OOM kills |
| S8 | `ovz-sample audio` across a sleep, and `ovz-plane dump` docked and undocked | each stream's state and xruns after the wake; the HDMI connector's state and mode |

## 13. Decisions this needs recorded

This document does not edit `DECISIONS.md`. These entries are for the owner or the orchestrator to record there (OA-69 has already recorded the owner's answers to section 14, and items 8 and 9 below):

1. **D4 amended (revised for Q12).** The home stays bare KMS. Games keep D4's hand-off in `kms` mode, as DRM master. Nano's Quick Menu and button map reach the screen through the plane hook inside the game (2A), never through a compositor in v1. `thimsy-stage` is a supervisor. Option D, the per-game compositor, is O7's fallback for apps that run only under Wayland or X11. Option C (leases) is the alternative if the owner chooses it (Q15). D10 is already replaced by A75.
2. **G9-17 revised.** `main_linux` accepts `--overlay` when the stage starts it with `THIMSY_STAGE_SOCK` and `THIMSY_OVERLAY_SOCK`.
3. **G3a-13 revised.** padd acts on the hotkey: chords, summon, router, emergency. Intercept becomes a lease held by tap connections; the store key becomes a mirror, and a stale key is ignored at start-up.
4. **Plan 5.3's `display: kms | kiosk`** becomes `display: kms | wayland`, default `kms`; `wayland` is O7's Stage. Q29's Weston kiosk spike is superseded by O7.
5. **I12.** `thimsy-stage` is C++17 in v1 (no exception). `libthimsy-plane` is written in C11, because it is loaded into arbitrary games. O7's Stage is C11, for wlroots' headers.
6. **I43.** No Wayland builds in v1. SDL2 and SDL3 KMSDRM, and RetroArch's `drm_ctx`, each carry the hook and the rotation contract's patch.
7. **The rotation contract applies to every game:** rotation in the game's last pass; for raw-GL windows, Thimsy's SDL uses a rotating plane where one is free and proven (VOP2 Cluster with AFBC, DPU pipes that pass `TEST_ONLY`, ROCKNIX's SDE rotator on Snapdragon), otherwise its rotated blit; the plane hook never rotates; a bundled SDL2 is replaced by Thimsy's where it can be; the `panel orientation` property is advisory. Plan 5.3 item 3 is no longer limited to `display: kms` games.
8. **The session's quit combo** goes, as OA-69 Q3 answered. *Gone (STAGE-2, W40-D1).*
9. **OA-45 amended (the start path),** as OA-69 Q13 recorded. Every launch goes through `thimsy-session`: home Nano sends a `launch` request and exits; the session starts the stage as `nano` without `uinput`, and forks the game at the stage's request, adding `uinput` only for a definition of kind `port`. The stage and `nano --overlay` never hold `uinput`. B.7 changes with it: `leaveQueued()` no longer forks.
10. **The game's run state.** The stage is its only owner. Reason `menu` (the Quick Menu, OA-69 Q4, and the button map, OA-71) is the hook's gate plus RetroArch's `PAUSE_TOGGLE`, never the cgroup freezer. Reason `sleep` is the freezer. The session's sleep sequence asks the stage instead of sending `SIGSTOP` and `SIGCONT` itself (`linux/docs/session.md`:192-197).
11. **One cgroup per launch.** The session creates it under `/sys/fs/cgroup/thimsy/`, delegates the game's part to `nano`, and `cgroup.kill` ends a launch. The kernel fragments need cgroup v2 with the freezer.
12. **Real-time priority for the overlay.** `RLIMIT_RTPRIO` 2 for the stage and the overlay, 0 for games, set by the session; it amends OA-27's "no capabilities" only by a resource limit, not a capability.
13. **Q12 answered** by this revision (section 3.3), with Q15 and Q16 open.
14. **Global shaders through the hook (OA-70):** the hook shows a shaded copy of the game's frame while a global shader is on, never rotating it; padd acts on hotkey + Select even while the menu is shown; the menu stays unshaded (2A.7). The decisions are listed in `global-shaders.md` 16.

## 14. Questions for the owner, with recommendations

**Answered by OA-69 (2026-11-30):** Q1, Save and Load rows later, the hotkeys stay. Q2, Applications over a game, as on Android. Q3, as recommended. Q4, changed: the game pauses under the Quick Menu, on both platforms (OA-71 then extends the pause to the button map). Q5, an experiment: a 1 GB swap file against compressed swap. Q6, as recommended (now: the games the hook cannot reach, 4.5). Q7, superseded by Q14: external pads go through padd. Q8, Q10 and Q11, as recommended. Q9, no per-game switch. Q12, reopened, and answered below. The original questions are kept for the record.

1. **Q1. Save State and Load State rows in the Quick Menu over a game?** Android has none: save and load are hotkeys only.
   - *Recommended: yes, in v1, shown only when the running emulator's profile has the actions.* **Answered (OA-69): later.**
2. **Q2. What does hotkey + Start do over a game?** On Android it opens Applications, which Linux does not have.
   - *Recommended: in v1 it opens the Quick Menu. Later (O6) it opens the game list over the running game, for switching games.* **Answered (OA-69): Linux gets an Apps menu, and hotkey + Start opens Applications over a game.**
3. **Q3. Quit by a 3 s hotkey hold, not MODE + Start?**
   - *Recommended: yes, as on Android.* **Answered (OA-69): as recommended.**
4. **Q4. Pause the game under the Quick Menu?** On Android it is not paused.
   - *Recommended: not paused, as on Android.* **Answered (OA-69): paused by default while the Quick Menu is open, on Android and Linux; the button map does not pause.** **Revised by OA-71: the button map pauses the game too, on both platforms.** On Linux the pause under either overlay is the hook's gate (2A.5); an SDL game that deadlocks under the gate runs unpaused instead, a listed divergence (5.1). On Android it is each game's lifecycle, or RetroArch's command port (2A.8, OA-72).
5. **Q5. zram on 1 GB devices (S-14)?**
   - **Answered (OA-69): an experiment in S7, a 1 GB swap file against compressed swap in memory.**
6. **Q6. Games the overlay cannot reach** run without it in v1, with the emulator's own menu and the hotkey actions.
   - **Answered (OA-69): as recommended.** With this revision those are the games the hook cannot reach (4.5); Wayland-only and X11-only apps wait for O7.
7. **Q7. External pads bypass padd in v1.**
   - **Superseded by OA-69 Q14:** controls must be identical on Android and Linux, so external pads go through padd (5.1; `docs/linux/controls.md`). Its section 11 says what is built (written, not compiled) and its section 8 lists the device checks.
8. **Q8. Up to about 0.4 s more per launch?**
   - **Answered (OA-69): accept.** Without a compositor the expected cost is under 0.2 s (S5).
9. **Q9. A per-game "Overlay off" switch?**
   - **Answered (OA-69): no switch for now.**
10. **Q10. The overlay on the TV when docked (v1 HDMI Docked mode)?**
    - **Answered (OA-69): yes.** On the ARC the menu uses Cluster0 on VP0 (4.3).
11. **Q11. The two-finger tap over a game (Q-18)?**
    - **Answered (OA-69): later.**
12. **Q12. A family that misses the latency or battery gate.**
    - **Reopened by OA-69:** "extra GPU work on every game frame (for example rotating the ARC-D's portrait panel) is too inefficient."
    - **Answered by this revision.** With the plane hook (2A) and the rotation contract (3.3), the game's frames reach the screen with no extra GPU pass, commit or wake-up on every family while the menu is hidden. While it is shown, the display controller blends the menu (S922X, refused planes and families where Z2 fails excepted, and only while shown). The per-frame costs left on portrait panels are rotation costs, not the overlay's: 3.3's (i) (the blit in Thimsy's SDL for raw-GL apps where no rotating plane is free), (v) (flycast standalone, if `rend.Rotate90` adds a pass) and (vii) (the SDE rotator's hardware copy on Snapdragon). They are question Q16. No family is held back.

New questions from this revision:

15. **Q15 (new). The game is DRM master again.** A game stuck in the kernel (a GPU hang) keeps the panel until it dies, and the recovery is OA-17's forced reboot. This is D4's behaviour today. Keeping the game off master needs DRM leases, which cost the same library patches plus cross-process commit contention (3.1).
    - *Recommended: accept for v1, and keep leases as an O7 option.*
16. **Q16 (new). The rotation costs left on portrait panels.** None is the overlay's; each is the price of a game that cannot rotate in a pass of its own (3.3):
    - **(i)** A raw-GL app with no rotation option of its own, on a portrait panel with no free rotating plane (RK3326 portrait, the RG28XX, the Odroid Go Ultra, Snapdragon portrait panels without the SDE rotator, and the ARC if Z5 fails), gets one rotated blit per frame inside Thimsy's SDL. The estimate is 0.2 to 0.5 ms of GPU and 2.4 MB of memory traffic per frame on a G31 at 480x640, and about 16.6 MB per frame (about 1 GB/s at 60 fps) on a 1080x1920 Snapdragon panel *(guesses; Z6 measures them)*. The apps: gl4es ports, DraStic if it draws raw GL, flycast standalone if its UI does not rotate.
    - **(v)** flycast standalone's `rend.Rotate90`, if it adds an offscreen pass, on every portrait family.
    - **(vii)** On the Retroid Pocket 5 and Mini, ROCKNIX's SDE rotator takes (i) off the GPU, but it is still a hardware copy of every frame.
    - **Ports whose bundled SDL cannot be replaced** are not rotated at all in v1, rather than given a copy inside the hook.
    - The alternatives are not offering those apps on portrait devices, or a kernel rotator (an RGA where the SoC has one), which is still a copy.
    - *Recommended: accept (i), (v) and (vii) for those apps only, show the measured cost, and flag each affected title in Game Settings; do not offer ports whose SDL cannot be replaced on portrait devices until a later revision rotates them.*

17. **Q17 (new, OA-72). Two parity questions about the pause (2A.8).**
    - *Update, W35-1 (autonomous, for owner audit):* Android's menu pause is nano-144's freeze (`appctl`) since the reconcile, which keeps a pause the player made in RetroArch (nothing takes its focus). Only the PSP clock's Freeze App Under Clock still pauses through the lifecycle and loses it. The first part below now concerns that case alone. The second part is answered by the shared raise rule taken from nano-144, which the owner ships: both builds pause under Applications and the power-hold menu (W35-2).
    - **RetroArch's command port on Android.** With `network_cmd_enable` off (HOTKEYS.md: it listens on every interface), Android pauses RetroArch through its lifecycle, and a pause the player made with RetroArch's own key is lost when the overlay closes; Linux keeps it (`GET_STATUS`). Turning the port on behind an `iptables` rule that limits UDP 55355 to `lo` lets Android's `retroarch_cmd` driver keep it too, and gives RetroArch its audio-clean pause without a focus change. *Recommended: turn it on behind the loopback rule at the next build window, after a device check that nothing off the device reaches it; until then record the loss in FEATURE-GAPS as a platform exception.*
    - **Applications over a game (summon 2).** The written hold pauses the game for every raise over it, Applications included, since the menu covers the game the same way; O5's check names summons 1 and 3 only. *Recommended: pause under Applications too, on both builds.*

(Q13 and Q14 are OA-69's numbers for the launch path and controls parity; they are not repeated here.)

## 15. Sources

- `nano/NanoMenuOverlay.cpp` (17-34, 110-200, 419-702 including 510-525 `pspclock_summon`, 543-555 `SCHED_FIFO`, 653-673 the Quick Menu snap, 713-881, 883-1052, 1054-1147, 1253-1312, 1654-1781)
- `nano/NanoMenu.cpp` (1108-1181, 4103-4140)
- `nano/NanoMenuRender.cpp` (6711-6757, 7603-7615)
- `nano/NanoMenuPS3Menu.cpp` (1877-2113, 7203-7245)
- `nano/NanoMenuButtonMap.cpp` (17-20, 259-300, 393-462)
- `nano/NanoButtonMapReaders.cpp` (1912-1933)
- `nano/NanoOverlayRaise.h` (24-28)
- The pause (2A.8, W28-android-pause): `nano/NanoOverlayPause.h`, `nano/NanoPlatform.h` (`GamePause`), `nano/platform/firmware/GamePause.cpp`, `nano/platform/linux/GamePause.cpp`; GammaOSNextDistribution-14 `packages/apps/ShaderControl` at the base commit (`NanoPauseActivity.java`: the `finish` extra, the 60 s watchdog; its manifest entry: translucent, `singleInstance`, its own task affinity); RetroArch 1.22.2 `input/drivers/android_input.c` (`APP_CMD_LOST_FOCUS` and `APP_CMD_GAINED_FOCUS`), `runloop.c` (`pause_nonactive`) and `command.h` (`PAUSE_TOGGLE`, `GET_STATUS`)
- `patches/thimsy/0001-thimsy.patch` (181095-181924 PhoneWindowManager; 182424-182717 `ThimsyHotkeyController`; 186418-186539 InputDispatcher `drop_input`)
- `nano/platform/linux/` (`main_linux.cpp` 108-139; `Launcher.cpp` 116-133, 233-260, 332-372, 398-416; `ControlKeys.cpp` 71-72; `InputPolicy.cpp` 110-180; `display/DrmBuffersGbm.cpp` 20-25)
- `linux/src/thimsy-padd/src/main.cpp` (226: a stored intercept re-applied at start-up), `src/io/Control.h` (1-11, 28, 55-61), `src/io/Control.cpp` (30, 57: intercept read from the store; no clear on disconnect) and `src/core/Merger.h` (10-15, 85)
- `linux/docs/session.md` (89, 103-110, 184-188, 192-197 sleep)
- `linux/package/retroarch/retroarch.mk` (37-61)
- `linux/configs/fragments/apps-v1.fragment` (23-29)
- `docs/linux/DECISIONS.md` (D4 33-38, D10 70-76, Q4 270, G3a-13 528, G9-17 783, REV4-1 988, G7-input 1015, OA-17 1117, OA-27/28 1141-1142, OA-30 1145, OA-45 1290, OA-66 1414, OA-67 1419-1426, OA-68 1428, OA-69 1430-1438, OA-71 1445)
- Linux 7.4-rc5 mainline:
  - `drivers/gpu/drm/rockchip/rockchip_drm_vop2.c` (2486-2500 mirror windows on the 3566; 2549-2587 primaries per video port; 2596-2615 overlay `possible_crtcs`; Cluster rotation and AFBC rules 1075-1172, 1436-1437) and `rockchip_vop2_reg.c` (the rk3568 window table, 597-670; `rk3576_vop_win_data` and `rk3588_vop_win_data`, whose Clusters are the primaries; `vop2_setup_alpha`). In `rockchip_drm_vop2.c` also 1160-1166 (AFBC with 90 or 270 needs a 64-pixel-aligned pitch) and 1169-1172 (no background colour with plane alpha)
  - `rockchip_vop_reg.c` (px30 windows 357-364) and `rockchip_drm_vop.c` (1049-1060 the fixed premultiplied blend; 1089-1093 `vop_plane_atomic_async_check`)
  - `drivers/gpu/drm/drm_ioctl.c` (342 the `X` rule; 348-353 the atomic cap; 708 `CREATE_DUMB`) and `drm_atomic_helper.c` (2168-2174, 3441-3442)
  - `drivers/gpu/drm/sun4i/sun8i_mixer.c` and `.h` (`sun50i_h616_mixer0_cfg`, `SUN8I_MIXER_BLEND_MODE_DEF`), `sun8i_ui_layer.c`, `sun8i_vi_layer.c`; and `drivers/media/platform/sunxi/sun8i-rotate/sun8i_rotate.c` (matches only the A83T)
  - `drivers/gpu/drm/meson/meson_plane.c` (95-98, 566) and `meson_overlay.c` (184-187, 811-814, 859)
  - `drivers/gpu/drm/msm/disp/dpu1/` (the catalog; `DPU_SSPP_INLINE_ROTATION` only in SC7280's VIG mask)
  - `drivers/gpu/drm/panel/panel-sitronix-st7701.c` (the ARC panel; `elida,kd50t048a`)
  - device trees: `rk3566-anbernic-rg-arc.dtsi` (8 the rgxx3 include; 111-118 the panel, `rotation = <90>`), `rk3566-anbernic-rgxx3.dtsi` (229-238, 714-718 HDMI on VP0), `px30.dtsi`, `rk3326-odroid-go.dtsi`, `sun50i-h616.dtsi`, `meson-g12b-odroid-go-ultra.dts`
- ROCKNIX: `projects/ROCKNIX/devices/SM8250/patches/linux/0201-drm-msm-dpu-sde-rotator-helper.patch` and `0202-drm-msm-dpu-whole-output-plane-rotation.patch`, `devices/SM8250/linux/dts/qcom/sm8250-sde-rotator.dtsi`, and `devices/SM6115/patches/linux/0200` to `0202` (the SDE rotator)
- Batocera: the H700 panels as `panel-mipi-dpi-spi` `.panel` firmware (`anbernic,rg28xx-panel.panel` and the others)
- wlroots 0.20.2: `backend/drm/atomic.c` (no plane `rotation` written), `types/scene/wlr_scene.c` (direct scanout only for a one-entry render list; no output-layer use)
- RetroArch: `gfx/drivers/gl2.c` (725 `mvp_no_rot` as the default MVP; 4213-4221 `gl2_set_rotation`), `gfx/drivers_context/drm_ctx.c` (618-634 the page flip and `ASYNC`), `runloop.c` (7307-7324 the paused loop's `video_driver_cached_frame`)
- SDL2 `src/video/kmsdrm/kmsdrmopengles.c` (177 `ASYNC`) and SDL3 `SDL_kmsdrmvideo.c` (legacy flips after the first mode set)
- PPSSPP `Core/Config.cpp` (813-814) and `GPU/Common/PresentationCommon.cpp` (846-855); ScummVM `backends/graphics/windowed.h` (131-170); flycast `core/cfg/option.cpp` (87)
- muOS's stage hook, `stage_render_kms.c` (plane injection on H700 only for games that commit atomically; 2074 and 2586 the universal-planes cap; 2919, 3045 and 3207-3218 the demotion of legacy-flipping games to drawing into their framebuffer, `PATH_FBO0`), Knulli's rotated RetroArch on the RG28XX, MangoHud's `dlsym` interposition, gamescope's plane handling, Kodi's Direct-To-Plane and LibreELEC's VOP2 `zpos` reports, Android's Vulkan pre-rotation guidance
- `linux_handheld_plan.md` 5.3 and 5.4
- `docs/linux/FEATURE-GAPS.md` (A75, A78; rows Q-1 to Q-21, C-1)
- `HOTKEYS.md`
