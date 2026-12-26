# Adversarial review: `installer/engine/crates/thimsy-engine/src/lp.rs`

Review only; no fixes. Reviewed at queue base `373eaef6` (698 lines).
At linux-next tip `b7f38abd` the file is byte-identical (same blob
`bdb0794c`), so every finding stands at tip. Evidence: full read of
`lp.rs`, its callers in `job.rs` (`LpGrow`/`LpWrite`/`LpDelta`, validate
stage), `util.rs` I/O helpers, `tests/lp.rs` (188 lines, 6 tests) and the
`testutil::build_super` fixture. The suite was **not executed** in this
pass (an execution-risk notice on the fetched tree limited this review to
plain-text reading via the GitHub connector), so claims are by
construction from the code. Deduped against the `job.rs` review
(`LpDelta`/`read_partition` whole-partition memory, validate stage
re-parsing only for `LpWrite`/`LpGrow`, hash-after-write), the `flash.rs`
review (no journal, no post-write verification) and the `catalog.rs`
review (identity uniqueness) — those are not re-counted here.

## Verdict

A careful little liblp editor: header and tables SHA-256 verified, table
descriptors and extent arithmetic checked, geometry plausibility bounded,
grow respecting device/group/limit. The gaps are all in what is *not*
validated about the layout it then trusts destructively: extents are
never confined to the partition area or kept apart from each other, the
metadata slots are treated as identical copies of slot 0 (read from,
written to), and `grow` sizes the new extent from the device row rather
than the region it was handed. In the current caller most corruption is
caught downstream — `job.rs` re-parses metadata after `LpGrow`/`LpWrite`
and the finished image must match the package's reference SHA-256 — so
the realistic outcomes are failed builds, invalid metadata left in the
working image, and wrong-partition writes that only the final hash
rejects, rather than a silently bad flash. That mitigation is the
caller's, not this file's; any other caller gets none of it.

## Medium-high

### 1. Extents are not confined: metadata, other partitions, other devices

`partitions()` (`:345-376`) checks only `target_type == 0`, checked
sector multiplication, and `offset + len <= self.len`. It never checks
that an extent lies outside the reserved area (geometry at 4096, backup
geometry, metadata slots at `METADATA_OFFSET..METADATA_OFFSET +
2*slots*max_size`), that extents of different partitions (or the same
partition) are disjoint, or that `target_source == 0`. So a crafted or
corrupt-but-checksum-valid super can point `system_a` at offset 0:
`replace` then overwrites the geometry and metadata with partition data
and zero-fill, `extract` returns metadata as partition contents, and an
extent belonging to a second block device (`target_source != 0`) is read
and written as if it were an offset in this file — `grow` refuses
multi-device images (`:477-479`) but `partitions`/`extract`/`replace`/
`read_partition` do not. Overlapping extents likewise let one
partition's `replace` clobber another's bytes. Identity is first-wins on
top of that: duplicate partition names resolve to the first row in both
`extents()` (`:378-386`) and `grow` (`:459-462`), and names are compared
after `name_str`'s lossy UTF-8 conversion (`:91-94`), so two distinct
non-UTF-8 names can collide into one — for the destructive operations,
"first match" is the wrong partition written, not just read.

### 2. `grow` allocates from the device row, not the region, and truncates to sectors

