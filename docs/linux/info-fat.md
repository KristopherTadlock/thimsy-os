# The info FAT: one spec, two writers

Date: 2026-11-30. Written with the layout change that moves RK3566's info
partition to 64 MiB (DEVICE-CATALOG.md 6.1, 6.1.1, 6.5). The Python writer
and its tests were run; the installer's writer was read, not built.

A Thimsy Linux card's info partition (GPT entry 5, `THIMSY-INFO`) holds the
card's `README.TXT`, the device's firmware and `firmware.json`
(DEVICE-CATALOG.md 6.1). Two programs write it:

- the fork's `linux/tools/card_image.py` (`make_fat`, `make_info_fat`,
  `firmware_json`; the `info` command makes the volume each image carries,
  with no firmware), and
- the installer's engine, `installer/engine/crates/thimsy-engine/src/fatpack.rs`
  (`make`, `plan`), which writes the volume with the device's firmware
  straight to the card.

The volume is never edited: each writer makes it whole, in memory, from the
inputs below, and the same inputs give the same bytes in both. This file is
the spec both follow. Where it and a writer differ, the writer is wrong. The
golden fixture (section 10) holds both to it.

## 1. Inputs

| Input | What it is | Where it comes from |
|---|---|---|
| size | the partition's size in bytes | the layout: `genimage.cfg`'s info size; the cards file's info entry |
| hidden sectors | the partition's first LBA (512-byte sectors) | the layout: info's offset / 512 |
| label | `THIMSY-INFO` | `card_image.INFO_LABEL`; the cards file's `layout.info.label` |
| serial | the volume serial, 32 bits | `card_image.volume_serial(release, device)`: the first 4 bytes, little-endian, of the pinned GUID of `fat:info` (OA-9), or 1 if they are 0; the cards file's `card.info_serial` |
| epoch | the release's `SOURCE_DATE_EPOCH` | the build; the cards file's `source_date_epoch` |
| files | each file's path (`/`-separated), bytes and extra attributes | section 7 |
| folders | each folder to make even when empty, with extra attributes | section 7 |

## 2. Geometry

- 512-byte sectors, 1 reserved sector (the boot sector), 2 FATs, 512 root
  directory entries (32 sectors), media byte `0xF8`.
- **FAT16 when the partition is 16 MiB or larger, FAT12 below.**
- The cluster is the smallest power of two from 1 to 128 sectors that gives a
  FAT12 of **16 to 4,068** clusters, or a FAT16 of **4,101 to 32,768**
  clusters. Both ranges stay well away from the 4,085 boundary between FAT12
  and FAT16, so every reader agrees on the type.
- For a cluster size, the FAT is the fewest sectors that hold an entry for
  every cluster plus the two reserved entries (2 bytes an entry on FAT16,
  1.5 on FAT12): start at 1 sector; the clusters are `(total - 1 - 2 * fat -
  32) / cluster` (rounded down); if the FAT is too small for them, add a
  sector and count again.
- A size that is not a whole number of sectors, has fewer than 64 sectors or
  more than 2^32 - 1, or has no cluster size in range, is refused.

| Size | Type | Cluster | FAT sectors | Clusters | Used by |
|---|---|---|---|---|---|
| 1 MiB | FAT12 | 512 B | 6 | 2,003 | QEMU (no firmware) |
| 32 MiB | FAT16 | 1 KiB | 128 | 32,623 | the smallest 32 MiB step |
| 64 MiB | FAT16 | 2 KiB | 128 | 32,695 | RK3566 and nine other families (OA-63) |
| 96 MiB | FAT16 | 4 KiB | 96 | 24,547 | SM8250, SM8550, SM8650, SM8750 (OA-63) |
| 128 MiB | FAT16 | 4 KiB | 128 | 32,731 | |
| 192 MiB | FAT16 | 8 KiB | 96 | 24,561 | |
| 256 MiB | FAT16 | 8 KiB | 128 | 32,749 | the largest size the catalog allows |

