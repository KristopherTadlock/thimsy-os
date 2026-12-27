# Adversarial review: `nano/NanoDsLayout.h`

Queue base `373eaef6` (395 lines, review #446). At `linux-next`
tip `ee99a5853` the target changed +6/−1: `seedlessConfig` gains
`int rotation = 1` and `Places` gains `int seedlessRotation = 1`
(CU-SEEDLESS-LINUX-9). No finding below is touched by that delta
except finding 7, which the delta extends; all stand at tip.
Review only — no fixes, no merges.

Deduped against prior PR #160 reviews: `NanoDsLayout.cpp`
(read-failure-as-absence, choices RMW race/fixed temp, extra-key
one-launch respect, re-pick never restoring an edited Thimsy
layout, line parsers, `sameValue` type blindness, partial failure
spending the pick, stale Dual keys, choices numeric UB/counter
regression, first-write gaps, `melonGameLayout` filename fallback,
test false confidence, Azahar unpinned), `NanoDsLayout_test.cpp`
(fake-Io lies, no persistent-id goldens, one-launch tests,
self-generated fixtures), `test_ds_layouts.py` (mega-test skip,
text-presence wiring, i18n scope), the firmware `EmulatorPaths`
review (property dialects, running-scan limits, relabel prefix
matching) and the Dual Screen module/test reviews. Those are
cited where they bound a finding, not re-filed; the findings
below are the header's own contracts.

Evidence: full read of the target, `NanoDsLayout.cpp`,
`NanoDsLayoutApply.h/.cpp`, the includers (`NanoMenuPS3Menu.cpp`
menu rows/handlers, `platform/seams/EmulatorPaths.h`,
firmware/host/Linux `dsLayoutPlaces`, Linux `DsLayoutPlaces.cpp`
and `Emulators.h`), `NanoJson.h`, and the unit test's use of the
surface. Probe: the production TU built from a base extract with
`g++ -std=c++17 -fsanitize=address,undefined` against
`NanoJson.cpp`/`NanoOwnedFiles.cpp`, confirming findings 1–5 as
written (defaults, partial-Io `bad_function_call`, pick transfer,
invalid-enum reinterpretation, duplicate `melonMerge` entries).
No device/Nano run.

## Verdict

The split the header promises is the right one — pure geometry,
the choice file, each app's settings text, and a launch step
behind an injected `Io`, shared by firmware and Linux. The
header does not hold that split at its own surface: it is 62
functions for three real entry points, its defaults are the
firmware's Android paths, its launch-step preconditions (lock,
running snapshot, complete `Io`, relabel) live in the caller and
the seam rather than in the contract, and its plain structs and
enums silently reinterpret invalid or absent values as other
valid ones. A new platform or caller that trusts the header
alone gets firmware behaviour, a crash, or a confident wrong
answer — in that order of likelihood.

## Medium

