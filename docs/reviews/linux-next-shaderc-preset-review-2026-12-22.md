# Adversarial review: `nano/shaderc/Preset.cpp`

Date: 2026-12-22 · Review #483 · Review only, no fixes
Reviewed at queue base `373eaef6` (367 lines, blob `ef42b240f`).
The file is unchanged at the current linux-next tip `0d1b6b608`
(same blob; `Preset.h`, `SourceFs.h`, `Frontend.cpp` and
`ShadercPragma_test.cpp` also unchanged base-to-tip).
Findings are the base file's and stand at tip. No existing
report or commit for this file on the review branch and no
Review #483 comment on PR #160 (absence-checked; review head
was `cfbcb5296`, the Review #482 commit, worktree clean).

Evidence: full read of the file, `Preset.h`, `SourceFs.h`
(and the `DiskFs`/`Reader` parts of `SourceFs.cpp`),
`Diag.h`, the consumers in `Frontend.cpp` (aliases,
parameters), `Semantics.cpp` (sampler classification),
`Compiler.cpp` (pass/LUT hand-off), `ShadeChainPlan.h`
(scale clamping), docs 2.1/3.3, and
`nano/test/unit/shaderc/ShadercPragma_test.cpp` at base.
Verified on an exact-base extract under
`~/workspace/projects/`: the file compiles clean
(`-std=c++17 -Wall -Wextra -Werror`) and a probe harness
linked against `Preset.cpp` + `SourceFs.cpp` over
`MemoryFs` confirmed the behaviours quoted below (BOM,
embedded NUL, `#reference` spellings, outer-file keys,
namespace collisions, empty paths, scale parsing, warning
flood, wildcard nesting). The extract was cleaned up
afterwards. The shaderc test suite was not run (needs the
CMake/gtest setup; the probe covered this file directly).

Deduped against PR #160: the duplicate-key rule ("a later
line of the same key wins", `:171`) was already filed by
the NanoRaConfig review comment (issuecomment-8005035026)
as diverging from RetroArch's first-wins; it is not
re-filed here. The ShadeCompile/ShadeBundle/chain-plan
reviews already covered bundle validation, cache trust and
pass-size budgeting; findings here are this reader's own
parsing, chain and namespace handling.

## Verdict

The shape is right: one shared front-end reader for the
Linux tool, the host tests and (planned) Android, all file
access through the `Reader` seam with its roots check, the
`#reference` chain depth- and cycle-checked on canonical
paths, pass/texture counts capped at the bundle limits,
aliases and texture ids validated as identifiers and
checked for duplicates within their own kind, absolute
scales whole and bounded before any cast, and errors carry
file:line. The pragma test pins the chain order, depth,
cycle, mixed-format refusal, wildcards and the main pass
options.

The weaknesses are at the reader's edges: keys a
referencing file sets but the root owns are silently
dropped (only `shaders` warns), the alias / LUT /
parameter / reserved-sampler namespaces are never checked
against each other, diagnostics are unbounded, and several
spellings a hand-edited or Windows-written preset plausibly
contains (BOM, `#reference"..."`) misparse into a
misleading "no shaders key" instead of being read or
refused by name.

## Medium

1. **A referencing file's pass and texture keys are
   silently ignored; only `shaders` warns.** Pass options
   are read from `root.keys` (`:247-338`) and the texture
   list from the root (`:341`), while parameter values,
   texture paths/options, `thimsy_target`, `thimsy_builtin`
   and `feedback_pass` come from the merged chain. The one
   guard is the `shaders` warning (`:234-237`). Probed: an
   outer file setting `shader0`, `filter_linear0`,
   `scale_type0` and `textures`/`mask` over a root that
   lacks them compiles with zero warnings, the root's pass
   and no LUTs — the user's override file (the documented
   way to customise a shipped preset, 3.3) appears to work
   and does nothing. RetroArch has the same root-owns-
   passes rule, so this is not a divergence; it is the
   silence. Warn per ignored key class in non-root files
   (as `shaders` already does), at least for `shaderN`,
   `textures` and the per-pass option keys, so a preset
   that cannot take effect says so.

