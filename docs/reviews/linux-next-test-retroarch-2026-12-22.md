# Adversarial review: `linux/tests/test_retroarch.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (463 lines, 25 tests). At linux-next
tip `3f3bc53d` the file is 824 lines: patches 0007–0009 join the series
with content tests (including one compiling patch 0007's lines), the
hash files are filled in, and the slang flag pin follows the recipe's
`--enable-glslang` removal. The findings below are checked against that
delta and stand at tip unless noted; the hash finding's base shape
(comment-only hash file) is fixed at tip, its assertion shape is not.

Deduped against PR #160: the `test_hotkey_profiles.py` review filed the
sharp-bilinear once-rules' identity gaps on the profile side; the
`lint_packages.py` review filed hash-file exemption/pending shapes in
the linter; the `test_global_shaders.py` review filed the GLSL
validator skipping where it gates; the `NanoRaConfig.cpp` review filed
the config writer. This review is the RetroArch test file itself: what
it pins about the patch series, the two recipes, the presets and the
shader ports, and what can change underneath it.

Evidence: 25/25 passed from a base extract; a combined run of twelve
disjoint subject mutations (listed in the findings) also passed 25/25.
`parse_patch` and `preset` shapes probe-verified against the extract.
The suite runs in CI (`tests/run.sh linux` in host-tests.yml), so
these are gate holes, not dead tests.

## Architecture verdict

The centre is exact where it names things: the top-level patch series
is an exact set with licence/provenance/decision headers, the
connector table is compared whole against the kernel's list, the
installed preset names are an exact set tied to the folder's contents,
the alias presets are dict-equal, the slang flags are pinned on and
off, and the GLSL/slang texel model is a real second working. The
weaknesses are identity and reachability: patch *content* is pinned by
a few substrings (one patch not at all), recipe text is counted
whether or not it is reached or later overridden, versions and hashes
are shapes rather than the pinned values, and the shader model is
tied to the files by lines that omit the geometry itself.

## Medium-high

### 1. Patch content is a few substrings; the lease patch has none

`added()` joins a patch's `+` lines and the content tests look for
single strings in it (`test_retroarch.py:135-176`): the link line, the
rotation sum, the connector table plus `getenv`, the shader-folder
check, four lines of the rotation command. Patch 0005 — the Dual
Screen lease, `drm_thimsy_open_card` and its two call sites — has no
content test at all; only its file list, headers and hunk arithmetic
are held. In the combined mutation run, replacing
`open_card(path, flags)` with `open(path, flags)` in 0005 (the lease
never taken, Dual Screen's game opening the whole card) and inverting
0003's connected check (`==` to `!= DRM_MODE_CONNECTED`) and its
end-of-name check both stayed green. The same shape covers the rest:
0003's id comparison, modes check, fallback and connector freeing,
0006's argument parsing (`THIMSY_ROTATION 3junk` and
`THIMSY_ROTATION3` are accepted by the patch as written — `end` is
never checked for trailing text, and the 15-char `strncmp` needs no
space — while the test's stage-verb check is a regex applied to the
literal `"THIMSY_ROTATION 3"` in the test itself, not to thimsy-stage),
and 0004's `#ifdef ASSETS_DIR` (nothing ties `ASSETS_DIR` to
`/usr/share/retroarch`, the value the recipe and assets tests assume
separately). A pinned string in a comment or under `#if 0` satisfies
every one of these. A patch in a version subfolder
(`gpl/patches/retroarch/1.22.2/0010-*.patch`, which Buildroot's
global-patch-dir lookup also reads) is invisible to the top-level
`*.patch` glob; adding one stayed green.

### 2. Recipe text is presence, not reachability or final value

Nothing checks that the preset install defines are *called*:
`test_recipe_installs_both_halves` orders the shader-set and
sharp-bilinear calls inside `RETROARCH_INSTALL_TARGET_CMDS` but never
asserts `$(RETROARCH_INSTALL_THIMSY_PRESETS)` or
`$(RETROARCH_INSTALL_THIMSY_SLANG_PRESETS)` appears there, and
`installed_presets()` collects names from every `for f in …; do` loop
in the file, called or not. Deleting both call lines, and separately
moving the GLSL presets' destination from
`$(RETROARCH_SHADER_DIR)/shaders_glsl/$$f` to `/tmp/$$f`, stayed
green — the names are exact, where they land and whether they land
are not. The same presence shape runs through the file:
`RETROARCH_POST_BUILD_HOOKS += RETROARCH_CHECK_HOOK_FIRST` commented
out still satisfies `assertIn`, as do the stdin hook registrations,
the `select`/`depends` lines in `Config.in`, and
`--enable-networking` anywhere in the `.mk` (it is not read through
`var()`). And `var()` returns the *first* assignment, while make
takes the last `=` and every `+=`: appending
`RETROARCH_SHADER_DIR = /tmp/shaders` and
`RETROARCH_CONF_OPTS += --disable-networking --prefix=/opt` after the
`$(eval …)` stayed green. The slang option's `default y` in
`Config.in` is never read; flipping it to `default n` (no glcore, no
slang set, no `.slangp` presets by default) stayed green.

### 3. Versions and hashes are shapes, not the pinned values

`RETROARCH_VERSION` is never asserted. The patches' provenance says
"against RetroArch v1.22.2", the core-info archive and the assets
choice are derived from that version, and the shader pins are "the
set the 1.22.2 release was made with" — but bumping the recipe to
1.23.0 stayed green, as did `RETROARCH_ASSETS_VERSION` 1.22.0 to
1.22.99 (the pin is `1\.22\.\d+`). The shader-set versions are any 40
hex digits, and their presence in `retroarch.hash` is a substring
search: at base that file is entirely comments with `<hash>`
placeholders, and the version strings appear in the commented TODO
lines, so the assertion passes over a hash file that hashes nothing.
At tip the hashes are real, but the assertion still cannot tell a
`sha256` line for the right file from the version string in a
comment, nor a changed hash value. The assets package's version,
site, licence and hash file are likewise shape/substring only, and
its directory list is checked by exclusion of exact names: adding
`src2 wallpapers2 xmb2` to `RETROARCH_ASSETS_DIRS` stayed green.

