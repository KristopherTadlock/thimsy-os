# Auto picks the monitor's native resolution (build 43)

Status: owner decision (2026-11-27, revised the same day: native 4K gets 1080p60). Implemented in build 43, host-tested, not tried on
the Cube yet (see "Build 43" at the end). It changes the test 42 rule "Auto is 1080p60 unless the monitor can't show it".

## The decision

- **Auto uses the monitor's preferred mode**: the first detailed timing in its EDID, which is the panel's native
  resolution. Auto runs that resolution at the rate nearest 60 Hz that the Cube offers.
- **A native 4K monitor or TV gets 1920 x 1080 at 60 Hz** (owner, revised). 1080p divides evenly into 4K, so it
  scales cleanly, and games keep their speed. 4K60 (4:2:0) and 4K30 stay in the list to choose by hand.
- **Ultrawide and other wider-than-16:9 panels** (owner, 2026-11-27): crop the native size to 16:9 at the panel's own
  height, then use that as the native mode. 3440 x 1440 becomes 2560 x 1440; 2560 x 1080 becomes 1920 x 1080; 5120 x 1440
  (32:9) becomes 2560 x 1440. A height of 2160 (5120 x 2160) crops to 3840 x 2160, which is native 4K: 1920 x 1080 at 60 Hz.
  The cropped mode is used only if the Cube offers it for this monitor (the monitor lists it). Most ultrawides then show
  it centred with black bars at the sides, or stretched, depending on the monitor's own aspect setting.
- **Fallback: 1080p60.** If the Cube has no mode at the native (or cropped) resolution (for example a 1366 x 768 or a
  1920 x 1200 panel), Auto uses 1920 x 1080 at 60 Hz. Without that, it uses test 42's existing fallback order.
- **A resolution the owner chose still wins** over Auto, as now (it is kept per monitor).

## Examples

| Monitor | EDID preferred mode | Auto picks |
|---|---|---|
| KTC H27S17 (1440p) | 2560 x 1440 at 59.95 Hz | 2560 x 1440 at 60 Hz |
| Hisense 6Series65 (4K TV) | 3840 x 2160 at 30 Hz | 1920 x 1080 at 60 Hz (native 4K) |
| A 1080p monitor | 1920 x 1080 at 60 Hz | 1920 x 1080 at 60 Hz |
| A 144 Hz 1080p monitor | 1920 x 1080 at 144 Hz | 1920 x 1080 at 60 Hz (nearest 60) |
| A 3440 x 1440 ultrawide | 3440 x 1440 | 2560 x 1440 at 60 Hz (cropped to 16:9) |
| A 2560 x 1080 ultrawide | 2560 x 1080 | 1920 x 1080 at 60 Hz (cropped to 16:9) |
| A 5120 x 1440 super-ultrawide | 5120 x 1440 | 2560 x 1440 at 60 Hz (cropped to 16:9) |

## Notes for the implementation

- Read the EDID from `/sys/class/drm/card0-DP-1/edid` in system_server; refresh_matching_plan.md phase 5 needs the same
  parser, so build it once. Take the first detailed timing descriptor's active size. Do not use the kernel's DRM
  "preferred" flag: the patched driver sets it on its own modes, not from the EDID.
- Wider than 16:9 (width x 9 > height x 16): the target is (height x 16 / 9) x height, then the rules below. Narrower
  than 16:9 (for example 16:10, 4:3): no crop; match the exact size or fall back.
- Match by size against the driver's mode list. At that size, pick the mode nearest 60 Hz in full RGB. A native size
  of 3840 x 2160 (or 4096 x 2160) maps to 1920 x 1080 at 60 Hz, never to 4K60 (4:2:0) or 4K30.
- Mark the native mode in Output Resolution, for example "2560 x 1440 (native)", and say in Auto's row what Auto
  picks for this monitor. Both labels must fit 640x480 in every language.
