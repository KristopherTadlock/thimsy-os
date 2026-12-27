# Adversarial review: `nano/NanoMenuScraper.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (2,323 lines). The file is
byte-identical at current linux-next `54a8247f`; PR #164 (`af0ddc04`)
touches one comment line (`:1136`), no code.

Deduped against PR #160: scrape-index art-path unlink outside ES-DE
store mode (NanoMenu.h review M8; NanoSdMove H1 move/delete variant),
stb_image CVEs and tiny-file allocation via scraped art (stb_image
review), uncapped synopsis re-wrap (PS3Menu), `CartArt::src`
dangling-pointer identity (NanoMenu.h), credential storage in the
0644 systems file / card adoption / >91-char property cap, OSK
password entry, and the Session-side unauthenticated `scrape` verb,
orphaned scraper, and missing jail are cited, not re-raised. What
follows is new or a material extension.

## Architecture verdict

This is not "the scraper": the network engine is properly separate
(`NanoScraper.cpp`, service-side; no HTTP, URL, or credential logging
in this file). This TU is seven subsystems glued into the `NanoMenu`
god-object — manifest `index.json` persistence, title-override
`names.json`, manual boxart + clear/reset, GL texture cache + async
stb_image decode worker, boxart-folder lifecycle + relocation move
thread, scrape job planning + credential/engine resolution, and
background-service IPC follower/journal + progress modal — with
~550 lines of state in `NanoMenu.h`, direct mutation of ES-DE
caches, PS3 dialog fields, XMB systems, and theme state, and
`scraperDrainResults()` (`:1613`) doubling as a global tick hub for
file jobs, BIOS, ES-DE gamelists, and emu moves, so "scraper" state
is really generic job state with a scraper name. Android is the
de-facto platform API: 25 direct `property_get/set` calls, service
control via `init.svc.*` props (`:1868-2020`), hardcoded
`/data/system/nano_scrape`, vold/FUSE assumptions (`:96-105`), and
the Android storage-alias table duplicated verbatim four times
(`:415-416, 552-553, 584-585, 1276-1277`) instead of going through
the existing `StorePaths` seam, which this file uses only for
`canonicalStorePath`. There is no `nanoplat::` reference in the file
at all: shared code speaks Android init/property/path dialect and
the Linux session re-implements that dialect — the inverse of
core-shared/platform-behind-seams. The on-disk formats are rightly
shared; the control plane should not be. No compiled test links
this TU: coverage is source-text pins over the patch's `+` lines
plus executed header-only `NanoScrapePlan` tests.

## Medium-high

### 1. Predictable temp files in card-writable folders follow planted symlinks; root truncates the target

`saveScrapeIndex` tmp is `dest + ".tmp." + pid` (`:270-271`),
`saveRomNameOverrides` a fixed `.tmp` (`:533-534`), `boxartApplyPick`
`dest + ".tmp"` (`:628-632`), `scraperMoveFile` `dst + ".tmp"`
(`:1111-1112`) — all `O_CREAT|O_TRUNC` without `O_EXCL`/`O_NOFOLLOW`
(contrast `writeSystemsConfig`). In a custom/ES-DE boxart folder on
a symlink-capable filesystem (ext4 card, share), pre-planting the
tmp name as a symlink makes root truncate/write JSON or image bytes
over an arbitrary target before the rename replaces the link; a
pre-planted regular file also keeps its wider mode through the
rename despite the `0600` argument. Not exploitable on FAT/exFAT
cards, hence not High. Fix: `O_CREAT|O_EXCL|O_NOFOLLOW` with a
random suffix, or dirfd + `openat` containment — the same confined
write primitive the NanoSdMove review asked for.

### 2. Boxart-folder move thread is detached, captures `this`, never stopped — UAF / half-moved library on home exit

