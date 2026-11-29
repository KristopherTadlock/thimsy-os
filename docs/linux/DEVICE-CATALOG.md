# The Linux device catalog and the firmware pack

Date: 2026-11-29. Design only: nothing here is built, run or tested yet.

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
   "Boot card match", OA-58, the board-check TODO).

It keeps the card rules already decided: the SD-only principle (nothing is
written to internal storage), D13 (one card assembler, in the installer's
engine, also used by the release build), D25 (tier root, GPU pack, hardware
pack), D26 (waves, a status per product), OA-2 and OA-33 (the info FAT, hidden
after the first boot), OA-9 (pinned GPT GUIDs in the image, random ones on
each card), OA-55 Q10 and OA-58 (the boot card's exFAT is the library), OA-56.

## 1. Summary

- **One source of truth: the fork.** `thimsy-import` reads ROCKNIX's tree and
  writes each family's firmware lists; Thimsy's hand-written overrides sit
  beside them; `tools/catalog.py build` merges both into
  `linux/catalog/catalog.json` (committed, no hashes). At release time
  `tools/catalog.py lock` pins every file by URL, size and sha256 and writes
  the release asset `thimsy-linux-<release>-cards.json`. The installer reads
  only that file (a bundled copy, or the one published with the newest
  release). It never edits it.
- **Firmware lives in the info partition**, entry 5, the FAT that OA-2 put on
  every card. It grows from 1 MiB to a size per family (32 MiB on RK3566) and
  becomes FAT16. The installer adds a `firmware/` tree and `firmware.json` to
  it with a pure-Rust FAT writer, on Windows, macOS and Linux, with no root
  and no filesystem tools. `S00base` mounts it read-only and points the
  kernel's firmware loader at it before any module loads.
- **Every ROCKNIX product has a catalog entry** with a status: `imported`,
  `catalogued` or `deferred` (with the reason). The installer offers only
  imported devices that have a published card, each its own exact model.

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
  `board/<family>/devices/<id>.json` (`schema/device.schema.json`; `status`
  is `imported|built|boots|works|certified`). Only the RG ARC-D and RG ARC-S
  have one.
- The card (IMPLEMENTATION E.6, `board/rk3566/genimage.cfg`): `uboot`,
  `boot`, `root` (EROFS, read-only), `data` (ext4, `/storage`), `info` (1 MiB
  FAT12 `THIMSY-INFO` with `README.TXT`, made byte by byte by
  `tools/card_image.py info`), image end at 2410 MiB, then `games` (exFAT)
  made by `D60firstboot` at 2411 MiB. `gpt_check.py` checks every cfg and
  image. GUIDs are pinned per release and device (`card_image.py cfg`), and
  `D60firstboot` step R makes them random on a card's first boot.
- G8-2: each device's root gets the hardware pack's `usr/lib/firmware`
  (the files that passed D24).
- The image has no uevent module loading: `S03modules` loads device.json's
  `modules` after `S00base`.

## 3. What ROCKNIX does (tag 20261101)

Read on 2026-11-29 from ROCKNIX's GitHub at tag `20261101` through page
summaries; the importer's own reading of a checkout is the authority, and
anything below that the import contradicts is corrected there.

- `packages/linux-firmware/kernel-firmware/package.mk`: linux-firmware
  `PKG_VERSION="20260309"` from `cdn.kernel.org`. Its `post_patch` runs
  linux-firmware's `copy-firmware.sh` into `.copied-firmware`, then copies
  the package's own `extra-firmware/` folder over it ("copy extra firmware
  files (or overwrite upstream ones)"): `cirrus/`, `panels/`, `rtl_bt/` (for
  example `rtl8723ds`, `rtl8723fu`, `rtl8761b`, `rtl8852bs` BT firmware and
  configs). Its `patches/` holds `kernel-firmware-02-add-brcmfmac-43xxx-configs.patch`,
  applied to the linux-firmware tree by ROCKNIX's build.
