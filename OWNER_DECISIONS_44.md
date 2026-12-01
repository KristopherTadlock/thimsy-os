# Owner decisions for build 44

Where a request or a plan left a decision open, build 44 uses the option below. Each entry says what was chosen and how to change it. Please review them.

## edid1440: one 1440p mode, its timing from the EDID (display_modes_plan.md section 10)

### edid1440-1: which 2560x1440 the connector keeps
- Request (2026-12-01): "Only a single 1440p option should be shown. We need to read the right one from the EDID."
- Chosen: exactly one 2560x1440 mode. When the EDID lists a 2560x1440 at 59 to 61 Hz that the Cube can drive, that mode is kept, with the monitor's own timing. "Can drive": at most 297 MHz, only sync polarity flags (no interlace or double scan), and even horizontal sync and total values. The link check still applies. Else the table's 2560x1440 at 59.93 Hz (297 MHz), as before. The first such mode on the EDID's list wins (the detailed timings come first, the preferred one first). The rest of the table (720p60, 1080p60, 1080p120, 4K30, 4K60 4:2:0) is unchanged.
- The Dell AW3423DW and the KTC H27S17 both get their 2560x1440 at 59.95 Hz (241.5 MHz). The Hisense TV and 1080p monitors get no 2560x1440, as before.
- To change: `EDID1440_PICK` in scripts/sprd_drm.py (the checks), or `EDID1440 = False` for the table's timing. Each change needs a new pin.

### edid1440-2: no 3440x1440
- Request: decide and document.
- Chosen: not added. The Dell's 3440x1440 at 59.97 Hz needs 319.75 MHz. That is above 299 MHz, where the driver sends a bypass mode as YCbCr 4:2:0 (the 4K60 video path), so it can't run as RGB; no mode wider than 2560 but 3840x2160 has run in bypass; and its pixel PLL rate (1438.9 MHz) is not 2673 MHz, the only rate that has given a picture. Its 49.99 Hz timing (265.25 MHz) is under 297 MHz, but 3440 is a width bypass has never run, its clock needs a pixel PLL rate other than 2673 MHz too, and it is not 60 Hz. Auto already runs a 3440x1440 panel at 2560x1440 (autores).
- To change: a 3440-wide record or pick would need a working pixel PLL rate other than 2673 MHz first, then its own device test.

### edid1440-3: on by default in the build 44 test
- Request: "this becomes the default behaviour for the release driver only if it is safe; for this TEST build it may be the default."
- Chosen: `EDID1440 = True` in this branch, so the test build has it without a switch. vendor_dlkm's module is `807b35cb...` (`RELEASE_SHA256`). It has not run on a Cube, so it is not known to be safe yet. So that build is named `..._EDID1440.pac`, with "EDID1440" after the release name in Settings and Nano's Quick Menu, as a `REFRESH_MODES=1` build is; it never replaces the release's .pac. An `EDID_1440=0` build keeps the release's name.
- To change: build with `EDID_1440=0` (build.sh, passed through by build_144.sh) for build 43's module (`47ad1bd2...`, `TABLE1440_SHA256`), or set `EDID1440 = False` in scripts/sprd_drm.py to make that the default. Decide before the release, after TODO.md "1440p from the EDID (build 44 test)". If EDID1440 becomes the release's, drop the `_EDID1440` name in build.sh too.

### edid1440-4: the H27S17 changes too
- Chosen: the rule is the same for every monitor, so the H27S17, which shows a picture at the table's timing today, gets its own 241.5 MHz timing. That timing runs the pixel PLL at 2173.5 MHz, a rate that has never given a picture on a Cube. The driver can't tell from an EDID whether a monitor would take the table's timing.
- Risk: the H27S17 may lose its 1440p. The device test runs it first; `EDID_1440=0` brings it back.
- To change: if the H27S17 fails and the Dell works, or both fail, choose between `EDID1440 = False` (the H27S17 works, the Dell has no 1440p) and a pixel PLL retune (dp_modes_feasibility.md E3) before another try.

### edid1440-5: how the driver marks the EDID's mode
- Chosen: get_modes sets bit 0 of the mode's type (`DRM_MODE_TYPE_BUILTIN`, which nothing in kernel 5.4 sets), and mode_valid keeps a mode with that bit when it is 2560x1440 at 297 MHz or less, as type 0x60 (driver and user-defined, never preferred, the bit gone). DRM's merge of equal modes keeps the bit. No new driver state, and no field outside the mode.
- To change: `EDID1440_PICK` and `EDID1440_MARK` in scripts/sprd_drm.py.

### edid1440-6: nothing changes in Android, the composer or Nano
- Chosen: no change. The driver gives the mode vrefresh 60 and the composer reports that integer, so Android sees 2560x1440 at 60 Hz either way. Auto, the kept mode per monitor (`2560x1440@60`), Output Resolution's one 2560 x 1440 entry and the single-layer rule for modes wider than 1920 behave as before.
- Please check: the driver already gave the Dell only one 2560x1440 mode; this change picks its timing. Output Resolution still shows two rows that name 1440p on a 1440p monitor: "Auto (2560 x 1440)" and "2560 x 1440 (native)". If those two rows were what "a single 1440p option" meant, that needs a Nano change too (for example, no size in Auto's row when it is the native entry's). Not made here.
- To change: nothing to change unless the composer's exact-rate patch (refresh_matching_plan.md phase 7) is applied; then Android would see 59.95 Hz, which still counts as 60 within 1 Hz.
