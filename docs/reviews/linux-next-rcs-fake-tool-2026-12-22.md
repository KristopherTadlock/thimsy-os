# Adversarial review: `linux/tests/rcs_fake_tool.py`

Queue base `373eaef6` (527 lines); byte-identical at
current `linux-next` tip `3f3bc53d`, so every finding
stands at tip. Review only; no fixes.

Evidence: full read of the file at base, the tip diff
(empty), its consumer `linux/tests/test_rcs.py` call
sites (import, `sync_kernel_view`, `make_sparse`,
`write_exfat`/`sniff_exfat`, serial names), the
production callers in `D60firstboot` (sfdisk dump /
relocate / disk-id / part-uuid / part-type / `-N`,
mkfs.exfat, exFAT probe and serial read) and
`lib.sh` (sysfs uevent/dev/device-type reads), and the
real `libthimsy/tools/thimsy-readfile.cpp` the fake
mirrors. The local checkout tripped an execution-risk
notice and relay resources were red (tiny jobs only,
image build running), so the file was read as plain
text through the relay and nothing was built or run;
claims are by construction from the code and the
documented real-tool contracts. Deduped against PR
#160: the `test_rcs.py` review already filed the
power-cut model being atomic at tool-call boundaries
with unsynced writes always surviving, tab/newline
args corrupting the call log, and the fakes generally
having no semantics — cited where they interact, not
re-raised. The `D60firstboot` review's findings are
likewise not repeated; this pass is about where the
fake's model diverges from the tools/kernel it stands
in for, so a production bug passes here and fails on
a card.

Verdict: the shape is right and unusually thoughtful
for a fake — one JSON GPT per disk, a kernel view
that deliberately does not learn GUID writes until
reboot (OA-9), BLKPG preserving known PARTUUIDs,
sparse disk bytes so re-adoption is tested against
real exFAT-shaped bytes, a fresh serial per format,
power cuts that block every later mutating call. The
weaknesses are identity and bounds at the edges:
`sfdisk -N` accepts entries the real tool refuses,
the exFAT bytes and the JSON `fs` record are two
representations that can disagree, the power-cut
spec is unvalidated so a typo silently tests
nothing, and the sysfs tree is regular files that
production writes can corrupt.

## Medium-high

1. **`sfdisk -N` checks only where the entry starts.**
   Overlap is tested as "start inside another entry"
   (`:402-405`); the entry's end is never checked, so
   `size` running into the next partition, past
   `last_lba + 1`, zero, or negative all create the
   entry and publish it in the kernel view. The
   default-size path can itself go negative: `end`
   is aligned down to a 1 MiB grain (`:406-408`), so
   a start in the last partial grain (still
   `<= last_lba`, passing `:399`) yields
   `size = end - start < 0`. Entry number `n` is
   unvalidated — `0`, `-1`, `999` create entries
   (real GPT/sfdisk refuse outside 1..128), `06`
   creates a second entry beside `6` (distinct JSON
   key, same `part_name`, same minor, last sync
   wins), and a non-numeric `n` crashes in the
   `int(n)` UUID format (`:415`) with a traceback
   instead of a refusal. A script computing a wrong
   games extent — the exact arithmetic D60 exists to
   get right — passes here and is refused, or worse
   accepted differently, by real sfdisk.
2. **Created entries get a deterministic, colliding
   PARTUUID.** `uuid` in the `-N` line is ignored;
   every created entry is
   `c0ffee00-0000-4000-8000-%012d % n` (`:415`) — the
   same GUID on every disk, and again after a
   delete/recreate. Real sfdisk generates a random
   unique GUID. Two cards that both went through
   first boot therefore present the same games
   PARTUUID in the fake kernel view, which distorts
   any clone/by-partuuid reasoning the suite does,
   and because the fake GUID is version 4, D60's
   pinned-GUID randomization never touches it — a
   production change that started depending on
   sfdisk's GUID being unique (or on specifying
   `uuid=` itself) is invisible here.
