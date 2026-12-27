# Adversarial review: `nano/NanoMediaFetch.h` (374 lines)

Date: 2026-12-22 · Review #468 · Review only, no fixes
Reviewed at queue base `373eaef6`; blob `4e5660e3` identical at base,
at review-branch head `3a810ac16`, and at linux-next tip `37b9da6ac`
(callers `NanoHls.cpp`, `NanoIcyDemux.cpp`, the seam
`platform/seams/Http.h` and `mediafetch_test.cpp` also unchanged
base→tip), so every finding stands at tip. Callers/impls/tests read
in full: `NanoHls.cpp`, `NanoIcyDemux.cpp` (probe), the
`NanoMenuIptv.cpp`/`NanoMenuRadio.cpp` `fetchList` call sites,
`NanoAudioPlayer::open` (probe composition), `platform/seams/Http.h`,
`platform/firmware/Http.cpp`, `platform/linux/Http.cpp` +
`HttpCurl.h`, `platform/host/Http.cpp`,
`nano/test/unit/media_apps/mediafetch_test.cpp` and
`hlsfetch_test.cpp`.

Deduped against PR #160: the radio and IPTV menu reviews already
filed the `fetchList`/`listHeadLooksRight` head-check accepting a
list that then parses to zero and destroying the good cache, the
fixed-temp-name inter-process race and `fetchList` unlinking the
temp first, override-URL validation being prefix-only with
upper-case `HTTP://` silently ignored, and credentialed URLs at
0644; the http-test review filed the seam's proxy/loopback
spellings. None of that is re-raised; what follows is the subject's
own behaviour beyond those items. Evidence: the extracted header
compiled on this VM against the extracted seam header with a canned
seam implementation and probed (URL resolution, station pointers,
variant choice, playlist parsing, sniff, `fetchText` status
handling, an 8 MB tiny-line playlist, a FIFO `listFileLooksRight`);
a UBSan build for the sequence arithmetic. No network/device run,
see Gaps.

## Verdict

The extraction itself is the right shape: one shared copy of the
requests and text rules behind the Http seam, caps and timeouts on
every fetch, `urlAllowed` checked before the seam is called, pure
functions unit-tested. The failures are what the shared copy
*throws away* and what it *never checks*: the seam's answer
(final URL, status) is discarded at exactly the point where
relative references and partial bodies need it, playlist-authored
URLs are fetched with no host or count discipline, and several
HLS/PLS/ASX dialects in the wild are parsed by substring, so they
silently pick the wrong variant, the wrong station, or no station.

## Medium-high

1. **Redirects lose the base URL: relative variants, segments and
   station entries resolve against the pre-redirect URL.**
   `request()` sets `followRedirects = true` (line 82) and
   `fetchText` returns only the body (lines 347–352); the seam's
   `Response` has no final/effective URL field at all
   (`Http.h:82–100`), and neither transport fills one (libcurl
   never reads `CURLINFO_EFFECTIVE_URL`, firmware curl is not
   asked `-w`). So a master playlist at `https://a.example/live`
   redirecting to `https://cdn.example/signed/xyz/index.m3u8`
   yields variant/segment URIs resolved by `urlResolve` against
   `a.example/live` — 404s, or worse, a different channel that
   happens to exist at the un-redirected path. The same applies
   to a `.pls`/`.m3u` pointer that redirects before naming a
   relative stream, and the live loop re-polls the original URL
   every cycle (`NanoHls.cpp:278`), re-walking the redirect (and
   any one-time signed redirect target) instead of the final
   playlist URL. Redirect-to-CDN is the normal shape for IPTV
   sources, not an edge. Fix seam: `Response::finalUrl` in the
   Http seam (both transports), `fetchText` returning body +
   final URL, and callers resolving/polling against it.

