# Adversarial review: `nano/NanoMonitorHolder.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (466 lines). Byte-identical at
linux-next tip `3f3bc53d`, so every finding stands at tip.

Deduped against PR #160: the `NanoMonitorPolicy.cpp` review filed
the policy/store defects (0.5 Hz tolerance crossing the Dual floor,
`nativeSize` crop, key fields varying within a model, `parseEdid`
dialect, store dropping unknown lines unbounded, marker expiry
asymmetry); the `monitormodes_test.cpp` review filed the Linux
caller's identity shapes; the `NanoMenuMonitorMode.cpp` review
filed the menu side and cleared the Holder's trial backstops. This
review is the Holder itself: the state machine that joins policy,
store, platform and command verbs.

Evidence: probe-verified from a base extract (`NanoMonitorHolder.cpp`
+ `NanoMonitorPolicy.cpp`, stub `log/log.h`, fake Platform) for
findings 1–4 and 6; the rest by construction from the cited lines
and the Linux caller (`nano/platform/linux/MonitorModes.cpp`).

## Architecture verdict

The shape is right: one lock, pure policy underneath, the platform
behind seven verbs, command answers in the shell command's own
words, trial generation so a superseded waiter wakes, applying
markers settled at start and dropped on unplug. Weaknesses are
identity and lifecycle at the joins: which held mode a marker
belongs to, what a reconnect of the same monitor means, when the
published value is recomputed, and which failures the void
platform verbs can report (none).

## Medium-high

### 1. A kept mode never gets an applying marker

`keepLocked` stores the kept mode, erases any marker, and calls
`applyChoiceLocked` — but never `markApplyingLocked`, unlike
`autoLocked` and `forgetLocked`, which both mark after applying.
`applyChoiceLocked` also sets `held_` to the kept text, so the
later `activeChanged` → `heldChangedLocked` sees no change and
marks nothing either. Probe: connect (Auto, no marker), try
2560x1440, keep — the store is `mode KEY 2560x1440@60` with no
`applying` line; a fresh Holder starting unclean over that store
keeps the mode. The marker machinery exists so a mode that kills
the display is dropped after one crash; the one mode the user has
just chosen — never yet run outside a 15 s trial — is the one mode
it never guards. A kept mode that wedges the panel on the next
boot is re-applied every boot, with settle seeing nothing to drop.

### 2. `dual()`/`uhd()` flips are invisible until an unrelated event

`choiceLocked` reads `platform_->dual()` and `uhd()` live on every
call, so `heldIndex()` changes the moment Dual Screen toggles —
but nothing recomputes the published property, asks the platform
to apply, or marks applying for the new held mode. `tick()` only
watches trial/applying deadlines; `activeChanged` updates the
marker but never publishes. Probe: stored 1920x1080@30 held and
published `1920x1080@30;user`; set dual on, tick, then
`activeChanged` to the 60 Hz mode — `heldIndex()` is the 60 Hz
mode, the property still reads `1920x1080@30;user`, and `apply()`
was never called. Nano's Output Resolution row reads the
property, so it shows a mode the Holder no longer holds, in
exactly the Dual transition the floor exists for. There is no
"facts changed" entry point in the interface at all.

### 3. The applying window carries across a held-mode change

`heldChangedLocked` returns without marking whenever
`applying_ != nullptr`, and `Applying::activeSince` is keyed to
the monitor key only, not to the mode being proven.
`updateApplyingLocked` checks `isActiveLocked(*held)` against
whatever is held *now*. Probe: stored 30 Hz applying, active at
30 Hz for 19 s; dual flips, held becomes 60 Hz, active reports
60 Hz; 1 s later tick clears the marker — the 60 Hz mode was
proven for 1 s of the 20 s `kApplyingMs`, and the stored 30 Hz
mode the marker was guarding is now unguarded without ever
completing its own window either. Any held change mid-window
(dual flip, mode-list change, revert) inherits the elapsed time.

### 4. A reconnect of the same monitor is a removal

`connected()` unconditionally runs `removedLocked()` first, which
erases `sessionModes_[uniqueId]` — even when the new monitor has
the same `uniqueId`. The Linux caller reconnects whenever the
mode list differs (`MonitorModes.cpp` pick: uniqueId, count, or
any mode), so a keyless monitor's kept-until-unplugged mode is
lost on a mode-list change (a UHD prop flip changing which modes
are listed is enough) while the monitor never unplugged. Probe:
keyless keep, session size 1, held is the kept mode; reconnect
same uniqueId with one more mode — session empty, held back to
Auto, published `;auto`. The same path drops and re-adds the
applying marker (`unplugged()` then `markApplyingLocked`, two
store writes), so a crash between them leaves the stored mode
unguarded; and it ends a running trial as "unplugged" in the log
for a monitor that is still there.

### 5. Every platform failure is success

All seven `Platform` verbs are void or value-only, and the Holder
treats each as done: `saveLocked` assumes `writeStore` persisted
(the Linux platform discards `writeFile`'s bool, so a failed
fsync/rename still answers `kept …` and the marker that should
guard the next boot was never on disk); `readStore` returning ""
conflates no store, unreadable store and corrupt store, and the
first `saveLocked` then overwrites the unreadable original with
the empty parse; `publishLocked` dedupes on `propSet_`, so a
failed `publish` of a value is never retried while the value
stands; `apply()` has no result, so a refused mode set is learned
only if `activeChanged` eventually disagrees (for a trial, the
verify catches it; for connect/auto/keep, nothing does). The
header promises `writeStore` is "on disk once it returns
(atomic)"; nothing in the interface can say it wasn't.

