# Adversarial review: `tools/nano-tree/nanotree/ratchets.py`

Date: 2026-12-22 · Review #492 · Review only, no fixes
Reviewed at queue base `373eaef6` (362 lines).
Queue pick: the entries above it are patches/data/generated and
`docs/linux/research/portmaster.md` (364 lines, docs-phase, which
comes after code/build), so this was the next code/build entry.
Tip delta checked 2026-12-27 via the relay before landing: at
the current linux-next tip `0d1b6b608` (2026-12-26) this file
is byte-identical to queue base `373eaef6` (362 lines, empty
diff), so every finding stands at tip unchanged. No existing
report for this file on the review branch (only the earlier
`test_nano_ratchets.py` review) and no PR #160 comment
mentioning `ratchets.py`.

Evidence: full read of the file, its consumers
(`tests/test_linux_ratchets.py`, `tests/test_nano_ratchets.py`,
`tests/test_shell_sites.py`, `include_census.py`,
`nanotree/{controlkeys,pathroots,prefs}.py`), `nano/build/sources.txt`,
`nano/cmake/features.d/*.cmake`, `linux/package/thimsy-nano/`
(`thimsy-nano.mk` and `deps.d/*.mk`), and
`tools/nano-tree/linux-ratchets.json`. Verified on an exact-base
extract under `~/workspace/projects/` (cleaned up afterwards) and
against the base tree: probes importing the real module, plus a
full `linux_ratchet_hits('nano')` run whose counts match the
committed ceilings exactly (spawners 39, tool literals 76,
includes 105, paths 713, device literals 24, named members 4).

Deduped against PR #160: the `test_nano_ratchets.py` review
already filed `lex`'s one-token literal identity (adjacent-literal
concatenation, undecoded escapes, argv form, prefixed raw strings)
and the six-token platform-conditional budget; the
`include_census.py` review filed the generic/missing Android
include prefixes (`hardware_legacy/`, `powermanager/`) in the
census table this file mirrors; the `test_nano_stubs.py` review
filed `shared_sources`' fork-only/platform exclusions and
`write_list`'s non-atomic write. Those are cited where they
interact, not re-raised. What follows is new.

## Verdict

The right instrument, pointed at a slightly wrong tree. One module
owning every inventory — shared sources, property keys, platform
conditionals, and the six Linux ceilings — with comments and
strings blanked before code matching and ceilings that only
shrink, is exactly the seam OA-4 needs, and today it is honest:
the counts reproduce the baseline to the unit. The weaknesses are
scope and dialect. The Linux scope excludes files the shipped
image compiles and headers the shared code includes, the
Android-named-member ratchet watches the old interface header
while the interface now lives in `platform/seams/`, and each
counter recognises one spelling of the act it counts, so ordinary
shell and C++ forms walk past — while a few spaced forms it
should ignore are counted.

## Medium

1. **`linux_shared_sources` is not "the shared files the Linux
   build compiles": feature files that ship ON and subdirectory
   headers are outside every ceiling.** `feature_files` (`:42-56`)
   collects every `NANO_FEATURE_FILES_*` entry and
   `linux_shared_sources` (`:59-76`) drops them all, on the stated
   premise that "the Linux build turns every switch off". It does
   not: `deps.d/archive.mk` and `deps.d/pdf.mk` turn
   `NANO_WITH_ARCHIVE`/`NANO_WITH_PDF` ON in configurations that
   select their packages (and `media.mk`/`sys.mk` turn theirs ON
   unconditionally), overriding `thimsy-nano.mk`'s OFF. So
   `NanoArchive.cpp` and `NanoMenuPdf.cpp` are compiled into the
   Linux image in those configurations and no ratchet sees them —
   including, today, their Android includes
   (`android-base/unique_fd.h`; `android/bitmap.h`,
   `android/imagedecoder.h`, probe-verified), which the
   `android_includes` ceiling therefore does not count.
   `test_linux_ratchets.py` codifies the exclusion
   (`NanoArchive.cpp` asserted absent). The header half is the
   same shape: only top-level `nano/*.h`/`*.inc` are added, so
   first-party subdirectory headers that [core] files include —
   `bootscreen/NanoBootArt.h`, `shade/*.h`/`*.inc`,
   `shaderc/*.h` (58 non-platform headers in all, vendored
   `rcheevos/`/`liba52/`/`nanosvg/` aside) — are unscanned;
   `shade/ShadeCompile.h`, reached from the counted
   `NanoShadeCompile.h`, holds `/storage` and `/data` literals
   today that `android_paths` does not count (probe-verified).
   Moving platform knowledge from a counted `.cpp` into a
   `shade/` header, or into a feature-gated file, lowers every
   ceiling without moving anything behind nanoplat. The
   `feature_files` parser adds its own dialect on top: only
   `set(NANO_FEATURE_FILES_<word> ...)` with no space after `set(`
   is read — `list(APPEND NANO_FEATURE_FILES_X ...)`,
   `set( NANO_FEATURE_FILES_X ...)` and a `CACHE` argument
   (whose tokens are taken as filenames) all misparse
   (probe-verified), so a fragment written in those ordinary
   CMake forms silently changes the ratchet's scope.

