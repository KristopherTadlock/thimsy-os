# Adversarial review: `nano/NanoButtonMapArcade.cpp` (708 lines)

Reviewed at queue base `373eaef6`. Byte-identical at current
`linux-next` tip `b7f38abd` (empty diff over the `.cpp` and `.h`), so
every finding stands at tip. Review only; no fixes.

Dedupe: the `NanoButtonMapArcade_test.cpp` review already documents
duplicate set/`#layout`/`#core` last-wins, `#soSize 12x34` parsing as
12, duplicate-pad first-wins in shipped FBNeo layouts, the cfg
comment-port and duplicate-port shapes, single-quoted cfg attributes,
symlink core/wrapper identity, and the stale-fixture problem; the
arcade-merge and arcade-inputs reviews cover the writer side. None of
those is re-raised below except where this file adds a new mechanism.

Evidence: full read of the subject, header, the production caller
(`arcadeLayer`/`mameCfgLayer` in `NanoButtonMapReaders.cpp`), the
wrapper caller (`tools/arcade-core-wrap/wrap.cpp`), and the three
shipped tables under `mods/buttonmap-arcade/` (13,222 / 6,035 / 9,113
lines; max line 433 bytes; no shipped line has an empty class or a
non-clone `\t=`). Standalone ASan+UBSan probe program against the
base code; every behaviour below marked probe-verified was observed,
not inferred.

Verdict: the architecture is the right shape — pure shared core, no
Android header, bounded reads, the platform core-suffix decision kept
in the caller (`raCoreSuffix`), fail-closed on a missing layout. The
real issues are semantic, at the two untrusted-input edges: MAME's
own cfg, where the one-pad-per-button model cannot represent what
MAME lets the player set, and the table reader, where identity is
decided by substring and malformed input is sometimes skipped or
silently truncated instead of refused.

## Medium-high

### 1. A MAME cfg that puts two game buttons on one pad deletes one of them; compound sequences are read as their first joystick token

`ArcadeLayout.button` is pad → one game button, and `applyMameCfg`
(`:596-614`) maintains it by erasure: applying `{1: 2}` to a layout
`{b:1, a:2}` erases `b` and overwrites `a=1`, so game button 2 is
gone from the layout entirely (probe-verified); `{1:2, 2:2}` ends as
`{a:2}` only. But that cfg is ordinary MAME: the player set
`P1_BUTTON1 = JOYCODE_1_BUTTON2` and left `P1_BUTTON2` at its
default, also `JOYCODE_1_BUTTON2` — in MAME that pad presses both
buttons. The panel instead shows one button's name on that pad and
no row/anchor for the other, which is exactly the "which button is
this" question the layer exists to answer. The same one-token model
flattens compound sequences in `parseMameCfg` (`:577-586`, first
`JOYCODE_1_BUTTONj` token wins, operators ignored): probe-verified
`NOT JOYCODE_1_BUTTON2` parses as button 1 → pad 2 (the opposite of
what MAME does), `JOYCODE_1_BUTTON2 OR JOYCODE_1_BUTTON3` keeps only
pad 2, and an `AND` chord would be shown as a single press. A cfg
the player edited in MAME's own menu — the input this phase was
built for — can therefore produce a confidently wrong map, with the
"MAME input settings" badge asserting it was applied. Relatedly,
`applyMameCfg` reports `changed=true` for a no-op (probe: `{3:0}`
against a layout holding only button 1, `joy` size 4), so the badge
can claim a cfg changed the map when nothing moved.

## Medium

### 2. Clone identity is a substring search, not the parsed field

`parseGame` already parses the clone form exactly (two fields,
second `=parent`, `:150-154`), but `lookup` re-decides it with
`line.find("\t=")` (`:223`, and again for the parent at `:230`).
Probe-verified both directions: a normal line with a named parent,
empty class, its own buttons/labels, and an extras field beginning
`=…` is treated as a `=parent` clone — its own fields are discarded
and the parent's line is returned with `viaParent=true`; and a real
clone whose parent line carries an extras field beginning `=…` is
refused as a chain (`kBadTable`). No shipped line has either shape
(checked: zero empty-class and zero non-clone `\t=` lines in all
three tables), so this is a latent generator/reader contract break:
the day merge.py emits a label or extra starting with `=`, or a
classless named-parent line, the reader silently returns the wrong
game's controls or no game at all. The parsed shape is already in
hand; the substring check should not exist.

### 3. An overlong line is skipped or fatal depending on where the binary search lands

`nextLineStart` (`:87-104`) promises false when no line ends within
`kMaxLine` of the probe offset, but it reads a whole `kBlock`
(4,096) chunk and returns the first newline in it however far away
it is; the `kMaxLine` check at `:100` only fires when a full block
contains no newline. Probe-verified with a 2,000-byte line between
two valid ones: looking up the set after it returns `kFound`
(the malformed line is stepped over), looking up the overlong set
or the set before it returns `kBadTable`. So `kMaxLine` (header:
"a longer line is a malformed table") is enforced only where the
search happens to land — the same table is well-formed for one game
and malformed for its neighbour, and a regenerated table with one
overlong line would fail per-game in a pattern nobody could predict
from the error. Shipped tables are far from the cap (max 433
bytes), so this bites exactly when a future table grows a field the
cap was meant to catch.

### 4. Two bounded parsers truncate silently and report success

