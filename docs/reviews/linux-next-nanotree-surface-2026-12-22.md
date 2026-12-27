# Adversarial review: `tools/nano-tree/nanotree/surface.py`

Review #437. Reviewed at queue base `373eaef6` (403 lines). At linux-next
tip `128b5ee5c` the file differs only in three comment lines (the
drastic-nano wording, lines 13-16 and 97); no code changed, and the
callers/tests below are the tip versions where they differ, so every
finding stands at tip. Callers read: `tools/nano-tree/include_census.py`
(`blueprint_surface`, `module_sources`, `resolve_include`),
`tools/nano-tree/tests/test_android_surface.py`,
`tools/nano-tree/tests/test_nano_ratchets.py` (`seam_users`), and the
dependencies `nanotree/androidbp.py`, `config.py`, `patchfile.py`,
`series.py`. Review only — no fixes. Deduped: the include-census review
explicitly deferred `resolve_include`/`blueprint_surface` internals to
this file; no other prior review covers these functions. Evidence is a
local extract (synthetic probes against the extracted module plus the 9
`SurfaceUnit` tests, all passing) and tip-tree grounding via the relay
(no duplicate header basenames across today's include dirs, no
sub-`Android.bp`, symlinks or gitlinks under `nano/`, macro includes
present, 333 non-merge patch commits and 115 merges in
merge-base..tip). The full `AndroidSurface` integration class was not
run (see Gaps).

## Architecture verdict

The design intent is right and mostly honoured: any string in any
module counts, globs and `exclude_srcs` over-include, context lines in
outside sections count, deleted/dropped/never-committed paths are
compared (`surface_diffs`), and an unannotated commit is flagged even
when an annotated one also touched the path. Where it falls short of
its own "computed generously, because a file missed here reaches the
image unreviewed" contract is resolution and recognition: an include
resolves to the *first* candidate in a global union of every module's
include dirs, several valid include and `Android.bp` forms are not
recognised at all, and exported headers at the nano root are dropped.
None of these bite on today's tree — the include dirs
(`liba52/include`, `nanosvg`, `.`, `test/unit`) share no header
basename, the exported dirs are subdirectories, and the C-family
extensions present are `.cpp`/`.h`/`.c`/`.inc` — so this is a gate
whose holes are latent, waiting for ordinary edits (a second
`config.h`, an `export_include_dirs: ["."]`, a `.s` file) rather than
adversarial ones. The coverage/joins logic is sound in its main lines;
its relief paths have merge and ordering edges. `Repo` is careful
(objects only, `-z` ls-tree, batch cat-file) with two latent API
footguns.

## Medium

1. **Include resolution is first-match against the union of all
   modules' include dirs.** `blueprint_surface` (`:75-111`) flattens
   every module's `*include_dirs` into one ordered list (bp encounter
   order), and `resolve_include` (`:119-132`) returns the first
   candidate that exists. For an angle include — and for outside
   sections, where `including=None` — that is not the including
   module's search order: if a library module appearing earlier in the
   bp contributes dir `a` and the including binary uses dir `b`, and
   both contain `config.h`, the surface gains `a/config.h`, misses
   `b/config.h` (the one actually compiled), and the transitive scan
   then walks the wrong header's includes too. Probe: swapping module
   order in a two-module bp flips which `config.h` is on the surface.
   Quoted includes are fine (including-dir-first is compiler
   semantics); the hole is angle/outside resolution plus the loss of
   per-module dirs. This directly contradicts the generous-computation
   contract: the generous answer is *all* candidates, or per-module
   resolution. `include_census.py:362` and `test_nano_ratchets.py`
   `seam_users` inherit the same first-match choice. Fix seam:
   `resolve_include` returns every existing candidate (callers union),
   or `blueprint_surface` keeps dirs per module and `compute_surface`
   resolves per including file's module.

2. **Exported headers at the nano root, and `export_system_include_dirs`,
   are not added.** The docstring promises "every header under a
   library module's `export_include_dirs`", but `:94` requires
   `key == "export_include_dirs" and d`, and `d` is `""` exactly when
   the exported dir is the root — `export_include_dirs: ["."]` or the
   full prefix path `frameworks/base/cmds/gammaos-nano` both normalise
   to `""` and add nothing (probe: `api.h` at root missed, while the
   subdirectory control case works). `local_include_dirs: ["."]`
   already exists in the real bp (`:446`), so the root form is in
   local idiom. `export_system_include_dirs` (a real Soong property)
   ends in `include_dirs`, so it joins the search list, but the
   `key ==` check means its headers are never named as exported API.
   A library exporting the root is precisely the case where unseen
   consumers may include any root header. Fix seam: treat `d == ""`
   as "all C-family files under nano/" for export keys, and match
   `export_*_include_dirs` rather than the one spelling.