2. **`fetchText` discards the transfer status, so error pages,
   truncated bodies and cancelled fetches are parsed as
   playlists.** Lines 347–352 ignore the `Response` entirely.
   Probed with a canned seam: `HttpError`, `CapReached`,
   `Timeout`, `Cancelled` and `Network` all return the partial
   body, and `looksLikePlaylist` (a substring search for
   `#EXTM3U` anywhere, lines 163–165) accepts it. Concretely: an
   8 MB-capped or timed-out live playlist is a truncated window
   whose last segment URI may be cut mid-string, yet the caller
   fetches what is listed and advances `lastSeq` over the rest
   (`NanoHls.cpp:260–269` marks every listed sequence fetched
   regardless of outcome); a 404/500 page quoting `#EXTM3U`
   (documentation, a captive portal, a WAF block page) is taken
   for a playlist and its non-`#` lines become segment URIs; a
   direct media stream whose first 8 MB contain the bytes
   `#EXTM3U` anywhere is never streamed as media. `isMasterPlaylist`
   is the same substring test (lines 250–252): probed true for a
   media playlist whose segment is named `seg#EXT-X-STREAM-INF.ts`,
   after which `pickLowestVariant` finds no variant and playback
   ends. Empty-body-vs-error is also erased, so a refused URL, a
   TLS failure and an empty playlist are indistinguishable to
   every caller. Fix seam: return the status (and final URL, #1)
   with the body; accept a playlist only on `Ok` (or an explicitly
   tolerated status) with `#EXTM3U` as the first line, per RFC 8216.

3. **Playlist-authored URLs are fetched with no host discipline
   and no count discipline.** Every segment, variant and station
   URL a playlist names goes to the seam gated only by
   `urlAllowed` (scheme, length, no quote/control). Probed:
   `http://192.168.1.1/admin/reboot` and `http://127.0.0.1:8080/x`
   are allowed, and redirects may also land on the LAN (no
   transport restricts redirect targets beyond scheme). The
   channel list is third-party (the default is a public GitHub
   playlist; any entry's playlist is author-controlled), so
   picking a channel lets its author make the device issue GETs
   to LAN/loopback services that trust the local network, with
   the response fed to the decoder. Count is likewise unbounded:
   `parseMediaPlaylist` caps nothing — probed, an 8 MB body of
   two-byte lines yields 4,194,300 segment strings — and the
   caller fetches each in turn at up to the 20 s segment timeout,
   duplicates included, advancing past failures. A hostile or
   broken playlist is a request flood against a third party (or
   the LAN) from the user's device and IP, sustained for as long
   as the channel is open; the live loop re-parses and can
   re-issue on every poll when sequences renumber. Fix seam:
   refuse non-public hosts for playlist-derived URLs (or at the
   seam, with an explicit opt-in for user-typed URLs), cap
   segments per playlist, and dedupe/coalesce repeated segment
   URIs within a window.

4. **Whole HLS dialects are silently mishandled: init segments,
   byte ranges, separate audio, and encryption that starts
   mid-stream.** `parseMediaPlaylist` records only media
   sequence, a boolean `encrypted`, endlist and bare URI lines
   (lines 254–285). `#EXT-X-MAP` (the fMP4/CMAF init segment) is
   dropped, so such streams — now the common output of several
   packagers — feed fragments with no init segment to the
   extractor. `#EXT-X-BYTERANGE` is dropped, so a byte-range
   playlist fetches the whole file once per segment and appends
   it repeatedly. `pickLowestVariant` ignores `#EXT-X-MEDIA`
   audio renditions, so a variant whose audio is a separate
   rendition plays silent. Encryption detection is substring
   logic (lines 274–276): probed, `METHOD=AES-128,URI="…/METHOD=NONE"`
   reads as *not* encrypted and `METHOD =AES-128` (space) also
   reads as not encrypted, while the caller only checks
   `pl.encrypted` before the first segment
   (`NanoHls.cpp:245`), so a live stream that rotates from
   `METHOD=NONE` to AES mid-playlist feeds ciphertext to the
   decoder instead of refusing. Fix seam: parse the tags the
   player claims to support (MAP, BYTERANGE, MEDIA audio) or
   refuse playlists using them explicitly, parse `METHOD` as an
   attribute, and check encryption on every poll.

## Medium

5. **`urlResolve` is not RFC 3986 resolution, and one arm turns
   the segment into a hostname.** Probed against
   `https://cdn.example/live/index.m3u8` unless noted: a bare-host
   base (`https://cdn.example`, also with a query) resolves
   `seg.ts` to `https://seg.ts` — the segment becomes the host,
   because `urlDir` takes the last `/` of `https://` as the path
   separator (lines 127–132); a base with a fragment
   (`…/index.m3u8#x/y`) resolves into the fragment; a query-only
   reference `?tok=new` resolves to the directory
   (`…/live/?tok=new`) instead of the same document; an empty
   reference resolves to the directory; an upper-case
   `HTTP://other.example/a.ts` and a `file:///etc/passwd`
   reference are treated as relative paths under the playlist
   directory; a reference with a space is passed through
   unencoded (and `urlAllowed` allows spaces), leaving each
   transport to fail differently. Segment URIs also keep leading
   whitespace (`parseMediaPlaylist` trims only trailing, line
   269; probed segment `"  #EXT-X-MEDIA-SEQUENCE:10"` from an
   indented playlist, whose indented `#EXT-X-ENDLIST` is then
   missed, so a VOD list is polled as live). The bare-host arm is
   reachable whenever a channel URL is a bare host serving a
   playlist at `/`. Fix seam: one real resolver (scheme/authority
   aware, dot-segment and query/fragment rules) shared by all
   three call sites, and trim segment lines both ends.

6. **`pickLowestVariant` reads `BANDWIDTH` by substring and
   consumes the next variant when one has no URI.** Probed:
   `AVERAGE-BANDWIDTH=100,BANDWIDTH=900000` is read as bandwidth
   100 (the `BANDWIDTH=` inside `AVERAGE-BANDWIDTH=` matches
   first, line 227), and `CODECS="avc1,BANDWIDTH=1",BANDWIDTH=900000`
   is read as 1 — either spoofs the "lowest" choice toward a
   variant that is actually the highest, defeating the
   reliability reason for picking lowest. A variant with no URI
   line steals the next variant's URI and consumes its
   `#EXT-X-STREAM-INF` tag (lines 230–240 skip all `#` lines),
   so the real variant is never considered and its URI is
   attributed to the previous bandwidth. `BANDWIDTH=0` or a
   negative value, when first, locks the choice as "1 bit/s"
   (lines 242–244) and no later variant replaces it; a variant
   URI with leading spaces is returned with them. Fix seam:
   parse the attribute list (quoted strings included), treat
   missing/non-positive bandwidth uniformly, and stop the URI
   scan at the next tag that starts a new variant.

7. **Station pointers: wrong entry, first entry only, relative
   entries refused.** `resolveStationPointer` (lines 169–209)
   probed: a PLS `FileTitle=http://…` line is taken as the
   stream (any line starting `File` with an `=` qualifies);
   `File2=` before `File1=` wins, so entry order in the file,
   not the entry number, decides; relative entries are refused
   in all three dialects (`File1=/live`, ASX `href="/live"`, a
   bare `/live` m3u line all return `""`) even though
   `urlResolve` exists for exactly that; `File1=httpxyz` is
   accepted (the gate is the prefix `http`, lines 186/199/206)
   and resolved as a relative path; upper-case `HTTP://…`
   entries are refused; an ASX `href` inside an XML comment is
   taken over the real entry; mismatched quotes
   (`href="http://s.example/a'b"`) truncate the URL at the inner
   quote; unquoted `href=` is refused. Only the first entry is
   ever returned, so a PLS/ASX listing mirror servers has no
   fallback when the first is dead — the caller reconnects to
   the same dead URL and gives up (`NanoHls.cpp:184–200`).
   `urlPathExt` compounds it at the gate: `/listen.pls/` and
   `/listen.pls;sid=1` are not recognised as pointers at all.
   Fix seam: parse `File<N>=` by number, accept relative and
   case-insensitive-scheme entries through `urlResolve`, match
   ASX quotes properly, and return the entry list so the caller
   can fall through mirrors.

8. **Sequence and bandwidth numbers are parsed with `atol`/
   `atoll` and never range-checked.** `#EXT-X-MEDIA-SEQUENCE:`
   goes through `atoll` (line 273): a negative sequence is
   accepted, after which every segment's `seq <= lastSeq (-1)`
   and nothing is ever fetched (VOD ends with no bytes; live
   polls ~2 minutes and gives up). A sequence near `INT64_MAX`
   with two segments overflows signed arithmetic in
   `resyncLastSeq` (line 292; UBSan-probed:
   `9223372036854775807 + 2` runtime error) and in the caller's
   `mediaSeq + i`. Overlong digit strings are `atoll`/`atol`
   overflow (undefined behaviour by the standard; glibc
   saturates, which is how the sequence above is reachable from
   a playlist). A second `#EXT-X-MEDIA-SEQUENCE` silently
   replaces the first, including one appearing after segments.
   `BANDWIDTH=` has the same `atol` shape (line 228). Fix seam:
   bounded unsigned parsing with rejection of negative/overlong
   values, and overflow-safe window arithmetic.

9. **The radio sniff misclassifies in both directions, and the
   classification is final.** `sniffIcy` (lines 305–317) takes
   `OggS` *anywhere* in the 8 KB probe as Ogg (probed: the bytes
   inside an ID3-style text block classify as `kOgg`), and Ogg
   wins over AAC when both patterns appear. The ADTS check
   validates sync and layer and a second sync one frame later,
   but not the sampling-frequency index (probed: reserved index
   15 classifies as `kAac`), profile or channel configuration,
   so MP3 frame data containing two such patterns 100 bytes
   apart routes to the AAC demuxer. `NanoAudioPlayer::open`
   treats `kOgg`/`kAac` as decisive — there is no fallback to
   the extractor when the chosen demuxer produces nothing, only
   "Could not open this station". In the other direction, a
   station whose first Ogg page header or confirming ADTS sync
   falls beyond the 8,192-byte probe (long metadata preamble,
   large first frame) classifies `kUnknown` and goes to the
   extractor that the probe exists to avoid. Fix seam: validate
   the Ogg capture pattern's page structure (version, header
   type, CRC position) or require it at a plausible offset,
   validate ADTS header fields, and fall back to the extractor
   when the demuxer yields no audio.

10. **`exitCodeOf` flattens the seam's status back into curl
    codes, including "HTTP error = clean end".** Lines 105–116:
    `HttpError` returns 0, so on Linux a radio station answering
    404/500 has its error page appended to the audio stream and
    is treated as a clean end with no reconnect
    (`NanoHls.cpp:193`), and an HLS segment answering 404 has
    its error body appended as media bytes while `fetchSegment`
    reports success (bytes arrived). The comment frames this as
    curl parity, but the seam now *knows* — flattening throws
    away the one signal that distinguishes "station ended" from
    "station refused", and makes Linux and Android diverge in
    body handling while claiming parity. Other statuses leak
    transport codes through as if they were curl exits
    (`CapReached` → 63, `Io` → 23, probed), so the loops'
    clean-end/timeout/drop trichotomy depends on each
    transport's numbering. Fix seam: return the `Status` (or a
    media-level enum) to the loops and let them decide; at
    minimum map `HttpError` to a drop, not a clean end.

