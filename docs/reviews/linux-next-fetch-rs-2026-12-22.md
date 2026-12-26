# Adversarial review: `installer/engine/crates/thimsy-engine/src/fetch.rs`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (1,065 lines). The file is
byte-identical at current linux-next `5567085d`, and PR #164
(`af0ddc04`) does not touch it, so every finding stands at tip and
survives #164.

Deduped against PR #160: the self-asserted `.ok` marker as a sibling
of the flash-integrity HIGH (main adversarial review), `job.rs`
deleting downloads before last use / space accounting re-deriving
fetch's decisions / a corrupt folder or bundled package shadowing
cache and download / catalog path components joined unsanitised, and
`catalog.py` duplicate-path collapse are cited, not re-raised. What
follows is this file: package discovery heuristics, the cache and its
markers, and the download/resume state machine.

Evidence: static review of the file, its callers in `job.rs`, the
separate HTTP suite `src/tests/fetch_http.rs` (377 lines, 12 tests:
resume, ignore-Range, cut, stall, wrong-offset, changed-file,
404, hash mismatch, package download/keep/forget), and `util`
(`write_atomic`, `copy_exact`). No code executed, no live server.

## Architecture verdict

Three subsystems share one file and one cache directory: discovery
(`find_in`/`picked_package`/`package_in_folders`, `:31-365`), cache
identity (`is_verified`/markers, `:368-541`), and transfer
(`fetch`/`download`, `:543-822`). The transfer core is genuinely
careful — Range resume bound to a sidecar (`url`+sha+size+etag),
wrong-offset refusal, oversize discard, hash check before rename,
changed-between-pieces restart-once, 404 not retried, fruitless-
attempt accounting. The weaknesses are at the joins: markers are
written at points that don't commit the bytes they describe, the
package path (unknown size, no hash) inherits a state machine
designed for known-size hashed artifacts and loses most of its
guarantees, and discovery identity is name/size heuristics whose
failure mode is silently choosing the wrong file or none.

## Medium-high

### 1. The verified marker is written before the bytes are committed under the name it describes

`verify` (`:441-455`) hashes the file it is given and then writes
`<file>.ok` — the marker for the *destination* name — regardless of
which path was hashed. Both callers hash a staging file and rename
afterwards: import (`:465-471`, hashes `<file>.import`, then
`rename(tmp, dest)`) and download (`:570-576`, `check(&partial)`
hashes `<file>.partial`, then `rename(partial, dest)`). If the
rename fails (cross-device workspace move, AV/indexer lock on
Windows, permissions) or the process dies between marker and
rename, the cache is left with a fresh marker and whatever `dest`
already was. When a same-size corrupt `dest` was already there —
exactly the state `get`'s present-but-unverified branch (`:473-480`)
exists for, and reachable whenever the import branch is taken first
— the next `get` sees size + marker match in `is_verified`
(`:431-439`) and returns the corrupt file as verified, forever;
nothing rehashes on a cache hit. The marker must be the commit
record of the rename, not of the hash: rename first, then mark (the
order `download_package` already uses at `:514-518`), or hash `dest`
after renaming. (The marker being self-asserted at all is the known
sibling finding; this is the ordering making it assert bytes that
were never installed.)

### 2. Unknown-size package downloads are unbounded in bytes and in time

For a package, `size`/`sha256` are `None` (`:503-512`), so the only
byte cap is the server's own `Content-Length` (`:713-718`): absent
or unparseable, `info.size` stays 0, `total` is 0, and the read loop
(`:738-752`) writes until the server stops or the disk fills —
chunked encoding, a lying/absent length, or a hostile/broken mirror
turns a ~hundreds-of-MB package into a fill-the-workspace-volume
download, with the space check (done earlier, against
`approx_size`) already behind it. Time is likewise unbounded: the
60 s timeout is per-read (`:662-663`), progress resets the
fruitless counter (`:594-597`), and there is no overall deadline or
minimum rate, so a server trickling a byte every 59 s holds the
build indefinitely — for known-size artifacts too, where the byte
cap exists but a multi-GB part at that rate is years. `tries >= 100`
(`:602`) bounds attempts, not duration. A cap derived from
`approx_size` (with headroom) and a stall-rate floor are the missing
bounds; neither needs the exact size.

### 3. Resume can splice two versions of a package; the sidecar is updated before the truncation it describes

Three windows, all closed for artifacts by the final sha256 (plus
restart-once) and open for packages, whose only check is the
caller's manifest open after `download_package` has already written
the `downloaded` marker (`:514-518`):