`boxartFolderSelect` detaches `scrapeMoveThreadFunc` capturing
`this` (`:1195`); it locks `mScrapeMutex` and writes progress state
(`:1198-1264`). `~NanoMenu` stops the art worker but not this
thread, and the home exits on every game launch/handoff. Start a
folder move, launch a game before it finishes: either the process
dies mid-copy (orphan `.tmp`, some files moved, manifest/property
never switched, moved art vanishes from the UI) or, where the menu
is dropped in-process, the thread touches freed `NanoMenu` state.
The other home cannot see the move either (its own `mScrapeRunning`
is false), so it can scrape/move/save the same index concurrently.
Shared flags are also formally racy: written under `mScrapeMutex`
(`:1232-1233, 1262-1263`), read unlocked on the render thread
(`:1151, 1651, 1751, 2250`). Own the thread (joinable + cancel in
the destructor, like `saStopArtWorker`) or move relocation into the
scrape service; make progress state atomic or consistently guarded.

### 3. Decode bomb extension: no dimension cap before full decode, PICO-8 at `maxDim=0`, synchronous viewer decode, join wedges exit

Extension of the stb_image review's allocation finding, with the
reachability specifics: `scraperDecodeRGBACpu` (`:736-763`) calls
`stbi_load` with no `stbi_info`/dimension/pixel cap; `maxDim`
downscale happens only after the full RGBA allocation, and stb's
own cap is per-side (`1<<24`), so a small crafted image declaring
e.g. 60000×60000 (download acceptance is ≤32 MB + magic bytes)
forces a multi-GB allocation in the root UI by merely browsing
(box `:977`, fan/dialog/info). PICO-8 cart art decodes at
`maxDim=0` (`:967`) — full-size copy + GL upload of a non-160×205
`.p8.png` — and `scraperDecodeTex` still runs synchronously on the
render thread in the ES-DE viewer, defeating the async worker.
Leaving Game joins the decode worker on the render thread
(`:801-810, 1047-1048`), so one hostile image also wedges
exit/teardown until decode finishes or OOM kills Nano; re-entering
re-decodes it (no negative cache at this layer). Header-probe with
a pixel cap before decode; ideally decode in the service or a
sandboxed helper, not the root UI.

## Medium

### 4. Cross-process lost updates to `index.json`/`names.json`; fixed names tmp garbles the live file

Two homes share these files (the pid-suffixed index tmp acknowledges
concurrent saves) but there is no lock, reload-before-save, or
merge: each home saves its whole in-memory map (`:260-277,
:501-542`). Scrape in one home (drain saves every ~3 s) while the
other sets/resets/clears boxart or renames, and the next save
silently resurrects or deletes the other's change.
`saveRomNameOverrides`' fixed `names.json.tmp` is worse: concurrent
saves interleave `O_TRUNC`/writes at independent offsets, one
renames the tmp away, the other keeps writing into the now-live
`names.json` inode — garbled file, title overrides freeze behind
the load-error guard.

### 5. Saves are single-`write()`, no fsync, rename unchecked — and callers report success anyway

`:273-276` and `:536-539`: one `write()` (short write/EINTR on
FUSE silently drops the save), no file or directory fsync (power
loss after rename on a card = torn/empty index, set aside as
damaged, all metadata/art pointers lost), `rename()` result
ignored. Facades on top: drain clears `mScrapeIndexDirty`
regardless (`:1728-1730`), Clear Boxart banners "Cleared boxart
for N games" even if every unlink/save failed (`:1308-1312`), the
reload ack tells the PC tool it worked even when reload failed
(`:998-1006`, so the tool skips its restart fallback), and names
are pushed into gamelists after a failed write (`:540-541`).
`boxartApplyPick`/`scraperMoveFile` fsync the file but not the
directory. Write-all loop, fsync file + parent, check rename,
propagate failure to dirty/journal handling.

### 6. Loaders treat "present but unreadable" as "absent"; the next save clobbers real data

`loadRomNameOverrides` (`:456`): *any* `open()` failure — EIO,
EACCES, card dying, not just ENOENT — is a clean start with no
load-error, unlike `loadScrapeIndex` (`:138-145`). Both loaders
also treat `fstat` failure or `st_size==0` on a non-empty file as
empty-and-clean (`:154-170, :458-466`), and a valid JSON object
with missing/non-array `items` returns with load-error false
(`:211, :481`), discarding journal/unknown-version data on the
next save. Names accepts a short read if non-zero (`:463`); only a
parse failure saves it. Transient card/FUSE error at first load,
then any rename/scrape save overwrites the user's real sidecars —
the exact data loss the rest of these functions carefully prevent.

