# Adversarial review: `nano/test/unit/NanoEmuSync_test.cpp`

Queue base `373eaef6` (723 lines, 40 tests). At current
`linux-next` tip `b7f38abd` the only delta is commit `dad300a1`
(a DS player the user installs is an ordinary app): the
`drastic` item leaves `items()` in `NanoEmuSync.cpp` and
`"drastic"` leaves `EveryShippedEmulatorKeepsItsAppSettings`
here. Every finding below stands at tip. Review only — no
fixes, no merges.

Deduped against the `NanoSdMove.cpp` review (card-side sync
following symlinks out of `emulator_config`, adopted-card
identity, planted `native` link — the executor's findings, not
re-filed), the `NanoEmuDefs.cpp` / `test_emulator_defs.py`
reviews (definition-table identity), and the recurring
test-suite themes already on PR #160 (no count floor,
self-oracle fixtures, hand-copied tables). Items below are
new or the EmuSync instance that materially extends those.

Evidence: full read of the test file, `NanoEmuSync.h` (247
lines) and `NanoEmuSync.cpp` (668 lines) at base, tip copies
of both, build wiring (`nano/build/sources.txt` `[test-unit]`
lists both files; `nano/CMakeLists.txt` one program per
`test/unit/*_test.cpp`, ASan/UBSan on; CI `host-tests.yml`
runs `tests/run.sh cxx`, whose check-unit includes this
suite). No build, mutation run, or device run: a local
execution-risk notice on the fetched tree barred compiling or
running its code this session, so deletable-branch claims are
from reading, and the suite's pass state is CI's, not
re-observed here.

## Architecture verdict

This is one of the stronger suites in the queue. The subject
is exactly the right shape — pure decisions (`decide`,
`planSplit`, `planWhole`, merges, repointing) in a host-tested
unit with no Android code — and the tests pin behaviour, not
implementation: card-wins semantics, deletion propagation,
CRLF/BOM handling in both merges, comment ownership in
scummvm.ini, the Dolphin sysDirectoryVersion incident (test
43) end to end, and the internal-only plans. Several tests
read as incident reports, which is what a sync engine that
can delete settings on both sides needs.

The weakness is the boundary between "the shapes the author
imagined" and "the shapes a card, a PC edit, or a corrupt
file actually produce". Every fixture is synthetic and
well-formed in the dialect the parser already accepts. The
three parsers that face untrusted text — `baseLoad`,
`isJsonList`/`mergeById`, `repoint` — are tested only with
inputs that are either clean or obviously garbage, and each
has a middle band (lexically invalid but structurally
plausible) where it silently does the wrong thing with
deletion-grade consequences. The `items()` table, which
decides what gets copied and deleted where, is pinned only
by emulator name.

## Findings (new / materially extended only)

### Medium-high

1. **`isJsonList` is a bracket matcher, not a JSON check, so
   a lexically broken card copy of `layouts.json` still goes
   into WatermelonDS** (subject `jsonValueEnd` /
   `jsonList`, `NanoEmuSync.cpp:486-535`; tests
   `ABrokenCardCopyNeverEmptiesTheAppsLayouts` `:391-413`,
   `MergeByIdReadsTheListAsJson` `:347-371`). A bare word is
   a "value": `jsonValueEnd` scans until `,]}:` or space, so
   `[abc]`, `[truex]`, `[01]`, `[1e]` and `[{'id':'x'}]` all
   satisfy `isJsonList`. The header's contract is that
   WatermelonDS reads anything that is not a JSON list as no
   layouts and its next save writes only what is new — Gson
   rejects every one of those, so `cardListBroken` returns
   false, the broken card copy wins, and the layouts are
   lost exactly as the guard exists to prevent. Wrong-shape
   valid JSON is the same hole: `[1,2]`, `[null]`, `[[ ]]`
   are lists, but not lists of layout objects. Every "bad"
   fixture in the tests is structurally broken (truncated,
   trailing comma, object instead of list); none is
   lexically broken or wrong-shaped, so the whole middle
   band is unpinned. Fix: validate entries as objects with
   string ids (or run a real JSON parse for the validity
   question), and add lexical/wrong-shape fixtures.

2. **`baseLoad` accepts corrupt lines as a base, and a
   corrupt base drives deletions** (subject
   `NanoEmuSync.cpp:299-313`; test `BaseRoundTrips`
   `:40-47`). Numbers parse with `atoll`/`strtoull` and no
   validation: `key\t12x\t-5junk\t9` loads as `{12,-5,9}`,
   `key\tx\ty\tz` as `{0,0,0}` — states that are neither
   "absent" (-1) nor anything the sync wrote. `decide` then
   sees both sides changed from a base that never existed
   and can return `DeleteApp`/`DeleteCard` for files nobody
   deleted. Duplicate keys silently last-win, extra tab
   fields are absorbed into the hash parse, an overflowing
   hash wraps, and a key with no `\x1f` structure is accepted
   as-is. The test's only garbage cases are lines with too
   few tabs, which are the one shape the loader does reject.
   A base file truncated or garbled by a card pull is
   precisely the mass-deletion scenario the subject's header
   says is treated as never-synced; at this layer it is not.
   Fix: strict whole-field numeric parsing, reject the line
   (or the file) on any malformation, pin it with fixtures.

