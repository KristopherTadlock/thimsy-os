# The Linux device catalog and the firmware pack

Date: 2026-11-29. Design only: nothing here is built, run or tested yet.
Revised the same day after a review (section 10 lists what changed).

This file is the fork's half of one design. The installer's half, the
step-by-step "Linux custom firmware" flow that writes a card, is
`installer/docs/linux-cfw-flow.md` in the installer repository (branch
`step/linux-cfw`, cut from `universal-installer`). Read both together.

It follows the owner's decisions of 2026-11-29:

1. A device catalog sources firmware for each device on its own, to use the
   best firmware per device. First pass: linux-firmware plus ROCKNIX's fixes
   for that device, adjusted per device after testing. Licences are recorded,
   not enforced: nothing is left out for its licence. This replaces decision
   24's licence gate for the Linux build (DECISIONS.md D24; the importer's
   `firmware.py` still applies it today).
2. The Thimsy installer uses the catalog to source the firmware as it makes
   the card for the user.
3. The installer gets a step-by-step Linux custom-firmware flow (the other
   file).
4. For now a Linux boot card boots only on a perfect device match (OA-55's
   "Boot card match", the board-check item in TODO.md). Section 7 says how.

It keeps the card rules already decided: the SD-only principle (nothing is
written to internal storage), D13 (one card assembler, in the installer's
engine, also used by the release build; plain images only for certified
devices), D25 (tier root, GPU pack, hardware pack), D26 (waves, a status per
product), OA-2 and OA-33 (the info FAT, hidden after the first boot), OA-7
and device-safety-2 (an existing games library is never formatted by D60;
the image ends before the games start), OA-9 (pinned GPT GUIDs in the image,
random ones on each card), OA-55 Q10 and OA-58 (the boot card's exFAT is the
library), OA-56.

## 1. Summary

- **One source of truth: the fork.** `thimsy-import` reads ROCKNIX's tree and
  writes each family's firmware lists; Thimsy's hand-written overrides sit
  beside them; `tools/catalog.py build` merges both into
  `linux/catalog/catalog.json` (committed, no hashes). At release time
  `tools/catalog.py lock` pins every firmware file and every card part by URL,
  size and sha256 and writes the release asset `thimsy-linux-<release>-cards.json`.
  The installer reads only that file. It never edits it.
- **The first pass gives each device everything ROCKNIX installs for its
  family**, after ROCKNIX's own fixes. Narrowing per device comes later,
  after testing, through overrides. On RK3566 that is about 42 MiB.
- **Firmware lives in the info partition**, entry 5, the FAT that OA-2 put on
  every card. It grows from 1 MiB to a size per family (OA-63): the
  smallest 32 MiB step that holds the family's largest single device's list,
  plus 32 MiB of padding: 64 MiB on RK3566 and nine other families, 96 MiB
  on SM8250, SM8550, SM8650 and SM8750 (measured in
  [firmware-sizes.md](firmware-sizes.md)). It becomes FAT16. Its bytes
  follow one written spec (6.1.1), which both the installer's engine and
  `tools/card_image.py` implement. `S00base`
  mounts it read-only and points the kernel's firmware loader at it before
  any module loads.
- **The release publishes each device's card as parts** (D13): the
  bootloader, the boot FIT, the root, the data partition, each with its
  bmap, plus the family layout. The installer's engine assembles the card
  from them. Complete images are published only for certified devices.
- **Every ROCKNIX product has a catalog entry** with a status: `imported`,
  `catalogued` or `deferred` (with the reason). The installer offers only
  imported devices that have published parts and a board identity (section
  7), each its own exact model.

## 2. What exists today

- `linux/tools/thimsy-import/thimsy_import/firmware.py` reads three ROCKNIX
  sources per family: `devices/<FAMILY>/config/kernel-firmware.dat`, the
  family's `CONFIG_EXTRA_FIRMWARE` block in `packages/linux/package.mk`, and
  the `FIRMWARE=` option. It applies D24 (ship a file only when linux-firmware's
  WHENCE names a licence; everything else `exclude`, `fetch_candidate`) and
  writes `generated/<family>/firmware.json` and `linux-firmware.fragment`.
  Tests: `linux/tests/thimsy_import/test_firmware.py`.