- `makeinstall_target` builds one list: `config/kernel-firmware.dat` if the
  build finds one, else the package's `firmwares/any.dat` and
  `firmwares/${TARGET_ARCH}.dat`; then the project's
  `kernel-firmware-any.dat` and `kernel-firmware-${TARGET_ARCH}.dat`; then the
  device's (`devices/<FAMILY>/config/kernel-firmware-*.dat`). Each line is a
  `find` pattern inside the copied tree; every file it matches is copied with
  its path. `any.dat` covers USB Wi-Fi and Bluetooth dongles (Atheros,
  Ralink, MediaTek, `brcm/*`), Mali `arm/mali*` and Amlogic `meson/vdec`.
  Then per-family fixes: RK3588 links Realtek BT files, SM8250 moves
  `qcom/sm8250/Thundercomm/RB5/*` up, SDM845 copies `wlanmdsp.mbn`.
- **RK3566 has no `devices/RK3566/config/kernel-firmware.dat` at the tag**
  (404), so it takes the package and project lists. The importer reads only
  that one file today, so for RK3566 it misses ROCKNIX's actual list. Fixed in
  section 5.1.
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
entries too. This is what makes the card an exact match: one entry, one card,
one model.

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
| `card` | the layout name, `min_bytes`, `recommended_bytes`, the info partition's offset and size, the games start |
| `boot` | facts the installer turns into instructions: `slots` (1 or 2), `slot` (which one boots Linux), `slot_label` (as printed on the device, when known), `internal` (`android`, `stock-linux` or `none`: what the internal storage holds and keeps), `first_boot_minutes` |
| `variant_note` | how to tell this model from a close one ("rev6 panel: units sold after ..."), when the family has such variants |
| `firmware` | the device's firmware entries (4.2) |
| `packs` | optional firmware packs (4.3) |
| `builtin_firmware` | firmware built into the kernel (`CONFIG_EXTRA_FIRMWARE`): recorded only; it is inside the image |

The first pass, by family (counts from section 3):

| Family | Entries | Status | Reason or note |
|---|---|---|---|
| RK3566 / RK3568 | 16 | ARC-D, ARC-S `imported`; the other 14 `catalogued` | wave 1; RG DS and DS Plus are also Android Thimsy (GammaOS Next) targets |
| H700 | 38 (19 DTBs, DDR4 and DDR3) | `catalogued` | wave 1; DDR type and panel revision are separate entries |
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
  "driver": "RTW_88",
  "load": "file",
  "scope": "device",
  "source": {"kind": "linux-firmware", "tag": "20260309", "path": "rtw88/rtw8821c_fw.bin"},
  "licence": "Redistributable. See LICENCE.rtlwifi_firmware.txt for details.",
  "licence_files": ["LICENCE.rtlwifi_firmware.txt"],
  "origin": ["projects/ROCKNIX/packages/linux-firmware/kernel-firmware/firmwares/aarch64.dat"]
}
```

- `path`: where it lands, relative to the firmware root (what the driver asks
  the kernel for).
- `purpose`: `wifi`, `bluetooth`, `gpu`, `video`, `audio`, `dsp`, `modem`,
  `panel`, `regdb`, `licence`, `other`. From the `.dat` file's `# DRIVER`
  comment where it maps, else from the path's top folder, else `other`, and
  overridable.
- `load`: `file` (the kernel loads it from the filesystem at run time: the
  installer writes it) or `builtin` (in `CONFIG_EXTRA_FIRMWARE`: the image
  build puts it in the kernel; section 6.3).
