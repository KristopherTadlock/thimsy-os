# Adversarial review: `nano/test/unit/NanoM64Library_test.cpp`

Reviewed at queue base `373eaef6` (1,070 lines, 30 tests). Current
linux-next `5567085d` adds 14 lines to the test (one `M64GameKey`
alias test) and +7/−2 to the subject (`gameKey` storage prefixes via
the `StorageNames` seam); neither touches the findings below. PR #164
(`af0ddc04`) touches neither file. Review only — no fixes. Deduped
against the `NanoM64Library.cpp` review: its production findings are
cited where this suite would pass them green, not re-raised. Run
evidence: standalone ASan+UBSan build of the base closure, **30/30
passed**; seven subject mutations rebuilt and run (below). The CI
harness (`tests/unit/test_nano_units.py` `test_m64library`) builds
plain `-Wall -Wextra -Werror`, no sanitizers, skips green without
zlib headers, and name-pins **29 of 30** tests — the unpinned one is
`M64Run.AGameStartedAmongTheCoversLeavesTheRestForLater`, so deleting
it (or it silently not running) stays green; the only count check is
the regex `\d+ tests, 0 failed`.

## Verdict

One of the better Nano suites: a real owner's cfg fixture kept byte
for byte, an independent MD5 reference (not just self-consistency),
exact added-section text, and whole-run scenarios on a scratch tree
with failure knobs (unreadable cfg/file, failed write, dropped final
record, card out). False confidence concentrates where the fixtures
are always well-formed and the `Box` fake is more faithful than
production: hostile zips, duplicate identities, the cache actually
being used, and anything the caller in `NanoMenuRomSeed.cpp` wires
up (that TU is not linked here).

## Medium-high

1. **The cache-hit path is unproven — deleting it passes 30/30**
   (mutation-verified). The one cache assertion (`:816-820`, chmod 0
   then re-run) cannot distinguish hit from rescan: as root the file
   still reads and rescans to the same result; as a normal user the
   rescan fails, the file is "unknown", its section is kept, and the
   outcome is still `kUnchanged` with no writes. `M64Cache` itself
   is a round-trip (`cacheText(parseCache(cacheText(c)))` equal,
   `:295-297`) with spot checks — a writer/reader pair that agreed
   on a wrong field order or dropped a field symmetrically would
   pass, and no golden cache text pins the on-disk format Nano
   must read back across versions. Malformed-content validation
   (empty size/mtime, non-hex MD5, country overflow, control chars
   in hex-decoded names — `NanoM64Library.cpp` review finding 12)
   has exactly one case: a trailing `garbage\tline`.

