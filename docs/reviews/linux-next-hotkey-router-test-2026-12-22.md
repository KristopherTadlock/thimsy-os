# Adversarial review: `linux/src/thimsy-padd/tests/hotkey_router_test.cpp` (588 lines)

Queue base `373eaef6`; test and subject (`HotkeyRouter.cpp`/`.h`)
byte-identical at linux-next tip `14b93135` (diff checked via relay),
so all findings stand at tip. Review only — no fixes.

Deduped against the `HotkeyRouter.cpp` subject review: the menu
clobbering a running sequence, unbounded queued/thens state,
duplicate-profile silence, malformed `linux` target falling back to
the Android action, the `quitting_` latch, `plainCommand`'s loose
grammar, the late-tick gap collapse, `then` armed when nothing was
sent, parse laxity, and `.JSON`/hidden loader blindness are filed
there and not re-raised as subject defects below; what is filed here
is that this suite presents none of those shapes, so neither the
defects nor a fix for them would move it.

Evidence: suite built from a base extract under ASan/UBSan passes
31/31; 18 named subject mutations all stayed green (listed in the
findings they support).

## Verdict

A strong centre: exact key batches and stage verbs for every driver,
tap/hold/sequence/thaw timing pinned to the millisecond against a
fake clock (100 ms tap, 150 ms gap, 500 ms thaw as literals, not the
subject's constants), holds released at menu/quit/sleep/another app,
profile precedence (own id, `definitions` list, `*`, built-in),
user-folder override, and the overlay's thaw-wait in its three
shapes. It is CI-wired through `tests/run.sh`'s thimsy-padd suite
(`make check`, ASan/UBSan). The weakness is composition and dialect:
one actor at a time, one well-formed spelling per surface, sampled
tables, and hand-copied profiles — so the subject's filed edge
behaviours are exactly the ones nothing here presents.

## Findings

### Medium-high

1. **The composition edges are unpresented, including every filed
   subject defect.** Menu pressed during a running/deferred sequence
   (the clobber), quit during a sequence with actions queued (queue
   clearing and the `quitting_` latch), a sequence started while
   already held, a late tick after a stall, and `then` on an unknown
   driver / bad key / stageless RetroArch command: none is presented.
   Mutations verified green: menu queues instead of clobbering, quit
   keeps the queue, `quitting_` never latches. The one queued-action
   case queues a single `save_state`, so queue order is unpinned
   (LIFO mutation green), as are a queued action that itself starts
   a sequence, queued quit/menu, and repeats coalescing or not.

2. **`plainCommand` is never presented a command it should refuse.**
   The only RetroArch commands are `LOAD_STATE` and `MENU_TOGGLE`;
   lowercase, empty, overlong, newline/semicolon-bearing and
   argument-carrying commands are absent, so deleting the check
   entirely stays green (mutation-verified) — the one validation
   standing between a profile file and the stage's verb stream has
   no negative case. The refusal note is likewise unasserted
   (`lines()` drops notes; only three note substrings are checked in
   the whole suite, via `notes().back()`).

### Medium

3. **Defaults and clamps are self-oracles or absent.** The fixture
   spells `gap_ms: 150` and `timeout_ms: 3000` explicitly, so the
   parse defaults are unpinned (150→151 and 3000→3001 mutations
   green); `kMaxTimeoutMs` clamping of gap/timeout (negative, huge,
   fractional, string) is unpresented (clamp-removal green).
   `hotkeyProfileDirs` is asserted against the header's own
   `kUserHotkeyDir`/`kShippedHotkeyDir` constants, so changing the
   actual paths stays green (mutation-verified) — the guessed paths
   Nano must match are pinned nowhere here.

4. **Tables are sampled, not pinned.** About 14 of ~90 key names and
   9 of the `routerKeys()` set are checked; `META` is never presented
   as a modifier, and `ENTER`/`DPAD_UP` remapping plus `META`→Alt
   stay green (mutation-verified). Nothing ties the table to the
   shipped profiles: `kRetroArch`, `kScummvm` and the ScummVM
   quick-slot profile are hand copies, so a shipped profile gaining
   a key name the router cannot resolve — or drifting from these
   copies — is invisible here. The built-in fallback is checked for
   quit only; its other five actions becoming `exit` stays green
   (mutation-verified).

5. **Loader and parser one dialect each.** Loader: one user file, one
   image file, one broken JSON, one `.txt`, one missing folder.
   Name order within a folder (descending-sort mutation green),
   unreadable file warning, a directory or symlink named `*.json`,
   duplicate ids within one folder, `warnings == nullptr`, and the
   recorded `file` field are unpresented. Parser: no non-object
   action, duplicate action key, missing/non-string `driver`,
   bad modifier, non-string key, `keys` of the wrong type, a
   partial `linux` target (which replaces rather than inherits),
   `then` values other than `exit`, or profile `name`/`packages`
   contents. Sequence `mods` are never presented (dropping them
   stays green), nor hold `mods`.

6. **Identity and replacement shapes unpresented.** `setGame` with
   the same definition and launch (the no-op that must not drop a
   hold/sequence/then) is never called twice with the same identity
   (removing the early return stays green); same launch under a new
   definition and vice versa are absent. `runAfterThaw`'s
   newer-request-replaces rule is untested (keep-first mutation
   green), as is a waiting action after quit (held by `quitting_`
   with no menu to close). `tapKey`'s custom `allowed` set — the
   button-actions caller — is never passed (ignoring the parameter
   stays green).

7. **The output helper under-checks the batch shape.** `lines()`
   skips every `EV_SYN` and asserts only that the last event is one
   and the first event's device is Keys: the SYN's code/value/device
   and every later event's device/type are unchecked (flushing
   `Dev::Pad, SYN_CONFIG, 1` stays green, mutation-verified), and
   an empty Keys batch would read `back()`/`front()` of an empty
   vector rather than fail cleanly. Key identity is rendered through
   `eventCodeName`, so the assertions inherit InputCodes' table.

