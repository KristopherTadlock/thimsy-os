# Adversarial review: `nano/platform/linux/tests/launcher_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,324 lines, 66 tests). Current
linux-next `8fabee35` adds 85 lines (locale script/region cases, a
turned-once widget test, a Joey64-library running-emulator test) and
fixes none of the findings below. PR #164 (`remove/drastic-runner`)
leaves the file byte-identical.

Deduped against PR #160: generic silent-skip / source-pin classes,
the parked-launch power-off findings (Session.cpp review), and the
launch-transaction findings (NanoMenuOverlay review) are cited, not
repeated. This file has no `GTEST_SKIP` and is genuinely wired:
`host-tests.yml` → `tests/run.sh cxx` → `platform.mk` links the real
`Launcher.cpp/ControlKeys.cpp/ShellGate.cpp` and fails on a missing
test summary. (Caveat: `platform.mk`'s loop does not parse a SKIPPED
count, so a future `GTEST_SKIP` here would pass uncounted.)

## Architecture verdict

One of the strongest suites in the tree: real forked children (sh
stand-ins), a scratch property store, exact argv/env/launch.json
assertions, and end-to-end commit→control-keys→child paths. The
weaknesses are at the seams the test hooks replace: where a hook
(`options.sessionRequest`, `options.stageVerb`, hand-built
`PlanContext`, hand-copied definitions) stands in for production,
the production branch behind it has zero coverage; and several
state-latch tests use identical or absent follow-ups, so latch
mutations pass.

## High

### 1. Switch answer path never runs
SetUp always sets `options.sessionRequest` (`:233`), so production
`requestNextAndWait` always takes its "test hook: no answer channel"
branch. The real seq/done-observer parsing, `error:` answer, 5 s
timeout, and stage-`close` on timeout/error are untested
(`:2222-2269`); `options.stageVerb` likewise bypasses real
`GamePause::sendStageVerb`. Only plan-refusal → `close` is covered.

### 2. Browser launch through the Launcher never runs
All URL tests (`:2127-2220`) call `planFor` with a hand-built
`PlanContext`. `Options` has no intent-file field and `contextNow()`
never sets `PlanContext::intentFile`, so production
`launch()/switch/handOff` for cog reads the default
`/data/system/nano_launch_intent.txt` and
`persist.gammaos.nano.search_engine` — neither exercised, and
untestable on host without writing `/data`. Search-engine coverage
is one value (`duckduckgo`); unknown/empty engine default unpinned.

## Medium-high

### 3. Refused/duplicate launch eats the Quick Resume one-shot
`launch()` calls `contextNow()` (clearing `kLaunchResumeKey` and
`kQrClosedKey`) before the already-queued/running checks and
`planFor`. The header contract says the resume flag is "read and
cleared by the launch it starts" (only qrClosed clears on refusal),
but a refused launch — or a duplicate trigger while one is queued —
consumes it, so the real resume launch gets
`savestate_auto_load=false`. The test (`:1734-1784`) asserts refused
clears qrClosed but never checks the resume flag on refusal, nor
resume-with-QR-off/cap-off. Stale `kLaunchAutosaveKey` after a
refused/non-RetroArch launch likewise unchecked.

## Medium

### 4. External trigger can poison the launch debounce
`fireLaunch()` records the debounce before `launchFromHandshake()`
refuses a non-commit trigger. Nano commits keys, another process
writes `do_launch=1` (refused), Nano commits its own identical
trigger within 3 s — debounced, never queued, `app_launched` never
set. The test (`:778-791`) never follows the external trigger with
Nano's own commit. Related: deleting debounce entirely also passes
(`:687,812`) — the second trigger just gets "already queued".

### 5. Sole `nano_retroarch` trigger never exercised end-to-end
Every `retroarch("1")` is the duplicate second trigger or plain
RetroArch after keys cleared; `RequestFromTheHandshake` only parses
a fabricated request. Ignoring/misrouting that trigger row, or
treating it as plain RetroArch regardless of core/ROM keys, passes.

