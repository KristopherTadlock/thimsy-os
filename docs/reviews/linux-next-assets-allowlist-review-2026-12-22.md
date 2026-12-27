# Adversarial review: `linux/tools/assets_allowlist.py`

Queue base `373eaef6` (729 lines). At current linux-next tip
`b7f38abd` the file is unchanged (empty diff base..tip), so every
finding stands at tip. PR #164 (`af0ddc04`, DraStic removal) does not
touch the file. Review only; no fixes.

Evidence: full read of the file, its callers (`linux/build.sh`
filter step, `thimsy-data.mk` install), `lint_packages.check_assets`,
the committed `assets.list` (423 keep / 11 deny / 1 keep-sha256;
`--check` passes at base), and ASSETS.md (57 verdict rows read:
26 KEEP, 26 REPLACE, 5 ASK). Probes imported the base file and
exercised `decide`, `row_paths`, `Mapper.from_blueprint` on a scratch
blueprint, and `install`/`filter` on scratch trees. Deduped against
the test_packages review (stale denied file left in a reused dest,
keep-sha256 exact-hash branch unexercised, `test_generate` subset
assertions — cited, not re-raised) and the catalog/defconfig reviews'
generator self-oracle theme, extended here only where this file's
parser is the shared oracle.

Verdict: the core contract is sound — deny beats the `**/*` keep,
symlinks (file and directory) are refused, a sha256 mismatch on
quake.webp falls through to deny, filter refuses a pre-existing dest,
missing/symlinked replacements and licences fail. The real issues
are fail-open edges around that core: a missing or empty source
succeeds, denial is exact-case name identity, keep-sha256 is only
exclusive because a deny line happens to pair with it, and the
ASSETS.md parser silently drops what it cannot read while `--check`
and lint re-derive with the same parser.

## Medium

1. **A missing or empty SRC installs nothing and exits 0.**
   `install` never checks that `src` exists or is a directory
   (`:588-615`); `os.walk` of a nonexistent path yields nothing.
   Probe-verified: `install --list L /nope DEST` prints "installed 0
   files", rc 0; `filter` on an empty directory likewise rc 0,
   producing a dest containing only an empty `.thimsy-left-out.txt`.
   In the real pipeline that is `build.sh` packing an empty
   thimsy-data source tarball, or `thimsy-data.mk` installing an
   empty `/usr/share/thimsy/system/etc` into the image — both green.
   The callers' paths are fixed today, so this needs an upstream
   export failure that still exits 0, or a moved path; but there is
   no floor anywhere (no expected-path or count check) between that
   failure and a shipped image with no Nano assets. A nonexistent
   dest parent is likewise created silently.

2. **Denial is exact-case name identity; renamed or recased
   originals ship.** Deny patterns are matched case-sensitively
   against the export-relative path (`glob_regex`, `:230-245`;
   `decide`, `:549-561`), and nothing checks content except the one
   keep-sha256 line. Probe-verified against the committed deny set:
   `nano_xmb/fonts/Akrobat-Regular.ttf`, `akrobat-regular.TTF`,
   `.../_inc/fonts/gilroy-bold.ttf`, `.../images/Quake.webp`, and
   `akrobat-regular.ttf.bak` all decide **keep** via `**/*`. The
   export is produced by `export-assets` plus `colorful_theme.sh`
   preparation, so a theme-prep change that recases a font, or any
   step that copies a replaced original under a neighbouring name
   (the Barlow name included — replacement bytes are never hashed
   by this tool), puts the original into both the legal-info source
   tarball and the image with no signal. Name-based denial is the
   design; the gap is that it is not even case-insensitive, and the
   four replaced originals have no recorded hashes to check content
   against the way quake.webp's replacement is checked.

3. **`keep-sha256` is not exclusive on its own; the pairing with a
   deny line is unenforced.** `decide` returns keep on a hash match,
   but on mismatch (or when called without the file) it falls
   through to deny **and then keep** (`:549-561`). Probe-verified:
   entries `keep **/*` + `keep-sha256 a/quake.webp <wrong hash>`
   decide a mismatched file **keep** via `**/*`. The committed list
   is safe only because generation emits the deny line beside it;
   `read_list` (`:527-540`) validates the hash's shape but not the
   pairing, and duplicate keep-sha256 lines for one path silently
   last-win in `Allowlist.exact` (`:547`). The module docstring's
   "installed only with exactly this sha256" is therefore a property
   of the current list, not of the tool: drop or rename the deny
   line in a regeneration and the replaced original ships under its
   own name, hash line notwithstanding. (The test_packages finding
   was that the exact-hash accept branch is untested; this is the
   subject-side fallthrough.)

4. **The ASSETS.md parser drops what it cannot read, silently, and
   every check re-derives with the same parser.** Probe-verified:
   a bad or oversized range (`i_070..000.png`, `i_000..9999.png`)
   raises in `expand` and is swallowed in `row_paths`
   (`:376-379`), becoming a literal pattern that matches nothing;
   verdict spellings `REPLACE/ASK`, `ASK?`, `KEEP-VERIFY` make
   `verdict_kind` return None and the row vanish (`:292-299`,
   `:341-343`); a table whose header cells are not exactly
   `path`/`verdict` is skipped whole (`:334-338`). `generate`
   reports none of this — unmapped paths at least get a comment
   block, dropped rows get nothing — and both `--check` and
   `lint_packages.check_assets` regenerate/compare using this same
   parser (lint additionally skips glob paths and unmapped rows),
   so a parser blind spot is invisible to every gate. Today the
   hard-coded `REPLACED` deny patterns (`:189-195`) still deny the
   four known originals even if their rows vanish, which bounds the
   damage to reason lines and future replacements: the next
   replacement recorded only as an ASSETS.md row edit (the TODO.md
   workflow: add to `REPLACED` *and* record in ASSETS.md) relies on
   a human noticing a missing line in a 460-line generated file.

