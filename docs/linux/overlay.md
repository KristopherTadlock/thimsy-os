# The Quick Menu and the button map over a running game on Linux

Date: 2026-11-30, revised the same day after a review (eleven findings: the fallback cache, ports and `uinput`, the per-family fallback, padd's intercept, the hotkey while the menu is shown, keys sent while the menu has focus, the game's run state, the plane table, cleanup and priority, missing Android rows, and recovery gaps). Status: **design only.** Nothing in it has been built or run; builds are paused (OA-36). This is the design that OA-68 names. Claims not checked against code or a source are marked *(guess)*. Line numbers are for the `linux` branch at `c083bbf`.

**The requirement.** The owner, 2026-11-30: "Work on the overlay. This is a core feature. Quick menu and button overlay have to work on linux when a game is running." This builds on:

- OA-66 A75: Linux v1 has the Nano Quick Menu over a game.
- OA-67: the light package. That is the RetroArch cores, DraStic (a closed standalone binary), PPSSPP standalone, flycast, ScummVM and PortMaster ports.
- OA-68: the Quick Menu and the button map must work over every game Linux runs, standalones and DraStic included. OA-68 reopens D4 and `linux_handheld_plan.md` 5.3 where they cannot deliver that.

**How the design was chosen.** Two complete designs were written from the same facts. Three judges scored them, each through a different lens:

| Judge's lens | Thimsy Stage (per-game compositor) | Lessor Nano (DRM leases) |
|---|---|---|
| Coverage and robustness | **8** | 5.5 |
| Performance, latency and battery on G31 devices | 4.5 | **8** |
| Android parity, reuse, risk and effort | **7.5** | 5.5 |

Two of the three judges chose the Stage. This document takes the Stage as its base. It grafts in the Lessor's summon path, its plane table and its cost controls. It also answers the performance judge's objections: the hidden overlay must cost no composite on any panel (direct scanout, with pre-rotated buffers on portrait panels, section 3.3), and Phase 0 has explicit gates. A family that misses a gate still gets Nano's menu; it never falls back to the emulator's own menu because of a gate (section 3.3).

---

## 1. The design in one page

```
 boot ──> thimsy-session (root) ──> Nano (home, bare KMS/GBM, DRM master)       unchanged: D4, REV4-1
              │      ^ launch request, then Nano exits
              │
              ├── per launch: cgroup thimsy/launch-<n>/{stage,game}
              ├──> thimsy-stage  (user nano; DRM master while the game runs)
              │       ├── wlroots compositor: one output, scene graph, direct scanout
              │       ├── child: nano --overlay (parked), a wlr-layer-shell client, OVERLAY layer
              │       └── /run/thimsy/stage.sock  (close, pause, key, RetroArch commands, heartbeat)
              └──> the game  (user nano; + uinput for ports only, OA-45), forked at the stage's request
                      a Wayland client of the stage: RetroArch (wayland ctx) · SDL2 apps (DraStic, PPSSPP, ScummVM, ports)

 thimsy-padd ── Thimsy Gamepad (uinput) ──> game (evdev)
      │  hotkey chord layer (ported from PhoneWindowManager)
      ├── summon record on the tap (type 0xF5, code 1/2/3) ──> nano --overlay  (wake < 1 ms)
      ├── intercept on at the summon, held as a lease by the tap connection: held buttons released, game's pad silent
      └── hotkey actions ──> stage.sock (RetroArch commands, keys) or keys on "Thimsy Keys"
```

- **Home screen: unchanged.** Nano runs on bare KMS/GBM as DRM master with no compositor, so D4 and the 3 s boot target stay. Nano exits on every launch (REV4-1).
- **A launch goes through the session.** Nano writes a launch request and exits. The session, which is root, starts the stage once Nano has gone, and later forks the game at the stage's request, with the `uinput` group only for ports (OA-45). Every launch gets its own cgroup (section 4.4).
- **Game: under `thimsy-stage`.** This is a small compositor that Thimsy owns, built on wlroots (plan 5.3 option D, scoped to games only).
  - The stage is the DRM master while the game runs.
  - It shows the game as its one fullscreen toplevel. Its buffer goes straight to the primary plane (direct scanout). On portrait panels the game renders pre-rotated buffers, or (RK3566) the rotated buffer goes to a plane that can rotate, so the hidden overlay costs no composite (section 3.3).
  - It starts `nano --overlay` as a second process, as Android does. That process draws the Quick Menu and the button map on a `wlr-layer-shell` surface in the OVERLAY layer.
- **The Android pieces map one to one:**

  | Android | Linux |
  |---|---|
  | SurfaceFlinger layer `0x7FFFFFF0` | layer-shell surface (map is show, unmap is hide) |
  | InputDispatcher `drop_input` | padd intercept, plus the stage moving keyboard and touch focus to the overlay |
  | PhoneWindowManager's chord detector | padd's hotkey layer |
  | `ThimsyHotkeyController` | padd's hotkey router |
  | `dumpsys`, `am force-stop`, `am start` | the stage's control socket and the session |
  | crash-respawn rc rule | the stage respawns the overlay |
  | the overlay's `SCHED_FIFO` 2 with `CAP_SYS_NICE` (`NanoMenuOverlay.cpp`:543-555) | `SCHED_FIFO` 2 through `RLIMIT_RTPRIO`, which the session grants the stage and the stage passes to the overlay only |

- **Fallback: `display: kms`.** A game that cannot run as a Wayland client is detected and relaunched in pass-through mode. Examples are an X11-only port, a static binary that opens `/dev/dri` itself and a port with a bundled SDL that lacks Wayland. In that mode the game is DRM master as today, with no overlay. The hotkey tap then opens the emulator's own menu (D4 option A), and the hold-quit and the hotkey actions still work. The fallback is cached only after the `kms` retry has worked and only with a Wayland-specific signature, per game for ports and per game and definition for the rest (section 4.5).

## 2. Why this design

