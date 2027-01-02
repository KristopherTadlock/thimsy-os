# linux/gpl/patches: patches to third-party packages

Buildroot reads this directory through `BR2_GLOBAL_PATCH_DIR`
(`configs/fragments/common.fragment`): a patch for package `<pkg>` lives in
`<pkg>/` or `<pkg>/<version>/`, applied in file-name order after the package's
own patches. A `<pkg>.hash` file here is read like the one beside the recipe.

Each patch carries the licence of the package it patches (decision I9), stated
on an `SPDX-License-Identifier:` line at its top, and says where it came from
when it was not written for Thimsy. RetroArch's are in `retroarch/` (GPL-3.0, its README lists them; DECISIONS.md
CU-RA-PATCH). The bsnes core's (GPL-3.0) is in `libretro-bsnes/`: its link line
without OpenMP's library (CU-FIRST-IMAGE-2). The PicoDrive core's (its own MAME-style licence) is in
`libretro-picodrive/`: its MP3 decoder's file type (CU-FIRST-IMAGE-9). fake08's (MIT) is in `libretro-fake08/`:
PICO-8's save states hold the whole game (CU-PICO8-STATES). gst-plugins-bad's (LGPL-2.0-or-later) is in
`gst1-plugins-bad/`: v4l2codecs without GUdev, its H.264 decoder limited to what
the hardware takes (CU-BROWSER-H264), and its decoders found in a web page's sandbox (CU-VP9-9). gst-libav's
(LGPL-2.0-or-later) is in `thimsy-gst1-libav/`: FFmpeg 9.0's codec names. ScummVM's (GPL-3.0-or-later) is in
`scummvm/`: the D-pad moves its pointer on a handheld without sticks (CU-ARCD-PAD-MENUS-1). PPSSPP's
(GPL-2.0-or-later) is in `ppsspp/`: its default L and R are the buttons SDL sends (CU-ARCD-PAD-MENUS-3).
BusyBox's (GPL-2.0-only) is in `busybox/`: its sh runs the small tools without starting a program for each
(CU-BOOT-1S-SYSTEM-5). uMTP
Responder's (GPL-3.0-or-later) is in `umtprd/`: an upload that stalls or is aborted ends cleanly and write
errors reach the computer (CU-MTP-STALL); `umtprd/tests/` holds its host test's harness
(`tests/test_umtprd_patch.py`).
Planned: DRM fixes for PPSSPP.

Thimsy's SDL series (zlib, SDL-PATCH: docs/linux/DECISIONS.md CU-SDL-PATCH) are
in `sdl2/<version>/` and `sdl3/<version>/`. Thimsy's own recipes
(`package/thimsy-sdl2`, `package/thimsy-sdl3`) apply them; being in version
folders, Buildroot's own `sdl2` and `sdl3` packages never read them. `bluez5_utils/5.86/` holds
one BlueZ fix (LGPL-2.1+): `bluetoothctl` prints its answer when it is run
with a command, which is how Nano asks it.

Mesa's patches are not here: Buildroot's own and two for the Mali-G52 (CU-GPU-LINUX-8), for the version
`linux/buildroot-overrides.mk` sets, are in `package/mesa3d/<version>/`
(CU-GPU-LINUX-1).
