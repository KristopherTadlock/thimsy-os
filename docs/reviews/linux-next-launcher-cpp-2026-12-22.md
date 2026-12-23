# Adversarial review: `nano/platform/linux/Launcher.cpp`

Queue base `373eaef6` (1,695 lines). Current `linux-next` `6a4f8450`
changes the file +153/−97 (RetroArch auto-state preservation,
`launch_next_kind`, a `launch_game_core` fallback, locale parsing
moved to shared `NanoLocaleCode.h`, and the switch wait moved to
`SysSeams.h`'s `requestAndWait` with the same 5 s cap); none of the
findings below is fixed there, though finding 3's answer-matching
mechanism now lives in SysSeams. PR #164 (`af0ddc04`,
remove/drastic-runner) changes only a comment. Review only; no fixes.

Dedupe: the unauthenticated-props critical (any game writing
`sys.thimsy.session.request`/`done` and friends) is already filed;
findings 3–4 are extensions where this file makes the payload
durable or the answer fakeable. The `launcher_test.cpp` review's
switch-answer/browser-launch-never-run and
refused-launch-eats-Quick-Resume-one-shot are not re-raised as test
findings; finding 6 is the production side of the latter. Session-side
launch findings are in the `Launch.cpp` review.

Method: read the TU end to end plus `Launcher.h`, the firmware and
Fake launchers, `launcher_test.cpp`'s fixture, and the definition
parser's argv validation. No repo code executed (a local fetch
tripped an execution-risk check; reading was plain text).

## Architecture verdict

The seam placement is right — Linux-only TU behind the
`NanoPlatform` launcher class, shared code reaches it only through
the OverlayLaunch seam — but inside, one TU holds at least seven
responsibilities (handshake commit/request, definition→plan, game
env/locale/facts, RetroArch append/autoconfig/rotation files,
launch.json/parked, running-emulator detection, queue/fork/hand-off/
switch), and `Launcher.h` exports ~30 free functions, most with no
production caller: the header is a test surface. The recurring
defect classes are the neighbours': state consumed or mutated
before the launch is accepted, one-way transitions with no
generation or deadline, and predictable temp names in a
group-writable run directory. The resident/fork contract is facade
in production (HandOff is the only prod path) yet is the test
fixture's default, so most integration coverage exercises the dead
path.

## High

### 1. Predictable-temp symlink/FIFO write in group-writable `/run/thimsy`

`writeFileAtomic` (`:177-233`) opens `path + ".tmp"` with
`O_CREAT|O_TRUNC`, no `O_EXCL`/`O_NOFOLLOW`/`O_NONBLOCK`, retaining
an existing file's mode; `makeDirs` accepts `EEXIST` and follows
symlinks (final `stat` follows too). It writes `launch.json`
(`:615`, `:740`), `ra-append.cfg` (`:732`) and the autoconfig
marker (`:1461`) under `/run/thimsy`, which is `root:nano 1775`
with games at uid/gid 1000 = group `nano`. A game pre-plants
`launch.json.tmp` as a symlink to a Nano-writable file and the next
launch truncates/overwrites it as unjailed Nano, content partly
attacker-influenced (rom path, env, browser URL); as a FIFO it
hangs the launch on open; as a world-writable file the renamed
`launch.json` stays tamperable before the session reads it.
Pre-planting `launch.json` itself game-owned DoSes every launch
(sticky dir: Nano cannot rename over it). Concurrent writers share
the temp name and can interleave. Fix: private `0700` subdir,
unique `O_EXCL|O_NOFOLLOW` temp, `fchmod`, verify dir owner/mode,
fsync file+dir — or use the existing libthimsy atomic writer.

### 2. Launch state machine is not atomic across queue/prepare/start

`startQueued`/`startAndLeave`/`switchFromHandshake` (`:487-626`)
remove `queued_` and prepare outside `mu_`; another `launch()` can
then queue, and a second start can overwrite `pid_`, leaking the
first child from `pollChild`/`requestChildQuit` and overwriting the
game pid. A failed first start clears `requested_` and calls
`clearHandshake()` (`:848-855`), clobbering the second launch's
handshake while its plan remains queued. Concurrent switches can
both write `launch.json` and send `next`; switch vs leave race for
`queued_`, and the loser `stageClose()`s while the winner starts
the new game (`:606-613`). Fix: explicit Preparing/Starting state
or generation token; refuse/serialize while one is in flight;
generation-scoped handshake clearing.

### 3. Switch failure/timeout kills the current game and leaves a replayable `launch.json`