## Low

- **`.thimsy-left-out.txt` alone triggers replacements.**
  Probe-verified: a source containing only a left-out file naming
  `nano_xmb/fonts/akrobat-regular.ttf` installs Barlow under that
  name plus the OFL text, rc 0, though the export never contained
  the denied file — against the recorded "acts only when the export
  has the denied file" (DECISIONS gfix-10). The filtered-export
  design needs name-only knowledge, but the names are trusted
  verbatim: any stale or crafted left-out file in a reused source
  tree fabricates the replacement (and, conversely, a left-out file
  missing a name silently drops the font). Names are at least
  re-checked against `decide`, so only genuinely denied paths can
  be fabricated, and `REPLACEMENTS` paths are fixed — no traversal.
- **Partial installs on late failure, and filter cannot retry.**
  A symlink sorted after copied files, or a missing replacement
  discovered after the copy loop (`:603-630`), returns 1 with dest
  already populated; `filter` then refuses the same dest as
  pre-existing (`:678-681`), so recovery is manual deletion. The
  build fails either way, so nothing ships; the cost is a wedged
  build directory and a dest whose contents look complete. Sibling
  of the test_packages stale-dest finding, on the failure path.
  Staging to a sibling temp dir and renaming would make both
  install and filter atomic.
- **Mapper dir conflicts: `srcs` raises, single `src` first-wins.**
  `from_blueprint` raises when two `srcs` modules install one
  folder into two places, but single-`src` modules use
  `dirs.setdefault` (`:415-419`) and exact-file entries overwrite
  silently. Probe-verified on a scratch blueprint: two `src`
  modules mapping `ps3xmb/fonts/` to different `sub_dir`s plus a
  duplicate `src` with a different `filename` produce a Mapper
  whose folder mapping is whichever module came first, so a glob
  or bare-name ASSETS.md path in that folder generates its keep/deny
  line at a possibly wrong installed path while `**/*` ships the
  file at the real one. No such conflict exists in today's
  Android.bp; the asymmetry with the checked `srcs` branch is the
  tell that it is unconsidered, not chosen.
- **Dead machinery: `overlaps()` and the "counts as" changes.**
  `overlaps` (`:565-575`, "listed for review") has no caller in the
  tree, and `read_assets` parses "X counts as REPLACE" changes that
  `generate` discards as `_changes` (`:469`) — intentional today
  (the test documents that Akrobat's rows were edited by hand), but
  a future editor adding a "counts as" line and expecting the tool
  to act gets silence. Either wire them up or delete them so the
  next reader does not trust them.
- **Brace expansion is unbounded in product.** Each numeric range
  is capped at 2000 (`:256-257`), but brace lists multiply:
  ten `{a,b}` groups expand to 1024 paths, thirty to a billion,
  with no cap and no error. ASSETS.md is trusted input, so this is
  a hang-the-generator footgun for an editor, not an attack; the
  range cap shows the intent existed.

## Checked / cleared

- Deny beats keep including the `**/*` everything line; keep-sha256
  match installs, mismatch with the paired deny present is denied.
- Symlinked files and symlinked directories are refused, not
  followed; `src` is resolved before walking; replacement and
  licence files that are symlinks or missing fail the run; duplicate
  `--licence` basenames are refused; filter refuses an existing
  dest.
- Archive rows: a REPLACE/ASK row about zip members denies the whole
  archive; a KEEP row about members adds nothing, as documented.
- Generation is deterministic (sorted, one line per action+pattern,
  first reason kept) and `--check` passes at base; the committed
  list denies exactly the REPLACED set (11 deny lines: 4 patterns
  plus 7 row-level names) and keeps everything else, per OA-64 A45.
- Installed modes are uniformly 0644 and empty directories are
  dropped — correct for asset data; no executable asset is in the
  export's contract.
- `.thimsy-*`/`.stamp_*` build files are skipped at any depth under
  a top-level such directory, so thimsy-data's own downloads,
  licences and report in `$(@D)` do not leak into the image.

## Refactors, in leverage order

1. Fail on a missing/non-directory SRC and on an install/filter
   that copies zero files (or below a named floor of expected
   paths); the empty-image failure should be loud at the tool, not
   discovered on device.
2. Make `decide` treat a keep-sha256 path as exclusive: mismatch or
   no file means denied, regardless of keep lines; validate the
   deny pairing (and duplicate exact lines) in `read_list`.
3. Match deny patterns case-insensitively, and record hashes of the
   replaced originals so content under a neighbouring name is
   caught the way quake.webp's replacement already is.
4. Make the parser loud: bad ranges, unrecognised verdicts and
   unrecognised table headers are errors (or at least listed beside
   the unmapped paths), so `--check`/lint stop being a self-oracle
   for dropped rows.
5. Stage install/filter output and rename into place; validate
   left-out names against the deny set they claim (already partly
   done) and require the filtered tree's left-out file to be the
   one filter wrote.
6. Raise on single-`src` dir/file conflicts in `from_blueprint`,
   matching the `srcs` branch; delete or wire up `overlaps()` and
   the "counts as" parse; cap total expansion size.

## Gaps

No Buildroot build, image, or device run; caller behaviour was read
from `build.sh`/`thimsy-data.mk`, not executed, so finding 1's
reachability rests on an upstream export step failing open, which
was not audited here. Probes ran the base file standalone on scratch
trees, not the test_packages suite. Whether any real export path
recases a denied name today is a property of `export-assets` and
`colorful_theme.sh`, not checked; the finding is that this tool
would not catch it. Dedupe is by prior report text.
