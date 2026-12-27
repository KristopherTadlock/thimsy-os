# Adversarial review: `nano/test/unit/NanoBiosCatalog_test.cpp` (712 lines)

Reviewed at queue base `373eaef6` (29 cases). Current `linux-next` tip
`b7f38abd` differs only by the landed DraStic removal: the test loses
its `SLOT_DRASTIC` layout-name line, the catalogue loses the DraStic
slots/rows text and the `SLOT_YABA2` `slotWhere` string changes. Every
finding below stands at tip. Review only, no fixes.

Dedupe: the `NanoBiosCatalog.cpp` review already filed the subject's
defects (EOCD handling, weak PS2/Vita recognition, `zipMatchSet`
duplicate/`sp-*` trust, load-bearing catalogue strings, incomplete
`slotLayoutName`) and named this suite's self-oracle and consistency
gaps in one bullet. This report does not re-raise those; it measures
the suite itself — what it would actually catch — with mutations.

Evidence: full read of the test, `NanoBiosCatalog.h`, the matcher half
of `NanoBiosCatalog.cpp`, `nano_test_zip.h`/`nano_test_fs.h`, the
harness in `tests/unit/test_nano_units.py`, and the prior catalogue
report. Built standalone at base with ASan/UBSan: **29/29 pass**.
24 subject mutations compiled and run: **18 stayed green, 6 went
red**. Catalogue probed directly: 66 rows (11 listed), 198 files,
41 zip sets, 57 groups / 197 grouped files.

Verdict: a genuinely good matcher suite wrapped around a catalogue
check that mostly proves the tables are well-formed, not that they
are right. The hash/zip/IPL/dashboard cases use real files, real
CRCs and known vectors, and several mutations die immediately. But
there is no count floor anywhere, the per-kind/per-region/per-locale
tables are sampled at a few points, `allGroups()` is checked for
row count and sort order only, and the one end-to-end recognition
path (`zipMatchSet` on a real set) is replaced by a re-implementation
of its need-group logic in the test. Deleting most of the catalogue,
or most of the strings users read, keeps it green.

## Medium-high