1. **`Places` defaults are the firmware, and one contradicts the
   header.** The shared core lives in `namespace android` and a
   default `Places` carries `choicesFile =
   /data/system/nano_screen_layouts.json`, `melonData`,
   `seedlessData` and `azaharData` under `/data/data/…`,
   `dataDir = /system/etc/nano_ds_layouts`, `sidecar` empty and
   `melonShader = false` — while the constant's own comment
   (`:58-60`) says the melon shader is "off by default until a
   Cube speed test" and the firmware seam reads the property
   with default `true` (owner54-6, on unless 0; the comment and
   the struct default are both stale). The firmware seam relies
   on the path defaults (it sets only `seedlessData` of the
   three data dirs); the Linux seam overrides `seedlessData`
   and leaves the rest, which is safe only because Linux writes
   SeedlessDS alone today. The day WatermelonDS or Azahar gets a
   Linux definition, a seam that fills what the header seems to
   ask for writes into `/data/data/…` as root and copies shaders
   from `/system/etc/…`, with no compile-time or run-time signal
   that fields were forgotten. The choices file bypasses the
   seam entirely: `loadChoices`/`saveChoices` (`:138-139`) do
   their own POSIX I/O in the shared core (fixed `.nanotmp`,
   mode 0600 — the race is the `.cpp` review's finding 2), the
   menu hardcodes `kChoicesFile`, and no platform can redirect,
   relabel or fake it through `Io`. Probe-confirmed defaults.

2. **The launch step's preconditions are not in the header, and
   a partial `Io` crashes.** `run(const Places&)` (`:393`) says
   nothing about the provisioning lock, the freshness of the
   `running` snapshot, `sidecar` having to be set, or `relabel`
   being the caller's job after the run — all four live in
   `NanoDsLayoutApply.cpp` and the seam comment. `Io` (`:337-350`)
   is six bare `std::function`s with no all-or-nothing contract
   and no stated atomicity, symlink, owner/mode or size
   guarantees (the read-failure conflation is the `.cpp`
   review's finding 1; this is the shape that let its fake
   drift). The one gate that exists, Apply's `if (!p.io.read)`,
   passes a read-only `Io`: probe-confirmed, a SeedlessDS `run`
   with only `read` set throws `std::bad_function_call` out of
   `io.isDir` — in a binary whose JSON header advertises
   exception-free early-boot code, that is a terminate on the
   launch path, reachable by any seam that fills `Io`
   incrementally. Apply also calls `relabel` after releasing
   the lock, so the relabel races the next provisioning pass;
   the header's "after the run" (`:347-349`) neither requires
   nor forbids that ordering.

3. **`cycle*` transfers an explicit pick to games and apps the
   user never picked for.** The header (`:155-157`) promises a
   counter bump, a recorded pick and clearing `kept` for the
   console's apps. It does not say that cycling one item
   materialises the other (`cycleSystem` swap-only creates a
   system entry with `hasProfile` Auto, and vice versa), or
   that `cycleGame` returning a game to System Default deletes
   the game entry, materialises a system entry, and moves the
   new pick onto the system. Probe-confirmed: after removing
   one game's swap, `resolve` for a different game reports the
   fresh counter as its `picked`, and `kept` is cleared for
   both DS apps. `run`'s `explicitPick = res.picked >
   recordedPick` gate then treats the next launch — any DS
   game, in either app — as an explicit Nano pick and
   overwrites a layout the user changed inside that app,
   defeating the stand-down the header's own introduction
   promises. The `.cpp` comment calls the transfer intentional
   ("so the next launch writes"); the header contract a menu
   author reads does not disclose its blast radius.

## Medium-low

4. **Invalid and absent values are silently reinterpreted as
   other valid values.** `consoleOf` returns `kDs` for an
   unknown package (the `known` out-param is the only signal,
   and it is dereferenced unchecked); `profileId`/`profileLabel`/
   `nextProfile` answer Auto for an out-of-range `Profile`;
   `screenSize`/`systemKey`/`consolePackages` answer the 3DS
   side for an out-of-range `Console`; `layout` with
   `(Profile)99` returns Side-by-Side-Big+Little geometry
   labelled profile 99, which `profileId` then calls "auto"
   (all probe-confirmed). The structs do the same: `Geometry{}`
   and `layout(kSingle, 0, 0)` both claim Single with both
   screens shown and scale 0, against the "resolved, a screen
   not shown is all 0" comment (`:107-114`); `Result.geometry`
   is that default on the `kNotDs`/`kRunning`/`kOwn`/no-window
   paths, and Apply logs `profileId(r.geometry.profile)`
   unconditionally — every running-app and Emulator's-Own
   launch logs "single" whatever the choice was. `Screens`
   accepts contradictory combinations (Dual with no second
   size, `panelMain` and `secondBuiltIn` together, flags set in
   Handheld); probe-confirmed, one such combination makes
   `melonSizes` silently produce no dual variants at all.
   Reachable today through the log line and any seam that
   half-fills `Screens`; the enum casts need a future caller,
   which is exactly who the header is for.

5. **62 functions, five audiences, and `NanoJson.h` in every
   includer.** The menu needs the choice rows, Apply needs
   `run`/`consoleOf`/`ranName`/`profileId`, the seam needs
   `Places`/`Io`/`Screens` and three package constants; the
   other ~50 declarations (geometry internals, melon/pref/ini/
   Seedless/Azahar text helpers, `azaharAdopt`) have no
   production caller outside `NanoDsLayout.cpp` — they are
   exported for the unit test, as the `.cpp` review noted.
   Because five of them traffic in `njson::Value`, the header
   includes `NanoJson.h`, so the menu, the `EmulatorPaths`
   seam and Linux `Emulators.h` all pull the JSON DOM plus
   `<map>`/`<set>`/`<functional>` to name a struct. Test-only
   exports also become unguarded contract: probe-confirmed,
   `melonMerge` given duplicate entry ids writes both copies
   into `layouts.json` (the duplicate-drop logic only covers
   ids already in the file), and `melonMerge`'s default
   `nanos = nullptr` silently weakens the ownership check to
   hash-only for any caller that omits it. An internal header
   for the test seam and a choices/launch split would make
   each audience's contract the size of its use.

6. **Display strings are both translation keys and persisted
   identity.** `profileLabel`, `systemValue`, `gameValue` and
   `melonGameValue` return English UI text ("Stacked Big +
   Little", "On", "System Default") that the menu passes
   through `trDyn`, so the core's strings are i18n keys with no
   check that a rename updates every language file. The same
   `profileLabel` is baked into WatermelonDS layout names
   ("Thimsy Stacked Big + Little (Swapped)"), and the name is
   inside `layoutHead`, whose hash `melonEntryIsNanos` compares
   — renaming a label for clarity makes every existing Thimsy
   entry stop matching Nano's formula, so it is treated as a
   user edit and kept forever (the `.cpp` review's finding 4
   shape, triggered by a string edit). UI wording, translation
   keys and on-disk identity should be three things; here they
   are one `const char*`.

## Low

7. **Out-params and stringly/magic values throughout.** Mandatory
   pointers are dereferenced unchecked (`consoleOf`'s `known`,
   `profileFrom`/`parseChoices`/`melonMerge` outs, `cycle*`'s
   `Choices*`, `prefSet`/`iniSet` text, `azaharAdopt`'s
   `Choices*`/`note`/`read`); optional ones invite ambiguity
   (`iniGet` without `found` cannot tell absent from empty,
   `prefGet` without `type` discards the type the `.cpp`
   review's finding 6 turns on); `melonGameValue` and
   `azaharAdopt` leave their out-params untouched on false,
   unstated. `Pref::type` is a free string, `AzaharStop::option`
   a raw `layout_option` int whose meaning lives in a comment,
   `AzaharPlan::proportion = 0` means none, `Choice`'s
   `hasProfile`+`profile` pair admits states `resolve` must
   guess at, `Resolved::fromGame` is set by either dimension
   and read by no production caller — and tip's
   `seedlessRotation`/`seedlessConfig(rotation)` adds another
   bare int (0/1 by comment, any other value written verbatim
   to `_RotationMode`) where an enum was available.

8. **Catalogue data and versioning are hand-synced in the
   header's implementation.** `knownSizes()` claims "every
   window size of the GammaOS devices in Thimsy's catalog"
   (`:187-189`) and `monitorSizes()` the README's four modes,
   but both are literal lists in the `.cpp` with no test tying
   them to the catalog; a new panel size missing from
   `knownSizes` makes `run`'s `explained()` candidates miss a
   card copy written on that device, and Nano stands down as
   if the user had edited the layout. `kVersion` is diagnosis
   only by design, but `choicesText` writes a literal
   `"version": 1` rather than `kVersion` and `parseChoices`
   ignores the field entirely, so a future format bump is
   silently misread by this code (the downgrade half is the
   `.cpp` review's finding 9; the ignored version is the
   header's).

## Checked / cleared

- Geometry maths, Auto tie-break and `pixels()` clamping for
  int-bounded windows (the `.cpp` review's cleared list stands;
  finding 4 is about the values around the maths, not the
  maths). `pixels()` on NaN/huge `RectF` has no stated contract
  and gave 0s in the probe — noted, not filed as UB.
- Every current caller checks `consoleOf`'s `known` (Apply, the
  menu's `dsLayoutConsole` and row builders); finding 4's
  unknown-package arm is a contract hazard, not a live bug.
- The seam shape itself: firmware, host (no `Io`, writes
  nothing) and Linux (SeedlessDS only, Dual folded to Docked in
  the seam) all fill `Places` through the one
  `dsLayoutPlaces` entry, and `run` is shared verbatim.
- Version pins for WatermelonDS/SeedlessDS are named constants
  with provenance comments; Azahar's missing pin is already
  filed.

## Refactors, in leverage order

1. Make `Places` fail closed: no Android path defaults in the
   shared struct (seams set every field, `run` refuses an empty
   `sidecar`/data dir), fix the shader default/comment to
   on-unless-0, and route the choices file through `Io` or a
   named platform path — finding 1.
2. State `run`'s preconditions in the header and validate the
   whole `Io` before first use (return `kFailed`, never throw);
   move relabel inside the lock or into `run` — finding 2.
3. Scope the pick transfer: a removed game entry's pick should
   arm only that game's next launch (or none), and `cycle*`
   should not materialise the untouched dimension — finding 3.
4. Give absent/invalid a representation: `std::optional` for
   `consoleOf` and `Result::geometry`, validate `Screens` at
   the seam boundary, reject out-of-range enums instead of
   answering Auto/3DS — finding 4.
5. Split the header (choices, geometry, app-text internal,
   launch) so includers stop paying for `NanoJson.h` and the
   test-only surface stops being public contract — finding 5.
6. Separate label, translation key and persisted layout name;
   generate `knownSizes` from the catalog or test it against
   it — findings 6, 8.

## Gaps

- No device, Nano, menu or emulator run; menu/launch behaviour
  is from the callers as read, and the probe ran on this VM
  against a base extract, not the laptop tree.
- Tip delta verified by diff, not by building at tip; the
  `seedlessRotation` write path at tip was read only through
  the header diff.
- Whether any includer outside `nano/` (installer, tools)
  includes the header was checked by grep at base for `nano/`
  only, plus the known includer list.
- Dedupe is by prior report text in `~/workspace/projects/`,
  not by re-reading PR #160's full comment history.
