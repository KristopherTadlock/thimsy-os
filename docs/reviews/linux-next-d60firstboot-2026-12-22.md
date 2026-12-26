# Adversarial review: `linux/board/common/rootfs-overlay/etc/init.d/deferred/D60firstboot`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (780 lines). The file is
byte-identical at current linux-next tip `b7f38abd` and on PR #164
(`af0ddc04`), so every finding stands at tip and survives #164.

Deduped against the initial adversarial review (INDEX_PENDING written
without a link check, seed failure still retypes — cited, not
re-raised), the Session.cpp review (a lost games-drive announcement
after a cut between retype and announce seeds Nano empty — cited),
and the test_rcs review (fake-world coverage shape). This file is the
first-boot state machine itself: GUID randomisation, backup-GPT
relocation, games entry creation/adoption, exFAT format, pack-in
seeding, Nano index seeding, and info retirement, running deferred
after Nano's first frame beside same-uid games.

Evidence: full read of the script plus `init/lib.sh` (boot-disk
resolve/save/load, eMMC test), `rcD`, `rcK`, `S00base` (run/config
folder ownership, bootdisk save, info mount), `init.conf`,
thimsy-session's `VolumePolicy.cpp` (boot-disk and info-stub rules,
serial naming), the pack-ins package makefile, Nano's scrape-index
writer, and the D60 sections of `linux/tests/test_rcs.py` with the
fake sfdisk in `rcs_fake_tool.py`. Probes: `parse_entry` extracted
and run against comma-bearing names, and shell arithmetic overflow
shapes. No device run; no shellcheck on this machine.

## Verdict

The power-cut state machine is genuinely careful — state is re-read
from the GPT every run, basic-data is only ever set over a made
filesystem, adoption is one sfdisk write, a read error never formats,
and the lock/probe/seed names live in root's `boot/` folder where
Nano cannot plant them. The weaknesses are identity at the edges:
names are parsed by comma-splitting, GUID randomisation keys on
entry names, the boot disk is trusted from a file with a fail-open
eMMC test, "complete exFAT" is two directory-entry type bytes, and
several failure paths (seed unmount, serial/marker, hangs) settle
into states no later boot revisits.

## Medium-high

### 1. GPT names are comma-split, so `games,backup` is "games" and gets formatted

`parse_entry` splits the sfdisk dump line on commas (`IFS=,`,
`:139`) and strips one pair of quotes from the `name=` field
(`:154-156`). A GPT name containing a comma is therefore truncated
at the comma. Probe-verified against the extracted function:

- entry 6, type Linux reserved, `name="games,backup"` parses as
  `GE_NAME=games` — exactly the shape `firstboot` treats as "ours
  and still empty" and hands to `mkfs.exfat`.
- entry 5, type basic data, `name="info,old"` parses as
  `IE_NAME=info` — `retire_info` retypes a user's partition.

The header's promise — "an entry 6 of any other type or name is the
user's and is left alone" — holds only for names without commas
(and, by the same split, a name containing `",` or an escaped quote
is at the mercy of sfdisk's dump escaping, which nothing here
models). The fake sfdisk in `rcs_fake_tool.py` writes names
verbatim with no comma or quote case, so the whole test world
presents one name dialect. Identity for a destructive format
should not be a truncated string: `name=` is the last field sfdisk
prints, so taking the rest of the line, or comparing the raw field,
closes this without a JSON parser.

### 2. "Complete exFAT" is two type bytes; a broken adopted filesystem is adopted forever

`probe_library` (`:320-377`) calls a region complete when the boot
sector signature/shifts look sane and the first ≤4 KiB of the root
cluster contains a 0x81 and a 0x82 entry (`:359-368`). It never
checks the FAT offset/length, cluster-heap bounds against the
volume length, the bitmap/up-case entries' own start clusters and
lengths, the boot-region checksum, the backup boot sector, or the
dirty flag. A format cut after the root directory was written but
before the FAT/bitmap were flushed, or a stale exFAT from a deleted
partition whose heap is partly overwritten, passes and is adopted
basic-data in one write. From then on every boot takes the
"entry 6 is basic data: games is done" path: if thimsy-session's
fsck/mount then fails, the drive is in error forever with no
recovery short of the user deleting entry 6 on a computer — the
script that created the state never re-examines it.

