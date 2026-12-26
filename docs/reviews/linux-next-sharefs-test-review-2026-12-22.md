# Adversarial review: `linux/src/thimsy-sharefs/tests/sharefs_test.cpp`

Queue base `373eaef6` (737 lines, 26 tests). At current linux-next tip
`b7f38abd` the file is 741 lines (+5/−1): the session's new `--gid`
argument is added to the fixture argv, asserted parsed, defaulted to
−1, and refused non-numeric/negative, and the FsCore fixture's gid
becomes 1003. Every finding below stands at tip; the gid additions
close only the gid-parsing shape, which did not exist at base.
Review only; no fixes.

Evidence: full read of the test and of every subject it links
(`Options`, `ShareTypes`, `Url`, `DavXml`, `FtpList`, `AttrCache`,
`FsCore`, `Backend.h`), the sharefs Makefile/CMakeLists, and the CI
wiring (`tests/run.sh cxx` → sharefs `make check`, ASan+UBSan with
leak detection; the workflow installs libcurl/libfuse3, so the
program also builds in CI). Deduped against the ShareMounts.cpp
review (unmount feedback, adopt identity, NFS port, signature
kind-blindness, hand-copied Nano contract) and the share_mounts_test
review (duplicate names, real ShareIo unrun, client lifecycle after
"probed", self-oracle wire constants on the session side, no count
floor in the session Makefile) — cited where they interact, not
re-raised. No local build, run, or mutation pass this time (see
Gaps); deletable-behaviour claims are by inspection of what the
assertions can observe.

Verdict: a well-aimed core suite — the session's exact argv, literal
error names and exit codes, percent-encoding, one rich PROPFIND
fixture, both FTP listing dialects, cache expiry/forget/trim, and
the spool-write/rename-over save pattern are each presented in a
shape that would break them, and it genuinely runs in CI sanitized.
The false confidence is at the boundaries the fake cannot express:
the fake server fails almost nothing and is more capable than either
real backend, the program half of sharefs (curl backends, FUSE glue,
main) executes nowhere, and server-controlled names are only ever
well-behaved — one encoded slash in an href produces a child name
with a slash in it, unpresented.

## Medium-high

1. **A WebDAV href can mint a child name containing `/` (or NUL), and
   no case presents one.** `hrefPath` percent-decodes each segment
   (`Url.cpp:167`), so `/dav/My%20Games/a%2Fb.iso` decodes to the
   path `/dav/My Games/a/b.iso`; `childNameOf` (`Url.cpp:172-188`)
   then returns `a/b.iso` as the "name" directly inside the
   collection, and `davChildren` (`DavXml.cpp:329-336`) filters only
   empty/`.`/`..`. The FTP side has `goodName` rejecting `/`, `.`,
   `..` for exactly this; the DAV side has no equivalent. Downstream,
   `readdir` hands FUSE an entry name with a slash, and the attr
   cache keys it as a nested path (`childPath`), so the phantom
   child is also lookupable as `/a/b.iso` while its parent folder
   does not exist. `%2e%2e` is filtered by the `..` check, but
   `%00` yields a name with an embedded NUL that truncates at every
   `.c_str()` boundary. The href cases (`:191-202`) present `%20`,
   `%25`, case-blind prefixes, deeper paths — never an encoded
   separator, which is the one encoding a server (or a file actually
   named with a slash on a case-blind server) can use to break the
   one-segment invariant `Entry::name` documents.

