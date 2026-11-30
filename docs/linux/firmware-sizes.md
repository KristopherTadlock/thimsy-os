# Firmware sizes per family and the info partition's size

Date: 2026-11-29. Measured from listings; nothing was built or run.

The owner asked (2026-11-29): "We can use a 64 megabyte partition for the
firmware, but let's research if there are firmware sizes that exceed 64
megabytes. If there are, we could use different size firmware partitions for
different devices."

**Answer.** One family goes over 64 MiB: SM8550, at 160.2 MiB. Every other
family fits 64 MiB with everything ROCKNIX installs for it. No single device
needs more than 42.9 MiB (the AYN Thor). The card layout is per family, so the
size is set per family, not per device: **64 MiB for 13 families, 256 MiB for
SM8550**. No family needs a different size for one of its devices. Two families
have little room left at 64 MiB: RK3588 (1.9 MiB free) and SM8750 (4.3 MiB
free). Whether to give them 128 MiB for growth is an open question for the
owner (section 7).

The chosen sizes are in `linux/catalog/families.json` (`info_mib`), with each
family's measured totals (`firmware_measured`). `tools/catalog.py check`
refuses a family whose measured list does not fit its info size.

## 1. Method

For each family, the first-pass list (DEVICE-CATALOG.md 4.2): every file
ROCKNIX installs for that family, after ROCKNIX's own fixes.

- ROCKNIX at tag `20261101` (commit
  `cefc14339a4ae18c02bb69888f27835e50664b60`), read on GitHub. linux-firmware
  at tag `20260309`, the `PKG_VERSION` of ROCKNIX's `kernel-firmware`
  package, read from kernel.org's tree listings and its WHENCE.
  `ROCKNIX/extra-firmware` at commit
  `925dfb5efbe5d6c3ca654f81e3e1f367f8492777`.
- The lists, in ROCKNIX's order (DEVICE-CATALOG.md 3): the family's own
  `kernel-firmware.dat` where it has one (H700 and the Qualcomm families),
  else the package's `firmwares/any.dat`. Each pattern expanded against
  WHENCE's `File`, `RawFile` and `Link` entries, as `copy-firmware.sh`
  installs them. A `Link:` counts as a full copy, as ROCKNIX's `cp -L` makes
  it and as the FAT stores it.
- Then ROCKNIX's `extra-firmware/` overlay, its fixes (the `*-pcie.*`
  removal; RK3588's root copies of `rtl_bt/*.bin`; SM8250's move; SDM845's
  copy), the `FIRMWARE=` packages (`extra-firmware`'s `<FAMILY>/` folder and
  the others), and `regulatory.db` with its signature (7,465 bytes).
- The overlay adds a net 243,424 bytes for the `any.dat` families (6
  `rtl_bt/` files added, 2 replaced). ROCKNIX's one firmware patch adds 0
  installed bytes (section 8).
- FAT use counts each file rounded up to whole clusters, a directory's
  clusters with its long-name entries, an estimate of the `LICENCES/` texts
  (80 KB), `firmware.json` (200 bytes a file) and `README.TXT`.

## 2. The FAT's shape

The info FAT follows the installer's `fatpack.rs` rule, which
`tools/catalog.py fat_geometry` and `tools/card_image.py` use too
(DEVICE-CATALOG.md 6.1): 512-byte sectors, 1 reserved sector, 2 FATs, 512
root entries, and the smallest power-of-two cluster that gives a FAT16 of
4,101 to 32,768 clusters.

| Size | Cluster | Clusters | Data area |
|---|---|---|---|
| 64 MiB | 2 KiB | 32,695 | 63.86 MiB |
| 128 MiB | 4 KiB | 32,731 | 127.86 MiB |
| 256 MiB | 8 KiB | 32,749 | 255.86 MiB |

A larger cluster wastes more per file: about 0.3 MiB for 300 files at 64 MiB
(273,981 bytes on RK3566), about 1.4 MiB at 256 MiB.

