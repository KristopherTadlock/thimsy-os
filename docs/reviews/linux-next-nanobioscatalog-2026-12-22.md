# Adversarial review: `nano/NanoBiosCatalog.cpp` (1,268 lines)

Reviewed at queue base `373eaef6`. Current linux-next `975da983` changes
only the `SLOT_YABA2` `slotWhere` string (`:927`); PR #164
(`remove/drastic-runner`, `af0ddc04`) deletes only the three
`SLOT_DRASTIC_NANO` switch cases. Every finding below stands at tip.
Review only, no fixes.

Dedupe: the NanoBiosWorker review (install completeness, manifest trust,
settings/force-stop phase), the NanoBiosUi review (dialog state), and the
NanoM64Library review (zip-entry validation in its own scanner) are cited
where they overlap, not re-raised.

## Architecture verdict

Right shape in principle — one host-testable catalogue TU (66 rows, 198
files, 41 zip sets, `:43-710`) plus platform-free matchers (`:711-1268`),
shared by firmware and Linux, with a dedicated unit suite and a libFuzzer
target. The weaknesses are in what the shape hides: catalogue strings are
secretly load-bearing API for the worker, layout/slot naming is encoded
three times and has already diverged, and the header-recognition matchers
(PS2/Vita) validate far less than the GameCube one in the same file. The
tables themselves are internally consistent (verified: no duplicate
SHA-1/MD5 among files, every row has files, every `MATCH_ZIPSET`
file ↔ zip-set pairing exact, BIOS.md in sync with all 197 names and 102
SHA-1s at base).

## Medium-high

1. **`zipDirectory` EOCD handling accepts a directory that isn't the
   zip's** (`:1016-1058`). Host-verified: a valid zip whose comment
   contains `PK\x05\x06` + 18 zero bytes returns `ok` with **0 entries**
   (the fake EOCD is found first scanning backwards, passes the bounds
   checks, and the real directory is never read); a central-directory
   extra-field length of 60000 overrunning the directory is accepted;
   trailing junk after the EOCD is accepted. There is no comment-length,
   disk-number, or CD-ends-where-EOCD-starts validation, and an invalid
   candidate `break`s instead of continuing the search. Consequence:
   `zipMatchSet`/dashboard recognition silently misses real sets (parser
   differential vs every unzip tool), and directory contents are trusted
   without the structural checks the caps imply.

2. **Header-only recognition is much weaker for PS2/Vita than for
   GameCube, and both feed install/select paths.** `ps2Romver`
   (`:1141-1169`) searches the whole 4 MiB image for the first 16-aligned
   `RESET\0`, walks entries validating only that names are NUL-terminated
   within 10 bytes, and checks 5 of ROMVER's 14 bytes (4 digits + a
   letter). Host-verified: a crafted image with the ROMDIR at an arbitrary
   offset and ROMVER `0230A!!!!!!!!!` is accepted and labelled "USA
   v2.30" — the worker then installs it and points ARMSX2's selection at
   it. `isVitaPup` (`:1187-1195`) checks only the 5-byte `SCEUF` magic;
   host-verified 1 MiB of zeros with that prefix passes, and the worker
   classifies main-vs-font package purely by the 64 MiB size split and
   hands it to Vita3K's installer. Compare `gcIplCheck` (`:1212-1229`),
   which pins size, header text, and both font areas.

3. **`zipMatchSet` validates that a good member exists somewhere, but the
   whole zip is installed as-is** (`:1102-1139`). Members match by
   basename at any depth, duplicates are scanned until one hashes
   correctly, and `found` records only names — so a zip containing an
   earlier duplicate member with the same name and bad contents passes,
   while the emulator reading the installed zip may take the first
   duplicate. The Neo Geo `sp-*` need-group alternative (`:410-421`,
   `:1122-1129`) accepts **any** directory entry whose name starts `sp-`,
   with no size/CRC/hash check, so the system-BIOS requirement can be
   satisfied by a junk file. Repeated work is also unbounded in
   aggregate: each candidate member is re-opened, inflated and SHA-1'd per
   set that names it (24 member hashes are shared across sets), with no
   memoisation and no total budget; the worker's cancel check runs only
   between files.

## Medium

- **Catalogue strings are load-bearing worker API.** The worker
  distinguishes the Vita font package by
  `strcmp(cat[i].desc, "Font package")`, the MSX folder-set halves by
  `strstr(c.name, "Databases")`, and the Saturn spare by literal file
  names — renaming a description in this table silently changes install
  behaviour, and nothing in `FilesAreConsistent` pins those strings.
- **`slotLayoutName` (`:956-965`) is incomplete against the other two
  encodings.** It returns `""` for `SLOT_SEEDLESSDS` and `SLOT_YABA2`, yet
  the emulator-def schema enum includes `seedlessds`/`yabasanshiro2` and
  the worker hardcodes `fixedDir("seedlessds")`/`fixedDir("yabasanshiro2")`
  (plus `flycast`/`drastic`/`ppsspp_font` literals duplicating this
  function). `LayoutNamesAreTheDefinitionsSlots` enshrines the omission
  instead of comparing against the schema. Same class:
  `slotPackage(SLOT_DRASTIC_NANO)` is `""` while `slotAppName`/`slotWhere`
  are populated, and `SlotKindsHaveNames` permits empty package/moved
  strings for every kind.
