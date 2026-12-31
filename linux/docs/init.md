# Init: from BusyBox init to Nano, and the first boot

The Linux image's init: BusyBox init, a short synchronous `rcS`, Nano, then
everything else in the background. Design: `docs/linux/IMPLEMENTATION.md`
sections E.5 and E.6 and B.5 (Paths, Raw block devices); decisions I39, I40,
I44. This page describes what was built (step G2e) and where it refines the
design.

## Files

```
linux/board/common/rootfs-overlay/
  etc/inittab                      BusyBox init's table
  etc/init.d/rcS                   sysinit: runs S[0-9][0-9]* in order
  etc/init.d/S00base               mounts, a charger's power-on, the boot disk, /storage, the
                                   firmware pack, a pending factory reset, the first-boot tree
  etc/init.d/S01padd               thimsy-padd in the background
  etc/init.d/S02props              thimsy-prop boot, then the device family
  etc/init.d/S03modules            the modules the start needs (the GPU's in the background), the boot hook
  etc/init.d/S04board              the board check: the card starts only on its own device
  etc/init.d/rcD                   the deferred runner: D[0-9][0-9]* start, in order
  etc/init.d/deferred/D05family    the family's hook, first of the deferred scripts
  etc/init.d/deferred/D10cards     coldplug: re-send "add" for block devices
  etc/init.d/deferred/D12drivers   after the menu: the touchscreen's, Wi-Fi's and Bluetooth's modules,
                                   in the background and in one order
  etc/init.d/deferred/D15swap      compressed memory (session.md, "Compressed memory and the swap file")
  etc/init.d/deferred/D20sound     alsactl restore (and store on stop)
  etc/init.d/deferred/D30net       loopback, host name, Wi-Fi if it was on
  etc/init.d/deferred/D35bluetooth D-Bus, bluetoothd and Bluetooth audio, if the device has
                                   Bluetooth and it was on
                                   (only in the roots of devices with Bluetooth, decision OA-15)
  etc/init.d/deferred/D40time      BusyBox ntpd; "sync" for Date & Time's Sync Now
  etc/init.d/deferred/D50ssh       SSH: tcpsvd and dropbear (dev images; release: opt-in)
  etc/init.d/deferred/D60firstboot the games partition on the boot disk
  etc/init.d/deferred/D61ports     the ports' image, PortMaster's game and its files, before the first port
  etc/init.d/deferred/D62fwcheck   checks the firmware pack's files once per pack
  etc/init.d/rcK                   shutdown
  etc/thimsy/init.conf             tunables (shell assignments)
  usr/share/thimsy/init/lib.sh     the library every script sources
  usr/libexec/thimsy/ssh-gate      D50ssh's local-network check, per connection
  usr/sbin/thimsy-ssh-passwd       sets root's SSH password (its hash)
  usr/share/thimsy/net/wpa-action  wpa_cli's action script: a network's settings at each connection
  usr/share/thimsy/net/wired-action  thimsy-session's: a USB Ethernet adapter's link and DHCP
  usr/share/thimsy/net/udhcpc.script  udhcpc's script: address, route, DNS (manual DNS kept), MTU
  usr/share/thimsy/net/net.sh      what these three share: addresses and routes, the network in use,
                                   its DNS and proxy
linux/board/rk3566/common/
  rootfs-overlay/usr/share/thimsy/family/rk3566/hook
  README.md                        governors, sleep, ALSA notes
linux/board/common/post-build.sh   runner: post-build.d/* by name (common and --family=)
linux/board/common/post-image.sh   runner: post-image.d/* likewise (parts are G8's)
linux/board/common/post-build.d/20-build-props.sh  /usr/share/thimsy/build.props, /etc/os-release
linux/board/common/post-build.d/30-permissions.sh  /init, modes, mount points, links, dev getty
linux/board/common/post-build.d/35-no-build-files.sh  fails when files of the build are in the root
linux/board/common/post-build.d/36-busybox-applets.sh  fails when BusyBox has a tool of another package
linux/tools/check_rcs.py           static checks
linux/tests/test_rcs.py            static and fake-root tests (rcs_fake_tool.py: the fakes)
```

## Boot sequence

```
kernel (mounts devtmpfs) -> /init, a link to busybox init
  ::sysinit:   rcS -> S00base, S01padd, S02props, S03modules, S04board  (synchronous)
  ::respawn:   /usr/libexec/thimsy/session  (thimsy-session: starts Nano at once, or first the
               charge screen when a charger switched the device on)
               ... Nano sets sys.thimsy.nano.first_frame=1 (its splash is on the panel) ...
               session runs "rcD start" in the background:
               D05family, D10cards, D20sound
               ... Nano sets sys.thimsy.nano.menu_shown=1 (its menu is on the panel) ...
               the boot screen ends; the session ends the full CPU clock;
               rcD goes on half a second later: D12drivers, D15swap, D30net, D35bluetooth, D40time, D50ssh,
               D60firstboot, D61ports, D62fwcheck
               ... 10 s after the last of them the session commits an update on trial ...
  ::shutdown:  rcK
```

S00base also sets the kernel's write buffer before the data partition is
mounted: `vm.dirty_bytes` 33554432 and `vm.dirty_background_bytes` 16777216,
nano-144's boot values (`mtp_plan.md` 4.8, wbuf-6; DECISIONS.md CU-W40-D8-5).
The Nano that holds the USB-C lock scales it while something is written. A
kernel without the files is a warning.

S00base also gives `/run/thimsy` to group `nano` for the non-root Nano (OA-27;
`nonroot_nano_plan.md` 4.2, L1; W40-D14a): `/run/thimsy` root:nano 1775 (Nano's
user binds the stage's and the overlay's sockets there; the sticky bit keeps it
from removing or renaming root's files), the store's run dir
`/run/thimsy/props` root:nano 2770 (new keys take the group; `ro/` stays root
0755) and the updater's `/run/thimsy/update` nano's, 0700. It sets
`fs.protected_regular` and `fs.protected_fifos` to 2, so root's `O_CREAT` in a
group-writable sticky folder never opens a file or FIFO nano made there first,
and `fs.protected_symlinks` and `fs.protected_hardlinks` to 1 (the kernel's
default is 0, and the image has no `sysctl.conf`). Beside them it sets
`kernel.io_uring_disabled` to 1: io_uring is refused to every program without
`CAP_SYS_ADMIN` (CU-KERNEL-CLEAN-2).

Neither switch keeps root from following a link nano planted in `/run/thimsy`
or in the config folder: `protected_symlinks` covers only a sticky folder that
anyone may write (`/tmp`, `/dev/shm`). So the rule for root's scripts is: a
name root writes through after Nano runs is made as root's before anything
runs as nano, or is in a folder only root may write, and is used only while it
is root's own and no link. S00base makes `/run/thimsy/net` (D30net's and
wpa-action's lock, `active` and `mtu.<if>`; each network's name servers,
`resolv.wifi` and `resolv.ethN`; `nolease.<if>` while no DHCP server answers; and
`publish.lock`), `/run/thimsy/ssh` (0700: D50ssh's
shadow file, which it binds over `/etc/shadow`), `/tmp/dbus` (D35bluetooth's
bus), D50ssh's lock file, and the file `/etc/resolv.conf` links
to (net.sh writes the name servers of the network in use through the link).
`/etc/resolv.conf` links to `/run/resolv.conf`, not into `/tmp` as Buildroot has it: a launched game or
app has a `/tmp` of its own (ROOT-ORDERS-2). `/run/thimsy/game` (0755) is root's, the settings a game
reads (ROOT-ORDERS-3), and `/run/thimsy/osk` is `nano:library` 2770 (ROOT-ORDERS-4).
`/run/thimsy/log` stays root's, 0755; the four logs Nano's user opens by name
(`nano.log`, and the stage's `game.log`, `overlay.log` and `rescue.log`) live
in `log/nano`, a folder of nano's own (0700), so Nano's ring can rename and
keep the older half as `nano.log.1`. S00base makes only the folder; the
files are thimsy-session's to make and give on a descriptor (`giveFileIn`:
no link, no second name), never a shell chown by name in nano's folder,
where a planted hard link to a root file would be handed to nano. Root and
the stage open them there only without following a link and without waiting
on a FIFO, and the session drops a planted name and remakes the log. The rest
of root's names are covered since CU-REVIEW-48: D60firstboot's lock, probe and
seed names are in `/run/thimsy/boot`, root's own folder; D20sound's mixer state and D62fwcheck's temporary file and key
are in the config folder's `root/`; `firmware-check`, D62fwcheck's result,
stays in the config folder, made as root's by `config_names` before Nano runs
(below); and D15swap publishes its run keys through `thimsy-prop`. thimsy-swap's names are in
`/run/thimsy-swap`, a root's 0700 folder outside `/run/thimsy`.

Root never creates a file in `log/nano`: the two logs it opens there for a
child it starts (Nano's `nano.log`, the direct path's `game.log`) are given
again just before each such start, and that open has no `O_CREAT`, so a name
nano removed in between gives `/dev/null` (`session.md`, step 3).

`rcS` writes `thimsy: rcS done` to `/dev/kmsg` when it ends (the QEMU test's
first marker, E.9). Each stage leaves a breadcrumb in `/run/thimsy/boot/`
(`s00-mounts`, `s00-done`, `s01-done`, `s03-done`, `s04-done`, `rcs-done`,
`deferred-start`, `menu-wait-done`, `deferred-done`, `ports-done`) holding `/proc/uptime` at that moment,
read with shell builtins (no fork). `gpudriver` and `gpudriver-done` are there only when the
GPU's driver is a module; `late-modules`, `late-modules-wanted`, `late-modules-done` and
`late-modules-given-up` are there only when the device has modules that load after the menu ("Modules" below).
The log is `/run/thimsy/log/boot.log`;
warnings also go to `/dev/kmsg`. The two `deferred-*` ones are read too: D30net and
D35bluetooth tell the boot's start from a later one by them, and Nano's wait
for the boot's drives reads them. The signal for that wait is not
`deferred-done`, which is written before the session has read the last uevents,
but the session's key `sys.thimsy.boot.deferred_done`, set to `1` once it has
reaped rcD and read the uevents that were waiting. The breadcrumbs only keep
Nano from waiting for a signal that cannot come: it does not wait when their
folder is missing, and it stops 300 s after `deferred-start` while
`deferred-done` is still missing (`session.md`, "`/run/thimsy/volumes.json`").

### The budget