3. **The exFAT bytes and the JSON `fs` record can
   disagree, and different consumers read different
   ones.** `mkfs_exfat` sets `fs: {complete: true}`
   whenever the mode is not `before`, even with no
   `.img` at all (`:438-451`) — the mount fake then
   sees a complete filesystem that the byte-level
   probe (fake `dd`, `sniff_exfat`) cannot find. In
   `torn` mode it writes only the boot sectors
   (`write_exfat(complete=False)`, `:246-247`) and
   records `complete: false`, but over a partition
   that previously held a complete exFAT the old
   root directory is left intact, so `sniff_exfat`
   reports the old label with `complete: true` while
   the record says incomplete. A label over 11
   UTF-16 units (or with non-BMP characters, where
   `len(label)` counts code points, `:230`) grows
   the 32-byte label entry by slice assignment
   (`:232`), shifting the bitmap/up-case entries,
   while the JSON record keeps the full label — the
   two readers then name different volumes. Real
   mkfs.exfat refuses such labels.
4. **The written exFAT is not a mountable exFAT, and
   "complete" is defined the same way in the fake
   and in D60.** `FatLength` is fixed at 128 sectors
   with the heap at sector 256 (`:193`, `:221`)
   whatever the volume: a 64 GiB volume at the
   fake's 4 KiB clusters has ~16.7M clusters needing
   ~131k FAT sectors, so the FAT the boot sector
   describes overlaps the cluster heap. The
   allocation-bitmap and up-case entries are bare
   type bytes with zero first-cluster and zero
   length (`:250`), there is no boot-region
   checksum sector, and the cluster size is fixed
   (4 KiB) where real mkfs.exfat scales it with
   volume size. Nothing here can be mounted or
   fsck'd; `sniff_exfat`'s completeness test —
   type bytes `0x81`/`0x82` present in the first
   root cluster (`:272-273`) — is the same
   definition D60's `probe_library` uses, so the
   suite cannot catch a real torn format that
   leaves those entry types with invalid clusters,
   nor a production probe that misreads a real
   mkfs layout (different heap/cluster geometry).
5. **`sniff_exfat` trusts the boot sector's geometry
   completely.** `root_cluster` of 0 or 1 makes
   `(root_cluster - 2) << spcs` negative (`:262`),
   so the root directory is read from *before* the
   partition start — a neighbouring partition's
   entries can make this region "complete" with
   that volume's label. `bpss`/`spcs` are unchecked
   bytes: a crafted or stale boot sector with
   `spcs=255` or a huge heap seeks arbitrarily far
   (overflow/`OSError` traceback out of fake
   sfdisk, not `fs: None`), and the label length
   byte is trusted to 255, reading following
   entries as label text, with `decode("utf-16-le")`
   raising on an unpaired surrogate instead of
   returning `None`. Volume length, cluster count,
   FAT and root-cluster bounds are never checked
   against the partition. This is the function that
   decides, in the fake, what the kernel would see
   at a created entry's start — the re-adoption
   safety decision — and it is less strict than
   both blkid and D60's own probe.
6. **The power-cut spec is unvalidated, so a typo
   silently tests nothing.** `cut_point` returns
   `None` for a spec with no colon and for any step
   name that never matches (`:296-301`): `mkf:after`
   runs the whole scenario with no cut and no
   complaint. A bogus mode is worse than inert: for
   sfdisk steps any mode other than `before` is
   treated as `after`, and for mkfs a mode outside
   `(torn, None, after)` skips the image write but
   still falls into `elif mode != "before"` and
   records a complete filesystem (`:438-451`) —
   `mkfs:bogus` or `mkfs:torn:extra` manufactures a
   complete `fs` over unwritten bytes, then cuts.
   The one effect a `before` cut is supposed to
   drop is also not fully dropped for GUID writes:
   the kernel random source is rewritten with a
   fresh GUID before `power_cut()` regardless of
   mode (`:366-371`), so the "before" state differs
   from a real cut. (The atomicity of the cut
   itself is already filed in the `test_rcs.py`
   review.)
