# Adversarial review: `nano/platform/linux/tests/settings_sys_test.cpp`

Date: 2026-12-22 · Review only, no fixes
Reviewed at queue base `373eaef6` (443 lines, 22 tests). The test file is
byte-identical at linux-next tip `e3bf46149`; the only subject delta there
is a comment in `SysSeams.h` (the launcher's "next" now waits through the
same `requestAndWait`), so every finding stands at tip — and finding 3's
answer-matching gaps now also cover that caller.

Deduped against PR #160: the `Settings.cpp` review filed the subject
defects (fragment store-key aliasing, hand-copied keys, the narrower
Bluetooth device-flag dialect, radio success being the key not the radio,
no value domain), the `settings_test.cpp` review filed the table-identity
and `ScratchDir`-failure shapes, the unauthenticated-props critical covers
any game writing `sys.thimsy.session.request`/`done`, and the
`Launcher.cpp` review filed the ambiguous 5 s switch wait. Those are
cited, not re-raised; this review is about what this test would catch.

Evidence: the file and its subjects (`settings.d/sys.inc`, `SysSeams.cpp`,
`PerfMode.cpp`, `FactoryReset.cpp`, `Radios.cpp`, `Clock.cpp`,
`Capabilities.cpp`, the seam headers) read at base, tip diffed. Built from
a base extract (the `mk.d/sys.mk` source list, compat log/properties,
libthimsy config/json/atomic/watch) under ASan/UBSan: **22/22 passed**.
One combined run of eleven disjoint subject mutations (named in the
findings) also passed **22/22**.

## Verdict

The centre is exact where it names things: the four sys rows and their
store keys, automatic time landing in `persist.thimsy.time.ntp` and
reading on while unset, Performance Mode following the family hook while
Battery Saver stays hidden, the Android-only rows hidden under every
nearby marker, the developer rows following marker plus touch flag, perf
and factory-reset verbs by name, radio reset/airplane call order with the
remembered states, manual time turning network time off, and the
request/answer wait seeing an answer overwritten at once while refusing
an older one. Weaknesses are identity and absence: the shipped
configuration of one row is never presented, two of the three waiting /
writing paths are captured rather than run, and several state
compositions the seams exist to handle never occur.

## Medium-high

### 1. The airplane row's shipped configuration is never presented

`AirplaneRowFollowsItsCapability` asserts `supports(...) == cap`, where
`cap` is read from the same `Capabilities` object the row consults — a
self-oracle. This program is built without the feature define, so `cap`
is false and only the hidden branch runs; the shipped Nano is built with
it (`linux/package/thimsy-nano/deps.d/sys.mk` sets
`-DNANO_WITH_AIRPLANE=ON`, which `nano/cmake/features.d/airplane.cmake`
turns into `NANO_FEATURE_AIRPLANE`). The supported branch — the row
reading and writing `persist.thimsy.airplane`, and its composition with
the seam — is presented nowhere in this file: the seam tests simulate the
row's write by setting the key by hand
(`AirplaneModeAfterTheRowsWriteAndARadioTurnedOnMeanwhile`). A row that
stored under a wrong key, read back inverted, or never reached the seam
in the shipped build stays green here. The comment also names the switch
`NANO_WITH_AIRPLANE` where the capability reads `NANO_FEATURE_AIRPLANE`,
so the one place that explains the absence names a define this file's
subjects never test.

### 2. `applyModeAndWait`'s waiting, and factory reset's real write, are captured away

`ApplyModeAndWaitWaitsForTheAnswer` answers at once and asserts the
written request, the done key, and no sleeps — all of which also hold if
the function never waits. Verified: replacing `requestAndWait` with a
plain `request` in `PerfMode.cpp`, and separately raising `kPerfWaitMs`
from 2000 to 20000, both stayed green in the combined run. The error and
timeout shapes are presented only through Clock's `sync-time` (same
helper, different caller): a perf wait that returned early on error, or
waited the sync budget instead of its own, is unpresented. Likewise
`FactoryResetIsASessionRequest` and `ApplyModeIsAPerfRequest` run under
`captureRequests()`, which replaces the request sink: the verb names are
pinned, but that either reaches `controlkeys::sessionRequest` with a
sequence number — the only path production takes — is presented for
neither (only `perf:powersave` and `sync-time` go through the real
write).

### 3. Answer identity is pinned at one seq, one spelling

The wait is presented with seq `1` answering `ok`, `error:no network`, an
overwritten `99:error:...`, and an older `7:ok`. Verified green in the
combined run: dropping the colon from the answer prefix (so seq `1`
matches `10:ok` from a later request), accepting any answer starting
`ok` (`1:okay` reads as success), and breaking the `error:` extraction —
`sysseams::asker()`, the only consumer of the extracted error, is never
called in this file. Unpresented shapes: a stale done key already holding
this seq's `ok` before the request is written (accepted on the first
look; the older-answer case uses a *different* seq, `7`), a second
sequential wait (seq increment and the previous answer not matching),
two concurrent waits for the same verb (the thread-id and first-wins
logic in `SeenRequest`), more than `SeenAnswers::kMax` (64) answers
landing during one wait (the oldest, possibly this one, is evicted), and
poll granularity: `kPollMs` 100 → 1000 stayed green, because
`SetFromInternetGivesUpWithoutAnAnswer` bounds only the slept total.

### 4. Clock ordering and failure state are unasserted

