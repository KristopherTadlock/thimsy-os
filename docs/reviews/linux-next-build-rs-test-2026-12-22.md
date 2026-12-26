# Adversarial review: `installer/engine/crates/thimsy-engine/src/tests/build.rs` (1,651 lines, 17 tests)

Reviewed at queue base `373eaef6`. Byte-identical at current linux-next
`6a4f8450` and on PR #164 (`af0ddc04`, does not touch it). The only subject
delta at tip is a `job.rs` refactor of `strip_atomic_tmp` onto
`util::strip_pid_tmp`, which fixes none of the findings below. Review
only; no fixes. Deduped, not re-raised: flash integrity self-asserted by
workspace `job.json`, flash.rs journal/slot/boot-verification and
device-binding findings, `app_state.dart` confirmation-binding gaps.

Run evidence: `cargo test --locked -p thimsy-engine --lib tests::build::`
at base in this VM: **17 passed, 0 failed** (403 s of test time under
contention — every test pays `good_fixture()`'s probe build plus its own
builds). CI wiring is real: `installer.yml` runs `cargo test --workspace
--locked` with and without `test-hooks` on ubuntu/windows/macos. What
differs per OS is what is compiled in — see finding 3.

## Architecture verdict

This is the installer's synthetic end-to-end suite: one encrypted split
7z → PAC → six build ops → publish, then flash planning, fake-`spd_dump`
flashing, clean, and space checks. It is broad and often exact —
protected-partition refusals, missing-part naming, interrupted-assembly
re-extraction, and short-read/write flash failures are genuinely pinned.
The false confidence concentrates in three places: the expected image
hash is learned from the code under test, the fixture is a single tiny
shape (one Linux/heavy/SPD/archive7z/single-package/unique-ID device),
and the fake device is derived from the image being flashed. Several
production paths that only exist outside that shape — catalog split
packages, duplicate PAC entry IDs, plain-file sources, Windows flashing —
have no coverage here or, as far as grep shows, anywhere.

## High

1. **The reference hash is self-generated; it certifies whatever the
   build produces.** `good_fixture()` builds once with a zero reference,
   scrapes the actual output sha256 out of the `HashMismatch` error, and
   rebuilds the fixture naming that hash as `reference_sha256`
   (`:258-267`, manifest `:164`). Every `rec.sha256 == fx.expected_sha`
   assertion (`:275`, `:375`, `:400`, `:421`, `:467`, `:817`, `:1553`, …)
   is then tautological for output correctness, and because each CI OS
   learns its own hash, a platform-specific byte divergence (padding,
   ordering, timestamps) passes everywhere while the shipped package's
   reference is a cross-platform invariant. The only independent content
   oracle is the spot-check at `:279-300`: both vendor_boot slots,
   version, odm exact, CRCs via production `pac::crc16_arc` — and only
   the *prefix* of system (`sys[..fx.system.len()]`, `:295`). Never
   asserted: alias (despite the "strings set" comment), `{release}`
   expansion (`job.rs:1267-1270`), untouched entries
   (FDL/FDL2/ProdNV/BOOT/Persist/UserData/cfg), untouched LP partition
   `vendor_a`, system tail zero-fill or grown capacity, LP metadata
   beyond what `read_partition` traverses. Corrupting any of those, or
   growing by the wrong amount while still fitting, is adopted as
   "expected" and passes all 17 tests. There is no golden hash or golden
   image anywhere in the file.
2. **PAC and super fixtures are built by the production code they test;
   no external format anchor.** `build_pac` (`testutil.rs:21-54`) writes
   header/entry fields at exactly the offsets `Pac::open` reads and
   computes both CRCs with production `crc16_arc` over production's
   assumed ranges; the test re-verifies with the same function and ranges
   (`:299-300`). The CRC function is anchored by a known vector in
   `pac.rs`, but CRC placement/ranges and entry layout are not: if the
   real BP_R2 layout differed (hi/lo words swapped, CRC2 covering a
   different span), fixture and parser would agree and real firmware
   would fail. All fixture offsets/sizes are <4 GiB, so the hi words are
   always zero — the 64-bit path real >4 GiB images need is untested
   here. `build_super` builds metadata via production `write_metadata`
   and assertions read back via production `read_partition`, with
   geometry/header zero except magic/sizes: divergence from real liblp
   (geometry checksum, backup geometry/metadata location, header
   minor/flags) is structurally invisible — the fixture super is exactly
   the subset of liblp the code already understands.
   `config_xml_with_table` likewise emits one minimal dialect
   (`IDAlias`≡`ID`, `Flag` always 1, `CheckFlag` always 0, `Size` always
   `0x0`), so `Config::parse` is only tested against XML shaped like the
   generator.
