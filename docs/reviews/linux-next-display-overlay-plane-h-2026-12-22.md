# Adversarial review: `nano/platform/linux/display/DisplayOverlayPlane.h` (446 lines)

Reviewed at queue base `373eaef6`; byte-identical at linux-next tip
`e3bf46149` (tip and PR #160 head verified via relay), so all findings
stand at tip. Review only, no fixes, no merges.

Dedupe: the `DisplayOverlayPlane.cpp` review already filed the
concentration of responsibilities, generation crossing on queued jobs,
detach state, timeout clamp/default drift, `predictSize`'s
disconnected-output and fabricated-mode-facts problems, unbounded
queues, shot-fd size, send-path ordering/EAGAIN, protocol duplication
without a conformance harness (including this header's overclaim that
the test checks the hook's lines), launch.json scraping, hello/version
enforcement, dimension validation, the half-seam `Options`, the global
fence waiter and raw-pointer singleton, relayout check-then-act, and
free-text mirrors. The `overlay_plane_test.cpp` review filed the
fakes' blindness (failure, linear set, pause-off, reconnect, peer
credentials, thread affinity, no count floor). The
`OverlayPlaneEgl.cpp` review filed context identity/teardown,
import-incapable attach, frozen-frame honesty, texel exactness,
render-node fallback, canvas-rebind asymmetry, Gpu lifecycle
preconditions, and the fence-fallback watchdog. Cited, not re-counted.
Below is new or materially extended for the header itself.

Evidence: static review of the header, its implementation, and its
includers (`OverlayLayer.cpp`, `ControlCenter.cpp`,
`DsLayoutPlaces.cpp`, `EglWraps.cpp`, `main_linux.cpp`,
`overlay_plane_test.cpp`). A base extract syntax-compiles standalone
(`g++ -std=c++17 -fsyntax-only -Wall -Wextra` with the base
`thimsy/padd_protocol.h`). Nothing executed; no device/hook run.

## Verdict

The header is unusually well commented — the top block (`:19-55`) is a
real contract summary, thread ownership is stated up front, and the
seam shape (pure protocol/`Buffers`, `Gpu` interface, injected
`Options`) is the right architecture. The weaknesses are that the
contract is prose where the types could carry it, and the prose is
incomplete or wrong at exactly the joins a second caller would rely
on: which thread each entry point and callback runs on, what the
sentinel values mean and when they resolve, which states are
representable, and what the process singleton's several accessors
each promise. One header also serves five different audiences
(protocol, buffers, GPU, layer, process, plus an unrelated EGL-wrap
switch), so every includer pays for all of it.

## Medium-high

1. **The thread/callback contract is wrong in one place and missing
   in the rest.** The `Gpu` comment says every call but `waitFence`
   is made on the render thread with Nano's context current
   (`:252-253`); in fact `dropFence` is also called on the link
   thread after a wait (`DisplayOverlayPlane.cpp:1170`), and the
   `Gpu` destructor runs on whichever thread calls `detach()`,
   replaces the Gpu in `attach()`, or destroys the layer. A `Gpu`
   implementation that believed the header (context-affine fence
   destruction, thread-local state) breaks; the test fake is
   mutex-guarded and records no thread ids, so nothing catches it
   (test review, finding 7). Beyond `Gpu`: `start()` is "any thread,
   once" (`:331`), `requestShot()` any thread (`:356`), state
   getters any thread (`:364`) — but `stop()`, `sendVerb()`,
   `setActivity()`, `setOpaque()`, the destructor,
   `enableOverlayProcess()`/`stopOverlayProcess()`, and every
   `Buffers` method carry no thread statement at all, and `Buffers`
   ("Pure", `:175`) is not internally synchronised, which "pure"
   does not say. The `Options` callbacks are worse: only `relayout`
   (link thread, `:311`) and `shotSink` (link thread, must not
   block, `:317-319`) name a thread; `stageSend`, `setKey`, and
   `nowMs` name neither thread, lock state, nor reentrancy rules.
   Concretely, `nowMs` is called with `mu_` held (e.g.
   `requestShot`, `setActivity`), so a clock callback that queries
   `connected()`/`path()` deadlocks; `enableOverlayProcess` holds
   the process mutex across construction and `start()`, which calls
   the injected `setKey`, so a `setKey` that consults
   `overlayProcess()`/`processPlane()` deadlocks on the
   non-recursive mutex; `shotSink` under `mu_` was already filed
   from the implementation side. Nothing states whether callbacks
   or `Gpu` methods may throw — a throw out of a link-thread
   callback terminates the overlay. Fix shape: a per-entry-point
   thread/lock/reentrancy table in the header, `dropFence` moved
   into the any-thread column (or the wait/drop pair split), and
   callbacks documented as non-throwing and non-reentering, or the
   locks dropped around them.

2. **The process singleton's accessors disagree about what "the
   overlay" is, and a bad first enable is permanent.**
   `enableOverlayProcess(options, factory)` returns true once the
   socket serves (`:414-416`), even with an empty `factory`;
   `overlayProcess()` then returns false forever (it also requires
   the factory, `:418`), so `OverlayLayer` refuses every create —
   while the socket is live, the hook connects, and
   `requestShot()` (which checks only the plane, `:425-427`) works.
   A second `enableOverlayProcess` with a real factory is silently
   ignored because a plane already exists (implementation review,
   finding 13, extended here): the process is stuck serving a plane
   it claims not to have, until `stopOverlayProcess()`. Same shape
   if the plane is stopped directly through `processPlane()->stop()`:
   a later enable returns `started() == false` and ignores the new
   options/factory rather than serving again, contradicting "false
   when overlay.sock cannot be served". Production passes
   `createEglGpu` once, so this is API fragility, not a live path —
   but the header presents five accessors (`enable`, `overlayProcess`,
   `processPlane`, `processGpuFactory`, `requestShot`,
   `stopOverlayProcess`) with no stated invariant tying them
   together. Require a non-empty factory at enable, or make
   `overlayProcess()` mean exactly "a plane is serving".

3. **`Buffers::made()` frees buffers the hook may still hold, and
   the epoch that guards queued frames wraps.** `made(first, n)`
   (`:183-185`) resets the whole set — including `Sent` buffers
   whose `frame` went out and whose `release` has not come back —
   to `Free`/`Absent`. The epoch bump stops a queued frame for the
   old buffer being sent, but nothing stops `take()` handing the
   same index to `present()` to redraw while the hook is still
   scanning the previous frame from that index; the release rule
   the class comment cites (`:175-177`) is exactly what `made`
   bypasses. In production this needs a `buffers`/`alloc`
   replacement for a set with frames outstanding, which the
   protocol does not forbid the hook from sending. Separately,
   `epoch_` is `uint32_t` (`:201`): a peer flooding `buffers` lines
   (unbounded jobs, implementation finding 5) cycles an index's
   epoch back to a queued frame's value after 2^32 replacements,
   and `signalled()` then accepts the stale frame as current.
   `tick_`/`freedAt_` are 64-bit; the epoch is the odd one out.
   `made` with an invalid `first` or `n` outside 1..`kSetSize` is
   silently ignored or clamped, and `dropped(active)` leaves
   `active_` pointing at an absent set while `dropAll()` resets it
   to 0 — none of which the header states.

## Medium

4. **`Options` is five sentinels with unstated resolution times.**
   Empty `sockPath`/`stagePath` mean env/default, `firstFrameTimeoutMs
   <= 0` means launch.json, `allowUid == 0` means `getuid()`, empty
   `shotSink` means the default writer in the overlay process but
   "nothing in tests" (`:294-320`). Three concrete gaps: (a) the
   env vars and launch.json are read in the constructor, not in
   `start()`, so an `Options` built early and started late serves
   the stale socket path and timeout — the header never says when
   resolution happens, and `sockPath()` (`:372`) returns the
   resolved value with no hint it was frozen at construction;
   (b) `allowUid == 0` conflates "unset" with root, and root peers
   are always allowed regardless, so there is no way to express
   "only this uid, not root" or to allow two uids — peer identity
   is one uid plus an unconditional root bypass, stated only in
   the top comment (`:24`); (c) an empty `stageSend`/`setKey`/
   `nowMs`/`relayout` silently becomes the production default, so
   a test that forgets one injection talks to the real stage,
   store, clock, or SIGTERM — the half-seam problem filed from the
   implementation side, visible here as indistinguishable
   "default" vs "forgot".

5. **Invalid states are representable throughout the pure layer,
   and several are silently coerced to a plausible wrong answer.**
   `parseLine` dereferences `out` before checking `line` for null,
   so `parseLine(line, len, nullptr)` crashes while a null `line`
   is handled — the header (`:147-150`) states neither precondition.
   The writers validate nothing: `frameLine(-1)`, `shotLine(0)`,
   and `buffersLine(1, 99, 0, 0, 0, 0, 0, alpha)` all produce lines
   the hook's parser must reject, and `alphaName` maps any
   out-of-range `Alpha` cast to `"premult"` instead of failing.
   `Msg` (`:125-145`) is a variant bag whose field validity exists
   only in comments: `n` is a buffer count or a sample side, `text`
   is path words or a shot-failure reason, shot success vs failure
   is discriminated by which of `w/h/pitch` vs `text` is set, and
   `alpha` defaults to `Premult` so "absent" and "premult" are the
   same value. `mirrorsFor` trusts a fabricated `Msg` completely:
   a `Target` with any text but `"composition"` publishes
   `"surface"`, and a `Shader` with empty text publishes an empty
   status, an empty reason, and `renderengine.active=gl`.
   `renderForm` likewise accepts any cast `Path`/`Alpha`. None of
   this is reachable from `parseLine` output today; it is the
   header offering a pure layer whose inputs it does not constrain,
   in a file whose other pure layer (`Buffers`) silently ignores
   invalid indices instead — two opposite conventions, neither
   stated.

6. **`Size`/`Layout` identity is inconsistent, and `predictSize`
   can return a size nothing else accepts.** `Size` is signed `int`
   (`:210-213`), `Layout` and `Msg` dimensions are `uint32_t`, and
   the cast between them was filed from the implementation side.
   Header-side: `parseSize` caps at 16384 and rejects 0, but
   `predictSize` (`:232-240`) reads sysfs modes with no cap at all
   and casts `unsigned` width/height to `int`, so a mode above
   2^31 (or merely above 16384, e.g. an 8K preferred mode) returns
   a negative or uncarriable size that `attach()` then refuses or
   tries to allocate as a canvas, and that `sizeText` renders as
   `"-1x0"` — a string `parseSize` rejects, so the round-trip the
   pair implies does not hold. `sizeText` of any negative or zero
   `Size` similarly produces text its sibling refuses. The
   640x480 fallback is documented for "nothing found" but not for
   "found something implausible", which is the case a docked 8K
   output actually presents.

7. **One header, five audiences, and the private state is part of
   every includer's compile.** Protocol lines, mirrors, `Buffers`,
   size prediction, the `Gpu` interface, `PlaneLayer`, the process
   singleton, and — appended after the namespace closes — the
   unrelated `eglwraps::setSurfacelessDefault` switch (`:437-446`,
   whose ordering rule "main_linux sets it before any EGL call" is
   unenforced and whose header home is this file only because
   `EglWraps.cpp` needed somewhere to declare it). Includers:
   `ControlCenter.cpp` wants only `requestShot()`,
   `DsLayoutPlaces.cpp` only `predictSize` (placement filed from
   the implementation side), `EglWraps.cpp` only the bool,
   `main_linux.cpp` the options plus the bool. All of them compile
   `<thread>`, `<mutex>`, `<condition_variable>`, `<deque>`,
   `<functional>`, and `thimsy/padd_protocol.h` — the last for the
   single `kPathKey` alias (`:84`), while `kKeyValueMax = 91`
   (`:99`) re-declares the same store limit that header already
   publishes as `thimsy::padd::kValueMax`, free to drift from it.
   `PlaneLayer`'s full private layout — mutex, condition variable,
   thread, both deques, every state field (`:381-410`) — is in the
   header, so any state change recompiles every includer and the
   class's size/layout is visible to callers that only hold the
   raw pointer. `Job`/`Out` being incomplete types in
   `deque<unique_ptr<...>>` members is handled correctly
   (destructor out of line), but it means no includer can
   value-construct or destroy a `PlaneLayer` without linking the
   implementation — unstated.

## Medium-low

8. **Smaller contract gaps.** `kLineMax = 256` (`:109`) reads as a
   maximum length, but `parseLine` rejects `len >= kLineMax`, so
   the longest accepted line is 255 — and the writers truncate at
   the same boundary (filed from the implementation side).
   `parseLine` returning one `false` for both "unknown verb,
   ignore" and "known verb, malformed" makes the two
   indistinguishable to any caller that wants to log or count
   protocol violations; the header (`:147-150`) presents this as
   the design. `Gpu::fence()` returning `nullptr` conflates "no
   fence support, work finished" with creation failure (the
   watchdog consequence was filed in the EGL review); there is no
   way for the caller to tell a healthy fence-less GPU from a
   failing one. `allocTargets`' failure outputs — whether `fds`
   may hold fds the caller must close on `false`, whether `out`
   is touched — are unstated in the header (`:266-269`); the one
   caller closes any returned fds and drops the set, which is the
   safe reading, but a second `Gpu` implementation has only that
   caller to learn it from. `started()` (`:371`) means "link
   thread running", not "socket serving" or "hook connected", and
   sits next to `connected()` with no comment distinguishing them.
   `enableOverlayProcess` taking `Options` by value and
   `processGpuFactory()` returning the factory by value are fine,
   but the factory's invocation thread and the `void*`
   display/context lifetime are unstated (context identity filed
   in the EGL review).

