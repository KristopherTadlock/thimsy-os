# Adversarial review #423: `nano/NanoMenuIptv.cpp` (410 lines)

Reviewed at queue base `373eaef6` (sha256 `d566572e…`). Byte-identical
at linux-next tip `6ec58779c` (empty diff), so every finding stands at
tip. Review only, no fixes.

Evidence: full read of the file; `NanoMenu.h` IPTV state/row kinds,
PS3 disclaimer/entry/activation and settings rows, global search's
sync entry and channel activation, `NanoMediaFetch.h` `fetchList`,
`~NanoMenu`'s teardown list, `nano/build/sources.txt` (`[core]`),
and a line diff against the radio twin. A local probe of the
extracted filter/attr/name logic (g++ -std=c++17) verified the
parser examples in finding 5. No build/device/network run: relay
amber, tiny jobs only, and the TU needs the full NanoMenu headers.

Dedupe: the `NanoMenuRadio.cpp` review filed the shared m3u-list
defects (its findings 1–9) and noted this file as the near-verbatim
twin; they are cited below with IPTV line numbers and only where
IPTV's deltas change reachability or severity, not re-argued. The
PS3-menu review filed the 92-byte property buffer truncating the
playlist URL (`:60-62`); the search review filed the inline sync
parse cost and lock-held scan; the NanoMenu.h review filed IPTV row
indices; the video review filed credentialed IPTV URLs persisted
0644 in playlists. No test in tree names this file or
`iptvParseM3u`; `mediafetch_test.cpp` covers the fetch head-check
only.

## Architecture verdict

Same recognisable shape as radio, because it is the same code:
one guarded worker, download to a temp name, rename into cache,
keep the old cache on transport failure, parse into a flat list
plus group/bucket tree, publish under a mutex, channel rows carry
the URL payload, fetch through the Http seam. The diff against
`NanoMenuRadio.cpp` is constants, caps (60,000 channels, flat 150,
chunk 110), the YouTube/Twitch filter, the legacy-cache unlink,
empty-group → "Other", no bare-URL/host-name fallback, and no
single-group root collapse. Everything else — resolve, marker,
staleness, attr extraction, sort, lead-char, parse loop,
fetch/publish/drain, screen builders — is a second copy, so the
radio findings apply here and fixes will rot in one twin. The
shared m3u-list core belongs behind one seam parameterised by
property, paths, caps, row kinds and the unplayable filter, as
filed there. It is also `[core]` code with Android facts inline:
`android/log.h`, `cutils/properties.h`,
`persist.gammaos.nano.iptv*` names, `/data/system/nano_iptv*`
paths, `chown(0,0)`/`chmod 0644` (`:44-57`, `:258-260`), reached on
Linux through the compat property store and `/data` link rather
than behind the seam the fetch already uses.

## Medium-high

### 1. Global search bypasses the disclaimer gate entirely (new)

The browser entry is gated: `persist.gammaos.nano.iptv.agreed`
must be set or the disclaimer dialog shows first
(`NanoMenuPS3Menu.cpp:7295-7298`, accept at `:6851`), and this
file's header promises "First use is gated by a content
disclaimer" (`:26`). But `iptvEnsureLoadedSync` (`:311-318`) and
`iptvOpen` (`:400-408`) check neither `agreed` nor the enabled
toggle — they trust the caller — and global search is a caller
that does not check: it tests only `persist.gammaos.nano.iptv`
(enabled, default true), then calls `iptvEnsureLoadedSync()`,
which parses the cache and kicks the background download, lists
channels as results, and activation plays one via
`openIptvStream` (`NanoMenuSearch.cpp:353-365`, `:536-542`). So a
user who never accepted — or who declined — gets the playlist
downloaded on first search, channels in search results on the
next, and playback, with no disclaimer ever shown. The agreed
flag is also one-shot for the default Free-TV list: pointing the
override URL at a different (e.g. adult) list, or disabling IPTV
in Settings while the browser is open (drain only marks the Video
column stale, `:321-326`), never re-gates. The radio twin has the
identical search bypass; its review cleared the disclaimer as
"caller-gated" and missed this caller. Gate in
`iptvEnsureLoadedSync`/`iptvOpen` (or at both callers) on
`agreed`, and decide whether an override-URL change re-arms it.

### 2. A downloaded list replaces the good cache before anyone checks it parses (radio #1, amplified)

As filed for radio: `fetchList` accepts >64 bytes whose head
contains `#EXTM3U`/`#EXTINF` (`:106-108`), the worker renames it
over the cache and updates the marker, and only then parses
(`:256-288`). IPTV's parser is stricter than radio's, so more
plausible lists parse to zero here: a bare-URL list (radio derives
host names; IPTV drops every line without a pending named EXTINF,
`:198-202`), a list whose channels are all YouTube/Twitch (the
filter at `:202` empties it), EXTINF entries with empty names
(`:200`), or non-http stream URLs. Each destroys the working
cache; if channels were already loaded the failure is silent
(`:279-284` sets status only when not ready), marker and mtime
say fresh, and no retry happens for 24 h — including next boot,
which then has no channels and still no retry. Parse the temp
file and rename only on a non-empty channel list.