3. **Windows — an "automated" install platform — has zero fake-flash
   coverage, and macOS coverage is illusory.** Both flash tests are
   `#[cfg(unix)]` (`:834`, `:1209`) and the fake is a shebang Python
   script with no `.exe` form, while `locate()` appends the host exe
   suffix (`tools.rs:30`) — it cannot run on Windows even if the cfg
   were dropped. CI runs the suite on windows-latest, but there the two
   largest flash-execution tests simply don't exist. Where they do run
   they force `host: Host::Linux` (`:251`, `:861`, `:1235`), so macOS CI
   exercises the Linux-host path; `Host::Windows`/`Host::Macos` tool
   interaction (WindowsWait parsing, driver-ensure, job-object child
   tying, CRLF output, `.exe` lookup) is never driven end-to-end, only
   fed synthetic lines in `flash.rs` unit tests. The real RG Cube catalog
   says `windows: automated, linux: automated, macos: untested` — the
   platform with the most bespoke tool interaction is the one with no
   fake. `installer/tests/e2e.sh` doesn't compensate: no workflow
   references it and it needs real firmware/package inputs.
4. **The fake's "device" is derived from the image being flashed —
   table and base checks are circular, and backup content is never
   asserted.** `pac_entries()` reads `../job.json` → the job's own PAC;
   `partition_list` hands back that PAC's own `<Partitions>` table and
   `read_device` returns the PAC entry's bytes zero-padded
   (`installer/tests/fake-tools/spd_dump:70-126`). The happy-path
   "partition table matches" (`:907-909`) and update base check
   (`:1246-1259`) pass by construction: they prove the engine compares,
   not that it compares against anything independent. Only
   `FAKE_SPD_PARTS` (super resized, error table) and
   `FAKE_SPD_UPDATE_MISMATCH` (one flipped byte) break the circle, in
   those two shapes only — no missing/extra/duplicate partitions, no
   case/attribute-order variation. Backup assertions check length ==
   1 MiB (`:891-897`, `:968-973`), never content: a backup of the wrong
   partition's bytes, padded to size, passes. The successful-flash log
   assertions are substrings for super's hash, `partition_list`, and
   `erase_part metadata` (`:875-881`, `:935`): vendor_boot/boot content
   hashes, FDL contents/addresses, `erase_part userdata`, write order,
   and `reset` are never asserted, so a reordered invocation or wrong
   non-super file contents sail through (the plan and `SpdWatch` watcher
   mitigate dropped writes, not these).
5. **Catalog-published split packages are never built, cached, cleaned,
   or space-checked.** The fixture catalog publishes one package file,
   one `file://` URL, exact `approx_size` (`:169`, `:196-197`). Picked/
   folder split packages are tested thoroughly, but catalog
   `Package.parts` mode is not: `fetch::cached_package` /
   `download_package` / `forget_package` with parts (`fetch.rs:368`,
   `:493`, `:528`), FAT32 largest-file `approx_size / parts.len()`
   (`job.rs:143-150`), clean's known-file list for parts
   (`job.rs:873-889`), and `delete_downloads` after a split download are
   all unexercised; `tests/fetch_http.rs` also uses `parts: vec![]`.
   Downloading/forgetting only the first catalog part passes green.
6. **Duplicate PAC entry IDs and multiple backups/base entries are
   absent — and a comment/code divergence hides there.** Fixture IDs are
   unique (`:89-99`), one backup (`prodnv`), one base entry (`BOOT`),
   and the two vendor slots contain identical bytes (`:93-94`), so
   swapping them passes. Production explicitly supports repeated IDs
   (`Write.index`, "IDs can repeat, e.g. two `UBOOTLoader`s",
   `flash.rs:49-56`), with index-sensitive unpacking
   (`flash.rs:1308-1309`), base-hash lookup (`flash.rs:467,487`), and
   entry hashing — none exercised end-to-end with duplicates. Worse,
   `pac_delta`'s comment says "Every entry with this ID or file name
   (e.g. both slots)" but the code `.find()`s only the first match
   (`job.rs:1256-1261`); the fixture avoids the question by emitting
   separate steps for `VENDORBOOT` and `VENDORBOOT_B` (`:156-157`), so a
   real package relying on the comment would leave the second entry
   unpatched with every test green.

