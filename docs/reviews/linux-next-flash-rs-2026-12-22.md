# Adversarial review: `installer/engine/crates/thimsy-engine/src/flash.rs`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,406 lines). The file is byte-identical at
current linux-next `8fabee35` and on PR #164 (`af0ddc04`), so every finding
applies unchanged to both. Deduped against PR #160: the already-filed HIGH
"installer flash integrity self-asserted by workspace job.json" (with its
prepared-stamp sibling), catalog-URL scheme / unbounded package download,
installer e2e-not-in-CI, clean-symlink siblings at `flash.rs:828,1584`, and
fastboot-from-PATH are cited where relevant, not re-raised as new.

## Architecture verdict

This is not a disk writer; it is the Unisoc (`spd`) flashing orchestrator:
plan construction from catalog recipe + PAC config (`spd_plan`), unpacking and
hash-checking partition files, driving the bundled `spd_dump` with
prompt-by-prompt confirmations withheld until the device's partition table,
full-size NV backups, and (update mode) base-image hashes check out, plus
Windows driver-wait diagnosis, a slow-read retry, backup-run management, and
an ad-hoc fastboot `unlock`. The pre-write gate is genuinely strong (see
Checked/cleared). The weaknesses are after and around it: nothing verifies
what was actually written or erased, there is no journal/slot strategy if the
run stops halfway, the plan validates partition *names* against the recipe
but not sizes, duplicates, erase/never-write partition sets, or name safety
as host paths, and neither flash nor unlock is bound to a specific physical
device. Generic entry points (`Mode`, `FlashOptions`, catalog `method`)
suggest a shared flashing abstraction, but `flash()` hard-codes the SPD
plan/invocation/output parser and rejects other methods; there is no shared
plan-validation/readback core for future fastboot/QDL/SP Flash paths.

## Medium-high

### 1. No journal, slot preservation, or boot verification; "still recoverable" is not guaranteed
Writes run in PAC order, both A/B copies are overwritten in one run,
userdata/metadata are erased immediately after the writes, and no durable
progress journal is kept (`:313-361,1521-1573`). Power loss, USB removal,
host crash, or cancellation leaves a mixed firmware set; interruption while
writing a boot-area loader (`splloader`/`splloader_bak`, themselves
unchecked partitions) can lose download-mode recovery itself, contradicting
the post-check error claim "still recoverable from download mode"
(`:1729-1743`). Erasing userdata before any readback/boot verification also
destroys the fallback state if the new firmware does not boot. No
battery-level or bootloader-unlock-state check exists in this path.

### 2. Flash/unlock target is not bound to a specific device
SPD flashing waits for any answering download-mode device — the invocation
carries no VID/PID, serial, or unit selector (`:313-368`) — and FDL loaders
are sent and NV/calibration backups read before the layout check gates the
first write (`:320-346,1683-1712`). That check compares only a subset of
partition names and MiB sizes (`:380-410`): extra partitions, order/offsets,
duplicate names, total capacity, PAC product, and serial are ignored, and
`REST_OF_DISK` matches any userdata size. Two same-layout units attached, or
the wrong unit in download mode, can be erased/flashed; a wrong Unisoc
device receives loader code and has device-unique data dumped before
rejection. Automated unlock is the same shape: bare
`fastboot flashing unlock` (`:1748-1778`), no `-s <serial>` or product check,
success by exit status only — the wrong fastboot device gets wiped. (The
fastboot-from-PATH half is already filed; the unscoped target is the
extension. The automated-unlock branch also has no test at all, despite five
catalog devices using it.)

## Medium

### 3. No post-write verification; erases and reset are unverified
Success requires only `spd_dump` exit status, prompt count, and
`load_partition` lines reporting `target == written == image size`
(`:348-361,1076-1185,1574-1587`). Written partitions are never read back and
hashed, `erase_partition` lines are ignored after the initial
write-before-checked guard, `SpdWatch::finish` checks writes only, and
`reset` has no completion check. Silent device/USB/tool corruption, a
skipped erase, or a failed reset reports as a successful install, after
which `flash/` is deleted. Update mode already demonstrates partition
readback/hash checking for base images, so the mechanism exists.

### 4. Image size is never checked against destination partition capacity
The plan records each write/base image's PAC-entry size and separately the
partition MiB for device-table comparison, but never compares them
(`:142-167,255-292`). An oversized write is discovered only when `spd_dump`
reaches it — after earlier partitions may already be written — or is
truncated/overflows depending on tool/device behavior. The same applies to
update-base reads larger than their partitions, and to non-block-aligned
sizes. A smaller-than-partition image likewise has no explicit
tail-clearing/padding policy in this file, so stale tail bytes' fate is
whatever the tool does.

