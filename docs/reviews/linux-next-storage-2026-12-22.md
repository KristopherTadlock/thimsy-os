# Adversarial review: `installer/engine/crates/thimsy-engine/src/storage.rs`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,545 lines; ~1,134 production + 411
inline tests). Current linux-next `6a4f8450` grows the file to 2,296 lines
(+826/−75), almost all of it one commit (`29ba805b`, "a stopped or failed
storage run is told as it is"): a `pending` pack-in intent journal, a
stale-temp sweep, a `failed[]` report list, walk resilience, and 18 more
tests. Several base findings below are fixed there; tip status is noted
per finding. PR #164 (`af0ddc04`, DraStic-wrapper removal) does not touch
the file. Deduped against PR #160: the sdcard.rs identity-not-bound-to-fd
pattern, the app_state.dart preview/confirmation binding, the catalog.py
no-`linuxcat`-consumer gap, and the flash.rs self-asserted-integrity class
are cited where relevant, not re-raised.

## Architecture verdict

The shared core is genuinely shared: record rules, placement, claims and
copy policy are platform-neutral, well commented, and reuse
`util::sha256_file`/`read_small_regular`, `Reporter` and the catalog. The
overwrite gating is the strongest part — pack-in refresh only of the
installer's own unmodified copy, identical files never adopted, user
ROMs/BIOS never overwrite, temp + fsync + cache-bypassed read-back +
rename. But it is a god-module: five responsibilities in one file (volume
identity `:158-313`, naming/layout/placement `:315-391,726-785`,
walk/copy/cache-verify `:393-724`, record persistence `:787-885`,
orchestration `:908-1133`), with platform `cfg` smeared inline through
shared logic instead of behind a seam (contrast `sdcard::linux`,
`disk.rs`'s per-OS functions). The recurring defect is missed sharing:
the helpers this job needs already exist (`disk::probe`,
`util::write_atomic`, `sdcard::invalidate_card_cache`) and storage
reimplements or ignores them, so behaviour diverges from sibling jobs —
space checks, error codes, cache bypass — in ways the caller contract
then papers over with `ok:true`. Identity is bound to a path and a token
checked only before the first write, on the longest-running job in the
installer. Tip improves failure reporting and crash recovery materially
but does not touch the seam, space, identity or success-semantics
problems, and grows the module by two-thirds.

## Medium-high

### 1. Card identity is checked only before the first write; a swap/unmount mid-run redirects the rest of the job
`check_root_id` runs at entry and again after walking inputs (`:950,1000`)
and never again — no per-phase/per-file recheck, no fd anchoring; every
write is `opts.root.join(rel)` by path through layout and the three copy
phases (`:1015-1119`). A Prepare run copies potentially tens of GB, so
the window is the whole run. Pull card A and insert card B in the same
reader (automounted at the same path) and the remaining pack-ins/ROMs/BIOS
land on B, judged against A's in-memory record — including pack-in
refresh overwrites wherever B happens to hold a hash-matching file — and
`write_record` renames A's record over B's `.thimsy-installer.json`,
destroying B's ownership history (its pack-ins become
unadopted-identical, permanently unrefreshable; see finding 4). On Linux
a plain unmount is worse: the mountpoint directory remains or is
recreated by `create_dir_all` (`:1039`, and `copy_via_temp` `:473`), so
copies silently land on the internal disk under the mountpoint, filling
it, reported as `copied` success; reinserting the card finds it
unprepared and the internal copies are invisible litter. Same class,
smaller windows: a root symlink repointed mid-run; an ancestor folder
swapped for a symlink between `dest_blocked` (`:449`) and
`create_dir_all`/rename writes off-card; a source swapped for a symlink
between `walk_files` and hashing/copying pulls an outside file onto the
card (the walk's no-follow guarantee is only at walk time). The preview
binding shows the intent; it is just not re-checked when it matters. The
report side is stale too: the second check's result is discarded and the
report carries the *first* `root_id` (`:1001-1004`), so a swap during a
preview's input walk yields `copied/kept_*` describing card B bound to
card A's token — the approval the app binds (app_state review, cleared
there) is then for a report that never described A. Token strength is
platform-lopsided with no seam documenting it as policy: Windows is a
bare 32-bit volume serial (`:171-197`; serial 0 formats as `"00000000"`,
identical for every zero-serial volume, and it binds no folder, so
delete-and-recreate at the same path passes); macOS gets only `dev:ino`
(`:159-170`) — FAT/exFAT root inode is effectively constant and the
device number is the reader slot, so a same-reader swap can produce the
identical token, silently defeating `--confirm-root-id` on a supported
host where a volume UUID is obtainable; Linux alone gets UUID/PARTUUID,
and only where udev publishes them. (Cloned-serial and no-udev limits
are documented in the doc comment and not counted; the macOS gap is
not.) Base also splits mountinfo with `split_whitespace` (`:240`), but
the kernel octal-escapes only ASCII space/tab/newline/backslash, so a
volume label containing U+00A0/U+3000 shifts the fields, the card's mount
is missed, and the parent mount's UUIDs are folded in instead.
*Tip: mountinfo split fixed (`split(' ')`, with tests); mid-run identity,
stale report token, and macOS/Windows token strength unchanged.*

### 2. A run that copies nothing successfully still reports success, and the app calls it Done
`copy_recorded` downgrades any `copy_via_temp` failure — full card,
read-only, `VerifyFailed` cache/read-back failure (`:518-566`) — to a
`warn` plus `CopyOutcome::KeptChanged` (`:687-691`), indistinguishable in
the report from "the user's file was kept" (and a blocked destination
reports the same with no warn at all). `cli.rs:463` then emits
`"ok": true` unconditionally, and tip `app_state.dart` sets
`linuxJobDone` from `storageRun.ok && !dry` alone. Trigger: the card
fills (or is fake-capacity) partway, or is read-only with layout already
present; every remaining ROM fails, the result is `ok:true`, and the
wizard advances to Done. The `verify_failed`/`write_failed` code is
discarded into a log string the app does not map.
*Tip: partially fixed* — `failed[]` added and wired through `cli.rs` —
but `ok` and `linuxJobDone` are unchanged and nothing in the app consumes
`failed`, so Done-on-total-failure stands.

### 3. No capacity or FAT32 preflight, despite `disk.rs` existing for exactly this
`prepare` never calls `disk::probe` (free bytes + `fat32`), and
`walk_files` returns `(PathBuf, String)` with no sizes (`:386-393`), so
the plan cannot know its byte total. `job.rs` and `flash.rs` both
preflight with `Code::NotEnoughSpace`; storage discovers a full card
file by file (finding 2), a dry run reports `copied` for 100 GB onto a
32 GB card, and a >4 GiB ROM on a FAT32 card writes 4 GiB, fails, and
repeats the same 4 GiB write on every retry instead of the
`FAT32_MAX_FILE` refusal `job` gives. Refresh needs old + new
simultaneously (temp beside dest), so a large pack-in on a nearly-full
card fails even though replacement would fit; if copies exactly fill the
card, the phase-end record flush then fails ENOSPC with copies landed
unrecorded (finding 4). The preview — whose whole purpose is telling the
user what will happen — cannot say "won't fit". Distinct from the
app_state space-check-binding finding: the engine itself has no check.
*Tip: not fixed* (walk still size-less; only the failure list improved,
and the sweep frees stale temps first).

### 4. Kill/power-loss mid-phase wedges pack-in refresh forever; stale temps accumulate (base)
The record is flushed only at phase boundaries (`:1070,1095,1117`) and on
a *returning* error path (`:1123`) — a Stop/kill/power cut gets neither.
A newly copied pack-in is then byte-identical but unrecorded, and
identical files are deliberately not adopted (`:654-666`; the heal at
`:659` requires a pre-existing pack-in entry), so the next pack-in
version reports `kept_changed` and never refreshes it again. A refreshed
pack-in heals only if the source has not changed again before the rerun;
if it has, record-hash ≠ card-hash ≠ source-hash and it is wedged the
same way. Simultaneously, `copy_via_temp`'s temp (`<name>.tmp.<pid>`,
`:480`) is removed only on handled failure (`:576`); a stopped run leaves
up to a full file (GBs for a game image), the next run has a different
pid, and "nothing is deleted" means nothing ever frees it — each retry
on a nearly-full card leaves another until ENOSPC is permanent.
*Tip: substantially fixed* — `pending` intent is flushed before the
pack-in phase and `resolve_pending` credits exactly what landed, judged
by on-card hash, correctly refusing to pend destinations holding unowned
files (preserving non-adoption); `sweep_stale_temps` removes planned
destinations' and the record's stale temps. Residuals: temps beside
destinations no longer planned (source selection changed) are never
swept; user ROM/BIOS copies remain unrecorded after a cut (mostly
benign, user origin never refreshes); see the low tail for tip-only
residuals in `resolve_pending`/sweep.