2. **The fake server cannot fail, so FsCore's error propagation is
   almost entirely unpinned.** `FakeBackend` (`:421-509`) has exactly
   one failure switch, `failUploads`. Never presented: `stat`/`list`
   failing in `lookup` (a listing error is returned as the lookup's
   errno, `:118-119` of FsCore.cpp — a permission-denied folder
   reports as the file's error), `read` failing mid-download in
   `open`-for-write/`truncate` (spool closed, error returned), a
   short read that is not EOF (`bufAtEnd` set from size alone,
   FsCore.cpp:285 — a server returning less than asked mid-file
   makes the handle believe EOF and later reads return 0 instead of
   re-asking), `makeDir`/`removeFile`/`removeDir`/`rename` failing
   (cache state after a failed rename is unasserted), and `space`
   succeeding: the fake always returns `-ENOSYS`, so the known-quota
   path, the `available = min(a, t)` clamp, the 30 s space TTL, and
   `noteWritten` invalidating cached space (FsCore.cpp:476-494,
   334) are all deletable green — `SpaceIsNeverZero` pins only the
   fallback constant. The one failure that is presented (upload)
   is asserted well; everything beside it is trust.

3. **The program half of thimsy-sharefs executes nowhere.** The suite
   links the seven core sources only (Makefile `CORE_NAMES`,
   CMakeLists `_core_sources`); `main.cpp`, `Curl.cpp`,
   `DavBackend.cpp`, `FtpBackend.cpp`, and `FuseGlue.cpp` are built
   in CI (libcurl/libfuse3 are installed) but never run by any test
   in the tree — this is the only test file in the directory. So
   unpinned: password-fd reading to EOF, the status/go handshake
   ordering, probe classification against real curl errors, TLS and
   `--insecure` curl options, WebDAV PUT/MOVE/DELETE/MKCOL request
   shapes (including the Overwrite header the rename contract rests
   on), FTP command paths and the delete-then-rename fallback, and
   every FUSE callback translation (chmod/utimens succeeding as
   no-ops, per FsCore.h). The session-side reviews already found the
   client lifecycle after "probed" untested end-to-end with a fake
   client; here the real client is the fake's counterpart — the two
   halves meet only in the argv fixture at `:47-53`, hand-copied
   from `fuseClient` with no parity check (the ShareMounts review's
   hand-copied-contract point, this side of it: at tip the session
   added `--gid` and this fixture had to be edited to match, which
   is the drift happening, caught by hand).

## Medium

4. **Concurrent writers and removal-while-open are unpresented, and
   the semantics are last-writer-wins by construction.** `writer()`
   returns the first spool handle for a path (FsCore.cpp:93-98);
   `OpeningAFileStillBeingWrittenSendsItFirst` opens a second handle
   but the first writer then writes nothing more, so the interleaving
   that loses data — both handles dirty, releases in either order,
   the earlier spool silently overwriting the later send — has no
   case. Likewise `unlink` of a file with an open writer (path
   cleared, dirty data discarded on release, FsCore.cpp:394-409),
   `unlink` of a not-yet-sent new file, `rmdir` of a folder
   containing only an unsent writer (the server listing is empty, so
   the folder is removed under the writer, whose flush then uploads
   into a missing parent), and rename of a folder with a writer
   inside it (only an exact-path writer is sent first,
   FsCore.cpp:437; the inner handle's path is rewritten and its
   flush lands at the new location — sensible, but unpinned) are
   all absent. These are the shapes two programs saving settings on
   one share actually produce.

5. **`create` and flag handling trust the caller completely, untested
   either way.** `FsCore::create` (FsCore.cpp:248-263) never checks
   existence or parent: creating over an existing server file starts
   an empty spool whose flush replaces the file whole; creating in a
   missing folder succeeds locally and fails only at flush. `open`
   ignores `O_CREAT`/`O_EXCL`/`O_APPEND` (a missing file with
   `O_CREAT` is `-ENOENT`; append positioning is whatever offset the
   caller passes). Whether libfuse's glue makes these unreachable is
   exactly the kind of precondition that belongs in a case or a
   comment; here neither the core contract nor the glue's filtering
   is pinned (finding 3).

6. **A folder larger than the cache cap defeats the cache entirely.**
   `putListing` inserts every entry then `trim` clears *everything*
   when attrs exceed `maxEntries` (AttrCache.cpp:59-63, 100-105),
   including the listing just stored. At the production cap of 8192,
   one folder with more entries than that — a full ROM set on a NAS
   is the plausible shape — makes every `getattr` in it re-list the
   whole folder from the server: the library-scan cost the cache
   exists to prevent, squared. `TooManyEntries` pins the clear-all
   behaviour at cap 4 across two listings but never a single
   over-cap listing, and no FsCore case counts `server.lists` for a
   large folder. Related unpinned cache edges: `forget("/")`
   (clear-all), lookup precedence when an expired attr sits over a
   fresh listing, and `put` overwriting a listing's entry.

7. **Options refusals sample one shape per rule.** Each descriptor
   is missing only all-at-once (`:92`), so dropping any one of
   fuse/status/go from the required check (Options.cpp, the
   `!probeOnly` block) stays green; the read-only-without-spool
   exemption is never presented (the no-spool case at `:94-97` also
   removes `--read-only`), so deleting `&& !o->readOnly` stays green
   and a read-only share would refuse to start. Duplicate options
   (last wins), a value that looks like an option (`--host --tls`
   consumes `--tls` as the host), fd 0, negative and huge fds, slot
   bounds (0, 100, −1), port 0/65535/−1, empty host, positional
   arguments, and `--tls=x` form are all unpresented; `usage()` is
   never called. The session writes well-formed argv today; the
   parser is the trust boundary for a hand-run probe, and its
   refusals are the contract.

8. **Parser tables have deletable rows.** HTTP: `classifyHttpStatus`
   409/410/501 and the 2xx/3xx boundaries, `errnoForHttpStatus`
   401/405/410/413/423 — deleting any stays green (`:117-133`
   samples about half of each table). Dates: `utcTime` validates
   ranges but not calendar validity, so 31 Feb normalizes through
   `timegm` to 3 Mar instead of returning 0 as the header's
   "out of range" promises; no invalid-day, leap-second (second=60
   is accepted), or two-digit-year boundary (69/70) case exists in
   `SharefsDav.Dates` or the FTP DOS years. `monthIndex` case
   insensitivity is relied on by FTP but never asserted directly.

9. **The DAV fixture's entity coverage is partly dead, and merge
   order is unpinned.** The quota fixture's `displayname` carries
   `&lt; &gt; &#233; &#x41; &bogus; &` (`:274`) but the parser
   stores no displayname and nothing asserts it — entity decoding is
   actually pinned only by `Tom &amp; Jerry` in the main fixture;
   `&quot;`/`&apos;`, invalid/surrogate/overflowing numeric
   references (the `appendUtf8` replacement path), and references
   longer than the 12-char window are unpresented. `propfindBody`
   is asserted by substring only (`:282-283`): dropping
   `resourcetype` or `getlastmodified` from the request, or
   `quota-used-bytes` from the quota body, stays green. Multiple
   propstats merging (later length overwriting earlier, collection
   from a 404 propstat, quota taken from the first response only,
   quota under a 404 propstat, available without used), duplicate
   hrefs in one multistatus (children listed twice), a
   `getcontentlength` that overflows u64 (entry listed as size 0,
   indistinguishable from an empty file), and truncated/unclosed
   XML are all absent; the proxied-prefix case asserts only the
   child count, not the names (`:263-264`).

10. **FTP listing dialects are sampled, not bounded.** MLSD: `sizd`,
    duplicate facts (last wins), a fact list without trailing `;`,
    names with a leading space or a `/`, invalid `modify` values,
    and `OS.unix=` variants beyond slink are unpresented; the dir
    size-zeroing is unasserted (the fixture dir has no size fact).
    LIST: DOS 12 AM/PM (only 3 AM/3 PM presented — the `h == 12`
    adjustment is deletable green), DOS year 69/70/99 boundaries,
    Unix names containing ` -> ` on a regular file, month-name case,
    the future-date boundary at exactly `now + 86400`, size overflow,
    LF-only listings and a final line without newline (every fixture
    line ends CRLF) are absent. `parseMlsdLine`/`parseListLine` are
    only reached through `parseListing`.

## Low

- `getattr` assertions omit gid (fixture sets uid == gid == 1000, so
  swapping them passes; tip's 1003 gid in the fixture still asserts
  no `st_gid`), mtime/atime/ctime, nlink, blksize, blocks, and the
  read-only directory mode 0555 (only the file's 0444 is pinned).
- Reads assert content only as `buf[0] == 'a'` over a homogeneous
  file: wrong-offset copies within the read-ahead buffer, backwards
  and random reads, a read larger than `readAhead`, zero-size read,
  reading from a write handle's spool, and stale buffer after the
  file changes under an open reader are unpresented. Write edges:
  sparse offset, overwrite-in-middle (pinned once via second
  handle), zero-size write marking dirty (an upload on release for
  no change), write to a read handle, invalid/0 fh for
  write/flush/truncate/getattr, double release.
- Rename edges absent: same-path rename, dir over non-empty dir
  (`-ENOTEMPTY` branch), rename to/from `/` (`-EBUSY`), unknown flag
  bits beyond exchange, `noReplace` with missing destination
  succeeding, backend rename failure leaving cache/handles as they
  were. `mkdir` over a file, `unlink`/`rmdir` of a missing path,
  and truncate-to-grow (zero-extension upload) are likewise absent;
  truncate is only ever shrink, and never through an fh.
- The fixture's `TearDown` ignores `rmdir` failure and `SetUp`
  trusts `TMPDIR`; a spool that cannot be created (missing dir,
  full partition) — `newSpool`'s error path, the one local failure
  every write depends on — has no case. FsCore destruction with a
  dirty handle (spool closed, data silently unsent) is unpinned.
- No count floor: the Makefile `unit` target sums whatever ran, and
  the gtest stand-in honours an inherited `GTEST_FILTER`, so a
  filtered-to-zero run passes — the share_mounts_test finding,
  repeated in this Makefile. CMake's `THIMSY_BUILD_TESTS` defaults
  OFF and CI never configures it; the Make path is the only gate.

## Checked / cleared

- Runs in CI, not skip-shaped: `tests/run.sh cxx` → sharefs
  `make check`, wildcard test discovery, ASan+UBSan with leak
  detection and halt-on-error; libcurl/libfuse3 present in CI so the
  program links too.
- The session contract is pinned literally where it matters: exact
  argv fields, password absent from argv, error names in Nano's
  order with exit codes 20+n asserted as numbers (not roundtripped),
  `--insecure` cleared without `--tls`.
- URL encoding is exact, including UTF-8 bytes, `#` in names, IPv6
  bracketing both ways, FTP explicit/implicit TLS scheme selection,
  and case-blind href prefix matching.
- The PROPFIND fixture genuinely covers prefix variety, CDATA,
  comments, 404 propstats, response-level status, collection
  detection, and >2^32 lengths; quota parsing and both propfind
  bodies are at least reached.
- FTP: MLSD case-insensitive facts, fractional modify, slink as
  file, unknown types skipped; Unix LIST with one-group layout,
  symlink arrow stripping, device lines skipped, last-December
  year rollover; DOS and ISO layouts.
- Cache: listing-answered Missing, expiry at the boundary,
  forget-subtree with a neighbour kept (`/a b` vs `/a`), trim
  expired-first then clear-all.
- FsCore: folder-at-a-time attribute filling counted exactly,
  read-ahead request counting, temp-file-rename-over save pattern,
  rename/open of a still-being-written file sending first,
  truncate-on-open sending empty, failed upload as the close error
  with no handle leak, non-empty rmdir refused without reaching the
  backend, rename type rules, read-only refusal matrix, unknown
  space never zero.

## Refactors, in leverage order

1. Reject DAV child names that are not one segment (`/`, NUL, `.`,
   `..` after decoding) in `davChildren`, mirroring FTP's
   `goodName`; add `%2F`/`%00`/`%2e%2e` href cases.
2. Make `FakeBackend` failure-capable per operation (stat/list/
   read/makeDir/remove/rename/space, plus short-read-not-EOF) and
   pin FsCore's propagation, cache state after failures, and the
   known-quota statfs path with clamp/TTL/invalidation.
3. Give the program half a seam test: password-fd/status/go
   handshake and probe against a loopback fake, DAV/FTP request
   shapes recorded from the curl layer, FUSE glue translations —
   or state in the README which of these only a device run covers.
4. Present the multi-writer and removal-while-open shapes
   (interleaved dirty writers, unlink/rmdir/rename around open
   handles) and pin or change the last-writer-wins outcome.
5. Cap the cache by listing as well as attrs (or keep an over-cap
   listing and drop only attrs), with a >cap single-folder case
   counting backend lists.
6. Table-complete the parsers: every HTTP status row, calendar-
   invalid dates, DOS 12 AM/PM and year boundaries, LF-only
   listings; assert `propfindBody` exactly; make the entity fixture
   assert something the parser stores.
7. Options refusal matrix (each descriptor alone, read-only without
   spool, duplicates, bounds) and a count floor / cleared
   `GTEST_FILTER` in the Makefile unit target.

## Gaps

Static review only: the fetched sources were read as plain text and
not built, run, or mutation-tested in this pass, so pass counts and
deletable-behaviour claims rest on inspection of the assertions
against the subject code, not on executed mutations. Tip was
assessed by diff of the test file; subject-side tip changes beyond
the `--gid` option were not re-read. No device, server, or FUSE
mount was exercised; real WebDAV/FTP server dialect behaviour is
argued from the parsers, not observed. Dedupe is by prior report
text.
