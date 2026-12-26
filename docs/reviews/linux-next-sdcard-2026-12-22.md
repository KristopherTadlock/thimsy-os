# Adversarial review: `installer/engine/crates/thimsy-engine/src/sdcard.rs`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,888 lines). Current linux-next
`6a4f8450` grows the file to 2,106 lines (+358/−140): `linux::check`
refactored into testable `check_facts(sys, proc, …)` with a fixture-host
test module, `open_failed` error mapping, empty-serial fallthrough to
WWID, and a root-mount message from mountinfo. The GPT, probe, stream,
finalize and verify core is unchanged, so those findings stand at tip;
tip status is noted per finding below. PR #164 (`af0ddc04`) does not
touch the file. Deduped against PR #160: the already-filed HIGH
"sdcard image source can overlap target via partition node" (`cli.rs`)
is cited, not re-raised.

## Architecture verdict

One module holds four layers: GPT parse/write + games-span geometry, an
exFAT library probe mirroring D60firstboot's `probe_library`, the
destructive stream/finalize/verify pipeline, and host policy
(`check_target`: Linux sysfs/procfs gates, cache-invalidation ioctls,
GUID randomness). The pure geometry is disciplined — CRCs verified
before use, checked arithmetic, entry table capped to its 32 reserved
sectors — and the write ordering (zero old tables, body, sync, head
last, read-back verify with cache dropped) is genuinely strong. The
weaknesses are at the seams: identity is bound to a path, not the open
fd; the library-adoption decision is only made after the destructive
stream; in-use checks fail open and are namespace-scoped, backstopped
by `cli.rs`'s `O_EXCL` open rather than by this module; and validation
accepts GPT shapes the rest of the system (sfdisk, D60firstboot, UEFI)
does not. There is no host seam: non-Linux hosts refuse in
`check_target`, yet macOS cache-bypass and Windows GUID fallback code
already live here, unreachable.

## Medium-high

### 1. Target identity/size is never bound to the open fd
`check_target` validates a path (size, serial, removable, mounts) and
returns a `Target` with no fd (`:1030-1073,1099-1277`); `write_linux_card`
trusts caller-supplied `card_bytes` and the separately opened `disk`
without rechecking size, rdev or serial from the handle, and its
contract does not require open-before-check or `O_EXCL` (`:765-814`).
`cli.rs` currently compensates (open `O_EXCL`, compare handle vs path
dev/ino/rdev, re-run `check_target`, compare size+serial), but the
module's own API does not: a caller that opens by path after the check
can write a swapped/re-enumerated `/dev/sdX`. A larger wrong disk takes
the image and backup GPT at the old geometry and finalize/verify pass —
destroyed with a success report; a smaller one has its primary table
zeroed (`:840`) before the out-of-range backup write (`:843`) fails.
The same gap makes `card_bytes` unchecked against the handle: a larger
device silently gets a truncated games drive and a mid-disk backup GPT.

### 2. Adoption is decided after the destructive stream, and the stream can damage the library it later adopts
`write_linux_card` never probes before erasing (`:776-805`): `stream_image`
zeroes the card's last 33 sectors (`:842-846`) and writes the image,
and only then does `finalize_linux_card` call `probe_library`
(`:544`). Three consequences. (a) An old exFAT whose `VolumeLength`
extends past `last_usable` (written by another tool, or a larger card's
library) has its tail zeroed before adoption, then is adopted clamped
to the span (`:516-517`) with no warning — D60firstboot, which this
mirrors, probes first and warns on clamp; the installer silently
truncates a filesystem whose boot sector still claims the larger
volume. (b) A probe read error (root-directory read crossing the card
end, transient USB error) surfaces only after the old tables are gone
and the image written, as `write_failed`, where a pre-write probe
(the dry run does one) would have refused before erasing. (c) The
probe looks only at the new image's games offset: if a newer image's
entries grew, the old library sits at the old offset, the image stream
can overwrite its start, and adoption reports false — the library is
then formatted by D60firstboot. Nothing compares the dry run's
`games_adopted` answer with the write's.