2. **Alias, LUT, parameter and reserved sampler names are
   never checked against each other.** Aliases are deduped
   only among aliases (`:262-269`), LUT ids only among LUTs
   (`:350-352`), and neither against the reserved slang
   names or the preset's own keys. Probed, all accepted
   with no warning: `alias0 = Mask` with a LUT `Mask`
   (in `Semantics.cpp` the alias is classified first, so
   the LUT is unreachable by name and a pass sampling
   `Mask` silently gets pass 0's output); `alias0 =
   Source` (reserved names classify before aliases, so the
   alias is dead and `Source` means the previous pass, not
   this one — same for `Original`, `PassOutput0`, `User0`,
   and the `…Feedback`/`…Size` suffix forms); a LUT id of
   `shader0`, whose path is then taken from the pass key
   itself (probed: LUT `shader0` = the `.slang` file, fed
   to the image decoder); and a LUT id equal to a
   `#pragma parameter` id, whose merged key holds the LUT
   path, so `Frontend.cpp` reads that path as the
   parameter's value and warns it "is not a number" — or,
   if the path happens to parse as a number, silently sets
   it. One namespace check at read time (alias ∩ LUT ∩
   reserved ∩ preset keys; LUT ∩ parameter once the
   pragmas are known, or at least LUT ∩ preset keys here)
   turns four silent misbindings into one clear refusal.

## Medium-low

3. **Diagnostics and chain memory are unbounded within
   the per-file cap.** `parseConf` warns once per
   `#include` line (`:141-143`) and `Diagnostics::warn`
   just appends; probed, 200,000 `#include` lines produce
   200,000 warnings, every one of which `Compiler.cpp`
   copies into the status messages. The disk cap is
   64 MiB per file (`main.cpp` `kMaxSourceBytes`) and the
   chain holds up to 17 files' `ConfFile`s plus the
   `Reader`'s cached texts plus the merged map, so a
   crafted or merely bloated preset tree is bounded only
   by shaderc's `--max-mem`/timeout killing the compile —
   and the status file Nano then reads can carry megabytes
   of identical warnings. Cap warnings (first N, then a
   count), dedupe the `#include` warning per file, and
   consider a total chain-bytes bound well under
   17 × 64 MiB.

4. **BOM and `#reference` spellings misparse into "no
   shaders key".** Probed: a UTF-8 BOM before `shaders`
   makes the first key `"\xEF\xBB\xBFshaders"` and the
   preset fails with `no shaders key`; a BOM before
   `#reference` likewise defeats the comment check.
   `#reference"base.slangp"` (no space) is treated as an
   ordinary comment and also ends at `no shaders key`,
   with no hint the reference was missed; `#reference =
   "base.slangp"` looks for a file literally named
   `= "base.slangp"`. Presets are hand-edited and
   Windows-authored in exactly these ways, and RetroArch
   packs in the wild carry BOMs. Strip a leading BOM in
   `parseConf`, and refuse (or accept) a `#reference`
   line that does not match `#reference <path>` by name
   instead of falling through to the root checks.

5. **Embedded NULs and C-library number parsing.**
   `parseLong`/`parseFloat` pass `v.c_str()` to
   `strtol`/`strtof` and check `*end == '\0'` (`:42-57`),
   so a quoted value with an embedded NUL is accepted at
   its prefix: probed, `shaders = "1\0junk"` reads as 1.
   A NUL in a path value diverges by filesystem: over
   `MemoryFs` it cannot be found, over `DiskFs` the
   `realpath(path.c_str())` truncation resolves the prefix
   file — the test seam and the disk disagree about what
   the preset named, and the shown path in messages
   carries the raw NUL. `strtof` also accepts hex floats
   (probed: `scale0 = 0x1p4` = 16) and is locale-sensitive
   (a comma-decimal `LC_NUMERIC` would refuse every
   `1.5` in every preset; nothing in the tool pins the
   locale), and `strtol` saturation is unchecked
   (`errno` ignored — the range checks happen to catch
   the saturated values today). Reject control characters
   in keys/values at `parseConf`, and parse numbers with
   a locale-independent, whole-string check (the bundle
   code's `sb_float_` is the shared candidate).

## Low

6. **Empty paths resolve to a folder and fail late or
   misleadingly.** Probed: `shader0 =` resolves to the
   preset's own directory and fails as "a .slangp
   preset's passes are .slang files"; `mask =` (empty LUT
   path) is accepted outright, `lut.path` = the preset
   folder, and only fails later when the image is read.
   LUT paths also get no extension or regular-file check
   here at all (finding 2's `shader0` LUT is the same
   hole). Refuse an empty `shaderN`/LUT value by name,
   as `thimsy_builtin` and `#reference` already do.

7. **Scale factors are unbounded except for absolute,
   and an axis factor needs no type of its own.** Probed:
   `scale0 = 3e38` (viewport) and `scale0 = 1e-45`
   (source) are both accepted; the chain plan clamps
   sizes to 1e7 per axis and the budget check downstream
   is what saves the allocation, so the preset silently
   means something other than what it says rather than
   being refused. `scale_type_y0 = viewport` with only
   `scale_x0 = 2` gives X a source-type factor of 2
   (probed) — an axis the author never typed still takes
   a factor. Bound non-absolute factors to a sane range
   (RetroArch's are small rationals) and warn when a
   factor is given for an axis with no type anywhere.

8. **Strictness is inconsistent, and the lenient side is
   silent.** Hard failures: unknown `scale_type`,
   `frame_count_mod` out of range, bad alias. Warn-and-
   default: unknown `wrap_mode` (border), bad booleans,
   bad `feedback_pass`. Silent: `rgb10_framebufferN` in a
   `.glslp` (read only for slang, `:282`; probed, no
   warning), an invalid `filter_linearN` leaving
   `SB_FILTER_UNSPEC` rather than the default the warning
   implies, unterminated quotes accepted (`shader0 =
   "a.slang` probed OK), trailing junk after a value
   ignored, `shaders = +1` accepted, and documented
   ignored keys (`use_simulated_resN`, `hdr_mode`,
   `parameters`) indistinguishable from typos of real keys
   — a misspelled `filter_liner0` or `wrap_mod0` is
   silently nothing. A known-keys table with a warning
   for unrecognised keys that look like pass/preset keys
   would cover most of this at once.

9. **Wildcard substitution re-expands inserted text and
   the fallback discards known replacements.**
   `replaceAll` runs sequentially (`:194-206`), so a
   preset in a folder literally named `$PRESET$` has
   `$PRESET-DIR$` expand to `$PRESET$` and then expand
   again to the preset stem (probed: resolved under
   `p/`, not `$PRESET$/`). And when a path mixes a known
   wildcard with a content one (`$CORE$`), the replaced
   path almost certainly does not exist, so the original
   — known wildcards and all — is used, per the
   documented fallback; that is RetroArch's rule, but
   combined with the header's own "unverified against
   1.22.2's exact values" note and `$PRESET-DIR$` being
   only the leaf folder name where docs 2.1 say "the
   preset's directory", the wildcard surface is the least
   pinned part of the reader and no test covers
   `$PRESET-DIR$`, the rotation spellings or
   `$VIEW-ASPECT-ORIENT$`. Single-pass substitution (no
   re-expansion of inserted text) plus one test per
   wildcard would close it.

10. **Raw values go into diagnostics unsanitised.**
    Unknown wrap modes, aliases, texture ids, reference
    and shader paths are concatenated into warnings and
    errors verbatim (`:83`, `:219`, `:264`, `:352`), and
    `where()` falls back to absolute canonical paths for
    files outside the picked preset's folder. A downloaded
    preset can thus put terminal escapes (or megabytes of
    value, per finding 3) into the status file and
    whatever displays it. Escape control characters when
    quoting a value, as the bundle/manifest writers
    already must.

## Checked / cleared

- `#reference` depth (16 hops OK, 17 refused — pinned by
  test), cycle detection on canonical paths (spelling
  variants of the same file cannot evade it), mixed
  `.slangp`/`.glslp` chains refused, one `#reference` per
  file, empty reference refused.
- Pass count 1..64 and LUT count ≤ 64 enforced before
  use; missing `shaderN` refused by name; pass extension
  must match the preset kind (on the canonical path, so a
  symlink's target decides — consistent with the roots
  check); `.cgp`/`.cg` refused with the documented
  reason.
- Absolute scale: whole, ≤ 65536, checked with the bound
  before the `(long)` cast, so `1e30` cannot overflow it
  (pinned by test); scale without any type warns.
- Merged-chain order: root first, picked file last, so
  the outermost parameter/texture-path/`thimsy_*` value
  wins (pinned by test); texture paths resolve relative
  to the file that set them, not the root.
- Wildcard fallback to the literal path when the replaced
  path does not exist, and content wildcards left alone
  (pinned by test for `$CORE$`); `exists` deliberately
  skips the roots check, but the subsequent `resolve`
  applies it, so a wildcard cannot escape the roots.
- `feedback_pass` validated against the pass count and
  only warned on when invalid, matching its
  recorded-not-used status; `thimsy_target` parsed
  strictly with its origin recorded.

## Refactors, in leverage order

1. Warn on non-root pass/texture keys that will be
   ignored (finding 1), and add the cross-namespace check
   for aliases, LUT ids, reserved names and preset keys
   (finding 2) — both are small, in this file, and turn
   silent misbinding into a named refusal.
2. Cap/dedupe diagnostics and bound total chain size
   (finding 3); strip BOM and name malformed `#reference`
   lines (finding 4).
3. Reject control characters in `parseConf` and move
   number parsing to a locale-independent whole-string
   helper shared with the bundle code (finding 5); refuse
   empty pass/LUT paths by name (finding 6).
4. Bound scale factors, warn on untyped-axis factors and
   unrecognised look-alike keys (findings 7-8);
   single-pass wildcards with a test per spelling
   (finding 9); sanitise quoted values in diagnostics
   (finding 10).

## Gaps

The shaderc gtest suite was read but not run (CMake/gtest
setup; this file was compiled and probed directly on the
exact-base extract instead). RetroArch 1.22.2's exact
behaviour for BOMs, `#reference` spellings, duplicate
keys and wildcard values was not checked against its
source (not in this repo; the header flags the wildcard
values as unverified) — findings 1, 4 and 9 are about
what this reader guarantees and reports, not a claim that
RetroArch does better. Whether Nano's status display caps
or sanitises warning text was not checked, so finding
3/10 impact is stated at the status-file boundary.
Android's planned AOSP build of the same front end does
not exist yet at base, so the shared-core claim is
Linux + host tests today.