`rcS` is on the path to the first frame; plan 9.3 keeps it near 0.1 s
(FlipBase's is 0.06 s). So:

- the library uses builtins only (`read`, `printf`, `case`, `[`), and is
  sourced; family hooks are sourced too;
- the forks are: one process per S script, the mounts (`/run`, `/tmp`,
  `/dev/shm`, `/dev/pts`, `/storage`, and `/run/thimsy/info` read-only with
  one `mkdir -p` for it), one `mkdir -p`, `thimsy-splash &`, `thimsy-prop boot`,
  `thimsy-padd &`; the first boot adds a few `mkdir`, `ln` and `chmod`. BusyBox runs its own small
  tools without starting a program for each (BusyBox's sh, below);
- `check_rcs.py` refuses, on the synchronous path (rcS, S*, lib.sh, family
  hooks), every program in its `FORBIDDEN_SYNC` list: network and time
  daemons, SSH, D-Bus, Bluetooth, `alsactl`, `sleep`, `mdev`/`udevadm`,
  `fsck`/`mkfs`/partitioning tools, `find`, `ldconfig`, `depmod`, `sync`,
  `fsync`, `flock`, `wait`, `sha256sum` (the firmware pack's hashes are
  `D62fwcheck`'s). The exceptions at boot are marked in place with
  `# rcs-allow:`: `e2fsck -p` on the data partition, run only when its mount
  has failed, and the `fsync` of RetroArch's first settings file, run only when
  that file is made. A script in an overlay that the checker does not know is
  an error, so a new helper goes into its `HELPERS`; so is an overlay file that
  replaces `lib.sh`, `init.conf` or `inittab`.

### BusyBox's sh

BusyBox's sh runs BusyBox's own tools itself (`CONFIG_FEATURE_SH_STANDALONE` and `_NOFORK`,
`board/common/busybox.fragment`; BOOT-1S 1.5): `mkdir`, `touch` and `readlink` in the shell's own process,
`chmod`, `chown`, `ln`, `rm` and `cp` in a copy of the shell (a patch in `gpl/patches/busybox` gives BusyBox
1.38 this back for simple commands), the others from `/proc/self/exe`. What to know when writing a script:

- **The name alone is BusyBox's tool, whatever is first in `PATH`.** A full path runs that file. A tool the
  image takes from another package (util-linux's `flock`, e2fsprogs' `chattr`) is switched off in BusyBox, and
  the build stops when one is not (`36-busybox-applets.sh`).
- `/proc/<pid>/cmdline` of a tool run in a copy of the shell is the shell's; `/proc/<pid>/comm` is the tool's.
- bash, and so PortMaster's ports, are as before.

### Modules

`device.json`'s `modules` (`ro.thimsy.modules`) are loaded in two parts; nothing
loads modules on hotplug. `lib.sh`'s `thimsy_module_kind` knows by name what
can wait for the menu: the touchscreen, the power sequence of the Wi-Fi
chip's slot, Wi-Fi and Bluetooth. Any other is loaded by `S03modules` before it
returns, but for the GPU's (`panfrost`), which loads in the background beside
`S04board` and the session's start (BOOT-1S 1.5). Its marks are `gpudriver` and,
when it is loaded or has failed, `gpudriver-done`: `thimsy-session` waits between
the two, 3 seconds at most, before it gives the GPU's node its group and starts
Nano. The boot hook runs at once, for the CPU's clock, and again after the GPU's
module, for the GPU's. For those that wait for the menu `S03modules` leaves the
mark `late-modules`, and `D12drivers` loads them in the background once the
menu shows (BOOT-1S 1.3), in one order whatever the list's:

1. the touchscreen's (`goodix_ts`). The home, padd and the two-finger tap take a
   touchscreen that appears later, as one that is plugged in;
2. the power sequence (`pwrseq_simple`), which also switches on the Wi-Fi and
   Bluetooth chip's 32 kHz clock. Until it is loaded the kernel does not probe the
   chip's slot; the memory cards' slots and the eMMC do not wait, and every slot's
   number comes from the device tree's aliases;
3. a wait until the chip is on the SDIO bus, `THIMSY_SDIO_WAIT_S` (3) seconds at most;
4. the Wi-Fi driver, then the Bluetooth driver;
5. the mark `late-modules-done`, also when one of them failed (a warning); not
   when one hangs. An update on trial is kept only after it (`update.md`).

`thimsy-readahead --run` starts each modprobe at the lowest CPU and card
priorities, and gives it the usual ones once something waits for them
(`late-modules-wanted`), so that a game that is running by then cannot starve
them. What waits (`thimsy_late_modules_wait`): `rcD` before `D30net`, the first
script that looks for a radio, and `D30net` and `D35bluetooth` themselves, which
Nano's switches can start before that. `D30net` waits only 5 s for a `wlan`
interface, and `D35bluetooth` takes a missing `/sys/class/bluetooth` for a device
without Bluetooth. After `THIMSY_MODULES_WAIT_S` (10) seconds the first of them gives up with
a warning (`late-modules-given-up`), and the others wait no more.
modprobe's messages are in `/run/thimsy/log/modules.log`.

A new device with a touchscreen whose driver is a module, or with the RTL8821CS, names
the module in its `device.json`: without it the hardware is not there. A driver that is
built into the kernel after all is no error: BusyBox modprobe finds it in `modules.builtin`.

### A faster start (BOOT-1500)

What runs beside Nano's way to its menu, so that neither the cores nor the card stand idle or in its way
(`DECISIONS.md` CU-BOOT-1500-1). At most four threads are busy at a time, one a core:

| What | Where | Until |
|---|---|---|
| The way to the menu: rcS, the session, then Nano's render thread | | the menu |
| The files it will need are read from the card before it asks (`thimsy-readahead`, idle CPU and card priority; the kernel unpacks them at high priority) | `S00base`, first of all; the list is `/usr/share/thimsy/readahead.list` | the list's end, or the menu |
| The boot screen (`thimsy-splash`); then Nano's worker: fonts, icons, the players' catalogue | `S00base`; `nano/NanoMenuRender.cpp` | the menu's first frames |
| One of: thimsy-padd's start, the GPU's module (from about where padd is ready), Nano's theme worker | `S01padd`, `S03modules`, Nano | |

- **The read-ahead's list** is made with the image, for each device (`board/common/post-image.d/lib/readahead_list.py`)
  from `readahead.src`, which names Nano, the session, padd, the GPU's libraries, the fonts and the
  menu's files. A file the image does not have is left out; the libraries a program needs are found from the program.
  A new file the menu reads at its start goes into `readahead.src`. An image without a list starts as it did
  before. `/run/thimsy/boot/readahead.txt` says what was read, and `boot_times.py` when. It ends at the menu, after 30 s, or at
  the first read error. It asks for up to 1 MiB at a time.
- **The list by a recording (BOOT-1S).** `board/<family>/readahead.rec`, where a family has one, is the pages one
  start really used, in the order of use; the list then has those pages only. To make it: a development card with
  its programs in the system (a layout `*-test1g`: the tool is in Python, which leaves the others' system),
  `thimsy-record-start`, a restart, and once the menu shows `thimsy-record-start print > readahead.rec` (it is in
  `/storage/.bootlog/<n>/boot/start-pages.txt` too). A recording fits an image file by file: a file that has changed since
  is listed as without a recording, and a recording of which less than half fits is refused as a whole. The build's
  log says both. Make a new one when the log names Nano or the GPU's library.
- **The listed files lie next to each other on the card:** `readahead_list.py` gives them a second name each in
  `/.start`, in the list's order, and `mkfs.erofs` writes a file's data where it first meets it. So these files have two
  links in the image, and the folder is for root alone.
- **Low priority needs a session of its own.** The kernel shares a core between sessions first
  (`CONFIG_SCHED_AUTOGROUP`), and Nano has its own, so `SCHED_IDLE` alone would leave a lone helper a whole
  session's share. `thimsy-readahead` therefore makes one and gives it the least weight (`/proc/<pid>/autogroup`,
  through `libthimsy`'s `thimsy/session_weight.h`). `thimsy-readahead --run - PROGRAM` does it for a program of a
  script's that nothing waits for (`D61ports`); `thimsy-session` does it for what it starts niced (`session.md`).
- **What the menu does not need waits for it** (`rcD`, "Deferred services" below).
- **Quick RCU:** `S00base` writes 1 to `/sys/kernel/rcu_expedited` and the session's BootEnd module 0
  (`session.md`).
- **The touchscreen's and the radios' drivers wait for the menu** ("Modules" above).
- **The kernel** sets up most of the memory's page records on up to four cores at once
  (`linux.d/boot-parallel.fragment`), waiting for that before its drivers start.
  It no longer clears all of the memory at the start (`init_on_free=0`, `tools/fit.py`): each piece is
  cleared as it is given out (`init_on_alloc`, on).
- On a test card `S00devlog` puts the kernel's log on the card at once (about 100 KB) and copies the rest
  once the menu shows, or after 5 s.

### The kernel's text and the panel

The kernel writes to the serial port only (`console=ttyS2,1500000n8`, `tools/fit.py`), on release and
test cards alike, so nothing of it shows on the panel, at the start or between Nano and a game. The
whole log is still there: `dmesg`, the serial port, and on a test card the record of a crash in RAM
(`crashlog.fragment`). The text console leaves the panel alone until something writes to it
(`linux.d/bootscreen.fragment`), and the kernel wakes the panel beside the rest of the start (patch
`0106-drm-fbdev-client-commit-at-bind.patch`).

A card that stops before `init` therefore shows a black panel and leaves no log on the card: a root
the kernel does not find is one: `rootwait=15` ends its wait in a panic and a restart, again and again
(an update on trial goes back to the old system after three). S00base compares the boot image's mark of
its kernel (`thimsy.kernel=`) with the one the system was built with and says so in `boot.log` and the
kernel's log when they differ: then no module loads (`same_kernel`; an update always changes both). Without a serial cable, make a
test card that shows the text:

    THIMSY_PANEL_CONSOLE=1 linux/build.sh card --dev anbernic-rg-arc-d

It adds `fbcon=nodefer console=tty0` to a `*_hw_dev` card's command line
(`post-image.d/25-boot-img.sh`); release targets ignore it and say so.

### Measuring a start

A test card keeps each start's logs in `/storage/.bootlog/<n>` (S00devlog). From a PC:

    python3 linux/tools/boot_times.py <a copy of .bootlog, or of one start's folder>

prints one table from U-Boot's first mark to Nano's first picture. U-Boot's stages come from
`/proc/device-tree/bootstage` (`CONFIG_BOOTSTAGE_FDT`), and `boot-clock` (`tools/boot-clock`, test
images only) reads the counter they are on beside the kernel's clock into `/run/thimsy/boot/clock`.
Compare cold starts with nothing on the USB port. The time before the counter runs, about 0.3 to
0.5 s after power-on, needs a film.

## The boot screen

From rcS to the menu the panel shows what Android's boot screen shows: "Thimsy" over the logo on dark
blue, with a line below that says what the start is doing. Three programs share it.

| Who | When | What |
|---|---|---|
| `thimsy-splash` (`nano/platform/linux/splash/`) | from `S00base`, in the background, until `sys.thimsy.nano.menu_shown` is `1` | Writes the picture into `/dev/fb0`, which the kernel shows whenever no program holds the display. |
| the init scripts | rcS | Write the line's key: `thimsy_status KEY` in `lib.sh`, one file, builtins only. |
| Nano (`nano/platform/linux/display/BootPicture.h`) | from its first buffer to the menu's first frame | Paints the same picture and line there, so the change of hands does not show. |

**The picture** is ready-made: `/usr/share/thimsy/boot/<width>x<height>.pack` (640x480: 593 KB, 184 KB
compressed), drawn at the image build by Android's own functions (`nano/bootscreen/NanoBootArt.cpp`) from
the same logo, with the fonts and every line in all 22 languages (`nano-bootpack`,
`package/thimsy-nano/thimsy-nano.mk`). The build fails when a language lacks a line or a font lacks
a letter. The device needs no font and no FreeType for it. A screen of another size shows `default.pack` centred;
a new panel size is a word in `THIMSY_NANO_BOOT_SIZES`.

**The lines** are `nano/bootscreen/NanoBootStatus.h`'s:

| Key | Written by | English |
|---|---|---|
| `starting` | `S00base`, after the base mounts | Starting up |
| `storage-check` | `S00base`, before `e2fsck` | Checking the storage |
| `reset` | `S00base`, a factory reset | Restoring default settings |
| `update` | `S00base`: a trial boot (`thimsy.slot=next`), or trees to give to nano again | Finishing the update |
| `services` | rcS, at its end | Starting system services |
| `menu` | Nano's first buffer | Getting the menu ready |
| `theme` | Nano, as it loads the theme | Loading your theme |
| `failed` | `thimsy-splash`, 60 s after `services` without the menu | Thimsy could not start. Hold Power to switch off. |

`storage-check` and `reset` are always English: the language is not known yet. `S00base` writes it to
`/run/thimsy/boot/lang` once `nano_owner` has seen to `persist.props`; that file also tells
`thimsy-splash` that the settings are final. Holding Power is `thimsy-session`'s own watch
(`linux/docs/session.md`, "Keys"), which needs no Nano.

**Rules.**

- Nothing waits for `thimsy-splash`. A missing program, pack or panel means no picture, no more.
- `thimsy-splash` sets the backlight to the saved brightness (Nano's `persist.gammaos.nano.brightness`,
  else its 128) before the picture shows, waiting at most 0.3 s for the settings.
- The panel's turn is `device.json`'s in `thimsy-splash`; Nano reads it from the connector it lights.
- Nano paints the picture only at a start: `menu_shown` is not `1` when it opens the display, looked
  at once. A Nano back from a game shows no logo; one started again after a crash before the menu does.
- `menu_shown` is `1` for the rest of the boot. Its writer is Nano's second present, which has waited
  for the first one's flip, or Nano stopping its display after one present: a Quick Resume may draw a
  single frame before its game. An overlay does not write it.
- A start by the charger shows the charge screen and starts no `thimsy-splash`; when Power is held,
  Nano shows the picture itself.
- The board check's message and the first start's wizard are Nano's menu here: they end the picture.
- A Nano that hangs before its menu keeps the display, so its own last line stays on the panel;
  `failed` shows when it has gone.
- On a monitor plugged in at power-on, `/dev/fb0` has the panel's turn, so the logo is small or
  sideways there until Nano's first buffer.

`/run/thimsy/log/splash.log` says what `thimsy-splash` did and when.

## The charge screen (FEATURE-GAPS Y-10; DECISIONS.md CU-CHARGE-SCREEN)

A charger plugged into a switched-off device switches it on. U-Boot tells that
power-on from any other boot (`gpl/board/rk3566/uboot/patches/0900-*`: the
boot-mode register is 0 only on the first boot since power-on, and bit 6 of
the RK817's ON_SOURCE says a plug-in), and `boot.cmd` then adds
`thimsy.boot_reason=charger` to the kernel command line (and takes no try of
an update on trial). Right after its base mounts, `S00base` reads the word
with builtins and writes the run key `sys.thimsy.boot.reason=charger`; any
other value is logged and ignored. rcS runs in full as on any boot.
thimsy-session's `Charge` module then holds Nano and runs `thimsy-charge`
instead (`linux/docs/session.md`, "Charge screen"): Power held 2 s starts Nano
in the same boot, and its first frame runs `rcD` as always; the charger out
10 s powers the device off. Not verified: Phase 0 checks that a charger powers
the ARC's SoC on, and Phase 2a's `uboot.fragment` must unset mainline's
`ROCKCHIP_RK8XX_DISABLE_BOOT_ON_POWERON` (TODO.md, "Catch-up CHARGE-SCREEN").

## The boot disk (decision I40)

`S00base` resolves the disk the root came from, in this order, and records
it in `/run/thimsy/bootdisk` (`BOOT_DISK`, `ROOT_PART`, `DATA_PART`,
`BOOT_HOW`, `BOOT_EMMC`) for `D60firstboot` and `thimsy-session`:

1. **The mounted root** (`/proc/self/mountinfo`, the `major:minor` of `/`),
   matched against `/sys/class/block/*/dev`. This is what the kernel actually
   mounted.
2. `root=PARTUUID=` from `/proc/cmdline`, matched case-insensitively against
   `PARTUUID=` in `/sys/class/block/*/uevent`. **If two partitions carry the
   UUID, nothing is guessed.**
3. `root=/dev/NAME`.

The disk is the `/sys/class/block/<disk>` directory that holds the
partition's directory. The design put `root=PARTUUID=` first; the mounted
root is first here because two cards written from the same image have the
same PARTUUIDs (the ARC has two slots), and the kernel's choice is the
truth. The tests cover both cards being clones. Such clones last only until
a card's first boot: `D60firstboot` then gives the card random GPT GUIDs
(OA-9, below).

Then, **on that disk only**: the partition whose GPT name is `data`
(`PARTNAME=` in its uevent) is mounted at `/storage` (ext4,
`noatime,nosuid,nodev,resuid=1000`: Nano's user may use the 3 % a new card keeps
in reserve, CU-DATA-ROOM-4). A second card's `data` partition and the eMMC's are
never looked at. If the user added a partition of the same name to the boot
card, the lowest entry number wins: the image's own. If the boot disk is an eMMC (`device/type` is `MMC`), none
of its partitions is used. If there is no data partition, or it won't mount
even after `e2fsck -p`, `/storage` is a tmpfs for this boot and a warning
goes to the kernel log. The partition is left as it is. Nano's home says it
once, as it starts (the session's `VolatileStorage` module,
`linux/docs/session.md`): the settings are then a new device's, and what is
stored in internal storage during that boot is gone at the restart.

### The firmware pack (docs/linux/DEVICE-CATALOG.md 6.1, 6.2)

Right after `/storage`, and before `S03modules` loads any module, `S00base`
finds the partition named `info` on the boot disk only (never on an eMMC or
another card), mounts it at `/run/thimsy/info`
(`vfat`, `ro,nosuid,nodev,noexec,utf8,shortname=mixed`, no check), and, when
it has a `firmware/` folder, writes `/run/thimsy/info/firmware` (no newline)
to `/sys/module/firmware_class/parameters/path`: the kernel then looks there
first for every firmware file, and in `/lib/firmware` after it. A pack whose
`firmware.json` (one line, keys sorted, written by the installer) names a
`device` other than device.json's `id` is not used, and a `firmware/` folder
with no `firmware.json` is no pack (a log line, not a warning): the image
genimage writes has an empty one, and the installer writes the files and
`firmware.json` together (docs/linux/info-fat.md 7). A missing `info`, a failed
mount, a missing folder or a kernel without the parameter is a warning, and
the device boots without the pack: Wi-Fi and Bluetooth may not work then
(a card written from an image without firmware; Nano says so, C++, later).
The log line is `firmware pack: <device> <release> (manifest N) on <part>`;
the files are counted and hashed later by `D62fwcheck`, in the background and
at the lowest priority (nothing waits for it, CU-SETUP-WORK-3), which writes `ok`, or
one `missing <path>` or `differs <path>` line per file (`differs
firmware.json` for a list that is cut short or names no file), to
`/storage/.config/thimsy/firmware-check`, once per pack (keyed by
`firmware.json`'s `release` and `manifest_version` in
`root/firmware-check.key`). The result is S00base's, made root's own (0644)
at every boot where Nano reads it; the key and the temporary file are in
`root/`, root's own folder there, where nano can make no name, and
`D62fwcheck` reads the key only while it is root's own regular file and
publishes the result with `ln -n`, so a name nano planted in the config
folder is not followed or taken for the check's (CU-REVIEW-48).
A built-in driver that asks for a file before `S00base` runs does not see the
pack (`CONFIG_EXTRA_FIRMWARE` is for that). The kernel options are in
`kernel-critical.conf`'s `[all]`: `FAT_FS`, `VFAT_FS`, `NLS`,
`NLS_CODEPAGE_437`, `NLS_ISO8859_1`, `NLS_UTF8`, `FW_LOADER`, and the
conformance check holds the NLS of whatever `FAT_DEFAULT_IOCHARSET` a family
sets. RK3566's info is a 64 MiB FAT16 (744 to 808 MiB; sized per family in
32 MiB steps with 32 MiB of padding, docs/linux/firmware-sizes.md, OA-63),
made by docs/linux/info-fat.md's spec. A card written from the image (Etcher,
`dd`) has `README.TXT` and an empty `firmware/` only, so it boots without a
pack; the installer writes the device's firmware and `firmware.json` into the
same FAT. QEMU's info stays a 1 MiB FAT12 with no pack.

### The board check (DEVICE-CATALOG.md 7)

`S04board` runs after `S03modules` (the SARADC driver can be a module). It
reads `/usr/share/thimsy/board-id` (written by `tools/catalog.py build` from
the catalog's `boot.board_id`, copied into each device's root by
`post-image.d/10-erofs.sh`): the IIO device's name, the SARADC channel, its
value and tolerance, and whether the device has an eMMC. It finds the IIO
device under `/sys/bus/iio/devices` by its `name` file, never by its number,
reads `in_voltage<channel>_raw`, and checks eMMC presence
(`/sys/class/block/mmcblk*/device/type` is `MMC`). It never reads the device
tree's model: the kernel always has the card's own DTB. Result in
`/run/thimsy/board-check`: `ok`, `wrong: <reason>` (and
`/run/thimsy/wrong-board` with "This card is for <model>: <reason>", which
Nano shows before it powers off, C++, later), or `unchecked: <reason>` (no
identity yet, no such IIO device, no reading). The ARC-D's and ARC-S's values
(channel 1, 183 +/- 15, eMMC or none) come from mainline U-Boot's rgxx3 table
and are guesses until Phase 0 reads them on the devices; the ADC scale in
Linux is assumed to be U-Boot's. U-Boot's own check in `boot.cmd` (the FIT's
`/thimsy` node) is not written yet.

The eMMC host probes asynchronously (RK3566), so on a device with an eMMC it
may not be there yet when rcS runs. When the card's device has an eMMC and
none is seen, `S04board` looks again in a loop for up to 2 s
(`THIMSY_EMMC_WAIT_CS=200`, hundredths of a second, in `init.conf`) before it
says "no eMMC found". The loop uses shell builtins only: `sleep` is not
allowed on the rcS path, so its clock is `/proc/uptime`, read on each pass,
and `THIMSY_EMMC_WAIT_POLLS` (100000) ends it if that clock does not move.
The budget is spent only on that path: a device whose eMMC is already there,
or a card for a device without one, does not wait. The log says how long it
looked. A late eMMC on a card for a device without one is not waited for, so
that case can pass here; U-Boot's check is the one that catches it.

The perfect-match rule (owner, 2026-11-29: a Linux card boots only on a
perfect device match): where the card's family enforces the board check
(`BOARD_ID_ENFORCED=1` in `board-id`, from `board_check_enforced`), `wrong`,
or `unchecked` on a device whose identity is known (`BOARD_ID_KNOWN=1`),
writes `/run/thimsy/boot/board-stop` with the card's model. Nano reads it at
start (`DeviceInfo` seam, `boardStopModel`; only a regular file that root owns
and no one else may write, in S00base's `/run/thimsy/boot`, root's 0755
folder, since Nano's user can make files in `/run/thimsy` and move root's
keys there from `/run/thimsy/props`; CU-REVIEW-38, CU-REVIEW-47),
skips Quick Resume, shows "This card
is for <model> and can't start on this device" with a 10 s countdown and no
buttons, and powers off through its own power-off path (W40-D16b,
CU-W40-D16-2). Not enforced, both are only warnings in the log and the
kernel log. `tools/catalog.py` keeps every device from being
installable until its family's board check is enforced
(`board_check_enforced` in `catalog/families.json`, false for every family
now).

`/dev/block/by-name` is never created (IMPLEMENTATION B.5): no script
names it, `check_rcs.py` fails on a script that does, and
`30-permissions.sh` fails the build if the root has it.

## The first-boot tree (B.5)

Made by `S00base` when `/storage/.config/thimsy/.tree-v3` is missing; the
stamp is written last, and every step can be repeated, so a power cut just
repeats it. Existing files are never removed. A card with a tree before
(`.tree-v1`, which had no game folders, or `.tree-v2`, which had no
SeedlessDS folder) gets the whole tree made over itself once, and the old
stamps are removed.

**Restore Default Settings.** Before the tree, `S00base` acts on
`/storage/.factory-reset`, which `thimsy-session`'s FactoryReset module wrote
before its reboot (a file, or a link when the partition is full): it erases everything on the data partition but the card's
`thimsy/` folder and `lost+found` (`/storage/.config`, `/storage/emulated`,
`/storage/self`), so the tree and S02props' default settings are made again,
and removes the flag last (a power cut erases again). The session's mount
points are immutable, so each name's flag is cleared first; a name that stays
is logged and the rest is erased. The order is good for one full pass: it is
dropped, with nothing erased, when it is an earlier version's, while a drive is
mounted under `/storage`, or when the mounts cannot be read (CU-FIRST-IMAGE-4).
On a tmpfs `/storage` nothing is erased. The games drive is another partition
and is kept (OQ-RESET, OA-83; `linux/docs/session.md`, System modules).

```
/storage/.config/thimsy/
  data/                 /data links here (post-build.d/10-android-links.sh, G9)
    system/ local/tmp/ (1777) data/ misc/ gammaos_ota/
    user/0 -> ../data   (as on Android: /data/user/0 is /data/data)
    media/0 -> /storage/emulated/0
  ssh/ (0700)           dropbear's host key; root.hash, the SSH password's hash (below)
  root/ (0700)          root's own names made beside Nano: asound.state, firmware-check.tmp/.key (CU-REVIEW-48),
                        deep-sleep, deep-sleep-woke (thimsy-session, session.md, "Sleep")
  home/root/.ssh/       root's home: bind-mounted on /root by S00base (below)
  localtime -> /usr/share/zoneinfo/Etc/UTC   (/etc/localtime links here; Nano rewrites it)
/storage/.config/retroarch/
/storage/thimsy/        the card's thimsy/ folder (install.json)
/storage/emulated/0/Android/   looked at on every boot: Nano starts no game without it
/storage/self/primary -> /storage/emulated/0
/storage/.config/ppsspp/ scummvm/ flycast/ mupen64plus/
                        yabasanshiro2/ seedlessds/
                        the standalone emulators' config homes
/storage/.local/share/  XDG's data home (Flycast's BIOS and VMUs, saves)
/storage/.cache/        XDG's cache home (thimsy/shaders, the shares' spool)
/storage/ports/         PortMaster's folder (/roms/ports links here): plain, or the
                        mount point of <drive>/Thimsy/PortMaster.img, which
                        thimsy-session mounts after Nano's first frame and rcK
                        unmounts before its drive (session.md, "The ports'
                        image file"). The owner is set on the plain folder only
```

The last four entries are the game folders (`.tree-v2`; SeedlessDS's since
`.tree-v3`, parity-17). A game runs as `game` and an app as `app`
with `HOME=/storage` (`mods/emulators/*.json`), and `/storage` and
`/storage/.config` are root's, so neither can make anything directly in them:
what a definition, a wrapper script or XDG puts there is made here and given
to nano below, and the game, whose own these folders are in its view
(ROOT-ORDERS-2), makes the rest inside. A program that writes
another name straight into `$HOME` or `$HOME/.config` still cannot (a port
can: its `$HOME` is `.home` beside the ports, CU-CARD-FILES-16); a new emulator's folder is added here, to `nano_owner` and to the
session's `core/LaunchViews.cpp`
(`test_rcs.py` checks every path the definitions name).

A later release that needs more bumps the stamp to `.tree-v4` (and
`OWNER_VERSION`, so the new folder is given to nano).

`data/` is nano's once the tree was made, and the tree is made again over
itself (an upgrade from `.tree-v1`, a boot after a cut), so a rerun does not
make, link or `chmod` through a name in it that is a link (round 2, P4):
when `data` is a link nothing of Nano's `/data` tree is made, and each of
`system`, `local/tmp`, `data`, `user`, `misc`, `gammaos_ota` and `media` is
left out when it or a folder on its way is a link (`local/tmp` gets its 1777
only when it was made, `user/0` and `media/0` only when their folder was).
Each is logged; the stamp is written all the same. These are tests of the
names before they are used, at rcS, when nothing runs as `nano`.

### Nano's trees (OA-27)

After the tree, `S00base` gives Nano's trees to `nano` (uid and gid 1000,
`users.table`) once per version (`OWNER_VERSION`, recorded last in
`/storage/.config/thimsy/.owner`, so a power cut repeats it): `data/`,
`/storage/.config/retroarch`, the store's `persist.props`,
`/storage/emulated/0` and `/storage/thimsy`, the config folders Nano
writes (`net/`, `nano_bios/`, `hotkeys/`, `display/`, `syncthing/`, where they
exist; W40-D14b), and the game folders of the tree above (the seven
config homes, YabaSanshiro 2's since CU-YABA2-LINUX-1 and SeedlessDS's since
version 4, `/storage/.local`, `/storage/.cache`, `/storage/ports`),
with `chown -Rh`; a path that is a link is skipped and
logged. The boot that finishes the first-boot tree removes `.owner` before its
own stamp, so a folder made late (after a boot that left the tree incomplete)
is given too. Either stamp counts only while it is root's own regular file: a read of a
FIFO would hold the boot, and any other name is made again. The `localtime`
link itself is given with `chown -h`, since Nano replaces it by a rename in the sticky folder. `ssh/` and `home/root` stay root's. At every
boot `/storage/.config/thimsy` itself is root:nano 1770: the persist file is
replaced by a rename in it, and the sticky bit keeps nano from renaming
root's `ssh/` and `home/`. libthimsy writes the persist file keeping its owner
(`keepOwner`), so root's writes (S02props, the session) leave it nano's.

**The store's two files** are made right at every boot (`persist_files`, round
2 M1 and P1), before S02props and every other reader:

- `persist.lock` is removed and made new, root:nano 0660. Both root (S02props,
  the session, thimsy-prop) and nano (Nano) lock it, and the folder is sticky
  and group-writable: with `fs.protected_regular=2` (set by this script) the
  kernel refuses an `O_CREAT` open of a file there that is neither the
  caller's nor the folder owner's, root's open included, so a lock that was
  nano's stopped every write root made. A lock that is root's (the folder's
  owner) is opened by both. libthimsy opens the lock as it is, without
  `O_CREAT` and with `O_NOFOLLOW`, and makes it (`O_EXCL`) only when it is
  missing, so the open never depends on that rule and never goes through a
  link.
- `persist.props` that is a link, a FIFO or anything but a regular file is
  removed (logged; the settings start from their defaults), and a missing one
  is made empty, nano's, 0600. One that is root's (a backup put back over SSH,
  or a file edited on a PC) is given to nano with what is in it. Root reads
  this file at every boot, never
  through a test and then an open (CU-REVIEW-47): the deferred scripts and
  `wpa-action` with `thimsy_persist`, which runs `thimsy-readfile`
  (libthimsy's tool: `O_NOFOLLOW`, `O_NONBLOCK`, regular files of at most
  1 MiB), and libthimsy with `readRegularFile` and the same limit. So a name
  planted by a nano process neither holds root nor makes it read another file
  or a huge one. S00base, before any nano process runs, reads with the
  builtin `thimsy_persist_rcs`, which rcS may call and nothing else may
  (`check_rcs.py`; the rcS path starts no program). While such a name is
  there the store's writes fail (the read fails), until the next boot.

**Root's other names in the config folder** are made at every boot too
(`config_names`, CU-REVIEW-48, what CU-REVIEW-2 left), before anything runs
as nano: `wifi/` and `bluetooth/` (0700, `D30net`'s network list and
`D35bluetooth`'s pairings), `root/` and `ssh/` (0700) and `firmware-check`
(0644, where Nano reads it). Nano may write the folder, so a name it made
first was a link root wrote through, or a folder of its own that the radio
scripts refused, leaving the radio off for good. A name that is there but is
not root's own folder or regular file is removed and made again (nothing
root trusted was kept under it); a root file's or folder's contents are kept
and its mode set again, and an empty `firmware-check` is a first boot. The
sticky bit then keeps nano from replacing any of them. The names their
scripts delete and make again while Nano runs -- `asound.state` (`D20sound`; `alsactl store`
writes `asound.state.new` beside it, following links) and
`firmware-check.tmp` and `firmware-check.key` (`D62fwcheck`) -- are in
`root/`, where nano can make no name: in the config folder itself a link to
a FIFO planted between a removal and a noclobber create would block that
create, and every later deferred service with it. Their
scripts check `root/` again and trust a kept name only while it is root's own
regular file. A file an earlier image left in the config folder is not
adopted (a hard link nano planted to root:nano `persist.lock` would pass
`thimsy_own_file`); it is left unused and made again in `root/`, and
S00base's `old_names`, after `config_names` and before anything runs as nano,
removes those old names (`swapfile`, `swapfile.mb`, `asound.state`,
`asound.state.new`, `firmware-check.tmp`, `firmware-check.key`), recursively,
since nothing can swap a path component yet: `D62fwcheck`, which
runs beside Nano, only unlinks or `rmdir`s them. The swap file of an image before
CU-MEMORY goes the same way, or from `root/` by `D15swap`. So upgrading costs one boot at the default mixer levels and one firmware check.
D30net's old network list, `wpa_supplicant.conf`, is not adopted either (a new
list is seeded in `wifi/`, so the saved networks are entered again) but is
left in place. Every root folder there (`wifi/`, `bluetooth/`, `root/`,
`ssh/`) is made with umask 077, as it inherits setgid and group nano from the
config folder. `D15swap` publishes its run keys with `thimsy-prop`,
not a temporary name in the props folder (2770, not sticky).
`D60firstboot`'s lock, probe and seed names, made and removed as it runs,
are in `/run/thimsy/boot`, root's own folder, for the same reason.

