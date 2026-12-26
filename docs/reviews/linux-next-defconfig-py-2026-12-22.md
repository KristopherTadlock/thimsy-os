# Adversarial review: `linux/tools/defconfig.py`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (977 lines). The file is byte-identical
at current linux-next `b9d9665c` and on PR #164 (`af0ddc04`), so every
finding stands at tip and survives #164.

Deduped against the `test_defconfig.py` review (Kconfig never resolved
in CI, deletable lint branches, `--info` returning 0 with merge errors,
verify-config `=m`/quoting edges, orphan-glob mismatch, legacy-and-current
symbols, `# tiers:` after a setting) and the main adversarial review
(release guard narrower than the dev surface): cited there, not
re-raised. What follows is the tool's own behaviour.

Evidence: static review plus host probes importing the base file against
scratch trees (duplicate refs, tiers lines, release `=m`, pending
lifecycle, `--buildroot` on a bad fragment, SDK check, malformed
targets.json, nested/duplicate Config.in definitions, adbd provenance,
mode precedence). No Buildroot tree, no image build.

## Verdict

The merge core is genuinely careful — override discipline with exact
locations, same-value dedupe, strict fragment grammar, release policy
applied to the build-time merge, pending-path lifecycle. The weaknesses
are at the edges the core assumes away: identity is a display label,
several "must" checks pass when both sides are absent or the value is
`=m`, `targets.json` is trusted structurally, and error paths crash
with tracebacks instead of the documented exit codes.

## Medium-high

### 1. Render identity is the label string: duplicate refs and label collisions duplicate every line

`merge` appends the label once per ref (`:252-290`) and `render`
(`:325-355`) emits, for each label in `m.labels`, every setting whose
label equals it. Listing the same fragment twice in a target
(`"fragments": ["base", "base"]`) merges cleanly (same values dedupe)
and renders each setting **twice** (probe-verified), with no error from
merge or lint — `--check` then certifies the doubled defconfig as
correct because it compares against the same render. Two different
files whose labels collide do worse: refs `x` and
`fragments/x.fragment` (different paths, same label
`fragments/x.fragment`) render both files' settings under both
headings, duplicated and misattributed (probe-verified). The same
label+symbol keying drives override-used tracking in `lint`
(`:611+`), so an override in one file can be credited to the other.
Nothing validates that a target's fragment list is duplicate-free or
that labels are unique. Fix direction: key settings by ref (or
canonical path), render by ref, and error on a repeated ref.

### 2. `# tiers:` with no tokens silently disables a feature everywhere; a second line is ignored

`feature_tiers` (`:209-220`) returns `[]` for a bare `# tiers:` line,
and `features_for` treats only `None` as "every tier", so the fragment
applies to **no** target. Lint validates each token against known
tokens — an empty list has none to reject — so a typo'd or emptied
tiers line removes a feature from every image with `--check` green
(probe-verified). A second `# tiers:` line before the first setting is
never read: `# tiers: a` followed by `# tiers: nosuch` lints clean and
the unknown token is invisible (probe-verified). Relatedly,
`tier_tokens` (`:222-231`) recognises dev/release only as bare refs,
while `release_problems` also catches `dev.fragment` by path — a target
listing `configs/fragments/dev.fragment` by path is a dev target for
the release check but matches no `dev` tiers token, so dev-only
features silently skip it (probe-verified).

### 3. Release policy checks `=y` only: adbd/adb/getty/flavour-dev as `=m` pass

`release_problems` (`:568-608`) flags `BR2_PACKAGE_ANDROID_TOOLS_ADBD`,
`..._ADB`, `BR2_TARGET_GENERIC_GETTY` and `BR2_THIMSY_FLAVOUR_DEV`
only via `is_y`. The fragment grammar (`VALUE_RE`, `:479+`) accepts
`=m` for any symbol, and a probe release target with all four set to
`=m` produces **zero** problems. For adbd/adb `=m` is a real Buildroot
value (module/package built into the image), so the I37 policy can be
defeated by a value the tool itself accepts and `--verify-config`
would confirm as kept. (Distinct from the test review's left-out-cores
`=m` finding, which was about the suite's assertions; this is the
policy function itself.) The same shape recurs in the SDK check
(finding 5) and the Bluetooth-pack ban, which is the mirror image: it
fires on symbol name regardless of value, so
`# BR2_PACKAGE_DBUS is not set` in a features fragment is an error
even though it selects nothing (probe-verified).

