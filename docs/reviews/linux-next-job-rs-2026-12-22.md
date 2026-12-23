# Adversarial review: `installer/engine/crates/thimsy-engine/src/job.rs`

Reviewed at queue base `373eaef6` (1,335 lines). Current linux-next
`975da983` changes only `strip_atomic_tmp` (+3/−14, delegating to
`util::strip_pid_tmp`); it fixes none of the findings below. PR #164
(`af0ddc04`) doesn't touch the file. Review only — no fixes, no merges.
Deduped against the main adversarial, flash, sdcard, storage, app-state,
catalog and build.rs-test reviews; extensions are marked. Static review;
no code executed, no device run.

Already filed, not re-raised: clean deleting through symlinked parents
(incl. the publish `flash/` removal at `:749`); flash integrity
self-asserted by workspace `job.json`; `PacDelta` patching only the
first matching entry despite its "every entry" comment (`:1256-1261`,
build.rs-test #6); publish-interruption / delete-before-validation /
`prepare_source` / FAT32-estimate being *untested* (build.rs-test
#8/#9/#11 — findings 1–3 below are the production failure modes those
gaps hide).

## Architecture verdict

The pipeline's spine is sound: workspace lock held for the whole build,
picked/folder package opened and verified before any download, source
container and final image both hash-checked, interrupted assembly
re-extracts rather than re-applying ops. The weakness is boundaries.
This is a god-module — space accounting (`:35-259`), workspace
lock/layout (`:261-328`), job record + image hashing (`:331-392`),
bundled-build discovery (`:396-424`), maintainer `prepare_source`
(`:426-464`), build orchestration (`:485-777`), clean/GC (`:850-1125`),
op execution (`:1133-1282`) — with a dependency cycle: `job` calls
`flash::rescue_old_backups`/`DEVICE_INFO` (`:747,1027,1094`) while
`flash` calls `job::lock_workspace/workspace_of/hash_image/load_job`.
Neither is a lower layer. Space and clean accounting are second,
divergent re-derivations of decisions `build`/`fetch`/`catalog` make
elsewhere (finding 3, and the duplication list under Medium-low), which
is exactly where they disagree with production behaviour.

## Medium-high

1. **Publish has no commit point; a late failure destroys the last
   good job.** `:743-770`. Order: rescue backups → delete `flash/`
   (`:746-751`) → `rename(working, final_path)` overwriting the previous
   image (`:752`) → write `job.json` (`:767`) → `plan.json` via
   non-atomic `fs::write` (`:768`) → reset state (`:769`). Crash, power
   loss or ENOSPC between `:752` and `:767` leaves the new image
   described by the old `job.json` (same path, old sha/entries): flash
   fail-closes on the hash mismatch, so neither old nor new build is
   flashable and the old image is gone. Failure at `:768`/`:769`
   inverts it — `Err` returned for a build that is published and
   flashable, with state still `assembling=true`, so the next build
   re-extracts from scratch. The image is never `sync_all`ed before
   rename/`job.json` (ops mutate it in place; `write_atomic` syncs only
   the JSON), so power loss after a reported success can leave a synced
   `job.json` describing bytes the disk never kept. `flash/` scratch is
   deleted before the rename is known to succeed (on Windows the rename
   also fails if the old image is open/read-only, after `flash/` is
   already gone).

2. **`delete_downloads` deletes inputs before their last use.**
   `:686-691,696-713` vs the documented "as soon as its last use is
   done" (`:29-30`). Source parts go immediately after extraction, but
   any assemble/validate failure leaves `assembling=true`, forcing
   re-extraction on retry — needing the just-deleted parts. The
   downloaded package goes after assemble but *before* validation, so a
   reference-hash mismatch also forces re-download. Offline, or with a
   manual/no-URL download, the retry is impossible despite every byte
   having been local at the start. Inverse leak: on extracted-reuse or
   unpacked-import builds `parts` is empty, so cached source downloads
   are never deleted and the option silently does nothing for the
   largest cache resident. Deletion failures are silent:
   `remove_download` (`:838-847`) ignores `remove_file` and marker
   errors (a stale `.ok` plus a later same-size file is then trusted by
   fetch's marker check), and "Deleted {what}" is logged unconditionally
   while `forget_package` ignores all errors.

3. **`check_space` is not bound to what `build` does — false refusals
   and false OKs.** `:143-222,516-572`.
   - Bundled imports invisible: `build` appends `bundled_build_dirs()`
     (`:518`) and finds package/unpacked firmware there, but calls
     `check_space` with `opts.imports` only; the standalone `space`
     command has the same gap. A bundled package/firmware is accounted
     as a fresh download.
   - Existing workspace state uncredited: already-extracted working
     image, resumable `.partial` bytes, existing final image/`flash/`
     contents. `need = max(build, flash)` counts the finished image +
     flash extra as new bytes on every rebuild/resume (≈15.8 GB free
     demanded for the RG Cube container alone), so a tight-disk second
     build is refused forever — and cleaning scratch to make room
     deletes the extracted image, making the next attempt need more.
   - Cached counted by size only (`:178`): no `.ok` marker/hash, unlike
     `fetch::is_verified`. A same-size corrupt part reduces `need`,
     then `cache.get` deletes and re-downloads it mid-build. A test
     enshrines this (copies a part without marker, asserts cached).
   - FAT32 largest-file is an equal-split guess:
     `approx_size / parts.len()` (`:150`) — uneven parts or a low
     estimate pass the gate and fail after writing ~4 GiB; picked
     in-place files never written to the workspace are counted, causing
     false FAT32 refusals. A not-yet-downloaded package is sized by
     unchecked catalog `approx_size` with no re-check after download.
   - Unvalidated inputs: unknown/unpublished `profile` returns a
     possibly-`ok` verdict (only the device is checked, `:163`), and a
     `locate_package` error is swallowed by `.ok()` (`:169`) and
     reported as a download, so `space` approves a build that will
     immediately fail. `imported` double-counts cached-and-imported
     parts (the cap at `:187` fixes `need`, not the reported figure).

## Medium

4. **Catalog-controlled path components are joined unsanitised; `clean`
   is the destructive amplifier.** `:442,466-468,481-483,557,178,
   838-840,982,1097-1100`. `catalog.rs` plain-checks package and
   Linux-image file names but not source part files, `source.contains`,
   or device/profile IDs. A catalog (bundled typo or user-supplied
   `--catalog`) with `contains: "../../x"` or a traversing
   device/profile ID makes build extract/mutate outside the workspace
   and `clean` `remove_dir_all` `work`/`flash`/`out`/`backup` under an
   arbitrary directory. Same seam: `kind` is never validated and
   `parts` may be empty, so `kind:"file"` with no parts panics on
   `parts[0]` (`:658`), and an unknown kind is rejected at `:665` only
   after all parts were downloaded. `job_dir` `"{device}-{profile}"` is
   also ambiguous (`a-b`+`c` vs `a`+`b-c` share one job dir/state/
   `job.json`) and collides case-insensitively on Windows/macOS; the
   flat cache namespace has no uniqueness/reserved-suffix check, so a
   package file named like another profile's — or `x.ok`/`x.partial` —
   cross-talks, and a wrong-profile cached package that fails open is
   then deleted by the `inspect_err(forget_package)` path (`:597`).

5. **Predictable temp/plan paths follow pre-planted symlinks and
   truncate outside the workspace** *(extension of the filed
   clean-symlink finding from deletion to writing)*. `:631-663,768`,
   `prepare_source` `:448-462`. Extraction writes the predictable
   `work/<stem>.partial` via `File::create`, following a planted link
   and truncating its target; `rename(tmp, working)` then installs the
   symlink itself as `working`, so ops mutate the external target in
   place. `plan.json` uses plain `fs::write` (`:768`) unlike
   `job.json`/`state.json`'s exclusive-temp `write_atomic`.
   `work`/`out` are `create_dir_all` with no link check; a hardlink at
   `working` likewise lets assemble mutate e.g. the previous final
   image before validation.

6. **Unbounded work/memory from the package manifest.**
   `:698-707,1159-1266`. The manifest is capped at 1 MiB, but op count,
   member count and delta sizes are not: ~200 KB of `pac_fix_crc` ops
   is ~10k whole-image (7.7 GB) CRC passes, each op re-opening/
   re-parsing the PAC. `read_member` (`:1160-1164`, "patches are
   small") reads a delta member whole with no bound; `LpDelta`/
   `PacDelta` additionally hold current partition/entry + patch +
   output simultaneously — naming the super entry is multiple GB
   before any bound is consulted, and `delta::apply` pre-allocates
   from the patch header's claimed target size. The package is unsigned
   and fetched from a `latest` URL or picked, so a broken/hostile
   package OOMs or stalls the installer with no cancel point in the op
   loop. Contrast `LpWrite`, which streams. Smaller same shape: tar
   member count and package part count (every part opened at once by
   `MultiVolume::open_spans`) uncapped — EMFILE territory.

7. **`clean` silently reports success on partial/no work.**
   `:949-1125`. Items are snapshotted once (`:1073`); the `flash`
   scratch item precedes the legacy `flash/backup` backup item, so
   deleting scratch first rescues the backup to
   `backup/run-…-recovered` (`:1092-1095`) and the snapshotted backup
   item then no longer exists and is skipped (`:1089`) —
   `clean --scratch --backup`, or listing both paths explicitly, leaves
   the rescued NV/calibration backups in place, returns `Ok`, and
   under-reports `freed`; only a second clean lists them. If `flash/`
   contains *only* `backup/`, scratch bytes compute to 0 and no scratch
   item is listed, so `--scratch` never performs the promised rescue.
   A mid-loop IO error aborts after earlier items are deleted,
   discarding the freed count and any record of what went. Swallowed
   errors make "nothing to clean" indistinguishable from "couldn't
   look": `read_dir` failures flattened, `dir_size` errors → 0,
   zero-byte dirs omitted by `bytes > 0` gates (so an empty `out/` is
   never listed and `--image` leaves `job.json` pointing at a missing
   image), unknown `kinds` strings ignored (`Ok(0)`), missing workspace
   with no paths `Ok(0)`. Marker/sidecar/`job.json` removal failures
   are ignored. Orphans are never cleanable: job folders for
   devices/profiles removed from a newer catalog, orphan `.ok` markers,
   `state.json`/`plan.json`, `prepare_source`'s `source/` tree.

8. **Resume state is unbound; wrong-but-right-size inputs shadow
   correct ones with no fallback.** `:386-390,564,617-638,670-694`.
   `State` is two booleans — no source sha, container size, catalog
   version or package identity — and reuse checks only
   `assembling==false && working.exists()`, not size/hash/regular-file.
   After a catalog update changes the container, or the working file is
   truncated/bit-rotted/hand-copied, the next build skips extraction
   and hashing ("Firmware already unpacked") and runs ops on whatever
   is there; only the final reference hash catches it, late, with a
   "delete the jobs folder" hint instead of self-healing re-extract.
   Similarly `find_unpacked` accepts by name+size: a stale same-size
   PAC in the import folder (or picked alongside correct parts) is
   copied, hash-mismatches with an error naming neither the file used
   nor a remedy, and every retry loops identically — source parts are
   never fetched as a fallback. A corrupt folder/bundled package
   likewise shadows cache and download forever (the leftover
   `thimsy-build` next to an updated app); only a corrupt *cached*
   package self-heals, and even then the run fails rather than
   re-downloading in-run (`:586-600`).

9. **Duplicated knowledge that can diverge.** Cache naming:
   `cache_kind`'s suffix table (`:914-943`), `remove_download`
   reconstructing `<file>.ok` via public `cache.dir` (`:838-847`), and
   clean reconstructing `.ok`/`.partial.json` sidecars (`:1102-1112`)
   re-derive `fetch`'s private `marker_for`/`sidecar`/`forget_package`;
   there is no `Cache::forget_artifact`. Catalog traversal:
   `known_files` (`:873-889`), `resolve::space`, `largest_file`/
   `from_imports`/`check_space` each walk source/package/linux
   differently (known-files includes the Linux image, space excludes
   it). Hint strings duplicated verbatim between `check_space` and
   `space_error`/`not_enough` — divergence breaks i18n lookup for one
   copy. `prepare_source` extract→hash→rename duplicates build's
   extract branch minus lock/space/kind-dispatch; the `"unpacked"` and
   `"file"` copy branches duplicate each other; `HashingReader`
   (`:1145-1158`) duplicates `package::verify`'s hash loop instead of
   living in `util`; `job::hash_image` vs `sdcard::hash_image` are
   same-named, different semantics. `cleanable` hard-codes cache
   naming, job subdirs and flash backup layout, so any layout change
   must be mirrored here or clean silently leaves (or mishandles) it.

## Medium-low

10. **Package identity: absent manifest device/profile is accepted.**
    `:520-532,753-766`. `Want{device, profile, source_sha256}` only
    rejects a manifest device/profile that is *present and different*;
    both are optional (older packages). Source sha ties the package to
    the firmware, not the profile, so a picked/folder package built for
    another profile of the same device, fields omitted, builds and the
    `JobRecord` records the *selected* profile. Current `dev pack`
    writes both fields — a legacy-package hole, not the main path.

11. **`prepare_source` (maintainer): no lock, no space check, downloads
    before checking existing output.** `:426-464`. It shares `cache/`
    with build/clean and writes `source/<contains>` via a fixed
    `.partial`, so concurrent runs race; all parts are fetched before
    the existing output is hash-checked, so a valid source on disk still
    triggers a full re-download and fails offline; output identity is
    filename-only in a shared `source/` dir, so two devices with the
    same `contains` overwrite each other; a hash mismatch leaves the
    `.partial` behind, which `clean` never lists.

12. **Job record is not relocatable; relative paths lock the wrong
    place.** `:319-328,556,759,1127-1131`. `JobRecord.image` is the
    path as constructed from the caller's workspace string; `load_job`
    never rebases to `<dir>/out/<output_name>`, so moving/renaming the
    workspace (or building relative, flashing from another cwd) makes
    flash report the image missing beside its own `job.json`.
    `workspace_of("jobs/dev-heavy")` returns `""`, so the flash lock
    targets `./.thimsy.lock` or errors, defeating build/flash/clean
    exclusion for relative job paths. No schema version; all fields
    `pub`, no invariant constructor.

13. **Small-file reads unbounded where a seam exists; stringly API;
    test false confidence.** `load_job`/`load_state`/clean's
    `device.json` info use bare `fs::read` (`:470-475,1027-1029,
    1127-1131`): a planted FIFO blocks (for `state.json`, while holding
    the workspace lock), a huge file OOMs — in `cleanable`, a dry-run.
    `util::read_small_regular` already does capped no-follow
    non-blocking reads for exactly this. `dir_size` (`:860-870`)
    recurses unboundedly over backup trees; `cache_kind`'s legacy check
    is O(cache × known) with per-entry allocation. `CleanItem.kind`/
    `SpaceCheck.reason` are `&'static str` mirrored by hand in Dart,
    `cleanable` returns `Vec` not `Result`, and the public surface
    (`locate_package`, `from_imports`, `PackageAt`, `bundled_build_dirs`,
    `output_name`, `LOCK_FILE`, …) exceeds use; `BuildOptions.overrides`
    is dead surface, always refused. Tests: 2 inline unit tests
    (`cache_kind` temp shapes against one known name; `build_dirs_near`
    macOS asserted by `contains` + first element, so dropping the
    `../thimsy-build` candidate passes, no Windows-shaped path);
    everything else rides on `tests/build.rs`'s one fixture shape and
    regenerable protocol goldens. CI wiring is real (cargo test on
    ubuntu/windows/macos), but there is no direct test of
    `locate_package`/`from_imports`/`workspace_of`/`hash_image`/
    corrupt-or-legacy `load_job`, and no fault-injection seam — direct
    `fs::`, concrete `Cache`, `env`/`current_exe`, lock-retry sleep.
    Mutation escapes by reading: finding 7's combined clean, finding
    3's cached-size-only (enshrined) / bundled / unknown-profile space,
    `from_imports` copied-vs-in-place swap, corrupt `state.json` and
    extracted-reuse, clean partial failure, ENOSPC at
    extract/assemble/publish, cross-process lock contention.

## Low

- Validate stage proves less than its name (`:716-728`): super
  metadata re-parsed only for `LpWrite`/`LpGrow`; no PAC CRC, config or
  flash-plan feasibility check, so a package patching a never-written
  entry builds "successfully" and fails only at flash (final reference
  hash bounds byte correctness). `LpWrite` hash-checks after writing +
  zero-filling, never checks trailing zstd data beyond `unpack.size`;
  op entry/partition existence and `PacSetInfo` limits are discovered
  mid-assemble instead of at package-open. `JobRecord.release` records
  manifest release only while `{release}` expansion falls back to
  catalog release — record and image can disagree. `plan.json` is read
  by nothing.
- `lock_workspace` creates the workspace before validation and leaves
  `.thimsy.lock` forever (never cleanable); busy latency up to ~2 s.
  `THIMSY_BUILD_DIR` is pushed unfiltered (not `is_dir`-checked) and
  duplicates are possible across bundled candidates. Clean precision
  asymmetry: cache entries are allowlisted, but job `work`/`flash`/
  `out` and everything under `backup/` are deleted wholesale including
  user files placed there; `freed` excludes markers/sidecars deleted
  alongside and is listing-time `dir_size`, not bytes actually freed.
  Unchecked `u64` sums in space/clean accounting vs `util::add` for
  untrusted offsets.

## Refactors, leverage order

1. **Extract a `workspace` layer below both `job` and `flash`**:
   layout, lock, `JobRecord`/`load_job` (relative image path, capped
   read, version), state journal bound to source+package identity.
   Breaks the cycle; both depend down. Publish becomes a commit
   protocol there: sync image, rename to a new name, write `job.json`
   last (or keep previous image until the record lands).
2. **Provider-based clean**: `fetch::Cache` owns cache
   classification/forget/markers, `flash` exposes backup items, `job`
   exposes work/out items; merge with explicit rescue-vs-delete
   ordering (finding 7). One `Catalog::cache_files()`.
3. **Single resolved-inputs value shared by `check_space` and
   `build`**: imports+bundled, located package, unpacked source,
   verified-cached status (marker+hash), real sizes, existing
   workspace credit — computed once, profile validated, space a pure
   function over it + `disk::Probe`.
4. **Split the file** along the responsibility lines; default
   `pub(crate)`; enums for clean kind/space reason with serde renames
   matching the protocol strings.
5. **Reuse seams**: `read_small_regular` for the JSON reads,
   `HashingReader` into `util`, one extract-to-temp helper, shared hint
   constants, catalog validation of every name that becomes a path.
6. **Tests at the seams**: table-driven space/locate/from-imports,
   combined-kinds clean incl. legacy backup, legacy/corrupt record,
   `workspace_of` shapes, exact `build_dirs_near` lists, one
   fault-injection pass (read-only dirs, truncated working file,
   catalog change between runs, publish interruption).

## Checked / cleared

Overrides rejected before resolve; unavailable profile refused;
picked/folder package opened before downloads, members size+sha
verified; source container sha checked after extract/copy for all
kinds; final image must equal manifest `reference_sha256` with
per-entry hashes from the same pass (`hash_image` ranges bounds-checked
in `util`); super metadata re-parsed after `LpWrite`/`LpGrow`; delta
in/out hashes enforced, `PacDelta` output must match entry size;
workspace lock held for whole build/clean, `Busy` code, fork-window
retry; `assembling` journaled before ops; corrupt/missing `state.json`
defaults to re-extract; extraction via `.partial` + rename;
`delete_downloads` never deletes picked/folder originals; clean path
allowlist validated under the lock before any deletion, unknown cache
files preserved, final-component symlinks unlinked not followed,
backups not counted as scratch; package precedence
picked → folder (incl. bundled) → cache → download is deliberate and
messaged; no `cfg` in the file — platform sits behind `disk::probe`,
`Host` and `fs4`; `state.json`/`job.json` via `write_atomic`; manifest
≤1 MiB, PAC entry count/bounds, LP geometry checks in subjects.

## Gaps

Static review only: no tests run, no mutation runs executed (escapes by
reading), no device/real firmware, no crafted catalog/package/workspace
PoC. Dedupe by prior report text. Tip delta verified by diff; PR #164
non-touch verified by diff.
