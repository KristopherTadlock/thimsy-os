# Adversarial review: `nano/NanoMenuNdsBanner.cpp`

Date: 2026-12-27 · Review #494 · Review only, no fixes
Reviewed at queue base `373eaef6` (360 lines). Byte-identical at
linux-next tip `0d1b6b608` (re-verified 2026-12-27: same blob
`7369cd18…` at both), so every finding stands at tip. Queue pick:
entries above it are patches, docs and data (the later phase), so
this was the next code/build entry.

Evidence: full read of the file, `NanoNdsBanner.h` and the
`NanoMenu.h:5099-5125` state block; consumers
`NanoMenuRender.cpp` (tile/carousel icon), `NanoMenuXmb.cpp`
(prefetch at scan and name-apply, title use in
`applyRomNameOverrides` and recents), `NanoMenuScraper.cpp`
(`ndsBannerTick` caller, `scraperFreeBoxart` lifecycle),
`NanoMenu.cpp` theme derivation and GL teardown,
`NanoMenuPS3Menu.cpp` live Home Theme switch,
`nano/build/sources.txt` (`[core]` for this file; the parser
`NanoNdsBanner.cpp` is also in `[test-unit]`), and
`nano/test/unit/NanoNdsBanner_test.cpp` (13 tests, parser only).
Verified with a VM probe against verbatim copies of the record
read/write and identity helpers plus a state replica of
`ndsBannerTex`/`ndsBannerFreeAll`: the 512-entry texture cap,
rename-failure handling, a symlinked temp path, trailing garbage
and embedded-NUL titles in a record, and identity collisions.

