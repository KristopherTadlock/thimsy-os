# Adversarial review: `linux/tools/thimsy-import/thimsy_import/linuxmk.py`

Date: 2026-12-22 · Review #471 · Review only, no fixes
Reviewed at queue base `373eaef6` (373 lines, blob `e71396ae4`,
verified on the laptop review branch at `3627e13c9`).
Byte-identical at linux-next tip `37b9da6ac` (same blob; the tip
delta under `linux/tools/thimsy-import/` and
`linux/tests/thimsy_import/` is kernel-critical fragment data and
its conformance fixture only), so every finding stands at tip.
Evidence: full read of the file, its callers (`cli.py` version /
patch-dirs / guards / extra-firmware / handport, `firmware.py`
function blocks), `options._value`, `guards.py`, the fixture
`package.mk`/`scripts/unpack`, and `test_readers.py` /
`test_guards.py` / `test_firmware.py`. Host probes of the base
module on this VM (each "probe-verified" claim was run, several
checked against bash itself); `LinuxMkTest` re-run from the
extract: 4 tests, OK.
Deduped against PR #160: the `thimsy_import/cli.py` review
(dynamic `linuxmk.version` values emitted unescaped into
Buildroot syntax, cfg80211 decided from the base config — cited,
not re-raised), the `firmware.py` review (`package_var` as a
second weaker reader beside `LinuxMk`), and the `refresh.py`
review (patch-flag coupling; finding 3 below corrects its
assumption that the unpack guard covers a ROCKNIX flag change).
No prior PR #160 report covers `linuxmk.py` itself.

## Verdict

The founding insight is right and is the best thing in the file:
copy what ROCKNIX's bash *does* (the quoted `=~` operand that
never matches), and stop on any `PKG_PATCH_DIRS` shape not
understood rather than guessing. Many unknown shapes do stop:
compound tests, a second top-level case, patch-dirs changes
after the case, unknown variables, command substitution in an
expanded value.

The weakness is that the scanner is line-shaped, not
structure-shaped, in exactly the places where it claims
fidelity. Conditional context around an assignment is invisible
to `patch_dirs`; top-level overrides of the case branch are
invisible to `version` and to the guards; and the guard /
handport discovery that is supposed to catch upstream change
keys on exact substrings (`"FAMILY"`, `CONFIG_CFG80211=y`), so a
new family block written in any other quoting style is neither
guarded, translated, nor reported. The evaluator (`expand`,
`eval_test`) likewise implements a subset of bash and silently
mis-evaluates shapes just outside it instead of stopping.

## Medium-high

1. **Conditional context is invisible: `patch_dirs` applies
   guarded assignments unconditionally, and `version` ignores
   top-level overrides.** `patch_dirs` (`:217-259`) scans every
   non-function line containing `PKG_PATCH_DIRS` and applies
   plain assignments wherever they sit. Probe-verified, each
   between the initial assignment and the case (the after-case
   check at `:255-258` does not fire there):
   - inside `if [ "${TARGET_ARCH}" = "arm" ]; then … fi`:
     `arm-only` is added for every arch;
   - inside a `case ${TARGET_ARCH}` branch: same;
   - inside a function written `function helper { … }`
     (`_FUNC` at `:24` knows only `name() {` at column 0):
     the body is top-level text and `in-function` is added.
   The patch-dirs guard block does hash those lines, so a later
   *change* stops the import — but the recorded semantics are
   wrong from the first import, and `--accept-guards` blesses
   them. The mirror image in `version` (`:194-215`): only case
   branch assignments are read, so a top-level
   `PKG_VERSION="9.9"` / `PKG_URL=…` after the case — which bash
   would apply last — is silently ignored, and neither line is
   in any guard block (probe-verified: version and URL stay at
   the branch values, guard set unchanged). The same
   line-scanner blindness truncates structure elsewhere:
   `_scan` ends the case span at the first line that is exactly
   `esac`, so a nested `case` inside a branch ends the span at
   the inner `esac` and swallows following branches into the
   wrong body (probe-verified); a `}` line inside a heredoc
   closes a function early and its remaining body becomes
   top-level; a closing `} # comment` is instead "function not
   closed". Fail-closed in some shapes, silently wrong in the
   ones above, with nothing distinguishing them.

