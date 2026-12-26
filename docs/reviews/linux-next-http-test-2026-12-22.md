# Adversarial review: `nano/platform/linux/tests/http_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (460 lines, 29 tests). The test, the
seam header (`nano/platform/seams/Http.h`), `Http.cpp` and the fixture
server are byte-identical at linux-next tip `3f3bc53d`; `HttpCurl.h`
differs there only in `download`'s part-file handling (shared
`nanoshared::NewFile` with `commit(sync=true)` replacing the open-coded
open/fsync/close/rename/unlink). Findings stand at tip.

Evidence: the suite built from a base extract (stub property/log
headers and a minimal `compat_test_util.h` keeping `StoreTest`'s
non-empty-scratch assertion; system libcurl 8.5 runtime, curl 8.11
headers from `~/workspace/tools`) under ASan/UBSan: **29/29 passed**.
A combined run of disjoint subject mutations (below) also passed
29/29. Small probes against the seam rules and `logFailure`.

Deduped against PR #160: no earlier Http-seam review. `NanoProxyKey`
has its own unit test (the proxy-key forms here largely duplicate it;
the environment-for-a-proxy half is that file's). The host fake
(`fake_http_test.cpp`, a separate queue file) covers the fixture
rewrite; this file's loopback arm is the transport half.

## Architecture verdict

The centre is exact where it runs: a real loopback server, not a fake
transport, so libcurl itself is in the loop — body/cap/exact-cap,
error page delivered, redirect followed and not, range slice with the
request header checked, chunked, timeout with partial body, request
headers and the default `curl/` User-Agent, HEAD, proxy key with
loopback bypass and environment proxy ignored, stream cap/callback
stop/cancel/ICY, download whole/failed/cancelled keeping the old file,
missing-folder Io with zero requests sent, diagnostics line without
the path, and the loopback-only transport refusing TEST-NET-1 before
any packet. The weaknesses are identity and dialect: several
load-bearing transport options are asserted by a shape that cannot
distinguish them from their absence, the server speaks one dialect of
each answer, and whole failure families (TLS verification, mid-body
truncation, download write/commit failure) are never presented.

## Medium-high

### 1. TLS verification is never presented; disabling it is green

`TlsFailure` points https at the plain-HTTP fixture port: the
handshake fails whether or not certificates are verified. There is no
valid-TLS fetch, no self-signed/wrong-host/expired certificate, and
nothing reads which CA bundle `Http.cpp`'s `transport()` chose.
Mutation-verified green together: `CURLOPT_SSL_VERIFYPEER 1→0`,
`CURLOPT_SSL_VERIFYHOST 2→0`, and inverting the CA-bundle readability
check in `Http.cpp` (bundle set exactly when unreadable). The seam's
headline Linux claim — "TLS verified against the image's CA bundle"
(`Http.h:34`, `Http.cpp:22`) — is the one behaviour no test can see.
A fixture TLS port with a self-signed certificate (the host fake's
comments already speak of "its TLS port") would pin verify-peer,
verify-host and bundle choice in one arm each.

### 2. Transport options and rule boundaries asserted by subset

The same combined mutation run passed 29/29 with, in addition to §1:

- `CURLOPT_MAXREDIRS 50→1` (only one redirect hop is ever presented;
  no chain, loop, cross-scheme `file://` redirect — removing
  `CURLOPT_REDIR_PROTOCOLS_STR` was also in the run — or
  redirect-to-error-page final headers/body);
- `CURLOPT_NOPROXY "localhost,127.0.0.1,::1"→"127.0.0.1"` (only the
  127.0.0.1 spelling is fetched through a dead proxy; `localhost`,
  `[::1]` and `127.0.0.2` — the last is *not* in the subject's list,
  so it is proxied despite being loopback — are unpresented);
- download part-file mode `0644→0666`, the `fsync` deleted, and the
  final explicit progress call deleted (ticks are asserted only at
  `.back()`, which libcurl's own last tick already satisfies);
- `urlAllowed`'s length rule `>= kMaxUrlLength` → `>`: the test
  presents 3999 (allowed) and 4007 (refused) but never exactly 4000;
  deleting the `0x7f` control check (only `\n`, `\r`, `'` presented);
- `statusForCurlCode` cases 23 (Io), 63 (CapReached), 77 and 90 (Tls)
  deleted: the table test samples 0/28/35/60/6/7/1/3/42/-1 of the
  subject's ~20 named codes, so most of the TLS family and both
  non-network specials can drift to `Network` unnoticed. The Android
  transport shares this table, so the drift is cross-platform.

### 3. Request headers and User-Agent are never validated or presented hostile

`requestAllowed` checks URL, timeout sign and range order only
(probe: a request with `X: a\r\nInjected: 1` as a header line and a
CRLF User-Agent is allowed). The suite presents two well-formed
headers and one well-formed agent. Unpresented: CRLF/empty/no-colon/
semicolon header lines (libcurl treats `Name;` and `Name:` as
remove-internal-header forms), duplicate request headers, an agent
with controls, and what either transport does with them — the Android
side builds a curl command line from the same fields, so "allowed
here, refused there" (OA-72's stated purpose for `requestAllowed`)
is exactly the divergence this file exists to prevent and cannot see.
`urlAllowed` likewise admits a space and a hostless `http://`
(probe-verified); neither is presented.

### 4. The diagnostics line leaks URL userinfo; only one failure shape is presented

`FailureLineInTheDiagnosticsFile` asserts the path is absent
("scheme and host only") for a 404 get. Probe: for
`http://user:secret@127.0.0.1:9/x?token=abc`, `logFailure` writes
`http: get http://user:secret@127.0.0.1:9: network …` — the authority
is copied whole, password included, into a file whose comment says a
typed playlist URL "may carry a token". Unpresented around it:
append-vs-truncate on a second failure, success writing nothing,
cancelled writing nothing (`logResult` skips Cancelled before
`logFailure`), stream/download diagnostics, an unwritable diag path,
and the line's byte count/status name beyond two substrings.

### 5. The fixture server speaks one dialect of each answer

`mini_server.h`'s fixed routes bound what can be presented, and the
suite stays inside them. Never presented: a truncated body
(Content-Length longer than sent), a reset mid-body, 204/304/empty
200, a gzip body (no `Accept-Encoding` is asserted on the request,
but a server sending one anyway is not), duplicate response headers
(`header()` first-wins is probe-verified subject behaviour, asserted
nowhere), trailers, a slow header, a range the server ignores (200
whole body, `Ok` — the caller cannot tell from status alone), an
open-ended range fetch (`rangeFirst` alone is rule-tested, never
fetched), 416, or a redirect chain. `HeaderLines` is likewise one
dialect: duplicate names, a name with a trailing space (`Date :` —
stored as `"Date "`, so `header("Date")` misses it, probe-verified),
an obs-fold continuation line (stored as a header named `" folded"`),
empty values, and a malformed status line clearing the headers are
all unpresented.

### 6. Download failure is presented only before the first byte

Kept-old-file is asserted for HttpError, cap and cancel, and Io for a
missing folder (with zero requests — good). Unpresented: timeout /
network / TLS failure keeping the old file, a write error after a
partial body (full disk), fsync/close/rename failure, a stale or
symlinked `.part` already in place (at base the open follows the
link and truncates its target before the rename replaces the link;
tip's `NewFile` changes this shape, still unpresented), the final
file's mode (an existing 0600/executable file is replaced at 0644 &
umask), an empty-body download replacing the old file, progress with
unknown total (`-1`, chunked/endless) or monotonicity, and a bad-URL
download creating neither file nor `.part`. `bytes`/`httpCode`/
`transportCode` are asserted only on the happy paths (cap's 23 and
cancel's 42 transport codes nowhere).

### 7. Proxy and loopback identity are one spelling each

Proxy: one `host:port` key, one absolute-form request, dead-proxy
arms for 127.0.0.1 and a `.invalid` name, and `http_proxy` ignored.
Unpresented: `localhost`/`[::1]`/`127.0.0.2` bypass (§2), https
through the proxy (CONNECT), a socks key end-to-end (form only),
proxy authentication, the other environment spellings
(`HTTPS_PROXY`, `all_proxy`, `no_proxy` — the subject sets
`CURLOPT_PROXY ""`, which is what makes them inert, asserted for one
variable), and a garbage key (`host:notaport`, `http://`, `:3128`
all pass `proxyFromKey` through verbatim, probe-verified; the
session's environment builder rejects bad text, this path does not).
Loopback-only: 127.0.0.1 in, 192.0.2.1 out. Unpresented: `[::1]`,
`127.0.0.2`, `localhost`, a redirect from loopback to an external
address (the opensocket hook's stated per-connection claim), and
loopback-only composed with a proxy (connecting to a loopback proxy
for an external target satisfies the hook as written).

## Medium

- **Composition edges:** `get`'s cancel callback is never presented
  (stream/download only); cap 0 for get/stream/download; a null body
  pointer; `headOnly` refused by stream/download (only stream's
  missing callback is); ICY through get/download; the ICY response's
  `httpCode` (0) and headers; stream content identity (StreamCap
  counts bytes and chunks, never compares them to `pattern()`), chunk
  sizes, an error-page/redirect/range stream; `systemNetwork` as a
  Linux no-op. The non-ICY refusal asserts only `status != Ok`.
- **Timing assertions are upper bounds only** (timeout <5 s, cancel
  <3 s, loopback refusal <2 s) with no lower bound, so an
  instant-failure regression that still delivers a partial body
  passes; on a loaded machine the same bounds are the flake surface.
  `timeoutSec = 0` (no limit) is rule-tested, never fetched.
- **Harness:** no test-name/count floor in the file or in
  `platform.mk`'s check loop (it sums whatever ran; deleting a test
  is green at 28). `ProxyKey`'s `setenv`/`unsetenv` pair is unguarded
  if an assertion between them ever becomes fatal. The rules tests
  still construct the fixture server via `HttpTest`'s siblings'
  `SetUp` only where they are `TEST_F`; the five `HttpRules` tests
  are server-free, which is right.

## Cleared

- Refused URLs send nothing (`requests() == 0`), and the
  missing-folder download likewise — refusal-before-send is genuinely
  pinned, not inferred.
- Exact-cap body is `Ok`, one-over is `CapReached` with the prefix
  byte-exact; stream cap delivers exactly the cap; cancelled download
  leaves neither file nor `.part`.
- `StoreTest` asserts the scratch directory is non-empty, so the
  bad-`TMPDIR` shape filed against sibling suites does not apply here.
- The proxy key is re-read per fetch (three values in one test), and
  the literal key name ties the test to `Http.cpp`'s constant.

## Gaps

Built and run from a base extract with stub property/log headers and
a minimal compat-test util, not through `platform.mk`/compat.mk or
CI; system libcurl runtime with newer headers, so option behaviour
is this desktop's libcurl, not the image's. Mutation evidence is one
combined run, not isolated. No TLS server, proxy CONNECT, Android
transport, or device run; header-injection and garbage-proxy
consequences are from `requestAllowed`/`urlFromKey` probes and
libcurl's documented forms, not observed on the wire. Tip assessed
by diff; suite not re-run at tip.
