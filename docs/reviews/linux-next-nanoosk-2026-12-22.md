# Adversarial review: `nano/NanoOsk.cpp`

Queue base `373eaef6` (1,711 lines). Byte-identical at current
`linux-next` `6a4f8450` and on PR #164 (`af0ddc04`,
remove/drastic-runner); every finding stands at tip. Review only; no
fixes.

Dedupe: the OSK bridge findings from the `NanoMenuOverlay.cpp` review
(unconfined `osk_dir`, root writes of typed text incl. passwords
through symlinks 0644, unbounded/FIFO prefill, commit `ok` on write
failure), the layout-data findings from the `NanoOskLayouts.h` review
(missing generator, count-only coupling, digit superscript,
unreachable keyboards, label mismatches, identity popups, dead
constants), and the `NanoMenuInput.cpp` findings (nav-hook
`type:`/`submit` into a password OSK, home-hold dropping the OSK
callback) are already filed and not re-raised. This file is the
keyboard runtime those sessions type on.

Method: read the TU end to end plus `NanoOsk.h`/`NanoOskTypes.h`,
the input dispatch that gates it, opener call sites (the
`openOskForPassword` + unmask + prefill pattern), build lists, and
tests. No repo code executed.

## Architecture verdict

The shape is right — layout data in generated headers, runtime state
in `NanoOskState`, per-script engines behind `OskInputMethod`,
geometry as a pure function (`oskComputeBox`) shared by render and
hit-test, touch zones that identity-check what they captured. The
defect class is session lifecycle: there is no session object or
generation, so masking is used as a proxy for session type (twice,
after confirm was already fixed for exactly this), the closing fade
is not a state input respects, and three pieces of pending state —
the deferred-A latch, a pending paste, and the language cycle —
survive the session that created them and act on the next one. The
256-byte buffer cap is likewise a property of two insert paths, not
an invariant. Android leakage is concentrated in paste
(properties + `/data/system/...`) inside otherwise shared `[core]`
code. No compiled test links the TU.

## High

### 1. Cancel is keyed on masking, not on having a callback: plain-text fields don't cancel

`closeOsk()` (`:1107-1128`) only tears the session down — clear
callback/prompt/query/plaintext, `wizBack()` — `if
(mOskPasswordMode)`. But the common opener pattern is
`openOskForPassword(...)` followed by `mOskPasswordMode = false;
mOskPlaintext = true` plus a prefill (rename, URL, shell command,
`name=value` property, playlist/collection names, SSID/IP/date-time
wizard fields, overlay-bridge `text` fields, filter fields — dozens
of call sites). `oskConfirm()` (`:1139-1144`) documents this exact
bug class for confirm and keys off the callback; cancel still keys
off masking. Consequences on B: callback, prompt, and typed value
are retained indefinitely after the fade (only a later `openOsk*`
overwrites them); wizard plain fields don't `wizBack()`, so the
first B just closes the keyboard over the wizard text screen and a
second B is needed to actually back out; and combined with finding
2, a queued/double Start or action-tap during the ~250 ms closing
fade submits the cancelled value to the retained callback. Fix:
key cancel teardown on `mOskPasswordCallback`, as confirm does,
keeping search-OSK query retention only when there is no callback.

### 2. No `closing` guard: input stays live through the fade-out, and latches survive confirm/cancel

`mOskActive` stays true until `renderOsk()` finalizes the fade
(`:1210-1216`), dispatch gates only on `mOskActive`, and inside this
file none of `oskAPress` (`:805`), `oskARelease` (`:844`),
`oskConfirm` (`:1130`), `oskPaste` (`:672`), `oskInsertCp`/
`oskBackspace` (`:571`/`:605`), `oskMoveCursor` (`:976`),
`oskTouchAt` (`:929`, secondary panel), or `oskTick` (`:858`)
checks `mOsk.closing`. Primary-panel touch zones are gated
(`:1231`); gamepad, hardware keyboard, and secondary touch are not.
Neither confirm nor cancel clears `aDownMs/aPressRow/aPressCol`,
`miniOpen`, `inAction/inLang`, or `mOskPastePending`. Triggers:
cancel a masked field then type during the fade — characters land
in the cleared buffer as a search query (`mOskPasswordMode` already
false, so `updateSearchResults()` runs) and remain as the visible
search after close; hold A on a popup-bearing letter and press
B/Start before releasing — cancel may `wizBack()` into a previous
text field or confirm's callback may open the next field, and
releasing A inserts the latched character into that new field (the
long-press tick likewise opens the accent popup during fade-out,
and A then commits a cell post-submit); double-confirm falls into
the search path and clears `mSearchActive`, or, if the first
callback synchronously opened the next field, confirms that field
with its prefill/empty value. Fix: one `closing` check at the input
entry points plus latch invalidation (or a session generation) on
close/confirm/open.