## Medium

### 5. The record is a single point of permanent failure: no backup, no read-back, directory sync swallowed or absent
`write_record` (`:845-883`) fsyncs the temp and renames, but unlike file
copies (`:503-568`) never reads back — on the fake-capacity cards the
copy path explicitly distrusts, a dropped record write still reports
success and the next mount sees the old/missing record (→ finding 4's
wedge). The post-rename directory fsync is `let _ =` on Unix (`:874-876`,
same at `:571-573` for copies) and does not exist on Windows (no
write-through rename), so power loss can resurrect the old record, lose
it, or leave it corrupt — and a corrupt/unparseable record is a one-way
latch: `load_record` refuses (`:813,819`) and nothing recovers short of
manually deleting it, which forfeits all ownership. FAT/exFAT
rename-over-existing is itself not power-atomic (delete + create
directory entries), so the same window applies to a refreshed
destination: record-new + card-old ⇒ `ours` false (`:669-672`) ⇒ wedged.
*Tip: unchanged* (`pending` adds one more record write per run — more
exposure, though it recovers the in-flight phase if the record survives).

### 6. One failure class, three outcomes; most map to `internal`, and one bad file aborts the job (base)
Copy *write* failures are per-file (warn + continue), but source-hash and
destination-hash errors propagate with `?` (`:643,653`): one
permission-denied ROM, one bad sector, one source deleted or shrinking
after the walk kills all remaining files and phases — deterministic
sorted order means every rerun hits the same file and never reaches
anything after it, including the whole BIOS phase — and the caller gets
`Err`, not a report saying what landed. An unreadable source subfolder
aborts even earlier (`walk_files` `:398-401,426`): pointing ROMs at a
drive root containing an unreadable `System Volume Information` or
`lost+found` blocks the entire prepare. Layout `create_dir_all` failure
(`:1039`) and a phase-end flush failure (full card; read-only record
attribute on Windows, where rename-over-read-only fails) are likewise
fatal after copies landed unrecorded. None of these carries an
`EngineError`, so `error::code_of` reports `internal` for user-actionable
card/input problems — the app can only show a generic internal error for
"record is from a newer installer" (`:91,101,813` `bail!`s).
*Tip: mostly fixed for per-file paths* (hash/copy failures → `failed`,
unreadable subfolders skipped + warned + reported, OS system folders
skipped); record, layout and flush errors still `bail!`/bare `?` →
`internal`, and flush failure remains fatal.