Before L3 Nano was root and wrote files as root in these trees, so L3 (W40-D14c), which
starts Nano as `nano`, raised `OWNER_VERSION` to 2 to give them to `nano` again.

`run_dirs` also binds `/run/thimsy/props/ro` onto itself: `props/` is
group-writable without the sticky bit, and a mount point cannot be renamed, so
`nano` cannot put its own `ro/` in place of root's (W40-D14c).

### Root's home

`/root` in the read-only root is an empty 0700 directory. `S00base` binds
`/storage/.config/thimsy/home/root` over it only where something can log in
as root: dev builds (`ro.thimsy.build.type=dev`), and release builds once
the user has turned SSH on (`persist.thimsy.ssh.enabled=1`; when that
happens after boot, D50ssh runs `S00base home`, which binds it then). A
release build with SSH off has no root login at all and keeps the empty
`/root`. The home is on the data partition (ext4, so Unix
modes hold), never on the games exFAT. At every boot, before binding, S00base
refuses a `home`, `home/root`, `.ssh` or `authorized_keys` that is a
symbolic link (it warns and leaves `/root` unbound), and sets owner 0:0 and
modes 0700 on the home and `.ssh` and 0600 on `authorized_keys`: dropbear
refuses keys that others can write, and the card can be edited on a PC.