7. **The kernel view is regular files, and
   production writes corrupt it.** `sync_kernel_view`
   writes `/sys/class/block/<disk>/<part>/` and
   `/sys/class/block/<part>/` as two independent
   directory copies (`:139-144`) where real sysfs
   has one object reached by symlink. D60's
   `echo change > .../sys/class/block/$1/uevent`
   (the class copy) truncates that copy's uevent to
   `change\n` — on a device the write triggers a
   uevent and the file still reads back generated
   content; here any later reader of the class copy
   in the same boot sees no PARTUUID/PARTNAME, while
   the disk-dir copy still has them, so which answer
   a script gets depends on which path it reads.
   The same applies to every modelled sysfs file
   (`size`, `dev`, `start` are writable regular
   files) and to stale state the sync never removes:
   a disk whose `removable_type` becomes null keeps
   its old `device/type` (`:127-128` writes, never
   deletes), so an MMC/SD reclassification is
   invisible. BLKPG preservation is keyed by
   partition *name* (`known[child.name]`, `:117`),
   so a recreated entry reusing a number inherits
   the previous entry's kernel PARTUUID even when
   it is a different partition, while its
   start/size/name in the view are updated to the
   new table values — real BLKPG adds one entry and
   leaves the others exactly as the kernel knew
   them.

## Medium

8. **sfdisk identity is basename-only, and its
   validation is spelling-deep.** Every operation
   resolves the disk as `Path(args).name` under
   `$THIMSY_ROOT/dev` (`:309-310`), so
   `--dump /wrong/prefix/mmcblk1`, a relative name,
   or `../mmcblk1` all operate on the fake disk; a
   script passing the wrong device path is
   indistinguishable from the right one (mkfs, by
   contrast, reads the target path as given,
   `:433`). `--part-type` stores any string
   upper-cased (`:381`) — empty, non-GUID, or a
   truncated GUID all succeed where real sfdisk
   refuses — and `--disk-id`/`--part-uuid` accept
   the all-zero GUID, a GUID already used by
   another entry or the disk, and version-5 GUIDs
   (`uuid.UUID` also accepts braced/urn/unhyphenated
   spellings), so a D60 randomization bug that
   reuses or mis-generates GUIDs passes. Partition
   numbers must match the JSON key spelling exactly
   (`06` is "no such partition" for `--part-uuid`
   but a new entry for `-N`). `--relocate` sets
   `last_lba = size_sectors - 34` for every sector
   size (`:342`): right for 512-byte sectors, wrong
   for 4Kn (backup GPT is far smaller), unchecked
   against entries extending past the new last LBA,
   and negative on a tiny disk. `--dump` writes
   partition names unescaped into the quoted field
   (`:332`), so a name containing `"` or a newline
   produces a dump D60's parser reads differently
   than real sfdisk's escaped output, and derives
   partition device names by slicing
   `len(d["name"])` off the argument (`:328`), which
   corrupts the name whenever the argument's
   basename and the fixture's `name` disagree.
   `--force` is stripped wherever it appears in
   argv (`:319-320`), so option-position bugs in
   the caller are invisible.
9. **mkfs.exfat argument and target handling accept
   what the real tool refuses.** Only `-L` is
   parsed, by first occurrence, with the target
   taken as `args[-1]` (`:430-433`): unknown
   options, `-s` cluster size, `-b`, `--force` are
   silently ignored (so a caller passing a cluster
   size gets the fake's fixed geometry and no
   signal), `-L` as the last argument crashes with
   `IndexError`, and `mkfs target -L label` formats
   the label. The target JSON is trusted: a disk
   node or a partition number absent from the table
   crashes with `KeyError` instead of a refusal,
   and there is no check of partition type, size,
   label length, or mounted state. A partition
   smaller than the heap+root geometry, or extending
   past the `.img`, is "formatted" by extending the
   image file (`patch_bytes` writes past EOF,
   `:181-184`) and recorded complete — real
   mkfs.exfat fails on a too-small volume and
   cannot write past the partition.
