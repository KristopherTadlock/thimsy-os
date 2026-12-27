# Adversarial review: `linux/src/thimsy-session/tests/shader_preload_test.cpp`

Queue base `373eaef6` (423 lines), review #414. At linux-next tip
`6ec58779c` the subject differs by one line (a definition name,
`drastic` -> `ppsspp`, line 194) and `ShaderPreload.{h,cpp}` are
byte-identical, so all findings stand at tip. Review only; no fixes.

Evidence: full read of the file, `modules/ShaderPreload.{h,cpp}`,
real `Launch.cpp` (`parseSpec`/`checkAgainstDefinition`/
`gameInfoOf`/`overlayEnvironment`/`mergeGameEnvironment`),
`DualScreen.cpp`'s use of `shaderpreload::plan`, `core/Module`
(Env, name-sorted host), `io/Sysfs::exists`, `Session::gameEnvironment`
(gpu.json env first), and `SafeMode.h`. Built from a base extract
(subject + ShaderPreload/Module/Requests/SleepPlan/Sysfs/Proc +
libthimsy config/json/atomic/watch/uevent/kms, g++ ASan+UBSan):
11/11 pass. Mutations of production code (below) and a probe
program confirmed the gaps. Deduped against PR #160: spec-env
`LD_PRELOAD` surviving the session merge and mistyped launch fields
are the launch-cpp review; ShaderPreload's zero e2e coverage is the
thimsy-session e2e review finding 2; launch_test's environment
literal/ABI gaps are its own review — cited, not re-raised. What
follows is this file: what its fixtures encode, and what they let
pass.

## Verdict

The pure-function coverage is genuinely good: hook-mode precedence
(`off` wins, unknown falls back), per-ABI paths pinned as literals,
`withHook` order/dedupe/separators, safe mode, hook-off, and
module-level per-ABI install checks re-read at each launch. The
weaknesses are at the seams the fixtures fake: the one duplicated
contract constant the test never pins as a literal is the safe-mode
key itself, `contribute` is only ever shown a clean environment so
its incomplete ownership of `THIMSY_HOOK`/`THIMSY_PANEL_ROTATION`
is invisible, the linked-hook rotation path is never run through
`contribute` or the module, and the fake Launch/GameInfo shapes
diverge from what real Launch produces in ways that hide exactly
those cases.

## Medium

### 1. The safe-mode key is never pinned: a typo in it passes everything

The module tests set and clear safe mode through the production
constant (`services.store().set(kKeySafeMode, "1")`, :368,384,388),
and the literal `sys.thimsy.safe_mode` appears only in the header
comment (:6). `kKeySafeMode` is a duplicated contract: `SafeMode.h`
writes `sys.thimsy.safe_mode`, `Launch.h` reads its own copy, and
`ShaderPreload.h:67` reads a third. Mutation-verified: changing
ShaderPreload's copy to `sys.thimsy.safe_mode_typo` (rebuilding the
test against it, as the real build would) passes 11/11 — the test
sets the typo'd key and the module dutifully reads it. In
production that mutation means safe mode never reaches
ShaderPreload: the hook is preloaded in safe mode and
`THIMSY_HOOK=none` is never set for linked copies, defeating
S-26b, while `safe_mode_test` (its own constant) and `launch_test`
(the literal, for Launch) stay green and e2e has no ShaderPreload
coverage (prior review). Every other contract here is pinned as a
literal somewhere — hook paths (:209-210), `THIMSY_HOOK` (:308),
`THIMSY_PANEL_ROTATION` (:324), `LD_PRELOAD`, the extra keys,
abi/kind/display values. Pin this one the same way, or share the
constant.

### 2. `contribute` only ever sees a clean env: stale `THIMSY_HOOK`/`THIMSY_PANEL_ROTATION` survive

Pure `contribute` tests start from an empty `Env` (one presets only
`LD_PRELOAD`, :328); `FakeServices::gameEnvironment` seeds only
`GALLIUM_DRIVER` (:122-127). But production seeds the env from
gpu.json (`Session::gameEnvironment`: `gpuEnv_` entries first,
arbitrary names/values from `gpuEnvFromJson`), and after the
modules, `mergeGameEnvironment` lets launch.json's `env` supply any
name the session did not set. `contribute` sets `THIMSY_HOOK=none`
or the rotation when the plan calls for it, but never unsets either
when it does not. Probe-verified against base code:

- hook on/preload with preset `THIMSY_HOOK=none` and
  `THIMSY_PANEL_ROTATION=270` (launch rotation invalid/absent):
  result preloads the hook and keeps both stale values — the hook
  is loaded and told to stay unused, with a rotation the launch
  never named.
- Wayland + safe mode with preset hook copy/`THIMSY_HOOK=none`/
  rotation 270: the `LD_PRELOAD` copy is removed (good) but both
  `THIMSY_*` values remain for the stage/linked SDL copy.

So the module that "is the game environment's one owner of the
hook's LD_PRELOAD entry" (ShaderPreload.h) owns only that entry;
the two variables that disable and rotate the hook are
set-if-applicable, and no test presets them. (Spec-env
`LD_PRELOAD` survival itself is the launch review's finding; this
is the `THIMSY_*` pair in this file's scope.) Preset both variables
in the contribute/module fixtures and assert the final env exactly,
as `AnImageWithoutTheHookChangesNothing` already does for entries.

### 3. Linked-hook rotation never runs through `contribute` or the module

`plan` for a linked hook is asserted (`rotation=true`, :265-267;
safe mode :280-283), and `contribute` rotation is asserted only
for a preloaded hook (:321-325, :402-408). No test calls
`contribute` or the module with a linked game plus a rotation, and
the module linked case (:360) asserts only `LD_PRELOAD` absence.
Mutation-verified, both pass 11/11:

- `contribute` sets rotation only when `!p.preload.empty()` —
  RetroArch's linked hook (the main linked consumer) silently gets
  no `THIMSY_PANEL_ROTATION`.
- `plan`'s Linked case requires the hook file to exist before
  `rotation=true` — a linked game on an image without the preload
  copy loses rotation, and `DualScreen`, which gates display
  leases on `plan().rotation`, would also refuse leases for a hook
  that is in the program.

Related matrix holes in the same area: rotation `180` is never
tested (dropping it from `kRotations` passes 11/11, mutation-
verified, though real Launch accepts and forwards 180); linked +
safe mode through the module (rotation set *and* `THIMSY_HOOK=none`
*and* any preloaded copy removed) is untested; `hook: none` at
module level asserts no `THIMSY_HOOK` (pure test covers it, module
wiring does not).

## Medium-low

### 4. `tempDir()` failure makes the fixture operate on the real filesystem root

`tempDir()` returns `""` if `mkdtemp` fails (:54-60), and nothing
checks it. `FakeServices` then builds `Sysfs("")` — so
`install(kHookLib)` touches `/usr/lib/thimsy/libthimsy-plane.so` on
the host, creating directories as needed (:64-73) — and opens a
`ConfigStore` at `/storage/.config/thimsy/persist.props` with run
dir `/run/thimsy/props`, which `ConfigStore::open` creates. Only
the destructor's `removeTree` is guarded by the empty check
(:97). A bogus/full `TMPDIR` thus turns a unit test into writes
outside its sandbox (and, run as root in a container, a real
hook file installed at the production path), instead of a clean
fixture failure. Not run here, for exactly that reason; it is
plain from the code paths. Fail the fixture hard when `root_` is
empty (and when `ConfigStore::open` returns null, which `store()`
currently dereferences unchecked, :101).

### 5. The fake Launch and `game()` shapes diverge from real Launch

`game()` (:75-84) omits `extra["hook"]` unless a field is given,
never sets `extra["sdl"]` or `extra["rotation"]` by default, and
encodes `hook` as `off` only for `"none"`. Real `gameInfoOf`
always sets `extra["hook"]` (already defaulted by
`checkAgainstDefinition`), `extra["sdl"]`, and
`extra["rotation"]` (`"0"` when launch.json omits it); `parseSpec`
rejects unknown hook/abi/display/kind values outright. So several
pure cases test states production cannot produce (missing/unknown
raw hook field, missing rotation), while the state production
always produces — rotation `"0"` on every launch, hence
`THIMSY_PANEL_ROTATION=0` set whenever the hook runs — is never
asserted at module level. `FakeLaunch` (:148-164) likewise adds
the hook (plus a wrong-ABI copy) and SDL2 unconditionally, where
real `overlayEnvironment` adds each only if that file exists,
correct ABI only, and returns early for Wayland; the SDL libraries
are never installed in the fixture, so the module tests enshrine
preserving an `LD_PRELOAD` entry for a library that does not
exist, and no test runs real Launch + ShaderPreload together.
That is the seam where a renamed extra key, a changed SDL path
(the fixture hard-codes its own copies, :159,381,407,414), or an
ordering change in real Launch would pass here. The wrong-copy
injection is a good stress of `withHook`; it is not a substitute
for one integration case through `gameInfoOf`/`overlayEnvironment`.

### 6. "Installed" is an empty regular file in the fixture, any stat-able thing in production

`install()` touches an empty file (:64-73) and `Sysfs::exists` is
a bare `stat`. Probe-verified: a *directory* at
`/usr/lib/thimsy/libthimsy-plane.so` plans `preload` with
`rotation=true`. A truncated/corrupt/wrong-ABI file behaves the
same: the module logs `LD_PRELOAD …`, `DualScreen` grants leases
on `plan().rotation`, and ld.so silently skips the unloadable
entry — hook absent, everything reporting success. The fixture
cannot distinguish these because its "installed" copy is itself
unloadable. Whether `exists` should check regular-file/readable
(or the package guarantee makes it moot) is a production decision;
the test as written pins existence-only semantics without naming
them. A dangling symlink, by contrast, correctly reads as not
installed (`stat` follows) — also untested.

## Low

- **Safe-mode and ABI value spaces are wider in the test than in
  production, and unpinned at the edges.** Mutation-verified
  survivors: module treats any store value except `""`/`"0"` as
  safe mode (subject sets only `1`/`""`/`0`; SafeMode writes only
  `1`), and `hookLibFor` sends any unknown ABI to the armhf copy
  (subject tests `aarch64`/`""`/`armhf`; `parseSpec` allows only
  those). Harmless today, but they are decisions no test records.
- **`logged("(not installed)")` (:342) does not say which copy.**
  It passes if either copy is missing; the start-log line's exact
  form is asserted only in the neither-installed case (:420), and
  only for the aarch64 half. (Swapping the two paths in the log
  line *is* caught by that case — mutation-checked.)
- **`withHook` bare-name keep is untested**: an existing bare
  `libthimsy-plane.so` entry with a keep path is removed and the
  keep appended at the end (probe-verified), changing interposition
  order relative to entries after it; `./libthimsy-plane.so` is
  removed when keeping none, and a `.so.0` soname entry is kept —
  none of these shapes appear in `WithHookKeepsOneCopyAndTheOrder`.

## Cleared

Hook-mode precedence including `off` over a contradictory raw
field; literal per-ABI paths; `isHookLib` suffix/boundary cases
(`.so.1`, `notlib…`, empty); `withHook` keeping an existing copy in
place, dropping wrong-ABI/duplicate copies, space/colon separators
and empty entries; plan matrix for preload/none/linked/wayland/
safe/not-installed including `nullptr` exists; hook-off for none
and safe but not wayland; rotation allowlist rejecting `45`;
module re-checking installation at each launch (installing the
armhf copy mid-test takes effect); safe mode removing both copies
while keeping SDL2 and other variables, and clearing when the key
clears; SDL2 staying ahead of the hook; exact env entries when no
hook is installed; name-order contribution (`Launch` before
`ShaderPreload`) asserted via `host->names()`.

## Gaps

Minimal-extract build only: subject plus its direct dependencies
under ASan/UBSan, not the full thimsy-session Makefile/CMake test
suite, e2e, or a device; no real `libthimsy-plane.so` was loaded
by ld.so, so preload-order claims are at the env-string level.
Mutations M1–M6 above were run; two further mutations (start-log
path swap, linked-safe `hookOff=false`) were correctly caught.
The `tempDir()`-failure path was not executed (it writes to real
host paths); directory-as-hook and stale-env behaviours were
probe-verified against base code. Tip delta checked: subject
one-line name change, `ShaderPreload.{h,cpp}` identical,
`gameInfoOf`/`mergeGameEnvironment` contract unchanged at tip.