- **`MATCH_NAME` any-size entries are first-found-wins and never
  replaced.** PSP fonts (18 entries), `seeddb.bin`, `shared_font.bin`,
  `keys.txt` (`:299-328`) match by name at any size including empty, all
  `SLOTF_IF_ABSENT` — an empty/corrupt `keys.txt` found first installs
  and then blocks the real one forever. Generic names (`bios.bin`,
  `firmware.bin`) are size-only.
- **`allGroups()` (`:776-835`) ignores the test catalogue** (iterates
  `kFiles`, not `files()`), and its `how` text contradicts the matchers:
  PUP entries say "The PSVUPDAT.PUP file" while recognition is any-name
  by magic; the intro's "never replaced" sits next to `SLOTF_SELECT`
  slots that do replace the emulator's selection. BIOS.md is generated
  from these tables by a tool outside the repo (`:17`), so drift is only
  caught by fragment substring pins in Python tests.
- **`zipMemberRead` (`:1060-1095`) never cross-checks the local header**
  against the central directory (name/method/flags) — host-verified a
  renamed local entry is read under the central name; encryption flag
  bits aren't even parsed into `ZipEntry`. CRC+SHA-1 in `zipMatchSet`
  bound the damage there, but other callers get central-directory claims
  about local data. Empty/garbage deflate was correctly rejected in
  probing (cleared).
- **Test false confidence:** `EachZipSetRecognisesItsOwnZip`
  re-implements the need-group logic in the test instead of calling
  `zipMatchSet` on constructed sets (self-oracle);
  `ZipMatchSetChecksContents` covers one fake member of one set; no
  duplicate-entry, comment-EOCD, local/central-mismatch, or `sp-*` cases.
  `FilesAreConsistent` doesn't check duplicate hashes, `rec` bit validity,
  non-empty slots, match-specific field discipline (e.g. `MATCH_NAME`
  with a hash, `MATCH_ZIPSET` with a size), or slot-flag validity.
  `AllGroupsCoverEveryRowSorted` counts rows only, not files or emulator
  dedupe.
- **`regionForLocale` (`:842-862`) doesn't normalise** language tags with
  script/region subtags (`pt-BR`, `zh-Hans` fall through to USA unless
  the separate region argument saves them) and treats bare `es`/`pt` as
  Europe; several PAL regions are absent from `kPal`.

## Medium-low / low

- `setCatalogForTest` (`:740-743`) is an unsynchronised global shipped in
  production; `rows()`/`zipSets()` have no equivalent override, so worker
  e2e tests run a hybrid catalogue.
- `hashFile`/`preadAll` treat `EINTR` as failure (`:723-731`,
  `:994-1014`); `hashFile` itself is unbounded (the 1 GiB cap lives in
  the worker, not the matcher); `sha1Hex` uses deprecated `SHA1()` despite
  the file's own NanoDigest/EVP comment (`:20`, `:988-992`).
- `zipDirectory` caps (4096 entries / 1 MiB CD, no zip64 — documented in
  the header) can reject a legitimate full-dashboard zip; prepended-stub
  (SFX) zips aren't handled since offsets are taken as absolute.
- `ps2Romver` allocates and reads 4 MiB for every unmatched 4 MiB file the
  worker has already hashed once (double read); `findRow`/`findZipSet`
  are linear (trivial at this size).
- 29 `SEC_REQUIRED` rows are unlisted (MAME4droid, Amiga, Mac, etc.) —
  apparently by design, but section/listed semantics are nowhere asserted
  together.

## Checked / cleared

Table cross-consistency (above); matcher caps on member size (64 MiB),
entry count and CD size; stored/deflated member CRC verification;
`openRegular` FIFO/non-regular/symlink handling; GC IPL PAL/MPAL word
logic; dashboard shallowest-xbe + data-folder pairing; hash correctness
vs known vectors in the existing suite.

## Refactors, leverage order

1. One structural zip-directory validation (EOCD must end the file modulo
   its comment, CD must end at the EOCD, entry extents within CD; keep
   searching on invalid candidates) + duplicate-member policy in
   `zipMatchSet` (validate the entry an emulator would read, or reject
   duplicates), and hash/size-check the `sp-*` alternative or list the
   known variants.
2. Raise PS2/Vita recognition to the GC standard (ROMDIR at its real
   offset with entry-name/extinfo validation and full ROMVER date check;
   PUP header fields + version sanity, font/main by header not size).
3. Make catalogue semantics explicit fields instead of desc/name string
   matching in the worker; derive `slotLayoutName` from one table shared
   with the schema/worker literals and test against the schema enum.
4. Real-set `zipMatchSet` tests (constructed contents per set, duplicates,
   comment EOCD) replacing the re-implemented oracle; consistency checks
   for duplicate hashes/rec bits/slot flags.

## Gaps

Static review + host probes of the compiled TU (crafted PS2/Vita/zip cases
above); no device run, no real BIOS/ROM contents, dedupe by prior report
text.
