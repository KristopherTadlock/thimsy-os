# Adversarial review: `linux/src/thimsy-padd/tests/io_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (782 lines, 24 tests). At current
linux-next tip `b7f38abd` the file is rewritten in its mirror half
(25 tests: the mirror-identity and FF pass-through tests are replaced
by player-device, companion-node, boot-order and USB-interface tests,
and the subjects gain `companionOf`/`bootsBefore`/`usbInterfaceOf`);
the sysfs, stream, uinput-sequence, control and tap tests and the
subject code they drive are materially unchanged, so the findings
below stand at tip except where they name the removed mirror tests.
PR #164 (`af0ddc04`) does not touch the file or its subjects.

Deduped against the padd-main review (unbounded per-fd drain and tap
client count, second-instance tap rebind, `ffEraseAll` not called on
the normal shutdown path — cited, not re-raised), the Router and
router-lease-test reviews (lease semantics above the socket), and the
Replay review (capture-list classification). This file is the I/O
layer's own evidence: `io/EvdevSource.cpp`, `io/UinputSink.cpp` and
`io/Control.cpp` as far as they run without a device.

Evidence: full read of the test and the three subject files plus
headers, the padd Makefile and `tests/run.sh` wiring; the suite built
standalone from the base closure with ASan+UBSan and run: **24/24
passed**. Twenty subject mutations were run against that build:
**fourteen stayed green**, five went red (reversed node sort, tap pad
record codes zeroed, gain masked to a byte, tap batch sent without
waiting for SYN_REPORT, NodeWatch mask reduced to `IN_CREATE` — the
fixture's atomic write arrives as `IN_MOVED_TO`, so that one is
genuinely pinned), and one (dropping `sys.gammaos.bindings.` from
`kWatchedKeys`) failed to build on the protocol header's
`allHeard` static_assert, not on this suite. Probes for unpresented
shapes were run against the same closure.

## Verdict

Where it looks, it looks exactly: the uinput setup sequences are
asserted as complete ordered ioctl vectors with literal identity
strings, the tap framing is asserted packet by packet including the
summon batch and the gone-client lease handoff, and the control
watcher is exercised through a real config store in both directions.
It runs in CI (`tests/run.sh cxx` → padd `make check`, ASan+UBSan).
The false confidence is coverage-shaped: the entire device-facing
half of `EvdevSource` is never presented, the recording ioctl drops
several fields it is handed, and the tap/control tests each present
one client, one spelling and one failure at a time.

## Medium-high

### 1. The device-facing half of EvdevSource is never presented

The header comment (`:5-7`) is honest that grabbing, hiding and real
uinput need root on a device, but the suite's own subjects go
further than that admission. Never called anywhere in the file:
`queryNode` (the whole EVIOCGBIT/EVIOCGABS/EVIOCGPROP capability
parse that mirror identity is built from), `grab`, `releaseHeld`,
`currentState`, `rumble`, `ffUpload` on a mapped id, `ffEraseAll`,
`UinputSink::create(path)`, `sysName`, and `mouseSetup`. `hide()` is
called only on an adopted source, where it is defined to do nothing
(`:190`); `EvdevSource::open` is called only on a plain file and a
missing node, so the success path, the read-only fallback on
EACCES/EPERM/EROFS and the private-mknod recreation of an unlinked
node are all unpresented. Mutations confirm the silence: making
`rumble()` a no-op, deleting the read-only fallback, deleting the
`unlink` in `hide()`, and dropping `REL_HWHEEL` from `mouseSetup`
all stay green. The asymmetry is architectural: `UinputSink` takes
an injectable `IoctlFn` precisely so this file can record it, while
`EvdevSource` calls `ioctl` directly, so its parse of a real node's
identity and caps has no seam to test through — the one place a
wrong bit or a truncated name becomes a wrong mirror.

### 2. The recorder asserts the sequence and drops the fields

The exact-vector assertions (`:281-286`, `:298-301`, `:425-433`) are
the strongest in the file, but `Recorder` (`:198-248`) records only
part of what it is handed. `UI_ABS_SETUP` is logged as code/min/max
plus the rest value; `fuzz`, `flat` and `resolution` are neither
logged nor asserted — the mirror fixture sets `flat = 15` (`:414`)
and zeroing `fuzz` in the subject stays green. The FF handler log
(`:251-262`) omits `delayMs`, and zeroing the delay in the adapter
stays green. Failure injection exists (`Recorder::fail`) but is used
once, at `UI_DEV_CREATE` (`:305-313`): failure at any earlier step,
the `UI_GET_VERSION < 5` refusal (deleting the check stays green;
the recorder always answers 5), `UI_BEGIN_FF_UPLOAD` failure
(returning false instead of continuing stays green), `UI_END_*`
failure, and an upload handler returning an error are all
unpresented. `UinputSink::write` is presented only with a draining
peer: the partial-write loop and the EAGAIN-returns-false path on
the non-blocking fd (returning true instead stays green) are the
shapes a full uinput queue actually produces. A device name longer
than `uinput_setup.name` (truncation at `UinputSink.cpp:190`), an
empty name/phys, and `ffEffectsMax` with FF off are likewise absent.