### 7. Set/Reset Boxart have no busy guard; shared ES-DE cover files break the other game

Clear/scrape/folder-select check busy state; `boxartApplyPick`
(`:605-615`) checks only folder availability and `resetBoxart`
(`:700-725`) checks nothing, not even dir-available/load-error.
During a scrape a pick is overwritten when the result drains or the
worker downloads over the picked file; a reset is resurrected by
the pending result. During a folder move a pick writes into the
old folder and is overwritten by the move snapshot. Reset while
the folder is unmounted clears the entry in memory, unlink/save
fail silently, art returns on remount. Separately, `esdeArtDest`
derives the cover name from the ROM basename, so `Game.zip` and
`Game.7z` (or same basename across systems sharing a media folder)
share `covers/Game.png`: reset/clear unlinks it leaving the other
game pointing at a missing file that, with Overwrite off, is never
refetched (`:1440-1444`); pick overwrites the shared file but
updates only one entry. The theme engine's `esdeDeleteGameMedia`
guards shared media names; this file doesn't.

### 8. Boxart pick copies an arbitrary file synchronously, unbounded, unvalidated, failures silent

`:605-657`: no size cap, no image check, render/input-thread copy
loop. Browse Files starts in the game folder and lists everything;
picking a multi-GB file freezes the UI for the copy (watchdog),
fills storage, and installs a "manual" cover that fails decode on
every visit. A symlinked source to `/dev/zero` or a FIFO in a
browsable folder copies/blocks until disk-full. Open/copy/rename
failures only log; the picker closes and the user is told nothing.
It renames over a pre-existing ES-DE cover with no backup, and if
the manifest save then fails (finding 5) the old art is already
gone.

### 9. Folder relocation overwrites the destination, counts pre-existing files as moved, cancel still switches

Destination validation is only "is a writable directory"
(`:1140-1160`): picking a folder that already holds an
`index.json`/art (switching back to a previously used folder, or a
ROM/media folder) overwrites same-name art during the move and the
destination `index.json` at drain (`:1630-1646`), discarding
entries that only existed there; the old index is then unlinked.
`moveOne` (`:1248-1255`) treats "source missing, *anything* at
destination — even a directory or unrelated file" as success.
Cancelling mid-move still switches the live folder + property and
deletes the old index, and the modal reports "Done. N files moved"
(moving branch precedes cancelled, `:2258-2265`). Progress total
counts box+fan even when one lives outside the source prefix and
is never counted done, so bar and summary never reach total.

### 10. Render-thread blocking I/O scales with library size

Lazy load parses up to 128 MB `index.json` and 64 MB `names.json`
into a DOM + maps on whichever frame first calls `scrapeEntryFor`
(`:154-257, :458-499`); a card file with millions of tiny entries
amplifies memory several× and freezes the UI on
load/reload/storage-tick. Saving pretty-serializes the whole index
every ~3 s during a scrape (`:282-320, :1726-1730`), drain re-runs
`applyRomNameOverrides` over all systems per result batch
(`:1718-1724`), `saveRomNameOverrides` stats every override
(`:517-524`), `scrapeSystemsAsync` blocks on
`esdeEnsureGamelistLoaded(kGlWait)` per system with heartbeat bumps
only *between* systems (`:1406-1410`), and pick copies+fsyncs
unbounded data inline. This undercuts the otherwise good
"service does the work" split. Manifest store on a worker with
snapshot publish; incremental/debounced save off-thread.

### 11. Stale/missing cover textures: merge never invalidates the box cache; placeholders never retry

Drain merge (`:1663-1725`) invalidates ES-DE tex caches for
replaced files but never `mRomBoxartCache`, so XMB/DSi/Minima keep
showing the old cover (same path, new bytes) until leaving Game.
`romBoxartTex` inserts a tex=0 placeholder even when no art exists
(`:977-980`) — including the `.app` icon case whose comment says
the icon "may have arrived since the last look", but the cache-hit
path (`:921-926`) returns before ever looking again. Decode
failure likewise poisons the entry for the session. Art-request
dedup is keyed by (target, path) but the result fills only one
key (`:845-858, :884-893`): two ROMs sharing one cover file, the
second's placeholder never fills. Invalidate merged ROMs in drain;
don't cache misses (or TTL them); fan results out to all waiters.

