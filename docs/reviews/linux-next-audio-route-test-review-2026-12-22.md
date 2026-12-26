# Adversarial review: `linux/src/thimsy-session/tests/audio_route_test.cpp`

Queue base `373eaef6` (707 lines). At current `linux-next`
tip `b7f38abd` the file is unchanged (no delta base→tip), so
every finding stands at tip. Review only — no fixes, no
merges.

Deduped against the `pcm_thimsy_route.c` review (the routing
PCM's no-retry switch, unreadable/invalid/unset conflation,
and the session publishing a card past 7 with only a log
line — not re-filed), the comprehensive/laptop-pass reviews
(the same-uid `/run/thimsy/props` trust boundary), and the
recurring PR #160 themes (no per-suite count floor, one
fixture shape, success without verification). Items below
are new instances in this file.

Evidence: full read of the subject, `core/AudioRoute.{h,cpp}`,
`modules/AudioCard.cpp`, `core/Module.cpp` (key/persist
routing), the session Makefile/CMakeLists, and
`tests/run.sh`/host-tests wiring, all at base. Built the
suite from a base extract with ASan/UBSan (the Makefile's
6 GiB memory guard refused on this VM, so a minimal link of
the same sources): **29/29 passed**. Six mutation probes
against the subject sources, each rebuilt and re-run:
**6/6 stayed green** (named below). No device, HDMI,
Bluetooth, or real sysfs run.

## Architecture verdict

This is one of the stronger suites in the queue. The pure
rule (`chooseAudioRoute`, trim, connector/card-id parsing,
device.json cards, route mode, Bluetooth precedence,
per-output volume) is pinned case by case with the Android
behaviour it mirrors named in comments, and the module half
runs the real `ModuleHost` over a real `ConfigStore` and a
fake sysfs root — key changes, persist changes, uevent
settle timing (299 ms vs 300 ms, deadline moved by a second
event), subsystem filtering, per-launch game environment,
and plugin-presence mode degradation are all presented, not
mocked away. It runs in CI: the Makefile wildcards
`tests/*_test.cpp` into `make check`, which `tests/run.sh
linux` runs under host-tests.

The gaps are at the edges the fixture never builds: the
Bluetooth forwarder-death recheck (the one timer whose whole
job is recovering from a silent failure), Nano-start
republication, a second HDMI connector, and device.json
shapes past the authored happy path (negative/oversized
card indexes are only guarded for Bluetooth). The volume
helpers are pinned at their boundaries except the
invalid-own-level fallback.

## Findings (new / materially extended only)

### Medium

1. **The Bluetooth forwarder-death recheck is unpinned —
   deleting it stays green** (`modules/AudioCard.cpp:84-91`,
   `:59-62`; subject `ABluetoothSinkMovesTheCardAndEachGame`
   `:683-707`). While `sys.thimsy.audio.a2dp` says "1", the
   module re-chooses the card every 5 s so a dead
   thimsy-btaudio (which changes no watched key) sends sound
   back to the wired card. No test advances the clock 5 s,
   kills the forwarder (comm/pidfile removal) without a key
   change, or checks the timer is cancelled when the sink
   goes. Mutation-verified: removing the
   `setTimerIn(kBtCheckTimer, …)` arming leaves 29/29 green.
   This is the recovery path for the exact stale-key failure
   `ABluetoothSinkNeedsTheForwarderAndTheLoopbackCard`
   describes at the pure-rule level; at module level it can
   regress silently and Bluetooth death strands every stream
   on card 7 until the next key/uevent/launch. Fix: in the
   Bluetooth module test, remove `/proc/321/comm` (or the
   pidfile), advance 5000 ms, tick, expect the wired card
   and the "Bluetooth forwarder check" log; then clear the
   sink key and assert no further republication.