`grow` (`:457-575`) computes free space as `d.size - start`
(`:500`), where `d.size` is the device row's claim. It never intersects
that with `self.len`, the actual super region inside the PAC. A device
row larger than the entry (truncated PAC, mismatched entry size, crafted
metadata) makes `grow` write metadata whose new extent runs past the
super entry into following PAC entries or past EOF; the next
`partitions()` call then bails "extends past the end", so the operation
reports success, leaves invalid metadata in the image, and only the
caller's validate/hash stage turns it into a build failure. The same
trust applies at the low end: `end` starts at `first_logical_sector`
(`:491`) with no floor at the end of the metadata slots, so a small
`first_logical_sector` with no extents allocates the new extent over
the metadata itself. Alignment is unvalidated beyond non-zero
(`:482-485`): if `alignment` is not a multiple of `SECTOR`, `start` and
`size` are rounded to alignment and then floored by `/ SECTOR`
(`:543-548`), so the written extent can start up to 511 bytes before
the computed free space (overlapping the previous extent or metadata)
and the returned "bytes added" overstates the extent actually recorded.
Finally, `end` is the max over *all* extent rows (`:492-494`) —
non-linear rows, rows for other devices, and orphan rows no partition
references all push the allocation point — and the insert-and-shift
(`:538-573`) assumes partition extent ranges are disjoint and ordered:
a partition whose range straddles the insertion point (shared or
overlapping ranges) is not shifted and silently gains the new extent
while losing its last one.

### 3. Metadata slots: only slot 0 is read, all slots are overwritten identically, with no preflight

`metadata()` reads exactly one copy, at `METADATA_OFFSET` (`:169`), and
never falls back to the other primary or backup slots that
`write_metadata` maintains. A torn or corrupt slot 0 is a hard failure
despite up to 15 intact copies — the redundancy is written but never
used. Conversely `write_metadata` (`:332-341`) writes the same blob to
every primary and backup slot, destroying any per-slot metadata
difference (the inactive slot's layout during an OTA-style update is
exactly what distinct metadata slots exist for); the test suite pins
this as desired (`grow_keeps_every_metadata_slot_identical_and_valid`).
There is no preflight that all `2*slots` slots fit inside `self.len`
before the first write, and no `sync_all` between slots: a region long
enough for slot 0 but not the backups makes `grow` fail *after* the
primary slots already carry the new extent, leaving primary and backup
metadata disagreeing, the caller told the operation failed, and a retry
growing the partition a second time because slot 0 already moved. A
crash mid-sequence leaves the same split with no ordering guarantee
about which copy a reader (this code reads slot 0; liblp has its own
slot selection) will believe.

## Medium

- **Format version skew is silently downgraded.** The geometry checksum
  and `struct_size` are never verified, `block_size` is stored and never
  checked (zero, non-power-of-two all pass), `max_size` need not be
  sector/block aligned, and the metadata header's major/minor version
  (`:164-176`) is never read. Table entries larger than the known row
  size are accepted on read (`s < want` is the only check, `:209-214`)
  and then rewritten at canonical size by `write_metadata`
  (`:250-331`), discarding the extra fields while preserving the
  original header bytes — including its version. A newer liblp image is
  thus parsed as v10.0 and rewritten in the old format under the new
  version stamp. Overlapping table descriptors are also accepted
  (nothing requires the four tables to be disjoint), and partition
  `attributes` (read-only) and `group` validity are ignored outside
  `grow`.
- **One bad partition poisons every operation.** Because `extents(name)`
  goes through `partitions()`, which validates all partitions, an
  unrelated partition with a zero/non-linear extent or an extent past
  the region end makes `extract`/`replace`/`capacity` fail for a healthy
  target partition. Zero extents are a legitimate liblp shape
  (`LP_TARGET_TYPE_ZERO`), so a super containing one is unusable through
  this API at all. Separately, the capacity sums in `capacity`,
  `extract` and `replace` (`:388-390`, `:406`, `:428`) are unchecked
  `u64` adds over extents that may overlap: crafted metadata with many
  large overlapping extents panics (overflow checks on in release, per
  the test comment in `tests/lp.rs`) instead of erroring — the one
  arithmetic path the otherwise careful checked math missed.
