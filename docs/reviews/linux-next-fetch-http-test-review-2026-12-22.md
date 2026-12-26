# Adversarial review: `installer/engine/crates/thimsy-engine/src/tests/fetch_http.rs`

Date: 2026-12-22 · Review #465 · Review only, no fixes
Reviewed at queue base `373eaef6` (377 lines, 12 tests); byte-identical at
tip `37b9da6ac` (`git diff 373eaef6..37b9da6ac` on the file and on its
subject `fetch.rs` is empty; sha256 `42faf393…` on the laptop worktree and
the local extract). Subject: `Cache::get` / `download_package` /
`cached_package` / `forget_package` in `fetch.rs`, called from `job.rs`;
registered in `src/tests/mod.rs:6`.

Deduped against PR #160, cited not re-raised: the `fetch.rs` review
(marker-before-commit, unbounded unknown-size package download, package
resume splice + sidecar-before-truncate, cached-part identity, and its
absence list — no etag/last-modified, 416, chunked/no-length, redirect,
multi-URL fallback, or multi-part package case here), the installer
samples/package reviews, and `package.rs`. This report is only what this
test file itself pins, fails to pin, or can mask.

Evidence: full file + subject + callers read; suite run from a local
extract of the hash-identical tree (`cargo test -p thimsy-engine --lib
fetch_http`: 12 passed, 4.17 s), plus four mutation probes in that
extract (below). No laptop/CI run.

## Verdict

The harness is the right shape — a real loopback HTTP server, real
`Cache`, deterministic `pattern` payloads, per-test tempdir + ephemeral
port — and several pins are exact (404: code, hint, draft wording,
`hits == 1`, elapsed; changed-between-pieces: `hits == 3`, final bytes,
sidecar gone; resume: exact `range: bytes=200000-` header). But the
suite's central safety claims are mostly asserted only as *final bytes*,
and `fetch`'s own recovery (oversize discard, hash-mismatch restart,
retry) rescues exactly the regressions the named tests exist to catch.
Three targeted mutations of the subject pass all 12 tests.

## Medium

### 1. Append-on-200, accept-wrong-Range, and ignore-sidecar-identity all pass 12/12

Mutation probes (subject mutated in the extract, suite rerun):

- **Append on 200** (`download` treats a 200 answer to a resume request
  as resumed and appends): 12/12 pass.
  `restarts_when_the_server_ignores_range` (`:263-281`) asserts only the
  final bytes despite its "must replace, not append" message; the
  appended body overshoots `total`, is discarded as oversize, and the
  retry downloads cleanly. `hits` is not asserted, so the extra request
  is invisible.
- **Accept any 206** (the `content_range_start` start/total/etag check
  at `fetch.rs:692-705` bypassed): 12/12 pass.
  `a_resume_answered_from_the_wrong_offset_starts_over` (`:217-227`)
  likewise asserts only final bytes; appending the full body to the
  80 KB partial overshoots, discards, and retries clean. The test cannot
  distinguish wrong-offset refusal from oversize rescue — and for an
  unknown-total (chunked) package body there is no oversize rescue,
  which is the `fetch.rs` splice finding's territory, still untested.
- **Ignore sidecar identity** (`same` forced true at `fetch.rs:639`):
  12/12 pass. `a_stale_or_foreign_partial_download_starts_over`
  (`:197-214`) covers a longer-than-file partial (discarded by the
  length check alone) and a partial with *no* sidecar (whose foreign
  prefix is appended, hash-mismatches, and is rescued by the
  resumed-restart-once path; `hits` for that half is unasserted). No
  case has a sidecar that is present but for a different URL, sha256, or
  size — the identity binding the sidecar exists for is unpinned.
  `sidecar_for` (`:156-159`) also hand-copies the `PartialInfo` JSON
  schema instead of using the production serializer, so schema drift
  silently turns the resume cases into foreign-partial cases — which,
  per the above, mostly still pass via restart-from-zero. Only
  `resumes_a_partial_download_with_range`'s header assert would catch it.

Fix shape: assert `hits` (and per-request headers, see 3) in the
ignore-Range, wrong-offset, and stale/foreign tests, and add
present-but-mismatched sidecars (url / sha256 / size) with `hits == 1`.

### 2. "Resumes" is unpinned for cut, stall, and package downloads