- `scope`: `device` (named by the family's own lists, its built-in block or
  its `FIRMWARE=` packages: hardware the device has) or `accessory` (from
  ROCKNIX's package-wide and project-wide lists: USB dongles and other chips
  the family's devices do not have). First pass only; overrides fix it per
  device after testing.
- `source`, one of:
  - `linux-firmware`: `tag` and `path` in linux-firmware. A `Link:` entry of
    WHENCE becomes its own entry with `link_to` (FAT has no symbolic links:
    the installer writes a copy under the link's name).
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
    `thimsy-linux-<release>-firmware-fixes.tar`: files added by ROCKNIX's
    `kernel-firmware/patches/*.patch`, files from packages whose source has
    no raw URLs (a tarball only), and Thimsy's own per-device fixes after
    testing. `made_from` records how (the patch path, the package and its
    version).
- `fix`: ROCKNIX's per-family post-processing as data: `{"kind": "copy" |
  "move", "from": "<path>"}` (SDM845's `wlanmdsp.mbn`, SM8250's move) or
  `link_to` (RK3588's links). An install command the importer does not know
  stops the import, as the built-in block's lines do now.
- `licence`: the licence text WHENCE gives for the file, or the package's
  `PKG_LICENSE` with a note (`"proprietary (ROCKNIX extra-firmware, no licence
  file)"`), or `null` with `licence_note` when nothing is known. Recorded,
  never used to leave a file out (owner, 2026-11-29). `licence_files` names
  linux-firmware's licence texts for the file; each also gets its own entry
  (`purpose: licence`) under `LICENCES/`, so a card carries the terms of what
  it carries.
- `origin`: every ROCKNIX file and block that named it (as `firmware.json`
  does now).

After `lock` (section 4.5) each entry also has `bytes`, `sha256` and `urls`.

### 4.3 Optional packs

`accessory` entries are not on the card by default. They form one optional
pack per device, `usb-wifi` ("USB Wi-Fi and Bluetooth adapter firmware"),
which the installer offers off by default. Overrides can define more packs
(for example a GPU pack's firmware when a device has two drivers). A pack is
`{"id", "name", "default", "firmware": [entries]}`; `name` is plain English
the installer translates through its own tables, so pack ids and names are a
small fixed set the installer knows (`usb-wifi` for now).

### 4.4 Where it lives

```
linux/generated/<family>/firmware.json   importer output, format 2 (5.1); family level
linux/generated/<family>/catalog.json    importer output (products), as now
linux/catalog/families.json              hand: per family: wave, default status and
                                          reason, layout, info size, default boot facts
linux/catalog/devices/<id>.json          hand, optional: per device overrides (4.6)
linux/catalog/catalog.json               tools/catalog.py build: the merged catalog,
                                          committed, deterministic, no hashes
linux/schema/catalog.schema.json         the catalog's schema (devicejson.py's subset)
linux/schema/cards.schema.json           the locked release file's schema
```

`catalog.json` changes in review like any other file, so a firmware change for
one device is a visible one-line diff.

### 4.5 The lock and the release file

`tools/catalog.py lock --release VERSION --out DIR` runs at release time, with
the network, after the images are built:

1. For every `file` entry of every installable device and pack: resolve the
   URLs (below), download each once (content-addressed cache), record `bytes`
   and `sha256`, and check that every URL of an entry gives the same bytes.
2. Build `thimsy-linux-<release>-firmware-fixes.tar` from the `thimsy-release`
   entries (members by path, fixed mtime and owner, sorted), and record each
   member's hash.
3. Add each device's card artifacts: `thimsy-linux-<release>-<device>.img.zst`
   with its `.bmap`, compressed and uncompressed sizes and sha256, split
   parts when GitHub's 2 GiB limit needs them (plan 8.2).
4. Write `thimsy-linux-<release>-cards.json` (format 1, schema
   `cards.schema.json`): the catalog's devices with the locked fields,
   `release`, `manifest_version` (raised on every lock of the same release, so
   a firmware-only fix can be published without a new image), `min_installer`,
   the ROCKNIX tag and commit and the linux-firmware tag. The installer's half
   (section 4 of `linux-cfw-flow.md`) says how it is read and checked.

URLs, first pass (the lock checks each; a host that fails drops out of the
list, and an entry with no working URL fails the lock):

| Source | URLs |
|---|---|
| `linux-firmware` | `https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/<path>?h=<tag>`; `https://gitlab.com/kernel-firmware/linux-firmware/-/raw/<tag>/<path>` |
| `rocknix` | `https://raw.githubusercontent.com/ROCKNIX/distribution/<commit>/<path>` |
| `rocknix-extra-firmware` | `https://raw.githubusercontent.com/ROCKNIX/extra-firmware/<commit>/<FAMILY>/<path>` |
| `upstream` | the host's raw URL at the commit |
| `thimsy-release` | a member of the release's `-firmware-fixes.tar` |

Commits, not tags, in ROCKNIX URLs, so a moved tag cannot change a file; the
hashes catch anything else.

`tools/catalog.py check` (no network; run by the tests and by the release
build before `lock`): the schema; every installable device has an image, boot
facts and at least one firmware entry or an explicit `"firmware": []` with a
note; no two paths of one device differ only by case (the FAT is case
insensitive); every path is relative, has no `..`, no backslash and no
character FAT refuses (`" * : < > ? \ |`), and no component longer than 255;
and the device's `file` entries plus its default packs fit the family's info
partition with the FAT's overhead (section 6.1). Its `--sizes FILE` input is
the lock's byte counts when known, else an estimate per entry.

### 4.6 Overrides

`linux/catalog/devices/<id>.json`:

```json
{
  "id": "anbernic-rg-arc-d",
  "status": "imported",
  "boot": {"slots": 2, "slot": 1, "slot_label": "TF1", "internal": "android", "first_boot_minutes": 3},
  "firmware": {
    "add": [],
    "remove": ["brcm/brcmfmac43455-sdio.bin"],
    "scope": {"rtl_bt/rtl8821cs_fw.bin": "device"},
    "replace": []
  },
  "notes": {"/boot/slot_label": "guess until Phase 0"}
}
```

`remove` takes paths or patterns; `add` and `replace` take whole entries
(usually `thimsy-release` fixes). Every change says why in `notes`. The
ARC-D's boot facts are guesses until Phase 0 proves its SD-only route (plan
8.6), and the file says so.

