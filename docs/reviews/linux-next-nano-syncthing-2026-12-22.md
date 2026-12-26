# Adversarial review: `nano/NanoSyncthing.cpp`

Reviewed at queue base `373eaef6` (598 lines). Byte-identical at
current linux-next tip `14b93135`, so all findings stand at tip.
Review only — no fixes.

Deduped against the `NanoMenuSyncthing.cpp` review (worker lifecycle,
unbounded join, stale whole-object commits, web-interface rebind —
its note that `readAll` has no total deadline is cited, not
re-raised) and the session `Syncthing.cpp` module review (daemon
supervision/sandbox). This is the REST client itself: transport,
config round-tripping, snapshot assembly. No compiled test links
this TU.

**Verdict:** the shape is right — one typed client behind the
`SyncthingPaths` seam, raw daemon objects retained so edits
round-trip unknown fields, defaults fetched from the daemon for new
objects, API-key reload on 403. The weaknesses are identity and
completeness at the edges: the client authenticates to whoever
answers on a fixed loopback port, success is reported for replies
it failed to decode, and several round-trips silently drop or
rewrite fields the menu doesn't show.

## Medium-high

1. **The API key is sent to whoever is listening on 127.0.0.1:8384.**
   `httpRequest` (`:72-88`) connects to the fixed port and puts
   `X-API-Key` in the first request, with no check that the peer is
   the daemon (no identity the daemon could prove is ever asked
   for; the key itself is the only credential and it is disclosed
   up front). Whenever the daemon is stopped, crashed, or not yet
   started, any other local process — a game or port, which run
   with broad local access — can bind 8384, wait for the menu's
   two-second refresh, and harvest the key. Once the real daemon
   starts, that key is full REST control: add folders, share them
   with an attacker device, restart/shutdown. The fake peer can
   also answer the snapshot calls with fabricated folders/devices
   that the menu then offers to edit, and the edits (with paths)
   go to the impostor. Loopback is treated as identity; on this
   system loopback is shared with untrusted code (the same-uid
   surface filed in the main review).

2. **A reply the client failed to decode still counts as success.**
   `httpRequest` ignores `readAll`'s return (`:100`), never checks
   `Content-Length`, and on a bad chunked body sets `r.error` but
   keeps the 2xx `r.status` (`:111-116`). `HttpResult::ok()` is
   status-only (header), and `sendJson`/`post`/`removeFolder` etc.
   test only `ok()`. So a truncated or undecodable 200 to a PUT,
   DELETE, override, revert or restart is reported to the user as
   done. `dechunk` itself accepts a body that ends exactly at a
   chunk boundary with no terminal 0-chunk (loop exits, returns
   true), doesn't verify the CRLF after chunk data, and `strtol`
   accepts leading whitespace/sign and trailing garbage in the
   size line. Header detection is a substring search over the
   whole header block, so a header *value* containing
   `transfer-encoding: chunked` switches decoding on. The write
   loop also spins forever if `write` returns 0 (`:94-98`).

3. **Response size is unbounded.** `readAll(fd, raw, -1)` appends
   until close with no cap (`:47-56`, `:100`); the per-read socket
   timeout bounds silence, not volume. The daemon's log and
   config replies are legitimately large, and a malfunctioning or
   impostor peer (finding 1) can stream indefinitely into Nano's
   memory on the refresh worker. `fetchLog`'s `maxLines` only
   trims after the whole log has been received and parsed.

## Medium

4. **IDs are interpolated into request targets unencoded.** Folder
   and device IDs go straight into paths and query strings
   (`:306`, `:369`, `:392-394`, `:425`, `:471`, `:494-500`).
   IDs come from the daemon config and from pending offers, i.e.
   partly remote-supplied. An ID containing `&`, `#`, `?`, `/`,
   spaces or CR/LF changes the request's meaning — extra query
   parameters, a different endpoint, or header injection into the
   request line — instead of naming one object. Typed device IDs
   are format-checked, but config/pending IDs are not, and folder
   IDs are free-form in Syncthing. The API key from `config.xml`
   is likewise inserted into a header unvalidated (`:84`).

5. **`putFolder` drops per-device folder fields it doesn't model.**
   The devices array is rebuilt as bare `{deviceID}` objects
   (`:366-368`), discarding `introducedBy` and
   `encryptionPassword` from the stored raw object — editing any
   field of a folder shared with an untrusted/encrypted device
   silently strips its encryption password. The same rebuild
   pattern drops unmodelled versioning parameters (only one param
   per scheme survives, `:370-377`; an `external` versioner's
   command/fsPath is lost entirely) and forces `minDiskFree`
   unit to `%` (`:378-380`), while `parseFolder` reads `value`
   without looking at the unit (`:177`) — a folder configured
   with an absolute byte threshold is displayed as a percent and
   rewritten as one on the next edit.

6. **Options round-trip rewrites choices the user didn't make.**
   `urAccepted` is collapsed to bool on read (`:284`: undecided 0
   and declined -1 both become false) and written back as `3` or
   `-1` on every `setOptions` (`:453`), so toggling any unrelated
   option silently declines usage reporting for an undecided user,
   or upgrades an older acceptance to version 3. `setOptions` is
   also two PATCHes (options, then device name, `:455-461`)
   reported as one bool: if the second fails, the first has
   already applied but the caller is told it failed.
   `setGui` cannot clear a password (empty means keep, `:472`),
   and `putDevice` cannot clear `compression` (empty keeps the
   raw value, `:420`).

