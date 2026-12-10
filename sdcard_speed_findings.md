# microSD card speed for emulators: findings

Measured on 2026-12-01 on the RG Cube (Thimsy build 43, kernel 5.4.233).

## The problem

Game Settings > Move Emulator Files to microSD puts each emulator's data in
`emulator_config/<emulator>` on the card. For hakuX that was its whole
`native` folder: the emulated hard disk, save states and caches. The data was
on the card on purpose, so other installs and devices share it.

Owner decision hakuxhdd-1 (2026-12-10): hakuX's hard disk stays on internal storage
even with the files on the card. Only `native/states` is linked to the
card now; `native` and `native/hdd` are real folders on internal storage (an
earlier build's whole-folder link is replaced after the hard disk is copied
back and checked). The paragraph below is why: the card was the cause of the
hang.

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

### Why not media_rw

The test above used group `media_rw`. That group also opens internal
storage below FUSE (`/data/media/0`, mode `media_rw` 0770), including every
other app's `Android/data`. With the Cube's permissive SELinux an emulator
could read all of it. So the owner chose version B: the card gets its own
group.

### Version B (built)

Three changes, in `patches/thimsy/0001-thimsy.patch`:

1. **vold mounts a card's files with group `sdcard_rw` (1015).**
   `system/vold/model/PublicVolume.cpp`: exFAT, NTFS and FAT volumes that
   apps can see are mounted `gid=1015`, mode 0770, instead of `gid=1023`
   (`media_rw`). ext4, f2fs and iso9660 are unchanged. A card that apps
   cannot see keeps `external_storage`.
2. **system_server gives the shipped emulators `sdcard_rw` and
   `external_storage` (1077).** `ProcessList.startProcessLocked` adds them
   for an emulator Thimsy ships (`NanoCardGroups.CARD_EMULATORS`) that setup
   installs from the system image (`/system/etc/gammaos/apps.list`) and that
   is signed like that APK (`NanoPermGrantBridge.getsCardGroups`; owner
   decision rr1-16, "Only installed shipped apps"). A package name alone is
   not enough, and DraStic, not shipped, gets neither group.
   `external_storage` opens `/mnt/media_rw` (`root:external_storage` 0750).
   Never `media_rw`.
3. **Nano's links name the card's own mount.** Dolphin's moved folders and
   hakuX's `native` folder link to `/mnt/media_rw/<id>/emulator_config/...`
   when the card allows it (`sdDirectOk` in `NanoSdMove.cpp`: the card root
   has group 1015 with rwx for the group, and SELinux is not enforcing) and
   the package holds the card groups: system_server publishes its decision
   as `sys.gammaos.card_groups.<package>` = 1 (review44 round 2, rr2-2;
   `emusync::linkFormFor`, `sdLinkTarget(path, package)`). A package without
   them (another signature, rr1-16), or before the decision is published,
   gets `/storage/<id>/...` as before.
   - Move Emulator Files makes new links that way (`addLinked`).
   - Every settings sync for the card puts existing links in the form the
     card allows (`emuCardLinksForm`). That covers links an older build
     made, and runs before an emulator starts, except while a move of
     emulator files holds the move lock: the start-of-launch sync is then
     skipped (sdmovegate-1), and an emulator the move leaves alone starts
     with its links as they were (review44 round 1).
   - A card that replaces another (`emuRepointAbsent`) handles both forms.
   - The link readers accept both forms: `NanoButtonMapReaders`
     `cardEmulatorFolder` and `NanoHotkeys` `isCardEmulatorFolder` check a
     `/mnt/media_rw/<id>` path as its `/storage/<id>` form. `NanoEmuSync`
     has the helpers (`cardVolume`, `storageForm`, `linkForm`).
   - `NanoAppFiles` already reads both forms.

Only the two link groups use the direct path: Dolphin and hakuX. The other
emulators keep their folder settings at `/storage/<id>/emulator_config`,
through FUSE.

### Checks: who else uses the card

Read on the Cube (build 43) before the change:

- No file on the device has group 1015, so the new group opens nothing else.
  Group 1077 is only on `/mnt/media_rw`.
- MediaProvider (the FUSE daemon) has groups 1015, 1023 and 1077. It keeps
  full access to the card, so media scanning works as before. MTP runs in
  `android.process.media` (mtpproc-1, mtpfreeze-5), which has 1015 and 1077
  (below), so MTP file transfer works as before too.