### 3. Detached worker dereferences `this`; no stop, join, generation or exception boundary (radio #2)

`iptvFetchAsync` detaches a thread bound to `this` (`:293-297`);
the worker downloads up to 30 s, parses up to 64 MB, and writes
`mIptvChannels`/`mIptvCats`/`mIptvStatus` and the atomics
(`:249-291`). `~NanoMenu` ends the BIOS, art, scraper, photo,
PSP, EQ, HUD and video workers and detaches Wi-Fi/net/BT, but
never mentions IPTV (the only `mIptvScanRunning` references are
in this file and the header). Opening IPTV (or searching, finding
1) and handing off to a game/app inside the window leaves the
worker writing through a destroyed object. Thread creation
throwing latches `mIptvScanRunning` true (IPTV never loads again
this session); an allocation failure in parse/publish terminates
the process from the worker. Shared state held by `shared_ptr`,
or cancel plus bounded wait in the destructor.

### 4. Sync load, worker publish and the second process race; a ready process never re-reads the cache (radio #3, extended)

`iptvEnsureLoadedSync` parses inline when not ready, then kicks
the worker (`:311-318`); neither side carries a generation, so
the older parse can publish over the newer list, and two searches
before ready both parse inline. Its comment claims immunity to
"the two-process publish race the async path has", but the
on-disk side is shared with no inter-process discipline at all:
both NanoMenu instances use the same fixed temp, cache and
marker paths (`:52-55`), single-flight is a per-process atomic,
and `fetchList` unlinks the temp name first — two concurrent
refreshes truncate/rename each other's download, and marker and
cache can end up from different URLs. The converse also bites: a
process that is already ready and whose cache another process
refreshed never re-parses (`:274` requires `!ready || downloaded`
by *this* worker; `iptvEnsureLoaded`'s "(re)parses the cache"
comment at `:300` is false in that state), so it serves the old
list until its own 24 h window or a restart. One loader owning
the transition, a generation on publish, and a per-process temp
name (or a lock file) close this.

## Medium

### 5. The unplayable filter is a substring match; parser identity edges (probe-verified)

`iptvUnplayable` (`:141-145`) searches the whole URL for
`youtube.com`/`youtu.be`/`twitch.tv`. Probe of the extracted
logic: `https://www.YouTube.com/watch` is **kept** (case), while
`https://cdn.example.com/youtube.com/live.m3u8`,
`https://notyoutube.com/live.m3u8` and
`https://example.com/?next=twitch.tv` are **filtered** — playable
direct streams dropped, page links with capitalised hosts kept
and handed to the player to fail on. Match the parsed host
(case-insensitive, exact or dot-suffix) instead. The rest of the
parser is radio #4 with one real improvement and IPTV's own
losses: pending EXTINF *is* consumed by any non-comment line
here (`:198-199`, where radio leaks identity to the next http
station — cleared), but `iptvAttr` is still a substring search
(`:110-116`: `xgroup-title="Fake"` wins over the real attribute;
spaced, single-quoted or upper-case attributes are invisible and
the channel lands in "Other"), the name is still text after the
first comma following the *last* quote (`:188-190`:
`The "Best" Mix, Live` becomes `Live`), group titles are not
trimmed or case-folded (` Rock `, `Rock`, `rock` are three
groups; a whitespace-only group is a blank-titled group, not
"Other"), and nameless/bare entries are dropped with no count or
status (finding 2).

### 6. Refresh identity: URL resolved three times, unchecked marker, no backoff, credentialed cache world-readable (radio #5/#6)

Freshness is mtime age or marker mismatch (`:93-96`, `:252-253`):
a future mtime reads fresh until wall time catches up plus 24 h.
The URL is resolved separately for the changed check (`:252`),
inside the download (`:107`) and again for the marker write
(`:260`) — change the override during the 30 s download and the
marker records the new URL against the old list's cache, so the
new list is not fetched until the 24 h window. The marker write
is one unchecked `write`, no fsync of file or directory
(`:80-86`); a failed refresh records no attempt, so every open
and every search retries a 30 s download against a dead URL
while the old error shows as current; and "No network
connection" (`:287`) is also the message for a rejected override
URL and an HTTP error. Override validation is prefix-only
(`:60-69`): embedded spaces/controls pass here and are refused
inside `fetchList`, an upper-case `HTTP://` override is silently
ignored for the default, and a refused/unreachable override
silently serves the previous URL's list with no indication.
Finally the cache itself is `chmod 0644` (`:259`) and the marker
0644 (`:81-85`): a credentialed override URL and every tokenised
stream URL in the playlist are world-readable on disk.