Any switch failure — including "already queued/running" from a
duplicate attempt — calls `stageClose()` when `!parkOld`
(`:589-628`), closing the running game unsaved even though nothing
was wrong with it. The 5 s wait (`requestNextAndWait:771-843`; at
tip, SysSeams `requestAndWait(verb, 5000)`) is ambiguous: the
session may still spawn the next game after Nano sends `close`,
racing close against the new spawn, or close the old game despite
the pending `next`. `launch.json` was already written (`:615`)
and is never deleted/restored on failure, so a later stray
`launch`/`next` verb replays the refused switch — this file makes
the filed unauthenticated-request critical's payload durable.
`stageClose`'s result is ignored. Relatedly, the answer is
fakeable at base: seq is predictable and the wait polls
`sys.thimsy.session.done` directly (`:824`), so a game can
pre-write `"<next-seq>:ok"` (success before anything spawns) or
`"<next-seq>:error:x"` (Nano closes the running game). Fix: only
`stageClose` on failures after the session accepted `next`; treat
timeout as unknown-state, don't close; unlink/restore `launch.json`
on failure; authenticated answer channel or unguessable nonce.

### 4. Fork mode runs the game with Nano's full privilege and environment

`childExec`/`startChild` (`:393-417`, `:858-902`): no uid/gid
drop, no capability/`no_new_privs`/umask/rlimit reset, `setsid()`
failure ignored, fd closing caps at 65536 (`closeLimit:420-424`)
so higher fds leak into the game, and the environment is Nano's
whole `environ` minus replaced keys (`gameEnvironment:1037-1050`)
— HOME, tokens, `THIMSY_*`, socket paths if present. The only gate
is `THIMSY_LAUNCH_FORK=1` in Nano's env at `create()` (`:1619-1627`).
If that env reaches production (session env/config mistake), an
untrusted game runs unjailed with Nano's groups instead of the
stage jail. The parent also treats any pipe result other than
exactly four bytes as exec success (partial reads, non-EINTR read
errors), and reads the pipe under `mu_` with no timeout: a stopped
child wedges Nano with the panel released and no poll/quit. Fix:
compile the fork path out of production images, or drop to the
game uid/jail + env allowlist + `close_range()`; exact-read with
timeout outside `mu_`.

### 5. Hand-off is fire-and-forget with no acknowledgement

`handOff` (`:738-761`) writes `launch.json`, reads `parked.json`,
and sends the verb via a `void` `sessionRequest`; a failed
property write or a session rejection (e.g. stale parked `n` in
`launch:resume:<n>`, the parked list having changed since the read)
is invisible, yet Nano exits and `app_launched=1` was already set
(`launchFromHandshake:1633-1656`). Result: no game, stale "game in
front" state until the session happens to clear it. Fix: wait for
`done` like the switch path, or have the session clear
`app_launched` on rejection.

## Medium-high

### 6. One-shot Quick Resume state consumed before validation

`launch()` calls `contextNow()` (`:686-710`) before the
already-running/already-queued checks and `planFor`: the resume
one-shot (`sys.thimsy.launch.resume`) is read-and-cleared and
`persist.thimsy.qr.closed` erased for a launch that may be refused,
duplicated, or lose a race — the real launch that follows doesn't
auto-load and the graceful-close record is gone. Fix: peek in
`contextNow`, consume once the plan is queued, under the state
lock/generation.

### 7. Stale `written_` recovery resurrects old ROMs; commits interleave

`written_` (`:446-481`) has no generation/expiry; `clearHandshake`
erases only app/intent/core/rom — `launch_system`/`launch_game`
entries and props persist forever, and matching is mere equality
with the stored value (for >91-byte values the store refuses, that
is simply the previous value). Trigger: standalone game launch,
then an app-only commit with no RomPath/Game clear: `rom` empty +
package non-empty ⇒ `rom = launch_game` (`requestFrom:247-261`)
⇒ recovered full path of the previous game, and `pickEntry` takes
a content entry instead of the `app` entry. `commit()` also has no
whole-tuple serialization: concurrent commits interleave writes,
`note()` can record another writer's stored value, a trigger
mid-tuple launches before later writes, and `clearHandshake`'s
per-key locking lets an interleaved commit have its new keys
cleared. `tCommitting` is not RAII and the `inCommit` gate is
thread identity only — any observer on the committing thread
during a `property_set` passes. Fix: scope `written_` to one
commit generation; serialize commits; RAII guard + one-shot token.

### 8. ROM path is an unvalidated sole argv element (option injection)