### 4.7 Why the fork, and why one published file

- The firmware a card needs depends on that card's kernel, device tree and
  drivers (a newer `rtw88` driver can need a newer `rtw8821c_fw.bin`). Only the
  fork knows those, and only at the release that built them. A list kept in
  the installer could drift from the image it is written next to.
- The fork already imports ROCKNIX per family with hash guards; the catalog is
  one more output of the same import, reviewed in the same diffs.
- One published file, the same format bundled or fetched, means the engine has
  one reader and one set of checks, and the protocol samples test it. A new
  device or a firmware fix reaches users with a release, without an installer
  update. Merging Linux entries into the installer's `catalog/devices/*.yaml`
  was rejected: the YAML's `Device` needs `hardware.android_api` and Android
  flash recipes, and it would be a second copy to keep in step.
- Integrity: every file the release file names is pinned by sha256. The file
  itself is trusted the way the installer trusts a Thimsy package's
  `pack.json` today (it is fetched from the release page); once the
  installer's `manifest.rs` has a trusted key, the release also publishes a
  minisign signature and the engine requires it (open question 1).

## 5. Fork changes for the catalog (scripts and data)

### 5.1 The importer

- **Firmware lists in ROCKNIX's order.** Read every list `makeinstall_target`
  reads, in its order (section 3), with a hash guard on `makeinstall_target`
  and `post_patch` (as for the built-in block), so a change in how ROCKNIX
  picks files stops the import for a hand port.
