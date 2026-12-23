# Adversarial review: `tools/nano-tree/include_census.py`

Reviewed at base `373eaef6` (749 lines). Tip `b7f38abd` is +12/−13: the DraStic
`SPLIT_DECISIONS`/`NOT_STUBBED` entries go, and `asset_needs` also scans same-folder
helper headers a test includes. PR #164 (`af0ddc04`) has only the DraStic-entry
removals. Every finding below stands at tip and survives #164; the `asset_needs`
one is narrowed there, as noted. Review only; no fixes.

Evidence: full read, the committed `include-census.json` at base (861 files, 379
sources), `test_nano_sources.py`/`test_nano_stubs.py` consumers, and probes of
`scan`, `classify_outside`, `rewrite_sources` and `split_decisions` run against the
base code. Deduped against the nanotree prefs/importer/test_nano_tree reviews
(scanner-counts-comments was raised for prefs.py's scanners; here it is this
file's own `scan`, with different consequences).

## Verdict

The design is right — one census drives the split, the closure and the committed
JSON, unknown hand decisions and undecided Android headers fail loudly — but the
scanner underneath it is a line regex with a conditional stack, and everything
downstream (needs, reach, split, closure, the stub test) inherits its blind
spots silently. The failures are asymmetric in the bad direction: things the
scanner cannot see classify as [core].

## Medium-high

### 1. "Conditional" means invisible, whatever the condition is

`scan` (`:260`) marks an include conditional if it sits inside any `#if`/`#ifdef`
other than a classic first-two-directives include guard, and `needs` (`:390`),
`reach` (`:374`), the split (`:580`) and the unit closure all ignore conditional
includes entirely. Probe-verified: `#if 1`, `#ifdef __linux__` and the `#else`
branch of `#ifdef __ANDROID__` all make `#include <binder/IPC.h>` conditional, so
a [core] file can reach an unstubbed Android header unconditionally on Linux and
still classify [core] — and `test_core_reaches_no_unstubbed_android_header` uses
the same `needs()`, so it passes too. A nano header included under any `#if` is
likewise not traversed, so its needs and its production `.cpp` vanish from the
closure. The guard exception is equally narrow: `#pragma once` before the guard,
`#if !defined(X_H)`, or any `#define` before the guard makes every include in the
header conditional (all probe-verified; no current header combines pragma-once
with a guard — 366 use pragma-once alone — so this half is latent).

### 2. `scan` does not lex, and macro includes do not exist

Includes are a per-line regex (`:238`, `:285`) over raw text. Probe-verified: an
`#include` inside a `/* */` block comment or a raw string literal is counted as a
real, unconditional include — a commented-out Android include puts a file in
[firmware] and demands a `NOT_STUBBED` reason. In the other direction,
`#include FT_FREETYPE_H`, `#include_next` and a line-continued include produce no
`Include` at all. The macro form is live in the tree (5 files, incl.
`NanoMenu.h:95` and `NanoBootArt.cpp`'s `FT_MULTIPLE_MASTERS_H`); freetype is
only counted because those files also include `<ft2build.h>` directly.

### 3. `__has_include` makes a header optional by name, anywhere

`_resolve` (`:368`) classifies an unresolved include `optional` if its name
appears in any `__has_include()` in the file — including in a comment
(probe-verified: `// __has_include(<binder/IPC.h>)` plus an unconditional
`#include <binder/IPC.h>`), and including when the `__has_include` guards a
different include. Optional is not a need class, so the file classifies [core]
with an unguarded Android include. Nothing binds the optional verdict to the
include actually being guarded by that test.

### 4. Classification is basename- and table-shaped, and the tables have holes

`classify_outside` (`:306`) checks siblings first, by basename only: with a
sibling named `string.h` or `Log.h`, `<string.h>`/`<utils/Log.h>` classify
`sibling` (probe-verified), ahead of system/lib/Android. A quoted system header
(`#include "vector"`, `"sys/types.h"`) is `missing` — the system tables are only
consulted for angle includes — and `missing` forces [firmware]. The C++ table
stops before C++20: `<expected>`, `<format>`, `<ranges>`, `<concepts>` are
`unknown`, which also forces [firmware] and pollutes closure needs (the real
census already carries `unknown:libavutil/*` for want of an FFmpeg row). Generic
Android prefixes (`ui/`, `utils/`, `media/`, `system/`, `input/`, `sync/`) claim
any library header under those folders, while real Android prefixes outside the
table (`hardware_legacy/`, `powermanager/`) fall to `unknown` — still [firmware],
but bypassing the `NOT_STUBBED` decision gate that is the point of the android
class. `fpdf_` as a lib prefix matches any `fpdf_*` header.

### 5. `rewrite_sources` can duplicate the generated block, and eats hand lines

The generated part is "the run of non-blank lines after the header" (`:643`).
Probe-verified: a blank line right after `[core]` (an easy hand edit) means the
old generated lines below the blank are kept and the new ones inserted above it;
every later `write` replaces only the first run, so the stale block is permanent
and `sources.txt` lists files twice or in the wrong section until a partition
test complains. Conversely any hand-written path or comment line directly under
a split header, with no blank line, is silently deleted by `write`. Duplicate
section headers are both rewritten (the parse in `_outputs` then rejects the
result, but `rewrite_sources` itself, which the stub test calls, does not).

### 6. Split-decision fragments are validated shallowly, and [core] decisions not at all

`split_decisions` (`:133`) assumes the JSON shape: a list document or list
`decisions` raises `AttributeError`, not `NanoTreeError`, so `main`'s handler
doesn't catch it and the tool tracebacks. Duplicate keys inside one fragment are
last-wins by `json.load`, bypassing the two-fragments-deciding-one-file error the
format exists to enforce (probe-verified). A non-string `reason` is accepted and
only fails later, in a join. A `"census"` fragment cannot un-decide a
`SPLIT_PREFIXES` file (`platform/firmware/` stays [firmware] regardless), which
the format comment does not say. And `Split` never checks a hand decision:
a fragment placing a binder-reaching file in [core]/[drm] is written to
`sources.txt` by `write` and passes `check`; only the stub test's needs scan
catches it afterwards.

## Medium

- **`_dropped` name matching** (`:604`): a firmware definition counts as used if
  its name is called anywhere in shared code (`obj.init()` counts for
  `LibretroRunner::init`), if a constructor's class name merely appears as a word,
  or if a variable's name appears at all — needless [dropped-linux] stubs. The
  other way, a definition used only through a vtable/override, a function
  pointer, or `dlsym` text is never named, gets no stub, and fails the Linux
  link; macro- or template-generated definitions are invisible to
  `dropped_definitions` for the same reason.
- **Unit closure shape** (`:477`): only a same-name `.cpp` is pulled in — a
  production `.c`/`.cc`/`.cxx` (all in `C_FAMILY`) or a differently named
  implementation is missed, and `HEADER_SOURCES`, the escape hatch, is an empty
  dict. A seam header always also pulls the firmware implementation, whether or
  not the test links the seam. `asset_needs` at base reads only the test
  source's string literals: an asset folder named in a helper header (narrowed
  at tip to same-folder reached headers), a macro, or a concatenated literal is
  missed; a folder name appearing as a path component of an unrelated string is
  a false need.
- **Census walk and include dirs** (`:335`, `:341`): `os.walk` does not descend
  symlinked directories, so a symlinked folder's files are absent from
  `all_files`; a gammaos-nano src under one then has no includes, no needs, and
  classifies [core]. The stubs dir is second on every file's include path,
  although the docstring says layer 2 is nano_core's path only, so a stub can
  shadow a real header for files that would never see it. Headers under
  `platform/linux/` are not in `include_dirs` (Android.bp doesn't name them), so
  the census records `missing:Settings.h` ×19, `missing:Capabilities.h` ×18 etc.
  — the committed JSON's needs for Linux-side files are systematically wrong.
- **`write`/`check` mechanics** (`:669`, `:721`): three files written
  sequentially, none atomically; a crash or a stale-check failure mid-write
  leaves the trio inconsistent. `check` reads with strict UTF-8, so a corrupted
  generated file tracebacks instead of reporting stale. `needs()` returns its
  cached dict itself; a caller mutating it poisons later calls.
- **Census JSON fidelity** (`:413`): labels are deduplicated sets — counts and
  line numbers are lost, so a header moving from conditional to unconditional in
  one of several places can leave the JSON unchanged; files whose includes are
  all system headers are omitted entirely, indistinguishable from unscanned.
- `reach` is `pop(0)`-quadratic and `unit_closure` sorts by
  `production.index`; fine at today's size, worth knowing before the tree grows.

## Cleared

Classic include guards, the undecided-Android-header gate for census-placed
files, unknown-decision and two-fragment errors, glob expansion of
`platform/firmware/*.cpp`, [dropped-linux] ⊆ [firmware] with the platform files
excluded, stale detection across all three outputs, and the partition of
gammaos-nano's 152 srcs. The committed census at base has no [core]/[drm] file
with a direct conditional android/missing/unknown/sibling include — finding 1 is
a hole in the gate, not a current misplacement.

## Refactors, in leverage order

1. Lex before scanning (reuse `nanotree/ratchets.py:lex`, as `asset_needs`
   already does) and record the condition expression, evaluating the trivial
   ones (`#if 1`, `__linux__`, `__cplusplus`, guard forms incl. pragma-once and
   `#if !defined`); treat an include in the `#else` of an Android-only condition
   as unconditional-on-Linux. Everything downstream gets more truthful at once.
2. Bind `optional` to the include the `__has_include` actually guards.
3. Classify siblings by full path, consult system tables for quoted includes,
   and add the C++20/23 and FFmpeg rows; make unknown Android-shaped prefixes
   hit the `NOT_STUBBED` gate.
4. Delimit the generated block in `sources.txt` with marker comments instead of
   blank-line shape.
5. Schema-validate fragments (object shapes, string reasons, duplicate keys via
   `object_pairs_hook`) and validate hand [core]/[drm] decisions against
   `needs()` inside `Split`, so `write`/`check` fail where the decision is made.
6. Derive [dropped-linux] from a link/nm artefact rather than name matching, or
   at least require qualified use.

## Gaps

No full census run against a composed nano/ tree (the VM clone's working tree is
not at base); probes were of the pure functions plus the committed JSON.
`resolve_include`/`blueprint_surface` internals are surface.py's, reviewed only
as this file consumes them. Tip and #164 assessed by diff.