### 7. No inter-run lock and no cancellation check, on the longest-running job
`job::lock_workspace` (`Code::Busy`) guards build/clean and sdcard claims
`O_EXCL`; storage takes nothing. Two engine processes (app + CLI, two
CLIs) preparing one card race: claims are per-process so both copy onto
one destination, rename last-wins, and the record is last-flush-wins
wholesale, silently dropping the other run's entries (→ finding 4) or
crediting the loser's hash. `events::parent_gone`/`Code::Cancelled`
exist and sibling jobs honour them; storage never checks, so a dead
parent leaves a multi-GB copy running to completion.
*Tip: not fixed, and one case worse* — `sweep_stale_temps` deletes a
concurrent live run's in-progress `<dest>.tmp.<pid>` beside a planned
destination (no liveness check), failing that copy, and the pending
flush overwrites the other run's intent. Tip's pending/sweep make the
*next* run recover, which is mitigation, not locking or cancellation.

### 8. Decisions are stale by rename time; a file changed during the copy is overwritten anyway
`dest_blocked` (`:449`), the destination hash (`:653`) and the refresh
authorisation (`:669`) are all checked *before* `copy_via_temp` spends
minutes copying; the rename (`:569`) never rechecks. A user editing their
copy of a pack-in during that window — exactly the "user changed it, keep
it" case the record exists for — is silently clobbered. The parent-
symlink version is finding 1. Threat is local/concurrent rather than
remote, but the window is the whole copy.
*Tip: unchanged*; tip's sweep adds a delete-side version (check parents,
then `read_dir` + `remove_file` by path — a swapped-in symlinked folder
gets matching `*.tmp.<digits>` files deleted outside the card).

