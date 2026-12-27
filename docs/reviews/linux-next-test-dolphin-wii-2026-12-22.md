# Adversarial review: `tests/unit/test_dolphin_wii.py`

Date: 2026-12-22 · Review #489 · Review only, no fixes
Reviewed at queue base `373eaef6` (365 lines, blob `3693cb5`,
16 tests). At the current linux-next tip `0d1b6b608` the file
is 427 lines: the multiplayer expansion (20 profiles, 150
games, 80 apply profiles / 116 game files, 22 more C++ test
names, a bounded launch lock, `others`/Co-Star pins). The
switch, provisioning, launch, image, history, fixture-copy
and Android.bp pins below are unchanged in shape at tip
(checked by grep of the tip file; `56-dolphin-wii.sh` and
`wii_drawings.py` are unchanged base→tip), so the findings
stand at tip with the counts updated. No existing report or
commit for this file on the review branch and no Review #489
comment on PR #160 (absence-checked; review head was
`910c4a497`, the Review #488 commit, worktree clean, no
`index.lock`, remote head identical).

Evidence: full read of the file, `tools/dolphin-wii/
wii_layouts.py`, `mods/56-dolphin-wii.sh`,
`tools/controller-art/wii_drawings.py`, the Nano callers
(`NanoHotkeys.cpp`, `NanoMenuXmb.cpp`, `NanoMenuOverlay.cpp`,
`NanoMenuPS3Menu.cpp`, `NanoMenuSettingsTree.cpp`,
`NanoDolphinWii.h`, `Android.bp`) and the harness
(`test_nano_units.py` `nano_sources`/`build_and_run_sources`).
Verified on an exact-base extract under `~/workspace/
projects/` (cleaned up afterwards): all 16 tests pass,
including the 50-case C++ suite. Mutation probes against
that extract, restored after each, are quoted below.

Deduped against PR #160: the `wii_layouts.py` review filed
the generator's unchecked names/paths, `--check` as a subset
proof (extra profiles ship), `--apply --wiimote` writing
before refusing, history shape trust, and the action lint's
crashes; the `NanoDolphinWii.cpp` and
`NanoDolphinWii_test.cpp` reviews filed the fill/lint/table
behaviour. None is re-filed here. What follows is this
suite's own pins: the seams it claims to tie together and
does not, and the substring shapes that pass with the code
commented out or disconnected.

## Verdict

The centre is strong and is the model for a data-plus-step
seam: the C++ suite is built from the shipped sources and
every one of its 50 cases is name-pinned to `[ OK ]`, the
generator's `--check` runs, the fixture copy is compared
against the repository data, the owner's 33 games are
enumerated by disc id, apply counts and the default-profile
absences are exact, and the drawings are checked as the
generator writes them. The weakness is the wiring half:
provisioning, launch, switch and image are pinned by
substring presence in source text, and the substrings are
not tied to each other — the switch's property name exists
in three places and no assertion compares them, the launch
guards are outside the pinned text, and the image script's
install lines pass commented out. The history test's name
promises append-only and pins only the present.

## Medium

1. **The Wii Layouts switch is three unconnected literals.**
   `test_the_switch` pins the PS3-menu row's property
   (`persist.gammaos.dolphin.wii_layouts`, default `"1"`)
   and the handler's `strcmp` line, but only the prefix of
   the settings-tree toggle (`b.toggle("gp_wii_layouts",
   "Wii Layouts",`, `:173`) — its property and default are
   outside the pin. `test_called_from_provisioning` pins
   the text `dolwii::kSwitchProp` inside `dolphinWiiLocked`
   but never its value in `NanoDolphinWii.h` (nor in the
   host stub copy, `tests/fixtures/nano_hotkeys/stubs/
   NanoDolphinWii.h`, a fourth literal). So the menu,
   the tree and the step can each name a different property
   and every test is green. Mutation-verified, each alone:
   typo in `kSwitchProp`'s value; tree toggle property
   typo'd and default flipped to `"0"`; handler body
   emptied so a change no longer runs provisioning (only
   the `strcmp` line is pinned, not the
   `provision("")` thread after it); and
   `p.gameLayouts = true; // dolwii::kSwitchProp` in place
   of reading the property. The switch is the user's only
   control over files being written into Dolphin's folders;
   a rename on any one side silently disconnects it, in
   the off direction leaving game files the user asked to
   remove. Pin the value once: read `kSwitchProp` from the
   header and assert the menu row, tree toggle and handler
   all use that string, and pin the handler's provision
   call and the `property_get_bool(kSwitchProp, true)`
   assignment as whole lines.

