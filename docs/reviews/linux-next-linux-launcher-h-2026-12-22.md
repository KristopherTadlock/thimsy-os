# Adversarial review: `nano/platform/linux/Launcher.h`

Queue base `373eaef6` (535 lines). At current
`linux-next` tip `3f3bc53d` the file is 593 lines:
parked-launch/auto-state surface (`ParkedLaunch`,
`settleParked`, `kLaunchResumeKey` inline,
`Options::parkedAskWaitMs`/`parkedCloseWaitMs`/
`intentFile`/`autoStatesFile`, SDL joystick-device
ordering, `LaunchPlan::closeClean`/`url`/
`configMain`), and the old `ParkedChoice`/
`parkedChoice`/`parkedVerb`, `joypadIndexes` and
`reservedDevice` are gone. `Launcher.cpp` changed
with it (+474/−269 across both files). Every finding
below was checked against that delta; all stand at
tip unless noted. Review only; no fixes.

Evidence: full read of the header at base and tip,
its implementation `Launcher.cpp` (base and tip, for
contract checks only), `nano/NanoPlatform.h` (the
`nanoplat::Launcher` base), `ControlKeys.h`,
`NanoEmuDefs.h` (definition validation ranges), the
firmware twin `nano/platform/firmware/Launcher.h`
(28 lines) and host `FakeLauncher.h`, and the
production includers/callers at base
(`LinuxPlatform.cpp`, `main_linux.cpp`,
`OverlayLaunch.cpp`, `Emulators.cpp/.h`,
`ButtonMapPaths.cpp`). Header syntax-checked alone:
`g++ -std=c++17 -fsyntax-only -Wall -Wextra` with the
extract include paths, clean. Deduped against the
`Launcher.cpp` and `launcher_test.cpp` reviews:
the launch state machine, hand-off/switch answer
trust, parked-choice spelling, test-export surface
(~30 free functions, five `std::function` hooks),
`Options` defaults duplicating `retroarch.json`,
`planFor` queueing session-rejecting launches, and
the two core-name parsers are filed there and not
re-filed; what follows is what the header itself
promises, permits, or leaves unsaid.

Verdict: the seam is right — Linux-only launch
planning behind `nanoplat::Launcher`, shared types
(`Definition`, `LaunchRequest`, padd protocol)
imported rather than respelled, lifetimes for
`Options::definitions` and `create(display, …)`
stated, and the documentation is unusually exact
about the handshake, exit codes, and empty-means-
default hooks. The weaknesses are at the contract
edges the documentation does not reach: a test hook
whose mere presence downgrades the switch
acknowledgement to assumed-ok, fallback promises
(`nullptr`/false/`NoLaunch`) the implementation
cannot keep before `install()`, a public stringly
typed `LaunchPlan` whose serializer cannot fail,
no validation of `Options` at `create()`, and no
threading/blocking/nullability contract for an API
called from a property observer, an overlay worker,
and `main` alike.

## Medium

1. **Setting `Options::sessionRequest` silently
   downgrades the switch acknowledgement to
   assumed-ok.** The header codifies it
   (`Launcher.h:167-169`): with
   `sessionRequestAndWait` empty and `sessionRequest`
   set, the verb "is called and taken as ok". That
   is a test convenience living in the production
   `Options` struct: any production wiring that sets
   `sessionRequest` for its own reasons — logging,
   a different send path, a wrapper — without also
   setting `sessionRequestAndWait` loses the
   `<seq>:ok` wait entirely. `switchFromHandshake`
   then reports success even if the session rejects
   or never receives `next`/`next:park` — and
   because the failure path is what stages `close`
   on the running game (`Launcher.cpp:619-620` at
   base), the false ok also skips that: no next
   game, running game left in whatever state the
   overlay's park/close flow assumed was settled,
   overlay told it worked. Nothing at
   the call site or in the type says "setting this
   field changes the protocol"; the two hooks look
   independent. Distinct from the filed findings
   (the answer channel is fakeable by a same-uid
   writer; the answer path is never exercised in
   tests): this one is the header's own semantics.
   Stands at tip (`Launcher.cpp:983-986` at
   `3f3bc53d`, same shape). An explicit flag, or
   requiring `sessionRequestAndWait` whenever
   `sessionRequest` is custom, would close it.