### 4. `targets.json` is trusted structurally; malformed shapes crash or silently reinterpret

`Target.__init__` (`:136-145`) does `bool(spec.get("publish"))`, so
`"publish": "false"` is **true** (probe-verified); `list(spec.get(
"fragments", []))` turns a string `"base"` into fragments
`['b','a','s','e']`; a non-dict `targets` or spec raises
`AttributeError`, which `main` (`:828+`) does not catch (only
`OSError, ValueError, KeyError` around `Tree`), so the documented
exit-code contract (0/1/2) becomes a traceback. Duplicate JSON keys
silently last-win: a targets.json naming target `a` twice keeps only
the second definition (probe-verified) — a merge-conflict artefact in
the one file that defines publishability would silently drop a target.
A `kind` typo (`"Tier"`) is caught by lint, but `--build`/`--info`/
`--list` never lint: `features_for` returns no features for a non-`tier`
kind and `--build` emits a featureless defconfig with no error
(probe-verified; `build.sh` runs `--check` first, which bounds this in
the normal path, but the tool's own modes disagree). Fragment refs and
target names are joined into paths unchecked (`fragment_path`,
`defconfig_path`): a ref with `../` or an absolute path, or a target
name containing `/`, reads/writes outside `linux/configs` — the
`ext_paths` lint checks `..` in values, but refs themselves are never
checked.

### 5. Checks that pass when both sides are absent; provenance by first writer

- **SDK versions.** The hw/tier GCC and kernel-headers comparison
  (`lint`, `:611+`) errors only when the two extracted versions
  differ; when **neither** side states one, `None == None` passes
  (probe-verified) despite the docstring's "states the versions of
  its SDK tier's toolchain". `y_symbol` also returns the first `=y`
  match in dict order, so a second, conflicting GCC version symbol
  is invisible.
- **adbd provenance.** Same-value settings keep the first writer's
  label (`merge`, `:252-290`). adbd `=y` in `base.fragment` and again
  in `features/adbd.fragment` is flagged (label is base); the reverse
  order passes even though base also selects it (both probe-verified).
  The OQ-ADB exception is thus order-dependent on a dedupe detail,
  not on where adbd is actually selected.
- **Pending fragment that now exists.** `lint` records a pending ref
  in `used_paths` only when the file is missing; once created, the
  pending entry is reported as "which no fragment or target names"
  (probe-verified) instead of the "exists now; drop it" note the
  ext-path arm produces — the lifecycle message points the wrong way
  at exactly the moment someone lands the file.

## Medium

- **`--buildroot` crashes on a bad fragment.** `buildroot_problems`
  (`:745+`) calls `tree.parse(ref)` without catching `FragmentError`;
  in `main`, lint has already reported the parse error, then
  `--buildroot` raises it as a traceback (probe-verified). Invalid
  UTF-8 in any fragment likewise escapes `merge` as
  `UnicodeDecodeError` (probe-verified); `read_lines` (`:470`) is
  unguarded everywhere.
- **Symbol ownership is rglob-deep and duplicate-blind.**
  `external_symbols` (`:410-423`) collects `config` lines from every
  `Config.in` under `package/` and `gpl/package/`, sourced or not: a
  definition in an unsourced nested `package/orphan/sub/Config.in`
  satisfies the fragment check although Buildroot never sees it
  (probe-verified). Duplicate definitions of one symbol silently
  last-win in the dict. Conversely `Config.in.host` (and any
  `Config.in.*`) definitions are missed entirely, so a symbol defined
  there is reported undefined (probe-verified) — while
  `buildroot_problems` walks the broader `Config*.in*` pattern, so
  the two sides disagree on what a Config.in file is.
  `config_references` (`:425+`) counts a `config BR2_FOO "prompt"`
  line's own symbol as a reference (`CONFIG_RE` requires end-of-line),
  and a conditional `source` inside `if BR2_NEVER … endif` counts as
  sourced in `lint` (probe-verified).
- **Orphan fragments below the top level are never linted.**
  `all_fragment_refs` (`:187-196`) collects target refs, top-level
  `configs/fragments/*.fragment`, and features; a malformed
  `configs/fragments/sub/bad.fragment` is invisible to `--check`
  (probe-verified) until someone references it.
- **Mode precedence silently writes.** `--out` without `--build`, or
  `--publish` without `--list`, falls through to the default write
  mode and rewrites defconfigs (probe-verified: `--out /tmp/nope`
  wrote `configs/a_defconfig` and `package/Config.in`, rc 0).
  `--list`/`--info`/`--build` similarly ignore `--check`/`--buildroot`
  and positional targets. Writes are per-file, non-atomic, and happen
  before lint runs: a lint or release failure still leaves freshly
  written defconfigs on disk, and a crash mid-write truncates the
  committed file. Write mode also follows symlinks at the defconfig
  and `package/Config.in` paths.
- **Release getty check is inittab-only.** The overlay scan reads
  `etc/inittab` for the substring `getty`; an init script exec'ing
  `/sbin/getty` in the same overlay passes (probe-verified), as would
  a systemd unit. The `-dev` overlay suffix check is the only other
  overlay arm.
- **`verify_config` ignores malformed lines.** `read_config` skips
  anything not matching `SET_RE`/`UNSET_RE`, so `BR2_X = y` (spaces)
  in the defconfig is silently not verified (probe-verified); a
  wanted `=n` against an unset `.config` is reported as dropped
  although they are equivalent. (Quoting/`=m` edges already raised in
  the test review.)
- **`expand_kernel_dirs` tokenises naively.** `value.strip('"')`
  plus whitespace split cannot represent a quoted path with spaces;
  a missing/empty `linux.d` drops the token from the emitted value
  (the error is reported and `--build` refuses, but the merge object
  itself no longer names the kernel fragments). Duplicate `linux.d`
  tokens duplicate every fragment. A `../` inside the directory token
  is only caught by the ext-path lint, not by `--build` alone.
- **Generated `package/Config.in` trusts directory names.**
  `render_config_in` (`:380-408`) interpolates package directory
  names into `source "..."` lines unescaped; a name containing a
  quote or newline would inject lines into the generated file.
  `gpl/package` directories are excluded from the render but included
  in `package_dirs`/prefixes, so their symbols count as ours while
  nothing sources them from `package/Config.in`.
- **Info output is space-joined.** `--info` prints fragments,
  features and missing paths space-separated for sh; a fragment ref
  or path containing a space is ambiguous to `build.sh`'s field
  parsing. Feature names in headers/`--info` are basenames only.

## Checked / cleared

Override discipline and error locations; fragment grammar refusals
(trailing whitespace, duplicate symbol, override without reason or
setting, malformed unset lines); same-value dedupe semantics aside
from provenance above; feature-fragment merge order and Bluetooth
ban intent; linux.d expansion order and empty-dir error; release
policy on the build-time merge including the adbd exception's intent;
pending ext-path lifecycle; stale/orphan defconfig detection;
generated Config.in staleness; `verify_config` last-line-wins and
unset-warning direction.

## Refactors, in leverage order

1. Key merge/render/override-tracking by canonical ref or path, not
   label; error on duplicate fragment refs in a target.
2. Validate `targets.json` structurally (types, publish is bool,
   fragments is a list of strings, duplicate keys rejected via
   `object_pairs_hook`, refs/names confined under `linux/`), and make
   every mode run the same validation; unknown flag combinations are
   usage errors (exit 2), never a fall-through write.
3. Release/SDK/BT checks on value semantics: adbd/adb/getty/dev
   flagged for any selecting value (`y` or `m`), BT ban only when
   selecting, SDK check requires both versions present and unique.
4. `# tiers:` must name at least one known token; a second tiers
   line is an error; dev/release flavour recognised the same way in
   `tier_tokens` and `release_problems`.
5. Catch `FragmentError`/`UnicodeDecodeError` at every parse site
   (`buildroot_problems` included) and report with file:line under
   the documented exit codes; write outputs atomically (temp +
   rename) after lint passes.
6. Symbol ownership from sourced files only, duplicate definitions
   an error, `Config.in.*` handled consistently on both sides.

## Gaps

Static review plus scratch-tree probes at base; no Buildroot tree
(`--buildroot` symbol checks read, not run against the pinned tree),
no image build, no device. Whether `=m` adbd/getty values survive
Buildroot's Kconfig for these symbols was not verified against the
pinned tree — the finding is that the policy function accepts them.
Dedupe by prior report text.