- `com.android.externalstorage` (the Files app's provider) and
  `android.process.media` have 1015 and 1077. They gain direct card access.
  They could already reach all of the card through FUSE.
- vold and Nano run as root.
- The Syncthing service runs as system with media_rw and external_storage,
  and syncs a card folder on its raw mount. It would have lost the card, so
  the build 44 merge gives it sdcard_rw too (`syncthing.rc`; OWNER_DECISIONS_44.md,
  sdcardspeed-4). The other non-app services with media_rw run as root.
- Apps with "All files access" get 1077. Apps in Android's "Android
  folder writable" mount mode (the downloads provider, MTP) get 1015.
  An app with both could write the card directly, including the card's
  `Android/data`. That is little more than "All files access" already gives.

Notes:

- The data stays where it is on the card, in the same format. Another
  device or install sees the same files.
- Files written through the direct path are the same on the card (exFAT
  has one owner and mode for all files). MediaProvider does not see them
  until it next scans; Dolphin's screenshots show in a gallery only then.
- Readers through FUSE (`/storage/<id>`: Files, ExternalStorageProvider,
  backup apps, MTP with `persist.gammaos.mtp.direct=0`) did not see them
  either: MediaProvider's FUSE daemon kept a card path's entries,
  attributes and pages with no time limit, and nothing told it of the
  direct writes, so after one read through FUSE a file kept its old size,
  pages and names until the card was mounted again (review44 round 1). Since
  then the daemon keeps no entries or attributes under a card's
  `emulator_config` (`IsThimsyCardEmulatorPath` in FuseDaemon.cpp: they time
  out at once), and a card file whose inode changed (replaced past FUSE, by
  MTP or an emulator) gets a new node on its next lookup. Since review44
  round 2 (rr2-5) an open there is page-cached within the open with
  `keep_cache` 0, so the kernel drops the file's old pages at every open and
  still reads ahead; only opens under `emulator_config/dolphin/` and
  `emulator_config/hakux/` use direct I/O (`ThimsyCardNeedsDirectIo`), since
  those are written past FUSE while a FUSE reader may hold them open. With
  FUSE passthrough on, reads already went to the card.
- SELinux has no rule letting apps into `/mnt/media_rw/<id>`, so on a
  device that enforces it Nano keeps `/storage` links. The Cube runs
  permissive.
- An emulator's own folder picker still shows `/storage/<id>`; only the
  links Nano makes use the direct path.
- A build before this one cannot use the direct links (the emulators lack
  the group there). Going back to an older build means running Move
  Emulator Files to microSD again.
- Emulators in a second Android user get gid 1015, not that user's
  `sdcard_rw`. Thimsy has one user.
- The Linux build has no FUSE layer, so this is Android-only.

### Tests

- Host unit tests (`tests/run.sh`, `test_nano_units`): `EmuSync.CardPathForms`
  and `EmuSync.ALinkToACardThatIsOutInEitherForm`, new. All pass.
- `NanoButtonMapReaders_test` (an AOSP host test, built by hand with the
  repo's gtest stand-in): `MoveLinksLeadOnlyToTheCardsEmulatorFolders` now
  also follows a link to the card's own mount and refuses its bad forms.
  46 tests pass.
- The patch applies to BASE (`git apply --check`), and applied to BASE it
  gives exactly the edited files.
- Not built with AOSP yet. At the build 44 merge, `ProcessList.java` and
  `NanoPermGrantBridge.java` compiled with javac against the built jars, and
  `NanoSdMove.cpp` and `PublicVolume.cpp` passed clang `-fsyntax-only`
  (OWNER_DECISIONS_44.md, sdcardspeed-checks).
- The device steps below are also TODO.md's "Emulators on the card's own
  mount (build 44)", with a Syncthing step added.

### Device steps (after a build with this change)

Read-only first:

1. `adb shell su -c 'ls -ld /mnt/media_rw/*'` shows the card as
   `root sdcard_rw` (1015), mode `drwxrwx---`.
2. Start hakuX. `grep Groups /proc/<pid>/status` lists 1015 and 1077, and
   not 1023. Do the same for Dolphin.
3. `ls -l /data/data/com.rfandango.haku_x/files/native` and Dolphin's
   `Config` link point at `/mnt/media_rw/<id>/emulator_config/...` (Nano
   changes them at the first sync after boot or before the game starts).
4. `ls /proc/<hakuX pid>/root/mnt/media_rw/<id>/emulator_config/hakux`
   works (the mount is in the app's namespace).

Then use:

5. Fable with its hard disk on the card: boots, plays, saves, while
   something else writes to the card (an MTP copy from a computer).
6. Dolphin: a save state, a screenshot, a settings change; all show in
   `emulator_config/dolphin` on the card.
7. MTP: copy a large file to the card and back, browse
   `emulator_config`, delete a test file.
8. The Files app: browse the card, copy a file onto it.
9. A gallery or music app still finds media on the card (MediaProvider).
10. RetroArch, PPSSPP, Azahar: start a game, save, load (they still go
    through `/storage`).
11. Pull and re-insert the card: the links still work after it mounts.
12. Button map and hotkey settings for a Dolphin game still read and
    write (they follow the links).

## Other options

Ordered by expected effect. None moves the data off the card.

1. The direct path above (version B). A broader variant: vold mounts the
   card for group `everybody`, so every app can use the direct path.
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

- Version B is in the patch but not built or tried on the Cube. Its effect
  was measured by hand (a uid with the extra groups). The device steps
  above are the test after an AOSP build.
- `.nomedia` does not help (tested).
- The command queue and card cache (kernel 5.4, vendor kernel) are not
  changeable from the system image.
