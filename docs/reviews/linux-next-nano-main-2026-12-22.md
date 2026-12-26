# Adversarial review: `nano/main.cpp` (1,219 lines)

Reviewed at queue base `373eaef6`. The file is byte-identical at
current linux-next `975da983`, so every finding stands at tip.
PR #164 (`af0ddc04`, DraStic-wrapper removal, unmerged) deletes 958
of the 1,219 lines — the whole DraStic block (`:54-945` approx.:
patch, smoke/QR init, QR-test watcher, preload) and the
`auto_relaunch` branch — leaving a 269-line firmware entry point.
Findings in the deleted block are marked **moot-if-#164**; the rest
carry over verbatim. Review only, no fixes.

Dedupe: the main adversarial review and the NanoMenu / NanoMenuOverlay
/ NanoMenuDrm / NanoMenuInput reviews (overlay/home prop protocol,
`drop_input`, DRM-master ownership in `readyToRun`) are cited, not
re-raised. Subjects read alongside: `NanoBootSequence.cpp`,
`nano/platform/linux/main_linux.cpp`, `NanoMenuUtils.h`
(`drasticNanoAvailable`, `qrResumeChainBlocked`),
`tools/nano-tree/tests/test_main_linux.py`.

## Architecture verdict

The seam is right and unusually well documented: this is the
*firmware* entry point only, Linux has `main_linux.cpp`, the shared
boot steps live in `nanoBootSequence()`, and a fingerprint test
forces the Linux mirror list to be re-reviewed when `main()` /
`firmwareBootSteps()` change. What breaks the pattern is what the
entry point accumulated: 78% of the file is not entry-point work at
all but the DraStic quick-resume subsystem — a binary patcher, a
synchronous in-home game launch, a property-driven debug watcher
and a library preload thread — all as file-static functions in
`main.cpp`, triplicating the cache-ROM scan (`:408-430`, `:464-483`,
`:580-605`, plus a fourth variant at `:862-879`) and re-deriving
state (ROM identity, memory budget, runner lifetime) that
`DrasticRunner` / `NanoMenu` also own. PR #164 is the correct
refactor and removes most of this review with it. The surviving
269 lines are guards and a DRM grab whose failure modes are
silent: every `property_set` result is ignored, `run()`'s status
is discarded, and the process parks in `joinThreadPool()` whether
or not a menu ever ran.

## High