Microsoft's FAT16 table would take a cluster half this size at 96 MiB and
above (about 49,000 to 65,500 clusters, also valid FAT16). The rule here is
the engine's, so both writers make the same bytes; `tools/catalog.py`'s fit
count uses it too (`catalog.fat_geometry` calls `card_image.fat_geometry`).

## 3. The boot sector (sector 0)

Little-endian. Every byte not listed is 0.

| Offset | Size | Value |
|---|---|---|
| 0 | 3 | `EB 3C 90` |
| 3 | 8 | `MSWIN4.1` |
| 11 | 2 | 512 (bytes per sector) |
| 13 | 1 | sectors per cluster (section 2) |
| 14 | 2 | 1 (reserved sectors) |
| 16 | 1 | 2 (FATs) |
| 17 | 2 | 512 (root entries) |
| 19 | 2 | total sectors if under 65,536, else 0 |
| 21 | 1 | `F8` |
| 22 | 2 | sectors per FAT |
| 24 | 2 | 32 (sectors per track) |
| 26 | 2 | 64 (heads) |
| 28 | 4 | hidden sectors (the partition's first LBA) |
| 32 | 4 | total sectors if 65,536 or more, else 0 |
| 36 | 1 | `80` (drive number) |
| 37 | 1 | 0 |
| 38 | 1 | `29` (extended boot signature) |
| 39 | 4 | the volume serial |
| 43 | 11 | the label, padded with spaces |
| 54 | 8 | `FAT16   ` or `FAT12   ` |
| 62 | 3 | `F4 EB FD` (not bootable: `hlt; jmp $-1`) |
| 510 | 2 | `55 AA` |

The label is 1 to 11 characters, each an 8.3 character (section 5) or a
space.

## 4. The FATs

Both FATs are the same bytes, the first at sector 1, the second right after
it. Entry 0 is `0xFF00 | 0xF8` on FAT16 (`0xF00 | 0xF8` on FAT12), entry 1
is the end mark (`0xFFFF`, or `0xFFF`). Each file and folder that has
clusters has one chain: each entry points to the next cluster, the last holds
the end mark. Every other entry is 0, and so are the bytes after the last
entry. FAT12 packs two entries in three bytes: an even entry's low 8 bits,
then its high 4 bits in the low half of the next byte, whose high half and
the byte after it hold the odd entry.

## 5. Names

**A path** is split at `/`. Each part must be non-empty, not `.` or `..`, at
most 255 UTF-16 units, with no character below `0x20` and none of
`" * : < > ? \ |`, and must not end in a space or a dot. Anything else is
refused.

**Clashes.** FAT compares names without case. Two names in one folder that
are equal after upper-casing (Unicode's full upper case) are refused, and so
is a file where a folder is (or the other way round). `tools/catalog.py
check` refuses such names in the catalog first (DEVICE-CATALOG.md 6.2).

**8.3 characters** are `A` to `Z`, `0` to `9` and ``! # $ % & ' ( ) - @ ^ _ ` { } ~``.

**An exact short name.** A name is written as its own short name, with no
long-name entries, when: it does not start with a dot; it has at most one
dot, and if it has one, at least one character after it; the part before
the dot is 1 to 8 bytes and the part after it 0 to 3; and every character is
an 8.3 character (so it is upper case). The short name is the base padded
with spaces to 8, then the extension padded to 3. `README.TXT`, `WHENCE` and
`RTL882~1.BIN` are exact; `readme.txt`, `firmware` and `regulatory.db` are
not.

**A generated short name.** Every other name gets long-name entries and a
short name `BASE~N.EXT`:

1. Split the name at its last dot, unless that dot is the first character
   (then there is no extension).
2. Make each half's 8.3 characters: drop spaces and dots, upper-case `a` to
   `z`, and write `_` for every other character that is not an 8.3
   character (one `_` per Unicode character, so `ü` is one `_`).
3. The base is that of the first half, or `_` if it is empty; the extension
   is the first 3 of the second half's.
4. For N = 1, 2, ...: the short name is the base cut to `8 - len("~N")`
   characters, then `~N`, padded to 8, then the extension padded to 3. The
   first that no other entry of the folder has is taken.

In each folder, the exact names are taken first (all of them), then the
generated ones are given out in the folder's sorted order (section 6). So
`firmware/` is `FIRMWA~1`, `firmware.json` is `FIRMWA~1.JSO` (another 11
bytes), and in a folder that holds `RTL882~1.BIN` too, `rtl8821cs_config.bin`
and `rtl8821cs_fw.bin` are `RTL882~2.BIN` and `RTL882~3.BIN`.

**Long-name entries.** The name as UTF-16 units, cut into pieces of 13. If
the last piece is short, a `0x0000` unit ends it and `0xFFFF` fills the
rest; a name that is a whole number of pieces has no `0x0000`. The entries
are written last piece first, right before the short entry. Each has: byte
0, the piece's number from 1, with `0x40` added on the last piece; bytes 1 to
10, units 1 to 5; byte 11, `0x0F`; byte 12, 0; byte 13, the short name's
checksum; bytes 14 to 25, units 6 to 11; bytes 26 and 27, 0; bytes 28 to 31,
units 12 and 13. The checksum is, over the short name's 11 bytes,
`sum = ((sum & 1) << 7) + (sum >> 1) + byte`, modulo 256, from 0.

## 6. Folders, order and clusters

**Order.** Each folder's entries are sorted by the UTF-8 bytes of their
names (so upper case before lower case, and `é` after `z`).

**The top folder** is the fixed root area (32 sectors after the second FAT):
first the label's entry (the label, attribute `0x08`, cluster 0, size 0,
the time stamp), then each name's long-name entries and short entry. A top
folder that needs more than 512 entries is refused ("full").

**Other folders** start with `.` (attribute `0x10`, the folder's own first
cluster) and `..` (attribute `0x10`, the parent's first cluster, or 0 when
the parent is the top folder), then each name's entries. A folder takes
`ceil(entries * 32 / cluster)` clusters, at least one.

**Clusters** are given out from cluster 2 in a pre-order walk: the top
folder's names in sorted order, and each folder's own clusters before what it
holds. Each file and folder gets one contiguous run. An empty file has no
cluster (cluster 0). More clusters than the volume has is refused ("full").
The installer counts the same way before it writes (`fatpack::plan`,
`card_image.fat_plan`).

**A directory entry** (32 bytes): the 11-byte short name; the attributes;
byte 12 (case bits) and byte 13 (creation tenths) 0; the creation time and
date; the access date; the high cluster word, 0; the write time and date;
the first cluster (16 bits); the size in bytes (0 for a folder).

**Everything else is 0**: the boot sector's unused bytes, the rest of each
FAT, the root area after the last entry, each folder's clusters after its
last entry, each file's last cluster after its last byte, and every cluster
no file or folder uses.

## 7. Time stamps, attributes and the info volume's files

**Time stamps.** Every creation, access and write stamp of every entry
(the label's included) is the epoch, in UTC, clamped to FAT's range
(1980-01-01 00:00:00 to 2107-12-31 23:59:58): date = `(year - 1980) << 9 |
month << 5 | day`, time = `hour << 11 | minute << 5 | second / 2`.

**Attributes.** A file has the archive attribute (`0x20`), a folder the
directory attribute (`0x10`), plus what the caller adds.

**The info volume** has exactly these:

| Path | Attributes | When |
|---|---|---|
| `README.TXT` | `0x20` | always (section 9) |
| `firmware/` | `0x16` (directory, hidden, system) | always, empty without firmware |
| `firmware/<path>` | `0x20` | each firmware file of the card, at its catalog path |
| `firmware.json` | `0x26` (archive, hidden, system) | with firmware only (section 8) |

The image genimage writes (`post-image.d/28-info.sh`, `card_image.py info`)
has `README.TXT` and the empty `firmware/` only. The installer writes the
device's firmware files and `firmware.json` too, or, when the user turns
firmware off, the same volume as the image (`AssembleOptions::firmware`).
`S00base` uses the pack only when `firmware.json` is there (linux/docs/init.md).

**The firmware files** are the device's list with the packs the user chose,
each file once, by path (`load: file` only; `builtin` files are in the
kernel). The licence texts are entries under `LICENCES/` like any other.

**`link_to` entries are copies.** FAT has no links. An entry with `link_to`
is written at its own path with its target's bytes; its `bytes` and
`sha256` in the cards file and in `firmware.json` are the target's.

## 8. `firmware.json`, format 1

One line, UTF-8, keys sorted by their bytes, no spaces between tokens (JSON
with `,` and `:` as separators), no newline at the end, non-ASCII characters
written as they are (not `\u` escapes), control characters as `\b \f \n \r
\t` or `\u00xx` in lower-case hex:

```json
{"device":"anbernic-rg-arc-d","files":[{"bytes":139472,"path":"rtw88/rtw8821c_fw.bin","sha256":"...","source":"linux-firmware 20261124"}],"format":1,"manifest_version":1,"packs":["usb-adapters"],"release":"0.1.0-alpha1","written_by":"thimsy-installer 0.1.0"}
```

- `format`: 1. `device`: the device id. `release`: the Thimsy release.
  `manifest_version`: the lock's (it goes up on a re-lock). `written_by`:
  `thimsy-installer <version>` (or the writer's own name). `packs`: the ids
  of the packs on the card, as strings, in the order the writer chose them.
- `files`: one object per firmware file on the card, sorted by path (UTF-8
  bytes), each path once: `bytes`, `path`, `sha256` (lower-case hex) and
  `source`, the source's display text (`linux-firmware 20261124`,
  `ROCKNIX 20261101`, `Thimsy`, or another kind with its tag or the first 12
  characters of its commit).
- The init scripts read it with shell builtins that take the first match of
  a key (`thimsy_json_str`, `thimsy_json_num` in `lib.sh`), so: `device`,
  `format`, `release`, `manifest_version` and `written_by` are only at the top
  level; `path`, `sha256`, `bytes` and `source` only in the `files` entries,
  each with `path` before `sha256` (sorted keys give that); no other nested
  object. A later format that needs one is a new format number.

`card_image.firmware_json` writes it; the engine's `Cards::firmware_json`
writes it with `serde_json` (sorted maps, compact).

## 9. `README.TXT`

The template is `linux/board/common/card-info/README.txt` (the cards file
carries the same text as `layout.info.readme`): plain ASCII, lines of at
most 76 characters. `@MODEL@` becomes the device's model (else its name or
id), `@VERSION@` the release and `@DEVICE@` the device id; a placeholder left
over is refused. Every line end becomes CRLF, so Notepad shows it right. It
includes DEVICE-CATALOG.md 6.1's paragraph: "The firmware folder holds files
that make Wi-Fi, Bluetooth and other parts of the device work. Do not change
or delete it."

## 10. The golden fixture

`linux/tests/fixtures/fwpack/` is the contract both writers reproduce byte
for byte:

- `spec.json`: the inputs (label, release, device, model, serial, epoch,
  `manifest_version`, `written_by`, packs, the README template's name and the
  firmware list: path, `file` under `files/` or `link_to`, source, bytes and
  sha256) and five cases, each with its size, hidden sectors, whether it has
  firmware, the whole image's sha256, and `sectors`, the sectors its dump
  holds (the boot sector, each FAT's first, the top folder's first, and the
  first of `firmware/`, `firmware.json` and `firmware/rtl_bt/`):

  | Case | Size | Firmware | Covers |
  |---|---|---|---|
  | `qemu-1m-readme` | 1 MiB | no | QEMU's image: FAT12 |
  | `fat12-1m-firmware` | 1 MiB | yes | FAT12 chains, folders of two clusters |
  | `rk3566-64m-readme` | 64 MiB | no | RK3566's image: FAT16, 2 KiB clusters |
  | `rk3566-64m-firmware` | 64 MiB | yes | an RK3566 card from the installer |
  | `fat16-96m-firmware` | 96 MiB | yes | 4 KiB clusters, other hidden sectors |

- `readme-template.txt`: the fixture's own README template (so a change to the
  board's README does not change the fixture).
- `files/`: the firmware files' bytes. A file's name on disk is not always its
  card path (`file` says where it is): the card paths `LICENCES/Notice ü.txt`
  and `rtl_bt/RTL882~1.BIN` are stored under ASCII names that no file system
  confuses with another (an 8.3 alias, Unicode normalisation).
- `expected/firmware.json`: the exact bytes of `firmware.json`, also the input
  for the cases with firmware; `spec.json`'s `firmware_json_sha256` is its hash.
- `expected/<case>.sectors`: each listed sector as `sector <lba>` and 32
  lines of 16 bytes in hex.

The firmware list exercises the rules: an exact short name with data
(`LICENCES/WHENCE`) and an empty one in a folder of generated names
(`rtl_bt/RTL882~1.BIN`), a name of exactly 13 UTF-16 units
(`regulatory.db`), a name of four pieces with spaces and a comma, a name with
`ü`, a folder two deep, a file of exactly one 2 KiB cluster, a folder of six
names that all become `RTW885~N`, and a `link_to` entry
(`rtl8821cs_fw.bin` to `rtl_bt/rtl8821cs_fw.bin`).

**The fork's test** is `linux/tests/test_card_image.py` (`FwpackFixtureTest`):
it checks the inputs' hashes, `firmware.json`'s bytes, each case's sha256 and
sector dumps, and reads each image back with its own FAT reader. It also holds
the fixture to the installer's copy: by `spec.json`'s sha256
(`INSTALLER_SPEC`), and file by file once `fatpack.rs` is in the same tree.
`FatSpecTest` checks the rules one at a time.

**The installer's test must reproduce the same fixture.** The installer lane
copies the folder into the engine's test data (unchanged, with the same
sha256s) and adds a `fatpack` test that, for each case, builds the files from
`spec.json` (each `file`'s bytes, each `link_to` as its target's, and
`expected/firmware.json` for `firmware.json`), calls `fatpack::make` with the
case's size, hidden sectors, the spec's label, serial and epoch and the
`firmware` folder (hidden and system), and compares the sha256 and the
sector dumps. It also checks that `Cards::firmware_json` gives
`expected/firmware.json`'s bytes from the spec's list when `written_by` is
the spec's (or with only that field replaced). That test is on the branch
`step/linux-cfw` (`the_forks_golden_fixture_comes_out_byte_for_byte`), with the
same fixture; it passed on GitHub's Windows and macOS runners on 2026-11-30.

**Changing the spec** changes the fixture: edit `spec.json`'s inputs or
`files/`, run `py -3.12 -I tests/test_card_image.py --write-fwpack` (from
`linux/`), review the new hashes and dumps, bring the installer's copy to the
same files, and set `INSTALLER_SPEC` to the new `spec.json`'s sha256. A failing
fixture test is never fixed by writing the fixture again.

## 11. What this spec does not cover

- Reading or changing a volume someone else wrote: the installer always
  writes the whole volume, and Linux mounts it read-only.
- FAT32, exFAT, sectors other than 512 bytes, more than one reserved sector
  or a backup boot sector: never written.
- Files of 4 GiB or more: refused.
