# Adversarial review: `linux/src/thimsy-sharefs/src/DavXml.cpp`

Date: 2026-12-22 · Review #473 · Review only, no fixes
Reviewed at queue base `373eaef6` (372 lines, blob `5f6100e51`,
verified on the laptop review branch at `ee04e9aa0`, clean tree).
The blob is identical at linux-next tip `37b9da6ac`, so every
finding stands at tip. Evidence: full read of the file and
`DavXml.h`, its only production caller `DavBackend.cpp`
(probe/stat/list/space), the `Url.h`/`Url.cpp` href seam
(`hrefPath`, `childNameOf`), `ShareTypes.h/.cpp` (`Entry`,
`monthIndex`, `utcTime`), the `Curl` body-limit default, and the
DAV cases in `tests/sharefs_test.cpp` (`SharefsUrl.Hrefs`,
`SharefsDav.*`). A local probe was built from the exact base
copies of `DavXml`/`Url`/`ShareTypes` (g++ -O2, plus an
ASan+UBSan build) and run against the inputs quoted below; no
device, FUSE mount, or real WebDAV server was exercised.
Deduped against PR #160: the sharefs test review (a `%00` href
minting a child name with an embedded NUL; duplicate hrefs
listed twice; an overflowing `getcontentlength` reading as size
0; entity/propfind-body coverage gaps; `utcTime` normalizing
31 Feb) and the FsCore review (list-then-DELETE window, statfs
failure caching) — cited where they interact, not re-filed. One
correction to the test review, verified by probe: an `a%2Fb`
href does **not** mint a slash name today — `childNameOf`
rejects any decoded rest containing `/`, so that entry is
dropped; the NUL half of that finding stands. No prior PR #160
report covers `DavXml.cpp` itself (absence-checked on the
review branch).

## Verdict

The shape is right for the image it runs on: a small pure parser
with no XML library, local-name matching so any DAV prefix
works, the five named entities plus numeric references and
CDATA decoded, comments/PIs/declarations skipped, properties
taken only from a propstat the parser believes succeeded, and
strict `parseU64` (overflow and trailing junk rejected, never
wrapped). Against a well-behaved server — the fixture's shape —
it is correct, and there is no entity-expansion surface:
unknown references stay literal, so no XXE/billion-laughs.

The weakness is that tolerance has no floor. The parser never
checks that the document *is* a multistatus (root, balance,
closure), never bounds its input or its work (two quadratic
scans on server-controlled bytes), treats a missing or
unparseable propstat status as success despite the header
promising the opposite, and `davChildren` guesses the
collection's identity from the first entry with no way to say
"this listing did not parse" — every failure shape collapses
into a successful, possibly empty or partial, directory
listing. For a FUSE backend, a silently partial listing is the
dangerous answer: it is what sync tools and the `rmdir`
emptiness check act on.

## Medium-high

1. **Unbounded, quadratic parsing of server-controlled bytes.**
   `DavBackend::propfind` sets no `Curl::Request::limit`, so the
   body is capped only by `SIZE_MAX` (`Curl.h:49`), and the
   parser itself caps nothing: stack depth, `text_`, entry
   count, and href length all grow with the body. Worse, two
   scans are quadratic. `Reader::end` (`:234-238`) walks the
   whole element stack looking for a match, so *n* nested opens
   followed by *n* stray closes is O(n²) string comparisons;
   `decodeText` (`:75`) runs `find(';')` from every `&`, and the
   12-char window is checked only *after* the scan, so a text
   chunk of `&` with no `;` rescans to the end at every step.
   Probe (plain -O2, this VM): a 280 KB body of 40,000 `<a>`
   plus 40,000 `</b>` took **28.9 s** of CPU (10k/20k/40k:
   1.2 s/7.1 s/28.9 s); a 1 MB href of `&` took **26.1 s**
   (200k: 0.64 s). 200,000 well-formed responses (8 MB) parse
   fine and are all retained. The server is user-configured,
   but it is still a network peer — a compromised or shared
   host, a captive portal answering PROPFIND, or plain HTTP
   with a MITM — and the cost is paid again on every probe,
   `stat`, `readdir`, and `statfs`, with no parse timeout once
   the transfer ends. On the handheld this pins a core and
   wedges the mount. Bound the body at the caller, cap
   depth/entries/text, check the `;` window before scanning
   (search at most 13 chars), and match closing tags against
   the stack top (or a depth-indexed set) instead of scanning.

## Medium