### 9. Case/Unicode folding mismatches wedge refresh and can collide destinations
`claims` folds with Unicode `to_lowercase` (`:644`); exFAT/FAT fold with
their upcase tables, and neither matches Unicode normalisation (NFD
source names from macOS vs NFC on the card). Two destinations distinct
under `to_lowercase` but identical under exFAT upcase (or NFC/NFD
variants) both pass claims and the second rename overwrites the first,
with two record entries for one card file. Conversely the record lookup
is exact-case (`:660,670`) while claims and the filesystem fold: a
pack-in tree renamed `ROMs/GB/game.gb` → `ROMs/gb/game.gb` between
versions is the same card file, `record.files.get(rel)` misses, the
existing file is "not ours", and every future version is `kept_changed`
forever (on a case-sensitive filesystem it instead grows a duplicate
tree). Safe direction — nothing overwritten — but a permanent, silent
update wedge from an innocent repackage. The same re-derivation recurs
around the module: system-folder match uses `eq_ignore_ascii_case`
(`:758`), catalog validation `to_lowercase` with only a subset of
`plain_name`'s rules, and `prepare` accepts case-sensitive roots (ext4,
APFS-CS — only the system root is refused) where the design's
case-insensitivity assumption splits `ROMs/gb` from `ROMs/GB`.
*Tip: not fixed* (`credit`/`pending` still exact-key; only sweep's
keep-set folds).