10. **The fake `thimsy-readfile` diverges from the
    real tool on exactly its security edges.** On
    Windows `O_NOFOLLOW`/`O_NONBLOCK` do not exist
    and are silently dropped (`:470`), so the fake
    follows symlinks and can block on a FIFO — the
    two behaviours the tool exists to prevent —
    on a platform the suite explicitly supports.
    A path beginning with `-` is a usage error here
    (`:466`) but a valid filename for the real tool
    (which only refuses the empty path; the fake
    returns quiet 1 for `""` where the real tool
    returns 64). `--max` accepts only `str.isdigit`
    spellings: `+5` and overflow are usage errors
    for the fake but parsed/refused respectively by
    the real `strtoull` path, and a Unicode digit
    like `²` passes `isdigit` then crashes `int()`.
    Error messages differ from the real tool's
    (`%s: is not a regular file` vs `%s is not…`,
    generic `ELOOP` strerror vs `is a link: not
    followed`), and a closed stdout raises a Python
    broken-pipe traceback instead of the real
    tool's clean exit 1. Scripts branch only on the
    exit code today, so all of this is latent —
    which is the point: the fake is the only
    readfile most of the suite ever runs.
11. **Failure shapes are tracebacks, and the harness
    plumbing can block or misdirect the tool.**
    Unknown tool names and empty argv crash
    (`TOOLS[tool]`, `argv[0]`, `:512-519`) after the
    call is logged; malformed disk JSON, missing
    keys, and non-integer fields crash every sfdisk
    verb the same way, so a fixture bug and a
    production refusal are indistinguishable in the
    log (both exit 1 with stderr the scripts
    redirect to their log). `log_call` runs before
    the tool and its failure (missing parent,
    unwritable path) prevents the tool from running
    at all. `root_dir()` defaults to `/` when
    `THIMSY_ROOT` is unset or empty (`:283`), so a
    stray invocation outside the harness checks
    `/.powercut` and loads `/dev/<name>` as JSON.
    `save_disk` uses one fixed `<disk>.tmp` name
    with no locking (`:97-99`), and the call log is
    appended unlocked, so concurrent fake tools
    (parallel test runs sharing a root, or a script
    backgrounding a tool) can interleave log lines
    and clobber each other's table writes;
    `d["name"]` is used as a path component
    unchecked, and `_write`/`_rmtree` follow
    symlinks planted in the fake sysfs/dev trees.
12. **`make_sparse` does not prove sparseness off
    Windows, and destroys the file on failure.**
    The POSIX branch is a bare `truncate` returning
    `True` (`:176-178`) on any filesystem, including
    ones where the later far write materializes
    zeros — the exact outcome the docstring says
    `False` exists to prevent, and the caller skips
    the whole re-adoption class on `False`. The
    Windows branch truncates/creates the file before
    `FSCTL_SET_SPARSE` and returns `False` leaving
    the empty file behind, and `size=0` seeks to
    `-1`. An existing image passed by mistake is
    truncated before any check.

## Medium-low

13. Kernel-view details are fixture-shaped:
    partition minor is always `disk minor + n`
    (`:133`), so two disks (or a high partition
    number) can publish colliding `dev` numbers that
    `lib.sh`'s dev-number matching would conflate;
    `DISKSEQ` is always 1; partition keys that
    collide after `int()` (`01`/`1`) silently merge;
    the disk's own `/dev` node is never recreated by
    sync, only partitions'. The exFAT serial is
    per-disk and only advances when an image exists,
    so formatting without bytes and later adding an
    image reuses the first serial, and two disks
    share the serial sequence. `--dump` omits
    `attrs:` and always reports `label: gpt` even
    for a fixture that is not GPT-shaped. The
    `RESERVED`/`BASICDATA` constants (`:58-59`) are
    defined and never used here, a second copy of
    values D60 and the fixtures also spell.

## Cleared

The exact argv shapes D60 uses are modelled
faithfully, including `--force` being required for
`-N`, the dump field order/widths D60 parses, GUID
writes not reaching the kernel view until reboot,
BLKPG keeping known PARTUUIDs for untouched entries,
the random-source file advancing per GUID write (the
`before`-cut case aside), a new exFAT serial per
format of a disk with bytes, torn mkfs leaving boot
sectors without a root directory on a previously
blank region, power cuts blocking later mutating
calls with a `no power` log note, and — on POSIX —
readfile's regular-file/link/FIFO/size contract and
quiet missing-file exit. Byte-identical at tip, so
no finding is tip-fixed.
