# System Update on Linux

System Update installs a new Thimsy Linux release from an update file on storage media, the Linux
form of Android's System Update (FEATURE-GAPS Y-3; DECISIONS.md CU-UPDATER). It is the A/B update of
`linux_handheld_plan.md` 5.2, written anew: the new system goes into the spare halves the card
already has, is read back, and is tried for three boots before it becomes the card's system. If it
never shows Nano's menu, the card boots the system it had. Written, uncompiled (OA-36).

The online check stays off, as on Android (OA-16; Nano's `kOnlineOtaEnabled` is false on both
builds). A Thimsy update channel for both builds is `multi_device_plan.md` question 18.

## The parts

| Part | Where | Does |
|---|---|---|
| Nano's System Update | `nano/NanoMenuOta.cpp` (shared) and the Updater seam `nano/platform/seams/Updater.h` | Browse, confirm, the Preparing screen, the restart. Linux's half is `nano/platform/linux/Updater.cpp`. |
| Control key | `nano/platform/linux/controlkeys.d/ota.inc` | `sys.gammaos.ota.prestage=1`, Android's flasher trigger, becomes thimsy-session's `update` request. |
| The session's Update module | `linux/src/thimsy-session/src/modules/Update.{h,cpp}` | Runs `thimsy-update apply`, dozes instead of sleeping while it writes, runs `settle` once Nano's menu shows, and on a trial boot `commit` 10 s after the late services (`linux/docs/session.md`, "Update"). |
| `thimsy-update` (MIT) | `rust/crates/thimsy-update` (in C++ until 2026-12-29, DECISIONS RUST-21), `/usr/libexec/thimsy/thimsy-update` | Checks the file, writes and reads back the halves, the GPT entries and the record. |
| The boot script | `linux/board/rk3566/uboot/boot.cmd` | Counts the trial's boots and falls back after three. |
| The update file | `linux/src/thimsy-update/tools/mkupdate.py`, run by `linux/board/rk3566/post-image.d/50-update-file.sh` | `thimsy-linux-<version>-<device>.update.tar`, one per device, beside the card images. |
| Buildroot | `linux/package/thimsy-rust` | Installs the program and the `ota-update` feature marker (`Cap::OtaUpdate`, which shows the System Update row). |

## The card's halves