## Low-medium

3. **The include scanner misses valid forms, and non-C-family named
   files are never scanned.** `INCLUDE` (`:29`) requires
   `#include` then a quote/angle on one line with only spaces/tabs
   between tokens. Probes all return no includes for: macro includes
   (`#include MY_HDR` — the form is already in the tree,
   `FT_FREETYPE_H` in `NanoMenu.h:97` and four other files; today it
   names a system header, but a `-DMY_HDR='"x.h"'` cflag would name a
   nano header and the bp string scan would not add it, since the
   string is not a bare path), `#include_next`, `#import`, comments
   between tokens (`# /*c*/ include "x.h"`, `#include /*c*/ "x.h"`),
   backslash-newline continuations, and a form-feed before `#`.
   Separately, the transitive scan (`:162-174`) only reads files
   ending in `C_FAMILY` (`:28`), so a named `.s`, `.ipp`, `.tpp`,
   `.cu`, `.mm`, `.glsl` or extensionless file that `#include`s a
   nano header does not pull it in (probe per extension; `.hxx`/`.inc`
   controls work). Fix seam: widen the regex (comments/continuations
   collapsed before scanning, `include_next`/`import`, macro form
   resolved against bp `-D` strings) and scan every named text file,
   not only `C_FAMILY`.

4. **Several `Android.bp` forms name files the string scan cannot
   see.** `blueprint_surface` adds a string only if it is a glob over
   nano-relative paths or `_norm(s)` is exactly a nano file. Probes
   miss: `cflags: ["-Iinc"]` (the dir never joins the search list, so
   `<h.h>` under it is missed; the real bp has no `-I` today, but
   `cflags` is heavily used), a src spelled with the full AOSP prefix
   (`frameworks/base/cmds/gammaos-nano/main.cpp`), globs spelled
   `./sub/*.cpp` or `sub//*.h` (the glob regex requires the literal
   `./`/`//`), a `genrule` `cmd` naming an input by path, and
   `local_include_dirs: ["../gammaos-nano/inc"]` (dropped by `_norm`,
   though it is this folder). `compute_surface` (`:135-145`) also
   reads only `nano/Android.bp`: a future `nano/sub/Android.bp`
   module's srcs would be invisible (none exists at tip; the only
   `.mk` files are Linux-side). Each is a plausible Soong spelling
   that silently under-includes, against the stated bias. Fix seam:
   normalise `./`/`//`/prefix spellings before matching, parse `-I`
   (and `-include`/`-imacros` joined forms) out of flag strings, and
   either read sub-bp files or assert none exist.

5. **Outside-section references are recognised only in one spelling.**
   `compute_surface` (`:148-161`) scans added/context lines for
   includes resolved with `including=None` and for mentions of the
   exact prefix followed by `[A-Za-z0-9_.+/@-]+`. Probes miss: a
   sibling's `#include "../gammaos-nano/x.h"` or
   `#include "gammaos-nano/x.h"` (the natural spellings from
   `frameworks/base/cmds/other/`), a mention with a trailing sentence
   period (`.../y.cfg.` captures the dot and fails the fileset
   check), a filename containing a space, a `$(NANO)/y.cfg` makefile
   variable mention, and any content line that becomes `+++ ...` in
   the patch (excluded as a header). The prefix-mention control case
   works. Since outside sections are exactly the framework/device
   files most likely to reference Nano relatively, this is the
   weakest of the three recognition paths. Fix seam: resolve outside
   includes against the section's own folder (the section path is
   available in `outside_sections`, currently discarded), strip
   trailing punctuation from mentions, and widen the mention
   character set with a fileset-checked longest-prefix match.

6. **`module_sources` is not "its srcs" in Soong terms.** It
   (`:178-192`) reads only the top-level `srcs` key: arch/target
   nested `srcs` are omitted (the test fixture itself has
   `arch: { arm64: { srcs: ["neon.cpp"] } }`, which
   `blueprint_surface` catches but `module_sources` does not),
   `exclude_srcs` is ignored, literal srcs are not normalised
   (`./main.cpp`, `sub/../x.cpp` returned verbatim), and a duplicate
   module name silently overwrites the earlier module. Consumers:
   `include_census.py:409` `compiled()` (arch-only sources would be
   reported as compiled by nobody) and
   `test_android_surface.py:205,225`, where `srcs <= surface` therefore
   does not cover arch/target srcs. Today's bp has an `arch` block
   with only cflags, so nothing is missed yet. Fix seam: walk nested
   `srcs` like `_strings` does, apply `exclude_srcs`, normalise, and
   reject duplicate names.

