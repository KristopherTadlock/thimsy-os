# Adversarial review: `tools/nano-tree/nanotree/prefs.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (972 lines). At current linux-next
`b9d9665c` and on PR #164 (`af0ddc04`) the file differs only by dropping
the `drastic_settings::*` getter/setter names, so every finding below
stands at tip and survives #164.

Deduped against the main adversarial review (property store as an
untyped seam with three registries — props.txt, prefs.json, control
keys; cited there, not re-raised) and the `test_nano_cmake.py` review.
What follows is this module's own behaviour: the scan that is supposed
to find every key, and the table check that is supposed to keep
prefs.json honest. Its only caller at base is
`tools/nano-tree/tests/test_prefs.py` (run via `tests/run.sh nano`).

Evidence: static review plus host probes importing the base module
(scan_text / scan_script / scan_linux_script / expand_runtime /
check_table / merge_rows / load_table / scan_props_file against
synthetic inputs). No full-tree scan, no device.

## Verdict

The design is unusually honest about its own limits — runtime families
must be declared, packed forms it cannot read are problems, glob
coverage is baselined in prefs-globs.txt, outside-nano keys need an
owner. The weaknesses are where that honesty stops: several key forms
are missed *silently* (no problem raised), the default-agreement check
only sees defaults passed to a hard-coded list of getter names, and
`part_of` lets a portable row skip every portable requirement.

## Medium-high

### 1. Whole-string keys only: common forms are missed with no problem raised

`scan_text` recognises a key only when the entire string literal is
the key (`is_key`, `:242-243`, applied at `:355`), a packed spec at
the start of the string, or a `setprop`/`getprop`/`settings` shell
command inside it. Probe-verified silent misses (no key, no problem):

- `"persist.gammaos.nano.x "` / `" persist.gammaos.nano.x"` —
  leading/trailing whitespace. `PACKED_OTHER` (`:136`) explicitly
  excludes whitespace after the key, so not even the "packed form"
  problem fires.
- A key embedded in a longer string: `"key persist.gammaos.nano.x on"`,
  `"(persist.gammaos.nano.x)"` (log/format strings; `PACKED_OTHER`
  is anchored at the string start).
- A key spelled with an escape, `"persist.gammaos.\x6eano.x"` —
  string text is never unescaped (`tokens`, `:173-197`), so this one
  at least raises a misleading "packs key persist.gammaos." problem.
- A key behind a macro with no quotes at the use site
  (`#define K persist.gammaos.nano.x` then `propBool(K, true)`):
  `_WORTH` (`:163`) requires a quoted namespace, so the file may not
  even be tokenised.
- `"/system/bin/setprop persist.gammaos.nano.x 1"` — `SHELL_PROP`
  (`:130`) requires start/whitespace/`;&|(` before `setprop`, not `/`.
- Nano scripts: `setprop "persist.gammaos.nano.x" 1` is missed by
  `scan_script` (`:394-405`; the Linux scanner handles quotes, this
  one does not).

The module docstring's claim is "every setting key Nano reads or
writes"; each form above is a key with no row, no glob-baseline entry
and no problem — the inventory silently shrinks, which is exactly
what the family/packed-form problems exist to prevent. The mirror
image also occurs: keys in `#if 0` blocks are counted (probe), so
dead code demands rows while live code in the forms above does not.

### 2. `part_of` skips every portable-row requirement, including self-reference and cycles

In `check_table` (`:872-893`) a row with `part_of` takes the first
branch and never reaches the portable checks (ini key, type, default,
bool encoding, glob ban). Probe-verified:

- A class-P row that is `part_of` **itself**, with no ini/type/default,
  produces zero problems (base lookup finds itself, classes match).
- A two-row `part_of` cycle likewise has no ini/type/default anywhere.
- A class-P **glob** row (`persist.gammaos.*`) with `part_of` evades
  the "portable rows must name one key" ban; it is only reported as
  covering nothing when a longer/exact row shadows it.

`part_of` is meant for keys whose ini entry is shared; nothing
requires the chain to terminate at a row that actually has one.

### 3. Default agreement only sees hard-coded getters, and conflicting defaults pass

A default is captured only when the key literal is the first argument
of a call whose name is in `GET_DEFAULT_ARG` (`:139-145`, applied
`:360-370`). Probe-verified consequences:

- `myGet("persist.gammaos.nano.x", "dflt")` — any wrapper/helper not
  in the table — captures no default, and `check_table`'s agreement
  check (`:933-938`) is guarded by `if code`, so a portable row's
  default is then checked against nothing.
- Two callers disagreeing (`propInt(k, 1)` and `propInt(k, 2)`) pass
  as long as the table picks one of them; the disagreement in code is
  never reported.
- Ops are recorded but never checked: a portable key that is only
  ever written (`property_set`, never read) passes. The get/set
  classification itself is name heuristics — `setupKey("…")` is a
  "set" and `getaway("…")` is a "get" (probe, `:363-365`), and
  `get<int>("…", 3)` is "other" with no default because the token
  before the string is `>`, not `(`.

So "portable rows whose default disagrees with the code" (the
docstring) holds only for the recognised getter spellings.

### 4. Runtime-family resolution silently skips what it cannot resolve

`expand_runtime` (`:605-707`) raises problems for an unresolved
single-identifier base, but probe-verified silent paths remain:

- A `bases_from` call whose first argument is not a single token
  (`nanoPkgListRead(kBase + suffix, …)`) is skipped with no problem
  (`:653-654`); only the "lists no keys" problem fires if *every*
  call is like that.
- The helpers' parameter names (`base`, `baseProp`) are skipped by
  name in **every** file (`:658-659`): a real caller passing a
  variable that happens to be named `base` is silently dropped.