### 12. Title-override pruning deletes overrides for ROMs on unmounted volumes

`saveRomNameOverrides` (`:514-525`) drops every override whose ROM
`stat()` fails, exempting only `content://` and `/mnt/shares/`.
Load with the card present, pull it (or it remounts under a
different id), rename/clear any title: the save silently deletes
every card game's override. The load-error guard doesn't cover
"loaded fine, storage vanished since". Prune only paths on volumes
known present. `setRomNameOverride` also doesn't clear
storage-alias twins (`:572-576` vs clear at `:579-599`), so a
rename via a recents alias leaves the old name resolving via the
other alias.

### 13. Job planning duplicated and already diverging

`scrapeSystemsAsync` (`:1363-1483`) vs `scrapeOneRom`
(`:1537-1611`): credential/engine resolution, art-dest, query
selection, queue-offer, modal, and error paths copied. They
already differ in `needMeta`, `art.keep`, extras-recheck
semantics, and empty-jobs messaging — each future policy change
must be made twice and can silently apply to only one entry point.
Two concrete divergences with user-visible cost: `scrapeOneRom`
never sets `needMeta`/`art.keep`, and Overwrite systems-scrape
sets `keep=false, needMeta=false`, so with Boxart and Fan Art both
off the game is still looked up (quota burned), the result is not
saved, and it counts as not-found. And the same ROM in two enabled
systems produces two jobs in one request (dedup is only against
earlier requests): looked up twice, second result/art dest
overwrites the first in the single index entry. One pure planner
(`NanoScrapePlan.h` is the right home) returning jobs + skip
reasons; UI only presents.

## Medium-low / low

- **Full-result merge wipes empty fields** (`:1698-1707`): a
  matched result with empty synopsis/genre erases previously
  scraped metadata and the manual title in the index (gamelist
  push is safer — empty fields aren't set). An `extrasOnly` result
  whose entry was deleted mid-scrape falls through to full replace
  with empty box/fan, losing the art paths.
- **Journal run/offset from the card index unvalidated**
  (`:206, :1763-1765, :1927-1928, :2130-2143`): negative offset
  makes `pread` fail forever (results never apply, progress still
  reports hits); mid-line offset silently drops one result;
  planted `journal.run` of `INT64_MAX` is signed-overflow UB in
  `seq+1`; a result line >4 MB wedges the journal head-of-line.
  Reload resets the journal to the on-disk index (`:1010-1013`),
  so a stale journal re-applies old results over a manual
  pick/reset. Results applied into a load-failed index are lost
  when drain clears dirty after the refused save.
- **Store-mode `artOk` is prefix-only** (extension of the deduped
  finding): `box=<esde>/nano/systems.json` passes the cache-dir
  prefix, any file under `downloaded_media/` passes (other games'
  art/manuals/videos), and a symlinked component under either
  prefix redirects the unlink outside it. Validate containment
  canonically, based on where the index lives, not store mode.
- **Credential edges:** per-system passwords/keys ride plaintext
  in queue request files (`0600` in a `0700` root dir, unlinked
  after claim, but a waiting request survives power-off until
  cleanup) and the dedup ledger stores a non-cryptographic
  `std::hash` of user+password+key — offline-guessable if leaked.
  An unrecognized engine string (typo, `"Off"`, future value)
  silently defaults to ScreenScraper (`:1346-1360`): network
  traffic and the user's credentials go to a service they may have
  meant to disable. `scraperCredsFor` copies global dev+user
  credentials per system only to test non-emptiness (`:1320-1332`).
- **Queue lock / property failures ignored:** blocking `flock`
  with no timeout taken on the render thread (`:1866, :1924`);
  if the lock is *not* held, `scraperStartBackground` still runs
  `clearOtherRequests(live)` before checking `lock.held()`
  (`:1936-1940`), deleting other runs' credential-bearing waiting
  requests, then fails to start. All `property_set` results
  ignored — folder property failure reverts on the next storage
  tick to the old folder and reloads its now-deleted index.
- **Art worker queue unbounded, stale work not cancelled:**
  generation bumps only on stop (`:801-811`); rapid focus
  scrolling enqueues a decode per fan path, worker chews stale
  1024px decodes serially, results accumulate. `mCartArt` never
  cleared on reload/storage change and grows without bound;
  `isPico8Cart`'s static cache never invalidates (cart replaced
  text↔PNG keeps the wrong answer) and a FIFO named `*.p8` blocks
  the render thread in `open()` (`:340-384`).