### 10. Any non-system directory is an acceptable "card"
The only eligibility test is "is a directory and canonicalizes to
something other than `/` / `%SystemDrive%\`" (`:903-917`). Home,
Documents, `/media` (parent of all mounts), an internal `D:\`, a backup
drive, a network share all pass; `confirm_root_id` binds *which* folder
was previewed, not that it is a removable card or volume root, and it is
optional (`None` = unbound, by design for direct callers; `cli.rs`
passes it through verbatim). On Windows a missing `SystemDrive` env var
yields `None`, and `root_allowed(canon, None)` is `true` — the system
drive itself becomes preparable; on macOS only exact `/` is refused.
Consequence is bounded (no deletes; differing user files kept) but real:
~45 layout folders created, pack-ins/ROMs/BIOS copied in, a record
written at that root, and any pre-existing record there authorizes
pack-in refresh overwrites. Engine-level defence-in-depth, distinct from
the app_state preview-binding findings: even a correct preview→confirm
flow happily prepares the wrong kind of target if the picker or caller
hands it one. *Tip: not fixed.*

### 11. Platform code inline in shared logic; duplications already diverging
(a) `write_record` (`:845-885`) is a near-verbatim copy of
`util::write_atomic`; `preseed.rs` is a third copy whose comment even
acknowledges it. (b) Cache-bypass verify (`:509-566` plus Windows
`sha256_unbuffered` `:590-627`, with hand-rolled hex) duplicates
`sdcard::invalidate_card_cache` — but storage's version silently does
*nothing* on non-Linux/macOS/Windows Unix, including Android (a `Host`
variant), while the module doc promises read-back verification
unconditionally. (c) Windows volume calls duplicate `disk.rs`; `makedev`
encoding and mountinfo parsing duplicate `sdcard.rs` — and tip proves
the divergence cost: it fixes storage's mountinfo split to `split(' ')`
while sdcard still uses `split_whitespace`, so the same NBSP label that
broke storage's identity (finding 1) still breaks sdcard's.
*Tip: one step toward sharing* (`util::strip_pid_tmp`, reused by
`job.rs`); the rest unchanged.

## Medium-low / low

- **Progress dishonesty** (`:1051,1077,1102`): `progress(i+1, n)` fires
  *before* file `i` is hashed/copied, so 100% displays during the last
  (possibly multi-GB) file; it is file-count, not bytes (hash/copy
  progress callbacks discarded, `|_, _| {}` `:641,653`, though `util`
  and `Reporter::progress_for` support byte progress and sibling jobs
  use it), and resets per phase under the same stage/label so the bar
  jumps backwards twice. One 30 GB ROM shows a frozen counter through
  four full passes — indistinguishable from a hang, inviting the
  card-pull in finding 1. The test at `:1519-1544` enshrines
  count-not-bytes. Root cause is finding 3's size-less walk.
  *Tip: unchanged/worse* (a silent pre-hash of all pack-ins before the
  first progress event).
- **Report contract**: five untyped string lists (`:109-124`), hand-
  rebuilt field-by-field in `cli.rs:463-467` despite the `Serialize`
  derive — adding `failed` at tip required remembering the second site.
  Entries carry no reason/bytes; duplicates allowed and enshrined by
  test (`kept_changed` twice); `unplaced` mixes source-relative and
  destination-relative names; `folders_made`/`copied` are past-tense
  predictions on a dry run; no schema version.
- **Dry-run divergence**: a claim kept after `kept_changed` in dry-run
  (`:680-682`) makes a later identical source report `kept_identical`
  in preview where the real run reports `kept_changed`; dry-run also
  cannot surface writability/space failures (finding 3).
- **Unbounded copy of a growing source**: the source is hashed by
  initial length, then `io::copy` (`:502`) copies to EOF unbounded — a
  source being appended (or a sparse file expanding) fills the card
  before the read-back hash mismatch rejects it. Bounded-to-hashed-
  length would fail fast. *Tip: unchanged* (pre-hash lengthens the
  window; a pack-in changed between pre-hash and copy now also fails
  verify spuriously as `failed`).
- **Silent omissions**: dot-named files *and folders* and `Thumbs.db`
  are skipped with no report entry (`:421-425`), and empty source
  directories are never recreated — a pack-in `ES-DE/` tree containing a
  dotfile config, or a multi-disc layout relying on an empty subfolder,
  prepares "successfully" with content missing and no signal. Defensible
  for ROM folders; for the pack-in tree the installer itself ships it
  hides packaging mistakes. *Tip: dotfile silence unchanged; the new
  system-folder skip is also silent and applies at any depth (a user
  folder literally named `lost+found` nested in ROMs is dropped
  unreported).*
- **Name/path edges**: per-component 240 UTF-16 units (`:337`) leaves
  temp-suffix headroom, but total path length is unchecked (Windows
  `MAX_PATH` without `\\?\` fails deep trees per-file); `COM0`/`LPT0`/
  `CONIN$`/`CONOUT$` are not in the reserved list (`:353-377`); catalog
  system folders bypass `plain_name` in `layout_folders` (`:315`) —
  catalog validation rejects separators/duplicates but allows `CON`,
  control characters, leading-dot and >240-unit names, so a bad catalog
  makes layout fail partway on Windows after some folders are made, or
  creates Unix folders `copy_recorded` then refuses to write into.
  Catalog is trusted input, hence low; re-validating with `plain_name`
  before the first `create_dir_all` would fail with the card untouched,
  matching the file's own validate-first pattern.
- **Unbounded in-memory structures**: walk collects every file/skipped
  path, report vectors and claims grow per file, record entries are
  never pruned (deleted files' entries persist; the whole pretty-JSON
  record is rewritten and fsynced per phase). The 64 MiB record cap
  (`:789`) bounds the read, but at ~150 B/entry the cap itself becomes a
  permanent refusal if ever reached. Slow-burn, not acute.
- **Overexposed API / placement policy**: every module is `pub`, and
  `RECORD`, `layout_folders`, `place_rom`, `rom_dest`, `root_id` are
  `pub` with no caller outside this file, so dead-code warnings cannot
  fire and the placement/layout contract can drift unnoticed.
  `GENERIC_EXTS` (`:726-731`) is placement policy hardcoded here while
  the extension data lives in the catalog; `prepare` takes the whole
  `&Catalog` to use only `systems`.
- **Record entry extras dropped (base)**: top-level unknown fields are
  preserved (`extra`, LIBRARY-FORMAT 1.3) but per-entry fields from a
  newer writer are dropped the first time this version rewrites that
  entry (`:44-53` vs `:695-701`). *Tip: fixed.*
- **Tip-only residuals**: (a) `resolve_pending` discards pending on any
  transient read error/blocked/missing path (warns, but the intent is
  gone → finding 4's wedge for a landed pack-in); (b) pending can credit
  a file the user placed by hand between the cut run and the next run if
  it hash-matches the pending pack-in — a narrow adoption window against
  the anti-adoption rule; (c) sweep deletes a user's own file
  legitimately named `<planned-dest>.tmp.<digits>` with no report entry
  (warn only on failure) — a quiet exception to "nothing is deleted";
  (d) see the growing-source item above.

## Test coverage / false confidence

Tested, substantially: 17 inline tests at base (35 at tip), plus one
protocol sample (dry-run only, `root_id` masked out, whole file
`#![cfg(unix)]`). There is no `src/tests/storage.rs` and no storage case
in the installer CLI tests, so `--confirm-root-id` flag plumbing is
untested end-to-end. Base gaps several closed at tip: no BIOS copy test,
no failed-copy test, no mountinfo tests, no input-overlap test, no
record extra-field preservation. Still open at tip: every test runs on
the host filesystem in a tempdir — never exFAT/FAT, so the
case-insensitivity the design assumes (finding 9) is asserted nowhere;
root and inputs share one filesystem, so `root_id` is only ever `dev:ino`
of sibling dirs and the different-card test is a string mismatch, not a
swap; Windows `root_id`/`sha256_unbuffered`/`system_root` and macOS
`F_NOCACHE` have no tests; placement tests load the real bundled catalog,
so `game.nes → None` pins current `systems.yaml` content rather than
placement logic, and a catalog edit can silently weaken them. Walk skips
(dotfiles, source links, non-UTF8, illegal names) and case-collision
claims remain untested at tip. CI wiring was not in the reviewed
extract, so whether the Windows/macOS `cfg` paths compile and run in CI
could not be verified.