2. **The Android-named-member ratchet watches only
   `NanoPlatform.h`, but the interface it guards now lives in
   `nano/platform/seams/`.** `android_named_members` (`:335-343`)
   reads the one header; the migration the ratchets exist to
   drive has since cut ~40 seam headers under `platform/seams/`,
   which `linux_shared_sources` excludes wholesale as `platform/`.
   A new `setBrightnessViaHal`- or `mirror*`-named member, or an
   `android::` type, declared in a seam header is invisible to
   every ceiling (probe-verified: the seam headers today hold
   four `/storage`/`/mnt` path literals in `StorePaths.h` that
   `android_paths` does not count either — some of that is
   legitimate platform naming, which is exactly the judgement
   the ratchet is supposed to force into the open). The regex is
   also one dialect wide in both directions: `forceSfPath2` and
   `android :: LaunchTupleX` pass, while any identifier merely
   starting `mirror` (`mirrored`, `mirrorX` in a comment-free
   declaration) counts. As OA-4 succeeds and `NanoPlatform.h`
   empties, this ceiling reaches 0 by construction whether or
   not the seams are named for intent (R5).

3. **Spawner and tool-literal counters recognise one spelling
   each, and count some spellings they should not.**
   `SPAWN_CALL` (`:163`) misses the parenthesised call
   `(system)("...")` (the ordinary macro-bypass form), a spawner
   taken by pointer (`auto run = system; run(...)`), and whole
   program-start APIs outside the list (`clone`, `execveat`;
   probe-verified). In the other direction its lookbehind only
   inspects the immediately preceding character, so spaced
   member and qualified calls it means to exclude —
   `a . system()`, `a -> system()`, `my :: system()` — are
   counted as bare spawners (probe-verified), and a declaration
   (`int system(const char*);`) counts as a call. `first_program`
   (`:259-282`) only finds a tool at the head of a literal after
   assignments and its five wrappers: `sh -c 'am start'`,
   `env FOO=1 am start`, `exec -a foo am x`,
   `timeout 5 env am x`, `/bin/am start`, `./am start` and
   `'am' start` all return "" (probe-verified), and a compound
   literal counts once however many tools it runs
   (`am start; pm list` is one hit). The tool table itself omits
   Android's init and update vocabulary — `stop`, `start`,
   `restart`, `reboot`, `bootctl`, `apexd`, `update_engine`,
   `vold`, `netd` — so `stop bootanim` in shared code is not a
   tool literal at all. (Adjacent-literal concatenation and argv
   form are the already-filed `lex` finding; these are the forms
   a single literal can already take.)

4. **Path and include counters are exact-spelling too.**
   `android_paths` (`:312-320`) requires the whole literal to
   match `_PATH_LITERAL`: `//data/x`, `file:///data/x`,
   `/data/x=y`, `/data/${x}`, `/data/~x`, a trailing space, and
   any path embedded in a longer literal (`rm -rf /data/x` as a
   non-tool command) are missed, and the family table stops
   before the current partition roots (`/system_dlkm`,
   `/vendor_dlkm`, `/odm_dlkm`, `/second_stage_resources`,
   `/init_boot` all match the shape but are not families;
   probe-verified). `android_includes` (`:294-309`) matches the
   raw line, so `#include "./binder/IBinder.h"` is not an Android
   include (probe-verified) while `utils/../binder/IBinder.h`
   counts under a prefix it does not resolve through, and
   `#include_next` / a macro include (`#include NP_H`) are
   invisible — the same forms the `test_nano_ratchets.py` review
   filed against the frozen-API walk, here in the ceiling.
   `device_literals` is case-sensitive and list-bound:
   `rk3566`, `SC9863`, `t618` in a shared literal pass, while
   `ums512` counts only by accident of the `(?![a-z])` guard.
   None of these needs an adversary; each is a spelling a
   contributor could plausibly write while adding exactly the
   platform knowledge OA-4 says must move.