- `generated/<family>/catalog.json` lists the family's products (id, DTB,
  images, model, model source). Device descriptors are
  `board/<family>/devices/<id>.json` (`schema/device.schema.json` with its
  block files in `schema/device.d/`, CU-REG-BUILD-5; `catalog.py check`
  holds each imported device's file to it; `status`
  is `imported|built|boots|works|certified`). Only the RG ARC-D and RG ARC-S
  have one. The ARC-D has Wi-Fi and Bluetooth (an RTL8821CS: Wi-Fi on SDIO,
  Bluetooth on uart1, both in mainline's rgxx3 dtsi at 7.3.5; BUILD-14); the
  ARC-S has neither.
- The card (IMPLEMENTATION E.6, `board/rk3566/genimage.cfg`): raw
  `idbloader` at 32 KiB, `uboot`, `boot`, `root` (EROFS, read-only), `data`
  (ext4, `/storage`), `info` (64 MiB FAT16 `THIMSY-INFO` with `README.TXT`
  and an empty `firmware/`, made byte by byte by `tools/card_image.py info`
  by [info-fat.md](info-fat.md); in front of `data` on the disk), image end
  at 2473 MiB, then `games` (exFAT) made by `D60firstboot` behind `data`,
  which on a new card first grows to at most 4 GiB (DECISIONS.md
  CU-DATA-ROOM-1, -2; at 2474 MiB on every card made before). Until 2026-11-30 info was a
  1 MiB FAT12 with `README.TXT` only, the image ended at 2410 MiB and games
  started at 2411 MiB (QEMU's disk keeps that layout). `gpt_check.py`
  checks every cfg and image. GUIDs are pinned per release and device
  (`card_image.py cfg`), and `D60firstboot` step R makes them random on a
  card's first boot.
- The per-device parts already exist in the build: `post-image.d` makes
  `cards/<id>/rootfs.erofs` (the tier root with the GPU pack, the hardware
  pack's modules, the family overlay and `device.json`), `cards/<id>/data.ext4`,
  `boot.img` and the family's `idbloader.img` and `u-boot.itb`; genimage puts
  them together.
- G8-2: each device's root gets the hardware pack's `usr/lib/firmware`
  (the files that passed D24).
- The image has no uevent module loading but for USB Wi-Fi sticks, whose
  drivers thimsy-session loads (`linux/docs/session.md`, "USB Wi-Fi
  sticks"): `S03modules` loads device.json's `modules` after `S00base`.

## 3. What ROCKNIX does (tag 20261101)

Read on 2026-11-29 from ROCKNIX's GitHub at tag `20261101`: raw files, the
contents API and the recursive tree API. The importer's own reading of a
checkout is the authority; anything below that the import contradicts is
corrected there.

- `projects/ROCKNIX/packages/linux-firmware/kernel-firmware/package.mk`:
  linux-firmware `PKG_VERSION="20260309"`. Its `post_patch` runs
  linux-firmware's `copy-firmware.sh` into the copied tree, then copies the
  package's own `extra-firmware/` folder over it (overwriting upstream files
  of the same path). At the tag that overlay holds 22 files, 370,761 bytes:
  `cirrus/` (4 CS35L41 files), `panels/` (10 H700 `.panel` files) and
  `rtl_bt/` (`rtl8723ds`, `rtl8723fu`, `rtl8761b`, `rtl8852bs` firmware and
  configs). Its `patches/` holds one patch, which adds
  `brcm/brcmfmac43430-sdio.txt` and `brcm/brcmfmac43455-sdio.txt` (Raspberry
  Pi 3B and 3B+ NVRAM, from LibreELEC in 2018) but no WHENCE entry for them,
  so `copy-firmware.sh` never copies them and ROCKNIX's images do not carry
  them. No catalogued device has a BCM43430 or BCM43455 (the GameForce Ace's
  AP6256 is a BCM43456, from `ap6256-firmware`). The importer leaves them
  out too (5.1).
- `makeinstall_target` builds one list of `.dat` files:
  1. `config/kernel-firmware.dat` if `find_file_path` finds one; else the
     package's `firmwares/any.dat` and `firmwares/${TARGET_ARCH}.dat`;
  2. then `projects/ROCKNIX/config/kernel-firmware-any.dat` and
     `kernel-firmware-${TARGET_ARCH}.dat`;
  3. then `projects/ROCKNIX/devices/<FAMILY>/config/kernel-firmware-any.dat`
     and `kernel-firmware-${TARGET_ARCH}.dat`.

  A list that does not exist is skipped (`[ -f ] || continue`). Each line
  that is not empty, a comment or indented is a pattern: the shell expands it
  inside the copied tree and `find` walks each match, so `rt*/*` takes every
  file under every top-level folder whose name starts with `rt`, at any
  depth. A pattern that matches nothing stops the build. Every file is
  copied with `cp -L`, so a WHENCE `Link:` becomes a full copy of its target.
- `find_file_path config/kernel-firmware.dat` searches, first match wins:
  `projects/ROCKNIX/devices/<FAMILY>/packages/kernel-firmware/`,
  `projects/ROCKNIX/devices/<FAMILY>/`, `projects/ROCKNIX/packages/kernel-firmware/`,
  `projects/ROCKNIX/`, `distributions/ROCKNIX/packages/kernel-firmware/`,
  `distributions/ROCKNIX/`, then the package's own folder (ROCKNIX's
  `config/functions`, `find_path`). At the tag the file exists only under
  `projects/ROCKNIX/devices/<FAMILY>/config/` for AMD64, H700, SDM845,
  SM4450, SM6115, SM8250, SM8550, SM8650 and SM8750.
- **What RK3566 reads at the tag: `firmwares/any.dat` and nothing else.**
  There is no RK3566 `kernel-firmware.dat`, no `firmwares/aarch64.dat` (the
  folder holds only `any.dat` and `x86_64.dat`), and no project or device
  `kernel-firmware-*.dat` (`projects/ROCKNIX` and
  `projects/ROCKNIX/devices/RK3566` have no `config/` folder). The same holds
  for the other families without a device `.dat` (RK3326, RK3399, RK3576,
  RK3588, S922X). The importer reads only the device `.dat` today, so for
  these families it misses ROCKNIX's actual list. Fixed in section 5.1.
- `any.dat` at the tag: USB adapter firmware (`htc_7010.fw`, `htc_9271.fw`,
  `ath3k-1.fw`, `ar5523.bin`, `carl9170-1.fw`, `rt2870.bin`, `rt73.bin`,
  `vntwusb.fw`, `mt7601u.bin`, `mt7662*.bin`, `mediatek/mt7662u*.bin`,
  `mediatek/mt7610u.bin`, `ath6k/AR6004/hw1.?/bdata.bin`, `ath9k_htc/*`),
  then **`brcm/*` and `rt*/*`**, Mali `arm/mali*` and Amlogic
  `meson/vdec/g12a*.bin`. `rt*/*` is what brings in `rtw88/`, `rtw89/`,
  `rtl_bt/`, `rtlwifi/` and `rtl_nic/`, so it carries the ARC-D's own Wi-Fi
  and Bluetooth firmware (`rtw88/rtw8821c_fw.bin`, `rtl_bt/rtl8821cs_fw.bin`,
  `rtl_bt/rtl8821cs_config.bin`); `brcm/*` carries the Broadcom SDIO chips
  other families use.
- After the copy, `makeinstall_target` applies these fixes, in order:
  - `rm -fr brcm/*-pcie.*` unless `TARGET_ARCH` is `x86_64`;
  - RK3588 only: a link at the firmware root for each `rtl_bt/*.bin`;
  - SM8250 only: `qcom/sm8250/Thundercomm/RB5/*` moved up to `qcom/sm8250/`;
  - SDM845 only: `ath10k/WCN3990/hw1.0/wlanmdsp.mbn` copied to `qcom/sdm845/`;
  - last, `find_file_path scripts/cleanup.sh` and, if found, that script run
    on the result (failures ignored). No `cleanup.sh` exists anywhere in the
    tree at the tag.

  It also sets `PKG_KERNEL_CFG_FILE` but nothing reads it. The tag's
  `package.mk` has no rule that removes `brcmfmac43430*-sdio.*` or
  `brcmfmac43455*-sdio.*` (LibreELEC's package has one; ROCKNIX's does not
  at this tag). The importer's hash guard on `makeinstall_target` stops the
  import if such a rule appears (5.1).
- **RK3566's expanded list, measured.** `any.dat` expanded against
  linux-firmware `20260309` (kernel.org's tree listings and WHENCE, read on
  2026-11-29, each `Link:` counted as a copy of its target): 301 files,
  51,238,662 bytes; after the `*-pcie.*` removal (17 files, 7,780,923 bytes)
  284 files, **43,457,739 bytes (41.4 MiB)**. By folder: `rtw89/` 24.8 MiB
  (17 files), `brcm/` 10.4 MiB (101), `arm/` 1.7 MiB, `rtl_bt/` 1.4 MiB (46),
  `rtlwifi/` 1.2 MiB, `rtw88/` 0.8 MiB (11), the rest under 1 MiB. ROCKNIX's
  overlay adds a net 243,424 bytes (6 `rtl_bt/` files added, 2 replaced),
  the patch adds nothing installed (its two `.txt` files have no WHENCE
  entry), `extra-firmware` one file of 144,920 bytes and `regulatory.db`
  with its signature 7,465 bytes: **293 files, 43,853,548 bytes (41.8 MiB)**,
  42.3 MiB on the 64 MiB FAT16 with its 2 KiB clusters. The ARC-D and the
  ARC-S read the same list, so both get about 42 MiB. Every family's
  figures, measured the same way: [firmware-sizes.md](firmware-sizes.md).
- Other firmware packages beside `kernel-firmware`: `RTL8188FU-firmware`,
  `ap6256-firmware`, `ap6611s-firmware`, `esp8089-firmware`,
  `g610-mali-csffw`, `ibt-firmware`, `iwlwifi-firmware`, `extra-firmware`.
- `extra-firmware` is a separate repository, `ROCKNIX/extra-firmware`, at
  commit `925dfb5efbe5d6c3ca654f81e3e1f367f8492777`, `PKG_LICENSE="proprietary"`.
  Its install copies `<FAMILY>/*` for SM4450, SM6115, SM8250, SM8550, SM8650,
  SM8750 and RK3566. RK3566's folder holds `aw88166_acf.bin` (an amplifier
  tuning file). `devices/RK3566/options` sets `FIRMWARE="extra-firmware"`.
- `projects/ROCKNIX/config.xml` at the tag: 14 families, 115 DTB entries,
  95 unique DTB names (SM6450 is on `next` only).

## 4. The catalog

### 4.1 Entries

One entry per **exact device**: a DTB of `config.xml` in one image. Where one
DTB is in more than one image of its family (H700's DDR4 and DDR3 images,
RK3326's `magicx-xu10` in images a and b), each image is its own entry, id
suffixed with the image (`anbernic-rg35xx-plus-ddr3`). Panel revisions are
already separate DTBs (`...-rev6-panel`, `...-v2-panel`), so they are separate
entries too. One entry gives one card for one model; the board check
(section 7) is what stops that card from booting on another model.

Entries that a user cannot tell apart by name are grouped as variants of one
product (D14, plan 8.4): `variant_of` names the product, and `variant` holds
the answers that select this entry (`{"ddr": "ddr3", "panel": "rev6"}`).
The family's questions (`families.json`, 4.4) have an id from a small fixed
set the installer knows (`ddr`, `panel` for now), the answers, and for each
answer a picture (a release asset, pinned by sha256 like any part) and a
short "how to tell" text. The installer asks them as typed questions with
pictures and never guesses.

Each entry has:

| Field | Meaning |
|---|---|
| `id` | the importer's product id (`product_id()` in `cli.py`), plus the image suffix above |
| `family`, `image`, `dtb`, `model` | from `config.xml` and the device tree, as `catalog.json` has them now |
| `name`, `maker` | display name; generated from the model, overridable |
| `status` | `imported` (a `board/<family>/devices/<id>.json` exists and the image builds for it), `catalogued` (in `config.xml`, not imported yet), `deferred` (not offered, with `reason`) |
| `reason` | for `deferred` and `catalogued`: plain text ("Needs OpenABL written to internal storage (wave 3, SD-only principle)") |
| `level` | for `imported`: device.json's `status` (`built`, `boots`, `works`, `certified`, plan 8.3); else `none` |
| `wave` | D26's wave |
| `variant_of`, `variant` | the product and the answers that select this entry, when the family has variants (above) |
| `card` | the layout name, `min_bytes`, `recommended_bytes` (the layout itself is per family, 4.5) |
| `boot` | facts the installer turns into instructions (below) |
| `hardware` | the device's components, its own files, its Wi-Fi (`built-in`, `usb-adapter`, `none`), `source` (`confirmed` or `inferred`), a note, and the kernel modules its components load (4.8) |
| `firmware` | the device's firmware entries (4.2): the pool files its own hardware loads (4.8); `null` while the family's list is not read |
| `packs` | optional firmware packs (4.3): the USB adapter pack |
| `builtin_firmware` | firmware built into the kernel (`CONFIG_EXTRA_FIRMWARE`): recorded only; it is inside the image |

`boot` holds:

| Field | Meaning |
|---|---|
| `slots`, `slot`, `slot_label` | how many card slots, which one boots Linux, its label as printed on the device when known |
| `internal` | `android`, `stock-linux` or `none`: what the internal storage holds and keeps |
| `start` | how to start the card: `{"kind": "none"}` (turn the device on), `{"kind": "hold", "keys": ["volume_down"]}` (hold keys while turning it on) or `{"kind": "menu", "keys": [...], "item": "sd"}` (a boot menu). Key ids come from a fixed set the installer translates (`power`, `volume_up`, `volume_down`, `function`, `home`, `select`, `start`, `menu`, `a`, `b`, `x`, `y`, `l1`, `r1`) |
| `back_to_internal` | how to start the internal system again: `{"kind": "remove_card"}`, `{"kind": "hold", "keys": [...]}` (with the card in), or `{"kind": "none"}` when `internal` is `none` |
| `first_boot_minutes` | the longest first start, for the Done step |
| `board_id` | the device's own identity for the board check (section 7): `adc` (`channel`, `value`, `tolerance`), `emmc` (true or false), `uboot_fdtfile` (the DTB mainline U-Boot picks for it), `source`. `null` when not known: such a device is not installable |

The ARC-D's `start` and `back_to_internal` are guesses until Phase 0 proves
its SD-only route (plan 8.6). One community account says holding a key at
power-on ignores the card on an RG353; if the ARC-D's route needs a key, its
override says so and the installer's Done step follows.

The first pass, by family (counts from section 3):

| Family | Entries | Status | Reason or note |
|---|---|---|---|
| RK3566 / RK3568 | 16 | ARC-D, ARC-S `imported`; the other 14 `catalogued` | wave 1; RG DS and DS Plus are also Android Thimsy (GammaOS Next) targets |
| H700 | 38 (19 DTBs, DDR4 and DDR3) | `catalogued` | wave 1; DDR type and panel revision are variants of one product |
| RK3326 | 16 (15 DTBs) | image b `catalogued` (wave 2), image a `catalogued` (wave 4) | image a needs Hardkernel's vendor U-Boot |
| RK3399 | 1 (RG552) | `catalogued` | wave 2 |
| RK3576 | 1 (RG Vita Pro) | `catalogued` | wave 2 |
| S922X | 2 | `catalogued` | wave 2 |
| RK3588 | 3 | `catalogued` | wave 4 (vendor U-Boot fork, BSP kernel) |
| SM4450, SM6115, SM8250, SM8550, SM8650, SM8750, SDM845 | 4, 5, 9, 14, 2, 2, 2 | `deferred` | needs OpenABL written to internal storage (wave 3, SD-only principle) |

The table is a reading, not data: `catalog.py build` makes the real list from
the import of each family, and families not imported yet are listed from
`config.xml` alone (the importer gains a `--list-only` mode that reads
`config.xml` without importing a family, for exactly this).

### 4.2 Firmware entries

One entry per file the device's card holds:

```json
{
  "path": "rtw88/rtw8821c_fw.bin",
  "purpose": "wifi",
  "driver": null,
  "comment": "mediatek",
  "load": "file",
  "scope": "device",
  "declared_by": ["rtw88_8821c"],
  "source": {"kind": "linux-firmware", "tag": "20260309", "path": "rtw88/rtw8821c_fw.bin"},
  "licence": "Redistributable. See LICENCE.rtlwifi_firmware.txt for details.",
  "licence_files": ["LICENCE.rtlwifi_firmware.txt"],
  "origin": ["projects/ROCKNIX/packages/linux-firmware/kernel-firmware/firmwares/any.dat: rt*/*"]
}
```

- `path`: where it lands, relative to the firmware root (what the driver asks
  the kernel for).
- `purpose`: `wifi`, `bluetooth`, `gpu`, `video`, `audio`, `dsp`, `modem`,
  `panel`, `regdb`, `licence`, `other`. From the `.dat` file's `# DRIVER`
  comment where it maps, else from the path's top folder, else `other`, and
  overridable.
- `driver` and `comment`: the nearest `#` line above the pattern that named
  the file is kept as `comment`. It is also the `driver` only when it looks
  like a Kconfig symbol (`RTW_88`, `DRM_MSM`: capitals, digits and single
  underscores); else `driver` is null. `any.dat`'s comments are section
  labels (`aarch64`, `mediatek`, `Panthor GPU firmware`), so its files have
  no driver. The cards file carries `driver`, not `comment`.
- `load`: `file` (the kernel loads it from the filesystem at run time: the
  installer writes it) or `builtin` (in `CONFIG_EXTRA_FIRMWARE`: the image
  build puts it in the kernel; section 6.3).
- `scope`: `device` (on the card by default) or `pack` (only in an optional
  pack, 4.3). **First pass: every file of the family's expanded list is
  `device`**, whichever ROCKNIX list named it, because the list ROCKNIX
  installs for a family is ROCKNIX's choice for each of its devices (owner
  decision 1). Which list a file came from says nothing about the device's
  hardware: on RK3566 the device's own Wi-Fi firmware comes from the
  package-wide `any.dat`. An override moves a file to a pack per device only
  after testing on that device.
- `declared_by`: the built modules (and built-in drivers) whose
  `MODULE_FIRMWARE` names this path: `modinfo -F firmware` over the card's
  modules and `modules.builtin.modinfo`, read by `lock` from the built
  images. Recorded, never used to leave a file out in the first pass. It is
  what later narrowing starts from: a file no driver of the card declares is
  a candidate for a pack. (Not every driver declares every file it loads,
  `brcmfmac`'s board-specific `.txt` files among them, so this is evidence,
  not a rule.) `check --report` lists the undeclared files per device, and
  the declared files that the list lacks, as warnings.
- `source`, one of:
  - `linux-firmware`: `tag` and `path` in linux-firmware. A `Link:` entry of
    WHENCE becomes its own entry with `link_to` (FAT has no symbolic links:
    the installer writes a copy under the link's name, as ROCKNIX's `cp -L`
    does).
  - `rocknix`: a file in ROCKNIX's `distribution` repository at `tag` and
    `commit`, with its `path` (the `kernel-firmware/extra-firmware/` overlay,
    which replaces a linux-firmware file of the same path when there is one;
    `replaces` names it).
  - `rocknix-extra-firmware`: a file in `ROCKNIX/extra-firmware` at `commit`
    (`<FAMILY>/<path>`).
  - `upstream`: a file of another ROCKNIX firmware package's own source, when
    that source is a Git host with raw file URLs at a commit; `repo`,
    `commit`, `path`.
  - `thimsy-release`: a file the release makes itself and publishes in
    `thimsy-linux-<release>-firmware-fixes.tar`: files ROCKNIX's
    `kernel-firmware/patches/*.patch` add or change, when the patched WHENCE
    lists them (none at the tag, 5.1), files from packages whose source has
    no raw URLs (a tarball only), and Thimsy's own per-device fixes after
    testing. `made_from` records how (the patch path, the package and its
    version).
- `licence`: the licence text WHENCE gives for the file, or the package's
  `PKG_LICENSE` with a note (`"proprietary (ROCKNIX extra-firmware, no licence
  file)"`), or `null` with `licence_note` when nothing is known. Recorded,
  never used to leave a file out (owner, 2026-11-29). `licence_files` names
  linux-firmware's licence texts for the file; each also gets its own entry
  (`purpose: licence`) under `LICENCES/`, so a card carries the terms of what
  it carries.
- `origin`: every ROCKNIX file and line that named it (as `firmware.json`
  does now).

ROCKNIX's post-processing (section 3) becomes data in the family's
`firmware.json`, applied by the importer in ROCKNIX's order, never by hand:

| `fix.kind` | Fields | At the tag |
|---|---|---|
| `remove` | `pattern`, `when` | `brcm/*-pcie.*` when `target_arch` is not `x86_64` (every family but AMD64) |
| `link_to` | `path`, `target` | RK3588's `rtl_bt/*.bin` links at the root |
| `move` | `from`, `to` | SM8250's `Thundercomm/RB5/*` |
| `copy` | `from`, `to` | SDM845's `wlanmdsp.mbn` |

`when` is a closed set of conditions: `{"target_arch": "x86_64", "not": true}`,
`{"kernel_config": "CONFIG_BRCMFMAC_SDIO", "is_not": "y"}` (read from the
family's merged kernel config, as the conformance check reads it) and
`{"firmware_package": "<name>"}` (in the family's `FIRMWARE=`). Only the
first is used at the tag; the other two exist so that a ROCKNIX rule such as
LibreELEC's SDIO removal is imported as data the day it appears, after the
hash guard has stopped the import for review. An install command or
condition the importer does not know stops the import, as the built-in
block's lines do now. A `scripts/cleanup.sh` found by `find_file_path`'s
order (section 3) also stops the import (exit 3): a script cannot be
modelled, and a hand port turns it into fixes.

After `lock` (section 4.5) each entry also has `bytes`, `sha256` and `urls`.

### 4.3 Optional packs

A pack is `{"id", "name", "default", "firmware": [entries]}`, its entries
`pack` scope. There is one (OA-62): `usb-adapters` ("USB Wi-Fi and Bluetooth
adapter firmware"), the firmware of common USB Wi-Fi and Bluetooth adapter
chips. `catalog/components.json` names its components (4.8); each device's
pack is the family pool's files those components name, less the files the
device's own list already holds, so no file is on the card twice. A pool
with none of them (H700's, the Qualcomm families') gives no pack. The pack is
**on by default only for a device whose Wi-Fi comes from a USB adapter**
(`hardware.wifi` is `usb-adapter`: no Wi-Fi of its own, a USB port that can
host); for every other device it is off and the user can choose it. A pack
that does not fit the info FAT with the device's list is refused by the
installer, never squeezed in; `check` reports, per family, whether the largest
device's list fits with each pack (6.1). An override can still move files of
the device's list into the pack (`scope`, 4.6). `name` is plain English the
installer translates through its own tables, so pack ids and names are a small
fixed set the installer knows: `usb-adapters` only (it replaces the earlier
`usb-wifi`; the installer's tables need the new id).

### 4.4 Where it lives

```
linux/generated/<family>/firmware.json   importer output, format 2 (5.1); family level
linux/generated/<family>/catalog.json    importer output (products), as now
linux/catalog/families.json              hand: per family: wave, default status and
                                          reason, board_check_enforced, layout, info
                                          size, variant questions, default boot facts
linux/catalog/components.json            hand: each hardware component's firmware
                                          patterns, modules, MODULE_FIRMWARE names
                                          and source, and the packs (4.8)
linux/catalog/hardware.json              hand: per product: its components, its own
                                          files, its Wi-Fi, confirmed or inferred (4.8)
linux/catalog/devices/<id>.json          hand, optional: per device overrides (4.6)
linux/catalog/catalog.json               tools/catalog.py build: the merged catalog,
                                          committed, deterministic, no hashes
linux/schema/catalog.schema.json         the catalog's schema (devicejson.py's subset)
linux/schema/cards.schema.json           the locked release file's schema
linux/schema/components.schema.json      components.json's schema
linux/schema/hardware.schema.json        hardware.json's schema
```

`catalog.json` changes in review like any other file, so a firmware change for
one device is a visible one-line diff.

### 4.5 The lock and the release file

`tools/catalog.py lock --release VERSION --out DIR` runs at release time, with
the network, after the images are built:

1. For every `file` entry of every installable device and pack: resolve the
   URLs (below), download each once (content-addressed cache), record `bytes`
   and `sha256`, and check that every URL of an entry gives the same bytes.
   Read `declared_by` from the built modules.
2. Build `thimsy-linux-<release>-firmware-fixes.tar` from the `thimsy-release`
   entries (each member named by its sha256, so the installer finds a file's
   member by the file's hash; fixed mtime and owner, sorted), and record each
   path's member.
3. **Add each installable device's card parts** (D13), the inputs genimage
   used: `idbloader` (raw), `uboot`, `boot`, `root`, `data`. Each part is
   published as `thimsy-linux-<release>-<part>-<sha256 prefix>.zst` with its
   `.bmap` (bmap 2.0, a sha256 per range), its compressed and uncompressed
   sizes and sha256, and the part's name. A part used by several devices (the
   family's `idbloader` and `uboot`) is published and listed once. Split
   files when GitHub's 2 GiB limit needs them (plan 8.2). The `info` entry is
   not a part: the engine makes it (6.1.1).
4. Add the family's **layout**, read from `board/<family>/genimage.cfg` by
   the same reader `gpt_check.py` uses: the image size, the games start, the
   raw regions outside the table and the table's entries in order (name, type
   GUID, offset, size, which part fills it; `info` has no part, the installer
   makes it), and the info volume's label and README template. Each device's
   `card` gets the release's pinned GUIDs (OA-9; used only by the parity
   check below and `card-assemble --pinned-guids`, never written to a user's
   card) and the info volume's name-based serial.
5. **Parity check.** For each device, the parts placed by the layout, with
   the pinned GUIDs and an info FAT without firmware, must give genimage's
   image byte for byte. Until the engine's assembler exists, `catalog.py`
   checks it in Python (regions compared with genimage's image, the GPT
   compared with `gpt_check.py`'s reading); once it exists, the release
   build runs `thimsy-installer card-assemble --pinned-guids --no-firmware`
   and compares sha256s. This is D13's "checked partition by partition
   against genimage's output".
6. Write `thimsy-linux-<release>-cards.json` (format 1, schema
   `cards.schema.json`) in the shape the installer reads (the installer's
   `docs/engine-protocol.md`, "The cards file (format 1)", and `linuxcat.rs`,
   which refuses unknown fields): the catalog's devices with the locked
   fields (`card` with its parts by sha256, pinned GUIDs and info serial;
   firmware with `bytes`, `sha256`, `urls`, a fixes-tar file's member in
   `source.member`), the parts as a list, the layouts, `release`,
   `manifest_version` (raised on every lock of the same release, so a
   firmware-only fix can be published without new parts), `min_installer`,
   `source_date_epoch`, and `sources` (the ROCKNIX tag and commit and the
   linux-firmware tag). The catalog's `installable` and `blockers` are not in
   it: the installer decides from status, level, card and `board_id`, and
   only locked devices have a card. The catalog's `imported` level is `none`
   there. Also its minisign signature, `.minisig`, once the release key exists
   (open question 1).
7. Publish the same file, unversioned, as `thimsy-linux-cards.json` (with its
   `.minisig`) on one fixed release tag, `linux-cards`, whose two assets each
   release replaces. The installer fetches that URL. GitHub's
   `latest/download` is not used: it skips drafts and prereleases, which
   alpha releases are.

**Which images are published.** Every installable device: its parts and the
cards file (the installer assembles the card). Certified devices only:
also a complete `thimsy-linux-<release>-<device>-complete.img.zst` with its
`.bmap` and the firmware pack in it, for Etcher users (6.4, plan 8.2). The
Phase 2 alpha, before the installer flow exists, publishes genimage's images
as D13 allows.

**What a part is, now and later.** D25 splits a card into a tier root, a GPU
pack and a hardware pack, so that bytes are shared between devices. Today the
build merges them into one EROFS root per device (`10-erofs.sh`), because a
card's root is one read-only filesystem and the installer must not create
filesystems (plan 8.2). So the first parts are per device for `root` and
`data`, and per family for `idbloader` and `uboot`; the cards file and the
engine do not care which, since parts are named by hash. Sharing the root
between devices needs the card to carry the tier root, the GPU pack and the
device's pack as separate read-only images that the init stacks; that is a
fork change for the owner to decide (open question 9). The installer's
assembler does not change when it lands: only the parts and the layout do.

URLs, first pass (the lock checks each; a host that fails drops out of the
list, and an entry with no working URL fails the lock):

| Source | URLs |
|---|---|
| `linux-firmware` | `https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/<path>?h=<tag>`; `https://gitlab.com/kernel-firmware/linux-firmware/-/raw/<tag>/<path>` |
| `rocknix` | `https://raw.githubusercontent.com/ROCKNIX/distribution/<commit>/<path>` |
| `rocknix-extra-firmware` | `https://raw.githubusercontent.com/ROCKNIX/extra-firmware/<commit>/<FAMILY>/<path>` |
| `upstream` | the host's raw URL at the commit |
| `thimsy-release` | a member of the release's `-firmware-fixes.tar` |
| parts | the release's asset URL |

Commits, not tags, in ROCKNIX URLs, so a moved tag cannot change a file; the
hashes catch anything else.

`tools/catalog.py check` (no network; run by the tests and by the release
build before `lock`): the schema; every installable device has parts, a
layout, boot facts, a `board_id` and at least one firmware entry or an
explicit `"firmware": []` with a note; no two paths of one device differ only
by case (the FAT is case insensitive); every path is relative, has no `..`,
no backslash and no character FAT refuses (`" * : < > ? \ |`), and no
component longer than 255; and the device's `file` entries plus its default
packs fit the family's info partition by the FAT spec's own count (6.1.1);
a `link_to` entry's target is on the same card. Its `--sizes FILE` input is
the lock's byte counts when known, else the sizes measured in section 3.
`lock` counts the fit again with the bytes it fetched and fails when the
default firmware does not fit.

No device is installable until its family's board check is enforced
(`board_check_enforced` in `families.json`, false for every family now):
under the owner's rule that a Linux card boots only on a perfect device
match, a card must not be offered while nothing stops it on the wrong
device. A family turns it on once U-Boot's check (section 7) or Nano's
power-off on `/run/thimsy/boot/board-stop` acts for it; `check` refuses an
installable device of a family that has it off.

### 4.6 Overrides

`linux/catalog/devices/<id>.json`:

```json
{
  "id": "anbernic-rg-arc-d",
  "status": "imported",
  "boot": {
    "slots": 2, "slot": 1, "slot_label": "TF1", "internal": "android",
    "start": {"kind": "none"}, "back_to_internal": {"kind": "remove_card"},
    "first_boot_minutes": 3,
    "board_id": {"adc": {"channel": 1, "value": 183, "tolerance": 15}, "emmc": true,
                 "uboot_fdtfile": "rockchip/rk3566-anbernic-rg-arc-d.dtb",
                 "source": "mainline U-Boot's rgxx3 table, read on master 2026-11-29"}
  },
  "firmware": {"add": [], "remove": [], "scope": {}, "replace": []},
  "notes": {
    "/boot/slot_label": "guess until Phase 0",
    "/boot/start": "guess until Phase 0 proves the SD-only route (plan 8.6)",
    "/boot/board_id": "guess until Phase 0: the ADC value and its scale, read on the device"
  }
}
```

`remove` takes paths or patterns; `scope` moves a file to a pack (`{"<path
or pattern>": "usb-adapters"}`, the device's pack, made off when it has none;
a pack id `components.json` does not name stops the build); `add` and
`replace` take whole entries (usually
`thimsy-release` fixes). Every change says why in `notes`, with the test that
showed it. The first pass has no firmware changes for the ARC-D or the
ARC-S.

### 4.7 Why the fork, and why one published file

- The firmware a card needs depends on that card's kernel, device tree and
  drivers (a newer `rtw88` driver can need a newer `rtw8821c_fw.bin`). Only the
  fork knows those, and only at the release that built them. A list kept in
  the installer could drift from the image it is written next to.
- The fork already imports ROCKNIX per family with hash guards; the catalog is
  one more output of the same import, reviewed in the same diffs.
- One published file, the same format bundled or fetched, means the engine has
  one reader and one set of checks, and the protocol samples test it. A new
  device or a firmware fix reaches users with a release, once the installer
  trusts a signed file (below). Merging Linux entries into the installer's
  `catalog/devices/*.yaml` was rejected: the YAML's `Device` needs
  `hardware.android_api` and Android flash recipes, and it would be a second
  copy to keep in step.
- Integrity: every file and part the release file names is pinned by sha256.
  The file itself is a catalog (it adds devices and names URLs), so it
  follows the installer's rule for catalogs (`manifest.rs`): a downloaded one
  is used only when its minisign signature verifies against a key built into
  the installer. Until that key exists, the installer uses only the copy
  bundled into it at build time (installer section 4).

### 4.8 Per-device lists, components and the USB adapter pack (OA-62)

Each card carries only the firmware its own device's hardware loads (OA-62):
its Wi-Fi and Bluetooth chip, GPU, DSPs, panel, audio and the like. The
family's list (the import's, or `families.json`'s reading while the family is
not imported) stays the **pool**: everything ROCKNIX installs for the family,
plus the family's **Thimsy additions** (OA-65). A device's list is drawn from
it, as data:

- **`families.json`'s `thimsy_additions`**: per family, the linux-firmware
  files beyond ROCKNIX's pool that a driver of the family's hardware asks
  for, each with its `path`, `why`, the driver source that names it
  (`citation`: a `MODULE_FIRMWARE` line or the driver's table) and, where
  the path does not say it, its `purpose`. `build` adds each to the pool as
  a `linux-firmware` entry (at the import's tag once the family is
  imported) whose `origin` starts "Thimsy addition beyond ROCKNIX's pool
  (OA-65)" and whose `note` starts "Thimsy addition:", and copies the list
  into the family's `thimsy_additions` in `catalog.json`. A pool not read
  yet gets none (SM8750's addition waits for its list). A path the pool
  already holds is not added twice: `build` reports it, so the addition can
  be dropped once ROCKNIX ships the file. A path that is a pattern, not
  relative, or without `why` and `citation` stops the build. Today:
  S922X's `meson/vdec/gxl_mpeg12.bin` (OA-65 item 5) and SM8750's
  `qcom/gen80000_aqe.fw` (item 6).

- **`catalog/components.json`**: one entry per hardware component
  (`rtw88-8821c`, `rtl-bt-8821cs`, `adreno-a740`, `ath12k-wcn7850`, ...): its
  firmware path patterns, the kernel modules that load them, the names those
  modules declare with `MODULE_FIRMWARE`, and the source the facts were read
  from (the driver's file in Linux master v7.4-rc5 or ROCKNIX's 7.2 kernel,
  or ROCKNIX's package or device tree). A pattern `package:path` names the
  files of an upstream package (`ap6256-firmware:brcm/BCM4345C5.hcd`,
  `wireless-regdb:regulatory.db`); a bare pattern names linux-firmware,
  ROCKNIX and extra-firmware files. It also names the packs (4.3) by their
  components, and `regdb_component`.
- **`catalog/hardware.json`**: one entry per ROCKNIX product (the DDR3 and
  DDR4 images, and RK3326's two `magicx-xu10` images, share one): its
  `components`, its own `files` (board-specific: per-board DSP images,
  Wi-Fi NVRAM, panel files, amplifier tuning files, AudioReach topologies,
  each with why), `wifi` (`built-in`, `usb-adapter` or `none`),
  `hardware_source` and a `note`. `confirmed` means read from the device tree,
  the kernel config and ROCKNIX's lists at tag 20261101; `inferred` means a
  part the device tree does not name and the research guessed: the RG351M and
  RG351V and the RG552 (an RTL8188FU on internal USB), the RG Vita Pro (an
  RTL8852BE), the Retro Lite CM5 and RetroLED CM5 (an Intel AX210 M.2 card),
  the ARC-S (retail units have no radio; its device tree's RTL8821CS stays as
  an upper bound), the RG28XX (RTL8821CS not confirmed fitted) and the RG35XX
  2024 (Wi-Fi only from a USB adapter). None is checked on a device yet.

`catalog.py build` gives each device the pool files its components' patterns
name, then its own files, in that order, each path once, with the targets of
their links (the FAT has no links, so a link's target is on the card too).
A pool entry that is still a pattern (`rt*/*` from `any.dat`, a package not
listed yet as `*`) gives the narrower name: `rtw88/rtw8821c_fw.bin` comes
from `rt*/*` as a concrete entry, its `origin` saying it was named from the
pool's pattern, and the device stays blocked ("unexpanded") until the import
finds the file. `driver` is the component's module when the pool gave none;
a file named from a pattern takes the component's purpose. The rules:

- a component's pattern, or a device's own file, that names nothing in the
  pool stops the build (a pool not read yet is not checked: the device's
  `firmware` is `null`, its `hardware` recorded);
- a device with no `hardware.json` entry, an entry for a product not in the
  index, an unknown component, two pool entries for one path, and a pack
  naming an unknown component stop the build;
- `built-in` Wi-Fi needs a Wi-Fi component or a Wi-Fi file of its own (the
  Mangmi boards' ath10k files sit in their own folder); `none` allows
  neither; the `wireless-regdb` component goes with Wi-Fi, built in or from a
  USB adapter, and only then, so every device with Wi-Fi keeps
  `regulatory.db`;
- a pool file no device and no pack of the family uses is reported by
  `build`, not refused (`vntwusb.fw`, `arm/mali*`, `ap6611s-firmware:*` on
  RK3588, ...);
- `lock --modinfo`: a device file that no module of the device's hardware
  declares gets a warning line (the file is kept).

**rtw89** keeps every firmware format linux-firmware has (`rtw8852b_fw.bin`,
`-1`, `-2` for the RG Vita Pro): the driver loads the highest format up to its
`FW_FORMAT_MAX` (2 in Linux 7.2) and steps down, and Thimsy's kernel is not
pinned yet; trim to the formats that kernel loads once it is.

**The USB adapter pack** (`usb-adapters`, 4.3) is made of the `usb-*`
components: ath9k_htc, ath3k, ar5523, carl9170, rt2800usb, rt73usb, mt7601u,
mt76x2u, mt76x0u, rtl8xxxu, rtl8192cu, rtl8192du, rtw88's USB chips, Realtek
USB Bluetooth (RTL8761 dongles and the rtw88 and rtl8xxxu combos), brcmfmac
USB and btbcm. From `any.dat` at 20261124 that is 63 files, 4,864,795 bytes.
Left out: `vntwusb.fw` and `rtlwifi/rtl8712u.bin` (their staging drivers are
gone from mainline), `mediatek/mt7662u*.bin` (not asked for), ath6k's
`bdata.bin` (ROCKNIX ships no ath6kl firmware), rtw89 USB adapters (Wi-Fi
6/7, 20 to 43 MiB) and USB Ethernet (`rtl_nic`).

The device groups (each product's full entry is in `hardware.json`):

| Devices | Components | Own files |
|---|---|---|
| H700 with Wi-Fi (17 products) | rtw88-8821c, rtl-bt-8821cs, wireless-regdb | `panels/<panel>.panel` |
| RG35XX 2024 (2) | wireless-regdb; Wi-Fi from a USB adapter | `panels/<panel>.panel` |
| RK3326: R33S, R36S, XU10, OGA 1.0, OGS, RGB10X, RGB20S, XU Mini M, EE clone, G350, GKD Pixel 2 | wireless-regdb; Wi-Fi from a USB adapter | none |
| RK3326: RG351M, RG351V | rtl8188fu, wireless-regdb | none |
| RK3326: OGA 1.1, RGB10 | esp8089, wireless-regdb | none |
| RK3399: RG552 | rtl8188fu-rocknix (ROCKNIX's package), wireless-regdb | none |
| RK3566 with the RTL8821CS (14, the ARC-S as an upper bound) | rtw88-8821c, rtl-bt-8821cs, wireless-regdb | RG DS Plus: `aw88166_acf.bin` |
| RK3566: RGB10 Max 3, RGB20SX | rtw88-8723d, rtl-bt-8723ds, wireless-regdb | none |
| RK3576: RG Vita Pro | rtw89-8852b, rtl-bt-8852bs, wireless-regdb | none |
| RK3588: GameForce Ace | brcm-43456-ap6256, bt-bcm4345c5, mali-g610-csf, wireless-regdb | none |
| RK3588: Retro Lite CM5, RetroLED CM5 | iwlwifi-ax210, bt-intel-0041 (the AX210's files only, OA-65 item 7), mali-g610-csf, wireless-regdb | none |
| S922X (2) | meson-vdec-g12a (with the Thimsy addition `gxl_mpeg12.bin`), wireless-regdb; Wi-Fi from a USB adapter | none |
| SDM845 (2) | adreno-a630, sdm845-soc, venus-5.2, ath10k-wcn3990, bt-qca-wcn3990, wireless-regdb | none |
| SM4450 (4) | adreno-a6xx-gmuwrapper, ath10k-wcn3990, bt-qca-wcn3950, wireless-regdb | zap, the board's ADSP and WPSS, NVM variant, amp file, topology |
| SM6115: Mangmi (4) | adreno-a6xx-gmuwrapper, qrb4210-adsp, venus-6.0, bt-qca-wcn3950, wireless-regdb | zap, CDSP, modem, WLAN firmware, ath10k board files, amp file, Himax touch (MQ66) |
| SM6115: RP Duo Lite (SM6125) | adreno-a6xx-gmuwrapper, wireless-regdb | its SoC's zap, ADSP, modem, ath10k and Bluetooth files, amp file |
| SM8250 (9) | adreno-a650, sm8250-soc, ath11k-qca6390, bt-qca-qca6390, wireless-regdb, iris-vpu20 (not the Thor Lite) | Thor Lite: amp file |
| SM8550: AYANEO (7) | adreno-a740, sm8550-gpu-zap, ath12k-wcn7850 (+ regdb), bt-qca-wcn7850, iris-vpu30, renesas-upd720201, wireless-regdb | `qcom/sm8550/ayaneo/adsp*`, topology |
| SM8550: AYN and Retroid (7) | as the AYANEO, without the Renesas controller | AYN's CDSP, the board's ADSP and amp file, topology |
| SM8650 (2) | adreno-a750, ath12k-wcn7850, bt-qca-wcn7850, iris-vpu33, renesas-upd720201, wireless-regdb | the PS2's DSP images and zap, topology |
| SM8750 (2) | adreno-a830 (with the Thimsy addition `gen80000_aqe.fw`), sm8750-gpu-zap, ath12k-wcn7860, bt-qca-wcn7860, wireless-regdb, iris-vpu35 (Odin 3) | the board's DSP images, amp file, topology |

Checked against the research's per-device files (each device's model list
over a pool made of the research's family lists): every device matches, apart
from `regulatory.db` added where the research left it out, rtw89's other
formats, and the two Thimsy additions (S922X's `meson/vdec/gxl_mpeg12.bin`
and SM8750's `qcom/gen80000_aqe.fw`), which their drivers ask for but
ROCKNIX's pool does not hold (OA-65).

**The info size (OA-63, 6.1)** comes from the family's largest single
device's list with the packs that are on by default for that device: on a
USB adapter device the adapter pack is on, so it counts, and a file the
device's own list holds counts once. So RK3326's, RK3566's and S922X's
largest lists are USB adapter devices': the R33S (4.65 MiB), the ARC-S
(4.70 MiB: its RTL8821CS files and the pack less `rtw88/rtw8821c_fw.bin`)
and the ODROID-GO Ultra (4.71 MiB, with `gxl_mpeg12.bin`). `families.json`
records each family's largest list as `firmware_measured.per_device`, with
`default_packs` (firmware-sizes.md 1). An optional pack that is off is not counted; `check`
reports whether each fits with the largest list, and the installer refuses
one that does not fit.

## 5. Fork changes for the catalog (scripts and data)

### 5.1 The importer

- **Firmware lists in ROCKNIX's order.** Find `config/kernel-firmware.dat` by
  `find_file_path`'s order (section 3); without it, read the package's
  `any.dat` and `${TARGET_ARCH}.dat`; then the project's and the device's
  `kernel-firmware-any.dat` and `kernel-firmware-${TARGET_ARCH}.dat`;
  skipping a list that does not exist, as ROCKNIX does. A hash guard on
  `makeinstall_target` and `post_patch` (as for the built-in block) stops the
  import for a hand port when ROCKNIX changes how it picks files.
- **Patterns expanded.** A new `--linux-firmware DIR` (a linux-firmware
  checkout at ROCKNIX's `PKG_VERSION`; its WHENCE replaces `--whence`) turns
  each pattern into the files WHENCE installs (File, RawFile and Link
  entries, as `copy-firmware.sh` installs them after the patches, with the
  entries the patches add), then the overlay on top, in `post_patch`'s
  order, by ROCKNIX's rule: shell glob, then every file
  under each match at any depth. A pattern that matches nothing stops the
  import, as it stops ROCKNIX's build ("Firmware pattern does not exist").
  Without `--linux-firmware`, patterns stay patterns, marked `unexpanded`, and
  `catalog.py check` refuses an installable device that has one.
- **Fixes as data** (4.2): `remove` with its condition, `link_to`, `move`,
  `copy`, applied after the copy in ROCKNIX's order; an unknown command, an
  unknown condition or a `cleanup.sh` stops the import.
- **Scope.** Every file of the expanded list is `device` scope in the first
  pass (4.2).
- **The overlay, the patches, the other packages and `extra-firmware`** as
  sources (4.2). Patches are read for the files they add or change and for
  the WHENCE entries (File, RawFile, Link) they add. A patched file counts
  as installed only when WHENCE or the patch's own WHENCE lines list it,
  because `copy-firmware.sh` copies nothing else; the others go to
  `firmware.json`'s `patch_files_not_installed` and the import's report. So
  ROCKNIX's two Broadcom `.txt` files are left out, as ROCKNIX's images
  leave them out. A patch that changes an existing binary, deletes or
  renames a file, or removes a WHENCE entry or licence line stops the import;
  so does a patch in any other folder `scripts/unpack` applies.
- **Links.** A WHENCE link whose target is not in the lists is a copy of that
  target, with ROCKNIX's overlay's bytes when the overlay replaces the target.
  A chosen link that leads to no file, and a symbolic link among ROCKNIX's own
  files, stop the import.
- **Licences recorded, never enforced.** `apply_policy` becomes
  `record_licence`: no `decision`, `reason` or `fetch_candidate` fields;
  `licence` and `licence_note` instead. `firmware.json` gets `"format": 2`
  and drops the `policy` line. `linux-firmware.fragment` lists every
  built-in file (the fragment's comment changes from decision 24 to this
  file).
- **`--list-only`**: read `config.xml` and write
  `generated/catalog-index.json` (every family, image and DTB) without
  importing a family, for the `catalogued` entries.

### 5.2 `tools/catalog.py`

Standard library only, Python 3.8+, like the other tools: `build` (generated
plus overrides into `catalog/catalog.json`), `check` (4.5), `lock` (4.5,
network), and `fwpack` (6.4). `build` and `check` never use the network.

## 6. Where the firmware lands on the card

### 6.1 The info partition holds the firmware pack

The info entry (entry 5, basic data, `THIMSY-INFO`) was a 1 MiB FAT12 holding
only `README.TXT`. Since 2026-11-30 (6.5) it is, on RK3566, a 64 MiB FAT16:

```
THIMSY-INFO (FAT16)
  README.TXT          as now, with one more paragraph (below)
  install.json        optional, written by the installer (open question 5)
  firmware.json       the pack's manifest
  firmware/           the firmware root: <path> of every entry
    LICENCES/         the licence texts the entries name
```

The size follows OA-63: the smallest 32 MiB step whose FAT holds the
family's **largest single device's list**, with the packs that are on by
default for that device (4.8), measured at the newest upstream linux-firmware
tag known (20261124, docs/linux/firmware-growth.md), **plus 32 MiB of
padding** ([firmware-sizes.md](firmware-sizes.md) 1). The measure is in
`families.json` (`firmware_measured.per_device`, with `default_packs`). It
gives **64 MiB** for H700, RK3326, RK3399, RK3566, RK3576, RK3588, S922X,
SDM845, SM4450 and SM6115, and **96 MiB** for SM8250, SM8550, SM8650 and
SM8750. This replaces OA-61's rule (the family's full list) and OA-62's "at
least 16 MiB free".

- **Size per family, in 32 MiB steps (OA-61, OA-63)**, from
  `board/<family>/card.conf` (`CARD_INFO_MIB`) and `families.json`'s
  `info_mib`: the smallest multiple of 32 MiB whose FAT holds the largest
  device's list, counting each file's cluster slack, the folders, the licence
  texts, `firmware.json` and the README, plus 32 MiB. The padding leaves room
  for linux-firmware's growth, for changes to a device's list after testing
  and for optional packs. QEMU keeps 1 MiB (no firmware). One size per
  family, since the layout is per family. At these sizes the largest lists
  leave 37.1 MiB (SM6115) to 63.5 MiB (RK3399) free; RK3566's leaves
  58.6 MiB. `tools/catalog.py` computes the size (`fit_step_mib`,
  `right_size_mib`, `family_info_size`) and `check` holds it: an `info_mib`
  that is not a multiple of 32 MiB is refused, and while the family's
  `info_fixed` is false (every family now: no card has shipped) `info_mib`
  must be the rule's size. `info_fixed` becomes true when the family's first
  card ships; from then on the size is kept: a list that grows into the
  padding is fine, and a list that no longer fits is an error (move files to
  packs, 4.3). The size is fixed then **so
  the games start does not move in a later release**: the games start must stay
  where it is, or writing a new release over a used card would no longer
  leave the old library's boot region where D60 looks for it (OA-7,
  device-safety-2). It stays right behind `data`, the image still ends 1 MiB
  after it, and games still starts 2 MiB after that boundary: on RK3566 info
  is 2408 to 2472 MiB, the image ends at 2473 MiB, games starts at 2474 MiB.
  Since 2026-12-28 info is at 2152 MiB, in front of `data`, and a new card's
  games starts behind the grown `data`; a library at 2474 MiB is still looked
  for first (CU-DATA-ROOM-1, -2).
  This moves the games start once, from 2411 MiB, before any Linux card has
  shipped (W7-CARD-10's reason holds). D60firstboot already computes the
  games start from the last entry, so only its comments and the docs
  changed. Done 2026-11-30: `board/rk3566/genimage.cfg` has info at 2408 MiB,
  64 MiB, and the image ends at 2473 MiB; `board/rk3566/card.conf` has
  `CARD_INFO_MIB=64` (QEMU's has 1), and `tests/test_layout.py` holds it equal
  to `families.json`'s `info_mib`.
- **FAT16** when the partition is 16 MiB or more, FAT12 below. At 64 MiB the
  clusters are 2 KiB (32,695 clusters, a data area of 63.86 MiB), so the
  slack of RK3566's largest list (67 files) is under 0.1 MiB; at 96 MiB
  (SM8250, SM8550, SM8650, SM8750) they are 4 KiB (24,547 clusters, a data
  area of 95.89 MiB), and at 32 MiB, the step that holds ten families' lists,
  1 KiB (32,623 clusters). The rule is the
  installer's `fatpack.rs`: the smallest power-of-two cluster that gives a
  FAT16 of 4,101 to 32,768 clusters (a FAT12 of 16 to 4,068). Microsoft's
  table gives the same 2 KiB at 64 MiB; at 96, 128 and 256 MiB it would take
  half the engine's cluster (about 49,000 to 65,500 clusters, also valid FAT16), but
  both writers must make the same bytes, so one rule holds for both:
  `card_image.py` writes it (`fat_geometry`: FAT16 at 64 MiB, QEMU's 1 MiB
  FAT12 with 512-byte clusters), and `tools/catalog.py`'s fit count uses the
  same function.
- `firmware/` and `firmware.json` carry the hidden and system attributes, so a
  PC shows only the README before the first boot.
- **Android and PCs see one drive, as before.** Before the first boot, info is
  still the one entry vold mounts (OA-2); after it, D60 retypes it Linux
  reserved (OA-33) and its FAT stays as it is, so Linux still mounts it.
- The README has (since 2026-11-30): "The firmware folder holds files that
  make Wi-Fi, Bluetooth and other parts of the device work. Do not change or
  delete it."

`firmware.json` (format 1):

```json
{
  "format": 1,
  "device": "anbernic-rg-arc-d",
  "release": "0.1.0-alpha1",
  "manifest_version": 1,
  "written_by": "thimsy-installer 0.1.0-test23",
  "packs": [],
  "files": [{"path": "rtw88/rtw8821c_fw.bin", "bytes": 139472, "sha256": "...", "source": "linux-firmware 20260309"}]
}
```

It is written as one line, keys sorted, no spaces. The init scripts read it
with shell builtins that take the first match of a key (`thimsy_json_str`
and `thimsy_json_num` in `lib.sh`), so format 1 also fixes this: the keys
`device`, `format`, `release`, `manifest_version` and `written_by` are only
at the top level; `path`, `sha256`, `bytes` and `source` are only in the
`files` entries, each with `path` before `sha256`; `packs` is a list of pack
ids (strings). No other nested object is allowed. A later format that needs
one is a new format number.

#### 6.1.1 One FAT spec, two writers

The info FAT is not edited: it is made whole, from the README, the firmware
files and `firmware.json`, by a written spec that fixes every byte:
[info-fat.md](info-fat.md) (written 2026-11-30). Two writers implement it: the
engine's `fatpack` (Rust, no FAT crate needed for writing) and
`tools/card_image.py` (Python: `make_fat`, `make_info_fat`, `firmware_json`;
its `info` command makes each image's volume). The spec fixes: the boot sector and BPB values per partition size
(cluster size, reserved sectors, two FATs, 512 root entries), the volume label
and the name-based serial (as now), the directory order (sorted by UTF-8
bytes), when a long name is written and how short names are made (one fixed
rule, numbered in sorted order), cluster allocation (a pre-order walk, each
file contiguous), every time stamp (the release's `SOURCE_DATE_EPOCH`), the
attributes, and zeros everywhere else in the partition. `firmware.json` is
written with sorted keys and no spaces, so it is the same bytes too. FAT has
no symbolic links: a `link_to` entry is written into the FAT as a copy of its
target's bytes, under its own path (it has its target's `bytes` and `sha256`
in the cards file).

A golden fixture, `linux/tests/fixtures/fwpack/` (a small spec file, a few
firmware files, the expected `firmware.json`, and five cases' sha256 and
sector dumps, with and without firmware, at 1, 64 and 96 MiB; info-fat.md
10), is the contract: `card_image.py`'s tests (`FwpackFixtureTest`) and the
engine's `fatpack` tests must both reproduce it byte for byte. The installer
keeps a copy under its engine's test data with the same sha256s, and a test
on each side checks it; the installer's copy and test are on its branch
`step/linux-cfw`.

Why this place, against the alternatives:

| Option | Verdict |
|---|---|
| **The info FAT, grown** | **Chosen.** The installer can write a FAT everywhere with its own writer; the entry already exists, is right behind data, and hides after the first boot; no new GPT entry, so games stays entry 6 and the entry budget keeps room (vold mounts entries up to 7 only, and the ARC-D's route may still need a `trust` entry, plan 8.6). |
| A new `firmware` entry (FAT, Linux reserved) | Clean, never seen by a PC, but games moves to entry 7, the last one vold accepts, and every rule that says "games is entry 6" (gpt_check, D60, tests, docs) changes. Kept as the fallback if the info FAT proves a problem on Android (open question 3). |
| The ext4 data partition | The installer cannot write ext4 on Windows or macOS without filesystem tools (plan 8.2: "Avoid"). |
| The root (EROFS) | Read-only; per-device firmware in it would tie the root to one device for good and need an EROFS writer in the installer. |
| The games exFAT | Made at first boot, so the installer cannot write it; and it is the user's library, which Android and PCs can change. |

### 6.2 What the init does

`S00base`, right after `/storage` is mounted (and before `S03modules` loads
any module):

1. Find the partition named `info` on the boot disk only (the same
   `thimsy_find_part "$BOOT_DISK" info` rule as `data`; never another card's,
   never an eMMC's).
2. `mount -t vfat -o ro,nosuid,nodev,noexec,utf8,shortname=mixed` it at
   `/run/thimsy/info`. No check runs on it: it is mounted read-only, and a
   failed mount is a warning, not a stop.
3. Use the pack only when `/run/thimsy/info/firmware` is a directory **and**
   `/run/thimsy/info/firmware.json` is there: a `firmware/` folder with no
   `firmware.json` is no pack (the image genimage writes has an empty one,
   info-fat.md; a firmware upgrade writes `firmware.json` last, OA-66). Read
   `device`, `release` and `manifest_version` from `firmware.json`'s first
   line; a `device` that is not this device's id skips the pack with a
   warning (an empty one is taken). Then write the folder's path, with no
   newline, to `/sys/module/firmware_class/parameters/path`. The kernel then
   looks there first for every firmware file, then in `/lib/firmware` as
   before (`firmware_class.path`, which is writable at run time). A kernel
   without that parameter, or a failed write, leaves the pack unused with a
   warning.
4. Log `firmware pack: <device> <release> (manifest <N>) on <partition>`
   from those fields (shell builtins only; the boot budget allows no
   `sha256sum` here). Each case that skips the pack logs why.

Rules this adds:

- thimsy-session's volume policy and the MTP responder never offer `info`
  (PARTNAME `info` on the boot disk), whatever its type. The volume policy
  already takes only the basic-data `games` partition on the boot disk
  (`VolumePolicy.cpp`); a test pins it for `info` (section 8).
- A card written by Etcher or `dd` from an image without firmware boots with
  no firmware pack: Wi-Fi and Bluetooth may not work, and Nano says so (C++,
  later). Complete images for Etcher users carry the pack (6.4).
- A firmware pack for another device (`firmware.json`'s `device` is not
  device.json's `id`) is not used: step 3 stops there and a warning is logged.

`deferred/D62fwcheck` (new, after D60): once per pack (keyed by
`firmware.json`'s release and `manifest_version`), `sha256sum` every file
against `firmware.json` and write the result to
`/storage/.config/thimsy/firmware-check` (`ok`, or the files that differ; `differs firmware.json` for a list that is
cut short or names no file).
Nano shows it later (C++, later). It never changes the card.

Kernel options added to `kernel-critical.conf`'s `[all]` section, so the
conformance check holds them for every family (and the QEMU fragment test,
`test_defconfig.py`, for QEMU): `CONFIG_FAT_FS=y`, `CONFIG_VFAT_FS=y`,
`CONFIG_NLS=y`, `CONFIG_NLS_CODEPAGE_437=y` (the default codepage),
`CONFIG_NLS_ISO8859_1=y` and `CONFIG_NLS_UTF8=y`, `CONFIG_FW_LOADER=y`.
`NLS_ISO8859_1` is needed because vfat loads its I/O charset even with the
`utf8` option, and the default is `CONFIG_FAT_DEFAULT_IOCHARSET`
(`iso8859-1`); without it the mount fails and the device has no firmware.
`CONFIG_FAT_DEFAULT_IOCHARSET` is left at its default, and the conformance
check refuses a family config that sets it to a charset whose `NLS_*` option
is not built in.

Limits, stated: a built-in driver that asks for a file before `S00base` runs
does not see the pack (that is what `CONFIG_EXTRA_FIRMWARE` is for, 6.3);
the FAT is case insensitive, which is why `check` refuses case-only clashes.

### 6.3 Firmware built into the kernel

`builtin` entries cannot come from the card: the kernel needs them before any
filesystem is mounted. The image build fetches them from the same lock (a
Buildroot package, `thimsy-firmware-builtin`, reading the locked catalog for
the family's built-in list, each file checked by sha256) and builds them into
the kernel as `linux-firmware.fragment` says. With the licence gate gone,
every built-in file ROCKNIX builds in is built in here too, the H700 `.panel`
files included.

### 6.4 The root and the complete images

- The hardware pack's `usr/lib/firmware` is no longer copied into each root
  (G8-2 changes): the root carries no loadable firmware, and the info FAT is
  the one place a device's firmware comes from. `/lib/firmware` stays as the
  kernel's fallback path, empty unless a package puts something there.
  *Not yet (DECISIONS.md BUILD-14, 2026-12-21):* until the installer writes
  the pack, `package/thimsy-firmware` installs the family's whole list
  (`firmware.json`) into the hardware pack's `/lib/firmware`, which G8-2 still
  copies into every root, so the first ARC cards have Wi-Fi and Bluetooth; a
  pack on the info FAT is read first.
- Complete images (`-complete.img.zst`, published only for certified
  devices, plan 8.2 and 4.5) are made from the same parts and layout as the
  installer's cards (D13), with the device's firmware in the info FAT. Once
  the engine's assembler exists, the release build runs it
  (`thimsy-installer card-assemble`). Until then `tools/catalog.py fwpack`
  writes the info FAT by the spec (6.1.1) from the lock and the downloaded
  files and puts it into genimage's image; the golden fixture keeps the two
  writers' bytes equal.

### 6.5 Changes to the card layout checks

Done 2026-11-30:

- `gpt_check.py`: info's size comes from the layout (`--info-mib`, from
  `card.conf`'s `CARD_INFO_MIB`, which `post-image.d/40-gpt-check.sh`
  passes): with it, exactly that size; without it, a multiple of 32 MiB up to
  256 MiB (OA-61), or QEMU's 1 MiB. The tail and games-gap rules are
  unchanged and count from info's end.
- `card_image.py info`: the size from the cfg as before (`28-info.sh` checks
  it against `CARD_INFO_MIB`); FAT16 at 16 MiB and more, by the spec
  (6.1.1); an empty `firmware/` folder (hidden, system) and no
  `firmware.json` in the image genimage writes. `S00base` treats a
  `firmware/` folder without `firmware.json` as no pack, with a log line, not
  a warning.
- `board/rk3566/genimage.cfg`: `info` size 64M, image size 2473M; comments
  updated (QEMU's keeps 1M, 2410M).
- IMPLEMENTATION E.6 and E.7.1, `linux/docs/init.md` (S00base, D60's
  offsets), `board/common/card-info/README.txt`, D60firstboot's comments.

## 7. Board check (owner decision 4)

A card is made for one device, but nothing stops it from being put in
another. TODO.md's board-check item states the risk: today a card for one
RK3566 device boots in another RK3566 device with the wrong device tree
(wrong regulators or display timings in the worst case). The check must use
something the card does not decide. The card's own device tree is not such a
thing: the kernel always gets the card's single FIT DTB, so comparing
`/proc/device-tree/model` with device.json's `model` can never fail, and that
check is dropped.

What identifies the device, per family, is a Phase 0 item (TODO.md names the
candidates: Rockchip's board id from vendor storage, the model the factory
loader reports, or a board ADC or hardware-revision reading). The catalog
records the answer per device as `boot.board_id` (4.1); a device without one
is not installable. For RK3566 the first candidate is known from mainline
U-Boot's `rgxx3-rk3566` board code (read on master on 2026-11-29; to check at
the U-Boot the fork pins): it reads SARADC channel 1 and matches a value
±15, and the ARC-D and ARC-S share 183, so it tells them apart by whether
the eMMC answers (the RG353P and RG353PS, and the RG353V and RG353VS, share
values the same way). So the RK3566 identity is the ADC value plus eMMC
presence.

Where the check runs:

- **In U-Boot, when the card's own mainline U-Boot runs** (the ARC-S, the
  RG353VS, and the ARC-D under routes (a) and (b)): `rgxx3-rk3566` sets
  `fdtfile` from its own detection. `boot.cmd` compares `${fdtfile}` with the
  device's `uboot_fdtfile`, which the FIT carries (a `/thimsy` node with
  `device`, `model`, `fdtfile` and `enforced`, written by `fit.py --board-id`
  from the device's `board-id`); on a mismatch, or an empty `fdtfile`, it
  prints "This card is for <model>" on U-Boot's console, and where the family
  enforces the check it runs `poweroff` (`CMD_POWEROFF`, with the RK817's
  power-off; a guess to check in Phase 0), never `bootm`. Not enforced, it
  boots after the message, as `S04board` only warns. A FIT without the node
  (an identity not known yet) is not checked (W40-D16c, CU-W40-D16-3).
- **In Linux, always**, because under the ARC-D's route (d) or any vendor
  loader there is no mainline U-Boot to run `boot.cmd`. A new synchronous
  step `S04board`, after `S03modules` (the SARADC driver can be a module),
  reads channel 1 from the SARADC's IIO device (`in_voltage1_raw`, found by
  the IIO device's name, never by a fixed number) and compares it with
  `board_id.adc`. It also compares eMMC presence where the card's device tree
  can see it: an ARC-D card in an ARC-S finds no eMMC and fails. On a
  mismatch it writes `/run/thimsy/wrong-board` with the reason. Where the
  family enforces the check it also writes `/run/thimsy/boot/board-stop` with the
  card's model, and Nano skips Quick Resume, shows "This card is for
  <model>" for 10 s and powers off (W40-D16b, CU-W40-D16-2). One sysfs
  read: no cost to the boot budget worth counting.
- **What Linux cannot see:** an ARC-S card in an ARC-D, if the ARC-S device
  tree leaves the eMMC controller off. That case is caught only in U-Boot. If
  the ARC-D's route has no mainline U-Boot, the owner decides in Phase 0
  whether the ARC-S DTB turns the eMMC controller on (it probes nothing on an
  ARC-S) or the case is accepted and stated.

- **The eMMC appears late.** The RK3566's eMMC host probes asynchronously,
  so a device that has one may not show it yet when `S04board` runs. When
  the card's device has an eMMC and none is seen, `S04board` looks again for
  up to 2 s (`THIMSY_EMMC_WAIT_CS`, shell builtins only, `linux/docs/init.md`)
  before it calls the board wrong.
- **Perfect match (owner, 2026-11-29).** Today the Linux check only writes
  its result: `ok`, `wrong` or `unchecked` (no reading, no IIO device). Once
  the check is enforced, `unchecked` on a device with a known `board_id`
  counts as a mismatch, the same as `wrong`, because a card may start only on
  a perfect match. Until Nano acts on the result, `unchecked` stays a
  warning, and no device is installable (4.5: `board_check_enforced`).

The ADC scale in Linux is assumed to match U-Boot's (both raw 10-bit
readings; a guess). Phase 0 reads the value on the ARC-D and the ARC-S, in
U-Boot and in Linux, and the overrides record it. The installer's Done step
says the card only starts on the chosen model.

## 8. Tests (written with the work, run later)

All standard library `unittest`, under `linux/tests/`, with fixtures in
`linux/tests/fixtures/`, unless marked C++. The `rocknix-mini` fixture gains
what the new reads need, shaped like the tag: `packages/linux-firmware/kernel-firmware/`
with `package.mk`, `firmwares/any.dat` (with `brcm/*` and `rt*/*` lines) and
`firmwares/x86_64.dat`, no `aarch64.dat`, no project or RK3566 `config/`
folder; an H700 `config/kernel-firmware.dat`; an `extra-firmware/rtl_bt/`
overlay file; one adding patch; one other firmware package; an
`extra-firmware` fixture repository; and `linux-firmware/` with WHENCE, a few
files (`rtw88/rtw8821c_fw.bin`, `rtl_bt/rtl8821cs_fw.bin`,
`rtl_bt/rtl8821cs_config.bin`, a `brcm/...-sdio.bin`, a `brcm/...-pcie.bin`)
and one `Link:`.

`tests/thimsy_import/test_firmware.py` (replaces the D24 tests):

- `test_rk3566_reads_only_any_dat`: as at the tag, RK3566 reads
  `firmwares/any.dat` and nothing else; the missing `aarch64.dat` and project
  and device lists are skipped without an error.
- `test_lists_read_in_order_when_present`: a fixture copy that adds
  `firmwares/aarch64.dat` and the project and device lists gets them after
  `any.dat`, in ROCKNIX's order.
- `test_device_dat_replaces_package_lists`: H700, with its
  `config/kernel-firmware.dat`, does not get `any.dat`.
- `test_find_file_path_order`: a `kernel-firmware.dat` in each of the seven
  places; the first in ROCKNIX's order wins.
- `test_patterns_expand_against_whence`: `rt*/*` becomes every file under
  the `rt` folders at any depth; a `Link:` becomes an entry with `link_to`.
- `test_pattern_without_match_stops`: exit 2, naming the pattern.
- `test_overlay_replaces_upstream`: the overlay's `rtl_bt` file has source
  `rocknix` and `replaces`.
- `test_patch_added_files_are_thimsy_release`; `test_binary_patch_stops`.
- `test_extra_firmware_by_family`: RK3566 gets `aw88166_acf.bin` from
  `rocknix-extra-firmware` at the package's commit.
- `test_pcie_removed_unless_x86_64`: the fixture's `brcm/...-pcie.bin` is
  gone on RK3566 and kept on AMD64; the fix is recorded as `remove`.
- `test_remove_with_kernel_config_condition`: a `remove` with
  `kernel_config` applies only when the family's config does not set the
  option to `y`; one with `firmware_package` only when `FIRMWARE=` names it.
- `test_cleanup_script_stops`: a `scripts/cleanup.sh` in any of
  `find_file_path`'s places stops the import with exit 3.
- `test_unknown_post_processing_stops`.
- `test_first_pass_scope_is_device`: every file of RK3566's expanded list is
  `device` scope, and no pack is made.
- `test_arc_d_default_card_has_its_wifi_and_bt`: the ARC-D's default card
  includes `rtw88/rtw8821c_fw.bin`, `rtl_bt/rtl8821cs_fw.bin` and
  `rtl_bt/rtl8821cs_config.bin`.
- `test_licences_recorded_never_excluded`: no entry has `decision` or
  `fetch_candidate`; the proprietary one has its licence note; the
  built-in fragment lists the `.panel` file.
- `test_install_block_guard`: a changed `makeinstall_target` stops the import
  with exit 3.

`tests/thimsy_import/test_golden.py`: regenerated goldens for
`firmware.json` format 2.

`tests/test_catalog_tool.py` (new):

- `test_build_merges_generated_and_overrides`; `test_build_is_deterministic`.
- `test_every_config_xml_dtb_has_an_entry` (from `catalog-index.json`);
  `test_image_suffix_for_shared_dtbs`; `test_variants_grouped_with_questions`.
- `test_status_rules`: imported needs a device.json; deferred needs a reason;
  installable needs parts, a layout and a `board_id`.
- `test_check_refuses_case_clash`, `..._bad_fat_name`, `..._absolute_or_dotdot`,
  `..._too_large_for_info`, `..._unexpanded_pattern`, `..._no_board_id`.
- `test_rk3566_info_stays_64_mib` (OA-63: the ARC-S with its default pack
  fits 32 MiB, plus the padding); `test_every_family_has_its_right_info_size`
  (OA-63: 96 MiB for SM8250, SM8550, SM8650 and SM8750, 64 for the rest, none
  fixed), `test_build_reports_each_familys_size_largest_device_and_padding`,
  `test_check_refuses_a_size_without_the_padding`,
  `..._an_info_size_not_in_32_mib_steps`,
  `..._more_than_the_right_size_until_fixed`,
  `test_the_padding_absorbs_growth_once_fixed`,
  `test_check_counts_the_devices_lists_once_every_size_is_known` (the largest
  list, its default pack counted),
  `test_fat_geometry_at_the_32_mib_steps` (32, 64, 96, 128, 160, 192 and
  256 MiB), `test_fat_geometry_at_96_mib` (worked by hand),
  `test_right_size_steps` (a list just under and just over each step, plus
  the padding), `test_right_size_from_a_list` (`firmware_measured.per_device`,
  firmware-sizes.md) and `test_each_family_has_its_largest_device_at_the_newest_tag`
  (the default pack counted).
- `test_lock_with_fake_fetcher`: a fetcher stub returns bytes per URL; the
  lock records sizes and hashes, drops a failing URL, fails an entry with none,
  fails when two URLs disagree; `manifest_version` goes up on a second lock.
- `test_lock_publishes_parts_once_by_hash`: two devices sharing `uboot` list
  one part.
- `test_parts_reproduce_genimage_image`: on a small synthetic image, the parts
  placed by the layout with the pinned GUIDs give the image byte for byte; a
  changed byte in a part fails the lock.
- `test_unversioned_cards_file_on_fixed_tag`: the lock writes
  `thimsy-linux-cards.json` with the same bytes as the versioned one.
- `test_declared_by_from_modinfo`: a fake `modinfo` output fills `declared_by`
  and the report lists undeclared files without removing them.
- `test_fixes_tar_is_deterministic`.
- `test_cards_json_matches_schema`.

`tests/test_card_image.py`: `test_fat16_info_at_64_mib` (2 KiB clusters),
`test_fat12_below_16_mib`, `test_info_has_empty_firmware_dir_hidden`,
`test_fwpack_matches_golden` (with and without firmware, byte for byte with
`fixtures/fwpack/`), `test_fwpack_golden_hash_recorded`,
`test_fwpack_same_bytes_twice`, `test_fwpack_refuses_overflow`.

`tests/test_layout.py` and `tests/test_gpt_check.py`:
`test_info_size_from_card_conf`, `test_image_ends_a_mib_after_a_64_mib_info`,
`test_games_start_2474_mib_on_rk3566` (CU-DATA-ROOM-2's rows since 2026-12-28), `test_refuses_info_over_256_mib`.

`tests/test_defconfig.py`: `test_kernel_critical_has_vfat_nls_options`
(`[all]` holds `FAT_FS`, `VFAT_FS`, `NLS`, `NLS_CODEPAGE_437`, `NLS_ISO8859_1`,
`NLS_UTF8`, `FW_LOADER`), and the QEMU fragment test checks the same lines.
The import's conformance tests (`test_conformance_check.py`) gain
`test_fat_default_iocharset_needs_its_nls`.

`tests/test_rcs.py` (`TestS00Base`, with the fake root):
`test_info_mounted_read_only_and_firmware_path_set`,
`test_no_info_partition_warns_and_boots`,
`test_info_on_another_card_is_ignored`,
`test_pack_for_another_device_is_not_used`,
`test_firmware_path_set_before_s03modules`; and `check_rcs.py` keeps
`sha256sum` off the synchronous path. `TestD62`: `test_check_once_per_pack`,
`test_mismatch_listed`. `TestS04Board`: `test_adc_in_window_boots`,
`test_adc_out_of_window_writes_wrong_board`,
`test_emmc_present_on_a_no_emmc_device_is_wrong_board`,
`test_iio_device_found_by_name`, `test_reads_no_device_tree_model`.

`tests/test_post_image.py` (`BootCmdTest`, reading boot.cmd as text; there is
no fake U-Boot to run it): `test_board_check_before_bootm` (the check sits
between `fdt addr` and `bootm`, compares `${fdtfile}` with the node's
`fdtfile`, prints the model, and reaches `poweroff` only when `enforced` is
"1"), `test_board_node_names_match_fit_py`,
`test_boot_img_script_passes_the_board_id`. `tests/test_fit.py`
(`BoardNodeTest`): the catalog's `board-id` gives the node, the `.its` carries
it, `verify_fit` and `check_boot_img` read it back, an unknown identity writes
none, and a wrong device, a bad `fdtfile`, `enforced` or model are refused.

C++ (thimsy-session, `tests/volume_policy_test.cpp`, written, run with the
session's tests): `TEST(Classify, TheBootDisksInfoIsNeverADriveWhateverItsType)`
(the review's `test_session_never_offers_info`), and in the MTP storage list
the session hands `umtprd` (mtp_plan), `TEST(MtpStorages, InfoIsNeverOffered)`
(`test_mtp_never_offers_info`).

## 9. Open questions, with recommendations

1. **Signing the release file.** Recommend: the release publishes
   `thimsy-linux-<release>-cards.json.minisig` and the unversioned file's
   `.minisig` from the first release that has a key; the installer uses a
   fetched file only when its signature verifies, and the bundled copy
   otherwise (installer section 4). Until the key exists, a new device or a
   firmware fix needs a new installer build.
2. **Narrowing the first pass.** Recommend: keep everything ROCKNIX installs
   (about 42 MiB on RK3566) until a device has been tested; then move what
   it does not need to a pack, from `declared_by` and the test, one override
   at a time.
3. **Info FAT or a separate entry.** Recommend the info FAT (6.1). Check on the
   ARC-D in Phase 0 that Android's vold mounts a 64 MiB FAT16 basic-data
   entry without a set-up prompt, as it does the 1 MiB FAT12; if not, move to
   a separate Linux-reserved entry.
4. **The root's `/lib/firmware`.** Recommend empty (6.4), so one place holds a
   device's firmware. The cost: a card written by Etcher from a bare image has
   no Wi-Fi. Complete images cover Etcher users of certified devices.
5. **`install.json` in the info FAT.** The installer cannot write the data
   partition, where `thimsy-prop` reads it now. Recommend: the installer writes
   it to the info FAT when the flow later offers a profile, and `S00base` copies
   it to `/storage/thimsy/install.json` once if that is absent. Not in the
   first flow.
6. **Built-in versus loadable.** Some drivers ROCKNIX builds in only for their
   firmware. Recommend: keep ROCKNIX's choices in the first pass; move a driver
   to a module only when a device needs a firmware fix without a new kernel.
7. **linux-firmware's tag.** Recommend ROCKNIX's `PKG_VERSION` in the first
   pass, then a newer tag per device only after testing on that device.
8. **Mirrors.** git.kernel.org's plain view and GitLab's raw view are not
   promised to stay. Recommend: if either fails in practice, the release also
   publishes the device's files in the `-firmware-fixes.tar` (allowed now) and
   lists it as the last URL.
9. **Sharing the root between devices (D13, D25).** The first parts are a
   root per device, so a release publishes about as many root bytes as it
   has installable devices (two on RK3566 now). Recommend: keep that while
   waves 0 and 1 have few devices; before wave 2, decide whether the card
   carries the tier root, the GPU pack and a device pack as separate EROFS
   images that `S00base` stacks (fewer bytes per release, a new boot step), or
   keeps one root per device. The installer's assembler is the same either
   way. For the owner.
10. **The board check without mainline U-Boot.** See section 7's last case:
    turn the eMMC controller on in the ARC-S DTB, or accept that an ARC-S card
    in an ARC-D is caught only by U-Boot. Decided in Phase 0 with the route.
11. **Headroom on RK3588 and SM8750.** Answered by OA-61 to OA-63: each
    card carries only its own device's list, and each info partition is the
    step that holds the family's largest list plus 32 MiB of padding, so
    RK3588 takes 64 MiB (61.2 MiB free) and SM8750 96 MiB (60.3 MiB free,
    firmware-sizes.md 1), not 128 MiB. Until a family's first card ships, a
    list that grows moves it to the next step; after that, growth uses the
    padding, and a list that no longer fits moves files to packs (6.1).
    linux-firmware's growth across recent tags was measured
    (firmware-growth.md).

## 10. Changes after the review (2026-11-29)

- Section 3 corrected: at the tag RK3566 reads only `firmwares/any.dat`; its
  `brcm/*` and `rt*/*` lines carry the ARC-D's own Wi-Fi and Bluetooth
  firmware; `find_file_path`'s real order; the `*-pcie.*` removal and the
  `cleanup.sh` step; no SDIO removal rule at the tag. Sizes measured.
- Scope: every file of the family's list is on the card in the first pass;
  the `accessory` scope and the default-off `usb-wifi` pack are gone;
  `declared_by` records what the built drivers declare.
- Info partition: a size per family, chosen so the games start does not
  move again. First 128 MiB on RK3566 (from 32); then, after every family's
  firmware was measured (firmware-sizes.md), 64 MiB on RK3566 and every
  family but SM8550 (256 MiB): FAT16 with 2 KiB clusters, games at 2474 MiB
  on RK3566.
- Info partition, OA-61 (2026-11-29): each family's size is the smallest
  multiple of 32 MiB that holds its measured list: 32 MiB on H700, 192 MiB on
  SM8550 (not 256 MiB), 64 MiB on the rest, RK3566 included (games still at
  2474 MiB). `families.json` gains `info_fixed`, false for every family until
  its first card ships. This answers question 11.
- Info partition, OA-62 and OA-63 (2026-11-29, 2026-11-30): each card carries
  only its own device's list (4.8), and each family's size is the smallest
  32 MiB step that holds its largest single device's list (default packs
  included), plus 32 MiB of padding: 64 MiB on H700, the Rockchip and Amlogic
  families, SDM845, SM4450 and SM6115 (RK3566 unchanged, games at 2474 MiB),
  96 MiB on SM8250, SM8550 (not 192 MiB), SM8650 and SM8750. This replaces
  OA-61's full-list rule and OA-62's "at least 16 MiB free".
- Fixes: a `remove` kind with conditions; `cleanup.sh` stops the import.
- Parts (D13): the release publishes each device's card parts and the
  layout, and complete images only for certified devices; a parity check
  against genimage's image.
- The info FAT is made by one written spec, with a golden fixture both
  writers must reproduce.
- Kernel options: `NLS` and `NLS_ISO8859_1` added, with a test.
- Board check: the device-tree model check is dropped; the identity is read
  from the hardware (`boot.board_id`), in U-Boot where ours runs and in
  Linux always; the identity source stays a Phase 0 item per family.
- Boot facts gain `start`, `back_to_internal` and `board_id`; variants are
  grouped with typed questions (D14).
- Signing: a fetched cards file is used only when signed; an unversioned copy
  on a fixed release tag replaces `latest/download`.

## 11. What is implemented (2026-11-29)

IMPLEMENTATION.md E.7.1 has the details. Written and tested: the importer's
format 2 firmware lists (5.1), `--list-only`, `tools/catalog.py` `build`,
`check`, `lock` and `export` (4.5, 5.2; `lock` is tested with a fake fetcher
and nothing has been fetched), `schema/catalog.schema.json` and
`schema/cards.schema.json`, the catalog data for every product at tag
20261101 (4.1; lists not read are said so per entry), `S00base`'s firmware
pack, `S04board` from a per-device `board-id` file, `D62fwcheck`, and the
kernel options (6.2), and the info size rule (6.1, OA-63: `fit_step_mib`,
`right_size_mib` with the 32 MiB padding, `family_info_size`, `info_fixed`,
`check`'s 32 MiB steps, `build`'s report of each family's size, largest
device, padding and free space), and OA-62's per-device lists (4.8: `components.json`,
`hardware.json` for every product, the `usb-adapters` pack, the unused-pool
report, the lock's undeclared-file warning, `check`'s pack fit lines, the
per-device measure at linux-firmware 20261124), and OA-65's Thimsy additions
(4.8: `families.json`'s `thimsy_additions`, S922X's `gxl_mpeg12.bin` and
SM8750's `gen80000_aqe.fw`; the RK3588 CM5 boards keep the AX210's Intel
files only). OA-63's sizes are set in
`families.json` (6.1). The info layout change and its FAT spec (6.1, 6.1.1,
6.5; 2026-11-30): RK3566's info is 64 MiB FAT16 at 2408 MiB, the image ends
at 2473 MiB and games starts at 2474 MiB (moved on 2026-12-28,
CU-DATA-ROOM-1, -2); [info-fat.md](info-fat.md) is the
spec, `card_image.py` its Python writer, and `linux/tests/fixtures/fwpack/`
the golden fixture (the installer's copy and test are still to come). The
other families have no layout yet. Not yet: `fwpack` and complete images
(6.4), the root without loadable firmware (6.4), `thimsy-firmware-builtin`
(6.3), and the C++ parts (6.2, 8); U-Boot's board check (7) is written but
not run on a unit. No device is
installable: the ARC-D and the ARC-S are still blocked by their level (no
build reported), the family's board check (not enforced) and their
unexpanded firmware patterns (the import has not run with a linux-firmware
checkout).

Three readings differ from this file and are noted in E.7.1: the patch's
`.txt` files are not in WHENCE, so `copy-firmware.sh` does not copy them in
ROCKNIX's own build; SM8750's `FIRMWARE` is empty though `extra-firmware`
has an SM8750 folder; and a 128 MiB FAT16 takes 2 KiB clusters by Microsoft's
table. The first is settled: the importer leaves such files out (5.1). The
last is settled too: the installer's `fatpack.rs` rule gives 4 KiB at
128 MiB (6.1), and `catalog.py` uses that rule; at 64 MiB, the size of ten
families, both rules give 2 KiB; at 96 MiB, the size of four, Microsoft's
table gives 2 KiB and the engine's rule 4 KiB.