## Properties and the family

`S02props` runs `thimsy-prop boot`, which writes `/run/thimsy/props/ro/<key>`
from `/usr/share/thimsy/device.json`, `/storage/thimsy/install.json` and
`/usr/share/thimsy/build.props` (B.3; the CLI is libthimsy's, G1a). An
`install.json` that is not a regular file, is over 64 KiB or does not parse is
left out with a warning, and the boot goes on without it. The
device family is `ro.thimsy.family`, else the only directory under
`/usr/share/thimsy/family/`; it is written to `/run/thimsy/family`.
With `--defaults /usr/share/thimsy/persist-defaults.props` (thimsy-data's
copy of `mods/nano-theme.props`: the theme settings Android's build.prop
sets, OA-1), `thimsy-prop boot` then stores each `persist.*` line whose key
`persist.props` has no value for, in one write through the store, so Nano
starts with Android's defaults, stored as a choice made in Settings is
(OA-35). A value already there is never changed, so a later choice is kept,
and once every key is there nothing is written. The seeding runs whenever
the store opens, also when `ro.*` can't be sealed or was already sealed this
boot (W8-DEFAULTS-10). A malformed line or a missing defaults file is a
warning: exit 2, which S02props logs as "sealed with warnings"; any other
non-zero exit it logs as "failed" with the code. The seeding is C++
(libthimsy's `ConfigStore::trySetDefaults`, B.3), not a loop in the script
(OA-36).

`build.props` comes from `post-build.d/20-build-props.sh`:
`ro.thimsy.build.{version,commit,target,type,date,date.utc,arch}`. `type` is
`release` when the defconfig has no root login and no serial getty (the
release fragment, I37), else `dev`. The date is HEAD's
commit time (`THIMSY_BUILD_EPOCH`, from `build.sh`), else `SOURCE_DATE_EPOCH`'s,
which Buildroot sets to its own release's date.
It also writes Android's three version properties, which Nano's System
Information reads on both builds (S-7, CU-REG-BUILD-10): `ro.thimsy.version`
(`THIMSY_OS_VERSION`, else the tag's version without its `v`, else
`0.0.0-dev`), `ro.thimsy.release` (`THIMSY_RELEASE`, such as `test 48`,
only when given, Android's rule) and `ro.thimsy.commit` (7 hex digits,
`-dirty` with uncommitted changes, as `mods/05-version.sh`). `linux/build.sh`'s
`version` step prints what System Information will show from them, and a
`--publish` build takes HEAD's own `v` tag as the version (CU-W40-D15-7).

The same script rewrites Buildroot's `/etc/os-release` to name Thimsy
(`NAME="Thimsy"`, `ID=thimsy`, `VERSION_ID` from `ro.thimsy.version`, at
`/usr/lib/os-release` with `/etc/os-release` a link to it), so PortMaster's
`CFW_NAME` is `Thimsy` and ports source `mod_Thimsy.txt` (CU-W40-D10-6).

`thimsy-prop boot` also writes two facts of the running system, after
`build.props` and before `device.json`, so `device.json`'s `props` cannot
stand in for them (CU-REG-BUILD-11): `ro.thimsy.kernel`, the kernel's release
(`uname -r`), and `ro.thimsy.serial`, the unit's serial: the device tree's
`serial-number` (U-Boot writes it on Rockchip), else the CPU id in a Rockchip
OTP or eFuse read through `/sys/bus/nvmem/devices/*/nvmem`, mixed as U-Boot
mixes it (16 hex digits). The cell offsets and the mix are guesses until
Phase 0 reads an ARC (TODO.md). A unit with neither (the QEMU disk) gets no
serial, and that is no warning. `THIMSY_SERIAL_DT` and `THIMSY_NVMEM_DIR`
point the tests elsewhere.

### Family hooks

`/usr/share/thimsy/family/<family>/hook` is a sh file with one entry point,
`ACTION` from `THIMSY_HOOK` (when sourced) or `$1` (when run):

| Action | Caller | RK3566 |
|---|---|---|
| `boot` | `S03modules` (sourced), and again once the GPU's module is loaded | CPU and devfreq governors `performance` |
| `deferred` | `D05family` (sourced) | nothing: the menu is not up yet, and `thimsy-session`'s Perf module ends the boot's clocks when it is (`linux/docs/session.md`) |
| `sound-defaults` | `D20sound`, first boot only | `Playback Mux` = `HP`, `Master` 60% (`-M`; `$SOUND_LEVEL`, 0 with Multi-Volume on), on `$CARD` |
| `sleep-pre`, `sleep-post` | `thimsy-session` (run) | `deep` into `mem_sleep` |
| `fixedperf-on`, `fixedperf-off` | `thimsy-session`'s Perf module (run; Nano's `sys.gammaos.nano.fixedperf=1`/`0`, G9-13, through SEAM-SYS's `perf:fixed-on`/`off`, CU-SEAM-SYS-5) | `performance` with every clock limit lifted; then `schedutil`, `simple_ondemand` (the session then runs the profile again) |
| `perf-stock`, `perf-max`, `perf-powersave` | `thimsy-session`'s Perf module (run; Performance Mode, Battery Saver; `linux/docs/session.md`, System modules) | `schedutil`/`simple_ondemand` with the limits lifted; `performance` everywhere; `schedutil`/`simple_ondemand` with the CPU capped at the highest OPP at or under 1104 MHz and the GPU (`fde60000.gpu`) at or under 400 MHz (guesses, TODO.md) |

A hook must not call `exit`, and skips a governor file that is missing or
refuses the value.

A hook may list the optional actions it offers on one line of its header
comment, `# thimsy-hook-actions: boot deferred ... perf-max` (CU-REG-NANO).
Nano reads that line once at start to decide a capability: Quick Menu >
Device > Performance Mode shows only when it lists `perf-max`
(`Cap::CpuProfiles`, `nano/platform/linux/Capabilities.cpp`). The rk3566
hook lists `perf-stock`, `perf-max` and `perf-powersave` there (SESSION-SYS);
a family whose hook does not keeps the row hidden. Each family's files sit under `family/<family>/`, so a
tier root can carry several families. The family's overlay is in its
hardware pack's `BR2_ROOTFS_OVERLAY` (`hw-<family>.fragment`), and reaches
each card's root when the card is put together (`post-image.d/lib/card.sh`).

`ro.thimsy.family` and `ro.thimsy.modules` are written by `thimsy-prop boot`
from `device.json`'s `family` and `modules` (the latter space-separated;
`S03modules` loads them).

## Deferred services

`thimsy-session` runs `rcD start` in the background after the first frame, the boot screen's. Until the
menu shows, about a second later, `rcD` starts only `D05family`, `D10cards` and `D20sound`; the others follow
half a second after it, in order, or `THIMSY_MENU_WAIT_S` (30) seconds later when no menu comes. When Nano has
drawn no first frame (the session's fallback) or the menu is there already, all start in order at once.
A new script that the menu needs goes into `rcD`'s `menu_needs`.
At a shutdown `rcK` runs `D20sound stop` (and `D60firstboot stop` while that holds its lock) and ends the rest with every other program. Persistent switches are read from
`/storage/.config/thimsy/persist.props` (libthimsy's file) with `thimsy_persist`:

| Script | Does | Switch |
|---|---|---|
| `D05family` | family hook `deferred` | |
| `D10cards` | writes `add` to every non-eMMC block device's `uevent`, then sets `sys.thimsy.boot.cards_sent`, so `thimsy-session`, already listening, sees the drives that were there at boot and applies its own policy (fsck, `/storage/<VOLID>`, `volumes.json`). One policy, in the session (F.1); not a second one in shell | |
| `D12drivers` | in the background: the touchscreen's module, the power sequence of the Wi-Fi chip's slot, the Wi-Fi and the Bluetooth driver, then `late-modules-done` (Modules, above) | |
| `D20sound` | waits up to 5 s (`THIMSY_SOUND_WAIT_S`) for `card<N>`, N = device.json's `audio.card_index` (`ro.thimsy.device.audio.card_index`, else 0, the session's `ALSA_CARD`); warns when that card's id is not `audio.card`'s (letters and digits kept) or that card has another index; `alsactl -f /storage/.config/thimsy/root/asound.state restore` while the file is root's own and not empty (in `root/`, 0700, since `alsactl store` writes `asound.state.new` beside it following links; a file an earlier image left in the config folder is not adopted (a hard link nano planted to root:nano `persist.lock` would pass `thimsy_own_file`); it is left unused and made again in `root/`; nothing is restored when `root/` is not root's own folder; CU-REVIEW-48), or the family's `sound-defaults`; with `sys.thimsy.audio.restore` at `own` (Multi-Volume on) the card's volume control is restored at its lowest, from a copy in `/run/thimsy/boot/asound.lowest` (`sound-defaults`: 0%), and the key set to `lowest`, for the session to set the level (`session.md`, Volume per output); stop: the name is made root's own file again if it is not, then `store` | |
| `D30net` | `lo` up; host name; if Wi-Fi was on: `wpa_supplicant -B` on the `wlan*` interface: the built-in one while there is one, else the USB stick it runs on already, else the first stick (waited for up to 5 s; control socket `/run/wpa_supplicant`, config `/storage/.config/thimsy/wifi/wpa_supplicant.conf`, seeded 0600 in root's own folder `wifi/` (0700, made by S00base at every boot, CU-REVIEW-48): Nano's user may write the config folder, where wpa_supplicant writes its temporary file by name; a list at the old place, `/storage/.config/thimsy/wpa_supplicant.conf`, is not adopted (a hard link nano planted to root:nano `persist.lock` would pass the owner test, and wpa_supplicant would run as root on a list nano writes): it is left unused and a new list is seeded in `wifi/`; no start when `wifi/` or `/run/thimsy/net` is a link or not root's), then `wpa_cli -B -a /usr/share/thimsy/net/wpa-action` (NET-WIFI): at each connection the action script applies the network's own settings from Nano's Internet Connection wizard (`/storage/.config/thimsy/net/<hex SSID>.conf`, named by the network's `id_str`): the MTU, a static address, route and `resolv.conf`, or `udhcpc -f -T 1 -A 2 -O mtu -s /usr/share/thimsy/net/udhcpc.script` in a background job (manual DNS kept), and `persist.thimsy.net.proxy`; without wpa_cli, udhcpc starts at once. A second start while Wi-Fi runs on the right interface does nothing. With no `wlan*` after 5 s it says so in the log and exits 0; thimsy-session runs it again when one appears (Radios and Wlan, `session.md`). When `wpa_supplicant` fails, the last lines it printed go to the log, each cut at its first quote (it may hold a password). The interface's own MTU is kept in `/run/thimsy/net/mtu.<if>`. At boot (before `deferred-done`), with `persist.thimsy.airplane=1` and no `persist.thimsy.airplane.wifi`, airplane mode is applied as the Radios seam would for every radio: the Wi-Fi switch and, on a device with Bluetooth, the Bluetooth switch to 0, then both memories to what was on; Wi-Fi stays off, and `D35bluetooth`, which runs after it, finds its switch off (CU-NET-WIFI-7). `follow` (the session, when a `wlan*` interface came or went, and after a wake): nothing while Wi-Fi runs on the right interface (its name and ifindex are in `/run/thimsy/net/on`), else what runs is stopped and, with the switch on, started on the interface there is now, without waiting for one. One start, stop or follow at a time (`flock` on `/run/thimsy-wifi.lock`; so rcD's start and one Nano asks for do not meet; not held while start waits for an interface). Stop (Nano's Wi-Fi off): TERM `wpa_cli`, then `udhcpc`, then `wpa_supplicant`, each waited for up to 2 s, then KILL, before its pidfile goes: each removes its own pidfile as it exits. `wpa-action` waits for the old udhcpc the same way before it applies a static address or starts a new one. Nano's Wi-Fi switch sets the key and runs this script (start or stop) on its actions worker, through the same runner as `D35bluetooth` (a session of its own, none of Nano's descriptors); its Wi-Fi screens then talk to `wpa_supplicant`'s control socket | `persist.thimsy.wifi.enabled=1`; `persist.thimsy.airplane` at boot (also writes `persist.thimsy.bluetooth.enabled`) |
| `D35bluetooth` | only when device.json says `"bluetooth": true` (`ro.thimsy.device.bluetooth`) and Bluetooth was on: waits up to 5 s (`THIMSY_BT_WAIT_S`) for a controller (`/sys/class/bluetooth/hci*`); `/storage/.config/thimsy/bluetooth` (0700, made by S00base at every boot, CU-REVIEW-48, where `/var/lib/bluetooth` links: pairings survive; exit 1 when the name is a link or not root's own folder, as Nano's user may write the config folder); `dbus-uuidgen --ensure`, `dbus-daemon --system --nofork` in a background job (waits up to 3 s for `/run/dbus/system_bus_socket`), then `bluetoothd -n` in a background job, pids in `/run/dbus-daemon.pid` and `/run/bluetoothd.pid`, output in `/run/thimsy/log/dbus.log` and `bluetoothd.log`, then the pairing agent `thimsy-btagent` in a background job (pid in `/run/thimsy-btagent.pid`, output in `/run/thimsy/log/btagent.log`; it registers itself once bluetoothd is on the bus, `bluetooth.md`; an image without it starts the rest and logs it, and Register then pairs nothing). Then Bluetooth audio (AUDIO-BT, `bluetooth.md` "Bluetooth audio"): `modprobe snd-aloop index=7 id=ThimsyBt pcm_substreams=1` unless the card is there (`device.json`'s `audio.bt_card_index` moves it), `bluealsa -p a2dp-source` with the codecs of `THIMSY_BLUEALSA_CODECS` (aptX, aptX HD, LDAC) and `--initial-volume=$THIMSY_BLUEALSA_VOLUME` (40), started again with SBC only if it exits at once (pid in `/run/bluealsa.pid`, output in `/run/thimsy/log/bluealsa.log`), then `thimsy-btaudio` (pid in `/run/thimsy-btaudio.pid`, output in `/run/thimsy/log/btaudio.log`); an image without either starts the rest and logs it. A bluetoothd that ended meanwhile is a failed start: everything started is ended again and the exit status is 1. A start that finds bluetoothd already running starts the agent and the audio pieces that are not running. At boot (rcD's start: `/run/thimsy/boot/deferred-start` without `deferred-done`) it leaves Bluetooth off while `persist.thimsy.airplane` is 1 and the Radios seam's memory `persist.thimsy.airplane.bluetooth` is unset (airplane mode stored but never applied, CU-AUDIO-BT-8); Nano's start is never held. Without `/sys/class/bluetooth` (no Bluetooth in the kernel; S03modules has loaded every module by then) it does not wait. Exit 3 when it was on and the device has no Bluetooth (device.json, the kernel, or no controller): Nano then writes the key back to 0, so later boots neither wait nor warn; exit 1 when a daemon could not start. Stop (Nano's Bluetooth off): TERM `thimsy-btaudio` (and remove `sys.thimsy.audio.a2dp`), `bluealsa`, the agent, then `bluetoothd`, then the bus, each waited for up to 2 s, then KILL. A pidfile is trusted only while its pid runs and is that daemon (`/proc/PID/comm` is `bluetoothd`, `dbus-daemon`, `thimsy-btagent`, `bluealsa` or `thimsy-btaudio`; start waits up to 1 s for `bluetoothd` to exec): one left by a daemon that died is removed, and the process that has its pid now is neither signalled nor taken for the daemon. One start or stop at a time: each holds `/run/thimsy-bluetooth.lock` (in `/run`, root's own, not `/run/thimsy`, which Nano's user may write; BusyBox `flock` on fd 9; the daemons start without fd 9), and start reads the key again once it holds it, so rcD's boot start and Nano's switch cannot interleave. Nano's Bluetooth switch (the legacy screen's `setBluetoothEnabled` on the actions worker, and the PS3 wizard's Turn On/Off through `Network::setBtRadio` on its own thread) sets the key and runs this script (start, then `bluetoothctl power on`, tried up to 5 times 500 ms apart while it fails at once, as bluetoothd may not have registered the controller yet; `power off`, then stop). Nano runs no `bluetoothctl` for its state unless the key is 1, the device has Bluetooth and the bus socket is there. Nano's runner starts it in a session of its own with none of Nano's descriptors above stderr, so the daemons are not in Nano's process group and hold none of its evdev fds | `persist.thimsy.bluetooth.enabled=1` (off by default) |
| `D15swap` | compressed memory, on every device (CU-MEMORY): loads zram, dm_mod and dm_crypt, and Adiantum's modules on a CPU without AES instructions (by name: the kernel's own request goes to a helper that no image has, `STATIC_USERMODEHELPER`), runs `/usr/libexec/thimsy/swap start` and publishes `sys.thimsy.swap.state`, `sys.thimsy.swap.size_mb` (0: nothing is on the card yet) and, when it is there, `sys.thimsy.swap.ready=1`, from which the session's Swap module goes on (session.md, "Compressed memory and the swap file"). Deletes the swap file of an earlier image in `root/`. A kernel without zram is a line in the log and no error of the boot. `stop` does nothing: programs still run then, and `rcK` runs `swap off` once they have gone | none |
| `D40time` | `ntpd -n -p ...` in the background (it retries until the network is up); not a second one while the one it started runs. `sync`: one exchange in the foreground, `ntpd -n -q`, at most `THIMSY_NTP_SYNC_S` (20) seconds; exit 0 when the clock was set, 1 when no server answered (the session's `sync-time`, which then writes the RTC). The session's Clock module runs `start` and `stop` when the switch changes | `persist.thimsy.time.ntp=0` turns it off |
| `D50ssh` | `tcpsvd -c 10 <::, or 0.0.0.0 without IPv6> 22 ssh-gate dropbear -i -r <host key on /storage>` in a background job; dev images by default, release images only when turned on; passwords and keys (below) | `persist.thimsy.ssh.enabled` (dev 1, release 0), `persist.thimsy.ssh.any_network` (0) |
| `D60firstboot` | the games partition, below | |
| `D61ports` | PortMaster ready before the first port (CU-PM-READY-8), in three steps: the ports' image, the game, PortMaster's files. A new card's setup wizard waits for the end (CU-PM-READY-14): the breadcrumb `ports-done`, written however it went and also when there is nothing to do; before its first question to the session the script adds "Preparing PortMaster." to `boot/setup.log`, whose texts Nano translates. While the wizard is up (`sys.gammaos.nano.setup_active`) the copy of the game does not give way. **Image and files** are `thimsy-session`'s work (session.md, "The ports' image file"): the script writes `image`, later `files`, to `sys.thimsy.ports.prepare` and waits for the answer in `sys.thimsy.ports.prepared` (at most `THIMSY_PORTS_ASK_S`, 16 minutes, as the work gives way to a game; without an answer the rest waits for the next boot). The image is asked for when PortMaster is there, none is mounted and root's `ports-image` (in `/storage/.config/thimsy/root`, an id a line) does not have the card it would go on, so each card gets one once and one the user deleted is not made ahead again. The files are asked for when an image is mounted and root's `ports-files` names another release (the SHA-256 of `programs.json`, or `.thimsy-pin`), or the copy in the image is missing or was cut; when all is ready that costs a checksum and four looks. **The game** that comes with PortMaster, Mr. Rescue, goes into `/storage/ports`, once (CU-PM-READY-3). `start` returns at once; a background shell waits for `sys.thimsy.boot.deferred_done` and for no drive to be `checking` in `volumes.json` (with programs on the games drive also for `ready` or `none` in `programs.json`), then for the mount of a drive's `Thimsy/PortMaster.img` when there is one (60 s each, `THIMSY_PORTS_WAIT_S`; else the next boot; while the wizard is up only 5 s for `nodrive` in `programs.json`, no games drive). `seed.py game` (`thimsy-portmaster`) copies as nano at the lowest priority, in a session of its own so that it gives way to a game (`thimsy-readahead --run -`): to `.thimsy-game.part`, synced, then renamed; only when 64 MB stay free. It marks the folder with `.thimsy-game`, and the plain folder also with root's `/storage/.config/thimsy/root/ports-game`, so a removed game stays away and a plain folder whose files moved into an image does not get it again. In a system whose programs are on the games drive the seed is PortMaster's own file's, so it runs through `/usr/libexec/thimsy/program run portmaster --`; when PortMaster is not on the card there is no game, and the next boot asks again. A game or folder of the same name is left alone. It adds the title to `gamelist.xml` and the cover to the ES-DE folder's `downloaded_media/ports/covers` when that `downloaded_media` exists | |
| `D62fwcheck` | the firmware pack's files against `firmware.json`, once per pack, in the background: `deferred-done` does not wait for it (The firmware pack, above) | |

## SSH (decision OA-3)

As on other handheld firmware: SSH is a switch, keys work, and only the
local network can connect unless the user allows any network. In dev images
root logs in with the password `thimsy` until the user sets another. Release
images have no default password (CU-PARITY-14-1, CU-FIRST-IMAGE-8): with only
a key set the password is locked, and with neither a password nor a key of
the user's own D50ssh warns, does not start SSH and exits 1.

The settings, for D50ssh now and Nano's settings later:

| What | Where | Values |
|---|---|---|
| SSH on | `persist.thimsy.ssh.enabled` in `persist.props` | `1` or `0`; unset: `1` on dev images, `0` on release images |
| Any network | `persist.thimsy.ssh.any_network` in `persist.props` | `1` allows every address; unset or `0`: local network only |
| Root's password | `/storage/.config/thimsy/ssh/root.hash`, 0600 | one line, a crypt(3) hash (`$6$...`); no file: `thimsy` in dev images, locked in release images |

`/storage/.config` is on the boot card's ext4 partition named `data`
(mounted at `/storage` by S00base), which updates do not rewrite, so the
switch, the hash, the host key and root's `authorized_keys` survive them.
D50ssh reads the switches when it starts: a change takes effect with
`D50ssh stop` then `start` (Nano's switch will do that). Sessions already
open stay open on stop.

**Password.** The text is never stored. `/etc/shadow` on the read-only root
keeps the image's root entry (locked on release images, empty on dev
images). While SSH runs, D50ssh writes `/run/thimsy/ssh/shadow` (0600, in a
0700 directory): the image's shadow with root's hash replaced by
`root.hash`'s, or, with none (or with the published one), by the hash of
`thimsy` built into D50ssh in dev images and by `*` in release images, and
binds it over `/etc/shadow`; `stop` unbinds it. If the unbind fails, the file stays
(with a warning), so the next start or password change still reaches the
bound `/etc/shadow`. A `root.hash` that is a link, or
holds anything but a crypt(3) hash (`$id$...` in `[A-Za-z0-9./$=]`), locks
the password (`*`) with a warning: keys still work. dropbear runs without
`-s`, so password logins work on every image; release images still run no
getty, so the password is in practice an SSH login only.

Nano sets it when a debugging switch needs one, and at any time in Developer
Options > Debugging Password (session.md, Debugging), both through
`thimsy-ssh-passwd`:

```
thimsy-ssh-passwd            asks twice on the terminal, without echo
thimsy-ssh-passwd --stdin    one line from stdin (for programs; never a command-line argument)
thimsy-ssh-passwd --default  removes root.hash: back to thimsy in dev images, no password in release images
```

It hashes with BusyBox `cryptpw -m sha512` (the password on a pipe), writes
`root.hash.new` 0600, syncs that file, renames it over `root.hash` and syncs
the folder (not every drive, which a copy to a slow card would hold up), then runs
`D50ssh password`, which rewrites the bound shadow in place if SSH runs. A
release image left with neither a password nor a key keeps listening with the
password locked, so nobody can log in until another is set, which works at
once; SSH does not start again without one. An empty password, two different
answers, or a `cryptpw` failure change nothing. `thimsy` is refused in a
release image, and in a dev image it is the same as `--default`: a hash of it
kept there would count as the user's own after an update to a release image.
It exits with 3 for that refusal, 2 for a wrong call and 1 for any other
failure, a password of more than 100 bytes among them (dropbear takes no
longer one). Open sessions stay when the password changes (CU-DEBUG-PASSWORD-3).

**Local network only.** dropbear has no address list, so D50ssh runs it in
inetd mode under BusyBox `tcpsvd`, which starts `ssh-gate dropbear -i ...`
for each connection with the peer in `TCPREMOTEADDR`. The gate runs dropbear
only for 10/8, 172.16/12, 192.168/16, 169.254/16, fc00::/7, fe80::/10
(any `%interface` dropped), and IPv4 peers in IPv6 form
(`::ffff:a.b.c.d`), and takes a bare `a.b.c.d` with no port too; anything
else, or no address, gets the connection closed
with nothing sent. With `any_network=1` the gate still runs, and drops only
the ranges (`THIMSY_SSH_REACH=any`).
The device itself is always refused (ROOT-ORDERS-7): loopback, and every
address the kernel lists as the device's own (`/proc/net/fib_trie` and
`/proc/net/if_inet6`), so a game or an app cannot reach root's login from the
inside. A list that cannot be read refuses the connection. This
needs no netfilter in the kernel or `nft`/`iptables` in the image, and fails
closed. A peer on the same network that reaches the device's global IPv6
address comes from a global address too, and is refused unless any network
is allowed. tcpsvd serves at most 10 connections at once (`-c 10`).

D50ssh starts, stops and changes the password one at a time, under
`/run/thimsy/ssh.lock` (`flock` on fd 9); tcpsvd's pid is in
`/run/thimsy/ssh/tcpsvd.pid`, trusted only while `/proc/PID/comm` is
`tcpsvd`. A start while tcpsvd runs does nothing. A tcpsvd that cannot
listen (port 22 taken) exits at once with an error: start then warns,
unbinds the shadow and exits 1.

**SFTP.** `scp` from OpenSSH 9 on, WinSCP and FileZilla use it: dropbear
starts `/usr/libexec/sftp-server` (gesftpserver) inside a session that is
logged in, so it is on and off with SSH. D50ssh gives tcpsvd
`LANG=en_US.UTF-8`, which dropbear hands on: in the C locale the server ends
the session at the first file name that is not ASCII. New files cannot be
put on an ext drive whose `ownership` is `idmapped` this way, as root has no
id there (`session.md`, Drives).

The residual risk OA-3 accepts, in dev images only: while SSH is on with the
default password, anyone on the same local network can log in as root.

## The games partition (E.6, decisions I39, I44, OA-2 and OA-9)

The written image has GPT entries 1 to 5 (`uboot`, `boot`, `root`, `data`,
`info`) and leaves the rest of the card unallocated. `info` is a FAT with a
README and the firmware pack (64 MiB on RK3566, 744 to 808 MiB; 1 MiB on
QEMU), the one entry Android's vold mounts on a fresh card (E.6, OA-2,
DEVICE-CATALOG.md 6.1). `D60firstboot`, on the boot disk only and never on an
eMMC:

R. if the disk GUID or the unique GUID of an image entry (`uboot`, `boot`,
   `root`, `data`, `info`) is still name-based (version 5, the value the
   image pins for its release and device), replaces each with a random
   one from `/proc/sys/kernel/random/uuid` (`sfdisk --disk-id`, `sfdisk
   --part-uuid`), one write per GUID, before any other write. A GUID the
   kernel gives that is not version 4, or that the disk already has, is
   refused with a warning; whatever is left is tried again at the next
   boot, and the other steps still run;
0. if the backup GPT sits at the image's end rather than the card's (more
   than 1 MiB short), `sfdisk --relocate gpt-bak-std`;
1. if there is no entry 6: creates it with `sfdisk --force -N 6`, starting
   2 MiB (`GAP_MIB`) after the first 1 MiB boundary after the end of the last
   entry (so a spare area between entries is never used; 810 MiB on
   RK3566's cards, 747 MiB on QEMU's disk), and running to the end of the
   card, typed **Linux reserved**,
   named `games`; not if less than 64 MiB is free. Unless the old library is
   there (re-adoption, below);
   `--force` because the disk is in use (root and `/storage` are mounted):
   sfdisk refuses otherwise. Then the kernel is told of entry 6 alone, below;
2. `mkfs.exfat -L THIMSY` on it, then `sync`; then, when the image has the
   pack-in games (`/usr/share/thimsy/pack-ins`, package `thimsy-packins`;
   CU-W40-D9b-1), mounts the new exFAT at `/run/thimsy/boot/firstboot.seed`,
   copies `ROMs/` and `ES-DE/` onto it, `sync`, unmounts it, and reads the
   exFAT's serial (byte 100 of its boot sector as `XXXX-XXXX`, the folder
   thimsy-session mounts it at; read through the partition's own node, which
   `mkfs.exfat` wrote through, since the disk's node has a cache of its own).
   The entry is still Linux reserved, so nothing else mounts or scans it
   meanwhile. A failed mount or copy is logged and the steps go on. In a
   system whose programs are files on the games drive (`programs.json`;
   `linux/docs/programs.md` 2 and 5) this step copies the bundle instead,
   below;
3. `sfdisk --part-type <disk> 6 EBD0A0A2-B9E5-4433-87C0-68B6B72699C7` (basic
   data) and `sync`. Then, when the pack-in games were all copied and Nano
   has no box art index or an empty one, Nano's index
   `/data/system/nano_scrape/index.json` is written from `nano-index.json`
   with `@GAMES@` replaced by `/storage/<the serial>`, and
   `sys.gammaos.nano.scrape_reload` is set. Only after the retype: a power
   cut before it makes the next boot format again, with a new serial, and an
   index written for the earlier format would be kept as Nano's own and name
   a folder that never comes (round 2, S2). Before the retype, when the
   pack-in games were copied, root writes the serial to
   `/storage/.config/.thimsy-packin-index.pending` (0600, root's folder) and
   syncs: a cut between the retype and the index, or a failed index write,
   leaves that marker, and a later boot with entry 6 basic data and named
   `games` writes the owed index (`recover_index`, CU-W40-D9b-2) once the
   marker's serial is still the partition's, then removes the marker. A
   marker naming another serial, or no serial, is dropped; one whose serial
   cannot be read that boot is kept for the next. An adopted library has no
   marker and still gets nothing. Last, `change` into the partition's `uevent`
   so the session looks at it again.

   The index is in nano's tree, and Nano and its games run by now, so root
   gives no path into that tree to anything (round 2, P5). The script goes
   into `/storage/.config/thimsy` (root's), then `cd -P data/system`, and
   stops when the folder it is in is not the config folder's `data/system`
   (a link on the way); it makes a missing `nano_scrape` 0700 by the umask
   and gives it to `nano` with `chown -h` (one that is there keeps its mode
   and owner; a link is refused), and goes into it the same way. The new
   index is written in `/storage/.config/.thimsy-nano-index.tmp` (root's
   folder, same filesystem), 0600 and given to `nano` there, and gets its
   name by `rm -f index.json` and `ln -n` from inside the index folder:
   neither follows a link under that name. Reading an existing index to see
   whether it has games is the one open of a nano-owned name left;
4. once entry 6 is basic data and named `games`, retypes entry 5 **Linux
   reserved** if it is still basic data and named `info`. Its FAT stays as
   it is under the new type. From then on `games` is the card's one entry
   vold mounts, so Android shows one volume, not two.

**The bundle (CU-PROGRAMS).** The programs and the pack-in games come in the
written image as one tar archive, behind the image's own partitions in the
space entry 6 gets, and `/usr/share/thimsy/card-layout` says where
(`bundle.start` and `.copy`, `.size`, `.id`). After `mkfs.exfat`, which leaves
it as it is, `seed_bundle` compares the archive's `id=` line with the
system's, makes sure that the copies end before the archive begins (the kernel
fills a new exFAT from the front), and unpacks it at the lowest priority
through `tar`, in pieces of 8 MiB, with a line `10 %` to `90 %` in the setup
log. Then it unmounts and mounts the drive again and compares every program
with `/usr/share/thimsy/programs.sha256`. A copy that is not whole is made once
more on a new exFAT; what is wrong after that is deleted, and the drive
is used without it (Settings > Programs can get it back). An archive that is
not there, is another system's or would be reached: a warning, and a drive
without programs. Until the retype the archive is only read, so after a power cut
the next start does the whole step again. `rcD` waits for this step, some
minutes; the session waits 300 s for `rcD` and then goes on without it.

**Telling the kernel (CU-FIRST-BOOT-5, -6).** The kernel re-reads a whole
table (BLKRRPART: sfdisk after each write, BusyBox's `partprobe`) only while
no partition of the disk is open, and answers "Device or resource busy" on
the card Thimsy runs from. One partition it does not have yet it takes at any
time (BLKPG_ADD_PARTITION). So D60 runs `partx --add --nr 6 <disk>`
(util-linux) after making the entry, before the format, and goes on only when
`/dev/<partition 6>` is there and `/sys/class/block/<partition 6>/start` is
the entry's start: a partition 6 the kernel remembers from an earlier table
is never formatted. The games drive is then ready at the first start. An
adopted library is given to the kernel the same way. If the kernel does not
take it, the log says "finishing at the next boot", the setup page says "The
games drive will be ready after a restart.", and the next boot goes on from
the table below, with the partition in the kernel's list from the start.

Every sfdisk write has `--no-tell-kernel`: the re-read can't work here, and
sfdisk would wait 250 ms and sync every filesystem before each try (up to ten
writes at a first start). It still syncs the disk itself. Nothing after a
write waits for the kernel's view: the session reads an entry's type and name
from the GPT on the disk when it sees the `change` of step 3, and a partition
added this way has no `PARTNAME` or `PARTUUID` in its uevents until the next
boot. All of this runs in the background after Nano's first frame. The setup
wizard's "Configuring Thimsy..." page is what waits for it.

The state is read from the GPT (`sfdisk --dump`) on every run:

| Entry 6 | Action |
|---|---|
| missing, a THIMSY exFAT at the start | step 0, then re-adoption (below), then step 4 |
| missing | steps 0 to 4 |
| Linux reserved, named `games`, a FAT or ext4 at the start | the player's library (below): retyped basic data, not formatted, then step 4 |
| Linux reserved, named `games` | ours, not finished: steps 2 to 4 (formatting again is safe: nothing but a cut pack-in copy can be on it) |
| basic data, named `games` | the owed pack-in index, if its marker is there (step 3); step 4 if entry 5 is still `info` and basic data, else done |
| anything else | the user's: left alone, and `info` too |

So at no moment is there a basic-data entry without a complete filesystem,
and a power cut at any step leaves a state the next boot finishes. The
tests cut the power before and after the first GUID write and each of the
five other steps, and in the middle of the format, and check both. A cut
inside one sfdisk write can tear the primary GPT (libfdisk writes the
backup first, then the primary entries, then the primary header); U-Boot
then reads the backup, and the kernel does too because the command line has
`gpt` (tools/fit.py, run-qemu.sh). D60 ignores TERM while it holds `/run/thimsy/boot/firstboot.lock`,
and rcK waits up to 10 s for the lock before it signals everyone, so a
shutdown never cuts the write (review finding device-safety-1). The pack-in
copy runs under the lock too and can take longer than 10 s; a shutdown that
cuts it leaves entry 6 Linux reserved, so the next boot formats and copies
again. The bundle's copy runs at the lowest priority, but at the usual one
when the setup wizard is on the screen and waits for it (CU-SETUP-WORK-2);
when setup ends first, the reading gives way from the next piece on.
It takes minutes, so `D60firstboot stop` (from
`rcK`, before it waits for the lock and at each look) ends it: it makes `/run/thimsy/boot/firstboot.stop`, which the copy
looks for before each piece and each check, and entry 6 stays reserved.

### The GPT GUIDs (OA-9)

Each device's image for a release carries fixed GUIDs (the disk's and each
entry's), name-based from the release, the device id and the entry's name
(`tools/gpt_check.py`'s `pinned_guid()`, set by `post-image.d/30-genimage.sh`
through `tools/card_image.py cfg`), so a rebuild is byte-identical. Every
card written from that image with Etcher or `dd` then has the same GUIDs,
and two such cards in the ARC's two slots share `root=PARTUUID=`. Step R
gives the boot card its own at its first boot; they never change after
that, updates included. A card the installer wrote already has random
(version 4) ones and is left as it is.

Nothing that already ran needs the old values. U-Boot reads entry 3's
GUID for `root=PARTUUID=` afresh on every boot (`board/rk3566/uboot/boot.cmd`),
QEMU boots `root=/dev/vda3`, there is no fstab, and S00base has recorded
the boot disk in `/run/thimsy/bootdisk` before D60 runs. sfdisk changes the
table on the card, not the kernel's list: `PARTUUID=` in the uevents keeps
the old value until the next boot, which matches the command line of this
boot, and the next boot's command line carries the new one.

Left open (OA-9): two never-booted cards from the same image in both slots
on the very first boot. The kernel mounts one of them, S00base takes that
one, and only it gets new GUIDs; the other keeps the image's until it boots
alone. The user docs say to boot a new card alone first, or to use the
installer.

### Re-adoption (review finding device-safety-2)

An entry 6 that is `missing` is also what a card looks like when the PC
installer has written a used Thimsy card again and kept its library (a repair, or a release that asks for it). The image's partitions end 1 MiB after `info` (genimage.cfg's
`size = 809M` on RK3566, `746M` on QEMU) and games starts
1 MiB after that. An image without programs ends there as well, its backup GPT in its last 33
sectors, so it leaves the old library's exFAT whole, boot
region (sectors 0 to 23: main and backup boot regions) and all. An image with
programs behind its partitions (`programs.md` 2) has text over those sectors:
the installer leaves it and the programs out on a card with a library; any
other program that writes the image **erases the library** (CU-PROGRAMS-7), and
D60 then makes a new drive. The re-written image brings back `info` as basic data and the image's pinned
GUIDs, so steps R and 4 run again too.
`tools/gpt_check.py` holds both sides: a written image must end exactly
1 MiB after its last entry, or after the programs (`--bundle`), and a booted card's games entry may not start
before 2 MiB after it.

Before step 1, D60 reads the boot sector at the computed start (`dd`, `od`).
If it says `EXFAT   ` at byte 3, ends in 55 AA, has sane shifts and lengths,
and the first cluster of the root directory has the allocation-bitmap (0x81)
and up-case-table (0x82) entries (a complete exFAT), D60 creates entry 6
over the filesystem's extent (`VolumeLength` shifted by
`BytesPerSectorShift`, clamped to the card's last usable sector), typed
**basic data** at once and named `games`, logs it with the volume's label,
and runs no `mkfs`. The label does not matter (review finding
linux-host-impls-4): a library the user renamed or cleared on a PC, or one
under 64 MiB, is adopted as it is. That is one sfdisk write: a power cut
leaves either no entry 6 (adopted at the next boot) or the adopted entry,
and the filesystem was complete before the entry existed, so a basic-data
entry still never lacks one. When `dd` or `od` fails, D60 creates nothing,
warns (`could not read ...: trying again at the next boot`) and exits with
an error: a read error never formats a library.

A library on FAT or ext4, the other kinds the session mounts, is kept too:
the player formatted the games drive on a PC, where Windows proposes FAT32
up to 32 GB. D60 looks for one (`other_library`) just before `mkfs`, at the
start of the Linux reserved entry 6 it made or found, and then only retypes
the entry. So a power cut anywhere leads to the same look at the next boot,
and it also holds for a card from an older installer, which knew exFAT only
and left such a drive under a reserved entry. The installer now makes the
same tests (`sdcard.rs`, `other_library`: change both together) and writes
the entry as basic data itself. D60 makes nothing but exFAT, so what it
finds there is never its own cut format. An ext4 superblock counts only as
the first of its filesystem (block group 0).
Step 1 looks for one as well: over such a library it gives entry 6 a size up
to the last usable sector, as the installer does. Without a size sfdisk ends
the entry on a whole MiB, up to 1 MiB short of a filesystem that fills the
installer's entry, and the kernel does not mount an ext4 that is longer than
its partition.

Anything else at the start (an exFAT boot sector without its root
directory, NTFS, which the games drive never is, zeros) is formatted as at
a first boot, so a second-hand card still gets a fresh library. Not
covered: a format that was cut after the root directory's entries were
written and then re-written over (its half-made exFAT is adopted; the
session's fsck then sees it).

The partition is the alpha's library drive by default (I44): the
session's volume policy accepts the boot disk's `games` partition and no
other boot-disk partition (F.1); Nano chooses it. `info` is never a drive
on the boot disk, whatever its type: the policy takes only the basic-data
partition named `games` there.

## Shutdown

`rcK` (CU-SHUTDOWN): quick RCU on; `wpa_cli` gets TERM (KILL just before the others' TERM if it stayed);
the game's process group (`sys.thimsy.game.pid`) gets TERM, 3 s, KILL;
`D20sound stop` saves the mixer; every other process, the services too, gets TERM at once,
up to 5 s, then KILL and up to 1 s, both by the clock and one look longer at most (a frontend needs time to exit cleanly, and a program that is
left keeps files busy; one that has ended and waits for its parent does not count);
`thimsy-swap off`, which with a file on the games drive in use reads back what is still swapped and
deletes it, and else only takes the cover and the folder off the drive, 20 s at most (`THIMSY_SWAP_OFF_TENTHS=200`, tenths of a second, in
`init.conf`); `sync`;
drives under `/storage` (and the new games drive on
`/run/thimsy/boot/firstboot.seed`, when `D60firstboot` left it there), every
other mount of the data partition (`/root`, which `S00base` binds) and then
`/storage` unmounted, a mount that will not go remounted read-only; the backlight off.
Every wait ends when what it waits for has happened.

Then `rcK` runs `poweroff -f` or `reboot -f` itself: which one is in `/run/thimsy/boot/shutdown`,
written by thimsy-session. BusyBox init would first signal the programs that are gone and wait
two times 1 s. Without that file (`reboot` at a root shell, Ctrl-Alt-Del) init ends the device.

The time each step took goes into the kernel's log (`rcK done: ...`; a development image keeps it
through a restart, in `crash/console-ramoops-0`) and into
`/storage/.config/thimsy/root/last-shutdown`. The next start's `rcD` moves that line into its
`boot.log`: `rcD: last shutdown: poweroff at 812.40 s, asked for at 811.89 s (0.51 s): games closed 0.00,
init 0.03, sound 0.02, programs (last thimsy-session) 0.41, written 0.02, drives 0.03`. "last" is the
program waited for last; "killed" stands behind the names of all that did not end by themselves. The time in
brackets is all of it up to that line. Closing `/storage` comes after the line is
written, so that time is in the kernel's log only.

## Test seams

Every path the scripts touch is `$R/...`, with `R=$THIMSY_ROOT` (empty on a
device), and every program they run is `"$TOOL"` from the library, replaced
by `$THIMSY_TOOLDIR/<name>` when that file exists. `rcK` sends no signal
when `THIMSY_ROOT` is set. Redirections to `/dev/null` stay real.

`linux/tests/test_rcs.py` builds a fake root: `/proc/cmdline`,
`/proc/self/mountinfo`, `/proc/mounts`, `/sys/class/block` with an eMMC
(`device/type` `MMC`, Android's table with an entry named `data`), the boot
card in slot 1 and a second card in slot 2 that also has a `data`
partition (optionally a clone with the same PARTUUIDs). Disks are JSON
files under `$R/dev/` that the fake `sfdisk` and `mkfs.exfat`
(`rcs_fake_tool.py`) read and write; the fake kernel view is regenerated
from them as the kernel would at boot, and the fake `partx` adds one partition
by the kernel's rules (refused when it has that number or the range overlaps;
no `PARTNAME` or `PARTUUID`). The fake `sfdisk` never changes it. A disk may also have
bytes, a sparse file `$R/dev/<disk>.img` that the fake `dd` reads for
`if=$R/dev/<disk>` and the fake `mkfs.exfat` writes a small exFAT into (the
re-adoption tests). Other tools are small sh fakes that log their
arguments. A power cut makes every later tool call
fail without effect; the test then "reboots" (empties `/run`, re-reads the
tables) and runs the script again.

Run:

```
py -3.12 -I -m unittest discover -s linux/tests -t linux -p test_rcs.py      (Windows)
python3 -I -m unittest discover -s tests -t . -p test_rcs.py                 (WSL, in linux/)
py -3.12 -I linux/tools/check_rcs.py
```

The scripts run under BusyBox sh when it is installed, else `/bin/sh` (dash
on Ubuntu), or `THIMSY_SH`. On Windows they run under Git for Windows'
`sh.exe`, which cannot make symbolic links here, so the S00base, rcS and
30-permissions tests skip there; everything else runs.

## Not verified

Nothing here has run on a device. The first image started in QEMU
(2026-12-25): rcS, the services and D60's table writes on the mounted card
ran; sfdisk's re-read was refused, which the `partx` step answers. That step
is checked against the sources of util-linux 2.41.5 and Linux 6.12, and has
not run in an image yet: `linux/tests/qemu/test_qemu_boot.py` checks it.
Also open: that `PARTUUID=` appears in partition uevents on the pinned kernel
(only the fallback after the mounted root needs it); the RK817 control names;
the time `rcS` takes on a device; the boot screen on a panel (only its host tests ran), and QEMU's
`/dev/fb0`, which may have another pixel layout: `thimsy-splash` then ends and says so. For SSH: BusyBox's `TCPREMOTEADDR` format (`[v6]:port`, with
`%interface` on link-local peers), dropbear's inetd mode and password logins
in Buildroot's recipe, and `cryptpw -m sha512` reading the password from a
pipe are written from memory of their sources (guess), not checked against
the pinned versions or run.