Shipped templates put `{file.path}` bare last (retroarch, flycast,
ppsspp, joey64, portmaster); `planFor` (`:1167-1195`) does no
absolute-path, existence, or leading-`-` check on `request.rom`,
and an `acceptsContent` mismatch only logs (`:500-509`). A
relative rom beginning with `-` (playlist/card filename, or a
prop-written switch request) is parsed as an emulator option —
e.g. RetroArch `--appendconfig=<attacker cfg>` after the
legitimate ones. Fix: require absolute rom paths (or `--` where
supported) and refuse a leading `-`. (`{file.content}` already
does this right: `O_NOFOLLOW|O_NONBLOCK`, regular-file only,
charset-validated, leading `-` refused.)

### 9. Browser intent file: stale-URL replay, unbounded/FIFO reads under `mu_`

`browserUrl` (`:1075-1107`) gates only on `intent == "file"`;
nothing binds `/data/system/nano_launch_intent.txt` to this commit,
so a failed/stale write reopens the previous URL. Last `-d` wins;
space-splitting truncates URLs with spaces while tab-delimited
spaces pass; scheme match is case-sensitive (`HTTPS://` refused)
yet `http://` with no host passes; `about:` is unrestricted
(`about:config`-class pages in Cog/WebKit); the 16 KiB cutoff and
read errors are indistinguishable from EOF, so a partial URL can
open. `fopen` has no `O_NONBLOCK`/regular-file check and `planFor`
runs under `mu_`, so a FIFO intent file wedges the launcher
(including `pollChild`/`requestChildQuit`) forever. Same pattern
in `orientTokenFor` (`:1388-1405`), run in `prepareRun` for every
launch: env-named file read blocking to EOF — FIFO hang, huge-file
OOM, partial read parsed as authoritative. Fix: bounded
regular-file reader (`O_NONBLOCK|O_NOFOLLOW` + fstat + cap) for
both, freshness token for the intent, `about:blank` only.

### 10. `prepareRun` mutates shared state before acceptance, under a running/parked game

Switch/park overwrites the single `ra-append.cfg`, unlinks/relinks
the padd autoconfig profile, and rewrites the target emulator's
rotation config (`:713-735`, `:1444-1470`) before `next` is
answered; on failure/timeout the running or parked instance's
files changed under it, and its exit-time config save can clobber
the rotation. `gameFactsNow` (`:916-955`) is a non-atomic prop
snapshot — docking/pad/display changes mid-read produce a mixed
launch (wrong connector, rotation, joypad indexes). Fix:
per-launch filenames, apply after acceptance, snapshot with
generation/re-read validation.

### 11. `prepareAutoconfig` marks incomplete work done, trusts a pre-existing tree

If the shipped dir is missing or `opendir`/symlinks fail, the
`.thimsy-linked` marker is still written (`:1444-1470`) and
profiles are never retried that boot; a pre-planted marker
suppresses linking permanently (until tmpfs clears); `EEXIST`
counts as "linked" even for a regular file, directory, or attacker
symlink to an attacker `.cfg` RetroArch then parses; a symlinked
`ra-autoconfig/udev` redirects the padd profile's unlink+symlink
into another directory. The padd relink also leaves a
missing-profile window and fails if a directory was planted. Fix:
marker only after verifying the shipped set and link targets;
atomic padd-link replacement.

## Medium

- **Handshake logic exists three times and has diverged.**
  Commit loop: firmware `Launcher.cpp:81-95`, Linux `:446-469`,
  Fake `FakeLauncher.cpp:102-123` (identical `Written`/`note()`,
  `kClearedAtEnd`). `requestFrom` Linux `:247` falls back to
  `launch_game` only when `launch_app` is non-empty (pinned by
  `launcher_test.cpp:731`); Fake `:74` falls back unconditionally
  despite claiming "as Linux reads them" — host scenarios can
  launch a ROM Linux would not. Same shape: `retroarchFiles` raw
  `~/` expansion vs Fake identity; `kRetroarchPackage` respelled.
  This is shared logic in platform files; it belongs beside
  `NanoLaunchCommit.h` with platform hooks.
- **God TU + test-export header; 5 test binaries pay for it.**
  ~30 exported free functions, all but four with no production
  caller; 5 `std::function` test hooks in `Options`. Adding one
  dependency means hunting 5 targets across platform.mk + 4 mk.d
  fragments (sync54.mk is that scar); `emulators_test` links the
  TU for `coreName`, `buttonmappaths_test` for an `Options`
  default string — both pull in fork/exec, property observers,
  GamePause, ShellGate wraps.
