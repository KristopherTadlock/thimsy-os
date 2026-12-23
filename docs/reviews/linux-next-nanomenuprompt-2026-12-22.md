# Adversarial review: `nano/NanoMenuPrompt.cpp` (820 lines)

Reviewed at queue base `373eaef6`. At linux-next tip `b7f38abd` the file is
+35/−5 (the drastic-nano busy check removed, a waiting-pads banner poll
added, first-banner handling widened for a launch-failed notice); PR #164
removes only the drastic-nano busy check (`:132`). Every finding below
stands at tip and survives #164. Review only, no fixes.

Dedupe: the NanoMenuInput review already raised the same-uid property
channel reaching prompt handling; the NanoMenuOverlay review raised
`overlayShow`'s silent early returns and wedged-rescue suppression; the
permissive-SELinux spoofing of `sys.gammaos.prompt.*` is documented in
OWNER_DECISIONS_43 (the nonce in the 0700 request folder is what stops an
app allowing adb). Cited where they interact, not re-raised. The pure
core (`NanoPrompt.cpp`: parsing, Dialog press rule, layout) is a separate
queue file; its behaviour is used here as evidence, not reviewed.

Evidence: full read of the file, `NanoPrompt.h`, the Dialog/BannerSlot
core, and the callers in NanoMenuInput/Overlay/Render. No build or device
run; this glue TU has no host test — coverage is the core's unit suite
plus source-text assertions (`test_thimsy_prompt.py`, `test_dual_focus.py`)
and one parked-banner scenario.

## Verdict

The consent discipline is genuinely careful: input drained at open,
focus on Deny, Allow armed 600 ms after the first fully visible frame
and needing press *and* release, touch press-before-arming never counts,
busy/yield instead of drawing under the Quick Menu, a deny sent before
the layer goes down. The weaknesses are around that core: ownership of
the pop-ups is claimed without verification and handed off without
retry, several "never" guarantees (own expiry, busy reasons) are only
checked on one path, and every property write's result is discarded.

## Medium-high

1. **Ownership is claimed by writing a property and never verified; two
   Nanos can both believe they own the pop-ups.** The takeover branch
   (`:194-197`) sets `sys.gammaos.prompt.ready` to itself and sets
   `mPromptOwner = true` without reading it back or checking
   `property_set`'s result. Home and overlay polling in the same second
   (both check at 1 s cadence, `:178`) can each see the other as gone or
   handed off, both write, both set owner, and both then show and answer
   the same request — the reply property holds whichever wrote last,
   which may be the Nano the user wasn't looking at. `pidIsNano`
   (`:80-90`) is cmdline-suffix only, no uid check, despite the comment
   claiming parity with system_server (which, per OWNER_DECISIONS_43,
   also checks the uid): any process that can exec something named
   `…/gammaos-nano` and write the ready property keeps the real Nano
   from ever taking over, and the current owner, seeing itself displaced
   (`:206-210`), closes an up pop-up *without* sending the deny that
   every other close path sends.

2. **A failed handoff write strands the pop-ups with a parked home,
   permanently.** `promptPark` (`:392-406`) writes the handoff value
   only `if (mPromptOwner)` and then unconditionally clears
   `mPromptOwner`; it is called on every parked frame, but after the
   first call the guard is false, so a failed or lost `property_set`
   is never retried. The ready property still names the parked home —
   a live gammaos-nano — so the overlay's takeover test (`:194`)
   never fires, and no pop-up or banner is shown until the home comes
   to the front again. `promptHandoff` (`:377-385`) is the same shape
   one-shot: a lost write leaves ready naming the exiting home until
   the process actually dies (and then pid-reuse is decided by the
   cmdline check in finding 1). `promptReply` (`:105-107`) likewise
   discards every result; the republish protocol covers shown/busy/
   answer, but nothing covers ready.

3. **Busy reasons are only evaluated at open; a pop-up that becomes
   invisible stays answerable.** `promptBusyReason` (`:120-151`) gates
   `promptShow`, and the Quick Menu yields an up pop-up (`:233`), but
   nothing re-checks the rest while a dialog is up. Screen off is the
   sharp case: a pop-up shown, then the screen sleeps (power key passes
   through, `:417`), and the dialog remains armed behind the dark
   screen with its countdown running; pad presses in the dark are
   still consumed by `promptKey` and a Right+Confirm+release sequence
   — e.g. mashing to wake — answers Allow for a request the user can
   no longer see, defeating the fresh-press-after-visible rule the
   core enforces. The same one-shot shape applies to the rescue layer,
   first setup, and the OTA flow starting over an up pop-up: input
   priority (prompt first in NanoMenuInput) means the pop-up keeps the
   keys while the other surface has the screen.

