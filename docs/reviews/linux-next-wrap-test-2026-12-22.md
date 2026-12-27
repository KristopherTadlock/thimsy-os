# Adversarial review: `tools/arcade-core-wrap/test/wrap_test.cpp`

Date: 2026-12-22 · Review #407 · Review only, no fixes
Reviewed at queue base `373eaef6` (429 lines). Blob `d2dd16bf`
byte-identical at current linux-next tip `6ec58779c`, so findings stand
at tip. Evidence: full read plus the subject under test (`wrap.cpp`,
already reviewed), `test/fake_core.c`, `build.sh`, `README.md`,
`exports.map`, the caller (`tests/unit/test_arcade_core_wrap.py`, slow
host test via `build.sh test`), and host builds of the base extract
with `build.sh`'s exact flags: **101 checks, 0 failed**, also clean
under ASan+UBSan (`detect_leaks=0`). Thirteen `wrap.cpp` mutants, a
case-reorder probe, and a malformed-table probe were run against the
unmodified test (below). Deduped, cited not re-raised: the `wrap.cpp`
review's findings 1–10 (generic-list identity, lifecycle state,
stale re-sends, env-failure-as-success, core identity/path, cfg FIFO,
exception/thread boundary, all-or-nothing symbols, naming joins,
platform facts) — this file is judged on whether it would catch
regressions in that behaviour, not on the behaviour itself.

## Verdict

The centre is a good golden test: each case installs its own wrapper
and core copies (so the wrapper's `call_once` and globals start
fresh), the shipped `mame.tsv` is the fixture with only `#soSize`
rewritten, and the sf2 profiles-off/on layouts, clone, OutRun
pedals/wheel, player-1 cfg remap, four fallbacks, run-ahead copy and
unload/reopen are all pinned with exact names. As a guard it is much
weaker than 101 checks suggests: the fake frontend keeps only a
final-state map, passthrough is counted but its arguments are never
checked, cases share process-global state and depend on run order,
several documented fallback shapes are conflated or absent, and
whole classes of breakage abort the binary instead of failing a
check. Eight of thirteen mutants below pass with "101 checks,
0 failed".

## Medium

### 1. The frontend keeps a final-state map: order, duplicates, send count and rejection are invisible
`frontendEnv` (`:88-95`) folds each descriptor list into
`std::map<Key, const char*> g_desc`, keyed by
port/device/index/id. Duplicate entries collapse (last wins), list
order is discarded, and an extra entry under an existing key masks
the real one. `g_descCalls` is incremented (`:91`) and never read
anywhere, so how many lists were sent, and when, is unchecked; the
frontend also always returns true for `SET_INPUT_DESCRIPTORS`, with
no knob to reject one (the `wrap.cpp` review's finding 4 is
therefore untestable with this harness), and unknown environment
commands return false silently (`:111-112`), so a wrapper probing
the wrong command numbers is invisible. Mutants that pass 101/101:
sending every list twice (`send()` calling the frontend twice), and
a named list with its first descriptor duplicated and the whole
list reversed. Only one case checks the map size at all
(`g_desc.size() == 160`, `:266`), and duplicates do not change it.
Fix shape: keep the received lists as ordered vectors, assert send
counts per phase, and give the frontend a reject switch.

### 2. Passthrough is counted, not verified: arguments, callbacks and info fields pass mangled
`allCallsPassThrough` (`:200-244`) proves each of the 25 calls
reached the fake core exactly once, and checks a few return values.
It does not check what was forwarded: the five callback setters are
called with `nullptr` (`:210-214`) and the fake never invokes or
records callbacks, `retro_get_system_av_info(nullptr)` (`:215`)
checks nothing the core wrote, `retro_serialize(buf, 1234)` passes a
4-byte buffer (`:220-222`) the fake does not write to, and
`library_name`/`library_version` are the only system-info fields
read (`:206-207`) — `valid_extensions`, `need_fullpath` and
`block_extract` are unchecked. Mutants that pass 101/101: one that
drops the video-refresh callback, swaps
`set_controller_port_device`'s port/device, increments the cheat
index, inverts `enabled`, nulls the cheat code, increments
`load_game_special`'s type and count and `get_memory_data`'s id;
and one that clobbers `valid_extensions` to `"exe"`,
`need_fullpath` to false and `block_extract` to true after
forwarding. For a wrapper whose whole contract is "forwarding every
libretro call unchanged", the arguments are the contract. Fix
shape: the fake records its arguments (and callback identities,
invoking each once), and the test passes distinct non-null values.