## Checked / cleared

Traversal: destinations are built only from walk-relative components, the
catalog folder, or the flattened BIOS name; `copy_recorded` re-checks
`plain_rel` and refuses `rel == RECORD` (`:640`); record paths are
validated `plain_rel` on load and never used as write paths at base;
`plain_name` rejects both separators, FAT-illegal characters, control
characters, trailing dot/space and Windows device names, capped at 240
UTF-16 units leaving room for `.tmp.<pid>` under the 255 limit.
Symlinks (static case): source links skipped and reported; dest/ancestor
links or non-regular dest block the copy (`dest_blocked`,
`symlink_metadata`); record link/FIFO/oversize refused in the open itself
(`read_small_regular`, `O_NOFOLLOW|O_NONBLOCK`, 64 MiB cap) and never
overwritten — the race case is finding 1. Overwrite gating: pack-in
refresh only when record origin is pack-in *and* the on-card hash equals
the recorded hash; user ROMs/BIOS never overwrite a differing file;
byte-identical pre-existing files are not adopted; v1/bare entries are
the user's, v1 full entries force-downgraded, uppercase hashes
normalised; in-run claims stop two sources overwriting each other and a
kept/failed first source releases its claim in a real run. Copy
integrity: exclusive-create temp (pre-planted file/link never truncated),
fsync, cache-drop (fadvise/`F_NOCACHE`/`FILE_FLAG_NO_BUFFERING`, failures
treated as verify failures), read-back hash through the same handle,
rename only after verify — a failed/full/fake-capacity copy leaves the
previous destination byte-identical; a source mutating between hash and
copy is caught by read-back mismatch; rename over a hardlinked dest
replaces the link, target untouched. Input validation order: root,
catalog non-empty, source existence, source/root overlap (canonical,
both directions — a source symlink into the card is caught), pack-in
layout presence and record parseability all fail before the first write;
confirm-id re-checked after the walk. Dry-run writes nothing (layout,
copies, flush and final record all gated) and hashes read-only.
Placement: generic/shared extensions are `unplaced`, never guessed;
nearest system-folder ancestor wins and subfolders below it are preserved
(multi-disc/ScummVM); BIOS flattening collisions keep the first and
report the rest. Arithmetic: no size arithmetic to overflow; content is
streamed in bounded chunks, no whole-file allocation; walk is iterative;
deterministic sorted order makes flattening first-wins reproducible.
Real (non-dry) runs are run-logged and the command is streaming with a
final `result`. A planted record can only authorize overwriting a file
byte-identical to what it claims the installer wrote — the same
self-asserted-integrity class as flash.rs's job.json, and anyone who can
write the card can delete files directly; not re-raised.

