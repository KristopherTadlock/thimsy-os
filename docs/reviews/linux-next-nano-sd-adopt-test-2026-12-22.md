# Adversarial review #422: `nano/test/unit/NanoSdAdopt_test.cpp` (413 lines)

Reviewed at queue base `373eaef6`. Test, `NanoSdAdopt.cpp` and
`NanoSdAdopt.h` are byte-identical at base and linux-next tip
`6ec58779c` (empty diff; test sha256 `98284643…`). Review only,
no fixes. Subject `NanoSdAdopt.cpp` (156 lines) and `.h` remain
in the queue and are not reviewed here except where this test
pins — or fails to pin — their contract.

Dedupe: the `NanoSdMove.cpp`, `Volumes.cpp`/`volumes_test.cpp`
and installer `storage.rs` reviews do not cover `sdadopt::*`
helpers (grep: no `setAside`/`keepName`/`mergeItems`/
`esdeDecide` findings there); nothing below repeats them.

Evidence: full read of the test, subject and header; callers in
`NanoSdMove.cpp` (`stageItems` ~:1005, `esdeSdTick` ~:1184,
`esdeSetupAfterMove`, `esdeHomeMoveEnd`, `sdKeepCopy` ~:2679,
`sdCardRoot` :534), `NanoMenuScraper.cpp` index load
(~:150-210), `NanoMenuRomSeed.cpp` keep-copy (~:346); build
wiring (`nano/build/sources.txt:535`,
`nano/build/unit-closure.txt:81`, `tests/unit/test_nano_units.py`
closure) — the test is wired in. Built and ran locally at base
bytes with the repo's fixture gtest: **15 tests, 0 failed**.
Probes and 10 mutations below; relay amber, so no laptop job
beyond tiny posting.

## Verdict

The never-overwrite core is genuinely pinned: set-aside and
keep-name collision walks, byte preservation, damaged-index
verdicts, the owner test-42 recovery narrative, and the
card-wins merge happy path. Removing the set-aside destination
check fails 2 tests; capping keepName's dated walk at 1 fails
1. The gaps are at the shape/identity edges the card can
actually present: a card item file that parses but is not
item-shaped, a USB volume wearing the chosen card's id, and a
same-file check whose fields are individually unpinned. Eight
of ten mutations survive.

## Medium

1. **A card file that parses but whose `items` is not an array
   is merged over, not set aside — and no test presents one.**
   `ADamagedCardCopyIsNotMerged` (:190) covers binary, empty,
   truncated and `[]` card text, and `itemsReadable` true/false
   for those shapes only. Probe at base: `itemsReadable("{}")`
   and `itemsReadable("{\"items\":{}}")` are both true (object
   check only), and
   `mergeItems("{\"version\":1,\"items\":{\"rom\":\"/a\"}}", mine…)`
   returns `Merged` with the card's `items` silently replaced
   by mine's — the card entry is gone, no set-aside. Through
   `stageItems` that merged text is staged onto the card, so a
   torn/foreign `index.json`/`names.json`/labels file that
   happens to parse as an object loses its entries instead of
   being preserved beside itself, against the header's
   card-wins/never-overwrite contract. Related unpinned merge
   behaviour, all probe-verified: duplicate keys within mine
   are both appended (`have` is never updated for mine's
   entries; mutation adding that insert survives), a card
   entry missing the key blocks a mine entry missing the key
   (both key `""`) while non-object mine entries are dropped
   and non-object card entries kept, mine `[]` merges as
   `Merged` rather than `MineBad` (currently unreachable:
   `stageItems` text is generated or `itemsReadable`-guarded),
   and card `version:1` wins over mine `version:2` in the
   output (the labels caller guards this via `fileMovable`;
   index/names do not, and `OwnersCardOfTest42` merges v1 card
   names with v1 mine so it cannot show it). Mutation making
   non-array card `items` return `CardDamaged` survives all
   15 tests.

2. **The chosen-card path never tests a USB volume; a cloned
   volume id gets `Move`/`UseAsIs`.** `ADeviceSetUpBefore…`
   (:250) asserts a USB drive is rejected when `want == ""`
   (:260-261), but `TheChoiceWaitsForItsCard` (:222) and every
   other `want == cardId` case keep `slotCard = true`.
   `esdeDecide` ignores `slotCard` on the want path; probe:
   `want == cardId`, `slotCard=false`, internal files present
   → `Act::Move`; no internal files → `UseAsIs`. Reachable:
   `sdCardRoot()` is "the first removable volume Nano can
   write to, the slot's before a USB drive's"
   (`NanoSdMove.cpp:534`), so with the slot empty a USB drive
   imaged from the chosen card (same FAT volume serial
   `XXXX-XXXX`) is the root `esdeSdTick` feeds in, and the
   move/store adoption targets it. Mutation requiring
   `slotCard` on the want path survives. Same unpinned corner:
   `triedThisMount=true` with no internal files still returns
   `UseAsIs` (mutation blocking it survives) — plausibly
   intended, but nothing records the decision.