2. **Nano-start republication is deletable**
   (`modules/AudioCard.cpp:65-68`; subject
   `TheRouteModeFollowsTheKeyAndThePlugins` `:614-634`). The
   test asserts Nano's environment gets the route mode and
   no `ALSA_CARD`, but never changes a fact silently and
   then starts Nano, so the `publish(ctx, "Nano starts")`
   call — the thing that brings `sys.thimsy.audio.card`
   current before Nano reads it — can be removed with the
   suite green (mutation-verified). `EachGameGetsTheCardOfItsLaunch`
   pins the same pattern for games; Nano is the other half
   of the contract and the one live-mode streams follow.
   Fix: dock silently (store write, no keyChanged), call
   `nanoEnvironment`, expect card "0".

3. **One HDMI connector is the whole fixture; the
   multi-connector scan is unpresented**
   (`core/AudioRoute.cpp:133-140`; subject SetUp `:438-445`,
   `ReadAudioFactsReadsTheKeysTheConnectorsAndTheCard`
   `:487-509`). The fake sysfs has exactly one HDMI
   connector beside a DSI panel. A second HDMI connector
   (disconnected first, connected second — the two-port
   dock shape), an HDMI connector whose status file is
   unreadable/missing, and a `card1-HDMI-A-2` name in the
   scan are never presented, so a scan that stops at the
   first HDMI entry, or treats a read failure as connected,
   stays green. `isHdmiConnector` is pinned as a pure
   function; its composition with `fs.list` ordering and
   `readLine` failure is not. Fix: add `card0-HDMI-A-2`
   connected while `-1` is disconnected, and a status-less
   HDMI entry, to the facts test.

### Medium-low / low

- **device.json card indexes are only guarded for
  Bluetooth** (`core/AudioRoute.cpp:110-127`; subject
  `CardsFromDeviceJson` `:166-180`,
  `TheBluetoothCardFromDeviceJson` `:239-257`). Negative
  `hdmi_card_index` and oversized/colliding `bt_card_index`
  are pinned, but `card_index: -2` yields builtin `"-2"`,
  `card_index: 99`/`hdmi_card_index: 99` pass through
  unclamped (the past-7 consequence is the already-filed
  pcm-route finding; the unpinned parse is this file's),
  and wrong-typed values (`"card_index": "1"`,
  `"bluetooth": "true"`, `hdmi_card` non-string) are never
  presented. The authored device.json files are correct
  today; the parser's contract for a hand-edited or
  generated one is unpinned. One table of malformed shapes
  closes it.
- **Invalid own volume level falling back to the shared
  level is unpinned** (`core/AudioRoute.cpp:236-241`;
  subject `:305-312`). `volumeLevelFrom("101", "x", 50)`
  pins invalid-own + invalid-shared → fallback, and
  empty-own → shared, but invalid-own + valid-shared is
  never presented. Mutation-verified: making an invalid
  (non-empty) own level skip the shared level stays green —
  a corrupted per-output key would silently reset that
  output to the fallback instead of the shared level the
  header promises ("else the shared one").
- **Small deletable arms** (each mutation-verified green):
  `connectorConnected`'s space/tab trailing trim
  (`AudioRoute.cpp:102-108`; only `\n` is presented);
  Bluetooth refusal precedence when several refusals hold
  at once (`:36-41`; each refusal is presented alone);
  `amixerArgv`'s negative-level clamp (`:261`; 140→100 is
  pinned, −5 is not). Individually trivial; together they
  are the boundary table the rest of the file is careful to
  complete.
- **Named-HDMI-card identity can match on empty**
  (`core/AudioRoute.cpp:69`; subject
  `ANamedHdmiCardMustMatchItsId` `:126-139`). A
  `hdmi_card` name with no alphanumerics (`"___"`)
  sanitises to `""`, which equals an unreadable card id,
  so the HDMI card is chosen with its identity unverified —
  the opposite of the test's "id unreadable" case, which
  uses a name that sanitises non-empty. Authored
  device.json only; noted beside the identity theme, not
  as a standalone defect claim. The 15-char truncation
  collision shape is likewise unpresented.