The arithmetic around it is unbounded shell signed-64:
`ADOPT_SECTORS=$(((_vol_len << _bpss) / SSZ))` (`:369`) wraps for a
corrupt/huge VolumeLength (probe: `9223372036854775807 << 9` is
-512 in this shell), yielding a negative or truncated extent that
sfdisk refuses — retried identically every boot, games never made,
and the read-error rule means it is also never formatted. The clamp
that is supposed to bound it computes `_room` from the caller's
global `start` (`:370`), not from `probe_library`'s own `$1`, so
the bound is correct only by dynamic-scoping accident. And
`read_disk` (`:273-277`) accepts any non-empty dd output: a short
read makes `le` fail and the probe return "unknown" (retry next
boot) forever, while a short root-directory read that still yields
32 bytes can miss the bitmap/up-case entries and return "no exFAT"
— the format path — over a library whose root directory extends
past the readable region.

### 3. A failed seed unmount leaves the library mounted read-write at a second path

`seed_packins` warns if `umount "$SEED"` fails and continues
(`:486-488`); `format_and_retype` then retypes, announces, and
reports ready. The seed mount stays at
`/run/thimsy/boot/firstboot.seed` for the rest of the boot.
`boot/` is 0755 root, so Nano and same-uid games can traverse it
and read/write the whole library through the seed path — bypassing
thimsy-session's eject, read-only-on-error, and fsck state for
`/storage/<serial>`. Worse, the failure is forceable: a game that
polls `boot/` during the copy and holds a pack-in file open makes
the unmount fail busy, pinning that second mount. Nothing later
retries the unmount, and `rmdir "$SEED"` failing is silent. The
retype should not proceed (or the mount should be made private /
in a 0700 folder and verified gone) while the seed mount stands.

### 4. The boot disk is trusted from a file, and the eMMC test fails open

`firstboot` takes `BOOT_DISK` from `thimsy_load_bootdisk`
(`:707`), which reads `/run/thimsy/bootdisk` with no ownership,
regular-file, or format check (`lib.sh:419-431`), and never
revalidates it against the mounted root. In the normal path
S00base writes that file root-owned in the 1775 sticky folder, so
Nano cannot replace it — but if the save failed (it is silent:
`thimsy_save_bootdisk` returns 0 when the folder is missing, and
the printf result is unchecked by its caller), a same-uid game can
plant a bootdisk naming another disk before the deferred scripts
run, and D60 will create/format entry 6 on it. The saved
`BOOT_EMMC` is ignored; instead `thimsy_is_emmc` (`lib.sh:296`)
is re-run and fails open: an mmcblk disk whose `device/type` is
missing or unreadable is "not an eMMC" and gets partitioned,
against decision I40. There is also no shape validation — a
`BOOT_DISK` containing slashes reaches `DISK_DEV=$R/dev/$BOOT_DISK`
and the sysfs size path unchecked. For the one script that formats
a partition, identity should be re-derived (root mount
major:minor) or at least checked: root's own regular file, a bare
disk name, and mmcblk-without-a-type refused.

### 5. GUID randomisation keys on entry names, so a renamed image entry keeps its pinned GUID silently

`parse_entry` queues an entry for randomisation only when its
version-5 UUID sits under one of the names `uboot|boot|root|data|
info` (`:176`). Rename `root` on a computer (or an image variant
that names entries differently) and its pinned GUID is never
replaced — and because `PINNED` is then empty and the disk GUID
may already be random, `randomise_guids` returns success with no
warning (`:245`). Two such cards in one device still share
`root=PARTUUID=`, the exact OA-9 failure step R exists to prevent,
now invisible. Conversely a user's own partition named `root`
anywhere on the disk gets its GUID rewritten. The image entries
are 1–5 by construction (E.6); keying on entry number (with the
name as a cross-check that warns on mismatch) matches the
identity the rest of the script already uses for entries 5 and 6.