1. **The QR-preview memory guard measures the wrong thing, in the
   one process that must not OOM** (`:486-518`, moot-if-#164). The
   guard exists because the home is `oom_score_adj -1000` +
   `mlockall`, so an over-large in-home preview kills
   `system_server` and re-fires every boot. But it caps only the
   ROM *file* size (`rst.st_size >> 20`): a `.zip`/`.7z`/`.rar`
   ROM — all accepted by every scanner in the file — is measured
   compressed, so a small archive of a 512 MB ROM passes a
   MemTotal/4 cap and expands in the unkillable home. The runner's
   own footprint (libdrastic's 62 MB BSS per `:727-728`, rasterizer
   pool, framebuffers) is not counted at all, so a ROM just under
   the cap plus overhead still OOMs. `stat` failure yields
   `romMb = 0` and passes. The cap prop is parsed with bare
   `strtol`: garbage (`"abc"`) becomes 0 = "no limit", a negative
   value also disables the guard (`capMb > 0` test), neither
   documented. The debug watcher (finding 2) has no guard at all.

2. **The QR-test watcher deletes runners the boot path says must
   never be deleted, and can run a second game in the home**
   (`:549-696`, moot-if-#164). `runDrasticInitIfNeeded` leaks the
   runner on init failure because drastic may already have spawned
   threads (`:532-538`); the watcher `delete`s on the same failure
   (`:618-621`) and after `shutdown()` sleeps a flat 50 ms before
   `delete` (`:629-635`) while its own comment admits a detached
   pixel-pull thread still holds the pointer — a timed UAF, not a
   quiescence handshake. The watcher is always armed when
   drastic-nano is present and is triggered by a `sys.*` property,
   starts a *second* runner alongside a boot-QR runner against the
   same cache/ROM/save files (comment at `:556-560` calls this
   "harmless but wastes memory"; two live DS sessions writing the
   same save/config is not harmless), and applies no memory guard,
   no QR-chain check and no ROM-identity check. A production
   property surface for running closed-source code in the home,
   for a debugging aid.

3. **Nothing notices if the menu thread never runs or dies**
   (`:1049-1052`, `:1212-1218`; survives #164). Both branches
   discard `nano->run(...)`'s status (`nanoBootSequence` discards
   it too) and park the main thread in
   `IPCThreadState::joinThreadPool()` forever. If the menu thread
   fails to start or `threadLoop` returns without the
   `stopProcess()` handoff, init sees a running service, no home
   or overlay ever paints, and nothing restarts it — the exact
   silent-wedge shape the stray-instance guard below works to
   avoid. `main_linux.cpp` at least `join()`s the menu and exits
   with a status the session can act on; the firmware main has no
   equivalent supervision. `setpriority` failure is likewise
   ignored (`:1048`).

## Medium-high

4. **Synchronous DraStic init blocks the home, with debug waits on
   the boot path** (`:213-545`, `:949-980`, moot-if-#164).
   `firmwareBootSteps()` runs patch → preload-thread → init →
   watcher → binder pool, and `nanoBootSequence` only creates the
   menu after it returns. The QR path can therefore delay first
   paint by the persist-props wait (up to 2 s, `:218-235`), the
   storage-mount poll (15 s, `:392-403`) and `DrasticRunner::init`
   itself; the smoke path adds service waits of 30–90 s each,
   `wait_media` up to 120 s sequential (`:289-294`), all before
   the home exists, gated only by a persist prop whose *any*
   non-`"0"` value activates it (`:243`). Binder's thread pool
   starts only after all of this (`:978-979`), so anything in the
   init path needing binder callbacks runs without them. The
   documented `wait_vendor` mode (`:260`) is not implemented and
   silently runs immediately.

5. **ROM identity is by first directory entry, or by basename, or
   not at all** (`:356-483`, moot-if-#164). The non-nano path
   previews the first `.nds`/`.zip`/`.7z`/`.rar` `readdir`
   returns — arbitrary order, no check against the QR descriptor,
   directories and symlinks accepted, hidden files included. The
   nano path's cache shortcut matches by basename only, so a stale
   cache holding a *different* game with the same filename
   previews (and runs) the wrong title, despite the comment
   claiming "this exact game's ROM" (`:362-383`); `base == ".."`
   or `"."` makes the "cached ROM" the cache directory itself and
   `access(R_OK)` passes. Worst, the storage-timeout fallback
   (`:405-445`) deliberately picks *any* ROM in the cache when the
   real one is unreachable — the wrong-game preview the basename
   match was added to prevent, reintroduced three screens later.
   The ROM-path file read (`:339-354`) truncates silently at
   4096 bytes, keeps embedded NULs into `assign` (later `c_str()`
   uses truncate), and strips trailing spaces but not tabs.

6. **SoC classification by substring decides who may touch DRM
   master** (`:1138-1156`; survives #164). `forceSf` and
   `isQualcomm` are `strstr` matches on `ro.board.platform`:
   Qualcomm codenames that contain none of
   `bengal/msm/sdm/sm*/lahaina/taro/kalama` (newer platform names
   are codenames, not `sm####`) fall through to the early
   `SET_MASTER` the comment says disrupts Qualcomm backlight
   (`:1123-1128`); conversely any platform string merely
   *containing* `ums`/`sc98`/`sc99`/`sharkl` gets the SF home.
   There is no table, no exact match, and no test — the
   fingerprint test pins the text, not the classification. The
   `persist.gammaos.nano.force_sf` override is read here despite
   the comment admitting persist props are not loaded this early
   (`:1136-1137`), so on the boot where it matters most it reads
   the default.

7. **Early DRM grab only ever tries `card0`, and "has CRTCs" is
   the only fitness check** (`:1157-1208`; survives #164). On a
   device where `card0` is the render node and KMS is `card1`,
   the grab is skipped entirely rather than trying the next card;
   on a card with CRTCs but no connected/enabled output, master
   is taken anyway and handed to `readyToRun` via the plain
   global `gEarlyDrmFd` (`:60`), whose ownership transfer is by
   convention (`NanoMenu.cpp` reads and clears it; the overlay
   and headless mains define their own). The 600 ms poll
   (`:1178-1184`) also conflates "node absent" with "open
   failing" (permissions/SELinux), reporting both as "card0 not
   found".

## Medium

8. **Guard protocol is check-then-act on properties, with every
   write unchecked** (`:1000-1121`; relaunch branch moot-if-#164,
   overlay/stray guards survive). Home and overlay each sample
   `app_launched`/`show_overlay` once and act; nothing makes the
   pair atomic, so interleavings the comments reason about
   sequentially (launch handoff racing a respawn) can still admit
   both or neither — the stale-flag recovery (`:1107-1120`) is
   itself a second sample of the same props. `property_set`
   results are ignored everywhere, including the relaunch branch
   clearing `auto_relaunch` *before* setting `drastic_nano.start`
   (`:1073-1077`): if the second write fails, the relaunch is
   consumed and lost with the game dead. The overlay's
   `skip_nano` check (`:1013-1021`) fails closed on an empty
   value, relying on the comment's claim that the service only
   starts after `boot_completed`; an earlier start exits 0 and,
   depending on the rc rule, may never be retried.

9. **Preload thread: `dlclose` does not promise unmapping, and the
   warm set is unbounded** (`:700-945`, moot-if-#164).
   `warmLib` `dlopen`s with `RTLD_GLOBAL` then `dlclose`s
   (`:745-756`), but global-scope libraries and their ~200
   transitive deps are exactly the ones linkers keep resident;
   the comment's RSS claim (`:720-733`) rests on behaviour the
   code cannot guarantee, and constructors/destructors of the
   whole media stack run inside the home either way. Only the
   OpenSLES warm is gated on `sDrasticEarlyInitDone`
   (`:926-938`); the four runtime-dep `dlopen`s and all file
   warming run immediately, competing for the linker lock and
   I/O with `readyToRun`'s EGL load — the contention the gate was
   built to avoid. `warmFile` reads whole files with no size
   budget (both drastic libs, `base.apk`, `base.vdex`, `base.odex`
   — `:893-921`), on a 1 GB device whose page cache it can evict
   as fast as it fills; the `/data/app` scan prefix-matches
   `com.dsemu.drastic` (also matching sibling package names),
   warms every match, and follows symlinks. Cache readiness is
   sampled once (`:782-791`): populate the cache after this
   thread runs and nothing is ever warmed. The ROM warm
   (`:862-879`) is `.nds`-only and case-sensitive, unlike every
   other scanner in the file, so archive/caps ROMs get no warm.

10. **Binary patch trusts a 4-byte match at a fixed offset in a
    symlinked path** (`:143-191`, moot-if-#164).
    `patchDrasticAudioInit` opens the cache path `O_RDWR` without
    `O_NOFOLLOW`, checks only the 4 bytes at `0x1d760`, and
    rewrites them — no file identity, size, hash or version check
    tying those bytes to the analysed build, so any library (or
    planted symlink target) with `sub sp, sp, #0xd0` at that
    offset is patched. `fsync`/`close` results are ignored, so
    the "sync before mmap" guarantee is asserted, not verified.
    The patch is also unconditional on sound configuration: the
    safety argument depends on `_SoundEnabled` being off, which
    this file never checks.

11. **No behavioural test coverage; the one test is a
    fingerprint.** `test_main_linux.py` hashes
    `firmwareBootSteps()`+`main()` and checks step ordering by
    substring — valuable as a mirror-review tripwire, but the
    SoC classification, stray/overlay guards, memory guard, ROM
    scanners and watcher have no unit or host test, and the TU is
    firmware-only so host builds never compile it. Every finding
    above is in code CI cannot execute.

## Medium-low / low

- Persist-props wait logs "ready after %d ms" even when it timed
  out unready (`:218-235`); trigger props are then read anyway.
- `waitForService` counts nominal 25 ms sleeps, not elapsed time,
  and never rechecks that the service stayed up (`:193-211`).
- Watcher `reset` handling can re-fire while the cleared prop
  propagates (`:641-645`); poll is 250 ms forever with no exit.
- `sDrasticEarlyInitDone` is stored even when drastic-nano is
  absent (`:975`); harmless today, but the flag's meaning is
  "boot steps ran", not what its name/comment claim.
- Comment drift: preload header still describes `dlopen`ing
  libdrastic (`:703-718`) where the code reads files;
  `fadviseWillneed` alias (`:858`) and the redundant inner
  `if (cacheReady)` (`:860`) are leftovers; `wait_vendor`
  documented, unimplemented (finding 4).
- `--overlay` is accepted anywhere in argv and unknown arguments
  are ignored (`:994-997`); a mistyped service definition fails
  as a stray home, not as a usage error.
- Exceptions from `new DrasticRunner` / `std::thread` creation
  are uncaught on the boot path (moot-if-#164).

## Checked / cleared

- Platform installed before any thread or guard (`:984`), matching
  the Linux main and pinned by test.
- Overlay branch never grabs DRM master and never writes
  `drm_active` (`:1000-1053`), with the reasoning recorded.
- Patch refuses to write when the original bytes don't match, and
  is idempotent (`:162-178`).
- QR-chain loop guard is consulted before the boot preview
  (`:248`) and disarms persistently.
- Early-grab poll is bounded and render-only nodes are detected
  before `SET_MASTER` (`:1178-1201`).
- `gEarlyDrmFd` write happens-before menu-thread creation on the
  home path.

## Refactors, in leverage order

1. Land PR #164: it deletes findings 1, 2, 4, 5, 9, 10 and most
   of 11 outright, and shrinks the file to the entry point it
   claims to be.
2. Supervise the menu thread in the firmware main as
   `main_linux.cpp` does: check `run()`'s status, join the menu,
   exit non-zero so init restarts a wedged home/overlay instead
   of parking in `joinThreadPool()`.
3. Extract the surviving decisions (SoC classification, guard
   evaluation) into a host-testable unit with exact-match tables,
   shared with `main_linux.cpp` where the logic is common; keep
   the fingerprint test as the mirror tripwire.
4. Check `property_set` results on the guard/handoff paths, and
   order writes so a failed second write cannot consume a
   one-shot request.
5. Probe DRM cards by capability (iterate `/dev/dri/card*`,
   require CRTCs + a connected connector) instead of assuming
   `card0`, and pass the fd through the platform seam rather than
   a convention-owned global.

## Gaps

Static review only: no firmware build, no device run, no
property-race or OOM reproduction; interleavings and linker
behaviour by analysis. Dedupe by prior report text. Line numbers
are at queue base `373eaef6`.
