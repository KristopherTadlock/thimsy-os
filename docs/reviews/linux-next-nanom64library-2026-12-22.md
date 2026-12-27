# Adversarial review: `nano/NanoM64Library.cpp`

Reviewed at queue base `373eaef6` (1,356 lines). Current linux-next
`975da983` is +7/−2 in this file: `gameKey(path)` takes its storage
prefixes from the `StorageNames` seam instead of hard-coded Android
spellings; it fixes none of the findings below. PR #164 (`af0ddc04`)
doesn't touch the file. Review only — no fixes. Deduped against the
NanoRomSeed / NanoRomSeed_test reviews (Mupen inert on Linux, seeder
system coverage) and review54's already-landed zip caps and
control-character entry-name filter; extensions are marked. Static
review plus two host probes (below); no device run, no app run.

## Architecture verdict

`[core]` in `sources.txt`, and the seam shape is mostly right: a
host-testable engine (header/MD5/zip scan, cfg parse, ownership merge,
walk, sync) behind `LibEnv` function seams, with the device wiring in
`NanoMenuRomSeed.cpp:m64Library`. But the content is one Android app's
library format — package, `/data/data/...` cfg/art paths and document
URIs are defaults in the shared TU — and the engine's identity model
is three hand-kept text files (scan cache, ownership record, the app's
cfg) whose parsers validate less than their writers assume. The
ownership design itself (fingerprints, pending record, never re-add
`X`, app sections untouched) is careful; the weak seams are
acceptance checks that stop at existence/shape, and a running-app
check that is not held across the write it guards. A 30-test suite
links the TU in CI (`NanoM64Library_test.cpp`, unit closure), which
puts it ahead of most Nano TUs; the gaps below are mostly shapes that
suite's fixtures don't take.

## Medium

1. **The app can start during cover copying; Nano then writes the
   library under it.** `syncLibrary` checks `env.running(kPkg)` at
   entry (`:1215`) and again before backup (`:1302`), but the cover
   loop (`:1310-1323`) can run long (up to 8 MiB per cover, read +
   write each), and `writeApp` at `:1329` has no running/stop
   recheck after it. The header's contract is "written only while the
   app is not running". If M64Plus FZ starts mid-copy, Nano replaces
   `romInfoCache.cfg` under it; the caller's `stillAsRead` guard only
   catches the app having already saved, not the app holding the old
   contents in memory and saving over Nano's write on exit (losing
   the seeded sections, with the record saying `W`), or Nano's write
   landing between the app's read and save. The same window applies
   to `stop()` (a game coming to front during covers is checked per
   cover, but not before the cfg write that follows).

2. **Zip entries are accepted with no CRC, uncompressed-size, or
   local-header validation** (`:367,392,407-453`). `ZipEntry` never
   stores the central-directory CRC (offset +16 unread), `usize` is
   parsed only to reject the zip64 sentinel and never compared with
   bytes produced, and `zipRead` doesn't check the local header's
   name/method/sizes against the central directory. A deflate stream
   ending early, or producing more than `usize` (up to the 128 MB
   cap), is `kDone`. Host-verified: a stored entry with a flipped
   data byte and central `usize` patched to 999999 scans as `Z` with
   an MD5 of the corrupted bytes. Nano seeds a section for a "ROM"
   the app's own zip reader would reject — the gallery lists a game
   that fails on launch, under an MD5 the app's scan would never
   produce. This is the one place Nano is less strict than the app
   it mirrors.

3. **A transiently unreadable ROM folder is treated as deleted.**
   `Walk::dir` (`:1102-1104`) returns silently on `opendir` failure,
   and `syncLibrary` only preserves cache/sections for volumes
   reported unmounted (`:1221-1232`). A mounted volume whose folder
   is momentarily unreadable (card error, permission change, folder
   replaced by a file) yields no finds, its cache entries are
   dropped, and `gone()` (`:1289-1297`) then sees each section's file
   `lstat` fail with ENOENT-or-not only if the file itself is
   unreachable — for a folder-level failure the files are unreachable
   too, so Nano's sections are removed and the covers deleted
   (`artGone`), where a card-out (unmounted) would have kept
   everything. Subdirectory `opendir` failure is safer (files still
   `lstat`-able, sections kept, only cache dropped), which makes the
   root-folder case the inconsistent one. The distinction the code
   needs is "folder could not be listed" vs "folder listed, file
   absent", as it already makes for unreadable files (`:1134-1136`).

