# Adversarial review: `nano/compat/src/properties.cpp`

Queue base `373eaef6` (536 lines). At current
`linux-next` tip `3f3bc53d` the file is +59/−3: the
keyboard-bridge (`sys.gammaos.nano.osk_*`) keys get
their own store beside the main one, routed through
the same `announce`/`setProperty`/`serialOf` paths.
None of the findings below is touched by that delta;
they stand at tip. Review only; no fixes.

Evidence: full read of the file, its three Android
headers and `nanocompat/nanocompat.h`, the
`ConfigStore` surface it sits on (`config.h`, and
`config.cpp`'s publish/watch paths), the two host
suites that link it (`properties_test.cpp`,
`system_properties_test.cpp`, read for coverage, not
reviewed here), and the two `init()` callers
(`main_linux.cpp`, `HostPlatform.cpp`). Behaviour
claims were probe-verified by compiling the base
extract (`properties.cpp` + `log.cpp` + libthimsy's
`config.cpp`/`atomic_file.cpp`/`watch.cpp`) with a
driver under ASan/UBSan against scratch stores.
Deduped against the `libthimsy/src/config.cpp`,
`thimsy-prop.cpp` and `config_test.cpp` reviews:
store-internal defects (persist parsing, watcher
mechanics, serial counting inside the store) are
cited only where this file's contract depends on
them, not re-filed.

Verdict: the shape is right — one process-wide store
behind the three Android property dialects, observers
told of every successful set including same-value
sets (Android trigger semantics), serials that move
on same-value sets, waits that poll when the store
is not watching, a never-destroyed state block for
detached threads, and replaced stores kept alive so
a thread that loaded one just before a switch is
safe. The weaknesses are identity and ordering at
the joins: which store a serial belongs to, in what
order observers hear values, what "seen" means for
the global serial, and which store answers when
set-up fails.

## Medium-high

1. **Replacing the store is silent, and a key's
   serial can come out identical over a different
   value.** `init()` swaps `current` and tells
   nobody: no observer call, no global-serial bump,
   no generation wake for any key whose value
   differs between the old and new stores (or exists
   in only one). `serialOf` composes the *new*
   store's serial with the process-lifetime
   `ownSets`, so the two can cancel: probe-verified,
   `sys.probe.swap` set to `1` in store A (serial 3),
   pre-seeded `2` in store B, `init(B)` — value reads
   `2`, serial is still 3, global serial unchanged,
   the registered observer was never called, and
   `__system_property_wait(pi, 3, …)` timed out over
   a value that had changed under it. The header
   says re-`init` is "meant for tests, not for a
   running Nano", but the host platform and the
   suites do exactly this between scenarios, and
   `WaitForProperty` (which re-reads the value)
   survives while the serial waiters Nano actually
   uses (`PropEdge`, the wake thread) do not. The
   same silence covers the open itself:
   `openLocked` registers the store observer and
   starts watching *before* publishing `current`, and
   the observer drops anything whose store is not yet
   current — so changes `startWatching`'s rescan
   publishes, and anything another process writes in
   that window, update the cache and the store serial
   but never reach observers or the global serial.

2. **Observer delivery has no ordering.** `announce`
   snapshots the matching callbacks and calls them
   with the caller's key/value strings, holding no
   lock and re-reading nothing. An observer that sets
   a property (explicitly allowed: "A callback may
   read and set properties") runs a nested `announce`
   to completion before the outer one's remaining
   observers run, and those observers then receive
   the outer, now-stale value. Probe-verified with
   two observers on one key, the first rewriting
   `1`→`2`: delivery order was `first:1, first:2,
   second:2, second:1` — the second observer's last
   word on the key is a value the store no longer
   holds. Two threads setting the same key race the
   same way without any nesting (`trySet` and
   `announce` are not serialised together), so a
   control-key handler can act on values in reverse
   order, and the last announcement need not be the
   stored value. Removal is likewise snapshot-only:
   an observer removed by an earlier callback in the
   same announce is still called for that announce
   (probe-verified), and one added mid-announce never
   hears the set that is already stored.

3. **The global serial does not count changes this
   process sees by reading, and the global wait
   cannot see another process at all without the
   watcher.** `announce` is the only place
   `globalSerial` moves. A read-through `get`/`list`/
   `serial` that discovers another process's write
   bumps the store's per-key serial (config.cpp
   refresh) but calls no observer and does not move
   the global serial — against the header's "counts
   the sets and changes this process sees".
   `__system_property_wait(nullptr, …)` then has
   "nothing to poll" by construction: it re-reads
   only the global serial. Probe-verified with
   `watch=false`: another store wrote
   `sys.probe.ext`, the global wait timed out at
   300 ms, a `GetProperty` then discovered the value,
   and the area serial was still unmoved afterwards.
   Per-key waits survive this (they poll `serialOf`,
   which refreshes), and `WaitForPropertyCreation`
   polls `find`; the global wait — the one the
   parked-HUD loop uses — is the only waiter with no
   discovery path. It works only while the watcher
   is actually running, which is finding 4.

4. **A watcher that fails to start is reported as
   success, forever.** `openLocked` logs
   `startWatching()` failure and returns the store;
   `init()` returns true. Nothing retries. From then
   on other processes' writes reach per-key waiters
   by 20 ms polling (`pollInterval` notices
   `watching()` is false) but never reach observers
   or the global serial (finding 3): on Linux that is
   the session's control keys and HUD keys silently
   dead while Nano believes it initialised watching,
   as `main_linux.cpp` asked. The failure needs only
   an inotify/add-dir refusal at start-up; there is
   no later health check, and `store()` exposes no
   "watching" answer to the platform either.

5. **When set-up fails, a different store answers —
   or none ever does.** Two halves, both
   probe-verified:
   - `init()` failing with no previous store does not
     leave the process storeless: the next property
     call lazily opens the *default* store —
     `THIMSY_PROP_ROOT`, else `THIMSY_PERSIST_FILE`/
     `THIMSY_RUN_DIR`, else the device paths — with
     `watch=false`. Probe: `init` against an
     uncreatable directory returned false, and
     `property_set` then succeeded into the
     `THIMSY_PROP_ROOT` store. On Linux the default
     roots happen to equal `main_linux.cpp`'s
     constants, so this is a silent retry of the same
     roots *unwatched* (finding 4's state, with a log
     line claiming every get gives its default);
     with any of the three environment variables set
     in Nano's environment it is a different store
     entirely, and on the host it quietly undoes
     `HostPlatform`'s decision to refuse to start.
   - The lazy default is tried exactly once
     (`triedDefault`). If that first open fails —
     `/run/thimsy/props` not yet created, a transient
     permission error, a root under a not-yet-mounted
     path — every get returns its default and every
     set fails for the life of the process, even after
     the filesystem is fixed (probe-verified: first
     get with the root under a regular file, blocker
     removed, `property_set` still −1). Only an
     explicit `init()` recovers, and the shared code
     that would call it already ran.

6. **`WaitForPropertyCreation` returns for a key
   that has no value, if it ever had one.**
   `waitCreation` is `__system_property_find`, and
   `find` returns the cached `prop_info` forever
   once made — by an earlier value, by a set, by
   `__system_property_foreach` visiting the key, or
   by clearing it (`setProperty` calls `infoFor` on
   every successful set, including `""`).
   Probe-verified: set `sys.probe.c=1`, clear it,
   `WaitForPropertyCreation(key, 0ms)` returns true
   while the value reads unset. The cleared-key
   handle itself is deliberate Android behaviour
   (the suite pins it); the creation wait built on
   it contradicts its own header ("waits until the
   key has any value") and is history-dependent: the
   same call waits correctly in a process that never
   touched the key. `WaitForProperty(key, "")` has
   the mirror shape — true at once for a
   once-created-then-cleared key, a full wait for a
   never-created one.

## Medium

7. **Embedded NULs truncate identity in the
   `std::string` API.** `SetProperty` refuses a NUL
   in the *key* but not the value: probe-verified,
   `SetProperty(k, "ab\0cd")` returns true and stores
   `ab`. `GetProperty`/`WaitForProperty`/
   `WaitForPropertyCreation` do not check the key at
   all: probe-verified, a key of
   `sys.probe.k\0other` reads `sys.probe.k`'s value.
   The store itself refuses NUL values
   (`InvalidValue`); the truncation happens in the
   `.c_str()` hand-off before it can. A caller
   building keys or values from untrusted text gets a
   different key, or a silently shortened value,
   reported as success.

8. **`__system_property_read_callback` does not give
   a consistent value/serial pair.** It reads the
   serial first, then the value, with no lock across
   the two; a set landing between them delivers the
   new value under the old serial, so a caller that
   records the serial and waits for it to move has
   already consumed the change it is waiting for.
   `serialOf` itself composes two counters read at
   different times (store serial, then `ownSets`,
   which `setProperty` increments after `trySet`
   returns), so concurrent sets can produce a serial
   that matches neither the value before nor after.
   Android's read_callback is the atomic snapshot
   Nano's `PropEdge`-style users assume.

9. **Impossible waits wait forever, silently.**
   `WaitForProperty`/`WaitForPropertyCreation` never
   validate the key: an invalid key (space, `..`,
   over 255 bytes) can never be found, so with the
   default `milliseconds::max()` timeout the call
   never returns and never errors. The same holds
   for an expected value that can never be stored
   (over 91 bytes for a non-`ro.*` key, containing a
   NUL). libbase's contract has no error channel
   either, but this layer knows `isValidKey` and the
   value limit and checks neither.

10. **Observer patterns are accepted whether or not
    they can ever match.** `addPropertyObserver`
    returns a fresh id for `"bad key"`, for a pattern
    with an embedded NUL, for `"sys..test"`, for an
    empty `std::function` (called, throws
    `bad_function_call`, swallowed by `announce`'s
    catch-all) — probe-verified, the first two are
    never called and nothing says so. A control-key
    registration typo is indistinguishable from a
    working one until the key is set and nothing
    happens. Ids are a plain `int` counter: signed
    overflow (UB) after 2^31 registrations, and a
    wrapped id can collide with a live observer's,
    so `removePropertyObserver` can remove the wrong
    one. (The store's own `addObserver` shares the
    pattern shapes; the ids and the silence here are
    this file's.)

11. **`__system_property_wait`'s deadline arithmetic
    is unguarded where its sibling's is not.**
    `deadlineFor` (for `WaitForProperty`) carefully
    refuses timeouts that would overflow
    `steady_clock`; `__system_property_wait` adds
    `seconds(tv_sec)` to `Clock::now()` after checking
    only sign and `tv_nsec` range, so a `tv_sec` near
    `time_t`'s maximum overflows the clock duration
    (UB) instead of meaning "effectively forever".
    Nano passes small timeouts today; the API is
    Bionic's, whose callers may pass large ones.

12. **Replaced stores keep watching.** Every `init()`
    leaves the previous store in `stores` with its
    watcher thread and inotify fds running; its
    observer suppresses announcements, but the thread
    still rescans the old roots and republishes into
    the dead cache on every external write there.
    Keeping the object alive is the documented safety
    choice for in-flight readers; keeping it
    *watching* is not needed for that and is never
    undone, so repeated `init()` (host scenarios, the
    suites) accumulates threads, fds and wake-ups
    against roots nobody reads.

## Medium-low

13. `announce` bumps `globalSerial` and `generation`
    in two steps; a waiter that reads the generation,
    then the old serial, then enters `wait_for` after
    the serial bump but before the generation bump
    sleeps a full poll step (1 s for the global wait)
    over a change that already happened. Delay, not
    loss — the step expiry re-reads — but it is the
    HUD wake path's worst case.

14. The `globalSerial` wrap handling is not atomic:
    the fetch-add that wraps to 0 is corrected by a
    second fetch-add, so a concurrent
    `__system_property_area_serial()` can observe 0
    ("never seen", the value first waits rely on
    differing from), and two announcers can interleave
    the correction into a duplicated serial. Needs
    2^32 announcements to matter; the code explicitly
    tries to handle the wrap and does not quite.

15. `infos` grows without bound: every key ever set,
    found or visited by `__system_property_foreach`
    keeps a `prop_info` (and its name string) for the
    life of the process, including keys cleared
    immediately. Keys are mostly a fixed vocabulary,
    but nothing in the API requires that, and
    `foreach` manufactures handles for keys the caller
    only wanted to list. `property_list` does not.

16. Allocation failure crosses the C API. `announce`'s
    callback snapshot, `infoFor`'s map insertion and
    `getValue`'s string can all throw `bad_alloc`
    out of `extern "C"` entry points — in
    `setProperty`'s case *after* the value is stored,
    so the caller sees an exception (or termination
    in a C caller) for a write that succeeded and was
    never announced. The observer callbacks
    themselves are correctly exception-isolated; the
    plumbing around them is not.

17. `__system_property_foreach`/`property_list`
    iterate a snapshot but create live handles as
    they go: a callback that sets or clears keys
    changes what later callbacks' `read_callback`
    returns without changing the visited set, and a
    key cleared by an early callback is still visited
    (with an empty value) later. Snapshot semantics
    are defensible; they are not stated in either
    header, and the handle creation side effect is
    finding 6's feedstock.

## Cleared

- Same-value sets announce and move both serials
  (Android trigger semantics), refused sets announce
  nothing, and a throwing observer neither vetoes
  the write nor blocks later observers — all as
  documented, and pinned by the host suites.
- Bool/int parsing matches the headers' stated
  libcutils/libbase dialects, including base-0 ints
  with trailing text, overflow-to-default, and the
  exact-case bool spellings; the 91-byte value limit
  and `ro.*` exception are the store's, correctly
  surfaced as −1/false.
- Per-key waits discover another process's write by
  polling when not watching, and `waitUntilChanged`'s
  generation check has no lost wake-up for changes
  announced through `announce`.
- `deadlineFor` handles negative and overflowing
  `WaitForProperty` timeouts; `tlOwnSetKey` correctly
  suppresses the store's echo of this process's own
  set while still announcing other persist keys the
  same write discovered.

## Gaps

Probe-verified from a base extract, not through the
host Makefile/CMake or CI, and not on a device: the
watcher-failure and env-redirect shapes are by
construction from `openLocked`/`store()` plus the
two `init()` callers, not observed on hardware.
Concurrency findings (2, 8, 13) are demonstrated
deterministically for the nested-observer case and
by construction for the multi-threaded ones; no
TSan run. The tip's keyboard-bridge store was
assessed by diff, not probed. Extract cleaned up.