## Medium-high

### 3. Paste is not bound to the session that requested it; the reply is read unbounded and inserted raw

`oskPaste()` (`:672-681`) sets `mOskPastePending`/nonce; nothing
clears pending on open/close/confirm/cancel, and `resetForOpen()`
doesn't know about it. `oskTick()` (`:880-898`) inserts whenever
the nonce echoes and *some* OSK is active: press Y in field A,
cancel/confirm, open field B within bridge latency (or Y during
the fade, finding 2) and the clipboard lands in B — requested in a
search box, delivered into an SSH-password or shell-command field,
where one Start submits it. If the OSK stays closed the pending
flag persists indefinitely, so the next open minutes later inserts
the old clipboard immediately. The nonce comment (`:877-879`) is
true of the reply, not of the session. The reply file is also read
whole into memory (`:888-895`, unbounded `clip.append`) and copied
again in `oskInsertString` (`:655`) before the 256-byte cap
truncates: a multi-MB clipboard is a memory-pressure DoS in the
privileged UI for a 256-byte result. And the insert is raw
(`:649-666`): embedded NUL, `\n`/`\r`, ESC/control, bidi controls,
and invalid UTF-8 all enter the buffer — consumers are
line/config/shell shaped (shell-command field, `name=value`
property, rename, SSID, passwords), so a trailing newline fails
auth invisibly and NUL makes the callback value disagree with
every `c_str()` consumer and the mask count. Paste also bypasses
the IME, so pasting mid-composition inserts at the caret and the
pending composition later commits after it, scrambling order with
stale candidates. After a successful paste the contents are left
in `/data/system/nano_clipboard.txt`, never truncated/unlinked,
including when pasted into a password field (extension of the
filed overlay write issue, different file). Fix: bind pending
paste to a session generation, read at most `room`+slack bytes,
sanitize/validate, clear the file.

## Medium

### 4. Every plain-text field editor drives game search per keystroke and leaves search state behind