2. **Guard and handport discovery is exact-substring matching,
   so whole family blocks can be invisible.**
   `family_if_blocks` (`:284-296`) keeps an if/elif segment only
   if its header line contains the literal `"FAMILY"`.
   Probe-verified invisible forms, all ordinary bash:
   `[ "${DEVICE}" = RK3566 ]` (unquoted),
   `[[ "${DEVICE}" == RK* ]]` (glob),
   `[ "${DEVICE}" = 'RK3566' ]` (single quotes), and a one-line
   `if …; then …; fi` (`if_branches` excludes it at `:271`).
   Adding such a block upstream changes no guard hash and
   produces no handport entry (probe-verified: guard set
   byte-identical, `handport` empty) — the exact upstream
   change the guard mechanism exists to stop sails through,
   because a *removed* recorded block is reported but a
   never-discovered one cannot be. `cfg80211_blocks` (`:304-312`)
   has the same shape: `grep -q '^CONFIG_CFG80211=[ym]'` is
   invisible where `=y` is guarded. Two context gaps compound
   it: the recorded block is only the family segment, so
   changing an enclosing outer `if` condition (probe-verified:
   guard set unchanged) or an earlier `elif` arm's condition to
   a glob that now matches the family disables the block in
   bash with no guard diff (`if_branches` records depth;
   `family_if_blocks` discards it at `:288`). And
   `extra_firmware_block` (`:298-302`) returns only the first
   matching `pre_make_target` block while `handport` skips
   *every* such block as "translated by firmware.py"
   (probe-verified: a second `CONFIG_EXTRA_FIRMWARE` block is
   neither translated nor handported, only hash-guarded).

## Medium

3. **`unpack_patch_block` guards the loop header, not the loop.**
   The block ends at the `for …; do` line (`:357-373`), so the
   body — the actual patch invocation, its flags and failure
   handling — is outside the hash. Probe-verified: changing
   `patch -p1 -F0` to `--fuzz=3` in the body leaves the block
   text identical. This matters beyond this file: the
   `refresh.py` review's flag-coupling finding assumed "the cli
   guards hash the unpack block, so a ROCKNIX flag change stops
   the import for review" — for the apply flags in the body, it
   does not, so `refresh.APPLY_FUZZ` can drift from ROCKNIX
   silently in both directions. The anchor is also first-match
   only: the first line that is exactly `PATCH_DIRS_PKG=""`
   anywhere in the file, with everything before it (how
   `PATCH_ARCH` and friends are derived) unguarded, and a
   `;do` header shape scans past the real loop to a later
   `; do` or raises.

4. **Assignment values are truncated at the first quoted word,
   and the dynamic flag is discarded.** `branch_assignments`
   and `patch_dirs` take `options._value(...)` and ignore its
   second return (`:184`, `:237`, `:241`, `:249`). `_value`
   returns only the first quoted segment, so probe-verified:
   `PKG_URL="https://x/"${PKG_VERSION}".tgz"` reads as
   `https://x/`; `PKG_PATCH_DIRS="mainline "${DEVICE} default`
   reads as `["mainline"]`; `PKG_URL="https://x/a.tgz"$(echo hi)`
   reads as the plain URL with the command substitution neither
   expanded nor rejected. Quoting is likewise not carried into
   `expand`: a single-quoted `PKG_URL='https://x/${PKG_VERSION}.tgz'`
   is expanded anyway (bash: literal), and `\${PKG_VERSION}`
   inside double quotes expands to `\7.3.5` (bash: literal
   `${PKG_VERSION}`). The cli review already filed dynamic
   version values reaching Buildroot syntax; the truncation and
   quote-blindness here are the reader-side half it did not
   cover — the imported URL/patch series is wrong before
   emission is even reached, with no stop.

5. **The bash evaluator mis-evaluates shapes just outside its
   subset instead of stopping.** Probe-verified against bash:
   - `expand` (`:63-81`): `glob_to_regex` escapes character
     classes, so `${V//[0-9]/}` on `a1b2` returns `a1b2`
     (bash: `ab`) — a version-munging URL pattern silently
     keeps its digits. The replacement is fed to `re.sub` as a
     Python replacement template: `${V/a/\g<0>x}` yields `ax`
     (bash: literal `\g<0>x`) and `${V/a/\1}` raises `re.error`,
     not `ImportError_`, leaking a traceback past the cli's
     exit-code mapping. `$1`, `$$`, `$?` pass through literally
     into URLs/patch dirs.
   - `eval_test` (`:84-114`): an unquoted variable RHS
     (`[[ "${DEVICE}" == ${OTHER} ]]`) compares against the
     literal text `${OTHER}` and is false where bash is true;
     partial quoting (`== "RK"*`, `=~ ^"RK"3566$`) is false
     where bash is true, because quoting is all-or-nothing at
     `:100`; POSIX classes are false (`=~ ^[[:digit:]]+$`,
     with a `FutureWarning`) where bash is true, while `\d` is
     true where bash ERE is false; `[ "${DEVICE}" =~ H700 ]`
     is accepted where bash errors; an invalid regex raises
     `re.error`, again not `ImportError_`. Each of these flips
     whether a patch directory is in the series, silently.
     The documented shapes (quoted-literal `=~`, unquoted glob
     `==`) are correct and tested; everything adjacent is a
     coin flip the docstring's "stops instead of being guessed
     at" does not describe.