## Refactors, in leverage order

1. **Plan/apply split with a typed outcome**: walk returns sizes; build a
   plan (destinations, bytes, conflicts) once; preview serialises the
   plan, apply executes it and re-checks `root_id` per phase (and before
   each record flush). Kills findings 2, 3 and the progress/report items
   together, makes dry-run fidelity structural instead of a flag
   threaded through five sites, and gives mid-run identity (finding 1) a
   natural enforcement point.
2. **Host seam in `disk.rs`**: `volume_id` (with macOS UUID and a
   documented token-strength policy), `system_root`, cache-invalidate-
   and-hash, `makedev`, mountinfo parse — one `cfg` home shared by
   storage/sdcard/preseed, with Android/other-Unix behaviour explicit
   rather than silently cache-verifying. Kills findings 1 (token half),
   10, 11.
3. **`util::atomic_write_stream`** (temp + write + sync + rename,
   streaming variant for copies, read-back for the record) adopted by
   storage, preseed and `write_atomic`'s callers; one temp-name parser
   (tip started this). Kills findings 5, 11(a).
4. **Lock + cancellation**: root lock file with `Code::Busy`,
   `parent_gone` check per file, sweep that respects a live run's temps.
   Kills finding 7.
5. **Split the module** (`storage::record`, `storage::placement`,
   identity into `disk`), narrow `pub` to `prepare` + options/report,
   pass `&[SystemFolder]` not `&Catalog`; one case-fold + `plain_name`
   shared by catalog validation and storage, record keys folded. Kills
   finding 9 and the API/placement items; makes synthetic-catalog tests
   possible.
6. **Tests**: synthetic systems, walk-skip and case-collision cases, a
   FAT/exFAT image fixture, a card-swap simulation (root replaced
   between phases), and confirmed Windows/macOS CI compile+test of the
   `cfg` paths.

## Gaps

Static review only: no code executed, no device/card run, no crafted
card/record PoC; dedupe by prior report text. CI configuration, protocol
docs and Flutter screens were not in the reviewed extract, so the CI
matrix, how the storage screen renders `kept_*/unplaced/failed`, and
whether `failed` is surfaced to the user could not be verified;
`app_state.dart` was available only at tip. Windows/macOS filesystem
behaviour (rename-over-read-only, serial-0 volumes, root-inode stability)
is from API knowledge, not measured.