### 3. Cases share process-global state and depend on run order; stale descriptors mask missing sends
`g_desc`, `g_profiles`, `g_saveDir` and the `THIMSY_ARCADE_TABLES` /
`FAKE_CORE_NAMES` environment variables are process globals
(`:77-78`) that no case fully resets: `outRunPedals`,
`mameCfgMovesPlayerOne` and `namesOutliveTheGame` never set the
table directory and silently inherit the one `leavesTheCoresList`
or `streetFighterProfilesOff` left behind; `g_profiles` is restored
by hand at `:280`; `g_desc` is cleared only once (`:394`). Probe:
moving `namesOutliveTheGame()` first in `main` fails 2 checks
(`Weak Punch`/`Accelerate` read as the core's `B`/`R2`) with no
code change — the case was never self-contained. The stale map
also masks absent sends: the refused-game case checks only the
false return (`:341`, comment "no names" unchecked), and the
missing-core case checks API version and the false load (`:399-400`)
but never the descriptor state, so a wrapper that clobbered or
named descriptors in either path is invisible — a mutant that runs
the naming path after a refused load (preserving the false return)
passes 101/101, helped by finding 4's fixture shape. Fix shape:
reset frontend state and environment in `install()`/`start()`, and
assert the descriptor list (or its absence) in every case.

## Medium-low

### 4. Fallback and cfg shapes are conflated or absent, so documented guards are unpinned
- The refused game is `fail.zip` (`:341`), which is also not in the
  table: refusal and unknown-game are the same fixture, so naming a
  refused *known* game cannot be expressed. The fake refuses any
  path containing `"fail"` (`fake_core.c`), so there is no knob for
  "sf2, but refuse it".
- The cfg case writes only `sf2.cfg` (`:305-307`); `default.cfg` is
  never written, although the README and `wrap.cpp` promise
  default-then-set layering. A mutant dropping `default` from the
  loop passes 101/101. Precedence, malformed cfg, and other-system
  cfg are likewise unexercised.
- Of the header's fallback promises, missing table, unknown game,
  wrong `#soSize` and self-naming core are covered; malformed
  table, wrong `#core`, `#soSize` 0 and no-set-name (null/in-memory
  path, path without a set basename) are not. A mutant deleting
  the `#core` check passes 101/101.
- Profiles-on checks player 1's six buttons only (`:273-279`): a
  mutant that names only port 0 with profiles on passes 101/101.
  OutRun and cfg likewise check 6 and 3 entries; ports 3–7, the
  other analog axes and Coin/Start under profiles-on are unchecked
  (the one size check is in profiles-off).
Contrast: the generic-list and `#soSize` guards *are* pinned —
mutants removing either fail (`Punch`→`Medium Punch` at `:337`,
`B`→`Weak Punch` at `:330`).

### 5. Breakage aborts the binary instead of failing a check
`checkEq` takes `const std::string&` (`:40`), so every
`CHECK_EQ(want, const char*)` constructs a string from the pointer:
a null `library_name` (mutant) aborts with
`basic_string: construction from null` instead of one failed check.
The two direct `g_desc[Key(...)]` reads (`:266`, `:350`) insert a
null pointer when the descriptor is absent — a mutant dropping the
analog descriptors aborts the same way at `:266`, rather than
reporting the missing entry `pad()` (`:122-125`) already handles.
`tables()` (`:161-164`) does not check `find("#soSize\t")`: feeding
a table without that line aborts with `std::out_of_range`
(`substr` at `npos`), exit 134, no summary. `Core::fn` and `open`
`exit(2)` on the first missing symbol or failed `dlopen`
(`:165-190`), so one breakage masks every later case and leaks the
temp directory; `dlsym(core, "fake_calls")` is called unchecked
(`:233`). The frontend itself dereferences `data` unchecked and
walks the descriptor list unbounded (`:92-93`), so a null or
unterminated list from the wrapper segfaults the harness. A test
that crashes still goes red in CI, but it reports no check, no
count, and nothing about the remaining cases — the failure mode
that makes a red slow suite expensive to triage.

### 6. The lifetime check only bites under a sanitizer the build does not use
`namesOutliveTheGame` (`:344-359`) reads the kept `Weak Punch`
pointer after unload (`:350-352`) — exactly the use-after-free the
`List` design exists to prevent — but `build.sh test` compiles
without ASan/UBSan, and freed heap text usually still reads
correctly. Mutant freeing `g_sent`/`g_old` in
`retro_unload_game`: passes 101/101 under the shipped flags, aborts
under ASan. The same applies to every `pad()` read of
frontend-kept pointers. The case also loads the third game without
unloading the second (`:355-358`), a sequence outside the libretro
contract that encodes the wrapper's `g_named` carry-over as
expected behaviour (the `wrap.cpp` review's finding 2 covers the
state itself). Fix shape: build the host test with
`-fsanitize=address,undefined` (it is clean today), or poison/
overwrite freed lists in the harness.

### 7. The production guard and the check count are unpinned
The test reaches the table only through `THIMSY_ARCADE_TABLES`,
honoured under `#ifdef THIMSY_WRAP_TEST` in `wrap.cpp`; nothing
checks that the production build keeps that override out. A mutant
removing the guard (`#if 1`) passes the host test 101/101 while the
production compile then contains the `THIMSY_ARCADE_TABLES` string
(verified with `strings`: absent in the real production compile,
present in the mutant) — an environment-variable table-directory
override in a library RetroArch loads. The Python caller asserts
only `r"\d+ checks, 0 failed"`, so deleting cases or checks (the
count already varies if the core handle is null, `:232-240`) stays
green; 101 is documented in the plan but pinned nowhere. The
wrapper file name is hard-coded to the Android suffix (`:147`), so
the Linux `_libretro.so` name the README promises is never
exercised (path/suffix handling itself is the `wrap.cpp` review's
finding 5), and the missing-core case touches only API version,
system info and load — the other 22 entry points' no-core
behaviour is untested (finding 8 there).

## Low

- **Unchecked fixture I/O.** `slurp`/`spit` (`:140-144`), every
  `mkdir` (`:151-167`, `:298-300`) and `fakeSize`'s `stat`
  (`:193-196`, returns −1 into `#soSize`) ignore failure; a
  truncated copy surfaces only as a `dlopen` exit 2, and
  `tables("tables", ...)` is reused across cases with its `mkdir`
  failing `EEXIST` by design. `install` name collisions would
  silently share a directory.
- **Cleanup.** `main` removes the temp tree via
  `system("rm -rf '<tmp>'")` (`:425-426`) — PATH-resolved `rm`, and
  a cleanup failure only prints, still exiting 0. `/tmp` is
  hard-coded (`:417`), ignoring `TMPDIR`; `mkdtemp` at least makes
  parallel runs safe.
- **Magic numbers.** Environment commands 11/15/27/31 (`:89-108`)
  are correct libretro values but unnamed, so a reader cannot tell
  a typo from a constant; the log callback is installed as a bare
  function pointer where libretro passes a struct (first member,
  so it works).
- **Sequence realism.** `Core::start` (`:174-180`) always does
  set-environment → init → load; callbacks are set after load in
  the passthrough case, `retro_set_environment` is never called
  twice or with null, and no case re-inits the same wrapper after
  deinit (lifecycle state is the `wrap.cpp` review's finding 2;
  the harness simply cannot express these sequences today).

## Checked / cleared

The golden centre is exact and would catch real regressions:
profiles-off layout including Coin/Start, directions, unrenamed
L2, player 2 named and port 2 generic, analog entry and the
160-entry size; profiles-on clone (`sf2ua.7z`) layout; OutRun gear/
pedals/wheel with one-player port behaviour; cfg remap moving
player 1 only; wrong-size and self-naming fallbacks (mutant-pinned,
finding 4); names surviving unload and being replaced by the next
game's, then by the core's list for an unnamed game; run-ahead copy
loading no game with a "core missing" system info while the first
instance keeps its names; wrapper actually unloading on `dlclose`
(`:390-392`, with the `-fno-gnu-unique` caveat already filed in the
`wrap.cpp` review) and reopening against the still-loaded core;
all 25 calls reaching the core exactly once. Per-case wrapper/core
copies at distinct paths are the right isolation for the wrapper's
process globals, and using the shipped table as the fixture makes
table regenerations that change sf2/OutRun names fail here. The
suite is clean under ASan+UBSan as built from the base extract.

## Refactors, in leverage order

1. **Record, don't fold**: ordered descriptor lists with send
   counts and a reject switch in the frontend; assert descriptors
   in every case, including refused/missing (findings 1, 3).
2. **Record forwarded arguments** in the fake core, pass non-null
   distinct callbacks/values, check all system-info fields
   (finding 2).
3. **Reset per case**: frontend state, profiles, save dir and
   environment set explicitly by each case (finding 3).
4. **Separate the fixtures**: refusal knob for a known game,
   `default.cfg` layering, malformed/wrong-`#core` tables,
   profiles-on player 2 (finding 4).
5. **Fail, don't abort**: null-safe `checkEq`, `find` instead of
   `g_desc[]`, checked `tables()`/`slurp`/`spit`, no `exit(2)`
   mid-suite (finding 5); build with ASan+UBSan (finding 6) and
   pin the check count and the production no-env-override property
   in the Python caller (finding 7).

## Gaps

Host-only, against the fake core/frontend; no RetroArch, Android
loader or device run, so whether the frontend model matches
RetroArch 1.22.2 beyond the cited pointer-keeping is taken from the
file's comments. Mutants were single-point edits to `wrap.cpp`
built with `build.sh`'s flags on this machine (g++ 13.3); the
Android/NDK build and the source-tarball layout test were not run.
`fake_core.c` (96 lines) is a separate queue entry and was read
only as this test's fixture; `NanoButtonMapArcade.cpp` behaviour is
covered by its own reviews. Leak checking was disabled for the
ASan run (`detect_leaks=0`, since cases intentionally keep
libraries loaded).