`split` (`:48-59`) stops after 257 fields and returns what it has,
with no error channel: probe-verified, a game line whose extras
field has 260 single-char parts followed by `keyboard` parses
`kFound` with 257 extras and `layoutFor` reports
`keyboard=false` — the tail of the field, including the one extra
that changes the header note, is dropped without a trace. Labels
truncate the same way (300 labels → 257 kept). `parseMameCfg`'s
port guard (`:553`) is the same shape: 4,100 self-closing filler
ports before the real `P1_BUTTON1` port (65,734 bytes, well under
`kMaxMameCfg`) returns `true` with zero entries — the button port
past the guard is silently unapplied while the caller treats the
cfg as read. Both bounds are reasonable; reporting partial input as
complete is not, in a file whose other parsers are careful to
refuse (`kBadTable`, cfg `false` on a tag that never closes).

### 5. The header's core identity is parsed but never bound to the table asked for

`parseHeader` requires a non-empty `#core` but nothing checks it
against the core whose table was requested: `lookupArcadeGame`
takes only a path, and the caller (`arcadeLayer`) passes
`arcadeDir + "/" + tableFor(ctx.core)` and then uses `hdr.soSize` /
`hdr.upstream` for the other-core note and the layout keys for
`ctx.core`. A swapped or stale table mostly fails closed (the
layout keys differ per core, so `layoutFor` returns not-ok), with
one exception: the FBNeo-names borrow. `namesFrom` marks a set
`names=fbneo:SET`, the caller looks `SET` up in `fbneo.tsv` and
`borrowFbneoNames` accepts any line with the right button count —
if that file is actually another core's table, MAME's names are
shown under the "Button names from FinalBurn Neo" provenance note.
The tables are system files, so this needs a packaging/install
mistake; but `#core` exists in the header precisely as identity,
the duplicate-`#core` last-wins hole is already filed, and the
check is one comparison at the lookup boundary (or in the caller,
which knows the expected core).

## Low-medium

- **`layoutFor` not-ok discards the game's extras, including
  `keyboard`.** Extras are only processed after a layout is found
  (`:336-391`); probe-verified, a stick game with a `keyboard`
  extra and only an `on` layout returns `ok=false, keyboard=false`
  with profiles off, and any game on an unknown FBNeo device type
  (`kOther`) likewise. The caller returns on `!lay.ok` before
  computing header notes, so the "Needs a keyboard" note is lost
  with the layout even though it does not depend on one. Shipped
  MAME/FBNeo lines always carry both profile/device keys, so this
  needs an unusual device type or a future table shape.
- **`retroPadNames` overwrites table-provided select/start.**
  `out["select"]="Coin"` / `out["start"]="Start"` (`:643-644`) run
  after macro/extra processing, so a layout macro or extra naming
  select/start (probe: `select=Cash Out`) is silently replaced,
  and gambling/mahjong games — whose class words say the game is
  not controller-supported — still get Coin/Start rows. No shipped
  layout or extra names select/start today; it is a precedence
  decision baked in where the table cannot override it.
- **Duplicate-key precedence is inconsistent across fields.**
  Game-line layout keys and extras are last-wins (probe:
  `on:p1;on:p2` → `p2`, `r2=One;r2=Two` → `Two`), macros last-wins,
  numbered pads first-wins (already filed), and `namesFrom` is
  first-wins with invalid marks skipped (probe:
  `names=fbneo:BAD-SET` then `names=thimsy` → Thimsy). Shipped
  tables have no duplicate extra keys (checked), so nothing is
  wrong today; a generator change that emits a repeated key would
  resolve differently per field with no refusal anywhere.
- **`#soSize` accepts negative and overflowing values.** Beyond the
  filed `12x34` → 12: probe-verified `#soSize -1` and a 23-digit
  value both parse to `UINT64_MAX` (`strtoull` wrap/saturate, no
  end or range check at `:128`), after which `madeForAnotherCore`
  reports every real core as another build. Same fix as the filed
  finding; recorded here so the range cases are not missed.

## Cleared

- Bounded search and reads: header/table/line caps, `O_NOFOLLOW`
  regular-file-only open, short-read failure, one-step clone rule
  and missing-parent refusal, unsorted detection on the searched
  path (documented as such in the header).
- `arcadeKey` set-name validation, `cleanLabel` UTF-8-boundary
  truncation, `borrowFbneoNames` count/provenance refusals,
  `installedArcadeCore` wrapper step-over, and the caller's
  Linux core-suffix seam (the `_libretro_android.so` name is only
  used when the platform has no suffix of its own).
- Shipped-table shape at base: every game line's layout keys match
  its core's scheme, label counts match known button counts, no
  duplicate extra keys, max line 433 bytes.

## Refactors, in leverage order

1. Model cfg application as pad → set of game buttons (or refuse
   compound/many-to-one sequences explicitly and say so in the
   badge), and parse `NOT`/`OR`/`AND` instead of first-token-wins.
2. Decide clone-ness from the parsed fields in `parseGame`; delete
   both `find("\t=")` checks.
3. Make `nextLineStart` honour `kMaxLine` inside the block it
   already read, so malformed is malformed for every lookup.
4. Give `split` and the cfg port guard a failure channel
   (`kBadTable` / cfg `false`) instead of silent partial success.
5. Bind `#core` to the requested table at lookup; validate
   `#soSize` as a plain decimal in range.
6. Process extras (at least `keyboard`) independently of layout
   success; let table select/start names win over the defaults.

## Gaps / evidence limits

- Host-only probe (ASan+UBSan, no sanitizer findings); no device
  run, no real MAME cfg from a player's menu — compound-sequence
  syntax is MAME's documented cfg format, exercised here as
  constructed text.
- Caller reachability read from `NanoButtonMapReaders.cpp` and
  `wrap.cpp` at base; those files are not re-reviewed here. The
  wrapper passes `game.buttons` to `applyMameCfg` even for a `~N`
  count, where the header contract says -1 when not known — noted
  for the wrapper's own review, not counted above.
- Dedupe against prior PR #160 reports was by report text; the
  shipped-table checks above were run directly on the base tables.