- On a 200 answer to a resume request, the new etag/last-modified/
  size are written to the sidecar (`:723-727`) *before*
  `File::create(partial)` truncates (`:731`). Die between them and
  the partial holds the old version's bytes under the new version's
  identity; the next run sends `Range: bytes=<old len>-` with
  `If-Range: <new etag>`, gets a correct 206 for the new file, and
  appends its tail to the old head.
- `changed` (`:691`) compares only etags, and only when both sides
  sent one. A server that sends `Last-Modified` but ignores
  `If-Range` (or a file replaced within the same one-second
  last-modified granularity, same size) splices silently.
- `have == info.size` returns success without contacting the server
  (`:657-659`): a complete-length partial of a since-replaced
  package is accepted as the current one.

Recovery exists — manifest failure makes `job.rs` forget the
package and the next run re-downloads — but it costs a full
re-download and reports a corrupt-package error for what was a
server-side update. Truncating before publishing the sidecar, and
comparing last-modified as well as etag, close the first two.

### 4. Cached package parts have no identity; a partial set can mix releases

`cached_package` (`:368-383`) and the `download_package` fast path
(`:498-502`) trust `<file>.ok == "downloaded"` plus existence — no
size, no URL, no release. Parts are fetched and marked one at a
time (`:496-520`), so an interrupted multi-part download leaves
part 1 of release N marked done; if the catalog then moves (a
`latest` URL, a new release with the same part names), the retry
keeps part 1 and downloads parts 2.. of release N+1. The spliced
tar fails its manifest check and `forget_package` clears all of it,
so the user pays a full re-download and a corruption error for an
update. The same applies whole: a cached package is never
revalidated against a changed catalog entry, so a re-published
package under the same file name is shadowed by the cache until
something else deletes it. Recording the URL (and size once known)
in the marker — the sidecar already has both — makes staleness
detectable.

## Medium

- **Discovery identity is size-or-name, and the wrong answer is
  silent.** A single-file package whose size equals the firmware
  container or any part size is classified as firmware and excluded
  by `picked_package` (`:69-81`, `:160-168`); the numbered-part
  rescue (`package_stems`) doesn't cover the unnumbered case, so
  picking exactly the right file finds no package and falls through
  to folder/cache/download. Symmetrically, `find_unpacked`
  (`:55-63`) accepts the first picked file of exactly the container
  size under any name, and `find_in` (`:31-44`) the first same-name
  same-size file in import order — a stale or wrong same-size file
  wins over the right one later in the list, and the failure
  surfaces as a hash mismatch with no fall-through to the next
  candidate.
- **Mixed-stem part sets are accepted when the count is complete.**
  The different-files check in `picked_package` only runs when
  parts are missing (`:210-220`); picking `a.tar.001` + `b.tar.002`
  (two different packages) yields a complete 1..2 set and is
  returned as one package, to fail later as a corrupt tar. The
  browser-rename case this leniency exists for is same-stem modulo
  ` (1)`; two unrelated stems are not distinguished from it.
- **Folder discovery prefers stale over current and incomplete over
  nothing, silently.** `package_name` (`:259-262`) matches any
  release (`Thimsy-<anything>-<device>-<profile>.tar`), the first
  folder with exactly one match wins (`:268-334`), and an
  incomplete part set is simply not a candidate (`:306-314`) — so a
  folder holding last release's whole `.tar` plus this release's
  `.tar.001` (still downloading) silently installs the old release,
  and a folder with only a cut-short part set looks empty rather
  than naming the missing part the way `picked_package` does.
- **Duplicate part numbers next to the picked parts resolve by
  directory order.** `next_to` (`:196-208`) `or_insert`s the first
  `pack.tar.002` seen across the picked parts' folders; with copies
  in two folders (one stale/corrupt), which is used depends on
  `read_dir` order, and the picked-parts duplicate check
  (`:181-194`) doesn't apply to found ones. Entry errors during the
  scan are swallowed (`flatten()`), so an unreadable folder reads
  as "part not there".
- **`Content-Range` end is never parsed** (`:773-779`): a 206 whose
  end precedes its start, or whose range length disagrees with the
  body, is accepted as long as start/total match and the byte count
  lands on total. Conversely the valid `bytes N-M/*` form fails to
  parse, discards the partial, and restarts from zero — resume is
  lost against servers that don't know the total, and the discard
  counts as a fruitless attempt (`:594-597`).
- **No URL policy.** Catalog URLs are fetched as given: `http://`
  is accepted (artifact sha256 still protects content; package
  integrity rests on its self-asserted manifest), redirects are
  ureq's defaults with no scheme/host restriction stated, and
  `file://` (`:628-631`) is a raw path strip — no percent-decoding,
  no host handling, `file:///C:/...` doesn't work on Windows. A
  `file://` source longer than the artifact size is silently
  truncated to size by `copy_exact` and then hash-checked, so an
  over-long file that happens to share the prefix passes as the
  artifact (harmless given the hash, surprising as semantics).
