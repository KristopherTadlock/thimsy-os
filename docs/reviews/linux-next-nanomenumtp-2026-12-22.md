# Adversarial review: `nano/NanoMenuMtp.cpp` (1,661 lines)

Reviewed at queue base `373eaef6`. Byte-identical at current linux-next
`6a4f8450`. PR #164 (`af0ddc04`) touches it only to drop the
`mDrasticParked` check from `dockNoticeHome()` (`:1013`) and its comment,
so every finding stands there too. Review only; no fixes.

Dedupe: prior PR #160 reviews mention this file only as "MTP internals
unverified" (initial adversarial review), the session-side `umtprd`
pid-adoption medium (different TU), the `mtpWritingNow` consumer side
(`NanoEsdeStore.cpp` review), and patch-text test weaknesses
(`test_nano_units.py` review). The unauthenticated
`sys.thimsy.session.request` critical is known and not re-raised; where
it bounds a finding below, that is said.

Scope note: Nano is root on Android, but on Linux it runs as uid 1000
`nano` and `umtprd` likewise, under the Nano jail. Several findings
hinge on that difference, and on the two Nano processes (home and
resident overlay) that can coexist.

## Architecture verdict

The pure decision logic is well factored out (`NanoUsbGuard`,
`NanoTypec`, `NanoWriteBuffer`, `NanoDisplayTarget` — 100 unit tests
between them) and platform seams exist for Power, Display, DeviceInfo,
WriteBuffer and UsbTransfer. But this TU is five subsystems glued onto
the `NanoMenu` god-object: (1) gadget apply + MTP-host pinning, (2)
Type-C power-role / PR-swap / dock-notice IO, (3) dock-notice UI
render + input, (4) the transfer watch (Android host and Linux
responder), (5) the write-buffer loop, plus dock-wake and adb-pause.
It is classified `[core]` (`nano/build/sources.txt:136`), yet shared
and platform code are mixed inside functions: Linux branches at
`:543`, `:1148`, `:1252`, while the same TU hard-codes
`/config/usb_gadget/g1` (`:141`), `/sys/power/wake_lock`,
`ctl.restart nano-typec-guard` (`:841`), `gammaos-net` via `system()`,
binder `checkService("usb")` (`:1160`) and `/data/system/nano_typec.lock`
(`:766`). The single-owner flock discipline covers half the state
machines (typec/activity/dock/adb/write-buffer) and not the other half
(`usbModeTick`, `dockNoticeTick`). Most findings below are that split,
plus detached threads with no lifetime owner. `mtp_plan.md` §4.1
already designs the split; it is unimplemented at this base.

## High

1. **`usbModeTick` has no cross-process owner; home and overlay both
   apply and pin.** `typecTick`/`mtpActivityTick`/`dockTick`/
   `adbUsbTick` are gated on the flock (`:763`, `:1248`, `:1572`,
   `:1641`), but `usbModeTick` (`:1141`) runs unconditionally at the
   top of both processes' render loops — a hidden resident overlay
   parks back to loop top, so it keeps ticking at 4 Hz.
   `mUsbApplying`/`mUsbCable`/`mUsbWatch` are per-process, and
   `sys.gammaos.nano.usb_applied` does not save it: each process's own
   cable edge unconditionally clears the prop (`:1196`), then sees
   `mode != applied` and applies (`:1206-1207`). Plug a computer in
   while home and overlay coexist and two workers interleave
   `gammaos-net usb none/mtp/none/mtp`; the second rejig can cut a
   transfer the first just brought up. Pinning races the same way:
   each process has its own `mMtpMediaPid`/`mMtpMediaAdj`, one
   restores the host's adj while the other believes it pinned, and
   the other never re-pins because `pid == mMtpMediaPid` (`:1230`).
   The header's own model (`:4-9`) is "whichever process is running";
   nothing enforces singleness for this half — unlike the flock half,
   which shows the authors knew.

