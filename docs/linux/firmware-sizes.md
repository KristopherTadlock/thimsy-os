# Firmware sizes per family and the info partition's size

Date: 2026-11-29. Measured from listings; nothing was built or run.

The owner asked (2026-11-29): "We can use a 64 megabyte partition for the
firmware, but let's research if there are firmware sizes that exceed 64
megabytes. If there are, we could use different size firmware partitions for
different devices." After the research, the owner decided (OA-61): "Use a
right size approach for firmware in 32 MiB increments."

**Answer.** Each family's info partition is the smallest multiple of 32 MiB
whose FAT holds the family's measured firmware list (section 1). That gives
**32 MiB for H700, 192 MiB for SM8550 and 64 MiB for the other 12
families**. SM8550's full list is 160.2 MiB of files, more than a 160 MiB FAT
holds, so it takes 192 MiB. No single device needs more than 42.9 MiB (the AYN
Thor), and the card layout is per family, so the size is set per family, not
per device. RK3588 (1.3 MiB free) and SM8750 (4.0 MiB free) take the rule's
64 MiB: the rule answers the earlier 128 MiB question.

**OA-62 (2026-11-29).** Each card now carries only its own device's
firmware, and the size is to come from the largest single device's list at
the newest linux-firmware tag with at least 16 MiB free (section 11). That
gives 32 MiB for H700 and the six `any.dat` families and 64 MiB for the seven
Qualcomm families, SM8550 included. It is recorded, not applied: it moves
RK3566 from its planned 64 MiB to 32 MiB, which waits for the owner.

The sizes are in `linux/catalog/families.json` (`info_mib`, with
`info_fixed`), with each family's measured totals (`firmware_measured`).
`tools/catalog.py build` reports each family's right size and free space;
`tools/catalog.py check` holds the rule.

## 1. The rule

- **The size.** The smallest multiple of 32 MiB, up to 256 MiB, whose FAT
  (section 3) holds the list. `tools/catalog.py right_size_mib` computes it.
- **What is counted** (`catalog.py info_use`, the count `pack_fits` and the
  lock use too): `README.TXT` (4 KiB), `firmware.json` (200 bytes plus 220 a
  name), the licence texts under `LICENCES/`, and every firmware file under
  `firmware/`, each rounded up to whole clusters, with the folders' clusters
  and their long-name entries.
- **From the measured totals** while the list is not imported, or its sizes
  are not known: the files' bytes in clusters, plus one cluster a file for the
  slack and 64 clusters for the folders, as an upper bound. A measured total
  leaves out the licence texts, so the count adds a bound for them: 20 texts,
  80,000 bytes. The lists counted here name 1 to 13 licence texts each by the
  importer's rule (at most 37,924 bytes, RK3588); an earlier count for S922X
  found 14 texts, 63,379 bytes. Both fit the bound.
- **From the list itself** once the import has expanded it and every size is
  known (`catalog.py check --sizes`, or the sizes the lock fetches): file by
  file. A family's size is then the largest its devices' default lists need.
- **`info_fixed`.** False for every family now: no card has shipped, so the
  size may still change, and `check` refuses an `info_mib` that is not the
  right size. Set it to true when the family's first card ships: the games
  partition starts right after info, and a later release written over a used
  card must leave the old library where D60 finds it (DEVICE-CATALOG.md 6.1).
  From then on the size is kept, and `check` refuses a list that outgrows it:
  the list is then narrowed to per-device lists, or files move to packs
  (DEVICE-CATALOG.md 4.3).
- `check` also refuses an `info_mib` that is not a multiple of 32 MiB.

## 2. Method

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
  installed bytes (section 7).
- Each family's file list was also counted file by file, with the licence
  texts WHENCE names for its files, by the same `catalog.py` functions, as a
  check on the upper bound (the last free column in section 4).

## 3. The FAT's shape

The info FAT follows the installer's `fatpack.rs` rule, which
`tools/catalog.py fat_geometry` and `tools/card_image.py` use too
(DEVICE-CATALOG.md 6.1): 512-byte sectors, 1 reserved sector, 2 FATs, 512
root entries, FAT16 from 16 MiB, and the smallest power-of-two cluster that
gives a FAT16 of 4,101 to 32,768 clusters. The cluster doubles each time the
count would pass 32,768.