### 6. `waitForChild(*l, 5)` is not a timeout
The argument is `pollMs`; production loops while `childRunning()`.
A `requestChildQuit()` no-op or a child ignoring SIGTERM hangs the
suite instead of failing (`:474,504,575,586,1743,2067`). Blocking
`waitpid(...,0)` at `:544-545,772,823` likewise, status unasserted.

### 7. Child argv boundaries and `argv[0]` unproven
The stand-in echoes `"$@"` (space-joined). No forked child receives
a space-containing ROM in an assertion distinguishing one argument
from several; `$0` never printed. Shell-splitting the ROM, dropping
an empty argument, or wrong/empty `argv[0]` passes child tests.

### 8. Release-before-exec check is racy
`childRanBeforeRelease` only checks marker absence at the instant
`releaseForChild()` is called (`:154-162,482`). Fork-then-release
passes if the child hasn't exec'd and written yet.

### 9. `prepareRun()` failure never reaches start/hand-off
`runDir` is always fresh/writable; append-config write always
succeeds. Ignoring `prepareRun()` failure and forking/handing off
with a missing/stale `--appendconfig` passes every test. Same for
hand-off/switch write failures, unwritable `runDir`, malformed or
oversize `parked.json` at hand-off (silent plain `launch`,
potentially double-starting a parked package), and
`writeFileAtomic`'s `.tmp` symlink-following (no `O_NOFOLLOW`).

### 10. Stale `launch_game` can resurrect the previous game
`requestFrom()` falls back to `launch_game` whenever ROM is empty
and package non-empty, regardless of intent; `clearHandshake()`
leaves `launch_game/launch_system` and their `written_` entries.
Unpinned: PPSSPP game ends, then app-only PPSSPP start with
ROM/core/intent cleared — request ROM becomes the old ISO and the
`"app"` entry is not taken. For a long path, `written_` resurrects
the full path though the stored value is `""`.

### 11. `releaseForChild()==false` success path missing
Only exec failure with `releaseOk=false` is tested (`:633-640`).
Production still forks (panel was not Nano's / already stopped —
the normal case). Failing the launch on false, or reacquiring
after a successful start, passes.

### 12. Fork-child descriptor/signal inheritance untested
Script checks argv/pgid/session only. Removing the close-fds loop
or signal-mask/disposition reset in `childExec()` passes while the
game inherits DRM/input/store descriptors or blocked SIGTERM.
(Test-switch fork path; session-started games are elsewhere.)

### 13. Leave paths don't assert no hand-off, argv, or status
`requests.empty()` is asserted for `startQueued` (`:486`), not for
`startAndLeave/leaveQueued`; `out` is never read there. Also
calling `handOff()` before forking in Fork mode — session starts a
second game — passes with `Started`, live pid, cleared handshake.

### 14. ASSERT inside lambda can false-pass
`launchOnce` (`:1740-1744`) is a void lambda; a failed
`launchNow`/`waitForChild` returns from the lambda only and the
test continues against the previous launch's append file/keys. The
cap-off iteration expects the same values the prior QR-off
iteration left, so a launch that never started passes. Same shape
in `LauncherParkedTest::handOff` and `parseDef`'s EXPECT.

### 15. launch.json contract only subset-checked
Never asserts `close_grace_ms`, `entry`, `exit_key`, `close_key`,
`rotation_mode`, `sdl_program`, `cwd`, wayland display, or
hook-omitted — all documented session/stage fields.
`dual_stack`+`dualMonitor` combination untested (production sets
both `output` and `dual_stack`; only `docked` suppresses it).
Browser marker is a substring search; non-browser absence never
asserted.

### 16. Fixtures hand-copied; shipped definitions never read
`retroarchDef` claims to mirror `mods/emulators/retroarch.json`;
cog/ppsspp/joey64 defs are invented strings, and `Options` paths
exactly equal the definition's, so using `Options` instead of the
plan in access checks passes. Drift in shipped definitions'
argv/env/close/rotation would not fail this file.

