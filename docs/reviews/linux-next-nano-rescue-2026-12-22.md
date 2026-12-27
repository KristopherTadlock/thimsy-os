# Adversarial review: `nano/rescue/nano_rescue.cpp` (880 lines)

Reviewed at queue base `373eaef6`. At linux-next tip `b7f38abd7` the
file differs only by the DraStic/native-session removal (and a
`thawProcess` rename); PR #164 (`af0ddc04`) removes the drastic
Env half. Every finding below survives both except the native-pid
remarks, which are moot at tip. Review only; no fixes.

Evidence: full read plus `NanoRescueCore.h/.cpp`,
`NanoRescueAsyncSurface.h`, `NanoRescueProcs.h`,
`NanoAppSuspendClient.h/.cpp`, `NanoRescueInput.h`,
`NanoDisplayTarget.cpp` (`rescuePlace`), `gammaos-nano.rc`
(service: root, `u:r:su:s0`, SCHED_FIFO, memlock 128 MB, restarted
if it dies), `Android.bp`, and `tests/unit/test_nano_rescue.py`.
No build or device run (Android-only TU; no AOSP tree here).
Deduped against the `NanoRescue_e2e_test.cpp` review (native pid
invisible, Restart-Yes, verdicts/eligibility, ordering, result
matrix, blind recovery — cited, not re-raised), the Linux
`rescue_test.cpp` review (socket trust, defaults, wire parsers),
and the main review's same-uid property critical.

## Verdict

The architecture is the right shape: shared `Core` behind
`Env`/`Actions`/`SurfaceBackend` seams, the same core the Linux
`thimsy-rescue` and the host e2e run, SurfaceFlinger confined to
AsyncSurface's render thread, bounded binder waits, and a careful
shared-uid process filter. The weaknesses are lifecycle and
identity: the process can die or start wedged in states nothing
reconciles, and the root direct-kill/thaw path identifies its
targets by cached uid and bare pid numbers.

## Medium-high

