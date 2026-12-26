# Adversarial review: `tools/nano-tree/tests/test_prefs.py`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (630 lines, 29 tests). At current
linux-next tip `14b93135` the file is +18 lines (a search-engines
one-list test) and `nanotree/prefs.py` only drops the
`drastic_settings::*` getter/setter names, so every finding below
stands at tip.

Deduped against the `nanotree/prefs.py` review (silent scan misses,
`part_of` self-reference/cycles, default agreement only for
hard-coded getters, runtime-family silent skips, script-scanner
comment/echo counting, table-loading trust) — not re-raised here
except where this suite is the thing that should have caught it and
does not present the shape. This review is the test file itself:
what it pins, what it presents once, and what can be deleted under
it.

Evidence: suite run from a base extract of `tools/nano-tree`
(16 `Unit` tests pass; the 13 `Prefs` tests skip there because the
extract has no `nano/` — see finding 1). 18 mutation probes against
`prefs.py` in the extract, restored after each. CI wiring traced:
`tests/run.sh nano` (unittest discover over `tools/nano-tree/tests`)
is run by `.github/workflows/host-tests.yml`, with the full tree
present, so `Prefs` does run in CI. No full-tree scan run here.

## Verdict

The right ratchet, and much of it exact: the whole-tree inventory
(every scanned key has a row, glob coverage baselined in
`prefs-globs.txt`, unclassified budget at 0), known-shape spot
checks with real defaults/ops/files, runtime-family built keys
named individually, and unit fixtures that assert exact problem
counts, not just substrings. The weakness is the usual one for an
inventory suite: the real tree is clean, so any `check_table` arm
the unit fixture does not present can be deleted and everything —
unit and CI alike — stays green; and several policy checks are
hand-copied lists or last-component regexes whose coverage ends
exactly where the list ends.

## Medium-high

### 1. The inventory half can skip wholesale, and nothing counts tests

`Prefs` is `@unittest.skipUnless(os.path.isdir(NANO) and
os.path.isfile(TABLE))` (`:52`): in a partial checkout, a renamed
`nano/`, or a moved `prefs.json`, all 13 inventory tests skip and
the run is green — demonstrated by the extract run above (29 ran,
13 skipped, OK). CI has the full tree today, but nothing in the
suite or `tests/run.sh nano` asserts that `Prefs` ran, and there is
no test-count floor anywhere: deleting tests, or a discover pattern
change that stops matching this file, is equally green. The
`>900` key floor in `test_scan_finds_the_known_shapes` guards scan
shrinkage only once the class runs at all.

### 2. Sixteen `check_table` arms are deletable green

The unit fixture (`test_check_table`, `test_part_of`, `test_owner`)
presents one row per arm it covers, and the arms it does not
present are pinned by nothing: the real table is clean, so deleting
the check changes no CI result either. Probe-verified green with
the arm removed (unit run; each also green against the clean real
table by construction):

- duplicate row (`two rows for …`), bad class, no note/label, bad
  type;
- portable row with no `ini`, no `type`, or no `default`;
- ini-key format, class-A section, class-P section, duplicate ini
  key;
- ES-DE mirror on a non-portable class;
- glob row covers nothing;
- unclassified converse (classified row still listed) and
  unclassified-with-no-row.

That is most of `check_table`'s row-shape validation. The arms the
fixture does present (enum default/values, bool encoding, M
section, card file/ini, default disagreement, stale row, no row)
are pinned well — the gap is purely that the fixture stopped at
14 rows.

### 3. `linux_only` is never unit-presented, and its test is vacuous under mutation

`test_linux_only_keys_are_not_android_section` iterates found keys
and asserts class ≠ A for those `linux_only` claims. Mutating
`linux_only` to always return `False` leaves the suite green
(probe): the loop body simply never fires. There is no unit test
of `linux_only` itself (fork-only file, outside-nano file, mixed,
empty `files` — the last being the subject review's vacuous-true
finding, still unpresented), and no assertion that any key was
actually classified Linux-only, although
`test_scan_finds_the_known_shapes` already names one
(`persist.thimsy.wifi.enabled`) that could anchor it. The same
shape recurs in `test_linux_components_outside_nano`:
`all(x.startswith(where) for x in f[key].files)` is vacuously true
for a key with no files, and owner checks are substring
(`"D50ssh" in owner`, `"thimsy-session" in owner`), so an owner
string that merely contains the name passes.

## Medium

