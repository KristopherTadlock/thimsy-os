# The Quick Menu and the button map over a running game on Linux

Date: 2026-11-30. Status: **design only.** Nothing in it has been built or run; builds are paused (OA-36). This is the design that OA-68 names. Claims not checked against code or a source are marked *(guess)*. Line numbers are for the `linux` branch at `c083bbf`.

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

Two of the three judges chose the Stage. This document takes the Stage as its base. It grafts in the Lessor's summon path, its plane table and its cost controls. It also answers the performance judge's objections with explicit gates in Phase 0. If a gate fails on a chip family, the lease path becomes that family's fallback (section 3.3).

---

## 1. The design in one page

```
 boot ──> thimsy-session ──> Nano (home, bare KMS/GBM, DRM master)        unchanged: D4, REV4-1
                                │ launch: commit handshake, releaseForChild, exit
                                v
                         thimsy-stage  (one per game; DRM master while the game runs)
                         ├── wlroots compositor: one output, scene graph, direct scanout
                         ├── child: the game (own process group), a Wayland client
                         │      RetroArch (wayland ctx) · SDL2 apps (DraStic, PPSSPP, ScummVM, ports)
                         ├── child: nano --overlay (parked), a wlr-layer-shell client, OVERLAY layer
                         └── /run/thimsy/stage.sock  (close, pause, RetroArch commands, heartbeat)

 thimsy-padd ── Thimsy Gamepad (uinput) ──> game (evdev)
      │  hotkey chord layer (ported from PhoneWindowManager)
      ├── summon record on the tap (type 0xF5, code 1/2/3) ──> nano --overlay  (wake < 1 ms)
      ├── intercept on at the summon: held buttons released, game's pad silent
      └── hotkey actions ──> stage.sock (RetroArch commands) or keys on "Thimsy Keys"
```

- **Home screen: unchanged.** Nano runs on bare KMS/GBM as DRM master with no compositor, so D4 and the 3 s boot target stay. Nano exits on every launch (REV4-1).
- **Game: under `thimsy-stage`.** This is a small compositor that Thimsy owns, built on wlroots (plan 5.3 option D, scoped to games only).
  - The stage is the DRM master while the game runs.
  - It shows the game as its one fullscreen toplevel. Its buffer goes straight to the primary plane (direct scanout) whenever it can.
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

- **Fallback: `display: kms`.** A game that cannot run as a Wayland client is detected automatically and relaunched under the stage in pass-through mode. Examples are an X11-only port, a static binary that opens `/dev/dri` itself and a port with a bundled SDL that lacks Wayland. In that mode the game is DRM master as today, with no overlay. The hotkey tap then opens the emulator's own menu (D4 option A), and the hold-quit and the hotkey actions still work.

## 2. Why this design