4. **Nano's own expiry never fires for a pop-up that was never shown.**
   Expiry is `shownMs > 0 && …` in the core, and `shownMs` is set only
   in `renderPrompt` after 3 visible frames (`:536-542`). If the layer
   raise succeeds but presentation stalls — `mOverlayPendingShow`
   stuck, the panel switched away, rendering parked — the dialog is
   `mPromptUp` forever: it captures every key (`promptKey`), blocks
   the busy gate for later requests (they replace it only by arriving),
   and the comment at `:234` ("never left up past its time, whatever
   happened to system_server") does not hold, because the timeout is
   measured from a frame that never came. There is no open-time
   deadline as a backstop.

5. **Serials are consumed before the value is successfully read, so a
   transient failure silently drops a request or banner.**
   `promptPoll` records `mPromptReqSerial = serial` (`:214-215`)
   before `property_get` and parsing; a raced empty/garbled read parses
   as Empty/Bad and is ignored with no reply — system_server waits out
   its timeout for a pop-up Nano never refused. `bannerPoll` does the
   same (`:732`) and then also consumes the generation on a failed
   `toast.json` read, a gen mismatch, or an unknown notice key
   (`:743-750`): the banner is gone with only a log line. The
   first-banner sentinel has the same flavour: `0xffffffff` is both
   "nothing seen yet" and a legal serial, so a banner published at
   exactly that serial makes the *next* change also count as "first"
   and be dropped (`:731`, `:755-757`).

6. **Replacement and raise-failure close paths lose answers and side
   effects.** A new id arriving while one is up closes the old dialog
   with no reply at all (`:256-259`) — not busy, not deny — so if the
   new request then turns out busy, unreadable, or unsupported, the old
   one has vanished unanswered and the new one is refused: both
   requesters wait for timeouts. `promptOpen`'s raise-failure path
   (`:316-322`) replies busy but never sets `mPromptBusyId` (the log
   repeats every republish), leaves the opened Dialog in place, and has
   already drained queued input, reset nav/pair state, and disarmed the
   Anbernic button (`:285-302`) for a pop-up that was never shown; it
   also writes `show_overlay=0` unconditionally, whatever else wanted
   the layer.

## Medium

- `readRequestFile` (`:64-76`) opens without `O_NONBLOCK` and never
  `fstat`s: a FIFO or device at the request/toast path blocks the UI
  thread in `open`/`read` forever (the folder is system-owned on
  Android, but on Linux it sits under the same-uid data tree the
  session writes). `EINTR` is treated as a hard read failure, and the
  callers log `strerror(errno)` after `close` may have overwritten it
  (`:269`, `:744`); the >8 KiB path logs whatever errno was stale.
- The input drain at open (`:289`) is unbounded: a flooding device
  (stuck autorepeat, a chatty stick) keeps the `while (read…)` loop —
  and the UI thread — busy for as long as events arrive faster than
  they are discarded. No count or time cap.
- Brightness is the one dialog with no arming, and its held-key path
  leaks across open: Left/Right autorepeat (`value == 2`) steps the
  level (`NanoPrompt.cpp` Dialog::key), so a direction held from before
  the pop-up — drained press, live repeats — starts changing brightness
  without a fresh press, unlike every other answer in the file.
- `promptTouchFrame` trusts the last rendered layout: `mPromptLayout`
  is recomputed per frame in `renderPrompt` and marked valid by panel
  (`:594-595`), but a rotation/resize/display switch between render
  and touch hit-tests against the previous geometry; the brightness
  bar additionally applies on drag with no arming (by design) using
  that same possibly stale rect.
- Translated format strings are used as `snprintf` formats with one
  `%d` (`:567`, `:588`, `:772`): a catalogue entry that drops the
  conversion is benign, one that adds `%s`/`%n`-style conversions is
  undefined behaviour in the render path. Nothing in this file
  validates the format against the argument.
- `bannerText`'s `battery_low` parses `arg` with `atoi` (`:772`): a
  garbled arg shows "Battery low: 0% left" rather than being refused,
  and the notice is offered before the text is known non-empty only
  for unknown keys — a known key with a bad arg still displays.
- Architecture: the pure core is properly shared, but this glue is
  Android-shaped in the shared tree — `sys/system_properties.h`,
  `cutils/properties.h`, `/proc/<pid>/cmdline`, `/data/system/…`
  paths — compiled for Linux through the compat property shim rather
  than a prompt-transport seam. The Linux senders (session Debug,
  Battery) therefore have to impersonate system_server's property/file
  protocol exactly, and any divergence (serial semantics, value-length
  refusal) surfaces here as silent drops per finding 5.

## Cleared

- Fresh-press discipline: drain at open, held keys' releases cannot
  answer (allowCode pairing), touch down-before-arm is discarded,
  mouse tap goes through the same touch path, BTN_RIGHT/right-click
  denies rather than passing to the app.
- Deny focus, unticked box, checkbox only for the two debugging types,
  fingerprint split across two lines without dropping a pair, package
  name shown under the app label.
- Yield to the Quick Menu replies busy and re-shows later; overlay
  hidden and home-exit both send a deny first; answered-then-republished
  replays the same answer with the new seq.
- Banner slot discipline (one at a time, 2 s gap, duplicate text
  dropped) and banners never taking input or the layer.
- Request file read is `O_NOFOLLOW` and size-capped; parse failures
  reply error/unsupported rather than showing a partial dialog.

## Refactors, in leverage order

1. Make ownership a verified claim: check `property_set` results, read
   ready back after a takeover, retry the park/handoff write while
   parked, and send the deny when displaced. Add the uid check to
   `pidIsNano` for parity with system_server.
2. Re-evaluate visibility while a dialog is up: yield/deny on screen
   off (and rescue/setup/OTA starting), not only on the Quick Menu.
3. Add an open-time expiry backstop so an unshown dialog cannot capture
   input past its timeout plus grace.
4. Consume serials only after a successful read+parse (or reply error
   on a bad value), for both request and banner channels.
5. Reply busy/deny for a replaced dialog before opening its successor;
   set `mPromptBusyId` on raise failure and drain input only once the
   layer is confirmed up.
6. `O_NONBLOCK` + `fstat` regular-file check in `readRequestFile`,
   `EINTR` retry, bounded input drain.

## Gaps

No build or device run; overlay presentation timing (`mOverlayPendingShow`,
3-frame shown rule), property-service failure modes, and the Linux
compat shim's serial semantics are from code and comments, not observed.
Tip and PR #164 assessed by diff. The Java service's republish cadence
was read only where this file's comments describe it.