`SetManuallyTurnsNetworkTimeOffThenSetsTheClock` captures the request
and checks the ntp key afterwards, so the order its name claims — ntp
off *before* `set-time`, so D40time cannot undo the clock — is not
observed. Verified: swapping the two statements stayed green. On the
internet path, neither the error nor the timeout case asserts the ntp
key afterwards; verified: turning network time back off on failure
stayed green, so whether a failed sync leaves D40time running (the
subject's behaviour) or not is unpinned either way. Epoch shapes are one
positive value, `0`, and `-5`: `1`, a far-future value, and the verb for
each are unpresented. Zones are three well-formed ids and `""`: a zone
with spaces, a newline, or `../` reaches `SystemActions::setTimeZone`
verbatim from all three entry points, and no case presents one.

### 5. Radio state compositions are sampled, not covered

Reset is presented both-on (with Bluetooth) and wifi-off (without);
airplane is wifi-on/bt-off and wifi-off/bt-on-after-a-row-write.
Verified green in the combined run: making reset's 500 ms sleep
conditional on something having been off (the second case never asserts
`slept`), and keying airplane's already-on early return on the Bluetooth
memory instead of the Wi-Fi memory. Unpresented: airplane with both
radios on, both off (memories `0`/`0`, restore nothing), and on a device
without Bluetooth (the Bluetooth memory is still written `0`, and a
Bluetooth switch left `1` is neither turned off nor remembered);
partial or garbage memories (Wi-Fi memory set, Bluetooth memory empty —
the early return leaves Bluetooth on; a memory of `yes` is cleared on
the way off and restores nothing); reset with Wi-Fi off and Bluetooth on
(and vice versa) on a Bluetooth device; switch and device-flag dialects
(`"true"`/`"1"` for `ro.thimsy.device.bluetooth`, anything but `"1"` for
the switches — the narrower-dialect subject defect is filed, its
absence here is the gap); and `actions() == nullptr`, where airplane
still writes the key and both memories with no radio turned, and the
later "off" then restores from those memories. The boot composition —
D30net/D35bluetooth having applied airplane and written the memories
before Nano starts — is presented in neither direction.

### 6. Hook and marker identity is whole-fixture only

`hookOffersProfiles()` offers every action at once
(`boot perf-stock perf-max perf-powersave fixedperf-on`), so which action
`Cap::CpuProfiles` actually requires is unpinned: verified, changing the
rule's `hookAction("perf-max")` to `hookAction("perf-powersave")` stayed
green — a family hook offering only `perf-max` (or only the others) is
never presented, nor a hook for a different family, an unreadable hook,
or the row after the hook disappears. The same shape repeats in
`DeveloperOptionsRows`, where `stay-awake` and `touch-viz` are always
touched together, so swapping their marker names stays green, and in
`AndroidOnlyRowsStayHidden` / `KeepTheRules`, which assert presence and
`supports() == false` for a named subset: extra fragment rows, a row
under the wrong source (e.g. `location_mode` as Global, where only
Secure is checked), and write attempts on the hidden rows are
unpresented. Performance Mode's value domain is one write of `"max"`:
`"stock"`, `"powersave"`, and a garbage value stored as-is (read back
through `parseMode`'s Stock fallback elsewhere) never occur;
`parseMode` itself is presented only with exact names, `"turbo"`, `""`,
and `nullptr` — case, whitespace, and prefix spellings (`"MAX"`,
`" max"`, `"maximum"`) are unpresented. Automatic time likewise writes
only `"0"`: writing `"1"` back, and garbage dialects in the ntp key, are
absent.

## Medium

- Fixture hygiene: `SetUp` overwrites four `THIMSY_*` variables and
  `TearDown` unsets them rather than restoring prior values, and other
  `THIMSY_*` variables the subjects read (e.g. `THIMSY_MEMINFO` via
  Capabilities) are not cleared — the shape filed in the
  `settings_test.cpp` review, repeated here. `touch()` ignores `fclose`
  failure, so a hook/marker write that fails on flush presents as a
  missing marker rather than a fixture error. `ScratchDir` failure is
  unchecked, as filed there.
- `RecordingActions` records `forgetWifiNetwork`, `connectBluetooth`,
  and `setTimeFormat`, which no subject here calls; the calls vector
  would catch them, but nothing pins that the seams *don't* — it is
  implicit in the exact-vector assertions only for the paths presented.
- No test-count or name floor: deleting a whole case (e.g. the
  overwritten-answer case, the only presentation of `SeenAnswers`) keeps
  the suite green, and the harness counts what ran without a floor for
  this file.
- `ZonesGoToTheSystemActions` cannot distinguish the three entry points:
  `setTimeZone`, `setTimeZoneManually`, and `setAutoTimeZone` all record
  the same `"zone <id>"`, so swapping their implementations (where they
  differ on firmware) is invisible here — acceptable for Linux's
  identical bodies, but the test's name claims more than it checks.

## Cleared

Exact call order and remembered-state values for the presented radio
compositions; the already-on/already-off airplane repeats keeping the
original memories; a radio turned on during airplane staying on; seq
`1` written for the first real request; an answer overwritten at once
still seen with no poll; an older seq's answer refused through the full
wait; a captured request returning unanswered with no sleep; Battery
Saver's cap asserted false directly, not only via the row; nothing
stored under Android's `low_power` name.

## Gaps

Built from a base extract with the `mk.d/sys.mk` source list, not through
`platform.mk`/CI (the harness memory guard refuses on this VM) and not
with the shipped feature defines — which is finding 1's point, assessed
from `deps.d/sys.mk` and `features.d/airplane.cmake`, not from a shipped
binary. Mutation evidence is one combined run of eleven, not isolated.
No session, D30net/D35bluetooth, or device run: boot composition and
real answer timing are assessed from the scripts' and helper's contracts.
Tip assessed by diff; suite not re-run at tip.
