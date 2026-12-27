# Adversarial review: `tools/nano-tree/tests/test_nano_ratchets.py` (591 lines)

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (20 tests). At linux-next tip
`14b93135` the file differs only by the DraStic removal
(`FROZEN_FILEGROUPS` emptied, one named root and the fixture's
filegroup dropped), and the subjects (`nanotree/ratchets.py`,
`androidbp.py`, `sources.py`, `config.py`) are unchanged, so every
finding below stands at tip. Deduped against the `test_prefs.py`,
`test_nano_stubs.py` and `include_census.py` reviews: their
update-command-blesses-the-tree, identity-not-use and
shared-sources-exclusion findings are cited where they interact,
not re-raised as new.

Evidence: full read of the file and its subjects; suite run from a
base extract (`nano/`, `tools/nano-tree/`, `libthimsy/`):
**20/20 passed**. Checker evasions below were probe-verified by
calling the checker functions directly on synthetic trees.
CI wiring: `tests/run.sh nano` discovers `tools/nano-tree/tests`
with no count floor.

## Verdict

The right ratchets, and several are exact: property keys compared
both directions against `props.txt` with the offending files named,
platform-conditional budget 0, the frozen-API walk following
includes transitively while ignoring `nanoplat::` in comments and
strings (and catching `nanoplat ::`), settings-tool ceilings
enforced as equality so shrinkage must lower them, the firmware's
two settings literals pinned exactly, Linux settings tables
sorted/unique/disjoint with the host fake compared row for row.
The weakness is dialect: every checker recognises one spelling of
the thing it guards, and the fixtures present only that spelling,
so ordinary C++ forms of the same act walk past all five guards.

## Medium-high

1. **Literal identity is one token: concatenation, escapes and
   argv form are invisible to every checker.** All five guards
   compare single string literals as `lex` returns them — raw,
   undecoded, unjoined. Probe-verified, all green:
   `system("settings " "get global x")`, `"settings\tget …"`
   (the tab stays a backslash-t in the lexed contents, and the
   regex wants one literal space; `"settings  get"` likewise),
   an argv array `{"settings", "get", …}`; the boot decision as
   `property_set("ctl." "start", "boot" "anim")` or
   `"/data/skip\137nano"`; an ES-DE label as
   `NewElement("lab" "el")`; a new property key as
   `"persist.gammaos." "nano.newkey"` (only the prefix
   `persist.gammaos.` is recorded, as if it were a key) or with a
   hex escape (`"persist.gammaos.nano.\x6eewkey"` records
   nothing). Adjacent-literal concatenation is ordinary C++ style
   for long keys and commands, not an exotic evasion, and none of
   the checker fixtures presents it. Relatedly, `lex` misreads
   prefixed raw strings: `u8R"(persist.c.d)"` lexes as the string
   `(persist.c.d)`, so a raw-string key/command is compared with
   its parentheses on. Fix direction: join adjacent literals and
   decode escapes once, in `lex` or immediately above it, so every
   ratchet in the tree inherits the fix.

2. **The frozen-API root set is top-level `srcs` of named module
   types only.** `frozen_sources` reads `bp.srcs(m)` — the
   top-level `srcs` list — for modules whose type is in
   `FROZEN_TYPES`, plus the named filegroups. Probe-verified
   misses, each a module that compiles the file into a binary
   that never installs a platform: variant sources
   (`arch: { arm64: { srcs: [...] } }`, `target: { android: {
   srcs: [...] } }`), sources arriving through `defaults:`
   (`cc_defaults` carrying `srcs`), and other compiling types
   (`genrule`, `cc_library_headers`). Both shapes are already in
   `nano/Android.bp` one edit away from biting: `arch:` exists
   today (cflags only, on `gammaos-nano`) and the test modules
   already take `defaults:` (flags/libs today). The walk has the
   same one-dialect shape: `#include_next "NanoPlatform.h"`, a
   macro include (`#include NP_H`), and a namespace alias
   (`namespace np = nanoplat; np::get();` — no `nanoplat::`
   token, and no include for the walk to flag if the declaration
   is local) all pass. Include resolution can also walk the
   wrong file: `inc_dirs` is collected from *every* module
   (including `gammaos-nano`) and `resolve_include` takes the
   first existing candidate, so a clean `Config.h` in an earlier
   include dir shadows the dirty one the frozen module actually
   compiles (probe-verified). The only floor under all of this
   is four named roots asserted present, of 237.

## Medium

3. **Coverage differs per checker, and absence is silent.** The
   boot-owner guard scans sources.txt's `[core]`+`[drm]`; the
   settings guard scans `linux_shared_sources()` —
   `[core]`/`[drm]`/`[scrape]`/`[rescue]` plus every top-level
   header. The scrape and rescue files are Linux-compiled shared
   code too, so the Android boot decision reappearing in
   `NanoScraper.cpp` or `NanoRescueCore.cpp` is unguarded while
   a settings literal there is caught. Inside the checkers,
   missing files are skipped without a word
   (`boot_owner_hits`, `settings_tool_literals`,
   `esdelabel_writers` all `continue` on `not isfile`, and the
   fixtures codify it by passing `"Missing.cpp"`), so a renamed
   file that sources.txt still lists leaves the ratchet green.
   Whole classes skip on absence — no `nano/`, no
   `nano/Android.bp`, no `sources.txt`, no Linux `Settings.cpp`
   each skip their class, and the host-fake comparison skips if
   `FakeSettings.cpp` is renamed — with no count floor in
   `tests/run.sh nano` to notice. In the full tree all of these
   run today; nothing pins that they keep running.