Deleting the `Range` header entirely from `download` fails only 2 of 12
(`resumes_a_partial_download_with_range` on its header assert, and
`a_file_that_changed_between_pieces…` because its exact `hits == 3`
sequence changes). `retries_a_cut_connection_and_resumes` (`:284-292`,
`hits >= 2`), `a_stalled_download_times_out_and_resumes` (`:162-172`,
`hits == 2`), and `a_package_is_downloaded_without_a_known_size_and_kept`
(`:341-364`, `n >= 2`) all pass with restart-from-zero on every retry:
none records the second request's `Range` header, although
`serve_versions` already returns `seen` for exactly that. A regression
that discards partials on error — re-downloading multi-GB artifacts from
zero after every stall — is green here. The stall test's `hits == 2`
does pin the read-timeout itself (waiting for close would take the
server's 20 s and fail the elapsed assert), just not the resume.

### 3. The server accepts anything and the header capture can't attribute

`serve_versions` (`:39-134`) serves `data` at any path, for any method,
and never validates the request line; header lines from all requests
are flattened into one lowercased list (`:58-65`), and both header
asserts are `any()` over that list (`:188-191`, `:258-261`). So: a
client requesting the wrong path on the right host passes everything;
`Accept-Encoding: identity` sent on only one of three requests passes;
a `Range` with a wrong end (`bytes=200000-299999`) is parsed by
`trim_end_matches('-')` + `parse` (`:63-65`) as a plain resume and
served to EOF. Per-request grouping (request line + headers per hit)
with exact asserts is the missing harness piece; it would also give
finding 2 its Range asserts for free.

## Medium-low

- **Mode fallthrough masks intent.** The response match's `_` arm
  (`:121-130`) serves a plain 200 for `IgnoreRanges`+Range,
  `WrongRange` without Range, and `Ranges` without Range alike, so a
  test whose client never sends Range exercises the same path as the
  behaviour it names (compounding finding 1). `CutAfter` with a Range
  on the first request serves the full remainder (`:102-113`), not a
  cut — no test seeds a partial and then cuts, so the cut-resume-cut
  sequence is untested. Response construction panics in the server
  thread on out-of-contract inputs (`data.len() - 1` for empty
  `WrongRange` data, `data[from..]` for `from > len`, `data[..cut]` for
  `cut > len`); a client regression that ranges past EOF kills the
  listener thread and surfaces as connection-refused retries rather
  than a clean assertion failure.
- **Exact-hit and timing asserts are load-sensitive; default-cache
  tests are slow to fail.** `quick_cache` sets a 300 ms per-read timeout
  (`:148-153`); on a loaded CI runner a >300 ms scheduling gap mid-body
  on the resume adds a hit and fails `hits == 2` / `hits == 3` flakily.
  Conversely the six tests on the default cache inherit the 60 s read
  timeout and 2 s retry delay (`fetch.rs:416-417`): the cut test alone
  sleeps ~2 s by design, and a stall regression hangs each such test
  for minutes before failing. No test-level timeout bounds either.
- **Cleanup and marker state are mostly unasserted.** Only the
  changed-file test checks the sidecar is gone (`:193`); `downloads_and_verifies`
  checks neither `.ok` marker content, partial, nor sidecar;
  `wrong_content…` checks dest and partial but not the sidecar
  (`:325-326`); `forget_package` is checked only via `cached_package`
  returning `None` plus a later hit (`:359-363`), so forgetting only
  the marker or only the file both pass. The artifact `.ok` content is
  pinned only indirectly (the stale test `remove_file`s it with
  `unwrap`, `:211`; the in-file `fetch.rs` import test covers the
  cache-hit path).
- **Absences beyond the `fetch.rs` list:** server body longer/shorter
  than the catalog size for a known-size artifact (oversize discard vs
  hash-mismatch error code is undistinguished); a complete-but-wrong
  partial already at full size (`have == info.size` early return,
  `fetch.rs:657-659`, never exercised — and the harness would mask a
  `Range: bytes=<len>-` regression with an empty 206 body); 410/403/429/
  5xx classification (only 404, twice); reporter progress/warn output
  (`rep()` discards the `MemorySink`, `:143-145`); zero-length artifact
  or package. `package()` sets `approx_size: 1` for a 400 KB body
  (`:328-336`), which incidentally proves `approx_size` is not a cap —
  the `fetch.rs` unbounded-download finding — but no test says so.

## Cleared

Loopback-only binding on an ephemeral port, no external network;
deterministic payloads with distinct seeds; tempdir isolation makes the
12 tests parallel-safe; the stall server correctly holds the socket
open past its `Connection: close` header to force the per-read timeout;
404 handling (code/hint/wording/no-retry) and the changed-file
restart-once sequence are pinned exactly; hash mismatch leaves no dest
or partial; package keep/forget/re-download hit counts are asserted in
the right direction. The suite runs in ~4 s locally.

## Gaps

Static review plus local-extract execution and mutation probes only; no
laptop or CI run, no Windows socket behaviour (the stall/close semantics
are the likeliest platform difference), and mutation coverage is four
hand-picked subject mutations, not a mutation-testing pass. Whether CI
runs this suite under load (the 300 ms flake risk) was not checked.