3. **The `items()` table is pinned by emulator name only;
   most rows can be deleted, retargeted, or un-skipped
   green** (`EveryShippedEmulatorKeepsItsAppSettings`
   `:131-137`, `Paths` `:49-62`). The suite asserts each
   emulator appears at least once and pins two paths
   (vita3k `config.yml`, scummvm.ini). Deleting any one of
   joey64's seven rows, m64plus's `files/Profiles`,
   watermelonds' `controller_config.json`, or hakux's
   `controllers.json` passes; so does a typo in any `pkg`
   except vita3k/scummvm, flipping `media` on any other row,
   dropping seedlessds's `skip {"backup","savestates"}`
   (its saves/states then sync as settings), or clearing
   retroarch's `many` (the pre-launch check then waits on
   hundreds of profiles). `Paths` itself is vacuous if its
   two `rel` strings are renamed — the loop simply never
   matches, with no found-assertion (scummvm.ini is partly
   backstopped by the games count, vita3k by
   `TheirSettingsFilesStillFollowTheCard`). No uniqueness
   check on `(emu, rel)` either: a duplicated row syncs and
   deletes twice. This table is the deletion authority for
   27 rows; it wants an exact pin or per-row invariants
   (unique key, `rel` relative and `..`-free, `pkg` shape,
   skip/many/games/byId only where intended). The
   hand-copied emulator list also drifts the other way: it
   caught the tip's drastic removal only because that commit
   edited both files.

### Medium

4. **`repoint` matches `emulator_config` as a prefix, so
   sibling folders are rewritten; the plain `:emulator_config`
   form and lowercase encodings are unpinned** (subject
   `:382-402`; tests `:123-129,170-191,415-432`). The
   `kAfter` check is `compare(end, len, "/emulator_config")`,
   so `/storage/AAAA-1111/emulator_config_backup/x` and
   `%3Aemulator_config2` naming an absent card are repointed
   to this card — a folder that is not the sync folder,
   rewritten in a settings file. Conversely
   `:emulator_config` (the unencoded grant form in
   `kAfter`) has no fixture, and neither do lowercase
   `%3aemulator_config` / `%2f` spellings a PC-edited file
   can carry (`%2F` handling accepts `f`, the suffix check
   does not accept `%3a`). Mixed present/absent ids in one
   text, a 32-hex volume id, and `absent` false for every id
   are also unpresented. Fix: require a boundary after
   `emulator_config` (`/`, `%2F`, quote, end), pin the
   encoding variants.

5. **Merge identity is textual where the apps' identity is
   semantic** (`mergeById`/`jsonId` subject `:537-578`,
   `mergeGames`/`iniSections` `:446-484`; tests
   `:203-286,319-389`). `jsonId` compares the raw string
   bytes lowercased: an id written `"a\u0062"` and `"ab"`
   are different entries here and the same UUID to Gson, so
   a duplicate layout is appended; duplicate `"id"` keys in
   one object resolve first-wins here, last-wins in Gson; a
   non-string id is "no id" and dedupes by exact text only.
   The `replaced` flag (which decides the `.bak`) is
   unpinned for a second app entry reusing an id, and fires
   on pure reformatting of the same entry, since comparison
   is by text. On the ini side, `[sky ]` vs `[sky]` are
   different sections here (name taken verbatim, only case
   folded), so a game can be appended twice; duplicate game
   sections within the app copy, an empty `[]` section, and
   `[dig] trailing` are unpresented. None of these need a
   hostile file — a PC editor or a Gson version change
   produces them.

6. **`unpackedTogether`'s false-positive band is untested:
   the user's own profile in the burst window is left out of
   sync** (subject `:592-607`; test
   `ProfilesAnAppUnpackedAreLeftOut` `:460-470`). The plan
   takes the densest minute plus the next, so a profile the
   user added or edited within ~2 minutes of RetroArch's
   unpack is classified as unpacked and never synced — by
   design, but the boundary is nowhere pinned: exactly
   `minCount` (50) vs 49, a custom `minCount`, two separate
   bursts (only the largest is returned; the second burst
   syncs as user files), unsorted input, and epoch/negative
   mtimes (`t / 60` truncates toward zero, so pre-1970 and
   FAT-epoch stamps bucket inconsistently). The one fixture
   is 300 files over 30 s with the user's files far away —
   the easy centre of the distribution.

7. **Plan functions: unpresented state combinations include
   ones where a leftover or a copy is silently dropped**
   (`planSplit`/`planWhole` subject `:122-152`; tests
   `:590-723`). `folderDir && leftover` plans `linkRest`
   and ignores the `.nanomove` leftover entirely;
   `folderLink && folderDir` precedence is unpinned;
   `parentThere=false, mayMake=true, wantCopy=true` plans
   nothing, copy included. `planWhole` for `OwnCardFolder`
   with the card out still returns `leftOnCard` (no
   `cardOut`), and `Internal`/`Unset` are only tested with
   the card in. `wholeReturnFolder` covers 5 of 9 `Spot`
   pairs. `staysInternal` is case-sensitive (`HDD` does not
   match `hdd`) with no fixture deciding whether that is
   intended for names that round-trip through a FAT card,
   and the internal/linked overlap check runs only on the
   hakuX row, not every split row. `EveryEntryHasItsFolders`
   dereferences `t.emu[0]` before checking it, so the test
   itself is the crash if a row is ever null.