4. **Plain ROM files have no size cap, unlike zips** (`:470-481`).
   A file with valid N64 magic is MD5'd to EOF however large; the
   128 MB/1 GB bounds at `:496` apply only inside zips, despite
   their comment's premise that the largest cartridge is 64 MB. A
   multi-GB valid-magic file on the card is read in full by the
   seeding worker, and because a stop abandons it uncached, every
   later trigger restarts from byte 0 — it can indefinitely starve
   every file after it in walk order. The walk also has no
   extension filter, so every regular file to depth 10 is opened and
   header-checked; only the MD5 is gated on magic.

## Medium-low

5. **EOCD search doesn't validate the record it finds**
   (`:376-382`). The backward scan takes the last `PK\x05\x06` in
   the tail without checking `eocd + 22 + commentLength == fileSize`,
   disk fields, or that the central directory ends at the EOCD. A
   legal zip comment containing the signature makes Nano parse
   comment bytes as count/CD offset → kind `U`, cached by
   size+mtime, so preseeding is persistently lost for a valid zip
   until it changes. Prepended-stub (SFX) zips aren't
   offset-adjusted and also land in `U`, though Java's `ZipFile`
   handles them. Fallback is the app's scan: lost preseeding, not
   lost games.

6. **Transient zip read errors are cached as permanent results**
   (`:488-489,539-542`). Plain-file read failure returns `false`
   (uncached, retried), but inside a zip a `readFull` failure is
   indistinguishable from corruption: `zipDirectory` failure → `U`
   cached; `zipRead` `kBad` after ≥1 item → partial `Z` cached. A
   transient EIO on a stable file drops the remaining ROMs from
   preseeding until size/mtime changes. (The
   encrypted/unsupported-method break is intentional mirroring.)

7. **Two-or-more vanished sections are always re-added, including
   deliberate removals.** `merge` (`:976-991`): one missing owned
   section is the user's "Remove from library" (`X`, never re-added);
   two or more at once are assumed a stale app save / clear-gallery
   and re-added. A user who removes two games in the app between
   Nano runs gets both back, every time, with no way to make the
   removal stick except one-at-a-time with a Nano sync between. The
   heuristic is documented in the header; the failure mode is that
   it cannot distinguish its target case from ordinary use, and the
   record keeps no count/history that would let it.

8. **Cover identity is path+size+mtime, and existence is taken as
   content.** `imageFile` (`:1150-1166`) accepts a file on 12 magic
   bytes (a truncated PNG/JPEG/WebP header is copied as a cover the
   app can't show), and `syncLibrary` skips copying when the
   destination exists and the recorded signature matches the source
   (`:1316-1318`) without checking the destination's bytes. A cover
   destination corrupted or replaced by the user is kept while the
   record claims it as Nano's copy — and later deleted via
   `artGone` as Nano's. A source replaced with same size+mtime
   likewise never re-copies. Fresh-install/record-lost case: a
   pre-existing `thimsy_<md5>.*` cover with no signature is kept
   as-is forever (`ours == false`, destination exists), however
   stale.

9. **`gone()` trusts the section's URI shape.** `documentOf`
   (`:747-757`) ignores the tree id entirely — any
   `content://.../tree/<anything>/document/<volume>:<rel>` is
   accepted — and `rel` is not normalized, so `a/..` or `a/./b`
   never match a walk key and `pathOf` `lstat`s a directory that
   exists: the section is kept forever. Conversely a section whose
   URI volume spelling differs from the walk's (case, `primary`
   aliases) can read as gone while the game is present under another
   spelling, if the literal path doesn't resolve. `gameKey`'s
   lower-casing (`:762`) also makes two files differing only by case
   on a case-sensitive card the same game for title/art lookup,
   while the walk's path dedupe (`:1122`) is exact — first in sorted
   order wins the section, the other is silently the same MD5-want
   or a duplicate.

## Low

10. **Files under 232 bytes never reach zip/7z detection**
    (`:468,543-551,568-570`). Classification is gated on
    `got == kHeaderSize`; a valid small zip is kind `N` (host probe:
    151-byte deflated zip of a 4 KiB ROM scans `N`, cached), making
    the short-entry padded-header path unreachable for exactly the
    smallest zips, and a sub-232-byte 7z is `N` instead of `U`,
    losing the app-scan fallback.

11. **Entry names that pass the control filter but break
    downstream** (`:555-562`, consumed `:711,1263-1266`). An entry
    named `roms/`, `/` or empty yields `baseName == ""`,
    indistinguishable from a plain ROM: `romPathUri` becomes the
    zip's URI, no `zipPathUri`, `listCountry` forced `"0"`.
    Leading/trailing-space names are written raw but read back
    trimmed — the app looks up a different entry and the fingerprint
    never matches, so the cfg is rewritten every sync. Non-UTF-8
    (CP437/Shift-JIS) name bytes go raw into the cfg for the app's
    UTF-8 reader to mangle.

