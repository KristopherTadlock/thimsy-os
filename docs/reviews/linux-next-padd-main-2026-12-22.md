# Adversarial review: `linux/src/thimsy-padd/src/main.cpp`

Reviewed at queue base `373eaef6` (1,383 lines). Byte-identical at current
linux-next `975da983` and on PR #164 (`af0ddc04`, doesn't touch it), so every
finding stands at tip. Review only — no fixes. Static review; no code
executed, no device run. Deduped against the initial review (padd tap-socket
pad-steal), the unauthenticated session-request critical, and the
NanoButtonMap Linux virtual-pad finding; extensions marked.

## Architecture verdict

The seam is right: `Daemon` is the hardware half (epoll, evdev, uinput,
sysfs, timers, store) and `core/Router` decides what pads/keys/settings do,
driven identically by the replay. Level-triggered epoll, slot-reuse checks
at dispatch, hide-only-after-placement for mirrors, and deferred tap-fd
close are all careful. The weaknesses are the recurring ones in this tree:
raw-pointer identity (`rumbleLast_`) cleared on some free paths but not
others, one-way degraded states with no retry (creation failures, grab
failures, missed replugs), unbounded drains on a single loop that also owns
signal delivery, and — structurally — no test links this TU at all: the 23
padd test programs and replay goldens exercise `core/`+`io/` through
`Replayer`, whose always-succeeding `RouterHost` means abandon/mouse-failure/
stage-failure paths have no golden coverage and can drift from `Daemon`.
CI compiles `main.cpp` (release + ASan/UBSan via Makefile `check`) and runs
only `--check` over board device.json files; the CMake path is not built in
CI, defaults tests OFF, and when ON runs neither the goldens nor `--check`
and applies sanitizers only to test executables, not `padd_core`.

## High

1. **Dangling `rumbleLast_`: use-after-free in the root input daemon.**
   `:398, 913, 920`. The raw `EvdevSource*` is cleared in `closeMirror`
   (`:777`) and `mergedChanged(false)` (`:694`), but not in `closeSource`
   (`:859-868`, built-in rumble motor read-error/gone frees `open_[i]`) nor
   `abandonPad`→`releaseSlot` (`:701-709, 788`, a direct Vibration-Device
   target whose reassignment mirror creation fails). Next `vibrate()` — a
   rumble-timer tick is enough — dereferences freed memory at `:913` to stop
   it; the freed fd may by then belong to a new source/mirror/tap client, so
   this can write an `EV_FF` stop into an unrelated fd or crash padd, with
   hidden nodes staying hidden until supervisor restart. `destroyMirror`
   (`:672-682`) doesn't clear it either. Fix at the choke points
   (`releaseSlot`, `closeSource`) or store an id and look it up.

2. **User hotkey profiles are read on the event loop as root through
   blocking, unbounded `readFile`.** `:318-324` →
   `core/HotkeyRouter.cpp:265-281` (`/storage/.config/thimsy/hotkeys`,
   nano-writable) → libthimsy `readFile` (follows symlinks, no
   `O_NONBLOCK`/`O_NOFOLLOW`, no size cap, unbounded file count). A FIFO
   named `x.json` blocks `open()` forever; a multi-GB file OOMs/freezes the
   loop. SIGTERM can't help — blocked, delivered only via the signalfd the
   stuck loop never reads; only SIGKILL recovers, losing node-restore
   cleanup. `readRegularFile(path, out, maxBytes)` exists in libthimsy for
   exactly nano-writable names root reads and isn't used here.

## Medium

3. **No per-fd work budget; tap clients unbounded; accept can spin.**
   `:955-981, 1173-1298`. Every handler drains to `EAGAIN` accumulating
   unbounded vectors (`EvdevSource::readEvents`, `TapServer::readRequests`,
   `UinputSink::handleRequests`). A tap client (group nano, incl. a game's
   plane hook) flooding requests, a game flooding FF writes, or a flooding
   Bluetooth pad starves pad/keyboard forwarding, lease expiry, control
   changes and signalfd shutdown indefinitely. `acceptTap` has no client
   cap: fd exhaustion makes `accept4` fail `EMFILE` while the level-
   triggered listener stays readable — 100% CPU spin, and mirror/uinput
   creation then fails too. Bounding each drain is safe (level-triggered).

