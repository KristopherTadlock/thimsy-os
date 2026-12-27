# Adversarial review: `linux/src/thimsy-padd/src/core/Router.h`

Reviewed at queue base `373eaef6` (498 lines). At linux-next tip
`3f3bc53d` the file is 604 lines: the OA-85 player-slots rewrite
(`Mirror` → per-player devices, `PadSlots.h`, slots file, assign/
identify/vibrate) replaces the mirror/merge surface. The contract
findings below — callback reentrancy/lifetime, silent default host
methods, unenforced lifecycle, unstated time domain, bare-int identity
domains — are unchanged in the tip header (same `RouterHost` defaults,
same raw `host_`, same `nowNs` parameters, same void entry points).
Review only — no fixes. Static review plus a standalone syntax check
of the header from a base extract (clean); nothing built or run, no
device. Deduped against the `Router.cpp` review (lifecycle enforced by
callers, handle collision on fast restart, tap-request looseness,
deadline coverage, mirror-creation failure), the padd `main.cpp`
review (store-`set` failures ignored, mouse-device creation failure
invisible) and the mirror/merger/hotkey-router reviews; extensions
are marked.

## Architecture verdict

The seam is right and the file doc is unusually exact where it speaks:
the hardware-free decision half behind `RouterHost`, the shared
`PlayerPlan` rule imported from `nano/NanoPadMerge.h` rather than
respelled, the intercept lease's ordering (host first, devices let go,
hotkey layer, mirror key), handle rationale, and per-method comments
that state ordering against publication. Copy is deleted, the host
destructor is virtual, and the header compiles standalone.

The weaknesses are the contract edges the documentation doesn't reach:
what a host callback may do, which host methods are actually optional,
what order the entry points must be called in and how often, what
clock `nowNs` is, and which of the five bare-`int` identity domains
each parameter is in. A new host can satisfy the compiler while
missing load-bearing behaviour, and a host that calls back into the
router from a callback — a natural shape — corrupts it.

## Medium

1. **No reentrancy, threading, exception or lifetime contract for host
   callbacks.** Every `RouterHost` method is called synchronously from
   inside a router call, several with router state mid-transition and
   references held across the call: `startMirror` holds `PadRec& p`
   across `createMirror`, `padState` and `mirrorEvents`;
   `externalEvent`/`syncExternal` hold `PadRec&` across
   `mirrorEvents`/`emitPad`; `showPlayers`, `propagateTriggerChord`
   and `applySettings` iterate `pads_` across `lights`/`mirrorEvents`.
   The header never says a callback must not call back into the
   router, yet the natural host reactions invite it — a mirror
   creation failure reporting the pad gone, `interceptChanged`
   grabbing keyboards and draining their events, a store `set`
   watcher delivering `applySettings` synchronously. One reentrant
   `padLeft` erases the `PadRec` a caller frame still references; a
   reentrant `padArrived` mutates `pads_` under iteration. Threading
   is likewise unstated (the daemon is one epoll thread plus a store
   watcher, per `main.cpp`'s own comment — the header doesn't say the
   watcher must marshal). `host_` is a raw pointer with no non-null
   or outlives-the-router statement, and the implicit destructor
   neither clears the published players nor destroys mirrors: shutdown
   order (`clearPlayers`, device teardown, host death) is entirely
   the caller's to invent. A host callback that throws (allocation in
   `get`/`set` alone) unwinds through half-applied transitions —
   `PlayerPlan` already mutated, devices not yet — with no stated
   policy.

2. **Load-bearing host methods default to silent no-ops.** Only
   `padEvents`, `mirrorEvents`, `get`, `set`, `summonTap`,
   `createMirror` and `destroyMirror` are pure virtual. Of the
   defaulted rest, some are genuinely optional (`lights`, `chord`,
   `route` are log/LED only) and some have documented fallbacks
   (`stage` false → quit-game, `hotkeyProfiles` false → built-in
   profiles), but `interceptChanged` (the keyboard grab),
   `deadline` (every hold/tap/sequence timer), `mouseDevice` (the
   virtual mouse's existence), `abandonPad` (a forgotten pad stays
   grabbed and hidden from games), `mergedChanged` (force-feedback
   routing) and `padState` (adopt state; failure shape already filed
   in the `Router.cpp` review) all silently do nothing or report
   failure if a host forgets them. The compiler is satisfied either
   way. This is not hypothetical: the replay host overrides neither
   `interceptChanged` nor `deadline`, so the goldens structurally
   cannot see the keyboard grab or the deadline values (the deadline
   half is filed in the `Router.cpp` review). `toggleShader`'s default
   is worse than a no-op: it does the synchronous store
   read-modify-write the comment says the daemon must do off its loop
   because a persist write waits for the disk — a host that forgets
   the override blocks the input loop on flash, and the RMW races any
   other writer of the same key.