- Named constants are scope-blind and last-wins: `ctx.consts`
  (`:344-350`) records any `name = "key"` assignment, so a second
  same-named local in the same file overwrites the first, and a
  `bases_from` call resolves to whichever assignment came last in
  the file (probe: resolves to the inner scope's key). Header
  constants are only recognised in `.h` files, not `.hpp`/`.inc`.
- Template claiming is by prefix: `"%saction%d_code"` in
  NanoMenuPS3Menu.cpp is claimed by the button-action family's
  `"%sact"` template and expanded under both gamepad prefixes
  (probe), instead of raising the undeclared-template problem.
- Array families skip rows they cannot read: designated-initialiser
  rows (`.name = "a"`) and non-string defaults (`{"b", 2}`) are
  dropped silently (`:630-638`, probe) as long as some row parses.
- A prefix family's prefix need only exist *somewhere* in nano/
  (`:624-625`), not in the family's file, unlike the templates
  arm which checks the file (`:645-649`).

### 5. Script scanners count comments and echoes, and drop malformed keys silently

Probe-verified:

- `scan_script` and `scan_linux_script` skip only full-line comments:
  `true # thimsy_persist persist.thimsy.x 1` and the nano equivalent
  register the key; `echo "thimsy_persist persist.thimsy.x 1"` in a
  Linux overlay script also registers it (regex over raw lines,
  `:447-478`). A commented-out or echoed key demands a row; deleting
  the real use while leaving the comment keeps the row "live".
- Conversely `thimsy_persist persist.thimsy.x, 1` (trailing comma in
  the word) fails `_SCRIPT_KEY_WORD` and is silently ignored
  (`:462-463`) — no key, no problem, unlike the variable-key forms
  that do raise.
- The grep/sed/awk guard false-positives on `persist.props.bak`
  (only the exact `persist.props` is exempt, `:475`) and on a grep
  mentioned in an inline comment.

## Medium

- **Table loading trusts JSON structure.** Duplicate keys in
  prefs.json or a fragment silently last-win (`json.load`, `:778-795`;
  probe: a duplicated `"rows"` key drops every row). A fragment whose
  `"rows"` is not a list crashes with `AttributeError` instead of a
  problem; a non-string `ini` crashes `check_table` with `TypeError`
  (probe). An enum whose `values` is the string `"ab"` passes with
  default `"a"` (substring membership, `:857-861`). A `"*"` glob row
  covers every key and passes (probe); only the prefs-globs baseline
  would notice, and only for persist.* keys.
- **`merge_rows` edge cases.** A fragment row without `match` replaces
  a base row without `match` (both `None`, `:763-775`) instead of
  being appended for `check_table` to report; with duplicate base
  rows only the first is replaced (the duplicate is at least
  reported). `covering_row` returns the first exact row while
  `check_table`'s `exact` dict keeps the last, so `part_of` class
  checks and coverage can consult different rows.
- **Settings rows are shape-assumed.** Only immediate `, "string"`
  fields are read (`:323-341`): a non-string default drops the
  options field too (probe). `kGlobal`/`kSecure`/`kSystem` keys are
  not validated at all (`"Not A Key!!"` becomes `global:Not A Key!!`,
  probe), while `kProp` keys must pass `is_key`. The row's default
  and options strings are then scanned as ordinary literals.
- **File selection blind spots.** `scanned_files`/`linux_files`
  (`:520-553`): extensions are case-sensitive and limited to
  `SOURCE_EXT` (no `.inl`/`.tpp`/`.cu`/`.mm`); `os.walk` does not
  descend symlinked directories; any directory named `test`/`tests`/
  `testdata` at any depth is skipped, production or not; nano init
  scripts without `.rc`/`.sh` are not scanned. On the Linux side an
  overlay file counts as a shell script if its shebang line merely
  contains `sh` anywhere (`#!/opt/shims/python`), and
  `rootfs-overlay` is a substring test (`rootfs-overlay-old` counts).
- **Key files.** Duplicate keys in a `KEY_FILES` props file collect
  both values as defaults with no problem (probe); `key = value`
  with spaces is a problem line (arguably right, but the writer's
  own grammar is not cited). A key named only by a key file is not
  `outside_only` (its file is `mods/…`, not `linux/…`), so the
  owner-row rule does not apply to it.
- **`linux_only` is vacuously true** for a `Use` with no files
  (`all()` of empty, `:736-739`; `outside_only` guards this,
  `linux_only` does not) — a manually constructed or future
  file-less use classifies as Linux-only.
- **Stale-row escape hatch is total.** `"source": "manual"` rows are
  exempt from the covers-nothing/stale checks (`:965-974`) including
  manual globs, which still cover scanned keys in `covering_row`.

## Checked / cleared

Adjacent-literal joining (`"persist.gammaos." "nano.x"` found, with
default); packed-spec key+options extraction and the packed-other
problem for `key=…`/`key,…` forms; runtime-template and key-join
problems for the declared shapes; family prefix presence for the
templates arm; glob longest-match and exact-beats-glob; glob baseline
listing excluding non-persist namespaces and settings keys; owner
rule for outside-nano keys and its converse; unclassified list
consistency both ways; ini section/class agreement (M/A/L/P) and
duplicate ini keys; bool encoding/default spelling; enum default in
values and code-offered options subset check; Linux script variable/
expansion key problems; props-file non-persist and malformed-line
problems.

## Refactors, in leverage order

1. Make silent misses problems: a string literal that contains a
   namespace key as a substring but is not a recognised form
   (whitespace-padded, embedded, escaped) should raise the same
   "teach the scan" problem as packed forms; unescape string literals
   in `tokens()`; accept quoted keys in `scan_script` and
   path-prefixed `setprop` in shell strings.
2. `part_of` must terminate: reject self-reference and cycles, require
   the terminal row to satisfy the portable checks, and apply the
   glob ban regardless of `part_of`.
3. Default agreement: capture defaults for any get-like call with a
   literal second argument (or record "default unknown" and fail the
   agreement check instead of skipping it), and report conflicting
   code defaults for one key.
4. Family resolution: problem on non-single-token `bases_from`
   arguments and on parameter-name skips outside the helper's own
   file; scope-aware (or ambiguity-rejecting) constants; exact
   template claiming instead of prefix; problem on unreadable array
   rows; prefix presence checked in the family file.
5. Script scanners: strip inline comments and quoted echo text (or
   tokenise shell words), and make a malformed key word a problem
   rather than a silent skip.
6. Validate table structure on load (duplicate JSON keys rejected,
   rows/values/ini types checked) with problems instead of crashes.

## Gaps

Static review plus synthetic-input probes at base; the full-tree scan
and test_prefs.py were not run here (the scan needs the whole nano/
+ linux/ tree), so whether any live key currently sits in a
silently-missed form was not checked. CI wiring traced via
`tests/run.sh`, not a live run. Dedupe by prior report text.