### 3. readEvents is presented one shape, and the drain is deletable

`ReadEventsFromAStream` (`:163-191`) writes two events, reads them,
reads empty, closes, reads Gone. The 64-event buffer loop
(`EvdevSource.cpp:296-321`) is never exercised past one buffer:
returning after the first read regardless of a full buffer stays
green, so a burst larger than 64 events silently deferring to the
next loop turn — or, with the mutation, to whenever the fd next
readies — is unpinned. `Read::Error` (ENODEV and other errnos) and
EINTR are unpresented. A partial record is truncated by the
`n / sizeof buf[0]` count and the remainder discarded: probe-
verified, writing 10 bytes of an event returns Ok with no events,
and the rest of the record then desyncs the stream into garbage
events whose timestamp computation overflows signed 64-bit
(UBSan: `EvdevSource.cpp:309`). The kernel's evdev read returns
whole records, so this is latent rather than live, but the suite's
own socketpair shape is exactly the one that could present it, and
`adopt()` is documented for pipes and sockets. `timeNs` is asserted
for one ordinary value; negative or huge sec/usec are absent.

### 4. The tap socket is presented one client and one failure at a time

Every tap test connects exactly one client. Broadcast to two
clients, one client gone while another is still served,
`acceptClients` returning several, and the listen backlog are
unpresented. The slow-client path is unpinned: treating EAGAIN as
gone in `sendPacket` (dropping a merely slow Nano and revoking its
lease) stays green, because no test fills a client's queue.
Probe-verified unpresented shapes: an empty packet makes
`readRequests` return false — indistinguishable from a close, so a
client that sends one loses its lease; a 200-byte request packet is
delivered truncated to the 128-byte buffer as if it were the
request text; a batch with no trailing SYN_REPORT is silently
dropped, neither sent nor held for the next batch. `dropClient` on
an unknown or already-dropped id, `TapServer::create` with an
over-long path, a failed `chmod`, and a failed `chown` (the `warn`
path — only the own-gid success is asserted, `:549-561`) are absent;
probe-verified, `create` over an existing regular file unlinks and
replaces it, which the stale-socket comment does not distinguish.
`sendStageVerb`'s answer is asserted only empty: ignoring a present
answer entirely stays green, and the reply race the header
describes (answer read only if already there) has no presented
shape at all.

### 5. Control semantics are sampled, not pinned

`swap()` is presented only as `"1"` and unset; reducing it to
`v == "1"` — dropping the `y`/`yes`/`true`/`on` spellings its
comment promises from Android's boolean values — stays green.
Probe-verified asymmetries no test states: `intercept()` accepts
only `"1"` (`"true"` is false, unlike swap), and `gameRunning()` is
true for stage pid `"0"` and `"-1"`, any non-empty string. The
watched-key wake is presented for three keys (`kSwapKey`, a hotkeys
key, `sys.thimsy.stage.pid`) plus intercept in the second test; the
`sys.gammaos.bindings.` prefix, `sys.thimsy.padd.assign` and the
fragment watches (calibration and friends) are never shown to wake
the loop — dropping the bindings prefix is caught only by the
protocol header's static_assert, as noted above. Control's own
`set()` waking its own fd, `create` failure on unwritable roots,
and `drain()` on an empty fd are unpresented. The unwatched-key
assertion is a 300 ms negative poll (`:514-515`), the one timing
assertion in the file that can flake under load rather than fail.

### 6. listNodes and isKeyboardNode fixtures are one dialect

The sysfs fixture is well chosen (numeric sort, uhid vs uinput vs
phys-identified mirror) but every file in it is well-formed.
Probe-verified: `dev` containing `-1:-2` parses to major/minor
4294967295/4294967294 via `%u`; `13:66junk` is accepted as 13:66;
an unparseable bustype (`zz`) reads as bus 0, indistinguishable from
a missing file; a name with leading spaces keeps them (only
trailing whitespace is trimmed) while the fixture's names are
clean; `event999999999999` sorts by `atoi` overflow. `cls.keys` is
asserted by three membership checks, not as an exact set, and
`sysPath` — the field LED lookup depends on — is never asserted.
`isKeyboardNode` is presented with the full KEY_ESC..KEY_SPACE set:
narrowing the required range to KEY_ESC..KEY_A stays green, and the
boundary shapes (missing KEY_S, missing a middle key, no EV_KEY)
are absent even though the probe shows the subject handles them;
what is pinned is the virtual/own-phys/power/volume exclusions,
which are the safety-relevant ones.

