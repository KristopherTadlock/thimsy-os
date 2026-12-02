# microSD card speed for emulators: findings

Measured on 2026-12-01 on the RG Cube (Thimsy build 43, kernel 5.4.233).

## The problem

Game Settings > Move Emulator Files to microSD puts each emulator's data in
`emulator_config/<emulator>` on the card. For hakuX that is its whole
`native` folder: the emulated hard disk, save states and caches. The data is
on the card on purpose, so other installs and devices share it.

With hakuX's hard disk on the card, Fable hangs on its first boot, on every
GPU driver. With the hard disk on internal storage it boots. Fable fills its
hard-disk cache (`hdd/Partition3`) on first boot; on the card, hakuX's
create, set-end-of-file and free-space calls each took about 300 ms, and the
game's GPU interrupt was delivered up to 1,055 ms late. After that the game
waited forever, with no disk I/O and the GPU idle.

## The card and how Android mounts it

- 1 TB microSDXC, Class 10, U3, V30, A2 (SD Status register), 4 MB
  allocation unit, command queue and cache present.
- exFAT with 256 KB clusters, 94% full (57 GB free).
- Mounted by vold at `/mnt/media_rw/<id>` with `dirsync`, and at
  `/mnt/pass_through/0/<id>` (the same exFAT mount).
- Apps use `/storage/<id>`: Android's FUSE layer, run by MediaProvider.
  Every open, create, rename and delete goes through MediaProvider.
  FUSE-BPF, which lets later reads and writes skip it, needs kernel 5.10;
  the Cube has 5.4 (`ro.fuse.bpf.is_running=false`).
- The kernel does not enable the SD command queue (`CONFIG_MMC_CQHCI` off)
  or the card's cache. A2 cards rely on both for fast small writes.
- On the card, `Android/data` has no direct bind mount; only internal
  storage gets those.
- No `.nomedia` in `emulator_config`: MediaProvider indexes its files.

## Measurements

All tests wrote into their own folder and deleted it.

File behaviour (`fsem`, Fable's steps on `graphics.big`: create, extend with
`ftruncate`, write 0x43840 bytes twice, write past the end, fsync, reopen,
read back): no differences between internal storage, the card direct and
the card through FUSE. Sizes, full-length reads, zero-filled gaps and data
all match. Only timestamps differ: exFAT keeps the access time to 2 s and
the modify time to 10 ms.

Plain speed:

| | Write 64 MB, fsync | Read 128 MB |
|---|---|---|
| Internal | 490 MB/s | 795 MB/s |
| Card direct | 63 MB/s | 83 MB/s |
| Card through FUSE | 56 to 58 MB/s | 79 MB/s |

The card is fast in bursts and slows to 2.5 to 8.5 MB/s when its fast cache
is used up or while it catches up after a lot of writing. Which state a test
meets depends on what ran before it.

Fable's cache-file pattern (create, extend to 3.8 MB, write, close), 30
files:

| | Quiet card: create avg | Card writing 512 MB: create avg / max |
|---|---|---|
| Internal | 0.0 ms | |
| Card direct (exFAT) | 6 ms | 6 ms / 8 ms |
| Card through FUSE (as hakuX) | 15 ms | 184 ms / 314 ms (card fast) |
| | | 2,007 ms / 6,542 ms (card slow) |

## Why hakuX stalls

1. Fable's first boot writes a lot to the hard-disk cache.
2. While the card writes, every file create through FUSE waits 0.2 to 6.5 s.
   Direct on exFAT it takes 6 ms under the same load, `dirsync` included. The
   wait comes from MediaProvider's FUSE path, not from exFAT or the card.
3. hakuX runs the game's file calls on the emulated CPU's own thread, so the
   game gets no interrupts or timer ticks while a call waits. hakuX's
   free-space answer also walks the whole emulated partition through FUSE
   (`partition_used`, at most every 2 s): 302 ms.
4. One of Fable's own handshakes misses its window, and it waits forever.