1. **Death while shown leaves the system in rescue state; the
   restarted process reconciles nothing.** `open()` sets
   `sys.gammaos.nano.rescue_active=1` and `drop_input=1` and may
   freeze the app (`NanoRescueCore.cpp:185-197`); only
   `close()`/`doClose()` clear them. This file installs no signal
   handler (only `SIGPIPE` ignored, `:765`) and no startup
   reconciliation, and init restarts the service if it dies
   (`gammaos-nano.rc`). A crash/kill while the menu is up — the
   exact wedged-system conditions it exists for — leaves
   `rescue_active` set (the overlay leaves its raise pending
   while it is set, per `raiseHome`'s comment at `:606-612`),
   `drop_input` set, and possibly a frozen app, with the new
   instance's fresh `Core` (`mShown=false`, `mSuspended=false`)
   never clearing any of it until a full open/close cycle happens
   to run. Same shape in miniature: `power()` (`:588-592`) sets
   `sys.gammaos.power_hold=1` before `sys.powerctl`; if the
   second `setProp` fails it is only logged (`:99-101`) and the
   display crash guard stays disabled.
2. **Direct kill/thaw identity is a cached uid plus bare pids,
   as root.** `Packages::list()` (`:322-330`) records
   `st_mtime` *before* reading, at `time_t` (second) granularity:
   a torn/failed read of `packages.list` (PackageManager
   rewriting it, `/data` not ready) caches an empty/partial list
   until some later change lands in a different second, and an
   uninstall/reinstall or uid reuse inside one second is
   invisible indefinitely. `pidsOfPackage` (`:339-361`) then
   collects pids by `/proc` stat uid (plus cmdline name on a
   shared uid), and `killDirect`/`thawDirect` (`:558-586`)
   `kill()`/freeze those numbers with no recheck: a pid that
   exits and is reused between the scan and the signal — the
   scan reads every `/proc` entry and, on shared uids, every
   cmdline — gets SIGKILL from root, or an innocent process is
   binder/cgroup-thawed. No pidfd, no start-time check. The
   shared-uid name check also trusts `/proc/<pid>/cmdline`,
   which the process itself can rewrite, so a shared-uid app
   can evade the kill by renaming or impersonate a sibling.
   Secondary-user/work-profile uids (`userId*100000+appId`)
   never match `packages.list`'s appId, and isolated-process
   uids are never matched, so `targetAlive`/`killDirect` miss
   those processes entirely.
3. **Startup does SurfaceFlinger work on the main thread, before
   input exists.** `while (!backend.init()) sleep(2);` (`:774`)
   retries only when `init()` *returns* false; `init()` →
   `follow(false)` → `configure()` makes synchronous
   transactions (`apply(true)`, `:276`) and three
   `lock()`/`post()` dequeue cycles (`:290-295`) on the loop
   thread. If SurfaceFlinger is wedged when the service starts
   or restarts — a state the blind-mode design explicitly
   anticipates once running — nano-rescue hangs in `init()`
   forever: no evdev reading, no hold takeover, no power rows,
   and init sees a running service. The AsyncSurface isolation
   only begins after this succeeds. Relatedly, `configure()`
   breaks out of the dark-prefill loop on the first failed
   `lock()` and still shows the new layer and reparents the old
   one away (`:296-300`), so a shown menu can be replaced by an
   unfilled buffer despite the "filled dark before it takes the
   old one's place" contract (`:261-262`).
4. **The epoll loop ignores error/hangup and can spin at
   SCHED_FIFO priority 4.** `evs[i].events` is never examined
   (`:823-858`); a device fd is closed only on `ENODEV`
   (`:838-841`). An fd at EOF or in error state (device yanked
   without the inotify delete being processed first, `EIO`)
   stays registered, `epoll_wait` returns immediately forever,
   `read` keeps failing, and the `mlockall`'d FIFO loop
   (`:810-811`) starves the system it is meant to rescue.
   Hotplug has the matching holes: `openAll()` runs before
   `watchHotplug()` (`:804-805`), so a device created between
   them is missed until replug; `open1` records the fd in
   `mByName` even when `epoll_ctl(ADD)` fails (`:694-698`),
   leaving a permanently deaf device that also blocks reopening
   by name; `watchHotplug` ignores `inotify_add_watch` and
   `epoll_ctl` failure (`:641-649`). Every `/dev/input/event*`
   is opened unfiltered (keyboards, touch, sensors, power), so
   a noisy ABS device also keeps the FIFO loop busy decoding
   events the menu discards.
5. **The input decoder is mutated without its lock.** The ping
   thread reads `decoder->functionHeldMs()` under `decoderLock`
   (`:738-741`) and the loop feeds it under the lock
   (`:851-855`, `:860-866`), but `Devices::open1`/`close1` call
   `mDecoder.forget()`/`setRange()` unlocked (`:685-692`,
   `:705`) from the loop thread. Plugging or unplugging a
   controller while the function button is held races the ping
   thread's read of the decoder's maps/hold state — a data race
   in the one process that must not crash, reachable by the
   most ordinary hotplug.

## Medium

- **Any property change anywhere wakes the full loop.**
  `propertyWatcher` (`:719-731`) waits on the global property
  serial, so every `sys.*` write on the device (battery,
  thermal, fg churn) wakes epoll and runs a full `core.tick()` →
  `Env::read()`: ~20 property reads, heartbeat snapshot, and —
  when the launch props are empty — `launchedRom()` reading
  `/data/system/nano_launch_game.txt` whole and unbounded
  (`:476-488`) on every tick, at FIFO priority. A large or
  corrupt launch file is re-read and re-allocated at tick rate;
  a stalled `/data` blocks the loop outright. The torn,
  non-atomic property snapshot also mixes moments (fg_pkg read
  before, `launch_app` re-read inside `frontPkg`, `:383-398`).
- **Geometry is unbounded against a 128 MB memlock.**
  `logicalSize` (`:231-235`) trusts the layer-stack rect / mode
  resolution with unchecked `int` casts; AsyncSurface then
  keeps three full-frame copies (`mFrame`, `mPending`, render
  `work`). An 8K monitor geometry is ~132 MB per copy under
  `MCL_FUTURE` with a 128 MB `rlimit memlock`: `mlockall`
  failure is only logged (`:811`), and a later allocation
  failure is an uncaught `bad_alloc` in the loop or render
  thread. `SfBackend::lock` (`:174-188`) also ignores
  `buf.format` and accepts any `buf.width/height`; AsyncSurface
  posts an uncopied buffer on geometry mismatch and
  `presentedFrames()` still counts its latch, so Core can
  leave blind mode for a frame that never carried the menu.
  `mPosted` silently drops unlatched frame numbers past 8
  (`:191-192`).
- **Result mapping and unchecked actions.**
  `result()` (`:502-522`) maps suspend `kPartial` ("some
  processes frozen, or the service failed inside") to `Ok`, so
  the menu opens believing the app is frozen while its main
  process may run; suspend `kNotFrozen` is `Failed` with no
  retry (the overlay retries; rescue does not). `killDirect`
  returns true if *any* pid died (`:564-568`). `thawDirect`
  ignores every `unfreezeBinder`/`freezeNative` result and
  logs the pid count as thawed (`:579-586`); if the frozen
  process was missed (renamed, secondary user) and
  system_server never answers, the app stays frozen.
  `restartOverlay`, `setDropInput`, `setRescueActive`,
  `clearSummon`, `raiseHome` are fire-and-forget `setProp`s
  whose failure Core never learns; `setDropInput(false)` also
  clears `touch_hold`/`touch_only` unconditionally (`:595-602`),
  racing whatever the overlay/CC set meanwhile. Binder calls
  block the loop up to 300/1000 ms (`:532`, `:543`, `:556`);
  keys pressed during a terminate are buffered in evdev and
  acted on after it returns if the menu is still up.
- **Overlay identity is pid-prop arithmetic.**
  `overlayRunning` (`:452-457`) accepts the heartbeat pid if
  `init.svc_debug_pid` is missing/≤1, and `kill(pid,0)==0`
  counts a zombie as running; `overlayAlive` (`:466-473`)
  reports dead if the svc pid prop lags a restart, opening the
  menu over a live overlay, and reports alive on a reused pid.
  Both heartbeat mappings (`SfBackend::mHb`, `DeviceEnv::mHb`)
  are mapped once and never remapped, so if the file is ever
  replaced the snapshot is stale forever; the two mappings also
  duplicate the retry logic.
- **Hold path narrower than the device table.** The decoder is
  fed `devkeys::isFunctionCode` (`:800`), not `isModifierCode`,
  so on shared-Back devices (no function button; Back doubles)
  `functionHeldMs` never rises and the D5 hold takeover cannot
  fire — exactly when PhoneWindowManager is stuck too. Hold
  timing also starts at loop read time (`now`, `:824`), not the
  event timestamp, so a press queued behind a 1 s binder call
  starts its 2 s clock late. `follow()`'s signature
  (`:252-259`) excludes mode/orientation/logical size, so a
  pure mode change is a layer move, never a display change for
  the stall detector.
- **No compiled test links this file.** It is Android-only;
  `test_nano_rescue.py` substring-checks it and runs the shared
  core on host. The device Env/Actions/SfBackend/Devices/loop
  wiring — every finding above — has no executable coverage,
  and the e2e review's fake-fidelity gaps are the device side's
  untested half.

## Checked / cleared

- Seam discipline: shared core, platform detail (SF, props,
  binder, evdev, `/proc`) behind `Env`/`Actions`/`SurfaceBackend`;
  no EGL/GLES; text shared with Linux via `NanoRescueText`.
- After init, SF calls are render-thread-only; the loop's frame
  is its own memory; show follows the frame post in AsyncSurface.
- Bounded binder waits with request timestamps; explicit-refusal
  close is final, fallback only on no-answer (`closeFallbackAllowed`).
- `kFirstApplicationUid` floor, shared-uid name restriction,
  unknown package taken as alive (menu keeps its row),
  `targetAlive` 500 ms cache keyed by package.
- Heartbeat gate: no heartbeat + overlay alive suppresses summon
  judgement (`:421`); overlay-home and DRM-home cases handled.
- Layer at `0x7FFFFFFF`, opaque, above the overlay; new layer
  configured before the old is reparented; rotation override prop.
- Input: monotonic evdev clock, `SYN_DROPPED` clears hold/axis
  state in the decoder, pre-open and summon-release keys filtered
  by `menuKey`, locale reload only while hidden.

## Refactors, leverage order

1. Startup/death reconciliation: on start, clear
   `rescue_active`/`drop_input` (or adopt and close out a
   previous shown state), and treat a frozen-app record the
   same way; make `power()` roll back `power_hold` on failure.
2. Identity for kill/thaw: pidfd or pid+start-time recheck at
   signal time; `packages.list` keyed on (mtime-ns, size, inode)
   and only cached after a successful full read.
3. Move first `configure()` behind AsyncSurface (init returns
   before any SF call can block), and do not show/reparent on
   prefill failure.
4. epoll: handle `EPOLLERR|EPOLLHUP`, close on any read error,
   watch before `openAll`, check `epoll_ctl`/`inotify` results,
   filter devices by capability.
5. Hold `decoderLock` in `Devices::open1/close1` (or move
   forget/setRange into the locked section).
6. Watch only the named properties (per-property serials), cap
   and cache the launch-file read, cap geometry/frame copies
   against the memlock budget.
7. A host-compilable slice of Env/Actions mapping (`result()`,
   `Packages`, `pidsOfPackage` over a fake `/proc`) so the
   device glue gets executable tests.

## Gaps

Static review only: no AOSP build, no device run, SurfaceFlinger
buffer/format behaviour and property-context permissions taken
from code and comments. Stall/blind timing is Core's and was
covered by the e2e review; this review covers the device side
that feeds it.