## Medium-high

7. **Single tiny shape vs real firmware scale and structure.** One
   device, one buildable profile (`light` exists only to be refused),
   `Host::Linux` for every build, method always `spd`, source always
   encrypted split `archive7z`. The PAC is ~12 MiB; system 3.5 MiB at
   zstd level 3 vs production 2.08 GB at level 19 (`pack.rs:101-122`);
   package ~4 MiB vs ~2 GiB asset limit / 1 GB parts; the 8 MiB
   streaming chunk (`util.rs:9`) exceeds every member except super, so
   multi-chunk member/entry paths, tar octal size limits, and >2 GiB
   span arithmetic are unexercised. Content is incompressible noise with
   tiny same-length edits: deltas never change length, zstd/7z never
   actually compress, no sparse/zero regions. Super is 3 single-extent
   MiB-aligned partitions with huge grow slack; neither group-limit nor
   device-limit binding is asserted through a build. The hand-written
   catalog/manifest are a simplified dialect: no package `parts`, no
   `unchecked_partitions`/`partition_list_4k`/`wait_seconds` (the real
   Cube needs `partition_list_4k: true`, so the fixture flash runs the
   opposite `partition_list` branch from the flagship device; the `_4k`
   command is never exercised through the fake), `min_installer` taken
   from the production constant itself (`:152`, so a wrong bump is
   auto-adopted), `pac_set_info` using a `{profile}` template where
   `pack` writes literals, older-package shapes never appearing.
8. **`source.kind = "file"`, `job::prepare_source`, and `flash::prepare`
   have no end-to-end coverage.** The `"file"` source branch and
   unknown-kind error (`job.rs:657-665`) never run; `prepare_source`
   (`job.rs:426`, always `archive::extract_one` regardless of kind) and
   `flash::prepare` (`flash.rs:1453` — lock/reference order, space
   check, result counts, `prepared.json` reuse) appear untested in the
   extract. Breaking plain-file source copying or `prepare`'s
   result/locking while leaving `flash()` working passes green.
9. **Failed rebuilds and publish interruption never prove the last good
   job survives.** Failure cases use fresh workspaces (tampered archive
   `:492-503`, unusable pick `:555-583`, unavailable profile
   `:823-832`). No case builds a good job, rebuilds with a
   damaged/wrong package or failing op, and asserts the previous image,
   `job.json`, `plan.json`, and flashability are unchanged. Publish
   order — flash scratch removed, working image renamed over the final
   path, then `job.json`/`plan.json` written (`job.rs:743-770`) — is
   untested under interruption; `plan.json` is never read or asserted
   anywhere in the suite; downloaded-package deletion happens before
   validation (`job.rs:710-715`) with retry-after-validation-failure
   under `delete_downloads=true` unasserted. Truncating the previous
   image at build start or writing a wrong `plan.json` passes if
   successful builds still finish.