## Medium-low

11. **`listFileLooksRight` opens whatever is at the path, and
    reads it once, short.** Lines 329–341: `open` without
    `O_NOFOLLOW` or `O_NONBLOCK` and no `S_ISREG` check —
    probed, a FIFO at the path blocks the open indefinitely
    (the menu worker thread, with its single-flight flag held);
    a symlink is followed to wherever it points. The head is a
    single `read` of up to 511 bytes with no short-read loop,
    and `listHeadLooksRight` runs `strstr` over it, so an
    embedded NUL before `#EXTM3U` hides the marker. A failed
    head-check leaves the downloaded file in place (only a
    non-`Ok` status unlinks, lines 366–370); today's callers
    unlink on false, but the function's own contract ("True
    only when…") does not say the file remains. `fetchList`
    also ignores `unlink` failure before the download and takes
    no cancel callback, so a list refresh cannot be stopped for
    its full 30 s. (The head-check's *acceptance* rules are the
    already-filed radio/IPTV finding; this is the file handling
    around it.) Fix seam: `O_NOFOLLOW | O_NONBLOCK` + regular-
    file check, read loop, unlink on every false path, and a
    cancel parameter.

12. **One header mixes pure rules, network and filesystem, in
    the `android::` namespace, and the m3u dialect is parsed
    three more times elsewhere.** Every includer — including
    `NanoIcyDemux.cpp`, which needs only the probe request and
    sniff — pulls in POSIX file headers and the whole Http seam
    (lines 36–47); the pure parsers cannot be used without the
    fetch functions' dependencies, and Linux code lives in
    `namespace android`. Meanwhile the list parsers in
    `NanoMenuIptv.cpp`/`NanoMenuRadio.cpp`, `NanoDiscs.h` and
    `NanoMenuMusic.cpp` each re-implement m3u line handling with
    different rules for relative URLs, whitespace and case than
    `resolveStationPointer` here, so a station list and a
    station pointer in the same dialect are read differently.
    Small contract gaps ride along: `askPlainIcy(nullptr)`
    dereferences its argument (lines 88–91) and duplicates the
    header if called twice; `request()` passes any timeout
    through unchecked (0 means no limit at the seam, negative
    is refused as `BadRequest`); `fetchText` always sends the
    IPTV user-agent, even
    for radio station pointers. Fix seam: split pure rules from
    fetch/file helpers, one m3u line parser, and validate the
    request fields at construction.