2. **Zip fixtures are always well-formed, so the zip reader's
   acceptance checks are untested.** `nano_test_zip.h` even provides
   a `fakeCrc` knob; this suite never uses it (`member()` at
   `:95-100` can't set it). No CRC/usize/local-vs-central mismatch,
   no EOCD-in-comment, no duplicate entries, no unsupported method
   (only the encrypted flag, `:267-276`), no short (<232-byte) zip,
   no control-character or empty/`roms/` entry names. Deleting the
   control-name filter and deleting the 128 MB/1 GB caps both pass
   30/30 (mutation-verified). This is why the subject review's
   findings 2, 5, 10, 11 (corrupt entry seeded under a wrong MD5,
   comment-EOCD cached `U`, small zip `N`, name breaking the cfg)
   all pass this suite green.

3. **Duplicate identity is never presented.** No duplicate MD5
   wants (same game plain + zipped, two folders), no duplicate cfg
   sections, no multi-ROM zip through `syncLibrary` (the two-entry
   zip at `:242` is scan-only, so per-entry naming/art in wants is
   unexercised), no same-file-different-tree-grant URI. Deleting
   the duplicate-section (`twice`) handling passes 30/30
   (mutation-verified). Subject findings 9, 16, 17, 20 (case-folded
   `gameKey` collision, wrong representative/art for duplicates,
   exact-text `appFiles`, first-vs-last duplicate cover cleanup)
   are all outside the fixture shapes.

4. **The running/stop guards are tested only at entry, and the
   cover-window behaviour is pinned as intended.**
   `NotWhileTheAppRunsOrAGameIsInFront` sets `runningPkgs`/`stopNow`
   before the run; deleting the pre-write `env.running` recheck in
   `syncLibrary` passes 30/30 (mutation-verified).
   `AGameStartedAmongTheCoversLeavesTheRestForLater` stops during
   covers and asserts the cfg *is* written — correct for a game
   coming to front per review54, but it means the suite enshrines
   writing after the guard trips, and the app-starting-during-covers
   case (subject finding 1, the header's "written only while the
   app is not running") has no counterpart test with `running`
   flipping mid-cover-loop. `Box`'s booleans are instantaneous;
   nothing models the app saving between read and write except
   `stillAsRead` unit cases with a fake reader.

## Medium

- **Walk shape is one level deep and well-behaved.** Subfolder
  depth 1 only; deleting the `kMaxDepth` limit passes 30/30
  (mutation-verified). No unreadable root folder (subject finding
  3: treated as deleted — the `unreadable` knob at `:753` fakes
  per-file scan failure, bypassing real `opendir` failure), no
  FIFO/device/symlinked-dir, no tab/newline filename, no
  same-path-in-two-folders. (Hidden-file skip *is* pinned:
  removing it fails a test.)
- **Pending-record coverage is add/update only.** Deleting
  `pendingRecord`'s removed-sections loop passes 30/30
  (mutation-verified); `APendingRecord...` hand-builds the pending
  record instead of taking it from a real interrupted run, and
  `dropFinalRecord` (`:748-749`) models the drop by string-matching
  `\tP\t` in the fake, so a record-format change silently changes
  what the test simulates.
- **Self-oracles in the fixtures.** `md5Of` is `RomMd5::plain`
  (`:78`; mitigated by the independent-reference test), `want()`
  builds wants with `namesFor`/`documentUri`/`parseHeader`
  (`:391-402`), merge output is verified by re-parsing with
  `parseCfg` (`section()`, `:406-414`), `games` maps are keyed by
  `gameKey()` itself (`:792-795`), and record/cache are round-trip
  equalities. The exact added-section text and owner-prefix checks
  anchor the merge; names/URIs/keys have no golden vectors except
  the one Mario section and the owner's two URIs.
- **`Box` fake fidelity.** `pathOf` maps every non-primary volume
  to the same card tree (`:712`), so volume identity conflation is
  inexpressible; cache/record are in-memory strings (no partial
  write, no 32 MiB caller cap, no persistence across processes);
  `writeApp` is a plain `put` (production is temp+rename with
  owner/label via `sdWriteAppFile`, untested); `backup` first-only
  is the fake's own policy; `writeArt`'s files/-must-exist rule is
  modelled but the retry-after-write path it forces is never
  asserted as such, and retry failure / `readAll` failure /
  `removeArt` failure / backup failure / cfg-too-big outcomes are
  never driven. Optional `LibEnv` functions are always set, so
  the unchecked-required-function trap (subject finding 14) is
  inexpressible. The production caller (`m64Library` in
  `NanoMenuRomSeed.cpp`: property-based stop, `emulatorRunning`,
  file paths, priority lowering) is not linked at all.
- **Merge branches untested:** artName change with signature
  clearing, `forgot` cover cleanup for a want that never returns,
  `X` record for a game whose file vanishes and returns, `gone`
  via "looked at, holds another game now" (`walk.keys` hit) as
  opposed to ENOENT, header name containing a newline being
  cleared from wants, 64DD disk through a whole run (only
  `listCountry` unit), cover source replaced same size+mtime
  (subject finding 8), truncated-magic cover accepted.
- **Header/name edges:** `javaString` surrogate/overlong cases are
  good; `parseHeader` with `n` between 0 and `kHeaderSize` only at
  `kHeaderSize-1`; `namesFor` no square-bracket-only, nested
  groups, or title-only-whitespace cases; `documentOf`/`urlDecode`
  malformed URIs, `+` decoding, `..` segments untested (subject
  findings 9/17); `gameKey` at base only happy paths (tip adds
  aliases, still no malformed).

## Checked / cleared

- Independent MD5 reference incl. odd-length `.v64`/`.n64` stale-byte
  behaviour; byte-order equivalence; country table incl. `0xFF`;
  64DD known/unknown ID; ten-miss zip cutoff at exactly 9 vs 10;
  encrypted-entry and cut-zip `U`; stop during plain scan; owner
  cfg byte-preservation and URI agreement; merge add/update/
  takeover/removal/batch-reset/pending add-update; save-folder
  equivalence across USA/Japan/blank/slash names; fresh install,
  card-out, unreadable cfg/file, failed write retry, dropped final
  record, app-downloaded cover kept, cover renewal on source
  change; hidden-file skip (mutation fails).
- Wiring: genuinely built and run in CI via `test_nano_units.py`
  (29/30 name-pinned, above); subject also in Android.bp unit
  closure. No sanitizers in the CI build; zlib absence skips green.

## Refactors, in leverage order

1. Pin the 30th test name (and assert the count) in
   `test_m64library`; add a golden cache/record text so format
   drift fails, and a cache-hit test that can tell hit from rescan
   (count scans via the `env.scan` knob).
2. Hostile-zip fixture set using the existing `fakeCrc` knob plus
   hand-patched EOCD/comment/duplicate/local-header cases; assert
   caps and control-name rejection with small patched sizes.
3. Duplicate-identity scenarios: plain+zip same MD5 through a run,
   duplicate cfg sections, multi-ROM zip naming/art, same file
   under two tree grants.
4. Mid-run guard flips: `running` turning true during covers,
   pending removal interrupted, backup/retry/removeArt failures.
5. Walk hostility: unreadable root folder, depth boundary,
   FIFO/symlink-dir, tab in filename; malformed cache/record/URI
   tables.

## Gaps

Static review plus local sanitized run and seven mutations at base;
no device/app run, app behaviour from the header's source notes,
dedupe by prior report text. CI execution traced from
`test_nano_units.py`, not a live CI run.