- **Patterns expanded.** A new `--linux-firmware DIR` (a linux-firmware
  checkout at ROCKNIX's `PKG_VERSION`; its WHENCE replaces `--whence`) turns
  each `find` pattern into the files WHENCE installs (File, RawFile and Link
  entries, as `copy-firmware.sh` installs them), with the overlay applied on
  top. A pattern that matches nothing stops the import, as it stops ROCKNIX's
  build ("Firmware pattern does not exist"). Without `--linux-firmware`,
  patterns stay patterns, marked `unexpanded`, and `catalog.py check` refuses
  an installable device that has one.
- **The overlay, the patches, the other packages and `extra-firmware`** as
  sources (4.2). Patches are read for the files they add; a patch that
  changes an existing binary stops the import.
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

Today the info entry (entry 5, basic data, FAT12 `THIMSY-INFO`, 1 MiB) holds
only `README.TXT`. It becomes:

```
THIMSY-INFO (FAT16)
  README.TXT          as now, with one more paragraph (below)
  install.json        optional, written by the installer (open question 5)
  firmware.json       the pack's manifest
  firmware/           the firmware root: <path> of every entry
    LICENCES/         the licence texts the entries name
```

- **Size per family**, from `board/<family>/card.conf` (`CARD_INFO_MIB`):
  RK3566 32 MiB, QEMU 1 MiB (no firmware), later families as their firmware
  needs (Qualcomm about 128 MiB, a guess). It stays right behind `data`, the
  image still ends 1 MiB after it, and games still starts 2 MiB after that
  boundary: on RK3566 info is 2408 to 2440 MiB, the image ends at 2441 MiB,
  games starts at 2442 MiB. D60firstboot already computes the games start from
  the last entry, so only its comments and the docs change.
- **FAT16** when the partition is 16 MiB or more (2 KiB clusters at 32 MiB),
  FAT12 below. `card_image.py info` gains FAT16 and keeps every value
  deterministic.
- `firmware/` and `firmware.json` carry the hidden and system attributes, so a
  PC shows only the README before the first boot.
- **Android and PCs see one drive, as before.** Before the first boot, info is
  still the one entry vold mounts (OA-2); after it, D60 retypes it Linux
  reserved (OA-33) and its FAT stays as it is, so Linux still mounts it.
- README gains: "The firmware folder holds files that make Wi-Fi, Bluetooth
  and other parts of the device work. Do not change or delete it."

`firmware.json` (format 1):

```json
{
  "format": 1,
  "device": "anbernic-rg-arc-d",
  "release": "0.1.0-alpha1",
  "manifest_version": 1,
  "written_by": "thimsy-installer 0.1.0-test23",
  "packs": [],
  "files": [{"path": "rtw88/rtw8821c_fw.bin", "bytes": 140368, "sha256": "...", "source": "linux-firmware 20260309"}]
}
```

Why this place, against the alternatives:

| Option | Verdict |
|---|---|
| **The info FAT, grown** | **Chosen.** The installer can write FAT everywhere with a pure-Rust writer (`fatfs`); the entry already exists, is right behind data, and hides after the first boot; no new GPT entry, so games stays entry 6 and the entry budget keeps room (vold mounts entries up to 7 only, and the ARC-D's route may still need a `trust` entry, plan 8.6). |
| A new `firmware` entry (FAT, Linux reserved) | Clean, never seen by a PC, but games moves to entry 7, the last one vold accepts, and every rule that says "games is entry 6" (gpt_check, D60, tests, docs) changes. Kept as the fallback if the info FAT proves a problem on Android (open question 3). |
| The ext4 data partition | The installer cannot write ext4 on Windows or macOS without filesystem tools (plan 8.2: "Avoid"). |
| The root (EROFS) | Read-only and shared per family (D25); per-device firmware would mean a root per device and an EROFS writer in the installer. |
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
3. If `/run/thimsy/info/firmware` is a directory, write its path to
   `/sys/module/firmware_class/parameters/path`. The kernel then looks there
   first for every firmware file, then in `/lib/firmware` as before
   (`firmware_class.path`, which is writable at run time).
4. Log `firmware pack: <device> <release> <N> files` from `firmware.json`
   (shell builtins only; the boot budget allows no `sha256sum` here).

Rules this adds:

- thimsy-session's `Volumes` and the MTP responder never offer `info`
  (PARTNAME `info` on the boot disk), whatever its type.
- A card written by Etcher or `dd` from an image without firmware boots with
  no firmware pack: Wi-Fi and Bluetooth may not work, and Nano says so (C++,
  later). Complete images for Etcher users carry the pack (6.4).
- A firmware pack for another device (`firmware.json`'s `device` is not
  device.json's `id`) is not used: step 3 is skipped and a warning logged.

`deferred/D62fwcheck` (new, after D60): once per pack (keyed by
`firmware.json`'s release and `manifest_version`), `sha256sum` every file
against `firmware.json` and write the result to
`/storage/.config/thimsy/firmware-check` (`ok`, or the files that differ).
Nano shows it later (C++, later). It never changes the card.

Kernel options added to `kernel-critical.conf` for every family:
`CONFIG_VFAT_FS=y`, `CONFIG_FAT_FS=y`, `CONFIG_NLS_CODEPAGE_437=y`,
`CONFIG_NLS_UTF8=y`, `CONFIG_FW_LOADER=y`.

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
  (G8-2 changes): the root carries no loadable firmware, so the family's root
  stays the same for every device, and the pack is the one place a device's
  firmware comes from. `/lib/firmware` stays as the kernel's fallback path,
  empty unless a package puts something there.
- Complete images (`-complete.img.zst`, published only for certified devices,
  plan 8.2) are made by the same assembler as the installer's cards (D13).
  Until the Rust assembler exists, `tools/catalog.py fwpack` writes the pack
  into the image's `info.vfat` from the lock and the downloaded files, byte
  for byte as the installer would (same order, same times, same attributes),
  and a test compares the two once the engine has its writer.

### 6.5 Changes to the card layout checks

- `gpt_check.py`: info's size comes from the layout (`--info-mib`, from
  `card.conf`), between 1 and 256 MiB; the tail and games-gap rules are
  unchanged and count from info's end.
- `card_image.py info`: `--size` from the cfg as now; FAT16 at 16 MiB and
  more; an empty `firmware/` directory and no `firmware.json` in the image
  the installer writes.
- `board/rk3566/genimage.cfg`: `info` size 32M, image size 2441M; comments
  updated.
- IMPLEMENTATION E.6, `linux/docs/init.md` (S00base, D60's offsets, D62),
  `board/common/card-info/README.txt`.

## 7. Board check (OA-58)

The card's kernel and DTB are for one device, so the card is an exact match by
construction; the check makes a mismatch clear instead of a black screen.
Earliest and cheapest: `boot.cmd` compares the DTB U-Boot's board detection
picked (`anbernic-rgxx3-rk3566` sets `fdtfile` by ADC) with the FIT's DTB
name and, on a mismatch, prints "This card is for <model>" on U-Boot's console
and powers off. Inside Linux, `S01props` compares `/proc/device-tree/model`
with device.json's `model` and writes `/run/thimsy/wrong-board`; Nano shows
the message and powers off (C++, later). The installer's finish screen says
the card only starts on the chosen model either way.

## 8. Tests (written with the work, run later)

All standard library `unittest`, under `linux/tests/`, with fixtures in
`linux/tests/fixtures/`. The `rocknix-mini` fixture gains what the new reads
need: `packages/linux-firmware/kernel-firmware/` with `package.mk`,
`firmwares/any.dat`, `firmwares/aarch64.dat`, an `extra-firmware/rtl_bt/`
overlay file, one adding patch; one other firmware package; an
`extra-firmware` fixture repository; and `linux-firmware/` with WHENCE, a few
files and one `Link:`.

`tests/thimsy_import/test_firmware.py` (replaces the D24 tests):

- `test_rk3566_reads_package_and_project_lists`: without a device `.dat`,
  RK3566 gets `any.dat`, `aarch64.dat` and the project lists, in that order.
- `test_device_dat_replaces_package_lists`: a family with
  `config/kernel-firmware.dat` does not get `any.dat`.
- `test_patterns_expand_against_whence`: `rtl_bt/*` becomes the WHENCE files;
  a `Link:` becomes an entry with `link_to`.
- `test_pattern_without_match_stops`: exit 2, naming the pattern.
- `test_overlay_replaces_upstream`: the overlay's `rtl_bt` file has source
  `rocknix` and `replaces`.
- `test_patch_added_files_are_thimsy_release`; `test_binary_patch_stops`.
- `test_extra_firmware_by_family`: RK3566 gets `aw88166_acf.bin` from
  `rocknix-extra-firmware` at the package's commit.
- `test_licences_recorded_never_excluded`: no entry has `decision` or
  `fetch_candidate`; the proprietary one has its licence note; the
  built-in fragment lists the `.panel` file.
- `test_scope_device_and_accessory`.
- `test_install_block_guard`: a changed `makeinstall_target` stops the import
  with exit 3.
- `test_unknown_post_processing_stops`.

`tests/thimsy_import/test_golden.py`: regenerated goldens for
`firmware.json` format 2.

`tests/test_catalog_tool.py` (new):

- `test_build_merges_generated_and_overrides`; `test_build_is_deterministic`.
- `test_every_config_xml_dtb_has_an_entry` (from `catalog-index.json`);
  `test_image_suffix_for_shared_dtbs`.
- `test_status_rules`: imported needs a device.json; deferred needs a reason.
- `test_check_refuses_case_clash`, `..._bad_fat_name`, `..._absolute_or_dotdot`,
  `..._too_large_for_info`, `..._unexpanded_pattern`.
- `test_lock_with_fake_fetcher`: a fetcher stub returns bytes per URL; the
  lock records sizes and hashes, drops a failing URL, fails an entry with none,
  fails when two URLs disagree; `manifest_version` goes up on a second lock.
- `test_fixes_tar_is_deterministic`.
- `test_cards_json_matches_schema`.

`tests/test_card_image.py`: `test_fat16_info_at_32_mib`,
`test_fat12_below_16_mib`, `test_info_has_empty_firmware_dir_hidden`,
`test_fwpack_same_bytes_twice`, `test_fwpack_refuses_overflow`.

`tests/test_layout.py` and `tests/test_gpt_check.py`:
`test_info_size_from_card_conf`, `test_image_ends_a_mib_after_a_32_mib_info`,
`test_refuses_info_over_256_mib`.

`tests/test_rcs.py` (`TestS00Base`, with the fake root):
`test_info_mounted_read_only_and_firmware_path_set`,
`test_no_info_partition_warns_and_boots`,
`test_info_on_another_card_is_ignored`,
`test_pack_for_another_device_is_not_used`,
`test_firmware_path_set_before_s03modules`; and `check_rcs.py` keeps
`sha256sum` off the synchronous path. `TestD62`: `test_check_once_per_pack`,
`test_mismatch_listed`.

## 9. Open questions, with recommendations

1. **Signing the release file.** Recommend: the release publishes
   `thimsy-linux-<release>-cards.json.minisig` from the start, and the engine
   requires it once `manifest.rs` has a trusted key; until then it is trusted
   like a `pack.json`.
2. **Accessory firmware by default.** Recommend off (the `usb-wifi` pack): it
   is most of the bytes (`brcm/*` alone is large) and few users plug in a USB
   Wi-Fi adapter. Turn it on per device where testing shows a need.
3. **Info FAT or a separate entry.** Recommend the info FAT (6.1). Check on the
   ARC-D in Phase 0 that Android's vold mounts a 32 MiB FAT16 basic-data entry
   without a set-up prompt, as it does the 1 MiB FAT12; if not, move to a
   separate Linux-reserved entry.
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