10. **The fake accepts almost any command line, so invocation
    regressions pass.** Its arg loop validates almost nothing:
    `--wait`/`keep_charge`/`timeout`/`blk_size` values are logged
    unchecked (a regression to `--wait 0` is invisible; `FAKE_SPD_NO_DEVICE`
    exits regardless of wait), `fdl` checks only a non-empty file, never
    the load address, commands may appear in any order/duplicated/before
    any `fdl`/after `reset` (`reset` isn't terminal), `erase_part`/
    `write_part` accept any name, and `read_part`'s offset argument is
    unpacked, ignored, and not even logged — so the `:1248` assertion
    proves read size, not offset. Confirmations are case-insensitive and
    whitespace-stripped where the real tool's exactness is unknown. In
    the other direction, `FAKE_SPD_BIG_READ_FAIL` models the tool
    exiting 1 on a refused large read, but the bundled patched
    `spd_dump` now retries internally at 4 KB
    (`installer/tools/spd_dump.patch`), so the engine's whole-run
    slow-retry path is tested against behaviour the shipped tool no
    longer exhibits; the fake also never emits the patched tool's extra
    stderr lines, never splits the prompt across reads, and emits LF
    only.

## Medium

11. **Space-check oracle copies the production formula; `approx_size`
    is exact in the fixture.** Expected values are transcribed from
    `resolve::space`/`Space::need` (`:510-552`, `:1460-1478`), so a
    wrong space model cannot be noticed — actual flash footprint
    (unpacked writes + whole-partition backups + base read-backs) is
    never measured against the estimate. The fixture sets `approx_size`
    to the package's exact byte size (`:168-197`) while production
    treats it as an unchecked estimate for the pre-download space and
    FAT32 decisions (`job.rs:142-176`): an underestimated catalog
    approving a build that fills the disk is exactly what this fixture
    cannot represent. Several assertions are inequalities where exact
    values are available (`need >= downloads`, `:513`, `:538-546`), and
    `not_enough_space_is_reported_before_anything_is_written` never
    builds or asserts the filesystem unchanged — production creates
    work/out/cache directories before the space check
    (`job.rs:554-579`), so the title overstates what is proven.
12. **Import precedence and combined imports are untested against
    competing sources.** Production precedence is picked → folder →
    cached → download, with bundled build dirs appended
    (`job.rs:81-101`, `:518`); the suite tests each source in isolation,
    never competing valid packages, never picked firmware + picked
    package together, never folder package with `delete_downloads=true`
    (must be preserved) or cached package with it (must be forgotten).
    Cache-reuse evidence is one log line containing "already downloaded"
    (`:321-327`) with origins still present — it does not prove nothing
    was re-downloaded. Reversing picked/folder precedence passes green.
13. **Build-op variants are only the happy real-package shape.** All six
    ops execute once in expected form (`:155-163`). Missing: `lp_write`
    of a plain/non-`@system` artifact, unpack size/hash mismatch and
    truncated zstd, LP delta output shrinking/growing vs capacity, ops
    addressed by entry file name, grow hitting group/device limits
    through a build. (Manifest validation itself is well covered in
    `tests/package.rs`; this is `run_op` execution.)
14. **Two timing couplings: a 0.5 s race and a potential 300 s hang.**
    `FAKE_SPD_NO_PROMPT` pacing is a fixed `time.sleep(0.5)` after each
    logged write and `:1123` asserts ≤1 `write_part` logged — under
    loaded parallel CI a starved reader thread makes the fake log a
    second write and the test fails spuriously; the sleep is
    load-bearing, not synchronisation. The restart scenarios queue
    exactly 3 scans then fall back to a permanently-present device
    (`:996-1005`); one extra `scan_ids()` consumption in a regression
    makes `wait_for_restart` poll until the production 300 s
    `wait_seconds` timeout, turning a quick failure into a CI hang — the
    fixture doesn't shrink `wait_seconds`. `FAKE_SPD_WAIT` is never used
    here, so prompt-stays-up-while-waiting and kill-during-wait have no
    unit coverage.
15. **Clean's backup kind is vacuous in the all-kinds test;
    atomicity/normalisation weak.** `clean_removes_only_what_the_engine_made`
    builds but never flashes, so no backup runs exist when it cleans
    `["downloads","scratch","image","backup"]` (`:1423-1442`) — breaking
    backup-kind removal entirely passes. Clean-by-path with one valid +
    one invalid path (production promises nothing is removed,
    `job.rs:1066-1085`) is untested; only the invalid path alone is.
    `same_path` normalisation (`./`, `../`, symlinks), missing-workspace
    clean, and multiple devices/profiles are absent; total freed bytes
    and completeness of removal are asserted only for selected files.

## Medium-low / low

- Mega-test coupling: each flash test is ~370 lines of sequential
  scenarios sharing one job dir, accumulated backup runs with
  exact-count assertions, and `job.json` edited/restored in place
  (`:1131-1144`); first failure masks later scenarios, none can be run
  alone. Test env is additive only (`cmd.envs(test_env())`,
  `tools.rs:499`): a developer shell with `FAKE_SPD_*` exported
  silently corrupts every unit flash. `CHILD_PID` is one global atomic
  shared by parallel tool-running tests (`tools.rs:314`) — the cancel
  path can kill the wrong test's fake; `tests/tools.rs:245` sets
  `THIMSY_TOOLS_DIR` and never unsets it.
- Flash-plan safety branches not isolated: other protected names
  (`miscdata`, `nvram`, `nvdata`, `calinv`) never in a recipe; a
  non-protected backed-up partition being written/erased is untested,
  so removing the `backed_up` check (`flash.rs:176-187`) passes because
  prodnv is already name-protected; only `writes_full.pop()` tests
  shown-list mismatch, not `writes_update`/extra/case/order.
- Weak assertions: dry run checked by `commands[0]` substring only
  (`:705-707`) and later "changes nothing" by unwrap success
  (`:1347-1352`); backup progress asserted `done < total` with no
  final/monotonic assertion (`:926-934`); no-prompt count `<= 1`
  allows zero (`:1123`); job record device/profile/bytes/entries
  completeness and `plan.json` unasserted (`:274-319`).
- Determinism claim narrower than it reads: rebuild is same workspace/
  host/seconds later with cache reuse. `good_fixture` does prove
  cross-tempdir determinism (probe hash must match a second fixture's
  output) — but per finding 1 that proves deterministic, not correct;
  package tar/zstd/7z/delta byte-determinism is never asserted, each
  `fixture()` recomputes hashes from whatever bytes it just made.
  `bundle::write`/`delta::make` same-code oracles are mitigated (the
  shipped producer is this code) except `write_package` bypasses
  `bundle::make`, so split-parts production, `MAX_ASSET` boundary, and
  part hashing are never produced by the fixture, and the plain-ustar
  claim is never checked against an external tar.
- Suite cost: 17 tests, each paying a probe build in `good_fixture()`
  plus its own builds; 403 s test time in this VM under contention.
  Nothing guards the count — if this module stopped being collected,
  the engine suite would still pass.

## Cleared

All six build ops execute in one realistic flow with exact vendor/odm
contents and stage ordering; picked/folder/renamed/split packages and
missing/`.crdownload` part naming are unusually thorough;
interrupted-assembly re-extraction and already-unpacked reuse are
directly simulated (hand-written `state.json` shapes match the
production writer exactly); tamper cases (archive volume, picked
package, import PAC, built image) are caught via independently computed
hashes; flash-plan lists/FDL bases are hard-coded literals, not derived
from plan code; protected persist/prodnv and unchecked-partition rules
are strong; fixture YAML/JSON pass through the same strict parsers as
production, so schema renames would be caught; thread-local test hooks
(`TOOLS_DIR`/`ENV`/`DEVICES`/`SCANS`/`PROBE`) are correctly per-thread
and don't leak across tests even on panic; prompt protocol fidelity
(stdout, no newline, flushed; EOF/wrong answer exits before the
operation) and `!log.exists()` "tool never spawned" assertions are
sound. Adjacent suites mitigate some non-E2E gaps: manifest validation
(`tests/package.rs`), HTTP resume/errors (`tests/fetch_http.rs`), LP
grow/replace (`tests/lp.rs`), PAC parsing/CRC vector (`tests/pac.rs`).

## Refactors, leverage order

1. Independent expected image: golden hash for the fixture (regenerated
   only via a script that prints the diff) plus full untouched-entry /
   `vendor_a` / system-tail / alias assertions — kills finding 1 and
   makes cross-platform byte divergence visible.
2. External format anchors: one captured real PAC header/entry table
   and liblp metadata sample (or byte-level golden) parsed by
   production code; a >4 GiB-offset fixture entry.
3. Windows fake: a compiled or `.exe`-wrapped fake `spd_dump` so the
   flash tests run on windows-latest with `Host::Windows`; assert backup
   contents and the full ordered invocation log.
4. Second fixture shape: catalog split package, plain-file source,
   duplicate entry IDs with distinct slot contents, two backups/two
   base entries, `partition_list_4k` + unchecked partitions — the real
   Cube's shape, at least structurally.
5. Failed-rebuild preservation test (good job → damaged rebuild →
   image/job/plan unchanged and still flashable) and `plan.json`
   assertions.
6. Fake strictness: validate wait/keep_charge values, FDL addresses,
   command order/terminal reset, read offsets (log them); align
   big-read-fail with the patched tool's internal retry; replace the
   0.5 s sleep with synchronisation and shrink `wait_seconds` in the
   fixture catalog.
7. Space oracle from measured footprint of a real build+flash in the
   fixture, with `approx_size` deliberately wrong in both directions.

## Gaps

Static review plus the run above; no device, no real firmware/package,
no Windows/macOS run (cfg and host claims by reading `installer.yml` and
the code), no mutation runs executed — "mutation passes" claims are by
reading. Whether `flash::prepare`/`prepare_source` are covered outside
the engine extract (app/CLI tests) was checked by grep in the extract
only.
