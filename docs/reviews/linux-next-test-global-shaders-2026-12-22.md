# Adversarial review: `linux/tests/test_global_shaders.py` (632 lines)

Queue base `373eaef6`; byte-identical at linux-next tip `14b93135`
(the only tip delta in the subject tree is a comment line in the two
crop bundles), so all findings stand at tip. Review only — no fixes.

Deduped against earlier PR #160 findings: the Python suite mirroring
the model tables by regex without checking menu indices, clamp
ordering or alias collisions is already filed (GlobalShaderModel.h
review), as is the runner test's hard-coded bundle list not following
a seventh bundle (shade runner test review). Not repeated below
except where this file's own mechanism is the cause.

Run from a base extract: 18 tests, 17 passed, 1 skipped (the GLSL
validator — no glslangValidator on this VM). 21 of 22 mutation probes
against the extract stayed green; the one red was a fixture-label
typo on a row the cover test names explicitly.

## Verdict

The idea is right and better than most text-scanning suites: the crop
and rotation fixtures are checked against a Python reference written
from Android's rules rather than from the C, the same fixtures are
read by `core_test.c`, the bundles are checked against the shared
model instead of a copied parameter list, and the reserved-word list
covers both GLSL ES versions with a self-test that it catches
`active`. It is CI-wired (`tests/run.sh linux`). The weaknesses are
that its own manifest/GLSL parsers are a narrower dialect than the
real ones, several checks are substring-or-count shaped, and the one
test that would actually compile the GLSL is the one that skips.

## Findings

### Medium-high

1. **The GLSL compile test skips everywhere it gates.** `GlslValidator`
   needs `glslangValidator` on PATH; the host-tests workflow installs
   no glslang-tools, the docstring says none is on the Windows host,
   and `tests/run.sh cxx` runs libthimsy-shade's `check`, explicitly
   "not check-gl", so `runner_test.c` does not compile the bundles in
   CI either. The Python-`glslang` branch is dead code that skips even
   when the module is installed ("its API is not wired here"). There
   is no floor or expected-skip assertion, so the skip is silent and
   permanent: every GLSL claim in this suite rests on the structural
   regexes below, and a pass that no GLSL compiler accepts is green
   until it fails on a device. (Skipped here too, same reason.)

2. **The Python manifest parser accepts manifests the real parser
   rejects, and the suite never compares the two.** `Manifest` is a
   third dialect beside `ShadeBundle.h`'s `sb_manifest_parse`:
   duplicate `needs`/`builtin` lines are last-wins/appended here and
   refused there; pass options are stored unvalidated (unknown keys,
   duplicates, `filter=banana` all pass; the C parser refuses each);
   `history 999` and `feedback 99` pass here and exceed the format-1
   limits (16/31) there; trailing tokens after `needs`/`builtin` are
   ignored here and refused there. All probe-verified green,
   including `needs es300` followed by `needs es100` — the exact
   es100 claim `test_manifests_bind_their_type` exists to pin (S2,
   GLES 2 contexts) — and a duplicated `builtin crt-simple` line,
   which makes the bundle unloadable at runtime while this suite
   reports it bound. Conversely `lut`, `fragcoord-last` and the
   format-2 items are unknown items here, so a built-in legitimately
   gaining one fails this suite for the wrong reason.

3. **Pass filter/wrap/scale semantics are unpinned.** Nothing checks
   the `filter=`/`wrap=` values at all: changing CRT Simple's
   `filter=nearest` to `filter=linear` stays green, though the
   manifest's own comment says every read is nearest, as Android's —
   the sampling mode is part of the "exact port" claim the header
   test asserts as text. `pass_sizes.txt` presents only 3 of the 6
   bundles (crt-simple, 4x3-cropped, lcd-shader); lcd3x, 8x7-cropped
   and blur-fill's fixed-scale passes never go through `sizes()`,
   whose scale dialect also lacks the C parser's `original` kind and
   asserts away `@param` factors, so the one bundle whose sizes are
   parameter-driven is the one this reference cannot express.

### Medium

4. **A bound uniform can be "used" by a comment.** `bound_uniforms`
   skips the declared-and-read check for any uniform whose `@name`
   appears anywhere in the raw manifest text, comments included.
   Probe: blur-fill's `scale=viewport:@uResScale` changed to a fixed
   `viewport:0.5` plus a `# @uResScale` comment stays green — the
   Resolution slider then does nothing and no check notices. The
   skip exists for the scale factor, but it is keyed on text
   presence, not on the parsed pass option.

5. **Declared-and-read is counted across the concatenated bundle.**
   The check concatenates every pass's GLSL, so a uniform declared
   in one pass and "read" in another where it is not declared counts
   as used; a read inside `if (false)` counts; a read as a struct
   field or in a dead function counts. Probe: `uSigma`'s real reads
   in blur_h/blur_v replaced with a constant and a dead, undeclared
   read added to composite.glsl stays green — that bundle does not
   compile, and the sigma slider is dead. Per-pass, per-stage
   declaration/use is never established (the validator that would
   catch it is finding 1).

6. **The uniform-declaration regex sees one dialect.** Only
   line-anchored `uniform <type> <name>;` is recognised, so
   `uniform float a, b;`, `uniform highp float x;`, arrays,
   `layout(...) uniform`, and a second declaration on one line all
   escape the "runner sets it" check entirely (probe-verified with
   never-set uniforms in the first two forms). What is recognised is
   barely typed: only params (float) and Original/Source
   (sampler2D) have their type checked, so `uniform sampler2D uDst;`
   stays green. The indexed families are half-checked:
   `PassFeedbackSize99` and `OriginalHistorySize99` declarations
   stay green (no feedback/history bound is applied to the `Size`
   forms, and the runner's classifier refuses indices past the pass
   count / history cap, leaving them unset), and `PassFeedback`
   indices are checked against the manifest list but that list
   itself is never range-checked (finding 2).