### Medium-low

8. **No count floor anywhere.** The Makefile globs `tests/*_test.cpp`
   and `check` parses `N tests, M failed` with no floor, so deleting
   cases — or this file — stays green in CI. The loader test cleans
   up with `system("rm -rf …")` and leaks its temp tree on any
   `ASSERT` failure before that line; `nextDeadlineNs` is checked
   per-feature but never as the minimum across tap+sequence+thaw+
   then together, and a deferred sequence's exclusion from it is
   only implicit.

## Checked / cleared

- Exact timing: tap release at 100 ms (not 99), re-tap release-first,
  sequence press-to-press gap, thaw at 500 ms in the menu-close,
  still-held, long-after and asleep shapes; deadlines after each.
- Refcounted overlap: hold+overlay tap of one key presses once and
  outlives the tap; modifiers down before and up after the key in
  tap, toggle and quick-slot cases.
- Profile precedence: own id over `definitions` list, list over
  fallback, `*` over built-in, empty definition matches no list,
  first id wins; user folder replaces shipped, safe mode shipped
  only, broken file warned once and skipped.
- Stage/session routing: exit/force_stop with and without a stage,
  RetroArch command refused without a stage, quit with no quit
  action still closes, intent/unknown/bad-key/missing action send
  nothing and arm no deadline.
- `then` bound to the launch: fires at timeout, dropped when the
  game ends first; another launch drops waiting sequence keys,
  queued actions and a waiting thaw action.

## Gaps

Built/run from a base extract with direct g++ (same sources and
sanitizers as the Makefile), not through `make check`/`tests/run.sh`
or CI; no device, stage, session or Router caller exercised (the
`router.trace` golden is a different suite); 18 named mutations, not
exhaustive; shipped-profile drift assessed from the fixtures' shape,
not by diffing them against `mods/hotkeys/` here. Extract cleaned up.
