# Adversarial review: `nano/NanoMenuRadio.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (445 lines). Byte-identical at
linux-next tip `e3bf46149`, so every finding stands at tip.

Evidence: full read of the file; `NanoMenu.h` radio state, the PS3
activation/disclaimer/settings rows, `openRadioStation`, global
search's sync entry, `NanoMediaFetch.h` `fetchList`, the Http seam's
`urlAllowed`, `nano/build/sources.txt` classification (`[core]`),
`~NanoMenu`'s teardown list, and the IPTV twin for duplication.
Static review; no build or device run (relay amber, image build
running, tiny jobs only).

Deduped against PR #160: the PS3-menu review filed the 92-byte
property buffer truncating IPTV/radio playlist URLs; the search
review filed the inline sync parse cost and lock-held scan; the
NanoMenu.h review filed IPTV/radio row indices. Cited, not re-raised
except where this file's own join differs. No test in tree names
this file; `mediafetch_test.cpp` covers the fetch head-check only.

## Architecture verdict

The shape is recognisable and mostly right: one guarded worker,
download to a temp name, rename into cache, keep the old cache on a
failed refresh, parse into a flat list plus group/bucket tree,
publish under a mutex, station rows carry the URL payload so
playback identity survives a refresh, and the fetch goes through
the Http seam rather than a shell. The weaknesses are identity and
failure honesty at the joins — and that almost all of it is a
second copy of IPTV. `NanoMenuIptv.cpp` (410 lines) and this file
share, near-verbatim, URL resolve, marker read/write, staleness,
attr extraction, case-insensitive sort, lead-char, parse loop,
fetch/publish/drain and the three screen builders, differing in
constants, caps and small rules. Every defect below therefore
exists twice or will diverge; the shared m3u-list core (cache,
marker, parse, bucket) belongs behind one seam parameterised by
URL property, cache paths, caps and row kind, with IPTV/radio as
thin adapters. As filed, fixes land in one twin and rot in the
other — IPTV already has a legacy-cache removal and an unplayable
filter radio lacks, radio has bare-URL names IPTV lacks.

It is also `[core]` code with Android facts inline: `android/log.h`,
`cutils/properties.h`, `persist.gammaos.nano.radio*` property
names, `/data/system/nano_radio.*` paths and `chown(0,0)`/`chmod
0644` cache ownership (`:46-57`, `:276-278`). Linux reaches it
through the compat property store and the `/data` link, so it
works, but the platform facts are in the shared file rather than
behind the seams the Http fetch already uses.

## Medium-high

### 1. A downloaded list replaces the good cache before anyone checks it parses

`fetchList` accepts a download whose first 511 bytes contain
`#EXTM3U`, `#EXTINF` or a bare `http(s)://` and whose length
exceeds 16 bytes (`NanoMediaFetch.h` `listHeadLooksRight`). The
worker then renames it over the cache, updates the URL marker and
only then parses (`:274-288`). A 200 response that is an error
page quoting `#EXTINF`, a playlist whose stations are all
non-http, or a list truncated at a station boundary by the server
(complete HTTP body, incomplete list) therefore destroys the
working cache. If stations were already loaded, the parse failure
is silent (`:288-292` only sets status when not ready): the old
list keeps showing, the marker says the new URL is fetched, and
mtime says fresh, so no retry happens for 24 h — and the next
boot has no stations at all and still no retry, because stale is
mtime-or-URL only (`:94-98`, `:270-271`). Parse-then-rename (parse
the temp file, rename only on a non-empty station list) keeps the
"failed refresh keeps the cache" promise the header makes
(`:21-22`); today that promise covers transport failure only.

### 2. The detached worker dereferences `this` with no stop, join or generation

`radioFetchAsync` detaches a thread bound to `this` (`:304-308`);
the worker downloads for up to the seam's 30 s, parses up to
64 MB, and writes `mRadioStations`/`mRadioCats`/`mRadioStatus`
and the atomics (`:268-302`). `~NanoMenu` carefully ends the
BIOS, art, scraper, photo, PSP, EQ, HUD and video workers and
detaches the Wi-Fi/net/BT threads, but never mentions radio (the
only `mRadioScanRunning` references in the tree are in this file).
This home instance exits on every app hand-off, so opening Radio
(or a global search, which kicks the same worker) and launching a
game inside the download window leaves the worker writing through
a destroyed object — the same shape filed for the OTA, MTP and
Syncthing workers, here with a 30 s network window. There is also
no exception boundary: thread creation throwing leaves
`mRadioScanRunning` latched true (radio never loads again this
session), and an allocation failure in parse/publish terminates
the process from the worker. A shared state block the worker
holds by `shared_ptr`, or a cancel flag plus bounded wait in the
destructor, closes both.