3. **Lifecycle is prose, and second calls are silently destructive**
   (extension of the `Router.cpp` review's verdict). `begin` is
   documented "before any pad is placed" and `attachSource` "after
   the pad was made", but every entry point returns `void` and none
   checks state. `attachPad` twice replaces `merger_` wholesale: the
   previously returned `const Layout&` dangles, a merged pad's
   attachment is lost while `plan_` still says merged, and
   `padReady_` stays true. `padReady` twice re-applies settings and
   republishes. `begin` twice reseeds the handle counter (departed
   handles reissued, against `handleOf`'s never-again wording),
   swallows any assign request written since the first `begin` as
   "an earlier padd's", and forces Mouse Mode off again. In the other
   direction, `attachSource` before `attachPad` is silently dropped,
   `padEvent`/`syncSource`/`dropSource` before `attachPad` return
   without even updating `now_` or running actions (so deadlines are
   not republished), and `applySettings`/`tick`/`tapRequest` before
   `padReady` partially work against a half-built router — the
   pre-`padReady` daemon order the `Router.cpp` review found
   untested. Nothing distinguishes "called in the wrong order" from
   "nothing to do".

4. **The time domain is never stated, and timeless calls strand
   work.** Every timed entry point takes `int64_t nowNs` with no
   clock named, yet the implementation assumes a specific one:
   `begin` seeds handles from "seconds since boot" and the
   function-hold publication is documented in the `.cpp` as
   `CLOCK_MONOTONIC` ms derived from the same values. A host passing
   wall-clock, process-relative or trace time (the replay passes trace
   time, with `begin(0)` special-cased in the comment) gets wrong
   handle seeding and a wrong `fn_hold` timestamp, and a
   non-monotonic step backwards is nowhere refused. Conversely,
   `attachPad`, `attachSource`, `clearPlayers`,
   `setBrowserLowMemory`, `tapConnected` and `rumbleTarget` take no
   time and do not run actions or republish the deadline, although
   `RouterHost::deadline` is documented as called "after every call
   that may change it": anything the key hook queues during
   `attachSource`, and any deadline change from those calls, waits
   for the next timed call. `nextDeadlineNs()` itself doesn't state
   the −1-for-none convention that only the host callback's comment
   carries.

## Medium-low

5. **Five identity domains, all bare `int`.** Pad id (host's), handle
   (published), player number, controller (player number, or
   `Chords::kBuiltIn` for built-in and merged together), source index
   and tap client are all `int`, and the header warns about the
   confusion in exactly one place (`assign`: "the host's id, not its
   handle"). `lights(id, player)`, `chord(a, player)`,
   `summonTap(player, …)`, `mirrorEvents(player, …)`,
   `createMirror(id, player, …)` and `RumbleTarget::id` transpose
   silently. The unknown-value conventions differ per accessor and
   some are ambiguous: `playerOf` 0 for unknown, `handleOf` −1,
   `isMerged` false for unknown and known-unmerged alike,
   `mirror(1)`/`hasMirror(1)` always null/false even while a merged
   pad *is* player 1, and `padIdentity(1)` always returns the
   built-in pad's identity whether or not the merged pad is the one
   being summoned for.

6. **The file doc has drifted behind the class.** The top comment —
   the contract a new host author reads — never mentions Browser
   Mode, Custom Button Actions, the Back-hold go-home, Keep Running
   or the two-finger tap, all of which the class now owns; the Mouse
   Mode paragraph omits the browser-active condition `updateMouse`
   also requires, and the settings paragraph's list omits the
   browser key, button-action rules and `keep_running` (the last
   already filed as unwatched). Relatedly, the header never tells the
   host which store keys it must watch to know when to call
   `applySettings`: the read set is spread across `Router.cpp` and
   the protocol header, so a host whose watch list misses a key
   leaves the router stale with no signal — the contract is "call it
   on any watched key" without the list being part of this interface.

## Low

7. **Contract small print.** Out-parameter nullability is unstated
   (`createMirror`'s `eventNode`, `padState`'s `keys`/`abs`,
   `hotkeyProfiles`' `out` — the router always passes addresses, a
   host implementation may assume it, but nothing says so, nor
   whether `eventNode` is cleared on failure). `stage` takes a
   stringly-typed verb (`"close"`, `"close now"`, `"ra <COMMAND>"`,
   `"overlay-reset"`) with no constants in the interface, so a typo
   is a runtime "could not be sent". `summonSeq_` is `int32_t`
   incremented per summon with signed-overflow UB at 2^31.
   `attachPad`'s returned `Layout&`, `merger()`, `mirror()`,
   `hotkeys()`, `mouse()` and `browser()` expose internals with no
   stated invalidation point. The header includes twelve core headers
   plus `NanoPadMerge.h` — most are needed for by-value members, but
   `Merger`/`Mirror` sit behind `unique_ptr` and could be
   forward-declared, so every includer recompiles on any core change.

## Checked / cleared

- The seam itself: hardware-free core, daemon/replay behind one host
  interface, shared `PlayerPlan`/rumble/back-hold rules imported not
  respelled; replay drives the same object the daemon runs.
- Intercept lease semantics and ordering as documented (lease before
  summon record, last lease off in the same call, mirror key written
  last, rumble left playing).
- Handle rationale and the assign-by-handle design (collision shapes
  filed in the `Router.cpp` review, not re-raised).
- Copy deleted, virtual host destructor, header compiles standalone
  from a base extract; `RumbleTarget::motor()` and the
  `found`-callback shape (empty `std::function` is handled).
- Already filed, cited not re-raised: store-`set` failure invisibility
  and mouse-device creation failure (padd `main.cpp` review);
  pre-`padReady` order coverage, deadline test thinness, tap-request
  looseness (Router.cpp review).

## Gaps

Static review plus standalone syntax check only; no test binary built
or run, nothing on device. Whether the daemon's store watcher ever
delivers `applySettings` on a second thread, and whether any current
host callback reenters, was assessed from the interface and call
sites, not traced through `main.cpp`'s loop. Tip assessed by diff of
the header, not by running tip tests.