### 5. Erase list and never_write are not cross-checked as partition sets
Erases are checked only against the hard-coded `PROTECTED` names and
backed-up partitions (`:169-190`) — not against partitions belonging to
`never_write` entries, nor against partitions also being written, and
duplicate erases are accepted. A recipe error adding `isedata`, `sysdumpdb`,
or `blackbox` to `erase_full` passes plan checks and erases
device-unique/diagnostic data; adding `super` writes it then erases it.
Conversely `never_write` is entry-based: a second PAC entry mapping to a
never-write entry's partition writes that partition unless the name is in
`PROTECTED` or was backed up. The shipped RG Cube recipe is correct today;
the plan is the only guard for the next recipe.

### 6. PAC partition names are used as host paths without validation
Backup and update-base partition names come from the PAC XML config and are
interpolated into output paths before the device-table check is approved
(`:84-86,126-145,255-285,297-355,903-947,1597-1600`). A crafted PAC (which
the known self-asserted-integrity finding makes reachable) with a base block
like `x/../../../../victim` makes `close_backup_run` delete `victim.img`
outside the backup run — cleanup that runs after every attempt, including a
failed one (`:1556-1557`) — and a crafted backup name can get an existing
`.img` renamed to `.img.incomplete` by `finish_backups`, or make
`spd_dump read_part` write device-read data outside the run folder. Names
with separators, leading dashes, commas, or Windows-reserved components get
no plan-level rejection. Write-partition traversal additionally requires the
recipe list to contain the name; backup/base traversal does not.

### 7. Confirmation prompts are not bound to a specific operation
Only prompt zero triggers the device/backup/base checks; every later prompt
is auto-answered "yes" on the substring `Answer "yes"` alone
(`:313-372,1696-1715`). The engine never verifies prompts correspond in
order to planned writes/erases. An extra prompt from a changed/forked
`spd_dump` — repartitioning, formatting, another destructive operation —
consumes a confirmation, after which a planned operation can fail for lack
of an answer mid-sequence. Write-order and erase-before-write deviations
after the first confirmation are not rejected by `SpdWatch`, and unplanned
`writing:`/`reading:` progress lines are silently ignored (`:1045-1050,
1106-1108`); only a later `load_partition:` line errors.

### 8. Backups are validated by length only, kept plaintext with default permissions
A backup file of exactly the expected size passes even if it is zeros, stale
data, or the wrong partition's contents (`:328-337,903-947,1597-1610`): no
content sanity check, no backup hash manifest, no explicit fsync, no
restrictive permissions. Host power loss or silent read corruption leaves an
apparently complete but useless NV/calibration backup, retained indefinitely
in a workspace other local users/sync software can read — including backups
read from a wrong device before rejection. If `.img.incomplete` already
exists, a wrong-size backup is left under the normal `.img` name.

## Medium-low

- **Duplicate/colliding partitions and files are not rejected**
  (`:122-167,231-292,297-355,1038-1185,1304-1400`). Two entries mapping to
  the same partition, or names differing only by case, collide in
  `file_for`, backup filenames, or `check-<partition>.img`: duplicate writes
  unpack to one host file so both device writes can receive the second
  image, duplicate backups/base reads overwrite each other while length
  checks pass, and `SpdWatch` finds only the first matching write so
  `finish()` can report failure after writes/erases/reset already happened.
  FDL filenames can collide with partition filenames.
- **FDL extraction is not tied to the paired PAC entry** (`:113-121,
  1304-1307`). The load address comes from the first matching config entry,
  but `ready_files` extracts `p.find(id)`, which matches entry file name
  *or* ID, first data-bearing match. An earlier unrelated entry whose file
  name is `FDL` is extracted, hash-checks against itself, and is loaded at
  the real FDL's address. The plan retains entry index for writes but not
  for FDLs.
- **Verified files can be swapped before `spd_dump` reads them**
  (extension of the known prepared-stamp finding). Partition files are
  hashed, then flashing may wait up to the recipe's 300 s for the device;
  `spd_dump` later opens them by path with no rehash or fd pinning
  (`:1289-1410,1515-1556`). The workspace lock excludes cooperating engine
  processes, not other local writers or sync tools.
- **No graceful cancellation between operations** (`:1627-1745`). There is
  no cancel state that withholds the next confirmation while letting the
  current write finish; killing the engine/app (signal path in `tools.rs`)
  kills `spd_dump` immediately, potentially mid-partition.
- **Test oracle is circular; Windows path integration-untested.** The fake
  `spd_dump` derives the "device" table and base-readback bytes from the
  job's own PAC (`installer/tests/fake-tools/spd_dump:83-127`), so
  `check_device`/`check_base` success is true by construction except for
  minimal env-var fault tables; duplicate/case-variant device partitions are
  never fed through `flash()`. `flash()` on Windows — the primary host for
  the RG Cube — never runs in tests (the end-to-end tests are
  `#[cfg(unix)]`); only the wait-line parser is unit-tested. The fake has no
  modes for erase/reset/FDL failure, missing partition-list file,
  full-size-wrong-content backup, or hang.

