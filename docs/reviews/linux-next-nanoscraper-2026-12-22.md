# Adversarial review: `nano/NanoScraper.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,147 lines). The file is
byte-identical at current linux-next `5567085d` and on PR #164
(`af0ddc04`), so every finding stands at tip and survives #164.

Deduped against PR #160: predictable-temp symlink truncation and
non-durable saves in the manifest/art paths (NanoMenuScraper
findings 1 and 5), decode-bomb via scraped art (stb_image /
NanoMenuScraper finding 3), credential storage in queue files and
unknown-engine-defaults-to-ScreenScraper (NanoMenuScraper
medium-low), shared-cover-name breakage (NanoMenuScraper finding
7), duplicate jobs for one ROM in two systems (finding 13), and
the same-uid critical are cited, not re-raised. What follows is
new or a material extension, marked as such.

Evidence: static review plus a host probe of the shipped TU
(compiled with stub curl/log/clock headers and the real
`NanoJson.cpp`, ASan+UBSan clean; the fake curl records URLs and
options and serves canned API bodies). Probe-verified findings are
marked. No device, real-network, or real-account run.

## Architecture verdict

The split around the file is right: menu (`NanoMenuScraper.cpp`),
planner (`NanoScrapePlan.h`), queue (`NanoScrapeQueue.cpp`), and
worker (`NanoScrapeWorker.cpp`) are separate, and this TU is in
both `[core]` and the scrape service's six-file `[scrape]` list
(`nano/build/sources.txt`), so firmware, Linux, home, and service
run the same engine. Inside, it is five subsystems in one TU with
no seams between them: transport (`curlToFile`, `:236-275`),
filesystem art store (`existingArt`/`dropOtherArt`/`mkdirsFor`/
`fetchExtraMedia`), a 157-row platform table (`:365-452`), two API
clients that each re-implement query building, matching, metadata
extraction, candidate choice, and the download-and-rename lambda
(`:800-810` vs `:1005-1015`, dest/keep/drop blocks `:812-831` vs
`:1017-1036`), and outcome classification. There is no transport,
clock, or filesystem seam, so no compiled test links this TU:
coverage is substring pins in `tests/unit/test_nano_units.py` plus
the header-only plan tests. The header is not self-contained
(`isVolumeRoot` uses `strlen` without `<cstring>`; includers must
include `<string.h>` first, as `NanoFileJob.cpp` notes) and its
caller comment is stale (the worker, not `NanoMenuScraper.cpp`,
runs `scrapeRom` on threads). The dialect is Android throughout —
`android::` namespace, `utils/SystemClock.h`, `log/log.h`,
hardcoded `/data/system/nano_scrape` (`:47-51`) and
`/storage`/`/mnt/media_rw` volume roots — with Linux
impersonating it, rather than a `nanoplat::` seam for the response
dir, clock, and mount roots. `scrapeRom` takes 13 parameters and
`ExtraMediaJob::type` is an unchecked index into `kExtraMedia`
(`:496`, `:834`, `:1017`); the queue parser validates it, the API
contract does not say so.

## Medium-high

### 1. Name matching picks the wrong game and records it as matched (probe-verified)

ScreenScraper by-name search (`:672-693`, `.app` files and
no-CRC/no-system games) takes the *first* result whose name
contains or is contained in the query (min length 4), never
preferring an exact match later in the list: searching "Doom"
with results [Doom II, Doom] matched Doom II, downloaded its
cover, and returned `matched=true`. TheGamesDB (`:981-988`) has
no name check at all: first result, or first on the requested
platform — querying "Sonic the Hedgehog" with Sonic 2 first on
the same platform matched Sonic 2. Wrong art and metadata are
written to the index as a successful scrape, the not-found wait
never applies, and with Overwrite off the kept wrong cover blocks
correction. Accent/CJK titles also degrade: the comparison key
drops every non-ASCII-alphanumeric byte (`:680-683`), so a
Japanese query key is empty and the search can never match
(`want.empty()` skips the loop, reported not-found and remembered
for 24 h). Rank exact > prefix > containment over the whole list
in both clients, share the matcher, and normalise Unicode instead
of deleting it.

### 2. `existingArt` counts empty files and directories as the game's art (probe-verified)