| Size | Cluster | Clusters | Data area | Used by |
|---|---|---|---|---|
| 32 MiB | 1 KiB | 32,623 | 31.86 MiB | H700 |
| 64 MiB | 2 KiB | 32,695 | 63.86 MiB | 12 families |
| 96 MiB | 4 KiB | 24,547 | 95.89 MiB | none |
| 128 MiB | 4 KiB | 32,731 | 127.86 MiB | none |
| 160 MiB | 8 KiB | 20,467 | 159.90 MiB | none |
| 192 MiB | 8 KiB | 24,561 | 191.88 MiB | SM8550 |
| 256 MiB | 8 KiB | 32,749 | 255.85 MiB | none |

A larger cluster wastes more per file: about 0.3 MiB for 300 files at
64 MiB (273,981 bytes on RK3566), about 0.5 MiB for SM8550's 133 files at
192 MiB.

## 4. Per family

Files, bytes and MiB: everything ROCKNIX installs for the family. Used and
free: the info FAT at the right size, by the rule's count from the measured
totals (section 1). File by file: the free space when each file is counted on
its own, with its licence texts. Largest device: the bytes of the files that
one device loads, as its device tree and kernel config show, regulatory.db
included, before cluster rounding (`largest_device.needed_bytes`).

| Family | Files | Bytes | MiB | Right size | Used | Free | File by file | Largest device |
|---|---|---|---|---|---|---|---|---|
| H700 | 15 | 210,118 | 0.20 | 32 MiB | 0.45 | 31.41 | 31.63 | anbernic-rg35xx-sp-v2-panel-ddr3, 0.19 MiB |
| RK3326 | 295 | 43,888,100 | 41.85 | 64 MiB | 42.87 | 20.99 | 21.55 | odroid-go2-v11, 0.12 MiB |
| RK3399 | 292 | 43,708,628 | 41.68 | 64 MiB | 42.69 | 21.17 | 21.73 | anbernic-rg552, 0.02 MiB |
| RK3566 | 293 | 43,853,548 | 41.82 | 64 MiB | 42.83 | 21.03 | 21.59 | anbernic-rg-ds-plus, 0.33 MiB |
| RK3576 | 292 | 43,708,628 | 41.68 | 64 MiB | 42.69 | 21.17 | 21.73 | anbernic-rg-vita-pro, 1.63 MiB |
| RK3588 | 371 | 64,368,327 | 61.39 | 64 MiB | 62.56 | 1.29 | 1.89 | retro-lite-cm5, 2.31 MiB |
| S922X | 292 | 43,708,628 | 41.68 | 64 MiB | 42.69 | 21.17 | 21.73 | odroid-go-ultra, 0.07 MiB |
| SDM845 | 22 | 34,197,058 | 32.61 | 64 MiB | 33.03 | 30.82 | 31.17 | ayn-odin-m0, 23.65 MiB |
| SM4450 | 20 | 48,966,700 | 46.70 | 64 MiB | 47.12 | 16.74 | 17.09 | anbernic-rg55g1, 22.10 MiB |
| SM6115 | 40 | 50,665,671 | 48.32 | 64 MiB | 48.78 | 15.08 | 15.44 | mangmi-air-x-mq66, 26.34 MiB |
| SM8250 | 20 | 50,837,310 | 48.48 | 64 MiB | 48.90 | 14.96 | 15.30 | retroidpocket-rp5, 33.58 MiB |
| SM8550 | 133 | 167,933,203 | 160.15 | 192 MiB | 162.46 | 29.42 | 30.95 | ayn-thor, 42.90 MiB |
| SM8650 | 29 | 42,911,408 | 40.92 | 64 MiB | 41.36 | 22.50 | 22.85 | ayaneo-ps2, 37.43 MiB |
| SM8750 | 39 | 62,281,491 | 59.40 | 64 MiB | 59.85 | 4.00 | 4.37 | ayn-odin3, 34.86 MiB |

The step below each right size is too small: 32 MiB misses the 64 MiB
families by 1.0 MiB (SDM845) to 30.2 MiB (RK3588), and 160 MiB misses SM8550
by 2.6 MiB.

Notes on the rows:

- **H700**: ROCKNIX builds all of it into the kernel (Wi-Fi, Bluetooth, the
  panel files), so its info FAT may carry none of it; counted on the FAT, it
  still takes the smallest step.
- **The `any.dat` families** (RK3326, RK3399, RK3566, RK3576, S922X) carry the
  same 42 MiB: USB adapter firmware, `brcm/*` and `rt*/*`. `rtw89/` alone is
  24.8 MiB. RK3326 adds `esp8089-firmware`; RK3566 adds `extra-firmware`'s
  `aw88166_acf.bin` (144,920 bytes). RK3399's `RTL8188FU-firmware` adds no
  bytes: it replaces linux-firmware's `rtlwifi/rtl8188fufw.bin` with a file of
  the same size (21,020 bytes), so RK3399's totals equal RK3576's and S922X's.
- **RK3588** carries about 19.7 MiB more than the other Rockchip families: the
  `iwlwifi-firmware` and `ibt-firmware` packages, a root copy of each
  `rtl_bt/*.bin` (ROCKNIX links them; a FAT has no links), and the
  `ap6256-firmware`, `ap6611s-firmware` and `g610-mali-csffw` packages.
- **SDM845** is 1.0 MiB over 32 MiB. ROCKNIX builds 18.3 MiB of the AYN
  Odin's files into its kernel, so a narrowed list may fit 32 MiB once the
  family is imported; the rule then gives the smaller size, as long as no card
  has shipped.
- **SM8750** counts `extra-firmware`'s SM8750 folder, which ROCKNIX's own
  SM8750 image leaves out (`FIRMWARE=""` in its options). Its
  `kernel-firmware.dat` also loses its last line (`qcom/gen80000_aqe.fw`,
  25,044 bytes) because that line has no newline and `while read -r` drops
  it.

## 5. The chosen sizes

- **32 MiB** for H700, **192 MiB** for SM8550, **64 MiB** for RK3326, RK3399,
  RK3566, RK3576, RK3588, S922X, SDM845, SM4450, SM6115, SM8250, SM8650 and
  SM8750. Each family's full list fits, so the first pass (every device gets
  everything ROCKNIX installs for its family) works unchanged.
- **One size per family.** The card layout (`board/<family>/genimage.cfg`,
  `card.conf`) is per family, and the largest single device in any family
  needs 42.9 MiB. Per-device sizes would add layouts and change no answer.
- **No room for growth is added.** The rule takes the smallest step. The size
  is fixed only when the family's first card ships (`info_fixed`, section 1);
  until then a newer list moves it to the step the rule gives. After that, a
  list that outgrows its size is narrowed to per-device lists or moved to
  packs.
- **RK3566** stays at 64 MiB. No Linux card has shipped, so the games start
  can still move: info is 2408 to 2472 MiB, the image ends at 2473 MiB, games
  starts at 2474 MiB. `board/rk3566/genimage.cfg` still has the 1 MiB FAT12;
  the layout change is remaining work (DEVICE-CATALOG.md 6.5).
- **Where this differs from the research before OA-61.** The research proposed
  64 MiB for 13 families and 256 MiB for SM8550; OA-61's text names 160 MiB
  for SM8550. By the rule's count, H700 takes 32 MiB, and SM8550 takes
  192 MiB: its 167,933,203 bytes of files are more than a 160 MiB FAT's
  159.90 MiB data area.

## 6. SM8550

SM8550's list is large because `extra-firmware`'s SM8550 folder holds a
separate audio DSP image for each board. The four AYN `adsp.mbn` files are
about 28 MB each (Thor 28,473,688 bytes; Odin 2 Mini and Odin 2 Portal
28,379,480; Odin 2 28,330,328), and `qcom/sm8550/ayaneo/` is 35.8 MiB.
Every device gets all of them in the first pass, but each device loads only
its own. The largest single device, the AYN Thor, loads 42.90 MiB; the
AYANEO devices load about 35.8 MiB each.

192 MiB keeps the first-pass rule, with 29.4 MiB free. With each board's DSP
images in a pack or in per-device lists (DEVICE-CATALOG.md 4.3), 64 MiB would
do; that needs per-device testing first. SM8550 is wave 3 (OpenABL on
internal storage), so nothing ships for it soon, and the rule gives the new
size if its list narrows before then.

