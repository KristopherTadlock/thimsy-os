# thimsy-session

`thimsy-session` is the Linux image's session manager (IMPLEMENTATION F.1). BusyBox init starts it
from `/etc/inittab` and starts it again if it dies:

```
::respawn:/usr/libexec/thimsy/session
```

It starts and supervises Nano, starts every game (Launches, below), owns drives and volumes, reads
the power, volume and lid keys and the quit hotkey, puts the device to sleep, starts the deferred
services after Nano's first frame, and carries out Nano's requests. It is C++17 in `linux/src/thimsy-session/`: pure cores under `src/core/`
(tested on the host with a fake clock) and a thin I/O layer under `src/io/`, wired by one epoll loop
in `src/Session.cpp`. MIT.

Nano talks to it through the config store (libthimsy, IMPLEMENTATION B.3) and one file,
`/run/thimsy/volumes.json`. **This document is the contract for both**: Nano's Linux `Volumes` and
`Power` implementations (G7) read and write exactly what is described here.

## The contract with Nano

### `/run/thimsy/volumes.json`

Written atomically (temp file and rename; readers never see half a file) whenever anything in it
changes, and once at start (with an empty list), so it always exists while the session runs. After
each write the session sets `sys.thimsy.volumes.serial` to a new, larger number: watch that key
(or the file) and re-read the file when it changes.

The list at start is empty whatever is plugged in: the drives that were in at boot are announced
only when the deferred services run, after Nano's first frame (`D10cards`, below), and a first boot's
games drive later still (`D60firstboot`). A reader that needs "these are the drives", not "the
drives so far", also waits for `sys.thimsy.boot.deferred_done`: the session sets it `1` when it
reaps rcD, after reading the uevents that were waiting then, so the list already holds what
D60firstboot announced. A reader that needs only the drives, not the rest of rcD's work, may take
`sys.thimsy.boot.drives_scanned` instead: rcD holds most of its scripts back until Nano's menu shows, and
this key does not wait for them. It is `1` once D10cards has said that every drive is announced
(`sys.thimsy.boot.cards_sent`), the session has read those uevents and the boot card's games drive is among
them; on a first boot, which has none yet, it comes with `deferred_done`. rcD's own `/run/thimsy/boot/deferred-done` (`init.md`) is written after
the last deferred script but before the session's loop has read that event, so it is not the
signal. Nano's ROM seeding waits for either key (`Volumes.h`, `drivesSettled` and `firstScanDoneIn`;
with no breadcrumbs folder it does not wait, and it stops waiting 300 s after `deferred-start`).

```json
{
  "version": 1,
  "volumes": [
    {
      "id": "9602-C755",
      "state": "mounted",
      "path": "/storage/9602-C755",
      "media_rw": "/mnt/media_rw/9602-C755",
      "dev": "/dev/mmcblk1p6",
      "disk": "mmcblk1",
      "partition": 6,
      "fs": "exfat",
      "label": "THIMSY",
      "kind": "sd",
      "boot_disk": true,
      "read_only": false,
      "size_bytes": 60129542144
    }
  ]
}
```