### Medium-low / low

- **`skipFile` branches deletable green:** `com.facebook.`,
  `com.crashlytics`, empty name, and `~` have no fixture
  (`:139-150`); case variants (`.BAK`, `.Tmp`) sync as
  settings, undecided by any test; prefix boundaries
  (`com.google.evil`, `FirebaseHeartBeatX`) unpinned.
- **`hash` is pinned only as nonzero and `a != b`**
  (`:472-475`): a hash of the first byte only, or one that
  stops at an embedded NUL, passes — yet the hash is what
  distinguishes a FAT time-shift from a real edit. Pin known
  vectors including embedded NUL and a suffix difference.
- **`decide` corners:** base absent on both sides with one
  side appearing, `preferApp` with a base present beyond the
  one case, and states other than -1 for absent (e.g. -2
  reads as deleted-card) are unpinned (`:11-38`).
- **`treeUris`:** result order is by pattern, not text
  position (content:// before /saf/ wherever they occur);
  double-decoding turns a literal `%3A` in a folder name
  into the volume colon; empty path and `..` path segments
  are returned unvalidated for the consumer to handle
  (`:434-458`).
- **`cardGroupsFrom` / `linkFormFor`:** `"1\n"`, `" 1"`,
  `"01"` all read as not-published; `groups` values other
  than -1/0/1 and a `current` link naming a different card
  are unpinned (`:98-121`). A 32-hex volume id never appears
  in a path fixture.
- **Dolphin local keys:** duplicate entries beyond the
  16-iteration guard in `dropLocalKeys`, `keepLocalKeys`
  when the card text has no `</map>` (the app's entry is
  silently dropped), and an earlier attribute value
  containing `>` (entry not recognised) are unpresented
  (`:485-557`).
- **No count floor and no real-app fixtures:** deleting a
  whole `TEST` is green in CI as far as this file shows
  (recurring PR #160 theme), and every fixture is
  hand-written in the parser's own dialect — no captured
  SharedPreferences XML, scummvm.ini, or layouts.json from
  the actual apps, so dialect drift in the apps is caught
  only on device.

## Checked and cleared

- The suite is wired in and runs in CI: `[test-unit]` in
  `sources.txt`, one sanitized program per test file in
  CMake, `tests/run.sh cxx` in `host-tests.yml`. It is not
  one of the queue's orphaned suites.
- `decide`'s core matrix (never-synced card-wins, preferApp,
  both-changed, both deletion directions, delete-vs-edit)
  is fully pinned; the merge tests pin byte-level outcomes
  including BOM/CRLF/comment ownership, not just section
  presence.
- `mergeById` structural rejection (trailing comma, missing
  comma, trailing text, mismatched brackets, quotes inside
  strings) and the `replaced`/`.bak` decision for the
  presented shapes are genuinely covered.
- Volume-id forms (short, 32-hex, UUID, misplaced dashes,
  35/37 chars) and both card path forms with the
  per-package link-form matrix are thorough.
- The internal-only tests pin the safety property that
  matters (hakuX disk and Azahar/Vita3K folders never follow
  the card; return folder never replaces existing files) for
  the presented states.
- Tip delta is consistent: drastic row and test expectation
  removed together; nothing else in either file moved.

## Refactors, in leverage order

1. Make the three text parsers fail closed and pin the
   middle band: strict `baseLoad`, object-shaped
   `isJsonList`, boundary-checked `repoint` — each with
   lexical/corrupt fixtures, since all three guard
   deletions or layout loss.
2. Pin `items()` exactly (or by invariant per row) so the
   deletion authority cannot drift row by row; assert the
   `Paths` loop actually matched.
3. Semantic identity in the merges: unescape JSON ids,
   trim ini section names, decide duplicate-key/section
   rules — or document text-identity as the contract and
   pin its consequences.
4. Boundary fixtures for `unpackedTogether` and the plan
   state combinations, plus a test-count floor for the
   suite.

## Gaps

- No build, mutation, or device run this session (local
  execution-risk notice on the fetched tree); deletable-
  branch and parser-acceptance claims are from reading the
  subject code, and CI pass state was not re-observed.
- Consumers of `treeUris`, `decide`, and the plan outputs
  (`NanoSdMove.cpp` and friends) were read only through the
  prior `NanoSdMove` review's findings, not re-traced here;
  whether a `..` grant path or a dropped leftover is
  reachable end to end is that file's review, still queued
  separately as `NanoEmuSync.cpp` itself (668 lines).
- Real app file dialects (Gson layouts, ScummVM ini writer,
  SharedPreferences XML) taken from the subject's comments,
  not from captured samples.