2. **`linuxLauncher()` / `switchFromHandshake()` /
   `leaveQueued()` promise a graceful fallback the
   implementation cannot deliver before
   `install()`.** The header says `linuxLauncher()`
   returns "the installed platform's launcher when it
   is a LinuxLauncher, else nullptr" (`:512-513`),
   the free `switchFromHandshake` is "false when it
   is not Linux's" (`:519-520`), and `leaveQueued`
   returns `Leave::NoLaunch` when nothing was asked
   (`:529-532`). All three go through
   `nanoplat::get()`, which aborts with
   `LOG_ALWAYS_FATAL_IF` when `install()` was never
   called (`nano/NanoPlatform.cpp:51-53`). So the
   documented fallback covers "a different platform
   is installed" but not "no platform yet" — exactly
   the early-boot/test ordering a caller would use
   the fallback for. `launchFromHandshake`'s "either
   way `kAppLaunchedKey` is then 1" (`:515-518`) has
   the same shape: a trigger refused as not Nano's
   own does not set it. Stands at tip.

## Medium-low

3. **`LaunchPlan` is public, mutable and stringly
   typed, and `launchJson` cannot fail.** `kind`,
   `hook`, `display`, `close` and `rotationMode` are
   free `std::string`s with their value sets only in
   comments (`:274-306`); `closeGraceMs` and
   `firstFrameTimeoutS` are bare `int`s. `planFor`
   fills them from parsed definitions, where
   `NanoEmuDefs.cpp` validates the ranges (grace
   0–60000, rotation modes enumerated) — but the
   struct and `launchJson(plan, facts, variables)`
   (`:420`) are both public, and `launchJson`
   returns `std::string` with no error channel: a
   hand-built or future-caller plan with
   `kind="bogus"`, `closeGraceMs=-1` or
   `rotationMode="sideways"` serializes verbatim
   into `launch.json` for the session to reject (or
   worse, half-apply) after Nano has exited. The
   filed `planFor` finding is that planning can
   queue a launch the session must reject; this is
   the serializer boundary having no validation of
   its own. Enums for the closed sets, or a
   validating `launchJson`, would make the comment
   value-sets real.

4. **`create()` validates nothing in `Options`.**
   `runDir` empty makes every launch file path
   `/launch.json`, `/ra-append.cfg` (concatenation
   with `"/" + name` throughout); a relative
   `runDir`/`inputDir` makes launch artifacts
   cwd-dependent; `definitionsRoot` is concatenated
   directly onto program/core paths. An invalid
   cast `Start` value survives `create()` (only
   `Auto` is resolved), `start()` then returns the
   invalid value while `startAndLeave` falls through
   to hand-off — the reported mode and the taken
   mode disagree. Production defaults are fixed and
   correct, so this is an API/test-surface contract
   hole, but `create` returning `unique_ptr` with no
   failure channel means a misconfiguration is
   discovered at first launch, in `/`, not at
   construction. Empty-means-default is also
   overloaded past recovery: `provisionLock=""`
   cannot mean "no lock", `stagePath=""` cannot mean
   "no stage socket", `home=""` cannot mean an empty
   `HOME` for the game — each empty value is claimed
   by a default.

5. **No threading, blocking, or callback contract.**
   The header never states which `LinuxLauncher`
   methods are thread-safe, which block, or on what
   thread the `Options` callbacks run. In the
   implementation `launchFromHandshake` runs inside
   a property-set observer, `switchFromHandshake`
   blocks up to 5 s waiting for the answer (the
   header does not mention the duration),
   `prepareAutoconfig`/`applyRotationSettings` do
   filesystem work under a provisioning lock,
   `gameFactsNow` reads a dozen properties,
   `runningEmulatorsAt` walks `/proc` and
   `realpath`s — while the base class promises
   `runningEmulators` "never blocks". A caller on
   the render/UI thread, or a `sessionRequest`
   callback that re-enters the launcher (it writes a
   property; observers fire), has nothing in the
   header to warn it. The filed state-machine races
   in `Launcher.cpp` are the symptom; the missing
   contract here is why each caller guesses.

6. **`plan.package` is not canonicalized, and every
   identity consumer inherits the spelling.** The
   header defines it as "the request's package, else
   the definition's" (`:277`). `byPackage` accepts
   an Android package, the definition id, or
   `emu:<id>`, and whichever spelling arrived is
   what lands in the plan — then `dualStack`
   membership, the orient-token lookup, and parked-
   launch matching all key on that spelling. A core
   launch keeps an unrelated `launch_app` value as
   its package identity even though the definition
   resolved is RetroArch's. The parked-choice
   spelling sensitivity is filed; the header-level
   point is that the plan — the one place identity
   could be canonicalized once — codifies carrying
   the request's spelling instead.