## Cleared

- `urlAllowed` is checked in both fetch entry points before the
  seam is called (scheme, length, quote, controls), and the
  firmware transport passes the URL as a single argv word, so
  no shell or curl-option injection through playlist URLs.
- Every fetch is bounded: text 15 s/8 MB, segment 20 s, probe
  8 s/8,192 bytes with a matching Range request, list 30 s/64 MB;
  a list download cut short or refused is unlinked and the
  caller keeps its cache (transport-failure arm).
- The no-`BANDWIDTH` variant rule, the live sequence-reset rule
  for ordinary windows, MP3-sync exclusion in the sniff (layer
  bits), and CRLF/trailing-whitespace handling in playlist lines
  behave as documented and as tested.
- No per-frame work, no globals, no shell anywhere in the file;
  the header-only inline shape matches the seam's other shared
  rules.

## Gaps

No network, device, or real playlist/station run: redirect,
LAN-target, fMP4/byterange/audio-rendition and sniff
consequences are assessed from the subject/caller/seam code, not
observed against live sources. The probe linked a canned seam
implementation, not either transport, so transport behaviour for
space-bearing or dot-segment URLs (which curl/libcurl may
normalise) is not established here. Whether any local service on
the device or a typical LAN acts on an unauthenticated GET was
not enumerated. Tip assessed by blob identity, not re-run at tip.