7. **Portability checks are a denylist with holes the compiler would
   have covered.** Reserved words are checked per line with
   preprocessor lines skipped whole, so `#define TS_SAMPLE sample`
   stays green while expanding to a reserved word in ES 3.00.
   `while` loops are unchecked (only `for` is held to Appendix A's
   form); `texture2DProj`/`textureCube`/`gl_FragData`-style
   non-portable names are not in the ban list (the `gl_` check does
   catch the last of those); the in/out-qualifier regex only matches
   a lone line-anchored declarator. `sections()` requires the exact
   `#if defined(VERTEX)` / `#elif defined(FRAGMENT)` spelling and
   the uniform check reads only inside those sections, so a uniform
   declared outside the conditional — compiled into both stages by
   the runner — is never checked against the runner's table.

8. **The preamble reconstruction is pinned by needles, not compared.**
   `preamble()` restates the runner's preamble for the validator;
   `test_preamble_matches_the_runner` asserts eight substrings.
   Changing the runner's fragment precision (probe: highp to
   mediump in the ES 3.00 preamble) stays green, as would changes
   to `TS_ATTR`/`TS_VARY` values, the `#line` directive, or the
   310 preamble (defined here, never validated — the validator only
   runs 100/300). When a validator is present it therefore compiles
   against this file's memory of the preamble, not the runner's.

9. **Fixture floors and labels let rows rot.** Crop rows are floored
   at 12 proj / 6 unif against 14/7 present: deleting two proj rows
   and one unif row stays green (probe). Rotation rows have no floor
   at all beyond one per kind — reducing the fixture to five rows,
   one per kind, stays green, dropping the 180/270 corners and the
   y_up variants the convention depends on. Panel rows likewise need
   only one `env` and one `panel`. The crop parser treats any
   unknown kind as `unif`, any unknown crop as 4x3 and any unknown
   size as `android`, so a label typo (`unfi`, `andriod`) silently
   reinterprets the row instead of failing (probe-verified on rows
   the cover test does not name). `_close`'s 1e-3 relative tolerance
   is ~1.6 px on a 1600-wide expectation. `test_rotations_round_trip`
   passes the same 640x480 logical size for all four rotations, so
   it proves `p2l` inverts `l2p` but nothing about the convention.

10. **Hand lists gate the checks.** `GAMMAOS_PORTS` decides which
    bundles get bound-uniform, licence and commit checks and which
    are expected to bind their type; a seventh built-in added to the
    model and `BUNDLES` but not to `GAMMAOS_PORTS` would skip all
    three, and `test_manifests_bind_their_type` would expect it to
    have no `builtin` line even if the model gave it parameters
    (the crop types are already handled by this exception rather
    than by `bound_uniforms` being empty). `BUNDLES` itself is
    checked against the model and the directory listing, which is
    the right shape — `GAMMAOS_PORTS` has no such anchor.

### Low-medium

11. **Bundle contents are not inventoried.** Only manifest-named
    passes are read; an extra stale `.glsl` in a bundle directory
    (probe: garbage file) stays green and ships with the packaging
    glob. The header test's `pass %d of \d+` does not check the
    total against the manifest's pass count (`pass 0 of 99` green),
    and "exact port" is asserted as header text only — nothing ties
    the GLSL body to the named Android source beyond the commit
    string's presence.

12. **Wiring checks are set-equality over regex extractions.** The
    export/dlsym equality holds if a non-listed interposer is deleted
    from both files (only twelve names are pinned); the header check
    is `name + "("` as a substring, comments included. The Makefile
    check compares listed names to on-disk `.c` files as sets, so
    duplicate listings, conditional exclusion in the Makefile, and
    non-`.c` sources are invisible; the variable regex reads one
    line, so a continued list would fail for shape, not content.
    No test-count floor anywhere in the file: deleting a whole test
    method is green.

## Cleared

- The fixture-vs-reference design itself: numbers derived from
  Android's rules, the same tables read by the C core tests, and the
  cover test naming the review cases (8:7 unif row, just-outside-5%
  picture, output rule on a non-square display).
- Bundle-vs-model agreement: one bundle per non-custom type, named
  as the type, directory listing compared, no param lines listed by
  built-ins, es100 asserted per bundle.
- The reserved-word list's coverage of both ES versions, the `__`
  and `gl_` rules, and the self-test that the check catches
  `active`.
- Pass-output ordering (`PassOutput<n>` only from earlier passes)
  and the Original-sampling rotation-uniform requirement, as far as
  the regexes see.
- Model-table regexes are more robust than they look: a wrapped
  `GS_PARAM` row still parses (`\s` crosses the newline), and a
  dropped switch/param row would surface in the uniforms test
  because the GLSL declaration would match neither params nor the
  runner table.

## Evidence limits

Base-extract run only (18 tests, 1 skipped); no GLSL validator, no
device or llvmpipe compile, so GLSL-compile claims are by
construction from the regexes and the runner's classifier. CI
behaviour read from `host-tests.yml` and `tests/run.sh` at base, not
observed on a runner. Mutation probes were named edits against the
extract, restored by recopying; not exhaustive. Tip delta checked
by diff; the suite was not re-run at tip.
