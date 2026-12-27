# Adversarial review: `linux/src/thimsy-update/src/Updater.cpp`

Queue base `373eaef6` (605 lines). Byte-identical at linux-next tip
`14b93135`; all findings stand at tip. Review only; no fixes.

Evidence: full read of the file, `Updater.h`, `Record.h`, `UpdateFile.h`,
`Gpt.h`, `Disk.h`, and `main.cpp` at base. Static review only — an
execution-risk notice on the local checkout limited this pass to plain-text
reading; nothing was built or run, and no device/card behaviour was
observed. Deduped against PR #160: the unsigned update package itself
(`signature=none` is the known, documented slot), the unauthenticated
session `update:` verb (laptop pass / Session.cpp review), the
confirm-vs-install file-swap gap (NanoMenuOta review), and the missing
concurrency lock around a second `thimsy-update apply` (Session.cpp
review) are not re-raised. What follows is what is left inside this file.

## Verdict

The A/B state machine is carefully sequenced and unusually honest about
its crash windows: entries 1–3 untouched during apply, the old trial
dropped before any spare is written, hash-while-writing plus a flushed
read-back compare, the record written last, commit's U-Boot copy ordered
before the table change with the retry story spelled out, settle keyed
on the boot id so a same-boot session restart cannot eat a pending
trial, and the eMMC refusal. The weaknesses are identity and ordering at
the edges: `*_next` entries are trusted by name alone wherever they are
consumed, several validations that could run before the first destructive
step run after it, and two fail-open reads (empty boot id, unbound root
identity) sit under the safety checks they feed.

## Medium-high

### 1. `commit` trusts `*_next` entries by name only — ranges are never checked against the spare halves

`hasOurName` (name + used) is the whole identity test. `commit` verifies
the running root starts at `root_next.firstLba` (`:475`), but never that
`boot_next`/`root_next`/`uboot_next` actually name the spare halves
`computeSlots` derived — first LBA, length, and type are unchecked before
entries 2/3 (and 1) are pointed at them (`:510-520`) and the `*_next`
entries cleared. The sharpest case is the U-Boot copy (`:490-506`): a
`uboot_next` entry whose range was corrupted, planted, or left by another
tool is copied wholesale — `ub.sectors` worth of bytes from an arbitrary
disk offset — over the running U-Boot, then hash-compared against itself,
which of course matches. The record is read but its state and flags are
never consulted (`:478-487`): a `None`/`Failed` record, or flags saying
U-Boot was not part of the update, still commits (and copies U-Boot) as
long as the cmdline says `thimsy.slot=next` and the names line up.
`apply` creates these entries correctly, so this needs a table that
diverged from what apply wrote — but the whole point of the record/flags
design is to not have to assume that, and `settle`/`clearNextEntries`
likewise delete entries 7–9 on name alone.

### 2. Destructive steps run before validations that could precede them

`apply` clears the previous trial (record, then entries, `:374-383`)
before it has opened the update file (`:386`), hashed any image
(`check` is called with `hashImages=false`, `:316`; the hash is only
compared after each image has been fully written into its spare,
`:418-420`), or confirmed the manifest even contains boot and root —
that check is at `:443`, after every job has been written and read back.
So a file that is deleted after `check`, a damaged second image, or a
manifest with only root (which `thimsy-update check` happily passes,
hashes and all) each cost the user their previously staged trial and a
full spare write before failing. The card still boots its current system
— the ordering comment's invariant holds — but "check passes, apply
fails after destroying the pending update" is a contract the two
commands should not have between them. Opening the file, requiring
boot+root, and a hash pre-pass are all possible before the first write.

## Medium

### 3. An empty boot id fails open in `settle`

The same-boot guard requires `!r.bootId.empty()` (`:546`). If
`/proc/sys/kernel/random/boot_id` was unreadable when `apply` wrote the
record (`:450`, `readSmall` returns "" on any failure), the record
carries an empty boot id, and a `settle` later in that same boot — a
session respawn is exactly the case the guard exists for — treats the
just-staged trial as abandoned, clears record and entries, and reports
`rolled-back`. The failure mode of the identity read should be "cannot
tell, leave it", not "stale".