- **`replace` destroys before it can know.** `size` is trusted, the
  partition is overwritten and zero-filled across its whole capacity,
  and a short or wrong source is discovered only when `read_exact`
  fails mid-write (`:440-453`) or, in the caller, when the hash is
  checked afterwards. The original partition contents are gone either
  way; there is no staging, readback, or sync (the journal/verification
  absence itself is deduped to the `flash.rs` review — the lp-specific
  part is zero-filling the entire partition before the source is
  validated). `Super::new` also never checks `base + len` against the
  file: `read`/`write` bound `off` by `len` but then compute
  `base + off` unchecked (`:136-148`), and `extract`/`replace` seek to
  `base + e.offset` unchecked (`:409`, `:436`), so a crafted PAC entry
  offset near `u64::MAX` wraps the seek to the start of the file.
- **Tests pin the happy layout and enshrine two findings.** Both fixture
  builders (`tiny_super` in-file, `testutil::build_super`) write geometry
  with a zero checksum — an image real liblp would reject — and build
  metadata through the code under test (`write_metadata_for_test`), so
  parser and writer can share a misunderstanding and agree; there is no
  fixture from a real super image or `lptool.py` (the stated port
  source). `crafted_extents_are_errors_not_overflows` covers overflow
  shapes only. Unpresented: extents over metadata/overlapping/
  `target_source != 0`, duplicate or non-UTF-8 names, device size
  larger than the region, alignment not a multiple of 512, truncated
  backup slots (partial `write_metadata`), corrupt slot 0 with valid
  backups, entry sizes larger than canonical, header version skew, a
  zero-extent sibling partition, and a short source to `replace`. The
  in-file `tiny_super` duplicates `build_super` with slightly different
  parameters, so the two hand-rolled builders can drift independently.

## Checked and cleared

- Header and tables SHA-256 verification, header-size and
  tables-overflow bounds, descriptor `offset + count*size` checked
  multiplication, minimum entry sizes (`:154-248`).
- Extent sector-to-byte conversion and region-end check are checked;
  a partition pointing past the extent table errors rather than
  panicking, including `first_extent`/`extent_count` wrap (`:350-355`,
  pinned by tests).
- `grow`'s group-size accounting, limit handling and alignment rounding
  are checked/saturating for well-formed disjoint layouts, and the
  insert-and-shift preserves neighbours' extents in that case.
- `replace` refuses an image larger than capacity before writing;
  container `base` is respected by the in-file and `tests/lp.rs`
  container tests, prefix bytes untouched.
- Corrupt tables, bad magics and implausible geometry are rejected
  (tests); metadata that no longer fits its slot bails before writing.

## Refactors, in leverage order

1. Validate the layout once in `metadata()`/`partitions()`: extents
   disjoint, outside the reserved geometry/metadata area, inside both
   the region and the device, `target_source == 0` (or honour it);
   reject duplicate and non-UTF-8 partition names. Every operation then
   inherits the guarantee.
2. Bound `grow` by `min(device size, self.len)`, floor the allocation
   start at the end of the metadata slots, require alignment to be a
   sector multiple (power of two), and return the bytes actually
   recorded (`sectors * SECTOR`).
3. Preflight all metadata slots fit before writing any; write backups
   and primaries in an order with `sync_all` that keeps one valid copy
   at every instant; read with fallback across slots; decide explicitly
   whether per-slot metadata may differ and stop flattening it if so.
4. Check geometry checksum/struct size, header version, and entry sizes
   on read; refuse (or faithfully round-trip) formats newer than the
   writer understands instead of downgrading under the old stamp.
5. Scope validation to the target partition in `extents()` so a
   zero-extent sibling doesn't block unrelated work; make capacity sums
   checked.
6. Add one real-image (or `lptool.py`-produced) fixture and the
   unpresented cases above; delete one of the two fixture builders.

## Gaps

Suite not executed this pass (execution-risk notice; plain-text reading
via the GitHub connector). No real super/PAC sample was examined;
liblp layout semantics (geometry checksum, per-slot metadata, zero
extents) are from the format as reflected in the code and its comments,
not from a device. Caller mitigation (validate stage, reference hash)
assessed from `job.rs` at queue base; `job.rs` tip delta not assessed.
Tip delta for `lp.rs` itself: byte-identical, verified by blob SHA.