3. **`sameFile`'s fields are individually unpinned; only the
   rename-to-new-inode case is tested.**
   `SetAsideIfSameLeavesAFileWrittenSince` (:152) replaces the
   file by rename (new inode) and asserts `sameFile(now,now)`.
   Mutations dropping size+mtime (dev+inode only) and dropping
   inode both survive all 15 tests. That matters for the
   caller: `NanoMenuScraper` stats via `fstat` on the open fd,
   then `setAsideIfSame` compares against a fresh `lstat`, on
   a card filesystem (FAT/exFAT via FUSE) where mtime
   granularity is coarse and inode identity is synthesized.
   An in-place same-size rewrite by the other Nano process
   within one mtime tick is exactly the case size/mtime exist
   for, and no test rewrites in place, changes only size, or
   changes only mtime. Host tmpfs/ext4 behaviour in the test
   cannot show the FAT/FUSE identity behaviour either way —
   stated as a gap, not a demonstrated subject bug.

## Low

4. **`OwnersCardOfTest42` simulates the caller by hand and
   asserts its own writes.** It calls the pure helpers in the
   order the narrative claims (`esdeDecide`, `indexVerdict`,
   `setAsideIfSame`, `mergeItems`) but never `esdeUseCard`,
   the scraper load, or the move; "systems.json untouched"
   (:341, :368) is true because nothing invoked could touch
   it. It is a good helper-level regression script, but it
   cannot catch caller wiring/order regressions (e.g.
   `esdeSdTick` only computing `internalHasFiles` when
   `cardId == want`, or `afterHomeMove` argument order).
   Within it, `root.find("items")->arr` (:363) dereferences
   unchecked — a merge regression yields a crash, not a
   failure — unlike `MergeKeepsTheCardsEntries` (:182) which
   asserts first. `ButtonLabelsMergeByGame` (:403) asserts by
   substring search rather than parsing, so `"Spin"` anywhere
   in the output passes.

5. **Collision exhaustion and non-regular destinations are
   unpinned.** No test fills the 99-name walks: `setAside`
   returning false and `keepName` returning `""` (callers
   `sdKeepCopy`/RomSeed then fail the copy) are unexercised,
   as are symlink/FIFO destinations. Probe: current behaviour
   is safe — `setAside` on a symlink to a regular file
   returns false and leaves it; a `.bak` symlink to
   `/etc/hostname` is passed over for a dated name — but a
   regression to `stat`/`access` checks would not be caught,
   on a card whose contents are not trusted. The sequential
   tests also cannot show the check-then-write race:
   `keepName` returns a name and `sdKeepCopy` later
   rename-replaces it via `sdWriteFileSync`, so a second Nano
   process creating a different `.bak` in between is
   overwritten (RomSeed's `O_EXCL` open does not have this
   hole); likewise `setAside`'s lstat-then-rename. Two Nano
   processes are an explicit design case (:152 comment), so
   the concurrency contract is worth one pinned test or a
   stated decision.

6. **Harness blind spots.** `names()` (:46) skips every
   dotfile, so the "nothing deleted/left" counts (:149 size
   1, :382 size 5) cannot see a stray dotfile (the codebase's
   own temp suffix style is `.nanotmp`); `readFile` returns
   `""` for both missing and empty, so content assertions
   alone cannot distinguish them where existence is not
   separately asserted. `Utc` (:60) does not check
   `setenv`/`tzset` success — `kWhen` itself is correct
   (1795860900 = 2026-11-28 10:15:00 UTC, verified).
   Truth-table holes that are currently unreachable or
   trivial, recorded for completeness: `indexVerdict`
   mutation making `readError` unconditional survives, but
   the scraper caller only sets `readError` when `!whole`
   and `parsed` only when `whole`; `afterSetupMove` XOR
   mutation survives on the untested `(true,false)` input.

## Mutations (10)

Killed: set-aside destination check removed (2 fail);
keepName dated walk capped at 1 (1 fail).
Survived: sameFile dev+inode only; sameFile without inode;
esdeDecide want-path requiring slotCard; indexVerdict
readError unconditional (unreachable combo, finding 6);
mergeItems suppressing duplicate mine keys; esdeDecide
triedThisMount blocking UseAsIs; mergeItems non-array card
items → CardDamaged; afterSetupMove XOR.

## Gaps

No device/FAT/FUSE run; same-file identity, volume-id and
rename behaviour on the real card stack are untested here and
in the file. No concurrency test (two processes) was run.
Subject files `NanoSdAdopt.cpp`/`.h` remain queued for their
own reviews; findings 1-3 are stated as test-contract gaps
with probe-verified subject behaviour, not as a subject
review.