2. **Launch and provisioning pins are substring presence,
   guards excluded.** `test_called_before_every_dolphin_
   launch` pins the call text in `NanoMenuXmb.cpp` /
   `NanoMenuOverlay.cpp` but not the `launchPkg ==
   "org.dolphinemu.dolphinemu"` / `pkg == …` guards that
   decide when it runs, nor the overlay's `dolphinRom`/
   `dolphinSystem` derivation beyond one line, and the
   Recently Played want is a prefix that any second
   argument satisfies. Mutation-verified: deleting the
   game-list guard so the step runs before every standalone
   launch passes. The "every launch" claim is also only an
   enumeration of two files: a new launch path elsewhere
   (the control centre already commits launches of its own)
   is invisible to the suite, and where `nano_sources`
   returns `None` the order check is skipped by design
   (`:162-163`). The provisioning test has the same shape:
   the `wants` list (`:133-137`) is presence anywhere in
   the extracted function — roots, `Config`/`GameSettings`
   pairing, `p.running = skip`, `loadData(`, `run(p)` —
   so swapped roots, a wrong `skip`, or the names surviving
   in a comment all pass (the `gameLayouts` mutation in
   finding 1 is one instance); and the ordering assertions
   use `find`, so a missing `if (host.androidSteps) {` or
   trigger-pins call compares as `-1` and satisfies
   `assertLess`/`assertGreater` instead of failing. Anchor
   the wants as whole assignment lines, pin the guards with
   the calls, assert each `find` succeeded, and grep the
   whole shipped tree for `commitLaunch`/Dolphin launches
   so a third path fails the enumeration.

3. **The image test passes with the install commented out.**
   `test_mod_installs_the_data` is three `assertIn`s on
   `56-dolphin-wii.sh` plus the `kDataDir` literal.
   Mutation-verified: commenting out all three lines
   (`DEST=…`, both `install_system_file` lines) passes —
   the substrings match inside the comments. Unpinned
   entirely: the `--check` gate, the `is_nano_base` skip,
   the `profiles/` destination directory and its SELinux
   label, the glob that decides which profiles install,
   and the count in the echo. An extra retired profile in
   `mods/dolphin-wii/profiles/` also passes this test, the
   LF test and `--check` together (mutation-verified with
   a well-formed `retired.ini`) — the generator-side half
   is the `wii_layouts.py` review's finding 2, but this is
   the suite whose Image class claims "every profile it
   lists" and never compares the directory with the list.
   Run the script against a scratch system dir (the mod
   library already has fakes elsewhere) or at minimum
   strip comments and assert the installed set equals
   `PROFILES`' stems plus `games.json`.

4. **`test_history_keeps_every_version` cannot see a dropped
   version.** It asserts `(name, version)` uniqueness and
   that each current file's hash is in the history
   (`:223-229`) — both about the present. The append-only
   property in its name and docstring is exactly what
   protects a device still holding an older shipped
   profile: Nano updates only files whose hash is recorded.
   Mutation-verified: deleting the 6 non-current history
   entries (47 → 41) from both `games.json` copies passes
   this test and `test_tool_check` — and deleting from both
   copies is what the normal `--write` workflow produces,
   so no other pin notices. The fixture comparison that
   might have caught a one-sided edit is parsed-JSON
   equality despite the "byte for byte" comment (`:181-183`;
   reformatting the fixture to compact JSON passes), and
   duplicate keys in either copy collapse in `json.loads`
   before the comparison. Pin a history floor (count, or
   the set of `(name, version)` pairs as a golden list
   updated deliberately) and compare the fixture bytes.

5. **`test_built_with_nano` counts mentions, not targets.**
   It asserts exactly two added lines containing
   `NanoDolphinWii.cpp` in the patch's `Android.bp` section
   (`:102-108`). Mutation-verified: commenting out the
   unit-test target's line in the patch (the name remains
   in the comment) still counts two and passes — Nano
   would build without the step in its host tests, or with
   both lines in one target and none in the other, and
   this test is the only Soong-side pin. It also reads
   only the patch: the `nano/Android.bp` copy the fork
   builds from is not compared here. Pin each occurrence
   inside its target block (`gammaos_nano` srcs and
   `gammaos_nano_unit_tests` srcs), as an uncommented
   quoted entry.

## Medium-low

