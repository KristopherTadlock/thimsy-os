# System Update on Linux

System Update installs a new Thimsy Linux release from an update file on storage media, the Linux form
of Android's System Update (FEATURE-GAPS Y-3; DECISIONS.md CU-ONE-COPY, which replaces the two halves of
CU-UPDATER). A card has **one copy** of the system. The running system prepares the update on the games
drive and restarts; a small **start system** in the boot image then writes the new system over the old
one, and the device starts it. The old system waits as one compressed file on the games drive until the
new one has shown the menu and has kept running. If it does not, the start system puts the old one back.

The emulators and the other large programs are files in `Linux/opt` on the games drive
([programs.md](programs.md)). An update puts the changed ones beside the old ones before the restart, and
what is not in use any more goes once the update is kept or was taken back ("The programs").

An update of the earlier form (two whole systems on the card) has been installed on the RG ARC-D. This
form has run on image files and in QEMU ("Tests"), on no device yet.

The online check stays off, as on Android (OA-16; Nano's `kOnlineOtaEnabled` is false on both builds).

## The parts

| Part | Where | Does |
|---|---|---|
| Nano's System Update | `nano/NanoMenuOta.cpp` (shared), the Updater seam `nano/platform/seams/Updater.h`, Linux's half `nano/platform/linux/Updater.cpp` | Browse, confirm, the Preparing screen, the question when there is no room for the old system, the restart, the notice afterwards. |
| Control key | `nano/platform/linux/controlkeys.d/ota.inc` | `sys.gammaos.ota.prestage=1`, Android's flasher trigger, becomes thimsy-session's `update` request. |
| The session's Update module | `rust/crates/thimsy-session/src/modules/update.rs` | Runs `thimsy-update apply`, dozes instead of sleeping meanwhile, and at the menu `settle` or, on a trial, `commit` (`linux/docs/session.md`, "Update"). |
| `thimsy-update` (MIT, in Rust) | `rust/crates/thimsy-update`, `/usr/libexec/thimsy/thimsy-update` | Checks the file, saves the old system, prepares the new one, copies the new programs, writes the new boot half, the GPT entry and the record. Gets removed programs back (`programs`). |
| `thimsy-start` (MIT, in Rust; what it draws with is Apache-2.0) | `rust/crates/thimsy-start`, with `starter.rs` of `rust/crates/thimsy-update`; `/init` of the start system | Writes the new system, or puts the old one back. |
| The boot script | `linux/board/rk3566/uboot/boot.cmd` | Reads the record, counts the tries, starts what is due. |
| The update files | `linux/src/thimsy-update/tools/mkupdate.py`, run by `post-image.d/50-update-file.sh`; `linux/tools/release_update.py` | One whole file per device from the build; the step file from the release before. |
| Buildroot | `linux/package/thimsy-rust/` | Installs the programs and the `ota-update` feature marker (`Cap::OtaUpdate`, which shows the System Update row). |

## The card

(IMPLEMENTATION.md E.6 has the table; sizes for RK3566.)

- `root`, entry 3: 512 MiB, **one** system, an EROFS image.
- `boot`, entry 2: 40 MiB with a spare of 40 MiB behind it, as before. The kernel and its modules must
  fit each other, so an update writes the new boot image into the half that is not in use, and entry 8,
  `boot_next`, names it until the update is kept. Each boot half holds, in this order: a header sector
  (`THIMSFIT`, the FIT's length and first sector, the start system's length), the start system from byte
  1024, and from 4 MiB the FIT with the kernel.
- `uboot`, entry 1, and its spare: an update never writes U-Boot.
- The **record** (below), two sectors in front of `uboot`.
- On the games drive, while an update is on its way: `Linux/var/update/system.new` (what the new system
  is made of) and `system.bak` (the old system, whole; it is compressed as it is on the card). Both are
  gone once the update is over. With programs there is `programs.folders` too, which says where the files
  of both versions lie. The folder is an ordinary one: a user may delete it, and the steps below
  say what happens then.

A card says which layout it has in `/usr/share/thimsy/card-layout` (`layout=rk3566-1`) of its system, and
an update file says which layout it is for. A file for another layout is refused before anything is
written, with "This card's layout cannot take updates. Write the card again with the installer." That
holds in both directions: a system from before this layout refuses these files (format 2 is unknown to
it), and this one refuses the old files (format 1). Development images whose system still has all programs
in it use `rk3566-test1g` (`genimage-test1g.cfg`: 1 GiB for the system, no update between it and the
release layout). A target that is published cannot use it: `10-erofs.sh` stops the build.

## The steps

1. **Browse.** Nano lists `*.update.tar` in `/storage/emulated/0`, its `Download`, and at the top of
   each drive under `/storage`.
2. **Confirm.** Nano reads the archive's first member, `manifest`, and refuses with its reason what this
   device, layout or version cannot take. It writes `/run/thimsy/update/manifest.json` (what the confirm
   shows) and `/run/thimsy/update/source` (the file's path, then its size and time). Nothing is copied.
3. **Prepare** (`thimsy-update apply`, started through `sys.gammaos.ota.prestage` and the `update`
   request). A file whose size or time changed since the confirm is refused (`changed`). It:
   - checks the file against the device, the layout, the loader and the running version. A step file fits
     the one release it starts from. When it starts from a later one, other step files beside it that lead
     there are used too, as is a whole file;
   - needs a battery of 30 % or a charger, a games drive it can write, and room there: for `system.new`,
     `system.bak`, the programs it will copy and 16 MiB. When there is room for all but `system.bak` and the file is a whole one, it
     stops with `nobackup`; Nano says that there will be no way back and asks. Yes runs it again with
     `--without-backup`;
   - copies the running system from the card to `system.bak` and hashes it on the way, so what is saved is
     what the manifest calls the old system;
   - writes `system.new`: the block map and the blocks the old system does not have;
   - copies the new programs beside the old ones ("The programs");
   - puts the new boot image into the free boot half and reads all three back from the card;
   - names that half in entry 8 (both GPT copies) and writes the record: `ready`.
   `sys.thimsy.update.state` says `checking`, `writing`, `verifying`, then `ready`; `.progress` is one
   scale over all of it.
4. **Restart.** At `ready` Nano says so and reboots through its own Restart path (a running game saves
   first).
5. **Install** (the start system, next section). It writes the new system, reads it back, compares its
   SHA-256, sets the record to `trial` and restarts.
6. **Trial.** U-Boot starts `boot_next` with the card's system, `thimsy.slot=next` and `panic=5`, three
   times at most. It takes one try before each start; a start by the charger (the charge screen) takes
   none. After the third the start system puts the old system back.
7. **Keep.** The update is kept when, on such a start, Nano's menu is on the panel, the services and
   late drivers have finished, and 10 more seconds have passed in which Nano has not crashed. A crash of
   Nano (a fatal signal, with no game running) starts the wait again; the third one restarts the device,
   which costs a try. A power-off from the menu once the services are ready counts as well. `thimsy-update
   commit` makes the new boot half the card's (entry 2 moves onto it, entry 8 goes), clears the record,
   deletes the update's files and the programs that only the old system had, and `sys.thimsy.update.result=installed:<version>`.
8. **Settle.** At the menu of any other start `thimsy-update settle` ends what is over: the files, the
   programs the running system's list does not name, entry 8, the record, a second record or table that differs. After a roll-back the result is
   `rolled-back:<version>`; when the start system found the files changed before it had written anything,
   `not-installed:<version>`; when its three starts went by before it wrote anything (it never came up, or
   the power went each time), `not-installed:` with no version. The update can be started again then.
   Three things it leaves alone. The files, while the games drive is not mounted, which is often so when
   the menu shows: the record keeps a mark, `thimsy-update` exits with 3, and the Update module runs
   settle again when the drives change, in this start or a later one. The table, until `D60firstboot` has
   nothing left to write into it: that script makes a new card's games entry beside Nano, and an older
   table put back over its last step would have the next start format the drive. And everything, when the
   record says that the start system has work to do: a normal start then only means that U-Boot could not
   read the record. For the same reasons `apply` is refused with `busy` while `D60firstboot` runs and
   while the start system has work.
9. **The notice.** Nano shows the result once per start, when the home has no dialog up.

**An update leaves the settings alone.** The data partition is not touched, so an old system that comes
back finds what the new one may have changed there.

## The programs

A release's system has a list of its programs, and its update files carry the same list and programs
([programs.md](programs.md), 6). For each program of the new list `apply` looks at the games drive:

1. The new file is there with its size: nothing to do. Most programs do not change between two releases.
2. The running system has this program too and its file is not there: the player removed it. It stays away.
3. Otherwise it is copied from the update file, or from whichever of the steps used has it. When none has
   it, it is left out, and Settings > Programs shows it as not installed. That stops no update.

A copy is written as `<file>.part`, compared with the list, flushed, read back and then renamed. The old
version's file stays, so both systems start their own programs until the update is over; then `commit` or
`settle` deletes what the running system's list does not name. Only files with a program's name in the
folders the lists use are ever deleted. A failure while preparing deletes the new ones again. The start
system does nothing with programs, and the last way out brings none.

**Getting programs back.** `thimsy-update programs <file> <group|*>` copies the running system's programs
that are missing, or whose bytes are not the list's, from an update file for this device. It needs no restart
and tells `sys.thimsy.programs.state` how it goes. A whole file has every program of its release; a step only
those that changed.

A system without a list, as in `rk3566-test1g`, has its programs in itself. Nothing of this happens then,
and no file of the games drive's `Linux/opt` is touched.

## The start system

An EROFS of 4 MiB at most with one program, `/init`, which is `thimsy-start`: static, no shell, no
module, no service. U-Boot starts it with the kernel of the boot half in use and `root=` on entry 2 (the
kernel finds the EROFS's superblock at byte 1024, behind the half's header). It knows its device, the
layout and how the panel is turned from its `start.conf` (`tools/card_image.py start`), and has its texts
as strips drawn when the image is built (`nano-bootpack --start`, Nano's 22 languages), so it needs no
font.

- **Which card.** U-Boot gives it the record's random number (`thimsy.start=`). It works on the one disk
  that has a record with this number. When two have it (a copy of the card), it writes neither and says
  "Remove the other card and switch on again."
- **What it does** depends on the record's step ("The record"). It reads the files' SHA-256 before the
  first write. When they are not what was prepared, nothing is written and the old system starts.
- **It mounts the games drive read-only** (exFAT, FAT or ext4) and writes no filesystem.
- **Battery.** Under 15 % without a charger it waits with "Battery low. Connect the charger to go on."
- **Watchdog.** It feeds the watchdog while the work moves on. After three minutes without progress it
  stops, and the device restarts into the same step.
- **Texts.** What it does with a bar and the percent, and "Do not switch off. If power is lost, it
  carries on at the next start."

**The last way out.** When neither system can be made from what is on the card, which takes a deleted or
changed file *and* a card that is half written, it looks for a whole update file of the new or the old
version at the top of the games drive, in `Download` and in `Linux/var/update`, and installs from it.
Without one it shows that file's exact name and asks to copy it onto the THIMSY drive with a computer.
Games and saves are still there. It switches off after five minutes, and each later start looks again.
This is why every release publishes a whole file for each device. After a new system that did not start it
looks for the old version's file first. The new version's, which usually still lies where it was installed
from, is written once more at most; then the old one's is asked for.

## What a power cut does

Every write that something depends on is flushed and read back before the next step names it.

| The power goes while | At the next start |
|---|---|
| the update is prepared, programs included | the old system starts with its own programs; settle deletes the rest |
| the start system checks the files | it begins again |
| it writes the new system | it writes it again from the beginning: from `system.new` and `system.bak`, never from the half-written entry |
| the new system is on trial | a try is used up |
| it puts the old system back | it does so again |
| the update is being kept | the new system starts; settle ends the rest |
| the record is written | one of its two copies is good |
| the GPT is written | one of its two copies is good; settle repairs the other (not before a new card's first start is done, see step 8) |

Two things are not covered. A new system with no way back (`--without-backup`) that does not start gets
three more starts, and then only the last way out is left. And a card that no longer takes writes ends with "The card cannot be written. It
may be failing."

## The record

512 bytes, twice: at sector 16383 (the last one before 8 MiB) and sector 12287 (before 6 MiB), behind the
first loader and in front of `uboot`. The layout of the fields is in `rust/crates/thimsy-update/src/record.rs`.
U-Boot reads the first copy, and the second only when the first is not good. A writer writes the copy
that is *not* in use first, flushes it, reads it back, then writes the other. The CRC-32 is stored in both
byte orders, since U-Boot's `crc32` command uses one or the other by its configuration.

| `step` | `go` (what U-Boot starts) | tries | then |
|---|---|---|---|
| `idle` | the card's system | | |
| `ready` | the start system | 3 | the card's system (nothing was written yet) |
| `writing` | the start system | 3, written again by it at each start | the start system |
| `trial` | `boot_next` with the card's system | 3 | the start system |
| `restoring` | the start system | 3, written again by it at each start | the start system |

An idle record may still have the last result for the notice, or the mark that the two files may be on the
games drive. A normal start reads one sector for this and writes none. A card written from its parts instead of the
image has no record; that means `idle`. A tool that writes a card over a used one must also write these
two sectors (blank, `tools/card_image.py blank`, or zeros), or an old record stays in force.

`boot.cmd` hands on `thimsy.loader=<number>`, its own version. A release that needs something a U-Boot
in the field does not do raises the number in `boot.cmd` and writes `loader=` into its manifest; cards
with an older loader then refuse it. An update never replaces U-Boot: nothing could fall back from it.

## The update file

A POSIX ustar archive (`tools/mkupdate.py`): `manifest`, `programs.json`, `root.map`, `boot.img`,
`root.blocks`, `programs/<folder>/<file>`; those of the programs only when the system has a list. The times
are `SOURCE_DATE_EPOCH`, so a rebuild gives the same bytes. There are two kinds:

- **a step**, `thimsy-linux-<from>-to-<to>-<device>.update.tar`: the 4 KiB blocks of the new system that
  are nowhere in the old one, `boot.img` only when it changed, and the programs the old release's list does
  not have;
- **a whole file**, `thimsy-linux-<version>-full-<device>.update.tar`: every block and every program, so it
  installs from any version of the layout.

`root.map` lists runs of blocks, each from the old system or from `root.blocks` (`block_map.rs`).

| Key | Value |
|---|---|
| `format` | `2` |
| `kind` | `step` or `whole` |
| `layout` | the card layout it is for |
| `device`, `family`, `version` | as `ro.thimsy.*` |
| `release`, `commit` | optional, what System Information shows once it is installed |
| `needs` | words for what the updater must know to install it. `programs` is known; any other is refused |
| `programs.size`, `programs.sha256` | with `needs=programs`: the member `programs.json`, byte for byte the new system's `/usr/share/thimsy/programs.json` |
| `loader` | optional: the lowest `thimsy.loader` it runs with |
| `signature` | `none`. The slot the security audit fills (TODO.md, "signed updates"); any other value is refused. Until then the hashes prove that the file is whole, not who made it: only the user can start an update (ROOT-ORDERS-1), but a game may have changed a file on the games drive |
| `from.version`, `from.root.size`, `from.root.sha256` | a step's: the system it starts from |
| `root.size`, `root.sha256` | the new system |
| `root.map.sha256`, `root.blocks.sha256` | the two members |
| `boot.size`, `boot.sha256` | the new boot image, whether it is in the file or not |

Other keys are ignored.

### Files of a release

For each handheld: the card image, the whole update file and, from the second release on, the step file.
After the image build:

```
linux/tools/release_update.py make --old <the last release's whole file> --new <this one's> -o <folder>
linux/tools/release_update.py record <this one's>      # once it is published; commit linux/releases/
```

`make` checks the old file against `linux/releases/<device>.json`, writes the step, puts the new system
together from the old one and the step and compares the two. When more than half of the system changed it
makes none, and the release has the whole file alone. It prints the programs the step carries, with their
sizes. When every program changed it stops, since that is what a build does whose date or commit gets into
the programs; `--all-programs-changed` says that it is meant.

The build makes the whole file from `cards/.programs/` (`50-update-file.sh`, `mkupdate.py whole --programs`).
`mkupdate.py read <file> --root <the new system's files>` checks that the list in the file is the system's.

How the system is packed decides what a step costs. Measured on development images without their
programs, two versions some weeks apart, on a PC; an RK3566 was not timed:

| `CARD_ROOT_PACK` | the system | new blocks in the step | reading, against `lz4hc16` |
|---|---|---|---|
| `lz4hc16` (used) | 272.6 MiB | 24.8 MiB | 1 |
| `lz4hc64` | 262.8 MiB | 23.1 MiB | 1.5 to 2 times slower |
| `zstd9` | 226.3 MiB | 20.1 MiB | about 3 times slower |
| LZMA, not offered | 191.5 MiB | 17.3 MiB | about 28 times slower |

The build warns when the system fills three quarters of its entry and stops at nine tenths (the release
layout only), so that updates have room to grow.

## Reasons

`thimsy-update` writes `sys.thimsy.update.state=failed:<reason>`; Nano shows a sentence for each
(`reasonText`), after "The update could not be installed. The system was not changed."

| Reason | When |
|---|---|
| `nofile`, `format` | the file cannot be opened, or is no update file; the Update module also refuses with `nofile` a path that is not an update file under `/storage` |
| `damaged` | the archive is cut short, or a part or a program does not match its SHA-256 |
| `device`, `family` | it is for another device |
| `signature`, `needs` | it asks for something this updater does not know |
| `layout` | the file or the card has another layout, or the system would not fit |
| `loader` | the card's U-Boot is older than the update needs |
| `start:<version>` | a step that starts from another version than the one running, with no way there |
| `space:<MB>:<MB>` | the games drive is too full: what is needed, programs included, and how much is missing |
| `nobackup` | room for the new system and not for the old one: a question, not a refusal |
| `nodrive` | the games drive is not there, not writable, or `Linux/var/update` cannot be made |
| `battery` | under 30 % and no charger |
| `reset` | a factory reset waits for the next start |
| `nodisk`, `emmc` | no boot disk in `/run/thimsy/bootdisk`, or the system runs from eMMC |
| `busy` | an update is on trial or being written, another `thimsy-update` has the card, or a new card's first start is not finished; the Update module's while the start's commit or settle runs; Nano's while another file is being prepared |
| `io`, `readback` | a write failed, or something reads back different |
| `crashed` | the Update module's: `thimsy-update` ended without a state of its own |
| `changed` | Nano's: another file is at the path than the one confirmed |
| `timeout` | Nano's: the state stayed `queued` for 20 s |

## To check on a device

Each is a guess marked in the code or a number nobody has measured (TODO.md has the list to work through).

- **U1, the two sectors.** The boot ROM, the SPL and U-Boot never touch sectors 12287 and 16383, and
  `mmc write` works on the SD slot.
- **U2, the script.** The real U-Boot does with `boot.cmd`'s record lines what `test_update_trial.py`
  does: `crc32` to memory, `setexpr.l`, `mw.l`, and `part start mmc 1 boot_next` for entry 8.
  A U-Boot on a computer does (`test_update_uboot.py`); the ARC's own, with its card driver, is open.
- **U3, the start system.** The kernel mounts an EROFS whose superblock is at byte 1024 of entry 2 on
  the ARC, `/dev/fb0` is there within 5 s, and the panel lights up.
- **U4, writing the boot card.** `thimsy-update` may write the whole-disk node while the card's
  filesystems are mounted (`CONFIG_BLK_DEV_WRITE_MOUNTED`), and `BLKFLSBUF` makes the read-back come from
  the card.
- **U5, a panic restarts.** `panic=5` on a trial really resets the ARC.
- **U6, time.** How long preparing and installing take, and that a normal start is no slower.

## Tests

- `rust/crates/thimsy-update/src/tests/power_cuts.rs`: the real `thimsy-update` and start system on an image
  file that forgets what was not flushed. It cuts the power at every write, every flush and every rename of
  eight updates: a step that works, one whose system does not start, the same with a whole file, one without
  a way back, and three with programs, of which one stays, one changes, one was removed by the player, one
  left the list and one is new; then twice and three times in a row, and at random; in the second of two updates, with the update
  chosen again after a cut, and with its files changed between the starts. The games drive is there at the
  menu, a moment later or not in that start. Every run has to end with a system that starts, exactly its
  programs and nothing left over, and no write may fall outside the update's own places on the card. `tests/run.sh rust` does about a third of the combinations;
  `THIMSY_POWERCUT_ALL=1` does all (run it after a change to the crate).
- `linux/tests/test_update_model.py`: a small model of the record, the table and the system, searched
  completely: no order of cuts ends in a card that does not start. It fails for the orders of writing
  that are wrong.
- `linux/tests/test_update_trial.py`: the real `boot.cmd`, line by line, with the record's sectors from
  `linux/src/thimsy-update/tests/fixtures/trial.txt`, which the programs' own tests read too.
- `linux/tests/test_update_uboot.py` (`THIMSY_UBOOT_SANDBOX=<program>`): `boot.cmd` in a real U-Boot that
  runs on a computer, on a card's file: every state of the record, one copy damaged, half written or older,
  and a broken partition table. It starts the same and writes the same bytes as the line above assumes. Not
  part of a normal test run, as that U-Boot has to be built first; it passed with 2026.10 on 2026-12-29.
- `rust/crates/thimsy-update/src/tests/` (`updates.rs`, `programs.rs`, `formats.rs`): each refusal, each way through, the files the real
  `mkupdate.py` wrote; with programs, each case of "The programs", several steps at once, a drive that is too
  full or fills up meanwhile, and getting them back. `linux/tests/test_mkupdate.py`: the archive.
- `rust/crates/thimsy-start`: the start system's screen, in every turn of the panel.
- `linux/tests/qemu/test_qemu_update.py` (`THIMSY_QEMU_UPDATE=1`): the real programs under a real kernel
  on a small card with `boot.cmd` between the starts: a step and a whole file, a system that panics at
  each start and the way back, the last way out, and the power cut at random moments. The systems have
  programs on a real exFAT, and after every update exactly the running system's have to be there.
- `rust/crates/thimsy-session/src/modules/tests/update.rs` and the E2E's `SystemUpdate` case: the module.
- `nano/platform/linux/tests/updater_test.cpp`: Nano's Linux half; `bootpack_test.cpp`: the start
  screen; `linux/tests/test_boot_screen.py`: its texts in every language.
- `linux/tests/test_gpt_check.py`, `test_layout.py`, `test_post_image.py`, `test_release_update.py`: the
  layouts, the image, the card in each state, the files of a release.