### 6. Nothing has a timeout, and shutdown KILLs through the trap after ~15 s

Every external step — dd, sfdisk, mkfs.exfat, mount, the pack-in
`cp -r` — is unbounded, on a failing SD card whose kernel retries
can stall for minutes. While D60 hangs it holds the lock, rcD's
sequence stalls (D62fwcheck and the deferred-done mark wait), and
the setup wizard sits on its configuring page. At shutdown the
`TERM HUP INT` trap (`:768`) only buys rcK's 10 s lock wait plus
its 5 s TERM wait; then rcK KILLs everyone, D60 and any in-flight
sfdisk/mkfs/cp included. A user powering off during a legitimate
pack-in copy longer than that window gets the KILL the trap was
meant to prevent — recoverable by the state machine for mkfs/cp,
but a torn primary GPT if it lands in a retype/create write, with
only the backup GPT and the kernel's `gpt` fallback between the
card and an unbootable primary (U-Boot's backup-GPT behaviour is
not evidenced in tree). If D60 is killed without rebooting, the
lock directory remains and any rcD re-run reports "already
running" for the rest of the boot.

## Medium

- **Serial/marker failure loses the pack-in index permanently.**
  If `exfat_id` cannot read the new serial (`:665`) or the
  INDEX_PENDING write fails (`:668`), the script retypes anyway
  and reports ready; the basic-data path on later boots only
  recovers an index when a marker exists, so no marker means
  Nano's pack-in box art is never seeded, with only a log line.
  (Seed-copy failure retyping is the initial review's finding;
  this is its serial/marker sibling.) The marker is the only
  record that an index is owed — its absence after a seeded
  format should itself be recoverable state.
- **"Index has games" is a grep dialect.** `seed_index` decides
  Nano already has games by `! grep -q '"items": *\[ *\]'`
  (`:571`): an index pretty-printed with the empty array across
  lines, or with a nested/journal empty `items` beside a real
  one, is misjudged in opposite directions — pack-in art never
  seeded, or Nano's real index replaced. A `thimsy-readfile`
  failure for any reason other than size (permission, I/O) is
  treated as "over the limit, has games" and the marker is
  dropped (`:577-582`); an `index.json` that is a directory
  fails the publish and retries every boot forever. The publish
  also races Nano's own scrape save (tmp+rename): last writer
  wins, and the reload property is set after the fact. An
  existing `nano_scrape` folder's owner/mode are never repaired,
  so a root-owned folder leaves Nano unable to save its index
  afterwards.
- **Games goes after every existing entry, wherever the library
  was.** `start` is computed from `MAX_END` over all entries, so
  a user entry 7 (or a stray high entry) pushes games past it —
  an old library sitting in the gap before entry 7 is never
  probed and is orphaned, and if the tail space is under the
  minimum the script returns "no room" with info left basic-data
  for vold to mount. The adoption story assumes entries 1–5 are
  all there is; nothing warns when they are not.
- **The probe file is world-readable while it holds disk bytes.**
  `boot/` is 0755 and dd creates `$PROBE` with the default umask,
  so during the run (and indefinitely if the script is killed)
  same-uid games can read the adopted library's root-directory
  listing out of `firstboot.probe`. The seed mount likewise takes
  default mount options (no nosuid/nodev/noexec) and `cp -r`
  preserves nothing and verifies nothing; the 64 MiB minimum
  partition is never checked against the pack-ins' actual size,
  so a small card gets a full drive of partial pack-ins (the
  retype-anyway half is already documented).
- **Announcements are one-shot and asymmetric.** `announce` runs
  only on the format and adopt paths (`:687`); the cut-after-
  retype gap is the Session review's finding. `retire_info`
  never announces entry 5 at all — thimsy-session ignores boot-
  disk info by rule, so this is Android/vold-facing only, but
  within the first boot nothing tells any listener info changed.
