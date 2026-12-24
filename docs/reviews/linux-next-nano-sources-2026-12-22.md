# Adversarial review: `nano/build/sources.txt`

Queue base `373eaef6` (550 lines). At current
`linux-next` tip `3f3bc53d` the file is 538 lines: the
DraStic entries leave [firmware]/[dropped-linux] and the
header, `NanoDsLayoutIo.cpp` joins [core], and four
`test/unit/*_test.cpp` join [test-unit]. Every finding
below stands at tip. Review only; no fixes.

Evidence: full read of the file at base and the tip
diff, all 49 `sources.d/*.txt` fragments, the three
readers (`nanotree/sources.py`, `nano/cmake/sources.cmake`,
the awk in `nano/test/host/Makefile`), the census
rewrite in `tools/nano-tree/include_census.py`,
`tools/nano-tree/tests/test_nano_sources.py`, and the
CMake/Makefile consumers. Section counts and overlaps
were computed from the base file plus fragments
(403 entries in the file, 542 merged); the awk and
parser shapes were probe-verified on crafted inputs.
Deduped against PR #160: the include-census review
(blank-line-delimited generated block, unvalidated hand
[core]/[drm] decisions — cited, not re-raised), the
Android.bp review (the partition itself is exact:
[core] 136 + [drm] 2 + [firmware] 67, order preserved),
and the CMakeLists review (compat/stubs globbed outside
this list).

Verdict: the partition design is right — Android.bp
stays authoritative, the four split sections are
generated with a reason per [firmware]/[dropped-linux]
file, fragments keep parallel work packages out of one
file, and the checker test ties every section back to
Android.bp or the tree. The weaknesses are that the
file as written is not the list its header describes,
and one of its three readers does not read it at all.

## Medium-high

1. **The host Makefile's awk never recognises a section
   header, so [core], [host] and [dropped-linux] are
   always empty there.** The header pattern in
   `nano/test/host/Makefile:91-97` is
   `/^\\[[a-z0-9-]+\\][ \t]*$/` after make expansion;
   in awk's ERE `\\[` is a literal backslash followed
   by a class, not a literal `[`. Probe-verified with
   gawk 5.2.1 and mawk on crafted and real-shaped
   input: no header matches, every non-comment line of
   `sources.txt` is appended to a variable named
   `SRC_`, and every fragment line is dropped by the
   `s != ""` guard. The same pattern is still at tip.
   Consequences in that Makefile: `syntax-core`
   iterates `$(SRC_core)` — zero files, and passes
   with "0 files" once the library headers exist;
   `headless` always reports SKIP for
   `sources.txt [host] (G5)` because `SRC_host` is
   empty; `HEADLESS_DROPPED` is only the feature
   left-outs, so the [dropped-linux] stub set is
   silently the empty set. `check-unit` is unaffected
   (it reads `unit-closure.txt` with a different awk),
   which is presumably why this survives. No awk
   flavour is pinned anywhere, so the format's third
   reader is also its least specified: even with the
   bracket fixed, that awk accepts unknown and
   duplicate sections (a second `[core]` resets
   `SRC_core :=`, wiping the first), paths before any
   section, `../` and absolute paths, and strips
   spaces inside a path (`a b.cpp` becomes `ab.cpp`),
   where `sources.py` and `sources.cmake` reject all
   of those; a CRLF file (the header tells Windows
   users to run `py -3.12`) parses in Python/CMake
   and matches nothing in the awk.

