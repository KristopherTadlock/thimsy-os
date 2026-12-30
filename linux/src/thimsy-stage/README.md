# thimsy-stage

The supervisor of one running game (`docs/linux/overlay.md` sections 4 to 8, phase O1;
`docs/linux/IMPLEMENTATION.md` F.3). `thimsy-session` starts one for every launch, as `nano`, in
the launch's `stage` cgroup, with the launch channel on fd 3. In v1 it is a supervisor only: it
never opens the card, and it has no timer and no work per frame while nothing is pending. MIT,
Rust: `rust/crates/thimsy-stage`, which Buildroot's `thimsy-rust` builds. Installed as `/usr/bin/thimsy-stage`, with the marker `/usr/share/thimsy/features/stage`.

**Status: written in C++ on 2026-12-08 (catch-up package STAGE-CORE), in Rust since 2026-12-29
(DECISIONS RUST-14).** The session's
half of the launch (the `launch` verb, the cgroup, the game's fork) is SESSION-LAUNCH; the overlay's
`--overlay` mode is OVERLAY-NANO; the plane hook is PLANE-MENU. Until they are in, nothing starts
the stage on a device.

What it does:

- **Starts the overlay, then asks for the game.** `nano --overlay` (`--overlay`, default
  `/usr/bin/thimsy-nano --overlay`) is forked parked, in its own process group, with
  `THIMSY_STAGE_SOCK` and `THIMSY_OVERLAY_SOCK` set and the stage's `RLIMIT_RTPRIO` (2) for its
  `SCHED_FIFO` 2. Then `spawn` goes to the session on the launch channel. The stage writes
  `sys.thimsy.stage.display=kms`, and clears it when it exits. For Nano's launch guard (C3) it also
  writes `sys.thimsy.game.start_ms` (its start on `CLOCK_BOOTTIME`) and clears
  `sys.thimsy.game.drawn`, which it sets to the launch's definition at the hook's first `path` (the
  game's first frame; the overlay's `path none no-hook` is not one). `sys.thimsy.game.closing` is `1`
  from any `close` until the game is gone: a menu raised then does not hold it, and `pause` for a menu
  is answered `error the game is closing`. All are cleared at its exit, with the menu's own requests
  (`show_overlay`, `qs_summon`), or the home would wait behind a menu that ended with the game
  (or at a park, after which they are the next launch's and a parked launch's end leaves them alone).
  A CPU Quick Menu opened over a game that was asked to end is ended, so that the game can save.
- **Supervises the game** through the pidfd the session sends with `spawned`, and its cgroup
  (`/sys/fs/cgroup/thimsy/launch-<n>/game`, found as the sibling of the stage's own cgroup):
  `cgroup.events` is watched with inotify, `cgroup.freeze` and `cgroup.kill` are written. When the
  game's main process ends, `cgroup.kill` sweeps up its helpers (gptokeyb, scripts, anything that
  called `setsid`). A game counts as ended by an empty cgroup only once it has been in it: the
  session moves the game in before it sends `spawned`, but where that write failed the child joins by
  itself, after its jail is set up. When the cgroup is empty, the overlay and `thimsy-rescue` get
  SIGTERM (SIGKILL after 1 s) and the stage exits 0, or 5 when the game ended by itself, soon after its
  start, without a frame (CU-ARCD-APPS-PM-2).
- **Lets the overlay leave the card first** (CU-FIRST-BOOT-3). With `LIBGL_ALWAYS_SOFTWARE=1` in its
  environment (the software GPU pack, QEMU) the overlay's EGL opens the card itself. The game is then
  asked for only at the overlay's `card-free`, when the overlay is given up, or after 20 s.
- **Closes the game.** `close` runs the ladder: QUIT on RetroArch's stdin, or SIGTERM to the
  game's process group; 3 s later (launch.json's `close_grace_ms` when it has one: Joey64's 15 s)
  SIGCONT and SIGTERM; 3 s later `cgroup.kill`. RetroArch gets QUIT again after 1 s and 2 s, because
  with its `quit_press_twice` on the first one only shows "press again" (CU-AUTOSAVE-OFF-3). `close
  save`, a power off's with Quick Resume on, writes `THIMSY_SAVE_ON_QUIT` first, so RetroArch writes
  its auto state at this quit and says on stdout whether it did (CU-AUTOSAVE-OFF-2). `close now`
  (Close Game / Close App, OA-80) writes `cgroup.kill` at once, with no QUIT, key or SIGTERM, so
  the game does not save. Where launch.json says `close_clean` (Flycast, which writes the end of a
  save only as it ends) it sends SIGCONT and SIGTERM instead and waits while the launch uses
  processor time: the kill comes after 1.5 s without any, 6 s in all (CU-CLOSE58-1). The time a
  game spends frozen counts in none of these waits. A program that is asked to end must run, and the
  plane hook holds it under a menu: so with the CPU Quick Menu up the stage first clears the summon
  keys and kills `thimsy-rescue`, and the overlay when that holds the game too; at its own closes (an
  unplugged output, SIGTERM) it kills an overlay that holds the game. Neither is started again for
  that game (CU-CLOSE58-6). A game that will not die is given up 10 s after the kill (exit 3), and
  the session's guard 4 takes over.
- **Owns the game's run state.** Reasons `menu` and `clock` (from `pause` and `resume`) hold the
  game: the hook's gate does it (the overlay drives the gate), and RetroArch also gets
  `PAUSE_TOGGLE` when `GET_STATUS` says `PLAYING`, and gets it back at the resume only when the
  stage toggled it and it is still `PAUSED` (`core/retroarch.rs`, a copy of
  `nano/NanoRetroArchCmd.h`, the rule Android's `retroarch_cmd` driver uses). RetroArch 1.22.2 writes its
  `GET_STATUS CONTENTLESS` answer with no newline; the stage takes it as a whole answer
  (CU-STAGE-CORE-12). Reason `sleep` (the session's
  `freeze sleep`) is the cgroup freezer; `thaw sleep` leaves `menu` in place. Reason `park` (Keep
  Running, parity item 19; DECISIONS KEEPRUN-2) is the freezer too: `park` from the overlay is
  answered `ok` only once `cgroup.events` reads `frozen 1` (else `error frozen` after 500 ms), then
  the overlay and thimsy-rescue are stopped (SIGTERM, SIGKILL after 1 s; no crash counted, not
  restarted), stage.sock is given up for the next launch's stage, the launch keys are cleared and
  the session hears `parked`. `thaw sleep` leaves a parked game frozen; `close` thaws it for its
  ladder; the session's `unpark` serves stage.sock again, thaws it and starts both children.
- **Keeps the overlay alive.** A crashed overlay is started again after 1 s, 2 s, then 4 s; the
  5th crash within a minute gives up and sets `sys.thimsy.overlay.path=none`, so padd's hotkey tap
  opens the emulator's own menu. Any exit of the overlay drops its reasons (RetroArch gets its
  `PAUSE_TOGGLE` back).
- **Keeps the CPU Quick Menu alive** (W40-D13c; `overlay.md` 8.1). With the overlay, `thimsy-rescue`
  (`--rescue`, default `/usr/bin/thimsy-rescue`; `none` for no CPU menu) is forked after it, in its
  own process group, with `THIMSY_STAGE_SOCK` set and its log at `rescue.log`, and restarted by the
  same rule in a slot of its own (giving up leaves only the overlay's menu). The stage writes
  `sys.gammaos.nano.rescue_active=0` first, since a key left at 1 keeps the overlay from raising.
  Before the overlay of a launch's start or an unpark it removes the heartbeat the last overlay left
  (`--overlay-hb`, default `/run/thimsy/nano/overlay_hb`), by which the rescue would call the new one
  dead; not when one of the two is started again.
  While the rescue says its menu is up (`rescue-active 1`, sent with the key), the overlay's restart
  waits, so a crash under a wedged GPU does not use up the overlay's five; at `rescue-active 0` it
  goes on. At the rescue's exit the stage writes the key back to 0. What a child sent before it died
  is always taken before its exit. The stage is the rescue's init, so it keeps the service state the
  overlay reads before it leaves a raise to the CPU menu, Android init's `init.svc.nano-rescue`: `stopped` at its own start and at the
  rescue's exit (or at a park, after which the key is the next launch's), `running` from the fork (as
  thimsy-session keeps the scraper's, W37-docs-1). The
  rescue holds the game with a reason of its own (`pause rescue`): an exit or reset of the overlay
  drops only `menu` and `clock`, so the game stays held under the CPU menu, and an exit of the
  rescue drops `rescue`, so no game stays held with no menu to resume it from. The launch's
  end stops both children (SIGTERM, SIGKILL after 1 s) and the stage exits once both have gone.
- **Watches the heartbeat.** While the menu is shown the overlay sends `heartbeat` every 500 ms
  and `heartbeat off` when it hides. 2 s without one (on `CLOCK_MONOTONIC`; never while the
  session's sleep holds the game; restarted from zero by `thaw sleep`; held while a park is awaited) drops the overlay's reasons,
  kills the overlay and starts it again at once. padd's 10 s emergency, `overlay-reset`, does the
  same, and also starts an overlay that waits after a crash or was given up. The game keeps running.
- **The HDMI unplug.** For a launch on an external output (HDMI, DP, ...), the stage reads the
  connector's sysfs `status` at each drm uevent; 2 s without it connected runs `close`. A launch on
  the panel opens no uevent socket, and a parked game is not watched (below).
- **The hook's miss.** `path none <why>` (the overlay passes on the hook's path) logs the record
  `persist.thimsy.overlay.miss.<key>` would hold (`core/miss_record.rs`); STAGE-2 writes it.
- **Dual Screen's second screen** (DUAL-1; `docs/linux/DECISIONS.md` CU-DUAL-3). With `--lease-fd N`
  the session hands the stage the second screen's DRM lease; the stage keeps it for the launch (it
  never draws on it) and gives each overlay it starts, a restart included, a copy as fd 9 with
  `THIMSY_DRM_LEASE_FD=9`. A descriptor that is not open is logged and the overlay starts without
  one.
- **SIGTERM** to the stage runs `close`; a second one `close now`.

## stage.sock

`/run/thimsy/stage.sock` (`--sock`, `$THIMSY_STAGE_SOCK`), `SOCK_SEQPACKET`, mode 0666; peers must be
root, the stage's own uid, or a launched game or app, which may send `lease` and its two reports only.
When the session passes an already bound listening socket (`--sock-fd N`), the stage serves that instead. One verb per packet; each gets one answer packet
(`ok`, `error <why>`, or the `status` line), sent without waiting, so a client that sends and closes
(as `nanoplat::GamePause` does) loses nothing.

| Verb | From | What it does |
|---|---|---|
| `pause [menu\|clock\|rescue]` | the overlay (`GamePause`); `thimsy-rescue` (`rescue`) | adds the reason (default `menu`) |
| `resume [menu\|clock\|rescue]` | the overlay; `thimsy-rescue` (`rescue`) | removes it |
| `close` | the overlay, padd (hold-quit, the `exit` driver) | the ladder |
| `close now` | the overlay (`GamePause::closeGame`), padd, thimsy-rescue | `cgroup.kill` at once; with launch.json's `close_clean` (Flycast, CU-CLOSE58-1) SIGTERM first, then the kill after 1.5 s without work or 6 s in all |
| `close keep` | the overlay (a switch) | the save ladder, keeping the overlay; `error no game` unless Running; during `close_clean`'s wait it joins that close |
| `ra <COMMAND>` | padd's router | one RetroArch command on its stdin (RetroArch games only) |
| `card-free` | the overlay, with a software GPU driver | the game that waited for it is started |
| `heartbeat`, `heartbeat off` | the overlay | the watchdog |
| `overlay-reset` | padd (the 10 s hold), `thimsy-rescue` | as the watchdog firing |
| `rescue-active <0\|1>` | `thimsy-rescue` | the CPU Quick Menu is up (1; `error no rescue` when none runs): the overlay's restart waits; down (0) |
| `path <a\|b\|c\|d\|none> [why]` | the overlay | the hook's path, for `status` and the miss record |
| `status` | anyone allowed | `status state=... game=... reasons=... ra=... toggled=... ladder=... close_ms=<the ladder's length> overlay=... [rescue=... rescue-active=1] path=... heartbeat=... [parked=1\|pending]` |
| `park` | the overlay (`GamePause::park`, Keep Running) | reason `park`; the answer waits for `frozen 1`: `ok`, or `error frozen` after 500 ms; `error no game`, `error no cgroup`, `error already parked` |
| `lease` | the kept game's plane hook, after a resume | `lease`, or `lease <rotation>` of the screen the `unpark` named, with the game's new display lease (`SCM_RIGHTS`); or `error no lease` |
| `lease shown` | the hook | the game's picture is on that lease's screen: a move to another screen is over |
| `lease refused` | the hook | it is another screen and the game cannot be shown there: the ladder, then status 4 |

## The launch channel

A `SOCK_SEQPACKET` socketpair the session made (fd 3; `--channel-fd`). ASCII packets; fds travel as
`SCM_RIGHTS`.

| Direction | Packet | Meaning |
|---|---|---|
| stage to session | `hello 1` | the protocol's version, first |
| stage to session | `spawn [stdin] [stdout] stderr` + one fd per name | fork the game. `stdin`: the read end of RetroArch's command pipe; `stdout`: the write end of its reply pipe (RetroArch answers stdin commands on stdout); `stderr`: the write end of the log pipe (copied to `/run/thimsy/log/nano/game.log`, which at 1 MiB becomes `game.log.1`: `/run` is RAM). Without `stdin` the game's stdin is `/dev/null`; without `stdout` its stdout is the `stderr` fd |
| session to stage | `spawned <pid>` + the game's pidfd | the game runs (no fd: the stage opens a pidfd itself) |
| session to stage | `spawn-failed <why>` | the stage exits 1 |
| session to stage | `exited <pid> code <n>` or `exited <pid> signal <n>` | the game's wait status (the pidfd usually told the stage first) |
| session to stage | `freeze sleep`, `thaw sleep` | reason `sleep`; answered `frozen sleep` / `thawed sleep`, or `freeze-failed sleep <why>` / `thaw-failed sleep <why>` |
| session to stage | `close`, `close now` | the session closes the game (power, STAGE-2); a parked game is thawed first (`close`) |
| session to stage | `close save` | `close` at a power off with Quick Resume on: RetroArch writes its auto state at this quit. A close already under way still gets the request; for any other program it is `close`. Refused on stage.sock |
| stage to session | `parked` | Keep Running: the game is frozen behind the home, the overlay and the rescue stopped |
| session to stage | `unpark [<output>\|- <rotation>]` + the game's new display lease (or no fd) | a parked launch comes back: stage.sock served again, reason `park` removed, both children started; answered `unparked`, or `unpark-failed <why>`. The output is the screen it comes back on (an external connector, `-` for the built-in screen), left out for the one it was on |
| stage to session | `between` | the old game is gone, the overlay kept (a switch); 20 s timer |
| session to stage | `next` | start the new game `launch.json` names (Between only) |
| stage to session | `next-failed <why>` | `next` refused: `not-between` (the game still runs or ends: nothing of it is touched, launch.json is not read), `launch.json`, `display`; a refusal in Between leaves the stage Between |
| stage to session | `closed graceful`, `closed term`, `closed killed`, each with ` saved` after it or not | how the session's `close` or `close save` ended (the ladder step the game ended in), sent before the stage exits; ` saved` only when RetroArch printed `THIMSY_STATE saved` (Quick Resume keeps its resume on that alone); also when that `close` came during a switch's `close keep` (the old game is the one still primed); none in Between, and none for `close now` |

If the channel closes (the session was restarted), the stage goes on supervising the game through
its pidfd and cgroup.

## launch.json

`/run/thimsy/launch.json` (`--launch`), which Nano's launcher writes (LAUNCH-NANO): the stage reads
`definition`, `kind`, `argv`, `rom`, `display`, `close` (`retroarch` or `sigterm`),
`close_grace_ms` (0 to 60000, default 3000), `close_clean` (true: `close now` asks the program to end
first, CU-CLOSE58-1) and `output`; other fields are ignored. Without it the launch is `--def` alone.
RetroArch (QUIT and the pause commands on stdin) is `close: retroarch`, else kind `retroarch`, else
an `argv[0]` named `retroarch`.

## Layout and tests

In `rust/crates/thimsy-stage/src`:

- `core/`: what is decided, with the time passed in: `protocol` (both wire formats), `ladder`, `respawn`,
  `run_state` (with `retroarch`'s rule), `watchdog`, `output` (the unplug), `miss_record`, `launch_info`
  and `stage_core`, which ties them together. `core/tests/` runs them with a fake clock (ladder timings;
  `close now` straight to `cgroup.kill`; respawn back-off; the run-state reasons; the watchdog across a
  sleep; the miss keys).
- `io/`: `cgroup` (also on a fake tree of plain files) and `proc`. Processes, sockets and epoll are
  `rust/crates/thimsy-base`'s. `io/tests.rs` runs both on the host.
- `stage.rs`: the epoll loop; `main.rs`: the options.

`tests/run.sh rust` runs those tests. Here, `tests/e2e/test_e2e.py` runs the real binary with a fake
session, a fake game (and a fake RetroArch on stdin and stdout), a fake overlay and a fake cgroup tree:
`make check`.

## Coming back on another screen (Keep Running and the TV)

A parked game is on no screen, so an unplug does nothing to it: its park drops the unplug watch, and a
countdown that had begun with it. Its `unpark` names the screen it comes back on and sets the watch by
that: off on the built-in screen, on for a TV, whose state is read at once (gone already: the 2 s run).
When that screen is not the one the game was on, the launch is moving until the plane hook says `lease
shown`. `lease refused`, 10 s of the game running with no word (held under a menu it draws nothing, and
that time does not count), or the game ending by itself first, ends the launch by the ladder, so the
game saves, with exit status **4**: the session starts the home with its notice. A park during the move
stops the count, and the next `unpark` starts it again.

## Between games (parity item 4)

`close keep` runs the save ladder and, when the game is gone, enters `Between` instead of
finishing: holds dropped, `sys.thimsy.game.drawn`/`.start_ms`/`.closing` and
`sys.thimsy.overlay.path`/`.layout` cleared, overlay and rescue kept, `between` sent on the launch
channel, 20 s timer. In Between, an overlay exit (no respawn), `close`, `close now` or the timer
ends the launch with exit status **4**; so does an overlay that exits while `close keep` is still
closing the old game, as soon as that game is gone. `next` re-reads `launch.json`, takes definition, kind,
output and rotation, refuses only a different `display` (`next-failed display`), resets the ladder,
run state, unplug watch and drawn state, writes `start_ms`, and sends `spawn` with new pipes. A
`next` outside Between is answered `next-failed not-between` before the shell reads `launch.json` or
closes any of the running game's pipes. The overlay opens the hook's gate itself once the stage took
`close keep` (`GamePause::stopping`), so a game held for the menu reads the ladder's QUIT or SIGTERM.
