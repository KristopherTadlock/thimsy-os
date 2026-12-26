# The screen's colour, DC dimming and the refresh lock on Linux

DISPLAY-2 of the catch-up plan (`docs/linux/DECISIONS.md` CU-DISPLAY-2; FEATURE-GAPS D-3,
S-2/nightlight, S-1/kms-colour, S-25b, S-25h). Written, uncompiled (OA-36). This document is the
contract between Nano's Linux display (`nano/platform/linux/display/Display.cpp`), Nano's Linux
`Power`, the plane hook (`libthimsy-plane`, PLANE-DISPLAY) and thimsy-session.

## What the rows do

| Row | Key | Android | Linux |
|---|---|---|---|
| LiveDisplay > Night Light | secure `night_display_activated` | ColorDisplayService | `persist.thimsy.night_display.activated` |
| LiveDisplay > Night Light Temperature | secure `night_display_color_temperature` | ColorDisplayService, 2596 to 4082 K | `persist.thimsy.night_display.temperature` |
| LiveDisplay > Colour Calibration > Red, Green, Blue | `persist.gammaos.nano.display.cal_r`, `_g`, `_b` | LiveDisplay's "R G B" | the same keys |
| LiveDisplay > Saturation | `persist.gammaos.nano.display.saturation` | `cmd color_display set-saturation` | the same key |
| LiveDisplay > Reading Mode | `persist.gammaos.nano.display.reading` | LiveDisplay's reading enhancement | the same key |
| Toolbox > DC Dimming Emulation | `persist.gammaos.dcdimmingemulation` | a vendor service | the same key |
| Toolbox > Refresh Rate Lock, Refresh Rate | `persist.gammaos.refresh.lock`, `.rate` | SurfaceFlinger | the same keys |

The rows are `settings.d/colour.inc`'s. The colour rows ask for one of three capabilities, which the
display publishes after each splash for the CRTC Nano shows on:

| Capability | Runtime key | Rows | True where the CRTC has |
|---|---|---|---|
| `Cap::DisplayColour` | `sys.thimsy.display.colour` | Saturation, Reading Mode | a CTM |
| `Cap::DisplayGains` | `sys.thimsy.display.gains` | Night Light and its temperature, Colour Calibration | a CTM, or a GAMMA_LUT alone that device.json lets Nano use (`panels.gamma_table`) and the kernel took |
| `Cap::DcDimming` | `sys.thimsy.display.dcdimming` | DC Dimming Emulation | the same, while Nano shows on the built-in panel |