### 17. Package identity in alias loop unasserted
`:1034-1038` plans gold/id/`emu:` aliases but checks only
`plan.definition`. Normalizing `plan.package` to packages[0]
passes, while launch.json `package`, dual-stack match, and
orient-token lookup key on a package the request never named.

### 18. Config rotation only applies 270° and 0°
Fixture defines all four values; `applyRotationSettings` is called
only with 270/0. Dropping/swapping the 90/180 entries passes;
ScummVM launches unturned or wrongly turned on exactly the panels
the feature exists for.

### 19. Locale table check self-referential for most languages
Explicit expectations cover 10 languages; the rest are checked by
size/uniqueness/round-trip over `imageLocales()`, derived from the
same table. `{"ja","JP"}`→`{"ja","KR"}` passes; games get a locale
the image doesn't generate and fall back to C. Nothing ties the
table to locales.fragment / `kLocaleInfo`.

### 20. `acceptsContent` never sees uppercase extension or per-entry list
All paths lowercase, every entry's `extensions` empty. Removing
the `lower()` → a card's `Game.M3U` is rejected and the wrong disc
handed over, tests green. Ignoring `entry.extensions` likewise.

### 21. `{home}`/`{card}` expansion in argv/env never tested
Shipped `mupen64plus.json` launches with `--configdir {home}`.
Dropping the `home` var passes every test; Mupen64Plus then fails
with "no value for {home}". (Same shape: `{file.stem}`.)

### 22. Running-emulator symlink resolution untested
Production matches `realpath(program)`; shipped PPSSPP is
`/usr/bin/ppsspp` → `/usr/share/ppsspp/PPSSPPSDL`, so
`/proc/<pid>/exe` names the target. Deleting the realpath
comparison passes; running PPSSPP reported not running, settings
editable while it holds them. No near-miss names either
(`notretroarch`, `retroarch-backup`), so loosening basename
equality to prefix/suffix also passes.

### 23. Orient integration zero
Token table/auto/force unit-tested (`:2271-2324`), but no
launch.json/append/rotation-config ever produced with a token;
`prepareRun`'s app-launch classification (rom-empty standalone
resolves app rules) untested. Malformed/missing orient file,
unknown token/mode, invalid `accelTurn` (`"90abc"`→90 via bare
`atoi`) unpinned.

### 24. Fork env shallow
Checks cwd + 4 vars. Inherited-environ leakage (incl.
`THIMSY_LAUNCH_FORK`), def-env vs game-var precedence conflicts,
`SDL_GAMECONTROLLERCONFIG_FILE`/`LANGUAGE`/`LC_MESSAGES`,
cwd-nonexistent exec failure untested. Hand-off "no child" is
`usleep(50ms)` + absence — a negative-assertion race.

## Medium-low / low

- Static `ForwardingLauncher::to` dangles between tests
  (`:180-199,257-272`); also copied `Options::definitions` points
  at the test's `defs`. Any later test touching the installed
  launcher without `installPlatform()` is use-after-free.
- Concurrency single-threaded: thread-local `tCommitting`→global
  mutation, and a concurrent `launch()` during `prepareRun()`
  queueing a second launch that overwrites `pid_`, both pass.
- Commit test masks `launch_time` and several key mappings
  (launchedPkg/returnRecent/dropInput/handoffFired/pendingExit/
  retroarch); direct `property_set` replacing
  `setLaunchRomPath/setLaunchGame` passes the sequence but loses
  long-path/button-map files.
- State latches: second queued launch byte-identical (replacement
  passes); no relaunch after exec failure; failed-exec
  game-pid-alone tested only when already `""`; `requestFor`
  long-value recovery only for ROM.
