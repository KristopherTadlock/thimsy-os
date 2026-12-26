# Adversarial review: `linux/tests/test_sdl_patch.py`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (617 lines, 34 tests). At current linux-next
tip `14b93135` the file has grown to 1,183 lines (+583/−17: compiled plane-rule
tests, a Vulkan section, more live-rotation coverage), but the helpers and tests
below — `parse_patch`, `new_file`, shared-file identity, the SDL_THIMSY guard
check, environment/hook scans, recipe and fragment checks — are unchanged at
tip, so the findings stand there. Deduped against PR #160 (the
`test_vendor_patches.py` and defconfig reviews in particular): generic
substring-pin classes are cited as instances with probes, not re-raised as new.

## Verdict

A thorough contract checklist over the SDL2/SDL3 patch series, CI-wired by
unittest discovery (`linux/tests/run.sh`). The strong parts are genuinely
exact: rotation bits cross-checked against the hook's own reader, connector
names pinned to the kernel's table in order, the live-rotation section applies
the whole series to the glue (`patched_file`, exact context, no fuzz) and
compares the SDL2/SDL3 common part of the *result*, the fragment test merges
every tier through `defconfig.Tree`, and the hook-export check allows exactly
one reserved name. Run from a base extract: **34/34 passed**. Weakness is the
medium: most of the suite reads the series as text — first-added versions,
substring presence, one hunk at a time — so the composed, final, guarded
result it claims to pin is often not what is checked. **11 of 12 mutation
probes stayed green** (the one red: a nonexistent `hook_symbol` planted in the
glue, which the scan does cover).

## Medium-high

### M1. Shared-file identity is checked on the first-added version, not the series result
`new_file` (`:93-99`) returns the file as the first patch that adds it leaves
it; `test_shared_files_identical` and nearly every `GlueTest`/`KeyboardTest`
check (environment, hook entry points, rotation bits, connector names, OSK
behaviour) read that initial version. Only the live-rotation section uses
`patched_file` to apply later hunks, and only for the glue. Probe: appending
to SDL3's 0003 a hunk that adds an SDL3-only line to
`SDL_kmsdrm_thimsy_core.c` — the "pure files are the same in both series"
contract broken in the shipped result — leaves
`test_shared_files_identical` green. The same hole covers the SPLIT files'
tails: the common part is compared only up to the first `/* ---- SDL` entry
points (`:141-147`), and while live-rotation compares the glue's full common
part after applying the series, the OSK file's post-entry-point common code is
never compared in either form.

### M2. "Every upstream change is under SDL_THIMSY" is a substring test
`test_upstream_changes_under_sdl_thimsy` (`:158-169`) requires only that some
added line in each hunk contain the text `SDL_THIMSY`, and at most one removed
line. Probe: replacing an added `#ifdef SDL_THIMSY` with
`/* SDL_THIMSY */` in SDL3's 0003 — upstream file now changed unguarded, the
series no longer inert without the define — stays green. Nothing checks
`#ifdef`/`#else`/`#endif` balance or that the kept upstream line is the one in
the `#else`. New files are skipped entirely (`if f["new"]: continue`), and
`test_new_files_guarded` only looks at the hand-listed SHARED+SPLIT names:
probe, a new unguarded `src/video/kmsdrm/SDL_kmsdrm_evil.c` added by a patch
stays green — no guard, licence, or identity check for any file not on the
list, so a future shared file added to one series only is invisible until
someone remembers to list it.

### M3. `parse_patch` cannot see deletions, renames, or duplicate entries
The parser keys files by `+++ b/` lines only (`:58-61`). A deleted upstream
file (`+++ /dev/null`) produces no entry at all — probe: appending a deletion
of `SDL_kmsdrmmouse.c` to SDL3's 0003 leaves the header/hunk test green, and
no other test can see it. A second entry for the same file in one patch
overwrites the first in the dict — probe: duplicating an existing file entry
with a benign hunk stays green, with the earlier hunks silently dropped from
every downstream check. `---`/`+++` path agreement, rename/copy headers, mode
changes, and binary patches are likewise unmodelled; `new_start` is parsed and
never checked against the hunks before it, so a patch whose new-side offsets
are wrong (but counts right) passes — `patched_file` ignores `new_start` too.
(Tip's `test_files_and_nothing_removed` covers removals only inside the
Vulkan patch, not series-wide.)

## Medium

### M4. Series shape: numbering and order are assumed, not pinned
`series_files` is a sorted glob; `test_headers_and_hunks` requires ≥4 files
and the name regex, but duplicate numbers pass — probe: copying 0001 to
`0001-thimsy-zzz-duplicate.patch` stays green in that test (and would shift
the positional `series_files(name)[1]` "route patch" assumption in
`test_hook_entry_points`/`test_only_a_ready_hook_is_used`, which then checks
whatever patch now sits second, silently). Gaps in numbering, a non-patch
file in the version folder, and provenance content beyond the
`Thimsy-Provenance: ` prefix are unchecked. `series_text`/`[f for f in ...
if part in f.name][0]` picks the first filename containing a substring
(`gles2`, `nano-keyboard`, …) with no uniqueness check.

