# Adversarial review: `linux/src/thimsy-update/tests/updater_test.cpp`

Queue base `373eaef6` (576 lines, 14 tests). The whole
`linux/src/thimsy-update/` directory is byte-identical at linux-next tip
`14b93135`; all findings stand at tip. Review only; no fixes.

Evidence: full read of the test, `Updater.h/.cpp`, `UpdateFile.h/.cpp`,
`Record.h/.cpp`, `Gpt.h`, `main.cpp`, the `Makefile`, `tests/run.sh`'s
suite line, `boot.cmd`'s record section and `tools/mkupdate.py`'s shape.
Built from a base extract with direct g++ under ASan/UBSan (the
Makefile's 6 GB memory guard not run): **14/14 passed; 11 of 12 named
subject mutations stayed green** (listed below; the one that went red
was refusals reporting `ok=true`). Deduped against the `Updater.cpp`
review: its findings (name-only `*_next` trust in commit,
destructive-before-validation ordering, empty-boot-id settle, unbound
root identity, read-write open in commit/settle, whole-half U-Boot
copy) are not re-filed — what is filed here is that this suite presents
none of them, so each is pinned neither way.

## Verdict

The centre is exact and unusually end-to-end for a unit suite: a fake
card with a real GPT, ustar update files, spare halves byte-checked
against the images with the installed system untouched, entries 1–3
untouched before the trial, the record's boot.cmd check word pinned as
a literal, same-boot settle leaving the trial alone, an unchanged
U-Boot not written, commit flipping boot/root (and the U-Boot entry
under the SPL-follows variant) with the copy-over path, three failed
boots rolling back, two updates alternating the halves, a stale record
cleared quietly, and CI wiring through `tests/run.sh`'s `thimsy-update`
suite (`make check`, ASan/UBSan). The weaknesses are self-oracles for
the on-disk contracts other readers depend on, whole entry points the
suite never calls, and crash/composition states sampled at one point
each.

## Medium-high

### 1. The on-disk contracts are self-oracles where another reader is literal

The fixture reads and writes the record through `kRecordOffset`, and
the `*_next` entries through `kUbootNextEntry`/`kBootNextEntry`/
`kRootNextEntry`. Moving `kRecordOffset` by a whole sector stays green
(mutation-verified), but `boot.cmd` reads sector `3fff` and entries 8
and 9 as literals — the suite would pass with the record where U-Boot
never looks. The fake card's GPT is written by the subject's own
`Gpt::makeNew`/`save` and read back by `load`, so header/entry layout
is self-consistent rather than pinned against a genimage-written card
(the type GUID's text form pins one GUID's byte order; the `*_next`
entries' unique GUIDs — the `root=PARTUUID=` the trial boot depends on
— are never asserted, nor that entries 4–6 data/info/games survive
apply/commit/settle untouched, nor that the backup GPT copy is updated
by saves after the first: the fallback test damages the primary only
in the as-set-up state). The record round-trip pins magic, state,
tries and the check word as literals — exactly boot.cmd's surface, to
its credit — but not the format word at +16, flags at +20 (the decoded
`flags` are never asserted), the version/boot-id offsets, or the
reserved zeros, and `decode`'s format and unknown-state refusals are
both deletable green (mutation-verified): a torn or stray sector with
a valid check word and a future format or state 7 is accepted, and no
case says otherwise. `kTrialBoots` is behaviourally pinned by the
three-boots test; the flag bit values are asserted only through the
constants.

### 2. `check`, `status` and `main.cpp` are never presented

The suite calls `apply`, `commit`, `settle`, `computeSlots`,
`parseManifest` and the record/hash helpers. It never calls `check()`
— so the `thimsy-update check` command's hash-every-image path and its
manifest out-parameter are unpresented (apply's internal
`check(hashImages=false)` plus its own damaged-root case cover part of
it) — never calls `status()` (returning `""` unconditionally stays
green, mutation-verified), and does not link `main.cpp` at all, so CLI
parsing, exit codes 0/1/2, and the `sys.thimsy.update.state` /
`.progress` / `.result` key writes have no case here. Of the thirteen
documented outcome reasons, six are presented (device, signature,
damaged, emmc, busy, space, plus done/none/installed/rolled-back);
family, nofile, format, nodisk, layout-through-apply, io and readback
are not — deleting the family check stays green (mutation-verified).
`bootedTrial` is exercised only through the fixture's one exact
cmdline spelling; `thimsy.slot=nextx`, the token as a substring of
another value, or a duplicated token are unpresented.

### 3. Composition and crash states are sampled once, and the filed defects are among the unpresented

Apply is never run over a pending trial — neither the successful
replacement nor the filed destructive-before-validation shape (a
damaged or wrong-device second file costing the staged trial; the
Refusals damaged case starts from no trial, so "nothing pending
afterwards" is pinned only where nothing was pending). Commit is
never presented a record that is None/Failed or `*_next` ranges that
diverged from the spare halves (the filed name-only trust), settle is
never presented an empty boot id (the filed fail-open; the fixture
always writes one), an abandoned trial with tries left and entries
present on another boot (the "never booted" rolled-back arm — only
Failed and stale-record-no-entries are presented), or entries without
a record (the cut between apply's GPT save and record write); commit's
cut between table save and record clear is likewise unpresented. The
one power cut modelled — after the U-Boot copy — is simulated by
hand-writing the image bytes, not by interrupting commit. Mixed halves
(boot in its second half, root in its first, as an interrupted commit
or hand-flipped card leaves) never occur: the fixture is all-first,
then all-second. An image exactly filling its half is unpresented
(refusing exact fit with `>=` stays green), a same-size changed U-Boot
is unpresented (weakening the unchanged comparison to an 8-hex-digit
prefix stays green; the presented pair differs in size as well as
content), and SPL-follows commit with no `uboot_next` is unpresented.

## Medium

### 4. The archive and manifest are one hand-modelled dialect each

`tarOf` is the test's own ustar writer; an archive actually written by
`tools/mkupdate.py` (Python `tarfile`, USTAR_FORMAT) is never presented
to the C++ reader, and `test_mkupdate.py` never presents its output to
it either, so the two readers/writers are each checked against a model
of the other. Within that dialect, the tar header checksum and the
duplicate-member refusal are both deletable green
(mutation-verified); prefix fields, non-regular typeflags, truncated
headers/data, manifest-not-first, a member whose size disagrees with
the manifest, a missing member, an extra member, and a manifest over
64 KiB are all unpresented. `parseManifest` gets four refusal shapes
(format 2, no root, bad sha, duplicate key); accepting `size=0` stays
green (mutation-verified), and missing device/family/version, an
unknown `image.<name>.*`, CRLF or spaced `key = value` lines (trim
handles them, unpinned), size trailing junk/overflow, and sha
length/case beyond the one uppercase `isSha256Hex` case are
unpresented. The manifest builder computes expected hashes with the
subject's `sha256Hex` — sound, since the known vectors pin it.

### 5. Identity inputs are always complete and well-formed

`bootdisk` is always the full four keys with safe names; a missing
file, duplicate keys, an unsafe or missing `BOOT_DISK` (the nodisk
reason), a `ROOT_PART` naming another disk (the filed unbound-root
shape), a missing/garbage sysfs `start`, and `BOOT_EMMC` values other
than `0`/`1` are unpresented. `Options.disk` is never set, so the
override that bypasses the eMMC refusal in `diskPath` has no case;
`Options.chunk` is always 64 KiB (the filed `chunk = 0` hang, a chunk
larger than an image, and 1-byte chunks are unpresented);
`device`/`family` are always set. Progress is collected and only the
final `"ready 100"` asserted: reporting 100 for every writing/verifying
step stays green (mutation-verified), and the checking/committing/
installed states, monotonicity and the cap at 99 are unpinned. The
`log` callback is never set. `ubootBoot()` is a hand model of
boot.cmd's try counting; the script's charger-boot no-try path and
write-back-failure refusal are outside the model, so the suite's
three-boots story is the model's, not the script's.

### 6. GPT, slots and disk failure shapes are sampled

GPT damage is one shape (four junk bytes in the primary header);
entry-array CRC damage, a damaged backup, both copies damaged, entry
count/size variants, 4 KiB sectors (the fixture is 512 throughout),
duplicate entry names, and name/attributes/unique-GUID encoding
round-trips are unpresented. `computeSlots` refusal is one shifted
entry; a missing entry, data inside a pair, and unequal halves are
unpresented. The disk is always a writable regular file with no fault
injection, so the io and readback reasons are unreachable in this
fixture, and commit/settle on a read-only card (the filed
failure-instead-of-`none`) has no case. Image sizes are all
comfortably inside their halves except the one oversize refusal; the
spare tail beyond a smaller image, and what commit's whole-half U-Boot
copy does with it, are unasserted.

## Medium-low

### 7. Harness and fixture edges

No test-count or name floor: the Makefile wildcards `tests/*_test.cpp`
and `run.sh` runs the suite binary, so deleting a `TEST` (or the whole
Refusals case) stays green by construction. Fixture `writeText` does
not check `fwrite`/`fclose` and `mkdirs` checks nothing, so a fixture
write failure can masquerade as a subject result. `crc32` has one
vector (no empty input), `Sha256` reuse/`hex()`-twice is unpresented,
record version/boot-id truncation at 63/39 bytes and short-`len`
decode are unpresented, and refusal `detail`/`version` fields are
mostly unasserted (refusal `ok=false` is pinned — that mutation went
red).

## Cleared

Exact spare bytes with the installed halves untouched and entries 1–3
unmoved before the trial; the record's state/tries/flags/boot-id after
apply; same-boot settle leaving a fresh trial alone; unchanged U-Boot
skipping both the write and the `uboot_next` entry; damaged-image,
wrong-device, unknown-signature, eMMC, trial-boot, spare-root and
oversize refusals with their exact reasons; commit's flip, U-Boot copy
to the fixed entry, record clear with version kept, and idempotence;
the SPL-follows flip; three-failed-boots rollback with idempotent
settle; alternation over two updates with the first system intact in
its halves; stale-record clearing; SHA-256/CRC-32 known vectors and
piecewise hashing; backup-GPT fallback; the tiling refusal naming
"layout".

## Gaps

Built and run from a base extract with direct g++ under ASan/UBSan,
not through `make check`/`tests/run.sh`/CI (the Makefile's memory
guard and suite wiring were read, not run). Twelve named mutations:
record-offset-moved, family-check-deleted, tar-checksum-deleted,
tar-duplicate-deleted, manifest-size0-allowed,
record-format-unchecked, record-state-unbounded,
uboot-unchanged-by-prefix, progress-always-100,
space-exact-fit-refused and status-emptied stayed green;
refusal-ok-true went red. No device, card, U-Boot/boot.cmd or
mkupdate.py cross-run; `main.cpp`, `check()` and `status()` behaviour
assessed from source because the suite does not call them. Extract
cleaned up.