## Medium

### 3. In-use checks fail open, and mount visibility is namespace-scoped
Every in-use probe is `if let Ok(...)` / `filter_map(...ok())` /
`is_ok_and(...)` (`:1147,1157-1167,1168,1181,1200,1298-1309`):
unreadable `/proc/self/mountinfo`, `/proc/mounts` or `/proc/swaps`, a
failed `/sys/block/<name>` listing, a partition whose `dev` file won't
read, or a missing `holders` dir all read as "not in use". Run with
proc masked (chroot, systemd `ProtectProc`/`ProcSubset`, LSM denial)
and a system disk on SD (`device/type=SD` passes the removable gate)
or a removable USB root disk with no dm/md holder passes every gate.
Separately, mountinfo/mounts show only the caller's mount namespace:
under Flatpak/snap or a private-mount service, a partition the desktop
automounted in the host namespace is invisible. `cli.rs`'s `O_EXCL`
open backstops the real write via `bd_claim`, but `check_target`
itself — the dry run's approval — can approve an in-use disk. Not
fixed at tip: `check_facts` keeps the `if let Ok` pattern, and its
accepted fixtures don't create `holders` dirs, encoding fail-open as
the baseline. This is the one gate that should fail closed.

### 4. `probe_library` adopts exFAT on very weak evidence
Adoption needs only the OEM string + `0x55AA`, sane shifts,
`root_cluster >= 2`, `vol_len > 0`, root start inside the span, and
any `0x81` and `0x82` type bytes in the first ≤4 KiB of the root
cluster (`:468-517`). It never checks FAT offset/length, cluster
count, `root_cluster` against the heap, that the root cluster ends
inside `vol_len`, bitmap/upcase entry contents, boot checksum/backup
boot sector, or any `MIN_GAMES_BYTES` floor on the adopted extent.
A partially overwritten library (boot sector and root type bytes
survive, FAT/bitmap gone), a stale 1 MiB exFAT at the games offset, or
a root cluster pointing into file data containing `0x81`/`0x82`
records is adopted as Microsoft basic data at that extent, reported
`games_adopted = true`, and D60firstboot will never format it: an
unmountable games drive and/or most of the card stranded, with
installer success. Data-preserving direction, hence not high, but
there is no repair/reformat path once adopted, and the dry run
reports only a boolean — not the extent or label D60firstboot warns
with. (The clamp/tiny-extent behaviour mirrors D60firstboot; the
installer adds neither its warning nor a size floor.)

### 5. Post-stream hash mismatch leaves a bootable, unverified card
The pre-erase hash check is sound, but the image is re-read for
streaming, so an image mutated during the write (download resuming,
sync client, second installer) yields a Franken-image — head/GPT from
one version, body from another. The mismatch is detected only at
`:785-792`, after the full image including its partition table was
written and synced, and the error return does not invalidate the
table: the user is told `hash_mismatch`, but the card carries a valid
GPT over mixed partitions and will boot if inserted, undercutting
`stream_image`'s "never a half-written bootable table" invariant.
With `expected_sha256: None`, a mutated image's GPT is instead
re-CRCed into both copies by finalize and verify passes (finding 8).

### 6. Multi-device filesystems: only the named member is caught
Mount detection is dev-number match plus `same_disk` on the mount
source name (`:1168-1198`). A btrfs/ZFS mount has an anonymous dev
number and `/proc/mounts` names at most one member: wiping a second
member of a mounted btrfs array on USB/SD media (removable gate
passes, no holders exist for btrfs members) is not refused; same for
a ZFS pool member, whose source is the dataset name. Single-device
btrfs with a canonical `/dev/sdb1` source is caught by name. Not
fixed at tip.

## Medium-low