- **Resident/fork facade is the fixture default.** Header admits
  `nanoExitsOnLaunch()` "nothing reads it"; in HandOff prod
  `childRunning`/`pollChild`/`requestChildQuit` can never fire;
  `startQueued` forks ignoring `Start::HandOff`. Fixture defaults
  `Start::Fork` (`launcher_test.cpp:225`), so most integration
  tests exercise the dead path; HandOff gets ~4 tests.
  `waitForChild`/`runQueued` are test-only exports whose comment
  still claims main_linux uses them.
- **Production-default wiring never exercised.** Fixture injects
  definitions, facts, cardRoot, sessionRequest, cap, dirs; so
  `contextNow`'s prod branches (platform-volumes cardRoot,
  `deviceFacts()`, `Cap::QuickResume`), real
  `controlkeys::sessionRequest`, real `sendStageVerb` never run;
  `linuxplatform_test` constructs the real platform but asserts
  only non-null/type/no-child. `definitionsRoot`, `home`,
  `stagePath` untested. A wrong default `runDir`/`retroarchConfig`
  would fail no test.
- **`Options` defaults duplicate retroarch.json unpinned**
  (`Launcher.h:143-145` vs `mods/emulators/retroarch.json`):
  planFor takes `{config}` from the definition while
  `retroarchFilesFor`/`emulatorIdFor`/`ButtonMapPaths` take
  Options — if the definition moves, launches pass one config
  while writers write another, silently. Locales have a pin test;
  this doesn't.
- **`planFor` can queue a launch that ignores the ROM or that the
  session must reject** (`:311-329`, `:1168-1231`): only-`app`-entry
  definitions return the app entry even for content; entries
  without `{file.*}` silently ignore `rom`; a droppable sole
  placeholder can expand to an empty argv element (`{file.stem}`
  of `/`), `{file.dir}` can yield a relative `cwd` — the session
  rejects both only after Nano exited. A preceding option is
  dropped only for `{core.path}`, so `--rom {file.path}` /
  `--url {url}` dangle when absent. Missing placeholders in
  env/cwd/rotation-file fail the whole launch instead of dropping
  (only `{file.*}` cwd, only with no ROM, is forgiven).
- **`parkedChoice` fail-open and spelling-sensitive**
  (`:738-760`, `:1472-1495`): `readSmallFile` silently truncates
  at 64 KiB and returns success on read errors; missing/
  unreadable/truncated/unparsable `parked.json` all become "launch
  another copy", duplicating a parked instance. Match is raw
  `plan.package`+rom only — `emu:<id>` vs Android package spelling
  misses, definition/entry uncompared — and an app launch with
  empty rom *resumes* any parked rom of that package instead of
  opening the app. No owner/mode check on a file in the
  group-writable run dir.
