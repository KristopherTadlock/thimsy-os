# Auto picks the monitor's native resolution (build 43)

Status: owner decision (2026-11-27), not implemented yet. It changes the test 42 rule "Auto is 1080p60 unless the
monitor can't show it".

## The decision

- **Auto uses the monitor's preferred mode**: the first detailed timing in its EDID, which is the panel's native
  resolution. Auto runs that resolution at the rate nearest 60 Hz that the Cube offers.
- **A native 4K monitor or TV gets 4K60 (4:2:0)**, when the driver offers it for that monitor. 4:2:0 halves the colour
  resolution. The owner accepts the faint colour fringes at sharp, saturated edges: they are unlikely to be noticed in
  games, and bilinear-filtered scaling hides them.
- **Fallback: 1080p60.** If the Cube has no mode at the native resolution (for example an ultrawide 3440 x 1440 or a
  1366 x 768 panel), or a native 4K monitor doesn't list 4K60 as 4:2:0, Auto uses 1920 x 1080 at 60 Hz. Without that, it
  uses test 42's existing fallback order.
- **A resolution the owner chose still wins** over Auto, as now (it is kept per monitor).

## Examples

| Monitor | EDID preferred mode | Auto picks |
|---|---|---|
| KTC H27S17 (1440p) | 2560 x 1440 at 59.95 Hz | 2560 x 1440 at 60 Hz |
| Hisense 6Series65 (4K TV) | 3840 x 2160 at 30 Hz | 4K60 (4:2:0) |
| A 1080p monitor | 1920 x 1080 at 60 Hz | 1920 x 1080 at 60 Hz |
| A 144 Hz 1080p monitor | 1920 x 1080 at 144 Hz | 1920 x 1080 at 60 Hz (nearest 60) |
| A 3440 x 1440 ultrawide | 3440 x 1440 | 1920 x 1080 at 60 Hz (no Cube mode at that size) |

## Notes for the implementation

- Read the EDID from `/sys/class/drm/card0-DP-1/edid` in system_server; refresh_matching_plan.md phase 5 needs the same
  parser, so build it once. Take the first detailed timing descriptor's active size. Do not use the kernel's DRM
  "preferred" flag: the patched driver sets it on its own modes, not from the EDID.
- Match by size against the driver's mode list. At that size, pick the mode nearest 60 Hz, preferring full RGB over
  4:2:0, except at 3840 x 2160, where 4K60 (4:2:0) is preferred over 4K30 (4K30 has the missing pop-ups issue).
- Mark the native mode in Output Resolution, for example "2560 x 1440 (native)", and say in Auto's row what Auto
  picks for this monitor. Both labels must fit 640x480 in every language.
- Hide nothing new: 4K entries stay listed when the monitor lists them.
- Dual Screen keeps its rule that modes under 50 Hz are hidden.
- Performance: at 4K, Android apps and emulators draw a 3840 x 2160 window, so games can run slower than at 1080p.
  The release notes should say so, and that choosing 1920 x 1080 in Output Resolution keeps the old behaviour.
- Tests: GammaosScreenArrangementCheck cases for each example above, a fallback case, and the saved-choice case.