### M5. Environment contract is one file, one spelling, shrinkable in pairs
`test_environment_documented` reads `SDL_getenv("…")` in SDL3's initial glue
only and compares against the header's documented list. Env reads in the
SDL2-only part above the Common line, in the OSK/core/blit/plane files, via
plain `getenv`, or added to the glue by a later patch (M1) are outside the
scan. The equality is symmetric, so deleting a read and its doc line together
stays green — probe: removing `THIMSY_SDL_GATE_AUDIO` from both sides passed;
only `THIMSY_PANEL_ROTATION` and `THIMSY_OUTPUT` are individually pinned, so
the other documented switches can vanish as a pair.

### M6. Recipe checks are substring presence in `.mk`/`Config.in` text
Probe: appending `THIMSY_SDL3_CONF_OPTS += -DSDL_X11=ON -DSDL_OPENGL=ON` to
`thimsy-sdl3.mk` leaves `test_build_options` green — options in comments,
inside conditionals, or overridden later all read the same. `select`/`depends`
lines are matched anywhere in `Config.in`, not inside the package's own config
block; the top-level `Config.in` source line is a substring. `test_hashes`
checks only the *shape* of the pins: probe, zeroing every sha256 in
`thimsy-sdl3.hash` stays green (nothing here can verify against the tarball,
but the test's name and docstring claim "pinned" where only "present and
64-hex" is established; a transposed hash from a version bump is exactly the
failure this shape cannot catch). Version strings in the `.mk` are
`assertIn`, so a later reassignment wins silently.

### M7. Fragment/no-Buildroot-SDL2 scan has one-level and one-line blind spots
`test_every_tier_and_no_buildroot_sdl2` scans `package/*/Config.in` and
`package/*/*.mk` (one level), `configs/**/*.fragment` plus top-level
`*_defconfig` only, and dependency lines containing `_DEPENDENCIES` and `=`
on the same line. Probe: a package whose `_DEPENDENCIES` list continues onto
the next line with `sdl2` there stays green. The merged-tier check asserts
`BR2_PACKAGE_THIMSY_SDL2=y` per tier but not SDL3 or the REAL implementation
in the merged result (those are fragment-text lines only), and `seen > 0`
accepts a tier discovery that finds a single tier.

### M8. Behavioural pins are presence/order in text, not reachability
Instances, each probe- or construction-verified: the GLES2 viewport call
commented out (`/* GLES2_ThimsyViewport(data); */`) stays green — the check
is substring over the whole patch text, context and removed lines included,
arguments unchecked. `test_only_a_ready_hook_is_used` asserts the ready-check
strings exist, not that they precede the first use or guard it.
`test_commit_is_text_then_return` orders two substrings in the pump slice;
branch structure (return key sent on a path that never sends text) is
unmodelled. `test_hook_speaks_nanos_bridge` checks the eight key/file names
appear as substrings in `NanoMenuOverlay.cpp` — direction (read vs write),
the folder they sit in, and the 2.5 s request expiry its docstring cites are
unchecked. The lease test's "no upstream open left outside the #ifdef" counts
`#ifdef SDL_THIMSY` in added lines (== 4); opens in upstream code the patch
never touches are outside the hunk text by construction.

## Low-medium

- No test-count floor: deleting a whole class or method stays green (34 tests
  today; the file's own growth at tip shows how much contract accumulates
  here).
- `test_plane_zpos_is_the_ranges_minimum` pins the exact expression
  `values[0]`, codifying "range values are sorted" without checking it
  anywhere; a kernel/driver returning an unsorted range makes the pin itself
  the bug's alibi.
- `c_function` slices to the first `\n}\n`; a helper with a column-0 closing
  brace inside (macro, nested struct) truncates the "body" every ordering
  assertion then reads. `added_in` in the SDL2 text-input test takes the first
  hunk whose context mentions the needle; ordering across hunks is unpinned.
- `test_versions_match_recipes` forbids loose patches beside the version
  folders but not stray version folders for releases no recipe builds (a
  stale `sdl3/3.4.20/` series would sit unexamined).

## Cleared

Hunk line-count validation itself (counts, bad-tag rejection), the rotation
bit/hook-reader cross-check, connector table order, live-rotation series
application with exact context, common-part equality of the patched glue,
last-three-patches ordering in the keyboard test, hook export inventory with
exactly one reserved name, tier fragment merging through the real defconfig
tree, and the SDL2 text-input flag placement checks.

## Gaps / evidence limits

Suite run from a base extract (`linux/` + `nano/NanoMenuOverlay.cpp`), not
in-tree `tests/run.sh`; no SDL upstream sources, Buildroot build, or device
run — patch applicability against the release tags is taken from the file's
own CU-SDL-PATCH-9 note, as the suite itself does. Mutation probes were
patch/recipe text edits in the extract, restored after each; tip assessed by
diff and helper comparison, not by running the tip suite. Dedupe by prior
report text.