2. **Three detached threads dereference `this` through `~NanoMenu`;
   none can be stopped.** The apply worker (`:562`), the USB-C thread
   (`:737-752`) and the write-buffer loop (`:1430-1433`) all capture
   `this`, detach, and loop or run unbounded; there is no stop flag
   or join, and `~NanoMenu` — which carefully ends the BIOS/art/
   scraper/video workers — never touches these. The home process
   exits on every app hand-off and its destructor can take seconds,
   during which the USB-C thread keeps ticking every 500 ms over
   members being destroyed (`mTypecPort`, `mMtpStall`, …) and can
   still write `port_type`, wakelocks and properties; nano-wbuf keeps
   writing dirty sysctls; an apply worker can rejig the gadget
   mid-exit and set `usb_applied` after. The flock also stays held
   until process exit, so the overlay cannot take over the
   watch/wakelock meanwhile. The leaked-on-purpose `WbufShared`
   mutex (`:1398-1407`) shows the exit race was already hit once
   (build 51 tombstone); only that one object was made immortal. If a
   second `NanoMenu` is created in-process (headless/host), the old
   thread holds the flock forever and the new instance can never
   acquire it, while the old thread dereferences the freed object.
   Related latch: `mUsbApplying`/`mTypecThreadStarted`/`mWbufStarted`
   are set before `std::thread` construction (`:558`, `:739`,
   `:1432`), so a thread-creation failure — exactly the low-memory
   case this file defends against — terminates or latches the
   feature off permanently. (Contrast `swapTick`'s thread, `:889`,
   which captures only a string.)