2. **The file alone is not the list, and its header
   never mentions the fragments.** The first line
   claims "every file the builds outside Soong compile
   from nano/, listed once per section", and [linux]
   claims "every platform/linux/**.cpp except
   platform/linux/tests/", [host] "platform/host/**.cpp
   and test/host/headless/main_headless.cpp". In the
   file itself [linux] holds 30 of the 91 such files,
   [host] 22 of 61, and [test-unit] 88 of 117 test
   programs; the other 139 entries live in 49
   `sources.d/*.txt` fragments that the header, the
   section comments and the "other sections are edited
   by hand" instruction never mention. A reader who
   copies, greps or parses this file alone — including
   `SourceList.parse` and the census's own rewrite
   parse, which load fragments only as a second step —
   gets a list that is silently two-thirds of [linux]
   and [host]. The fragments' own README compounds it:
   it lists the hand sections as `[linux]`, `[host]`,
   `[scrape]`, `[test-unit]`, omitting `[rescue]`,
   which `sources.py` and `sources.cmake` both allow
   fragments to add to. "Listed once per section" also
   undersells the overlap: 61 files are in more than
   one section merged (`NanoJson.cpp` in three), which
   is by design but nowhere stated.

## Medium

3. **Path identity is string identity.** All three
   readers accept `./NanoA.cpp`, `sub/./NanoA.cpp` and
   `sub//NanoA.cpp` as paths distinct from
   `NanoA.cpp`/`sub/NanoA.cpp` (the `..` check is the
   only normalisation), and case variants as distinct
   on the case-insensitive filesystems this list is
   edited on. The duplicate-in-section check, the
   partition test's `where` map and the
   listed-files-exist check all key on the string, so
   the same translation unit can be listed twice in
   [core] under two spellings and only fail at link
   time as duplicate symbols, or sit in [core] and
   [firmware] under two spellings and pass the
   partition. Nothing checks the extension either: a
   `.h`, a directory or an extensionless path is a
   valid entry everywhere — CMake compiles it as
   nothing, `syntax-core` would try to compile it,
   and [test-unit]'s production/test split is purely
   the `test/unit/` + `_test.cpp` name shape, so a
   production file matching that shape becomes a test
   program and a test outside it becomes production.
   The charset (`[A-Za-z0-9_.+@/-]`) also makes a
   space or non-ASCII in a future Android.bp src
   unrepresentable here, with the failure surfacing
   as a partition complaint rather than a format one.

4. **Missing or truncated sections are silent in
   every reader.** `sources.py` and `sources.cmake`
   reject unknown/duplicate sections and bad paths,
   but a section that is absent — deleted, or lost
   with the tail of the file — is simply empty:
   CMake sets the variable empty by design, and only
   `test_nano_sources.py` (section order) and the
   census rewrite (the four generated sections) ever
   complain. A truncated [test-unit] or [scrape]
   therefore configures and builds a smaller thing
   until the nano test mode runs. Section order is
   likewise only the test's business; the readers
   accept any order, so the generated-block rewrite
   and the file's own narrative order can drift apart
   unnoticed.

5. **The hand sections' only validator is the test,
   not the command the header tells you to run.** The
   header says the non-generated sections are edited
   by hand and to run `include_census.py write`
   afterwards, but `write`/`check` regenerate only
   the four split sections, the closure and the
   census JSON: a stale [scrape], [rescue], [linux],
   [host] or [test-unit] — a file Android.bp gained
   or dropped — passes `check` unchanged and is caught
   only by `test_nano_sources.py` in `tests/run.sh
   nano`. The instruction thus certifies less than it
   appears to. (The generated block's blank-line
   delimitation and unvalidated hand split decisions
   are the include-census review's findings, cited
   not re-raised.)

6. **Section comments have drifted from the sections.**
   [firmware]'s preamble still says "Shares and RGB
   follow, whose headers live outside Nano's folder
   (v1 has neither on Linux)", but `NanoMenuShares.cpp`
   is in [core], `NanoMenuRgbFollow.cpp` in [drm] and
   `platform/linux/RgbFollow.cpp` arrives by fragment.
   [linux]'s preamble says CMake builds `main_linux.cpp`
   as the main, `ShellGate.cpp` as `nano_shellgate` and
   "the rest (with [drm]) as nano_platform_linux", but
   `rescue_main.cpp` and `padshell/` are also carved
   out of that library, unmentioned. [test-unit]'s
   "production files, then its test/unit/*_test.cpp"
   describes the base file only; merged, fragment
   production files and tests append after the tests,
   so the merged order is neither. [drm]'s two files
   carry no per-file reason, unlike [firmware] and
   [dropped-linux], although [drm] is equally a
   hand-decision section.

## Medium-low

7. **Order is load-bearing and uncanonicalised.**
   [core]/[firmware] inherit Android.bp order from the
   census; the hand sections are base-file order
   followed by fragment-file name order, so merged
   [linux]/[host]/[test-unit] order is an artefact of
   which work package added a file. That order reaches
   static-archive member order in CMake and object
   order in the Makefile, where it decides duplicate-
   symbol and weak-symbol resolution, yet no reader or
   test pins or sorts it. There are also no counts
   anywhere in the file, so a section that loses a
   block of lines in a merge looks exactly like a
   section that never had them (finding 4).

## Gaps

Static review plus parser/awk probes on crafted
inputs; no host Makefile, CMake configure or Android
build was run, so the awk finding is "headers match
under neither gawk nor mawk as probed", not an
observed failed build — a stale `lists.mk` or a
third awk flavour could mask it on a given machine.
Whether `tests/run.sh nano` runs in every CI path
that consumes this list was taken from the test
file's own wiring, not re-traced. The 225 `.cpp`/`.c`
files under `nano/` in no section (platform tests,
compat, rcheevos, shade, standalone tools) were
counted, not re-audited; the Android.bp review
accounted for them.
