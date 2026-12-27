# Adversarial review: `nano/NanoPrompt.cpp` (633 lines)

Queue base `373eaef6`; byte-identical at linux-next tip `14b93135`
(blob `f6546056` both places), so all findings stand at tip. The header
gained a launch-failed notice helper at tip (+11 lines); this file did
not change. Review only — no fixes.

Dedupe: the `NanoMenuPrompt.cpp` review already raised ownership
claimed without verification, the cmdline-suffix-only `pidIsNano`, busy
reasons evaluated only at open, own-expiry never firing for a pop-up
never shown, and serials consumed before a successful read; the
`test_thimsy_prompt.py` review raised the cross-language checks'
parseability-only reply assertion. Those are cited where they interact,
not re-raised. This pass is the pure core those reviews used as
evidence: parsing, the Dialog press rule, BannerSlot, replies, layout.

Evidence: full read of the file and header, callers in
`NanoMenuPrompt.cpp`, the Linux session's hand-written counterparts
(`Debug.h`, `Battery.h`), and a probe program compiled from a base
extract (with `NanoJson.cpp`/`NanoTextWrap.cpp`) under ASan/UBSan
exercising every behaviour marked probe-verified. The unit suite
(`NanoPrompt_test.cpp`, 606 lines) is a separate queue file, not
reviewed here.

## Verdict

The consent core is genuinely careful in its centre: focus starts on
Deny with the box unticked, Allow needs a press *and* its release after
arming with the same key code, a touch that begins before arming never
counts, the nonce only ever leaves in an allow reply, request/toast
files are size-capped and every field that matters is shape-checked,
and the checkbox exists only for the two debugging types whatever the
request asks. The weaknesses are that several of those invariants are
enforced by the caller's cadence rather than by the core that states
them, identity in two places is text rather than the id/generation the
protocol carries, and the strictness of the parsers is uneven — the
one safety-relevant field parsed leniently is the audio-recording
warning.

## Medium-high