### 7. Drain rebuilds only the root; group/bucket rows keep stale indices (radio #7)

`iptvDrain` rebuilds only when the top screen is `IPTV_GROUPS`,
keeping the dirty flag otherwise (`:327-334`). A refresh landing
while the user is in a group, bucket or channel submenu leaves
those screens built from the old cats, and group/bucket rows
carry bare `a`/`b` indices into `mIptvCats` (`:363`, `:384-385`):
activating one after the refresh opens whichever group/bucket
now occupies that index. Channel rows are safe (URL payload).
Root selection is restored by index (`:333`), so a reordering
refresh moves the highlight. Rebuild or invalidate open submenus
on refresh; restore selection by identity (group title, URL).

### 8. Bounds are counts, not bytes; 60,000-channel cap loses the tail silently (radio #8, amplified)

The cap stops parsing at 60,000 in file order with no status
(`:88`, `:172`), so a larger list silently loses its tail —
whole later groups. Name, group and URL lengths are unbounded
within the 64 MB file, and the group string is copied into every
channel: a crafted list near the caps holds the 64 MB text plus
~60,000 name/url/group strings in the UI process, parsed inline
on the search path (finding 4). Duplicates (same name+URL) are
kept and shown twice; equal names sort in unspecified order, so
bucket boundaries and prev/next queue order for duplicates are
arbitrary. Buckets are fixed 110-channel chunks labelled by
first/last lead char (`:220-230`), so a large single-letter run
yields several identical "A - A" buckets; lead char for invalid
UTF-8 emits a lone continuation byte (`:130-137`, probe-verified
for `0x80`). Root construction holds `mIptvMutex` while building
one item per group (60,000 worst case) with per-row icon lookups
(`:336-355`), blocking the worker's publish and search's scan.

### 9. Single `read()` parses a prefix as the whole list; fixed paths follow symlinks (radio #9)

`iptvParseM3u` sizes from `fstat` and issues one `read`
(`:156-163`); a short read parses that prefix as a complete list
and publishes it as current with a fresh mtime. The marker read
has the same shape (`:70-78`). Cache/temp/marker opens follow
symlinks with no `O_NOFOLLOW`/regular-file check, and the temp
path is a fixed name the download truncates in place, so a
planted symlink at any of them (same-uid game, the standing
trust finding) redirects the write; `chown`/`chmod` after rename
follow the link too (`:258-259`). The legacy-cache
`unlink(kIptvCacheOld)` on every worker run (`:250`, despite the
"one-time" comment) is at least symlink-safe — it removes the
link, not the target.

## Cleared

- Download goes through the Http seam with `urlAllowed`, a 30 s
  timeout and a 64 MB cap; temp-file-then-rename keeps a failed
  transport refresh from clobbering the cache.
- Pending EXTINF is consumed by any non-comment line (`:198-199`)
  — the identity leak filed against radio does not exist here.
- Channel rows, search results and the stream queue carry the URL
  payload, so playback identity does not depend on list indices.
- Parse caps file size (64 MB) and channel count; sort comparator
  is a strict weak ordering on ASCII-folded bytes; screen
  builders bounds-check cat/bucket/channel indices.
- Browser entry is disclaimer-gated by its caller and the entry
  can be hidden (but see finding 1 for the search caller); the
  worker is single-flight within a process.
- CRLF and surrounding whitespace are handled; a group of ≤150
  lists channels directly instead of forcing bucket navigation.

## Refactors, in leverage order

1. One shared m3u-list core for IPTV and radio: resolve, marker,
   staleness, parse, bucket, publish, drain — parameterised by
   property, paths, caps, row kinds and the unplayable filter.
2. Gate every entry (browser, search, open) on the disclaimer
   and enabled toggle in one place; re-arm on override change.
3. Parse the temp download and rename only on a non-empty parse;
   resolve the URL once and record that value; record last
   attempt/outcome so failure backs off and status names the
   real cause and list identity; cache/marker 0600.
4. Worker lifetime: shared state or cancel+bounded-wait in
   `~NanoMenu`; exception boundary that always clears the
   running flag; generation on publish; per-process temp name.
5. Parser identity: host-based unplayable match, attributes
   parsed as attributes, name after the first comma outside
   quotes, normalised group titles, counted drops; drain and
   selection by identity; byte bounds on name/group/URL.

## Gaps

Static review plus an extracted-logic probe only: no build,
device or network run (relay amber, tiny jobs), so worker
lifetime, short-read, two-process and refresh interleavings are
assessed from the code and call sites, not observed. Whether the
live Free-TV list contains capitalised YouTube/Twitch hosts,
nameless entries, duplicate groups or >60,000 channels was not
checked against the live list. Tip assessed by diff (empty).
