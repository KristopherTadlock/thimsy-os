# Adversarial review: `linux/src/thimsy-session/tests/e2e/test_e2e.py` (2,514 lines)

Reviewed 2026-12-22 at queue base `373eaef6`. Current linux-next
`8fabee35` changes the file +47/−8 (a `logs()` wait helper, a
`ScreenOffDoesNotOutliveNano` class, four log-assert conversions) and
production USB/Session code; no finding below is fixed by that delta —
the `logs()` conversions in fact confirm finding M3's class was real.
PR #164 (`remove/drastic-runner`, `af0ddc04`) does not touch the file.
Review only; no fixes. Deduped against PR #160: the file-by-file ledger
recorded 0 findings for this file; the unauthenticated
`sys.thimsy.session.request` critical and generic silent-skip findings
are not repeated, only concrete new instances.

Method: full read in four slices against production `Session.cpp`,
`core/`, `modules/`, unit suites (gaps already unit-covered are not
counted), Makefile/`tests/run.sh`/CI invocation. No code executed.

## Architecture verdict

The right shape, unusually thorough: the real ASan/UBSan binary runs
against a fake root (sysfs/dev/run/etc trees, GPT/exFAT/FAT32/ext4
images, FIFOs for input/uevents, logging tool stubs), ~41 classes,
exact argv assertions where present, a `sync()` double-barrier and
`uevent_barrier()` for negative assertions, wired into CI via
`host-tests.yml` → `tests/run.sh cxx` → `make check` → `make e2e`.
Weaknesses are at the seams: harness teardown/barrier soundness,
async-child log assertions the harness itself warns against, and
whole security-sensitive modules/verbs with no e2e wiring proof.

## High

1. **Teardown can SIGKILL the test runner's process group**
   (`:402-407`). Missing/empty `padd.pid` → `int("" or "0")` → 0 →
   `os.kill(0, SIGKILL)` signals the caller's group (python, timeout,
   make), masking the real failure as a killed CI job. The pid is
   never identity-checked, so a stale/reused pid is killed instead of
   padd; same pattern at `:709-710`. Guard `pid > 1`, verify identity.

2. **Security-sensitive modules have zero e2e coverage.** Of 30
   production modules, 19 are exercised here and `Launch` only in
   sibling `launch_e2e.py`. No e2e at all: `Accel, Debug, DualScreen,
   PadShell, PlugWake, Radios, ShaderCompile, ShaderPreload, Sounds,
   WriteBuffer`. The dangerous subset — `Debug` (`debug:set-password`
   piped to `thimsy-ssh-passwd` as root, SSH lifecycle), `PadShell`
   (user shell command, privilege drop is the point), `Radios` (root
   net scripts), `ShaderCompile` (cgroup limits), `WriteBuffer`
   (root `/proc/sys/vm/dirty_*` writes) — has unit tests but nothing
   proving declare→verb→spawn→privilege-drop wiring in the real
   binary, exactly where a regression re-opens the PR #160 hole class.

3. **Verb coverage gaps.** Built-ins directly exercised: `brightness,
   eject, quit-game, restart-nano, volume`. Never sent as verbs:
   `sleep, poweroff, reboot, scrape` (keys/`sys.powerctl` only), and
   `take-ownership:<id>` / `keep-read-only:<id>` never sent at all
   (the `KeepReadOnlyIs*` classes test the on-disk list, not the verb
   that writes it). Module verbs never sent: `debug:, dual-main:,
   next, pad-shell, wifi:, bt:, shaderc`.

## Medium-high

4. **Respawn orphan-kill unproven** (`:765-797`). Both orphans are
   TERM-responsive sleeps with expected argv0 substrings. Deleting the
   `cmdline` identity check (reused PID → whole group killed as root),
   deleting SIGKILL escalation, killing pid-not-group, or moving kills
   after Nano spawn/coldplug all pass. No innocent-process negative
   case, no TERM-ignoring orphan, no child in the orphan's group.

5. **`sync()` barrier proof is unsound** (`:476-492`). Production
   runs `tick()` *before* the epoll batch (`Session.cpp:2279-2298`),
   so an event handled in the second barrier's batch that schedules a
   restart spawns only on the next tick, after `sync()` returns;
   epoll fd order is also unguaranteed. Negative assertions built on
   it can pass before the event under test is processed.

## Medium