- **Nonconformant GPT shapes and arbitrary layout are accepted and
  propagated** (`:163-185,300-367,407-455,595-633`). `parse_gpt`
  accepts `count=6, entry_size=128` (768-byte array, `first_usable=4`),
  `entry_size=136`, arbitrary revision/MyLBA/AlternateLBA, zero disk
  GUID. `check_linux_image` checks names/types/non-overlap/duplicate
  GUIDs but not partition offsets, sizes, alignment, attrs
  (reserved/hidden bits preserved verbatim), `last_lba <= last_usable`,
  or that type-empty entries 7+ are actually zeroed (junk
  GUID/name/span is rewritten to both GPTs). A wrong-board image with
  right names/types but shifted/tiny `uboot`/`root` passes preflight
  and is faithfully reproduced: installer success, unbootable card,
  or a GPT sfdisk/kernel/D60firstboot rejects or repairs differently
  (UEFI reserves ≥16,384 bytes for the entry array; `first_usable=4`
  breaks the 32-sector reservation this code itself assumes).
- **Empty serial blocks the identity fallback** (`:1267-1271`):
  `find_map` takes the first of cid/serial/wwid that reads, then
  filters empty, so a present-but-empty USB `serial` yields
  `serial: None` and WWID is never asked; the dry-run/write binding
  degrades to size+path. Fixed at tip (`fact()` falls through, tested).
  Placeholder/shared serials are still accepted as identity.
- **`linux::check` has zero direct tests at base** (`:1099-1277`):
  hard-coded `/sys` and `/proc` paths; the only Linux test is name
  parsing, `write_linux_card_end_to_end` bypasses `check_target`
  despite the name, and serial extraction is untested — which is how
  the empty-serial bug shipped. Largely fixed at tip by `check_facts`
  fixtures; remaining tip gaps are findings 3 and 6 and placeholder
  serials.

## Low

- **Verify's blind spots** (`:907-976`): sectors 1–33 are skipped in
  the byte compare and the GPT check covers only CRCs, entry 6
  span/type/name and primary/backup agreement — entries 1–5
  spans/GUIDs/attrs, header usable range and alternate LBA, backup
  `entries_lba` position, entry-6 unique GUID and sector 0's
  protective start/size are never compared to expectation. Verify
  proves "a self-consistent GPT plus correct partition contents",
  not "the table that was supposed to be written". The games region
  and the image-to-games gap are not read back at all.