`existingArt` (`:141-148`) is `access(R_OK)` only: a zero-byte
`Game.png`, a *directory* named `Game.png`, or a corrupt/truncated
file all count as present art. The worker checks this before the
lookup and `scrapeRom` after it, so with Overwrite off such a
game is skipped or reported `kept` forever and never refetched —
exactly the state a torn rename (finding 5), a killed download
that got renamed, or ES-DE/another tool leaving a placeholder
produces. `extraMediaPresent` in the queue has the same shape for
extras. Check regular-file + non-empty at minimum, ideally the
same magic check downloads get.

### 3. One candidate URL per slot; its failure is final and misclassified (probe-verified)

`pick`/`findImg` return a single URL (best type/region/side);
if that download fails — dead CDN link, HTTP error page, bad
magic — there is no fallback to the next type (`box-3D` behind a
dead `box-2D`), region, or image. Probe: `box-2D` URL dead,
`box-3D` present and downloadable → `matched=true, ok=false,
error=""`. Because `networkFail` is false and `matched` true, the
worker counts a failure, remembers extras as tried/missing, and
the next scrape retries the same dead URL; the empty `error`
means nothing is surfaced. Same for fan art and every extra
medium (`offerExtraMedia` records one URL). Return the ordered
candidate list and download the first that validates; classify
all-candidates-failed as a network/media failure with an error.

### 4. Transport policy: http and private hosts allowed for credential-bearing media URLs, no status or redirect bound

`curlToFile` (`:236-275`) accepts `http://` for everything and
sets `CURLOPT_PROTOCOLS_STR`/`REDIR_PROTOCOLS_STR` to
`http,https`, with `FOLLOWLOCATION` and no `CURLOPT_MAXREDIRS`,
no `FAILONERROR` except for large media, and no response-code
check anywhere. Per the file's own comment (`:45-46`),
ScreenScraper answers carry the account and developer keys in
their media URLs, so an `http://` media URL — or an https→http
redirect whose `Location` carries the query — sends dev and user
passwords in cleartext. A media URL (or redirect) pointing at a
private/loopback/link-local address makes the root scrape service
(`user root`, `DAC_OVERRIDE` in `gammaos-nano.rc`) issue GETs
inside the home network; the response is saved if it passes the
magic check. API calls are hardcoded https but share the same
redirect policy. HTTP error statuses are detected only indirectly
(JSON shape / image magic), so a 404/500 with a plausible body is
data. Split the policy: API = https only, no downgrade redirect,
status checked; media = https preferred, private-address
destinations refused, redirect count capped.

### 5. Download temp files: predictable name, unlink-then-open race, mode 0666, no fsync (extension of NanoMenuScraper 1/5)

Every download goes to `dest + ".tmp-" + tmpTag` where `tmpTag`
is the job index (worker) or `i-type` for extras — fully
predictable in card/share-writable ES-DE folders. `curlToFile`
unlinks the path, then opens `O_CREAT|O_TRUNC` without
`O_EXCL|O_NOFOLLOW` (`:237`, `:253`): a same-uid game or another
writer spinning symlink creation in that folder wins the race
window and the root service truncates/writes the link target
with image/manual/video bytes before the rename. Response files
are the same shape in `respDir()` (`.resp-<index>.json`, fixed
`.resp-limits.json` at `:1104`), whose `mkdir(0700)` result is
unchecked and which is the shared index dir, not a private one —
if it already exists wider or as a link, credential-bearing
answers land there anyway, at mode `0666 & ~umask` like every
download. Rename is never preceded/followed by file or directory
fsync, so power loss can leave the torn/empty art of finding 2
under a good name. `O_CREAT|O_EXCL|O_NOFOLLOW` with a random
suffix, mode 0600 for responses, fsync file + parent before/after
rename — the confined-write primitive earlier reviews asked for,
applied in the engine too.

## Medium

### 6. Extra media: gigabyte caps, no space check, two-hour transfers, mislabelled extensions

Manuals cap at 512 MiB and videos at 1 GiB (`:205-207`), fetched
on up to `kMaxScrapeThreads` (4) threads with no free-space
preflight and no aggregate budget: a scrape can fill the card or
internal storage mid-run and every later write (index, results,
other games) fails. Large media gets a 7200 s timeout with only a
1 KiB/s-for-30 s stall rule (`:267-270`), so a trickling server
holds a thread, the wakelock, and the run for up to two hours;
cover/fan/API transfers have the opposite problem (60 s/30 s
total, no stall rule, so a slow-but-healthy 32 MiB cover on a
weak link always fails). Extension handling (`:498-510`): an
unrecognised format silently becomes the kind's default, so a
GIF/BMP screenshot is saved as `.png`, a MOV as `.mp4` — magic
checks pass (they check the container, not the name) and ES-DE /
players keying on extension get a mislabelled file. Magic itself
is thin: `%PDF-` anywhere in the first 1 KiB (`:112-119`), `ftyp`
at offset 4 in any file (`:121-131`).