4. **ES-DE label writers have unpresented forms.** The checker
   knows `NewElement`, a written `FirstChildElement` within 800
   characters of code, and three field-queue call shapes.
   Probe-verified misses: `InsertNewChildElement(
   "alternativeEmulator")` (tinyxml2's create-and-insert, the
   most natural way to add the element), renaming an existing
   element with `SetName("label")`, writing the element as XML
   text (`fprintf(f, "<altemulator>%s</altemulator>", …)` — no
   literal in this checker is ever compared against the element
   names as text), `esdeGamelistSet(romPath(g), "altemulator",
   v)` (the field regex forbids parentheses in the first
   argument, so any call expression there defeats it), and a
   write through an alias variable. The scan also only covers
   `SOURCE_EXT` files, so a writer in a `.inl`/`.hxx` header is
   outside it (the surface checker's `C_FAMILY` is wider). The
   companion test is name-shaped: `kGamelistSystem` absent from
   `NanoEsdeStore.cpp` — renaming the constant, or moving the
   branch to another file, passes. The documented non-coverage
   (constant/variable field names, pointers leaving the
   function) is honestly stated; these forms are not in that
   list.

5. **Call-shape dialects in the boot and settings guards.** The
   `ctl.start`/`bootanim` pair must be adjacent literals on the
   same line: the ordinary multi-line form
   `property_set("ctl.start",\n "bootanim")` is missed
   (probe-verified), and the variable form
   (`const char* c = "ctl.start"; property_set(c, "bootanim")`)
   is codified as fine by the fixture. Settings ceilings count
   literals, not call sites: one literal bound to a variable
   and run in a loop counts once, and a dead literal counts the
   same as a live one, so the ceiling measures spelling, not
   use (the identity-not-use shape already filed for the stub
   ratchets, here in the ceiling itself).

6. **The Linux settings tables are parsed by exact formatting.**
   `linux_string_table`/`native_settings` require
   `NAME[] = {\n … \n};` and rows spelled exactly
   `{SettingSource::kSystem, "key", "prop"}`. Probe-verified: a
   row with spaces inside the braces or split across lines is
   silently dropped — and because the same parser reads both
   `kNative` and the fake's `kLinuxNative`, reformatting both
   the same way keeps the equality green with rows missing; only
   the one pinned `font_scale` row would notice. An inline table
   (`= { "ro.product.model", };`) parses as empty. The
   Android-consumed key lists (`ANDROID_CONSUMED_PREFIXES/KEYS`)
   are hand-copied from `inv_props.md` class 1b with nothing
   tying them to that file, so a newly Android-consumed key
   passes until someone edits this test; duplicate native rows,
   and padd keys also appearing in `kReadOnly`/`kNative`, are
   unchecked (only the padd/preferences disjointness is).

7. **The platform-conditional budget covers six tokens.**
   `__ANDROID__`, `__linux__`, `__BIONIC__`, `__GLIBC__` and
   `NANO_PLATFORM_*` are budgeted at 0, but `__unix__`,
   `__APPLE__`, `_WIN32` and bare `ANDROID` in shared code pass
   (probe-verified) — and the shared set already contains
   `_WIN32` conditionals in vendored headers (`stb_image.h`,
   `rcheevos/`), so the "none today, none may be added" claim
   holds only for the listed spellings. A first-party
   `#ifdef __unix__` in a shared file is exactly the seam bypass
   the ratchet exists to refuse, in a spelling it does not know.

## Medium-low

8. **Floors are far below the tree.** `test_sources_found`
   asserts `NanoMenu.cpp` present and more than 200 shared
   files; the tree has 651, so two-thirds of the shared set
   could leave every ratchet (a fork-only glob widening, say —
   the exclusion shape filed in the stubs review) before this
   notices. `kNanoPreferences` asserts more than 40 keys; the
   frozen set asserts 4 named roots of 237. `props.txt` is
   compared as a set, so duplicate or unsorted baseline lines
   pass, `read_list` keeps stray spaces/CR as part of an entry,
   and `--update-props` rewrites the baseline from the tree
   unconditionally (the bless-whatever-is-there shape filed for
   the stub baselines; here it is the property inventory the
   Linux config store serves).

## Cleared

Property keys fail in both directions with files named; the
conditional scan ignores comments and strings; frozen walk is
transitive, catches `nanoplat ::`, and ignores the name in
comments/strings; `exclude_srcs` being ignored over-includes
(safe direction); settings ceilings fail on shrinkage until
lowered, and the firmware's exact two literals are pinned;
boot words in comments are fine and the firmware keeping all
four forms is asserted; ES-DE read-only `FirstChildElement`
iteration is not counted; settings tables are sorted/unique,
padd fragments are read and duplicate-checked, and the
preferences/padd disjointness holds. Each checker has a fixture
test — the gaps above are the shapes those fixtures do not
present, not absent fixtures.

## Gaps

Suite run from a base extract, not through `tests/run.sh nano`
in the full tree or CI; evasions probe-verified against the
checker functions on synthetic trees, not by committing each
form into the real tree and running the suite. Whether Soong
actually accepts `srcs` in `cc_defaults` for these module types
is taken from Blueprint semantics, not an AOSP build. The
`inv_props.md` class-1b list was not re-derived to check the
hand-copied keys against it.