- **`write_gpt` ordering is not durable** (`:442-453,558-574`): no
  `sync_all` between backup and primary writes, only `flush()` (a
  no-op for `File`), so the claimed power-cut guarantee ("leaves the
  image's own GPT") doesn't hold against OS/device cache reordering;
  a cut mid-finalize can leave a primary header whose entries CRC
  doesn't match and no valid backup.
- **GUID de-pinning is v5-only; fallback predictable**
  (`:369-405,459-461,536-552`): fixed v4-style GUIDs stay identical on
  every card contrary to OA-9; the Windows/`/dev/urandom`-failure
  fallback is `time + counter XOR pid<<64`; uniqueness is never
  rechecked after randomization.
- **Swap detection is name-only** (`:1200-1209`): no dev-number check,
  so swap activated via a non-canonical node evades it (dm/md/LUKS
  swap still caught via holders). Not fixed at tip.
- **`is_whole_disk` accepts bare `xvd`** (`:1291-1294`): starts-with +
  all-alpha + len ≥ 3; refused later by the rdev check, but the
  predicate doesn't mean what its comment says and tests don't cover
  it (nor `vda1`/`xvda1`/`mmcblk0boot0`). Not fixed at tip.
- **Error taxonomy**: `block_size` open/seek errors and zero size
  propagate as internal errors, not `drive_protected` (`:1329-1337`;
  open half fixed at tip by `open_failed`); verify's image seek/read
  escape the promised `verify_failed` contract (`:941,949` vs doc
  `:894-895`).
- **Test oracle is self-generated**: the synthetic image is built by
  `write_gpt` itself, with no genimage/D60firstboot golden; no
  malformed-GPT table, probe false-adopt/false-reject, adopted
  end-to-end, verify image-region mismatch, or hash-changed-during-
  write test. `a_write_cut_short` truncates the image rather than
  cutting power at each phase.

## Refactors, in leverage order

1. Bind identity to the fd: open first (exclusively), derive
   size/rdev/serial from the handle, and have `write_linux_card`
   verify `card_bytes` against the handle before zeroing anything.
2. Probe before erasing: run `probe_library` pre-stream (as the dry
   run does), refuse/warn on clamp and tiny extents with the label,
   and compare the write's adoption answer with the dry run's.
3. Fail closed in `check_facts`: unreadable mountinfo/mounts/swaps/
   holders is a refusal, not "not in use"; cover multi-device
   filesystems (btrfs device list) or rely explicitly on the
   exclusive claim and say so in the dry run.
4. Validate the image GPT to the shape the system writes: standard
   count/entry-size/first-usable, entry sizes/offsets/alignment,
   attrs, zeroed empty entries — or pin the image by hash/manifest
   and say the shape checks are advisory.
5. On post-stream hash mismatch, invalidate both GPTs and sync before
   returning; `sync_all` between backup and primary GPT writes.
6. Verify against expectation, not self-consistency: entries 1–6,
   header fields and protective MBR compared to the finalized values.
7. Split host policy (`check_target`, cache invalidation, GUID
   randomness) behind a host seam from the GPT/stream core, so the
   macOS/Windows paths stop being dead code inside a Linux-shaped
   module.

## Checked and cleared

- GPT parse bounds: header size 92–512, both CRCs verified before
  use, count/entry-size capped and table ≤32 sectors, primary entries
  forced to LBA 2, backup entries past `last_usable`, `first_usable`
  past the entry table, allocation bounded to 16 KiB.
- `games_span` arithmetic fully checked; 64 MiB floor; games end at
  `total-34`; re-imaged card's entry 6 excluded from `image_end`.
- `check_linux_image`: exact names/type GUIDs, entries 7+ type-empty,
  overlap and duplicate-GUID rejection, finished basic-data games
  refused as an image.
- `preflight`: entries past image end and image-into-games-span
  rejected (protecting an old library's start); `DriveTooSmall`
  coding preserved through `or_code`.
- Hash: malformed/mismatched expected hash refused before any card
  byte is touched; length races fail safe.
- `stream_image` ordering: old tables zeroed and synced, body synced,
  head last and synced; interruption leaves no table.
- Cache invalidation: checked `posix_fadvise(DONTNEED)` with failure
  as verify failure; `BLKFLSBUF` EACCES/EPERM non-fatal only after
  that drop; macOS `F_NOCACHE` checked. Aliasing fake-capacity cards
  remain undetectable, as the comment states.
- `check_target` shape: files refused outside `test-hooks`,
  non-block devices refused on all hosts before the OS split,
  non-Linux real disks unsupported; rdev/sysfs binding refuses
  borrowed-name nodes; eMMC refused even if removable; logical-sector
  check fails closed; `same_disk` prefix collisions correct; exact
  `confirm_size` equality; serial exact-match semantics including
  `Some("")`.
- CRC-32 and GUID byte encodings correct; protective-MBR cover capped
  at `u32::MAX`; fallback GUID counter keeps successive calls distinct.

## Gaps

No device run, no code executed (a repo fetch tripped an
execution-risk check, so reading was plain-text via the GitHub
connector; caller `cli.rs` and D60firstboot read the same way),
no crafted image/card PoC, dedupe by report text against PR #160.
Mount-namespace, `bd_claim` and cache-reordering behaviour taken from
kernel semantics, not tested on hardware.