Deduped against PR #160: the `NanoMenu.h` review already filed
this subsystem's resident-unbounded caches (4 KB of pixels per
ROM retained until drawn, title/ident never evicted) and the
O(n²) prefetch holding `mNdsBannerMu` across per-ROM `stat`,
record reads and linear queue finds — cited, not re-raised. The
wrong FNV-1a offset basis (`1469598103934665603`, a digit short)
was filed in the usb-gadget review; this file is another copy
(`:22`). The private atomic-write/read helpers are the same
missed-sharing family as finding 10 of the `NanoScummvmList.cpp`
review (#493). What follows is new.

## Verdict

A thoughtful boot-window design wrapped around three state
machines that each lose something permanently. The path-only
cache copy served while storage is still mounting, the
claim-then-fill in-flight marker, the retry hold-off and the
batch-then-resort tick are all the right shapes. But the texture
cache's only eviction path destroys icons it can never reload,
the theme gate caches its answer for the life of the process in
a UI that switches themes live, and the storage-returns
reconciliation adopts an identity while discarding the pixels it
just read. Around that, identity is size-plus-one-second-mtime,
and the disk cache has no eviction, no error reporting and
weaker file discipline than the parsers it caches for.

## Medium

1. **The 512-texture cap frees every icon permanently.**
   `ndsBannerTex` moves the pixels out of `mNdsBannerPix` on
   first draw (`:333`) and the ROM stays "known"
   (title + ident present), so it is never re-queued. When the
   texture map reaches 512 entries, the next upload calls
   `ndsBannerFreeAll()` (`:349`), deleting all 512 textures —
   and every one of those ROMs then takes the
   known-but-no-pixels path (`:344-348`), records a permanent
   miss entry, and returns 0 for the rest of the process.
   Probe (state replica): after the 513th icon, ROM 0 returns
   0 forever while ROM 512 works. Miss entries for rejected
   ROMs count toward the 512, so a library of 512 bad/empty
   banners plus one good one triggers the same wipe. A DS
   library over ~512 titles — unremarkable on a card — loses
   every banner icon it had already shown, silently, mid-scroll.
   Eviction needs a reload path: drop the ident/title claim (or
   keep the pixels) for evicted entries so they re-parse, or
   evict LRU-style instead of all-at-once.

2. **`ndsThemeSelected()` caches forever in a UI that switches
   themes live.** The static `cached` (`:222-230`) is set from
   the first non-empty property read and never revisited. The
   Home Theme setting applies live (`NanoMenuPS3Menu.cpp`:
   "apply immediately", flips `mNdsTheme` in memory), and this
   file's own comment at `:336` anticipates "theme switched
   live" — but `ndsBannerPrefetch` and `ndsBannerTick` gate on
   the cached value, not `mNdsTheme`. Boot in XMB, switch to
   DSi: prefetch never runs and tick never re-applies titles
   (icons still arrive one-by-one through the draw path, titles
   never sort in) until the process restarts. Boot in DSi,
   switch away: prefetch and the tick's re-sort keep running
   under the other theme. The cache also diverges from
   `NanoMenu.cpp`'s derivation, where Minima/ES-DE win over
   DSi: `ndstheme=1` with the Minima fallback bool set means
   `mNdsTheme` is false but this gate says true. The early-boot
   concern in the comment (persist properties not yet loaded)
   only needs caching until the first value, or keying off
   `mNdsTheme` once it is initialised; it does not need a
   process-lifetime latch.

3. **Storage-returns reconciliation discards the pixels it
   read, and compares titles only.** In
   `ndsBannerWantsParseLocked`'s identity-0 path (`:198-205`),
   the keyed record is read into `t`/`px`; if `t` equals the
   served title, the identity is adopted and the function
   returns "no parse" — `px` is thrown away. Two losses follow.
   If the path copy was a known-bad `NDSX` mark (title `""`,
   no pixels) and the keyed record is a valid banner whose
   title is also empty, the icon that was just read is
   discarded and, the ROM now being known with no pixels,
   never loaded (finding 1's permanent-miss path). And if the
   file was replaced while storage was down by a same-title,
   different-icon ROM whose keyed record already exists, the
   stale path-copy icon (and any texture already uploaded from
   it — no `mNdsBannerTexDrop` is queued on this path) is kept
   under the new file's identity. Adopting the record should
   adopt all of it: store `px` (and drop the texture) whenever
   it differs from what is being served.

## Low

4. **Identity is size + mtime-in-seconds, so a preserved-mtime
   replacement is invisible.** Both the in-memory ident
   (`ndsIdentOf`, `:71`) and the disk-cache key (`:63-65`) use
   `st_size` and `st_mtime` (whole seconds). A ROM replaced by
   a same-size file with preserved timestamps (`cp -p`, archive
   extraction, a sync tool) — or simply replaced within the
   same second at the same size — keeps the old title and icon
   in memory and on disk indefinitely; nothing ever re-checks
   content. `st_mtim.tv_nsec` and `st_ino` are already in the
   `stat` being read and would close most of this. (Probe also
   confirms the XOR packing collides across sizes —
   size+1 with mtime flipped by `1<<20` — but that needs a
   crafted mtime; the seconds granularity is the live issue.)

5. **Record I/O is weaker than the code around it, and fails
   silently.** `writeBannerRecord` ignores `rename`'s result
   and returns true when the rename failed (probe: writing to
   a path that is an existing directory returns true); the
   temp path is deterministic (`cp + ".tmp"`) and opened
   without `O_EXCL`/`O_NOFOLLOW`, so a planted symlink there
   is followed and its target truncated, then the symlink
   itself is renamed into place as the record (probe).
   `readBannerRecord` has no `O_NOFOLLOW`, no regular-file or
   size check, no short-read loop, and accepts trailing
   garbage and embedded-NUL titles (probe) — the title then
   flows into sorting and display. `mkdir` and write results
   in `ndsBannerLoad` (`:172-175`) are unchecked and unlogged,
   so an unwritable cache dir means a silent re-parse of every
   ROM on every boot. The cache dir is under `/data/system`,
   so the symlink case needs a writer Nano already trusts;
   the silent-failure and contract-drift parts stand regardless.

6. **The disk cache never evicts, and its refresh check is
   size-only.** Every distinct size/mtime version of a ROM
   leaves a keyed record behind forever, and every deleted
   ROM leaves its path copy; nothing sweeps
   `nano_cache/nds_banner`. The path-copy refresh on a keyed
   hit (`:163-166`) compares only file size, so a same-size
   record with a different title/icon (same title length) is
   not refreshed and is what the next boot serves — finding
   3's title comparison then decides whether it self-heals.
   A bounded sweep (age or count, like the stale-tmp ageing in
   `NanoScummvmList.cpp`) and a content compare on refresh
   would close both.

7. **Missed sharing, again: the DS-system predicate, the hash,
   the record helpers, the cache root.** "Is this the DS
   system" (lowercase `romDir`, compare `"nds"` or shortname
   `"NDS"`) is open-coded four times: here at `:45` and
   `:290`, and in `NanoMenuXmb.cpp` at the two prefetch sites.
   `fnv1a64`/`endsNoCase` are further private copies (the hash
   with the tree-wide wrong offset basis, deduped above).
   And this `[core]` shared file hardcodes the Android cache
   root `/data/system/nano_cache/nds_banner` (`:19`, `:172`)
   and the `persist.gammaos.nano.*` property names, with no
   platform seam answering either — the same shape as the
   ScummVM mirror root in #493 finding 4: it works because
   Linux provides the `/data` tree, but the platform never
   gets to say so. One `isDsSystem(sys)` helper, one shared
   hash/record helper set, and a seam-answered cache dir
   would remove all four.

8. **Gates that don't match the settings they serve.**
   `ndsBannerPrefetch` parses every DS ROM when the theme is
   selected even if both consumers are off
   (`nds.romtitle=0` and `nds.tileicon=0`, the latter the
   default) — worker time, disk writes and retained pixels
   (deduped above) for titles/icons nobody will show.
   Conversely `ndsBannerTick` clears `mNdsBannerLanded`
   before checking `ndsRomTitleEnabled()` (`:299-300`), so
   turning "Titles From ROM" on after a batch has landed does
   not re-apply names until some later batch happens to run;
   the setting has no re-apply hook of its own. And
   `ndsBannerFreeAll` is documented in `NanoMenu.h` as
   "theme/GL teardown" but has no teardown caller: the
   behind-a-game path frees scraped boxart
   (`scraperFreeBoxart`, "never let scraped cover textures
   linger behind an app") while up to 512 banner textures
   linger. (Process-exit teardown makes the GL-context half
   moot; the behind-app half is the inconsistency.)

9. **Non-regular files are marked known-bad under an identity,
   and the stat/parse pair is not atomic.** If `stat`
   succeeds but the path is not a regular file (a directory or
   FIFO named `*.nds`/`*.zip`), `ndsBannerLoad` falls through
   and stores title `""` with `ndsIdentOf(st)` (`:179-184`) —
   a permanent known-bad verdict until size/mtime changes,
   with no disk record and no log; a FIFO is at least never
   opened, which is the safe half. Separately, the identity
   and cache key come from the `stat` before
   `ndsReadBanner` opens the file again, so a file swapped
   mid-load is cached under the previous file's key; the next
   `ndsBannerWantsParseLocked` stat mismatch self-heals the
   in-memory side, but the mis-keyed disk record remains for
   a future file that matches the old size/mtime.

## What holds up

- The boot-window design itself: path copy served while
  storage is down, identity left at 0 so the real file is
  re-checked when it appears, retry hold-off instead of a
  permanent miss, and a replaced file re-parsing.
- Claim-then-fill under the mutex (`:133-137`) makes duplicate
  queueing and double parses impossible from the three entry
  points, and the in-flight state is distinguishable
  (title without ident) where it matters (`ndsBannerTex`).
- The worker is detached but exit-tokened (`mWorkerExit`),
  priority-dropped, wakes the frame flag throttled mid-batch
  and once at batch end, and the tick re-sorts once per batch
  with the open list's highlight preserved by path.
- Record format is bounded on read (title ≤ 256, fixed
  4096-byte pixels; the parser caps titles at 120), writes are
  temp-plus-rename, and a known-bad mark stops re-parsing a
  broken ROM every boot.
- The parser/cache split is clean: `NanoNdsBanner.cpp` is
  pure, unit-tested (13 tests) and fuzzed; everything
  stateful is here. The gap is that nothing here is testable
  as written — cache, worker and texture state are
  `NanoMenu` members, so findings 1 and 3 have no test home
  until the record/identity logic is extracted the way the
  parser was.

## Suggested order

1. Finding 1: eviction must leave a reload path (clear the
   claim, or retain pixels); count only real textures.
2. Finding 2: gate prefetch/tick on the live theme state,
   keeping only the not-yet-loaded-properties guard.
3. Finding 3: adopt the whole keyed record (pixels + texture
   drop), not just its title.
4. Finding 4: add `tv_nsec`/`st_ino` to ident and cache key.
5. Findings 5-9 as hardening, with 7's shared predicate and
   cache-dir seam alongside the next touch of this file.
