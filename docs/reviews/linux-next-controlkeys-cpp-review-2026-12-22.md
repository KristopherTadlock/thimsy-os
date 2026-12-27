# Adversarial review: `nano/platform/linux/ControlKeys.cpp`

Queue base `373eaef6` (381 lines, review #463). At linux-next tip
`37b9da6ac` the file loses three rows (`park_restart`, the two
`drastic_nano.start` refusals, from the DraStic-wrapper removal) and
`ControlKeys.h` two comment lines; the fragments and all logic are
unchanged, so every finding stands at tip (finding 2 loses its
`park_restart` example there). Review only; no fixes.

Evidence: full read of the file, `ControlKeys.h`, all five present
`controlkeys.d/*.inc` fragments (`powerlong.inc` is named in the
`__has_include` list but absent), the observer/store semantics in
`nano/compat/src/properties.cpp` (synchronous announce on the
writer's thread, same-value writes announced, external writes via
the watch), `main_linux.cpp` install/setLaunchHandler/uninstall
order (home and overlay), the launch handler in `Launcher.cpp`
(`inCommit()` refusal of external triggers), the session's request
dedupe (`core/Requests.cpp`: same seq+body ignored), callers of
`controlkeys::sessionRequest` (Power, Launcher, SysSeams, Volumes,
ControlCenter, ShaderCompile, RescueLinux, LinuxPlatform), shared
writers of the trigger keys (`NanoMenuInput.cpp` dosleep,
`NanoMenuOverlay.cpp` fixedperf, the Linux/firmware Updater
prestage), `controlkeys_test.cpp` (250 lines, 16 tests) and
`tools/nano-tree/tests/test_control_keys.py` +
`nanotree/controlkeys.py` (table/JSON agreement, duplicate rows).
Extracted at base with the fragments, compiled on this VM against
stub property/log/observer headers preserving the announce
semantics; a probe harness reproduced findings 1, 2, 3 and 6.
Extracts cleaned up after landing.

Deduped against PR #160, cited not re-raised: the unauthenticated
property store itself (any nano-group process, games included, can
write `sys.thimsy.session.request` or these trigger keys directly —
the laptop-pass critical; finding 1 is the distinct consequence
that a trigger the launcher *refuses* still blocks Nano's own),
compat-properties (observer announce/snapshot semantics), launcher
(`inCommit`, handshake snapshot restore of truncated values),
linux-settings / settings-sys-test and input-policy (settings rows
and summon routing), test-controls-linux (`.inc` fragments unscanned
by that checker), linux-updater (prestage/update path).

## Verdict

The seam is the right shape: shared Nano keeps writing Android
control keys, this Linux-only file translates them behind
`addPropertyObserver`, fragments let packages replace rows without
editing the base table, exact rows override wildcards, and the
Python registry test keeps C++ table, fragments and JSON in
agreement. The centre works (sleep/wake/perf/launch/first-frame/
refusals all routed and tested). The weaknesses are failure and
lifecycle semantics the happy path hides: the launch debounce is
recorded before the handler's outcome is known, resets are written
before the action they guard and failures are swallowed, and
`uninstall()` does not actually uninstall the handlers. Nothing is
memory-unsafe in the table machinery; the failures are lost or
duplicated power/launch/update requests.

## Medium

1. **The launch debounce is recorded before the handler runs, so a
   refused or default-handled trigger poisons Nano's real launch
   for 3 s.** `fireLaunch` (`:275-289`) writes `gLastLaunch` /
   `gLastLaunchMs` under `gMu`, then calls `h.launch(req)`; the
   handler's outcome is never consulted. Two reachable refusals:
   (a) before `setLaunchHandler` in `main_linux.cpp` the default
   handler only logs (acknowledged G7-launch-b), and in the overlay
   process it always only logs; (b) `launchFromHandshake` refuses
   any trigger not written inside Nano's own `commitLaunch()`
   (`inCommit()`), i.e. exactly the external write the design
   distrusts. Either one, with the handshake keys already in the
   store (they persist across launches), makes Nano's genuine
   commit of the same game within `kLaunchDebounceMs` (3000) return
   early in `fireLaunch`: the handler is never called,
   `app_launched` is never set, no launch is queued, and the menu
   thread's exit path waits and then exits as no-launch.
   Probe-verified: refused trigger, real handler installed, same
   keys 100 ms later → `launched=0`. The same poisoning applies if
   the handler throws (announce catches it in `properties.cpp`) or
   fails to queue. Debounce should be recorded on acceptance, or
   keyed to the committing writer, not to any observed trigger.

2. **Reset-before-action with swallowed failures loses requests.**
   `onWrite` (`:321`) writes the row's reset (`dosleep`/`dowake`/
   `park_restart`/`ota.prestage` → `0`) before dispatching, and
   ignores `property_set`'s result; `defaultSessionRequest`
   (`:171-179`) likewise only logs a failed write of
   `sys.thimsy.session.request`. So one failed store write (IO
   error, full tmpfs) turns `dosleep=1` into `dosleep=0` with no
   `sleep` request and no retry — the trigger that could be
   re-observed is already cleared, and the shared writer
   (`NanoMenuInput.cpp`) has moved on. Probe-verified:
   request-key write forced to fail → `dosleep=0`, request empty.
   The mirror failure is also silent: if the reset write fails,
   the trigger stays `1`, and because the store announces
   same-value writes, the next identical write re-fires the action
   (duplicate sleep/update; for prestage the fragment's own
   comment says the reset is what makes the next staging a
   change). `firstFrame` (`:291-301`) has the same shape in
   miniature: `gFirstFrameSeen` latches before either
   `property_set`, so one failed write leaves
   `sys.thimsy.nano.first_frame`/`sys.boot_completed` unset for
   the process's life, gating Nano's idle/scan/real-sleep on a
   boot that never completes.

## Low

3. **`uninstall()` removes observers but leaves the handlers
   installed.** It swaps out `gObserverIds` (`:368-374`) and never
   clears `gHandlers`, so `sessionRequest()` after uninstall
   still calls the previously installed custom handler instead of
   the documented default, and `setLaunchHandler` keeps mutating
   the dead registration. Probe-verified: custom handler called
   once after `uninstall()`, request key untouched. Production
   installs the default handler, so this is benign there; for any
   embedder/test installing a capturing handler it is a
   use-after-free shape, and an in-flight `onWrite` (announce
   snapshots observer functions in `properties.cpp`) likewise
   still acts after `uninstall()` returns. The 16 tests never
   assert post-uninstall behaviour.

4. **Locking is reentrancy-hostile in two places.**
   `defaultSessionRequest` holds the non-recursive `gRequestMu`
   across `property_set(kRequestKey)`, which synchronously
   announces to every observer of that key on the same thread; any
   such observer that calls `controlkeys::sessionRequest` (the
   public API a dozen modules use) or writes a Session control key
   deadlocks the writer thread. No current observer does this
   (Launcher/SysSeams request observers only record), so it is
   latent. `install()` (`:348-359`) holds `gMu` while registering
   observers one by one: a concurrent write to an early-registered
   key runs its reset immediately, then blocks in `handlers()` /
   `firstFrame()` / `refuse()` until registration finishes —
   resets and actions of one write straddle the install boundary,
   and the store's watch thread stalls behind it.

5. **The Hook action is dead code with live hazards.** No active
   row uses `Action::Hook`: `controlkeys.d/sys.inc` replaces both
   fixedperf Hook rows with Session rows precisely because the
   family hook must run as root, yet `defaultRunHook` /
   `familyHookPath` (`:190-228`) remain, running `sh <hook>
   <action>` as Nano, detached, one unbounded thread+child per
   write, inheriting Nano's full environment. Its `static bool
   logged` is read/written unsynchronized from concurrent writer
   threads (a data race if a Hook row ever returns), and
   `std::thread` creation failure throws into the announce path.
   `familyHookPath`'s traversal check itself is sound (single
   component: `/` and leading `.` rejected, argv exec, no shell
   interpolation of the action), but a future Hook row would
   silently get unprivileged, uncoalesced, untested execution.
   Either delete the seam or gate it like the session's perf path.

6. **`nextRequest` resets the sequence to 1 on any malformed
   current value.** `:331-340`: a non-numeric, colon-less, or
   19+-digit prefix yields `1:<verb>` (probe-verified, including
   `1234567890123456789:sleep` → `1:sleep`). The session ignores a
   request repeating the last seq+body, so if the request key is
   ever corrupted or written by another process (the store is
   group-writable; see dedupe), the next genuine request with the
   same verb as the session's last handled `1:<verb>` is silently
   dropped, and sequence monotonicity — the only ordering the
   single-key mailbox has — is lost without a log line. The
   sequence test covers four well-formed cases only.

7. **Test gaps line up with the findings.** `controlkeys_test.cpp`
   pins routing, exact-over-wildcard, refuse-once-per-key and the
   happy-path debounce, but has no failure injection (store write
   failure, handler refusal/throw), no post-uninstall or
   reinstall-with-different-handlers case, no concurrent-writer or
   reentrant-observer case, and `RowsAreWellFormed` checks only
   `kControlRows`, not the fragment rows actually in force
   (duplicate/agreement coverage exists only in the Python
   registry test). `defaultRunHook`/`familyHookPath` have no test
   at all, consistent with finding 5.

## Cleared

Exact-over-wildcard suppression and fragment replacement semantics
(wildcard fragment replaces wildcard base; exact fragment leaves
the wildcard for other values; `nano_action` reboot/shutdown/
safemode route, android/recovery refuse once per key —
probe-verified); table/fragment/JSON agreement and duplicate-row
detection in `test_control_keys.py`; launch snapshot reads all nine
handshake keys and debounce correctly coalesces the intended
`do_launch` + `nano_retroarch` pair; in-process session sequence
is serialized by `gRequestMu` and increments from the key's current
value across Nano restarts; summon keys accepted as state,
performance-mode values routed with unknown values kept,
fixedperf routed to the session not a Nano hook; hook argv has no
shell injection and the family component cannot traverse;
`activeRows` magic-static initialization and the sentinel row
count; refused values are length-bounded by the store (91 bytes).

## Gaps

Probe used stub headers preserving announce semantics, not the real
ConfigStore/watch thread, so cross-process timing (external write
announced on the watch thread vs Nano's commit thread) was reasoned
from `properties.cpp`, not raced live. No device run: whether
`app_launched`'s absence after finding 1 exits as no-launch or is
recovered by the session was traced in `Launcher.cpp`/`main_linux`
only. Store-write failure modes (finding 2) were forced in the
probe; how often the real store returns IO errors on tmpfs was not
measured. Tip delta was read via relay diff, not re-probed.