### 6. Lifecycle order is prose, and breaking it is silent

`start()` must precede connect and `setSessionModes` the first
connect, per the header; neither is enforced. Probe: connect
before `start()` holds Auto and publishes it; `start(true)` then
loads the store (held becomes the stored mode) but publishes
nothing and asks for no apply, so property, panel and heldIndex
disagree until an unrelated verb. A second `start()` is silently
ignored, so a caller that re-settles after a crash-restart in
process believes markers were settled when they were not.
`setSessionModes` while connected swaps the session map under a
live keyless monitor with no publish/apply/mark, and can resurrect
a mode `removedLocked` just erased. `command()` dereferences
`*status` unconditionally.

## Medium

- **Command grammar is prefix-only.** Extra words are ignored by
  every verb: `forget everything` forgets, `keep junk` keeps,
  `try W H HZ junk` trials. A typo'd extra argument to the one
  destructive verb is accepted (probe-verified for `forget`).
- **A superseded trial waiter always errors.** `tryMode`'s wait
  returns `Error: the trial ended` on any generation change,
  including a concurrent `keep` that succeeded; the caller that
  asked for the trial is told it failed while the mode was kept.
  (Revert/auto/forget/remove during the wait erroring is right;
  keep is the odd one.)
- **`forget` retains `noNative`.** Modes, applying and crashKept
  are cleared and saved; the learned skip-native set survives, so
  after "forgot N monitors" Auto still skips the native step for
  those monitors with no verb that clears it. The count `n` also
  counts modes only — session modes and markers forgotten are not
  in the number.
- **Facts are re-read mid-operation.** One `list` reads `dual()`
  and `uhd()` for the held choice, the auto choice, the revert
  choice and `listOrder` separately (each a property read on
  Linux); a Dual toggle mid-list produces facts from both worlds
  in one answer. `tryMode` likewise checks refusal and `find`
  under potentially different dual values. No per-operation
  snapshot.
- **`tick()` is the only clock.** Trial verify/end and applying
  clearance happen only when the render thread ticks; a trial
  whose 15 s ends while the home is not drawing (panels, game
  launch in flight) stays applied past its end until the next
  tick, and `timersPending()` reports a trial pending even after
  its deadline, while an applying marker waiting for
  `activeChanged` (due -1) reports nothing pending.
- **Identity is the mode list's index.** `activeChanged(int)` and
  `atConnect` are indexes into the connect-time list; a platform
  whose list changes without reconnecting (or whose active report
  lags a reconnect) points the Holder at a different mode than
  the panel runs, and `isActiveLocked`'s 0.5 Hz `matches` then
  confirms the wrong mode as the trial/held one. `connected()`
  validates `atConnect`'s upper bound only.
- **Android facts in `[core]`.** The TU is in the shared sources
  and the firmware compiles it (never instantiating a Holder):
  `namespace android`, `sys.gammaos.display.monitor_mode`
  semantics, and nano-144's verb answers are the contract, with
  Linux as the only consumer. That is the documented design
  (answers line-for-line), but the seam is the whole Holder —
  there is no smaller shared piece a second platform could reuse
  without adopting Android's command grammar.

## Cleared

- Trial generation wakes superseded waiters; verify failure ends
  the trial and reverts; keep requires the trial mode active.
- Settle at start drops applying stored modes on an unclean end
  and keeps them on a clean one; unplug during applying keeps
  the stored mode.
- `storedLocked`/`choiceLocked` bounds-check the choice index;
  `activeChanged` bounds-checks its index; list facts are built
  under the lock from one monitor snapshot.
- One lock, platform calls under it as documented; `tryMode`'s
  wait releases it via the condition variable.

## Refactors, in leverage order

1. Mark applying in `keepLocked` (and on any held change, restart
   the window for the new mode: key `Applying` by mode as well as
   monitor).
2. Add a facts-changed entry point (dual/uhd) that republishes,
   applies and marks; snapshot dual/uhd once per public call.
3. Treat same-uniqueId reconnect as an update, not a removal:
   keep session modes and the marker, end a trial only if its
   mode left the list.
4. Give `writeStore`/`readStore`/`publish` a result, and retry or
   report instead of deduping a failed publish away.
5. Enforce start/setSessionModes ordering (or make late start
   republish and apply), and reject extra command words.

## Gaps

Static review plus fake-platform probes from a base extract; no
device, dock, Dual Screen transition or real KMS mode set run, so
whether Dual toggles reach the Holder through a reconnect in the
shipped caller (which would mask finding 2's publish staleness at
the cost of finding 4's session loss), and how often mode lists
change under a connected monitor, are assessed from
`MonitorModes.cpp` call sites, not observed. The nano-144 Java
original was assessed through the header's mapping comments, not
read; whether keep-without-marker is Java parity or a porting
omission is not established here. Extract cleaned up.