7. **Core launches skip the OA-22 visibility check
   package launches get.** `planFor`'s contract
   (`:320-326`) says a package resolves to a
   definition "shown on this device (OA-22)"; the
   core arm says only "the definition that takes
   systems.json's libretro launches". The
   implementation matches: `visibleOn` is checked
   once, in the package arm
   (`Launcher.cpp:1144` at base). If RetroArch's
   definition is ever device-restricted (family/RAM
   rules), a core launch still queues and runs it
   while a package launch of the same definition is
   refused. Probably unreachable with the shipped
   `retroarch.json`, but the asymmetry is in the
   documented contract, not just the code.

## Low

8. **Out-parameter nullability is inconsistent and
   unstated.** `error` and `pid` are null-safe in
   most entry points (`fail()` checks; `startAndLeave`
   handles null `pid`), and `definitionId(nullptr)`
   is documented — but `planFor` dereferences `plan`
   unconditionally as its first statement and
   `argvFor` dereferences `argv`, with nothing in
   the signatures or comments distinguishing
   required from optional out-parameters. Same shape
   at tip.

9. **`gameEnvironment` does not dedupe its `set`
   list, and `EnvVar` names are unvalidated.**
   `mergeVariables` dedupes by exact name (later
   wins), but `gameEnvironment(base, set)` appends
   `set` verbatim: duplicate names in `set` both
   reach `execve`, where `getenv`-style first-match
   readers see the earlier value, not the later —
   the opposite of `mergeVariables` semantics. A
   name containing `=` or an empty name produces a
   malformed env entry. Production merges before
   calling, and definition env names are validated
   by the parser, so this is reachable only through
   the public function directly — but the two
   functions' duplicate semantics disagreeing is a
   trap the header does not mention.

10. **Identity edges in the small pure functions.**
    `acceptsContent` returns true for an empty path
    (no content is "accepted" by every definition)
    and false for a hidden-file name like `.zip`
    (dot at position 0 is treated as no extension);
    the extension list is assumed lower-case while
    the path's extension is lower-cased before
    comparison. `coreName` returns empty for
    dot-leading names (`.hidden_libretro.so` names
    no core) and preserves capitals, unlike the
    shared parser (two-parser divergence filed).
    Each is defensible alone; together they mean
    "names nothing" and "names a hidden file" are
    indistinguishable to callers.

## Cleared

- Lifetimes that matter are stated: `Options::
  definitions` "must outlive the launcher",
  `create(display, …)` "must outlive the launcher",
  `imageLocales()` a static table. `LinuxLauncher`
  needs no explicit virtual destructor — the base
  `nanoplat::Launcher` has one, so deletion through
  either pointer dispatches correctly. The platform
  is never destroyed in production, so the raw
  pointers are a test/API contract matter, not a
  production use-after-free.
- `commit()` has no whole-tuple lock, but `note()`
  locks per key and `requestFor()` reads `written_`
  under the same mutex; tuple interleaving and
  `tCommitting` thread-identity are filed against
  `Launcher.cpp` — no separate `written_` data race
  found.
- `launchJson`'s `dual_stack` condition is
  `!facts.docked` only, so a Dual Screen
  monitor-main launch can emit both `output` and
  `dual_stack=1`; the session gates stacking on
  two-panel arrangement (`panels && dual_stack`),
  so the combination is inert. As documented.
- Same-basename twin: firmware
  `nano/platform/firmware/Launcher.h` (28 lines)
  vs this file (535). Quoted-include directory
  search gives each platform TU its own, no shared
  TU includes `"Launcher.h"`, and same-basename
  twins are the tree's convention
  (`sources.d/*.txt`). Not a defect today; the
  include census's `missing:Launcher.h` entries are
  the cost.
- Header hygiene: `#pragma once`, includes what it
  uses (`<optional>`, `<functional>`, `<map>`,
  `<vector>`, `<memory>`, `<cstdint>`), compiles
  standalone with its include paths. The heavy
  transitive surface (`ControlKeys.h`,
  `NanoEmuDefs.h`, `NanoJson.h`, `NanoPlatform.h`,
  `thimsy/padd_protocol.h`) is types actually named
  in signatures; the test-export breadth is filed.
- `quickResume`/`resumeLoad` are copied into every
  plan, including non-RetroArch ones; consumers
  (`prepareRun`'s autosave key, the append config)
  gate on `plan.retroarch`, so the over-copy is
  inert today — a reader of the plan alone would
  misread it, noted here rather than filed.

## Gaps

Static review: header read in full at base and tip,
contract claims checked against `Launcher.cpp` at
both, header syntax-checked from an extract. No
launcher test binary was built or run for this
file (the suite's coverage is the filed
`launcher_test.cpp` review), nothing on device,
and the tip's parked-launch surface was assessed
by diff, not exercised. Extract cleaned up.