- **Harness failure shape** (subject `:336-380`): if
  `mkdtemp` fails, `tempDir()` returns empty and
  `FakeServices` builds paths at the filesystem root
  (`/storage/…`, `/run/thimsy/props`), `write()` attempts
  `mkdir` there, and `store()` dereferences whatever
  `ConfigStore::open` returned. On the CI host this cannot
  trigger short of `/tmp` exhaustion; an `ASSERT` on a
  non-empty root in the fixture constructor is the cheap
  guard. `removeTree` correctly uses `lstat` (no symlink
  following) — cleared.
- **No count floor** (recurring theme, noted not
  re-filed): the Makefile sums `N tests, M failed` across
  suites with no per-suite minimum, so deleting a whole
  scenario from this file stays green in CI.

## Cleared

- The wired rule's precedence and why-strings: speakers
  (with Java trim, including control chars), no connector,
  connected-but-undocked, no HDMI card, HDMI==builtin,
  card absent, named-card id mismatch/unreadable — each
  presented and asserted on card and reason.
- Bluetooth precedence over both wired values and undocked,
  refusal fallbacks to the wired rule with the reason
  prefixed, loopback-card collision rules in device.json
  (past 7, equals builtin, equals HDMI, no Bluetooth).
- Forwarder identity: pidfile parsing rejects empty, "0",
  non-numeric and over-long pids; a reused pid (wrong comm)
  and a wrong card id at 7 do not count.
- Module wiring: declarations actually route (persist
  changes reach the module only through its declared keys),
  uevent settle boundary and deadline extension, undeclared
  subsystem filtered, route-mode key does not republish the
  card, armhf/aarch64 plugin presence degrades live→launch
  per ABI, game environment re-reads facts at launch.
- Volume: androidBool table (both defaults), per-output
  keys, output identification including HDMI==builtin and
  no-Bluetooth-card shapes, mixer argv for built-in and
  bluealsa, level clamping at 100.
- The suite passes sanitized (ASan/UBSan, leak detection)
  29/29 from a base extract, and is wired into CI through
  the wildcard + `tests/run.sh linux`, unlike several
  earlier queue suites.

## Refactors, in leverage order

1. Pin the two silent-recovery paths: Bluetooth
   forwarder-death recheck (kill comm/pidfile, advance 5 s)
   and Nano-start republication (silent dock, then
   `nanoEnvironment`). Both are one test each in the
   existing fixture and close findings 1–2.
2. Widen the fake sysfs: second HDMI connector
   (disconnected-first), status-less HDMI entry, HDMI card
   dir present with unreadable id. Closes finding 3 and the
   read-failure composition gap.
3. Table-drive the malformed device.json shapes (negative/
   oversized/wrong-typed indexes, string boolean) beside
   the existing Bluetooth table, and decide the clamp
   contract for builtin/HDMI indexes in the parser rather
   than at publish.
4. Complete the boundary tables: invalid-own volume level,
   connector trailing space/tab, refusal precedence,
   negative amixer level; assert a non-empty temp root in
   the fixture.

## Gaps

- Built from a base extract with a minimal link because
  the session Makefile's 6 GiB memory guard refused on this
  VM; the full `make check` (all session suites + E2E) was
  not run here, though CI wiring was verified by reading.
- Mutation probes covered six named arms; no exhaustive
  mutation pass, and the multi-connector finding is by
  reading (fixture shape), not a demonstrated red/green
  pair.
- No device run: real `/sys/class/drm` enumeration order,
  `/proc/asound` id contents, thimsy-btaudio's actual
  pidfile/comm, and bluealsa mixer naming are as the
  headers describe, not observed.
- Consumers of the published card (Nano's AudioAlsa, the
  routing PCM, Session::chooseAudioCard's own call) were
  read only through headers and the prior pcm-route review.