## 3. Per family

Full list: files, bytes and MiB of everything ROCKNIX installs for the family.
Used: MiB of the info FAT that list takes at each size; "no" means it does not
fit. Largest device: the most one device of the family needs, as ROCKNIX's
device trees and kernel configs show it, on a FAT with 2 KiB clusters.

| Family | Files | Bytes | MiB | Used at 64 | Used at 128 | Used at 256 | Largest device | Info |
|---|---|---|---|---|---|---|---|---|
| H700 | 15 | 210,118 | 0.20 | 0.31 | 0.35 | 0.42 | anbernic-rg35xx-plus, 0.20 MiB | 64 MiB |
| RK3326 | 295 | 43,888,100 | 41.85 | 42.32 | 42.73 | 43.57 | rk3326-odroid-go2-v11, 0.12 MiB | 64 MiB |
| RK3399 | 292 | 43,708,628 | 41.68 | 42.15 | 42.55 | 43.38 | anbernic-rg552, 0.02 MiB | 64 MiB |
| RK3566 | 293 | 43,853,548 | 41.82 | 42.29 | 42.70 | 43.52 | anbernic-rg-ds-plus, 0.33 MiB | 64 MiB |
| RK3576 | 292 | 43,708,628 | 41.68 | 42.15 | 42.55 | 43.38 | anbernic-rg-vita-pro, 1.63 MiB | 64 MiB |
| RK3588 | 371 | 64,368,327 | 61.39 | 61.98 | 62.49 | 63.52 | retro-lite-cm5, 2.31 MiB | 64 MiB |
| S922X | 292 | 43,708,628 | 41.68 | 42.15 | 42.55 | 43.38 | odroid-go-ultra, 0.08 MiB | 64 MiB |
| SDM845 | 22 | 34,197,058 | 32.61 | 32.74 | 32.80 | 32.87 | ayn-odin-m0, 23.68 MiB | 64 MiB |
| SM4450 | 20 | 48,966,700 | 46.70 | 46.82 | 46.88 | 46.98 | anbernic-rg55g1, 22.16 MiB | 64 MiB |
| SM6115 | 40 | 50,665,671 | 48.32 | 48.48 | 48.57 | 48.76 | mangmi-air-x-mq66, 26.42 MiB | 64 MiB |
| SM8250 | 20 | 50,837,310 | 48.48 | 48.61 | 48.67 | 48.77 | retroidpocket-rp5, 33.61 MiB | 64 MiB |
| SM8550 | 133 | 167,933,203 | 160.15 | no (160.44) | no (160.61) | 160.97 | ayn-thor, 42.93 MiB | 256 MiB |
| SM8650 | 29 | 42,911,408 | 40.92 | 41.06 | 41.12 | 41.25 | ayaneo-ps2, 37.27 MiB | 64 MiB |
| SM8750 | 39 | 62,281,491 | 59.40 | 59.55 | 59.62 | 59.78 | ayn-odin3, 34.89 MiB | 64 MiB |

Notes on the rows:

- **H700**: ROCKNIX builds all of it into the kernel (Wi-Fi, Bluetooth, the
  panel files), so its info FAT carries almost nothing.
- **The `any.dat` families** (RK3326, RK3399, RK3566, RK3576, S922X) carry the
  same 42 MiB: USB adapter firmware, `brcm/*` and `rt*/*`. `rtw89/` alone is
  24.8 MiB. RK3326 adds `esp8089-firmware`, RK3399 `RTL8188FU-firmware`,
  RK3566 `extra-firmware`'s `aw88166_acf.bin` (144,920 bytes).
- **RK3588** carries about 19.7 MiB more than the other Rockchip families: the
  `iwlwifi-firmware` and `ibt-firmware` packages, a root copy of each
  `rtl_bt/*.bin` (ROCKNIX links them; a FAT has no links), and the
  `ap6256-firmware`, `ap6611s-firmware` and `g610-mali-csffw` packages.