| Field | Meaning |
|---|---|
| `version` | `1`. A reader refuses a larger version it does not know. |
| `volumes` | One entry per partition (or partitionless disk) that is a drive by the policy below, sorted by kernel name. Partitions that are not drives (the eMMC, the boot card's system partitions, a half-made games partition) never appear. |
| `id` | The drive's id, `<VOLID>` of plan 7.3: the FAT or exFAT serial as `XXXX-XXXX`, the NTFS serial as 16 hex digits (both upper case, as vold and blkid print them), or an ext4 UUID (lower case, dashed). Empty when the state is `unsupported` or `no_id`. |
| `state` | `checking` (the filesystem check runs, or an NTFS drive's mount), `mounted`, `ejected` (unmounted by an `eject` request; it stays listed until the card is removed), `check_failed`, `mount_failed`, `unsupported` (no FAT, exFAT, NTFS or ext4 filesystem, or one locked with BitLocker: `error` says so), `no_id` (an all-zero or missing serial: plan 7.3 forbids using it), `duplicate` (a clone: another drive has the same id and is the one used, so this one is ignored until that one goes, or its check or mount fails; OA-64 A54, replacing decision 17's refusal of both. The one used is the one attached first; at start, when the drives arrive in name order, the lower slot). Only `mounted` drives may be used. |
| `path` | The mount point, `/storage/<id>`. It is a permanent directory on the data partition, made immutable (`chattr +i`) so nothing can be created in it while the drive is out: check `state`, and before writing compare the `st_dev` of `path` with `/storage`'s (plan 7.3). |
| `media_rw` | The root-side alias, `/mnt/media_rw/<id>`, a symbolic link to `path` while mounted (B.5). |
| `dev`, `disk`, `partition` | The block device, its disk, and its partition table entry (0 for a partitionless disk). |
| `fs` | `vfat`, `exfat`, `ntfs` or `ext4` (ext2 and ext3 show as `ext4`). |
| `label` | The filesystem label (exFAT's volume label entry; FAT's root-directory label, else the boot sector's; ext's). Bytes that are no UTF-8 (an ext4 label cut at 16 bytes) are U+FFFD. |
| `kind` | `sd`, `usb`, `virtio` or `other`. |
| `boot_disk` | On the card Thimsy booted from. The boot card's `games` partition is the default library drive (decision I44). |
| `read_only` | The device is read-only (a card's lock switch): mounted `ro`, never checked. Also set when a mounted drive's device turns read-only while it is in (worn-out flash), and for an NTFS drive that Windows left unclean. |
| `read_only_why` | Only for an NTFS drive that is read-only although the device could be written (CU-DRIVERS-4): `unclean` (it was not removed safely, or Windows still has work to do on it) or `hibernated` (the Windows on it is hibernated). `CardNotice` tells the player, once for each time the drive is put in. |
| `size_bytes` | The partition's size. |
| `ownership` | Only for a mounted ext2/3/4 drive that is not read-only (OA-29, below): `nano` (its top folder belongs to `nano`, uid and gid 1000: as it was made, or after `take-ownership`), `idmapped` (an idmapped mount shows the drive's owner as `nano`; the drive itself is unchanged), `needs_decision` (no idmapped mount could be made: the drive is mounted read-only until the user agrees to `take-ownership`; Nano should ask, and send `keep-read-only` if the user declines), `declined` (read-only: the user declined, and the session keeps that per drive id, so Nano does not ask again at each insert; `take-ownership` still works when the user asks for it), `fs_error` (the filesystem went read-only by itself, as ext4's `errors=remount-ro` does: read-only, nothing to ask; `error` says so). |
| `error` | Present when there is something to say: why a check or mount failed, which drive a duplicate is a clone of, that an eject failed because the drive is busy. |
| `wrong_table` (beside `volumes`) | Only when there are any: the disks that show nothing because of their partition table (CardNotice, below), by kernel name. |

### Requests: `sys.thimsy.session.request`, `sys.thimsy.session.taken` and `sys.thimsy.session.done`

Nano writes a request into `sys.thimsy.session.request`; the session says in
`sys.thimsy.session.taken` that it has read it, and answers in `sys.thimsy.session.done`.

```
request   [<seq>:]<verb>[:<arg>]
taken     <seq>              (0 when the last request read had none)
done      <seq>:ok
          <seq>:error:<why>
```

`<seq>` is a decimal number that Nano increments per request. The session acts on every write of the
key (it watches the file, so writing the same text twice is two requests), except that a numbered
request that repeats the last one handled (the same `<seq>`, verb and argument) is ignored: that is
one write seen twice. Nano takes its next `<seq>` from the key's value (that number plus one, or 1
when the value has none), so the last request is remembered only while the key has held nothing
else: an unnumbered request (one written by hand), a value that is no
request, or an empty key forgets it, and the `1:` that Nano then writes is acted on. Without a
`<seq>` the answer starts with the verb instead (`quit-game:error:no game`). Values follow the
store's limit of 91 bytes.

The session is away from the key for a second or more while it wakes the device or mounts a card, and
the key holds one value. So Nano keeps the numbered requests that `taken` does not cover yet in front
of its next one, one a line, oldest first (`14:wake`, `15:perf:stock`, `16:launch`), without those the
new one replaces (an older volume or performance mode, a sleep before a wake) and, over 91 bytes,
without the oldest. The session carries the lines out in order, and none twice. A request written
by hand without a number replaces what waits. A session that starts takes what the key holds
as read. A `wake` that waits when the steps of a sleep reach the suspend cancels the suspend: Nano's
home woke on a second Power press meanwhile.

**padd's requests** are in a key of their own, `sys.thimsy.padd.request`, so that neither program erases
what the other asked while the session was away: `quit-game`, `wake` (the dock wake),
`browser-cursor:<on|off>` and `pad-shell`, as lines `<n>:<verb>[:<arg>]`, oldest first. `<n>` is padd's own
count, which it takes from the key, so a padd started again goes on from it. padd adds its next line behind
those there and drops the oldest over 91 bytes; the session carries out the lines above the last number it
read, and a session that starts takes what the key holds as read, so an old quit or command never runs
late. They get no answer (`done` is Nano's); a refusal is in the session's log (`not done: error:<why>`).
When both keys hold something, padd's lines go first: a quit before what Nano starts next, a wake before its
next sleep.

| Verb | Does | Answer |
|---|---|---|
| `sleep` | Sleep now (below), or doze while the scraper runs. | `ok`, written before the device sleeps |
| `poweroff`, `reboot` | The orderly shutdown (OA-17, SESSION-POWER): sets `sys.thimsy.shutdown_started=1`, stops restarting anything, closes a running game and waits for it: under a stage, the stage's `close` on the launch channel (its ladder: QUIT or SIGTERM, SIGTERM once launch.json's `close_grace_ms` is over, 3 s without it, `cgroup.kill` 3 s after that), waited for at most that grace and 4 s, so 7 s by default and 19 s for Joey64; the longest of the active and parked launches' (STAGE-2, W40-D1, CU-JOEY64-LINUX-13); with no stage, SIGCONT and SIGTERM to its group, SIGKILL 3 s later, waited for at most 4 s. The wait is for the launches' ends, parked ones included, also when none is in front. Then it syncs, then writes `/run/thimsy/boot/shutdown` (which of the two, when it was asked for, when nothing was open any more) and runs BusyBox `poweroff` or `reboot` (init then runs `rcK`, which ends the device itself, CU-SHUTDOWN); if that program fails, the session says so in the kernel log and sends init its signal itself. From the first step on every other request is answered `error:shutting down`, and no sleep starts. | `ok`, written first |
| `quit-game` | The running game's process group (`sys.thimsy.game.pid`): SIGCONT and SIGTERM, then SIGKILL after 3 s. The fallback where no stage runs or its channel takes nothing (padd's profile quit, PADD-ROUTER). | `error:no game` when none runs |
| `launch` | Starts the launch `/run/thimsy/launch.json` describes, once Nano has exited (Launches, below; the Launch module's verb). | `ok` once the stage (or, with no stage, the game) runs; `error:...` when the file or its definition is refused, a launch already runs, or Nano does not exit within 5 s (20 s with the software GPU driver). Nano has exited by then; the answer is for the log and for other requesters. A refused file or definition also leaves the `launch_failed` notice for the home that starts next. `launch:failed` only leaves that notice (`ok`): Nano's Launcher asks it for a launch it could not hand over |
| `next` | Starts the next game `/run/thimsy/launch.json` names in the running launch, only while its stage is `Between` (a switch from the Quick Menu over a game: Launches, "A switch"; the Launch module's verb). `next:park` instead starts it once the running, kept launch has parked ("Parked launches"). | `ok` once the stage has the new game's pid (`spawned`); `error:not between games` when the launch is not between games (nothing is sent to the stage), or `error:<why>` when the file or its definition is refused or the spawn fails in `Between`, and the session then sends the stage `close`, which ends the launch (status 4, the home with the `launch_failed` notice) |
| `browser-cursor:<on\|off>` | Shows Nano's banner "Cursor mode on" or "Cursor mode off" over the browser, as gammapad does on Android; thimsy-padd asks for it when Select + A changes the mode (CU-GROUP-PARITY-B-5). Nothing is done to the launch. | `ok`; `error:no browser runs` when the running launch is not a browser; `error:browser-cursor takes on or off` |
| `eject:<id>` | Unmounts a mounted drive fully (`umount`, never a remount: plan 7.3); `state` becomes `ejected`. | `error:...` when there is no such mounted drive or it is busy |
| `scrape` | Starts `thimsy-nano-scrape` unless it runs (as `sys.gammaos.nano.scrape_run` does). | `ok` |
| `restart-nano` | Stops Nano and starts it again at once, with SIGKILL 5 s after the SIGTERM if it is still there. A launch Nano has asked for by then still starts, and Nano comes back after it. (Nano's own ask when Display > Screen Orientation changes the home's turn on the panel, ORIENT CU-W40-D4-2.) | `ok` |
| `brightness:<0-100>` | Sets every backlight (a two-panel device has two) to that share of its own `max_brightness` (0 is off; anything above 0 is at least 1), as nano-144's `NanoBacklight.h` drives every node. | `ok`, or `error:...` without a backlight, or the first one that could not be set |
| `volume:<0-100>` | Sets the volume of the output that plays now to that level, as the volume keys step it (amixer on the output's mixer), without Nano's volume bar (DUAL-PANEL-b2, CU-DUAL-PANEL-6: the Control Center's slider). The level is persisted, and Nano's mirror (`persist.gammaos.nano.volume` out of `volmax`) written, 1 s after the last request, as the keys' are. | `ok` |
| `take-ownership:<id>` | For a mounted drive whose `ownership` is `needs_decision` or `declined`, once the user agreed (OA-29): chowns the drive's top folder (only that folder) to `nano` and mounts the drive again writable; `ownership` becomes `nano`, and a kept `keep-read-only` for the drive is dropped. | `error:...` when there is no such mounted drive, it has no decision pending, its filesystem is read-only after an error (`fs_error`), or the change failed (the drive then stays read-only, shows `fs_error` if its filesystem turned out read-only, or shows `mount_failed` if it lost its mount) |
| `keep-read-only:<id>` | For a mounted drive whose `ownership` is `needs_decision` (or already `declined`), once the user declined (OA-29): the drive stays read-only and its `ownership` becomes `declined`, now and at every later mount of that id (saved in `/storage/.config/thimsy/keep-read-only`, Files). | `error:...` when there is no such mounted drive or it has no decision pending; `error:the choice could not be saved` when that file could not be written (the drive is still `declined` until the session restarts) |
| `update`, `update:<path>` | The Update module (Modules, below; CU-UPDATER): runs `thimsy-update apply` on an update file under `/storage` (`<path>`, else `sys.gammaos.ota.package`, else the first line of `/run/thimsy/update/source`, read only when that name is a regular file of at most 8 KiB, never through a link, and never repeated in the answer), which prepares it on the games drive for the next start (`linux/docs/update.md`). Nano asks for it with `sys.gammaos.ota.prestage=1` (its control keys' row). Progress is in `sys.thimsy.update.state` and `.progress` (Other keys). | `ok` once started; `error:...` for an update already being written (the state is left to it), a path that is not an update file under `/storage` or a missing file (state `failed:nofile`), or an update still being settled (state `failed:busy`) |

The Programs module's verbs are `programs:look`, `programs:remove:<group>` and `programs:get:<group>` or
`programs:get:*` (`linux/docs/programs.md` 4.3).

A malformed numbered request is answered `<seq>:error:<why>`; a malformed unnumbered one only logged.

Session modules add verbs of their own (Modules, below). A request the table above refuses goes to
the module whose verb prefix matches it, so `perf:max` or `reboot:safe` reach their module while
`sleep` and `eject:<id>` always stay the session's. A verb no module claims gets the table's error,
as before. An unnumbered module request is answered with its prefix (`perf:ok`). SESSION-SYS's verbs
(`perf:`, `factory-reset`, `set-time:`, `sync-time`, `reboot:safe`) and the radios' (`wifi:`, `bt:`) are
listed under System modules.

### Other keys

| Key | Who writes it | Meaning |
|---|---|---|
| `sys.thimsy.nano.first_frame` | Nano | `1` once its first frame is on screen: the session starts the deferred services (once per boot) and notes when that Nano was first on screen (the launch-loop hold-back). The session sets it to `0` before each Nano start. |
| `sys.thimsy.nano.menu_shown` | Nano | `1` once the first frame of its menu is on the panel, a second or more after `first_frame` (whose frame is Nano's splash); also as Nano gives the display up after a single frame, as a Quick Resume start may. Written once per boot and never cleared, so a Nano back from a game does not write it. The boot screen ends (`linux/docs/init.md`), Perf ends the boot's clocks, and Update settles or, on an update's trial, begins to wait for the commit (Update, below). |
| `sys.boot_completed` | Nano | `1` at the same moment as `first_frame` (its control keys, G9-11): Nano gates sleep and its idle work on it. The session never writes it. |
| `sys.thimsy.game.pid` | the session (Launches); Nano only through LAUNCH-NANO's test switch, for images whose launcher still forks | The pid of the running game (its process group leader), written when the game starts and cleared when it ends. The session stops, continues and quits that group; when Nano has exited and left a game of its own running, the session clears the key once that game ends. |
| `sys.thimsy.stage.pid` | the session (Launches) | The pid of the launch's `thimsy-stage` while it runs; empty otherwise, and on a launch with no stage. padd's hotkey layer acts while it is set (`controls.md` 6). |
| `sys.thimsy.game.definition` | the session (Launches) | The running launch's emulator definition id (`retroarch`, `ppsspp`, a port's definition), from Nano's launch until the launch has ended; empty otherwise. padd's per-emulator action sets read it (PADD-ACTIONS). |
| `sys.thimsy.game.start_ms` | `thimsy-stage` | When the launch's stage started, in ms of `CLOCK_BOOTTIME` (the clock Nano's `elapsedRealtime` reads); cleared when the stage exits or parks (a parked launch's end clears nothing: the keys are the next launch's). Nano's launch guard measures its 20 s and 30 s rules from it on Linux (`platform/linux/LaunchWatch.cpp`, DECISIONS.md CU-W40-C3). |
| `sys.thimsy.game.drawn` | `thimsy-stage` | The launch's definition id once the game's first frame reached the plane hook (the hook's first `path` on `stage.sock`; the overlay's `path none no-hook` does not count); empty from the stage's start until then, and cleared when the stage exits. Nano's launch guard reads it as Android's `win_drawn_pkg` (CU-W40-C3). |
| `sys.thimsy.game.closing` | `thimsy-stage` | `1` from when the game is asked to end (any `close`) until it is gone; empty otherwise. A menu raised meanwhile does not hold the game (`platform/linux/GamePause.cpp`), or it could not save before the ladder kills it, and `thimsy-padd` leaves out a quit's late `exit`. |
| `sys.gammaos.nano.app_launched`, `sys.gammaos.nano.app_drawn` | Nano; the session | Android's framework sets them when an app starts and clears them when it returns to the home. On Linux Nano's launcher sets `app_launched=1` when it takes a launch (so its menu's exit path does not wait for it); the session sets both back to `0` when the game Nano left running ends, and before it starts Nano with no game running (a stale `1` would read as a game in front of Nano). |
| `sys.gammaos.nano.media.state`, `sys.gammaos.nano.media.kind` | Nano; the session | Nano's now-playing state (`bluetooth.md`: `thimsy-btagent` shows it to a Bluetooth remote). Nano's players run in its own process and its way out publishes nothing, so the session sets them to an idle Nano's values (`stopped`, `none`) when Nano exits, for a launch or a crash, and before it starts a Nano: a remote does not show "playing" through a game. The next Nano publishes its own state at its first frame. `.pos`, `.dur` and `.meta` are left as they were. |
| `sys.powerctl` | Nano (Android's key) | `shutdown[,reason]` or `reboot[,reason]`: as the `poweroff` and `reboot` requests. |
| `sys.gammaos.nano.scrape_run` | Nano | Any new value starts the scraper (decision I25), as `gammaos-nano.rc`'s trigger does. |
| `sys.gammaos.ota.package` | Nano | The update file System Update chose (empty when its path is longer than a key holds; the `update` request then reads `/run/thimsy/update/source`). |
| `sys.thimsy.update.state` | Nano (`queued`), then `thimsy-update` and the Update module | `queued`, `checking`, `writing`, `verifying`, `ready` (the next start installs it), `committing`, or `failed:<reason>` (`linux/docs/update.md` lists the reasons; `crashed` when `thimsy-update` died without writing one). Nano's Preparing screen reads it. |
| `sys.thimsy.update.progress` | `thimsy-update` | `0` to `100` over checking, saving and writing, written when the percentage changes. |
| `sys.thimsy.update.nobackup` | Nano | `1` with an `update` request when the player agreed to have no way back; the Update module reads and clears it. |
| `sys.thimsy.nano.crashes` | thimsy-session | How often Nano ended by a fatal signal since the start with no game running. |
| `sys.thimsy.programs.rev` | Programs | Raised after each change of `/run/thimsy/programs.json`. |
| `sys.thimsy.programs.state` | Programs, then `thimsy-update programs` | `copying:<percent>`, `done` or `failed:<reason>` while programs are got back (`linux/docs/programs.md` 6.5). |
| `sys.thimsy.update.result` | `thimsy-update` (commit, settle) | `installed:<version>` after a trial boot was kept, `rolled-back:<version>` when the old system was put back, `not-installed:<version>` when nothing was changed because the prepared files were, or the start system did not come up; unset otherwise. |
| `sys.thimsy.ports.hold` | session (`PortsImage` module) | `1` while the ports' folder moves into an image or the image grows: Syncthing's daemon must not run ("The ports' image file"). |
| `sys.thimsy.syncthing.held` | session (`Syncthing` module) | The answer: `1` once no daemon runs, until `sys.thimsy.ports.hold` goes. |
| `init.svc.gammaos-nano-scrape` | session | The scraper's state as Android init keeps it: `running` from its start, `stopped` at its exit and when the session starts. Nano reads it to follow a scrape, to notice a scraper that died, and to wait for the last scraper to exit before it starts the next (W37-docs). |
| `sys.thimsy.volumes.serial` | session | Bumped after each write of `volumes.json`. |
| `sys.thimsy.ports.prepare` | D61ports | `image` or `files`: what to do ahead of the first port ("The ports' image file"). |
| `sys.thimsy.ports.prepared` | session (`PortsImage` module) | The answer: `image:yes`, `files:yes`, or either with `:none`. |
| `sys.thimsy.usb.supported` | session (`Usb` module) | `1` when `device.json` has a `usb.gadget` block, its UDC exists and the gadget could be made; `0` otherwise. A missing UDC or a failed make is looked at again (a udc/extcon uevent, Nano's first frame, the wake, a `usb:transfer:on`, and every 5 s for a minute after the start and after each of those), so it can turn `1` without a session restart (USB file transfer, below). |
| `sys.thimsy.net.wifi` | session (`Wlan` module) | `1` when the device has Wi-Fi: a `wlan*` interface (built in or a USB stick), or a chip on the SDIO bus whose driver is not up. `0` only when neither was there 10 s after the session's start and the drivers that load after the menu are in (`late-modules-done`), and again 10 s after a stick plugged in since then is pulled. Unset until then, which Nano reads as `1` (`Cap::Wifi`). The module also loads a stick's driver and keeps Wi-Fi on the interface that is there (USB Wi-Fi sticks, below). |
| `sys.thimsy.boot.deferred_done` | session | `1` once rcD has finished and the session has read the uevents that were waiting when it did; a session respawned while an earlier session's rcD still runs scans the drives itself but keeps it `0` until rcD's `deferred-done` breadcrumb lands and its waiting uevents are read (giving up 300 s after `deferred-start`'s stamp, as Nano does: counted on CLOCK_BOOTTIME, so a suspend during the wait does not move it later, clamped to 300 s for a stamp in the future, and 300 s from the respawn when the stamp is empty or does not parse; `core/DeferredWatch.h`); `0` from the session's start until then. The boot's first drive scan is in the list then (`/run/thimsy/volumes.json`, above). |
| `sys.thimsy.boot.cards_sent` | D10cards | `1` once it has had the kernel announce every drive that was in at boot. |
| `sys.thimsy.boot.drives_scanned` | session | `1` once the drives that were in are in `/run/thimsy/volumes.json`: after `cards_sent` when the boot card has its games drive, else with `deferred_done` (above). `0` from the session's start until then. |
| `sys.thimsy.usb.state` | session (`Usb` module) | `unplugged`, `charger`, `connecting`, `connected` or `failed:<bind\|responder\|start>`; empty when unsupported. |
| `sys.thimsy.usb.responder` | session (`Usb` module) | The running `umtprd`'s pid, empty when none runs. Nano's transfer watch reads its `io_thread`'s byte count while `state` reads `connected` (W40-D8e, OA-81). |
| `sys.thimsy.usb.serial` | session (`Usb` module) | Bumped when a connection ends (unplug, sleep, the responder's end): the next one is a fresh connection. |
| `sys.thimsy.boot.reason` | `S00base`, from the kernel command line's `thimsy.boot_reason=` | `charger` when a charger switched the device on (U-Boot's `boot.cmd`); unset on every other boot. The `Charge` module reads it at its start (Charge screen, below). |
| `sys.thimsy.charge.state` | the `Charge` module | `charging` while the charge screen runs, then `boot` (Power held, or the screen could not run: Nano started) or `poweroff` (the charger stayed out). A session started again in the same boot does not show the screen again once it is `boot` or `poweroff`. |
| `sys.thimsy.session.done` | session | Answers to requests, above. |
| `sys.thimsy.session.taken` | session | The number of the last request read (Requests, above). |
| `sys.thimsy.hud.volume` | session | The new volume level (0 to 100) after a volume key, for Nano's bar over a game (parity-08; the parked overlay reads it through the Hud seam). The Control Center's volume request writes no HUD key: its slider is its own bar. |
| `sys.thimsy.hud.brightness` | session | The new brightness level (1 to 255, Nano's scale) after a function + Volume step, for Nano's bar over a game (parity-08). |
| `sys.thimsy.hud.volume.n`, `sys.thimsy.hud.brightness.n` | session | Each kind's step count, written just after its level at every step (parity-08). A step at a limit (Volume Up at 100) rewrites the same level, which the store does not count as a change in another process; the count does, so Nano's bar shows on every press, as Android's does. It goes on from the key's value when the session starts again in the same boot. |
| `sys.thimsy.key.power_long` | session | A counter, bumped on each 0.5 s power-key hold while Nano or a game is in front: at the home Nano shows Quick Menu > Power; over a game the overlay toggles the Quick Menu. |
| `sys.thimsy.power.state` | session | `sleeping` just before the device sleeps, `awake` after it wakes. |
| `sys.thimsy.power.deep_failed` | session; the `SleepNotice` module | `1` at the start after a deep sleep that did not wake, `told` once Nano has shown the notice for it (Sleep, below). |
| `sys.thimsy.game.woken` | session | `1` once a wake has lit the screen and let the game run, `0` again just before `sleeping`. thimsy-padd drops a button press over a game while the device sleeps, until this is `1`; `sys.thimsy.power.state` says `awake` later, after Wi-Fi and the shares. A wake kept dark (`PlugWake`) leaves it `0`. |
| `sys.thimsy.power.held` | session | `1` while the device sleeps without a suspend (`device.json`'s `power.mem_sleep` `none`; Sleep, below), `0` once it wakes. Nano reads it: it takes no input and draws nothing meanwhile. |
| `persist.thimsy.audio.volume` | session | The volume level, saved 1.5 s after the last volume key. With Multi-Volume on, the level an output without its own starts from. |
| `persist.thimsy.audio.volume.speaker`, `.headphones`, `.hdmi`, `.a2dp` | session (AUDIO-BT) | While Multi-Volume (`persist.gammaos.audio.multivolume`) is on, each output's own level, saved as the shared one is, and brought back when that output plays again (Volume per output, below). |
| `persist.gammaos.nano.volume`, `persist.gammaos.nano.volmax` | session | The index and range Nano's volume bar reads (Android's PhoneWindowManager publishes them): the level / 5, out of 20. Written at start and 1 s after the volume keys rest, when they change (Y-2b). |
| `persist.gammaos.nano.brightness` | Nano; the session | Nano's brightness level (1-255). The session steps it on function + Volume over a game and sets the backlight from it (Keys); the record is written 1 s after the keys rest. |
| `sys.thimsy.padd.summon_seq` | thimsy-padd (CU-ARCD-20) | The number of the summon whose show keys were just written; the summon's record on the tap carries the same one. The overlay drops the record of the raise it is already in, which would else count as a second press. |
| `sys.thimsy.padd.fn` | thimsy-padd (PADD-CHORDS) | `1` while the function button is held. Read only for a volume key: function + Volume is brightness (Keys). |
| `sys.thimsy.padd.fn_hold` | thimsy-padd (CU-W40-D13-4) | The CLOCK_MONOTONIC ms a clean function-button hold over a game began, `0` when it ends or a chord ends it. thimsy-rescue times it for PLAN D5's 2 s no-summon take-over (`overlay.md` 8.1); the session does not read it. |
| `sys.thimsy.padd.fn_used` | thimsy-session | A running count, one more at each Volume press used as brightness: padd counts the function button as used in a chord (no Quick Menu on release, no hold to quit; CU-PADD-CHORDS-4). |
| `sys.thimsy.padd.mouse_mode` | thimsy-padd | `on` or `off` when the pointer turned on or off over a game or app, once the menu it was changed in has closed; empty when a change needs no word (the game's end, Controller Bindings off) and when padd starts. The Launch module shows Nano's notice "Mouse Mode: On" or "Mouse Mode: Off" for it (CU-ARCD-PAD-MENUS-5). |
| `sys.thimsy.shutdown_started` | session | `1` from the first step of every power-off or reboot the session runs (OA-17); cleared as a session starts. With Nano's `sys.gammaos.shutdown_started` it tells the Power hold's watch a shutdown is under way. |
| `sys.thimsy.shutdown_restart` | session | Which end that is: `1` a restart, `0` a power-off. Written before `sys.thimsy.shutdown_started`, so Nano's notice has the right words, also for an end Nano did not ask for by name (`factory-reset`, the 7 s hold; CU-SHUTDOWN-4). |
| `persist.thimsy.qr.closed` | session (Launch) | `saved` when RetroArch wrote its state at a power off or restart (the stage's `closed <step> saved`, for a launch whose `sys.thimsy.launch.autosave` is `1` while Quick Resume is on), so the next boot may Quick Resume it (parity-07, DECISIONS.md CU-QUICK-RESUME-4, CU-AUTOSAVE-OFF-2). An older image's `graceful` resumes nothing. Written at the launch's end, before Nano returns; a power-off or reboot that closed the game through the stage waits for that end (at most 7 s) before it flushes and syncs. Nano's Launcher clears it at every launch; a normal or non-saving close instead writes `persist.gammaos.nano.qr_prepared=0`. |
| `persist.thimsy.retroarch.autostate` | Nano (Launcher) | The user's own Auto Save State and Auto Load State in RetroArch, what the last launch appended over them, and the config file's stamp then (DECISIONS.md CU-GROUP-PARITY-A-2). The session does not read it. |
| `sys.thimsy.storage.write_failed` | Nano (nanocompat's `setProperty`) | `1` when a `persist.*` key could not be written. The StorageRoom module gives the `storage_full` notice and clears it (CU-DATA-ROOM-6). |
| `sys.thimsy.launch.next_kind` | Nano (Launcher) | `game` or `app`: what a switch from the Quick Menu is about to start, written before its `next`, or what the home could not hand over, before its `launch:failed`. The Launch module reads it for the `launch_failed` notice's words and clears it at the launch's end. |
| `sys.thimsy.launch.picture` | session (Launch), cleared by Nano's Linux Display | `1` once a launch is over: what is on the screen (the launcher's last picture, or "Starting..." of a launch that failed) is for the Nano that comes, which goes on from it. Unset, Nano starts from a black screen and turns off what an earlier program left on a plane over its own (CU-ARCD-19). |
| `sys.thimsy.launch.autosave` | Nano (Launcher) | `1` when a power off saves the launch starting now (a RetroArch launch with Quick Resume on and `Cap::QuickResume`), else `0`: with `1` the power off closes it with `close save` instead of `close`. Read and cleared by the Launch module at the launch's end for `persist.thimsy.qr.closed` (parity-07). RetroArch's own Auto Save State is not involved (CU-AUTOSAVE-OFF-1). |
| `sys.thimsy.launch.resume` | Nano (the boot resume) | `1` just before the boot resume's hand-off; the Launcher reads and clears it, and that launch alone gets `savestate_auto_load` (parity-07, CU-QUICK-RESUME-6). |
| `sys.gammaos.prompt.toast` | session (Battery, VolatileStorage, CardNotice, StorageRoom, SleepNotice and Launch modules) | The banner generation Nano's shared banner code reads, with `toast.json` in `/storage/.config/thimsy/data/system/nano_prompt/` (Android's `/data/system/nano_prompt`): `{"v":1,"gen":N,"kind":"notice","key":"battery_low","arg":"<percent>","duration_ms":4000}`. VolatileStorage's key is `storage_volatile`, CardNotice's `wrong_table`, StorageRoom's `storage_low` and `storage_full` and SleepNotice's `deep_sleep_failed`, with no `arg` and 10000 ms. `<gen>\|hide` takes a banner back: CardNotice sets it when the card is out and `sys.gammaos.prompt.toast_start` (Nano: the last such notice it showed) does not have the generation. |
| `persist.thimsy.sound.charging`, `persist.thimsy.sound.lock` | Nano (Settings > Sound Settings, `settings.d/sounds.inc`) | Charging Sounds and Screen Lock Sounds; `0` is off, anything else (unset included) on. Read by the Sounds module when it would play (Modules). The lock key is read only behind the `lock-sounds` marker, which is not installed: Android's Nano mode plays no lock sounds (CU-PARITY-12-2). |
| `persist.gammaos.display.audio` | Nano (External Display > Audio Output) | `monitor` (the default) or `speakers`: read at each Nano start to choose Nano's sound card, and by the `AudioCard` module on each change (Sound card, below). |
| `persist.gammaos.display.mode` | Nano (External Display's Docked, Dual Screen, Mirror rows) | `docked` (unset, or any value but `dual` and `mirror`), `dual` or `mirror`: the session docks Nano on a monitor only for docked (Docked output, below). |
| `sys.thimsy.audio.card` | session (`AudioCard` module) | The card the session chose (`0` to `7`), written on every change (Sound card, below). Nano's `AudioAlsa` and the routing PCM read it. |
| `sys.thimsy.audio.a2dp` | `thimsy-btaudio` (AUDIO-BT) | `1` while a Bluetooth sink is connected and the forwarder copies the Bluetooth card to it; removed otherwise. The `AudioCard` module watches it (Sound card, below). |
| `sys.thimsy.audio.restore` | session, `D20sound` | Only at a start with Multi-Volume on: `own` (session: leave the card's volume at its lowest), `lowest` (`D20sound`: it is), then empty once the session has set the level (Volume per output, below). |
| `persist.thimsy.audio.route` | the owner or a family default (no menu row) | `launch`: next-launch routing instead of the routing PCM (Sound card, below); unset or `live`: the routing PCM. Read at each Nano start and each launch. |
| `sys.thimsy.display.docked` | session (`DisplayRoute`, Docked output below) | `1` while Nano's output is the monitor (also while Nano is on the panel for a dock notice), `0` otherwise; held while a game runs. Only then does Audio Output's `monitor` give Nano the HDMI card (Sound card, below; W38-audio-7). |
| `sys.thimsy.display.output` | session (`DisplayRoute`) | The DRM connector Nano shows on, `HDMI-A-1`, or `panel`; held while a game runs. Nano reads it at each start. |
| `sys.thimsy.display.hdmi` | session (`DisplayRoute`) | `1` while any HDMI connector reads connected, at once (also during a game: the stage's unplug watch reads the connector's own sysfs status for an external `--output`). |
| `sys.thimsy.display.external` | session (`DisplayRoute`) | `1` when device.json lists an output: Nano's `Cap::ExternalDisplay` (the External Display rows and the mode key). |
| `sys.thimsy.display.shown` | Nano (its Linux Display) | What Nano shows on now (a connector name or `panel`), written after each splash and cleared as its scanout begins. |
| `sys.thimsy.display.rotation` | Nano (its Linux Display) | The turn in degrees of its picture on what it shows on: the panel's rotation, 0 on an output; written after each splash. The overlay draws the Quick Menu turned by it (ORIENT, CU-W40-D4-1). |
| `sys.thimsy.display.panel_notice` | Nano (its Linux Display) | `1` while Nano asks for the built-in screen for a dock notice (FEATURE-GAPS D-10). |
| `sys.thimsy.display.home_turn` | Nano (its Linux Display) | The Screen Orientation turn its home shows with, in degrees (0 on an output), written after each splash and cleared as its scanout begins. The `Accel` module compares Auto's turn with it (IIO-ACCEL). |
| `sys.thimsy.accel.present` | session (`Accel` module) | `1` while the IIO accelerometer `device.json`'s `sensors.accel` declares is there and reads, else `0`: with `ro.thimsy.device.accelerometer`, Nano's `Cap::Accelerometer` (Screen Orientation's Auto). |
| `sys.thimsy.accel.turn` | session (`Accel` module) | The home's Auto turn in degrees (0, 90, 180, 270) from the last stable accelerometer reading; empty until one reads. Nano's Display turns the home by it while the row is Auto, and the module asks for `restart-nano` when it changes under the shown home. |
| `sys.gammaos.display.monitor_mode` | Nano (the home, `platform/linux/MonitorModes.cpp`) | Android's key: the mode Nano holds the monitor at and why, `WxH@HZ;auto`, `;user` or `;trial`; empty with no monitor. Output Resolution's rows show while it is set (CU-W40-D7-2). |
| `sys.gammaos.display.arranged` | Nano (its Linux Display) | Android's key, which Nano's `dockArrangeWaiting` reads: `docked` on the monitor, `mirror` on the panel for a dock notice while docked, else empty. |
| `ro.thimsy.audio.volume_control` | `device.json` props | The ALSA control the volume keys set (default `Master`). |

The control table of Nano's Linux platform (G9's `ControlKeys.cpp`) turns Android's own triggers into
requests: `sys.gammaos.nano.dosleep=1` into `sleep`, and `service.bootanim.nano_action=reboot`
or `=shutdown` into `reboot` or `poweroff`.
Nano's own Reboot and Power Off (the last step of its shutdown, `Power::powerAction`) write the
`reboot` or `poweroff` request directly; the `nano_action` rows are for a write from elsewhere.

## What the session does

### At start

1. Opens the store, reads `device.json` (`power.mem_sleep`, `power.brightness_steps`,
   `power.pmic_cutoff_ms`,
   `audio.card_index`, `audio.hdmi_card_index`, `audio.hdmi_card`), writes the volume mirror for
   Nano's bar, reads the family (`/run/thimsy/family`, else `ro.thimsy.family`, else the only
   family directory) and the boot disk from `/run/thimsy/bootdisk`, which `S00base` wrote. Reads the
   GPU pack's `/usr/share/thimsy/gpu.json` (`thimsy-gpu-pack`): its `"env"` object (for the swrast
   pack `GALLIUM_DRIVER=softpipe` and `LIBGL_ALWAYS_SOFTWARE=1`) is added to Nano's environment, to
   every game's, and to the stage's, which its overlay inherits (CU-FIRST-BOOT-3). With it goes
   `MESA_SHADER_CACHE_MAX_SIZE`, `64M`, or `16M` when `/storage` is under 1 GiB (Mesa's own limit is
   1 GB for each cache folder); the pack's or a definition's own value wins (CU-DATA-ROOM-5).
   Entries whose name is not a shell variable name or whose value is not a string are left out and
   logged; no file, or a bad one, means no GPU environment. Nano's environment also gets
   `ALSA_CARD`: the card `/etc/alsa/conf.d/10-thimsy-default.conf`'s `default` (plug over a dmix) and its control use (`/etc/asound.conf` until CU-REG-BUILD), so
   Nano's streams and its games' share the card. It is chosen at each Nano start (Sound card, below).
   `HOME` is `/storage` (init's is `/`, read-only) and `XDG_CACHE_HOME` `/storage/.cache/thimsy`,
   where Mesa keeps Nano's shaders: a game can write `/storage/.cache`, and only read that folder, so
   it cannot choose what Nano loads. The stage (and its overlay), the scraper and the shader compiler
   get the same two (`core/LaunchViews.h`'s `nanoHomeEnvironment`).
2. Starts its modules (Modules, below), in name order, and logs them (`modules: none` when the
   build has none). They start before Nano, so their contributions to Nano's environment reach the
   first Nano.
3. Gives `/run/thimsy` (root:nano 1775) and the store's run dir (root:nano 2770) their group, as
   `S00base` did at boot, and applies the device-node policy (Device nodes, below).
   Nano's user can make names in `/run/thimsy` and replace a folder it owns there, so root never
   hands such a name to `chown` or a plain `open` (`src/io/RunPaths.h`): the folders that are
   nano's (`/run/thimsy/nano`, `/run/thimsy/shaderc`) are opened without following a link and given
   through the descriptor, a job file is read only when it is a regular file of that folder (a FIFO
   or a link is refused without waiting on it), and the folders that hold root's own files
   (`/run/thimsy/syncthing`, `/run/thimsy/usb`) are used only while they are root's alone.
   `/run/thimsy/log` stays root's, 0755; the session makes `log/nano` (0700, nano's) and
   `nano.log`, `overlay.log`, `rescue.log` and `game.log` in it and gives them to nano, the four
   that Nano's programs open themselves. Nano can rename in its own folder, so its log ring keeps
   the older half, `nano.log.1`, and so does thimsy-stage for `game.log`
   (1 MiB each); root opens these logs only without following a link and without waiting on a FIFO a
   game planted there. Two of them root opens for a child it starts (Nano's
   `nano.log`, the direct path's `game.log`), and nano may have removed the name since: the session
   gives that file again just before each such start, and the child's open does not create it
   (`SpawnSpec::logMustExist`; a name gone by then gives `/dev/null`), so root never makes a file
   of its own in Nano's folder. In a test root (`--root`) the folder and the files are the test
   user's.
   Makes `/` a shared mount (so drives mounted later reach Nano's namespace), stops a Nano left over
   by an earlier session (`/run/thimsy/nano.pid`), makes the private staging point for ext2/3/4
   drives (Drives, below; only once Nano runs as `nano`), and **starts Nano at once**
   (`thimsy-session: nano started` in the kernel log). Before that it waits for the GPU's driver while
   `S03modules` still loads it, 3 s at most (`init.md`, "Modules"). Nano's output goes to
   `/run/thimsy/log/nano/nano.log`. Not on a boot a charger started: the `Charge` module held Nano in
   step 2, and Nano starts when the charge screen ends (Charge screen, below).
4. Starts `thimsy-padd` if `S01padd`'s one (`/run/thimsy/padd.pid`) is not running; watches it either
   way (a pidfd) and starts it again if it dies.
5. Listens for uevents (only `block`, `input`, the node policy's subsystems and the subsystems its
   modules declared; the rest are dropped as they are read), applies the node policy once more (a
   node added since step 3) and opens the input nodes; writes the first `volumes.json`.
6. If an earlier session of this boot already ran the deferred services
   (`/run/thimsy/session/deferred-started`), it scans the block devices itself and adopts drives that
   are still mounted (`/proc/self/mountinfo`) instead of mounting them again.

### Nano

Restarted when it exits: at once if it ran 30 s or more, else after 1, 2, 4 ... up to 30 s. If it
exits while the game it launched still runs (as Android's home exits when it starts a game), it is
started again when that game ends, subject to the launch-loop hold-back below. Nano exits after
every launch: it starts the game, leaves it running and exits 0. An exit 0 with no game running (the
game ended at once, or the launch could not start) is not a crash either: Nano is started again at
once and the back-off is reset, subject to the same hold-back. The hold-back: a launch cycle is
quick when it is shorter than 10 s (from Nano's start until it is to start again, the game's run
included) and Nano's first frame was on screen less than 2 s before it exited for the launch, or
never; no one had time to choose, as in an auto-launch loop. After three quick cycles in a row the
next ones wait the crash back-off (1, 2, 4 ... up to 30 s); a cycle that is not quick, or a
`restart-nano` request, ends the run. A user trying games that fail at once (a missing core or BIOS)
has the menu on screen for longer than that before each launch and is not held back. The session
sets `sys.thimsy.nano.first_frame` to `0` before each Nano start, so each Nano's first frame is
seen. A Nano whose menu ends with no launch exits 1, which counts as a crash, as does exit 2 (its platform
did not start). After `poweroff` or
`reboot` nothing is started again.

Nano runs in its own mount namespace (B.5, decision I40): every node of an internal-storage disk
(`mmcblkN` whose `device/type` is `MMC`, its partitions, `bootN` and `rpmb`) has `/dev/null` bound
read-only over it, and `CAP_MKNOD` is out of its bounding set, so neither Nano nor a game it starts
can open the eMMC or make a node for it. `/sys/class/typec` has an empty read-only tmpfs over it on
every start (OA-4 migration step 1): Android's USB-C role flipper in Nano's shared code writes a
port's `port_type` under a crash guard Linux refuses, and with the class empty it finds no port.
`/sys/kernel/config` is hidden the same way (W40-D8c): the session's USB gadget lives there, and
nothing Nano or a game runs may rebind the UDC or change the gadget under the MTP responder. A
masked path or directory that does not exist is skipped. If the namespace can't be set up otherwise,
Nano is not started (fail closed). The namespace is a slave of the session's, so drives mounted
later appear in it, once the session has made `/` shared. If that fails (kmsg says so), a device with
no eMMC to mask starts Nano in the session's own namespace with `/sys/class/typec` visible, rather
than leave Nano blind to SD cards and USB drives inserted later. The `nano started` kmsg line counts
the directories actually hidden (those that exist).

### Device nodes (OA-27, nonroot_nano_plan.md 4.2, L1)

The image runs no udev and no mdev daemon: devtmpfs makes each node `root:root 0600`. The session
reads busybox `mdev.conf` lines (`<regex> <user>:<group> <octal mode>`) from every
`/etc/mdev.d/*.conf`, in name order (`src/core/NodePolicy.h`), and sets the owner and mode of each
matching node before Nano starts and on each `add` uevent of `drm`, `input`, `sound`, `video4linux`,
`media` and `misc`. A regex with a `/` matches the path under `/dev` (`dri/card0`), one without the
node's own name; the whole name must match; the first matching line wins. Only those three fields are
read: a line in another of mdev's forms is skipped and logged, as is an unknown user or group. Only
character devices are touched and links are not followed, so block devices stay root-only (the
eMMC's guard by permission, beside the namespace). The walk covers `/dev` and one level below it,
never a mount inside it (`pts`, `shm`).

| File | Nodes | Group |
|---|---|---|
| `nano.conf` | `dri/card*` | `video` |
| | `dri/renderD*` | `render` |
| | `input/event*`, to read only (0640); padd's gamepads 0660, a port's own devices `uinput` 0660 ("Input devices" below) | `input` |
| | `snd/*` | `audio` |
| | `dma_heap/system` (shared memory for the GPU: hakuX, CU-HAKUX-LINUX-7) | `video` |
| | `uinput` | `uinput` (a port's game only, OA-45) |
| `video.conf` | `video*`, `media*` (the V4L2 decoders) | `video` |

All but the event nodes are `root:<group> 0660`. Every backlight's `brightness` is `root:nano 0664`. Groups come from
`/etc/group` (users.table: `nano` 1000 in `video`, `render`, `input` and `audio`; `uinput` with no
member). Until Nano runs as `nano` (L3) it is root, and the groups change nothing for it.

**Input devices (ROOT-ORDERS-5, `src/core/InputNodes.h`).** Writing to an event node presses its
buttons for every reader, so the group only reads. The session decides each node before anyone but root
can open it, at every `input` uevent, when padd's list changes, and when a port starts or has ended:

| Device | Owner and mode | Nano | The session's key reader |
|---|---|---|---|
| Hardware; padd's Thimsy Keys and Virtual Mouse | `root:input` 0640 | reads | reads, if it has the keys |
| padd's gamepads: Thimsy Gamepad and Thimsy Player 2 to 16 | `root:input` 0660, for force feedback | the home reads; the overlay leaves them to padd's tap | no: a gamepad |
| A virtual device that is not on padd's list and appeared while a port's launch lives | `root:uinput` 0660 | no | no |
| Any other virtual device (a headset's buttons, by BlueZ) | `root:input` 0640 | reads | reads, if it has the keys |

padd's list is `/run/thimsy/input/devices` (`thimsy/input_devices.h`): a line `inputNN pad`, `keys` or
`mouse` for each device padd has made. An unlisted virtual device waits 250 ms for it, root's own
meanwhile. The session's Launch module says when a port may live: from before its first process until its
cgroup is empty, parked ones included.

**Devices that join or leave, told to the running programs (CU-ARCD-PAD-MENUS-4, `src/core/InputRepeater.h`).**
SDL and RetroArch hear of a keyboard, mouse or touch screen from libudev's monitor, and libudev-zero's listens to
a netlink group (4) that only a udev daemon would send to. The session repeats the kernel's `add` and `remove` of
each `input/eventN` there, with the capabilities (`EV`, `KEY`, `REL`, `ABS`, `PROP`) of the device above it: an
`add` once the node's owner and mode are set, a `remove` at once. A device libudev-zero calls a joystick is left out
(padd hides those, `docs/linux/controls.md` 4.3). On fake hardware the messages go to `/run/fake-hw/udev`.

**The game pid.** Before the session signals `sys.thimsy.game.pid` (Quit Game, sleep's stop), it
checks that the process's real uid is the games' user (root until the switch, then `nano`) and that
it is not the session, padd or Nano (`gamePidAllowed`, `src/core/Requests.h`): the key's writer will
not be root.

### Sound card

External Display > Audio Output (FEATURE-GAPS D-8, `DECISIONS.md` W38-audio; written, uncompiled).
Each time the session starts Nano it chooses Nano's `ALSA_CARD` (`core/AudioRoute.h`) and logs it
(`sound for Nano: card N (why)`):

- `persist.gammaos.display.audio` is `speakers`: the built-in card, `device.json`'s
  `audio.card_index` (0 without one).
- Otherwise (`monitor`, the default, unset, or any other value, as on Android): the HDMI card,
  `audio.hdmi_card_index`, when a `/sys/class/drm/card*-HDMI-*/status` reads `connected`,
  the monitor has the picture (`sys.thimsy.display.docked` reads `1`, or it is Dual Screen's main
  screen: `sys.gammaos.display.main_now` reads `monitor`) and
  `/proc/asound/card<N>` exists (with the id `audio.hdmi_card` names, when it names one). Else the
  built-in card. A device.json without `audio.hdmi_card_index` always gets the built-in card.
  The `DisplayRoute` module sets `sys.thimsy.display.docked` (Docked output, below), so a TV gets
  the sound when it gets the picture, and not before (W38-audio-7, CU-DISP-OUT-10).
  With the built-in screen as Dual Screen's main screen the sound stays on the handheld: the monitor
  is dark beside a game until the Quick Menu opens there (CU-DUAL-12), and HDMI carries no sound
  without a picture.
- The value is trimmed first, as Android's `value.trim()`: ` speakers` is Built-in Speakers too.

The `AudioCard` module (AUDIO-ROUTE, `src/modules/AudioCard.h`, `DECISIONS.md` CU-AUDIO-ROUTE;
written, uncompiled) makes the card follow a change while the system runs:

- It chooses the card again with the same rule when `persist.gammaos.display.audio`,
  `sys.thimsy.display.docked` or `sys.gammaos.display.main_now` changes, 300 ms after a `drm` or `sound` uevent (an HDMI plug, an HDMI
  sound card registering; a burst is read once), at each Nano start and at each launch, and writes
  `sys.thimsy.audio.card` when the choice changes (`AudioCard: card N (why), after <what>` in the
  log).
- Each game gets `ALSA_CARD` from a choice made at its launch (its game-environment contribution,
  the game's one source of it), so a change made in the menu reaches the next game. Until
  SESSION-LAUNCH forks the games, a game Nano starts inherits Nano's environment.
- Nano and each game get `THIMSY_AUDIO_ROUTE`, which `/etc/alsa/conf.d/20-route.conf` reads: `live`
  ends `default` in the routing PCM (`linux/src/libthimsy-audioroute/`), which moves open streams,
  Nano's and the game's, to the card the key names within about 100 ms; `launch` ends it in the
  card's own dmix, chosen when the stream opens, and Nano's `AudioAlsa` then reopens its streams on
  the new card (each card has its own dmix key, so two cards never share a mix buffer). `live`
  unless `persist.thimsy.audio.route` is `launch`, the fallback in case the plugin costs too much on
  a family (Phase 0), and `launch` for a program whose ABI has no routing plugin on the image
  (`/usr/lib/alsa-lib/libasound_module_pcm_thimsy_route.so`; armhf games until the 32-bit copy is
  built). A running program keeps its mode.
- A monitor plugged in or out at the home moves Nano's picture in place (Docked output, below), and
  the card follows `.docked` live, so the picture and the sound move together there.
- A Bluetooth sink comes first (AUDIO-BT, `DECISIONS.md` CU-AUDIO-BT-5; written, uncompiled): while
  `sys.thimsy.audio.a2dp` is `1`, `/run/thimsy-btaudio.pid` names a running `thimsy-btaudio` and
  `/proc/asound/card7/id` is `ThimsyBt` (card 7, or `device.json`'s `audio.bt_card_index`, on a
  device with `"bluetooth": true`), the card is that loopback card, whatever Audio Output says and
  whether or not Nano is docked, as Android's audio policy plays media on a connected A2DP device
  first. The module watches the key, so open streams move to the headphones and back at once.
  A forwarder that dies leaves the key at `1` and changes nothing the module watches, so while the
  key says `1` the module chooses again every 5 s (a timer armed only then): a dead forwarder sends
  the sound back to the wired card within about 5 s, with the reason in the log.
  `linux/docs/bluetooth.md`, "Bluetooth audio", has the rest.

The volume keys set the built-in card's mixer for the speaker, the headphones and HDMI (Keys, below;
W38-audio-3, CU-AUDIO-ROUTE-8): whether Android's keys change the TV's level over HDMI is a Cube
check (TODO.md). On a Bluetooth sink they set bluez-alsa's `A2DP` control (CU-AUDIO-BT-7).

### Volume per output

AUDIO-BT (FEATURE-GAPS S-25e; `DECISIONS.md` CU-AUDIO-BT-6, -7; written, uncompiled). The output
that plays now is the card the `AudioCard` module published and the headphone jack: the Bluetooth
card is `a2dp`, the HDMI card `hdmi`, else `headphones` while `sys.thimsy.audio.headphones` is `1`,
else `speaker` (`core/AudioRoute.h`, `volumeOutputFor`).

- Multi-Volume off (`persist.gammaos.audio.multivolume`, off by default): one level for every
  output, `persist.thimsy.audio.volume`, as before.
- Multi-Volume on: each output keeps its own, `persist.thimsy.audio.volume.<output>`; one with none
  starts from the shared level. EQ's `Jack` module follows the jack while it is on.
- Turning Multi-Volume on or off changes nothing that is heard: the level that plays stays, and the
  key it is kept in from then on (the shared one, or the output's own) takes it, in place of an older
  level (`level kept in <key>` in the log). So the next volume key steps from what is heard, and only
  a volume key makes the sound louder. The session looks when the persist file is replaced, once the
  `Jack` module has read the jack for the switch: headphones put in while nothing read the jack count
  as having played all along.
- At each change of output (the card or the jack key changes) the old output keeps a level not yet
  saved, the new output's level is taken, and it is set on the new output's mixer when the mixer or
  the level differs (`volume: output <a> -> <b>` in the log). So a Bluetooth sink never plays at
  bluealsa's starting level, and nothing runs when only the jack changes with Multi-Volume off. A
  second Bluetooth sink taking over, or one of two going, changes no card: `thimsy-btaudio` writes
  `sys.thimsy.audio.a2dp` again, and the level is set on the control of the sink that plays then.
- At the start of the device with Multi-Volume on, the mixer's level at power-off may be another
  output's (headphones put in, or pulled out, while it was off). So the session writes `own` to
  `sys.thimsy.audio.restore` before Nano starts; `D20sound` restores the card's volume at its lowest
  and writes `lowest`; the session sets the level of the output that plays, on the built-in card, and
  empties the key. If `D20sound` never says so, the level is set when `rcD` ends. A session started
  again in the same boot finds the key empty and leaves the level that plays alone. With Multi-Volume
  off, `D20sound` restores the level as it was.
- The mixers: the built-in card's control (`ro.thimsy.audio.volume_control`, `Master`) for the
  speaker, the headphones and HDMI; `amixer -D bluealsa:DEV=00:00:00:00:00:00 sset A2DP` for a
  Bluetooth sink.

### Docked output

External Display's Docked mode on HDMI (FEATURE-GAPS D-2, D-10; `DECISIONS.md` CU-DISP-OUT; written,
uncompiled). The `DisplayRoute` module (`src/modules/DisplayRoute.{h,cpp}`, the rule in
`core/DisplayRoute.h`) decides where Nano shows:

- **Docked** while `persist.gammaos.display.mode` is docked (unset, or any value but `dual` and
  `mirror`) and an output `device.json` lists (`outputs.external`, best first; the ARCs list
  `HDMI-A-1`) reads `connected` in `/sys/class/drm/card<N>-<connector>/status`. Nano then shows on
  that output alone, with the panel off. While Nano asks for the built-in screen for a dock notice
  (`sys.thimsy.display.panel_notice`), the output is the panel, still docked.
- Arranged as Dual Screen (`DualScreen`'s `sys.gammaos.display.main_now`, below), the main screen:
  the listed output for `monitor`, the panel for `panel`, never docked (DUAL-1b2, CU-DUAL-11).
- Otherwise the panel. `mirror`, and `dual` while the screens are not arranged as Dual Screen, leave
  Nano on the panel (Mirror is MIRROR). A device whose `device.json` lists no output never docks.

It publishes `sys.thimsy.display.hdmi` and `.external` at start and at each change, and `.docked`
and `.output` when the route changes, except while a game runs: the game keeps the screen it opened,
and the route is published when it ends. This holds from the moment a game is started or brought back,
before it has a pid (`onLaunchScreen`): the route is then the screen `launch.json` names, so a monitor
plugged in while Nano exits, or during a kept app that a switch parks, does not take the sound of a game
that shows on the built-in screen. Between two games of one launch nothing holds it, and the next game
gets the screen of that moment. The module also decides as the session builds each Nano's
environment (`nanoEnvironment`), before the spawn and before the session picks the sound card, so the
Nano started after the game reads the new output and gets the matching card (CU-DISP-OUT-6). It reads the
connectors after a drm uevent (`HOTPLUG=1`, a connector added or removed) has settled for 1 s
(`outputs.settle_ms`), and when the mode key or Nano's ask changes; it polls only when
`outputs.poll_ms` is given (a device whose HDMI sends no uevent). Nothing runs per frame.

Nano's Linux Display (`nano/platform/linux/display/Display.h`) reads `.output` at each start, lights
that connector alone at the mode it holds for the monitor (W40-D7b: nano-144's Auto, or the one
chosen in Output Resolution, kept in `/storage/.config/thimsy/display/monitor-modes`; a change
re-lights the connector in the same Nano, CU-W40-D7-2), unturned, and lays the home out at its size; it
writes `sys.thimsy.display.shown` and `sys.gammaos.display.arranged`. Nano also watches `.output`:
when it changes while Nano runs at its home, the same Nano moves there in place, as nano-144 moves its
home (W40-D7c, CU-W40-D7-3): it stops its display, splashes on the new connector, rebuilds its
picture's turn for that screen and lays the home out at the new size. Asleep
(`sys.thimsy.power.state` `sleeping`), the move waits for the wake; during a game, the take-back after
the game lights the new output. A monitor that does not light falls back to the panel and is tried
once more after 2 s, then not again until the route or `.connected` changes. The module asks for
nothing: it no longer starts Nano again, so the route is published at once during the first-run
setup, an OTA or sleep, and a dock notice's panel given back moves Nano to the monitor at its next
frame.

### Dual Screen (`DualScreen`, DUAL-1)

Dual Screen with a monitor beside the panel (FEATURE-GAPS D-7; `DECISIONS.md` CU-DUAL; DUAL-1a,
built and tested in the cloud). Both screens are on one card, and only one program can be its DRM
master, so the session splits the card with DRM leases: the game gets the main screen's connector,
CRTC and planes as a lease, the overlay gets the second screen's, and each is master of its own
screen. The module (`src/modules/DualScreen.{h,cpp}`, the rule in `core/DualScreen.h`, the card
code in libthimsy's `thimsy/kms.h`):

- **Learns** whether the kernel makes leases (`sys.thimsy.display.leases`: `1`, `0`, unset while none
  was needed) from the first lease a launch asks for (CU-RESTART-6). Until then they are expected to
  work (`leasesExpected`). It does not touch the card at its start, which Nano waits for, nor at a
  launch that needs no lease. If the kernel refuses, that game runs without leases on the screens as
  arranged; at its end, before Nano starts, the arrangement and `Cap::DualScreen` go. A card another
  program holds (`EBUSY`), that cannot be opened or that cannot serve the screens is no answer, nor is
  a lease that fails for a passing reason such as `ENOMEM` (`leaseErrorIsRefusal`): the next launch
  tries again. A kept app's own lease (Keep Running) answers in the same way (`makeLease`).
- **Publishes** `sys.thimsy.display.dual` (`Cap::DualScreen`: External Display's Dual Screen choice)
  unless leases were refused, while `device.json` lists an output, and Nano can draw its home on two screens
  (DUAL-1b2 and DUAL-1b3, CU-DUAL-13). While
  the mode is `dual`, the first connected output `device.json` lists and a connected panel connector
  (DSI, eDP, LVDS, DPI) are both up, it publishes `sys.gammaos.display.main_now` (`monitor`, or
  `panel` when `persist.gammaos.display.main` is `panel`), which Nano's Main Screen row reads and
  `DisplayRoute` follows, and `sys.thimsy.display.second` (the second screen's connector), which
  Nano's home lights beside the main screen (DUAL-1b2, CU-DUAL-9) and the overlay lights on its
  lease over a game (DUAL-1b3, CU-DUAL-12). It follows drm hotplugs (settled
  1 s), what `DisplayRoute` finds by polling (`sys.thimsy.display.connected`) and both keys.
  While a game runs its arrangement can go (an unplug, the mode) and come back, but
  no other takes its place: a monitor plugged in beside a game on the built-in screen waits for the
  game's end, as `DisplayRoute`'s output does. It also publishes `sys.gammaos.display.second` (`1` while arranged, `-1`
  otherwise), which shows nano-144's Main Screen row.
- **Two built-in panels** (DUAL-PANEL-b, CU-DUAL-PANEL-5): with `device.json`'s `panels.count` 2,
  outside Dual Screen, the module arranges the device's own panels: Nano names the panel its menu is
  on in `sys.thimsy.display.panel_main` after its splash, after each take-back of the display
  (CU-DUAL-PANEL-1, CU-REVIEW-17) and when a panel lights late in the boot window
  (`drmRescanDisplays`), and the module publishes the
  other connected panel as `sys.thimsy.display.panel_second`, with `sys.thimsy.display.panels_split`
  `1` (`Cap::ControlCenter`, CU-DUAL-PANEL-7; `0` otherwise). At a `kms` game's launch with the plane
  hook it leases the menu's panel to the game (`THIMSY_OUTPUT` naming its connector, since `panel`
  would name two) and the other to the overlay, for nano-144's Control Center there (DUAL-PANEL-b's
  Nano side, CU-DUAL-PANEL-3). Not Dual Screen: `sys.thimsy.display.dual`, `main_now` and Main
  Screen are untouched. A game without the hook gets the whole card, as before. Nano's home lights
  both panels itself (CU-DUAL-PANEL-1).
- **Dual-Stack Display** (DUAL-PANEL-c, CU-DUAL-PANEL-8): a game whose `launch.json` has
  `"dual_stack": "1"` (its package is on Nano's list, `persist.gammaos.dualstack.pkgs`, and it is not
  docked) gets, on two arranged panels, one lease that holds both: the menu's panel and the other one,
  each with its CRTC and planes. The overlay gets none, so no Control Center (nano-144 keeps it off a
  dual-stack app). The game's environment names the top panel in `THIMSY_OUTPUT` and the one under it
  in `THIMSY_OUTPUT_BELOW`; the plane hook shows the game one screen twice as tall and splits each
  frame between them (CU-DUAL-PANEL-9). `sys.thimsy.display.leased` reads `<top>+<below>`. On one
  screen, or under Dual Screen, the field changes nothing.
- **Main Screen** (DUAL-2, CU-DUAL-14): the verb `dual-main:<args>`, which Nano's `MonitorModes`
  seam sends for nano-144's `gammaos-main <args>`. `try panel` (or `try panel game <pkg>`) starts a
  15 s trial, `main_now` reading `panel` meanwhile; `keep` writes
  `persist.gammaos.display.main=panel` and ends it; `revert`, the timer, the arrangement going away
  or a launch beginning (Nano, which asks Keep, has gone, and the timer must not change the main
  screen under the game's lease) gives the monitor back -- and Nano's launcher, reading
  `main_now` as `panel` with `persist.gammaos.display.main` not `panel`, launches that game as
  the monitor's (`.second` names it), as the lease will be; `try monitor` ends any trial and keeps the
  monitor. Answers `ok`,
  `error:dual` (not arranged), `error:game` (a launch runs: the game holds the main screen),
  `error:trial` (a trial runs, or `keep` with none), `error:save` (the choice could not be stored, as
  on full storage: what is stored stands, and a trial goes back at once), `error:bad request`.
- **At a launch** arranged so, for a `kms` game that takes the plane hook, it takes master, reads
  the card and makes two leases (`kms::planLeases`: each screen a CRTC and a primary plane of its
  own, the other planes to the first screen that can use them). The main screen's goes to the game,
  the second screen's to the overlay, and `sys.thimsy.display.leased` reads `<main> <second>`. The
  game's `THIMSY_OUTPUT` is the main screen's connector (`panel` when the panel is the main screen).
  The game opens `/dev/dri/card0` as usual and the plane hook's `open()` hands it the lease
  (libthimsy-plane, `thimsy_plane_open_card`). A game without the hook, or a Wayland one, gets no
  lease and runs as on one screen; so does a launch whose hook will not run by `ShaderPreload`'s
  rule (safe mode, or no hook copy installed for the game's ABI), which would otherwise find the
  session master of the card and show nothing. Such a `kms` game with the panel as the main screen gets
  the panel's connector (`DSI-1`) in `THIMSY_OUTPUT`, or it could take the monitor, the other connected
  output; with the monitor as the main screen `launch.json` names it already.
- **At the launch's end** (`onLaunchEnded`), and when the session stops, it revokes both leases,
  puts the planes a program left turned upright (below, "Planes left turned"), drops master and closes
  the card, before Nano is started again.

### Deferred services

`/etc/init.d/rcD start` runs once per boot, in the background, when `sys.thimsy.nano.first_frame`
becomes `1`, or 30 s after Nano first started if no first frame came (so a broken Nano still gets SSH
and the drives). Its output goes to `/run/thimsy/log/deferred.log`. While the charge screen holds Nano, neither comes: the
deferred services wait for the Nano that follows it.

### Keys

The session reads every input node whose capabilities include `KEY_POWER`, a volume key, `KEY_SLEEP`,
a brightness key or `SW_LID`, except gamepads (padd grabs their sources; the `Thimsy Gamepad` is padd's
too, since the quit combo went with STAGE-2). Nodes appearing later (padd's pad, a USB keyboard) are
picked up from their uevents. padd's `Thimsy Keys` is one of them: a Custom Button Action's Power,
Sleep, Volume or Brightness key is tapped there and does what the device's own key does
(`controls.md` 11.11, CU-W40-D5-7).

| Input | Does |
|---|---|
| Power, released before 0.5 s | Sleep. |
| Power, held 0.5 s | Nano or a game in front: `sys.thimsy.key.power_long` (PhoneWindowManager's long press; parity plan item 5). Neither: nothing (the 7 s hold below replaced the power-off here, OA-17). It fires at 0.5 s, while the key is still held. While the device sleeps with the kernel up (a doze, a sleep without a suspend) it wakes the device instead, unless the lid is closed. |
| Power, held 7 s | Whatever is in front: the orderly shutdown (the `poweroff` request's steps, the game closed first). At the deadline the session reads the key's state from the kernel (`EVIOCGKEY`), so a release it missed ends the hold. |
| Power, held 12 s with no shutdown under way | Power off at once, without waiting for the game. |
| 60 s after a shutdown that followed a 7 s hold began | If the device still runs: sync, every block-backed mount remounted read-only, power off from the kernel. A process the session forks when the shutdown is seen under way does it, so a stuck session cannot keep it from happening; on fake hardware it only writes `/run/thimsy/session/emergency`. |
| Power, within 1 s of waking | Ignored for sleep (the press that woke the device). The 7 s hold still counts it. |
| Volume up or down (and autorepeat) | The level moves by 5 (0 to 100): `amixer -q -c <audio.card_index> -M sset <control> playback <level>%` (`-M`: the level follows loudness, CU-FIRST-BOOT-18), `sys.thimsy.hud.volume` at each step; nothing while the screen is off, but in a doze while Nano plays music (`sys.gammaos.nano.media.state` is `playing`); the mirror for Nano's bar (`persist.gammaos.nano.volume`, `volmax`) and `persist.thimsy.audio.volume` (with Multi-Volume on, the output's own key) once the keys rest (1 s after the last press or repeat: each persist write is fsynced). The built-in card, also while Nano plays on HDMI: an HDMI card has no volume control, and the TV's own volume applies. On a Bluetooth sink, bluez-alsa's control (Volume per output, above). |
| Function + Volume (`sys.thimsy.padd.fn` is `1`) | A game in front (or no Nano): Nano's brightness level moves one step (26 of 255, or 255 / `device.json` `power.brightness_steps`; 1 to 255), the backlight follows as the `brightness` request sets it, and the level is kept in `persist.gammaos.nano.brightness` once the keys rest (1 s). Nano's menu in front (no game, or the Quick Menu raised): nothing, since Nano steps it itself. The volume never moves while the function button is held. |
| Sleep (`KEY_SLEEP`) | Sleep; never a wake (Android's KEYCODE_SLEEP). |
| Brightness up or down (`KEY_BRIGHTNESSUP`, `DOWN`, and autorepeat) | Nano's brightness level moves one step, as function + Volume does with a game in front, whatever is in front (Nano reads no brightness keys). |
| Lid closed (`SW_LID` 1) | Sleep. Opened (`SW_LID` 0): after a suspend the kernel has already woken the device; during a doze the session wakes it (below). |
| Quit combo on the Thimsy Gamepad | *Removed (STAGE-2, W40-D1; OA-69 Q3).* The session no longer reads the Thimsy Gamepad, and `device.json`'s `pad.hotkey.quit_combo` is no longer read. padd's 3 s hold of the function button runs the profile's quit: the stage's `close`, or the session's `quit-game` with no stage (PADD-ROUTER, `controls.md` 11.10). (CU-W40-D1-3) |

### Sleep

In order: `sys.thimsy.power.state=sleeping`; every backlight to 0; SIGSTOP to the game's process
group; Wi-Fi stopped (`/etc/init.d/deferred/D30net stop`, when `/run/wpa_supplicant.pid` names a
running process); `sync`; the family hook's `sleep-pre`; `/sys/power/mem_sleep` (`device.json`'s
`power.mem_sleep`, default `deep`, if the kernel offers it, else `s2idle`); `mem` (else `freeze`)
into `/sys/power/state`, which returns when the device wakes. Then the reverse: the backlights back;
the hook's `sleep-post`; SIGCONT to the game; `D30net follow`; `sys.thimsy.power.state=awake`. (`follow`,
not `start`, which waits up to 5 s for an interface: a USB Wi-Fi stick is off the bus for a moment after
a wake, and the Wlan module asks again when it is back.) The
backlights are before the hook, which may be slow: only PlugWake's check, which may keep a wake dark,
is before them. The family hook is run as `sh /usr/share/thimsy/family/<family>/hook sleep-pre`. A
hook or script that is stuck in the kernel, and so survives its SIGKILL, is given up on after 1 s
more (`io/Proc.h`'s `waitChild`), so it cannot keep the screen dark.

**A second press before the suspend (CU-ARCD-SLEEP-16), every device.** The screen is dark at once, the
suspend about 2 s later, mostly Wi-Fi's stop. Just before the suspend the session looks at the power
key's own device: a press since the screen went off leaves the suspend out and runs the wake
("sleep: Power was pressed; no suspend"), and its release is no new sleep. The press that asked for the
sleep is older than that.

**A refused suspend (CU-ARCD-SLEEP-17), every device.** The kernel gives a suspend up when a driver is
busy or a wake source fires. Until now the screen then came back on and stayed on. The session tries
again instead, the screen still dark: five tries, 1 s apart, the last of a `deep` sleep in `s2idle`, and
none after 10 s (`core/SleepPlan.h`'s `afterRefusal`). A press of Power, the lid opened, Nano's wake or a
change of the outside power ends it. After the last one the screen stays dark: the device goes on as in a
sleep without a suspend (below, with `sys.thimsy.power.held`), until Power, the lid or a charger wakes it.
Lit, it would stay so over a game until the battery is empty. session.log names the device that refused.

**Deep or `s2idle` (CU-ARCD-SLEEP-15).** The ARC-D's `device.json` says `"mem_sleep": "deep"` (the
RK3566's BL31 turns the rails off); the ARC-S's says `s2idle` until an ARC-D has woken from deep. The
session writes the mode after the hook, whose `deep` it replaces.

**The way back from deep (CU-ARCD-SLEEP-12), every device and image.** In `deep` the firmware has the
device, and one that hangs there is switched off by hand. So before each deep suspend, as it writes
`mem_sleep`, the session puts a one-line note on the card (`/storage/.config/thimsy/root/deep-sleep`,
fsynced; `io/DeepSleepGuard.h`) and takes it away after the wake's last step. A session that finds a note
from an earlier boot sleeps in `s2idle` from then on, whatever `device.json` or the test key says, until
another image is installed or the file is removed and the device restarted; session.log says so. When
the battery may have run out in that sleep, it is tried once more first, but only on a device that this
image has woken from deep before: the first such wake leaves the image's name in `deep-sleep-woke` beside
the note. When the note cannot be written,
that sleep is an `s2idle`. The start that turns deep off tells the player, once: the session sets
`sys.thimsy.power.deep_failed` to `1`, and the `SleepNotice` module writes the notice
`deep_sleep_failed` for the home's first look, for 10 s. When another notice took its place before the home
was up, it is written again, every 12 s at most, and once Nano has shown it the key is `told`
(CU-ARCD-SLEEP-18).

**A sleep without a suspend: `"mem_sleep": "none"` (CU-ARCD-SLEEP-1).** For a device that no suspend is
seen to wake; none uses it now. Its sleep runs all the steps above and the modules' (the game frozen, shares, Bluetooth, Wi-Fi and USB down, the screen and LEDs off, `sync`), but
in place of `sleep-pre`, `mem_sleep` and `state` it runs the hook's `perf-powersave` where the hook
offers it, and the session goes back to its loop. Power wakes it, by a tap or a long press, as do the
lid, the charger (PlugWake) and Nano's home; the wake is the whole wake above, and the Perf module puts
the user's clocks back. The press that asked for the sleep never wakes it, however late its release is
read (`KeyMachine::noteScreenOff`), and for 1 s after the wake a second tap is not a sleep. The volume
keys do nothing meanwhile, and padd drops a button pressed over the frozen game, which would otherwise
read it at the wake. Nano runs on too, so `sys.thimsy.power.held` is `1` meanwhile: the home stops in
its own sleep loop on it (a button or a touch in a bag starts nothing, and nothing is drawn), and the
overlay drops its input. An empty battery powers off in order, as with the screen on. The scraper and a dock
hold a doze first (below); when that ends this sleep follows. A session started again while the key
still says `sleeping` lights the screen at Nano's level, as the levels it would give back are lost.
It draws more than a suspend: how much is not measured.

**Nano's own sleep loop and the session (CU-ARCD-SLEEP-8), every device.** Nano's screen timeout blanks
the panel, asks for `sleep` and waits in its loop for Power, the lid or a dock's button. Android's
framework tells it of the wake by `sys.screen.state`; nothing writes that key on Linux, so there Nano
does not wait for it (it was 8 s of a lit, black screen after each such sleep). It looks a few times a
second instead whether the session has woken the device for something else, as a charger, and then
leaves the loop: `sys.thimsy.power.held` back to `0`, or `sys.thimsy.power.state` changed since the loop
began and `awake` on two looks 250 ms apart, so a wake that PlugWake keeps dark does not light it.

**A development image keeps where a sleep stopped** (`io/SleepLog.h`; `ro.thimsy.build.type` `dev`):
three lines in `/storage/.bootlog/sleep.txt`, each fsynced: `suspend:` with the state and
`mem_sleep` as the kernel reads it, just before the write; `resumed` with the time asleep and what
woke it (`/sys/power/pm_wakeup_irq`) or why it did not sleep, straight after; `screen:` once the
backlight is back or is kept dark. No first line: a step before the suspend is stuck (session.log
says which). Only the first: the suspend never returned. No third: a wake step is stuck. `S00devlog`
gives the file to the next start's folder and warns when it ends early. The same lines go to
`/dev/kmsg`, and so into the RAM record that survives a warm restart, for a card that does not come
back. The backlight waits for none of them, and before the suspend the session locks its own code in
memory (`mlockall`), so a dead card cannot keep the screen dark. On these images
`persist.thimsy.power.mem_sleep` (`deep`, `s2idle`, `shallow` or `none`) replaces `device.json`'s mode at
the next sleep, so a suspend can be tried without a new image; a release image does not read it.
`thimsy-sleep-test` (these images only) tries the suspend a part at a time, `deep` too, over SSH or from the game
menu's shell, with an alarm that ends each round (`linux/board/rk3566/common/README.md`, "Sleep").

The backlights are every device under `/sys/class/backlight` (`Sysfs::backlights`): a two-panel
device has one for each panel, and they are blanked and lit together, as the `brightness` request
sets them together (nano-144's `NanoBacklight.h` drives every node). The sleep reads each one's
`brightness`, writes 0 to it and keeps the level it read, by backlight; the wake writes each kept
level back to its own backlight. A backlight that reads 0 when the sleep starts (Nano blanked the
panel before it asked) is not kept and so not written at the wake, which cannot then undo Nano's own
relight; the others are still given back. With no backlight device the plan has neither step.

**The doze (W37-screen).** A sleep asked for while `thimsy-nano-scrape` runs does not suspend, as on
Android, where the scraper's `nano_scrape` wakelock keeps the device up with the screen off. The
session runs the sleep's first steps (`sys.thimsy.power.state=sleeping`, every backlight to 0,
SIGSTOP to the game's group) and leaves Wi-Fi up. When the scraper exits, the rest of the sleep runs
(`D30net stop`, `sync`, the hook, `mem_sleep`, `state`) and the full wake follows it. Power, released
1 s or more after the doze began and with the lid open, wakes it instead: the backlights back, SIGCONT
to the game, `sys.thimsy.power.state=awake`. So does Power held 0.5 s, while it is still held: Nano is
not asked for its Power menu or Quick Menu, the release is no new sleep, and the 7 s hold counts from the
press as ever. The volume and brightness keys do nothing in a doze, except the volume keys while Nano's
player plays on behind the dark screen. Opening the lid wakes it the same way, as on Android,
on a clamshell such as the RG35XXSP: the doze keeps the device up, so the kernel's lid wake never
comes, and without this the screen would stay dark and the game stopped until the scrape ends.
Another sleep asked for while dozing (the lid, Nano's `sleep` request) changes nothing. The session
knows the scraper runs because it started it, so the scraper's own wakelock writes are not read;
Thimsy Base has no logind (DECISIONS.md W37-screen-3).

While a launch runs, its sleep's freeze and thaw go through the stage first (Launches, below).

**A wake kept dark (SESSION-POWER's PlugWake).** A module's wake step that runs before the backlights
come back may keep the wake dark (`keepScreenOff`): every backlight stays off and the kept levels stay
saved (a later sleep does not read the dark panels' 0 over them), and once the wake's steps are done the
session sleeps again, as a doze while a module holds one. A module ends a doze with the screen on
through `wakeScreen`, as Power does. Power lights the screen all the same: `powerPressed` reads the key's
own device for a press since the sleep began, before a wake is kept dark, before the suspend that follows
it (which is then left out) and as its doze begins. The modules hear of the doze (`sleeping`) before that
last look, so a press found there reaches them as a change to `awake`. In that doze every later press
wakes, a long one too, with no first second in which it is ignored.

**The docked doze (DOZE's `Doze` module, W40-D7d).** Docked to a TV or monitor (`sys.thimsy.display.hdmi`
or `.docked` is `1`) on outside power, a sleep is a doze, as nano-144's `nano_dock` wakelock keeps a
docked Cube up: the screen off and the game stopped, no suspend, so a controller's button can wake it
(OWNER_DECISIONS_43 fix-nanousb-6; DECISIONS.md CU-W40-D7-4; `controls.md` Q9). While it dozes for
this, `sys.thimsy.dock.idle` is `1`. Under a game, padd sends the request `wake` for a button or the
d-pad (never a stick, at most once per 2 s), and the game gets none of that press. At the home padd
does the same, except while Nano is in its own sleep loop (`sys.gammaos.nano.screenoff` is `1`, set
before Nano asks the session to sleep, and put back to `0` by the session when that Nano is gone, so
a Nano that dies asleep does not leave the pads without a wake): that loop reads the buttons and wakes, and its
`sys.gammaos.nano.dowake=1` is the same `wake` (its control keys' row). A session sleep at the home
(the Power key) has no such loop, so padd's wake is the one a button gets there. `wake` ends the doze with the screen on, as Power does; a Power press under
way when it comes is that wake's press, as after a resume, so its release does not doze again (Nano's
home wakes on Power's press and asks for `wake` before the release). Pulling the TV or
the power while dozing lets the doze go and the sleep completes (the suspend). When the power went,
`PlugWake` may hold the doze for its 10 s first (Modules, below), and light the screen if the power is
still out. On battery or undocked
nothing changes. nano-144 also wakes a sleeping Cube when a monitor is plugged in; here an undocked
device suspends, and a TV's hot-plug is no wakeup source (Phase 0, TODO.md). `device.json`
`power.dock_wake` false turns it off.

Modules can hold a doze too (a doze reason, Modules below): a sleep asked for while one does dozes
the same way, the log names what holds it, and the rest of the sleep runs once neither the scraper
nor any module holds it. Modules also add steps of their own to the sleep and the wake, at a rank
between the steps above; the doze runs none of them, the sleep after a doze runs them all.

### Launches

Every game starts here, not in Nano (`docs/linux/overlay.md` 4.1, 4.2, 4.4; SESSION-LAUNCH, DECISIONS.md
CU-SESSION-LAUNCH; written, uncompiled, OA-36). It is the `Launch` module (`src/modules/Launch.h`)
with the launch cgroups (`src/io/Cgroup.h`) and the supervisor's hold of Nano (`core/Supervisor.h`).

1. Home Nano writes `/run/thimsy/launch.json` (below) and the request `<seq>:launch`, then exits
   (REV4-1). The session reads the file at once and checks it: its definition must exist
   (`/storage/.config/thimsy/emulators/<id>.json`, then `/usr/share/thimsy/emulators/<id>.json`; the
   user's folder is skipped while `sys.thimsy.safe_mode` is `1`); the definition's `kind` (top level,
   else its first `launch.linux` entry's) wins over the file's, and the two must not disagree; a
   `port` needs a definition that says `port` (OA-45), and safe mode starts no port. A refusal is
   answered `<seq>:error:<why>` and Nano's exit is handled as any exit 0 (it comes back at once).
2. The session holds Nano: its exit, whatever the status, does not start it again. If Nano has not
   exited 20 s after the request, its process group gets SIGKILL and the launch starts: Nano handed
   everything over before it asked, and then takes its menu down, which can wait 10 s for a BIOS
   install to stop, and without a limit for a share whose server has stopped answering. A Nano whose
   core is being written (`CoreDumping` in `/proc/<pid>/status`) is waited for instead. The request always
   counts as made before the exit: as the session reaps Nano it first reads what Nano wrote.
   A Nano that crashes between the player's choice and the request does not lose the launch
   (CU-NANO-HEAP-2). It noted what it queued in `/run/thimsy/launch-pending.json`, with its pid and the
   time (`CLOCK_BOOTTIME`), and removes the note once the request is out or the launch is refused; the
   session removes it as it reads the request, whatever its answer. When
   Nano ends by a signal with its own note there, the session starts the next Nano as after any crash
   (logged, back-off counted) with `THIMSY_LAUNCH_AGAIN=<the dead Nano's pid>`, and leaves
   `app_launched` and the first-frame key alone. That Nano shows nothing: it removes the note, queues the
   launch, does steps 1 and 2 and exits 0. It writes no note of its own, so there is one second try.
   The note is dropped, and the home shows, when it is another Nano's, when more than 30 s have passed
   since the choice (90 s when the kernel wrote the crashed Nano's core), after an exit that was no crash,
   after a `restart-nano`, and at a session's start. The session's own restart of Nano for an eMMC that
   appears late keeps it.
3. Once Nano has gone (its card is closed, so master is free), the session makes
   `/sys/fs/cgroup/thimsy/launch-<n>/` with `stage/` and `game/` below it (cgroup v2, mounted by the
   session when init has not; `<n>` counts up from 1) and writes `sys.thimsy.game.definition`.
   From Nano's first frame on the session has the card open too, without being its master: Nano's last picture is "Starting...", left on the screen when Nano goes
   (`DRM_IOCTL_MODE_CLOSEFB`), and the kernel would put its console there as the card's last file
   closed. The program's first mode set or flip replaces it. A switch from one game to the next, and
   the other panel of Dual Screen, are dark until the next frame, as before (CU-ARCD-JOEY64-3).
   The file stays open when the launch is over, for the launcher's last picture on the way home:
   `sys.thimsy.launch.picture` tells Nano to go on from it. When no Nano has taken it after 10 s the
   session turns the planes and the CRTCs off and closes the file: the kernel's console replaces the
   picture, unless a parked game has the card open too (the screen is dark then). Between two games, and
   before a launch that follows another, the session turns the overlay planes off that still show
   something (CU-ARCD-19).
4. With `thimsy-stage` installed (the marker `/usr/share/thimsy/features/stage` and the program
   `/usr/bin/thimsy-stage`), it starts `thimsy-stage --display <kms|wayland> --def <id>
   [--output <connector>] --rotation <deg> --cgroup <launch-<n>/game> --launch
   /run/thimsy/launch.json` (and `--sysfs <root>/sys` under `--root`; the paths are under the
   root there) in `launch-<n>/stage`, in its own session, with
   `RLIMIT_RTPRIO` 2 (and, as nano, Nano's own `RLIMIT_NICE` 40 and no `RLIMIT_MEMLOCK`, for
   the overlay and the rescue screen it starts, then `no_new_privs`), the launch channel as fd 3,
   and `THIMSY_LAUNCH_ID=<n>`,
   `THIMSY_LAUNCH_KIND=<kind>`, `THIMSY_LAUNCH_FD=3` and `THIMSY_LAUNCH_CGROUP=/sys/fs/cgroup/thimsy/launch-<n>`
   (empty with no cgroup) in its environment; its output goes to `/run/thimsy/log/stage.log`. It
   writes `sys.thimsy.stage.pid` and answers the request `ok`.
5. At the stage's `spawn` the session forks the game into `launch-<n>/game`: its own session and
   process group (`setsid`), `RLIMIT_RTPRIO` 0, `no_new_privs`, its own user and its own view of the
   files (Users, below), the stdio the stage passed (stdin, stdout, stderr; a
   missing stdout is the stderr pipe, a missing stdin `/dev/null`), `cwd` when the file names one,
   and the game environment (below). It writes `sys.thimsy.game.pid` and answers `spawned <pid>`
   with the game's pidfd. One game at a time: a second `spawn` is answered `spawn-failed` unless a
   switch (below) asked for it. A stage that asks for no game within 15 s is ended
   (35 s with the software GPU driver, whose stage may wait 20 s for the overlay: CU-FIRST-BOOT-3).
6. When the game exits, the session (its parent) sends `exited <pid> code <n>` or `exited <pid>
   signal <n>` and clears `sys.thimsy.game.pid`. The stage then ends the launch its way and exits.
7. When the stage exits, the session writes `cgroup.kill` on `launch-<n>` (each process the cgroups
   list gets SIGKILL on a kernel before 5.14), waits for the cgroup to empty (every 100 ms; the
   game's DRM fd closes with it), removes the three cgroups, clears the keys and `app_launched`, and
   starts Nano again, with the launch-loop hold-back (Nano, above). A launch whose processes are
   still there after 10 s is logged to the kernel log with their pids; the session keeps waiting
   (every second), since Nano cannot show the home while the game holds the card, and the long power
   hold (OA-17) is the way out (`overlay.md` 8, "Game is unkillable").

**A program that ends by itself (CU-ARCD-APPS-PM-2, `core/LaunchEnd.h`).** Not one the user, the stage
or a power-off closed. When it ended within 10 s, with an error or a signal at any time, or without a
frame, the session's log gets "`<definition>` ended by itself after N ms (exit X)" and the last 20
lines it wrote to `game.log`. When it never drew, or ended with an error within 30 s (the time Nano gives
a start, `nano/NanoLaunchGuard.h`), the home also shows the `launch_failed` Nano notice: "The game did
not start", or "The app did not start" for a launch of kind `app`. "Never drew" is the stage's exit status
**5**: no first frame from the overlay within 30 s, or later while the overlay still waits for one
(`first_frame_timeout_s`); not once the overlay gave up on the hook, nor without an overlay. A program that drew
and ended well at once was closed in its own menu: the log only.

**A switch (parity item 4).** From the Quick Menu over a game, the overlay asks the stage
`close keep` (its save ladder, keeping the overlay); when the game is gone the stage enters
`Between`, sends `between` on the launch channel, clears `sys.thimsy.game.drawn`/`.start_ms` and
`sys.thimsy.overlay.path`/`.layout`, and starts a 20 s timer. The overlay then writes a new
`launch.json` and sends `<seq>:next`, accepted only in `Between`: the session checks it as in step 1,
sends `next` to the stage (which re-reads `launch.json`, takes definition/kind/output/rotation,
refuses only a different `display` with `next-failed display`, and sends `spawn` with new pipes),
forks the new game into the same `launch-<n>/game` cgroup, writes
`sys.thimsy.game.definition`/`.pid`, and answers `<seq>:ok` after `spawned`. A refused `next` in
`Between` is answered `<seq>:error:<why>` and the session sends the stage `close`; a `next` outside
`Between` is answered `<seq>:error:not between games` and changes nothing (the stage, asked `next`
outside `Between` on its channel, answers `next-failed not-between` before it reads or touches
anything). Once the stage took `close keep`, the overlay opens the hook's gate (`pause off`, no
`resume`), so a game held for the menu reads its `QUIT` or `SIGTERM` and saves. In `Between`, an
overlay exit, `close`, `close now` or the timer ends the launch with stage status **4**; step 7 then
also writes the `launch_failed` Nano notice ("The game did not start", or "The app did not start" when
`sys.thimsy.launch.next_kind` is `app`), and the launch-loop rules count it as one launch. A sleep in
`Between` before `next` is taken at once: nothing plays, and the switch goes on after the wake. After
`next` it waits until `spawned` or the launch's end; a power-off closes the launch as today.

**A stage that hangs.** A launch with a stage ends with the stage's exit, so the session does not wait
for that forever: 20 s after the game's exit with no `between`, 30 s in `Between` (the stage's own timer
is 20 s), 15 s after `next` with no `spawn`, and 3 s past the ladder after a `close` the session sent
(a refused `next`, a resume that failed, a park that is not kept), it kills the launch's cgroup and
Nano comes back. A launch whose stage or game never started also leaves the `launch_failed` notice,
since Nano has gone by then and reads no answer.

**With no stage installed** (the direct path, for images built without it) step 4 is skipped: the
session forks the game itself in step 5's way, with `/dev/null` for stdin and `/run/thimsy/log/nano/game.log`
for its output, answers `ok`, and ends the launch (step 7) when the game exits. A `wayland`
definition needs the stage and is refused. A Nano whose launcher still forks the game itself
(LAUNCH-NANO's test switch, `THIMSY_LAUNCH_FORK=1` in Nano's environment) writes `sys.thimsy.game.pid` and exits; the session waits for that
game as before.

**Users (ROOT-ORDERS-1).** What can order something of root (a factory reset, an update, a
power-off, SSH) is what may write the store, `/run/thimsy/props` and `persist.props`: group `nano`.
So nothing Nano launches is in it, nor runs as `nano`:

| Runs as | What | Groups |
|---|---|---|
| `nano` (1000) | Nano, its overlay, the rescue screen, the stage, the scraper, the shader compiler, File Transfer, the share helpers | `video`, `render`, `input`, `audio`, `library` |
| `game` (1001) | RetroArch, the standalone emulators, the ports (`kind` `retroarch`, `standalone`, `port`) | the same, and `uinput` for a port (OA-45) |
| `app` (1002) | Nano's Apps (`kind` `app`) | the same as an emulator's |
| `syncthing` (1004) | the Syncthing daemon, which any program can steer through its page (ROOT-ORDERS-9) | `library` |

The kind is the definition's, never the file's alone (step 1). All have `no_new_privs` and no
capability. A launch whose user cannot be taken, or whose views (below) cannot be made, is refused:
nothing falls back to `nano`. `launch-<n>/game` with its `cgroup.procs`, `cgroup.threads`,
`cgroup.subtree_control`, `cgroup.kill`, `cgroup.freeze` and `cgroup.events` is given to `nano`, for
the stage. Each process joins its cgroup as root, before it drops. The session also moves the game
in itself, before it answers `spawned`: the child gets there only after its mounts, and the stage
takes an empty `game` for a game that has ended (CU-FIRST-BOOT-13).

The stage cannot signal another user's game, so it asks on the launch channel: `signal term`,
`signal cont` or `signal kill`, and the session signals the process group of that launch's own game.
The message carries no pid. The plane hook's sockets (`overlay.sock`, `rescue.sock`, `stage.sock`) are
0666 and look at the peer's user: the first two take root, their own user, `game` and `app`; on
`stage.sock` a launched program may send `lease` and nothing else (`error denied`).

**What a launch sees of the files (ROOT-ORDERS-2, `core/LaunchViews.h`).** On the disk everything stays
`nano`'s, so Nano, File Transfer and Syncthing work as before. In the launch's own mount namespace the
shared folders are mounted again with `nano`'s id mapped to the launch's user (idmapped mounts), so it
reads, writes, renames and deletes everything there, and what it makes is `nano`'s on the disk:

| Path | A game | An app |
|---|---|---|
| The emulators' config folders of `first_boot_tree`, `/storage/.local`, `/storage/.cache`, `/storage/ports`, `/storage/emulated/0` | read and write | read and write |
| For a definition of the user's own, its `config.home` when that is a folder directly in `/storage/.config`; the session makes it when it is missing, gives one that is not `nano`'s (made over SSH) to `nano` with what is in it, and a link there stays a link | read and write | read and write |
| `/storage/<id>`, FAT, exFAT and ext drives | read and write | read and write |
| `/mnt/shares/<name>` | read and write through group `library` | the same |
| `/storage/.cache/thimsy` (compiled shaders) | read | read |
| `/storage/.cache/thimsy-sharefs` | hidden | hidden |
| The browser's `/storage/.local/share/cog` and `/storage/.cache/cog` | hidden | read and write |
| `/storage/.config/thimsy` | covered: only `localtime`, `data/media/0` and, for a definition of the user's own, its folder in `emulators/` | the same |
| `Linux/` and `Thimsy/PortMaster.img` on each drive, in a system whose programs are on the games drive | covered: an empty read-only folder, an empty read-only file | the same |
| `/tmp` | the user's own (`/run/thimsy-tmp/<uid>`) | the same |
| Anything else | as its owner and mode say | the same |

An ext drive made on a PC, which is mounted idmapped for Nano already, is mapped from a second mount of
the device at the session's private staging point. On an ext drive that is uid 1000's but has another
group (`1000:100`, or `1000:0` after `chown 1000`), that group is the launch's, and `nano`'s own group
is in the map too: what Nano and File Transfer make there is `1000:1000`, and nobody can write a file
whose group is not in the map. A drive that cannot be mapped keeps its plain mount
and a line in the log; any other failure refuses the launch. An ejected drive goes from a running
launch too. A folder of the table that is a mount of its own (`/storage/ports` with the ports' image) is
detached in the launch's namespace before its view is attached, so an unmount in the session's reaches it.

**A program from the games drive (CU-PROGRAMS; Programs, below).** In a system with
`/usr/share/thimsy/programs.json` the launch's emulator, its core, the browser or PortMaster can be a file on
the games drive. The check before Nano goes also asks the Programs module, whose answer
`error:program:<why>:<id>` leaves Nano up to say it. After Nano has gone the session mounts what the command
needs, and the game's child puts it under `/opt/<id>` and over `/usr` in its own namespace, after its views.
A mount that fails ends the launch (`spawn-failed program:<why>:<id>` to a stage); so does a `next` whose
program is not there. The notice `launch_failed` then has the argument `program:<why>:<id>`, also when a
program read a damaged block, which the session asks the kernel for once the launch is over (not at a
power-off, nor when another launch follows at once). The mounts go with the game: at its end, at a `next`, at a
parked launch's end.

**What a launch reads of the settings (ROOT-ORDERS-3, the GameStore module).** The plane hook, the
equalizer and the ALSA plugin read a few keys inside the game. The session copies those, and no
others, to `/run/thimsy/game` (root's, readable by all) and gives the launch `THIMSY_RUN_DIR` and
`THIMSY_PERSIST_FILE` for it, over anything a definition sets.

**The eMMC jail.** The stage and the game get the mount namespace Nano gets (the Nano section above;
decision I40, `core/NanoJail.h`): every eMMC node masked by `/dev/null`, `/sys/class/typec` and
`/sys/kernel/config` hidden,
`CAP_MKNOD` dropped from the bounding set. It is applied first in each child, as root, before it
joins its cgroup (CU-SESSION-LAUNCH-14). The stage's children (the overlay's `nano --overlay`, the
game's helpers) inherit it. The plan is made when each child starts; under `--fake-hw` none is
applied, as for Nano. A jail that cannot be applied stops that child (fail closed).

**The game environment:** `HOME=/storage`, `launch.json`'s `env` (whose own `HOME` wins), then the session's, whose values win: the GPU
pack's environment, every module's contribution (Modules, below; AUDIO-ROUTE's `ALSA_CARD`
among them), then the Wi-Fi network's proxy. **The proxy (W40-D15a, CU-W40-D15-1):** when the session
starts a game or `thimsy-nano-scrape`, it reads `persist.thimsy.net.proxy` and, for a proxy, sets
`http_proxy`, `https_proxy` and `HTTPS_PROXY` to its URL and `no_proxy` and `NO_PROXY` to
`localhost,127.0.0.1,::1`, by `nano/NanoProxyKey.h`'s rules (the ones Nano's own fetches use; never
`HTTP_PROXY`). A program started before a network change keeps the proxy it started with. The Launch module's own contribution is `overlay.md` 4.2's: `SDL_VIDEODRIVER=kmsdrm`,
`SDL_JOYSTICK_HIDAPI=0` and `SDL_JOYSTICK_DISABLE_UDEV=1`; `THIMSY_OVERLAY_SOCK=/run/thimsy/overlay.sock` while a stage runs the
game; for `hook: preload`, `/usr/lib/thimsy/libthimsy-plane.so` in `LD_PRELOAD`; for `sdl:
preload`, Thimsy's `/usr/lib/libSDL2-2.0.so.0` ahead of it (`/usr/lib32/...` for `abi: armhf`); each
library only when the file is there. `LD_PRELOAD` joins: the session's libraries go ahead of the
file's. A `wayland` game (O7) gets none of 4.2's variables.

**`/run/thimsy/launch.json`** (written by Nano's launcher, LAUNCH-NANO: `nano/platform/linux/Launcher.cpp` `launchJson`, from the
emulator definition's `launch.linux` entry; written, uncompiled, DECISIONS.md CU-LAUNCH-NANO-1 to 7. It also
writes the stage's `close`, `close_grace_ms` and `close_clean` (only when true, CU-CLOSE58-1), the overlay's
`first_frame_timeout_s`, and the strings `system`, `core`,
`package`, `entry`, `exit_key`, `close_key`, `rotation_mode`, `sdl_program` and `dual_stack` (`1` for a
Dual-Stack Display game, CU-DUAL-PANEL-8; else left out), which the session keeps in
`extra`; for a browser `browser` (`1`) and, when it is opened on a page, `url`, which the session compares with
a parked browser and passes to nothing (on a turned output, while the hook is in the game, a `rotation_mode` of `hook`
gives it `THIMSY_TURN_COPY=1` and a port's `sdl` gives it `auto`; DECISIONS.md CU-W40-D4-4, CU-TURN-6). Its `env` holds the definition's variables and Nano's: the three pad variables, `LANG`, `LANGUAGE`
and `LC_MESSAGES` from System Language, and `THIMSY_OUTPUT` while docked, or in Dual Screen with the
monitor as the main screen (DECISIONS.md CU-REVIEW-35); never `ALSA_CARD`):

```json
{
  "version": 1,
  "definition": "retroarch",
  "definition_from": "image",
  "kind": "retroarch",
  "argv": ["/usr/bin/retroarch", "-L", "/usr/lib/libretro/snes9x_libretro.so", "/storage/9602-C755/snes/a.sfc"],
  "env": {"LANG": "en_US.UTF-8"},
  "output": "DSI-1",
  "rotation": 270,
  "hook": "linked",
  "display": "kms",
  "sdl": "system",
  "abi": "aarch64",
  "cwd": "/storage/9602-C755/ports",
  "rom": "/storage/9602-C755/snes/a.sfc"
}
```

Strings are file names as the drive has them: bytes that are no UTF-8 (a Latin-1 name on an ext4 drive or a
network share) stand as they are, and the session and the stage keep them.

| Field | Meaning |
|---|---|
| `version` | `1`; optional. Another value is refused. |
| `definition` | The emulator definition's id, `[a-z0-9][a-z0-9._-]{0,63}`. Required. |
| `definition_from` | `image` or `user`: whose definition Nano built the launch from. With `image` the session reads the shipped file only, so a file of the user's with that id that Nano refused stops nothing. Without it the user's folder is read first, then the shipped one. |
| `kind` | `retroarch`, `standalone`, `port` or `app`. The definition's own kind wins; one of them must give it. |
| `argv` | The program and its arguments, run as given (never through a shell). Required, non-empty strings. |
| `env` | Variables for the game, `NAME: value` (shell names; no newline in a value). Optional. |
| `output`, `rotation` | The connector and the panel rotation (0, 90, 180, 270) for the stage's arguments: the degrees counter-clockwise a program turns its picture, RetroArch's `video_rotation` times 90 and the game's `THIMSY_PANEL_ROTATION`, so 270 where device.json's `panel.rotation` (clockwise) is 90 (CU-APPS-TURN-1). Optional (default connector, 0). Nano names `output`, with rotation 0, while docked, or in Dual Screen with the monitor as the main screen (CU-REVIEW-35): the stage watches a named output for an unplug. |
| `hook` | `linked` (the hook is in Thimsy's SDL and RetroArch), `preload` or `none`. Default: `linked` for `retroarch`, else `preload`. Nano writes it when the definition entry names a hook and leaves it out otherwise, so this default applies to a definition that names none (DECISIONS.md CU-LAUNCH-NANO-4, CU-W40-D15-3). |
| `display` | `kms` (default) or `wayland` (O7's Stage). |
| `sdl` | `system` (default) or `preload` (Thimsy's SDL2 replaces a port's bundled copy). |
| `abi` | `aarch64` or `armhf` (picks the 32-bit libraries); optional. |
| `cwd` | The game's working directory, absolute; optional. |
| `rom` and any other string field | Kept, and offered to the modules' game-environment contributions (`GameInfo::extra`), as is `hook`. |

**The launch channel** (fd 3 of the stage; a `SOCK_SEQPACKET` socketpair, one ASCII message per
packet, a trailing newline ignored; the same format as thimsy-stage's `src/core/Protocol.h`):

| Direction | Message | Meaning |
|---|---|---|
| stage to session | `hello <version>` | First; the version is 1. A mismatch is logged. |
| stage to session | `spawn [stdin] [stdout] [stderr]` | Fork the game; one `SCM_RIGHTS` descriptor per name, in that order (RetroArch's command pipe's read end, its reply pipe's write end, the log pipe's write end). |
| stage to session | `frozen sleep`, `freeze-failed sleep <why>`, `thawed sleep`, `thaw-failed sleep <why>` | The answers to the session's `freeze sleep` and `thaw sleep`. |
| session to stage | `spawned <pid>` (with the game's pidfd, when the kernel gives one), `spawn-failed <why>` | The answer to `spawn`. |
| session to stage | `exited <pid> code <n>`, `exited <pid> signal <n>` | The game's wait status: the session is its parent and reaps it. |
| session to stage | `freeze sleep`, `thaw sleep` | A sleep's freeze and the wake's thaw (Sleep, above). |

**Sleep with a launch.** The Launch module adds a step before the game's SIGSTOP (rank 150) and one
after the backlight comes back at the wake (rank 250). The first sends `freeze sleep` and waits up
to 500 ms for the answer; with none, or `freeze-failed`, the session writes `1` to
`launch-<n>/game/cgroup.freeze` itself. The second thaws what the session froze, sends `thaw sleep`
and waits 500 ms; with none, or `thaw-failed`, the session writes `0` to the game's `cgroup.freeze`
itself, so a stuck stage does not keep the game frozen after the wake (a later thaw by the stage is
harmless). A stage that answered neither is taken as hung, and the launch is ended (step 7;
`overlay.md` 8, guard 4). With no stage the session freezes and thaws the game's cgroup itself. The
SIGSTOP and SIGCONT of the game's group stay, so a sleep's steps are the same with a stage or
without; the doze (no suspend) runs neither step.

**When the session stops** (SIGTERM) while a launch runs, it kills the launch, removes its cgroups
when they have emptied within 0.5 s, and clears the keys. A session started later (init's respawn)
kills and removes any `launch-<n>` it finds before it starts Nano, and clears a stale
`sys.thimsy.stage.pid`, `sys.thimsy.game.definition` and a `sys.thimsy.game.pid` whose process is
gone.

**No cgroup.** If cgroup v2 cannot be mounted (`CONFIG_CGROUPS` is a critical kernel option,
`kernel-critical.d/cgroup.conf`, so only a mismatched kernel or init gets here), the kernel log says
so and launches run without cgroups: the stage's and the game's process groups get SIGKILL at the
end, and helpers that left the game's group survive it.

**Bluetooth (the `BtSleep` module, BT-AGENT; written, uncompiled).** When Bluetooth runs (device.json
has it, `persist.thimsy.bluetooth.enabled` is `1` and `/run/bluetoothd.pid` names a live
`bluetoothd`), the controller is powered off before the suspend, right after Wi-Fi stops (rank 350:
`bluetoothctl power off`, waited for at most 900 ms), as Android's stack turns it off for a suspend.
After the wake, right after Wi-Fi (rank 450), and only when it was powered off: with the pairing
agent running (`sys.thimsy.btagent.ready=1`, and `/run/thimsy-btagent.pid` names a live
`thimsy-btagent`: a killed agent leaves its key at 1) the session writes `sys.thimsy.bt.resume`, and the agent
powers the controller on and connects the paired, trusted input devices again (bounded; `bluetooth.md`);
without the agent it starts `bluetoothctl power on` and does not wait. With Bluetooth off the module
starts nothing. The doze runs no module step, so Bluetooth stays on through a scrape.

### Parked launches (Keep Running in Background, parity item 19)

Design: `docs/linux/design/parity-19-keep-running.md`; DECISIONS KEEPRUN-1 to -8; written, uncompiled
(CI compiles); the marker ships off until device checks 1 and 2 pass.

- **Who is kept.** A launch whose launch.json `package` is on `persist.gammaos.nano.background_pkgs`
  (base and `_1`, `_2`, ...; `nano/NanoKeepRule.h`), not RetroArch, on an image with
  `/usr/share/thimsy/features/keep-running` and MemTotal above 1300000 kB (`nano/NanoLowMem.h`; an
  unreadable MemTotal counts as low), run by the stage on KMS with the plane hook, with no Dual
  Screen lease and `sys.thimsy.display.leases` not `0` (unset: its own lease is the test,
  CU-RESTART-6). The session writes `sys.thimsy.keep_running`
  (`1` or `0`, the marker and the cutoff) at start, for padd's Back hold.
- **Its lease.** The Launch module takes master and leases the launch's output to the game
  (descriptor 9, `THIMSY_DRM_LEASE_FD`), and gives it `THIMSY_STAGE_SOCK`. A launch that is not kept
  runs as before, and the log says why.
- **`parked`** (from its stage, after the overlay's `park`): each game process's `oom_score_adj`
  becomes 900 (the old value kept), the lease is revoked, the planes it left turned put upright, master dropped and the card closed,
  `sys.thimsy.game.pid`, `sys.thimsy.stage.pid`, `sys.thimsy.game.definition` and
  `sys.thimsy.game.package` are cleared, and Nano comes back. The launch's cgroups and processes stay.
  A launch that is not kept is answered `close` (its ladder thaws it): going home ends it.
- **Planes left turned** (CU-TURN-11). The kernel keeps a plane's `rotation` when its program is parked,
  killed or loses its lease, and the next program's plain mode set would be shown with it or refused.
  So `kms::uprightPlanes` puts each such plane off and upright: after a kept launch's lease is revoked;
  when a launch's game has ended, before its stage hears of it (not while another process of the game's
  lives: then at the launch's end); and when Dual Screen's leases end. The Launch module opens the card
  for it where it does not hold it; a card another program is master of is left alone. session.log names
  each plane. A plane that was not turned gets no commit.
- **The list.** `sys.thimsy.launch.parked` is `<n>:<package>` comma-separated, oldest first, the newest
  that fit the store's 91 bytes (about three, so padd keeps the players' devices of those);
  `/run/thimsy/parked.json` is a JSON array of `{n, definition, package, rom, parked_at}` (an
  atomic write). A parked launch being closed is left out of the key; in the file it has
  `"closing": true` until its processes have gone, since its program may write its settings until then.
- **A `<seq>:launch` of a parked package.** Nano asks as for any launch; the module reads launch.json and
  compares it with the parked launches as they are then (`parkedChoice` in `nano/NanoKeepRule.h`; DECISIONS.md
  CU-GROUP-PARITY-B-2, CU-BATCH-NEXT1-1). The same content, or none (Applications), resumes; other content, or
  a page for a browser (`url`), replaces. An app that has ended meanwhile starts as any other. One rule for a
  launch from the home and for one that follows another.
- **Resume.** Nano is held as for a launch; once it has gone the module takes master, makes a new lease and sends it with
  `unpark`; the keys and `oom_score_adj` come back and the request is answered `ok` (padd, seeing the
  same stage pid back, lets go of every held key into the game). Without a lease the stage is told
  `close` and the answer is `error:<why>`.
- **The screen it comes back on** is the one launch.json names now (`output`, or the built-in screen
  without it), whatever it was started on: the TV may have been unplugged or plugged in while it was
  parked, which by itself does nothing to a parked launch. When that is another screen, `unpark` says so
  (`unpark - 90`, `unpark HDMI-A-1 0`), and launch.json is written back with it; its `rotation` stays the
  one the program was started with, which Nano's live turn counts from, and `sdl_program` becomes `0` (the
  plane hook turns it from then on). A TV that has gone by the time of the lease leaves the launch parked,
  answers `error:<output> is not connected any more` and brings Nano back. A game that cannot be shown on
  the new screen is closed by its stage (it saves), which ends with status 4: the `launch_failed` notice.
- **Replace** (a browser keeps its tabs: it writes them down at its close): launch.json is checked first;
  the parked launch gets `close` (its ladder; it saves); Nano is held; the new launch starts once the
  parked launch's stage has exited and its cgroups are removed, or once its ladder is well over (its
  `close_grace_ms` and 7 s, so 10 s by default), when what is left is killed.
- **`<seq>:launch:close:<n>`** (Nano's Launcher, before a launch that would replace, by the same rule on the
  file; in any phase, a game in front included): the parked launch gets `close`, nothing starts, Nano is not
  held, and the answer is `ok` at once, or `error:no parked launch <n>` for one that is gone or closing
  already. Nano waits until the file no longer lists it, writes the new game's settings, and asks for the
  launch. When the close was not taken, that `launch` replaces it.
- **A launch of a package whose parked copy still closes** (`launch`, `next` or `next:park`; Nano, memory
  pressure or its stage's end closed it) starts once that has ended, at the replace's limit at the latest. It
  is never brought back, and another package's launch does not wait.
- **`<seq>:next:park`** (the overlay, for a launch over a kept app): launch.json is checked and kept, and
  the answer is `ok` at once; refused, launch.json is the running launch's own again. It starts when the
  running launch parks, or ends, with Nano still down; with neither in the running launch's `close_grace_ms` and 7 s (10 s by default) it is dropped. A `<seq>:next` between games whose package is parked ends the
  launch in front and brings the parked one back (resume, or replace for other content).
- **Beside the active launch** any number may be parked. A parked stage or game that exits is reaped,
  its cgroups removed and the list updated, without starting Nano.
- **Memory.** While one is parked: a PSI trigger on `/proc/pressure/memory` (`some 200000 1000000`),
  watched for priority events only (the
  kernel's poll of a trigger always says readable), else MemAvailable read once a second (under 100 MB); either ends the oldest parked launch
  (`cgroup.kill`), at most one a second. Nothing is watched while none is parked.
- **A copy that dies as it is asked for.** When the parked game or its stage ends between the request and
  Nano's exit (the kernel's OOM killer takes a parked app first), the app starts anew from launch.json once
  the old copy has gone, as after an eviction. A parked game that has ended is `closing` until its stage goes.
- **Power and sleep.** A power-off or reboot sends every parked launch `close` (or `close now`) with
  the active launch, or alone when the home is in front, and one that was about to come back with them; one
  that closes already is only waited for. The shutdown goes on once all of them have ended, and waits at
  most the longest ladder. A sleep freezes and thaws only the active launch.

### Drives

The session hears of block devices from kernel uevents. `D10cards` (a deferred service) re-sends
`add` for the drives that were there at boot, so the first mounts wait for Nano's first frame. Per
partition:

- never virtual devices, an eMMC's hardware partitions, or anything on an eMMC (`device/type` MMC);
- never a whole disk that has partitions, nor anything under 1 MiB;
- on a GPT disk only the types Android's vold mounts, Microsoft basic data and Linux filesystem data,
  read from the disk's own GPT (both CRCs checked; the backup at its end when the primary is torn, as the
  kernel does). So the `games` entry `D60firstboot` is still
  making (typed Linux reserved) and every card's `data` partition (Linux home) are never mounted;
- on the boot disk only the partition named `games` typed basic data. `D60firstboot` retypes it and
  writes `change` to its uevent; the session reads the GPT again on that event and mounts it;
- on an MBR disk not a PC's own partitions: EFI system (`ef`; a Ventoy stick has one), recovery (`12`,
  `27`), swap (`82`) and members of an LVM or RAID set (`8e`, `fd`), nor one with no type (`00`; an
  installer's ISO image on a stick has one);
- no partition of a disk whose table it can't read, and none that the table does not have at the place
  where the kernel shows it (`start` in sysfs), on an MBR disk also with the length it shows
  (`size`). The kernel runs with `gpt`, so a card that was a Thimsy card and then got another system's MBR
  image still shows the partitions of the old GPT at its end; they lie across the new system's, and a mount
  or a repair would destroy its files. One that starts where the new one starts can end inside its
  filesystem: files past that can't be read or written. Such a card shows no drive until its old table is
  erased on a computer;
- never what is mounted at `/storage/ports` (the ports' image file, below).

A drive is checked, then mounted at `/storage/<id>` with plan 7.3's options:

| Filesystem | Check | Mount options |
|---|---|---|
| vfat | `fsck.fat -a`, only when the boot-sector state bit or FAT[1]'s clean bit says dirty | `utf8,shortname=mixed,dirsync,noatime,nodev,nosuid,noexec,flush,uid=1000,gid=1003,fmask=0002,dmask=0002` |
| exfat | `fsck.exfat -p`, only when the boot sector's VolumeDirty flag is set (OA-13) | `dirsync,noatime,nodev,nosuid,noexec,uid=1000,gid=1003,fmask=0002,dmask=0002` |
| ntfs | none: there is no repair program for it here | `errors=remount-ro,windows_names,nocase,iocharset=utf8,dirsync,noatime,nodev,nosuid,noexec,nosymfollow,uid=1000,gid=1003,fmask=0002,dmask=0002`; `ro,` before them for a volume that was left unclean |
| ext4 | `e2fsck -p`, always | `noatime,nodev,nosuid,noexec,nosymfollow` |

FAT and exFAT keep no owners, so their files look owned by `nano` (OA-27) and group `library`
(ROOT-ORDERS-2), which the games and the apps are in: files and folders 0775.
Nothing on the card changes, so Android sees the same card.

NTFS (CU-DRIVERS-4) is treated as exFAT is, with the same owner. The kernel's driver is a module; the
session runs `modprobe ntfs` for the first such drive. The probe (`io/Blkid.cpp`) reads the volume's flags
and its journal, and calls a volume unclean unless both say it is not: the driver itself does not look
whether the journal is open, and empties it. A journal over 256 MB (Windows makes 64 at most) counts as
unclean too. Nothing is ever forced. The boot card's games drive is exFAT.

The driver writes the whole journal before `mount(2)` returns, and a slow or damaged drive makes that long.
So a child mounts an NTFS drive (`startNtfsMount`): the drive is `checking` until the child ends, and the
session goes on with everything else. A mount that ends after its drive was pulled is undone; the same drive
put in again waits for that. What exFAT has and this driver has not: `dirsync` does nothing, and the mark
that the volume is in use reaches the drive with the ordinary writeback, up to about 30 s after the first
write. A drive pulled before that looks clean the next time, and there is no check for it here.

`nosymfollow`: Nano, File Transfer, Syncthing and root follow no symbolic link on a card, so none leads
them off it (ROOT-ORDERS-2). A launched game or app does follow them, in its own view.

Every drive mount carries `nosuid` and `nodev`: the options above say so, and on a device the
session's own mount calls add both whatever the options say (`kDriveMountFlags` in
`src/io/Idmap.h`). Through an idmapped mount (below) a process of uid 1000 creates files stored as
the drive's owner (often root), setuid ones included.

ext2/3/4 drives that are not read-only are mounted for Nano, which runs as `nano` (OA-27, OA-29). A
drive made on a PC carries the PC user's uids, so the session mounts it first at a private staging
point (`/run/thimsy/session/stage/<dev>`) and reads the owner of its top folder. The stage directory
is a private bind of itself, so nothing mounted under it reaches Nano's namespace. That bind is the
one mount that does propagate (everything under the shared `/` does), so the session makes it once at
start, before Nano starts (after detaching one an earlier session left, which propagates too), never
later, and detaches it when it exits. If it cannot be made private, ext2/3/4 drives show
`mount_failed`. Then:

- a superblock that is read-only although the mount asked for writable (ext4 found errors while
  mounting; from Linux 6.15 on only the option `emergency_ro` says so): the mount is moved to
  `/storage/<id>` as it is (`ownership` `fs_error`);
- owned by uid 1000 already: the mount is moved to `/storage/<id>` as it is (`ownership` `nano`);
- else an idmapped mount (kernel 5.12 and later, `CONFIG_USER_NS`, OA-34): a user namespace whose
  only mapping is the owner's uid and gid to 1000 (a child unshares its user namespace and waits
  while the session writes its `setgroups` (`deny`), `uid_map` and `gid_map`, then opens its
  `ns/user`), `open_tree(OPEN_TREE_CLONE)` of the staging mount, `mount_setattr(MOUNT_ATTR_IDMAP)`
  with that namespace (setting `MOUNT_ATTR_NOSUID`, `MOUNT_ATTR_NODEV` and `MOUNT_ATTR_NOEXEC` in the
  same call) and `move_mount` to `/storage/<id>` (`ownership` `idmapped`). The drive's files
  look owned by `nano`, and what Nano writes is stored as the owner's uid, so the PC sees nothing
  changed. Files of other uids show as `nobody`. Root itself has no id in the mapping, so it can read,
  change and delete files there but make none (`Value too large for defined data type`): a copy over
  SFTP or `scp`, which log in as root, fails on such a drive. File Transfer over USB works;
- when any step fails (`EINVAL`, `EPERM`, `ENOSYS` or anything else): the staging mount is made
  read-only (that mount only) and moved to `/storage/<id>` (`ownership` `needs_decision`), and the
  session logs why. A `take-ownership` request mounts the drive again writable at the staging point,
  chowns its top folder to 1000:1000, detaches the read-only mount and moves the new one in (a
  per-mount flag does not propagate, so Nano's namespace needs the new mount). When that writable
  mount is refused because the superblock went read-only meanwhile (`/proc/self/mountinfo`'s
  superblock options say `ro` or `emergency_ro`), the drive shows `fs_error`. A `keep-read-only`
  request records the user's "no" (`/storage/.config/thimsy/keep-read-only`): that drive then shows
  `declined` instead of `needs_decision` at every mount, until a `take-ownership` succeeds.

The staging mount is detached in every case. A respawned session reads an adopted mount's ownership
from `/proc/self/mountinfo`: a superblock that is `ro` or `emergency_ro` means `fs_error`; else
`idmapped` in the mount's own options means `idmapped`, and `ro` there means `needs_decision` (or
`declined`, as above).

Nano runs as `nano` since OA-27's switch (W40-D14c; `kNanoRunsAsNano` in `Session.cpp`), so ext2/3/4
drives get the `ownership` above. With the switch off, Nano would be root and the drives mounted as
they are, with no `ownership`: root needs no mapping, and could not create files through one.

A check that exits above 1 (above 3 for `e2fsck`) leaves the drive `check_failed`; a clone that waits
is then used in its place, as after a failed mount. A card pulled while
being checked stops the check and is never mounted; one pulled while mounted is detached
(`umount -l`). A device that an earlier mount still holds (detached, with a file open: a USB card reader
stays the same device when its card is changed), or that a check which would not end still runs on, is
neither checked nor mounted: `check_failed` or `mount_failed` until it is taken out and put in again. A
session that starts again detaches a `/storage/<id>` whose device no longer knows of the mount (the card
was pulled while no session ran). Filesystem serials and labels are read from the superblocks by the session itself
(`src/io/Blkid.cpp`): there is no libblkid.

### The ports' image file

PortMaster and its ports need links and execute bits, which exFAT and FAT do not keep, and more room than the
128 MiB data partition has. So `/storage/ports` is an ext4 image file on the drive with the games,
`<drive>/Thimsy/PortMaster.img` (OA-55 Q22, DECISIONS.md CU-PORTS-IMAGE; `core/PortsImage.h` has the rules and
the steps, `io/PortsImageIo.h` the device's side, `modules/PortsImage.h` when they run). Without one it is the
plain folder on the data partition, as before.

| When | What |
|---|---|
| Boot | Nothing before Nano's first frame. Then, in a child at low priority: the image a drive has is checked and mounted. None is made, and a drive without one costs one look for the file |
| After the deferred services, `D61ports` asks | What a first port would wait for is done ahead, at nice 19 in a session of its own and in the disk's idle class (CU-PM-READY-8, "Ahead of the first start" below) |
| PortMaster starts | No image: it is made, and what the plain folder has moves in. Nearly full: it grows. The launch waits meanwhile (`Module::launchFilesReady`), with Nano's start picture on the screen |
| A port starts | A mount that still runs is waited for, and a damaged image is repaired. With no image on any drive one is made, as at PortMaster's start, so a port's saves are on the card from its first game on (CU-CARD-FILES-15). With no drive, no room or a step that fails the port starts in the plain folder, without a notice, and no other port tries again while the card stays in |
| A port or PortMaster has ended | What the image still has in memory is written to the card (`syncfs`, in a child) |
| "Safely remove" | The image is unmounted first. While a port, PortMaster or a job uses it, the eject is refused with the reason |
| The card is pulled | The image is detached at once; ports that run lose their files, as games on that card do |
| Sleep | Nothing of its own: the sleep's `sync` covers it, and the drives stay mounted |
| Power off | A job is waited for at most 15 s. Then init's `rcK` unmounts everything under `/storage`, the last mounted first, so the image before its drive |
| A session that starts again | The image stays mounted and is taken over. `/run/thimsy-ports.lock` keeps a job that still runs and a new one apart |

**Ahead of the first start (CU-PM-READY-8).** `D61ports` writes `image` and then `files` to
`sys.thimsy.ports.prepare`; `sys.thimsy.ports.prepared` answers `image:yes` (one is mounted), `files:yes`, or
`:none` when there will be none now.

- `image`: with no image on any drive one of 640 MB is made (`Goal::Ahead`), only on the drive meant for it: the
  emulator files' card, or the boot card where none is set. Not on FAT, not where a start's own image would be
  smaller (under 2.5 GB free), not read-only, not once a port or PortMaster has started or is parked. What the
  plain folder has moves in, as at a start. It has the usual steps, so a cut leaves `PortMaster.img.new` and
  nothing else.
- `files`: `run-port --prepare` copies PortMaster's control folder, puts its lists of ports there and makes the
  ports' home. The session runs it as it runs a port (`io/LaunchFiles.h` has what the two share): PortMaster mounted from the games drive, the launch's view of the folders, user `game`. A
  game can write in that folder, so nothing of it is done as `nano` or root. Only in an image.
- During the setup wizard (`sys.gammaos.nano.setup_active` is `1` when the job starts; CU-PM-READY-15) the image
  gets a start's own size at once, under the same rules, and both jobs have the usual priorities. When the wizard
  ends beside one, it goes to nice 19 and the idle class. The wizard waits for the end of `D61ports`, not for
  these keys.
- A launch that needs the ports waits for the job that runs, which then gets the usual priorities; what failed it
  tries itself. A power-off does not wait: init ends the job with the other programs. "Safely remove" ends it,
  deletes a half image and goes on; when the job does not end at once the eject is refused, and the half image goes
  with the job. A question a session did not answer is answered by the next one.

**Beside Syncthing (CU-PM-READY-13).** A job that makes an image or grows one starts only once Syncthing's daemon has
ended: the module sets `sys.thimsy.ports.hold`, the `Syncthing` module ends the daemon and answers in
`sys.thimsy.syncthing.held`, and after the job the daemon starts again with a view of the image. Without a daemon
that costs one turn of the session's loop. A daemon that has not ended after 12 s stops the work ahead, which the
next boot asks for again; a start of the user's goes on.

**Which drive.** Of the writable drives that have an image, the emulator files' card
(`persist.gammaos.nano.emu_sd_card`), else the boot card, else the first; a new image goes by the same order.
`sys.thimsy.ports.image` has the drive's id, "" for the plain folder; Syncthing's views follow it. In
`emu_sd_card` a `#` and the card's serial may follow the id; the id counts. Linux's Nano does not set that key today, so in practice it is the boot card.

**Size.** 4 GB, but at most a quarter of what the card has free, at least 512 MB, and 256 MB stay free on the
card. It grows at PortMaster's start, back to that much free room, once a quarter of it is used up and there
are 256 MB to gain. So the 640 MB image made ahead without the wizard gets its full size when PortMaster is first opened, and that start waits
for it. While a port is kept behind the home, which has files open there, PortMaster starts at once with the room
there is, and a later start grows the image; other kept games and Syncthing do not stand in the way. On FAT 1
GB at a time and never 4 GB in all. With no room for an image PortMaster uses the plain folder while that has
160 MB free or PortMaster in it already; else the home says "PortMaster needs at least 1 GB of free space on
the card" (the `launch_failed` notice with `ports_room`). One install larger than what is free fails in
PortMaster; its next start grows the image.

**Why it is not an ordinary ext4 image.** exFAT has no sparse files: giving a file its size is quick, but the
first write past a file's valid length writes zeros up to there, with the file locked. An ordinary ext4 file
system writes at its middle and end, which would write the whole image once. This one has one flex group, its
metadata and journal at the front and no backup superblocks (`mke2fsArgs`), and is mounted with
`mb_optimize_scan=0`, so it fills from the front. It is made as a sparse file in `/run`, and only the blocks
that hold something go to the card. Such a file system grows only while it is unmounted. FAT has no valid
length: the kernel writes zeros over all of a new file.

**Moving in.** The new image is `PortMaster.img.new` until it is complete: the plain folder's files are copied
into it and synced, and only then does it get its name. Then `/storage/ports` is renamed to
`/storage/.ports-moved-<the image's UUID>`, a new `/storage/ports` is made, the image is mounted there, and the
old folder is removed. A cut at any step leaves the files whole in one of the two places, and the next mount of
that image finishes the removal. Set aside in one step, the old folder is never one that is in use again: ports
installed in the plain folder while the card was out stay there, under the image. A cut in the moment between
the two renames leaves the old folder under the image for good, which costs room and no file. Nothing moves
while a port or PortMaster is parked behind the home (`parked.json`), since it would go on saving in the old
folder: PortMaster then starts in the plain folder, and a later start moves it.

**Checks.** `e2fsck -p` before every mount, all of it (`-f`) for an image this device did not make or check
before (`/storage/.config/thimsy/ports-images`). What `-p` leaves is repaired (`-y`) only when the user starts
PortMaster or a port, since it can take files away; an image that stays damaged is never mounted or replaced:
"PortMaster's files on the card could not be repaired" (`ports_damaged`). To start again, delete the file on a
computer. The image has no backup superblock, and `resize2fs` writes the superblock in pieces, so a copy of it is
kept in `/storage/.config/thimsy/ports-image-head` while the image grows, and put back if `e2fsck` cannot open
the image afterwards. A file cut short, or an ext4 with features ours lacks (all three feature words), is refused
before any program reads it. While a loop device still has the file, whatever namespace has it mounted, it is neither
checked nor grown, and mounted through that same device: two devices would be two file systems over each other.

**Security.** The image is where a computer, and any game that sees the drive, can write, and the kernel's ext4
code reads it as root: a made-up image could reach a fault in that code, as an ext4 card can that is put in
the slot. Taken against it: `nosuid`, `nodev`, `errors=remount-ro`, the checks above, and only the features our
own image has. `noexec` cannot be set: ports are programs. Not closed: a game run as `game` can write into the
file on exFAT, where files have no owners. Hiding the folder from launches would need a mount inside the
drive's view, which an eject would not take along, so the card would stay in use after "Safely remove".

**On a computer.** Copied to another card the image works there. Overwritten or deleted over USB while the
device runs, the old file stays in use until it is unmounted. Restore Default Settings keeps it, as all on the
games drive, and erases the plain folder.

A job writes `/run/thimsy/log/ports.log` and is stopped after 15 minutes. It closes the session's descriptors
first, so the display and the drives are not held by it. Nano finds the ports at its next scan of the lists,
within half a minute of the mount.

## Modules

The session features of the Linux catch-up (`linux-catchup-plan-v2`: performance profiles, the
battery, docked output, the sound card route, shader preload, the USB gadget and the rest) are
modules, so each adds files instead of editing `Session.cpp` (DECISIONS.md CU-REG-SESSION). Written,
uncompiled (OA-36). The interface is `src/core/Module.h`; `src/modules/README.md` says how to add one.

**What a module is.** One file pair, `src/modules/<Name>.h` and `.cpp` (MIT, I5), defining
`make<Name>Module()`. The Makefile and CMakeLists.txt find `src/modules/*.cpp` by wildcard and write
the sorted list into a generated `modules.inc`, which `src/modules/ModuleList.cpp` turns into
`makeModules()`. Its tests are `tests/<name>_test.cpp`, found the same way. Modules start in name
order before Nano and stop in reverse order when the session stops. A module whose start fails is
left out (logged) until the session starts again; one that throws is logged and keeps running.

**What a module declares**, once, before it starts:

| Declaration | What the session does with it |
|---|---|
| Request verbs, by prefix (`perf:`, `launch`, `reboot:safe`) | A request the built-in verbs refuse goes to the module with the longest matching prefix. A prefix matches a body equal to it, a body starting with it when it ends in `:`, or a body starting with it and then `:`. Built-ins win: a built-in's bare name, or anything under a built-in that takes an argument (`eject:`), is refused at start and logged. The module answers at once (`ok`, `error:<why>`) or later, through its context. |
| Uevent subsystems (`drm`, `power_supply`, `extcon`, `udc` ...) | Added to the uevent filter (`io/Netlink.h`); each event of the subsystem goes to the modules that declared it. Events of a subsystem nobody declared are dropped before they are parsed. |
| Store keys to watch: a key, or a prefix ending in `.` or `*` | The module hears of a change of value (not of a write of the same value, unless a module asked for the key's next write with `Context::hearNextWrite`, as `WriteBuffer` does after a write that failed; a removed key reads empty). Keys in the run directory come through the session's existing watch. `persist.*` keys live in one file, so the session watches that file's directory too, only when some module watches a `persist.*` key, and compares the watched keys after each replace. |
| Sleep steps: before the suspend or after the wake, at a rank | Put into the sleep plan by rank (`core/SleepPlan.h`'s `sleeprank`: 100 the power state, 110 the backlight, 200 the game stopped, 300 Wi-Fi, 500 sync, 600 the family hook, 700 `mem_sleep`, 800 the suspend; after the wake 200 the backlight, 210 the hook, 300 the game continued, 400 Wi-Fi, 900 the power state). A step runs after the built-in steps of its rank or lower; nothing runs after the suspend or after `sys.thimsy.power.state=awake`. Steps run on the session's thread and keep under a second. |

**What a module gets** (`Context`): the store, the clock, `sysfs()` and `path()` under `--root`
(so the same code runs on fake hardware), `device.json` and the family, `tool()` and `spawn()` (its
child's exit comes back to it), the session's log, `request()` to run any request body unanswered
(`sleep`, `poweroff`, `brightness:40`, another module's verb), the game's process group, whether
Nano runs, timers, and `gameEnvironment()`. Two more since SESSION-LAUNCH (CU-SESSION-LAUNCH-2):
`watchFd()` puts a descriptor of the module's into the session's epoll loop (`onFdReady` while it is
readable or hung up; with `priorityOnly`, on a priority event such as a PSI trigger's instead of readable), and `holdNanoForLaunch()` holds Nano for a launch the module starts itself
(`onLaunchReady` once Nano has gone; `cancelLaunch()` or `launchEnded()` let it come back). One
module holds Nano at a time; the Launch module is the one that does.

**At run time** a module can also:

- set timers. They are deadlines the epoll loop already waits for, on `CLOCK_MONOTONIC` (which
  stops during a suspend). A module with no timer adds no wake-up, and nothing in the session runs
  per frame;
- add to the environment of each Nano the session starts, after the GPU pack's environment and the
  session's `ALSA_CARD` (Sound card, above); a module's value for a name replaces the session's;
- add to a game's environment (`gameEnvironment(GameInfo)`: the definition id, kind, ABI, hook mode
  and display of the launch, and launch.json's other string fields). The game's environment is the
  GPU pack's, then every module's contribution; SESSION-LAUNCH's Launch module, which forks the
  game, adds overlay.md 4.2's own variables. Modules contribute in name order, and a later module's
  value replaces an earlier one's;
- hold a doze: while its doze reason is not empty, a sleep turns the screen off and waits (Sleep,
  above). It tells the session when the reason ends, so a doze nobody holds any more becomes the
  sleep. The session looks who holds it from its loop, once every module has heard the event, never
  inside the module's call.
- say what is wrong with a launch's programs, mount them and hear when they are done with (`programTrouble`,
  `mountPrograms`, `programsDone`; the `Programs` module answers), and take its covers off a drive before an
  unmount (`coverDrive(drive, on)`; `Launch` and `Syncthing` have them), CU-PROGRAMS;
- hold back an eject (`releaseDrive(id)`, W40-D8d): the session asks every module before it
  unmounts a mounted drive, and a module that still uses the drive lets go of it first or answers
  why it can't, which becomes the eject's `error:` answer. The `Usb` module is the one that does.
- hear which screen the game about to start or come back is for (`onLaunchScreen(output)`), before it has
  a pid. `DisplayRoute` is the one that does (Docked output, above).
- give a launch's children a descriptor (`launchFds(GameInfo, LaunchFds&)`, DUAL-1): once Nano has
  gone for a launch, the module holding Nano asks every module (`Context::launchFds`), and each may
  add one descriptor for the game and one for the overlay. The Launch module has the game inherit
  its as fd 9 with `THIMSY_DRM_LEASE_FD=9`, and thimsy-stage its overlay's as `--lease-fd 4`; a second
  descriptor for the same child is not passed on (logged). The module keeps its copy open and hears
  `onLaunchEnded` when the launch ends, before Nano is started again. `DualScreen` is the one that
  does (Dual Screen, below).

**Shared runtime keys.** Keys that several catch-up packages of one wave write and read, fixed here
so they agree. Each is written by one module only.

| Key | Written by | Read by | Meaning |
|---|---|---|---|
| `sys.thimsy.safe_mode` | SESSION-SYS's `SafeMode` module, at boot, from `persist.thimsy.safe_mode_next` (which it then clears, so safe mode lasts one boot) | SHADER-PKG's `ShaderPreload` module (adds no `LD_PRELOAD` while it is `1`); EMU-DEFS' `NanoEmuDefs` (skips user definition folders and port definitions while it is `1`) | `1` for a one-boot safe mode; unset otherwise. |
| `sys.thimsy.display.docked`, `.output`, `.hdmi`, `.external` | DISP-OUT's `DisplayRoute` module | Nano (its Linux Display reads `.output`; `Cap::ExternalDisplay` reads `.external`); the session's sound card for Nano and AUDIO-ROUTE (`.docked`); STAGE-2's unplug ladder (`.hdmi` with `.docked`); LAUNCH-NANO's `THIMSY_OUTPUT` (`.output`) | Docked output, above. |
| `sys.thimsy.dock.idle` | DOZE's `Doze` module (W40-D7d) | PADD-ACTIONS' dock wake (thimsy-padd asks the session's `wake` for a button, at most once per 2 s, under a game and at the home unless Nano's own sleep loop holds the screen off); Nano's Linux Dock seam (its home sleep loop wakes on a button) | `1` while the device dozes docked (a TV or monitor connected, on outside power, a sleep turned into a doze that a button wakes); `0` otherwise (The docked doze, above; DECISIONS.md CU-W40-D7-4). |
| `sys.thimsy.game.definition` | SESSION-LAUNCH's `Launch` module | PADD-ACTIONS (per-emulator action sets); the overlay | The running launch's definition id (Other keys, above). |
| `sys.thimsy.game.package` | SESSION-LAUNCH's `Launch` module | padd's Back hold (is this app on Keep Running's list); the shader hook in the game (`4x3.exclude`, `4x3.window.<package>`) | The running launch's package, from launch.json; empty with none, and while it is parked. |
| `sys.thimsy.game.browser` | SESSION-LAUNCH's `Launch` module | thimsy-padd (`BrowserMode`) | `1` while the running launch's definition is a web browser (CU-BROWSER), so the pad drives the page; empty otherwise. |
| `sys.thimsy.game.kind` | SESSION-LAUNCH's `Launch` module | thimsy-padd (`facesByPrint`) | The kind of the running launch's definition (`retroarch`, `standalone`, `app` or `port`), written before the pids: outside RetroArch the RG ARC's A, B, X and Y go by their print (CU-ARCD-LABELS-1); empty with none. |
| `sys.thimsy.launch.parked` | SESSION-LAUNCH's `Launch` module | thimsy-padd, which keeps a parked app's players' devices (Nano reads `parked.json`) | The parked launches that stay, the newest that fit (Parked launches, above). |
| `sys.thimsy.bt.resume` | BT-AGENT's `BtSleep` module, after a wake that follows a sleep it powered Bluetooth off for | `thimsy-btagent` (`bluetooth.md`) | A number that changes at each such wake (the session's clock in ms): power the controller on and reconnect the trusted input devices. |
| `sys.thimsy.btagent.ready` | `thimsy-btagent` (not a module) | `BtSleep`; Nano's Linux Network | `1` while the pairing agent is BlueZ's default agent. |
| `sys.thimsy.leds.follow` | RGB-FOLLOW's sampler at Sampling FPS: Nano at the home (`NanoMenuRgbFollow.cpp` with the shared `NanoRgbFollow.h`, `#RRGGBB`, W40-D12), and over a game the plane hook (W40-D12b) | RGB-LED's `Leds` module | Follow Screen's colour: `RRGGBB` for every LED, or `RRGGBB,RRGGBB` for the left and the right side (`#` allowed). Shown as it comes (the sampler applied the brightness), with a fade of one sample period. Unset: no sample yet (the LEDs stay dark in Follow Screen). |
| `sys.thimsy.padd.startselect` | thimsy-padd, only while `persist.gammaos.startselectled` is `1` (`core/StartSelect.h`, CU-RGB-LED-12) | RGB-LED's `Leds` module | `1` while Start and Select are held together on a pad, `0` after; written on a change only. Its turning `1` flashes the LEDs when Start+Select LED is on. |
| a game's `ALSA_CARD` | AUDIO-ROUTE's `AudioCard` module, as a game-environment contribution, chosen at the launch | the game (ALSA's `default`, `default`'s `CARD` argument in 20-route.conf) | From SESSION-LAUNCH on (the session forks every game) this module contribution is the game's one source of `ALSA_CARD`, and Nano's launcher does not set it; the session's own code puts no `ALSA_CARD` in a game's environment. Until then a game Nano starts inherits Nano's `ALSA_CARD` (Sound card, above). Nano's own `ALSA_CARD` stays the session's choice (Sound card, above): `AudioCard` adds only `THIMSY_AUDIO_ROUTE` to Nano's environment. |
| `sys.thimsy.audio.headphones` | EQ's `Jack` module, on every change | thimsy-eq's plugin (Speaker Only); AUDIO-BT's Multi-Volume | `1` while a plug is in the headphone jack, else `0`. From the jack's extcon (`HEADPHONE=1` or `MICROPHONE=1`, Android's source), re-read at each extcon uevent, or from its input switch (`SW_HEADPHONE_INSERT`, `SW_MICROPHONE_INSERT`), read with `EVIOCGSW` every 500 ms only while Enable EQ with Speaker Only, or Multi-Volume, needs it (DECISIONS.md CU-EQ-9). |
| `THIMSY_AUDIO_EQ` (Nano's and each game's environment) | EQ's `Jack` module | `/etc/alsa/conf.d/30-eq.conf` | `plugin` when thimsy-eq's alsa-lib plugin for the program's ABI is on the image, else `plain` (unset is `plain`): which end AUDIO-ROUTE's `thimsy_pre` takes (CU-EQ-6). |
| `sys.thimsy.audio.a2dp` | AUDIO-BT's `thimsy-btaudio` (not a module) | AUDIO-ROUTE's `AudioCard` module (the card rule); the session's volume (through the card) | `1` while a Bluetooth sink is connected and forwarded to; removed otherwise, and by `D35bluetooth stop` (`bluetooth.md`, Bluetooth audio). |
| `sys.thimsy.display.leases`, `.dual`, `.leased`, `.second`; `sys.gammaos.display.main_now` | DUAL-1's `DualScreen` module | Nano (`Cap::DualScreen` reads `.dual`; the Main Screen row and `DisplayRoute` read `main_now`; the home lights `.second`); a device check (`.leases`, `.leased`) | Dual Screen, above. |
| `sys.thimsy.audio.card` | AUDIO-ROUTE's `AudioCard` module | Nano's `AudioAlsa` (under `launch`), the routing PCM (`type thimsy_route`, under `live`) | The card the session chose, `0` to `7`, written on every change of the choice (Sound card, above). |

The plan names the modules of each package (`linux-catchup-plan-v2.json`, the ownedPaths under
`src/modules/`). REG-SESSION added the registry and no module: with none, the session behaves
exactly as before. The modules so far (catch-up wave 2): SESSION-LAUNCH's `Launch` (Launches, above),
AUDIO-ROUTE's `AudioCard` (Sound card, above), DISP-OUT's `DisplayRoute` (Docked output, above),
BT-AGENT's `BtSleep` (Sleep, above), SHADER-PKG's `ShaderPreload`, SHARES' `Shares`, UPDATER's
`Update`, RGB-LED's `Leds`, EQ's `Jack`, CHARGE-SCREEN's `Charge` (Charge screen, below; wave 3), SESSION-SYS's (System modules, below) and SESSION-POWER's;
in wave 3, SYNCTHING's `Syncthing` (Syncthing, below); in W40, `Usb` (USB file transfer, below) and
IIO-ACCEL's `Accel` (Screen Orientation Auto, below);
on the Later list, `DualScreen` (Dual Screen, above).

**Screen Orientation Auto (`Accel`, IIO-ACCEL; DECISIONS.md CU-IIO-ACCEL-1).** Only on a device
whose `device.json` has a `sensors.accel` block: the session reads that IIO accelerometer (by name,
`in_accel_*` with scale/offset and the block's mount matrix) and publishes `sys.thimsy.accel.present`
and `.turn` (Other keys, above). It polls every 500 ms only while Screen Orientation is Auto, and
asks for `restart-nano` when the stable turn no longer matches the home's
(`sys.thimsy.display.home_turn`) on the panel, awake, with no game, at most once per 5 s. A declared
sensor that has not probed is looked for again every 5 s and on an `iio` uevent, and one that goes
away drops `present` on its uevent, so Auto (`Cap::Accelerometer`: the device flag and `present`)
is offered only where the reader can turn the home. No supported device declares one yet.

**SESSION-POWER's modules** (DECISIONS.md CU-SESSION-POWER; written, uncompiled):

| Module | Declares | Does |
|---|---|---|
| `Battery` | `power_supply` uevents; a wake step (rank 850) | Reads `/sys/class/power_supply` (a supply with `scope` Device, a pad's battery, is left out) at each uevent, every 60 s and after each wake. While not on outside power: the `battery_low` notice once at 20 % and once at 10 % (re-armed by outside power or the level back at 25 %). At 0 % or under `device.json` `power.shutdown_mv`, not on outside power or on a charger too weak to stop the battery's "Discharging": read again 10 s later, the notice, then read once more and `poweroff` 3 s after it; a plug-in, or a level that is no longer empty at either reading, starts the 10 s again. |
| `PlugWake` | `power_supply` uevents; `sys.thimsy.power.state`; a sleep step (rank 650) and a wake step (rank 150) | Before the suspend, each charger's `power/wakeup` on (`device.json` `power.charger_wakeup`, else each charger's `device/power/wakeup`); after the wake, back as it was. A plug change that woke the device (its `wakeup_active_count` rose and Power was not pressed; with no readable count, one that did not rise, or no power key to read, the wake lights as usual; `wakeup_count` stands still, since the session does not write `/sys/power/wakeup_count`): a plug-in after 20 s without power, or the first since boot, lights the screen, except at 95 % or more less than 5 minutes after an unplug at 95 % or more once a plug-in met the wake rule (fix-review2-3); any other change inside 20 s, a full replug, or an unplug at 95 % or more, keeps the wake dark; an unplug after 20 s with power keeps it dark, holds a doze 10 s and lights the screen if the power is still out, unless Power or the lid lit it meanwhile, which ends the check. The same while dozing. Times on `CLOCK_BOOTTIME`. `device.json` `power.plug_wake` false turns it off. |
| `Doze` | `power_supply` uevents; `sys.thimsy.display.hdmi`, `.docked`; `sys.thimsy.power.state`; the verb `wake` | Holds a doze (its reason "docked on outside power") while docked on outside power, so a sleep keeps the device up; lets it go when undocked or unplugged. Writes `sys.thimsy.dock.idle` (`1` while dozing for it, else `0`). `wake`: ends a doze with the screen on (`wakeScreen`); awake, nothing (The docked doze, above; W40-D7d). `device.json` `power.dock_wake` false turns it off. |
| `Sounds` | `power_supply` uevents; a sleep step (rank 150) and a wake step (rank 250) | With the marker `/usr/share/thimsy/features/charging-sounds` and `persist.thimsy.sound.charging` not `0`: `charging.wav` when outside power comes. With the marker `lock-sounds` and `persist.thimsy.sound.lock` not `0`: `lock.wav` before the sleep (waited for, under 0.9 s) and `unlock.wav` after a wake that lights the screen; neither while the screen is kept dark (a dark wake and the sleep again after it). `aplay -q -D default` from `/usr/share/thimsy/sounds`, with the `ALSA_CARD` Nano was started with. |

Two calls on the session were added for PlugWake (`Services`, not pure virtual): `keepScreenOff` and
`wakeScreen` (Sleep, above), with `screenKeptOff` to ask whether the panel is dark from such a wake.

### Charge screen (`Charge`, CHARGE-SCREEN)

`src/modules/Charge.{h,cpp}`, charging while off (FEATURE-GAPS Y-10; DECISIONS.md CU-CHARGE-SCREEN).
Written, uncompiled (OA-36).

- **When.** Only on a boot a charger started: U-Boot's `boot.cmd` adds `thimsy.boot_reason=charger`
  (patch 0900 tells a charger's power-on from a restart), and `S00base` records
  `sys.thimsy.boot.reason=charger`. On every other boot the module reads that one key at its start
  and does nothing more: no timer, no uevent, no key watch.
- **Instead of Nano.** At its start, before the supervisor's, it holds Nano for a launch of its own
  (`holdNanoForLaunch`); `Supervisor::start` then spawns no Nano at all, and with no Nano neither the
  first frame nor the 30 s fallback runs the deferred services. From `onLaunchReady` it runs
  `/usr/bin/thimsy-charge` (`linux/src/thimsy-charge/README.md`) with `device.json`'s
  `panel.rotation` (`--rotation`) and `power.key.match.name` (`--power-key`); its output goes to
  `/run/thimsy/log/charge.log` and its pid to `/run/thimsy/charge.pid`. thimsy-charge grabs the power
  key, so the session's own key handling (sleep, the 7 s hold) sees no press while it runs.
- **How it ends.** Exit 0 (Power held 2 s): `sys.thimsy.charge.state=boot`, the launch ends, and the
  supervisor starts Nano at once; its first frame runs `rcD` as on any boot. Exit 3 (the charger out
  10 s): `sys.thimsy.charge.state=poweroff` and the orderly `poweroff`, Nano still held. Any other
  exit, a death, or a start that failed: the boot goes on as for exit 0. A start that failed ends
  the launch from a timer at 0 ms, in the loop after the supervisor's start, never from inside
  `onLaunchReady` (which runs before the session's mounts and its orphan-Nano kill).
- **A session started again** in the same boot: with the state `boot` or `poweroff` the module does
  nothing; with `charging` it kills the earlier session's `thimsy-charge` (the pid file, checked by
  `/proc/<pid>/comm`) and starts its own.

Tests: `tests/charge_test.cpp` (the module through a `ModuleHost` with a fake `Services` that holds
Nano as the session does), `tests/supervisor_test.cpp` (a launch held before the start), and the
E2E's `ChargeBoot` and `ChargeUnplugged` (a stand-in `thimsy-charge`).

## System modules

SESSION-SYS's modules (DECISIONS.md CU-SESSION-SYS; FEATURE-GAPS S-4, S-5, S-13, S-14, S-18, S-22,
S-26). Written, uncompiled (OA-36). Each does as root what Nano, which runs as `nano`, cannot:
governors, clocks, swap, the fan, the boot flags. Nano's side is SEAM-SYS's seams (performance mode,
factory reset, clock) and the settings rows (`settings.d/session-sys.inc`, SEAM-SYS's `sys.inc`).

**Verbs.**

| Verb | Module | Does | Answer |
|---|---|---|---|
| `perf:stock`, `perf:max`, `perf:powersave` | Perf | Keeps the mode (`sys.thimsy.perf.mode`) and runs the family hook's `perf-<mode>`, unless Battery Saver or the fixed mode is on (below). | `ok`; `error:no family hook` (the device has none) or `error:the family hook has no perf-<mode>` (it lacks the action); the mode is kept all the same in both; `error:unknown performance mode '<x>'` |
| `perf:fixed-on`, `perf:fixed-off` | Perf | A game's fixed performance mode (Nano's `sys.gammaos.nano.fixedperf`, G9-13): the hook's `fixedperf-on`; off runs `fixedperf-off`, then the kept profile again. | `ok`; `error:no family hook` |
| `factory-reset` | FactoryReset | Writes `/storage/.factory-reset` (durably) and reboots; `S00base` erases the settings at the next boot (below). | `ok`; `error:the data partition is not mounted` (a tmpfs `/storage`) |
| `set-time:<epochMs>` | Clock | The system clock (`clock_settime`) and the RTC (`RTC_SET_TIME` on `/dev/rtc0`, in UTC). 2000 to 2099 only. | `ok` (an RTC failure is logged; the clock is set); `error:bad time '<x>'` |
| `sync-time` | Clock | One NTP exchange: `D40time sync` (`ntpd -n -q`, 20 s at most), then the RTC from the clock. Answered when it ends; requests during a run share its answer. | `ok`; `error:no time server answered`; `error:D40time sync exited <n>` |
| `reboot:safe` | SafeMode | `persist.thimsy.safe_mode_next=1`, then the reboot. | `ok`; `error:cannot write ...` |
| `wifi:on`, `wifi:off` | Radios | `D30net start` or `stop` (W40-D14b, CU-W40-D14-7). Radios' jobs run one at a time in the order asked, output to `/run/thimsy/log/session-tools.log`; each is killed after 30 s. Without a request, a `wlan*` interface that appears after Nano's first frame while `persist.thimsy.wifi.enabled` is 1 runs `D30net start` too, at once (nothing is answered); the Wlan module's `wifi:follow` comes 0.5 s later and then finds Wi-Fi running. | `ok` when the script exits 0; `error:exit N`; `error:timed out`; `error:could not run` |
| `wifi:follow` | Radios | `D30net follow`: what runs brought in line with the wlan interfaces there now. The Wlan module asks for it (USB Wi-Fi sticks, below); Nano does not. | as above |
| `wifi:apply:<iface>:<hex id>` | Radios | `wpa-action <iface> APPLY <id>`: the saved network's address, routes and DNS (NET-WIFI, CU-NET-WIFI-10). The interface is 1 to 15 of `[A-Za-z0-9_.-]` and must have `/sys/class/net/<iface>/wireless`; the id is 1 to 64 lower-case hex digits. | as above; `error:not a wireless interface`; `error:bad interface name`, `error:bad network id` at once |
| `bt:on`, `bt:off` | Radios | `D35bluetooth start` or `stop` (D-Bus, bluetoothd, the agent). Nano then runs `bluetoothctl` itself; the bus lets group `nano`, and not a game, an app or Syncthing (ROOT-ORDERS-11), call `org.bluez` (`/etc/dbus-1/system.d/thimsy-nano.conf`, in the Bluetooth pack). | as above; `error:none` when the device has no Bluetooth (the script's 3) or the image no D35bluetooth (`bt:off` is then `ok`) |

**USB Wi-Fi sticks (Wlan).** Nothing else in the image loads a module for a device that is plugged in.
The Wlan module does it for USB Wi-Fi sticks alone: for each USB interface that is there at the start
and has no driver, and for each one plugged in later, it looks for the interface's modalias in the
kernel's `modules.alias`, and runs `modprobe <module>` only when the line names a driver of a fixed
list (`core/UsbWifi.cpp`; those whose firmware the `usb-adapters` pack has, and two that need none).
A USB device can claim to be anything, so no other module can be brought in, and nothing it sends
reaches a program. When a `wlan*` interface comes or goes while `persist.thimsy.wifi.enabled` is `1`,
the module asks for `wifi:follow` 0.5 s later; what comes or goes before `sys.thimsy.boot.deferred_done`
is `1` is asked for then, since D30net's own start runs in the boot. The script chooses the
interface: the built-in one while there is one, else the stick (`init.md`, `D30net`).

**Keys they watch.**

| Key | Module | On a change |
|---|---|---|
| `persist.thimsy.power.saver` | Perf | Battery Saver (Android's global `low_power`, SEAM-SYS's alias): `1` runs `perf-powersave` whatever the mode; `0` gives the mode back. Refused (written back to `0`) while a charger is online, as Android's PowerManagerService refuses it while powered. |
| `persist.thimsy.time.ntp` | Clock | Set via Internet (Android's `auto_time`): `0` runs `D40time stop`, anything else `D40time start`. One run at a time; the newest switch wins. |
| `persist.gammaos.swap.size_mb` | Swap | Virtual Memory: `0` is Off, no file on the card; anything else, also unset or a size from before, is Automatic. |
| `persist.thimsy.swap.card` | Swap | `1`: the card may be used without the image's marker, for a test. |
| `sys.thimsy.swap.ready` | Swap | `1` from `D15swap`: compressed memory is there. |
| `persist.gammaos.fan_mode` | Fan | Fan Speed (below). |
| `persist.gammaos.nano.system_name` | SystemName | System Name (W40-C9, below): the host name and the Bluetooth name. |
| `persist.thimsy.bluetooth.enabled`, `sys.thimsy.btagent.ready` | SystemName | Turned to `1`: the Bluetooth name is asked for again. |
| `sys.thimsy.wbuf.cap` | WriteBuffer | The write buffer's size Nano asks for (W40-D8f, below): both sysctls written. Also read at start. |

**Keys they write.**

| Key | Module | Meaning |
|---|---|---|
| `sys.thimsy.perf.mode` | Perf | The kept mode. A fresh boot starts from Nano's `persist.gammaos.performance_mode`; a respawned session from this key. |
| `sys.thimsy.perf.action` | Perf | The hook action in force (`perf-max`, `perf-powersave`, `fixedperf-on` ...), or empty when the hook lacks it. The module runs it once the menu shows. |
| `sys.thimsy.perf.fixed` | Perf | `1` while the fixed mode is on. |
| `persist.thimsy.power.saver` | Perf | `0` when a charger comes online, or when the saver is turned on while one is. |
| `sys.thimsy.safe_mode` | SafeMode | `1` for the boot after `reboot:safe` (Shared runtime keys, above). |
| `persist.thimsy.safe_mode_next` | SafeMode | `1` until the next start, which clears it. |
| `sys.thimsy.swap.size_mb`, `sys.thimsy.swap.state` | `D15swap`, then Swap | The file's size (MB, 0 for none) and `memory`, `card`, `off` or `error:<why>`. |
| `sys.thimsy.system.name` | SystemName | The name the device goes by: System Name, else `ro.product.model`, else `Thimsy`. |
| `sys.thimsy.wbuf.applied` | WriteBuffer | The size last written to both files, or `error:<size>` when a write failed. |

**Performance and Battery Saver (Perf).** The hook action is the fixed mode's `fixedperf-on` while
that is on, else `perf-powersave` while Battery Saver is on, else `perf-<mode>`. Hook runs are
children (`sh /usr/share/thimsy/family/<family>/hook <action>`, logged to `session-tools.log`), one
at a time, in order; a newer profile replaces one still waiting. The boot keeps the hook's `boot`
clocks (full speed) until the menu is on the panel (`sys.thimsy.nano.menu_shown`), or for 30 s after
Nano was started when it does not come; then the module applies the action. The charge screen starts no
Nano, so the 30 s do not run there. A verb or Battery Saver before that applies at once. A session
started again after the menu showed applies the action at its start. After each
wake a step at rank 220 (just after the hook's `sleep-post`) runs it again, as Android's
`nanoRestorePerfClock` does. A charger is a `power_supply` (not a battery) whose `online` reads `1`;
the module re-reads them at each `power_supply` uevent. Quick Menu > Device > Performance Mode shows
when the hook's `# thimsy-hook-actions:` line lists `perf-max` (`Cap::CpuProfiles`). While a
launched program starts (`sys.thimsy.game.pid` set, `sys.thimsy.game.drawn` not yet, 30 s at most)
the mode `stock` runs `perf-max`, where the hook has it; `powersave`, Battery Saver and the fixed
mode are left as they are (CU-ARCD-JOEY64-4).

**Clock.** Under `--fake-hw` the clocks are files: `run/fake-hw/clock` (epoch ms) and
`run/fake-hw/rtc` (`YYYY-MM-DD HH:MM:SS`, UTC), so the E2E never touches the host's clock. While NTP
is on, the RTC is written from the system clock when the session stops (at power-off), so the time
ntpd kept survives a power cycle.

**Swap.** Compressed memory and the swap file on the games drive: the section of that name, below.

**Fan Speed (Fan).** Only on a device whose `device.json` has a `fan` block
(`linux/schema/device.d/fan.schema.json`; `Cap::Fan` is `ro.thimsy.device.fan`). `off` sets the PWM
to 0, `max` to the block's `max`; `cool` runs the curve `cool` (the block's, else a built-in one),
reading the temperature every 2 s; `auto` (the default) gives the fan to the kernel (`pwm_enable` =
the block's `auto_enable`), or, on a device without kernel control, runs the curve `auto`. Only a
mode with a curve keeps a timer. A falling temperature lowers the fan 3 °C late; a temperature that
cannot be read runs it at max; each wake writes the mode again. No Linux device has a fan yet: the
curves are guesses (TODO.md).

**Safe mode (SafeMode).** At its start (before Nano) the module moves `persist.thimsy.safe_mode_next`
to `sys.thimsy.safe_mode=1` and clears it, so safe mode lasts one boot. While the key is `1`,
SHADER-PKG's `ShaderPreload` adds no `LD_PRELOAD` (no plane hook, no shaders) and EMU-DEFS'
`NanoEmuDefs` loads only the image's emulator definitions. Nano's Quick Menu > Power > Safe Mode
(`Power::powerAction("safemode")`) sends `reboot:safe`; the row shows with the marker
`/usr/share/thimsy/features/safe-mode` (`Cap::RebootSafeMode`).

**System Name (SystemName, W40-C9).** Nano's System Settings > System Name stores
`persist.gammaos.nano.system_name` (shared code, as on Android, where nothing else reads it). On
Linux it is the device's name on the network and over Bluetooth (the owner's Linux settings split of
2026-12-11). At the session's start and at each change the module resolves the name (the key, else
`ro.product.model`, else `Thimsy`), publishes it in `sys.thimsy.system.name` and sets the kernel's
host name from it: ASCII letters and digits, lowercased, every other run of characters one `-`, at
most 63 (`Kris's RG35XX` is `kris-s-rg35xx`; nothing left is `thimsy`). `D30net` runs `hostname -F
/etc/hostname` only while the kernel's name is still unset, so the session's name stays. Under
`--fake-hw` the host name is the file `run/fake-hw/hostname`. While Bluetooth runs (as BtSleep
checks it), the module runs `bluetoothctl --timeout 5 system-alias <name>` at the start, at each
change, when the switch turns on and when the pairing agent becomes ready; a failure (no controller
yet) is retried every second, ten times at most, and a missing `bluetoothctl` stops it until the
next change. BlueZ keeps the alias with the pairings on the data partition. Syncthing names a fresh
config after the host name; an existing one keeps the name set in Nano's Syncthing menu.

**The write buffer (WriteBuffer, W40-D8f; DECISIONS.md CU-W40-D8-6).** Nano's shared write-buffer
controller (`nano/NanoWriteBuffer.h`) sizes the kernel's buffer for the storage being written, so a
slow card does not hold up every thread that writes. Nano runs as user `nano` and cannot write
`/proc/sys`, so it sets `sys.thimsy.wbuf.cap` (bytes). The module checks the size against the shared
rules in `nano/NanoWriteBufferCap.h` (4 to 64 MiB), reads `vm.dirty_bytes`, and writes it and half
of it as `vm.dirty_background_bytes`, the background part first when the size goes down. It answers
in `sys.thimsy.wbuf.applied`: the size, or `error:<size>` (logged once per kind of failure; Nano asks
again at its next look). S00base writes the 32 MiB idle size at boot; the module only follows Nano.

**Restore Default Settings (FactoryReset).** At the next boot `S00base`, after mounting `/storage`
and before any service or Nano reads a setting, erases everything on the data partition but the
card's `thimsy/` folder (`install.json`) and `lost+found`: `/storage/.config` (settings, Wi-Fi,
pairings, SSH, Nano's state, the swap file, RetroArch's configuration, and the settings and saves of the
standalone emulators that keep them there: PPSSPP, Flycast, YabaSanshiro 2, ScummVM and Mupen64Plus, which
the confirm names) and `/storage/emulated/0`.
The games drive is kept, as Android keeps the microSD card (owner question OQ-RESET, answered with
its recommendation by OA-83). The first-boot tree and the default settings are made again; the flag
goes last, so a power cut erases again, and after one full pass even when a name stayed (logged). The
flag's text is the order's version (`erase-2`; on a full data partition, which has no room for a file's
text, the flag is a link with that target); S00base drops another version's, and any order while a
drive is mounted under `/storage`, and erases nothing then (CU-FIRST-IMAGE-4).
The row shows with the marker `/usr/share/thimsy/features/factory-reset` (`Cap::FactoryReset`).

**Internal storage that is not kept (VolatileStorage).** When the data partition is missing or does not
mount, `S00base` puts a tmpfs on `/storage`: Nano starts as on a new device, and every setting, and
every save an emulator keeps there, is gone at the restart. The module reads `/proc/mounts` at its
start, before the first Nano's; on such a boot it writes the `storage_volatile` notice once, for 10 s.
The home shows that notice though it finds it at its first look (as `launch_failed`:
`nanoprompt::shownAtStart`), so a slow start, or a Nano that ends before the look, does not lose it. A
session that starts again after Nano's first frame does not repeat it. Written, uncompiled.

**Internal storage that runs out of room (StorageRoom; CU-DATA-ROOM-6).** At the session's start, every
60 s and 5 s after a launch ended, `statvfs` on `/storage`. Less free than 5 %, at most 500 MB and at least
16 MiB: the `storage_low` notice. 1 MiB or less, or a setting that could not be saved
(`sys.thimsy.storage.write_failed`): `storage_full`. Free is `f_bavail`, what games and apps can take. Each is
given once, and again only after one and a half times the low limit was free in between; what was given is in
`/run/thimsy/session/storage-room-told`. While a game runs nothing is said; the look after its end says it.
Nothing on a boot whose `/storage` is a tmpfs. On a full disk `toast.json` cannot be made anew, so
`writeNanoNotice` then writes into the one that is there.

**A card that shows nothing because of its partition table (CardNotice).** The kernel can show the
partitions of an earlier use of a card (an old GPT behind another system's MBR image); the session mounts
none of them (REFACTORING-197). `volumes.json` names such a disk in `wrong_table`: at least one of its
partitions was refused because today's table does not have it there, or there is no valid table, and no
partition of it is listed in `volumes`. A disk with a listed drive, in any state, the boot disk, the eMMC,
partitions that are never drives (EFI, swap, LVM, a vendor's), an empty reader and a card that cannot be
read are not named. The module writes one `wrong_table` notice for 10 s once the list has been still for
2 s, once for each time the card is put in; the home also shows it when it finds it at its first look, and
one that no Nano has shown by the time the card is out is taken back.
Formatting the partition alone does not cure such a card, as the old GPT stays at its end: the card needs a
new partition table (GParted: Create Partition Table; Windows: `diskpart`, `clean`), after its files are
copied off. A drive that is damaged, unsupported or held has no notice; `volumes.json` has its `error`.
Written, uncompiled.

### Compressed memory and the swap file

DECISIONS.md CU-MEMORY has the reasons. The parts:

| Part | Does |
|---|---|
| `nano/NanoSwapPlan.h` | the arithmetic: sizes, marks, ages, times; no system calls, for both systems |
| `/usr/libexec/thimsy/swap` (thimsy-swap, `src/swap/`) | every change to the kernel's devices, one verb a run, one run at a time (`flock` on `/run/thimsy-swap/lock`) |
| `D15swap` | after the menu: the modules, `swap start`, then `sys.thimsy.swap.ready=1` |
| the Swap module | when: the looks at the free memory, the drive, the setting, sleep, eject |
| `rcK` | `off` after the last program has gone, 20 s at most |

What is on what:

```
/dev/zram0                    the swap area, as large as the memory; lz4
  -> thimsy-swap              dm-crypt, a key nobody keeps
    -> thimsy-swap-room       the file's part, then "error"
      -> /dev/loopN           direct I/O, blocks of 4 KiB, goes with its last user
        -> .thimsy-swap/pages on the games drive
```

thimsy-swap's verbs: `start`; `place DRIVE` (the folder and its cover, no file yet); `write BUDGET URGENT AGES`
(old pages to the card until there is enough free memory, 60 s at most; it makes the file and lets it grow);
`trim` and `trim short` (cut off what is not in use); `fold` (read everything back, start again without a file
and with a new key); `release` (as `fold`, then take the cover and the folder away, for an eject); `off` (for the
shutdown: with a file in use everything is read back and taken down; an area in memory alone stays, and only the
cover, the folder and a file that was left go; CU-SHUTDOWN-10);
`status`. Each prints one line, which is also in `/run/thimsy-swap/result`:

```
ok|error state=off|memory|card backing=0|1 size= file= used= stored= mem= wrote= [why=<text to the end>]
```

`backing=0` is compressed memory alone: the kernel lacks what the card needs, and `why` says what. Bytes:
`size` the area, `file` the file, `used` its blocks with a page, `stored` all that is swapped, `mem` what
compressed memory takes, `wrote` this run's.

*Growing* is: blocks for the file, the loop device's new size, a new table for `thimsy-swap-room`, one
suspend and resume of that device. *Shrinking* is the table first. `/run/thimsy-swap/state` has the highest
block that may be in use, noted before each write, so a run that was killed anywhere leaves something the
next one can mend. The kernel takes the lowest free block, so what was not reached need not be asked for.
On a kernel before 6.16, or one that keeps no ages, thimsy-swap uses what there is (`idle` marks); it finds
that out by trying.

*The cover.* An empty tmpfs (0555 to nobody) lies over the folder, mounted once in the main system. Every
launch's, Syncthing's and USB slot's view of a drive is a copy with the mounts on it, and follows the drive
(`io/LaunchViews.h`): the cover is on it whenever it comes, and leaves with it, so a drive can be ejected
under a program. Before thimsy-swap makes a file it reads every mount namespace's `mountinfo` and every
process's working folder, root and open files; one way to the folder without the cover, and there is no file.

*An eject.* The Swap module's part runs before the Usb module's (they run by name). `release` needs the
memory for what is on the card; with a program open and a file there the answer is an error, and the drive
stays.

*When a job goes wrong.* Its reason is in `sys.thimsy.swap.state` and it is tried again after 5 minutes. A job
that ended without a line is followed by `status`, and an area that is not in use any more (`state=off`: the
read-back worked and the new start did not) by `start`, at the next look. A job that a launch or a sleep
ended is no failure.

*An update.* While thimsy-update writes (`sys.thimsy.update.state` is `checking`, `writing` or `verifying`),
the drive's room is its: a file goes with `release` as soon as no game is open, and none is made or grows.

*Sleep.* The step `swap-rest` (rank 460) ends a run and waits 3 s for it. Nothing is read back.

*The marker.* The card is used where `/usr/share/thimsy/features/swap` exists or
`persist.thimsy.swap.card` is `1`; the image has no marker yet (TODO.md, "CU-MEMORY").

*In memory for good:* the session and `thimsy-padd` lock theirs as it is used (`mlockall`, `MCL_ONFAULT`).
After a wake the session unlocks and locks again, so what was read in for the sleep, a few MB, stays too.
A launch's `stage` group, with the overlays, has `memory.swap.max=0`.

*Test in a virtual machine:* `linux/tests/qemu/swap_guest.py` (its head says how).

### Shader preload (`ShaderPreload`, SHADER-PKG)

Written, uncompiled (OA-36; DECISIONS.md CU-SHADER-PKG). The plane hook, `libthimsy-plane`, runs the
global shaders (and later Nano's menu plane) inside each game (`docs/linux/overlay.md` 2A,
`docs/linux/global-shaders.md` 3). This module puts it into a game's environment, never into
`/etc/ld.so.preload`. It adds no verb, watch, timer or sleep step: it runs once per launch, in
`gameEnvironment`, with one store read and one file check.

| The launch | `LD_PRELOAD` |
|---|---|
| `hook: preload` (the default for every kind but `retroarch`), `abi` `aarch64` or none | `/usr/lib/thimsy/libthimsy-plane.so`, when it is installed |
| `hook: preload`, `abi: armhf` (a 32-bit port) | `/usr/lib32/thimsy/libthimsy-plane.so`, when it is installed (not yet: no 32-bit userland, TODO.md) |
| `hook: linked` (Thimsy's SDL, RetroArch) | none: the hook is in the program |
| `hook: none` (`GameInfo::hook` "off") | none |
| `display: wayland` (O7) | none |
| `sys.thimsy.safe_mode` is `1` | none (the linked copies stay, unused: `THIMSY_HOOK=none`) |

It is the one owner of the hook's entry: modules contribute in name order and it sorts after
`Launch`, so whatever Launch added, one copy is left (the right ABI's), or none. Other entries keep
their order, so Thimsy's SDL2 (`sdl: preload`) stays ahead of the hook. It also passes the launch's
rotation as `THIMSY_PANEL_ROTATION` when the launch names it (`GameInfo::extra["rotation"]`: 0, 90,
180 or 270; Launch's `gameInfoOf` passes it, 0 when `launch.json` names none). Thimsy's SDL,
`cog-start` and `joey64-run` turn the picture by it without the hook, so a game whose hook is left
out (safe mode, no copy for its ABI) gets it too; with `hook: none` only a definition whose rotation
mode is `sdl` does, and a Wayland launch never. For `hook: none` and in safe mode it sets `THIMSY_HOOK=none`: a
program that links the hook (Thimsy's SDL) then leaves it unused, as the hook's
`thimsy_plane_ready()` reports 0 (SDL-PATCH, DECISIONS.md CU-SDL-PATCH-13).
Each launch's choice is in the log (`ShaderPreload: <definition> (<abi>): LD_PRELOAD <path>` or
`no hook preload: <why>`), and at start which copies the image has.

## Network shares

System Settings > Network Shares (FEATURE-GAPS N-1; DECISIONS.md CU-SHARES, CU-WEBDAV). Nano's
editor (`nano/NanoMenuShares.cpp`, storage in `nano/NanoShareConfig.cpp`) writes a share's keys; the
`Shares` module (`src/modules/Shares.{h,cpp}`, decisions in `src/core/ShareMounts.h`, system calls in
`src/io/ShareIo.h`) mounts it: SMB and NFS with the kernel's clients, WebDAV and FTP with
`thimsy-sharefs` (`linux/src/thimsy-sharefs/README.md`). Written, uncompiled (OA-36). The module
follows the documented key layout and shares no code with Nano or thimsy-sharefs (I5).

**The keys** (the same names Android's gammaos-sharefs reads; n is 1 to 4):

| Key | Who writes it | Meaning |
|---|---|---|
| `persist.gammaos.share.<n>.name` | Nano | The share's name and its folder, `/mnt/shares/<name>`. Empty: the slot is free. |
| `persist.gammaos.share.<n>.type` | Nano | `smb` or `nfs` (the kernel's clients); `webdav` or `ftp` (thimsy-sharefs; an image without it, or without `/dev/fuse`, reports `failed` and does not retry). |
| `persist.gammaos.share.<n>.host`, `.port`, `.path` | Nano | The server (name or address; `nas:4455` and `[fd00::5]:4455` hold the port too, used when `.port` is `0`; not for NFS), the port (`0`: 445 for SMB, 80 or 443 for WebDAV, 21 for FTP; NFS asks the server's rpcbind and has no Port row), the SMB share name (folders below it allowed), the NFS export, or the WebDAV or FTP folder (empty: the server's own; FTP's is relative to the folder it signs the user in to). |
| `persist.gammaos.share.<n>.user`, `.domain` | Nano | The sign-in; an empty user signs in to SMB as `guest` with no password, to FTP anonymously, to WebDAV with none. The workgroup is SMB's. |
| `persist.gammaos.share.<n>.pass` | Nano | The password's bytes as lowercase hex (Linux's form, `nano/platform/linux/ShareSecrets.cpp`); a secret key (`isSecretKey`), in the mode-0600 persist file. |
| `persist.gammaos.share.<n>.ro` | Nano | `1`: mounted read-only. |
| `persist.gammaos.share.<n>.tls`, `.insecure` | Nano | WebDAV and FTP: `tls` `1` is HTTPS, or FTP over TLS (AUTH TLS on the port, TLS from the start on 990); `insecure` `1` with it accepts a certificate that is self-signed or for another name (Allow Self-Signed). |
| `persist.gammaos.share.<n>.enabled` | Nano | `1`: mount it. Nano refuses to switch on a share that is incomplete. |
| `sys.gammaos.share.<n>.error` | session | Why the last attempt failed: `unreachable`, `signin`, `notfound`, `denied`, `protocol` or `failed` (Nano shows "Server not reachable", "Sign-in refused" ...). Empty while it is mounted or connecting and when it is switched off; cleared when the session starts. |

**Mounting.** The module watches `persist.gammaos.share.*`. A switched-on slot is mounted 500 ms
after its keys last changed (Nano writes them one after another), in a child the session reaps, so
the loop never waits: the child resolves the server (getaddrinfo; of several addresses the first that
accepts a connection, IPv4 before IPv6), then calls `mount(2)`:

| Type | Calls, in order | Options |
|---|---|---|
| SMB | `cifs` `vers=3`, then `vers=2.1` when the server answers that it does not speak 3 | `ip=<address>`, `port=`, `uid=1000,forceuid,gid=1003,forcegid,file_mode=0664,dir_mode=0775,iocharset=utf8`, `domain=`, `username=`, `password=` last (a comma written twice) |
| NFS | `nfs` `vers=3` (as Android's libnfs), then `nfs4` `vers=4.1` unless the server refused the device | `proto=tcp` (`tcp6`), `nolock` (no `rpc.statd`), `soft,timeo=100,retrans=2`, `addr=` |
| WebDAV, FTP | `fuse.thimsy-sharefs`, once thimsy-sharefs reached the server (below) | `fd=<the opened /dev/fuse>,rootmode=40000,user_id=1000,group_id=1003,allow_other,default_permissions`; the source is the server's URL without the sign-in |

**WebDAV and FTP** (CU-WEBDAV). The attempt is the client itself, `/usr/libexec/thimsy/thimsy-sharefs`,
a child of the session that stays while the share is mounted. The session opens `/dev/fuse`, puts the
password in a pipe (never an argument), makes the spool folder `/storage/.cache/thimsy-sharefs/<n>`
(nano's, 0700, no link followed on the way, CU-WEBDAV-12), and starts the client as nano (uid and gid 1000, no other groups, no new privileges)
with those as descriptors 3 to 6; the client refuses to serve as root. The client reaches the share's folder and signs in. It then writes
`probed` on its status pipe (the session watches it, `Context::watchFd`), and the session mounts
`fuse.thimsy-sharefs` at `/mnt/shares/<name>` (making that folder only now, so a share still being
reached shows no empty folder, CU-WEBDAV-13) and writes `go`; or it exits with 20 + the error
(`unreachable`, `signin`, `notfound`, `denied`, `certificate`, `tls`, `protocol`, `failed`) and
nothing is mounted. A client that ends while its mount is the slot's leaves a dead mount: it is taken
down and the share tried again after the back-off below, which grows each time the client ends again.
A share taken down leaves its client to end by itself once the kernel lets go of the mount. With no
WebDAV or FTP share switched on, no client runs.

Every share is `nosuid,nodev`, read-only when its slot says so, at `/mnt/shares/<name>`. Before the
first one the module mounts a 64 KiB tmpfs over the root's empty `/mnt/shares` (the root is
read-only) and makes it shared; Nano's namespace is a slave of the session's, so the shares reach
Nano as drives do. An attempt that takes more than 90 s is killed and counts as `unreachable`. A
failure is tried again after 5 s, 10 s, 30 s, 60 s, then every 2 minutes; a change of the slot's
keys tries at once. An edit of a switched-on share is used at once, as on Android (CU-SHARES-7): a
share that is mounted is taken down and, once its keys have rested, mounted again with the new ones; an
attempt that still connects with the old ones is ended and the next one starts when it is gone.
Taken down means lazily: a program that has a file on it open keeps that file, on the old server, until
it closes it. The unmount's own call can still wait minutes for a server that has gone (its goodbye), so
a child makes it, and the session goes on once the mount is off its folder. Nano writes an edit between `enabled` 0 and 1 (`nanoshare::saveShareEdit`), which the
session can see as one unchanged value, so the Planner compares what the share was mounted with (TLS
and Allow Self-Signed count for WebDAV and FTP only). Nano refuses the edit while a copy of its own or
the game it started uses the share. It switches a share off for a rename or a new type (the user
switches it on again). A rename
is mounted again under the new folder. Switching it off takes it down. Two switched-on shares of one
name would be one folder: the one that is mounted there keeps it (else the lower slot), and the other
reports `failed` until the folder is free. Nano does not let two shares have one name. Each attempt's calls and the
kernel's answers, never the password, are in `/run/thimsy/log/shares.log`.

**The network and sleep.** While a share is switched on the module reads `/proc/net/route`,
`/proc/net/if_inet6` and each interface's `operstate` every 5 s. With no route through a working
interface every share is taken down (lazily, `MNT_DETACH`: the session does not wait on the server) and reports
`unreachable`; when a route is back they are mounted again. USB Debugging's own link (`10.73.0.0/30`)
is no such route: it leads to the computer on the cable only. Before Wi-Fi stops at a sleep (rank
`kWifi - 50`) every share is taken down; after Wi-Fi starts at the wake (`kWakeWifi + 50`) they are
mounted again. With no share switched on the module does nothing at all.

**Start and stop.** What a session before left mounted under `/mnt/shares` is taken down at start, and
each switched-on share is mounted again from its keys as they are then, so an edit made meanwhile
counts (Android's daemon reads the keys when init starts it again). An attempt that finds something
mounted at its folder takes it down first and never keeps it: it may be another server's. At stop every share is taken down and every
thimsy-sharefs client gets SIGTERM.

**Where it is offered.** Nano shows the row where the image has the marker
`/usr/share/thimsy/features/network-shares` (`Cap::NetworkShares`): the rk3566 family's root, whose
kernel has CIFS, the SMB 3 crypto and NFS 3 and 4.1 built in (`board/rk3566/linux.d/shares.fragment`).
WebDAV and FTP need `Cap::NetworkSharesFuse` too: the marker `network-shares-fuse`, which the
thimsy-sharefs package installs (`configs/fragments/features/fuse.fragment`, every tier); the kernel's
FUSE is built in on every family (`linux.d/fuse.fragment`, `kernel-critical.d/fuse.conf`). Fake
hardware (`--fake-hw`): the tool directory's `mount` (the password redacted; its exit status stands
for the errno) and `umount -l`, and `/mnt/shares` a folder under the root. A WebDAV or FTP share
needs a `thimsy-sharefs` in the tool directory (a script standing in for it, given `/dev/null` as its
`/dev/fuse` and started as the session's own user); its mount is the tool directory's `mount -t
fuse.thimsy-sharefs` with the options for descriptor 3.

### Programs on the games drive (`Programs`, CU-PROGRAMS)

`src/modules/Programs.{h,cpp}`; the design, the list's and the files' formats and the words are in
`linux/docs/programs.md` (4). Without `/usr/share/thimsy/programs.json` the module does nothing and every
program is in the system.

| Part | What |
|---|---|
| `core/Programs.h` | the list, what a command needs, the look's result; no system calls |
| `io/ProgramFiles.h` | what is on the drive, by name and size; removing a group; the folder tree |
| `io/ProgramMounts.h` | the mounts, the session's half and the child's; also in the tool |
| `io/DriveCovers.h` | the covers, and taking them off in other namespaces |
| `/usr/libexec/thimsy/program run <id> -- COMMAND...` | `src/program/main.cpp`: a command with a program in place, for `D61ports` |

- **It looks** once the menu shows, when the drives or `sys.thimsy.boot.deferred_done` change, after its own
  requests, after `thimsy-update settle` or `commit` (the Update module asks it `programs:look`), and after a
  launch that found something wrong. A timer runs only while `D60firstboot` is at work (every 5 s: a first start
  that copies can take longer than the session waits for the services) and once, 3 s after an eject. The look is
  written to `/run/thimsy/programs.json`, and only a change raises `sys.thimsy.programs.rev`.
- **A launch** is held against the last look. When that says something is wrong, or there is none yet, the
  module looks again first, so a file copied back over USB counts at once.
- **The mounts of a dead session** need no tidying: the devices go with the last program that has them. Only
  devices nobody has mounted, from a session that died between two calls, are removed at the menu.
- **Doze.** While `D60firstboot` or `thimsy-update programs` copies, a sleep is a doze ("programs are being
  copied to the card").
- **An eject.** While a launch has a program of the drive mounted the answer is "A program on this card is
  running. Close it and try again."; else the shaders' mount goes first, and the module waits, 2 s at most, for the
  loop devices of ended launches.
- **The covers and an unmount.** A cover is a mount of its own on the drive's copy in a launch's namespace. The
  kernel does not take such a copy along when the session unmounts the drive, and reports success all the
  same: the drive would be in use after "Safely remove". So before each unmount of a drive the session
  takes the covers off in the running launches', the parked ones' and Syncthing's namespaces
  (`Module::coverDrive(drive, false)`, a forked helper that enters each), and puts them back when the drive stays.
  A drive that is mounted while they run reaches them without covers, so it gets them right after its mount.

Tests: `tests/programs_test.cpp` (each call that fails leaves nothing), `tests/programs_module_test.cpp`,
`launch_test.cpp`, and `linux/tests/qemu/programs_guest.py`, which runs the same code on a real kernel in a
user-mode Linux machine: loop, dm-verity, EROFS, the overlay, a session that dies, an eject, damaged files.

### Update (CU-UPDATER, CU-ONE-COPY)

`src/modules/Update.{h,cpp}`, the session's side of System Update (`linux/docs/update.md`).

- **The `update` verb** runs `/usr/libexec/thimsy/thimsy-update apply <file>` (its output in
  `/run/thimsy/log/update.log`), one at a time. Before it starts, the module writes
  `sys.thimsy.update.state=checking`; `thimsy-update` writes the rest. A child that exits without
  `ready` or a `failed:` state of its own leaves `failed:crashed`. With
  `sys.thimsy.update.nobackup=1` (Nano's question "Install without a way back?" was answered with yes)
  it runs `apply --without-backup`, and clears the key.
- **A doze while it works:** its doze reason is "a system update is being written", so a sleep
  turns the screen off and keeps writing. The settle or commit below holds a sleep the same way
  ("a system update is being settled"). After `ready` it holds the doze for at most a minute more ("a
  system update waits for the restart"): a doze that ended with the writing would suspend the device
  before Nano has asked for the restart.
- **Once the menu shows** (`sys.thimsy.nano.menu_shown`), once per session (also when the session
  starts again after it), and never without it: on a boot that is no trial `thimsy-update settle`
  ends an update that is over and writes `sys.thimsy.update.result`. When it exits with 3, the update's
  files are still on a games drive that is not mounted yet, and it runs again at each change of the drives
  (`sys.thimsy.volumes.serial`) until they are gone. On a trial
  boot (`thimsy.slot=next` on the kernel command line, which boot.cmd adds) the module looks once a
  second for the marks of rcD (`deferred-done`) and of the late drivers (`late-modules-done`, when there
  is a `late-modules`), lets 10 s more pass, and only then `thimsy-update commit` makes the new
  system the card's. While either runs, `update` is refused with `failed:busy`.
- **A Nano that crashes on a trial** (`sys.thimsy.nano.crashes`: the session counts each end of Nano by a
  fatal signal while no game runs) starts the wait again, and a power-off then keeps nothing by itself.
  The third crash restarts the device, which uses up a try; after three such starts the old system comes
  back. Crashes before the menu count too.
- **A power-off or reboot** that begins after those marks commits at once and waits for it (at most
  10 s; `Module::beforeShutdown` and `holdsShutdown`, which `Session::power` asks). Before the marks
  the trial stays one, and so does it at the 12 s hold's forced power-off.
- **Refusals write a reason.** A path that is not an update file under `/storage`, or a missing
  file, writes `failed:nofile`, so Nano's Preparing screen says so at once instead of waiting out
  its 20 s `queued` timeout. Only a request while an apply runs leaves the state alone.

Tests: `tests/update_test.cpp` (the module through a `ModuleHost` with a fake `Services`) and the
E2E's `SystemUpdate` case (a fake `thimsy-update`).

### The start's end (`BootEnd`, BOOT-1500)

When `sys.thimsy.nano.menu_shown` becomes `1` the module logs how often Nano had to wait for the card
(its major page faults; `linux/tools/boot_times.py` prints the number), and sets
`/sys/kernel/rcu_expedited`, which `S00base` set to 1, back to 0. When no menu comes that happens 30 s after
the session's start, and at once in a session started again after the menu. It has no other task: a
Nano that starts again later, or a game, sees nothing of it.

### LEDs (RGB-LED)

The `Leds` module (`src/modules/Leds.h`, `src/core/LedEffects.h`; DECISIONS.md CU-RGB-LED) drives
the RGB stick LEDs, the work Android's GammaRGB daemon does in Nano mode. It starts only on a device
whose `device.json` has an RGB `leds` block it can drive (`linux/schema/device.d/leds.schema.json`:
`multicolor`, `rgb-nodes` or `serial`; a `pending` block or the importer's list of plain LEDs leaves
it out).

- **Keys it reads:** Nano's RGB rows (`persist.gammaos.rgb.*`, `persist.gammaos.primary.rgb_hex` and
  `_custom`, `persist.gammargb.control`, `persist.gammaos.startselectled`), Nano's screen level
  (`persist.gammaos.nano.brightness`), `sys.thimsy.power.state`, `sys.thimsy.leds.follow` and
  `sys.thimsy.padd.startselect` (the table above). Each change is applied at once.
- **Keys it writes:** `persist.gammaos.rgb.effect1.supported` to `effect5.supported` at start, when
  the stored value differs (Nano's Effect chooser offers an effect only while its flag is `1`).
- **What the LEDs show:** Off, Follow Screen (the sampler's colour), Solid Colour or effects 1-5
  (Breathe, Rainbow, Rainbow Wave, Chase, Blink); dark while the screen is off.
- **Timers:** one, every 40 ms (or 1000 / Fade FPS when that is longer, for a fade), only while an
  effect runs, a colour fades or the Start+Select flash plays. Otherwise the module wakes only on a
  key change. In Follow Screen with Fade on, each sample fades over one sample period, so the timer
  runs for as long as the samples keep changing (CU-RGB-LED-6). A new sample also shows how far the
  running fade has come, so samples faster than the timer (Sampling FPS over 25) still reach the LEDs.
- **Sleep steps:** `leds-off` before the suspend (at the backlight's rank) and `leds-on` after the
  wake (every LED written again, the controller's power node on). A wake kept dark (PlugWake, above)
  leaves the LEDs dark too.
- **Verb:** `leds:flash` plays the flash now; `leds:refresh` reads the settings again and writes every
  LED. Both answer `ok`.
- **Hardware:** a `multicolor` LED gets its colour in `multi_intensity` (in its `multi_index` order)
  and `brightness` at `max_brightness` while lit, `0` when dark; an `rgb-nodes` LED one `brightness`
  per colour; a `serial` controller one frame per change on its UART (opened non-blocking, raw, at
  the block's rate; a regular file stands in for it under `--fake-hw`). The block's `power` node is on
  while any LED is lit.

## Syncthing

Settings > Network Shares > Syncthing (FEATURE-GAPS N-7; DECISIONS.md CU-SYNCTHING). Nano's client
(`nano/NanoMenuSyncthing.cpp`, the REST client `nano/NanoSyncthing.cpp`, the platform's places in
`nano/platform/linux/SyncthingPaths.cpp`) talks to the daemon over `127.0.0.1:8384` with the API key
from its `config.xml`; the `Syncthing` module (`src/modules/Syncthing.{h,cpp}`) starts and stops the
daemon, as Android's init does with `syncthing.rc`. Written, uncompiled (OA-36). The module follows
the documented paths and keys and shares no code with Nano (I5).

**The keys:**

| Key | Who writes it | Meaning |
|---|---|---|
| `persist.gammaos.syncthing.enabled` | Nano | The switch: `1` (or `y`, `yes`, `true`, `on`) runs the daemon; anything else stops it. |
| `sys.gammaos.syncthing.restart` | Nano, then the module | `1`: restart the daemon (Nano's Web Interface switch writes it after moving the GUI's address). The module writes `0` back once it has acted. |
| `sys.thimsy.syncthing.state` | the module | `off`, `starting` (waiting to start again), `running`, `stopping`, `failed` (no pack). |
| `sys.thimsy.syncthing.error` | the module | Why the daemon is not running, an English sentence Nano's Status row shows; `""` while it runs or is off. |

- **The pack** (OQ-SYNCTHING, OA-83): `/storage/thimsy/packs/syncthing.erofs` on the card's data
  partition, which card assembly puts there when the tier built the syncthing package (the installer's
  profile may leave it out). Without it the module publishes `failed` and starts nothing until the
  switch moves again. The root has only the marker `/usr/share/thimsy/features/syncthing`
  (`Cap::Syncthing`, which shows Nano's row).
- **The daemon:** `/run/thimsy/syncthing/pack/usr/bin/syncthing serve
  --home=/storage/.config/thimsy/syncthing --no-browser --no-upgrade --no-port-probing
  --no-restart` (Android's `syncthing.rc` line), with `HOME` and `STNODEFAULTFOLDER=1`, its own
  process group, one process (`--no-restart`: no Syncthing monitor; a restart from its GUI exits 3
  and the module starts it again after 1 s, as init does on Android), nice
  10, best-effort I/O at the lowest level, `oom_score_adj` 300. Output to
  `/run/thimsy/log/syncthing.log`, cut back to nothing when it passes 1 MiB (looked at before
  each start and every 10 minutes while it runs). The home is made mode 0700 and nano's before each start, on the
  folder's own descriptor: `/storage/.config/thimsy` lets nano replace a name it owns, so a link
  where the home was is refused and the daemon is not started (the problem is published). Nothing
  below the home is changed by the session; a home that root's daemon of an earlier image filled is
  given to nano by `S00base` at boot. A fresh config serves the GUI on loopback only.
- **Its sandbox** (device only; CU-SYNCTHING-7): before it starts, the child makes its own mount
  namespace (a slave of the session's, so drives that come later appear), loop-mounts the pack
  read-only at `/run/thimsy/syncthing/pack` (autoclear: the loop device goes with the namespace),
  covers `/storage/.config` with an empty read-only tmpfs that shows only the home and the time zone
  file, covers `/run/thimsy` the same way showing only the pack (and `resolv.conf` if it lived
  there), and makes `/storage/thimsy` read-only. It also covers `/dev` with an empty read-only tmpfs
  that shows only `null`, `zero`, `full`, `random` and `urandom` (no disks, no loop control), binds
  `/sys` over itself read-only and not recursively (configfs, the cgroup tree and debugfs below it are
  hidden), and makes `/proc/sys`, `/proc/sysrq-trigger`, `/proc/irq` and `/proc/bus` read-only, as a
  container runtime does. A failure there exits 126 before the program runs; the reason is in the log.
- **Its user and its files** (ROOT-ORDERS-9): `syncthing` (1004:1004), with group `library`,
  `no_new_privs` and no capability. The daemon's page has no password on the device, so it may do no
  more than a game may. It gets views as a launch does (`core/LaunchViews.h` `planSyncthingViews`),
  in which `nano`'s files are its own: `/storage/emulated/0`, `/storage/ports`, `/storage/.local`
  without the browser's folder, each drive, and its home; `/storage/.cache` is hidden and `/tmp` is its
  own. On the disk everything stays `nano`'s, which is how Nano reads `config.xml`. All of it is
  `noexec`, and `/bin`, `/sbin`, `/usr/bin`, `/usr/sbin` and `/usr/libexec` are empty in its namespace,
  so a Syncthing setting that names a command (an external versioner) runs nothing.
- **A drive put in while it runs** appears in its namespace by itself, but with the plain mount. When
  `sys.thimsy.volumes.serial` moves and a drive is there that the daemon has no view of, the module
  restarts it 3 s after the last change.
- **Held** while the ports' folder moves into its image or the image grows (`sys.thimsy.ports.hold`, "The ports'
  image file"): the daemon is stopped, none starts, and it runs again afterwards. The state is `starting` meanwhile.
- **Supervision:** a daemon that ends while switched on is started again after 2 s, 5 s, 10 s, 30 s,
  then every 60 s (back to 2 s after a run of a minute or more); after 1 s when it ended with 0 or 3
  (its own shutdown or restart). Switching off or a restart sends SIGTERM to its group, and SIGKILL
  10 s later. The pid is in `/run/thimsy/syncthing/syncthing.pid`; a session started again stops a
  daemon an earlier one left (SIGTERM, SIGKILL after 10 s) before it starts its own. When the session
  stops, the daemon is sent SIGTERM and its pid file kept.
- **Timers:** none while it is off; while it runs, the log check every 10 minutes; while stopping, the
  SIGKILL deadline; after a new drive, the restart's 3 s; while waiting to start again, the back-off.
- **Fake hardware:** the tool directory's `syncthing` with the same arguments, under the root
  (`--home=<root>/storage/.config/thimsy/syncthing`), with no namespace and no change of user; the
  pack file under the root still decides whether it starts. The E2E's `Syncthing`,
  `SyncthingWithoutPack` and `SyncthingHomeIsALink` run it.

## Shader compiles

Custom `.slangp` and `.glslp` presets (SHADER-CUSTOM, W40-D6b; slang design 4.10; DECISIONS.md
CU-W40-D6-2). Nano's shared launch policy (`nano/shade/ShadeCompile.h`, CU-W40-D6-1) decides when to
compile and what the result means, on every build; the `ShaderCompile` module
(`src/modules/ShaderCompile.{h,cpp}`) is only the Linux spawn behind it. The job file and the result
are in the `linuxsession` part of that same header, which both sides include (the session under MIT:
the header is Apache-2.0 OR MIT, I5), so the paths and formats are written once. Built and tested in
the cloud (`tests/shader_compile_test.cpp`), not on a device.

**The request.** Nano writes `/run/thimsy/shaderc/job` and sends `shaderc`:

```
id 7
preset /data/media/0/RetroArch/shaders/crt/crt-geom.slangp
root /data/media/0/RetroArch/shaders
builtin-dir /usr/share/thimsy/shaders/builtin
panel 640x480
```

Only what Nano chooses is in it: an unknown or repeated line, a relative path, more than 16 roots or
a bad panel refuses the job (`error:<why>`). The session adds the rest itself (`linuxJob`): the cache
`/storage/.cache/thimsy/shaders`, `GammaShader/.shader_param_meta`, the status file
`/run/thimsy/shaderc/status`, and every limit, so a job cannot point shaderc at another cache or lift
a limit. The answer is `ok` once it has started (or is queued).

**The result.** `sys.thimsy.shaderc.result` = `<id> <how> <code>`, `how` one of `exited`,
`signalled`, `timed_out`, `out_of_memory`, `not_started`. Nano waits for its own id; the module
clears the key at start, so an old result is never read as new. shaderc's stderr is in
`/run/thimsy/shaderc/stderr`, which Nano reads for `.shader_error`; the session reads neither it nor
the status file.

| End | `how` |
|---|---|
| shaderc exited (0, 1, 2 or 64) | `exited` with the code |
| Killed at 60 s | `timed_out` |
| The cgroup's `memory.events` `oom_kill` went up, or the RSS watch killed it | `out_of_memory` |
| Another signal | `signalled` with the signal |
| 126 or 127 (the sandbox or the exec failed), or the spawn failed | `not_started` |

**One at a time.** A job while one runs replaces it: the running one is killed (its result is still
published under its own id, which Nano no longer waits for) and the new one starts when it has gone.
A third before that drops the second, published as `not_started`. Nano's launcher sends one at a
time; this covers a Nano restarted mid-compile.

**A kill that does not take.** A shaderc that reads from a failing drive, or through a link to a share
that does not answer, waits in the kernel, and SIGKILL ends it only when that wait does. 5 s after the
kill its job gets its result all the same (`timed_out`, `out_of_memory`, or `signalled 9` for a
replaced one), and the next job may start, in the cgroup `shaderc-2` while the first is still held, so
its memory limit stays. With two such processes left a job is `not_started` at once, until one has
gone. A compile that a crashed session left is killed at the next start, through its cgroup.

**The limits** (4.10):

- Its own cgroup, `/sys/fs/cgroup/thimsy/shaderc`, beside the launches (`io/Cgroup.h`'s
  `makeHelper`), with `memory.max` 256 MiB (128 MiB on a device with 1.5 GiB of RAM or less) and
  `memory.swap.max` 0. The session writes `+memory` to the root's and `thimsy/`'s
  `cgroup.subtree_control` for it. Removed when the compile has gone.
- Without the memory controller (or without the cgroup), its RSS (`/proc/<pid>/status` `VmRSS`) is
  looked at every second and it is killed past the same limit. shaderc's own `--max-mem`
  (`RLIMIT_DATA`) is there in both cases.
- Killed after 60 s (`cgroup.kill`, its processes and its process group).
- nice 10, idle I/O, `oom_score_adj` 500, and whenever a game runs `SCHED_IDLE` for every thread and nice 19
  for its session (at the start, then every second); without a game the session is at 10 again.
- As Nano's user (`io/Privileges.h`): uid 0 with every capability
  dropped, `SECBIT_NOROOT` and `no_new_privs` until OA-27's switch, then nano (1000:1000), with
  `/run/thimsy/shaderc` given to nano. The child joins the cgroup as root, then drops, then opens the
  stderr file (with `O_NOFOLLOW`, as Nano's user), so a link left in the folder gains nothing.

Nothing per frame: the module's 1 s timer runs only while a compile runs. Fake hardware runs the tool
directory's `thimsy-shaderc` as the session's user, without joining the cgroup or dropping privileges.

## The docked doze's wake (`Doze`, W40-D7d)

| Verb | Does | Answer |
|---|---|---|
| `wake` | Ends a doze with the screen on, as Power does (The docked doze, above). padd sends it for a controller's button while `sys.thimsy.dock.idle` is `1` (under a game, and at the home unless Nano's own sleep loop reads the buttons); Nano's `sys.gammaos.nano.dowake=1` sends it at the home. Awake, nothing. | `ok`; `error:wake takes no argument` |

## Background work gives way (CU-KERNEL-CLEAN-3)

The kernel shares a core between sessions (`setsid`) first and looks at `nice` only inside one, so a niced
program in a session of its own kept a whole session's share. `io/Proc.cpp` therefore gives the new session
the program's nice value too (`/proc/self/autogroup`, `libthimsy`'s `thimsy/session_weight.h`), before the
child drops root's rights. At nice 10 a session weighs 110 against a game's 1024, at 19 it is 15; with a core
to spare it runs as fast as before.

| Program | Its session |
|---|---|
| Syncthing, the scraper, a button action's command (`pad-shell`) | 10 |
| the mount of a drive's ports image after it came | 10, and 0 once a launch waits for it (written every 200 ms until the mount ends; the job's own nice and disk priorities too) |
| the ports' image and PortMaster's files made ahead | 19, and 0 in the same way |
| `thimsy-shaderc` | 10, and 19 while a game runs |

A program that calls `setsid` itself starts a session at 0 again; none of these does, but a button action's
command may. A new background job needs only `SpawnSpec::nice` (and `newSession`, the default). One that
something comes to wait for is raised with `setSessionNice(pid, 0)`.

## Wired network (`Wired`, CU-FIRST-BOOT-9 to 12)

`src/modules/Wired.{h,cpp}`: a USB Ethernet adapter or a dock (`eth0` to `eth9`; QEMU's card) gets an
address by itself while its cable is in, as on Android. No verb, no setting.

- **When.** From Nano's first frame on (`sys.thimsy.nano.first_frame=1`), or from
  `sys.thimsy.boot.deferred_done=1` when none came. A session started again in the same
  boot starts at once, and first takes down what the earlier one left up.
- **How it sees a cable.** A route netlink socket (`RTMGRP_LINK`): the kernel sends no uevent for a
  cable. A message, or a `net` uevent, gives one look at `/sys/class/net/eth*` 300 ms later: `ifindex`
  (another adapter), `carrier`, `carrier_changes` (out and in again since the last look). An interface
  with a `DEVTYPE` in its `uevent` file is left alone. Nothing polls.
- **What it runs,** as root, one at a time: `/usr/share/thimsy/net/wired-action ethN link` for a new
  adapter, `up` when the cable is in (`udhcpc`, its pid in `/run/udhcpc.ethN.pid`), `down` when the
  cable or the adapter is out. They log to `/run/thimsy/log/boot.log` (stray output goes to
  `session-tools.log`). One still running after 30 s is ended. One that failed is tried again after
  5 s, three times, then at the next change: for a `link`, whose adapter shows no cable, a `net` uevent
  or a wake.
- **Sleep.** A `PostWake` step at Wi-Fi's rank asks for every address anew. Airplane mode does nothing.
- **Which network is in use** is `net.sh`'s and the route metrics' (100+N before Wi-Fi's 600;
  the subnet of a cable without a default route 700+N, behind it).

Tests: `tests/wired_test.cpp`, and the scripts' in `linux/tests/test_net_scripts.py`.

## USB file transfer (`Usb`, W40-D8c)

`mtp_plan.md` stage M4 (FEATURE-GAPS N-2; DECISIONS.md CU-W40-D8-3). The `Usb` module
(`src/modules/Usb.{h,cpp}`) owns the device side of the USB port: the configfs gadget, uMTP
Responder (`umtprd`) and the UDC's bind. Its rules are pure code in `src/core/UsbGadget.{h,cpp}`
(the cable, the 16 drive slots, the config, the connection's phases), its system calls in
`src/io/UsbIo.{h,cpp}`, so the tests drive the module through a fake.

| Verb | Does | Answer |
|---|---|---|
| `usb:transfer:on` | Nano's USB row (W40-D8b, `nanoplat::UsbTransfer`). Keeps a connection that is up; tries a failed one again now. There is no off: transfer is always on, as nano-144 (CU-W40-D8-2). | `ok`; `error:unsupported` without a gadget; `error:unknown request usb:...` for anything else |

- **At start, and again while unsupported.** No `usb.gadget` block: `sys.thimsy.usb.supported=0`
  for good (device.json does not change under a running session). No `/sys/class/udc/<udc>` yet --
  the port in host role at boot, a controller probing late -- or a gadget that could not be made
  yet: `supported=0` for now, and the decision is made again on a udc/extcon uevent, on Nano's
  first frame, when the deferred services have run (also without a frame, CU-FIRST-BOOT-17), on the wake, on a `usb:transfer:on` request, and every 5 s for a minute after the
  start and after each of those (then only on the next of them, so a board with no such port is not
  polled for good), so File Transfer appears when the hardware does, without a session restart. Otherwise it clears what a session before it left (the UDC unbound, a `umtprd` named
  in `/run/thimsy/usb/umtprd.pid` sent SIGTERM, the slot binds detached), mounts configfs if needed and makes `/sys/kernel/config/usb_gadget/thimsy`: vendor
  `0x1d6b`, product `0x0100`, manufacturer `Thimsy`, product string the `device.json` model,
  a serial number hashed from the unit's serial (`/run/thimsy/unit-serial`, else the device tree's),
  `max_speed` from the block, one config with `ffs.mtp`. FunctionFS `mtp` is mounted at
  `/run/thimsy/usb/ffs`, and `/run/thimsy/mtp` is a small read-only shared tmpfs with the 16 slot
  folders. A failure there is a kmsg line and `supported=0`. Both names are in `/run/thimsy`,
  where Nano's user can make a name first: `unit-serial` is read only when it is a regular file of
  the session's own user (a link, a FIFO or a file nano made is skipped with a log line, and the
  device tree's serial is used), and the tmpfs is mounted only on a folder that is the session's
  alone, never on a link (`trustedDir`, as `/run/thimsy/usb`).
- **After a restart** (W40-D8d; CU-W40-D8-4). When the gadget's `UDC` file names the UDC and the pid
  file names a live process whose command line has `umtprd`, the module takes that connection over
  instead of clearing it: nothing is made again, the slots come from `/run/thimsy/usb/slots` (the
  table the last session kept, rewritten whenever it changes; one line a slot: slot, bound,
  `none`/`same`/`stale`, read-only, id, path), and a pidfd tells it when that `umtprd` ends. A
  kept drive that is no longer mounted is told to `umtprd` as gone; a slot the last session had
  not yet told is told again. Bad lines in the file are left out. Anything less than a live
  connection is cleared as above.
- **When.** Nothing runs before Nano's first frame (`sys.thimsy.nano.first_frame=1`, latched). Then
  a computer on the cable (extcon `SDP`, `CDP` or `USB`; `DCP` is a charger) starts a connection.
  A device whose block says `cable: udc` reads the UDC's state alone, once a second. A UDC reads
  `not attached` while no gadget is bound to it, so such a device binds first: after Nano's first
  frame the responder runs and the gadget stays bound while awake, the state reads `unplugged`
  until the UDC shows a host, and when a host that was seen goes that connection ends and a fresh
  one is bound a second later. No device file uses `udc` yet, so this is checked in unit tests only;
  the first extcon that shows a cable is the one read when a unit has two with a USB line.
- **A connection.** The mounted drives of `volumes.json` are bound into their slots (`game` 0, `sd`
  1-4, `usb` 5-15; a slot keeps its drive while it stays mounted), the config is written to
  `/run/thimsy/usb/umtprd.conf` (16 `storage` lines, the empty ones `notmounted`; product the system
  name; no `sync_when_close`), `/proc/sys/fs/mqueue/msg_max` is raised to the 20 messages of `umtprd`'s
  queue (a process that is not root gets no more than it, 10 by default), `umtprd -conf` starts in its own session inside Nano's jail, and
  100 ms later the UDC is bound, retried every 100 ms while it is busy, for 2 s. `connecting` until
  the UDC reads `configured` (polled once a second while a connection exists), then `connected`.
- **Read-only drives.** The computer gets no more than Nano has. A drive is read-only for the
  computer when `volumes.json` says `read_only` (the device) or its `ownership` is `needs_decision`,
  `declined` or `fs_error` (an ext2/3/4 drive mounted read-only for `nano`, OA-29): its slot's bind
  is remounted read-only, and its `storage` line says `ro,removable` instead of `rw,removable`. The
  bind takes its flags from this, not from the mount it binds, so the flag has to be asked for. So do
  `nosuid`, `nodev`, `noexec` and `nosymfollow` (`slotMountFlags`), so a link on a card leads the
  computer nowhere off it.
  `take-ownership` during a connection is a new filling: the slot is bound again writable. `umtprd`
  reads its config once, so the access the computer is told for a slot (filled later, or changed)
  is the one of its line until the next connection; the bind is what refuses a write meanwhile.
- **Drives that change.** While a connection exists, a drive that goes is told to `umtprd` first
  (`unmount:<name>` on the `/umtprd` queue, once the host has configured the device) and its bind
  detached after; a drive that comes is bound, then told (`mount:<name>`). A full queue is tried
  again at the next look. A card pulled and put in again unseen (the session was busy, or was started
  again meanwhile) reads the same in `volumes.json`: at each change of that file a slot whose bind is
  on another device than the drive's mount is emptied and filled again, so the computer never writes
  to the card that was pulled.
- **Eject** (W40-D8d; `mtp_plan.md` 4.4). Before the session unmounts a drive that sits in a slot,
  the `Usb` module lets it go (the `Module::releaseDrive` hook): `unmount:<name>` on the queue, then
  the slot's bind detached with a plain unmount, tried again every 100 ms for 2 s while it is busy.
  When it stays busy (the computer has a file of it open) the computer gets the drive back
  (`mount:<name>` again) and the eject answers `error:busy: a computer is copying a file on it`;
  another failure answers `error:its file transfer slot could not be detached`. With no computer,
  or a drive in no slot, the eject runs as before.
- **The end.** Unplug, the sleep step and the session's stop: the UDC unbound, `umtprd` sent SIGTERM,
  the slot binds detached and `sys.thimsy.usb.serial` bumped. A `umtprd` that ends on its own while
  the computer is there is `failed:responder`, and a fresh connection starts after 1, 2, 5, 10 and
  then 30 s; one that stayed up for a minute resets that count.
- **What was copied is written out.** The computer says a copy is done when `umtprd` has the files,
  while the last of them are still in memory. So once the UDC no longer reads `configured` after a
  computer had the drives (cable out, the gadget unbound, `umtprd` ended, USB Debugging toggled, the
  computer off or, where the controller says `suspended`, asleep), each writable drive in a slot is
  written out by a child of its own (`UsbIo::writeOut`). The session does not wait for it. There is
  one child a drive at a time; a computer that goes again meanwhile gets the drive written once more
  after it. The child opens the drive's block device (`BLKFLSBUF`, then `fsync`) and no file or folder
  of the drive, so an eject never finds the drive busy because of it: the eject's `umount` waits only
  for what it would write itself, and is done when all is written. A pulled drive ends its child with
  an error in the log. The sleep step and the session's stop start none: the sleep's sync and `rcK`
  write everything. While a computer stays connected nothing is forced: no sign says for certain that
  a copy is over, and the kernel writes what is older than about 30 s by itself.
- **Sleep.** A step before the suspend (rank 450) ends the connection; one after the wake (rank
  460) reads the cable again, and a computer still there gets a fresh connection.
- **Fake hardware.** The gadget's files are written under the root, nothing is mounted, the UDC
  bind is a write of the `UDC` file, and slot binds, releases, write-outs and queue messages are lines
  in `/run/fake-hw/usb.log`. The responder is the tool directory's `umtprd`. While
  `/run/fake-hw/usb-busy` exists, a slot's release is busy.

- **USB Debugging (parity-14).** While `persist.thimsy.usb.debug=1` the gadget also links
  `ncm.usb0` beside `ffs.mtp` (composite product `0x0104`, configuration "MTP + Debug", and the
  device class Misc/IAD, `0xEF`/`0x02`/`0x01`, which Windows' composite driver needs to bind NCM
  beside MTP; `0` for all three with MTP alone); toggling it ends a connection that is up and
  starts a new one on the new gadget. While configured, the NCM function's network device (the
  name the kernel gave it, read from `functions/ncm.usb0/ifname`; `usb0` when unreadable, since a
  USB Ethernet adapter in the host socket may hold `usb0`) is `10.73.0.1/30` and BusyBox `udhcpd`
  serves the one computer `10.73.0.2` (`/run/thimsy/usb/udhcpd.conf`, its leases beside it); both
  go at unplug. Each `ip` call is waited on for at most a second. `sys.thimsy.usb.debug` publishes
  `off`, `waiting` or `up`. SSH itself is the Debug module's (below).
- **Type-C role (parity-14, the contract for a later device; not built).** `device.json`
  `usb.gadget.role` `otg` with `usb.role_switch` naming `/sys/class/usb_role/<name>/role`: the
  session publishes `sys.thimsy.usb.role_switch=1` when that file is writable and writes `host` or
  `device` on `persist.gammaos.usbcontrollerswitch`; a port under `/sys/class/typec` with a
  writable `data_role` publishes `sys.thimsy.usb.typec=1`. The ARC's device port has a fixed role
  and no Type-C controller, so nothing writes those keys and the rows stay hidden there (the
  recorded exception, PARITY PA-256).

Nano's transfer watch (W40-D8e, CU-W40-D8-5) reads the byte count of `umtprd`'s `io_thread`
from `/proc/<responder>/task`, so Nano's idle sleep waits while files move (OA-81). The kernel shows
a thread's `io` file only to the process's own user, so `umtprd` runs as Nano's user: in Nano's jail,
as nano (1000:1000) with no other group and `no_new_privs`, since OA-27's switch
(`core/UsbGadget.h` `kRunAsNano`; `mtp_plan.md` 4.2). FunctionFS is mounted with
`uid=1000,gid=1000` so it can open `ep0` and the endpoints, and a file a computer writes to an
ext4 drive is nano's. On the first ARC-D `umtprd` 1.8.1 did not start as nano, because of its queue's
length (above; `mq_open` error 22); the endpoints are still unchecked. When it ends with an error, its
log's last line is in the session's log. Guesses until M0 (the ARC on the bench): the extcon line names, `/usr/sbin/umtprd`,
the 2 s bind window, the 2 s release window (it holds the session's loop that long at most), and that the slot binds reach the responder through the jail's slave
namespace.

### Debugging (`Debug`, parity-14)

USB Debugging and Wireless Debugging are SSH on Linux (DECISIONS.md CU-PARITY-14; PARITY PA-254,
PA-255). Nano's rows keep Android's global `adb_enabled` and `adb_wifi_enabled` in
`persist.thimsy.usb.debug` and `persist.thimsy.ssh.enabled` (`settings.d/usb.inc`).

- **D50ssh.** The module runs `D50ssh start` while either switch is on and `D50ssh stop` when both
  are off, through `Context::spawn`, one action at a time: a change while one runs is done when it
  ends, with the latest wish. Its first look always acts (a session that starts again after a
  switch went off stops SSH). A start that fails is not tried again until a switch changes. SSH
  is left running when the session stops: it is a system service, which D50ssh also starts at boot
  from the same switches.
- **The credential rule.** Neither switch may turn on while root's password is still the public
  default and there is no authorized key: `sys.thimsy.ssh.credential` is `1` when
  `/storage/.config/thimsy/ssh/root.hash` holds a valid hash that is not the default, or the data
  partition's copy of root's `authorized_keys` (S00base binds it over `/root`) has a key line,
  read without following a link; `0` otherwise. It is published at the start, after each
  password, and at each look. Nano reads it without waiting and asks for a password first. A
  switch turned on any other way without a credential is turned off again, and SSH is not started.
  D50ssh holds the same rule itself, since the boot starts it before the session looks, and with
  only a key it locks the password (init.md, SSH; CU-FIRST-IMAGE-8).
  Dev images keep D50ssh's default: an unset `persist.thimsy.ssh.enabled` is on there, trusted on
  any network, asks nothing, and the credential rule is not enforced.
- **The password.** `sys.thimsy.ssh.password` is `1` while `root.hash` holds a password of the
  user's own, whatever keys there are, and `0` otherwise; it is published with the credential. It is
  the value of Nano's Developer Options > Debugging Password (Set, Not Set), which sets another at
  any time with the verb below, without asking for the old one (DECISIONS.md CU-DEBUG-PASSWORD). It is
  published before the verb's answer, whichever that is: Nano reads it again after a failure too.
  With SSH running the new password counts from the next login; SSH is not restarted and open
  sessions stay.
- **Wireless Debugging's per-network question.** While Wireless Debugging is on, the module reads
  the joined network from `wpa_supplicant`'s control socket (`STATUS`, every 5 s, on a
  non-blocking datagram socket bound to an abstract name; nothing is polled while it is off). A
  network whose BSSID is not in `/storage/.config/thimsy/ssh/wifi_trusted` (root's, 0600; one
  BSSID a line) gets NanoPrompt's `adb_wifi` question (the request file
  `<data>/system/nano_prompt/current.json`, `sys.gammaos.prompt.req` = `<id>.1`, with a fresh
  16-digit nonce, `options` `["deny","allow"]` and `default` `"deny"`). Nano's seven-field reply
  decides: allow admits Wi-Fi peers on that network now, `always=1` also adds the BSSID to the
  file, deny turns Wireless Debugging off. Leaving the network turns it off too, as Android does.
  Wi-Fi is also away for a moment in a roam, and for several seconds after every sleep (D30net stops
  it), so the network counts as left once six looks in a row (25 to 30 s) found none, counted anew
  after each sleep; nobody is admitted over Wi-Fi from the first of them, nor from the moment the
  device goes to sleep, until a look finds the allowed network again;
  a question that is answered, or still on screen when it stops mattering, is withdrawn with
  `<id>.1|cancel`, so no Nano started later asks it again. The module asks once: a Nano that
  answers `busy` looks at the request again itself (NanoPrompt's `kBusyAgainMs`). The
  module publishes `sys.thimsy.ssh.wifi_trusted_now` (`1` on an allowed network) for `ssh-gate`.
- **ssh-gate.** The cable's peer is `10.73.0.2` reached on the gadget's own `10.73.0.1` (tcpsvd's
  `TCPLOCALADDR`, or `TCPLOCALIP`), admitted only while USB Debugging is on; any other peer only
  while Wireless Debugging is on and `sys.thimsy.ssh.wifi_trusted_now` is `1` (an unset switch on
  a dev image: as before). With `persist.thimsy.ssh.any_network=1` D50ssh still runs the gate, with
  `THIMSY_SSH_REACH=any`, which drops only the local-network ranges. A connection from the device
  itself is refused whatever the switches say (ROOT-ORDERS-7).

| Verb | Does | Answer |
|---|---|---|
| `debug:password-set` | Looks again whether root has a credential (and publishes it). | `ok`; `error:no` |
| `debug:set-password:<nonce>` | Takes Nano's file `/run/thimsy/nano/sshpw.<nonce>` (16 lower-case hex digits): a regular file of Nano's (or root's), of one name, at most 256 bytes, opened without following a link or waiting on a FIFO; the name is removed whatever it was. Its first line goes to `thimsy-ssh-passwd --stdin`, as root, on a pipe (never on a command line or in the store); that tool keeps only the hash and puts it into a running SSH. One at a time. | when the tool ends: `ok`; `error:public password` (its status 3: the published default, which a release image refuses; Nano then says to choose another); `error:thimsy-ssh-passwd exited <n>`; at once: `error:bad nonce`, `error:no password file`, `error:the password file is not one Nano made`, `error:empty password`, `error:a password is being set` |

## Button actions' shell commands (`PadShell`, PADD-ACTIONS)

Custom Button Actions' Run Shell Command (W40-D5c; DECISIONS.md CU-W40-D5-10; `controls.md` 11.11).
padd runs as root, so it never runs the command: it writes it to `sys.thimsy.padd.shell.<k>`, `<k>` being
its request's number modulo 8, and asks for `pad-shell` (no argument; "padd's requests", above). The module
reads that key and clears it at the request. More keys than lines fit in the request key, so two presses
that wait together each keep their command.

| Verb | Does | Answer |
|---|---|---|
| `pad-shell` | Queues the command in its number's key and runs it, one at a time in the order the presses came | `ok`; `error:no command` for an empty key; `error:busy` with one running and four waiting |

Each command runs as `/usr/bin/thimsy-pad-shell <command>` (Nano's program, Apache, which calls
`system()` through Nano's shell gate: a `setprop`, `getprop` or `powerctl` is routed, the gate's
allow-list passes, and anything else ends with 127, its shape logged once):

- As an ordinary user: the child drops to uid and gid 1000 with no other group and `no_new_privs`
  before exec, whatever OA-27's switch says for Nano, because the command is the user's own text.
- Its own process group, nice 10, idle I/O, `oom_score_adj` 500, output appended to
  `/run/thimsy/log/pad-shell.log`; killed (the group, SIGKILL) after 30 s.
- How each run ended goes to the session's log (`exit <n>`, `refused by the shell gate or not found
  (127)`, `signal <n>`, `timed out after 30 s`); the command's text is not logged there.

Nothing per frame: a timer runs only while a command runs. Fake hardware runs the tool directory's
`thimsy-pad-shell` as the session's user.

## Files

| Path | What |
|---|---|
| `/run/thimsy/volumes.json` | the drives (above) |
| `/storage/.nano-core/core.<program>` | development images: the memory of the Nano that crashed last, at most 512 MiB and at most half of what `/storage` can give without its last 32 MiB (a cut one still has the heaps; none when that is under 16 MiB). Their `S00devlog` makes the folder (nano's, 0700) and sets `/proc/sys/kernel/core_pattern` to it; the session reads that when it starts Nano, and only then allows it a core (`nanoCoreBytes`, `core/Accounts.h`). The name has the program's path (`!` for `/`), since a helper Nano starts itself inherits the limit: half, so that one's file fits beside Nano's, and at Nano's next start every file but Nano's own is deleted (CU-ONE-COPY-14). A release image's Nano, the scraper, and the games and apps the session starts have none (CU-NANO-HEAP). Passwords can be in it: it is in no log copy |
| `/usr/share/thimsy/gpu.json` | read: the GPU pack's environment for Nano (At start) |
| `/run/thimsy/nano.pid`, `/run/thimsy/padd.pid` | the processes it supervises |
| `/run/thimsy/media_rw/<id>` | links to the mount points; the root's `/mnt/media_rw` must link here (G9's `10-android-links.sh`), since the root is read-only |
| `/storage/.config/thimsy/keep-read-only` | the ext2/3/4 drives the user chose to keep read-only (`keep-read-only`), one id per line; rewritten (atomically, fsynced) when that set changes, read at start: only as a regular file of at most 64 KiB, with no link followed and a FIFO not waited on (the folder is one `nano` can make names in); anything else is a log line and an empty set |
| `/storage/thimsy/packs/syncthing.erofs` | read: the Syncthing pack, mounted only inside the daemon's namespace (Syncthing, above) |
| `/storage/.config/thimsy/syncthing/` | the Syncthing daemon's home (`config.xml`, its keys and database), mode 0700 |
| `/run/thimsy/syncthing/pack`, `/run/thimsy/syncthing/syncthing.pid` | the pack's mount point (empty outside the daemon's namespace) and the daemon's pid; `/run/thimsy/log/syncthing.log` its output |
| `/mnt/shares/<name>` | network shares (Network shares, above): a tmpfs over the root's empty `/mnt/shares`, made by the Shares module before its first share; `/run/thimsy/log/shares.log` has each mount attempt and thimsy-sharefs's lines |
| `/storage/.cache/thimsy-sharefs/<n>` | a WebDAV or FTP share's spool (CU-WEBDAV-6): nano's, 0700, made before its client starts; the files being written to the share, unlinked as soon as they are made |
| `/usr/share/thimsy/programs.json` | read: the programs that are files on the games drive (Programs) |
| `/run/thimsy/programs.json` | what of them is there, for Nano; `/run/thimsy/update/programs-source` is read: the update file to get them back from |
| `<games drive>/Linux/` | the programs in `opt/`, and the folders of `linux/docs/programs.md` 1.1, made when the README is not there |
| `/run/thimsy/session/deferred-started` | written when it starts `rcD`: a respawned session does not start it again (the Perf module applies the profile at its start when it is there) |
| `/run/thimsy/session/wrong-table-told` | the disks CardNotice has told of, a line each: a respawned session does not tell again |
| `/run/thimsy/session/emergency` | fake hardware only: written where a device would power off from the kernel 60 s into a stalled shutdown (Keys) |
| `/storage/.config/thimsy/data/system/nano_prompt/toast.json` | the Battery, VolatileStorage, CardNotice, StorageRoom, SleepNotice and Launch modules' notices for Nano's banner (`sys.gammaos.prompt.toast`) |
| `/usr/share/thimsy/sounds/charging.wav` | read: the Sounds module's charging sound (AOSP `android-15.0.0_r1`, `ATTRIBUTION.md` there; parity-12), not while the charge screen shows (CU-PARITY-12-4). No `lock.wav` or `unlock.wav` ships (CU-PARITY-12-2) |
| `/storage/.factory-reset` | written by the FactoryReset module before its reboot; `S00base` erases the settings and removes it (System modules) |
| `/run/thimsy-swap/` (0700) | thimsy-swap's: `lock`, `state` (the drive, the file, the highest block), `result` (its last line) |
| `<games drive>/.thimsy-swap/pages` | the swap file, encrypted; hidden, under a cover, deleted at every start and shutdown |
| `/run/thimsy/session/stage` | a private bind of itself, made before Nano starts; ext2/3/4 drives are mounted at `stage/<dev>` before they move to `/storage/<id>` (Drives) |
| `/run/thimsy/log/session.log` | its own log (the modules' lines start with the module's name); `padd.log`, `scrape.log`, `fsck.log`, `deferred.log`, `session-tools.log` for the programs it starts (a module's programs log to `session-tools.log` unless it names a file); Nano's own output is `log/nano/nano.log` |
| `/dev/kmsg` | markers: `thimsy-session: started`, `nano started`, `nano exited`, `deferred services starting`, `doze`, `sleep`, `awake`, `poweroff requested`; a launch's `Launch: launch <n>: stage <pid> ...`, `Launch: launch <n>: game <pid> ...`, `Launch: launch <n> ended` |
| `/run/thimsy/launch.json` | read: the launch Nano asked for (Launches); written back, still its writer's file, when a parked launch comes back or a waiting one is dropped, so it names the running game |
| `/run/thimsy/launch-pending.json` | read, then removed: what a Nano that crashed had queued (Launches, 2); Nano writes it |
| `/run/thimsy/usb/umtprd.conf`, `umtprd.pid`, `ffs/` | USB file transfer: the responder's config and pid, and FunctionFS (USB file transfer, above); `/run/thimsy/log/umtprd.log` its output |
| `/run/thimsy/mtp/<slot>` | the 16 drive slots the responder serves, a read-only shared tmpfs with each mounted drive bound into its slot while a computer is connected |
| `/run/thimsy/log/pad-shell.log` | a button action's shell command's output (Button actions' shell commands) |
| `/run/thimsy/log/stage.log`, `/run/thimsy/log/nano/game.log` | the stage's output; the game's when no stage passed it a pipe |
| `/sys/fs/cgroup/thimsy/launch-<n>/{stage,game}` | the running launch's cgroups (cgroup v2, mounted by the session when init has not) |
| `/usr/share/thimsy/features/stage`, `/usr/bin/thimsy-stage` | read: whether launches go through the stage |
| `/usr/share/thimsy/emulators/`, `/storage/.config/thimsy/emulators/` | read: a launch's definition, `<id>.json` |
| `/etc/mdev.d/*.conf`, `/etc/passwd`, `/etc/group` | read: the device-node policy and its users and groups (Device nodes) |
| `/run/thimsy`, `/run/thimsy/props` | given group `nano` at start: root:nano 1775 and 2770 (At start; `S00base` sets them at boot) |

## Testing

```
nice -n 19 make -C linux/src/thimsy-session -j1 check
```

builds in `~/.cache/thimsy/thimsy-session` (with libthimsy's sources), behind the same memory guard
as libthimsy's Makefile, and runs:

- the core and I/O tests (`tests/*_test.cpp`, the GoogleTest stand-in, ASan and UBSan): the key
  machine with a fake clock (2.9 s and 3.1 s presses, the wake press, the lid closing
  and opening, function + Volume, the brightness step and the volume mirror), the Power hold's watch
  (`power_watch_test.cpp`: 7 s, 12 s, 60 s, a missed release, a shutdown Nano started, a suspend),
  SESSION-POWER's modules over a fake `power_supply` tree (`battery_test.cpp`, `plug_wake_test.cpp`,
  `sounds_test.cpp`, sharing `session_power_fakes.h`), the sleep plan
  (a lid closing during a game; the doze, its wake and the rest of the sleep after it), the volume policy (a card removed mid-check, the root disk's
  partitions with and without the games name, a second card with a `data` partition, the eMMC, two
  cards with one serial, an ext4 drive's ownership, the `take-ownership` and `keep-read-only`
  requests, mountinfo's superblock options), the supervisor's
  back-off, the request parser, the jail plan, Blkid on exFAT, FAT16, FAT32, NTFS, BitLocker, ext4, GPT and MBR images
  built in the test, and the ext2/3/4 mount sequences for Nano (`idmap_test.cpp`: staging, the owner
  check, the idmapped mount and each failure's read-only fallback, a superblock gone read-only,
  taking the top folder, `nosuid` and `nodev` on every mount, the staging point made only before
  Nano starts) over fake system calls, and the module registry (`module_host_test.cpp`: a fake
  module with a fake clock and a temporary store, its verb answered at once and later, a uevent of
  its subsystem, key watches on a run key and on `persist.*` keys, timers, its sleep steps in the
  plan, a doze reason, environment contributions in name order, a module whose start fails, one
  that throws; the verb table, the uevent subsystem filter and `Env`), and SESSION-SYS's modules
  through a real `ModuleHost` and a fake `Services` over a temporary root (`tests/session_sys_fake.h`):
  `perf_test` (the hook's actions one at a time, the fixed mode, Battery Saver and the charger, the
  boot waiting for D05family, a respawn, the wake), `factory_reset_test`, `clock_test` (the fake
  clocks, `sync-time`'s shared answer, Set via Internet), `swap_test`, `fan_test` (the block, the
  curves, each mode, the 2 s loop on the fake clock) and `safe_mode_test`, and launches
  (`launch_test.cpp`: the supervisor's hold of Nano and the launch-loop hold-back across launches;
  `launch.json`, the definition's kind, OA-45's port rule and safe mode, the groups, the game
  environment, the stage's argv and the launch channel's messages; the fake cgroup tree; the Launch
  module through `ModuleHost` with a fake clock and a fake cgroup root: the direct path, the stage
  path over a real socketpair with a passed stderr and the pidfd, the sleep's freeze and thaw
  answered and unanswered, a hung stage, a stage that starts no game, the refusals, Nano not
  exiting, leftovers at start and the session stopping), and the `AudioCard` module
  (`audio_route_test.cpp`: the card published on a key change, a dock change and a settled hotplug,
  each game's card chosen at its launch, the route mode by the key and by the plugins on the
  image), and the RGB LEDs (`leds_test.cpp`: the colours, effects, fades and flash, device.json's
  `leds` block, the serial frame, the module on a fake multicolor sysfs and a fake UART). Every
  `tests/*_test.cpp` is
  built and run;
- the E2E (`tests/e2e/test_e2e.py`): the real binary, sanitized, as
  `thimsy-session --root R --fake-hw --tooldir T`. `ModuleRegistry` checks the registry with the
  modules the build has: the sorted list in the log, unclaimed verbs keeping the built-in errors,
  a uevent of a subsystem nobody declared dropped. `SystemModules` and `SafeModeBoot` run
  SESSION-SYS's verbs and keys on the real binary (a hook that logs its actions, stand-ins for
  `D40time` and thimsy-swap, a fake hwmon and thermal zone, a charger's `power_supply` uevent). `SessionPower` checks the low-battery notice at
  start, the volume mirror, function + Volume over a game, and a 7 s Power hold closing the game
  before `poweroff` (it holds the key 7 s). `AudioCardFollows` checks that
  `sys.thimsy.audio.card` follows Audio Output, the dock and a drm uevent with no Nano restart, and
  that Nano gets `THIMSY_AUDIO_ROUTE=live` while the routing plugin is on the root. `Leds` checks the RGB LEDs on a device with a
  multicolor block: the effect flags, Solid Colour from Nano's keys, the power node, the screen off
  and the verb. The
  scripts' side (the rk3566 hook's profiles, `S00base`'s erase, `D15swap`, `D40time sync`) is
  `linux/tests/test_session_sys.py`;
- the launch E2E (`tests/e2e/launch_e2e.py`, after it): a Nano that writes `launch.json` and
  `launch` and exits, a fake `thimsy-stage` in Python speaking the launch channel, and a fake game.
  With the stage: Nano held, the cgroups and each child's join, the keys, the game's environment,
  the spawn with the stage's stderr pipe and the pidfd, a sleep's freeze and thaw through the stage
  in rank order, and the end (quit-game, `exited`, cgroup.kill, the cgroups removed, Nano back).
  Without the stage: the direct path. A launch of a definition that does not exist: refused, and
  Nano back at once. A Nano that dies of SIGSEGV before and after its request, after a refused one, at
  every launch, and with another Nano's note; one that hangs after its request; a `restart-nano` and
  the session's own restart with a launch queued (CU-NANO-HEAP-2).

`--root R` puts every path under `R`. `--fake-hw` reads uevents from the FIFO
`R/run/fake-hw/uevent` (and once from `R/run/fake-hw/uevent.replay`) as text records
(`add@/devices/...`, then `KEY=VALUE` lines, then a blank line), reads the input nodes
`R/dev/input/eventN` as FIFOs of text lines (`KEY_POWER 1 [<ms>]`), mounts through the `mount` and
`umount` programs, and writes Nano's namespace plan to `R/run/thimsy/session/jail.plan` (the
masked nodes) and `jail.dirs` (the hidden directories) instead of applying it. `--tooldir T` makes programs in `T` replace the system's by base name (Nano, padd, the
scraper, `fsck.*`, `amixer`, `poweroff`), and the session passes `THIMSY_ROOT` and `THIMSY_TOOLDIR`
to everything it starts, as the init scripts expect (`docs/init.md`).