7. **The annotation line accepts "no review" and invented steps.**
   `SURFACE_LINE` (`:36`) requires a `[GW]<digit>` step and the word
   `review` somewhere after it on the line. Probes: `android-surface:
   G9 no review was done`, `G99999 invented step (review: none)` and
   `G9- move (review: y)` are all `annotated`. The line is an
   honour-system claim, but it is also the *only* check, and the
   regex is the one place a careless or copy-pasted line could be
   caught; `ANY_SURFACE_LINE` (`:37`) is defined and used nowhere,
   suggesting a malformed-line warning was intended and never wired.
   Fix seam: require `(review:` (the documented shape) and reject
   negations, or validate the step id against the plan's known steps;
   use or delete `ANY_SURFACE_LINE`.

8. **Relief in `surface_joins` can be granted by the wrong commit.**
   `surface_commits` (`:373-390`) lists non-merge patch commits via
   `git log --no-merges --reverse` with no `--topo-order`, so list
   order is reverse-chronological, not parent-before-child; and merge
   commits are absent entirely. `surface_joins` (`:245-276`) then
   relieves a missing path when the first listed commit after its
   last change whose tree has it on the surface is annotated. Probe:
   a path that joined in an (excluded) merge, followed by an
   unrelated annotated commit, is fully relieved — the actual joiner
   was never checked. There are 115 merges in merge-base..tip at tip,
   so join-via-merge is not exotic. Relatedly, relief for an
   unannotated change is judged on the commit's *after* tree, and
   `surface_diffs` (`:216-228`) counts only HEAD-surface or
   gone-from-nano paths: a path changed while on the surface and
   later removed from it (still in nano/, off HEAD's surface) drops
   out of the diff set entirely. That last one is arguably consistent
   with "changes no byte of what Soong compiles *at HEAD*", but it is
   weaker than the module docstring's "every change to them since the
   last merge", and removal via an outside section leaves no
   Nano-block trace at all. Fix seam: `--topo-order`, include merges
   as join candidates (or check the merge that introduced surface
   membership), and decide explicitly whether base-surface paths are
   in scope — if yes, union base and HEAD surfaces in
   `surface_diffs`.

## Low

9. **`Repo.cat` desyncs silently on a newline in the object name, and
   `block_at`'s cache ignores the prefix.** `cat` (`:333-348`) writes
   `obj + "\n"` to `git cat-file --batch` unchecked. Probe in a temp
   repo: `show("HEAD", "nano/a.h\nHEAD:nano/b.h")` returns `a.h`, and
   every subsequent `cat` returns the *previous* request's blob
   (`a.h` requested, `b.h` bytes returned) with no error — a silent
   wrong-bytes channel into `surface_at`/`block_at`. Current callers
   pass fixed series paths (manifest names are regex-restricted) and
   blob shas, so it is not reachable today; it is an API footgun one
   caller away. `block_at` (`:363-371`) caches by patch sha256 only:
   the same patch queried under a second prefix returns the first
   prefix's map (probe). All current callers pass `cfg.prefix`. The
   cache is also unbounded — every distinct patch version's block map
   is retained for the life of the `Repo`, over a range that is
   already 333 patch commits at tip. Fix seam: reject `\n`/`\r` in
   `cat` input (or use `--batch` with `-Z`), key the cache by
   `(sha256, prefix)`, and bound or drop it.

10. **`surface_at` fails silent in one place and loud in another,
    against its contract.** Its docstring (`:392-403`) promises `None`
    when the surface "can't be computed", and `surface_joins` treats
    `None` as no relief. But a blob `cat` returns `None` for is read
    as `b""` (missing includes, silently smaller surface), while a
    historical `Android.bp` the parser rejects — non-UTF-8
    (`UnicodeDecodeError`, not `NanoTreeError`) or a Soong `select()`
    (probe: `unknown variable select`) — propagates and crashes the
    whole check instead of yielding `None`. Both directions are
    fail-closed for the gate as a whole, hence low, but the first can
    shrink a historical surface and thereby *grant* relief in
    `surface_joins`. `ls_tree` (`:316-331`) also drops gitlinks
    (`typ == "commit"`) and includes symlink blobs as their target
    text; neither exists under `nano/` at tip, but a submodule or a
    symlinked header would be invisible/misread rather than flagged.
    Fix seam: raise on missing blob, catch parse errors into `None`,
    and flag gitlink/symlink entries under `nano/`.

## Gaps

The full `AndroidSurface` integration class (surface at HEAD vs
merge-base, `surface_commits` over real history) was not run: the
extract has no `nano/` tree or `nano-144` branch, and running it on
the laptop worktree would exercise the review branch's tree, not
tip's. Findings about `surface_commits`/`surface_joins` over real
history are therefore from synthetic probes and the tip commit counts,
not an executed end-to-end run. No device or Soong build was run to
confirm which of the latent bp/include spellings Soong accepts in this
tree; they are standard Soong/C forms, but that is asserted, not
demonstrated. The local extract is removed after landing.
