# Adversarial review: `nano/test/unit/NanoButtonMapArcade_test.cpp`

Queue base `373eaef6` (820 lines, 29 tests). Byte-identical at linux-next tip
`b7f38abd` and on PR #164 (`af0ddc04`), as is the subject
`nano/NanoButtonMapArcade.cpp`; all findings stand at tip and survive #164.
Review only; no fixes.

Evidence: full read of the test, subject (708 lines) and header, the three
fixtures, and the shipped tables under `mods/buttonmap-arcade/`; standalone
ASan+UBSan build against the repo gtest stand-in, **29/29 passed**; eleven
subject/header mutations, seven stayed green and both controls went red;
probe program for unpresented shapes. Deduped against the NanoButtonMap,
arcade-inputs and arcade-merge reviews (duplicate RetroPad ids shipping in
the generated table, and the Python-side shape checks, are cited there, not
re-raised).

## Verdict

A strong suite where it looks — exact per-button layout vectors for three
cores, clone/parent refusal shapes, bounded-search edges, cfg inversion
through both profile states — and it does run in CI (`check-unit` via
`tests/run.sh cxx`). The false confidence is in what the fixtures are: stale
excerpts of tables two orders of magnitude larger, with nothing pinning them
to the shipped tables, plus the usual deletable branches at the edges.

## Medium-high

### 1. The fixtures are stale excerpts, and nothing pins them to the shipped tables

The file header (`:1-4`) says the fixtures are excerpts of the tables
`tools/arcade-inputs` writes, "header and layouts unchanged". At base they
are not: fixture `mame.tsv` has 34 lines against the shipped 13,222, and its
header already disagrees with the shipped one (`#soSize 256938184` vs
`256938552`, different `#lockSha256`/`#upstream`, `#soSha256 -` vs a real
hash) — yet `HitMissAndHeader` (`:60`) asserts the stale `256938184` as
truth. Game lines drift too: shipped `1942`/`kof98`/`samsho2`/`samsho4` now
carry Thimsy names the fixture lines lack, and shipped fbneo `mk` uses
layout `p128` where the fixture's `mk` uses `p122` (in the shipped table
`p122` is a different layout, `r,-,-,-,l2,r2`). So the exact layout vectors
this suite is proudest of are verified against a table no user runs, and a
regeneration that renumbers layouts, drops a profile, or breaks a line shape
the reader refuses would stay green here. The fbneo fixture carries 20 of
the shipped 197 `#layout` lines; the search itself is only ever exercised
at scale on a synthetic uniform table (`:136`, 3,000 same-shape lines), never
on a shipped table. No test in the suite (or, per the closure list in
`tests/unit/test_nano_units.py`, anywhere in `check-unit`) opens
`mods/buttonmap-arcade/*.tsv`.

### 2. Duplicate and shadowed identity is never presented

Probe-verified against the subject, none of it pinned: two lines for the
same set are accepted and the search silently returns one of them (the
second, in the probe); a duplicate `#layout` name is last-wins; a duplicate
`#core` is last-wins, so the header's core identity — the thing
`madeForAnotherCore` and the wrapper logic key off — can be redefined by a
later line; `#soSize 12x34` parses as 12 (`strtoull` with no end check), so a
corrupt size becomes a plausible one and the "earlier version" note compares
against it. The unsorted-table test (`:127`) only presents disorder the
search path happens to cross; equal neighbours are presented, duplicate
keys are not. This is the same first/last-wins family the merge.py review
found on the writer side; the reader side is unpinned here.

### 3. Deletable branches stay green (mutation-verified)

Seven of eleven mutations stayed green: duplicate-pad first-wins in
`layoutFor` inverted to last-wins (no fixture layout repeats a pad — while
the merge review showed shipped layouts do carry duplicate RetroPad ids, so
which button wins is a real shipped behaviour); `applyMameCfg`'s
known-button guard deleted; the trackball/lightgun direction names in
`retroPadNames` deleted; `classWords("analog")` deleted (only 5 of 9 class
words are asserted, `:532`); `drawingFor`'s `buttons >= 5` boundary moved to
`>= 6` (no 5-button stick game is presented); mame2003-plus device 513
dropped from the device list (257/769/1/unknown are presented, 513 is not);
and the two size constants below. Controls (search guard 128→4, set-name
cap 64→8) went red, so the harness itself bites.

### 4. Size limits are a self-oracle