The refresh rows show where the image ships the lock (`Cap::RefreshLock`, the marker `refresh-lock`,
which PLANE-DISPLAY installs with the hook's half).

## The composition

`nano/NanoDisplayColour.h` (pure, shared) does what Android does, with the framework's numbers:

- Night Light: each channel's gain is `a*T^2 + b*T + c` at the temperature T, with
  `config_nightDisplayColorTemperatureCoefficients` (red stays 1).
- Saturation: GlobalSaturationTintController's matrix. With `s` the level / 100, each channel is
  `s` times itself plus `(1 - s)` times `0.231 R + 0.715 G + 0.072 B`.
- Reading Mode: the framework's MATRIX_GRAYSCALE, `0.2126 R + 0.7152 G + 0.0722 B` on each channel.
- Colour Calibration: a gain per channel, the row's percentage.
- DC Dimming Emulation: a gain on every channel (below).

The order is DisplayTransformManager's: Reading Mode meets the pixel first, then Saturation, then
the gains (calibration, Night Light, the DC dim). The gains are per channel, so a CRTC's
GAMMA_LUT, which comes after its CTM, can carry them:

| The CRTC has | CTM | GAMMA_LUT |
|---|---|---|
| a CTM and a GAMMA_LUT | Saturation and Reading Mode | the gains, as a ramp per channel |
| a CTM alone | everything | - |
| a GAMMA_LUT alone, `panels.gamma_table` true | - | the gains; Saturation and Reading Mode are hidden |
| a GAMMA_LUT alone, without the switch | - | every row is hidden: nothing but leftovers to clear |
| neither | - | - |

The RK3566 has a GAMMA_LUT alone: Linux 7.3.5's `rockchip_drm_vop2.c` calls
`drm_crtc_enable_color_mgmt(&vp->crtc, 0, false, ...)`, whose `false` is the CTM, and no kernel patch
of ours changes it. So Saturation and Reading Mode are hidden on the RG ARC-D and ARC-S, on the panel
and on HDMI, and the other colour rows use the table ("A gamma table alone", below).

A part at the identity is set to blob 0, so a game's or an earlier client's matrix never stays.

## When it is applied

After each splash (Nano's start) and each take-back from a child, the display reads the lit
CRTCs' `CTM`, `GAMMA_LUT` and `GAMMA_LUT_SIZE`, publishes `sys.thimsy.display.colour`, and asks for
the colour at the next present. A write of any row's key does the same: the keys' observers only
raise a flag. The flag is checked by the frame hook (`sDrmPlatformFrameHook`), which
`drmFlipRingSlot` calls once the last flip has landed and before the next commit, so the blocking
property commit never meets a flip in flight. `drmPushFrame`, the copy path used when zero-copy
is not set up, calls it before its flips: the last legacy flip was queued a frame earlier, and the
blocking commit waits for it. Nothing is read per frame: one atomic load. Only a
part that changed is set again.

The screen's own state is all that changes: a screenshot is Nano's picture before the CRTC, so it never
has the tint, and the boot splash, the charge screen and the shutdown picture draw as before (what the
CRTC holds from Nano stays on them).

## A gamma table alone: the RK3566, frame by frame

Read in Linux 7.3.5 (`rockchip_drm_vop2.c`, `rockchip_drm_drv.c`); no RG ARC has shown any of it yet.

| What happens | What the driver does | What the screen shows |
|---|---|---|
| no table, then one | the 1024 words are written while the table is off, then it is switched on | the new picture from one frame to the next |
| a table, then none | it is switched off | the same |
| one table, then another, in one commit | it is switched off, the wait for that reads the driver's own copy of the register and so does not wait, and the words are written | the frame being drawn may read a half-written table |
| a mode set (a game's start and end) | the port goes off with the table, comes back and the words are written again from the CRTC's state | at most about one frame without the table as the picture returns |
| sleep and wake | the state is kept over the suspend and set again, as a mode set | the same |
| another video port has the table on | `-EINVAL`: one table serves all the ports | nothing changes |

So Nano, and the plane hook over a game, do this on such a CRTC:

- A new table replaces an old one in two commits: off, then the new one. Each returns once it is on the
  screen, so the words are never written while the table is read. One frame shows no table.
- Nothing is set when the result is the same, and a table found on the CRTC is compared entry by entry
  first. So the way from the home into a game and back sets nothing: Nano leaves its table on the CRTC,
  the hook finds it right, and so does Nano afterwards. A DC dim is the exception (below).
- A row or the brightness has to rest for 0.3 s (`kTableRestMs`) before the table is set, so a held
  slider sets one table and not one a step. The picture follows the slider when it is let go.
- The tables of the card's other CRTCs are cleared at the first change after a splash, so docking frees
  the table for the monitor. In Dual Screen the main screen alone has it.
- When the kernel refuses the table all the same, `sys.thimsy.display.gains` and `.dcdimming` go to `0`, the rows go,
  the backlight goes back to its level, and the next splash asks again.

**The switch.** `panels.gamma_table` in the device's file. Both ARCs say `true`. If a real one blinks in
a way nobody wants, make it `false` there: the rows go and Nano clears what was set.

## DC Dimming Emulation

Nano's `Power::setBrightnessViaHal` publishes the level it is given as `sys.thimsy.display.backlight`
(`<level>/<max>`, `max` the range NanoMenu scales to: `panel0-backlight`'s `max_brightness`, else
`lcd-backlight`'s, else 255), each time, since the backlight has just been set to it. With DC dimming on and the level below the panel's
PWM floor, the display sets every backlight node to the floor and dims the picture by
`(level / floor)^(1 / 2.2)` (the picture's values are gamma-encoded). At or above the floor, or with
DC dimming off, the backlight is the level and the picture undimmed. Before Nano's first change of
the brightness, the level is what the backlight shows at the first present (NanoMenu set it).
The floor is device.json's `panels.pwm_floor` (a fraction of `max_brightness`), else 0.20, a guess.
On a monitor there is no backlight of ours to hold, so there is no DC dim and the row is not shown.

With a gamma table alone the backlight and the table are kept in an order that never flashes: the
backlight goes up to the floor only once the dimming table is on the screen, and down to the level
before that table goes. A brightness change under the floor is therefore the plain level at once, then,
0.3 s after the last step, one or two darker frames and the dimmed picture over the floor.

**Over a game** the overlay process follows the level and the rows from a thread of its own, which
sleeps until one changes: it writes the file below, and raises the backlight to the floor 0.1 s later
(`kHookTableMs`, a guess for the hook's two commits). It hears the session's step (function + Volume)
through `sys.thimsy.hud.brightness.n`. It dims only while a game's hook is linked: nothing would dim the
picture of a program without the hook (safe mode, a static program), so there the backlight is the level
itself. For its first 15 s it also looks at the backlight twice a second, since the overlay's own start sets
the plain level.

Nano cannot tell before a launch whether the hook will run, and without it nothing could change a dim left on
the CRTC while the player turns the brightness up. So when Nano gives the card away (`drmStop`) with a DC
dim on, it takes it off first: the backlight goes to the level, then the table or the CTM is set without the
dim, and Night Light and the rest stay. A game with the hook is dimmed again within about 0.6 s of its hook
being linked. The start of a game under the floor can show a darker moment, never a brighter one.

While the device sleeps (`sys.thimsy.power.state` is `sleeping`) the overlay's thread writes neither the file
nor the backlight, which the session has turned off. What was waiting is set after the wake.

## The file for the plane hook: `/run/thimsy/colour`

Nano writes it (replaced whole, mode 0644) after each apply whose result changed: the home on its render
thread, and over a game the overlay process on its colour thread, so Night Light switched on from the
Quick Menu reaches the running game. Text, one item a
line:

```
thimsy-colour 1
matrix m00 m01 m02 m10 m11 m12 m20 m21 m22
gains r g b
dim f
```

- `matrix`: the cross-channel part (Saturation, Reading Mode), row-major: `out[r] = sum m[r][c] * in[c]`.
- `gains`: the per-channel part without the DC dim (calibration and Night Light), 0 to 1.
- `dim`: the DC dim at the time of writing (1 when off, docked, or once Nano has given the card away).
- All numbers are decimals. A reader ignores a line it does not know and a file whose first line
  is not `thimsy-colour 1`.

The hook sets them on the game's CRTC at its first modeset as Nano does: with a CTM and a gamma LUT,
CTM = `matrix` and LUT = `gains * dim` as a ramp per channel; with a CTM alone, CTM = the gains
times `dim` times `matrix`; with a gamma LUT alone, LUT = `gains * dim`. The CTM in DRM's S31.32
sign-magnitude form; LUT entry `i` of `n` is `round(i / (n - 1) * gain * 65535)`. The hook is MIT
and takes nothing of Nano's code (I5): it works from this description. On a CRTC with a gamma LUT alone it
leaves a table that is already right (each entry within one step of 65535) and clears another one
first. Black Frame Insertion's own black refresh is not changed by this.

Limits: a game the hook does not reach keeps the table Nano left on the CRTC (Night Light and the
calibration, no DC dim), and a change of those rows made during it shows when it ends; the brightness works.
In such a game a low level is the backlight's own, with DC Dimming Emulation on as well. A program that sets a GAMMA_LUT of its own keeps that until it ends. The session's
`brightness` verb sets the backlight without the count above, so the dim follows it at the next step.

## To check on a real RG ARC

1. The home, Night Light on: a warm picture, and Saturation and Reading Mode are not listed.
2. Hold the warmth slider, then let go: one change, and at most one untinted frame.
3. Start and leave a game (RetroArch, PPSSPP, a port): is the tint there from the first frame to the last?
4. Night Light from the Quick Menu over a game: it changes in the game.
5. Sleep and wake at the home and in a game: the tint is back at once.
6. HDMI in and out, and Dual Screen: the tint is on the main screen, and the rows still act.
7. DC Dimming Emulation at the lowest brightness, at the home and in a game: no bright flash at any step
   (a phone's slow motion shows it), and is the picture as dark as with the row off? Then the same game in
   safe mode (no hook): the brightness goes all the way up. Press Power within half a second of a
   brightness step in a game: the screen stays dark. On HDMI the row is not listed.
8. The panel's PWM floor for `panels.pwm_floor`: 0.20 is a guess.
9. A screenshot with Night Light on has the plain colours; the charge screen and the boot picture are fine.

## The refresh lock

`persist.gammaos.refresh.lock` 1 (or `true`) and `persist.gammaos.refresh.rate` above 0 lock the
rate. The display reads them before each splash and take-back and hands the rate to the KMS code:
a panel's mode of the same size at that rate when its connector lists one (`sDrmPanelModePick`;
the connector is read only while a lock is asked for), and on a monitor the same size at that rate
after the output's own pick. No such mode: the mode stays as it was. A panel whose driver refuses
the locked mode is lit at the mode it had, with the same buffers. Automatic (rate 0) changes
nothing, since Nano's KMS never leaves the panel's mode anyway. A change applies from Nano's next
start or take-back, not at once; the hook applies the lock to a game's modeset (PLANE-DISPLAY).
