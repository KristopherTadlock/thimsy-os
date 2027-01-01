# Programs on the games drive

The emulators, RetroArch's cores and shaders, the browser and PortMaster are files in `Linux/opt` on the
games drive (`/storage/<drive id>`), one file each. The system partition keeps what the handheld needs to
start, show Nano, use Wi-Fi and update itself. This is the design and the contract between the parts that
do it (DECISIONS.md CU-PROGRAMS). `linux/docs/update.md` has the update itself, `linux/docs/session.md` a
launch and `linux/docs/init.md` the start.

**The one switch.** A system that has its programs on the drive has the list
`/usr/share/thimsy/programs.json`. A system without that file (the test layouts `rk3566-test1g` and
`qemu-test1g`) has all programs in it, and every part below then does what it did before. No other
setting, property or layout name may decide it at run time.

**What must hold**

- A games drive that is missing, damaged, half copied or full stops no start, no Nano, no Settings, no
  Wi-Fi and no update.
- Nothing here runs before the menu shows.
- No program from the drive runs unless the system's own list names its exact content.
- A game cannot change a program: the list is in the read-only system, and each block read from a
  program's file is checked by the kernel.

## 1. The files

### 1.1 `Linux/` on the games drive

| Path | What | Made by |
|---|---|---|
| `Linux/README.txt` | What this folder is, in plain English | the session (4.6) |
| `Linux/opt/<folder>/<id>-<hex>.img` | One program | the first start, an update, "Get back" |
| `Linux/usr/local/` | Kept for the user's own programs. Nothing reads it yet | the session |
| `Linux/home/player/` | Kept for the programs' own files. Nothing reads it yet | the session |
| `Linux/etc/`, `Linux/var/` | As on any Linux system. Nothing reads `etc` yet | the session |
| `Linux/var/update/` | An update's borrowed files (`update.md`) | `thimsy-update` |
| `Linux/{opt,usr,etc,var}/.nomedia` | Empty; Android's media scan passes these by | the session |

`<folder>` is the program's `folder` from the list: `ppsspp`, `retroarch`, `retroarch/cores`. `<hex>` is
the first 12 digits of the file's SHA-256. There is no version in the name: some of our packages change
their version with every commit, and an unchanged program must keep its name.

`Linux/opt` is the system's. An update deletes there, and only there, files that match
`^[a-z0-9][a-z0-9_-]*-[0-9a-f]{12}\.img(\.part)?$` directly in a `folder` its list has and that no list in
use names (6.4). A `folder` counts too when the other list of an update on its way had it, and one that no
list has any more goes when that leaves it empty. Anything else a user puts there is left alone.

### 1.2 A program's file

An EROFS image, padded to 4096 bytes, and right behind it its dm-verity hash tree.

- EROFS: `mkfs.erofs -zlz4hc,12 -C65536 -T1767225600 --all-root -U <uuid>`, the tree's root holding `usr/`
  alone. The UUID is name-based from the program's id. No input may depend on the build's date, commit or
  release, so the same tree gives the same bytes. (`SOURCE_DATE_EPOCH` changes with each commit and must
  not be used here. Today it is: mkfs.erofs 1.8.10 takes it from the environment over its own `-T`. In a
  Buildroot build it is the date of Buildroot's version, not the commit's, so the files change with Buildroot; TODO.md.)
- A program with Java class archives, hakuX: `-T` is the time they were made for, the first word of their folder's
  `made-for`, and `SOURCE_DATE_EPOCH` is taken out of the environment. Java refuses them with jars of another time. It
  is the release's own time, so the same release is still the same bytes (CU-HAKUX-LINUX-9).
- Hash tree: type 1, SHA-256, data and hash blocks of 4096 bytes, **no salt**, no superblock, the top level
  first. `hash_start` is the number of data blocks. Its digest, `root`, is in the list. The kernel's table:

  ```
  0 <data_blocks*8> verity 1 <dev> <dev> 4096 4096 <data_blocks> <data_blocks> sha256 <root> -
  ```

  (Tried as written here, "Tried" below.) No error correction, no `ignore_corruption`: a changed block is a
  read error for the program.

### 1.3 The list, `/usr/share/thimsy/programs.json`

Root's, 0644, in the system only. One JSON object, UTF-8, keys sorted, two spaces, a line feed at the end
(so the same content is the same bytes). Its order of `programs` is by `id`.

```json
{
  "format": 1,
  "programs": [
    {
      "id": "core-mgba",
      "kind": "core",
      "group": "retroarch",
      "name": "mGBA",
      "version": "0.11.0",
      "folder": "retroarch/cores",
      "file": "core-mgba-0f3a91c2d4e5.img",
      "size": 1601536,
      "sha256": "0f3a91c2d4e5...",
      "data_blocks": 387,
      "root": "9c41...",
      "provides": ["/usr/lib/libretro/mgba_libretro.so"],
      "with": []
    }
  ]
}
```