### 7. Platform ids are filled field-by-field from different systems (probe-verified)

`platformForSystem` (`:454-474`) keeps scanning romDir →
shortname → name until *both* ids are positive, taking each from
whichever key matches first: romDir `pico8` (ss 234, tgdb −1)
with name `PC` returns ss=234, tgdb=1; `channelf` + `Genesis`
returns ss=80, tgdb=18 — a pair belonging to no system, so one
engine scrapes as one platform and the other as another. The
manual id is `atoi` (`:458-461`): `"12abc"` forces systemeid 12,
overflow is UB. Return the first matching row whole (manual ss
override excepted) and parse the manual id strictly.

### 8. Response reading truncates silently; TheGamesDB resource maps latch failure

Downloads cap at 32 MiB but `readFile` reads at most 2 MiB of an
API answer (4 MiB for resource maps, 256 KiB for limits) with a
single `read()` and no short-read loop (`:70-83`): a larger
legitimate answer (long media list, big developer list) is
truncated mid-JSON and reported as bad JSON / network failure,
retried identically forever; a short read on FUSE/share does the
same. `ensureTgdbResMaps` sets `loaded=true` *before* fetching
(`:889-895`), so a cancelled or failed first fetch leaves empty
or partial genre/developer/publisher maps for the whole scrape
with no retry, and the three resource requests are made even
when the game record has no id fields to resolve and on
metadata-only lookups — quota spent for nothing. The maps are an
unsynchronised file-static (`:859-864`); safety rests entirely on
the worker's current grouping (TheGamesDB = 1 thread, groups
sequential), which the header does not state.

### 9. CRC hashing: prefix CRC on read error, no cancel, whole-file re-read per job

`crc32File` (`:281-295`) returns the CRC of whatever prefix was
read if `read()` errors mid-file (card pulled, share dropped),
and the size sent alongside is stat'ed separately afterwards
(`:630`), so ScreenScraper gets a checksum/size pair for a file
that never existed — a game-only rejection or a wrong match.
Hashing up to 128 MiB is not cancellable and not cached: the same
ROM in two systems, or a re-scrape, re-reads and re-hashes it on
eMMC each time. A ROM being copied in while scraped hashes a
moving target. Fail the CRC on any read error, stat once, poll
cancel, and cache by path+size+mtime in the worker.

### 10. `mkdirsFor` creates mount-point shadows and follows links

`mkdirsFor` (`:134-138`) mkdirs every path component 0775,
skipping only `/storage/<volume>` and `/mnt/media_rw/<volume>`
roots (`NanoScraper.h:138-145`). A destination on an unmounted
network share (`/mnt/shares/<name>/...`, a real ES-DE location)
gets the whole tree created on the underlying filesystem,
masking the mount; art is written to the shadow, indexed, and
vanishes when the share mounts. Symlinked components are
followed without comment, and every mkdir result is ignored, so
failure surfaces later as a download open error with no path
context. Treat `/mnt/shares/<name>` as a volume root too (the
folder browser already does), or better, ask the platform seam
whether the volume is present before creating anything.

### 11. Metadata and selection details

Release date picks the first date whose region is *anywhere* in
the preference list, not the most-preferred region (`:766-776`;
probe: jp date listed before us, region `us` → jp date returned).
`htmlUnescape` runs `&amp;` before `&lt;`/`&#39;` etc.
(`:340-355`), so `&amp;lt;` double-unescapes to `<`. Synopsis,
title, and other metadata have no length cap or control-character
sanitising before they are stored in the index and result lines
(bounded only by the 2 MiB response read). Box/fan downloads keep
the fixed `.box.png`/`.fan.jpg` names whatever the actual format
is (`:815`, `:825`), while `dropOtherArt` then deletes the
correctly-named sibling. `pickMedia` rescans the whole media
array per region × type × extra with copying `getString` calls
(`:785-798`) — quadratic-ish on a large media list, on the worker
thread. Unknown ScreenScraper error text is echoed into the
outcome error (first 120 bytes, `:331-334`), which is persisted
in progress/results; a server echoing the request URL would
persist credentials there.

## Medium-low / low

- `cleanQueryName` (`:308-324`): one shared depth counter for
  `()`/`[]`, an unclosed bracket drops the rest of the title,
  parenthesised title words are stripped from user overrides,
  `.`/`_` become spaces (`Dr. Mario` → `Dr Mario`).