6. **Async-child `ran()` assertions race** despite the harness's own
   warning (`:462-468`): `commands.log` is written by spawned fake
   tools, yet absence/exact-count assertions read it with no barrier —
   USB responder (`:1447,1451,1471,1680`), `reboot:safe` (`:1726`),
   perf hook (`:1804`), Fn+Volume amixer (`:1953`, whose late line can
   then satisfy `:1955-1956`), BT agent `bluetoothctl` (`:2133`, the
   exact agent-vs-session fight the test exists to exclude), Boot
   poweroff/env/amixer/padd (`:523-526,639-656,708-717`, where a late
   spurious poweroff satisfies `test_12`'s cumulative wait), charge
   settle counts (`:2256,2442,2489`). Assert on session-log spawn
   lines or prove child-log quiescence; `sync()` alone does not.

7. **Teardown/setUp leaks and unchecked death** (`:379-415`). Session
   exit status ignored; SIGTERM-ignoring session killed after 30 s
   with no failure; crash after last assertion passes. `setUpClass`
   raising after `Popen` leaks session/tmpdir (unittest skips
   `tearDownClass`); sanitizer raise precedes `tmp.cleanup()`; only
   padd is killed, so Nano/sharefs/Syncthing/charge `sleep 1000`
   children orphan ~16 min each across ~41 classes.

8. **Deferred fallback masks broken first-frame** (`:534-542`).
   `wait_for` allows 30 s and production runs deferred services at
   30 s anyway (`Supervisor.h:61`); if `first_frame` handling breaks,
   rcD still runs via fallback and the test passes, slowly. The test
   never distinguishes the two paths.

9. **Fake-hw overclaim** (`:509-521`). "Nano starts in its jail"
   asserts only plan files: `--fake-hw` skips `applyJail`/
   `dropToUser`, mount syscalls, run-dir ownership, node policy,
   wpa liveness; keys/uevents are text FIFOs, suspend is an instant
   regular-file write. Mutations in real jail/namespace/uid/mount/
   netlink/evdev paths pass this suite.

10. **Host environment/PATH leak** (`:384-387`). `env=dict(os.environ)`
    inherited wholesale by spawns; missing tooldir tools fall back to
    bare-name `execvp` PATH, so a renamed/new tool call can run the
    host's `poweroff`/`mount`/`sync` instead of a stub; inherited
    `THIMSY_AUDIO_ROUTE`/proxy vars can mask missing session values.

11. **Stale `padd.pid` adoption untested, no identity check**
    (`:755-814`). `Session::init` adopts any live pid in `padd.pid`
    unlike Nano/fsck/btaudio; PID reuse → padd never starts, input
    dead, wrong process pidfd-watched. Neither adoption nor reuse is
    exercised.

12. **Late eMMC staggered appearance untested** (`:742-752`). All
    nodes restored before one uevent; a "restart only once" latch
    passes, yet disk-first/partition-later is the realistic order and
    would leave userdata unmasked with no second restart. The
    `nano_starts()==2` negative also races (barrier doesn't wait for
    reap+tick respawn).

13. **Adopted-drive fixture can't catch ownership loss** (`:775-805`).
    Adopted drive is vfat (ownership always `None`); ext4 is at
    `/storage`, not `/storage/<id>`. Always-`None` adoption or reading
    `/proc/mounts` instead of mountinfo passes; volume assertions
    check only `state`.

14. **Deferred-done branches untested** (`:801-868`). No
    `deferred_done=1`-without-breadcrumb fixture (deleting that branch
    passes; key regresses to `"0"` up to 300 s); no queued uevent
    announcement, so deleting `drainUevents()` passes and Nano could
    seed before the games-drive announcement.

15. **Game-pid identity/quit escalation happy-path only**
    (`:899-971`). Genuine TERM-responsive child; skipping uid/self/
    padd/Nano validation in `gamePid` wiring passes (stale pid naming
    padd → Nano held forever, `quit-game` SIGTERMs padd's group).
    TERM-ignoring game never tried; real SIGKILL delivery unproven.

16. **ModuleRegistry vacuous + racy** (`:1709-1726`). Verb lines are
    written after the waited-for `modules:` line, so `claimed` can be
    incomplete — a missing `reboot:safe` makes the test send it and
    get `ok` plus a reboot. Sorted-names assertion passes if a module
    drops from the build; exact env assertion only runs in the
    never-taken `none` branch; unclaimed-verb branch silently skipped
    whenever SafeMode is present (always).

17. **Charge restart masking + `charge.exit` race** (`:2447-2490`).
    Test_02 never asserts `nano_starts()==1` or rcD count, so the
    queued-restart failure test_01's comment claims to exclude passes.
    `charge.exit` is written non-atomically while the fake polls every
    50 ms: existing-but-empty → `exit ""` → exit 2 → boot path, so
    test_02 can pass for the wrong reason. Charge argv
    (`--rotation`/`--power-key`) never checked (`:2462,2489`).

18. **Negative assertions without barriers / sentinel masking**
    (`:171-176,427-428` and slice instances `:2232,2273,2298,2395-2397,
    2412,2486,2490`). `Root.read` returns `""` for missing files, so
    `prop(...) == ""` cannot distinguish cleared from never-published;
    several "nothing happened" reads are point-in-time, violating the
    file's own doctrine. `len(cifs)==1` (`:2204`) both races the
    fallback child and can flake on the 5 s retry.

19. **Update test proves less than claimed** (`:2415-2442`).
    `update:/etc/passwd` → `failed:nofile` conflates path policy with
    nonexistence; `/storage/../etc/...` and symlink escape untested.
    Never waits for tool exit/session processing, so a later
    `failed:crashed` overwrite is missed; apply-crash, concurrent
    apply, valid-path form, trial-boot commit, second `first_frame`
    all untested.

20. **Daemon death not proven; share kinds missing**
    (`:2170-2413`). Syncthing restart doesn't assert first daemon
    died; WebDAV off doesn't assert sharefs exited; supervision
    backoff/takeover/timeout paths have no e2e. FTP/FTPS and NFS have
    no e2e despite different argv; SMB positive 2.1 fallback,
    hostile names, password metacharacters untested; password-leak
    checks scan only `commands.log`, not session/shares logs or hex.

## Medium-low / low

- Crash-exit media/app-state clearing untested; both Nano stubs exit
  0, `app_drawn` never preset (`:899-1008`).
- Audio `sound` uevent through Session filter untested; only `drm`
  sent while log says "drm or sound" (`:1125-1157`). BT forwarder
  check period unbounded (5 s→25 s passes) (`:1179-1195`). Docked
  plug/unplug during a real game not integrated (`:1198-1264`).
  Doze ending on power/undock not integrated (`:1267-1305`).
  Two-backlight already-off/one-panel-failure untested; only 50%
  requested (`:1308-1339`). LED batched persist writes mask missing
  watches; `leds:refresh` result unasserted (`:1379-1400`).
- Immediate asserts on later-written values (USB state, safe-mode
  clear, hostname/battery log lines) — load flakes (`:1462-1465,
  1603-1605,1854-1855,1872-1874,1898-1902`).
- Vacuous/sentinel assertions: KeepReadOnlyIsAFile proves no refusal
  logged, not the kept-read-only effect (`:1542-1543`); Fan auto
  preset equals expected (`:1795,1842`); hostname `!= ""` (`:1852`);
  cumulative `D40time start` wait (`:1832-1833`); USB serial regex
  only, rotation never reconnected, conf slot flags unchecked
  (`:1444-1500`).
- UsbAdopt enshrines substring pid identification, no impostor case;
  adoption kills that pid's group on unplug (`:1663`).
- Order-coupled shared-session classes not runnable singly
  (`BluetoothAcrossASleep.test_2`, `SessionPower`, `SystemModules`);
  `_barrier_seq` shared global; future `NetworkShares` test would
  silently run twice via `WebdavShare` inheritance.
- `wait_for` doesn't retry predicate exceptions (partial-file
  `int()`/`json.loads` raise immediately); fixed 30 s bound
  (`:342-356`).
- Fake tools flatten argv (`$*`), drop empty args, newline in an
  argument forges log lines, always exit 0 — error paths unexercised
  (`:124-126`).

## Refactors, leverage order

1. Fix teardown pid guard/identity + exit-status assertion + cleanup
   in `finally`; scrub env, pin PATH to tooldir.
2. Make negative/count assertions read session-log spawn lines (or a
   child-quiescence barrier); fix `sync()` proof (tick-aware).
3. E2E for Debug/PadShell/Radios/WriteBuffer wiring and the unsent
   verbs (`take-ownership`, `keep-read-only`, `debug:`, `pad-shell`,
   `wifi:`/`bt:`) — the privilege-boundary surface.
4. Orphan/padd/game pid identity negative cases; TERM-ignoring
   orphans/games; staggered late-eMMC.
5. Distinguish first-frame from deferred fallback (assert elapsed or
   log reason); atomic `charge.exit`; exact charge argv.

## Checked and cleared

Invocation/CI wiring (SkipTest unreachable via make/CI; direct python
run is the known generic silent-skip); synchronous mount/hook/D30net
exact-list assertions; `test_09b` non-vacuous; capability bitmaps,
persist lock protocol, atomic `volumes.json`, GPT CRCs; launch-loop
back-off lower bounds; Jack/MultiVolume/BtSleep-test_1 ordering;
Clock/Perf/Swap waiter-based answers; NanoLog remake wiring; USB
eject ordering via `rindex`; exact argv where present (SMB options,
sharefs fd/TLS, Syncthing argv/env/0700); Syncthing home-symlink
refusal; WebDAV password-on-fd ordering; ChargeBoot/ChargeUnplugged
`sync()` negatives. Unit-covered gaps (audio rules, display, LED
effects, jail plan, stamp math, factory-reset/safe-mode guards) not
counted.

## Gaps

No code executed in this review, no device run; dedupe by report
text; current-linux-next delta assessed by diff, not re-read in full.