1. **No count floor: the catalogue can shrink almost arbitrarily.**
   Nothing asserts `rows().size()`, `files().size()` or
   `zipSets().size()` (66/198/41 at base), and the harness
   (`test_nano_units.py`, `build_and_run_sources`) accepts any
   `\d+ tests, 0 failed`. The consistency loops iterate whatever
   exists, so deleting a row together with its files, a zip set
   together with its `MATCH_ZIPSET` file, or whole test cases is
   invisible unless a pinned system (Xbox, Saturn, 64DD, GameCube,
   MAME4droid's 37 named zips) is touched. `AllGroupsCoverEveryRowSorted`
   compares groups against `rows()` — the same table — so it cannot
   notice a missing row either. This is the recurring queue theme,
   but here the tables *are* the product: BIOS.md and the installer
   are generated from them.

2. **`EachZipSetRecognisesItsOwnZip` is a self-oracle, and a
   divergent one.** It re-implements need-group evaluation in the
   test instead of building each set's zip and calling
   `zipMatchSet`. The copy already disagrees with production: for
   `*` prefix groups it searches the *candidate* set's members
   (`:102`), while `zipMatchSet` searches the zip's directory
   entries; and it matches members by name+size+CRC from the table,
   never inflating or hashing content. Mutation-verified:
   deleting the need-group usability check from `zipMatchSet`
   entirely (`if (!usable) continue;`) stays **green** — the only
   real `zipMatchSet` case is one fake member of `qsound.zip`
   plus a missing file. First-match ordering between parent/clone
   sets, the behaviour the comment says the test exists for, is
   therefore asserted against the test's own logic, not the
   installer's.

3. **The string tables users and BIOS.md read are sampled, not
   pinned.** `SlotKindsHaveNames` requires only non-null
   package/app-name/moved strings and a non-empty `slotWhere`, for
   every kind — empty package (the old `SLOT_DRASTIC_NANO`), empty
   app name, and any moved-text all pass. Mutation-verified green:
   `slotWhereMoved(SLOT_RA)` → `"unchanged"` (the card-move path
   for RetroArch silently wrong in BIOS.md), and corrupting
   `slotWhere(SLOT_ARMSX2)`. Only five kinds have any string pinned
   (MAME4droid, hakuX-C, YabaSanshiro 2, Joey64, and the seven
   layout names); the other thirteen kinds' package ids — the
   values install/report logic keys on — can be typo'd freely.
   `LayoutNamesAreTheDefinitionsSlots` likewise pins seven names
   and never compares against the schema enum (already filed
   against the subject; the test enshrines it).

4. **`allGroups()` content is unasserted.** The one case checks
   adjacent sort order, total row count, and that two intro strings
   are non-empty. Mutation-verified green: removing the
   folder-set de-duplication (blueMSX's two folders listed twice,
   198 grouped files instead of 197) and removing emulator
   de-duplication (a system's emulator list repeats names). The
   per-file `check`/`how` text — including the PUP and companion
   instructions that tell users where files must go — the group
   emulator strings, file order within a group, and the
   `MATCH_PS2ROMDIR` renaming are all unchecked; swapping any
   `how` text between match kinds stays green.

## Medium

- **Consistency checks stop at well-formedness.** `FilesAreConsistent`
  never checks: duplicate SHA-1/MD5 across files (none at base —
  verified by probe, unguarded), `rec` bit validity (values
  0,1,2,3,4,5,7 present), non-empty `slots` (none empty at base),
  slot-flag validity/combinations, duplicate slot kind+path within
  a file, `match` enum range, match-specific field discipline
  (a `MATCH_NAME` file carrying a hash, a `MATCH_ZIPSET` file with
  a size, `sizeMax` on a hashed file), `desc`/`name` non-null, or
  that every row has files. `RowsAreUniqueAndComplete` never
  asserts `listed` (11 of 66) against section, so a required row
  silently leaving the dialog — or an unlisted MAME4droid row
  appearing in it — is green. `ZipSetsAreConsistent` allows
  duplicate member names, zero CRC/size, empty `need`, and a
  `need` group that is empty (which would make a set unusable);
  only MAME4droid members must carry SHA-1s.
- **Locale/region tables are sampled at ~13 points.** Deleting
  `MX` from `kAmericas` or `NZ` from `kPal` is mutation-verified
  green; most of the 23+47 region codes and 34 European languages
  could be dropped or moved between tables unnoticed. The
  recommended-region choice decides which BIOS variant is
  pre-selected, so a table edit is a behaviour change with no
  tripwire beyond the sampled codes.
- **Matcher boundaries presented are one shape each.**
  `nameMatches`: the exact lower size bound is never presented
  (mutation `size > f.size` green), nor `sizeMax < size`, nor an
  empty name. `sizeText`: the `MATCH_FOLDERSET`/`MATCH_PUP`/
  `MATCH_COMPANION` branches are deletable green (only name/zipset
  shapes asserted). `ps2RomverLabel`: China and unknown-zone
  labels unpinned (`"China"` → `"PRC"` green), region output on
  the short-string path unasserted. `isVitaPup`: a 4-byte magic
  check is green; `fwVersion` untouched-on-failure unasserted.
  `findZipSet` case-insensitivity mutation is green (production
  is exact-match; nothing pins that a differently-cased zip name
  must *not* resolve).
- **GameCube font check is half-presented.** `makeIpl(fonts=false)`
  zeroes *both* font areas, so checking only the Shift-JIS area
  is mutation-verified green, and an all-`0xFF` font area (the
  padded-dump shape the subject explicitly rejects) is never
  presented — removing the `0xFF` arm is green. One-font-blank
  and `0xFF` fixtures are the two cases the production comment
  describes.
- **`zipDirectory` failure leaves partial output, unpinned.**
  Probe-verified: a directory claiming 3 entries but holding 2
  returns false with `dir` still holding the 2 parsed entries.
  The truncation sweep (`cut += 7`) reuses one `dir` vector and
  asserts only the return value, so neither the partial-output
  contract nor most truncation points are pinned; a caller that
  ignored the bool would consume a partial directory. Caps are
  likewise unpresented: removing the 4096-entry cap or the
  1 MiB central-directory cap is green (no fixture near either).
- **`zipDashboard` competing folders are never presented.**
  Probe-verified: a shallow `xboxdash.xbe` with no data folder
  beside a deeper complete dashboard returns false/`xbeOnly`,
  even though a usable dashboard is in the zip — the shallowest
  wins and then fails. Whether that is intended is a product
  question (the header says "shallowest"), but no case pins it,
  and the case-insensitive prefix match (`C/` xbe, `c/` data
  folder accepted) is also unpinned: making the prefix compare
  case-sensitive is green.
- **Fixture dialect is one zip writer.** `nano_test_zip.h` emits
  only stored/raw-deflate members, no extra fields, data
  descriptors, comments on entries, prepended stubs, or
  local/central disagreement — so the parser is only ever fed
  the shape its sibling writer produces (the EOCD-comment case
  is hand-patched, to its credit). `put16`/`put32` index without
  bounds checks, so a wrong offset in a future case is UB in the
  test rather than a failure.
- **Harness naming hides the suite.** It runs only as part of
  `test_bios_installer`, which pins 9 of its 29 case names in
  stdout; deleting any of the other 20 cases (including all of
  `ZipDirectory`, `ZipSetsAreConsistent`, `RegionForLocale`)
  keeps CI green, since the harness regex accepts any count.
  It does run in CI: `host-tests.yml` installs `libssl-dev`/
  `zlib1g-dev`, so the OpenSSL/zlib skip in
  `build_and_run_multi` does not trigger there — but on a
  developer machine without those headers the whole BIOS
  installer group skips as one.

## Low

- `hashFile` big-file case uses `sha1Hex` as its oracle (shared
  `hex()`), though the `abc`/empty known vectors bound the
  damage; MD5-only (`sha1 == nullptr`) and output-untouched-on-
  failure are unpresented. `openRegular`'s `O_CLOEXEC` is
  deletable green; errno values are never asserted.
- `zipSlashes` and `regionBit` have no direct case (the former is
  exercised only through `zipDashboard`); `setCatalogForTest`
  is never used by this suite, so `files()`' override path —
  the one worker e2e tests depend on — is untested here.
- `Mame4droidSets` collects zip names into a set, so a duplicated
  file entry across rows is hidden; extra unlisted `m4d_` rows
  beyond the 37 pinned zips can come and go freely.
- `XboxBiosIsRecognisedByItsUsualNames`'s `target()` returns on
  the first name match in table order, so it pins first-match
  behaviour implicitly without saying so; a second matching entry
  later in the table would be invisible.

## Checked / cleared

29/29 pass under ASan/UBSan standalone at base. Mutations that die
immediately (the suite's real strength): removing `zipMemberRead`'s
CRC check, removing `zipMatchSet`'s SHA-1 check, removing
`ps2Romver`'s digit check, first-xbe-wins in `zipDashboard`,
dropping MD5 updates in `hashFile`, and removing `allGroups()`'s
sort. Known-answer hash vectors, the FIFO/`O_NONBLOCK` case,
symlink refusal in `zipDirectory`/`gcIplCheck`/`hashFile(noFollow)`,
the deflate size-lie cases, and the MPAL/PAL word-boundary cases
are all real and well-aimed. No duplicate hashes, empty slot
lists, or invalid `rec` values exist in the tables at base —
the gaps above are missing tripwires, not present corruption.

## Refactors, leverage order

1. Count floors: rows/files/zip-sets and per-suite case count in
   the harness (pin all 29 names, not 9), so deletions are
   deliberate diffs.
2. Replace the `EachZipSetRecognisesItsOwnZip` oracle with real
   constructed zips through `zipMatchSet` (contents hashed), plus
   a parent/clone ordering case and a need-group-unsatisfied
   case with a hash-valid member present.
3. Pin the string tables: exact package/app-name/where/moved for
   every slot kind (a table in the test, or generate BIOS.md in
   CI and diff), and `allGroups()` file count, emulator strings
   and one `check`/`how` per match kind.
4. Consistency completion: duplicate hashes, `rec`/flag validity,
   non-empty slots, match-field discipline, `listed` vs section,
   zip-set member/need sanity.
5. Boundary fixtures: one-font-blank and `0xFF` IPL fonts,
   competing dashboards, `zipDirectory` partial-output contract
   and cap fixtures, exact size bounds in `nameMatches`.

## Gaps

Static review plus standalone sanitized build, 24 mutations and
direct probes at base on this VM; no device run, no real BIOS/ROM
contents, CI presence read from the workflow file rather than a
CI run, dedupe by prior report text.