12. **`parseCache`/`parseRecord` validate shape, not content**
    (`:583-597,882-895`). Empty size/mtime pass (`strtoll("")` leaves
    `end` at `'\0'`), overflow unchecked, MD5 length-checked but not
    hex-checked, CRC unchecked, country via `atoi` (overflow UB,
    `"abc"` → 0 = "(Demo)"). Hex-decoded entry/header names aren't
    re-checked for controls, so a corrupted cache line can decode a
    name containing `\n` and inject cfg lines via `romPathUri`,
    bypassing the scan-side filter; kind/items consistency unchecked
    (`R` with 0/many items, `N`/`U` with items). Record `artName`
    may contain `/`: `artGone` removal guards it (`:1345`), but the
    kept-cover path builds `artDir + "/" + artName` for writing
    (`:1314`) unguarded. Mitigating: both files are Nano's own in
    `/data/system`, caller-capped at 32 MiB — corruption or an
    already-privileged writer. Defense-in-depth.

13. **Unbounded work inside caps.** `zipDirectory` allocates/parses
    up to 64 MB of central directory with no `stop()` check
    (`:370-402`); each entry allocates two zeroed 256 KB buffers
    plus a 1 MB `RomMd5` buffer (`:414,471,508`), so a
    many-thousand-entry zip is gigabytes of memset before the
    10-miss cutoff can bite on ROM-less entries. `merge`'s
    `fingerprint`/`cfgValue` are linear per owned key per section
    and `setOwned` rescans the section per key — quadratic in a cfg
    padded with duplicate keys/sections up to the 16 MiB cap, on
    the seeding worker. `readAll`'s cap check (`:1178`) tests size
    before appending, overshooting `kMaxArtBytes` by up to 64 KiB,
    and neither `imageFile` nor `readAll` uses `O_NONBLOCK`/
    `O_NOFOLLOW`: a cover candidate swapped for a FIFO between
    `stat` and `open` blocks the worker past any stop. Same
    race-only shape in `scanFile` (`O_NOFOLLOW` but no
    `O_NONBLOCK`; walker pre-filters regular files).

14. **Small contract traps.** `RomMd5::finish()` is not idempotent
    and `update` after `finish` silently continues a padded stream
    (all callers use it once). `LibEnv`'s required functions
    (`running`, `readApp`, `writeApp`, `pathOf`, `mounted`) are
    called unchecked — an omitted one is `bad_function_call` in the
    home process, while optional ones are checked, with no
    distinction in the header. A write that lands but fails
    read-back verification still reports `kSeeded` (`:1350-1353`,
    "not verified"), which the caller treats as done; the next
    trigger is the only retry. Duplicate MD5 wants (same game in
    two folders/zips) keep the first in walk order with no note.

## Checked / cleared

- Header parse: byte/word swap keyed on first byte as the app does,
  `kHeaderSize` divisible by 4; country table incl. `0xFF` → -1;
  64DD pattern with unknown ID clearing name/country without
  claiming `ndd`; `valid && ndd` unreachable, so the cache's single
  `V`/`D` char loses nothing.
- `javaString`: correct maximal-subpart UTF-8 replacement
  (overlongs, surrogates, `F4` cap, one U+FFFD per ill-formed
  sequence), trim matches `String.trim()`.
- MD5: constants/padding/length standard; chunk accumulation makes
  results feed-size independent; the stale-byte swap on a
  non-multiple final chunk faithfully replicates the app's
  reused-array behaviour and is pinned by independent-reference
  tests — intentional.
- Zip bounds/mirroring: entry/zip byte caps, 10-miss cutoff,
  encrypted/unsupported-method break, control-char name rejection,
  `tooBig` clearing partial items to `U`.
- Ownership merge: fingerprint ownership, pending record across a
  failed/interrupted write, app sections and non-owned keys
  preserved, `X` never re-added (single-removal case), cover
  hand-back when the app takes a section over.
- `syncLibrary` guards: unreadable-but-present cfg never taken as
  absent, cfg size cap, parse-stop refusal, backup before write,
  record-before-cfg ordering, cache kept for unmounted volumes and
  across a stopped walk, unreadable file keeps its section.
- Cache/record round-trips: hex encoding is tab/newline-safe,
  malformed lines dropped without losing the rest.

## Refactors, in leverage order

1. Hold the running/stop check across the write: recheck
   immediately before `writeApp` (and treat covers as part of the
   same critical section), or copy covers after the cfg write with
   the pending record covering the gap.
