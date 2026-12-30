# From GammaOS's tree to LineageOS

Owner, 2026-12-29: "The idea is to break our dependency on gamma os but still retain all of the
features. Another way to put it is to move our fork of gamma os onto the the newest version of
lineage OS and then be downstream of lineage os."

Today Thimsy OS for Android is one commit of GammaOS's source plus our patch. GammaOS's source is
LineageOS 21 with TrebleDroid's device support and GammaOS's own additions, all in one repository,
and it stopped following LineageOS in August 2025. This document says how we get the same system from
LineageOS itself, without losing a feature.

State: design. Nothing here has been compiled or started on a device. **The
version is decided: LineageOS 21.0 first, then 23.2** (owner, 2026-12-29; section 1 says why).
Evidence was read on 2026-12-29 from the projects' public repositories.

1. [Which LineageOS](#1-which-lineageos)
2. [What there is to carry over](#2-what-there-is-to-carry-over)
3. [Our patch by topic](#3-our-patch-by-topic)
4. [How the source is fetched and pinned](#4-how-the-source-is-fetched-and-pinned)
5. [Order of work](#5-order-of-work)
6. [Consoles that already run Thimsy OS](#6-consoles-that-already-run-thimsy-os)
7. [How it is tested](#7-how-it-is-tested)
8. [Risks](#8-risks)

## 1. Which LineageOS

"Newest" is not one thing here. A console runs our system on top of its maker's kernel and drivers,
which nobody but the maker can renew. So the question is which LineageOS still starts on them.

| | 21.0 (Android 14) | 22.2 (Android 15) | 23.2 (Android 16) | 24.0 (Android 17) |
|---|---|---|---|---|
| Security fixes | December 2026 | December 2026 | December 2026 | December 2026 |
| Last change to its list of sources | 2026-11-16 | 2026-11-02 | 2026-12-02 | 2026-12-27; 24.2 is in preparation |
| Phones LineageOS builds it for | none | 105 | 28 | 249 |
| Older kernels, at the start | no check | a warning below 4.19 | stops below 5.4; a warning below 5.10 | **stops below 5.10** |
| The RG Cube (5.4) | goes on | goes on | goes on, with a warning | **does not start** |
| TrebleDroid's device files, last change | 2025-07 | 2025-07 | 2026-10 | 2026-12 |
| TrebleDroid's changes to Android itself | published | published | published | **not published** |
| Pieces of our patch that don't fit (outside Nano) | 225 of 705 | 348 of 704 | 407 of 703 | 437 of 695 |
| Anyone seen running it on a T820 console | GammaOS and we do | no | no | no |

The kernel check is in `bpf/loader/NetBpfLoad.cpp` of `packages/modules/Connectivity`: 24.0 logs
"requires kernel 5.10" and returns an error, and Android does not start without that program. 23.2 has
the same line as a warning (LineageOS's commit `8e92e094e`). The bar keeps rising: 24.0 already names
5.15 for the next Android release, and 24.2 names 6.1 for mid 2027.

**What going round the check would really mean.** LineageOS 24 has a setting for it,
`ro.bpf.kver_override`. It is for phones whose kernel had the newer parts added by hand: it makes
Android believe the kernel is newer, and Android then loads small network programs that a real 5.4
kernel refuses. For the Cube we would instead remove the check, as LineageOS 23.2 does; the
programs' 5.4 versions are still in 24.0 and 24.2. That one line is not the whole of it. The one
public LineageOS 23.2 image for many devices (MisterZtr's) also had to change the network code that
gives up when a program is missing, a wait function that keeps the display service busy on kernels
below 5.11, the process groups, the file layer for apps, the graphics statistics and the
compatibility lists. On 24.0 nobody publishes these changes. We would make them, keep them, and
repeat the work each quarter, because Android itself no longer supports kernels below 5.10.

**The devices.** The Cube has 5.4. Consoles with 4.9 or 4.19 kernels stop at 23.2's check too; 22.2
warns, and only 21.0 has no such check. One version for all devices is therefore 21.0 today.

**Decided by the owner on 2026-12-29: LineageOS 21.0 first, then 23.2.** The reasons:

- It is a current LineageOS: it gets the same monthly security fixes as 24.0. What we run now stopped
  at June 2025.
- It is the same Android, so the best chance that people keep their games' data and settings. A
  console never goes back to an older Android without being erased.
- The device support is there and fits. GammaOS's tree is LineageOS 21 plus a public set of 260 patches (186 of
  them TrebleDroid's, collected by Andy Yan) plus GammaOS's own work. All but one, which is for an app we don't
  ship, also apply to today's LineageOS 21.0 without a change (text only, not compiled).
- It changes one thing at a time. If something breaks, it is the move and not a new Android.
- Everything the move needs (sections 3 to 5) is the same for 23.2, which is the newest version that
  lets the Cube's kernel through. That becomes the second step once 21.0 runs.
- 24 becomes sensible when TrebleDroid has published its Android 17 changes, or for a console whose
  maker ships a 5.10 kernel or newer.

Against it: LineageOS says nowhere how long it goes on with 21.0, TrebleDroid's and Andy Yan's
Android 14 changes are finished work that we would look after, and it is not the newest, which is what
the owner first asked for. So 21.0 is a step on the way: 23.2 follows once it runs.

## 2. What there is to carry over

GammaOS's tree was compared file by file with what it was made from: 1441 projects, 698 the same, 739
that differ in some file. Nearly all of those only leave out ignored files, have Windows line ends or
hold a stand-in for a large file. Real changes are in 116 projects, and the greater part of them is
TrebleDroid's, Andy Yan's, or simply an older LineageOS.

The complete list, one row per feature with its files, how it is carried over, today's test and the test
to add, is in six parts:

| Part | What is in it | Carried over: as is / reworked / ours / from its maker / LineageOS has it / dropped |
|---|---|---|
| [system-behaviour](lineage-base/system-behaviour.md) | keys, power, sleep, starting and freezing apps, notices, Settings pages | 69 / 21 / 9 / 0 / 3 / 7 |
| [screens](lineage-base/screens.md) | shaders, monitor and dock, two screens, the square panel, boot pictures | 14 / 26 / 30 / 1 / 3 / 5 |
| [controllers-sound](lineage-base/controllers-sound.md) | gammapad, controller order, rumble, stick lights, equalizer, Bluetooth | 28 / 10 / 23 / 5 / 2 / 4 |
| [storage-network](lineage-base/storage-network.md) | cards, file access, USB copying, shares, network bridge, access rules | 31 / 11 / 21 / 2 / 16 / 1 |
| [image](lineage-base/image.md) | what the image holds: apps, emulators, start-up scripts, default settings | 29 / 6 / 32 / 9 / 3 / 8 |
| [plumbing](lineage-base/plumbing.md) | what lets one image start on many devices; the parts of the system no other list has | 22 / 4 / 0 / 0 / 17 / 3 |
| Together | 475 rows (a few features are in two parts) | 193 / 78 / 115 / 17 / 44 / 28 |

*As is* keeps GammaOS's Apache-2.0 code with credit. The sound equalizer, gammapad (the controller service),
the app for shaders, the stick lights, the two-screen apps, network shares and Quick Resume's fast copies
are of this kind: programs of their own that build in any Android tree. *Ours* exists already in this
repository. *Reworked* is the real work: places inside Android's own files. The largest are

- the start of a small Android for Nano (`SystemServer.java`: about 120 services left out, some started late);
- the buttons (`PhoneWindowManager.java`), windows on two screens (`RootWindowContainer.java`, `DisplayContent.java`);
- the picture (SurfaceFlinger with shaders, monitor modes, the square panel);
- sound to a monitor (`AudioDeviceBroker.java`, `Threads.cpp`);
- file access for emulators (`MediaProvider.java`, today about 40 edits that one switch can replace);
- GammaOS's `init.rc`, whose services become a start-up file of ours.

**Dropped**, because nothing uses them: the Android TV version, GammaOS's updater and its server address, DraStic,
GammaBrowser, its root scripts, unused helper programs, and most of `names`.

**Ties that break without an error message.** Each part has its own list under "Traps"; these come first:

1. Nano itself is started by a line in SurfaceFlinger (`StartPropertySetThread.cpp`). Plain LineageOS shows no
   menu and no error. The same goes for controllers: gammapad starts only if the product sets
   `persist.gammaos.gamepad.enable=1`.
2. Nano speaks to Android through properties. About 20 rows of its menus only write one; if the reader was not
   carried over, the row does nothing.
3. `scripts/modlib.sh` knows the base by `/system/etc/gammaos/apps.list`. Without that file six mods skip
   silently and others take the old 1.2 path. Since this branch the build stops there instead.
4. GammaOS switches Android's access rules (SELinux) to "only warn" at every start, and Nano's card access,
   gammapad and setup have only ever been seen that way. The first builds keep it; strict rules are a
   task of its own.
5. The memory card has a fixed name in GammaOS (`/storage/00000000-...-000000000001`). Game lists, folder
   permissions and emulator settings hold it. Under LineageOS's own name everything would look deleted.
6. The stored form of network share passwords depends on the start of `/system/build.prop`. A new base
   changes that text, so the passwords must be stored anew at the update, or typed in again.
7. Google's ready-made modules (Bluetooth, network, media) in place of our own build of them would drop our
   changes without an error.
8. Many tests read the text of our patch. They have to be pointed at the new form in the same step.
9. Three things have to match in several places at once: the freezing of games (four places in Android), the
   group of the card's files (five), and the order in which the small Android starts its services.
10. Some device support is GammaOS's alone and in no public set: Bluetooth controllers on some chips
   (`le_impl.h`), the dark screen while charging, vendor start-up triggers, the fixed name of the card, the
   early picture and the shorter start. Without it everything compiles, and some devices fail.
11. The Cube's text size (192 dpi) is set only by a script of the maker's part that GammaOS's
   `customization.sh` starts. Without it a fresh install looks different, and an update test does not show it.

## 3. Our patch by topic

`patches/thimsy/` is one patch cut into parts by size. For the move each feature has to be taken
over, tested and, when LineageOS changes under it, mended by itself. `tools/patch-topics/topics.txt`
gives every change outside Nano one topic, down to the piece of a file:

| Topic | What it is | Files | Lines added | Pieces that don't fit LineageOS 21.0 | ... 23.2 |
|---|---|---|---|---|---|
| `no-drastic` | DraStic, its GammaOS front end and their start-up are out | 10 | 2 | 9 of 9 | 9 of 9 |
| `product` | what the image holds: app lists, start-up scripts, default settings, packages left out | 15 | 107 | 6 of 9, 3 files not there | 6 of 9, 3 files not there |
| `names` | Thimsy's name instead of GammaOS's in texts and pictures people see | 258 | 545 | 22 of 22, 3 files not there | 21 of 21, 4 files not there |
| `mtp` | copying files over USB: speed, dates, and a connection that lasts | 17 | 2125 | 0 of 60 | 5 of 60 |
| `files` | apps' access to files: folder grants, card folders of the emulators, downloads | 21 | 4643 | 17 of 94 | 28 of 94 |
| `power-boot` | power button and shutdown, waking on a plug, the charging screen, boot order, the log | 18 | 958 | 9 of 41 | 17 of 41 |
| `monitor` | a monitor on the dock: its mode, mirroring, native resolution, unplugging; the square panel | 50 | 4842 | 35 of 151, 1 files not there | 99 of 151, 1 files not there |
| `two-screens` | dual screen mode: which screen has the controller, moving apps, touch and keyboard | 29 | 4123 | 22 of 73 | 50 of 73 |
| `shaders` | screen shaders, the pixel grid, borders and scaling in the display service | 36 | 17737 | 15 of 45, 8 files not there | 36 of 45, 8 files not there |
| `audio` | the equalizer, sound to a monitor, silence for a frozen app | 13 | 1489 | 15 of 34 | 22 of 34 |
| `pads` | gammapad: controllers, player slots, triggers, rumble, browser and mouse modes | 43 | 11644 | –, 23 files not there | –, 23 files not there |
| `pad-order` | Android's own controller handling: slot numbers and key layouts | 6 | 433 | 1 of 12 | 7 of 12 |
| `pad-pages` | the controller pages in Settings and in the TV settings | 17 | 1670 | 0 of 9, 13 files not there | 0 of 9, 13 files not there |
| `bluetooth` | Bluetooth controllers: a faster link, pairing without Android's screens | 17 | 518 | 1 of 27, 1 files not there | 18 of 26, 2 files not there |
| `keys` | power, home, back and volume keys, hotkeys, hold to quit, two-finger tap | 4 | 4356 | 37 of 42 | 38 of 42 |
| `apps` | Nano as the home, and games behind its menu: starting, freezing, closing with their saves | 18 | 2149 | 27 of 44, 1 files not there | 34 of 44, 1 files not there |
| `prompts` | Android's questions and notices drawn by Nano | 13 | 2007 | 2 of 19 | 4 of 19 |
| `keyboard` | Nano's on-screen keyboard for apps | 5 | 648 | – | – |
| `network` | network shares and Wi-Fi commands for Nano | 7 | 331 | –, 5 files not there | –, 5 files not there |
| `access` | the access rules (SELinux) the topics above need | 14 | 104 | 7 of 14, 2 files not there | 13 of 14, 2 files not there |
| `nano` | Nano, the home menu: its own folder | 1379 | 408092 | – | – |

The last two columns are text only: `git apply` on LineageOS's files, nothing compiled. "Files not there" are
GammaOS's own, which move with our changes in them. Pieces of `names` and `no-drastic` that don't fit are no
work: they take out GammaOS's name and DraStic, which LineageOS never had. New files of ours always fit and
are not counted.

- `python tools/patch-topics/patch_topics.py list` prints this table from the patch, `show TOPIC` one
  topic, `export DIR` a patch for each.
- The stored patch stays as it is, byte for byte, and so does the image built from it.
  `tests/unit/test_patch_topics.py` fails when a change has no topic, when a rule fits nothing any
  more, or when the topics applied one after another don't give what the whole patch gives.
- The topics are in the order they apply in: a file that several topics change can be taken topic by topic.
  A topic is not always complete without another; section 2 names those ties.
- At the move the topics become the stored form: `patches/thimsy/<topic>.patch`.

## 4. How the source is fetched and pinned

Four layers, each pinned, none taken from GammaOS:

| Layer | Where from | Pinned by |
|---|---|---|
| LineageOS | `repo` with LineageOS's manifest, branch `lineage-21.0`, only the newest commit of each project | `base/lineage.xml`: LineageOS's list with every project at a full commit id (`repo manifest -r`) |
| Device support | TrebleDroid's `device_phh_treble`, `vendor_interfaces`, `treble_app`, `vendor_hardware_overlay` | `base/local.xml`, full commit ids |
| Changes to Android for many devices | the 260 patches of Andy Yan's `lineage_patches_unified`, branch `lineage-21-td`, commit `b0d95291662e6707af8bcc24458d98f6a6aa33da` | copied into `base/patches/<maker>/<project>/`, authors and licence kept, with the commit they came from. Copied because they are finished work that may disappear |
| Ours | `patches/thimsy/` | this repository |

- The order is: LineageOS, the public patches, GammaOS's own changes that we keep, ours. GammaOS made its
  changes on top of the public ones. Only four pieces of our patch touch a line of the public set.
- The public list of sources can't be used as it is: it names branches, and two of them no longer exist.
- `base/local.xml` also leaves out what we never build: Google's apps, Mac tools, other makers'
  device files. GammaOS's one repository needs about 120 GB on disk and 150 GB for the build; expect
  the same order of size.
- `scripts/aosp/system.sh` keeps its promise: before every build the tree is exactly the pinned
  commits plus the patches, and an edit made by hand in it is undone. `scripts/aosp/sync_patch.py`
  has to learn that the tree is many repositories.
- **Taking LineageOS's monthly fixes** is a small change of its own: move `base/lineage.xml` to the
  newest commits, fetch only the files the patches touch, try every patch on them, and list what no
  longer fits. `python tools/patch-topics/fit.py lineage-21.0` does this today, in about a minute, and
  compiles nothing; it made the last columns of section 3. Mend, build, test, commit the new list.
- Programs and apps come from their makers with a version and a sha256, as `mods/` does today.

## 5. Order of work

Each step ends in something that can be tested alone, and the next one starts from a system that works.

**A. On today's build.** Useful for either version; ordinary updates for users.

1. *Done:* our patch split by topic, checked by a test (section 3), and `fit.py`, which tries it on any LineageOS.
2. *Done:* Flycast, PPSSPP and Aurora Store start with our own or their makers' settings.
3. *Done:* pictures, sounds and fonts nothing opens are out of both images; so are two unused programs and
   what GammaOS's own console had left in the RetroArch pack.
4. *Done:* Syncthing comes from its maker, in one version for Android and Linux.
5. *Done:* the build stops on a system the mods don't know.
6. *Done:* the free pictures that only passed through GammaOS (1,063 files, 9.4 MB: RetroArch's, ES-DE's,
   Font Awesome's, Daijishou's) are kept in this repository. No image changes.
7. fake08, the PICO-8 core, built from its source at the commit Linux builds, with Linux's patch
   (`linux/gpl/patches/libretro-fake08`), so that a card's PICO-8 save states work on both systems. It is the
   last RetroArch core that comes from GammaOS. The built file has to be published where the build can fetch
   it; one PICO-8 game on a device. PICO-8 states a Cube made before do not load in the new core as they
   are (CU-PICO8-STATES).
8. The RetroArch pack made by us from the app's own files, our cores and our settings. No Android
   compile; needs a wide test on a device, because every core and controller profile is in it.
9. With the next Android compile: our own menu sounds for the Minima theme; the parts of GammaOS's
   first-start scripts nothing uses; the Cube's text size set by us.
10. *The owner decides:* what Settings > System Update does. Today it finds only GammaOS's own update files,
    because Thimsy OS has none. With the row hidden, GammaOS's updater and `xz` can go.
11. *The owner decides:* the N64 app (M64Plus), Magisk, and GammaOS's additions in the Cube's vendor part.
    The RetroArch pack, M64Plus and Magisk exist only in GammaOS's tree: a copy with its checksum
    is needed before that tree is given up.

**B. Does plain LineageOS run on the console?** Needs the owner's yes for each part.

1. Andy Yan's ready-made LineageOS 21 image (1.1 GB) in place of the system on **one named Cube, which
   is erased**. No compile. Passes when it starts three times and picture, touch, sound, Wi-Fi,
   Bluetooth, sleep and charging work. For 23.2 the same can be done with MisterZtr's image.
2. Fetch and pin the source (over 100 GB), write `base/`.
3. Compile it without a line of ours, and start it on that Cube. From here on every difference is ours.

**C. Features, a group at a time**, each group one build on the Cube, tested before the next:

1. `product`, `access`, `no-drastic`: what the image holds, first start, our scripts instead of GammaOS's.
2. `nano`, `keys`, `power-boot`: the home menu, buttons, sleep, charging. From here it can be used.
3. `pads`, `pad-order`, `pad-pages`, `bluetooth`: controllers. The pad service is a program of its
   own and moves nearly as is.
4. `files`, `mtp`, `network`: cards, copying over USB, shares.
5. `apps`, `prompts`, `keyboard`: games behind the menu, Android's questions, typing.
6. `audio`: equalizer, sound to a monitor.
7. `shaders`: its own files move as they are, the display service around them is new work.
8. `monitor`, then `two-screens`: the hardest, because Android's window code changed most there.
9. `names`: Thimsy's name in the texts, last, because it touches many files and no behaviour.

**D. To users.** An update over a real installation (section 6), a test round, a release. The old build
stays available until then. After it, `scripts/aosp/system.sh` no longer names GammaOS's repository.

## 6. Consoles that already run Thimsy OS

With 21.0 it is meant to be a normal update, and that has never been tried. The first builds therefore go
to consoles that are erased for it; an update over a real installation comes in step D.

- **Apps and their data** can stay. Android keeps an app's data only if the system is signed with the
  same key. Both trees use Android's public test keys, and none of the key files differ. A system
  built with LineageOS's or our own private keys would lose the data, so the keys stay until there
  is a tested way to change them.
- **Settings** can stay: the names `persist.gammaos.*` are kept.
- **No way back without erasing.** The security date goes from June 2025 to the current month, and the
  console's key store may refuse an older system after that. Whoever wants to return needs a full
  install. The release notes have to say so, and the installer should offer to copy saves off first.
- **The memory card** must keep its fixed name (section 2), or every game list and folder permission points nowhere.
- **Network share passwords** are stored anew by the update, or have to be typed in again.
- **Android's list of installed apps** is remembered between starts and is not checked again under Nano. The
  new system must carry a new build name, so that Android throws the old list away.
- **What the first start changes** must run once more or be skipped on purpose: every setup step gets
  a test on an installation that already has it.
- With 22.2 or newer the same holds on paper, with more to convert at the first start.

## 7. How it is tested

- **Without a compile:** every patch fits the pinned commits; the topics give the whole patch; each
  feature of section 2 has a test that names it. The tests that look for our changes in GammaOS's
  files (`tests/e2e/test_nano_patch.py`, `scripts/make_test_aosp_tree.py`) get LineageOS's.
- **Android's own tests** for the services we change, built with the image.
- **On the Cube,** the list for each group of section 5, from `docs/device-checks.md`: first start,
  ten sleeps, three games of different emulators, a monitor plugged in and out, two controllers,
  copying a large file.
- **Same behaviour on Linux:** a feature both images have is tested by one test for both (`tests/images.txt`
  marks the exceptions). Where section 2 says a Linux version exists, the Android side should use
  the same code, not a second one.

## 8. Risks

| Risk | What we do |
|---|---|
| Plain LineageOS does not start on the Cube's drivers | B1 finds out for the price of one evening, before the work |
| A GammaOS change nobody noticed gets lost | the comparison above lists every changed file; section 2 has a row for each |
| Our changes to windows, screens and start-up don't fit | moved last, one topic at a time; GammaOS's files stay readable next to LineageOS's |
| People lose data at the update | tried on a copy of a real installation first; saves copied off by the installer |
| LineageOS stops 21.0 | the topics and the monthly check are what a move to 23.2 needs as well |
| GammaOS's own device support is overlooked, because it breaks only some chips | listed one by one in [plumbing](lineage-base/plumbing.md); each is a patch of its own with GammaOS's credit |
| TrebleDroid's Android 14 work is finished and unmaintained | copied into our repository and kept by us; it changes files LineageOS 21 rarely touches |
| The public test keys | known and unchanged by the move. Anyone can sign an app as part of the system with them; changing keys is a task of its own |
| Time | the last full compile took 5 hours 44 minutes; C is large, and each group needs one or two of them |

If B fails and the cause can't be found, the way out is to stay on GammaOS's tree and merge LineageOS
21's fixes into it ourselves. Everything in A stays useful then too.