- **`runningEmulators` spoofable and incomplete**
  (`:1540-1586`): the definition prop overrides the exe check if
  the named pid merely exists (any live pid); RetroArch matches by
  basename anywhere; cmdline `argv[0]` fallback is forgeable via
  `exec -a`; only `launch[0]` per definition is checked, so
  second-entry/wrapper launches report "not running" and
  settings/BIOS writes proceed under a live emulator. Conversely,
  a known definition is ignored when `/proc` exe/cmdline is
  unreadable (another user's game), returning "no emulator"
  despite `sys.thimsy.game.definition` naming it.
- **Critical `property_set` failures ignored** (`:446-468`,
  `:686-716`, `:738-760`, `:845-855`, `:1633-1656`): commit,
  one-shot clearing, autosave, game pid, handshake clearing,
  `app_launched`. A failure can leave the resume flag armed for a
  second auto-load, `app_launched` unset so Nano's exit path
  waits, or stale handshake values other readers trust.
  `app_launched=1` is also set for refused launches; if the menu
  then doesn't end, the stale `1` suppresses idle sleep/ES-DE
  sweep/BIOS installs with nothing clearing it.
- **RetroArch append config corruption/staleness**
  (`:368-378`, `:1334-1377`): `cfgSafe` strips quotes/controls but
  not backslash — a pad name/path ending in `\` escapes the
  closing quote and swallows following keys. `system_directory`
  is omitted when unknown, so a value RetroArch saved into
  `retroarch.cfg` stays in force after card/definition changes,
  unlike the widget keys explicitly rewritten. Unchecked display
  props flow in too: `THIMSY_OUTPUT`/`launch.json` `output` is
  whatever the prop says.
- **World-readable launch artifacts, argv logged verbatim:**
  `writeFileAtomic` mode `0644` for `launch.json` (argv incl.
  browser URL with possible tokens, env, rom paths) and
  `ra-append.cfg`; queued/hand-off logs include full argv, so
  search queries/token URLs land in Nano's log. Fix: `0600`,
  redact URL query/fragment in logs.

## Medium-low / low

- `argvFor` (`:1276-1290`) is a divergent test-only facade: its
  hand-built PlanContext lacks the platform-volumes cardRoot
  fallback, quickResume/resumeLoad; tests pin argv through a path
  production never takes. Same: `gameEnvironment(base, sdlMappings)`
  overload + exported `padVariables`.
- Two core-name parsers (`launcher::coreName` permissive vs shared
  `nanoemudefs::coreFromPath` `[a-z0-9_]{1,64}`) and two argv
  expanders (`nanoemudefs::argvFor` has no prod caller; planFor
  reimplements, `{url}` rule in both).
- Switch re-spells handOff's `launch.json` write (`:615` vs
  `:740`); a future handOff change misses the switch path.
- Locale/accel edges at base: `zh_TW.UTF-8` misread as `zh_CN`
  (locale half fixed at tip by shared parser), `nn-NO` yields no
  locale, `es-419` → `es_ES`; `accelTurn` is `atoi` on an
  unvalidated prop (overflow-prone).
- Existence checks shallow and not rechecked at start:
  `access(X_OK)` accepts a directory as program, `R_OK` a
  directory as core; ROM/cwd never checked; program/core can
  vanish between queue and hand-off.
- Resident-child helpers: one `SIGTERM`, no escalation,
  `waitForChild` can wait forever, large `pollMs` overflows
  `usleep`; `pollChild` doesn't reacquire a released display.
- Respelled constants/helpers: `kGamePidKey` literal while
  `kGameDefinitionKey` aliases the protocol header;
  `getProp` ×6, `makeDirs` ×3 (differing modes), `writeFileAtomic`
  ×2 across platform/linux. `retroarchFilesFor` path edges
  (`/retroarch.cfg` → `//config`, relative config, `HOME=/`).

## Refactors, in leverage order

1. One launch state machine with generations: Preparing/Starting
   state, one-shot consumption and handshake clearing scoped to a
   generation, switch timeout = unknown (no blind close),
   `launch.json` invalidated on failure, hand-off acknowledged.
2. Private run subdir + the shared atomic writer everywhere
   (unique `O_EXCL` temp, `0600`); bounded regular-file reader for
   intent/orient/parked files.
3. Extract the shared handshake core (commit loop, note/Written,
   requestFrom, cleared keys) beside `NanoLaunchCommit.h`; delete
   the Fake divergence.
4. Split the TU by responsibility (plan, game-env/locale, RA
   files, launch.json/parked); move `coreName`/Options defaults
   out so emulators/buttonmappaths tests stop linking it; derive
   the test link set in platform.mk.
5. Quarantine the fork/resident facade (compile-gate out of prod,
   fixture default HandOff); pin Options defaults to
   retroarch.json; one prod-wiring test with default Options.

## Checked / cleared

- `argv[0]` validation lives in the definition parser (absolute,
  `/usr`/`/opt`/own-folder, no placeholder); no PATH/cwd exec, no
  shell anywhere in argv construction; templates stay single
  arguments.
- `{file.content}` via `readLaunchFileId`: `O_NOFOLLOW|O_NONBLOCK`,
  regular-file only, ID charset-validated, leading `-` refused.
- Browser URL reaches argv as one argument with a scheme
  allowlist (subject to finding 9); `coreName` basename-only, no
  traversal into `core.path`; droppable `{core.path}` pops its
  preceding option; `mergeVariables` lets Nano's pad/locale vars
  override definition env; env merging dedupes.
- Joypad indexes form a permutation; JSON serialization escapes
  controls; `parkedVerb`/`runningEmulatorsAt` numeric parsing has
  no verb/pid injection.
- Fork child resets signal dispositions/mask, CLOEXEC error pipe,
  parent reaps on reported exec failure; pid-reuse on
  `requestChildQuit` safe (zombie until `pollChild`).
- Seam discipline: shared code never includes linux/Launcher.h;
  OverlayLaunch fronts the switch; firmware launcher genuinely
  thin. Locale triple-list and launch.json fields pinned by
  `tools/nano-tree/tests/test_launch_nano.py`.
- Pure-function coverage strong where it exists (planFor entries,
  retroarchAppend, parkedChoice, launchJson, runningEmulatorsAt,
  prepareAutoconfig, posixLocale, commit ordering, long-ROM
  recovery); gaps are wiring/defaults, not the pure core.

## Gaps

Static review only: no device/host run, no code executed, no
crafted-card/props PoC; `/run/thimsy` mode and game uid/gid taken
from Session.cpp/init sources at the same commit, not hardware;
dedupe by prior report text. Tip delta read as a diff, not a
re-review of the new auto-state code.