3. **Apply "success" and watchdog health do not require MTP service
   or endpoints — the exact failure the rejig exists for is declared
   success.** Worker success is `mtpFindHost().pid > 0 &&
   mtpFunctionLinked()` (`:577-580`), breaking on the first poll
   that satisfies it. `mtpFindHost()` without scan returns a by-name
   stand-in (`pickMtpHost` ranks named-without-endpoints above
   nothing), and `android.process.media` is a persistent process that
   exists whether or not MtpService started. So the measured failure
   in the header (`:13-16`, "the function appeared, the service count
   stayed 0") passes as `ok`, sets `usb_applied=mtp` (`:593`), and
   the watchdog then checks the same weak criterion
   (`check(pid > 0, linked, moving)`, `:1222`) and says `Ok`
   forever. MTP is dead until replug, and the Settings "File
   Transfer (MTP)" row cannot rescue it: `setUsbMode("mtp")` only
   zeroes `mUsbLastApplyMs` (`:545`), but with `applied == mode` the
   tick goes to the watchdog branch and does nothing. `byEndpoints`
   is already computed and then discarded in both places (only
   logged, `:1233`). Success should require endpoints open within
   the 10 s poll grace, and the watchdog should treat
   linked-but-no-endpoints past a grace as missing — both
   expressible in the pure `usbguard::Watchdog`.

## Medium-high

4. **The apply worker is uncancellable, inherits RT priority, and a
   never-appearing host causes perpetual gadget flapping.** It is
   normally spawned from the render thread (SCHED_FIFO 80, nice −20)
   and never demotes itself — contrast `typecStart` (`:742-743`) and
   `writeBufferLoop` (`:1441`) — so its `/proc` scans and the
   `gammaos-net` shell children run at RT priority. `system()` has
   no timeout: a hung helper latches `mUsbApplying=true` forever,
   `usbModeTick` then suppresses all cable edges (`:1175`), and
   watchdog, unplug handling and user/stall-triggered applies (silently
   dropped by the exchange at `:558`, no pending-request flag) are
   dead until restart. While applying, an unplug+replug is invisible:
   `mUsbPlugGen` never bumps, the worker reads stale-true
   `mUsbOnline`, and it can set `usb_applied` for a connection it
   never set up. Role is checked only at attempt/poll boundaries
   (`:567`, `:575`), so a dock role-swap during the 1.5 s sleep
   still gets `gammaos-net usb mtp` issued with no gadget, despite
   the comment at `:566`. And if the host simply never appears
   (renamed process, broken helper), the cycle repeats indefinitely:
   3 attempts × (1.5 s + 40×250 ms polls, each poll a full `/proc`
   cmdline scan) ≈ 35 s of rejigs — 6 shell execs, ~120 process
   scans, gadget torn down 3× — plus the 5 s retry gate (`:1208`),
   i.e. USB re-enumerates roughly every 40 s for as long as the
   cable is in, with no backoff or give-up. The watchdog comment
   claims rate-limiting against thrash (`:1212-1214`); the
   apply-retry path has none.

5. **No off switch: any plugged-in computer gets unauthenticated
   read/write storage, and the mode setters are a facade.**
   `usbModeProp()` hard-codes `"mtp"` (`:491-493`) and ignores the
   stored mode, while `setUsbMode()` (`:538-554`) still accepts
   `none`/`ptp`/`rndis`, persists `persist.gammaos.nano.usb_mode`
   (write-only; `NanoMenu.h:5156` still documents the contract) and
   shows "USB: Charging Only / File transfer is switched off" —
   none of which changes what the gadget exposes. On Linux the same
   holds: `setUsbMode` only calls `ensureOn()` for `mtp` (`:542`)
   and the session has no `usb:transfer:off` verb. Accuracy: the
   lying paths are currently unreachable — the PS3 USB submenu has
   no entry item (`QA_USB_MENU` is never assigned), the `usb_charge`
   settings handler has no row, the nav hook only sends `"mtp"` —
   so today the exposure is the design itself: plug into any PC,
   locked, asleep or mid-game, and full storage is offered rw with
   no consent prompt and no way to disable it. `mtp_plan.md`
   §2.1/§4.3 already records this and plans an on/off switch
   (OA-60 Q2), unimplemented at this base. The dead setters are a
   trap: re-wiring any of those rows silently reintroduces a
   charge-only UI that does nothing. Implement the switch end-to-end
   or delete the non-MTP modes and their messages.

6. **DRM sleep freezes `usbModeTick`; plugging into a computer while
   asleep never applies MTP.** `usbModeTick` runs only from the
   render loop; `enterDrmSleep`'s nested poll loop never calls it,
   and its dock-wake check uses `dockedNow()` — a computer is not a
   dock (no DP alt-mode, not host), so no wake. The USB-C thread
   does keep running and sees the partner, but nothing on that
   thread applies the mode. Home asleep → plug into computer →
   charge/adb only until a power press, contradicting the header
   contract (`:4-6`). Secondary: the stall reset (`:1309`) and the
   typec `hold` computation read `mUsbOnline`/`mUsbRoleOk` stale for
   the whole sleep. (Overlay-asleep is fine; its park continues to
   loop top.)

## Medium

7. **Dock-notice panel ask can be undone by the other process —
   4 Hz flip-flop.** `dockNoticeTick` (`:976`) also runs in both
   processes, and `panelForNotice` requires `homeInFront`. The
   process where the notice is not at home computes `want=false`
   and, if the home process asked for the panel, calls
   `askPanelForNotice(false)` (`:1003-1007`) — contradicting the
   comment at `:971-972` ("never undo each other"; the read-back
   latch only works if both compute the same `home`). Home re-asks
   next tick while `panelsOff()` holds: display-rearrangement thrash
   and notice flicker during coexistence windows. Same root as
   finding 1; the fix differs (only the home-front process, or the
   flock holder, writes the ask).

8. **Pin and "shown" state latch on attempted, not successful,
   writes; pin is one-shot per pid and identity-blind.**
   `mtpSetHostAdj` discards `writeSmallFile`'s result (`:467-473`);
   `mtpPinHost` updates `mMtpMediaPid` regardless (`:604-615`); the
   watchdog re-pins only when the pid changes (`:1238`) while
   logging "pinned" unconditionally. One failed pin write (SELinux,
   pid race) and the host is never pinned until it restarts; one
   failed restore and the old host stays at `oom_score_adj=-1000`
   forever, OOM-immune, with no record. Even when writes succeed,
   ActivityManager rewriting adj on a binding drop/reform — the
   mechanism the comment at `:461-464` itself describes — overwrites
   −1000 with 100 and it is never re-asserted for that pid. Neither
   pin nor restore validates name or start-time: a pid found by
   name, dead and reused before the write, gets pinned (restore is
   mitigated by the `adj == kPinnedAdj` check; the pin write is
   not), and `mtpFindHost(scanAll)` will pin any process holding the
   MTP endpoints open. Because the watchdog's `mtpFindHost()` never
   scans, on a build where the endpoint-holder is unnamed it pins
   the by-name stand-in forever while the real host stays unpinned —
   the activity watch's scan (`:1286`) already knows the real pid,
   but that knowledge never reaches the pin. Same one-shot shape in
   `mtpShowUse` (`:1370-1390`): `mMtpWritingShown`/`mMtpActiveShown`
   update regardless of `property_set`'s result and the early return
   (`:1378`) prevents retry until the value toggles, so one failed
   set leaves card scans held, or sleep unheld, indefinitely;
   likewise the `dpalt` publish (`:1589`, only on change) and
   dock-notice state written before the notice prop (`:942-949`).

9. **`adbOverNetwork()` re-reads both TCP tables at 2 Hz for as long
   as a PD contract exists and the swap state is empty.** The gate
   is only `!st[0] && contract` (`:882`), on every 500 ms
   `typecTick` when `mSwapOn`. The state stays empty indefinitely
   whenever any other `swapStep` precondition fails (partner not
   hub/AMA, asleep, computer on link, data role not host), and for
   at least `kSwapAfterMs` even for an eligible dock. Each call
   reads `/proc/net/tcp` then `tcp6` fully into a growing string
   (`:713-735`): kernel seq-file generation for every socket, up to
   the 1 MiB cap per table, ~2 MiB allocation churn per call, 2×/s.
   The cap is also a correctness bug: a table over 1 MiB (≳6–7k
   sockets) is silently truncated and `adbConnected` can miss the
   established adb connection past the cut, so the swap proceeds and
   kills the session it exists to protect. Gate on the other
   preconditions, cache for a few seconds, stream-parse with early
   exit.

10. **Watchdog does a full `/proc` scan on the RT render thread
    every 3 s; 4 Hz sysfs polling there too.** `usbModeTick` runs on
    the render thread: `mtpUsbOnline` + `udcPresent` +
    `typecHostPartner` (+ `udcStateIs` when raw is low) every
    250 ms, and every 3 s while MTP is applied, `mtpFindHost()`
    (`:1219`) opens/reads/closes `cmdline` for every process (~600
    on Android, ~1,800 syscalls) plus fd-dir scans of the named
    hosts, then `mtpFunctionLinked`. A multi-ms burst at FIFO 80
    every 3 s for the whole time a cable is plugged in — frame hitch
    and preemption of system_server — for a check whose result the
    USB-C thread already computes at 1 Hz (`mtpActivityTick`). The
    activity-side search is properly gated (5 s/30 s, `HostSearch`);
    the watchdog/apply paths bypass that gating entirely.

11. **On Linux the USB-C lock file lives on MTP-exposed storage; a
    connected PC can break Nano's mutual exclusion.** `typecTick`
    flocks `/data/system/nano_typec.lock` (`:766`, `O_RDWR|O_CREAT`,
    no `O_NOFOLLOW`). On Android `/data/system` is root-owned and
    not MTP-visible, so this is sound there. On Linux `/data` →
    `/storage/.config/thimsy/data`, inside the game-card volume the
    session bind-mounts rw into an MTP slot. A PC (or malware on it)
    can unlink the lock while the home Nano holds it; the overlay
    Nano then creates a fresh inode, flocks it successfully, and
    both processes run the typec/dock/adb ticks, the MTP watch and
    the write-buffer loop — duplicate prop writes, competing
    dirty-cap requests to the root session, `mtp_active`/`dowake`
    flapping. A pre-planted symlink at that path also redirects the
    open/flock to any nano-writable target (no truncation, so
    flock-holding/DoS rather than write). Seam the lock path
    (`/run/thimsy/…` on Linux) and add `O_NOFOLLOW`.

12. **Shared `[core]` file carries Android gadget/typec/dock/adb
    logic that Linux neutralises by jail mask and uid, not by seam.**
    The UsbTransfer seam gates only `usbModeTick` (`:1150`) and the
    responder branch of `mtpActivityTick` (`:1252`). Ungated on
    Linux: `typecTick` (writes `port_type`, `/sys/power/wake_lock`,
    `ctl.restart nano-typec-guard`, `:838-847`), `swapTick` (writes
    `power_role`), `noticeTick`, `dockTick` (wakelock writes; sets
    `sys.gammaos.nano.dowake`, which Linux does consume), and
    `adbUsbTick` (sets `sys.gammaos.nano.adb_usb_pause`, which has
    no Linux consumer — dead prop churn). This is currently safe
    only because the Nano jail masks `/sys/class/typec` and
    `/sys/kernel/config`, Nano's uid cannot write the sysfs nodes,
    and `ctl.restart` is explicitly refused. The jail header itself
    calls the mask load-bearing, and `jailDirsFor` has a documented
    fallback where the dirs stay visible — then `typecTick` runs its
    state machine against the real port, advancing state props while
    every write fails. Note `typecPorts`' `typeWritable` checks the
    owner-write bit, not `access(W_OK)`, so it happily selects a
    port Nano cannot write.

## Medium-low / low

- **Write-buffer loop retry/latch costs** (`:1495-1531`): on
  `setCap` failure the next look re-asks, so a permanently failing
  write retries every 100 ms while writing, 1 Hz idle, forever — on
  Linux a property write waking the session's watcher each time.
  `failTold` never resets on success, so only the first cap-write
  failure in the process lifetime is ever logged. Whenever
  `step.cap < 0 && written >= 0` (the common case) `currentCap()`
  is read every look — 10 Hz during any write — purely to detect
  external changes, plus a `busyMarks()` allocation + lock per look.
- **Duplicated polling scans; no-PD-port rescan defeats its own
  gate.** `dpConnected()` is called from `typecTick` (`:805`),
  `noticeTick` (`:934`) and twice in `dockTick` (`:1577`, `:1585`);
  `typecHostPartner()` from `usbModeTick`, `dockedNow` and
  `adbUsbTick` (`:1644`). On Linux each `supplies()`/
  `externalPowerNow()` is a full power-supply scan, ≈3 full scans/s
  between the two ticks, with no early exit when nothing is plugged
  in. And if no PD port exists, `mTypecPort.empty()` short-circuits
  the 60 s gate (`:772`), so `typecPorts()` rescans at 2 Hz forever
  on any device without a negotiating port — the comment says "now
  and then (a late driver)".
- **Stall detail scan can block the USB-C thread on the very
  storage that is stuck.** `mtpHostWriteFiles` (`:423-461`) runs at
  1 Hz while a stall is watched: readlink over every fd of the host
  (unbounded), `fdinfo` + `stat()` per storage file. The stat is
  below FUSE by design but is still a path lookup on a possibly
  wedged card, on the thread that must re-arm the 60 s `nano_mtp`
  wakelock; a >60 s stat lets suspend cut the transfer the watch
  exists to save. Paths ≥512 bytes are silently skipped (`:438`),
  so a long-path file is invisible to the stall watch — no reset,
  ever. `mtpThreads` likewise opens `comm` for every thread of the
  host at 1 Hz.
- **Latent shell injection + PATH lookup as root.** The non-mtp
  apply branch runs `system("gammaos-net usb " + mode + …)`
  (`:585`). Not exploitable today — `mode` only ever comes from
  `usbModeProp()`'s constant, so the branch is dead — but
  `setUsbMode`'s payload-shaped API shows exactly how a future
  re-wire feeds an unvalidated token into a root shell. The mtp
  path itself (`:570`, `:572`) is constant strings but relies on
  PATH resolution of `gammaos-net` from init's service environment.
  Allowlist an enum mode (or delete the branch with finding 5) and
  use an absolute path.
- **Takeover state that is not carried over; silent lock failure.**
  Comments claim prop-held state lets a takeover process carry on,
  but the timers are per-process members (`mTypecPartnerMs`,
  `mTypecUnpluggedMs`, `mSwapContractMs`, `mNoticeDpMs`,
  `mNoticeContractMs`, `mTypecDpAtFlip`). Takeover mostly delays
  decisions (safe), except `mTypecDpAtFlip=false` makes a stale DP
  connector count as a live display in `v.displayPort` (`:800`)
  right after takeover. If no PD port is found, `typecTick` returns
  before `swapTick`/`noticeTick` (`:779`), so a notice prop left up
  is never auto-cleared by `noticeHolds`. And flock/open failure at
  `:766-768` is silent with 5 s retry forever — wrong
  `/data/system` permissions would kill typec/activity/dock/adb/
  write-buffer with zero log lines.
- **Small input/observability leaks.** `dockNoticeKey` (`:1064`): a
  swallowed press whose release never arrives (pad disconnect)
  leaves the code in `mDockNoticeSwallowUp`; the next genuine press
  passes but its release is eaten. `mKeyReplaying` presses return
  true without entering the set (`:1073`), so their releases leak
  through as release-without-press. `mtpResponderLook` (`:1345`):
  `refused` covers io-file refusal, but if `/proc/<pid>/task` itself
  is unreadable, `read=false, refused=false` and the responder
  counts as idle while connected — the exact unknown-counts case
  `:1338-1344` set out to avoid; `sRefusedPid` never resets on
  disconnect, suppressing the warning for a reused pid. The Linux
  responder pid itself is prop-supplied (`sys.thimsy.usb.responder`,
  range-checked, read-only use, consequence bounded to wrong
  keep-awake/`mtp_writing`) — only as trustworthy as the prop store,
  i.e. the known session-request surface; no kill/pin is done on
  that branch, which is the right call.
- **Write-buffer disk discovery follows symlinks from
  card-controlled names.** On Linux `writeBufferMounts()` enumerates
  every entry under `/storage` and `wbufFindDisks()` `stat()`s each
  (`:359`, follows links), accepting any directory on a block
  device. A symlink planted on the card, or by a PC over MTP,
  pointing at another mounted filesystem adds that device to the
  dirty-cap controller's inputs. Impact is bounded — cap values are
  range-checked on both sides — but a busy unrelated device can hold
  the cap scaled. `lstat`/mount-table membership would close it.

## Test coverage / false confidence

Nothing executes this TU. `nano/build/unit-closure.txt` links only
the pure helpers: `NanoUsbGuard_test` (42 tests), `NanoTypec_test`
(36), `NanoWriteBuffer{,Cap}_test` (22). Those are genuinely good
state-machine tests, but they prove the decisions given synthetic
inputs, not that this TU gathers inputs correctly, at the claimed
rates, or handles write failures — every finding above lives in the
untested glue. The Python tests are patch-text assertions
(`test_nano_units.py` UsbDockWiring, `test_dockghost52.py`,
`test_plug_wake.py`, `test_screen_timeout.py`, `test_text_fit.py`):
exact strings in the patch's added lines, proving the text shipped,
not reachability, ordering under failure, frequency or lifetime;
`test_mtp_ep0.py`/`test_mtp_host_keep.py` do not touch this TU.
Adjacent suites silently skip without javac/g++/device fonts/AOSP
tree. CI does host-compile the TU (core sources, compat shims) and
run the pure tests; there is no Soong/AOSP build, so firmware
semantics (`gammaos-net`, binder `checkService`, real
sysfs/property behaviour) are compile-checked only. Headless
scenarios compile the TU but have no MTP/typec/dock assertions.

## Checked and cleared

- Host/partner-supplied data (PD identity `id_header`, svid/vdo, UDC
  state): parsed into bounded enums/booleans; the power-role swap it
  can influence is gated (dt flag, PD contract, hub/AMA product
  type, once per plug-in, no computer on link, no network adb) and
  writes only constant tokens from the pure state machine. A
  malicious dock can at most trigger the designed once-per-plug
  negotiation.
- `storageLookPath`/stall file checks (`:447`): fd-link targets are
  kernel-resolved; the constructed lower path is only `stat()`ed,
  never written; `..`/`.`/`self` volume names rejected. Symlink
  race there yields at worst a wrong stall decision.
  `mtpHostFrozen`'s cgroup path is kernel-generated, read-only.
- Session gadget config rendering: product/serial/version pass
  through `confString` (strips quotes/`#`/controls, length-capped);
  serial is hashed; slot paths/names are compile-time constants;
  `volumes.json` drive paths must be under `/storage/` with no
  `..`; slot binds remount `nosuid,nodev,noexec` and honour
  read-only volumes, including undecided/declined/fs-error
  ownership. `umtprd` drops to nano with `no_new_privs`; FunctionFS
  and slot-root dirs are root-owned trusted dirs.
- Cable/DeviceRole gap handling, watchdog two-check hysteresis, and
  the stall/writing/activity pure logic are sound as far as this
  TU's use goes. No host-triggerable reset loop found; a PC flapping
  the link gets the debounced treatment.
- Bounded small reads throughout (`readSmallFile` 255 B,
  `readProcFile` caller-capped, meminfo 4 KiB); early-exit dir
  scans; activity-side host search gated 5 s/30 s; stall detail only
  when armed+quiet; write-buffer looks 100 ms only while writing.
  The mountinfo `POLLPRI` does not latch — verified experimentally
  in a mount namespace (poll itself clears the event), so no
  perpetual rescan there, assuming Android 5.4 `mnt_poll` behaves
  as mainline.
- Dock-notice arming (600 ms, screen-off re-arm, wake-press
  protection), close-swallow of the closing press's release,
  tap-to-close, `navRelease` on show. `typecStart`'s double call is
  same-thread today, so the plain bool is safe — but it becomes a
  race the moment finding 1's fix reads `mTypecLockFd` from the
  render thread; make ownership atomic then.
- Wakelocks are expiry-armed and re-armed, so a crash self-heals.
  `renderDockNotice` per-frame work is three short `measureText`
  calls; no quadratic behaviour in the TU itself beyond trivial
  dedupes. No reachable shell injection today (mode is a constant).

## Refactors, in leverage order

1. **One USB owner object, off `NanoMenu`**: a service with the
   flock, a stop/join, and a single thread owning
   cable/role/apply/watchdog/activity/dock/adb/write-buffer; the
   render thread keeps only dock-notice UI and a mode-request queue.
   This one move fixes findings 1, 2, 6, 7 and the stale-atomics
   reads. Splitting `dockNoticeTick` out of `usbModeTick` is the
   first step.
2. **Host health in the pure layer**: linked-no-endpoints grace in
   `usbguard::Watchdog`, `byEndpoints` required for apply success
   (finding 3) — unit-testable where the rest of usbguard already is.
3. **Cancellable, timed, demoted apply**: fork/exec with
   timeout/kill instead of `system()`, re-check role/online
   immediately before the mtp command, process cable edges during
   apply, exponential backoff/give-up for host-never-appears
   (finding 4).
4. **Delete or restore the mode contract** (finding 5): enum mode,
   no shell concatenation, remove the unreachable submenu/charge
   handler — or wire them to a real `usbModeProp` and a session
   `usb:transfer:off`.
5. **Split the TU along the seam `mtp_plan.md` §4.1 specifies**:
   shared = transfer watch, dock-notice UI, write-buffer loop;
   firmware-only = gadget apply, host find/pin, typec/swap/notice/
   dock/adb ticks. Removes finding 12's reliance on the jail mask
   and shrinks `[core]` by roughly half the file. Seam the typec
   lock path with it (finding 11).
6. **Coalesce polling**: one scan snapshot per USB-C tick shared by
   typec/notice/dock/adb; watchdog host check off the render thread
   (reuse `mtpActivityTick`'s result); cache port/supplies/DP state;
   fix the empty-port gate (findings 9, 10, and the polling tail).
7. **Success state follows checked writes** (pin, `mtpShowUse`,
   dpalt, notice) with retry next tick; pin re-assert + identity
   (name+start-time); reset `failTold` on success and back off
   `setCap` retries; `currentCap()` at most every few seconds
   (finding 8 and the write-buffer tail).
8. **Test the glue**: extract proc/sysfs readers behind an
   injectable root (fake `/proc`+`/sys` tree), fault-inject
   `property_set`/adj writes, and add one host test that runs
   `usbModeTick`/`mtpActivityTick`/`writeBufferLoop` iterations —
   that harness would have caught findings 2–4 and 8–10.

## Gaps

No device run. Unverified: `gammaos-net`/MtpService timing; how long
home+overlay actually coexist at the home screen (bounds findings
1/7 frequency, not existence); whether a USB plug wakes the SoC into
a path that ticks; ActivityManager adj-rewrite timing; process/fd/
thread counts and scan durations (estimated from syscall counts, not
timed on hardware); Android property ACLs for `sys.gammaos.nano.*`
(not in this tree — if a game/app uid can set `usb_applied`,
`typec`, `docknotice_up` or `mtp_active`, apply-suppression and
notice/panel spoofing follow); `gammaos-net` internals and
`/dev/usb-ffs/mtp/ep*` permissions; whether `.config` is visible to
MTP clients (finding 11 reachability by a casual PC user vs
deliberate malware); whether `/data/system/nano_typec.lock` is
creatable on the Linux image. Biggest open question, not in this
repo: upstream `umtprd` symlink behaviour — slot bind mounts confine
the root, but if uMTP follows symlinks inside a storage, a
pre-planted link on a card would let a connected PC read/write
nano-writable files outside the slot, chaining into the known
session-request surface. Needs a device/upstream-source check; not
asserted as a finding.