### 3. Sync load and worker publish race; the older parse can win

`radioEnsureLoadedSync` (global search) parses the cache inline
when not ready, then kicks the worker (`:320-327`). Neither side
carries a generation. Search can observe not-ready, the worker
can download a new list and publish it, and the search-side parse
of the pre-rename cache then publishes the stale list over the
new one, marking dirty; the reverse interleaving publishes the
same cache twice. Two searches before ready both parse 64 MB
inline. Publish is last-writer-wins with no notion of which list
is newer, and `mRadioReady` is set after the mutex release
(`:257-266`), so a reader can see ready with the previous
status/cats pair mid-swap only by luck of locking. One loader
owning the transition (sync path waits on or joins the worker's
result, publish carries a sequence) makes the order defined.

### 4. Pending EXTINF identity carries across other stations' URLs

The parser holds `pName`/`pGroup` until the next http(s) line
(`:193-207`). A station whose URL is `rtsp://`, `mms://`, a
relative path or any non-http line does not consume the pending
entry (`:203` `continue`), so its name and group attach to the
next http station in the list — one station plays under another's
name, in another's group, and search/queue identity follows the
wrong label. Comment and `#EXTVLCOPT` lines between EXTINF and
URL legitimately keep the pending entry; a non-comment,
non-http URL line is the station's own line and must consume it.
The same one-dialect parser: `radioAttr` is a substring search
(`:111-118`), so `xgroup-title="…"` matches, a `group-title=`
inside an earlier quoted value (a logo URL) wins over the real
attribute, and single-quoted, spaced (`group-title = "…"`) or
upper-case attributes are invisible, silently regrouping those
stations under "All Stations". The display name is the text
after the first comma following the *last* quote (`:196-198`):
a name containing a quote (`The "Best" Mix, Live`) moves the
comma search past the real separator and the name is lost to the
host fallback, and an unquoted attribute containing a comma
before the name truncates it. Group titles are not trimmed or
case-folded (`:214`, groups keyed exact at `:176`/`:219`), so
`Rock`, `rock` and ` Rock ` are three groups in the browser.

### 5. Refresh identity is mtime plus a marker that is written unchecked

Freshness is cache mtime age or marker mismatch (`:94-98`,
`:270-271`). A future mtime (clock set back, RTC drift, cache
restored from backup) reads as fresh until wall time catches up
plus 24 h. The marker write is a single unchecked `write` with
no fsync of file or directory (`:86-91`), and the cache rename
is likewise unsynced, so power loss can leave marker and cache
from different generations in either order — mostly self-healing
via re-download, except the finding-1 order where the marker
claims a list the cache does not hold. A failed refresh records
nothing: no last-attempt time, so every Radio open and every
global search after the worker finishes immediately retries a
30 s download against a dead or 404 URL, forever, while the
screen shows the previous error as if current (`radioEnsureLoaded`
only sets "Loading…" when status is empty, `:310-316`). The
status text also misattributes cause: no cache after any failure
— invalid override URL rejected by `urlAllowed`, HTTP error,
parse failure — reads "No network connection" (`:295-299`), and
a parse failure with a cache present reads "Could not read the
station list" even when the list parsed to zero stations.

## Medium

### 6. Override URL validation is prefix-only, and a bad override silently serves the old list

`radioResolveUrl` accepts anything starting `http://`/`https://`
(`:66-75`): embedded spaces, controls or a quote pass here and
are refused later by `urlAllowed` inside `fetchList`, while an
upper-case `HTTP://` override is silently ignored for the default
list. When the override is refused or unreachable, the worker
keeps and publishes the cache fetched from the *previous* URL
(`:281-288`) with no indication the list on screen is not the
configured one — the user who just changed the playlist URL sees
the old stations and no error. The marker stores the full URL
0644 (`:86-91`), so a credentialed playlist URL
(`https://user:pass@…`, token query) is world-readable on disk,
the same exposure filed for IPTV URLs in the video review.

