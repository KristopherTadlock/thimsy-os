# Adversarial review: `tests/unit/test_check_buttonmap_assets.py`

Queue base `373eaef6` (381 lines, review #464). Byte-identical at
linux-next tip `37b9da6ac`, as is the subject
`scripts/check_buttonmap_assets.py` (642 lines); tip delta checked via
relay, so every finding stands at tip. Review only; no fixes.

Evidence: full read of the file, the subject, `tests/util.py`
(`load_script`/`need`/`assertFails`), `test_nano_units.nano_sources`,
`scripts/build.sh` call sites, and the shipped catalog (54 drawings,
all `svg/*.svg`, 2 dynamic). Ran the suite on this VM from a base
extract: 36 tests, OK, 1 skipped (`test_aosp_tree`, no AOSP tree),
227 s — almost all of it `test_shipped_drawings`. Probes against the
subject reproduced the through-chip/covers outputs and the column
arithmetic in findings 2 and 6. Extracts cleaned up after landing.

Deduped against PR #160, cited not re-raised: the subject review
(`linux-next-check-buttonmap-assets`): present ≠ readable
(mode/owner/label/symlink), catalog path/JSON semantics vs Nano,
debugfs request injection and stderr swallowing, `arcade_tables()`
vs the installer glob (dotfiles, hyphenated licences, `dir.tsv`),
`ARCADE_PANELS`/`CHIP_KEYS`/`GRAZES` hand copies checked against
themselves (this file building its panel catalog from
`cba.ARCADE_PANELS` is that finding's test half), `--callouts`
crashing/checking nothing on malformed catalogs, callout-model edges,
argument parsing; NanoButtonMapArt: content-blind image check
(`"{}"`/`"<svg/>"` fixtures here encode it), Python callout model
drift with only crossing/overlap hard, exception sets diverging
three ways. Findings below are what this test file itself lets
through, beyond those.

## Verdict

Better than most: the `Missing` class pins exact missing-lists (not
needles) for each button-map file, folder absence, bad catalogs,
outside-folder drawings, arcade tables/panels and the fbneo licence;
the `Image` class builds real ext4 images and runs the script as
`build.sh` does; the `Callouts` class pins crossing/overlap/over/
strip/keypad/D-pad/priority behaviour with exact geometry, and runs
the shipped catalog at every size. The weaknesses are shrink paths:
several checks pass with less and less actually examined (skips,
readable-list absence, stale exceptions), two of `placed_problems`'
five outputs and the `--callouts` hard-failure exit are never
asserted, and the build-ordering tests check text order rather than
containment.

## Medium

1. **The shipped-callout check can shrink to nothing green.**
   `test_shipped_drawings` (`:342-361`) asserts no hard problems in
   `bad` and no soft problems for the 22 `readable` drawings outside
   `known` — but never asserts the readable drawings, or any floor
   of drawings/sizes, were examined. Deleting/renaming a readable
   drawing (all but `n3ds`, whose anchors are pinned) simply removes
   it from `bad`; deleting every drawing but `n3ds` passes. The
   `known` exceptions are likewise never asserted present, so a
   fixed problem leaves a stale allowance that silently re-admits
   the same regression later. One layer up, `setUpClass`
   (`:238-241`) turns a missing/unextractable `controllers.json`
   into `catalog = None` and `shipped()` skips both shipped tests —
   on linux-next, where `nano/ps3xmb/controllers/controllers.json`
   is in-tree, its disappearance is a skip, not a failure. (The
   subject's own dynamic/no-anchor skipping is filed; this is the
   test adding no floor over it.)

2. **Two `placed_problems` outputs and the hard-failure exit are
   untested; deleting them stays green.** The direct tests assert
   cross, overlap, leader-over and strip, but no test ever produces
   "runs through the chip of" or "the chip of … covers …"
   (probe-verified both are reachable with the file's own
   `drawing()`/`chip()` helpers), so removing the `seg_hits_rect`
   loop or the covers check from the subject passes the whole
   suite — `test_shipped_drawings` only gets greener. The CLI half
   is the same shape: `test_usage` (clean) and
   `test_approximate_findings_do_not_fail` (soft, exit 0) are the
   only `--callouts` runs, so `hard()` returning always-False, or
   the `sys.exit` hard branch being dropped, is never caught; the
   docstring's "crossing leaders fail" is asserted nowhere at the
   process level.

3. **The `Image` class can skip whole, and its shared-blocks case
   shares no blocks.** `setUp` (`:116-118`) skips all nine image
   tests when `mke2fs`/`debugfs` are absent, with no floor or
   notice — a host/CI image without e2fsprogs is green on
   `Missing`+`Build`+`Callouts` alone, and the debugfs parsing,
   empty-file and arcade-image paths never run. Where they do run,
   `image(shared_blocks=True)` (`:139-145`) only ORs the
   `0x4000` ro-compat flag into the superblock; no extent is
   actually shared and `controllers.json`'s blocks are ordinary, so
   the one read that shared blocks could break (the catalog `cat`)
   is not exercised in that shape — the test proves debugfs
   tolerates the flag, not the source build's deduplicated image.
   The failure assertions are also needle-only (`assertFails`):
   `test_no_controllers` would pass if the checker additionally
   reported both SVGs or a "no drawings list" problem, and
   `test_arcade`'s table cases pass with any extra missing entries,
   so exact-output regressions in `check()` are invisible here
   (the `Missing` class pins `missing()`, not `check()`).

4. **`Build` tests check text order, not containment or the mods.**
   `test_build_checks_the_system_image_first` asserts the call line
   occurs once, after `SYSTEM_IMG="$(realpath …)"` and after the
   `if [[ -n "${SYSTEM_IMG:-}" ]]` line, and before `sudo -v`/`cp` —
   but not that it is still inside that `if` block: moving the call
   below the block's `fi` (so a non-source build runs the checker
   on an empty `SYSTEM_IMG` and fails, or a source build's check
   runs unconditionally) keeps every assertion. The arcade test
   pins the call after `check_image_files.py` and before
   `lptool.py replace`, but never against the mods loop
   (`for mod in "$ROOT"/mods/*.sh`) it exists to follow; reordering
   the mods after `check_image_files` would leave the test green
   while `--arcade` checks a pre-mod image. Failure propagation is
   pinned only indirectly, by the exact call-line text.

5. **`test_aosp_tree` is the only shipped-tree check and it usually
   skips, then over-approximates.** Without an AOSP tree it skips
   (the 1 skip in the run above), even though linux-next carries
   `nano/ps3xmb/{buttonmap,controllers}` in-tree and no other test
   in this file runs `missing()` over the shipped tree. With a
   tree, listings are `{name: 1 for name in os.listdir(...)}`:
   directories (`controllers/svg`, `buttonmap/arcade`) count as
   non-empty files, every size is invented, and only the `svg`
   subfolder is listed, so a catalog drawing in any other subfolder
   reports missing for the wrong reason while a directory named
   `pads.json` passes. It also calls `missing()` without
   arcade/panels, so an AOSP catalog missing the arcade panels
   passes here; and a partial tree (src present, `controllers/svg`
   absent) raises `FileNotFoundError` instead of skipping/failing
   cleanly. Relatedly, `full()` (`:18-22`) includes
   `controllers/LICENSE` — which `nano/Android.bp` installs beside
   the drawings — but no case deletes it, and the checker does not
   require it: the fixture implies a guarantee (licence beside the
   CC BY-NC drawings, as D4 requires for fbneo) that neither the
   subject nor the test enforces.

## Low

6. **Geometry/priority cases pin less than their names.**
   `test_column_kept_beside_the_drawing` asserts bottom ≤ 500 and
   order preserved; with `spread()` deleted the five chips still
   satisfy both (probe: initial bottoms reach 495) while overlapping
   each other by 10 px — chip separation/gap is never asserted, nor
   a top bound. `test_shoulders_leave_before_face_buttons` covers
   one of the eight priority-0 ids and neither precedence case
   (system id with shoulder kind, `btn-l3` with trigger kind), so
   dropping `btn-capture`/`btn-plus`/… from `prio_of` is green.
   `test_leader_over_a_control` slices `[:1]` for the strip
   assertion, leaving any further problems unexamined.
   `test_segments_cross` has no collinear-overlap or T-junction
   case. `chip_text` is pinned well, including the over-cap floor
   (filed in the subject review).

7. **Catalog edge cases stop at all-bad.** `test_bad_catalog` uses
   single-entry/all-bad texts; a mixed catalog (one good drawing,
   one entry without `file`) collapses to only "no drawings list"
   (probe-verified) and is untested, as are duplicate drawing files
   (deduped by `drawings()`), empty-string/`None` `file`, and a
   drawing in a nested/other subfolder through the real `check()`
   path — every `Image` catalog uses `svg/*.svg`, so a `check()`
   that hardcoded listing `CT + "/svg"` would pass everything.
   `test_arcade_tables_are_the_mods` also pins
   `arcade_tables(nonexistent) == []`, the fail-open half, while
   `main()`'s fail-closed "no tables" exit is never run.
   `test_not_ext4` pins debugfs's exact "Bad magic number" wording,
   a false-failure risk across e2fsprogs versions/locales, and
   there is no nonexistent-image case.

8. **Cost.** The file has no `@slow` marker, so it is in the quick
   suite, and `test_shipped_drawings` alone took most of the
   227 s VM run (54 drawings × 7 sizes × labelled/unlabelled,
   each a `fit_chips` search). Whatever the laptop's speed, that is
   a large, unmarked quick-gate cost for a model whose deciding
   test is the C++ layout test; it also means the shrink paths in
   finding 1 are the cheap way out a future editor will reach for.

## Cleared

Exact missing-lists for each button-map file, missing folders,
missing drawing/folder, bad catalogs, outside-folder drawings
(`../`, absolute-outside, non-string), arcade tables with and
without `--arcade`, fbneo licence absence, one panel absence and
one panel-SVG absence; real-ext4 good/empty/missing/not-ext4/arcade
images through the CLI as `build.sh` invokes it; usage failures for
both image modes; crossing/overlap/over/strip/keypad-one-neighbour/
D-pad-folding geometry with exact strings; chip-label shortening
including the cap floor; n3ds side assignments; shipped catalog
currently has no hard problems and no unlisted soft problems for
the readable set (suite run above).

## Gaps

Suite run from a base extract on this VM (mke2fs/debugfs present),
not on the laptop and not in an AOSP tree, so `test_aosp_tree`'s
with-tree behaviour is read, not observed. Mutation claims are
reasoned from the assertions plus the probes named, not from
actually mutating the subject and re-running the 227 s suite per
mutant. Whether CI/quick hosts have e2fsprogs (finding 3) and the
laptop's shipped-drawings runtime (finding 8) were not measured.
Tip assessed by byte-identity of test and subject.