- `gameEnvironment` duplicate base entries: removing only the
  first replaced variable passes; duplicate `=1` then precedes
  appended `=0` and `getenv` sees HIDAPI enabled.
- Entry fallback masked by fixture order `[any, gb]`; app-entry +
  named-system + no-rom unpinned. Trial `second="panel"` untested
  (dropping the guard forces rotation 0 + `THIMSY_OUTPUT=panel`
  on the turned panel). `retroarchFilesFor` ready-as-regular-file
  and `$HOME` precedence unpinned.
- Pads/append: `"-"` no-node player, duplicate nodes/twin pads,
  >8 players untested; `cfgSafe` escaping (quote/newline/control,
  trailing backslash) never tested; players 4-7 not asserted;
  `TheAppendConfig` doesn't set `plan.retroarch=true`.
- Autoconfig: no failure case; pre-existing regular file at a
  link path counts as linked and marker written (stale file wins
  all boot); marker-present-links-deleted, uppercase `.CFG`,
  subdir `*.cfg`, padd basename collision untested.
- Parked: `n` 0/negative/float (`2.9`→`resume:2`), newest invalid
  with older valid, definition mismatch, `parked_at` ignored
  (array-last-wins enshrined), >64 KiB truncation.
- URL: `http://` positive, uppercase `HTTPS://`, exact 8192/8193
  boundary, space-separated intent format, multiple `-d`, tab in
  URL silently truncating, `about:` any-page allowance.
- Test switch only `"1"/"0"/unset`; Auto never driven through
  `leaveQueued`. Whole-file zero-coverage Options:
  `definitionsRoot`, `provisionLock`, `stagePath`,
  `sessionRequestAndWait`, `options.home`.

## Refactors in leverage order

1. Make the hooks not short-circuit: an answer-channel fake for
   `requestNextAndWait` (seq/done/error/timeout) and an
   intent-file/search-engine seam in `Options`.
2. Assert the resume flag survives refusal/duplicate; pin
   `prepareRun`/hand-off write-failure results.
3. Read shipped `mods/emulators/*.json` in at least one plan test
   per shipped definition; separate `Options` paths from
   definition paths in the fixture.
4. Child stand-in prints `argc`, `argv[0]`, and each argument
   length-prefixed; bounded waits everywhere (`waitForChild` with
   a real deadline in tests).
5. Null `ForwardingLauncher::to` in TearDown; ASSERT-free helpers
   returning bool/`::testing::AssertionResult`.

## Checked and cleared

Exact commit write order (tested subset); `coreName` cases;
`argvFor` core/package/empty/unknown/no-definitions; queue-until-
menu-end; one queued/running refusal; child pgid/session; exit
status and SIGTERM-to-group incl. grandchild; game-pid set/clear;
ENOEXEC reacquire + handshake clear; missing program/core/package
refusals; long-ROM recovery; trigger-alone plain RetroArch;
immediate external-trigger refusal; `app_launched` set once;
RetroArch triple-turn prevention; hook/config rotation SDL
contract; config-rotation write safety (symlink refusal, lock
failure); app-entry selection; multi-disc playlist vs disc and
`.ldci` untouched; running-from-pid incl. malformed pids;
environment exact set/order, no `ALSA_CARD`; Dual Screen/trial
facts (aside from `second="panel"`); joypad ordering;
reserved-device malformed/quote-stripping; append widget
duplicate guard and rotation table; Quick Resume both-keys-always;
launch.json quoted-ROM round-trip and env precedence; hand-off
exact verb/no pid/handshake cleared; parked cross-entry pairing
and newest-wins; URL scheme/control/oversize refusal and
single-argv delivery; switch `next`/`next:park`/refusal `close`;
orient token table incl. auto/accel/force.

## Gaps

No code executed in this review (execution-risk notice on the
fetched tree; plain-text reading via the GitHub connector), no
device run, dedupe by report text. Production line references
checked as text at `373eaef6` (slice B cross-checked shipped
definitions at current linux-next).