1. **It reaches every game the owner named, with no change inside the game.**
   - Any Wayland client gets the overlay. That includes the closed DraStic binary, PPSSPP, ScummVM, RetroArch and SDL ports.
   - ROCKNIX already runs this light package under Sway on RK3326, RK3566 and H700 *(as the judges cite; Phase 0 check S0 confirms it for Thimsy's builds)*.
   - The lease design needed every game to adopt a lease fd. That meant two library patches and an `LD_PRELOAD` shim, and it could not reach static binaries, bundled SDLs or raw syscalls. Its own write-up admitted that "every game" held only where the lease was taken.
2. **Only one process ever commits to KMS.** So there are no page-flip races, no `EBUSY` dropped frames and no SDL atomic-path freezes. Nano's commits and the game's never contend, because Nano never commits.
3. **Android's process model is kept.** A second Nano process sits over the game, with the same properties, the same `overlayPoll`, `overlayShow` and `overlayHide`, the same `mapOnly` fast path and the same scrim.
   - A crashed overlay is restarted while the game plays on, as Android's rc does.
   - The home stays a bare KMS client, and REV4-1 is not reversed. A resident home Nano is exactly what REV4-1 removed to fix the watchdog and freed-NanoMenu bugs.
4. **Closing is graceful for every SDL program.** An `xdg_toplevel.close` becomes `SDL_QUIT`. RetroArch gets `QUIT` on a pipe. Pausing with `SIGSTOP` is safe, because the stage keeps scanning out the last buffer.
5. **Under the stage the game is never DRM master.** A hung or unkillable game cannot keep the panel: the session can always bring the home back (section 8).
6. **Rotation moves to one place.** On portrait panels the stage applies the output transform, so the SDL3 KMSDRM and RetroArch `drm_ctx.c` rotation patches (plan 5.3's rotation contract, item 3) are needed only for `display: kms` games.

**What it costs, and how this design bounds it.** These are the performance judge's points.

| Cost | Bound |
|---|---|
| One extra process hop per game frame | The stage presents on the client's commit, not on its next frame event (section 7.2). Gate: no extra frame of latency (check S2) |
| A CPU wake-up per frame | Measured as battery against the bare hand-off (check S4). Gate: within 2 % |
| A GPU composite whenever direct scanout misses (always on the ARC-D's portrait panel) | The same blit the game would do for rotation anyway. Measured (check S3); plane offload is a later phase |
| A GPU composite while the menu is open | Present on change, capped at 30 Hz (20 Hz on Mali-G31). Optional pause |
| Memory on 1 GB devices | Budgets in section 7.4 |

## 3. What was rejected, and why

### 3.1 The alternatives

| Option | Verdict | Why |
|---|---|---|
| (A) Hand-off plus each emulator's own menu (D4's v1) | **Rejected as the v1 menu.** Kept as the `display: kms` fallback's behaviour | It is not Nano's Quick Menu or button map. A75 and OA-68 require Nano's |
| (B) An in-process libretro host (`nano --run`) | **Rejected for v1** | It covers libretro cores only, not DraStic, PPSSPP, ScummVM or ports. `LibretroRunner` has no `SET_HW_RENDER`, so GL cores (flycast, mupen64plus_next) would need a real host. On the ARC it needs AFBC on Cluster0, which the GBM back end cannot allocate today |
| (C) Lessor Nano: DRM leases plus Nano's own plane (judged 5.5, 8, 5.5) | **Not v1.** Kept as a later per-family fallback and experiment (3.3) | Coverage depends on every game adopting the lease: patched SDL2 and RetroArch, an `LD_PRELOAD` shim, nothing for static or bundled-SDL binaries. Nano's commits race the game's flips on the shared CRTC. The ARC's only spare plane (Cluster0) is AFBC-only and unproven with Panfrost and GBM. It reverses REV4-1 for a resident Nano. No handheld project ships it |
| Sway or cage as shipped | **Rejected.** Sway serves only as the Phase 0 spike vehicle | cage has no layer-shell. Sway composites on the GPU whenever two surfaces show, has no way to privilege one client, and pulls in foot, bemenu and Xwayland |
| Weston kiosk-shell (plan 5.3's `display: kiosk`, Q29) | **Superseded by the stage** | No `wlr-layer-shell`, so there is no way to stack Nano over the game. The stage covers kiosk's uses (Dolphin, Qt, Vulkan-only paths) as well |
| gamescope (E) | **Rejected on Mali** | Needs Vulkan, which PanVK refuses on Bifrost. Re-evaluated for Qualcomm and Turnip in wave 3, as before |
| A compositor before the home screen | **Rejected** | It costs boot time (D4, decision 5). The stage starts only at a launch |
| A resident home Nano that composites the game (snapshot or GETFB2) | **Rejected** | The game has to be paused, it reverses REV4-1, and it relies on guesses about GEM handle access |

### 3.2 What was taken from the Lessor design

- **Summon delivery.** padd's tap carries a summon record, and padd turns intercept on itself at the summon, so there is no window in which the game sees the next press.
- **External pads.** They are read ungrabbed for chords. On intercept, padd releases their held keys and then grabs them.
- The fallback is detected and cached per emulator, not hand-flagged.
- Present on change; Quick Menu assets kept warm; the map raise that skips the XMB.
- The per-SoC plane table, the plane-picker rules and spikes S1a to S1c, all used for the later plane offload (Phase O7).
- The `nanoplat::OverlayLayer` seam. The SurfaceFlinger implementation wraps today's calls; the Linux one is the layer surface; a `KmsPlaneLayer` can come later.
- A memory budget for 1 GB devices, with zram (S-14) as an owner question.
- One C++ port of `ThimsyHotkeyController`'s drivers, with fake-clock tests.

### 3.3 When the lease path comes back

The Stage is the default everywhere. If Phase 0 shows that a chip family fails the latency or battery gate (checks S2 and S4), that family's default display mode becomes `kms` with the emulator's own menu, and the lease design is spiked for it as Phase O7's experiment. RK3326 is the likely candidate, since its cursor plane can update asynchronously *(guess)*. The overlay seam is built so that a `KmsPlaneLayer` can be added without touching the menu code.

---

## 4. Processes and objects

### 4.1 Who runs what

| Process | User | Lifetime | Owns |
|---|---|---|---|
| `thimsy-session` | root | boot | supervises Nano and the stage; power, volume, lid; sleep; `quit-game` |
| `thimsy-padd` | root | boot | source nodes (grabbed), Thimsy Gamepad and Thimsy Keys (uinput), the tap socket, **the hotkey layer and router (new)** |
| Nano (home) | `nano` (OA-27) | home screen only | DRM master on the home; exits at a launch (REV4-1) |
| **`thimsy-stage`** (new) | `nano` | one per launch | DRM master and the output while a game runs; the game's and the overlay's parent; `/run/thimsy/stage.sock` |
| the game | `nano` | its own process group, `setsid` | its Wayland surface; reads Thimsy Gamepad through evdev |
| **`nano --overlay`** (revived on Linux) | `nano` | started by the stage, respawned on a crash | the layer surface; a tap client |

### 4.2 Keys, sockets and files

| Name | Writer | Reader | Meaning |
|---|---|---|---|
| `sys.thimsy.stage.pid` (new) | Launcher (home Nano) | session | The stage runs; the session's notion of "a game runs" follows it |
| `sys.thimsy.game.pid` | stage (today: Launcher) | session, padd | The game's process-group leader, used for sleep's `SIGSTOP` and for `quit-game` |
| `sys.thimsy.stage.display` (new) | stage | overlay, padd | `wayland` or `kms`, the mode this launch actually runs in |
| `persist.thimsy.display.<def>` (new) | stage | Launcher | The cached fallback (`kms`) for one emulator definition |
| `sys.thimsy.padd.intercept` | padd at a summon; Nano on close | padd | As today (G3a-13) |
| `sys.gammaos.nano.qs_summon`, `show_overlay`, `bmap_dev` | padd (mirrored for visibility) | overlay | Android's names, kept so `overlayPoll` reads them unchanged |
| `sys.thimsy.key.power_long` | session | overlay | A long power press during a game opens Quick Menu > Power |
| `/run/thimsy/padd-tap.sock` | padd | overlay | Every client gets every batch while intercept is on (`Control.h`:7-10); now also summon records |
| `/run/thimsy/stage.sock` (new) | overlay, padd | stage | `SOCK_SEQPACKET`; peer credentials checked against uid `nano` or root. Verbs: `close`, `pause`, `resume`, `ra <COMMAND>`, `heartbeat`, `status` |

**The summon record.** A `TapRecord` (`Control.h`:55-61) with `type = 0xF5` (above `EV_MAX`, so it is never a real event), `code` 1 (Quick Menu), 2 (hotkey + Start, see question Q2) or 3 (button map), and `value` a sequence number. It is sent alone in a batch ending with `SYN_REPORT`, right after the intercept switch's own batch. `LinuxInputPolicy::readTap` passes type `0xF5` to the overlay's summon handler instead of `pollInput`.

**Wayland privilege.** The stage filters globals (`wl_display_set_global_filter`), so only the client whose `SO_PEERCRED` pid is the overlay it started can bind `zwlr_layer_shell_v1`. The game sees xdg-shell, `linux-dmabuf` v4 with scanout feedback, viewporter and presentation-time only. No private Wayland protocol is needed: control goes through `stage.sock`.

### 4.3 KMS objects per chip family

The stage owns every object of the output it drives. No other process commits.

| Family | CRTC, connector, primary | Overlay hidden | Spare plane for the later offload (O7) |
|---|---|---|---|
| RK3566 ARC-D (portrait 480x640, transform 90) | VP1, DSI-1, Esmart0 (linear, no rotation) | GPU composite with rotation, every game frame | Cluster0: AFBC only, ROTATE_90/270 with a 64-pixel AFBC stride. It could later take the rotated game itself |
| RK3566 landscape devices (ARC-S if its panel is landscape *(to check)*) | VP1, DSI, Esmart0 | direct scanout of a linear XRGB/ARGB buffer | Cluster0 (AFBC) |
| H700 (640x480 class) | the CRTC, the panel, UI0 | direct scanout | UI1 or UI2: linear ARGB with zpos; straight or premultiplied alpha untested |
| RK3326 | vopb (never vopl), DSI, win0 | direct scanout, or a composite on portrait panels | win2, a linear cursor plane. win1 is AFBC-only under ROCKNIX patch 039 |
| Snapdragon (later) | DPU | direct scanout | any DPU overlay plane |
| ARC HDMI, docked (v1, owner question 14) | VP0, HDMI-A-1, Smart0 | direct scanout at the TV's mode | none |

The stage drives one output, the one Nano was on (the panel, or HDMI when docked). Mirroring is out of scope (D-2). The scanout tranche of the dmabuf feedback lists the primary plane's formats with `LINEAR` first, so Mesa allocates scanout-capable buffers *(guess: Panfrost honours the tranche for EGL window surfaces)*.

### 4.4 Lifecycle

**Launch**

1. Home Nano's `LinuxLauncher` builds the argv from the emulator definition's `launch.linux` block (plan 6.4) and reads `display`: the definition's value, then `persist.thimsy.display.<def>`, then `wayland`.
2. It runs `thimsy-stage --display wayland|kms --def <id> --output <connector> --rotation <deg> -- <argv>`. That is `releaseForChild`, then fork, exec and `setsid`, as `start()` does today (`Launcher.cpp`:332-372). It writes `sys.thimsy.stage.pid` and exits (REV4-1).
3. The stage:
   - sets `PR_SET_CHILD_SUBREAPER`, so a port's helper processes (gptokeyb, launch scripts) stay its children;
   - in `wayland` mode, opens the card through libseat's builtin backend (`SEATD_VTBOUND=0`) and becomes master as the first opener. That needs no `CAP_SYS_ADMIN`, which fits OA-27. It creates `$XDG_RUNTIME_DIR/wayland-thimsy`;
   - forks the game into its own process group, with `WAYLAND_DISPLAY`, `SDL_VIDEODRIVER=wayland`, `SDL_JOYSTICK_HIDAPI=0` and the definition's environment. For RetroArch, stdin is a pipe whose write end the stage keeps;
   - writes `sys.thimsy.game.pid` and `sys.thimsy.stage.display`;
   - in `wayland` mode, forks `nano --overlay` once the game has been started. The overlay starts parked: no XMB is built, and it waits in `poll()` on the tap, `stage.sock` and the store watch.

**Run**

- With the overlay hidden, the game's buffer is scanned out directly where it can be, or composited (rotation) where not.
- The stage wakes on each game commit, and on input from libinput (keyboard and touch only; pads go to the game through evdev).

**Summon**

1. padd sees the chord, turns intercept on (held outputs released, axes centred, in one batch), writes the mirror keys and sends the summon record.
2. The overlay wakes in under 1 ms and runs `overlayShow`.
3. On its first frame the overlay maps its layer surface (`keyboard_interactivity = exclusive`, anchored on all edges, `exclusive_zone = -1`).
4. The stage moves keyboard and touch focus to it. The game gets `wl_keyboard.leave`, so SDL releases its keys.

**Close the menu**

1. The overlay unmaps its surface (attaches a null buffer: `overlayHide`'s `t.hide()`).
2. The stage gives focus back to the game.
3. The overlay calls `silenceGamePad(false)`. Merger suppresses any input held at the switch until it is released (`Merger.h`:10-15). This replaces Android's `drop_fence_ns`.
4. The render list is back to one surface, so direct scanout resumes on the next commit.

**Game exit**

1. The process group empties, or the main pid exits and the stage kills what remains of the group.
2. The stage tells the overlay to quit (`SIGTERM`, then `SIGKILL` after 1 s), destroys its output and closes the card. Master is free.
3. The stage exits 0. The session sees `sys.thimsy.stage.pid` end and restarts home Nano, as it does today when a game ends (`linux/docs/session.md`:103-104).

**Fallback** (in `wayland` mode)

- The trigger is either of:
  - no `xdg_toplevel` mapped within 10 s while the game is alive (the definition can set `first_frame_timeout_s`);
  - the game exited with a non-zero status within 5 s without ever mapping one.
- Then the stage:
  1. kills the group;
  2. writes `persist.thimsy.display.<def>=kms`;
  3. closes the card;
  4. re-runs the same argv in `kms` mode, once per launch.
- In `kms` mode the stage opens nothing: the game becomes master as in today's hand-off. The stage still supervises it, holds the RetroArch pipe and serves `stage.sock`. No overlay process is started. Clearing the cache is a row in Game Settings (Phase O5).

---

## 5. The input path

### 5.1 Normal play

- The built-in pad goes from the source nodes through padd (grabbed and merged) to Thimsy Gamepad, which the game reads through evdev: SDL's joystick layer, RetroArch's `udev` joypad driver.
- External pads go from the kernel HID drivers straight to the game, with `SDL_JOYSTICK_HIDAPI=0` so no game reads `hidraw` behind padd.
- Keyboard events, including keys padd emits on Thimsy Keys, are read by the stage through libinput and sent to the focused surface as `wl_keyboard`. In `kms` mode the game reads keyboards through evdev itself.
- Touch is read by the stage through libinput, rotated by the output transform, and sent to the surface under the point.
- **The hotkey button never reaches the game while a stage runs.** padd withholds `pad.hotkey.button` (BTN_MODE on the ARC, A83) from Thimsy Gamepad while `sys.thimsy.stage.pid` is set, as Android's PhoneWindowManager never passes the Anbernic key to an app. On the home, MODE reaches Nano as today. A button used in a chord is withheld too.

### 5.2 The chord table (padd's hotkey layer)

The layer is ported from the PhoneWindowManager behaviour in `patches/thimsy/0001-thimsy.patch`:181808-181924, with the same timings. "Hotkey" means the device's `pad.hotkey.button`. On a device without one, Start + Select stands in, as on Android.

| Gesture (while a game runs) | Android | Linux | v1 |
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
| Hotkey held 10 s while the menu is shown | emergency recovery | padd drops intercept and sends `overlay-reset` to the stage (section 8) | yes |

**The router.** One C++ port of `ThimsyHotkeyController`'s drivers (patch :182424-182717):

- `key` (a tap on Thimsy Keys, held 100 ms), `key_hold` and `key_toggle`;
- `retroarch_cmd` (sent to the stage, which writes it to RetroArch's stdin);
- `exit` (the stage's `close`), `force_stop` (the session's `quit-game`) and `none`;
- the `then` fallback after `timeout_ms`.

Profiles are the same JSON files (`HOTKEYS.md`), with Linux targets. Provisioning writes the matching binds into each emulator's config at launch (NanoHotkeys, with Linux paths).

### 5.3 While the menu is open

- The pad is silent to the game. padd sends its batches on the tap, and the overlay's `pollInput` reads them (G7-input's open gap).
- Keyboard and touch go to the overlay through the stage's focus.
- **External pads.** padd reads them ungrabbed all the time, for chords. On intercept it writes a release for every key it saw held into the device node, then `EVIOCGRAB`s it. It ungrabs on close. Whether an evdev write reaches the game as a release is a guess (check S6). Without it, a button held on an external pad at the summon stays held in the game. v1 limit: an external pad's guide press that opens the menu is also seen by the game.
- The overlay drains its fds at show (`NanoMenuOverlay.cpp`:569-577), so the summon press does not act in the menu. Merger already suppresses inputs held across the switch.

### 5.4 After close

- Back or the hotkey at the top level resumes (`overlayResume`).
- The overlay calls `silenceGamePad(false)`. Held inputs stay suppressed until they are released.
- Focus goes back to the game.
- **Q4's pass rule applies:** held buttons released within one frame, and one built-in pad visible over 20 launches.

---

## 6. Each emulator in the light package

| Emulator | Under the stage | Close (graceful step) | Save / Load (router) | Own menu (`kms` mode) | Button map reader | Risks to check |
|---|---|---|---|---|---|---|
| **RetroArch 1.22.2 and its cores** (fceumm, snes9x, sameboy, mgba, genesis_plus_gx, picodrive, pcsx_rearmed, mupen64plus_next, libretro-flycast, mame2003_plus, FBNeo, ...) | Wayland EGL context. The recipe enables Wayland, which `retroarch.mk`:51 disables today; KMS stays for `kms` mode. Input: `wayland` keyboard, `udev` joypad | `QUIT` on stdin (`stdin_cmd_enable=true`), wait 3 s | `SAVE_STATE` / `LOAD_STATE` on stdin; fast forward and rewind as held keyboard binds | `MENU_TOGGLE` | RetroArch reader at `/storage/.config/retroarch/retroarch.cfg`, plus remaps and overrides under it | Frame pacing of `wayland_ctx` on Mali (S2). `HAVE_STDIN_CMD` in this build *(to check)*; if absent, network commands bound to loopback by a patch (`HOTKEYS.md`:107). `--appendconfig` (plan 6.4) |
| **DraStic** (closed SDL2 binary, aarch64) | the system libSDL2 with Wayland, through `LD_LIBRARY_PATH` if it bundles its own | its exit key, provisioned in `drastic.cfg`, then `xdg close` | keys provisioned in `drastic.cfg`'s controls, emitted on Thimsy Keys | its menu key | **new** Linux reader for `drastic.cfg` (the Android one reads shared_prefs XML) | Whether it links the system SDL2 and runs on Wayland (S0). Its behaviour on `SDL_QUIT` and `SIGTERM` (save data flushed?). Not packaged yet |
| **PPSSPP 1.20.4** (PPSSPPSDL, GLES) | SDL2 Wayland | `xdg close`, which becomes `SDL_QUIT` (PPSSPP saves its settings) | keys in `controls.ini` | Esc, the pause menu | PPSSPP reader moved to the Linux memstick path from the definition | SDL2 Wayland fullscreen sizing; Buildroot's SDL2 needs Wayland enabled (it has KMSDRM and GLES only, `apps-v1.fragment`:23-29) |
| **flycast** (light: the libretro core; a standalone only if packaged) | core: as RetroArch. Standalone: SDL2 Wayland | as its host | as its host | as its host | RetroArch's reader, or Flycast's (Linux path) | GL core under `wayland_ctx` (S2) |
| **ScummVM 2026.3.0** (SDL2, GLES2) | SDL2 Wayland | `xdg close` (provision `confirm_exit=false`) | no Save / Load rows (engine-dependent); the GMM key | the GMM key (Ctrl+F5) | ScummVM reader for `scummvm.ini` keymaps (Linux path) | none beyond SDL2 Wayland |
| **PortMaster ports** | SDL2 Wayland where the port's SDL has it; `gptokeyb` keeps turning the pad into keys and sees nothing while intercept is on | `xdg close`, then the ladder (`SIGTERM` to the group) | none, unless the port's `.gptk` maps one | none | **new** `.gptk` reader | Bundled SDLs without Wayland, X11-only ports and `westonpack` ports go to `kms` by the automatic fallback *(guess for `westonpack`: nested Weston as a Wayland client)*. 32-bit ports need armhf Mesa and SDL |

Rules shared by all:

- The game keeps running under the menu (the Android default).
- `persist.gammaos.nano.overlay.pause=1` pauses: `PAUSE_TOGGLE` for RetroArch, and the stage's `pause` (`SIGSTOP` of the group, with `SIGCONT` guaranteed on close and on overlay death) for the rest. The stage keeps the last buffer on screen.

---

## 7. Frame cost and latency

### 7.1 Targets (each measured in Phase 0 or in the phase named)

| Measure | Target | Check |
|---|---|---|
| Added input-to-photon latency, overlay hidden, against the bare `kms` hand-off on the same game | no extra frame; median under 1 ms | S2 |
| Battery, overlay hidden, 10 minutes of the same game, against `kms` | within 2 % of the current drawn | S4 |
| GPU time of the rotation composite on the ARC-D (G52), per frame | under 1 ms *(guess: 0.3 to 0.8 ms)*; game fps unchanged for PPSSPP, flycast and N64 | S3 |
| Summon to first visible frame, button map (no XMB) | under 50 ms | O2 and O3 |
| Summon to first visible frame, Quick Menu, warm | under 100 ms | O3 |
| Summon to first visible frame, Quick Menu, first open within 10 s of a launch | under 250 ms | O3 |
| Close to game input restored | the same batch; the picture within one frame | O3 |
| Launch: extra time to the game's first frame from the stage | under 400 ms *(guess: 0.3 to 1 s, plan 5.3)* | S5 |
| Return to the home after a game | the stage's exit under 200 ms, then Nano's cold start as today | O1 |
| Game fps while the menu is open and idle | unchanged on RK3566; at most 10 % lower on G31 | O6 |

### 7.2 How the stage keeps the hidden overlay cheap

- **Present on commit.** When the game commits a buffer and nothing else on the output has changed, the stage commits the output at once (a non-blocking page flip), instead of waiting for its next frame event. If a flip is already pending, the newest buffer replaces the queued one (mailbox) and is committed on the flip event. Frame callbacks are sent at flip completion.
  - The game's buffer then reaches the screen at the same vblank it would by flipping itself.
  - This is the stage's main difference from tinywl and Sway, and the subject of check S2.
- **Direct scanout first.** The stage prefers direct scanout through `wlr_scene`'s check. Its dmabuf feedback asks for linear buffers in the primary plane's formats. A miss is logged once per game with its reason (format, size, transform), so it can be fixed per emulator.
- **Nothing else wakes.** The parked overlay sleeps in `poll()`, and the stage has no timers while the overlay is hidden. The heartbeat (section 8) runs only while the menu is shown.

### 7.3 While the menu is shown

- The stage composites the game plus the overlay's ARGB surface with GLES on every game frame. The cost is two full-screen textured quads.
- The overlay renders only when its picture changes. That is capped at 30 Hz over a live game (20 Hz on Mali-G31) and 60 Hz when paused.
- The scrim wave is baked once and frozen (`setScrimWaveFreeze`). The normal-map and animated passes are skipped while over a game.
- The map-only raise never builds the XMB (`mapOnly`, `NanoMenuOverlay.cpp`:532, 602-606).
- Later (O7): plane offload. The menu goes on the spare plane (4.3) through `wlr_output_layer` or libliftoff. The game then stays on direct scanout while the menu is open, and nothing is composited.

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

1. **The overlay itself.** Back, or the hotkey at the top level, resumes (`overlayResume`).
2. **The stage's heartbeat.** While the layer surface is mapped, the overlay sends `heartbeat` on `stage.sock` every 500 ms. If 2 s pass without one, the stage:
   - disables the surface's scene node (the menu disappears);
   - gives focus back to the game;
   - writes `sys.thimsy.padd.intercept=0`;
   - sends `SIGCONT` to the game's group;
   - kills the overlay and respawns it parked.
3. **padd.** Intercept is cleared when the last tap client disconnects (as InputDispatcher's self-heal clears `drop_input`). Holding the hotkey for 10 s while intercept is on forces intercept off and sends `overlay-reset` to the stage.
4. **The session.** If the stage dies, the session kills the game group (`SIGTERM`, then `SIGKILL` after 3 s) and restarts the home. The card is free, because the stage's file closed.

| Failure | What happens | Recovery |
|---|---|---|
| **Game hangs** (no frames, ignores input) | The overlay still shows: the stage composites over the last buffer | Close Current App, or the 3 s hold, runs the ladder (below). The game is not DRM master, so it cannot keep the panel |
| **Game ignores the graceful close** | — | The ladder: `QUIT` on stdin or `xdg close` (plus a provisioned exit key) → wait 3 s → the session's `quit-game` (`SIGCONT`, `SIGTERM`, `SIGKILL` 3 s later). On Android this is `overlayCloseRunningApp`'s 10 s with re-sends |
| **Game is unkillable** (uninterruptible sleep, a GPU hang) | `SIGKILL` does not reap it | After 10 s the stage gives up waiting and exits. The session restarts the home, which can take the panel because the game was never master. The leftover process is logged |
| **Game crashes** | The group empties | The stage exits and the home comes back, as today |
| **Game spawns helpers** (gptokeyb, scripts) | They are reparented to the stage (subreaper) | They are killed with the group when the main pid exits |
| **Overlay crashes while hidden** | The game is unaffected | Respawned parked after 1 s, 2 s, 4 s; after 5 crashes in a minute, not respawned. The hotkey tap then opens the emulator's own menu, as in `kms` mode |
| **Overlay crashes while shown** | The layer surface is destroyed and its tap connection closes | The stage gives focus back and padd clears intercept at once. Then it is respawned as above. If the pause option was on, the stage sends `SIGCONT` |
| **Overlay hangs while shown** | No heartbeat | Guard 2, within 2 s |
| **padd crashes while intercept is on** | The game gets no pad input; the overlay loses the tap | The session restarts padd; `create()` clears a stale intercept. The overlay hides itself if the tap is gone for more than 1 s |
| **Stage crashes** | The game loses its display (Wayland disconnect; SDL and RetroArch exit) | Guard 4. Unsaved game data is lost, so RetroArch's SRAM autosave interval is provisioned (10 s) |
| **The game never maps a toplevel** | — | The fallback (4.4): kill, cache `kms`, re-run once |
| **Sleep with the menu open** | The session stops the game's group as today; the stage and the overlay idle while the panel is off | On wake the menu is still open, and the stage re-commits the output |
| **A game changes its size or mode** | — | The stage keeps the output mode; the game is told the fullscreen size and is scaled by viewporter, or composited if needed |
| **HDMI is plugged in or out during a game** | — | v1: the stage keeps its output. Hot-switching is not designed. The next launch picks the right connector, as Nano does |

---

## 9. The Quick Menu and the button map over a game

### 9.1 The Quick Menu (`buildQuickMenuItems`, `NanoMenuPS3Menu.cpp`:1877-1914)

| Android row | Over a game on Linux | v1 | Gap row |
|---|---|---|---|
| Kiosk Mode | follows S-8 (its target, Applications, is n/a) | as S-8 | S-8 |
| Power: Restart, Power Off | the session's `reboot` / `poweroff`; the game is closed first (ladder) | **yes** | Q-2 |
| Power: Recovery, Safe Mode, Boot Android | hidden by Cap | — | Y rows |
| Resume Audio Player | follows the music player | later | Q-11, M-2 |
| **Close Current App** | the ladder, through the stage | **yes** | Q-4 |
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
| Controller > ABXY Swap, DPAD/Analog Swap, sensitivity, invert | padd applies them live, so the game feels them at once | as C-1, C-2 | C-1, C-2 |
| **Save State, Load State** (new on Linux) | shown when the running emulator's profile has the action | **yes, if the owner agrees** (Q1) | Q-12 |
| **Button Map** (opens the map from the Quick Menu, as `bmapChordKey` does) | yes | **yes** | Q-9 |

Behaviour kept from Android:

- The scrim is `RGBA(0,0,0,dim)` with `persist.gammaos.nano.overlay.dim`, default 0.90, over the live game. The overlay never reads the game's buffer.
- The Quick Menu category is snapped to with a clean stack.
- Back or the hotkey at the top level resumes.
- `fixedperf` is on while shown (the `hook:fixedperf-on` control key already routes it).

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
| **`thimsy-stage`** (new, `linux/src/thimsy-stage/`, MIT) | It is written in **C11**, not C++17 (I12). The reason: wlroots' headers use C99 array parameters (`[static N]`) that C++ does not accept *(guess, to confirm against the packaged version)*. Its parts: a pure core (`core/`: the close ladder, respawn back-off, fallback rules, heartbeat watchdog, focus policy; clock and I/O injected) and a thin wlroots shell. The shell covers the scene graph, xdg-shell with every toplevel forced fullscreen at output size, layer-shell with the global filter, `linux-dmabuf` v4 feedback, viewporter, presentation-time, libinput keyboard and touch, present-on-commit, and `kms` pass-through mode. About 1.5k to 2.5k lines *(guess)* |
| **Buildroot** | wlroots, wayland, wayland-protocols, libinput, seatd (libseat builtin backend) and libxkbcommon. SDL2 with Wayland (plus libdecor off). RetroArch with `--enable-wayland`. The DraStic package (OA-67) and its `drastic.cfg` provisioning |
| **Nano** | The `nanoplat::OverlayLayer` seam (`available`, `create`, `show`, `hide`, `setOpaque`, `present`). The firmware implementation wraps today's SurfaceFlinger calls (`NanoMenu.cpp`:1108-1181, the show and hide transactions, the deferred `t.show()` at `NanoMenuRender.cpp`:7603-7615), with no Android behaviour change. The Linux `LayerShellLayer` lives in `nano/platform/linux/display/DisplayWayland.cpp`: EGL on `wl_egl_window`, with an alpha config. `main_linux.cpp` accepts `--overlay` when `THIMSY_STAGE_SOCK` and `WAYLAND_DISPLAY` are set (revises G9-17). `Cap::OverlayApps` is true in the overlay process. `ControlKeys` accepts `qs_summon` and `show_overlay` there. `readTap` feeds `pollInput` and summon records. `NanoMenuOverlay.cpp`'s shell calls go behind the seam: the foreground app comes from the launch keys, force-stop becomes the stage's `close`, pause becomes the stage's `pause`, `overlay_esc` and `qr_send_esc` become the ladder, and `fixedperf` is the existing hook. The readers get Linux paths. NanoHotkeys provisioning gets Linux targets |
| **`thimsy-padd`** | The hotkey layer and router (5.2), summon records, MODE withheld while a stage runs, external pads read for chords and grabbed during intercept, the 10 s emergency. This revises G3a-13 ("padd does not act on the hotkey") |
| **`thimsy-session`** | Watches `sys.thimsy.stage.pid` as "a game runs". The MODE + Start quit combo leaves `KeyMachine` (it moves to padd's hold-quit; question Q3). `power_long` is sent while the overlay runs. A new `overlay-reset` passes from padd to the stage. `linux/docs/session.md` gets these rows |
| **Emulator definitions** (`user_emulators_plan.md`, plan 6.4) | `launch.linux` gets `display: wayland | kms` (default `wayland`; replaces plan 5.3's `kms | kiosk`), `first_frame_timeout_s`, `close` (the graceful step), and the hotkey profile id |
| **Launcher** | `argvFor` wraps the argv in `thimsy-stage` and reads the definition. `startAndLeave` writes `sys.thimsy.stage.pid` |

---

## 11. Build phases and tests

The v1 bar is phases O0 to O5 on the ARC. O6 comes with each later family's wave; O7 comes after v1.

| Phase | Work | Unit tests (host, no GPU) | Host integration | Device exit check |
|---|---|---|---|---|
| **O0** Phase 0 checks (section 12) and this document | — | — | — | the gates in section 12 |
| **O1** the stage, pass-through first | `kms` mode: supervisor, subreaper, `stage.sock`, the close ladder, the RetroArch stdin pipe, the session watching the stage. Then `wayland` mode: the compositor, present-on-commit, direct scanout, the fallback and its cache | stage core with a fake clock: ladder timings; respawn back-off; fallback triggers (no toplevel at 10 s; early non-zero exit at 5 s; one retry only); heartbeat watchdog; focus policy | the real stage on wlroots' headless backend (`WLR_BACKENDS=headless`, pixman renderer) with a test client that draws a pattern; a client that ignores `close`; one that never maps; real fork, exec and process groups with `sleep` stand-ins; the session's fake-hardware E2E with a stage pid | 50 launches and returns on the ARC through the stage with RetroArch and PPSSPP; no leaked fds; S2 and S4 within target |
| **O2** Nano overlay presenter | `OverlayLayer` seam (Android implementation first, no behaviour change); `DisplayWayland`; `main_linux --overlay`; Cap and ControlKeys; parked start | `FakeOverlayLayer` records show, hide and present. `overlayShow` and `overlayHide` on Linux call `silenceGamePad`, drain, and run the `fixedperf` hook. ControlKeys accepts summons only with the Cap | headless stage plus `nano --overlay` (host platform, Mesa llvmpipe EGL): a debug store write of `qs_summon=1` maps the surface within 3 frames; a frame dump matches the golden scrim and Quick Menu; unmap restores the single-surface list | the Quick Menu and the map over RetroArch on the ARC, from a debug store write |
| **O3** input and summoning | padd's hotkey layer, summon records, router, external pads; session changes; Nano reads the tap | padd chord machine with a fake clock: a tap under 3 s gives summon 1; a tap after a chord gives nothing; a 3 s hold gives quit; hotkey + South by position under ABXY Swap gives summon 3 with `bmap_dev`; hotkey + R1 routes `save_state`; MODE is withheld only while a stage runs; the summon record follows the intercept batch; the 10 s emergency. Router: each driver, plus the `then` fallback. Q4: held buttons released in the same batch | `padd-replay` goldens with summon records; a tap client sees summon then batches; the full chain headless: replayed chord, then overlay mapped, then close, then input back | Android's summon matrix on the ARC (tap, map, hold-quit, Power long, emergency); Q4 over 20 launches; an external pad (S6) |
| **O4** the light package under the stage | RetroArch Wayland plus `retroarch.cfg` provisioning (`stdin_cmd_enable`, binds, SRAM autosave, `--appendconfig`); SDL2 Wayland; DraStic packaged; PPSSPP, ScummVM, ports; definitions' `display`; hotkey provisioning | provisioning writers against fixture configs (golden files) | — | the Quick Menu and the map over RetroArch (a GLES core and a GL core: flycast, mupen64plus_next), DraStic, PPSSPP, ScummVM and three PortMaster ports; one forced `kms` fallback |
| **O5** Quick Menu actions and the map on Linux | Close Current App, Save and Load rows (if Q1 is yes), pause option, Linux readers, clearing the display cache in Game Settings | readers parse Linux fixtures (`retroarch.cfg`, `controls.ini`, `drastic.cfg`, `scummvm.ini`, `.gptk`); row visibility by Cap and profile | headless: Close Current App drives the ladder against a fake game | every row in 9.1 behaves as specified over each O4 emulator; 1 GB memory budget on an ARC-S (7.4) |
| **O6** H700 and RK3326 | per-family checks; the 20 Hz cap on G31; game switching over a game (Q2) if wanted | — | — | the O4 matrix on one H700 and one RK3326 device; S2, S3 and S4 per family |
| **O7** later | plane offload through `wlr_output_layer` or libliftoff (Lessor spikes S1a to S1c); Xwayland for X11 ports; the lease path for a family that failed S2 or S4; a volume and brightness HUD over a game; HDMI mirroring | — | — | — |

The host integration tests need wlroots, Mesa and the Wayland libraries on the build host. Until the WSL distro has them (G10), these steps are "written, not compiled", as IMPLEMENTATION section G describes.

## 12. Phase 0 device checks

These run on the ARC first, on Thimsy's own build once builds resume. **S0 can run earlier on a ROCKNIX card**, which already has Sway and the same emulators, to check coverage before any Thimsy build. No check touches the eMMC.

| Check | What | Pass |
|---|---|---|
| **S0** coverage | Each light-package emulator runs as a Wayland client under a configured Sway, then under the stage: RetroArch (a GLES core and flycast), DraStic, PPSSPP, ScummVM, five PortMaster ports. Record each one's SDL, Wayland support, close behaviour (`xdg close`, `SIGTERM`) and save flushing | every v1 emulator maps a toplevel and closes cleanly; ports that don't are listed for `kms` |
| **S1** layer-shell overlay | A test client on the OVERLAY layer over a live game, toggled every 500 ms, animated at 30 Hz | no tearing, no game stall, focus moves both ways |
| **S2** latency and pacing | Presentation-time timestamps from the stage and the game, plus an input-to-photon rig (an LED driven by a GPIO key press, filmed at 240 fps) against `kms` mode, for RetroArch and PPSSPP | no extra frame; median under 1 ms; no new stutter (frame-time variance) |
| **S3** the rotation composite on the ARC-D | GPU time per frame and game fps for PPSSPP, flycast and N64 under the stage against `kms` with the in-game rotation | under 1 ms; fps unchanged |
| **S4** battery | Current drawn over 10 minutes of the same game, overlay hidden, against `kms` | within 2 % |
| **S5** start-up and the seat | libseat builtin as user `nano` with `SEATD_VTBOUND=0`; libinput enumerating under libudev-zero; the stage's time to the game's first frame; whether wlroots' first commit blanks the panel | runs non-root; under 400 ms; no visible blank, or one frame at most |
| **S6** input | Q4 (held buttons released within one frame, 20 launches); the summon chord timing; an external pad's release-then-grab, with SDL HIDAPI on and off | Q4 passes; an external pad's held button is released in the game |
| **S7** memory | RSS of the stage and the parked overlay on a 1 GB ARC-S, with PPSSPP and flycast running, with and without zram | within 7.4's budgets; no OOM kill |
| **S8** sleep and HDMI | Sleep and wake with the menu open and closed; a docked launch on HDMI | the menu and the game return; the overlay shows on the TV |

**Gates.** S0, S1 and S5 must pass on the ARC before O1's `wayland` mode is built further. If S2 or S4 fails on a family, that family defaults to `kms` with the emulator's own menu, and O7's lease experiment is scheduled for it (3.3). If S0 shows an emulator cannot run under Wayland, it is `kms` by its definition, and that is recorded as a gap row.

## 13. Decisions this needs recorded

This document does not edit `DECISIONS.md`. These entries are for the owner or the orchestrator to record there:

1. **D4 amended.** The home stays bare KMS. Games run under `thimsy-stage`, a per-game compositor, by default from v1. Option C (leases) is a later per-family fallback. Option D, scoped to games, is the v1 overlay path. D10 is already replaced by A75.
2. **G9-17 revised.** `main_linux` accepts `--overlay` under the stage.
3. **G3a-13 revised.** padd acts on the hotkey: chords, summon, router, emergency.
4. **Plan 5.3's `display: kms | kiosk`** becomes `display: wayland | kms`. Q29's Weston kiosk spike is superseded by S5.
5. **I12 exception.** `thimsy-stage` is written in C11 (wlroots' headers).
6. **I43 extended.** SDL needs its Wayland back end, and RetroArch is built with Wayland.
7. **Plan 5.4 row 566.** The Quick Menu and the button map over a game are v1. The Control Center stays dual-screen-only.
8. **The session's quit combo,** if question Q3 is answered as recommended.

## 14. Questions for the owner, with recommendations

1. **Q1. Save State and Load State rows in the Quick Menu over a game?** Android has none: save and load are hotkeys only.
   - *Recommended: yes, in v1, shown only when the running emulator's profile has the actions.* They are cheap through the router, and they are the most-wanted in-game actions.
2. **Q2. What does hotkey + Start do over a game?** On Android it opens Applications, which Linux does not have.
   - *Recommended: in v1 it opens the Quick Menu. Later (O6) it opens the game list over the running game, for switching games.*
3. **Q3. Quit by a 3 s hotkey hold, not MODE + Start?**
   - *Recommended: yes, as on Android.* The session's MODE + Start combo goes, and MODE + Start becomes Q2's chord. The 3 s hold runs the graceful ladder.
4. **Q4. Pause the game under the Quick Menu?** On Android it is not paused.
   - *Recommended: not paused, as on Android.* A family whose O6 check shows stutter while the menu is open gets `overlay.pause=1` as its default. The map never pauses.
5. **Q5. zram on 1 GB devices (S-14)?**
   - *Recommended: 256 MB lz4 on 1 GB devices.* It is decided from S7's numbers.
6. **Q6. Games that cannot run under Wayland** (X11-only ports, some bundled-SDL ports) run without the overlay in v1, with the emulator's own menu and the hotkey actions.
   - *Recommended: accept for v1, and add Xwayland in O7 if S0 shows many ports need it.*
7. **Q7. An external pad's guide press also reaches the game in v1.**
   - *Recommended: accept.* Fixing it means re-emitting external pads through padd, which changes their identity for SDL.
8. **Q8. Up to about 0.4 s more per launch for the stage?**
   - *Recommended: accept.* The home's boot time is unchanged.
9. **Q9. A per-game "Overlay off" switch** (runs it in `kms` mode) for anyone who wants the bare path?
   - *Recommended: yes, in Game Settings, default on.* It is the same field as the fallback cache.
10. **Q10. The overlay on the TV when docked (v1 HDMI Docked mode)?**
    - *Recommended: yes.* It is the same stage, on the HDMI output.
11. **Q11. The two-finger tap over a game (Q-18)?**
    - *Recommended: later.* The ARC and most H700 and RK3326 devices have no touchscreen.

## 15. Sources

- `nano/NanoMenuOverlay.cpp` (17-34, 110-200, 419-702, 713-881, 883-1052, 1054-1147, 1253-1312, 1654-1781)
- `nano/NanoMenu.cpp` (1108-1181, 4103-4140)
- `nano/NanoMenuRender.cpp` (6711-6757, 7603-7615)
- `nano/NanoMenuPS3Menu.cpp` (1877-2113, 7203-7245)
- `nano/NanoMenuButtonMap.cpp` (17-20, 259-300, 393-462)
- `nano/NanoButtonMapReaders.cpp` (1912-1933)
- `nano/NanoOverlayRaise.h` (24-28)
- `patches/thimsy/0001-thimsy.patch` (181095-181924 PhoneWindowManager; 182424-182717 `ThimsyHotkeyController`; 186418-186539 InputDispatcher `drop_input`)
- `nano/platform/linux/` (`main_linux.cpp` 108-139; `Launcher.cpp` 116-133, 233-260, 332-372, 398-416; `ControlKeys.cpp` 71-72; `InputPolicy.cpp` 110-180; `display/DrmBuffersGbm.cpp` 20-25)
- `linux/src/thimsy-padd/src/io/Control.h` (1-11, 55-61) and `src/core/Merger.h` (10-15, 85)
- `linux/docs/session.md` (89, 103-110, 184-188)
- `linux/package/retroarch/retroarch.mk` (37-61)
- `linux/configs/fragments/apps-v1.fragment` (23-29)
- `docs/linux/DECISIONS.md` (D4 33-38, D10 70-76, Q4 270, G3a-13 528, G9-17 783, REV4-1 988, G7-input 1015, OA-17 1117, OA-27/28 1141-1142, OA-66 1414, OA-67 1419-1426, OA-68 1428)
- `linux_handheld_plan.md` 5.3 and 5.4
- `docs/linux/FEATURE-GAPS.md` (A75; rows Q-1 to Q-21)
- `HOTKEYS.md`
