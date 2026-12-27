# Adversarial review: `nano/NanoOtaCheck.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (786 lines, plus the 117-line header).
The file is byte-identical at current linux-next tip `b7f38abd` and on
PR #164 (`af0ddc04`), so every finding stands at tip and survives #164.

Deduped against the `NanoMenuOta.cpp` review: the unsigned package
itself (the flasher checks images against the package's own manifest),
the Linux confirm-not-bound-to-bytes gap, detached workers capturing
`this` with no cancellation callback in the seam, and the confirm
screen rendering package-controlled version/partition text unsanitised
are cited there and not re-raised. This file is the other half: the
storage-media unpack that is live today, and the online check/download
behind `kOnlineOtaEnabled = false` (`NanoOtaCheck.h:44`), which is
latent until Thimsy has its own update server — the findings against it
are what enabling it would ship.

Evidence: full read of the file and header, the Updater seam
(`platform/seams/Updater.h`), the firmware implementation that forwards
to these functions, `NanoMenuOta.cpp`'s call sites, the feature switch
(`nano/cmake/features.d/otacheck.cmake`, refused on Linux), and
`NanoOtaVersion_test.cpp` (the only test that touches this code, and it
covers only the header's version compare). A standalone probe of
`otaCompareVersions` confirmed the edge cases cited. No build or device
run; `/system/bin/unzip` behaviour is from the tree's own docs
(CU-ESDE-THEMES-3: AOSP ziptool, and nanoarc differs from it by skipping
links and unsafe names), not measured.

## Verdict

The live half — unpacking a storage-media zip into the private package
folder — has the right shape: member names checked, leaves created
`O_CREAT|O_EXCL|O_NOFOLLOW` at 0600, a space pre-check with margin,
cancellation in the write sink, cleanup on failure. Its weaknesses are
arithmetic and verification: the space check can be wrapped, the member
table is unbounded, and "the folder is private and empty" is asserted
by calls whose results are never read. The latent online half is
weaker than the live half in exactly the wrong direction: the network
package — the one an attacker can actually supply — bypasses the
hardened unpacker entirely and goes through external `unzip -o`, the
download URL is handed to curl as an unguarded argument, and the
hand-rolled JSON scan can select entries from outside the response
array or report a malformed manifest as "no update".

## Medium-high

### 1. The online download bypasses the hardened unpacker

`otaUnpackPackage` (`:697-775`) is careful, and the storage-media flow
uses it. `otaDownloadAndStage` does not: after downloading it runs
`/system/bin/unzip -o <zip> -d /data/gammaos_ota/package` (`:616-626`)
and checks only that `manifest.json` exists (`:639-646`, following
symlinks). Everything the unpacker guarantees is absent on the network
path: no `safeMemberName` (absolute/`..` members are ziptool's problem,
and the tree's docs note nanoarc had to add link/unsafe-name skipping
that unzip does not do), no `O_EXCL` (`-o` overwrites, so duplicate
members last-wins instead of failing), no space pre-check or margin
(a zip bomb fills `/data` until the write fails), no 0600/0700
creation modes (the package dir is made by `mkdir -p` at default mode,
so the header's "private, root-only folder" does not hold), no
cancellation, and a `manifest.json` that is a symlink to elsewhere
satisfies the only verification. Two unpack implementations for the
same package format, with the unhardened one facing the network, is
the architectural finding; the fix is to download and then call
`otaUnpackPackage` on the result.

### 2. The download URL is an unguarded curl argument, and nothing binds the bytes

`info.url` comes from the server JSON and is passed as the last argv
element with no `--` and no scheme check (`:530-536`); the check's URL
is built the same way from the `lineage.updater.uri` override template
and unescaped device/variant properties (`:291-333`). A URL beginning
with `-` is parsed by curl as options — `--config=<file>` alone lets
the response (or a file already on storage) supply further options,
including output and upload targets, running as Nano. Schemes are
unrestricted: `file://` reads a local file as the "manifest" or the
"package", and `-L` happily redirects the HTTPS manifest's download
to plain HTTP. Integrity is size-only (`:603-610`): the API's `id`
field (documented in the header, `:24`) is never parsed, so there is
no hash to check even if the server sends one, and `size` itself is
optional — absent or zero disables the only check. The unsigned
package is a known gap (deduped above); this is the transport half:
enabling online OTA as-is lets a network attacker or a compromised
mirror substitute the package over HTTP, and lets the manifest itself
steer curl. Both URLs are also logged verbatim (`:310`, `:483-485`,
`:589`), so a signed download URL's token lands in the log.

### 3. The unpack space check wraps, and the member table is unbounded

`total += m.e.uncompressed_length` (`:720`) is unchecked `uint64_t`
addition over attacker-declared lengths: a central directory declaring
entries that sum past 2^64 wraps `total` small, `total + margin`
(`:743`) wraps with it, and the pre-check passes a package that then
writes until `/data` is full (the write failure does clean up, after
filling the partition the margin was meant to protect). The same
declared total drives progress (`s.done * 100 / s.total`, `:692`),
which overflows for totals above ~1.8e17. Separately, every member is
pushed into `members` with its name (`:708-722`) with no count or
name-bytes cap and no cancellation poll during enumeration — the
cancel callback is only consulted inside the write sink (`:683`), so
a zip with very many entries (or very many empty files, which never
reach the sink) runs to completion in memory and inodes regardless of
the user's Cancel. Filesystem block rounding and inode consumption
are not in `total` at all; only the flat 64 MiB margin covers them.

### 4. "Private and empty" is never verified

`removeTree` and `mkdirs` shell out to `rm -rf` / `mkdir -p` and
discard the result (`:241-251`); `otaUnpackPackage` ignores the
results of `mkdir`/`chmod` (`:736-738`) and proceeds whether or not
the previous package was actually deleted. If the delete fails or is
partial — busy file, permission, a planted tree — the new unpack
writes into a folder still holding stale files: `O_EXCL` stops
same-name overwrites (turning the unpack into a late failure), but
extra stale files with other names survive alongside the new package
for the flasher to find, and the header's "on anything but Ok the
folder is left empty" (`NanoOtaCheck.h:105-106`) is equally
unverified on the failure path (`:766-770`). Ownership and identity
are never checked either: `chmod(kOtaDir, 0700)` follows a symlinked
`/data/gammaos_ota` and chmods its target, an existing directory
owned by another uid keeps that owner (who can then replace the
package contents under the 0700), and a pre-existing package subdir
that is a symlink is traversed by the path-based member opens —
`O_NOFOLLOW` guards only the final component (`:755-758`). The
`statvfs` space check fails open the same way: if it errors, unpacking
proceeds unchecked (`:741-750`). `otaDropStalePackage` (`:781-784`)
adds a race of its own: it checks only
`init.svc.gammaos-ota == "running"`, so a flasher that init is about
to start (prestage already set) can have its package deleted under
it, while a stale "running" value keeps an abandoned package forever.

### 5. The JSON scan is not JSON, and malformed means "no update"

The scanner finds the first `"response"` substring anywhere (including
inside a string value), the first `[` after it, then iterates objects
by counting braces without regard to strings (`:102-108`, `:420-439`)
— a filename or URL containing `{` or `}` truncates or splits an
entry, and iteration does not stop at the array's `]`, so an object in
a sibling field after the array can be selected as the update.
`scanStringField` returns true for an unterminated string, yielding
the partial value (`:126-148`); duplicate keys are first-wins; the
first occurrence of a key wins even when it is inside another field's
value; `\uXXXX` escapes decode to the literal `uXXXX`, corrupting
URLs and versions that use them. `scanNumberField` accepts `1.2.3`,
`+5` and leading zeros (`:164-168`), after which `atoll`/`strtoull`
truncate silently, a negative `size` wraps to a huge `uint64_t`
(`:450-451`), and an overflowing `datetime` is `atoll` UB. Entries
missing fields are not rejected: absent `url`/`filename`/`size`
default to empty/zero and can still be selected, and because only the
single newest-datetime entry is kept (`:470-479`) a poisoned or broken
newest entry (far-future datetime, empty URL) blocks every older
compatible build with no fallback. Worst, a response whose entries
cannot be parsed at all — `response:[123]`, a truncated object —
falls through the loop and returns true with `available = false`
(`:482-490`): a corrupt manifest is indistinguishable from "no update
published". Compatibility also fails open on missing identity: if
`ro.gammaos.build.version` is empty every version compares `>=`
(`:459`, probe-verified `otaCompareVersions("1.0", "") > 0`), a
missing `ro.build.date.utc` makes `curDate` 0 so any datetime is
newer (`:406-410`), while an empty release type silently blocks
everything as a successful no-update (`:461-462`). None of the three
is reported as the misconfiguration it is, unlike device/variant,
which are checked (`:279-288`).

### 6. Transfers are unbounded in size, and the download in time

The check caps time (`--max-time 20`) but not bytes: the manifest
body and the `-D` header dump are written to `/data` and then read
whole into memory (`:326-349`, `:378-385`, `readFileToString` has no
cap, `:214-226`), so a hostile or broken server can fill the
partition or exhaust memory inside the 20 seconds — including on the
404 path, whose body is downloaded in full before the status is
looked at. The download has neither cap: `--connect-timeout 30` only
(`:530-536`), no `--max-time`, no `--max-filesize`, and the manifest
`size` is enforced only after curl exits (`:603-610`), so a slow or
endless body holds the worker (and the flow's wakelock) indefinitely
while filling `/data`. The poll loop compounds it: a `waitpid` error
other than EINTR breaks the loop with `status` still 0, which
`WIFEXITED` reads as exit code 0 (`:563-587`) — the download is then
judged by file size while curl may still be running and writing, and
the unzip can race the writer.

## Medium

- **Temp-file identity is the pid.** The check's temp and header files
  are keyed on `getpid()` (`:314-325`) with a comment claiming that
  avoids concurrent callers; worker threads share a pid, so a
  superseded check and its replacement (enter, cancel, re-enter)
  unlink and overwrite each other's manifest, and either can parse the
  other's response. The same shape applies to a repeated download of
  the same filename, and `unlink(zipPath)` before downloading
  (`:521-523`) deletes a pre-existing user file of that name in
  `/data/gammaos_ota` — a folder the browser also scans. Both paths
  are unlinked then reopened by curl by name, so a symlink planted in
  between is followed and truncated as Nano.
- **Filename validation is narrow in both directions.** `/` and `..`
  anywhere are refused (`:512-517`), which also refuses legitimate
  names like `update..zip`, while backslashes, control characters and
  newlines pass into the path, the log and the dialog; no `.zip`
  suffix is required, and the name `package` collides with the
  package directory itself.
- **HTTP status parsing is substring search.** The last `HTTP/`
  anywhere in the header dump wins, including inside a header value;
  the code is `atoi` of three bytes, so `404abc` is a 404, and a
  status line at EOF without a following byte is missed
  (`:340-346`). A 3xx without `Location` falls through to parsing the
  body as a manifest.
- **Version suffixes invert prerelease order.** `1.0rc1` compares
  newer than `1.0` (probe-verified; the test asserts `1.0a > 1.0`),
  `0` equals the empty version, and `1..2` equals `1.0.2`. As a
  `>=` gate this only matters at the margins, but a server publishing
  `1.3.2rc1` after `1.3.2` would offer the prerelease as an upgrade.
- **Duplicate and aliasing member names fail late.** `a/b`, `a//b`
  and `a/./b` all pass `safeMemberName` and collide at `O_EXCL`;
  a file `a` and a member `a/b` collide the same way; `./manifest.json`
  is not recognised as the manifest. All are reported as a generic
  unpack failure after the previous package has been deleted, rather
  than as an invalid package up front. Deep nesting creates
  directories prefix by prefix with quadratic string copying until
  `PATH_MAX` fails it (`:756-757`).
- **`runProcess` has no timeout and inherits everything.** `rm -rf`
  of a huge stale tree or a hung filesystem blocks the worker (and
  the cancellation the user already asked for) indefinitely
  (`:178-211`); children inherit all open descriptors, including the
  open zip archive. The global `sync()` after a successful unpack
  (`:765`) is likewise unbounded and uncancellable.
- **Architecture:** the file sits in shared `nano/` but is
  Android-only (`android-base/properties.h`, `/system/bin/curl|unzip|rm`,
  libziparchive, GammaOS property names), refused on Linux by the
  feature switch, while its header's types are the seam's currency —
  Linux's Updater returns `nano::OtaUnpackResult` from a header that
  also declares the GammaOS server URL. The online half is dead code
  compiled into the firmware, shellouts and all, waiting for a server;
  when it is enabled it will not have been exercised by anything.
- **Tests:** only the version compare is tested. The scanner,
  compatibility selection, safe-member rule, space check and unpack
  have no test at any level, so none of the shapes above is pinned.

## Cleared

- Both online entry points refuse immediately while
  `kOnlineOtaEnabled` is false, before touching the network or disk;
  System Update goes to storage media, as documented.
- The check's curl has a 20 s cap, HTTP errors are distinguished, and
  a 404 is correctly a successful "nothing published", not a failure
  shown to the user as a network error.
- Compatibility implements the documented rule: romtype must match
  case-insensitively, datetime must beat the current build unless
  downgrading is allowed, version must not be older, newest wins.
- `safeMemberName` refuses absolute paths, `..` segments, backslashes
  and NUL; folder members are skipped; a top-level `manifest.json`
  member is required before anything is deleted.
- Member leaves are `O_CREAT|O_EXCL|O_NOFOLLOW` at 0600 in 0700
  directories, the archive stays open on one descriptor for the whole
  copy (a rename over the chosen path is not read), write errors and
  close errors both fail the unpack, and cancellation is polled in
  the write sink.
- The space pre-check's intent is right, including the 64 MiB margin
  for the flasher, and NoSpace reports need/free for the dialog.
- `otaCompareVersions` compares digit strings, so arbitrarily long
  numeric parts cannot overflow; `1.10 > 1.9` and `1.2 == 1.2.0`.
- Process spawning is fork+exec with argv arrays, no shell, and
  absolute tool paths; the download filename's path separators are
  refused before use.

## Refactors, in leverage order

1. One unpack path: `otaDownloadAndStage` downloads to a private temp
   file and calls `otaUnpackPackage`; delete the `unzip -o` branch.
   Before enabling online OTA, require `https://` for the manifest
   and download URLs (and `--proto =https --proto-redir =https`),
   pass `--` before the URL, parse and verify the API `id` hash, and
   cap both transfers (`--max-filesize`, `--max-time` on the
   download, a bounded manifest read).
2. Saturating arithmetic for `total`/`needBytes`/progress, a member
   count and name-bytes cap during enumeration, cancellation polled
   in the enumeration and empty-file loops, and actual bytes written
   counted against the declared total in the sink.
3. Verify the package folder instead of asserting it: check
   `removeTree`/`mkdir`/`chmod` results, refuse a symlinked or
   foreign-owned `/data/gammaos_ota`, create and descend directories
   fd-relative with `O_NOFOLLOW` (as NanoArchive's extract already
   does), and fail the unpack if the folder cannot be emptied.
   `otaDropStalePackage` should also honour the prestage/staged
   properties, not only the service state.
4. A real JSON parser for the manifest (or a scanner that tracks
   strings, stops at the array end, rejects unterminated strings and
   duplicate keys), required-field validation per entry, fallback to
   the next compatible entry when the newest is unusable, and
   malformed-entries as an error, not a no-update. Treat missing
   version/date/release-type properties as configuration errors like
   device/variant.
5. Unique temp files (`mkstemp` in the OTA dir, `O_EXCL`), no
   deletion of a same-named pre-existing download, a timeout in
   `runProcess`, `FD_CLOEXEC` discipline for children, and the
   `waitpid`-error path treated as failure, never as exit 0.
6. Tests for the scanner/selection and the unpacker (hostile member
   names, duplicate/aliasing entries, wrapped totals, NoSpace,
   cancel during enumeration), and move the Android-only declarations
   behind the seam so the shared header carries only the types.

## Gaps

No build or device run: ziptool's handling of `..`/link members,
libziparchive's length/CRC enforcement on success, curl option
injection against the on-device curl build, and the ownership/mode
of `/data/gammaos_ota` as shipped are from the code and the tree's
docs, not measured. The online findings are latent while
`kOnlineOtaEnabled` is false; the unpack findings are live on the
storage-media path. The flasher's own reading of the package folder
is a separate queue entry and was read only for the contract.