- **Progress/summary facades:** `frac = done/total` unclamped
  (`:2287`); completion banner ignores `p.error` when `total>0`,
  so quota/auth failure reads "Scrape finished: 0 with art, N not
  found" (`:2110-2116`); "All games already have art" also shown
  for an empty library and when systems were skipped for missing
  credentials (`:1473-1480`); modal status clipping is O(n²)
  `measureText` per popped byte and splits UTF-8 (`:2296-2301`).
- **Repeated invalidation blocks** (dialog tex clear ×4, name
  re-apply ×4, ES-DE cache internals mutated from four places) —
  symptom of the god-object; one `invalidateArt(roms)` on an
  art-store object collapses them.

## Refactors, leverage order

1. `ScrapeStore` — manifest + names + art files behind one object:
   path containment validation, confined atomic durable writes
   (dirfd, `O_NOFOLLOW`, fsync file+dir, checked rename),
   cross-process lock or reload-merge, off-thread load/save with
   snapshot publish. Kills findings 1, 4, 5, 6, 10, 12.
2. `ArtTextureCache` — decode worker + GL cache + invalidation,
   dimension/pixel-capped decode (ideally in the service/helper),
   negative cache, waiter fan-out. Kills 3, 11.
3. One pure `ScrapePlanner` in `NanoScrapePlan.h` for
   all/one/queue entry points. Kills 13.
4. Platform seams: `ScrapeServiceClient` (start/cancel/status/
   queue), `ScrapeSettings`, `ScrapePaths` (default dir, aliases,
   volume availability) with firmware/linux/host impls; keep
   on-disk formats shared, not the Android control plane.
5. Owned move thread or relocation in the service; generic
   `JobProgress` model/modal shared by scrape/move/copy instead of
   scraper-named state. Kills 2 and the drain-tick coupling.

## Checked and cleared

Network/credentials: no HTTP/URL/credential logging in this file;
API endpoints hardcoded `https://` in the service, no TLS
verification disabling, query params escaped, credentials only in
HTTPS API queries, media URLs restricted to http/https incl.
redirects, download caps + tmp/rename + magic check preserve old
art on failed download; dev credentials never queued or written,
only emptiness-checked; missing-credential messaging distinguishes
dev vs user. Manifest guards: load-error save refusal,
damaged-index set-aside with same-file check, unmounted-folder
save refusal, move space pre-check, partial-move manifest
correctness, ENOENT-vs-error distinction in the index loader,
>128 MB refusal, short-read retry. Result merge: failed/not-found
lookups don't replace the entry, box/fan fall back to the old file,
manual cover survives a box-less result, gamelist push never
writes empty fields. Job building: exact `"off"` engine, 24 h
not-found/extras waits keyed on query/platform/file stamp,
`needMeta`/`art.keep` with Overwrite off. Queue/journal normal
path: run-token validation, queue-add under lock with
ended/newer/cancel checks, ledger dedup across requests, progress
capped at 64 KB, results applied in 4 MB newline-aligned chunks,
cancel/dead-run cleanup so queued credentials don't linger,
journal replay for the other home. Threading basics: GL only on
render thread, CPU decode off-thread, generation-based
stale-result drop, in-flight dedup, ES-DE texture cache capped by
count and bytes with eviction cancelling queued decodes, art
worker joined in destructor. JSON parser depth-capped (256);
size ceilings exist (the issue is render-thread cost, not
unbounded parse). PICO-8 manual-cover precedence and
integer-scaling logic read correct; no user-data format strings.

## Gaps

No device/host run, no code executed, no crafted index/card PoC;
symlink findings assume a symlink-capable card/share (FAT/exFAT
mitigates); dedupe by report text. `NanoScraper.cpp` network
internals reviewed only as callees.