5. **`shared_sources` does not return what its docstring says,
   and the property inventory inherits the difference.** It
   promises "the C and C++ files Nano shares between platforms"
   (`:24-37`) but excludes only fork-only globs and top-level
   `platform/`: at base it returns 651 files including 148 under
   `test/` and the `compat/include/` shim headers (the layer the
   `test_nano_ratchets.py` header itself calls "not shared";
   that consumer filters `compat/` back out for conditionals but
   not for `property_keys`). So property keys that appear only
   in tests or shims enter `props.txt` — the inventory the Linux
   config store serves — and a key can survive in the baseline
   after its last production use is deleted, kept alive by a
   test literal. The walk also inherits the census's filed
   shapes in this file's own terms: symlinked directories are
   not descended, and extensions are case-sensitive (`.CPP`,
   `.H` are not sources), so a shared file arriving by either
   route leaves every inventory at once.

## Medium-low

6. **`lex` does not know line splices or digit separators.**
   Beyond the filed concatenation/escape finding: a `//` comment
   continued with a trailing backslash is lexed as ending at the
   newline, so the continued line is scanned as code (a
   commented-out `system("am x")` on the next line counts;
   probe-verified), a spliced string literal keeps its
   backslash-newline in the contents so path/tool/property
   matching fails on it, and `1'000'000` lexes as `1''000` plus a
   stray quote that can swallow following code into a phantom
   char literal. All three are ordinary C++ in a codebase that
   formats long literals and numbers.

7. **Every counter re-lexes every file.** `linux_ratchet_hits`
   (`:351-362`) calls five counters that each `_lines()` — read,
   lex, split — the full 334-file scope, and
   `platform_conditionals` lexes it again for the same test
   class; `test_shell_sites.py` and `test_nano_ratchets.py`
   repeat the work in their own processes. Measured on this
   machine at base: one lex pass over the scope is ~3.3 s and
   `linux_ratchet_hits` alone is ~31.5 s, most of it re-lexing
   the same large headers (`NanoOskKanji.h`, `xmb_icons.h`,
   `NanoMenu.h`) five times. That is the tax every contributor
   pays to learn a ceiling moved, and it grows with the tree the
   ratchets are meant to shrink.

## Cleared

Counts reproduce `linux-ratchets.json` exactly at base;
comments and string contents do not count as code (and code does
not count as literals) in the ordinary forms; `std::system`,
`::popen`, `::std::system` count while `obj.system()`,
`x->fork()`, `my::system()` do not; `timeout` with options,
assignments and `/system/bin/` prefixes are unwrapped;
everyday-name tools (`input`, `service`, `sm`, `wm`, `content`)
require an argument; the portability allow-list is exact and
the include prefixes are test-held equal to the census table;
feature-off files, `[firmware]` files and `platform/**` are
excluded as designed; `read_list`/`write_list` round-trip the
committed baselines (their CRLF/space and non-atomic-write
shapes are already filed).

## Refactors, in leverage order

1. Derive the Linux scope from what the build compiles: feature
   files for switches any shipped configuration turns ON stay
   in, and subdirectory first-party headers reached from counted
   files join the scope — finding 1 (the ceilings then measure
   the image, not a configuration nobody ships).
2. Point `android_named_members` (and the path/tool counters,
   with their own ceilings) at `platform/seams/*.h` as well as
   `NanoPlatform.h` — finding 2, so the ratchet follows the
   interface it guards.
3. Widen the dialects once, in this module: parenthesised and
   pointer-taken spawners plus `clone`/`execveat`, spaced-member
   exclusion, `sh -c`/`env`/absolute-path tool heads and the
   init/update tool names, normalised include paths and
   `#include_next`, embedded and current-partition Android
   paths, case-insensitive device names — findings 3, 4.
4. Make `shared_sources` match its docstring (exclude `test/`
   and `compat/`, or rename it and give `property_keys` the
   production set) — finding 5.
5. Teach `lex` line splices and digit separators, and lex each
   file once per `linux_ratchet_hits` — findings 6, 7.

## Gaps

No Linux image was built: which configurations select the
archive/pdf packages, and therefore how often finding 1's files
ship, is from `deps.d/*.mk` and the fragment comments, not a
Buildroot configuration. The seam-header hits were counted by
calling the counters on `platform/seams/` directly, not by
proposing ceilings for them. Evasions were probe-verified
against the module on synthetic inputs and the base tree, not by
committing each form into the tree and running the suites.
Findings are at queue base `373eaef6`; the file is unchanged
at linux-next tip `0d1b6b608` (checked 2026-12-27), but the
surrounding tree (deps fragments, seam headers, ceilings) was
not re-read at tip.