## Checked / cleared

- `#pragma once`, copy deleted on `PlaneLayer`, `unique_ptr<Gpu>`
  ownership, `GameFollow` forward-declared behind `shared_ptr`,
  `Job`/`Out` incomplete with out-of-line destructor — the
  mechanical C++ is right, and the header syntax-compiles
  standalone against the base padd protocol header.
- `parseLine` resets `*out` before parsing, so a failed parse
  leaves `Kind::Unknown` with default fields, as the header
  promises; index/count/modifier bounds are enforced in the
  parser (implementation review, cleared list).
- `Buffers` accessors bounds-check indices in the implementation
  (`state`/`epoch` return `Absent`/`0` out of range;
  `signalled`/`released` ignore invalid indices) — the behaviour
  is safe, it is just not in the header (finding 3).
- State getters (`connected`, `path`, `bufferSize`,
  `relayoutWanted`, `carriedSize`, `shotPending`, `started`) all
  lock `mu_`; `sockPath_` is immutable after construction, so the
  unlocked `sockPath()` is sound.
- `kPathKey` is aliased from the padd contract header rather than
  re-typed — the intended sharing direction; finding 7 is that
  `kKeyValueMax` did not get the same treatment.
- The top comment's claims about heartbeat, mirrors, shot timeout,
  and sample flow match the implementation; the one overclaim
  (test checks the hook's lines) was already filed.

## Refactors, leverage order

1. **Write the thread/lock/reentrancy contract down and make it
   true**: per-entry-point table, `dropFence` in the any-thread
   column, callbacks non-throwing/non-reentering or invoked
   unlocked, `Buffers` synchronisation stated. (Finding 1.)
2. **One singleton invariant**: require a factory at enable (or
   drop it from `overlayProcess()`), define re-enable after stop,
   and state what each accessor promises. (Finding 2.)
3. **`Buffers` release rule enforced in the type**: `made()` must
   not free `Sent` buffers (keep them `Sent` until `release`, or
   refuse the replacement), 64-bit epoch, invalid `first`/`n`
   stated. (Finding 3.)
4. **Resolve `Options` at `start()`, name the defaults, and make
   peer identity explicit** (allow-list without the unconditional
   root bypass, or document the bypass as policy). (Finding 4.)
5. **Constrain the pure layer**: writers validate or return
   optional, `Msg` becomes a variant or gains a stated
   parse-only provenance, `mirrorsFor` rejects fabricated shapes,
   `parseLine`'s null contract stated. (Finding 5.)
6. **Cap `predictSize` like `parseSize`** and make
   `sizeText`/`parseSize` round-trip for every `Size` the header
   can produce. (Finding 6.)
7. **Split the header** along its existing banners — protocol +
   mirrors, `Buffers`, `Gpu`, layer, process — move
   `eglwraps` to its own header, alias `kKeyValueMax` from padd,
   and pimpl `PlaneLayer`'s state. (Finding 7.)

Gaps: static review only; nothing executed beyond a syntax-only
compile of a base extract, no device/hook/EGL run, no second-caller
or callback-reentrancy PoC — deadlock and singleton shapes are by
reading the lock scopes. Dedupe by prior report text; whether the
hook ever replaces a buffer set with frames outstanding, and
whether any shipped output advertises a >16384 mode, are assessed
from the protocol and sysfs contracts, not observed.