## Low

- `version`'s environment is fixed, not sequential: a branch
  `PKG_NAME="other"` is ignored by `expand` (hardcoded
  `"linux"`), a `PKG_URL` written before `PKG_VERSION` still
  expands with the later version, and referencing any other
  branch variable (`${PKG_SHA256}`) stops as unknown
  (probe-verified). Bash would do the opposite in each case;
  only the last is fail-closed.
- `patch_dirs` append-before-assignment is inconsistent: a
  one-liner `+=` before any assignment stops the import
  (`:234-235`) while a plain `+=` is treated as append-to-empty
  (`:243`); bash appends to empty in both. Fail-closed, but a
  needless stop on a plausible upstream cleanup.
- `handport` classification is first-match substring heuristics
  (`:337-354`): a `post_patch` family block that copies
  generic-dsi *and* does something else is reported as only the
  copy; `PKG_DEPENDS_UNPACK` in `=` or single-quoted form
  reports an empty dependency list. The hash guard still stops
  on change; the operator-facing "does" text can understate
  what needs porting.
- Test coverage is the happy shapes only: `test_readers.py`
  pins the quoted-regex case, three families' patch dirs and
  two URLs against the fixture; `test_guards.py` pins a case
  change, the firmware elif and one unpack-order line. Nothing
  presents a conditional assignment, an unquoted family test, a
  concatenated value, a character-class substitution, or an
  unpack-body change — findings 1–5 all pass the suite as
  committed.

## Checked / cleared

The quoted-`=~` literal semantics and unquoted-glob `==` are
implemented and tested correctly, including the real
`rocknix-joypad` line never matching. First-matching case
branch wins, as in bash. Unknown shapes that do stop:
compound `&&`/`||`/`-o` tests (guard-tested), a second
top-level `case ${DEVICE}`, `PKG_PATCH_DIRS` changes after the
case, a branch line that is not an assignment, `+=` on a
non-patch-dirs branch key, unknown variables and command
substitution in `expand`, unsupported `${…}` operators, and a
missing `PKG_VERSION`/branch. Guard hashes do catch text
changes inside recorded blocks (comment-only changes are
normalised away in `guards.py`, by design), and the
patch-dirs guard includes every top-level patch-dirs line's
text even where finding 1 misreads its context. Nothing here
executes upstream text; the failure mode throughout is a
silently wrong import, not code execution.

## Refactors, in leverage order

1. Track structure, not lines: parse function/case/if nesting
   (including `function name {`, heredocs, nested case) once,
   and make `patch_dirs`/`version` either evaluate an
   assignment in its actual conditional context or stop naming
   it. Read top-level `PKG_*` assignments in file order around
   the case, or stop on any the branch model does not cover.
2. Discover guard/handport blocks by meaning, not substring:
   recognise the family test in its quoting/glob/one-line
   forms (or stop on an unrecognised `DEVICE` test anywhere),
   include enclosing and preceding-arm conditions in the
   hashed block, and do the same for the cfg80211 test.
   Translate or handport every extra-firmware block, not the
   first.
3. Extend `unpack_patch_block` through the loop body (to its
   `done`), so the apply flags `refresh.py` mirrors are
   actually guarded; anchor on the loop, not the first
   `PATCH_DIRS_PKG=""` line.
4. Carry quoting and completeness through `_value`: stop on
   trailing text after the first word (concatenation, command
   substitution) unless it is a comment, honour the dynamic
   flag in `branch_assignments`/`patch_dirs`, and do not expand
   single-quoted or backslash-escaped dollars.
5. Make the evaluator fail closed at its edges: character
   classes in pattern substitution, literal replacement text
   (no `re.sub` template semantics), `re.error` mapped to
   `ImportError_`, and `eval_test` stopping on variable RHS,
   partial quoting, POSIX classes and `[ =~ ]` until they are
   implemented with bash semantics.
6. Add the probe shapes above to `test_readers.py` /
   `test_guards.py` as stop-or-match cases, so the next
   upstream quoting change is a test failure here rather than
   a silent import difference.

## Gaps

Static review plus host probes against this VM's bash and
Python; the real ROCKNIX `package.mk`/`scripts/unpack` beyond
the committed fixture cut-downs were not available, so whether
any finding's shape is live upstream today is unchecked — the
fixture itself contains none of them. `test_guards.py` and the
golden suite were read, not run (extract lacks the full tree);
`LinuxMkTest` was run. Dedupe by prior report text.
