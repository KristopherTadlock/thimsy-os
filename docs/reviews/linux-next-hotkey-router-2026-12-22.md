# Adversarial review: `linux/src/thimsy-padd/src/core/HotkeyRouter.cpp` (641 lines)

Queue base `373eaef6`; byte-identical at linux-next tip `14b93135`
(file, header and test diff checked via relay), so all findings stand
at tip. Review only — no fixes.

Deduped against earlier PR #160 findings: user profiles read on the
event loop as root through blocking, unbounded `readFile` (FIFO
`x.json` blocks `open()` forever, multi-GB file, symlink following,
unbounded count) is already filed (padd `main.cpp` review, finding 2,
naming this file's loader); launch identity as a bare pid string is
filed (padd Router review); hotkey profile loading duplicated Nano
vs padd is filed (main adversarial review). Not repeated below.

Evidence: the existing suite built from a base extract under
ASan/UBSan passes 31/31; the behaviours marked probe-verified were
run against the base code the same way.

## Verdict

The pure-core shape is right and mostly careful: profiles, game,
time and actions in; key batches, stage verbs and log notes out.
Refcounted `down_` means overlapping taps and holds never double-press
or release early, a re-tap lets go first, quit/another launch releases
taps and holds at once, sequences defer through menu/sleep and resume
after the thaw, `then` is bound to the launch, gap/timeout are
clamped, and an unknown key name sends nothing at all. The weaknesses
are composition edges the single-actor tests don't present: what a
second action does to a running sequence, unbounded waiting state,
and profile parsing that silently resolves ambiguity instead of
reporting it.

## Findings

### Medium

1. **The menu action silently clobbers a running sequence.**
   `run()` queues other actions while `seq_.active`, but `menu`
   falls through to `runAction` — and if the profile's menu action is
   itself a `key_sequence`, `seq_ = Sequence()` discards the first
   sequence's remaining keys with no note (probe-verified: F1 sent,
   menu sequence F9/F10 replaces it, F2/F3 never sent). The header
   contract says another action waits and the menu never waits; it
   does not say the menu destroys what was waiting. A menu `key` tap
   during a deferred sequence likewise sends at once while the game
   is held, ahead of the keys that were held back for the thaw.

2. **Waiting state is unbounded, and drains synchronously.**
   `queued_` has no cap: 10,000 presses of `load_state` while a
   sequence is deferred behind the menu queue 10,000 actions
   (probe-verified), and `endSequence` then runs them all in one
   call — 10,000 tap press/release batches built in a single tick on
   the input loop. `thens_` grows the same way (every `run` of an
   action with `then` appends one), and a profile's `key_sequence`
   `keys` array is unbounded at parse. Physical press rate bounds
   the queue in practice, but a deferred sequence can wait through
   a whole menu session or a quit that never lands (finding 5), and
   nothing coalesces repeats of the same action.

3. **Profile ambiguity resolves silently, first-wins, with no
   warning.** `loadHotkeyProfiles` ignores `add()`'s return, so a
   duplicate `id` in the user folder (or against a shipped one
   beyond the intended override) vanishes without a warning — the
   warnings vector only covers unreadable/unparseable files. Two
   profiles claiming the same `definitions` entry, or two `"*"`
   fallbacks, resolve by load order (probe-verified for
   `definitions`); `forDefinition` gives no sign a second claim
   existed. A user testing a profile that lost one of these races
   sees the old behaviour with nothing in the log saying why.

### Medium-low

4. **A malformed `linux` target runs the Android action.**
   `parseHotkeyAction` uses the `linux` object only when it *is* an
   object; `"linux": "exit"` (or `null`, or an array) silently falls
   back to the base action (probe-verified: driver stays `key` Q).
   A typo'd Linux target therefore sends the Android key instead of
   nothing, with no `badKey`-style note.

5. **`quitting_` latches for the launch.** Quit sets `quitting_`,
   which makes `held()` true until the launch changes. If the quit
   action is a key the game ignores (and no `then` follows), every
   later sequence defers indefinitely and `runAfterThaw` never
   fires, while plain taps still run — the router is half-held with
   no timeout or reset short of another launch. The same-action
   press is the only way waiting sequence keys ever go.

6. **`plainCommand` does not enforce its documented grammar.** The
   comment promises capitals/digits/`_` words with an optional
   argument; the code accepts any printable ASCII starting with an
   uppercase letter — `"Quit; rm -rf /"` is sent as
   `ra Quit; rm -rf /` (probe-verified). The stage's
   `validRaCommand` then rejects it, and `flushHotkeys` logs "the
   stage did not answer, not sent", blaming the stage for a command
   the router should never have emitted. Two validators, the looser
   one first, and the failure is misattributed.

7. **A late tick collapses the sequence gap.** `stepSequence`
   re-anchors `nextAt` to `now` when it falls behind, so after a
   stall two keys go in the same tick (probe-verified: F2 and F3
   pressed together after a 10 s-late tick with `gap_ms` 1000),
   breaking the press-to-press gap the header promises — the exact
   shape a game that needed the gap (disc swap) would misread.

8. **`then` is scheduled even when nothing was sent.** An unknown
   driver, a rejected RetroArch command, or `retroarch_cmd` with no
   stage all still arm the `then` timer (probe-verified for unknown
   driver: note "no such driver", then `stage close` at timeout).
   For the shipped quit-key-then-exit that is the point; for a
   typo'd driver it turns a profile error into a delayed exit.

9. **Parse laxity beyond the `linux` target.** Non-object members
   of `actions` are skipped silently; `packages`/`definitions`/
   `actions` of the wrong JSON type read as empty; duplicate action
   keys resolve by member order; `id` and `driverName` are copied
   into log notes unsanitised, so a profile can inject newlines
   into the daemon log. None of these reaches a warning.

10. **Loader identity is filename-blind in the other direction.**
    `.JSON` (uppercase) files are ignored, hidden files are skipped
    by the leading-dot check, and a profile's `file` is recorded but
    never used in warnings after load — combined with finding 3, a
    misnamed or shadowed user profile fails completely silently.

## Checked / cleared

- Refcounted key edges: overlapping tap/hold on one code, re-tap
  release-first, mods around the key, another hold releasing the
  previous, menu/quit/sleep/another-app releasing holds — suite
  evidence (31/31) plus code reading.
- Sequence defer/resume: menu hold-back, thaw timing, same-action
  sends waiting keys at once, another launch drops them, queued
  actions run in order until one starts a sequence.
- `then` launch binding, gap/timeout clamping to `kMaxTimeoutMs`,
  unknown key/modifier sending nothing, built-in fallback
  (quit: exit), user-folder-first override, safe-mode folder list.
- Key-name table against shipped profiles: every shipped `key`/
  `keys` name resolves; `routerKeys()` covers everything the
  router can send.

## Gaps

No device run; Router/main callers read at base, not exercised
end-to-end; stage-side `validRaCommand` read, not run. Probe program
covered the named behaviours only; no mutation pass over the suite.