- Hide nothing new: 4K entries stay listed when the monitor lists them.
- Dual Screen keeps its rule that modes under 50 Hz are hidden.
- The Auto row on a 4K monitor says it uses 1920 x 1080; choosing 4K60 (4:2:0) by hand stays possible (at 4K, Android
  apps and emulators draw a 3840 x 2160 window, so games can run slower).
- Tests: GammaosScreenArrangementCheck cases for each example above (including the three ultrawides and a 5120 x 2160
  panel), a fallback case, and the saved-choice case.

## Build 43

- **Done in the patch:**
  - `GammaosEdid.java` (new, pure): the base block's header and checksum, the maker's PnP id, the product code and the first
    detailed timing (size, rate; an interlaced one counts both fields). Refresh matching can use it later.
  - `LocalDisplayAdapter`: reads `/sys/class/drm/card0-DP-1/edid` when SurfaceFlinger reports a monitor (a connect, a hotplug
    change), and keeps the size only when the EDID's PnP id and product code are the display's `DeviceProductInfo`. A new size
    counts as a display change.
  - `GammaosScreenArrangement`: `nativeSize` (the crop), `autoSize` (native 4K to 1080p) and `autoMode` with the native size;
    `monitorMode` passes it on. A trial and a stored mode still win.
  - `cmd display gammaos-monitor-mode list` prints `native WxH` (the cropped size) or `native none`.
  - Nano: Output Resolution marks the entry at that size "(native)" (`monmode::nativeIndex`: one entry, the one nearest 60 Hz),
    and its description says the new rule. Auto's row already named what Auto picks. Build 44 (res1440row) lists that
    entry only as Auto's row, so the mark shows only when Auto runs another size (a 4K TV's 4K60 (4:2:0)).
  - SELinux: `allow system_server sysfs:file r_file_perms;` in `private/system_server.te`. It goes against AOSP's
    `sysfs:file` neverallow for core domains; the build ignores neverallows (OWNER_DECISIONS_43.md, autores-7).
  - A guard (review): an Auto mode the native step picked gets the applying marker a stored mode gets. The markers left
    are settled when system_server starts (review round 1): after a clean end (init's `on shutdown` wrote
    `power_hold=0` in `/data/system/gammaos_clean_shutdown`: a reboot or power off from Android, Nano or adb) they only go;
    after any other end (the Cube crashed or hung, the power button was held to shut it down, or the framework restarted,
    within 20 s) that monitor's stored mode is dropped and its Auto skips the native step from then on (`nonative` in
    `/data/system/gammaos_monitor_modes.txt`; `list` prints `nativeauto off`). Review round 2: the power-button holds
    (PhoneWindowManager's and Nano's 7 s, nano-powerwatch's 12 s) set `sys.gammaos.power_hold=1` before their shutdown, so
    init writes `power_hold=1`: the way out of a stuck console or a black monitor is not a clean end. autores-8.
    A system_server Java crash outside the display code keeps the mode (the audio service's always, any other at most twice
    in a row): OWNER_DECISIONS_43.md fix-bootmonitor-2 and fix-review1-4.
  - A change of the native size alone (the EDID read worked only at a later hotplug change) now schedules a traversal, so
    the monitor goes to the new Auto mode at once.
  - Tests: `GammaosScreenArrangementCheck` (every example above, the fallbacks, Dual Screen, saved choice and trial, the crop,
    the owner's two EDIDs and made-up ones, the store's `nonative` lines), `NanoMonitorMode_test.cpp`, and the fit of the
    description, the "(native)" entry and the Auto row (and, above the renderer's floor, an Auto row at 50 Hz) in
    `tests/unit/test_text_fit.py`.
  - Choices the plan left open: OWNER_DECISIONS_43.md, "autores".
- **Left out:** other connectors than `card0-DP-1` (HDMI on other devices) are not read; such a device keeps test 42's Auto.
  The "(native)" fit is checked for the PS3 side panel at 640x480, 720x720 and 1280x720; at 480x640 it is drawn smaller, as
  every Auto row there already is. The Minima and DSi choosers were not measured (Minima's panel is wider).
  A monitor that shows no picture at its native mode, without a crash, is not guarded: Forget Monitor Resolutions brings
  back the same Auto (autores-8), whose native pick Forget now marks as applying. A native size first read at a later
  hotplug change is marked too (round 1: `gammaosHeldChangedLocked`).
- **On-device test steps (RG Cube):** keep the hazards in mind: plug the monitor in after boot, unplug it at the monitor end
  first.
  1. With a monitor in: `adb shell ls -Z /sys/class/drm/card0-DP-1/edid` and `adb shell xxd /sys/class/drm/card0-DP-1/edid | head`
     (128 or 256 bytes, starting `00ff ffff ffff ff00`). `adb logcat -d | grep -i 'avc.*system_server.*edid'` shows no denial
     (on a permissive boot a denial would still be logged, with `permissive=1`).
  2. KTC H27S17, after Forget Monitor Resolutions: logcat has `GammaOS: the monitor's EDID preferred mode is 2560x1440@59.95...`;
     `cmd display gammaos-monitor-mode list` shows `native 2560x1440` and `held 2560x1440@60 auto`; the picture is 1440p60.
     Output Resolution shows "Auto (2560 x 1440)" and no other 2560 x 1440 row (build 44, res1440row: each mode once).
  3. Hisense 6Series65: `native 3840x2160`, `held 1920x1080@60 auto`; "4K60 (4:2:0) (native)" is listed. Choose 4K60 (4:2:0),
     Keep, unplug and plug in again: it stays at 4K60. Forget Monitor Resolutions: back to 1920 x 1080.
  4. A 1080p monitor: Auto 1920 x 1080 at 60 Hz, "Auto (1920 x 1080)" with no other 1920 x 1080 row (build 44). A 1080p
     monitor faster than 60 Hz: still 60 Hz.
  5. On the H27S17 choose 1920 x 1080 and Keep; unplug and plug in again: `held 1920x1080@60 user`.
  6. Dual Screen with each monitor: the same Auto picks; nothing under 50 Hz is listed.
  7. An ultrawide, if one is at hand: Auto 2560 x 1440 (3440 x 1440) or 1920 x 1080 (2560 x 1080), at 60 Hz, with bars or stretched.
  8. Nano at 640x480 (Display Settings > External Display > Output Resolution): the "(native)" entry and the Auto row are drawn
     at full size in English and one long language (German, Polish).
  9. The guard, on the H27S17 at native Auto: `/data/system/gammaos_monitor_modes.txt` (read as root) shows `applying KEY`
     for 20 s after a connect, then not; logcat shows `runs at Auto's native pick` and `got through its mode`. Unplug and plug
     in within 20 s: nothing changes, `nativeauto on`.
  10. Boot docked with the H27S17 (only after the boot-with-monitor crash loop is known fixed: fixed in build 43, untested, TODO.md item bootmonitor): it comes up at 2560 x 1440
     and the marker clears. A normal restart (Nano's Restart, `adb reboot`) within 20 s keeps `nativeauto on`; logcat at
     the next start says "the last boot ended cleanly", and has no "can't read /data/system/gammaos_clean_shutdown" line
     (review round 3: init now chowns the file to system so system_server can read it; before that, every end read as a
     crash). If the Cube crashes within 20 s (a panic or a hang; a system_server crash outside the display code keeps the
     mode, at most twice in a row), the next start shows
     `nativeauto off` and `held 1920x1080@60 auto`; choosing "2560 x 1440 (native)" by hand and Keep still works. Holding
     the power button to shut down within 20 s counts as a crash too (review round 2: init writes `power_hold=1`, logcat at
     the next start says "the last boot ended with power_hold=1: not a clean end"). Never test this with
     `adb shell stop`/`start`: that has hung the Cube.
