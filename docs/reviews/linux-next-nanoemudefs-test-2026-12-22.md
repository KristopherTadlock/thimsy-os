# Adversarial review: `nano/test/unit/NanoEmuDefs_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (485 lines, 16 tests). At current
linux-next tip `3f3bc53d` the file is 501 lines: the clean-close
default, a non-boolean `clean` refusal, the RetroArch clean-close
refusal, and one `ACleanCloseIsRead` test are added; the subject
changes with them. None of the findings below is addressed by that
delta. Deduped against PR #160: the `NanoEmuDefs.cpp` review filed
the subject's origin-policy, duplicate-key, identity-collision,
schema-drift, cap, `installed()` and helper-validation defects; the
`test_emulator_defs.py` and `emulators_test.cpp` reviews filed the
shipped definitions never being loaded through this C++ reader.
Those are cited where this file is the missing presentation, not
re-raised as subject findings. Below is what these 16 tests pin.

Evidence: base extract (the test, `NanoEmuDefs.cpp/.h`,
`NanoJson.cpp/.h`, `NanoDiscs.cpp/.h`, the test-fs helpers, the
gtest stand-in) built and run here under ASan/UBSan: **16/16
passed**. A combined run of **15 disjoint subject mutations also
passed 16/16** (named in finding 2 and below). The host Makefile,
unit closure and `tests/run.sh` wiring were read at base; no device,
Android, session or launcher run.

## Architecture verdict

The centre is right and better aimed than a parser-only suite: two
whole definitions are read field by field where the test looks,
refusals cover the entry rules that matter (unknown keys and
placeholders, relative/templated/`..` programs, duplicate entry
ids, a definition that opens nothing, unknown BIOS slots), a user
definition is kept to its own folder and off `LD_PRELOAD`, image
then user loading with a broken file and an id collision is exact
on ids, order and error count, safe mode drops user definitions
and ports together, and the multi-disc join is checked through
`NanoDiscs::extsAccept` rather than by restating the extension
string. Rotation-config and browser `{url}` each get a positive
read and a refusal family. The weaknesses are that the fixtures
are asserted only in part, refusals are accepted for any reason,
the load and origin shapes are one dialect each, several public
helpers are sampled at one point or not at all, and one unchecked
temp-dir failure turns three tests toward the host's real paths.

## Medium-high

### 1. Three tests do not check the temp dir, so its failure aims them at the host

`LoadsTheImagesThenTheUsers` asserts `dir.path()` is non-empty.
`SafeModeLoadsOnlyTheImagesAndNoPorts`,
`InstalledMeansItsProgramCanRun` and
`ReadsACoresExtensionsFromItsInfoFile` do not. `makeTempDir`
returns `""` when `mkdtemp` fails (a bad or full `TMPDIR`), and
every path in those tests is `root + "/absolute/…"`, so an empty
root silently becomes the host path itself: the safe-mode test
then tries to create and write under
`/usr/share/thimsy/emulators` and `/storage/.config/…`, the
installed test first asks whether the host's real
`/usr/bin/ppsspp` is installed and then tries to write that file
(`writeFile` truncates), and the info test writes under
`/usr/share/libretro/info`. Unprivileged, these fail confusingly
at an `ASSERT_TRUE(mkdirs(…))` far from the cause; run as root —
a container, a device shell — they create directories and
overwrite files outside the test. `mkdirs` compounds it: it
ignores every `mkdir` result and reports only the final `stat`,
so a pre-existing host directory satisfies it. The one checked
test shows the intended guard; it is missing exactly where the
paths are most absolute.

### 2. The fixtures are read in part; 15 disjoint mutations stay green