| Key | Meaning |
|---|---|
| `id` | `[a-z0-9][a-z0-9_-]{0,47}`, unique. A core's is `core-` and its name in lower case |
| `kind` | `program`, `core` or `data` |
| `group` | What Settings > Programs shows as one row and removes and gets back as one. RetroArch, its shaders and its cores have `retroarch`; every other program its own id |
| `name` | For people, not translated. The row's name is that of the entry whose `id` equals the `group` |
| `version` | For people; `""` when not known. Never compared |
| `folder` | Under `Linux/opt`; one or two parts of `[a-z0-9_-]` |
| `file`, `size`, `sha256` | The file's name, bytes (hash tree included) and digest |
| `data_blocks`, `root` | For dm-verity |
| `provides` | Absolute paths a launch's command names: a definition's `argv[0]` and the cores' `.so` files |
| `with` | Ids mounted as well when this one is. A missing one does not stop the launch |

A reader refuses a list whose `format` is not 1 as a whole, and ignores keys it does not know. Beside it
is `/usr/share/thimsy/programs.sha256`, the same files as `sha256sum -c` reads them, with paths relative to
`Linux/opt`, for the init script.

### 1.4 Which program holds what

The table is `linux/tools/programs.json` (the build's; not to be confused with the list). An entry there has
`id`, `kind`, `group`, `name`, `folder`, `package` (for the version), `paths` (globs, all under `usr/`; `*` stays
in one folder, a folder means all in it, `!` in front takes files out again), `with`, and `libraries` (globs of
libraries it opens by name: the ones PortMaster's ports may need) and `classes` (the folder of its Java class
archives, 1.2; a release without that folder is packed as any other program). The one entry `core-*` becomes a program for
each core. Beside `programs` the table has `keep` (below), `drop` (deleted), `drop_dev` (deleted where
it is there: only a development system has it) and `folders` (empty mount points that stay). `provides` is not written by hand: the build takes it from the emulator definitions, and a core's is its
`.so` files.

| Program | Holds | Packed |
|---|---|---|
| `retroarch` (with `retroarch-shaders`) | `usr/bin/retroarch`, `usr/share/retroarch/assets` | 26.3 MiB |
| `retroarch-shaders`, `data`, group `retroarch` | `usr/share/retroarch/shaders` | 78.2 |
| `core-<name>`, group `retroarch`, folder `retroarch/cores` | each `usr/lib/libretro/<name>_libretro.so`, one program a file; names that differ in case alone (DoubleCherryGB) are one program | 63.6 together; FBNeo 26.6, MAME 2003-Plus 13.5 |
| `scummvm` | `usr/bin/scummvm`, `usr/share/scummvm` | 129.8 |
| `joey64` | `usr/bin/joey64`, `usr/lib/joey64`, `usr/share/thimsy/joey64` | 128.5 |
| `hakux` | `usr/bin/hakux`, `usr/lib/hakux`, `usr/share/thimsy/hakux` | 79.7 |
| `pocket-native` | `usr/lib/pocket-native`, `usr/share/thimsy/pocket-native` | not measured in an image; the release unpacks to about 20 |
| `browser` (cog) | `usr/bin/{cog,cogctl,bwrap,xdg-dbus-proxy,gst-*}`, `usr/lib/cog`, `usr/lib/libcogcore*`, `usr/lib/{libWPE*,libwpe*,wpe-webkit-2.0}`, `usr/libexec/{wpe-webkit-2.0,gstreamer-1.0,thimsy/cog-start}`, `usr/share/{wpe-webkit-2.0,gstreamer-1.0}`, `usr/lib/{libgst*,gstreamer-1.0,gio/modules}` | 63.0 |
| `portmaster` | `usr/share/thimsy/portmaster`, `usr/lib/thimsy/portmaster`, Python (`usr/bin/python*`, `usr/lib/python3*`, `usr/lib/libpython3*`), its table entry's `libraries` | 44.0; about 17 more since CU-W40-D10-9 (its fonts and code unpacked), to be measured at the next build (PM-START-1) |
| `ppsspp` | `usr/bin/ppsspp`, `usr/share/ppsspp` | 22.9 |
| `flycast` | `usr/bin/flycast` | 6.4 |
| `seedlessds` | `usr/bin/seedlessds`, `usr/share/seedlessds` but `prefs-version` | 2.4 |
| `mupen64plus` | `usr/bin/mupen64plus`, `usr/lib/mupen64plus`, `usr/lib/libmupen64plus*` | 1.5 |
| `yabasanshiro2` | `usr/bin/yabasanshiro2` | 1.2 |

Together 565 MiB in 40 files (PortMaster's growth not in it), before hakuX, which adds one of about 80; the system without them, with the RK3566 card's modules, firmware and Bluetooth
pack, is 273 MiB, 53 % of its 512. (The release tier of 2026-12-29, split by the script itself.) The build's own
checks (3.2) say what a glob misses.

**These stay in the system**, since Nano, the session or a shipped setting reads them without a launch:
`usr/share/libretro/{info,thimsy-commits}`, `usr/share/retroarch/autoconfig`, `usr/share/mupen64plus`,
`usr/share/seedlessds/prefs-version`, `usr/share/thimsy/**` except `portmaster/`, `joey64/`, `hakux/` and `pocket-native/` (so also
`retroarch-system`, `retroarch.cfg`, `app-icons`, `features`, `emulators`, `shaderc`), `usr/share/{licenses,
icons,pixmaps,metainfo,applications}`, the empty folder `usr/share/retroarch/shaders` (a mount point, 4.5),
`thimsy-shaderc`, FFmpeg, ICU, SDL2 and SDL3. Syncthing stays where it is, a pack on the settings partition.
`usr/share/thimsy/pack-ins/nano-index.json` stays; the pack-ins' `ROMs` and `ES-DE` go into the bundle (2).

**Libraries.** The programs' own paths are the start. A shared library in `usr/lib` goes with them when no
file that stays needs it, by `DT_NEEDED` over any number of steps, and it is not in the table's `keep` list
(libraries opened by name: GL, EGL, Vulkan, GBM, DRM, ALSA, SDL, udev, libstdc++, libgcc, OpenSSL, curl,
FreeType, Fontconfig, NSS modules, ...). Every program that needs it gets its own copy. "Files that stay"
includes the Bluetooth pack, the GPU pack, the family's overlay and `syncthing.erofs`. A library that
nothing at all needs stays, and is listed.

## 2. The bundle: how a new card gets its programs

The card image has two raw areas in the place where the games drive will be, outside its partition table:

```
  809 MiB          810 MiB                                                       image end
  | end of info's  | GUARD 64 KiB | nothing .................... | BUNDLE | backup GPT |
  | 1 MiB tail     | games start                                 | bundle.start
```

- **Guard.** 64 KiB at the first byte of the games area. Its first 512 bytes are text, zero padded:
  `THIMSYCARD1\nbundle.start=<sector>\nbundle.size=<bytes>\nbundle.id=<64 hex>\n`. The rest is the line
  `THIMSY NEW CARD\n` over and over, never zeros: a program that leaves out empty areas when it writes an
  image must overwrite an old library's first sectors too, or `D60firstboot` would take a half overwritten
  library for a whole one.
- **Bundle.** Starts on a whole MiB. Its first MiB is a header: `THIMSYBUNDLE1\nid=<64 hex>\n`, zero padded.
  Then a POSIX ustar archive, padded to a whole MiB. `id` is the SHA-256 of all that follows the header, the
  padding included. Members:
  `Linux/opt/...` first, then `ROMs/...`, `ES-DE/...`; folders before what is in them, owner 0:0, modes 0755
  and 0644, one fixed time. No links.
- **Where.** `bundle.start` in MiB = games start + 72 (the largest exFAT's tables, 2 TB) + the size of all
  members, each rounded up to 128 KiB, + 64, rounded up to 4 MiB. (With today's
  sizes the image is about 2.3 GB, most of the space in front of the bundle empty.) The kernel fills a new exFAT from its
  start, so the copies end before the bundle. `D60firstboot` checks it against the drive it has made.
- **What the system knows.** `/usr/share/thimsy/card-layout` gets `bundle.start=` (a sector of the disk),
  `bundle.size=` (bytes, header included), `bundle.copy=` (bytes the copies take, each rounded up as above)
  and `bundle.id=`. A bundle with another id is not touched.

**Writing the raw image over a used card therefore erases its games** (before, it kept them). The PC
installer still keeps them: it does not write past the reserved part of such a card (7).

## 3. The build (BUILD)

### 3.1 Where the split happens

In the **hardware pack's tree** at image time, `10-erofs.sh`, on the unpacked root, after the GPU pack,
the modules and the family's overlay and before any device's root. No recipe, no Buildroot option and
nothing in a tier tree changes. The tier's `rootfs.erofs` stays complete; the tier role of `10-erofs.sh`
holds it against a slot only when the family's layout is a `test1g` one.

`linux/tools/program_pack.py split --root STAGE --table linux/tools/programs.json --definitions
STAGE/usr/share/thimsy/emulators --also TREE... --tier-build DIR --cache DIR --out CARDS/.programs` (the trees are
the Bluetooth pack, always, whichever devices are made, and Syncthing's) moves the
files out of the stage, writes the `.img` files to `CARDS/.programs/opt/<folder>/` and `programs.json` and
`programs.sha256` into both `CARDS/.programs/` and the stage. The version is what follows `<package>-` in the
tier tree's `build/` folder (first 10 characters of a git hash).

A layout named `*-1` is split, `*-test1g` is not. Both `card.conf` files name their `-1` layout from now on.

### 3.2 It stops the build when

- a glob matches nothing, matches outside `usr/`, or two entries match the same file;
- an ELF file or a `#!` script that stays needs something that left (the Python scripts of
  `libinput`, `libpsl` and `retroarch-cg2glsl`, which nothing calls, are in the table's `drop` list and are
  deleted);
- an ELF file of a program needs a library that is neither in the system nor in its own file or those of
  its `with` (`elf_deps.py`; a core is held against RetroArch's file as well);
- a definition's `argv[0]` or core is neither in the system nor in exactly one `provides`
  (`emulators_check.py STAGE --programs FILE`);
- a packed program, read back, differs from its tree, or its hash tree does not give `root`;
- Java would refuse a program's class archives (`classes`): `made-for` is no time and folder or names another folder,
  a jar in the packed file has another time, an archive was made with another size or time of a jar or another size of
  `runtime/lib/modules`, or a jar is there that it does not know or the other way round;
- the system is over nine tenths of its entry (as before).

It says, and goes on, which libraries moved, which are in more than one program and which nobody needs.

`readahead_list.py`, `gpu_check.py` and the size rules see the root after the split. The cache is keyed by
the digest of the tree's paths, modes, contents and pack options, and lives in the hardware tree's
`images/programs-cache`; entries not used by this run are deleted. `linux/build.sh` does not copy that folder out.

### 3.3 The card and the update file

- The bundle is made once per family, before the roots, since `card-layout` names it: `program_pack.py
  bundle --opt DIR --packins DIR --games-start MIB -o CARDS/.family/bundle.img --conf CARDS/.family/bundle.conf
  --guard CARDS/.family/guard.img`.
- `card_image.py cfg ... --bundle CARDS/.family/bundle.conf` adds the two raw parts and the new image size to
  the device's copy of `genimage.cfg`; the board's file does not change and still describes the table.
- `gpt_check.py --bundle CONF`: the image ends 1 MiB after the bundle, the guard and the header are there,
  the bundle is inside the image and outside every entry. Without `--bundle` its rules are as they were.
- `50-update-file.sh` passes `--programs CARDS/.programs` to `mkupdate.py whole` when the folder is there (6).

### 3.4 The kernel

`CONFIG_DM_VERITY=m`, for every board: `board/common/linux.d/programs.fragment`, pinned in
`kernel-critical.d/programs.conf`. Loop, device mapper, EROFS, overlayfs and SHA-256 are there. It is a
kernel option, which `tree_changes.py` does see (`board/*/linux.d` belongs to `linux`).

### 3.5 What the next build makes again

In the tier tree: `thimsy-session`, `thimsy-update`, `thimsy-nano` and what else has changed sources, by
itself. In the hardware tree: `linux` with its modules, by itself. In both, the images. Nothing has to be
cleaned by hand. **No option in `configs/fragments` changes**; a change there would not be taken up.

## 4. The session (SESSION)

### 4.1 `core/Programs.{h,cpp}` (pure) and `io/ProgramMounts.{h,cpp}`

The first reads the list and says which programs a command needs, the second makes and removes the mounts.
Both are also linked into the small tool in 4.4.

**Which programs.** All entries with a `provides` path equal to a word of the launch's `argv`; then their
`with`. When `retroarch` is among them and no `core`, all cores that are there as well (its own menu). A
command with none of them runs as today, with the plain system.

**The mounts**, made by the session before the fork, about four calls each:

1. Open the file under the boot card's games drive, following no link; regular, `size` as in the list.
2. A loop device, read-only, **direct I/O**, `LO_FLAGS_AUTOCLEAR` (`io/Loop.h`; read-only files get direct I/O
   through a new argument).
3. A device `thimsy-prog-<n>`, read-only, with the table of 1.2; `<n>` is never reused in a session. When the
   kernel does not know `verity`, or has no device mapper yet (its module otherwise comes with `D15swap`, after
   the menu), `modprobe dm_verity`, once, and again.
4. `fsopen("erofs")` ... `fsmount(MOUNT_ATTR_RDONLY|NOSUID|NODEV)`: a detached mount, attached nowhere in the
   session's namespace.
5. Remove the device with `DM_DEFERRED_REMOVE`, close the loop's descriptor. The session keeps the device's
   own descriptor (`/dev/dm-N`) until the launch is over.

From then on the kernel cleans up by itself, also when the session dies: the last mount and descriptor take
the device, and that takes the loop device. After a failure the descriptors are closed and nothing is left.

**In the child**, after `applyLaunchViews` and before it stops being root: a tmpfs on `/opt` (`size=64k,
mode=0755`, `nosuid,nodev,noexec`), each mount moved to `/opt/<id>`, `/opt` made read-only, then

```
overlay on /usr: ro,nosuid,nodev, lowerdir=/opt/<id>/usr[:/opt/<id>/usr ...]:/usr
```

`nosuid` takes nothing away: every launch has `no_new_privs`, and the browser's `bwrap` is not setuid.
All built-in paths of the programs stay valid.
What the session has mounted *below* `/usr` does not show through an overlay; so shaders are a layer too:
every entry of kind `data` whose file is there goes along with every launch that has a program. One that is
missing or does not mount is left out, and the launch goes on.

### 4.2 Covers

In each launch's own namespace, and Syncthing's, after its drives are attached: an empty read-only tmpfs over
`<drive>/Linux`, and an empty read-only file over `<drive>/Thimsy/PortMaster.img` (an older system's, until its
ports are moved), on every drive that has them. The child makes them itself; the session keeps no staged tree. Nano, File Transfer, USB and updates see
the real folder: it is the user's.

**Before each unmount of a drive the session takes its covers off again**, in the namespaces of the launches
that run, the parked ones and Syncthing, and puts them back when the drive stays. A launch's copy of a drive goes
with the session's unmount only when no other mount is on it: with a cover the unmount succeeds and the
copy stays, so "Safely Remove" would say yes while the card is still in use. **Right after each mount** it
puts them there too: a drive that comes while a game runs reaches the game without covers, for that moment.

### 4.3 The Programs module, `modules/Programs.{h,cpp}`

Starts its work at the menu, never before. It writes `/run/thimsy/programs.json` (root's, 0644, replaced
whole) and then raises `sys.thimsy.programs.rev`:

```json
{"format": 1, "state": "ready", "drive": "/storage/1A2B-3C4D",
 "programs": {"ppsspp": "ok", "core-mgba": "missing", "scummvm": "other", "flycast": "damaged"}}
```

| `state` | When |
|---|---|
| `preparing` | `D60firstboot` is still at work, or the drive is being checked |
| `nodrive` | The boot card's games drive is not mounted |
| `none` | It is, and has not one of the listed files |
| `ready` | It has at least one |

| Program | When |
|---|---|
| `ok` | The file is there with its size. **Only names and sizes are looked at**; the content is checked as it is read |
| `missing` | Neither it nor another file of this id is there |
| `other` | A file of this id with another hash is there: another version's |
| `damaged` | The size is wrong, or a launch found a bad block. Kept until the file's size or time changes |

It looks again when drives change, when `D60firstboot` ends, after `programs:*`, after an update's settle or
commit, and after a launch that failed. A timer runs only while `D60firstboot` is at work, every 5 s: it may
end without a new drive, long after the session stopped waiting for the services. In the other states
`programs` is `{}`.

**Requests** (`core/Requests.h`'s verb table):

| Verb | Does |
|---|---|
| `programs:look` | Looks again |
| `programs:remove:<group>` | Deletes every listed file of the group, and other versions'. `error:busy` while a launch has it mounted, or while an update or `programs:get` runs |
| `programs:get:<group>` or `programs:get:*` | Runs `thimsy-update programs` (6.5) with the file named in `/run/thimsy/update/programs-source`. `error:busy` while it or an update runs |

**Safely Remove.** `releaseDrive`: while a launch has a program of this drive mounted, refused with
"A program on this card is running. Close it and try again." (the loop device holds the drive). Otherwise the
shaders (4.5) are unmounted first.

### 4.4 A launch's errors, and the tool

Before Nano is asked to go, `prepareLaunch` holds the needed programs against the last look and answers
`error:program:<why>:<id>`, so Nano is still up to say it. `<why>` is `missing`, `other`, `damaged`,
`nodrive` or `preparing`. What fails later (a mount, or a bad block found when the launch has ended: the
device's status line says `C`) becomes the notice `launch_failed` with the argument
`program:<why>:<id>`. A failure of the kernel's own (no loop device, no verity) is `program:failed:<id>`.

`/usr/libexec/thimsy/program run <id> -- COMMAND...`: root only; the same mounts in a namespace of its own,
then the command, with its exit code; 125 when the program is not there. `D61ports` runs PortMaster's
`seed.py` through it, once the look of 4.3 says `ready` or `none`: before that the tool finds no drive and
answers 125, and the game would wait for the next start. Without a list it runs the command as it is.

### 4.5 Shaders for Nano

When the drive is ready, after the menu, the module mounts `retroarch-shaders` as in 4.1, and binds its
`usr/share/retroarch/shaders` read-only, `nosuid,nodev,noexec`, over the system's empty folder of that name.
Nano and the shader compiler find the presets where they were. Without the drive the folder is empty and
the built-in shaders (`usr/share/thimsy`) go on working. A shader in use that is not to be found must not
clear the user's setting.

### 4.6 The folders

Once the drive is ready and writable, and `Linux/README.txt` is missing: the folders of 1.1, the `.nomedia`
files and last the README, from `/usr/share/thimsy/linux-folder/README.txt`. This holds for every drive the
card boots with, an adopted one too. It never deletes and never replaces.

## 5. The first start (`D60firstboot`, SESSION)

With a list in the system, `format_and_retype` replaces `seed_packins` by `seed_bundle`:

1. `mkfs.exfat`, mount at `$SEED` (as now).
2. The header at `bundle.start` must have the system's `bundle.id`. The heap offset of the new drive (boot
   sector, byte 88) plus `bundle.copy` must end before `bundle.start`. If not: no copy, step 7.
3. "Copying the programs and games." `dd bs=1M skip=... count=... | tar -x -o -f - -C $SEED`, at the lowest
   priority, with the percent as further setup lines at each 10 %: `10 %`, `20 %` and so on, the
   number and a percent sign alone, which needs no translation.
4. `sync`, unmount, mount again, so what follows comes from the card. Not read-only: step 5 may delete.
5. Each file of `programs.sha256` in `Linux/opt` with `sha256sum -c`. Wrong or missing files: once more **from
   1**, on a new exFAT, since over the first copy the files would lie behind it and could reach the bundle; what
   is wrong after that is deleted, and the drive is used without it.
6. Unmount.
7. Retype the entry, Nano's index and the rest, as now.

A power cut before 7 leaves the entry reserved, and the next start does all of it again: the bundle lies
behind the copies and was only read. `mkfs.exfat` discards nothing and writes only up to the root folder's
cluster (exfatprogs 1.2.9). `rcK` ends the copy (CU-SHUTDOWN-7): `D60firstboot stop` makes `/run/thimsy/boot/firstboot.stop`,
which the copy looks for before each 8 MiB; everything keeps ignoring TERM, so an `sfdisk` write is never cut.
**An adopted library** (exFAT, FAT or ext4) is never formatted and nothing is copied: the drive is used at
once, the module says `none`, and Nano offers "Get back". The free games it lacks do not come: they are in the
bundle only, and Nano, which has their index, leaves them out (CU-PACKINS-KEPT-4). `thimsy-update`'s `firstStartDone` does not change.

`D61ports`, `D60firstboot` and `lib.sh` read the switch as `[ -f "$R/usr/share/thimsy/programs.json" ]`.

## 6. Updates (UPDATE)

### 6.1 The file

`format=2` with, for a release that has a list:

| Manifest key | Value |
|---|---|
| `needs` | `programs`. An updater without this chapter refuses the file with "needs a newer system" |
| `programs.sha256`, `programs.size` | of the member `programs.json` |

Members: `manifest`, `programs.json` (the new system's list, byte for byte), `root.map`, `boot.img`,
`root.blocks`, then `programs/<folder>/<file>`. A whole file has every program; a step those whose `file` is
not in the old release's list. `mkupdate.py read` checks each member against the list, and that the list is
the one inside the new root when it is given the root. `release_update.py make` prints the programs a step
carries with their sizes, and **asks for `--all-programs-changed` when every one of them changed**: that is a
build whose output depends on the date or the commit, not a release.

A step whose programs changed and whose system did not is an ordinary step with a few blocks (the list is in
the system). There is no update without a restart.

### 6.2 Which programs an update installs

For each entry of the new list, on the boot card's games drive:

1. the new file is there with its size: nothing to do;
2. the running system's list has this id and its file is **not** there: the user removed it. Not installed;
3. otherwise (its old file is there, or the id is new): installed from the update file, or from the first of
   the steps it is made of that has it. When none has it, it is left out and logged.

A program that cannot be had never stops an update; a full drive does, as for the system itself.

### 6.3 `apply`

After "check" and before `system.bak`: `space` counts the programs of case 3, each rounded up to the drive's
cluster, plus the system's two files and 16 MiB. After `system.new` and before the new boot half: each is
written as `<file>.part` beside its place, flushed, its SHA-256 compared (`damaged`), read back
(`readback`), renamed, the folder flushed. The old files stay. Before the first of them
`Linux/var/update/programs.folders` gets the folders of both lists, one a line: after a program left the list,
or a new one was rolled back, the running system's list no longer says where its file lies. The record comes
last, as now. `progress` counts these bytes too. A failure deletes the new files. The start system does not
touch programs and skips members it does not know; it reads the manifest with the same code, so it knows the
word `programs` as well.

### 6.4 `commit` and `settle`

Both end with deleting what the **running** system's list does not name, by the rule of 1.1, `.part` files
included, and then `programs.folders`. (When somebody deleted that file meanwhile, the file of a program that
left the list, in a folder of its own, stays.) So after a kept update the old programs go, and after a
roll-back the new ones. `settle` does so only when the record is idle or when it ends an update. Without the
games drive the mark in the record stays and settle runs again (exit code 3), as for the two system files.
Until then both versions are there and both systems start their own.

### 6.5 `thimsy-update programs <file> <group|*>`

Gets programs back: copies, as in 6.3, each file of the group that the running system's list names and the
drive does not have, or whose SHA-256 is not the list's (it reads the files that are there), from any update
file for this device that holds a member of that name. No restart, no record. It writes `sys.thimsy.programs.state`: `copying:<percent>`, `done`, or `failed:<reason>` with
`nofile`, `format`, `device`, `version` (the file has none of them, or not all: those it has are copied), `damaged`, `space:<MB>:<MB>`, `nodrive`,
`busy`, `io`. A damaged or other-version file of the same id is deleted once the new one is in place.

## 7. Nano and the installer (NANO)

### 7.1 Whether a program is there

`nano/platform/linux/Programs.{h,cpp}` reads the list once and `/run/thimsy/programs.json` when its `rev`
changes, never in a frame. A definition or core whose path a `provides` names **counts as installed**, but
for one case: the state is `ready` and the program is `missing`. So a drive that is late, away or empty
changes nobody's chosen emulator, defaults or playlists; a program the user removed leaves the lists. A path
in no `provides` is looked for in the file system, as now. This holds in `Emulators.cpp`, for cores, for the
browser list, romseed, the BIOS installer, `Launcher.h`'s own checks and `seedlessDataDirFor`. The shared
`emudefs::installed` gets no Linux rule; the Linux half asks `Programs` first.

### 7.2 Texts

English literals in all languages, as every other. `%1$s` is the program's `name`.

| When | Text |
|---|---|
| `missing` | `%1$s is not on this card. You can get it back in Settings > Programs.` |
| `other` | `%1$s on this card belongs to another version of Thimsy. You can get the right one in Settings > Programs.` |
| `damaged` | `The file of %1$s is damaged. You can get it back in Settings > Programs.` |
| `nodrive` | `%1$s is on the games drive, which is not ready.` |
| `preparing` | `The games drive is still being prepared. Try again in a few minutes.` |
| `failed` | `The game did not start` (as today) |
| state `none`, once per start | `There are no programs on this card yet. Copy the file %1$s to the card, then choose Settings > Programs > Get All Back.` (`thimsy-linux-<version>-full-<device>.update.tar`) |
| Safely Remove | `A program on this card is running. Close it and try again.` |
| Remove, asked first | `Remove %1$s? Your games, saves and settings stay.` |
| Get back, no file found | `Copy the file %1$s to the card, then try again.` |
| Getting back | `Copying %1$s` with the percent; then `%1$s is installed.` |
| `failed:version` | `This update file does not have the programs of the version you are using.` |
| other failures | the sentences System Update has for the same reasons |
| `error:busy` to Get Back | `Programs or an update are being copied. Try again when that is done.` |
| `error:busy` to Remove | as Safely Remove |
| Remove refused for another reason | `%1$s could not be removed.` |
| Get Back without an answer, or a reason not known | `The programs could not be copied. Restart the system and try again.` |
| Get All Back, nothing missing or after it | `All programs are installed.` |

The launcher itself refuses `missing`, `other` and `damaged` before it asks the session. `nodrive` and
`preparing` it leaves to the session: they may have passed by the time it is asked. That the notice of state
`none` was shown is noted in `/run/thimsy/update/programs-noticed`, so a Nano that starts again does not
repeat it.

### 7.3 Settings > Programs

Shown when the list is there. One row per `group`: name, version, and its size, or `Not installed`,
`Damaged`, `Other version`, or `Not complete` when only some files of the group are there. On it: Remove, or
Get Back. The last row is Get All Back. The file is looked for where System Update looks (`update.md`,
Browse), and only one for this device with `needs=programs` counts: the whole file of the running version if
there is one, else the newest. Its path, size and time go to `/run/thimsy/update/programs-source` in the
form of `source` there. Copying shows as a percentage on the row; the menu can be left meanwhile. All of it
can be reached with the D-pad, and only player 1 uses it.

### 7.4 Scans

Pictures, music, videos and games: `Linux/opt`, `Linux/usr`, `Linux/etc` and `Linux/var` at the top of a drive
are passed by, the comparison ignoring case; `Linux/home` is not. One shared rule for Android and Linux, with
a unit test. Android changes in nothing else. Where the system has a list of programs, Syncthing does not offer
`Linux` as a folder to sync. File Explorer shows everything.

### 7.5 The installer

The engine (UPDATE) writes a **new** card whole. On a card whose library it keeps, it writes up to the end of
the table's 1 MiB tail and neither guard nor bundle, and its result says `"programs": "missing"`. A drive whose
first start was cut (an exFAT under an entry 6 that is still Linux reserved) is no library: such a card is
written whole. An image without the guard's text is written as before. `preflight` allows an image that runs into the games area only
when the guard is there. The texts (NANO): with `missing`, that the whole update file has to be copied to the
card and Settings > Programs > Get All Back chosen; wherever a raw image is offered, `Writing the image with
another program erases the games on the card. Only this installer keeps them.` Copying the programs with the
PC is in TODO.md.

## 8. The order

| Moment | What happens to programs |
|---|---|
| Boot to menu | Nothing |
| After the menu | The drive is checked and mounted, `D60firstboot` on a new card; the module looks; shaders are mounted; `settle` or `commit`; the folders of 4.6 |
| A launch | Check against the last look, Nano goes, the mounts, fork, `/opt` and `/usr`, the program |
| The launch ends | The kernel removes mount, device and loop; the session reads the device's status first |
| An update | New files beside the old, restart, trial, then the ones not in use are deleted |

## 9. Who owns which file

| Part | Files |
|---|---|
| BUILD | `linux/tools/{program_pack.py,programs.json,card_image.py,gpt_check.py}`, `post-image.d/**`, `card.conf`, kernel fragments, `linux/build.sh`, `linux-folder/README.txt`, their tests in `linux/tests` |
| SESSION | `linux/src/thimsy-session/**`, the init scripts, `linux/tests/test_rcs.py` and `test_launch_views.py`, `linux/docs/{session,init}.md` |
| UPDATE | `linux/src/thimsy-update/**` (`mkupdate.py` too), `linux/tools/release_update.py`, `50-update-file.sh`'s arguments, `installer/engine/**`, `linux/docs/update.md`, `linux/tests/qemu/test_qemu_update.py` |
| NANO | `nano/**`, `tools/nano-tree`, `mods/emulators` (only if a definition needs it), the installer's texts |

A property, file or word that crosses two parts is in this document; a part that needs another one changes
this document in the same commit.

**Tests each part owes**, by case. BUILD: the same tree twice gives the same bytes; a changed date and commit
too; each stop of 3.2; the split with a Bluetooth pack that needs a library; guard, bundle and image size in
`gpt_check`; `test1g` unchanged. SESSION: which programs a command needs; each `why`; a mount that fails at
each call leaves nothing; the tool; the covers; `D60firstboot` cut at each step, with a bundle of another id,
with a wrong copy, and on an adopted library. UPDATE: 6.2's cases; power cuts with programs; a full drive; a
step made of two; get back. NANO: 7.1's table; the texts; the scan rule.

## 10. Not now

These keep today's behaviour and are in TODO.md: files that grow on the games drive, PortMaster's image among
them; an image file for what the browser stores; moving each program's settings and saves to `Linux/home`;
the user's own programs in `Linux/usr/local`; Syncthing as a program; system libraries without ICU; an update
of programs without a restart; the installer copying programs onto a kept library. On 128 MiB of settings
nothing needs a repair: the shares' spool keeps a quarter free and Virtual Memory's file is on the games
drive already.

## 11. Tried

2026-12-29, on a PC, in Linux 7.3.5 built as a user-mode program, with a 15 MB program file:

- the EROFS file with its hash tree on **exFAT**, through a read-only loop device with direct I/O (`dio` was
  1), dm-verity with the table above, mounted, a tmpfs on `/opt`, the overlay on `/usr`: a program and its
  library from the file ran; `/usr` was read-only; outside the launch nothing had changed;
- deferred removal and autoclear: when the launch ended, no device was left and the drive unmounted;
- one changed byte: the program got a read error, never wrong data, and the status line said `C`;
- the file deleted while in use, the drive then filled: the program still read the right bytes. A new file
  renamed over an open one left the open one whole;
- covers: with none, with one made by the launch, and with staged ones, the drive came free at the same
  moment, when the launch ended. That was with a program of the drive in use. Without one, the
  drive stayed in use behind a cover although the unmount had succeeded, hence 4.2's second paragraph;
- the session's own code (`linux/tests/qemu/programs_guest.py`, to be run again after changes): three programs
  mounted together, what the program sees and cannot write, a session killed while its program runs, Safely
  Remove beside a launch that has only covers, the shaders for Nano, the tool, wrong blocks in the data and in
  the superblock, a short and a missing file;
- packing twice gave the same bytes;
- splitting a development image of early December by this chapter's rules: no file that stays needed one that
  left. The sizes in 1.4 are from it, but for PortMaster's and the sums.

The same day, `program_pack.py` on the real release tier's root (nothing of it built again), with the build's own
erofs-utils and genimage:

- 40 programs; no file that stays needs one that left, `emulators_check.py` and `gpu_check.py` pass on the rest;
- a second run without the cache, on a copy with every date changed: all 40 files and the list the same bytes;
- the kernel's dm-verity (the same Linux 7.3.5) read every file of all 40 with the table of 1.2;
- the bundle of 662 MiB in an image genimage wrote (2.24 GiB, with dummies for the parts a build makes):
  `gpt_check.py --bundle` and `sfdisk --verify` pass, and `dd | tar` of the bundle gives files that fit `programs.sha256`.

Then the whole way once, on the same real programs, in that Linux with the release tree's system as its root,
`D60firstboot`, `thimsy-program` and `thimsy-update` as they are (the last two built for the PC):

- an image of 2.24 GiB on a card of 6 GiB: the first start made the drive and copied; it was killed at 30 %; the next
  start did it all again, and all 40 files fitted their sums. Partitions retyped, the index of the free games written;
- the image's first 809 MiB written over that card, as the PC installer does: the drive was taken over
  whole, with a file that lay on it, and nothing was formatted;
- its programs deleted: the tool said `missing` with 125. `thimsy-update programs FILE ppsspp`, then `'*'`,
  from a whole update file on the drive brought all 40 back;
- `seedlessds`, `retroarch` and mGBA's core, read in place under `/usr` through the mounts: the release tree's own bytes.
  Outside they were not there, `/usr` was read-only, and nothing was left mounted.

**Not tried:** any handheld; how long a launch takes there; SHA-256 at the RK3566's speed; the browser's
sandbox and Joey64's Java on the overlay; FAT32 and ext4 drives; copying the bundle from the card onto
itself.

If launches turn out clearly slower on a handheld, change this first: make the mounts while Nano is still
closing, in place of after it.