### 4. The shader model is tied to the files by lines that omit the geometry

`GlslPortMatchesSlang` restates the sampling in Python and pins it to
the shader text with five lines (`test_retroarch.py:440-455`): `pos`,
`t`, `uv`, `scale`, `f`. The lines that decide the picture — `fit`
(the 4:3 / 8:7 area), `proj = fit * (10.0 / 9.0)` (the crop), the
black-border condition, and the `src`/`outSize` assignments — are not
among them, in either dialect. Changing the GLSL 4:3 fit to 16:9 and
the slang projection factor from 10/9 to 1.0 in the combined run
stayed green: the two ports then disagree with each other and with
the model, and no test notices. The model comparison itself is
nearly algebraic identity — `glsl_texel`'s texture size cancels
exactly (`pos` is the output pixel by construction), so the
"frames inside larger textures" claim rests on the `uv` line pin, not
on the cases; the four cases at four points each never present
`src == tex`, a rotated frame, or a border crossing at a texel edge
beyond the corner point. `test_glsl_ports` similarly pins uniform
placement and `/ TextureSize` presence, not the vertex stage's
`TEX0` assignment the model assumes.

## Medium

### 5. `parse_patch` is one dialect, and silent past the hunk counts

Probe-verified: lines after a hunk's declared counts are satisfied
are skipped by the outer scan, so extra `+` lines or garbage between
files parse clean; overlapping hunks (starts 10 then 11 over the same
lines) parse clean, since only `new_start == old_start + delta` is
checked, never monotonicity. In the other direction it is stricter
than unified diff: a new-file patch (`--- /dev/null`), a rename, a
hunk with an omitted count (`@@ -1 +1 @@`), and a
`\ No newline at end of file` marker all raise `AssertionError` — so
the first legitimate patch of any of those shapes fails this suite
with a parser message, not a series message. The diffstat and `index`
lines are never checked against the hunks, and context lines are
counted (equal lead/trail, at least 2) but never applied: whether a
patch applies to RetroArch 1.22.2 is, as the docstring says, held
nowhere here — patch 0006's provenance notes it was "not yet applied
to a checkout", and nothing in the suite would notice its context
being wrong.

### 6. The connector census is two names, one spelling, one folder shape

`test_every_device_output_parses` globs `linux/board/*/devices/*.json`
— three files at base, of which two name an external connector, both
`HDMI-A-1` — and asserts the list is non-empty. Deleting either
device, or every future board whose device.json lives at another
depth, is invisible; the catalog-generated device descriptions and
the names the session actually publishes from sysfs are not read.
The regex accepts any digit count: adding
`DP-99999999999999999999` as an external connector stayed green,
while patch 0003's `strtoul` saturates and can never match it, so
the game would fall back to the monitor index with only a log line.
Internal connectors (the panel's `DSI-1`/`eDP-1`) are never
presented, since only `outputs.external` is read. The kernel name
list itself is a hand copy in the test, exact against the patch —
both copies can drift from the kernel together, which is the one
direction this test cannot see.

### 7. Preset parsing is last-wins and ignores the rest of the file

`preset()` keeps the last duplicate key, drops unknown keys, and
strips all leading/trailing quote characters. Prepending
`shaders = 2` and a bogus key to a Cropped preset stayed green;
which copy RetroArch's own parser takes is never presented.
`shader0` is joined to the preset folder without a containment
check, so an absolute path discards the folder
(`PRESETS / "/etc/passwd.glsl"` is that path) and `../` walks out —
only `is_file` and the suffix are held. The sharp-bilinear
`.slangp` is checked for existence in the Android script's list but
its contents are never parsed (only the `.glslp` half is), and the
overlay-rules test pins the `requires.file` path and the reference
template but not `requires.contains`, the rules' modes, or the
values they write (the profile-side shapes are the
`test_hotkey_profiles.py` review's; the recipe-side join is here).

### 8. No count or name floor

25 tests, none pinned by name or count in this file or, by grep, in
the runner: deleting any single test — the lease-adjacent series
test, the connector census, the texel model — is green at 24. The
suite does run in CI, so a floor is the only thing between a deleted
test and a silent loss of the one gate these patches and recipes
have before a Buildroot build.

## Cleared

- The top-level series set, headers, and hunk arithmetic (counts,
  new-start following, equal context at both ends) are exact for the
  six patches at base; the connector table is whole-list equal, not
  sampled.
- Installed preset names are an exact set, tied both to the recipe
  loops and to `mods/retroarch-shaders`' actual contents; alias
  presets are dict-equal including the shader they name.
- Slang on/off configure flags and the extra-download placement are
  pinned in the right branches; the stdin grep patterns and hook
  names are the recipe's own.
- The texel model is a genuine second working of the sampling, and
  where its pinned lines reach, a change to the sampling maths in
  either file is caught.

## Gaps

Static review plus the base-extract run, combined mutations and
parser probes above; no Buildroot build, no RetroArch source to apply
the patches to, no device run, so patch applicability, Buildroot's
version-subfolder patch lookup, make's late-assignment reach into
the defines, and RetroArch's preset-parser duplicate handling are
assessed from the tree's own comments and the tools' documented
contracts, not observed. Mutation evidence is one combined run of
twelve, not each isolated. Tip assessed by diff; the suite was not
re-run at tip. Extract cleaned up.
