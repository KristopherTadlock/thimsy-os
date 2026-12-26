# Adversarial review: `tools/arcade-inputs/mame_portnames.py`

Queue base `373eaef6` (385 lines, review #458). The file is
byte-identical at linux-next tip `37b9da6ac` and at review head
`c852c2330` (sha256 `9abf2cb7…`, empty diff base→tip and
base→head), so every finding stands at tip. Review only — no
fixes, no merges.

Evidence: read the file in full; its consumers `merge.py`
(`mame_rows`/`apply_portnames`/`portnames_in_order`/`mame2003_rows`/
`fbneo_mark` via `bits`, `portnames_for`), `button_order.py`
(`from_masks`/`order_map`/`same_order`), the sibling readers that
reuse its lexer (`fbneo_src.py: strip_comments`, `mame078_ports.py:
calls/int_value/read_args/strip_comments/Source.pick`),
`fetch_sources.sh` (pinned mame0289 sparse clone), the
`PortNames` class of `tests/unit/test_arcade_inputs.py` (10 tests,
run green at the local extract) and its two fixture files, and the
committed tables (mame.tsv 13,201 rows, 212 pedal extras, no
backslash labels; mame2003_plus.tsv 6,022 rows). Host probes
importing the extract exercised every "probe" claim below.

Deduped against prior PR #160 reviews, cited not re-raised: the
`merge.py` review (`apply_portnames` installs labels without a
length check and overwrites extras; `render` validates almost
nothing it ships; `safe_text`'s silent 40-char truncation — the
same cap `clean_name` applies here; regeneration inputs accepted
silently) and the `test_arcade_inputs.py` review (regeneration and
shipped-source tests skip in CI; excerpt-shaped coverage of the
readers, 55–69% each; crosscheck floors). The docstring's own
misses (device-slot ports, e.g. Neo Geo) are stated, not findings.
What follows is this reader itself: what it does with MAME source
shapes its fixture does not contain, and how its failures differ
from its one loud failure.

## Verdict

The safety shape is right where merge.py can check it: names are
only applied when the highest/count agrees with `-listxml` or
controls.c, disagreeing fields go generic, and `bits` feed a
position proof that refuses multi-place or non-one-bit buttons.
The weakness is that this file almost never says "I could not read
this". A missing `PORT_INCLUDE` fails the set (`ev.failed`), but a
missing, ambiguous or indirect macro, a dead `#if 0` definition, a
wrong-folder block pick, a cocktail-only button and an empty
source tree all produce a confident, partial or wrong summary —
and the count gate in merge.py cannot tell a partial read whose
highest index still matches from a complete one. Wrong or missing
names ship as fact; nothing in the generation report counts them.

## Medium-high

### 1. Partial reads are indistinguishable from complete ones (probe-verified)

`Evaluator.include` sets `failed` when a block cannot be picked
(`:207-212`), and `scan` drops the set. Every other failure to
resolve is silent:

- A macro whose body contains no literal `PORT_` is never recorded
  (`add_file`, `:156-157`), so an alias/wrapper macro
  (`#define WRAP INNER`) expands to nothing: probe, buttons
  1/2/3 with button 2 behind `WRAP` summarise as
  `highest=3, count=2, labels=["One","","Three"]` — and merge.py's
  known-count gate (`highest == n`) applies those labels. The
  blank is indistinguishable from "MAME gives no name".
- An ambiguous macro (two same-folder definitions, `pick` returns
  None) and a macro past `MAX_DEPTH` are likewise skipped
  (`:258-260`), where the same ambiguity in a `PORT_INCLUDE`
  fails the set. Probe: ambiguous `M` for button 2 yields
  `highest=1, count=1` with no failure flag.
- A macro invoked with too few arguments is expanded anyway
  (`zip(params, args)`, `:265`): probe, `M(9)` for `M(a,b)` leaves
  `PORT_PLAYER(b)` unevaluated, `int_value("b")` is None, and
  player None means player 1 — the field is counted as P1's.
  Substitution also rewrites inside string literals, which C
  does not: the same probe turned `PORT_NAME("a is literal")`
  into `"9 is literal"`, a shipped label if the count gate passes.
- Unknown identifiers in a block (a device-config call, a macro
  from a header outside `src/mame`) are ignored by design, with
  no count anywhere.

`scan` returns no diagnostics at all — no per-set failure reason,
no tally of unresolved macros — so a MAME bump that renames a
macro or moves a block into a device silently thins the names in
the next regenerated table, and the only tripwire is the
crosscheck floors the test review already found loose.

### 2. The preprocessor is not modelled: dead code shadows live code (probe-verified)

`add_file` collects `#define`s, `INPUT_PORTS_START` blocks and
`GAME()` entries from the whole file text (`:151-170`) with no
`#if`/`#ifdef` handling, and every tie-break is first-wins:
`games.setdefault` (`:169`), `pick` returns the first same-file
entry (`:176-178`). Probe: a block inside `#if 0` preceding the
live block of the same name wins — the set summarises with the
dead block's `"Dead"` label. The same applies to a `GAME()` in a
disabled region (first entry for the set wins over the live one)
and to conditional variants of a macro, where the first variant
in file order is used for every set regardless of the condition.
MAME drivers do carry `#if 0` and config-conditional port blocks;
whether any shipped set is currently misread this way cannot be
checked without the fetched tree (gap below), but nothing in the
reader would notice if one were.

`pick`'s folder heuristic compounds it (`:172-183`): with several
definitions and exactly one in the including file's folder, that
one is used even when the driver includes another folder's header
(`INPUT_PORTS_EXTERN` across folders). Probe: same-folder
`"SameFolderWrong"` beat the intended other-folder block. If the
wrong block's highest index matches `-listxml`, its names ship.
And `scan`'s walk sorts files within a directory but not
directories (`:344-345`), so first-wins ties between folders
resolve in filesystem order — the same source tree can summarise
differently on two machines.

### 3. `scan` of a missing or empty tree is a successful empty result (probe-verified)

`scan("/nonexistent")` and `scan` of a tree whose `src/mame` is
empty both return `{}`. merge.py's `portnames_for` guards only
that `src/mame` is a directory, so a truncated sparse checkout
(interrupted fetch, wrong `OUT`) regenerates all three tables
with every MAME name stripped to generic and every `names=fbneo:`
mark unproven, exiting 0 with a normal-looking report — the
report counts rows, not named rows. The hand-check `main` has
the same shape: a requested set that is not found prints nothing
and exits 0. There is no floor (sets found, sets named) anywhere
in this file for a caller to check.

## Medium

- **Cocktail fields count as player 1's buttons, but not as
  positions** (`player1`, `:298-320`): `bits` excludes
  `PORT_COCKTAIL` fields, labels/count/highest do not. Probe: a
  cocktail-only `IPT_BUTTON2` gives `highest=2, count=2,
  labels=["One","CocktailOnly"]` with no bit for button 2. Where
  the cocktail side carries its own `PORT_PLAYER(2)` it is
  filtered, but a cocktail field without one inflates the count
  (merge.py then refuses the names entirely, or, on the `~count`
  path, adopts the inflated highest) and can put the other side
  of the cabinet's name on P1's panel. `PORT_CONDITION` is
  recorded (`f.cond`) and then never read: mutually exclusive
  conditional fields are all counted, and a conditional pedal is
  shipped as an extra unconditionally. The fixture's conflict
  case is saved only by the disagreeing-names rule.
- **Pedals: first field wins, no disagreement rule, pedal 3
  dropped** (`:317-319`): unlike buttons, two `IPT_PEDAL` fields
  with different names keep the first in port-iteration order
  (probe: `"GasA"` over `"GasB"`, silently); `IPT_PEDAL3` is in
  `ANALOG` but never enters `pedals`, so a clutch name is lost
  even though the docstring promises "player 1's pedals".
  212 committed mame.tsv rows carry pedal extras from this dict.
- **Field type and player must be bare tokens** (`:235`,
  `:248`): `PORT_BIT(..., IPT_BUTTON1 | IPT_HOLD)` — a
  combined type, which the sibling `mame078_ports.py` reader
  handles by extracting words from the type argument — is not
  `IPT_BUTTON1` here, so the button vanishes from
  count/highest/labels (probe: 5 buttons read as 4, button 1
  gone, labels shifted against the count gate). A symbolic
  `PORT_PLAYER(PLAYER2)` evaluates to None and is treated as
  player 1 (probe: its `"P2Name"` label counted for P1; only the
  `OTHER_PLAYER` name regex saved the name, not the count/bits).
  Mask expressions are the same shape: `(1<<8)-1` and C octal
  `010` give mask None (probe), so the button counts but its bit
  is `(tag, None)` and every position proof for the set refuses;
  `0b1000` works only because `b` is a hex letter in the
  `int_value` charset.
- **`PORT_START` overwrites, `PORT_MODIFY` before the include is
  lost** (`:219-226`): probe, include-then-`PORT_START` of the
  same tag discards the included fields (`highest=2, count=1`),
  and modify-then-include discards the modification. MAME's own
  `field_alloc` semantics are what the plan cites for the
  modify-replaces-bits rule; re-starting a tag is at best a
  driver error MAME would flag, here it is a silent partial
  read. State also leaks across `PORT_INCLUDE`: `cur`/`last`
  remain the included block's last port/field, so a `PORT_NAME`
  after an include renames the included block's last field
  (probe-verified) and a following bare `PORT_BIT` lands in the
  included port.
- **Non-literal port tags crash the whole scan** (probe):
  `PORT_START(TAGMACRO)` makes the tag None (`string_value`
  returns None, `:220`); when the same button is also read from a
  named port, `summarise`'s bits sort compares None with str and
  raises `TypeError`, aborting `scan` for every set, not just
  this one. A tag built by macro stringize/concatenation is
  exactly the shape a driver refactor would introduce.
- **Unbounded indices and shifts** (probe): `IPT_BUTTON1000000`
  builds a 1,000,000-entry labels list; there is no cap near
  MAME's real `IPT_BUTTON1..16`, and `IPT_BUTTON0` is counted in
  `count` while excluded from `labels` (`highest=0, count=1,
  labels=[]`), which merge.py's `~count` path turns into
  `buttons="0"`. `int_value` is `eval` over a restricted charset
  (`:133-141`) — no names are reachable, but `1<<1000000`
  evaluates to a million-bit int, and a larger shift is a memory
  DoS. Macro expansion is depth-capped (24) but not
  work-capped: a branching macro chain 12 deep took 1.2 s in
  probe; depth 24 is ~4,000× that. The input is the pinned,
  hash-checked MAME tree, so this is a robustness bound, not an
  attacker path — but a single malformed driver line hangs
  regeneration instead of failing it.
- **String handling is literal, not C** (`string_value`,
  `:125-131`): escape sequences are not decoded (`"Fire\tNow"`
  ships as the two characters `\t`; no committed label currently
  contains a backslash), and a name wrapped in a translation
  macro (`_("Fire")`, `N_("Fire")`) returns None and goes
  generic. `strip_comments` does not know C++ raw strings or
  digit separators; an unterminated block comment or string
  silently eats the rest of the file, after which the truncated
  block simply summarises short. `default_names` (`:364-371`)
  is dead code outside its test — nothing in merge.py calls it —
  and its regex breaks on an escaped quote in a default name.
- **Architecture:** this is the lexer three readers share
  (`strip_comments`/`calls`/`read_args`/`int_value`/`Source.pick`
  are imported by `fbneo_src.py` and `mame078_ports.py`), but the
  sharing is by import of a tool whose own contract (what a
  complete read is, what failure looks like) is nowhere stated:
  `failed` covers includes only, `cond` is written and unread,
  `analog` is computed and, for pedals aside, unused by merge.py.
  The sibling reader already solved two of these shapes
  (word-extracted types, `IPF_COCKTAIL` exclusion from both
  sides); the fixes belong in the shared layer, not per reader.

## Checked / cleared

- Comment stripping keeps string/char literals and does not let a
  `/*` inside a `//` comment open a block comment; commented-out
  fields do not parse (fixture-pinned).
- `PORT_MODIFY` bit replacement, dip/config/service fields taking
  bits from a button, `PORT_BITX` name argument, `#p` stringize
  and `##` paste in driver macros, adjacent string literals,
  generic/`%p` name suppression, device-tag and P1-prefix
  stripping, disagreeing-names-go-generic: all behave as
  documented on the fixture shapes, and the 10 `PortNames` tests
  pass.
- `int_value`'s eval cannot reach names or builtins through its
  charset; the exposure is size, not code execution.
- Object-like macros with a parenthesised body
  (`#define BTNS (PORT_BIT...)`) parse correctly — the space
  keeps them object-like, as in C.
- `bits` recording is conservative for the position proof:
  multi-place and multi-bit buttons are recorded faithfully and
  `button_order.from_masks` refuses them; nothing here can make
  an unproven order look proven, only lose a provable one.
- Determinism within one machine: labels/bins are sorted or
  index-ordered; the nondeterminism is only the cross-folder
  first-wins tie in finding 2.

## Refactors, in leverage order

1. Make failure total and counted: unresolved/ambiguous/indirect
   macros, unknown block-level calls and depth overruns set the
   same `failed` an unresolved include does (or return a per-set
   diagnostic), and `scan` returns tallies (sets, named,
   failed-by-reason) that merge.py prints and floors. Record
   macros whose body invokes another recorded macro, not only
   those containing literal `PORT_`.
2. Floor the scan: refuse a missing/empty `src/mame` and a
   named-set count far below the pin's known figure, in `scan`
   itself so the hand-check CLI inherits it.
3. Model the preprocessor minimally: drop `#if 0` regions (and
   refuse or count blocks/games/macros defined under any
   conditional), sort directories in the walk, and make duplicate
   `GAME()`/block definitions a reported ambiguity instead of
   first-wins.
4. Player-1 filtering in one place: exclude cocktail fields from
   labels/count as from bits, decide conditional fields
   explicitly (count once, name only if unconditional), pedal
   disagreement goes generic like buttons, `IPT_PEDAL3` included.
5. Token-tolerant field parsing, shared with `mame078_ports.py`:
   extract `IPT_BUTTONk`/analog words from a combined type
   argument, resolve symbolic `PORT_PLAYER`, accept `-` and
   octal in mask expressions without `eval` (a small integer
   parser with a shift cap), cap button index at MAME's range.
6. Tag/state hygiene: non-literal `PORT_START`/`PORT_MODIFY` tag
   fails the set instead of crashing `summarise`; re-`PORT_START`
   of an existing tag and modify-before-include are failures;
   save/restore `cur`/`last` around `PORT_INCLUDE`.

## Gaps

Static review + host probes on the extract + committed-table
checks; no regeneration against the fetched mame0289 tree (absent
here, as in the merge/test reviews), so which of findings 1, 2
and the cocktail/type shapes are live in shipped sets is
unmeasured — the probes prove the reader's behaviour, not its
current hit rate. No Nano reader run. Dedupe by prior report
text.
