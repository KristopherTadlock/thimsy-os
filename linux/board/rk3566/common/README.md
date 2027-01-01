# RK3566 family: per-family init files

Owned by step G2e (docs/linux/IMPLEMENTATION.md, section G). The general
init design is in `linux/docs/init.md`.

## What is here

| Path | Installed as | What |
|---|---|---|
| `rootfs-overlay/usr/share/thimsy/family/rk3566/hook` | `/usr/share/thimsy/family/rk3566/hook` | the family's hook: `boot`, `deferred`, `sound-defaults`, `sleep-pre`, `sleep-post`, `fixedperf-on`, `fixedperf-off` |

`rootfs-overlay/` is part of the RK3566 hardware pack: `hw-rk3566.fragment`
lists it in `BR2_ROOTFS_OVERLAY` after `board/common/rootfs-overlay`, so the
`thimsy_rk3566_hw` tree carries it, not the tier roots. When a card is put
together (`board/common/post-image.d/lib/card.sh`, G8), each device's root
is the tier root, then the family's GPU pack unpacked over it (G8-2, gfix-8),
then the hardware pack's modules, firmware and this overlay, then the
device's `device.json`. Each family's files sit under `family/<family>/`, so
a root could carry several families without collisions; `S02props` picks
one at boot (`ro.thimsy.family`, which `thimsy-prop boot` writes from
`device.json`'s `family`, or the only family present) and writes it to
`/run/thimsy/family`.

## Governors

`boot` sets every cpufreq policy and every devfreq device to `performance`
until Nano's first frame (plan 9.3, "performance governor until the menu is
up"); `deferred` (run by `D05family` after the first frame) sets
`schedutil` and `simple_ondemand`. A governor file that is missing or
refuses the value is skipped silently. A game's fixed performance mode
(`sys.gammaos.nano.fixedperf=1`/`0`, IMPLEMENTATION B.2) is Nano's control
keys running this hook as `sh hook fixedperf-on` / `fixedperf-off` (G9-13):
the same governors as `boot`, then as `deferred`.

## Sleep

`thimsy-session` writes `mem_sleep` and `state` itself (IMPLEMENTATION F.1);
the hook only prepares the family: `sleep-pre` asks for `deep`. Deep sleep on
RK3566 needs a Rockchip BL31 with PSCI system suspend, told which sleep mode
to use (decision 18; Phase 0 measures it). When the BL31 offers no system
suspend, the kernel lists no `deep`, the write is refused and `s2idle` stays.
Nothing is needed after resume yet (`sleep-post`).

The radios need no step of their own (read in the 7.3.5 sources). mac80211 stops
the Wi-Fi chip at every suspend, and rtw88 then turns its power off, whether or
not `wlan0` is down: keep rtw88 loaded. The Bluetooth half (`realtek,rtl8723bs-bt`
in `hci_h5`) is switched off by its enable pin and set up again at the resume.

The ARC-D sleeps in `deep` and the ARC-S in `s2idle` (`power.mem_sleep` in their
device files; CU-ARCD-SLEEP-15). No ARC has been seen to wake from `deep` yet:
the first ARC-D froze on its way into a sleep because the USB 2.0 hosts' PHY
clock went off under them, and kernel patch 0107, which names that clock
(CU-ARCD-SLEEP-2), came after its only try. A `deep` that does not wake costs
one held Power: the next start is in `s2idle` and says so. The word `s2idle` in
the ARC-D's file is the way back for a build.
`thimsy-sleep-test` on a test card checks a device: `thimsy-sleep-test` alone runs
the parts of a suspend one after the other (tasks, devices, platform, then a
real `s2idle`), three rounds each, with the screen on, an RTC alarm that ends
each sleep and the SoC's watchdog that restarts a device that hangs. Each step
is on the card (`/storage/.bootlog/sleep-test.txt`) before it starts, and the
kernel's last words are in the next start's `/storage/.bootlog/<n>/crash`.
`thimsy-sleep-test report` prints what the last run found. `-u` takes the USB
host controllers out first; `-n 20` does twenty rounds; `deep` is tried only
when named, and `deep-devices`, `deep-platform`, `deep-processors` and `deep-core`
go into it a step at a time without BL31's own sleep. `thimsy-sleep-test facts`
reads what must be right first. The steps for the first deep on an ARC-D are in
docs/linux/TEST-PLAN.md (DEEPSLEEP). The freeze above came with the CPU and the
GPU at full speed, so set both governors to `performance` first.
`thimsy-bus-check` on a test card tells whether the power chip's bus is right at
400 kHz (CU-RESTART-5): run it on a start without the kernel word and on one with it.

Under its Android, the RK817's register 0xf4 reads 0x18
(the sleep pin's function is reset, its polarity low); mainline's rk8xx suspend
sets the function and never the polarity, so `deep` may leave the PMIC asleep (a
guess: other RK3566 handhelds are reported to sleep with mainline's code).
On a test card `thimsy-prop set persist.thimsy.power.mem_sleep s2idle` (or `deep`)
chooses the mode without a new image, from the next sleep on. Test cards also have `linux-dev.fragment` (the kernel's sleep debugging, and each sound device's
set-up in `/proc/asound`, which `S00devlog` keeps in `sound.txt`).

The pieces (catch-up package DEEPSLEEP, item Y-1c; written, uncompiled, not
yet run on a unit; docs/linux/DECISIONS.md CU-DEEPSLEEP-1 to 7):

| Piece | Where | What |
|---|---|---|
| pm-config driver | `gpl/board/rk3566/linux/patches/0102-soc-rockchip-pm-config.patch` | `rockchip-pm-config` (`CONFIG_ROCKCHIP_PM_CONFIG`, built in by `board/rk3566/linux.d/40-deepsleep.fragment`): sends the device tree's sleep mode and wake sources to BL31 through `ROCKCHIP_SIP_SUSPEND_MODE` at probe and before every suspend to RAM, with the state being entered; nothing before an `s2idle`, which never enters BL31's suspend. Written for Thimsy from the behaviour of FlipBase's patch of the same name. A BL31 without the call (upstream TF-A) leaves it idle; a refusal is logged and the suspend goes ahead with BL31's own settings |
| ARC sleep settings | `board/rk3566/dts/rk3566-anbernic-rg-arc-suspend.dtsi`, carried by `gpl/board/rk3566/linux/patches/0900-arm64-dts-rockchip-rg-arc-bl31-suspend.patch` | a `rockchip-suspend` node (`"rockchip,pm-rk3568"`) included from mainline's `rk3566-anbernic-rg-arc.dtsi`, so both ARCs get it: sleep mode `0x5ec` and GPIO wake `0x10`, the Miyoo Flip's stock values (a guess for the ARCs). `tests/test_deepsleep.py` fails when the patch's copy and the board file differ |
| USB host clock | `gpl/board/rk3566/linux/patches/0107-arm64-dts-rockchip-rk356x-usb2-host-phy-clock.patch` | the four USB 2.0 host controllers name usb2phy1's 480 MHz clock, which their suspend callbacks need; every RK3566 and RK3568 board |
| Power key | `gpl/board/rk3566/linux/patches/0108-input-rk805-pwrkey-press-ends-a-suspend.patch` | a press while the device is still falling asleep ends that suspend |
| USB cable detection | `gpl/board/rk3566/linux/patches/0109-phy-rockchip-inno-usb2-a-second-run-keeps-charger-detection.patch` | a second run of the PHY's state machine during charger detection no longer keeps the computer from being announced to extcon, and a detection cut short by a PHY exit starts again |
| Rail states | mainline's `rk3566-anbernic-rgxx3.dtsi`, unchanged | they match the Flip's stock states except `vcc_3v3`, which stays on in suspend: it feeds both card slots and the ARC-D's eMMC, and the root is on the card |
| BL31 | the card's `uboot` partition (below) | rkbin's from the build; the unit's own after the installer's swap |
| The deep request | the hook's `sleep-pre`, then the session's `power.mem_sleep` (default `deep`) | unchanged |

## BL31

Decision 18 (RK3566): Thimsy runs the unit's own vendor BL31, read from the
unit and never redistributed; rkbin's BL31 is the fallback. The path:

1. **Build.** U-Boot's build (`hw-rk3566.fragment`) puts rkbin's
   `bin/rk35/rk3568_bl31_v1.44.elf` into `u-boot.itb` as `atf-1`..`atf-N`,
   one image per loadable ELF segment (binman). That is the only BL31 a
   release image or the build's outputs ever carry, and a card made from the
   image alone boots with it. The first ARC-D's card does (read from the card,
   v1.44); its own BL31, of July 2022, is in the eMMC only.
2. **Read the unit's own.** When the installer makes a card for one unit, it
   reads the unit's BL31 from where the unit keeps it, read-only:
   - **RG ARC-D:** Android's eMMC `uboot` partition (a Rockchip FIT holding
     `uboot`, `atf-1`..`atf-N`, maybe `tee` and `fdt`), read over adb as
     root, as Phase 0 reads the eMMC loader *(guess: the partition's name
     and that it is a FIT)*. Under SD-only route (a), the eMMC loader may
     load our card's `uboot` partition and run whatever BL31 is in it, so
     the card must carry the unit's own.
   - **RG ARC-S:** no eMMC; the stock card's `uboot` partition, read by the
     installer before it writes the card (or from the user's backup of the
     stock card) *(guess: as the ARC-D's)*.
   - A legacy `trust.img` ("BL3X", the miniloader's format) is not read
     yet: `bl31_fit.py` says so, and Phase 0 says whether either unit has one.
3. **Swap.** The installer rewrites the card's `uboot` partition with
   `tools/bl31_fit.py swap u-boot.itb --bl31 <the unit's uboot partition>
   --out <new>`: the BL31 images are replaced, the configuration's
   `firmware`/`loadables` follow, hashes are recomputed, U-Boot and its DTB
   (and any OP-TEE) are kept byte for byte, and the result is read back and
   must fit the 8 MiB partition. A FIT read as the source must vouch for its
   BL31: each BL31 image carries a hash node, every hash verifies and the
   default configuration loads it, or it is refused. So is a BL31 whose
   addresses cannot be right: segments over each other or over U-Boot, or an
   entry point outside them. `bl31_fit.py extract` checks the same, then writes the segments to
   a directory (`bl31.json` plus `atf-N.bin`, recording `source_kind` and
   `source_hashes_verified`; `swap` refuses an extract directory without that
   record) for a developer making a card by hand; that directory is the user's own firmware and is never committed or
   shared. `bl31_fit.py show` lists a card's BL31 images.
4. **No vendor BL31 to read** (a unit whose stock card is gone): the card keeps
   rkbin's, and Phase 0 has confirmed (or not) that rkbin's also reaches deep
   sleep with the pm-config driver.

`bl31_fit.py` is the reference the installer's port follows (the installer is
`thimsy-os-installer`, a separate repository; its port and the adb read are
TODO items). Nothing on the device reads or writes a BL31.

**Phase 0 checks** (each a guess until done on the unit; TODO.md, DEEPSLEEP):

- `cat /sys/power/mem_sleep` lists `deep` with each BL31 (rkbin's, the
  unit's own); the session log shows which one it wrote.
- The driver probes: `dmesg | grep rockchip-pm-config` shows "BL31 sleep mode
  0x5ec, wake sources 0x10", not "no suspend-mode call" or a refusal.
- Sleep current at the battery over 10 minutes, `deep` against `s2idle`, with
  each BL31: the pass is at most about 15 mA *(guess; FlipBase about 12 mA on
  the Flip)*, 50 suspend and resume cycles with no hang, the power key wakes it
  (open question 24).
- After resume: the panel lights with the right picture, Wi-Fi reconnects
  (`D30net`), the RK817 codec plays on speaker and headphones, the pad and
  touch answer, the card's root is still mounted read-write.
- The sleep mode word: if `0x5ec` hangs or draws more on the ARC, try the
  unit's stock Android device tree's `rockchip,sleep-mode-config` (read from
  its DTB) and record it.
- Where each unit keeps its BL31 (the ARC-D's eMMC `uboot` partition, the
  ARC-S's stock card), its format (FIT or trust image), whether it brings an
  OP-TEE the BL31 expects (then a `/reserved-memory` node is needed, as on the
  Flip), and that rkbin's DDR blob (our TPL on a card-only boot) works with
  the vendor BL31 (FlipBase keeps them paired).
- Redistribution: rkbin's BL31 under its licence in the image; the vendor
  BL31 only on the user's own card.
- The kernel patches apply on the imported 7.3.5 tree after ROCKNIX's series
  (made against mainline's files; fuzz allowed), and the RK3566 import's
  `generated/rk3566/defconfig.fragment` keeps `gpl/board/rk3566/linux/patches`
  in `BR2_LINUX_KERNEL_PATCH` (thimsy-import writes only ROCKNIX's
  directories there today, so the merge would either fail or drop them).

## ALSA notes

- The ARCs' codec is the RK817's (`rk817-codec`), on the `simple-audio-card`
  named `rk817_ext` (ALSA id `rk817ext`). It is most likely **card 1**, not
  card 0: the ARC's device tree includes `rk3566-anbernic-rgxx3.dtsi`, which
  turns on HDMI and `hdmi_sound` (the ARC does not turn them off), so the HDMI
  audio card is there too and usually registers first, and ROCKNIX sets
  `ALSA_PRIMARY_CARD=1` for every RK3566 device (`050-audio_path`). Both ARC
  `device.json` files say `audio.card_index` 1 and `audio.card` `rk817_ext`;
  `D20sound` waits for that index and warns in the kernel log when the card
  there is not `rk817ext` or when `rk817ext` has another index. **Phase 0
  check:** `cat /proc/asound/cards` on each unit (expected: `0 [hdmisound]`,
  `1 [rk817ext]`); if the order differs, fix `audio.card_index` (the session's
  `ALSA_CARD`, `/etc/alsa/conf.d/10-thimsy-default.conf` and `D20sound` all follow it). The HDMI card
  is `audio.hdmi_card_index` 0 in both files: External Display > Audio Output
  gives Nano that card while HDMI is connected (`thimsy-session`, W38-audio).
  `audio.hdmi_card` (its id) is left out until the same Phase 0 check reads
  it; set it then, and the session also checks the id. A USB sound card never
  gets number 0 or 1 (`snd_usb_audio.index` in `tools/fit.py`'s bootargs), so
  one that is plugged in at power-on does not move these two. Mainline names
  the output selector `Playback Mux` (`HP` or `SPK`); `Playback Path` is the
  vendor kernel's. The ARCs use `HP` for both, their speaker amplifier being
  on the headphone output *(from the driver; check on the unit)*.
- No ALSA UCM profile is shipped for the alpha: Nano and RetroArch open
  `default` and the path is set once. `default` is the common overlay's
  `/etc/alsa/conf.d/10-thimsy-default.conf` (`/etc/asound.conf` until
  CU-REG-BUILD): plug over a dmix on card `ALSA_CARD` (the session sets
  it from device.json's `audio.card_index`), so Nano's streams and the game's
  mix; its rate (48 kHz), period (512) and buffer (2048) are unchecked on a
  unit. ROCKNIX's UCM files are GPL-2.0 and
  would be imported, not copied by hand, if a later step needs them (plan
  3.2).
- The mixer state is saved by `D20sound stop` (from `rcK`) to
  `/storage/.config/thimsy/root/asound.state` and restored after the first frame;
  `sound-defaults` runs only when no state exists.
- Headphone detection is the codec driver's (jack GPIO in the device tree);
  the output stays `HP`. If a unit plays through both, the fix is the
  device tree's jack description, not a script.
- Volume keys are `thimsy-session`'s (`sys.thimsy.hud.volume`), through
  `amixer` on the `Master` control *(guess: check the control name on the
  unit)*.

## Idmapped mounts

- thimsy-session mounts an ext4 drive made on a PC with an idmapped mount, so
  its files appear owned by `nano` (decision OA-29). The kernel needs
  `CONFIG_USER_NS=y` (under `CONFIG_NAMESPACES=y`); ext4 takes idmapped
  mounts from 5.12 on, with no option of its own. `kernel-critical.conf`
  asks every family for both, so the conformance check fails an import
  without them.
- ROCKNIX's RK3566 `linux.aarch64.conf` (branch `next`, 7.3.5, read
  2026-11-27) has `CONFIG_NAMESPACES=y` and `# CONFIG_USER_NS is not set`.
  So `board/rk3566/linux.d/00-base.fragment` sets `CONFIG_USER_NS=y`.

## Video decoding

- Hardware video decoding (decision OA-64, A59; `docs/linux/video-decode.md`):
  `board/rk3566/linux.d/00-base.fragment` builds in the Hantro VDPU2 (`hantro_vpu`:
  H.264 and MPEG-2 to 1920x1088, VP8 to 3840x2160) and `rkvdec`, which binds
  only once the kernel has the VDPU346 (HEVC, VP9). Built in, not modules:
  ROCKNIX has `CONFIG_VIDEO_HANTRO=m`, and nothing loads it here.
- FFmpeg's v4l2-request hwaccel finds the decoder through libudev-zero, and
  Nano probes `/dev/video*` once to decide whether to try (its log names the
  node).

## Bluetooth notes

- Userland: BlueZ, the D-Bus system bus and `D35bluetooth` are only in the
  roots of devices whose `device.json` says `"bluetooth": true` (decision
  OA-15): the tier builds them (`configs/fragments/bluetooth.fragment`),
  `post-build.d/40-bt-pack.sh` moves them into `bluetooth.erofs`, and card
  assembly unpacks it for those devices only. So the ARC-D's card has them
  and the ARC-S's has not. The recipes' own boot scripts (`S30dbus`,
  `S40bluetoothd`) are deleted, and the D-Bus activation helper stays in
  every root, since Buildroot's permissions table names it. `D35bluetooth`
  starts D-Bus and `bluetoothd` only when the user
  turned Bluetooth on. It exits 3 at once when `/sys/class/bluetooth` is missing (no
  Bluetooth in the kernel) and after `THIMSY_BT_WAIT_S` when no `hci*`
  appears; Nano then turns its switch back off.
- Kernel: the kernel config is ROCKNIX's RK3566 `linux.aarch64.conf`, imported
  (`hw-rk3566.fragment`'s `gpl/generated/rk3566/linux/config`), not a Thimsy
  fragment. At the ROCKNIX revision read for this step it has `CONFIG_BT=m`,
  `CONFIG_BT_HCIUART=m` with `CONFIG_BT_HCIUART_SERDEV=y` and
  `CONFIG_BT_HCIUART_RTL=y`, `CONFIG_BT_RTL=m`, `CONFIG_BT_HIDP=m` and
  `CONFIG_UHID=y` (HoG pads need uhid). The image has no uevent-driven module
  loading (no mdev or udev), so a module-built driver is loaded only if
  `device.json`'s `modules` names it: the ARC-D's names `goodix_ts` (the
  touchscreen), `pwrseq_simple` (the power sequence of the Wi-Fi chip's slot),
  `rtw88_8821cs` (Wi-Fi) and `hci_uart` (Bluetooth) (DECISIONS.md BUILD-14 and
  CU-BOOT-1S-SYSTEM-4). `D12drivers` loads them after Nano's menu.
  `bluetooth` and `btrtl` come with `hci_uart` (module dependencies). The kernel
  cannot load a module itself (`STATIC_USERMODEHELPER`), so `hidp` is in the
  family's late-modules list, `usr/share/thimsy/family/rk3566/late-modules`,
  which `D12drivers` loads too (CU-BOOT-1S-KERNEL-SIZE).
- The chip (BUILD-14): one RTL8821CS, Wi-Fi on SDIO (`sdmmc2`) and Bluetooth
  on `uart1`, both described by mainline's `rk3566-anbernic-rgxx3.dtsi` at
  7.3.5 (its `bluetooth` node is `"realtek,rtl8821cs-bt"`), which the ARC's
  dtsi includes. `board/rk3566/linux.d/wifi-bt.fragment` and
  `kernel-critical.d/wifi-bt.conf` pin the drivers; `package/thimsy-firmware`
  installs the family's firmware list (`rtw88/rtw8821c_fw.bin`,
  `rtl_bt/rtl8821cs_fw.bin`, `rtl_bt/rtl8821cs_config.bin` among it). The
  kernel's serdev binds the UART: no `hciattach` or `btattach`. The family
  overlay's `etc/modprobe.d/rtw88.conf` sets `rtw88_core disable_lps_deep=y`,
  as ROCKNIX does for RK3566 (with Wi-Fi power saving on, the chip crashes
  without it).
- **Phase 0 (b) check** (with plan open question 25): `rtw88_8821cs` and
  `hci_uart` load, the firmware files load without "firmware not found",
  `wlan0` appears for `D30net` and `/sys/class/bluetooth/hci0` before
  `D35bluetooth` gives up (`THIMSY_BT_WAIT_S`). Else the ARC-D's v1 ships
  without Bluetooth (`"bluetooth": false`).
