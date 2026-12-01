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

## Options

Ordered by expected effect. None moves the data off the card.

1. **Give the emulators the direct path.** `/mnt/pass_through/0/<id>` is
   already visible in app namespaces, but it is `root:media_rw` 0770, and
   apps are not in group `media_rw`. An emulator in group `media_rw` could
   use `/mnt/pass_through/0/<id>/emulator_config/<emulator>` and skip
   MediaProvider. Needs: the emulators as privileged system apps with a
   permission that maps to gid `media_rw` (for example
   `WRITE_MEDIA_STORAGE` in `platform.xml`, allowed in a privapp-permissions
   file), and SELinux rules for a device running enforcing (the Cube runs
   permissive). The links Move Emulator Files to microSD makes would point
   there. MediaProvider then no longer sees these files, which emulator data
   does not need.
2. **A hakuX patch.** Keep interrupts and timers running while a slow host
   file call waits, or move file calls off the emulated CPU's thread. This
   fixes the hang however slow the storage is. Also: answer free space
   without walking the partition through FUSE each time.
3. **`.nomedia` in `emulator_config`.** Stops MediaProvider indexing the
   files. Cheap; whether it shortens the FUSE create wait is not measured.
4. **vold mount without `dirsync`.** Direct creates were already fast under
   load, so this matters less than expected. Risk: a card pulled out during
   a write can lose recent directory changes.
5. **The card.** More free space helps its internal cleanup; 6% free is very
   low. Smaller exFAT clusters (64 KB) would waste less space on small files.
   Neither changes the FUSE wait.

## Not done

- Option 1 is untested: it needs a system image change, or a test with an
  emulator given group `media_rw` by hand.
- The command queue and card cache (kernel 5.4, vendor kernel) are not
  changeable from the system image.