## Low

- Slow-read retry classification is overbroad (`:1048-1055,1557-1567,
  1722-1728`): any connected `ToolFailed` before approval with the table
  file present and a read unfinished retries at 4 KB, and the warning
  asserts "Nothing was written" from `checked == false` alone. First-attempt
  backup problems are discarded when the retry succeeds.
- Restart wait identifies the device only by VID/PID and can miss a
  disconnect/reconnect between 500 ms polls, waiting the full timeout and
  misreporting that the device stayed in the loader; each phase gets the
  full `wait_seconds` (`:691-745,1540-1548`).
- A Windows `libusb can't open it` line does not itself stop the wait, so a
  known-unusable device can wait the full recipe timeout (`:512-575`).
- Free-space estimate undercounts re-unpacking a present exact-size corrupt
  file (needs a same-size `.part`) and probes `job_dir` even if `flash/` or
  `backup/` is a symlink to another volume (`:1311-1345`). Fails safe,
  before device writes.
- Overflow-prone size arithmetic: unchecked `part.mib << 20` and `u64` sums
  (`:138,1028-1045,1316,1331`); a wrapped backup size could make length
  checks pass on a truncated backup in a crafted-table scenario, and backup
  reads happen before table approval.
- Dry run is a command preview, not a preflight (`:1468-1496`): it returns
  success before reference/image verification, locking, driver/tool checks,
  or preparation, and shows a backup-run path that is regenerated for the
  real run.
- Progress denominator omits FDL loading, erases, and reset, so it can hit
  100% before userdata erasure; base-check images are deleted even after
  failure, removing diagnostic evidence (`:1028-1045,1557-1587`).
- `rescue_old_backups` discards per-entry `read_dir` errors via
  `.flatten()`, so unenumerable legacy backups can be reported rescued and
  later deleted with the scratch folder; a mid-move failure splits one
  backup across recovered folders (`:876-901`).
- Architecture: Windows driver waiting, USB restart polling, backup
  management, prepared-file caching, and SPD protocol parsing share one
  module; PAC config `Flag`/`CheckFlag` and product identity are ignored by
  the plan.

## Refactors, in leverage order

1. Plan validation as partition sets: plain-name check for every partition
   name, duplicate/collision rejection, entry-size ≤ partition capacity,
   erase ∩ (write ∪ never-write partitions) = ∅, FDL entry index retained.
2. Post-write readback/hash verification (mechanism already exists for
   update base), erase/reset completion tracked in `SpdWatch::finish`.
3. Durable run journal + slot strategy (write inactive slot, verify, then
   commit; erase userdata only after verification), so interruption state
   is known and the recoverability claim is earned.
4. Bind flash/unlock to a specific device (serial/product check; fastboot
   `-s`), and check identity before dumping NV where the protocol allows.
5. Backup hash manifest + fsync + restrictive permissions at read time.
6. Prompt-to-operation binding: parse what each prompt confirms, or count
   operations from tool output and refuse deviation.
7. Rehash (or fd-pin) partition files immediately before the tool run;
   graceful cancel that withholds the next confirmation.

## Checked and cleared

- First-write gate: partition-table match, full-size backups, and
  update-base hashes are all checked before the first confirmation is
  answered; a tool that writes without asking, or exits without asking for
  every confirmation, is a failure.
- Protected and backed-up partitions cannot be written or erased; misspelt
  `never_write`, unknown update entries, and update/update-check overlap
  are rejected; the exact multiset of written partitions must match
  `writes_full`/`writes_update`; unchecked partitions are narrowly
  validated and at least one partition must be device-checked.
- Image size/SHA-256, PAC-entry hashes, and unpacked partition hashes are
  verified on the non-cached path; a mismatched unpacked file is
  re-extracted once and rechecked. (Provenance of the reference hash itself
  is the known self-asserted finding, not re-raised.)
- Partial writes, unexpected responses, unplanned or wrong-size completed
  writes, missing write reports, and nonzero tool exit are failures.
  Update mode performs no erases and requires a nonempty base check; full
  mode erases after writes, reset last.
- Tools run via argv arrays, not a shell; `spd_dump` is bundled-only (never
  PATH). The engine does not generally run elevated; elevation is limited
  to the Windows driver install and the Linux udev-rule write.
- PAC entry offset/size overflow is guarded in `pac.rs`; no decompression
  happens in `flash.rs`.

## Gaps

No device run, no code executed, no crafted PAC/job PoC; `spd_dump`
semantics (write tail handling, oversized-write behavior, erase/reset
reporting) taken from the parser's expectations, not the tool. Dedupe by
report text against PR #160.