2. Validate zip entries the way the app's reader does: store and
   check CRC + `usize`, and local-vs-central name/method agreement;
   distinguish transient read failure from corruption so only the
   latter caches.
3. Make walk failure a state: root/subdir listing failure keeps
   cache and sections like an unmounted volume; only a listed
   folder's absent file is `gone`.
4. Cap plain-ROM hashing at the same cartridge bound as zips, and
   classify zip/7z by magic before the header-size gate.
5. Content-check covers (decode header beyond magic, or hash the
   destination against the signature) and validate cache/record
   fields to the same standard the writers emit (hex MD5, bounded
   country, no `/` in `artName`, control-free decoded names).
6. Normalize document URIs/`gameKey` in one place (tree id, `.`/`..`
   segments, case) shared by walk, `gone`, and title/art lookup.

## Gaps

Static review plus host probes of `scanFile` only (small-zip `N`,
corrupt-entry acceptance); no device run, no M64Plus FZ run, app
behaviour taken from the header's source notes. Dedupe by prior
report text.

## Addendum (second review slice, same base)

15. **Removal resurrection beyond the batch heuristic** (extends
    finding 7; `:964-991,1000-1019`). An app-owned section (same MD5
    or same file via `appFiles`) is skipped with no tombstone, so
    removing it in the app makes Nano add its own section next sync.
    Same for a Nano section the user customized: fingerprint
    mismatch transfers ownership and erases the record, so later
    removal re-adds a default section, losing the customization.
    And finding 1's failed-write path: pending sections absent from
    an app-saved cfg are "forgotten" and re-added, undoing a removal
    the app just made. "Never adds back a section the app removed"
    holds only for an uncustomized Nano section removed singly.

16. **Duplicate-MD5 want construction picks the wrong
    representative** (`:1256-1286,996-997`). Wants dedupe by first
    MD5 in walk order but `art[md5]` is overwritten by later
    duplicates. Same game as plain ROM and zip: if the zip wins,
    the section gets zip URI and header country instead of
    plain-file `countryCode=0`, splitting list-start vs
    direct-start save folders — the exact split
    `listCountry`/`launchHeaderName` exist to prevent. A multi-ROM
    zip with a scraped title gives every entry the same
    `goodName`/`baseName`/cover. Duplicate copies with different
    art copy the last duplicate's bytes under the first want's
    `artName`, possibly the wrong extension.

17. **`appFiles` identity is exact URI text** (`:919-921,992-994,
    1019`). Same file under a different tree grant (parent-folder
    grant vs subfolder grant, same document id) doesn't match, so
    with a differing MD5 — the zipped/byte-swapped case `appFiles`
    exists for — Nano adds a duplicate section for the same file.
    `urlDecode` turning `+` into space can also mismatch a literal
    `+`. Normalize to volume:rel for identity; keep raw entry-name
    comparison for zip entries.

18. **Cover/record failures settle as success** (extends finding
    14; `:1318-1352`). First-pass `readAll` failure isn't retried,
    retry failures are ignored, `removeArt`/`writeRecord` failures
    are discarded, and the caller treats non-`kLater` as settled
    (`sDoneKey`), so transient cover failure or an app overwrite
    may not retry until reboot or an unrelated key change. A failed
    `artGone` deletion is never retried: the record is already
    erased. The unchanged-cfg path also copies/deletes covers and
    writes the record with no running recheck at all (extends
    finding 1).

19. **Interior CR: sync skips forever, direct-launch name
    diverges** (`:663-675,715-724,1249`). `parseCfg` rejects any
    interior `\r`, so a CR-only/embedded-CR cfg the app reads fine
    is always `kSkipped`. `launchHeaderName` ignores the failure
    and uses partial sections, so a section after a lone CR is
    visible to the app list but not to Nano's direct start —
    split save folders.

20. **Duplicate MD5 sections: cleanup reads the first, app reads
    the last** (`:937-941,960-969`). Ownership/art cleanup checks
    `artPath` on the first duplicate; if the effective (last)
    duplicate still names Nano's cover, merge deletes a
    still-referenced cover and erases the record so it is never
    repaired. Reverse ordering leaks the orphan.

21. **Art signature can silently drop the ownership record**
    (`:876-883,1270-1284`; extends finding 12). `artSig` embeds the
    raw source path; a tab/newline in it makes `recordText` drop
    the game's whole record line. The cfg section is written but
    next run is no longer Nano-owned: never updated/removed, cover
    orphaned, removal resurrects it. Walk rejects tab/newline ROM
    paths; art candidate paths are unchecked and unencoded. Also
    `gone()` treats only `ENOENT` as gone — `ENOTDIR` (parent
    replaced by a file) keeps a stale section forever.