7. **The client ignores the GUI configuration it reads.** Address
   and port are hardcoded (`:33-34`) and the transport is plain
   HTTP, while the snapshot parses `gui.address`/`useTLS`
   (`:296-299`) only for display. If the user changes the GUI
   port or enables TLS in the web GUI, every client call fails
   (or, with TLS on 8384, sends the API key in cleartext to a TLS
   port) with only "connect"/"malformed reply" to show for it —
   the menu's own Web Interface toggle is the only configuration
   shape that works, and nothing detects the drift.

8. **Snapshot partial failures are indistinguishable from empty.**
   `fetchSnapshot` succeeds if status+config answer; folder
   status, connections, stats, completion, pending devices/folders
   failures all leave empty/zero data with no marker (`:303-348`).
   A device whose completion call fails shows the default
   `100.0`% (`:331` — also the value used when the field is
   absent), i.e. "fully synced" is the failure display. Duplicate
   folder/device IDs in config produce duplicate vector entries
   with map status last-wins, and a device entry with empty ID
   matches an empty `myID` and is swallowed as "self" (`:274-276`).

9. **`newFolderId` repeats within the same second.** The seed is
   `time(nullptr) ^ getpid()` computed fresh per call with no
   state (`:490-500`), so two folders created in the same second
   by the same process get the identical ID — and since PUT is an
   upsert, the second silently overwrites the first. The LCG is
   also predictable, though folder IDs are not secrets; the
   collision is the defect. `normaliseDeviceId` (`:503-513`)
   checks length and alphabet but not Syncthing's check digits,
   so a mistyped ID with a transposed character is accepted and
   creates a device that will never connect, with no error
   anywhere.

10. **API-key loading is a substring scan.** `loadApiKey`
    (`:199-212`) takes the first `<apikey>…</apikey>` in the
    first ~64 KB of `config.xml` — a commented-out or stale key,
    or one in another block, wins over the GUI's; whitespace or
    XML entities in the value are passed through into the header.
    A config regenerated with the key past the 64 KB cut reads as
    "daemon has not run yet". On 403 the retry (`:220-223`)
    replays the whole request including non-idempotent POSTs
    (restart, override, revert) — safe only if the 403 truly
    preceded execution, which the client cannot know if the key
    rotated mid-request.

## Low-medium

11. `connect()` is not bounded by `timeoutMs` (socket timeouts
    don't apply to it, `:78-82`); a dropped SYN to loopback hangs
    far past the caller's budget. Negative/zero `timeoutMs`
    produces an invalid `timeval` whose `setsockopt` failure is
    ignored, silently leaving the socket blocking.
12. `parseFolder` defaults `ignorePerms` to false (`:168`) while
    the header default is true; `jsonI64` goes through double, so
    byte counts past 2^53 lose precision; `fmtBytes` has no TB
    unit and prints negative values as bytes; `fmtAgo` normalises
    invalid dates through `timegm` instead of rejecting them;
    `fetchLog` with negative `maxLines` casts to a huge `size_t`
    and returns everything (`:480`).
13. Architecture: `[core]` in `sources.txt`, but the TU includes
    `utils/Log.h`, lives in `namespace android`, and hardcodes the
    daemon's port — the platform seam covers paths only, so Linux
    impersonates the Android logging/namespace surface rather
    than the client being platform-neutral. No test links the TU,
    so transport parsing, round-tripping and ID generation have
    no host coverage at all.

## Checked / cleared

- Raw-object retention for folder/device edits (unknown fields
  survive, apart from finding 5's rebuilt sub-objects); new
  objects start from daemon defaults, so version drift in default
  fields is handled.
- `SOCK_CLOEXEC`, TCP_NODELAY, per-read/send timeouts, EINTR
  handling on read/write.
- Error extraction prefers the daemon's JSON `error`, truncates
  plain-text bodies; folder/device/pending parsing tolerates
  missing arrays/objects without crashing.
- Folder-path rules are delegated to the `SyncthingPaths` seam,
  not reimplemented here.

## Refactors, leverage order

1. Authenticate the peer or stop disclosing the key to an
   unverified listener (e.g. daemon-issued unix socket / token
   file with ownership checks, or at minimum verify identity
   before sending the key on a fresh connection).
2. Make `ok()` mean "2xx and body fully decoded": honour
   Content-Length, propagate read/dechunk errors, cap response
   size, total deadline per request.
3. URL-encode every interpolated ID; validate the API key's
   charset before putting it in a header.
4. Round-trip sub-objects instead of rebuilding them (folder
   devices, versioning, minDiskFree with unit); model
   `urAccepted` as the tri-state it is.
5. Seed folder IDs from a real RNG with process state; verify
   device-ID check digits.
6. Host-test the transport against a fake daemon (chunked,
   truncated, oversized, impostor) — the seam already allows it.

## Gaps

Static review of the TU, header, callers in
`NanoMenuSyncthing.cpp`, and prior Syncthing reports. No daemon,
device or build run; Syncthing field semantics
(`encryptionPassword`, check digits, `urAccepted` values) from the
REST API documentation the file cites, not observed against a
running daemon. Whether anything else on the device can bind 8384
while the daemon is down is from the documented same-uid/game
execution model, not a device test.