`kMaxMameCfg` (256 KiB → 16 KiB) and `kMaxWrapper` (16 MiB → 1 MiB)
mutations stay green: the cfg test builds its "just under the cap" input
from `kMaxMameCfg` itself (`:679-680`) and the wrapper test truncates to
exactly `kMaxWrapper` (`:415`), so neither literal is pinned. `kMaxLabel`
is partly pinned (32→16 went red, through the fixture labels rather than
the `kMaxLabel`-relative assertions at `:357-360`). `kMaxLine`,
`kMaxHeader` and `kMaxTable` are never approached literally: the overlong
line is 5,000 bytes against a 1,024 cap, and no header near 64 KiB or table
near 16 MiB is presented, so the header-didn't-fit and table-too-large
refusals are unexercised.

### 5. The MAME cfg parser is presented one dialect

`ParsesTheGamesButtons` (`:649`) and `MalformedAndLargeChangeNothing`
(`:668`) cover the happy shape, NONE, player-2, wrong system, truncation
and size. Probe-verified unpresented behaviour: a `<port>` inside an XML
comment is parsed as a real port (comment-only cfg yields button 1 → 6), so
a commented-out remap in a hand-edited cfg still applies; duplicate ports
for one button are last-wins; an increment `<newseq>` before the standard
one is handled (correctly) but unpinned; single-quoted attributes make the
whole cfg unreadable (returns false, silently — the caller then shows
default names); attribute order beyond `type` and extra attributes are
never varied. The folder test (`:626`) likewise presents only well-formed
inputs: no empty `defaultDir`, no rom path without a slash, no `/` save
directory, no empty library with sort-by-core.

## Medium

- **Symlink identity unpresented.** `madeForAnotherCore` and
  `installedArcadeCore` use `lstat`; probe: a symlinked core reports
  not-another-core regardless of target size, and a symlinked wrapper-name
  file is returned as the core path. Whether that is intended is undecided
  in the suite — the folder case is presented (`:390`, `:403`), the symlink
  case is not, in a tree that elsewhere treats symlink escapes as findings.
- **`arcadeKey` edges sampled.** 65-char name refused, 64-char boundary not
  presented; backslash paths and double extensions return "" (probe),
  unpinned either way.
- **Named-parent lines unpresented.** A game line naming a parent *with*
  its own class/controls (`sf2ua\tsf2\tstick…`) is accepted with
  `viaParent` false (probe); only the `=parent` clone shape and its chain
  refusal are pinned (`:91`, `:105`).
- **Helpers ignore I/O failure.** `writeTemp` (`:26`) does not check the
  stream; a failed write surfaces as a lookup result, not a harness error.
  No count floor: deleting a whole TEST keeps the suite green.
- **Existence over exactness in places.** Header assertions check
  `lockSha256` length and two layout sizes (`:67-68`, `:88`), never the
  layout id lists themselves; `retroPadNames` checks selected keys, with
  full-map equality nowhere, so an extra wrong name rides along.
- **`borrowFbneoNames`/`namesFrom` sampled once each.** Sparse fbneo
  labels (fewer than the button count), overwriting existing labels, and
  duplicate `names=` marks are unpresented.

## Checked / cleared

Exact layout vectors for sf2/kof98/samsho2/samsho4/mk2/tekken3/outrun across
profiles and fbneo device types; clone one-step rule and missing-parent
refusal; malformed-line refusals (set name, players, class, `=parent` plus
more, late header, missing line end); last-block clamping and cut last
line; label clean-up incl. UTF-8 boundary; cfg inversion through on/off
layouts, NONE, past-the-game's-buttons with count given; names provenance
(core/thimsy/fbneo) and borrow refusals (count mismatch, `~` count,
Thimsy-in-fbneo, generic). Suite runs in CI. Search-guard and set-cap
mutations go red.

## Refactors, in leverage order

1. Pin fixtures to shipped tables: regenerate excerpts in the test (or
   assert every fixture line appears verbatim in
   `mods/buttonmap-arcade/*.tsv`), and run one lookup+layout pass over each
   shipped table itself.
2. Present duplicate/shadowed identity (set, layout, `#core`, junk
   `#soSize`) and decide first-vs-last-wins explicitly.
3. Pin the size literals (`kMaxMameCfg`, `kMaxWrapper`, `kMaxLine`,
   `kMaxHeader`, `kMaxTable`) with literal boundary inputs.
4. Kill the green mutations: duplicate-pad layout, `applyMameCfg` unknown
   button, trackball/lightgun names, all nine class words, 5-button
   drawing, device 513.
5. Cfg dialect cases: commented port, duplicate port, increment-first,
   quote style; folder degenerate inputs; symlink core/wrapper.

## Gaps

No device run; subject read and probed on host only. Tip/PR #164 assessed
by diff (byte-identical). Whether the shipped-table drift in finding 1 is
already tracked by the arcade-inputs Python tests was deduped by report,
not re-run.