1. **It reaches every game the owner named, with no change inside the game.**
   - Any Wayland client gets the overlay. That includes the closed DraStic binary, PPSSPP, ScummVM, RetroArch and SDL ports.
   - ROCKNIX already runs this light package under Sway on RK3326, RK3566 and H700 *(as the judges cite; Phase 0 check S0 confirms it for Thimsy's builds)*.
   - The lease design needed every game to adopt a lease fd. That meant two library patches and an `LD_PRELOAD` shim, and it could not reach static binaries, bundled SDLs or raw syscalls. Its own write-up admitted that "every game" held only where the lease was taken.
2. **Only one process ever commits to KMS.** So there are no page-flip races, no `EBUSY` dropped frames and no SDL atomic-path freezes. Nano's commits and the game's never contend, because Nano never commits.
3. **Android's process model is kept.** A second Nano process sits over the game, with the same properties, the same `overlayPoll`, `overlayShow` and `overlayHide`, the same `mapOnly` fast path and the same scrim.
   - A crashed overlay is restarted while the game plays on, as Android's rc does.
   - The home stays a bare KMS client, and REV4-1 is not reversed. A resident home Nano is exactly what REV4-1 removed to fix the watchdog and freed-NanoMenu bugs.
4. **Closing is graceful for every SDL program.** An `xdg_toplevel.close` becomes `SDL_QUIT`. RetroArch gets `QUIT` on a pipe. Pausing freezes the game's cgroup, which is safe because the stage keeps scanning out the last buffer.
5. **Under the stage the game is never DRM master.** A hung or unkillable game cannot keep the panel: the session can always bring the home back (section 8).
6. **Rotation moves out of the KMS paths.** On portrait panels a Wayland game either renders pre-rotated buffers (`wl_surface.set_buffer_transform`) or, on RK3566, has its buffer scanned out through a plane that rotates. The SDL3 KMSDRM and RetroArch `drm_ctx.c` rotation patches (plan 5.3's rotation contract, item 3) are then needed only for `display: kms` games. A GPU composite with rotation is the last resort, not the plan (section 3.3).

**What it costs, and how this design bounds it.** These are the performance judge's points.

| Cost | Bound |
|---|---|
| One extra process hop per game frame | The stage presents on the client's commit, not on its next frame event (section 7.2). Gate: no extra frame of latency (check S2) |
| A CPU wake-up per frame | Measured as battery against the bare hand-off (check S4). Gate: within 2 % |
| A GPU composite whenever direct scanout misses | Not accepted as normal. In `kms` mode RetroArch and SDL rotate inside their own final pass at no extra cost, while a stage composite adds a full-screen import, a draw, a buffer and a fence wait before the flip. So portrait panels need pre-rotated client buffers or a rotating plane (checks S3a and S3b, Phase 0). Every miss is logged with its reason. A family where neither works is in section 3.3 |
| A GPU composite while the menu is open | Present on change, capped at 30 Hz (20 Hz on Mali-G31). Optional pause |
| Memory on 1 GB devices | Budgets in section 7.4 |

## 3. What was rejected, and why

### 3.1 The alternatives

| Option | Verdict | Why |
|---|---|---|
| (A) Hand-off plus each emulator's own menu (D4's v1) | **Rejected as the v1 menu.** Kept only as the `display: kms` fallback's behaviour for games that cannot run under Wayland | It is not Nano's Quick Menu or button map. A75 and OA-68 require Nano's |
| (B) An in-process libretro host (`nano --run`) | **Rejected for v1** | It covers libretro cores only, not DraStic, PPSSPP, ScummVM or ports. `LibretroRunner` has no `SET_HW_RENDER`, so GL cores (flycast, mupen64plus_next) would need a real host. On the ARC it needs AFBC on Cluster0, which the GBM back end cannot allocate today |
| (C) Lessor Nano: DRM leases plus Nano's own plane (judged 5.5, 8, 5.5) | **Not v1.** Its lease is kept as the last remedy for a family that misses a gate, in a form that still shows Nano's menu (3.3) | Coverage depends on every game adopting the lease: patched SDL2 and RetroArch, an `LD_PRELOAD` shim, nothing for static or bundled-SDL binaries. Nano's commits race the game's flips on the shared CRTC. The ARC's only spare plane (Cluster0) is AFBC-only and unproven with Panfrost and GBM. It reverses REV4-1 for a resident Nano. No handheld project ships it |
| Sway or cage as shipped | **Rejected.** Sway serves only as the Phase 0 spike vehicle | cage has no layer-shell. Sway composites on the GPU whenever two surfaces show, has no way to privilege one client, and pulls in foot, bemenu and Xwayland |
| Weston kiosk-shell (plan 5.3's `display: kiosk`, Q29) | **Superseded by the stage** | No `wlr-layer-shell`, so there is no way to stack Nano over the game. The stage covers kiosk's uses (Dolphin, Qt, Vulkan-only paths) as well |
| gamescope (E) | **Rejected on Mali** | Needs Vulkan, which PanVK refuses on Bifrost. Re-evaluated for Qualcomm and Turnip in wave 3, as before |
| A compositor before the home screen | **Rejected** | It costs boot time (D4, decision 5). The stage starts only at a launch |
| A resident home Nano that composites the game (snapshot or GETFB2) | **Rejected** | The game has to be paused, it reverses REV4-1, and it relies on guesses about GEM handle access |

### 3.2 What was taken from the Lessor design

- **Summon delivery.** padd's tap carries a summon record, and padd turns intercept on itself at the summon, so there is no window in which the game sees the next press.
- **External pads.** *(Revised by OA-69 Q14.)* Every external pad goes through padd on its own uinput device, its mirror, grabbed all the time, so the chords, ABXY Swap and intercept apply to it as to the built-in pad (`controls.md` section 4).
- The fallback is detected and cached, not hand-flagged (section 4.5 says when, and for what).
- Present on change; Quick Menu assets kept warm; the map raise that skips the XMB.
- The per-SoC plane table and the plane-picker rules. The rotated-scanout spike now runs in Phase 0 (checks S3a and S3b); the menu-plane spikes S1a to S1c stay with the later plane offload (Phase O7).
- The `nanoplat::OverlayLayer` seam. The SurfaceFlinger implementation wraps today's calls; the Linux one is the layer surface; a `KmsPlaneLayer` can come later.
- A memory budget for 1 GB devices, with zram (S-14) as an owner question.
- One C++ port of `ThimsyHotkeyController`'s drivers, with fake-clock tests.

### 3.3 When a family misses a gate

The Stage is the default everywhere, and every family keeps Nano's Quick Menu and button map over every game that runs under Wayland. **A family never defaults to `kms` with the emulator's own menu because of a gate**: that would ship a family without what OA-68 requires.

The likely cause of a missed gate is a composite on every game frame, and portrait panels are where that happens. The panels known so far:

- the ARC-D (RK3566, portrait 480x640);
- portrait H700 devices such as the RG28XX: the sun8i DE33 UI and VI layers have no rotation property (mainline `sun8i_ui_layer.c` creates only alpha and zpos);
- portrait RK3326 devices of the OGA and RGB10 class: VOP1 on px30 has no 90-degree rotation.

So the remedies are tried in this order, all in Phase 0 or O6, and each keeps Nano's menu:

1. **No composite while hidden.**
   - **Pre-rotation by the client.** The game renders its picture already rotated to the panel and says so with `wl_surface.set_buffer_transform`. wlroots' scene then scans the buffer out directly, because the buffer's transform matches the output's *(guess: `wlr_scene`'s direct-scanout check compares the two; S3a confirms)*. RetroArch needs a small patch to its Wayland context so that `video_rotation` rotates in its final pass and sets the transform. SDL2's Wayland back end needs one too *(guess: SDL2 has no hint for it)*. This works on every family, including H700 and RK3326 portrait panels. Check S3a.
   - **A rotating plane (RK3566 only).** Cluster0 accepts `ROTATE_90` and `ROTATE_270` with AFBC modifiers (mainline v6.12 `rockchip_vop2_reg.c`, `format_modifiers_afbc`). Panfrost on the G52 can render AFBC if the dmabuf feedback offers a Cluster0 scanout tranche with those modifiers. The game's buffer then goes to Cluster0 rotated, with no client patch. Check S3b.
2. **The remaining cost is the process hop itself** (present on commit still misses S2, or the wake-up misses S4). The stage then leases the CRTC, the connector and the primary plane to the game while the menu is hidden. That works only for games that adopt a lease (the Lessor's patched SDL2 and RetroArch). At a summon the stage freezes the game (reason `menu`, section 6), revokes the lease and shows the menu over a dark backdrop *(guess: the revoked lessee's framebuffer cannot be kept on screen by the stage)*. At close it grants the lease again and thaws the game. At a scrim of 0.90 the picture under the menu is barely visible anyway. Games that do not adopt the lease stay on the normal stage path in that family, at the measured cost. This is Phase O7's experiment, run only for a family that needs it.
3. **What is left is an owner decision** (question Q12): ship the family with the measured cost, which is still Nano's menu over every game, or hold the family back.

The overlay seam is built so that a `KmsPlaneLayer` can be added without touching the menu code.

---

## 4. Processes and objects

### 4.1 Who runs what

| Process | User and groups | Lifetime | Owns |
|---|---|---|---|
| `thimsy-session` | root | boot | supervises Nano and the stage; **starts every launch: the stage, the launch cgroup and the game (new)**; power, volume, lid; sleep; `quit-game` |
| `thimsy-padd` | root | boot | source nodes (grabbed), Thimsy Gamepad and Thimsy Keys (uinput), the tap socket, **the hotkey layer and router, intercept as a lease (new)** |
| Nano (home) | `nano` (OA-27) | home screen only | DRM master on the home; writes the launch request and exits (REV4-1) |
| **`thimsy-stage`** (new) | `nano`, never `uinput`; `RLIMIT_RTPRIO` 2 | one per launch | DRM master and the output while a game runs; the overlay's parent; the game's supervisor through a pidfd and its cgroup; the game's run state; `/run/thimsy/stage.sock` |
| the game | `nano`; plus `uinput` only when the definition is a port (OA-45); `RLIMIT_RTPRIO` 0 | its own session and process group, in `launch-<n>/game` | its Wayland surface; reads Thimsy Gamepad through evdev |
| **`nano --overlay`** (revived on Linux) | `nano`, never `uinput`; `RLIMIT_RTPRIO` 2 | started by the stage, respawned on a crash | the layer surface; a tap client |

**Why the session forks the game.** OA-45 lets only port processes have `/dev/uinput`, because gptokeyb opens it. A process running as `nano` cannot add a supplementary group, and it cannot drop one either (`setgroups` needs `CAP_SETGID` both ways). So the group cannot come from the stage: the stage would have to hold it, and then the overlay it starts would inherit it. Passing an already-opened uinput fd does not help either: gptokeyb opens `/dev/uinput` by path, and re-opening a passed fd through `/proc/self/fd` checks permissions again. So the session, which is root, forks the game with exactly the groups its definition allows. The stage asks for the fork and supervises the result. Neither the stage nor the overlay ever holds `uinput`.

### 4.2 Keys, sockets and files

| Name | Writer | Reader | Meaning |
|---|---|---|---|
| `sys.thimsy.session.request` `<seq>:launch` (new verb) | home Nano | session | Start the launch described in `/run/thimsy/launch.json` (definition id, argv, environment, output, rotation, ROM), once Nano has exited |
| `sys.thimsy.stage.pid` (new) | session | session, padd | The stage runs; the session's notion of "a game runs" follows it |
| `sys.thimsy.game.pid` | session (today: Launcher) | session, padd, overlay | The game's process-group leader |
| `sys.thimsy.stage.display` (new) | stage | overlay, padd | `wayland` or `kms`, the mode this launch actually runs in |
| `persist.thimsy.display.game.<key>` (new) | stage | Launcher, Game Settings | The cached `kms` fallback for one game: a port's launch script, or a definition plus ROM. The value records the reason and the date (section 4.5) |
| `persist.thimsy.display.def.<id>` (new) | stage | Launcher, Game Settings | The cached `kms` fallback for a whole definition, written only after three different ROMs of it each needed one. Never for ports |
| `sys.thimsy.padd.intercept` | padd only (a mirror for visibility) | anyone | **Changed:** padd's in-memory state, held as a lease by tap connections (section 8, guard 3). Writing it no longer turns intercept on: a tap client asks on its connection |
| `sys.gammaos.nano.qs_summon`, `show_overlay`, `bmap_dev` | padd (mirrored for visibility) | overlay | Android's names, kept so `overlayPoll` reads them unchanged |
| `sys.thimsy.key.power_long` | session | overlay | A long power press during a game opens Quick Menu > Power |
| `/run/thimsy/padd-tap.sock` | padd | overlay | Every client gets every batch while intercept is on (`Control.h`:7-10); now also summon records, and the `intercept on/off` requests of a client |
| `/run/thimsy/stage.sock` (new) | overlay, padd | stage | `SOCK_SEQPACKET`; peer credentials checked against uid `nano` or root. Verbs: `close`, `pause`, `resume`, `key <code>`, `ra <COMMAND>`, `heartbeat`, `status`. Events to the overlay: `focus game`, `focus overlay` |
| the launch channel (new) | session and stage | each other | A socketpair the session gives the stage as fd 3. The stage sends `spawn` (with its RetroArch stdin pipe and the game's stderr pipe as `SCM_RIGHTS`); the session answers with the game's pid and a pidfd, and later with its wait status. The session sends `freeze sleep` and `thaw sleep` |

**The summon record.** A `TapRecord` (`Control.h`:55-61) with `type = 0xF5` (above `EV_MAX`, so it is never a real event), `code` 1 (Quick Menu), 2 (hotkey + Start, see question Q2) or 3 (button map), and `value` a sequence number. It is sent alone in a batch ending with `SYN_REPORT`, right after the intercept switch's own batch. `LinuxInputPolicy::readTap` passes type `0xF5` to the overlay's summon handler instead of `pollInput`.

**Wayland privilege.** The stage starts the overlay with a pre-connected socket (`WAYLAND_SOCKET`, made with `socketpair` and `wl_client_create`), so the overlay's client is known by its connection, not by a pid. The stage filters globals (`wl_display_set_global_filter`), so only that client can bind `zwlr_layer_shell_v1`. The game sees xdg-shell, `linux-dmabuf` v4 with scanout feedback, viewporter and presentation-time only. No private Wayland protocol is needed: control goes through `stage.sock`.

### 4.3 KMS objects per chip family

The stage owns every object of the output it drives. No other process commits. The facts below are from mainline v6.12 (`rockchip_vop2_reg.c`, `rockchip_vop_reg.c`, `sun8i_mixer.c`, `sun8i_ui_layer.c`, `sun8i_vi_layer.c`). Thimsy's device kernels may carry patches beyond mainline (ROCKNIX's), so each row is checked again with Phase 0's plane dump (check S9: `modetest -p` per family). Snapdragon is not checked.

| Family | CRTC, connector, primary | Overlay hidden | Spare planes for the later offload (O7) |
|---|---|---|---|
| RK3566 ARC-D (portrait 480x640, transform 90) | VP1, DSI-1, Esmart0. Esmart0 is VP1's primary only while the HDMI port VP0 is enabled in the device tree: primaries are handed to video ports in window order, Smart0 first | Direct scanout of a pre-rotated client buffer (S3a), or of an AFBC buffer rotated on Cluster0 (S3b). A GPU composite only if both fail | Cluster0: AFBC only, `ROTATE_90`/`270` with AFBC modifiers. Cluster1, Smart1 and Esmart1 do not exist on the 3566. Esmart planes reflect in Y only (no 90-degree rotation) |
| RK3566 landscape devices (ARC-S if its panel is landscape *(to check)*) | VP1, DSI, Esmart0 (same condition) | direct scanout of a linear XRGB/ARGB buffer | Cluster0 (AFBC) |
| H700 landscape (640x480 class) | the mixer's CRTC, the panel, UI0 *(to confirm by S9)* | direct scanout | UI1 and UI2 (linear ARGB; alpha and zpos only) and VI0, which also scales (`sun50i_h616_mixer0_cfg`: `vi_num` 1, `ui_num` 3). There is no `pixel blend mode` property, so DRM's default, premultiplied alpha, applies |
| H700 portrait (RG28XX class) | as above | direct scanout of a pre-rotated client buffer (S3a); otherwise a GPU composite every frame, since UI and VI layers cannot rotate | as above |
| RK3326 landscape | vopb (never vopl), DSI, win0 | direct scanout | win1, a linear "lite" window with per-pixel alpha, and win2, a cursor-type plane that also has alpha. px30 has no AFBC (in mainline only rk3399's VOP has an `.afbc` block) |
| RK3326 portrait (OGA, RGB10 class) | as above | direct scanout of a pre-rotated client buffer (S3a); otherwise a GPU composite every frame, since px30's VOP has no 90-degree rotation | as above |
| Snapdragon (later) | DPU | direct scanout *(not checked)* | any DPU overlay plane *(not checked)* |
| ARC HDMI, docked (v1, owner question 14) | VP0, HDMI-A-1, Smart0 | direct scanout at the TV's mode | none |

Asynchronous updates are not a remedy on RK3326: `vop_plane_atomic_async_check` accepts only the CRTC's legacy cursor plane, so they exist for the legacy cursor path, not for an atomic page flip.

The stage drives one output, the one Nano was on (the panel, or HDMI when docked). Mirroring is out of scope (D-2). The scanout tranche of the dmabuf feedback lists the primary plane's formats with `LINEAR` first, and on RK3566 a second tranche for Cluster0 with its AFBC modifiers, so Mesa allocates scanout-capable buffers *(guess: Panfrost honours the tranches for EGL window surfaces; S3b checks it)*.

### 4.4 Lifecycle

**Launch**

1. Home Nano's `LinuxLauncher` builds the argv from the emulator definition's `launch.linux` block (plan 6.4) and the display mode (4.5): the definition's value, then the game's cached fallback, then the definition's cached fallback, then `wayland`.
2. It writes `/run/thimsy/launch.json` and the session request `<seq>:launch`, then exits (REV4-1). It no longer forks the game itself (this amends B.7: `leaveQueued()` sends the request instead of `releaseForChild`, fork and exec).
3. The session waits for Nano's process to end, so the card is closed and master is free. Then it:
   - validates the request: the definition exists, and it is a port only if its kind says so (OA-45);
   - creates `/sys/fs/cgroup/thimsy/launch-<n>/` with `stage/` and `game/` below it, delegated to `nano` (the `cgroup.procs`, `cgroup.kill`, `cgroup.freeze` and `cgroup.events` files of `game/` are chowned to it);
   - starts `thimsy-stage --display wayland|kms --def <id> --output <connector> --rotation <deg>` as `nano`, without `uinput`, with `RLIMIT_RTPRIO` 2, in `launch-<n>/stage`, with the launch channel as fd 3, and writes `sys.thimsy.stage.pid`.
4. The stage:
   - in `wayland` mode, opens the card through libseat's builtin backend (`SEATD_VTBOUND=0`) and becomes master as the first opener. That needs no `CAP_SYS_ADMIN`, which fits OA-27. It creates `$XDG_RUNTIME_DIR/wayland-thimsy`;
   - sends `spawn` on the launch channel, with the RetroArch stdin pipe's read end (RetroArch only) and the write end of a pipe for the game's stderr;
   - the session forks the game into `launch-<n>/game`, in its own session and process group (`setsid`), as `nano` with `uinput` added only for a port, `RLIMIT_RTPRIO` 0, and the definition's environment plus `WAYLAND_DISPLAY`, `SDL_VIDEODRIVER=wayland` and `SDL_JOYSTICK_HIDAPI=0`. It writes `sys.thimsy.game.pid` and returns the pid and a pidfd;
   - the stage writes `sys.thimsy.stage.display`, keeps the stderr pipe (copied to the launch log; the fallback reads its first 64 KB), and in `wayland` mode forks `nano --overlay` with `RLIMIT_RTPRIO` 2. The overlay starts parked: no XMB is built, and it waits in `poll()` on the tap, `stage.sock` and the store watch.

**Run**

- With the overlay hidden, the game's buffer is scanned out directly (4.3). A miss is logged once per game with its reason.
- The stage wakes on each game commit, and on input from libinput (keyboard and touch only; pads go to the game through evdev).

**Summon**

1. padd sees the chord, turns intercept on (held outputs released, axes centred, in one batch), writes the mirror keys and sends the summon record.
2. The overlay wakes in under 1 ms, confirms the intercept lease on its tap connection, and runs `overlayShow`, which raises it to `SCHED_FIFO` 2 as on Android.
3. On its first frame the overlay maps its layer surface (`keyboard_interactivity = exclusive`, anchored on all edges, `exclusive_zone = -1`).
4. The stage moves keyboard and touch focus to it and sends `focus overlay` on `stage.sock`. The game gets `wl_keyboard.leave`, so SDL releases its keys.

**Close the menu**

1. The overlay unmaps its surface (attaches a null buffer: `overlayHide`'s `t.hide()`) and drops back to `SCHED_OTHER`.
2. The stage gives focus back to the game and sends `focus game`.
3. The overlay releases the intercept lease (`silenceGamePad(false)`). Merger suppresses any input held at the switch until it is released (`Merger.h`:10-15). This replaces Android's `drop_fence_ns`.
4. The render list is back to one surface, so direct scanout resumes on the next commit.

**Game exit**

1. The game's cgroup empties (`cgroup.events` `populated 0`), or its main pid exits and the stage writes `cgroup.kill`. That kills every descendant, including any that called `setsid` or `setpgid` and left the process group.
2. The stage tells the overlay to quit (`SIGTERM`, then `SIGKILL` after 1 s), destroys its output and closes the card. Master is free.
3. The stage exits 0. The session sees it end, removes the launch cgroup and restarts home Nano, as it does today when a game ends (`linux/docs/session.md`:103-104).

### 4.5 The `kms` fallback

**When it runs.** In `wayland` mode, the fallback runs when the game never maps an `xdg_toplevel` before `first_frame_timeout_s` (default 10 s, set per definition), either because it is still alive at the timeout or because it exited earlier, **whatever its exit status**. PortMaster launch scripts usually exit 0, because their last command is `pm_finish` or a cleanup, so the status cannot be the trigger.

**What it does.**

1. The stage kills the game's cgroup and closes the card.
2. It records why: the exit status or the timeout, whether any client from the game's cgroup ever connected to `wayland-thimsy`, and any SDL video-driver error in the game's stderr (for example SDL's "No available video device" *(guess at the exact strings; S0 records the real ones per port)*).
3. It re-runs the same launch in `kms` mode, once. In `kms` mode the stage opens nothing: the game becomes master as in today's hand-off. The stage still supervises it, holds the RetroArch pipe and serves `stage.sock`. No overlay process is started.

**When it is cached.** Only when both are true:

- **The `kms` retry worked:** it was still running 10 s after it started, or it ran longer than that before exiting.
- **The failure was Wayland-specific:** no client from the game's cgroup ever connected to `wayland-thimsy`, or SDL reported that no video driver is available.

A launch that fails early for another reason (a missing BIOS, a bad ROM, a core crash) fails the `kms` retry too, or shows no Wayland signature, so nothing is cached. The home comes back and the log has both attempts.

**What the cache key is.**

- **A port:** that port alone (its launch script's path). Ports share one definition, so one bad port never moves the others to `kms`.
- **Anything else:** the definition plus the ROM. The whole definition is moved to `kms` only after three different ROMs of it have each been cached, with the same signature.

**How it is shown and cleared.** Game Settings shows "Overlay: off (automatic)" with the reason and the date, and a reset. Every fallback, cached or not, writes one line to the launch log with its reason.

---

## 5. The input path

### 5.1 Normal play

- The built-in pad goes from the source nodes through padd (grabbed and merged) to Thimsy Gamepad, which the game reads through evdev: SDL's joystick layer, RetroArch's `udev` joypad driver.
- External pads go through padd too *(OA-69 Q14, `controls.md` 4)*: padd grabs each one, hides its node and re-emits it on its own uinput device, its mirror, with the pad's name, ids, keys, axis ranges and force feedback. `SDL_JOYSTICK_HIDAPI=0` keeps games from reading `hidraw` behind padd. Motion-sensor and touchpad nodes are left alone.
- Keyboard events, including keys padd emits on Thimsy Keys, are read by the stage through libinput and sent to the focused surface as `wl_keyboard`. In `kms` mode the game reads keyboards through evdev itself.
- Touch is read by the stage through libinput, rotated by the output transform, and sent to the surface under the point.
- **The hotkey button never reaches the game while a stage runs.** padd withholds `pad.hotkey.button` (BTN_MODE on the ARC, A83) from Thimsy Gamepad, and `BTN_MODE` from every mirror (an external pad's guide button is a function button too, as on Android), while `sys.thimsy.stage.pid` is set, as Android's PhoneWindowManager never passes the Anbernic key to an app. On the home, MODE reaches Nano as today. A button used in a chord is withheld too, from whichever pad pressed it; a chord can span pads (`controls.md` 6).
- **ABXY Swap on every pad.** padd applies ABXY Swap live to Thimsy Gamepad and to every mirror (`controls.md` 5.3), as the owner's test 37 requires, emulators included. Each face button carries gammapad's source tag, so Nano reads every pad by its print (`controls.md` 5.4). This was question Q7's v1 gap; OA-69 Q14 closed it.

### 5.2 The chord table while the menu is hidden (padd's hotkey layer)

The layer is ported from the PhoneWindowManager behaviour in `patches/thimsy/0001-thimsy.patch`:181808-181924, with the same timings. "Hotkey" means the device's `pad.hotkey.button`. On a device without one, Start + Select stands in, as on Android.

| Gesture (a game runs, the menu is hidden) | Android | Linux | v1 |
|---|---|---|---|
| Hotkey tapped alone (released under 3 s, not used in a chord) | Quick Menu (`qs_summon=1`) | summon 1. In `kms` mode, the profile's `menu` action (RetroArch `MENU_TOGGLE`, DraStic's menu key, ScummVM's GMM) | yes |
| Hotkey + Button Map Button (`persist.gammaos.hotkeys.buttonmap`, default South, matched by position through ABXY Swap) | button map alone (`qs_summon=3`, `bmap_dev`) | summon 3, with `bmap_dev` naming the pad that pressed it | yes |
| Hotkey held 3 s alone | quit (hold-quit) | Close Current App through the stage (section 8's ladder). Replaces the session's MODE + Start combo (question Q3) | yes |
| Hotkey + R1 / L1 | save / load state | router: the profile's `save_state` / `load_state` | yes |
| Hotkey + R2 / L2 | fast forward / rewind | router: held keys on Thimsy Keys, so a hold works | yes |
| Hotkey + Start | Applications (`qs_summon=2`) | question Q2 (recommended: the Quick Menu in v1; the game list over the game later) | as answered |
| Hotkey + Select | global shader toggle | nothing (Q-15) | — |
| Hotkey + Volume | brightness | later: padd publishes the hotkey's state, the session reads it (C-9) | later |
| Power held (session's long-press time) | Quick Menu > Power | `sys.thimsy.key.power_long`, then the overlay's `openQuickPowerMenu`. OA-17's 7 s, 12 s and 60 s rules are unchanged | yes |

A hold timer is cancelled at every summon, so a hold that began before the menu opened (possible only through the Power press) never quits a game once the menu is shown.

**The router.** One C++ port of `ThimsyHotkeyController`'s drivers (patch :182424-182717):

- `key` (a tap on Thimsy Keys, held 100 ms), `key_hold` and `key_toggle`;
- `retroarch_cmd` (sent to the stage, which writes it to RetroArch's stdin);
- `exit` (the stage's `close`), `force_stop` (the session's `quit-game`) and `none`;
- the `then` fallback after `timeout_ms`.

The router runs only while the menu is hidden, when the game has keyboard focus, so a key on Thimsy Keys reaches the game. Profiles are the same JSON files (`HOTKEYS.md`), with Linux targets. Provisioning writes the matching binds into each emulator's config at launch (NanoHotkeys, with Linux paths).

### 5.3 The chord table while the menu is shown (intercept on)

| Gesture (the menu is shown) | Linux | v1 |
|---|---|---|
| Hotkey tapped (released under 3 s) | padd sends summon 1 on the tap. The overlay treats summon 1 while shown as "close": it resumes the game from any depth | yes |
| Hotkey held 3 s | nothing. Hold-quit is off while the menu is shown, so a hold never kills a game from behind a hung menu | yes |
| Hotkey held 10 s | **the emergency.** padd's own timer, never the overlay: padd drops every intercept lease, sends `overlay-reset` on `stage.sock` and logs it. The stage then does what its heartbeat watchdog does (section 8, guard 2). The game keeps running | yes |
| Hotkey + any button | nothing; the button goes to the overlay on the tap as a normal press. Router chords are off while shown: Save and Load are rows in the menu | yes |
| Power held | as while hidden (Quick Menu > Power; OA-17) | yes |

So a user with a hung menu has one safe action, a 10 s hold, which never closes the game. The hotkey's press and release never reach the overlay as navigation; only the tap's summon record does.

### 5.4 While the menu is open

- The pad is silent to the game. padd sends its batches on the tap, and the overlay's `pollInput` reads them (G7-input's open gap).
- Keyboard and touch go to the overlay through the stage's focus.
- **External pads.** *(Revised by OA-69 Q14; `controls.md` 4.8.)* Each external pad's mirror does what Merger does: on intercept it releases every held button and centres every axis on the mirror in one batch, then sends the pad's events only to the tap, each batch led by a pad record naming the player. The original node stays grabbed all the time, so no release has to be written into it, and the guide press that opens the menu never reaches the game.
- The overlay drains its fds at show (`NanoMenuOverlay.cpp`:569-577), so the summon press does not act in the menu. Merger already suppresses inputs held across the switch.
- **Navigation is confined to the Quick Menu.** On Android the Quick Menu is a category of the XMB: `overlayPrepareXmb` snaps `mPs3CatIdx` to it (`NanoMenuOverlay.cpp`:653-673). Over a game on Linux the full XMB is out of v1 (9.1), so left and right must not leave the Quick Menu category. That is new Nano code (section 10).

### 5.5 Keys sent to the game from the menu

Some menu rows end by sending a key to the game: Save State and Load State for emulators driven by provisioned keys (DraStic, PPSSPP's `controls.ini`, ScummVM's GMM), and the provisioned exit key in Close Current App. While the menu is shown the overlay has keyboard focus, so a key on Thimsy Keys would reach the overlay, which could read it as navigation (an Esc-like key would close the menu). So:

1. A row that ends in a key first closes the menu (`overlayResume`). That is also what the user expects.
2. The overlay sends `key <code>` on `stage.sock`.
3. The stage queues it until the game's surface has keyboard focus again, then sends press, a 100 ms hold and release to the game's `wl_keyboard`. If the game has not got focus within 500 ms, the stage drops the key and logs it.

The stage never sends a key to a surface that does not have focus. In `kms` mode there is no overlay, and padd's router sends the key on Thimsy Keys, which the game reads itself. Check: O5's Save State over DraStic and PPSSPP from the open menu.

### 5.6 After close

- Back at the top level, or the hotkey tap at any depth, resumes (`overlayResume`).
- The overlay releases its intercept lease. Held inputs stay suppressed until they are released.
- Focus goes back to the game.
- **Q4's pass rule applies:** held buttons released within one frame, and one built-in pad visible over 20 launches.

---

## 6. Each emulator in the light package

| Emulator | Under the stage | Close (graceful step) | Save / Load (router) | Own menu (`kms` mode) | Button map reader | Risks to check |
|---|---|---|---|---|---|---|
| **RetroArch 1.22.2 and its cores** (fceumm, snes9x, sameboy, mgba, genesis_plus_gx, picodrive, pcsx_rearmed, mupen64plus_next, libretro-flycast, mame2003_plus, FBNeo, ...) | Wayland EGL context. The recipe enables Wayland, which `retroarch.mk`:51 disables today; KMS stays for `kms` mode. Input: `wayland` keyboard, `udev` joypad. On portrait panels, `video_rotation` plus the buffer-transform patch (3.3) | `QUIT` on stdin (`stdin_cmd_enable=true`), wait 3 s | `SAVE_STATE` / `LOAD_STATE` on stdin; fast forward and rewind as held keyboard binds | `MENU_TOGGLE` | RetroArch reader at `/storage/.config/retroarch/retroarch.cfg`, plus remaps and overrides under it | Frame pacing of `wayland_ctx` on Mali (S2). `HAVE_STDIN_CMD` in this build *(to check)*; if absent, network commands bound to loopback by a patch (`HOTKEYS.md`:107). Whether `GET_STATUS` answers on the stdin interface *(to check)*. `--appendconfig` (plan 6.4) |
| **DraStic** (closed SDL2 binary, aarch64) | the system libSDL2 with Wayland, through `LD_LIBRARY_PATH` if it bundles its own | its exit key, provisioned in `drastic.cfg`, sent by the stage's `key` (5.5), then `xdg close` | keys provisioned in `drastic.cfg`'s controls, emitted on Thimsy Keys while hidden, or by the stage's `key` from the menu | its menu key | **new** Linux reader for `drastic.cfg` (the Android one reads shared_prefs XML) | Whether it links the system SDL2 and runs on Wayland (S0). Its behaviour on `SDL_QUIT` and `SIGTERM` (save data flushed?). Its audio after a freeze and thaw (S8). Not packaged yet |
| **PPSSPP 1.20.4** (PPSSPPSDL, GLES) | SDL2 Wayland | `xdg close`, which becomes `SDL_QUIT` (PPSSPP saves its settings) | keys in `controls.ini`, as DraStic's | Esc, the pause menu | PPSSPP reader moved to the Linux memstick path from the definition | SDL2 Wayland fullscreen sizing; Buildroot's SDL2 needs Wayland enabled (it has KMSDRM and GLES only, `apps-v1.fragment`:23-29). Audio after a thaw (S8) |
| **flycast** (light: the libretro core; a standalone only if packaged) | core: as RetroArch. Standalone: SDL2 Wayland | as its host | as its host | as its host | RetroArch's reader, or Flycast's (Linux path) | GL core under `wayland_ctx` (S2) |
| **ScummVM 2026.3.0** (SDL2, GLES2) | SDL2 Wayland | `xdg close` (provision `confirm_exit=false`) | no Save / Load rows (engine-dependent); the GMM key | the GMM key (Ctrl+F5) | ScummVM reader for `scummvm.ini` keymaps (Linux path) | none beyond SDL2 Wayland |
| **PortMaster ports** | SDL2 Wayland where the port's SDL has it. The session forks the port with the `uinput` group (OA-45), so `gptokeyb` can open `/dev/uinput`; it keeps turning the pad into keys and sees nothing while intercept is on | `xdg close`, then the ladder (`cgroup.kill` catches helpers that left the group) | none, unless the port's `.gptk` maps one | none | **new** `.gptk` reader | Bundled SDLs without Wayland, X11-only ports and `westonpack` ports go to `kms` by the fallback, cached per port (4.5) *(guess for `westonpack`: nested Weston as a Wayland client)*. 32-bit ports need armhf Mesa and SDL. Audio after a thaw (S8) |

Rules shared by all:

- The game keeps running under the menu (the Android default).
- **The stage is the only owner of the game's run state.** It keeps a set of reasons to stop the game: `menu` (the pause option) and `sleep` (asked by the session on the launch channel). The game's cgroup is frozen (`cgroup.freeze`) while the set is not empty, and thawed when it empties. So waking from sleep with the menu open and the pause option on leaves the game frozen until the menu closes. If the stage does not answer `freeze sleep` within 500 ms, the session freezes the cgroup itself and, on wake, treats the stage as hung (section 8, guard 4).
- `persist.gammaos.nano.overlay.pause=1` pauses with reason `menu`. For RetroArch the stage first reads RetroArch's state (`GET_STATUS`). It sends `PAUSE_TOGGLE` only if RetroArch is not already paused, and at close toggles back only if it paused it. The stage keeps the last buffer on screen.

---

## 7. Frame cost and latency

### 7.1 Targets (each measured in Phase 0 or in the phase named)

| Measure | Target | Check |
|---|---|---|
| Added input-to-photon latency, overlay hidden, against the bare `kms` hand-off on the same game | no extra frame; median under 1 ms | S2 |
| Battery, overlay hidden, 10 minutes of the same game, against `kms` | within 2 % of the current drawn | S4 |
| Direct scanout on portrait panels, overlay hidden | every frame scanned out directly (pre-rotated client buffer, or Cluster0 rotation on RK3566) for RetroArch, PPSSPP and DraStic | S3a, S3b |
| GPU time of a rotation composite, where direct scanout still misses | measured and reported; it is a fallback, not the plan | S3c |
| Summon to first visible frame, button map (no XMB) | under 50 ms | O2 and O3 |
| Summon to first visible frame, Quick Menu, warm | under 100 ms | O3 |
| Summon to first visible frame, Quick Menu, first open within 10 s of a launch | under 250 ms | O3 |
| Menu frame time over a CPU-heavy game | 95th percentile under 50 ms at the 20 Hz cap on G31; no frame over 100 ms | O6 (RK3326: N64 or PSP running) |
| Close to game input restored | the same batch; the picture within one frame | O3 |
| Launch: extra time to the game's first frame from the session's hand-off and the stage | under 400 ms *(guess: 0.3 to 1 s, plan 5.3)* | S5 |
| Return to the home after a game | the stage's exit under 200 ms, then Nano's cold start as today | O1 |
| Game fps while the menu is open and idle | unchanged on RK3566; at most 10 % lower on G31 | O6 |

### 7.2 How the stage keeps the hidden overlay cheap

- **Present on commit.** When the game commits a buffer and nothing else on the output has changed, the stage commits the output at once (a non-blocking page flip), instead of waiting for its next frame event. If a flip is already pending, the newest buffer replaces the queued one (mailbox) and is committed on the flip event. Frame callbacks are sent at flip completion.
  - The game's buffer then reaches the screen at the same vblank it would by flipping itself.
  - This is the stage's main difference from tinywl and Sway, and the subject of check S2.
- **Direct scanout, always.** The stage prefers direct scanout through `wlr_scene`'s check. Its dmabuf feedback asks for buffers the primary plane (or, on RK3566, Cluster0) can scan out. On portrait panels the game pre-rotates (3.3). A miss is logged once per game with its reason (format, size, transform), so it can be fixed per emulator.
- **Nothing else wakes.** The parked overlay sleeps in `poll()`, and the stage has no timers while the overlay is hidden. The heartbeat (section 8) runs only while the menu is shown.

### 7.3 While the menu is shown

- The stage composites the game plus the overlay's ARGB surface with GLES on every game frame. The cost is two full-screen textured quads.
- The overlay renders only when its picture changes. That is capped at 30 Hz over a live game (20 Hz on Mali-G31) and 60 Hz when paused.
- The overlay runs at `SCHED_FIFO` 2 while shown, as on Android, so a CPU-heavy game on RK3326's four A35 cores does not starve it. It drops back to `SCHED_OTHER` at hide.
- The scrim wave is baked once and frozen (`setScrimWaveFreeze`). The normal-map and animated passes are skipped while over a game.
- The map-only raise never builds the XMB (`mapOnly`, `NanoMenuOverlay.cpp`:532, 602-606).
- Later (O7): plane offload. The menu goes on a spare plane (4.3) through `wlr_output_layer` or libliftoff. The game then stays on direct scanout while the menu is open, and nothing is composited.

### 7.4 Memory (1 GB devices: ARC-S, H700, RK3326)

| Part | Budget | Note |
|---|---|---|
| `thimsy-stage` with its GLES context | 30 MB RSS | *(guess)* wlroots, Mesa and a 3-buffer swapchain for composites |
| `nano --overlay`, parked | 60 MB RSS | It starts parked and never loads the XMB until asked. Quick Menu icons, fonts and the map's art are kept (a few MB); everything else is paged out as on Android (`overlayGpuPark`, `overlayPageOutSelf`). The gamelist caches are dropped while parked if RSS is over budget |
| The overlay's buffers | 3 x 1.2 MB at 640x480 | |

zram (S-14) is owner question Q5. Without swap, `MADV_PAGEOUT` reclaims file-backed pages only.

---

## 8. Failure modes and recovery

**The rule: the menu is never stuck on screen, and the game's input is never stranded.** Four independent guards ensure it:

1. **The overlay itself.** Back at the top level, or the hotkey tap at any depth, resumes (`overlayResume`).
2. **The stage's heartbeat.** While the layer surface is mapped, the overlay sends `heartbeat` on `stage.sock` every 500 ms. The watchdog uses `CLOCK_MONOTONIC`, which does not advance in suspend, and it is reset when the session sends `thaw sleep`, so a wake with the menu open never fires it. If 2 s pass without a heartbeat, the stage:
   - disables the surface's scene node (the menu disappears);
   - gives focus back to the game;
   - removes reason `menu` from the run state (the game thaws unless the device is asleep);
   - kills the overlay, which closes its tap connection and so drops its intercept lease (guard 3), and respawns it parked.
3. **padd.** This is **new padd work** (section 10); padd does not do it today. Today padd re-applies a stale `sys.thimsy.padd.intercept=1` at start-up (`main.cpp`:226), and neither `Control.cpp` nor the tap server clears intercept when a client disconnects. The new behaviour:
   - intercept is a lease held by a tap client's connection, not a store key. padd turns it on at a summon on behalf of the connected overlay, and it stays on only while some tap connection holds it;
   - when the last holding connection closes, intercept goes off, in the same batch;
   - at start-up padd starts with intercept off and writes the mirror key `0`, whatever the store says. A live tap client asks again on its connection if it still needs it;
   - holding the hotkey for 10 s while intercept is on drops every lease and sends `overlay-reset` to the stage (5.3).
4. **The session.** If the stage dies, the session writes `cgroup.kill` on the launch's game cgroup, removes the cgroup and restarts the home. The card is free, because the stage's file closed.

| Failure | What happens | Recovery |
|---|---|---|
| **Game hangs** (no frames, ignores input) | The overlay still shows: the stage composites over the last buffer | Close Current App, or the 3 s hold while the menu is hidden, runs the ladder (below). The game is not DRM master, so it cannot keep the panel |
| **Game ignores the graceful close** | — | The ladder: `QUIT` on stdin or `xdg close` (plus a provisioned exit key, 5.5) → wait 3 s → the session's `quit-game` (thaw, `SIGTERM` to the group, then `cgroup.kill` 3 s later). On Android this is `overlayCloseRunningApp`'s 10 s with re-sends |
| **Game is unkillable** (uninterruptible sleep, a GPU hang) | `cgroup.kill` does not empty the cgroup | After 10 s the stage gives up waiting and exits. The session restarts the home, which can take the panel because the game was never master. The leftover processes and the cgroup are logged |
| **Game crashes** | The cgroup empties | The stage exits and the home comes back, as today |
| **Game spawns helpers** (gptokeyb, scripts, daemons) | They stay in the game's cgroup, even after `setsid` or `setpgid` | `cgroup.kill` ends them with the game |
| **Overlay crashes while hidden** | The game is unaffected | Respawned parked after 1 s, 2 s, 4 s; after 5 crashes in a minute, not respawned. The hotkey tap then opens the emulator's own menu, as in `kms` mode |
| **Overlay crashes while shown** | The layer surface is destroyed and its tap connection closes | padd drops the lease at once (guard 3). The stage gives focus back and removes reason `menu`. Then the overlay is respawned as above |
| **Overlay hangs while shown** | No heartbeat | Guard 2, within 2 s; or the user's 10 s hotkey hold (5.3), which never closes the game |
| **padd crashes while intercept is on** | The game gets no pad input; the overlay's tap connection closes | The session restarts padd, which starts with intercept off (guard 3: new work). The overlay sees its tap close, hides itself within 1 s and reconnects parked |
| **Stage crashes** | The game loses its display (Wayland disconnect; SDL and RetroArch exit) | Guard 4. Unsaved game data is lost, so RetroArch's SRAM autosave interval is provisioned (10 s) |
| **The game never maps a toplevel** | — | The fallback (4.5): kill, retry once in `kms`, cache only if the retry worked and the failure was Wayland-specific |
| **Sleep with the menu open** | The session asks the stage to add reason `sleep`; the stage freezes the game (if not already frozen for `menu`); the stage and the overlay idle while the panel is off | On wake the session sends `thaw sleep`. The game stays frozen if the pause option holds reason `menu`, the menu is still open, the heartbeat watchdog restarts from zero and the stage re-commits the output. A frozen client is silent under dmix (REV4-5), but takes an ALSA xrun on thaw, so S8 checks DraStic, PPSSPP and the ports recover their audio |
| **A game changes its size or mode** | — | The stage keeps the output mode; the game is told the fullscreen size and is scaled by viewporter, or composited if needed |
| **HDMI is unplugged during a docked game** | The stage's output is gone | `wayland` mode: the stage moves its output to the panel (its transform and size), and the game gets a new fullscreen configure. If the panel cannot be enabled within 2 s, the stage closes the game gracefully (the ladder) and the home comes back on the panel. `kms` mode: the game owns the display, so the stage runs the ladder after 2 s without a connected output |
| **HDMI is plugged in during a game** | — | v1: the stage keeps its output. The next launch picks the right connector, as Nano does |

---

## 9. The Quick Menu and the button map over a game

### 9.1 The Quick Menu (`buildQuickMenuItems`, `NanoMenuPS3Menu.cpp`:1877-1914)

| Android row or behaviour | Over a game on Linux | v1 | Gap row |
|---|---|---|---|
| Kiosk Mode | follows S-8 (its target, Applications, is n/a) | as S-8 | S-8 |
| Power: Restart, Power Off | the session's `reboot` / `poweroff`; the game is closed first (ladder) | **yes** | Q-2 |
| Power: Recovery, Safe Mode, Boot Android | hidden by Cap | — | Y rows |
| Resume Audio Player | follows the music player | later | Q-11, M-2 |
| **Close Current App** | the ladder, through the stage | **yes** | Q-4 |
| Close Current App by a long Back press | On Android a long Back closes the app. Over a game on Linux, Back (East) belongs to the game, so a long Back is not read; the 3 s hotkey hold does the same job | not planned (the hotkey hold covers it) | Q-4 |
| Dual-screen rows | hidden (single-screen targets) | — | Q-7, D-7 |
| Global Shaders, Notifications | hidden by Cap | — | Q-15, Q-16 |
| Wi-Fi, Bluetooth | the system actions, as on the home | **yes** | N-3, N-4 |
| Display > Brightness | the session's `brightness` verb | **yes** | D-1 |
| Display > Screen Orientation (per app) | hidden (the rotation contract) | — | D-6 |
| Display > External Display | hidden over a game in v1 | — | D-2 |
| Device > Performance Mode | the family's `fixedperf` and governor hooks | as S-4 | S-4 |
| Device > Fan, RGB, EQ, Deep Sleep | as their rows | as rows | S-5, S-6, S-30 |
| Device > Quick Resume | later | later | Q-10 |
| Device > version rows | yes | **yes** | — |
| Controller > ABXY Swap, DPAD/Analog Swap, sensitivity, invert | padd applies ABXY Swap live to every pad, the built-in one and each external pad's mirror, so the game feels it at once (OA-69 Q14, `controls.md` 5.3). The transforms follow C-2 | ABXY Swap in v1 (C-1); the transforms as C-2 | C-1, C-2 |
| **Save State, Load State** (new on Linux) | shown when the running emulator's profile has the action. A key-driven one closes the menu first (5.5) | **yes, if the owner agrees** (Q1) | Q-12 |
| **Button Map** (opens the map from the Quick Menu, as `bmapChordKey` does) | yes | **yes** | Q-9 |
| The PSP clock's standalone summon over an app (`pspclock_summon`, `NanoMenuOverlay.cpp`:510-525) | The clock drawn over the running game without opening the menu first. It needs a summon code and a padd or session trigger; none is designed | later | Q-1 |
| The ES-DE home's in-game scrim (`esdeInGameScrim`) | With the ES-DE home, the overlay over a game skips screen-covering theme backgrounds, as on Android | **yes**, with the ES-DE home (A78 item 8) | Q-1 |

Behaviour kept from Android:

- The scrim is `RGBA(0,0,0,dim)` with `persist.gammaos.nano.overlay.dim`, default 0.90, over the live game. The overlay never reads the game's buffer.
- The Quick Menu category is snapped to with a clean stack.
- Back at the top level, or the hotkey tap, resumes.
- `fixedperf` is on while shown (the `hook:fixedperf-on` control key already routes it).

New over a game on Linux: navigation is confined to the Quick Menu category (5.4), because the rest of the XMB is not offered.

Not over a game in v1:

- The full XMB and game switching (Android's "launch another game from the overlay"). These come in O6 or later (Q2).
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
- **It never pauses the game** (`NanoMenuButtonMap.cpp`:17-20).
- **Readers in v1:** RetroArch, PPSSPP, DraStic (new: `drastic.cfg`), ScummVM and PortMaster (new: `.gptk`), all on Linux paths from the definitions. Flycast's reader comes if the standalone is packaged.
- **Any other emulator** gets "No reader for X" plus the chord rows and the pad, as on Android.
- **Its parts carry over:** the reader core (`NanoButtonMap`, `Nav`, `Art`) is plain C++ already. The reader paths move behind the definitions (FEATURE-GAPS Q-9).

---

## 10. What changes, per component

| Component | Change |
|---|---|
| **`thimsy-stage`** (new, `linux/src/thimsy-stage/`, MIT) | It is written in **C11**, not C++17 (I12). The reason: wlroots' headers use C99 array parameters (`[static N]`) that C++ does not accept *(guess, to confirm against the packaged version)*. Its parts: a pure core (`core/`: the close ladder, respawn back-off, the fallback rules and cache keys (4.5), the heartbeat watchdog on an injected monotonic clock, focus policy, the run-state reasons, the `key` queue; clock and I/O injected) and a thin wlroots shell. The shell covers the scene graph, xdg-shell with every toplevel forced fullscreen at output size, layer-shell for the pre-connected overlay client only, `linux-dmabuf` v4 feedback (with the Cluster0 tranche on RK3566), viewporter, presentation-time, libinput keyboard and touch, present-on-commit, connector loss (move to the panel or close), and `kms` pass-through mode. It supervises the game through the launch channel, a pidfd and the game's cgroup (`cgroup.events`, `cgroup.freeze`, `cgroup.kill`), and passes `RLIMIT_RTPRIO` to the overlay only. About 2k to 3k lines *(guess)* |
| **Buildroot** | wlroots, wayland, wayland-protocols, libinput, seatd (libseat builtin backend) and libxkbcommon. SDL2 with Wayland (plus libdecor off), and its buffer-transform patch (3.3). RetroArch with `--enable-wayland` and its buffer-transform patch. The DraStic package (OA-67) and its `drastic.cfg` provisioning. The kernel fragments: cgroup v2 with the freezer (`cgroup.kill` needs 5.14 or later) *(to check in each family's fragment)* |
| **Nano** | The `nanoplat::OverlayLayer` seam (`available`, `create`, `show`, `hide`, `setOpaque`, `present`). The firmware implementation wraps today's SurfaceFlinger calls (`NanoMenu.cpp`:1108-1181, the show and hide transactions, the deferred `t.show()` at `NanoMenuRender.cpp`:7603-7615), with no Android behaviour change. The Linux `LayerShellLayer` lives in `nano/platform/linux/display/DisplayWayland.cpp`: EGL on `wl_egl_window`, with an alpha config. `main_linux.cpp` accepts `--overlay` when `THIMSY_STAGE_SOCK` and `WAYLAND_SOCKET` are set (revises G9-17). `Cap::OverlayApps` is true in the overlay process. `ControlKeys` accepts `qs_summon` and `show_overlay` there. `readTap` feeds `pollInput` and summon records; summon 1 while shown closes the menu. `InputPolicy::silenceGamePad` takes and releases the intercept lease on the tap connection instead of writing `sys.thimsy.padd.intercept`. **Navigation confined to the Quick Menu category over a game** (new: `overlayPrepareXmb` and the category moves). `NanoMenuOverlay.cpp`'s shell calls go behind the seam: the foreground app comes from the launch keys, force-stop becomes the stage's `close`, pause becomes the stage's `pause`, `overlay_esc` and `qr_send_esc` become the ladder, key-driven rows close the menu and send the stage's `key` (5.5), and `fixedperf` is the existing hook. The `SCHED_FIFO` 2 boost works through `RLIMIT_RTPRIO`. The readers get Linux paths. NanoHotkeys provisioning gets Linux targets. The launcher's `leaveQueued()` writes `launch.json` and the `launch` request instead of forking |
| **`thimsy-padd`** | The hotkey layer and router (5.2), with hold-quit and router chords off while the menu is shown and the hotkey tap sent as summon 1 (5.3). Summon records. MODE withheld while a stage runs. External pads mirrored, grabbed all the time (`controls.md` 4). The 10 s emergency on padd's own timer. **Intercept as a lease held by tap connections** (new, section 8 guard 3): cleared when the last holder disconnects; start-up begins with intercept off and ignores a stale `sys.thimsy.padd.intercept=1` (replacing `main.cpp`:226's re-apply); the key becomes a mirror. This revises G3a-13 ("padd does not act on the hotkey") |
| **`thimsy-session`** | **Starts every launch** (amends OA-45's start path and B.7): the `launch` verb; waits for Nano's exit; creates and delegates the launch cgroup; starts the stage as `nano` without `uinput` with `RLIMIT_RTPRIO` 2 and the launch channel; forks the game at the stage's `spawn`, with `uinput` only for a port (OA-45), `RLIMIT_RTPRIO` 0, its own session and process group; reports its wait status; writes `sys.thimsy.stage.pid` and `sys.thimsy.game.pid`; kills and removes the cgroup when the stage ends. Sleep asks the stage for `freeze sleep` / `thaw sleep` instead of sending `SIGSTOP` / `SIGCONT` itself (it freezes the cgroup itself only if the stage does not answer). The MODE + Start quit combo leaves `KeyMachine` (it moves to padd's hold-quit; question Q3). `power_long` is sent while the overlay runs. `linux/docs/session.md` gets these rows |
| **Emulator definitions** (`user_emulators_plan.md`, plan 6.4) | `launch.linux` gets `display: wayland | kms` (default `wayland`; replaces plan 5.3's `kms | kiosk`), `first_frame_timeout_s`, `close` (the graceful step), the hotkey profile id, and the `port` kind that the session reads for OA-45 |
| **Launcher** | `argvFor` reads the definition and the fallback cache keys (4.5). `startAndLeave` writes the launch request; the session, not the launcher, writes `sys.thimsy.stage.pid` |

---

## 11. Build phases and tests

The v1 bar is phases O0 to O5 on the ARC. O6 comes with each later family's wave; O7 comes after v1.

| Phase | Work | Unit tests (host, no GPU) | Host integration | Device exit check |
|---|---|---|---|---|
| **O0** Phase 0 checks (section 12) and this document | — | — | — | the gates in section 12 |
| **O1** the session's launch path and the stage, pass-through first | the session's `launch` verb, launch cgroup, game fork with groups and limits, launch channel. The stage's `kms` mode: supervisor, `stage.sock`, the close ladder, the RetroArch stdin pipe, run-state reasons, the session watching the stage. Then `wayland` mode: the compositor, present-on-commit, direct scanout, the fallback and its cache, connector loss | stage core with a fake clock: ladder timings; respawn back-off; the fallback: a no-toplevel exit with status 0 before the timeout triggers it, a timeout triggers it, one retry only, no cache when the `kms` retry dies within 10 s, no cache without a Wayland signature, a port keyed per port, a definition cached only after three ROMs; the heartbeat watchdog does not fire across a sleep (monotonic clock, reset on `thaw sleep`); the run-state reasons (`menu` plus `sleep`, wake with the menu open leaves the game frozen); the `key` queue waits for focus and expires at 500 ms; connector loss moves to the panel, else closes. Session: a port gets `uinput`, nothing else does; the stage never does | the real stage on wlroots' headless backend (`WLR_BACKENDS=headless`, pixman renderer) with a test client that draws a pattern; a client that ignores `close`; one that never maps and exits 0; one whose helper calls `setsid` and is still killed by `cgroup.kill`; real fork, exec and cgroups with `sleep` stand-ins *(needs cgroup v2 on the test host)*; the session's fake-hardware E2E with a launch request and a stage pid | 50 launches and returns on the ARC through the stage with RetroArch and PPSSPP; no leaked fds or cgroups; S2, S3a or S3b, and S4 within target |
| **O2** Nano overlay presenter | `OverlayLayer` seam (Android implementation first, no behaviour change); `DisplayWayland`; `main_linux --overlay`; Cap and ControlKeys; parked start; Quick Menu confinement | `FakeOverlayLayer` records show, hide and present. `overlayShow` and `overlayHide` on Linux take and release the intercept lease, drain, switch `SCHED_FIFO`, and run the `fixedperf` hook. ControlKeys accepts summons only with the Cap. Left and right over a game never leave the Quick Menu category | headless stage plus `nano --overlay` (host platform, Mesa llvmpipe EGL): a debug summon maps the surface within 3 frames; a frame dump matches the golden scrim and Quick Menu; unmap restores the single-surface list | the Quick Menu and the map over RetroArch on the ARC, from a debug summon |
| **O3** input and summoning | padd's hotkey layer, summon records, router, external pads, intercept as a lease; session changes; Nano reads the tap | padd chord machine with a fake clock. Hidden: a tap under 3 s gives summon 1; a tap after a chord gives nothing; a 3 s hold gives quit; hotkey + South by position under ABXY Swap gives summon 3 with `bmap_dev`; hotkey + R1 routes `save_state`; MODE is withheld only while a stage runs; the summon record follows the intercept batch; a hold that began before a Power summon is cancelled. Shown: a tap sends summon 1 (closes the menu); a 3 s hold does not quit; a 10 s hold resets (drops every lease, `overlay-reset`); chords do not route. Intercept lease: the last holder's disconnect clears it in the same batch; start-up with a stale `sys.thimsy.padd.intercept=1` starts with intercept off. Router: each driver, plus the `then` fallback. Q4: held buttons released in the same batch | `padd-replay` goldens with summon records; a tap client sees summon then batches; the full chain headless: replayed chord, then overlay mapped, then close, then input back; a killed tap client releases the game's pad | Android's summon matrix on the ARC (tap, map, hold-quit, Power long, emergency); Q4 over 20 launches; an external pad (S6) |
| **O4** the light package under the stage | RetroArch Wayland plus `retroarch.cfg` provisioning (`stdin_cmd_enable`, binds, SRAM autosave, `--appendconfig`) and the buffer-transform patch; SDL2 Wayland and its patch; DraStic packaged; PPSSPP, ScummVM, ports with gptokeyb and `uinput`; definitions' `display` and `port` kind; hotkey provisioning | provisioning writers against fixture configs (golden files) | — | the Quick Menu and the map over RetroArch (a GLES core and a GL core: flycast, mupen64plus_next), DraStic, PPSSPP, ScummVM and three PortMaster ports, each with working controls; one forced `kms` fallback, cached per port |
| **O5** Quick Menu actions and the map on Linux | Close Current App, Save and Load rows (if Q1 is yes), pause option, Linux readers, the fallback's Game Settings row with its reason and reset | readers parse Linux fixtures (`retroarch.cfg`, `controls.ini`, `drastic.cfg`, `scummvm.ini`, `.gptk`); row visibility by Cap and profile; RetroArch already paused stays paused after the menu closes (`GET_STATUS` before `PAUSE_TOGGLE`) | headless: Close Current App drives the ladder against a fake game; a key row closes the menu and the key reaches the test client only after `focus game` | every row in 9.1 behaves as specified over each O4 emulator; **Save State and Load State over DraStic and PPSSPP with the menu open** reach the game, not the menu; 1 GB memory budget on an ARC-S (7.4) |
| **O6** H700 and RK3326 | per-family checks; the 20 Hz cap on G31; pre-rotation on portrait panels; game switching over a game (Q2) if wanted | — | — | the O4 matrix on one H700 and one RK3326 device, and on one portrait device of each where available; S2, S3a and S4 per family; menu frame time over a CPU-heavy game on RK3326 (7.1) |
| **O7** later | plane offload through `wlr_output_layer` or libliftoff (Lessor spikes S1a to S1c); Xwayland for X11 ports; the lease-while-hidden mode for a family that still misses S2 or S4 (3.3); a volume and brightness HUD over a game; the PSP clock's standalone summon; HDMI mirroring | — | — | — |

The host integration tests need wlroots, Mesa and the Wayland libraries on the build host. Until the WSL distro has them (G10), these steps are "written, not compiled", as IMPLEMENTATION section G describes.

## 12. Phase 0 device checks

These run on the ARC first, on Thimsy's own build once builds resume. **S0 can run earlier on a ROCKNIX card**, which already has Sway and the same emulators, to check coverage before any Thimsy build. No check touches the eMMC.

| Check | What | Pass |
|---|---|---|
| **S0** coverage | Each light-package emulator runs as a Wayland client under a configured Sway, then under the stage: RetroArch (a GLES core and flycast), DraStic, PPSSPP, ScummVM, five PortMaster ports (with gptokeyb on `/dev/uinput`). Record each one's SDL, Wayland support, close behaviour (`xdg close`, `SIGTERM`), save flushing, and the exact error and exit status of each one that fails under Wayland (the fallback's signature list) | every v1 emulator maps a toplevel and closes cleanly; ports that don't are listed for `kms`, with their signature |
| **S1** layer-shell overlay | A test client on the OVERLAY layer over a live game, toggled every 500 ms, animated at 30 Hz | no tearing, no game stall, focus moves both ways |
| **S2** latency and pacing | Presentation-time timestamps from the stage and the game, plus an input-to-photon rig (an LED driven by a GPIO key press, filmed at 240 fps) against `kms` mode, for RetroArch and PPSSPP, with direct scanout in place | no extra frame; median under 1 ms; no new stutter (frame-time variance) |
| **S3a** pre-rotated client buffers (moved from O7) | On the ARC-D, RetroArch with `video_rotation` and the buffer-transform patch, and an SDL2 test client with its patch, under the stage. Is every frame scanned out directly, with no composite? | direct scanout on every frame (the stage's miss log is empty) |
| **S3b** rotated scanout on Cluster0 (moved from O7) | On the ARC-D, the dmabuf feedback offers a Cluster0 tranche with AFBC modifiers; Panfrost on the G52 renders AFBC for an EGL window surface; the stage scans it out on Cluster0 with `ROTATE_90` or `270` | direct scanout on Cluster0, correct picture, no new stutter |
| **S3c** the rotation composite (only if S3a and S3b both fail) | GPU time per frame and game fps for PPSSPP, flycast and N64 under the stage against `kms` with the in-game rotation | measured; the result goes to question Q12 |
| **S4** battery | Current drawn over 10 minutes of the same game, overlay hidden, against `kms` | within 2 % |
| **S5** start-up, the seat and the launch path | libseat builtin as user `nano` with `SEATD_VTBOUND=0`; libinput enumerating under libudev-zero; cgroup v2 with the freezer and `cgroup.kill`, delegated to `nano`; `RLIMIT_RTPRIO` 2 letting the overlay take `SCHED_FIFO` 2; the time from Nano's exit to the game's first frame; whether wlroots' first commit blanks the panel | runs non-root; under 400 ms; no visible blank, or one frame at most |
| **S6** input | Q4 (held buttons released within one frame, 20 launches); the summon chord timing; an external pad's mirror at the summon (`controls.md` check C-10) | Q4 passes; an external pad's held button is released in the game |
| **S7** memory | RSS of the stage and the parked overlay on a 1 GB ARC-S, with PPSSPP and flycast running, with and without zram | within 7.4's budgets; no OOM kill |
| **S8** sleep, pause and HDMI | Sleep and wake with the menu open and closed, with the pause option off and on; DraStic, PPSSPP and two ports recover their audio after a thaw; a docked launch on HDMI; HDMI unplugged during a docked game | the menu and the game return; the game stays frozen while the menu with pause on is open; audio recovers; the overlay shows on the TV; an unplug moves the game to the panel or returns home cleanly |
| **S9** the plane dump | `modetest -p` (and the connector and CRTC lists) on each family's devices, landscape and portrait, recorded next to table 4.3 | table 4.3 matches; any difference is fixed there before O1's shell is written for that family |

**Gates.** S0, S1, S5 and S9 must pass on the ARC before O1's `wayland` mode is built further. S3a or S3b must pass on the ARC-D. If S2 or S4 fails on a family, section 3.3's remedies are tried in order, and the family keeps Nano's menu throughout; the remaining choice is question Q12. If S0 shows an emulator cannot run under Wayland, it is `kms` by its definition, and that is recorded as a gap row.

## 13. Decisions this needs recorded

This document does not edit `DECISIONS.md`. These entries are for the owner or the orchestrator to record there:

1. **D4 amended.** The home stays bare KMS. Games run under `thimsy-stage`, a per-game compositor, by default from v1. Option D, scoped to games, is the v1 overlay path. Option C (leases) is kept only as a lease-while-hidden remedy that still shows Nano's menu (3.3). D10 is already replaced by A75.
2. **G9-17 revised.** `main_linux` accepts `--overlay` under the stage.
3. **G3a-13 revised.** padd acts on the hotkey: chords, summon, router, emergency. Intercept becomes a lease held by tap connections; the store key becomes a mirror, and a stale key is ignored at start-up.
4. **Plan 5.3's `display: kms | kiosk`** becomes `display: wayland | kms`. Q29's Weston kiosk spike is superseded by S5.
5. **I12 exception.** `thimsy-stage` is written in C11 (wlroots' headers).
6. **I43 extended.** SDL needs its Wayland back end, and RetroArch is built with Wayland, each with a buffer-transform patch for portrait panels.
7. **Plan 5.4 row 566.** The Quick Menu and the button map over a game are v1. The Control Center stays dual-screen-only.
8. **The session's quit combo,** if question Q3 is answered as recommended.
9. **OA-45 amended (the start path).** Every launch goes through `thimsy-session`: home Nano sends a `launch` request and exits; the session starts the stage as `nano` without `uinput`, and forks the game at the stage's request, adding `uinput` only for a definition of kind `port`. The stage and `nano --overlay` never hold `uinput`. B.7 changes with it: `leaveQueued()` no longer forks.
10. **The game's run state.** The stage is its only owner (reasons `menu` and `sleep`, through the cgroup freezer). The session's sleep sequence asks the stage instead of sending `SIGSTOP` and `SIGCONT` itself (`linux/docs/session.md`:192-197).
11. **One cgroup per launch.** The session creates it under `/sys/fs/cgroup/thimsy/`, delegates the game's part to `nano`, and `cgroup.kill` ends a launch. The kernel fragments need cgroup v2 with the freezer.
12. **Real-time priority for the overlay.** `RLIMIT_RTPRIO` 2 for the stage and the overlay, 0 for games, set by the session; it amends OA-27's "no capabilities" only by a resource limit, not a capability.

## 14. Questions for the owner, with recommendations

1. **Q1. Save State and Load State rows in the Quick Menu over a game?** Android has none: save and load are hotkeys only.
   - *Recommended: yes, in v1, shown only when the running emulator's profile has the actions.* They are cheap through the router, and they are the most-wanted in-game actions. A key-driven one closes the menu first (5.5).
2. **Q2. What does hotkey + Start do over a game?** On Android it opens Applications, which Linux does not have.
   - *Recommended: in v1 it opens the Quick Menu. Later (O6) it opens the game list over the running game, for switching games.*
3. **Q3. Quit by a 3 s hotkey hold, not MODE + Start?**
   - *Recommended: yes, as on Android.* The session's MODE + Start combo goes, and MODE + Start becomes Q2's chord. The 3 s hold runs the graceful ladder. It is off while the menu is shown; the 10 s hold there resets the menu and never quits.
4. **Q4. Pause the game under the Quick Menu?** On Android it is not paused.
   - *Recommended: not paused, as on Android.* A family whose O6 check shows stutter while the menu is open gets `overlay.pause=1` as its default. The map never pauses.
5. **Q5. zram on 1 GB devices (S-14)?**
   - *Recommended: 256 MB lz4 on 1 GB devices.* It is decided from S7's numbers.
6. **Q6. Games that cannot run under Wayland** (X11-only ports, some bundled-SDL ports) run without the overlay in v1, with the emulator's own menu and the hotkey actions.
   - *Recommended: accept for v1, and add Xwayland in O7 if S0 shows many ports need it.*
7. **Q7. External pads bypass padd in v1.** So an external pad's guide press also reaches the game, and a live ABXY Swap does not apply to external pads, against the rule that it applies to every pad.
   - *Recommended: accept for v1 and record it on row C-1.* Fixing it means re-emitting external pads through padd, which changes their identity for SDL; that is its own design.
   - **Superseded (owner, OA-69 Q14):** "The behavior of controls need to be identical between android and linux. Make a best attempt now and we will test later." External pads go through padd, so ABXY Swap, the hotkeys and menu blocking apply to every pad. The design is `docs/linux/controls.md`; its section 11 says what is built (written, not compiled) and its section 8 lists the device checks.
8. **Q8. Up to about 0.4 s more per launch for the stage?**
   - *Recommended: accept.* The home's boot time is unchanged.
9. **Q9. A per-game "Overlay off" switch** (runs it in `kms` mode) for anyone who wants the bare path?
   - *Recommended: yes, in Game Settings, default on.* It sits beside the automatic fallback's row, which shows its reason and a reset.
10. **Q10. The overlay on the TV when docked (v1 HDMI Docked mode)?**
    - *Recommended: yes.* It is the same stage, on the HDMI output.
11. **Q11. The two-finger tap over a game (Q-18)?**
    - *Recommended: later.* The ARC and most H700 and RK3326 devices have no touchscreen.
12. **Q12. A family that still misses the latency or battery gate after section 3.3's remedies:** ship it with the measured cost (Nano's menu over every game, a little more latency or current), or hold that family back?
    - *Recommended: ship if it is within one frame and 5 % of current, with the Overlay off switch (Q9) for those who want the bare path; otherwise hold the family and run O7's lease-while-hidden experiment.* It never ships with the emulator's own menu instead of Nano's.

## 15. Sources

- `nano/NanoMenuOverlay.cpp` (17-34, 110-200, 419-702 including 510-525 `pspclock_summon`, 543-555 `SCHED_FIFO`, 653-673 the Quick Menu snap, 713-881, 883-1052, 1054-1147, 1253-1312, 1654-1781)
- `nano/NanoMenu.cpp` (1108-1181, 4103-4140)
- `nano/NanoMenuRender.cpp` (6711-6757, 7603-7615)
- `nano/NanoMenuPS3Menu.cpp` (1877-2113, 7203-7245)
- `nano/NanoMenuButtonMap.cpp` (17-20, 259-300, 393-462)
- `nano/NanoButtonMapReaders.cpp` (1912-1933)
- `nano/NanoOverlayRaise.h` (24-28)
- `patches/thimsy/0001-thimsy.patch` (181095-181924 PhoneWindowManager; 182424-182717 `ThimsyHotkeyController`; 186418-186539 InputDispatcher `drop_input`)
- `nano/platform/linux/` (`main_linux.cpp` 108-139; `Launcher.cpp` 116-133, 233-260, 332-372, 398-416; `ControlKeys.cpp` 71-72; `InputPolicy.cpp` 110-180; `display/DrmBuffersGbm.cpp` 20-25)
- `linux/src/thimsy-padd/src/main.cpp` (226: a stored intercept re-applied at start-up), `src/io/Control.h` (1-11, 28, 55-61), `src/io/Control.cpp` (30, 57: intercept read from the store; no clear on disconnect) and `src/core/Merger.h` (10-15, 85)
- `linux/docs/session.md` (89, 103-110, 184-188, 192-197 sleep)
- `linux/package/retroarch/retroarch.mk` (37-61)
- `linux/configs/fragments/apps-v1.fragment` (23-29)
- `docs/linux/DECISIONS.md` (D4 33-38, D10 70-76, Q4 270, G3a-13 528, G9-17 783, REV4-1 988, G7-input 1015, OA-17 1117, OA-27/28 1141-1142, OA-30 1145, OA-45 1290, OA-66 1414, OA-67 1419-1426, OA-68 1428)
- Linux v6.12 mainline: `drivers/gpu/drm/rockchip/rockchip_vop2_reg.c` (RK3566 windows, Cluster AFBC and rotation), `rockchip_vop_reg.c` (px30 windows; `.afbc` only on rk3399), `rockchip_drm_vop.c` (`vop_plane_atomic_async_check`), `drivers/gpu/drm/sun4i/sun8i_mixer.c` (`sun50i_h616_mixer0_cfg`), `sun8i_ui_layer.c` and `sun8i_vi_layer.c` (plane properties)
- `linux_handheld_plan.md` 5.3 and 5.4
- `docs/linux/FEATURE-GAPS.md` (A75, A78; rows Q-1 to Q-21, C-1)
- `HOTKEYS.md`
