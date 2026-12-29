# Firmware sizes per family and the info partition's size

Date: 2026-11-29, updated 2026-11-30 for OA-63. Measured from listings;
nothing was built or run.

The owner asked (2026-11-29): "We can use a 64 megabyte partition for the
firmware, but let's research if there are firmware sizes that exceed 64
megabytes. If there are, we could use different size firmware partitions for
different devices." After the research, the owner decided (OA-61): "Use a
right size approach for firmware in 32 MiB increments." Then OA-62 put only
each device's own firmware on its card, and on 2026-11-30 the owner asked
(OA-63): "Add 32mb of padding for every firmware."

**Answer (OA-63).** Each family's info partition is the smallest 32 MiB step
whose FAT holds the family's **largest single device's list**, measured at the
newest upstream linux-firmware tag (20261124) with any pack that is on by
default for that device, **plus 32 MiB of padding** (section 1). That gives
**64 MiB** for H700, RK3326, RK3399, RK3566, RK3576, RK3588, S922X, SDM845,
SM4450 and SM6115, and **96 MiB** for SM8250, SM8550, SM8650 and SM8750.
RK3566 keeps 64 MiB, so its games start stays at 2474 MiB (since 2026-12-28 a
new card's is behind the grown `data`, CU-DATA-ROOM-2). Every family has
37.1 MiB (SM6115) to 63.5 MiB (RK3399) free at its size.

**Earlier rules, replaced.** OA-61 sized each family from its full list
(everything ROCKNIX installs for it, sections 2 to 8): 32 MiB for H700,
192 MiB for SM8550, 64 MiB for the rest. OA-62's sizing note asked for the
largest device's list with at least 16 MiB free (section 11), which gave 32
or 64 MiB; it was never applied. OA-63 replaces both.

The sizes are in `linux/catalog/families.json` (`info_mib`, with
`info_fixed`), with each family's largest device measured
(`firmware_measured.per_device`, with `default_packs`). `tools/catalog.py
build` reports each family's size, its largest device, the padding and the
free space; `tools/catalog.py check` holds the rule.

## 1. The rule (OA-63)

- **The size.** The smallest multiple of 32 MiB whose FAT (section 3) holds
  the largest single device's list, plus 32 MiB of padding, up to 256 MiB.
  `tools/catalog.py fit_step_mib` finds the step, `right_size_mib` adds the
  padding (`INFO_PADDING_MIB`), and `family_info_size` picks the family's
  largest device.
- **The largest device's list.** The files that device's own hardware loads
  (OA-62, DEVICE-CATALOG.md 4.8), with each pack that is on by default for
  it. The USB adapter pack is on by default for a device whose Wi-Fi comes
  from a USB adapter, so on those devices it counts; a file the device's own
  list already holds counts once. Optional packs that are off are not
  counted; `check` reports whether each fits with the largest list.
- **What is counted** (`catalog.py info_use`, the count `pack_fits` and the
  lock use too): `README.TXT` (4 KiB), `firmware.json` (200 bytes plus 220 a
  name), the licence texts under `LICENCES/`, and every firmware file under
  `firmware/`, each rounded up to whole clusters, with the folders' clusters
  and their long-name entries.
- **From the measured list** (`per_device`: files and bytes) while the lists
  are not imported, or their sizes are not known: the files' bytes in
  clusters, plus one cluster a file for the slack and 64 clusters for the
  folders, as an upper bound, and a bound for the licence texts: 20 texts,
  80,000 bytes. The lists counted name 1 to 13 licence texts each by the
  importer's rule (at most 37,924 bytes); an earlier count for S922X found
  14 texts, 63,379 bytes. Both fit the bound.
- **From the lists themselves** once the import has expanded them and every
  size is known (`catalog.py check --sizes`, or the sizes the lock fetches):
  file by file, the largest of the devices' lists with their default packs.
- **The padding** is room the step does not need: for linux-firmware's growth
  (the largest lists grew by at most 40,184 bytes from 20260309 to 20261124,
  section 11), for changes to a device's list after testing, and for optional
  packs.
- **`info_fixed`.** False for every family now: no card has shipped, so the
  size may still change, and `check` refuses an `info_mib` that is not the
  rule's size. Set it to true when the family's first card ships: the games
  partition starts right after info, and a later release written over a used
  card must leave the old library where D60 finds it (DEVICE-CATALOG.md 6.1).
  From then on the size is kept: a list that grows into the padding is fine,
  and `check` refuses a list that no longer fits the size; files then move to
  packs (DEVICE-CATALOG.md 4.3).
- `check` also refuses an `info_mib` that is not a multiple of 32 MiB.

Per family, measured at linux-firmware 20261124 (section 11), with the free
space at the size by the count above:

| Family | Largest device | Files | Bytes | MiB | Step that holds it | Padding | Size | Free at the size (MiB) |
|---|---|---|---|---|---|---|---|---|
| H700 | anbernic-rg35xx-sp-v2-panel-ddr4 | 6 | 204,442 | 0.19 | 32 MiB | 32 MiB | **64 MiB** | 63.28 |
| RK3326 | gameconsole-r33s, with the USB adapter pack | 65 | 4,872,260 | 4.65 | 32 MiB | 32 MiB | **64 MiB** | 58.70 |
| RK3399 | anbernic-rg552 | 3 | 28,485 | 0.03 | 32 MiB | 32 MiB | **64 MiB** | 63.45 |
| RK3566 | anbernic-rg-arc-s, with the USB adapter pack | 67 | 4,928,933 | 4.70 | 32 MiB | 32 MiB | **64 MiB** | 58.64 |
| RK3576 | anbernic-rg-vita-pro | 7 | 4,035,198 | 3.85 | 32 MiB | 32 MiB | **64 MiB** | 59.62 |
| RK3588 | retro-lite-cm5 | 6 | 2,428,190 | 2.32 | 32 MiB | 32 MiB | **64 MiB** | 61.16 |
| S922X | odroid-go-ultra, with the USB adapter pack | 68 | 4,941,892 | 4.71 | 32 MiB | 32 MiB | **64 MiB** | 58.62 |
| SDM845 | ayn-odin-m0 | 15 | 24,821,984 | 23.67 | 32 MiB | 32 MiB | **64 MiB** | 39.78 |
| SM4450 | anbernic-rg55g1 | 14 | 23,199,691 | 22.12 | 32 MiB | 32 MiB | **64 MiB** | 41.33 |
| SM6115 | mangmi-air-x-mq66 | 22 | 27,617,806 | 26.34 | 32 MiB | 32 MiB | **64 MiB** | 37.10 |
| SM8250 | retroidpocket-rp5 | 14 | 35,216,094 | 33.58 | 64 MiB | 32 MiB | **96 MiB** | 61.59 |
| SM8550 | ayn-thor | 24 | 44,980,626 | 42.90 | 64 MiB | 32 MiB | **96 MiB** | 52.23 |
| SM8650 | ayaneo-ps2 | 25 | 39,251,525 | 37.43 | 64 MiB | 32 MiB | **96 MiB** | 57.69 |
| SM8750 | ayn-odin3 | 20 | 36,552,166 | 34.86 | 64 MiB | 32 MiB | **96 MiB** | 60.29 |

- **The default pack counted.** RK3326's eleven USB adapter products each
  carry `regulatory.db` and its signature (2 files, 7,465 bytes) and the USB
  adapter pack (63 files, 4,864,795 bytes); the R33S is named, the others are
  the same size. The ARC-S carries its own list (5 files, 203,610 bytes) and
  the pack less `rtw88/rtw8821c_fw.bin` (139,472 bytes), which its list
  already holds: 62 files, 4,725,323 bytes. S922X's two devices carry their
  own list (5 files, 77,097 bytes, with the Thimsy addition
  `meson/vdec/gxl_mpeg12.bin`, section 9) and the whole pack. Without the
  pack those families' largest lists are odroid-go2-v11 (0.12 MiB),
  anbernic-rg-ds-plus (0.33 MiB) and odroid-go-ultra (0.07 MiB); the sizes
  are the same.
- **The Thimsy additions (OA-65)** are counted: S922X's
  `meson/vdec/gxl_mpeg12.bin` (16,384 bytes) and SM8750's
  `qcom/gen80000_aqe.fw` (25,044 bytes), both measured at linux-firmware
  20261124. Neither changes a size: S922X stays at the 32 MiB step (64 MiB),
  SM8750 at the 64 MiB step (96 MiB). H700's
  RG35XX 2024 with the pack (4 files, 147,632 bytes) is under the RG35XX SP's
  list.
- **Against the expected sizes** (64 MiB for H700, the Rockchip and Amlogic
  families, SDM845, SM4450 and SM6115; 96 MiB for SM8250, SM8550, SM8650 and
  SM8750): every family matches. Four Snapdragon lists are over 32 MiB
  (33.58 to 42.90 MiB), so they take the 64 MiB step and 96 MiB with the
  padding.
- **With an optional pack on top.** The USB adapter pack added again to the
  largest list (an upper bound for any device of the family with the pack
  on) leaves about 53.9 MiB free at 64 MiB on RK3326, RK3566 and S922X, and
  more on the other Rockchip families and H700 (`check`'s pack lines). The
  Snapdragon pools hold no USB adapter files.
- **Inferred hardware** (DEVICE-CATALOG.md 4.8): the RK3588 CM5 boards
  carry the Intel AX210's files only (OA-65 item 7: one iwlwifi and two ibt
  files), not every Intel card's. If a board's M.2 card turns out not to be
  an AX210, it needs that card's own files instead; even all ten iwlwifi and
  eight ibt files ROCKNIX ships (17.4 MiB) would fit the 32 MiB step, so the
  size would stay 64 MiB.

## 2. Method

Sections 2 to 9 measure each family's full list, the pool its devices' lists
are drawn from (OA-62). OA-61 sized each family from it; OA-63 does not
(section 1). Their sizes and free space are OA-61's, kept for the record.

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

| Size | Cluster | Clusters | Data area | Used by (OA-63) |
|---|---|---|---|---|
| 32 MiB | 1 KiB | 32,623 | 31.86 MiB | none: the step that holds ten families' largest lists |
| 64 MiB | 2 KiB | 32,695 | 63.86 MiB | H700, RK3326, RK3399, RK3566, RK3576, RK3588, S922X, SDM845, SM4450, SM6115 |
| 96 MiB | 4 KiB | 24,547 | 95.89 MiB | SM8250, SM8550, SM8650, SM8750 |
| 128 MiB | 4 KiB | 32,731 | 127.86 MiB | none |
| 160 MiB | 8 KiB | 20,467 | 159.90 MiB | none |
| 192 MiB | 8 KiB | 24,561 | 191.88 MiB | none (OA-61's SM8550) |
| 256 MiB | 8 KiB | 32,749 | 255.85 MiB | none |

96 MiB, worked by hand: 196,608 sectors. 2 KiB clusters would give about
49,000, more than FAT16's 32,768, so the cluster is 4 KiB (8 sectors). Each
FAT is 96 sectors (24,549 entries of 2 bytes, 49,098 bytes); 1 reserved
sector, two FATs and 32 root-directory sectors put the data at sector 225
(byte 115,200), and the 196,383 sectors left make 24,547 clusters,
100,544,512 bytes. The installer's `fatpack.rs` tests check the same values.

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

OA-61's sizes (the full list on every card), not the sizes used now:

| Family | Files | Bytes | MiB | OA-61 size | Used | Free | File by file | Largest device |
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
  it. Thimsy adds that file back from linux-firmware (OA-65 item 6, section
  9).

## 5. The chosen sizes

- **OA-63's sizes** (section 1): **64 MiB** for H700, RK3326, RK3399,
  RK3566, RK3576, RK3588, S922X, SDM845, SM4450 and SM6115; **96 MiB** for
  SM8250, SM8550, SM8650 and SM8750.
- **One size per family.** The card layout (`board/<family>/genimage.cfg`,
  `card.conf`) is per family, so the family's largest device sets it.
- **32 MiB of padding is added.** OA-61 took the smallest step and OA-62
  asked for at least 16 MiB free; OA-63 adds a whole 32 MiB step over the one
  that holds the largest list. The size is fixed only when the family's first
  card ships (`info_fixed`, section 1); until then a newer list moves it to
  the step the rule gives. After that, a list grows into the padding, and one
  that no longer fits moves files to packs.
- **RK3566** stays at 64 MiB. No Linux card has shipped, so the games start
  could still move, but it does not: info is 2408 to 2472 MiB, the image ends
  at 2473 MiB, games starts at 2474 MiB. `board/rk3566/genimage.cfg` has it
  since 2026-11-30 (a FAT16 with 2 KiB clusters, info-fat.md;
  DEVICE-CATALOG.md 6.5). On 2026-12-28 info moved in front of `data`, 2152 to
  2216 MiB, and a new card's games start behind the grown `data`; the size and
  the image's end did not change (CU-DATA-ROOM-1, -2).
- **Where this differs from OA-61.** H700 goes from 32 to 64 MiB (its list is
  0.19 MiB; the padding makes it 64). SM8250, SM8650 and SM8750 go from 64
  to 96 MiB: each card's list is smaller than the family's, but over 32 MiB.
  SM8550 goes from 192 to 96 MiB: each card carries only its own board's
  ADSP images.

## 6. SM8550

SM8550's list is large because `extra-firmware`'s SM8550 folder holds a
separate audio DSP image for each board. The four AYN `adsp.mbn` files are
about 28 MB each (Thor 28,473,688 bytes; Odin 2 Mini and Odin 2 Portal
28,379,480; Odin 2 28,330,328), and `qcom/sm8550/ayaneo/` is 35.8 MiB.
Under OA-61 every card carried all of them, though each device loads only
its own. The largest single device, the AYN Thor, loads 42.90 MiB; the
AYANEO devices load about 35.8 MiB each.

OA-61's 192 MiB held the whole list, with 29.4 MiB free. Under OA-62 each
card carries only its own board's files, so the AYN Thor's 42.90 MiB sets
the size: the 64 MiB step holds it, and with OA-63's padding SM8550 is
96 MiB, with 52.2 MiB free. SM8550 is wave 3 (OpenABL on internal storage),
so nothing ships for it soon.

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

Under OA-61 (the full list on every card) RK3588 had 1.3 MiB free at 64 MiB
and SM8750 4.0 MiB. Under OA-62 and OA-63 each card carries only its own
device's list: RK3588's largest is 2.32 MiB, with 61.2 MiB free at 64 MiB,
and SM8750's is 34.86 MiB, with 60.3 MiB free at 96 MiB (section 1). The
128 MiB question (DEVICE-CATALOG.md 9, question 11) is closed.

## 9. Gaps

- **S922X: `meson/vdec/gxl_mpeg12.bin`, added (OA-65 item 5).** The Meson
  video decoder (`CONFIG_VIDEO_MESON_VDEC=y`) asks for `g12a_vp9.bin`,
  `g12a_h264.bin` and `gxl_mpeg12.bin`. `any.dat`'s `meson/vdec/g12a*.bin`
  misses the last one (16,384 bytes, in linux-firmware `20260309` and
  `20261124`). Both S922X devices now carry it from linux-firmware as a
  Thimsy addition (`families.json`'s `thimsy_additions`, DEVICE-CATALOG.md
  4.8).
- **SM8750: `qcom/gen80000_aqe.fw`, added (OA-65 item 6).** The Adreno 830
  driver asks for it and ROCKNIX's install drops it (section 4). Both SM8750
  devices' lists count it (25,044 bytes at `20261124`); the file reaches
  their cards once the family's list is read.
- **linux-firmware's growth per tag** was measured afterwards
  (firmware-growth.md); OA-62 and OA-63 answered its recommendation. The
  free space in sections 4 and 8 is for tag `20260309` only; section 1's is
  for `20261124`.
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
ROCKNIX's overlay and packages and extra-firmware at 20261101's. The table
gives each family's largest list without packs and the USB adapter pack;
section 1 has the largest list with its default packs, which sets the size.
OA-62's sizing note (the smallest step with at least 16 MiB free, recorded
as `rule_mib`, never applied) is replaced by OA-63 and gone from
`families.json`.

| Family | Largest device, no packs | Files | Bytes at 20261124 | MiB | USB adapter pack |
|---|---|---|---|---|---|
| H700 | anbernic-rg35xx-sp-v2-panel-ddr4 | 6 | 204,442 | 0.19 | 1 file, 139,472 bytes (0.13 MiB) |
| RK3326 | odroid-go2-v11 | 4 | 126,489 | 0.12 | 63 files, 4,864,795 bytes (4.64 MiB) |
| RK3399 | anbernic-rg552 | 3 | 28,485 | 0.03 | 63 files, 4,864,795 bytes (4.64 MiB) |
| RK3566 | anbernic-rg-ds-plus | 6 | 348,530 | 0.33 | 63 files, 4,864,795 bytes (4.64 MiB) |
| RK3576 | anbernic-rg-vita-pro | 7 | 4,035,198 | 3.85 | 63 files, 4,864,795 bytes (4.64 MiB) |
| RK3588 | retro-lite-cm5 | 6 | 2,428,190 | 2.32 | 63 files, 4,864,795 bytes (4.64 MiB) |
| S922X | odroid-go-ultra | 5 | 77,097 | 0.07 | 63 files, 4,864,795 bytes (4.64 MiB) |
| SDM845 | ayn-odin-m0 | 15 | 24,821,984 | 23.67 | none in the pool |
| SM4450 | anbernic-rg55g1 | 14 | 23,199,691 | 22.12 | none in the pool |
| SM6115 | mangmi-air-x-mq66 | 22 | 27,617,806 | 26.34 | none in the pool |
| SM8250 | retroidpocket-rp5 | 14 | 35,216,094 | 33.58 | none in the pool |
| SM8550 | ayn-thor | 24 | 44,980,626 | 42.90 | none in the pool |
| SM8650 | ayaneo-ps2 | 25 | 39,251,525 | 37.43 | none in the pool |
| SM8750 | ayn-odin3 | 20 | 36,552,166 | 34.86 | none in the pool |

- **What grows.** Only in-place updates of a device's named files: from
  20260309 to 20261124 the largest lists grew by 0 to 40,184 bytes (RK3576's
  rtw89 files; SDM845's and SM4450's ath10k `board-2.bin`, 26,412 bytes).
- **Inferred hardware** (DEVICE-CATALOG.md 4.8) is marked in the table
  below: those devices' lists are the research's best guess.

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
| S922X | odroid-go-ultra | 5 | 77,097 | usb-adapter | confirmed |
| S922X | powkiddy-rgb10-max-3-pro | 5 | 77,097 | usb-adapter | confirmed |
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
| SM8750 | ayn-odin3 | 20 | 36,552,166 | built-in | confirmed |
| SM8750 | konkr-pf-elite | 19 | 33,633,230 | built-in | confirmed |

## 12. RetroArch's data in the root image (RA-PATCH)

Not the info partition: this is the root image (EROFS, a 1 GiB slot in
`board/rk3566/genimage.cfg`), noted here as the catch-up plan asks
(DECISIONS.md CU-RA-PATCH-5 to 9). Nothing was downloaded or built, so these
are upper bounds and guesses, measured at the first build (TODO.md, "Catch-up
RA-PATCH").

| What | Where | Size |
|---|---|---|
| `glsl-shaders` at `468f67b6` | `/usr/share/retroarch/shaders/shaders_glsl` | GitHub reports 55 MiB for the repository with its history; the files alone are less *(guess: 20 to 40 MiB)* |
| `slang-shaders` at `279b031c` (only with `BR2_PACKAGE_RETROARCH_SLANG`) | `/usr/share/retroarch/shaders/shaders_slang` | GitHub reports 137 MiB with history; its bezel and LUT textures are most of the files *(guess: 80 to 130 MiB)* |
| `retroarch-assets` v1.22.0, six folders | `/usr/share/retroarch/assets` | GitHub reports 944 MiB with history for the whole repository; the six folders are a small part *(guess: 30 to 60 MiB, the CJK fallback fonts in `pkg` the largest)* |
| Thimsy's presets | beside the sets | under 20 KiB |

EROFS compresses the shader sources well (text); the PNG textures and fonts
hardly. If the root slot gets tight, `BR2_PACKAGE_RETROARCH_SLANG` and the
asset folder list are the switches, each with its consequence in CU-RA-PATCH-6
and 8.

## 13. Sources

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
- The decisions: DECISIONS.md, OA-61, OA-62 and OA-63.

## Browser (parity item 18, 2026-12-20)

WPE WebKit, Cog and their GStreamer subset join every tier's root
(`linux/configs/fragments/features/web-browser.fragment`, CU-BROWSER). No
Buildroot build has run yet, so the root size against the 1 GiB EROFS slot
is **not yet measured**; the first build records it here, and if the root
does not fit, the fallback is the Buildroot recipes with multimedia off,
recorded as a parity gap.