- **Retry policy ignores the server's signals.** 429/503 are
  retried on the same 2 s×fruitless schedule with no `Retry-After`
  (`:602-605`), 401/403 burn all three fruitless attempts per URL,
  and the sleep is uncancellable — as is the whole transfer: no
  cancellation check in the read loop or between attempts, so
  stopping a build waits out the current read timeout plus sleeps.
- **Staging files are predictable and left behind.** `<file>.import`
  (`:463`) is created with `File::create`, following a pre-planted
  symlink in the cache dir (the workspace is user-writable;
  `write_atomic` in `util` already refuses exactly this for
  markers). A failed import verify leaves the `.import` file in the
  cache permanently; `forget_package` (`:528-538`) removes package
  and marker but not `.partial`/sidecar/`.import`, so "forget"
  doesn't return the cache to a clean state.
- **In-file tests cover discovery, not cache identity.** The three
  tests (`:843-1065`) pin `picked_package` thoroughly and
  `package_in_folders` for one happy path plus the two-packages
  error; `cached_package`, `forget_package`, `is_source_file`,
  `find_unpacked`, marker ordering, and stale-cache behaviour have
  no tests here, and `fetch_http.rs` has no etag/last-modified,
  416, chunked/no-length, redirect, multi-URL fallback, or
  multi-part package case — i.e. findings 1–4 are all in untested
  territory.

## Medium-low / low

- `part_number` accepts any ≥3-digit extension (`:97-104`), so
  `notes.2026` is part 2026 of `notes`; a picked set including it
  goes down the parts path and fails or scans folders for
  `notes.001...`. Width is preserved by `next_part` but missing-
  part names are always formatted `%03d` (`:227`), misnaming parts
  in a 4-digit set.
- `package_in_folders` error names only the first file of each
  candidate (`:320-329`), so two part-sets are reported by their
  `.001` names — readable, but the counts/sizes that would let the
  user choose aren't shown.
- `Cache::new` (`:410-420`) `create_dir_all`s through symlinks with
  no check the result is a directory it owns; two engines sharing a
  workspace cache race on `.partial`/`.import`/markers with no lock
  (workspace locking is `job.rs`'s, cited there).
- Progress for unknown-size downloads reports `total = 0`
  (`:734-749`), and the import copy of a package-sized file reports
  against the artifact size even when the source is longer.
- `download`'s 206-without-a-range-request path: `resumed` true
  with `have == 0` opens the partial with append-but-no-create
  (`:728-729`) and errors if it doesn't exist, burning a fruitless
  attempt on a server quirk.

## Checked / cleared

Range resume identity (sidecar url+sha+size, wrong-offset and
changed-file handling for artifacts), oversize-body discard,
short-body detection against known total, 404/410 not retried and
falling through to the next URL, hash-mismatch error code preserved
through `fetch` (`:609-612`), import size+hash before rename,
`picked_package` gap naming with the listed-cap, folder two-package
refusal, and the `fetch_http.rs` suite's coverage of stall/cut/
ignore-Range. `Accept-Encoding: identity` is set so resume offsets
are in stored bytes (a server that gzips anyway would desync
`done` from `total` and be discarded as oversize — safe, if
wasteful).

## Refactors, leverage order

1. Make the marker the commit record: rename into place, then mark;
   never mark a staging path. Record URL+size in the package marker
   and revalidate cached parts against the catalog entry.
2. Bound the package transfer: byte cap from `approx_size` with
   headroom, overall deadline / minimum-rate stall detection, and
   a cancellation check in the read loop and retry sleep.
3. Publish resume identity only after the partial matches it
   (truncate before sidecar write on 200; compare last-modified;
   don't accept complete-length partials for packages without a
   validator check).
4. Discovery: fall through to the next candidate on hash failure,
   require one stem (modulo browser suffix) for a complete part
   set, prefer the catalog-named/newest folder package and name
   incomplete sets instead of ignoring them.
5. Tests for the joins: marker/rename failure, stale cached part
   mixing, chunked unknown-size cap, etag/last-modified splice,
   multi-URL fallback, multi-part package interruption.

## Gaps

Static review only; no code executed and no live/mirror server
behaviour observed (redirect and gzip handling are ureq defaults
as configured, not exercised). Caller recovery via
`forget_package` is from `job.rs` at base. Dedupe by prior report
text.
