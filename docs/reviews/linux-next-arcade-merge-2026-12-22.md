# Adversarial review: `tools/arcade-inputs/merge.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,013 lines). The file is
byte-identical at current linux-next `b9d9665c` and untouched by
PR #164 (`af0ddc04`), so every finding stands at tip and survives #164.

Deduped against the `test_arcade_inputs.py` review (regeneration
skipping CI, `parse_table` weaker than Nano's reader, provenance
wording/multiset checks, pins counted not verified, excerpt-shaped
coverage of this file) — cited, not re-raised. What follows is what
the generator itself does with inputs its readers hand it.

Evidence: static review of the file plus its callers/readers'
contracts, and a host probe importing the base extract (render,
`safe_text`, `layout_names`, `fbneo_row`, `read_dump`, `read_pins`,
`lock_sha`, `apply_thimsy`, `fbneo_mark`, `read_table`,
`crosscheck`, `apply_portnames`) — every "probe" claim below was
executed. Committed tables checked for which gaps are already live.

## Verdict

The discipline where it matters most is real: fbneo names are only
marked after a per-bit order proof, Thimsy's names only after a
proven numbering (clone-by-parent only on identical reads), CANON
groups only whole, clone compaction only one step, output sorted by
bytes with reader caps on line/layout length. The weakness is that
`render` — the one writer whose output ships — validates almost
nothing about the rows it is handed, and the input parsers in this
file (`read_dump`, `read_table`, `read_pins`, `lock_sha`) accept or
crash on shapes the format forbids, silently. A reader regression
upstream becomes a malformed or wrong shipped table, not a failed
generation.

## Medium-high

### 1. `render` does not validate the rows it ships (probe-verified)

`render` (`:747-776`) checks set names, header tab/newline, layout
entry count/name length, and full-line length. It does not check
any field's content. Probe: all of these render without error —

- a tab in `class` (shifts every later column; Nano reads a
  different game), a newline in `extras` (injects a whole extra
  game line into the sorted table, breaking binary search for
  everything after it);
- `labels` count ≠ `buttons` (1 label, 2 buttons), `buttons=999`
  (reader refuses > 255, so the whole table is `kBadTable` where
  the search lands);
- a layout reference with no `#layout` header, duplicate `#layout`
  names with different entries (reader keeps the last; the first
  layout's games silently get the second's mapping), a tab inside
  layout ids (header line gains a field, reader rejects the table);
- dangling parent (`parent=ghost`, no such row) and self-parent;
- `\r` in a header value (only `\t`/`\n` are refused).

Today the three row builders happen to produce clean fields, and
the committed tables are clean (checked: max buttons 105, no
duplicate layout names). But nothing in the writer enforces the
format its docstring promises, so the first reader change that
lets a separator or an out-of-range count through ships it.
`apply_portnames` (`:486-502`) already shows the shape: it sets
`labels` from `pn["labels"]` without checking its length against
the button count it just matched (probe: 1 label installed on a
2-button row), and it overwrites any existing `extras` with the
pedals instead of merging (probe: a pre-existing extra is lost).

### 2. Duplicate RetroPad ids in a layout are emitted, and already ship

