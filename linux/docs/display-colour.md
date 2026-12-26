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

The rows are `settings.d/colour.inc`'s. The colour rows and DC Dimming Emulation show where the
CRTC Nano shows on has a CTM (`Cap::DisplayColour`, the runtime key `sys.thimsy.display.colour`,
which the display publishes after each splash). The refresh rows show where the image ships the
lock (`Cap::RefreshLock`, the marker `refresh-lock`, which PLANE-DISPLAY installs with the hook's
half).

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
| a GAMMA_LUT alone | - | the gains; the rows are hidden (no CTM), so nothing but leftovers to clear |
| neither | - | - |

The RK3566 has a GAMMA_LUT alone: Linux 7.3.5's `rockchip_drm_vop2.c` calls
`drm_crtc_enable_color_mgmt(&vp->crtc, 0, false, ...)`, whose `false` is the CTM, and no kernel patch
of ours changes it. So every colour row and DC Dimming Emulation are hidden on the RG ARC-D and
ARC-S, on the panel and on HDMI. Its LUT serves one CRTC at a time, and a change turns it off for a
moment.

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

## DC Dimming Emulation

Nano's `Power::setBrightnessViaHal` publishes the level it is given as `sys.thimsy.display.backlight`
(`<level>/<max>`, `max` the range NanoMenu scales to: `panel0-backlight`'s `max_brightness`, else
`lcd-backlight`'s, else 255), when it changes. With DC dimming on and the level below the panel's
PWM floor, the display sets every backlight node to the floor and dims the picture by
`(level / floor)^(1 / 2.2)` (the picture's values are gamma-encoded). At or above the floor, or with
DC dimming off, the backlight is the level and the picture undimmed. Before Nano's first change of
the brightness, the level is what the backlight shows at the first present (NanoMenu set it).
The floor is device.json's `panels.pwm_floor` (a fraction of `max_brightness`), else 0.20, a guess.
Docked on a monitor the panel is dark, so there is no DC dim.

## The file for the plane hook: `/run/thimsy/colour`

Nano writes it (replaced whole, mode 0644) after each apply whose result changed. Text, one item a
line:

```
thimsy-colour 1
matrix m00 m01 m02 m10 m11 m12 m20 m21 m22
gains r g b
dim f
```

- `matrix`: the cross-channel part (Saturation, Reading Mode), row-major: `out[r] = sum m[r][c] * in[c]`.
- `gains`: the per-channel part without the DC dim (calibration and Night Light), 0 to 1.
- `dim`: the DC dim at the time of writing (1 when off, or docked).
- All numbers are decimals. A reader ignores a line it does not know and a file whose first line
  is not `thimsy-colour 1`.

The hook sets them on the game's CRTC at its first modeset as Nano does: with a CTM and a gamma LUT,
CTM = `matrix` and LUT = `gains * dim` as a ramp per channel; with a CTM alone, CTM = the gains
times `dim` times `matrix`; with a gamma LUT alone, LUT = `gains * dim`. The CTM in DRM's S31.32
sign-magnitude form; LUT entry `i` of `n` is `round(i / (n - 1) * gain * 65535)`. The hook is MIT
and takes nothing of Nano's code (I5): it works from this description.

Not done yet (TODO.md, DISPLAY-2): the session's brightness step over a game (function + Volume)
does not keep the floor and does not change `dim`, so with DC dimming on a brightness change over a
game moves the backlight while the picture keeps the dim it started with.

## The refresh lock

`persist.gammaos.refresh.lock` 1 (or `true`) and `persist.gammaos.refresh.rate` above 0 lock the
rate. The display reads them before each splash and take-back and hands the rate to the KMS code:
a panel's mode of the same size at that rate when its connector lists one (`sDrmPanelModePick`;
the connector is read only while a lock is asked for), and on a monitor the same size at that rate
after the output's own pick. No such mode: the mode stays as it was. A panel whose driver refuses
the locked mode is lit at the mode it had, with the same buffers. Automatic (rate 0) changes
nothing, since Nano's KMS never leaves the panel's mode anyway. A change applies from Nano's next
start or take-back, not at once; the hook applies the lock to a game's modeset (PLANE-DISPLAY).