4. **Same-`eventN` replug can be permanently missed; transient failures
   have no retry.** `:553, 774-786, 859-868, 994-996, 1049-1051, 1230-1232`.
   Discovery is inotify-only and `scan()` skips event names already held.
   Unplug/replug reusing the number, with the watch event processed before
   the old fd's HUP in the same batch: scan skips the new device as taken,
   then close frees the slot and nothing rescans (creation event already
   drained; closes arm no timer, unlike the mirror read-error retry at
   `:788-807`). Pad stays ungrabbed/unmirrored, menu keyboard leaks to the
   game, or two-finger tap stays dead until an unrelated hotplug. Same
   shape: `openMirror` open/grab failure (`:598-609`), `takeSource`
   failure, keyboard/touch grab failure, and control/tap/watch creation
   failure at startup (`:1136-1165`) all degrade until restart or an
   unrelated scan; `createMirror` epoll-add failure abandons the pad for
   the whole connection over what may be transient `EMFILE`.

5. **Built-in source matching bypasses the virtual-device exclusion.**
   `:552-574` tries `takeSource` on any sysfs-name match *before*
   `classifyNode`, so the `isVirtual`/`BUS_VIRTUAL`/`thimsy-padd/`-phys
   exclusions (`core/PadClass.cpp:76-89`) never apply to candidates —
   contradicting the comment at `:560-562` that padd's own and ports'
   uinput devices are "never opened". Several shipped sources match by name
   only (`adc-joystick`, `adc-keys-home`, `pwm-vibrator`) and `pickSource`
   checks only given fields plus caps. A port game (uinput group per
   mdev policy) can pre-create a same-name uinput device; if the real
   source is absent/failed/dropped, padd grabs and hides the spoof as the
   built-in pad (synthetic function/hotkey input) or rumble source. A
   mirror whose pad name matches a source name can likewise be taken as
   that source, duplicating the pad. Related identity sloppiness: nodes are
   opened by `eventN` path with no `fstat` rdev check against the listed
   entry, so a number reused between `listNodes` and `open` grabs/hides a
   different device than the one classified.

6. **`present()` `exit(1)` bypasses all cleanup; shutdown leaves mirror FF
   playing.** `:827-831` vs cleanup `:1300-1323`. Thimsy Gamepad creation
   failure (uinput missing/EMFILE) after sources were grabbed/hidden and
   mirrors created: no destructors, mirror nodes not restored, endless
   rumble not stopped, intercept/fn/players/ready left stale (`ready` stays
   1 with no pad), shader worker never joined. A persistent failure loops
   under the supervisor, re-grabbing/re-hiding external pads each time so
   games never get the raw pad back. Inconsistency: Thimsy Keys failure
   (`:836`) is non-fatal. On the normal path, `mirrors_.clear()` (`:1318`)
   destroys sources without `ffEraseAll()`; `~EvdevSource` stops only its
   own `ffId_`, not passed-through `ffIds_`, so a game-uploaded endless
   effect on a player-2+ mirror keeps rumbling after padd stops, and the
   next padd has no record to erase it.