2. **A truncated or non-multistatus document is a successful
   partial listing.** `run()` returns `multistatus_` — true if
   a `multistatus` start tag appeared *anywhere* (`:221-222`).
   There is no root check, no balance/closure check, no
   requirement that `response` elements sit inside the
   multistatus, and EOF mid-document is indistinguishable from
   a clean end. Probe: a listing cut off inside the third
   response returns true with the first two entries, and
   `davChildren` returns the one complete child — `list()`
   reports success with a silently incomplete directory.
   `<html><body><multistatus>…` parses as a multistatus, a
   `response` before the multistatus is collected, and a
   `response` inside a `<!DOCTYPE … [ … ]>` internal subset
   becomes a real child (`<!` is skipped only to the first
   `>`, `:174-177`), because the subset's contents are then
   tokenized as markup. Transport truncation is caught by
   curl, but a buggy or hostile server can end a chunked body
   cleanly mid-XML. Downstream, a partial listing is acted on
   as complete: `lookup` reports present files missing, sync
   tools delete the "missing" side, and FsCore's `rmdir`
   emptiness check (FsCore review, finding 6) sees an empty
   folder and issues the recursive WebDAV DELETE. Require the
   root element to be `multistatus`, responses to be its
   children, and the document to close cleanly; anything else
   is `-EIO`, not a shorter listing.

3. **A missing or unparseable propstat status counts as
   success, and quota is taken from failed responses.**
   `DavXml.h:21-22` promises "a property counts only from a
   propstat whose status is 2xx", but `end()` merges when
   `propstatStatus_ == 0` (`:258`), and `statusCode` (`:111-117`)
   returns 0 for anything that is not `<token> <digits>` — so
   `<status>404 Not Found</status>` (no HTTP version) merges
   the very properties the server said it lacks. Probe: that
   shape yields `collection=true, length=999` from a 404
   propstat; a propstat with no status at all (the fixture's
   café entry relies on this leniency) likewise merges. The
   same laxity reaches quota: `merge()` (`:275-279`) does not
   check `cur_.ok`, so quota is taken from a response whose
   own status is 404, and because `known` then locks, a later
   complete answer is ignored — probe: available=100, used=0
   from the 404 response wins over available=50, used=7 from
   the good one, so `space()` reports a wrong total as fact.
   (`probe()` and `space()` in `DavBackend.cpp` likewise never
   check `entries[0].ok`; that half belongs to the DavBackend
   review, but the parser is where the status is lost.) Parse
   the status strictly, merge only on an explicit 2xx (or
   document and test the missing-status leniency as a dialect
   choice, not an accident of `== 0`), and take quota only
   from an `ok` response, preferring a complete
   available+used pair over locking in a half answer.

4. **`davChildren` guesses the collection, and cannot say
   "unrecognized".** When no href matches `collectionPath`,
   the first entry is assumed to be the folder itself
   (`:325`) — the proxy-rewrite fallback. It never checks that
   entry is `ok`, is a collection, or even has an href, and the
   match test that suppresses the fallback (`:320`) counts
   not-`ok` entries. Probe shapes: a rewritten-prefix listing
   whose server omits the self entry (first entry is a child)
   returns an empty listing, successfully; one 404 entry under
   the requested path suppresses the fallback for a rewritten
   listing, also empty-success; and a listing for a wholly
   different collection (redirect followed to a sibling folder)
   is presented under the requested path — names, sizes, and
   mtimes of another folder in the mount, while opens/deletes
   by those names act on the requested folder. The deeper seam
   problem: `davChildren` returns a bare vector and `list()`
   returns 0 for all of these, so "empty folder", "hrefs in a
   shape we don't understand", and "wrong folder" are the same
   answer to FUSE. Give the fallback its preconditions
   (first entry `ok` + collection + non-empty href; match test
   over `ok` entries), and give `list()` an error channel for
   a multistatus whose hrefs match neither the requested path
   nor a plausible self entry.

5. **Namespace- and structure-blind property capture, with
   sticky merges.** `localName` strips any prefix and no
   namespace URI is ever checked, so `<x:multistatus
   xmlns:x="urn:evil">` with `x:response`/`x:href`/
   `x:getcontentlength` parses exactly like DAV (probe). The
   server controls its own listing, so this is not a privilege
   boundary — the real cost is collision: extension properties
   in foreign namespaces that share a local name
   (`getcontentlength`, `collection`, `quota-available-bytes`)
   are indistinguishable from DAV's, and capture is not scoped
   to `propstat/prop` either — `getcontentlength` anywhere
   inside a response writes `props_` (`:249-256`), `collection`
   needs only a `resourcetype` parent anywhere (`:229-230`).
   Merges are sticky and order-dependent: `collection` only
   ever turns true, so a second 200 propstat saying
   `<resourcetype/>` with a length still yields a collection
   of size 0 (probe); duplicate `href`/response `status` are
   last-wins; and the single shared `text_` buffer, cleared on
   every start tag (`:220`), means text split by a nested
   element is silently truncated — `<href>/dav/<b>x</b>y</href>`
   yields href `y` (probe). Track the element path
   (`multistatus/response/propstat/prop/…`) and capture only
   there, keep text per element (or reject nested markup in
   leaf values), and decide duplicate/contradictory propstats
   explicitly instead of by merge order. Checking the DAV:
   namespace URI, not just the prefix, is the complete fix;
   path-scoping alone removes most collisions.