Where the wait is: MediaProvider's create (`pf_create` in
`packages/providers/MediaProvider/jni/FuseDaemon.cpp`) inserts the file in
its database, opens it on the card, stats it and calls `OnFileCreated`; it
does not fsync. Which of these waits under load is not traced. A folder
with `.nomedia` and the card's `Android/data` (which MediaProvider does not
index) waited the same, about 300 ms per create under load, so it is the
FUSE path itself, not media indexing.

## The fix: emulators use the direct path (tested)

The card's direct exFAT mount `/mnt/media_rw/<id>` is already inside every
app's mount namespace (seen in hakuX's `/proc/<pid>/mounts`). Two checks keep
apps out: `/mnt/media_rw` is `root:external_storage` 0750, and
`/mnt/media_rw/<id>` is `root:media_rw` 0770. (`/mnt/pass_through` is
`root:root` 0700, so that path is closed to apps whatever their groups.)

Test: hakuX's uid 10094 with the extra groups `media_rw` (1023) and
`external_storage` (1077), Fable's create pattern while the card writes
512 MB:

| As hakuX, card writing 512 MB | Create avg | Create max |
|---|---|---|
| Direct `/mnt/media_rw/<id>/emulator_config` | 5.7 ms | 7.6 ms |
| Through FUSE `/storage/<id>/emulator_config` | 309 ms | 522 ms |
| Direct, again | 5.4 ms | 7.7 ms |

The design, two changes:

1. **system_server gives Thimsy's emulators the two groups.** When it starts
   a process of a package on Thimsy's emulator list (`PACK_IN_EMULATORS`,
   already in `NanoPermGrantBridge.java` and `ThimsyStorageDenylist.java`),
   it adds the supplementary gids `media_rw` and `external_storage`
   (`ProcessList` builds a process's gids). Only those emulators get direct
   card access; other apps keep FUSE and scoped storage.
2. **Nano's links point at the direct path.** Move Emulator Files to
   microSD (`NanoSdMove.cpp` `emuMoveStart`, `NanoFileJob.cpp`
   `linkFolder`) links to `/mnt/media_rw/<id>/emulator_config/...` instead of
   `/storage/<id>/...`. `emuRepointAbsent` moves existing links over. The
   code that parses these paths (`NanoEmuSync.cpp`, `NanoButtonMapReaders`,
   `NanoHotkeys`, `NanoAppFiles`, `NanoBiosCatalog`, the setup wizard) must
   accept both forms.

Notes:

- The data stays where it is on the card, shared as before.
- Files written through the direct path are the same on the card (exFAT
  has one owner and mode for all files). MediaProvider does not see them
  until it next scans; emulator data does not need that.
- With SELinux enforcing, apps would also need rules to search
  `mnt_media_rw_file` and use the card's exFAT files. The Cube runs
  permissive.
- An emulator's own folder picker still shows `/storage/<id>`; only the
  links and paths Nano sets use the direct path.
- The Linux build has no FUSE layer, so this is Android-only.

## Other options

Ordered by expected effect. None moves the data off the card.

1. The direct path above. A broader variant: vold mounts the card for group
   `everybody` instead of `media_rw`, so every app can use the direct path.
   Simpler, but it opens the whole card to every app, past Thimsy's
   MediaProvider denylist.
2. **A hakuX patch.** Keep interrupts and timers running while a slow host
   file call waits, or move file calls off the emulated CPU's thread. This
   fixes the hang however slow the storage is. Also: answer free space
   without walking the partition through FUSE each time.
3. **`.nomedia` in `emulator_config`.** Stops MediaProvider indexing the
   files, but does not shorten the FUSE create wait (tested: about 300 ms
   under load either way).
4. **vold mount without `dirsync`.** Direct creates were already fast under
   load, so this matters less than expected. Risk: a card pulled out during
   a write can lose recent directory changes.
5. **The card.** More free space helps its internal cleanup; 6% free is very
   low. Smaller exFAT clusters (64 KB) would waste less space on small files.
   Neither changes the FUSE wait.

## Not done

- The direct-path fix is designed and its effect measured (a uid with the
  two groups, by hand), but not built: it needs the system_server and Nano
  changes and an AOSP build. Fable's boot with the hard disk on the card
  through the direct path is the test after that.
- `.nomedia` does not help (tested).
- The command queue and card cache (kernel 5.4, vendor kernel) are not
  changeable from the system image.