- **Corrupt-table arithmetic is trusted.** `LAST_LBA`, `SSZ`, and
  each entry's start/size from the dump are used in shell
  arithmetic without range checks: a start+size that wraps
  signed-64 makes `MAX_END` miss an entry and `start` land inside
  it (sfdisk then refuses the overlap, so this fails safe but
  wedges), and `free_mib` truncates toward zero for negative
  space. `THIMSY_GAMES_NAME`/`LABEL` from init.conf are
  interpolated into the sfdisk input line unescaped — trusted
  rootfs content, but the same comma/quote dialect as finding 1.
- **The wizard is left without a ready line on several settled
  paths.** No-room, user's-entry-6, unknown/eMMC boot disk, and
  the no-device-node return (which exits 0, "finishing at the
  next boot") write no setup step; only the done/adopted/basic
  paths write "The games drive is ready." Whatever the wizard
  keys completion on, its log and the script's exit code disagree
  about whether first boot finished.
- **Architecture: one shell script re-implements three other
  components.** GPT dump parsing, exFAT boot/root parsing, volume
  serial naming (duplicated from VolumePolicy's serial4x4), and
  Nano index JSON inspection (duplicated from Nano's own parser)
  all live in 780 lines of ash, beside Android's separate
  setup.sh pack-in logic. Each copy has its own dialect, and
  findings 1, 2, and the index grep are those dialects diverging.

## Cleared

- Power-cut recovery shape: state re-read from GPT each run,
  reserved+games reformatted, adoption a single write, marker
  written and synced before the retype, serial re-checked on
  recovery, stale/wrong markers dropped.
- The basic-data invariant: entry 6 is basic-data only over a
  made or adopted filesystem; info retired only once games is
  basic-data and named games; a user's entry 6 or entry 5 (comma
  names aside) is left alone.
- Read-error-never-formats in the probe path, and GUID handling:
  version-4 check, collision check against disk+entry GUIDs,
  re-read after writing, partial failure retried next boot while
  other steps proceed.
- Name-planting discipline: lock/probe/seed in root's `boot/`,
  index folder entered with `cd -P` and real-path comparison,
  publish by hard link with `ln -n`, index read through
  thimsy-readfile, marker/tmp in root's `.config`.
- thimsy-session already ignores boot-disk info at any size and
  reserved-typed games, so the deferred timing does not expose
  info as a drive on Linux.
- Test coverage is unusually deep: fake-world power cuts at every
  step (twice), re-adoption, renamed/small/clamped libraries,
  read-error, pack-ins, index link shapes, setup log, 4K-sector
  sdX disk. The findings above are shapes that world does not
  present (comma names, broken-but-adoptable exFAT, unmount
  failure, renamed image entries, hangs), not untested main paths.

## Refactors, in leverage order

1. Parse `name=` as the rest of the dump line (or move GPT parsing
   into a small helper with the exFAT probe), and present
   comma/quote names in the fake sfdisk.
2. Validate the boot disk before destructive work: root's own
   bootdisk file or re-resolve from the root mount, bare-name
   shape, mmcblk-without-type refused, saved BOOT_EMMC honoured.
3. Bound and validate the exFAT probe (volume/heap/FAT/root
   cluster arithmetic with overflow checks, bitmap/up-case entry
   fields), and give an adopted-but-unmountable drive a recovery
   path instead of "done" forever.
4. Seed mount in a root-only folder, verify the unmount (lazy
   unmount + check) before retype/announce; probe file 0600.
5. Randomise GUIDs by entry number 1–5, warning on name mismatch
   instead of silently skipping a renamed entry.
6. Timeouts on dd/sfdisk/mkfs/cp (or a watchdog that at least
   releases rcD and the wizard), and a shutdown grace that scales
   with the step in progress rather than a flat ~15 s to KILL.
7. Make index-owed state recoverable without the marker (seeded
   pack-ins + no index + basic-data games), and decide
   has-games with Nano's JSON shape rather than a grep.

## Gaps

No device run: sfdisk dump escaping for comma/quote names, real
sfdisk in-use behaviour for the non-`--force` writes, exFAT
root-directory layouts from Windows/mkfs.exfat, and U-Boot's
backup-GPT fallback are from code, the fake tool, and docs, not
hardware. The script was not executed end-to-end; probes covered
`parse_entry` and arithmetic shapes only. Tip and PR #164
assessed by diff (byte-identical).