- `engineFromName` is exact-match only: `"Off"`, `"off "`,
  `"TheGamesDB"` all become ScreenScraper (probe-verified;
  extension of the deduped unknown-engine finding).
- `screenScraperMaxThreads` (`:1100-1125`): fixed response
  filename (finding 5), `cacheDir` parameter ignored, a
  `maxthreads` of 0 or garbage is indistinguishable from no
  account; the account limit is re-read per group with no cache.
- `offerExtraMedia` never clears a stale `offered`/`url`/`written`
  (`:488-492`): reusing an `ExtraMediaJob` vector across lookups
  downloads the previous game's medium. Fresh vectors in the
  worker mask it.
- `cacheKey` is FNV-1a of the path only (`:58-65`): replacing a
  ROM's contents at the same path keeps the old game's cached
  art; moving a ROM orphans its art and re-scrapes.
- Cancellation is only polled inside curl progress callbacks:
  CRC hashing, JSON parsing, mkdirs, and rename ignore it, and a
  cancelled transfer is indistinguishable from a network failure
  in the outcome (the worker re-checks cancel itself).
- `curl_easy_escape` failure silently drops that query parameter
  (`:249-252`), including credentials or the CRC; lengths are
  cast to `int`.
- `respDir()` runs `mkdir` on every call and ignores failure;
  response files are unlinked after reading but a crash leaves
  credential-bearing answers on disk indefinitely.
- `DownloadReporter` is thread-local with a nested-scope
  `Downloading` guard (`:164-172`); nothing prevents nested or
  cross-thread misuse, and a throwing reporter would unwind
  through libcurl's C callback.

## Refactors, leverage order

1. One transport policy object behind a seam (https-only API,
   status + redirect rules, private-address refusal, stall vs
   total timeouts per kind) with a fake for tests. Kills 4 and
   most of 6; makes the TU testable at all.
2. Candidate-list selection shared by both clients: ordered
   URLs per slot, download-first-valid, one outcome
   classification (matched / not-found / retryable / fatal) with
   a real error. Kills 3 and the classification drift.
3. One name matcher (exact-ranked, Unicode-aware) and one
   whole-row platform lookup, both pure and unit-tested. Kills
   1 and 7.
4. Confined atomic art store: random `O_EXCL|O_NOFOLLOW` temps,
   fsync, regular-file/magic validation for kept art, volume
   presence via the platform seam. Kills 2, 5, 10.
5. Response handling: read-all with an explicit cap that fails
   loudly, resource maps owned by a scrape-session object with
   retry-on-failure. Kills 8.
6. Split the TU along the seams above (transport / art store /
   platform table / per-engine client) so `[core]` and `[scrape]`
   link only what they use; make the header self-contained.

## Checked and cleared

Credentials: dev/user passwords and the TheGamesDB key are sent
only to the hardcoded https API hosts, query values are
URL-escaped, nothing logs URLs or credentials in this file, TLS
verification is libcurl's default (never disabled), and missing
credentials are reported distinctly (`credMissing`). Scheme
allowlist exists for media URLs (http/https only, redirects
included — the gap is downgrade/private-host, finding 4).
Download caps are enforced in the write callback as well as
`CURLOPT_MAXFILESIZE_LARGE`, so a lying or absent
Content-Length cannot fill the card beyond the per-kind cap.
Failed downloads unlink their temp and preserve existing art;
rename is same-directory. ScreenScraper plain-text errors are
classified game-only vs account/service with not-found kept
distinct, and TheGamesDB non-200 with no games is a retryable
failure, not a not-found. Region preference for media is a real
ordered chain with any-region fallback; title region preference
avoids the French community title. `maxthreads` parsing is strict
(integer-valued number or short digit string, capped at 4).
Extra-media type indices are validated by the queue parser
before this file indexes the table. JSON parsing is the shared
depth-capped `NanoJson`. Per-thread curl handles are reset
between requests and cleaned up at thread exit; the download
reporter is thread-local and the worker's grouping keeps
TheGamesDB single-threaded today.

## Gaps

Static review plus host probe with a fake curl transport; no
device run, no real ScreenScraper/TheGamesDB account or network,
so API error-body shapes, media-URL credential content, and
resource-list sizes are from the code's own comments and
handling, not observed traffic. Symlink-race and share-shadow
findings assume a writer able to create links/dirs in the art
folder (same-uid game, card, or share). Dedupe by prior report
text.