- **SM8750** counts `extra-firmware`'s SM8750 folder, which ROCKNIX's own
  SM8750 image leaves out (`FIRMWARE=""` in its options). Its
  `kernel-firmware.dat` also loses its last line (`qcom/gen80000_aqe.fw`,
  25,044 bytes) because that line has no newline and `while read -r` drops
  it.

## 4. The chosen sizes

- **64 MiB** for H700, RK3326, RK3399, RK3566, RK3576, RK3588, S922X, SDM845,
  SM4450, SM6115, SM8250, SM8650 and SM8750. Each family's full list fits,
  so the first pass (every device gets everything ROCKNIX installs for its
  family) works unchanged.
- **256 MiB** for SM8550. 128 MiB is too small for its full list (160.6 MiB
  used at 4 KiB clusters); 256 MiB leaves 94.9 MiB free.
- **One size per family.** The card layout (`board/<family>/genimage.cfg`,
  `card.conf`) is per family, and the largest single device in any family
  needs 42.9 MiB, under 64 MiB. Per-device sizes would add layouts and
  change no answer.
- **Why not smaller.** The size is fixed once a family's first card ships: the
  games partition starts right after info, and a later release written over a
  used card must leave the old library where D60 finds it (DEVICE-CATALOG.md
  6.1). So each size keeps room for newer linux-firmware tags: about 21 MiB
  on the `any.dat` families, 15 MiB or more on the Qualcomm families but
  SM8750.
- **RK3566** moves from the planned 128 MiB to 64 MiB. No Linux card has
  shipped, so the games start can still move: info is 2408 to 2472 MiB, the
  image ends at 2473 MiB, games starts at 2474 MiB.
  `board/rk3566/genimage.cfg` still has the 1 MiB FAT12; the layout change is
  remaining work (DEVICE-CATALOG.md 6.5).

## 5. SM8550

SM8550's list is large because `extra-firmware`'s SM8550 folder holds a
separate audio DSP image for each board. The four AYN `adsp.mbn` files are
about 28 MB each (Thor 28,473,688 bytes; Odin 2 Mini and Odin 2 Portal
28,379,480; Odin 2 28,330,328), and `qcom/sm8550/ayaneo/` is 35.8 MiB.
Every device gets all of them in the first pass, but each device loads only
its own. The largest single device, the AYN Thor, needs 42.93 MiB; the
AYANEO devices need 35.9 MiB each.

256 MiB keeps the first-pass rule. The other way, a smaller FAT with each
board's DSP images in a pack (DEVICE-CATALOG.md 4.3), needs per-device
testing first. SM8550 is wave 3 (OpenABL on internal storage), so nothing
ships for it soon, and the size can be revisited before then.

## 6. Broadcom: the two patch files

ROCKNIX's only `kernel-firmware` patch,
`projects/ROCKNIX/packages/linux-firmware/kernel-firmware/patches/kernel-firmware-02-add-brcmfmac-43xxx-configs.patch`
(LibreELEC, 2018), adds `brcm/brcmfmac43430-sdio.txt` (1,125 bytes) and
`brcm/brcmfmac43455-sdio.txt` (2,058 bytes): Raspberry Pi 3B and 3B+ NVRAM
under the chips' generic names. It adds no WHENCE entry for them, and
`copy-firmware.sh` copies only what WHENCE lists, so ROCKNIX's images never
carry them. No catalogued device has a BCM43430 or BCM43455: the GameForce
Ace's AP6256 is a BCM43456, whose files come from `ap6256-firmware`.

The importer now follows the same rule (DEVICE-CATALOG.md 5.1): a file a
patch adds or changes counts as installed only when WHENCE, or the patch's own
WHENCE lines, list it. The two files are left out and listed under
`firmware.json`'s `patch_files_not_installed`. The table above leaves them out
too.

## 7. Headroom on RK3588 and SM8750