7. **No singleton lock; built-in grab failure is non-fatal and can stick
   state.** `:523-528, 1158`. Nothing in padd prevents two instances
   (only S02/session pidfile conventions): a second unlinks/rebinds the
   tap socket (first instance's leases orphaned), duplicates Thimsy
   Gamepad/Keys, fights over hide/restore. It can because `takeSource`
   logs `EVIOCGRAB` failure and proceeds, unlike `openMirror` (`:603-609`)
   and `grabKeyboards`. Without a second padd: anything holding the grab
   at scan time (calibration tool, port, stale process) leaves padd
   presenting a pad that receives no events from that source, never
   retrying (`openEvents_` blocks rescans), while `syncFrom` still emits
   held state — a button released while grabbed away stays down on Thimsy
   Gamepad. Hide failure likewise exposes the raw source beside the
   virtual pad (double input), and `takeSource` hides *before* epoll-add
   (`:523-536`, contrast `openMirror`): add failure leaves the source
   unlinked, untracked, unretried.

## Medium-low

8. **Restored mirror nodes can come back `0600 root:root`, unreadable by
   games.** `:158-185, 633-642`. `HiddenNode` defaults mode 0600 uid/gid 0
   ("devtmpfs's own"), but image mdev policy is `0660 root:input`. After a
   padd restart the node is already hidden, `stat` fails, defaults stand;
   `restoreNode` recreates it `0600 root:root` and `mknod` is not a uevent,
   so no policy reapplies — the pad padd "gave back" can't be opened by
   nano/games until replug. Same if padd hides before node policy applies.
   `EEXIST` returns success without checking the existing node is the same
   device/mode; `--no-hide` never restores an already-hidden node.

9. **Rumble doesn't follow route/place changes until the next FF command.**
   `vibrate()` runs only on FF upload/erase/play/gain, timer tick, level
   change, shutdown. Route moving (other player-1 pad pressed last,
   Vibration Device setting, merge/reassign) neither stops the old device
   nor resends `rumble_.current()` — the "route moved… it stops" logic
   (`:912-913`) waits for the next call, so an endless effect plays on the
   previously-pressed pad indefinitely. Conversely `destroyMirror`'s
   `ffEraseAll()` kills a direct-target effect during merge/reassign while
   `rumbleOn_` stays true: silently lost until the game changes FF.

10. **Keyboard grab/release can stick keys in game or menu.**
    `:1003-1012, 1027-1034, 1101-1105`. A press between `releaseHeld()`'s
    `EVIOCGKEY` and the grab reaches the game as down; its release during
    intercept goes only to the tap. `releaseHeld()` failure (read-only
    node) still grabs. Other direction: release/unplug never synthesises
    releases for keys forwarded to the tap as down — tap consumer holds a
    permanently-down key; re-grab injects the release to the game, not the
    tap.

11. **Mouse/Browser device-creation failure silently consumes pad input.**
    `:296-306, 870-876`. Router considers the mode active and filters
    strip consumed sticks/buttons from Thimsy Gamepad, emitting `Dev::Mouse`
    events `emit()` drops while `mouse_` is null; `mouseDevice` is called
    only on active-state transitions, so `applySettings` never retries —
    pointer inputs dead and missing from the game until the mode is toggled
    fully off/on. Thimsy Keys failure (`:835-836`) likewise loses
    hotkey-router keys permanently. Router is never told any of this;
    `present()` still sets ready and logs "ready".

12. **Unchecked `add()` for core fds; degraded-but-ready.** `:832,
    1128-1164`. Signal/timer/control/tap/watch and Thimsy Gamepad epoll
    adds are unchecked while mirror/source adds are checked. A failed
    signalfd add leaves SIGTERM/SIGINT/SIGHUP blocked and undeliverable —
    SIGKILL-only daemon; failed pad add means FF requests never answered;
    failed control/tap/watch adds silently disable settings/intercept/
    hotplug. One `if (!add(...)) return 1` sweep in `run()` covers it.
    `epoll_wait` failure breaks the loop but `run()` returns 0, masking
    failure from a supervisor.

## Low

13. **Shader-flip queue unbounded; shutdown drains it before releasing
    keyboards/nodes.** `:473-505, 1303-1321`. Each Function+Select press
    queues a persist get+set; mashing queues arbitrarily many disk writes,
    and `stopShaderWorker()` joins only after the queue empties, before
    `releaseKeyboards()`/node restore — SIGTERM cleanup stalls to S02's
    SIGKILL. Flips need only parity: coalesce to at most one pending.
    `std::thread` creation failure throws → `terminate` with no cleanup
    (no exception boundary anywhere in the file).

14. **Chord timing uses processing time, not event time.** `:1260, 1277`
    pass `nowNs()` per event, discarding kernel `SourceEvent::timeNs`. A
    loop stall (scan/sysfs, profile load, LED writes) across a hold
    deadline processes a queued release with a post-deadline timestamp —
    Back released at 2.9 s can still quit; a whole queued hold compresses.
    Affects the 2 s mouse combo, 3 s Back, 10 s emergency hold.

15. **Contract/CLI drift.** SIGHUP stops the daemon (`:1114, 1187-1192`)
    though the header says SIGTERM/SIGINT (`:22`); after a stop signal the
    rest of the epoll batch still executes. `--wait-ms` is unvalidated
    `atoi`; `privateDir`/config-store roots have no test override despite
    the other "for tests" path options, so the daemon can't be
    integration-tested without `/run/thimsy/padd` and the real store.
    `scan()` walks sysfs three times (scan + keyboards + touchscreens) and
    re-opens name-matching candidates every scan even when `pickSource`
    will reject them; `rejected_`/`retryAt_` keyed by event name only
    (a new pad reusing the number inherits suppression/delay; wholesale
    `rejected_.clear()` on any close re-logs unrelated nodes).

Duplication: `vibrate()`'s `found` lambda duplicates `rumbleNode()`'s
Direct search; `syncFrom`/`syncMirror`, `armLedTimer`/`armRescan`, and the
slot-allocate/open/epoll-add sequences in `openMirror`/`grabKeyboards`/
`syncTouchscreens` are near-copies; `restoreNode`/`eventNodeOf`/`HiddenNode`
belong in `io/` where they could be tested.

## Refactors, in leverage order

1. Clear `rumbleLast_` at the free choke points (or id + lookup), and
   resend/stop rumble on route/place change, not just next FF command.
2. Bounded drains + tap-client cap + accept backoff; capped regular-file
   reads for user hotkey profiles off (or bounded on) the loop.
3. Rescan/retry discipline: arm rescan after any close freeing an event
   name; retry timers for grab/open/creation failures, not just mirror
   read errors; singleton `flock`; grab failure refuses the source.
4. Virtual-device exclusion before source matching; rdev identity check on
   open; restore with mdev-policy mode/owner.
5. Extract `Daemon` (or its node/restore/epoll pieces) into `io/` with a
   fake-host test, and make `Replayer` fail like `Daemon` can; build the
   CMake path in CI or delete it.

## Checked and cleared

- Level-triggered epoll with draining handlers: no missed-edge stalls
  (budget aside, #3). Dispatch bounds/null checks; reused-slot stale tags
  read the new device's real queued events; tap fd-reuse deferred via
  `takeGone`/`reapTap`.
- Mirror hide only after router placement; abandon suppresses retry while
  the same sysfs path stays connected and forgets on removal; read-error
  retry rate-limited; FF erased on destroy/unmerge.
- `restoreNode` verifies sysfs major:minor before `mknod` (permissions/
  `EEXIST` aside, #8). Held-state release on unplug/switch and
  adopt-sync suppression in core; lease loss reaches `tapGone` both ways;
  emergency hold drops all leases.
- Signals blocked before signalfd and thread spawns; SIGPIPE ignored,
  tap/stage sends `MSG_NOSIGNAL`; stage socket non-blocking, never waits;
  shader persist writes off the loop (queue bound aside, #13).
- Member order: `router_` last, mirror sink destroyed before source,
  shader worker joined in cleanup and destructor. Thimsy Keys/Virtual
  Mouse write-only is sound (no FF/LED bits declared).
- Mapping writes to `/run/thimsy/input`: sticky dir + padd-before-Nano
  start + `O_EXCL` atomic write make symlink pre-plant impractical.
- LED sysfs path from `realpath`, fixed filenames/values, re-write timer
  armed/disarmed correctly. Timers one-shot absolute; past deadlines fire
  immediately; `--wait-ms` multiplication is `int64_t`.

## Gaps

Static review only: no code executed, no device/host run, no crafted
profile/uinput-spoof/replug PoC; dedupe by prior report text. Supervisor
restart behaviour and mdev policy timing taken from in-tree scripts, not
observed on hardware.