## Medium

- Harness: `writeFile` (`:47-51`) uses `ASSERT_TRUE` inside a helper,
  which returns from the helper only — a failed fixture write lets
  the test continue against a half-built tree. `scratch()` failure
  is checked in only two of eleven uses; the rest would build paths
  under `/` and `removeTree` them. `removeTree` shells out to
  `rm -rf '<path>'` with the path interpolated and ignores the
  result; an ASSERT failure mid-test leaks the scratch tree.
- No test-count floor: padd's `make check` sums the per-suite counts
  but nothing fails if this suite shrinks from 24 tests to fewer.
- Error strings are asserted by substring, including the libc
  strerror text `"No such file"` (`:159`), which is locale-shaped.
- The Thimsy Keys tests assert subsets against the subjects' own
  tables (`BrowserMode::outputKeys()`, `kActionKeys`): deleting a
  key from either table stays green except for the spot-listed
  ones, the exact key set and size are unpinned, extra keys are
  invisible, and `thimsyKeysSetup` is never driven through
  `createOnFd` to prove the declared set reaches a device.
  `s.name == kKeysName` is a self-oracle.
- `NodeWatch` is presented with create only: `IN_ATTRIB`,
  `IN_MOVED_FROM`, queue overflow, and a name merely starting with
  `event` (`eventual`) triggering a rescan are unpresented; the
  fd's readiness is never polled, only `drain()` called directly.
- `UinputWritesOnlyItsDevice` asserts the first event's code/value
  and the second's type only; an empty write and a write of only
  other devices' events returning true are unpresented. FF play
  with a negative count, gain/autocenter values above 0xffff
  (truncated to `uint16_t`), and unknown EV_UINPUT codes in
  `handleRequests` are absent.
- The FF pass-through test asserts the unmapped-id refusals and one
  gain write; the mapped upload/erase/play round trip through
  `EvdevSource` (id translation in both directions) is the part
  with state, and it is the part not presented (removed at tip
  along with the mirror, but the player-device equivalent inherits
  the gap).

## Cleared

Runs in CI under ASan+UBSan; exact ordered ioctl vectors with
literal name/vendor/product/phys for pad, keys and mirror setups;
destroy on destruction after create; numeric node ordering; uhid
taken, uinput ignored, phys-identified own device ignored;
periodic effect refused with -EINVAL while rumble is accepted;
erase error propagated to `UI_END_FF_ERASE`; tap packet framing,
pad record player/codes, summon batch, socket mode 0660 and group,
socket file removed on destruction, gone client reported exactly
once via `takeGone`; control wake on watched keys through a second
store, drain empties readiness, unwatched key does not wake, ready
key set and cleared; keyboard exclusions for virtual, own-phys,
power and volume nodes; BrowserMode and action keys present in
Thimsy Keys including KEY_F13.

## Refactors, in leverage order

1. Give `EvdevSource` the same injectable ioctl seam `UinputSink`
   has, and present `queryNode`, `grab`, `releaseHeld`,
   `currentState`, `rumble` and the mapped FF id translation
   through a recording fake evdev.
2. Make `Recorder` record every field it is handed (absinfo
   fuzz/flat/resolution, delay, name bytes) and parameterise the
   failure test over every setup step, including version refusal
   and BEGIN/END FF failures; present a full-queue `write`.
3. Present `readEvents` past one buffer, on error errnos, and
   decide the partial-record contract (buffer the remainder or
   report Error) with a test either way.
4. Tap tests with two clients, a slow client, an empty packet, an
   oversized packet and a SYN-less batch, stating the intended
   lease consequence of each; present the `chown` warn path.
5. Pin Control's value spellings and the full watched-key list
   literally, including bindings/assign/fragment wakes, and state
   `gameRunning` for pid `"0"`.
6. Exact key sets for `listNodes` and Thimsy Keys, a malformed-
   sysfs fixture, `sysPath` asserted; harness helpers that fail
   the test, and a count floor for the suite.

## Gaps

No device run; grabbing, hiding, real uinput creation and the
private-mknod path are assessed from code and mutation, not
executed against hardware. Tip assessed by diff, not rebuilt.
Mutations were run against this suite only; some behaviours may be
pinned by sibling suites (padclass, mirror/players, replay
goldens), which were checked for the named APIs but not
mutation-tested.