### 4. The running root is never bound to the disk or the layout

`apply` checks only that the running root's start is not inside a spare
half (`:335-342`). It never checks that `ROOT_PART` belongs to
`BOOT_DISK`, or that the root start equals the root slot's active half.
A stale or mismatched `/run/thimsy/bootdisk` (the file is trusted as
found; duplicate keys are last-wins) therefore passes as long as the
number it yields misses the spares, and the writes go to whatever disk
`BOOT_DISK` named — with the eMMC refusal resting entirely on the same
file's `BOOT_EMMC=1` line. `commit`'s exact-match check (`:475`) shows
the fail-closed shape; `apply` does not have it.

### 5. `commit`/`settle` open the disk read-write before knowing there is anything to do

Both open with `disk.open(path, true, ...)` (`:463`, `:537`) before
checking for entries/record, so on a read-only card (or an eMMC unit,
where `diskPath` refuses) the "nothing to do" answer is an `io`/`emmc`
failure instead of `none`, every boot. `status` already demonstrates the
read-only open. Idempotence on media that cannot be written is part of
the settle contract.

### 6. The U-Boot copy window is a whole half, and its size is not recorded

Commit copies `ub.sectors * ss` bytes over the running U-Boot
(`:492-500`) because the image size from the manifest is not stored in
the record — only the flags bit. A power cut mid-copy is the one
unrecoverable window in the design (the comment at `:482-486` is frank
about the retry, but the retry needs the SPL to still load a half-copied
U-Boot). Recording the uboot image size in the record's spare space
would shrink the window to the image and let the copy verify against a
known length instead of comparing the destination to the source it just
copied.

## Medium-low

### 7. `randomGuid` fails silently to a predictable GUID

If `/dev/urandom` cannot be opened or short-reads, the zero/partial
buffer is version-stamped and used anyway (`:140-164`); `guidFromText`'s
result is ignored, and the new unique GUID is never checked against the
entries already in the table. A repeated GUID makes `root=PARTUUID=`
ambiguous between the active and next entries — the exact lookup the
trial boot depends on.

### 8. `Options.chunk` is unvalidated

`chunk = 0` makes `hashDisk` loop forever (`n` is always 0,
`doneBytes` never advances, `:174-180`) and the image loops report
`damaged`. Only `main.cpp`'s default stands between a caller and the
hang; the header documents no constraint.

### 9. Smaller identity/contract edges

- `check` refuses an empty `o.device` explicitly but has no symmetric
  guard for `o.family`; the family comparison's behaviour with an
  unknown family rests on the manifest always carrying one.
- `readSmall` silently truncates at 64 KiB (plus a chunk), so an
  over-long cmdline/bootdisk is parsed as a prefix with no signal.
- `computeSlots` never bounds the pairs against the disk size or the
  GPT's usable range; an oversized entry is discovered as an `io`
  failure mid-apply rather than a `layout` refusal up front.
- An image smaller than its half leaves the previous spare's tail in
  place, and read-back verifies only the image's bytes — fine for
  header-sized formats, but nothing records that assumption where the
  tail is later copied wholesale (finding 6).

## Cleared

Crash ordering of record vs entries in both directions (a cut between
`gpt.save` and the record leaves stale entries `settle` clears; a cut
between commit's save and record-clear leaves a record `settle` clears
without claiming a rollback), the trial-boot refusal in `apply`, the
unchanged-U-Boot skip hashing the active half, progress accounting
(write + verify = the doubled total, capped at 99 until `ready`),
`safeName` on disk/partition names from `bootdisk`, and the
`bootedTrial` whole-word cmdline match.

## Gaps

Static only (see Evidence): no build, no test run, no card/device run;
`Gpt::save`'s flush ordering and `Disk` semantics taken from their
headers; boot.cmd's side of the record protocol read only as described
in `Updater.h`/`Record.h`; the session Update module caller not read in
this pass.