1. **The press rule is not fully the core's: the box can be ticked
   before arming by key, Allow can answer after expiry, and
   `answer()` is public.** Probe-verified: with `shownMs` set and
   arming at +600 ms, a Confirm press on the checkbox at +100 ms ticks
   "Always allow" (`key()` checks `armed()` only on the Allow branch),
   while the same press by touch is discarded (`touchDown` records
   `Target::None` before arming) — so the "always" half of the grant
   can be set by mashing in the first 600 ms, before the dialog the
   header describes ("arms kArmMs after its first fully visible
   frame") is armed, and only the Allow press/release is fresh. The
   same shape at the other end: `key()`/`touchUp()` never check
   `expired()`, so a press+release after timeout+grace still answers
   Allow (probe-verified) if it reaches the dialog before the caller's
   poll tick runs the expiry — the core states the deadline
   (`kOwnExpiryGraceMs`, "a lost system_server never leaves the layer
   up") but does not enforce it on the answering paths. And
   `Dialog::answer(bool, now)` is a public method with no arming,
   focus, or press condition at all: today's callers pass only
   `false`, but the invariant "nothing is allowed without a fresh
   press" rests on that convention, not on the type. A smaller hole
   in the same wall: `allowCode`'s "none" sentinel is -1, and a
   Confirm *release* with code -1 and no preceding press answers
   Allow when armed and focused (probe-verified); today's callers pass
   evdev codes, so this is latent, but the pairing check is
   `code == allowCode` with no "a press is pending" bit.

## Medium

2. **A banner's identity is its text, not its generation, so a hide
   can miss the banner it names.** `offer()` drops a banner whose text
   equals the showing or pending one, whatever its gen, package,
   notice/toast kind, or duration. Probe-verified: gen 1 "hi" showing,
   gen 2 "hi" offered at +3 s is dropped, and `hide(2)` then returns
   false with gen 1 still up — the publisher believes it replaced and
   then hid its banner; what is on screen is the earlier one, for its
   full duration. The same collision lets an app toast whose text
   equals a Nano notice's resolved text suppress the notice (or be
   suppressed by it), and a re-toast with a longer duration never
   extends the showing one. The protocol carries a generation
   precisely to name banners (`parseToastProp`, `hide(gen)`); the slot
   is the one place that ignores it.

3. **`audio_warning` is the one safety field parsed fail-open.**
   Every neighbouring field is strict — checkbox id must be exactly
   `"always"`, options exactly `["deny","allow"]`, default exactly
   `"deny"`, saver level a bounded number string, kind one of two
   literals — but the warning that a USB device "could record audio"
   is `args->getString("audio_warning") == "1"`: `"true"`, `"yes"`,
   numeric `1`, or a future writer spelling all parse as no warning
   and the dialog simply omits the row (probe-verified with
   `"true"`). A format drift on the writer side degrades exactly the
   disclosure the user is consenting on, silently, where a strict
   parse would refuse the request and surface the mismatch. The
   `display` field is the opposite shape: parsed with no validation
   at all (`getInt`, any int, probe-verified with 999999) and then
   never read by the caller — a request naming another display is
   shown wherever Nano's panel is, and nothing records that the field
   was ignored.

4. **Identity text can be blank or invisible while still passing.**
   `cleanText` drops controls and bidi overrides but keeps spaces and
   a family of invisible format characters — probe-verified U+200B
   zero-width space, U+E0041 tag, U+FE0F variation selector, U+00AD
   soft hyphen, and U+2060 word joiner all survive cleaning. So an
   app label of three spaces passes and, being non-empty, defeats the
   fall-back to the package name (probe-verified: label `"   "` shown,
   package row below it); an SSID or USB device string of pure
   controls cleans to empty and the request still parses, showing a
   blank identity row under "Allow …?" (probe-verified both); a toast
   of three spaces parses and occupies the banner slot and its 2 s
   gap. And `validPackage`, whose comment promises the package row
   stops "a renamed app pass[ing] as another", accepts `a..b.`,
   `123`, and `_` (probe-verified) — shapes no real package has,
   including a trailing-dot near-copy of a real name. The BSSID and
   package rows mitigate the spoofing, but the core's own claim is
   that these strings are checked identity, and blank/invisible
   identity is not checked.

5. **Parser strictness is inconsistent in the small print.**
   Duplicate JSON keys resolve first-wins here (`njson::find` returns
   the first), where the Java writer's `JSONObject` semantics are
   last-wins — a request file with `{"v":1,"v":2,…}` parses as
   version 1 in Nano (probe-verified) and would read as version 2 to
   a Java reader; the file lives in a 0700 folder, so this is a
   consistency trap rather than an attack, but it is the same
   first-vs-last split already filed against other Nano parsers.
   `timeout_ms` and `duration_ms` are doubles truncated to int64
   (30000.9 → 30000, probe-verified), so fractional values the writer
   never emits are accepted rather than refused. Unknown fields at
   every level are ignored, which is forward-compatible for args but
   also means a misspelled `audio_warning` (finding 3) or `checkbox`
   is indistinguishable from its absence.

6. **`readyPid` validates almost nothing of the ready value it
   gates ownership on.** It checks that the field before the first
   `|` is a pid and whether the field after the last `|` is
   `"handoff"`; schema, types list, and mode are never looked at.
   Probe-verified: `"123|handoff"` and `"123|garbage|more|handoff"`
   both return pid 123 with handoff true. The caller's takeover
   decision (already filed in the NanoMenuPrompt review for the
   unverified claim and the cmdline-only pid check) therefore also
   rests on a value whose shape was never confirmed to be a ready
   line at all — any property value of the form `<live-nano-pid>|…|handoff`
   reads as a handoff. `readyValue` symmetrically interpolates its
   `mode` argument unchecked; today's callers pass literals.

7. **`layout()`'s `fits` can be true with text far outside the
   panel, and the caller never reads `fits` anyway.** Title, rows,
   and the check label are wrapped and their overflow recorded, but
   the footer is added as one unwrapped line with no width check:
   probe-verified, a 200-character footer at 640×480 returns
   `fits=true`, scale 1.0, with a 1400 px line centred on a 560 px
   panel. Today's footer is a countdown or "Left and Right change
   it", so this needs a long translation to bite — which is exactly
   the case `fits` and the shrink loop exist for. At the other end,
   when even `kMinScale` does not fit, the panel is taller than the
   screen and centred by `min(panelH, screenH)`, so the buttons and
   footer fall below the fold; `renderPrompt` ignores `L.fits`, so
   nothing distinguishes that state — the dialog is answerable by key
   with its buttons off-screen, and the touch targets with them.

## Medium-low

8. **Architecture: the core is shared, its protocol is not.** This
   file is in both the Android and Linux source lists
   (`sources.txt:142` and `:459`), which is the right shape — but the
   other ends of the protocol it defines are hand-written copies: the
   Linux session writes the adb_wifi request JSON and the toast
   notice JSON "from its documented shape (I5)" (`Debug.h`,
   `Battery.h`) and hand-parses the reply (`parsePromptReply`),
   rather than sharing this codec. Every field added here (a new
   warning spelling, finding 3) has to be re-derived there from
   comments, and the cross-checks that exist cover the Java writer,
   not the session's. The namespace is also `android::nanoprompt` in
   code the Linux build links — cosmetic, but it is the recurring
   Android-shaped-core smell in miniature.

9. **Smaller edges.** `layout()` is recomputed by the caller every
   frame, and when the texts do not fit it runs the whole wrap up to
   nine times (scale 1.0 → 0.6) per frame with a measuring callback;
   the fitting case is one pass, so the cost lands exactly on the
   long-translation dialogs. `replyAnswer`/`replyState` `snprintf`
   into 96 bytes and truncate silently at extreme id/seq/shown/press
   combinations — the header's "at most 91 characters" holds for
   realistic uptime values, not by construction. Dialog navigation:
   Down from the checkbox always lands on Deny, even when Up came
   from Allow, so checking the box by key costs the Allow focus.
   Brightness `adjust` is an unbounded int accumulated from repeats
   (including repeats of a key pressed before the dialog showed,
   since repeats count and only the press is gated on `shownMs`);
   the caller drains it per key event, so this is bounded in
   practice, not in the type. `BannerSlot` accepts a zero or
   negative `durationMs` from a direct caller and shows the banner
   until the next tick; `parseToast` bounds it, the slot does not.

## Cleared

- Allow by key needs press and release of the same code, both after
  arming, with Allow focused at release; moving focus, pressing
  another key, or a repeat drops a pending Allow. Touch needs press
  and lift on the same target, both after arming; a press before
  arming, a slide to another target, and a lift with no press all
  answer nothing.
- Focus starts on Deny, box unticked whatever the request says; the
  checkbox is refused for every type except the two debugging ones;
  options and default must be exactly deny/allow and deny.
- The nonce is 16 lower-case hex, required, and leaves only in an
  allow reply; a deny reply carries `-` in its place.
- Request and toast files are capped at 8192 bytes; version, id/gen
  match, timeout (1 s–600 s) and duration (500 ms–10 s) bounds, BSSID
  and fingerprint shapes, saver level 10–75, and notice key charset
  are all enforced; untrusted text is cut to 64/200 code points with
  overlong forms, surrogates, and code points past U+10FFFF refused,
  and bidi controls, line separators, and C0/C1 controls dropped.
- `parseReq`/`parseToastProp` reject zero, leading zeros, over-long
  numbers, and any suffix but the exact `|cancel`/`|hide`.
- BannerSlot: one at a time, 2 s minimum between starts, newest
  pending wins, hide of the pending banner prevents it showing,
  expiry in `tick` promotes the pending banner.
- Layout: untrusted values are one line cut with "...", Nano's own
  rows wrap and shrink the dialog to `kMinScale` before clipping,
  absent allow/check/bar rects have zero size so `contains` is false,
  and `barLevel` clamps to the 5 % steps at both ends.

## Gaps

No device run; caller behaviour (poll cadence vs input delivery,
touch aggregation, which panel a request was meant for) read from
`NanoMenuPrompt.cpp` at base, not observed. Whether system_server or
the session ever emits the lenient-parsed shapes (fractional times,
non-`"1"` audio warnings, blank labels) is from the writers in tree,
not from a captured request file. The Java writer's duplicate-key
semantics are `JSONObject`'s documented behaviour. Layout widths in
the probe use a synthetic measure, not the device font; the footer
finding is about the missing check, not a measured translation.