### 7. Drain rebuilds only the root; group/bucket/search rows keep stale indices

`radioDrain` rebuilds only when the top screen is
`RADIO_STATIONS` (`:330-343`). A refresh landing while the user
is inside a group, bucket or station submenu (all `GS_NONE`)
leaves those screens built from the old cats, and their rows
carry bare `a`/`b` indices into `mRadioCats`
(`:382-387`, `:398-405`): activating a group after the refresh
opens whichever group now occupies that index. Station rows are
safe (URL payload), group/bucket rows are not. Selection on the
rebuilt root is restored by index (`:340-342`), so a refresh
that reorders moves the highlight to a different group/station
than the one the user was on. Disabling Radio in Settings while
the browser is open only marks the Music column stale
(`:331-333`); the open browser and station playback continue,
and the disclaimer agreement is never rechecked on drain.

### 8. Bounds are counts, not bytes or identity

The station cap stops at 20,000 mid-list with no status
(`:181`), so a larger list silently loses its tail — grouped
lists lose whole later groups. Name, group and URL lengths are
unbounded within the 64 MB file: one station can carry a
megabyte name that is then copied into every screen item, search
result and playback queue. Duplicate stations (same name+URL,
common in community lists) are kept and shown twice. Buckets
are fixed 60-station chunks labelled by first/last lead char
(`:238-246`), so a large single-letter run produces several
identical "A - A" buckets the user cannot tell apart, despite
the "alphabetical buckets" description (`:23-25`); lead char
for invalid UTF-8 emits a lone continuation byte as the label
(`:131-138`). Root screen construction holds `mRadioMutex`
while building up to one item per group (20,000 groups worst
case) and calling the icon lookups per row (`:348-389`).

### 9. Single `read()` parses a prefix as the whole list

`radioParseM3u` sizes the buffer from `fstat` and issues one
`read` (`:163-172`); a short read (signal, slow storage) resizes
to what arrived and parses that prefix as a complete list,
publishing a truncated station set as current with a fresh
mtime. The marker read has the same shape (`:76-85`). The cache
open follows symlinks with no `O_NOFOLLOW`/regular-file check,
and the temp path is a fixed name the download truncates in
place, so a planted symlink at either name (same-uid game, the
standing trust finding) redirects the write; `chown`/`chmod`
after rename follow the link too (`:276-278`).

## Cleared

- Download goes through the Http seam with `urlAllowed`, a 30 s
  timeout and a 64 MB cap; temp-file-then-rename keeps a failed
  transport refresh from clobbering the cache.
- Station rows and search results carry the URL payload, so
  playback identity does not depend on list indices.
- Parse caps file size (64 MB) and station count; sort comparator
  is a strict weak ordering on ASCII-folded bytes; screen
  builders bounds-check cat/bucket/station indices.
- First use is disclaimer-gated by the caller and the entry can
  be hidden; the worker is single-flight via compare-exchange.
- Bare-URL lists get host-derived names; CRLF and surrounding
  whitespace are handled; a single small group lists stations
  directly instead of forcing group/bucket navigation.

## Refactors, in leverage order

1. One shared m3u-list core for IPTV and radio: resolve, marker,
   staleness, parse, bucket, publish, drain — parameterised by
   property, paths, caps, row kinds and the unplayable filter.
2. Parse the temp download and rename only on a non-empty parse;
   record last attempt and outcome so failure backs off and the
   status names the real cause and list identity.
3. Worker lifetime: shared state or cancel+bounded-wait in
   `~NanoMenu`; exception boundary that always clears the
   running flag; generation on publish so sync and worker loads
   cannot overwrite newer with older.
4. Parser identity: consume pending EXTINF on any non-comment
   line, parse attributes as attributes, take the name after
   the first comma outside quotes, normalise group titles.
5. Drain/selection by identity (group title, station URL), and
   rebuild or invalidate open submenus on refresh; byte bounds
   on name/group/URL and a visible truncation status.

## Gaps

Static review only: no build, device or network run, so worker
lifetime, short-read and refresh interleavings are assessed from
the code and call sites, not observed. Whether the shipped
Pulham list contains non-http stations, duplicate groups or
>20,000 entries was not checked against the live list. Tip
assessed by diff (empty). No extract was created; the file was
read as plain text through the relay.