## Low

- `parseHttpDate` feeds server text to `sscanf("%d")`
  (`:352-368`): an out-of-range day/year is technically UB on
  conversion overflow (glibc clamps/wraps; probe returned 0
  via `utcTime`'s range check, but that is the libc's mercy,
  not the code's). Trailing junk after the date is accepted,
  the weekday name is never validated, and an RFC 850 date
  with a four-digit year is accepted. `utcTime`'s
  31-Feb-normalizes behaviour is already filed in the test
  review. mtime is server-asserted anyway; the overflow is
  the only part worth fixing, with bounded conversions.
- The XML encoding declaration is ignored. A UTF-16
  multistatus (some IIS configurations) is not recognized at
  all — probe of the tokeniser shape: NUL-interleaved names
  never equal `multistatus`, so `probe()` reports "not
  WebDAV" for a working share. Non-UTF-8 href bytes
  (ISO-8859-1 servers) pass through raw into entry names:
  byte-consistent for re-encoding into URLs, invalid UTF-8
  for the UI. At minimum, detect UTF-16 BOMs and say so.
- Numeric character references with long leading zeros
  (`&#0000000000060;`) exceed the 12-char window and stay
  literal, so a valid href decodes to the wrong name; control
  characters via reference or percent-encoding (`%1b%5b31m…`,
  probe) reach entry names raw — terminal-escape injection
  wherever names are logged or listed in a terminal, sibling
  to the already-filed `%00` name.
- Quota sentinels: servers that answer
  `quota-available-bytes` as `-1`/`-3` for unlimited/unknown
  (ownCloud/Nextcloud family) fail `parseU64`'s digit check,
  so quota reads as unknown and `statfs` falls back — safe,
  but a share with real quota reporting through a sentinel
  dialect never gets space figures. And `DavBackend::space`
  computes `available + used` in u64 with no clamp; two
  near-max values wrap to a tiny total (caller side, noted
  here because the parser happily supplies both).
- `propfindBody` is exact and static — no injection surface —
  but it requests no `displayname`, so names come only from
  href decoding; that is the design, and the reason the
  href-shape findings above matter as much as they do.

## Checked / cleared

Entity handling is single-pass (no double-decode:
`&#38;#60;` stays `&#60;`), unknown references stay literal,
`appendUtf8` replaces NUL/surrogates/out-of-range with U+FFFD,
and there is no DTD entity expansion to abuse. CDATA, comments,
PIs, and quoted attribute values containing `>` are tokenized
correctly; a well-formed 404 propstat is skipped (the fixture's
shape); `parseU64` rejects overflow, signs, and trailing junk;
`.`/`..` children are filtered and, per the probe above,
`%2F` cannot mint a slash name. The pure-core seam is the right
one — no curl/FUSE types leak in, dates are shared with FTP
through `ShareTypes`, href interpretation is shared through
`Url` — the findings are about what the seam *accepts*, not
where it sits. The one architectural gap is the missing error
channel in finding 4: the core cannot express "listing did not
parse", so the backend cannot either.

## Refactors, in leverage order

1. Bound the work: body limit on the PROPFIND request,
   depth/entry/text caps in the parser, `;`-window checked
   before scanning, closing-tag match without a stack scan.
   Add the two quadratic shapes as regression cases with a
   time budget.
2. Validate document shape: root is `multistatus`, responses
   are its children, clean EOF; truncated/foreign documents
   are `-EIO`, never a partial listing.
3. Status discipline: strict status-line parse, merge only on
   explicit 2xx (or a documented, tested missing-status
   dialect), quota only from an `ok` response and only as a
   complete pair.
4. `davChildren` preconditions plus an error channel through
   `Backend::list`, so empty/unrecognized/wrong-folder stop
   being the same successful answer.
5. Path-scoped capture (`multistatus/response/propstat/prop`),
   per-element text, explicit duplicate/contradiction rules;
   namespace-URI checking if the dialect cost is acceptable.
6. Small: bounded date conversions, UTF-16 BOM detection,
   control-character rejection in child names alongside the
   filed NUL case, quota sentinel handling, clamped
   `available + used`.

## Gaps

Probe-verified on this VM from exact base copies; no real
WebDAV server (Apache mod_dav, SabreDAV/Nextcloud, IIS,
Synology) was run, so which dialect shapes in findings 3–5
occur in the wild — naked status lines, omitted self entries,
sentinel quotas, UTF-16 — is argued from the code and RFC
shapes, not observed. Timing numbers are this VM's, not the
handheld's; the quadratic scaling, not the absolute seconds,
is the finding. `DavBackend.cpp`, `Curl.cpp`, and `Url.cpp`
were read only at the seams this file touches; their own
reviews are still in the queue. Dedupe by prior report text.