- **The credential sweep matches only the last component.**
  `test_no_secret_key_is_portable` splits on `[._:]` and anchors
  `(pass|password|pw|user|token|key|devid)\Z` to the final piece,
  `persist.*` only. Probe: `persist.x.passphrase`,
  `persist.x.password_hash`, `persist.x.api_token_value`,
  `persist.x.secret`, `persist.x.credential`,
  `persist.x.session`, `persist.x.user_name` and any
  `secure:`/`global:` credential all pass unexamined, while
  `sspass`/`apikey` are caught. It also only sees keys the scan
  found (subject review's silent misses are invisible here too),
  and class R is allowed alongside S/D with no per-key reason
  recorded in the test.
- **Policy lists are hand-copied and end where the list ends.**
  `test_device_only_rules` names 7 hotkeys, 7 RGB/rotate keys, 3
  scraper secrets, 4 locale/time keys, kiosk and system name;
  `test_oa41_rules` hand-lists the gamepad fields. A new hotkey,
  RGB, rotate or scraper key classified P/M/A passes unless someone
  remembers to extend the list — `check_table` has no
  namespace-to-class rule to catch it, and the glob baseline only
  notices keys under existing glob rows. The M-row check
  (`ini.startswith("device.*.")`) likewise accepts
  `device.*.` with nothing after it, and the ES-DE check accepts
  any truthy `es_de` string.
- **Fragment merging is untested at unit level.** `load_table`
  merges `prefs.d/*.json` fragments over `prefs.json` (a fragment
  row replaces the same-`match` row); neither `load_table` nor
  `merge_rows` has a unit test (grep: zero mentions), so replace-
  vs-append, fragment order, and a fragment row with no `match`
  (subject review) are exercised only by whatever fragments happen
  to be in the tree. `row()` in the suite returns the first exact
  match, so a duplicated row in the merged table is also invisible
  to the policy tests that use it.
- **The glob baseline compares sets and is blessed by a flag.**
  `test_glob_keys_match_baseline` compares `set(have)` to
  `set(want)`: duplicate or reordered lines in `prefs-globs.txt`
  are invisible, and `--update-globs` rewrites the baseline with
  no diff, confirmation, or class check — the human check the
  header asks for is the only gate, and the flag's whole purpose
  is to make the failure go away. Neither `--list` nor
  `--update-globs` is tested; any other argument falls through to
  `unittest.main()`.
- **The theme-key doc check is conditional and set-based.**
  `test_theme_keys_are_the_only_card_keys` pins 31 card keys
  exactly (good), but the LIBRARY-FORMAT.md cross-check runs only
  `if os.path.isfile(...)` — renaming or moving the doc silently
  drops it — and compares sorted sets of regex-extracted tokens,
  so a duplicated or reordered doc entry passes. The regex also
  cannot see a theme ini key containing characters outside
  `[a-z0-9_.]`.
- **`covering_row` boundary shapes unpresented.** The unit test
  pins exact-beats-glob, longest-glob and no-match. Duplicate
  exact rows (first wins here, last wins in `check_table`'s
  `exact` dict — subject review) and glob-prefix boundaries
  (`a.*` covering `a.` itself; a glob whose prefix is not
  dot-terminated) are not presented.
- **Known-shape assertions are subset-only.** Built runtime keys
  are asserted by membership, not as an exact set, so a family
  that starts emitting spurious keys is green; defaults are pinned
  exactly for one built key (`hotkeys.save`) and by membership
  elsewhere. `test_every_key_has_a_row` truncates the problem list
  to 60 in the failure message, hiding the total count when the
  inventory breaks badly. `test_image_defaults` asserts the S01props
  line by substring; an additional `--defaults` file named later
  in the script would not be noticed.

## Checked / cleared

Exact problem counts in the script/props/runtime unit fixtures
(6, 3, 4, 1 — not substring-only); packed-spec options and the
enum-values ratchet both directions; template-in-a-file-with-no-key
in three spellings (plain, joined, raw string) plus the
log-line false-positive guard; Linux tree file selection including
tests exclusion and post-build exclusion; owner rule both
directions at unit level; unclassified list consistency and the
zero budget; OA-41 note presence per key; theme card count and
class; scan known shapes across kSystem/kProp/kGlobal rows, init
scripts, shell scripts, printf templates and key prefixes.

## Refactors, in leverage order

1. Fail, don't skip, when `nano/` or `prefs.json` is missing in a
   tree that has `tools/nano-tree` (or assert in `tests/run.sh
   nano` that `Prefs` ran), and add a test-count floor for the
   file.
2. Extend the `test_check_table` fixture to one row per arm —
   the sixteen deletable arms above are each a row or two.
3. Unit-test `linux_only` directly and assert the Linux-only set
   is non-empty (anchor on `persist.thimsy.wifi.enabled`); make
   owner assertions exact and file sets non-empty.
4. Widen the credential sweep to any component (and
   `secure:`/`global:` keys), with an explicit allowlist for
   false positives instead of last-component anchoring.
5. Replace hand-copied policy lists with namespace rules where
   the plan states one (hotkeys/RGB/rotate/scraper namespaces are
   device/secret by construction), keeping the named keys as
   spot checks.
6. Unit-test `load_table`/`merge_rows` fragment semantics;
   compare the glob baseline as an ordered list; make the
   LIBRARY-FORMAT check unconditional.

## Gaps

`Prefs` (whole-tree scan) not run here — extract only, as stated;
its behaviour in CI inferred from `host-tests.yml` + `run.sh`, not
a live CI run. Mutation probes covered the unit-presented arms and
`linux_only`; arms whose deletion only the real tree could catch
(e.g. `glob_lines` namespace filtering, caught by the baseline
comparison) were not claimed. Dedupe by prior report text. No
device run; prefs.json content correctness (classes as the plan
intends) is the plan's, not re-audited here.