All edit paths gate `updateSearchResults()` on `!mOskPasswordMode`
(`:586`, `:597`, `:621`, `:631`, `:664`, `:730`, `:815`) — masking
again, not session type (finding 1's pattern). For callback fields
with masking off, each keystroke/backspace/paste/language-cycle
runs a full scan of all systems' game names against the field
value, and the confirm callback path (`:1144-1155`) never clears
`mSearchActive/mSearchResults`, so after submitting a URL, shell
command, rename, or property value the XMB comes back showing the
typed value as a live search with filtered results. Masked fields
are correctly excluded; the gate should be "search session" (no
callback), not "not masked".

### 5. The 256-byte cap is bypassed by every IME path, and preview windowing is quadratic in the now-unbounded buffer

`kBufferCap` (`:61`) is enforced only on direct insert (`:592`)
and paste (`:653`). When `mOsk.im` consumes the key (`:582-590`)
the engines insert via their own uncapped `insertAtCaret`;
candidate choice (`:811`) and `commitComposing` on language-cycle
(`:714-720`) and confirm (`:1131-1137`) are likewise uncapped, and
callers prefill `mOskQuery` directly. In ko/zh/ja the committed
buffer grows without bound, defeating the cap for downstream
consumers (fixed-size fields, bridge out-file, config values).
The LTR preview window loop (`:1444-1453`) then calls `width(s,e)`
— substring allocation plus O(n) `measureText` — per codepoint
step, every frame: O(n²) with n unbounded, and each distinct
substring is inserted into `measureText`'s never-invalidated,
unbounded `mTextWidthCache`, so OSK typing/windowing grows that
cache for the life of the process (unlike `mBidiCache`, which has
a size backstop for exactly this reason). Even at cap it is ~128
iterations of up-to-256-byte measures per frame.

### 6. Candidate bar: no reserved geometry, drawn under the preview, off-panel candidates selectable, stale index unvalidated

`oskComputeBox`/`oskComputeTouchBox` (`:184-324`) reserve
preview/prompt/footer/touch-bar height but nothing for candidates;
chips draw at `cy = panelY + 4·sf` (`:1330-1345`), exactly over
the prompt/preview line, and the preview is drawn afterwards, so
white preview text lands on the white selected chip (only the
wizard-field path, which skips the preview, escapes). The draw
loop stops at the panel edge (`:1335`) but D-pad navigation walks
the full list (`:994-1001`) with no scrolling/paging, so
candidates past the first screenful — common for Pinyin syllables
— can be focused and committed blind; a single long Japanese
candidate draws and touch-zones past the panel unchecked.
Separately, `oskAPress` (`:808`) checks only `candFocus >= 0`,
never `< candidates.size()`: focus a late candidate, backspace
(`:617-624` refreshes `candidates` without clamping `candFocus`
or clearing `inCandidateBar`; same in `oskInsertCp` `:582-589`),
press A, and `chooseCandidate(staleIndex)` is called out of range.
If candidates become empty, `inCandidateBar` stays true with
Left/Right/Up dead and only Down escaping, no on-screen
indication; `oskToggleSym` (`:705-712`) likewise leaves
`inCandidateBar`/candidates set across a page flip, so R1 with the
bar focused leaves A choosing a candidate instead of pressing
SYM-page keys.

### 7. Masked passwords render composing text and candidates in the clear; language choice latches across sessions

The preview value is masked (`:1382`), but candidate chips
(`:1331-1345`) and the composing segment (`:1390`, drawn
`:1426-1428`/`:1464-1467`) are unconditional: typing a password
in Korean/Chinese/Japanese shows the in-progress
syllable/pinyin/kana and candidate hanzi/kanji in plaintext while
committed characters show `*`, and candidate choice reveals the
committed character's identity. Relatedly, `mOsk.langCycleIndex`
is not reset by `resetForOpen()` and `oskApplyLocale()`
(`:398-407`) prefers it over the UI locale on every open: cycling
language once in search silently makes every later field —
including password fields — open in that script/IME/RTL direction
until cycled back, with no persistence or indication of why; and
the first cycle press always lands on en-US index 0 regardless of
current locale or direction (`:721-722`), so a de/fr/ko user's
first Lang press goes to en-US and an en-US user's is a no-op.

### 8. Secondary-panel touch cannot reach popups or candidates, and slide-to-correct is a facade

`oskTouchAt` (`:930`) returns immediately if `miniOpen ||
inCandidateBar`, and the path has no long-press generation: tap
activates instantly (`:965`), holding/sliding only moves focus.
On the secondary panel accent popups and candidate selection are
unreachable by touch, and if a popup was opened by gamepad, touch
is entirely dead until dismissed by pad. The comment at
`:951-952` ("held slide just moves the focus so the user can
correct before lifting") is false: the key already fired on the
press edge; sliding to another key/action/lang and lifting
activates nothing — but sliding onto Action/Lang *does* leave
`inAction/inLang` set after lift (`:939-949`), so the next
gamepad A confirms/cycles instead of typing. (Primary-panel touch
zones do this correctly, with hold-to-popup and identity checks,
`:1561-1572`.)

### 9. The deferred-A latch is bare row/col indices, reinterpreted against whatever keyboard is current at release

`oskAPress` (`:831-832`) stores only indices; `oskARelease`
(`:849-851`) and `oskTick` (`:862-872`) resolve them against
`oskCurrentKb()` at that later moment, even `clampFocus`-mutating
the latch. Switching page (R/Sym), cycling language, or any
layout change while A is held makes release commit a different
key — possibly Shift/Delete/Mode — than the one pressed,
defeating the stated latch intent (`:826-830`). Contrast the
primary touch zones, which capture and identity-check `kb`
(`:1561`). Store the kb pointer/page (or the key) with the latch.
Same class: `oskCycleLanguage` doesn't close an open popup (latent
via current in-file callers, which are blocked while `miniOpen`,
but `renderOsk:1578` would index `kb->rows[miniOriginRow]` on the
new keyboard), `oskToggleSym` leaves `miniPopupIndex` stale, and
`rememberedX` (`:1043-1079`) is an absolute pixel X never
invalidated on page/language/resize, so Up/Down from space probes
a stale column after any geometry change.

### 10. Android platform leakage in shared core; paste is a facade on Linux

Unconditional `#include <cutils/properties.h>`, `<utils/Log.h>`,
`<linux/input.h>` (`:35-40`), `property_set/get` plus hardcoded
`/data/system/nano_clipboard.txt` in the state machine (`:678`,
`:882-888`), `BTN_*` codes in render (`:1683-1684`). The comment
at `:906-908` claims the touch path "stays free of the property
API," but the file as a whole doesn't; there is no
clipboard/platform seam, so on Linux this needs compat shims or
Y:Paste — advertised in the footer (`:1679-1681`) — silently
times out after 1500 ms. `LOG_TAG`/`utils/Log.h` are unused
in-file.

## Medium-low / low

### 11. Navigation model mismatches

- **Left/Right can jump diagonally** (`:1035-1040`, `:1056-1070`):
  the nearest-center search constrains direction only for Up/Down.
  Left from a narrow key right of the space bar probes near the
  row above and a key there wins over the far-away space center,
  so Left moves *up* instead of onto space (mirror for Right from
  Shift); vertical moves constrain side but not adjacency, so
  sparse rows can be skipped.
- **Portrait/touch geometry vs nav model** (`:1008-1025`,
  `:1039`): action/lang are below the grid in portrait and
  side-by-side in the touch bar, but nav hardcodes "Right edge →
  Action, Down → Lang, Left → grid." Down from the bottom row
  never reaches the buttons in portrait; `inAction` Right and
  `inLang` Right/Down are dead; candidate-bar Up is dead and
  Left/Right don't wrap/exit; entering candidates from Action
  then Down lands on stale grid focus, not back on Action.
- **RTL caret keys move the wrong visual direction**
  (`:635-644`): caret-left/right always move to logical
  prev/next, so on Hebrew/Arabic keyboards the on-screen ← moves
  the caret visually right. Nav Left/Right is geometric (correct
  visually), making the two inconsistent. The RTL/mixed preview
  branches (`:1401-1431`) also have no windowing (at cap, ~128
  Arabic/Hebrew chars overflow the panel) and pin the caret to
  the visual-left/string-end regardless of `mOsk.caret`, so
  caret moves and backspace-at-caret edit a position the user
  cannot see.
- **Shift double-tap window not broken by typing**
  (`:687-698`): `lastShiftClickMs` is never reset by typing,
  language cycle, or `oskToggleCaps`, so Shift → letter (one-shot
  consumed) → Shift within 250 ms of the first Shift unexpectedly
  engages caps lock; once locked via double-tap, rapid shift
  presses keep re-locking (timestamp refreshed at `:696`), so
  caps can't be cancelled until a >250 ms pause.
- **Numeric fields ignore the caret** (`:574-581`, `:608-616`):
  insert appends at the end and truncates to the first 8/4
  digits, backspace drops the last digit; fixing a middle digit
  of a prefilled date/time is impossible without deleting through
  it, and any `mOskFieldFmt` other than 1 is silently time. No
  range validation here (`9999/99/99` is well-formed to this TU).
- **Empty/invalid popup swallows the character** (`:833`,
  `:739-741`, `:872`): deferred is decided by `popupIndex >= 0`
  alone; if `oskOpenPopup` then rejects (out-of-range or empty),
  `aLongFired` is still set and release commits nothing.
  Conversely popup-bearing keys with `glyph != GLYPH_NONE` or
  negative codes activate on press, making their popups
  unreachable by gamepad. `oskCommitPopupCell` (`:764`) and
  nav/render (`:981`, `:1577`) index `kOskPopups[miniPopupIndex]`
  without the upper-bound check `oskOpenPopup` has — safe only by
  convention.

### 12. Rendering/text edges

- **Masked caret uses byte offsets into the mask string**
  (`:1433-1458`): `value` is one `*` per codepoint but splits at
  `mOsk.caret`, a byte offset into the unmasked buffer, merely
  clamped. With multibyte input and caret moved left from the
  end, the drawn caret stays at/near the end, so the user
  misjudges where backspace/insert will act. ASCII and
  caret-at-end unaffected.
- **Korean shifted jamo committed but never shown**
  (`:796-798` vs `:1508`): commit maps through
  `koreanShiftJamo` under shift, but `drawKeyCap` only transforms
  `caseFoldable` labels and Korean keys are not `caseFoldable` —
  the one script where shift changes the character has no cap
  feedback beyond the accent-coloured shift key.
- **Codepoints, not grapheme clusters** (`:92-106`,
  `:1448-1458`): caret/backspace/window boundaries can land
  inside Thai combining sequences, Arabic diacritic stacks, ZWJ
  emoji, or base+combining pairs from paste/prefill; backspace
  deletes half a cluster and split `before`/`after` draws break
  shaping at the caret.
- **No text fitting** (`:1509`, `:1599`, `:1376`, `:1679-1680`,
  `:254`): label scale is by codepoint count only, never measured
  against cap/panel; the budget shrink (`:273-278`) can scale
  `kbW/kbH` down with no floor while `ks = sf` stays fixed, and
  `measureText` additionally multiplies by the user Font Size
  (0.85–1.30) the box geometry ignores, so glyphs overflow caps
  on short/wide surfaces at large font settings and long
  translated prompts/footers overflow the panel. `actW` is
  unbounded from the measured action label: a long translation
  drives `kbW` (and via the min-key clamp, `capW`) negative in
  the non-portrait layout, inverting grid geometry. In the touch
  bar, `actW == langW` (both from the action label) can push
  `langX` left over the toggle button on narrow portrait, and
  hit-test order awards the overlap to the toggle.
- **Per-frame allocation churn** (`:1371-1390`, `:1495-1509`,
  `:1564-1572`, `:1689-1706`): label/value/composing rebuilt,
  password re-masked, a `std::string` per key cap plus
  `utf8Upper` per case-foldable key under shift, ~45 touch zones
  re-registered with capturing lambdas, candidate strings copied
  into lambdas, footer prefixes re-split/measured quadratically
  in footer length. Bounded (SSO, small footer) but constant
  allocator/`std::function` traffic on the render thread; the
  unbounded part is finding 5's cache growth.
  `setGlyphAtlasAA(false)` (`:1202`) is also never restored in
  this TU, so later same-frame draws inherit it.

### 13. Touch-frame edge-state staleness; no in-file key repeat contract

`oskTouchFrame` (`:910-927`) early returns (invalid ranges,
`mTouchRawX < 0`) skip updating `mTouchWasDown`, so a press begun
during invalid data fires as a spurious tap when data becomes
valid, and a release during invalid data makes the next real
press register as `tap == false` (missed key). `mTouchRawY < 0`
isn't checked (clamps to the top edge), and out-of-range raw
coords clamp onto edge keys instead of missing. In `oskTouchAt`,
touch-expanded key rects overlap in gaps and first-match
row-major iteration systematically awards gap touches to the
upper/left key. Holding A/X on Delete/Space/letters activates
once — `pressStartMs` (`:776`, `:801`) is write-only in this
file — and if the caller synthesizes repeat by re-calling
`oskAPress`, each repeat resets `aDownMs` (`:835`) so long-press
never fires and the first latched char is lost; repeats on
Lang/Action would cycle/confirm repeatedly, and a repeat while
`miniOpen` commits the popup cell. `OSK_VOICE` (`:791`) is a
silent no-op facade if any layout emits it.

### 14. Latent memory-safety edges and dead code

- `oskCaretLeft` (`:635-638`) passes an unclamped caret to
  `utf8PrevStart` (`:92-97`): caret > buffer size reads
  `s[pos-1]` out of bounds. `oskCaretRight` (`:640-644`) with a
  negative caret indexes `s[negative]` via `utf8NextStart`
  (`:100-106`). Insert/backspace/render all clamp; caret moves
  don't. Reachable if any caller clears `mOskQuery` without
  resetting caret while the OSK is up.
- `clampFocus` (`:543-548`) dereferences `kb->rows[row]` after
  clamping row to `rowCount-1`; a zero-row/zero-key layout
  indexes -1. Current tables are non-empty.
- `oskSetLanguage` (`:410`) `strcmp(code, …)` with no null check
  (only caller passes non-null; `oskPickLayout:349` has the
  guard). `utf8Encode` (`:70-85`) doesn't reject
  surrogates/>U+10FFFF and `utf8DecodeAt` (`:108-125`) accepts
  overlong/surrogate encodings — inputs are trusted layout
  labels, impact limited to malformed prefill/paste
  round-tripping as invalid UTF-8 (finding 3).
- Password hygiene: `clear()` on query/prompt and the `pw` copy
  in confirm (`:1146-1154`) don't zeroize; buffer capacity
  retains secret bytes in the long-lived `NanoMenu` object. Low
  on a single-user handheld.
- Dead/redundant: `M("it","CH")` in the QWERTZ branch
  (`:370-372`) unreachable (returned QWERTZ_CH at `:369`);
  `oskAPress:812-813` ternary immediately overwritten by the
  identical `if`; `glyphFor` GLYPH_DELETE case bypassed by the
  draw special-case.

## Test coverage

Effectively none for this TU. `nano/build/sources.txt:165` lists
`NanoOsk.cpp` in the app section and `nano/Android.bp:196`; the
`[test-unit]` section includes `NanoBidi.cpp`/`NanoUtf8Case.cpp`
and their tests but no OSK production file, and no
`NanoOsk_test.cpp` exists. `tests/unit/test_ime_choice.py` covers
the Java IME-choice helper, not this keyboard;
`test_nano_units.py` only string-pins OSK-adjacent call sites in
other files. Neighbouring infrastructure is tested
(`NanoUtf8Case_test.cpp`, `NanoBidi_test.cpp`), but the OSK's own
`toUpperCp`/`utf8Upper` wrappers — with their deliberate
ß-stays-ß and Greek-tonos divergences (`:135-160`) — are not the
tested functions. Untested despite being pure/host-testable:
`oskComputeBox`/`oskComputeTouchBox` geometry (the comment at
`:178-180` even claims host-testability), `oskPickLayout`, UTF-8
caret helpers, `maskPassword`, `oskFormatNumeric`, buffer-cap
behaviour, and all session lifecycle — which is how findings
1–3 shipped.

## Checked and cleared

- Direct-insert and paste cap arithmetic, caret clamping on
  insert/backspace, paste truncation never splitting a UTF-8
  sequence (it over-truncates by dropping the straddling
  sequence, `:656-661`).
- Popup open/commit bounds (`popupIndex`, `miniFocus`),
  candidate touch-zone revalidation against the current
  candidate string, key-zone capture of `kb` pointer identity
  before activation.
- Deferred-key latch intent (press-time key committed on
  release, `:826-856`) and long-press targeting the latched key
  — correct as designed; the gaps are invalidation (finding 2)
  and index-only identity (finding 9).
- Confirm callback reentrancy basics: callback moved out and
  session state cleared before invocation (`:1145-1154`), so a
  callback that synchronously opens the next field isn't
  clobbered by the outer confirm.
- Shift/caps/page/focus/candidates reset on open; IME singletons
  reset on language select; language cycle commits composition
  before switching; numeric fields bypass IME and paste.
- `oskPickLayout` null code/region handling; language label
  buffer bounds; geometry division guards (`H>0`, touch range
  checks `:912-919`); `utf8DecodeAt` bounds-checks and returns
  U+FFFD with advance 1 on malformed input, `utf8Upper` cannot
  infinite-loop; `toUpperCp` tonos overrides applied consistently
  to label draw and commit, ß staying ß deliberate and
  consistent.
- Touch `keyRect` gap expansion (`:337-346`) exactly tiles the
  standard grid gaps and clamps to keyboard bounds; portrait
  `actBelow` stacking accounts for both buttons plus footer;
  panel top clamped (`:290`).
- No logging of typed text/password in this file; mask is one
  glyph per codepoint (`:1184-1191`).

## Refactors, in leverage order

1. **Session object/generation**: one struct owning
   callback/masking/prompt/query/caret/pending-paste/A-latch,
   created on open, invalidated on close/confirm; input entry
   points check `closing`/generation. Closes findings 1–3 and
   most of 9.
2. **Gate search updates on session type** (no callback), not
   masking, and clear search state on callback confirm
   (finding 4). Same one-line class as 1.
3. **Make the cap an invariant**: enforce at the buffer
   (`OskBuffer` insert helper the engines must use), including
   prefill truncation; window preview by measured prefix widths
   once per change, not per frame (finding 5).
4. **Candidate bar geometry + bounds**: reserve height in
   `OskBox`, page/scroll candidates with visible selection,
   clamp `candFocus` wherever `candidates` is refreshed, clear
   `inCandidateBar` when empty/on page flip (finding 6).
5. **Mask composing/candidates in masked sessions** (or disable
   IME candidate display), reset/derive language from locale on
   open unless explicitly persisted, first cycle relative to
   current locale (finding 7).
6. **Clipboard seam** behind `nanoplat::` (Android bridge vs
   Linux), with session binding, bounded read, sanitization;
   footer advertises Paste only where the seam answers
   (findings 3, 10).
7. **Host test for the pure parts** (geometry, pick-layout,
   caret helpers, numeric format, mask, cap) plus a session
   lifecycle test with a fake callback — the TU is already
   shaped for it (test coverage section).
8. Secondary-touch long-press/candidates parity or explicit
   non-goal, nav adjacency constraint, RTL caret/windowing,
   grapheme-aware caret (findings 8, 11–13).

Gaps: static review only, no device/host run, no code executed,
no crafted clipboard/prefill PoC, dedupe by report text; caller
key-repeat synthesis, bridge write behaviour, and Linux property
compat shims traced from in-repo text only.
