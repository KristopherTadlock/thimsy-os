# Adversarial review: `linux/src/libthimsy-plane/src/shell/hook.c`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (441 lines). At linux-next tip
`e3bf46149` the file is +3/−1: a re-shade whose turned copy failed
(`turn_must` with the game's own frame) no longer commits the frame
sideways. That fixes the base shape named in finding 7; everything
else below stands at tip.

Deduped against PR #160: the hook.h review filed the god-object
state, plain-int "atomics" (`attached`, `resources_live` read here),
the settings-copy cost, and the `thread_started`/`pthread_once`
failure latch; interpose filed fork-before-start, fork-while-locked
and bare-number device identity; shade_pass filed the compile
wedging this thread; menu_kms filed the unbounded overlay/rescue
read loops; bfi_kms filed the no-timeout vblank wait and the
re-shade generation marked shown while BFI suppresses the commit.
Those are cited, not re-raised. What follows is what this file's own
watch, publish, poll and start logic does with absence and failure.

Evidence: the file plus `hook.h`, `overlay_link.c`, `rescue_link.c`,
`menu_kms.c`/`bfi_kms.c`/`shade_pass.c`/`sample.c` contracts and
libthimsy-shade's `store_io.c`/`bundle_io.c` read at base; tip
diffed through the relay. A host probe replicating `add_watch_dir`
and the inotify mask verified the watch shapes in finding 1. No
device run; the VM has no libdrm/EGL/GBM headers, so the file was
not compiled here.

## Verdict

The centre is right: one thread owns the watches, the links, the
compile, the re-shade/free and the menu/BFI/sample/stack ticks;
inotify events are filtered by name so unrelated store writes do
not re-read persist.props; settings publish by generation under
`settings_lock`; deadlines are folded into one `poll()`; a new
overlay connection is only made while the menu is down. Weaknesses
are absence and failure honesty at the joins: a watch that could
not be made (or whose directory was replaced) is silently never
retried, a settings file that cannot be read publishes the cleared
defaults instead of the last good settings, degraded start states
sleep forever or spin, and the idle thread wakes at the menu cap
whether or not anything is due.

## Medium-high

### 1. Watches latch: absent or replaced directories are never re-watched

Only the GammaShader watch is retried (`hook.c:297-300`). If the
persist directory, the run directory or the colour directory does
not exist when the game starts — `/storage` not mounted yet, the
props folder not made, `/run/thimsy` absent — `add_watch_dir`
returns −1 and that watch is never attempted again; only the colour
failure is even logged (`:237`), and only when `inotify_init1`
succeeded. Worse, the poll timeout then treats the state as fully
watched: `timeout_ms = (ifd >= 0 && w.shader >= 0) ? -1 : 1000`
(`:266-269`) ignores `w.persist`/`w.run`/`w.colour`, so with
GammaShader present the thread sleeps indefinitely while shader
settings, sys keys or colour changes are never seen again. The
same latch applies after a successful watch: `IN_IGNORED` (the
watched directory deleted or replaced) is handled as "read
everything again" (`:168`) but the descriptor in `w` is never
cleared or re-added, so the recreated directory at the same path is
unwatched for the launch — probe-verified: after `rmdir` the queue
holds one `IN_IGNORED`, and recreating the directory and writing
the file produces no further events. A directory replaced by rename
keeps the watch on the old inode the same way, and a
`persist.props`/colour symlink whose target is replaced outside the
watched folder produces no event in it. Path shapes fail silently
too: probe-verified, `add_watch_dir` on `/persist.props` watches
`""` and on a relative `persist.props` returns −1, so a
root-level or relative `THIMSY_PERSIST_FILE`/`THIMSY_COLOUR_FILE`
is simply never watched, with the settings frozen at the start
read. The shader watch proves the intended pattern; the other
three, and `IN_IGNORED` recovery for all four, are missing.

### 2. An unreadable settings file publishes cleared defaults, not the last good settings

`load_settings` (`:95-128`) does not distinguish "absent" from
"present but unreadable" in what it publishes. When
`ts_store_load` returns 0 (persist.props exists but cannot be read:
permission change, replaced by a directory or other non-regular
file, over the 1 MiB cap, a shrinking read), `fresh` is the cleared
store plus the sys keys, and it is staged, generation-bumped,
`tp_shade_on_fast` cleared, BFI settings republished cleared and
`publish_target` run on the defaults — the shader and BFI turn off
mid-game because a read failed, and the overlay's kept `target`
line is left describing the previous preset because the cleared
type is not custom. The parameter file has the same shape with an
extra boundary: `ts_read_param_file` returns NULL for absent,
unreadable and too-large alike, and `plen` is then 0, so any of
those clears the staged params; and a params file of exactly
64 KiB — the documented maximum — is dropped whole by
`plen < sizeof(params)` (`:107`), where `sizeof` is also 64 KiB.
A transient failure therefore looks exactly like the user turning
everything off, and recovery needs another inotify event that the
failed read may not produce (finding 1). Keeping the last good
store/params on a failed read, and treating exactly-at-cap as
valid, is the honest shape; the store loader already reports the
persist failure, this file just logs it and publishes anyway.

### 3. Degraded start and thread death are silent latches

The `pthread_create` failure latch is filed in the hook.h review;
the same shape repeats for the other start resources, unlogged.
If `inotify_init1` fails, no watch is attempted, the colour log
line is inside the `ifd >= 0` block so nothing is said, and the
1 s poll loop (`w.shader` stays −1) never re-reads settings or
colour — the retry block at `:297` requires `ifd >= 0` — so the
thread ticks forever on the start snapshot. If `eventfd` fails,
`wake_fd` stays −1, every `wake_thread()` in the shell writes to
nothing, and with the shader watch present, no live resources and
nothing due, the thread sleeps in `poll(-1)` through the attach,
the compile request and the summon it was meant to wake for; the
overlay connect is only re-evaluated after a wake that cannot
arrive. And a `poll` error other than `EINTR` breaks the loop and
ends the thread (`:286`) with no log, no restart and
`thread_started` still 1, so BFI's fast check and every other
consumer believes the thread exists while settings, menu watchdog,
links and re-shade are dead for the launch.

### 4. The idle thread wakes at the menu cap whether or not anything is due

`resources_live || pending_reshade` forces a 33 ms (50 ms on G31)
poll timeout (`:266-267`), contradicting the header's "sleeps in
poll() with no timeout of its own" for the common case of a shader
running with the menu hidden: once resources are live the thread
wakes ~30 times a second for the whole launch, re-checking
note-settings/free/menu/sample/stack, even when the settings
generation is already shown, the shader is on (so no free is due)
and every other deadline is already in the `wake_by` set. The
re-shade only needs the tick while a generation is unshown and the
game may have stopped flipping; the free only needs a wake at
`disabled_since + TP_FREE_AFTER_NS`. `pending_reshade` (`:388-390`)
has the same over-breadth in the other direction: it stays true
while the game is flipping (the frame path shows the settings, but
`settings_shown` is only advanced by a re-shade), while
`owned_by_sdl` makes `tp_shade_should_reshade` permanently false,
and while the solo/SetCrtc commit keeps failing — in that last
case the thread re-renders the paused frame and retries the
refused commit at the menu cap indefinitely, with no backoff, no
refusal count and no log, for as long as the game stays paused.

### 5. Poll error states spin; the inotify drain is unbounded

Only `POLLIN` is checked on the inotify and wake fds (`:287,301`).
A `POLLERR`/`POLLHUP`/`POLLNVAL` on either — the fd closed under
the hook, an inotify instance error — makes `poll` return
immediately forever, and the loop body (compile check, BFI tick,
menu/sample/stack under the lock, gate notify) spins at full CPU
in the game's process. The overlay/rescue fds check
`POLLIN|POLLHUP|POLLERR` but not `POLLNVAL`, and a read error there
returns without closing the link, so a closed-and-reused fd number
spins the same way. `drain_events` (`:184-196`) is the inotify
instance of the unbounded-read shape filed for the overlay/rescue
links: it reads until `EAGAIN`, so a sustained writer in
`/run/thimsy`, the props folder or GammaShader (a slider writing
`.shader_params` per step is the designed case) keeps the queue
non-empty and starves the menu watchdog, BFI vblank, rescue reads
and stack retry, none of which are re-checked against their
deadlines after the drain; `load_settings` then runs before all of
them on every batch. The deadlines computed for `poll` are a sleep
bound, not a scheduling priority, anywhere in the loop: drain,
settings load, overlay read, rescue read and the compile (filed in
shade_pass) all run ahead of the timed work regardless of what is
overdue, and the `now` handed to the link reads and connect
attempts is captured before them, so heartbeats are timestamped
with a stale clock after a long drain or load.

### 6. A FIFO or slow settings file hangs the thread — and, at start, the game

`load_settings` reads synchronously through `ts_read_file`, which
opens with `O_RDONLY` and no `O_NONBLOCK`: a `persist.props`, a
sys-key file or `.shader_params` replaced by a FIFO (the shader
folder is user-writable; the props folder is written by several
producers) blocks the open until a writer appears. On the watch
thread that wedges settings, menu, BFI and both links together;
in `start()` (`:430-431`) the same read runs on the game's first
interposed call, so the game itself hangs in its first
AddFB/flip. A merely slow file (network/fuse storage, a 1 MiB
persist.props re-read and re-compared on every relevant event) has
the same effect in miniature, ahead of the timed work (finding 5).
The colour reader in interpose.c has the identical open shape;
this file is where the settings half is driven.

## Medium

- **`tp_log` races and tears.** `s_debug` is a plain `int` written
  by whichever thread logs first (`:56-61`), racing other first
  loggers and any game `setenv`; the value is then latched for the
  launch. The line itself is three stdio calls (`fputs`,
  `vfprintf`, `fputc`), so concurrent log lines from the frame
  path, the watch thread and the grid worker interleave
  mid-line. The format attribute is cleared in the hook.h review;
  the synchronisation is this file's.
- **`mali_g31` is a substring guess with no producer.** Nothing in
  the tree sets `THIMSY_GPU` at base (the comment says so), so the
  20 Hz cap never applies on an actual G31; and `strstr(g, "G31")`
  matches `G310`, `not-G31` or a longer part number containing the
  substring. Identity by substring, latched at start.
- **`atfork_child` only sets a flag.** The fork-before-start and
  fork-while-locked shapes are filed in interpose; this file's
  half is that nothing is reset: `settings_lock` can be inherited
  locked by the vanished watch thread (the settings-generation API
  then deadlocks in the child), and the wake eventfd, inotify fd
  and both link sockets are duplicated into the child, whose exit
  closes its copies while the parent's overlay connection stays up
  with a second owner it does not know about. No prepare/parent
  handlers quiesce anything.
- **Re-shade success is asserted, not observed, on two of three
  paths.** The BFI-suppressed commit marking the generation shown
  is filed in bfi_kms. The menu path-(d) arm of
  `tp_menu_reshade_locked` returns 1 after queueing the frozen
  picture, before the drain commit is known to have landed, and
  this file marks `settings_shown` and `last_shown_fb` on that
  word; the legacy arm repeats the game's last SetCrtc (the
  comment's own "guess; SH-8 checks there is no blank") with
  `crtc_id`/connectors/mode recorded from an earlier mode set on a
  possibly different fd — the bare-number identity filed in
  interpose, consumed here. At base a failed turned copy also
  committed the unturned frame; tip's `turn_must` guard fixes that
  arm. `last_reshade_ns` is stamped before the refresh/commit, so
  a failed attempt still consumes the interval (bounded, and the
  retry is finding 4's).
- **`publish_target` latches before the send.** `last` is updated
  before `tp_overlay_send_target` (`:88-91`), so a send that fails
  to format is never retried for that target; and when the type
  stops being custom the function returns without clearing `last`
  or the overlay's kept `target` line, which then describes a
  preset no longer chosen until the next custom target differs.
  The kept-line resend on reconnect (overlay_link) is what makes
  the common case work.
- **Thread lifetime is fire-and-forget.** The thread is detached
  with a 512 KiB stack, no stop flag and no join; process exit or
  a `dlclose` of the hook while it is inside a compile, a commit
  or `tp_menu_thread_unlocked`'s vblank wait races the teardown of
  everything it touches. `tp_menu_thread_unlocked` itself waits
  for a vblank with no timeout after every loop iteration — the
  menu-side instance of the BFI wait filed in bfi_kms — so a
  display that stops vblanking with `vblank_pending` set starves
  settings, links and watchdog the same way.
- **Changed-detection is order- and padding-deep, `dropped`-blind.**
  The memcmp covers whole `ts_kv` items including the order the
  keys were read in, so a rewrite that only reorders keys bumps
  the generation and re-shades; a change only in `fresh.dropped`
  (keys that stopped fitting) is not a change at all. Harmless in
  both directions, but the generation means "bytes differed", not
  "settings differed", which is what `settings_shown` is compared
  against.

## Cleared

Name-filtered inotify handling (unrelated sys keys and store temp
files do not re-read persist.props; overflow/`IN_IGNORED` re-reads
everything once); the folder-not-file watch choice for
rename-replaced files; settings staged under `settings_lock` with
the generation bumped only on change; `s_shade_on` genuinely atomic
with acquire/release pairing; BFI and target publication on every
load, with the target kept for reconnect by overlay_link; overlay
connect only while the menu is down, rescue connect gated on the
menu's may-connect under the lock; `wake_by`'s past-deadline and
60 s cap handling; the compile request snapshotted under the lock
and compiled off it; the free deferred while Follow Screen sampling
is active; first settings read before the thread starts, so the
first frame knows them.

## Gaps

No device run: watch behaviour on the real `/storage`, props and
GammaShader folders, G31 cap timing, re-shade commit refusal on
hardware and FIFO/slow-file shapes are assessed from code, the
inotify contract and the host probe, not observed on a Cube. The
file was not compiled here (no libdrm/EGL/GBM headers on this VM);
tip assessed by diff through the relay, not built. Whether any
shipped producer actually leaves the persist/run/colour folders
absent at game start, or replaces them during a launch, is from
the paths' roles, not a boot trace.