## 7. Broadcom: the two patch files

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
`firmware.json`'s `patch_files_not_installed`. The tables above leave them out
too.

## 8. Headroom on RK3588 and SM8750

- RK3588: 62.56 MiB used of 63.86, **1.3 MiB free** by the rule's count
  (1.9 MiB counted file by file).
- SM8750: 59.85 MiB used of 63.86, **4.0 MiB free** (4.4 MiB file by file).
  That includes `extra-firmware`'s SM8750 folder, which ROCKNIX's own image
  leaves out today.

The 128 MiB question (DEVICE-CATALOG.md 9, question 11) is closed by OA-61:
both take the rule's 64 MiB. A newer linux-firmware tag can grow past that
(`rtw89/` is 24.8 MiB in RK3588's list); until the family's first card ships
the rule then gives the next step (96 MiB), and after it the list is narrowed or moved to
packs. Both families wait for later waves (RK3588 wave 4, SM8750 wave 3).
Measuring linux-firmware's growth across recent tags first is still to do
(TODO.md).

## 9. Gaps

- **S922X: `meson/vdec/gxl_mpeg12.bin`.** The Meson video decoder
  (`CONFIG_VIDEO_MESON_VDEC=y`) asks for `g12a_vp9.bin`, `g12a_h264.bin` and
  `gxl_mpeg12.bin`. `any.dat`'s `meson/vdec/g12a*.bin` misses the last one
  (16,384 bytes, in linux-firmware `20260309`). To decide per device after
  testing (TODO.md).
- **linux-firmware's growth per tag was not measured.** The free space above
  is for tag `20260309` only (TODO.md).
- **Firmware asked for before `S00base` mounts info.** A built-in driver that
  asks for its file before `S00base` points the loader at the info FAT does
  not see it (DEVICE-CATALOG.md 6.2): for example SM4450's AW88166 amplifier
  driver, built in (`=y`), with its `aw88166_acf.bin`, and `regulatory.db`
  for a built-in `cfg80211`. ROCKNIX builds some of these files into the kernel
  (`CONFIG_EXTRA_FIRMWARE`, DEVICE-CATALOG.md 6.3); each case needs a test on
  the device (TODO.md). The tables count them on the FAT, so they are an upper
  bound.
- **Qualcomm lists are read, not imported.** H700 and the Qualcomm families'
  figures come from reading their `kernel-firmware.dat` and the
  `extra-firmware` tree, not from a run of `thimsy-import`. The import is the
  authority when it runs.

## 11. Per device (OA-62)

Each device's list is the pool files its own hardware loads
(DEVICE-CATALOG.md 4.8: `catalog/components.json`, `catalog/hardware.json`).
Each list was measured at linux-firmware **20261124**, the newest upstream
tag known (firmware-growth.md): linux-firmware files at that tag's sizes,
ROCKNIX's overlay and packages and extra-firmware at 20261101's. Counted
with the same `info_use` as section 1, from the device's file count and bytes
with the licence bound. The rule's size is the smallest 32 MiB step with at
least 16 MiB left free. Optional packs are not counted in the size; the USB
adapter pack is shown with the free space it would leave.

| Family | Largest device | Files | Bytes at 20261124 | MiB | Rule's size | Free at it (MiB) | Size now | USB adapter pack |
|---|---|---|---|---|---|---|---|---|
| H700 | anbernic-rg35xx-sp-v2-panel-ddr4 | 6 | 204,442 | 0.19 | 32 MiB | 31.43 | 32 MiB | 1 file, 139,472 bytes (0.13 MiB); 31.29 MiB free with it at the rule's size |
| RK3326 | odroid-go2-v11 | 4 | 126,489 | 0.12 | 32 MiB | 31.50 | 64 MiB | 63 files, 4,864,795 bytes (4.64 MiB); 26.79 MiB free with it at the rule's size |
| RK3399 | anbernic-rg552 | 3 | 28,485 | 0.03 | 32 MiB | 31.60 | 64 MiB | 63 files, 4,864,795 bytes (4.64 MiB); 26.88 MiB free with it at the rule's size |
| RK3566 | anbernic-rg-ds-plus | 6 | 348,530 | 0.33 | 32 MiB | 31.29 | 64 MiB | 63 files, 4,864,795 bytes (4.64 MiB); 26.58 MiB free with it at the rule's size |
| RK3576 | anbernic-rg-vita-pro | 7 | 4,035,198 | 3.85 | 32 MiB | 27.77 | 64 MiB | 63 files, 4,864,795 bytes (4.64 MiB); 23.06 MiB free with it at the rule's size |
| RK3588 | retro-lite-cm5 | 6 | 2,428,190 | 2.32 | 32 MiB | 29.31 | 64 MiB | 63 files, 4,864,795 bytes (4.64 MiB); 24.59 MiB free with it at the rule's size |
| S922X | odroid-go-ultra | 4 | 60,713 | 0.06 | 32 MiB | 31.57 | 64 MiB | 63 files, 4,864,795 bytes (4.64 MiB); 26.85 MiB free with it at the rule's size |
| SDM845 | ayn-odin-m0 | 15 | 24,821,984 | 23.67 | 64 MiB | 39.78 | 64 MiB | none in the pool |
| SM4450 | anbernic-rg55g1 | 14 | 23,199,691 | 22.12 | 64 MiB | 41.33 | 64 MiB | none in the pool |
| SM6115 | mangmi-air-x-mq66 | 22 | 27,617,806 | 26.34 | 64 MiB | 37.10 | 64 MiB | none in the pool |
| SM8250 | retroidpocket-rp5 | 14 | 35,216,094 | 33.58 | 64 MiB | 29.87 | 64 MiB | none in the pool |
| SM8550 | ayn-thor | 24 | 44,980,626 | 42.90 | 64 MiB | 20.54 | 192 MiB | none in the pool |
| SM8650 | ayaneo-ps2 | 25 | 39,251,525 | 37.43 | 64 MiB | 26.00 | 64 MiB | none in the pool |
| SM8750 | ayn-odin3 | 19 | 36,527,122 | 34.83 | 64 MiB | 28.61 | 64 MiB | none in the pool |

- **Differences from the expected sizes** ("H700 32, every other family 64"):
  the `any.dat` families come out at **32 MiB**, not 64. Their largest
  device needs at most 3.85 MiB (the RG Vita Pro, every rtw89 format kept),
  so 32 MiB leaves 27.8 to 31.6 MiB free. RK3566's largest (the RG DS Plus)
  needs 0.33 MiB. SM8550 comes out at 64 MiB (the AYN Thor, 42.90 MiB, 20.54
  MiB free), as expected.
- **Not applied.** RK3566's layout plan is a 64 MiB info (games at 2474 MiB);
  the rule would make it 32 MiB. The sizes in `info_mib` stay OA-61's until
  the owner decides. `families.json` records each family's
  `firmware_measured.per_device` (device, files, bytes, tag, `rule_mib`) and
  `packs`; `tools/catalog.py check` notes the rule's size where it differs
  and whether each pack fits with the largest device's list.
- **What grows.** Only in-place updates of a device's named files: from
  20260309 to 20261124 the largest lists grew by 0 to 40,184 bytes (RK3576's
  rtw89 files; SDM845's and SM4450's ath10k `board-2.bin`, 26,412 bytes).
- **Inferred hardware** (DEVICE-CATALOG.md 4.8) is marked in the table
  below: those devices' lists are the research's best guess. If the RK3588
  CM5 boards' M.2 cards are not AX210s, they need other Intel files: all ten
  iwlwifi and eight ibt files ROCKNIX ships are 17.4 MiB, which leaves under
  16 MiB free at 32 MiB, so the rule would give RK3588 64 MiB.

Every product (DDR3 and DDR4 images share their numbers):

| Family | Product | Files | Bytes at 20261124 | Wi-Fi | Hardware |
|---|---|---|---|---|---|
| H700 | anbernic-rg35xx-plus | 6 | 204,305 | built-in | confirmed |
| H700 | anbernic-rg35xx-plus-rev6-panel | 6 | 204,141 | built-in | confirmed |
| H700 | anbernic-rg35xx-pro | 6 | 204,305 | built-in | confirmed |
| H700 | anbernic-rg35xx-h | 6 | 204,305 | built-in | confirmed |
| H700 | anbernic-rg35xx-h-rev6-panel | 6 | 204,141 | built-in | confirmed |
| H700 | anbernic-rg35xx-sp | 6 | 204,305 | built-in | confirmed |
| H700 | anbernic-rg35xx-sp-v2-panel | 6 | 204,442 | built-in | confirmed |
| H700 | anbernic-rg35xx-2024 | 3 | 8,160 | usb-adapter | inferred |
| H700 | anbernic-rg35xx-2024-rev6-panel | 3 | 7,996 | usb-adapter | inferred |
| H700 | anbernic-rg40xx-h | 6 | 204,275 | built-in | confirmed |
| H700 | anbernic-rg40xx-h-v2-panel | 6 | 204,437 | built-in | confirmed |
| H700 | anbernic-rg40xx-v | 6 | 204,275 | built-in | confirmed |
| H700 | anbernic-rg40xx-v-v2-panel | 6 | 204,437 | built-in | confirmed |
| H700 | anbernic-rgcubexx | 6 | 204,236 | built-in | confirmed |
| H700 | anbernic-rg28xx | 6 | 203,997 | built-in | inferred |
| H700 | anbernic-rg34xx | 6 | 204,167 | built-in | confirmed |
| H700 | anbernic-rg34xx-sp | 6 | 204,172 | built-in | confirmed |
| H700 | anbernic-rg34xx-sp-v2-panel | 6 | 204,436 | built-in | confirmed |
| H700 | anbernic-rg-sp | 6 | 204,436 | built-in | confirmed |
| RK3326 | anbernic-rg351m | 3 | 28,485 | built-in | inferred |
| RK3326 | anbernic-rg351v | 3 | 28,485 | built-in | inferred |
| RK3326 | gameconsole-r33s | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | gameconsole-r36s | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | magicx-xu10 | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | odroid-go2 | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | odroid-go2-v11 | 4 | 126,489 | built-in | confirmed |
| RK3326 | odroid-go3 | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | powkiddy-rgb10 | 4 | 126,489 | built-in | confirmed |
| RK3326 | powkiddy-rgb10x | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | powkiddy-rgb20s | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | magicx-xu-mini-m | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | gameconsole-eeclone | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | batlexp-g350 | 2 | 7,465 | usb-adapter | confirmed |
| RK3326 | gkd-pixel2 | 2 | 7,465 | usb-adapter | confirmed |
| RK3399 | anbernic-rg552 | 3 | 28,485 | built-in | inferred |
| RK3566 | anbernic-rg-arc-d | 5 | 203,610 | built-in | confirmed |
| RK3566 | anbernic-rg-arc-s | 5 | 203,610 | usb-adapter | inferred |
| RK3566 | anbernic-rg353p | 5 | 203,610 | built-in | confirmed |
| RK3566 | anbernic-rg353ps | 5 | 203,610 | built-in | confirmed |
| RK3566 | anbernic-rg353v | 5 | 203,610 | built-in | confirmed |
| RK3566 | anbernic-rg353vs | 5 | 203,610 | built-in | confirmed |
| RK3566 | anbernic-rg503 | 5 | 203,610 | built-in | confirmed |
| RK3566 | powkiddy-rgb10max3 | 5 | 85,384 | built-in | confirmed |
| RK3566 | powkiddy-rgb20-pro | 5 | 203,610 | built-in | confirmed |
| RK3566 | powkiddy-rgb20sx | 5 | 85,384 | built-in | confirmed |
| RK3566 | powkiddy-rgb30 | 5 | 203,610 | built-in | confirmed |
| RK3566 | powkiddy-rk2023 | 5 | 203,610 | built-in | confirmed |
| RK3566 | powkiddy-x55 | 5 | 203,610 | built-in | confirmed |
| RK3566 | powkiddy-x35s | 5 | 203,610 | built-in | confirmed |
| RK3566 | anbernic-rg-ds | 5 | 203,610 | built-in | confirmed |
| RK3566 | anbernic-rg-ds-plus | 6 | 348,530 | built-in | confirmed |
| RK3576 | anbernic-rg-vita-pro | 7 | 4,035,198 | built-in | inferred |
| RK3588 | gameforce-ace | 7 | 819,753 | built-in | confirmed |
| RK3588 | retro-lite-cm5 | 6 | 2,428,190 | built-in | inferred |
| RK3588 | retroled-cm5 | 6 | 2,428,190 | built-in | inferred |
| S922X | odroid-go-ultra | 4 | 60,713 | usb-adapter | confirmed |
| S922X | powkiddy-rgb10-max-3-pro | 4 | 60,713 | usb-adapter | confirmed |
| SDM845 | ayn-odin-m0 | 15 | 24,821,984 | built-in | confirmed |
| SDM845 | ayn-odin-m2 | 15 | 24,821,984 | built-in | confirmed |
| SM4450 | anbernic-rg55g1 | 14 | 23,199,691 | built-in | confirmed |
| SM4450 | retroid-pocket-classic | 14 | 23,045,571 | built-in | confirmed |
| SM4450 | retroid-pocket-classic-revq | 14 | 23,045,571 | built-in | confirmed |
| SM4450 | retroid-pocket-classic-6-revq | 14 | 23,045,571 | built-in | confirmed |
| SM6115 | mangmi-air-x-mq66 | 22 | 27,617,806 | built-in | confirmed |
| SM6115 | mangmi-air-x-mq66b | 21 | 27,486,734 | built-in | confirmed |
| SM6115 | mangmi-air-x-mq65 | 21 | 27,486,734 | built-in | confirmed |
| SM6115 | mangmi-air-y | 21 | 27,486,734 | built-in | confirmed |
| SM6115 | retroid-pocket-duo-lite | 17 | 23,061,388 | built-in | confirmed |
| SM8250 | retroidpocket-rp5 | 14 | 35,216,094 | built-in | confirmed |
| SM8250 | retroidpocket-rp5-visionox | 14 | 35,216,094 | built-in | confirmed |
| SM8250 | retroidpocket-flip2 | 14 | 35,216,094 | built-in | confirmed |
| SM8250 | retroidpocket-flip2-visionox | 14 | 35,216,094 | built-in | confirmed |
| SM8250 | retroidpocket-rpmini | 14 | 35,216,094 | built-in | confirmed |
| SM8250 | retroidpocket-rpminiv2 | 14 | 35,216,094 | built-in | confirmed |
| SM8250 | ayn-thorlite | 14 | 33,321,714 | built-in | confirmed |
| SM8250 | mangmi-pocket-max | 14 | 35,216,094 | built-in | confirmed |
| SM8250 | mangmi-air-y-pro | 14 | 35,216,094 | built-in | confirmed |
| SM8550 | ayn-odin2 | 24 | 44,836,618 | built-in | confirmed |
| SM8550 | ayn-odin2portal | 24 | 44,885,770 | built-in | confirmed |
| SM8550 | ayn-odin2mini | 24 | 44,885,722 | built-in | confirmed |
| SM8550 | ayn-thor | 24 | 44,980,626 | built-in | confirmed |
| SM8550 | ayaneo-pocketace | 78 | 37,492,332 | built-in | confirmed |
| SM8550 | ayaneo-pocketdmg | 78 | 37,492,332 | built-in | confirmed |
| SM8550 | ayaneo-pocketevo | 78 | 37,492,332 | built-in | confirmed |
| SM8550 | ayaneo-pocketds | 78 | 37,492,332 | built-in | confirmed |
| SM8550 | ayaneo-pocketsmini | 78 | 37,492,332 | built-in | confirmed |
| SM8550 | ayaneo-pockets2k | 78 | 37,492,332 | built-in | confirmed |
| SM8550 | ayaneo-pockets1k | 78 | 37,492,332 | built-in | confirmed |
| SM8550 | retroidpocket-rp6 | 24 | 44,836,618 | built-in | confirmed |
| SM8550 | retroidpocket-rp6-top-dpad | 24 | 44,836,618 | built-in | confirmed |
| SM8550 | retroidpocket-rpnova | 24 | 44,836,618 | built-in | confirmed |
| SM8650 | ayaneo-ps2 | 25 | 39,251,525 | built-in | confirmed |
| SM8650 | konkr-pf | 25 | 39,251,525 | built-in | confirmed |
| SM8750 | ayn-odin3 | 19 | 36,527,122 | built-in | confirmed |
| SM8750 | konkr-pf-elite | 18 | 33,608,186 | built-in | confirmed |

## 10. Sources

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
- The decision: DECISIONS.md, OA-61.