6. **Apply output is sampled, not checked.** `test_apply_
   files` pins the manifest length (41), the first line's
   device path and pad substitution in that one profile,
   the game-file count, four default-profile absences and
   `RMC.ini`'s tail. The other 11 profiles and 28 game
   files are never read: a manifest line pointing at a
   local file that was not written, duplicate device paths,
   an unsubstituted `@PAD@` in any profile but the first,
   or wrong `WiimoteProfile1` text in any game file but
   RMC's tail all pass this test (the C++ `GameFileText`
   case covers the table's text, not `--apply`'s writing
   of it). `test_apply_fills_the_owners_wii_remote_1`
   builds its expected body from `tool.PROFILES` itself, so
   a wrong Nunchuk body moves both sides; and the refusal
   case is probed by calling `fill_wiimote1` directly,
   never through the CLI, so the exit code and the
   not-written manifest are unpinned here (the ordering
   itself is the generator review's finding 3). Read every
   manifest line: local file exists, device paths unique,
   no `@PAD@` anywhere, each game file names its table
   profile.

7. **The action-lint pins are sparse and self-collapsing.**
   `by` is a dict comprehension over `id3` then `control`
   (`:196`), so a duplicated game or control silently
   keeps the last; seven concrete actions are pinned out
   of 166, and the bad-case probe asserts each problem
   substring appears *somewhere* (`any(...)`, `:214-217`),
   not the exact problem list, so a lint that reports the
   right words for the wrong entries passes. The owner
   table test likewise checks `id3` presence and the total
   count, not which profile each owner game gets (the
   mapping gap is the C++ test review's, cited not
   re-filed). Pin the exact problems for the bad case and
   a per-game action count, so a dropped action is visible
   without pinning all 166 texts.

8. **Drawings: the residual is the generator, checked
   against itself.** `test_patch_has_the_drawings_as_
   written` ties patch to generator, which catches drift;
   what it cannot catch is the generator being wrong.
   `test_anchors_and_tones` checks anchor ids as substrings
   of the generated SVG (a comment satisfies it, duplicates
   pass), tones by a six-digit-hex regex (named colours,
   `rgb()`, three-digit hex and opacity are invisible; the
   same tone in lower case would fail), label side on one
   axis only (labels may overlap each other or leave
   `labelBounds`; only the aspect ratio is recomputed from
   the same numbers), and `systems["wii"]` exactly — while
   the comment's claim that "the reader picks the others"
   has no pin on any other system entry, and attribution
   is a substring. This class also lives in the Dolphin
   Wii suite while its subject, `wii_drawings.py` (265
   lines), is still in the queue unreviewed; the seam to
   challenge is that a button-map art generator's only
   tests ride along with a Wii-layout data suite. Parse the
   SVG, assert each anchor id once on a shape whose centre
   is the anchor, and pin label non-overlap.

9. **Skip and extraction shape.** `test_dolphin_wii`
   name-pins all 50 C++ cases, but a new case that skips
   itself, or is never added to `TESTS`, is invisible
   beyond the harness's `0 failed` regex; the one allowed
   skip (`AFailedUpdateKeepsTheGameFiles`) is recognised
   by a stdout substring, so a renamed skip marker turns
   into a failure with no hint, and a second filesystem-
   dependent case has no sanctioned path. Where `g++` is
   absent the whole NanoStep host build skips
   (`build_and_run_sources`), indistinguishable in summary
   from a pass. `shipped()` falls back to patch-added
   lines only (`:56-60`), so for a GammaOS file the patch
   merely changes, deletions and context are invisible to
   every substring pin above, and the function-extraction
   regexes stop at the first `\n}\n`, so a want below an
   early closing brace is checked against a truncated
   body. None of this is wrong today; it is the shape that
   decides what the next edit can break silently.

## Checked / cleared

- All 50 C++ cases name-pinned to `[ OK ]`, no duplicates
  in `TESTS`; the harness also asserts `0 failed` and no
  `FAILED`, so a failing unlisted case is caught.
- `--check` executed, not mocked; fixture profiles compared
  as exact text for every stem in `PROFILES`.
- Owner disc ids enumerated (33), table size exact,
  default-profile games produce no apply file, `RMC.ini`
  unplugs the GameCube pad, manifest first line and
  WiimoteNew manifest line exact.
- Profiles LF, no BOM, marker and `@PAD@` device line
  pinned per file; history `(name, version)` unique and
  every current hash recorded.
- Provisioning order relative to trigger pins and profile
  rules, launch lock and disc-id plumbing, both Dolphin
  roots and the card-link helper are at least named in the
  extracted bodies; `kDataDir` is tied literal-to-literal
  between script and header.
- Drawings: three ids exact, anchor id sets exact per
  drawing, sideways D-pad/1/2 ordering pinned, patch SVG
  and catalog equal to the generator's output.

## Refactors, in leverage order

1. Tie the switch property across header, menu row, tree
   toggle and handler; pin the handler's provision call —
   finding 1.
2. Whole-line, guard-inclusive launch/provisioning pins
   with `find` success asserted, plus a tree-wide launch
   enumeration — finding 2.
3. Execute `56-dolphin-wii.sh` on a scratch tree and assert
   the installed set; comment-proof the substring pins —
   finding 3.
4. History floor/golden pairs and byte-exact fixture
   comparison — finding 4.
5. Per-target Android.bp pins; full apply-manifest read;
   exact action-lint problems — findings 5, 6, 7.

## Gaps

Base-extract run, not `tests/run.sh` in-tree and not a
device: Soong, Dolphin and the menu are read as text, not
built or run, so which property the running menu writes is
inferred from the literals. Tip was assessed by diff and
grep, not re-run; the multiplayer counts at tip (150 games,
196 manifest lines) are the tip file's own pins. Whether
another suite pins the switch property value or the image
script's behaviour was checked only by grep for
`wii_layouts`/`56-dolphin` outside this file in the base
extract (no other test file references either); the
settings-tree and PS3-menu reviews are those files' ground.