The card's `uboot`, `boot` and `root` entries each sit in a pair of equal halves, tiled from 8 MiB
(IMPLEMENTATION.md E.6; `gpt_check.py`'s tiling rule): on RK3566 `uboot` 8 + 8 MiB, `boot` 40 + 40
MiB, `root` 1 + 1 GiB. Entries 1 to 3 name the half in use; the other half is spare. An update uses
three more GPT entries while it waits for its trial:

| Entry | Name | Type | Holds |
|---|---|---|---|
| 7 | `uboot_next` | Linux reserved | the new U-Boot, only when it differs from the running one |
| 8 | `boot_next` | Linux reserved | the new `boot.img` |
| 9 | `root_next` | Linux root (arm64) | the new root |

`games` stays entry 6, and none of these types is one Android's vold mounts.

## The steps

1. **Browse.** Nano lists `*.update.tar` in `/storage/emulated/0`, its `Download`, and at the top of
   each drive under `/storage` (the games drive, a USB drive).
2. **Confirm.** Nano reads only the archive's first member, `manifest`, checks that it is format 1
   for this device (`ro.thimsy.device.id`) and family (`ro.thimsy.family`), and writes
   `/run/thimsy/update/manifest.json` (the version and the three images with their sizes, which
   the confirm shows) and `/run/thimsy/update/source` (the file's path, then a line with its size and
   time). Nothing is copied: an update file is hundreds of MiB and the data partition 256 MiB, and
   `thimsy-update` checks every image as it writes it, so what boots is what the file's manifest
   promised. (Android copies its zip into a private folder first, since its flasher reads the
   package later.) A file for another device, or of a format or signature scheme this system does not
   know, is refused here with the reason's sentence (`device`, `signature`), before any confirm.
3. **Install.** A file whose size or time is no longer the one in `source` is another file than the
   one confirmed: Nano shows `changed` and asks the session for nothing. Otherwise Nano writes
   `sys.gammaos.ota.package` (the file; empty when the path is longer than a key's 91 bytes),
   `sys.thimsy.update.state=queued`, then `sys.gammaos.ota.prestage=1`. The
   control key turns that into the session request `update`. The Update module refuses a second
   request while an apply runs (the running apply keeps the state). It answers a path that is not
   an update file under `/storage`, or a missing file, with `failed:nofile`, and a request while the
   last update is still being settled with `failed:busy`. Nano asks for nothing either when the state
   says that another file is being written (it ended meanwhile and was started again, and a second file
   was chosen): it shows `busy`, and the running update keeps its keys. Otherwise it runs
   `thimsy-update apply <file>`. It:
   - checks the manifest again (device, family, `signature`), refuses a trial boot that is not yet
     the card's, an eMMC boot, a card that is not in the A/B layout, and an image larger than its
     entry, and refuses while another `thimsy-update` holds the card (one whose session ended goes
     on writing; `commit` and `settle` then do nothing);
   - never writes a half the running root is in (`/sys/class/block/<ROOT_PART>/start`);
   - opens the file, then drops an earlier trial that never booted (record first, then entries 7
     to 9, in the GPT as read again at that moment, see below);
   - streams each image from the archive into its spare half while hashing it (SHA-256 against the
     manifest), flushes, drops the cached copy and reads every half back, comparing the hash again;
   - reads the GPT again, since `D60firstboot` may have finished the games entry in those minutes,
     and an older table written back would have that entry formatted at a later boot;
   - names the new halves in entries 7 to 9 (fresh random GUIDs, the active entries' types), writes
     both GPT copies (primary array, primary header, backup array, backup header, flushed between
     copies), then writes the record: a trial with three boots.
   Entries 1 to 3 do not change, so the card still boots the system it has. Progress is
   `sys.thimsy.update.state` (`checking`, `writing`, `verifying`, `ready`) and
   `sys.thimsy.update.progress` (0 to 100 over writing and reading back).
4. **Restart.** At `ready`, Nano says "Restarting to finish the update" and reboots through its own
   Restart path (a running game saves first).
5. **Trial boot.** `boot.cmd` finds the trial in the record. With boots left it takes one, writes the
   record back before it boots (a record it cannot write is not tried), and boots `boot_next` with
   `root=PARTUUID=` of entry 9, `thimsy.slot=next` and `panic=5`. With none left it marks the record failed and
   boots entries 2 and 3 as always. A boot a charger started (the charge screen, CU-CHARGE-SCREEN-7)
   boots `boot_next` without taking a try, so charge screens never use up the three; the menu
   after Power is held commits as usual.
   A kernel that does not find the root within 15 s (`rootwait=15`, `tools/fit.py`) panics and
   restarts, so it uses up its tries like any other failed one.
6. **Commit.** Three things must have happened on a trial boot: Nano's menu is on the panel
   (`sys.thimsy.nano.menu_shown`; its splash alone is not enough, and no time limit stands in for it);
   the services and late drivers that start after the menu have finished (`deferred-done` and, when
   there is a `late-modules`, `late-modules-done` in `/run/thimsy/boot`); and the system has run for 10 more
   seconds, also with a game on the screen. A driver that brings the system down after the menu thus
   costs a try and does not become the card's system. A power-off or reboot from the menu or the
   power key once the services have finished counts as well: the shutdown waits for the commit, at most
   10 s. One before that, a pulled battery and the 12 s hold's forced power-off cost a try, so
   a user who switches off within the first seconds three times in a row stays on the old system.
   Then the session runs `thimsy-update commit`: the
   running root must be `root_next`; a new U-Boot is first copied over the running one and read
   back (check U1 below); then entries 2 and 3 take the new halves' ranges (their own GUIDs stay,
   so `root=PARTUUID=` of entry 3 now finds the new root), entries 7 to 9 go, the record is
   cleared, and `sys.thimsy.update.result=installed:<version>`. The copy comes before the table, so
   a copy that fails leaves the trial and `uboot_next` in place and the next trial boot tries it
   again; a power cut after the copy gives another trial boot, which finds nothing left to copy.
   The copy reads the whole source first, writes only what differs, and writes again, three times at
   most, what does not read back right. The table is read again before it is changed, as in `apply`.
7. **Settle.** Once the menu shows on any other boot the session runs `thimsy-update settle`: a
   failed trial, or one that was never booted, is cleared (entries 7 to 9 and the record) and
   `sys.thimsy.update.result=rolled-back:<version>`. A trial written in this same boot (the record
   carries the kernel's `boot_id`) is left for the reboot. Here too the table is read again before
   it is changed.
8. **The notice.** Nano looks at `sys.thimsy.update.result` every 3 s for its first 5 minutes and,
   once the home has no dialog up, shows System Update's result dialog: "Thimsy <version> is
   installed." or "The update to Thimsy <version> could not start. The system was not changed."
   It writes the value to `/run/thimsy/update/noticed`, so a return from a game does not show it
   again; `/run` is empty at the next boot (W40-D15d, DECISIONS.md CU-W40-D15-4).

A power cut at any point leaves a card that boots, except during the copy of a changed U-Boot at
commit (U1, CU-UPDATER-3): before the record is written nothing points at the new halves; after it, U-Boot either tries them or falls back; commit changes the GPT in one
write of each copy, and a firmware that finds the primary damaged reads the backup, which is the
whole old or the whole new table.

## The update file

A POSIX ustar archive (`tools/mkupdate.py`; `thimsy-update`'s `update_file.rs` and Nano's
`platform/linux/Updater.cpp` read it): `manifest` first, then `uboot.itb` (optional, left out by default: "The boot loader" below), `boot.img` and
`root.erofs`, stored as they are. The times are `SOURCE_DATE_EPOCH`, so a rebuild gives the same
bytes. The manifest's lines:

| Key | Value |
|---|---|
| `format` | `1` |
| `device`, `family` | the device id and family it installs on |
| `version` | the version it installs (`card_release`, as the GPT GUIDs' release) |
| `release`, `commit` | optional: `ro.thimsy.release` ("test 49") and `ro.thimsy.commit` of the root in the file, so what System Information shows once it is installed |
| `signature` | `none`. The slot the security audit fills (TODO.md, "signed updates"); any other value is refused until `thimsy-update` knows that scheme. Until then the hashes prove that the file is whole, not who made it: only the user can start an update (ROOT-ORDERS-1), but a game may have changed the file on the games drive before the user picks it. |
| `image.<name>.file`, `.size`, `.sha256` | for `uboot` (optional), `boot` and `root` |

Unknown keys are ignored, so a later format can add some. `50-update-file.sh` checks each image
against its entry's size in `genimage.cfg` and reads the file back with `mkupdate.py --read`.

## The boot loader

An update file carries no U-Boot: `CARD_UPDATE_LOADER=0` in `linux/board/rk3566/card.conf`, also the
default for a family that says nothing. An updated card keeps the U-Boot it was written with, and a
changed U-Boot reaches a device only on a newly written card.

The three trial boots protect the kernel and the root, not the loader. They all run on the old
U-Boot; the new one is copied over it at the commit, before it has started once (U1 below). If it
does not start, the screen stays dark before `boot.cmd` runs, nothing falls back, and the card has to
be written again on a PC, with the user's data on it.

To put a new U-Boot into updates again:

1. Write cards of the new image and start them: at least four different cards, on each 10 cold
   starts, 5 restarts and 3 starts by the charger.
2. An update does not replace the first part of the loader (the SPL, before sector 16384). So also
   put the new `u-boot.itb` behind the SPL of the oldest card still in use, and repeat the starts.
3. Set `CARD_UPDATE_LOADER=1` and build. The update file then has `uboot.itb`, and `commit` writes it
   when it differs from the running one.
4. Set it back to 0 with the next change to `linux/board/rk3566/uboot/` or
   `linux/gpl/board/rk3566/uboot/`.

A kernel or root that needs something of a new U-Boot must not go into an update before that.

## The record

One sector at LBA 16383 (0x3fff: the last sector before the slotted regions, inside the idbloader's
reserved area), little-endian u32 words so `boot.cmd` can read them with `setexpr.l` and write them
with `mw.l`:

| Offset | Field |
|---|---|
| +0, +4 | magic `THIM`, `UPDT` |
| +8 | state: 0 none, 1 trial, 2 failed |
| +12 | boots left |
| +16 | format 1 |
| +20 | flags: bit 0 a new U-Boot, bit 1 boot, bit 2 root |
| +24 | check: state ^ boots left ^ `a5a5a5a5` |
| +32 | the version (64 bytes, for messages) |
| +96 | the kernel's `boot_id` when the trial was written (40 bytes) |

No CRC: U-Boot changes two fields in place and could not store one; the check word guards them and
the magic the rest. A record left by an earlier install that a re-written image did not overwrite
(bmap skips empty ranges) names no `boot_next`, so U-Boot ignores it and settle clears it.

## Reasons

`thimsy-update` writes `sys.thimsy.update.state=failed:<reason>`; Nano's Linux Updater shows a
sentence for each (`reasonText`), after "The update could not be installed. The system was not
changed."

| Reason | When |
|---|---|
| `nofile`, `format` | the file cannot be opened, or is not a format 1 update file; the Update module also refuses with `nofile` a path that is not an update file under `/storage`, or a missing file |
| `damaged` | the archive is cut short, or an image does not match its SHA-256 |
| `device`, `family` | it is for another device |
| `signature` | it carries a signature scheme this updater does not know |
| `nodisk`, `emmc` | no boot disk in `/run/thimsy/bootdisk`, or the system runs from eMMC |
| `layout` | the card is not in the A/B layout, or entries 7 to 9 are in other use |
| `busy` | a trial boot not yet committed, the running root in a spare half, or another `thimsy-update` writing the card; Nano's own while another file is being written; the Update module also refuses with `busy` while the boot's commit or settle still runs |
| `space` | an image larger than its entry |
| `io`, `readback` | a write failed, or a half reads back different |
| `crashed` | the session's Update module: `thimsy-update` ended without a state of its own |
| `changed` | Nano's: another file is at the path than the one confirmed; the session is not asked |
| `timeout` | Nano's: the state stayed `queued` for 20 s (the session never got the request) |

## Device facts to check (Phase 0)

The design rests on these; each is a named constant or a guess marked in the code.

- **U1, the SPL and the uboot entry.** Does the RK3566 SPL load `u-boot.itb` from the entry named
  `uboot`, or from sector 16384 whatever the GPT says? `thimsy-update`'s `SPL_FOLLOWS_UBOOT_ENTRY`
  (default false) decides: when false, entry 1 never moves and a new U-Boot is copied over the
  running one at commit (after the new kernel and root proved they boot; a power cut in that copy
  needs the card's first part written again from a PC); when true, entry 1 takes `uboot_next`'s
  range like the others. Read the SPL's `CONFIG_SYS_MMCSD_RAW_MODE_U_BOOT_USE_PARTITION(_NAME)`
  and try a flipped entry on the ARC.
- **U2, the record's sector.** The bootrom, the SPL and U-Boot never read or write sector 16383, and
  `boot.cmd`'s `mmc write` works on the SD slot (`CONFIG_MMC_WRITE`, `CMD_MEMORY`'s `mw`).
- **U3, entries above 6.** U-Boot's GPT reader sees entries 8 and 9 (`part start mmc 1 boot_next`,
  `part uuid mmc 1:9`), and the kernel names them p8 and p9.
- **U4, writing the boot card.** The kernel lets `thimsy-update` open the whole-disk node for
  writing while root and data are mounted (`CONFIG_BLK_DEV_WRITE_MOUNTED`), and `BLKFLSBUF` after
  `fsync` makes the read-back come from the card.
- **U5, a panic reboots.** `boot.cmd` adds `panic=5` to a trial boot's command line (the FIT's own
  bootargs have none; the kernel's own default, `CONFIG_PANIC_TIMEOUT`, is 1 s), so a kernel that panics restarts into the next try instead of waiting for the
  power key. Check that a panic on the ARC really resets it (the PMIC and the RK3566 reset path),
  and that a kernel hang without a panic needs only a long power press, which counts as a failed
  try too.

The plan's alternatives for the counter, GPT attribute bits or U-Boot's environment, were not taken
(DECISIONS.md CU-UPDATER-2).

## Tests

- `rust/crates/thimsy-update/src/tests` (`tests/run.sh rust`): checksums, the record and the boot script's
  check word, both GPT copies, the manifest's refusals, apply, an unchanged and a new U-Boot, none at all,
  commit, three failed boots and the roll-back, two updates alternating the halves, a stale record,
  a games entry finished while an update is written, dropped or committed, a file that goes away,
  two programs at once, a grown card's other partitions, a file that the real `mkupdate.py` wrote,
  and a power cut at each write of apply, commit and settle;
  on image files with a fake GPT under a temporary root.
- `linux/tests/test_mkupdate.py`: the archive at the byte level the readers rely on, a byte-identical
  rebuild, `--read`, the size limits.
- `linux/tests/test_update_trial.py`: the real `boot.cmd` on a trial (three boots and the fall back, a
  charger's power-on, a record that cannot be written, has no entries or is damaged). The record's
  sector, its bytes after each boot, the entries and the kernel argument come from
  `linux/src/thimsy-update/tests/fixtures/trial.txt`, which `thimsy-update`'s tests read too: change one
  side and a test fails.
- `linux/src/thimsy-session/tests/update_test.cpp` and the E2E's `SystemUpdate` case: the module.
- `nano/platform/linux/tests/updater_test.cpp`: Nano's Linux half.
- `linux/tests/test_gpt_check.py`: `gpt_check.py --mode card` on an updated card (either half of
  each pair, a waiting trial's entries 7 to 9; DECISIONS.md CU-W40-D15-5), and that `updater.rs`,
  `boot.cmd` and `gpt_check.py` name the same entries.
- `linux/tests/test_post_image.py`: the update file in the card build, with and without U-Boot; its `BootCmdTest` keeps
  `boot.cmd` one joinable bootcmd.