The two fixture definitions carry more than the assertions read.
Combined-mutation verified green, each disjoint: every launch
entry id suffixed `-x`; every env value corrupted (only the env
size and first key are asserted, never a value or the second
pair); the BIOS target's `dir` cleared (only slot and
`no_card_dir` are read); `cores.dir` cleared (only `info_dir` is
read, and the RetroArch-needs-`cores.dir` refusal is thereby
unpresented); `devices.families` dropped at parse (the visibility
test sets it by hand on the struct, so the JSON spelling is never
read); rotation values for 0 and 270 swapped (only the 90-degree
settings are read; 0/180/270 are counted, not compared);
`file.content` removed from `knownPlaceholder` (only `url`'s
absence is asserted — `file.dir`, `file.name`, `file.stem` and
`card` are likewise never presented as accepted); `kindName`'s
port/app spellings swapped (the function is never called, though
the launcher publishes its result); `safeModeOn` losing `"on"`
and `"yes"` (only `"1"`, `"TRUE"`, `""`, `"0"` are presented,
against the header's four spellings); the RAM rule becoming
`<=` (the boundary — exactly `min_ram_mb` — is never presented);
`installed()` losing its regular-file check (no directory,
symlink or FIFO case); `expand` substituting only the first
placeholder in a token (every presented token holds one);
`coreInfoValue` returning the last match instead of the header's
first (no duplicate-key info file is presented); and the user
`LD_LIBRARY_PATH`/`LD_AUDIT` ban deleted (finding 4). Unmutated
but equally unread: `config.main`, entry `name`/`systems`/
`extensions`/`core`/`cwd`, `folders`, `game_list`, the user's
definition's `file`, and the standalone fixture's `actions`
block, which is accepted and ignored with nothing pinning that
it must be. The fixtures are also hand copies: `kUserDir`
restates `nanolinux::kUserDefinitionsDir` as a literal, so the
Linux folder can move and this file still passes against the old
spelling (the platform test uses the constant; this one cannot
include it, which is the seam cost, but nothing ties the copies).

### 3. A refusal is any error, and the boundary shapes are absent

`refusal()` returns the error string and every negative case
asserts only that it is not `"(accepted)"`. A case can therefore
pass because an earlier, unrelated rule fired, and a rule can be
deleted while a neighbouring one keeps the case red for the wrong
reason; no error text, field or partial-output state is pinned
anywhere in the refusal families (the load test's two substring
checks are the exception). The accepted side is the mirror: the
two fixtures, one close-key variant, the Joey64 BIOS slot and a
few browser/rotation variants are the only positive reads, and
several assert nothing about the parsed result. Whole shape
families the subject enforces are never presented at all: every
cap and boundary (256 KiB file, 128 files, 64 argv tokens, 16
entries, 64 env names, 16 BIOS targets, 16 packages, name/id
lengths, `first_frame_timeout_s` at 300/301, `grace_ms` at
0/60000/60001, `min_ram_mb` bounds), wrong JSON types for most
fields, unknown keys in the nested objects other than the entry
and rotation (`cores`, `config`, `devices`, `bios`, `close` —
only the entry's `shell` is presented), and the schema-drift
spellings the subject review filed (`"schema": 1.9`, fractional
`grace_ms`, empty-string enums, duplicate JSON keys, `..` as a
system), which this suite neither pins as refused nor documents
as accepted. A reader change that loosens any of these is green
here and caught, if at all, by the Python schema suite restating
a different predicate.

### 4. The user-origin presentation is one env name and one folder shape

`AUserDefinitionKeepsToItsOwn` presents the libretro-frontend
refusal, an image program, an own-folder program, a ROM-folder
program, another definition's folder, and `LD_PRELOAD`. It does
not present `LD_LIBRARY_PATH` or `LD_AUDIT` (deleting both from
the ban is green, finding 2), an `/opt` program (the second
allowed image root), the own-folder prefix edges (a sibling
`duck2/` folder, the folder itself as the program, a trailing
slash or empty `userDir` — the load path passes the directory,
the direct-parse path in this same file passes `kUserDir` only
for user origin), or a user browser definition. The steering
fields the subject review filed as origin-blind (`cwd`, other
env names, `config`, `bios`, claimed packages) are likewise
unpresented, so the suite documents the intended boundary at
exactly the points already enforced and nowhere the boundary is
in question.

### 5. Load and safe mode are one folder shape each

Loading is presented with one image dir, one user dir, two good
image files, one broken file, one non-JSON file, one user
definition and one id collision. Never presented: a second user
dir and the order across dirs, a custom `imageDir`, missing or
unreadable dirs, an uppercase `.JSON` suffix (accepted by the
subject's lowercasing), a dotfile, a symlinked or FIFO or
oversize definition file, the 128-file cap and its alphabetical
crowd-out, a duplicate id within the image dir or within the user
dir, and the exact error strings beyond two substrings. Safe
mode is presented as one normal load of four and one safe load
of one; the interaction the subject's ordering creates — a safe
mode image `port` is skipped before its id is recorded, so a
second image definition with the same id then loads, where a
normal boot refuses it — is unpresented, as are a broken image
file's error surviving safe mode and a user dir that does not
exist. The user's loaded definition is checked for id and
origin but not `file`, so the provenance string consumers log is
pinned only for the image side.

## Medium

- **Helper edges are single points.** `byPackage` precedence when
  one definition's id is another's package, `emu:` with an
  unknown or empty id, and `libretroFrontend` with none or two
  frontends are unpresented (the collision behaviour itself is
  the subject review's finding; its presentation is missing
  here). `visibleOn` never presents allow-and-deny together,
  unknown family with a families list, or unknown RAM against a
  minimum. `argvFor` failure leaves the partially built argv
  unasserted, an entry whose argv is only `{url}` with no URL
  (empty result) is unpresented, and `expand` never sees a stray
  `}`, an unclosed `{`, an empty value or a substituted value
  containing braces. `coreFromPath` is five spellings; uppercase,
  hyphenated, leading-digit and trailing-slash names are absent.
  `parseCoreInfoExtensions` never presents spaces around items,
  invalid items (silently dropped), or a leading dot already
  present in the info file; `extensionsFor` never presents an
  empty or invalid core for a core-info definition, an unreadable
  or oversize info file, or a standalone asked for a named core.
  `joinExtensions` of an empty or single list is reached only
  through the standalone case.
- **Rotation and browser refusals are one dialect each.** The
  rotation family never presents the 16-settings cap, a section
  or key with interior spaces (accepted for sections, refused
  for keys), duplicate rotation objects merging (the subject
  review's finding), a `file` under `{card}`, or `values` given
  as a non-object. The browser family never presents two `{url}`
  items, `{url}` in `cwd`, an empty-string URL value (kept as an
  empty argument, distinct from absent), a browser definition
  with no Linux entry, or a user-origin browser.
- **The program is absent from the reduced unit set, and nothing
  floors it.** The closure row needs `zlib.h` — not for the
  subject, but because the test includes `NanoDiscs.h` for two
  `extsAccept` calls and the closure therefore links
  `NanoDiscs.cpp`. `check-unit-0` (the guard-held-back and
  reduced runs) excludes the whole program; it runs only in
  `check-unit` when the header probe passes, which CI's
  GitHub-Actions path does and a guarded local run does not.
  Inside the file there is no test-name or count floor, so
  deleting a test is green wherever the program runs at all (the
  host Makefile's missing floor is that file's finding; the
  absence of any pin here is this one's). The multi-disc join is
  worth keeping, but it is bought with the other fifteen tests'
  reduced-set presence.
- **Harness details.** `writeFile` truncates an existing file
  before chmod, so a fixture path that already exists is silently
  replaced rather than failing; `mkdirs` follows symlinks in
  every component. The Joey64-slot case does
  `joey.replace(joey.find(…), …)` with no check that the needle
  was found — a fixture edit that renames the slot makes the
  test throw or corrupt the string instead of failing on the
  rule it names. `refusal()`'s user-dir argument is keyed on
  origin inside the helper, so a case cannot present a user
  definition parsed with the wrong or empty folder (finding 4).

## Cleared

Exact ids, order, origins and error count for the presented load;
image-first duplicate refusal; safe mode dropping user
definitions and both ports in one load with no errors; extension
lowercasing, dot-adding and dedupe in file order; systems
lowercasing; hook stated/unstated with the preload default;
display, SDL, rotation mode, first-frame timeout, close step and
grace, and exit key on the standalone fixture; the libretro
frontend's core-info flag, info dir, linked hook, quit step,
default timeout, core file name and frontend lookup; package, id
and `emu:<id>` lookups with empty and unknown keys; visibility
for not-family, too-little-RAM, unknown facts and an allow-list;
installed for missing, non-executable, executable and no-entry;
argv substitution keeping a spaced path one argument, a missing
variable named in the error, and `--config={config}` expansion;
core naming for Android, plain, bare, empty and path-like names;
core-info value reading across CRLF, indentation, unquoted values
and near-miss keys; the multi-disc `.m3u` join in both directions
and the no-info-file empty result; config rotation's default and
named file, the 90-degree settings in order, and its refusal
family; browser `{url}` kept, dropped, and refused in env,
embedded, non-browser and non-app shapes.

## Gaps

Base extract only: the suite was built with the gtest stand-in
and run here, not through the host Makefile, CMake or CI, and not
on a device; the reduced-set absence is by construction from the
closure row and Makefile rules, not an observed guarded run. The
temp-dir failure shape was not executed — this VM runs as root,
which is precisely the privileged case — and is assessed from
`makeTempDir`'s empty-string return and the unchecked roots.
Mutation evidence is one combined run of 15, not each isolated.
Tip assessed by diff; the clean-close test added there was not
run. Extract cleaned up.