`fbneo_row` (`:635-660`) records `ids[k-1] = pad` per button with
no check that another button already took that pad, and macros
`setdefault` per pad. Probe: two buttons described on pad `b`
render layout `b,b,...`. This is live: 5 of the 197 layouts in the
committed `fbneo.tsv` repeat a pad (`p113`: `b,a,x,a,...` used by
irrmaze's Modern layout; `p165`, `p179`, two more). Nano's
`layoutFor` builds a pad→button map, so one of the two buttons is
unreachable on the panel and the other is shown for that pad —
with no warning at generation time that FinalBurn Neo's device
description (or the fire-numbering) put two buttons on one pad.
Whether the core really maps both there is exactly what a
generation-time report should surface; instead the table records
an impossible layout as fact.

### 3. `read_dump` accepts a corrupted dump silently, crashes on the rest

`read_dump` (`:558-582`) is the fbneo table's only input check.
Probe-verified: unknown record kinds are ignored; a duplicate `I`
record for the same index silently overwrites the first (a
truncated/concatenated dump renames buttons with no error);
duplicate `V` records last-win. Short or non-numeric records raise
bare `IndexError`/`ValueError`, not `MergeError` with the line —
so a harness format change fails as a traceback pointing at
merge.py, not at the dump. `fbneo_row` continues the pattern: a
`p1 fire 0` input is accepted and then dropped from labels/layouts
(button 0 exists in `by_idx` but no range includes it); a
description ref like `Ixyz` crashes on `int()` (`:647`); fire
numbers are unbounded, so `p1 fire 999999999` would try to build a
billion-entry label list (`:630-632`) — the dump is local and
pinned, but a harness bug becomes an OOM instead of a refusal.
`fbneo_rows` (`:697-712`) likewise silently skips drivers whose set
name fails the regex and silently clears parents not in the table:
a renamed upstream set vanishes from the shipped table with no
count anywhere in the report.

### 4. Identity checks that can pass on nothing

- fbneo dump version (`:1001-1002`): `pins["commit"].startswith(git[3:])`
  — a dump whose version record is exactly `GIT` (truncated
  harness output) makes `git[3:]` empty, and every string starts
  with `""`, so any pin passes. A short prefix also passes on a
  few hex chars. The one check tying the dump to the pinned
  FinalBurn Neo commit can be vacuous.
- `lock_sha` (`:394-401`) returns the first matching line's second
  token unchecked (probe: `nothex` accepted, a later correct line
  ignored) — that value goes into the shipped header as
  `#lockSha256`, the provenance Nano/installer key off.
- `read_pins` (`:384-391`) unpacks exactly 4 tokens per line
  (probe: a 5-token line is a bare `ValueError`), duplicate cores
  silently overwrite, `soSize` is never checked numeric — and when
  `--cores` is given, `so_from_zip`'s actual size is never compared
  with `pins.txt`'s, so the header can disagree with the pin the
  test suite checks it against. `so_from_zip` also reads the whole
  zip and the whole `.so` into memory (mame's is ~257 MB) to hash
  them.
- `fbneo_mark` (`:341-381`) trusts the holder: probe, a raw
  `=ghost` alias in fbneo.tsv produces `names=fbneo:ghost` — a mark
  pointing at a set that does not exist, which Nano then cannot
  resolve. The holder is never checked to exist, to be a full row,
  or to carry the labels that were just verified on the resolved
  row.

## Medium

- **`apply_thimsy` trusts `order_of` completely** (`:283-312`):
  probe, a partial order raises bare `KeyError`; a duplicate order
  (`{1:1, 2:1}`) applies Thimsy's first name to both buttons and
  reports "renumbered/applied" as success. `thimsy_order`'s own
  proofs are sound, but the consumer never checks the map is a
  permutation of 1..n. Sets in `thimsy_names.tsv` that match no row
  in a core are also silent — no report line — so a renamed set
  loses its names invisibly (the report counts only rows that
  matched and were refused).
- **MAME 2003-Plus reviewed units apply to clones unchecked**
  (`:528-532`): `M2003_REVIEWED_UNITS` is taken from the parent
  for any clone, with no check that the clone's own ports read like
  the parent's — the exact equality `thimsy_order` demands before
  a clone may borrow a proof. A clone with different wiring gets
  mk2/mk3's port tying by inheritance.
- **`read_table` is lossy in the same ways the test review found
  in `parse_table`, but this one feeds `crosscheck`/`terms`/
  `fb_table_rows`** (`:781-792`): probe, duplicate layout and game
  lines last-win silently, a blank line becomes a row named `""`,
  an alias to a missing parent resolves to a one-field row
  (`['ghost']`) that downstream code reads as parent-only. CRLF
  input leaves `\r` on the last field of every row.
- **`crosscheck` can compare FinalBurn Neo with itself**
  (`:806-840`): it excludes `names=thimsy` rows but not
  `names=fbneo:` rows; probe, a mame row carrying both labels and
  an fbneo mark counts 2/2 agreement against fbneo.tsv. Rendered
  marked rows have empty labels today, so this needs a stale or
  hand-edited table — but crosscheck is the tool meant to catch
  exactly those, and its agreement figure is quoted as parser
  evidence.
- **`safe_text` is not the sanitiser its name claims**
  (`:426-429`): probe, NUL/ESC/DEL pass through into labels
  (terminal escapes in a shipped table, shown on the panel), and
  the 40-char cap truncates silently — two distinct long names
  differing after char 40 become the same label, and a truncated
  name can collide with a real one. Nano caps display at 32 bytes
  anyway; the table cap neither matches it nor reports hits.
- **`layout_names` names by first six entries** (`:414-423`):
  probe, a 7-entry layout `y,x,b,a,l,r,r2` takes the name `fourb`
  and the exact 6-entry fourb becomes `p1` — live in the committed
  mame2003/fbneo tables (`#layout fourb` has 7 entries). The known
  names therefore don't mean the known layout, and which layout
  gets the name depends on first-seen order. Determinism of `pN`
  numbering generally rests on reader iteration order
  (`mame_rows` profile-branch order, `fbneo_rows` sorted drivers
  but description order within), so a reader refactor renumbers
  every layout in the diff.
- **CLI edges** (`:941-1013`): `crosscheck`/`terms` with missing
  arguments raise `IndexError`; extra crosscheck arguments are
  ignored; `terms` with no tables silently writes vocabulary-only.
  Output is written non-atomically over the destination
  (`:1007-1008`, same in `write_terms`): a crash mid-write leaves
  a truncated shipped table, and pointing `out` at the fbneo table
  a mame run just read replaces the input after the fact with no
  guard. The fbneo path hardcodes `#mame 0.289` (`:1002`) whatever
  `mame_games_for_classes` actually scanned.
- **Architecture:** one 1,013-line module is reader
  (`read_dump`/`read_table`), three core row builders with their
  heuristics, CANON vocabulary policy, reviewed hardware tables,
  writer, and two analysis tools. The readers beside it are
  separate modules; merge.py is where every core's exceptions
  accumulate (Neo Geo PCB, SNK, console prefixes, mk2/mk3 units),
  each as inline constants with prose provenance. It works, but
  the format contract (what a valid row/layout/header is) exists
  only in the docstring and in Nano's reader — which is finding 1.

## Checked / cleared

- fbneo-name marking proof chain (reviewed source file, own names,
  same count, per-bit same order, Capcom-group refusal for
  mame2003) and Thimsy-name application gates (unnamed only, same
  known count, Neo Geo class check, clone proof only on identical
  reads) — no bypass found in the gates themselves.
- CANON: whole-label only, groups only when each name present
  exactly once, mame2003 Capcom exception, extras canonicalised
  without touching `names=` marks.
- Clone compaction one step only, alias target must be a full row;
  byte-sorted output; header/layout/game line-length caps present
  (if incomplete, finding 1); `read_thimsy_names` validation is
  thorough (duplicates, counts, CANON form, safe text).
- `fb_is_console`/BIOS exclusion and first-driver-wins match their
  comments; term counting (per-line set, skip classes, layout macro
  weighting) matches its docstring.

## Refactors, in leverage order

1. Make `render` enforce the format: field charset (no
   tab/newline/CR/control in any field), buttons 0–255 (or `~N`),
   labels count = buttons when known, layout references resolve,
   layout names unique, parent exists and is not self, header
   values CR-free. One validation pass in the writer closes
   finding 1 for every present and future reader.
2. Report, don't record, impossible fbneo layouts: duplicate pad
   in a layout (and duplicate fire number / fire 0) counted in the
   generation report, so the 5 shipped cases get looked at.
3. `read_dump`/`read_table`/`read_pins`/`lock_sha`: refuse with
   `MergeError` naming file and line — unknown/duplicate records,
   duplicate rows/layouts/cores, non-hex lock hash, blank lines;
   bound fire numbers and players.
4. Identity checks with floors: dump version must be `GIT` plus
   at least, say, 7 hex chars matching the pin; `--cores` size
   checked against `pins.txt`; fbneo mark holder must exist as a
   full labelled row.
5. `apply_thimsy` validates the order is a permutation of 1..n and
   reports thimsy-names entries that matched no row; reviewed
   units for a clone only when its reads equal the parent's.
6. Atomic output (write temp + rename), refuse `out` equal to an
   input table; `crosscheck` excludes `names=fbneo:` rows like
   thimsy rows.

## Gaps

Static review + host probes on the base extract + committed-table
checks; no regeneration from fetched upstream sources (absent
here, as in the test review), no Nano reader run — reader caps and
`layoutFor` map behaviour read from source. Dedupe by prior report
text.
