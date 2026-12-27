# Adversarial review: `nano/platform/linux/tests/actions_test.cpp`

Date: 2026-12-23 · Review only, no fixes
Reviewed at queue base `373eaef6` (608 lines, 26 tests). The test file is
byte-identical at linux-next tip `14b93135d`, so all findings stand at tip.

Deduped against the `network_test.cpp` review (which already filed
`Ctrl::request`/`receive` truncating replies over 4096 bytes, the duplicated
forget transaction in `Network.cpp`, and the muted-daemon coverage living
only here), the `Network.cpp` review, and the firmware `Network.cpp` review
(SSID/BSSID parsing, shell-out timeouts). What follows is what this file
itself pins and does not.

Evidence: full read of the test and its three subjects
(`actions/Run.cpp`, `actions/WpaCtrl.cpp`, `actions/SystemActions.cpp`),
plus `platform.mk`/`tests/run.sh` wiring (the `nano-platform-linux` suite
runs `platform.mk check`, so this program gates in CI). The suite was built
from a base extract under ASan/UBSan — `platform.mk`'s 6 GB memory guard
refuses on this VM, so the same sources were compiled directly with the
same sanitizer flags — and run: **26/26 passed**. 14 mutation probes
against the three subjects: **10 stayed green**, 4 went red.

## Verdict

A strong, exact suite over three small subjects: real children for the
runner (status, output, deadline kill, daemon-holding-the-pipe, descriptor
closing, own session, default signals and empty mask), a real Unix-datagram
fake wpa_supplicant (event skipping, cleanup of the client's own socket,
timeout, interface-first socket ordering), and exact command sequences for
Wi-Fi/Bluetooth/forget through recording fakes, including the settings-file
removal with same-SSID and save-failure retention, the Bluetooth
no-device/unanswered/no-session arms, retry count and pauses, worker
ordering with drain-on-destroy, and time-zone validation. The weakness is
dialect: the fake daemon answers instantly, in order, by first word, in a
few bytes; the runner's children are well-behaved shell one-liners; and
several constants are asserted one-sided or not at all. That is where the
10 green mutations live.

## Medium-high

### 1. The fake wpa_supplicant speaks one dialect: instant, in-order, first-word, small

`FakeWpa` (`:81-147`) answers each command immediately, keyed by its first
word only, from a 512-byte receive buffer, and its only failure shape is
permanent silence (`mute()`). Shapes production meets that this cannot
present:

- **A late reply.** `forget()` issues LIST_NETWORKS, REMOVE_NETWORK and
  SAVE_CONFIG on one `Ctrl`. A LIST reply that arrives after its 3 s
  deadline is consumed as the REMOVE reply (not `OK`, so the forget aborts
  after possibly removing nothing), and a late `OK` from an earlier
  command can be consumed as a later command's success. No delayed-reply
  case exists; `mute()` never answers at all, which is the one shape the
  deadline already handles.
- **A second interface, or a stale first socket.** Every forget test
  creates exactly one socket, and `sockets()` ordering is tested only with
  all-live sockets. `forget()` takes `socks.front()` and never tries the
  next: a stale `wlan0` socket file (daemon dead, file left) ahead of a
  live `wlan1` makes every forget fail at connect. Mutating
  `socks.front()` to `socks.back()` stayed green.
- **Reply size.** Shrinking both `Ctrl` buffers from 4096 to 512 stayed
  green — no reply in the file exceeds a few lines. (The truncation itself
  over 4096 is already filed in the `network_test.cpp` review; the point
  here is this file pins no size at all, in either direction.)
- **Command arguments.** Because replies key on the first word, the fake
  cannot distinguish `REMOVE_NETWORK 4` from `REMOVE_NETWORK 9`; the exact
  `commands()` assertions cover the spelling, but no test has the daemon
  answer differently per argument, and a command over 512 bytes would be
  truncated by the fake's own buffer before recording.

`Ctrl::receive()` — the event-wait half `Network.cpp`'s join loop uses —
is not exercised in this file at all.

### 2. The runner's child contract is pinned for descriptors and signals, not for stdin, environment, PATH or grandchildren

The descriptor/session/signal tests are exact (removing the fd-closing
loop went red). The rest of `childExec`/`resolve` is unpresented, and each
of these mutations stayed green:

- **stdin inheritance**: deleting the `/dev/null` dup2 — the child keeps
  Nano's stdin. Environment and cwd inheritance are likewise unasserted
  (the child gets Nano's whole `environ`).
- **Output cap**: raising `kMaxOut` from 64 KiB to 1 MiB. No test writes
  more than a line; flood-then-exit, flood-past-deadline, binary/NUL
  output and stdout/stderr interleaving order (asserted only by `find`)
  are unpresented.
- **PATH resolution**: dropping the regular-file/executable check in
  `resolve()`. Unpresented dialects: an empty PATH element or relative
  PATH directory (cwd lookup — a program in the working directory wins),
  PATH unset (the compiled-in default), a non-executable first match
  shadowing an executable later one (skipped here, `EACCES` under
  `execvp`), and a directory named like the program.
- **Grandchildren at the deadline**: `KilledAtTheDeadline` execs `sleep`
  directly, so leader-only `kill(pid, SIGKILL)` is never distinguished
  from killing the child's session/group. A script that backgrounds a
  daemon and then hangs leaves the daemon running after the timeout —
  the same shape `ADaemonKeepingThePipeDoesNotHang` blesses for the
  exit path, unexamined for the kill path. Signal death without timeout
  (status 128+sig from the program's own hand), a real program exiting
  127 vs not-found, and `timeoutMs` of 0/negative are also unpresented.

## Medium

- **Timeouts asserted one-sided or never.** The recording fake captures
  every timeout, but only `timeouts[0] > 30000` is checked. Mutations that
  stayed green: radio answer wait 35 s → 31 s (the session's script limit
  is 30 s, so the margin this constant exists for is unpinned) and
  Bluetooth connect 20 s → 2 s. The `bluetoothctl power` 10 s and wpa
  reply 3 s constants are not asserted anywhere. Retry count and pause
  length, by contrast, are exact (5 tries → 2 went red).
- **Radio failure composition.** Presented: session error on wifi-off,
  `error:none` and unanswered/no-session for Bluetooth-on. Unpresented:
  `bluetoothctl power off` failing (127/timeout) — does `bt:off` still
  get asked; connect failing or while Bluetooth is off; wifi answering
  `error:none`; `property_set` failing on any of the three keys (the
  setting then silently disagrees with the radio state, and the
  read-back contract the comments rely on is untested).
- **Worker semantics beyond order.** Order and drain-on-destroy are exact.
  Unpresented: the worker's priority reset (deleting both
  `pthread_setschedparam` and `setpriority` stayed green — a worker
  inheriting the render thread's SCHED_FIFO is exactly what that code
  exists to prevent); an exception escaping a queued action (terminates
  the worker, and with it every later action); post-after-destruction
  begun; queue growth/coalescing under rapid toggles (a stale `wifi:on`
  still runs after `wifi:off` was already written to the key — presented
  as order, never questioned as semantics); background-mode forget
  ordering against a wifi toggle.
- **Time-zone and text-parser dialects.** Zone: a zoneinfo entry that is a
  symlink to a regular file outside the tree (`stat` follows it; the link
  is still created), missing config directory (symlink fails, property
  and `followZone` then), pre-existing `localtime.new`, `followZone`
  after a failed `property_set`, single-component ids (`UTC`), trailing
  slash, exactly-64-char id. `parseNetworks`/`decodeText`: headerless
  reply (first network silently eaten as the header), CRLF, missing
  bssid/flags columns (flags read from the wrong field), duplicate ids
  (`forgottenSsid` last-wins), id overflow/non-numeric suffix, and every
  escape except `\x` (octal, `\"`, `\\`, invalid `\xzz`, trailing
  backslash). `isOk("OK")`, `isOk("OK\r\n")` and `isOk("OKAY")` are
  unpresented; only `OK\n` and `FAIL\n` appear.

## Low-medium

- `validMac` accepts only hex by construction, but widening `isHex` to
  `g-z`/`G-Z` stayed green — the invalid-address cases are a short address
  and a shell-injection string, never a non-hex letter in a 17-char
  address. Separator variants (`-`, `.`) likewise unpresented.
- `sockets()`: deleting the dotfile skip stayed green; a symlink to a
  socket, a socket in a subdirectory, and `thimsy-wpa-` prefix collisions
  from another process are unpresented. `Ctrl::open` re-open, over-long
  path (≥108 chars), missing local directory and stale local-socket
  cleanup are unpresented; only missing-daemon connect failure is.
- No test-count floor for this program: `platform.mk` sums counts across
  the platform suite, so deleting a whole `TEST` here stays green in CI.
- Timing bounds are wall-clock (`< 2500` ms for the daemon-pipe case,
  300 ms deadline with exact output): correct on an idle host, the kind
  of assertion that flakes under a loaded CI runner rather than catching
  a regression.

## Cleared

Exact command sequences and ordering for wifi/bluetooth/forget including
off-order (radio before daemons) and on-order (daemons before radio);
forget stopping at a failed remove; settings-file removal with same-SSID
retention and save-failure retention, including the UTF-8 SSID hex name;
Bluetooth retry count/pauses and the 127/timeout no-retry arms (mutation
red); no-device switch-back-off via both entry points; unanswered and
no-session keeping the setting; `switchBluetooth` on the caller's thread
even in background mode; worker order, off-caller-thread execution and
drain-on-destroy; time-format as store-only; zone link rewrite with
`.new` cleanup and the bad-id list (regular-file check mutation red);
runner status/output/PATH lookup/not-found 127/empty argv; deadline kill
with partial output; daemon-holding-pipe return; descriptor closing
including a high fd (mutation red); own session/pgrp, empty signal mask
and default dispositions; wpa event skipping (mutation red), client
socket cleanup and exclusion from `sockets()`, timeout and missing-daemon
errors, interface-before-P2P ordering; `parseNetworks` happy path with
escaped SSID, duplicate-SSID `forgottenSsid`, `hexOf`, `FAIL` reply.

## Gaps

Built and run from a base extract with direct g++ invocation (same
sanitizers and sources as `platform.mk`, whose 6 GB memory guard refuses
on this VM); not run through `tests/run.sh` or CI. No device, real
wpa_supplicant, bluetoothd or session: session replies, `bluetoothctl`
and the daemon are fakes/recordings as in the suite itself. Mutation
probes are the 14 named ones, not exhaustive. Tip assessed by file diff
(byte-identical), subjects not diffed at tip.