- RK3588: 61.98 MiB used of 63.86, **1.9 MiB free**.
- SM8750: 59.55 MiB used of 63.86, **4.3 MiB free**. That includes
  `extra-firmware`'s SM8750 folder, which ROCKNIX's own image leaves out
  today.

A newer linux-firmware tag can grow past that (`rtw89/` is 24.8 MiB in
RK3588's list), and the size cannot change after the family's first card
ships. Both families wait for later waves (RK3588 wave 4, SM8750 wave 3).
Open owner question (DEVICE-CATALOG.md 9, question 11): give them 128 MiB
now, or keep 64 MiB and decide when each family is imported, after measuring
linux-firmware's growth across recent tags.

## 8. Gaps

- **S922X: `meson/vdec/gxl_mpeg12.bin`.** The Meson video decoder
  (`CONFIG_VIDEO_MESON_VDEC=y`) asks for `g12a_vp9.bin`, `g12a_h264.bin` and
  `gxl_mpeg12.bin`. `any.dat`'s `meson/vdec/g12a*.bin` misses the last one
  (16,384 bytes, in linux-firmware `20260309`). To decide per device after
  testing (TODO.md).
- **linux-firmware's growth per tag was not measured.** The free space above
  is for tag `20260309` only. Measuring recent tags confirms the headroom,
  most of all for RK3588 and SM8750 (TODO.md).
- **Firmware asked for before `S00base` mounts info.** A built-in driver that
  asks for its file before `S00base` points the loader at the info FAT does
  not see it (DEVICE-CATALOG.md 6.2): for example SM4450's AW88166 amplifier
  driver, built in (`=y`), with its `aw88166_acf.bin`, and `regulatory.db`
  for a built-in `cfg80211`. ROCKNIX builds some of these files into the kernel
  (`CONFIG_EXTRA_FIRMWARE`, DEVICE-CATALOG.md 6.3); each case needs a test on
  the device (TODO.md). The table counts them on the FAT, so it is an upper
  bound.
- **Qualcomm lists are read, not imported.** H700 and the Qualcomm families'
  figures come from reading their `kernel-firmware.dat` and the
  `extra-firmware` tree, not from a run of `thimsy-import`. The import is the
  authority when it runs.

## 9. Sources

- ROCKNIX `distribution` at tag `20261101`:
  `projects/ROCKNIX/packages/linux-firmware/kernel-firmware/package.mk`
  (`PKG_VERSION`, `post_patch`, `makeinstall_target`),
  `.../kernel-firmware/firmwares/any.dat`, `.../kernel-firmware/extra-firmware/`,
  `.../kernel-firmware/patches/kernel-firmware-02-add-brcmfmac-43xxx-configs.patch`,
  `projects/ROCKNIX/devices/<FAMILY>/config/kernel-firmware.dat`,
  `projects/ROCKNIX/devices/<FAMILY>/options` (`FIRMWARE=`),
  `projects/ROCKNIX/devices/<FAMILY>/linux/linux.aarch64.conf`,
  `projects/ROCKNIX/packages/linux/package.mk` (the built-in blocks), and the
  firmware packages under `projects/ROCKNIX/packages/` (`extra-firmware`,
  `RTL8188FU-firmware`, `esp8089-firmware`, `ap6256-firmware`,
  `ap6611s-firmware`, `g610-mali-csffw`, `iwlwifi-firmware`, `ibt-firmware`).
- linux-firmware tag `20260309`: WHENCE and the tree listings on
  git.kernel.org.
- `ROCKNIX/extra-firmware` at `925dfb5efbe5d6c3ca654f81e3e1f367f8492777`.
- wireless-regdb: `regulatory.db` (6,380 bytes) and `regulatory.db.p7s`
  (1,085 bytes).
- The FAT rule: the installer's `installer/engine/crates/thimsy-engine/src/fatpack.rs`
  (branch `step/linux-cfw`) and `linux/tools/catalog.py` `fat_geometry`.
